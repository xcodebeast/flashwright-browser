// Compares static pages, rendered by the probe (tests/looks/probe), with Chromium, in seconds and without the whole browser.
// node quick.mjs OUT FLASHWRIGHT_CHECKOUT PROBE [--only REGEX] [--dsf N] [--mobile]
// The pages: those of cases.mjs after their scripts ran, with their styles written into the page, and the small ones of snippets.mjs.
// Pictures and the focus are left out, so Chromium renders the same page without them. Results go to OUT/quick, for crop.mjs too.
import { fork } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';
import snippets from './snippets.mjs';
const flag = (n, d) => { const i = process.argv.indexOf('--' + n); return i < 0 ? d : process.argv[i + 1]; };
const [out, flashwright, probe] = process.argv.slice(2, 5).map(p => resolve(p));
const require = createRequire(import.meta.url);
const { chromium } = require(join(flashwright, 'packages/playwright-core'));
const only = new RegExp(flag('only', '.')), dsf = Number(flag('dsf', 1)), mobile = process.argv.includes('--mobile');
const dir = join(out, 'quick'), refs = join(out, 'chromium');
rmSync(dir, { recursive: true, force: true });
for (const d of [dir, refs, join(out, 'static')]) mkdirSync(d, { recursive: true });
const pages = Object.entries(snippets).map(([name, html]) => ({ name: 'q-' + name, html: '<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width"><style>body{margin:4px;font:16px Arial}</style>' + html, w: 300, h: 160 }));
const { readdirSync } = await import('node:fs');
for (const f of readdirSync(join(out, 'static'))) if (f.endsWith('.html')) pages.push({ name: 'q-' + f.slice(0, -5), html: readFileSync(join(out, 'static', f), 'utf8').replace(/ autofocus(="")?/g, ''), w: 1280, h: 720 });
const list = pages.filter(p => only.test(p.name));
let browser, page;
for (const p of list) {
  writeFileSync(join(dir, p.name + '.html'), p.html);
  const made = join(refs, p.name + '.key'), key = [dsf, mobile, process.env.FONTCONFIG_FILE, p.html].join('\n');
  if (existsSync(made) && readFileSync(made, 'utf8') === key) continue;
  browser ??= await chromium.launch({ channel: 'chromium-headless-shell' });
  if (!page) {
    page = await (await browser.newContext({ deviceScaleFactor: dsf, isMobile: mobile, javaScriptEnabled: false })).newPage();
    await page.route('http://fonts/**', r => r.fulfill({ path: join(out, 'www', new URL(r.request().url()).pathname), headers: { 'access-control-allow-origin': '*' } }));
  }
  await page.setViewportSize({ width: p.w, height: p.h });
  await page.setContent(p.html);
  // A document only follows the first `autofocus` it gets.
  if (/ autofocus/.test(p.html)) await page.locator('[autofocus]').first().focus();
  writeFileSync(join(refs, p.name + '.png'), await page.screenshot({ scale: 'device' }));
  writeFileSync(made, key);
}
await browser?.close();
// Pictures at a device scale are large: one at a time then.
const at = dsf < 2 ? [0, 1] : [0];
const lines = await Promise.all(at.map(k => new Promise((done, failed) => {
  // Large pictures go back to the system as soon as they're let go of.
  const worker = fork(new URL('./compare.mjs', import.meta.url), { execArgv: ['--expose-gc'], env: { ...process.env, MALLOC_MMAP_THRESHOLD_: '131072' } });
  worker.send({ list: list.filter((_, i) => i % at.length === k).map(({ html, ...p }) => p), k, dir, refs, out, probe, dsf, mobile });
  worker.on('message', done);
  worker.on('exit', code => code && failed(new Error('compare.mjs stopped')));
})));
const found = new Map(lines.flat().map(l => [l.name, l]));
for (const p of list) if (!found.get(p.name).good || process.argv.includes('--all')) console.log(found.get(p.name).text);
console.log(`${lines.flat().filter(l => l.good).length}/${list.length}`);
