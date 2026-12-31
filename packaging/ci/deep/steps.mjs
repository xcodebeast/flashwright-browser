// usage: node steps.mjs ROUNDS name=program... : the steps of the part "deep page", median ms per build, and the processor time of the whole.
import http from 'node:http'; import fs from 'node:fs'; import { spawn, spawnSync } from 'node:child_process';
const [rounds, ...given] = process.argv.slice(2), builds = given.map((x) => x.split(/=(.*)/s).slice(0, 2));
const page = `<!doctype html><title>x</title><style>.a:has(.b) i{color:red}div{display:flow-root}</style><body><iframe id=fr></iframe><div id=box></div><script>
var s=[],t=performance.now(),d,step=(n,f)=>{try{f()}catch(e){n+='!'}var u=performance.now();s.push([n,+(u-t).toFixed(1)]);t=u};
step('build',()=>{d=document.createElement('div');var t=d;for(var i=0;i<2e4;i++){var c=document.createElement(i%2?'span':'div');t.append(c);t=c}});
step('insert',()=>box.replaceChildren(d));step('height',()=>box.offsetHeight);step('innerHTML',()=>box.innerHTML.length);step('innerText',()=>box.innerText);step('clone',()=>d.cloneNode(true));step('remove',()=>box.replaceChildren());
document.title='done'</script>`;
const server = http.createServer((q, r) => { r.writeHead(200, { 'content-type': 'text/html' }); r.end(page); });
await new Promise((ok) => server.listen(0, '127.0.0.1', ok)); const url = `http://127.0.0.1:${server.address().port}/`;
const mac = process.platform === 'darwin', posix = process.platform !== 'win32';
const once = (bin, sample) => new Promise((ok) => { const a = [bin, 'eval', url, '--script', 'JSON.stringify(s)'], t = performance.now(), p = posix && !sample ? spawn('/bin/bash', ['-c', 'TIMEFORMAT="cpu %U %S"; time "$@"', 'x', ...a]) : spawn(a[0], a.slice(1)); let out = '', err = ''; p.stdout.on('data', (d) => out += d); p.stderr.on('data', (d) => err += d);
  if (sample) spawn('sample', [String(p.pid), '4', '1', '-mayDie', '-file', sample], { stdio: 'ignore' });
  p.on('close', () => { let v = []; try { v = JSON.parse(JSON.parse(out.trim())) } catch { try { v = JSON.parse(out.trim()) } catch { console.log(out.slice(0, 200), err.slice(-200)) } } const c = err.match(/cpu ([\d.]+) ([\d.]+)/); ok({ ms: performance.now() - t, v, user: c ? +c[1] * 1000 : NaN, sys: c ? +c[2] * 1000 : NaN }) }); });
const median = (l) => [...l].sort((a, b) => a - b)[l.length >> 1], got = {};
for (let i = 0; i < +rounds; i++) for (const [name, bin] of i % 2 ? [...builds].reverse() : builds) { const r = await once(bin), g = got[name] ??= {}; for (const [k, v] of [...r.v, ['whole', r.ms], ['user', r.user], ['system', r.sys]]) (g[k] ??= []).push(v); }
console.log(''.padEnd(12), builds.map(([n]) => n.padStart(26)).join(''));
for (const k of Object.keys(got[builds[0][0]])) console.log(k.padEnd(12), builds.map(([n]) => { const l = got[n][k] ?? [NaN]; return `${median(l).toFixed(0)} (${Math.min(...l).toFixed(0)}-${Math.max(...l).toFixed(0)})`.padStart(26); }).join(''));
if (mac) for (const [name, bin] of [builds[0], builds.at(-1)]) { const f = `/tmp/sample-${name}.txt`; await once(bin, f); await new Promise((r) => setTimeout(r, 6000)); if (!fs.existsSync(f)) { console.log('no sample'); continue; }
  const text = fs.readFileSync(f, 'utf8'); console.log(`--- ${name}: top of stack`); console.log(text.slice(text.indexOf('Sort by top of stack')).split('\n').slice(0, 30).join('\n')); }
server.close(); server.closeAllConnections();
