#!/usr/bin/env node
// page-env.mjs PROGRAM: starts the browser with secrets in its environment and reads what its page processes got. Linux.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

setTimeout(() => { console.error('page-env: took over 30 seconds'); process.exit(1); }, 30_000).unref();
const secret = { GITHUB_TOKEN: 'secret-1', AWS_SECRET_ACCESS_KEY: 'secret-2', LC_BW_SESSION: 'secret-3', LD_SDK_KEY: 'secret-4', HTTPS_PROXY: 'http://me:secret-5@127.0.0.1', BLOOD_BROWSER_TOKEN_FILE: '/secret-6' };
const useful = { TZ: 'Asia/Tokyo', LANG: 'C.UTF-8', HOME: process.env.HOME ?? '/', FAKETIME: '@2020-01-01' };
const browser = spawn(path.resolve(process.argv[2]), ['--headless', '--remote-debugging-pipe'],
  { env: { ...secret, ...useful, BLOOD_BROWSER_PAGE_ENV: 'FAKETIME' }, stdio: ['ignore', 'ignore', 'inherit', 'pipe', 'pipe'] });
process.on('exit', () => browser.kill('SIGKILL'));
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
const { result } = await send('Runtime.evaluate', { expression: 'new Date(0).getHours()' }, sessionId);
assert.equal(result.value, 9, 'TZ reaches the page');

const pages = fs.readdirSync(`/proc/${browser.pid}/task`).flatMap((t) => fs.readFileSync(`/proc/${browser.pid}/task/${t}/children`, 'utf8').split(' ').filter(Boolean));
assert.ok(pages.length > 0, 'there are page processes');
for (const pid of pages) {
  const env = Object.fromEntries(fs.readFileSync(`/proc/${pid}/environ`, 'utf8').split('\0').filter(Boolean).map((e) => [e.slice(0, e.indexOf('=')), e.slice(e.indexOf('=') + 1)]));
  assert.deepEqual(env, useful, `the environment of ${fs.readFileSync(`/proc/${pid}/cmdline`, 'utf8').split('\0')[1]}`);
}
console.log(`page-env: ${pages.length} page processes got ${Object.keys(useful).join(', ')} and nothing else`);
process.exit(0);
