# Graphics driver patches

Patches for Mesa 26.0.1 (the version of Buildroot 2026.02.3) in
`buildroot-external/board/retrostone2/patches/mesa3d/`, applied by Buildroot through `BR2_GLOBAL_PATCH_DIR` (`patch -p1`,
in file-name order). They touch lima, the driver of the Mali-400, and the texture tiles that it shares with the newer
Mali driver. Nothing in the kernel.

| # | Patch | Status |
|---|---|---|
| 0001 | `lima: share one buffer for the vertex output of a job` | Tested on hardware (RetroStone2 Pro) |
| 0002 | `panfrost/shared: store whole tiles of 16 and 32 bit pixels with NEON` | On a PC only; TODO(hw) |

On the RetroStone2 the N64 emulators are what draws with OpenGL ES. All other emulators draw with the processor and do
not load this driver.

## 0001: one buffer for the vertex output of many draws

**What was slow.** The Mali-400 works in two steps: the vertex processor (GP) writes positions, colours and texture
coordinates into a buffer, the pixel processors (PP) read them back. lima made such a buffer for *every draw call*:

```c
/* gp_output can be too large for the suballocator, so create a
 * separate bo for it. The bo cache should prevent performance hit.
 */
```

An N64 game draws in many small pieces, and then the cache does not prevent it. Each draw

- asks the kernel whether an old buffer is idle (`GEM_WAIT`; 60 to 200 of these calls per frame were counted),
- searches the job's list of buffers from the start, several times, and the list grows by one buffer per draw,
- adds one more buffer that the kernel has to look up and lock when the job is submitted.

All of it runs on the core that also runs the emulator. In a profile of four games (with a newer parallel_n64), the
driver took 19 to 41 % of the processor time, and system calls and the C library, mostly on its behalf, another 13 to
27 %.

**What the patch does.**

- `lima_job_alloc_gp_output()` hands the vertex output out in slices (aligned to 64 bytes) of 64 KB buffers. A draw that
  needs more gets a buffer of its own size, as before.
- A buffer belongs to one job and is never shared with the next. Otherwise the GP of the next job would have to wait
  until the PP is done with this one.
- `lima_job_add_bo()` first looks where the buffer was in the list the last time. This is only a hint: it is compared
  with the list, and the whole list is still searched if it does not match, because the kernel refuses a job that names
  a buffer twice.

Shaders, drawing commands and the kernel driver stay as they are. Mesa's main branch still had the old code on
2026-12-27. The patch has not been sent to Mesa.

**Result.** RetroStone2 Pro at 960 MHz, on its own screen, the parallel_n64 of this repository (`6e4c44c`, rice, automatic
frameskip), first 900 frames, average of two runs per driver (order: old, new, new, old). Speed in % of a real N64:

| Game | Speed before | Speed with the patch | Pictures/s before | with the patch |
|---|---|---|---|---|
| Star Fox 64 | 69.8 | **94.5** | 40.5 | 56.5 |
| GoldenEye 007 | 77.4 | **85.4** | 34.6 | 45.2 |
| Wave Race 64 | 67.0 | **73.0** | 38.8 | 41.3 |
| Perfect Dark | 79.0 | **82.5** | 39.8 | 43.3 |
| Banjo-Kazooie | 78.2 | **81.1** | 28.1 | 29.1 |
| F-Zero X | 69.1 | **71.3** | 29.0 | 37.1 |
| Mario Kart 64 | 80.7 | **82.2** | 47.7 | 48.5 |
| Kirby 64 | 88.7 | **89.5** | 51.7 | 50.5 |
| Ocarina of Time | 63.5 | **64.3** | 36.8 | 37.2 |
| Super Mario 64 | 73.2 | **73.3** | 36.1 | 39.8 |

Frameskip is automatic, so a gain shows as speed, as more pictures, or as both. *Super Mario 64* is not faster but shows
more pictures. *Kirby 64* showed slightly fewer (51.9 and 49.0 with the patch, 51.4 and 52.0 without).

**Control.** The unpatched driver, built and started in the same way as the patched one, gave the old speed again
(*Star Fox 64* with a newer parallel_n64: 71.6 and 68.5 %, the patched one in between 94.6 %). The gain comes from the
patch, not from the build.

**How it was checked.**

- *On a PC*, before it touched the console: a stand-in for the graphics chip that inspects every submitted job but
  draws nothing. The emulator with its three renderers and 55,052 random draws (points, lines, strips, fans, 1 to
  20,000 vertices, several framebuffers in turns, 2,600 draws in one picture). No access outside a buffer, no buffer
  missing from a list or listed twice, and the same contents of every job as with the old driver, apart from unused
  filler. Three drivers broken on purpose were all caught.
- *On the console, games*: every picture compared between the two drivers, without frameskip. 2,117 pictures
  of this repository's parallel_n64 (rice: *Star Fox 64*, *GoldenEye 007*, *Banjo-Kazooie*; glide64: *Super Mario 64*;
  gln64: *Star Fox 64*), 5,047 of a newer parallel_n64 (`2eb53a5`) and 673 of Mupen64Plus-Next. None differs.
- *On the console, random draws*: 24,452 draws in 128 pictures, and two threads with a context each: no difference.
- *Memory*: 247,545 draws in a minute, the program's memory did not grow and everything was given back at the end.
- The kernel log showed no error from the graphics chip in any of these runs.

The console ran a build of the KurdtNervanna fork (0.1.6 with changes of its own, same Linux and Mesa versions). Driver
and emulator were started from memory next to it.

**Not covered.** An image built from this repository with the patch in it, a TV on HDMI, and play for longer than a
minute at a time. TODO(hw): play a few N64 games for longer, also with glide64 and on HDMI.

**Other boards.** The RetroStone1 and the Orange Pi H3 boards have the same GPU and driver, and probably gain too. They
do not get the patch, because it was not tried on them: to try it, copy the `mesa3d` folder into the board's `patches`
folder.

**Undo.** Delete the patch and run `make O=~/rsos/output mesa3d-dirclean all`.

**A new Mesa version.** If the patch does not apply any more, look at `lima_update_varying()` in `lima_draw.c`,
where `gp_output` is allocated, and at `lima_job_add_bo()` in `lima_job.c`. Without the patch everything works as
before, only slower.

## 0002: textures in tiles

The Mali-400 reads textures in tiles of 16x16 pixels, whose pixels are stored in a zigzag order. Mesa wrote them one by one,
in an order that jumps about in the tile, into memory without a cache. For whole tiles of 16 and 32 bit pixels the patch
writes the tile from its start to its end, 16 bytes at a time. Everything else (reading, other formats, the parts of a
picture that do not fill a tile) is the old code.

**Result.** 3.1 times fewer instructions for a 64x64 texture (a count, not a time). It matters where a game loads many
textures; most N64 games load one to three per field, and there it does not show in the whole.

**How it was checked.** On a PC: 3,000 copies of random sizes and places in six formats give the same bytes as the old
code. TODO(hw): look at a few N64 games.
