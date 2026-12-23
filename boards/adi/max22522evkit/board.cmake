# Copyright The Zephyr Project Contributors
# SPDX-License-Identifier: Apache-2.0

# There is no flash, all runners load the application to RAM. The chip is not in the databases of the
# tools, so they use their generic Cortex-M0 support or the descriptions in the support directory.

dt_chosen(sram PROPERTY "zephyr,sram")
dt_reg_addr(sram_addr PATH ${sram})
dt_reg_size(sram_size PATH ${sram})
set(jlinkscript ${CMAKE_CURRENT_BINARY_DIR}/max22522.JLinkScript)
configure_file(${CMAKE_CURRENT_LIST_DIR}/support/max22522.JLinkScript.in ${jlinkscript} @ONLY)

board_runner_args(jlink "--device=Cortex-M0" "--speed=4000" "--reset-after-load"
  "--tool-opt=-jlinkscriptfile ${jlinkscript}")
if(CONFIG_USE_SEGGER_RTT)
  board_runner_args(jlink "--gdb-init=eval \"monitor exec SetRTTAddr %p\", &_SEGGER_RTT")
endif()
if(CONFIG_SEMIHOST)
  board_runner_args(jlink "--gdb-init=monitor semihosting enable")
  board_runner_args(jlink "--gdb-init=monitor semihosting IOClient 3")
endif()

set(OPENOCD_USE_LOAD_IMAGE YES)

board_runner_args(pyocd "--target=cortex_m")

board_runner_args(probe-rs "--chip=MAX22522"
  "--tool-opt=--chip-description-path=${CMAKE_CURRENT_LIST_DIR}/support/max22522.yaml")

include(${ZEPHYR_BASE}/boards/common/jlink.board.cmake)
include(${ZEPHYR_BASE}/boards/common/openocd.board.cmake)
include(${ZEPHYR_BASE}/boards/common/pyocd.board.cmake)
include(${ZEPHYR_BASE}/boards/common/probe-rs.board.cmake)
