# Details

The short version is in the [README](../README.md).

## Running a port

The port can be a release zip, a folder with the card's layout, or the app's folder. It works on a copy, so the port is
never changed. Results go to `lab-out/<device>/`: the pictures (also as
`<name>-front.png`, see below), `log.txt`, `sound.wav` and `report.json`. The command
fails if a run has a problem, so it can be used in a build script.

`--keep` keeps the app's folder as the run left it (saves, logs). `--time` is how long a run may take. `--app` picks one
of several apps. `--env NAME=VALUE` sets a variable.

## Scripts

One step a line. The clock starts at the port's first picture.

| Step | What |
|---|---|
| `wait 2s`, `wait 500ms`, `wait 30f` | waits a time, or a number of pictures |
| `tap A`, `tap L2+RIGHT 300ms` | presses and lets go |
| `hold RIGHT 2s` | the same, with a time |
| `press A`, `release A` | one half of it |
| `shot name` | a picture |
| `section battle` | from here on, `--count` counts under this name |
| `repeat 5` ... `end` | again and again |
| `poweroff` | what the system does when it shuts down: the port has 5 seconds to save and quit |

Buttons: UP DOWN LEFT RIGHT A B X Y L1 R1 L2 R2 SELECT START MENU POWER. `#` starts a comment.

## The whole console

Each `shot` makes two pictures: `name.png`, just the screen, and `name-front.png`, the front of the console with the
screen in it (the Mini Flip is shown open and flat). Buttons that are held during the shot light up, so to show one:

    press A
    wait 200ms
    shot jump
    release A

L1, L2, R1, R2 and POWER are not on the front; they stick out at the top while held. `--no-front` leaves these pictures out.
For a PNG you already have: `./miyoo-lab front picture.png --device mini-flip --held A+RIGHT`

In `name-front.png` a 640x480 picture is stretched over a 752x560 screen. `name.png` is always what the port drew. The
drawings are measured from photos, so they are close, not exact.

## Did a change make it heavier?

    ./miyoo-lab run old.zip --script play.txt --count --out lab-out/old
    ./miyoo-lab run new.zip --script play.txt --count --out lab-out/new
    ./miyoo-lab compare lab-out/old/mini-plus/report.json lab-out/new/mini-plus/report.json --limit 10

`--count` counts the ARM instructions the port runs for each picture, by `section` of the script, without the lab's own
work. `compare` shows the change, and with `--limit` fails if a section got heavier by more than that percentage.

- `average` and `heavy` (19 of 20 pictures take less) add up all threads. `busiest thread` matters too: a Mini has two cores.
- The same build twice differs by up to about 5% (StarCraft 64, also on a busy computer), so 10 is a sensible limit.
- A port that skips pictures when it is late does more work for each one it shows. Compare runs made on the same computer.
- This is work, not time. For a time, see the next part.
- It needs SDL, or a port that pans `/dev/fb0` for each picture.

## How fast will it be?

    ./miyoo-lab run MyGame.zip --script play.txt --speed

`--speed` guesses how many milliseconds each picture takes on a Mini Plus, by `section` of the script. 16.7 is 60 pictures a
second, 33 is 30. `heavy` is the one to look at; `worst` shows a stall.

It follows every instruction through a model of the Mini's processor: which instructions can go together, how long results take,
the caches, slow memory, wrongly guessed branches. The model was fitted to small checks timed on a real Mini Plus
([speedtest/](../speedtest)). Then it had to guess four game-like ones:

| ns each | Real Mini Plus | Guess |
|---|---|---|
| Sorting, a number | 423 | 363 |
| Blending, a dot | 25.6 | 19.7 |
| A small interpreter, a step | 27.1 | 31.0 |
| 3D points | 45.2 | 45.5 |

One whole game, a big one in JavaScript, was guessed at 17 ms a picture in its opening scene. The log of a real Mini Plus showed 9 to
25 ms of game logic, plus drawing, but in other scenes, so that is only a rough agreement. **Loading is guessed far too short**: its
longest stall was 3 seconds in the guess and 11 on the Miyoo.

What it leaves out: reading the card, the system's own work (SDL 1.2's copying to the screen, sound), waiting for the other
thread, heat. `python3 tests/speed.py` shows all the checks.

## What it finds

- Crashes, and ports that quit or never show a picture
- Programs for another processor, or built for a newer C library than the Miyoo's 2.28
- Libraries that are not there
- A picture that is upside down (the Mini's panel is; a port has to turn its picture, unless `--no-rotate`)
- Layout mistakes on the 752x560 screens, for a port with a `full_resolution` file
- Saving at a power off

## What it cannot tell

- **The exact frame rate.** `--speed` is a guess, and only for the Mini Plus.
- How the panel and the speaker look and sound, battery, sleep, heat, overclocking
- Memory: a Miyoo has 128 MB, and the lab does not hold a port to that
- The system around the port: Onion's menus, its game switcher
- Ports on SDL 2, or on the Miyoo's own graphics and sound libraries (`libmi_*`). SDL 1.2 and `/dev/fb0` work.

A port that passes here still needs a try on a real one before a release.

## How it works

The container holds the Miyoo's C library version, screen size and device files. The port's own `launch.sh` starts its real
32-bit ARM program in qemu. There are no ROMs and no Miyoo or Onion files in this repository.

- `src/sdl_video.c`, `src/sdl_audio.c`: drivers for SDL 1.2, which the image builds from source
- `src/lab.c`: loaded into the ARM program. Runs the script, takes the pictures, stands in for `/dev/fb0` and
  `/dev/input/event0`
- `src/count.c`, `src/speed.h`: a qemu plugin, the instruction counter and the model of the processor
- `speedtest/`: the program that timed a real Mini Plus, and its results
- `kit/`, `starters/`: for making games, see [the porting guide](PORTING.md)
- `src/execarm.c`: loaded into the container's shell, so that starting an ARM program starts it in qemu
- `src/inside.py`: sets up the device's files and checks the programs
- `front.py`: draws the console (no photo in it)
- `tests/run.py`: the lab's own tests, with a small ARM program

A new device is a file in `devices/`.

## Tests

    python3 tests/run.py
    python3 tests/speed.py
