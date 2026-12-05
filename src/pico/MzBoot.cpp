// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal first firmware; Main.cpp is retained for the full platform port.
#include <cstring>
#include <pico/stdlib.h>
#include <pico/multicore.h>
#include <pico/util/queue.h>
#include <hardware/clocks.h>
#include <hardware/vreg.h>
#include <hardware/watchdog.h>
#include <hardware/regs/qmi.h>
#include <hardware/structs/qmi.h>
#include "ff.h"
#include "graphics.h"
#include "ps2kbd_mrmltr.h"
#include "mz2000/Cpu.h"
#include "MzInput.h"
#include "MzPackedVideo.h"
#include "font8x8.h"

namespace {
using mz2000::Machine;
using mz2000::InputReport;
static Machine machine;
static mz2000::Cpu cpu(machine);
static FATFS fs;
static uint8_t ipl[Machine::RomSize], font[Machine::RomSize];
static uint8_t tapeImage[mz2000::Tape::MaxSize];
static_assert(Machine::Width == MZ_VIDEO_WIDTH && Machine::Height == MZ_VIDEO_HEIGHT);
// Same total pixel storage as the old 8-bit single buffer (128000 bytes).
alignas(4) static uint8_t frames[2][MZ_VIDEO_HEIGHT][MZ_VIDEO_STRIDE];
static bool statsDrawn[2] = {};
static uint32_t statsRevision = 1, slotStatsRevision[2] = {};
static queue_t freeFrames, readyFrames;
static uint8_t frontFrame = 0; // core 1 only
static InputReport ps2Report, usbReport;
static uint8_t usbDev = 0, usbInstance = 0;
static Machine::Monitor monitor = Machine::Monitor::Green;
static bool running = false;
static bool oldReset = false, oldMonitor = false, oldReload = false;
static bool showStats = false, oldStatsKey = false;
static char statsLine1[78] = "Collecting timing statistics...";
static char statsLine2[78] = {};

// Bounded integer-only formatting: no pico_printf / __wrap_snprintf dependency.
struct StatsWriter {
    char* pos;
    char* end; // reserved for NUL
    template <size_t N> explicit StatsWriter(char (&dst)[N])
        : pos(dst), end(dst + N - 1) { *pos = '\0'; }
    void put(char c) { if (pos != end) { *pos++ = c; *pos = '\0'; } }
    void text(const char* s) { while (*s) put(*s++); }
    void number(uint32_t value) {
        char digits[10];
        unsigned n = 0;
        do { digits[n++] = char('0' + value % 10u); value /= 10u; } while (value);
        while (n) put(digits[--n]);
    }
};

// Flash timing from donor Main.cpp; executed in SRAM.
void __not_in_flash_func(setFlashTiming)(uint32_t mhz) {
    const uint32_t hz = mhz * 1000000u;
    const uint32_t div = (hz + 87999999u) / 88000000u;
    const uint32_t rx = div + (hz / div > 100000000u ? 1u : 0u);
    qmi_hw->m[0].timing = 0x60007000u |
        (rx << QMI_M0_TIMING_RXDELAY_LSB) |
        (div << QMI_M0_TIMING_CLKDIV_LSB);
}
void setReport(InputReport& dst, const hid_keyboard_report_t& src) {
    for (auto k : src.keycode) if (k >= 1 && k <= 3) return;
    dst.modifiers = src.modifier;
    std::memcpy(dst.keys, src.keycode, sizeof dst.keys);
    // PS/2 driver may report modifiers as HID usages in keycode[].
    for (auto k : dst.keys) if (k >= 0xe0 && k <= 0xe7)
        dst.modifiers |= uint8_t(1u << (k - 0xe0));
}
void onPs2(hid_keyboard_report_t* current, hid_keyboard_report_t*) {
    setReport(ps2Report, *current);
}
static Ps2Kbd_Mrmltr ps2(pio1, KBD_CLOCK_PIN, onPs2);
void __not_in_flash_func(videoCore)() {
    graphics_init();
    multicore_fifo_push_blocking(1);
    hdmi_dvi_core_loop();
}
void messageText(uint8_t slot, unsigned y, uint8_t color, const char* text) {
    for (unsigned x = 16; *text && x + 8 <= MZ_VIDEO_WIDTH; x += 8, ++text) {
        const uint8_t* glyph = font_8x8 + static_cast<uint8_t>(*text) * 8;
        for (unsigned j = 0; j < 8; ++j) {
            for (unsigned k = 0; k < 8; ++k) {
                if (glyph[j] & (1u << k)) {
                    auto& b = frames[slot][y+j][(x+k)/2];
                    b |= uint8_t(color << (((x+k) & 1u) * 4));
                }
            }
        }
    }
}
void message(const char* line1, const char* line2) {
    uint8_t slot;
    queue_remove_blocking(&freeFrames, &slot);
    machine.invalidateVideo();
    statsDrawn[slot] = false;
    std::memset(frames[slot], 0, sizeof frames[slot]);
    messageText(slot, 24, 7, line1);
    messageText(slot, 40, 4, line2);
    queue_add_blocking(&readyFrames, &slot);
}
bool readRom(const char* path, uint8_t* dst) {
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) return false;
    UINT n = 0;
    const bool ok = f_size(&f) == Machine::RomSize &&
        f_read(&f, dst, Machine::RomSize, &n) == FR_OK && n == Machine::RomSize;
    f_close(&f);
    return ok;
}
// A fixed-name tape for bring-up; no ROM bypass or direct RAM loading.
// Missing media is valid. A malformed file is reported instead of played.
bool loadTape() {
    machine.tape().eject();
    FIL f;
    FRESULT r = f_open(&f, "0:/mz/boot.mzt", FA_READ);
    if (r == FR_NO_FILE) r = f_open(&f, "0:/mz/boot.mzf", FA_READ);
    if (r == FR_NO_FILE) return true;
    if (r != FR_OK) return false;
    const auto size = f_size(&f);
    UINT n = 0;
    const bool ok = size <= sizeof tapeImage &&
        f_read(&f, tapeImage, static_cast<UINT>(size), &n) == FR_OK &&
        n == size && machine.tape().insert(tapeImage, n);
    f_close(&f);
    return ok;
}
bool boot() {
    if (f_mount(&fs, "0:", 1) != FR_OK) {
        message("MZ-2000: SD mount failed", "Insert SD and press F10 to retry");
        return false;
    }
    if (!readRom("0:/mz/ipl.rom", ipl)) {
        message("MZ-2000: missing or invalid IPL ROM", "Need /mz/ipl.rom (2048 bytes), then F10");
        return false;
    }
    if (!readRom("0:/mz/cgrom.rom", font)) {
        message("MZ-2000: missing or invalid CGROM", "Need /mz/cgrom.rom (2048 bytes), then F10");
        return false;
    }
    if (!loadTape()) {
        message("MZ-2000: invalid tape", "Check /mz/boot.mzt or boot.mzf, then F10");
        return false;
    }
    machine.setRoms(ipl, font);
    machine.powerOn();
    cpu.reset();
    return true;
}
void render() {
    uint8_t slot;
    // Do not stall emulated time if the previous frame is still pending.
    if (!queue_try_remove(&freeFrames, &slot)) return;
    for (unsigned y = 0; y < Machine::Height; ++y) {
        if (showStats && y >= 184) continue; // overlay owns these rows
        const bool dirty = machine.takeVideoDirty(y, slot);
        if (dirty || (statsDrawn[slot] && y >= 184))
            machine.renderPackedLine(y, frames[slot][y], monitor);
    }
    if (showStats && (!statsDrawn[slot] || slotStatsRevision[slot] != statsRevision)) {
        // Draw only on the unpublished back buffer.
        std::memset(frames[slot][184], 0, 16 * MZ_VIDEO_STRIDE);
        messageText(slot, 184, 7, statsLine1);
        messageText(slot, 192, 7, statsLine2);
    }
    statsDrawn[slot] = showStats;
    slotStatsRevision[slot] = statsRevision;
    queue_add_blocking(&readyFrames, &slot);
}
bool held(uint8_t key) { return ps2Report.has(key) || usbReport.has(key); }
void inputTick() {
    tuh_task();
    ps2.tick();
    const bool reload = held(0x43), reset = held(0x44), mode = held(0x45);
    const bool statsKey = held(0x42) && (held(0xe0) || held(0xe4)); // Ctrl+F9
    if (statsKey && !oldStatsKey) showStats = !showStats;
    oldStatsKey = statsKey;
    if (reload && !oldReload) {
        if (!running) running = boot();
        else if (!loadTape()) {
            message("MZ-2000: invalid tape", "Check /mz/boot.mzt or boot.mzf, then F10");
            running = false;
        }
    }
    if (running && reset && !oldReset) { machine.powerOn(); cpu.reset(); }
    if (mode && !oldMonitor) {
        monitor = monitor == Machine::Monitor::Green ? Machine::Monitor::Colour : Machine::Monitor::Green;
        machine.invalidateVideo();
    }
    oldReload = reload; oldReset = reset; oldMonitor = mode;
    if (held(0x4c) && (held(0xe0) || held(0xe4)) && (held(0xe2) || held(0xe6))) {
        watchdog_reboot(0, 0, 0);
        while (true) tight_loop_contents();
    }
    mz2000::applyInput(machine, ps2Report, usbReport);
}
}
extern "C" const uint8_t* __not_in_flash_func(mz_video_acquire_frame)(void) {
    uint8_t next;
    if (queue_try_remove(&readyFrames, &next)) {
        const uint8_t previous = frontFrame;
        frontFrame = next;
        // All rows from the previous frame have already been encoded.
        queue_add_blocking(&freeFrames, &previous);
    }
    return &frames[frontFrame][0][0];
}
// Native USB host: one boot keyboard; merge its state with PS/2.
extern "C" void tuh_hid_mount_cb(uint8_t dev, uint8_t instance,
                                  const uint8_t*, uint16_t) {
    if (!usbDev && tuh_hid_interface_protocol(dev, instance) == HID_ITF_PROTOCOL_KEYBOARD) {
        usbDev = dev;
        usbInstance = instance;
        tuh_hid_receive_report(dev, instance);
    }
}
extern "C" void tuh_hid_umount_cb(uint8_t dev, uint8_t instance) {
    if (dev == usbDev && instance == usbInstance) { usbDev = 0; usbReport = {}; }
}
extern "C" void tuh_hid_report_received_cb(uint8_t dev, uint8_t instance,
                                            const uint8_t* data, uint16_t len) {
    if (dev != usbDev || instance != usbInstance) return;
    if (len == sizeof(hid_keyboard_report_t)) {
        hid_keyboard_report_t report;
        std::memcpy(&report, data, sizeof report);
        setReport(usbReport, report);
    }
    tuh_hid_receive_report(dev, instance);
}
int main() {
    vreg_disable_voltage_limit();
    vreg_set_voltage(VREG_VOLTAGE_1_50);
    sleep_ms(33);
    setFlashTiming(CPU_MHZ);
    set_sys_clock_khz(CPU_MHZ * 1000u, true);
    ps2.init_gpio();
    tuh_init(BOARD_TUH_RHPORT);
    queue_init(&freeFrames, sizeof(uint8_t), 1);
    queue_init(&readyFrames, sizeof(uint8_t), 1);
    const uint8_t back = 1;
    queue_add_blocking(&freeFrames, &back);
    multicore_launch_core1(videoCore);
    multicore_fifo_pop_blocking(); // framebuffer initialized by core1
    running = boot();
#ifdef MZ_HDMI_AUDIO
    machine.setAudioSink(mz_hdmi_push_audio_sample);
#endif
    uint64_t deadline = time_us_64();
    unsigned frameTicks = 0;
    uint64_t statsSince = deadline;
    uint32_t measuredTicks = 0, maxRenderUs = 0, cpuUs = 0, renderUs = 0, resyncs = 0;
    uint32_t previousMissing = 0, previousDropped = 0, fill = 0;
    mz_hdmi_audio_stats(&previousMissing, &previousDropped, &fill);
    while (true) {
        inputTick();
        if (running) {
            unsigned budget = Machine::CpuHz / 1000;
            while (budget) {
                const unsigned remain = Machine::FrameTicks - frameTicks;
                const unsigned n = budget < remain ? budget : remain;
                const uint64_t cpuStart = time_us_64();
                cpu.run(n);
                cpuUs += uint32_t(time_us_64() - cpuStart);
                measuredTicks += n;
                budget -= n;
                frameTicks += n;
                if (frameTicks == Machine::FrameTicks) {
                    const uint64_t start = time_us_64();
                    render();
                    const uint32_t us = uint32_t(time_us_64() - start);
                    renderUs += us;
                    if (us > maxRenderUs) maxRenderUs = us;
                    frameTicks = 0;
                }
            }
        }
        deadline += 1000;
        uint64_t now = time_us_64();
        if (now - statsSince >= 1000000u) {
            uint32_t missing, dropped;
            mz_hdmi_audio_stats(&missing, &dropped, &fill);
            const uint32_t elapsed = uint32_t(now - statsSince);
            const unsigned khz = unsigned(uint64_t(measuredTicks) * 1000u / elapsed);
            // Report actual ticks per wall-clock second, and counts over this interval.
            if (showStats) {
                StatsWriter a(statsLine1);
                a.text("Z80 "); a.number(khz);
                a.text(" kHz  Render max "); a.number(maxRenderUs);
                a.text(" us  Resync "); a.number(resyncs);
                a.text(" CPUms "); a.number(cpuUs / 1000u);
                StatsWriter b(statsLine2);
                b.text("PCM missing "); b.number(missing - previousMissing);
                b.text("  dropped "); b.number(dropped - previousDropped);
                b.text("  fill "); b.number(fill);
                b.text(" Renderms "); b.number(renderUs / 1000u);
                ++statsRevision;
            }
            previousMissing = missing;
            previousDropped = dropped;
            statsSince = now;
            measuredTicks = maxRenderUs = cpuUs = renderUs = resyncs = 0;
            now = time_us_64();
        }
        if (now < deadline) sleep_us(deadline - now);
        else if (now - deadline > 2000) { deadline = now; ++resyncs; }
    }
}
