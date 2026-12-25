#!/bin/bash
# Updates of the game with small made-up packs in a folder of its own, whose name has letters that not every program can
# read: new, changed and removed files, no internet, a new program that does not work, an interrupted installation. The
# real game is not started: without a graphics driver, as here, the program ends when it opens its window. By then an
# update is done, but every trial of a new program fails, so what follows a good one is prepared by hand.
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
export EXVIUS_DEV=/mnt/c/Users/$USER/AppData/Local/ffbe-pc-ộ日
data=$EXVIUS_DEV/data
rm -rf "$EXVIUS_DEV"
"$root/tools/dev.sh"
python3 - "$EXVIUS_DEV" "$(wslpath -w "$EXVIUS_DEV")" <<'P'
import hashlib, json, os, sys, zipfile

folder, windows = sys.argv[1:]
LONG = "native/long/" + "n" * 200 + ".txt"  # with the folder more than the 260 letters of old Windows programs


def pack(name, files):
    with zipfile.ZipFile(f"{folder}/{name}", "w", zipfile.ZIP_DEFLATED) as z:
        for path, text in files.items():
            z.writestr(path, text)
    return {"url": f"{windows}\\{name}", "size": os.path.getsize(f"{folder}/{name}")}


def published(name, revision, packs, program, code, oldest):
    app = {"version": program, "versionCode": code, "url": f"{windows}\\broken.apk", "sha256": hashlib.sha256(open(f"{folder}/broken.apk", "rb").read()).hexdigest()}
    json.dump({"revision": revision, "minAppVersionCode": oldest, "packs": packs, "app": app}, open(f"{folder}/{name}.json", "w"))


pack("broken.apk", {"lib/arm64-v8a/libgame.so": "no library"})
one = pack("one.zip", {"static/same.txt": "same", "static/changed.txt": "old", "native/en/gone.txt": "gone", LONG: "long"})
two = pack("two.zip", {"static/changed.txt": "new", "native/en/added.txt": "added" * 100})
same = pack("same.zip", {"static/same.txt": "same", LONG: "long again"})
three = pack("three.zip", {"static/third.txt": "third"})
published("first", 1, [one], "0.2.13", 9147, 9145)
published("second", 2, [same, two], "0.2.13", 9147, 9147)
published("third", 3, [same, two, three], "9.9", 9999, 9147)
published("fourth", 4, [same, two], "9.9", 9999, 9999)
P
start() { timeout 60 "$EXVIUS_DEV/exvius.exe" --hidden --latest "$(wslpath -w "$EXVIUS_DEV")\\$1.json" $2 > /dev/null 2>&1 || true; }
state() {
    python3 - "$data" <<'P'
import json, os, sys
os.chdir(sys.argv[1])
i = json.load(open("installed.txt"))
files = sorted(os.path.relpath(os.path.join(d, f), "files") + "=" + open(os.path.join(d, f)).read()[:5] for d, _, names in os.walk("files") for f in names if "state" not in d and "long" not in d)
long = [open(os.path.join("files/long", f)).read() for f in os.listdir("files/long")]
print(i["revision"], i["app"]["version"], os.path.exists("update"), *long, *files)
P
}
expect() { [ "$2" = "$3" ] && echo "ok     $1" || { echo "FAILED $1: got $2, want $3"; exit 1; }; }

start first
first="1 0.2.13 False long en/gone.txt=gone exvius/data/static/changed.txt=old exvius/data/static/same.txt=same"
expect "first start" "$(state)" "$first"
start first
expect "nothing new" "$(state)" "$first"
echo "3 files" > "$data/installed.txt"  # as older versions of this program left them
python3 - "$data/packs.json" <<'P'
import json, sys
index = json.load(open(sys.argv[1]))
del index["app"]
json.dump(index, open(sys.argv[1], "w"))
P
start first
expect "an older installation" "$(state)" "$first"
start nowhere
expect "no internet" "$(state)" "$first"
start second
expect "a normal start only looks for a new version" "$(state)" "$first"
expect "and finds it" "$(grep -o "published.*data [0-9]*" "$data/log.txt")" "published: version 0.2.13, data 2"
app=$(python3 -c "import json; print(json.load(open('$EXVIUS_DEV/second.json'))['app']['sha256'])")
stamp=$(python3 -c "b=open('$EXVIUS_DEV/exvius.exe','rb').read(1024); p=int.from_bytes(b[60:64],'little'); print(int.from_bytes(b[p+8:p+12],'little'))")
echo -n "$app $stamp 2 3" > "$data/update-tries.txt"
start second
expect "after three tries that did not end it is left alone" "$(grep -c "left alone" "$data/log.txt")" 1
rm "$data/update-tries.txt"
start nowhere --update
expect "an update without internet" "$(state)" "$first"
start second --update
second="2 0.2.13 False long again en/added.txt=added exvius/data/static/changed.txt=new exvius/data/static/same.txt=same"
expect "update of the data" "$(state)" "$second"

start third --update
third="3 0.2.13 False long again en/added.txt=added exvius/data/static/changed.txt=new exvius/data/static/same.txt=same exvius/data/static/third.txt=third"
expect "a program that does not work is refused, its data are used" "$(state)" "$third"
expect "the library is the old one" "$(stat -c %s "$data/libgame.so")" "$(stat -c %s "$root/deps/apk/lib/arm64-v8a/libgame.so")"
expect "it was started for that" "$(grep -c "libgame\|window\|OpenGL" "$data/refused-log.txt" | sed 's/[1-9].*/yes/')" yes
expect "the tries are not counted after the end" "$(ls "$data" | grep -c tries || true)" 0
start third --update
expect "it is not tried again" "$(state) $(grep -c trial "$data/log.txt")" "$third 0"
start fourth --update
expect "data that need it are left alone" "$(state)" "$third"

# A new program that works, as if the PC had been switched off while the files were moved: changed.txt is already in its place.
mkdir -p "$data/update/files/en" "$data/update/trial" "$data/files/exvius/state" "$data/shared_prefs"
echo -n save > "$data/files/exvius/state/campaign.json"
echo -n prefs > "$data/shared_prefs/gamedata.xml"
echo -n library > "$data/update/libgame-9999.so"
echo -n code > "$data/update/trial/translations0.bin"
echo -n later > "$data/update/files/en/added.txt"
python3 - "$data" <<'P'
import json, sys
d = sys.argv[1]
index = json.load(open(d + "/packs.json"))
index["revision"] = 5
index["app"].update(version="9.9", versionCode=9999)
json.dump(index, open(d + "/update/packs.json", "w"))
json.dump({"files": ["en\\added.txt", "exvius\\data\\static\\changed.txt"], "old": ["exvius\\data\\static\\third.txt", "exvius\\data\\static\\never.txt"], "program": "libgame-9999.so"}, open(d + "/update/ready.json", "w"))
P
start nowhere
expect "an interrupted installation goes on" "$(state)" "5 9.9 False long again en/added.txt=later exvius/data/static/changed.txt=new exvius/data/static/same.txt=same"
expect "with the new program and its translated code" "$(cat "$data/libgame.so" "$data/translations0.bin")" librarycode
expect "the saves of before are kept" "$(cd "$data/backups/before-update-from-0.2.13" && cat files/exvius/state/campaign.json shared_prefs/gamedata.xml)" saveprefs
rm -rf "$EXVIUS_DEV"
