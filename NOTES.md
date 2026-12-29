# Wild World on 3DS: working notes

Goal: native 3DS app (not DS mode), 400x240 widescreen, 60 fps. The app reads the user's own ROM; no game code or data goes into it.
Target: New 3DS, Luma3DS, Homebrew Launcher. ROM: `rom/acww.nds`, USA Rev 1 (ADME).

## Approach
Run the game's ARM9 code natively at its original addresses and replace the hardware-facing functions.

## Findings (static analysis, 2026-12-26)
- 3.22 MiB code+data: main program, 3 loaded autoload blocks, 148 overlays.
- 24,330 functions found; 245 (1.0%) name an I/O register directly. Undercounts: register addresses passed as arguments or built by arithmetic, direct VRAM/palette/OAM access (0x05-0x07xxxxxx), and 4 unresolved switches.
- Privileged instructions: 19 functions with CP15, 8 with MSR. These must be replaced.
- main `02000C2C`; main loop `0206D610`; loop tail / frame wait area `0206D6AC`, `0206D6D4`.
- VBlank handler `01FFCC60`: counts refreshes at `021CB3DC`, signals the main loop when count >= `020DC520` (initial value 1).
  Literal also used by `020B4558`, `020B5844`: check whether they change it at run time.
- Buffer swap: `0206D6EC`. Default projection setup: `02002918` -> `02111404`, aspect 0x1555 (4:3, 20.12 fixed).
  Other 4:3 users: `0203A070`, `0203BE94`, `020B1E74`, `020BA794`. Widescreen 5:3 would be 0x1AAB.

## Stage 1 test (`src/stage1`)
PASSED on the New 3DS 2026-12-26 (build 3): map 0, exec 0, 4/4 tests, 1000x4KiB copies in 6438 us (about 640 MB/s). ROM on the card is at `/3ds/ACWW-3DS/rom/acww.nds`; the app searches the whole card.
Frame divider 0x020DC520 is set to 3 (20 fps) by 0x020B4558 and 0x020B5844.
Maps 0x01FF8000-0x02400000 with svcControlProcessMemory and calls 4 pure game functions.
SD card: ROM at `/3ds/acww-port/acww.nds`; log written to `/3ds/acww-port/stage1.log`.

## Tools
Python: `%LOCALAPPDATA%\Python\pythoncore-3.14-64\python.exe -I`
- `tools/analyze.py` unpack ROM, `tools/mapcode.py` function map -> `build/codemap.json`, `tools/dis.py` disassemble by `module:addr`.

## PC test bench (`tools/bench.py`, Unicorn in tools/pylib)
`python -I tools/bench.py rom/acww.nds 3000` runs the real ARM9 startup and plays the ARM7's side of the message channel. DMA=1 / REGS=1 / QUIET=n are options.
2026-12-26: reaches main and the main loop (40 passes, 166 frames), 3289 card reads, blank save detected, no unanswered ARM7 messages. No picture output yet (VRAM bank remapping is not modelled: needed before drawing anything).
Needed so far, and so needed in the port:
- 21 CP15 instructions patched (main program; overlays not scanned yet). 01FFD6A0 `LDM^` with writeback is unpredictable on ARM11.
- Thread switch 01FFD610-01FFD6AC uses MSR mode changes: a 3DS app has no privileged modes, so the OS core needs replacing there.
- IPCSYNC count-down at 02117FA4. ARM7 channels used: 4 settings chip, 5 clock (BCD at 027FFDE8), 6 touch, 7 sound (list pointer; bump [[021FEA60]] per list), 8 power, 11 save chip (reply with err=1; args at ptr: +0C src, +10 dst, +14 len), 15 wireless hand-over (echo).
- Card reads go through DMA mode 5 / 04100010. Save is 256 KiB flash.

## Stage 2 probe (`src/stage2-probe`), run on the New 3DS 2026-12-26: 8 passed, 1 failed
Tests mapping RAM at 027E0000/04000000/05000000/06000000/06800000/07000000, bank remap cost, and catching + resuming a fault at 04100010 (threadOnException). Log: `/3ds/acww-port/probe.log`. Needs no ROM.
Result: all six regions map and hold data; faults report type 1, exact FAR, pc = faulting instruction (no adjustment); 1000 traps in 1683 us. Bank remap FAILED (cause not logged): use fixed mappings and copy bank contents instead.

## Port program (`src/port`), build 8
- `core.c` + `lowlevel.s`: freestanding hardware stand-in; `main.c`: 3DS side. `test/run.sh [frames] [seconds]` runs the same core on the PC as a user-mode ARM11 program (`tools/porttest.py`).
- DS memory is mapped at its own addresses; 0x04xxxxxx is left unmapped and every access is caught and emulated. About 20 OS/cache/BIOS routines are redirected at load time (list in `core_load`). `tools/priv.py` lists instructions an app cannot run.
- PC result 2026-12-26: boots to the intro, 538 frames without a fault, one drawn frame per 3 refreshes, ~18,000 3D words per drawn frame, sound lists streaming.
- Save replies must be delayed (1 ms or idle): answering instantly makes the game restart its save read forever.
- GXFIFO interrupt (bit 21) must be raised while GXSTAT asks for it, or 3D uploads hang.
- Heap split must be set by hand (default gives 24 MiB ordinary memory; the ROM needs 32).
- Not done: drawing, VRAM bank copying, sound output, touch/buttons, saving to SD, HBlank interrupt.
- Build 1 on the New 3DS (2026-12-26): booted, 3955 traps, 36 interrupts, 2 frames drawn, then jumped to 3DF80F18 from overlay code (lr 0226E6E7). Cause: the instruction-cache step at the end of the overlay unpacker (020009B8) had been removed. Build 2 restores it and gets past that point.
- `STALE=1` with test/run.sh reports code that runs without a cache sync (37 blocks before the fix, 0 after).
- Build 2 on the New 3DS: no fault, but hangs at 8875 card reads: no traps, no frames, cpu 100% (a loop that touches no hardware). NOT reproduced on the bench at any speed; cause unproven.
- Build 3 (not yet run on the console): "nudge" = remove execute permission from game RAM when an interrupt is overdue, so the next instruction faults and the interrupt is delivered. Also re-polls after each interrupt handler, closes a lost-kick race in poll(), and reports the stuck pc/lr/mask.
- Bench options: SPEED (instructions per bus cycle, ~20 = New 3DS), SLICE, NUDGE=0.
- Build 3 CRASHED the console (details not known yet). Suspect: changing execute permission on game RAM while it runs. That method is removed; do not bring it back.
- Build 4 (not yet run on the console): the 7 loops that wait on ordinary memory (found by `tools/spins.py`) go through stubs at 02000670 that make one caught access per turn, so interrupts get in. ~3500 such waits in 330 bench frames. One overlay loop, ov001 0221FCA0, is NOT patched yet. If nothing is caught for 2 s the app prints STUCK plus return addresses from the game's stack.
- Crash dump 15 (`crashes/`, decode with `tools/lumadump.py`): prefetch abort in KERNEL mode (cpsr mode 13, pc FFFFFFFE), process 3dsx_app, r10=01FF8000 r9=02000000 (our RAM region and the next 1 MiB boundary), game registers/stack 027E2F18 saved on the kernel stack. Matches the build 3 permission changes made while the game ran; build 1/2/4 only change permissions once, before the game starts. The dump does not say which build it came from. (Dump 14 is an unrelated PKSM crash.)
- Build 4 on the console: no crash. Drew 19-23 per second for 4 s (cpu 43% during 3D scenes), then stuck with no further caught access. Last access 01FFA200 (DMA3 source, inside the GXFIFO interrupt handler), mask 80, pending 200000, enabled 24080b. The next access, two instructions later (01FFA208), was never caught, so this is NOT a game wait loop. Not reproduced on the bench, including 4 random-timing runs.
- Open question: did our handler freeze, or did the 3DS kernel lose the thread or the fault? Crash dump 15 has far=040002A4 (a DS maths register), so it may be the same problem and not the build 3 permission changes. UNPROVEN either way.
- Build 5 (diagnostic only, no fix): `core_step` marks progress (1-14 in the handler, 20 = handed back), saved registers, time since the last frame, and a lowest-priority thread that tells "spinning" from "NOT RUNNING".
- Build 5 on the console: stuck again, last access 02056448 (square root busy wait), step 20 (handed back), mask 0, thread spinning, so the next access was never delivered to our handler. The game had made only 306 caught accesses after the 4 s status line was prepared, and the last one was ~50 ms before the quiet frames began: the freeze started DURING the SD write of that log line. Build 4 fits too (2871 accesses after its 4 s line).
- Working theory (UNPROVEN): file writes pass a buffer to the FS system module, which the kernel maps at 04000000+ in that process; for a moment our own 04000000 accesses then stop faulting (stale TLB entry?), so a busy-wait reads junk and spins forever. Would also explain crash 15 (far=040002A4).
- Build 6 (not yet run on the console): no SD access while the game runs; log lines are held in memory and saved when the game stops or gets stuck. If this holds, saving to SD later must happen with the game thread parked and probably needs a different buffer path.
- Build 6 on the console: ran ~20 s, then the same kernel crash (dump 16: pc FFFFFFFE, svc mode, far=04FFFFF0 = our last caught access). So SD writes are at most a trigger and build 3's permission changes were NOT the cause. Common factor: tens of thousands of kernel-delivered faults per second. Exact kernel bug unknown.
- Build 7 (not yet run on the console): each access is caught by the kernel ONCE, then the instruction is replaced by a jump to a stub (region 01F80000) that calls `soft_trap`. Thumb places use a BLX pair, only where LR is saved and nothing branches into the pair (`thumb_pair_ok`); three hot refusals are rearranged in `patch_thumb`. Bench: 975,228 accesses, 623 through the kernel, 576 places. At speed 15 the 3D word count after 330 frames is identical to build 4's (840441). Status line: `hw` = all accesses, `sys` = through the kernel.
- SD writes are still held back while the game runs.
- Build 7 on the console: WORKS. Photo shows 21 s to ~50 s, 20 draws per second, ~120,000 accesses per second, sys 0, cpu under 20%. The kernel-fault rate was the cause of the freezes and crashes. Boot is stable; next is graphics.

## Graphics (builds 8-9, not yet run on the console)
- `gx.c`: DS geometry engine in floats; gives a `Scene` (clip-space vertices, indices, batches by polygon attr/texture/palette) at each swap. `layers.c`: both 2D engines, split into behind/in front of the 3D picture. `video.c` + `shader.v.pica`: citro3d drawing, texture cache (rehash when `core_tex_version` moves). `bank_set` in core.c moves VRAM bank contents between 068xxxxx and BG/OBJ addresses.
- Checks on the PC: `DUMP=frames` with porttest.py saves state; `tools/render.py dump out.png` draws it (real title screen: `build/title_reference.png`); `tools/cmp2d.py` compares layers.c with it. video.c and the shader CANNOT be tested on the PC.
- Title scene: ~3,000 vertices, ~1,650 triangles, 46 textures, all formats but 7. POWCNT 020F: engine A (3D town) is on the BOTTOM screen, engine B (sky, logo) on top.
- Missing: fog, toon table, shadows, anti-aliasing, windows applied to the 3D layer, extended 2D backgrounds/palettes, mosaic, sprite windows, per-scanline effects, w-buffering.
- While the game runs the screens belong to it: status lines only go to port.log, written on exit or when stuck.
- Layout chosen by the user 2026-12-26: town on the TOP screen in full widescreen, UI similar to New Leaf (menus, map and pockets on the bottom touch screen, speech over the town). Build 9 puts engine A on top at 400x240 whenever it shows a 3D picture (x scale 0.8 in the shader), and engine B on the bottom. PC check: `render.py dump out.png 400 240`, no gaps at the sides in the title scenes. Not done: 2D effects of engine A (rain sprites) only cover the middle 320 pixels; the game's own menus live on engine A, so they must be moved to the bottom screen in stage 3-4, using Wild World's own artwork or newly drawn artwork, not New Leaf's files.
- Build 9 on the console: WORKS first time (photo: snowy town in widescreen on top, logo and sky on the bottom, colours and transparency right). Next: buttons and touch.
- Build 10 (not yet run on the console): buttons (KEYINPUT, X/Y in 027FFFA8), Circle Pad as +Control Pad, touch (channel 6 auto-sampling: sample at 027FFFAA, reply 0x9000|i; raw = pixel * 16). Bench: a touch or A on the title screen opens the first dialogue ("Good morning! You came to play, did you?"). Tested only that far.
- Bench: `SAVE=500:title` / `LOAD=title` save points (same core.elf only; redo after each test build), `INPUT=frame:length:A` or `frame:length:x/y`.
- NEXT: play on from the first dialogue on the bench (name entry, taxi ride, town), then saving to SD (game thread parked during writes), sound, New Leaf-style UI, 60fps.
- USER REQUEST 2026-12-26: items floating in the air (balloon presents etc.) must cast a shadow on the ground as in New Leaf, and the player must be able to look up to see them. (Wild World shows them on the sky screen, engine B: find their world position, draw a shadow in the town, add a look-up camera or sky view.)
- Bench 2026-12-26: played through the whole opening on the PC: title, taxi (name and town keyboards on the bottom screen by touch), arrival, town hall, Pelly. X = map and Y = pockets already open on the bottom screen with the town still on top. START refuses to save until the player has been to the house.
- Touch bug in build 10: 027FFC80 (copy of the user settings) was empty, so calibration was zero and every touch landed at the corner. Fixed: core_load copies it after fw_init.
- Wipes covered only the middle 320 pixels: layers.c now makes 32 more pixels per side for backgrounds that reach the edge ("wide").
- Saving: save_command marks core_save_dirty; 30 quiet frames later the game thread waits in plat_save while the frame thread writes acww.sav.new and swaps it in (.bak kept). NOT yet tested with a real save.
- `sound.c`: native sound driver (checked against the ARM7 program: tools/a7dis.py, SEG=37f7d74) + mixer at 32728 Hz; on the 3DS its own thread and ndsp (needs /3ds/dspfirm.cdc). Bench: WAV=file records, tools/listen.py describes it. The idle task's stack is tiny: anything called from poll() must be shallow or use call_on.
- `tools/play.py <load> <save> <frames> <inputs|mash:n> [pics]` plays on from a save point and makes build/play_<save>.png; `tools/replay.sh` replays the opening after a core change.
- SAVING WORKS on the bench (2026-12-26): after Tom Nook's talk at the house START offers to quit and save; the save (build/town.sav, 256 KB) is written once, 30 frames after the last chip write. `SAV=build/town.sav` starts the bench from it.
- Cosmetic, not fixed: coplanar see-through polygons with depth write (Nook's gold glow, attr ..88c0) fight in depth; the DS compares whole numbers, so only the first is drawn there.
- Build 11 (not yet run on the console) = touch fixed, sound, saving to SD, full-width fades. Bench: loads build/town.sav, wakes the player, walks out of the house; two random-timing runs (JP=0.008) of ~1,400 frames without a hang; STALE clean but only over the first 187 frames.
- STALE only works from a cold start, not with LOAD. Outdoor scenes run at ~9 frames per second on the bench: keep hops under ~700 frames.
- Circle wipes change the window on every line (HBlank DMA), which is not done yet: they close like a shutter, with a one-line flash at the very end.
- NEXT: floating items (shadow + look up), New Leaf-style bottom screen, 60fps, per-line windows, fog.
- SOUND FIX (after the user called title.wav "VERY crunchy"): the game streams music through a ring of 4 blocks of 256 samples (timer 352), refilled on alarms every 176 output samples. Rendering 341-547 samples at once let several alarms fire together, so blocks were played empty. Now: 64-sample steps, `snd_ready()` holds the driver until the game has taken the alarm and had 1.5 ms, alarms fire on the exact sample + 8 (LATE; without it each ring's last sample is overwritten unheard), channel position counted in whole timer ticks (no drift), linear interpolation. `tools/gaps.py file.wav` checks (706 cuts -> 0). `build/before12` = sources before this.

## Build 12 (2026-12-27): bottom panel, 60 pictures per second, sky shadows
Bench only: `video.c` and `main.c` cannot run on the PC. Nothing of build 12 has been seen on a console yet.

- **Panel** (`ui.c`): live map with buildings and player, buttons Items (Y), Map (X), Sky, Save (START). Shown while walking
  (player set, engine B mode 1, POWCNT bit 15 = 0). Icon sprites come from the game's own map artwork.
- **Menu slide**: a DS moves the town between its screens behind a pattern. `ui_hold()` keeps the last town picture on top meanwhile.
  Slide = DISPCNT A bit 14 (window 1), or mode 1 with bit 13, bit 11 or POWCNT bit 15. Mode 1 alone stays on after a menu closes, and
  doors use window 0 in mode 0: neither may hold. Limit 40 pictures.
- **60 per second** (`tween.c`, `video.c`): the game still makes 20 pictures a second (its logic is tied to that: divider `020DC520` = 3).
  A second thread draws at 60 and moves every vertex from its place in the previous picture. `gx.c` hashes each BEGIN..END's untransformed corners;
  `tween_match` pairs equal hashes by screen distance. In town 98-99.9 % of vertices match. Costs one game picture (50 ms) of delay.
  2D layers and the bottom screen still change 20 times a second.
- **Rolling town**: a cylinder, radius 31.34 draw units (1 unit = 4096, a square = 2), 1.828 degrees per unit south. Terrain blocks: scale 8,
  translation = the axis.
- **Things in the sky**: manager `021F14E0`, 60 slots of 0x74: +0 type (5 balloon present, 6 flying saucer, 7 pelican, 13 empty), +4 state (2 = active),
  +28 world x, +2E direction, +34/+38 sky position, +60 step (0 = flying, not hit). Spawn `020BC754(manager, type, 60, 0, arg)`.
  They cross at z 0x20000 (north edge); a shot counts only if fired from z < 0x40000. World to sky: `020BDEF0`.
- **Shadows**: `020AC22C(place)` draws a straight strip; `gx_round()` turns it into a round one for the sky things, `020AC23C(place, size 2-4)` the ones of tree trunks (fades out 5.5 squares north; darkness byte `020E2DE8`).
  `shadow_hook` runs `sky_shadows()` before the first one of each picture. Bench: `POKE=frame:bench_spawn:80000005`.
- **C-stick** up = sky on the bottom screen, down = back.
- Tools: `xref.py` (who refers to / calls an address), `tweenpic.py` (one in-between picture), porttest `MTX=frame`, `POKE=frame:symbol:value`.
- `sh tools/totown.sh` after every core change.

## Build 13 (2026-12-27): circle pad, round wipes, fog, rain at the sides, sound firmware
Checked on the PC only, except where it says otherwise. Neither build 12 nor 13 has been reported from a console.

- **Circle pad** (`stick_walk` in core.c, `stick_hook`): the game keeps a push strength (player+130: C32 = walk, 1000 = run) and an angle
  (+134: 0 = towards the viewer, 4000 = right) and fills them from eight directions at `0200DCEC`; the hook there fills them from the stick.
  Tilt sets the walking speed (dead zone 24, full at 130), B/L/R runs. `main.c` still makes D-pad presses of the stick (from 30) for menus.
- **Round wipes** (`wipe_table` in layers.c): the game changes window 0 on every line through an interrupt list (`021C6190`, routine `020417BD`),
  from a table of 96 entries (pointer `021C3CBC`). layers.c reads the table itself; the sides continue the circle.
- **Fog** (`fog_read`, `tween_fog`): alpha-only fog, distance = w, so the far ground fades into the backdrop. Per corner, second TexEnv stage. The
  TexEnv part has never run on a console.
- **Rain**: the drops are sprites (tiles 148-150, palette 12, layer 2) at x -2..253; copies 256 to each side fill the side strips.
  Weather of an hour: `020BA1A4` (3 = rain, 4 = snow). Force it in the bench: `POKE=2341:020ba1a4:47702003`.
- **Sprite-shaped windows**: done, only seen used by the bottom screen of the taxi ride.
- **Never used by the game** in 557 recorded scenes: toon shading, mosaic, edge lines, alpha test, bitmap sprites, extended backgrounds. Not made.
- **Sound firmware** (`dspfirm.c`): if `/3ds/dspfirm.cdc` is missing, it is copied from the console's own Home Menu (method of zoogie's DSP1, MIT) before
  ndsp starts. `tools/dspfirmtest.py` checks the unpacking and hashes with made-up data; reading the Home Menu has never run on a console.
- Bench: `INPUT=frame:len:S100_-50` = circle pad, `TRACK=n` = player position, `DATE=yymmddwwhhmmss00`, `tools/winter.sh` = January save points.
  `tools/drawcost.py` = instructions per 2D picture and a hash of it (2D drawing is 2-4 times cheaper since build 13, same picture).
  Random-timing runs need `JP=0.004`: with the default 0.3 the game gets no processor time and nothing moves, so such runs prove nothing.
  A single wrong line in a dump = the dump was taken while that line was being drawn.

## To do
- Confirm on the console: builds 12 and 13 (picture, 60 per second, panel, C-stick, circle pad, fog, sound).
- Touch-only moments (the game asks to touch the player) with the town on the top screen.

## Build 14 (2026-12-27): crash at the name keyboard
- Build 13 on the console (photo): boots, picture, touch and typing work; then "STOPPED fault 0 address 00151798" on the name keyboard. sp/lr fit 0200187C exactly, before any patched access: the write at 020018DE (background scroll), one of the 49 Thumb places `patch_site` refused, so it went through the kernel's fault path on EVERY pass. r0-r7 held values of our own C code. Why the kernel path came back wrong is NOT proven; it is the same path that broke builds 1-6.
- Fix: `patch_site` can also take the instruction BEFORE the access (`thumb_before_ok`, `Site.prev`), and five whole routines are C now (`bg_layout`, `bg_priority`, `bg1_reset`, `backdrops`, `next_frame`). Bench: caught by the system = number of sites (each once) in the opening, the keyboard, the town, walking, menus.
- `tools/refused.py <save points>` lists places that would still be refused, `tools/refused_ov.py` does all 148 overlays: left are the wipe's line routine 020417BC (never runs: no line interrupt in the port) and one routine in overlay 147 (02292D6C, 6 accesses per call).
- `tools/patchtest.py <build 13 save point> <new save point> [n]`: original against patched routines on random input: 1600 runs, 0 different. (The old save point must come from build 13's core.elf: clean2.)
- The fault report now shows "(system n)": accesses that went through the kernel; about 600-700 is normal.

## Build 15 (2026-12-27): the user's list after playing build 14 on the console
Build 14 boots on the console and gets into the game; sound works.
- **Matrix read-back** (`gx_matrix`, registers 640-6A3): always answered 0, so everything hung on a joint (head, hats, held items) went to the camera.
- **Door flashing black**: door and the dark behind it lie in one plane. The DS keeps the piece drawn first (depth = w, SWAP_BUFFERS bit 1); here rounding decided line by line. `tween_depth`: (z - w) / 2 worked out on the CPU, each piece pushed back 6e-6 more than the one before. `tools/depthfight.py` measures it.
- **Lines on the ground while talking**: near ground moves too far per picture in the camera's zoom for `tween_match` to find it, so it jumped while the rest glided. One 4x4 matrix fits the whole still world (`camera`); pieces not found follow it. Measure: `CRACKS=1` with porttest.py, `tools/fit.py`.
- **Stray lines above fences**: smoothing took in the texture's opposite edge. `tween_edges` turns repeating off where each piece stays inside one repeat. `LINEAR=1/2 tools/render.py` shows it.
- **Battery low message**: PM command 65h (read register r) must be answered as 70h + r with the value; it was echoed, so the game used an unset variable.
- **2D**: made in plain memory, enlarged to 512x512 by `scale.c` (only strips that changed), alpha multiplied in. `text_line` goes tile by tile (same pictures by hash, a quarter to a third fewer instructions for engine A).
- **Menus**: divider 020DC520 = 2 while one is open (30 per second; everything in them moves 1.5 times as fast), 3 otherwise.
- **Panel**: letters and icons smoothed (`soften`); touching a place on the map names it. Villager number: resident + 6CB; names: ROM ftr_info/dma.bin + A6F3, 28 bytes each.
- **Looking up**: the sky (engine B's picture) comes down from above on the top screen (`pan`), the town goes down 1.5 halves; roofs stay in front.
- **Run**: the game caps the speed at 6E2 (4 literals, `number[]` in patch_thumb), so a stronger push alone does nothing; now 842, walking scaled back. **Volume** x1.3, bent above 24000.
- Town grid in the save: C354, 64x64 u16 in blocks of 16x16; world position = (square + 16) * 8192 + 4096.
- Tools: `tools/chain.sh` (save points, 4 min), `tools/check15.sh` (talks, map label, pickup, run speed, 1 min). Not run on the console yet: sky pan, `scale.c` textures (graphics heap now 24 MiB), depth order and texture edges on the chip.

## Build 16 (2026-12-27): the user's list after playing build 15 on the console
- **Slow motion, crackling, slow menus**: sound, drawing and game all ran on processor core 0. `spare_core` (video.c) starts sound and drawing on core 2, falling back to core 0; port.log says which ("processor cores: ..."). NOT confirmed on the console that core 2 is allowed.
  `prepare` (drawing thread) now does the enlarging and `tween_match`; `Shot.todo` + the event `prepared` guard `flat` and the scene before. Sound buffers 6 -> 8. `alarm_ring` needed a barrier.
- **layers.c**: sprites sorted by line (`here`), whole tiles, windows that are the same all along a line skipped, blend modes that do nothing skipped. 24-52% fewer instructions, identical pictures (tools/drawcost.py).
- **Answer box behind the speech bubble**: blending needs the layer underneath marked in BLDCNT bits 8-13 (`top[]`); it was never checked. Reproduce: `BLD=205f PICOUT=.. tools/drawcost.py ch3 <elf>`.
- **Footprints, trees and houses at the horizon**: new pieces were matched to a twin's old place. `tween_match`: camera first, then what stands still, each old place taken once. Measure: `CRACKS=tag` then `tools/slide.py`; another build over the same recording: `tools/match.py`.
- **Transitions at 60**: fades and the round wipe (`layers_ring`, `ring`) are filled in between pictures. Console only.
- **Waits**: divider 2 also from the touch of a button until the menu is there, and while talking (player +7EC == 10h) until the bubble is there: Items 56 -> 45 frames, talk 44 -> 31.
- Volume 25/16. `tools/iostat.py tag` lists the 2D registers of each dump; `PROF=1` in porttest.py counts instructions per function.

## Build 17 (2026-12-27): build 16 crashed the 3DS at start-up
- Crash dump 17: core 0, prefetch abort at FFFFFFFE in kernel mode. r9 = 94 is the system call (Luma's svcHandler keeps the number there), r8 its function: it died inside `svc 94` (whole instruction cache, all cores) during a thread switch. Same r0-r5, sp and lr as dumps 15 and 16, which did not show svc 94. That core 2 causes it is LIKELY (new in build 16) but UNPROVEN.
- Default is one core again, as in builds 7-15. L held at the start (`spare_on`): core 2, `cache_lock` round all cache work, `svc 93` with small ranges for patches. Not run on the console.
- Still untested on the console: everything else in build 16's video.c (`prepare`, rings, fades).

## Build 18 (2026-12-27): build 17 crashed the same way on ONE core, so core 2 was not the cause
- Photo: same registers as dump 17 (r9 = 94, r8 = 70000564), r11 = 0204110A. Common to 16 and 17 but not 15: the drawing thread, which can interrupt the game thread, flushed the 1 MB textures (`prepare` -> `enlarge`), so a second cache job could start in the middle of the game thread's svc 94. LIKELY cause, not proven.
- Now: `prepare` runs on the game's thread again unless L is held, and `cache_lock` covers every cache job in every mode (build 15 had no lock).
- If 18 still crashes at the start, the cause is something else in the 15 -> 16 changes: go back to `build/acww-port-build15.3dsx` and add them one at a time.
- Build 18 on the console (one core, 2026-12-27): boots and plays, no crash, but the user calls it sluggish. Fits the theory of colliding cache jobs. No port.log seen yet, so where the time goes is unknown. Next: port.log from one core, then L held (two cores, now with the lock).

## Build 19 (2026-12-27): the crash with L held in build 18
- Photo (dump 19): core 1, process fs, data abort "instruction cache maintenance", FAR = R1 = 02117F60, R0 = 02117FC0 (96 bytes on). That is `svc 93` from `plat_sync_code`: the range goes to every core, and there the address belongs to another process. My own addition in 17/18 for L mode only.
- Now `svc 94` in both modes, under `cache_lock`. Two cores with the lock and svc 94 have NOT run on the console yet (build 16 had two cores without the lock).
- Logs: port.log (one core), port2.log (L held); the one before is kept as port-old.log / port2-old.log.
- Build 19 on the console (2026-12-27): the user held L and it ran, but there is no port2.log, so L was most likely missed (checked once, too early) and it ran on ONE core. Two cores have still not been shown to work. Low frame rate where a lot is on screen.

## Build 20 (2026-12-27): faster 3D translation, L really looked for
- port.log of build 19 (crashes/port-build19-onecore.log): ONE core. Busy town: cpu 95-99%, 12 pictures a second instead of 20 (quiet: 20). Per picture there: 2D 10 ms, `prepare` 19-20 ms, painting 4 ms x 5, the game and the 3D translation about 30 ms. A picture has 50 ms. `prepare` and painting are what core 2 takes over.
- port-build18-L.log: L seen, sound and drawing on core 2, crashed at the start (svc 93, dump 19).
- L is now looked for during up to 45 vblanks.
- gx.c: `lamps()` works lighting out once per change, `lit_kept` keeps colours; `gx_words` feeds whole blocks (fast_send_words, DMA). Busy picture 4.46 -> 2.57 M instructions, quiet 0.73 -> 0.53 M; 105889 corners identical (tools/gxbench.py, tools/gxcmp.py). Whole busy walk (90 frames) 321 -> 236 M.
- Saves t2, load1, wakeA, up1, down1, an1, an2, lab, pk, idle were made again and belong to the current core.elf; pfa, pfb belong to build/core19.elf.
- Next if still slow: with two cores `prepare` (19 ms) + painting is longer than one vblank, so a shown picture may be late; `poll` (10%) and `tween_match` (16%) are the biggest left; `scale_plane` about 7 ms even on the title screen.

## Build 21 (2026-12-27): two cores without svc 94
- Build 20 with L: crashed right away (port2.log shows sound 2, drawing 2; the crash dump has not been seen). svc 94 goes to all cores through a shared kernel object that system services use too, which `cache_lock` cannot hold back. LIKELY cause, not proven.
- With two cores `plat_sync_*` now run `refresh_core` in kernel mode through Luma's svc 80: writes back the data cache and empties the instruction cache of the calling core only (only core 0 runs game code). One core: unchanged (svc 94).
- L = sound and drawing on core 2; R = drawing only. Both log to port2.log. Not run on the console yet; the bench cannot test it.

## Build 22 (2026-12-27): two cores are the normal way
- Build 21 with L on the console (crashes/port2-build21-twocores.log): ran 215 s without a crash, "best one by far". 20 of 20 pictures a second in busy town (one core: 12), cpu 60-70%. Left: shown only 34-50 of 60 a second in busy spots (`prepare` held up the drawing thread), and 20 instead of 30 pictures a second while talking (2D 13-15 ms).
- Two cores unless L is held at the start. Logs: port.log (two cores), port1.log (one core), each with -old.
- `prepare_thread` on core 2 behind the drawing thread; a new picture is `coming` and is taken at `at` (2 refreshes after the game made it, 1 if the game makes one every 2). `chip_shot`: do not write textures that the chip may still draw from. Not run on the console yet.
- 2D: `fill`, `empty_row`, window sides: engine A 27-57% fewer instructions, pictures identical (10 saves). scale_plane 42-47% fewer, identical (tools/scalecmp.py).
- The arrow over the town (two sprites at x 231 and 247 at the top) is left out: `arrow()` in layers.c. Tools: tools/oam.py lists sprites, tools/lines.py the cost per source line.

## Build 23 (2026-12-27): known hardware accesses are patched before they run
- Build 22 on the console, two cores (the user did not say whether L was held; no port.log seen): crashed after the Nintendo logo, crashes/crash_dump_00000021.dmp. Core 0, prefetch abort, pc C0, lr C4, sp FFFF2F00, abort mode, FAR = 040002B0 (a DS register): the 3DS's kernel died while or after catching one of the game's accesses. LIKELY tied to the extra thread of build 22; not proven.
- `known.h` (made by tools/harvest.py from 95 save points: 691 places). `patch_known` patches them before the start and whenever the game has loaded an overlay (`core_icache`). Overlay 147's 02292D6C is replaced whole (`bg3_setup`).
- Bench: caught by the kernel 592 -> 0 up to frame 500, and 0 in the whole chain and all check points; same speed (60.8 / 61.3 s), same 286 pictures, 2D registers identical at frame 500.
- Places never seen on the PC are still caught once. On a normal exit the log lists them ("caught at ..."): add them to known.h.
- play.py now has a limit of 240 s (LIMIT): with 115 s t2 -> load1 was cut off and the rest of the chain was refused.
- If 23 crashes too: suspect `prepare_thread`/picture timing in video.c (new in 22), build 21 with L is the last good two-core build.

## Build 24 (2026-12-27): no more still picture at the start of a talk, an even beat
- Build 23 on the console (crashes/port-build23-twocores.log): 160 s, two cores, no crash, 25 catches by the kernel (build 21: 713). Shown 55-60 a second in busy town. User: "still a bit jittery in high cluttered areas", and a freeze when talking to animals while their voice goes on.
- FREEZE, reproduced on the bench: `ui_hold` took window 0 in the menu's layout (mode 1) for the menu slide. That layout stays on after a menu has closed and speech bubbles use window 0, so every talk after the first menu held the top picture for 40 pictures = 2 s. Window 0 no longer counts. Items, close, talk (saves mt2 -> tk1, HOLD=1 in porttest.py): 40 of 61 pictures held -> 0; the menu slide holds as before.
- JITTER, likely cause: a picture's movement was given the time the one BEFORE had taken, and was shown 2 refreshes after it arrived, so one late picture made uneven steps. `tween_pace` (tween.c) keeps a steady beat from the game's divider. tools/pacetest.py: one late now and then 17-20% uneven steps -> 0; random 36-42% -> 6%. Simulation only.
- The console's 25 caught places are in known.h; harvest.py reads them from crashes/port*.log.
- Log: "held" = pictures held for the menu slide, "(2D n)" = the part of the preparing that enlarges the 2D pictures, "late" = pictures shown after their time.
- Tried and dropped: divisions done once in tween_match (same answers, 7% more instructions). Its work is spread thin (tools/tweenlines.py, tools/tweencmp.py).
- Still slow: menus ("every 2"): 2D 12-14 ms and preparing 32-38 ms with 33 ms a picture, so 20 a second instead of 30.

## Build 25 (2026-12-27)
- User on build 24: "Gameplay is good". Asked for: .cia for the HOME Menu, logo over the town on the title screen with "touch to start" below, walking only on the Circle Pad, +Control Pad up = look up, DS icon, 3D logo banner.
- Title: `layers_title/swap/logo/words` in layers.c. Recognised by: no player, engine B background 2 with BG2CNT 0E01. Logo = engine B BG2, words = engine A BG3. Bench: `tools/bimg.py dump out.png` shows what layers.c made.
- Buttons: main.c passes the real +Control Pad in bits 16-19; `ui_touch` gives it to the game only in menus (`shown` false, 2D layout bit 10) or while choosing an answer (player+7EC == 10); otherwise up toggles the sky, down ends it. Bench: keys PUP PDOWN PLEFT PRIGHT, `PEEK=name,...`. Checked: walk, Items, answers.
- START+SELECT now leaves at once (no "Press START"), a fault still shows its text. Log says how it was started.
- HOME Menu version, prepared in src/port/cia (rsf, icons, logo.png) and build/cia: `tools/banner.py` (logo -> 3D model glTF + previews), `tools/bannersound.py` (CWAV). NOT YET MADE: needs makerom (github.com/3DSGuy/Project_CTR) and pycgfx (github.com/skyfloogle/pycgfx); asked the user on 2026-12-27. pycgfx wants gltflib: write a small stand-in instead of installing it. Banner file = CBMD: header 0x88, CGFX offset at 8, CWAV offset at 84, CGFX packed with LZ11. Title ID 000400000F9AC500.
- Luma's svc handler does not check a title's allowed calls, so svc 80/94 should work from a CIA too (only the console can prove it).
- 2026-12-27: user said yes to makerom v0.19.0 (checksum ok) and pycgfx 6c2e0cd (all code read), in tools/. `tools/makecia.py 25` makes build/cia/acww-port.cia (gltflib replaced by a stand-in; textures RGBA4, dithered: RGBA8 is broken in the HOME Menu); `tools/checkcia.py cia elf rom` takes it apart: all OK.
- User asked for the ROM INSIDE the .cia, for their other 3DSes: RomFS /acww.nds, tried first by load_rom, then the SD card. Personal use only. Needs a New 3DS (124 MB, core 2) with Luma. NOT yet run on a console.

## Build 26 (2026-12-27)
- First .cia (build 25) crashed at start: crashes/crash_dump_00000022.dmp, data abort writing 1FF57FFE in ndspSetCounter/DSP_SetSemaphore from ndspInit: the title had no right to the DSP memory. Installing it, the HOME Menu start, the memory mapping, and reading the ROM all got past before that (sound starts after them).
- The rsf now gives what Luma's sysmodules/loader/source/hbldr.c gives a .3dsx: same kernel words (DSP memory, VRAM, IO, kernel 2.44, flags 2109) and the same 36 modules; `tools/checkcia.py` compares them. Game code unchanged but for the build number.

## Build 27 (2026-12-27): HOME button and closed lid
- Build 26's .cia starts on the console ("Seems to work").
- frame_thread calls aptMainLoop every frame. apt_hook (ONSUSPEND/ONSLEEP, registered after C3D_Init so it runs before citro3d's) parks the game thread (plat_check/plat_wait), the sound thread and the drawing thread; go_on() releases them after aptMainLoop returns, NOT in the ONRESTORE hook (citro3d is not ready there). plat_ticks leaves the pause out; plat_clock (real time) does not.
- Closed from the HOME Menu: no right to the screens any more, so every gspWaitForVBlank would hang: text_screen and the exit path check gspHasGpuRight, frame_thread leaves its loop, the painter stays parked until video_stop.
- The game's thread runs at 0x32, below libctru's APT thread (0x31), or a busy game would delay the HOME button.
- Not testable on the bench (main.c/video.c). port.log says "HOME: game waits, drawing waits, N ms" and "back after N s".

## Build 28 (2026-12-28): menus inside houses, river lines, lines in Nook's shop
- Menu slide indoors: `ui_hold` only knew the outdoor layout (mode 1). Inside, the layout stays mode 0 and the game's camera moves the room. Rule added (screens swapped, engine B's window/picture). Bench: Items in the house opens and closes with the room standing still; outdoors and talking as before.
- River: overlapping water strips were blended twice. DS rule: a see-through polygon is not drawn over one with the same polygon number -> stencil in `draw_scene`. gx.c's own soft shadows are exempt. PC render only (64 scenes: only the river line changes); the stencil has not been seen on the console.
- Nook's shop (dark dashes along table and shelves, a thin line on the floor above the pots): many patches in one 128x128 texture; smoothing takes in half a texel of the neighbouring patch. `tween_inset` (tween.c, after `tween_edges`): borders where no triangle goes on with the texture move half a texel inwards. Checked with the console's C in `build/insetcmp.py`; about 0.3-1.2 M steps a picture, on the preparing thread. Matching unchanged (`build/insetmatch.py`).
- DEAD END: a per-batch clamp in video.c (`build/video_edge.c`) would have shifted textures twice, `tween_edges` already does that.
- known.h: 3 more places (021058B0/B4/B8, inside houses), 719 in all; "caught by the system" is 0 in the house and the shop now. Makefile: core.o now depends on known.h.
- Bench: `build/goto.sh <load> <save> <x hex> <z hex> <frames> <keys> <pictures>` puts the player anywhere (world = map square + 16, 8192 per square); `build/where.py <save>` lists player and buildings. Nook's shop: x 8B800 z 58000, then UP and A. Save sh2 = in the shop (core28b).
- Pockets (for the Tools menu): save data functions, Thumb: 0209750C() current player's data P; 02098750(P) belongings (P+1148h); 02097F6C(bel, i) address of pocket i (0-14, u16, FFF1 = empty; bel+9DAh); 02097F30(bel, &item, i, state) puts one in; 02097EB0(bel, i) its state (2 bits, bel+9FCh); 02097EDC(bel) first empty pocket or -1; 02098744(P) = P+220Ah, 0209872C(P) = P+220Ch, 02098714(P) = P+220Eh: worn/held items. P+220Ah is compared with 1369h.. by the menu, so probably the held tool; not proven yet.
- Tools: held item = P+220Ah (02098738(P, &item) sets it; proven by the code at 020946F0). 020946F0(n, player no.) = "take tool n in the hand, now": n = 0 empty hands, else 1..0206187C(), item from 02061820(&item, n-1); refreshes the figure in the town (0205E24C, 020102EC). Item numbers of tools: 1369-13A7 (menu code at 02292864 sorts them into 7 kinds; 1380-13A7 one kind with many looks). Next: call it from the port, check with a tool in the hand.

## Build 29 (2026-12-28): the tool chest (Tools instead of Sky)
- Correction to build 28's note: 020946F0 must NOT be called from the panel (crashes on the bench). 02094B78(&item) is what the Items menu uses: it only puts a request (3F) on the player's list (+C78 = how many wait); the game swaps in its own time. Player+7EC = what the player is doing, 3F = swapping. FFF1 = empty hands.
- `tools_step` (ui.c): the slot changes only when P+220A really holds the wanted item. Given up when no request waits and the player is not in 3F; a tool already out of the hands then goes to a free slot or the pockets. Buttons other than walking are held back during a swap. C-stick outdoors only.
- Pockets: only items 1369-13A7 in state 0 (not wrapped, not someone's), at most 10 shown.
- Storage: `struct Chest` after the 256 KB in acww.sav, copied when the game writes its save chip; one set per resident, tied to P+2276 (20 bytes: town, name). Older saves load with an empty chest; build 28 and older ignore the chest, and drop it when they save.
- Icons: menu/icon/iconNN.bch, 16 per file, 16x16; number from 0204BCB0(&item); palettes menu/icon/b_obj_itm.bpl.
- Bench (core29d): build/tt3.sh, tt4.sh, `build/count.py <save>` = every tool exactly once: ttA (full chest, back, aim), ttB (fast pushes), ttC (save), ttE/ttF 191/192 (swap refused, also with the hands already empty). ttE/ttF without a number hit the wrong moment and do not count.
- Not run: reading the chest back from the SD card (main.c), the real C-stick.

## Build 30 (2026-12-28): walking after a swap, and every tool keeps its slot
- User on build 29: the basics work on the console, but no walking after taking a tool, and slots must not change outside the page.
- Cause: 02094B78 leaves the player in state 5 (+7EC, "in the Items menu"), which ignores all buttons. The Items menu ends it with 02094C38() (no arguments) when it closes; `tool_free` in ui.c now does the same after a swap.
- Slots: `KEPT` (FFF2) = empty, its tool is in the hands. At most one, and it is saved like that. The tool goes back there; one without a slot goes to the pockets. Freed when the hands are found empty outside a swap. Build 29 does not know FFF2.
- A push during a swap may be ignored (waits at most 20 pictures).
- Bench (core30): build/tt5.sh (u1-u5), tt6.sh a/b (v1-v6), each walking afterwards, except v1 (save). An earlier tt5 run had an empty chest and proved nothing: look at the slots count.py prints, not only at OK.
- Not run: reading the chest from the SD card.

## Build 31 (2026-12-28): fruit in stacks
- `src/port/source/fruit.c`: stacks are new items 1570 + kind*8 + n-2 (n 2-9; apple, orange, pear, peach, cherry, coconut). Records, names and icons (336+) go into the RAM copy of the ROM with a new file list at 1F99000; the number limit 56E is raised in 17 places; the header copy at 027FFE40 has to be made again after the list moved, or the menu hangs.
- Items menu: drop on the same kind = one stack (over 9 the rest stays), R held on an empty pocket = one out, drop on the character = eat one. `fruit_colours` (02293ABC, icon palettes) belongs to a different overlay from the merge hooks and needs its own check (02293AC4 = 022946F8); behind the merge check it was never installed and the colours were wrong.
- Bench (core31, all with 0 caught): fr_a.sh (combine, 5+8 = 9 and 4, one out), h1 (eat), j2/j5 (ground: drop on the grass under the character, touch 108-196/80-104; B picks all 8 up), w1/w2 + SAV=w2_acww.sav (save, fresh start, still 8 oranges), s1-s8 (Nook: 9 apples + 9 own pears = 5,400; control 1 apple + 1 orange = 1,000).
- Selling: 0204BD80 called alone gives 4x what Nook pays (500 a fruit, own town's 100); the ratio between stack and single is right.
- Bench Nook without the part-time job: poke 021D9558 = 0 before going in (k1 -> j3).
- A stack is not a plantable item (02043C28); buried it is an ordinary item. Not run: giving stacks to animals, in letters, in drawers, at the other shops; anything on the console.
- A save with stacks must not be opened with build 30 or older, or on a DS: they do not know these items.

## Build 32 (2026-12-29): Nookington's without a visitor
- Shop data at 021ED104: +0 Bells of trade (capped at the next limit), +56..59 day/month/year/flag of the rebuild, +5A bits 9-10 = level 0-3. Limits 25,000 / 90,000 / 240,000 (020AE8D0).
- 020AE888 = level the shop should have. From 2 to 3 it also asked 020AE638 (flag 7 of 021D7350: someone from another town bought something), used nowhere else. core.c makes the branch at 020AE8B2 a nop. Compared over 28 level/total pairs: only (2, 240000) changes. The check runs after each sale (020AE778).
- Bench: shop32.sh (sale takes the total to 240,000, rebuild set for two days later), shop32b.sh / day32.sh (save, start on 18 June: Nookington's stands, inside works). The level 2 and the total were poked in; the town's shop had been Nook's Cranny.
- known.h: 2 more places (02064ACB, 02064AD1), at the start of a new day; 721 in all. No bench run before had changed the date between save and load.

## Build 33 (2026-12-29): against microstutter
- User on a recent build: "a decent amount of microsuttering". No log from build 24 or later seen; worked out from build 23's log. A picture was due 2 refreshes after its coming, but in the busy town 2D (10-14 ms) + preparing (25-38 ms) takes 3-4, so it came late, stood still for a refresh and jumped. tools/pacetest.py never tried pictures that late.
- `tween_pace` now plans by the slowest of the last 60 pictures (`tween_took`), 1-5 refreshes; back at once when late, forward by one refresh after 40 with time to spare. A picture that has not begun is stretched to meet the next.
- video.c: 3 shots instead of 2 and up to two waiting in `line`; 4 scenes in gx.c; the game waits only until `flat` is read, not until all is prepared. Graphics memory 24 -> 28 MiB. A texture that changes while waiting pictures use it gets a place of its own (`OLD_LOOK`).
- `vblanks` = C3D_FrameCounter(0): it was counted by a thread on core 0, so the drawing thread on core 2 could read it too early and draw one moment twice. From reading the code; not observed.
- tools/pacesim.py <old elf> <new elf> (real tween_pace, model of the queue, times of build 23's log): busy town 65% uneven steps -> 0, town 5% -> 0, a 20 ms spike now and then 10% -> 0, game late 1 in 20: 13% -> 1.6%. The price: a picture is shown up to 2 refreshes (33 ms) later in busy places.
- Not fixed, only measured: refreshes with no new drawing at all (shown 44-58 instead of 60 in busy spots in build 23's log). New log line: "refreshes missed n; shown after n, slowest ready after n; longest drawing us, chip us". If "missed" stays high: work out the corners before C3D_FrameBegin into a second vbo, so that processor and chip work side by side.
- Bench: chain33.sh 0 caught; tween_match same in 18 of 18. video.c itself runs only on the console.

## Build 34 (2026-12-29): the user's buttons
- Asked for: Y picks up, B runs, X opens the Items, A confirms. Done in `ui_touch` (ui.c); `core_buttons` stays what is really held (fruit.c's R uses it).
- The game itself: B picks up on the press and runs while held; L and R run just as fast and pick nothing up; Y opens/closes the Items, X the map; B closes both.
- Now on foot (`on_foot`, not talking): B = the game's L, Y = the game's B, X = the game's Y. In a menu: B = B, X = Y, Y = the game's X (map). While talking B and Y are the game's B. A button keeps its meaning until let go, so running into a talk does not skip text.
- Holding Y also runs, as the game's B does. The small round "Y" in the corner of the game's own Items menu still says Y, and the game's texts still name the old buttons.
- After a touch in the Items menu the first button press only switches from stylus to buttons (as on the DS).
- Bench (core34; bench keys are the real buttons, so scripts from before press X for the Items now): q0-q1 (orange dropped), qY/qBY pick it up, qB/qL do not; wd1c-wd22 flowers, weeds, clover (ground square 021E489C poked); m1-m3 menus; c1-c3 message with B held / pressed; hi, h0-h3 indoors. 0 caught.
- Includes build 33's picture timing.

## Build 35 (2026-12-29): the camera in rooms
- Build 34 took the game's X (camera in a room: press, tilt to turn, press again) off the buttons. In rooms L and R are the game's X now; B and Y end it too. The camera counts as +7EC == 10h like a talk, so the rule must not ask for `talk`. The hint at the top right still shows X.
- Nobody runs in a room, with the game's own buttons either (B, L and Y give the same speed).
- The "indoors" runs named under build 34 (hi, h0-h3) were outdoors: `hi` walks out by itself; in1 (hi, UP and A at the door) is inside.
- Bench: build/final35.sh does chain and all button checks (~5 min). PEEK must not read 04000000 (stops the bench).
- Build 35 on the console: the user says the buttons "feel good"; the sky view works (photo). Stutter not commented on. Sunset tint by hour checked with DATE= on the bench: 17:30 orange, 18:30 crimson/purple, 21:30 dark blue.
