#!/bin/bash
# Start at the top of Item Set on an empty slot with make_save.py many,
# no filters and ascending order. This only previews an item.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
play() { tools/play.sh "$@"; }
grid() {
    play tree | python3 -c '
import re, sys
tree = sys.stdin.read()
if not tree.startswith("ItemCarrySelectScene "):
    sys.exit("Expected Item Set")
for x in (10, 322, 634, 946):
    for y in (158, 274, 390, 506):
        for kind in ("GameSprite", "TouchObject"):
            if not re.search(fr"\b{kind} {x},{y} 306x108 ", tree):
                sys.exit(f"Missing {kind} at {x},{y}")
'
}
grid
# Reverse the order and keep only recovery items. Reusing old positions
# used to leave a label on its own in the third row.
play 'tap 1218 110' 'wait scene CarryItemSortFilterScene 10' 'sleep 1' \
    'tap 569 49' 'sleep 0.6' 'tap 795 300' 'sleep 0.5' \
    'tap 803 49' 'sleep 0.6' 'tap 417 550' 'sleep 0.4' 'tap 480 173' 'sleep 0.5' 'tap 640 551' \
    'wait scene ItemCarrySelectScene 10' 'sleep 1.2' >/dev/null
grid
# Pick a single-line name in the rightmost column. The preview also
# includes the dimmed grid, so only match the title in the dialog.
read -r y item < <(play screen | awk '$1=="t" && $2==1048 && ($3-172)%116==0 {
    print $3+32, substr($0,23); exit
}')
test -n "$item"
preview=$(play "tap 1098 $y" 'wait scene ItemCarryNumSelectScene 10' 'sleep 1' screen)
grep -Fq " $item" <<< "$(awk '/^t +479 +176 /' <<< "$preview")"
play back 'wait scene ItemCarrySelectScene 10' 'sleep 1' >/dev/null
echo "ok     four columns, recovery filter, right-hand item preview"
