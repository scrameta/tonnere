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

set_global_assignment -name ENABLE_SIGNALTAP ON
set_global_assignment -name USE_SIGNALTAP_FILE video.stp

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
set_global_assignment -name SIGNALTAP_FILE video.stp
set_global_assignment -name VHDL_FILE encoder.vhd
set_global_assignment -name QIP_FILE altddio_out1.qip
set_global_assignment -name VHDL_FILE i2smaster.vhdl
set_global_assignment -name VHDL_FILE ddr_pattern_gen.vhd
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
set_global_assignment -name SLD_NODE_CREATOR_ID 110 -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_ENTITY_NAME sld_signaltap -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_RAM_BLOCK_TYPE=AUTO" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_NODE_INFO=805334528" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_POWER_UP_TRIGGER=0" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_SEGMENT_SIZE=1024" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_ATTRIBUTE_MEM_MODE=OFF" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_STATE_FLOW_USE_GENERATED=0" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_STATE_BITS=11" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_BUFFER_FULL_STOP=1" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_CURRENT_RESOURCE_WIDTH=1" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_INCREMENTAL_ROUTING=1" -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[1] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[7] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[18] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[21] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[28] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_TRIGGER_LEVEL=1" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_SAMPLE_DEPTH=1024" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_TRIGGER_IN_ENABLED=0" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_TRIGGER_PIPELINE=0" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_RAM_PIPELINE=0" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_COUNTER_PIPELINE=0" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_ADVANCED_TRIGGER_ENTITY=basic,1," -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_TRIGGER_LEVEL_PIPELINE=1" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_ENABLE_ADVANCED_TRIGGER=0" -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[2] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[3] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[0] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[29] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_STORAGE_QUALIFIER_INVERSION_MASK_LENGTH=0" -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[16] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[17] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[30] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[9] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[11] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[12] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[22] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[25] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[31] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[4] -to auto_signaltap_0|vcc -section_id auto_signaltap_0

set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_clk -to "atari800core:atari800|CLK" -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[5] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[6] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[10] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[13] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[14] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[19] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[24] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[27] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[0] -to "atari800core:atari800|address_decoder:mmu1|ANTIC_FETCH" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[1] -to "atari800core:atari800|address_decoder:mmu1|CPU_FETCH" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[2] -to "atari800core:atari800|address_decoder:mmu1|DMA_FETCH" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[3] -to "atari800core:atari800|address_decoder:mmu1|state_reg[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[4] -to "atari800core:atari800|address_decoder:mmu1|state_reg[1]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[0] -to "atari800core:atari800|address_decoder:mmu1|ANTIC_FETCH" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[1] -to "atari800core:atari800|address_decoder:mmu1|CPU_FETCH" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[2] -to "atari800core:atari800|address_decoder:mmu1|DMA_FETCH" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[3] -to "atari800core:atari800|address_decoder:mmu1|state_reg[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[4] -to "atari800core:atari800|address_decoder:mmu1|state_reg[1]" -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[20] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[23] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[5] -to "atari800core:atari800|cpu:cpu6502|A[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[6] -to "atari800core:atari800|cpu:cpu6502|A[10]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[7] -to "atari800core:atari800|cpu:cpu6502|A[11]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[8] -to "atari800core:atari800|cpu:cpu6502|A[12]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[9] -to "atari800core:atari800|cpu:cpu6502|A[13]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[10] -to "atari800core:atari800|cpu:cpu6502|A[14]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[11] -to "atari800core:atari800|cpu:cpu6502|A[15]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[12] -to "atari800core:atari800|cpu:cpu6502|A[1]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[13] -to "atari800core:atari800|cpu:cpu6502|A[2]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[14] -to "atari800core:atari800|cpu:cpu6502|A[3]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[15] -to "atari800core:atari800|cpu:cpu6502|A[4]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[16] -to "atari800core:atari800|cpu:cpu6502|A[5]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[17] -to "atari800core:atari800|cpu:cpu6502|A[6]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[18] -to "atari800core:atari800|cpu:cpu6502|A[7]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[19] -to "atari800core:atari800|cpu:cpu6502|A[8]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[20] -to "atari800core:atari800|cpu:cpu6502|A[9]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[21] -to "atari800core:atari800|cpu:cpu6502|CPU_ENABLE" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[22] -to "atari800core:atari800|cpu:cpu6502|CPU_FETCH" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[23] -to "atari800core:atari800|cpu:cpu6502|DI[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[24] -to "atari800core:atari800|cpu:cpu6502|DI[1]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[25] -to "atari800core:atari800|cpu:cpu6502|DI[2]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[26] -to "atari800core:atari800|cpu:cpu6502|DI[3]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[27] -to "atari800core:atari800|cpu:cpu6502|DI[4]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[28] -to "atari800core:atari800|cpu:cpu6502|DI[5]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[29] -to "atari800core:atari800|cpu:cpu6502|DI[6]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[30] -to "atari800core:atari800|cpu:cpu6502|DI[7]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[31] -to "atari800core:atari800|cpu:cpu6502|DO[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[32] -to "atari800core:atari800|cpu:cpu6502|DO[1]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[33] -to "atari800core:atari800|cpu:cpu6502|DO[2]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[34] -to "atari800core:atari800|cpu:cpu6502|DO[3]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[35] -to "atari800core:atari800|cpu:cpu6502|DO[4]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[36] -to "atari800core:atari800|cpu:cpu6502|DO[5]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[37] -to "atari800core:atari800|cpu:cpu6502|DO[6]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[38] -to "atari800core:atari800|cpu:cpu6502|DO[7]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[39] -to "atari800core:atari800|cpu:cpu6502|MEMORY_READY" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[40] -to "atari800core:atari800|cpu:cpu6502|THROTTLE" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[41] -to "fsmc_adaptor:fsmc_adapt1|CONTROL_REG[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[42] -to "fsmc_adaptor:fsmc_adapt1|CONTROL_REG[1]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[43] -to "fsmc_adaptor:fsmc_adapt1|CONTROL_REG[2]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_trigger_in[44] -to "fsmc_adaptor:fsmc_adapt1|CONTROL_REG[3]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[5] -to "atari800core:atari800|cpu:cpu6502|A[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[6] -to "atari800core:atari800|cpu:cpu6502|A[10]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[7] -to "atari800core:atari800|cpu:cpu6502|A[11]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[8] -to "atari800core:atari800|cpu:cpu6502|A[12]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[9] -to "atari800core:atari800|cpu:cpu6502|A[13]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[10] -to "atari800core:atari800|cpu:cpu6502|A[14]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[11] -to "atari800core:atari800|cpu:cpu6502|A[15]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[12] -to "atari800core:atari800|cpu:cpu6502|A[1]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[13] -to "atari800core:atari800|cpu:cpu6502|A[2]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[14] -to "atari800core:atari800|cpu:cpu6502|A[3]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[15] -to "atari800core:atari800|cpu:cpu6502|A[4]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[16] -to "atari800core:atari800|cpu:cpu6502|A[5]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[17] -to "atari800core:atari800|cpu:cpu6502|A[6]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[18] -to "atari800core:atari800|cpu:cpu6502|A[7]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[19] -to "atari800core:atari800|cpu:cpu6502|A[8]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[20] -to "atari800core:atari800|cpu:cpu6502|A[9]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[21] -to "atari800core:atari800|cpu:cpu6502|CPU_ENABLE" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[22] -to "atari800core:atari800|cpu:cpu6502|CPU_FETCH" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[23] -to "atari800core:atari800|cpu:cpu6502|DI[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[24] -to "atari800core:atari800|cpu:cpu6502|DI[1]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[25] -to "atari800core:atari800|cpu:cpu6502|DI[2]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[26] -to "atari800core:atari800|cpu:cpu6502|DI[3]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[27] -to "atari800core:atari800|cpu:cpu6502|DI[4]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[28] -to "atari800core:atari800|cpu:cpu6502|DI[5]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[29] -to "atari800core:atari800|cpu:cpu6502|DI[6]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[30] -to "atari800core:atari800|cpu:cpu6502|DI[7]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[31] -to "atari800core:atari800|cpu:cpu6502|DO[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[32] -to "atari800core:atari800|cpu:cpu6502|DO[1]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[33] -to "atari800core:atari800|cpu:cpu6502|DO[2]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[34] -to "atari800core:atari800|cpu:cpu6502|DO[3]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[35] -to "atari800core:atari800|cpu:cpu6502|DO[4]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[36] -to "atari800core:atari800|cpu:cpu6502|DO[5]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[37] -to "atari800core:atari800|cpu:cpu6502|DO[6]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[38] -to "atari800core:atari800|cpu:cpu6502|DO[7]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[39] -to "atari800core:atari800|cpu:cpu6502|MEMORY_READY" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[40] -to "atari800core:atari800|cpu:cpu6502|THROTTLE" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[41] -to "fsmc_adaptor:fsmc_adapt1|CONTROL_REG[0]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[42] -to "fsmc_adaptor:fsmc_adapt1|CONTROL_REG[1]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[43] -to "fsmc_adaptor:fsmc_adapt1|CONTROL_REG[2]" -section_id auto_signaltap_0
set_instance_assignment -name CONNECT_TO_SLD_NODE_ENTITY_PORT acq_data_in[44] -to "fsmc_adaptor:fsmc_adapt1|CONTROL_REG[3]" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_DATA_BITS=45" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_TRIGGER_BITS=45" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_STORAGE_QUALIFIER_BITS=45" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_INVERSION_MASK=000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000" -section_id auto_signaltap_0
set_global_assignment -name SLD_NODE_PARAMETER_ASSIGNMENT "SLD_INVERSION_MASK_LENGTH=159" -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[8] -to auto_signaltap_0|vcc -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[15] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_instance_assignment -name POST_FIT_CONNECT_TO_SLD_NODE_ENTITY_PORT crc[26] -to auto_signaltap_0|gnd -section_id auto_signaltap_0
set_global_assignment -name SLD_FILE db/video_auto_stripped.stp
set_instance_assignment -name PARTITION_HIERARCHY root_partition -to | -section_id Top
