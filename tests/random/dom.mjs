#!/usr/bin/env node
// dom.mjs PROGRAM [OTHER | -] [FROM] [COUNT]: random programs that make, move and remove nodes and keep hold of some in all the odd ways a script can, in a
// browser that uses the numbers of removed nodes again as soon as it can (--js-flags=--stress-nodes). What they see has to be the same as without that, and
// as in OTHER, which is Chromium. A number that goes to a new node while something still has the old one shows up as the wrong node.
import http from 'node:http';
import { startBrowser } from '../../packaging/flashwright/ci/browser.mjs';

const [program, other = '-', from = '1', count = '60'] = process.argv.slice(2);

/** Runs in the page: what program `seed` sees. */
async function run(seed) {
  let state = (seed * 2654435761 >>> 0) || 1, made = 0, frames = false; const L = [], rnd = (n) => { state ^= state << 13; state ^= state >>> 17; state ^= state << 5; return (state >>> 0) % n; };
  // The program before may have replaced these.
  for (const [n, where] of [['head', 'prepend'], ['body', 'append']]) if (!document[n]) document.documentElement[where](document.createElement(n));
  const pick = (l) => l[rnd(l.length)], own = new Map(), held = [], doc = document, root = doc.body.appendChild(doc.createElement('main')), style = doc.head.appendChild(doc.createElement('style'));
  style.textContent = '.c0 { color: rgb(1, 2, 3) } .c1 { height: 7px } .c2::before { content: "b" } .c3 { display: none } .c4 { overflow: auto; height: 20px } @keyframes k { to { opacity: .5 } } .c5 { animation: k 90s } li:nth-child(odd) { padding: 1px } input:invalid { margin: 3px }';
  const other = new DOMParser().parseFromString('<p k=other>o</p>', 'text/html'), late = [], waits = [];
  class El extends HTMLElement { connectedCallback() { L.push('+' + name(this)); } disconnectedCallback() { L.push('-' + name(this)); } adoptedCallback() { L.push('~' + name(this)); } }
  if (!customElements.get('x-' + seed)) customElements.define('x-' + seed, El);
  // A node is known by what it was given when it was made, not by who holds it.
  const name = (n) => n === null ? 'null' : n === undefined ? '-' : n.nodeType === 1 ? n.localName + '#' + n.getAttribute('k') : n.nodeType === 3 || n.nodeType === 8 ? 't:' + n.data : n.nodeType === 2 ? '@' + n.name + '=' + n.value : n.nodeName;
  const all = () => root.querySelectorAll('*'), some = () => { const l = all(); return l.length ? l[rnd(l.length)] : root; }, alive = () => pick([some, some, () => held.length ? pick(held).node?.() ?? root : root])();
  const into = () => { let n = alive(); while (n && n.nodeType !== 1) n = n.parentNode; return n && !/^(INPUT|STYLE|IFRAME|TEMPLATE)$/.test(n.tagName) ? n : root; };
  const text = () => doc.createTextNode('t' + ++made);
  const make = (deep = 2) => {
    const tag = pick(['div', 'li', 'span', 'p', 'input', 'details', 'select', 'label', 'template', 'form', 'button', 'x-' + seed, 'svg', 'dialog', 'slot', 'textarea', 'canvas', 'ul', 'li', 'li']);
    const e = tag === 'svg' ? doc.createElementNS('http://www.w3.org/2000/svg', 'svg') : doc.createElement(tag); e.setAttribute('k', ++made); e.setAttribute('class', 'c' + rnd(7));
    if (rnd(4) === 0) e.id = 'i' + rnd(5); if (rnd(6) === 0) e.slot = 's' + rnd(2);
    if (tag === 'input') { e.type = pick(['text', 'checkbox', 'radio', 'number']); e.name = 'n' + rnd(3); if (rnd(2)) e.required = true; } else if (tag === 'template') e.innerHTML = '<b k=' + ++made + '>t' + ++made + '</b>';
    else if (tag === 'select') e.innerHTML = `<option k=${++made}>o${made}<option k=${++made} selected>o${made}`; else if (tag === 'textarea') e.value = 'v' + made;
    else if (deep && tag !== 'canvas') for (let i = rnd(4); i--;) e.append(rnd(3) ? make(deep - 1) : text());
    if (tag === 'div' && rnd(3) === 0) e.attachShadow({ mode: 'open' }).innerHTML = `<slot k=${++made} name=s0></slot><i k=${++made}>s${made}<slot k=${++made}></slot></i>`;
    return e;
  };
  // Buttons in buttons stay so in innerHTML in Chromium, against the specification and against what it makes of the same page.
  const markup = () => { const h = doc.createElement('div'); for (let i = 1 + rnd(3); i--;) h.append(make(1)); for (const b of h.querySelectorAll('button button')) b.remove(); return h.innerHTML; };
  const tree = (n, depth = 0) => name(n) + (n.shadowRoot && depth < 9 ? '^(' + [...n.shadowRoot.childNodes].map((c) => tree(c, depth + 1)) + ')' : '') + (n.firstChild && depth < 9 ? '(' + [...n.childNodes].map((c) => tree(c, depth + 1)) + ')' : '');
  const top = (n) => { let t = n; while (t.parentNode || t.host) t = t.parentNode ?? t.host; return t; };
  const keep = (what, see, node) => { if (held.length > 24) held.splice(rnd(held.length), 1); held.push({ what, see, node }); };
  // Observers don't keep what they observe, so whether they tell of a removed node that nobody else has depends on when memory was collected.
  const told = (v, n) => { const k = name(n), w = new WeakRef(n); return () => v.every((x) => name(x.target) === k) && (v.length || !root.contains(w.deref() ?? null)) ? 'ok' : 'wrong ' + k + ':' + v.map((x) => name(x.target)); };
  // The odd ways. Each says later what it sees; most of them don't have the node itself.
  const ways = {
    node: (n) => keep('node', () => tree(n), () => n),
    child: (n) => { const c = n.lastChild ?? n; keep('child', () => name(top(c)) + '/' + name(c.parentNode) + '/' + name(c), () => c); },
    range: (n) => { const r = doc.createRange(), a = n.firstChild ?? n; r.setStart(n, rnd(n.childNodes.length + 1)); if (rnd(2)) r.setEnd(root, root.childNodes.length); keep('range', () => `${name(r.startContainer)},${r.startOffset} ${name(r.endContainer)},${r.endOffset} ${name(r.commonAncestorContainer)} ${r.toString().length}`, () => r.startContainer); void a; },
    still: (n) => { const r = new StaticRange({ startContainer: n, startOffset: 0, endContainer: n.lastChild ?? n, endOffset: 0 }); keep('still', () => name(r.startContainer) + name(r.endContainer)); },
    iterator: (n) => { const i = doc.createNodeIterator(top(n), rnd(2) ? 4294967295 : 1); for (let k = rnd(6); k--;) i.nextNode(); keep('iterator', () => name(i.root) + '>' + name(i.referenceNode) + '>' + name(rnd(2) ? i.nextNode() : i.previousNode())); },
    walker: (n) => { const w = doc.createTreeWalker(top(n)); w.currentNode = n; keep('walker', () => name(w.currentNode) + '>' + name(w.nextNode()) + name(w.parentNode()), () => w.currentNode); },
    children: (n) => { const c = pick([n.childNodes, n.children, n.getElementsByTagName('li'), n.getElementsByClassName('c1'), n.querySelectorAll('*'), root.getElementsByTagName('*')]); keep('children', () => c.length + ':' + [...c].slice(0, 12).map(name)); },
    classes: (n) => { const c = n.classList; if (c) keep('classes', () => c.value + c.length + c.toggle('z')); },
    styles: (n) => { const c = n.style; if (c) keep('styles', () => { c.top = rnd(9) + 'px'; return c.cssText; }); },
    computed: (n) => { if (n.nodeType === 1) { const c = getComputedStyle(n); keep('computed', () => c.color + c.display + c.height.length); } },
    data: (n) => { const d = n.dataset; if (d) { d.a = ++made; keep('data', () => JSON.stringify(d)); } },
    attribute: (n) => { const a = n.getAttributeNode?.('k'); if (a) keep('attribute', () => name(a) + name(a.ownerElement)); },
    attributes: (n) => { const a = n.attributes; if (a) keep('attributes', () => a.length + a.getNamedItem('k')?.value); },
    closure: (n) => { const e = new Event('x', { bubbles: true, composed: true }); let path; n.addEventListener('x', (v) => { path = v.composedPath(); }); n.dispatchEvent(e); keep('closure', () => name(e.target) + path.map(name)); },
    listener: (n) => { const k = ++made; n.addEventListener('ping', (v) => L.push('ping' + k + name(v.target) + name(v.currentTarget))); if (rnd(2)) n.setAttribute?.('onping', ''); },
    later: (n) => { const k = ++made; waits.push(new Promise((f) => setTimeout((x) => { L.push('late' + k + tree(x)); f(); }, 0, n))); },
    selection: (n) => { const s = getSelection(); s.collapse(n, 0); if (rnd(2)) s.extend(root, root.childNodes.length); keep('selection', () => name(s.anchorNode) + s.anchorOffset + name(s.focusNode) + s.focusOffset); },
    watch: (n) => { const m = new MutationObserver((l) => L.push('seen' + l.slice(0, 6).map((r) => name(r.target) + [...r.addedNodes].map(name) + '|' + [...r.removedNodes].map(name) + '|' + name(r.previousSibling)))); m.observe(n, { childList: true, subtree: true, characterData: rnd(2) === 0 }); let old = []; keep('watch', () => { const l = m.takeRecords(); const r = old.map((x) => name(x.target) + [...x.removedNodes].map(tree)); if (l.length) old = l.slice(0, 5); return r + ''; }); },
    visible: (n) => { if (n.nodeType === 1) { const v = []; frames = true; const o = new IntersectionObserver((l) => v.push(...l)); o.observe(n); keep('visible', told(v, n)); } },
    sized: (n) => { if (n.nodeType === 1) { const v = []; frames = true; const o = new ResizeObserver((l) => v.push(...l)); o.observe(n); keep('sized', told(v, n)); } },
    fragment: () => { const f = doc.createDocumentFragment(); f.append(make(), text()); keep('fragment', () => tree(f), () => f.firstChild); },
    parsed: () => { const d = new DOMParser().parseFromString('<title>t</title><div>' + markup(), 'text/html'), p = d.body.lastChild; keep('parsed', () => name(p) + name(p.ownerDocument.documentElement) + p.ownerDocument.title + tree(p.ownerDocument.body)); },
    template: () => { const t = doc.createElement('template'); t.innerHTML = markup(); const c = t.content; keep('template', () => tree(c) + name(c.ownerDocument.documentElement)); },
    field: () => { const i = doc.createElement('input'); i.setAttribute('k', ++made); i.value = 'v' + made; if (rnd(2)) root.append(i); if (rnd(3) === 0) i.focus(); const v = i.validity; keep('field', () => v.valid + i.value + i.selectionStart + name(doc.activeElement), () => i); },
    form: () => { const f = doc.createElement('form'); f.setAttribute('k', ++made); for (let k = 3; k--;) f.append(make(0)); const e = f.elements; keep('form', () => e.length + [...e].map(name) + [...new FormData(f)].join(), () => f); },
    points: (n) => { const r = n.getClientRects?.(); if (r) keep('points', () => r.length + ''); },
    sheet: () => { const s = doc.createElement('style'); s.textContent = `.c${rnd(7)} { left: ${++made}px }`; root.append(s); const r = s.sheet; keep('sheet', () => r.cssRules.length + r.cssRules[0].cssText + name(r.ownerNode)); },
    moving: (n) => { if (n.animate) { const a = n.animate([{ opacity: 0 }, { opacity: 1 }], { duration: rnd(2) ? 1 : 1e6 }); keep('moving', () => name(a.effect.target)); } },
    canvas: () => { const c = doc.createElement('canvas'), x = c.getContext('2d', { willReadFrequently: true }); c.width = 5; c.setAttribute('k', ++made); if (rnd(2)) root.append(c); keep('canvas', () => { x.fillStyle = 'rgb(9, 8, ' + rnd(200) + ')'; x.fillRect(0, 0, 5, 5); return name(x.canvas) + x.getImageData(1, 1, 1, 1).data; }); },
    labels: (n) => { const l = n.labels; if (l) keep('labels', () => [...l].map(name) + ''); },
    image: () => { const i = new Image(); i.setAttribute('k', ++made); waits.push(new Promise((f) => { i.onerror = () => { keep('image', () => name(i)); f(); }; })); i.src = 'data:image/png;base64,AAAA' + made; },
    named: (n) => { if (n.nodeType === 1) { n.ariaLabelledByElements = [some()]; keep('named', () => [...n.ariaLabelledByElements ?? []].map(name) + ''); } },
    weak: (n) => { const w = new WeakRef(n), k = name(n); keep('weak', () => { const v = w.deref(); return !v || name(v) === k ? 'ok' : 'wrong ' + name(v) + k; }); },
    found: () => { const r = doc.evaluate('.//*[@k]', root, null, 7, null); keep('found', () => [0, 1, 2].map((i) => name(r.snapshotItem(i))) + ''); },
    frame: () => { const f = doc.createElement('iframe'); f.setAttribute('k', ++made); f.srcdoc = `<p k=${++made}>f`; root.append(f); keep('frame', () => name(f.contentDocument?.defaultView?.frameElement ?? null), () => f); },
  };
  const acts = [() => into().append(make()), () => into().append(make()), () => into().prepend(text(), make()), () => alive().remove?.(), () => some().remove(), () => some().remove(), () => { into().innerHTML = markup(); }, () => { into().innerHTML = markup(); },
    () => into().replaceChildren(make(), text()), () => { const n = some(); if (!n.contains(into())) n.replaceWith(make()); }, () => { const a = some(), b = into(); if (!a.contains(b)) b.insertBefore(a, b.firstChild); }, () => into().append(some().cloneNode(true)),
    () => { const n = alive(); if (n !== root && n.nodeType !== 9) other.body.append(other.adoptNode(n)); }, () => { const n = other.body.lastChild; if (n && n.nodeType === 1) into().append(rnd(2) ? n : doc.importNode(n, true)); }, () => { into().textContent = 't' + ++made; }, () => into().normalize(),
    () => { const t = alive(); if (t.nodeType === 3) { t.data += '!'; if (rnd(2)) t.splitText(1); } }, () => { const l = root.children; if (l.length > 14) for (let i = 8; i--;) l[0].remove(); }, () => { const e = some(); if (e.open !== undefined) e.open = !e.open; }, () => some().dispatchEvent(new Event('ping', { bubbles: true })), () => getSelection().deleteFromDocument(),
    () => { const e = some(); e.className = 'c' + rnd(7); e.scrollTop = 3; }, () => { const r = doc.createRange(); r.selectNodeContents(into()); late.push(r.extractContents()); if (late.length > 3) late.shift(); }, () => { const e = doc.elementFromPoint(20, 10 + rnd(60)); L.push('at' + name(e)); }, () => some().toggleAttribute('hidden'),
    () => { const e = some(); if (e.value !== undefined) { e.value = 'w' + ++made; L.push(e.matches(':invalid') + ''); } }, () => { const e = some(); try { if (e.localName === 'dialog' && e.isConnected && !e.open) { e.showModal(); late.push(e); } } catch { L.push('no'); } }, () => { into().insertAdjacentHTML('beforeend', markup()); }];
  const names = Object.keys(ways);
  for (let turn = 0; turn < 24; turn++) {
    for (let i = 2 + rnd(7); i--;) {
      try { if (rnd(5) < 2) { const w = pick(names); ways[w](alive()); } else pick(acts)(); } catch (e) { L.push(e.name); }
    }
    // What is observed is told once per frame, so from then on no turn is without one.
    await new Promise((f) => rnd(3) && !frames ? setTimeout(f) : requestAnimationFrame(() => requestAnimationFrame(() => setTimeout(f)))); await Promise.all(waits.splice(0));
    L.push(`== ${turn} ${tree(root)}`);
    for (const h of held) { let s; try { s = h.see(); } catch (e) { s = e.name; } L.push(h.what + ' ' + s); }
  }
  getSelection().removeAllRanges(); root.remove(); style.remove(); void own;
  return L;
}

const page = `<!doctype html><title>dom</title><body><script>${run}</script>`;
const server = http.createServer((q, r) => { r.setHeader('content-type', 'text/html'); r.end(page); }).listen(0); await new Promise((f) => server.on('listening', f));
const url = `http://localhost:${server.address().port}/`, seeds = Array.from({ length: +count }, (_, i) => +from + i);
async function results(path, args) {
  const b = await startBrowser(path, process.env, { url, args }), out = [];
  for (const s of seeds) out.push(await Promise.race([b.evaluate(`run(${s})`), b.ended.then((c) => { throw new Error(`program ${s}: the browser ended with ${c}`); }), new Promise((_, no) => setTimeout(() => no(new Error(`program ${s} took too long`)), 60000).unref())]));
  b.stop(); return out;
}
const runs = await Promise.all([results(program, ['--js-flags=--stress-nodes']), results(program, []), ...other === '-' ? [] : [results(other, ['--no-sandbox'])]]);
const names = ['reused', 'not reused', 'Chromium']; let bad = 0;
for (const [i, s] of seeds.entries()) for (let k = 1; k < runs.length; k++) {
  // With Chromium the program is the same only as long as both see the same: one difference makes all that follow. Where an element is depends on fonts,
  // and its iterators can stay on a node that innerHTML removed, which the specification doesn't allow.
  const [a, b] = [runs[k - 1][i], runs[k][i]].map((l) => k < 2 ? l : l.filter((x) => !/^(iterator |at(?!tributes? ))/.test(x))), at = a.findIndex((x, j) => x !== b[j]);
  if (at < 0 && a.length === b.length) continue;
  bad++; console.log(`program ${s}, line ${at} of ${a.length}\n  ${names[k - 1]}: ${a[at]?.slice(0, 600)}\n  ${names[k]}: ${b[at]?.slice(0, 600)}`);
}
console.log(`${seeds.length} programs, ${runs[0].reduce((n, l) => n + l.length, 0)} lines, ${bad} differ`); server.close(); process.exit(bad ? 1 : 0);
