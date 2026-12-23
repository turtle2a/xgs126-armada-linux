<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Port layout

Port numbers are the numbers printed on the rear faceplate of the appliance,
not the Linux names.

## After the installation script

| Rear faceplate port | Linux name | Role |
| --- | --- | --- |
| Port 1 | `mvp6` | Management: fixed address, no DHCP served |
| Port 2 | `mvp7` | LAN |
| Port 3 | `mvp8` | LAN |
| Port 4 | `mvp9` | LAN |
| Port 5 | `mvp10` | LAN |
| Port 6 | `mvp11` | LAN |
| Port 7 | `mvp12` | LAN |
| Port 8 | `mvp13` | LAN |
| Port 9 | `mvp1` | Second WAN, address by DHCP |
| Port 10 | `mvp3` | WAN (rear faceplate Port 10), address by DHCP, NAT |
| Port 11 (PoE 1) | `mvp4` | Up, no role until set |
| Port 12 (PoE 2) | `mvp2` | Up, no role until set |
| F1 (SFP) | `mvp15` | Up, no role until set |
| F2 (SFP) | `mvp14` | Up, no role until set |
| USB Ethernet adapter | `enx...` | Management; never changed by the scripts |

- The LAN ports form the bridge `br-lan`, address `10.4.4.10/28`. Hosts on
  Ports 2 to 8 get their address by DHCP (Kea).
- NAT goes out of rear faceplate Port 10 (`mvp3`). The WAN firewall is on:
  nothing on the WAN side can start a connection to the appliance or the LAN.
- Firewall acceleration is on.
- `mvp0` and `mvp5` are internal and have no faceplate port.
- The 4G/LTE modem in the aux bay (Sierra Wireless MC7455) is a device of
  the host system itself, and the host system supports it: Debian 13 loads
  the driver `qmi_wwan` and the `wwp...` interfaces appear. The project does
  not configure it; set it up with your system's own tools (ModemManager).
  It is not tested here with a SIM.
- PoE ports carry data; power over Ethernet is not yet confirmed. The SFP
  ports (F1, F2) are not working yet: 10G SFP+ modules (tested: Finisar
  FTLX8571D3BCL-FC, Mellanox MFM1T02A-SR) are read correctly but do not
  link with this project, even where a vendor compatibility table lists
  them. Do not buy modules for it yet.

## WAN ports and the firewall

This project is for lab testing at present. Do not connect it to the
internet as your only protection.

- Every WAN port is firewalled from the first start-up, with no step needed:
  nothing on the WAN side can start a connection to the appliance or to the
  LAN. Replies to connections started from inside, ping and the WAN DHCP
  client are let through. IPv4 and IPv6.
- A port made a WAN port with `mvp-port-role.sh <port> wan` is firewalled as
  well.
- A port with the role `manual` that is the NAT port or has a gateway is
  firewalled in the same way.
- Not firewalled: any other port with the role `manual`, the USB Ethernet
  adapter, and the 4G/LTE modem in the aux bay if you set it up. If you give one of them an internet connection by hand, add your
  own firewall rules for it first.
- The appliance's own services are also behind `ufw`, which the installer
  enables: inbound from the management and LAN subnets only, and nothing
  from the NPU link. See
  [Install Requirements](../docs/install-requirements.md#firewall-ufw).
- The firewall is off only if you switch it off (`mvp-wan-fw.sh disable`).
  Check it at any time:

      sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/mvp-wan-fw.sh status

## Where the network settings are

| What | Where |
| --- | --- |
| Port roles (WAN, LAN, manual), NAT port | `/etc/xgs-mv7080.conf`, written by `mvp-port-role.sh` |
| LAN bridge address, other start-up settings | `/etc/xgs-mv7080.conf`; every setting is described at the top of `/usr/local/xgs126/linux/scripts/mv7080/mvp-bringup.sh` |
| LAN DHCP range and gateway | `/etc/kea/kea-dhcp4.conf` |
| NAT, LAN DHCP server, WAN firewall, acceleration off or on | the optional scripts (table below) |
| USB Ethernet adapter | set by you, in your system's own network tool |
| Host plugged into Port 1 | give it a fixed address in the LAN subnet; no DHCP is served on Port 1 |

The `mvp` ports and `br-lan` are set up at start-up by the project's boot
script, not by NetworkManager or another network tool: do not configure them
there. If the LAN bridge address is changed, change the DHCP range in the
Kea file to match. Changes apply at the next power-on.

## After the optional scripts

The optional scripts can switch NAT, the LAN DHCP server and the WAN
firewall off, and give any port except Port 1 another role, so the network
can be set up by hand. See
[scripts/mv7080/README.md](../scripts/mv7080/README.md).

| Change | Script | Result |
| --- | --- | --- |
| Port becomes a WAN port | `mvp-port-role.sh <port> wan` | Address by DHCP, closed to connections from outside |
| Port becomes a LAN port | `mvp-port-role.sh <port> lan` | Joins `br-lan`, DHCP served |
| Port left for manual settings | `mvp-port-role.sh <port> manual` | Up, no address, not in the bridge |
| Fixed address on a port | `mvp-port-role.sh <port> manual --addr <address/prefix> [--gw <gateway>] [--dns <server,...>]` | Address kept across power-ons; with a gateway the port is closed to connections from outside |
| NAT out of another port | `mvp-port-role.sh nat <port>` | NAT follows that WAN or manual port |
| NAT off | `mvp-nat-ctl.sh disable` | Plain routing; WAN firewall still on |
| LAN DHCP server off | `kea-lan-ctl.sh disable` | LAN hosts need their own addresses |
| WAN firewall off | `mvp-wan-fw.sh disable` | WAN ports are open |

`<port>` is the faceplate name (`Port2` to `Port12`, `PoE1`, `PoE2`, `F1`,
`F2`) or the Linux name. Port 1 is not changed by any script. The current
layout is shown by:

    sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/mvp-port-role.sh status
