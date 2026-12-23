/**
 * newsheenpuck.cpp — Retia Newsheen puck board support, end to end.
 *
 * Single owner of all puck hardware bring-up. See newsheenpuck.h for the API.
 * Layout:
 *
 *   1. LoRa CS park.
 *   2. Lamp driver: eight WS2812B on GPIO 16, driven with the RMT peripheral.
 *   3. Lamp behaviour: what the lamp shows, from s.lamp.* and the radio state.
 *   4. The button: next look, brightness, lamp off and on.
 *   5. The Service hooks.
 *
 * The SX1262 (Seeed Wio-SX1262 module) lives on its own SPI bus, separate from
 * the flash bus, and is powered directly from 3V3 — no rail to bring up and no
 * shared bus to race. CS still gets parked HIGH before loraInit() owns it.
 */
#include "newsheenpuck.h"

#include "auth.h"           /* authRealmUnset */
#include "pm.h"             /* pmGpioWakeEnable */
#include "spi_helper.h"     /* spiHelperEnsureGpioIsr */
#include "storage.h"        /* sys.board, s.lamp.* */

#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"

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

/* Send one frame: PUCK_LAMP_COUNT * 3 bytes, green-red-blue per LED. */
static bool puckLampWrite(const uint8_t* grb)
{
    if (!s_lampChan) return false;

    if (s_lampLock) xSemaphoreTake(s_lampLock, portMAX_DELAY);
    bool ok = false;
    if (rmt_enable(s_lampChan) == ESP_OK) {
        rmt_transmit_config_t tx = {};
        ok = rmt_transmit(s_lampChan, s_lampEnc, grb, PUCK_LAMP_COUNT * 3, &tx) == ESP_OK
          && rmt_tx_wait_all_done(s_lampChan, 100) == ESP_OK;
        rmt_disable(s_lampChan);
    }
    /* The chain latches on 280 us of LOW. Spin through it with the lock held
     * (an RTOS tick is 10 ms here, far too coarse to wait with) so the next
     * frame cannot run into this one. */
    esp_rom_delay_us(300);
    if (s_lampLock) xSemaphoreGive(s_lampLock);
    return ok;
}

bool puckLampFill(uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t grb[PUCK_LAMP_COUNT * 3];
    for (int i = 0; i < PUCK_LAMP_COUNT; i++) {
        grb[i * 3 + 0] = g;
        grb[i * 3 + 1] = r;
        grb[i * 3 + 2] = b;
    }
    return puckLampWrite(grb);
}

/* =========================================================================
 * 3. Lamp behaviour
 *
 * Settings (straddle.yaml's `settings:` block puts them in the browser):
 *
 *   s.lamp.mode        what the lamp shows, one of the LAMP_* looks below
 *   s.lamp.brightness  1-100 %
 *   s.lamp.color       rrggbb, used by "one colour" and "breathing"
 *   s.lamp.last        the look to come back to when the button switches the
 *                      lamp on again (written by the button, not shown)
 *
 * In LAMP_STATUS the colour follows lora.0.state, so a puck on a shelf says
 * whether its radio is on the air:
 *
 *   up            green     on the air
 *   unconfigured  amber     needs a frequency (also rnsd_unavailable)
 *   down          blue      radio switched off (also: never enabled, which
 *                           publishes no state at all)
 *   error         red       radio fault
 *   (not yet set) violet    still starting
 *
 * Before any of that, while nobody has set the admin password (Reticulum does
 * not start without one), the lamp is violet whatever the radio says:
 * breathing while the puck's setup network is up, which is the cue to join it
 * and open the page, and steady once that network has switched itself off,
 * which is the cue to unplug the puck and plug it back in.
 *
 * Whatever the look, the lamp blinks white for a few seconds when a phone or
 * a laptop joins the puck's own network. Every puck's setup network and setup
 * page look alike, and in a room full of them this is the one thing that says
 * which puck a phone has just joined, before anybody types a password into
 * the wrong one. A lamp switched off stays off.
 *
 * The storage callbacks run on the storage task and must not block, so they
 * only read the settings into a few atomics and wake the task that owns the
 * LEDs. A still look is drawn once and the task sleeps until the next change;
 * a moving look is redrawn every LAMP_FRAME_MS from the clock, so its speed
 * does not depend on how punctual the frames are.
 * ========================================================================= */

enum {
    LAMP_OFF     = 0,
    LAMP_STATUS  = 1,   /* colour = radio state */
    LAMP_COLOUR  = 2,   /* one steady colour */
    LAMP_RAINBOW = 3,   /* the colour wheel laid around the ring, turning */
    LAMP_FADE    = 4,   /* the whole lamp drifting through the colour wheel */
    LAMP_BREATHE = 5,   /* one colour, swelling and fading */
    LAMP_LOOKS
};

#define LAMP_FRAME_MS       30      /* 3 RTOS ticks */
#define LAMP_RAINBOW_MS     8000    /* one turn of the ring */
#define LAMP_FADE_MS        60000   /* once around the colour wheel */
#define LAMP_BREATHE_MS     4000    /* one breath */
#define LAMP_BREATHE_FLOOR  26      /* dimmest point of a breath, of 256 */
#define LAMP_JOIN_MS        3000    /* the blinking after a device joins the setup network */
#define LAMP_JOIN_BLINK_MS  500     /* one blink, ... */
#define LAMP_JOIN_ON_MS     300     /* ... lit for this much of it */
#define LAMP_JOIN_MIN_PCT   40      /* at least this bright, so it shows at the default 12 % */
#define LAMP_HOOK_RETRY_MS  1000    /* until the Wi-Fi event subscription is in place */

static TaskHandle_t           s_lampTask;
static std::atomic<int>       s_lampMode{LAMP_STATUS};
static std::atomic<int>       s_lampPct{12};
static std::atomic<uint32_t>  s_lampRgb{0x8020ff};   /* full-scale colour, for the looks that take one */
static std::atomic<bool>      s_lampWaiting{false};  /* status look, no admin password yet */
static std::atomic<uint64_t>  s_lampJoinUntil{0};    /* ms clock; blinking for a join until then */

/* What the lamp is showing, in words, published as lamp.now for the Lamp pane
 * and the console (`show lamp.now`): a lamp across the room, or one nobody can
 * see at all, can still be read. Index = the reason the recompute settled on. */
enum {
    NOW_STARTING, NOW_WAIT_AP, NOW_WAIT_NOAP, NOW_UP, NOW_UNCONF, NOW_DOWN,
    NOW_ERROR, NOW_OFF, NOW_COLOUR, NOW_RAINBOW, NOW_FADE, NOW_BREATHE,
    NOW_JOIN,
    NOW_COUNT
};
static const char* const kLampNow[NOW_COUNT] = {
    "Violet: starting",
    "Violet, breathing: waiting for an admin password",
    "Violet: no admin password, setup network is off (unplug and replug)",
    "Green: radio on the air",
    "Amber: radio needs a frequency",
    "Blue: radio switched off",
    "Red: radio fault",
    "Off",
    "One colour",
    "Rainbow",
    "Colour fade",
    "Breathing",
    "White, blinking: a device joined the setup network",
};
static std::atomic<int>       s_lampNow{NOW_STARTING};

#define LAMP_WAIT_POLL_MS   1000    /* how often a waiting lamp looks for the password */

static bool puckLampMoves(int mode)
{
    return mode == LAMP_RAINBOW || mode == LAMP_FADE || mode == LAMP_BREATHE;
}

/* Scale a colour by `scale` / 65536, rounding each channel to the nearest
 * step. A colour too dim to show at all keeps its strongest channel at 1, so
 * the lowest brightness setting never reads as off. */
static uint32_t puckLampScale(uint32_t rgb, uint32_t scale)
{
    uint32_t out = 0;
    int top = 0;
    for (int shift = 16; shift >= 0; shift -= 8) {
        uint32_t c = (rgb >> shift) & 0xFF;
        if (c > ((rgb >> top) & 0xFF)) top = shift;
        out |= ((c * scale + 32768) >> 16) << shift;
    }
    if (!out && rgb && scale) out = 1u << top;
    return out;
}

/* A point on the colour wheel at full strength. hue: 0-65535, once around. */
static uint32_t puckLampHue(uint16_t hue)
{
    uint32_t h    = (uint32_t)hue * 6;
    uint32_t up   = (h >> 8) & 0xFF;            /* position inside the sixth */
    uint32_t down = 255 - up;
    switch (h >> 16) {
        case 0:  return 0xFF0000 | (up << 8);       /* red to yellow */
        case 1:  return (down << 16) | 0x00FF00;    /* yellow to green */
        case 2:  return 0x00FF00 | up;              /* green to cyan */
        case 3:  return (down << 8) | 0x0000FF;     /* cyan to blue */
        case 4:  return (up << 16) | 0x0000FF;      /* blue to magenta */
        default: return 0xFF0000 | down;            /* magenta to red */
    }
}

/* Where `ms` falls in a cycle of `period` ms, as 0-65535. */
static uint32_t puckLampPhase(uint64_t ms, uint32_t period)
{
    return (uint32_t)(((ms % period) << 16) / period);
}

static void puckLampRender(uint8_t* grb, int mode, int pct, uint32_t rgb, uint64_t ms)
{
    uint32_t px[PUCK_LAMP_COUNT];
    uint32_t scale = (uint32_t)pct * 65536 / 100;

    switch (mode) {
    case LAMP_OFF:
        for (int i = 0; i < PUCK_LAMP_COUNT; i++) px[i] = 0;
        break;
    case LAMP_RAINBOW: {
        uint32_t base = puckLampPhase(ms, LAMP_RAINBOW_MS);
        for (int i = 0; i < PUCK_LAMP_COUNT; i++)
            px[i] = puckLampHue((uint16_t)(base + (uint32_t)i * (65536 / PUCK_LAMP_COUNT)));
        break;
    }
    case LAMP_FADE: {
        uint32_t c = puckLampHue((uint16_t)puckLampPhase(ms, LAMP_FADE_MS));
        for (int i = 0; i < PUCK_LAMP_COUNT; i++) px[i] = c;
        break;
    }
    case LAMP_BREATHE: {
        /* A triangle wave eased at both ends (3t^2 - 2t^3), so the lamp
         * lingers at the top and bottom of each breath. All of 0-256. */
        uint32_t ph  = puckLampPhase(ms, LAMP_BREATHE_MS) >> 7;        /* 0-511 */
        uint32_t t   = ph < 256 ? ph : 512 - ph;
        uint32_t e   = (t * t * (768 - 2 * t)) >> 16;
        uint32_t lvl = LAMP_BREATHE_FLOOR + (((256 - LAMP_BREATHE_FLOOR) * e) >> 8);
        scale = (scale * lvl) >> 8;
        for (int i = 0; i < PUCK_LAMP_COUNT; i++) px[i] = rgb;
        break;
    }
    default:    /* LAMP_STATUS, LAMP_COLOUR */
        for (int i = 0; i < PUCK_LAMP_COUNT; i++) px[i] = rgb;
        break;
    }

    for (int i = 0; i < PUCK_LAMP_COUNT; i++) {
        uint32_t c = puckLampScale(px[i], scale);
        grb[i * 3 + 0] = (c >> 8) & 0xFF;
        grb[i * 3 + 1] = (c >> 16) & 0xFF;
        grb[i * 3 + 2] = c & 0xFF;
    }
}

static void puckLampRecompute(void)
{
    int mode = storageGetInt("s.lamp.mode", LAMP_STATUS);
    if (mode < 0 || mode >= LAMP_LOOKS) mode = LAMP_STATUS;

    int pct = storageGetInt("s.lamp.brightness", 12);
    if (pct < 1)   pct = 1;
    if (pct > 100) pct = 100;

    int draw = mode;        /* what the lamp task draws; s.lamp.mode is untouched */
    bool waiting = false;
    int now = mode == LAMP_OFF     ? NOW_OFF
            : mode == LAMP_RAINBOW ? NOW_RAINBOW
            : mode == LAMP_FADE    ? NOW_FADE
            : mode == LAMP_BREATHE ? NOW_BREATHE
                                   : NOW_COLOUR;
    uint32_t rgb;
    if (mode == LAMP_STATUS && authRealmUnset("admin")) {
        /* No admin password yet: violet, breathing while the setup network is
         * there to set one on. Nothing tells this file when the password
         * lands, so the lamp task looks again every LAMP_WAIT_POLL_MS for as
         * long as this holds. */
        waiting = true;
        rgb = 0x8020ff;
        now = NOW_WAIT_NOAP;
        if (storageGetInt("wifi.ap.up", 0)) { draw = LAMP_BREATHE; now = NOW_WAIT_AP; }
    } else if (mode == LAMP_STATUS) {
        char st[24];
        storageGetStr("lora.0.state", st, sizeof(st), "");
        if      (!strcmp(st, "up"))    { rgb = 0x00ff50; now = NOW_UP; }
        else if (!strcmp(st, "error")) { rgb = 0xff0000; now = NOW_ERROR; }
        else if (!strcmp(st, "down"))  { rgb = 0x0040ff; now = NOW_DOWN; }
        else if (st[0])                { rgb = 0xff7000; now = NOW_UNCONF; }
        /* No state published. A radio that was never enabled publishes
         * nothing, and that is "switched off" to the person looking at it. */
        else if (!storageGetInt("s.lora.0.enable", 0)) { rgb = 0x0040ff; now = NOW_DOWN; }
        else                           { rgb = 0x8020ff; now = NOW_STARTING; }
    } else {
        char hex[8];
        storageGetStr("s.lamp.color", hex, sizeof(hex), "8020ff");
        rgb = (uint32_t)strtoul(hex, nullptr, 16) & 0xFFFFFF;
    }

    s_lampMode.store(draw);
    s_lampNow.store(now);
    s_lampWaiting.store(waiting);
    s_lampPct.store(pct);
    s_lampRgb.store(rgb);
    if (s_lampTask) xTaskNotifyGive(s_lampTask);
}

/* A device joined the puck's own access point. Runs on the system event task:
 * note the time and wake the lamp, nothing else. */
static void puckLampOnApJoin(void*, esp_event_base_t, int32_t, void*)
{
    s_lampJoinUntil.store((uint64_t)esp_timer_get_time() / 1000 + LAMP_JOIN_MS);
    if (s_lampTask) xTaskNotifyGive(s_lampTask);
}

static void puckLampTask(void*)
{
    uint8_t grb[PUCK_LAMP_COUNT * 3];
    uint64_t lastLook = 0;
    int told = -1;
    bool hooked = false;
    for (;;) {
        uint64_t now = (uint64_t)esp_timer_get_time() / 1000;
        /* Subscribed from here and tried again until it takes: the event loop
         * belongs to the network code, and may not exist yet on the first
         * pass. */
        if (!hooked) {
            hooked = esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED,
                                                         puckLampOnApJoin, nullptr, nullptr) == ESP_OK;
        }
        int mode = s_lampMode.load();
        uint64_t joinUntil = s_lampJoinUntil.load();
        bool joining = mode != LAMP_OFF && now < joinUntil;
        /* Published from here, not from the recompute: that one runs inside
         * storage callbacks, which is no place to write to storage from. */
        int nowIs = joining ? (int)NOW_JOIN : s_lampNow.load();
        if (nowIs != told) { told = nowIs; storageSet("lamp.now", kLampNow[nowIs]); }
        /* Waiting for the admin password: look for it once a second. The
         * recompute notifies this task, which costs one extra pass. */
        if (s_lampWaiting.load() && now - lastLook >= LAMP_WAIT_POLL_MS) {
            lastLook = now;
            puckLampRecompute();
        }
        if (joining) {
            /* Blinks counted from the join, so the first one starts lit. */
            uint64_t since = now + LAMP_JOIN_MS - joinUntil;
            bool lit = since % LAMP_JOIN_BLINK_MS < LAMP_JOIN_ON_MS;
            int pct = s_lampPct.load();
            if (pct < LAMP_JOIN_MIN_PCT) pct = LAMP_JOIN_MIN_PCT;
            puckLampRender(grb, lit ? LAMP_COLOUR : LAMP_OFF, pct, 0xffffff, now);
        } else {
            puckLampRender(grb, mode, s_lampPct.load(), s_lampRgb.load(), now);
        }
        puckLampWrite(grb);
        /* A change of settings wakes the task at once in every case. */
        TickType_t nap = (joining || puckLampMoves(mode)) ? pdMS_TO_TICKS(LAMP_FRAME_MS)
                       : s_lampWaiting.load()             ? pdMS_TO_TICKS(LAMP_WAIT_POLL_MS)
                       : !hooked                          ? pdMS_TO_TICKS(LAMP_HOOK_RETRY_MS)
                                                          : portMAX_DELAY;
        ulTaskNotifyTake(pdTRUE, nap);
    }
}

/* =========================================================================
 * 4. Button
 *
 * The user button (SW3, GPIO 17, low when pressed, pulled up and debounced on
 * the board) works the lamp without a browser:
 *
 *   press         the next look: radio status, one colour, rainbow, colour
 *                 fade, breathing, and round again
 *   press twice   the next brightness step
 *   hold          lamp off; any press or hold switches it back on
 *
 * It only writes s.lamp.*; the lamp follows through the same storage
 * subscription the browser's Lamp pane goes through, and the choice persists
 * like any other setting.
 *
 * The pin interrupt is level-triggered, because a level is the only thing that
 * wakes light sleep. The handler masks it and wakes the task; the task follows
 * the press by polling, and arms the interrupt again only once the button is
 * up. The handler runs from the shared GPIO service, which iface-lora installs
 * with ESP_INTR_FLAG_IRAM: it may fire while the flash cache is off, so it
 * stays in RAM and uses the inline register call.
 * ========================================================================= */

#define BTN_POLL_MS     20      /* 2 RTOS ticks */
#define BTN_HOLD_MS     700     /* a press this long is a hold */
#define BTN_DOUBLE_MS   300     /* a second press this soon after the first makes a double */

static TaskHandle_t s_btnTask;

static void IRAM_ATTR puckButtonIsr(void*)
{
    gpio_ll_intr_disable(&GPIO, PUCK_BUTTON_PIN);
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_btnTask, &woken);
    if (woken) portYIELD_FROM_ISR();
}

static bool puckButtonDown(void)
{
    return gpio_get_level((gpio_num_t)PUCK_BUTTON_PIN) == 0;
}

/* With the lamp off, whatever the button does switches it back on. */
static bool puckButtonWakesLamp(void)
{
    if (storageGetInt("s.lamp.mode", LAMP_STATUS) != LAMP_OFF) return false;
    int last = storageGetInt("s.lamp.last", LAMP_STATUS);
    if (last <= LAMP_OFF || last >= LAMP_LOOKS) last = LAMP_STATUS;
    storageSet("s.lamp.mode", last);
    return true;
}

static void puckButtonPress(void)
{
    if (puckButtonWakesLamp()) return;
    int mode = storageGetInt("s.lamp.mode", LAMP_STATUS);
    int next = mode + 1;
    if (next <= LAMP_OFF || next >= LAMP_LOOKS) next = LAMP_STATUS;
    storageSet("s.lamp.mode", next);
}

static void puckButtonDouble(void)
{
    if (puckButtonWakesLamp()) return;
    static const int steps[] = { 12, 30, 60, 100 };
    int pct  = storageGetInt("s.lamp.brightness", 12);
    int next = steps[0];
    for (int s : steps) {
        if (s > pct) { next = s; break; }
    }
    storageSet("s.lamp.brightness", next);
}

static void puckButtonHold(void)
{
    if (puckButtonWakesLamp()) return;
    storageSet("s.lamp.last", storageGetInt("s.lamp.mode", LAMP_STATUS));
    storageSet("s.lamp.mode", LAMP_OFF);
}

static void puckButtonTask(void*)
{
    const TickType_t poll = pdMS_TO_TICKS(BTN_POLL_MS);
    s_btnTask = xTaskGetCurrentTaskHandle();

    gpio_config_t in = {};
    in.pin_bit_mask = 1ULL << PUCK_BUTTON_PIN;
    in.mode         = GPIO_MODE_INPUT;
    in.pull_up_en   = GPIO_PULLUP_ENABLE;       /* the board has its own 10K as well */
    in.pull_down_en = GPIO_PULLDOWN_DISABLE;
    in.intr_type    = GPIO_INTR_DISABLE;
    gpio_config(&in);

    /* gpio_isr_handler_add() leaves the pin's interrupt enabled; mask it again
     * before giving it a level to fire on. The loop below arms it. */
    bool armed = spiHelperEnsureGpioIsr(ESP_INTR_FLAG_IRAM) == ESP_OK
              && gpio_isr_handler_add((gpio_num_t)PUCK_BUTTON_PIN, puckButtonIsr, nullptr) == ESP_OK;
    if (armed) {
        gpio_intr_disable((gpio_num_t)PUCK_BUTTON_PIN);
        armed = pmGpioWakeEnable(PUCK_BUTTON_PIN, GPIO_INTR_LOW_LEVEL) == ESP_OK;
    }
    if (!armed) {
        /* No interrupt to wait on: leave the lamp to the browser. */
        gpio_isr_handler_remove((gpio_num_t)PUCK_BUTTON_PIN);
        s_btnTask = nullptr;
        vTaskDelete(nullptr);
        return;
    }

    for (;;) {
        /* Wait for the button to be up and steady, then for the next press. A
         * button held at power-up, or still held after a hold, waits here. */
        do {
            while (puckButtonDown()) vTaskDelay(poll);
            vTaskDelay(poll);
        } while (puckButtonDown());
        ulTaskNotifyTake(pdTRUE, 0);
        gpio_intr_enable((gpio_num_t)PUCK_BUTTON_PIN);
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        vTaskDelay(poll);
        if (!puckButtonDown()) continue;            /* a glitch, not a press */

        int held = BTN_POLL_MS;
        while (puckButtonDown() && held < BTN_HOLD_MS) {
            vTaskDelay(poll);
            held += BTN_POLL_MS;
        }
        if (held >= BTN_HOLD_MS) {
            puckButtonHold();                       /* acts while still held */
            continue;
        }

        bool again = false;
        for (int gap = 0; gap < BTN_DOUBLE_MS && !again; gap += BTN_POLL_MS) {
            vTaskDelay(poll);
            again = puckButtonDown();
        }
        if (again) puckButtonDouble();
        else       puckButtonPress();
    }
}

/* =========================================================================
 * 5. Service hooks — see newsheenpuck.h.
 * ========================================================================= */

void NewsheenPuckBoard::onStart() {
    puckLoraCsPark();

    /* A dim violet as soon as the firmware runs: a headless board with a lamp
     * on it should say it is alive without a cable. */
    if (puckLampOpen()) puckLampFill(10, 2, 16);
}

void NewsheenPuckBoard::onInit() {
    storageSet("sys.board", BOARD_NAME);

    /* Board defaults, each written once and the user's to change afterwards.
     *
     * Transmit power: with nothing stored, iface-lora takes the radio's
     * ceiling, 22 dBm. That is more than a lamp on a desk needs and above the
     * 14 dBm most of the European 868 MHz band allows, so a puck starts at
     * 14 dBm. Seeded here, long before the radio's first start reads it.
     *
     * Setup network: spangap-net switches the puck's own access point off
     * after 10 idle minutes. A room of people setting pucks up together sits
     * idle longer than that while somebody explains the next step, so a puck
     * allows 30. The net straddle may have seeded its 10 already, so this
     * replaces a 10 rather than filling a gap, and does it once (the marker),
     * so a person who picks 10 afterwards keeps it. Any other figure was
     * somebody's choice and is left alone. */
    storageDefault("s.lora.0.tx_power", PUCK_LORA_DEFAULT_DBM);

    /* Memory: 2 MB of PSRAM is less than Reticulous budgets for (see the
     * kconfig notes in straddle.yaml). Two figures the code defaults by
     * itself, so nothing is stored until this, and a person can still store
     * something else:
     *   - the packet hash list, which is always full: 300 entries of about
     *     150 bytes instead of the 1000 a board with PSRAM gets (a board
     *     without any gets 100);
     *   - the largest LXMF transfer accepted, kept under the 64 KB one
     *     message to the browser can carry on this board, so nothing arrives
     *     that the Messages window could not show. */
    storageDefault("s.rnsd.hashlist_max", PUCK_RNS_HASHLIST);
    storageDefault("s.lxmf.max_resource_size", PUCK_LXMF_MAX_BYTES);
    int seeded = storageGetInt("s.puck.defaults", 0);
    if (seeded < 1) {
        if (storageGetInt("s.net.wifi.ap.timeout", 10) == 10)
            storageSet("s.net.wifi.ap.timeout", PUCK_AP_IDLE_MIN);
    }
    if (seeded < 2) {
        /* The two lists that grow with every announce heard. On a public hub
         * they fill in hours, and at the upstream sizes they need more than
         * this board's 2 MB: measured 6 KB a minute, until the web page had
         * no memory left to load with. Only an untouched upstream value is
         * replaced. A fresh device gets the mailbox cap from the settings row
         * in straddle.yaml before lxmf starts; this covers a device updated
         * from an older image, where it applies from the next restart (lxmf
         * reads the cap once). The Nomad cap is read live. */
        if (storageGetInt("s.lxmf.max_announces", 2048) == 2048)
            storageSet("s.lxmf.max_announces", PUCK_LXMF_ANNOUNCES);
        if (storageGetInt("s.nomad.max_nodes", 256) == 256)
            storageSet("s.nomad.max_nodes", PUCK_NOMAD_NODES);
    }
    if (seeded < 2) storageSet("s.puck.defaults", 2);

    if (!s_lampChan) return;
    xTaskCreate(puckLampTask, "puck_lamp", 4096, nullptr, 2, &s_lampTask);

    /* Hosted on the storage task: app_main, which runs this, ends after boot
     * and would take an ordinary subscription with it. Subscribed before the
     * first read, so a state published in between is not missed. */
    storageSubscribeChanges("s.lamp",       [](const char*, const char*) { puckLampRecompute(); }, true);
    storageSubscribeChanges("lora.0.state", [](const char*, const char*) { puckLampRecompute(); }, true);
    storageSubscribeChanges("wifi.ap.up",   [](const char*, const char*) { puckLampRecompute(); }, true);
    storageSubscribeChanges("s.lora.0.enable", [](const char*, const char*) { puckLampRecompute(); }, true);
    puckLampRecompute();

    xTaskCreate(puckButtonTask, "puck_button", 4096, nullptr, 2, nullptr);
}
