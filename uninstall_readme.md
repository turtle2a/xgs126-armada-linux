<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Uninstall

Run these in the project folder.

| Run | What it does |
| --- | --- |
| `sudo /bin/sh uninstall.sh` | Removes what `install.sh` installed. Keeps any installed file that differs from this folder and lists it. |
| `sudo /bin/sh uninstall.sh --remove-all` | The same, and also removes the files that differ and everything left under `/usr/local/xgs126`. Use this for a clean start before a new install. |

Then power the appliance fully off and on. Until then the driver and the
ports keep running.

## What is removed

- The boot unit and its driver options.
- The driver (DKMS) and its module settings.
- The scripts and driver source under `/usr/local/xgs126/linux`.
- The udev rule and the NetworkManager file the installer added.
- The LAN DHCP (Kea) configuration from this project, if an earlier one
  exists to put back; otherwise it is left in place.
- The `ufw` rule for the LAN subnet, the `ufw` forwarding rule for the
  LAN bridge and the two `ufw` rules for the NPU link (`mvmgmt0`).

Copies of removed files that differed are kept in
`/var/backups/xgs126-linux/uninstall-<date>`.

## What is left

- Installed packages (DKMS, Kea, tools).
- Your settings: `/etc/xgs-mv7080.conf` and the on/off files
  `/etc/xgs-nat-off`, `/etc/xgs-wan-fw-off`, `/etc/xgs-accel-off`.
- Logs in `/var/log` and the backups in `/var/backups/xgs126-linux`.
- NetworkManager files you made yourself, and the USB Ethernet adapter.
- The firewall: `ufw` stays installed and enabled, and the rule for the
  management subnet is kept, so a remote session is not cut off. See
  `sudo ufw status numbered`.

## Installing again

After `uninstall.sh --remove-all` and a restart:

    sudo /bin/sh install.sh

After a plain `uninstall.sh` that left files behind, the installer stops and
lists them. Run it with the switch instead:

    sudo /bin/sh install.sh --replace-managed

More in [Install Requirements](docs/install-requirements.md).
