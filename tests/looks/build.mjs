// Builds the corpus into OUT/www. Usage: node build.mjs OUT FLASHWRIGHT_CHECKOUT
import { execFileSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const [out, flashwright] = process.argv.slice(2).map(p => resolve(p));
const www = join(out, 'www'), deps = join(out, 'deps'), mods = join(deps, 'node_modules');
mkdirSync(deps, { recursive: true });
for (const f of ['package.json', 'bun.lock']) cpSync(join(here, f), join(deps, f));
if (!existsSync(mods)) execFileSync('bun', ['install', '--frozen-lockfile', '--ignore-scripts'], { cwd: deps, stdio: 'inherit' });
rmSync(www, { recursive: true, force: true });
cpSync(join(here, 'pages'), www, { recursive: true });
cpSync(join(flashwright, 'tests/assets'), join(www, 'assets'), { recursive: true });
cpSync(join(flashwright, 'bench/apps/todomvc/assets'), join(www, 'todomvc'), { recursive: true });
cpSync(join(flashwright, 'bench/apps/svgomg/assets'), join(www, 'svgomg'), { recursive: true });
execFileSync('bun', ['site/build.ts', join(www, 'site')], { cwd: flashwright, stdio: 'ignore' });
const assets = { 'photo.jpg': join(here, '../corpus/assets/photo1.jpg'), 'pptr.png': join(www, 'assets/pptr.png'), 'digits': join(www, 'assets/digits'), 'logo.webp': join(flashwright, 'site/logo.webp'),
  'chart.js': join(mods, 'chart.js/dist/chart.umd.js'), 'bootstrap.css': join(mods, 'bootstrap/dist/css/bootstrap.min.css'), 'radix.css': join(mods, '@radix-ui/themes/styles.css') };
for (const [to, from] of Object.entries(assets)) cpSync(from, join(www, to), { recursive: true });

const work = join(deps, 'work');
rmSync(work, { recursive: true, force: true });
cpSync(join(here, 'apps'), join(work, 'apps'), { recursive: true });
cpSync(join(here, 'pages'), join(work, 'pages'), { recursive: true });
const fonts = [['@fontsource-variable/inter', ['index']], ...['roboto', 'open-sans', 'lato', 'poppins', 'merriweather', 'playfair-display', 'fira-code'].map(f => [`@fontsource/${f}`, ['400', '700', ...(f === 'roboto' ? ['300', '500'] : [])]])];
writeFileSync(join(work, 'fonts.css'), fonts.flatMap(([p, files]) => files.map(f => `@import "${p}/${f}.css";`)).join('\n'));
writeFileSync(join(work, 'bootstrap-icons.css'), '@import "bootstrap-icons/font/bootstrap-icons.css";');
for (const [to, from] of [['node_modules/todomvc-common/base.css', 'base.css'], ['node_modules/todomvc-app-css/index.css', 'index.css'], ['node_modules/director/build/director.js', 'director.js'], ['js/bundle.js', 'bundle.js']]) cpSync(join(www, 'todomvc', from), join(www, 'todomvc', to));
const { build } = await import(join(mods, 'esbuild/lib/main.js'));
await build({ entryPoints: [join(work, 'fonts.css'), join(work, 'bootstrap-icons.css'), ...['mui', 'shadcn', 'radix'].map(a => join(work, 'apps', a + '.jsx'))], entryNames: '[name]', bundle: true, minify: true, outdir: www, jsx: 'automatic',
  loader: { '.woff2': 'file', '.woff': 'file' }, define: { 'process.env.NODE_ENV': '"production"' }, logLevel: 'error' });
execFileSync(join(mods, '.bin/tailwindcss'), ['-i', join(work, 'apps/tailwind.css'), '-o', join(www, 'tailwind.css'), '--minify'], { cwd: deps, stdio: 'ignore' });
await build({ stdin: { contents: `export * from './packages/utils/comparators'; export { PNG } from 'pngjs';`, resolveDir: flashwright, loader: 'ts' }, bundle: true, platform: 'node', format: 'cjs', outfile: join(out, 'comparators.cjs'), alias: { '@isomorphic': join(flashwright, 'packages/isomorphic') }, logLevel: 'error' });
const head = (title, css) => `<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>${title}</title>${css.map(c => `<link rel=stylesheet href=/${c}>`).join('')}<script>if(/dark/.test(location.search))document.documentElement.classList.add('dark')</script>`;
writeFileSync(join(www, 'mui.html'), head('MUI', ['fonts.css']) + '<body><div id=root></div><script src=/mui.js></script>');
writeFileSync(join(www, 'shadcn.html'), head('shadcn', ['fonts.css', 'tailwind.css']) + `<body class=app style="font-family:'Inter Variable',sans-serif"><div id=root></div><script src=/shadcn.js></script>`);
writeFileSync(join(www, 'radix.html'), head('Radix Themes', ['radix.css']) + '<body style="margin:0"><div id=root></div><script src=/radix.js></script>');
console.log('built', www, readFileSync(join(www, 'tailwind.css')).length);
