// Host tests for the HdmiSync mapping library. Build and run (from the AmbiHack repo root):
//   gcc -std=c99 -Wall -Wextra -Werror -Ifw/src fw/tests/test_hdmisync_map.c fw/src/hdmisync_map.c -o /tmp/t && /tmp/t
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hdmisync_map.h"

static const hs_format_t F = { 0, { 0, 1, 2 } };  // row-major, RGB
static uint8_t frame[HS_FRAME_BYTES];
static uint8_t out[HS_MAX_SEGMENTS * 3];

static void cell(int row, int col, uint8_t r, uint8_t g, uint8_t b) {
	uint8_t *p = &frame[(row * HS_GRID + col) * 3];
	p[0] = r; p[1] = g; p[2] = b;
}
static void fill(uint8_t r, uint8_t g, uint8_t b) {
	for (int i = 0; i < HS_GRID * HS_GRID; i++) cell(i / HS_GRID, i % HS_GRID, r, g, b);
}
static hs_layout_t layout(int bl, int l, int t, int r, int br) {
	hs_layout_t x;
	memset(&x, 0, sizeof x);
	x.count[HS_BL] = bl; x.count[HS_LEFT] = l; x.count[HS_TOP] = t; x.count[HS_RIGHT] = r; x.count[HS_BR] = br;
	return x;
}
static int px(int i, int ch) { return out[i * 3 + ch]; }
static int dominant(int i) { return px(i, 0) > px(i, 1) && px(i, 0) > px(i, 2) ? 0 : px(i, 1) > px(i, 2) ? 1 : 2; }

static void test_solid_colour(void) {
	fill(10, 200, 30);
	hs_layout_t l = layout(0, 7, 14, 7, 0);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 28);
	for (int i = 0; i < 28; i++) assert(px(i, 0) == 10 && px(i, 1) == 200 && px(i, 2) == 30);
}

static void test_stock_layout_edges(void) {
	fill(0, 0, 0);
	for (int r = 1; r < HS_GRID; r++) { cell(r, 0, 255, 0, 0); cell(r, 15, 0, 0, 255); }
	for (int c = 0; c < HS_GRID; c++) cell(0, c, 0, 255, 0);
	hs_layout_t l = layout(0, 7, 14, 7, 0);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 28);
	for (int i = 0; i < 7; i++) assert(dominant(i) == 0);
	for (int i = 7; i < 21; i++) assert(dominant(i) == 1);
	for (int i = 21; i < 28; i++) assert(dominant(i) == 2);
}

static void test_direction(void) {
	fill(0, 0, 0);
	cell(15, 0, 255, 255, 255);  // bottom-left cell
	hs_layout_t l = layout(0, 8, 16, 8, 0);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 32);
	assert(px(0, 0) > 100 && px(31, 0) == 0);
	l.ccw = 1;
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 32);
	assert(px(31, 0) > 100 && px(0, 0) == 0);
}

static void test_upsample(void) {
	fill(0, 0, 0);
	for (int c = 0; c < HS_GRID; c++) cell(0, c, c * 16, c * 16, c * 16);
	hs_layout_t l = layout(0, 16, 32, 16, 0);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 64);
	for (int k = 0; k < HS_GRID; k++) {
		assert(px(16 + 2 * k, 0) == k * 16);
		assert(px(16 + 2 * k + 1, 0) == k * 16);
	}
}

static void test_downsample(void) {
	fill(0, 0, 0);
	for (int c = 1; c < HS_GRID; c += 2) cell(0, c, 255, 255, 255);
	hs_layout_t l = layout(0, 4, 8, 4, 0);
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 16);
	for (int i = 4; i < 12; i++) assert(px(i, 0) >= 127 && px(i, 0) <= 129);
}

static void test_bottom_parts(void) {
	fill(0, 0, 0);
	for (int c = 0; c < 8; c++) cell(15, c, 255, 0, 0);
	for (int c = 8; c < HS_GRID; c++) cell(15, c, 0, 0, 255);
	hs_layout_t l = layout(3, 7, 14, 7, 3);
	l.inset_end[HS_SIDE_B] = 20;  // centre gap
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 34);
	for (int i = 0; i < 3; i++) assert(px(i, 0) == 255 && px(i, 2) == 0);
	for (int i = 31; i < 34; i++) assert(px(i, 0) == 0 && px(i, 2) == 255);
}

static void test_layout_invalid(void) {
	fill(1, 2, 3);
	hs_layout_t big = layout(0, 40, 71, 40, 0);  // 151
	assert(hs_layout_valid(&big) == -1);
	assert(hs_map(&big, &F, frame, HS_FRAME_BYTES, out) == -1);
	hs_layout_t empty = layout(0, 7, 14, 7, 0);
	empty.inset_start[HS_SIDE_L] = 50;
	empty.inset_end[HS_SIDE_L] = 50;
	assert(hs_layout_valid(&empty) == -2);
	assert(hs_map(&empty, &F, frame, HS_FRAME_BYTES, out) == -1);
	hs_layout_t ok = layout(0, 7, 14, 7, 0);
	assert(hs_layout_valid(&ok) == 0);
}

static void test_bad_length(void) {
	fill(1, 2, 3);
	hs_layout_t l = layout(0, 7, 14, 7, 0);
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
}

// depth = cells in from the screen edge: the box's ESP32 sends junk in column 15 and a dim column 0
static void test_depth(void) {
	fill(0, 0, 0);
	for (int r = 0; r < HS_GRID; r++) { cell(r, 15, 255, 255, 255); cell(r, 14, 0, 0, 255); cell(r, 1, 255, 0, 0); }
	for (int c = 0; c < HS_GRID; c++) cell(1, c, 0, 255, 0);
	hs_layout_t l = layout(0, 7, 14, 7, 0);
	l.depth = 1;
	assert(hs_map(&l, &F, frame, HS_FRAME_BYTES, out) == 28);
	for (int i = 0; i < 7; i++) assert(dominant(i) == 0);    // left: column 1
	for (int i = 7; i < 21; i++) assert(dominant(i) == 1);   // top: row 1
	for (int i = 21; i < 28; i++) assert(dominant(i) == 2);  // right: column 14, not the white column 15
	l.depth = 8;
	assert(hs_layout_valid(&l) != 0);  // past the centre
}

int main(void) {
	test_solid_colour();
	test_stock_layout_edges();
	test_direction();
	test_upsample();
	test_downsample();
	test_bottom_parts();
	test_layout_invalid();
	test_bad_length();
	test_smooth();
	test_depth();
	puts("hdmisync_map: all tests passed");
	return 0;
}
