#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Firewall-acceleration (NPU fast path) status for the mv7080 appliance.
#
# Usage: accel.sh show|status     read-only status report (default); the last lines use
#                                 the wording of "system firewall-acceleration show"
#        accel.sh enable|disable  switch the fast path (needs a driver build with
#                                 fast-path support; reports "not available" otherwise)
# Three actions: disable, enable, show.
# "show" changes nothing. Run it with sudo for the full report (driver log lines);
# without root those items are read from the boot snapshot or shown as "skip".
# Exit: 0 = acceleration active, 1 = not active, 2 = not available / error.
set -u
ACT=${1:-show}
MOD=mv7080_probe
P=/sys/module/$MOD/parameters
SNAP=${MV7080_DMESG_SNAP:-/var/log/xgs-mv7080-dmesg.log}
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

row() { printf '  %-30s %s\n' "$1" "$2"; }
klog() {	# driver log: live when root, else the boot snapshot
	if [ "$(id -u)" = 0 ]; then dmesg 2>/dev/null; else cat "$SNAP" 2>/dev/null; fi
}
has_fp() { [ -e "$P/fp_enable" ]; }

case $ACT in
enable|disable)
	[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 2; }
	if ! has_fp; then
		echo "Firewall Acceleration cannot be ${ACT}d: driver build $(cat /sys/module/$MOD/version 2>/dev/null || echo '?') has no fast-path support."
		exit 2
	fi
	echo "Warning: changing firewall acceleration interrupts traffic. Plan the downtime."
	[ "$ACT" = enable ] && v=1 || v=0
	echo "$v" > "$P/fp_enable" || { echo "write to $P/fp_enable failed" >&2; exit 2; }
	exec /bin/sh "$0" show
	;;
show|status) ;;
*) echo "usage: $0 show|status|enable|disable" >&2; exit 64 ;;
esac

echo "== mv7080 NPU / firewall acceleration status  $(date '+%F %T')"

echo "Driver"
if [ -d "/sys/module/$MOD" ]; then
	row "module" "loaded, build $(cat /sys/module/$MOD/version 2>/dev/null || echo '?')"
else
	row "module" "NOT LOADED"
	echo "Firewall Acceleration is Not Loaded."
	exit 2
fi

echo "NPU (SoC)"
LOGTXT=$(klog)
if [ -n "$LOGTXT" ]; then
	echo "$LOGTXT" | grep -q 'CC_PF_ENABLE ret=0' && row "data path (PF)" "enabled" || row "data path (PF)" "not confirmed"
	nq=$(echo "$LOGTXT" | grep -c 'CC_PF_INGRESS_DATA_Q_ADD ret=0')
	row "rx rings armed" "$nq"
	if echo "$LOGTXT" | grep -q 'rpc: configured'; then
		row "RPC facility" "configured ($(echo "$LOGTXT" | sed -n 's/.*rpc: \(h2t dbell.*\)/\1/p' | tail -1))"
	else
		row "RPC facility" "not configured yet (comes up when the first port is opened)"
	fi
	lif=$(echo "$LOGTXT" | grep 'rpc: LIF add' | grep -c 'ret=0 pport_update ret=0')
	row "interfaces known to the NPU" "$lif (LIF + port tag registered)"
else
	row "driver log" "skip (run with sudo, or wait for $SNAP)"
fi
[ -d /sys/class/net/mvmgmt0 ] && row "control link mvmgmt0" "$(cat /sys/class/net/mvmgmt0/operstate 2>/dev/null)" || row "control link mvmgmt0" "absent"
irq=$(awk '/mv7080-giu-db/ { for (i = 2; i <= NF && $i ~ /^[0-9]+$/; i++) t += $i } END { print t + 0 }' /proc/interrupts)
row "rx interrupts since boot" "$irq"

echo "Ports"
up=0; linked=0; tot=0
for d in /sys/class/net/mvp*; do
	[ -d "$d" ] || continue
	tot=$((tot + 1))
	case $(cat "$d/flags" 2>/dev/null) in *[13579bdf]) up=$((up + 1)) ;; esac
	[ "$(cat "$d/carrier" 2>/dev/null)" = 1 ] && { linked=$((linked + 1)); LINKS="${LINKS:-} ${d##*/}"; }
done
row "front ports" "$tot present, $up up, $linked with link:${LINKS:- none}"
[ -d /sys/class/net/br-lan ] && row "LAN bridge" "br-lan $(ip -4 -o addr show dev br-lan 2>/dev/null | awk '{print $4}' | head -1)" || row "LAN bridge" "absent"

echo "Acceleration"
rc=1
if has_fp; then
	cfg=$(cat "$P/fp_enable" 2>/dev/null)
	case $cfg in 1|Y) row "configuration" "enabled" ;; *) row "configuration" "disabled" ;; esac
	st=$(cat /sys/kernel/debug/*/fp_state 2>/dev/null)
	if [ -n "$st" ]; then
		row "NPU fast-path state" "$(echo "$st" | sed -n 's/^state: //p')"
		echo "$st" | sed 1d | sed 's/^/    /'
		case $st in "state: active"*) rc=0 ;; esac
	else
		row "NPU fast-path state" "not readable (run with sudo)"
	fi
else
	row "configuration" "not available in this driver build"
	row "NPU fast-path state" "not programmed: all traffic takes the host path through Linux"
fi
PC=$HERE/mvp-path-check.sh
[ -f "$PC" ] || PC=$HERE/../tests/mvp-path-check.sh
row "traffic check" "$PC (run while traffic is flowing)"

if has_fp; then
	case $cfg in
	1|Y) echo "Firewall Acceleration is Enabled in Configuration." ;;
	*) echo "Firewall Acceleration is Disabled in Configuration." ;;
	esac
	[ "$rc" = 0 ] && echo "Firewall Acceleration is Loaded." || echo "Firewall Acceleration is Not Loaded."
else
	echo "Firewall Acceleration is Not Available (driver has no fast-path support yet)."
	rc=2
fi
exit $rc
