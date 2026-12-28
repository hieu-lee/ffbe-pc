#!/bin/bash
# From Home in a running test copy (tools/play.sh start --hidden --wide or --upright).
# Pass the expected edition independently, e.g. tests/equipment.sh --wide 1101 for March.
# Needs the equipment event unlocked. Leaves the weapon and the run unchanged.
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
play() { "$root/tools/play.sh" "$@"; }
check() {
    if [ "$2" != "$3" ]; then echo "FAILED $1: got $2, want $3"; exit 1; fi
    echo "ok     $1"
}
page() { play "page run \"$1\"" | head -n 1; }
scene() { play "$@" 'sleep 1' screen | sed -n 's/^scene //p'; }

if ! [[ $2 =~ ^[0-9]+$ ]]; then echo "Pass the expected event edition number as the second argument."; exit 1; fi
event="/exvius/equipment-enhancement/$2"
case $1 in
    --wide)    entry='1168 540' rewards='1100 110' action='640 624' ;;
    --upright) entry='81 282' rewards='530 216' action='360 1135' ;;
    *) echo "usage: tests/equipment.sh --wide|--upright EDITION"; exit 1 ;;
esac
check "start on Home" "$(scene)" HomeScene
check "open the event" "$(scene "tap $entry" 'wait scene EquipGrowTopScene 15')" EquipGrowTopScene
check "guide for edition $2" "$(page "location.pathname")" "$event/top.html"
title=$(page "document.title")
if [ "$1" = --wide ]; then
    check "the guide opens" "$(page "document.querySelector('summary').click(); document.querySelector('summary').innerText")" "Close Guide"
    check "scroll to the end" "$(page "let guide=document.querySelector('details > div'); guide.scrollTop=guide.scrollHeight; guide.scrollTop>0 && guide.lastElementChild.getBoundingClientRect().bottom<=innerHeight+1")" true
fi
check "read the instructions" "$(page "document.querySelector('section h2').innerText")" "Enhance your weapon"
check "weapon names in the guide" "$(page "!/Equipment [0-9]+:/.test(document.body.innerText)")" true
if [ "$1" = --wide ]; then
    check "close the guide" "$(page "document.querySelector('summary').click(); document.querySelector('summary').innerText")" "Event Guide"
fi
check "open rewards" "$(scene "tap $rewards" 'wait scene EquipGrowRewardWebViewScene 15')" EquipGrowRewardWebViewScene
check "rewards for edition $2" "$(page "location.pathname")" "$event/rewards.html"
check "rewards belong to this event" "$(page "document.querySelector('h1').textContent")" "$title"
check "back to the event" "$(scene back 'wait scene EquipGrowTopScene 15')" EquipGrowTopScene
case $(scene "tap $action" 'sleep 1') in
    EquipGrowEquipListScene) echo "ok     open the weapon list" ;;
    EquipGrowPlayingInfoScene)
        if [ "$1" = --wide ]; then
            check "selected equipment" "$(scene 'tap 1108 108')" EquipGrowEquipDetailConfirmScene
            check "return to the floor" "$(scene back)" EquipGrowPlayingInfoScene
            check "Home" "$(scene 'tap 1217 108' 'wait scene HomeScene 15' 'sleep 2')" HomeScene
        fi ;;
    *) echo "FAILED to open the weapon list or resume the run"; exit 1 ;;
esac
