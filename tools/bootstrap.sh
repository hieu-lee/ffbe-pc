#!/bin/bash
# Fetches every tool and source the build needs into deps/, without root, and builds dynarmic.
# Safe to run again: finished steps are skipped. Needs: Ubuntu with build-essential, git, curl, unzip, python3.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$root/deps/dl" "$root/deps/inc" "$root/deps/sys" "$root/deps/boost"
cd "$root/deps"

get() { [ -s "$1" ] || { curl -sLf -o "$1.part" "$2" && mv "$1.part" "$1"; }; }
fetch() { get "dl/$1" "$2"; }
unpack() { [ -d "$2" ] || tar xzf "dl/$1"; }

[ -x venv/bin/cmake ] || { python3 -m venv venv && venv/bin/pip -q install cmake ninja capstone; }

if [ ! -x sys/usr/bin/x86_64-w64-mingw32-g++-posix ]; then
    mkdir -p debs
    (cd debs && apt-get download mingw-w64-common mingw-w64-x86-64-dev g++-mingw-w64-x86-64-posix gcc-mingw-w64-x86-64-posix \
        gcc-mingw-w64-x86-64-posix-runtime gcc-mingw-w64-base binutils-mingw-w64-x86-64 gcc-aarch64-linux-gnu g++-aarch64-linux-gnu \
        binutils-aarch64-linux-gnu gcc-15-aarch64-linux-gnu g++-15-aarch64-linux-gnu cpp-15-aarch64-linux-gnu gcc-15-aarch64-linux-gnu-base libboost1.90-dev)
    for f in debs/*.deb; do dpkg -x "$f" sys; done
fi
ln -sfn "$root/deps/sys/usr/include/boost" boost/boost

client=client-0.2.14.apk
fetch $client https://github.com/Elvlin/exvius-offline-beta/releases/download/v0.2.14/exvius-offline-v0.2.14-beta.apk
echo "9495df259923c7abf285c5f524ff2384b08b84149d2e2259a4bc80f1c6cfbe18  dl/$client" | sha256sum -c --quiet
if [ "$(cat apk/unpacked-from 2>/dev/null)" != $client ]; then
    rm -rf apk
    unzip -qo dl/$client -d apk
    echo $client > apk/unpacked-from
fi
fetch sdl2.zip https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.zip
[ -d SDL2-2.32.10 ] || unzip -q dl/sdl2.zip
if [ ! -d webview2 ]; then
    fetch webview2.zip https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.4402.50/microsoft.web.webview2.1.0.4402.50.nupkg
    echo "ce932a5fc2e49a050839434eec3d31f8ff0b7cb8e2ffcc79cb541b256f4b1f2b  dl/webview2.zip" | sha256sum -c --quiet
    unzip -qj dl/webview2.zip build/native/include/WebView2.h build/native/x64/WebView2Loader.dll LICENSE.txt -d webview2
    echo '#include <eventtoken.h>' > webview2/EventToken.h  # mingw writes the name in small letters
fi
fetch ft.tgz https://github.com/freetype/freetype/archive/refs/tags/VER-2-13-3.tar.gz
unpack ft.tgz freetype-VER-2-13-3
sed -i 's/ftdebug.c builds\/windows\/ftver.rc/ftdebug.c/; /^ *src\/base\/ftver.rc)$/d; s/list(APPEND BASE_SRCS builds\/windows\/ftdebug.c$/&)/' freetype-VER-2-13-3/CMakeLists.txt
fetch zlib.tgz https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
unpack zlib.tgz zlib-1.3.1
fetch libdeflate.tgz https://github.com/ebiggers/libdeflate/archive/refs/tags/v1.24.tar.gz
unpack libdeflate.tgz libdeflate-1.24
fetch mimalloc.tgz https://github.com/microsoft/mimalloc/archive/refs/tags/v2.2.4.tar.gz
unpack mimalloc.tgz mimalloc-2.2.4
fetch musl.tgz http://archive.ubuntu.com/ubuntu/pool/universe/m/musl/musl_1.2.5.orig.tar.gz
unpack musl.tgz musl-1.2.5
mkdir -p aor
for f in sinf.c cosf.c sincosf.c sincosf.h sincosf_data.c math_config.h; do
    get aor/$f https://raw.githubusercontent.com/ARM-software/optimized-routines/v24.05/math/$f
done
get aor/LICENSE https://raw.githubusercontent.com/ARM-software/optimized-routines/v24.05/LICENSE
get inc/json.hpp https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp
get inc/json-LICENSE.MIT https://raw.githubusercontent.com/nlohmann/json/v3.11.3/LICENSE.MIT
get inc/stb_image_write.h https://raw.githubusercontent.com/nothings/stb/master/stb_image_write.h

if [ ! -d dl/dynarmic ]; then
    rm -rf dl/dynarmic.part
    git clone -q --recursive https://github.com/Vita3K/dynarmic dl/dynarmic.part
    git -C dl/dynarmic.part checkout -q e6fc9c5
    git -C dl/dynarmic.part submodule update -q --init --recursive
    git -C dl/dynarmic.part apply "$root/patches/dynarmic.patch"
    mv dl/dynarmic.part dl/dynarmic
fi
ln -sfn "$root/deps/dl/dynarmic" dynarmic
export PATH=$root/deps/venv/bin:$PATH
[ -f dyn-win/build.ninja ] || cmake -S dynarmic -B dyn-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DDYNARMIC_TESTS=OFF -DDYNARMIC_FRONTENDS=A64 \
    -DDYNARMIC_USE_BUNDLED_EXTERNALS=ON -DDYNARMIC_WARNINGS_AS_ERRORS=OFF -DDYNARMIC_USE_PRECOMPILED_HEADERS=OFF \
    -DBoost_INCLUDE_DIR="$root/deps/boost" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/mingw.cmake" >/dev/null
nice ninja -C dyn-win -j4 | tail -1
