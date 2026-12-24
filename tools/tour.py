#!/usr/bin/env python3
"""Opens the pages behind the lower menu and the Home icons of a running game (tools/play.sh start),
closes the help that some show the first time, and takes a picture of each: tour.py [PREFIX]"""
import os, subprocess, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
prefix = sys.argv[1] if len(sys.argv) > 1 else "tour"


def play(*commands):
    r = subprocess.run([root + "/tools/play.sh", *commands], capture_output=True, text=True)
    if r.returncode > 1:
        sys.exit(r.stdout)
    return r.stdout


def scene():
    return play("screen").splitlines()[0].removeprefix("scene ")


def settle():
    for _ in range(12):
        name = scene()
        if name == "PictureTutoScene":
            play("tap 683 227", "sleep 1.5")
        elif name == "ShopBundleDetailsScene":
            play("tap 675 212", "sleep 1.5")
        elif name in ("ConnectScene", "StepScene", "DownloadSequencePopup"):
            play("sleep 1")
        else:
            play("sleep 1.5")
            if scene() == name:
                return name


PLACES = {"units": (192, 1208), "items": (303, 1208), "shop": (416, 1208), "summon": (528, 1208), "friends": (641, 1208), "home": (78, 1208),
          "gift": (80, 150), "daily": (164, 170), "calendar": (256, 160), "rewards": (352, 150), "panel": (460, 160), "quests": (560, 150), "mail": (668, 150)}
wanted = sys.argv[2:] or PLACES
settle()
for name in wanted:
    x, y = PLACES[name]
    if y < 1000 and scene() != "HomeScene":
        play("tap 78 1208", "sleep 3")
        settle()
    play(f"tap {x} {y}", "sleep 3")
    print(f"{name:10} {settle()}", flush=True)
    play(f"shot {prefix}-{name}.png")
