// serve.mjs: the installer's build run in a real browser, for testing (test/browser.html): this server gives the page the
// installer's files, a KI Ultimate folder from disk (in place of the folder picker) and takes the zip it makes.
//   node installer/test/serve.mjs <KI Ultimate folder> <out.zip> [port, default 8771]
// then open http://127.0.0.1:<port>/test/browser.html (?stubarc: the modules from ../out/ in place of Clang). Ends when the page is done.
import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path'; import { fileURLToPath } from 'node:url';
const here = path.dirname(fileURLToPath(import.meta.url)), INST = path.join(here, '..'), PORT_DIR = path.join(INST, '..');
const [ROOT, OUT, port = '8771'] = process.argv.slice(2);
if (!ROOT || !OUT) { console.error('node serve.mjs <KI Ultimate folder> <out.zip> [port]'); process.exit(1); }
const types = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.json': 'application/json', '.wasm': 'application/wasm', '.h': 'text/plain' };
const inside = (base, p) => { const r = path.resolve(base, '.' + path.sep + p); if (r !== base && !r.startsWith(base + path.sep)) throw new Error('outside'); return r; };
const out = fs.openSync(OUT, 'w'); let outBytes = 0;
const body = (req) => new Promise((ok) => { const parts = []; req.on('data', (c) => parts.push(c)); req.on('end', () => ok(Buffer.concat(parts))); });
http.createServer(async (req, res) => {
  const u = new URL(req.url, 'http://x'), p = decodeURIComponent(u.pathname);
  try {
    if (p === '/src-list') { const d = inside(ROOT, u.searchParams.get('p'));
      const l = fs.readdirSync(d, { withFileTypes: true }).map((e) => { const st = fs.statSync(path.join(d, e.name)); return { name: e.name, dir: st.isDirectory(), size: st.isFile() ? st.size : 0 }; });
      res.writeHead(200, { 'content-type': 'application/json' }); return res.end(JSON.stringify(l)); }
    if (p === '/src-stat') { let st = null; try { st = fs.statSync(inside(ROOT, u.searchParams.get('p'))); } catch {}
      res.writeHead(200, { 'content-type': 'application/json' }); return res.end(JSON.stringify({ file: !!st?.isFile(), dir: !!st?.isDirectory(), size: st?.size || 0 })); }
    if (p.startsWith('/src/')) { const f = inside(ROOT, p.slice(5)); res.writeHead(200, { 'content-length': fs.statSync(f).size }); return fs.createReadStream(f).pipe(res); }
    if (p.startsWith('/stub/')) { const f = path.join(PORT_DIR, 'out', path.basename(p)); res.writeHead(200); return fs.createReadStream(f).pipe(res); }
    if (p === '/out' && req.method === 'POST') { const b = await body(req); fs.writeSync(out, b); outBytes += b.length; res.writeHead(200); return res.end(); }
    if (p === '/log' && req.method === 'POST') { console.log((await body(req)).toString()); res.writeHead(200); return res.end(); }
    if (p === '/done' && req.method === 'POST') { const t = (await body(req)).toString(); fs.closeSync(out); console.log('DONE ' + t + ' (' + outBytes + ' bytes written)'); res.writeHead(200); res.end(); setTimeout(() => process.exit(0), 200); return; }
    const f = inside(INST, p.endsWith('/') ? p + 'index.html' : p);
    res.writeHead(200, { 'content-type': types[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' }); fs.createReadStream(f).on('error', () => res.end()).pipe(res);
  } catch (e) { res.writeHead(404); res.end(String(e.message)); }
}).listen(+port, '127.0.0.1', () => console.log('serving on http://127.0.0.1:' + port + '/test/browser.html'));
