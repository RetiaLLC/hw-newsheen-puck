# hw-newsheen-puck: Reticulous on the Retia Newsheen puck

Board support for running [Reticulous](https://github.com/reticulous) on the
**Retia Newsheen puck**, the driver board in the base of the cat lamp at
<https://www.catlamp.site>.

Reticulous is [Reticulum](https://reticulum.network) mesh firmware built on the
[Spangap](https://github.com/spangap) framework. With this board added, the
puck runs as a Reticulum node on its own: LoRa through the Wio-SX1262, Wi-Fi
with a web UI, and the lamp's eight LEDs showing the radio's state.

The puck is an **ESP32-S3-WROOM-1-N16R2** (16 MB flash, 2 MB quad PSRAM) with a
Seeed **Wio-SX1262** LoRa module and eight WS2812B LEDs that light the lamp.
The image needs the LoRa module fitted: see [Board identity](#board-identity).

## Flash a ready image

In Chrome or Edge on a computer, open <https://www.catlamp.site>, plug the puck
in over USB-C and pick **Reticulous** in the flasher.

Or download the `.factory.bin` from this repo's
[releases](https://github.com/RetiaLLC/hw-newsheen-puck/releases) and write it
with [esptool](https://github.com/espressif/esptool):

```sh
esptool --chip esp32s3 -p /dev/cu.usbmodemXXXX --after watchdog-reset write-flash --erase-all 0x0 reticulous-newsheen-puck.factory.bin
```

`--erase-all` clears what the last firmware left behind. Leave it out to keep
the node's identity and settings when you update.

## First run

A freshly flashed puck is not on the mesh yet. Everything it needs can be set
from its own web page, the same as on any other Reticulous board:

1. **Join the puck's Wi-Fi network.** It opens an open network named
   `reticulous_` plus four characters. A phone will say the network has no
   internet: stay connected.
2. **Open <https://192.168.1.1>.** Type the `https://` part. The certificate
   is self-signed, so expect a warning and accept it.
3. **Set an admin password** on the setup page. Reticulum stays held until one
   is set.
4. **Turn the radio on.** Settings, Interfaces, LoRa: switch on Enable LoRa and
   enter a frequency. There is no default; pick one that is legal where you
   are and matches your mesh. A setting applies when you leave its field.
5. **Create an identity** under Settings, LXMF Messages if you want a mailbox.
6. **Join Wi-Fi** (optional) under Settings, WiFi. The puck leaves its own
   network as soon as it has another one to join, so the page stops answering:
   join the same network and open the puck's new address. It takes a network
   name and a password; networks that need a username are not supported.

The puck's own network switches off after 10 minutes without use and returns
after a restart. Set Inactivity timeout to 0 on the WiFi page to keep it up.

The serial console (115200 baud; the console on catlamp.site works) does the
same job if you prefer it: `passwd`, then `lora 0 freq 914.875` and `lora up`,
and `net add <ssid> <pass>` for Wi-Fi. `lora` shows the radio's state.

The lamp follows along: violet while starting or held, amber when the radio is
waiting, green on the air, blue switched off, red on a fault. The Lamp pane in
the web UI changes what it shows.

Reticulum starts about 30 seconds after boot, and a new node takes a minute or
more to send its first announces.

## Build

Set up a workspace with the [spangap](https://github.com/spangap/spangap)
launcher, then build Reticulous with this board added. Spangap fetches this
repo and the others from GitHub.

```sh
spangap build reticulous/reticulous --with reticulous/netgraph --with reticulous/lxmproxy --with retiallc/hw-newsheen-puck
```

Then flash with `spangap flash`, as the spangap README describes.

Give the whole command line each time. On our first try a bare `spangap build`
dropped the board and built a generic image.

This is a board straddle: it decides nothing about what the device does. The
`reticulous/reticulous` buildable adds it and inherits the pin map.

## What is wired

| Part | Pins | State |
|---|---|---|
| LoRa SX1262 (Wio-SX1262) | NSS 10, SCK 13, MOSI 11, MISO 12, RST 9, BUSY 47, DIO1 21, RF switch RX-enable 14 | used (iface-lora) |
| Lamp, 8× WS2812B | data 16 | used: shows radio status, or one colour (Lamp settings) |
| Debug LED | 48 | not used |
| User button | 17 | not used |
| IR receiver | 4 | not used |
| J3 header | I2C SDA 35 / SCL 36, I2S WS 37 / SCK 38 / SD 39 | not used |

DIO2 drives the transmit side of the antenna switch and DIO3 supplies the 1.8 V
TCXO, as on every Wio-SX1262 board. The pin map comes from the board's KiCad
netlist (`esp32_base_puck_v2`).

## Board identity

`detect_hw()` answers `hw-newsheen-puck` when the chip has 16 MB of flash, 2 MB
of in-package PSRAM, and an SX1262 answers on the LoRa pins. Spangap halts an
image whose board check fails, so a puck with no radio, or a dead or bridged
one, stops at boot with `WRONG BOARD` on the serial console. If the radio is
fitted and the puck still stops there, run the soldering check at
<https://www.catlamp.site/vet/>.

## Tested

2026-12-18, two pucks on one desk at 914.875 MHz, SF7, 125 kHz, 2 dBm:

- Board check passes and the 2 MB PSRAM is found on both.
- The SX1262 comes up with its TCXO at 1.8 V, and transmit-done arrives on
  DIO1 in about 8 ms.
- Each puck received every frame the other sent (12 of 12 and 4 of 4, no CRC
  errors) at -41 to -49 dBm and 12 to 13 dB SNR.
- Each lists the other as a neighbour (`lora n`) and holds two paths to it
  (`rnpath`).
- `rnprobe <probe address> -t 90` from one puck to the other came back with a
  proof in 978 ms. The default 15 s timeout is too short for a first probe:
  the target takes longer than that to answer the path request.
- The lamp shows dim green with the radio on the air (seen on the first puck).

2026-12-22, three pucks, each erased, flashed and set up from the web page
alone:

- The setup page sets the admin password and the Interfaces pane brings the
  radio up; the console confirmed the frequency, power and state afterwards.
- Wi-Fi as a client: joined a WPA2 network, took an address by DHCP and served
  the web page there. A TCP peer added from the page came up over that link.
  When the network went away the puck opened its own again.
- An identity made in the web UI received a message from another puck over
  LoRa and answered it.

Not tested: range, open and enterprise Wi-Fi networks, and the Lamp pane in
the web UI.

## Hardware notes

- A puck whose lamp stays dark with this firmware has the level-shifter fault
  (U5 DIR strapped low). The fix is a solder bridge between U5 pins 5 and 6.
- The antenna pad takes a wire antenna. Fit one before transmitting.
- The N16R8 module listed as a BOM alternate has octal PSRAM and will not run
  this image.

## License

Apache-2.0, the same as Reticulous and Spangap. Copyright 2026 Retia LLC. See
[LICENSE](LICENSE).

A built image also contains Reticulous, Spangap and the libraries they vendor.
Each upstream repo lists its own notices in its `LICENSE.md`, and every release
here names the upstream commits its image was built from.
