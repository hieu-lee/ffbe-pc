#!/usr/bin/env python3
"""The measurements of PERF.md: starts, Home, scrolling through the units, a battle on AUTO.
measure.py [more arguments of exvius.exe], for example --hidden. Needs a save whose newest quest on the map is a battle."""
import subprocess, sys
from game import ROOT, Screen, go, play, settle


def start(*arguments):
    print(" ", subprocess.run([ROOT + "/tools/start_time.py", *arguments, *sys.argv[1:]], capture_output=True, text=True).stdout.strip(), flush=True)


def scene(name, *commands):
    play("frames")
    lines = play(*commands, "frames", "memory").splitlines()
    print(f"{name}\n  " + "\n  ".join(lines[:4]), flush=True)


print("start: cold, then three times warm")
start("cold")
play("sleep 12")
for _ in range(3):
    start()
settle()
play("sleep 5")
scene("Home", "sleep 20")

go("192,1208")
go("List")
scene("units, scrolling", *["drag 360 1000 360 500 0.3", "sleep 0.7", "drag 360 1000 360 500 0.3", "sleep 0.7", "drag 360 500 360 1000 0.3", "sleep 0.7"] * 7)
play("shot measure-units.png")
go("78,1208")

if go("360,860").scene == "GateScene":  # Home shows the vortex in the middle, the map is on its left
    go("62,45")
    go("65,890")
    go("360,860")
play("sleep 2")
for _ in range(6):
    s = settle()
    if s.scene == "AreaScene":
        go([i for i in s.texts if i[2] > 270 and "Quest Report" not in i[5] and "ongoing" not in i[5]][-1][5])
    elif s.scene == "DungeonScene":
        go([i for i in s.texts if i[1] == 92 and i[2] > 270][0][5])
    elif s.scene == "MissionChallengeScene":
        go("Next")
    elif s.scene == "SupportSelectScene":
        go("360,430")
    elif s.scene == "ReadyForMissionScene":
        break
scene("from Depart into the battle", "tap 360 1085", "wait scene WaveBattleScene 60", "sleep 3")
while any(i[2] < 60 and 60 < i[1] < 120 for i in Screen().texts):  # somebody speaks
    play("tap 360 90", "sleep 0.4")
play("tap 66 1192", "sleep 1")
scene("battle on AUTO", "sleep 30")
play("shot measure-battle.png")
