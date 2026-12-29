# HDMI sync on OpenBeken: design

> **History.** This OpenBeken approach was dropped: the box's BK7231N died and an ESP32-S3 replaced it. Current state:
> [README](../../../README.md) and [install guide](../../install.md).

Date: 2026-12-13. Hardware facts and reverse-engineering notes: [docs/findings.md](../../findings.md).

## Intent
The Eurodomest / LSC Smart HDMI Sync Box (Action 6204000100) only fits 55–65" TVs: the LED layout (28 segments, 0/7/14/7 bottom/left/top/right)
is fixed in the Tuya firmware of its BK7231N. The owner wants to:
1. use the same box on a 43" and a 75" TV (shorter / longer strip), with the colours landing in the right place,
2. get rid of the Tuya cloud and app ("weg vom Tuya-Zwang"), with local control instead.

## Goals
- The box keeps working stand-alone as an HDMI ambilight: HDMI in, colours on the strip, no PC, no TV app, no cloud.
- LED layout configurable on the device: LED segments per side, start corner, direction, plus a gap at the bottom.
  One layout per TV, switched by one command.
- Local control only: OpenBeken web UI, commands, MQTT / Home Assistant (whatever OpenBeken already offers).
- The original firmware stays restorable from `dumps/bk7231n_dump1.bin`.

## Non-goals (v1)
- Music mode (the BK has a microphone input in the stock firmware), scenes, effects beyond what OpenBeken has.
- Lamp mode (static colour from Home Assistant). Owner: sync mode is enough for now. Home Assistant / MQTT only switches the sync on and off.
- Remote control: there is none. The only user control on the case is on/off (Phase 0 checks whether that is a hard power switch
  or a button on a GPIO; if it is a GPIO, map it to sync on/off).
- Changing the ESP32 firmware or the auth chip. They stay stock.
- Re-implementing settings the stock BK firmware may send back to the ESP32 (cropping, frame ratio) unless the ESP32 stops sending without them.

## Anti-goals
- Anything that needs a cloud account, the LSC/Tuya app, or a network connection for the ambilight itself to work.
- Bricking the box: every flash step must have the backup and a tested way back.

## Constraints
- BK7231N on a Tuya CBU module; the ESP32 is SPI master (MOSI ESP GPIO27, SCLK GPIO4, CS GPIO5, 1 MHz), the BK is SPI slave.
- Strip: WS2811 (one IC per 3 LEDs), data on BK P0 (inverted via a NOR gate), P8 = strip power/enable.
  The existing OpenBeken driver "WS2811BB" (bit-banged, ITCM send loop, max 450 bytes / 150 pixels per frame) drives exactly this.
- Flashing over UART1 (`tuya_tx/tuya_rx`) with the Blue Pill bridge (`tools/usb-uart-bridge`, fixed 115200), reset via the lower button (CEN).
- Build on Windows with Docker Desktop (OpenBeken's Linux build).

## Approaches considered
1. **OpenBeken + WS2811BB + new HDMI-sync driver (chosen).** BK runs OpenBeken; a new driver receives the ESP32's frames over SPI
   and maps them to a configurable LED layout. Keeps the box stand-alone, removes Tuya, any TV size. Cost: real firmware work,
   and the SPI frame format must be confirmed on the device.
2. OpenBeken + Hyperion (NassimDIB/hdmi-sync-box-ambilight). No new code, but the box's HDMI processing goes unused and every TV
   needs an external capture source (PicCap on LG, or a grabber + Hyperion server). Rejected: not stand-alone.
3. Patch the layout bytes in the stock Tuya firmware. Fastest, but keeps Tuya. Rejected by the owner's goal.

## What we know about the SPI frames (to be confirmed)
From the stock firmware: frames of **768 bytes**, handed to the lighting code as a `16 x 16 x 3` grid, so most likely a 16 x 16 RGB
thumbnail of the picture. The stock code picks edge rows/columns from it (`strip_top/btm/left/right_index`).
Unknown: cell order (row- or column-major), colour order, whether the ESP32 expects MISO replies (stock BK preloads 18 bytes of 0xA5).

## Design
### Phase 0: confirm the frame format on the device (before writing the mapping)
- First check (builder's call): the stock BK firmware may drive pins other than P0/P8/SPI/UART1 (e.g. an enable for the ESP32).
  Before the first flash, list the GPIOs the stock app configures (from the dump) and, after flashing, confirm on `esp_tx` that the
  ESP32 still boots and logs "authority checked ok". If it does not, restore that pin's state in OpenBeken first.
- Decision point: if the frames turn out to be ready-made edge colours rather than a 16 x 16 thumbnail, the mapping in Phase 1 works on those instead.
- Phase 0 is run by the owner (box, HDMI source, test pictures) together with Claude reading the dumps.
- Build OpenBeken with WS2811BB plus a minimal HDMI-sync driver that only receives SPI frames and can dump one
  (hex over the log, and as a 16 x 16 colour table in the web UI or log).
- Flash, show known test pictures over HDMI (solid red / green / blue, left half white, top half white) and read the dumps.
- Outcome decides: cell order, colour order, which rows/columns are the edges, black-border handling, and whether MISO data is needed.
  If frames do not arrive without MISO replies, copy the stock behaviour (18 bytes of 0xA5) first.

### Phase 1: the driver (`drv_hdmisync.c` in OpenBeken)
- SPI slave receive with DMA on the BK7231N (as the stock firmware does), one frame per CS low period, frames that are not 768 bytes are dropped.
- Edge extraction: per side, the edge row/column of the 16 x 16 grid (configurable inset, default outermost).
- Layout: `bottom_left`, `left`, `top`, `right`, `bottom_right` segment counts, start corner and direction.
  Each LED segment gets the average of the edge cells its span covers, so any count works (fewer or more than 16 per side).
  Optional per-side insets (start/end, in % of the edge, default 0) cover strips that stop short of a corner; the bottom-left/bottom-right
  parts sample the outer parts of the bottom edge, sized by their segment counts against the inset gap (builder's call).
- Output through OpenBeken's shared LED layer (`SM16703P_SetPixel` / `SM16703P_Start`), so WS2811BB sends it.
- Smoothing (simple low-pass per segment) and brightness. Keeps last colour or turns black when frames stop (configurable, default black after 2 s).
- Commands (exact names left to the builder), for example:
  `HdmiSync_Layout <bl> <left> <top> <right> <br> [corner] [dir]`, `HdmiSync_Start`, `HdmiSync_Stop`, `HdmiSync_Dump`, `HdmiSync_Smooth <n>`.
- Persistence: the layout lives in OpenBeken's startup command (`backlog startDriver WS2811BB; startDriver HdmiSync; HdmiSync_Layout ...`).
  Switching TVs = editing that line. Named presets are not needed for v1.

### Phase 2: setup and docs
- Install path documented: backup (done), flash OpenBeken over UART, set pins (P0 data, P8 enable, as in the WS2811BB write-up), startup command.
- Layout values for the owner's 43", 65", 75" written down after measuring the strips.
- Wi-Fi setup: OpenBeken's own AP (`OpenBK7231N_...`, http://192.168.4.1) on first boot, enter SSID/password; safe mode (several quick
  power cycles) brings the AP back after a Wi-Fi change. After that, updates go over the air. The ambilight itself never needs Wi-Fi.

Status: approved by the owner on 2026-12-13.

## Revision 2026-12-13 (afternoon): an ESP32-C3 replaces the CBU
The BK7231N stopped booting after a likely latch-up (UART adapter powered from the PC while the box was power-cycled; details in
[docs/findings.md](../../findings.md)). The ESP32, HDMI chip and auth chip still work. Owner decision: replace the CBU with an ESP32-C3
board instead of a new CBU. This supersedes the OpenBeken parts above; goals, non-goals, anti-goals and Phase 0 stay.
- Hardware: the CBU is removed; a C3 board sits next to its footprint, wired to the CBU pads: 3.3 V, GND, SCLK, MOSI, CS (from the ESP32),
  LED data (old P0, into the inverting NOR gate) and LED enable (old P8, driven low = on, as in the WS2811BB setup).
- Firmware: own PlatformIO / Arduino-ESP32 project in `fw/c3/`. SPI slave with DMA, one frame per CS low period; the tested mapping
  library `fw/src/hdmisync_map.c` unchanged; WS2811 out over RMT with inverted polarity (idle high, pulses low), GRB, timing settable.
- Settings (layout, insets, direction, smoothing, brightness, timeout, on/off, bit timing) on a small web page, stored in flash.
- Wi-Fi: own AP with a setup page when no network is stored or reachable; updates by firmware upload on the web page. Flashing the
  first time over the C3's USB, before it goes into the box.
- Phase 0 runs on the C3 too (frame count, length, 16 x 16 dump over USB serial and the web page); the C3 only needs SCLK, MOSI, CS and GND for it.
- Safety rule: a USB-powered C3 (or any adapter) must not stay connected to the box while the box is switched off or on.
- Approaches: a new CBU with the OpenBeken build (drop-in, but UART flashing again and a wait for parts), WLED with a usermod
  (ready UI and Home Assistant, but the inverted output and SPI slave fight its LED stack) — owner chose the C3 with own firmware.

Status: revision approved by the owner on 2026-12-13.

## Left to the builder
- Code structure inside OpenBeken, command names, how the driver plugs into the build (driver list / `#define`).
- Whether to work on a fork of OpenBK7231T_App with PR #2312 and the OpenBK7231N ITCM patch applied, or to apply the patches locally.
- Docker image and build command details.

## Open points
- The frame hypothesis (Phase 0 settles it).
- Strip lengths for 43" and 75" (owner measures; 75" needs extra WS2811 strip and a check of the power budget).
