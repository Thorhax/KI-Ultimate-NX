#!/usr/bin/env python3
"""make_windows.py: installer/release/windows.json and windows.json.sig, what the Windows setup program
(installer/windows/Setup.cs) downloads from the installer's repository: the packager (lib/), every file of installer/release/,
and which KI Ultimate setup it runs (the game version the release is made for, pinned by its SHA-256, downloaded by the
program from BranchUnknown/ki-ultimate's GitHub release). Signed like manifest.json (ECDSA P-256, base64 r || s) with the
same key, which the program checks.
Run it after make_release.py (which empties installer/release/) and before make_site.py.
usage: python3 installer/make_windows.py --upstream <KI.Ultimate.Setup.exe of that version> [--key <pem>]"""
import argparse, base64, hashlib, json, os, sys

here = os.path.dirname(os.path.abspath(__file__)); port = os.path.dirname(here); rel = os.path.join(here, 'release')
ap = argparse.ArgumentParser(); ap.add_argument('--upstream', required=True)
ap.add_argument('--key', default=os.path.join(port, '../../installer-work/update-signing-key.pem'))
a = ap.parse_args()

def sha(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''): h.update(b)
    return h.hexdigest()

if not os.path.isfile(os.path.join(rel, 'manifest.json')): sys.exit('no installer/release: run make_release.py first')
if not os.path.exists(a.key): sys.exit('no signing key at ' + a.key)
m = json.load(open(os.path.join(rel, 'manifest.json'), encoding='utf-8'))
v = m['game_version']
up = open(a.upstream, 'rb').read()
if not up.startswith(b'MZ') or b'p\x00r\x00i\x00v\x00a\x00t\x00e\x00r\x00u\x00n\x00t\x00i\x00m\x00e' not in up:
    sys.exit(a.upstream + ': not a KI Ultimate setup with the /silent options')

files = []
for f in sorted(os.listdir(os.path.join(here, 'lib'))):
    if f.endswith(('.js', '.mjs')): p = os.path.join(here, 'lib', f); files.append({'path': 'lib/' + f, 'size': os.path.getsize(p), 'sha256': sha(p)})
for d, _, fs in sorted(os.walk(rel)):
    for f in sorted(fs):
        if f.startswith('windows.json'): continue
        p = os.path.join(d, f); r = os.path.relpath(p, rel).replace(os.sep, '/')
        files.append({'path': 'release/' + r, 'size': os.path.getsize(p), 'sha256': sha(p)})
w = {'format': 1, 'game_version': v, 'port_version': m['port_version'], 'port_release': m['port_release'], 'date': m['date'],
     'upstream': {'version': v, 'url': 'https://github.com/BranchUnknown/ki-ultimate/releases/download/v' + v + '/KI.Ultimate.Setup.exe',
                  'size': len(up), 'sha256': hashlib.sha256(up).hexdigest()},
     'files': files}
body = json.dumps(w, indent=1).encode()
open(os.path.join(rel, 'windows.json'), 'wb').write(body)
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils
key = serialization.load_pem_private_key(open(a.key, 'rb').read(), None)
r, s_ = utils.decode_dss_signature(key.sign(body, ec.ECDSA(hashes.SHA256())))
key.public_key().verify(utils.encode_dss_signature(r, s_), body, ec.ECDSA(hashes.SHA256()))
open(os.path.join(rel, 'windows.json.sig'), 'w').write(base64.b64encode(r.to_bytes(32, 'big') + s_.to_bytes(32, 'big')).decode() + '\n')
print('windows.json (signed): KI Ultimate', v, 'setup', w['upstream']['sha256'][:16], '|', len(files), 'files,',
      sum(f['size'] for f in files) >> 20, 'MB | port', m['port_version'])
