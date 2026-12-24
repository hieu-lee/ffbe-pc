#!/bin/bash
# Makes the folder for players: tools/package.sh DEST. It holds the program, fonts and licenses, and none
# of the game: the first start downloads libgame.so and the data.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
dest=${1:?where to}
"$root/tools/dev.sh"
mkdir -p "$dest/fonts" "$dest/licenses"
cp "$root/build/exvius.exe" "$dest/Exvius.exe"
cp "$root/deps/webview2/WebView2Loader.dll" "$dest/"
LD_LIBRARY_PATH="$root/deps/sys/usr/lib/x86_64-linux-gnu" "$root/deps/sys/usr/bin/x86_64-w64-mingw32-strip" "$dest/Exvius.exe"
cp "$root"/fonts/* "$dest/fonts/"
license() { cp "$root/deps/$2" "$dest/licenses/$1.txt"; }
license dynarmic dynarmic/LICENSE.txt
for part in fmt/LICENSE.rst mcl/LICENSE robin-map/LICENSE xbyak/COPYRIGHT zycore/LICENSE zydis/LICENSE; do
    license "${part%%/*}" "dynarmic/externals/$part"
done
license boost sys/usr/share/doc/libboost1.90-dev/copyright
license SDL2 SDL2-2.32.10/LICENSE.txt
license FreeType freetype-VER-2-13-3/docs/FTL.TXT
license mimalloc mimalloc-2.2.4/LICENSE
license musl musl-1.2.5/COPYRIGHT
license zlib zlib-1.3.1/LICENSE
license WebView2 webview2/LICENSE.txt
license json inc/json-LICENSE.MIT
license optimized-routines aor/LICENSE
cat > "$dest/README.txt" <<'T'
FINAL FANTASY BRAVE EXVIUS, offline client for Windows

Start Exvius.exe. The first start downloads the game data once (17.4 GB). You can stop and go on later.
After that the game needs no internet.

Mouse      tap and swipe
Escape     back button of the phone
F1         settings: full screen, sound, frame limit, data folder
F11        full screen
Ctrl+V     paste into a text field

Saves are in data\files\exvius\state, older versions in data\backups. "Manage save" on the title screen
exports and imports saves; the files are the same as those of the Android version.
If something goes wrong, the file data\log.txt says what happened.
T
du -sh "$dest"
