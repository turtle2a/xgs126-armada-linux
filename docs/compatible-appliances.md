<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Appliances that may be compatible

> **Disclaimer.** This project is verified on **one** appliance only: an XGS 126
> (Armada NPU, PCI `11ab:7080`). Everything else in this table is an *inference
> from the vendor appliance property spec files*, not a test result. Hardware
> with a similar name can use different switch wiring, PCI IDs and firmware. Do
> not run the installer on hardware you cannot recover, and test at your own
> risk. This project is not affiliated with or endorsed by any appliance vendor.

## How this was derived

The property file for each appliance has an `NPU=` field. 20 spec files report
`ARMADA`: the same NPU family as the tested XGS 126.

## Armada

| Model | CPU cores | RAM | Port layout (spec string) | Status |
|---|---|---|---|---|
| XGS87 | 2 | 4GB | `Port4_F1` | ⚪ Unknown (same NPU family, other port layout) |
| XGS87w | 2 | 4GB | `Port4_F1` | ⚪ Unknown (same NPU family, other port layout) |
| XGS107 | 2 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) |
| XGS107w | 2 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) |
| XGS116 | 4 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) |
| XGS116w | 4 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) |
| XGS116w-VCR | 4 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) |
| **XGS126** | 4 | 6GB | `Port12_F2` | ✅ **Tested** |
| XGS126w | 4 | 6GB | `Port12_F2` | 🟡 Possible (same port layout as the tested model) |
| XGS136 | 4 | 8GB | `Port12_F2` | 🟡 Possible (same port layout as the tested model) |
| XGS136w | 4 | 8GB | `Port12_F2` | 🟡 Possible (same port layout as the tested model) |
| XGS138 | 4 | 8GB | `Port6_F2` | ⚪ Unknown (same NPU family, other port layout) |

One page per spec file is in [appliances/](../appliances/README.md).

## Reading the port layout string

`PortN_Fx` is the number of copper ports (`N`) and fibre or SFP ports (`x`),
for example `Port12_F2` is 12 copper plus 2 fibre. The port roles in this
project's scripts (see [Port Layout](../Network%20and%20Ports/Port%20Layout.md))
are written for the XGS 126. A model with another layout needs its own port
map before the scripts fit.

## Other NPU families

Appliances with an OCTEON TX or TX2 NPU (XGS 2100 and larger) are not covered
here: see [xgs-octeon-linux](https://github.com/turtle2a/xgs-octeon-linux).

## Help wanted

If you test another model, please report the PCI ID (`lspci -nn | grep 11ab`),
the output of `preflight.sh`, and whether the `mvp` ports appear. Remove serial
numbers and MAC addresses before posting.
