# FPGA HDL files

## eclairexl_port: board revisions

`eclairexl_port/tonnere.qpf` has one Quartus revision per board:

| Revision | Board | Output |
|---|---|---|
| `tonnere_051` | 0.51 prototype (with rework wires) | `output_files/tonnere_051.sof` |
| `tonnere_061` | 0.61 | `output_files/tonnere_061.sof` |

Both revisions use the same `tonnere.vhdl`. Each revision qsf only does:

- `source tonnere_common.tcl`: device, file list, timing, I/O standards. Shared.
- `source pins_0.5x.tcl` / `pins_0.61.tcl`: pin locations. These were generated from the board netlists.
- `set_parameter -name BOARD_REV 51|61`: selects the board-specific logic in `tonnere.vhdl` (video DAC, FPGA_GPIO, S/PDIF).

The 0.51 revision parks ports that the board doesn't have (VDAC bits 3..0, FPGA_GPIO0-3, S/PDIF) on balls that are unconnected on 0.51, and drives them 'Z'.

When Quartus saves GUI changes, they go into the active revision's qsf. Move anything that isn't board-specific into `tonnere_common.tcl`.
