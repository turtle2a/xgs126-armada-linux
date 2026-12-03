#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Shows whether traffic through the appliance takes the host path (every packet
# through Linux) or is forwarded by the NPU (fast path). Read-only, no root needed.
#
# Usage: mvp-path-check.sh [seconds]     default 20
# Run it together with iperf3, or the result means nothing:
#   1. on a LAN host, start a transfer that lasts longer than the check, e.g.
#        iperf3 -c <WAN-side iperf3 server> -t 40
#   2. while it runs, on the appliance:
#        /bin/sh mvp-path-check.sh 20
# Fast path = high throughput in iperf3 with almost no packets seen by Linux here.
# Result goes to the screen and to tests/logs/ (MVP_LOG_DIR to change).
set -u
SECS=${1:-20}
case $SECS in ''|*[!0-9]*) echo "usage: $0 [seconds]" >&2; exit 64 ;; esac
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
LOG_DIR=${MVP_LOG_DIR:-"$HERE/../../tests/logs"}
mkdir -p "$LOG_DIR" 2>/dev/null && LOG="$LOG_DIR/mvp-path-check-$(date +%Y%m%d-%H%M%S).log" || LOG=/dev/null

pkts() {	# "name rx tx" per mvp port
	for p in /sys/class/net/mvp*; do
		[ -d "$p" ] || continue
		echo "${p##*/} $(cat "$p/statistics/rx_packets") $(cat "$p/statistics/tx_packets")"
	done
}
irqs() { awk '/mv7080-giu-db/ { n = 0; for (i = 2; i <= NF && $i ~ /^[0-9]+$/; i++) n += $i; t += n } END { print t + 0 }' /proc/interrupts; }
cpu() { awk '/^cpu / { print $2 + $3 + $4 + $7 + $8, $2 + $3 + $4 + $5 + $6 + $7 + $8 }' /proc/stat; }

{
	echo "mvp-path-check: $(date '+%F %T') build $(cat /sys/module/mv7080_probe/version 2>/dev/null || echo '?'), sampling ${SECS}s"
	echo "  iperf3 must be running through the appliance now, e.g. on a LAN host: iperf3 -c <WAN-side server> -t $((SECS + 20))"
	b=$(pkts); bi=$(irqs); bc=$(cpu)
	sleep "$SECS"
	a=$(pkts); ai=$(irqs); ac=$(cpu)
	total=$(printf '%s\n%s\n' "$b" "$a" | awk -v s="$SECS" '
		{ if ($1 in rx) { drx = $2 - rx[$1]; dtx = $3 - tx[$1]; t += drx
			if (drx + dtx > 0) printf "  %-6s rx +%d (%d pps)  tx +%d (%d pps)\n", $1, drx, drx / s, dtx, dtx / s }
		  else { rx[$1] = $2; tx[$1] = $3 } }
		END { print "TOTAL " t + 0 }')
	echo "$total" | grep -v '^TOTAL'
	rxp=$(echo "$total" | awk '/^TOTAL/ { print $2 }')
	echo "  rx interrupts: +$((ai - bi))"
	echo "$bc $ac" | awk '{ d = $4 - $2; printf "  cpu busy: %d%%\n", d ? 100 * ($3 - $1) / d : 0 }'
	pps=$((rxp / SECS))
	echo "  packets seen by Linux: $rxp in ${SECS}s ($pps pps)"
	if [ "$pps" -gt 5000 ]; then
		echo "RESULT: HOST PATH - the traffic is passing through Linux on the appliance."
	elif [ "$pps" -gt 50 ]; then
		echo "RESULT: light traffic through Linux; if the hosts report high throughput, the NPU is forwarding it (FAST PATH)."
	else
		echo "RESULT: almost nothing through Linux; with traffic flowing between the hosts this is the FAST PATH (or no traffic was running)."
	fi
} 2>&1 | tee "$LOG"
[ "$LOG" = /dev/null ] || echo "log: $LOG"
