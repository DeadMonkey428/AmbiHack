// Home Assistant MQTT light (JSON schema): parses the command payload HA sends to .../light/set.
#ifndef HA_LIGHT_H
#define HA_LIGHT_H

#include <stdint.h>

#define HS_NEFFECTS 3
extern const char *const HS_EFFECTS[HS_NEFFECTS];  // "HDMI sync", "Solid colour", "Running dot"

typedef struct {
	int state;    // 1 ON, 0 OFF, -1 absent
	int bright;   // 0..255, -1 absent
	int effect;   // index into HS_EFFECTS, -1 absent or unknown
	int32_t rgb;  // 0xRRGGBB, -1 absent
} hs_light_cmd_t;

// Fields HA did not send stay -1. Not a full JSON parser: it looks up the flat keys HA uses.
void hs_light_parse(const char *json, hs_light_cmd_t *c);

#endif
