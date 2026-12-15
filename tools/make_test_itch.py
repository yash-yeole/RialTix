#!/usr/bin/env python3
"""Write a small synthetic ITCH 5.0 file for smoke tests (no market data).

    python3 tools/make_test_itch.py OUT [--truncate]

The file is a well-formed "day": system events O, S, Q, M, E, C; two stock directory messages;
and adds, executes, cancels, a replace and deletes on both stocks, so every book operation
runs and every order is gone by the end. --truncate appends the first 3 bytes of one more
frame, which rialtix_replay must report as a truncated tail (exit code 3).

CI runs rialtix_replay on it and checks the JSON report (docs/DESIGN.md §8).
"""

import argparse
import struct
import sys


class Day:
    def __init__(self):
        self.frames = []
        self.ts = 4 * 3600 * 10**9  # 04:00

    def _message(self, kind, locate, body):
        self.ts += 1_000_000
        header = struct.pack(">cHH", kind, locate, 0) + self.ts.to_bytes(6, "big")
        payload = header + body
        self.frames.append(struct.pack(">H", len(payload)) + payload)

    def system(self, code):
        self._message(b"S", 0, code)

    def directory(self, locate, symbol):
        # Stock, then 20 bytes this project does not decode.
        self._message(b"R", locate, symbol.ljust(8).encode() + b"\x00" * 20)

    def add(self, locate, ref, side, shares, price, symbol):
        body = struct.pack(">Qc I", ref, side, shares) + symbol.ljust(8).encode()
        self._message(b"A", locate, body + struct.pack(">I", price))

    def execute(self, locate, ref, shares):
        self._message(b"E", locate, struct.pack(">QIQ", ref, shares, ref))

    def cancel(self, locate, ref, shares):
        self._message(b"X", locate, struct.pack(">QI", ref, shares))

    def delete(self, locate, ref):
        self._message(b"D", locate, struct.pack(">Q", ref))

    def replace(self, locate, old_ref, new_ref, shares, price):
        self._message(b"U", locate, struct.pack(">QQII", old_ref, new_ref, shares, price))


def build():
    d = Day()
    d.system(b"O")
    d.directory(1, "AAAA")
    d.directory(2, "BBBB")
    d.system(b"S")
    d.add(1, 1, b"B", 100, 1_000_000, "AAAA")
    d.add(1, 2, b"S", 200, 1_010_000, "AAAA")
    d.add(2, 3, b"B", 50, 250_000, "BBBB")
    d.system(b"Q")
    d.execute(1, 1, 40)
    d.cancel(1, 2, 50)
    d.replace(1, 1, 4, 60, 1_000_500)
    d.add(2, 5, b"S", 70, 251_000, "BBBB")
    d.execute(2, 3, 50)  # full fill: no delete follows
    d.system(b"M")
    d.delete(1, 4)
    d.delete(1, 2)
    d.delete(2, 5)
    d.system(b"E")
    d.system(b"C")
    return b"".join(d.frames)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("out")
    parser.add_argument("--truncate", action="store_true")
    args = parser.parse_args()
    data = build()
    if args.truncate:
        data += b"\x00\x13D"
    with open(args.out, "wb") as f:
        f.write(data)
    return 0


if __name__ == "__main__":
    sys.exit(main())
