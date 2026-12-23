/**
 * newsheenpuck.h — Retia Newsheen puck board support for reticulous.
 *
 * The puck is the driver board in the base of the Newsheen cat lamp: an
 * ESP32-S3-WROOM-1-N16R2 (16 MB flash, 2 MB quad PSRAM), one Seeed Wio-SX1262
 * LoRa module on its own SPI bus, and eight WS2812B LEDs that light the lamp.
 * See newsheenpuck.cpp for the implementation.
 *
 * What this module provides:
 *   - NewsheenPuckBoard::onStart(): LoRa CS park, lamp on.
 *   - NewsheenPuckBoard::onInit(): names the board in storage (sys.board),
 *     starts the lamp following its settings (s.lamp.*) and the radio state,
 *     and starts the button that steps through the lamp's looks.
 *   - puckLampFill(): set all eight lamp LEDs to one colour.
 *
 * The SX1262's pins are NOT wired here: they belong to iface-lora's
 * CONFIG_LORA* knobs, set as board VALUES in straddle.yaml's `kconfig:` block.
 */
#pragma once

#include <stdint.h>

#include "sdkconfig.h"
#include "service.h"

#define BOARD_NAME              "Retia Newsheen puck"

/* Lamp: eight WS2812B in a chain on GPIO 16, through the U5 level shifter. */
#define PUCK_LAMP_PIN           16
#define PUCK_LAMP_COUNT         8

/* User button SW3: low when pressed, 10K pull-up and debounce on the board. */
#define PUCK_BUTTON_PIN         17

/* Board defaults seeded on a fresh device (newsheenpuck.cpp, onInit). */
#define PUCK_LORA_DEFAULT_DBM   14      /* transmit power until the user sets one */
#define PUCK_AP_IDLE_MIN        30      /* idle minutes before the setup network switches off */
#define PUCK_RNS_HASHLIST       300     /* packet hashes remembered (about 150 B each) */
#define PUCK_LXMF_MAX_BYTES     49152   /* largest LXMF transfer accepted */
#define PUCK_LXMF_ANNOUNCES      256     /* mailboxes kept in the On the Mesh list (upstream 2048, about 0.8 KB each) */
#define PUCK_NOMAD_NODES         64     /* Nomad nodes remembered (upstream 256) */

/* Present on the board, not used by this straddle (for reference):
 *   debug LED 48 (active high) · BOOT 0
 *   IR receiver out 4 · J3 header: I2C SDA 35 / SCL 36, I2S WS 37 / SCK 38 / SD 39
 *   buzzer net 15 (no part fitted) · battery pads 1 / 2 (test points only) */

/** Set every lamp LED to one colour (0-255 per channel). Safe to call from any
 *  task once NewsheenPuckBoard::onStart() has run; returns false if the LED
 *  driver could not be started. */
bool puckLampFill(uint8_t r, uint8_t g, uint8_t b);

/**
 * Board bring-up, as a registered Service. onStart is the always-on hardware
 * bring-up, in the start band before spangapInit(): it parks the LoRa radio's
 * CS line HIGH so the SX1262 doesn't drive MISO before the LoRa interface
 * claims it, and lights the lamp dimly so a powered, running puck is visible
 * without a serial cable. onInit runs once the ecosystem is up, hands the
 * lamp to its settings and starts the button.
 */
class NewsheenPuckBoard : public Service {
public:
    void onStart() override;
    void onInit() override;
};
