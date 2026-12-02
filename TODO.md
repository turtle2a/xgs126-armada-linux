<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# TODO

## SFP ports (F1 / F2)

Status: not working yet. Parked until 1 Gb optics are available.

- Ports: `mvp15` = F1, `mvp14` = F2. Both come up at boot, no carrier.
- The cages are 1 Gb SFP (1000BASE-X), not SFP+. 10G-only modules
  (tested: Finisar FTLX8571D3BCL-FC, Mellanox MFM1T02A-SR) are read
  correctly by `ethtool -m` but do not link at 10G or forced 1G.
- [ ] Test with 1000BASE-SX modules at both ends (multimode LC fibre).
- [ ] Give the ports a role in `scripts/mv7080/mvp-bringup.sh`
      (currently only raised: not bridged, no DHCP).
- [ ] Run the acceleration tests over SFP.
- [ ] Fix the module diagnostics (DOM) readout: `ethtool -m` values past
      EEPROM offset 255 are invalid.
- [ ] Confirm the TX laser is enabled when the port is up.

## PoE ports (PoE 1 / PoE 2 = Port 11 / Port 12)

- Data works on PoE 1 as a LAN port (DHCP, NAT, accelerated).
- [ ] Same test on PoE 2.
- [ ] Power delivery with a cable-powered device: not yet confirmed.
- [ ] No power control or readout in the driver.

## Installer and optional scripts

- Install on Debian 13: passed, including a full power-off boot.
- [ ] `uninstall.sh`, then a clean install: not yet run.
- [ ] dnf and yum: not yet run on hardware.
- [ ] `mvp-port-role.sh`, `mvp-nat-ctl.sh`, `xgs-repo-update.sh`: not yet run
      on hardware.
- [ ] Acceleration with a WAN port other than Port 10.
