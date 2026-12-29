# Animal Crossing: Wild World on the 3DS

An unofficial native port for the **New 3DS**. It runs the game's own code directly on the 3DS side (not in DS mode), with the
town in 400x240 widescreen on the top screen and the menus on the touch screen.

**The game is not included.** You need your own copy: `acww.nds`, USA Rev 1 (game code ADME), dumped from your own card.
Not made, approved or supported by Nintendo.

## What it does
- Top screen in full widescreen, with extra pictures drawn between the game's own 20 a second
- Touch panel with map, items and save; Circle Pad for walking; up on the +Control Pad looks at the sky
- Tools page: four tools on the C-stick
- Nookington's without a visitor from another town
- Fruit stacks up to 9 (keep a copy of your save: a save with stacks does not work in the original game)

Everything that differs from the original game: [docs/CHANGES.md](docs/CHANGES.md).

## Controls
| Button | Walking around | In menus |
|---|---|---|
| Circle Pad | Walk | Move the cursor |
| A | Talk, confirm, use tool | Confirm |
| B | Run | Back |
| X | Open Items | Close Items |
| Y | Pick up | Map |
| L / R | Run outdoors, camera in rooms | As in the original |
| C-stick | Outdoors: take out a tool | |
| +Control Pad up | Look at the sky | Move the cursor |

START+SELECT leaves the game.

## Running it
Needs a New 3DS with Luma3DS and the Homebrew Launcher.
1. Copy `release/acww-port.3dsx` to `/3ds/` on the SD card.
2. Copy your own `acww.nds` to `/3ds/acww-port/`.
3. Start it from the Homebrew Launcher.

## Building
Install [devkitPro](https://devkitpro.org) with the `3ds-dev` packages, then in its shell:

    cd src/port
    make

`src/port/cia` has a plain icon; replace `icon48.png` and `icon24.png` to use another.

## Folders
- `src/port` the port. `core.c` loads and patches the game, `gx.c`/`video.c` draw 3D, `layers.c` 2D, `tween.c` the pictures in between,
  `sound.c` sound, `ui.c` the touch panel, `fruit.c` the stacks
- `src/stage1`, `src/stage2-probe` the first tests on the console
- `tools` analysis scripts and a PC test bench (Python with `pip install --target tools/pylib capstone unicorn`, plus numpy, scipy, Pillow)
- `NOTES.md` working notes, with everything found out about the game. Some helper scripts it mentions were throwaway and are not here.

`tools/makecia.py` makes a HOME Menu version for your own consoles. It needs [makerom](https://github.com/3DSGuy/Project_CTR) and
[pycgfx](https://github.com/skyfloogle/pycgfx), and a logo picture of your own (`src/port/cia/logo.png`). That file contains the ROM: do not share it.

## Thanks
devkitPro, libctru and citro3d; Luma3DS; zoogie's DSP1 for the sound firmware method.
