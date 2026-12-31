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
license mingw-w64 sys/usr/share/doc/mingw-w64-common/copyright
license SDL2 SDL2-2.32.10/LICENSE.txt
license FreeType freetype-VER-2-13-3/docs/FTL.TXT
license mimalloc mimalloc-2.2.4/LICENSE
license musl musl-1.2.5/COPYRIGHT
license zlib zlib-1.3.1/LICENSE
license libdeflate libdeflate-1.24/COPYING
license WebView2 webview2/LICENSE.txt
license json inc/json-LICENSE.MIT
license optimized-routines aor/LICENSE
cat > "$dest/README.txt" <<'T'
FINAL FANTASY BRAVE EXVIUS, offline client for Windows

Start Exvius.exe. The first start downloads the game data once (17.7 GB). You can stop and go on later.
After that the game needs no internet. When there is some, it installs new versions of this program at the start by itself,
and with them the version of Exvius Offline that they are made for; F1 has a switch for that. The program of before is kept as Exvius.old.exe.

Mouse      tap and swipe
1 to 6     tap the six units of a battle, for chains: 1 2 above, 3 4 in the middle, 5 6 below (wide picture: 1 2 3 above, 4 5 6 below)
Escape     back button of the phone
F1         settings: full screen, wide picture for a monitor, updates, sound, frame limit, data folder
F11        full screen
Ctrl+V     paste into a text field

Behind a proxy: Exvius.exe --proxy http://user:password@host:8080, or set HTTPS_PROXY.
To play on Linux or on a phone, see "Linux" and "Play on a phone" at https://github.com/hieu-lee/ffbe-pc

Saves are in data\files\exvius\state, older versions in data\backups. "Manage save" on the title screen
exports and imports saves; the files are the same as those of the Android version.
If something goes wrong, the file data\log.txt says what happened.
After a fatal error, data\last-crash.txt keeps the crash log across restarts.

The licenses of the libraries in the program are in the folder licenses. This software is based in part on the
work of the FreeType Team.
T
du -sh "$dest"
