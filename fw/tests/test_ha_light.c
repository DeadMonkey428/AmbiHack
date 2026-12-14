// Host tests for the Home Assistant light command parser (fw/src/ha_light.c). Run with fw/test.sh.
#include <assert.h>
#include <stdio.h>
#include "ha_light.h"

static hs_light_cmd_t parse(const char *s) {
	hs_light_cmd_t c;
	hs_light_parse(s, &c);
	return c;
}

int main(void) {
	hs_light_cmd_t c = parse("{\"state\":\"OFF\"}");
	assert(c.state == 0 && c.bright < 0 && c.effect < 0 && c.rgb < 0);

	c = parse("{\"state\": \"ON\", \"brightness\": 128}");
	assert(c.state == 1 && c.bright == 128 && c.effect < 0 && c.rgb < 0);

	c = parse("{\"state\":\"ON\",\"color\":{\"r\":255,\"g\":16,\"b\":1}}");
	assert(c.state == 1 && c.rgb == 0xFF1001);

	c = parse("{\"state\":\"ON\",\"color_mode\":\"rgb\",\"effect\":\"Running dot\"}");  // color_mode is not color
	assert(c.rgb < 0 && c.effect == 2);

	c = parse("{\"state\":\"ON\",\"effect\":\"HDMI sync\"}");
	assert(c.effect == 0);
	c = parse("{\"state\":\"ON\",\"effect\":\"Disco\"}");
	assert(c.effect < 0);  // unknown effect: ignored

	c = parse("{\"brightness\":999}");
	assert(c.state < 0 && c.bright == 255);  // clamped
	c = parse("{\"brightness\":-5}");
	assert(c.bright == 0);

	c = parse("garbage");
	assert(c.state < 0 && c.bright < 0 && c.effect < 0 && c.rgb < 0);

	assert(HS_NEFFECTS == 3);
	puts("ha_light: all tests passed");
	return 0;
}
