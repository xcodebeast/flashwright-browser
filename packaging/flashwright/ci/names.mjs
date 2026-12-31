#!/usr/bin/env node
// names.mjs FLASHWRIGHT: how long a request to this machine takes while the browser waits for a name that no server answers.
// PLAYWRIGHT_BROWSERS_PATH says which build.
import { createRequire } from 'node:module';
import dns from 'node:dns/promises';
import http from 'node:http';
import path from 'node:path';

const { chromium } = createRequire(import.meta.url)(path.resolve(process.argv[2], 'packages/playwright-core'));
const fresh = () => `slow-${Math.random().toString(36).slice(2)}.example`; // Windows remembers what it didn't find.
const server = http.createServer((q, r) => { r.setHeader('access-control-allow-origin', '*'); r.end('<p>x'); });
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const own = `http://127.0.0.1:${server.address().port}/`;
const from = performance.now(), code = await dns.lookup(fresh()).then(() => 'found', (e) => e.code);
console.log(`this system needs ${Math.round(performance.now() - from)} ms for such a name: ${code}`);
const browser = await chromium.launch({ channel: 'flashwright-browser' }), page = await browser.newPage();
await page.goto(own);
const got = await page.evaluate(async ({ own, names }) => {
  const time = async (url) => { const from = performance.now(); const end = await fetch(url).then(() => 'done', () => 'failed'); return `${Math.round(performance.now() - from)} ms ${end}`; };
  const slow = names.map((n) => time(`http://${n}/`));
  await new Promise((r) => setTimeout(r, 200));
  const beside = []; for (let i = 0; i < 5; i++) beside.push(await time(own + i));
  return { 'requests to this machine': beside, 'to slow names': await Promise.all(slow), 'localhost': await time(own.replace('127.0.0.1', 'localhost')) };
}, { own, names: [fresh(), fresh()] });
console.log(got);
await browser.close();
server.close();
