<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Release Changelog

Newest first. One line per change.

## alpha-1.0 (in progress, not yet released)

- Armada NPU driver, built with DKMS and loaded at boot.
- Front ports, LAN bridge with DHCP server, WAN by DHCP, NAT.
- Firewall acceleration (NPU fast path), about 930 Mbit/s in iperf3.
- `install.sh` and `uninstall.sh` for apt, dnf and yum.
- Optional scripts: DHCP on/off, NAT on/off, port roles, acceleration on/off.
- `xgs-repo-update.sh` to update from GitHub.
- Not working yet: SFP ports; PoE power not confirmed.
