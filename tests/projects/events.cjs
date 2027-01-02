// Loaded into Playwright's processes with NODE_OPTIONS=--require: writes what happens in each page to the file that EVENTS names,
// key and input events, the focus, the selection and the calls that move it, so that two browsers can be compared line by line.
const Module = require('node:module');
const fs = require('node:fs');
const MARK = '§event ';
let pages = 0;

function watch(mark) {
  const say = text => console.debug(mark + text);
  const name = node => !node ? String(node) : node.nodeType === 3 ? `"${node.data.slice(0, 20)}"` : node.nodeType === 9 ? 'document' : (node.role === 'option' ? `(${node.textContent})` : '') + node.localName + (node.id ? '#' + node.id : '') + (node.className && typeof node.className === 'string' ? '.' + node.className.split(' ')[0] : '');
  const place = (node, offset) => node ? `${name(node)}<${name(node.parentNode)}:${offset}` : 'nowhere';
  const selection = () => { const s = getSelection(); return s && s.rangeCount ? `${place(s.anchorNode, s.anchorOffset)}${s.isCollapsed ? '' : ' to ' + place(s.focusNode, s.focusOffset)}` : 'none'; };
  const ranges = event => event.getTargetRanges ? ' ranges ' + event.getTargetRanges().map(r => `${place(r.startContainer, r.startOffset)} to ${place(r.endContainer, r.endOffset)}`).join('; ') : '';
  for (const type of ['keydown', 'keypress', 'keyup', 'beforeinput', 'input', 'compositionstart', 'compositionupdate', 'compositionend', 'focusin', 'focusout', 'pointerover', 'pointerdown', 'mousedown', 'pointerup', 'mouseup', 'scroll', 'click', 'selectstart', 'selectionchange', 'copy', 'cut', 'paste', 'dragstart', 'drop']) {
    addEventListener(type, event => say([type, event.key ?? event.inputType ?? '', event.data ?? '', 'on', name(event.target), event.relatedTarget ? 'from ' + name(event.relatedTarget) : '', 'selection', selection(), 'active', name(document.activeElement)].filter(Boolean).join(' ') + (type === 'beforeinput' ? ranges(event) : '')), true);
    addEventListener(type, event => { if (event.defaultPrevented) say(`${type} prevented`); });
  }
  const told = (owner, method) => {
    const original = owner[method];
    owner[method] = function(...args) { say(`call ${method}(${args.map(a => a instanceof Node ? name(a) : a instanceof Range ? 'range ' + place(a.startContainer, a.startOffset) : typeof a === 'object' ? JSON.stringify(a) : String(a)).join(', ')})${this instanceof Node ? ' of ' + name(this) : ''}`); return original.apply(this, args); };
  };
  for (const method of ['setBaseAndExtent', 'collapse', 'extend', 'modify', 'removeAllRanges', 'addRange', 'selectAllChildren']) told(Selection.prototype, method);
  for (const method of ['focus', 'blur']) told(HTMLElement.prototype, method);
}

function follow(browserType) {
  const launch = browserType.launch;
  browserType.launch = async function(...args) {
    const browser = await launch.apply(this, args);
    const newContext = browser.newContext;
    browser.newContext = async function(...options) {
      const context = await newContext.apply(this, options);
      await context.addInitScript(watch, MARK);
      context.on('page', page => {
        const number = `${process.pid}.${++pages} `;
        fs.appendFileSync(process.env.EVENTS, `\n=== page ${number}\n`);
        page.on('console', message => { if (message.text().startsWith(MARK)) fs.appendFileSync(process.env.EVENTS, number + message.text().slice(MARK.length) + '\n'); });
      });
      return context;
    };
    return browser;
  };
}

const load = Module._load;
const followed = new Set();
Module._load = function(...args) {
  const loaded = load.apply(this, args);
  if (args[0] === 'playwright-core' && loaded.chromium && !followed.has(loaded.chromium)) {
    followed.add(loaded.chromium);
    follow(loaded.chromium);
  }
  return loaded;
};
