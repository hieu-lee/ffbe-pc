#!/bin/bash
# Start on turn one of the Great Nian Beast raid with tests/make_save.py's first party and no target.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
check() {
    if ! grep -Eq "$1" <<< "$2"; then echo "Missing $1" >&2; exit 1; fi
}
panel() { tools/play.sh "$@" 'wait scene BattleBuffListScene 5' 'sleep 1' screen tree; }

check '^scene WaveBattleScene$' "$(tools/play.sh screen)"
unit=$(panel 'hold 790 309')
check 'GameSprite 320,300 640x88 .*battle_buff.png' "$unit"
check 'ScrlLayer .* clip 320,29 640x308$' "$unit"
check '^t +388 +609 .* Status Ailment Resistance$' "$unit"
check 'TouchObject 720,315 212x64 .* tag 4$' "$unit"
check 'TouchObject 984,546 178x150 .* tag 1$' "$unit"
check 'N2ss6PlayerE 733,161 ' "$unit"
check 'ScrlLayer 0,-[1-9][0-9]+ .* clip 320,29 640x308$' "$(panel 'drag 564 655 564 405 0.3')"
check '^t +362 +335 .* Great Nian Beast$' "$(panel 'tap 375 135')"
check '^t +430 +335 .* Hero Arus$' "$(panel 'tap 775 225')"
check 'GameSprite 720,315 .*battle_buff.png@821,675,176,64' "$(panel 'tap 733 201')"  # Set Target
target=$(tools/play.sh 'tap 816 340' 'wait scene WaveBattleScene 5' 'sleep 1' tree)
check 'N2ss6PlayerE 792,263 ' "$target"
check 'GameSprite 720,315 .*battle_buff.png@845,609,176,64' "$(panel 'hold 790 309')"  # Clear Target
tools/play.sh 'tap 816 340' 'wait scene WaveBattleScene 5' 'sleep 1' >/dev/null
check 'GameSprite 720,315 .*battle_buff.png@821,675,176,64' "$(panel 'hold 790 309')"  # Set Target again
tools/play.sh 'tap 1078 603' 'wait scene WaveBattleScene 5' >/dev/null
echo "ok     battle parameters, scrolling, enemy and ally selection, Back, Set and Clear Target"
