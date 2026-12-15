#!/usr/bin/env bash
# End-to-end smoke test on a synthetic day (no market data), run by CI after the unit tests.
#
#   bash tools/smoke_test.sh <path to rialtix_replay>
#
# Checks: the JSON report parses with schema 1 (docs/DESIGN.md §8); stdin works; a truncated
# file exits 3; slice_itch.py cuts whole frames; and the snapshot lines for the synthetic day
# equal a hand-derived expected file, as checked by compare_snapshots.py.
set -euo pipefail

bin=$1
tools=$(dirname "$0")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
day="$tmp/day.itch"

python3 "$tools/make_test_itch.py" "$day"

# Report and checkpoints.
"$bin" --file "$day" --checkpoint-every 5 --report "$tmp/report.json" > /dev/null
python3 - "$tmp/report.json" <<'EOF'
import json, sys
r = json.load(open(sys.argv[1]))
assert r["schema"] == 1, r["schema"]
assert r["status"]["exit_code"] == 0, r["status"]
assert r["messages"]["total"] == 19, r["messages"]
assert r["book"]["live_orders"] == 0, r["book"]
assert [c["messages"] for c in r["checkpoints"]] == [5, 10, 15], r["checkpoints"]
assert r["timing"]["clock"] == "monotonic_raw", r["timing"]
EOF
echo "report: ok"

# stdin.
"$bin" --file - < "$day" > /dev/null
echo "stdin: ok"

# A truncated file must exit 3.
python3 "$tools/make_test_itch.py" --truncate "$tmp/cut.itch"
code=0
"$bin" --file "$tmp/cut.itch" > /dev/null || code=$?
test "$code" -eq 3
echo "truncated input: exit 3 ok"

# Slices: through the S/Q event (frame 7) and 3 more frames.
python3 "$tools/slice_itch.py" "$day" "$tmp/slice.itch" --past-event Q:3 2> /dev/null
"$bin" --file "$tmp/slice.itch" --report "$tmp/slice.json" > /dev/null
python3 -c '
import json, sys
r = json.load(open(sys.argv[1]))
assert r["messages"]["total"] == 11 and r["status"]["exit_code"] == 0, r["messages"]
' "$tmp/slice.json"
code=0
python3 "$tools/slice_itch.py" "$day" "$tmp/long.itch" --messages 20 2> /dev/null || code=$?
test "$code" -eq 3
echo "slices: ok"

# Snapshots against hand-derived lines (docs/itch-notes.md §9). Frame k has timestamp
# 04:00 + (k + 1) ms; AAAA is locate 1 and BBBB locate 2.
"$bin" --file "$day" --track AAAA,BBBB --snapshots "$tmp/snap.txt" > /dev/null
cat > "$tmp/expected.txt" <<'EOF'
4|AAAA|14400005000000|1000000:100:1|
5|AAAA|14400006000000|1000000:100:1|1010000:200:1
6|BBBB|14400007000000|250000:50:1|
8|AAAA|14400009000000|1000000:60:1|1010000:200:1
9|AAAA|14400010000000|1000000:60:1|1010000:150:1
10|AAAA|14400011000000|1000500:60:1|1010000:150:1
11|BBBB|14400012000000|250000:50:1|251000:70:1
12|BBBB|14400013000000||251000:70:1
14|AAAA|14400015000000||1010000:150:1
15|AAAA|14400016000000||
16|BBBB|14400017000000||
EOF
python3 "$tools/compare_snapshots.py" --check "$tmp/snap.txt" --depth 5 > /dev/null
python3 "$tools/compare_snapshots.py" "$tmp/expected.txt" "$tmp/snap.txt" > /dev/null
sed 's/1010000:150:1/1010000:151:1/' "$tmp/snap.txt" > "$tmp/changed.txt"
code=0
python3 "$tools/compare_snapshots.py" "$tmp/snap.txt" "$tmp/changed.txt" > /dev/null || code=$?
test "$code" -eq 1
echo "snapshots: ok"
