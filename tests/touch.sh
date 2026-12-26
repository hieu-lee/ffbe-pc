#!/bin/bash
# Quick swipes that arrive as a single move, as they do through a network, must not press what is under the finger.
# Needs a save with a full second party and more than 15 units, see make_save.py. Works on the development folder.
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
play() { "$root/tools/play.sh" "$@"; }
go() { python3 "$root/tools/game.py" "go:$1" > /dev/null; }
page() { play 'sleep 1.5' screen; }
expect() { [ "$2" = "$3" ] && echo "ok     $1" || { echo "FAILED $1: got $2, want $3"; exit 1; }; }
scene() { sed -n 's/^scene //p' <<< "$1"; }
# Every unit has its own trust master reward, and that label stands still.
reward() { grep -m1 -E '^t +124 1014 ' <<< "$1"; }

play start --hidden --volume 0 --no-update
play 'wait title 120' 'tap 360 1100' 'wait play 120' > /dev/null
python3 "$root/tools/game.py" > /dev/null
go 192,1208
play 'drag 560 450 160 450 0' > /dev/null
expect "a swipe over the party stays on the page" "$(scene "$(page)")" UnitTopScene
go 107,830
play 'tap 180 690' > /dev/null
first=$(page)
expect "a tap opens a unit" "$(scene "$first")" UnitDetailScene
go 72,213
play 'drag 360 900 360 500 0' > /dev/null
expect "a swipe over the list opens no unit" "$(scene "$(page)")" UnitListScene
play 'tap 180 690' > /dev/null
second=$(page)
expect "a tap after it opens a unit" "$(scene "$second")" UnitDetailScene
expect "it is another one, because the list has moved" "$([ "$(reward "$second")" != "$(reward "$first")" ] && echo yes)" yes
play quit > /dev/null
