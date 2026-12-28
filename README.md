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
| `repeat 5` ... `end` | again and again |
| `poweroff` | what the system does when it shuts down: the port has 5 seconds to save and quit |

Buttons: UP DOWN LEFT RIGHT A B X Y L1 R1 L2 R2 SELECT START MENU POWER. `#` starts a comment.

## What it finds

- Crashes, and ports that quit or never show a picture
- Programs for another processor, or built for a newer C library than the Miyoo's 2.28
- Libraries that are not there
- A picture that is upside down (the Mini's panel is; a port has to turn its picture, unless `--no-rotate`)
- Layout mistakes on the 752x560 screens, for a port with a `full_resolution` file
- Saving at a power off

## What it cannot tell

- **Speed.** qemu is slower than a Miyoo at some things and faster at others. Frame rates here mean nothing.
- How the panel and the speaker look and sound, battery, sleep, heat, overclocking
- Memory: a Miyoo has 128 MB, and the lab does not hold a port to that
- The system around the port: Onion's menus, its game switcher
- Ports on SDL 2, or on the Miyoo's own graphics and sound libraries (`libmi_*`). SDL 1.2 and `/dev/fb0` work.

A port that passes here still needs a try on a real one before a release.

## How it works

- `src/sdl_video.c`, `src/sdl_audio.c`: drivers for SDL 1.2, which the image builds from source
- `src/lab.c`: loaded into the ARM program. Runs the script, takes the pictures, stands in for `/dev/fb0` and
  `/dev/input/event0`
- `src/execarm.c`: loaded into the container's shell, so that starting an ARM program starts it in qemu
- `src/inside.py`: sets up the device's files and checks the programs
- `tests/run.py`: the lab's own tests, with a small ARM program

A new device is a file in `devices/`.
