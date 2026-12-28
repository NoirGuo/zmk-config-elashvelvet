/* SPDX-License-Identifier: MIT
 * nice!nano uses its existing 0x26000 BL entry. Nano K stays at 0x1000.
 * Mode 0: right -> Nano; mode 1: right -> computer, left -> right.
 */
#pragma once
#define VELVET_SELECTOR_START 0x26000
#define VELVET_SELECTOR_META 0x26f00
#define VELVET_SLOT_A_START 0x27000
#define VELVET_SLOT_A_LIMIT 0x63000
#define VELVET_SLOT_B_START 0x63000
#define VELVET_SLOT_B_LIMIT 0xe2000
#define VELVET_SYNC_START 0xe2000
#define VELVET_SLOT_B_NVS 0xe7000
#define VELVET_MODE_JOURNAL 0xeb000
#define VELVET_SLOT_A_NVS 0xec000
#define VELVET_BL_START 0xf4000
#define VELVET_PAGE_SIZE 0x1000
#define VELVET_META_MAGIC 0x56454c32
#define VELVET_MODE_MAGIC 0x56454ca0
