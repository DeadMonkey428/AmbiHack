# To do

- [ ] **4K50/60 gaps** (with box 2, the TV on box 1 is not 4K): play a bright 4K60 picture and check in `/api/live`
      whether columns 5, 10 and 15 are black and columns 1/2, 6/7 and 12/13 are equal. So far this is only read from the
      code
      ([findings](findings.md#the-boxs-own-esp32-firmware-dump-of-a-second-box-2026-12-29)).
- [ ] If confirmed: fill columns 5 and 10 from their neighbours in AmbiHack, only when the gaps are really there.
- [x] Box 2: read the boot log on `esp_tx` and check that it says `(external)`. It does (2026-12-29).
- [ ] Box 2: find out what text its HDMI chip sends to the ESP32 (resolution? HDR type?).
- [ ] Try lower smoothing in AmbiHack, because the box already smooths the picture itself.
