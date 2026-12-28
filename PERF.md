# Speed

Measured with the release build on a small laptop: Intel Core i7-8665U (2019, 15 W), its built-in UHD Graphics 620,
16 GB of memory, Windows 11, 60 Hz screen, game data v0.2.13. The game draws 720 x 1280.

"Work" is what the game thread needs for a frame. For 60 frames per second it must stay below 16.7 ms.
"Frame" is the time between two frames, which follows the screen: 16.7 ms and up to 0.6 ms more or less.

| Scene | Work: average, 95 %, 99 % within | Worst | Frame: 99 % within | Processor, of one core | Memory in RAM |
|---|---|---|---|---|---|
| Home | 3.0, 4.8, 5.3 ms | 7 ms | 17.2 ms | 38 % | 0.2 to 1.2 GB |
| scrolling through the units | 2.3, 3.5, 4.2 ms | 5 ms | 17.2 ms | 33 % | 1.1 GB |
| story battle of three waves on AUTO | 10.4, 16.5, 28.5 ms | 117 ms | 29.7 ms | 97 % | 2.0 GB |
| chain of 100 hits, effects loaded | 8.6, 11.1, 13.2 ms | 14 ms | 17.3 ms | 96 % | 2.0 GB |

The first two and the story battle: `tools/measure.py --hidden`. The chain: `tools/heavy.py`, with a save of
`tests/make_save.py FILES_FOLDER heavy`: two units cast Gemini Blade three times (chain family Bolting Strike) and two
Summer - Radiant Sun three times (Absolute Mirror of Equity), all at the same time. Of the story battle, the slow frames are the start of each wave and the first time of each effect. The table is from
before the changes of the next section, with no other game on the PC.

| Start (`tools/start_time.py`) | to the title | from the tap there to Home |
|---|---|---|
| first start of a new version, all code is translated anew | 10.3 s | 11.6 s |
| later | 6.8 to 7.0 s | 11.0 to 14.2 s |

## Less memory, fewer pauses

Measured with a test save of 1000 units and 400 kinds of materials, while two other copies of the game ran on the same laptop. So the times
are longer than in the table above and change by a third from run to run; only the comparison counts. Before is `378455b`.

| | before | now |
|---|---|---|
| at Home after four rounds of a quest, memory in RAM | 1.9 GB | 0.6 GB |
| at the end of a battle quest, memory in RAM and private | 2.1, 3.1 GB | 0.9 to 1.1, 1.8 to 1.9 GB |
| after 18 hours of battles, private | 8 to 8.6 GB, and growing | no growth that the tests could see |
| frames above 100 ms, sum for one round of a quest that was played before | 5.5 to 6.4 s | 2.2 to 2.4 s |
| list of 1000 units, first time that they scroll by, time in slow frames (14 s of scrolling) | 4.4 s | 1.0 s |
| the same list later, work for a frame, 99 % within | 15 ms | 9 to 13 ms |
| chain of 100 hits, work for a frame, average of six casts each, in turn | 18.6 ms (14.4 to 23.6) | 16.4 ms (14.1 to 21.3) |
| curves and rotations of the game, in translated code (`tween`, `slerp`, `createRotation`) | 13.5 million cycles | 7.6 million |

- Memory that never came back: the game makes some objects with one reference too many, most of all all units of both parties for each
  battle. `lost.cpp` writes them down and gives them back three pages later, outside of battles. The icons of buffs are lost, too, but stay (some
  10 KB for each battle): their unit can hold the last reference, and giving that one back ended the program.
- The tables of the added server are 700 MB of small objects. Now they lie in blocks of 64 KB, which are packed to a tenth and unpacked when somebody
  reads them.
- Pictures: a page brings up to 150 MB of them, unpacked, and hands them to OpenGL without a look. Now the OpenGL thread unpacks them, and
  the memory for the game's copy is only taken if the game reads it.
- Archives: for the picture of one unit the game bound all 155 archives with units and let them go again. Now only those that have the file. And the
  game thread slept 10 ms each time while another thread closed a file.
- The server read and wrote its JSON in translated code. Now native.
- Which event makes a unit stronger: 15,000 rows were asked for each unit, 10 ms. Now the game gets only the rows that name the unit.
- Lists of the pictures in a large one (`.plist`) are kept, instead of read as XML for each page.
- Translated code: every operation with a single number went through a general register and back. Now they stay in the vector registers.

`tools/again.py` measures the rounds, `--leaks` finds what stays.

## What made it faster

The chain of 100 hits, same scene and PC, second start of each version, first and second cast (numbers differ by some ms from run to run):

| | average | 95 % within | 99 % within | worst |
|---|---|---|---|---|
| before (`79f43c5`) | 13.0, 13.6 ms | 24.7, 25.3 ms | 42.7, 32.6 ms | 45.8, 38.8 ms |
| now | 8.6, 8.6 ms | 11.4, 11.1 ms | 20.4, 13.2 ms | 28.6, 14.4 ms |

- Shader programs: the game makes the same few again for each effect, 23 ms each. Now the driver's result is kept.
- Files in archives: a search through the whole table for each picture and sound. Now an index.
- OpenGL: some 4000 calls for each frame, and the driver woke its own thread for many of them. Now a queue and a thread.
- `FRECPE`, which the particles use for divisions, was a call for each number. Now it is written as code.
- Both threads run before the background work of other programs.
- Earlier: from the title to Home took 24 s. The tables of the game are read without a frame between them, and its JSON, PNG,
  number and particle functions have native versions.

A save of 690 units, rank 117, same PC. Home and the list of units:

| | before (`3586072`) | now |
|---|---|---|
| Home, work for a frame | 97.7 ms, 16 to 20 frames per second | 3.3 ms, 99 % within 7.3 ms, 60 frames per second |
| list of 667 units, work for a frame, at rest and scrolling | not measured | 4.7 and 5.4 ms, 99 % within 8.0 ms, worst 9.7 ms |

From the finger on the button to the last slow frame of the new page, for a page that was open once since the start. The first time
takes longer, because the pictures and the bonuses of each unit are not in memory yet: 1.2 to 1.6 s for Units, 1.8 to 3.5 s for the list, 0.9 to 1.0 s for Summon.
The times change by some 0.2 s with what else the PC does.

| | before | now |
|---|---|---|
| Units | 1.33 s | 0.5 to 0.9 s |
| list of units | 3.99 s | 0.5 to 0.6 s |
| back to Units | 1.26 s | 0.5 s |
| Home | 1.80 s | 0.6 to 0.9 s, once 1.7 s |

- Home: the game paints fog on the picture of the arena, point by point, 52 to 60 ms in each frame. The native version takes 2 ms and
  its 40 test pictures are the same bit for bit.
- Searches through the lists of events and units, for each picture of a unit. Now an index, and the answers are kept.
- Pictures: `libdeflate` instead of `zlib`, and the last ones stay in memory, packed into at most 128 MB.
- The game opened its tables again for each row, 3000 times for one visit to Home. Now the files stay open.
- Pages slide and fade three times as fast. The game waits for that before it begins with the next page.

## On a phone

Sunshine v2026.914 with H.264 of the Intel chip (`encoder = quicksync`, `qsv_preset = veryfast`, `hevc_mode = 1`), 1920 x 1080, 60 frames
per second, 15 Mbit/s, received by a test client on the same PC, so without the Wi-Fi. A second copy of the game ran all the time.

| | new frames received per second | Sunshine: from the picture to the packets, 50 and 99 % within | sent |
|---|---|---|---|
| menus | 60.0 | 6.9, 8.0 ms | 5 to 6 Mbit/s |
| battle, nobody acts | 59.6 | 7.0, 10.5 ms | 9 Mbit/s |
| chain of 100 hits | 59.0 | 6.9, 10.5 ms | 9 Mbit/s |

While a phone is connected, Sunshine takes 10 to 25 % of one core, 8 to 10 % of the graphics chip and a quarter of its video unit.

- The screen changes to 1280 x 720, as many points as the game draws. That alone brought the chain from 42 to between 54 and 56 frames per second.
- The game gives its frames to Windows at the right moment, see `pace()`. Before, some 18 % of the pictures of a battle were late on the
  phone, now 0 to 1 %. It helps on the screen of the PC too: in a battle in full screen 10 to 30 % late before, 0 to 0.6 % now
  (six times 8 s each, in turn).
- With 720p instead of 1080p the phone gets the same picture, since the game draws no more points, and Sunshine needs half as much of the video
  unit (14 instead of 27 %) and 5 instead of 7 ms. 120 FPS costs no more than 60, because a picture that did not change is not sent.

From a tap on the phone to the whole picture with the answer there, 120 taps each, again without the Wi-Fi and with a second game running
(two rounds in turn, 1080p):

| | before (`90907f2`) | now |
|---|---|---|
| finger down, Home | 56 ms | 43 ms |
| finger down, battle | 57 ms | 44 ms |

The answer to the finger that goes up comes 31 ms sooner. As many pictures are late as before, 0.3 to 0.4 % at Home and in a quiet battle. In
the chain of 100 hits next to a second game in battle, 1 to 17 % are missing, before and now (six casts each); it depends on what the other
game does.

With the second game minimised, the finger down in a battle took 56 ms before and 36 ms with a trial version, which finished its frames 3 ms
before Windows collects them (30 taps each). The released version finishes them 4.5 ms before, because fewer are late then. It was not measured
again with one game alone; 1 to 2 ms more are likely.

- The game takes the touches after it has waited for the next frame, not before. That saves 9 to 12 ms for the finger down.
- It begins its frames as late as the graphics chip allows, which it measures in every fourth frame. That saves 1 to 4 ms next to
  a second game, and more when the chip has only one to draw (7 to 11 ms with the trial version).
- The end of a touch no longer waits for one more frame: another 17 ms for the finger up.
- The first tap after another window was in front counts, too.

Touches through a network and Windows 11 (test client that sends real touches, before and after v0.2.13-10):

| | before | now |
|---|---|---|
| one finger goes down, extra time until the game knows (0 is the fastest of all) | 12 to 78 ms, 46 on average | 0 to 22 ms, 10 on average |
| five fingers, 25 ms apart: fingers that reach the game | 20 of 50 | 50 of 50 |
| swipes from the four edges of the picture | 6 of 12 | 12 of 12 |
| a swipe that arrives as one single move | presses the button under it | swipes |

The Wi-Fi of the test laptop, 1200 bytes and back, 60 times per second:

| | 2.4 GHz | 5 GHz, same router |
|---|---|---|
| to the router, 95 and 99 % within | 18 to 21, 33 to 41 ms | 13 to 35, 19 to 48 ms |
| to another device in the same Wi-Fi, 95 and 99 % within | 30 to 34, 108 to 109 ms | 18, 30 to 32 ms |
| lost on the way to that device | 4.3 % | 2.0 % |

More data for repairs (`fec_percentage` of Sunshine at 50 and 90 instead of 20) did not make a stream with 1 % of lost packets smoother, and it
takes that from the picture.

Tried and dropped: a flip swap chain that goes past the desktop (the wait for OpenGL to finish costs what it saves), and the power plan
"Maximum Performance" of the graphics chip (1 ms).

## The wide picture

It costs what the upright one does: on Home 4.2 ms of work for a frame against 4.1, on the list of units 2.4 ms against 2.0, both at 60 frames per
second (`frames`, 8 seconds each). After three fights in a row the program had 3.0 GB, and stayed there.

## Two hours without a break

7391 s in one run with event bosses one after the other, more than 40 different battles: no crash, normal end. Private memory after
26, 76 and 123 minutes: 2830, 2911 and 2792 MB. The last 29 minutes on one page: 99 % of the frames within 17.2 ms.

## The largest costs that are left

1. The start of a mission: 3 to 4 s for the first one after a start, then 1 s, of loading while the picture stands still. The server in the library makes its answer from the whole
   save, and the battle reads all units at once, both in one frame of the game. To spread that would mean to change the game's logic.
2. Memory: 0.5 GB are more than a million small objects that the game keeps for its whole life, most of them rows of its own tables.
3. Particles and sprites of a battle in translated code, some 4 ms of a frame, spread over a hundred functions. No single one takes more
   than 0.6 ms, so native versions would bring little for the risk.

Not measured: the same scenes in an Android emulator, and other graphics chips.
