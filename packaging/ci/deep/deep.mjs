// usage: node deep.mjs ROUNDS name=program... : the page of tests/smoke/depth.mjs in several builds in turn, and what each of its parts takes.
import http from 'node:http'; import os from 'node:os'; import { spawnSync, spawn } from 'node:child_process'; import { DEEP } from '../../../tests/smoke/depth.mjs';
const [rounds, ...given] = process.argv.slice(2), builds = given.map((x) => x.split(/=(.*)/s).slice(0, 2));
const timed = DEEP.replace('var out = []', 'var spent = [], out = []').replace('function run(name, make) {', 'function run(name, make) { var t0 = performance.now(); run_(name, make, (n) => spent.push([name, +(performance.now() - t0).toFixed(1), n])) }\nfunction run_(name, make, told) {')
  .replace("(n > 5 ? '' : ' at ' + n)) }", "(n > 5 ? '' : ' at ' + n)) }\n  told(n)");
if (timed.split('told').length !== 3) throw Error('the page changed');
const turns = (n) => `<!doctype html><title>t</title><script>var a=new Float64Array(64),t0=performance.now();for(var k=0;k<${n};k++){for(var i=0;i<64;i++)a[i]=a[i]+i}document.title=(performance.now()-t0).toFixed(1)</script>`;
const server = http.createServer((q, r) => { r.writeHead(200, { 'content-type': 'text/html' }); r.end(q.url === '/deep' ? DEEP : q.url === '/timed' ? timed : turns(20000)); });
await new Promise((ok) => server.listen(0, '127.0.0.1', ok)); const base = `http://127.0.0.1:${server.address().port}`;
const once = (bin, url, script) => new Promise((ok) => { const t = performance.now(), p = spawn(bin, ['eval', url, '--script', script]); let out = '', err = ''; p.stdout.on('data', (d) => out += d); p.stderr.on('data', (d) => err += d);
  p.on('close', (code) => { let v = out.trim(); try { v = JSON.parse(v) } catch {} ok({ ms: Math.round(performance.now() - t), v, code, err }) }); });
const median = (l) => [...l].sort((a, b) => a - b)[l.length >> 1];
console.log(os.platform(), os.cpus()[0].model, os.cpus().length);
const whole = {}, parts = {}, short = {};
for (let i = 0; i < +rounds; i++) for (const [name, bin] of i % 2 ? [...builds].reverse() : builds) {
  const a = await once(bin, `${base}/deep`, 'document.title'); (whole[name] ??= []).push(a.v === 'deep done' ? a.ms : `${a.ms}:${a.v}`);
  const b = await once(bin, `${base}/timed`, 'JSON.stringify(spent)'); try { for (const [k, ms, n] of JSON.parse(b.v)) ((parts[k] ??= {})[name] ??= []).push([ms, n]); } catch { console.log(name, String(b.v).slice(0, 200), b.err.slice(-300)); }
  (short[name] ??= []).push((await once(bin, `${base}/short`, 'document.title')).v);
}
for (const [name] of builds) console.log(`${name.padEnd(12)} page ${whole[name].join(' ')}   loops ${short[name].join(' ')}`);
const names = builds.map(([n]) => n), sums = names.map(() => 0);
console.log(''.padEnd(20), names.map((n) => n.padStart(16)).join(''));
for (const [k, of] of Object.entries(parts)) { const m = names.map((n) => median((of[n] ?? [[NaN]]).map((x) => x[0]))); m.forEach((x, i) => sums[i] += x || 0); console.log(k.padEnd(20), names.map((n, i) => `${m[i]} (${of[n]?.[0][1]})`.padStart(16)).join('')); }
console.log('sum'.padEnd(20), sums.map((x) => x.toFixed(0).padStart(16)).join(''));
server.close(); server.closeAllConnections();
