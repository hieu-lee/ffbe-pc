#!/bin/bash
# Builds the Windows program, puts it with its files into the development folder on C: and
# runs it in the desktop session (programs started from WSL have no graphics driver there).
#   tools/dev.sh                      build only
#   tools/dev.sh --hidden --seconds 60   build, run, show the log; the exit code is the program's
#   DETACH=1 tools/dev.sh --hidden --control 'C:\...\control'   start it for tools/play.sh
# LIMIT=600 changes the time after which the program is stopped. EXVIUS_DEV names another folder, so that
# two checkouts can work side by side. INSTALL=1 starts like a player's copy: all data are downloaded first.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
out=${EXVIUS_DEV:-/mnt/c/Users/$USER/AppData/Local/ffbe-pc-dev}
task=$(basename "$out")
export PATH=$root/deps/venv/bin:$PATH
[ -f "$root/build/build.ninja" ] || cmake -S "$root" -B "$root/build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$root/cmake/mingw.cmake" -Wno-dev >/dev/null
if ! nice ninja -C "$root/build" -j4 > "$root/build/build.log" 2>&1; then
    grep -E "error|undefined" "$root/build/build.log" | head -40
    exit 1
fi
grep -E "src/.*warning" "$root/build/build.log" || true
mkdir -p "$out/fonts" "$out/data" "$out/control"
win=$(wslpath -w "$out")
stop() { powershell.exe -NoProfile -Command "Get-Process exvius -ErrorAction SilentlyContinue | Where-Object Path -eq '$win\\exvius.exe' | Stop-Process -Force" 2>/dev/null || true; }
cp -u "$root/build/exvius.exe" "$out/" 2>/dev/null || { stop; sleep 1; cp "$root/build/exvius.exe" "$out/"; }  # still running
cp -u "$root/deps/webview2/WebView2Loader.dll" "$out/"
cp -u "$root"/fonts/* "$out/fonts/"
library=$root/deps/apk/lib/arm64-v8a/libgame.so
if [ -z "$INSTALL" ] && ! cmp -s "$library" "$out/data/libgame.so"; then  # an older one may have a newer date
    [ ! -f "$out/index.json" ] || echo "Another version of the game: $out/data/files/exvius/data may have older files, which stay until you delete that folder (the saves are in exvius/state)."
    rm -f "$out/index.json"  # its list of files is fetched again
    cp "$library" "$out/data/"
fi
[ $# -gt 0 ] || exit 0

if [ ! -f "$out/task.ok" ]; then
    powershell.exe -NoProfile -Command "
        \$a = New-ScheduledTaskAction -Execute '$win\\exvius.exe' -Argument '@$win\\run.txt' -WorkingDirectory '$win'
        \$s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -Priority 4 -MultipleInstances Parallel
        \$p = New-ScheduledTaskPrincipal -UserId \$env:USERNAME -LogonType Interactive
        Register-ScheduledTask -TaskName $task -Action \$a -Settings \$s -Principal \$p -Force | Out-Null" && touch "$out/task.ok"
fi
[ -n "$INSTALL" ] && index=() || index=(--index "$win\\index.json")
printf '%s\n' "${index[@]}" "$@" > "$out/run.txt"
log=$out/data/log.txt
: > "$log"
/mnt/c/Windows/System32/schtasks.exe /run /tn "$task" > /dev/null
[ -z "$DETACH" ] || exit 0
code=124
for ((i = 0; i < ${LIMIT:-120} * 4; i++)); do
    sleep 0.25
    last=$(tail -c 6000 "$log" 2>/dev/null | grep -aoE "^ *[0-9.]+ (exit -?[0-9]+|end after a fatal error)" | tail -1) || true
    case $last in
        *exit*) code=${last##* }; break ;;
        *fatal*) code=3; break ;;
    esac
done
if [ $code = 124 ]; then stop; fi
cat "$log"
exit $code
