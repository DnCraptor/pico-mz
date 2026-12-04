// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal first firmware; Main.cpp is retained for the full platform port.
#include <cstring>
#include <pico/stdlib.h>
#include <pico/multicore.h>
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

namespace {
using mz2000::Machine;
using mz2000::InputReport;
static Machine machine;
static mz2000::Cpu cpu(machine);
static FATFS fs;
static uint8_t ipl[Machine::RomSize], font[Machine::RomSize];
static uint8_t tapeImage[mz2000::Tape::MaxSize];
alignas(4) static uint8_t frame[Machine::Height][Machine::Width];
static InputReport ps2Report, usbReport;
static uint8_t usbDev = 0, usbInstance = 0;
static Machine::Monitor monitor = Machine::Monitor::Green;
static bool running = false;
static bool oldReset = false, oldMonitor = false, oldReload = false;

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
    graphics_set_buffer(&frame[0][0], Machine::Width, Machine::Height);
    multicore_fifo_push_blocking(1);
    hdmi_dvi_core_loop();
}
void message(const char* line1, const char* line2) {
    std::memset(frame, 0, sizeof frame);
    graphics_type(16, 24, 0x3f, line1, std::strlen(line1));
    graphics_type(16, 40, 0x0c, line2, std::strlen(line2));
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
    constexpr uint8_t rgb[8] = {0,3,48,51,12,15,60,63};
    for (unsigned y = 0; y < Machine::Height; ++y) {
        machine.renderLine(y, frame[y], monitor);
        for (auto& pixel : frame[y]) pixel = rgb[pixel & 7];
    }
}
bool held(uint8_t key) { return ps2Report.has(key) || usbReport.has(key); }
void inputTick() {
    tuh_task();
    ps2.tick();
    const bool reload = held(0x43), reset = held(0x44), mode = held(0x45);
    if (reload && !oldReload) {
        if (!running) running = boot();
        else if (!loadTape()) {
            message("MZ-2000: invalid tape", "Check /mz/boot.mzt or boot.mzf, then F10");
            running = false;
        }
    }
    if (running && reset && !oldReset) { machine.powerOn(); cpu.reset(); }
    if (mode && !oldMonitor) monitor = monitor == Machine::Monitor::Green
        ? Machine::Monitor::Colour : Machine::Monitor::Green;
    oldReload = reload; oldReset = reset; oldMonitor = mode;
    if (held(0x4c) && (held(0xe0) || held(0xe4)) && (held(0xe2) || held(0xe6))) {
        watchdog_reboot(0, 0, 0);
        while (true) tight_loop_contents();
    }
    mz2000::applyInput(machine, ps2Report, usbReport);
}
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
    multicore_launch_core1(videoCore);
    multicore_fifo_pop_blocking(); // framebuffer initialized by core1
    running = boot();
    uint64_t deadline = time_us_64();
    unsigned frameTicks = 0;
    while (true) {
        inputTick();
        if (running) {
            unsigned budget = Machine::CpuHz / 1000;
            while (budget) {
                const unsigned remain = Machine::FrameTicks - frameTicks;
                const unsigned n = budget < remain ? budget : remain;
                cpu.run(n);
                budget -= n;
                frameTicks += n;
                if (frameTicks == Machine::FrameTicks) { render(); frameTicks = 0; }
            }
        }
        deadline += 1000;
        const uint64_t now = time_us_64();
        if (now < deadline) sleep_us(deadline - now);
        else if (now - deadline > 2000) deadline = now;
    }
}
