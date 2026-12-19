/**
 * newsheenpuck.cpp — Retia Newsheen puck board support, end to end.
 *
 * Single owner of all puck hardware bring-up. See newsheenpuck.h for the API.
 * Layout:
 *
 *   1. LoRa CS park.
 *   2. Lamp driver: eight WS2812B on GPIO 16, driven with the RMT peripheral.
 *   3. Lamp behaviour: what the lamp shows, from s.lamp.* and the radio state.
 *   4. The Service hooks.
 *
 * The SX1262 (Seeed Wio-SX1262 module) lives on its own SPI bus, separate from
 * the flash bus, and is powered directly from 3V3 — no rail to bring up and no
 * shared bus to race. CS still gets parked HIGH before loraInit() owns it.
 */
#include "newsheenpuck.h"

#include "storage.h"        /* sys.board */

#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <atomic>
#include <cstdlib>
#include <cstring>

/* =========================================================================
 * 1. LoRa CS park
 * ========================================================================= */

static void puckLoraCsPark(void)
{
    /* The LoRa radio CS pin comes from iface-lora's Kconfig
     * (CONFIG_LORA0_CS_PIN); defined only when iface-lora is staged. */
#if defined(CONFIG_LORA0_CS_PIN)
    gpio_config_t cs = {};
    cs.pin_bit_mask = 1ULL << CONFIG_LORA0_CS_PIN;
    cs.mode         = GPIO_MODE_OUTPUT;
    cs.pull_up_en   = GPIO_PULLUP_DISABLE;
    cs.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cs.intr_type    = GPIO_INTR_DISABLE;
    gpio_config(&cs);
    gpio_set_level((gpio_num_t)CONFIG_LORA0_CS_PIN, 1);
#endif
}

/* =========================================================================
 * 2. Lamp
 *
 * WS2812B wants an 800 kHz bit stream with ~0.3/0.9 us pulses; RMT makes it
 * from a byte buffer with the stock bytes encoder. The channel is enabled only
 * for the length of one frame: an enabled RMT channel holds a power-management
 * lock, and the LEDs latch their colour, so there is nothing to keep running
 * between updates. The pin idles LOW, held there through sleep, because a
 * floating data line is how a WS2812 chain picks up stray colours.
 * ========================================================================= */

static rmt_channel_handle_t s_lampChan;
static rmt_encoder_handle_t s_lampEnc;
static SemaphoreHandle_t    s_lampLock;

static bool puckLampOpen(void)
{
    if (s_lampChan) return true;

    rmt_tx_channel_config_t cc = {};
    cc.gpio_num          = (gpio_num_t)PUCK_LAMP_PIN;
    cc.clk_src           = RMT_CLK_SRC_DEFAULT;
    cc.resolution_hz     = 10 * 1000 * 1000;      /* 0.1 us per tick */
    cc.mem_block_symbols = 64;
    cc.trans_queue_depth = 1;
    if (rmt_new_tx_channel(&cc, &s_lampChan) != ESP_OK) {
        s_lampChan = nullptr;
        return false;
    }

    rmt_bytes_encoder_config_t ec = {};
    ec.bit0.level0 = 1; ec.bit0.duration0 = 3;    /* 0: 0.3 us high, 0.9 us low */
    ec.bit0.level1 = 0; ec.bit0.duration1 = 9;
    ec.bit1.level0 = 1; ec.bit1.duration0 = 9;    /* 1: 0.9 us high, 0.3 us low */
    ec.bit1.level1 = 0; ec.bit1.duration1 = 3;
    ec.flags.msb_first = 1;
    if (rmt_new_bytes_encoder(&ec, &s_lampEnc) != ESP_OK) {
        rmt_del_channel(s_lampChan);
        s_lampChan = nullptr;
        return false;
    }

    gpio_set_pull_mode((gpio_num_t)PUCK_LAMP_PIN, GPIO_PULLDOWN_ONLY);
    gpio_sleep_sel_dis((gpio_num_t)PUCK_LAMP_PIN);

    s_lampLock = xSemaphoreCreateMutex();
    return true;
}

bool puckLampFill(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_lampChan) return false;

    uint8_t grb[PUCK_LAMP_COUNT * 3];
    for (int i = 0; i < PUCK_LAMP_COUNT; i++) {
        grb[i * 3 + 0] = g;
        grb[i * 3 + 1] = r;
        grb[i * 3 + 2] = b;
    }

    if (s_lampLock) xSemaphoreTake(s_lampLock, portMAX_DELAY);
    bool ok = false;
    if (rmt_enable(s_lampChan) == ESP_OK) {
        rmt_transmit_config_t tx = {};
        ok = rmt_transmit(s_lampChan, s_lampEnc, grb, sizeof(grb), &tx) == ESP_OK
          && rmt_tx_wait_all_done(s_lampChan, 100) == ESP_OK;
        rmt_disable(s_lampChan);
    }
    /* The chain latches on 280 us of LOW; hold the lock across it so a second
     * caller's frame cannot run into this one. */
    vTaskDelay(pdMS_TO_TICKS(2));
    if (s_lampLock) xSemaphoreGive(s_lampLock);
    return ok;
}

/* =========================================================================
 * 3. Lamp behaviour
 *
 * Three settings (straddle.yaml's `settings:` block puts them in the browser):
 *
 *   s.lamp.mode        0 off · 1 radio status · 2 one colour
 *   s.lamp.brightness  1-100 %
 *   s.lamp.color       rrggbb, used in mode 2
 *
 * In mode 1 the colour follows lora.0.state, so a puck on a shelf says whether
 * its radio is on the air:
 *
 *   up            green     on the air
 *   unconfigured  amber     needs a frequency (also rnsd_unavailable)
 *   down          blue      radio switched off
 *   error         red       radio fault
 *   (not yet set) violet    still starting
 *
 * The storage callbacks run on the storage task and must not block, so they
 * only work out the colour and hand it to a small task that owns the LEDs.
 * ========================================================================= */

static TaskHandle_t           s_lampTask;
static std::atomic<uint32_t>  s_lampTarget{0};

static uint32_t puckLampScale(uint32_t rgb, int pct)
{
    if (pct < 0)   pct = 0;
    if (pct > 100) pct = 100;
    uint32_t out = 0;
    for (int shift = 16; shift >= 0; shift -= 8) {
        uint32_t c = (rgb >> shift) & 0xFF;
        uint32_t v = c * (uint32_t)pct / 100;
        if (c && pct && !v) v = 1;              /* keep the hue at the bottom of the range */
        out |= v << shift;
    }
    return out;
}

static void puckLampRecompute(void)
{
    int mode = storageGetInt("s.lamp.mode", 1);
    int pct  = storageGetInt("s.lamp.brightness", 12);

    uint32_t rgb = 0;
    if (mode == 2) {
        char hex[8];
        storageGetStr("s.lamp.color", hex, sizeof(hex), "8020ff");
        rgb = (uint32_t)strtoul(hex, nullptr, 16) & 0xFFFFFF;
    } else if (mode == 1) {
        char st[24];
        storageGetStr("lora.0.state", st, sizeof(st), "");
        if      (!strcmp(st, "up"))    rgb = 0x00ff50;
        else if (!strcmp(st, "error")) rgb = 0xff0000;
        else if (!strcmp(st, "down"))  rgb = 0x0040ff;
        else if (st[0])                rgb = 0xff7000;
        else                           rgb = 0x8020ff;
    }

    s_lampTarget.store(puckLampScale(rgb, pct));
    if (s_lampTask) xTaskNotifyGive(s_lampTask);
}

static void puckLampTask(void*)
{
    for (;;) {
        uint32_t rgb = s_lampTarget.load();
        puckLampFill((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
}

/* =========================================================================
 * 4. Service hooks — see newsheenpuck.h.
 * ========================================================================= */

void NewsheenPuckBoard::onStart() {
    puckLoraCsPark();

    /* A dim violet as soon as the firmware runs: a headless board with a lamp
     * on it should say it is alive without a cable. */
    if (puckLampOpen()) puckLampFill(10, 2, 16);
}

void NewsheenPuckBoard::onInit() {
    storageSet("sys.board", BOARD_NAME);

    if (!s_lampChan) return;
    xTaskCreate(puckLampTask, "puck_lamp", 4096, nullptr, 2, &s_lampTask);

    /* Hosted on the storage task: app_main, which runs this, ends after boot
     * and would take an ordinary subscription with it. Subscribed before the
     * first read, so a state published in between is not missed. */
    storageSubscribeChanges("s.lamp",       [](const char*, const char*) { puckLampRecompute(); }, true);
    storageSubscribeChanges("lora.0.state", [](const char*, const char*) { puckLampRecompute(); }, true);
    puckLampRecompute();
}
