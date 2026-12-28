#!/bin/bash
# Start at the top of Items (ItemTopScene) in the wide picture. The six windows that sort items share one table, and the
# four of Craft another one, which only the first of them reads. Those opened later used to shrink. Confirm must be at the
# same place in all of them.
set -euo pipefail
: "${EXVIUS_DEV:?Set EXVIUS_DEV to the test game}"
cd "$(dirname "$0")/.."
play() { tools/play.sh "$@"; }
sort_window() {  # the scene that must open, and where its button is
    screen=$(play "tap ${2:-1101 112}" "wait scene $1 10" 'sleep 1.2' screen)
    grep -qE '^b +544 +511 +736 +591 *$' <<< "$screen" || { echo "FAILED $1: no Confirm in its place"; exit 1; }
    play 'tap 640 551' 'sleep 1.5' >/dev/null
    echo "ok     $1"
}
kind() {  # where its button is, the list, the window there, the page to sell, the window there
    play "tap $1" "wait scene $2 10" 'sleep 1.5' >/dev/null
    sort_window "$3"
    play 'tap 1218 114' "wait scene $4 10" 'sleep 1.5' >/dev/null
    sort_window "$5"
    play 'tap 72 105' "wait scene $2 10" 'sleep 1.5' 'tap 72 105' 'wait scene ItemTopScene 10' 'sleep 1.5' >/dev/null
}
kind '340 480' ItemListScene MaterialItemSortFilterScene ItemSellScene SellMaterialItemSortFilterScene
kind '740 480' ItemAbilityListScene MateriaSortFilterScene ItemAbilitySellScene SellMateriaSortFilterScene
kind '540 480' ItemListScene EquipItemSortFilterScene ItemSellScene SellEquipItemSortFilterScene
craft() {  # where its button is, the list, the window there
    play "tap $1" "wait scene $2 10" 'sleep 1.5' >/dev/null
    sort_window "$3" '1215 150'
    play 'tap 64 126' 'wait scene CraftTopScene 10' 'sleep 1.5' >/dev/null
}
play 'tap 1140 480' 'wait scene CraftTopScene 10' 'sleep 1.5' >/dev/null
craft '310 258' CraftRecipeListEquipScene CraftSortFilterEquipScene
craft '640 258' CraftRecipeListEquipAwakeningScene CraftSortFilterEquipAwakeningScene
craft '970 258' CraftRecipeListItemScene CraftSortFilterItemScene
craft '474 424' CraftRecipeListMateriaScene CraftSortFilterMateriaScene
