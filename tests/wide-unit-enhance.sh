#!/bin/bash
# Start in Enhance/Awaken on an EX+0 Young Hero Zack with no fragments,
# three convertible copies, a Transcension Pearl and at least 250,000 gil.
# Stop at the final conversion prompt without spending anything.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
page() {
    local scene=$1
    shift
    tools/play.sh "$@" "wait scene $scene 10" 'sleep 1' screen
}
main() { page UnitEnhanceMainScene "$@"; }
require() {
    if ! grep -Eq "$1" <<< "$2"; then echo "Missing $1" >&2; exit 1; fi
}

require ' Young Hero Zack$' "$(main)"
enhance=$(main 'tap 730 24')
require ' Bulk Enhancement$' "$enhance"
require ' Confirm$' "$enhance"
# The Trust Master button slides behind this material row.
require ' Enhance Unit$' "$(main 'tap 762 197')"
require ' Parameter Increase$' "$(main 'tap 1185 25')"
learn=$(main 'tap 1260 445')
require '^t +6[5-9][0-9] .* Learn Ability$' "$learn"
require '^t +7[0-9][0-9] .* Lightning Field$' "$learn"
require '^t +50[0-9] .* Lightning Field$' "$(page SkillDetailScene 'tap 785 222')"
main back >/dev/null
require ' Parameter Increase$' "$(main 'tap 660 445')"
main 'tap 883 22' >/dev/null
ex=$(main 'tap 801 224')
require ' EX Awakening$' "$ex"
require '^b +854 +606 +1066 +706 ' "$ex"

rewards() {
    local shown
    shown=$(page UeClassUpConfirmScene 'tap 957 652')
    require "$1" "$shown"
    require '^t +49[0-9] +63[0-9] .* Cancel$' "$shown"
    require '^t +72[0-9] +63[0-9] .* Enhance$' "$shown"
    require ' EX\+3$' "$(page UeClassUpConfirmScene 'drag 600 181 600 480 0.35')"
    require '^t +53[0-9] +50[0-9] .* EX$' "$(page UeClassUpConfirmScene 'drag 600 480 600 180 0.35')"
}
rewards ' Insufficient awakening materials$'
require ' Convert Units$' "$(main 'tap 522 647')"
page UnitClassUpConversionConfirmScene 'tap 1150 230' >/dev/null
require ' To Be Converted$' "$(main 'tap 568 266' 'sleep 0.5' 'tap 743 655')"
rewards ' EX awakening will be performed[.]$'
require ' Proceed[?]$' "$(page UnitClassUpConversionConfirmResultScene 'tap 755 647')"
echo "ok     ability pages, reward scrolling, Cancel and Enhance through conversion preview"
