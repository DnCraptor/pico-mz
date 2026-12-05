#ifndef HDMI_DVI_H
#define HDMI_DVI_H

#include <stdbool.h>
#include <stdint.h>

// One encoded row is sent twice by libdvi. MZ-2000 uses a 640x200 raster.
#define TEXTMODE_COLS 80
#define TEXTMODE_ROWS 30

#ifdef MZ_HDMI_640
#define DVI_FRAME_WIDTH   640
#define DVI_FRAME_HEIGHT  240
#else
#define DVI_FRAME_WIDTH   800
#define DVI_FRAME_HEIGHT  300
#endif

static inline void graphics_set_flashmode(bool flash_line, bool flash_frame) {
    (void)flash_line; (void)flash_frame;
}
static inline void graphics_set_bgcolor(uint32_t color888) {
    (void)color888;
}

// RP2040: публикация видеопамяти и регистров Корвета для прямого
// построчного рендеринга на core1 без полноэкранного framebuffer.
void graphics_set_korvet_source(
        const uint8_t* plane0, const uint8_t* plane1,
        const uint8_t* plane2, const uint8_t* symbols,
        const uint8_t* attrs, const uint8_t* font,
        const uint8_t* palette, const uint8_t* lut,
        bool wide_char_mode, bool show_border);

// Цикл кодирования строк. Занимает ядро целиком и не возвращается.
void hdmi_dvi_core_loop(void);

// Передать один стереоотсчёт 16+16 бит в HDMI audio ring.
// До инициализации DVI отсчёт безопасно отбрасывается.
void hdmi_dvi_push_audio_sample(int16_t left, int16_t right);

// Mono PCM at exactly 48 kHz, duplicated to both HDMI channels.
void mz_hdmi_push_audio_sample(int16_t sample);
void mz_hdmi_audio_stats(uint32_t* missing, uint32_t* dropped, uint32_t* fill);

#endif // HDMI_DVI_H
