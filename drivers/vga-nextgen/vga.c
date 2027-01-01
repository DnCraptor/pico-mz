// VGA для MZ-2000 на резисторном ЦАП 2-2-2 + HSYNC/VSYNC. Схема вывода
// (PIO + два канала DMA + прерывание раз в строку) — от vga-nextgen проекта
// pico-korvet; растр и источник пикселей свои.
//
// 640x480@60: кадр 640x200 с удвоением строк занимает 400 строк, по 40 строк
// сверху и снизу пустые, как и на HDMI. При 252 МГц делитель PIO ровно 10.
#include "graphics.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"
#include "pico/MzPackedVideo.h"

#define PIXEL_CLOCK_HZ 25200000u

// Строка начинается с HSYNC; все размеры кратны четырём.
#define H_SYNC    96u
#define H_IMAGE   (H_SYNC + 48u)
#define H_TOTAL   800u
#define V_VISIBLE 480u
#define V_SYNC_BEGIN 490u
#define V_SYNC_END   491u
#define V_TOTAL   525u
#define V_IMAGE   ((V_VISIBLE - 2u * MZ_VIDEO_HEIGHT) / 2u)

// Биты 7 и 6 — VSYNC и HSYNC, активный уровень низкий.
#define LVL_IDLE  0xC0u
#define LVL_HSYNC 0x80u
#define LVL_VSYNC 0x40u

static const uint16_t pio_program_VGA_instructions[] = {
    0x6008, // out pins, 8
};

static const struct pio_program pio_program_VGA = {
    .instructions = pio_program_VGA_instructions,
    .length = 1,
    .origin = -1,
};

// 0 — пустая строка, 1 — кадровый синхроимпульс, 2 и 3 — строки изображения.
static uint32_t line_data[4][H_TOTAL / 4u];
static uint32_t* lines_pattern[4] = {
    line_data[0], line_data[1], line_data[2], line_data[3]
};

// Байт кадра (две точки BRG) -> два байта ЦАП с неактивной синхронизацией.
static uint16_t pair_lut[256];

static int sm_vga = -1;
static int dma_chan_ctrl;
static int dma_chan;

static const uint8_t* volatile frame_source = NULL;
static volatile bool frame_request = false;

static void __time_critical_func(dma_handler_VGA)(void) {
    dma_hw->ints0 = 1u << dma_chan_ctrl;

    // Прерывание приходит в начале очередной строки; здесь выбирается
    // следующая за ней.
    static uint32_t screen_line = 0;
    if (++screen_line == V_TOTAL)
        screen_line = 0;

    if (screen_line < V_IMAGE ||
        screen_line >= V_IMAGE + 2u * MZ_VIDEO_HEIGHT) {
        const bool vsync =
            screen_line >= V_SYNC_BEGIN && screen_line <= V_SYNC_END;
        dma_channel_set_read_addr(dma_chan_ctrl,
                                  &lines_pattern[vsync ? 1 : 0], false);
        // Последняя строка изображения собрана, старый кадр больше не читается.
        if (screen_line == V_VISIBLE)
            frame_request = true;
        return;
    }

    const uint32_t image_line = screen_line - V_IMAGE;
    if (image_line & 1u)
        return;     // повтор той же строки

    const uint32_t y = image_line >> 1;
    uint32_t** output = &lines_pattern[2u + (y & 1u)];
    const uint8_t* src = frame_source;
    if (src) {
        src += y * MZ_VIDEO_STRIDE;
        uint32_t* dst = *output + H_IMAGE / 4u;
        for (unsigned i = MZ_VIDEO_STRIDE / 2u; i--; src += 2)
            *dst++ = pair_lut[src[0]] | ((uint32_t)pair_lut[src[1]] << 16);
    }
    dma_channel_set_read_addr(dma_chan_ctrl, output, false);
}

void __not_in_flash_func(vga_system_clock_changed)(void) {
    if (sm_vga < 0)
        return;
    // Делитель 16.8 в старших разрядах регистра, с округлением.
    const uint32_t hz = clock_get_hz(clk_sys);
    const uint32_t div =
        (uint32_t)(((uint64_t)hz * 256u + PIXEL_CLOCK_HZ / 2u) / PIXEL_CLOCK_HZ);
    PIO_VGA->sm[sm_vga].clkdiv = div << PIO_SM0_CLKDIV_FRAC_LSB;
}

static void init_lines(void) {
    for (unsigned n = 0; n < 4; ++n) {
        const uint32_t idle = (n == 1 ? LVL_VSYNC : LVL_IDLE) * 0x01010101u;
        const uint32_t sync = (n == 1 ? 0u : LVL_HSYNC) * 0x01010101u;
        for (unsigned i = 0; i < H_TOTAL / 4u; ++i)
            line_data[n][i] = i < H_SYNC / 4u ? sync : idle;
    }
    for (unsigned i = 0; i < 256; ++i)
        pair_lut[i] = (uint16_t)(mz_rgb222_pair((uint8_t)i) | LVL_IDLE * 0x0101u);
}

void graphics_init(void) {
    init_lines();

    const uint offset = pio_add_program(PIO_VGA, &pio_program_VGA);
    sm_vga = pio_claim_unused_sm(PIO_VGA, true);
    const uint sm = (uint)sm_vga;
    for (uint i = 0; i < 8; ++i)
        pio_gpio_init(PIO_VGA, VGA_BASE_PIN + i);
    pio_sm_set_consecutive_pindirs(PIO_VGA, sm, VGA_BASE_PIN, 8, true);

    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset, offset);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    sm_config_set_out_shift(&c, true, true, 32);
    sm_config_set_out_pins(&c, VGA_BASE_PIN, 8);
    pio_sm_init(PIO_VGA, sm, offset, &c);
    vga_system_clock_changed();
    pio_sm_set_enabled(PIO_VGA, sm, true);

    dma_chan_ctrl = dma_claim_unused_channel(true);
    dma_chan = dma_claim_unused_channel(true);

    dma_channel_config c0 = dma_channel_get_default_config(dma_chan);
    channel_config_set_transfer_data_size(&c0, DMA_SIZE_32);
    channel_config_set_dreq(&c0, pio_get_dreq(PIO_VGA, sm, true));
    channel_config_set_chain_to(&c0, dma_chan_ctrl);
    channel_config_set_high_priority(&c0, true);
    dma_channel_configure(dma_chan, &c0, &PIO_VGA->txf[sm],
                          lines_pattern[0], H_TOTAL / 4u, false);

    dma_channel_config c1 = dma_channel_get_default_config(dma_chan_ctrl);
    channel_config_set_transfer_data_size(&c1, DMA_SIZE_32);
    channel_config_set_read_increment(&c1, false);
    channel_config_set_chain_to(&c1, dma_chan);
    channel_config_set_high_priority(&c1, true);
    dma_channel_configure(dma_chan_ctrl, &c1, &dma_hw->ch[dma_chan].read_addr,
                          &lines_pattern[0], 1, false);

    irq_set_exclusive_handler(VGA_DMA_IRQ, dma_handler_VGA);
    dma_channel_set_irq0_enabled(dma_chan_ctrl, true);
    irq_set_enabled(VGA_DMA_IRQ, true);
    dma_start_channel_mask(1u << dma_chan);
}

void __not_in_flash_func(vga_core_loop)(void) {
    while (true) {
        frame_source = mz_video_acquire_frame();
        while (!frame_request)
            __wfi();    // прерывание приходит каждую строку
        frame_request = false;
    }
}
