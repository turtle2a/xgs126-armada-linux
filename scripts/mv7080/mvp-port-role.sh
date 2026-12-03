#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Optional: choose the role of a front port (WAN, LAN or manual) and the NAT port.
#
# Usage: mvp-port-role.sh status
#        mvp-port-role.sh <port> wan|lan|manual [--now]
#        mvp-port-role.sh nat <port> [--now]
#   <port>  mvpN or the fascia name: Port2 ... Port12, PoE1, PoE2, F1, F2
#   wan     DHCP client and default route on the port. It is added after the
#           existing WAN ports, so its route is used when theirs is absent.
#   lan     member of the LAN bridge, served by the LAN DHCP server
#   manual  raised and otherwise left alone, for settings made by hand
#   nat     the WAN port the LAN is masqueraded out of (one port at a time)
# The choice is written to /etc/xgs-mv7080.conf (the old file is kept as .bak)
# and used by mvp-bringup.sh at every start-up. Without --now nothing changes
# until the next power-on. With --now the port is switched at once; traffic on
# that port is interrupted. Port 1 (management) cannot be changed here.
# The WAN firewall (mvp-wan-fw.sh) follows the list of WAN ports: a port made a
# WAN port is closed to connections from outside, a port made a LAN or manual
# port is no longer filtered.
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
usage() { echo "usage: $0 status | <port> wan|lan|manual [--now] | nat <port> [--now]" >&2; exit 64; }
in_list() { case " $2 " in *" $1 "*) return 0 ;; esac; return 1; }
without() { o=; for x in $2; do [ "$x" = "$1" ] || o="$o $x"; done; echo $o; }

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
write_conf() {
	[ -f "$CONF" ] && { cp -p "$CONF" "$CONF.bak" || die "cannot back up $CONF"; }
	tmp=$(mktemp "$CONF.XXXXXX") || die "cannot write next to $CONF"
	{
		[ -f "$CONF" ] && grep -vE '^[[:space:]]*(MVP_WAN_PORTS|MVP_LAN_PORTS|MVP_NAT_WAN)=' "$CONF"
		echo "MVP_WAN_PORTS=\"$WAN_PORTS\""
		echo "MVP_LAN_PORTS=\"$LAN_PORTS\""
		[ -n "$NAT_SET" ] && echo "MVP_NAT_WAN=$NAT_WAN"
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

case ${1:-} in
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
		[ "$r" = wan ] && [ "$n" = "$NAT_WAN" ] && a="${a:--} (NAT port)"
		printf '%-6s %-8s %-7s %-5s %s\n' "$n" "${lab:-?}" "$r" "$l" "${a:--}"
	done | sort -V
	echo "LAN bridge: $LAN_BR $(ip -4 -o addr show dev "$LAN_BR" 2>/dev/null | awk '{ print $4; exit }')"
	if [ -e /etc/xgs-wan-fw-off ] || [ "${MVP_WAN_FW:-1}" != 1 ]; then fw="off (mvp-wan-fw.sh enable)"
	else fw="on for the WAN ports:$(for w in $WAN_PORTS; do printf ' %s' "$w"; done)"; fi
	echo "WAN firewall: $fw"
	echo "settings: $CONF (roles apply at start-up; a port switched by hand may differ until then)"
	exit 0
	;;
nat)
	[ "$#" -ge 2 ] || usage
	NOW=${3:-}
	[ -z "$NOW" ] || [ "$NOW" = --now ] || usage
	[ "$(id -u)" = 0 ] || die "run as root"
	check_port "$2"
	in_list "$P" "$WAN_PORTS" || die "$P is not a WAN port; first run: $0 $2 wan"
	[ -n "$NOW" ] && /bin/sh "$HERE/mvp-nat.sh" stop >/dev/null 2>&1
	NAT_WAN=$P
	NAT_SET=1
	write_conf
	echo "mvp-port-role: NAT port is $P ($(label_of "$P"))"
	if [ -z "$NOW" ]; then echo "mvp-port-role: takes effect at the next power-on"
	elif nat_wanted; then /bin/sh "$HERE/mvp-nat.sh" start
	else echo "mvp-port-role: NAT is switched off; nothing applied now"
	fi
	exit 0
	;;
''|-h|--help) usage ;;
esac

[ "$#" -ge 2 ] || usage
ROLE=$2
NOW=${3:-}
[ -z "$NOW" ] || [ "$NOW" = --now ] || usage
case $ROLE in wan|lan|manual) ;; *) usage ;; esac
[ "$(id -u)" = 0 ] || die "run as root"
check_port "$1"
in_list "$P" "$STATIC_PORTS" && die "$P is the management port and is not changed here"
OLD=$(role_of "$P")

WAN_PORTS=$(without "$P" "$WAN_PORTS")
LAN_PORTS=$(without "$P" "$LAN_PORTS")
case $ROLE in
wan) WAN_PORTS=$(echo $WAN_PORTS $P) ;;
lan) LAN_PORTS=$(echo $LAN_PORTS $P) ;;
esac
# a port that stops being a WAN port cannot stay the NAT port: back to the first WAN port
NAT_MOVED=
if [ "$ROLE" != wan ] && [ "$P" = "$NAT_WAN" ]; then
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
	echo "mvp-port-role: takes effect at the next power-on (or repeat with --now)"
	exit 0
fi
stop_client "$P"
[ "$OLD" = wan ] && ip -4 addr flush dev "$P" scope global 2>/dev/null
ip link set "$P" up || die "$P: link up failed"
case $ROLE in
lan)
	[ -d "/sys/class/net/$LAN_BR" ] || die "$LAN_BR does not exist; applies at the next power-on"
	ip link set "$P" master "$LAN_BR" || die "$P: not added to $LAN_BR"
	;;
manual)
	ip link set "$P" nomaster
	;;
wan)
	ip link set "$P" nomaster
	# named port: raises it and starts the DHCP client, nothing else is touched
	MVP_SETTLE_S=1 MVP_LINK_WAIT_S=3 /bin/sh "$HERE/mvp-bringup.sh" "$P" >/dev/null ||
		die "$P: DHCP client not started"
	;;
esac
if [ -n "$NAT_MOVED" ] && [ -n "$NAT_WAN" ] && nat_wanted; then
	/bin/sh "$HERE/mvp-nat.sh" start
fi
# the WAN firewall follows the list of WAN ports
if [ "${MVP_WAN_FW:-1}" = 1 ] && [ -f "$HERE/mvp-wan-fw.sh" ]; then
	/bin/sh "$HERE/mvp-wan-fw.sh" start >/dev/null || echo "mvp-port-role: WARNING: WAN firewall not refreshed"
fi
echo "mvp-port-role: applied now"
exit 0
