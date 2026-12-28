if(CONFIG_VELVET_NANO_REPLUG_BOOTLOADER)
  target_sources(app PRIVATE src/nano_replug_bootloader.c)
endif()

if(CONFIG_VELVET_STUDIO_BINDING_ACTIONS)
  target_sources(app PRIVATE src/studio_binding_actions.c)
endif()

if(CONFIG_SHIELD_VELVET_NANO_DONGLE)
  zephyr_include_directories(${CMAKE_CURRENT_LIST_DIR}/src)
  target_sources(app PRIVATE src/velvet_stats.c src/scanner_payload.c)
endif()

if(CONFIG_SHIELD_VELVET_NANO_DONGLE OR CONFIG_SHIELD_VELVET_SPLIT_PERIPHERAL)
  zephyr_include_directories(${CMAKE_CURRENT_LIST_DIR}/src)
  target_sources(app PRIVATE src/half_telemetry.c)
endif()

# Each screen theme owns its source files and build rules.
add_subdirectory(src/display/themes/cat)

if(CONFIG_VELVET_DASHBOARD_DISPLAY)
  target_sources(app PRIVATE src/display/dashboard_screen.c)
endif()
if(CONFIG_SHIELD_VELVET_NANO_DONGLE)
  target_sources(app PRIVATE src/display/dashboard_bridge.c)
endif()

if(CONFIG_VELVET_DUAL_RIGHT)
  target_sources(app PRIVATE velvet/dual/src/mode_switch.c velvet/dual/src/recovery.c)
  if(CONFIG_VELVET_DUAL_SLOT EQUAL 1)
    target_sources(app PRIVATE velvet/dual/src/link.c velvet/dual/src/auto_host.c src/display/dashboard_bridge.c)
  endif()
endif()
# Dongle and standalone mode share one DYA keymap; see src/keymap_sync/README.md.
# Flash range: VELVET_SYNC_START to VELVET_SLOT_B_NVS in velvet/dual/layout.h.
include(${CMAKE_CURRENT_LIST_DIR}/src/keymap_sync/keymap_sync.cmake)
if(CONFIG_SHIELD_VELVET_NANO_DONGLE AND CONFIG_ZMK_SPLIT_ESB)
  keymap_sync(nano 0)
elseif(CONFIG_VELVET_DUAL_RIGHT)
  if(CONFIG_VELVET_DUAL_SLOT EQUAL 1)
    keymap_sync(host 1 0xe2000 0xe7000)
  elseif(CONFIG_ZMK_SPLIT_ESB)
    keymap_sync(client 1 0xe2000 0xe7000)
  endif()
endif()

if(CONFIG_VELVET_DUAL_LEFT)
  target_sources(app PRIVATE velvet/dual/src/left_mode.c)
  if(CONFIG_ZMK_SPLIT_BLE)
    target_sources(app PRIVATE velvet/dual/src/left_ble_link.c)
  else()
    target_sources(app PRIVATE velvet/dual/src/link.c)
  endif()
endif()

if(CONFIG_ZMK_SPLIT_BLE AND (CONFIG_VELVET_DUAL_LEFT OR (CONFIG_VELVET_DUAL_RIGHT AND CONFIG_VELVET_DUAL_SLOT EQUAL 0)))
  target_sources(app PRIVATE velvet/dual/src/peripheral_security.c)
endif()

if(CONFIG_ZMK_SLEEP AND (CONFIG_VELVET_DUAL_LEFT OR CONFIG_VELVET_DUAL_RIGHT))
  target_sources(app PRIVATE velvet/dual/src/matrix_wake.c)
endif()
