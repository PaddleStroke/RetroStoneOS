RETROSTONE - your games, BIOS files and saves
=============================================

This drive is the data partition of the RetroStone2 SD card. You can copy
files here from any computer (Windows, macOS, Linux) while the card is in
a card reader, then put the card back in the console.

Where things go
---------------

  roms\<system>\     your games, one folder per system:
      nes  fds  snes  n64  gb  gbc  gba  pokemini
      sg1000  mastersystem  megadrive  segacd  sega32x  pico  gamegear
      psx  pcengine  pcenginecd  supergrafx  ngp  ngpc
      wonderswan  wonderswancolor  atari2600  atari5200  atari7800
      atarilynx  coleco  atari800  msx  c64  amiga  zxspectrum
      amstradcpc  dos  scummvm
      pico8  doom  cavestory  neocd
      arcade   (MAME 2003-Plus = MAME 0.78 romsets, .zip)
      fbneo    (FinalBurn Neo romsets, .zip)
      neogeo   (FinalBurn Neo romsets + neogeo.zip)
      movies   (films and videos: H.264 up to 1080p plays best)
    Sub-folders are fine (for example one folder per multi-disc game).
    Zipped cartridge games (.zip) work. Disc games: .cue + .bin, .chd, .pbp,
    .m3u for multi-disc.
    The console finds new games by itself when it starts. If a list ever
    looks out of date: Settings > Game lists > Refresh game lists.

  bios\              BIOS files, for example:
      scph5501.bin (PlayStation, optional)    gba_bios.bin (optional)
      disksys.rom (Famicom Disk System)       bios_CD_U.bin / _E / _J (Mega-CD)
    Arcade BIOS zips (neogeo.zip...) go next to the games, not here.

  saves\<system>\    in-game saves (.srm), written by the console
  states\<system>\   save states, written by the console
  screenshots\       screenshots
  themes\            extra themes
  rsos\              console settings (settings.ini, wpa_supplicant.conf)

Folder names from RetroPie and other handhelds are recognised when you
import from a USB stick (genesis -> megadrive, sfc -> snes, mame -> arcade,
wswan -> wonderswan, ...). On this card the common RetroPie names work too
(genesis, sfc, mame...), but the names above are best.

Other ways to add games
-----------------------

  * USB stick: plug it into one of the console's USB ports and choose
    "Import from USB". The stick is only read, never written.
  * Network: turn WiFi or Ethernet on, open "Transfer over network" and
    type the address shown on screen into a browser on your phone or PC.

Controls
--------

  In a game, hold Select and press:
      Start   leave the game            X       in-game menu
      R / L   save / load a state       B       reset the game
  Keyboard, for the menus: arrows move, Enter = A (open), Esc or
  Backspace = B (back), Tab = Select, Space = Start, Page Up / Page Down
  = L / R. A keyboard does not play games (use a gamepad), but in a game
  Esc opens the in-game menu (Resume, Exit...) and Tab + Space leaves
  the game.

Please note
-----------

  * Never connect the console to a PC with a USB A-to-A cable: its USB-A
    ports are hosts that always supply 5 V, and its micro-USB port is for
    power only. Use the SD card, a USB stick or the network instead.
  * If Windows offers to format another drive of this card, say NO: that
    is the console's system partition (Windows cannot read it).
  * Eject the card safely before removing it from the PC.
  * No games or BIOS files are included. Only use files you are allowed to.
