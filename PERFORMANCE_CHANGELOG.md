<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Performance Changelog

Newest first. Measured on one XGS 126, 1 Gb copper ports, one LAN host behind
a LAN port, an iperf3 server on the WAN side, the appliance routing with NAT.
One TCP stream unless stated. Figures are iperf3 results in Mbit/s.

## 03/12/26, build b41: the dip every 10 s explained

- The one-second dip every 10 s seen in the runs below is not caused by the
  appliance. It came from the BBR congestion control on the test hosts,
  which slows a connection briefly every 10 s to re-measure the path.
- Shown two ways: the dips appear the same with acceleration off and on;
  and with the sending host and the appliance set to `cubic` they are gone:
  939 Mbit/s over 30 s and 942 Mbit/s over 40 s, 0 retransmits, every
  second between 926 and 963.
- When measuring, choose the algorithm for the test connection:
  `iperf3 -c <server> -t 40 -C cubic`.

## 03/12/26, build b41, Debian 13 (kernel 6.12)

After a clean install of the published files:

- 927 Mbit/s over 40 s, 0 retransmits, at full speed from the first second.
- 2 packets in 20 s passed through Linux while the flow ran; CPU 0% busy.
  The NPU forwards the flow.
- First flow after a power-on: about 94 Mbit/s for the first 5 s, then
  930 to 948 Mbit/s. Later flows start at full speed. Cause not yet known.
- A dip to about 760 to 785 Mbit/s for one second every 10 s (BBR on the
  test host, see above).

## 02/12/26, build b41, Linux Mint 22.3 (kernel 7.0)

- 932 Mbit/s over 20 s, 0 retransmits; 14 packets a second through Linux,
  CPU 0% busy. Same result as on Debian. (The install on Mint is not yet
  validated; see the README.)

## 01/12/26, build b41: firewall acceleration off and on

One flow measured for 15 s with acceleration off, then 15 s with it on
(`scripts/tests/mvp-accel-compare.sh`):

| 15 s sample | Acceleration off | Acceleration on |
| --- | ---: | ---: |
| Frames received by the ports | 2,157,392 | 2,456,171 |
| Frames through the Linux kernel | 2,137,344 | 0 |
| CPU busy | 25% | 0% |

Per-second iperf3 samples from six runs (three each way):

| Path | Samples | Mean | Median | Min | Max |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux forwards (acceleration off) | 78 | 817 | 826 | 650 | 860 |
| NPU forwards (acceleration on) | 79 | 926 | 938 | 758 | 946 |

- Acceleration adds about 109 Mbit/s (13%) and takes the forwarding load off
  the CPU completely.
- 926 to 940 Mbit/s is the limit of a single TCP stream on a 1 Gb port, so
  these figures show the port limit, not the limit of the NPU.

## Not yet measured

- Several flows at once over different port pairs.
- SFP ports, and any link faster than 1 Gb.
- Small packets, UDP, and many connections.
