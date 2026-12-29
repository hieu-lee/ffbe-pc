#!/usr/bin/env python3
"""Check wide tools/play.sh tree captures of the unit conversion dialogs on stdin.

Capture the instructions before tapping Convert or the progress window during
conversion. Run once per path so a missing dialog fails the check.
"""
import re
import sys


def layer(frame, number):
    return frame.split(f" layer {number} clip", 1)[1].split(" ScrlLayer ", 1)[0]


def boxes(text, kind):
    for match in re.finditer(rf"^ +(?:{kind}) (-?\d+),(-?\d+) (\d+)x(\d+) ", text, re.M):
        yield tuple(map(int, match.groups()))


def centered(rect):
    # The upright bar's decorative ends and fill have slightly different centres.
    assert abs(rect[0] + rect[2] / 2 - 640) <= 5, rect


def inside(panel, child):
    x, y, w, h = panel
    left, top, width, height = child
    assert x <= left and left + width <= x + w and y <= top and top + height <= y + h, (panel, child)


count = 0
for frame in re.split("^UnitEnhanceTransformPointScene ", sys.stdin.read(), flags=re.M)[1:]:
    progress = " layer 114 clip" in frame
    panel, = boxes(layer(frame, 114 if progress else 111), "GameScale9Sprite")
    content = layer(frame, 115 if progress else 112)
    centered(panel)
    for child in boxes(content, "GameSprite|GameScale9Sprite|StringLabel|TouchObject"):
        inside(panel, child)
    if progress:
        assert '"Converting into points."' in content and '"Please wait."' in content
        base, border = boxes(content, "GameSprite")
        centered(base)
        assert base == border, (base, border)
        percent = next(line for line in content.splitlines() if line.endswith('%"'))
        centered(next(boxes(percent, "StringLabel")))
        # The empty fill is positioned on the first update after the dialog opens.
        if not percent.endswith('"0%"'):
            fill, = boxes(content, "N7cocos2d13ProgressTimerE")
            inside(base, fill)
            centered(fill)
    else:
        assert '"Convert"' in content and "tag 520" in content
        button, = boxes(content, "TouchObject")
        centered(button)
    count += 1
if not count:
    sys.exit("no unit conversion dialog found")
print("ok    ", count, "unit conversion frames")
