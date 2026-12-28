#!/usr/bin/env python3
"""Check one or more tools/play.sh tree captures from a fresh four-star story clear in wide mode."""
import re
import sys

slots = {(24, 200), (664, 200), (664, 352), (664, 504)}
seen = set()
complete = False
for frame in sys.stdin.read().split("ResultChallengeScene ")[1:]:
    stars = {(int(x), int(y)) for x, y in re.findall(r"^  N2ss6PlayerE (-?\d+),(-?\d+) 0x0 ", frame, re.M)}
    stars.discard((320, 489))  # COMPLETE below the initial reward
    if not stars:
        continue
    assert stars <= slots, f"stars outside their sockets: {stars - slots}"
    # The card layer shakes on impact. The animation origins stay fixed.
    dx, dy = map(int, re.search(r"ScrlLayer (-?\d+),(-?\d+) .* layer 5 clip", frame).groups())
    for x, y in stars:
        assert f"GameSprite {x+dx},{y+dy} 96x96 " in frame, f"missing socket at {x},{y}"
    seen |= stars
    if stars != slots:
        continue
    assert "TouchObject 298,612 214x100 " in frame, "Repeat"
    assert "TouchObject 533,612 214x100 " in frame, "Next"
    assert re.search(rf'StringLabel \d+,{336+dy} .* "Completion rewards', frame), "mailbox notice"
    complete = True
if not complete:
    sys.exit(f"no frame with all four stars, seen {seen}")
print("ok     all four stars, mailbox notice and footer")
