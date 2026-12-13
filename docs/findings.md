# Eurodomest / LSC Smart HDMI Sync Box: hardware findings

Goal: use the box on TVs other than 65" (e.g. 43", 75") by changing the LED layout.

## Board (A4E32MGS02KR_05)
| Part | Role |
|---|---|
| GSV2002 (GSCoolink) | HDMI 2.0 RX/passthrough, outputs analog RGB + HS/VS |
| ESP32-D0WD-V3 | samples RGB with its ADC (R=GPIO35 G=32 B=33 HS=39 VS=34), computes edge colors, sends them via SPI to the BK (MOSI 27, SCLK 4, CS 5, 1 MHz). FW `A4E32MGS02_V2.6.26` (ESP-IDF 4.4.1, project "syncbox") |
| auth chip | on ESP32 UART1 (TX 23 / RX 19), pads `auth_tx/auth_rx`; ESP32 refuses to run without "authority checked ok" |
| BK7231N (Tuya CBU) | Wi-Fi/BLE/Tuya cloud, SPI slave from ESP32, drives the WS2811 strip via UART2-TX DMA (P0); P8 = strip power |
| Strip | 84 LEDs, WS2811, 28 segments of 3 LEDs, 3-sided, 2.6 m (55–65") |

Pads: `esp_tx/esp_rx` = ESP32 UART0 (boot log, 115200). `tuya_tx/tuya_rx` = BK UART1 (log + flashing).
`tx/rx/swio/swclk/reset` = SWD footprint for an unpopulated MCU.
Buttons next to CBU: **lower = BK CEN (reset)**, upper = probably ESP32 EN.

## Flashing notes
- The FTDI adapter (serial A50285BI, fake FT232R) corrupts bytes even in loopback: unusable.
- Use the Blue Pill bridge in `tools/usb-uart-bridge` (fixed 115200): PA9 -> tuya_rx, PA10 -> tuya_tx, GND.
- Read: `python -m ltchiptool flash read -d COM16 -B 115200 -b 115200 beken-72xx dumps/bk7231n_dump1.bin`, then press the lower button once. ~200 s, CRC OK.
- `dumps/` holds the original BK firmware backup **and the device's Tuya keys**: never publish it.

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
  **Hypothesis: each frame is a 16 x 16 grid of RGB cells (256 x 3 = 768 bytes)**, a thumbnail of the picture.
  The lighting code picks rows/columns from it (`strip_top/btm/left/right_index`, frame ratio 16:9 / 4:3 / 21:9).
- Setters at 0x59f70..0x5a0b8 store small values (ranges 1..16, 1..8, 9..16) in a struct at 0x400528 that is turned into
  4 bytes at 0x59e74. Probably settings the BK sends back to the ESP32 over MISO. Not confirmed.
- To verify on the device: byte order (row/column major, RGB order), and whether the ESP32 needs MISO replies to keep sending.

## Open
- Confirm the frame hypothesis with live data (dump received frames under the new firmware).
