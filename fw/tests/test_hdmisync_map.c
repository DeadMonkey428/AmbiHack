// Host tests for the HdmiSync mapping library. Build and run (from the AmbiHack repo root):
//   gcc -std=c99 -Wall -Wextra -Werror -Ifw/src fw/tests/test_hdmisync_map.c fw/src/hdmisync_map.c -lm -o /tmp/t && /tmp/t
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hdmisync_map.h"

static const hs_format_t F = { 0, { 0, 1, 2 } };  // row-major, RGB
static uint8_t frame[HS_FRAME_BYTES];
static uint8_t out[HS_MAX_PIXELS * 3];

static void cell(int row, int col, uint8_t r, uint8_t g, uint8_t b) {
	uint8_t *p = &frame[(row * HS_GRID + col) * 3];
	p[0] = r; p[1] = g; p[2] = b;
}
static void fill(uint8_t r, uint8_t g, uint8_t b) {
	for (int i = 0; i < HS_GRID * HS_GRID; i++) cell(i / HS_GRID, i % HS_GRID, r, g, b);
}
static hs_layout_t L0;  // empty layout, depth 0
static void add(hs_layout_t *l, int count, int side, int from, int to) {
	hs_section_t s = { (uint16_t)count, (uint8_t)side, (uint8_t)from, (uint8_t)to, HS_RGB };
	l->sec[l->nsec++] = s;
}
// stock 65" strip: left bottom->top, top left->right, right top->bottom
static hs_layout_t stock(void) {
	hs_layout_t l = L0;
	add(&l, 7, HS_SIDE_L, 100, 0);
	add(&l, 14, HS_SIDE_T, 0, 100);
	add(&l, 7, HS_SIDE_R, 0, 100);
	return l;
}
static int px(int i, int ch) { return out[i * 3 + ch]; }
static int dominant(int i) { return px(i, 0) > px(i, 1) && px(i, 0) > px(i, 2) ? 0 : px(i, 1) > px(i, 2) ? 1 : 2; }

static void test_solid_colour(void) {
	fill(10, 200, 30);
	hs_layout_t l = stock();
	assert(hs_pixels(&l) == 28);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 28);
	for (int i = 0; i < 28; i++) assert(px(i, 0) == 10 && px(i, 1) == 200 && px(i, 2) == 30);
}

static void test_stock_layout_edges(void) {
	fill(0, 0, 0);
	for (int r = 1; r < HS_GRID; r++) { cell(r, 0, 255, 0, 0); cell(r, 15, 0, 0, 255); }
	for (int c = 0; c < HS_GRID; c++) cell(0, c, 0, 255, 0);
	hs_layout_t l = stock();
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 28);
	for (int i = 0; i < 7; i++) assert(dominant(i) == 0);
	for (int i = 7; i < 21; i++) assert(dominant(i) == 1);
	for (int i = 21; i < 28; i++) assert(dominant(i) == 2);
}

// from > to runs the section backwards
static void test_direction(void) {
	fill(0, 0, 0);
	cell(15, 0, 255, 255, 255);  // bottom-left cell
	hs_layout_t up = L0, down = L0;
	add(&up, 8, HS_SIDE_L, 100, 0);
	add(&down, 8, HS_SIDE_L, 0, 100);
	assert(hs_map(&up, &F, frame, HS_FRAME_BYTES, out) == 8);
	assert(px(0, 0) > 100 && px(7, 0) == 0);
	assert(hs_map(&down, &F, frame, HS_FRAME_BYTES, out) == 8);
	assert(px(7, 0) > 100 && px(0, 0) == 0);
}

static void test_upsample(void) {
	fill(0, 0, 0);
	for (int c = 0; c < HS_GRID; c++) cell(0, c, c * 16, c * 16, c * 16);
	hs_layout_t l = L0;
	add(&l, 32, HS_SIDE_T, 0, 100);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 32);
	for (int k = 0; k < HS_GRID; k++) {
		assert(px(2 * k, 0) == k * 16);
		assert(px(2 * k + 1, 0) == k * 16);
	}
}

static void test_downsample(void) {
	fill(0, 0, 0);
	for (int c = 1; c < HS_GRID; c += 2) cell(0, c, 255, 255, 255);
	hs_layout_t l = L0;
	add(&l, 8, HS_SIDE_T, 0, 100);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 8);
	for (int i = 0; i < 8; i++) assert(px(i, 0) >= 127 && px(i, 0) <= 129);
}

// bottom with a gap in the centre: two sections running outwards from the stand
static void test_bottom_sections(void) {
	fill(0, 0, 0);
	for (int c = 0; c < 8; c++) cell(15, c, 255, 0, 0);
	for (int c = 8; c < HS_GRID; c++) cell(15, c, 0, 0, 255);
	hs_layout_t l = L0;
	add(&l, 3, HS_SIDE_B, 40, 0);
	add(&l, 3, HS_SIDE_B, 60, 100);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 6);
	for (int i = 0; i < 3; i++) assert(px(i, 0) == 255 && px(i, 2) == 0);
	for (int i = 3; i < 6; i++) assert(px(i, 0) == 0 && px(i, 2) == 255);
}

// a dark piece (behind the stand, overhang) stays black but keeps its place in the chain
static void test_dark_section(void) {
	fill(50, 60, 70);
	hs_layout_t l = L0;
	add(&l, 5, HS_DARK, 0, 0);
	add(&l, 4, HS_SIDE_T, 0, 100);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 9);
	for (int i = 0; i < 5; i++) assert(px(i, 0) == 0 && px(i, 1) == 0 && px(i, 2) == 0);
	for (int i = 5; i < 9; i++) assert(px(i, 0) == 50 && px(i, 1) == 60 && px(i, 2) == 70);
}

// a section shorter than one grid cell still samples the cell it sits in
static void test_short_section(void) {
	fill(0, 0, 0);
	cell(0, 0, 200, 0, 0);
	hs_layout_t l = L0;
	add(&l, 2, HS_SIDE_T, 0, 3);
	assert(hs_layout_valid(&l) == 0);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 2);
	assert(px(0, 0) == 200 && px(1, 0) == 200);
}

static void test_layout_invalid(void) {
	hs_layout_t l = L0;
	add(&l, 300, HS_SIDE_T, 0, 100);
	assert(hs_layout_valid(&l) == 0);
	add(&l, 1, HS_SIDE_L, 0, 100);
	assert(hs_layout_valid(&l) == -1);  // 301 pixels
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == -1);
	l = L0; add(&l, 4, HS_SIDE_T, 30, 30);
	assert(hs_layout_valid(&l) == -2);  // empty span
	l = L0; add(&l, 4, HS_SIDE_T, 0, 101);
	assert(hs_layout_valid(&l) == -2);  // past the side
	l = L0; add(&l, 4, HS_DARK + 1, 0, 100);
	assert(hs_layout_valid(&l) == -2);  // no such side
	l = L0; add(&l, 4, HS_SIDE_T, 0, 100); l.sec[0].order = HS_ORDERS;
	assert(hs_layout_valid(&l) == -2);  // no such colour order
	l = L0; add(&l, 4, HS_DARK, 30, 30);
	assert(hs_layout_valid(&l) == 0);   // a dark section has no span
	l = stock(); l.nsec = HS_MAX_SECTIONS + 1;
	assert(hs_layout_valid(&l) == -2);
	assert(hs_layout_valid(&L0) == 0);  // no sections: nothing to light
}

static void test_bad_length(void) {
	fill(1, 2, 3);
	hs_layout_t l = stock();
	memset(out, 0xAB, sizeof out);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES - 1, out) == -1);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES + 1, out) == -1);
	for (size_t i = 0; i < sizeof out; i++) assert(out[i] == 0xAB);
}

static void test_smooth(void) {
	uint8_t s = 0, in = 100;
	hs_smooth(&s, &in, 1, 4);
	assert(s == 25);
	s = 100; in = 0;
	hs_smooth(&s, &in, 1, 4);
	assert(s == 75);
	s = 0; in = 100;
	hs_smooth(&s, &in, 1, 1);
	assert(s == 100);
	// fading to black must reach 0 (and back up to the target), for any smoothing 1..20
	for (int k = 1; k <= 20; k++) {
		s = 255; in = 0;
		for (int i = 0; i < 300; i++) hs_smooth(&s, &in, 1, k);
		assert(s == 0);
		in = 255;
		for (int i = 0; i < 300; i++) hs_smooth(&s, &in, 1, k);
		assert(s == 255);
	}
}

// depth = cells in from the screen edge: the box's ESP32 sends junk in column 15 and a dim column 0
static void test_depth(void) {
	fill(0, 0, 0);
	for (int r = 0; r < HS_GRID; r++) { cell(r, 15, 255, 255, 255); cell(r, 14, 0, 0, 255); cell(r, 1, 255, 0, 0); }
	for (int c = 0; c < HS_GRID; c++) cell(1, c, 0, 255, 0);
	hs_layout_t l = stock();
	l.depth = 1;
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 28);
	for (int i = 0; i < 7; i++) assert(dominant(i) == 0);    // left: column 1
	for (int i = 7; i < 21; i++) assert(dominant(i) == 1);   // top: row 1
	for (int i = 21; i < 28; i++) assert(dominant(i) == 2);  // right: column 14, not the white column 15
	l.depth = 8;
	assert(hs_layout_valid(&l) == -3);  // past the centre
}

// wire bytes follow each section's colour order (a mixed strip: stock BRG, then an appended GRB strip)
static void test_wire_order(void) {
	hs_layout_t l = L0;
	add(&l, 1, HS_SIDE_T, 0, 50);
	add(&l, 1, HS_SIDE_T, 50, 100);
	l.sec[0].order = HS_BRG;
	l.sec[1].order = HS_GRB;
	const uint8_t rgb[6] = { 1, 2, 3, 1, 2, 3 };
	uint8_t w[6];
	hs_wire(&l, rgb, w);
	const uint8_t want[6] = { 3, 1, 2, 2, 1, 3 };
	assert(memcmp(w, want, 6) == 0);
	static const uint8_t all[HS_ORDERS][3] = { {1, 2, 3}, {1, 3, 2}, {2, 1, 3}, {2, 3, 1}, {3, 1, 2}, {3, 2, 1} };
	hs_layout_t one = L0;
	add(&one, 1, HS_SIDE_T, 0, 100);
	for (int o = 0; o < HS_ORDERS; o++) {
		one.sec[0].order = (uint8_t)o;
		hs_wire(&one, rgb, w);
		assert(memcmp(w, all[o], 3) == 0);
	}
}

// 21:9 film on a 16:9 screen: rows 0-1 and 14-15 black, picture red; column 15 is the ESP32's junk
static void letterbox(void) {
	fill(255, 0, 0);
	for (int c = 0; c < HS_GRID; c++) { cell(0, c, 0, 0, 0); cell(1, c, 0, 0, 0); cell(14, c, 0, 0, 0); cell(15, c, 0, 0, 0); }
	for (int r = 0; r < HS_GRID; r++) cell(r, 15, 200, 0, 200);
}
static hs_bars_t feed(int frames, int depth) {
	hs_bars_t b = { 0, 0, 0, 0, 0 };
	for (int i = 0; i < frames; i++) hs_bars_update(&b, &F, frame, depth);
	return b;
}

static void test_bars_letterbox_needs_steady_frames(void) {
	letterbox();
	hs_bars_t b = feed(HS_BARS_FRAMES - 1, 1);
	assert(b.v == 0 && b.h == 0);
	hs_bars_update(&b, &F, frame, 1);
	assert(b.v == 2 && b.h == 0);
}

static void test_bars_map_skips_the_bars(void) {
	letterbox();
	hs_bars_t b = feed(HS_BARS_FRAMES, 1);
	hs_layout_t l = stock();
	l.depth = 1;
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 28);
	assert(px(10, 0) == 0);  // top samples a bar row: black
	assert(hs_map_bars(&l, &F, frame, HS_FRAME_BYTES, &b, out) == 28);
	// sides too; pixel 20 (top, far right) also covers junk column 15, as without bars
	for (int i = 0; i < 28; i++) assert(i == 20 || (px(i, 0) == 255 && px(i, 1) == 0 && px(i, 2) == 0));
}

static void test_bars_pillarbox(void) {
	fill(0, 255, 0);
	for (int r = 0; r < HS_GRID; r++) { cell(r, 0, 0, 0, 0); cell(r, 1, 0, 0, 0); cell(r, 14, 0, 0, 0); cell(r, 15, 90, 0, 90); }
	hs_bars_t b = feed(HS_BARS_FRAMES, 1);
	assert(b.v == 0 && b.h == 2);
	hs_layout_t l = stock();
	l.depth = 1;
	assert(hs_map_bars(&l, &F, frame, HS_FRAME_BYTES, &b, out) == 28);
	for (int i = 0; i < 28; i++) assert(px(i, 1) == 255 && px(i, 0) == 0);
}

static void test_bars_only_one_side_is_not_a_bar(void) {
	fill(255, 0, 0);
	for (int c = 0; c < HS_GRID; c++) { cell(0, c, 0, 0, 0); cell(1, c, 0, 0, 0); }  // dark sky, bright ground
	hs_bars_t b = feed(3 * HS_BARS_FRAMES, 1);
	assert(b.v == 0 && b.h == 0);
}

static void test_bars_black_frame_keeps_state(void) {
	letterbox();
	hs_bars_t b = feed(HS_BARS_FRAMES, 1);
	fill(0, 0, 0);  // fade to black / no signal; the junk column stays lit
	for (int r = 0; r < HS_GRID; r++) cell(r, 15, 200, 0, 200);
	for (int i = 0; i < 3 * HS_BARS_FRAMES; i++) hs_bars_update(&b, &F, frame, 1);
	assert(b.v == 2);
	fill(255, 0, 0);  // full-screen picture again
	for (int i = 0; i < HS_BARS_FRAMES; i++) hs_bars_update(&b, &F, frame, 1);
	assert(b.v == 0);
}

static void test_bars_capped(void) {
	fill(0, 0, 0);
	for (int c = 0; c < HS_GRID; c++) { cell(7, c, 255, 0, 0); cell(8, c, 255, 0, 0); }  // thin stripe in the middle
	hs_bars_t b = feed(HS_BARS_FRAMES, 1);
	assert(b.v == HS_BARS_MAX);
}

static void test_curve(void) {
	uint8_t lut[3][256];
	uint8_t full[3] = { 100, 100, 100 };
	hs_curve(lut, full, 10);  // gamma 1.0, 100 %: unchanged
	for (int v = 0; v < 256; v++) for (int c = 0; c < 3; c++) assert(lut[c][v] == v);
	hs_curve(lut, full, 22);  // gamma 2.2: ends fixed, middle darker, monotonic
	for (int c = 0; c < 3; c++) {
		assert(lut[c][0] == 0 && lut[c][255] == 255);
		assert(lut[c][128] == 56);  // 255 * 0.502^2.2 = 55.9
		for (int v = 0; v < 255; v++) assert(lut[c][v] <= lut[c][v + 1]);
	}
	uint8_t warm[3] = { 100, 80, 50 };  // white balance scales each channel
	hs_curve(lut, warm, 10);
	assert(lut[0][255] == 255 && lut[1][255] == 204 && lut[2][255] == 128 && lut[2][0] == 0);
}

static void test_section_gain(void) {
	hs_layout_t l = { 3, 0, { { 1, HS_SIDE_L, 0, 100, HS_RGB }, { 1, HS_SIDE_T, 0, 100, HS_RGB }, { 3, HS_SIDE_R, 0, 100, HS_RGB } } };
	const uint8_t pct[HS_MAX_SECTIONS] = { 100, 50, 200 };
	uint8_t p[] = { 10, 20, 255,  100, 200, 0,  10, 20, 30,  200, 100, 0,  0, 0, 0 };
	// third section: doubled; a pixel without room keeps its hue and stops at 255; black stays black
	const uint8_t want[] = { 10, 20, 255,  50, 100, 0,  20, 40, 60,  255, 127, 0,  0, 0, 0 };
	hs_section_gain(&l, pct, p);
	assert(memcmp(p, want, sizeof want) == 0);
}

int main(void) {
	test_solid_colour();
	test_stock_layout_edges();
	test_direction();
	test_upsample();
	test_downsample();
	test_bottom_sections();
	test_dark_section();
	test_short_section();
	test_layout_invalid();
	test_bad_length();
	test_smooth();
	test_depth();
	test_wire_order();
	test_bars_letterbox_needs_steady_frames();
	test_bars_map_skips_the_bars();
	test_bars_pillarbox();
	test_bars_only_one_side_is_not_a_bar();
	test_bars_black_frame_keeps_state();
	test_bars_capped();
	test_curve();
	test_section_gain();
	puts("hdmisync_map: all tests passed");
	return 0;
}
