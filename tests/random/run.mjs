// run.mjs BROWSER FROM COUNT [OUT]: runs the random programs FROM.. in our browser, as scripts of a page, and compares their values with Node's V8.
// PLAYWRIGHT=folder of playwright-core. Programs that differ go to OUT as SEED.js. SECONDS=: stop after that time.
import vm from 'vm'; import { createRequire } from 'module'; import { mkdirSync, writeFileSync } from 'fs'; import { join, resolve } from 'path'; import { program } from './make.mjs';
const { chromium } = createRequire(join(resolve(process.env.PLAYWRIGHT || 'node_modules/playwright-core'), 'x.js'))('playwright-core');
const [, , browser, from, count, out] = process.argv, until = Date.now() + 1000 * (process.env.SECONDS || 60), b = await chromium.launch({ channel: 'flashwright-browser', executablePath: browser });
const context = await b.newContext(); let page, cdp, differ = 0, ran = 0;
const expected = text => { try { return vm.runInNewContext(text, {}, { timeout: 5000 }); } catch (e) { return 'threw ' + (e?.name ?? e); } };
const ours = async text => { if (!page) { page = await context.newPage(); cdp = await context.newCDPSession(page); } const r = await cdp.send('Runtime.evaluate', { expression: text, returnByValue: true }); await page.goto('about:blank'); return r.exceptionDetails ? 'threw ' + (r.exceptionDetails.exception?.className ?? r.exceptionDetails.exception?.value) : r.result.value; };
for (let s = +from; s < +from + +count && Date.now() < until; s++, ran++) { const text = program(s), want = expected(text); let got; try { got = await ours(text); } catch (e) { got = 'FAILED ' + e; page = null; } if (got === want) continue;
  differ++; const a = String(got).split('\n'), w = String(want).split('\n'), i = a.findIndex((l, i) => l !== w[i]); if (differ <= 12) console.log(`${s}: line ${i}\n  ours ${a[i]?.slice(0, 300)}\n  V8   ${w[i]?.slice(0, 300)}`); if (out) { mkdirSync(out, { recursive: true }); writeFileSync(join(out, s + '.js'), text); } }
console.log(`${ran} programs, ${differ} differ`); await b.close(); process.exit(differ ? 1 : 0);
