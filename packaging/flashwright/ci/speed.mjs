#!/usr/bin/env node
// speed.mjs FLASHWRIGHT PROGRAM_A PROGRAM_B [ROUNDS]: what two builds take for the same work, one after the other in each round.
// Medians and quartiles in milliseconds. Makes a folder of browsers for itself, in which it exchanges the program.
import { createRequire } from 'node:module';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const { browsers } = JSON.parse(fs.readFileSync(path.join(process.argv[2], 'packages/playwright-core/browsers.json')));
const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'speed-'));
const dir = path.join(folder, `flashwright_browser-${browsers.find((b) => b.name === 'flashwright-browser').revision}`), link = path.join(dir, 'flashwright-browser/flashwright-browser');
fs.mkdirSync(path.dirname(link), { recursive: true });
fs.writeFileSync(path.join(dir, 'INSTALLATION_COMPLETE'), '');
process.on('exit', () => fs.rmSync(folder, { recursive: true }));
process.env.PLAYWRIGHT_BROWSERS_PATH = folder;
const require = createRequire(import.meta.url);
const { chromium } = require(path.resolve(process.argv[2], 'packages/playwright-core'));
const programs = process.argv.slice(3, 5).map((p) => path.resolve(p)), rounds = +(process.argv[5] ?? 15);
const rows = Array.from({ length: 1500 }, (_, i) => `<tr><td>${i}<td><b>Name ${i}</b> and more words that wrap<td style="color:hsl(${i % 360} 60% 40%)">${i * 7}`).join('');
const work = {
  layout: async (page) => { await page.setContent(`<style>table{width:60%}td{padding:3px;border:1px solid #ccc}</style><table>${rows}</table>`); await page.evaluate(() => { let n = 0; for (let i = 0; i < 8; i++) { document.querySelector('table').style.width = `${50 + i}%`; n += document.body.offsetHeight; } return n; }); },
  picture: (page) => page.screenshot(),
  script: (page) => page.evaluate(() => {
    let sum = 0;
    for (let i = 0; i < 3e6; i++) sum += Math.sqrt(i) * (i & 7);
    const list = Array.from({ length: 1e5 }, (_, i) => ({ k: (i * 7919) % 100003, s: `item ${i}` }));
    list.sort((a, b) => a.k - b.k);
    return sum + JSON.parse(JSON.stringify(list)).length + 'word number 12 '.repeat(20000).match(/[a-z]+ \d+/g).length;
  }),
  webgl: (page) => page.evaluate(() => {
    const c = document.createElement('canvas'); c.width = c.height = 512; const g = c.getContext('webgl2');
    const p = g.createProgram();
    for (const [kind, text] of [[g.VERTEX_SHADER, '#version 300 es\nin vec2 a;out vec2 v;void main(){v=a;gl_Position=vec4(a,0,1);}'], [g.FRAGMENT_SHADER, '#version 300 es\nprecision highp float;in vec2 v;uniform float t;out vec4 o;void main(){float s=0.;for(int i=0;i<16;i++)s+=sin(v.x*float(i)+t)*cos(v.y*float(i));o=vec4(fract(s),v,1);}']]) {
      const s = g.createShader(kind); g.shaderSource(s, text); g.compileShader(s); g.attachShader(p, s);
    }
    g.linkProgram(p); g.useProgram(p); g.bindBuffer(g.ARRAY_BUFFER, g.createBuffer()); g.bufferData(g.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), g.STATIC_DRAW);
    g.enableVertexAttribArray(0); g.vertexAttribPointer(0, 2, g.FLOAT, false, 0, 0);
    const out = new Uint8Array(4);
    for (let i = 0; i < 10; i++) { g.uniform1f(g.getUniformLocation(p, 't'), i); g.drawArrays(g.TRIANGLES, 0, 3); g.readPixels(5, 5, 1, 1, g.RGBA, g.UNSIGNED_BYTE, out); }
    return out[3];
  }),
};
const times = programs.map(() => ({}));
for (let i = -1; i < rounds; i++) {
  for (const k of i % 2 ? [0, 1] : [1, 0]) {
    const took = {}, clock = async (name, f) => { const from = performance.now(); const r = await f(); took[name] = performance.now() - from; return r; };
    fs.rmSync(link, { force: true });
    fs.symlinkSync(programs[k], link);
    const browser = await clock('launch', () => chromium.launch({ channel: 'flashwright-browser' }));
    const page = await clock('page', () => browser.newPage());
    for (const [name, f] of Object.entries(work)) await clock(name, () => f(page));
    await browser.close();
    if (i >= 0) for (const [name, t] of Object.entries(took)) (times[k][name] ??= []).push(t);
  }
}
const at = (list, q) => list.toSorted((a, b) => a - b)[Math.round((list.length - 1) * q)];
for (const name of Object.keys(times[0])) {
  const [a, b] = times.map((t) => t[name]), show = (l) => `${at(l, .5).toFixed(1)} (${at(l, .25).toFixed(1)}-${at(l, .75).toFixed(1)})`;
  console.log(`${name.padEnd(8)} ${show(a).padEnd(24)} ${show(b).padEnd(24)} ${(at(b, .5) / at(a, .5)).toFixed(2)}x`);
}
