create_clock -period 27MHz [get_ports CLK27_A12]
create_clock -period 74.25MHz [get_ports PLL1[0]]
create_clock -period 7.1MHz [get_ports PLL1[1]]
create_clock -period 4.5MHz [get_ports PLL1[2]]
create_clock -period 74.25MHz [get_ports PLL2[0]]
create_clock -period 7.1MHz [get_ports PLL2[1]]
create_clock -period 4.5MHz [get_ports PLL2[2]]

derive_pll_clocks

# SDRAM1_CLK as it leaves the FPGA: 180 degrees after the clock of the SDRAM controller
create_generated_clock -name sdram1_clk \
  -source [get_pins {pll_atari1|altpll_component|auto_generated|pll1|clk[3]}] \
  [get_ports {SDRAM1_CLK}]

derive_clock_uncertainty

set_clock_groups -asynchronous \
  -group { CLK27_A12 } \
  -group { PLL1[0] } \
  -group { PLL1[1] } \
  -group { PLL1[2] } \
  -group { PLL2[0] } \
  -group { PLL2[1] } \
  -group { PLL2[2] } \
  -group { pll_aud1|altpll_component|auto_generated|pll1|clk[0] } \
  -group { pll_aud1|altpll_component|auto_generated|pll1|clk[1] } \
  -group { pll_vdac1|altpll_component|auto_generated|pll1|clk[0] } \
  -group { 
			  pll_atari1|altpll_component|auto_generated|pll1|clk[0] \
			  pll_atari1|altpll_component|auto_generated|pll1|clk[1] \
           pll_atari1|altpll_component|auto_generated|pll1|clk[2] \
           pll_atari1|altpll_component|auto_generated|pll1|clk[3] \
           sdram1_clk } \
  -group { pll_hdmi1|altpll_component|auto_generated|pll1|clk[0] \
           pll_hdmi1|altpll_component|auto_generated|pll1|clk[1] } 
			  			 
# ---------------------------------------------------------------------------
# Atari RAM: external async SRAM2 (IS61WV-10, 10ns), driven by sram.vhdl.
# Write strobe, write data, DQ enable and OE are IOE registers placed by
# construction (see sram.vhdl), so they need no output delay here.
#
# During a write the SRAM pins take sram.vhdl's registered address and byte
# lanes through a read/write mux. They must be at the pins before WE falls,
# which is E+T/2 (8.8ns) plus WE's clock latency and IOE clock-to-pin time.
# set_max_delay has no latch clock here (no output delay on these ports), so it
# is a plain launch-to-pin check that includes the launch clock latency. 13.0ns
# is 8.8ns plus a fast-corner estimate (~4.2ns) of WE's latency + tco, so it
# compares slow-corner address arrival against an early WE fall.
#
# Reads still see the core's address combinationally and have two clk cycles
# to settle, as before; those paths are left unconstrained, as before.
#
# Read data: valid at the pin no later than 11.0ns after the edge that drops
# OE (IOE-packed OE tco + tDOE 4.5ns + board), captured by the next edge.
# SRAM2_A[19:18] and SRAM2_CE_N are tied constant and have no timing paths.
# ---------------------------------------------------------------------------
set sram_clk [get_clocks {pll_atari1|altpll_component|auto_generated|pll1|clk[1]}]

set_max_delay -from [get_registers {*sram1|wr_addr_reg[*] *sram1|wr_lb_n_reg *sram1|wr_ub_n_reg *sram1|write_reg*}] \
              -to   [get_ports {SRAM2_A[*] SRAM2_LB_N SRAM2_UB_N}] 13.0

# Back-to-back (posted) writes: the next write's address is loaded at the same
# edge WE rises, so the address may only change after WE has risen at the pin.
# WE comes from an IOE register; require the address path (launch latency
# included) to be at least ~WE's latency + IOE clock-to-pin. Compare with
# SRAM2_W_N's clock-to-output in the datasheet report if this is tight.
set_min_delay -from [get_registers {*sram1|wr_addr_reg[*] *sram1|wr_lb_n_reg *sram1|wr_ub_n_reg}] \
              -to   [get_ports {SRAM2_A[*] SRAM2_LB_N SRAM2_UB_N}] 5.0

set_input_delay -clock $sram_clk -max 11.0 [get_ports {SRAM2_D[*]}]
set_input_delay -clock $sram_clk -min  1.5 [get_ports {SRAM2_D[*]}]

# ---------------------------------------------------------------------------
# VBXE RAM: external async SRAM1 (10ns), driven by sram_registered.vhdl.
# Its outputs are all IOE registers, so writes are timed by construction.
# Reads have two clk cycles from the address register to the capture edge.
# Data is at the pin no later than 17.0ns after the first edge: IOE clock-to-pin
# (~5ns) + tAA 10ns + board. OE falls T/4 later but tDOE is only 4.5ns.
# ---------------------------------------------------------------------------
set_input_delay -clock $sram_clk -max 17.0 [get_ports {SRAM1_D[*]}]
set_input_delay -clock $sram_clk -min  1.5 [get_ports {SRAM1_D[*]}]
set_multicycle_path -setup -end 2 -from [get_ports {SRAM1_D[*]}]
set_multicycle_path -hold  -end 1 -from [get_ports {SRAM1_D[*]}]

# ---------------------------------------------------------------------------
# SDRAM, driven by sdram_pins.vhdl. All of its registers are in the IOEs.
#
# The boards have a Winbond W9825G6KH-6 (LCSC C62246): at cas latency 3, 5.0ns access and 3.0 hold.
# These are a bit wider, as on the EclaireXL v3, to cover the AS4C16M16SA of the schematic (-6: 5.0, 2.5)
# and the IS42S16160J (5.4, 2.5) too.
# Traces at 6ps/mm, from board/kicad: the clock is 27mm with its series resistor, the others 5 to 26mm.
# ---------------------------------------------------------------------------
set sdram_setup 1.5
set sdram_hold 1.0
set sdram_access 5.4
set sdram_output_hold 2.5
set sdram_trace_clock 0.16
set sdram_trace_min 0.03
set sdram_trace_max 0.16

set sdram_outputs [get_ports {SDRAM1_DQ[*] SDRAM1_A[*] SDRAM1_BA[*] SDRAM1_RAS_N SDRAM1_CAS_N SDRAM1_WE_N SDRAM1_CS_N SDRAM1_CKE SDRAM1_LDQM SDRAM1_UDQM}]

# Commands and write data: taken by the SDRAM at the next edge of SDRAM1_CLK
set_output_delay -clock sdram1_clk -max [expr {$sdram_setup + $sdram_trace_max - $sdram_trace_clock}] $sdram_outputs
set_output_delay -clock sdram1_clk -min [expr {-$sdram_hold + $sdram_trace_min - $sdram_trace_clock}] $sdram_outputs

# Read data: taken at the second edge of CLK112 after the edge of SDRAM1_CLK that it comes from
set_input_delay -clock sdram1_clk -max [expr {$sdram_access + $sdram_trace_clock + $sdram_trace_max}] [get_ports {SDRAM1_DQ[*]}]
set_input_delay -clock sdram1_clk -min [expr {$sdram_output_hold + $sdram_trace_clock + $sdram_trace_min}] [get_ports {SDRAM1_DQ[*]}]
set_multicycle_path -setup -end -from [get_clocks sdram1_clk] \
  -to [get_clocks {pll_atari1|altpll_component|auto_generated|pll1|clk[2]}] 2

# Waive port rate check on DAC outputs.
# Slow/100C model is overly pessimistic for 5-40C operating range.
# THS7316 36MHz reconstruction filter absorbs any marginal edge timing.
#set_max_delay -to [get_ports {VDAC_R VDAC_G VDAC_B}] 4.210

#  -group { \
#    pll_acore_inst|pll_acore_inst|altera_pll_i|cyclonev_pll|counter[0].output_counter|divclk \
#    pll_acore_inst|pll_acore_inst|altera_pll_i|cyclonev_pll|counter[1].output_counter|divclk \
#    pll_acore_inst|pll_acore_inst|altera_pll_i|cyclonev_pll|counter[2].output_counter|divclk \
#    pll_acore_inst|pll_acore_inst|altera_pll_i|cyclonev_pll|counter[3].output_counter|divclk \
#    pll_acore_inst|pll_acore_inst|altera_pll_i|cyclonev_pll|fpll_0|fpll|vcoph[0]  \
#  } \
#  -group { \
#    pll_hdmi_inst|pll_hdmi_inst|altera_pll_i|general[0].gpll~FRACTIONAL_PLL|vcoph[0] \
#    pll_hdmi_inst|pll_hdmi_inst|altera_pll_i|general[0].gpll~PLL_OUTPUT_COUNTER|divclk \
#    pll_hdmi_inst|pll_hdmi_inst|altera_pll_i|general[1].gpll~PLL_OUTPUT_COUNTER|divclk \
#  } \
#  -group { \
#    pllusbinstance|pll_usb_inst|altera_pll_i|general[0].gpll~FRACTIONAL_PLL|vcoph[0] \
#    pllusbinstance|pll_usb_inst|altera_pll_i|general[0].gpll~PLL_OUTPUT_COUNTER|divclk \
#  }

#set_max_skew -to [get_ports {USB1DP USB1DM}] 1
#set_max_skew -to [get_ports {USB2DP USB2DM}] 1

#create_generated_clock -name sdram_clk -source pll_acore_inst|pll_acore_inst|altera_pll_i|cyclonev_pll|counter[1].output_counter|divclk
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_DQ[*]]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_DQ[*]] 
#
#set_input_delay -clock sdram_clk -max 6.0 [get_ports DRAM_DQ[*]]
#set_input_delay -clock sdram_clk -min 0.0 [get_ports DRAM_DQ[*]] 
#
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_ADDR[*]]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_ADDR[*]] 
#
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_BA_0]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_BA_0] 
#
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_BA_1]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_BA_1] 
#
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_RAS_N]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_RAS_N]
#
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_CAS_N]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_CAS_N]
#
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_WE_N]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_WE_N]
#
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_LDQM]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_LDQM]
#
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_UDQM]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_UDQM]
#
#set_output_delay -clock sdram_clk -max 6.0 [get_ports DRAM_CKE]
#set_output_delay -clock sdram_clk -min -1.0 [get_ports DRAM_CKE]
#
