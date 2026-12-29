#include <Arduino.h>

// ponytail: fixed baud, ignores the host's line coding. Run tools at 115200
// (ltchiptool -B 115200 -b 115200). Follow CDC line coding if faster reads matter.
static const uint32_t BAUD = 115200;

Uart Target(PA10, PA9);  // RX, TX = USART1

void setup() {
  Serial.begin(BAUD);  // USB CDC; baud is ignored
  Target.begin(BAUD);
  pinMode(PC13, OUTPUT);
  digitalWrite(PC13, LOW);  // on-board LED on = bridge running
}

void loop() {
  static uint32_t last;  // last transfer in either direction
  uint8_t buf[64];
  int n = Serial.available();
  if (n > 0) {
    n = Serial.readBytes(buf, min(n, (int)sizeof buf));
    Target.write(buf, n);
    last = millis();
  }
  n = min(Target.available(), (int)sizeof buf);
  for (int i = 0; i < n; i++) buf[i] = Target.read();
  if (n > 0) { Serial.write(buf, n); last = millis(); }
  // LED (active low): steady on = idle, blinking = data moving
  uint32_t now = millis();
  digitalWrite(PC13, last && now - last < 100 && (now / 50) % 2 ? HIGH : LOW);
}
