#!/usr/bin/env python3
"""Start at the top of Season 4 or 5, Limited Time, in a wide test game."""
import os
import re
import subprocess
from pathlib import Path

play = Path(__file__).resolve().parents[1] / "tools/play.sh"


def banners(tree):
    assert tree.startswith("GachaTopScene "), tree.splitlines()[0]
    taps = re.findall(r"TouchObject (\d+),(-?\d+) 640x(\d+) .* tag \d+", tree)
    art = re.findall(r"GameSprite (\d+),(-?\d+) 640x(\d+) .*static_banner/gacha/main/", tree)
    assert len(taps) == len(art), "banner count and touch targets differ"
    for (x, y, h), (left, top, height) in zip(sorted(taps), sorted(art)):
        assert (x, y) == (left, top) and abs(int(h) - int(height)) <= 1, (x, y, h, left, top, height)
    return [tuple(map(int, box)) for box in taps]


if __name__ == "__main__":
    if not os.getenv("EXVIUS_DEV"):
        raise SystemExit("Set EXVIUS_DEV to the test game")
    top = subprocess.check_output([play, "tree"], text=True)
    july = "gacha_20250715_SP_pickup_11ren_01.png"
    assert "Gacha-Lasswell FF4.png" in top or july in top, "open Season 4 or 5 Limited Time"
    rows = banners(top)
    assert rows[0][:2] == (0, 226)
    for i, (x, y, height) in enumerate(rows):
        assert x == (i % 2) * 640, (i, x, y)
        if i % 2:
            assert y == rows[i - 1][1], (i, x, y)
        elif i:
            assert y >= max(t + h for _, t, h in rows[i - 2:i]), (i, x, y)
    end = subprocess.check_output([play, "drag 310 560 310 -36000 .65", "sleep 1.5", "tree"], text=True)
    last = banners(end)
    assert len(last) == len(rows)
    assert 226 <= last[-1][1] and 550 <= max(y + h for _, y, h in last) <= 606, last[-2:]
    print(f"ok     {len(rows)} summon banners, matching taps and final row")
    if july in top:
        assert re.search(r"GameSprite 0,-?\d+ 640x392 .*" + re.escape(july), end)
        detail = subprocess.check_output([play, "tap 220 262", "wait scene GachaDetailScene", "sleep 2", "tree"], text=True)
        assert re.search(r"GameSprite 44[34],210 39[12]x240 .*" + re.escape(july), detail), "July art outside its slot"
        assert "TouchObject 488,465 304x136" in detail
        print("ok     July Step-Up artwork between title and summon button")
