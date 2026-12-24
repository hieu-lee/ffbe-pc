#!/bin/bash
# Disassembles the game library: tools/dis.sh 0x3f1c700 0x3f1c900
root=$(cd "$(dirname "$0")/.." && pwd)
export LD_LIBRARY_PATH=$root/deps/sys/usr/lib/x86_64-linux-gnu
"$root/deps/venv/bin/python3" - "$root/deps/apk/lib/arm64-v8a/libgame.so" "$1" "$2" <<'P'
import sys, struct, capstone
data = open(sys.argv[1], 'rb').read()
a, b = int(sys.argv[2], 16), int(sys.argv[3], 16)
phoff, = struct.unpack_from('<Q', data, 32)
for i in range(8):
    t, f, off, va, pa, fs, ms, al = struct.unpack_from('<IIQQQQQQ', data, phoff + i * 56)
    if t == 1 and va <= a < va + fs:
        md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
        md.skipdata = True
        for x in md.disasm(data[off + a - va:off + b - va], a):
            print(f"{x.address:x}: {x.mnemonic} {x.op_str}")
P
