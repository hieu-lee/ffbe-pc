#!/bin/bash
# Start on wide Home in a development game with five idle units on Party 1, vision cards unlocked,
# and the first Arena visit still available. Use at least ten cards to cover the row
# clipped behind the footer. This plays through the Arena introduction.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
play() { tools/play.sh "$@"; }
check() {
    if ! grep -Eq "$1" <<< "$2"; then echo "Missing $1 in $3" >&2; exit 1; fi
}
page() {
    local result attempt
    result=$(play "$2" 'sleep 2' screen)
    for attempt in {1..8}; do
        case "$result" in
            "scene $1"$'\n'*) break ;;
            "scene PictureTutoScene"*) result=$(play 'tap 900 35' 'sleep 1.5' screen) ;;
            *) result=$(play 'sleep 0.5' screen) ;;
        esac
    done
    check "^scene $1$" "$result" "$2"
    echo "$result"
    play 'sleep 0.6' >/dev/null
}

start=$(play screen)
check '^scene HomeScene$' "$start" start
check '^b +1215 +17 +1247 +43 ' "$start" menu
page HomeScene 'tap 655 315' >/dev/null
page HomeScene 'drag 747 358 490 360 0.3' >/dev/null
declare -A reacted
for xy in '398 330' '572 310' '747 358' '908 309' '1070 348'; do
    state=$(play "tap $xy" 'sleep 0.2' screen tree)
    check '^scene HomeScene$' "$state" "party tap $xy"
    unit=$(awk '/ EdgeAnime .* cgs 11$/ {print $4}' <<< "$state")
    if [[ -z $unit || $unit == *$'\n'* || -n ${reacted[$unit]:-} ]]; then
        echo "Expected one new unit reaction at $xy, got '$unit'" >&2
        exit 1
    fi
    reacted[$unit]=1
    state=$(play "tap $xy" 'sleep 0.2' tree)
    check " EdgeAnime .* $unit cgs 1$" "$state" "return to idle at $xy"
done
page InformationListScene 'tap 174 118' >/dev/null
page HomeScene back >/dev/null
page DailyLoginScene 'tap 278 111' >/dev/null
page HomeScene back >/dev/null
page VisionCardListScene 'tap 185 326' >/dev/null
check 'TouchObject 219,452 192x256 ' "$(play tree)" "card behind Units"
page VisionCardDetailScene 'tap 115 301' >/dev/null
check 'GameScale9Sprite 392,[0-9]+ 495x[0-9]+' "$(play tree)" "centered card"
page VisionCardListScene 'tap 862 32' >/dev/null
party=$(page UnitTopScene 'tap 340 671')
check ' Party 1$' "$party" "active party after vision cards"
formation=$(play tree)
for i in {0..4}; do
    centre=$((168 + i * 236))
    check "GameSprite $((centre - 74)),144 148x168 .* tag $((3 + i)) .*unit_charastand" "$formation" "unit $i"
    check "GameSprite $((centre - 48)),327 96x96 .* tag $((203 + i)) .*summon" "$formation" "esper below unit $i"
done
page HomeScene 'tap 140 671' >/dev/null
echo "ok     party reactions and vision cards"

page SpChallengeListScene 'tap 998 120' >/dev/null
daily=$(play 'wait text "Claim All" 10' 'sleep 0.6' screen)
check ' Claim All$' "$daily" quests
check ' Refresh in:$' "$daily" quests
[ "$(grep -c ' Progress$' <<< "$daily")" -ge 3 ]
rookie=$(play 'tap 855 89' 'wait text "Rookie Quests" 10' 'sleep 0.6' screen)
check '^b +1124 +552 +1236 +632 ' "$rookie" "third row details"
page SpChallengeWebViewScene 'tap 1180 590' >/dev/null
check 'GameSprite 0,49 1280x80 .*image/ui/common/common.png' "$(play tree)" "full-width quest divider"
check 'Use a limit burst on a quest!' "$(play page)" "Rookie quest objective"
page SpChallengeListScene back >/dev/null
page HomeScene back >/dev/null
echo "ok     daily quests and third-row details"

play 'tap 464 540' 'wait scene MapScene' 'wait text Moogle' 'sleep 3' >/dev/null
dialogue=$(play tree)
check 'GameSprite 0,496 1280x[0-9]+ .*image/ui/event/event.png' "$dialogue" dialogue
check 'GameSprite 16,16 136x80 ' "$dialogue" skip
check 'GameSprite 1184,16 80x80 ' "$dialogue" pause
page EventPauseScene 'tap 1225 50' >/dev/null
page MapScene 'tap 1225 50' >/dev/null
play 'tap 80 50' 'wait scene RbRankingScene' >/dev/null
echo "ok     dialogue, pause, resume and skip"
