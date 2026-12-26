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
from its own web page, the same as on any other Reticulous board. The
[quick start](docs/quick-start.md) walks through it step by step with
screenshots, from flashing to the first message. The short version:

1. **Join the puck's Wi-Fi network.** It opens an open network named
   `reticulous_` plus four characters. A phone will say the network has no
   internet: stay connected. The flasher on catlamp.site shows the name when
   it finishes. The four characters are the last four of the puck's hardware
   address (the `MAC:` line in the flasher's log), and the puck's lamp blinks
   white for three seconds when your device joins.
2. **Open <https://192.168.1.1>.** Type the `https://` part. The certificate
   is self-signed, so expect a warning and accept it (in Chrome: Advanced,
   then Proceed to 192.168.1.1). Switch a VPN off first: see
   [Phones and browsers](#phones-and-browsers).
3. **Set an admin password** on the setup page. Reticulum stays held until one
   is set.
4. **Turn the radio on.** Settings, Interfaces, LoRa: switch on Enable LoRa and
   enter a frequency. There is no default; pick one that is legal where you
   are and matches your mesh. A setting applies when you leave its field.
   Transmit power starts at 14 dBm on this board (the radio can do 22): raise
   Maximum TX power if your band allows more and you need the range.
5. **Create an identity** under Settings, LXMF Messages if you want a mailbox.
6. **Join Wi-Fi** (optional) under Settings, WiFi. The puck leaves its own
   network as soon as it has another one to join, so the page stops answering:
   join the same network and open the puck's new address. The router's list of
   connected devices has it, under the name `reticulous`, with a hardware
   address ending in the four characters of the puck's own network. It takes a
   network name and a password; networks that need a username are not
   supported.

The puck's own network switches off after 30 minutes without use and returns
after a restart (unplug the puck and plug it back in). Set Inactivity timeout
to 0 on the WiFi page to keep it up.

### Phones and browsers

Three things stop the page on a phone, and none of them is the puck:

- **A VPN.** It sends the request for `192.168.1.1` into its tunnel and the
  page never loads. On Android, "Block connections without VPN" has the same
  effect with the VPN disconnected. Switch both off for the setup.
- **A browser that blocks WebRTC.** The page gets everything it shows over a
  WebRTC data channel to the puck. A browser that refuses to open one loads the
  page empty, with "Spangap" in the corner. This image puts up a notice when it
  sees that. Vanadium on GrapheneOS does it by default: Settings, Privacy and
  security, WebRTC IP handling policy, Default. Privacy extensions can do the
  same in other browsers.
- **A second browser.** The puck serves one browser session at a time. A second
  one gets an empty page and a "Device busy" box with a Take over button. The
  box comes and goes while that browser retries, so close the page on the
  other device, or tap Take over when the box is up.

The serial console (115200 baud; the console on catlamp.site works) does the
same job if you prefer it: `passwd`, then `lora 0 freq 914.875` and `lora up`,
and `net add <ssid> <pass>` for Wi-Fi. `lora` shows the radio's state.

The lamp tells you which step a puck is on:

| Lamp | Means | Do this |
|---|---|---|
| Violet, breathing | No admin password yet, setup network is up | Join its network and open the page (steps 1 to 3) |
| Violet, steady | No admin password, and the setup network has switched off | Unplug the puck and plug it back in |
| Blue | Radio switched off | Enable LoRa (step 4) |
| Amber | Radio needs a frequency | Enter one (step 4) |
| Green | On the air | Nothing, it works |
| Red | Radio fault | Check the LoRa module's soldering |

That is the Radio status look, the default. Picking another look with the
button or the Lamp pane replaces it.

Whatever the lamp shows, it blinks white for three seconds when a phone or
laptop joins the puck's own Wi-Fi network. Every puck's setup network and
setup page look alike, so in a room full of pucks the blink is what tells you
which one you have joined. A lamp that is switched off stays off.

Reticulum starts about 30 seconds after boot, and a new node takes a minute or
more to send its first announces.

## The lamp and its button

The lamp has five looks: radio status (the default), one colour, rainbow,
colour fade and breathing. The button on the puck works it:

| Button | Does |
|---|---|
| Press | The next look |
| Press twice | The next brightness step: 12, 30, 60, 100 % |
| Hold | Lamp off. Any press or hold switches it back on. |

The Lamp pane in the web UI has the same choices, a brightness slider and the
colour that One colour and Breathing use. From the console:
`set s.lamp.mode=3` (0 off, 1 radio status, 2 one colour, 3 rainbow, 4 colour
fade, 5 breathing), `set s.lamp.brightness=40`, `set s.lamp.color=ff7000`.

This is not WLED. Flashing Reticulous replaces WLEDkitty, so the WLED effects,
its app and the IR remote are gone until you flash WLEDkitty again.

## Build

Set up a workspace with the [spangap](https://github.com/spangap/spangap)
launcher, then build Reticulous with this board added. Spangap fetches this
repo and the others from GitHub.

```sh
spangap build reticulous/reticulous --with reticulous/lxmproxy --with retiallc/hw-newsheen-puck \
    -x reticulous/partyline -x reticulous/lxst -x spangap/audio -x spangap/sshd
```

The `-x` flags leave out the voice features (Phone, Partyline and their
codecs) and the SSH server, and NetGraph is not added. The puck has 2 MB of
PSRAM and no microphone or speaker; with everything in, one open browser
session used all of the free memory and the page loaded half empty. See
"Sized for 2 MB" in `straddle.yaml` for the rest of the sizing, and the
Sheen memory pane (Settings, System) for the one limit that is a setting: the
number of mailboxes the On the Mesh list remembers, 256 here against 2048
upstream.

The straddle has a small browser half (`browser/src/modules/puck.ts`). It
keeps the phone layout's windows clear of the icon bar, which otherwise covers
the box a message is typed in, and it puts up the notice for browsers that
block WebRTC.

The `patches` folder holds fixes to upstream code that this image needs until
upstream has them. Each file says what it fixes. There are two today:

- `spangap-core-storage-dump-stack.patch`: without it every page load costs
  16 KB of memory that never comes back, which at that rate leaves room for a
  few dozen loads between restarts.
- `spangap-web-handler-body-count.patch` (since v0.2.2): without it the web
  server refuses the request that follows a login or password request whose
  body arrived after its headers. Safari sends them that way, so on an iPhone
  or iPad the first-run password step failed more often than it worked.

Apply them in the workspace once the first build has fetched the sources, then
build again:

```sh
git -C spangap-core apply ../hw-newsheen-puck/patches/spangap-core-storage-dump-stack.patch
git -C spangap-web apply ../hw-newsheen-puck/patches/spangap-web-handler-body-count.patch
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
| Lamp, 8× WS2812B | data 16 | used: radio status, one colour, or a moving look |
| User button | 17 | used: steps the lamp's look and brightness, switches it off |
| Debug LED | 48 | not used |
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
- The Lamp pane lists the looks and stores the choice.

2026-12-22, the class build (lamp states, 2 MB sizing, phone layout fix, the
storage patch), on the same three pucks, one erased and two updated in place
from older images:

- First run on an erased puck: lamp breathing violet, password set from the
  setup page, blue, LoRa enabled (amber), frequency entered (green). The
  password step was also done from a real Android phone.
- With no password set and the setup network timed out (forced by shortening
  the timer), the lamp went steady violet and the network was gone from scans.
  A restart brought it back in 11 seconds.
- Updating in place kept the password, the radio settings and the identities,
  and applied the new defaults.
- Messages typed in the web UI at phone size were delivered over LoRa in both
  directions between two pucks.
- The page loaded complete in Chromium and in Firefox 153, on the puck's own
  network and in client mode. A second browser gets "Device busy", and Take
  over moves the session.
- Ten page loads in a row left free PSRAM where it started (929 KB). Without
  the storage patch each load cost about 17 KB.
- With a public hub connected over Wi-Fi the page loaded complete on five
  loads in a row and stayed in sync for 20 minutes; free PSRAM never went
  below 344 KB. The same puck on v0.1.0 had 4 bytes left and loaded half
  empty every time.

2026-12-23, v0.2.1 (the white blink when a device joins), on two of the
pucks, one erased and one updated in place from v0.2.0:

- Joining the puck's network from the bench's test radio made `lamp.now` read
  white blinking for about three seconds and then the look from before it:
  breathing violet, blue, green and Rainbow. 11 of 11 joins, six of them in a
  row. The same join on v0.2.0 changed nothing.
- With the lamp switched off it stayed off through a join.
- The blink was seen by eye on the erased puck.
- Updating in place kept the password and the radio settings. LoRa packets
  went both ways with a puck still on v0.2.0, and the page loaded complete
  twice.

2026-12-25, v0.2.2 (the web server fix for Safari), on one puck, with Safari
18.6 on an iPad (iPadOS 18.6) driven from a Mac through Safari's WebDriver and
Chromium 156 on the bench:

- On v0.2.1 in Safari, 9 of 27 plain requests in a row came back 405 with an
  empty body, each one right after a login-type request, and the first press
  of Set Password on an erased puck showed "Connection error" 2 times of 3.
- On v0.2.2 in Safari, 36 of 36 of the same requests were answered, and the
  first run on an erased puck went straight through: password, LoRa on at
  914.875 MHz and 2 dBm (lamp green), an identity, the Messages screen. Logging
  in again after dropping the session worked.
- On v0.2.2 in Chromium, 27 of 27 requests were answered, a wrong password was
  refused and the right one let in, and a first run on an erased puck went
  through end to end.
- Updating in place from v0.2.1 kept the password, the radio settings and the
  identity (same address before and after), and the old password logged in.
- A frequency typed into the page 8 s (Safari) and 12 s (Chromium) after the
  password was kept.

On the iPad the boxes were filled and the buttons pressed from page script:
taps and keys made by the driver did not land. So finger taps, the on-screen
keyboard and Safari's certificate warning (which the driver skips) are not
covered by that run.

Not tested: an iPhone-size screen in Safari, Safari on a Mac, a message
between two pucks on v0.2.2, range, enterprise Wi-Fi networks, an open Wi-Fi
network added from the web page (one added from the console joined), a run
longer than an hour on a public hub, the blink with a phone as the joining
device, and the lamp looks and button by eye (the white blink was seen by
eye).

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
