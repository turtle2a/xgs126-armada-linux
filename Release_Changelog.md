<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Release Changelog

Newest entries first. Release-level changes only.

## alpha-1.0 (in progress, not yet released)

- Driver for the Armada NPU, built through DKMS and loaded at boot.
- Front ports up, LAN bridge with DHCP server, WAN by DHCP, NAT.
- Firewall acceleration (NPU fast path): about 930 Mbit/s in iperf3.
- `install.sh` and `uninstall.sh` for apt, dnf and yum. Install tested on
  Debian 13; the rest is not yet tested.
- Optional scripts: LAN DHCP off or on, NAT off or on, port roles (WAN, LAN or
  manual, including the PoE and SFP ports), acceleration on or off.
- `xgs-repo-update.sh`: updates a git clone and reinstalls only when needed.
- Not working yet: SFP ports. Not yet confirmed: PoE power.

The code will be published here once it has been tidied and tested.
