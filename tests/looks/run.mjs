// Renders the corpus in Chromium and in Flashwright Browser and compares with Playwright's own comparator.
// node run.mjs OUT FLASHWRIGHT_CHECKOUT [--browsers PLAYWRIGHT_BROWSERS_PATH] [--only REGEX] [--fresh] [--name REPORT]
// Chromium's pictures are kept in OUT/chromium until --fresh; ours, the diffs and the report go to OUT/REPORT.
import { createReadStream, existsSync, mkdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { extname, join, resolve } from 'node:path';
import cases from './cases.mjs';

const flag = (n, d) => { const i = process.argv.indexOf('--' + n); return i < 0 ? d : process.argv[i + 1]; };
const has = n => process.argv.includes('--' + n);
const [out, flashwright] = process.argv.slice(2, 4).map(p => resolve(p));
if (flag('browsers')) process.env.PLAYWRIGHT_BROWSERS_PATH = resolve(flag('browsers'));
const require = createRequire(import.meta.url);
const { chromium } = require(join(flashwright, 'packages/playwright-core'));
const { getComparator, PNG } = require(join(out, 'comparators.cjs'));
const compare = getComparator('image/png');
const only = new RegExp(flag('only', '.'));
const refs = join(out, 'chromium'), dir = join(out, flag('name', 'last'));
if (has('fresh')) rmSync(refs, { recursive: true, force: true });
rmSync(dir, { recursive: true, force: true });
for (const d of [refs, dir]) mkdirSync(d, { recursive: true });

const types = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.css': 'text/css', '.svg': 'image/svg+xml', '.png': 'image/png', '.jpg': 'image/jpeg', '.webp': 'image/webp', '.woff2': 'font/woff2', '.woff': 'font/woff', '.ttf': 'font/ttf', '.json': 'application/json' };
const server = createServer((req, res) => {
  let f = join(out, 'www', decodeURIComponent(new URL(req.url, 'http://x').pathname));
  if (existsSync(f) && statSync(f).isDirectory()) f = join(f, 'index.html');
  if (!existsSync(f)) { res.writeHead(404).end(); return; }
  res.writeHead(200, { 'content-type': types[extname(f)] ?? 'application/octet-stream' });
  createReadStream(f).pipe(res);
}).listen(0, '127.0.0.1');
await new Promise(r => server.on('listening', r));
const shop = await (await import(join(flashwright, 'bench/apps/shop/server.mjs'))).startShopServer();
const inventory = await (await import(join(flashwright, 'bench/apps/inventory/server.mjs'))).startInventoryServer();
const bases = { '': `http://127.0.0.1:${server.address().port}`, shop: shop.url, inventory: inventory.url };

async function shoot(browser, c) {
  const context = await browser.newContext({ viewport: { width: c.size?.[0] ?? 1280, height: c.size?.[1] ?? 720 }, deviceScaleFactor: c.dsf ?? 1, isMobile: !!c.mobile, hasTouch: !!c.mobile, colorScheme: c.dark ? 'dark' : 'light' });
  try {
    if (/^\/(svgomg|assets)/.test(c.url)) await context.route(u => u.hostname !== '127.0.0.1', r => r.abort());
    const p = await context.newPage();
    p.setDefaultTimeout(10000);
    const [, app, path] = /^(?:(\w+):)?(\/.*)$/.exec(c.url);
    await p.goto(bases[app ?? ''] + path);
    await p.evaluate(() => document.fonts.ready.then(() => {}));
    if (c.do) await c.do(p);
    await p.waitForTimeout(c.wait ?? 100);
    const o = { animations: 'disabled', caret: 'hide', scale: c.device ? 'device' : 'css' };
    return await (c.el ? p.locator(c.el).first().screenshot(o) : p.screenshot({ ...o, fullPage: !!c.full }));
  } finally { await context.close(); }
}

// How far the pictures are apart, and whether a shift or a colour is to blame.
function measure(a, b) {
  if (a.width !== b.width || a.height !== b.height) return { size: `${a.width}x${a.height} → ${b.width}x${b.height}` };
  let any = 0, most = 0, x0 = 1e9, y0 = 1e9, x1 = 0, y1 = 0;
  for (let i = 0; i < a.data.length; i += 4) {
    const d = Math.max(Math.abs(a.data[i] - b.data[i]), Math.abs(a.data[i + 1] - b.data[i + 1]), Math.abs(a.data[i + 2] - b.data[i + 2]));
    if (!d) continue;
    any++; most = Math.max(most, d);
    const x = i / 4 % a.width, y = Math.floor(i / 4 / a.width);
    x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y);
  }
  return { any, most, area: any ? [x0, y0, x1 - x0 + 1, y1 - y0 + 1] : null };
}

const report = [];
const list = cases.filter(c => only.test(`${c.kind}/${c.name}`));
const browsers = {};
for (const [k, channel] of [['chromium', 'chromium-headless-shell'], ['ours', 'flashwright-browser']]) browsers[k] = await chromium.launch({ channel });
try {
  for (const c of list) {
    const file = c.name + '.png', ref = join(refs, file);
    const r = { kind: c.kind, name: c.name };
    report.push(r);
    try {
      if (!existsSync(ref)) writeFileSync(ref, await shoot(browsers.chromium, c));
      if (has('self')) { const again = await shoot(browsers.chromium, c); r.pass = !compare(again, readFileSync(ref)); r.message = r.pass ? '' : 'Chromium differs from itself'; }
      else {
        const expected = readFileSync(ref), actual = await shoot(browsers.ours, c);
        writeFileSync(join(dir, file), actual);
        const result = compare(actual, expected);
        r.pass = !result;
        Object.assign(r, measure(PNG.sync.read(expected), PNG.sync.read(actual)));
        r.pixels = result ? Number(/(\d+) pixels/.exec(result.errorMessage)?.[1] ?? 0) : 0;
        if (result?.diff) writeFileSync(join(dir, c.name + '.diff.png'), result.diff);
      }
    } catch (e) { r.pass = false; r.error = String(e.message).split('\n')[0]; if (!browsers.ours.isConnected()) browsers.ours = await chromium.launch({ channel: 'flashwright-browser' }); }
    if (!has('quiet')) console.log(r.pass ? 'ok  ' : 'FAIL', `${c.kind}/${c.name}`, r.pass ? `(${r.any ?? 0} px differ by up to ${r.most ?? 0})` : r.error ?? r.message ?? `${r.pixels} px${r.size ? ' size ' + r.size : ''} of ${r.any}`);
  }
} finally { for (const b of Object.values(browsers)) await b.close(); await shop.close(); await inventory.close(); server.close(); }
writeFileSync(join(dir, 'report.json'), JSON.stringify(report, null, 1));
const kinds = [...new Set(report.map(r => r.kind))];
for (const k of [...kinds, 'all']) { const of = report.filter(r => k === 'all' || r.kind === k); console.log(k.padEnd(10), `${of.filter(r => r.pass).length}/${of.length}`); }
