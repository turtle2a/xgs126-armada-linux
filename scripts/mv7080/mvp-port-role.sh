#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Optional: choose the role of a front port (WAN, LAN or manual) and the NAT port.
#
# Usage: mvp-port-role.sh status
#        mvp-port-role.sh <port> wan|lan [--now] [nat <port> [--now]]
#        mvp-port-role.sh <port> manual [--addr <ipv4/cidr>] [--gw <ipv4>] [--dns <ipv4[,ipv4...]>] [--now] [nat <port> [--now]]
#        mvp-port-role.sh nat <port> [--now]
#        mvp-port-role.sh apply
#   <port>  mvpN or the fascia name: Port2 ... Port12, PoE1, PoE2, F1, F2
#   wan     DHCP client and default route on the port. It is added after the
#           existing WAN ports, so its route is used when theirs is absent.
#   lan     member of the LAN bridge, served by the LAN DHCP server
#   manual  raised and left for manual settings; optional addr/gw/dns can be
#           written by this script and stored in /etc/xgs-mv7080.conf
#   nat     the WAN or manual port the LAN is masqueraded out of (one port at a time)
#   apply   sets the stored manual addresses, gateways and DNS again;
#           mvp-bringup.sh runs it at every start-up
# A manual port with an address and no gateway is taken as a local network:
# its clients are forwarded out of the NAT port, like the LAN bridge.
# The choice is written to /etc/xgs-mv7080.conf (the old file is kept as .bak)
# and used by mvp-bringup.sh at every start-up. Without --now nothing changes
# until the next power-on. With --now the port is switched at once; traffic on
# that port is interrupted. Port 1 (management) cannot be changed here.
# The WAN firewall (mvp-wan-fw.sh) follows the list of WAN ports: a port made a
# WAN port is closed to connections from outside, a port made a LAN or manual
# port is no longer filtered. A manual port that is the NAT port or has a
# gateway faces outside and is closed in the same way (MVP_WAN_FW_EXTRA).
set -u
CONF=/etc/xgs-mv7080.conf
SNAP=${MV7080_DMESG_SNAP:-/var/log/xgs-mv7080-dmesg.log}
RUN=/run/xgs-mv7080
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
[ -r "$CONF" ] && . "$CONF"
WAN_PORTS=${MVP_WAN_PORTS:-"mvp3 mvp1"}
LAN_PORTS=${MVP_LAN_PORTS:-"mvp6 mvp7 mvp8 mvp9 mvp10 mvp11 mvp12 mvp13"}
LAN_BR=${MVP_LAN_BR:-br-lan}
STATIC_PORTS=${MVP_LAN_STATIC_PORTS:-mvp6}
NAT_SET=${MVP_NAT_WAN:+1}
NAT_WAN=${MVP_NAT_WAN:-${WAN_PORTS%% *}}

die() { echo "mvp-port-role: $*" >&2; exit 1; }
usage() { echo "usage: $0 status | <port> wan|lan [--now] [nat <port> [--now]] | <port> manual [--addr <ipv4/cidr>] [--gw <ipv4>] [--dns <ipv4[,ipv4...]>] [--now] [nat <port> [--now]] | nat <port> [--now] | apply" >&2; exit 64; }
in_list() { case " $2 " in *" $1 "*) return 0 ;; esac; return 1; }
without() { o=; for x in $2; do [ "$x" = "$1" ] || o="$o $x"; done; echo $o; }
port_tag() { printf '%s' "$1" | tr '[:lower:]' '[:upper:]' | tr -c 'A-Z0-9' '_'; }
is_ipv4() {
	echo "$1" | awk -F. '
		NF != 4 { bad = 1 }
		{ for (i = 1; i <= NF; i++) if ($i !~ /^[0-9]+$/ || $i > 255) bad = 1 }
		END { exit bad + 0 }
	'
}
valid_addr() {
	case $1 in
	*/*) ip=${1%/*}; pfx=${1#*/} ;;
	*) return 1 ;;
	esac
	is_ipv4 "$ip" || return 1
	echo "$pfx" | awk '/^[0-9]+$/ && $0 <= 32 { ok=1 } END { exit(ok?0:1) }'
}
dns_words() { echo "$1" | tr ',' ' '; }
manual_get() {	# manual_get <kind> <tag>
	eval "printf '%s' \"\${MVP_MANUAL_$1_$2-}\""
}
apply_dns() {	# apply_dns <iface> <dns csv>
	ifc=$1
	dns_csv=$2
	dns_set=$(dns_words "$dns_csv")
	[ -n "$dns_set" ] || return 0
	if command -v resolvectl >/dev/null 2>&1; then
		resolvectl dns "$ifc" $dns_set >/dev/null 2>&1 || die "$ifc: cannot set DNS with resolvectl"
		resolvectl domain "$ifc" "~." >/dev/null 2>&1 || true
		return 0
	fi
	if [ -f /etc/resolv.conf ]; then
		cp -p /etc/resolv.conf /etc/resolv.conf.bak.mvp-port-role 2>/dev/null || true
	fi
	{
		echo "# written by mvp-port-role.sh for $ifc"
		for ns in $dns_set; do
			echo "nameserver $ns"
		done
	} > /etc/resolv.conf || die "cannot write /etc/resolv.conf"
}

# "mvpN label" as named by the driver when it registers the ports
LABELS=$({ dmesg 2>/dev/null; cat "$SNAP" 2>/dev/null; } |
	sed -n 's/.* \(mvp[0-9]*\): nwa: tag=.* is fascia \([A-Za-z0-9]*\).*/\1 \2/p' | sort -u)
label_of() { echo "$LABELS" | awk -v p="$1" '$1 == p { print $2; exit }'; }
resolve() {
	case $1 in mvp[0-9]*) echo "$1"; return ;; esac
	w=$(echo "$1" | tr 'A-Z' 'a-z')
	case $w in poe1) w=port11 ;; poe2) w=port12 ;; f1) w=portf1 ;; f2) w=portf2 ;; esac
	echo "$LABELS" | awk -v w="$w" 'tolower($2) == w { print $1; exit }'
}
role_of() {
	if in_list "$1" "$WAN_PORTS"; then echo wan
	elif in_list "$1" "$LAN_PORTS"; then echo lan
	else echo manual
	fi
}
check_port() {	# sets P
	P=$(resolve "$1")
	[ -n "$P" ] || die "port '$1' not known (see: $0 status)"
	[ -d "/sys/class/net/$P" ] || die "$P does not exist"
	[ "$(label_of "$P")" != internal ] || die "$P is an internal port"
}
fw_extra() {	# manual ports that face outside: the NAT port, or one with a gateway
	fx=
	for fd in /sys/class/net/mvp*; do
		[ -d "$fd" ] || continue
		f=${fd##*/}
		[ "$(role_of "$f")" = manual ] || continue
		if [ "$f" = "$NAT_WAN" ] || [ -n "$(manual_get GW "$(port_tag "$f")")" ]; then fx="$fx $f"; fi
	done
	echo $fx
}
fw_notice() {	# fw_notice <when>: says which manual ports the WAN firewall closes
	fn=$(fw_extra)
	[ -n "$fn" ] || return 0
	if [ -e /etc/xgs-wan-fw-off ] || [ "${MVP_WAN_FW:-1}" != 1 ]; then
		echo "mvp-port-role: NOTICE: $fn faces outside and the WAN firewall is off (mvp-wan-fw.sh enable)"
	else
		echo "mvp-port-role: NOTICE: the WAN firewall $1 closes $fn to connections started from outside"
		echo "mvp-port-role:         (replies, ping and DHCP pass; to leave it open: mvp-wan-fw.sh disable)"
	fi
}
fw_refresh() {	# the WAN firewall follows the list of WAN ports
	if [ "${MVP_WAN_FW:-1}" = 1 ] && [ -f "$HERE/mvp-wan-fw.sh" ]; then
		/bin/sh "$HERE/mvp-wan-fw.sh" start >/dev/null || echo "mvp-port-role: WARNING: WAN firewall not refreshed"
	fi
	fw_notice now
}
write_conf() {
	[ -f "$CONF" ] && { cp -p "$CONF" "$CONF.bak" || die "cannot back up $CONF"; }
	tmp=$(mktemp "$CONF.XXXXXX") || die "cannot write next to $CONF"
	drop='MVP_WAN_PORTS|MVP_LAN_PORTS|MVP_NAT_WAN|MVP_WAN_FW_EXTRA'
	[ -n "${CONF_PORT_TAG:-}" ] && drop="$drop|MVP_MANUAL_(ADDR|GW|DNS)_${CONF_PORT_TAG}_?"
	drop="^[[:space:]]*($drop)="
	{
		[ -f "$CONF" ] && grep -vE "$drop" "$CONF"
		echo "MVP_WAN_PORTS=\"$WAN_PORTS\""
		echo "MVP_LAN_PORTS=\"$LAN_PORTS\""
		[ -n "$NAT_SET" ] && echo "MVP_NAT_WAN=$NAT_WAN"
		echo "MVP_WAN_FW_EXTRA=\"$(fw_extra)\""
		if [ -n "${CONF_PORT_TAG:-}" ]; then
			[ -n "${CONF_MAN_ADDR:-}" ] && echo "MVP_MANUAL_ADDR_${CONF_PORT_TAG}=\"$CONF_MAN_ADDR\""
			[ -n "${CONF_MAN_GW:-}" ] && echo "MVP_MANUAL_GW_${CONF_PORT_TAG}=\"$CONF_MAN_GW\""
			[ -n "${CONF_MAN_DNS:-}" ] && echo "MVP_MANUAL_DNS_${CONF_PORT_TAG}=\"$CONF_MAN_DNS\""
		fi
	} > "$tmp"
	chmod 644 "$tmp" && mv -f "$tmp" "$CONF" || { rm -f "$tmp"; die "cannot replace $CONF"; }
}
stop_client() {
	pidf="$RUN/udhcpc-$1.pid"
	[ -f "$pidf" ] || return 0
	pid=$(cat "$pidf" 2>/dev/null)
	[ -n "$pid" ] && kill "$pid" 2>/dev/null
	rm -f -- "$pidf"
}
nat_wanted() { [ "${MVP_NAT:-1}" = 1 ] && [ ! -e /etc/xgs-nat-off ]; }
set_nat_port() {	# set_nat_port <port> [--now]
	np_arg=$1
	np_now=${2:-}
	[ -z "$np_now" ] || [ "$np_now" = --now ] || usage
	check_port "$np_arg"
	np=$P
	in_list "$np" "$LAN_PORTS" && die "$np is a LAN port; choose WAN/manual for NAT"
	[ -n "$np_now" ] && /bin/sh "$HERE/mvp-nat.sh" stop >/dev/null 2>&1
	NAT_WAN=$np
	NAT_SET=1
	write_conf
	echo "mvp-port-role: NAT port is $np ($(label_of "$np"))"
	if [ -z "$np_now" ]; then
		echo "mvp-port-role: takes effect at the next power-on"
	elif nat_wanted; then
		/bin/sh "$HERE/mvp-nat.sh" start
	else
		echo "mvp-port-role: NAT is switched off; nothing applied now"
	fi
}
apply_manual() {	# apply_manual <port> <addr> <gw> <dns>
	ip link set "$1" nomaster 2>/dev/null
	ip link set "$1" up || die "$1: link up failed"
	if [ -n "$2" ]; then
		ip -4 addr flush dev "$1" scope global 2>/dev/null
		ip -4 addr add "$2" brd + dev "$1" || die "$1: cannot set $2"
	fi
	if [ -n "$3" ]; then
		ip -4 route replace default via "$3" dev "$1" metric 50 ||
			die "$1: cannot set default route via $3"
	fi
	[ -n "$4" ] && apply_dns "$1" "$4"
	return 0
}
# forwarding for manual ports that carry a local network (address, no gateway)
MAN_TAG=xgs-mv7080-man
manual_fw_refresh() {
	command -v iptables >/dev/null 2>&1 || return 0
	for ln in $(iptables -L FORWARD -n --line-numbers 2>/dev/null |
		awk -v t="$MAN_TAG" 'index($0, t) { print $1 }' | sort -rn); do
		iptables -D FORWARD "$ln"
	done
	nat_wanted && [ -n "$NAT_WAN" ] || return 0
	for md in /sys/class/net/mvp*; do
		[ -d "$md" ] || continue
		m=${md##*/}
		[ "$m" != "$NAT_WAN" ] && [ "$(role_of "$m")" = manual ] || continue
		mt=$(port_tag "$m")
		[ -n "$(manual_get ADDR "$mt")" ] && [ -z "$(manual_get GW "$mt")" ] || continue
		iptables -I FORWARD -i "$m" -o "$NAT_WAN" -m comment --comment "$MAN_TAG" -j ACCEPT &&
		iptables -I FORWARD -i "$NAT_WAN" -o "$m" -m conntrack --ctstate ESTABLISHED,RELATED \
			-m comment --comment "$MAN_TAG" -j ACCEPT &&
		echo "mvp-port-role: clients on $m go out of $NAT_WAN" ||
		echo "mvp-port-role: WARNING: forwarding for $m not set"
	done
}

case ${1:-} in
apply)
	[ "$(id -u)" = 0 ] || die "run as root"
	for ad in /sys/class/net/mvp*; do
		[ -d "$ad" ] || continue
		a=${ad##*/}
		[ "$(role_of "$a")" = manual ] || continue
		at=$(port_tag "$a")
		aa=$(manual_get ADDR "$at"); ag=$(manual_get GW "$at"); as=$(manual_get DNS "$at")
		[ -n "$aa$ag$as" ] || continue
		# one port that fails does not stop the others
		if (apply_manual "$a" "$aa" "$ag" "$as"); then
			echo "mvp-port-role: $a set:${aa:+ addr=$aa}${ag:+ gw=$ag}${as:+ dns=$as}"
		else
			echo "mvp-port-role: WARNING: $a not fully set"
		fi
	done
	manual_fw_refresh
	exit 0
	;;
status)
	printf '%-6s %-8s %-7s %-5s %s\n' port fascia role link address
	for d in /sys/class/net/mvp*; do
		[ -d "$d" ] || continue
		n=${d##*/}
		lab=$(label_of "$n")
		[ "$lab" = internal ] && continue
		r=$(role_of "$n")
		in_list "$n" "$STATIC_PORTS" && r=mgmt
		[ "$(cat "$d/carrier" 2>/dev/null)" = 1 ] && l=up || l=down
		a=$(ip -4 -o addr show dev "$n" 2>/dev/null | awk '{ print $4; exit }')
		tag=$(port_tag "$n")
		ma=$(manual_get ADDR "$tag")
		mg=$(manual_get GW "$tag")
		md=$(manual_get DNS "$tag")
		[ "$n" = "$NAT_WAN" ] && a="${a:--} (NAT port)"
		if [ "$r" = manual ] && [ -n "$ma$mg$md" ]; then
			cfg=
			[ -n "$ma" ] && cfg="$cfg addr=$ma"
			[ -n "$mg" ] && cfg="$cfg gw=$mg"
			[ -n "$md" ] && cfg="$cfg dns=$md"
			a="${a:--} (cfg:${cfg# })"
		fi
		printf '%-6s %-8s %-7s %-5s %s\n' "$n" "${lab:-?}" "$r" "$l" "${a:--}"
	done | sort -V
	echo "LAN bridge: $LAN_BR $(ip -4 -o addr show dev "$LAN_BR" 2>/dev/null | awk '{ print $4; exit }')"
	if [ -e /etc/xgs-wan-fw-off ] || [ "${MVP_WAN_FW:-1}" != 1 ]; then fw="off (mvp-wan-fw.sh enable)"
	else fw="on for the WAN ports:$(for w in $WAN_PORTS $(fw_extra); do printf ' %s' "$w"; done)"; fi
	echo "WAN firewall: $fw"
	echo "settings: $CONF (roles apply at start-up; a port switched by hand may differ until then)"
	exit 0
	;;
nat)
	[ "$#" -ge 2 ] || usage
	NOW=${3:-}
	[ "$(id -u)" = 0 ] || die "run as root"
	set_nat_port "$2" "$NOW"
	if [ -n "$NOW" ]; then manual_fw_refresh; fw_refresh
	else fw_notice "at the next power-on"
	fi
	exit 0
	;;
''|-h|--help) usage ;;
esac

[ "$#" -ge 2 ] || usage
ROLE=$2
case $ROLE in wan|lan|manual) ;; *) usage ;; esac
[ "$(id -u)" = 0 ] || die "run as root"
check_port "$1"
in_list "$P" "$STATIC_PORTS" && die "$P is the management port and is not changed here"
OLD=$(role_of "$P")
PTAG=$(port_tag "$P")
CONF_PORT_TAG=
CONF_MAN_ADDR=
CONF_MAN_GW=
CONF_MAN_DNS=

NOW=
CHAIN_NAT_PORT=
CHAIN_NAT_NOW=
shift 2
if [ "$ROLE" = manual ]; then
	CONF_PORT_TAG=$PTAG
	CONF_MAN_ADDR=$(manual_get ADDR "$PTAG")
	CONF_MAN_GW=$(manual_get GW "$PTAG")
	CONF_MAN_DNS=$(manual_get DNS "$PTAG")
	while [ "$#" -gt 0 ]; do
		case $1 in
		--now)
			[ -z "$NOW" ] || usage
			NOW=--now
			shift
			;;
		nat)
			[ "$#" -ge 2 ] || usage
			CHAIN_NAT_PORT=$2
			shift 2
			if [ "$#" -gt 0 ]; then
				[ "$1" = --now ] || usage
				CHAIN_NAT_NOW=--now
				shift
			fi
			[ "$#" -eq 0 ] || usage
			break
			;;
		--addr)
			[ "$#" -ge 2 ] || usage
			valid_addr "$2" || die "invalid --addr '$2' (need ipv4/cidr)"
			CONF_MAN_ADDR=$2
			shift 2
			;;
		--gw)
			[ "$#" -ge 2 ] || usage
			is_ipv4 "$2" || die "invalid --gw '$2' (need ipv4)"
			CONF_MAN_GW=$2
			shift 2
			;;
		--dns)
			[ "$#" -ge 2 ] || usage
			dns_raw=$2
			dns_ok=
			for ns in $(dns_words "$dns_raw"); do
				is_ipv4 "$ns" || die "invalid DNS '$ns' (need ipv4[,ipv4...])"
				dns_ok=1
			done
			[ -n "$dns_ok" ] || die "invalid --dns '$dns_raw' (empty)"
			CONF_MAN_DNS=$dns_raw
			shift 2
			;;
		*)
			usage
			;;
		esac
	done
else
	[ "$#" -le 4 ] || usage
	if [ "$#" -gt 0 ] && [ "$1" = --now ]; then
		NOW=--now
		shift
	fi
	if [ "$#" -gt 0 ]; then
		[ "$1" = nat ] || usage
		[ "$#" -ge 2 ] || usage
		CHAIN_NAT_PORT=$2
		shift 2
		if [ "$#" -gt 0 ]; then
			[ "$1" = --now ] || usage
			CHAIN_NAT_NOW=--now
			shift
		fi
		[ "$#" -eq 0 ] || usage
	fi
fi

WAN_PORTS=$(without "$P" "$WAN_PORTS")
LAN_PORTS=$(without "$P" "$LAN_PORTS")
case $ROLE in
wan) WAN_PORTS=$(echo $WAN_PORTS $P) ;;
lan) LAN_PORTS=$(echo $LAN_PORTS $P) ;;
esac
if [ "$ROLE" = manual ]; then
	eval "MVP_MANUAL_ADDR_$PTAG=\$CONF_MAN_ADDR MVP_MANUAL_GW_$PTAG=\$CONF_MAN_GW MVP_MANUAL_DNS_$PTAG=\$CONF_MAN_DNS"
fi
# a port that joins the LAN bridge cannot stay the NAT port: back to the first WAN port.
# A manual port can stay the NAT port; it is then written down so it is kept.
NAT_MOVED=
if [ "$ROLE" = manual ] && [ "$P" = "$NAT_WAN" ]; then
	NAT_SET=1
elif [ "$ROLE" = lan ] && [ "$P" = "$NAT_WAN" ]; then
	NAT_MOVED=1
	[ -n "$NOW" ] && /bin/sh "$HERE/mvp-nat.sh" stop >/dev/null 2>&1
	NAT_SET=
	NAT_WAN=${WAN_PORTS%% *}
fi
write_conf
echo "mvp-port-role: $P ($(label_of "$P")) was $OLD, is now $ROLE"
[ -n "$WAN_PORTS" ] || echo "mvp-port-role: WARNING: no WAN port is left"
[ -n "$NAT_MOVED" ] && echo "mvp-port-role: $P was the NAT port; NAT now goes out of ${NAT_WAN:-no port}"
[ "$ROLE" = wan ] && [ "$P" != "$NAT_WAN" ] &&
	echo "mvp-port-role: NAT still goes out of $NAT_WAN; to use this port: $0 nat $P"

if [ -z "$NOW" ]; then
	if [ "$ROLE" = manual ] && [ -n "$CONF_PORT_TAG" ]; then
		echo "mvp-port-role: manual settings saved for $P (use --now to apply now)"
	else
		echo "mvp-port-role: takes effect at the next power-on (or repeat with --now)"
	fi
	fw_notice "at the next power-on"
	exit 0
fi
stop_client "$P"
[ "$OLD" = wan ] && ip -4 addr flush dev "$P" scope global 2>/dev/null
ip link set "$P" up || die "$P: link up failed"
case $ROLE in
lan)
	ip -4 addr flush dev "$P" scope global 2>/dev/null
	[ -d "/sys/class/net/$LAN_BR" ] || die "$LAN_BR does not exist; applies at the next power-on"
	ip link set "$P" master "$LAN_BR" || die "$P: not added to $LAN_BR"
	;;
manual)
	apply_manual "$P" "$CONF_MAN_ADDR" "$CONF_MAN_GW" "$CONF_MAN_DNS"
	;;
wan)
	ip -4 addr flush dev "$P" scope global 2>/dev/null
	ip link set "$P" nomaster
	# named port: raises it and starts the DHCP client, nothing else is touched
	MVP_SETTLE_S=1 MVP_LINK_WAIT_S=3 /bin/sh "$HERE/mvp-bringup.sh" "$P" >/dev/null ||
		die "$P: DHCP client not started"
	;;
esac
if [ -n "$NAT_MOVED" ] && [ -n "$NAT_WAN" ] && nat_wanted; then
	/bin/sh "$HERE/mvp-nat.sh" start
fi
if [ -n "$CHAIN_NAT_PORT" ]; then
	set_nat_port "$CHAIN_NAT_PORT" "$CHAIN_NAT_NOW"
fi
manual_fw_refresh
fw_refresh
echo "mvp-port-role: applied now"
exit 0
