// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Analogue audio output, shared with pico-mz700. Included by MzBoot.cpp only.
// PWM on PWM_PIN0/PWM_PIN1 or I2S on AUDIO_DATA_PIN/AUDIO_CLOCK_PIN(+1).
// Murmulator boards carry either an I2S DAC module or the PWM RC filter;
// the link is probed at boot (see pico-spec testPins). Pico-PC has only PWM
// and Pimoroni Pico DV only an on-board I2S DAC, so those boards force the
// output via AUDIO_FORCE_PWM / AUDIO_FORCE_I2S. HDMI audio is independent
// of this choice and plays the same samples.
#include <cstdint>
#include <cstring>
#include <hardware/gpio.h>
#include <hardware/pwm.h>
#include <hardware/sync.h>
#include <pico/time.h>
#include "audio.h"
#if defined(HDMI_HSTX)
#include "hdmi-hstx.h"
#elif defined(MZ_HDMI_AUDIO)
#include "hdmi-dvi.h"
#endif
#include "mz2000/Beeper.h"

namespace {
constexpr unsigned AudioRate = mz2000::Beeper::SampleRate;
constexpr unsigned AudioRingSize = 1024;
constexpr unsigned AudioRingMask = AudioRingSize - 1;
constexpr uint16_t AudioPwmMax = 4095;

static volatile int16_t audioRing[AudioRingSize];
static volatile uint32_t audioHead = 0, audioTail = 0;
static int16_t audioLast = 0;
static uint32_t audioUnderrun = 0;
static volatile uint32_t audioMissing = 0, audioDropped = 0;
static int32_t audioPwmErr = 0;
static int32_t audioPeriodErr = 0;
static int audioPeriod = 20;
static bool audioReady = false;
static bool audioI2sMode = false;
static repeating_timer_t audioTimer;
static i2s_config_t audioI2s;

// Drive pin0 HIGH: does pin1 follow it against its pull-down?
static int audioTestHigh(uint32_t pin0, uint32_t pin1, int res) {
    gpio_init(pin0);
    gpio_set_dir(pin0, GPIO_OUT);
    sleep_ms(33);
    gpio_put(pin0, 1);
    gpio_init(pin1);
    gpio_set_dir(pin1, GPIO_IN);
    gpio_pull_down(pin1);
    sleep_ms(33);
    if (gpio_get(pin1)) res |= (1 << 5) | 1;
    gpio_deinit(pin0);
    gpio_deinit(pin1);
    return res;
}

// Drive pin0 LOW: does pin1 follow it against its pull-up?
static int audioTestLow(uint32_t pin0, uint32_t pin1, int res) {
    gpio_init(pin0);
    gpio_set_dir(pin0, GPIO_OUT);
    sleep_ms(33);
    gpio_put(pin0, 0);
    gpio_init(pin1);
    gpio_set_dir(pin1, GPIO_IN);
    gpio_pull_up(pin1);
    sleep_ms(33);
    if (!gpio_get(pin1)) res |= 1;
    gpio_deinit(pin0);
    gpio_deinit(pin1);
    return res;
}

// Returns a bitmask describing what is connected between pin0 and pin1:
// bits 4/2 = HIGH under pull-down (back-fed by external circuitry),
// bits 3/1 = HIGH under pull-up, bit 0 = active connection detected.
static int audioTestPins(uint32_t pin0, uint32_t pin1) {
    gpio_init(pin0);
    gpio_set_dir(pin0, GPIO_IN);
    gpio_pull_down(pin0);
    gpio_init(pin1);
    gpio_set_dir(pin1, GPIO_IN);
    gpio_pull_down(pin1);
    sleep_ms(33);
    const int pin0vPD = gpio_get(pin0);
    const int pin1vPD = gpio_get(pin1);
    gpio_deinit(pin0);
    gpio_deinit(pin1);

    gpio_init(pin0);
    gpio_set_dir(pin0, GPIO_IN);
    gpio_pull_up(pin0);
    gpio_init(pin1);
    gpio_set_dir(pin1, GPIO_IN);
    gpio_pull_up(pin1);
    sleep_ms(33);
    const int pin0vPU = gpio_get(pin0);
    const int pin1vPU = gpio_get(pin1);
    gpio_deinit(pin0);
    gpio_deinit(pin1);

    int res = (pin0vPD << 4) | (pin0vPU << 3) |
              (pin1vPD << 2) | (pin1vPU << 1);

    if (pin0vPD == 1) {
        if (pin0vPU == 1) {
            if (pin1vPD == 1 && pin1vPU == 1)
                return audioTestLow(pin0, pin1, res);
            return res;
        }
        if (pin1vPD == 1 && pin1vPU == 0)
            return res | (1 << 5) | 1;
        return res;
    }
    if (pin0vPU == 1) {
        if (pin1vPD == 0 && pin1vPU == 1)
            return audioTestHigh(pin0, pin1, res);
        return res;
    }
    if (pin1vPD == 0 && pin1vPU == 0)
        return audioTestHigh(pin0, pin1, res);
    return res;
}

static bool audioProbeI2s(void) {
#if defined(AUDIO_FORCE_PWM)
    return false;
#elif defined(AUDIO_FORCE_I2S)
    return true;
#else
    // Drain residual charge from the PWM RC filter before probing; otherwise
    // a warm restart can read HIGH and falsely select I2S.
    gpio_init(AUDIO_DATA_PIN);
    gpio_set_dir(AUDIO_DATA_PIN, GPIO_OUT);
    gpio_put(AUDIO_DATA_PIN, 0);
    gpio_init(AUDIO_CLOCK_PIN);
    gpio_set_dir(AUDIO_CLOCK_PIN, GPIO_OUT);
    gpio_put(AUDIO_CLOCK_PIN, 0);
    sleep_ms(50);
    gpio_deinit(AUDIO_DATA_PIN);
    gpio_deinit(AUDIO_CLOCK_PIN);

    int code = audioTestPins(AUDIO_DATA_PIN, AUDIO_CLOCK_PIN);
    // HIGH under pull-down means external circuitry is back-feeding the pin;
    // that is not a floating I2S module.
    if (code & 0b10100) code = 0;
    return code != 0;
#endif
}

static bool audioStartI2s(void) {
    std::memset(&audioI2s, 0, sizeof audioI2s);
    audioI2s.sample_freq = AudioRate;
    audioI2s.channel_count = 2;
    audioI2s.data_pin = AUDIO_DATA_PIN;
    audioI2s.clock_pin_base = AUDIO_CLOCK_PIN;
    audioI2s.pio = pio1;
    audioI2s.volume = 0;
    audioI2s.dma_trans_count = 0;
    if (!i2s_init(&audioI2s)) return false;
    // Prefill the TX FIFO with silence so the I2S clocks start cleanly.
    for (unsigned i = 0; i < 8; ++i) {
        if (pio_sm_is_tx_fifo_full(audioI2s.pio, audioI2s.sm)) break;
        pio_sm_put(audioI2s.pio, audioI2s.sm, 0);
    }
    return true;
}

static void audioStartPwm(void) {
    pwm_config config = pwm_get_default_config();
    pwm_config_set_clkdiv(&config, 1.0f);
    pwm_config_set_wrap(&config, AudioPwmMax);
    gpio_set_function(PWM_PIN0, GPIO_FUNC_PWM);
    gpio_set_function(PWM_PIN1, GPIO_FUNC_PWM);
    const uint slice0 = pwm_gpio_to_slice_num(PWM_PIN0);
    const uint slice1 = pwm_gpio_to_slice_num(PWM_PIN1);
    pwm_init(slice0, &config, true);
    if (slice1 != slice0) pwm_init(slice1, &config, true);
    pwm_set_gpio_level(PWM_PIN0, 2048);
    pwm_set_gpio_level(PWM_PIN1, 2048);
}

static void __not_in_flash_func(audioWritePwm)(int16_t sample) {
    int32_t x = int32_t(sample) + 32768 + audioPwmErr;
    if (x < 0) x = 0;
    else if (x > 65535) x = 65535;
    const uint16_t out = uint16_t(x >> 4);
    audioPwmErr = x - (int32_t(out) << 4);
    pwm_set_gpio_level(PWM_PIN0, out);
    pwm_set_gpio_level(PWM_PIN1, out);
}

static bool __not_in_flash_func(audioTimerCallback)(repeating_timer_t* rt) {
    // Timer periods are whole microseconds; spread the 20.833 us sample
    // period as 20/21 us so the average rate is exactly 48 kHz.
    audioPeriodErr += 1000000 - audioPeriod * int32_t(AudioRate);
    if (audioPeriodErr >= int32_t(AudioRate)) {
        audioPeriodErr -= int32_t(AudioRate);
        rt->delay_us = -(audioPeriod + 1);
    } else {
        rt->delay_us = -audioPeriod;
    }

    int16_t sample = 0;
    if (audioTail != audioHead) {
        sample = audioRing[audioTail];
        audioTail = (audioTail + 1u) & AudioRingMask;
        audioUnderrun = 0;
    } else if (audioUnderrun < 64) {
        audioMissing = audioMissing + 1u;
        // Hold the last sample briefly across scheduling jitter, then go
        // silent when the machine/menu stops producing samples.
        ++audioUnderrun;
        sample = audioLast;
    }
    audioLast = sample;

    if (audioI2sMode) {
        if (!pio_sm_is_tx_fifo_full(audioI2s.pio, audioI2s.sm)) {
            const uint32_t frame =
                (uint32_t(uint16_t(sample)) << 16) | uint16_t(sample);
            pio_sm_put(audioI2s.pio, audioI2s.sm, frame);
        }
    } else {
        audioWritePwm(sample);
    }
    return true;
}

static void __not_in_flash_func(audioSinkSample)(int16_t sample) {
    if (audioReady) {
        const uint32_t next = (audioHead + 1u) & AudioRingMask;
        if (next != audioTail) {
            audioRing[audioHead] = sample;
            __dmb();
            audioHead = next;
        } else {
            audioDropped = audioDropped + 1u;
        }
    }
#ifdef MZ_HDMI_AUDIO
    mz_hdmi_push_audio_sample(sample);
#endif
}

// PCM counters for the statistics line: the HDMI ring when HDMI carries the
// sound, otherwise the PWM/I2S one.
static void audioStats(uint32_t* missing, uint32_t* dropped, uint32_t* fill) {
#ifdef MZ_HDMI_AUDIO
    mz_hdmi_audio_stats(missing, dropped, fill);
#else
    *missing = audioMissing;
    *dropped = audioDropped;
    *fill = (audioHead - audioTail) & AudioRingMask;
#endif
}

static const char* audioOutputName(void) {
    return !audioReady ? "none" : audioI2sMode ? "I2S" : "PWM";
}

static void startAudio(void) {
    audioI2sMode = false;
    if (audioProbeI2s() && audioStartI2s()) {
        audioI2sMode = true;
    } else {
        audioStartPwm();
    }

    audioHead = audioTail = 0;
    audioLast = 0;
    audioUnderrun = 0;
    audioPwmErr = 0;
    audioPeriod = int(1000000u / AudioRate);
    audioPeriodErr = 0;
    if (add_repeating_timer_us(-audioPeriod, audioTimerCallback, nullptr, &audioTimer))
        audioReady = true;
}
} // namespace
