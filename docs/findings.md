# Eurodomest / LSC Smart HDMI Sync Box: hardware findings

Goal: use the box on TVs other than 65" (e.g. 43", 75") by changing the LED layout.

## Board (A4E32MGS02KR_05)
| Part | Role |
|---|---|
| GSV2002 (GSCoolink) | HDMI 2.0 receiver/passthrough. Its datasheet lists HDMI outputs only, so where the analog RGB + HS/VS for the ESP32 come from is open |
| ESP32-D0WD-V3 | samples RGB with its ADC (R=GPIO35 G=32 B=33 HS=39 VS=34), computes edge colors, sends them via SPI to the BK (MOSI 27, SCLK 4, CS 5, 1 MHz). FW `A4E32MGS02_V2.6.26` (ESP-IDF 4.4.1, project "syncbox") |
| auth chip | on ESP32 UART1 (TX 23 / RX 19), pads `auth_tx/auth_rx`; ESP32 refuses to run without "authority checked ok" |
| BK7231N (Tuya CBU) | Wi-Fi/BLE/Tuya cloud, SPI slave from ESP32, drives the WS2811 strip via UART2-TX DMA (P0); P8 = strip power |
| Strip | 84 LEDs, WS2811, 28 segments of 3 LEDs, 3-sided, 2.6 m (55–65") |

Pads: `esp_tx/esp_rx` = ESP32 UART0 (boot log, 115200). `tuya_tx/tuya_rx` = BK UART1 (log + flashing).
`tx/rx/swio/swclk/reset` = SWD footprint for an unpopulated MCU.
Buttons next to CBU: **lower = BK CEN (reset)**, upper = probably ESP32 EN.

## Flashing notes
- The FTDI adapter (serial A50285BI, fake FT232R) corrupts bytes even in loopback: unusable.
- Use the Blue Pill bridge, now its own project "BusPill" (until commit 22ccba5 in `tools/usb-uart-bridge`; baud rate follows the PC): PA9 -> tuya_rx, PA10 -> tuya_tx, GND.
- Fixed in the bridge on 2026-12-30 (needs the new firmware; esptool itself not retried yet), before that:
  the bridge only passed data to the PC while the PC set DTR, and a burst of more than a few hundred bytes from the PC
  hung its USB. esptool on Windows did both wrong; the workaround was: set `self._port.dtr = True` in its `loader.py` and split
  `self._port.write(buf)` into 64-byte pieces 8 ms apart. Then `--before no-reset --after no-reset-stub`, and read in
  128 KB pieces (one byte was lost in a 4 MB read).
- Read: `python -m ltchiptool flash read -d COM16 -B 115200 -b 115200 beken-72xx dumps/bk7231n_dump1.bin`, then press the lower button once. ~200 s, CRC OK.
- `dumps/bk7231n_dump1.bin` (local only) is the original BK firmware backup **with the device's Tuya keys**: never
  publish it.

## Incident: the stock BK7231N died (2026-12-13)
- Setup: Blue Pill bridge on USB (PA9 -> tuya_rx), box switched off and on several times while the bridge stayed powered.
- Symptom: the CBU got hot and the box lost power; after everything was unplugged it ran again, but the BK7231N
  never booted again (no boot log, no bootloader answer). ESP32, HDMI chip and auth chip kept working.
- Likely cause: latch-up from back-feeding through the UART pin into the unpowered BK, possibly with a damaged
  bootloader as a result. Not proven.
- Lessons, now the safety rules in [install.md](install.md): never power one side of a wired link while the other is
  off; disconnect serial adapters before power-cycling the box. The order for each case is in the guide.

## Where the LED layout lives
In the BK7231N Tuya app (not in the ESP32 config). Debug strings in the app:
`tv_sync_seg:%d %d %d %d`, `single_seg_len:%d`, `segments_num`, `segments_list:%d %d %d %d`,
"cloud config": `is_video_sync`, `frame_cloud_idx`, `strip_top/btm/left/right_index`,
`kr_video_mapping_init`, `kr_video_mapping_setRanks`. On this unpaired unit the boot log shows uf files 0, 1, 2, 4, 5
failing to open (colour, music, scene, lighting-cloud-configuration, ...); file 3 and `oem_cfg` were not reported.
Firmware ID `bk7231n_sc_bare_lamp_7_14_7_0_ll002` (7+14+7+0 = 28 segments); bytes `00 07 0e 07` sit in .data at file 0xe7506.
Product key string in app: `aceyfgaokqwk4nzj`.

## ESP32 -> BK SPI link (from disassembly of the Tuya app, `tools/re/bkdis.py`)
App image: decrypted app loads at 0x10000 (Thumb code); .data is copied from 0xf6c00 to RAM 0x400100..0x40126d.
- `kr_spis_mgmt` at RAM 0x400538. Init (0x5a190): BK SPI slave DMA, mode 1, rate 1; **RX buffer 768 bytes** at 0x400550;
  an 18-byte TX (MISO) buffer at mgmt+0x318 preset to 0xA5.
- Task `SPIS_RECEIVE_TASK` (0x5a32c) loops: receive frame (0x5a0e4, prints "Clear FIFO:%d"), lock, process (0x591f4), unlock.
- The frame descriptor handed to the lighting code (0x5a2b0) is `{16, 16, 3, 6, len 256, data = RX buffer}`.
  **Each frame is a 16 x 16 grid of RGB cells (256 x 3 = 768 bytes)**, a thumbnail of the picture (confirmed in Phase 0).
  The lighting code picks rows/columns from it (`strip_top/btm/left/right_index`, frame ratio 16:9 / 4:3 / 21:9).
- Setters at 0x59f70..0x5a0b8 store small values (ranges 1..16, 1..8, 9..16) in a struct at 0x400528 that is turned into
  4 bytes at 0x59e74. Probably settings the BK sends back to the ESP32 over MISO. Not confirmed.

## Every pin the stock BK app uses (CBU pad numbers)
Found by following all callers of the Tuya GPIO HAL (`0xaa1c0` config, `0xaa1de` write, `0xaa1d6` read;
all go through the function table at RAM 0x406634) plus the key, LED, ADC, UART and SPI init code.

| CBU pad | BK pin | Stock use | Evidence | ESP32 (S3 or C3) replacement |
|---|---|---|---|---|
| 1 | P14 | SPI slave SCLK from ESP32 | `kr_spis_mgmt` | GPIO6 |
| 2 | P16 | SPI slave MOSI from ESP32 | same | GPIO7 |
| 21 | P15 | SPI slave CS; frames are cut by CS edges (spi-cs-monitor timer) | strings `spi-cs have a falling/rising edge` | GPIO10 |
| 20 | P17 | SPI MISO: 18-byte TX buffer preset to 0xA5, probably never read (ESP32 also uses GPIO19 for the auth UART) | 0x5a190 | not connected; the ESP32 keeps sending without it |
| 7 | P0 (TX2) | WS2811 data via UART2 TX DMA, through the NOR inverter | `uart_lumina_init` 0x5dd04 | GPIO5, RMT inverted |
| 8 | P8 | strip enable, output. `uart_lumina_init` drives it **LOW** (0x5dc8c); the only HIGH is a short moment at pin setup (0x5dc50). LOW = strip on | callers of `0xaa1de` | GPIO4, held LOW |
| 10 | P6 | Tuya key, input, active LOW (`io_level` 1), long press 3000 ms = Wi-Fi reset/pairing; short press does nothing (factory test only) | key struct at RAM 0x4009bc = `06 01 .. .. b8 0b .. .. f9 e0 05 00` | optional; AmbiHack already opens its setup AP when Wi-Fi fails |
| 9 | P7 | input in factory test mode only | `prodtest in port:%d` 0x5d960 | not needed |
| 5 | P23 (ADC) | mic/music mode (`MIC_MAIN_TASK`, saradc) | 0x5e3e0 | GPIO1, optional and not read yet; needed only for a music mode (README, *Not included*) |
| 15/16 | TX1/RX1 | log + flashing | | not needed |

No indicator LED is driven: the `led_driver` / `tuya_create_led_handle_select` strings exist, but no code points to them.
No PWM is used. The only other GPIO caller (0x9caa4) is the factory GPIO loop test.

### WS2811 output of the stock app
- UART2 at **6 500 000 baud**, 6 data bits (`0x632ea0` at 0x5de5e), so one UART character = 8 slots of 153.8 ns = one WS2811 bit (1.23 µs).
- Encoder at 0x5db20: per byte MSB first, bit 1 → `0x20`, bit 0 → `0x3E`; bytes go out in the order the lighting code stores them. Measured with the ESP32 replacement: the stock strip takes **B, R, G** per IC.
- After the NOR inverter this gives **T0H 308 ns / T0L 923 ns, T1H 923 ns / T1L 308 ns**. The idle UART line is high, so the strip line idles low.
- `uart_lumina_init(n, bpp)` caps the strip at 300 LEDs; the buffer is n × bpp × 8 bytes.

## Phase 0 result (ESP32-S3 in place of the CBU, 2026-12-13)
- Frames confirmed: 768-byte CS bursts = 16 x 16 cells, **row-major, row 0 = top, column 0 = left, bytes R G B**
  (quadrant test picture `tools/testbild.html`). About 10 frames/s with a picture, about 1/s (all black) without HDMI signal.
- Column 0 arrives at about 60 % brightness and column 15 is junk; rows 0 and 15 look fine. The mapping therefore samples
  `depth` cells in from the edge (default 1).
- Between frames the ESP32 sends 15/16-byte packets, e.g. `7E 00 00 00 00 00 00 24 01 01 00 00 C0 36 0D`
  (starts 0x7E, ends 0x0D). Not needed for the ambilight. They are error reports; the format is in the section on the
  box's own ESP32 firmware below.
- MISO left unconnected: the ESP32 keeps sending, so it needs no replies.

## Phase 1 result (strip driven by the ESP32-S3, 2026-12-14)
- With P8 held LOW and the stock timing (308/923 ns) the strip lights. Byte order per IC is **B, R, G**
  (serial `fill` test: red, green and blue all correct after the fix).
- The quadrant test picture shows correctly on the stock 65" layout (left 7, top 14, right 7, depth 1).
- Repair note: on this unit pad 8 (P8) was torn off. Its trace runs from the pad, past 6R19, to a via right of 2C24;
  the GPIO4 wire is soldered to that via.
- The ESP32-C3 board first used could receive Wi-Fi (scan saw networks at -60 dBm) but its own access point was never
  visible, even at 8.5 dBm TX power: a faulty board. The ESP32-S3 replaced it.

## Second box converted (2026-12-29)
- Frames arrive and the strip shows red, green, blue and white correctly with the default settings.
- Its ESP32-S3 SuperMini heard the router at -63 dBm but could not log in at full transmit power (18 failures in 20 s,
  reason 2 = auth timeout). At 15 dBm it connected at once, and in 4 of 4 restarts. The firmware first dropped to 15 dBm
  if there is no connection after 5 s. The first box connects at full power.
- Later measured in the installed box, router at -40 dBm: the web page loads in 0.05 s at 8.5 dBm and in 0.4 to 0.6 s at
  15 dBm; at 19.5 dBm the box could not be reached at all until a restart. So this board sends worse the more
  power it uses. Automatic now starts at 8.5 dBm and goes up to 15 dBm only without a connection after 5 s; the web page
  can set a fixed value.
- With several access points of one name (mesh) the ESP32 takes the first one it finds: after one restart the box was on a
  far one at -92 dBm (12 of 20 page loads complete) instead of the near one at -40 dBm. The firmware now scans all channels
  and takes the strongest: -40 dBm after every restart since, 20 of 20 page loads, 0.04 s each. This probably also
  caused some of the earlier Wi-Fi trouble; which access point was used then was not recorded.
- Installed at a 75" TV and powered from pad 14: about 10 frames/s, 8 of more than 11,500 frames dropped, all early on.
- Strip: 28 stock pixels (order BRG, about 9.3 cm each) plus 4 pixels of another 12 V strip (order RGB, about 21 cm
  each) soldered to the end. Layout: left 10 (100 to 0 %), top 15 (0 to 100 %), right 3 (0 to 25 %) in BRG, right 4
  (25 to 100 %) in RGB. Where the strips meet on one side, that side needs two sections. Stock pixels counted in the RGB
  section show a wrong colour.
- One picture had columns 0 and 15 fully black and column 14 very dark; a later one had colour out to both edges. So
  that was most likely the picture itself, not a capture fault. Columns 5 and 10 were not black (video format unknown).

## Firmware v2 (2026-12-14)
- Strip described as a chain of up to 12 sections (side, from/to %, colour order, or dark); up to 300 pixels.
- Web page with live preview, test patterns, LED type presets, export/import, password; captive portal on the setup AP.
- Home Assistant over MQTT discovery (light + sensors). Seen while testing: the MQTT integration can stop after a
  Home Assistant restart: the Mosquitto add-on checks HA-user logins through the Supervisor, which
  could not reach the still-starting Core ("Home Assistant not running, checking cache") and refused the login; the
  integration then waits for re-authentication. An add-on login avoids that path.
- Home network missing at boot: the setup AP comes up and the stored network is retried every 30 s; once it
  connects the AP goes away and MQTT starts (on-device check with a phone hotspot still open).

## 0x7E packets and the stock BK firmware (dump analysis, 2026-12-14)
- Checksum: CRC-16/XMODEM (poly 0x1021, init 0, no reflection) over bytes 1..11, stored big-endian in bytes 12..13.
  Checked on both captured packets (`...24 01 01 00 00` -> C0 36, `...34 01 02 00 00` -> 9D 3C).
- Live log (`GET /api/packets`, 2026-12-14, TV off): one packet about every 3 s. Bytes 6..7 (probably 1..7) are a
  counter, +1 per packet (0x0220 after about 27 min, so it counts from the box's start). Bytes 8..11 are the payload:
  `01 01 00 00` with the TV off; `01 02 00 00` was seen earlier. Solved by the ESP32 dump, see the next sections.
- Longer variants are the same packet with escaped bytes. Escape byte 0x14 is followed by the inverted value: 0x7E
  (start) is sent as `14 81`, 0x0D (end) as `14 F2`, 0x14 itself as `14 EB`. Seen in the CRC (0x357E as `35 14 81`)
  and in the counter (`DA 14 F2` = 0xDA0D). The CRC is computed over the unescaped bytes.
- The stock BK app does not use them. Its SPI receive loop (app at 0x5a0e4) first drains whatever is left in the
  SPI FIFO byte by byte and throws it away (log "Clear FIFO:%d", driver 0x18e58), then waits up to 500 ms for one
  768-byte DMA frame. It has no 0x1021 CRC table or constant and no compare against 0x7E in the SPI code.
- The 768-byte frame is checked only for "all zero" (memcmp against a zeroed buffer) to tell picture / no picture.
- The aspect ratio ("frame size change to 16:9 / 4:3 / 21:9", app 0x59c58) is worked out by the BK itself from the
  picture: black bars are detected with a level threshold of 30 and a change needs about 20 frames in a row.
  It does not come from the 0x7E packets. Firmware v2 copies it (`hs_bars_update` / `hs_map_bars`): bars must be on both
  opposite sides, at most 4 cells, and all-black frames change nothing.

## More from the BK dump (2026-12-14)
- **Device config** (`dev_cfg` at RAM 0x4009fc, defaults in .data; printed at boot by 0x5e748):
  product class 0 (TV strip), `dev_cfg_t_rgb` = `1 2 0` (R goes to wire position 1, G to 2, B to 0, i.e. **B R G**:
  matches the measured order), `tv_sync_seg` defaults `7 14 7 14`, and `balance` = **0.9 / 0.9 / 0.9** plus a fourth
  float 0.6. The balance is the same for all three colours: a 90 % brightness cap, not a white balance.
- **No gamma or colour-correction table**: a scan for 256-entry monotonic 8/16-bit curves found none. The stock
  firmware sends linear colours. AmbiHack applies gamma 2.2 by default.
- **One firmware for several products**: the cloud config has fields for other layouts (`tower_left_row`,
  `tower_right_row`, `neon_rank_select`, `neon_line_index`, `neon_row_index`), so the same app also drives light towers
  and neon strips; the TV box uses `strip_top/btm/left/right_index`.
- **Modes and settings in the app**: work mode, colour, scene, music (with a microphone FFT, `fft_arithmetic_init`) and
  video sync, each stored in its own file; separate brightness for music and video (`music_video_lum`).
- Built "May 28 2024"; the setup AP of the stock firmware used 192.168.175.1.

## The box's own ESP32 firmware (dump of a second box, 2026-12-29)
Read only, over `esp_tx/esp_rx`. ESP32-D0WD-V3, 4 MB flash, no flash encryption, no secure boot. App "syncbox",
ESP-IDF 4.4.1, only the factory partition is filled (both OTA slots are empty). Addresses are from that image.
- **0x7E packets are error reports.** Layout (encoder 0x400da0e8):
  `7E | ver | rtn | attr | counter (4 bytes) | cid1 | cid2 | length (2 bytes) | data | CRC16 | 0D`, always sent with
  cid1 = 1 and no data. The main loop (0x400d8f55) collects problems and reports them every 3 s; while the picture is
  fine it sends nothing. cid2 =
  - 1: timeout waiting for Vsync or for a whole frame, i.e. no signal
  - 2: sent if flag bit 2 is set, but no code that sets it was found (seen once on the wire); meaning open
  - 3: format no. 20 while `sw_amb_support_1440p60` is off, i.e. probably 1440p60 is not supported
  - 4: unknown video format
- **Two ways to run the HDMI chip, and the two boxes differ** although board name and firmware build are the same
  (same ELF SHA-256 prefix 9ad074a7b2b71120). The difference is only in the `config` partition (flash 0xc000), which is
  written separately from the app: `hdmi_firmware_type` and the I2C/UART pins that go with it. Box 1 is known from its
  boot log ("external config" = read from that partition), box 2 from its flash; the other 65 settings are identical.
  Probably the factory fitted HDMI chips with and without their own firmware. Box 2's boot
  log confirms it: `hdmi-rx  version : GS2002_V1.00.00.04 (external)`, on box 1 it says `(embedded)`.
  - Box 1, 1 = "embedded": the ESP32 runs the GSCoolink driver (`Gsv2k2`, "GSV2x2 DEMO") itself and talks to the
    GSV2002 over I2C (SCL GPIO26, SDA GPIO25).
  - Box 2, 0 = "external": the HDMI chip runs its own firmware and reports as text over a UART, 115200 baud, ESP32
    TX GPIO26 / RX GPIO25. The ESP32 only searches that text for `HDR:SDR`, `HDR:HDR10`, `HDR:HDR10+`,
    `HDR:HDR-DolbyVision`, `HDR:HLG` or `HDR:Invalid`. What else the chip sends was not captured.
  - Either way the CBU gets none of it.
- **Dormant serial update:** the firmware has a handler for 0x7E command packets with a version query and
  start / data / end of a firmware update (0x400d9958). It only starts when `output_uart_en` is 1; it is 0 on both
  boxes, so it cannot be used as delivered. Never tried.
- **No CEC** in the strings of this firmware or the driver in it. (The GSV2002 itself has a CEC block, according to its datasheet.)
- **Debug output** (read from the code, not tried): `general_publish_type`, byte 4 of the settings block, is 0 =
  release. The block has a "valid" byte but no checksum. Which type is useful depends on the box:
  - embedded: types 2, 12, 22, 32 let the HDMI driver's log through on `esp_tx` (115200), including every 3 s
    `RxTimingInfo: Active:<w>x<h>p<Hz> HDR:<type> MaxCLL .. MaxFALL ..`; 1, 11, 21, 31 keep it muted.
  - external: types 1, 11, 21, 31 print the HDMI chip's status text (`gs2002_status_updated`); 2, 12, 22, 32 do not.
  - Both groups also log state changes and `new fmt : FMT_...`. The colour table dumps sit behind a trigger
    (RAM 0x3ffd1968) that nothing in the code was found to start, so the log should stay small.
- **Video formats:** 27 known ones (table at RAM 0x3ffb1260): 4K 24/25/30/50/60 and SMPTE, 1080p, 1080i, 720p, 576p,
  480p and some PC modes. A new format must be seen several times in a row before it counts.
- **Settings block** at flash 0xc000 (names from the app's printout), all GPIOs of the ESP32: HDMI chip on 25 and 26
  (see above), reset 22; ADC R 35, G 32, B 33, HS 39, VS 34; auth chip UART TX 23 / RX 19, LED 18; SPI out MOSI 27, SCLK 4,
  CS 5, 1 MHz.
- **From the picture to the 16 x 16 cells** (code only, addresses in brackets; values are the defaults of both boxes):
  1. The ADC samples each line at fixed intervals. Sample k of n lands in column `k * 16 / n`; each cell is the plain
     average of its samples (0x400d705c, 0x400d72d8, 0x400d7908).
  2. **4K50 and 4K60 have only 13 samples per line for 16 columns.** Columns 5, 10 and 15 get none and stay 0. The
     firmware does patch three columns for these two formats, but others: it copies 1 to 2, 6 to 7 and 12 to 13, so it
     overwrites good values and leaves the gaps. Looks like a bug. Not confirmed on a live picture: the test picture
     of 2026-12-13 was not 4K50/60, as its columns 1/2, 6/7 and 12/13 differ. All other formats cover all 16 columns.
  3. Black level: 10 is subtracted from every value (`sw_amb_cut`, 0x400d80f0).
  4. Smoothing (0x400d81b0): `new = (in + 7 * old) / 8`. If more than 2 cells changed by more than 48 in one colour,
     those cells jump to the new value at once.
  5. Dark cells turn grey (0x400d8394): with Y = (3R + 6G + B) / 10, below Y = 4 fully, fading to full colour at Y = 8.
  6. HDR only (type other than SDR): colour saturation is doubled (`sw_amb_hdr_gain` 2 = saturation in HSV, not
     brightness; 0x400d8510, 0x400d6458).
- **Column 0 / column 15:** in most formats only one or two samples fall on column 15 and it is the end of the line, so a
  sample that is slightly late catches the blanking. That fits the junk seen there, and a half-dark first sample would
  fit the 60 % of column 0, but neither is proven.
- GPIO0 = chip pin 23 (bottom edge, second from the right with the pin 1 dot top left), reachable at the right end of
  resistor 5R6. 1 kOhm from there to GND before power-up starts the download mode.
- The image is in the repo: `dumps/box2_esp32_4MB.bin`, 4 MB, SHA-256
  `df3baa29836a2d70158cf2acb3fd3ab5d5aea72106fdae122fcef56bb0c32219`. It is the vendor's firmware, not part
  of this project's own code. The BK7231N dump stays private, because it holds the device's Tuya keys.

## Open
- Next steps are in [todo.md](todo.md).
- 0x7E packets: what report 2 means.
- Powering the ESP32 from pad 14 (in use since 2026-12-14): regulator part and headroom for Wi-Fi peaks not checked.
- Is anything wired to P6 (pad 10) on this board, e.g. a hidden button? The app supports one; not needed for the ESP32.
