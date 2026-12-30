// Puts the same part of Chromium's picture, ours and the diff side by side, enlarged. node crop.mjs OUT REPORT NAME X Y W H [ZOOM] → OUT/crop.png
import { createRequire } from 'node:module';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
const [out, report, name, ...n] = process.argv.slice(2), [x0, y0, w, h, zoom = 4] = n.map(Number);
const { PNG } = createRequire(import.meta.url)(join(resolve(out), 'comparators.cjs'));
const files = [join(out, 'chromium', name + '.png'), join(out, report, name + '.png'), join(out, report, name + '.diff.png')].filter(existsSync);
const to = new PNG({ width: (w * zoom + 8) * files.length, height: h * zoom });
to.data.fill(255);
files.map(f => PNG.sync.read(readFileSync(f))).forEach((p, k) => {
  for (let y = 0; y < h * zoom; y++) for (let x = 0; x < w * zoom; x++) {
    const a = ((y0 + Math.floor(y / zoom)) * p.width + x0 + Math.floor(x / zoom)) * 4, b = (y * to.width + k * (w * zoom + 8) + x) * 4;
    if (x0 + x / zoom < p.width && a < p.data.length) p.data.copy(to.data, b, a, a + 4);
  }
});
writeFileSync(join(out, 'crop.png'), PNG.sync.write(to));
