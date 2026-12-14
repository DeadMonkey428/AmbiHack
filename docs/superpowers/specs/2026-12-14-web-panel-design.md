# Web panel v2: strip sections, live preview, test patterns, password

## Why
The strip will be extended for 43" and 75" TVs, possibly with a different strip type appended. Today's layout
(5 fixed parts, one colour order, numbers-only page) cannot describe that, and the page shows nothing about where
a segment lands.

## Approaches (user picked B)
- A: add offset, skip ranges and colour order to the 5-part model. Small change, but a mixed strip with two colour
  orders does not fit.
- **B: strip = chain of sections.** Each section has a pixel count, a screen side (or dark), from/to in % along that
  side and a colour order. Covers extension, mixed strips, any start point, direction and skipped pieces.
- C: place every LED on the picture by hand. Most freedom; tedious for 150+ LEDs and a much bigger page.

## Design
**Mapping library (`fw/src/hdmisync_map.*`, host-tested)**
- `hs_layout_t` = `depth` + up to 12 sections `{count, side (L/T/R/B/dark), from %, to %, order}`. Positions in screen
  coordinates: on L and R 0 % = top, 100 % = bottom; on T and B 0 % = left, 100 % = right. from > to runs backwards.
- Up to 300 pixels in total (the stock BK app's cap). Dark sections output black.
- `hs_wire()` turns RGB pixels into bytes on the wire, per section colour order (RGB, RBG, GRB, GBR, BRG, BGR).
- Replaces the old parts, insets and ccw. Default = stock 65" strip: L 7 px 100→0, T 14 px 0→100, R 7 px 0→100, BRG.

**Firmware (`fw/c3/src/main.cpp`)**
- Settings stored under a new key; loading reads up to the stored size into the defaults, so fields appended later
  keep the saved values. New fields go at the end only.
- Changes apply live; "Save" writes flash.
- Test patterns from the page (fill colour, one pixel, running dot, section ends) expire after 15 s. Serial `fill`
  stays, without expiry.
- One static page plus a small API: `GET /api/cfg` (JSON), `POST /api/cfg` (apply, `save=1` stores),
  `GET /api/live` (binary: frame + pixel colours, polled a few times a second), `POST /api/test`, `POST /api/pw`,
  `POST /wifi`, `POST /update`.
- LED type is a preset list on the page that fills the four timing fields (WS2811 box, WS2812B, custom). One data
  line = one timing for the whole chain.
- Password (8+ characters, optional): protects the setup access point (WPA2) and every page (HTTP basic auth,
  user `ambihack`). Serial `pw off` clears it (physical access = recovery).

**Page**
- Live preview: the 16 x 16 frame with the pixels drawn around it; click a pixel to light it on the strip.
- Section table (add, remove, move up/down), depth, output, LED type and timing, test buttons, export/import of the
  settings as a JSON file, Wi-Fi, password, firmware update.

## Not included
TV profiles (export/import covers moving), colour/white-balance tuning, RGBW strips, music and scenes.

## Constraints
- Same voltage as the box's power supply for any appended strip; one timing for the whole chain.
- Preview polls slowly with a binary response: web and LED output share one loop.
