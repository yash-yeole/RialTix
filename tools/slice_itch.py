#!/usr/bin/env python3
"""Cut a prefix of an ITCH 5.0 file, in whole frames (docs/DESIGN.md §1: slices are prefixes).

    python3 tools/slice_itch.py IN OUT --messages N
    python3 tools/slice_itch.py IN OUT --past-event CODE:N

--messages N         keep the first N frames.
--past-event CODE:N  keep every frame up to and including the first System Event (S) whose
                     event code is CODE, then N more. Q:10000000 keeps everything through the
                     start of market hours (09:30) and 10M frames after it.

IN may be "-" for stdin (pigz -dc file.gz | slice_itch.py - out ...), OUT "-" for stdout.
Frames are copied byte for byte, so the slice replays exactly like the start of the full file
and every frame index (snapshot format, docs/itch-notes.md §9) is the same in both.

Slices are market data: they live next to the raw file and are never committed.

Exit codes: 0 ok, 1 usage, 2 I/O error, 3 the input ended before the slice was complete
(too few frames, the event never came, or a frame cut off at the end).
"""

import argparse
import sys

CHUNK = 8 << 20
TYPE_SYSTEM_EVENT = ord("S")
EVENT_CODE_OFFSET = 11  # in the S payload
TIMESTAMP_OFFSET = 5


def parse_past_event(text):
    code, sep, count = text.partition(":")
    if not sep or len(code) != 1 or not count.isdigit():
        raise argparse.ArgumentTypeError("expected CODE:N, for example Q:10000000")
    return code.encode(), int(count)


def open_input(path):
    return sys.stdin.buffer if path == "-" else open(path, "rb")


def open_output(path):
    return sys.stdout.buffer if path == "-" else open(path, "wb")


def timestamp(payload, buf):
    start = payload + TIMESTAMP_OFFSET
    return int.from_bytes(buf[start:start + 6], "big")


def hhmmss(ns):
    s, ns = divmod(ns, 10**9)
    return f"{s // 3600:02d}:{s // 60 % 60:02d}:{s % 60:02d}.{ns:09d}"


def slice_frames(src, dst, limit, event):
    """Copy whole frames from src to dst until `limit` frames are kept.

    With limit None, the limit is set when the first S frame with event[0] as its code is
    copied: that frame's index + 1 + event[1].

    Returns (frames, bytes, last_timestamp, complete, events, leftover): events lists
    (index, code, timestamp) for every S frame copied; leftover is the size of an incomplete
    frame at the end of the input.
    """
    frames = 0
    written = 0
    last_ts = None
    events = []
    pending = b""
    while limit is None or frames < limit:
        chunk = src.read(CHUNK)
        if not chunk:
            break
        buf = pending + chunk if pending else chunk
        pos = 0
        end = len(buf)
        last_payload = -1
        last_length = 0
        while limit is None or frames < limit:
            if end - pos < 2:
                break
            length = (buf[pos] << 8) | buf[pos + 1]
            payload = pos + 2
            if end - payload < length:
                break
            if length > EVENT_CODE_OFFSET and buf[payload] == TYPE_SYSTEM_EVENT:
                code = buf[payload + EVENT_CODE_OFFSET:payload + EVENT_CODE_OFFSET + 1]
                events.append((frames, code.decode("ascii", "replace"), timestamp(payload, buf)))
                if limit is None and event is not None and code == event[0]:
                    limit = frames + 1 + event[1]
            last_payload = payload
            last_length = length
            pos = payload + length
            frames += 1
        if last_payload >= 0 and last_length >= TIMESTAMP_OFFSET + 6:
            last_ts = timestamp(last_payload, buf)
        dst.write(memoryview(buf)[:pos])
        written += pos
        pending = buf[pos:]
    complete = limit is not None and frames == limit
    return frames, written, last_ts, complete, events, len(pending)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("input", help="raw ITCH file, or - for stdin")
    parser.add_argument("output", help="slice to write, or - for stdout")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--messages", type=int, metavar="N", help="keep the first N frames")
    group.add_argument("--past-event", type=parse_past_event, metavar="CODE:N",
                       help="keep frames through the first S event CODE, then N more")
    args = parser.parse_args()
    if args.messages is not None and args.messages <= 0:
        parser.error("--messages must be positive")

    try:
        with open_input(args.input) as src, open_output(args.output) as dst:
            frames, written, last_ts, complete, events, leftover = slice_frames(
                src, dst, args.messages, args.past_event)
    except OSError as e:
        print(f"slice_itch: {e}", file=sys.stderr)
        return 2

    log = sys.stderr
    print(f"frames   {frames:,}", file=log)
    print(f"bytes    {written:,}", file=log)
    if last_ts is not None:
        print(f"last ts  {hhmmss(last_ts)}", file=log)
    for index, code, ts in events:
        print(f"S event  {code} at frame {index:,} ({hhmmss(ts)})", file=log)
    if not complete:
        if args.past_event and not any(code == args.past_event[0].decode() for _, code, _ in events):
            print(f"slice_itch: no S event with code {args.past_event[0].decode()} in the input",
                  file=log)
        elif leftover:
            print(f"slice_itch: the input ends inside a frame ({leftover} bytes)", file=log)
        else:
            print("slice_itch: the input ended before the slice was complete", file=log)
        return 3
    return 0


if __name__ == "__main__":
    sys.exit(main())
