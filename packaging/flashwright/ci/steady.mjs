#!/usr/bin/env node
// steady.mjs PROGRAM [SECONDS]: a page that makes garbage all the time, and always keeps some of the newest, comes to a size that it stays at. Linux.
// 45 seconds without a pause make as much as minutes of a busy page. SECONDS for longer. It makes no new nodes: those that a page replaces stay in
// memory until it goes, which is another matter.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import http from 'node:http';
import { startBrowser } from './browser.mjs';

const seconds = +(process.argv[3] ?? 45);
setTimeout(() => { console.error('steady: took far too long'); process.exit(1); }, (seconds + 60) * 1000).unref();
const page = `<!doctype html><ul id=l></ul><p id=p>-</p><script>
  const rows = new Map(), list = document.getElementById('l'); let turn = 0;
  for (let i = 0; i < 200; i++) list.append(document.createElement('li')), list.lastChild.append('-');
  const row = (i) => ({ id: i, name: 'row ' + i, cells: [i, i * 2, { text: 'x' + (i & 1023) }], at: new Date(i) });
  for (let i = 0; i < 30000; i++) rows.set(i, row(i));
  // As a dashboard does: new rows for some old ones, a sorted and filtered list of all of them, and some text on the page.
  function step() {
    for (let i = 0; i < 1500; i++) rows.set((turn * 1500 + i * 7) % 30000, row(turn + i));
    const shown = [...rows.values()].filter((r) => r.id % 3).map((r) => ({ ...r, label: r.name + '!' })).sort((a, b) => a.id - b.id).slice(0, 200);
    shown.forEach((r, i) => { if (i % 10 === turn % 10) list.children[i].firstChild.data = r.label; });
    document.getElementById('p').firstChild.data = JSON.stringify(shown.slice(0, 20)).length;
    turn++; setTimeout(step);
  }
</script>`;
const server = http.createServer((q, r) => { r.setHeader('content-type', 'text/html'); r.end(page); }).listen(0);
await new Promise((r) => server.on('listening', r));
/** Memory of their own, in MB, of all processes below `pid`. */
const memory = (pid) => fs.readdirSync(`/proc/${pid}/task`).flatMap((t) => fs.readFileSync(`/proc/${pid}/task/${t}/children`, 'utf8').split(' ').filter(Boolean))
  .reduce((all, p) => all + memory(p) + +/^Private_Dirty: +(\d+)/m.exec(fs.readFileSync(`/proc/${p}/smaps_rollup`, 'utf8'))[1] / 1024, 0);
const b = await startBrowser(process.argv[2], process.env, { url: `http://localhost:${server.address().port}/` }), sizes = [];
await b.evaluate('step()');
for (let i = 0; i < 30; i++) { await new Promise((f) => setTimeout(f, seconds * 1000 / 30)); sizes.push(memory(b.pid)); }
const turns = await b.evaluate('turn'), most = (from, to) => Math.max(...sizes.slice(from, to)), early = most(5, 15), late = most(20, 30);
console.log(`${seconds} s, ${turns} turns, MB: ${sizes.map((x) => x.toFixed(0)).join(' ')}`);
b.stop(); server.close();
assert.ok(turns > 20, 'the page did too little');
assert.ok(late <= early * 1.1 + 2, `it still grows: ${early.toFixed(0)} MB at first, ${late.toFixed(0)} MB later`);
