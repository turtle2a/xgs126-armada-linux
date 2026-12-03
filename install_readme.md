<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Install

> **Known issue (alpha):** the installer does not yet set up DNS for the appliance itself. Once the USB
> Ethernet adapter is unplugged, the appliance reaches the internet by address but cannot resolve names.
> Until the fix is released, set a DNS server by hand on the appliance (any server of your choice):
>
> ```
> sudo /bin/sh -c 'echo "nameserver 9.9.9.9" > /etc/resolv.conf'
> ```
>
> This lasts until the next start-up; repeat it then, or keep a DNS server set in the USB adapter's
> connection profile. A built-in resolver is being tested.
>
> LAN hosts: fixed on 3 Dec. The LAN DHCP server now hands out two DNS servers (`9.9.9.9` and `64.6.64.6`);
> change `"domain-name-servers"` in `/etc/kea/kea-dhcp4.conf` if you prefer others. An install made before
> that gets it with the update script, in the project folder (a git clone), after the command above:
>
> ```
> sudo /bin/sh xgs-repo-update.sh
> ```
>
> `/bin/sh xgs-repo-update.sh --check` shows what is new and changes nothing. See [Updates](docs/updates.md).

For the XGS 126 (Armada NPU, PCI `11ab:7080`). Validated on Debian 13.

Read first, in this order:

1. [Boot Loader Requirements](docs/boot-loader-requirements.md): getting Linux
   onto the appliance and the serial console.

   **Note, mandatory:** two things are required before anything else.
   - A compatible USB Ethernet adapter (ASIX AX88772A as tested, Netgear,
     or any other adapter supported by Linux / Debian) to connect the
     appliance to your LAN switch; see the
     [Network Schematic](Network%20and%20Ports/Network%20Schematic%20Readme.md).
   - Linux installed on the drive in a donor PC, with the adapter set up
     there. The drive can be the appliance's NVMe drive in a USB holder, or
     a USB stick. The appliance has no video output and installing over
     the serial console alone has not worked, so this cannot be skipped.

   Nothing works without these two.

2. [Install Requirements](docs/install-requirements.md): what you need,
   including the USB Ethernet adapter with working internet access. Set the
   adapter up on the donor PC with a manually set address, gateway and
   DNS, and check SSH (and XRDP) there before moving the drive.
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

## Changing the DNS servers for LAN hosts

The LAN DHCP server (Kea) hands out two DNS servers with each lease:
`9.9.9.9` and `64.6.64.6`. To use others, edit `/etc/kea/kea-dhcp4.conf` on
the appliance and change this line (one or more addresses, separated by
commas):

    { "name": "domain-name-servers", "data": "9.9.9.9, 64.6.64.6" }

Check the file, then restart the DHCP server:

    sudo kea-dhcp4 -t /etc/kea/kea-dhcp4.conf
    sudo systemctl restart kea-dhcp4-server

On Fedora the service is `kea-dhcp4`. If the check reports an error, correct
the file before restarting. LAN hosts pick up the change when they renew
their lease (reconnect the cable or the connection).

A later update or re-install that changes the project's DHCP file replaces
yours; the previous one is kept beside it as `kea-dhcp4.conf.bak-<date>`.

To get the project onto the appliance:

    git clone https://github.com/turtle2a/xgs126-armada-linux.git
    cd xgs126-armada-linux

See also [Uninstall](uninstall_readme.md) and [Updates](docs/updates.md).
