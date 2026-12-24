#!/bin/bash
# Builds the ARM64 test library and runs exvius.exe --selftest with it.
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
out=${EXVIUS_DEV:-/mnt/c/Users/$USER/AppData/Local/ffbe-pc-dev}
mkdir -p "$root/build"
PATH=$root/deps/sys/usr/bin:$PATH LD_LIBRARY_PATH=$root/deps/sys/usr/lib/x86_64-linux-gnu \
    aarch64-linux-gnu-g++-15 -std=c++20 -O1 -fPIC -shared -nostdlib -fno-stack-protector -mno-outline-atomics -Wl,--hash-style=both,--allow-shlib-undefined \
    -o "$root/build/libguest.so" "$root/tests/guest.cpp"
"$root/tools/dev.sh"
cp "$root/build/libguest.so" "$out/"
"$root/tools/dev.sh" --hidden --selftest "$(wslpath -w "$out/libguest.so")" | grep -E "ok   |FAILED|got:|FATAL|CRASH|exit"
