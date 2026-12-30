#!/usr/bin/env python3
"""Run on a settled first turn of the Great Nian Beast raid in an isolated wide test game.

Pass a normal 1280x720 capture followed by effect frames to check saved pictures instead.
"""
import os
from pathlib import Path
import subprocess
import sys

import numpy as np
from PIL import Image


def pixels(path):
    with Image.open(path) as image:
        assert image.size == (1280, 720), path
        return np.array(image.convert("RGB"), dtype=np.int16)


def check(normal, path):
    frame = pixels(path)
    # Clear areas of the bamboo background above the fighters, below the move name.
    delta = np.abs(frame - normal).max(axis=2)
    for edge in (delta[88:174, :42], delta[88:174, -42:]):
        assert edge.mean() > 20, f"{path}: effect did not reach both sides"
    # A cropped overlay gives a sudden colour change down most of a column.
    jumps = np.abs(np.diff(frame[:380], axis=1)).max(axis=2) > 20
    columns = jumps.sum(axis=0)
    assert columns.max() < 285, f"{path}: vertical edge at x={columns.argmax() + 1}"
    print("ok    ", path.name)


if __name__ == "__main__":
    if len(sys.argv) > 1:
        baseline, *frames = map(Path, sys.argv[1:])
        if not frames:
            sys.exit("pass a normal battle screenshot and at least one effect frame")
    else:
        folder = Path(os.environ["EXVIUS_DEV"])
        baseline = folder / "fx-normal.png"
        frames = []
        commands = ["wait scene WaveBattleScene 5", f"shot {baseline.name}"]
        # NV frame, Xon, Esther, fade, Duane and a moving curtain of light.
        for group in (5040315, 1903336, 1903423, 5041900, 1902989, 5005180):
            frames.append(folder / f"fx-{group}.png")
            commands.extend([f"battlefx {group}", "sleep 0.6", f"shot {frames[-1].name}", "sleep 4.5"])
        subprocess.run([Path(__file__).resolve().parents[1] / "tools/play.sh", *commands], check=True)
    normal = pixels(baseline)
    for path in frames:
        check(normal, path)
