#!/usr/bin/env node
// steady.mjs PROGRAM [SECONDS]: two pages that make garbage all the time, and always keep some of the newest, each come to a size that they stay at. Linux.
// 45 seconds without a pause make as much as minutes of a busy page. SECONDS for longer. One page makes objects, the other one nodes.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import http from 'node:http';
import { startBrowser } from './browser.mjs';

const seconds = +(process.argv[3] ?? 45);
setTimeout(() => { console.error('steady: took far too long'); process.exit(1); }, (seconds + 60) * 1000).unref();
const objects = `<!doctype html><ul id=l></ul><p id=p>-</p><script>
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
// A list that is rendered anew each time, in the ways that libraries have: as markup, element by element, and by changing places. Rows have fields, listeners
// and a drawing, and a script keeps a few that are gone.
const nodes = `<!doctype html><style>li { padding: 1px } li:nth-child(odd) { color: red } .on input { width: 50px }</style><ul id=l></ul><script>
  const list = document.getElementById('l'), kept = []; let turn = 0, clicks = 0;
  const markup = (i) => '<li class="row' + (i & 1 ? ' on' : '') + '" data-i=' + i + '><b>row ' + turn + '</b> <input value=' + i + '><svg width=9 height=9><path d="M0 0L9 9"/></svg></li>';
  function element(i) {
    const e = document.createElement('li'), b = document.createElement('button'), f = document.createElement('input');
    b.textContent = 'row ' + turn + ' ' + i; b.onclick = () => { clicks += i; }; f.value = 'typed ' + i; f.type = i % 3 ? 'text' : 'checkbox'; e.append(b, ' ', f); e.style.top = i + 'px';
    if (i % 50 === 0) { kept.push(e); if (kept.length > 20) kept.shift(); }
    return e;
  }
  function step() {
    if (turn % 3 === 0) list.innerHTML = Array.from({ length: 300 }, (_, i) => markup(i)).join('');
    else if (turn % 3 === 1) list.replaceChildren(...Array.from({ length: 300 }, (_, i) => element(i)));
    else for (let i = 0; i < 150; i++) { list.append(list.firstChild); list.children[i].replaceWith(element(i)); }
    list.children[7].querySelector('button, input').focus(); if (list.offsetHeight < 300) throw new Error('not laid out');
    for (const e of kept) if (!e.firstChild.textContent.startsWith('row ')) throw new Error('not its own: ' + e.outerHTML);
    turn++; setTimeout(step);
  }
</script>`;
const server = http.createServer((q, r) => { r.setHeader('content-type', 'text/html'); r.end(q.url === '/nodes' ? nodes : objects); }).listen(0);
await new Promise((r) => server.on('listening', r));
/** Memory of their own, in MB, of all processes below `pid`. */
const memory = (pid) => fs.readdirSync(`/proc/${pid}/task`).flatMap((t) => fs.readFileSync(`/proc/${pid}/task/${t}/children`, 'utf8').split(' ').filter(Boolean))
  .reduce((all, p) => all + memory(p) + +/^Private_Dirty: +(\d+)/m.exec(fs.readFileSync(`/proc/${p}/smaps_rollup`, 'utf8'))[1] / 1024, 0);
async function watch(name) {
  const b = await startBrowser(process.argv[2], process.env, { url: `http://localhost:${server.address().port}/${name}` }), sizes = [];
  await b.evaluate('step()');
  for (let i = 0; i < 30; i++) { await new Promise((f) => setTimeout(f, seconds * 1000 / 30)); sizes.push(memory(b.pid)); }
  const turns = await b.evaluate('turn'), most = (from, to) => Math.max(...sizes.slice(from, to)), early = most(5, 15), late = most(20, 30);
  console.log(`${name}: ${seconds} s, ${turns} turns, MB: ${sizes.map((x) => x.toFixed(0)).join(' ')}`);
  b.stop();
  assert.ok(turns > 20, `${name}: the page did too little, or it failed`);
  assert.ok(late <= early * 1.1 + 2, `${name}: it still grows: ${early.toFixed(0)} MB at first, ${late.toFixed(0)} MB later`);
}
await Promise.all(['objects', 'nodes'].map(watch));
server.close();
