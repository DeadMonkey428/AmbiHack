// Command mode: I2C, SPI and ADC from a serial terminal (see README.md).
// Bit-banged on purpose: Wire + SPI overflow the C6's 32K flash by 3.4K.
#pragma once
#include <Arduino.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t SCL_PIN = PB6, SDA_PIN = PB7;
static const uint8_t CS_PIN = PA15, SCK_PIN = PB3, MISO_PIN = PB4, MOSI_PIN = PB5;

static bool putHex(uint8_t b) {  // false = PC stopped reading
  const char *d = "0123456789ABCDEF";
  char s[3] = {d[b >> 4], d[b & 15], ' '};
  return Serial.write((const uint8_t *)s, 3) == 3;
}

// --- I2C master, open drain, needs external pull-ups, below 100 kHz ---
static bool i2cStuck;  // clock held low by a target for too long

static void sda(bool v) { digitalWrite(SDA_PIN, v); delayMicroseconds(5); }
static void scl(bool v) {
  digitalWrite(SCL_PIN, v);
  if (v) {  // clock stretching
    uint32_t t = millis();
    while (!digitalRead(SCL_PIN))
      if (i2cStuck || millis() - t > 25) { i2cStuck = true; break; }
  }
  delayMicroseconds(5);
}
static void i2cStart() { sda(1); scl(1); sda(0); scl(0); }
static void i2cStop() { sda(0); scl(1); sda(1); }
static bool i2cBit(bool v) { sda(v); scl(1); bool r = digitalRead(SDA_PIN); scl(0); return r; }
static bool i2cWrite(uint8_t b) {  // true = acknowledged
  for (int i = 7; i >= 0; i--) i2cBit(b >> i & 1);
  return !i2cBit(1);
}
static uint8_t i2cRead(bool ack) {
  uint8_t b = 0;
  for (int i = 0; i < 8; i++) b = b << 1 | i2cBit(1);
  i2cBit(!ack);
  return b;
}
static bool i2cBegin() {
  i2cStuck = false;
  digitalWrite(SCL_PIN, HIGH);
  digitalWrite(SDA_PIN, HIGH);
  pinMode(SCL_PIN, OUTPUT_OPEN_DRAIN);
  pinMode(SDA_PIN, OUTPUT_OPEN_DRAIN);
  delayMicroseconds(50);
  // A target interrupted in mid-read may hold SDA: clock it free.
  for (int i = 0; i < 9 && !digitalRead(SDA_PIN); i++) { scl(0); scl(1); }
  if (digitalRead(SCL_PIN) && digitalRead(SDA_PIN)) return true;
  Serial.println("error: bus low (pull-ups to 3.3V missing?)");
  return false;
}

static void cmdScan() {
  if (!i2cBegin()) return;
  int found = 0;
  for (uint8_t a = 0x08; a < 0x78 && !i2cStuck; a++) {
    i2cStart();
    bool ack = i2cWrite(a << 1);
    i2cStop();
    if (ack && !i2cStuck) { putHex(a); found++; }
  }
  Serial.println(i2cStuck ? "error: clock stuck low" : found ? "" : "none");
}

static void cmdI2c(uint8_t addr, uint32_t nread, const uint8_t *tx, int ntx) {
  if (!i2cBegin()) return;
  bool ok = true;
  if (ntx || !nread) {
    i2cStart();
    ok = i2cWrite(addr << 1);
    for (int i = 0; ok && i < ntx; i++) ok = i2cWrite(tx[i]);
  }
  if (ok && nread) {
    i2cStart();
    ok = i2cWrite(addr << 1 | 1);
    for (uint32_t i = 0; ok && !i2cStuck && i < nread; i++) putHex(i2cRead(i + 1 < nread));
  }
  i2cStop();
  Serial.println(i2cStuck ? "error: clock stuck low" : ok ? "ok" : "error: no ack");
}

// --- SPI master, mode 0, MSB first ---
static uint8_t spiByte(uint8_t out) {
  uint8_t in = 0;
  for (int i = 7; i >= 0; i--) {
    digitalWrite(MOSI_PIN, out >> i & 1);
    digitalWrite(SCK_PIN, HIGH);
    in = in << 1 | (digitalRead(MISO_PIN) ? 1 : 0);
    digitalWrite(SCK_PIN, LOW);
  }
  return in;
}

static void cmdSpi(uint32_t nread, const uint8_t *tx, int ntx) {
  digitalWrite(CS_PIN, HIGH);
  digitalWrite(SCK_PIN, LOW);
  pinMode(CS_PIN, OUTPUT);
  pinMode(SCK_PIN, OUTPUT);
  pinMode(MOSI_PIN, OUTPUT);
  pinMode(MISO_PIN, INPUT);
  digitalWrite(CS_PIN, LOW);
  for (int i = 0; i < ntx; i++) spiByte(tx[i]);
  for (uint32_t i = 0; i < nread && putHex(spiByte(0)); i++) {}
  digitalWrite(CS_PIN, HIGH);
  Serial.println("ok");
}

static void cmdAdc() {  // ponytail: assumes VDDA = 3300 mV, use VREFINT if accuracy matters
  analogReadResolution(12);
  for (uint32_t pin : {(uint32_t)PA0, (uint32_t)PA1}) {
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += analogRead(pin);
    Serial.print(sum * 3300 / (16 * 4095));
    Serial.print(" mV ");
  }
  Serial.println("ok");
}

// Leave the target alone when command mode ends.
static void toolsRelease() {
  for (uint8_t p : {SCL_PIN, SDA_PIN, CS_PIN, SCK_PIN, MISO_PIN, MOSI_PIN}) pinMode(p, INPUT);
}

static bool parseNum(const char *s, int base, uint32_t max, uint32_t *out) {
  if (!s || !isxdigit((unsigned char)*s)) return false;
  char *end;
  unsigned long v = strtoul(s, &end, base);
  if (*end || v > max) return false;
  *out = v;
  return true;
}

static void runCommand(char *line) {
  char *cmd = strtok(line, " ");
  if (!cmd) return;
  if (!strcmp(cmd, "scan")) return cmdScan();
  if (!strcmp(cmd, "adc")) return cmdAdc();
  bool i2c = !strcmp(cmd, "i2c");
  if (i2c || !strcmp(cmd, "spi")) {
    uint32_t addr = 0, nread = 0, v;
    uint8_t tx[64];
    int ntx = 0;
    bool ok = !i2c || parseNum(strtok(NULL, " "), 16, 0x7F, &addr);
    ok = ok && parseNum(strtok(NULL, " "), 10, i2c ? 65536 : 0x1000000, &nread);
    for (char *t; ok && (t = strtok(NULL, " "));) {
      ok = ntx < (int)sizeof tx && parseNum(t, 16, 0xFF, &v);
      if (ok) tx[ntx++] = v;
    }
    if (ok) return i2c ? cmdI2c(addr, nread, tx, ntx) : cmdSpi(nread, tx, ntx);
  }
  Serial.println("scan | i2c <addr> <nread> [hex..] | spi <nread> [hex..] | adc");
}

static void toolsPoll() {
  static char line[220];
  static size_t len;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r' || c == '\n') {
      if (len >= sizeof line) Serial.println("error: line too long");
      else { line[len] = 0; runCommand(line); }
      len = 0;
    } else if (len < sizeof line) {
      if (len < sizeof line - 1) line[len] = c;
      len++;  // == sizeof line marks overflow
    }
  }
}
