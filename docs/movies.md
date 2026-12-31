# Movies

Films and videos in the menu, in a section of their own right after Ports. They
play on the console's screen or on a TV, with sound, subtitles and several
languages, and go on where you stopped.

## Adding films

Put the files in `roms/movies`, next to the game folders: on the SD card, on the
RetroStone2 Pro's internal storage or on its M.2 drive. Sub-folders are fine
(one per series, for example). If the card has no `movies` folder yet, create
it. *Import from USB* and *Transfer over network* know the folder too, and take
`videos`, `video` and `films` on a USB stick for it.

The section shows up as soon as there is a video in the folder.

File types: `.mp4 .m4v .mkv .webm .avi .divx .mov .mpg .mpeg .vob .ts .m2ts
.mts .wmv .flv .ogv .3gp`.

Subtitles inside the file work, and so does a `.srt` file with the film's name
next to it (`My Film.mkv`, `My Film.srt`).

The SD card, the internal storage and the M.2 drive use exFAT: files over 4 GB
are no problem.

## Posters and descriptions

The list looks like the games' lists: the poster, year, genre, length, director,
rating and description of the film are shown beside it (what fits depends on
the theme). They come from Wikipedia, free and without an account:

- Press Select on any video, then *Get all posters and descriptions*. Only the
  videos without them are looked up. It takes about a minute for 15 films,
  because Wikipedia limits how fast a program may ask.
- Wrong film, or none found? Press Select on it, then *Poster and description*:
  pick the right one from the list, search for another name, or use a picture
  of your own.

A film is found by its file name. `Heat (1995).mkv` is best: the title, and the
year when several films have the same title. Names like
`The.Matrix.1999.1080p.BluRay.mkv` work too, and `Breaking Bad S01E02.mkv` gets
the poster of the series. Home videos stay as they are.

What is sent to Wikipedia is the title and the year in the file name, nothing
else: not the file name itself, and nothing about you or the console.

The poster and the details are saved next to the films, in
`roms/movies/media/covers`: `<file name>.jpg` and `<file name>.nfo` (the same
layout as Kodi's, so it can be edited on a PC). They follow the film when it is
renamed in the menu. A `<file name>.png` of your own wins over the download.
The descriptions are from Wikipedia, under
[CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/); posters belong
to their owners.

## Buttons

| Button | |
|---|---|
| A, Start | pause, go on |
| Left / Right | 10 seconds back / forward (hold to go on) |
| Up / Down | 1 minute forward / back |
| X | next subtitles, or none |
| Y | next language |
| L / R | quieter / louder |
| L2 / R2 | previous / next chapter |
| Select | how far the film is |
| B | back to the menu |

Every controller works, Bluetooth ones too. The film's language and subtitles
follow the language of the menu at the start: a film spoken in that language
starts without subtitles.

Leaving a film keeps the place in it. The next time the menu asks whether to
resume there or start over. The place belongs to the file's name and size, so
it is kept when the film moves to another drive.

Plugging in a TV during a film moves it there, from the same place; unplugging
the TV brings it back to the console's screen.

## What plays

The RetroStone2's A20 has a video engine that decodes H.264, MPEG-2 and VP8
with 8-bit colour, up to 1920x1080. Everything else is decoded by the
processor, which only manages small pictures. The menu looks at each file
before it plays it:

| Video | |
|---|---|
| H.264, MPEG-2, VP8, 8-bit, up to 1080p at 30 frames a second or 720p at 60 | plays |
| the same, 1080p at 31 to 40 frames a second | plays, may stutter |
| H.265, VP9, VC-1, WMV, 10-bit H.264 | only small ones: about 854x480 (10-bit: 640x360) |
| MPEG-4 (DivX, Xvid) and older | up to 1280x720 at 25 |
| 4K, AV1, H.265 in HD | does not play: the menu says so |

A film that does not fit has to be converted on a PC. The console cannot do it:
its video engine only decodes, and the processor would need a day or more for
one 4K film.

### Converting with HandBrake

[`extras/handbrake/RetroStone2.json`](../extras/handbrake/RetroStone2.json) has
two presets for [HandBrake](https://handbrake.fr) (free, for Windows, macOS and
Linux):

- **RetroStone2 480p (its own screen)**: small files, for the console's screen;
- **RetroStone2 720p (for a TV)**: for HDMI.

In HandBrake: *Presets > Import from File*, choose `RetroStone2.json`, then pick
one of the two under *RetroStone2* in the list of presets. Both keep every
language and the subtitles, and turn HDR into normal colours.

## How it works

| Part | |
|---|---|
| `buildroot-external/package/rsos-video/rsos-video` | the player: starts mpv with the right options; `--probe` tells what a file is (ffprobe) |
| `frontend/src/video.c` | which videos fit, the saved place, the buttons as mpv commands |
| `frontend/src/update/covers_film.c` | posters and descriptions, part of `rsos-covers`: which film a file name means, the requests to Wikipedia and Wikidata, the `.nfo` files |
| `frontend/src/main.c` (`launch_video()`) | starts the player, keeps the buttons, follows HDMI |
| `buildroot-external/board/retrostone2/patches/ffmpeg` | FFmpeg uses the video engine (V4L2 request API; the same work as in LibreELEC), keeps its buffers over a jump in the film, takes less memory for small pictures and frees it when a decoder closes |
| `buildroot-external/board/retrostone2/patches/mpv` | mpv shows the film on the screen the menu uses, the console's own at 60 Hz |
| `buildroot-external/board/retrostone2/linux.fragment` | the video engine's driver (Cedrus), as modules: loaded at the first film |

The menu stays in charge while a film plays: it reads the controllers and sends
the player commands over `/run/rsos/video.sock`. So sleep, the battery warning
and the power button work as in a game. While a film is paused, the idle
power-off counts again.

Decoded pictures go from the video engine to a display plane without a copy.
The GPU only draws the text and the subtitles above them.

The video engine only sees the 96 MB of contiguous memory (CMA). A 1080p
picture takes 3 MB, and a film needs a dozen of them. FFmpeg's H.264 decoder
used to reserve a new set at every jump, while the old one was still shown:
after a few jumps there was no room, and the film went on in software. So the
second FFmpeg patch keeps the set, and mpv asks for fewer spare pictures
(`--hwdec-extra-frames=2`).

The place in a film is in `/data/rsos/movies/<id>/` (mpv's "watch later" file).
It is written on leaving, in a pause and before the console sleeps, and goes
when the film ends by itself or is started over.

Posters and descriptions are asked for in batches of 15 films: usually one request to
Wikipedia for the titles, one for the texts and one to Wikidata (genres,
directors, review scores), plus a search for each film that is not found by
its title. The program stays under 10 of these requests a minute, loads one
poster a second and waits as long as the server says when it is busy. The
length is taken from the article. When Wikidata does not answer, a film only
goes without its rating.

The section needs `BR2_PACKAGE_RSOS_VIDEO`. Without the player in the image,
the menu has no Movies section.

### Measured

On a RetroStone2 Pro, on its own screen (640x480 at 60 Hz), started from the
menu:

| Film | Decoder | Skipped pictures | Processor |
|---|---|---|---|
| H.264 High 1920x1080, 23.976 fps, 9 Mbit/s, AC-3 5.1 | video engine | 5 at the start, then 0 | 24 % |
| H.264 High 1280x720, 60 fps, AAC | video engine | 54 at the start, then 0 | 40 % |
| MPEG-4 (Xvid) 640x352, 25 fps, MP3 | software | 1 | 34 % |

The pictures skipped at the start come from drawing the first text: in the
60 fps film about 50 with the help text, 14 with subtitles only, 2 or 3 without
any text.

Ten jumps in two seconds in the 1080p film leave it on the video engine, with
29 MB of the 96 MB free. The video engine alone decodes 84 million pixels a second (1080p at
40 frames), the processor 20 million of H.264 and 53 million of MPEG-2: the
limits in `video_fits()` come from there.

### Tests

`make -C frontend check-video`: which files play, the saved place, the buttons
as the player gets them, the section in the menu, posters and descriptions from
the menu, and films from start to end in the real menu with a stand-in for the
player.

`make -C frontend check-update` has the tests of the film search
(`films_test.sh`), against a small stand-in for Wikipedia: no test uses the
real one.
