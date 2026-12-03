<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Appliance directory

> **Disclaimer.** Generated from the vendor appliance property spec files. Only the XGS 126 is tested; every other entry is an inference. Hardware with a similar name may differ in wiring, PCI IDs and firmware. Use at your own risk; not affiliated with any vendor.

## Armada appliances possibly suitable for this install

Only appliances whose spec file reports an Armada NPU. Run `preflight.sh`
first: it checks for the NPU (PCI `11ab:7080`) and changes nothing.

| Model | NPU | Cores | RAM | Port layout | Likelihood | Spec |
|---|---|---|---|---|---|---|
| XGS87 | ARMADA | 2 | 4GB | `Port4_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs87_sn01.md) |
| XGS87w | ARMADA | 2 | 4GB | `Port4_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs87w_sn01.md) |
| XGS107 | ARMADA | 2 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs107_sn01.md) |
| XGS107w | ARMADA | 2 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs107w_sn01.md) |
| XGS116 | ARMADA | 4 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs116_xn01.md) |
| XGS116 | ARMADA | 4 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs116_xn02.md) |
| XGS116w | ARMADA | 4 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs116w_xn01.md) |
| XGS116w | ARMADA | 4 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs116w_xn02.md) |
| XGS116w-VCR | ARMADA | 4 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs116w-vcr_xn01.md) |
| XGS116w-VCR | ARMADA | 4 | 4GB | `Port8_F1` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs116w-vcr_xn02.md) |
| XGS126 | ARMADA | 4 | 6GB | `Port12_F2` | 🟡 Most likely (other revision of the tested model) | [file](armada/xgs126_xn01.md) |
| XGS126 | ARMADA | 4 | 6GB | `Port12_F2` | ✅ **Tested** | [file](armada/xgs126_xn02.md) |
| XGS126w | ARMADA | 4 | 6GB | `Port12_F2` | 🟡 Possible (same port layout as the tested model) | [file](armada/xgs126w_xn01.md) |
| XGS126w | ARMADA | 4 | 6GB | `Port12_F2` | 🟡 Possible (same port layout as the tested model) | [file](armada/xgs126w_xn02.md) |
| XGS136 | ARMADA | 4 | 8GB | `Port12_F2` | 🟡 Possible (same port layout as the tested model) | [file](armada/xgs136_xn01.md) |
| XGS136 | ARMADA | 4 | 8GB | `Port12_F2` | 🟡 Possible (same port layout as the tested model) | [file](armada/xgs136_xn02.md) |
| XGS136w | ARMADA | 4 | 8GB | `Port12_F2` | 🟡 Possible (same port layout as the tested model) | [file](armada/xgs136w_xn01.md) |
| XGS136w | ARMADA | 4 | 8GB | `Port12_F2` | 🟡 Possible (same port layout as the tested model) | [file](armada/xgs136w_xn02.md) |
| XGS138 | ARMADA | 4 | 8GB | `Port6_F2` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs138_xn01.md) |
| XGS138 | ARMADA | 4 | 8GB | `Port6_F2` | ⚪ Unknown (same NPU family, other port layout) | [file](armada/xgs138_xn02.md) |

`PortN_Fx` is the number of copper ports (`N`) and fibre or SFP ports (`x`):
`Port12_F2` is 12 copper plus 2 fibre.

Appliances with an OCTEON NPU (XGS 2100 and larger) are a different design
and are covered by the
[xgs-octeon-linux](https://github.com/turtle2a/xgs-octeon-linux) project.
