#!/usr/bin/env python3
"""Puts screenshots side by side: sheet.py OUT.png IN.png.."""
import sys
from PIL import Image
pictures = [Image.open(p).convert("RGB") for p in sys.argv[2:]]
w, h = 360, 640
columns = min(5, len(pictures))
sheet = Image.new("RGB", (w * columns, h * ((len(pictures) + columns - 1) // columns)))
for i, p in enumerate(pictures):
    sheet.paste(p.resize((w, h)), (i % columns * w, i // columns * h))
sheet.save(sys.argv[1])
