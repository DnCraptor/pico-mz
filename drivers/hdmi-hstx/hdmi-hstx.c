// HDMI со звуком для MZ-2000 на блоке HSTX микроконтроллера RP2350, GP12–GP19.
//
// Сериализатор, строение строки и план data islands — из murm386
// (drivers/hdmi-hstx), который основан на frank-quake2 и pico_hdmi
// (fliperama86, Unlicense, см. LICENSE.pico_hdmi). Здесь один режим
// 640x480@60, звук 48 кГц и источник пикселей MZ-2000.
//
// Строку целиком описывает пакет: команды HSTX и 320 слов данных. Пакетов два,
// по одному на канал DMA; прерывание приходит по концу строки, и к этому
// моменту её пакет уже свободен, в него собирается строка через одну.
#include "hdmi-hstx.h"
#include "hstx_data_island.h"
#include "graphics.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/resets.h"
#include "hardware/structs/dma_debug.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"
#include "pico/MzPackedVideo.h"

#define HSTX_CLOCK_HZ 126000000u    // 5 тактов DDR на символ: 25,2 МГц

#define H_FRONT 16u
#define H_SYNC  96u
#define H_BACK  48u
#define H_ACTIVE 640u
#define H_TOTAL (H_FRONT + H_SYNC + H_BACK + H_ACTIVE)

// Кадр начинается с гашения.
#define V_FRONT 10u
#define V_SYNC  2u
#define V_BACK  33u
#define V_ACTIVE 480u
#define V_ACTIVE_BEGIN (V_FRONT + V_SYNC + V_BACK)
#define V_TOTAL (V_ACTIVE_BEGIN + V_ACTIVE)
#define V_IMAGE_BEGIN (V_ACTIVE_BEGIN + (V_ACTIVE - 2u * MZ_VIDEO_HEIGHT) / 2u)
#define V_IMAGE_END (V_IMAGE_BEGIN + 2u * MZ_VIDEO_HEIGHT)

_Static_assert(H_ACTIVE == MZ_VIDEO_WIDTH, "one MZ-2000 dot is one HDMI pixel");

enum {
    CMD_RAW = 0x0000,
    CMD_RAW_REPEAT = 0x1000,
    CMD_TMDS = 0x2000,
    CMD_NOP = 0xf000
};

// Управляющие символы. Синхронизация отрицательная и идёт по каналу 0.
#define CTRL_00 0x354u
#define CTRL_01 0x0abu
#define CTRL_10 0x154u
#define CTRL_11 0x2abu
#define LANES(l0, l1, l2) ((l0) | (l1) << 10 | (l2) << 20)
#define VIDEO_GUARD LANES(0x2ccu, 0x133u, 0x2ccu)

#define VIDEO_PREAMBLE_SYMBOLS 8u
#define VIDEO_GUARD_SYMBOLS 2u

enum {
    PACKET_ISLAND = 7,          // место data island в командах
    PACKET_HEADER_WORDS = 56,
    PACKET_PIXEL_WORDS = H_ACTIVE / 2
};

typedef enum { LINE_BLANK, LINE_VSYNC, LINE_ACTIVE, LINE_NONE } line_kind_t;

typedef struct {
    uint32_t commands[PACKET_HEADER_WORDS];
    uint32_t pixels[PACKET_PIXEL_WORDS];
} line_packet_t;

static line_packet_t packets[2];
static line_kind_t packet_kind[2];

// Байт кадра (две точки BRG) -> слово HSTX с двумя точками BGR555.
static uint32_t pair_lut[256];

static const uint8_t* volatile frame_source = NULL;
static volatile bool frame_request = false;

static uint dma_channels[2];
static uint32_t dma_mask;
static uint32_t dma_ctrl[2];
static uint completed_slot;
static uint next_line;

// ---------------------------------------------------------------------------
//  Звук: кольцо (пишет ядро 0, читает прерывание ядра 1) и data islands.
// ---------------------------------------------------------------------------

#define AUDIO_RATE 48000u
#define AUDIO_RING_SIZE 1024u
#define AUDIO_RING_MASK (AUDIO_RING_SIZE - 1u)
// 128 * 48000 = 25,2 МГц * N / CTS
#define ACR_N   6144u
#define ACR_CTS 25200u
#define SAMPLES_PER_PACKET 4
#define PACKETS_PER_BLOCK (192 / SAMPLES_PER_PACKET)
// За строку проходит H_TOTAL / 525 отсчётов: 25,2 МГц / 48 кГц = 525.
#define PACKET_COST (SAMPLES_PER_PACKET * 525u)

static int16_t audio_ring[AUDIO_RING_SIZE];
static volatile uint32_t audio_head = 0, audio_tail = 0;    // без заворота
static volatile uint32_t audio_missing = 0;     // только прерывание
static uint32_t audio_dropped = 0;              // только ядро 0

static hstx_data_island_t island_avi, island_audio_info, island_acr, island_acr_vsync,
    island_null, island_null_vsync, island_audio;
// Пакет с нулевыми отсчётами, каналы 1 и 2 в теле пакета очищены.
// Второй — с флагом B начала блока IEC 60958.
static uint32_t audio_template[2][HSTX_DI_WORDS];
static uint32_t packets_in_block;
static uint32_t sample_credit;

void __not_in_flash_func(mz_hdmi_push_audio_sample)(int16_t sample) {
    const uint32_t head = audio_head;
    if (head - audio_tail >= AUDIO_RING_SIZE) {
        ++audio_dropped;
        return;
    }
    audio_ring[head & AUDIO_RING_MASK] = sample;
    __dmb();
    audio_head = head + 1u;
}

void mz_hdmi_audio_stats(uint32_t* missing, uint32_t* dropped, uint32_t* fill) {
    *missing = audio_missing;
    *dropped = audio_dropped;
    *fill = audio_head - audio_tail;
}

static void audio_init_islands(void) {
    hstx_di_packet_t packet;
    const hstx_di_packet_t null_packet = {0};
    const hstx_di_sample_t zero[SAMPLES_PER_PACKET] = {0};

    // Каждый data island целиком внутри строчного синхроимпульса.
    hstx_di_packet_set_avi_infoframe(&packet, 1, 0);    // CEA VIC 1: 640x480p60
    hstx_encode_data_island(&island_avi, &packet, false, true);
    hstx_di_packet_set_audio_infoframe(&packet, AUDIO_RATE, 2, 16);
    hstx_encode_data_island(&island_audio_info, &packet, true, true);
    hstx_di_packet_set_acr(&packet, ACR_N, ACR_CTS);
    hstx_encode_data_island(&island_acr, &packet, false, true);
    hstx_encode_data_island(&island_acr_vsync, &packet, true, true);
    hstx_encode_data_island(&island_null, &null_packet, false, true);
    hstx_encode_data_island(&island_null_vsync, &null_packet, true, true);

    for (int b = 0; b < 2; ++b) {
        hstx_data_island_t island;
        hstx_di_packet_set_audio_samples(&packet, zero, SAMPLES_PER_PACKET, b ? 0 : 1);
        hstx_encode_data_island(&island, &packet, false, true);
        for (int i = 0; i < HSTX_DI_WORDS; ++i)
            audio_template[b][i] = i >= 2 && i < 34 ? island.words[i] & 0x3ffu
                                                    : island.words[i];
    }
}

static inline __attribute__((always_inline)) uint32_t parity8(uint32_t v) {
    v ^= v >> 4;
    return (0x6996u >> (v & 0xfu)) & 1u;
}

static void __time_critical_func(audio_make_packet)(void) {
    uint8_t sub[SAMPLES_PER_PACKET][8];
    const uint32_t head = audio_head;
    __dmb();
    uint32_t tail = audio_tail;
    for (int k = 0; k < SAMPLES_PER_PACKET; ++k) {
        uint32_t sample = 0;
        if (tail != head)
            sample = (uint16_t)audio_ring[tail++ & AUDIO_RING_MASK];
        else
            audio_missing = audio_missing + 1u;     // тишина вместо отсчёта
        const uint8_t lo = (uint8_t)sample, hi = (uint8_t)(sample >> 8);
        uint8_t* d = sub[k];
        d[0] = 0;
        d[1] = lo;
        d[2] = hi;
        d[3] = 0;
        d[4] = lo;
        d[5] = hi;
        d[6] = (uint8_t)(parity8((uint32_t)lo ^ hi) * 0x88u);
        uint8_t v = hstx_bch_table[lo];
        v = hstx_bch_table[hi ^ v];
        v = hstx_bch_table[v];
        v = hstx_bch_table[lo ^ v];
        v = hstx_bch_table[hi ^ v];
        d[7] = hstx_bch_table[d[6] ^ v];
    }
    __dmb();
    audio_tail = tail;

    const uint32_t* t = audio_template[packets_in_block == 0];
    if (++packets_in_block == PACKETS_PER_BLOCK)
        packets_in_block = 0;
    uint32_t* w = island_audio.words;
    w[0] = t[0];
    w[1] = t[1];
    w[34] = t[34];
    w[35] = t[35];
    for (int i = 0; i < 8; ++i) {
        uint32_t v = sub[0][i] | (uint32_t)sub[1][i] << 8 |
                     (uint32_t)sub[2][i] << 16 | (uint32_t)sub[3][i] << 24;
        uint32_t x = (v ^ (v >> 7)) & 0x00aa00aau;
        v = v ^ x ^ (x << 7);
        x = (v ^ (v >> 14)) & 0x0000ccccu;
        v = v ^ x ^ (x << 14);
        const uint32_t* ti = t + 2 + i * 4;
        uint32_t* wi = w + 2 + i * 4;
        wi[0] = ti[0] | (uint32_t)hstx_ter_c4[v & 15u] << 10 | (uint32_t)hstx_ter_c4[(v >> 8) & 15u] << 20;
        wi[1] = ti[1] | (uint32_t)hstx_ter_c4[(v >> 16) & 15u] << 10 | (uint32_t)hstx_ter_c4[(v >> 24) & 15u] << 20;
        wi[2] = ti[2] | (uint32_t)hstx_ter_c4[(v >> 4) & 15u] << 10 | (uint32_t)hstx_ter_c4[(v >> 12) & 15u] << 20;
        wi[3] = ti[3] | (uint32_t)hstx_ter_c4[(v >> 20) & 15u] << 10 | (uint32_t)hstx_ter_c4[(v >> 28) & 15u] << 20;
    }
}

static const uint32_t* __time_critical_func(line_island)(uint line) {
    sample_credit += H_TOTAL;
    if (line == 0)
        return island_avi.words;
    if (line == V_FRONT)
        return island_acr_vsync.words;
    if (line == V_FRONT + 1u)
        return island_audio_info.words;
    if (line < V_ACTIVE_BEGIN && line % 4u == 0)
        return island_acr.words;
    if (sample_credit >= PACKET_COST) {
        sample_credit -= PACKET_COST;
        audio_make_packet();
        return island_audio.words;
    }
    return island_null.words;
}

// ---------------------------------------------------------------------------
//  Строки.
// ---------------------------------------------------------------------------

// HDMI 1.4, 5.2: data island внутри HSYNC, перед точками — преамбула и
// защитный интервал. Все пакеты одной длины, последние 320 слов уходят в самом
// конце строки, поэтому у прерывания всегда целая строка запаса.
static void __time_critical_func(packet_set_kind)(uint slot, line_kind_t kind) {
    if (packet_kind[slot] == kind)
        return;
    packet_kind[slot] = kind;
    const bool vsync = kind == LINE_VSYNC;
    const bool active = kind == LINE_ACTIVE;
    const uint32_t idle0 = vsync ? CTRL_01 : CTRL_11;
    const uint32_t sync0 = vsync ? CTRL_00 : CTRL_10;
    const uint32_t idle = LANES(idle0, CTRL_00, CTRL_00);
    const uint32_t sync = LANES(sync0, CTRL_00, CTRL_00);
    uint32_t* c = packets[slot].commands;
    *c++ = CMD_RAW_REPEAT | H_FRONT;
    *c++ = idle;
    *c++ = CMD_NOP;
    *c++ = CMD_RAW_REPEAT | HSTX_DI_PREAMBLE;
    *c++ = LANES(sync0, CTRL_01, CTRL_01);
    *c++ = CMD_NOP;
    *c++ = CMD_RAW | HSTX_DI_WORDS;
    c += HSTX_DI_WORDS;
    *c++ = CMD_NOP;
    *c++ = CMD_RAW_REPEAT | (H_SYNC - HSTX_DI_PREAMBLE - HSTX_DI_WORDS);
    *c++ = sync;
    *c++ = CMD_NOP;
    *c++ = CMD_RAW_REPEAT | (H_BACK - VIDEO_PREAMBLE_SYMBOLS - VIDEO_GUARD_SYMBOLS);
    *c++ = idle;
    *c++ = CMD_NOP;
    *c++ = CMD_RAW_REPEAT | VIDEO_PREAMBLE_SYMBOLS;
    *c++ = active ? LANES(idle0, CTRL_01, CTRL_00) : idle;
    *c++ = CMD_NOP;
    if (active) {
        *c++ = CMD_RAW_REPEAT | VIDEO_GUARD_SYMBOLS;
        *c++ = VIDEO_GUARD;
        *c++ = CMD_TMDS | H_ACTIVE;
        return;     // точки пишет packet_draw()
    }
    *c++ = CMD_RAW_REPEAT | (VIDEO_GUARD_SYMBOLS + H_ACTIVE - PACKET_PIXEL_WORDS);
    *c++ = idle;
    *c++ = CMD_RAW | PACKET_PIXEL_WORDS;
    volatile uint32_t* p = packets[slot].pixels;    // не memset из flash
    for (unsigned i = 0; i < PACKET_PIXEL_WORDS; ++i)
        p[i] = idle;
}

static void __time_critical_func(packet_draw)(uint slot, uint line) {
    volatile uint32_t* p = packets[slot].pixels;    // не memset из flash
    const uint8_t* src = frame_source;
    if (!src || line < V_IMAGE_BEGIN || line >= V_IMAGE_END) {
        for (unsigned i = 0; i < PACKET_PIXEL_WORDS; ++i)
            p[i] = 0;
        return;
    }
    src += ((line - V_IMAGE_BEGIN) >> 1) * MZ_VIDEO_STRIDE;
    for (unsigned i = 0; i < PACKET_PIXEL_WORDS; i += 4, src += 4) {
        p[i] = pair_lut[src[0]];
        p[i + 1] = pair_lut[src[1]];
        p[i + 2] = pair_lut[src[2]];
        p[i + 3] = pair_lut[src[3]];
    }
}

static void __time_critical_func(queue_line)(uint slot) {
    const uint line = next_line;
    next_line = line + 1u == V_TOTAL ? 0 : line + 1u;

    if (line >= V_ACTIVE_BEGIN) {
        packet_set_kind(slot, LINE_ACTIVE);
        packet_draw(slot, line);
        // Последняя строка изображения собрана, старый кадр больше не читается.
        if (line == V_TOTAL - 1u)
            frame_request = true;
    } else {
        packet_set_kind(slot, line >= V_FRONT && line < V_FRONT + V_SYNC
                                  ? LINE_VSYNC : LINE_BLANK);
    }
    const uint32_t* island = line_island(line);
    volatile uint32_t* to = packets[slot].commands + PACKET_ISLAND; // не memcpy
    for (unsigned i = 0; i < HSTX_DI_WORDS; ++i)
        to[i] = island[i];

    // Канал остановлен; AL1_CTRL его не запускает, это сделает второй канал.
    dma_channel_hw_t* channel = &dma_hw->ch[dma_channels[slot]];
    channel->read_addr = (uintptr_t)&packets[slot];
    channel->transfer_count = PACKET_HEADER_WORDS + PACKET_PIXEL_WORDS;
    __dmb();
    channel->al1_ctrl = dma_ctrl[slot];
}

// ---------------------------------------------------------------------------
//  Сериализатор и DMA.
// ---------------------------------------------------------------------------

static void __time_critical_func(stop_pipeline)(void) {
    dma_set_irq1_channel_mask_enabled(dma_mask, false);
    // Сначала остановить оба канала: завершение одного запускает другой.
    for (uint slot = 0; slot < 2; ++slot)
        hw_clear_bits(&dma_hw->ch[dma_channels[slot]].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_abort(dma_channels[0]);
    dma_channel_abort(dma_channels[1]);
    hstx_ctrl_hw->csr = 0;
    dma_hw->ints1 = dma_mask;
}

static void __time_critical_func(configure_serializer)(void) {
    // Сброс всего блока очищает и FIFO, EN=0 — только сдвиговый регистр.
    hw_set_bits(&resets_hw->reset, RESETS_RESET_HSTX_BITS);
    hw_clear_bits(&resets_hw->reset, RESETS_RESET_HSTX_BITS);
    while (!(resets_hw->reset_done & RESETS_RESET_DONE_HSTX_BITS))
        tight_loop_contents();

    // Точка BGR555: синий — канал 0, зелёный — 1, красный — 2.
    hstx_ctrl_hw->expand_tmds =
        4u << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB |
        29u << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB |
        4u << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB |
        2u << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB |
        4u << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB |
        7u << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB;
    hstx_ctrl_hw->expand_shift =
        2u << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB |
        16u << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB |
        1u << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB;
    // Пять сдвигов DDR — один символ из 10 бит в каждом канале.
    hstx_ctrl_hw->csr = HSTX_CTRL_CSR_EXPAND_EN_BITS |
        5u << HSTX_CTRL_CSR_CLKDIV_LSB |
        5u << HSTX_CTRL_CSR_N_SHIFTS_LSB |
        2u << HSTX_CTRL_CSR_SHIFT_LSB;

    // CK- CK+, затем пары каналов; в HSTX_LANE_PINS — по цифре на канал,
    // первый вывод пары от GP12.
    hstx_ctrl_hw->bit[0] = HSTX_CTRL_BIT0_CLK_BITS | HSTX_CTRL_BIT0_INV_BITS;
    hstx_ctrl_hw->bit[1] = HSTX_CTRL_BIT0_CLK_BITS;
    for (uint lane = 0; lane < 3; ++lane) {
        const uint pair = HSTX_LANE_PINS >> (lane * 4u) & 15u;
        const uint32_t select = (lane * 10u) << HSTX_CTRL_BIT0_SEL_P_LSB |
                                (lane * 10u + 1u) << HSTX_CTRL_BIT0_SEL_N_LSB;
        hstx_ctrl_hw->bit[pair] = select | HSTX_CTRL_BIT0_INV_BITS;
        hstx_ctrl_hw->bit[pair + 1u] = select;
    }
}

static void __time_critical_func(start_pipeline)(void) {
    configure_serializer();
    next_line = 0;
    completed_slot = 0;
    for (uint slot = 0; slot < 2; ++slot) {
        dma_channel_hw_t* channel = &dma_hw->ch[dma_channels[slot]];
        channel->al1_ctrl = dma_ctrl[slot] & ~DMA_CH0_CTRL_TRIG_EN_BITS;
        channel->write_addr = (uintptr_t)&hstx_fifo_hw->fifo;
        dma_debug_hw->ch[dma_channels[slot]].dbg_ctdreq = 0;    // старые запросы
        queue_line(slot);
    }
    dma_hw->ints1 = dma_mask;
    dma_set_irq1_channel_mask_enabled(dma_mask, true);
    dma_start_channel_mask(1u << dma_channels[0]);
    // Первый символ — с данными в FIFO. Пакет длиннее FIFO, ожидание конечно.
    while ((hstx_fifo_hw->stat & HSTX_FIFO_STAT_LEVEL_BITS) < 2u)
        tight_loop_contents();
    hw_set_bits(&hstx_ctrl_hw->csr, HSTX_CTRL_CSR_EN_BITS);
}

static void __time_critical_func(dma_handler_hstx)(void) {
    const uint32_t pending = dma_hw->ints1 & dma_mask;
    if (!pending)
        return;
    const uint slot = completed_slot;
    dma_channel_hw_t* channel = &dma_hw->ch[dma_channels[slot]];
    const uint32_t expected = 1u << dma_channels[slot];
    dma_hw->ints1 = pending;
    hw_clear_bits(&channel->al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    __dmb();
    // Опоздание на целую строку: пакет уже читается снова. Начать заново.
    if (pending != expected || (channel->ctrl_trig & DMA_CH0_CTRL_TRIG_BUSY_BITS) ||
        (dma_hw->ints1 & dma_mask)) {
        stop_pipeline();
        start_pipeline();
        return;
    }
    completed_slot = slot ^ 1u;
    queue_line(slot);

    // Второй канал мог закончить, пока этот стоял: его запуск потерян, и
    // дальше никто никого не запустит. Порядок чтения важен.
    __dmb();
    for (int attempt = 0; attempt < 2; ++attempt) {
        uint32_t busy = dma_hw->ch[dma_channels[slot ^ 1u]].ctrl_trig;
        busy |= channel->ctrl_trig;
        if (busy & DMA_CH0_CTRL_TRIG_BUSY_BITS)
            return;
        __dmb();
    }
    stop_pipeline();
    start_pipeline();
}

void graphics_init(void) {
    for (unsigned i = 0; i < 256; ++i) {
        uint32_t word = 0;
        for (unsigned p = 0; p < 2; ++p) {
            const unsigned c = i >> (4u * p);
            const uint32_t pixel = (c & 1u ? 0x7c00u : 0) | (c & 2u ? 0x001fu : 0) |
                                   (c & 4u ? 0x03e0u : 0);
            word |= pixel << (16u * p);
        }
        pair_lut[i] = word;
    }
    audio_init_islands();
    packet_kind[0] = packet_kind[1] = LINE_NONE;

    const uint32_t sys_hz = clock_get_hz(clk_sys);
    hard_assert(sys_hz % HSTX_CLOCK_HZ == 0);
    clock_configure(clk_hstx, 0, CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLK_SYS,
                    sys_hz, HSTX_CLOCK_HZ);

    for (uint slot = 0; slot < 2; ++slot)
        dma_channels[slot] = (uint)dma_claim_unused_channel(true);
    for (uint slot = 0; slot < 2; ++slot) {
        dma_channel_config c = dma_channel_get_default_config(dma_channels[slot]);
        channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
        channel_config_set_dreq(&c, DREQ_HSTX);
        channel_config_set_chain_to(&c, dma_channels[slot ^ 1u]);
        channel_config_set_high_priority(&c, true);
        dma_ctrl[slot] = c.ctrl;
    }
    dma_mask = (1u << dma_channels[0]) | (1u << dma_channels[1]);

    for (uint pin = 12; pin < 20; ++pin)
        gpio_set_function(pin, GPIO_FUNC_HSTX);

    // Прерывание обслуживает ядро, вызвавшее graphics_init(): ядро 1.
    irq_set_exclusive_handler(DMA_IRQ_1, dma_handler_hstx);
    irq_set_priority(DMA_IRQ_1, 0);
    const uint32_t irq = save_and_disable_interrupts();
    irq_set_enabled(DMA_IRQ_1, true);
    start_pipeline();
    restore_interrupts(irq);
}

void __not_in_flash_func(hdmi_hstx_core_loop)(void) {
    while (true) {
        frame_source = mz_video_acquire_frame();
        while (!frame_request)
            __wfi();    // прерывание приходит каждую строку
        frame_request = false;
    }
}
