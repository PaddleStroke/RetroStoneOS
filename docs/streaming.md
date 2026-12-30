# Steam streaming

Play the games of your PC on the RetroStone2: the PC runs them, the console shows the picture, plays the sound and sends
the buttons. It uses Steam's own Remote Play, as a Steam Deck does. **Nothing is installed on the PC but Steam.**

For the RetroStone2: the pictures are decoded by the A20's video engine. What has been tried on a real console and what has not is listed under
[Status](#status).

## Using it

1. On the PC: Steam is open and signed in, and Settings > Remote Play is on. PC and console are in the same network. A
   cable is better than Wi-Fi, for both.
2. On the console: **Steam** on the carousel, right after Ports and Movies. PCs with Steam appear by themselves.
3. The first time: press A on your PC. The console shows a code of four digits; Steam on the PC opens a window, type it
   there. This is needed once per PC.
4. Press A again: *PLAY* opens Steam's Big Picture, *PC DESKTOP* shows the PC's desktop, *FORGET* removes the PC from the
   list.

| Buttons | |
|---|---|
| Select + Start | back to the console's menu |
| Select + X | the Steam button |
| Select + Y | shows or hides the numbers (pictures per second, delays) |
| Select + stick | the right stick: the camera |
| Select + L, Select + R | the stick buttons L3 and R3 |
| Select, pressed shortly | the Xbox controller's Back (View) button |

The last three are for the console's own controls, which have one stick. The other buttons work while Select is held, so
L2 and R2 still aim and shoot while the stick turns the camera. A controller with two sticks needs none of this.

The list says *a game is running* when the PC is busy with a game. Starting a stream then takes over its screen: somebody
may be playing there.

When something is in the way, the console says what: the PC does not answer, nobody is signed in, the PC is locked, Remote
Play is off, a firewall...

Steam stays in Big Picture on the PC when you leave.

A game that needs all of the PC gets fewer pictures a second, here too. The console shows 640x480 (1280x720 on a TV): a
lower resolution in the game's own settings looks the same here and lets the PC breathe.

## Status

Tried on a RetroStone2 Pro (network cable) with a PC that has nothing but Steam:

| | |
|---|---|
| finding the PC, pairing with the code, starting from the menu, coming back to it | works |
| first picture | 1.2 to 1.4 s after the start |
| pictures, Big Picture at 640x400 (the PC's screen is 16:10) | 60 a second; of 1,409 received 1,401 shown, 0 lost |
| from the network to the screen | 22 ms on average (decoding 5, waiting for the screen 17) |
| network | 2.6 ms, 4.5 Mbit/s |
| sound | 36 to 39 ms buffered, no packet lost |
| buttons | the built-in ones arrive as an Xbox controller |
| processor | 75 % idle; 13 % of the memory |

Played by hand: Palworld, about five minutes in three streams, with the game at 2560x1600 on the PC. It played well. The
PC made 18 to 39 pictures a second (Steam's log: the game took 34 to 50 ms for each); from the
network to the screen they took 14 to 22 ms. 0 to 5 % of the pictures did not arrive, and there were 66 short gaps in the sound.

The third stream stopped: the game left the graphics chip so little time that Steam changed to its software encoder. The
video engine was then set up a second time, for which there was no memory. Fixed since: `picture.c` starts a new decoder
when the stream's description changes, and FFmpeg takes less memory and gives it back
(`buildroot-external/board/retrostone2/patches/ffmpeg`, 0003 and 0004). Tried on the console with recordings that change
the encoder and the size in the middle: at 640x400 at least 74 of the 96 MB for video stay free (before: 14), at 1280x720
at least 41, and no picture is refused. If the video engine does not start any more, the menu says so.

Not tried yet: the camera with Select in a game, a stream in which the real PC changes its encoder again, Wi-Fi, a TV
(HDMI, 1280x720), Bluetooth headphones, an Xbox or PlayStation controller, sleeping during a stream. They are written to
work.

## How it is made

| File | Task |
|---|---|
| `frontend/src/ui/steam_ui.c` | the menu's Steam section: the PCs, pairing, the start, the words for what goes wrong |
| `frontend/src/main.c` (`launch_stream()`) | hands screen, sound and buttons over, as for a native game, and takes them back |
| `buildroot-external/package/rsos-stream/rsos-steam` | what the menu starts: loads the video engine's driver, then `rsos-stream` |
| `frontend/src/stream/stream.c` | the program `rsos-stream`: screen, buttons, numbers |
| `frontend/src/stream/steam.c` | finds PCs with Steam, pairs, asks for a stream |
| `frontend/src/stream/picture.c` | the picture: H.264, decoded by the A20's video engine; a late picture is skipped, never queued |
| `frontend/src/stream/sound.c` | the sound: Opus or plain samples, to the speaker, HDMI or headphones |
| `frontend/src/stream/pads.c` | the console's controllers, as Xbox pads by position |
| `frontend/src/stream/one_stick.c` | the console's own controls: Select makes the stick the right one |
| `frontend/src/stream/why.h` | the exit status: why it ended |

The section is there when `/usr/bin/rsos-stream` and `/usr/bin/rsos-steam` are installed (package `rsos-stream`). While
the list is open, `rsos-stream watch FILE` keeps it up to date; it ends with the screen. A sleeping console freezes the
stream, and Steam lets go of it.

The key of the console and those of the PCs are in `rsos/stream` on the data partition, readable by the console only as far
as its file system allows (exFAT knows no owners): whoever has the card can stream from your PC. *FORGET* removes the
console's half; the PC's half is in Steam, Settings > Remote Play.

**The protocol** comes from [ihslib](https://github.com/kxn/ihslib) (LGPLv3), kxn's maintained continuation of
[mariotaku's ihslib](https://github.com/mariotaku/ihslib), at commit `b831ca1`. It is a shared library of its own
(`/usr/lib/libihslib.so`, package `ihslib`) that can be replaced. It contains the run-time part of
[protobuf-c](https://github.com/protobuf-c/protobuf-c) (BSD-2-Clause). Valve has not published this protocol: a Steam
update can break streaming until the library follows.

**What it needs from the rest**: the launcher of the native games, which hands over screen, sound and buttons
([native-games.md](native-games.md#what-builds-on-this)), and the video engine's kernel driver and FFmpeg patches, which
came with the movie player ([movies.md](movies.md)).

## On the command line

    rsos-stream find            which PCs run Steam
    rsos-stream pair PC         shows a code to type into Steam
    rsos-stream play PC         Big Picture ("desktop" or a game's number after it: that)

`modprobe sunxi-cedrus` first (`rsos-steam` does it). A screenshot of the console does not show the video engine's picture;
`--dump FILE` keeps what was received.

## Tests

`make check-stream` (in `check`): the one stick as two (`tests/test_stream.c`), then the menu's screens with
`tests/fake-rsos-stream.sh` in place of the program (the list, pairing, cancelling, a wrong code, forgetting; one search
at a time, which ends with the screen), then streams from start to end in the real menu, one of them breaking off.

## Ideas

* leave Big Picture on the PC when the stream ends;
* the PC's games as a list with covers, each one started directly.
