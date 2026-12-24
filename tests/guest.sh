#!/bin/bash
# Builds the ARM64 test library, build/libguest.so.
set -e
cd "$(dirname "$0")/.."
mkdir -p build
PATH=$PWD/deps/sys/usr/bin:$PATH LD_LIBRARY_PATH=$PWD/deps/sys/usr/lib/x86_64-linux-gnu \
    aarch64-linux-gnu-g++-15 -std=c++20 -O1 -fPIC -shared -nostdlib -fno-stack-protector -mno-outline-atomics -ffp-contract=off \
    -Wl,--hash-style=both,--allow-shlib-undefined -o build/libguest.so tests/guest.cpp tests/formulas.cpp
