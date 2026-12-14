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
	int n = 0;
	if (frame_len != HS_FRAME_BYTES || hs_layout_valid(l) != 0) return -1;
	for (int i = 0; i < l->nsec; i++) {
		const hs_section_t *s = &l->sec[i];
		uint8_t *o = rgb_out + 3 * n;
		if (s->side == HS_DARK) memset(o, 0, 3u * s->count);
		else {
			int rev = s->from > s->to;
			int lo = (rev ? s->to : s->from) * HS_GRID, hi = (rev ? s->from : s->to) * HS_GRID;
			sample(f, frame, s->side, lo, hi, rev, l->depth, s->count, o);
		}
		n += s->count;
	}
	return n;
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

void hs_smooth(uint8_t *state, const uint8_t *in, int bytes, int k) {
	for (int i = 0; i < bytes; i++) {
		if (k <= 1) {
			state[i] = in[i];
			continue;
		}
		int d = in[i] - state[i];
		state[i] = (uint8_t)(state[i] + (d > 0 ? d + k / 2 : d - k / 2) / k);
	}
}
