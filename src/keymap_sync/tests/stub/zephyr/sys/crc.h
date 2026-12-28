/* Desktop versions of the two Zephyr CRCs used by ks_core.h. */
#pragma once
#include <stddef.h>
#include <stdint.h>
static inline uint16_t crc16_ansi(const uint8_t *d, size_t n) {
    uint16_t c = 0xffff;
    while (n--) { c ^= *d++; for (int i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ 0xa001 : c >> 1; }
    return c;
}
static inline uint32_t crc32_ieee_update(uint32_t c, const uint8_t *d, size_t n) {
    c = ~c;
    while (n--) { c ^= *d++; for (int i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1; }
    return ~c;
}
static inline uint32_t crc32_ieee(const uint8_t *d, size_t n) { return crc32_ieee_update(0, d, n); }
