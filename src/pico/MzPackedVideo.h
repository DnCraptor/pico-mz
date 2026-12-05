// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

#define MZ_VIDEO_WIDTH 640u
#define MZ_VIDEO_HEIGHT 200u
#define MZ_VIDEO_STRIDE (MZ_VIDEO_WIDTH / 2u)

// Two BRG pixels per byte, left in the low nibble. The producer never
// exposes an unfinished frame to the consumer.
static inline void mz_pack_line(uint8_t* dst, const uint8_t* src) {
    for (unsigned x = 0; x < MZ_VIDEO_STRIDE; ++x)
        dst[x] = (uint8_t)((src[2*x] & 7u) | ((src[2*x+1] & 7u) << 4));
}
static inline uint16_t mz_rgb222_pair(uint8_t packed) {
    static const uint8_t rgb[8] = {0,3,48,51,12,15,60,63};
    return (uint16_t)(rgb[packed & 7u] | (rgb[(packed >> 4) & 7u] << 8));
}

#ifdef __cplusplus
extern "C" {
#endif
// Called only by core 1, once before generating each output frame.
const uint8_t* mz_video_acquire_frame(void);
#ifdef __cplusplus
}
#endif
