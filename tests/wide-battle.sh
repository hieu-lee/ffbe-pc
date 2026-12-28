#!/bin/bash
# Start on the first turn of a wide wave battle. Unit 1 needs a long ability list
# with Cure on the first screen. Bring a full team to exercise the bottom panels.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
play() { tools/play.sh "$@"; }
check() {
    if ! grep -Eq "$1" <<< "$2"; then echo "Missing $1 in $3" >&2; exit 1; fi
}

battle=$(play screen tree)
check '^scene WaveBattleScene$' "$battle" start
check 'TouchObject 0,150 640x339 .* tag 7000$' "$battle" "enemy area above the panels"
for tag in 100 101 102 103 104 105; do
    check "TouchObject .* 316x112 .* tag $tag$" "$battle" party
done
for box in 974,507 1076,507 1178,507 974,621; do
    check "TouchObject $box 102x80 " "$battle" "command hit area"
    check "GameSprite $box 102x80 " "$battle" "command picture"
done
menu=$(play 'drag 165 535 461 535 0.25' 'sleep 1' screen)
check '^scene BattleAbilityMenuScene$' "$menu" abilities
check ' Cure$' "$menu" abilities
scrolled=$(play 'drag 200 400 200 150 0.6' 'sleep 1' screen tree)
check '^scene BattleAbilityMenuScene$' "$scrolled" "scroll without casting"
check 'ScrlLayer 0,-[1-9][0-9]+ .* layer 24 clip' "$scrolled" "scrolled skills"
play 'drag 216 152 216 556 0.5' 'sleep 1.5' >/dev/null
target=$(play 'tap Cure' 'sleep 1' screen tree)
check '^scene BattleMagicTargetSelectScene$' "$target" targeting
check 'TouchObject 958,568 178x150 .* tag 2108$' "$target" Back
check 'TouchObject 959,490 320x84 .* tag 8000$' "$target" "Select Target"
play 'tap 1050 648' 'wait scene BattleAbilityMenuScene' 'sleep 1' 'tap 565 650' 'wait scene WaveBattleScene' >/dev/null
echo "ok     enemy area, party, ability scrolling, target selection and Back"
