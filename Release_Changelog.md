<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Release Changelog

Newest first. One line per change.


## alpha-1.0  

- **NPU flow offload (fast path), on by default.** pfSense handles the start of each connection (firewall rules, NAT, routing); the NPU then forwards the rest between its ports. IPv4 TCP and UDP, up to 8 connections at a time; the others go through pfSense as before.
- **Tested on an XGS 126:** iperf3 through the firewall and NAT, one TCP stream, 941 Mbit/s in each direction, while pfSense saw about 2 packets a second and its CPU was idle. With offload off the same transfer is about 88,000 packets a second through pfSense.
- **Switch:** `scripts/npu-offload.sh status|enable|disable` (applies from the next restart). The NPU status page has the same switch and lists the connections the NPU holds.
- **Path check:** `scripts/tests/npu-path-check.sh 20`, run while a transfer is going, says HOST PATH or FAST PATH.
- **Since v1.0.0-alpha, also:** `uninstall.sh` takes the `mvpN` ports out of the pfSense configuration (a copy is saved first), a boot guard keeps a missing assigned port from stopping the start-up, and the Updates page has a Force update button.
- A reboot is enough after installing; the full power-off is no longer needed.

## You need (mandatory)

- **A USB Ethernet adapter** that Linux & FreeBSD supports (tested: ASIX AX88772A). It is the only network port until the driver is installed, and the management port afterwards.
- **A donor PC install**, the same as for Linux on this appliance: take the drive out of the appliance, put it in a USB caddy, install pfSense CE on it in a donor PC, set up the USB adapter, the serial console and SSH there, then fit the drive back. The appliance has no video output.
- A serial console cable.
- pfSense CE 2.9.2.

Nothing works without the first two.

## To know while offload is on

- pfSense's counters, traffic graphs and packet captures do not see the packets the NPU forwards.
- A rule change does not reach a connection the NPU already holds until it ends or is taken back (5 minutes unseen by pfSense, by default).
- If something misbehaves: `scripts/npu-offload.sh disable`, restart, and please report it with a test record (NPU status page, Collect).

## Known limits

- Not tested with offload: UDP, port forwards, several clients, more than 8 connections at once, long runs.
- Not offloaded: IPv6, fragments, traffic between two LAN ports.
- The rings are polled; port MTU is fixed at 1500; SFP ports untested with a module.
- Only the XGS 126 is tested: please see the appliance table for other XGS firewalls.

## Update or install

With a clone: Updates page, Pull & install (or Force update), then restart. New install: see the README.



## New in v1.1.0-alpha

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
