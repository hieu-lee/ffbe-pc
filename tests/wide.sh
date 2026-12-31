#!/bin/bash
# The wide picture: every place of Home opens and can be left again, and lists in columns answer taps and scroll to their end.
# Needs a save with more than 40 units, see make_save.py. Works on the development folder.
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
play() { "$root/tools/play.sh" "$@"; }
expect() { [ "$2" = "$3" ] && echo "ok     $1" || { echo "FAILED $1: got $2, want $3"; exit 1; }; }
scene() { sed -n 's/^scene //p' <<< "$1"; }
page() {  # the page that is there after these steps, once it has come
    local at try
    play "$@" 'sleep 3' > /dev/null
    for try in 1 2 3 4 5 6 7 8 9; do
        at=$(play screen)
        [[ $(scene "$at") =~ (Connect|Step|Base|Entry)Scene$ ]] || break
        play 'sleep 1' > /dev/null
    done
    echo "$at"
}
home() {
    local at try
    for try in 1 2 3 4; do
        at=$(scene "$(page back)")
        [ "$at" = HomeScene ] && return
        [ "$at" = ConfirmScene ] && play 'tap 530 425' 'sleep 1' > /dev/null && return  # whether to end the game
    done
    echo "FAILED to come back to Home: $at"; exit 1
}

play start --hidden --no-update --wide
play 'wait title 120' 'tap 640 600' 'wait play 120' 'sleep 2' > /dev/null
home
i=0
for want in CraftTopScene BeastTopScene RbRankingScene World GateScene sgExpdTopScene EquipGrowTopScene; do
    s=$(scene "$(page "tap $((112 + 176 * i)) 540")")
    [ $want = World ] && [[ $s =~ ^(World|Land|Area)Scene$ ]] && s=World  # wherever the player was last
    expect "place $((i + 1)) of Home opens" "$s" $want
    home
    i=$((i + 1))
done
# A page waits until everything has faded in, and answers nothing before: our own pictures must not hold that up.
for i in 1 2 3 4 5 6; do
    expect "the menu opens again ($i)" "$(scene "$(page 'tap 140 671' 'sleep 3' 'tap 1232 34')")" MenuTopScene
    home
done
play 'tap 340 671' 'sleep 3' 'tap 56 540' 'sleep 3' > /dev/null
units() { play tree | grep -oE 'unit_(ills|icon)[_0-9a-z]*\.png' | sort | uniq -c || true; }
swipe() { local steps=() try; for try in $(seq "$1"); do steps+=('drag 640 560 640 260 0.2' 'sleep 0.4'); done; play "${steps[@]}" 'sleep 2' > /dev/null; }
first=$(units)
swipe 2
expect "a list in columns scrolls to other units" "$([ -n "$first" ] && [ "$first" != "$(units)" ] && echo yes)" yes
for try in 1 2 3 4 5; do  # 1000 units take four
    swipe 40
    last=$(units)
    swipe 3
    [ "$last" = "$(units)" ] && break
done
expect "it ends" "$([ -n "$last" ] && [ "$last" = "$(units)" ] && echo yes)" yes
expect "a unit in the second column opens" "$(scene "$(page 'tap 960 300')")" UnitDetailScene
play tree 'drag 1180 267 889 267 0.35' 'sleep 1' tree 'drag 889 267 1180 267 0.35' 'sleep 1' tree |
    python3 "$root/tests/wide-unit-resist.py"
home
# Things that the offline project places, and we elsewhere: they are drawn and touched by the same numbers.
expect "Refresh Stock answers at the top right" "$(scene "$(page 'tap 740 671' 'sleep 4' 'tap 325 400' 'sleep 5' 'tap 1193 113')")" ConfirmScene
page back > /dev/null
home
# So are the seasons and Claim All of the Adventurer Crests; wide-crests.sh touches them.
s=$(page 'tap 385 115' 'sleep 4' 'tap 717 180')
expect "Adventurer Crests open" "$(scene "$s")" sgEmblemEventScene
expect "Claim All is in the middle" "$(sed -n 's/^t *\([0-9]*\) .* Claim All$/\1/p' <<< "$s")" 850
home
# A window that is too tall for the screen is drawn smaller, and its button at the bottom is where the game sees none.
expect "a tall window opens" "$(scene "$(page 'tap 112 540' 'sleep 4' 'tap 320 300' 'sleep 4' 'tap 160 300')")" CraftRecipeConfirmScene
expect "its button at the bottom answers" "$(scene "$(page 'tap 515 640')")" CraftRecipeListEquipScene
home
# Dark Visions: the places of its maps stand on the painted ground, and a party of six fills the width.
play 'tap 815 540' 'sleep 5' 'tap 1090 78' 'sleep 2' 'tap 1060 117' 'sleep 3' 'tap 636 145' 'sleep 3' > /dev/null  # the vortex, all events, Special
play 'drag 640 660 640 200 0.5' 'sleep 1.2' 'drag 640 660 640 200 0.5' 'sleep 1.5' 'tap 320 560' 'sleep 4' > /dev/null
expect "Dark Visions open" "$(scene "$(page 'tap 320 300')")" ParadeAreaScene
expect "their map is painted for this screen" "$(play tree | grep -c 'wide/map_map920_1.webp')" 1
expect "the first place answers" "$(scene "$(page 'tap 170 480')")" ParadeDungeonScene
at=$(scene "$(page 'tap 420 470')")
[ "$at" = ParadeMissionDetailScene ] && at=$(scene "$(page 'tap 640 672')")  # its points come first when it was won before
expect "a quest answers" "$at" ParadeReadyForMissionScene
play tree | python3 "$root/tests/wide-parade-espers.py"
expect "the last unit of the party answers" "$(scene "$(page 'tap 1140 260')" | grep -cE '^ParadeUnit(Menu|Change)Scene$')" 1
log=${EXVIUS_DEV:-/mnt/c/Users/$USER/AppData/Local/ffbe-pc-dev}/data/log.txt
expect "everything of the added part that we place is found" "$(grep -aE 'the added part (are|has)' "$log" || true)" ""
play quit > /dev/null
