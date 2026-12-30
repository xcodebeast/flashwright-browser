// Compares static pages, rendered by the probe (tests/looks/probe), with Chromium, in seconds and without the whole browser.
// node quick.mjs OUT FLASHWRIGHT_CHECKOUT PROBE [--only REGEX] [--dsf N] [--mobile]
// The pages: those of cases.mjs after their scripts ran, with their styles written into the page, and the small ones of snippets.mjs.
// Web fonts and pictures are left out, so Chromium renders the same page without them. Results go to OUT/quick, for crop.mjs too.
import { execFileSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';
import snippets from './snippets.mjs';
const flag = (n, d) => { const i = process.argv.indexOf('--' + n); return i < 0 ? d : process.argv[i + 1]; };
const [out, flashwright, probe] = process.argv.slice(2, 5).map(p => resolve(p));
const require = createRequire(import.meta.url);
const { chromium } = require(join(flashwright, 'packages/playwright-core'));
const { getComparator, PNG } = require(join(out, 'comparators.cjs'));
const compare = getComparator('image/png'), only = new RegExp(flag('only', '.')), dsf = Number(flag('dsf', 1)), mobile = process.argv.includes('--mobile');
const dir = join(out, 'quick'), refs = join(out, 'chromium');
rmSync(dir, { recursive: true, force: true });
for (const d of [dir, refs, join(out, 'static')]) mkdirSync(d, { recursive: true });
const pages = Object.entries(snippets).map(([name, html]) => ({ name: 'q-' + name, html: '<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width"><style>body{margin:4px;font:16px Arial}</style>' + html, w: 300, h: 160 }));
const { readdirSync } = await import('node:fs');
for (const f of readdirSync(join(out, 'static'))) if (f.endsWith('.html')) pages.push({ name: 'q-' + f.slice(0, -5), html: readFileSync(join(out, 'static', f), 'utf8'), w: 1280, h: 720 });
const list = pages.filter(p => only.test(p.name));
const browser = await chromium.launch({ channel: 'chromium-headless-shell' });
const context = await browser.newContext({ deviceScaleFactor: dsf, isMobile: mobile, javaScriptEnabled: false });
const page = await context.newPage();
for (const p of list) {
  await page.setViewportSize({ width: p.w, height: p.h });
  await page.setContent(p.html);
  writeFileSync(join(refs, p.name + '.png'), await page.screenshot({ scale: 'device' }));
  writeFileSync(join(dir, p.name + '.html'), p.html);
}
await browser.close();
writeFileSync(join(dir, 'list'), list.map(p => [join(dir, p.name + '.html'), join(dir, p.name + '.png'), p.w, p.h, dsf, mobile ? 'mobile' : ''].join('\t')).join('\n'));
execFileSync(probe, [join(dir, 'list')], { stdio: 'inherit' });
let good = 0;
for (const p of list) {
  const a = readFileSync(join(refs, p.name + '.png')), b = readFileSync(join(dir, p.name + '.png')), r = compare(b, a), x = PNG.sync.read(a), y = PNG.sync.read(b);
  let any = 0, most = 0, box = [1e9, 1e9, 0, 0];
  if (x.width === y.width) for (let i = 0; i < x.data.length; i += 4) {
    const d = Math.max(...[0, 1, 2].map(k => Math.abs(x.data[i + k] - y.data[i + k])));
    if (!d) continue;
    any++; most = Math.max(most, d);
    if (d > 24) { const q = i / 4 % x.width, z = Math.floor(i / 4 / x.width); box = [Math.min(box[0], q), Math.min(box[1], z), Math.max(box[2], q), Math.max(box[3], z)]; }
  }
  if (r?.diff) writeFileSync(join(dir, p.name + '.diff.png'), r.diff);
  if (!r) good++;
  if (r || process.argv.includes('--all')) console.log(r ? 'FAIL' : 'ok  ', p.name, r ? /\d+ pixels/.exec(r.errorMessage)?.[0] ?? r.errorMessage : '', `${any} differ, by up to ${most}`, any ? 'in ' + box : '');
}
console.log(`${good}/${list.length}`);
