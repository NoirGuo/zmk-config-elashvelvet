if(CONFIG_PAD_DUAL_IMAGE)
  target_sources(app PRIVATE src/mode_switch.c)
endif()
if(CONFIG_PAD_DUAL_IMAGE AND CONFIG_PAD_DUAL_IMAGE_SLOT EQUAL 1)
  target_sources(app PRIVATE src/pad_history.c)
endif()

# Flash range: PAD_SYNC_START to PAD_SLOT_B_NVS in layout.h.
include(${CMAKE_CURRENT_LIST_DIR}/../../src/keymap_sync/keymap_sync.cmake)
if(CONFIG_PAD_DUAL_IMAGE AND CONFIG_PAD_DUAL_IMAGE_SLOT EQUAL 0)
  keymap_sync(host 2 0xd3000 0xd8000)
elseif(CONFIG_PAD_DUAL_IMAGE AND CONFIG_ZMK_SPLIT_ESB)
  keymap_sync(client 2 0xd3000 0xd8000)
endif()
