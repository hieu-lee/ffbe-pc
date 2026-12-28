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
    play tree | python3 -c '
import re, sys
tree = sys.stdin.read()
slots = re.findall(r"TouchObject (-?\d+),(-?\d+) 118x168 ", tree)
stands = re.findall(r"GameSprite (-?\d+),(-?\d+) 148x168 .*?unit_charastand[.]png", tree)
if len(slots) < 10 or len(set(slots)) != len(slots):
    sys.exit("Missing or duplicate unit positions")
# The game can omit art below the clip. Compare every position on the first row.
top = min(int(y) for x, y in slots)
row = [6, 133, 260, 387, 514, 646, 773, 900, 1027, 1154]
if sorted(int(x) for x, y in slots if int(y) == top) != row:
    sys.exit("Missing first-row tap targets")
if sorted(int(x) + 15 for x, y in stands if int(y) == top) != row:
    sys.exit("Unit stands and tap targets do not match")
'
    echo "ok     unit positions after sorting by $order"
done
