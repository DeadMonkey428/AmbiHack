"""Loopback test for a USB-serial adapter: bridge its TX and RX, then run
    python tools/loopback_test.py COM16
A good adapter reports 0 lost and 0 wrong at every baud rate."""
import os
import sys

import serial

port = sys.argv[1]
bauds = [int(b) for b in sys.argv[2:]] or [115200]
ok = True
for baud in bauds:
    with serial.Serial(port, baud, timeout=1) as s:
        s.reset_input_buffer()
        lost = wrong = 0
        for _ in range(64):  # small packets so no buffer overflows
            data = os.urandom(256)
            s.write(data)
            got = s.read(256)
            lost += 256 - len(got)
            wrong += sum(a != b for a, b in zip(data, got))
    print(f"{baud:7d}  bytes 16384  lost {lost}  wrong {wrong}")
    ok &= lost == 0 and wrong == 0
sys.exit(0 if ok else 1)
