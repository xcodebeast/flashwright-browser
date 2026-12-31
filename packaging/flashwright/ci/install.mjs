#!/usr/bin/env node
// install.mjs FLASHWRIGHT BROWSERS ARCHIVE: puts a build where a checkout of Flashwright looks for it, in the
// PLAYWRIGHT_BROWSERS_PATH called BROWSERS. A system Flashwright has no path for yet gets one, in that checkout only.
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const [checkout, browsers, archive] = process.argv.slice(2).map((p) => path.resolve(p));
const core = path.join(checkout, 'packages/playwright-core');
const { revision } = JSON.parse(fs.readFileSync(path.join(core, 'browsers.json'))).browsers.find((b) => b.name === 'flashwright-browser');
const dir = path.join(browsers, `flashwright_browser-${revision}`);
fs.rmSync(dir, { recursive: true, force: true });
fs.mkdirSync(dir, { recursive: true });
execFileSync(process.platform === 'win32' ? 'C:\\Windows\\System32\\tar.exe' : 'unzip', process.platform === 'win32' ? ['-xf', archive, '-C', dir] : ['-q', archive, '-d', dir]);
fs.writeFileSync(path.join(dir, 'INSTALLATION_COMPLETE'), '');

const file = path.join(core, 'src/server/registry/index.ts');
const text = fs.readFileSync(file, 'utf8');
const at = text.indexOf("'flashwright-browser': {");
const end = text.indexOf('},', at);
const entry = text.slice(at, end)
  .replace("'mac-x64': undefined", "'mac-x64': ['flashwright-browser', 'flashwright-browser']")
  .replace("'win-x64': undefined", "'win-x64': ['flashwright-browser', 'flashwright-browser.exe']");
fs.writeFileSync(file, text.slice(0, at) + entry + text.slice(end));
console.log(dir, fs.readdirSync(path.join(dir, 'flashwright-browser')));
