#!/usr/bin/env python3
"""Pictures of the painted scenes of battles in the wide picture, on one sheet: scenes.py FROM TO SHEET.jpg
Needs a game started with `tools/play.sh start --hidden --wide`, with a page open that is not Home. The game keeps the textures of all scenes until
the page changes, some 17 MB each: start it again after 150."""
import json, os, sys
from PIL import Image, ImageDraw
from game import OUT, play

first, last, sheet = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
scenes = {}
for line in open(OUT + "/data/files/exvius/data/static/mst_decoded/F_BATTLE_BG_MST.ndjson"):
    row = json.loads(line)
    scenes.setdefault((row["IS4s7uYk"], row["Dc5w1Yda"].split(",")[0]), row["DYTx1Is3"])  # the picture, its animation, and the number
chosen = list(scenes.items())[first:last]
width, height, columns = 256, 144, 7
out = Image.new("RGB", (columns * width, -(-len(chosen) // columns) * height))
draw = ImageDraw.Draw(out)
for start in range(0, len(chosen), 8):
    some = chosen[start:start + 8]
    play(*(step for k, (_, number) in enumerate(some) for step in (f"scene {number}", "sleep 0.9", f"shot scene{k}.png")))
    for k, ((picture, _), _) in enumerate(some):
        x, y = (start + k) % columns * width, (start + k) // columns * height
        with Image.open(f"{OUT}/scene{k}.png") as shot:
            out.paste(shot.convert("RGB").resize((width, height)), (x, y))
        os.remove(f"{OUT}/scene{k}.png")
        draw.text((x + 2, y + 2), picture, fill=(255, 255, 0))
out.save(sheet, quality=88)
