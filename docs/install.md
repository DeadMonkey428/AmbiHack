# Installing AmbiHack in the sync box

This guide replaces the box's Tuya Wi-Fi module (CBU) with an ESP32-S3 board running AmbiHack. You need to be
comfortable with SMD soldering. Background and evidence for every pin: [findings.md](findings.md).

## You need
- An ESP32-S3 board (any devkit or mini board). An ESP32-C3 works too, but the one tested here had a faulty radio.
  Used here for both boxes: an ESP32-S3 SuperMini (chip marked FH4R2: 4 MB flash, 2 MB PSRAM). All pins needed are on its
  edge: 4 to 7 (and 1 for the microphone) on one side, 10, GND and 3V3 on the other.

  <img src="esp32-s3-supermini.png" width="320" alt="ESP32-S3 SuperMini board with its pin labels">

- Thin wire (enamelled or 30 AWG), flux, a fine soldering tip, hot air or a desoldering method for the CBU module.
- Kapton tape for strain relief, a USB cable, a small heatsink or fan for tests with the case open.

## Safety rules
Read these first. Breaking the first one killed the original module during this project.

1. **Never power one side while the other is off and they are wired together.** A powered GPIO back-feeds an
   unpowered chip through its pins; on power-up the chip can latch up (internal short, gets hot, may die).
   That is what happened to the stock BK7231N: a USB-UART adapter stayed powered on its UART pins while the box was
   switched off and on.
   - Power up: ESP32 on USB first, then the box right after. A short gap cannot be avoided; keep it to seconds.
   - Power down: box first, then unplug the ESP32.
   - Never unplug or replug the ESP32 while the box is on and wired.
   - A serial adapter on the box's UART pads is the other way round, because its TX line idles high and feeds the box:
     box on first, then the adapter. Adapter off USB first, then the box off. To record a boot log, connect only the
     adapter's RX and GND; then the box can be power-cycled.
2. **Do not connect pad 14 (3.3 V) while the ESP32 is on USB.** Two supplies would fight. Pad 14 goes to the pin
   marked 3V3, not to 5V.
3. **The HDMI chip (GSV2002) uses the lid as its heatsink** (thermal pad in the lid). With the case open it gets hot:
   cool it during tests, keep tests short, and refit the lid when done.
4. **Back up the original firmware before removing the module** if you may ever want it back (see the flashing notes
   in findings.md). The backup contains the device's Tuya keys: keep it private.

## 1. Flash the ESP32 first
Flash before wiring, with only USB connected:

```sh
pio run -d fw/c3 -e s3 -t upload --upload-port COMx
```

If the board does not start after flashing (no serial output; `esptool chip-id` with `--before no_reset` says
"Staying in bootloader"), replug USB. Only do that while the board is not wired to a powered box.

## 2. Remove the CBU module and wire the ESP32
CBU pinout, module seen from the top, antenna up:

```
              +-------- antenna --------+
   P14  1  o--|                          |--o  21  P15
   P16  2  o--|                          |--o  20  P17
   P20  3  o--|                          |--o  19  P9
   P22  4  o--|          CBU             |--o  18  CEN
   P23  5  o--|                          |--o  17  P28
   P1   6  o--|                          |--o  16  RX1
   P0   7  o--|                          |--o  15  TX1
              +--+----+----+----+----+----+----+--+
                 8    9   10   11   12   13   14
                P8   P7   P6  P26  P24  GND  3V3
```

![Wiring: CBU pads to ESP32-S3 GPIOs](wiring.svg)

Solder these six wires from the CBU pads on the box to the ESP32:

| CBU pad | Signal | ESP32 GPIO |
|---|---|---|
| 1 | SPI clock from the box's ESP32 | 6 |
| 2 | SPI data | 7 |
| 21 | SPI chip select | 10 |
| 7 | strip data (into the NOR gate) | 5 |
| 8 | strip enable, LOW = on | 4 |
| 13 | ground | GND |

Optional: pad 5 (the box's microphone, analog) to GPIO 1, an ADC pin on the S3 and the C3. The firmware does not read
it yet, and the wire is untested; it only saves opening the box again if a music mode is added.

Leave everything else open: pad 20 (MISO) is not needed, 15/16/18 are the old module's UART and reset,
and pad 14 (3.3 V) stays off while you power the ESP32 from USB.

**Torn pad 8:** the pads lift easily. On board A4E32MGS02KR the pad 8 trace runs past 6R19 to a via right of
capacitor 2C24; scrape the via clean, add flux and solder the GPIO4 wire there. Fix every wire with Kapton
before soldering so nothing pulls on the pads.

## 3. First test
1. ESP32 on USB, then the box on (with cooling).
2. Open a serial monitor at 115200 baud. Every 5 s a status line shows `frames ok ...`; it counts up about 10 per
   second with a picture and about 1 per second without HDMI.
3. Type `fill FF0000`: the strip turns red. Try `fill 00FF00` (green) and `fill 0000FF` (blue), then `fill off`.
   - Strip stays dark: check pad 7 and pad 8. `en 1` sets the enable pin HIGH in case your board is wired the other way.
   - Wrong colours: change the colour order of the section on the web page.
   - One piece darker or brighter than the rest (another strip soldered on): change the brightness of its section.
4. Show [tools/testbild.html](../tools/testbild.html) full screen on the HDMI source: red top left, green top right,
   blue bottom left, white bottom right. The strip should show the same colours in the same places.

## 4. Set up
1. Join the Wi-Fi `AmbiHack-XXXX`. The settings page opens by itself (captive portal); otherwise open
   `http://192.168.4.1`.
2. Under *Device, Wi-Fi* enter your home network. The box restarts and is then at `http://ambihack-xxxx.local`
   (xxxx = the four characters of the setup Wi-Fi name, e.g. `AmbiHack-1A2B` becomes `ambihack-1a2b.local`).
   If it does not connect, the serial log shows the reason, e.g. `wifi: not connected, reason 2, -63 dBm`.
3. Set a password under *Device, Password* (user `ambihack`). It protects the page, firmware updates and the setup Wi-Fi.
   Forgot it: serial command `pw off`.
4. Describe your strip under *Strip*: one section per piece, in the order the data runs from the box. Use
   *Show section ends* (first pixel green, last red) and tap pixels in the preview to check. Press *Save*.
5. *Sample depth* 1 skips the outermost picture cells: the box's ESP32 sends junk in the right column and a dim left
   one.

Extending the strip or appending another one: it runs from the box's power supply, so it needs the same voltage,
and the supply must deliver the extra current. All strips in the chain share one data line and one timing
(WS2811 and WS2812B both work with the stock timing).

## 5. Home Assistant
The box joins Home Assistant over MQTT discovery and appears as the device *AmbiHack* (light with brightness and
effects, sensors for picture, frame rate and Wi-Fi). Enter the broker under *Device, Home Assistant*.

With the Mosquitto add-on, prefer a login from the add-on's own *logins* list over a Home Assistant user: the add-on
checks Home Assistant users through the Supervisor, and right after a Home Assistant restart that check can fail.
The MQTT integration then stops and asks for re-authentication.

## 6. Permanent install
The first box has run this way since 2026-12-14: the ESP32 is powered from pad 14 (3.3 V from the box), all wires
soldered, the ESP32 inside the case and the lid back on (it is the GSV2002's heatsink). Do the first test over USB,
then unplug everything and solder pad 14 last.
- **Never plug USB into the ESP32 while it hangs on pad 14** (rule 2): update the firmware over the web page
  (*Firmware update*) instead. For USB, unsolder pad 14 first.
- Not verified yet: whether the box's 3.3 V regulator copes with the extra ~100 to 300 mA Wi-Fi peaks. Signs that
  it does not: random restarts or Wi-Fi drops, mostly at full brightness. Then give the ESP32 its own 3.3 V regulator
  from the 5 V input.

## Going back
The stock firmware ran on the removed CBU. To restore it, fit a new CBU module and flash the backup (safety rule 4).
