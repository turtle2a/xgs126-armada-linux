<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Test scripts

Run with `/bin/sh`; usage is at the top of each file.

## For users

Both need iperf3 running through the appliance while they run:

1. On a LAN host: `iperf3 -c <WAN-side iperf3 server> -t 40`
2. While it runs, on the appliance: `/bin/sh mvp-path-check.sh 20`

If the sending host uses the BBR congestion control, iperf3 shows a
one-second dip every 10 s. That is BBR, not the appliance. For a steady
reading add `-C cubic` to the iperf3 command.

| Script | What it does |
| --- | --- |
| `mvp-path-check.sh [seconds]` | Host path or fast path? Read-only, no root. Fast path = full speed in iperf3, almost no packets seen by Linux. |
| `mvp-accel-compare.sh [seconds]` | One running flow measured with acceleration off, then on. Needs root and `iperf3 ... -t 60`. |

`install.sh` also copies these two to
`/usr/local/xgs126/linux/scripts/mv7080/`.

## Diagnostics

| Script | What it does |
| --- | --- |
| `armada-if-ping.sh` | Pings a target and shows which port's counters moved. |
| `armada-nwa-counter-test.py` | Reads the port hardware counters twice and shows the change. |
| `armada-rx-tcpdump.sh` | Captures on a port while the far end sends. |
| `armada-wire-sniff.sh` | Run on the far-end host: shows what the appliance port sends. |
| `mv7080-npu-probe.sh` | Read-only: what the NPU reports for a port. |

## Other files

Files marked `STATUS: STUB` at the top are placeholders and do not work yet.
The rest are driver development tools; they are not needed to run the
appliance.
