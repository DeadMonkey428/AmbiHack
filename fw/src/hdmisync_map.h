// HdmiSync mapping: turns the ESP32's 16 x 16 RGB thumbnail into per-segment colours
// for a strip of any layout. Pure C, no OpenBeken dependencies (host-tested in fw/tests/).
#ifndef HDMISYNC_MAP_H
#define HDMISYNC_MAP_H

#include <stdint.h>

#define HS_GRID 16
#define HS_FRAME_BYTES (HS_GRID * HS_GRID * 3)
#define HS_MAX_SEGMENTS 150

// strip parts in physical order, clockwise from the bottom centre
enum { HS_BL, HS_LEFT, HS_TOP, HS_RIGHT, HS_BR, HS_PARTS };
enum { HS_SIDE_L, HS_SIDE_T, HS_SIDE_R, HS_SIDE_B, HS_SIDES };

typedef struct {
	uint8_t count[HS_PARTS];        // segments per part, 0 allowed
	uint8_t ccw;                    // 1 = strip runs the other way round: output reversed
	uint8_t inset_start[HS_SIDES];  // % cut at the start corner of L/T/R; for B: % cut at both corners
	uint8_t inset_end[HS_SIDES];    // % cut at the end corner of L/T/R; for B: centre gap width in %
	uint8_t depth;                  // cells in from the screen edge to sample (0..7); the box's ESP32 sends junk in column 15
} hs_layout_t;

typedef struct {
	uint8_t column_major;  // 0: cell (row, col) at (row * 16 + col) * 3
	uint8_t rgb_index[3];  // byte offset of R, G, B inside a cell
} hs_format_t;

extern const hs_format_t HS_FORMAT_DEFAULT;

// 0 ok, -1 more than HS_MAX_SEGMENTS, -2 an inset leaves less than one cell on a used side, -3 depth past the centre
int hs_layout_valid(const hs_layout_t *l);
// segments written to rgb_out (3 bytes each, RGB), or -1 if frame_len != HS_FRAME_BYTES or the layout is invalid
int hs_map(const hs_layout_t *l, const hs_format_t *f, const uint8_t *frame, int frame_len, uint8_t *rgb_out);
// state += (in - state) / k per byte; k <= 1 copies
void hs_smooth(uint8_t *state, const uint8_t *in, int bytes, int k);

#endif
