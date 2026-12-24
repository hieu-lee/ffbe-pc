#!/usr/bin/env python3
"""Plays story quests of a running game from the world map on: always the next one that is new,
and all again when none is left.
story.py MINUTES. Prints the scenes and the frame times of each battle; pictures go to the development folder."""
import sys, time
from game import battle, go, play, settle

HEAD = 270  # below the title of the page
LOOK = ("600 900 150 900", "360 1000 360 400", "150 900 600 900", "360 400 360 1000")  # around the map
done, quest, end, number, looked = set(), "?", time.time() + float(sys.argv[1]) * 60, 0, 0
while time.time() < end:
    s = settle()
    if s.scene == "HomeScene":
        go("360,860")
        play("sleep 2")
    elif s.scene in ("GateScene", "GateMissionScene"):
        go("535,230")
    elif s.scene == "AreaScene":
        places = [i for i in s.texts if i[2] > HEAD and i[5] not in done and "Quest Report" not in i[5] and "ongoing" not in i[5]]
        if not places:
            if looked == len(LOOK):
                done.clear()
                looked = 0
            else:
                play(f"drag {LOOK[looked]} 0.4", "sleep 1")
                looked += 1
            continue
        looked = 0
        place = places[-1][5]
        go(place)
    elif s.scene == "DungeonScene":
        levels = [i for i in s.texts if i[1] == 173 and i[5].isdigit()]
        quests = [i for i in s.texts if i[1] == 92 and i[2] > HEAD and i[5] not in done]
        if not levels or not quests:
            done.add(place)
            play("tap 72 213", "sleep 2")
            continue
        quest = quests[0][5]
        done.add(quest)
        go(quest)
    elif s.scene == "TownConfirmScene":  # no quests there
        done.add(place)
        play("tap 223 827", "sleep 2")
    elif s.scene == "MissionChallengeScene":
        go("Next")
    elif s.scene == "SupportSelectScene":
        go("360,430")
    elif s.scene == "ReadyForMissionScene":
        play("frames", "tap 360 1085", "sleep 4")
        number += 1
        seen = battle(12)
        print(f"{time.strftime('%H:%M:%S')} {number} {quest}: {' '.join(seen)}")
        print("   " + "\n   ".join(play("frames").splitlines()[:3]), flush=True)
        play(f"shot story{number}.png")
        if seen[-1] in ("LOST", "TIME"):
            sys.exit(str(settle()))
    elif s.find("OK"):
        go("OK")
    elif s.find("Close"):
        go("Close")
    else:
        play("shot story-stop.png")
        sys.exit(f"cannot go on from {s}")
