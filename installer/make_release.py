#!/usr/bin/env python3
"""make_release.py: installer/release/, what the installer page serves besides itself. Only the port's own files and
third-party programs: nothing made from the game or its ROMs (the page makes that in the player's browser).
  ki-port.nro       the release NRO: `NOICON=1 ARCMOD=0 sh build.sh` (no icon: the page makes one; no arcade code)
  files/...         the port's scripts, art and fonts as they go to sdmc:/switch/ki-ultimate/native/
  glcache/...       Mesa's shader cache for the 3D scenes, made on a console with this NRO (--glcache <folder>)
  llvm.wasm         Clang and LLD for WebAssembly, AArch64 (installer-work/build-clang-wasm.sh; --clang <file>)
  arc.h, arcgen.js, arcmod.js   what the page compiles the arcade modules with
  manifest.json     versions, and every file with its size and SHA-256
usage: python3 installer/make_release.py --clang <llvm.wasm> [--glcache <native/glcache folder>] [--nro out/ki-port.nro]"""
import argparse, hashlib, json, os, re, shutil, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__)); port = os.path.dirname(here); rel = os.path.join(here, 'release')
ap = argparse.ArgumentParser(); ap.add_argument('--clang', required=True); ap.add_argument('--glcache'); ap.add_argument('--nro', default=os.path.join(port, 'out/ki-port.nro'))
ap.add_argument('--game', default=os.path.join(port, '../../pc/ki-ultimate'))
ap.add_argument('--llvm-src', default=os.path.join(port, '../../installer-work/llvm-src'))
a = ap.parse_args()

def sha(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''): h.update(b)
    return h.hexdigest()

# the NRO must have no arcade code and no icon
nro = open(a.nro, 'rb').read(); n = int.from_bytes(nro[0x18:0x1c], 'little'); icon = int.from_bytes(nro[n + 16:n + 24], 'little')
if icon: sys.exit('the NRO has an icon: build it with NOICON=1 ARCMOD=0 sh build.sh')
elf = os.path.splitext(a.nro)[0] + '.elf'
if os.path.exists(elf) and b'arc_ki1_blocks' in open(elf, 'rb').read(): sys.exit('the NRO has the arcade blocks linked in')
version = json.load(open(os.path.join(a.game, 'version.json')))['version']

if os.path.isdir(rel): shutil.rmtree(rel)
os.makedirs(rel)
files = []
def add(src, path):   # path: under switch/ki-ultimate/
    dst = os.path.join(rel, 'files', path); os.makedirs(os.path.dirname(dst), exist_ok=True); shutil.copyfile(src, dst)
    files.append({'path': path, 'src': 'files/' + path, 'size': os.path.getsize(dst), 'sha256': sha(dst)})
tracked = subprocess.run(['git', '-C', port, 'ls-files', 'js', 'art', 'font.ttf', 'symbols.ttf'], capture_output=True, text=True, check=True).stdout.split()
for t in sorted(tracked):
    add(os.path.join(port, t), 'native/' + (t[3:] if t.startswith('js/') else t))
if a.glcache:
    for d, _, fs in sorted(os.walk(a.glcache)):
        for f in sorted(fs):
            p = os.path.join(d, f); add(p, 'native/glcache/' + os.path.relpath(p, a.glcache).replace(os.sep, '/'))
shutil.copyfile(a.nro, os.path.join(rel, 'ki-port.nro'))
shutil.copyfile(a.clang, os.path.join(rel, 'llvm.wasm'))
for f in ('arc.h', 'arcgen.js', 'arcmod.js'): shutil.copyfile(os.path.join(port, f), os.path.join(rel, f))
os.makedirs(os.path.join(rel, 'licenses'))
for p in ('llvm', 'clang', 'lld'): shutil.copyfile(os.path.join(a.llvm_src, p, 'LICENSE.TXT'), os.path.join(rel, 'licenses', p.upper() + '-LICENSE.txt'))
shutil.copyfile(os.path.join(here, 'NOTICES.txt'), os.path.join(rel, 'NOTICES.txt'))
abi = int(re.search(r'#define ARC_ABI (\d+)', open(os.path.join(port, 'arc.h')).read()).group(1))
m = {'game_version': version, 'port_version': version, 'arc_abi': abi, 'nro': 'ki-port.nro', 'nro_sha256': sha(a.nro),
     'clang': 'llvm.wasm', 'clang_size': os.path.getsize(a.clang), 'files': files}
json.dump(m, open(os.path.join(rel, 'manifest.json'), 'w'), indent=1)
print('release:', len(files), 'files,', sum(f['size'] for f in files) >> 10, 'KB; NRO', len(nro) >> 20, 'MB; clang', os.path.getsize(a.clang) >> 20, 'MB; game', version)
