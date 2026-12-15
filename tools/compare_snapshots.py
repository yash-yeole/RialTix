#!/usr/bin/env python3
"""Compare two snapshot files line by line, or check one against the documented format.

    python3 tools/compare_snapshots.py A B [--depth N]    first difference, and how many lines differ
    python3 tools/compare_snapshots.py --check A [--depth N]

The format is docs/itch-notes.md §9, one line per order message for a tracked symbol:

    <index>|<symbol>|<timestamp>|<bids>|<asks>
    2817364|AAPL|34200012345678|1500100:200:2,1500000:100:1|1500200:300:1

Both modes also check every line of every file named:
- five fields; decimal integers without leading zeros; a symbol of 1 to 8 printable characters;
- each side empty or price:qty:orders levels joined by ",", with qty >= orders >= 1;
- bid prices strictly falling and ask prices strictly rising (best first);
- at most N levels per side with --depth N;
- frame indexes strictly increasing and timestamps never decreasing down the file;
- every line ends with a newline.

C++ (rialtix_replay --snapshots) and Python (tools/ref_book.py) must write identical text, so a
difference in any byte is a mismatch. Lines are compared by position: after the first
difference, later lines usually differ too.

Exit codes: 0 identical (or format OK), 1 the files differ, 2 usage or I/O error,
3 a format error.
"""

import argparse
import itertools
import re
import sys

NUMBER = r"(?:0|[1-9][0-9]*)"
POSITIVE = r"[1-9][0-9]*"
LEVEL = NUMBER + ":" + POSITIVE + ":" + POSITIVE
SIDE = "(?:" + LEVEL + "(?:," + LEVEL + ")*)?"
SYMBOL = r"[!-{}~]{1,8}"  # printable ASCII except space and "|"
LINE = re.compile(
    "(" + NUMBER + r")\|(" + SYMBOL + r")\|(" + NUMBER + r")\|(" + SIDE + r")\|(" + SIDE + ")")
FIELDS = ("index", "symbol", "timestamp", "bids", "asks")
MAX_FORMAT_ERRORS = 10


def levels(side):
    return [tuple(int(x) for x in level.split(":")) for level in side.split(",")] if side else []


class FormatChecker:
    """Checks one file's lines in order; keeps the first few problems."""

    def __init__(self, name, depth):
        self.name = name
        self.depth = depth
        self.lines = 0
        self.errors = 0
        self.messages = []
        self.prev_index = -1
        self.prev_ts = -1

    def fail(self, lineno, text):
        self.errors += 1
        if len(self.messages) < MAX_FORMAT_ERRORS:
            self.messages.append(f"{self.name}:{lineno}: {text}")

    def check(self, lineno, raw):
        self.lines += 1
        if not raw.endswith(b"\n"):
            self.fail(lineno, "no newline at the end of the line")
        try:
            line = raw.rstrip(b"\n").decode("ascii")
        except UnicodeDecodeError:
            self.fail(lineno, "not ASCII")
            return
        m = LINE.fullmatch(line)
        if not m:
            self.fail(lineno, f"not <index>|<symbol>|<timestamp>|<bids>|<asks>: {line!r}")
            return
        index, ts = int(m.group(1)), int(m.group(3))
        if index <= self.prev_index:
            self.fail(lineno, f"index {index} does not follow {self.prev_index}")
        if ts < self.prev_ts:
            self.fail(lineno, f"timestamp {ts} is before {self.prev_ts}")
        self.prev_index, self.prev_ts = index, ts
        for name, side, falling in (("bids", m.group(4), True), ("asks", m.group(5), False)):
            side_levels = levels(side)
            if self.depth is not None and len(side_levels) > self.depth:
                self.fail(lineno, f"{name}: {len(side_levels)} levels, more than --depth "
                                  f"{self.depth}")
            for (p1, _, _), (p2, _, _) in zip(side_levels, side_levels[1:]):
                if (p2 >= p1) if falling else (p2 <= p1):
                    self.fail(lineno, f"{name}: prices not best first ({p1} then {p2})")
                    break
            for price, qty, orders in side_levels:
                if qty < orders:
                    self.fail(lineno, f"{name}: level {price} has qty {qty} < orders {orders}")
                    break

    def report(self):
        for message in self.messages:
            print(message, file=sys.stderr)
        if self.errors > len(self.messages):
            print(f"{self.name}: ... {self.errors - len(self.messages)} more format errors",
                  file=sys.stderr)


def describe(a, b):
    """Which fields of two differing lines differ, and how."""
    fa = a.rstrip("\n").split("|")
    fb = b.rstrip("\n").split("|")
    if len(fa) != len(FIELDS) or len(fb) != len(FIELDS):
        return "the lines do not both have five fields"
    parts = []
    for name, x, y in zip(FIELDS, fa, fb):
        if x == y:
            continue
        if name in ("bids", "asks"):
            lx, ly = x.split(",") if x else [], y.split(",") if y else []
            for i, (u, v) in enumerate(itertools.zip_longest(lx, ly, fillvalue="(none)")):
                if u != v:
                    parts.append(f"{name} level {i + 1}: {u} vs {v}")
                    break
        else:
            parts.append(f"{name}: {x} vs {y}")
    return "; ".join(parts) if parts else "line endings"


def open_lines(path):
    return open(path, "rb")


def run_check(path, depth):
    checker = FormatChecker(path, depth)
    with open_lines(path) as f:
        for lineno, raw in enumerate(f, 1):
            checker.check(lineno, raw)
    checker.report()
    if checker.errors:
        print(f"FORMAT ERRORS: {checker.errors:,} in {checker.lines:,} lines of {path}")
        return 3
    print(f"format OK: {checker.lines:,} lines in {path}")
    return 0


def run_compare(path_a, path_b, depth):
    check_a = FormatChecker(path_a, depth)
    check_b = FormatChecker(path_b, depth)
    first = None
    differing = 0
    with open_lines(path_a) as fa, open_lines(path_b) as fb:
        for lineno, (a, b) in enumerate(itertools.zip_longest(fa, fb), 1):
            if a is not None:
                check_a.check(lineno, a)
            if b is not None:
                check_b.check(lineno, b)
            if a != b:
                differing += 1
                if first is None:
                    first = (lineno, a, b)
    check_a.report()
    check_b.report()

    print(f"lines: {path_a} {check_a.lines:,}, {path_b} {check_b.lines:,}")
    if first is None:
        print("identical")
    else:
        lineno, a, b = first
        print(f"first difference at line {lineno:,}:")
        print(f"  {path_a}: {a.decode('ascii', 'replace').rstrip() if a else '(end of file)'}")
        print(f"  {path_b}: {b.decode('ascii', 'replace').rstrip() if b else '(end of file)'}")
        if a is not None and b is not None:
            print(f"  differs in: {describe(a.decode('ascii', 'replace'), b.decode('ascii', 'replace'))}")
        print(f"{differing:,} lines differ by position")
    if check_a.errors or check_b.errors:
        print(f"FORMAT ERRORS: {check_a.errors:,} in {path_a}, {check_b.errors:,} in {path_b}")
        return 3
    return 0 if first is None else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("files", nargs="+", metavar="FILE")
    parser.add_argument("--check", action="store_true",
                        help="check one file's format instead of comparing two")
    parser.add_argument("--depth", type=int, metavar="N",
                        help="fail a line with more than N levels on a side")
    args = parser.parse_args()
    if args.depth is not None and args.depth <= 0:
        parser.error("--depth must be positive")
    if args.check != (len(args.files) == 1) or len(args.files) > 2:
        parser.error("give two files to compare, or --check and one file")
    try:
        if args.check:
            return run_check(args.files[0], args.depth)
        return run_compare(args.files[0], args.files[1], args.depth)
    except OSError as e:
        print(f"compare_snapshots: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
