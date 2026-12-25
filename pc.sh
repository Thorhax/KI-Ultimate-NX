#!/bin/sh
# pc.sh <query> <frames> [seconds]: builds and runs the port headless on the PC (no picture)
cd "$(dirname "$0")"; gcc -O2 -ffp-contract=off -g -w -Wimplicit-function-declaration -D_GNU_SOURCE -Ithird/quickjs -I. host.c audio.c mips.c arc.c net.c crypto.c gles.c gfx_null.c out/pc_*.o -lm -lpthread -lz -lssl -lcrypto -lEGL -lGLESv2 /usr/lib/x86_64-linux-gnu/libwebp.so.7 /usr/lib/x86_64-linux-gnu/libopus.so.0 -o out/ki-port || exit 1
R=${KI_ROOT:-/tmp/claude-0/s/825964153671/scratchpad/root}
timeout -s KILL ${3:-60} out/ki-port $R "$1" $2 > $R/out.txt 2>&1; echo "exit $?"
grep -v '^404' $R/out.txt | cut -c1-${WIDE:-420}
