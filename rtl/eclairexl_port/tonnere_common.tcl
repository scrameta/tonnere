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

# VBXE RAM: external async SRAM1 (sram_registered.vhdl). All of its outputs come straight from
# registers, and its write timing relies on them being in the IOEs.
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SRAM1_A[*]
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SRAM1_LB_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SRAM1_UB_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SRAM1_W_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SRAM1_OE_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SRAM1_D[*]
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to SRAM1_D[*]

# SDRAM: sdram_pins has all of its registers for the pins in the IOEs, see tonnere.sdc for the timing.
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_A[*]
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_BA[*]
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_CKE
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_CS_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_RAS_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_CAS_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_WE_N
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_LDQM
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_UDQM
set_instance_assignment -name FAST_OUTPUT_REGISTER ON -to SDRAM1_DQ[*]
set_instance_assignment -name FAST_OUTPUT_ENABLE_REGISTER ON -to SDRAM1_DQ[*]
set_instance_assignment -name FAST_INPUT_REGISTER ON -to SDRAM1_DQ[*]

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
set_global_assignment -name VHDL_FILE sram_registered.vhdl
set_global_assignment -name QIP_FILE components/fifo_cyclone10LP/fifo_transmit.qip
set_global_assignment -name SOURCE_FILE components/fifo_cyclone10LP/fifo_transmit.cmp
set_global_assignment -name QIP_FILE components/fifo_cyclone10LP/fifo_receive.qip
set_global_assignment -name SOURCE_FILE components/fifo_cyclone10LP/fifo_receive.cmp
set_global_assignment -name VHDL_FILE components/i2c_master.vhd
set_global_assignment -name VHDL_FILE zpu/sio_handler.vhdl
set_global_assignment -name VHDL_FILE components/scandoubler_rgb.vhdl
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
set_global_assignment -name VHDL_FILE components/sdram_pkg.vhdl
set_global_assignment -name VHDL_FILE components/sdram_timer.vhdl
set_global_assignment -name VHDL_FILE components/sdram_bank.vhdl
set_global_assignment -name VHDL_FILE components/sdram_port.vhdl
set_global_assignment -name VHDL_FILE components/sdram_refresh.vhdl
set_global_assignment -name VHDL_FILE components/sdram_or_before.vhdl
set_global_assignment -name VHDL_FILE components/sdram_arbiter.vhdl
set_global_assignment -name VHDL_FILE components/sdram_init.vhdl
set_global_assignment -name VHDL_FILE components/sdram_pins.vhdl
set_global_assignment -name VHDL_FILE components/sdram_multiport.vhdl
set_global_assignment -name VHDL_FILE components/sdram_cache_ram.vhdl
set_global_assignment -name VHDL_FILE components/sdram_cache.vhdl
set_global_assignment -name VHDL_FILE components/sdram_byte_port.vhdl
set_global_assignment -name VHDL_FILE components/sdram_firmware_port.vhdl
set_global_assignment -name VHDL_FILE components/sdram_atari.vhdl
set_global_assignment -name VHDL_FILE components/syncreset_enable_divider.vhd
set_global_assignment -name VHDL_FILE pokeymax/audiotypes.vhdl
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_mem_pkg.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_pkg.vhd
set_global_assignment -name VHDL_FILE pokeymax/address_decode.vhdl
set_global_assignment -name VHDL_FILE pokeymax/audio_capture.vhdl
set_global_assignment -name VHDL_FILE pokeymax/bus_arbiter.vhdl
set_global_assignment -name VHDL_FILE pokeymax/clockgen.vhd
set_global_assignment -name VHDL_FILE pokeymax/common_functions.vhdl
set_global_assignment -name VHDL_FILE pokeymax/config_flash.vhdl
set_global_assignment -name VHDL_FILE pokeymax/config_regs.vhdl
set_global_assignment -name VHDL_FILE pokeymax/dc_blocker.vhdl
set_global_assignment -name VHDL_FILE pokeymax/dc_blocker_shared.vhdl
set_global_assignment -name VHDL_FILE pokeymax/ext_clock_enable.vhdl
set_global_assignment -name VHDL_FILE pokeymax/mixer.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokeymax_core.vhdl
set_global_assignment -name VHDL_FILE pokeymax/tables.vhdl
set_global_assignment -name VHDL_FILE pokeymax/version.vhdl
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_command_unit.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_core.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_dpram_altera.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_envelope_generator.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_exp_rom.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_ext_phase.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_host_interface.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_image.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_mem.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_mem_packed.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_noise_generator.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_output_accumulator.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_phase_generator.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_ram_addressing.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_sine_rom.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_timebase.vhd
set_global_assignment -name VHDL_FILE pokeymax/AMY/amy1_top.vhd
set_global_assignment -name VHDL_FILE pokeymax/PSG/envelope.vhdl
set_global_assignment -name VHDL_FILE pokeymax/PSG/freqdiv.vhdl
set_global_assignment -name VHDL_FILE pokeymax/PSG/mixer.vhdl
set_global_assignment -name VHDL_FILE pokeymax/PSG/noise.vhdl
set_global_assignment -name VHDL_FILE pokeymax/PSG/pair.vhdl
set_global_assignment -name VHDL_FILE pokeymax/PSG/top.vhdl
set_global_assignment -name VHDL_FILE pokeymax/PSG/volume.vhdl
set_global_assignment -name VHDL_FILE pokeymax/PSG/volume_profile.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/amplitudeModulator.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/envelope.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/envelope_params.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/envelope_tapmatch.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/f_distortion.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/f_distortion_mux.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/filter.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/filter_tables.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/oscillator.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/pair.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/postFilterSum.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/preFilterSum.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/top.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/voices.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/wave_constants.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/wave_formula.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/wave_formula_mux.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/wave_formula_step.vhdl
set_global_assignment -name VHDL_FILE pokeymax/SID/wavegen.vhdl
set_global_assignment -name VHDL_FILE pokeymax/covox/top.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/audio_mix.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/pokey.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/pokey_countdown_timer.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/pokey_keyboard_scanner.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/pokey_mixer.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/pokey_mixer_mux.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/pokey_noise_filter.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/pokey_poly_17_9.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/pokey_poly_4.vhdl
set_global_assignment -name VHDL_FILE pokeymax/pokey/pokey_poly_5.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/adpcm.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/channel.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/copper.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/copper_alu.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/copper_bus.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/copper_host.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/copper_threads.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/copper_tick.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/ram_slow.vhdl
set_global_assignment -name VHDL_FILE pokeymax/sample/top.vhdl
set_global_assignment -name VHDL_FILE a8core/pokeymax_atari.vhdl
set_global_assignment -name VHDL_FILE a8core/pokeymax_settings_store.vhdl
set_global_assignment -name VHDL_FILE a8core/cpu.vhd
set_global_assignment -name VHDL_FILE a8core/atari5200core.vhd
set_global_assignment -name VHDL_FILE a8core/wide_delay_line.vhdl
set_global_assignment -name VHDL_FILE a8core/pia.vhdl
set_global_assignment -name VHDL_FILE a8core/atari800core_simple_sdram.vhd
set_global_assignment -name VHDL_FILE a8core/simple_counter.vhdl
set_global_assignment -name VHDL_FILE a8core/reg_file.vhdl
set_global_assignment -name VHDL_FILE a8core/gtia_priority.vhdl
set_global_assignment -name VHDL_FILE a8core/gtia_priority_store.vhdl
set_global_assignment -name VHDL_FILE a8core/vbxe/vbxe.vhdl
set_global_assignment -name VHDL_FILE a8core/vbxe/vbxe_blitter.vhdl
set_global_assignment -name VHDL_FILE a8core/vbxe/vbxe_blitter_slots.vhdl
set_global_assignment -name VHDL_FILE a8core/vbxe/vbxe_ram.vhdl
set_global_assignment -name VHDL_FILE a8core/gtia_player.vhdl
set_global_assignment -name VHDL_FILE a8core/antic_counter.vhdl
set_global_assignment -name VHDL_FILE a8core/os8.vhdl
set_global_assignment -name VHDL_FILE a8core/os2.vhdl
set_global_assignment -name VHDL_FILE a8core/os16_loop.vhdl
set_global_assignment -name VHDL_FILE a8core/enable_divider.vhdl
set_global_assignment -name VHDL_FILE a8core/os_5200.vhdl
set_global_assignment -name VHDL_FILE a8core/gtia_palette.vhdl
set_global_assignment -name VHDL_FILE a8core/cpu_65xx_e.vhd
set_global_assignment -name VHDL_FILE a8core/cpu_6510.vhd
set_global_assignment -name VHDL_FILE a8core/cart_logic.vhd
set_global_assignment -name VHDL_FILE a8core/ps2_to_atari5200.vhdl
set_global_assignment -name VHDL_FILE a8core/pot_from_signed.vhdl
set_global_assignment -name VHDL_FILE a8core/timing6502.vhd
set_global_assignment -name VHDL_FILE a8core/shared_enable.vhdl
set_global_assignment -name VHDL_FILE a8core/pbi6502.vhd
set_global_assignment -name VHDL_FILE a8core/pbi_area.vhdl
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
set_global_assignment -name VHDL_FILE a8core/address_decoder.vhdl
set_global_assignment -name VHDL_FILE a8core/address_decoder_pkg.vhdl
set_global_assignment -name VHDL_FILE a8core/ram_banks.vhdl
set_global_assignment -name VHDL_FILE a8core/freezer_area.vhdl
set_global_assignment -name VHDL_FILE a8core/atari_map.vhdl
set_global_assignment -name VHDL_FILE a8core/atari5200_map.vhdl
set_global_assignment -name VHDL_FILE a8core/firmware_address_pkg.vhdl
set_global_assignment -name VHDL_FILE a8core/memory_access_pkg.vhdl
set_global_assignment -name VHDL_FILE a8core/memory_share.vhdl
set_global_assignment -name VHDL_FILE a8core/firmware_port.vhdl
set_global_assignment -name VHDL_FILE a8core/memory_masters.vhdl
set_global_assignment -name VHDL_FILE a8core/pbi_cycles.vhdl
set_global_assignment -name VHDL_FILE a8core/memory_arbiter.vhdl
set_global_assignment -name VHDL_FILE a8core/memory_data_select.vhdl
set_global_assignment -name VHDL_FILE a8core/sdram_address.vhdl
set_global_assignment -name VHDL_FILE a8core/vbxe_hide.vhdl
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
set_global_assignment -name VHDL_FILE ddr_pattern_gen.vhd
set_global_assignment -name VHDL_FILE reset_release.vhdl
set_global_assignment -name VHDL_FILE fsmc_adaptor.vhdl
set_global_assignment -name VHDL_FILE sdm_dac_video.vhd
set_global_assignment -name VHDL_FILE vdac_r2r_pattern.vhd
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
