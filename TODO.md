<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# TODO

## SFP ports (F1 / F2)

Status: not working yet. Do not buy modules for this project yet.

- Ports: `mvp15` = F1, `mvp14` = F2. Both come up at boot, no carrier.
- 10G SR modules (tested: Finisar FTLX8571D3BCL-FC, Mellanox MFM1T02A-SR)
  are read correctly by `ethtool -m` but do not link at 10G or forced 1G.
- Cause not yet known: either the cages are 1 Gb only, or the driver does
  not switch the ports on properly (laser, speed mode). Cage type is not
  yet confirmed.
- [ ] Check the port speed mode the NPU is given for F1 / F2.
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

## 4G/LTE modem and Wi-Fi (aux bay slot, SIM holder)

- 4G/LTE modem: Sierra Wireless AirPrime MC7455 (USB `1199:9071`). Debian 13
  supports it with the mainline driver `qmi_wwan` (two `wwp...` interfaces,
  `/dev/cdc-wdm*`). Not tested with a SIM and not set up by this project.
- Wi-Fi: no Wi-Fi device is seen by Linux on the test unit.
- [ ] 4G/LTE as a WAN connection with a SIM (ModemManager), and firewall
      rules for it: the WAN firewall of this project covers `mvp` ports only.
- [ ] Wi-Fi: find out whether a module is fitted and which.

## Installer and optional scripts

- Debian 13: install, `uninstall.sh`, `uninstall.sh --remove-all` and a clean
  install passed, each with a full power-off boot.
- `mvp-port-role.sh`: `status` and the LAN role passed (PoE 1).
- [ ] Linux Mint 22.3: retest (NetworkManager and Kea 2.4).
- [ ] dnf ,apt and yum updates: ran on hardware without consequence.
- [ ] `mvp-port-role.sh` WAN and NAT roles, `mvp-nat-ctl.sh`,
      `xgs-repo-update.sh`: not yet run on hardware.
- [ ] WAN firewall: probe from a host on the WAN side.
- [ ] Acceleration with a WAN port other than Port 10.
