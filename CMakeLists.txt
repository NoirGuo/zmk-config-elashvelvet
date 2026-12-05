# SPDX-License-Identifier: MIT
#
# Attach our custom status screen source directly to ZMK's `app` target so it
# inherits ZMK's internal include paths (app/include). Building a standalone
# zephyr_library() here does NOT get zmk/display.h etc. on the include path,
# which is why the original attempt failed with "zmk/display.h: No such file".
# This mirrors how cormoran's own external modules (e.g. zmk-module-battery-history)
# add sources to `app`.

if(CONFIG_VELVET_BATTERY_SCREEN)
  target_sources(app PRIVATE src/velvet_battery_screen.c)
endif()
