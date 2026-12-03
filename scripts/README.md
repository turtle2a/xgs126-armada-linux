<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Scripts

| Folder | Contents |
| --- | --- |
| `mv7080/` | Boot scripts and the optional scripts below. Installed to `/usr/local/xgs126/linux/scripts/mv7080/`. Full list: [mv7080/README.md](mv7080/README.md). |
| `tests/` | Test scripts: [tests/README.md](tests/README.md). |
| `npuctl/` | NPU control link set-up used at boot. Do not change. |

## Optional scripts: switch the defaults off and set the network up yourself

After `install.sh` the appliance is a ready router: LAN bridge with a DHCP
server, NAT out of the WAN port, WAN firewall, firewall acceleration. Each
of these has an off switch. Use them if you want to do that part by hand.

Run as root with `/bin/sh`. Each choice is kept across restarts, and each has
`status` to show the current state and `enable` to put the default back.

| To switch off | Run | What happens | What is left to you |
| --- | --- | --- | --- |
| LAN DHCP server | `kea-lan-ctl.sh disable` | Kea is stopped and stays off. The LAN bridge and its address stay. | Give LAN hosts fixed addresses, or run your own DHCP server. |
| NAT | `mvp-nat-ctl.sh disable` | The NAT rules are removed and stay off. The appliance still routes between LAN and WAN, without translating. | Your own NAT rules, or routes on the upstream router back to the LAN network. |
| WAN firewall | `mvp-wan-fw.sh disable` | The WAN ports are no longer filtered. | Your own firewall rules. Do this only on a trusted network. |
| A port's role | `mvp-port-role.sh <port> manual` | The port is raised and otherwise left alone: not in the bridge, no DHCP client. | Address and rules for that port, in your system's own network tool. |
| Firewall acceleration | `accel.sh disable` | Traffic is forwarded by Linux instead of the NPU. | Nothing; slower and uses the CPU. |

Full path, for example:

    sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/kea-lan-ctl.sh disable
    sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/mvp-nat-ctl.sh disable

To put a default back, run the same script with `enable`, for example:

    sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/mvp-nat-ctl.sh enable

Notes:

- With NAT off the WAN firewall still stops hosts on the WAN side from
  starting connections to the LAN. For plain routing in both directions
  switch the WAN firewall off as well.
- Port 1 is the management port and is not changed by any script.
- The start-up settings are in `/etc/xgs-mv7080.conf`; every setting is
  described at the top of `mv7080/mvp-bringup.sh`.
- Which of these have been run on the test appliance is listed in
  [TODO.md](../TODO.md).

See also [Port Layout](../Network%20and%20Ports/Port%20Layout.md).
