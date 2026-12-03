<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# XGS 126 Linux (Armada NPU)

**Work in progress.** Linux on the Sophos XGS 126 appliance with its front
ports and NPU in use: a driver for the Marvell Armada NPU (PCI `11ab:7080`),
an installer and the scripts to run the box as a router.

This is an independent project. It is not affiliated with or supported by
Sophos or Marvell. Use it at your own risk.

For lab testing at present. Do not use it as your only protection on an
internet connection.

## Status

Tested on one XGS 126.

| System | State |
| --- | --- |
| Debian 13 (kernel 6.12) | Validated: clean install, uninstall and re-install |
| Linux Mint 22.3 (kernel 7.0) | Not yet validated (in test) |
| Fedora and others using dnf or yum | Not yet tested |

| Item | State |
| --- | --- |
| Copper ports | Working on the ports tested so far (1, 3, 10 and 11) |
| LAN bridge with DHCP server, WAN by DHCP, NAT | Working |
| Firewall acceleration (NPU fast path) | Working: about 930 Mbit/s in iperf3 with almost no host CPU |
| Driver through DKMS, loaded at boot | Working |
| Installer and uninstaller | Debian tested; dnf and yum not yet tested |
| WAN firewall, on by default | Working; not yet probed from an outside host |
| SFP ports F1 / F2 | Not working yet. 10G SFP+ modules do not link with this project, even where a vendor compatibility table lists them (tested: Finisar FTLX8571D3BCL-FC, Mellanox MFM1T02A-SR). Do not buy modules for it yet; see [TODO.md](TODO.md) |
| PoE ports as LAN or WAN ports | Working (tested so far: PoE 1 as LAN) |
| Power over Ethernet on the PoE ports | Not yet confirmed |
| 4G/LTE modem in the aux bay (Sierra Wireless MC7455) | Supported by the host system: Debian 13 loads its driver (`qmi_wwan`) and the interfaces appear. Yours to configure; not tested with a SIM |
| Wi-Fi | No device seen on the test unit |

Open items are in [TODO.md](TODO.md). Measured results are in the
[Performance Changelog](PERFORMANCE_CHANGELOG.md); releases are in the
[Release Changelog](Release_Changelog.md).

## Install

Read these in order before you start:

1. [Boot Loader Requirements](docs/boot-loader-requirements.md): getting
   Linux onto the appliance, serial console.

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

2. [Install Requirements](docs/install-requirements.md): what you need
   (including the USB Ethernet adapter), install, re-install, update,
   uninstall.
3. [Network Schematic](Network%20and%20Ports/Network%20Schematic%20Readme.md)
   and [Port Layout](Network%20and%20Ports/Port%20Layout.md): wiring, port
   roles, firewall, where the settings are.

In short, on the appliance:

    git clone https://github.com/turtle2a/xgs126-armada-linux.git
    cd xgs126-armada-linux
    sudo /bin/sh preflight.sh
    sudo /bin/sh install.sh

Then power the appliance fully off and on.

The steps and options are in [Install](install_readme.md); to remove it
again see [Uninstall](uninstall_readme.md).

| Folder | Contents |
| --- | --- |
| `docs/` | Requirements, boot loader, updates |
| `Network and Ports/` | Port layout and network schematic |
| `driver/` | NPU driver source (built by DKMS) |
| `scripts/mv7080/` | Boot scripts and [optional scripts](scripts/mv7080/README.md) |
| `scripts/tests/` | [Test scripts](scripts/tests/README.md) |
| `vulnerabilities/` | Security check script |

## Licence

GPL-2.0. See [LICENSE](LICENSE).
