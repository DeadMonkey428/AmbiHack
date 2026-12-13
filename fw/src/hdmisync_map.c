#include <string.h>
#include "hdmisync_map.h"

// confirmed in Phase 0 with a quadrant test picture: row-major, row 0 = top, column 0 = left, RGB
const hs_format_t HS_FORMAT_DEFAULT = { 0, { 0, 1, 2 } };

// positions along an edge in 1/100 cell, so insets in % stay exact (16 cells = 1600)
#define CELL 100
#define EDGE (HS_GRID * CELL)

typedef struct {
	int side;      // which screen edge
	int lo, hi;    // sampled span in screen order (left->right, top->bottom), 1/100 cell
	int reversed;  // strip runs against screen order on this part
} part_span_t;

static void part_spans(const hs_layout_t *l, part_span_t s[HS_PARTS]) {
	int corner = l->inset_start[HS_SIDE_B] * HS_GRID;  // % of 16 cells in 1/100 cell
	int halfgap = l->inset_end[HS_SIDE_B] * HS_GRID / 2;
	// clockwise from the bottom centre: BL leftwards, LEFT upwards, TOP rightwards, RIGHT downwards, BR leftwards
	s[HS_BL] = (part_span_t){ HS_SIDE_B, corner, EDGE / 2 - halfgap, 1 };
	s[HS_LEFT] = (part_span_t){ HS_SIDE_L, l->inset_end[HS_SIDE_L] * HS_GRID, EDGE - l->inset_start[HS_SIDE_L] * HS_GRID, 1 };
	s[HS_TOP] = (part_span_t){ HS_SIDE_T, l->inset_start[HS_SIDE_T] * HS_GRID, EDGE - l->inset_end[HS_SIDE_T] * HS_GRID, 0 };
	s[HS_RIGHT] = (part_span_t){ HS_SIDE_R, l->inset_start[HS_SIDE_R] * HS_GRID, EDGE - l->inset_end[HS_SIDE_R] * HS_GRID, 0 };
	s[HS_BR] = (part_span_t){ HS_SIDE_B, EDGE / 2 + halfgap, EDGE - corner, 1 };
}

int hs_layout_valid(const hs_layout_t *l) {
	part_span_t s[HS_PARTS];
	int total = 0;
	if (l->depth >= HS_GRID / 2) return -3;
	part_spans(l, s);
	for (int p = 0; p < HS_PARTS; p++) {
		total += l->count[p];
		if (l->count[p] && s[p].hi - s[p].lo < CELL) return -2;
	}
	return total > HS_MAX_SEGMENTS ? -1 : 0;
}

static const uint8_t *edge_cell(const hs_format_t *f, const uint8_t *frame, int side, int depth, int i) {
	int row = side == HS_SIDE_T ? depth : side == HS_SIDE_B ? HS_GRID - 1 - depth : i;
	int col = side == HS_SIDE_L ? depth : side == HS_SIDE_R ? HS_GRID - 1 - depth : i;
	return frame + (f->column_major ? col * HS_GRID + row : row * HS_GRID + col) * 3;
}

// n segments over [lo, hi): each takes the overlap-weighted average of the cells it covers.
// Positions are scaled by n so every boundary is an exact integer.
static void sample(const hs_format_t *f, const uint8_t *frame, const part_span_t *s, int depth, int n, uint8_t *out) {
	int len = s->hi - s->lo;
	for (int i = 0; i < n; i++) {
		int lo = s->lo * n + i * len, hi = lo + len;
		int sum[3] = { 0, 0, 0 }, wsum = 0;
		for (int c = lo / (CELL * n); c < HS_GRID && c * CELL * n < hi; c++) {
			int clo = c * CELL * n, chi = clo + CELL * n;
			int w = (hi < chi ? hi : chi) - (lo > clo ? lo : clo);
			const uint8_t *px = edge_cell(f, frame, s->side, depth, c);
			for (int ch = 0; ch < 3; ch++) sum[ch] += w * px[f->rgb_index[ch]];
			wsum += w;
		}
		uint8_t *o = out + 3 * (s->reversed ? n - 1 - i : i);
		for (int ch = 0; ch < 3; ch++) o[ch] = (uint8_t)((sum[ch] + wsum / 2) / wsum);
	}
}

int hs_map(const hs_layout_t *l, const hs_format_t *f, const uint8_t *frame, int frame_len, uint8_t *rgb_out) {
	part_span_t s[HS_PARTS];
	int n = 0;
	if (frame_len != HS_FRAME_BYTES || hs_layout_valid(l) != 0) return -1;
	part_spans(l, s);
	for (int p = 0; p < HS_PARTS; p++) {
		sample(f, frame, &s[p], l->depth, l->count[p], rgb_out + 3 * n);
		n += l->count[p];
	}
	if (l->ccw) {
		for (int a = 0, b = n - 1; a < b; a++, b--) {
			uint8_t t[3];
			memcpy(t, rgb_out + 3 * a, 3);
			memcpy(rgb_out + 3 * a, rgb_out + 3 * b, 3);
			memcpy(rgb_out + 3 * b, t, 3);
		}
	}
	return n;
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
