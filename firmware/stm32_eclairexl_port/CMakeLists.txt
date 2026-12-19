cmake_minimum_required(VERSION 3.22)

# Bare-metal ARM target. These must be set before project()/enable_language().
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR cortex-m4)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
set(CMAKE_OBJCOPY arm-none-eabi-objcopy)
set(CMAKE_SIZE arm-none-eabi-size)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_PROJECT_NAME firmware)
project(${CMAKE_PROJECT_NAME} C ASM)

set(CMAKE_EXECUTABLE_SUFFIX .elf)

message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")

# Board revision. Pin differences live in Board/ (see Board/board.h); the
# CubeMX .ioc and generated code only hold what is common to all boards.
set(TONNERE_BOARD "0.61" CACHE STRING "Tonnere board revision (0.51 or 0.61)")
set_property(CACHE TONNERE_BOARD PROPERTY STRINGS 0.51 0.61)
if(TONNERE_BOARD STREQUAL "0.51")
    set(TONNERE_BOARD_REV 51)
elseif(TONNERE_BOARD STREQUAL "0.61")
    set(TONNERE_BOARD_REV 61)
else()
    message(FATAL_ERROR "TONNERE_BOARD must be 0.51 or 0.61 (got '${TONNERE_BOARD}')")
endif()
message(STATUS "Tonnere board: ${TONNERE_BOARD}")
# Global, because main.h includes board.h and the CubeMX object libraries
# (USBX, FileX, ...) compile against main.h too.
add_compile_definitions(BOARD_REV=${TONNERE_BOARD_REV})
message(STATUS "C compiler: ${CMAKE_C_COMPILER}")

set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

set(CPU_FLAGS
    -mcpu=cortex-m4
    -mthumb
    -mfpu=fpv4-sp-d16
    -mfloat-abi=hard
)

set(COMMON_C_FLAGS
    ${CPU_FLAGS}
    -Wall
    -Wextra
    -ffunction-sections
    -fdata-sections
)

# Apply CPU/ABI flags globally because CubeMX creates several targets
# (stm32cubemx, ThreadX, USBX, etc.). If these flags are only attached to the
# final firmware target, the ThreadX assembly may be assembled as a baseline
# Thumb target and fail on Cortex-M instructions such as MRS/MSR PRIMASK.
string(JOIN " " CPU_FLAGS_STR ${CPU_FLAGS})

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${CPU_FLAGS_STR} -Wall -Wextra -ffunction-sections -fdata-sections")
set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} ${CPU_FLAGS_STR} -x assembler-with-cpp")

set(CMAKE_C_FLAGS_DEBUG "-Og -g3")
set(CMAKE_C_FLAGS_RELEASE "-O2 -g0")

# CubeMX usually places this in the project root. Adjust if your file name differs.
set(LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/STM32F407XX_FLASH.ld)

add_executable(${CMAKE_PROJECT_NAME})

# CubeMX-generated library target, including HAL/CMSIS and, if enabled,
# ThreadX/USBX/Middleware sources.
add_subdirectory(cmake/stm32cubemx)
target_include_directories(stm32cubemx INTERFACE ${CMAKE_SOURCE_DIR}/Board)

target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    USE_HAL_DRIVER
    STM32F407xx
    FPGA_BUS_STM32
)

# The CubeMX toolchain file (cmake/gcc-arm-none-eabi.cmake) already puts the
# linker script, --specs=nano.specs, -Map, --gc-sections and
# --print-memory-usage into CMAKE_EXE_LINKER_FLAGS, which every target
# inherits. Those four must NOT be repeated here:
#   * duplicate -T script  -> ld: "linker script file ... appears multiple times"
#                            (CMake 4.x no longer tolerates this)
#   * duplicate nano.specs -> arm-none-eabi-gcc >= 14.2 (newlib 4.6):
#                            "attempt to rename spec 'link' to already defined
#                             spec 'nano_link'"
# Each option is therefore added only when the toolchain file did not provide
# it, so the build also survives a build directory configured without it.
if(NOT CMAKE_EXE_LINKER_FLAGS MATCHES "${LINKER_SCRIPT}")
    set(_tonnere_extra_link_opts -T${LINKER_SCRIPT})
endif()
if(NOT CMAKE_EXE_LINKER_FLAGS MATCHES "nano[.]specs")
    list(APPEND _tonnere_extra_link_opts -specs=nano.specs)
endif()
if(NOT CMAKE_EXE_LINKER_FLAGS MATCHES "--gc-sections")
    list(APPEND _tonnere_extra_link_opts
        -Wl,-Map=${CMAKE_PROJECT_NAME}.map
        -Wl,--gc-sections
        -Wl,--print-memory-usage)
endif()

target_link_options(${CMAKE_PROJECT_NAME} PRIVATE
    ${CPU_FLAGS}
    ${_tonnere_extra_link_opts}
    -specs=nosys.specs
)

# User sources can be added here if they are not already included by CubeMX.
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    Board/board.c
    Board/board_adc.c
    Board/board_usb_hs.c
    #AZURE_RTOS/App/thread_toggle.c
    #AZURE_RTOS/App/thread_memtest.c
    #AZURE_RTOS/App/logger.c
    tonnerexl/Platform/fpga_bus_stm32.c
    tonnerexl/Platform/adc_dma.c
    tonnerexl/Platform/platform_stm32.c
    tonnerexl/Filesystem/simplefile_filex.c
    tonnerexl/App/app_main.c
    tonnerexl/App/app_threads.c
    tonnerexl/App/app_service_steps.c
    tonnerexl/App/usb_keyboard.c
    tonnerexl/App/usb_joystick.c
    tonnerexl/Platform/ux_host_hid_joystick.c
    tonnerexl/Platform/ux_host_xbox360.c
    tonnerexl/App/sd_media.c
    tonnerexl/App/console_text.c
    tonnerexl/App/menu_status.c
    tonnerexl/App/menu.c
    tonnerexl/App/menu_input.c
    tonnerexl/App/machine_config.c
    tonnerexl/App/profiles.c
    tonnerexl/App/cartridge.c
    tonnerexl/App/atx.c
    tonnerexl/App/atari_drive_emulator.c
    tonnerexl/App/mainmenu.c
    tonnerexl/App/fileutils.c
    tonnerexl/App/fileselector.c
    tonnerexl/App/freeze.c
    tonnerexl/Platform/sd_media_hw_stm32.c
    tonnerexl/App/spi_sd.c
    tonnerexl/App/fx_spi_sd_driver.c
    tonnerexl/App/spi_sd_bringup.c
    tonnerexl/App/rtc_bringup.c
    tonnerexl/App/paddle_bringup.c
    tonnerexl/App/logger.c
)

# User include directories can be added here if needed.
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    tonnerexl/Platform/
    tonnerexl/App/
    tonnerexl/Filesystem/
)

# Keep CubeMX-generated code in the separate stm32cubemx target.
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx
)

# Convenience outputs for DFU/J-Link flashing.
add_custom_command(TARGET ${CMAKE_PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${CMAKE_PROJECT_NAME}> ${CMAKE_PROJECT_NAME}.bin
    COMMAND ${CMAKE_OBJCOPY} -O ihex   $<TARGET_FILE:${CMAKE_PROJECT_NAME}> ${CMAKE_PROJECT_NAME}.hex
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${CMAKE_PROJECT_NAME}>
    COMMENT "Generating ${CMAKE_PROJECT_NAME}.bin/.hex and printing size"
)
