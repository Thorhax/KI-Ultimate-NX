# KI Ultimate for Nintendo Switch (native port)

A native Switch homebrew port of [KI Ultimate](https://github.com/BranchUnknown/ki-ultimate) (MIT): the game's own
JavaScript runs on QuickJS-ng, a small browser stand-in (`js/env.js`, `js/page.js`, `js/paint.js`) lays out and draws
its pages, and deko3d draws at 720p. Hot loops (software stages, Direct Stream art, the KI1/KI2 arcade CPU) are in C.

**Not included:** game data, built packs and anything made from the arcade ROMs. `out/` is ignored: `build.sh`
generates `out/arc_ki1.c` / `out/arc_ki2.c` from your own data build, so the NRO it makes is for personal use only.

## Layout
- `host.c` - QuickJS host, packs, compiled-script cache (`native/qbc.bin`), timing, input, sound glue
- `gfx_deko.c` / `gfx_null.c` - deko3d renderer / headless PC renderer for tests
- `stage.h`, `paint.h`, `arc.c`, `arc.h`, `mips.c` - C speed-ups (stages, page painter, arcade CPU)
- `arcgen.js` - turns the game's generated arcade program into C
- `js/` - boot patches, browser stand-in, check modes (`?stagecheck`, `?laycheck`, `?arccheck`, `?dscheck`)
- `pack.py`, `sky.py`, `bake.py` - build the game pack, KI2 skies and baked art
- `rig/`, `sync.py`, `go.sh`, `quit.sh` - dev-console scripts (FTP login is read from a separate rig.env, never stored here)
- `third/` - QuickJS-ng (MIT), stb_image / stb_truetype / stb_vorbis (public domain / MIT)

## Build
- Switch: `sh build.sh` (devkitA64, libnx, deko3d; set `DEVKITPRO`) -> `out/ki-port.nro`
- PC test build: `sh pc.sh "<query>" <frames> <timeout>`
