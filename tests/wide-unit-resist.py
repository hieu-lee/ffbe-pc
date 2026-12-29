#!/usr/bin/env python3
"""Check the visible ailments on Unit Details before a swipe, at the end and back."""
import re
import sys


def visible_ailments(tree):
    layer, = (part for part in tree.split(" ScrlLayer ") if "badstatus_icon_40.png" in part)
    # Layer clips count from below, sprite positions from above.
    left, bottom, width, height = map(int, re.search(r"clip (-?\d+),(-?\d+) (\d+)x(\d+)", layer).groups())
    icons = re.findall(r"GameSprite (-?\d+),(-?\d+) (\d+)x(\d+) .*badstatus_icon_40.png@(\d+),", layer)
    visible = []
    for x, y, w, h, source in (map(int, icon) for icon in icons):
        if left <= x and x + w <= left + width and bottom <= 720 - y - h and 720 - y <= bottom + height:
            visible.append((x, source))
    return [source for x, source in sorted(visible)]


frames = re.split("^UnitDetailScene ", sys.stdin.read(), flags=re.M)[1:]
first = [0, 40, 80, 120, 160, 200, 240, 280]
last = [40, 80, 120, 160, 200, 240, 280, 320]
shown = [visible_ailments(frame) for frame in frames]
assert shown == [first, last, first], shown
print("ok     eight visible ailment icons and the ninth reachable by swiping")
