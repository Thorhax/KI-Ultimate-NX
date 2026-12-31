#!/bin/sh
# Builds ki-port.nro (deko3d). DEVKITPRO defaults to the toolchain of the Shaolin Monks port.
set -e; cd "$(dirname "$0")"
export DEVKITPRO=${DEVKITPRO:-/root/tmp/claudecode/switch-claude/shaolinmonks/work/devkitpro}
B=$DEVKITPRO/devkitA64/bin; PATH=$DEVKITPRO/tools/bin:$PATH; A="${GPU_TRACE:+-DGPU_TRACE} -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE"
mkdir -p out/nx out/romfs
[ out/romfs/sprite_frag.dksh -nt shaders/sprite.frag ] || uam -s frag -o out/romfs/sprite_frag.dksh shaders/sprite.frag
[ out/romfs/sprite_vert.dksh -nt shaders/sprite.vert ] || uam -s vert -o out/romfs/sprite_vert.dksh shaders/sprite.vert
# The arcade programs are not in the NRO (it holds nothing made from the ROMs): each is a module of its own, native/arc_kiN.bin,
# made from the player's own files by the installer page, or here for a personal build: arcgen.js (from this machine's data
# build) -> C -> clang + ld.lld (AArch64, as the installer's compiler) -> arcmod.js -> out/arc_kiN.bin. ARCMOD=0: not made.
# CLANG / LLD: the compilers (by default clang and ld.lld on the PATH); ARCFLAGS must stay as the installer's (installer/lib/arcbuild.js)
ARCFLAGS="--target=aarch64-none-elf -mcpu=cortex-a57 -O2 -fPIC -ffp-contract=off -fno-math-errno -fno-strict-aliasing -ffreestanding -DARC_MODULE -w"
K=../../pc/ki-ultimate; rm -f out/nx/arc_ki1.o out/nx/arc_ki2.o
if [ "$ARCMOD" != 0 ]; then mkdir -p out/mod; for g in ki1 ki2; do (
  [ out/arc_$g.c -nt arcgen.js ] && [ out/arc_$g.c -nt $K/js/engine/gen/$g.js ] && [ out/arc_$g.c -nt $K/js/engine/gen/ai-$g.js ] || node arcgen.js $g $K out/arc_$g.c
  [ out/arc_$g.bin -nt out/arc_$g.c ] && [ out/arc_$g.bin -nt arc.h ] && [ out/arc_$g.bin -nt arcmod.js ] || { ${CLANG:-clang} $ARCFLAGS -I. -c out/arc_$g.c -o out/mod/arc_$g.o &&
    ${LLD:-ld.lld} -shared --hash-style=sysv -z norelro -z max-page-size=4096 -o out/mod/arc_$g.so out/mod/arc_$g.o && node arcmod.js out/mod/arc_$g.so $g out/arc_$g.bin; } ) & done; fi
for f in host.c audio.c mips.c arc.c net.c crypto.c gles.c gfx_deko.c third/quickjs/quickjs.c third/quickjs/dtoa.c third/quickjs/libregexp.c third/quickjs/libunicode.c; do o=out/nx/$(basename $f .c).o
  [ $o -nt $f ] && [ $o -nt gfx.h ] && [ $o -nt audio.h ] && [ $o -nt mips.h ] && [ $o -nt arc.h ] && [ $o -nt paint.h ] && [ $o -nt stage.h ] && [ $o -nt net.h ] && [ $o -nt crypto.h ] && [ $o -nt gles.h ] || $B/aarch64-none-elf-gcc $A -O3 -ffp-contract=off -w -Werror=implicit-function-declaration -Werror=incompatible-pointer-types -ffunction-sections -D__SWITCH__ -D_GNU_SOURCE -DQUICKJS_NG_BUILD ${NX_RELEASE:+-DNX_RELEASE=$NX_RELEASE} -Ithird/quickjs -I. -I$DEVKITPRO/libnx/include -I$DEVKITPRO/portlibs/switch/include -c $f -o $o; done
# The Thorhax intro (thorhax_intro/README.md): its video and sound are linked in with .incbin from that folder
for f in thorhax_intro pl_mpeg_impl; do o=out/nx/$f.o
  [ $o -nt thorhax_intro/$f.cpp ] && [ $o -nt thorhax_intro/thorhax_intro.h ] && [ $o -nt thorhax_intro/thorhax_intro.mpg ] && [ $o -nt thorhax_intro/thorhax_intro.pcm ] ||
    $B/aarch64-none-elf-g++ $A -O2 -std=c++17 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -w -D__SWITCH__ -I$DEVKITPRO/libnx/include -DTHORHAX_INTRO_DIR="\"$PWD/thorhax_intro\"" -c thorhax_intro/$f.cpp -o $o; done
# The WebGL scenes' OpenGL ES comes from a Switch Mesa 26 SDK (Gallium nvc0; Zink on NVK with &gldriver=zink), which keeps
# compiled shaders in native/glcache between sessions: MESA_SDK=<the SDK's portlibs/switch folder>, by default ./mesa26 (a
# folder or link, ignored by git). MESA=20: the toolchain's Mesa 20.1 and libdrm_nouveau instead (no shader cache, an NRO half
# the size). elf_stubs.c stands in for libelf, which only the SDK's Vulkan driver's CUDA module loader would use
OBJ="out/nx/*.o"; GL="-lEGL -lGLESv2 -lglapi -ldrm_nouveau -lz -lstdc++ -lnx -lm"; ML=
if [ "$MESA" != 20 ]; then M=${MESA_SDK:-mesa26}; [ -f $M/include/EGL/egl.h ] && [ -f $M/lib/libEGL.a ] || { echo "no Mesa 26 SDK in $M (include/EGL/egl.h, lib/libEGL.a): set MESA_SDK=<its portlibs/switch folder>, or MESA=20 for the toolchain's Mesa 20.1"; exit 1; }; mkdir -p out/nx26
  [ out/nx26/gles.o -nt gles.c ] && [ out/nx26/gles.o -nt gles.h ] && [ out/nx26/gles.o -nt $M/lib/libEGL.a ] || $B/aarch64-none-elf-gcc $A -O3 -ffp-contract=off -w -Werror=implicit-function-declaration -ffunction-sections -D__SWITCH__ -D_GNU_SOURCE -DQUICKJS_NG_BUILD ${NX_RELEASE:+-DNX_RELEASE=$NX_RELEASE} -Ithird/quickjs -I$M/include -I. -I$DEVKITPRO/libnx/include -I$DEVKITPRO/portlibs/switch/include -c gles.c -o out/nx26/gles.o
  [ out/nx26/elf_stubs.o -nt elf_stubs.c ] || $B/aarch64-none-elf-gcc $A -O2 -c elf_stubs.c -o out/nx26/elf_stubs.o
  [ out/nx26/libvulkan.a -nt $M/lib/libvulkan.a ] || { cp $M/lib/libvulkan.a out/nx26/libvulkan.a; $B/aarch64-none-elf-ranlib out/nx26/libvulkan.a; }
  OBJ="$(ls out/nx/*.o | grep -v '/gles\.o$') out/nx26/gles.o out/nx26/elf_stubs.o"; ML="-L$M/lib"
  GL="-Wl,--start-group -lEGL -lGLESv2 -lglapi -lmesa_util -lmesa_util_c11 -lmesa_util_simd -lblake3 -lxmlconfig out/nx26/libvulkan.a -lexpat -lzstd -lz -lstdc++ -lnx -lm -Wl,--end-group -pthread -Wl,--allow-multiple-definition -Wl,--no-relax"; fi
$B/aarch64-none-elf-gcc -specs=$DEVKITPRO/libnx/switch.specs $A -Wl,--gc-sections $OBJ -L$DEVKITPRO/libnx/lib $ML -L$DEVKITPRO/portlibs/switch/lib -ldeko3d${DK_DEBUG:+d} -lmbedcrypto -lwebp -lopus -lturbojpeg $GL -o out/ki-port.elf
# the homebrew menu: KI Ultimate NX by Thorhax, version = the game release it runs (its version.json)
VER=$(sed -n 's/.*"version": *"\([^"]*\)".*/\1/p' $K/version.json | head -1); [ -n "$VER" ] || { echo "no version in $K/version.json"; exit 1; }
nacptool --create "KI Ultimate NX" "Thorhax" "$VER" out/ki-port.nacp
# the icon: the title screen's finished logo (256x256), made locally from a render of the game (not in git: game art)
# NOICON=1: none (the release NRO: the installer page puts in one made from the player's own files)
ICON=; [ -f art/icon.jpg ] && [ "$NOICON" != 1 ] && ICON=--icon=art/icon.jpg
elf2nro out/ki-port.elf out/ki-port.nro $ICON --nacp=out/ki-port.nacp --romfsdir=out/romfs; ls -l out/ki-port.nro
wait; [ "$ARCMOD" = 0 ] || for g in ki1 ki2; do [ out/arc_$g.bin -nt out/arc_$g.c ] && ls -l out/arc_$g.bin || { echo "the $g module was not made (clang and ld.lld for AArch64?)"; exit 1; }; done
