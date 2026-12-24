#!/usr/bin/env python3
"""The heaviest fight of PERF.md, on a boss that survives it: two units cast three times Gemini Blade (chain
family Bolting Strike, 27 hits each), two cast three times Summer - Radiant Sun (Absolute Mirror of Equity, 24 hits
each), all at the same time. The chain reaches about 100. Needs a running game at Home with a save of
tests/make_save.py FILES_FOLDER heavy.
heavy.py [MS]   casts twice (the first time loads the effects) and shows the frame times of both.
With MS, profile.txt has only the frames of the second time that took longer."""
import sys
from game import Screen, go, play, settle

PANELS = ((180, 815), (180, 945), (180, 1075), (540, 815), (540, 945), (540, 1075))  # units 1, 3, 5, 2, 4, 6


def to_the_boss():
    """Vortex, Nemeses, Challenges, Season 5, Final Trial Rush."""
    settle()
    for step in ("655,890", "360,860", "500,190", "360,360", "500,100", "460,372", "360,650", "330,395"):
        go(step)
        play("sleep 1.5")
    while True:
        s = settle()
        if s.scene == "MissionChallengeScene":
            go("Next")
        elif s.scene == "SupportSelectScene":
            go("360,430")
        elif s.scene == "ReadyForMissionScene":
            play("tap 360 1085", "wait scene WaveBattleScene 60", "sleep 5")
            return
        else:
            sys.exit(f"not on the way to the boss: {s}")


def tap_skill(name, times):
    for _ in range(8):
        found = next((i for i in Screen().texts if i[5] == name and 755 < i[2] < 1080), None)
        if found:
            for _ in range(times):
                play(f"tap {found[1] + 60} {found[2] + 45}", "sleep 0.8")
            return
        play("drag 360 1050 360 900 0.4", "sleep 0.8")
    sys.exit(f"no {name}: {Screen()}")


def command(panel, triple, skill):
    x, y = panel
    play(f"drag {x - 80} {y} {x + 140} {y} 0.2", "wait scene BattleAbilityMenuScene 5", "sleep 1")
    tap_skill(triple, 1)
    tap_skill(skill, 3)
    play("wait scene WaveBattleScene 5", "sleep 0.5")


def tap(*panels):
    return [f"tap {x} {y}" for x, y in panels]


def cast(filter):
    play("sleep 1", *tap(*PANELS[:4]), "frames", "profile start")
    print("\n".join(play("sleep 4.6", "frames", f"profile stop {filter}").splitlines()[:3]), flush=True)


to_the_boss()
for n, panel in enumerate(PANELS[:4]):
    command(panel, *(("Crystal Trinity", "Gemini Blade") if n < 2 else ("Summer Rush", "Summer - Radiant Sun")))
print("first time")
cast("")
play("sleep 2", *tap(*PANELS[4:]), "sleep 13", "tap 332 1192", "sleep 2")  # end of the turn, RELOAD
print("second time")
cast(sys.argv[1] if len(sys.argv) > 1 else "")
