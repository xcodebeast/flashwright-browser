#!/usr/bin/env node
// page-env.mjs PROGRAM: starts the browser with secrets in its environment and reads what its page processes got. Then starts it
// with hardly any environment, as launch({ env }) can, and looks whether a page still loads and has the same fonts.
import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import path from 'node:path';

setTimeout(() => { console.error('page-env: took over 90 seconds'); process.exit(1); }, 90_000).unref();
const windows = process.platform === 'win32';
const running = new Set();
process.on('exit', () => running.forEach((b) => b.kill('SIGKILL')));

/** A browser with this environment and `evaluate` in a page of it. */
async function start(env, url = 'about:blank') {
  const browser = spawn(path.resolve(process.argv[2]), ['--headless', '--remote-debugging-pipe'], { env, stdio: ['ignore', 'ignore', 'inherit', windows ? 'overlapped' : 'pipe', windows ? 'overlapped' : 'pipe'] });
  running.add(browser);
  let text = '', last = 0;
  const waiting = new Map();
  browser.stdio[4].on('data', (d) => {
    const parts = (text += d).split('\0');
    text = parts.pop();
    for (const m of parts.map((p) => JSON.parse(p))) waiting.get(m.id)?.(m);
  });
  const send = (method, params = {}, sessionId) => new Promise((resolve, reject) => {
    waiting.set(++last, (m) => (m.error ? reject(new Error(`${method}: ${m.error.message}`)) : resolve(m.result)));
    browser.stdio[3].write(JSON.stringify({ id: last, method, params, sessionId }) + '\0');
  });
  const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
  const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true });
  if (url !== 'about:blank') { const { errorText } = await send('Page.navigate', { url }, sessionId); assert.equal(errorText, undefined, url); }
  const evaluate = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }, sessionId);
    assert.equal(r.exceptionDetails, undefined, expression);
    return r.result.value;
  };
  return { pid: browser.pid, evaluate, stop: () => { running.delete(browser); browser.kill('SIGKILL'); } };
}

/** The environment of every child of `pid`, as NAME=value. */
function environments(pid) {
  if (process.platform === 'linux') {
    const pids = fs.readdirSync(`/proc/${pid}/task`).flatMap((t) => fs.readFileSync(`/proc/${pid}/task/${t}/children`, 'utf8').split(' ').filter(Boolean));
    return pids.map((p) => fs.readFileSync(`/proc/${p}/environ`, 'utf8').split('\0').filter(Boolean));
  }
  if (process.platform === 'darwin') {
    const pids = execFileSync('pgrep', ['-P', `${pid}`], { encoding: 'utf8' }).trim().split('\n');
    // `ps` puts the environment behind the arguments. None of our values has a space.
    return pids.map((p) => execFileSync('ps', ['-Eww', '-o', 'command=', '-p', p], { encoding: 'utf8' }).trim().split(' ').filter((w) => /^\w+=/.test(w)));
  }
  return JSON.parse(execFileSync('powershell', ['-NoProfile', '-Command', `
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Text;
public static class Env {
  [DllImport("ntdll")] static extern int NtQueryInformationProcess(IntPtr p, int what, IntPtr[] into, int size, out int got);
  [DllImport("kernel32")] static extern IntPtr OpenProcess(int access, bool inherit, int pid);
  [DllImport("kernel32")] static extern bool ReadProcessMemory(IntPtr p, IntPtr at, byte[] into, IntPtr size, out IntPtr got);
  static long Word(IntPtr p, long at) { var b = new byte[8]; IntPtr n; if (!ReadProcessMemory(p, (IntPtr)at, b, (IntPtr)8, out n)) throw new Exception("read"); return BitConverter.ToInt64(b, 0); }
  public static string[] Of(int pid) {
    var p = OpenProcess(0x410, false, pid); var info = new IntPtr[6]; int got; NtQueryInformationProcess(p, 0, info, 48, out got);
    long about = Word(p, (long)info[1] + 0x20), at = Word(p, about + 0x80), size = Word(p, about + 0x3F0);
    var b = new byte[size]; IntPtr n; if (!ReadProcessMemory(p, (IntPtr)at, b, (IntPtr)size, out n)) throw new Exception("read");
    return Encoding.Unicode.GetString(b).Split(new[] { (char)0 }, StringSplitOptions.RemoveEmptyEntries);
  }
}
'@
$all = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=${pid}" | Where-Object Name -like 'flashwright*' | ForEach-Object { , @([Env]::Of($_.ProcessId)) })
ConvertTo-Json -Compress -Depth 3 -InputObject $all`], { encoding: 'utf8' }));
}

/** What the descriptors of every child of `pid` lead to. Linux. */
const descriptors = (pid) => fs.readdirSync(`/proc/${pid}/task`).flatMap((t) => fs.readFileSync(`/proc/${pid}/task/${t}/children`, 'utf8').split(' ').filter(Boolean)).flatMap((p) => fs.readdirSync(`/proc/${p}/fd`).flatMap((n) => { try { return [fs.readlinkSync(`/proc/${p}/fd/${n}`)]; } catch { return []; } }));

const secret = { GITHUB_TOKEN: 'secret-1', AWS_SECRET_ACCESS_KEY: 'secret-2', LC_BW_SESSION: 'secret-3', LD_SDK_KEY: 'secret-4', HTTPS_PROXY: 'http://me:secret-5@127.0.0.1', BLOOD_BROWSER_TOKEN_FILE: '/secret-6' };
const useful = { TZ: 'Asia/Tokyo', LANG: 'C.UTF-8', HOME: process.env.HOME ?? '/', FAKETIME: '@2020-01-01' };
const server = http.createServer((q, r) => { r.setHeader('content-type', 'text/html'); r.end('<!doctype html><title>small</title><p>x'); }).listen(0);
await new Promise((r) => server.on('listening', r));
const url = `http://localhost:${server.address().port}/`;
const widths = `(() => { const c = document.createElement('canvas').getContext('2d'); return ['no-such-font', 'serif', 'sans-serif', 'monospace', 'Arial', 'Courier New', 'Georgia', 'Verdana'].map((f) => { c.font = '40px "' + f + '"'; if (/^(sans-)?serif$|^monospace$/.test(f)) c.font = '40px ' + f; return Math.round(c.measureText('mmiillWWaa漢').width * 10); }); })()`;

const rich = await start({ ...(windows ? process.env : {}), ...secret, ...useful, BLOOD_BROWSER_PAGE_ENV: 'FAKETIME' }, url);
assert.equal(await rich.evaluate('new Date(0).getHours()'), 9, 'TZ reaches the page');
const pages = environments(rich.pid);
assert.ok(pages.length > 0, 'there are page processes');
const windowsOwn = /^(systemroot|systemdrive|windir|temp|tmp|userprofile|localappdata)$/i;
for (const all of pages) {
  assert.ok(!all.join('\n').includes('secret-'), `no secrets: ${all.map((e) => e.split('=')[0])}`);
  const env = Object.fromEntries(all.map((e) => [e.slice(0, e.indexOf('=')), e.slice(e.indexOf('=') + 1)]).filter(([n]) => !windows || !windowsOwn.test(n)));
  assert.deepEqual(env, useful);
}
console.log(`page-env: ${pages.length} page processes got only ${pages[0].map((e) => e.split('=')[0]).join(', ')}`);
if (process.platform === 'linux') {
  const pipe = [3, 4].map((n) => fs.readlinkSync(`/proc/${rich.pid}/fd/${n}`)), theirs = descriptors(rich.pid);
  assert.ok(!pipe.some((p) => theirs.includes(p)), `page processes don't have the pipe of the client: ${theirs}`);
}
rich.stop();

const full = await start(process.env, url), small = await start({ ONLY: 'this' }, url);
assert.equal(await small.evaluate('document.title'), 'small', 'a page loads by name');
const [a, b] = [await full.evaluate(widths), await small.evaluate(widths)];
assert.deepEqual(b, a, 'the same fonts');
if (process.platform !== 'linux') assert.notEqual(b[6], b[0], 'fonts of the system');
const [inFull, inSmall] = [await full.evaluate('Intl.DateTimeFormat().resolvedOptions().timeZone'), await small.evaluate('Intl.DateTimeFormat().resolvedOptions().timeZone')];
console.log(`page-env: with only one variable of its own, ${environments(small.pid).map((e) => `[${e.map((v) => v.split('=')[0])}]`)} in the page process, a page loads and has the same fonts (${b}), zone ${inSmall} (else ${inFull})`);
process.exit(0);
