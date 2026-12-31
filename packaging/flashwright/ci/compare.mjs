#!/usr/bin/env node
// compare.mjs REPORTS REFERENCE SYSTEM: counts the results of Flashwright's suites and lists what failed on SYSTEM only.
// REPORTS holds JSON reports called <system>-<suite>-<shard>.json.
import fs from 'node:fs';
import path from 'node:path';

const [dir, reference, system] = process.argv.slice(2);
const read = (name) => {
  const tests = new Map();
  for (const file of fs.readdirSync(dir).filter((f) => f.startsWith(`${name}-`) && f.endsWith('.json'))) {
    const suite = file.slice(name.length + 1).split('-')[0];
    const walk = (s, titles) => {
      for (const x of s.suites ?? []) walk(x, [...titles, x.title]);
      for (const spec of s.specs ?? []) for (const t of spec.tests) {
        const last = t.results.at(-1);
        const why = (last?.error?.message ?? last?.status ?? '').replace(/\x1b\[[\d;]*m/g, '').split('\n').filter((l) => l.trim()).slice(0, 3).join(' | ').slice(0, 260);
        tests.set(`${suite}: ${spec.file} › ${[...titles.slice(1), spec.title].join(' › ')}`, { status: t.status, why });
      }
    };
    walk({ suites: JSON.parse(fs.readFileSync(path.join(dir, file))).suites }, []);
  }
  return tests;
};
const want = read(reference), got = read(system);
for (const [name, tests] of [[reference, want], [system, got]]) {
  const count = {};
  for (const [title, { status }] of tests) { const suite = title.split(':')[0]; (count[suite] ??= {})[status] = (count[suite][status] ?? 0) + 1; }
  console.log(name, JSON.stringify(count));
}
const failed = [...got].filter(([, t]) => t.status === 'unexpected');
const only = failed.filter(([title]) => want.get(title)?.status !== 'unexpected');
console.log(`\n${failed.length} failed on ${system}, ${only.length} of them not on ${reference}:`);
for (const [title, { why }] of only.sort()) console.log(`${title}\n    ${why}`);
const back = [...want].filter(([title, t]) => t.status === 'unexpected' && got.get(title)?.status === 'expected');
console.log(`\n${back.length} failed on ${reference} only:\n${back.map(([t]) => t).sort().join('\n')}`);
