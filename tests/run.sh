#!/bin/bash
# Builds the ARM64 test library and runs exvius.exe --selftest with it.
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
out=${EXVIUS_DEV:-/mnt/c/Users/$USER/AppData/Local/ffbe-pc-dev}
"$root/tests/guest.sh"
"$root/tools/dev.sh"
cp "$root/build/libguest.so" "$root/tests/formulas.txt" "$out/"
"$root/tools/dev.sh" --hidden --volume 0 --selftest "$(wslpath -w "$out/libguest.so")" | grep -E "ok   |FAILED|got:|FATAL|CRASH|exit"
