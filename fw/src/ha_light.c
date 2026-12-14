#include <stdlib.h>
#include <string.h>
#include "ha_light.h"

const char *const HS_EFFECTS[HS_NEFFECTS] = { "HDMI sync", "Solid colour", "Running dot" };

// value after "key": (the key including its quotes, so "color" does not match "color_mode"); NULL if absent
static const char *value(const char *json, const char *key) {
	size_t n = strlen(key);
	for (const char *p = json; (p = strchr(p, '"')) != NULL; p++) {
		if (strncmp(p + 1, key, n) != 0 || p[n + 1] != '"') continue;
		p += n + 2;
		while (*p == ' ') p++;
		if (*p != ':') continue;
		p++;
		while (*p == ' ') p++;
		return p;
	}
	return NULL;
}

static int num(const char *json, const char *key, int lo, int hi) {
	const char *v = value(json, key);
	if (!v) return -1;
	long x = strtol(v, NULL, 10);
	return x < lo ? lo : x > hi ? hi : (int)x;
}

void hs_light_parse(const char *json, hs_light_cmd_t *c) {
	const char *v = value(json, "state");
	c->state = !v ? -1 : strncmp(v, "\"ON\"", 4) == 0 ? 1 : strncmp(v, "\"OFF\"", 5) == 0 ? 0 : -1;
	c->bright = num(json, "brightness", 0, 255);
	c->effect = -1;
	if ((v = value(json, "effect")) != NULL && *v == '"')
		for (int i = 0; i < HS_NEFFECTS; i++) {
			size_t n = strlen(HS_EFFECTS[i]);
			if (strncmp(v + 1, HS_EFFECTS[i], n) == 0 && v[n + 1] == '"') c->effect = i;
		}
	c->rgb = -1;
	if ((v = value(json, "color")) != NULL) {
		int r = num(v, "r", 0, 255), g = num(v, "g", 0, 255), b = num(v, "b", 0, 255);
		if (r >= 0 && g >= 0 && b >= 0) c->rgb = (int32_t)r << 16 | g << 8 | b;
	}
}
