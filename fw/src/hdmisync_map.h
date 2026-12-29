// HdmiSync mapping: turns the ESP32's 16 x 16 RGB thumbnail into per-pixel colours for a strip of any layout.
// Pure C, no platform dependencies (host-tested in fw/tests/).
#ifndef HDMISYNC_MAP_H
#define HDMISYNC_MAP_H

#include <stdint.h>

#define HS_GRID 16
#define HS_FRAME_BYTES (HS_GRID * HS_GRID * 3)
#define HS_MAX_PIXELS 300   // the stock BK app's cap
#define HS_MAX_SECTIONS 12

enum { HS_SIDE_L, HS_SIDE_T, HS_SIDE_R, HS_SIDE_B, HS_DARK };      // HS_DARK: piece that stays black
enum { HS_RGB, HS_RBG, HS_GRB, HS_GBR, HS_BRG, HS_BGR, HS_ORDERS };  // byte order on the wire

// One piece of the strip, in chain order. from/to in % along the side in screen coordinates:
// on L and R 0 = top, 100 = bottom; on T and B 0 = left, 100 = right. from > to runs backwards.
typedef struct {
	uint16_t count;  // pixels (driver ICs)
	uint8_t side;    // HS_SIDE_* or HS_DARK
	uint8_t from, to;
	uint8_t order;   // HS_RGB..HS_BGR
} hs_section_t;

typedef struct {
	uint8_t nsec;   // sections used
	uint8_t depth;  // cells in from the screen edge to sample (0..7); the box's ESP32 sends junk in column 15
	hs_section_t sec[HS_MAX_SECTIONS];
} hs_layout_t;

typedef struct {
	uint8_t column_major;  // 0: cell (row, col) at (row * 16 + col) * 3
	uint8_t rgb_index[3];  // byte offset of R, G, B inside a cell
} hs_format_t;

extern const hs_format_t HS_FORMAT_DEFAULT;

// 0 ok, -1 more than HS_MAX_PIXELS, -2 a bad section (side, order, span, count of sections), -3 depth past the centre
int hs_layout_valid(const hs_layout_t *l);
// total pixels in the chain
int hs_pixels(const hs_layout_t *l);
// pixels written to rgb_out (3 bytes each, RGB), or -1 if frame_len != HS_FRAME_BYTES or the layout is invalid
int hs_map(const hs_layout_t *l, const hs_format_t *f, const uint8_t *frame, int frame_len, uint8_t *rgb_out);
// Black bars (letterbox / pillarbox). v: bar rows at top and bottom, h: bar columns left and right (0 = none).
// A line is black when every channel of every cell is below HS_BARS_LEVEL; bars must be on both opposite sides;
// a change needs HS_BARS_FRAMES frames in a row (as in the stock BK app); all-black frames change nothing.
#define HS_BARS_LEVEL 30
#define HS_BARS_FRAMES 20
#define HS_BARS_MAX 4
typedef struct { uint8_t v, h; uint8_t cand_v, cand_h, n; } hs_bars_t;
void hs_bars_update(hs_bars_t *b, const hs_format_t *f, const uint8_t *frame, int depth);
// hs_map that samples inside the bars: edges move in past them and the side ranges shrink to the picture.
// b == NULL: same as hs_map.
int hs_map_bars(const hs_layout_t *l, const hs_format_t *f, const uint8_t *frame, int frame_len, const hs_bars_t *b,
		uint8_t *rgb_out);
// RGB pixels -> bytes on the wire in each section's colour order (hs_pixels(l) * 3 bytes)
void hs_wire(const hs_layout_t *l, const uint8_t *rgb, uint8_t *wire);
// brightness per section, in place: pixel * pct[section] / 100 (0..255 %). A pixel that would pass 255 is scaled to
// just fit, so it keeps its hue.
void hs_section_gain(const hs_layout_t *l, const uint8_t *pct, uint8_t *rgb);
// colour curve per channel: lut[c][v] = 255 * (v / 255)^(gamma10 / 10) * gain[c] / 100 (gain 0..100 %, gamma10 10..30)
void hs_curve(uint8_t lut[3][256], const uint8_t gain[3], int gamma10);
// state += (in - state) / k per byte; k <= 1 copies
void hs_smooth(uint8_t *state, const uint8_t *in, int bytes, int k);

#endif
