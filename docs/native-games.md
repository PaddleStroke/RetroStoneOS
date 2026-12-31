# Native games

A native game is a program built for the console itself (ARM, Linux), started without an emulator: an
open-source game engine, a source port, a homebrew game. The menu lists them in the one system **Ports**, with the
Doom and Cave Story games (folders `roms/native`, `roms/doom`, `roms/cavestory`, and `roms/ports` for any of them).
A game of the list starts as the system it belongs to: a `.sh` launch script as a native game (this page), a `.wad`
as Doom, an `.exe` as Cave Story (their libretro cores). Favorites and play statistics follow the games.

## On the SD card

**Only start scripts you trust.** A launch script and its game run as root, like everything on the console: they can
read and change every file on it, not only their own.

One launch script per game **directly in** `roms/native/`, with the game's own files in a folder next to it. Only
these scripts are listed. What is inside the folders belongs to the games, also other `.sh`, `.wad` or `.exe` files:

```
roms/native/
  My Game.sh            <- the entry in the menu ("My Game")
  mygame/
    mygame              <- the program (ARM, linked against this system's libraries)
    data files...
```

The script runs with `/bin/sh` in **its own folder** (the working directory), so it can use relative paths. It
should end with `exec` so the game is the process the menu watches (then its exit code is known too):

```sh
#!/bin/sh
cd mygame
exec ./mygame
```

A program that the exFAT partition does not mark executable can be started through the dynamic loader:
`exec /lib/ld-linux-armhf.so.3 ./mygame`.

A script without `exec` works too: when the game is asked to quit, the shell ends first and the game still has up to
8 s to save. When the script itself is done, whatever it left running is asked to end the same way.

## What the game gets

SDL2 (with the HDMI switching below) and `rsos-gamepad` are only in the **RetroStone2** image so far. The Ports list
and the launch are the same on every board, but on the others a game must bring its own SDL2, or use the display, the
sound and the pads directly.

* The display, the sound and the pads, as a libretro game does: the menu drops DRM master before the launch and
  takes it back afterwards. **SDL2** (RetroStone2) is installed with the KMS/DRM video driver (GLES2 on the Mali-400 through
  Mesa's lima) and ALSA; the menu sets `SDL_VIDEODRIVER=kmsdrm` and `SDL_AUDIODRIVER=alsa`.
* **HDMI**: like a libretro game, the game is on the TV or monitor while HDMI is plugged in (the built-in screen is off) and
  back on the built-in screen when it is unplugged, live. The SDL2 of the image does this (docs/display-design.md,
  9b): the game always renders 640x480 and the display engine scales it, so it must not assume another size. The sound
  follows: SDL's ALSA backend plays on the HDMI sound card while the game is on HDMI and on the speaker otherwise
  (a device the game chose itself, or `AUDIODEV`, is left alone). With Bluetooth headphones connected when the game
  starts, the menu sets `AUDIODEV=plug:bluealsa` and it plays to them (docs/bluetooth-audio.md).
* **Settings > Storage > Move games between drives** moves the ports whole: hidden folders, saves and all, or none of
  them when something cannot be moved.
* `HOME=/data/rsos/native-home` (the root file system is read-only), with `XDG_CONFIG_HOME` and
  `XDG_DATA_HOME` under it. A game that saves next to itself (its working directory) keeps its saves on the card.
* `RSOS_GAME_DIR` (the script's folder) and `RSOS_LANG` (the menu's language, e.g. `en`).
* Its output goes to `/run/rsos/game.log`, copied to `rsos/logs/` on the SD card at the next start.

The built-in controls are three input devices (the buttons, the shoulder buttons, the optional analog stick):
a game that reads only one SDL game controller would see only one of them, and SDL does not take the stick for a
joystick at all. **`rsos-gamepad`** (RetroStone2) merges them into one standard virtual
gamepad, "RetroStoneOS Gamepad" (uinput): the buttons by position (bottom = SDL "a", left = "x"), L1/R1 the
shoulders, L2/R2 the triggers, the optional C/Z the stick clicks, the D-pad as hat 0, the stick as the left stick
(centred while it is not fitted, as in the menu). A launch script for an SDL game starts it and gives SDL its
mapping:

```sh
SDL_GAMECONTROLLERCONFIG="$(/usr/bin/rsos-gamepad --print-mapping)"
export SDL_GAMECONTROLLERCONFIG
export SDL_GAMECONTROLLER_IGNORE_DEVICES=0x0001/0x0001   # the raw button devices
/usr/bin/rsos-gamepad &
```

It runs in the game's process group, so the menu stops it with the game. A game can also read the devices
itself from `/dev/input` (their names start with "RetroStone2").

## What the menu does around it

* **Select + Start** held for one second quits the game (SIGTERM to its process group; still held
  4 s later: SIGKILL). A native game has no in-game menu of ours.
* **Sleep** (power key): the game is frozen (SIGSTOP) and the backlight goes off; waking continues it.
* **Power-off**: the game gets SIGTERM, then SIGKILL after 8 s. There is no save state: the game must save on
  its own.
* The **idle power-off** waits while a native game runs (it could not resume it).
* An exit code other than 0 (and other than a stop by Select+Start or the menu) shows "The game ended with an
  error".

`make check-frontend` (steps 2a-2c) covers the launch, the environment, the error message and the process group,
`make check-host` what a script leaves running.

## What builds on this

*Movies* and *Steam* are sections of their own on the carousel, but they run on the same base:

| Part | What it adds for the others | What it needs |
|---|---|---|
| Ports, native games | `host_launch_native()` (`frontend/src/host/launch.c`): a program outside the menu gets the screen, the sound and the controllers, and the menu takes them back; sleep, power-off, HDMI and Bluetooth headphones are handled there | nothing of the others |
| Game covers | the picture search, `rsos-covers` with a cache and *Choose cover* | nothing of the others |
| Movies ([movies.md](movies.md)) | the A20's video engine: the kernel driver (Cedrus), FFmpeg's V4L2 request decoding, mpv | the launcher, for the player; the picture search, for the posters |
| Steam ([streaming.md](streaming.md)) | | the launcher, for the stream; the video engine, for its pictures |

So the order is fixed: Ports and covers, then Movies, then Steam. Each one can be left out together with those that build
on it. Movies and Steam only show when their programs are installed (packages `rsos-video` and `rsos-stream`, chosen for
the RetroStone2 only).
