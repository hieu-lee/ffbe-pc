#!/usr/bin/env python3
"""Opens the pages behind the lower menu and the Home icons of a running game (tools/play.sh start),
closes the help that some show the first time, and takes a picture of each: tour.py [PREFIX [PAGE..]]"""
import sys
from game import go, play, settle

PLACES = {"units": (192, 1208), "items": (303, 1208), "shop": (416, 1208), "summon": (528, 1208), "friends": (641, 1208), "home": (78, 1208),
          "gift": (80, 150), "daily": (164, 150), "calendar": (256, 160), "rewards": (352, 150), "panel": (460, 160), "quests": (560, 150), "mail": (668, 150)}
prefix = sys.argv[1] if len(sys.argv) > 1 else "tour"
s = settle()
for name in sys.argv[2:] or PLACES:
    x, y = PLACES[name]
    if y < 1000 and s.scene != "HomeScene":
        go("78,1208")
    s = go(f"{x},{y}")
    print(f"{name:10} {s.scene}", flush=True)
    play(f"shot {prefix}-{name}.png")
