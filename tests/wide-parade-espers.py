#!/usr/bin/env python3
"""Check a settled tools/play.sh tree from a wide six-unit Parade party."""
import re
import sys

stands = {}
frames = {}
icons = []
for line in sys.stdin:
    sprite = re.match(r" +GameSprite (-?\d+),(-?\d+) (\d+)x(\d+) @\w+ (?:tag (\d+) )?(.+)", line)
    if not sprite:
        continue
    rect = tuple(map(int, sprite.groups()[:4]))
    tag, image = sprite.groups()[4:]
    if tag and "/unit_charastand.png@" in image:
        stands[int(tag)] = rect
    elif tag and "/beast/" in image:
        frames[int(tag)] = rect
    elif image.startswith("beast_thum"):
        icons.append(rect)


def centre(rect):
    return rect[0] + rect[2] / 2


assert len(stands) == 6, stands
for tag, stand in stands.items():
    # Each esper takes its unit's touch tag plus 200, including after switching parties.
    frame = frames[tag + 200]
    # The tree rounds x and width separately.
    assert abs(centre(stand) - centre(frame)) <= 1.5, (tag, stand, frame)
for icon in icons:
    assert icon in frames.values(), icon
print("ok     six esper slots centred under their units,", len(icons), "equipped")
