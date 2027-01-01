// modes.mjs PROBE FROM COUNT: runs random programs in each of the engine's ways to run a script, with out/jsprobe (tests/test262), and compares
// their values with V8's. JSPROBE says which way: tests/test262/main.blood. Programs that V8 doesn't finish, in time or in its memory, don't count.
import vm from 'node:vm'; import { execFile } from 'node:child_process'; import { availableParallelism, tmpdir } from 'node:os'; import { mkdtempSync, rmSync, writeFileSync } from 'node:fs'; import { join } from 'node:path'; import { fileURLToPath } from 'node:url';
import { program } from './make.mjs';
const [, , probe, from, count] = process.argv, MODES = ['machine', 'quick', 'checked'], BATCH = 100;
if (probe === '--v8') {
  for (let s = +from; s < +from + +count; s++) { let r; try { r = 'result: ' + vm.runInNewContext(program(s), {}, { timeout: 2000 }); } catch (e) { r = e.code === 'ERR_SCRIPT_EXECUTION_TIMEOUT' ? null : 'throw'; } await new Promise(done => process.stdout.write(JSON.stringify(r) + '\n', done)); }
  process.exit(0);
}
const work = mkdtempSync(join(tmpdir(), 'random-'));
const lines = text => text.split('\n').slice(0, -1).map(l => { try { return JSON.parse(l); } catch { return null; } });
const v8 = (at, n) => new Promise(done => execFile(process.execPath, ['--max-old-space-size=300', fileURLToPath(import.meta.url), '--v8', at, n], { maxBuffer: 1 << 28 }, (e, out) => done(lines(out))));
const expected = async (at, n) => { const all = []; while (all.length < n) { all.push(...await v8(at + all.length, n - all.length)); if (all.length < n) all.push(null); } return all; };
const run = (mode, cases) => new Promise(done => execFile(probe, [cases], { env: { ...process.env, JSPROBE: mode }, timeout: 120000, maxBuffer: 1 << 28 }, (e, out) => done({ e, got: lines(out.replace(/^[^\t\n]*\t/gm, '')) })));
let differ = 0, ran = 0, skipped = 0, next = +from; const end = next + +count;
const worker = async () => { while (next < end) { const at = next, n = Math.min(BATCH, end - at); next += n;
  const want = await expected(at, n), seeds = want.flatMap((w, i) => w === null ? [] : [at + i]), files = seeds.map(s => join(work, s + '.js')), cases = join(work, at + '.cases');
  files.forEach((f, i) => writeFileSync(f, program(seeds[i]))); writeFileSync(cases, files.map(f => `${f}\teval\t\t\t\n`).join(''));
  for (const mode of MODES) { const { e, got } = await run(mode, cases); if (got.length < seeds.length) { differ++; console.log(`${seeds[got.length]} ${mode}: ended with ${e?.signal ?? e?.code}`); }
    got.forEach((l, i) => { l = /^(throw|parse)/.test(l) ? 'throw' : l; const w = want[seeds[i] - at]; if (l === w || l === 'limit') return; differ++; const a = String(l).split('\n'), b = w.split('\n'), k = a.findIndex((x, j) => x !== b[j]); if (differ < 30) console.log(`${seeds[i]} ${mode}: line ${k}\n  ours ${a[k]?.slice(0, 300)}\n  V8   ${b[k]?.slice(0, 300)}`); }); }
  for (const f of [...files, cases]) rmSync(f); ran += seeds.length; skipped += n - seeds.length; } };
await Promise.all(Array.from({ length: availableParallelism() }, worker)); rmSync(work, { recursive: true }); console.log(`${ran} programs in ${MODES.length} ways, ${differ} differ, ${skipped} that V8 doesn't finish`); process.exit(differ || !ran ? 1 : 0);
