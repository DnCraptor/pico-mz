// SPDX-License-Identifier: GPL-3.0-or-later
#include "pico/MzPackedVideo.h"
#include <cstdio>
int main() {
    uint8_t src[MZ_VIDEO_WIDTH], packed[MZ_VIDEO_STRIDE];
    for (unsigned a = 0; a < 8; ++a) {
        for (unsigned b = 0; b < 8; ++b) {
            for (unsigned i = 0; i < MZ_VIDEO_WIDTH; i += 2) {
                src[i] = uint8_t(a); src[i+1] = uint8_t(b);
            }
            mz_pack_line(packed, src);
            const auto rgb = [](unsigned c) {
                return ((c & 1u) ? 3u : 0u) | ((c & 2u) ? 48u : 0u) | ((c & 4u) ? 12u : 0u);
            };
            for (auto p : packed) {
                if (p != (a | (b << 4)) || mz_rgb222_pair(p) != (rgb(a) | (rgb(b) << 8))) {
                    std::fprintf(stderr, "Incorrect packed pair %u/%u\n", a, b);
                    return 1;
                }
            }
        }
    }
    return 0;
}
