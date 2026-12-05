<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Install Requirements

For the XGS 126 (Armada NPU, PCI `11ab:7080`). Tested on Debian 13.

## Before you start

**Mandatory, before anything else:**

- A compatible USB Ethernet adapter (ASIX AX88772A as tested, Netgear, or
  any other adapter supported by Linux / Debian) to connect the appliance
  to your LAN switch; see the
  [Network Schematic](../Network%20and%20Ports/Network%20Schematic%20Readme.md).
- Linux installed on the drive in a donor PC, with the adapter set up
  there: see [Boot Loader Requirements](boot-loader-requirements.md). The
  drive can be the appliance's NVMe drive in a USB holder, or a USB stick.
  The appliance has no video output and installing over the serial console
  alone has not worked, so this cannot be skipped.

Nothing works without these two.

The details:

- A USB Ethernet adapter: the only network port that works before the driver
  is installed. Keep it for management afterwards.

  | | |
  | --- | --- |
  | Adapter used for all testing | ASIX AX88772A chipset, USB 2.0, 100 Mbit/s |
  | USB ID | `0b95:772a` |
  | Linux driver | `asix` (in the mainline kernel, nothing to install) |

  On Linux the chipset matters little: any adapter with a driver in the
  mainline kernel should work, including the common ASIX and Realtek based
  ones sold under other brand names. Only the adapter above is tested. To
  see what an adapter is, plug it into the donor PC and run `lsusb`.

  **Hint:** an adapter with the AX88772A chipset is the safe choice. On
  Linux others should work too, but if you later run another system on this
  appliance, such as pfSense or FreeBSD, the chipset decides whether the
  adapter works at all: far fewer are supported there. The AX88772A has
  been used on pfSense for years (FreeBSD driver `axe`).
- A serial console cable and a terminal program (PuTTY, minicom, screen)
  with two profiles: 38400 8N1 for the appliance BIOS, 115200 8N1 for Linux.
  No flow control.
- A donor PC (any x86-64 machine with a screen).
- Internet access for the packages, through the USB Ethernet adapter.
  Configure the adapter fully (address, gateway and DNS) on the donor PC,
  with the adapter plugged into it, before the drive goes into the
  appliance. Recommended: set the address, gateway and DNS manually (fixed,
  not DHCP), so it also works on a
  network without a DHCP server and stays reachable as a failsafe. Check on
  the donor PC that SSH (and XRDP, if you use it) work over the adapter
  before you move the drive. The installer downloads packages and `git clone` fetches the
  project, so both need a working internet connection on the adapter, with
  name resolution. Check on the appliance before installing:

      ping -c 2 github.com

## 0. Get Linux onto the appliance (mandatory)

The XGS 126 has no video output. Linux is installed with a donor PC,
and the serial console must be set in GRUB first: see
[Boot Loader Requirements](boot-loader-requirements.md). Do that before
anything below.

## 1. Packages

`install.sh` installs these itself. To install them by hand instead:

Debian, Ubuntu, Mint:

    sudo apt-get update
    sudo apt-get install -y dkms build-essential linux-headers-$(uname -r) kmod \
        iproute2 procps busybox ethtool pciutils iptables nftables \
        kea-dhcp4-server git gh curl tcpdump iperf3 net-tools bridge-utils ufw

Fedora, RHEL type (dkms and ufw come from EPEL on RHEL):

    sudo dnf install -y dkms gcc make binutils kernel-devel-$(uname -r) kmod \
        iproute iproute-tc procps-ng busybox ethtool pciutils iptables nftables \
        kea git gh curl tcpdump iperf3 net-tools bridge-utils ufw

## 2. Install

    git clone https://github.com/turtle2a/xgs126-armada-linux.git
    cd xgs126-armada-linux
    sudo /bin/sh preflight.sh
    sudo /bin/sh install.sh

`preflight.sh` only checks the hardware and changes nothing.
Options of `install.sh`:

| Option | Meaning |
| --- | --- |
| `--replace-managed` | Replace installed files that differ (old ones are kept in `/var/backups/xgs126-linux`). |
| `--no-dhcp` | Leave the LAN DHCP server alone. |

If `install.sh` stops with `installed file(s) differ from this folder`, it has
changed nothing. It found files from an earlier install, or ones placed by
hand, that are not the same as in this folder, and lists them. Run it again
with the switch:

    sudo /bin/sh install.sh --replace-managed

The old files are kept in `/var/backups/xgs126-linux`. This can also happen
after an uninstall, because `uninstall.sh` leaves files it did not recognise.

## 3. Power off and on

The driver loads at the next full power-off and power-on; a reboot is not
enough. Then check:

    sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/accel.sh show

## Firewall (ufw)

`ufw` is part of the standard install. `install.sh` installs it if it is
missing, adds the basic rules below and enables it, so it is also on at
every boot. It works next to the WAN firewall of this project
(`mvp-wan-fw.sh`), which stays on.

To install it yourself first (the installer does this when `ufw` is missing):

    # Debian, Ubuntu, Mint
    sudo apt-get update
    sudo apt-get install -y ufw

    # Fedora
    sudo dnf install -y ufw

    # RHEL type (ufw comes from EPEL)
    sudo dnf install -y epel-release
    sudo dnf install -y ufw

Fedora and the RHEL type run `firewalld` by default. The installer does not
run two firewalls: with `firewalld` active it leaves the firewall alone and
warns. To use `ufw` there, run `sudo systemctl disable --now firewalld`
first, then the installer.

The basic rules:

    sudo ufw allow in from 10.1.1.0/28     # management subnet
    sudo ufw allow in from 10.4.4.0/28     # LAN subnet
    sudo ufw route allow in on br-lan      # LAN hosts out through the appliance
    sudo ufw insert 1 deny in on mvmgmt0         # nothing in from the NPU link
    sudo ufw route insert 1 deny in on mvmgmt0   # nothing forwarded from the NPU link

- The management subnet is found by the installer: the subnet of every port
  that is not an NPU port and has an address when it runs. No port name is
  assumed, so a USB Ethernet adapter is handled like an onboard port. The
  port is only read, never configured. `10.1.1.0/28` is the test appliance's.
- If no such port has an address, the installer adds no management rule,
  warns, and does not enable `ufw` (so it cannot lock you out). Run it again
  with the subnet: `sudo XGS_UFW_MGMT_NET=<subnet> /bin/sh install.sh`.
- The LAN subnet and the bridge name come from `/etc/xgs-mv7080.conf`
  (`MVP_LAN_ADDR`, `MVP_LAN_BR`), or the defaults shown.
- The first two rules go by source subnet and are not tied to a port name
  or a service port: ssh on the standard port 22, or on any other port, is
  reachable from those two subnets only.
- The NPU is a separate system inside the appliance. Its control link
  (`mvmgmt0`) gets two deny rules, placed first: nothing new comes in from
  it and nothing is forwarded from it. Replies to what the host started
  and ICMPv6 still pass. Acceleration does not use these paths and is not
  affected. `XGS_UFW_NPU_ISOLATE=0` before the command leaves the two
  rules out.
- `ufw` blocks all other inbound traffic by default, which includes the WAN
  ports, and allows outbound traffic by default. No other rules are needed.
- To leave the firewall alone: `sudo XGS_UFW=0 /bin/sh install.sh`.

To change a rule, for example to allow a different subnet:

    sudo ufw status numbered                  # 1. list the rules with their numbers
    sudo ufw delete 4                         # 2. remove one (use the number shown)
    sudo ufw allow in from 192.168.50.0/24    # 3. add your own

The changes last across restarts. Do not remove the rule for the subnet you
are logged in from. Leave the two `mvmgmt0` rules in place. If you change the LAN subnet, replace the LAN rule the
same way.

## Ports after install

| Port | Role |
| --- | --- |
| Port 1 | Management, fixed address, no DHCP |
| Ports 2 to 8 | LAN bridge `10.4.4.10/28`, DHCP served |
| Port 10 | WAN, address by DHCP, NAT |
| Port 9 | Second WAN, address by DHCP |
| Ports 11, 12 (PoE), F1, F2 | Up, no role until set |

The full table with the Linux names, the firewall and where each setting
lives is in [Port Layout](../Network%20and%20Ports/Port%20Layout.md); the recommended wiring is in
[Network Schematic](../Network%20and%20Ports/Network%20Schematic%20Readme.md).

To change roles, NAT or DHCP see
[scripts/mv7080/README.md](../scripts/mv7080/README.md). Settings are in
`/etc/xgs-mv7080.conf`.

If you configure a port by hand (role `manual`, or the USB Ethernet adapter)
in NetworkManager or another tool, bind the settings to the port's permanent
hardware (MAC) address, not to its name. The settings then stay with the port
if a name ever changes. Each port's address is shown by `ip -br link`.

On systems with NetworkManager the installer adds
`/etc/NetworkManager/conf.d/zz-unmanaged-mv7080.conf`, which tells it to leave
the `mvp` ports alone. It takes effect at the next start-up. Without it (seen
on Linux Mint 22.3) NetworkManager takes a LAN port out of the bridge as soon
as a cable is plugged in, and the host on that port gets no address. Do not
create NetworkManager profiles for `mvp` ports, and do not save the `br-lan`
entry shown in its connection editor.

## Re-install

To install again over an existing install, for example after copying newer
files into the folder:

    sudo /bin/sh install.sh --replace-managed

No uninstall is needed first. Only files that changed are replaced; the old
ones are kept in `/var/backups/xgs126-linux`. Packages and the driver are
left alone unless they changed. Nothing that is running is interrupted. If
the driver or the boot scripts changed, power the appliance fully off and on
afterwards.

Without `--replace-managed` the installer lists the files that differ and
changes nothing.

## Update

If the folder is a git clone, this fetches the new version from GitHub and
re-installs only when installed files changed:

    sudo /bin/sh xgs-repo-update.sh

`/bin/sh xgs-repo-update.sh --check` only reports what is new.

If you copied the files by hand instead, copy the new ones over the old and
run the re-install command above:

    sudo /bin/sh install.sh --replace-managed

Either way it says whether a full power-off is needed.

More detail, including kernel updates: [Updates](updates.md).

## Uninstall

In brief here; the full list is in [Uninstall](../uninstall_readme.md).

    sudo /bin/sh uninstall.sh

The driver and ports keep running until the next power-off. Packages and
`/etc/xgs-mv7080.conf` are left in place.
Files that differ from this folder are left as well, and the uninstaller
lists them under `still present under /usr/local/xgs126/linux`. To remove
those too, for a clean start:

    sudo /bin/sh uninstall.sh --remove-all

Copies are kept in `/var/backups/xgs126-linux`. Without this switch, a later
install needs `--replace-managed` (see Install).

## Do not change

Leave the `mvmgmt0` interface and its NetworkManager handling alone. Changing
them can take down the USB Ethernet adapter, and recovery then needs the
serial console. The boot message `99-unmanaged-mvmgmt.conf not found` is
harmless.
