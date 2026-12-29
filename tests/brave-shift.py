#!/usr/bin/env python3
"""Check a test campaign and a tools/play.sh tree captured before acting on turn 1.

Use the same Crimson Knight Rain NV+ as leader in normal Parties 1 and 5
and Dark Visions Party 5. Start shifted in normal Party 1 only, then toggle
the DV leader to shifted and depart. Repeat with --base after toggling back.
"""
import argparse
import json
import re
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("campaign", type=Path)
parser.add_argument("tree", type=Path)
parser.add_argument("--base", action="store_true")
args = parser.parse_args()
save = json.loads(args.campaign.read_text())
party = save["party"]
dv = party["special"]["8"]
assert dv["active_deck"] == 4


def leader(group, index):
    deck = next(d for d in group["decks"] if d["id"] == index)
    return next(m for m in deck["members"] if m["disp_order"] == 0)


rain = leader(dv, 4)
unit = next(u for u in save["roster"] if u["instance_id"] == rain["instance_id"])
assert unit["master_id"] == "100044827"
for index, form in [(0, 1), (4, 0)]:
    member = leader(party, index)
    assert member["instance_id"] == rain["instance_id"]
    assert member["brave_shift"] == form, f"normal Party {index + 1}"
assert rain["brave_shift"] == (0 if args.base else 1), "DV Party 5"

tree = args.tree.read_text()
assert tree.startswith("ParadeBattleScene ")
expected = "100044827" if args.base else "100044837"
assert re.search(rf"GameSprite 34,512 56x38 .* unit_icon_{expected}\.png@", tree), "leader portrait"
assert f"unit_anime_{expected}.png@" in tree, "battle sprite"
print("ok     independent normal and Dark Visions starting forms, battle portrait and sprite")
