# Putting a game on a Miyoo Mini

What we learned from putting several games on a real Mini Plus. How sure each part is:

- **[real]** seen or measured on a real Mini Plus
- **[lab]** seen in Miyoo Lab only
- **[read]** from someone else's work or documents, not tried here

## 1. Pick the shortest road

Look for the first line that fits. Each one down is much more work.

| Your game | Road | Work |
|---|---|---|
| Made for a console or DOS | An emulator that is already on the Miyoo | minutes |
| Made with an engine from the list below | That engine's Miyoo version, plus the game's files | hours |
| Has open source in C or C++ | Build it for the Miyoo ("a real port") | days |
| Source in another language (JavaScript, Lua, Python) | Its interpreter in C, plus your own screen, sound and buttons | weeks |
| No source, a console game | Turn the game's machine code into C ("recompile"), then port that | weeks to months |
| No source, a Windows game | Write the engine again and read the game's own files | months |
| A new game of yours | The [kit](../kit) in this repository | an evening to start |

Only share what you may. Your build script and your own code are fine; the game's files are usually not. Let people
bring their own copy.

## 2. Ready-made engines

**In this repository** (MIT, use them for anything):

| | What it does | Start from |
|---|---|---|
| `kit/miyoo.h` | screen, buttons, sound, saves, both cores, clean quitting | [`starters/pixels`](../starters/pixels) |
| `kit/draw2d.h` | sprites, tile maps, text | [`starters/game2d`](../starters/game2d), a platform game |
| `kit/draw3d.h` | textured, lit 3D with fog and `.obj` models | [`starters/game3d`](../starters/game3d), an island to walk on |

**Engines that others have running on the Miyoo.** "Card": found on our own Onion card, so there is a Miyoo build of it. Check
each one's license before you ship it.

| To make or run | Engine | Where |
|---|---|---|
| Small new games | PICO-8 (fake08, retro8), TIC-80, LowRes NX | card, RetroArch |
| 2D games in Lua | Lutro, a smaller LÖVE | card, RetroArch |
| RPG Maker 2000 and 2003 games | EasyRPG | card, RetroArch |
| Point and click adventures | ScummVM | card, RetroArch |
| 3D shooters: Doom, Quake, Wolfenstein 3D | PrBoom, TyrQuake, ECWolf | card, RetroArch |
| DOS games | DOSBox Pure | card, RetroArch |
| Cave Story, OutRun, Flashback | NXEngine, Cannonball, REminiscence | card, RetroArch |
| GameMaker games such as Undertale | Butterscotch | card, Ports |
| Balatro, Slay the Spire, Stardew Valley, Endless Sky | a port made for that one game | card, Ports |
| Diablo, Duke Nukem 3D, Blood, OpenTyrian, VVVVVV, Super Mario 64 | devilutionX, EDuke32, NBlood and others | [read] [Ports-Collection](https://github.com/OnionUI/Ports-Collection) |
| Nintendo 64 games turned into C: StarCraft 64, Mario Kart 64, Ocarina of Time | [miyoo64](https://github.com/mr-finster/miyoo64), [mk64](https://github.com/cacuracaptors/mk64-miyoomini), [oot](https://github.com/cacuracaptors/oot-miyoomini) | the first [real], the others [read] |

**Parts for a port of your own:** [QuickJS-ng](https://github.com/quickjs-ng/quickjs) (JavaScript, MIT) [real], [minimp3](https://github.com/lieff/minimp3)
(MP3, public domain) [read], [Box2D](https://github.com/erincatto/box2d) (physics, MIT) [read], [wasm3](https://github.com/wasm3/wasm3) (WebAssembly, MIT) [read],
[N64Recomp](https://github.com/N64Recomp/N64Recomp) (Nintendo 64 games to C, MIT) [read].

SDL: 1.2 is on every Miyoo. SDL 2 exists as [steward-fu/sdl2](https://github.com/steward-fu/sdl2) and must come with your game [read].
Unity, Unreal and Godot games do not run: they need a graphics chip.

## 3. The machine

| | |
|---|---|
| Processor | two ARM Cortex-A7 at 1.2 GHz, 32-bit, with NEON [real]. It [can go faster](#a-faster-processor) |
| Graphics chip | none: every dot is drawn by the processor |
| Memory | 128 MB, of which the system shows 103 [real]. Plan for 60 |
| Screen | 640x480; 752x560 on the V4 and the Flip, if your app folder has an empty file called `full_resolution`. **Mounted upside down** |
| Buttons | D-pad, A B X Y, L1 L2 R1 R2, SELECT START MENU. No stick |
| Linux | kernel 4.9, C library **glibc 2.28** [real]: build in Debian buster and it starts |

Compiler flags: `-O2 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard`

## 4. What things cost

Measured with [`speedtest`](../speedtest) on a real Mini Plus. For 60 pictures a second you have 16.7 ms each, for 30 you have 33.

| | |
|---|---|
| Filling the whole 640x480 screen | 1.05 ms |
| **Reading it back** | **18.7 ms**: never read the screen's memory, keep your own copy |
| Blending a see-through 640x480 picture over another | 7.9 ms |
| Copying 1 MB | 1.3 ms |
| Moving 1000 3D points | 0.05 ms |
| Sorting 100,000 numbers | 42 ms |
| One step of a small interpreter | 27 ns, so about 600,000 steps in a 60 fps picture |
| One read from memory that is not in the cache | 130 ns, the time of 150 additions |
| Handing work to the other core and back | 0.015 ms |
| **Sleeping "1 ms"** | **10 ms** |

What that means:

- **Draw at 320x240** and double it. That is a quarter of the work and looks right on this screen, **except for
  text**: [draw that at full size](#a-small-world-with-sharp-text).
- **Keep data together.** The cache is 32 KB a core and 256 KB for both. Drawing in bands that fit in it beats clever tricks.
- **Use both cores.** Two threads cost each other almost nothing, even when both read a lot of memory.
- A division costs as much as 4 to 6 multiplications. Whole numbers and floats are both fine; doubles are slower.

`miyoo-lab run --speed` guesses these times for your own game without a Miyoo: see [the details](DETAILS.md#how-fast-will-it-be).

## 5. Tricks that made the difference

What our own ports do, and where to look. Try the first three before anything clever.

### A small world with sharp text

At 320x240 the world looks fine on this screen, but **small letters cannot be read**: the first thing people noticed in our Sonic
port. So draw the world small and only text, counters and menus at 640x480. [real]

- **With the kit:** `mi_sharp(0, 40)` gives a 640x480 picture that lies over the game's, for the rows you name. Both big
  [starters](../starters) use it. A line of text costs about 0.5 ms a picture, a see-through bar behind it 1 ms. [lab]
- **When you draw the triangles yourself** (Sonic Adventure 2): see-through triangles that lie flat on the screen, nearest of all, are
  text or menus. Leave them out of the small picture and draw them at double size over the enlarged one. That was about 12% more work in
  play, and double in menus, which have time to spare.
- **When the game draws through OpenGL or the like** (Pikmin): it draws the world, then flat things without a depth test. At the first of
  those, enlarge the world to the full size and draw the rest on that, with the viewport and scissor scaled too. [lab]
- Look at a screenshot closely: if every letter is made of 2x2 blocks, it is still small.
- Menus with no world behind them can be drawn at full size altogether.

### A faster processor

The Mini Plus has 1200 MHz, but bears more: Onion's own `cpuclock` goes to 1900 there, and the
[miyoo64](https://github.com/mr-finster/miyoo64) games run at these. **1800 MHz is up to half as fast again**, and more than most tuning gives.

| | Clock | |
|---|---|---|
| Mini Plus | 1800 MHz: our StarCraft port ran for hours at this | [real] |
| Mini, Mini V4 | 1500 MHz | [read] |
| Mini Flip | 1500 MHz: it says it is a Plus, but [crashed at 1800](https://github.com/mr-finster/miyoo64/issues/55). Tell it by its 752x560 screen | [read] |

- **With the kit:** `mi_boost(0)` after `mi_start` picks the right one. Without the kit, take `kit/miyoo_clock.c` and `.h` (MIT, from
  miyoo64) and call `miyoo_clock_boost()`; build with `-DMIYOO`. The StarCraft port uses this same code on a real Mini Plus; the kit's
  own `mi_boost` has only run in the lab, where the clock cannot change. Try a sleep and a quit on a real one.
- Writing `performance` to the governor is not this: it only holds the usual 1200. The rest goes through the clock's own registers.
- **Put it back** when you quit, when you crash and at a power off. **Set it again after a sleep**, or the game may wake up at 400 MHz.
  The code above does all of it, as long as you leave with `mi_stop()` or call `miyoo_clock_restore()`.
- Let people turn it off: `MIYOO_CPUCLOCK=0` in `launch.sh`. It costs battery, and not every machine is the same.
- Make the game run well enough at 1200 first if you can. Only the processor gets faster, not the memory.
- In the lab, say `--speed --mhz 1800`. `real run` tells you when a port does this.

### Two cores without waiting for each other

- **Think on one, draw on the other.** CrossCode puts every drawing order in a queue and the second core paints it, at most one
  picture behind. Sonic draws a picture while the game works out the next.
- **Show each picture one refresh later than you could.** Sonic waited for its own drawing on the beat, and the other core stood
  idle. One sixtieth of a second later, the same ride went from 25.3 to 29.7 pictures a second. [real]
- Skip what will never be seen: when a solid color covers the whole screen, CrossCode drops the orders still waiting below it.
- If two threads can wait for the same thing, wake both (`pthread_cond_broadcast`). Waking one froze the game, and only on the Miyoo. [real]

### Late pictures

- **Keep the game's own time by the clock**, not by the picture, or it runs too fast on one machine and too slow on another.
- When it is behind, leave pictures out and not game steps. Pikmin leaves out two in a row at most.
- An even 30 feels better than 25 to 50. Show pictures on a steady beat.

### Pictures and sound that hardly take memory

From CrossCode, which has far more of both than the Miyoo has memory:

- **Get them ready on the computer**, once: a picture of up to 256 colors as one byte a dot, sound as 4 bits a sample (ADPCM).
- **Map the files (`mmap`) and do not read them in.** Then the system drops what is not in use, and nothing needs unpacking.
- Large surfaces that have not been drawn on for a while can become one byte a dot too.
- `mallopt` with small thresholds gives freed memory back to the system at once. See `main.c` there.
- Leave out what is never used: other languages' texts, concept art, films.

### Games in a script language

- Ask the game for a size that enlarges well. CrossCode is told its window is 512x384: every 4 dots become 5, each the average of what it
  covers, so thin lines and letters stay even.
- Find the questions the game asks again and again for things that did not move, and keep the answer.
- Changing the interpreter pays: remember where each property was found last, and do not copy the source for every function.

### Games that expect a computer

- **OpenGL:** put a library of your own ahead of the system's with `LD_PRELOAD`, with only the calls the game makes, drawn by the processor. Pikmin
  runs this way, with its world at 35 to 50% of the full size. [real]
- Libraries the program names but never really uses can be empty files with the right name.
- **Not enough memory:** a swap file on the card keeps a game alive, slowly. Onion made one of 128 MB on our card
  (`free` shows it). Pikmin adds its own while it runs and lets go of it on the way out.

### Change it, and know that nothing broke

- Play the same script with the old and the new build on a steady clock and compare every picture: CrossCode's memory savings had to give
  the very same dots.
- Let the port write a line every 5 seconds: pictures a second, ms of thinking, of drawing and of showing, and free memory. Then one play
  on a real Miyoo tells you where to look.
- Start each comparison without saves (`real run --fresh`), and look at the pictures: both must be in the same place.

## 6. Traps

Each of these cost somebody an evening.

**Screen**
- The picture comes out upside down: turn it by 180 degrees yourself.
- Leave the screen black and on its first page when you quit, or the next program starts on the wrong one.

**Time**
- Every sleep takes at least 10 ms. Sleep only if there are more than 12 ms left, then `sched_yield()` until it is time.
- After the Miyoo sleeps and wakes, the processor may stay at a slow setting. Notice the gap in time and set it again. [real]
- A raised clock is lost in a sleep and stays after a crash, unless you see to both: see [above](#a-faster-processor).

**Sound**
- Silent game: it needs `libpadsp.so` preloaded while `audioserver` runs, `SDL_AUDIODRIVER=dsp`, and a program that is *not*
  linked statically. The kit's `launch.sh` does this.
- The program hangs when it quits: the sound thread. Close the sound first, or leave with `_exit`.

**Saving**
- Write a new file next to the old one, `fsync`, then `rename`. A battery that dies in between then costs nothing.
- At a power off you get SIGTERM and roughly 1.4 seconds. Only set a flag in the handler and save from the main loop.
- Save when POWER is pressed too: some people let it sleep until the battery is empty.

**Code**
- `GLIBC_2.xx not found`: built on a system that is too new. Miyoo Lab tells you before you copy it.
- Unaligned reads through a wrong pointer type crash with NEON or doubles. Use `memcpy`.
- Do not load everything at once: 128 MB is soon gone, and swap on the card is slow. Read big files as you need them.
- Slow start? Write into the log how long each step took. A JavaScript game of ours still stalled for 6 and 11 seconds while it
  loaded, with its code compiled beforehand. Show a loading screen first. [real]

**Menu**
- `App/<Name>/` needs `config.json`, `launch.sh` and `icon.png`. Names without spaces or odd letters.
- To show up under Ports as well, add `Roms/PORTS/Shortcuts/<Name>.port`. If it does not appear, delete the
  `Shortcuts_cache6.db` file there; the menu makes it again. [real]

      #!/bin/sh
      GameName="My Game"
      GameDir="../../../App/MyGame"
      GameDataFile="launch.sh"
      exec sh /mnt/SDCARD/App/MyGame/launch.sh

## 7. The order that works

1. **Get it running on your computer first**, with the old screen and sound code pulled out into one file.
2. **Swap that file** for `mi_pixels()`, `mi_held` and `mi_play()`. Everything Miyoo is then in one place.
3. **Build it with `kit/build.sh`** and run it in Miyoo Lab. Look at the pictures before anything else.
4. **Script a real play session** with a `shot` at each interesting place. Run it after every change.
5. **Look at `--speed`** and find the slow part. Usually it is drawing too many dots, or too many at once from far-apart memory.
   Then go through [the tricks](#5-tricks-that-made-the-difference), the first three first.
6. **Try it on a real Miyoo**, with a log file. Read the log, not your memory of how it felt.
7. Play for half an hour. Sleep it, wake it, pull the power, start it again.

Buttons a game needs that the Miyoo lacks: put a stick on the D-pad (full tilt, and half tilt while L2 is held), the camera on
L1 and R1, and rarely used things on SELECT plus a button. Print those on the first screen.

A thumb leaving a slanted direction lifts one way a moment before the other, and the player turns. Sonic holds the slant for 70 ms. A
mouse game can have the D-pad move the pointer, faster while L2 is held. A second stick: CrossCode aims with the D-pad while R1 is held.

## 8. Sources

The Mini Plus numbers are in [`speedtest/results`](../speedtest/results). Things marked [read] come from
[miyoo64](https://github.com/mr-finster/miyoo64), [steward-fu's](https://steward-fu.github.io/website/) work and the
[Onion](https://github.com/OnionUI/Onion) project, who found out most of this before anybody else.
