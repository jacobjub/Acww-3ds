# Animal Crossing: Wild World on the New 3DS: everything that changed

State: build 35, 29 December 2026. Compared with the original DS game (USA, Rev 1).

## The port itself
- Runs on the 3DS side, not in DS mode. The game's original code runs directly on the 3DS processor; graphics, sound, touch, clock and saving were rebuilt around it.
- Needs a New 3DS with Luma3DS. It uses the second processor core for drawing and sound (hold L at the start for one core).
- Two versions: `.3dsx` for the Homebrew Launcher, and `.cia` for the HOME Menu with your own ROM inside, for your own consoles only.
- HOME Menu version: the DS game's own icon and a 3D logo on the top screen.
- The HOME button suspends the game, and closing the lid puts it to sleep.
- The town is saved on the SD card (`/3ds/acww-port/acww.sav`), with a backup of the save before.
- The sound program the 3DS needs (DSP1) is set up automatically on the first run.

## Picture
- The town is on the top screen at the full 400x240, and shows more at the sides instead of being stretched.
- Extra pictures between the game's own 20 a second, aiming for 60. Fades and round wipes are filled in too. The game's logic still runs at 20.
- Menus and conversations make 30 pictures a second instead of 20 when there is time for it.
- Menus, text and icons are enlarged smoothly instead of blocky.
- Things floating in the sky (balloon presents and so on) cast a shadow on the ground.
- Looking up pans the top screen to the sky.
- The title screen has the logo over the town on top and "touch to start" below.

## Touch screen
- New bottom screen in the style of New Leaf: a live map with buildings and your position, and buttons for Items, Map, Tools and Save.
- Touch a place on the map to see what it is.
- The arrow at the top right of the town picture is gone.

## Controls
| Button | Walking around | In menus |
|---|---|---|
| Circle Pad | Walk in any direction; tilt further to go faster | Move the cursor |
| A | Talk, confirm, use tool | Confirm |
| B | Run | Back |
| X | Open Items | Close Items |
| Y | Pick up | Map |
| L / R | Run outdoors, camera in rooms | As in the original |
| +Control Pad | Up: look at the sky | Move the cursor |
| C-stick | Outdoors: take out one of four tools | |
| START | Save | |
| START + SELECT | Leave the game | |

## Changes to the game
- Running is about 20% faster. Walking at full tilt is as fast as before.
- **Tools page:** a chest with four places (up, down, left, right), filled from your pockets. A tool goes back to its own place; places only change on the page.
- **Fruit stacks:** up to 9 of a kind in one pocket. Drop fruit on the same kind to combine, hold R to take one out, drop it on your character to eat one. A stack sells for the full amount.
- **Nookington's** no longer needs a visitor from another town. It still needs 240,000 Bells of trade.
- Louder: about 1.5 times the first sound version.

## Problems fixed along the way
- Player without a head, and picked-up items flying at the camera
- Doors flashing black, lines above fences, on the river and along the shelves in Nook's shop
- Lines on the ground while talking; trees, houses and footprints jumping about
- Answer box behind the speech bubble; screen sliding when leaving Items indoors
- Freeze when talking to animals; false "battery low" message
- Crackling sound; slow motion in busy places
- Several crashes at the start, and one on the name keyboard

## Good to know
- **Keep a copy of your save.** One with fruit stacks must not be used in the original game or in build 30 or older.
- The game's own button hints and texts still name the old buttons.
- The first button press after touching the Items menu only switches back to buttons, as on the DS.
- Multiplayer and online play have not been built or tested. An Old 3DS cannot run it.

## What has been tried where
- **On a New 3DS:** the basic game, sound, two processor cores and starting from the HOME Menu work. So do looking up at the sky and the new buttons (35). The Tools page's basics worked in build 29.
- **Only on the PC so far, or no result reported yet:** HOME suspend and lid sleep (27), the slide, river and shop fixes (28), walking after taking a tool (30), fruit stacks (31), Nookington's (32), the timing against microstutter (33), and the camera in rooms (35).
- **Not tried at all:** giving fruit stacks to animals, sending them in letters or putting them in drawers.
