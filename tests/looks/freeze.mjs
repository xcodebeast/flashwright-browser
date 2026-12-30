// Writes the pages of cases.mjs to OUT/static as they are after their scripts ran, for quick.mjs. node freeze.mjs OUT FLASHWRIGHT_CHECKOUT
import { createRequire } from 'node:module';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import cases from './cases.mjs';
import { serve } from './serve.mjs';
const [out, flashwright] = process.argv.slice(2).map(p => resolve(p));
const { chromium } = createRequire(import.meta.url)(join(flashwright, 'packages/playwright-core'));
const { bases, close } = await serve(out, flashwright);
const browser = await chromium.launch({ channel: 'chromium-headless-shell' });
mkdirSync(join(out, 'static'), { recursive: true });
const seen = new Set();
await Promise.all([0, 1].map(async part => {
  const page = await (await browser.newContext({ viewport: { width: 1280, height: 720 } })).newPage();
  for (const c of cases.filter((c, i) => i % 2 === part)) {
    if (c.el || c.dsf || c.dark || seen.has(c.url) && !c.do) continue;
    seen.add(c.url);
    try {
      const [, app, path] = /^(?:(\w+):)?(\/.*)$/.exec(c.url);
      await page.goto(bases[app ?? ''] + path, { timeout: 8000 });
      if (c.do) await c.do(page);
      await page.waitForTimeout(150);
      const html = await page.evaluate(() => {
        const css = [...document.styleSheets, ...document.adoptedStyleSheets].map(s => { try { return [...s.cssRules].filter(r => !(r instanceof CSSFontFaceRule || r instanceof CSSImportRule)).map(r => r.cssText).join('\n'); } catch { return ''; } }).join('\n');
        for (const e of document.querySelectorAll('input')) if (e.type !== 'file') { e.setAttribute('value', e.value); e.toggleAttribute('checked', e.checked); }
        for (const e of document.querySelectorAll('script,style,link,iframe,video,canvas,img,noscript,template')) e.remove();
        const style = document.createElement('style');
        style.textContent = css.replaceAll('</', '<\\/').replace(/url\([^)]*\)/g, 'none');
        document.head.append(style);
        return (document.compatMode === 'CSS1Compat' ? '<!doctype html>' : '') + document.documentElement.outerHTML;
      });
      writeFileSync(join(out, 'static', c.name + '.html'), html);
    } catch (e) { console.log(c.name, String(e.message).split('\n')[0]); }
  }
}));
await browser.close();
await close();
