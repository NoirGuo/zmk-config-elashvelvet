# SPDX-License-Identifier: MIT

zephyr_library()

if(CONFIG_VELVET_BATTERY_SCREEN)
  zephyr_library_sources(src/velvet_battery_screen.c)
endif()
