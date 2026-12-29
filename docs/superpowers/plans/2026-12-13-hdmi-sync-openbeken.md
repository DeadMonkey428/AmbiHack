# HDMI Sync on OpenBeken Implementation Plan

> **History.** This OpenBeken approach was dropped: the box's BK7231N died and an ESP32-S3 replaced it. Current state:
> [README](../../../README.md) and [install guide](../../install.md).

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the Tuya firmware on the sync box's BK7231N with OpenBeken plus a new driver that turns the ESP32's SPI frames into colours on a strip of any layout.

**Architecture:** OpenBeken (OpenBK7231T_App) with the WS2811BB strip driver (PR #2312) and the OpenBK7231N ITCM linker patch (PR #30). A new driver `HdmiSync` receives 768-byte frames as SPI slave over DMA, a pure-C mapping library turns the 16 x 16 grid into per-segment colours, and the shared LED layer (`Strip_setPixel` / `Strip_Apply`) sends them out. Phase 0 confirms the frame format on the device before the mapping is written.

**Tech Stack:** C (OpenBeken, Beken BK7231N SDK, FreeRTOS), Docker build (`docker/` in OpenBeken), ltchiptool + Blue Pill bridge for UART flashing, gcc in Docker for host tests.

**Spec:** [docs/superpowers/specs/2026-12-13-hdmi-sync-openbeken-design.md](../specs/2026-12-13-hdmi-sync-openbeken-design.md), hardware notes [docs/findings.md](../../findings.md).

## Global Constraints

- Target: BK7231N, standard SDK build (`OpenBK7231N`), not `OpenBK7231N_ALT` / `PLATFORM_BEKEN_NEW`.
- Frame: 768 bytes (16 x 16 x 3) per CS-low period until Phase 0 says otherwise; any other length is dropped.
- Strip output: WS2811BB, at most 150 pixels per frame (450 bytes). One pixel = one WS2811 segment (3 LEDs).
- Pins: P0 role `UCS1912_DIN` (data), P8 role `AlwaysLow`. SPI slave pins P14 (SCK), P15 (CSN), P16 (MOSI, from ESP32), P17 (MISO) get no OpenBeken role.
- Default signal-loss timeout: 2000 ms, then the strip goes black.
- ESP32 firmware and the auth chip stay untouched. No cloud, no Tuya.
- Flashing: Blue Pill bridge on COM16, fixed 115200 (`-B 115200 -b 115200`), reset with the lower button next to the CBU.
- `dumps/` (stock firmware and Tuya keys) is never committed or published.

## Review Focus

- A frame shorter or longer than 768 bytes (CS glitch, ESP32 reboot): dropped, the strip keeps the last good colours. Test in Task 4 (`test_bad_length`).
- More segments on a side than grid cells (75" with 30+ segments on top): every segment gets a colour, no division by zero. Test in Task 4 (`test_upsample`).
- A layout over 150 segments, or insets that leave nothing to sample: rejected by the command, the old layout stays. Test in Task 4 (`test_layout_invalid`).
- HDMI unplugged or ESP32 stops sending: black after 2 s, colours return when frames come back. Device check in Task 5.
- Grid colour order differing from strip order (GRB strip, RGB frame): output order is the strip's job (`SM16703P_Init 28 GRB`), the mapper always outputs RGB. Test in Task 4 (`test_solid_colour`).

---

### Task 1: Workspace and baseline build

**Files:**
- Create: `.gitignore` (AmbiHack root)
- Modify: `firmware/OpenBK7231T_App` (own git repo; new branch `hdmisync`), its submodule `sdk/OpenBK7231N`

**Interfaces:**
- Produces: a branch `hdmisync` that builds `OpenBK7231N` in Docker with WS2811BB enabled; output files `output/<ver>/OpenBK7231N_QIO_<ver>.bin` (UART image) and `OpenBK7231N_<ver>.rbl` (OTA image).

- [ ] **Step 1:** `git init` in `d:\vscode\AmbiHack`. `.gitignore` contains: `dumps/`, `firmware/`, `.playwright-mcp/`, `tools/usb-uart-bridge/.pio/`, `__pycache__/`. Commit `docs/` and `tools/`.
- [ ] **Step 2:** In `firmware/OpenBK7231T_App`: `git checkout -b hdmisync origin/main` (default branch name may be `main` or `master`; use the one cloned), then `git merge --no-edit ws2811bb` (PR #2312 is already fetched as branch `ws2811bb`).
- [ ] **Step 3:** `git submodule update --init --depth 50 sdk/OpenBK7231N`, then in the submodule fetch and apply PR #30: `git fetch origin pull/30/head:itcm && git merge --no-edit itcm`. Delete `firmware/sdk-n` (the sparse recon clone).
- [ ] **Step 4:** Build: from `docker/`, `docker build -t openbk_build --build-arg UID=1000 --build-arg USERNAME=builder .`, then `docker run --rm -v "<abs path>/firmware/OpenBK7231T_App":/OpenBK7231T_App --env TARGET_SDKS=OpenBK7231N --env APP_VERSION=hdmisync0 openbk_build`.
  Expected: the build finishes, `output/hdmisync0/OpenBK7231N_QIO_hdmisync0.bin` and `.rbl` exist.
- [ ] **Step 5:** Check that WS2811BB is in the image: `grep -c WS2811BB_Init` on the build's `.map` file (find it under `sdk/OpenBK7231N/`) returns at least 1. If 0, the BK7231N build does not glob `src/driver/*.c`: add `drv_ws2811bb.c` to `platforms/obk_main.mk` and `platforms/obk_main.cmake` next to `drv_sm16703P.c`, rebuild.
- [ ] **Step 6:** Commit the merge state on `hdmisync` (`git commit` only if Step 5 changed files).

### Task 2: Frame receiver (Phase 0 driver)

**Files:**
- Create: `src/driver/drv_hdmisync.c`
- Modify: `src/driver/drv_main.c` (driver table, next to WS2811BB), `src/driver/drv_local.h`, `src/obk_config.h` (`ENABLE_DRIVER_HDMISYNC 1` under `#if PLATFORM_BK7231N && !PLATFORM_BEKEN_NEW`)

**Interfaces:**
- Produces: `void HdmiSync_Init(void)`, `void HdmiSync_Shutdown(void)`, `void HdmiSync_OnEverySecond(void)` (driver table entry name `"HdmiSync"`);
  `static bool HdmiSync_GetFrame(uint8_t *dst768, uint32_t *age_ms)`: copies the newest complete frame, returns false if none yet.
  Commands: `HdmiSync_Dump` (16 log lines, each 16 cells as `RRGGBB` hex, in received byte order) and `HdmiSync_Stats` (frames ok, frames dropped, last dropped length, frames per second).

- [ ] **Step 1:** Implement the receiver with the SDK's slave DMA API (`bk_spi_slave_dma_rx_init(mode=1, rate=1, &msg)` with a 768-byte RX buffer, as the stock firmware does; see `spi_slave_bk7231n.c` in the SDK). Frame boundary: GPIO interrupt on P15 (CSN) rising edge; at that point read how many bytes the DMA received, accept the frame if exactly 768, copy it to a second buffer under a critical section, re-arm the DMA. No MISO/TX setup.
- [ ] **Step 2:** `HdmiSync_OnEverySecond` updates frames-per-second for `HdmiSync_Stats`.
- [ ] **Step 3:** Build (Task 1 Step 4 command, `APP_VERSION=hdmisync1`). Expected: success, `.map` contains `HdmiSync_Init` and `bk_spi_slave_dma_rx_init`.
  If the SDK symbol is missing because `CFG_USE_SPI_SLAVE` / `CFG_USE_SPI_DMA` are 0, set them to 1 in the SDK's `sys_config.h` (submodule commit), rebuild.
- [ ] **Step 4:** Commit: `git commit -m "HdmiSync: receive ESP32 SPI frames (phase 0)"`.

### Task 3: Phase 0 on the device

No code. Owner operates the box, Claude reads logs. Results go into `docs/findings.md` (section "Phase 0 results").

- [ ] **Step 1:** Flash: Blue Pill on `tuya_tx/tuya_rx`, `python -m ltchiptool flash write -d COM16 -B 115200 -b 115200 output/hdmisync1/OpenBK7231N_QIO_hdmisync1.bin`, press the lower button once. Expected: write and verify OK.
- [ ] **Step 2:** Wi-Fi: join `OpenBK7231N_...`, open http://192.168.4.1, enter home Wi-Fi. Expected: box reachable on the LAN.
- [ ] **Step 3:** Pins: P0 `UCS1912_DIN`, P8 `AlwaysLow`. Startup command: `backlog startDriver WS2811BB; SM16703P_Init 28 GRB; WS2811BB_Timing 4 13 12 4; startDriver HdmiSync`. Reboot, then `SM16703P_SetPixel all 255 0 0; SM16703P_Start`. Expected: whole strip red.
- [ ] **Step 4:** ESP32 still runs: adapter on `esp_tx`, power-cycle. Expected: "authority checked ok, start working ...". If not: restore the stock firmware (`ltchiptool flash write ... dumps/bk7231n_dump1.bin`) and find the BK pin the ESP32 depends on before going on.
- [ ] **Step 5:** Frames arrive: `HdmiSync_Stats` with an HDMI source playing. Expected: frames ok rising (record the rate), dropped near 0.
  If no frames: add an 18-byte MISO TX buffer filled with 0xA5 (stock behaviour), rebuild, retry. If still none: stop and bring it to the owner.
- [ ] **Step 6:** Test pictures over HDMI (full screen): solid red, solid green, solid blue, left half white, top half white, a 21:9 movie with black bars. `HdmiSync_Dump` for each. Record: cell order (row- or column-major, which corner is cell 0), colour byte order, whether black bars appear in the grid, frames per second.
- [ ] **Step 7:** Case on/off: does it cut power to the board (3.3 V gone) or is it a button on a GPIO? Record.
- [ ] **Step 8:** Decision gate: if the data is a 16 x 16 thumbnail, set `hs_format_t` defaults in Task 4 from Step 6. If it is something else (e.g. ready-made edge colours), stop and revise the spec with the owner.

### Task 4: Mapping library with host tests

**Files:**
- Create: `src/driver/hdmisync_map.h`, `src/driver/hdmisync_map.c` (only `<stdint.h>`/`<string.h>`, no OpenBeken headers)
- Test: `tests_hdmisync/test_hdmisync_map.c` (outside `src/` so the firmware build never compiles its `main`)

**Interfaces:**
- Produces (in `hdmisync_map.h`):
```c
#define HS_GRID 16
#define HS_FRAME_BYTES (HS_GRID * HS_GRID * 3)
#define HS_MAX_SEGMENTS 150
enum { HS_BL, HS_LEFT, HS_TOP, HS_RIGHT, HS_BR, HS_PARTS };   /* physical order, clockwise from bottom centre */
enum { HS_SIDE_L, HS_SIDE_T, HS_SIDE_R, HS_SIDE_B, HS_SIDES };
typedef struct {
  uint8_t count[HS_PARTS];          /* segments per part, 0 allowed */
  uint8_t ccw;                      /* 1 = strip runs the other way round: output reversed */
  uint8_t inset_start[HS_SIDES];    /* % cut at the start corner of L/T/R; for B: % cut at both corners */
  uint8_t inset_end[HS_SIDES];      /* % cut at the end corner of L/T/R; for B: centre gap width in % */
} hs_layout_t;
typedef struct {
  uint8_t column_major;             /* from Phase 0 */
  uint8_t rgb_index[3];             /* byte offset of R, G, B inside a cell, from Phase 0 */
} hs_format_t;
int  hs_layout_valid(const hs_layout_t *l);   /* 0 ok, -1 total > HS_MAX_SEGMENTS, -2 inset leaves < 1 cell */
int  hs_map(const hs_layout_t *l, const hs_format_t *f, const uint8_t *frame, int frame_len, uint8_t *rgb_out);
     /* returns segments written (3 bytes each, RGB) or -1 if frame_len != HS_FRAME_BYTES or layout invalid */
void hs_smooth(uint8_t *state, const uint8_t *in, int bytes, int k);  /* state += (in - state) / k; k <= 1 copies */
```
- Edges: L = column 0, top to bottom; T = row 0, left to right; R = column 15, top to bottom; B = row 15, left to right (in screen terms, after applying `hs_format_t`).
- Sampling direction per part follows the strip clockwise: BL = bottom edge centre-gap edge to left corner, LEFT bottom to top, TOP left to right, RIGHT top to bottom, BR right corner to centre-gap edge.
- Segment `i` of `n` covering edge span `[a, b)` (in cell units, `0..16`, after insets) takes the overlap-weighted average of the cells it covers:
```c
/* fixed point: positions scaled by n so integer maths stays exact */
lo = a*n + i*(b-a);  hi = lo + (b-a);          /* segment span, scaled by n */
for (c = lo / n; c*n < hi; c++) {              /* every cell touching the span */
  w = min(hi, (c+1)*n) - max(lo, c*n);         /* overlap, scaled by n */
  sum += w * cell[c]; wsum += w;
}
out = (sum + wsum/2) / wsum;
```
  (with `a`, `b` held as integers in 1/100 cell units or similar so insets in % stay exact; the builder picks the scale.)

- [ ] **Step 1: Write the failing tests** in `tests_hdmisync/test_hdmisync_map.c` (plain `assert`, one `main` calling all):
  - `test_solid_colour`: frame all cells `(10, 200, 30)` in RGB order, layout 0/7/14/7/0, every one of the 28 outputs equals `(10, 200, 30)`.
  - `test_stock_layout_edges`: left column red, top row green, right column blue (rest black), layout 0/7/14/7/0: outputs 0..6 red, 7..20 green, 21..27 blue.
  - `test_direction`: grid with a single white cell at row 15, column 0 (bottom left); layout 0/8/16/8/0: output 0 bright, output 31 dark; with `ccw = 1` output 31 bright, output 0 dark.
  - `test_upsample`: layout 0/16/32/16/0, top row cells `c*16` grey ramp: 64 outputs, top part monotonic non-decreasing, outputs 2k and 2k+1 of the top part equal cell k.
  - `test_downsample`: layout 0/4/8/4/0, top row alternating black/white cells: every top output is `(128,128,128)` +/- 1.
  - `test_bottom_parts`: layout 3/7/14/7/3, bottom row left half red, right half blue, bottom `inset_end` (centre gap) 20: outputs 0..2 red, outputs 31..33 blue, total 34.
  - `test_layout_invalid`: total 151 returns -1; left side `inset_start + inset_end = 100` returns -2; `hs_map` returns -1 for both.
  - `test_bad_length`: `hs_map` with `frame_len` 767 and 769 returns -1 and leaves `rgb_out` untouched.
  - `test_smooth`: state 0, in 100, k 4: one step gives 25; k 1 gives 100.
- [ ] **Step 2: Run them, expect a link failure** (functions not defined):
  `MSYS_NO_PATHCONV=1 docker run --rm -v "D:/vscode/AmbiHack/firmware/OpenBK7231T_App:/src" -w /src gcc:13 sh -c "gcc -std=c99 -Wall -Wextra -Werror -Isrc/driver tests_hdmisync/test_hdmisync_map.c src/driver/hdmisync_map.c -o /tmp/t && /tmp/t"`
- [ ] **Step 3: Implement** `hs_layout_valid`, `hs_map`, `hs_smooth` in `src/driver/hdmisync_map.c`, with `hs_format_t` defaults from Phase 0 exposed as `extern const hs_format_t HS_FORMAT_DEFAULT;`.
- [ ] **Step 4: Run the tests** (same command). Expected: exit 0, no output from failed asserts.
- [ ] **Step 5: Commit:** `git add src/driver/hdmisync_map.* tests_hdmisync && git commit -m "HdmiSync: mapping library with host tests"`

### Task 5: Driver output, commands and device test

**Files:**
- Modify: `src/driver/drv_hdmisync.c`

**Interfaces:**
- Consumes: `HdmiSync_GetFrame` (Task 2), `hs_*` (Task 4), `Strip_setPixelWithBrig(int pixel, int r, int g, int b, int c, int w)` (applies OpenBeken's dimmer, which is the brightness control from the spec), `Strip_Apply()`, `Strip_IsActive()` (`drv_local.h`).
- Produces commands:
  - `HdmiSync_Layout <bl> <left> <top> <right> <br> [ccw]`: validates with `hs_layout_valid`, on success calls `SM16703P_Init`-equivalent sizing (the strip must have at least as many pixels: log an error telling the user to run `SM16703P_Init <total> GRB` if `total` exceeds it).
  - `HdmiSync_Inset <L|T|R|B> <start%> <end%>`
  - `HdmiSync_Smooth <k>` (default 3), `HdmiSync_Timeout <ms>` (default 2000)
  - `HdmiSync_Start`, `HdmiSync_Stop` (stop also blanks the strip). Reachable over MQTT as `cmnd/<device>/HdmiSync_Start` etc., which is the Home Assistant on/off.
  - Default layout if none given: 0/7/14/7/0 (stock).

- [ ] **Step 1:** Output loop in the driver (quick tick or its own task, builder's call, at most once per received frame): get frame, `hs_map`, `hs_smooth`, `Strip_setPixelWithBrig` per segment, `Strip_Apply`. If no new frame for `timeout` ms: write black once and stop updating until frames return. Running flag set by Start/Stop.
- [ ] **Step 2:** Commands above, registered in `HdmiSync_Init` with `CMD_RegisterCommand`. Invalid arguments leave the previous settings untouched and log why.
  If Task 3 Step 7 found the case on/off on a GPIO: add `HdmiSync_Toggle` and document a button role + `addEventHandler` line calling it (no code beyond the command).
- [ ] **Step 3:** Build (`APP_VERSION=hdmisync2`). Expected: success.
- [ ] **Step 4:** Flash over the air: OpenBeken web UI, OTA, upload `OpenBK7231N_hdmisync2.rbl`. Expected: box reboots into the new version.
- [ ] **Step 5:** Device checks with the 65" strip and startup command `backlog startDriver WS2811BB; SM16703P_Init 28 GRB; WS2811BB_Timing 4 13 12 4; startDriver HdmiSync; HdmiSync_Layout 0 7 14 7 0; HdmiSync_Start`:
  - left-half-white picture lights the left side and the left half of the top; right side dark.
  - solid red/green/blue pictures give red/green/blue on the strip (checks colour order end to end).
  - unplug HDMI: strip black within about 2 s; plug back in: colours return.
  - `HdmiSync_Stop` blanks the strip, `HdmiSync_Start` resumes.
- [ ] **Step 6:** Commit: `git commit -m "HdmiSync: map frames to the strip, commands"`

### Task 6: Install and TV-switch guide

**Files:**
- Create: `docs/install.md` (AmbiHack repo)
- Modify: `docs/findings.md`

- [ ] **Step 1:** `docs/install.md`: backup (read command from findings), first flash over UART, Wi-Fi setup and safe mode, pin roles, startup command, OTA updates, restore of the stock firmware, and a table "TV size / strip / `SM16703P_Init` / `HdmiSync_Layout`" with the 65" row filled (0/7/14/7/0, 28) and 43"/75" rows marked "measure strip, then fill in".
- [ ] **Step 2:** Commit in AmbiHack: `git add docs && git commit -m "docs: install guide and phase 0 results"`

---

## Revision 2026-12-13: ESP32-C3 instead of the CBU

The BK7231N no longer boots (spec, "Revision"). Tasks 3, 5 and 6 above are replaced by C1–C4. Tasks 1, 2 (OpenBeken build, BK driver) stay in the repo as reference; Task 4 (mapping library) is reused unchanged.

Global constraints for C1–C4 (replace the BK-specific ones above):
- Target: ESP32-C3 board (owner's), PlatformIO `espressif32` + Arduino, project `fw/c3/`, mapping library compiled in from `fw/src/`.
- C3 pins (builder's call, changeable in one place): SCLK GPIO6, MOSI GPIO7, CS GPIO10 (SPI2 IOMUX), LED data GPIO5, LED enable GPIO4 (low = on). Avoid strapping pins 2, 8, 9.
- SPI: slave, mode 1 (stock BK: "mode:1"), DMA, one transaction per CS low period, 1024-byte buffer; frames of `HS_FRAME_BYTES` used, others counted and dropped.
- LED out: RMT, inverted (idle high, pulses low), GRB, at most `HS_MAX_SEGMENTS` segments; default timing T0H 300 / T0L 950 / T1H 900 / T1L 350 ns, settable.
- Never connect the C3's USB and the box's power in a way that powers one side while the other is off.

### Task C1: C3 firmware — receive, map, output, settings, web
**Files:** Create `fw/c3/platformio.ini`, `fw/c3/src/main.cpp`, `fw/c3/src/map.c` (includes `../../src/hdmisync_map.c`).
- [ ] Receive task: `spi_slave_initialize` (SPI2_HOST, DMA auto), two queued transactions, length = `trans_len / 8`; counters ok / dropped / last dropped length / fps; latest good frame + timestamp under a spinlock.
- [ ] Output: `hs_map` → `hs_smooth` → brightness → GRB → RMT (inverted levels, idle high); black once after timeout; enable pin low while running.
- [ ] Settings in `Preferences`: layout (5 counts + ccw), insets (4 sides start/end), smooth k, brightness, timeout ms, on/off, 4 timing values, Wi-Fi SSID/password. Invalid layout (`hs_layout_valid` != 0) rejected with the reason, old one kept.
- [ ] Web (`WebServer`): `/` status (counters, fps, frame age, IP), settings form, 16 x 16 colour table of the latest frame, firmware upload (`Update`). Wi-Fi: STA with stored credentials, else AP `AmbiHack-XXXX` (open, http://192.168.4.1).
- [ ] USB serial: same status line every 5 s and `dump` command (16 lines RRGGBB) for Phase 0 without Wi-Fi.
- [ ] Build: `pio run -d fw/c3`. Expected: success. Host tests `sh fw/test.sh` still pass.
- [ ] Commit.

### Task C2: Phase 0 with the C3 (owner + Claude)
- [ ] Flash the C3 over USB on the desk (`pio run -d fw/c3 -t upload`). Web page and AP come up.
- [ ] Remove the CBU. With the box OFF and the C3 unplugged: wire SCLK, MOSI, CS, GND from the CBU pads to the C3 (pads identified from the CBU pinout plus continuity to ESP32 GPIO4/27/5).
- [ ] Power: C3 from the box's 3.3 V pad (box powered) — USB only for reading the serial log, and then never with the box off.
- [ ] Read frames: count, length, fps; dump with test pictures (red, green, blue, left half white, top half white). Record in `docs/findings.md`; set `HS_FORMAT_DEFAULT` accordingly (library test updated first if the format changes).

### Task C3: Strip output on the box
- [ ] Wire LED data (P0 pad) and enable (P8 pad), and 3.3 V / GND. Default layout 0/7/14/7/0; check colours, direction, timeout, on/off; tune timing if the strip flickers.
- [ ] Commit any fixes.

### Task C4: Install guide
- [ ] `docs/install.md`: safety rule, CBU removal, C3 wiring table, first flash, Wi-Fi setup, settings per TV (65" row 0/7/14/7/0; 43"/75" after measuring), updates, how to restore stock (new CBU + `dumps/` image). Commit.
