// PC test of command mode against a simulated I2C register device (0x48) and SPI flash.
// From a Visual Studio prompt in this folder:  cl /EHsc /std:c++17 /I. test_tools.cpp && test_tools
#include "../src/tools.h"
#include <cstdio>

FakeSerial Serial;
static int mode[NPINS], level[NPINS];
static bool pullups = true, stretchForever = false;

// I2C device: first written byte = register pointer, auto-increment
static uint8_t regs[256];
static bool devSda = true, active, reading, addressed, ackPhase, masterAck;
static int bits; static uint8_t shift, ptr; static int byteNo;
static bool lastScl = true, lastSda = true;
// SPI flash: 9F = JEDEC id, 03 aa aa aa = read (data = low address byte)
static bool lastSck, miso; static int sbits; static uint8_t srx, sout; static int sbyte; static uint8_t scmd; static uint32_t saddr;

static bool line(int p) { return mode[p] == OUTPUT_OPEN_DRAIN ? (level[p] && pullups) : pullups; }
static bool sclLine() { return line(PB6) && !stretchForever; }
static bool sdaLine() { return line(PB7) && devSda; }

static void i2cEdge() {
  bool c = sclLine(), d = sdaLine();
  if (c && lastScl && d != lastSda) {
    active = !d; bits = 0; byteNo = 0; ackPhase = reading = addressed = false; devSda = true;
  } else if (active && c && !lastScl) {
    if (ackPhase) masterAck = !d;
    else { if (!reading) shift = shift << 1 | (d ? 1 : 0); bits++; }
  } else if (active && !c && lastScl) {
    if (ackPhase) {
      ackPhase = false; devSda = true; bits = 0;
      if (reading) { if (!masterAck) reading = addressed = false; else shift = regs[ptr++]; }
    } else if (bits == 8) {
      ackPhase = true; devSda = true;
      if (!reading) {
        bool ack = false, startRead = false;
        if (byteNo == 0) { addressed = ack = (shift >> 1) == 0x48; startRead = ack && (shift & 1); }
        else if (addressed) { ack = true; if (byteNo == 1) ptr = shift; else regs[ptr++] = shift; }
        byteNo++; devSda = !ack;
        if (startRead) { reading = true; masterAck = true; lastScl = c; lastSda = sdaLine(); return; }
      }
    }
    if (reading && !ackPhase) devSda = shift >> (7 - bits) & 1;
  }
  lastScl = c; lastSda = sdaLine();
}
static void spiEdge(int pin) {
  if (pin == PA15) { sbits = sbyte = 0; saddr = 0; sout = 0; }
  if (level[PA15] || pin == PA15) { lastSck = level[PB3]; miso = sout >> 7; return; }
  bool c = level[PB3];
  if (c && !lastSck) {
    srx = srx << 1 | (level[PB5] ? 1 : 0);
    sbits++;
  } else if (!c && lastSck) {
    sout <<= 1;
    if (sbits == 8) {
      static const uint8_t id[] = {0xEF, 0x40, 0x16};
      sbits = 0;
      if (sbyte == 0) scmd = srx; else if (sbyte < 4) saddr = saddr << 8 | srx;
      sbyte++;
      sout = scmd == 0x9F ? (sbyte <= 3 ? id[sbyte - 1] : 0) : sbyte >= 4 ? (uint8_t)(saddr + sbyte - 4) : 0;
    }
    miso = sout >> 7;
  }
  lastSck = c;
}
static void changed(int p) { if (p == PB6 || p == PB7) i2cEdge(); if (p == PA15 || p == PB3) spiEdge(p); }
void pinMode(int p, int m) { mode[p] = m; if (p == PB6 || p == PB7) i2cEdge(); }
void digitalWrite(int p, int v) { if (level[p] == v) return; level[p] = v; changed(p); }
int digitalRead(int p) { return p == PB6 ? sclLine() : p == PB7 ? sdaLine() : p == PB4 ? miso : level[p]; }

static int failed;
static void check(const std::string &cmd, const std::string &want) {
  Serial.out.clear(); Serial.in = cmd + "\r\n"; toolsPoll();
  bool ok = Serial.out == want;
  if (!ok) failed++;
  printf("%s  %.40s\n", ok ? "ok  " : "FAIL", cmd.c_str());
  if (!ok) printf("  want %s  got  %s\n", want.c_str(), Serial.out.c_str());
}

int main() {
  const std::string help = "scan | i2c <addr> <nread> [hex..] | spi <nread> [hex..] | adc\n";
  check("scan", "48 \n");
  check("i2c 48 0 10 DE AD BE", "ok\n");
  check("i2c 48 3 10", "DE AD BE ok\n");
  check("i2c 48 1 11", "AD ok\n");
  check("i2c 48 2", "BE 00 ok\n");  // pointer continues at 0x12
  check("i2c 20 1 00", "error: no ack\n");
  check("spi 3 9F", "EF 40 16 ok\n");
  check("spi 4 03 00 01 FE", "FE FF 00 01 ok\n");
  check("adc", "3300 mV 0 mV ok\n");
  check("i2c 80 1", help);
  check("i2c 48 1 1FF", help);
  check("i2c 48 -1", help);
  check("spi", help);
  check("bogus", help);
  check(std::string(300, 'x'), "error: line too long\n");
  check("i2c 48 1 10", "DE ok\n");
  stretchForever = true;
  check("scan", "error: bus low (pull-ups to 3.3V missing?)\n");
  stretchForever = false; pullups = false;
  check("scan", "error: bus low (pull-ups to 3.3V missing?)\n");
  pullups = true;
  check("scan", "48 \n");
  toolsRelease();
  for (int p : {PA15, PB3, PB4, PB5, PB6, PB7}) if (mode[p] != INPUT) { failed++; printf("FAIL release\n"); }
  printf(failed ? "%d FAILED\n" : "all passed\n", failed);
  return failed != 0;
}
