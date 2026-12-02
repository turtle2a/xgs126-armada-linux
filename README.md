<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# XGS 126 Linux (Armada NPU)

**Work in progress.** Linux on the Sophos XGS 126 appliance with its front
ports and NPU in use: a driver for the Marvell Armada NPU (PCI `11ab:7080`),
an installer and the scripts to run the box as a router.

This is an independent project. It is not affiliated with or supported by
Sophos or Marvell. Use it at your own risk.

## Status

Tested on one XGS 126 with Debian 13 (kernel 6.12).

| Item | State |
| --- | --- |
| Copper ports | Working on the ports tested so far (1, 3, 10 and 11) |
| LAN bridge with DHCP server, WAN by DHCP, NAT | Working |
| Firewall acceleration (NPU fast path) | Working: about 930 Mbit/s in iperf3 with almost no host CPU |
| Driver through DKMS, loaded at boot | Working |
| Installer | Debian tested; uninstall, dnf and yum not yet tested |
| SFP ports F1 / F2 | Not working yet |
| PoE ports as LAN or WAN ports | Working (tested so far: PoE 1 as LAN) |
| Power over Ethernet on the PoE ports | Not yet confirmed |

Open items are in [TODO.md](TODO.md).

## Code

The driver, installer and scripts are being tidied and will be published
here. Install instructions will follow with them.

## Licence

GPL-2.0. See [LICENSE](LICENSE).
