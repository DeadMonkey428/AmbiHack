// AmbiHack: ESP32-C3 in place of the sync box's Tuya CBU.
// SPI slave (one frame per CS low period) -> hs_map (layout) -> smoothing, brightness -> WS2811 over RMT (inverted, strip order BRG).
// Settings on a small web page, stored in flash. Phase 0 helpers: status line and "dump" on USB serial, frame table on the web.
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <Preferences.h>
#include "driver/spi_slave.h"
#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
extern "C" {
#include "../../src/hdmisync_map.h"
}

// pins (same numbers on C3 and S3): on the C3 these are the SPI2 IOMUX pins for the ESP32's bus, any free pins for the strip; avoid strapping pins 2, 8, 9
#define PIN_SCLK 6
#define PIN_MOSI 7
#define PIN_CS 10
#define PIN_LED 5      // into the box's inverting NOR gate (old CBU P0)
#define PIN_LED_EN 4   // old CBU P8: the stock app drives it LOW = strip on (docs/findings.md)
#define SPI_MODE 1     // stock BK: "spi slave dma init: mode:1"
#define RX_BUF 1024    // > one frame: a longer burst shows up as a wrong length instead of being cut to size
#define RMT_HZ 20000000

struct Settings {
	hs_layout_t layout;
	uint8_t smooth, bright, on;
	uint16_t timeout_ms;
	uint16_t t0h, t0l, t1h, t1l;  // WS2811 bit timing in ns
};
static const Settings DEFAULTS = {
	{{0, 7, 14, 7, 0}, 0, {0, 0, 0, 0}, {0, 0, 0, 0}, 1},  // stock 65" layout: 0/7/14/7/0; depth 1 skips the junk edge column
	3, 255, 1, 2000,
	308, 923, 923, 308,  // stock BK timing: UART2 6.5 Mbaud, 6N1, bit1=0x20 bit0=0x3E (docs/findings.md)
};
static Settings cfg;
static Preferences prefs;
static WebServer web(80);

// ---- receive ----------------------------------------------------------------------------------
static WORD_ALIGNED_ATTR uint8_t rxbuf[2][RX_BUF];
static uint8_t g_frame[HS_FRAME_BYTES];
static uint32_t g_frameMs, g_frameSeq;
static uint32_t g_ok, g_dropped, g_lastDropLen;  // written by rxTask only; readers only print them
static uint8_t g_lastDrop[32];                    // head of the last non-frame packet (Phase 0: what are the 15-byte packets?)
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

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
		} else {
			g_dropped++;
			g_lastDropLen = len;
			memcpy(g_lastDrop, r->rx_buffer, len < 32 ? len : 32);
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

static void ledSend(const uint8_t *grb, int bytes) {
	if (bytes <= 0) return;
	rmt_transmit_config_t t = {};
	t.flags.eot_level = 0;  // logical low = physical high after inversion: the idle level
	rmt_transmit(g_rmt, g_enc, grb, bytes, &t);
	rmt_tx_wait_all_done(g_rmt, 100);
}

static int totalSegments() {
	int n = 0;
	for (int i = 0; i < HS_PARTS; i++) n += cfg.layout.count[i];
	return n;
}

static uint8_t g_state[HS_MAX_SEGMENTS * 3];
static bool g_dark = true;

static void ledBlack() {
	static const uint8_t zero[HS_MAX_SEGMENTS * 3] = {0};
	memset(g_state, 0, sizeof g_state);
	ledSend(zero, totalSegments() * 3);
	g_dark = true;
}

static int32_t g_fill = -1;  // serial "fill RRGGBB": whole strip one colour (wiring test); -1 = off
// Strip byte order: wire byte k carries RGB channel WIRE[k]. Measured with "fill" on the stock strip: B, R, G.
static const uint8_t WIRE[3] = {2, 0, 1};

static void outputStep() {
	static uint8_t frame[HS_FRAME_BYTES], seg[HS_MAX_SEGMENTS * 3], out[HS_MAX_SEGMENTS * 3];
	static uint32_t lastSeq, lastFill;
	if (g_fill >= 0) {
		if (millis() - lastFill < 100) return;
		lastFill = millis();
		const uint8_t rgb[3] = {(uint8_t)(g_fill >> 16), (uint8_t)(g_fill >> 8), (uint8_t)g_fill};
		for (int i = 0; i < HS_MAX_SEGMENTS * 3; i++) out[i] = rgb[WIRE[i % 3]];
		ledSend(out, sizeof out);
		g_dark = false;
		return;
	}
	uint32_t ms, seq = getFrame(frame, &ms);
	bool live = seq != 0 && millis() - ms <= cfg.timeout_ms;
	if (!cfg.on || !live) {
		if (!g_dark) ledBlack();
		return;
	}
	if (seq == lastSeq) return;
	lastSeq = seq;
	int n = hs_map(&cfg.layout, &HS_FORMAT_DEFAULT, frame, HS_FRAME_BYTES, seg);
	if (n < 0) return;
	hs_smooth(g_state, seg, n * 3, cfg.smooth);
	for (int i = 0; i < n * 3; i++)  // RGB -> strip order, with brightness
		out[i] = g_state[i - i % 3 + WIRE[i % 3]] * cfg.bright / 255;
	ledSend(out, n * 3);
	g_dark = false;
}

// ---- settings -----------------------------------------------------------------------------------
static void loadSettings() {
	cfg = DEFAULTS;
	if (prefs.getBytesLength("cfg") == sizeof cfg) prefs.getBytes("cfg", &cfg, sizeof cfg);
	if (hs_layout_valid(&cfg.layout) != 0) cfg = DEFAULTS;
}

static void saveSettings() { prefs.putBytes("cfg", &cfg, sizeof cfg); }

// ---- web ----------------------------------------------------------------------------------------
static int arg(const char *name, int lo, int hi, int def) {
	if (!web.hasArg(name)) return def;
	return constrain(web.arg(name).toInt(), lo, hi);
}

static String num(const char *name, int v, int lo, int hi) {
	return String("<label>") + name + " <input type=number name=" + name + " min=" + lo + " max=" + hi + " value=" + v + "></label> ";
}

static String esc(String s) {
	s.replace("&", "&amp;"); s.replace("<", "&lt;"); s.replace(">", "&gt;"); s.replace("\"", "&quot;");
	return s;
}

static String statusLine() {
	uint32_t ms;
	static uint8_t f[HS_FRAME_BYTES];
	uint32_t seq = getFrame(f, &ms);
	return String("frames ok ") + g_ok + ", dropped " + g_dropped + " (last dropped length " + g_lastDropLen + "), last frame " +
		(seq ? String(millis() - ms) + " ms ago" : String("never")) + ", output " + (cfg.on ? "on" : "off") +
		", wifi " + (WiFi.status() == WL_CONNECTED ? WiFi.SSID() + " " + WiFi.localIP().toString() : "AP " + WiFi.softAPSSID() + " " + WiFi.softAPIP().toString());
}

static void pageRoot() {
	const hs_layout_t &l = cfg.layout;
	String h = F("<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'><title>AmbiHack</title>"
		"<style>body{font-family:sans-serif;max-width:46em;margin:1em auto;padding:0 1em}fieldset{margin:1em 0}"
		"input[type=number]{width:4.5em}label{display:inline-block;margin:.2em .6em .2em 0}</style><h1>AmbiHack</h1>");
	h += "<p>" + statusLine() + " &middot; <a href=/frame>frame</a></p>";
	h += F("<form method=post action=/set><fieldset><legend>Layout (segments, clockwise from bottom centre)</legend>");
	h += num("bl", l.count[HS_BL], 0, 150) + num("left", l.count[HS_LEFT], 0, 150) + num("top", l.count[HS_TOP], 0, 150) +
		num("right", l.count[HS_RIGHT], 0, 150) + num("br", l.count[HS_BR], 0, 150);
	h += String("<label><input type=checkbox name=ccw value=1") + (l.ccw ? " checked" : "") + "> counter-clockwise</label>";
	h += F("</fieldset><fieldset><legend>Insets in % (bottom: corners, centre gap)</legend>");
	h += num("l_start", l.inset_start[HS_SIDE_L], 0, 99) + num("l_end", l.inset_end[HS_SIDE_L], 0, 99) + "<br>" +
		num("t_start", l.inset_start[HS_SIDE_T], 0, 99) + num("t_end", l.inset_end[HS_SIDE_T], 0, 99) + "<br>" +
		num("r_start", l.inset_start[HS_SIDE_R], 0, 99) + num("r_end", l.inset_end[HS_SIDE_R], 0, 99) + "<br>" +
		num("b_corner", l.inset_start[HS_SIDE_B], 0, 99) + num("b_gap", l.inset_end[HS_SIDE_B], 0, 99) + "<br>" +
		num("depth", l.depth, 0, 7) + " cells in from the screen edge";
	h += F("</fieldset><fieldset><legend>Output</legend>");
	h += String("<label><input type=checkbox name=on value=1") + (cfg.on ? " checked" : "") + "> on</label>";
	h += num("bright", cfg.bright, 0, 255) + num("smooth", cfg.smooth, 1, 20) + num("timeout_ms", cfg.timeout_ms, 100, 60000);
	h += F("</fieldset><fieldset><legend>WS2811 bit timing (ns)</legend>");
	h += num("t0h", cfg.t0h, 50, 3000) + num("t0l", cfg.t0l, 50, 3000) + num("t1h", cfg.t1h, 50, 3000) + num("t1l", cfg.t1l, 50, 3000);
	h += F("</fieldset><button>Save</button></form>");
	h += F("<form method=post action=/wifi><fieldset><legend>Wi-Fi (device restarts)</legend>"
		"<label>SSID <input name=ssid></label><label>Password <input name=pass type=password></label><button>Connect</button></fieldset></form>");
	h += F("<form method=post action=/update enctype=multipart/form-data><fieldset><legend>Firmware update (.bin)</legend>"
		"<input type=file name=fw accept=.bin><button>Upload</button></fieldset></form>");
	h += "<p><small>Wi-Fi: " + (WiFi.status() == WL_CONNECTED ? esc(WiFi.SSID()) + " " + WiFi.localIP().toString() : String("access point ") + esc(WiFi.softAPSSID())) + "</small></p>";
	web.send(200, "text/html", h);
}

static void pageSet() {
	Settings n = cfg;
	hs_layout_t &l = n.layout;
	l.count[HS_BL] = arg("bl", 0, 150, 0); l.count[HS_LEFT] = arg("left", 0, 150, 0); l.count[HS_TOP] = arg("top", 0, 150, 0);
	l.count[HS_RIGHT] = arg("right", 0, 150, 0); l.count[HS_BR] = arg("br", 0, 150, 0);
	l.ccw = web.hasArg("ccw");
	l.inset_start[HS_SIDE_L] = arg("l_start", 0, 99, 0); l.inset_end[HS_SIDE_L] = arg("l_end", 0, 99, 0);
	l.inset_start[HS_SIDE_T] = arg("t_start", 0, 99, 0); l.inset_end[HS_SIDE_T] = arg("t_end", 0, 99, 0);
	l.inset_start[HS_SIDE_R] = arg("r_start", 0, 99, 0); l.inset_end[HS_SIDE_R] = arg("r_end", 0, 99, 0);
	l.inset_start[HS_SIDE_B] = arg("b_corner", 0, 99, 0); l.inset_end[HS_SIDE_B] = arg("b_gap", 0, 99, 0);
	l.depth = arg("depth", 0, 7, cfg.layout.depth);
	n.on = web.hasArg("on");
	n.bright = arg("bright", 0, 255, cfg.bright);
	n.smooth = arg("smooth", 1, 20, cfg.smooth);
	n.timeout_ms = arg("timeout_ms", 100, 60000, cfg.timeout_ms);
	n.t0h = arg("t0h", 50, 3000, cfg.t0h); n.t0l = arg("t0l", 50, 3000, cfg.t0l);
	n.t1h = arg("t1h", 50, 3000, cfg.t1h); n.t1l = arg("t1l", 50, 3000, cfg.t1l);
	int v = hs_layout_valid(&n.layout);
	if (v != 0) {
		web.send(400, "text/plain", v == -1 ? "Not saved: more than 150 segments in total." : "Not saved: an inset leaves less than one grid cell on a used side.");
		return;
	}
	if (!g_dark) ledBlack();  // old segment count: clear the strip before the layout changes
	bool timing = memcmp(&n.t0h, &cfg.t0h, 4 * sizeof(uint16_t)) != 0;
	cfg = n;
	if (timing) ledEncoder();
	saveSettings();
	web.sendHeader("Location", "/");
	web.send(303);
}

static void pageFrame() {
	static uint8_t f[HS_FRAME_BYTES];
	uint32_t ms;
	if (!getFrame(f, &ms)) { web.send(200, "text/plain", "no frame received yet"); return; }
	String h = F("<!doctype html><meta charset=utf-8><meta http-equiv=refresh content=2><title>frame</title>"
		"<p>Raw frame, cells in received order (16 per row), bytes 0/1/2 of each cell shown as R/G/B.</p>"
		"<table style='border-collapse:collapse;font:11px monospace'>");
	char cell[96];
	for (int r = 0; r < HS_GRID; r++) {
		h += "<tr>";
		for (int c = 0; c < HS_GRID; c++) {
			const uint8_t *p = f + (r * HS_GRID + c) * 3;
			snprintf(cell, sizeof cell, "<td style='background:#%02x%02x%02x;padding:4px'>%02X%02X%02X</td>", p[0], p[1], p[2], p[0], p[1], p[2]);
			h += cell;
		}
		h += "</tr>";
	}
	h += "</table><p>" + statusLine() + "</p>";
	web.send(200, "text/html", h);
}

static void pageWifi() {
	prefs.putString("ssid", web.arg("ssid"));
	prefs.putString("pass", web.arg("pass"));
	web.send(200, "text/plain", "Saved, restarting. Then open http://ambihack.local or the IP your router gave the device.");
	delay(500);
	ESP.restart();
}

static void pageUpdateDone() {
	bool ok = !Update.hasError();
	web.send(200, "text/plain", ok ? "Update ok, restarting." : "Update failed.");
	delay(500);
	if (ok) ESP.restart();
}

static void pageUpdateChunk() {
	HTTPUpload &u = web.upload();
	if (u.status == UPLOAD_FILE_START) Update.begin(UPDATE_SIZE_UNKNOWN);
	else if (u.status == UPLOAD_FILE_WRITE) Update.write(u.buf, u.currentSize);
	else if (u.status == UPLOAD_FILE_END) Update.end(true);
}

static void wifiInit() {
	String ssid = prefs.getString("ssid", ""), pass = prefs.getString("pass", "");
	if (ssid.length()) {
		WiFi.mode(WIFI_STA);
		WiFi.begin(ssid.c_str(), pass.c_str());
		for (int i = 0; i < 150 && WiFi.status() != WL_CONNECTED; i++) delay(100);
	}
	if (WiFi.status() != WL_CONNECTED) {  // ponytail: no retry in AP mode; a restart tries the stored network again
		char name[24];
		snprintf(name, sizeof name, "AmbiHack-%04X", (uint16_t)(ESP.getEfuseMac() >> 32));
		WiFi.mode(WIFI_AP);
		WiFi.softAP(name);
	}
#if CONFIG_IDF_TARGET_ESP32C3
	WiFi.setTxPower(WIFI_POWER_8_5dBm);  // ponytail: C3 mini boards lose Wi-Fi at full power (weak antenna/LDO); raise if the board is good
#endif
	MDNS.begin("ambihack");
	web.on("/", HTTP_GET, pageRoot);
	web.on("/set", HTTP_POST, pageSet);
	web.on("/frame", HTTP_GET, pageFrame);
	web.on("/wifi", HTTP_POST, pageWifi);
	web.on("/update", HTTP_POST, pageUpdateDone, pageUpdateChunk);
	web.begin();
}

// ---- serial (Phase 0 without Wi-Fi) -------------------------------------------------------------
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
	if (cmd.startsWith("fill")) {  // "fill RRGGBB" or "fill off"
		g_fill = cmd.length() == 11 ? (int32_t)strtol(cmd.c_str() + 5, nullptr, 16) : -1;
		Serial.printf("fill %s\n", g_fill < 0 ? "off" : cmd.c_str() + 5);
		return;
	}
	if (cmd == "scan") {  // radio check: lists the networks the C3 can hear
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
	prefs.begin("ambihack");
	loadSettings();
	ledInit();
	ledBlack();
	rxInit();
	wifiInit();
	Serial.println("AmbiHack ready");
}

void loop() {
	outputStep();
	web.handleClient();
	serialStep();
	delay(1);
}
