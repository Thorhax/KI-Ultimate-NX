# KI Ultimate for Nintendo Switch (native port)

A native Switch homebrew port of [KI Ultimate](https://github.com/BranchUnknown/ki-ultimate) (MIT): the game's own
JavaScript runs on QuickJS-ng, a small browser stand-in (`js/env.js`, `js/page.js`, `js/paint.js`) lays out and draws
its pages, and deko3d draws at 720p. Hot loops (software stages, Direct Stream art, the KI1/KI2 arcade CPU) are in C.

**Not included:** game data, built packs and anything made from the arcade ROMs. `out/` is ignored. The NRO holds no
arcade code: the KI1 and KI2 programs in C are separate modules (`native/arc_ki1.bin`, `native/arc_ki2.bin`) that
`build.sh` makes from your own data build, and that the installer (`installer/`) makes in the player's browser.

## CPU clock: overclock to 1581 MHz for 60 fps
At the Switch's stock CPU clock (1020 MHz) every fight plays at full game speed, but not every stage holds 60 fps:
the heaviest ones (KI2's Glacius, Jungle and Spinal's Ship, KI1's Tiger Shrine) run at about 30-45 fps there, which
the port can't fix in software alone. **For a steady 60 fps on every stage, overclock the CPU to 1581 MHz** (for
example with sys-clk). Measured on a docked Switch (first model) with the GPU at 768 MHz and the memory at 1862 MHz,
seeded CPU-v-CPU fights, average fps over each fight:

| CPU | Heaviest four stages | Every other stage |
|---|---|---|
| 1020 MHz (stock) | ~30-45 fps | KI1 51-58, KI2 up to 56 |
| 1428 MHz | 57-59 fps | not fully tested |
| 1581 MHz | 59.0-59.7 fps | 59.9-60.1 fps (all 26) |

At 1581 MHz the heaviest stages still have a few short dips in their busiest moments. With the memory at its stock
1600 MHz, or in handheld mode, results may be a little lower (not measured).

## Layout
- `host.c` - QuickJS host, packs, compiled-script cache (`native/qbc.bin`), timing, input, sound glue
- `crypto.c` - SHA-256 and P-256 signing for the game's `crypto.subtle` (leaderboard and rift result signatures): mbedTLS on the Switch, OpenSSL on the PC
- `gfx_deko.c` / `gfx_null.c` - deko3d renderer / headless PC renderer for tests
- `gles.c`, `js/webgl.js` - WebGL 1 / 2 for the game's 3D scenes (three.js: the Arcade Ladders closet, the Records
  showroom, the VS logo, the Stage Editor preview): one surfaceless OpenGL ES 3 context per canvas on Mesa, read back into
  the page. Fights keep their 2D stage pictures (`?stage3d`: the 3D stages too; `?nowebgl`: no WebGL at all). Mesa
  holds a context's commands until a flush, so a flush goes every 16 draws (`&glflush=K`, 0: none) and the GPU works
  while three.js issues the rest: the Arcade Ladders closet on the Switch 13.5 to 15.6 fps (its picture's read waited
  16-18 ms for the GPU, now ~8). Its opening (~3.6 s in two frames) is mostly Mesa compiling ~20 programs in place, and
  the toolchain's Mesa 20.1 keeps none between sessions. With the Switch Mesa 26 SDK the build uses (see Build), the compiled
  programs are kept in `native/glcache` (at most 128 MB; `&glcache0`: not kept). Switch, the opening's two frames: 3.6 s
  before, 2.8 s the first time, 1.8 s once kept (958 + 387 ms on a second visit in one session); the closet's frames ~63 to
  ~55 ms; fights the same. `&gldriver=zink`: Zink on NVK (no faster here); `&glthread=1`: Mesa's GL thread (no change). The
  contexts are let go on the game's thread as it ends: one still current on a thread that has ended cannot be destroyed, and
  with Mesa 26 its GPU session stayed open after the port quit from the closet, so the homebrew menu crashed as it started again.
  With Mesa 26 a picture is read as soon as it is drawn: the GPU is done ~1 ms after the last draw, while read at the next
  frame's start (as Mesa 20 wants it) it waited ~11 ms behind the page's own drawing (`?webgllater`: as Mesa 20). Of three.js's
  ~32 ms a frame in the closet only ~2.5 ms is GL; the rest is script, mostly per draw: each switch to one of its 80 materials
  sends that material's uniforms (~1000 a frame), and each draw its three matrices. Those uniforms with plain numbers go from C
  (`gles.c` upload / mats: the setters' own cache test; `?nxupload0`, `?nxmats0`), and opaque objects are drawn by program first,
  so the lights go 12 times a frame in place of ~30 (`?progsort0`; the closet's held picture came out the same). Switch, the
  closet, one session: the read 13.4 to ~4.5 ms, three.js 32.7 to 28.9 ms, 17.2 to 23 fps
- `stage.h`, `paint.h`, `arc.c`, `arc.h`, `mips.c` - C speed-ups (stages, page painter, arcade CPU)
- `arcgen.js` - turns the game's generated arcade program into C
- `arcmod.js` - turns that C, compiled and linked as a shared object (`-DARC_MODULE`: no libc, no writable globals), into
  an arcade module: its image, the places that take its load address, and the two host functions it calls (`arc_cb`,
  `arc_fail`). `arc.c` loads a module into JIT memory (libnx `jit`: written through its writable view, then made
  executable), and gives it back when the port quits: hbloader runs the next NRO in the same process, and memory still held
  as code crashed it. No module, or one made for another `ARC_ABI`: the game's script runs that program (about 100 times
  slower). Switch, against the programs linked in: KI2 load 60 ms, 5.65 against 5.24 ms a frame (Clang against GCC), KI1
  4.19 against 4.20 ms, 0 differences in `?arccheck`; a seeded fight 59.1 against 59.2 fps, the same end state
- `installer/` - the installer page: the complete Switch package as one zip, made in the player's browser (Chrome / Edge)
  from their own KI Ultimate install: `game.pak` and `arcade.pak` packed as `pack.py` does, the KI2 skies as `sky.py` does,
  the arcade modules compiled with Clang and LLD built for WebAssembly (WASI, AArch64 only: `build-clang-wasm.sh`;
  `lib/wasi.js` runs them in workers), the
  icon drawn from the game's title logo, plus the port's release files (`make_release.py`: the NRO built with
  `NOICON=1 ARCMOD=0`, the port's scripts and art, Mesa's shader cache made on a console with that NRO; `make_site.py
  <folder>` then makes the page and those files a site of their own, for its own repository and GitHub Pages). Nothing is
  uploaded. `node installer/test/build-node.mjs <KI Ultimate folder> <out.zip>` runs the same build in Node, and
  `installer/test/serve.mjs` with `test/browser.html` in a browser without the folder picker. Checked: `game.pak`,
  `arcade.pak` and the disk images byte for byte the same as `pack.py`'s, the skies the same once unpacked, the
  modules the same as `build.sh`'s; on the Switch the installer's NRO, modules and skies in fights and the closet
- `js/update.js` - Options › Updates on the Switch: the game's own update menus (check, install, repair, roll back, the
  notice at the main menu) work against the installer site's `release/` folder
  (`raw.githubusercontent.com/Thorhax/KI-Ultimate-NX-Installer/main/release/`, so that repository must be public;
  `native/update-url.txt` names another, for tests). `make_release.py` signs `manifest.json` (ECDSA P-256 over SHA-256,
  `manifest.json.sig`; `--key`, by default `installer-work/update-signing-key.pem` beside the repository, never in it) and
  the port checks that signature with the public key in `js/update.js`, then each file's SHA-256 and size. Files that differ
  from the release download into `native/update/stage/` while the game runs; as the port quits, `host.c` moves each into
  place (the one it replaces to `native/update/old/`, for Roll Back), and hbloader starts the new NRO. A failure puts back
  what was moved and says so at the next start. The NRO keeps its icon (the release one has none: the update takes the
  running NRO's). Saves, settings, arcade modules and custom packs are not touched, and shader cache files are only
  fetched when missing. A release for another game version or another `ARC_ABI` is not installed: the player runs the
  installer again. The release number is `NX_RELEASE` in `host.c`, shown as "1.0.4-beta NX 1" (`NX_RELEASE=<n> sh build.sh`
  with `host.c` touched: a test build of another number); `make_release.py` reads it from the NRO, and `--notes FILE` gives
  the patch notes the game shows. Checked on the Switch: NX 0 to NX 1 from a test server (the game restarted by itself on
  the new NRO and said so), then Roll Back; on the PC also Repair (a changed and a removed file), a tampered manifest, no
  server, a release for another game version, and a swap that fails
- controls and sound defaults: fight buttons default to Switch Style (Y light punch, X heavy punch, L and ZR medium punch;
  B light kick, A heavy kick, R and ZL medium kick); menus keep A to confirm and B to go back. A layout saved before is
  moved to it once (`nx.padLayout`; finisher and assist shortcuts on those buttons are cleared, so ZL / ZR no longer hold
  Ultra / Ultimate). Options › Controls Mapping draws the pad with Switch buttons whatever the preset. The Ultimate
  Announcer is Original unless Dad Fighter is picked
- `js/` - boot patches, browser stand-in, touch screen as the mouse (`touch.js`), check modes (`?stagecheck`, `?laycheck`
  (`&stylecold`: styles worked out from nothing too), `?arccheck`, `?dscheck`, `?shadercheck`); `&ftime=N` logs frames over N ms in parts
- recording mode (for trailers and bug reports): `&rec=NAME` records from the start, `&capture` lets a script start it
  (`nx.capture(true, NAME)`). Every picture is copied from the GPU and saved as JPEG (`&capq=N`, default 92) to
  `capture/NAME.<part>.mjpg` with `NAME.idx` (when each picture is shown), and the sound is mixed in step into `NAME.wav`.
  The game's clock leaves the recording time out, so the files play at full speed while the console runs at about a third
  of it
- display: Options > Display > Overlays (scanlines / CRT) is drawn over everything, fights included, but is off unless
  chosen (`kiu.videoEffect.nx`: the Switch's LCD and HD screens want the clear picture). The desert's heat spans the
  whole widescreen picture, without its rising bands (faint lines drifting up a clear picture); `?heatbands` draws
  them with soft edges, `?novfx`, `?heat43`, `?hardbands` give the game's own drawing. Options > Display > 4:3 Sides
  fills the bars beside a 4:3 fight with a soft, dimmed copy of the picture (blurred on the GPU by halving blits,
  `nx.backdrop`; `kiu.sidefill.nx`, Blurred unless set to Black; `?nofill`)
- fight HUD (`js/hud.js`): the shadow pips and Spinal's skulls come from the values the game builds their HTML from, so
  that HTML is never parsed in a fight (Spinal's skulls changed it every 4 frames: 42-44 fps on the Switch, now 54-58);
  `?pipsdom` reads them back from the page as before
- fight script (`js/boot.js` patches, each with a flag that turns it off): the fighters' per-step context reuses its
  functions instead of making new closures each call (`?ctxold`; 17% less time on the Switch), and the KI2 stage actors
  find each other by slot through an index instead of searching the list (`?propsold`; the Museum's 0.96 to 0.51 ms a
  step). The fight itself is unchanged: the same state hash either way. KI2 Fulgore's eye laser turns
  its 320 x 240 picture into RGBA in C instead of 76,800 pixels in script each frame (`?beamjs`): that was the Museum's
  90 ms frames
- fight sounds: the mirror-match pitch shifter is 5x faster (the same samples: the grain search works out the target once
  a grain and reads candidates from a float copy), sounds have a lane of their own ahead of pictures on the decode
  workers (`?nofastsnd`), and the preload runs 24 loads at a time instead of 6 (`?snd6`). Loading fighter audio on the
  Switch: a mirror match 3.0 to 1.1 s, other fights 0.75 to 0.63 s
- page layout (`js/page.js`, `paint.js`): a box laid out from inside another's layout keeps its last result when asked the same
  again, unless it has percentage padding or margins, which follow its container (`?laynested0`), and a script asking for one
  element's size, place or style lays out only that element and the fight's overlays, not the whole page (`?fulllayout`;
  `?laycheck` compares both ways). The results screen while the scores count up, on the Switch: 10.2 to 8.3 ms a paint,
  the slowest 52 to 41 ms
- weather: the Museum rolls full smoke in one fight in five, with random numbers of its own (not the fight's seed, so a seeded
  fight can come out smoky or clear). Each puff and ember went to the GPU on its own, 268 batches a frame; they now go in
  one (gl.js `quadMix_`: in a batch that changed to laid-over blending, the added quads are marked in flash.b and
  `sprite.frag` gives them alpha 0). The same quads in the same order give the same picture (`gfx_null.c` compared). Switch:
  full smoke 44 to 57.5 fps, the Helipad's light smoke 2.6 to 1.0 ms a frame (`?smokeold`)
- title: the disclaimer after Start (1536 x 1024 under the stage's contrast filter) was resized and toned in one ~90 ms
  frame; an image's first large picture is now made on a decode worker (`nx.pictureAsync`) and drawn when it is back, 5
  frames later on the Switch while it fades in (`?picnow`: in place). A frame of ~80 ms stayed, ~4.5 s after Start: one
  line of `native/log.txt`, written and flushed in place, waited for the SD card behind the reads of the arcade pack's
  index. The log is now written by a thread of its own every 200 ms (and the rest as the port quits; `?synclog`: in place),
  and the title runs at 60 fps after Start on the Switch
- loading: the packs' reads, measured on the card (`nx.workStats()`, "packs"): each read costs ~2.3 ms before its first byte
  and the card serves one at a time, so the 256 KB blocks stay (`&pakblock=KB` tries others: smaller blocks read fewer bytes
  but more often, and take longer). Reading through several files at once, or on a thread of its own, left a fight's load
  as long as before. How long a fight takes to start is mostly the game's own design: in Versus (and `?match` tests) the
  VS screen stays up for the Blitz code entry, 10 s from when it opens (`KIBlitz.SECONDS`, on unless turned off in the
  game); in the ladders the fight starts when both VS clips have played (15 frames a second: a KI2 clip ~7 s). On the
  Switch the loading behind them ends before that, or within a few tenths of a second of it
- loading freezes: the KI2 skies' parts needed at once are inflated on the decode workers (`nx.inflateAsync`;
  `?skyinflatenow`: in place), which took the Ship's 104 MB out of one 650 ms frame on the Switch (the VS clip standing
  still); the end of a fight's load (the World and its CPU, the training tools, the stage props) runs over three frames
  instead of one (`?loadsplit0`); and the collection a fight's start sets off has a frame of its own while the VS screen
  still shows. The Ship's load, Switch: slowest frame while the stage loads 650 to ~125 ms, the VS screen's last frame
  390 to ~280 ms (the match's start: its CPU, the pause menu's warm-up, the fight page's first layout). The VS logo's model
  (64 KB of text) is parsed once and kept, not again for each VS screen (`?logoparse`: each time; 15.6 ms on the PC; on the
  Switch the second VS screen's slow frames 494 to 423 ms in all). Tried and left out: the collection run as soon as the
  fight is loaded rather than as the VS clip ends (Switch: the 120-170 ms only moved), and Santa Jago's sweets read a frame
  late through a pixel buffer (no gain over the read at once: ~1 ms either way)
- ladder and fight start: the warm-up of the next opponent's art on the ladder screen (and the character select's) loads in
  parts of 500 pictures a frame apart, and Direct Stream remembers which art set each picture belongs to (`?warmparts0`,
  `?dsparse0`): on the PC, frames over 25 ms on the ladder screen 13-16 to 9 over four fights. The CPU opponent's arcade AI
  is made in a loading frame of its own, not in the frame where the VS screen gives way to the fight (`?aiearly0`: PC 30 to
  0.5 ms there, ~3x that on the Switch; the same fight, seeded hashes unchanged), and the pause menu's warm-up runs before the
  session's first fight only (`?pausewarmall`: before each)
- long sessions: 45 ladder fights in one session on the Switch (each won as it starts): the script heap stays at
  70-80 MB and ~200k objects, sound sits at its cap (~180 MB), and memory in use levels off at ~1.85 GB of the
  application's ~3.2 GB; what still grew late was the GPU texture blocks (16 MB each, 720 MB from fight 37 on: free space
  split between textures). Fight loads take as long at the 45th as at the first. A 12-fight trace of every texture made and
  freed (`KI_TEXTRACE=<file>` on the PC), replayed through the blocks with other placements (best fit, empty blocks given
  back, big pictures apart), changed little: the waste was in the pictures' own padding. deko3d gives a picture tiles of up
  to 16 GOBs (128 rows), so a 643-row picture took 768; `gfx_deko.c` now picks the tile height that pads least (`&tiles16`:
  deko3d's). Switch, the same 3-fight ladder: textures 486 to 373 MB for ~336 MB of pixels, blocks 32 to 25
- stock clocks (CPU 1020 MHz, GPU 768): a sweep of all 30 stages put KI1's at 51-58 fps and KI2's at 28-56. The Tiger
  Shrine ran at 4 fps: its Ultimate stage sky (Options > Display > Stage Sky, on by default) makes a mask of the sky for each
  of the stage's 794 camera views, a flood fill in script that took longer than a frame on the Switch, so the fight crawled
  for over a minute while they were made. The fill is now in C (host.c `skyMask`: the same rules, the same pixels; 0.34 ms
  a view against 21.7 on the PC, all 794 the same, `?skymaskjs`). The sky and its birds are drawn as two textures on the GPU
  instead of being put together in a 2D canvas at four times the arcade's size each frame (`?skyboxcanvas`); only the part of
  the birds' picture they are in is read and sent up (`?birdsfull`; `?birdcheck` counts drawn pixels outside the parts: none
  over 1800 frames); and three.js drew the birds' materials (transparent, double sided) in two passes by flipping their side
  and marking them changed, so it chose their programs again twice a frame each: they now draw through two fixed copies
  (`?notwins`). The same picture at the same step each way. On the Switch the stage went from 4 fps to 28-36; the birds still
  take ~10 ms a frame there (three.js ~6, their animation ~2, the read ~2), without them it runs at 53-60
- other fights at stock: the KI1 score lettering scan in C (`nx.scoreRows`, `?scorejs`), a stage's nearest camera view looked
  up once per camera position, the KI2 skies' scroll offsets worked out once per speed,
  opaque pictures sent up without the premultiply pass, the 15-bit colours turned into RGBA from one table. Seeded fights on
  8 stages: same hashes, the same pictures at the same step. Switch, one fight step and its drawing (each timed over
  1800 steps, in turn, one session): Glacius 22.2 to 20.0 ms, Spinal's Ship 22.0 to 21.0. That is still over a 60 fps frame (16.7 ms),
  so these stages take two steps a frame and show 30 fps (both steps fit, so the fight keeps its speed)
- the KI2 fights at stock, next: each stage prop's point through its camera projection in C (host.c `kiProj`: the same
  single-precision steps, 200,000 random points the same, `?kiprojjs`); the smoke props' movement and their per-step
  counters in C on their 256 bytes (`ki2Move` / `ki2Vertical` / `ki2SmokeTail`: the same integer steps, 300,000 random
  cases the same, `?ki2js`); the stage props' and particles' two-byte reads and their writes unrolled, the draw list's
  fields read straight from the bytes, no key scan when no key is held, the page style's name conversions remembered.
  Seeded fights on 9 stages: same hashes, the same pictures at the same step. Switch, stock clocks, one step and its
  drawing, in turn: Glacius 19.9 to 18.0-18.2 ms (33 to 42-43 fps), the Jungle 19.8 to 18.5 (35 to 42), Spinal's Ship
  21.0-23.4 to 19.7-20.0 (27-31 to 36-37). Still over 16.7 ms: at the stock 1020 MHz these stages don't hold 60 fps; at
  1785 MHz they did
- PC checks: `nx.shot()` saves the next frame as `js<n>.ppm` in `KI_SHOT_DIR`; `nx.workStats()` gives each job kind's time and
  the packs' reads
- `pack.py`, `sky.py`, `bake.py` - build the game pack, KI2 skies and baked art
- `rig/`, `sync.py`, `go.sh`, `quit.sh` - dev-console scripts (FTP login is read from a separate rig.env, never stored here)
- `third/` - QuickJS-ng (MIT), stb_image / stb_truetype / stb_vorbis (public domain / MIT), dr_wav / dr_flac / dr_mp3 (public domain / MIT-0)
- `thorhax_intro/` - the short Thorhax video at startup (the game loads behind it; any button skips it after 3 s), played with pl_mpeg (MIT)

## Custom fighters and stages
The game's custom packs work as on the PC: each folder of `switch/ki-ultimate/Custom Characters and Stages/` that holds a
`pack.json` is a pack (a fighter: its sprites, colours, portrait and sounds; a stage: `stage.json` and its pictures and
music), listed when the game starts. Copy the folders from the PC game's `Custom Characters and Stages` folder as they
are. The Santa Jago add-on is a Windows installer that builds its pack from your own Killer Instinct (2013) install: run
it on the PC, then copy its `Santa Jago` folder. Its sweets are a 3D effect (three.js, `Request` / `Headers` in
`js/env.js` for its model loader). Their picture, a 960 x 540 WebGL canvas made a texture each frame they fly, goes up as
the GL read gives it (premultiplied, as the game's textures are), not drawn into a 2D canvas and premultiplied again
(`?webgltexold`: as before): Switch, 11 to 7 ms a frame with sweets out (the Mesa 26 build: 7.5 to 3.7 ms). Most frames
only a few sweets fly, so only the part of the picture they cover is read and sent up, with the part the last upload had them
in (their three.js boxes through the effect's screen camera; a part over half the picture goes whole; `?sweetsfull`: whole
each frame; `?sweetscheck`: each part checked against a whole read, 0 pixels off on the PC and the Switch). Switch (Mesa 26),
the read and upload 2.74 to ~1.1 ms a frame with sweets out; Santa Jago on the Ship (KI2's heaviest stage here) 55.7 to
57.8-59.5 fps (KI2 Jago: 60). Stages whose picture is a 3D model show their preview picture, as fights here keep 2D stages.

## Build
- Switch: `sh build.sh` (devkitA64, libnx, deko3d; set `DEVKITPRO`) -> `out/ki-port.nro`. The WebGL scenes' OpenGL ES comes
  from a Switch Mesa 26 SDK (Gallium nvc0; Zink on NVK), with the shader cache above: `MESA_SDK=<the SDK's portlibs/switch
  folder>`, by default `./mesa26` (a folder or link; ignored by git). The NRO is ~21 MB. `elf_stubs.c` stands in for libelf,
  which only the SDK's Vulkan driver's CUDA module loader uses. The arcade modules go to `out/arc_ki1.bin` / `out/arc_ki2.bin`
  (Clang and LLD for AArch64, `CLANG=`, `LLD=`; copy them to `native/` on the SD); `ARCMOD=0`: not made. `NOICON=1`: an
  NRO without the icon (the release one: the installer adds an icon drawn from the player's files)
- Switch with the toolchain's Mesa 20.1 (no shader cache, ~12 MB): `MESA=20 sh build.sh`
- PC test build: `sh pc.sh "<query>" <frames> <timeout>`

## Personal options
`native/personal.js`, when present, runs at start-up: it is for a personal build only and is not in this repository
(`personal/` is ignored). While it is there, the port signs nothing, so no scores go to the public leaderboards and no
rift results are sent. Public builds have normal progression.

## Third-party code linked
QuickJS-ng (MIT), stb (public domain / MIT), dr_libs (public domain / MIT-0), libwebp (BSD-3-Clause), libopus
(BSD-3-Clause); in the Switch build also libnx (ISC), deko3d (zlib), Mesa (MIT; EGL / OpenGL ES with its nouveau
driver and libdrm_nouveau), mbedTLS (Apache-2.0), libjpeg-turbo (BSD-3-Clause / IJG, recording mode), zlib (zlib) and
pl_mpeg (MIT, the startup intro's video);
in the Mesa 26 build Mesa 26 (MIT) with its util libraries, BLAKE3 (CC0 / Apache-2.0), Expat (MIT) and Zstandard
(BSD-3-Clause) in place of Mesa 20.1 and libdrm_nouveau; in the PC test build OpenSSL (Apache-2.0) and the system's EGL /
OpenGL ES. The installer page runs Clang and LLD from LLVM (Apache-2.0 WITH LLVM-exception) built for WebAssembly after
YoWASP's build (ISC) with wasi-sdk (wasi-libc: MIT / Apache-2.0); see `installer/NOTICES.txt`.

Sound files the port reads: WAV, Ogg Vorbis, Ogg Opus, WebM Opus, FLAC and MP3. Not read: AAC (.m4a) and video
(the game's two video stages are not in its data; a video stage made in the Stage Editor does not load).
