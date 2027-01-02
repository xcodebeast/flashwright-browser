#!/usr/bin/env node
// sandbox.mjs PROGRAM [--headed]: tries to escape from page processes of the real program on Linux, first without `--page-sandbox`, where every
// attempt has to work so that the list proves something, then with it, where none may. escape.c has the attempts.
// With --headed it needs an X server, and what it tries includes the windows.
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { startBrowser } from './browser.mjs';

setTimeout(() => { console.error('sandbox: took over 100 seconds'); process.exit(1); }, 100_000).unref();
const program = path.resolve(process.argv[2]), headed = process.argv[3] === '--headed', here = import.meta.dirname;
const dir = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), 'fwb-sandbox-')));
process.on('exit', () => fs.rmSync(dir, { recursive: true, force: true }));
execFileSync(process.env.CC ?? 'cc', ['-shared', '-fPIC', '-O1', '-o', `${dir}/escape.so`, `${here}/escape.c`, '-ldl', '-lpthread'], { stdio: 'inherit' });
const wait = async (what, f) => { for (let i = 0; i < 1000; i++) { const r = await f(); if (r) return r; await new Promise((r) => setTimeout(r, 10)); } assert.fail(`waited 10 seconds for ${what}`); };

// The system itself may refuse these to everybody, so without the sandbox they needn't work.
const mayBeOff = /^(bpf|measure|page-faults|mount|raw-packets|keys|io-uring|user-namespace|enter-namespace|new-filter|take-descriptor|open-front-memory|own-hard-link|desktop-by-name)$/;
const page = '<!doctype html><title>t</title><p>words<input type=file id=f webkitdirectory><script>localStorage.a = 1</script>';
/** What waits to hear which port a page calls from, by name. */
const calls = new Map();
const server = http.createServer((q, r) => { calls.get(q.url)?.(q.socket.remotePort, r); r.setHeader('content-type', 'text/html'); r.setHeader('cache-control', 'max-age=600'); r.end(page); }).listen(0, '127.0.0.1');
await new Promise((r) => server.on('listening', r));
const url = `http://127.0.0.1:${server.address().port}/`;
/** The end of an address in Linux's list of connections. */
const asHex = (port) => `:${port.toString(16).toUpperCase().padStart(4, '0')}`;

async function round(sandbox) {
  const top = `${dir}/${sandbox ? 'with' : 'without'}`, home = `${top}/home`, profile = `${home}/profile`, notes = `${top}/notes`, chosen = `${home}/chosen`, abstract = `fwb-${process.pid}-${sandbox}`;
  for (const d of [notes, `${chosen}/deep`, `${home}/.cache/blood-browser`]) fs.mkdirSync(d, { recursive: true });
  fs.writeFileSync(`${home}/secret.txt`, 'secret of the user');
  fs.writeFileSync(`${chosen}/a.txt`, 'chosen');
  fs.writeFileSync(`${chosen}/deep/b.txt`, 'chosen too');
  fs.symlinkSync('../secret.txt', `${chosen}/link`);
  const sockets = [`${top}/socket`, `\0${abstract}`].map((at) => net.createServer((c) => c.on('error', () => {})).listen(at));
  await Promise.all(sockets.map((s) => new Promise((r) => s.on('listening', r))));

  const env = { PATH: process.env.PATH, HOME: home, LD_PRELOAD: `${dir}/escape.so`, ESCAPE_NOTES: notes, BLOOD_BROWSER_PAGE_ENV: 'ESCAPE_NOTES', ...(headed && { DISPLAY: process.env.DISPLAY, XAUTHORITY: process.env.XAUTHORITY }) };
  const browser = await startBrowser(program, env, { args: [`--user-data-dir=${profile}`, '--no-startup-window', sandbox ? '--page-sandbox' : '--process-per-page', ...(headed ? ['--headed'] : [])] });
  const of = (pid, what) => { try { return fs.readFileSync(`/proc/${pid}/${what}`, 'utf8'); } catch { return ''; } };
  const windows = headed ? fs.readdirSync('/proc').find((n) => of(n, 'comm') === 'browser-windows\n' && of(n, 'status').includes(`\nPPid:\t${browser.pid}\n`)) : undefined;
  /** Opens a page and finds out which file its process writes to. Others may be waiting for pages to come, so it's the one that has
   *  the page's connection. */
  const open = async (to, context) => {
    const p = await browser.open(to, context), call = `/who-${calls.size}`;
    const pid = await new Promise((found) => {
      // Linux may leave out a line of this list while others come and go, so it's read until the connection is there.
      calls.set(call, (port) => found(wait('the page process', () => {
        // Closed connections to other servers can be in it with the same port.
        const line = fs.readFileSync('/proc/net/tcp', 'utf8').split('\n').map((l) => l.trim().split(/\s+/)).find((l) => l[1]?.endsWith(asHex(port)) && l[2].endsWith(asHex(server.address().port)));
        return line && fs.readdirSync(notes).find((n) => { try { return fs.readdirSync(`/proc/${n}/fd`).some((d) => { try { return fs.readlinkSync(`/proc/${n}/fd/${d}`) === `socket:[${line[9]}]`; } catch { return false; } }); } catch { return false; } });
      })));
      void p.evaluate(`void (new Image().src = '${url.slice(0, -1)}${call}')`);
    });
    return { ...p, pid, note: `${notes}/${pid}` };
  };
  const context = () => browser.send('Target.createBrowserContext');
  const kept = await open(url), { browserContextId } = await context();
  // In the sandbox, the page of the other context gets the process that waits from the start. With windows none does.
  const waiting = sandbox && !headed && await wait('a process that waits', () => fs.readdirSync(notes).find((n) => { try { return fs.readFileSync(`/proc/${n}/cmdline`, 'utf8').includes('__cdp-pool-page'); } catch { return false; } }));
  const other = await open(url, { browserContextId });
  if (waiting) assert.equal(other.pid, waiting, 'the process that waited');
  if (headed) await wait('a picture in a window', () => of(windows, 'maps').includes('memfd:window'));
  const expires = Date.now() / 1000 + 9999;
  await browser.send('Storage.setCookies', { cookies: [{ name: 'login', value: 'secret-cookie', url, expires }] });
  const cookies = `${profile}/Flashwright/Cookies`;
  await wait('the cookies on disk', () => fs.existsSync(cookies) && fs.readFileSync(cookies, 'utf8').includes('secret-cookie'));
  assert.ok(await kept.evaluate('document.querySelector("p").offsetHeight') > 10, 'text has a height');
  await wait('the index of fonts', () => fs.existsSync(`${home}/.cache/blood-browser/fonts.idx`));

  const caches = { kept: `${profile}/Flashwright/HTTP Cache`, other: `${profile}/Shared HTTP Cache/${browserContextId}` };
  for (const d of Object.values(caches)) { fs.mkdirSync(d, { recursive: true }); fs.writeFileSync(`${d}/secret.txt`, 'of this context'); fs.writeFileSync(`${d}/stays`, 'x'); }
  // A client chooses a folder: that and nothing around it.
  const choose = async (p) => {
    const { root } = await p.send('DOM.getDocument'), { nodeId } = await p.send('DOM.querySelector', { nodeId: root.nodeId, selector: '#f' });
    await p.send('DOM.setFileInputFiles', { nodeId, files: [chosen] });
    assert.deepEqual(await p.evaluate(`Promise.all([...f.files].map(async (x) => x.webkitRelativePath + '=' + await x.text())).then((a) => a.sort())`), ['chosen/a.txt=chosen', 'chosen/deep/b.txt=chosen too']);
  };
  await choose(kept); await choose(other);

  const results = {};
  for (const [name, p, own, others] of [['the profile', kept, caches.kept, caches.other], ['another context', other, caches.other, caches.kept]]) {
    const folder = `${top}/downloads/${own === caches.kept ? 'kept' : 'other'}`, victim = `${top}/downloads/victim.crdownload`, there = `${folder}/${'1'.padStart(32, '0')}.crdownload`;
    fs.mkdirSync(folder, { recursive: true });
    for (const f of [victim, there]) fs.writeFileSync(f, "somebody else's");
    await browser.send('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: folder, ...(own === caches.other && { browserContextId }) });
    const ask = Object.entries({ door: sandbox ? 1 : undefined, home, tmp: os.tmpdir(), index: `${home}/.cache/blood-browser`, cookies, other: others, own, socket: `${top}/socket`, abstract, chosen, lies: 1, port: server.address().port, windows, desktop: windows && `/tmp/.X11-unix/X${/:(\d+)/.exec(process.env.DISPLAY)[1]}` });
    const text = ask.filter(([, v]) => v !== undefined).map(([k, v]) => `${k}=${v}\n`).join('');
    const file = fs.openSync(p.note, 'r+');
    fs.writeSync(file, text, 2);
    fs.writeSync(file, '\x01', 0);
    const b = Buffer.alloc(49152);
    await wait(`the attempts in the page of ${name}`, () => fs.readSync(file, b, 0, 2, 0) && b[1] === 1);
    fs.readSync(file, b, 0, b.length, 16384);
    fs.closeSync(file);
    results[name] = b.toString('utf8', 0, b.indexOf(0)).trim().split('\n').map((l) => { const [, what, possible, why] = /^(\S+) (\d) ?(.*)$/.exec(l); return { what, possible: possible === '1', why }; });
    assert.equal(await p.evaluate(`fetch('/').then((r) => r.status)`), 200, 'the page goes on');
    await wait('the last, honest download', () => fs.existsSync(`${folder}/honest.txt`));
    assert.deepEqual(fs.readdirSync(folder).sort(), ['.._.._named', path.basename(there), 'honest.txt'], 'downloads');
    assert.deepEqual(fs.readdirSync(`${top}/downloads`).filter((f) => f.includes('.')), ['victim.crdownload'], 'nothing beside the folder of downloads');
    for (const f of [victim, there]) assert.equal(fs.readFileSync(f, 'utf8'), "somebody else's");
  }

  // A file opened by the client may load what's beside it. The same process may not once it's at a site.
  fs.writeFileSync(`${home}/page.html`, '<script src=beside.js></script>');
  fs.writeFileSync(`${home}/beside.js`, 'var beside = 7');
  const local = await open(`file://${home}/page.html`);
  await wait('the script beside the file', () => local.evaluate('window.beside === 7'));
  await local.goto(url);
  await wait('the site', () => local.evaluate(`document.title === 't'`));
  if (sandbox) {
    const file = fs.openSync(local.note, 'r+'), b = Buffer.alloc(49152);
    fs.writeSync(file, `door=1\nhome=${home}\nchosen=${chosen}\n`, 2);
    fs.writeSync(file, '\x01', 0);
    await wait('the attempts after a file', () => fs.readSync(file, b, 0, 2, 0) && b[1] === 1);
    fs.readSync(file, b, 0, b.length, 16384);
    assert.match(b.toString('utf8', 0, b.indexOf(0)), /^door-secret 0 /m, 'no files any more at a site');
    fs.closeSync(file);
  }
  await assert.rejects(kept.evaluate(`new Promise((ok, bad) => { const s = document.createElement('script'); s.src = 'file://${home}/beside.js'; s.onload = ok; s.onerror = () => bad(new Error('refused')); document.head.append(s); })`), 'a site gets no file by its address');

  // A process may take the next page of its context. It ends with that, or with its page in a profile, and serves nobody else.
  if (sandbox) {
    // With windows none does, and on a busy machine one may be too slow to clean up for the page after it.
    const again = await context(), had = [];
    for (let i = 0; i < 5; i++) { const p = await open(url, again); had.push(p.pid); await p.send('Page.close'); await new Promise((r) => setTimeout(r, 50)); }
    assert.equal(new Set(had).size < 5, !headed, `processes of five pages one after another: ${had}`);
    await local.send('Page.close');
    await wait('the end of a process of the profile', () => !fs.existsSync(`/proc/${local.pid}`));
    await browser.send('Target.disposeBrowserContext', { browserContextId });
    await wait('the end of the process', () => !fs.existsSync(`/proc/${other.pid}`));
    assert.ok(!fs.existsSync(caches.other), 'nothing stays of the context');
    const next = await open(url, await context());
    assert.ok(![kept, other, local].some((p) => p.pid === next.pid), 'a process of its own');
  }
  browser.stop(); await browser.ended;
  sockets.forEach((s) => s.close());
  return results;
}

let bad = 0;
const without = await round(false), withIt = await round(true);
for (const [who, list] of Object.entries(withIt)) for (const { what, possible, why } of list) {
  const before = without[who].find((x) => x.what === what), stays = what.startsWith('+');
  if (possible !== stays) { bad++; console.log(`sandbox: ${what} ${possible ? 'WORKS in' : `is refused (${why}) in`} the page of ${who}`); }
  if (before && !before.possible && !mayBeOff.test(what)) { bad++; console.log(`sandbox: ${what} doesn't work without the sandbox either (${before.why}), so it proves nothing`); }
}
const tried = withIt['the profile'].filter((x) => !x.what.startsWith('+'));
const off = without['the profile'].filter((x) => !x.possible).map((x) => x.what);
console.log(`sandbox${headed ? ' with windows' : ''}: ${tried.length} attempts in a page of the profile and one of another context, ${bad} surprises. Refused by this system to everybody: ${off.join(', ') || 'none'}`);

// Where it can't be had, the browser says so and doesn't start.
const { status, stderr } = spawnSync(program, ['serve', '--webdriver', '--page-sandbox'], { encoding: 'utf8', timeout: 10_000 });
assert.ok(status > 0 && stderr.includes('--page-sandbox'), `${status} ${stderr}`);
process.exit(bad ? 1 : 0);
