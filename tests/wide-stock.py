#!/usr/bin/env python3
"""Check tools/play.sh tree captures for Omega Spawn shop 7000764, offer 258401.

Scroll to the 50% Trust Moogle on a save with all 20 bought. Feed the list
capture on stdin. For a stale offer that got as far as a refused purchase,
feed the result popup followed by the list after tapping OK.
"""
import re
import sys

capture = sys.stdin.read()
popup, separator, stock = capture.partition("sgSummonCoinStoreItemListScene ")
assert separator, "missing exchange list"
if "ConfirmScene " in popup:
    assert "Exchange declined" in popup and "You exchanged" not in popup, "false purchase confirmation"
assert "Land Swarming with Omega Spawn Exchange Shop" in stock
offer = re.search(r'StringLabel 771,(\d+) .* "\[TM \(ALL\) 50%\]', stock)
assert offer, "scroll to Trust Moogle [TM (ALL) 50%]"
y = int(offer[1]) - 54
assert 301 <= y <= 503 and f'StringLabel 768,{y} ' in stock, "offer not fully visible"
digits = re.findall(rf'GameSprite (10[1-4]\d),{y} 15x18 .* font/common_num18.png@(\d+),', stock)
assert digits == [("1030", "0")], f"expected left 0, got digit sprites {digits}"
assert not re.search(r"TouchObject .* tag 1017$", stock, re.M), "sold-out Details still active"
print("ok     Omega Spawn Trust Moogle sold out and disabled")
