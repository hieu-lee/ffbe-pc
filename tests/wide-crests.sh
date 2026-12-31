#!/bin/bash
# Adventurer Crests in the wide picture: what is drawn in two columns and in the middle is touched there, too. For that it
# changes the save in the development folder: some early missions of Season 1 are open again, and no crest is claimed. Afterwards the save
# is as before; if the test was killed, the next run brings it back from campaign.before-crests.json. Needs a save that has them cleared.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
root=$(cd "$(dirname "$0")/.." && pwd)
play() { "$root/tools/play.sh" "$@"; }
expect() { [ "$2" = "$3" ] && echo "ok     $1" || { echo "FAILED $1: got $2, want $3"; exit 1; }; }
scene() { sed -n 's/^scene //p' <<< "$1"; }
save=$EXVIUS_DEV/data/files/exvius/state/campaign.json
LIMIT=20 play quit > /dev/null || true
sleep 2
kept=$EXVIUS_DEV/campaign.before-crests.json
if [ -f "$kept" ]; then cp "$kept" "$save"; else cp "$save" "$kept.new"; mv "$kept.new" "$kept"; fi
trap 'LIMIT=20 play quit > /dev/null || true; sleep 2; cp "$kept" "$save"; rm "$kept"' EXIT
python3 - "$save" <<'P'
import json, sys
save = json.load(open(sys.argv[1]))
progress = save["progress"]
progress["cleared_missions"] = [m for m in progress["cleared_missions"] if not (len(str(m)) == 7 and str(m)[:3] in ("111", "112"))]
save["exvius_adventurer_material_claimed"] = save["exvius_story_rewards"] = {}
json.dump(save, open(sys.argv[1], "w"))
P
home() {
    for _ in 1 2 3 4 5 6; do [ "$(scene "$(play back 'sleep 4' screen)")" = HomeScene ] && return; done
    echo "FAILED to come back to Home"; exit 1
}
crests() { play 'tap 385 115' 'wait scene sgEmblemEventScene' 'sleep 3' > /dev/null; }
leads_to() {  # the place whose missions are there after a tap on a title
    play "tap $1 $2" 'sleep 6' screen | sed -nE '/^scene/{s/scene //;h};/^t .* (Earth Shrine|Latius Woods|Kol Badlands|Dalnakya Cavern)$/{s/^t( +[0-9]+){4} //;H};${g;s/\n/ /g;p}'
}
play start --hidden --no-update --wide
play 'wait title 120' 'tap 640 600' 'wait play 120' 'sleep 4' > /dev/null
crests
expect "a title in the first column leads to its mission" "$(leads_to 100 286)" "GateMissionScene Earth Shrine"
home
crests
expect "one in the second column, too" "$(leads_to 850 286)" "GateMissionScene Latius Woods"
home
crests
expect "a title in the second line, too" "$(leads_to 100 466)" "GateMissionScene Latius Woods"
expect "the goals of a mission there open" "$(scene "$(play 'tap 850 300' 'sleep 6' screen)")" MissionChallengeScene
home
crests
play 'drag 640 600 640 330 0.5' 'sleep 2' > /dev/null
y=$(play screen | sed -nE 's/^t +661 +([0-9]+) .* Kol Badlands - Central$/\1/p')
expect "a title answers after scrolling" "$(leads_to 750 $((y + 11)))" "GateMissionScene Kol Badlands"
home
crests
expect "the bar at the bottom answers instead of the card behind it" "$(scene "$(play 'tap 140 655' 'sleep 5' screen)")" HomeScene
crests
claimable() { play tree | grep -c ' tag 77104$' || true; }  # the touch box of Claim All is only there when a crest waits
play 'tap 564 180' 'sleep 2' > /dev/null
expect "a crest of Season 2 waits" "$(claimable)" 1
play 'tap 552 228' 'sleep 2' > /dev/null
expect "Claim All does not answer where it was put first" "$(claimable)" 1
play 'tap 880 228' 'sleep 2' > /dev/null
expect "but in the middle" "$(claimable)" 0
