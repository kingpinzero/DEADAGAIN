# Pray for Death: Dead Again

<p align="center"><img src="docs/logo.png" alt="Pray for Death: Dead Again" width="760"></p>

<p align="center"><i>A native remaster of the 1996 DOS fighting game, made by static recompilation.</i></p>

<p align="center"><img src="docs/screenshot.jpg" alt="A fight, with the artwork and move panels at the sides" width="900"></p>

**Pray for Death: Dead Again** runs **Pray for Death** (Lightshock Software /
Virgin Interactive, 1996) natively on Windows and Linux. No DOSBox and no CPU
emulator: every function of the original `PRAY.EXE` is translated to C and
compiled for your machine.

**Nothing of the game is in this repository or in the releases.** You need your
own copy: the original CD, or the version sold today by GOG and Steam.

<p align="center"><a href="https://www.paypal.com/donate?business=9AU7V4X7P2UEN&no_recurring=0&currency_code=EUR&item_name=To+support+more+projects+and+development+costs.+Anything+helps%2C+even+a+coffee%21+Thanks+from+the+bottom+of+my+heart%21"><img src="https://www.paypalobjects.com/en_US/IT/i/btn/btn_donateCC_LG.gif" alt="Donate with PayPal"></a><br>
<i>Enjoying it? Support the development of this and future projects with a donation, even just a coffee ☕ Thank you from the bottom of my heart ❤️</i></p>

## Features

* Native, smooth and sharp at any window size: integer or stretched 4:3, CRT filter
  (scanlines, curvature, phosphor mask, glow), pixel-art smoothing.
* Artwork and **move panels** at the sides of the screen, following the fighter
  you pick or play (with each move's input).
* **Gamepads** (any SDL controller): rebindable, one-button special moves, vibration.
* CD music and sound effects, through a native mixer.
* The game's **own cheats**, some never documented, in a menu: infinite health,
  continues, speed, underwater mode, the handheld console mode, Pong in the pause,
  Pain and Death unlocked.
* Texts in the five **official languages** of the CD (English, Italian, French,
  German, Spanish), plus the project's Italian translation; the official **1.1
  patch** applied by the setup.
* An in-game settings menu (F1) in the style of the game.

<p align="center"><img src="docs/menu.jpg" alt="The F1 settings menu" width="640">&nbsp;<img src="docs/setup.png" alt="The setup" width="420"></p>

## Install (players)

1. Download the release for your system (`DeadAgain-win64.zip` or
   `DeadAgain-linux64.tar.gz`) and unpack it.
2. Run **DeadAgain-Setup**. Point it to your copy of the game: a CD image (ISO,
   BIN/CUE, MDF/MDS) or the folder of an installed game (GOG, Steam, the
   original install, with its CD image). You can also drag it onto the window.
3. Pick the folder, the language and, if you have it, the official patch
   `P4DEATH1.ZIP`; then **Install** and **Play**.

The setup copies the game from your copy and translates your `PRAY.EXE` into C
(a few seconds). The game, `DeadAgain`, holds only this project's runtime: at
every start it compiles the translated game in memory with TinyCC (well under a
second). Both PRAY.EXE 1.0 and 1.1 work. To uninstall, delete the game folder.
### Linux

The package runs on any recent x86-64 distribution with SDL2:

```sh
# Debian / Ubuntu / Mint
sudo apt install libsdl2-2.0-0 zenity
# Fedora
sudo dnf install SDL2 zenity
# Arch
sudo pacman -S sdl2 zenity

tar xzf DeadAgain-linux64.tar.gz
cd DeadAgain-linux64
./DeadAgain-Setup
```

`zenity` (or `kdialog` on KDE) gives the setup its file pickers; without them,
drag the CD image or the game folder onto the setup window. The setup adds
*Pray for Death Dead Again* to your applications menu; the game is the
`DeadAgain` file in the folder you chose.

### The official 1.1 patch (optional)

In 1997 the developers released a 1.1 patch, `P4DEATH1.ZIP`. It updates
`PRAY.EXE` and corrects the English texts (grammar, names, credits). It can be
downloaded for example from
[patches-scrolls.de](https://www.patches-scrolls.de/patch/3209/7/29335).

* **GOG and Steam** already sell version 1.1: the setup recognises it and
  there is nothing to do.
* **Original CD (1.0)**: give the setup `P4DEATH1.ZIP` and it applies the patch
  while installing. Without it the game runs as 1.0, which works just as well.
* Its corrected texts are English only: with another language the setup updates
  the program and keeps the official translation of the texts. In the game,
  F1 > System > "Official 1.1 patch texts" turns them on or off.

## Building from source

* Your copy of the game (see above).
* Python 3 with `capstone` (`pip install capstone`), CMake ≥ 3.16, a C compiler
  (GCC/Clang/MinGW), SDL2 development files.
* For the release build (`-DPFD_JIT=ON`: DeadAgain and DeadAgain-Setup, no
  PRAY.EXE needed): a TinyCC build (`TCC_DIR`, `TCC_LIBTCC1`, on Windows
  `TCC_WIN32_LIB`) and capstone 5.0 as a C library (`CAPSTONE_INCLUDE`,
  `CAPSTONE_LIB`). The C recompiler (`tools/recomp`) gives byte-identical output
  to the Python one (`tools/recomp/check.sh`).

The developer build below compiles the game into one executable:

```sh
pip install capstone
cmake -B build -DPRAY_EXE=/path/to/PRAY/PRAY.EXE -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Windows (MinGW, from Linux or MSYS2):

```sh
cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake-mingw64.cmake \
      -DSDL2_DIR=/path/to/SDL2-2.x.y/cmake -DPRAY_EXE=/path/to/PRAY.EXE -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j
```

Copy `SDL2.dll` next to `PrayForDeath.exe`.

## Running

Put `PrayForDeath.exe` (and `SDL2.dll` on Windows) in the game folder — the one with
`PRAY.EXE` — or pass that folder as the first argument. The CD image is looked up as
`../cd/pray4death.cue` relative to the game folder (the layout of the common
DOSBox bundles); otherwise set `PFD_CUE=/path/to/image.cue`.

| Key | |
|---|---|
| F1 | settings menu (the game pauses): display, filters, widescreen, artwork and move panels, pads, volumes, game texts, restart |
| F2 | classic ↔ remastered picture (any time, also mid-fight) |
| F3 | next filter: sharp, smooth, scanlines, CRT |
| F4 | show the draw list (what the game drew this frame: fighters, HUD, foreground) |
| Alt+Enter | toggle fullscreen |
| Ctrl+F12 | screenshot (`screenshot.bmp`) |

Default fight keys (player 1): `T`/`G`/`F`/`H` move, `Q` `W` `A` `S` attacks.
Player 2: arrows, `I` `O` `K` `L`. They can be changed from the game's options menu.

Settings are saved in `pfd.ini` next to the executable.

Environment variables: `PFD_NOSOUND=1` disables sound effects, `PFD_NOGL=1` uses the
plain SDL renderer instead of OpenGL 3.3 (no filters), `PFD_CLASSIC=1`
starts with the classic picture, `PFD_TRACE=1` logs DOS/DPMI calls,
`PFD_HEADLESS=1` runs without a window, `PFD_DUMP_SPRITES=<folder>` captures sprites.

## How it works

```
PRAY.EXE ──tools/le.py──▶ memory image + relocations
         ──tools/analyze.py──▶ functions, basic blocks, switch tables
         ──tools/recomp.py + symbols/pray.sym──▶ build/gen/game_*.c
runtime/  ── CPU model, DOS / DOS/4GW / DPMI, VGA, PIT, keyboard, MSCDEX, ISO9660, SDL2
```

* **Analysis.** The LE executable's fixup table tells exactly which values are
  addresses, so code pointers, jump tables and data references are found without
  guessing. Discovery is recursive descent from the entry point, call targets and
  fixup-referenced code.
* **Translation.** Each x86 instruction becomes C operating on a register file
  (`EAX`, `AX`, `AL` …) and flat guest memory. Flags are computed lazily, and a
  `cmp`/`test` followed by a conditional jump becomes a plain C comparison. A
  whole-program pass finds which functions return results in flags (DOS-style
  CF), so everywhere else flag bookkeeping is dropped.
* **Runtime.** DOS file I/O maps to the game folder; `D:` is an ISO9660 reader
  over the data track of the `.bin`; MSCDEX audio requests stream the Red Book
  tracks; the Watcom graph library's VGA/VESA calls, the DAC, the PIT and the
  keyboard controller are emulated. Interrupt handlers run at loop back-edges.
* **Things that can't be translated 1:1** are listed in `symbols/pray.sym` and
  implemented natively in `runtime/hle.c` and `runtime/sfx.c`: Watcom's
  `_chain_intr` (a `retf` trick), `int386x` (returns into an `int n; ret` stub), and
  the HMI SOS sound library (the game loads x86 driver code from `HMIDRV.386` at
  run time).

### Remaster layer (work in progress)

The goal is a graphical remaster in the spirit of *OMF 2097 Remastered*: HD
artwork, widescreen arenas, cosmetic effects, with a one-key switch back to the
original picture. Because Pray for Death is not freeware, HD assets are never
stored in this repository: they will be generated locally from the user's own
files by a pipeline tool.

What exists so far:

* **Draw list.** `hook` entries in `symbols/pray.sym` make the recompiler call a
  native observer when a game function starts and returns, while the original
  code still runs. All sprites go through `blit_sprite(x, y, flip, sprite, dest,
  mode, param)`; `runtime/remaster.c` records every call of a frame, with a
  fingerprint of the sprite data, and swaps the list when `present_frame` copies
  the back buffer to VGA. Arenas are pre-rendered panoramas copied row by row,
  not drawn through the blitter.
* **Sprite capture.** `PFD_DUMP_SPRITES=<folder>` saves every distinct sprite as
  an RGBA `.tga` named by fingerprint, as the game draws it (the destination is
  compared before and after the call, so the sprite format doesn't need to be
  decoded). This is the input of the future HD pipeline.
* **Presentation** (`runtime/gl.c`). OpenGL 3.3, one fragment shader: sharp,
  smooth (sharp-bilinear), scanlines, or CRT with curvature, phosphor mask,
  glow and vignette, over the original pixels or their 2xBR-smoothed version
  (`runtime/scale_xbr.c`). Aspect 4:3, 4:3 in integer multiples, or stretched.
  The shader is a port of the one of *SSF2T DOS Edition Remastered*.
* **Settings menu** (`runtime/menu.c`, F1). Drawn at the window's resolution
  with stb_truetype and three OFL fonts
  (Anton, Barlow Semi Condensed and the gothic Pirata One, in `res/fonts`,
  embedded at build time). The look follows the game: blood-red gothic
  lettering like its own "Ready to Die", bone frames, embers.
* **Icon** (`res/icon`): an original bone skull with burning eyes over a wall
  of fire, drawn procedurally by `tools/make_icon.py` (simplified drawing for
  the 16-32 px sizes). On Windows it is the exe's resource (`pfd.rc`, with the
  version info); everywhere it is also the window icon (embedded PNG).
* **HD sprites** (`runtime/hd.c`, `tools/pfd-hd`): an experiment, shelved and
  not in the menu or the builds. Sprites captured from the game's blitter were
  upscaled (Scale4x or Real-ESRGAN) and drawn back over the frame through an
  owner map; the game's palette tricks and its arenas, composed from pieces,
  kept breaking the result. The code stays for whoever wants to pick it up
  (`PFD_DUMP_SPRITES=<folder>`, `PFD_HD=<folder>`).
* **Gamepads** (`runtime/pad.c`). SDL GameController (XInput, DirectInput,
  PlayStation, Switch); a pad presses its player's own keys from the game's
  key table. L1/R1/L2/R2 play a move in one press: the game loads each
  fighter's moves from its .WCF file into a table (player 1 at 0x994d0,
  player 2 at 0x997f0: count, move id, up to six input codes) and matches them
  against the history of key presses; the macro presses, for each code, the key
  that has that code at that moment (the horizontal codes follow the side the
  fighter faces), so it works facing either way. A pad vibrates when its
  player is hit (harder for heavy hits, long on a knock-out): the fighters'
  health is an int16 at 0x9bd1f (P1) and 0x9b3cb (P2), 91 when full.
* **Widescreen** (`runtime/widescreen.c`, experimental). Fights only: menus and
  the other screens stay 4:3. An arena is ~90
  pre-rendered 320x200 views, one per camera position, drawn by
  `arena_draw_background`. On the first draw all views are decoded and the
  horizontal offset between neighbouring views is measured in 8-line bands
  (the views shift more at the bottom: parallax). At each flip the sides of a
  16:9 (or window-shaped) canvas are rebuilt in the game's own layers: the
  backdrop sprites drawn unclipped, the arena from the nearest view that reaches
  that far and agrees with its neighbours, then fighters/effects/HUD that cross
  the edges, redrawn unclipped with the game's blitter. Where no view ever
  rendered anything (the ends of the camera path, the renderer's void) the
  last real pixel fades to black. Most arenas look right; some show artefacts at the far
  edges.
  Arena data is fingerprinted (every arena loads at the same address), views
  that decode to noise are dropped, whether "keep" pixels mean transparent or
  "as the previous view" is detected per arena, positions are measured
  separately near each edge, and each side uses one view for its whole height
  with per-band offsets matched along the screen edge.

### Making the code more readable

`symbols/pray.sym` maps addresses to names and comments. Generated functions are
called `fn_<address>` until they get a name there (`g_<name>` in the C), and
globals named with `data` become `A_<name>` constants. Contributions of names
are very welcome — they're the most useful way to help. Addresses are the
link-time addresses you'd see in a disassembler (IDA, Ghidra) for the original EXE.

### Debugging tools

* `cmake -DPFD_DEBUG_TRACE=ON` builds with call tracing and a shadow stack that
  reports any `ret` to an unexpected address.
* `tools/difftest.py` runs the *original* machine code of a function in Unicorn
  from a snapshot taken by the recompiled build and compares the results;
  `tools/diffrun.py` does this for a list of functions. This is how translation
  bugs are hunted down.

## More projects by the same author

* **[SSF2T DOS Edition Remastered](https://github.com/kingpinzero/SSF2T-DOS-Edition-Remastered)**: the forgotten 1995 PC CD-ROM *Super Street Fighter II Turbo*, native on Windows
* **[Fightin' Spirit CD32 Remaster](https://github.com/kingpinzero/Fightin-Spirit-Perpetual-Craze)**: Light Shock's Italian cult fighter, native on Windows and Linux
* **[Gekido Collection](https://github.com/kingpinzero/Gekido-Collection)**: *Gekido: Urban Fighters* (PS1) and *Gekido Advance* (GBA), recompiled, with a launcher and extras
* **[TOTO: Prism Arts Rally Collection](https://github.com/kingpinzero/TOTO)**: *Rally de Africa* and *Rally de Europe* (PS1), recompiled for Windows
* **[KZ Release Tracker](https://github.com/kingpinzero/kz-release-tracker)**: a tiny Windows app that follows the latest releases of the projects you care about
* **[Dogana](https://github.com/kingpinzero/Dogana)**: a tiny Windows app that checks a downloaded file before you open it, with VirusTotal and the No-Intro and Redump catalogues

## Legal

This project is not affiliated with Lightshock Software, Virgin Interactive or
their successors. Pray for Death is © its respective owners. You need your own
legitimate copy of the game. The tools and runtime in this repository are
released under the MIT license (see `LICENSE`).

Third-party code: SDL2 (zlib license), TinyCC (LGPL 2.1; DeadAgain links it, the
whole source of this project is here to rebuild it), capstone (BSD), stb
(public domain / MIT), fonts Anton, Barlow Semi Condensed and Pirata One (SIL
Open Font License, see `res/fonts`).

## Game texts in another language

`runtime/lang.c` rebuilds the game's `.INS` text files (taunts, fighter cards,
endings, hints, cheats) in memory from `lang/<code>.txt` (placed next to
`PRAY.EXE` or the executable), chosen in F1 > System > Game texts. The graphic
texts (Ready to Die, Fight!...) stay as in the original.

The translations are plain UTF-8 text files in the [`lang`](lang) folder of
this repository, one `[FILE.INS n]` block per text, with instructions at the
top: anyone can correct them or start a new language with a text editor, and
the game reloads the file while it runs. Contributions are welcome.

These are fan translations: the files hold only the translated sentences and
the number of the text they replace, never the game's original text, which is
read from your own copy of the game (you need one, as for the executable).
To start a new language, the game writes the English texts of your copy to
`lang/en.txt` in the same format, as the base to translate from: F1 > System >
"Export the game texts", or `PrayForDeath --export-texts`. With the 1.1 patch
texts enabled the export holds the corrected ones. That file is the game's
own text: keep it to yourself.

The remaster's own interface (the F1 menu, its messages, the move panels)
follows the same language choice; its strings are in `runtime/ui_lang.c`, one
column per language, keyed by the English text.

Limits of the game's font: accented letters are mapped to the code page 437
glyphs it has (à â ä ç é è ê ë î ï ì ô ö ò û ù ü á í ó ú ñ ¿ ¡). It has no
uppercase accented letters, no Ç and no ã / õ: those are written without
the accent (È becomes E', ã becomes a).

## Artwork and move panels

With a wide window and the game in 4:3, the sides show an artwork from the
`artwork` folder (next to `PRAY.EXE` or the executable; any PNG/JPG, picked in
F1 > Remaster; a PNG with transparency goes over the game like a bezel) and two
move panels for player 1 or 2: specials and combo breaker on the left, killer
chain, deadly and idiot move on the right. They follow that player's cursor on
the select screen (P1 0xb1210, P2 0xb1244 in VS mode, each kept twice) and stay
during the fight; the text always stays inside its column (the
font shrinks when needed). The moves are read from the fighter's `.WCF` file
(`runtime/moves.c`), named after the manual and the game's own hint screens.
`artwork/pray_for_death_panels.png` is original, drawn by
`tools/make_artwork.py` (procedural: no image from the game); its frames are
where the panels go (see `runtime/panels.inc`).

## The official 1.1 patch

The recompilation is made from `PRAY.EXE` 1.0 (the version sold today). The
official 1.1 patch (`P4DEATH1.ZIP`, July 1996) replaces whole files: a rebuilt
`PRAY.EXE` (not usable here: the recompiled code is the 1.0 one) and ten
English text files with corrections. When the patch is in a folder named
`patch` next to `PRAY.EXE` (or one or two folders up, or next to the
executable), as the zip or its extracted files, the game reads those texts
instead of its own and fixes the one move name the new executable changes
("Glory of Rah"). Nothing of the patch is part of this project; F1 > System >
Official 1.1 patch texts turns it off. See `runtime/patch11.c`.

## Cheats

The game has eleven cheat codes typed during the credits, some of them never
documented (the developers' own, in Italian and Roman dialect). F1 > Cheats
turns them on directly: infinite health for player 1 or both
(MENACHENONMIDOLE, VOLEMOSEBBENE), infinite continues (ETERNALCOINS), a faster
game (SENDMEFASTER), underwater mode (BLOOBABLOOBA), the fight on a handheld
console (NEEDNOBATTERIES), toon sounds (TOONSOUND), Pong in the pause
(YEOLDEGAME) and Pain and Death in the select screen (GREATWHITEGUY,
WIZARDRULES, saved by the game in PRAY.DEF). The remaster adds infinite health
for player 2 alone, a stopped clock and a knock-out at the first hit. The
handheld and underwater modes load their backgrounds from the CD. See
`runtime/cheats.c` for the addresses.
