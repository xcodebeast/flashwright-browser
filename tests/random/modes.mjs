// modes.mjs PROBE FROM COUNT: runs random programs in each of the engine's ways to run a script, with out/jsprobe (tests/test262), and compares
// their values with V8's. JSPROBE says which way: tests/test262/main.blood.
import vm from 'node:vm'; import { execFile } from 'node:child_process'; import { availableParallelism, tmpdir } from 'node:os'; import { mkdtempSync, rmSync, writeFileSync } from 'node:fs'; import { join } from 'node:path';
import { program } from './make.mjs';
const [, , probe, from, count] = process.argv, MODES = ['machine', 'quick', 'checked'], BATCH = 100, work = mkdtempSync(join(tmpdir(), 'random-'));
const expected = text => { try { return 'result: ' + vm.runInNewContext(text, {}, { timeout: 5000 }); } catch { return 'throw'; } };
const run = (mode, cases) => new Promise(done => execFile(probe, [cases], { env: { ...process.env, JSPROBE: mode }, timeout: 120000, maxBuffer: 1 << 28 }, (e, out) => done({ e, lines: out.split('\n').filter(Boolean).map(l => JSON.parse(l.slice(l.indexOf('\t') + 1))) })));
let differ = 0, ran = 0, next = +from; const end = next + +count;
const worker = async () => { while (next < end) { const at = next, seeds = Array.from({ length: Math.min(BATCH, end - at) }, (_, i) => at + i); next += BATCH;
  const texts = seeds.map(program), want = texts.map(expected), files = seeds.map(s => join(work, s + '.js')), cases = join(work, at + '.cases');
  files.forEach((f, i) => writeFileSync(f, texts[i])); writeFileSync(cases, files.map(f => `${f}\teval\t\t\t\n`).join(''));
  for (const mode of MODES) { const { e, lines } = await run(mode, cases); if (lines.length < seeds.length) { differ++; console.log(`${seeds[lines.length]} ${mode}: ended with ${e?.signal ?? e?.code}`); }
    lines.forEach((l, i) => { const got = l.startsWith('throw') ? 'throw' : l; if (got === want[i] || got === 'limit') return; differ++; const a = got.split('\n'), w = want[i].split('\n'), n = a.findIndex((x, j) => x !== w[j]); if (differ < 30) console.log(`${seeds[i]} ${mode}: line ${n}\n  ours ${a[n]?.slice(0, 300)}\n  V8   ${w[n]?.slice(0, 300)}`); }); }
  for (const f of [...files, cases]) rmSync(f); ran += seeds.length; } };
await Promise.all(Array.from({ length: availableParallelism() }, worker)); rmSync(work, { recursive: true }); console.log(`${ran} programs in ${MODES.length} ways, ${differ} differ`); process.exit(differ ? 1 : 0);
