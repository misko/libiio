/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef SPF_PROCESSED_WIRE_H
#define SPF_PROCESSED_WIRE_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
static inline void put16(uint8_t *p, uint16_t x)
{
	p[0] = x; p[1] = x >> 8;
}
static inline void put32(uint8_t *p, uint32_t x)
{
	put16(p, x); put16(p + 2, x >> 16);
}
static inline void put64(uint8_t *p, uint64_t x)
{
	put32(p, x); put32(p + 4, x >> 32);
}
static inline uint16_t get16(const uint8_t *p)
{
	return p[0] | ((uint16_t)p[1] << 8);
}
static inline uint32_t get32(const uint8_t *p)
{
	return get16(p) | ((uint32_t)get16(p + 2) << 16);
}
static inline uint64_t get64(const uint8_t *p)
{
	return get32(p) | ((uint64_t)get32(p + 4) << 32);
}
static inline uint32_t crc32(const uint8_t *p, size_t n)
{
	uint32_t x = UINT32_MAX;
	while (n--) {
		x ^= *p++;
		for (unsigned i = 0; i < 8; i++)
			x = (x >> 1) ^ (UINT32_C(0xedb88320) & (0U - (x & 1)));
	}
	return ~x;
}
static inline bool nonzero(const uint8_t *p, size_t n)
{
	while (n--) if (*p++) return true;
	return false;
}
#endif
