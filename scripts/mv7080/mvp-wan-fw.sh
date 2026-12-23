#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# WAN firewall: closes the appliance and the LAN to connections started from
# the WAN side. Only packets arriving on a WAN port are looked at; the LAN
# bridge, the management ports and the NPU control link are not touched.
#
# Usage: mvp-wan-fw.sh start|stop|status     apply, remove or show the rules
#        mvp-wan-fw.sh disable|enable        remove and keep off across reboots
#                                            (/etc/xgs-wan-fw-off), or back on
# On a WAN port, in: replies to traffic the appliance started, ping, and the
# DHCP client are accepted; everything else is dropped. Through to the LAN:
# only replies to connections started from the LAN. IPv4 and IPv6. Packets
# from the WAN that claim a LAN source address are dropped as forged.
# WAN ports are MVP_WAN_PORTS in /etc/xgs-mv7080.conf ("mvp3 mvp1"), as set by
# mvp-port-role.sh, and the manual ports it lists in MVP_WAN_FW_EXTRA (a manual
# port that is the NAT port or has a gateway). mvp-bringup.sh runs "start" at
# boot unless MVP_WAN_FW=0 or /etc/xgs-wan-fw-off exists. To let a service in
# from the WAN, add your own accept rule to the chain XGS-WAN-IN (or
# XGS-WAN-FWD for a forwarded port).
set -u
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
OFF=/etc/xgs-wan-fw-off
[ -r /etc/xgs-mv7080.conf ] && . /etc/xgs-mv7080.conf
WAN_PORTS=${MVP_WAN_PORTS:-"mvp3 mvp1"}
WAN_PORTS=$(echo $WAN_PORTS ${MVP_WAN_FW_EXTRA:-})
LAN_ADDR=${MVP_LAN_ADDR:-10.4.4.10/28}
log() { echo "mvp-wan-fw: $*"; logger -t xgs-mv7080-fw "$*" 2>/dev/null; }

if command -v iptables >/dev/null 2>&1; then BACKEND=iptables
elif command -v nft >/dev/null 2>&1; then BACKEND=nft
else echo "mvp-wan-fw: neither iptables nor nft found" >&2; exit 1
fi
V6=
[ "$BACKEND" = iptables ] && command -v ip6tables >/dev/null 2>&1 && V6=ip6tables

# remove our jumps (whatever port they name) and our chains
ipt_clear() {
	for hc in "INPUT XGS-WAN-IN" "FORWARD XGS-WAN-FWD"; do
		hook=${hc% *}
		chain=${hc#* }
		"$1" -S "$hook" 2>/dev/null | grep -- "-j $chain\$" | sed 's/^-A /-D /' | while IFS= read -r rule; do
			# shellcheck disable=SC2086
			"$1" $rule 2>/dev/null
		done
		"$1" -F "$chain" 2>/dev/null
		"$1" -X "$chain" 2>/dev/null
	done
	return 0
}
ipt_apply() {	# $1 = iptables or ip6tables
	t=$1
	ipt_clear "$t"
	"$t" -N XGS-WAN-IN && "$t" -N XGS-WAN-FWD || return 1
	if [ "$t" = iptables ]; then
		# a packet from the WAN that claims a LAN source address is forged
		"$t" -A XGS-WAN-IN -s "$LAN_ADDR" -j DROP && "$t" -A XGS-WAN-FWD -s "$LAN_ADDR" -j DROP || return 1
	fi
	"$t" -A XGS-WAN-IN -m conntrack --ctstate ESTABLISHED,RELATED -j ACCEPT || return 1
	if [ "$t" = iptables ]; then
		"$t" -A XGS-WAN-IN -p icmp --icmp-type echo-request -j ACCEPT &&
		"$t" -A XGS-WAN-IN -p udp --dport 68 -j ACCEPT || return 1
	else
		# neighbour discovery and router advertisements are ICMPv6
		"$t" -A XGS-WAN-IN -p ipv6-icmp -j ACCEPT &&
		"$t" -A XGS-WAN-IN -p udp --dport 546 -j ACCEPT || return 1
	fi
	"$t" -A XGS-WAN-IN -j DROP || return 1
	# replies go back to the rules that follow (NAT accepts); new traffic stops here
	"$t" -A XGS-WAN-FWD -m conntrack --ctstate ESTABLISHED,RELATED -j RETURN &&
	"$t" -A XGS-WAN-FWD -j DROP || return 1
	for w in $WAN_PORTS; do
		"$t" -I INPUT -i "$w" -j XGS-WAN-IN && "$t" -I FORWARD -i "$w" -j XGS-WAN-FWD || return 1
	done
}
nft_apply() {
	set=
	for w in $WAN_PORTS; do set="$set${set:+, }\"$w\""; done
	# nft wants the network address, not a host address with a prefix
	LAN_NET=$(ip -4 route show dev "${MVP_LAN_BR:-br-lan}" scope link 2>/dev/null | awk '{ print $1; exit }')
	[ -n "$LAN_NET" ] || LAN_NET=${LAN_ADDR%/*}
	nft delete table inet xgs_mv7080_wanfw 2>/dev/null
	nft -f - <<NFT
table inet xgs_mv7080_wanfw {
	chain input {
		type filter hook input priority filter; policy accept;
		iifname != { $set } return
		ip saddr $LAN_NET drop
		ct state established,related accept
		icmp type echo-request accept
		meta l4proto ipv6-icmp accept
		udp dport { 68, 546 } accept
		drop
	}
	chain forward {
		type filter hook forward priority filter; policy accept;
		iifname != { $set } return
		ip saddr $LAN_NET drop
		ct state established,related accept
		drop
	}
}
NFT
}
stop_rules() {
	if [ "$BACKEND" = iptables ]; then
		ipt_clear iptables
		[ -n "$V6" ] && ipt_clear "$V6"
	else
		nft delete table inet xgs_mv7080_wanfw 2>/dev/null
	fi
	return 0
}
start_rules() {
	[ -n "$WAN_PORTS" ] || { log "no WAN port set; nothing applied"; return 0; }
	if [ "$BACKEND" = iptables ]; then
		ipt_apply iptables || { log "iptables rules failed; removed again"; stop_rules; return 1; }
		if [ -n "$V6" ]; then
			ipt_apply "$V6" || { log "ip6tables rules failed; IPv6 is NOT filtered"; ipt_clear "$V6"; }
		else
			log "ip6tables not found; IPv6 is NOT filtered"
		fi
	else
		nft_apply || { log "nft rules failed"; return 1; }
	fi
	log "on: WAN ports $WAN_PORTS closed to new inbound connections ($BACKEND)"
}

case ${1:-} in
start)
	if [ -e "$OFF" ]; then log "switched off ($OFF exists); nothing applied"; exit 0; fi
	start_rules || exit 1
	;;
stop)
	stop_rules
	log "off: rules removed"
	;;
enable)
	rm -f -- "$OFF" || exit 1
	start_rules || exit 1
	;;
disable)
	: > "$OFF" || exit 1
	stop_rules
	log "off: rules removed; stays off across reboots ($OFF)"
	;;
status)
	if [ -e "$OFF" ]; then boot="off ($OFF exists)"
	elif [ "${MVP_WAN_FW:-1}" != 1 ]; then boot="off (MVP_WAN_FW=${MVP_WAN_FW} in /etc/xgs-mv7080.conf)"
	else boot=on
	fi
	echo "mvp-wan-fw: at start-up $boot; backend=$BACKEND; WAN ports: $WAN_PORTS"
	if [ "$BACKEND" = iptables ]; then
		iptables -S INPUT | grep -- '-j XGS-WAN-IN$'
		iptables -S FORWARD | grep -- '-j XGS-WAN-FWD$'
		iptables -S XGS-WAN-IN 2>/dev/null
		iptables -S XGS-WAN-FWD 2>/dev/null
		[ -n "$V6" ] && "$V6" -S INPUT | grep -- '-j XGS-WAN-IN$' | sed 's/^/ipv6: /'
	else
		nft list table inet xgs_mv7080_wanfw 2>/dev/null
	fi
	if [ "$BACKEND" = iptables ] && ! iptables -S INPUT 2>/dev/null | grep -q -- '-j XGS-WAN-IN$'; then
		echo "mvp-wan-fw: NOT ACTIVE now"
	fi
	;;
*) echo "usage: $0 start|stop|status|enable|disable" >&2; exit 64 ;;
esac
exit 0
