#!/usr/bin/env node
// wide.mjs FLASHWRIGHT PROGRAM_A PROGRAM_B [ROUNDS [PATTERN]]: what two builds take for many small jobs of every part of the browser, by turns.
// It finds the loops that one of them runs slower. The best times in milliseconds, which other work on the machine
// disturbs least, and the ratio of the best and of the median ones.
import { createRequire } from 'node:module';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const [checkout, a, b, count, pattern] = process.argv.slice(2), rounds = +(count ?? 7);
const assets = path.resolve(import.meta.dirname, '../../../tests/corpus/assets');
const { browsers } = JSON.parse(fs.readFileSync(path.join(checkout, 'packages/playwright-core/browsers.json')));
const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'wide-')), dir = path.join(folder, `flashwright_browser-${browsers.find((x) => x.name === 'flashwright-browser').revision}`), link = path.join(dir, 'flashwright-browser/flashwright-browser');
fs.mkdirSync(path.dirname(link), { recursive: true });
fs.writeFileSync(path.join(dir, 'INSTALLATION_COMPLETE'), '');
process.on('exit', () => fs.rmSync(folder, { recursive: true }));
process.env.PLAYWRIGHT_BROWSERS_PATH = folder;
const require = createRequire(import.meta.url), { chromium } = require(path.resolve(checkout, 'packages/playwright-core'));
const data = (name, type) => `data:${type};base64,${fs.readFileSync(path.join(assets, name)).toString('base64')}`;
const image = async (page, name, type) => { await page.evaluate(async (u) => { for (let i = 0; i < 3; i++) { const r = await createImageBitmap(await (await fetch(u)).blob()); r.close(); } }, data(name, type)); };
const table = Array.from({ length: 300 }, (_, i) => `<tr><td>${i}<td><b>Name ${i}</b> and more words that wrap<td style="color:hsl(${i % 360} 60% 40%)">${i * 7}`).join('');
const canvas = (body) => new Function(`const c = document.createElement('canvas'); c.width = 800; c.height = 600; const g = c.getContext('2d', { willReadFrequently: true }); g.fillStyle = '#48c'; g.fillRect(0, 0, 500, 400); ${body}; return g.getImageData(5, 5, 1, 1).data[0];`);
const shot = (html, options) => async (page) => { await page.setContent(html); return () => page.screenshot(options); };
const run = (f, arg) => async () => (page) => page.evaluate(f, arg);
const jobs = {
  'png of a table': shot(`<table>${table}</table>`), 'png of an empty page': shot('<p>x'), 'png without background': shot(`<table>${table}</table>`, { omitBackground: true }),
  'jpeg of a table': shot(`<table>${table}</table>`, { type: 'jpeg', quality: 80 }),
  'png of the full page': shot(`<table>${table}</table>`, { fullPage: true }),
  'png of gradients': shot('<div style="height:700px;background:linear-gradient(45deg,red,blue 30%,lime),radial-gradient(red,blue)">'),
  'png of shadows': shot(Array.from({ length: 40 }, () => '<div style="display:inline-block;margin:20px;width:90px;height:60px;border-radius:14px;box-shadow:0 4px 18px #0008;background:#eee">').join('')),
  'png of filters': shot(`<div style="filter:blur(6px) saturate(2);opacity:.8"><table>${table.slice(0, 3000)}</table></div>`),
  'png of blending': shot(`<div style="height:700px;background:linear-gradient(red,blue)"><div style="mix-blend-mode:overlay;height:600px;background:linear-gradient(90deg,#fff,#000)"></div></div>`),
  'png of a photo': shot(`<img src="${data('photo1.jpg', 'image/jpeg')}" style="width:900px;height:600px">`),
  'png of paths': shot(`<svg width=1000 height=700>${Array.from({ length: 200 }, (_, i) => `<path d="M${i * 5} 10Q500 ${i * 3} ${1000 - i * 4} 690" stroke="hsl(${i} 70% 50%)" stroke-opacity=".6" fill="none" stroke-width="3"/>`).join('')}</svg>`),
  'decode jpeg': async () => (page) => image(page, 'photo1.jpg', 'image/jpeg'), 'decode progressive jpeg': async () => (page) => image(page, 'progressive.jpg', 'image/jpeg'),
  'decode webp': async () => (page) => image(page, 'photo1.webp', 'image/webp'), 'decode lossless webp': async () => (page) => image(page, 'lossless.webp', 'image/webp'),
  'decode avif': async () => (page) => image(page, 'photo1.avif', 'image/avif'),
  'load woff2': async () => (page) => page.evaluate(async (u) => { for (let i = 0; i < 3; i++) await new FontFace('f' + i, `url(${u})`).load(); }, data('web.woff2', 'font/woff2')),
  'canvas blur': run(canvas('g.filter = "blur(5px)"; for (let i = 0; i < 3; i++) g.fillRect(50, 50, 600, 400)')),
  'canvas shadow': run(canvas('g.shadowBlur = 12; g.shadowColor = "#0009"; for (let i = 0; i < 6; i++) g.fillRect(60 + i, 60, 300, 200)')),
  'canvas alpha': run(canvas('g.globalAlpha = .5; for (let i = 0; i < 150; i++) { g.fillStyle = i & 1 ? "#f00" : "#0f0"; g.fillRect(0, 0, 800, 600); }')),
  'canvas modes': run(canvas('for (const m of ["multiply","screen","overlay","color-dodge","soft-light","hue","xor","lighter"]) { g.globalCompositeOperation = m; g.fillRect(0, 0, 800, 600); }')),
  'canvas draws itself scaled': run(canvas('for (let i = 0; i < 10; i++) g.drawImage(c, 0, 0, 800, 600, 3, 3, 630, 470)')),
  'canvas pixels': run(canvas('for (let i = 0; i < 10; i++) { const d = g.getImageData(0, 0, 800, 600); g.putImageData(d, 1, 1); }')),
  'canvas text': run(canvas('g.font = "14px sans-serif"; for (let i = 0; i < 400; i++) g.fillText("some words " + i, (i * 37) % 700, 20 + (i * 13) % 560)')),
  'Math.pow': run(() => { let s = 0; for (let i = 1; i < 4e5; i++) s += Math.pow(i, 1.37) + i ** .2; return s; }),
  'Math.floor and round': run(() => { let s = 0; for (let i = 1; i < 1e6; i++) s += Math.floor(i / 3) + Math.round(i / 7) + Math.ceil(i / 9) + Math.trunc(i / 5); return s; }),
  'Math.sin, exp, log': run(() => { let s = 0; for (let i = 1; i < 3e5; i++) s += Math.sin(i) + Math.exp(-i / 1e5) + Math.log(i) + Math.atan2(i, 3) + Math.hypot(i, 3); return s; }),
  'integers': run(() => { let s = 0; for (let i = 1; i < 2e6; i++) s = (Math.imul(s, 31) + (i ^ (s >>> 3)) + Math.clz32(i)) | 0; return s; }),
  'typed arrays': run(() => { const f = new Float32Array(3e5), u = new Uint8Array(3e5), h = new Float16Array(3e5); for (let i = 0; i < 3e5; i++) { f[i] = i / 3; u[i] = i; h[i] = i / 7; } return f.slice().reverse().indexOf(5) + u.fill(3).lastIndexOf(4) + h.map((x) => x + 1).length + f.sort()[9]; }),
  'strings': run(() => { const s = 'The quick brown fox jumps over the lazy dog. '.repeat(20000); return s.indexOf('zebra') + s.replaceAll('fox', 'cat').length + s.split(' ').length + s.toUpperCase().length + s.lastIndexOf('Q') + [...s.slice(0, 99999)].length; }),
  'regular expressions': run(() => { const s = 'word number 12, and mail a.b@example.com; '.repeat(8000); return s.match(/\w+@\w+\.com/g).length + s.replace(/[aeiou]+/g, (x) => x + x).length + (/zz(y|x)+$/.test(s) ? 1 : 0); }),
  'json': run(() => { const o = Array.from({ length: 3e4 }, (_, i) => ({ id: i, name: 'näme ' + i, v: i / 7, t: [1, 2, 'x\n'] })); return JSON.stringify(JSON.parse(JSON.stringify(o))).length; }),
  'sort and maps': run(() => { const l = Array.from({ length: 1e5 }, (_, i) => (i * 7919) % 100003), m = new Map(l.map((x) => ['k' + x, x])); let s = 0; for (const x of l) s += m.get('k' + x); return l.sort((x, y) => x - y)[5] + s; }),
  'bigint': run(() => { let x = 3n; for (let i = 0; i < 14; i++) x *= x; return (x % 1000000007n).toString() + x.toString().length; }),
  'base64 and text': run(() => { const b = new TextEncoder().encode('Grüße, 世界 '.repeat(30000)); let t = ''; for (let i = 0; i < b.length; i += 8192) t += String.fromCharCode(...b.subarray(i, i + 8192)); return atob(btoa(t)).length + new TextDecoder().decode(b).length; }),
  'digests and ciphers': run(async () => { const b = new Uint8Array(2e6), k = await crypto.subtle.generateKey({ name: 'AES-GCM', length: 256 }, true, ['encrypt']); let n = 0; for (const h of ['SHA-1', 'SHA-256', 'SHA-512']) n += (await crypto.subtle.digest(h, b)).byteLength; return n + (await crypto.subtle.encrypt({ name: 'AES-GCM', iv: new Uint8Array(12) }, k, b)).byteLength; }),
  'gzip': run(async () => { const b = new TextEncoder().encode('some text that repeats, more or less 123 '.repeat(20000)); const pipe = async (x, s) => new Uint8Array(await new Response(new Blob([x]).stream().pipeThrough(s)).arrayBuffer()); return (await pipe(await pipe(b, new CompressionStream('gzip')), new DecompressionStream('gzip'))).length; }),
  'wasm': run((bytes) => { const f = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array(bytes))).exports.f; return f(2e6); }, [0, 97, 115, 109, 1, 0, 0, 0, 1, 6, 1, 96, 1, 127, 1, 127, 3, 2, 1, 0, 7, 5, 1, 1, 102, 0, 0, 10, 30, 1, 28, 1, 1, 127, 3, 64, 32, 1, 65, 31, 108, 32, 0, 106, 33, 1, 32, 0, 65, 1, 107, 34, 0, 13, 0, 11, 32, 1, 11]),
  // f(n): v = splat(1); n times v = swizzle(v, v) + shuffle(v, v) * v (as i32x4); lane 0.
  'wasm vectors': run((bytes) => { const f = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array(bytes))).exports.f; return f(3e5); }, [0, 97, 115, 109, 1, 0, 0, 0, 1, 6, 1, 96, 1, 127, 1, 127, 3, 2, 1, 0, 7, 5, 1, 1, 102, 0, 0, 10, 67, 1, 65, 1, 1, 123, 65, 1, 253, 17, 33, 1, 3, 64, 32, 1, 32, 1, 253, 14, 32, 1, 32, 1, 253, 13, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, 32, 1, 253, 181, 1, 253, 174, 1, 33, 1, 32, 0, 65, 1, 107, 34, 0, 13, 0, 11, 32, 1, 253, 27, 0, 11]),
  // Triangles with a varying, a texture, blending and a depth test. The answer is a sum over all pixels.
  'webgl': run(() => {
    const c = document.createElement('canvas'); c.width = c.height = 256; const g = c.getContext('webgl2', { antialias: false }), p = g.createProgram();
    for (const [kind, text] of [[g.VERTEX_SHADER, 'in vec3 a;out vec2 v;uniform float t;void main(){v=a.xy*.5+.5;gl_Position=vec4(a.x*cos(t)-a.y*sin(t),a.y,a.z,1);}'], [g.FRAGMENT_SHADER, 'precision highp float;in vec2 v;uniform sampler2D s;uniform float t;out vec4 o;void main(){vec4 c=texture(s,v*3.);float k=0.;for(int i=0;i<8;i++)k+=floor(v.x*float(i)*8.)*.02;ivec2 q=ivec2(v*64.);o=vec4(c.rg*clamp(k+t*.1,0.,1.),float((q.x^q.y)&15)/15.,.6);}']]) {
      const s = g.createShader(kind); g.shaderSource(s, '#version 300 es\n' + text); g.compileShader(s); g.attachShader(p, s);
    }
    g.linkProgram(p); g.useProgram(p); g.bindBuffer(g.ARRAY_BUFFER, g.createBuffer()); g.bufferData(g.ARRAY_BUFFER, new Float32Array([-1, -1, 0, 1, -1, .5, 0, 1, -.5]), g.STATIC_DRAW);
    g.enableVertexAttribArray(0); g.vertexAttribPointer(0, 3, g.FLOAT, false, 0, 0); g.bindTexture(g.TEXTURE_2D, g.createTexture());
    g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, 16, 16, 0, g.RGBA, g.UNSIGNED_BYTE, Uint8Array.from({ length: 1024 }, (_, i) => i * 37)); g.generateMipmap(g.TEXTURE_2D);
    g.enable(g.BLEND); g.blendFunc(g.SRC_ALPHA, g.ONE_MINUS_SRC_ALPHA); g.enable(g.DEPTH_TEST); g.depthFunc(g.LEQUAL);
    for (let i = 0; i < 6; i++) { g.uniform1f(g.getUniformLocation(p, 't'), i); g.drawArrays(g.TRIANGLES, 0, 3); }
    const out = new Uint8Array(262144); g.readPixels(0, 0, 256, 256, g.RGBA, g.UNSIGNED_BYTE, out);
    return `${g.getError()} ${out.reduce((n, x, i) => (Math.imul(n, 31) + x) | 0, 0)} ${out.filter((x) => x).length}`;
  }),
  'parse html': run((t) => { let n = 0; for (let i = 0; i < 4; i++) { const d = new DOMParser().parseFromString(`<table>${t}</table>`, 'text/html'); n += d.querySelectorAll('td:nth-child(2) b').length; } return n; }, table),
  'layout': run((t) => { document.body.innerHTML = `<style>td{padding:3px;border:1px solid}</style><table>${t}</table>`; let n = 0; for (let i = 0; i < 8; i++) { document.body.style.width = 500 + i * 20 + 'px'; n += document.body.offsetHeight; } return n; }, table),
};
const names = Object.keys(jobs).filter((n) => !pattern || new RegExp(pattern).test(n)), times = [{}, {}], notes = new Set();
const open = [];
for (const program of [a, b]) {
  fs.rmSync(link, { force: true });
  fs.symlinkSync(path.resolve(program), link);
  open.push(await chromium.launch({ channel: 'flashwright-browser' }));
}
for (const name of names) {
  const said = [];
  for (let i = -1; i < rounds; i++) for (const k of i % 2 ? [0, 1] : [1, 0]) {
    const page = await open[k].newPage();
    try {
      const work = await jobs[name](page); await page.evaluate(() => document.body.offsetHeight);
      const from = performance.now(); const r = await work(page); const took = performance.now() - from;
      if (i < 0) said[k] = Buffer.isBuffer(r) ? r.toString('base64') : String(r); else (times[k][name] ??= []).push(took);
    } catch (e) { notes.add(`${name}: ${String(e.message).split('\n')[0]}`); }
    await page.close();
  }
  if (said[0] !== said[1]) notes.add(`${name}: different results ${said.map((s) => String(s).slice(-60)).join(' | ')}`);
  const [x, y] = times.map((t) => (t[name] ?? []).toSorted((p, q) => p - q)); if (!x.length || !y.length) continue;
  const at = (l, k) => l[Math.floor(l.length * k)];
  console.log(`${name.padEnd(28)} ${at(x, 0).toFixed(1).padStart(8)} ${at(y, 0).toFixed(1).padStart(8)} ${(at(y, 0) / at(x, 0)).toFixed(2)}x ${(at(y, .5) / at(x, .5)).toFixed(2)}x`);
}
for (const n of notes) console.log(n);
await Promise.all(open.map((x) => x.close()));
