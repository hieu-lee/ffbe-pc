#!/bin/bash
# Start on an upright turn with Legend of Origin Snovlinka in slot 1, full LB
# and one enemy left. Reassign the command without executing it.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
play() { tools/play.sh "$@"; }
grep -q '^scene WaveBattleScene$' <<< "$(play screen)"
for round in 1 2 3; do
    for pos in "180 810" "513 810" "176 937" "512 932"; do
        menu=$(play 'drag 108 820 341 820 0.2' 'wait scene BattleAbilityMenuScene 5' 'sleep 0.5' \
            'drag 274 1040 270 788 0.4' 'sleep 0.5' 'drag 270 788 270 1085 0.25' 'sleep 1.1' screen)
        [ "$(grep -c ' Omnibus Omega$' <<< "$menu")" = 4 ]
        result=$(play "tap $pos" 'wait scene WaveBattleScene 5' 'sleep 0.55' screen)
        grep -q '^scene WaveBattleScene$' <<< "$result"
        echo "ok     Omnibus Omega at $pos, round $round"
    done
done
