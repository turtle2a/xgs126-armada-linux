#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Bring up the mv7080 front ports (mvpN) and request DHCP on the WAN ports with link.
# Uses busybox udhcpc only; NetworkManager is not involved.
#
# Usage: mvp-bringup.sh            all external ports up, DHCP on WAN ports with carrier
#        mvp-bringup.sh mvp3 ...   only the named ports
#        mvp-bringup.sh stop       stop the DHCP clients started here
# Env:   MVP_WAIT_S (90) wait for the ports to exist, MVP_LINK_WAIT_S (15) wait for link,
#        MVP_DHCP=0 to only raise the ports, MVP_WAN_PORTS ("mvp3 mvp1") get a DHCP client
#        and a default route. MVP_WAN_METRIC (1) is the route metric of the first WAN
#        port, the next one gets +10; the WAN is preferred over other default routes.
#        MVP_LAN_BRIDGE=0 skips the LAN bridge; MVP_LAN_BR (br-lan), MVP_LAN_PORTS
#        (mvp6..mvp13 = fascia Port1-8), MVP_LAN_ADDR (10.4.4.10/28),
#        MVP_LAN_STATIC_PORTS (mvp6 = fascia Port1): bridge members with no DHCP service.
#        MVP_NAT=0 (or the file /etc/xgs-nat-off) leaves NAT off; MVP_NAT_WAN picks the
#        NAT port (see mvp-nat.sh). MVP_ACCEL=0 (or the file /etc/xgs-accel-off) leaves the
#        NPU firewall acceleration off. MVP_WAN_FW=0 (or the file /etc/xgs-wan-fw-off)
#        leaves the WAN firewall off (see mvp-wan-fw.sh).
#        Manual ports get the address, gateway and DNS stored for them by
#        mvp-port-role.sh (MVP_MANUAL_APPLY=0 leaves them unset).
#        All of these can be set in /etc/xgs-mv7080.conf.
set -u
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
[ -r /etc/xgs-mv7080.conf ] && . /etc/xgs-mv7080.conf
LEASE_SCRIPT=${MVP_LEASE_SCRIPT:-"$HERE/mvp-udhcpc.sh"}
# Port roles: WAN = fascia Port10 (mvp3), optional WAN2 = fascia Port9 (mvp1);
# every other external port is a LAN port (raised, no DHCP client).
WAN_PORTS=${MVP_WAN_PORTS:-"mvp3 mvp1"}
# LAN: fascia Port1-8 share one bridge; its address is the fixed management/gateway
# address and the local Kea server hands out the rest of the subnet on it.
LAN_BR=${MVP_LAN_BR:-br-lan}
LAN_PORTS=${MVP_LAN_PORTS:-"mvp6 mvp7 mvp8 mvp9 mvp10 mvp11 mvp12 mvp13"}
LAN_ADDR=${MVP_LAN_ADDR:-10.4.4.10/28}
# fascia Port1 is the fixed-address management port: DHCP requests arriving there are dropped
LAN_STATIC_PORTS=${MVP_LAN_STATIC_PORTS:-mvp6}
RUN=/run/xgs-mv7080
BB=$(command -v busybox) || BB=
log() { echo "mvp-bringup: $*"; logger -t xgs-mv7080-mvp "$*" 2>/dev/null; }

stop_clients() {
	for f in "$RUN"/udhcpc-*.pid; do
		[ -f "$f" ] || continue
		pid=$(cat "$f" 2>/dev/null)
		[ -n "$pid" ] && kill "$pid" 2>/dev/null
		rm -f -- "$f"
	done
}

lan_bridge() {
	[ -d "/sys/class/net/$LAN_BR" ] || ip link add name "$LAN_BR" type bridge stp_state 0 forward_delay 0 ||
		{ log "$LAN_BR: create failed"; return 1; }
	members=
	for n in $LAN_PORTS; do
		[ -d "/sys/class/net/$n" ] || continue
		for w in $WAN_PORTS; do [ "$w" = "$n" ] && continue 2; done
		ip link set "$n" master "$LAN_BR" 2>/dev/null && members="$members $n" || log "$n: not added to $LAN_BR"
	done
	# a bridge with no linked port has no carrier and Kea will not open a socket on it;
	# a dummy member keeps the bridge running whether or not a LAN cable is in
	keep="$LAN_BR-keep"
	[ -d "/sys/class/net/$keep" ] || ip link add name "$keep" type dummy 2>/dev/null
	ip link set "$keep" master "$LAN_BR" 2>/dev/null && ip link set "$keep" up ||
		log "$keep: dummy member failed, $LAN_BR is down until a LAN port has link"
	ip link set "$LAN_BR" up
	ip addr replace "$LAN_ADDR" dev "$LAN_BR"
	log "$LAN_BR: $LAN_ADDR, members:$members"
	for n in $LAN_STATIC_PORTS; do
		[ -d "/sys/class/net/$n" ] || continue
		tc qdisc replace dev "$n" clsact 2>/dev/null &&
			tc filter replace dev "$n" ingress pref 1 handle 1 protocol ip flower ip_proto udp dst_port 67 action drop 2>/dev/null &&
			log "$n: static-only port, DHCP requests dropped" || log "$n: DHCP drop filter failed"
	done
	# Kea cannot open its socket before the bridge exists
	sleep 1
	# the service is kea-dhcp4-server on Debian/Ubuntu, kea-dhcp4 on Fedora/RHEL
	for kea in kea-dhcp4-server kea-dhcp4; do
		systemctl is-enabled "$kea" >/dev/null 2>&1 || continue
		systemctl restart "$kea" >/dev/null 2>&1 &&
			log "$kea restarted on $LAN_BR" || log "$kea restart failed"
		break
	done
}

if [ "${1:-}" = stop ]; then
	stop_clients
	exit 0
fi

t=0
while [ "$t" -lt "${MVP_WAIT_S:-90}" ] && ! ls /sys/class/net/mvp* >/dev/null 2>&1; do
	sleep 1
	t=$((t + 1))
done

# The driver registers the ports one by one (about one a second); started too early,
# this script would miss the later ones (and leave them out of the LAN bridge):
# wait until the count has not changed for MVP_SETTLE_S (8) seconds.
last=-1
same=0
while [ "$t" -lt "${MVP_WAIT_S:-90}" ] && [ "$same" -lt "${MVP_SETTLE_S:-8}" ]; do
	cnt=$(ls -d /sys/class/net/mvp* 2>/dev/null | wc -l)
	if [ "$cnt" = "$last" ]; then same=$((same + 1)); else same=0; last=$cnt; fi
	sleep 1
	t=$((t + 1))
done

# internal (non-cage) ports are named by the driver at registration
INTERNAL=$(dmesg 2>/dev/null | sed -n 's/.* \(mvp[0-9]*\): nwa: tag=.* is fascia internal.*/\1/p' | sort -u)

if [ "$#" -gt 0 ]; then
	PORTS=$*
else
	PORTS=
	for p in /sys/class/net/mvp*; do
		[ -d "$p" ] || continue
		n=${p##*/}
		case " $(echo $INTERNAL) " in *" $n "*) continue ;; esac
		PORTS="$PORTS $n"
	done
fi
[ -n "$PORTS" ] || { log "no mvp ports found"; exit 1; }

for n in $PORTS; do
	ip link set "$n" up 2>/dev/null || log "$n: link up failed"
done
log "admin-up:$PORTS"
[ "$#" -eq 0 ] && [ "${MVP_LAN_BRIDGE:-1}" = 1 ] && lan_bridge
if [ "$#" -eq 0 ] && [ "${MVP_NAT:-1}" = 1 ] && [ ! -e /etc/xgs-nat-off ] && [ -f "$HERE/mvp-nat.sh" ]; then
	MVP_NAT_WAN=${MVP_NAT_WAN:-${WAN_PORTS%% *}} MVP_NAT_LAN=$LAN_BR sh "$HERE/mvp-nat.sh" start ||
		log "NAT not applied"
fi
# WAN firewall: closes the appliance and the LAN to connections started from the WAN.
# MVP_WAN_FW=0 or the file /etc/xgs-wan-fw-off leaves it off (mvp-wan-fw.sh disable|enable).
if [ "$#" -eq 0 ] && [ "${MVP_WAN_FW:-1}" = 1 ] && [ -f "$HERE/mvp-wan-fw.sh" ]; then
	sh "$HERE/mvp-wan-fw.sh" start || log "WAN firewall not applied"
fi
# Manual ports: the address, gateway and DNS stored by mvp-port-role.sh are set again.
# Ports with nothing stored are left alone.
if [ "$#" -eq 0 ] && [ "${MVP_MANUAL_APPLY:-1}" = 1 ] && [ -f "$HERE/mvp-port-role.sh" ]; then
	sh "$HERE/mvp-port-role.sh" apply || log "manual port settings not applied"
fi
# Firewall acceleration (NPU fast path) on at start-up. MVP_ACCEL=0 or the file
# /etc/xgs-accel-off leaves it off; "accel.sh enable|disable" changes it at runtime.
FP_EN=/sys/module/mv7080_probe/parameters/fp_enable
if [ "$#" -eq 0 ] && [ "${MVP_ACCEL:-1}" = 1 ] && [ ! -e /etc/xgs-accel-off ]; then
	if [ -w "$FP_EN" ]; then
		if echo 1 > "$FP_EN"; then log "firewall acceleration enabled"; else log "firewall acceleration NOT enabled (write failed)"; fi
	else
		log "firewall acceleration not available in this driver build"
	fi
fi
[ "${MVP_DHCP:-1}" = 1 ] || exit 0
[ -f "$LEASE_SCRIPT" ] && [ ! -x "$LEASE_SCRIPT" ] && chmod +x "$LEASE_SCRIPT"
[ -n "$BB" ] && [ -x "$LEASE_SCRIPT" ] || { log "busybox or $LEASE_SCRIPT missing, DHCP skipped"; exit 0; }

mkdir -p "$RUN"
sleep "${MVP_LINK_WAIT_S:-15}"
for n in $PORTS; do
	metric=
	i=0
	for w in $WAN_PORTS; do
		[ "$w" = "$n" ] && metric=$((${MVP_WAN_METRIC:-1} + 10 * i))
		i=$((i + 1))
	done
	[ -n "$metric" ] || continue	# LAN port
	[ "$(cat "/sys/class/net/$n/carrier" 2>/dev/null)" = 1 ] || { log "$n: WAN port has no link, DHCP skipped"; continue; }
	pidf="$RUN/udhcpc-$n.pid"
	if [ -f "$pidf" ] && kill -0 "$(cat "$pidf")" 2>/dev/null; then
		log "$n: DHCP client already running"
		continue
	fi
	# -b: go to the background and keep trying; renews the lease itself
	MVP_IS_WAN=1 MVP_ROUTE_METRIC=$metric "$BB" udhcpc -i "$n" -b -S -p "$pidf" -s "$LEASE_SCRIPT" >/dev/null 2>&1 &
	log "$n: WAN link up, DHCP client started (route metric $metric)"
done
exit 0
