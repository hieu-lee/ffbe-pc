#!/bin/bash
# Start on View Units in a wide development game with at least ten standard units.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
play() { tools/play.sh "$@"; }
grep -q '^scene UnitListScene$' <<< "$(play screen)"
for order in Rarity Level Rarity; do
    x=798
    if [ "$order" = Level ]; then x=486; fi
    play 'tap 1092 108' 'wait scene UnitListSortFilterSettingScene 10' 'sleep 1' \
        "tap $x 178" 'sleep 0.5' 'tap 640 548' 'wait scene UnitListScene 10' 'sleep 1' >/dev/null
    grep -Eq "^t .* $order$" <<< "$(play screen)"
    # A stale unit can occupy a neighbour's cell, leaving only its rarity label behind.
    python3 - <<'PY'
import re, subprocess, sys
# A large roster is laid out in batches of ten. Offscreen targets can still
# occupy their old slots when the first row has already appeared.
for attempt in range(9):
    tree = subprocess.check_output(["tools/play.sh", "tree"], text=True)
    slots = re.findall(r"TouchObject (-?\d+),(-?\d+) 118x168 ", tree)
    if len(set(slots)) == len(slots):
        break
    visible = [(x, y) for x, y in slots if int(y) < 606]
    if attempt == 8 or len(set(visible)) != len(visible):
        sys.exit("Duplicate unit positions")
    subprocess.run(["tools/play.sh", "sleep 0.5"], check=True, stdout=subprocess.DEVNULL)
stands = re.findall(r"GameSprite (-?\d+),(-?\d+) 148x168 .*?unit_charastand[.]png", tree)
if len(slots) < 10:
    sys.exit("Missing unit positions")
# The game can omit art below the clip. Compare every position on the first row.
top = min(int(y) for x, y in slots)
row = [6, 133, 260, 387, 514, 646, 773, 900, 1027, 1154]
if sorted(int(x) for x, y in slots if int(y) == top) != row:
    sys.exit("Missing first-row tap targets")
if sorted(int(x) + 15 for x, y in stands if int(y) == top) != row:
    sys.exit("Unit stands and tap targets do not match")
PY
    echo "ok     unit positions after sorting by $order"
done
