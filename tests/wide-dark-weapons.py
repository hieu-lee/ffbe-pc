#!/usr/bin/env python3
"""Check a wide tools/play.sh tree after buying Dark Apocalypse and Dark
Excalibur, restarting and scrolling to both. Leave Dark Death Penalty in stock.
"""
import re
import sys

tree = sys.stdin.read()
assert tree.startswith("sgSummonCoinStoreItemListScene ") and '"Moogle Guard Captain"' in tree
for name, x, tag, owned in (
    ("Dark Apocalypse", 128, 1014, True),
    ("Dark Excalibur", 128, 1016, True),
    ("Dark Death Penalty", 768, 1017, False),
):
    label = re.search(rf'StringLabel {x},(\d+) .* "{name}"', tree)
    assert label and 301 <= int(label[1]) <= 503, f"scroll to {name}"
    y = int(label[1])
    # Each digit occupies 15 pixels in the number atlas, starting with zero.
    digits = re.findall(rf"GameSprite (\d+),{y} 15x18 .* font/common_num18.png@(\d+),", tree)
    row = sorted((int(left) - x, int(u) // 15) for left, u in digits)
    assert [n for dx, n in row if 342 <= dx < 432] == [1, 0, 0, 0, 0], f"{name} price"
    assert [n for dx, n in row if 240 <= dx <= 262] == [0 if owned else 1], f"{name} stock"
    targets = re.findall(rf"TouchObject (-?\d+),(-?\d+) 112x80 .* tag {tag}$", tree, re.M)
    expected = [] if owned else [(str(x + 375), str(y + 22))]
    assert targets == expected, f"{name} Details button"
print("ok     original and added weapons, prices, stock and Details buttons")
