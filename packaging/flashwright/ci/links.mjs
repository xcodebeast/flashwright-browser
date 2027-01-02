#!/usr/bin/env node
// links.mjs PROGRAM: uploads symbolic links, and opens links, folders and files without an ending as pages, which has to look as in Chrome.
// On Linux also in the sandbox.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { startBrowser } from './browser.mjs';

setTimeout(() => { console.error('links: took over 60 seconds'); process.exit(1); }, 60_000).unref();
const dir = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), 'fwb-links-'))), at = (p) => path.join(dir, p);
process.on('exit', () => fs.rmSync(dir, { recursive: true, force: true }));
const file = (p, text = p) => { fs.mkdirSync(path.dirname(at(p)), { recursive: true }); fs.writeFileSync(at(p), text); };
const link = (p, to, kind = 'file') => { fs.mkdirSync(path.dirname(at(p)), { recursive: true }); fs.symlinkSync(to, at(p), kind); };

file('real/data.csv', 'a,b'); fs.utimesSync(at('real/data.csv'), 1e9, 1e9);
file('real/page.html', '<title>page</title><script src=beside.js></script>'); file('real/beside.js', 'var beside = "the file"');
file('links/beside.js', 'var beside = "the link"'); file('real/text.txt', '<title>none</title>');
link('links/file.txt', path.join('..', 'real', 'data.csv')); link('links/chain.json', 'file.txt');
link('links/nowhere.txt', 'gone'); link('links/one.txt', 'two.txt'); link('links/two.txt', 'one.txt');
link('links/page.txt', path.join('..', 'real', 'page.html')); link('links/text.html', path.join('..', 'real', 'text.txt'));
file('tree/a.txt'); file('tree/sub/b.txt');
link('tree/inside', 'a.txt'); link('tree/outside', path.join('..', 'real', 'data.csv')); link('tree/folder', path.join('..', 'real'), 'dir');
link('tree/itself', '.', 'dir'); link('tree/sub/up', '..', 'dir'); link('tree/nowhere', 'gone');
link('by-link', 'tree', 'dir'); fs.mkdirSync(at('empty'));

file('types/page', '<!DOCTYPE html><title>none</title>'); file('types/latin', Buffer.from('gr\xF6\xDFer', 'latin1')); file('types/wide', Buffer.from('\uFEFFwide', 'utf16le'));
file('types/.html', '<title>dot</title>'); file('types/run.sh', '#!/bin/sh');
file('types/print', '%!PS-Adobe-3.0'); file('types/table.csv', 'a,b'); file('types/control', 'a\x01b');
file('folder/10.txt', 'x'.repeat(10240)); file('folder/9.txt', ''); file('folder/a%<b>#.txt'.replace(/[<>]/g, process.platform === 'win32' ? '_' : '$&'), 'abc'); file('folder/Z.txt', 'x'.repeat(1023)); file('folder/b.txt', 'b'); file('folder/one two/c.txt');
link('folder/gone', 'nowhere'); link('folder/to-file', 'b.txt'); link('folder/to-folder', 'one two', 'dir');
const strange = process.platform === 'win32' ? ['a%_b_#.txt', 'a%25_b_%23.txt'] : ['a%<b>#.txt', 'a%25%3Cb%3E%23.txt'];

const now = 'now', rounds = process.platform === 'linux' ? [[], ['--page-sandbox']] : [[]];
for (const args of rounds) {
  const profile = at(`profile${args.length}`), env = { ...process.env, HOME: dir };
  const browser = await startBrowser(process.argv[2], env, { args: [`--user-data-dir=${profile}`, ...args] });
  const upload = async (from, kind = '') => {
    const p = await browser.open('data:text/html,' + encodeURIComponent(`<input type=file id=f ${kind}><script>events = 0; f.oninput = () => events++</script>`));
    const { root } = await p.send('DOM.getDocument'), { nodeId } = await p.send('DOM.querySelector', { nodeId: root.nodeId, selector: '#f' });
    await p.send('DOM.setFileInputFiles', { nodeId, files: [at(from)] });
    // Chrome lists a folder later than it answers.
    if (kind) await p.evaluate(`new Promise((r) => { if (events) r(); else { f.addEventListener('input', () => r()); setTimeout(r, 300); } })`);
    const files = await p.evaluate(`Promise.all([...f.files].map(async (x) => [x.webkitRelativePath || x.name, x.type, x.size, Math.abs(Date.now() - x.lastModified) < 600000 ? 'now' : x.lastModified, await x.text().catch((e) => e.name)]))`);
    return { files: files.sort(), events: await p.evaluate('events') };
  };
  const one = (...f) => ({ files: [f], events: 1 });
  assert.deepEqual(await upload('links/file.txt'), one('file.txt', 'text/plain', 3, 1e12, 'a,b'));
  assert.deepEqual(await upload('links/chain.json'), one('chain.json', 'application/json', 3, 1e12, 'a,b'));
  assert.deepEqual(await upload('links/nowhere.txt'), one('nowhere.txt', 'text/plain', 0, now, 'NotFoundError'));
  assert.deepEqual(await upload('links/one.txt'), one('one.txt', 'text/plain', 0, now, 'NotFoundError'));
  // A folder's links aren't followed, so that a folder from somewhere else can't give away what's outside it.
  const tree = { files: ['tree/a.txt', 'tree/sub/b.txt'].map((f) => [f, 'text/plain', f.length, now, f]), events: 1 };
  assert.deepEqual(await upload('tree', 'webkitdirectory'), tree);
  for (const from of ['by-link', 'empty']) assert.deepEqual(await upload(from, 'webkitdirectory'), { files: [], events: 1 }, from);
  for (const from of ['links/nowhere.txt', 'links/file.txt']) assert.deepEqual(await upload(from, 'webkitdirectory'), { files: [], events: 0 }, from);

  const open = async (what, at2 = what) => {
    const p = await browser.open('about:blank'), url = pathToFileURL(at(what)).href, { errorText } = await p.send('Page.navigate', { url });
    if (errorText) return errorText;
    for (let i = 0; i < 500 && !(await p.evaluate(`location.href !== 'about:blank' && document.readyState === 'complete'`)); i++) await new Promise((r) => setTimeout(r, 10));
    assert.equal(await p.evaluate('location.href'), pathToFileURL(at(at2)).href, 'a link keeps its address, and a folder gets its slash');
    return p.evaluate(at2 === what ? '[document.contentType, document.title, window.beside ?? null]' : `[...document.querySelectorAll('#tbody tr')].map((row) => [row.cells[0].innerText, row.querySelector('a').getAttribute('href').split('/folder/')[1], row.cells[1].innerText, row.cells[2].innerText !== ''])`);
  };
  assert.deepEqual(await open('links/page.txt'), ['text/html', 'page', 'the link']);
  assert.deepEqual(await open('links/text.html'), ['text/plain', '', null]);
  for (const from of ['types/page', 'types/latin', 'types/wide']) assert.deepEqual(await open(from), ['text/plain', '', null], from);
  assert.deepEqual([await open('types/.html'), await open('types/run.sh')], [['text/html', 'dot', null], ['text/x-sh', '', null]]);
  for (const from of ['types/print', 'types/table.csv', 'types/control']) assert.equal(await open(from), 'net::ERR_ABORTED', `${from} is saved`);
  assert.deepEqual(await open('folder', 'folder/'), [['one two/', 'one%20two/', '', true], ['to-folder/', 'to-folder/', '', true], ['10.txt', '10.txt', '10.0 kB', true], ['9.txt', '9.txt', '0 B', true],
    [...strange, '3 B', true], ['b.txt', 'b.txt', '1 B', true], ['to-file', 'to-file', '1 B', true], ['Z.txt', 'Z.txt', '1023 B', true]]);
  for (const from of ['links/nowhere.txt', 'links/one.txt', 'folder/none/', 'folder/b.txt/']) assert.equal(await open(from), 'net::ERR_FILE_NOT_FOUND', from);
  browser.stop(); await browser.ended;
}
console.log(`links: uploaded and opened as in Chrome, folders listed${rounds.length > 1 ? ', also in the sandbox' : ''}`);
process.exit(0);
