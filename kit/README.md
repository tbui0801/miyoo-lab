# The kit

Everything about the Miyoo Mini that a game should not have to know, in plain C. No libraries to install.

| | |
|---|---|
| [`miyoo.h`](miyoo.h) | the screen, sharp text over it, buttons, timing, sound, saves, both cores, a faster clock |
| [`draw2d.h`](draw2d.h) | sprites, tile maps, text |
| [`draw3d.h`](draw3d.h) | a small 3D engine: textures, light, fog, `.obj` models |

Each `.h` file explains its functions. You need Docker, as for the lab.

## Start a game

```
cp -R starters/game2d MyGame
./kit/build.sh MyGame
./miyoo-lab run MyGame/build --speed
```

To play it on a Miyoo, copy the folder in `MyGame/build/App` into `App` on the SD card.

- `title` holds the name in the menu; an `icon.png` beside it becomes the icon.
- Pictures: save PNGs in `assets/`, then `python3 tools/png2tga.py MyGame/assets/*.png`.
- Sounds: 16-bit `.wav` files.
- It leaves when MENU is held for a second. `log.txt`, beside the game, says how fast it ran and where it crashed.

## Two things worth knowing

- **Sharp text:** a game at 320x240 has letters nobody can read. Draw them with `d2_layer(mi_sharp(0, 40), 640, 480)`.
- **Too slow?** `mi_boost(0)` after `mi_start` raises the clock: 1800 MHz on a Mini Plus, 1500 on the others. It comes from
  [miyoo64](https://github.com/mr-finster/miyoo64) (`miyoo_clock.c`, MIT).

More in [the porting guide](../docs/PORTING.md#5-tricks-that-made-the-difference).

## The 3D engine, in short

- Aim for 320x240 and one to three thousand triangles in view.
- Textures have sides of 1, 2, 4 ... 256. See-through dots are left out, not blended.
- Fog is worked out at the corners of triangles, so cut big flat things such as a sea into squares.
- No shadows, no animated models and no collisions: move the parts, and check the ground, in your own code.
