#!/usr/bin/env python3
"""Plays on through talks and battles of a running game (tools/play.sh start) for some minutes.
advance.py MINUTES [STOP_SCENE]: taps talks, lets battles run on AUTO, presses the usual buttons."""
import os, re, subprocess, sys, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def play(*commands):
    r = subprocess.run([root + "/tools/play.sh", *commands], capture_output=True, text=True)
    if r.returncode > 1:
        sys.exit(r.stdout)
    return r.stdout


def screen():
    lines = play("screen").splitlines()
    items = [re.match(r"(.) +(-?\d+) +(-?\d+) +(-?\d+) +(-?\d+) ?(.*)", l) for l in lines[1:]]
    return lines[0].removeprefix("scene "), [(m[1], *map(int, m.groups()[1:5]), m[6]) for m in items if m]


PRESS = ("OK", "Ok", "Next", "NEXT", "Close", "CLOSE", "Yes", "Skip", "Start", "Tap to continue", "Depart")
end, last, auto = time.time() + float(sys.argv[1]) * 60, None, 0
while time.time() < end:
    scene, items = screen()
    texts = [i for i in items if i[0] == "t"]
    seen = scene + " | " + " / ".join(i[5] for i in texts)[:150]
    if seen != last:
        print(seen, flush=True)
    last = seen
    if len(sys.argv) > 2 and scene == sys.argv[2]:
        break
    button = next((i for i in texts if i[5] in PRESS), None)
    if button:
        play(f"tap {(button[1] + button[3]) // 2} {(button[2] + button[4]) // 2}", "sleep 0.6")
    elif any(i[0] == "b" and i[1:5] == (14, 11, 167, 101) for i in items):  # SKIP of a story scene
        play("tap 90 56", "sleep 1")
    elif scene == "MapScene":
        play("tap 360 1000", "sleep 0.4")
    elif any(i[2] < 60 and 60 < i[1] < 120 for i in texts):  # the name of a speaker
        play("tap 360 90", "sleep 0.4")
    elif "Battle" in scene:
        if time.time() - auto > 25:
            play("tap 66 1192")
            auto = time.time()
        play("sleep 1.5")
    else:
        play("tap 360 640", "sleep 0.8")
