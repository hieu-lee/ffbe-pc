#!/usr/bin/env python3
"""Plays bosses and events of the Dimensional Vortex (Nemeses, Challenges) of a running game, each once: many
different battles, with other enemies, effects and music than the story. Starts at Home.
events.py MINUTES [SEASON [FIRST]]   SEASON 1 to 5; FIRST: how many entries of the list to pass over"""
import sys, time
from game import Screen, battle, go, play, settle

season = int(sys.argv[2]) if len(sys.argv) > 2 else 1
entry = int(sys.argv[3]) if len(sys.argv) > 3 else 0
end, number, last = time.time() + float(sys.argv[1]) * 60, 0, None


def to_the_list():
    s = settle()
    while s.scene != "HomeScene":
        if s.scene in ("GateScene", "GateDungeonScene"):
            s = go("62,45")  # Back
        elif s.scene in ("GateMissionScene", "DungeonScene", "AreaScene"):
            s = go("659,230")  # Home
        elif s.scene in ("WorldScene", "MissionChallengeScene", "SupportSelectScene", "ReadyForMissionScene", "ParadeAreaScene"):
            s = go("72,213")  # Back
        elif s.scene == "ConfirmScene":
            s = go("502,713")  # Yes
        elif s.scene == "BattleGameOverScene":
            s = go("360,1000")
        elif s.scene.startswith("Result") or "Battle" in s.scene:  # of an earlier run
            battle()
            s = settle()
        else:
            s = go("78,1208")
    play("sleep 1")
    if go("360,860").scene == "AreaScene":  # the map has a button to the vortex
        play("sleep 1")
        go("525,222")
    for step in ("500,190", "360,360", "500,100", f"460,{181 + 38 * season}"):
        go(step)
        play("sleep 1.5")


while time.time() < end:
    to_the_list()
    for _ in range(entry):
        play("drag 360 1000 360 719 1", "sleep 0.6")
    s = go("360,360")
    if s.scene == "GateDungeonScene":  # more lists below this one
        s = go("360,360")
    name = next((i[5] for i in s.texts if i[1] == 146), "?")
    quests = [i for i in s.texts if i[1] == 92 and i[2] > 270 and i[5]]
    if s.scene != "GateMissionScene" or name == last or not quests:
        print(f"{entry} {s}", flush=True)
        if name == last:
            break  # the end of the list
        entry += 1
        continue
    last = name
    entry += 1
    s = go(quests[0][5])
    for _ in range(8):
        if s.scene == "MissionChallengeScene":
            s = go("Next")
        elif s.scene == "SupportSelectScene":
            s = go("360,430")
        elif s.scene == "ReadyForMissionScene":
            break
        elif s.find("OK"):
            s = go("OK")
        else:
            s = settle()
    if s.scene != "ReadyForMissionScene":
        print(f"{entry} {name}: {s}", flush=True)
        continue
    play("frames", "tap 360 1085", "sleep 4")
    number += 1
    seen = battle(4)
    print(f"{time.strftime('%H:%M:%S')} {number} {name} - {quests[0][5]}: {' '.join(seen)}")
    print("   " + "\n   ".join(play("frames").splitlines()[:3]), flush=True)
    play(f"shot event{number}.png")
    if seen[-1] == "TIME" and Screen().scene == "MapScene":  # an exploration: leave it
        for step in ("661,1210", "406,55", "502,720"):
            go(step)
    elif seen[-1] == "BattleGameOverScene":
        go("360,1000")
    elif seen[-1] in ("LOST", "TIME"):
        s = Screen()
        button = s.find("Give Up")
        if not button:
            sys.exit(str(s))
        for step in ("Give Up", "Yes"):
            if settle().find(step):
                go(step)
