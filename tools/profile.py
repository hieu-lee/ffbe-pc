#!/usr/bin/env python3
"""Shows the report of --profile with the names of our own functions.
profile.py [REPORT]"""
import bisect, collections, os, re, subprocess, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
report = sys.argv[1] if len(sys.argv) > 1 else f"/mnt/c/Users/{os.environ['USER']}/AppData/Local/ffbe-pc-dev/data/profile.txt"
text = open(report).read()
head, addresses = text.split("addresses in exvius.exe\n")
print(head)
env = dict(os.environ, LD_LIBRARY_PATH=root + "/deps/sys/usr/lib/x86_64-linux-gnu")
nm = subprocess.run([root + "/deps/sys/usr/bin/x86_64-w64-mingw32-nm", "-nC", root + "/build/exvius.exe"], capture_output=True, text=True, env=env).stdout
base = int(re.search(r"^([0-9a-f]+) . __ImageBase$", nm, re.M)[1], 16)
names = sorted((int(m[1], 16) - base, m[2]) for m in re.finditer(r"^([0-9a-f]+) [tTwW] (.*)$", nm, re.M))
keys = [n[0] for n in names]
own, windows = addresses.split("\ncalls of Windows\n")
for title, part in ("functions of exvius.exe", own), ("time in Windows, by the function of exvius.exe that called it", windows):
    sums = collections.Counter()
    for m in re.finditer(r"([\d.]+)% exe\+([0-9a-f]+)", part):
        sums[names[bisect.bisect(keys, int(m[2], 16)) - 1][1][:150]] += float(m[1])
    print(title)
    for n, v in sums.most_common(50):
        print(f"{v:6.2f}% {n}")
    print()
