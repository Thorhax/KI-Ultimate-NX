// overrides.js: after the game's scripts, before main.js. The loops below visit all 76800 arcade pixels in script; the host
// does the same in C (host.c). Everything else in these functions is the game's.
(() => {
'use strict';
// the same pitch shift, done in C on a worker (audio.c); kept per sound as the game does
const shifted = new WeakMap(); KIDCS.pitched = (ctx, buf, ratio) => { let m = shifted.get(buf); if (!m) shifted.set(buf, m = new Map()); let b = m.get(ratio); if (!b) m.set(ratio, b = pitched_(buf, ratio)); return b; };
const M = KINativeStageMotion, STRIDE = 153840;
function frames(buffer) {
  const bytes = new Uint8Array(buffer), count = new DataView(buffer).getUint32(4, true), out = [];
  if (String.fromCharCode(...bytes.subarray(0, 4)) !== 'KIMC') throw Error('Invalid stage camera pack'); if (bytes.length !== 8 + count * STRIDE) throw Error('Truncated stage camera pack');
  for (let i = 0; i < count; i++) { const at = 8 + i * STRIDE, p = new Uint16Array(buffer, at + 240, 76800); if (i) nx.motion(p, out[i - 1], new Int8Array(buffer, at, 240)); out.push(p); } return out;
}
// the KI2 skies: up to 94 MB of gzipped JSON each, repacked by sky.py into native/sky/<stage>.bin
const VIEW = { H: Uint16Array, i: Int32Array, I: Uint32Array, B: Uint8Array };
// the .bin is read on a worker thread (?syncsky: in place, in one frame)
globalThis.skyFile_ = async (url) => { const m = /kinst2\/stages\/(\d+)\/sky(?:-symbolic)?\.json\.gz$/.exec(url), b = m && (/syncsky/.test(nx.query) ? nx.read(`native/sky/${m[1]}.bin`) : await readAsync_(`native/sky/${m[1]}.bin`)); if (!b) return null; const n = new DataView(b).getUint32(4, true), h = JSON.parse(nx.text(new Uint8Array(b, 8, n))), top = 8 + n;
  const part = ([t, at, z, u]) => { const T = VIEW[t]; return z === u ? new T(b, top + at, u / T.BYTES_PER_ELEMENT | 0) : new T(nx.inflate(b, top + at, z, u), 0, u / T.BYTES_PER_ELEMENT | 0); };
  for (const k in h) if (k !== 'frames' && Array.isArray(h[k])) h[k] = part(h[k]);
  const near = [], open = (f) => { if (near.includes(f)) return f.open_; if (near.length > 7) near.shift().open_ = null; near.push(f); return f.open_ = { base: part(f.b), spans: part(f.s) }; };   // the cameras last shown stay unpacked
  h.frames = h.frames.map((f) => f.base ? { index: f.index, part_: true, b: f.base, s: f.spans, open_: null, get base() { return open(this).base; }, get spans() { return open(this).spans; } } : f.map ? { index: f.index, part_: true, map: part(f.map) } : { index: f.index, plan: part(f.plan) }); return h; };
globalThis.skyFileCheck_ = async (s, url, old) => { const o = await old(url), same = (a, b) => a.length === b.length && nx.differ(a, b) === -1; let bad = 0, n = 0; for (const k of ['sky', 'nodes', 'tiles', 'animated', 'literals', 'blocks', 'blockOffsets', 'commands']) if (o[k]?.length) { n++; if (!same(o[k], s[k])) bad++; } for (const [i, f] of o.frames) { const g = s.frames.get(i); for (const [p, q] of f.base ? [[f.base, g.base], [f.spans, g.spans]] : [[f, g]]) { n++; if (!same(p, q)) bad++; } } nx.print(`sky file ${url}: ${n} parts compared, ${bad} different; period ${o.period} ${s.period}, step ${o.cameraStep} ${s.cameraStep}, ${o.frames.size} ${s.frames.size} cameras`); };
const load = async (url) => {
  const r = await fetch(url); if (!r.ok) throw Error('Cannot preload camera views ' + url); const b = await new Response(r.body.pipeThrough(new DecompressionStream('gzip'))).arrayBuffer(), m = Object.create(M.Motion.prototype);
  m.frames = frames(b); m.max = m.frames.length - 1; m.image = new ImageData(320, 240); m.index = -1; m.masks = new Map(); return m;
};
globalThis.KINativeStageMotion = Object.freeze({ decode: frames, Motion: M.Motion, load });
// straight into a match: the title screen is never shown, so its lettering (pixel by pixel, seconds) is not made
if (/match=/.test(nx.query) && globalThis.KITitleFX) KITitleFX.prototype.layout = function () { this.font = null; };
M.Motion.prototype.draw = function (gl, camera, viewport) {
  const index = Math.max(0, Math.min(this.max, Math.trunc(camera))), mask = this.skyMask || null, key = this.maskId(mask);
  if (this.index !== index || this.maskKey !== key) {
    const rgba = this.image.data; nx.rgb555(this.frames[index], rgba);
    if (mask) { const runs = this.maskPixels(index, mask); for (let n = 0; n < runs.length; n += 2) rgba.fill(0, runs[n], runs[n + 1]); }
    if (this.texture) gl.updateTexture(this.texture, this.image); else { this.texture = gl.texture(this.image); this.gl = gl; } this.index = index; this.masked = mask; this.maskKey = key;
  }
  gl.draw(this.texture, ...viewport, { filter: true });
};
const A = KINativeAnnouncer.prototype, SCORE_SHOWN = 51, GREY = 0x2108, DIM = 0x0421;
A.step = function (fighters,ultra){
  const m=this.m;
  this.active=this.timer(0)>0||this.timer(1)>0;
  if(!this.active){if(this.dirty){this.mul.fill(255);this.col.fill(0);this.dirty=false;this.upload();}return;}
  if(this.breakerPlayback&&!ultra&&!this.timer(this.breakerPlayback.side^1)){
   const playback=this.breakerPlayback,frame=this.breakerFrames[playback.side][playback.frame++];
   if(frame){this.playBreakerFrame(frame);return;}
  }
  this.breakerPlayback=null;this.bounds=null;
  this.cfg.fighters(m,fighters);m.wr16(this.cfg.ultra,ultra?1:0);
  const saved=this.scratchSaved;for(const [a,bytes] of saved)bytes.set(m.ram2.subarray(a-0x88000000,a-0x88000000+bytes.length));
  const restore=()=>{for(const [a,bytes] of saved)m.ram2.set(bytes,a-0x88000000);};
  const grey=this.render(GREY);restore();const dim=this.render(DIM);restore();
  const black=this.render(0),mul=this.mul,col=this.col;let [x0,y0,x1,y1]=nx.shares(black,grey,dim,mul,col);
  // KI1: from timer 51 the arcade draws only the score (rows 52-63) on that side; native redraws it in the damage %
  // lettering (draw), so the arcade digits are removed here
  // Each arcade digit's own rows are measured first: with the attacker's +FF bit 7 (0xF0, set by HitDetect once a combo
  // passes 3 hits with a release hit) DrawComboCounter stretches every digit up from the baseline and back, staggered per
  // digit (rows 40-67; the hit count below starts at row 66 until timer 49); otherwise the digits sit still on rows 53-62. The lettering follows those rows column by column.
  if(this.game===1&&this.scoreLettering)for(let s=0;s<2;s++){const timer=this.timer(s);if(this.points[s]==null||!timer||timer>SCORE_SHOWN){this.scoreRows[s]=null;continue;}
   const lo=s?160:0,hi=s?320:160,last=timer>48?65:68,top=new Int16Array(160).fill(-1),bot=new Int16Array(160).fill(-1);let x0=-1,x1=-1;
   for(let y=36;y<=last;y++)for(let i=lo;i<hi;i++){const p=(y*320+i)*4;if(col[p]|col[p+1]|col[p+2]||mul[p]!==255||mul[p+1]!==255||mul[p+2]!==255){const c=i-lo;if(top[c]<0)top[c]=y;bot[c]=y;if(x0<0||c<x0)x0=c;if(c>x1)x1=c;}
    mul[p]=mul[p+1]=mul[p+2]=255;col[p]=col[p+1]=col[p+2]=0;}
   this.scoreRows[s]=x0<0?null:{x0,x1,top,bot};}
  this.bounds=[x0,y0,Math.max(0,x1-x0+1),Math.max(0,y1-y0+1)];
  this.dirty=true;this.upload();
 };
// The combo titles run the arcade's own drawing code three times a frame: in C (mips.c), the same instructions as the game's
// JavaScript machine, which takes over for any it lacks. ?announcercheck compares the two, picture and memory.
const RET = 0x8FFFFFF0 | 0, regs = new Int32Array(4);
function nativeCall(m, entry, skip) {
  m.rl[31] = RET; m.rh[31] = RET >> 31; let pc = entry | 0; regs[0] = m.hiL; regs[1] = m.hiH; regs[2] = m.loL; regs[3] = m.loH;
  for (let k = 0; k < 20000; k++) { pc = nx.mips(m.ram, m.ram2, m.rl, m.rh, regs, pc, RET, skip, 20000000); m.hiL = regs[0]; m.hiH = regs[1]; m.loL = regs[2]; m.loH = regs[3]; if (pc === RET) return k; pc = m.interp(pc); regs[0] = m.hiL; regs[1] = m.hiH; regs[2] = m.loL; regs[3] = m.loH; } throw Error('routine did not return'); }
const compare = /announcercheck/.test(nx.query); let checked = 0, wrong = 0, spent = 0;
A.render = function (bg) {
  const m = this.m, FB = 0x30000 >> 1, set = () => { m.r_16.fill(bg, FB, FB + 76800); m.rl.fill(0); m.rh.fill(0); m.rl[29] = 0x887F4000 | 0; m.rh[29] = -1; }; this.skip_ ||= Int32Array.from(this.cfg.stubs, (x) => x | 0); let theirs;
  if (compare) { const a = m.ram.slice(), b = m.ram2.slice(); set(); m.call(this.cfg.entry, 2000000); theirs = [m.ram.slice(), m.ram2.slice()]; m.ram.set(a); m.ram2.set(b); }
  set(); const t = nx.now(), steps = m.arc_ && !/mipsann/.test(nx.query) ? (m.call(this.cfg.entry, 2000000), 0) : nativeCall(m, this.cfg.entry, this.skip_); spent += nx.now() - t; checked++;
  if (compare) { const bad = [m.ram, m.ram2].map((x, i) => nx.differ(x, theirs[i])); if (bad[0] >= 0 || bad[1] >= 0) { if (wrong++ < 5) nx.print('ANNOUNCER differs ' + bad.map((x) => x.toString(16))); } if (checked % 300 === 0) nx.print(`announcer: ${checked} pictures, ${wrong} differ, ${(spent / checked).toFixed(3)} ms each, ${steps} steps in script`); }
  const pixels = this.backgrounds.get(bg); pixels.set(this.framebuffer); return pixels;
};
// The slow-frame guard (perf-guard.js) asks RUNNING SLOW / graphics card questions with a menu that takes every pad (main.js).
// On the Switch what it counts are the hitches of a fight loading, not a slow machine; and it asked in a fight's VS / loading
// screen, which the port draws itself instead of the page, so the question went unseen and the fight never started until a
// button happened to answer it; its toasts speak of browser and Windows settings. Here it does nothing: no question, no
// toast, no effect turned off.
{ const PG = globalThis.KIPerfGuard; if (PG) { PG.act = function () {}; PG.ask = function () { this.pending = false; this.declined = true; }; PG.askCard = function () { this.cardShown = true; }; } }
})();
