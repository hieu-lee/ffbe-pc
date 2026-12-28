#!/usr/bin/env python3
"""Plays a running game (tools/play.sh start) from Python. Also from the shell, for steps by hand:
game.py [PICTURE.png] go:X,Y go:"Label" battle ...  waits after each step until the page is there and closes help pages."""
import os, re, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.environ.get("EXVIUS_DEV", f"/mnt/c/Users/{os.environ['USER']}/AppData/Local/ffbe-pc-dev")
LOADING = ("ConnectScene", "StepScene", "DownloadSequencePopup", "MissionStartScene", "BaseScene", "LoginScene", "InitializeScene", "MissionEndScene")


def play(*commands):
    r = subprocess.run([ROOT + "/tools/play.sh", *commands], capture_output=True, text=True)
    if r.returncode > 1:
        sys.exit(r.stdout)
    return r.stdout


def stop_game():
    """Ends the running game, if any, and waits until it is gone."""
    program = subprocess.run(["wslpath", "-w", OUT + "/exvius.exe"], capture_output=True, text=True).stdout.strip()
    look = f"Get-Process exvius -ErrorAction SilentlyContinue | Where-Object Path -eq '{program}'"
    if not subprocess.run(["powershell.exe", "-NoProfile", "-Command", look], capture_output=True).stdout.strip():
        return
    play("quit")
    time.sleep(4)


class Screen:
    def __init__(self):
        lines = play("screen").splitlines()
        self.scene = lines[0].removeprefix("scene ")
        found = [re.match(r"(.) +(-?\d+) +(-?\d+) +(-?\d+) +(-?\d+) ?(.*)", line) for line in lines[1:]]
        self.items = [(m[1], *map(int, m.groups()[1:5]), m[6]) for m in found if m]
        self.texts = [i for i in self.items if i[0] == "t"]

    def find(self, text):
        exact = [i for i in self.texts if i[5] == text]
        return next(iter(exact or [i for i in self.texts if text in i[5]]), None)

    def button(self, *box):
        return any(i[0] == "b" and i[1:5] == box for i in self.items)

    def __str__(self):
        return self.scene + " | " + " / ".join(i[5] for i in self.texts)


def centre(item):
    return f"{(item[1] + item[3]) // 2} {(item[2] + item[4]) // 2}"


def settle(limit=60):
    """Waits until the page stands still; closes help pages and offers."""
    end, last = time.time() + limit, None
    while time.time() < end:
        s = Screen()
        if s.scene == "PictureTutoScene":
            play("tap 683 227", "sleep 1.2")
        elif s.scene == "ShopBundleDetailsScene":
            play("back", "sleep 1.2")
        elif s.scene not in LOADING and s.items and str(s) == last:
            return s
        else:
            play("sleep 0.7")
        last = str(s)
    return s


def go(where):
    before = Screen()
    if not re.fullmatch(r"-?\d+,-?\d+", where):
        item = before.find(where)
        if not item:
            sys.exit(f"no label {where!r} on {before}")
        where = centre(item).replace(" ", ",")
    play("tap " + where.replace(",", " "), "sleep 1.5")
    end = time.time() + 3
    while str(Screen()) == str(before) and time.time() < end:
        play("sleep 0.5")
    return settle()


def to_depart(s):
    """From the page behind a chosen quest to the one with Depart."""
    for _ in range(8):
        if s.scene == "ReadyForMissionScene":
            break
        if s.scene == "SupportSelectScene":
            alone = s.find("Depart without companion")
            play("tap " + (centre(alone) if alone and alone[2] < 700 else "360 430"), "wait scene ReadyForMissionScene 10")
            s = settle()
        else:
            button = s.find("Next") or s.find("OK")
            s = go(centre(button).replace(" ", ",")) if button else settle()
    return s


def battle(minutes=6):
    """From the page with Depart, or inside a battle, to the page after the results. Returns the scenes seen."""
    end, seen, auto = time.time() + minutes * 60, [], 0
    while time.time() < end:
        s = Screen()
        if not seen or seen[-1] != s.scene:
            seen.append(s.scene)
        if s.scene in LOADING:
            play("sleep 0.7")
        elif "BattleScene" in s.scene:
            if s.find("Continue") and s.find("Give Up"):
                return seen + ["LOST"]
            if any(i[2] < 60 and 60 < i[1] < 120 for i in s.texts):  # the name of a speaker
                play("tap 360 90", "sleep 0.3")
            elif time.time() - auto > 20:
                play("tap 66 1192", "sleep 1")
                auto = time.time()
            else:
                play("sleep 1")
        elif s.scene == "MapScene":
            play("tap 90 56" if s.button(14, 11, 167, 101) else "tap 360 1000", "sleep 0.6")
        elif s.scene.startswith("Result") or s.scene in ("PictureTutoScene", "RankUpScene"):
            button = next(filter(None, map(s.find, ("Next", "OK", "Close"))), None)
            play("tap " + (centre(button) if button else "360 1180"), "sleep 0.5", "tap 360 640", "sleep 0.5")
        elif any(x.startswith("Result") for x in seen):
            return seen
        elif s.find("Depart"):
            play("tap " + centre(s.find("Depart")), "sleep 1.5")
        else:
            return seen
    return seen + ["TIME"]


if __name__ == "__main__":
    steps = sys.argv[1:]
    picture = steps.pop(0) if steps and steps[0].endswith(".png") else None
    s = None
    for step in steps:
        s = go(step.removeprefix("go:")) if step.startswith("go:") else print(battle()) or settle()
    print(s or settle())
    if picture:
        play("shot " + picture)
