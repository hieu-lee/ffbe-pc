#!/bin/bash
# Start at the top of the Red Mage Ingus coin shop, with at least three
# coins and stock of fragments and Summer Trunks. Cancel both exchanges.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
play() { tools/play.sh "$@"; }
check() {
    grep -Eq "$1" <<< "$2" || { echo "Missing $1" >&2; exit 1; }
}

list=$(play tree)
check '^sgSummonCoinStoreItemListScene ' "$list"
check '"Red Mage Ingus Fragment"' "$list"
check 'TouchObject 1143,344 112x80 .* tag 1003$' "$list"
item=$(play 'tap 555 380' 'wait scene StoreItemDetailScene' 'sleep .6' tree)
check 'TouchObject 415,496 192x80 .* tag 3010$' "$item"
check 'TouchObject 672,496 192x80 .* tag 3009$' "$item"
check 'StringLabel 642,434 .* "Total Points"' "$item"
confirm=$(play 'tap 912 350' 'sleep .4' 'tap 768 536' 'wait scene ConfirmScene' 'sleep .6' tree)
check '"Summon Coin \(Red Mage Ingus\)"' "$confirm"
check '"x 2"' "$confirm"
check '"Red Mage Ingus Fragment x 20"' "$confirm"
play 'tap 512 450' 'wait scene StoreItemDetailScene' 'sleep .5' 'tap 511 536' \
    'wait scene sgSummonCoinStoreItemListScene' 'sleep .6' >/dev/null
equip=$(play 'drag 550 510 550 254 .6' 'sleep 1.4' 'tap 1190 381' 'wait scene StoreEquipDetailScene 8' 'sleep .6' tree)
check 'StringLabel 379,34 .* "Summer Trunks"' "$equip"
check 'TouchObject 415,615 192x80 .* tag 3010$' "$equip"
check 'TouchObject 672,615 192x80 .* tag 3009$' "$equip"
confirm=$(play 'tap 768 655' 'wait scene ConfirmScene' 'sleep .6' tree)
check '"x 3"' "$confirm"
play 'tap 512 450' 'wait scene StoreEquipDetailScene' 'sleep .5' 'tap 511 655' \
    'wait scene sgSummonCoinStoreItemListScene' >/dev/null
echo "ok     coin shop quantities, equipment, confirmation, No and Back"
