# AmbiHack

> Two boxes are converted and in use, one of them at a 75" TV: HDMI sync, custom strip layouts, Home Assistant and
> updates over Wi-Fi work. Not checked yet: black-bar detection with real films, and whether the box's 3.3 V supply copes
> with the ESP32 long term.

Local, cloud-free firmware for the **Eurodomest / LSC "Smart HDMI Sync Box"** (Action 6204000100, 65" RGBIC set,
board A4E32MGS02KR). The stock box only works through the Tuya app, and its LED layout is fixed for 65" TVs.
AmbiHack replaces the box's Tuya Wi-Fi module with an ESP32 so that:

- the strip works without Tuya, an account or the cloud: everything runs on the local network;
- the LED layout can be set for any TV size (43", 75", ...) on a web page;
- the box is an ambilight: HDMI sync, plus a fixed colour and a running dot from Home Assistant. The stock app's
  other modes are left out (see [Not included](#not-included)).

## How the box works

| Part | Role |
|---|---|
| GSV2002 | HDMI receiver/passthrough |
| ESP32-D0WD (stays stock) | samples the picture and sends a 16 x 16 RGB thumbnail over SPI, about 10 frames/s |
| Tuya CBU module (BK7231N) | Wi-Fi + cloud; turns the thumbnail into strip colours. **This is what AmbiHack replaces.** |
| Strip | WS2811, 28 ICs of 3 LEDs (84 LEDs), byte order B R G, driven through an inverting NOR gate |

The full reverse-engineering notes are in [docs/findings.md](docs/findings.md): pin map, SPI frame format and WS2811 timing.
Step-by-step installation, safety rules and setup: [docs/install.md](docs/install.md).

## Hardware

Remove the CBU module and solder an ESP32-S3 (or C3) board to its pads:

| CBU pad | Signal | ESP32 GPIO |
|---|---|---|
| 1 | SPI SCLK (from box ESP32) | 6 |
| 2 | SPI MOSI | 7 |
| 21 | SPI CS | 10 |
| 7 | strip data (into the NOR gate) | 5 |
| 8 | strip enable, LOW = on | 4 |
| 13 | ground | GND |
| 5 | microphone, optional: the firmware does not read it yet | 1 |

MISO (pad 20) is not needed. Pad 14 is 3.3 V from the box: the converted box runs the ESP32 from it. During
bench work, use USB instead (see the safety rules).

**Safety:**
- Never have one side powered while the other is off and they are wired together. The GPIOs would back-feed the
  unpowered side. Power up the ESP32 (USB) first, then the box right after. Power down the box first, then unplug the
  ESP32. For a serial adapter on the box's UART pads the order is the other way round, see
  [docs/install.md](docs/install.md#safety-rules).
- Do not connect pad 14 (3.3 V) while the ESP32 is on USB. Once the ESP32 runs from pad 14, update it over
  Wi-Fi only (see *Build and flash*).
- The GSV2002 HDMI chip uses the lid (with its thermal pad) as its heatsink. With the case open it gets hot, so cool it
  during tests and refit the lid afterwards.
- Back up the original BK7231N firmware before you remove the module. The backup contains the device's Tuya keys:
  keep it private.

Note: the ESP32-C3 board tested here could receive Wi-Fi but its access point was never visible
(a faulty board). The ESP32-S3 works.

## Build and flash

The firmware is a [PlatformIO](https://platformio.org/) project using the pioarduino platform (Arduino-ESP32 3.x).

```sh
pio run -d fw/c3 -e s3 -t upload --upload-port COMx    # ESP32-S3
pio run -d fw/c3 -e c3 -t upload --upload-port COMx    # ESP32-C3
```

If the build stops with "Failed to install Python dependencies" on Windows, start PlatformIO through Python instead:
`%USERPROFILE%\.platformio\penv\Scripts\python.exe -m platformio run -d fw/c3 -e s3`. The platform tries to replace
`pio.exe`, which probably fails while that file is running.

Once the box is installed, update over Wi-Fi: build with `pio run -d fw/c3 -e s3`, then upload
`fw/c3/.pio/build/s3/firmware.bin` under *Firmware update* on the web page, or:

```sh
curl -F "firmware=@fw/c3/.pio/build/s3/firmware.bin" http://<box-ip>/update   # add -u ambihack:<password> if set
```

Host tests for the LED-mapping and Home Assistant code (needs Docker):

```sh
sh fw/test.sh
```

## Setup

1. On first start, or when it cannot join a network, the ESP32 opens an access point `AmbiHack-XXXX`.
   It is open until you set a password (see below). If your Wi-Fi is only missing for a while (power cut, router
   still starting), the box keeps trying it every 30 s and the access point goes away once it is connected.
2. Connect to it, open `http://192.168.4.1`, and enter your Wi-Fi.
3. After the restart, open `http://ambihack-xxxx.local` (xxxx as in the setup Wi-Fi name `AmbiHack-XXXX`, lowercase)
   or the IP address your router gave the device (look it up in the router's DHCP list if mDNS does not work on your
   network). Reserve that address in the router.
4. Set a password: on the home network anyone can otherwise change the settings or upload firmware.

The web page has:
- **Live preview:** the picture from the box with every strip pixel drawn around it in its current colour.
  Click a pixel to light it on the strip.
- **Strip sections:** the strip is a chain of sections, in order from the data input. Each section has a pixel count,
  a screen side (or "dark" for a piece that stays off), where it starts and ends on that side in %, and its colour
  order. This covers extended strips, a different strip appended, any start point and either direction.
  Up to 12 sections and 300 pixels.
- **Depth:** how many cells in from the screen edge to sample. The default is 1, because the box sends
  junk in the rightmost column and a dim leftmost one.
- **Output:** brightness, smoothing, and the timeout after which the strip turns dark without a signal. With the TV
  off the box still sends all-black frames; the strip treats those as no picture and turns dark at once.
- **Brightness per section:** 0 to 200 %, to even out strips that differ. Above 100 % lifts dark and medium colours;
  full white cannot get brighter.
- **Gamma and white balance:** gamma (default 2.2, 1.0 = off) keeps dark scenes dark and colours saturated; the
  red/green/blue sliders match the strip's white to the TV (run *Fill* in white next to a white picture).
- **Black bars:** with *Skip black bars* on (default), bars of 21:9 films and 4:3 shows are detected after about
  2 s and the strip shows the picture next to them instead of black.
- **Wi-Fi:** power saving on/off (default off) and transmit power. *Automatic* starts at 8.5 dBm and goes up to
  15 dBm if the board cannot connect; the page shows the signal strength and the power in use.
- **LED type:** WS2811 (box strip, 308/923 ns), WS2812B or custom timing. One data line, so one timing for the whole chain.
- **Test patterns:** fill colour, running dot, section ends (first pixel green, last red). They stop after 15 s.
- **Backup:** export and import the settings as a JSON file.
- **Password:** protects the page (user `ambihack`) and the setup access point. Serial `pw off` removes it.
- **Home Assistant:** MQTT broker settings (see below).
- **Firmware update** (OTA).

Changes apply at once; **Save** keeps them after a restart.

### Home Assistant

The box joins Home Assistant over MQTT with discovery, so it appears by itself as the device **AmbiHack**:

- **Light:** on = HDMI sync, off = dark, brightness. Effects: *HDMI sync*, *Solid colour* (picking a colour switches to it),
  *Running dot*.
- **Sensors:** HDMI picture (on/off), frame rate, Wi-Fi signal.

Setup: put the box on your home Wi-Fi, then enter the broker under *Device, Home Assistant* on the web page. For the
Mosquitto add-on: host = the Home Assistant IP address (without `:port`), port 1883, and a login from the add-on's
*Logins* list (restart the add-on after adding it). A Home Assistant user also works, but can be refused right after
a Home Assistant restart (see [docs/install.md](docs/install.md)).

Inside the closed case the Wi-Fi signal is weak (about -90 dBm here, the lid shields the antenna). Picture sync does
not need Wi-Fi; Home Assistant may drop out now and then. Watch the *Wi-Fi signal* sensor.

An appended strip runs from the box's power supply: it needs the same voltage, and the supply must deliver the extra current.

### Serial commands (115200 baud)

| Command | Does |
|---|---|
| `dump` | prints the last frame as a 16 x 16 grid |
| `fill RRGGBB` / `fill off` | sets the whole strip to one colour for an hour, for wiring checks |
| `pw off` | removes the page and access-point password |
| `en 0` / `en 1` | sets the strip-enable pin LOW or HIGH |
| `scan` | lists the Wi-Fi networks the board can hear |

A status line is printed every 5 s.

The quadrant test picture [tools/testbild.html](tools/testbild.html) (red / green / blue / white) shows full screen
in any browser. Use it to check that colours land in the right place.

## Not included

The stock Tuya app had two more modes. AmbiHack leaves them out for now:

- **Music mode:** the box has a microphone; the strip reacts to sound in the room, without a picture. The microphone
  sits on CBU pad 5 (P23, analog input). Adding the mode takes the optional wire from pad 5 to GPIO 1 (see the
  wiring diagram) and a sound-to-colour effect in the firmware. Music-reactive light through Home Assistant or WLED
  may be the simpler route.
- **Scenes:** preset effects such as rainbow, breathing or colour fades. AmbiHack has *Solid colour* and *Running dot*
  as Home Assistant effects; more effects are software only and would show up in the effect list.

## Repository layout

| Path | What |
|---|---|
| `fw/c3/` | ESP32 firmware (PlatformIO; environments `c3` and `s3`) |
| `fw/src/hdmisync_map.*` | frame-to-LED mapping library (sections, black bars, smoothing), host-tested |
| `fw/src/ha_light.*` | parser for Home Assistant light commands, host-tested |
| `fw/tests/`, `fw/test.sh` | host tests |
| `fw/src/drv_hdmisync.c`, `fw/openbeken.patch`, `fw/build.sh` | earlier approach: an OpenBeken driver for the original BK7231N, superseded by the ESP32 replacement |
| `docs/install.md` | step-by-step installation, safety rules, setup |
| `docs/findings.md` | hardware and firmware reverse-engineering notes |
| `docs/todo.md` | next steps |
| `docs/superpowers/` | design and plan documents, kept as history |
| `dumps/box2_esp32_4MB.bin` | flash dump of the box's own ESP32 (the vendor's firmware) |
| `tools/` | test picture, BK disassembler helper, USB-UART bridge for flashing, loopback test |

## License

[MIT](LICENSE) for this project's own code and documents. It does not cover `dumps/` (the vendor's firmware), the board
photo in `docs/` and the OpenBeken code quoted in `fw/openbeken.patch`.
