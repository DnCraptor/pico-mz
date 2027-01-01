// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Exact two-pixel TMDS state transitions for full-range RGB111. As in the
// planar pair encoder of pico-mm, encode each lane independently. Here all
// three lanes can share one table because every component is either 0 or 255.
// Low 20 bits: two symbols in transmission order; high bits: next table base.
// A sparse key (0x11) selects bits from the two packed BRG pixels directly.
#define MZ_TMDS_MASK 0xfffffu
#define MZ_TMDS_ZERO (4u * 32u)
typedef struct { uint32_t step[9 * 32]; } mz_tmds_table_t;

static inline unsigned mz_tmds_component(unsigned on, int* rd) {
    // DVI transition-minimized q_m is 0x100 for 0, 0x0ff for 255.
    // These two input values both have |balance| = 8.
    unsigned symbol;
    if (*rd < 0) {
        symbol = on ? 0x0ffu : 0x3ffu;
        *rd += on ? 6 : 10;
    } else {
        symbol = on ? 0x200u : 0x100u;
        *rd -= 8;
    }
    return symbol;
}
static inline void mz_tmds_init(mz_tmds_table_t* table) {
    for (unsigned d = 0; d < 9; ++d) {
        for (unsigned k = 0; k < 32; ++k) {
            int rd = (int)d * 2 - 8;
            unsigned a = mz_tmds_component(k & 1u, &rd);
            unsigned b = mz_tmds_component(k & 16u, &rd);
            unsigned next = (unsigned)(rd + 8) / 2u * 32u;
            table->step[d * 32u + k] = a | (b << 10) | (next << 20);
        }
    }
}

// Pairs for plain DVI output (no HDMI audio), same table format. Cheap USB
// capture devices drop the legal pairs above after about 0.1 s but keep the
// pairs of Murmulator OS / pico-spec: the second symbol of an equal pair is
// the first one with D0-7 flipped. An 80-column pair may hold two different
// pixels; 0x100 and 0x2ff already cancel each other, so every pair has zero
// disparity and no state is carried over. Values differ from 0/255 by 1 LSB.
static inline unsigned mz_tmds_dvi_pair(unsigned first, unsigned second) {
    const unsigned a = first ? 0x2ffu : 0x100u;
    const unsigned b = second ? 0x2ffu : 0x100u;
    return a | ((a == b ? a ^ 0xffu : b) << 10);
}
static inline void mz_tmds_init_dvi(mz_tmds_table_t* table) {
    for (unsigned i = 0; i < 9 * 32; ++i)
        table->step[i] = mz_tmds_dvi_pair(i & 1u, i & 16u) | (MZ_TMDS_ZERO << 20);
}

// Every call begins after horizontal control symbols, so reset running
// disparity separately in each lane. No heuristic dependent on pixel runs.
// pairs is the complete active HDMI width/2 (including any black side bars).
static inline void mz_tmds_encode_pairs(const mz_tmds_table_t* __restrict table,
        const uint8_t* __restrict pixels, uint32_t* __restrict out, unsigned pairs) {
    uint32_t* bdst = out;
    uint32_t* gdst = out + pairs;
    uint32_t* rdst = out + 2u * pairs;
    unsigned b = MZ_TMDS_ZERO, g = MZ_TMDS_ZERO, r = MZ_TMDS_ZERO;
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC unroll 4
#endif
    for (unsigned i = 0; i < pairs; ++i) {
        const unsigned c = pixels[i];
        const uint32_t wb = table->step[b | (c & 0x11u)];
        const uint32_t wg = table->step[g | ((c >> 2) & 0x11u)];
        const uint32_t wr = table->step[r | ((c >> 1) & 0x11u)];
        bdst[i] = wb & MZ_TMDS_MASK;
        gdst[i] = wg & MZ_TMDS_MASK;
        rdst[i] = wr & MZ_TMDS_MASK;
        b = wb >> 20; g = wg >> 20; r = wr >> 20;
    }
}

// Exact row comparison, including non-uniform and high-entropy patterns.
// memcpy into uint32_t avoids aliasing violations; the constant 4-byte
// copies inline on Cortex-M33. No hash or lossy comparison.
static inline int mz_tmds_rows_equal(const uint8_t* a, const uint8_t* b, unsigned bytes) {
    while (bytes >= 4) {
        uint32_t x, y;
        memcpy(&x, a, 4); memcpy(&y, b, 4);
        if (x != y) return 0;
        a += 4; b += 4; bytes -= 4;
    }
    while (bytes--) if (*a++ != *b++) return 0;
    return 1;
}

#if defined(__ARM_ARCH_8M_MAIN__) && defined(__thumb__)
#ifdef __cplusplus
extern "C" {
#endif
// SRAM-resident fixed-work fast path; pair count must be positive and /4.
void mz_tmds_encode_pairs_m33(const mz_tmds_table_t* table,
        const uint8_t* pixels, uint32_t* out, unsigned pairs);
#ifdef __cplusplus
}
#endif
#endif
