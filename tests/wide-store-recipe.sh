#!/bin/bash
# Start at the top of the Dark Matter Shop with the 2-star recipe in stock
# and at least 40 Dark Matter, or at the Grandport Tool Shop greeting with
# Shell Drink in stock and at least 150 gil. Cancel the purchase in both cases.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
play() { tools/play.sh "$@"; }
check() {
    grep -Eq "$1" <<< "$2" || { echo "Missing $1" >&2; exit 1; }
}

list=$(play tree)
if grep -q '^StoreTopScene ' <<< "$list"; then
    check '"Tool Shop"' "$list"
    check 'StringLabel 344,186 .* "Shop Manager"' "$list"
    stock=$(play 'tap 480 464' 'wait scene StoreItemListScene' 'sleep .8' tree)
    check 'layer [0-9]+ clip 0,42 1280x512' "$stock"
    check 'StringLabel 128,184 .* "Potion"' "$stock"
    check 'StringLabel 768,184 .* "Hi-Potion"' "$stock"
    bottom=$(play 'drag 470 610 470 -1450 .75' 'sleep 2' tree)
    check 'StringLabel 128,536 .* "Recipe for Shell Drink"' "$bottom"
    recipe=$(play 'tap 555 595' 'wait scene StoreRecipeDetailScene' 'sleep .6' tree)
    check 'StringLabel 401,54 .* "Recipe for Shell Drink"' "$recipe"
    check "StringLabel 480,369 .* \"Gaia's Tear\"" "$recipe"
    confirm=$(play 'tap 768 536' 'wait scene ConfirmScene' 'sleep .6' tree)
    check '"150 gil"' "$confirm"
    play 'tap 512 430' 'wait scene StoreRecipeDetailScene' 'sleep .5' 'tap 517 536' \
        'wait scene StoreItemListScene' 'sleep .6' >/dev/null
    echo "ok     Grandport stock, four-material recipe, Buy, No and Back"
    exit 0
fi

check '^sgSummonCoinStoreItemListScene ' "$list"
check '"Dark Matter Shop"' "$list"
check 'TouchObject 1143,344 112x80 .* tag 1003$' "$list"
recipe=$(play 'tap 1199 382' 'wait scene StoreRecipeDetailScene' 'sleep .6' tree)
check '"Recipe for Dark Ragnarok \(2★\)"' "$recipe"
check 'StringLabel 610,472 .* "Total Points"' "$recipe"
check 'TouchObject 421,516 192x80 .* tag 3020$' "$recipe"
check 'TouchObject 672,516 192x80 .* tag 3019$' "$recipe"
confirm=$(play 'tap 768 556' 'wait scene ConfirmScene' 'sleep .6' tree)
check '"Dark Matter x 40"' "$confirm"
play 'tap 512 450' 'wait scene StoreRecipeDetailScene' 'sleep .5' 'tap 517 556' \
    'wait scene sgSummonCoinStoreItemListScene' 'sleep .6' >/dev/null
echo "ok     Dark Ragnarok recipe, total price, Exchange, No and Back"
