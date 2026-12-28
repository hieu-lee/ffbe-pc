#!/usr/bin/env python3
"""Where the time of the last `profile` went, from the outside in: tree.py [PERCENT [TEXT]]
Shows what takes at least so much of all samples (default 1), of those with TEXT in a caller only what is below it."""
import bisect, collections, os, re, subprocess, sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = os.environ.get("EXVIUS_DEV", f"/mnt/c/Users/{os.environ['USER']}/AppData/Local/ffbe-pc-dev")
least, text = float(sys.argv[1]) if len(sys.argv) > 1 else 1, sys.argv[2] if len(sys.argv) > 2 else ""
env = dict(os.environ, LD_LIBRARY_PATH=root + "/deps/sys/usr/lib/x86_64-linux-gnu")
nm = subprocess.run([root + "/deps/sys/usr/bin/x86_64-w64-mingw32-nm", "-nC", root + "/build/exvius.exe"], capture_output=True, text=True, env=env).stdout
base = int(re.search(r"^([0-9a-f]+) . __ImageBase$", nm, re.M)[1], 16)
names = sorted((int(m[1], 16) - base, m[2]) for m in re.finditer(r"^([0-9a-f]+) [tTwW] (.*)$", nm, re.M))
keys = [n[0] for n in names]


def short(name):
    if name.startswith("exe+"):
        return "* " + names[bisect.bisect(keys, int(name[4:], 16)) - 1][1][:90]
    name = name.replace("std::__ndk1::", "").replace("basic_string<char, char_traits<char>, allocator<char> >", "string")
    return re.sub(r"\(.*\)", "", name)[:90]


known, count, all_samples = {}, collections.Counter(), 0
for line in open(out + "/data/profile-stacks.txt"):
    all_samples += 1
    stack = [known.setdefault(n, None) or known.__setitem__(n, short(n)) or known[n] for n in line.strip().split(";") if n]
    if text:
        at = next((i for i, n in enumerate(stack) if text in n), None)
        if at is None:
            continue
        stack = stack[at:]
    for i in range(1, len(stack) + 1):
        count[tuple(stack[:i])] += 1


def show(above, depth):
    below = sorted(((n, k) for k, n in count.items() if len(k) == depth + 1 and k[:depth] == above), reverse=True)
    for n, k in below:
        if n * 100 / all_samples >= least:
            print(f"{n * 100 / all_samples:6.2f}% {'  ' * depth}{k[-1]}")
            show(k, depth + 1)


print(all_samples, "samples")
show((), 0)
