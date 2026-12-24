#!/usr/bin/env python3
"""Disassembles functions of the game library, with the names of the functions they call.
disassemble.py 0x223387c [0x2233990]    from an address, to the end of the function or to the second address
disassemble.py LoginScene::procState    lists the functions whose name contains the text"""
import os, re, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PYTHON = ROOT + "/deps/venv/bin/python3"
if sys.executable != PYTHON and "/venv/" not in sys.prefix:
    os.execv(PYTHON, [PYTHON, *sys.argv])
import capstone

data = open(ROOT + "/deps/apk/lib/arm64-v8a/libgame.so", "rb").read()
segments = [struct.unpack_from("<IIQQQQQQ", data, struct.unpack_from("<Q", data, 32)[0] + i * 56) for i in range(struct.unpack_from("<H", data, 56)[0])]


def at(address, size):
    for kind, _, offset, va, _, in_file, _, _ in segments:
        if kind == 1 and va <= address < va + in_file:
            return data[offset + address - va:offset + address - va + size]
    return bytes(size)


dynamic = next(s for s in segments if s[0] == 2)
tags = dict(struct.unpack_from("<QQ", data, dynamic[2] + i) for i in range(0, dynamic[5], 16))
strings, symbols, relocations = tags[5], tags[6], at(tags[23], tags[2])


def symbol(i):
    name, info, _, section, value, size = struct.unpack("<IBBHQQ", at(symbols + i * 24, 24))
    return at(strings + name, 600).split(b"\0")[0].decode(), value, size


count = struct.unpack("<II", at(tags[4], 8))[1]
all_symbols = [symbol(i) for i in range(count)]
names = {v: (n, size) for n, v, size in all_symbols if v}
target = {}
for i in range(0, len(relocations), 24):
    where, info, _ = struct.unpack_from("<QQq", relocations, i)
    target[where] = all_symbols[info >> 32][0]


def callee(address):
    if address in names:
        return names[address][0]
    a, b = struct.unpack("<II", at(address, 8))
    if a & 0x9F00001F != 0x90000010:
        return ""
    pages = (a >> 5 & 0x7FFFF) << 2 | a >> 29 & 3
    return target.get((address & ~0xFFF) + (pages << 12) + (b >> 10 & 0xFFF) * 8, "")


def demangle(lines):
    env = dict(os.environ, LD_LIBRARY_PATH=ROOT + "/deps/sys/usr/lib/x86_64-linux-gnu")
    text = subprocess.run([ROOT + "/deps/sys/usr/bin/aarch64-linux-gnu-c++filt"], input="\n".join(lines), capture_output=True, text=True, env=env).stdout
    text = text.replace("std::__ndk1::", "").replace("basic_string<char, char_traits<char>, allocator<char> >", "string")
    return text


if sys.argv[1].startswith("0x"):
    start = int(sys.argv[1], 16)
    end = int(sys.argv[2], 16) if len(sys.argv) > 2 else start + names[start][1]
    engine = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    engine.skipdata = True
    out = []
    for i in engine.disasm(at(start, end - start), start):
        if i.address in names:
            out.append(names[i.address][0] + ":")
        call = re.fullmatch(r"#0x([0-9a-f]+)", i.op_str) if i.mnemonic in ("bl", "b") else None
        out.append(f"{i.address:x}: {i.mnemonic} {i.op_str}" + (f"  {callee(int(call[1], 16))}" if call else ""))
    print(demangle(out))
else:
    lines = demangle(f"{v:x} {size:x} {n}" for n, v, size in sorted(all_symbols, key=lambda s: s[1]) if v).splitlines()
    print("\n".join(l for l in lines if sys.argv[1] in l))
