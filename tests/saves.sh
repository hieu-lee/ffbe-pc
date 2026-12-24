#!/bin/bash
# Save slots of the title screen: export, rename, new slot, import, switch, delete, repair of a damaged save.
# Needs a save in slot 1 and no other slot. Works on the development folder.
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
out=${EXVIUS_DEV:-/mnt/c/Users/$USER/AppData/Local/ffbe-pc-dev}
state=$out/data/files/exvius/state
play() { "$root/tools/play.sh" "$@"; }
title='wait title 120'
menu() { play "$title" 'tap 175 57' 'tap "Manage save"' "tap \"$1\"" 'sleep 1' > /dev/null; }
index() { python3 -c "import json;c=json.load(open('$state/slots/index.json'));print(c['active'],[(s['id'],s['label']) for s in c['slots']])"; }
first=$(index 2>/dev/null | sed -n "s/^1 \[(1, '\(.*\)')\]\$/\1/p" || true)  # the name of slot 1, when it has one
expect() { [ "$2" = "$3" ] && echo "ok     $1" || { echo "FAILED $1: got $2, want $3"; exit 1; }; }

rm -rf "$out/data/Exvius Saves"
cp "$state/campaign.json" "$out/campaign.before"
play start --hidden
play "$title" 'sleep 1' > /dev/null
menu "Export save"
play 'tap "Rain" 1' 'wait text "Exported to"' > /dev/null
zip=$(ls "$out/data/Exvius Saves/"*.zip)
expect "the export holds the campaign" "$(unzip -p "$zip" campaign.json | python3 -c 'import json,sys;print(json.load(sys.stdin)["identity"]["handle_name"])')" Rain
play 'tap 360 768' 'sleep 1' > /dev/null
menu "Import save"
play 'sleep 1' > /dev/null
play 'tap "Cancel"' "pick \"$(wslpath -w "$zip")\"" 'sleep 1' > /dev/null
menu "Import save"
play 'tap "New profile"' 'sleep 3' > /dev/null || true
play "$title" 'sleep 1' > /dev/null
expect "the import made slot 2 and loaded it" "$(index)" "2 [(1, '$first'), (2, 'Rain')]"
python3 - "$state/slots/002/campaign.json" "$out/campaign.before" <<'P' || { echo "FAILED the imported campaign differs"; exit 1; }
import json, sys
a, b = (json.load(open(p)) for p in sys.argv[1:])
sys.exit(a["roster"] != b["roster"] or a["currencies"] != b["currencies"])
P
echo "ok     the imported campaign is the exported one"
play 'tap 175 57' 'sleep 1' 'tap "Rain" 1' 'sleep 3' > /dev/null || true
play "$title" 'sleep 1' > /dev/null
expect "switching back to slot 1" "$(index | cut -c1)" 1
menu "Delete save"
play 'tap "Rain" 1' 'wait text "Permanently delete"' 'sleep 1' 'tap 503 761' 'sleep 3' > /dev/null || true
play "$title" 'sleep 1' quit > /dev/null
sleep 3
expect "slot 2 is gone" "$(index)" "1 [(1, '$first')]"
expect "its files are gone" "$(ls "$state/slots" | grep -c 002 || true)" 0

shared() { grep -c 'name="keyF_' "$out/data/shared_prefs/gamedata.xml"; }
before=$(shared)
play start --hidden
play "$title" "pick \"$(wslpath -w "$zip")\"" > /dev/null
menu "Import save"
play 'tap "Rain" 1' 'wait text "A recovery copy"' 'sleep 1' 'tap 503 761' 'sleep 3' > /dev/null || true
play "$title" 'sleep 1' quit > /dev/null
sleep 3
expect "the import replaced slot 1" "$(index)" "1 [(1, 'Rain')]"
expect "settings shared by all slots stay" "$(shared)" "$before"
expect "the old save was kept" "$(ls -d "$out"/data/backups/before-import-* | tail -1 | xargs ls | head -1)" 0

cp "$state/campaign.json" "$state/campaign.json.bak"
head -c 500 "$state/campaign.json.bak" > "$state/campaign.json"
play start --hidden
play "$title" 'expect "Rain"' quit > /dev/null
python3 -c "import json;json.load(open('$state/campaign.json'))"
echo "ok     a damaged save is replaced by the version before it"
