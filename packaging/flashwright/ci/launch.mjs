#!/usr/bin/env node
// launch.mjs FLASHWRIGHT [ROUNDS]: milliseconds from launch to a first page with content, in Flashwright Browser and in
// Chromium's headless shell, one after the other in each round, and to the next page in a new context. Medians and quartiles.
import { createRequire } from 'node:module';
import path from 'node:path';

const require = createRequire(import.meta.url);
const { chromium } = require(path.resolve(process.argv[2], 'packages/playwright-core'));
const rounds = +(process.argv[3] ?? 15);
const times = { 'flashwright-browser': [], 'chromium-headless-shell': [] };
for (let i = -1; i < rounds; i++) {
  for (const channel of i % 2 ? Object.keys(times) : Object.keys(times).reverse()) {
    const from = performance.now();
    const browser = await chromium.launch({ channel });
    const launched = performance.now();
    const page = await browser.newPage();
    await page.setContent('<h1>Hello</h1>');
    if (await page.locator('h1').innerText() !== 'Hello') throw new Error(`${channel} shows something else`);
    const shown = performance.now();
    await page.context().close();
    const again = performance.now();
    const next = await (await browser.newContext()).newPage();
    await next.setContent('<h1>Hello</h1>');
    if (await next.locator('h1').innerText() !== 'Hello') throw new Error(`${channel} shows something else`);
    const nextShown = performance.now();
    await browser.close();
    if (i >= 0) times[channel].push([launched - from, shown - launched, shown - from, nextShown - again]); // The first round reads the files from disk.
  }
}
const at = (list, q) => list.toSorted((a, b) => a - b)[Math.round((list.length - 1) * q)].toFixed(1);
for (const [channel, all] of Object.entries(times)) {
  const part = (k) => { const list = all.map((t) => t[k]); return `${at(list, .5)} (${at(list, .25)}-${at(list, .75)})`; };
  console.log(`${channel}: launch ${part(0)}, page ${part(1)}, together ${part(2)}, next page ${part(3)} ms, ${all.length} rounds`);
}
