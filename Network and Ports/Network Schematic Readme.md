<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Network schematic during installation (recommended)

See [Install Requirements](../docs/install-requirements.md) and
[Boot Loader Requirements](../docs/boot-loader-requirements.md) for the requirements
and the steps. The ports are listed in [Port Layout](Port%20Layout.md).

```
  management PC ----+
                    |
              [ LAN switch ]         management network, not the internet
                    |
          USB Ethernet adapter
                    |
        +-----------+------------------------------+
        |  XGS 126        front USB                |
        |                                          |
        |  serial console ---- PC with a terminal  |
        |  rear faceplate ports:                   |
        |    Port 10 (WAN, mvp3) -- internet router|
        |    Ports 2 to 8 --------- LAN hosts      |
        +------------------------------------------+
```

- Set up the USB Ethernet adapter on the donor PC after installing Linux
  there, before the drive is moved to the appliance. Recommended: give it a
  manual (fixed) address, gateway and DNS, not DHCP. It then works on a
  network without a DHCP server and stays reachable as a failsafe. The
  drive can be the appliance's own NVMe drive, a USB stick or another drive.
- Still on the donor PC, check that SSH works over the adapter, and XRDP if
  you use a remote desktop. Only then move the drive to its USB NVMe holder
  or back into the appliance.
- During development the NVMe drive of the XGS 126 was taken out, put in a
  USB NVMe holder and plugged into the rear USB port; the USB Ethernet
  adapter was plugged into the front USB port.
- Connect the USB Ethernet adapter to a switch on the network you use for
  management. Do not put it on a live internet (WAN) connection.
- Until the driver is installed the USB Ethernet adapter is the only working
  network port. Keep it connected afterwards as the way back in.
