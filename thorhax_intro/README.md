# Thorhax intro

The short video Thorhax ports show at startup. The port loads behind it. The first 3 seconds cannot be skipped; after
that any button (A, B, X, Y, +, -, L, R, ZL, ZR) ends it, and - and + held together end it at any time. There is no
setting to turn it off (test runs: a file `intro_off.txt` in `switch/ki-ultimate/`, or `nointro` in
`native/query.txt`). It does not play when the port starts itself again (an update, or the game's own reload).

| File | Contents |
|---|---|
| `thorhax_intro.h`, `thorhax_intro.cpp` | The player: a decode thread on core 1 and a player thread on core 2, frames shown at the audio clock on a linear libnx framebuffer, the sound through audout |
| `thorhax_intro.mpg`, `thorhax_intro.pcm` | The video (MPEG-1, 1280x720) and its sound (raw 48 kHz stereo s16), linked into the executable |
| `make_intro.sh` | Makes both from a source video with FFmpeg |
| `pl_mpeg.h`, `pl_mpeg_impl.cpp` | [pl_mpeg](https://github.com/phoboslab/pl_mpeg) (MIT, unmodified), the MPEG-1 decoder |

The same module as the other Thorhax ports (the C interface of SM3DL-nx's copy).

## How it fits this port

`host.c`'s `main` calls `thorhax_intro_start()` before the graphics are made. Until `thorhax_intro_playing()` is 0:

- the deko3d swapchain is not made (`gfx_init` leaves it out; the window is the intro's), so nothing is presented;
- audout is not opened for the game's sound (`audio_init` waits);
- the game loads its scripts, then is held just before its first frame (anything that needs the screen earlier waits
  for the intro too, in `gfx_deko.c`'s `need_target`);
- no buttons reach the game afterwards until all are released, so the button that skipped the intro does nothing more.

`build.sh` compiles it and gives the player the folder's path (`THORHAX_INTRO_DIR`) for the two `.incbin` lines.
