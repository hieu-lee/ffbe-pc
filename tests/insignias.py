#!/usr/bin/env python3
"""Check the save before and after a third-level awakening of a Brave Shift ability from a Japanese recipe.

insignias.py BEFORE.json AFTER.json ITEM   start with 500 of ITEM and without Japanese insignias, for example
1209001294 with Alice (336000117, Binding Ice Chains) or Envy (338000817), 1209001274 with Hyoh & Panthera Ultimus (810001317).
"""
import json
import sys

before, after = (json.load(open(path)) for path in sys.argv[1:3])
item = int(sys.argv[3])


def count(save, wanted):
    return sum(i["count"] for i in save["inventory"]["items"] if i["item_id"] == wanted)


for theirs in (260000100, 260000270):
    assert count(before, theirs) == count(after, theirs) == 0, "Japanese insignias"
assert count(before, item) == 500 and count(after, item) == 490, "ten insignias of this version"
assert before.get("exvius_sublimation") != after.get("exvius_sublimation"), "the ability did not awaken"
print("ok     awakening paid with", item)
