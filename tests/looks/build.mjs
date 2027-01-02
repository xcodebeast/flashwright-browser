// Builds the corpus into OUT/www. Usage: node build.mjs OUT FLASHWRIGHT_CHECKOUT
import { execFileSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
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
cpSync(join(flashwright, 'packages/playwright-core/lib/vite/traceViewer'), join(www, 'trace'), { recursive: true });
execFileSync('bun', ['site/build.ts', join(www, 'site')], { cwd: flashwright, stdio: 'ignore' });
const assets = { 'photo.jpg': join(here, '../corpus/assets/photo1.jpg'), 'pptr.png': join(www, 'assets/pptr.png'), 'digits': join(www, 'assets/digits'), 'logo.webp': join(flashwright, 'site/logo.webp'),
  'chart.js': join(mods, 'chart.js/dist/chart.umd.js'), 'bootstrap.css': join(mods, 'bootstrap/dist/css/bootstrap.min.css'), 'radix.css': join(mods, '@radix-ui/themes/styles.css'),
  'bulma.css': join(mods, 'bulma/css/bulma.min.css'), 'pico.css': join(mods, '@picocss/pico/css/pico.min.css'), 'foundation.css': join(mods, 'foundation-sites/dist/css/foundation.min.css'), 'markdown.css': join(mods, 'github-markdown-css/github-markdown.css'), 'hljs.css': join(mods, 'highlight.js/styles/github.min.css'), 'hljs-dark.css': join(mods, 'highlight.js/styles/atom-one-dark.min.css'),
  'uikit.css': join(mods, 'uikit/dist/css/uikit.min.css'), 'milligram.css': join(mods, 'milligram/dist/milligram.min.css'), 'spectre.css': join(mods, 'spectre.css/dist/spectre.min.css'), 'water.css': join(mods, 'water.css/out/water.min.css'), 'primer.css': join(mods, '@primer/css/dist/primer.css'), 'blueprint.css': join(mods, '@blueprintjs/core/lib/css/blueprint.css'), 'purecss.css': join(mods, 'purecss/build/pure-min.css'), 'materialize.css': join(mods, '@materializecss/materialize/dist/css/materialize.min.css'),
  'tabler.css': join(mods, '@tabler/core/dist/css/tabler.min.css'), 'govuk.css': join(mods, 'govuk-frontend/dist/govuk/govuk-frontend.min.css'), 'patternfly.css': join(mods, '@patternfly/patternfly/patternfly.min.css'), 'adminlte.css': join(mods, 'admin-lte/dist/css/adminlte.min.css'),
  'beer.css': join(mods, 'beercss/dist/cdn/beer.min.css'), '98.css': join(mods, '98.css/dist/98.css'), 'nes.css': join(mods, 'nes.css/css/nes.min.css'), 'sakura.css': join(mods, 'sakura.css/css/sakura.css'), 'simple.css': join(mods, 'simpledotcss/simple.min.css'), 'mvp.css': join(mods, 'mvp.css/mvp.css'),
  'new.css': join(mods, '@exampledev/new.css/new.css'), 'tachyons.css': join(mods, 'tachyons/css/tachyons.min.css'), 'picnic.css': join(mods, 'picnic/picnic.min.css'), 'slds.css': join(mods, '@salesforce-ux/design-system/assets/styles/salesforce-lightning-design-system.min.css'),
  'assets/fonts': join(mods, 'govuk-frontend/dist/govuk/assets/fonts'), ...Object.fromEntries(['RedHatText', 'RedHatDisplay', 'RedHatMono'].map(f => [`assets/fonts/${f}`, join(mods, '@patternfly/patternfly/assets/fonts', f)])),
  ...Object.fromEntries(['ms_sans_serif.woff2', 'ms_sans_serif_bold.woff2'].map(f => [f, join(mods, '98.css/dist', f)])), 'material-symbols-outlined.woff2': join(mods, 'beercss/dist/cdn/material-symbols-outlined.woff2') };
for (const [to, from] of Object.entries(assets)) cpSync(from, join(www, to), { recursive: true });

const work = join(deps, 'work');
rmSync(work, { recursive: true, force: true });
cpSync(join(here, 'apps'), join(work, 'apps'), { recursive: true });
cpSync(join(here, 'pages'), join(work, 'pages'), { recursive: true });
const fonts = [['@fontsource-variable/inter', ['index']], ...['roboto', 'open-sans', 'lato', 'poppins', 'merriweather', 'playfair-display', 'fira-code'].map(f => [`@fontsource/${f}`, ['400', '700', ...(f === 'roboto' ? ['300', '500'] : [])]])];
writeFileSync(join(work, 'fonts.css'), fonts.flatMap(([p, files]) => files.map(f => `@import "${p}/${f}.css";`)).join('\n'));
writeFileSync(join(work, 'semantic.css'), '@import "fomantic-ui-css/semantic.min.css";');
writeFileSync(join(work, 'bootstrap-icons.css'), '@import "bootstrap-icons/font/bootstrap-icons.css";');
for (const [to, from] of [['node_modules/todomvc-common/base.css', 'base.css'], ['node_modules/todomvc-app-css/index.css', 'index.css'], ['node_modules/director/build/director.js', 'director.js'], ['js/bundle.js', 'bundle.js']]) cpSync(join(www, 'todomvc', from), join(www, 'todomvc', to));
const { build } = await import(join(mods, 'esbuild/lib/main.js'));
const apps = [join(work, 'fonts.css'), join(work, 'bootstrap-icons.css'), join(work, 'semantic.css'), ...['mui', 'shadcn', 'radix', 'antd', 'chakra', 'mantine', 'fluent', 'prime', 'charts', 'widgets', 'carbon', 'third'].map(a => join(work, 'apps', a + '.jsx')), ...['vuetify', 'element', 'shoelace', 'quasar', 'naive'].map(a => join(work, 'apps', a + '.js'))];
// A few at a time: all at once take more than 1.5 GB.
for (let i = 0; i < apps.length; i += 4) await build({ entryPoints: apps.slice(i, i + 4), entryNames: '[name]', bundle: true, minify: true, outdir: www, jsx: 'automatic',
  loader: { '.woff2': 'file', '.woff': 'file', '.ttf': 'file', '.eot': 'file', '.svg': 'file', '.png': 'file' }, alias: { vue: join(mods, 'vue/dist/vue.esm-bundler.js') },
  define: { 'process.env': '{}', 'process.env.NODE_ENV': '"production"', __VUE_OPTIONS_API__: 'true', __VUE_PROD_DEVTOOLS__: 'false', __VUE_PROD_HYDRATION_MISMATCH_DETAILS__: 'false' }, logLevel: 'error' });
for (const [from, to] of [['tailwind.css', 'tailwind.css'], ['daisy.css', 'daisy.css'], ['more/six.css', 'six.css']]) execFileSync(join(mods, '.bin/tailwindcss'), ['-i', join(work, 'apps', from), '-o', join(www, to), '--minify'], { cwd: deps, stdio: 'ignore' });
await build({ stdin: { contents: `export * from './packages/utils/comparators'; export { PNG } from 'pngjs';`, resolveDir: flashwright, loader: 'ts' }, bundle: true, platform: 'node', format: 'cjs', outfile: join(out, 'comparators.cjs'), alias: { '@isomorphic': join(flashwright, 'packages/isomorphic') }, logLevel: 'error' });
// Carbon's fonts come from its CDN.
writeFileSync(join(www, 'carbon.css'), readFileSync(join(mods, '@carbon/styles/css/styles.min.css'), 'utf8').replace(/@font-face\s*{[^}]*}/g, ''));
// The same Bootstrap page in themes, whose fonts would come from Google.
for (const theme of ['lux', 'cyborg', 'sketchy', 'materia']) {
  writeFileSync(join(www, `boot-${theme}.css`), readFileSync(join(mods, `bootswatch/dist/${theme}/bootstrap.min.css`), 'utf8').replace(/@import[^;]*;/g, ''));
  writeFileSync(join(www, `boot-${theme}.html`), readFileSync(join(www, 'bootstrap.html'), 'utf8').replace('/bootstrap.css', `/boot-${theme}.css`));
}
// The fourth, fifth and sixth set: a bundle for each page of a library, and stylesheets with what they need.
const styles = { blaze: '@blaze/css/dist/blaze/blaze.css', turret: 'turretcss/dist/turretcss.min.css', mini: 'mini.css/dist/mini-default.min.css', coreui: '@coreui/coreui/dist/css/coreui.min.css', 7: '7.css/dist/7.css', system: '@sakun/system.css/dist/system.css', papercss: 'papercss/dist/paper.min.css', chota: 'chota/dist/chota.min.css', skeleton: 'skeleton-css/css/skeleton.css', halfmoon: 'halfmoon/css/halfmoon.min.css', clarity: '@clr/ui/clr-ui.min.css', nhsuk: 'nhsuk-frontend/dist/nhsuk/nhsuk-frontend.min.css',
  mdc: 'material-components-web/dist/material-components-web.min.css', cirrus: 'cirrus-ui/dist/cirrus.min.css', infima: 'infima/dist/css/default/default.min.css', latexcss: 'latex.css/style.css', marx: 'marx-css/css/marx.min.css', holiday: 'holiday.css/dist/holiday.css', bamboo: 'bamboo.css/dist/bamboo.min.css', magick: 'magick.css/magick.min.css', concrete: 'concrete.css/concrete.min.css', awsm: 'awsm.css/dist/awsm.min.css', tacit: 'tacit-css/dist/tacit-css.min.css', missing: 'missing.css/dist/missing.min.css', axist: 'axist/dist/axist.min.css', terminal: 'terminal.css/dist/terminal.min.css' };
const more = readdirSync(join(here, 'apps/more')).filter(f => f !== 'six.css'), entries = [...Object.entries(styles).map(([out, file]) => ({ out, in: join(mods, file) })), ...more.map(f => ({ out: 'more-' + f.replace(/\.jsx?$/, ''), in: join(work, 'apps/more', f) }))];
for (let i = 0; i < entries.length; i += 6) await build({ entryPoints: entries.slice(i, i + 6), bundle: true, minify: true, outdir: www, jsx: 'automatic', external: ['/assets/*', 'http://*', 'https://*'], loader: { '.woff2': 'file', '.woff': 'file', '.ttf': 'file', '.eot': 'file', '.otf': 'file', '.svg': 'file', '.png': 'file', '.gif': 'file', '.jpg': 'file' }, alias: { vue: join(mods, 'vue/dist/vue.esm-bundler.js') },
  define: { 'process.env': '{}', 'process.env.NODE_ENV': '"production"', global: 'window', __VUE_OPTIONS_API__: 'true', __VUE_PROD_DEVTOOLS__: 'false', __VUE_PROD_HYDRATION_MISMATCH_DETAILS__: 'false' }, logLevel: 'error' });
for (const theme of ['darkly', 'quartz', 'superhero', 'minty']) {
  writeFileSync(join(www, `boot-${theme}.css`), readFileSync(join(mods, `bootswatch/dist/${theme}/bootstrap.min.css`), 'utf8').replace(/@import[^;]*;/g, ''));
  writeFileSync(join(www, `boot-${theme}.html`), readFileSync(join(www, 'bootstrap.html'), 'utf8').replace('/bootstrap.css', `/boot-${theme}.css`));
}
const head = (title, css) => `<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>${title}</title>${css.map(c => `<link rel=stylesheet href=/${c}>`).join('')}<script>if(/dark/.test(location.search))document.documentElement.classList.add('dark')</script>`;
writeFileSync(join(www, 'mui.html'), head('MUI', ['fonts.css']) + '<body><div id=root></div><script src=/mui.js></script>');
writeFileSync(join(www, 'shadcn.html'), head('shadcn', ['fonts.css', 'tailwind.css']) + `<body class=app style="font-family:'Inter Variable',sans-serif"><div id=root></div><script src=/shadcn.js></script>`);
writeFileSync(join(www, 'radix.html'), head('Radix Themes', ['radix.css']) + '<body style="margin:0"><div id=root></div><script src=/radix.js></script>');
for (const [name, css] of [['antd', []], ['chakra', []], ['mantine', ['mantine.css']], ['fluent', []], ['prime', ['prime.css']], ['charts', []], ['widgets', ['widgets.css', 'markdown.css', 'hljs.css']], ['vuetify', ['fonts.css', 'vuetify.css']], ['element', ['element.css']], ['quasar', ['fonts.css', 'quasar.css']], ['naive', []], ['carbon', ['carbon.css']], ['third', ['fonts.css', 'bootstrap.css', 'third.css']]])
  writeFileSync(join(www, name + '.html'), head(name, css) + `<body style="margin:0"><div id=root></div><script src=/${name}.js></script>`);
for (const f of more) { const n = 'more-' + f.replace(/\.jsx?$/, ''); writeFileSync(join(www, n + '.html'), head(f, [/mui|materialweb|vuestic/.test(n) ? 'fonts.css' : '', /headless|flowbite/.test(n) ? 'six.css' : '', existsSync(join(www, n + '.css')) ? n + '.css' : ''].filter(Boolean)) + `<body style="margin:0"><div id=root></div><script src=/${n}.js></script>`); }
console.log('built', www, readFileSync(join(www, 'tailwind.css')).length);
