// refuse.mjs PROBE [COUNT]: scripts come to the same when the system refuses memory for machine code, now and then or always, and machine code stays within
// its limit. With out/jsprobe (tests/test262) and refuse.c, on Linux.
import assert from 'node:assert/strict'; import { execFileSync, spawnSync } from 'node:child_process'; import { mkdtempSync, rmSync, writeFileSync } from 'node:fs'; import { tmpdir } from 'node:os'; import { join } from 'node:path';
import { program } from './make.mjs';
const [, , probe, count = 60] = process.argv, LIMIT = 16 << 20, work = mkdtempSync(join(tmpdir(), 'refuse-')); process.on('exit', () => rmSync(work, { recursive: true }));
execFileSync('cc', ['-O1', '-shared', '-fPIC', '-o', join(work, 'refuse.so'), join(import.meta.dirname, 'refuse.c'), '-ldl']);
const list = (name, texts) => { const files = texts.map((t, i) => { const f = join(work, name + i + '.js'); writeFileSync(f, t); return f; }), l = join(work, name + '.cases'); writeFileSync(l, files.map(f => `${f}\teval\t\t\t\n`).join('')); return l; };
const run = (cases, mode, env = {}) => { const r = spawnSync(probe, [cases], { env: { ...process.env, JSPROBE: mode, LD_PRELOAD: join(work, 'refuse.so'), ...env }, encoding: 'utf8', timeout: 100000, maxBuffer: 1 << 28 }), [, refused, most] = /refused (\d+) most (\d+)\n$/.exec(r.stderr) ?? []; return { lines: r.stdout.replace(/^[^\t\n]*\t/gm, '').split('\n'), refused: +refused, most: +most, ended: r.signal ?? r.status }; };
let failed = 0; const check = (what, f) => { try { f(); console.log(what + ': same results'); } catch (e) { failed = 1; console.log(`${what}: FAILED ${e.message}`); } };
const programs = list('p', Array.from({ length: +count }, (_, i) => program(i + 1))), want = run(programs, 'checked'); assert.equal(want.most, 0); assert.equal(want.lines.length, +count + 1);
for (const n of [1, 2, 3, 5, 8, 21, 64]) check(`every ${n}. change of memory refused`, () => {
  const got = run(programs, 'machine', { REFUSE: n }), at = want.lines.findIndex((l, i) => l !== got.lines[i] && !/^"limit/.test(l) && !/^"limit/.test(got.lines[i]));
  assert.equal(at, -1, `program ${at + 1}, ended with ${got.ended}\n  ${got.lines[at]?.slice(0, 300)}\n  ${want.lines[at]?.slice(0, 300)}`); assert.ok(got.refused > 0); });
// More functions than there is room for, all called again at the end.
check('more functions than fit', () => {
  const many = list('m', [`const l = []; let n = 0; for (let i = 0; i < 6000; i++) { const f = new Function('a', 'let n = a;' + Array.from({ length: 40 }, (_, k) => 'n = (n * ' + (k + 3) + ' + ' + i + ') & 65535; if (n & 1) n ^= a;').join('') + 'return n'); l.push(f); n += f(i) + f(i + 1); } for (const f of l) n += f(7); n`]), a = run(many, 'checked'), b = run(many, 'machine');
  assert.match(a.lines[0], /result: \d+/); assert.deepEqual(b.lines, a.lines); assert.ok(b.most > LIMIT - (1 << 20) && b.most <= LIMIT, `${b.most} bytes of machine code`); });
process.exit(failed);
