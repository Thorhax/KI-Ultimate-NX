// hud.js: the fight's HUD. The game keeps it as page elements (native-test.js updateHUD), which nothing lays out here; this
// draws the same values with the game's renderer, at the places style.css gives them in the 1920x1080 view.
(() => {
'use strict';
const P = KINativeTest.prototype, K = nx.height / 1080, texts = new Map(), pics = new Map(), canvases = new WeakMap();
let gl, clock = 0;
const num = (s, d = 0) => { const n = parseFloat(s); return Number.isFinite(n) ? n : d; };
const seen = new Map(); const rgb = (s) => { let c = seen.get(s); if (!c) { if (seen.size > 500) seen.clear(); seen.set(s, c = parse(s)); } return c; };
const parse = (s) => { const m = /rgba?\(([^)]+)\)/.exec(s); if (m) { const a = m[1].split(',').map(Number); return [a[0] / 255, a[1] / 255, a[2] / 255, a[3] ?? 1]; } if (s && s[0] === '#') { const h = s.length < 6 ? [...s.slice(1)].map((x) => x + x).join('') : s.slice(1); return [0, 2, 4].map((i) => parseInt(h.slice(i, i + 2), 16) / 255).concat(1); } return [1, 1, 1, 1]; };
const rect = (x, y, w, h, c, a = 1) => { if (w > 0 && h > 0 && a > 0) gl.rect(x, y, w, h, [c[0] * a, c[1] * a, c[2] * a, (c[3] ?? 1) * a]); };   // the renderer wants colours times alpha
// gradients: the first colour, then a texture whose alpha runs 0..1 tinted with the second (two quads)
let ramps = null; const ramp = (vertical) => { if (!ramps) ramps = [0, 1].map((v) => { const c = new ImageData(v ? 1 : 64, v ? 64 : 1); for (let i = 0; i < 64; i++) c.data.fill(255, i * 4, i * 4 + 3), c.data[i * 4 + 3] = Math.round((i + .5) / 64 * 255); return gl.texture(c); }); return ramps[vertical ? 1 : 0]; };
const blend = (x, y, w, h, A, B, vertical, o, al = 1) => { if (w <= 0 || h <= 0) return; gl.draw(gl.white, x, y, w, h, { ...o, tint: [A[0] * al, A[1] * al, A[2] * al, al] }); gl.draw(ramp(vertical), x, y, w, h, { ...o, tint: [B[0] * al, B[1] * al, B[2] * al, al] }); };
const across = (x, y, w, h, A, B) => blend(x, y, w, h, A, B, false);
const down = (x, y, w, h, stops, skew) => { for (let k = 1; k < stops.length; k++) { const [a, A] = stops[k - 1], [b, B] = stops[k]; blend(x, y + h * a, w, h * (b - a), A, B, true, skew ? { shearTop: skew * (.5 - a), shearBottom: skew * (.5 - b) } : undefined); } };
const pic = (url) => { let p = pics.get(url); if (!p) { pics.set(url, p = { t: null }); const i = new Image(); i.onload = () => { p.t = gl.texture(i); p.w = i.naturalWidth; p.h = i.naturalHeight; }; i.src = url; } return p.t ? p : null; };
const canvasTex = (c) => { let t = canvases.get(c); if (!t) canvases.set(c, t = gl.texture(c)); return t; };
function text(s, x, y, px, { color = '#fff', align = 'left', shadow = '#000', dx = 2, dy = 2, font = '"Segoe UI"', alpha = 1 } = {}) {   // y = the middle of the line
  if (!s) return 0; const key = [s, px, color, shadow, dx, dy, font].join('|'); let t = texts.get(key);
  if (!t) { if (texts.size > 80) { for (const [k, o] of texts) if (o.used < clock - 120) { gl.free(o.tex); texts.delete(k); } }
    const c = document.createElement('canvas'), g = c.getContext('2d'), f = Math.round(px * K) + 'px ' + font; g.font = f; const m = g.measureText(s), pad = 4; c.width = Math.ceil(m.width + Math.abs(dx) * K) + pad * 2; c.height = Math.ceil(px * K * 1.5) + pad; g.font = f; const base = Math.round(c.height / 2 + px * K * .36);
    if (shadow) { g.fillStyle = shadow; g.fillText(s, pad + dx * K, base + dy * K); } g.fillStyle = color; g.fillText(s, pad, base); t = { tex: gl.texture(c), w: c.width / K, h: c.height / K, adv: m.width / K, pad: pad / K }; texts.set(key, t); }
  t.used = clock; const X = align === 'center' ? x - t.adv / 2 : align === 'right' ? x - t.adv : x; gl.draw(t.tex, Math.round((X - t.pad) * K) / K, Math.round((y - t.h / 2) * K) / K, t.w, t.h, { tint: [alpha, alpha, alpha, alpha] }); return t.adv; }
// a line of the arcade's own letters: <img> glyphs and <span class="sp"> spaces, <br> between lines
function letters(el, x, y, h, right, em) {
  const lines = [[]]; const walk = (n) => { for (const c of n.childNodes) { const tag = c.localName; if (tag === 'br') lines.push([]); else if (tag === 'img') lines[lines.length - 1].push(pic(c.getAttribute('src') || c.src)); else if (c.className === 'sp') lines[lines.length - 1].push(em / 2); else if (c.className === 'nt-localized-glyphs' || c.nodeType === 3) { if (c.textContent.trim()) lines[lines.length - 1].push(c.textContent); } else if (c.childNodes) walk(c); } }; walk(el);
  for (const l of lines) { const width = (g) => typeof g === 'number' ? g : typeof g === 'string' ? g.length * em * .6 : g ? g.w * h / g.h : 0; let w = 0; for (const g of l) w += width(g); let X = right ? x - w : x;
    for (const g of l) { if (typeof g === 'string') text(g, X, y + h / 2, em, { color: '#ffe4a3' }); else if (g?.t) gl.draw(g.t, X, y, g.w * h / g.h, h, { add: true }); X += width(g); } y += em * 1.05; } gl.mode(false); return lines.length; }

const BORDER = rgb('#e0bf87'), OFF = [[0, rgb('#1c1030')], [1, rgb('#0b0616')]], ON = [[0, rgb('#f2d8ff')], [.4, rgb('#b56cff')], [1, rgb('#6a1fc0')]];
function side(t, i) {
  const p = t.panels[i], a = t.actors[i], x = i ? 1050 : 300, W = 570, right = i === 1, edge = i ? x + W : x, game = a.definition.game, at = (u, w) => i ? x + 2 + u : x + W - 2 - u - w;   // u from the clock end... the first bar is mirrored
  text(p.title_ ||= t.root.querySelectorAll('.nt-side h2')[i].textContent, edge, 42, 26, { align: right ? 'right' : 'left', dx: 2, dy: 2 });
  // life bar: frame, dark inside, fill, recoverable white, end marker
  const y = 66, inner = W - 4, len = Math.max(0, Math.min(120, (p.lag || 0) / 256)) / 120 * inner, shade = t.pick[i]?.rival;
  if (t.app.healthbarFrame !== false) { rect(x, y, W, 2, BORDER); rect(x, y + 24, W, 2, BORDER); rect(x, y + 2, 2, 22, BORDER); rect(x + W - 2, y + 2, 2, 22, BORDER); }
  rect(x + 2, y + 2, inner, 22, [0, 0, 0, .88], .88);
  if (len > 0) { const c = shade ? [rgb('#e0b0ff'), rgb('#7a2cd0')] : (p.fill.style.background.match(/rgb\([^)]+\)/g) || ['#84e048', '#2f9a25']).map(rgb); if (shade) down(at(0, len), y + 2, len, 22, [[0, c[0]], [1, c[1]]]); else if (i) across(at(0, len), y + 2, len, 22, c[0], c[1]); else across(at(0, len), y + 2, len, 22, c[1], c[0]); }
  const white = t.whiteHealth?.[i] ? Math.min(120 - len / inner * 120, t.whiteHealth[i].white / 256) / 120 * inner : 0; if (white > 0) rect(at(len, white), y + 2, white, 22, rgb('#f4f4f4'), .85);
  if (!p.tip.hidden) rect(at(len - 3, 3), y + 2, 3, 22, rgb(p.tip.style.background));
  // meter row
  let m = right ? x + W : x; const step = (w, gap) => { const X = right ? m - w : m; m += right ? -w - gap : w + gap; return X; };
  if (game === 2) { const X = step(270.8, 10), v = Math.max(0, Math.min(192, p.meterShown | 0)), second = v >= 96, flash = !t.app.reduceFlashing && !!(t.t & 4), base = pic('native/art/meter_' + (second ? (flash ? 'flash' : 'dark') : 'dark') + '.png'), fill = pic('native/art/meter_' + (second ? 'gold' : 'red') + '.png'), amount = second ? (v === 192 && flash ? 0 : v - 96) : v;
    const from = second ? 0 : 6 - Math.ceil(v / 16), cell = (n, f, t2) => { const sx = (n * 9 + f) * 6, sw = (t2 - f) * 6, kx = 270.8 / 342, ky = 52.2 / 66; return [X + (right ? 342 - sx - sw : sx) * kx, 97, sw * kx, 52.2, { sx, sy: 0, sw, sh: 66, flip: right, filter: true }]; };   // cells light from the last one back
    for (let n = from; n < 6; n++) { if (base) gl.draw(base.t, ...cell(n, 0, 9 + (n === 5 ? 3 : 0))); const f = Math.max(0, Math.min(16, amount - (5 - n) * 16)) / 16; if (f && fill) gl.draw(fill.t, ...cell(n, f < 1 ? 11 * (1 - f) * 9 / 11 : 0, 9 + (n === 5 ? 3 : 0))); } }
  const pips = /:\d+\/\d+:/.test(p.meterKey) ? p.meterKey === p.pipKey_ ? p.pips_ : (p.pipKey_ = p.meterKey, p.pips_ = p.meter.querySelectorAll('.nt-pips b')) : []; if (pips.length) { const skull = pips[0].className.includes('skull'), w = skull ? 26 : game === 1 ? 34 : 20, h = skull ? 26 : game === 1 ? 12 : 20; let X = right ? m : m + 4;
    pips.forEach((b, n) => { const on = /\bon\b/.test(b.className), px = right ? X - w : X, py = 109 - h / 2, img = skull && b.querySelector('img'); X += (right ? -1 : 1) * (w + 3);
      if (img) { const g = pic(img.getAttribute('src') || img.src); if (g) gl.draw(g.t, px, py, w, h, { tint: on ? [1, 1, 1, 1] : [.2, .2, .2, .2] }); return; }
      const s = game === 1 ? h * .53 : 0, sh = { shearTop: s / 2, shearBottom: -s / 2 }, slab = (x0, y0, w0, h0, c, top, bot) => gl.draw(gl.white, x0, y0, w0, h0, { tint: c, shearTop: top, shearBottom: bot });
      slab(px, py, w, h, on ? rgb('#f6e8ff') : rgb('#6b4fa0'), s / 2, -s / 2); down(px + 1, py + 1, w - 2, h - 2, on ? ON : OFF, s * (h - 2) / h); });
    const n = p.meter.querySelector('.nt-pips strong'); if (n) text(n.textContent, X + (right ? -6 : 6), 109, 20, { color: '#efe7d2', align: right ? 'right' : 'left' }); }
  // KI2 fighters: parry and throw icons at the clock end, struck out against a KI1 fighter
  if (p.rules && !p.rules.hidden) { const off = p.rules.className.includes('off'); ['parry', 'throw'].forEach((n, k) => { const g = pic('img/hud/' + n + '.png'), X = i ? 1050 + (1 - k) * 40 : 300 + 570 - 74 + k * 40; if (g) gl.draw(g.t, X, 24, 34, 34, { tint: off ? [.545, .545, .545, 1] : rgb('#3ddc5a'), filter: true }); if (off) gl.draw(gl.white, X, 39, 34, 4, { tint: rgb('#e0201c'), rotation: -Math.PI / 4 }); }); }
  let y2 = game === 2 ? 149 : 121; if (!p.lockout.hidden) { text(p.lockout.querySelector('strong')?.textContent, edge, y2 + 16, 26, { color: '#ff8a7a', align: right ? 'right' : 'left' }); text(p.lockout.querySelector('small')?.textContent, edge, y2 + 44, 20, { align: right ? 'right' : 'left' }); y2 += 62; }
  if (p.combo.childNodes.length) y2 += 46 * letters(p.combo, edge, y2 + 4, game === 2 ? 34 : 36, right, 38); else y2 += 46;
  if (!p.liveCombo.hidden) { const h = game === 2 ? 30 : 34, c = p.liveCombo.className; letters(p.liveCombo.firstChild, edge + (right ? -10 : 10), y2 + 3, h, right, 24); const by = y2 + h + 12, bx = right ? edge - 200 : edge, w = 196 * num(p.liveCombo.lastChild.firstChild.style.width) / 100;
    rect(bx, by, 200, 9, rgb(c.includes('capped') ? '#ff5a4a' : game === 1 ? '#b99ae6' : '#d8c487')); rect(bx + 2, by + 2, 196, 5, rgb('#140c04')); if (w > 0) { const near = c.includes('near'), A = rgb(near ? '#f2d14a' : '#5fd36a'), B = rgb(near ? '#ff4a2a' : '#ff7a2a'); if (right) across(bx + 198 - w, by + 2, w, 5, B, A); else across(bx + 2, by + 2, w, 5, A, B); } }
}
// the metal titles: one canvas per letter, posed by the game through style
const pose = (s) => { const t = s.transform || ''; return { y: num(/translateY\(([^p]+)px/.exec(t)?.[1]), k: num(/scale\(([^)]+)\)/.exec(t)?.[1], 1), a: s.opacity === '' || s.opacity === undefined ? 1 : num(s.opacity, 1) }; };
function metal(word, spans, top, flash, centre) {
  const list = []; let w = 0; for (const s of spans) { const c = s.querySelector('canvas'); if (!c) return; const cw = num(c.style.width, c.width), ch = num(c.style.height, c.height), gap = num(s.style.marginRight); list.push({ s, c, x: w, w: cw, h: ch }); w += cw + gap; }
  const W = pose(word.style), x0 = 960 - w / 2; for (const l of list) { const q = pose(l.s.style), a = q.a * W.a; if (a <= 0) continue; const tex = canvasTex(l.c), y0 = centre ? top - l.h / 2 : top; let cx = x0 + l.x + l.w / 2, cy = y0 + l.h / 2 + q.y, k = q.k * W.k; cx = 960 + (cx - 960) * W.k; cy = top + 143 + (cy - top - 143) * W.k; const x = cx - l.w * k / 2, y = cy - l.h * k / 2;
    gl.draw(tex, x, y, l.w * k, l.h * k, { tint: [a, a, a, a], filter: true }); if (flash > 0) gl.draw(tex, x, y, l.w * k, l.h * k, { tint: [flash * .8, flash * .8, flash * .85, 0], add: true });
    const g = num(l.s.style.getPropertyValue('--g'), -1); if (g > -.2 && g < 1.2) for (let n = -6; n < 6; n++) { const u0 = Math.max(0, g + n * .025), u1 = Math.min(1, g + (n + 1) * .025); if (u1 <= u0) continue; const v = .75 * (1 - Math.abs(n + .5) / 6) ** 2 * a; gl.draw(tex, x + l.w * k * u0, y, l.w * k * (u1 - u0), l.h * k, { sx: tex.w * u0, sy: 0, sw: tex.w * (u1 - u0), sh: tex.h, tint: [v, v, v, 0], add: true }); } }
  gl.mode(false); }
function hud(t) {
  gl = t.app.gl; clock++; gl.mode(false); gl.clip(null);
  if (!t.loadingComplete) { const v = t.vsLoading; rect(240, 0, 1440, 1080, [.02, .03, .06, 1]); const n = (i) => t.pick[i].char; for (let i = 0; i < 2; i++) { const x = i ? 1320 : 600; text(n(i).name.toUpperCase(), x, 470, 84, { align: 'center', color: i ? '#f4f4ff' : '#9fd0ff', dx: 4, dy: 4, font: 'KIArcade' }); text('KILLER INSTINCT' + (n(i).game === 2 ? ' 2' : ''), x, 550, 30, { align: 'center', color: '#c9a24a' }); } text('VS', 960, 480, 120, { align: 'center', color: '#ffd25a', dx: 5, dy: 5, font: 'KIArcade' });
    const s = v?.querySelector('.texture-load-status')?.textContent || t.loadBar?.textContent || 'Loading…', m = /(\d+)\s*\/\s*(\d+)/.exec(s); text(s.replace(/\s*·?\s*\d+\s*\/\s*\d+/, ''), 960, 900, 28, { align: 'center', color: '#cfe0f0' }); rect(560, 940, 800, 10, rgb('#1b2740')); if (m) rect(560, 940, 800 * m[1] / Math.max(1, m[2]), 10, rgb('#7ad0ff')); gl.flush(); return; }
  if (!t.world || !t.panels?.[0]?.tip) return; const m = t.world.match;
  side(t, 0); side(t, 1); text(t.world.training ? 'Training' : String(m.seconds), 960, 79, t.world.training ? 30 : 52, { align: 'center', dx: 2, dy: 2 });
  if (t.readyEl && !t.readyEl.hidden) { metal(t.readyWord, t.readyLetters, 170, num(t.readyEl.style.getPropertyValue('--flash')), false); }
  if (t.titleEl && !t.titleEl.hidden && t.titleSpan) metal(t.titleWord, [t.titleSpan], 320, num(t.titleEl.style.getPropertyValue('--flash')), true);
  const b = t.root.querySelector('.nt-banner'); if (b && !b.hidden) { const c = b.querySelector('canvas'), low = b.className.includes('nt-banner-low'); if (c) { const w = num(c.style.width, c.width), h = num(c.style.height, c.height); gl.draw(canvasTex(c), 960 - w / 2, low ? 842 - h : 367, w, h, { filter: true }); } else text(b.textContent, 960, low ? 800 : 410, 72, { align: 'center', color: '#fff0bf', font: 'KIArcade', dx: 4, dy: 4, shadow: '#631d22' }); }
  if (m.paused && !t.menu) { rect(240, 0, 1440, 1080, [0, 0, 0, 1], .5); text('PAUSED', 960, 520, 84, { align: 'center', font: 'KIArcade', color: '#fff0bf', dx: 4, dy: 4 }); }
  const al = t.root.querySelector('.nt-alert'); if (al && !al.hidden) text(al.textContent.slice(0, 90), 960, 1000, 26, { align: 'center', color: '#ff9a8a' });
  gl.flush();
}
const draw = P.drawFight; let failed = 0; P.drawFight = function () { draw.call(this); if (failed > 3) return; try { hud(this); } catch (e) { failed++; nx.print('ERROR in hud: ' + e + '\n' + e.stack); } };
})();
