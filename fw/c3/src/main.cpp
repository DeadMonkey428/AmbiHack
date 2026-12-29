// AmbiHack: ESP32-C3/S3 in place of the sync box's Tuya CBU.
// SPI slave (one frame per CS low period) -> hs_map (strip sections) -> smoothing, brightness -> per-section colour
// order -> WS2811 over RMT (inverted). Settings and live preview on a web page (page.h), stored in flash.
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <DNSServer.h>
#include <Update.h>
#include <Preferences.h>
#include "driver/spi_slave.h"
#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "mqtt_client.h"
extern "C" {
#include "../../src/hdmisync_map.h"
#include "../../src/ha_light.h"
}
#include "page.h"

#define FW_VERSION "2026.12.14"

// pins (same numbers on C3 and S3): on the C3 these are the SPI2 IOMUX pins for the ESP32's bus, any free pins for the strip; avoid strapping pins 2, 8, 9
#define PIN_SCLK 6
#define PIN_MOSI 7
#define PIN_CS 10
#define PIN_LED 5      // into the box's inverting NOR gate (old CBU P0)
#define PIN_LED_EN 4   // old CBU P8: the stock app drives it LOW = strip on (docs/findings.md)
#define SPI_MODE 1     // stock BK: "spi slave dma init: mode:1"
#define RX_BUF 1024    // > one frame: a longer burst shows up as a wrong length instead of being cut to size
#define RMT_HZ 20000000
#define CFG_KEY "cfg2" // v2 = section layout; the old "cfg" blob is ignored

// Stored as one blob. Append new fields at the end only: an older, shorter blob loads into the defaults.
struct Settings {
	hs_layout_t layout;
	uint8_t smooth, bright, on;
	uint16_t timeout_ms;
	uint16_t t0h, t0l, t1h, t1l;  // WS2811 bit timing in ns
	uint8_t bars;                 // skip black bars (letterbox / pillarbox)
	uint8_t pad;                  // was struct padding in older blobs: keep, so gain below never loads stale bytes
	uint8_t gain[3];              // white balance R, G, B in %
	uint8_t gamma10;              // gamma x 10 (10 = linear)
	uint8_t secGain[HS_MAX_SECTIONS];  // brightness per section in %, 0..200
	uint8_t wsleep;               // Wi-Fi power saving
	uint8_t txp;                  // Wi-Fi transmit power in 1/4 dBm (wifi_power_t), 0 = automatic
};
static const Settings DEFAULTS = {
	// stock 65" strip: left bottom->top, top left->right, right top->bottom, byte order B R G (measured);
	// depth 1 skips the junk edge column
	{3, 1, {{7, HS_SIDE_L, 100, 0, HS_BRG}, {14, HS_SIDE_T, 0, 100, HS_BRG}, {7, HS_SIDE_R, 0, 100, HS_BRG}}},
	3, 255, 1, 2000,
	308, 923, 923, 308,  // stock BK timing: UART2 6.5 Mbaud, 6N1, bit1=0x20 bit0=0x3E (docs/findings.md)
	1, 0, {100, 100, 100}, 22,
	{100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100},
	0, 0,
};
static_assert(offsetof(Settings, secGain) == 94, "blobs without secGain are 94 bytes: no padding may hide in them");
static_assert(offsetof(Settings, wsleep) == 106, "same for blobs without the Wi-Fi settings");
static Settings cfg;
static uint8_t g_lut[3][256];  // gamma + white balance, from cfg.gain / cfg.gamma10
static Preferences prefs;
static WebServer web(80);
static String g_pw;  // page + setup AP password; empty = open
static DNSServer dns;  // setup AP only: every name points to us, so phones and laptops open the page (captive portal)
static bool g_ap;

// ---- receive ----------------------------------------------------------------------------------
static WORD_ALIGNED_ATTR uint8_t rxbuf[2][RX_BUF];
static uint8_t g_frame[HS_FRAME_BYTES];
static hs_bars_t g_bars;  // black bars seen in the picture, loop task only
static uint32_t g_frameMs, g_frameSeq;
static uint32_t g_ok, g_dropped, g_lastDropLen;  // written by rxTask only; readers only print them
static uint8_t g_lastDrop[32];                    // head of the last non-frame packet (what are the 15-byte packets?)
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

// non-frame packets (the 0x7E ones are error reports; docs/findings.md): distinct ones with counts, and a log of changes
// ponytail: fixed tables, the first 16 distinct packets only; enough to see what the box sends
#define PK_BYTES 24
struct Pkt { uint8_t len, lit, b[PK_BYTES]; uint32_t n, ms; };  // lit: the last frame before it had a picture
static Pkt g_pkDistinct[16], g_pkLog[32];
static uint8_t g_pkNd, g_pkLogHead;
static uint32_t g_pkLogN;
static bool g_frameLit;  // rxTask only

// same kind of packet: 0x7E packets carry a counter in bytes 1..7 (+1 every 3 s) and a CRC in 12..13, so compare 8..11
static bool pkSame(const Pkt &a, const Pkt &b) {
	if (a.len != b.len) return false;
	if (a.len >= 15 && a.b[0] == 0x7E) return !memcmp(a.b + 8, b.b + 8, 4);
	return !memcmp(a.b, b.b, a.len);
}

static void pkRecord(const uint8_t *b, int len, uint32_t now) {
	Pkt p = {};
	p.lit = g_frameLit;
	// 0x7E packets escape 0x7E/0x0D/0x14 as 0x14 + inverted byte: undo it so one packet compares and shows as one
	for (int i = 0; i < len && p.len < PK_BYTES; i++)
		p.b[p.len++] = b[0] == 0x7E && i && b[i] == 0x14 && i + 1 < len ? (uint8_t)~b[++i] : b[i];
	p.ms = now;
	portENTER_CRITICAL(&g_mux);
	int i = 0;
	while (i < g_pkNd && !pkSame(g_pkDistinct[i], p)) i++;
	if (i < g_pkNd) { uint32_t n = g_pkDistinct[i].n; g_pkDistinct[i] = p; g_pkDistinct[i].n = n + 1; }  // keeps the latest
	else if (g_pkNd < 16) { g_pkDistinct[g_pkNd] = p; g_pkDistinct[g_pkNd++].n = 1; }
	const Pkt &prev = g_pkLog[(g_pkLogHead + 31) % 32];
	if (!g_pkLogN || !pkSame(prev, p) || prev.lit != p.lit) {
		g_pkLog[g_pkLogHead] = p;
		g_pkLogHead = (g_pkLogHead + 1) % 32;
		g_pkLogN++;
	}
	portEXIT_CRITICAL(&g_mux);
}

static void rxTask(void *) {
	static spi_slave_transaction_t t[2];
	for (int i = 0; i < 2; i++) {
		t[i].length = RX_BUF * 8;
		t[i].rx_buffer = rxbuf[i];
		spi_slave_queue_trans(SPI2_HOST, &t[i], portMAX_DELAY);
	}
	for (;;) {
		spi_slave_transaction_t *r;
		if (spi_slave_get_trans_result(SPI2_HOST, &r, portMAX_DELAY) != ESP_OK) continue;
		int len = r->trans_len / 8;
		if (len == HS_FRAME_BYTES) {
			uint32_t now = millis();
			portENTER_CRITICAL(&g_mux);
			memcpy(g_frame, r->rx_buffer, HS_FRAME_BYTES);
			g_frameMs = now;
			g_frameSeq++;
			portEXIT_CRITICAL(&g_mux);
			g_ok++;
			g_frameLit = false;
			for (int i = 0; i < HS_FRAME_BYTES && !g_frameLit; i++) g_frameLit = ((const uint8_t *)r->rx_buffer)[i];
		} else {
			g_dropped++;
			g_lastDropLen = len;
			memcpy(g_lastDrop, r->rx_buffer, len < 32 ? len : 32);
			pkRecord((const uint8_t *)r->rx_buffer, len, millis());
		}
		r->length = RX_BUF * 8;
		spi_slave_queue_trans(SPI2_HOST, r, portMAX_DELAY);
	}
}

// copies the newest frame; returns its sequence number (0 = none yet)
static uint32_t getFrame(uint8_t *dst, uint32_t *ms) {
	portENTER_CRITICAL(&g_mux);
	uint32_t seq = g_frameSeq;
	memcpy(dst, g_frame, HS_FRAME_BYTES);
	*ms = g_frameMs;
	portEXIT_CRITICAL(&g_mux);
	return seq;
}

static void rxInit() {
	spi_bus_config_t bus = {};
	bus.mosi_io_num = PIN_MOSI;
	bus.miso_io_num = -1;  // receive only; the stock BK never answered either
	bus.sclk_io_num = PIN_SCLK;
	bus.quadwp_io_num = -1;
	bus.quadhd_io_num = -1;
	spi_slave_interface_config_t slv = {};
	slv.spics_io_num = PIN_CS;
	slv.mode = SPI_MODE;
	slv.queue_size = 2;
	ESP_ERROR_CHECK(spi_slave_initialize(SPI2_HOST, &bus, &slv, SPI_DMA_CH_AUTO));
	gpio_set_pull_mode((gpio_num_t)PIN_CS, GPIO_PULLUP_ONLY);  // no bursts from a floating CS when the box is off
	xTaskCreate(rxTask, "rx", 3072, NULL, 5, NULL);
}

// ---- LED output ---------------------------------------------------------------------------------
static rmt_channel_handle_t g_rmt;
static rmt_encoder_handle_t g_enc;

static uint16_t ticks(uint16_t ns) { return (uint16_t)((ns * (RMT_HZ / 1000000) + 500) / 1000); }

static void ledEncoder() {
	if (g_enc) rmt_del_encoder(g_enc);
	rmt_bytes_encoder_config_t b = {};
	b.bit0.level0 = 1; b.bit0.duration0 = ticks(cfg.t0h); b.bit0.level1 = 0; b.bit0.duration1 = ticks(cfg.t0l);
	b.bit1.level0 = 1; b.bit1.duration0 = ticks(cfg.t1h); b.bit1.level1 = 0; b.bit1.duration1 = ticks(cfg.t1l);
	b.flags.msb_first = 1;
	ESP_ERROR_CHECK(rmt_new_bytes_encoder(&b, &g_enc));
}

static void ledInit() {
	pinMode(PIN_LED_EN, OUTPUT);
	digitalWrite(PIN_LED_EN, LOW);
	rmt_tx_channel_config_t c = {};
	c.gpio_num = (gpio_num_t)PIN_LED;
	c.clk_src = RMT_CLK_SRC_DEFAULT;
	c.resolution_hz = RMT_HZ;
	c.mem_block_symbols = 96;  // ponytail: two C3 blocks; if Wi-Fi interrupts make the strip flicker, raise it or pin the ISR
	c.trans_queue_depth = 2;
	c.flags.invert_out = 1;    // the box inverts the line (NOR gate): idle high, pulses low on the pin
	ESP_ERROR_CHECK(rmt_new_tx_channel(&c, &g_rmt));
	ledEncoder();
	ESP_ERROR_CHECK(rmt_enable(g_rmt));
}

static void ledSend(const uint8_t *wire, int bytes) {
	if (bytes <= 0) return;
	rmt_transmit_config_t t = {};
	t.flags.eot_level = 0;  // logical low = physical high after inversion: the idle level
	rmt_transmit(g_rmt, g_enc, wire, bytes, &t);
	rmt_tx_wait_all_done(g_rmt, 100);
}

static uint8_t g_state[HS_MAX_PIXELS * 3];  // RGB the strip shows now (before brightness); also the preview
static bool g_dark = true;

static void ledBlack() {
	static const uint8_t zero[HS_MAX_PIXELS * 3] = {0};
	memset(g_state, 0, sizeof g_state);
	ledSend(zero, hs_pixels(&cfg.layout) * 3);
	g_dark = true;
}

// g_state -> brightness -> each section's colour order -> strip
static void ledShow() {
	static uint8_t rgb[HS_MAX_PIXELS * 3], wire[HS_MAX_PIXELS * 3];
	int n = hs_pixels(&cfg.layout) * 3;
	for (int i = 0; i < n; i++) rgb[i] = g_lut[i % 3][g_state[i]] * cfg.bright / 255;
	hs_section_gain(&cfg.layout, cfg.secGain, rgb);
	hs_wire(&cfg.layout, rgb, wire);
	ledSend(wire, n);
	g_dark = false;
}

// test patterns (page and serial): they override the picture until g_testUntil
enum { T_NONE, T_FILL, T_PIXEL, T_CHASE, T_ENDS };
static uint8_t g_test;
static uint32_t g_testArg, g_testUntil;

static void startTest(uint8_t mode, uint32_t arg, uint32_t secs) {
	g_test = mode;
	g_testArg = arg;
	g_testUntil = millis() + secs * 1000;
	if (mode == T_NONE) ledBlack();
}

static void testPattern() {
	int n = hs_pixels(&cfg.layout);
	memset(g_state, 0, sizeof g_state);
	if (g_test == T_FILL)
		for (int i = 0; i < n; i++) { g_state[i * 3] = g_testArg >> 16; g_state[i * 3 + 1] = g_testArg >> 8; g_state[i * 3 + 2] = g_testArg; }
	if (g_test == T_PIXEL && g_testArg < (uint32_t)n) memset(g_state + g_testArg * 3, 255, 3);
	if (g_test == T_CHASE && n) memset(g_state + (millis() / 100 % n) * 3, 255, 3);
	if (g_test == T_ENDS)  // first pixel of each section green, last red
		for (int s = 0, p = 0; s < cfg.layout.nsec; p += cfg.layout.sec[s++].count) {
			if (!cfg.layout.sec[s].count) continue;
			g_state[(p + cfg.layout.sec[s].count - 1) * 3] = 255;
			g_state[p * 3 + 1] = 255;
		}
}

// a picture = a recent frame that is not all zero: with the TV off or no HDMI signal the box still sends about one
// all-zero frame per second (the stock BK app tests the same way); waiting for the smoothing there took about a minute
static bool picture(const uint8_t *f, uint32_t seq, uint32_t ms) {
	if (!seq || millis() - ms > cfg.timeout_ms) return false;
	for (int i = 0; i < HS_FRAME_BYTES; i++) if (f[i]) return true;
	return false;
}

static void outputStep() {
	static uint8_t frame[HS_FRAME_BYTES], pix[HS_MAX_PIXELS * 3];
	static uint32_t lastSeq, lastTest;
	if (g_test) {
		if ((int32_t)(millis() - g_testUntil) > 0) { startTest(T_NONE, 0, 0); return; }
		if (millis() - lastTest < 50) return;
		lastTest = millis();
		testPattern();
		ledShow();
		return;
	}
	uint32_t ms, seq = getFrame(frame, &ms);
	if (!cfg.on || !picture(frame, seq, ms)) {
		// keep sending black: a single frame can be lost, and the strip keeps boot-glitch garbage until told otherwise
		static uint32_t lastBlack;
		if (!g_dark || millis() - lastBlack > 1000) { ledBlack(); lastBlack = millis(); }
		return;
	}
	if (seq == lastSeq) return;
	lastSeq = seq;
	hs_bars_update(&g_bars, &HS_FORMAT_DEFAULT, frame, cfg.layout.depth);
	int n = hs_map_bars(&cfg.layout, &HS_FORMAT_DEFAULT, frame, HS_FRAME_BYTES, cfg.bars ? &g_bars : NULL, pix);
	if (n < 0) return;
	hs_smooth(g_state, pix, n * 3, cfg.smooth);
	ledShow();
}

// ---- settings -----------------------------------------------------------------------------------
static void loadSettings() {
	cfg = DEFAULTS;
	size_t n = prefs.getBytesLength(CFG_KEY);
	if (n && n <= sizeof cfg) prefs.getBytes(CFG_KEY, &cfg, n);
	if (hs_layout_valid(&cfg.layout) != 0) cfg = DEFAULTS;
	cfg.gamma10 = constrain(cfg.gamma10, 10, 30);
	hs_curve(g_lut, cfg.gain, cfg.gamma10);
	g_pw = prefs.getString("pw", "");
}

static void saveSettings() { prefs.putBytes(CFG_KEY, &cfg, sizeof cfg); }

// HA brightness sliders send dozens of commands: store once 5 s after the last change (flash wear, and a flash write
// stalls the loop)
static uint32_t g_saveAt;  // 0 = nothing pending
static void saveLater() { g_saveAt = millis() | 1; }
static void saveStep() {
	if (g_saveAt && millis() - g_saveAt >= 5000) { g_saveAt = 0; saveSettings(); }
}

// ---- Home Assistant over MQTT (discovery: the box shows up as device "AmbiHack") -------------------
// Light "AmbiHack": on = HDMI sync, brightness, effects Solid colour / Running dot. Sensors: signal, frame rate, Wi-Fi.
#define HA_FOREVER (20UL * 24 * 3600)  // effects from HA run until changed (startTest takes seconds; < 24.8 days)
static esp_mqtt_client_handle_t g_mqtt;
static String g_mqHost, g_mqUser, g_mqPass, g_id, g_base;
static uint16_t g_mqPort;
static volatile bool g_mqOk, g_mqAnnounce;
static char g_cmd[256];
static volatile bool g_cmdNew;
static portMUX_TYPE g_cmdMux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t g_haColour = 0xFFFFFF;  // last colour HA picked for "Solid colour"

// runs in the MQTT task: only hand over, the loop does the work
static void mqttEvent(void *, esp_event_base_t, int32_t id, void *data) {
	esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
	if (id == MQTT_EVENT_CONNECTED) { g_mqOk = true; g_mqAnnounce = true; }
	else if (id == MQTT_EVENT_DISCONNECTED) g_mqOk = false;
	else if (id == MQTT_EVENT_DATA && e->current_data_offset == 0 && e->data_len == e->total_data_len && e->data_len < (int)sizeof g_cmd) {
		portENTER_CRITICAL(&g_cmdMux);
		memcpy(g_cmd, e->data, e->data_len);
		g_cmd[e->data_len] = 0;
		g_cmdNew = true;
		portEXIT_CRITICAL(&g_cmdMux);
	}
}

static void mqttStart() {
	if (g_mqtt) {
		esp_mqtt_client_stop(g_mqtt);
		esp_mqtt_client_destroy(g_mqtt);
		g_mqtt = nullptr;
		g_mqOk = false;
	}
	g_mqHost = prefs.getString("mq_host", "");
	g_mqPort = prefs.getUShort("mq_port", 1883);
	g_mqUser = prefs.getString("mq_user", "");
	g_mqPass = prefs.getString("mq_pass", "");
	if (!g_mqHost.length() || WiFi.status() != WL_CONNECTED) return;
	static String will;
	will = g_base + "/status";
	esp_mqtt_client_config_t m = {};
	m.broker.address.hostname = g_mqHost.c_str();
	m.broker.address.port = g_mqPort;
	m.broker.address.transport = MQTT_TRANSPORT_OVER_TCP;
	m.credentials.client_id = g_id.c_str();
	if (g_mqUser.length()) m.credentials.username = g_mqUser.c_str();
	if (g_mqPass.length()) m.credentials.authentication.password = g_mqPass.c_str();
	m.session.last_will.topic = will.c_str();
	m.session.last_will.msg = "offline";
	m.session.last_will.qos = 1;
	m.session.last_will.retain = 1;
	m.buffer.size = 2048;  // the discovery message is ~1.3 KB
	g_mqtt = esp_mqtt_client_init(&m);
	esp_mqtt_client_register_event(g_mqtt, MQTT_EVENT_ANY, mqttEvent, nullptr);
	esp_mqtt_client_start(g_mqtt);
}

static void mqttPub(const String &topic, const String &payload, bool retain) {
	esp_mqtt_client_publish(g_mqtt, topic.c_str(), payload.c_str(), payload.length(), 1, retain);
}

static void haDiscovery() {
	String b = g_base, u = g_id;
	String d = String("{\"dev\":{\"ids\":\"") + u + "\",\"name\":\"AmbiHack\",\"mf\":\"AmbiHack\",\"mdl\":\"HDMI sync box\",\"sw\":\"" FW_VERSION
		"\",\"cu\":\"http://" + WiFi.localIP().toString() + "/\"},\"o\":{\"name\":\"AmbiHack\",\"sw\":\"" FW_VERSION "\"},"
		"\"avty_t\":\"" + b + "/status\",\"cmps\":{"
		"\"light\":{\"p\":\"light\",\"uniq_id\":\"" + u + "_light\",\"name\":null,\"schema\":\"json\",\"cmd_t\":\"" + b + "/light/set\","
		"\"stat_t\":\"" + b + "/light\",\"brightness\":true,\"sup_clrm\":[\"rgb\"],\"effect\":true,"
		"\"fx_list\":[\"" + HS_EFFECTS[0] + "\",\"" + HS_EFFECTS[1] + "\",\"" + HS_EFFECTS[2] + "\"]},"
		"\"signal\":{\"p\":\"binary_sensor\",\"uniq_id\":\"" + u + "_signal\",\"name\":\"HDMI picture\",\"stat_t\":\"" + b + "/sensor\","
		"\"val_tpl\":\"{{ value_json.signal }}\",\"pl_on\":\"on\",\"pl_off\":\"off\"},"
		"\"fps\":{\"p\":\"sensor\",\"uniq_id\":\"" + u + "_fps\",\"name\":\"Frame rate\",\"stat_t\":\"" + b + "/sensor\","
		"\"val_tpl\":\"{{ value_json.fps }}\",\"unit_of_meas\":\"fps\",\"stat_cla\":\"measurement\",\"ent_cat\":\"diagnostic\"},"
		"\"rssi\":{\"p\":\"sensor\",\"uniq_id\":\"" + u + "_rssi\",\"name\":\"Wi-Fi signal\",\"stat_t\":\"" + b + "/sensor\","
		"\"val_tpl\":\"{{ value_json.rssi }}\",\"unit_of_meas\":\"dBm\",\"dev_cla\":\"signal_strength\",\"stat_cla\":\"measurement\",\"ent_cat\":\"diagnostic\"}}}";
	mqttPub("homeassistant/device/" + u + "/config", d, true);
	mqttPub(b + "/status", "online", true);
	esp_mqtt_client_subscribe(g_mqtt, (b + "/light/set").c_str(), 1);
}

static String haLightState() {
	int fx = g_test == T_FILL ? 1 : g_test == T_CHASE ? 2 : 0;
	uint32_t c = g_test == T_FILL ? g_testArg : g_haColour;
	return String("{\"state\":\"") + (cfg.on || fx ? "ON" : "OFF") + "\",\"brightness\":" + cfg.bright +
		",\"color_mode\":\"rgb\",\"color\":{\"r\":" + (c >> 16 & 255) + ",\"g\":" + (c >> 8 & 255) + ",\"b\":" + (c & 255) +
		"},\"effect\":\"" + HS_EFFECTS[fx] + "\"}";
}

static void haCommand(const char *json) {
	hs_light_cmd_t c;
	hs_light_parse(json, &c);
	Settings before = cfg;
	if (c.state == 0) {
		cfg.on = 0;
		if (g_test) startTest(T_NONE, 0, 0);
	} else {
		if (c.bright >= 0) cfg.bright = c.bright;
		if (c.rgb >= 0) { g_haColour = c.rgb; startTest(T_FILL, g_haColour, HA_FOREVER); }
		else if (c.effect == 1) startTest(T_FILL, g_haColour, HA_FOREVER);
		else if (c.effect == 2) startTest(T_CHASE, 0, HA_FOREVER);
		else if (c.effect == 0 || (c.state == 1 && !g_test)) {
			if (g_test) startTest(T_NONE, 0, 0);
			cfg.on = 1;
		}
	}
	if (memcmp(&before, &cfg, sizeof cfg) != 0) saveLater();  // on/off and brightness survive a restart
}

static void mqttStep() {
	static String lastState;
	static uint32_t lastSensor, lastOk;
	if (!g_mqtt || !g_mqOk) return;
	if (g_mqAnnounce) {
		g_mqAnnounce = false;
		haDiscovery();
		lastState = "";
		lastSensor = millis();  // first sensor values after 10 s, so the frame rate covers a full window
		lastOk = g_ok;
	}
	if (g_cmdNew) {
		char cmd[sizeof g_cmd];
		portENTER_CRITICAL(&g_cmdMux);
		memcpy(cmd, g_cmd, sizeof cmd);
		g_cmdNew = false;
		portEXIT_CRITICAL(&g_cmdMux);
		haCommand(cmd);
	}
	static uint32_t lastLight;
	if (millis() - lastLight >= 200) {  // building the state String every loop pass would churn the heap
		lastLight = millis();
		String s = haLightState();
		if (s != lastState) { mqttPub(g_base + "/light", s, true); lastState = s; }
	}
	if (millis() - lastSensor >= 10000) {
		uint32_t ms, ok = g_ok;
		static uint8_t f[HS_FRAME_BYTES];
		uint32_t seq = getFrame(f, &ms);
		bool live = picture(f, seq, ms);
		float fps = (ok - lastOk) * 1000.0f / (millis() - lastSensor);
		lastOk = ok;
		lastSensor = millis();
		mqttPub(g_base + "/sensor", String("{\"fps\":") + String(fps, 1) + ",\"signal\":\"" + (live ? "on" : "off") +
			"\",\"rssi\":" + WiFi.RSSI() + "}", false);
	}
}

// ---- web ----------------------------------------------------------------------------------------
static int arg(const char *name, int lo, int hi, int def) {
	if (!web.hasArg(name)) return def;
	return constrain(web.arg(name).toInt(), lo, hi);
}

static String json(String s) {
	String o = "\"";
	for (char c : s) {
		if (c == '"' || c == '\\') o += '\\';
		if ((uint8_t)c >= 0x20) o += c;
	}
	return o + "\"";
}

static String wifiText() {
	return WiFi.status() == WL_CONNECTED ? WiFi.SSID() + " " + WiFi.localIP().toString()
		: "AP " + WiFi.softAPSSID() + " " + WiFi.softAPIP().toString();
}

static String statusLine() {
	uint32_t ms;
	static uint8_t f[HS_FRAME_BYTES];
	uint32_t seq = getFrame(f, &ms);
	return String("up ") + millis() / 1000 + " s, frames ok " + g_ok + ", dropped " + g_dropped + " (last dropped length " + g_lastDropLen + "), last frame " +
		(seq ? String(millis() - ms) + " ms ago" : String("never")) + ", output " + (cfg.on ? "on" : "off") + ", black bars " + g_bars.v + " rows / " + g_bars.h + " columns" + ", wifi " + wifiText();
}

// A POST from another site's page (a form posting to http://<box>/update, with or without cached login) carries that
// site's Origin: refuse it. Our own page and curl send our Host or no Origin.
// ponytail: no Host allow-list, so DNS rebinding is not covered; add one if the box ever faces untrusted networks
static bool sameOrigin() {
	String o = web.header("Origin");
	if (web.method() == HTTP_GET || !o.length() || o == "http://" + web.hostHeader()) return true;
	web.send(403, "text/plain", "Refused: request from another site.");
	return false;
}

// every page asks for the password when one is set (user "ambihack")
static bool authed() {
	if (!sameOrigin()) return false;
	if (!g_pw.length() || web.authenticate("ambihack", g_pw.c_str())) return true;
	web.requestAuthentication(BASIC_AUTH, "AmbiHack");
	return false;
}

// transmit power when set to automatic: C3 and S3 mini boards send worse the more power they use (docs/findings.md),
// so start low; wifiInit goes up to 15 dBm if that does not connect
static wifi_power_t g_txAuto = WIFI_POWER_8_5dBm;
static void wifiRadio() {  // needs WiFi.mode first
	WiFi.setSleep(cfg.wsleep != 0);
	WiFi.setTxPower(cfg.txp ? (wifi_power_t)cfg.txp : g_txAuto);
}

static void apiCfgGet() {
	const hs_layout_t &l = cfg.layout;
	String h = String("{\"depth\":") + l.depth + ",\"on\":" + cfg.on + ",\"bars\":" + cfg.bars + ",\"bright\":" + cfg.bright + ",\"gamma\":" + cfg.gamma10 + ",\"gr\":" + cfg.gain[0] + ",\"gg\":" + cfg.gain[1] + ",\"gb\":" + cfg.gain[2] + ",\"smooth\":" + cfg.smooth +
		",\"timeout_ms\":" + cfg.timeout_ms + ",\"t0h\":" + cfg.t0h + ",\"t0l\":" + cfg.t0l + ",\"t1h\":" + cfg.t1h + ",\"t1l\":" + cfg.t1l +
		",\"sec\":[";
	for (int i = 0; i < l.nsec; i++) {
		const hs_section_t &s = l.sec[i];
		h += String(i ? "," : "") + "[" + s.count + "," + s.side + "," + s.from + "," + s.to + "," + s.order + "," + cfg.secGain[i] + "]";
	}
	h += "],\"pw\":" + String(g_pw.length() ? 1 : 0) + ",\"wifi\":" + json(wifiText()) + ",\"sta\":" + (WiFi.status() == WL_CONNECTED ? 1 : 0) +
		",\"wsleep\":" + cfg.wsleep + ",\"txp\":" + cfg.txp + ",\"txnow\":" + (int)WiFi.getTxPower() + ",\"rssi\":" + WiFi.RSSI() +
		",\"mq_host\":" + json(g_mqHost) + ",\"mq_port\":" + g_mqPort + ",\"mq_user\":" + json(g_mqUser) + ",\"mq_ok\":" + (g_mqOk ? 1 : 0) + "}";
	web.send(200, "application/json", h);
}

// form fields; missing ones keep their value. sec = "count,side,from,to,order,brightness;..." in chain order
// (brightness in %, 100 if left out). save=1 also stores.
static void apiCfgPost() {
	Settings n = cfg;
	if (web.hasArg("sec")) {
		String s = web.arg("sec");
		n.layout.nsec = 0;
		for (int a = 0; a < (int)s.length();) {
			int b = s.indexOf(';', a);
			if (b < 0) b = s.length();
			int v[6];
			v[5] = 100;
			if (sscanf(s.substring(a, b).c_str(), "%d,%d,%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) < 5 || n.layout.nsec >= HS_MAX_SECTIONS) {
				web.send(400, "text/plain", "Not applied: bad section list (at most 12 sections).");
				return;
			}
			n.secGain[n.layout.nsec] = constrain(v[5], 0, 200);
			hs_section_t &x = n.layout.sec[n.layout.nsec++];
			x.count = constrain(v[0], 0, HS_MAX_PIXELS);
			x.side = constrain(v[1], 0, 255); x.from = constrain(v[2], 0, 255); x.to = constrain(v[3], 0, 255); x.order = constrain(v[4], 0, 255);
			a = b + 1;
		}
	}
	n.layout.depth = arg("depth", 0, 7, cfg.layout.depth);
	n.on = arg("on", 0, 1, cfg.on);
	n.bars = arg("bars", 0, 1, cfg.bars);
	n.bright = arg("bright", 0, 255, cfg.bright);
	n.gamma10 = arg("gamma", 10, 30, cfg.gamma10);
	n.gain[0] = arg("gr", 0, 100, cfg.gain[0]); n.gain[1] = arg("gg", 0, 100, cfg.gain[1]); n.gain[2] = arg("gb", 0, 100, cfg.gain[2]);
	n.smooth = arg("smooth", 1, 20, cfg.smooth);
	n.timeout_ms = arg("timeout_ms", 100, 60000, cfg.timeout_ms);
	n.t0h = arg("t0h", 50, 3000, cfg.t0h); n.t0l = arg("t0l", 50, 3000, cfg.t0l);
	n.t1h = arg("t1h", 50, 3000, cfg.t1h); n.t1l = arg("t1l", 50, 3000, cfg.t1l);
	n.wsleep = arg("wsleep", 0, 1, cfg.wsleep);
	n.txp = arg("txp", 0, WIFI_POWER_19_5dBm, cfg.txp);
	if (n.txp && n.txp < WIFI_POWER_8_5dBm) n.txp = WIFI_POWER_8_5dBm;  // lower could lock you out of the page
	int v = hs_layout_valid(&n.layout);
	if (v != 0) {
		web.send(400, "text/plain", v == -1 ? "Not applied: more than 300 pixels in total." : v == -3 ? "Not applied: depth must be 0..7."
			: "Not applied: a section needs from and to between 0 and 100, and they must differ.");
		return;
	}
	if (!g_dark && hs_pixels(&n.layout) != hs_pixels(&cfg.layout)) ledBlack();  // clear with the old count before it changes
	bool timing = memcmp(&n.t0h, &cfg.t0h, 4 * sizeof(uint16_t)) != 0;
	bool radio = n.wsleep != cfg.wsleep || n.txp != cfg.txp;
	cfg = n;
	hs_curve(g_lut, cfg.gain, cfg.gamma10);
	if (timing) ledEncoder();
	bool save = web.hasArg("save");
	if (save) saveSettings();
	web.send(200, "text/plain", save ? "Saved." : "Applied (not saved yet).");
	if (radio) wifiRadio();
}

// binary for the preview: 768 bytes frame, then 3 bytes RGB per strip pixel; status line in a header
static void apiLive() {
	static uint8_t b[HS_FRAME_BYTES + HS_MAX_PIXELS * 3];
	uint32_t ms;
	getFrame(b, &ms);
	int n = hs_pixels(&cfg.layout) * 3;
	memcpy(b + HS_FRAME_BYTES, g_state, n);
	web.sendHeader("X-Status", statusLine());
	web.setContentLength(HS_FRAME_BYTES + n);
	web.send(200, "application/octet-stream", "");
	web.sendContent((const char *)b, HS_FRAME_BYTES + n);
}

// GET /api/packets: what the box sends besides frames. Times are seconds before now.
static void apiPackets() {
	static Pkt d[16], l[32];
	portENTER_CRITICAL(&g_mux);
	uint8_t nd = g_pkNd, head = g_pkLogHead;
	uint32_t nlog = g_pkLogN;
	memcpy(d, g_pkDistinct, sizeof d);
	memcpy(l, g_pkLog, sizeof l);
	portEXIT_CRITICAL(&g_mux);
	uint32_t now = millis();
	auto hex = [](const Pkt &p) {
		String h;
		for (int i = 0; i < p.len; i++) { char x[4]; snprintf(x, sizeof x, "%02X ", p.b[i]); h += x; }
		return h;
	};
	String o = "distinct packets (count, last seen s ago, bytes; 0x7E packets unescaped):\n";
	for (int i = 0; i < nd; i++) o += String(d[i].n) + "\t" + String((now - d[i].ms) / 1000.0f, 1) + "\t" + hex(d[i]) + "\n";
	o += "\nchanges, oldest first (s ago, picture before it, bytes):\n";
	for (uint32_t k = nlog < 32 ? 0 : nlog - 32; k < nlog; k++) {
		const Pkt &p = l[(head + 32 - (nlog - k)) % 32];
		o += String((now - p.ms) / 1000.0f, 1) + "\t" + (p.lit ? "picture" : "black") + "\t" + hex(p) + "\n";
	}
	web.send(200, "text/plain", o);
}

static void apiTest() {
	String m = web.arg("mode");
	uint8_t mode = m == "fill" ? T_FILL : m == "pixel" ? T_PIXEL : m == "chase" ? T_CHASE : m == "ends" ? T_ENDS : T_NONE;
	startTest(mode, mode == T_FILL ? strtoul(web.arg("arg").c_str(), nullptr, 16) : web.arg("arg").toInt(), 15);
	web.send(200, "text/plain", "ok");
}

static void apiPw() {
	String p = web.arg("pw");
	if (p.length() && (p.length() < 8 || p.length() > 63)) { web.send(400, "text/plain", "Not set: 8 to 63 characters (Wi-Fi needs that)."); return; }
	prefs.putString("pw", p);
	g_pw = p;
	web.send(200, "text/plain", p.length() ? "Password set. Log in as user ambihack. The setup Wi-Fi uses it after the next restart."
		: "Password removed.");
}

// broker for Home Assistant; an empty password field keeps the stored one, an empty host turns MQTT off
static void apiMqtt() {
	prefs.putString("mq_host", web.arg("host"));
	prefs.putUShort("mq_port", arg("port", 1, 65535, 1883));
	prefs.putString("mq_user", web.arg("user"));
	if (web.arg("pass").length()) prefs.putString("mq_pass", web.arg("pass"));
	mqttStart();
	web.send(200, "text/plain", web.arg("host").length() ? "Saved. Connecting to the broker." : "Home Assistant link turned off.");
}

// ambihack-2444: unique per box (MAC), so two boxes don't clash in mDNS and the router's DHCP list
static char g_host[16];

static void pageWifi() {
	prefs.putString("ssid", web.arg("ssid"));
	prefs.putString("pass", web.arg("pass"));
	web.send(200, "text/plain", "Saved, restarting. Then open http://" + String(g_host) + ".local or the IP your router gave the device.");
	delay(500);
	ESP.restart();
}

static bool g_upload;  // this upload passed the password check

static void pageUpdateDone() {
	if (!authed()) return;
	bool ok = g_upload && Update.isFinished() && !Update.hasError();
	g_upload = false;
	web.send(200, "text/plain", ok ? "Update ok, restarting." : "Update failed.");
	delay(500);
	if (ok) ESP.restart();
}

static void pageUpdateChunk() {
	HTTPUpload &u = web.upload();
	if (u.status == UPLOAD_FILE_START) {
		String o = web.header("Origin");
		g_upload = (!o.length() || o == "http://" + web.hostHeader()) && (!g_pw.length() || web.authenticate("ambihack", g_pw.c_str()));
		if (Update.isRunning()) Update.abort();  // an earlier upload cut off by weak Wi-Fi
		if (g_upload) g_upload = Update.begin(UPDATE_SIZE_UNKNOWN);
	} else if (!g_upload) return;
	else if (u.status == UPLOAD_FILE_WRITE) Update.write(u.buf, u.currentSize);
	else if (u.status == UPLOAD_FILE_END) Update.end(true);
	else if (u.status == UPLOAD_FILE_ABORTED) { Update.abort(); g_upload = false; }
}

static void route(const char *path, HTTPMethod m, void (*fn)()) {
	web.on(path, m, [fn]() { if (authed()) fn(); });
}

static String g_ssid, g_pass;  // home network, empty = none set up yet

static void wifiInit() {
	g_ssid = prefs.getString("ssid", ""); g_pass = prefs.getString("pass", "");
	uint16_t id = ESP.getEfuseMac() >> 32;
	snprintf(g_host, sizeof g_host, "ambihack-%04x", id);
	WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t i) {
		Serial.printf("wifi: not connected, reason %u, %d dBm\n", i.wifi_sta_disconnected.reason, i.wifi_sta_disconnected.rssi);
	}, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
	WiFi.setHostname(g_host);  // before the first WiFi.mode, or DHCP still sends the default name
	// several access points with one name (mesh): take the strongest, the default is the first one found
	WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
	WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
	if (g_ssid.length()) {
		WiFi.mode(WIFI_STA);
		wifiRadio();
		WiFi.begin(g_ssid.c_str(), g_pass.c_str());
		for (int i = 0; i < 150 && WiFi.status() != WL_CONNECTED; i++) {
			if (i == 50 && !cfg.txp) { g_txAuto = WIFI_POWER_15dBm; wifiRadio(); }
			delay(100);
		}
	}
	if (WiFi.status() != WL_CONNECTED) {  // setup AP; with a home network stored, wifiStep keeps trying it alongside
		char name[24];
		snprintf(name, sizeof name, "AmbiHack-%04X", id);
		WiFi.mode(g_ssid.length() ? WIFI_AP_STA : WIFI_AP);
		WiFi.softAP(name, g_pw.length() >= 8 ? g_pw.c_str() : nullptr);
		g_ap = dns.start(53, "*", WiFi.softAPIP());
	}
	wifiRadio();  // again: the setup AP may have changed the mode
	MDNS.begin(g_host);
	route("/", HTTP_GET, []() { web.send(200, "text/html", PAGE); });
	route("/api/cfg", HTTP_GET, apiCfgGet);
	route("/api/cfg", HTTP_POST, apiCfgPost);
	route("/api/live", HTTP_GET, apiLive);
	route("/api/packets", HTTP_GET, apiPackets);
	route("/api/test", HTTP_POST, apiTest);
	route("/api/pw", HTTP_POST, apiPw);
	route("/api/mqtt", HTTP_POST, apiMqtt);
	route("/wifi", HTTP_POST, pageWifi);
	web.on("/update", HTTP_POST, pageUpdateDone, pageUpdateChunk);
	web.onNotFound([]() {  // OS connectivity checks (generate_204, hotspot-detect, connecttest) land here
		if (!g_ap) { web.send(404, "text/plain", "not found"); return; }
		web.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/");
		web.send(302, "text/plain", "");
	});
	static const char *hdrs[] = {"Origin"};
	web.collectHeaders(hdrs, 1);
	web.begin();
}

// Home network missing at boot (power cut, router slower than us): retry every 30 s; once it is up the setup AP goes
// away and MQTT starts. Each try scans the channels for a few seconds, which can stall the setup page briefly.
static void wifiStep() {
	static uint32_t last;
	static bool was = WiFi.status() == WL_CONNECTED;
	bool up = WiFi.status() == WL_CONNECTED;
	if (up && !was) {
		Serial.println("wifi: connected to " + g_ssid + " " + WiFi.localIP().toString());
		if (g_ap) {
			dns.stop();
			g_ap = false;
			WiFi.softAPdisconnect(true);
			WiFi.mode(WIFI_STA);
		}
		if (!g_mqtt) mqttStart();  // was skipped without a network; once running, esp-mqtt reconnects by itself
	}
	was = up;
	// in normal mode the core reconnects by itself, and begin() would cut off a slow handshake (weak signal): only a
	// safety net every 5 min there
	static uint32_t downSince;
	if (up || !g_ssid.length()) { downSince = millis(); return; }
	if (millis() - last >= (g_ap ? 30000u : 300000u) && (g_ap || millis() - downSince >= 300000)) {
		last = millis();
		WiFi.begin(g_ssid.c_str(), g_pass.c_str());
	}
}

// ---- serial -------------------------------------------------------------------------------------
static void serialStep() {
	static uint32_t last;
	if (millis() - last >= 5000) {
		last = millis();
		Serial.println(statusLine());
	}
	if (!Serial.available()) return;
	String cmd = Serial.readStringUntil('\n');
	cmd.trim();
	if (cmd.startsWith("en ")) {  // strip enable level (old P8)
		digitalWrite(PIN_LED_EN, cmd.endsWith("1") ? HIGH : LOW);
		Serial.printf("LED enable pin %s\n", cmd.endsWith("1") ? "HIGH" : "LOW");
		return;
	}
	if (cmd.startsWith("fill")) {  // "fill RRGGBB" (for an hour) or "fill off"
		bool on = cmd.length() == 11;
		startTest(on ? T_FILL : T_NONE, on ? strtoul(cmd.c_str() + 5, nullptr, 16) : 0, 3600);
		Serial.printf("fill %s\n", on ? cmd.c_str() + 5 : "off");
		return;
	}
	if (cmd == "pw off") {  // forgotten password: physical access clears it
		prefs.remove("pw");
		g_pw = "";
		Serial.println("password removed (setup Wi-Fi open after the next restart)");
		return;
	}
	if (cmd == "scan") {  // radio check: lists the networks the board can hear
		int n = WiFi.scanNetworks();
		for (int i = 0; i < n; i++) Serial.printf("%4d dBm  ch %2d  %s\n", WiFi.RSSI(i), WiFi.channel(i), WiFi.SSID(i).c_str());
		Serial.printf("%d networks\n", n);
		return;
	}
	if (cmd != "dump") return;
	static uint8_t f[HS_FRAME_BYTES];
	uint32_t ms;
	Serial.print("last other packet:");
	for (uint32_t i = 0; i < g_lastDropLen && i < 32; i++) Serial.printf(" %02X", g_lastDrop[i]);
	Serial.println();
	if (!getFrame(f, &ms)) { Serial.println("no frame received yet"); return; }
	Serial.printf("frame, %lu ms old\n", (unsigned long)(millis() - ms));
	for (int r = 0; r < HS_GRID; r++) {
		Serial.printf("%02d:", r);
		for (int c = 0; c < HS_GRID; c++) {
			const uint8_t *p = f + (r * HS_GRID + c) * 3;
			Serial.printf(" %02X%02X%02X", p[0], p[1], p[2]);
		}
		Serial.println();
	}
}

void setup() {
	Serial.begin(115200);
	Serial.setTimeout(50);
#if ARDUINO_USB_MODE
	Serial.setTxTimeoutMs(20);  // the status print must not stall the strip. Not 0: HWCDC::write counts "tries" down from it,
	                            // so 0 wraps and it waits forever when a PC is plugged in but nothing reads the port
#endif
	prefs.begin("ambihack");
	loadSettings();
	ledInit();
	ledBlack();
	rxInit();
	wifiInit();
	String mac = WiFi.macAddress();
	mac.replace(":", "");
	mac.toLowerCase();
	g_id = "ambihack_" + mac.substring(6);
	g_base = "ambihack/" + mac.substring(6);
	mqttStart();
	Serial.printf("AmbiHack ready, reset reason %d\n", esp_reset_reason());  // 1 power, 3 restart, 4 crash, 9 brownout
}

void loop() {
	outputStep();
	web.handleClient();
	if (g_ap) dns.processNextRequest();
	wifiStep();
	mqttStep();
	saveStep();
	serialStep();
	delay(1);
}
