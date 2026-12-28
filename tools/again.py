#!/usr/bin/env python3
"""Plays one quest of a running game again and again: shows what each round leaves in memory, and how long the picture
stands still. Starts on a page with quests of the vortex, for example
game.py go:360,860 go:525,222 go:500,190 go:360,360 at Home.
again.py ROUNDS"""
import re, sys, time
from game import OUT, battle, go, play, settle, to_depart


def slow_frames(log):
    """Milliseconds of the frames above 100 ms, by the page that was open last."""
    times = {}
    scene = "?"
    for line in log.splitlines():
        if m := re.search(r"Current Scene=(\w+)", line):
            scene = m[1]
        elif m := re.search(r"a frame took (\d+) ms", line):
            times[scene] = times.get(scene, 0) + int(m[1])
    return times


rounds = int(sys.argv[1])
s = settle()
quest = next(i[5] for i in s.texts if i[1] == 92 and i[2] > 270 and i[5])
log = open(OUT + "/data/log.txt", errors="replace")
total = {}
for n in range(rounds):
    log.seek(0, 2)
    start = time.time()
    to_depart(go(quest))
    play("frames", "tap 360 1085", "sleep 3")
    seen = battle(8)
    s = settle()
    times = slow_frames(log.read())
    for k, v in times.items():
        total[k] = total.get(k, 0) + v
    memory = re.search(r"in RAM (\d+).*private (\d+)", play("memory"))
    work = play("frames").splitlines()[1:3]
    print(f"{n + 1}: {time.time() - start:.0f} s, stood still {sum(times.values()) / 1000:.1f} s, in RAM {memory[1]} MB, private {memory[2]} MB; {work[0]}", flush=True)
    if s.scene not in ("GateMissionScene", "DungeonScene") or not s.find(quest):
        sys.exit(f"cannot go on from {s}")
for k, v in sorted(total.items(), key=lambda x: -x[1])[:25]:
    print(f"{v / rounds:7.0f} ms a round, {k}")
