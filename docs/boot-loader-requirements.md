<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Boot loader requirements

## Get Linux onto the appliance (mandatory)

The XGS 126 has no video output, so a normal installer cannot be used on it
directly. Use one of these two ways.

**A. Donor PC.** Install the distribution on the appliance's drive, or on a
USB drive, while it is connected to the donor PC. Before moving it to the
appliance, set the serial console in `/etc/default/grub` and run
`update-grub` (Debian type) or `grub2-mkconfig` (Fedora type):

    GRUB_CMDLINE_LINUX="console=tty0 console=ttyS0,115200n8"
    GRUB_TERMINAL="console serial"
    GRUB_SERIAL_COMMAND="serial --speed=115200 --unit=0 --word=8 --parity=no --stop=1"

Recommended, in the same file: keep the serial console readable. Without
`quiet` every kernel and driver message is printed on it, which makes the
login prompt hard to use.

    GRUB_CMDLINE_LINUX_DEFAULT="quiet splash"

Also install and enable `openssh-server` (and XRDP if you want a remote
desktop), and set up the USB Ethernet adapter while it is plugged into the
donor PC, so the appliance can be reached and has internet access over it
from the first boot. Recommended: a manual (fixed) address, gateway and DNS
instead of DHCP; it then works without a DHCP server on your network and
stays reachable as a failsafe. Bind those settings to the adapter's hardware
(MAC) address. Check that SSH and XRDP work over the adapter on the donor PC
before moving the drive to its USB NVMe holder or back into the appliance.

Do not add `iommu=pt` to the kernel options: without it the IOMMU limits the
NPU to the memory the driver gives it. Tested with `amd_iommu=on`.

**B. USB stick.** Write the installer ISO to a stick with a tool that leaves
the files editable, then on the stick:

- at the top of `/boot/grub/grub.cfg` add

      serial --unit=0 --speed=115200 --word=8 --parity=no --stop=1
      terminal_input serial console
      terminal_output serial console

- on the `linux` line of the boot entry add `console=ttyS0,115200n8`.

Power the appliance on from cold with the stick and the USB Ethernet adapter
plugged in, and install over the serial console. Set the same three GRUB
lines as in A on the installed system.

If the console shows unreadable characters, the speed is wrong: switch
between the two profiles.

Then boot the appliance, log in over the serial console or the USB Ethernet
adapter, and continue below.

Then continue with [Install Requirements](install-requirements.md).
