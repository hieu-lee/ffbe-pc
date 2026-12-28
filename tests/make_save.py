#!/usr/bin/env python3
"""Turns a save into a rich one for tests: rank, money and strong units with limit bursts, brave shift and over drive.
make_save.py FILES_FOLDER [heavy] [many]   changes exvius/state/campaign.json below it. Only for test saves; the old file stays as campaign.json.plain.
heavy: the first party gets two Starlight Elena and two Aloha Lasswell, for tools/heavy.py.
many: 1000 units and 400 kinds of materials, as after some weeks of play."""
import json, os, shutil, sys

files = sys.argv[1]
path = f"{files}/exvius/state/campaign.json"
tables = f"{files}/exvius/data/static/mst_decoded"


def table(name):
    with open(f"{tables}/{name}.ndjson") as f:
        return [json.loads(line) for line in f]


units = {u["3HriTp6B"]: u for u in table("F_UNIT_MST")}
over_drive = [o["woghJa61"] for o in table("F_OVER_DRIVE_MST") if o["woghJa61"] in units]
save = json.load(open(path))
if not os.path.exists(path + ".plain"):
    shutil.copy(path, path + ".plain")
save["rank"].update(level=200, exp=0, nrg=300)
save["currencies"].update(lapis_free=2_000_000, gil=900_000_000, friend_point=1_000_000)
owned = {u["master_id"] for u in save["roster"]}
number = max(int(u["instance_id"]) for u in save["roster"])
strong = []
for unit in over_drive[:24]:
    if unit in owned:
        continue
    number += 1
    new = dict(save["roster"][0], instance_id=str(number), master_id=unit, level=int(units[unit]["aU3o2D4t"]), exp=0, total_exp=0, lb_level=30,
               equipment={str(i): "0" for i in range(1, 7)}, materia=["0"] * 4)
    save["roster"].append(new)
    strong.append(new["instance_id"])
if "many" in sys.argv[2:]:
    rows = [u for u in units.values() if u["aU3o2D4t"].isdigit() and int(u["aU3o2D4t"]) >= 40]
    for i in range(1000 - len(save["roster"])):
        number += 1
        unit = rows[i * 7 % len(rows)]
        save["roster"].append(dict(save["roster"][0], instance_id=str(number), master_id=unit["3HriTp6B"], level=int(unit["aU3o2D4t"])))
    save["capacity_add"] = {"unit": 1000}  # else no quest begins
    save["inventory"]["items"] = [{"item_type": 20, "item_id": int(row["tL6G9egd"]), "count": 50} for row in table("F_ITEM_MST")[:400]]
strong = strong or [u["instance_id"] for u in save["roster"][2:]]
save["counts"]["unit"] = len(save["roster"])
for i, deck in enumerate(save["party"]["decks"]):
    five = [strong[(i * 5 + k) % len(strong)] for k in range(5)]
    deck["members"] = [{"member_type": 1 if k == 0 else 0, "disp_order": k, "instance_id": u} for k, u in enumerate(five)]
if "heavy" in sys.argv[2:]:
    for member, unit in zip(save["party"]["decks"][0]["members"], ("401009907", "401009907", "401005307", "401005307")):
        next(u for u in save["roster"] if u["instance_id"] == member["instance_id"]).update(master_id=unit, level=120)
json.dump(save, open(path, "w"), ensure_ascii=False, separators=(",", ":"))
print(len(strong), "units,", len(save["roster"]), "in all")
