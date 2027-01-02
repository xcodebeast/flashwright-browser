// build.mjs OUT: one script per kernel in OUT, each with the page's `kernel`. Needs the packages of package.json in OUT/node_modules.
import { mkdirSync, readFileSync, writeFileSync } from 'fs'; import { join, resolve } from 'path'; import { createRequire } from 'module';
import { names } from './names.mjs';
const here = import.meta.dirname, out = resolve(process.argv[2]), { buildSync } = createRequire(join(out, 'x.js'))('esbuild'); mkdirSync(out, { recursive: true });
const octane = { 'objects: richards': 'richards', 'float: navier-stokes': 'navier-stokes', 'garbage: splay': 'splay', 'objects: ray tracer': 'raytrace' };
const library = { 'library: zod': 'zod', 'library: TypeScript': 'typescript', 'library: acorn': 'acorn', 'library: marked': 'marked', 'library: React to HTML': 'react' }, none = join(out, 'none.cjs'); writeFileSync(none, '');
names.forEach((name, i) => {
  if (octane[name]) { writeFileSync(join(out, i + '.js'), `globalThis.kernel = (() => { let b; function BenchmarkSuite(n, r, l) { b = l[0]; } function Benchmark(n, a, c, d, run, setup) { this.run = run; this.setup = setup; }\n${readFileSync(join(here, 'octane', octane[name] + '.js'), 'utf8')}\nreturn { setup: b.setup, run: b.run }; })();`); return; }
  const file = library[name], text = file ? readFileSync(join(here, 'library', file + '.js'), 'utf8') : readFileSync(join(here, 'own.js'), 'utf8') + `\nglobalThis.kernel = own[${JSON.stringify(name)}];`;
  buildSync({ stdin: { contents: text, resolveDir: out, loader: 'js' }, bundle: true, minify: !!file, treeShaking: true, define: { 'process.env.NODE_ENV': '"production"' }, platform: 'browser', alias: { fs: none, path: none, os: none, inspector: none, perf_hooks: none }, format: 'iife', outfile: join(out, i + '.js'), logLevel: 'error' });
});
