// A worker of quick.mjs: renders its part of the pages with the probe and compares the pictures with Chromium's.
import { execFileSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join } from 'node:path';
import { once } from 'node:events';
import { setImmediate } from 'node:timers/promises';
const [{ list, k, dir, refs, out, probe, dsf, mobile }] = await once(process, 'message');
const { getComparator, PNG } = createRequire(import.meta.url)(join(out, 'comparators.cjs')), compare = getComparator('image/png');
// A few pages per process, which gives its memory back with them.
for (let i = 0; i < list.length; i += 6) {
  const file = join(dir, 'list' + k);
  writeFileSync(file, list.slice(i, i + 6).map(p => [join(dir, p.name + '.html'), join(dir, p.name + '.png'), p.w, p.h, dsf, mobile ? 'mobile' : ''].join('\t')).join('\n'));
  execFileSync(probe, [file, join(out, 'www')], { stdio: 'inherit' });
}
function look(p) {
  const a = readFileSync(join(refs, p.name + '.png')), b = readFileSync(join(dir, p.name + '.png'));
  if (a.equals(b)) return { name: p.name, good: true, text: `ok   ${p.name}` };
  const r = compare(b, a);
  if (r?.diff) writeFileSync(join(dir, p.name + '.diff.png'), r.diff);
  const said = r ? /\d+ pixels/.exec(r.errorMessage)?.[0] ?? r.errorMessage : '';
  gc();
  const x = PNG.sync.read(a);
  gc();
  const y = PNG.sync.read(b);
  let any = 0, most = 0, box = [1e9, 1e9, 0, 0];
  if (x.width === y.width) for (let i = 0; i < x.data.length; i += 4) {
    const d = Math.max(Math.abs(x.data[i] - y.data[i]), Math.abs(x.data[i + 1] - y.data[i + 1]), Math.abs(x.data[i + 2] - y.data[i + 2]));
    if (!d) continue;
    any++; most = Math.max(most, d);
    if (d > 24) { const q = i / 4 % x.width, z = Math.floor(i / 4 / x.width); box = [Math.min(box[0], q), Math.min(box[1], z), Math.max(box[2], q), Math.max(box[3], z)]; }
  }
  return { name: p.name, good: !r, text: [r ? 'FAIL' : 'ok  ', p.name, said, `${any} differ, by up to ${most}`, any ? 'in ' + box : ''].join(' ') };
}
const lines = [];
for (const p of list) {
  lines.push(look(p));
  // Decoders are only let go of once this function has returned to the event loop.
  await setImmediate();
  gc();
}
process.send(lines, () => process.disconnect());
