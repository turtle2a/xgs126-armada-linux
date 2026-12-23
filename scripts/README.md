<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Scripts

| Here | Contents |
| --- | --- |
| `kea-lan-ctl.sh`, `mvp-nat-ctl.sh`, `mvp-wan-fw.sh`, `mvp-port-role.sh`, `accel.sh` | The optional scripts, explained below. Each one only starts the script of the same name in `mv7080/`, so they can be run from this folder. |
| `mv7080/` | Boot scripts and the scripts the optional ones start. Installed to `/usr/local/xgs126/linux/scripts/mv7080/`. Full list: [mv7080/README.md](mv7080/README.md). |
| `tests/` | Test scripts: [tests/README.md](tests/README.md). |
| `npuctl/` | NPU control link set-up used at boot. Do not change. |

## Optional scripts: switch the defaults off and set the network up yourself

The standard install is a ready router: LAN bridge with a DHCP server, NAT
out of the WAN port, WAN firewall, host firewall (`ufw`), firewall
acceleration. That is how
`install.sh` leaves the appliance, and nothing here needs to be run for it.

Each of these has an off switch. Use them only if you want to do that part
by hand.

Run as root with `/bin/sh`. Each choice is kept across restarts, and each has
`status` (`show` for `accel.sh`) to see the current state and `enable` to put
the default back.

| To switch off | Run | What happens | What is left to you |
| --- | --- | --- | --- |
| LAN DHCP server | `kea-lan-ctl.sh disable` | Kea is stopped and stays off. The LAN bridge and its address stay. | Give LAN hosts fixed addresses, or run your own DHCP server. |
| NAT | `mvp-nat-ctl.sh disable` | The NAT rules are removed and stay off. The appliance still routes between LAN and WAN, without translating. | Your own NAT rules, or routes on the upstream router back to the LAN network. |
| WAN firewall | `mvp-wan-fw.sh disable` | The WAN ports are no longer filtered. | Your own firewall rules. Do this only on a trusted network. |
| A port's role | `mvp-port-role.sh <port> manual` | The port is raised and otherwise left alone: not in the bridge, no DHCP client. With `--addr`, `--gw` and `--dns` the script sets a fixed address, gateway and DNS servers and keeps them across power-ons. | Without those options: address and rules for that port, in your system's own network tool. |
| Firewall acceleration | `accel.sh disable` | Traffic is forwarded by Linux instead of the NPU. | Nothing; slower and uses the CPU. |

From the project folder, for example:

    sudo /bin/sh scripts/kea-lan-ctl.sh disable
    sudo /bin/sh scripts/mvp-nat-ctl.sh disable

To see the current state, or to put a default back:

    sudo /bin/sh scripts/mvp-nat-ctl.sh status
    sudo /bin/sh scripts/mvp-nat-ctl.sh enable

Without the project folder, the same scripts are installed in
`/usr/local/xgs126/linux/scripts/mv7080/`.

Notes:

- With NAT off the WAN firewall still stops hosts on the WAN side from
  starting connections to the LAN. For plain routing in both directions
  switch the WAN firewall off as well.
- Firewall (`ufw`): `install.sh` installs and enables it. Inbound is let in
  from the management and LAN subnets only, LAN hosts are forwarded, and
  the NPU link (`mvmgmt0`) is closed. To change a rule:

      sudo ufw status numbered                  # 1. list the rules with their numbers
      sudo ufw delete 4                         # 2. remove one (use the number shown)
      sudo ufw allow in from 192.168.50.0/24    # 3. add your own

  More in [Install Requirements](../docs/install-requirements.md#firewall-ufw).
- Port 1 is the management port and is not changed by any script.
- The start-up settings are in `/etc/xgs-mv7080.conf`; every setting is
  described at the top of `mv7080/mvp-bringup.sh`.
- Which of these have been run on the test appliance is listed in
  [TODO.md](../TODO.md).

## The other scripts

These run by themselves at start-up or are used by the installer. They are
listed so you know what each one is for; there is normally no need to run
them by hand.

| Script | What it does |
| --- | --- |
| `mv7080/mvmgmt-bringup.sh` | Run by the boot unit: loads the driver and waits for the NPU control link. Do not change. |
| `mv7080/mvp-bringup.sh` | Run after it: raises the front ports, builds the LAN bridge, starts the DHCP server, NAT, WAN firewall and acceleration, and requests an address on the WAN ports. Its header lists every setting of `/etc/xgs-mv7080.conf`. |
| `mv7080/mvp-udhcpc.sh` | Used by the WAN DHCP client to apply the address and route it was given. |
| `mv7080/mvp-nat.sh` | Applies or removes the NAT rules. Started by `mvp-bringup.sh` and by `mvp-nat-ctl.sh`. |
| `mv7080/kea-lan-install.sh` | Used by the installer: puts the LAN DHCP configuration in place and keeps the previous one as a dated copy. |
| `mv7080/kea-dhcp4-lan.conf` | The LAN DHCP configuration itself (address range and gateway). |
| `mv7080/mv7080-dkms-install.sh`, `mv7080-dkms-remove.sh` | Used by the installer and uninstaller: build the driver through DKMS, or remove it. |
| `mv7080/mv7080-module-ctl.sh disable` / `enable` / `status` | Recovery: keeps the driver from loading at the next power-on, or allows it again. |
| `npuctl/mvmgmt-link.sh` | Sets up the NPU control link at start-up. Do not change. |
| `npuctl/zz-unmanaged-mv7080.conf` | Tells NetworkManager to leave the `mvp` ports alone. Installed by the installer. |
| `tests/mvp-path-check.sh` | Shows whether traffic is forwarded by Linux or by the NPU. Read-only. |
| `tests/mvp-accel-compare.sh` | Measures one running flow with acceleration off, then on. |

In the main folder: `install.sh`, `uninstall.sh`, `preflight.sh` (hardware
check, changes nothing) and `xgs-repo-update.sh` (update from GitHub); see
[Install](../install_readme.md), [Uninstall](../uninstall_readme.md) and
[Updates](../docs/updates.md).

See also [Port Layout](../Network%20and%20Ports/Port%20Layout.md).
