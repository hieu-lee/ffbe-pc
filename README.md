# FFBE offline client as a Windows program

Runs the ARM64 library of the "Exvius Offline" client (v0.2.14 beta) in a normal Windows process: no Android, no emulator.
The code of the game is translated by [dynarmic](https://github.com/Vita3K/dynarmic) (JIT, guest address = host address);
everything around it is written here: the C library of the phone, JNI and the Java classes, assets, OpenGL ES, OpenSL ES, text.
The game server is part of the library, so the network is used only for downloads.

## Play

1. Download the zip of the [latest release](../../releases/latest) and unpack it into a folder of its own.
2. Start `Exvius.exe`. The first start downloads the game data once, 17.7 GB; it can be stopped and goes on later.
3. After that the game needs no internet.

When the PC is online, this program looks for a new version of itself at each start. Each version names the version of Exvius Offline that it was
made for, and installs that by itself, program and data: only what has changed is downloaded. Without internet, or without a new version, it
just starts. A new program is tried first, hidden and with a copy of the saves; one that does not work here is not installed, and the game says
so. "Play now, update later" stops the download, and the next start goes on with it. F1 has a switch for all this.

This program updates itself in the same way from the [latest release](../../releases/latest) here: it loads the zip, tries the new version hidden, with
a copy of the saves, and takes its place only when that works. The old one stays beside it as `Exvius.old.exe`; that one can
be started, too, and does not replace itself. All this needs a folder that the program may write to.

It needs Windows 10 or 11 (64 bit), a graphics chip with OpenGL ES 2 or OpenGL 4.1, and about 20 GB of free space. Windows may warn about
an unknown publisher, because the program is not signed. Saves are in `data\files\exvius\state`, older versions in `data\backups`;
"Manage saves" on the title screen exports and imports the same files as the Android version.
After a fatal error, `data\last-crash.txt` keeps the log from the crash even after you restart.
The keys 1 to 6 tap the six units of a battle (1 2 above, 3 4 in the middle, 5 6 below; in the wide picture 1 2 3 above, 4 5 6 below), also
several at once, for chains.
F1 opens the settings, F11 is full screen, Escape is the back button of the phone. [PERF.md](PERF.md) has the speed on a small laptop.
[ffbe-cli](https://github.com/hieu-lee/ffbe-cli) lets a program play: it reads the screen as text and sends touches (`take_touch` in
`src/main.cpp`).

Behind a proxy, start it with `--proxy http://user:password@host:8080` or set `HTTPS_PROXY`; otherwise it uses the proxy of the Windows
settings. A proxy that opens the encryption needs its certificate among the trusted roots of Windows.

## The wide picture

"Wide picture" in the settings (F1) starts the game again with a picture of 16 to 9, made for a monitor: Home shows all seven places at once,
lists have two or more columns, a unit stands beside its skills, the maps fill the screen, and battles have the field in full width with the six
units below it. It is the same game with the same saves; the switch back is in the same place. `--wide` and `--upright` do the same for one
start. The painted scenes of the original are upright. What is to be seen at their sides was painted for this program with an image model, from
the originals. Keep the upright picture for a phone. The latest ffbe-cli works with both the upright and wide pictures.

## Linux

It runs in Wine 11: `wine Exvius.exe`. The proxy is given as above, and a certificate that the Linux system trusts is trusted here, too.
(Wine 10 forgets certificates that were added only to its own store.) Any driver with OpenGL 4.1 does, also Mesa's llvmpipe on a server
without a graphics chip, with Xvfb as the screen. There the drawing is most of the work: on a laptop a battle took six threads for 38
frames per second. For a program that plays by text, `--hidden --no-picture` leaves the drawing out: 60 frames per second with half a
thread. It can still ask for a picture: with `--control FOLDER`, the line `shot C:\picture.png` in `FOLDER\cmd.txt` (`tools/play.sh`
shows how to write it) makes the game draw one frame.

## Play on a phone

The PC runs the game and sends its picture; the phone sends the touches back. On the PC install
[Sunshine](https://github.com/LizardByte/Sunshine/releases), on the phone an app for it:

- **To chain with two thumbs, take one that sends every finger**, for example VoidLink for the iPhone (a paid version of Moonlight) with the touch
  mode "Native Touch".
- The free Moonlight for the iPhone sends one finger only. It leaves out a second one that comes down before the first has gone up.

1. In Sunshine's `config\apps.json` add an app without a command of its own, so that the game goes on when the phone leaves:
   `{"name": "Exvius", "detached": ["\"C:\\Games\\Exvius\\Exvius.exe\" --phone"]}`. It opens the game or takes the one that runs.
2. In the app choose 720p, 60 FPS (or 120 on a phone that offers it) and the touch mode ("Touchscreen" in Moonlight), then open Exvius and hold the
   phone upright. A picture of the game has just as many points as 720p: 1080p looks the same and costs the PC twice as much video work.
3. Lag mostly comes from the Wi-Fi: connect both to 5 GHz, or better the PC with a cable. With 2.4 GHz single packets can take 30 to 100 ms.
   Windows often stays on 2.4 GHz when both bands of a router have the same name. `netsh wlan show interfaces` tells the band, and many adapters have
   "Preferred Band" in the Device Manager.

These apps show wide pictures. So while a phone is connected, the game covers the main screen of the PC with its picture turned to the
left, in the mode 1280 x 720 (Sunshine sends the size that the phone asks for). The window comes back
when the phone is gone. Until the game ends, it does the same for everything else that Sunshine sends. For another screen, give a part of
its hardware name in the Device Manager (`--phone HPN36AC`) and choose the same one in Sunshine (`output_name`). Long presses work. While a
phone is connected, the game takes the three- and four-finger gestures of Windows 11 for itself and gives them back after that. Web pages and
the window that asks for text are not turned. On Intel graphics, H.264 (`hevc_mode = 1`) costs the least. [PERF.md](PERF.md) has numbers.

This is a hobby project of fans. It has nothing to do with Square Enix, gumi or Alim, and it contains nothing of the game: neither the
repository nor the release holds the APK or its data. Both are downloaded from the
[Exvius Offline](https://github.com/Elvlin/exvius-offline-beta) project (its beta, which gets fixes first), by the program itself and by `tools/bootstrap.sh`.

## How it is built

| File | Job |
|---|---|
| `src/cpu.cpp`, `src/guest.h` | JIT per thread, calls in both directions, import stubs (`svc #n; ret`) |
| `src/translations.cpp` | keeps the translated code for the next start (`data\translations*.bin`) |
| `src/faster.cpp`, `archive.cpp`, `binder.cpp`, `lists.cpp`, `sprites.cpp`, `png.cpp`, `particles.cpp`, `frost.cpp`, `server_json.cpp` | native versions of a few functions of the game that cost the most time |
| `src/lazy.cpp`, `tables.cpp`, `lost.cpp` | memory: pictures that nobody has read take none, tables are packed until somebody reads them, objects that the game forgets are given back |
| `src/elf.cpp` | loads and links `libgame.so`, symbol names |
| `src/libc.cpp`, `stdio.cpp`, `threads.cpp` | bionic: memory, text, numbers, time, files, threads, futex, raw system calls |
| `src/math/`, `phonemath` in CMake | the math functions of the phone's C library, so that results match |
| `src/jni.cpp`, `java.cpp`, `local.cpp`, `prefs.cpp` | JNI table, Java classes of the app, local server and files, SharedPreferences |
| `src/gl.cpp`, `gl_state.cpp`, `gl_programs.cpp`, `gl_queue.cpp`, `gl_driver.h` | OpenGL ES, or OpenGL where there is only that: runs in a thread of its own, state and shader programs that the game asks for are kept |
| `src/android.cpp`, `audio.cpp`, `text.cpp` | assets and log, sound mixer, text pictures with Android's layout |
| `src/saves.cpp`, `zip.cpp` | save slots, export and import, backups |
| `src/web.cpp` | web pages of the game in Microsoft Edge WebView2, outside links, bug report |
| `src/host.cpp`, `packs.cpp`, `settings.cpp`, `main.cpp` | paths, crash log, download of the data, settings, window and frame loop |
| `src/update.cpp` | finds, loads, tries and installs new versions |
| `src/wide.cpp`, `src/wide/` | the wide picture: `layouts.txt` moves what the tables of the game place (its language is described in `wide.cpp`), `wings_*.webp` are the sides of painted scenes, `map_*.webp` the maps of Dark Visions and World of Visions as landscapes, and the hall of Clash of Wills |
| `src/phone.cpp` | finds out whether a phone shows the game, and on which screen |
| `src/control.cpp`, `selftest.cpp`, `profile.cpp`, `leaks.cpp` | test tools |

## Build and run (WSL2 Ubuntu, no root needed)

    tools/bootstrap.sh                                   # tools and sources into deps/
    tests/run.sh                                         # checks below the game
    tests/saves.sh                                       # save slots, on the title screen
    tests/update.sh                                      # updates, with small made-up packs
    tests/touch.sh                                       # quick swipes and taps on the unit pages
    tests/wide.sh                                        # the pages of the wide picture
    tests/wide-crests.sh                                 # touches on Adventurer Crests (changes the save and puts it back)
    DETACH=1 tools/dev.sh --volume 50                     # build, start with a window
    tools/play.sh start --hidden                         # start for remote control
    tools/tour.py                                        # opens the main pages and takes pictures
    tools/start_time.py --hidden                         # starts and measures the time to the title and to Home
    tools/story.py 30                                    # plays story quests for 30 minutes
    tools/events.py 60                                   # plays bosses of the Dimensional Vortex, each once
    tools/measure.py --hidden                            # frame times, processor and memory of the usual scenes
    tools/play.sh start --hidden --wide --wide-files "$(wslpath -w src/wide)"   # the wide picture; the command `layouts` reads layouts.txt again
    tools/scenes.py 0 100 scenes.jpg                     # then, on a page other than Home: pictures of the painted scenes of battles, to look for seams
    tools/heavy.py                                       # frame times of a chain of 100 hits by four units
    tools/again.py 10                                    # plays the quest that is open ten times: what stays in memory, how long the picture stands still
    tools/play.sh 'wait title' 'tap 360 1100' screen 'shot a.png'

The program runs from `C:\Users\<user>\AppData\Local\ffbe-pc-dev`. With `--index FILE` (the scripts pass it) missing data files are
fetched when the game first asks for them; FILE lists them all and is made when it does not exist. Android paths (`/data/data/com.exvius.offline.test/...`) map to `data\` beside the program,
or to the folder given with `--data`. The log is `data\log.txt`; `--verbose` logs every file, `--trace TEXT` every import after a message with TEXT,
`--check` compares our knowledge of the OpenGL state, our PNG reader, the index of archives and the kept bonuses of units with the originals, `--time gl` measures the imports whose names begin so (shown by the command `frames`),
`--profile FROM TO` samples the game thread (`tools/profile.py` shows where it was, `tools/tree.py` who called for that), `tools/disassemble.py 0xADDRESS|NAME` disassembles the library.
`--leaks` writes down who takes memory: `leaks mark`, play, `leaks mark`, play on, and then `leaks` shows what was taken between the marks and is still there.

`--latest FILE` takes another `latest.json` for the installation and updates, for example an older one of the Exvius Offline project; `--no-update`
does not look for a new version. `--latest-program FILE` does the same for the `latest.json` of this program.

`tools/package.sh DEST` makes the folder for players. `tools/release.sh NOTES.md` publishes it: raise the version in `src/exvius.rc` first. The release
also holds a `latest.json` with the version, the address and the SHA-256 of the zip, which every player's copy reads when it starts.

## Things that are easy to get wrong

- The part of `libgame.so` that the offline project added calls the kernel directly (`svc #0`: fsync, gettid, getrandom, socket).
- All versions of Exvius Offline are the last official library, byte for byte at the same places, with a part of their own behind it; symbols and
  calls lead from the one into the other. So addresses in the official part (below `0x3f10000`) and the symbols can be trusted (`check_game`), and nothing else. A native
  version replaces a function only when the code of that has the known hash (`known_function`); in the added part the function is searched
  by its code without addresses (`moved_function`). The wide picture also depends on how the added part places its own things. So `packs.cpp` names
  one published state of program and data, by commit; run the tests of the wide picture before it names another one.
- It reads its package name from `/proc/self/cmdline`; without it the save goes to a wrong path.
- Translated code contains addresses. So the program, the library and the code cache each ask for a fixed place, the program has no
  relocations, and the key of the kept code covers everything it depends on. When a place is taken, the game just translates again.
- OpenGL runs in a thread of its own (`gl_queue.cpp`). A question to the driver stops the game until that thread has done everything,
  so what the game asks often is answered from what we know (`gl_state.cpp`, `gl_programs.cpp`). In commands for that thread use only `real::` functions
  and copies of the data: the memory of the game may be used for something else by then. `--check` runs everything in the game thread.
- Three faults of the published game are mended in `src/faster.cpp`: its server could not read a list with a space before a number, so one recipe
  failed (`split_text`), some monsters of events have no name in the tables
  (`monster_name`), and a mission that a title of Adventurer Crests leads to crashed (`show_goals_in_area`).
- The driver never waits for the screen; `pace()` in `main.cpp` does. Compiling a shader program takes some 20 ms, so the driver's result is kept in `data\shaders.bin`.
- `tests/formulas.txt` holds what formulas, picture readers, hashes and matrix functions of `libgame.so` give without this port:
  `tests/original.sh` runs them in QEMU, with the same math library. The self-test compares the port with it.
- A native version of a game function must give the same bits. `tests/run.sh` compares them with the originals on made-up input,
  `--check` does so with every picture, every OpenGL question, every file of an archive and the kept bonuses of units while playing.
- Some addresses that the game holds have no memory behind them yet (`lazy.h`). The first look at one ends in `first_look` in `host.cpp`, which fills it.
  So what the game gives back must go through `guest_free`, never straight to `mi_free`, and nobody may look at a table while holding the lock of `tables.cpp`.
- WebView2 calls back on the main thread, which is the game thread. Requests of a page go to a background thread and return with `post_to_game`;
  waiting for the browser on the main thread would stop both. The command `page shot FILE` takes its picture, because `shot` holds only what OpenGL drew.
- Programs started from WSL run in Windows session 0 without a graphics driver, so `tools/dev.sh` starts the game through a scheduled task.
