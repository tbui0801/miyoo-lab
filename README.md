# miyoo-lab

Runs a Miyoo Mini port in a container, presses its buttons from a script, takes pictures, and says whether it crashed.
No Miyoo needed.

It starts the port's own `launch.sh` and its real 32-bit ARM program (in qemu), with the Miyoo's C library version, screen
size and device files. There are no ROMs and no Miyoo or Onion files in here.

| Device | Screen |
|---|---|
| `mini` | 640x480 |
| `mini-plus` | 640x480 |
| `mini-v4` | 752x560 |
| `mini-flip` | 752x560 |

## Use

Needs Docker and Python 3.

    ./miyoo-lab build                      # once, a few minutes
    ./miyoo-lab run MyPort.zip             # ten seconds on a Mini Plus, and a picture
    ./miyoo-lab run MyPort.zip --device all --script examples/starcraft64.txt --add "rom.z64:App/StarCraft64/rom.z64"

The port can be a release zip, a folder with the card's layout, or the app's folder. It works on a copy, so the port is
never changed. Results go to `lab-out/<device>/`: the pictures, `log.txt`, `sound.wav` and `report.json`. The command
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

## Did a change make it heavier?

    ./miyoo-lab run old.zip --script play.txt --count --out lab-out/old
    ./miyoo-lab run new.zip --script play.txt --count --out lab-out/new
    ./miyoo-lab compare lab-out/old/mini-plus/report.json lab-out/new/mini-plus/report.json --limit 10

`--count` counts the ARM instructions the port runs for each picture, by `section` of the script, without the lab's own
work. `compare` shows the change, and with `--limit` fails if a section got heavier by more than that percentage.

- `average` and `heavy` (19 of 20 pictures take less) add up all threads. `busiest thread` matters too: a Mini has two cores.
- The same build twice differs by up to about 5% (StarCraft 64, also on a busy computer), so 10 is a sensible limit.
- A port that skips pictures when it is late does more work for each one it shows. Compare runs made on the same computer.
- This is work, not time: a Miyoo also waits for its slow memory, which is not counted.
- It needs SDL, or a port that pans `/dev/fb0` for each picture.

## What it finds

- Crashes, and ports that quit or never show a picture
- Programs for another processor, or built for a newer C library than the Miyoo's 2.28
- Libraries that are not there
- A picture that is upside down (the Mini's panel is; a port has to turn its picture, unless `--no-rotate`)
- Layout mistakes on the 752x560 screens, for a port with a `full_resolution` file
- Saving at a power off

## What it cannot tell

- **Frame rate.** qemu is slower than a Miyoo at some things and faster at others. `--count` compares two builds; it does
  not say how fast either one runs.
- How the panel and the speaker look and sound, battery, sleep, heat, overclocking
- Memory: a Miyoo has 128 MB, and the lab does not hold a port to that
- The system around the port: Onion's menus, its game switcher
- Ports on SDL 2, or on the Miyoo's own graphics and sound libraries (`libmi_*`). SDL 1.2 and `/dev/fb0` work.

A port that passes here still needs a try on a real one before a release.

## How it works

- `src/sdl_video.c`, `src/sdl_audio.c`: drivers for SDL 1.2, which the image builds from source
- `src/lab.c`: loaded into the ARM program. Runs the script, takes the pictures, stands in for `/dev/fb0` and
  `/dev/input/event0`
- `src/count.c`: a qemu plugin, the instruction counter
- `src/execarm.c`: loaded into the container's shell, so that starting an ARM program starts it in qemu
- `src/inside.py`: sets up the device's files and checks the programs
- `tests/run.py`: the lab's own tests, with a small ARM program

A new device is a file in `devices/`.
