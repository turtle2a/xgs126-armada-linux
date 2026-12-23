<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Release Changelog

Newest first. One line per change.

## alpha-1.0

- Armada NPU driver, built with DKMS and loaded at boot.
- Front ports, LAN bridge with DHCP server, WAN by DHCP, NAT.
- Firewall acceleration (NPU fast path), about 930 Mbit/s in iperf3.
- `install.sh` and `uninstall.sh` for apt, dnf and yum.
- Optional scripts: DHCP on/off, NAT on/off, port roles, acceleration on/off.
- `xgs-repo-update.sh` to update from GitHub.
- WAN firewall on every WAN port, on by default, with an off switch.
- Host firewall: `install.sh` installs and enables `ufw` with basic rules (management and LAN subnets in, LAN forwarding, NPU link closed).
- `uninstall.sh --remove-all` for a clean start before a new install.
- Documents: install and boot loader requirements, port layout, network schematic.
- Fix (added to `main` after the release was tagged): Port roles: a manual port can be given a fixed address, gateway and DNS servers (`mvp-port-role.sh <port> manual --addr ... --gw ... --dns ...`), kept across power-ons.
- Fix (added to `main` after the release was tagged): A manual port can be the NAT port; clients on a manual port with its own address go out of the NAT port.
- Fix (added to `main` after the release was tagged): WAN firewall also closes a manual port that is the NAT port or has a gateway.
- Fix (added to `main` after the release was tagged): Installer: says when packages are downloaded and need an internet connection, ends with a clear "INSTALL NOT COMPLETED" line and the step it stopped in if it cannot finish, and lists its warnings again at the end.
- Validated on Debian 13; Linux Mint 22.3 in test.
- PoE ports usable as LAN or WAN ports (tested so far: PoE 1 as LAN).
- Not yet confirmed: power over Ethernet on the PoE ports.
- Not working yet: SFP ports.
