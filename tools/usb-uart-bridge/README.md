# USB-UART bridge with I2C, SPI and ADC (Blue Pill, STM32F103C6)

One USB serial port, two modes, chosen by the baud rate the PC opens it with:

- **1200 baud and up:** UART bridge. Baud rate, parity and stop bits follow the PC; always 8 data bits.
- **300 baud:** command line for I2C, SPI and ADC. The UART receives nothing meanwhile.

| Function | Pins | 5 V tolerant input |
|---|---|---|
| UART TX / RX | PA9 / PA10 | yes |
| Auto-reset EN / IO0 | PB8 / PB9 | yes |
| I2C SCL / SDA | PB6 / PB7 | yes |
| SPI CS / SCK / MISO / MOSI | PA15 / PB3 / PB4 / PB5 | yes, except PB5 |
| ADC | PA0, PA1 | **no**, 3.3 V max |

PA11/PA12 are USB: leave them free. I2C needs pull-ups (most modules have them).
Never power one side of a wired link while the other is off (see `docs/install.md`).

## Auto-reset (DTR/RTS)

PB8 -> EN (reset), PB9 -> IO0 (boot select) lets esptool put an ESP32 into flash mode. Same logic as the
transistor pair on ESP32 boards: RTS only = EN low, DTR only = IO0 low, both or none = released. The pins are
open drain, so the target needs its usual pull-ups. Connect them straight to EN/IO0, not to a transistor circuit.

## Commands (300 baud, end with Enter, no echo)

Addresses (7 bit) and data in hex, read counts in decimal.

| Command | Does |
|---|---|
| `scan` | list I2C addresses |
| `i2c 48 2 00` | write `00` to device 0x48, then read 2 bytes |
| `i2c 48 0 01 60` | write only |
| `spi 3 9F` | send `9F`, then read 3 bytes (flash JEDEC ID) |
| `spi 256 03 00 00 00` | read 256 bytes from flash address 0 |
| `adc` | PA0 and PA1 in mV, assuming a 3.3 V supply |

SPI is mode 0, MSB first. I2C and SPI are bit-banged because the Arduino drivers do not fit into 32K.

## Build and test

`pio run`, `pio run -t upload` (ST-Link on the SWD pins).
Command mode has a PC test with simulated chips: see the top of `test/test_tools.cpp`.
