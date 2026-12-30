# Miyoo Lab

Test your Miyoo Mini game on your computer. No Miyoo needed.

<p align="center">
  <img src="docs/mini-plus.png" width="250" alt="A game on the Miyoo Mini Plus, with X lit up">
  <img src="docs/mini-v4.png" width="211" alt="The same game on the Miyoo Mini V4">
  <img src="docs/mini-flip.png" width="216" alt="The same game on the Miyoo Mini Flip">
</p>

Miyoo Lab runs your game on a pretend Miyoo, presses the buttons for you, takes pictures, and tells you if it crashed.

## Get it going

You need [Docker](https://www.docker.com/products/docker-desktop/) running, [Python 3](https://www.python.org/downloads/)
and [Git](https://git-scm.com/downloads). Tested on a Mac.

**1. Get it** (the build takes a few minutes, once)

```
git clone https://github.com/tbui0801/miyoo-lab.git
cd miyoo-lab
./miyoo-lab build
```

**2. Run your game**

```
./miyoo-lab run MyGame.zip
```

Use the same zip or folder you would put on the SD card. Your files are never changed.

**3. Look in `lab-out/mini-plus/`** for the pictures, the sound and a report.

## Press some buttons

Write the steps in a file, such as `play.txt`:

```
wait 2s
tap START
wait 1s
press A
wait 200ms
shot jump
release A
```

Then run it, here on all four Miyoos:

```
./miyoo-lab run MyGame.zip --script play.txt --device all
```

Buttons that are held during a `shot` light up in the picture.

## What it can and can't tell you

| It can | It can't |
|---|---|
| Catch crashes and games that won't start | Tell you the exact speed |
| Show the screen on each Miyoo, and the memory used | Show what happens when memory runs out |
| Record the sound | Run Onion's menus |
| Guess how fast it runs (`--speed`) | Run SDL 2 games |

Try your game on a real Miyoo before you share it. The lab can do that too:

## Run it on your own Miyoo

For a Miyoo with wifi and [Onion](https://github.com/OnionUI/Onion), such as the Mini Plus.

**1. On the Miyoo:** join the same wifi as your computer, then turn on **SSH** in Apps > Tweaks > Network. The IP address is
shown there too.

**2. On your computer** (use your Miyoo's address; it is remembered)

```
./miyoo-lab real setup --host 192.168.1.42
```

**3. On the Miyoo:** open Apps > **Miyoo Lab** and leave it there. Plug in the charger.

**4. Run your game**, with the same scripts as before:

```
./miyoo-lab real run MyGame.zip --script play.txt
```

It plays on the Miyoo's screen while you watch. You get the pictures, the log, crashes, the memory it needed and its **real
speed**. Your installed games and their saves are not touched. Turn SSH off when you are done.

[More about real runs](docs/DETAILS.md#on-a-real-miyoo)

## Make or port a game

<p align="center">
  <img src="docs/starter-2d.png" width="300" alt="Fox Run, a small platform game">
  <img src="docs/starter-3d.png" width="300" alt="Coin Island, a small 3D game">
</p>

Two small games to start from, with a ready-made 2D and 3D engine:

```
cp -R starters/game3d MyGame
./kit/build.sh MyGame
./miyoo-lab run MyGame/build
```

- [The kit](kit/README.md): screen, buttons, sound, saves, 2D and 3D
- [The porting guide](docs/PORTING.md): which engine to use, what the Miyoo can do, tricks from real ports (sharp text,
  a faster clock, saving memory), and the traps

**Works with:** Mini, Mini V4, Mini Plus and Mini Flip.

Want every command, or how it works? See [the details](docs/DETAILS.md).

## License

[MIT](LICENSE). Unofficial, and not affiliated with Miyoo. No games are included. The pictures show Baba Is You by Arvi
Teikari, running in [baba-is-miyoo](https://github.com/tbui0801/baba-is-miyoo); the license doesn't cover its art.
