#pragma once
#include <stdint.h>

#define TEXTMODE_COLS 80
#define TEXTMODE_ROWS 30

#ifdef __cplusplus
extern "C" {
#endif

// Обслуживание кадров на ядре 1, после graphics_init(). Не возвращается.
void hdmi_hstx_core_loop(void);

// Отсчёт 48 кГц, одинаковый в обоих каналах. Только ядро 0.
void mz_hdmi_push_audio_sample(int16_t sample);
void mz_hdmi_audio_stats(uint32_t* missing, uint32_t* dropped, uint32_t* fill);

#ifdef __cplusplus
}
#endif
