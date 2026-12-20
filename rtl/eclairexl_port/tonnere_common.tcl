# Settings shared by every board revision of the tonnere project.
# Sourced from tonnere_051.qsf and tonnere_061.qsf. Put board-independent
# assignments here; pin locations live in pins_0.51.tcl / pins_0.61.tcl.

set_global_assignment -name FAMILY "Cyclone 10 LP"
set_global_assignment -name DEVICE 10CL040YF484I7G
set_global_assignment -name TOP_LEVEL_ENTITY tonnere
set_global_assignment -name PROJECT_OUTPUT_DIRECTORY output_files
set_global_assignment -name MIN_CORE_JUNCTION_TEMP "-40"
set_global_assignment -name MAX_CORE_JUNCTION_TEMP 100
set_global_assignment -name DEVICE_FILTER_PACKAGE FBGA
set_global_assignment -name DEVICE_FILTER_PIN_COUNT 484
set_global_assignment -name ERROR_CHECK_FREQUENCY_DIVISOR 1
set_global_assignment -name NOMINAL_CORE_SUPPLY_VOLTAGE 1.2V
set_global_assignment -name EDA_SIMULATION_TOOL "Questa Altera FPGA (Verilog)"
set_global_assignment -name EDA_TIME_SCALE "1 ps" -section_id eda_simulation
set_global_assignment -name EDA_OUTPUT_DATA_FORMAT "VERILOG HDL" -section_id eda_simulation
set_global_assignment -name EDA_GENERATE_FUNCTIONAL_NETLIST OFF -section_id eda_board_design_timing
set_global_assignment -name EDA_GENERATE_FUNCTIONAL_NETLIST OFF -section_id eda_board_design_symbol
set_global_assignment -name EDA_GENERATE_FUNCTIONAL_NETLIST OFF -section_id eda_board_design_signal_integrity
set_global_assignment -name EDA_GENERATE_FUNCTIONAL_NETLIST OFF -section_id eda_board_design_boundary_scan
set_global_assignment -name NUM_PARALLEL_PROCESSORS 4

# Video DAC data pins (0.61: VDAC_x[5:1] R-2R, VDAC_x[0] 3-bit pattern; 0.51 uses [5:4]).
set_instance_assignment -name CURRENT_STRENGTH_NEW "MAXIMUM CURRENT" -to VDAC_R*
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to VDAC_R*
set_instance_assignment -name SLOW_SLEW_RATE OFF -to VDAC_R*
set_instance_assignment -name CURRENT_STRENGTH_NEW "MAXIMUM CURRENT" -to VDAC_G*
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to VDAC_G*
set_instance_assignment -name SLOW_SLEW_RATE OFF -to VDAC_G*
set_instance_assignment -name CURRENT_STRENGTH_NEW "MAXIMUM CURRENT" -to VDAC_B*
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to VDAC_B*
set_instance_assignment -name SLOW_SLEW_RATE OFF -to VDAC_B*

# Atari RAM: external async SRAM2 (sram.vhdl).
# WE_N, OE_N, DQ out and DQ output enable come straight from registers and pack into the IOEs,
# which fixes their clock-to-pin time; sram.vhdl relies on that for the write strobe timing.
# SRAM2_A / LB_N / UB_N go through a read/write mux, so they cannot pack (see tonnere.sdc).
# No FAST_INPUT_REGISTER on SRAM2_D: read data feeds the core combinationally.
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SRAM2_W_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SRAM2_OE_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SRAM2_D[*]
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to SRAM2_D[*]

set_instance_assignment -name CURRENT_STRENGTH_NEW 8MA -to HDMI_D2P
set_instance_assignment -name CURRENT_STRENGTH_NEW 8MA -to HDMI_D2N
set_instance_assignment -name CURRENT_STRENGTH_NEW 8MA -to HDMI_D1P
set_instance_assignment -name CURRENT_STRENGTH_NEW 8MA -to HDMI_D1N
set_instance_assignment -name CURRENT_STRENGTH_NEW 8MA -to HDMI_D0P
set_instance_assignment -name CURRENT_STRENGTH_NEW 8MA -to HDMI_D0N
set_instance_assignment -name CURRENT_STRENGTH_NEW 8MA -to HDMI_CKP
set_instance_assignment -name CURRENT_STRENGTH_NEW 8MA -to HDMI_CKN
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to HDMI_D2P
set_instance_assignment -name FAST_INPUT_REGISTER ON -to HDMI_D2P
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to HDMI_D2P
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to HDMI_D1P
set_instance_assignment -name FAST_INPUT_REGISTER ON -to HDMI_D1P
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to HDMI_D1P
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to HDMI_D0P
set_instance_assignment -name FAST_INPUT_REGISTER ON -to HDMI_D0P
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to HDMI_D0P
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to HDMI_CKP
set_instance_assignment -name FAST_INPUT_REGISTER ON -to HDMI_CKP
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to HDMI_CKP
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to HDMI_D2N
set_instance_assignment -name FAST_INPUT_REGISTER ON -to HDMI_D2N
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to HDMI_D2N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to HDMI_D1N
set_instance_assignment -name FAST_INPUT_REGISTER ON -to HDMI_D1N
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to HDMI_D1N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to HDMI_D0N
set_instance_assignment -name FAST_INPUT_REGISTER ON -to HDMI_D0N
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to HDMI_D0N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to HDMI_CKN
set_instance_assignment -name FAST_INPUT_REGISTER ON -to HDMI_CKN
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to HDMI_CKN

set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to CONSOL_START
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to CONSOL_SELECT
set_instance_assignment -name WEAK_PULL_UP_RESISTOR ON -to CONSOL_OPTION

set_global_assignment -name POWER_PRESET_COOLING_SOLUTION "23 MM HEAT SINK WITH 200 LFPM AIRFLOW"
set_global_assignment -name POWER_BOARD_THERMAL_MODEL "NONE (CONSERVATIVE)"
set_global_assignment -name PARTITION_NETLIST_TYPE SOURCE -section_id Top
set_global_assignment -name PARTITION_FITTER_PRESERVATION_LEVEL PLACEMENT_AND_ROUTING -section_id Top
set_global_assignment -name PARTITION_COLOR 16764057 -section_id Top
set_global_assignment -name ENABLE_OCT_DONE OFF
set_global_assignment -name ENABLE_CONFIGURATION_PINS OFF
set_global_assignment -name ENABLE_BOOT_SEL_PIN OFF
set_global_assignment -name USE_CONFIGURATION_DEVICE OFF
set_global_assignment -name CRC_ERROR_OPEN_DRAIN OFF
set_global_assignment -name CYCLONEII_RESERVE_NCEO_AFTER_CONFIGURATION "USE AS REGULAR IO"
set_global_assignment -name OUTPUT_IO_TIMING_NEAR_END_VMEAS "HALF VCCIO" -rise
set_global_assignment -name OUTPUT_IO_TIMING_NEAR_END_VMEAS "HALF VCCIO" -fall
set_global_assignment -name OUTPUT_IO_TIMING_FAR_END_VMEAS "HALF SIGNAL SWING" -rise
set_global_assignment -name OUTPUT_IO_TIMING_FAR_END_VMEAS "HALF SIGNAL SWING" -fall

set_global_assignment -name STRATIX_DEVICE_IO_STANDARD "3.3-V LVTTL"

set_instance_assignment -name CURRENT_STRENGTH_NEW 4MA -to SIO_MOTOR

set_global_assignment -name VHDL_FILE sram.vhdl
set_global_assignment -name QIP_FILE components/fifo_cyclone10LP/fifo_transmit.qip
set_global_assignment -name SOURCE_FILE components/fifo_cyclone10LP/fifo_transmit.cmp
set_global_assignment -name QIP_FILE components/fifo_cyclone10LP/fifo_receive.qip
set_global_assignment -name SOURCE_FILE components/fifo_cyclone10LP/fifo_receive.cmp
set_global_assignment -name VHDL_FILE components/i2c_master.vhd
set_global_assignment -name VHDL_FILE zpu/sio_handler.vhdl
set_global_assignment -name VHDL_FILE components/scandoubler.vhdl
set_global_assignment -name VHDL_FILE hdmi/scandoubler_hdmi.vhdl
set_global_assignment -name VERILOG_FILE hdmi/infopacketstate.v
set_global_assignment -name VHDL_FILE hdmi/hdmidelay.vhd
set_global_assignment -name VERILOG_FILE hdmi/hdmidataencoder.v
set_global_assignment -name QIP_FILE hdmi/hdmi_line_buffer.qip
set_global_assignment -name SOURCE_FILE hdmi/hdmi_line_buffer.cmp
set_global_assignment -name VHDL_FILE hdmi/hdmi.vhd
set_global_assignment -name VHDL_FILE hdmi/encoder.vhd
set_global_assignment -name VHDL_FILE hdmi/dvi.vhd
set_global_assignment -name VHDL_FILE reset_gen.vhdl
set_global_assignment -name VHDL_FILE components/sdram_statemachine.vhdl
set_global_assignment -name VHDL_FILE components/syncreset_enable_divider.vhd
set_global_assignment -name VHDL_FILE a8core/pokey.vhdl
set_global_assignment -name VHDL_FILE a8core/cpu.vhd
set_global_assignment -name VHDL_FILE a8core/atari5200core.vhd
set_global_assignment -name VHDL_FILE a8core/wide_delay_line.vhdl
set_global_assignment -name VHDL_FILE a8core/pokey_mixer_mux.vhdl
set_global_assignment -name VHDL_FILE a8core/pokey_mixer.vhdl
set_global_assignment -name VHDL_FILE a8core/pia.vhdl
set_global_assignment -name VHDL_FILE a8core/atari800core_simple_sdram.vhd
set_global_assignment -name VHDL_FILE a8core/simple_counter.vhdl
set_global_assignment -name VHDL_FILE a8core/reg_file.vhdl
set_global_assignment -name VHDL_FILE a8core/pokey_countdown_timer.vhdl
set_global_assignment -name VHDL_FILE a8core/gtia_priority.vhdl
set_global_assignment -name VHDL_FILE a8core/gtia_player.vhdl
set_global_assignment -name VHDL_FILE a8core/antic_counter.vhdl
set_global_assignment -name VHDL_FILE a8core/pokey_poly_5.vhdl
set_global_assignment -name VHDL_FILE a8core/pokey_poly_4.vhdl
set_global_assignment -name VHDL_FILE a8core/os8.vhdl
set_global_assignment -name VHDL_FILE a8core/os2.vhdl
set_global_assignment -name VHDL_FILE a8core/os16_loop.vhdl
set_global_assignment -name VHDL_FILE a8core/enable_divider.vhdl
set_global_assignment -name VHDL_FILE a8core/pokey_keyboard_scanner.vhdl
set_global_assignment -name VHDL_FILE a8core/os_5200.vhdl
set_global_assignment -name VHDL_FILE a8core/gtia_palette.vhdl
set_global_assignment -name VHDL_FILE a8core/cpu_65xx_e.vhd
set_global_assignment -name VHDL_FILE a8core/cpu_6510.vhd
set_global_assignment -name VHDL_FILE a8core/cart_logic.vhd
set_global_assignment -name VHDL_FILE a8core/ps2_to_atari5200.vhdl
set_global_assignment -name VHDL_FILE a8core/pot_from_signed.vhdl
set_global_assignment -name VHDL_FILE a8core/pokey_noise_filter.vhdl
set_global_assignment -name VHDL_FILE a8core/timing6502.vhd
set_global_assignment -name VHDL_FILE a8core/shared_enable.vhdl
set_global_assignment -name VHDL_FILE a8core/pokey_poly_17_9.vhdl
set_global_assignment -name VHDL_FILE a8core/pbi6502.vhd
set_global_assignment -name VHDL_FILE a8core/os16.vhdl
set_global_assignment -name VHDL_FILE a8core/mmu.vhdl
set_global_assignment -name VHDL_FILE a8core/irq_glue.vhdl
set_global_assignment -name VHDL_FILE a8core/gtia.vhdl
set_global_assignment -name VHDL_FILE a8core/cpu_65xx_a.vhd
set_global_assignment -name VHDL_FILE a8core/basic.vhdl
set_global_assignment -name VHDL_FILE a8core/antic_dma_clock.vhdl
set_global_assignment -name VHDL_FILE a8core/antic_delay.vhdl
set_global_assignment -name VHDL_FILE a8core/svideo_gtia.vhd
set_global_assignment -name VHDL_FILE a8core/ps2_to_atari800.vhdl
set_global_assignment -name VHDL_FILE a8core/internalromram.vhd
set_global_assignment -name VHDL_FILE a8core/antic.vhdl
set_global_assignment -name VHDL_FILE a8core/freezer_logic.vhd
set_global_assignment -name VHDL_FILE a8core/atari800core.vhd
set_global_assignment -name VHDL_FILE a8core/freezer_debug_trigger.vhd
set_global_assignment -name VHDL_FILE a8core/covox.vhd
set_global_assignment -name VHDL_FILE a8core/address_decoder.vhdl
set_global_assignment -name VHDL_FILE components/ps2_keyboard.vhdl
set_global_assignment -name VHDL_FILE components/delay_line.vhdl
set_global_assignment -name VHDL_FILE components/complete_address_decoder.vhdl
set_global_assignment -name VHDL_FILE components/mult_infer.vhdl
set_global_assignment -name VHDL_FILE components/latch_delay_line.vhdl
set_global_assignment -name VHDL_FILE components/spi_master.vhd
set_global_assignment -name VHDL_FILE components/scandouble_ram_infer.vhdl
set_global_assignment -name VERILOG_FILE components/hq_dac.v
set_global_assignment -name VHDL_FILE components/synchronizer.vhdl
set_global_assignment -name SYSTEMVERILOG_FILE components/rgb2ypbpr.sv
set_global_assignment -name VHDL_FILE components/generic_ram_infer.vhdl
set_global_assignment -name VHDL_FILE components/simple_low_pass_filter.vhdl
set_global_assignment -name VHDL_FILE encoder.vhd
set_global_assignment -name QIP_FILE altddio_out1.qip
set_global_assignment -name VHDL_FILE i2smaster.vhdl
set_global_assignment -name VHDL_FILE spdif_transmitter.vhdl
set_global_assignment -name VHDL_FILE simple_low_pass_filter_unsigned.vhdl
set_global_assignment -name VHDL_FILE ddr_pattern_gen.vhd
set_global_assignment -name VHDL_FILE fsmc_adaptor.vhdl
set_global_assignment -name VHDL_FILE sdm_dac_video.vhd
set_global_assignment -name VHDL_FILE vdac_r2r_pattern.vhd
set_global_assignment -name VHDL_FILE video_test/video_modes_pkg.vhd
set_global_assignment -name VHDL_FILE video_test/video_timing_core.vhd
set_global_assignment -name VHDL_FILE video_test/font_rom_8x8.vhd
set_global_assignment -name VHDL_FILE video_test/text_rom_3x40.vhd
set_global_assignment -name VHDL_FILE video_test/test_pattern_generator.vhd
set_global_assignment -name VHDL_FILE video_test/video_test_source.vhd
set_global_assignment -name SDC_FILE tonnere.sdc
set_global_assignment -name VHDL_FILE tonnere.vhdl
set_global_assignment -name QIP_FILE pll_video.qip
set_global_assignment -name QIP_FILE pll_vdac.qip
set_global_assignment -name QIP_FILE pixel_fifo.qip
set_global_assignment -name QIP_FILE pll_aud.qip
set_global_assignment -name QIP_FILE pll_hdmi.qip
set_global_assignment -name QIP_FILE pll_atari.qip
set_global_assignment -name QSYS_FILE sfl.qsys
set_global_assignment -name QIP_FILE fsmc_fifo.qip

set_instance_assignment -name PARTITION_HIERARCHY root_partition -to | -section_id Top
