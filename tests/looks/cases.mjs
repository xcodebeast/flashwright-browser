// The corpus: [category, name, address, options]. Options: size, dsf, mobile, dark, full (whole page), el (selector of one element), device (scale: 'device'), do (what to do first).
const cases = [];
const add = (kind, name, url, o = {}) => cases.push({ kind, name, url, ...o });
const page = (kind, name, o) => add(kind, name, `/${name}.html`, o);

for (const n of ['text-latin', 'text-article', 'text-styles', 'text-colors', 'text-scripts', 'text-rtl', 'text-cjk', 'text-indic', 'text-emoji', 'webfonts']) page('text', n, { full: true });
for (const n of ['borders', 'rounded', 'shadows', 'gradients', 'images', 'svg', 'transforms', 'effects', 'canvas', 'chart']) page('shapes', n, { full: true });
for (const n of ['forms', 'forms-styled', 'table', 'layout', 'scroll', 'buttons']) page('native', n, { full: true });
// The controls of loaded players show the time, so they need their files.
const loaded = p => p.waitForFunction(() => [...document.querySelectorAll('audio[src], video[src]')].every(m => m.readyState === 4 && m.networkState === 1));
for (const [s, o] of [['', {}], ['-dark', { dark: true }]]) page('native', 'players', { name: 'players' + s, full: true, wait: 3000, do: loaded, ...o });
for (const [n, dsf] of [['buttons', 2], ['text-article', 1.5], ['text-article', 2], ['text-latin', 1.5], ['text-latin', 2], ['text-latin', 3], ['text-styles', 2], ['webfonts', 2], ['borders', 1.5], ['borders', 2], ['rounded', 2], ['shadows', 2], ['gradients', 2], ['images', 2], ['svg', 3], ['forms', 2], ['forms-styled', 1.5], ['forms-styled', 3], ['table', 1.5], ['layout', 2], ['layout', 1.5]])
  add('scale', `${n}@${dsf}`, `/${n}.html`, { dsf, device: true });
for (const n of ['text-article', 'forms-styled', 'layout', 'table']) add('scale', `${n}@2css`, `/${n}.html`, { dsf: 2 });

const phone = { size: [390, 844], dsf: 3, mobile: true };
for (const n of ['bootstrap', 'tailwind', 'text-article', 'forms-styled']) add('mobile', `${n}-phone`, `/${n}.html`, { ...phone });
add('mobile', 'tailwind-phone-full', '/tailwind.html', { ...phone, full: true, device: true });
for (const full of [false, true]) page('mobile', 'wide-phone', { name: 'wide-phone' + (full ? '-full' : ''), ...phone, full });
add('mobile', 'mui-form-phone', '/mui.html?view=form', { ...phone, device: true });
add('mobile', 'shadcn-kit-phone', '/shadcn.html?view=kit', { ...phone, full: true });
add('mobile', 'site-phone', '/site/index.html', { ...phone });

for (const d of ['', 'dark']) {
  const s = d && '-dark', o = d ? { dark: true } : {};
  add('bootstrap', `bootstrap${s}`, `/bootstrap.html?${d}`, { full: true, ...o });
  add('tailwind', `tailwind${s}`, `/tailwind.html?${d}`, { full: true, ...o });
  for (const v of ['components', 'form', 'dashboard', 'dialog']) add('mui', `mui-${v}${s}`, `/mui.html?view=${v}&${d}`, o);
  for (const v of ['kit', 'dashboard', 'dialog', 'menu']) add('shadcn', `shadcn-${v}${s}`, `/shadcn.html?view=${v}&${d}`, o);
  add('shadcn', `radix-themes${s}`, `/radix.html?${d}`, { full: true, ...o });
}
for (const e of ['alert', 'cards', 'buttons', 'form', 'tabs', 'table', 'pages', 'list']) add('bootstrap', `bootstrap-${e}`, '/bootstrap.html', { el: '#' + e });
for (const e of ['hero', 'features', 'stats', 'table']) add('tailwind', `tailwind-${e}`, '/tailwind.html', { el: '#' + e });
for (const e of ['hero', 'features']) add('tailwind', `tailwind-${e}@2`, '/tailwind.html?dark', { el: '#' + e, dsf: 2, device: true });
for (const e of ['buttons', 'chips', 'toggles', 'tabs']) add('mui', `mui-el-${e}`, '/mui.html?view=components', { el: '#' + e });
add('mui', 'mui-el-table', '/mui.html?view=dashboard', { el: '#table' });
for (const e of ['buttons', 'login', 'controls', 'tabs']) add('shadcn', `shadcn-el-${e}`, '/shadcn.html?view=kit', { el: '#' + e });

add('apps', 'todomvc-empty', '/todomvc/index.html');
const todos = async p => { for (const t of ['Buy milk', 'Walk the dog', 'Write tests']) { await p.fill('.new-todo', t); await p.press('.new-todo', 'Enter'); } await p.locator('.toggle').nth(1).check(); };
add('apps', 'todomvc-items', '/todomvc/index.html', { do: todos });
add('apps', 'todomvc-list', '/todomvc/index.html', { do: todos, el: '.todo-list' });
add('apps', 'todomvc-hover', '/todomvc/index.html', { do: async p => { await todos(p); await p.locator('.todo-list li').first().hover(); } });
const login = async p => { await p.fill('[name=email]', 'ada@example.com'); await p.fill('[name=password]', 'secret'); await p.click('button'); await p.waitForSelector('h1:text("Welcome back")'); };
add('apps', 'shop-login', 'shop:/login');
add('apps', 'shop-home', 'shop:/login', { do: login });
add('apps', 'shop-offer', 'shop:/login', { do: async p => { await login(p); await p.click('#open-promo'); } });
add('apps', 'shop-products', 'shop:/login', { do: async p => { await login(p); await p.click('a:text("Products")'); await p.waitForSelector('.card'); } });
add('apps', 'shop-cart', 'shop:/login', { do: async p => { await login(p); await p.click('a:text("Cart")'); await p.waitForTimeout(500); } });
for (const r of ['inventory', 'settings']) { add('apps', `inventory-${r}`, `inventory:/${r}`, { wait: 500 }); add('apps', `inventory-${r}@2`, `inventory:/${r}`, { wait: 500, dsf: 2, device: true }); }
add('apps', 'svgomg', '/svgomg/index.html');

for (const d of [false, true]) add('site', `site-home${d ? '-dark' : ''}`, '/site/index.html', { dark: d });
add('site', 'site-home-full', '/site/index.html', { full: true, wait: 300, do: p => p.evaluate(() => { for (const v of document.querySelectorAll('video')) { v.autoplay = false; v.load(); } }) });
for (const n of ['differences', 'gpu', 'options', 'watch', 'sharding', 'videos']) add('site', `site-${n}`, `/site/docs/${n}/`);
add('site', 'site-options-full', '/site/docs/options/', { full: true });
add('site', 'site-options@2', '/site/docs/options/', { dsf: 2, device: true });

for (const n of ['grid', 'overflow', 'headings', 'playground', 'mui', 'shadow', 'deep-shadow', 'rotate-z', 'rotate-pseudo', 'player', 'react', 'dom', 'mobile', 'checkerboard', 'formatted-number', 'highdpi', 'offscreenbuttons', 'counter', 'input/button', 'input/checkbox', 'input/select', 'input/textarea', 'input/scrollable', 'input/rotatedButton', 'input/fileupload', 'input/background-fixed', 'input/keyboard', 'frames/two-frames', 'frames/nested-frames', 'reading-list/react18', 'reading-list/vue3', 'screenshots/canvas', 'screenshots/controls', 'screenshots/translateZ', 'to-do-notifications/index'])
  add('assets', `assets-${n.replaceAll('/', '-')}`, `/assets/${n}.html`);
// Pages of libraries that nobody had looked at when they were added.
const views = (kind, url, list, o = {}) => { for (const v of list) { const [view, dark] = v.split('-dark'); add(kind, `${kind}-${v}`, `${url}?view=${view}${dark === undefined ? '' : '&dark'}`, { ...o, ...(dark === undefined ? {} : { dark: true }) }); } };
views('antd', '/antd.html', ['kit', 'form', 'table', 'dashboard', 'data', 'modal', 'kit-dark', 'dashboard-dark'], { wait: 500 });
views('chakra', '/chakra.html', ['kit', 'form', 'data', 'dialog', 'kit-dark', 'data-dark'], { wait: 400 });
views('mantine', '/mantine.html', ['kit', 'form', 'dashboard', 'data', 'modal', 'kit-dark', 'form-dark'], { wait: 500 });
views('vuetify', '/vuetify.html', ['kit', 'form', 'dashboard', 'dialog', 'kit-dark', 'form-dark'], { wait: 500 });
views('element', '/element.html', ['kit', 'form', 'table', 'form-dark'], { wait: 500 });
views('fluent', '/fluent.html', ['kit', 'form', 'kit-dark'], { wait: 400 });
add('fluent', 'primereact', '/prime.html', { wait: 300 });
views('charts', '/charts.html', ['echarts', 'echarts-svg', 'recharts', 'apex', 'plot'], { wait: 600 });
views('widgets', '/widgets.html', ['markdown', 'code', 'katex', 'editor', 'editor-dark', 'calendar', 'week', 'grid', 'flow'], { wait: 400 });
for (const n of ['bulma', 'pico', 'foundation', 'daisyui', 'semantic', 'long-table', 'invoice', 'news', 'landing', 'email']) page('css', n, { full: true });
for (const n of ['pico', 'daisyui']) add('css', `${n}-dark`, `/${n}.html?dark`, { full: true, dark: true });
for (const n of ['antd.html?view=kit', 'mantine.html?view=form', 'vuetify.html?view=form', 'landing.html', 'daisyui.html']) add('new-scale', n.split(/\W/)[0] + '-phone', '/' + n, { ...phone, device: true, wait: 400 });
for (const n of ['antd.html?view=dashboard', 'chakra.html?view=form', 'bulma.html', 'widgets.html?view=markdown']) add('new-scale', n.split(/\W/)[0] + '@2', '/' + n, { dsf: 2, device: true, wait: 400 });
// A second set, written after the first one passed.
for (const n of ['uikit', 'materialize', 'milligram', 'water', 'spectre', 'primer', 'blueprint', 'purecss', 'shoelace']) page('second', n, { full: true, wait: 400 });
for (const n of ['water', 'primer', 'blueprint', 'shoelace']) add('second', `${n}-dark`, `/${n}.html?dark`, { full: true, dark: true, wait: 400 });
for (const [n, l] of [['quasar', ['kit', 'form', 'table', 'form-dark']], ['naive', ['kit', 'form', 'table', 'kit-dark']], ['carbon', ['kit', 'form', 'data', 'kit-dark']]]) for (const v of l) { const [view, dark] = v.split('-'); add('second', `${n}-${v}`, `/${n}.html?view=${view}${dark ? '&dark' : ''}`, { wait: 500, dark: !!dark }); }
for (const n of ['uikit.html', 'spectre.html', 'quasar.html?view=form', 'carbon.html?view=kit']) add('second', n.split(/\W/)[0] + '-phone', '/' + n, { ...phone, device: true, wait: 400 });
for (const n of ['primer.html', 'shoelace.html', 'naive.html?view=form']) add('second', n.split(/\W/)[0] + '@2', '/' + n, { dsf: 2, device: true, wait: 400 });
// A third set, from after the second one's fixes.
for (const n of ['tabler', 'govuk', 'patternfly', 'adminlte', 'slds', '98', 'nes', 'beer', 'tachyons', 'boot-lux', 'boot-cyborg', 'boot-sketchy', 'boot-materia']) page('third', n, { full: true, wait: 300 });
for (const n of ['sakura', 'simple', 'mvp', 'new', 'picnic']) add('third', `classless-${n}`, `/classless.html?css=${n}`, { full: true });
for (const n of ['tabler', 'patternfly', 'beer']) add('third', `${n}-dark`, `/${n}.html?dark`, { full: true, dark: true, wait: 300 });
views('third', '/third.html', ['d3', 'mermaid', 'quill', 'leaflet', 'swiper', 'nivo', 'daypicker', 'grommet', 'bootstrap', 'tiptap', 'cytoscape', 'gantt', 'reveal'], { wait: 700 });
for (const n of ['tabler.html', 'govuk.html', 'classless.html?css=simple']) add('third', n.split(/\W/)[0] + '-phone', '/' + n, { ...phone, device: true, wait: 300 });
for (const n of ['patternfly.html', 'adminlte.html', 'third.html?view=d3']) add('third', n.split(/\W/)[0] + '@2', '/' + n, { dsf: 2, device: true, wait: 700 });
export default cases;
