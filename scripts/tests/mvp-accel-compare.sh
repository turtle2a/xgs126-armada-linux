#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Validates the NPU firewall acceleration on live traffic: measures one running
# flow with acceleration off (host path expected), switches it on and measures
# again (fast path expected).
#
# Usage: 1. start ONE long transfer through the appliance from another host, e.g.
#              iperf3 -c <WAN-side server> -t 60
#        2. while it runs:  sudo /bin/sh mvp-accel-compare.sh [seconds]
#           (default 15 s per phase; the whole run takes about 2 x seconds + 10)
# Acceleration is left as it was found. The switch interrupts nothing: the flow
# moves between the kernel and the NPU while it runs.
# Result goes to the screen and to tests/logs/ (MVP_LOG_DIR to change).
set -u
SECS=${1:-15}
case $SECS in ''|*[!0-9]*) echo "usage: $0 [seconds]" >&2; exit 64 ;; esac
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
LOG_DIR=${MVP_LOG_DIR:-"$HERE/../../tests/logs"}
mkdir -p "$LOG_DIR" 2>/dev/null && LOG="$LOG_DIR/mvp-accel-compare-$(date +%Y%m%d-%H%M%S).log" || LOG=/dev/null
FP=/sys/module/mv7080_probe/parameters/fp_enable
[ -w "$FP" ] || { echo "FAIL: $FP missing: driver not loaded or no fast-path support" >&2; exit 2; }
ETHTOOL=$(command -v ethtool 2>/dev/null || true)
WAS=$(cat "$FP")

say() { echo "$*" | tee -a "$LOG"; }
ports() {	# front ports with link
	for p in /sys/class/net/mvp*; do
		[ "$(cat "$p/carrier" 2>/dev/null)" = 1 ] && echo "${p##*/}"
	done
}
linux_pkts() {	# packets Linux received on those ports
	t=0
	for n in $(ports); do
		t=$((t + $(cat "/sys/class/net/$n/statistics/rx_packets")))
	done
	echo "$t"
}
wire() {	# "octets frames" those ports received from the wire (NPU port counters)
	[ -n "$ETHTOOL" ] || { echo "0 0"; return; }
	for n in $(ports); do
		"$ETHTOOL" -S "$n" 2>/dev/null
	done | awk '$1 == "good_octets_received:" { o += $2 } $1 == "unicast_frames_received:" { f += $2 }
		    END { printf "%.0f %.0f\n", o, f }'
}
cpu() { awk '/^cpu / { print $2 + $3 + $4 + $7 + $8, $2 + $3 + $4 + $5 + $6 + $7 + $8 }' /proc/stat; }
conns() { awk '/^conn [0-9]/ { n++ } END { print n + 0 }' /sys/kernel/debug/*/fp_state 2>/dev/null; }

# sample <label>: sets R_MBIT R_WIRE R_LINUX R_CPU R_CONN
sample() {
	bl=$(linux_pkts); bw=$(wire); bc=$(cpu)
	sleep "$SECS"
	al=$(linux_pkts); aw=$(wire); ac=$(cpu)
	R_LINUX=$((al - bl))
	R_WIRE=$(echo "$bw $aw" | awk '{ printf "%.0f", $4 - $2 }')
	R_MBIT=$(echo "$bw $aw" | awk -v s="$SECS" '{ printf "%.0f", ($3 - $1) * 8 / s / 1000000 }')
	R_CPU=$(echo "$bc $ac" | awk '{ d = $4 - $2; printf "%d", d ? 100 * ($3 - $1) / d : 0 }')
	R_CONN=$(conns)
	say "== acceleration $1, ${SECS}s"
	say "   wire:  $R_WIRE frames received by the ports, about $R_MBIT Mbit/s"
	say "   Linux: $R_LINUX packets through the kernel, cpu busy $R_CPU%, connections held by the NPU: $R_CONN"
}
restore() { echo "$WAS" > "$FP"; }

say "mvp-accel-compare: $(date '+%F %T') build $(cat /sys/module/mv7080_probe/version 2>/dev/null || echo '?'), ${SECS}s per phase, ports with link: $(ports | tr '\n' ' '), acceleration was $([ "$WAS" = 1 ] && echo on || echo off)"
[ -n "$ETHTOOL" ] || say "note: ethtool not found, the wire rate cannot be measured"

echo 0 > "$FP" || { say "FAIL: could not switch acceleration off"; exit 2; }
sleep 3
b=$(linux_pkts); sleep 2; a=$(linux_pkts)
if [ $((a - b)) -lt 2000 ]; then
	restore
	say "RESULT: INCONCLUSIVE - no traffic is passing through the appliance ($((a - b)) packets in 2 s)."
	say "        Start a long transfer first (iperf3 -c <server> -t 60), then run this while it is flowing."
	exit 3
fi
sample OFF
OFF_MBIT=$R_MBIT; OFF_WIRE=$R_WIRE; OFF_LINUX=$R_LINUX; OFF_CPU=$R_CPU
echo 1 > "$FP" || { restore; say "FAIL: could not switch acceleration on"; exit 2; }
sleep 4
sample ON
ON_MBIT=$R_MBIT; ON_WIRE=$R_WIRE; ON_LINUX=$R_LINUX; ON_CPU=$R_CPU
restore

say "== Summary"
say "                      acceleration OFF    acceleration ON"
say "$(printf '   wire rate          %10s Mbit/s  %10s Mbit/s' "$OFF_MBIT" "$ON_MBIT")"
say "$(printf '   wire frames        %10s         %10s' "$OFF_WIRE" "$ON_WIRE")"
say "$(printf '   through Linux      %10s         %10s' "$OFF_LINUX" "$ON_LINUX")"
say "$(printf '   cpu busy           %9s%%         %9s%%' "$OFF_CPU" "$ON_CPU")"
HAVE_WIRE=0
[ "$OFF_WIRE" -gt 0 ] && HAVE_WIRE=1
if [ "$HAVE_WIRE" = 1 ] && [ "$ON_WIRE" -gt 0 ]; then
	say "   fast-path share with acceleration on: $(echo "$ON_WIRE $ON_LINUX" | awk '{ s = 100 * (1 - $2 / $1); if (s < 0) s = 0; printf "%.1f", s }')% of frames"
fi
say "   acceleration restored to: $([ "$WAS" = 1 ] && echo on || echo off)"

rc=0
MIN=$((SECS * 1000))	# at least ~1000 pps of test traffic
if [ "$OFF_LINUX" -lt "$MIN" ]; then
	say "RESULT: INCONCLUSIVE - the traffic stopped during the OFF phase"
	rc=3
elif [ "$ON_LINUX" -gt $((OFF_LINUX / 10)) ]; then
	say "RESULT: FAIL - with acceleration on the traffic still passed through Linux (host path)"
	rc=1
elif [ "$HAVE_WIRE" = 1 ] && [ "$ON_WIRE" -lt "$MIN" ]; then
	say "RESULT: INCONCLUSIVE - Linux saw almost nothing with acceleration on, but the ports show no traffic"
	say "        either: the transfer ended before the ON phase (use a longer one) or it stalled (check the sender)."
	rc=3
elif [ "$HAVE_WIRE" = 1 ]; then
	say "RESULT: PASS - off: host path, on: NPU fast path"
else
	say "RESULT: PASS if the sender kept its speed in the ON phase: Linux saw almost none of the traffic (fast path)."
	say "        (no port counters available to confirm the rate here)"
fi
[ "$LOG" = /dev/null ] || echo "log: $LOG"
exit "$rc"
