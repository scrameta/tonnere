cmake_minimum_required(VERSION 3.14)   # FetchContent_MakeAvailable needs 3.14
project(tonnerexl_host C ASM)

#
# HOST test build for the TonnereXL port (Linux).
#
# Self-contained: pulls the upstream Eclipse ThreadX + FileX Linux ports via
# FetchContent (pinned to the commits validated during development), builds the
# portable port code against them with the FAKE fpga backend, and runs the unit
# tests. This build NEVER touches your STM32 project or its ST 6.1.x RTOS.
#
# Usage:
#   cmake -B build -S .
#   cmake --build build -j
#   ./build/host_tests           # or: ctest --test-dir build --output-on-failure
#
# The port sources live one level up (../Platform, ../Filesystem, ../App); this
# CMake reaches into them so the same files feed both the host and STM32 builds.
#

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_compile_options(-Wall -Wextra -Werror)
option(TONNEREXL_SANITIZE "Enable ASan/UBSan on host build" ON)
if(TONNEREXL_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
endif()

include(FetchContent)

# Pinned to the commits validated during development (upstream reports 6.5.1).
# To move forward deliberately, bump these hashes.
FetchContent_Declare(threadx
  GIT_REPOSITORY https://github.com/eclipse-threadx/threadx.git
  GIT_TAG        44d7c95c582d      # 6.5.1-dev, has ports/linux/gnu
)
FetchContent_Declare(filex
  GIT_REPOSITORY https://github.com/eclipse-threadx/filex.git
  GIT_TAG        9da40d41d7c3      # 6.5.1-dev, has ports/linux/gnu + fx_ram_driver
)

# ThreadX first (provides azrtos::threadx).
set(THREADX_ARCH linux CACHE STRING "" FORCE)
set(THREADX_TOOLCHAIN gnu CACHE STRING "" FORCE)
FetchContent_MakeAvailable(threadx filex)

# Third-party: don't apply -Werror to upstream code, and don't sanitize it.
# The ThreadX linux-port stack builder does an intentional misaligned ULONG
# store (simulator stack frame setup) that UBSan flags — harmless, x86-only,
# and absent from the cortex-m4 port used on-target. We test OUR port, not
# upstream's simulator, so strip sanitizer instrumentation from these targets.
# (Our port library + tests remain fully sanitized.)
foreach(tgt threadx filex)
  if(TARGET ${tgt})
    target_compile_options(${tgt} PRIVATE -w -fno-sanitize=all)
  endif()
endforeach()

set(PORT_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_library(tonnerexl_port STATIC
  ${PORT_ROOT}/Platform/fpga_bus_fake.c
  ${PORT_ROOT}/Platform/platform_host.c
  ${PORT_ROOT}/Filesystem/simplefile_filex.c
  ${PORT_ROOT}/App/app_main.c
  ${PORT_ROOT}/App/logger.c
  ${PORT_ROOT}/App/app_threads.c
  ${PORT_ROOT}/App/app_service_steps.c
  ${PORT_ROOT}/App/usb_keyboard.c
  ${PORT_ROOT}/App/usb_joystick.c
  ${PORT_ROOT}/App/sd_media.c
  ${PORT_ROOT}/App/console_text.c
  ${PORT_ROOT}/App/menu_status.c
  ${PORT_ROOT}/App/menu.c
  ${PORT_ROOT}/App/menu_input.c
  ${PORT_ROOT}/App/machine_config.c
  ${PORT_ROOT}/App/profiles.c
  ${PORT_ROOT}/App/cartridge.c
  ${PORT_ROOT}/App/atx.c
  ${PORT_ROOT}/App/atari_drive_emulator.c
  ${PORT_ROOT}/App/mainmenu.c
  ${PORT_ROOT}/App/fileutils.c
  ${PORT_ROOT}/App/fileselector.c
  ${PORT_ROOT}/App/freeze.c
  ${PORT_ROOT}/Platform/sd_media_hw_host.c
)
target_include_directories(tonnerexl_port PUBLIC
  ${PORT_ROOT}/Platform ${PORT_ROOT}/Filesystem ${PORT_ROOT}/App
)
target_compile_definitions(tonnerexl_port PUBLIC FPGA_BUS_FAKE)
target_link_libraries(tonnerexl_port PUBLIC azrtos::threadx azrtos::filex)

add_executable(host_tests
  ${PORT_ROOT}/Tests/test_main.c
  ${PORT_ROOT}/Tests/test_fpga_bus.c
  ${PORT_ROOT}/Tests/test_simplefile.c
  ${PORT_ROOT}/Tests/test_usb_keyboard.c
  ${PORT_ROOT}/Tests/test_joystick.c
  ${PORT_ROOT}/Tests/test_sd_media.c
  ${PORT_ROOT}/Tests/test_console_text.c
  ${PORT_ROOT}/Tests/test_freeze.c
  ${PORT_ROOT}/Tests/test_menu.c
  ${PORT_ROOT}/Tests/test_drive.c
)
target_include_directories(host_tests PRIVATE
  ${PORT_ROOT}/Tests ${PORT_ROOT}/Platform ${PORT_ROOT}/Filesystem ${PORT_ROOT}/App
)
target_link_libraries(host_tests PRIVATE tonnerexl_port azrtos::threadx azrtos::filex pthread)

enable_testing()
add_test(NAME host_tests COMMAND host_tests)

# Interactive host runner: boots the real app_main() and gives a REPL to drive
# it (inject keypresses as USB, dump state). ./host_interactive
add_executable(host_interactive
  ${CMAKE_CURRENT_SOURCE_DIR}/host_interactive.c
)
target_include_directories(host_interactive PRIVATE
  ${PORT_ROOT}/Platform ${PORT_ROOT}/Filesystem ${PORT_ROOT}/App
)
target_link_libraries(host_interactive PRIVATE tonnerexl_port azrtos::threadx azrtos::filex pthread)
