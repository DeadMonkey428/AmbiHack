#include "tools.h"
#include "usbd_cdc_if.h"

// Baud rate and format follow the PC. Below 1200 baud (use 300) the port is a
// command line for I2C/SPI/ADC instead of a bridge.
static const uint32_t MIN_BAUD = 1200;

// Core bug: with the USB receive queue full, the core re-arms the endpoint with a
// null buffer, and the next packet crashes the chip. Doing nothing leaves the endpoint
// in NAK, so the PC waits; the next Serial.read()/readBytes() re-arms it properly.
extern "C" uint8_t __wrap_USBD_CDC_ClearBuffer(void *) { return 0; }

// Auto-reset outputs, open drain so they never feed an unpowered target. Same logic as
// the two transistors on ESP32 boards: both lines set (a terminal is open) = no reset.
static const uint8_t EN_PIN = PB8, IO0_PIN = PB9;
static volatile uint8_t hostLines;  // bit 0 = DTR, bit 1 = RTS
static int8_t (*coreControl)(uint8_t, uint8_t *, uint16_t);

static int8_t onControl(uint8_t cmd, uint8_t *buf, uint16_t len) {
  if (cmd == CDC_SET_CONTROL_LINE_STATE) hostLines = ((USBD_SetupReqTypedef *)buf)->wValue & 3;
  return coreControl(cmd, buf, len);
}

static void driveReset() {
  static uint32_t lastLow;
  uint8_t l = hostLines;
  digitalWrite(IO0_PIN, l == 1 ? LOW : HIGH);
  if (l == 2) { digitalWrite(EN_PIN, LOW); lastLow = millis(); }
  // The PC changes DTR and RTS one after the other: let IO0 settle before EN rises.
  else if (millis() - lastLow > 20) digitalWrite(EN_PIN, HIGH);
}

Uart Target(PA10, PA9);  // RX, TX = USART1
static bool commandMode;

// USART1 receive by circular DMA (channel 5): the core's interrupt per byte loses data
// from 460800 baud on. The core still does setup and transmit.
static uint8_t rxRing[1024];
static size_t rxPos;

static void startRxDma() {
  USART1->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_PEIE);
  USART1->CR3 &= ~USART_CR3_EIE;
  __HAL_RCC_DMA1_CLK_ENABLE();
  DMA1_Channel5->CCR = 0;
  DMA1_Channel5->CPAR = (uint32_t)&USART1->DR;
  DMA1_Channel5->CMAR = (uint32_t)rxRing;
  DMA1_Channel5->CNDTR = sizeof rxRing;
  rxPos = 0;
  DMA1_Channel5->CCR = DMA_CCR_PL | DMA_CCR_PSIZE_0 | DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_EN;
  USART1->CR3 |= USART_CR3_DMAR;
}

static int readRx(uint8_t *buf, int max) {
  size_t head = (sizeof rxRing - DMA1_Channel5->CNDTR) % sizeof rxRing;
  int n = 0;
  while (n < max && rxPos != head) {
    buf[n++] = rxRing[rxPos];
    rxPos = (rxPos + 1) % sizeof rxRing;
  }
  return n;
}

static uint32_t lineConfig() {
  bool two = Serial.stopbits() == USBSerial::TWO_STOP_BITS;
  switch (Serial.paritytype()) {
    case USBSerial::EVEN_PARITY: return two ? SERIAL_8E2 : SERIAL_8E1;
    case USBSerial::ODD_PARITY: return two ? SERIAL_8O2 : SERIAL_8O1;
    default: return two ? SERIAL_8N2 : SERIAL_8N1;
  }
}

static void followHost() {
  static uint32_t baud, config;
  uint32_t b = Serial.baud(), c = lineConfig();
  if (b == baud && c == config) return;
  baud = b;
  config = c;
  bool wasCommand = commandMode;
  commandMode = b < MIN_BAUD;
  if (wasCommand && !commandMode) toolsRelease();
  if (!commandMode) {
    Target.end();
    Target.begin(b, c);
    startRxDma();
  }
}

void setup() {
  Serial.begin(115200);  // USB CDC; the core reports 115200 until the PC sets a rate
  Serial.dtr(false);  // send to the PC even without DTR: esptool clears it after a reset
  coreControl = USBD_CDC_fops.Control;
  USBD_CDC_fops.Control = onControl;
  digitalWrite(EN_PIN, HIGH);
  digitalWrite(IO0_PIN, HIGH);
  pinMode(EN_PIN, OUTPUT_OPEN_DRAIN);
  pinMode(IO0_PIN, OUTPUT_OPEN_DRAIN);
  pinMode(PC13, OUTPUT);
  digitalWrite(PC13, LOW);  // on-board LED on = bridge running
  followHost();
}

void loop() {
  static uint32_t last;  // last transfer in either direction
  followHost();
  driveReset();
  if (commandMode) return toolsPoll();
  uint8_t buf[64];
  int n = Serial.available();
  if (n > 0) {
    n = Serial.readBytes(buf, min(n, (int)sizeof buf));
    Target.write(buf, n);
    last = millis();
  }
  n = readRx(buf, sizeof buf);
  if (n > 0) { Serial.write(buf, n); last = millis(); }
  // LED (active low): steady on = idle, blinking = data moving
  uint32_t now = millis();
  digitalWrite(PC13, last && now - last < 100 && (now / 50) % 2 ? HIGH : LOW);
}
