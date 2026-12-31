// Writes the pages of cases.mjs to OUT/static as they are after their scripts ran, for quick.mjs. node freeze.mjs OUT FLASHWRIGHT_CHECKOUT [REGEX]
// The web fonts a page used stay, as addresses at http://fonts/ and as `<meta name=webfont>` for the probe.
import { createRequire } from 'node:module';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import cases from './cases.mjs';
import { serve } from './serve.mjs';
const [out, flashwright] = process.argv.slice(2, 4).map(p => resolve(p)), only = new RegExp(process.argv[4] ?? '.');
const { chromium } = createRequire(import.meta.url)(join(flashwright, 'packages/playwright-core'));
const { bases, close } = await serve(out, flashwright);
const browser = await chromium.launch({ channel: 'chromium-headless-shell' });
mkdirSync(join(out, 'static'), { recursive: true });
const seen = new Set();
await Promise.all([0, 1].map(async part => {
  const page = await (await browser.newContext({ viewport: { width: 1280, height: 720 } })).newPage();
  for (const c of cases.filter((c, i) => i % 2 === part)) {
    if (!only.test(c.name) || c.el || c.dsf || c.dark || seen.has(c.url) && !c.do) continue;
    seen.add(c.url);
    try {
      const [, app, path] = /^(?:(\w+):)?(\/.*)$/.exec(c.url);
      await page.goto(bases[app ?? ''] + path, { timeout: 30000 });
      if (c.do) await c.do(page);
      await page.waitForTimeout(150);
      const html = await page.evaluate(() => {
        const bare = s => s.replace(/["']/g, ''), used = [...document.fonts].filter(f => f.status === 'loaded'), faces = [];
        for (const s of document.styleSheets) { try { for (const r of s.cssRules) {
          if (!(r instanceof CSSFontFaceRule)) continue;
          const get = n => r.style.getPropertyValue(n), src = /url\("?([^")]*)/.exec(get('src'))?.[1];
          if (!src || src.startsWith('data:') || !used.some(f => bare(f.family) === bare(get('font-family')) && f.weight === (get('font-weight') || 'normal') && f.style === (get('font-style') || 'normal') && (!get('unicode-range') || f.unicodeRange === get('unicode-range')))) continue;
          const [low, high = low] = (get('font-weight') || '400').replace('normal', '400').replace('bold', '700').split(' ');
          faces.push({ family: bare(get('font-family')), low, high, style: get('font-style') || 'normal', file: new URL(src, s.href ?? location.href).pathname });
        } } catch { } }
        const css = [...document.styleSheets, ...document.adoptedStyleSheets].map(s => { try { return [...s.cssRules].filter(r => !(r instanceof CSSFontFaceRule || r instanceof CSSImportRule)).map(r => r.cssText).join('\n'); } catch { return ''; } }).join('\n');
        for (const e of document.querySelectorAll('input')) if (e.type !== 'file') { e.setAttribute('value', e.value); e.toggleAttribute('checked', e.checked); }
        for (const e of document.querySelectorAll('script,style,link,iframe,video,canvas,img,noscript,template')) e.remove();
        for (const f of faces) document.head.insertAdjacentHTML('beforeend', `<meta name=webfont content="${[f.family, f.low, f.high, f.style, f.file].join('|')}">`);
        const style = document.createElement('style');
        style.textContent = faces.map(f => `@font-face{font-family:"${f.family}";font-weight:${f.low} ${f.high};font-style:${f.style};src:url(http://fonts${f.file})}\n`).join('') + css.replaceAll('</', '<\\/').replace(/url\(("(?:\\.|[^"\\])*"|[^)]*)\)/g, 'none');
        document.head.append(style);
        return (document.compatMode === 'CSS1Compat' ? '<!doctype html>' : '') + document.documentElement.outerHTML;
      });
      writeFileSync(join(out, 'static', c.name + '.html'), html);
    } catch (e) { console.log(c.name, String(e.message).split('\n')[0]); }
  }
}));
await browser.close();
await close();
