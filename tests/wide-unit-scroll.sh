#!/bin/bash
# Start on View Units, Standard, at the top of a long list (make_save.py many).
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
grep -q '^scene UnitListScene$' <<< "$(tools/play.sh screen)"
for y in 299 218 363 460; do
    tools/play.sh "drag 445 410 445 $y 0.5" 'sleep 0.8' tree | python3 -c '
import re, sys
tree = sys.stdin.read()
slots = re.findall(r"TouchObject (-?\d+),(-?\d+) 118x168 ", tree)
stands = re.findall(r"GameSprite (-?\d+),(-?\d+) 148x168 .*?unit_charastand[.]png", tree)
def visible(points, dx):
    return sorted((int(y), int(x) + dx) for x, y in points if int(y) < 606 and int(y) + 168 > 214)
targets = visible(slots, 0)
art = visible(stands, 15)
if len(targets) < 20 or len(set(targets)) != len(targets) or targets != art:
    sys.exit(f"Expected one portrait per visible unit after scrolling. Targets {targets}, stands {art}")
'
done
echo "ok     both halves of visible unit rows while scrolling in both directions"
