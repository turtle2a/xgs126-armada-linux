<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Boot loader requirements

## Get Linux onto the appliance (mandatory)

The XGS 126 has no video output, so a normal installer cannot be used on it
directly, and installing over the serial console alone has not worked. Use a
donor PC (any x86-64 machine with a screen). This is how the tested install
was made.

**Step 1. Remove the NVMe drive from the appliance and place it in a USB
NVMe caddy.**

**Step 2. Plug the caddy into the donor PC and install Linux on the drive.**

- Boot the donor PC from the distribution's installer USB stick and install
    onto the drive in the caddy (USB to USB). 

- The installer does not install over its own USB stick; it picks the NVMe or larger drive. 

- If the donor PC has a disk/s of its own, check that the target shown is the drive 
    in the caddy and no tother disk are conencted by the data cable at qa minimum. 
    Then boot the donor PC from the caddy drive and, still on the donor PC:

1. Set the GRUB options below.
2. Install and enable `openssh-server` (and XRDP if you want a remote
   desktop).
3. Plug the USB Ethernet adapter into the donor PC and set it up.
   Recommended: a manual (fixed) address, gateway and DNS instead of DHCP,
   bound to the adapter's hardware (MAC) address. It then works without a
   DHCP server on your network and stays reachable as a failsafe.
4. Check that SSH (and XRDP) work over the adapter.

**Step 3. Fit the drive back into its NVMe slot in the appliance, plug in
the USB Ethernet adapter, and power on.** The appliance is then reachable
over the adapter and the serial console. The BIOS normally boots the
internal drive by itself when no USB drive is plugged in; if it does not,
set the internal drive as the boot device in the BIOS.

For testing, the drive can also stay in the USB caddy: plug the caddy into
the appliance and it boots from it. Changing to another system is then easy:
power off, pull one USB drive out and plug the other in. The NVMe slot
inside the appliance is delicate and harder to reach, and this way the lid
can stay on.

Instead of the appliance's own drive, another SSD or NVMe drive that can be
connected to the appliance or fitted in its NVMe slot can be used in the
same way.

## GRUB options

In `/etc/default/grub`. The installer does not change the boot loader.

| | Setting | Why |
| --- | --- | --- |
| **Mandatory** | `GRUB_CMDLINE_LINUX="console=tty0 console=ttyS0,115200n8"` | Serial console. Without these three lines nothing is shown and you cannot log in locally. |
| **Mandatory** | `GRUB_TERMINAL="console serial"` | |
| **Mandatory** | `GRUB_SERIAL_COMMAND="serial --speed=115200 --unit=0 --word=8 --parity=no --stop=1"` | |
| **Highly recommended** | `GRUB_CMDLINE_LINUX_DEFAULT="quiet splash"` | Keeps kernel messages off the serial console, so the login prompt stays usable. Already the default on most systems; check that it is there. |
| Optional | `amd_iommu=on` | Tested with it. |
| **Do not use** | `iommu=pt` | Lets the NPU reach all host memory. |

**Warning: options that lower security.** They may increase speed; that is
not verified here. Use them only if you accept the risk.

| Option | What it switches off |
| --- | --- |
| `spectre_v2=off`, `spec_rstack_overflow=off` | CPU side-channel protections |
| `clearcpuid=smap` | A kernel memory protection (SMAP) |
| `iommu=pt` | IOMMU limits on the NPU (see above: do not use) |

Keep any options already on a line and add the settings of the first table
to them. Then apply:

    sudo update-grub                                  # Debian, Linux Mint
    sudo grub2-mkconfig -o /boot/grub2/grub.cfg       # Fedora type

Then boot the appliance, log in over the serial console or the USB Ethernet
adapter, and continue with [Install Requirements](install-requirements.md).
