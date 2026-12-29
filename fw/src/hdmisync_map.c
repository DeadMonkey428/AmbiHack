#include <math.h>
#include <string.h>
#include "hdmisync_map.h"

// confirmed in Phase 0 with a quadrant test picture: row-major, row 0 = top, column 0 = left, RGB
const hs_format_t HS_FORMAT_DEFAULT = { 0, { 0, 1, 2 } };

// positions along an edge in 1/100 cell, so % positions stay exact (16 cells = 1600, 1 % = 16)
#define CELL 100

int hs_pixels(const hs_layout_t *l) {
	int n = 0;
	for (int i = 0; i < l->nsec && i < HS_MAX_SECTIONS; i++) n += l->sec[i].count;
	return n;
}

int hs_layout_valid(const hs_layout_t *l) {
	if (l->depth >= HS_GRID / 2) return -3;
	if (l->nsec > HS_MAX_SECTIONS) return -2;
	for (int i = 0; i < l->nsec; i++) {
		const hs_section_t *s = &l->sec[i];
		if (s->side > HS_DARK || s->order >= HS_ORDERS) return -2;
		if (s->side != HS_DARK && (s->from > 100 || s->to > 100 || s->from == s->to)) return -2;
	}
	return hs_pixels(l) > HS_MAX_PIXELS ? -1 : 0;
}

static const uint8_t *edge_cell(const hs_format_t *f, const uint8_t *frame, int side, int depth, int i) {
	int row = side == HS_SIDE_T ? depth : side == HS_SIDE_B ? HS_GRID - 1 - depth : i;
	int col = side == HS_SIDE_L ? depth : side == HS_SIDE_R ? HS_GRID - 1 - depth : i;
	return frame + (f->column_major ? col * HS_GRID + row : row * HS_GRID + col) * 3;
}

// n pixels over [lo, hi) in 1/100 cell: each takes the overlap-weighted average of the cells it covers.
// Positions are scaled by n so every boundary is an exact integer.
static void sample(const hs_format_t *f, const uint8_t *frame, int side, int lo, int hi, int reversed, int depth, int n,
		uint8_t *out) {
	int len = hi - lo;
	for (int i = 0; i < n; i++) {
		int a = lo * n + i * len, b = a + len;
		int sum[3] = { 0, 0, 0 }, wsum = 0;
		for (int c = a / (CELL * n); c < HS_GRID && c * CELL * n < b; c++) {
			int clo = c * CELL * n, chi = clo + CELL * n;
			int w = (b < chi ? b : chi) - (a > clo ? a : clo);
			const uint8_t *px = edge_cell(f, frame, side, depth, c);
			for (int ch = 0; ch < 3; ch++) sum[ch] += w * px[f->rgb_index[ch]];
			wsum += w;
		}
		uint8_t *o = out + 3 * (reversed ? n - 1 - i : i);
		for (int ch = 0; ch < 3; ch++) o[ch] = (uint8_t)((sum[ch] + wsum / 2) / wsum);
	}
}

int hs_map(const hs_layout_t *l, const hs_format_t *f, const uint8_t *frame, int frame_len, uint8_t *rgb_out) {
	return hs_map_bars(l, f, frame, frame_len, NULL, rgb_out);
}

int hs_map_bars(const hs_layout_t *l, const hs_format_t *f, const uint8_t *frame, int frame_len, const hs_bars_t *b,
		uint8_t *rgb_out) {
	int n = 0;
	if (frame_len != HS_FRAME_BYTES || hs_layout_valid(l) != 0) return -1;
	int v = b ? b->v : 0, h = b ? b->h : 0;
	for (int i = 0; i < l->nsec; i++) {
		const hs_section_t *s = &l->sec[i];
		uint8_t *o = rgb_out + 3 * n;
		if (s->side == HS_DARK) memset(o, 0, 3u * s->count);
		else {
			int vert = s->side == HS_SIDE_L || s->side == HS_SIDE_R;
			int in = vert ? h : v, trim = vert ? v : h;  // in: past the bars on this edge; trim: bars at the ends
			int rev = s->from > s->to, span = HS_GRID - 2 * trim;
			int lo = trim * CELL + (rev ? s->to : s->from) * span, hi = trim * CELL + (rev ? s->from : s->to) * span;
			sample(f, frame, s->side, lo, hi, rev, in > l->depth ? in : l->depth, s->count, o);
		}
		n += s->count;
	}
	return n;
}

// line k from an edge: rows for T/B, columns for L/R; cells within depth of the line's own ends are skipped (junk)
static int line_black(const hs_format_t *f, const uint8_t *frame, int side, int k, int depth) {
	for (int i = depth; i < HS_GRID - depth; i++) {
		const uint8_t *px = edge_cell(f, frame, side, k, i);
		if (px[0] >= HS_BARS_LEVEL || px[1] >= HS_BARS_LEVEL || px[2] >= HS_BARS_LEVEL) return 0;
	}
	return 1;
}

// first picture line from an edge, 0 if none of the lines from depth on is black
static int bar(const hs_format_t *f, const uint8_t *frame, int side, int depth) {
	int k = depth;
	while (k < HS_BARS_MAX && line_black(f, frame, side, k, depth)) k++;
	return k > depth ? k : 0;
}

void hs_bars_update(hs_bars_t *b, const hs_format_t *f, const uint8_t *frame, int depth) {
	int lit = 0;  // only inside depth, like line_black: the junk column is not black on a black frame
	for (int k = depth; k < HS_GRID - depth && !lit; k++) lit = !line_black(f, frame, HS_SIDE_T, k, depth);
	if (!lit) return;  // fade to black or no signal: tells nothing about the bars
	int t = bar(f, frame, HS_SIDE_T, depth), bo = bar(f, frame, HS_SIDE_B, depth);
	int le = bar(f, frame, HS_SIDE_L, depth), r = bar(f, frame, HS_SIDE_R, depth);
	uint8_t v = (uint8_t)(t < bo ? t : bo), h = (uint8_t)(le < r ? le : r);
	if (v == b->v && h == b->h) b->n = 0;
	else if (b->n && v == b->cand_v && h == b->cand_h) {
		if (++b->n >= HS_BARS_FRAMES) { b->v = v; b->h = h; b->n = 0; }
	} else { b->cand_v = v; b->cand_h = h; b->n = 1; }
}

void hs_wire(const hs_layout_t *l, const uint8_t *rgb, uint8_t *wire) {
	// wire byte k of a pixel carries RGB channel ORDER[order][k]
	static const uint8_t ORDER[HS_ORDERS][3] = { {0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0} };
	for (int i = 0; i < l->nsec; i++) {
		const uint8_t *o = ORDER[l->sec[i].order < HS_ORDERS ? l->sec[i].order : 0];
		for (int p = 0; p < l->sec[i].count; p++, rgb += 3, wire += 3)
			for (int k = 0; k < 3; k++) wire[k] = rgb[o[k]];
	}
}

void hs_section_gain(const hs_layout_t *l, const uint8_t *pct, uint8_t *rgb) {
	for (int i = 0; i < l->nsec; i++) {
		for (int p = 0; p < l->sec[i].count; p++, rgb += 3) {
			int m = rgb[0] > rgb[1] ? rgb[0] : rgb[1], mul = pct[i], div = 100;
			if (rgb[2] > m) m = rgb[2];
			if (m * mul > 255 * div) { mul = 255; div = m; }
			for (int c = 0; c < 3; c++) rgb[c] = (uint8_t)(rgb[c] * mul / div);
		}
	}
}

void hs_smooth(uint8_t *state, const uint8_t *in, int bytes, int k) {
	for (int i = 0; i < bytes; i++) {
		if (k <= 1) {
			state[i] = in[i];
			continue;
		}
		int d = in[i] - state[i], step = (d > 0 ? d + k / 2 : d - k / 2) / k;
		if (!step && d) step = d > 0 ? 1 : -1;  // else a rest below k/2 never fades: LEDs stay faintly lit on black
		state[i] = (uint8_t)(state[i] + step);
	}
}

void hs_curve(uint8_t lut[3][256], const uint8_t gain[3], int gamma10) {
	double g = gamma10 / 10.0;
	for (int v = 0; v < 256; v++) {
		double lin = pow(v / 255.0, g);
		for (int c = 0; c < 3; c++) lut[c][v] = (uint8_t)(lin * 255.0 * (gain[c] > 100 ? 100 : gain[c]) / 100.0 + 0.5);
	}
}
