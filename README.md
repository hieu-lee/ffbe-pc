# FFBE offline client as a Windows program

Runs the ARM64 library of the "Exvius Offline" client (v0.2.13) in a normal Windows process: no Android, no emulator.
The code of the game is translated by [dynarmic](https://github.com/Vita3K/dynarmic) (JIT, guest address = host address);
everything around it is written here: the C library of the phone, JNI and the Java classes, assets, OpenGL ES, OpenSL ES, text.
The game server is part of the library, so nothing uses the network.

This repository holds only the source of the port. The APK and the game data are downloaded by `tools/bootstrap.sh`
and by the program itself, and must not be published.

| File | Job |
|---|---|
| `src/cpu.cpp`, `src/guest.h` | JIT per thread, calls in both directions, import stubs (`svc #n; ret`) |
| `src/elf.cpp` | loads and links `libgame.so`, symbol names |
| `src/libc.cpp`, `stdio.cpp`, `threads.cpp` | bionic: memory, text, numbers, time, files, threads, futex, raw system calls |
| `src/math/`, `phonemath` in CMake | the math functions of the phone's C library, so that results match |
| `src/jni.cpp`, `java.cpp`, `local.cpp`, `prefs.cpp` | JNI table, Java classes of the app, local server and files, SharedPreferences |
| `src/android.cpp`, `gl.cpp`, `audio.cpp`, `text.cpp` | assets and log, OpenGL ES, sound mixer, text pictures with Android's layout |
| `src/saves.cpp`, `zip.cpp` | save slots, export and import, backups |
| `src/host.cpp`, `packs.cpp`, `settings.cpp`, `main.cpp` | paths, crash log, download of the data, settings, window and frame loop |
| `src/control.cpp`, `selftest.cpp`, `profile.cpp` | test tools |

## Build and run (WSL2 Ubuntu, no root needed)

    tools/bootstrap.sh                                   # tools and sources into deps/
    tests/run.sh                                         # checks below the game
    tests/saves.sh                                       # save slots, on the title screen
    DETACH=1 tools/dev.sh --volume 50                     # build, start with a window
    tools/play.sh start --hidden                         # start for remote control
    tools/tour.py                                        # opens the main pages and takes pictures
    tools/play.sh 'wait title' 'tap 360 1100' screen 'shot a.png'

The program runs from `C:\Users\<user>\AppData\Local\ffbe-pc-dev`. With `--index FILE` (the scripts pass it) missing data files are
fetched when the game first asks for them; FILE lists them all and is made when it does not exist. Android paths (`/data/data/com.exvius.offline.test/...`) map to `data\` beside the program,
or to the folder given with `--data`. The log is `data\log.txt`; `--verbose` logs every file, `--trace TEXT` every import after a message with TEXT,
`--profile FROM TO` samples the game thread (`tools/profile.py` shows the result), `tools/dis.sh FROM TO` disassembles the library.

`tools/package.sh DEST` makes the folder for players.

## Things that are easy to get wrong

- The part of `libgame.so` that the offline project added calls the kernel directly (`svc #0`: fsync, gettid, getrandom, socket).
- It reads its package name from `/proc/self/cmdline`; without it the save goes to a wrong path.
- Programs started from WSL run in Windows session 0 without a graphics driver, so `tools/dev.sh` starts the game through a scheduled task.
