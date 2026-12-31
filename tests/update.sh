#!/bin/bash
# Updates of the game with small made-up packs in a folder of its own, whose name has letters that not every program can
# read: new, changed and removed files, no internet, a new program that does not work, an interrupted installation. The
# real game is not started: without a graphics driver, as here, the program ends when it opens its window. By then an
# update is done, but every trial of a new program fails, so what follows a good one is prepared by hand.
# New versions of this program are copies of it with a higher version number.
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
export EXVIUS_DEV=/mnt/c/Users/$USER/AppData/Local/ffbe-pc-ộ日
data=$EXVIUS_DEV/data
rm -rf "$EXVIUS_DEV"
"$root/tools/dev.sh"
# As players get it: copies of up to 0.2.13-9 take no new file of more than 64 MB, see tools/release.sh.
LD_LIBRARY_PATH="$root/deps/sys/usr/lib/x86_64-linux-gnu" "$root/deps/sys/usr/bin/x86_64-w64-mingw32-strip" "$EXVIUS_DEV/exvius.exe"
python3 - "$EXVIUS_DEV" "$(wslpath -w "$EXVIUS_DEV")" <<'P'
import hashlib, json, os, struct, sys, zipfile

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
published("first", 1, [one], "0.2.14", 9148, 9145)
published("second", 2, [same, two], "0.2.14", 9148, 9148)
published("third", 3, [same, two, three], "9.9", 9999, 9148)
published("fourth", 4, [same, two], "9.9", 9999, 9999)


def release(name, version, digest=None):
    exe = open(f"{folder}/exvius.exe", "rb").read()
    at = exe.index(bytes.fromhex("bd04effe")) + 8  # the version in its resources
    a, b, c, d = map(int, version.replace("-", ".").split("."))
    new = exe[:at] + struct.pack("<4H", b, a, d, c) + exe[at + 8 :]
    pack(f"{name}.zip", {"Exvius/Exvius.exe": new, "Exvius/README.txt": "new", "Exvius/fonts/new.txt": "font"})
    digest = digest or hashlib.sha256(open(f"{folder}/{name}.zip", "rb").read()).hexdigest()
    json.dump({"version": version, "url": f"{windows}\\{name}.zip", "sha256": digest}, open(f"{folder}/{name}.json", "w"))


release("older", "0.2.13-1")
release("newer", "9.9.9-10")
release("damaged", "9.9.9-11", "0" * 64)
release("missing", "9.9.9-12")
os.remove(f"{folder}/missing.zip")
P
start() { timeout 60 "$EXVIUS_DEV/exvius.exe" --hidden --latest "$(wslpath -w "$EXVIUS_DEV")\\$1.json" --latest-program "$(wslpath -w "$EXVIUS_DEV")\\${3:-nowhere}.json" $2 > /dev/null 2>&1 || true; }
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
first="1 0.2.14 False long en/gone.txt=gone exvius/data/static/changed.txt=old exvius/data/static/same.txt=same"
expect "first start" "$(state)" "$first"
start first
expect "nothing new" "$(state)" "$first"
cp "$data/packs.json" "$data/installed.txt" "$EXVIUS_DEV/"
echo "3 files" > "$data/installed.txt"  # as older versions of this program left them
python3 - "$data/packs.json" <<'P'
import json, sys
index = json.load(open(sys.argv[1]))
del index["app"]
json.dump(index, open(sys.argv[1], "w"))
P
start first
expect "an older installation has the game of then" "$(state)" "${first/0.2.14/0.2.13}"
mv "$EXVIUS_DEV/packs.json" "$EXVIUS_DEV/installed.txt" "$data/"
start nowhere
expect "no internet" "$(state)" "$first"
start second
expect "a normal start only looks for a new version" "$(state)" "$first"
expect "and finds it" "$(grep -o "published.*data [0-9]*" "$data/log.txt")" "published: version 0.2.14, data 2"
app=$(python3 -c "import json; print(json.load(open('$EXVIUS_DEV/second.json'))['app']['sha256'])")
stamp=$(python3 -c "b=open('$EXVIUS_DEV/exvius.exe','rb').read(1024); p=int.from_bytes(b[60:64],'little'); print(int.from_bytes(b[p+8:p+12],'little'))")
echo -n "$app $stamp 2 3" > "$data/update-tries.txt"
start second
expect "after three tries that did not end it is left alone" "$(grep -c "left alone" "$data/log.txt")" 1
rm "$data/update-tries.txt"
start nowhere --update
expect "an update without internet" "$(state)" "$first"
start second --update
second="2 0.2.14 False long again en/added.txt=added exvius/data/static/changed.txt=new exvius/data/static/same.txt=same"
expect "update of the data" "$(state)" "$second"

start third --update
third="3 0.2.14 False long again en/added.txt=added exvius/data/static/changed.txt=new exvius/data/static/same.txt=same exvius/data/static/third.txt=third"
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
expect "the saves of before are kept" "$(cd "$data/backups/before-update-from-0.2.14" && cat files/exvius/state/campaign.json shared_prefs/gamedata.xml)" saveprefs

# This program itself.
own=$(sha256sum < "$EXVIUS_DEV/exvius.exe")
same() {
    for left in new-version exvius.old.exe data/update-program; do [ ! -e "$EXVIUS_DEV/$left" ] || { echo "$left"; return; }; done
    [ "$(sha256sum < "$EXVIUS_DEV/exvius.exe")" != "$own" ] || echo same
}
log() { grep -c "$1" "$data/log.txt" || true; }
start nowhere "" older
expect "an older release is not wanted" "$(same) $(log "published: version 0.2.13-1 of this program")" "same 1"
start nowhere --update older
expect "nor installed" "$(same) $(log trial)" "same 0"
start nowhere "" newer
expect "a normal start only finds a newer one" "$(same) $(log "published: version 9.9.9-10 of this program")" "same 1"
start nowhere --update damaged
expect "a damaged one is not installed" "$(same) $(log "notice: The new version of this program is damaged") $(ls "$data" | grep -c program-tries || true)" "same 1 0"
echo -n "9.9.9-12 2" > "$data/program-tries.txt"
start nowhere --update missing
expect "one that cannot be downloaded can be tried again" "$(same) $(log "notice: .* cannot be downloaded") $(ls "$data" | grep -c program-tries || true)" "same 1 0"
echo -n "9.9.9-10 3" > "$data/program-tries.txt"
start nowhere --update newer
expect "after three tries that did not end it is left alone" "$(same) $(log "ended with") $(log "left alone")" "same 0 1"
rm "$data/program-tries.txt"
start nowhere --update newer
expect "one that does not work is refused" "$(same) $(log "ended with [1-9]") $(log "notice: Version 9.9.9-10 of this program does not work")" "same 2 1"
start nowhere --update newer
expect "and not tried again" "$(same) $(log "ended with") $(log "left alone")" "same 0 1"
# One that works, as if the PC had been switched off before everything was in its place.
python3 -m zipfile -e "$EXVIUS_DEV/newer.zip" "$EXVIUS_DEV"
new=$(sha256sum < "$EXVIUS_DEV/Exvius/Exvius.exe")
mv "$EXVIUS_DEV/Exvius" "$EXVIUS_DEV/new-version"
mv "$EXVIUS_DEV/new-version/README.txt" "$EXVIUS_DEV/"
echo half > "$EXVIUS_DEV/new-version/unfinished.txt"
start nowhere
expect "what was not ready is thrown away" "$(same)" same
python3 -m zipfile -e "$EXVIUS_DEV/newer.zip" "$EXVIUS_DEV"
mv "$EXVIUS_DEV/Exvius" "$EXVIUS_DEV/new-version"
mv "$EXVIUS_DEV/new-version/README.txt" "$EXVIUS_DEV/"
printf 'README.txt\nfonts\\new.txt\n' > "$EXVIUS_DEV/new-version/ready.txt"
mkdir -p "$data/update-program/trial"
echo -n "new code" > "$data/update-program/trial/translations0.bin"
start nowhere
for ((i = 0; i < 100; i++)); do [ "$(log "end after a fatal error\|exit")" = 0 ] || break; sleep 0.2; done  # the new one runs by itself
expect "an interrupted installation of it goes on" "$(sha256sum < "$EXVIUS_DEV/exvius.exe") $(sha256sum < "$EXVIUS_DEV/exvius.old.exe")" "$new $own"
expect "with its files" "$(cat "$EXVIUS_DEV/README.txt" "$EXVIUS_DEV/fonts/new.txt" "$data/translations0.bin"; ls -d "$EXVIUS_DEV/new-version" "$data/update-program" 2> /dev/null)" "newfontnew code"
expect "and starts" "$(log "version 9.9.9-10 of this program")" 1
# Exvius.old.exe is the version of before. When there is no other, because the PC was switched off just then, it brings the new one into place.
old() { timeout 60 "$EXVIUS_DEV/exvius.old.exe" --hidden --latest nowhere --latest-program "$(wslpath -w "$EXVIUS_DEV")\\newer.json" $1 > /dev/null 2>&1 || true; }
exes() { cd "$EXVIUS_DEV"; ls -d *.exe new-version 2> /dev/null | tr '\n' ' '; sha256sum < exvius.old.exe; }
old --update
expect "the version of before stays as it is" "$(exes) $(log trial)" "exvius.exe exvius.old.exe $own 0"
mkdir "$EXVIUS_DEV/new-version"
mv "$EXVIUS_DEV/exvius.exe" "$EXVIUS_DEV/new-version/Exvius.exe"
echo README.txt > "$EXVIUS_DEV/new-version/ready.txt"
old
expect "and brings a missing new one back" "$(exes) $(sha256sum < "$EXVIUS_DEV/exvius.exe")" "exvius.exe exvius.old.exe $own $new"
rm -rf "$EXVIUS_DEV"
