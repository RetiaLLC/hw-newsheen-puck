/**
 * detect.cpp — is the hardware under this firmware a Retia Newsheen puck?
 *
 * The board's one self-assertion. The puck has no always-fitted I2C part to
 * anchor on, so the module and the radio are the anchor: a 16 MB / 2 MB-PSRAM
 * ESP32-S3 with an SX1262 answering on the puck's LoRa pins.
 *
 * See hw-lilygo-tdeck/esp-idf/src/detect.cpp for the contract both callers hold
 * it to, and detect_probe.h for the helpers.
 *
 * Passive throughout — no rail to drive, nothing but bus reads.
 */
#include "detect_probe.h"
#include "newsheenpuck.h"

/* LoRa pins (straddle.yaml's CONFIG_LORA0_*, written out: those symbols only
 * exist when iface-lora is staged, and this must probe without it). */
#define DETECT_LORA_SCK   13
#define DETECT_LORA_MOSI  11
#define DETECT_LORA_MISO  12
#define DETECT_LORA_CS    10
#define DETECT_LORA_RST    9
#define DETECT_LORA_BUSY  47

extern "C" const char* detect_hw(void)
{
    /* ESP32-S3-WROOM-1-N16R2: 16 MB flash rules out the 4 and 8 MB boards
     * before a pin is touched, and 2 MB of in-package PSRAM rules out the
     * octal N16R8, which this quad-PSRAM image cannot run on. */
    if (!detect_flash_mb(16)) return NULL;
    if (!detect_psram_mb(2)) {
        detect_dbg("not the 2 MB PSRAM module — not a Newsheen puck this image runs on");
        return NULL;
    }

    if (!detect_radio_is(DETECT_LORA_SCK, DETECT_LORA_MOSI, DETECT_LORA_MISO,
                         DETECT_LORA_CS, DETECT_LORA_RST, DETECT_LORA_BUSY, "sx1262")) {
        detect_dbg("no SX1262 on the puck's LoRa pins");
        return NULL;
    }

    detect_found("hw_newsheen_puck");
    return "hw-newsheen-puck";
}
