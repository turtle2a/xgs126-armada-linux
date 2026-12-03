<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Install

For the XGS 126 (Armada NPU, PCI `11ab:7080`). Validated on Debian 13.

Read first, in this order:

1. [Boot Loader Requirements](docs/boot-loader-requirements.md): getting Linux
   onto the appliance and the serial console.
2. [Install Requirements](docs/install-requirements.md): what you need,
   including the USB Ethernet adapter with working internet access.
3. [Network Schematic](Network%20and%20Ports/Network%20Schematic%20Readme.md)
   and [Port Layout](Network%20and%20Ports/Port%20Layout.md).

Then, on the appliance, in the project folder:

| Run | What it does |
| --- | --- |
| `sudo /bin/sh preflight.sh` | Checks the hardware. Changes nothing. |
| `sudo /bin/sh install.sh` | Installs the packages, the driver (DKMS), the boot unit, the scripts and the LAN DHCP configuration. |
| `sudo /bin/sh install.sh --replace-managed` | The same over an existing install: replaces installed files that differ. The old ones are kept in `/var/backups/xgs126-linux`. |
| `sudo /bin/sh install.sh --no-dhcp` | Leaves the LAN DHCP server alone. |

Then power the appliance fully off and on, wait about two minutes, and check:

    sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/accel.sh show

If `install.sh` stops with `installed file(s) differ from this folder`, it
has changed nothing: run it again with `--replace-managed`.

To get the project onto the appliance:

    git clone https://github.com/turtle2a/xgs126-armada-linux.git
    cd xgs126-armada-linux

See also [Uninstall](uninstall_readme.md) and [Updates](docs/updates.md).
