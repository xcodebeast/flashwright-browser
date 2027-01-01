// The browser at the end of a pipe, for the checks in this folder.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import path from 'node:path';

const windows = process.platform === 'win32';
const running = new Set();
process.on('exit', () => running.forEach((b) => b.kill('SIGKILL')));

/** A browser with this environment. `send` is for commands, `open` for pages, and `evaluate` runs in the first one, at `url`. */
export async function startBrowser(program, env, { url = 'about:blank', args = [] } = {}) {
  const browser = spawn(path.resolve(program), ['--headless', '--remote-debugging-pipe', ...args], { env, stdio: ['ignore', 'ignore', 'inherit', windows ? 'overlapped' : 'pipe', windows ? 'overlapped' : 'pipe'] });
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
  const open = async (url, context = {}) => {
    const { targetId } = await send('Target.createTarget', { url: 'about:blank', ...context });
    const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true });
    const goto = async (to) => { const { errorText } = await send('Page.navigate', { url: to }, sessionId); assert.equal(errorText, undefined, to); };
    if (url !== 'about:blank') await goto(url);
    const evaluate = async (expression) => {
      const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }, sessionId);
      assert.equal(r.exceptionDetails, undefined, expression);
      return r.result.value;
    };
    return { goto, evaluate, send: (method, params) => send(method, params, sessionId) };
  };
  const { evaluate } = await open(url);
  await evaluate('1');
  return { pid: browser.pid, send, open, evaluate, ended: new Promise((r) => browser.on('exit', (code) => r(code))), stop: () => { running.delete(browser); browser.kill('SIGKILL'); } };
}
