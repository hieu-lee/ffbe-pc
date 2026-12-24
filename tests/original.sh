#!/bin/bash
# Writes tests/formulas.txt: what the ARM64 code itself gives for the input of tests/formulas.cpp. Needed again
# only when that input changes. Fetches QEMU and the C library for ARM64 into deps/arm.
set -eo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
arm=$root/deps/arm
if [ ! -x "$arm/usr/bin/qemu-aarch64" ]; then
    mkdir -p "$arm/debs"
    (cd "$arm/debs" && apt-get download qemu-user libc6-dev-arm64-cross libc6-arm64-cross linux-libc-dev-arm64-cross libgcc-15-dev-arm64-cross libstdc++-15-dev-arm64-cross)
    for f in "$arm"/debs/*.deb; do dpkg -x "$f" "$arm"; done
fi
export PATH=$root/deps/sys/usr/bin:$PATH LD_LIBRARY_PATH=$root/deps/sys/usr/lib/x86_64-linux-gnu
game=$root/deps/apk/lib/arm64-v8a/libgame.so
"$root/tests/guest.sh"
work=$root/build/original
mkdir -p "$work"
names() { aarch64-linux-gnu-nm -D --undefined-only "$1" | awk '{print $2}' | sed 's/@.*//'; }
defined=$(aarch64-linux-gnu-nm --defined-only "$arm/usr/aarch64-linux-gnu/lib/libc.a" "$arm/usr/aarch64-linux-gnu/lib/libm-2.43.a" 2>/dev/null | awk '$2 ~ /[TWDBRi]/ {print $3}' | sort -u)
(names "$game"; names "$root/build/libguest.so") | sort -u | grep -v '^__cxa\|^pthread\|^_Unwind\|^dl_' | comm -12 - <(echo "$defined") > "$work/all"
sed -n 's/^#define \([a-z0-9]*\) g_.*/\1/p' "$root/src/math/names.h" | sort > "$work/math"  # these come from the phone's library
comm -23 "$work/all" "$work/math" > "$work/names"
{
    echo 'struct Name { const char* name; void* address; };'
    sed 's/.*/extern "C" char the_&[] asm("&");/' "$work/names"
    sed 's/.*/extern "C" char the_&[] asm("g_&");/' "$work/math"
    echo 'extern const Name c_library[] = {'
    sed 's/.*/{"&", the_&},/' "$work/names" "$work/math"
    echo '{nullptr, nullptr}};'
} > "$work/names.cpp"
cxx() {
    aarch64-linux-gnu-g++ -std=c++20 -O1 -B"$arm/usr/lib/gcc-cross/aarch64-linux-gnu/15" -B"$arm/usr/aarch64-linux-gnu/lib" -isystem "$arm/usr/aarch64-linux-gnu/include/c++/15" \
        -isystem "$arm/usr/aarch64-linux-gnu/include/c++/15/aarch64-linux-gnu" -isystem "$arm/usr/aarch64-linux-gnu/include" "$@"
}
sources=$(sed -n '/^set(MATH /,/)/p' "$root/CMakeLists.txt" | sed 's/set(MATH//; s/)//')
musl=$root/deps/musl-1.2.5
mkdir -p "$work/bits"
sed -f "$musl/tools/mkalltypes.sed" "$musl/arch/aarch64/bits/alltypes.h.in" "$musl/include/alltypes.h.in" > "$work/bits/alltypes.h"
rm -rf "$work/math.d" && mkdir "$work/math.d"
(cd "$work/math.d" && aarch64-linux-gnu-gcc -nostdinc -D_GNU_SOURCE -c -O2 -ffp-contract=fast -fno-builtin -w -Darm_math_invalidf=__math_invalidf -include "$root/src/math/names.h" \
    -I"$root/src/math/shim" -I"$musl/src/internal" -I"$work" -I"$musl/arch/aarch64" -I"$musl/arch/generic" -I"$musl/include" \
    $(for s in $sources; do echo "$musl/src/math/$s.c"; done) "$root"/deps/aor/{sinf,cosf,sincosf,sincosf_data}.c)
aarch64-linux-gnu-ld -r -o "$work/math.o" "$work"/math.d/*.o
aarch64-linux-gnu-objcopy --wildcard --keep-global-symbol="g_*" "$work/math.o"  # the others are in glibc, too
cxx -static -L"$arm/usr/aarch64-linux-gnu/lib" -L"$arm/usr/lib/gcc-cross/aarch64-linux-gnu/15" -o "$work/original" "$root/tests/original.cpp" "$work/names.cpp" "$work/math.o" -nodefaultlibs -lstdc++ -Wl,--start-group -l:libm-2.43.a -l:libmvec.a -lgcc -lgcc_eh -lc -Wl,--end-group
"$arm/usr/bin/qemu-aarch64" "$work/original" "$game" "$root/build/libguest.so" > "$work/formulas.txt"
mv "$work/formulas.txt" "$root/tests/formulas.txt"
cat "$root/tests/formulas.txt"
