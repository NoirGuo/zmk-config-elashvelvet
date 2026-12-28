/* SPDX-License-Identifier: MIT
 * Left half dual-image layout: Slot A = ESB (Nano), Slot B = pure BLE Split (Velvet Pro).
 */
#pragma once
#define VELVET_LEFT_SELECTOR_START 0x26000
#define VELVET_LEFT_SELECTOR_META  0x26f00
#define VELVET_LEFT_SLOT_A_START   0x27000
#define VELVET_LEFT_SLOT_A_LIMIT   0x8b000
#define VELVET_LEFT_SLOT_B_START   0x8b000
#define VELVET_LEFT_SLOT_B_LIMIT   0xe7000
#define VELVET_LEFT_SLOT_B_NVS     0xe7000
#define VELVET_LEFT_MODE_JOURNAL   0xeb000
#define VELVET_LEFT_SLOT_A_NVS     0xec000
#define VELVET_LEFT_PAGE_SIZE      0x1000
