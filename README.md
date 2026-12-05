<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# XGS 126 Linux (Armada NPU)

> **DNS for LAN hosts: solved (3 Dec).** The LAN DHCP server hands out two DNS servers (`9.9.9.9` and
> `64.6.64.6`) with each lease. To use others, see
> [Changing the DNS servers for LAN hosts](install_readme.md#changing-the-dns-servers-for-lan-hosts).
> An install made before 3 Dec gets this with the update script, in the project folder (a git clone):
>
> ```
> sudo /bin/sh xgs-repo-update.sh
> ```
>
> **Still open (alpha): DNS for the appliance itself.** Once the USB Ethernet adapter is unplugged, the
> appliance reaches the internet by address but cannot resolve names (its own updates, `git`). Until the
> built-in resolver is released, set a DNS server by hand on the appliance (any server of your choice):
>
> ```
> sudo /bin/sh -c 'echo "nameserver 9.9.9.9" > /etc/resolv.conf'
> ```
>
> This lasts until the next start-up; repeat it then, or keep a DNS server set in the USB adapter's
> connection profile. See also [Updates](docs/updates.md).

**Work in progress.** Linux on the Sophos XGS 126 appliance with its front
ports and NPU in use: a driver for the Marvell Armada NPU (PCI `11ab:7080`),
an installer and the scripts to run the box as a router.

This is an independent project. It is not affiliated with or supported by
Sophos or Marvell. Use it at your own risk.

For lab testing at present. Do not use it as your only protection on an
internet connection.

## Hardware Compatibility

| Appliance or family | Status | Notes |
| --- | --- | --- |
| XGS 126 | Tested | Debian 13, kernel 6.12: install, front ports, NAT and NPU fast path. SFP ports not working yet. |
| XGS 126w | Unverified candidate | Wi-Fi variant of the tested model. Not tested. |
| XGS 136, 136w | Unverified candidates | Same port layout string as the XGS 126. Not tested. |
| XGS 87, 107, 116, 138 and their w variants | Unverified candidates | Same NPU family, other port layouts: the port roles in the scripts would need changing. |
| OCTEON TX appliances (XGS 2100 and larger) | Not supported here | Different NPU; see [xgs-octeon-linux](https://github.com/turtle2a/xgs-octeon-linux). |

Do not assume compatibility from the model name. `preflight.sh` checks for
the Armada NPU (PCI `11ab:7080`) and changes nothing. The Armada appliances
found in the vendor property spec files are listed in
[docs/compatible-appliances.md](docs/compatible-appliances.md) and
[appliances/](appliances/README.md). That list is an inference from spec
files, not a test result: use it at your own risk.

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
| Host firewall (`ufw`), installed and enabled by the installer | Working: inbound from the management and LAN subnets only, nothing from the NPU link. [Rules and how to change them](docs/install-requirements.md#firewall-ufw) |
| SFP ports F1 / F2 | Not working yet. 10G SFP+ modules do not link with this project, even where a vendor compatibility table lists them (tested: Finisar FTLX8571D3BCL-FC, Mellanox MFM1T02A-SR). Do not buy modules for it yet; see [TODO.md](TODO.md) |
| PoE ports as LAN or WAN ports | Working (tested so far: PoE 1 as LAN) |
| Power over Ethernet on the PoE ports | Not yet confirmed |
| 4G/LTE modem in the aux bay (Sierra Wireless MC7455) | Supported by the host system: Debian 13 loads its driver (`qmi_wwan`) and the interfaces appear. Yours to configure; not tested with a SIM |
| Wi-Fi | No device seen on the test unit |

Open items are in [TODO.md](TODO.md). Measured results are in the
[Performance Changelog](PERFORMANCE_CHANGELOG.md); releases are in the
[Release Changelog](Release_Changelog.md).

## Firewall

`ufw` is installed and switched on by the installer, and stays on at every
start-up. The rules it adds:

    sudo ufw allow in from 10.1.1.0/28     # management subnet (found by the installer)
    sudo ufw allow in from 10.4.4.0/28     # LAN subnet
    sudo ufw route allow in on br-lan      # LAN hosts out through the appliance
    sudo ufw insert 1 deny in on mvmgmt0         # nothing in from the NPU link
    sudo ufw route insert 1 deny in on mvmgmt0   # nothing forwarded from the NPU link

All other inbound traffic, including the WAN ports, is blocked by `ufw`'s
default; the WAN firewall of this project stays on as well. To change a rule:

    sudo ufw status numbered                  # 1. list the rules with their numbers
    sudo ufw delete 4                         # 2. remove one (use the number shown)
    sudo ufw allow in from 192.168.50.0/24    # 3. add your own

More in [Install Requirements](docs/install-requirements.md#firewall-ufw).

## Vulnerabilities

Brief: the driver and scripts were reviewed for security and checked on the
test appliance. The findings that expose the router or the LAN to the WAN
are fixed; the remaining ones are listed with their status. Everything
lives in the [`vulnerabilities/`](vulnerabilities/) tree.

| Area | Where |
| --- | --- |
| Risks, corrections and status (A1 to A17) | [vulnerabilities/docs/vulnerability-mitigation.md](vulnerabilities/docs/vulnerability-mitigation.md) |
| Read-only check script | `vulnerabilities/scripts/xgs126-vuln-check.sh` |

| Risk | Status |
| --- | --- |
| WAN reaching the router or the LAN (A1, A2) | Fixed: WAN firewall, on by default. Not yet probed from a WAN-side host |
| NPU able to reach all host memory (A3) | Fixed: boot without `iommu=pt` |
| Boot script loading a driver from a home folder (A6) | Fixed |
| Driver hardening against a compromised NPU (A4, A5, A7) and two rare driver faults (A16, A17) | Open, planned for the next driver build |
| IPv6 on the WAN ports and the NPU link (A8) | Partly: the NPU link is closed by `ufw`; router advertisements still open |
| Accelerated flows after a rule change (A9), update script trust (A10) | Open |
| ssh password logins (A13) | Partly: `ufw` limits inbound to the management and LAN subnets; password logins are an operator setting |
| CPU mitigation boot options (A14, A15) | Open: operator settings |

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
| `docs/` | Requirements, boot loader, updates, compatible appliances |
| `appliances/` | One page per Armada appliance model |
| `Network and Ports/` | Port layout and network schematic |
| `driver/` | NPU driver source (built by DKMS) |
| `scripts/` | [Scripts overview, and the optional scripts](scripts/README.md) to switch DHCP, NAT or the firewall off and set the network up yourself |
| `scripts/mv7080/` | Boot scripts and [optional scripts](scripts/mv7080/README.md) |
| `scripts/tests/` | [Test scripts](scripts/tests/README.md) |
| `vulnerabilities/` | Vulnerability table and check script |

## Licence

GPL-2.0. See [LICENSE](LICENSE).
