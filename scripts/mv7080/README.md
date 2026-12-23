<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Optional scripts

Installed to `/usr/local/xgs126/linux/scripts/mv7080/`. Run as root with
`/bin/sh`; usage is at the top of each file. Each choice is kept across
reboots.

| Script | What it does |
| --- | --- |
| `kea-lan-ctl.sh disable` / `enable` / `status` | LAN DHCP server off or on. |
| `mvp-nat-ctl.sh disable` / `enable` / `status` | NAT off or on. |
| `mvp-wan-fw.sh disable` / `enable` / `status` | WAN firewall off or on. On by default: nothing on the WAN side can start a connection to the appliance or the LAN. |
| `mvp-port-role.sh status` | Lists every port: rear faceplate name, role, link, address. |
| `mvp-port-role.sh <port> wan` / `lan` / `manual` | Makes a port a WAN port, a LAN port, or leaves it for manual settings. |
| `mvp-port-role.sh <port> manual --addr <address/prefix> [--gw <gateway>] [--dns <server,...>]` | Gives a manual port a fixed address, and a gateway and DNS servers if needed. Kept across power-ons. |
| `mvp-port-role.sh nat <port>` | Chooses the WAN or manual port that NAT goes out of. |
| `accel.sh enable` / `disable` / `show` | Firewall acceleration on, off, or status. |
| `mv7080-module-ctl.sh disable` / `enable` / `status` | Recovery: keeps the driver from loading at the next power-on. |

`<port>` is `mvpN` or the rear faceplate name: `Port2` to `Port12`, `PoE1`, `PoE2`,
`F1`, `F2`. Port 1 is the management port and is not changed.

Example, PoE 1 as a second WAN port, at once:

    sudo /bin/sh mvp-port-role.sh PoE1 wan --now

Without `--now` a port change applies at the next power-on.

Example, Port 10 as the internet port with a fixed address, at once (the
addresses are examples):

    sudo /bin/sh mvp-port-role.sh Port10 manual --addr 192.0.2.5/28 --gw 192.0.2.1 --dns 198.51.100.1 --now nat Port10 --now

The address, gateway and DNS servers are stored in `/etc/xgs-mv7080.conf` and
set again at every power-on. A manual port with an address and no gateway is
a local network of its own: its clients go out of the NAT port.

The WAN firewall follows the port roles: every WAN port is closed to
connections from outside. A manual port that is the NAT port or has a
gateway is closed in the same way, and the script says so. With NAT off it still blocks WAN-to-LAN
connections; for plain routing both ways also run `mvp-wan-fw.sh disable`.
To let one service in from the WAN, add your own accept rule to the chain
`XGS-WAN-IN` (to the appliance) or `XGS-WAN-FWD` (to a LAN host).

The other files here run at boot or are development tools.
