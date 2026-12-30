cmake_minimum_required(VERSION 3.20)
project(exvius C CXX RC)
set(CMAKE_CXX_STANDARD 20)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(DEPS ${CMAKE_SOURCE_DIR}/deps)

# The math functions of the phone: the same sources as its C library, with fused multiply-add as on ARM.
set(M ${DEPS}/musl-1.2.5/src/math)
set(MATH acos acosf asin asinf atan atanf atan2 atan2f cos sin tan tanf sincos exp expf exp_data exp2f exp2f_data log log_data logf logf_data
  log10 log10f pow pow_data powf powf_data __cos __sin __tan __tandf __rem_pio2 __rem_pio2f __rem_pio2_large
  __math_divzero __math_divzerof __math_invalid __math_invalidf __math_oflow __math_oflowf __math_uflow __math_uflowf __math_xflow __math_xflowf)
list(TRANSFORM MATH PREPEND ${M}/)
list(TRANSFORM MATH APPEND .c)
add_library(phonemath STATIC ${MATH} ${DEPS}/aor/sinf.c ${DEPS}/aor/cosf.c ${DEPS}/aor/sincosf.c ${DEPS}/aor/sincosf_data.c)
target_include_directories(phonemath PRIVATE src/math/shim ${DEPS}/musl-1.2.5/src/internal ${DEPS}/musl-1.2.5/arch/generic)
target_compile_options(phonemath PRIVATE -O2 -mfma -ffp-contract=fast -fno-builtin -w -Darm_math_invalidf=__math_invalidf -include ${CMAKE_SOURCE_DIR}/src/math/names.h)

set(FT_DISABLE_ZLIB ON CACHE BOOL "")
set(FT_DISABLE_BZIP2 ON CACHE BOOL "")
set(FT_DISABLE_PNG ON CACHE BOOL "")
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "")
set(FT_DISABLE_BROTLI ON CACHE BOOL "")
add_subdirectory(${DEPS}/freetype-VER-2-13-3 freetype EXCLUDE_FROM_ALL)

file(GLOB ZLIB ${DEPS}/zlib-1.3.1/*.c)
add_library(z STATIC ${ZLIB})
target_include_directories(z PUBLIC ${DEPS}/zlib-1.3.1)
target_compile_options(z PRIVATE -O2 -w)

# Unpacks whole pictures, faster than zlib.
set(LD ${DEPS}/libdeflate-1.24)
add_library(deflate STATIC ${LD}/lib/utils.c ${LD}/lib/adler32.c ${LD}/lib/deflate_decompress.c ${LD}/lib/zlib_decompress.c ${LD}/lib/x86/cpu_features.c)
target_include_directories(deflate PUBLIC ${LD})
target_compile_options(deflate PRIVATE -O2 -w)

# The heap of Windows is slow for the many small blocks of the game.
add_library(mimalloc STATIC ${DEPS}/mimalloc-2.2.4/src/static.c)
target_include_directories(mimalloc PUBLIC ${DEPS}/mimalloc-2.2.4/include)
target_compile_definitions(mimalloc PRIVATE MI_STATIC_LIB _WIN32_WINNT=0x0A00 MI_WIN_USE_FIXED_TLS=1)  # see heap.cpp
target_compile_options(mimalloc PRIVATE -O2 -w)

# Layouts and pictures for the wide screen: src/wide/ as one ZIP file inside the program.
file(GLOB WIDE RELATIVE ${CMAKE_SOURCE_DIR}/src/wide CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/wide/*)
list(TRANSFORM WIDE PREPEND ${CMAKE_SOURCE_DIR}/src/wide/ OUTPUT_VARIABLE WIDE_PATHS)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/wide.zip DEPENDS ${WIDE_PATHS} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/src/wide
  COMMAND ${CMAKE_COMMAND} -E tar cf ${CMAKE_BINARY_DIR}/wide.zip --format=zip -- ${WIDE})
file(WRITE ${CMAKE_BINARY_DIR}/wide.rc "WIDE RCDATA \"${CMAKE_BINARY_DIR}/wide.zip\"\n")
set_source_files_properties(${CMAKE_BINARY_DIR}/wide.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_BINARY_DIR}/wide.zip)

add_executable(exvius src/main.cpp src/host.cpp src/packs.cpp src/update.cpp src/cpu.cpp src/elf.cpp src/libc.cpp src/stdio.cpp src/threads.cpp src/android.cpp
  src/jni.cpp src/java.cpp src/local.cpp src/prefs.cpp src/saves.cpp src/settings.cpp src/web.cpp src/phone.cpp src/zip.cpp src/text.cpp src/gl.cpp src/gl_queue.cpp src/gl_state.cpp src/gl_programs.cpp src/audio.cpp src/control.cpp src/profile.cpp src/leaks.cpp src/heap.cpp src/lazy.cpp src/tables.cpp src/translations.cpp src/faster.cpp src/archive.cpp src/binder.cpp src/lists.cpp src/exchange.cpp src/insignia.cpp src/lost.cpp src/server_json.cpp src/sprites.cpp src/png.cpp src/particles.cpp src/frost.cpp src/wide.cpp src/selftest.cpp src/exvius.rc ${CMAKE_BINARY_DIR}/wide.rc)
set(D ${DEPS}/dynarmic CACHE PATH "")
set(DB ${DEPS}/dyn-win CACHE PATH "")
set(SDL ${DEPS}/SDL2-2.32.10/x86_64-w64-mingw32)
set_source_files_properties(src/particles.cpp PROPERTIES COMPILE_OPTIONS "-mfma;-ffp-contract=off")
set_source_files_properties(src/server_json.cpp PROPERTIES COMPILE_OPTIONS "-mfma;-ffp-contract=off")
set_source_files_properties(src/frost.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma;-ffp-contract=off")
target_include_directories(exvius PRIVATE src ${DEPS}/inc ${DEPS}/webview2 ${D}/src ${D}/externals/mcl/include ${D}/externals/fmt/include ${SDL}/include/SDL2)
target_compile_definitions(exvius PRIVATE __USE_MINGW_ANSI_STDIO=1 UNICODE _UNICODE _WIN32_WINNT=0x0A00 NOMINMAX SDL_MAIN_HANDLED)
target_compile_options(exvius PRIVATE -O2 -mcx16 -Wall -Wextra -Wno-cast-function-type -Wno-missing-field-initializers)
target_link_libraries(exvius PRIVATE phonemath freetype z deflate mimalloc ${DB}/src/dynarmic/libdynarmic.a ${DB}/externals/mcl/src/libmcl.a ${DB}/externals/fmt/libfmt.a
  ${DB}/externals/zydis/libZydis.a ${DB}/externals/zydis/zycore/libZycore.a ${SDL}/lib/libSDL2.a
  -mwindows -static bcrypt psapi winhttp ws2_32 iphlpapi synchronization winmm imm32 ole32 oleaut32 version setupapi gdi32 user32 advapi32 shell32 uuid comctl32 comdlg32 dwmapi)
# Always at the same address, for the translated code of the last run (translations.cpp), and low, for short instructions.
target_link_options(exvius PRIVATE -Wl,--image-base,0x10000000 -Wl,--disable-dynamicbase -Wl,--disable-high-entropy-va -Wl,--disable-reloc-section)
