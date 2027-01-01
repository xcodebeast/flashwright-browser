#!/usr/bin/env node
// jitless.mjs PROGRAM: with `--js-flags=--jitless` no process of the browser has machine code of its own, whatever a page and its worker run. Without it they have. Linux.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import http from 'node:http';
import { startBrowser } from './browser.mjs';

setTimeout(() => { console.error('jitless: took over 60 seconds'); process.exit(1); }, 60_000).unref();
const server = http.createServer((q, r) => { r.setHeader('content-type', 'text/html'); r.end('<!doctype html><p>x'); }).listen(0);
await new Promise((r) => server.on('listening', r));
/** Bytes that can run and come from no file, in all processes below `pid`. */
const machineCode = (pid) => fs.readdirSync(`/proc/${pid}/task`).flatMap((t) => fs.readFileSync(`/proc/${pid}/task/${t}/children`, 'utf8').split(' ').filter(Boolean))
  .reduce((all, p) => all + machineCode(p) + [...fs.readFileSync(`/proc/${p}/maps`, 'utf8').matchAll(/^(\w+)-(\w+) ..x. \w+ 00:00 0 *$/gm)].reduce((n, m) => n + parseInt(m[2], 16) - parseInt(m[1], 16), 0), 0);
// A function that is called often, and a loop that only calculates.
const work = 'const f = (o, i) => o.a + (i & 7); let n = 0; for (let i = 0; i < 1e5; i++) n += f({ a: i }, i); const l = new Float64Array(1000); for (let k = 0; k < 300; k++) for (let i = 0; i < 1000; i++) l[i] += i * k;';
const results = [];
for (const args of [[], ['--js-flags=--jitless']]) {
  const b = await startBrowser(process.argv[2], process.env, { url: `http://localhost:${server.address().port}/`, args });
  const result = [await b.evaluate(`(() => { ${work} return n + l[999]; })()`)], page = machineCode(b.pid);
  result.push(await b.evaluate(`new Promise((f) => { window.w = new Worker(URL.createObjectURL(new Blob([${JSON.stringify(work + ' postMessage(n + l[999]);')}]))); w.onmessage = (e) => f(e.data); })`));
  const all = machineCode(b.pid);
  console.log(`${args[0] ?? 'without a switch'}: ${page >> 10} kB of machine code after the page's script, ${all >> 10} kB after the worker's`);
  if (args.length) assert.deepEqual([page, all], [0, 0]); else assert.ok(page > 0 && all > page);
  results.push(result); b.stop();
}
assert.deepEqual(results[0], results[1]);
server.close();
