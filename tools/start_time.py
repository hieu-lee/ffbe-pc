#!/usr/bin/env python3
"""Measures a start: seconds from the launch to the title and from the tap there to Home.
start_time.py [cold] [more arguments of exvius.exe]. The game keeps running."""
import os, subprocess, sys, time
from game import OUT, ROOT, play, stop_game

subprocess.run([ROOT + "/tools/dev.sh"], check=True)
stop_game()  # before the files go: it saves them again
arguments = sys.argv[1:]
if arguments[:1] == ["cold"]:
    del arguments[0]
    for i in range(2):
        if os.path.exists(f"{OUT}/data/translations{i}.bin"):
            os.remove(f"{OUT}/data/translations{i}.bin")
os.environ["LIMIT"] = "200"
start = time.time()
play("start", *arguments)
if "FAILED" in play("wait title 100"):
    sys.exit("the title did not come")
title = time.time()
if "FAILED" in play("tap 360 900", "wait scene HomeScene 180"):
    sys.exit("Home did not come")
print(f"title {title - start:.1f} s, home {time.time() - title:.1f} s later")
