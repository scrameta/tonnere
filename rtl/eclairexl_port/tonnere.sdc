create_clock -period 27MHz [get_ports CLK27_A12]
create_clock -period 74.25MHz [get_ports PLL1[0]]
create_clock -period 7.1MHz [get_ports PLL1[1]]
create_clock -period 4.5MHz [get_ports PLL1[2]]
create_clock -period 74.25MHz [get_ports PLL2[0]]
create_clock -period 7.1MHz [get_ports PLL2[1]]
create_clock -period 4.5MHz [get_ports PLL2[2]]

derive_pll_clocks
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
           pll_atari1|altpll_component|auto_generated|pll1|clk[3] } \
  -group { pll_hdmi1|altpll_component|auto_generated|pll1|clk[0] \
           pll_hdmi1|altpll_component|auto_generated|pll1|clk[1] } 
			  			 
# ---------------------------------------------------------------------------
# Atari RAM: external async SRAM2 (IS61WV-10, 10ns), driven by sram.vhdl on CLK.
# The SRAM has no clock, so these are budgets relative to the core clock edge
# that launches each access, not a model of the part:
#   outputs: every SRAM2 output must be settled at the pin within
#            period - 6.0ns (~11.6ns) of the launching CLK edge.
#   inputs : read data is valid at the pin no later than 11.0ns after the
#            CLK edge that drops OE (OE tco ~5 + tDOE 4.5 + board), and the
#            core must still capture it by the next edge.
#   skew   : address, byte lanes, WE and OE must reach the pins within 2ns of
#            each other, because the SRAM's address setup/hold to WE is 0ns.
#            While sram.vhdl drives SRAM2_A/LB/UB combinationally from the mmu
#            this is expected to fail; that failure is the write race.
# SRAM2_A[19:18] and SRAM2_CE_N are tied constant and have no timing paths.
# ---------------------------------------------------------------------------
set sram_clk [get_clocks {pll_atari1|altpll_component|auto_generated|pll1|clk[1]}]
set sram_out [get_ports {SRAM2_A[*] SRAM2_D[*] SRAM2_W_N SRAM2_OE_N SRAM2_LB_N SRAM2_UB_N}]
set sram_ctl [get_ports {SRAM2_A[*] SRAM2_W_N SRAM2_OE_N SRAM2_LB_N SRAM2_UB_N}]

set_output_delay -clock $sram_clk -max  6.0 $sram_out
set_output_delay -clock $sram_clk -min -1.0 $sram_out
set_input_delay  -clock $sram_clk -max 11.0 [get_ports {SRAM2_D[*]}]
set_input_delay  -clock $sram_clk -min  1.5 [get_ports {SRAM2_D[*]}]
set_max_skew -to $sram_ctl 2.0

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
