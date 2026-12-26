// build-node.mjs: the installer's build (lib/build.js) run in Node, for testing: the same code as in the browser, with the
// folders read from disk and the zip written to a file.
//   node installer/test/build-node.mjs <KI Ultimate folder (holds ki-ultimate and ki-arcade)> <out.zip> [--icon <jpeg>] [--native-clang]
// --native-clang: the arcade modules with the PC's clang / ld.lld (quicker) in place of release/llvm.wasm
import fs from 'node:fs'; import os from 'node:os'; import path from 'node:path'; import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
const here = path.dirname(fileURLToPath(import.meta.url)), R = path.join(here, '..', 'release');
const args = process.argv.slice(2), opt = (k) => { const i = args.indexOf(k); return i < 0 ? null : args[i + 1]; };
const [ROOT, OUT] = args;
if (!ROOT || !OUT) { console.error('node build-node.mjs <KI Ultimate folder> <out.zip> [--icon <jpeg>] [--native-clang]'); process.exit(1); }
await import(path.join(R, 'arcgen.js')); await import(path.join(R, 'arcmod.js'));
const { check, build } = await import('../lib/build.js');
const { compileArc, FLAGS, LINK } = await import('../lib/arcbuild.js');

const real = (p) => path.join(ROOT, p);
const st = (p) => { try { return fs.statSync(real(p)); } catch { return null; } };
const src = {
  list: async (p) => fs.readdirSync(real(p), { withFileTypes: true }).map((e) => ({ name: e.name, dir: e.isDirectory() || (e.isSymbolicLink() && fs.statSync(path.join(real(p), e.name)).isDirectory()) })),
  isFile: async (p) => !!st(p)?.isFile(), isDir: async (p) => !!st(p)?.isDirectory(), size: async (p) => st(p).size,
  bytes: async (p) => new Uint8Array(fs.readFileSync(real(p))),
  stream: async function* (p) { const fd = fs.openSync(real(p), 'r'); try { const b = Buffer.allocUnsafe(4 << 20); for (;;) { const n = fs.readSync(fd, b, 0, b.length, null); if (!n) break; yield new Uint8Array(b.subarray(0, n)); } } finally { fs.closeSync(fd); } },
};
const manifest = JSON.parse(fs.readFileSync(path.join(R, 'manifest.json'), 'utf8'));
const rel = { manifest, bytes: async (p) => new Uint8Array(fs.readFileSync(path.join(R, p))) };
const fd = fs.openSync(OUT, 'w'); const sink = { write: async (b) => { fs.writeSync(fd, b); }, close: async () => fs.closeSync(fd) };
const arcH = fs.readFileSync(path.join(R, 'arc.h'), 'utf8');
let clang = null;
const makeArc = async (g, c) => {
  let so;
  if (args.includes('--native-clang')) {
    const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'arcb-')); fs.writeFileSync(path.join(tmp, 'arc.h'), arcH); fs.writeFileSync(path.join(tmp, 'a.c'), c);
    execFileSync('clang', [...FLAGS, '-I' + tmp, '-c', path.join(tmp, 'a.c'), '-o', path.join(tmp, 'a.o')]);
    execFileSync('ld.lld', [...LINK, '-o', path.join(tmp, 'a.so'), path.join(tmp, 'a.o')]);
    so = fs.readFileSync(path.join(tmp, 'a.so')); fs.rmSync(tmp, { recursive: true });
  } else {
    clang ||= await WebAssembly.compile(fs.readFileSync(path.join(R, manifest.clang)));
    so = await compileArc(clang, g, c, arcH, (t) => console.log(t));
  }
  return globalThis.arcModule(so, g);
};
const icon = opt('--icon') ? new Uint8Array(fs.readFileSync(opt('--icon'))) : null;
const c = await check(src, rel); if (!c.ok) { console.error(c.problems.join('\n')); process.exit(2); }
let last = 0;
await build(src, rel, sink, { makeArc, makeIcon: icon ? async () => icon : null, log: (t) => console.log(t),
  progress: (d, t, w) => { const now = Date.now(); if (now - last > 5000) { last = now; console.log(`  ${(100 * d / t).toFixed(0)}% ${w}`); } } });
