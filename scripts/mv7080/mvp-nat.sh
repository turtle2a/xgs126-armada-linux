#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Optional NAT: masquerade the LAN bridge out of a WAN port and enable forwarding.
#
# Usage: mvp-nat.sh start|stop|status
# Env:   MVP_NAT_WAN (mvp3 = fascia Port10; e.g. mvp1 = Port9), MVP_NAT_LAN (br-lan)
#        (also read from /etc/xgs-mv7080.conf). mvp-bringup.sh runs "start" at boot
#        unless MVP_NAT=0 or /etc/xgs-nat-off exists.
set -u
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
[ -r /etc/xgs-mv7080.conf ] && . /etc/xgs-mv7080.conf
WAN=${MVP_NAT_WAN:-mvp3}
LAN=${MVP_NAT_LAN:-br-lan}
TAG=xgs-mv7080-nat
log() { echo "mvp-nat: $*"; logger -t xgs-mv7080-nat "$*" 2>/dev/null; }

if command -v iptables >/dev/null 2>&1; then BACKEND=iptables
elif command -v nft >/dev/null 2>&1; then BACKEND=nft
else echo "mvp-nat: neither iptables nor nft found" >&2; exit 1
fi

# forward accepts are inserted first, ahead of any default-drop policy rules
ipt_add() {
	iptables -t nat -A POSTROUTING -o "$WAN" -m comment --comment "$TAG" -j MASQUERADE &&
	iptables -I FORWARD -i "$LAN" -o "$WAN" -m comment --comment "$TAG" -j ACCEPT &&
	iptables -I FORWARD -i "$WAN" -o "$LAN" -m conntrack --ctstate ESTABLISHED,RELATED -m comment --comment "$TAG" -j ACCEPT
}

stop_rules() {
	if [ "$BACKEND" = iptables ]; then
		while iptables -t nat -D POSTROUTING -o "$WAN" -m comment --comment "$TAG" -j MASQUERADE 2>/dev/null; do :; done
		while iptables -D FORWARD -i "$LAN" -o "$WAN" -m comment --comment "$TAG" -j ACCEPT 2>/dev/null; do :; done
		while iptables -D FORWARD -i "$WAN" -o "$LAN" -m conntrack --ctstate ESTABLISHED,RELATED -m comment --comment "$TAG" -j ACCEPT 2>/dev/null; do :; done
	else
		nft delete table ip xgs_mv7080_nat 2>/dev/null
	fi
	return 0
}

case ${1:-} in
start)
	[ -d "/sys/class/net/$WAN" ] || { log "WAN $WAN not present"; exit 1; }
	[ -d "/sys/class/net/$LAN" ] || { log "LAN $LAN not present (run mvp-bringup.sh first)"; exit 1; }
	stop_rules
	if [ "$BACKEND" = iptables ]; then
		ipt_add || { log "iptables rules failed"; stop_rules; exit 1; }
	else
		nft -f - <<EOF || { log "nft rules failed"; exit 1; }
table ip xgs_mv7080_nat {
	chain postrouting {
		type nat hook postrouting priority srcnat; policy accept;
		oifname "$WAN" masquerade
	}
	chain forward {
		type filter hook forward priority filter; policy accept;
		iifname "$LAN" oifname "$WAN" accept
		iifname "$WAN" oifname "$LAN" ct state established,related accept
	}
}
EOF
	fi
	sysctl -qw net.ipv4.ip_forward=1
	log "on: $LAN -> $WAN masquerade ($BACKEND), ip_forward=1"
	;;
stop)
	stop_rules
	log "off: rules removed (ip_forward left as it is)"
	;;
status)
	echo "backend=$BACKEND wan=$WAN lan=$LAN ip_forward=$(cat /proc/sys/net/ipv4/ip_forward)"
	if [ "$BACKEND" = iptables ]; then
		iptables -t nat -S POSTROUTING | grep -- "$TAG"
		iptables -S FORWARD | grep -- "$TAG"
	else
		nft list table ip xgs_mv7080_nat 2>/dev/null
	fi
	;;
*) echo "usage: $0 start|stop|status" >&2; exit 64 ;;
esac
exit 0
