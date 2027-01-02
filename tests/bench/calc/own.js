// Kernels of our own. Each: what it stands for, how to prepare, and one run, whose result has to be the same in every browser.
class Body { constructor(x, y, z, vx, vy, vz, m) { this.x = x; this.y = y; this.z = z; this.vx = vx; this.vy = vy; this.vz = vz; this.mass = m; } }
class Cache { constructor(n) { this.n = n; this.m = new Map(); } get(k) { const v = this.m.get(k); if (v !== undefined) { this.m.delete(k); this.m.set(k, v); } return v; } set(k, v) { this.m.delete(k); this.m.set(k, v); if (this.m.size > this.n) this.m.delete(this.m.keys().next().value); } }
export const own = {
  'integer: sha-256': { run() {
    const K = this.K ??= (() => { const k = [], h = []; let n = 2; while (k.length < 64) { let p = true; for (let i = 2; i * i <= n; i++) if (n % i === 0) { p = false; break; } if (p) { const f = x => ((x - Math.floor(x)) * 4294967296) | 0; if (h.length < 8) h.push(f(Math.sqrt(n))); k.push(f(Math.cbrt(n))); } n++; } return { k, h }; })();
    const data = this.data ??= Uint8Array.from({ length: 8192 }, (_, i) => i * 31 + 7), H = K.h.slice(), w = new Int32Array(64), r = (x, n) => (x >>> n) | (x << (32 - n));
    for (let at = 0; at + 64 <= data.length; at += 64) {
      for (let i = 0; i < 16; i++) w[i] = data[at + 4 * i] << 24 | data[at + 4 * i + 1] << 16 | data[at + 4 * i + 2] << 8 | data[at + 4 * i + 3];
      for (let i = 16; i < 64; i++) { const a = w[i - 15], b = w[i - 2]; w[i] = w[i - 16] + (r(a, 7) ^ r(a, 18) ^ a >>> 3) + w[i - 7] + (r(b, 17) ^ r(b, 19) ^ b >>> 10) | 0; }
      let [a, b, c, d, e, f, g, h] = H;
      for (let i = 0; i < 64; i++) { const t = h + (r(e, 6) ^ r(e, 11) ^ r(e, 25)) + (e & f ^ ~e & g) + K.k[i] + w[i] | 0, u = (r(a, 2) ^ r(a, 13) ^ r(a, 22)) + (a & b ^ a & c ^ b & c) | 0; h = g; g = f; f = e; e = d + t | 0; d = c; c = b; b = a; a = t + u | 0; }
      [a, b, c, d, e, f, g, h].forEach((x, i) => { H[i] = H[i] + x | 0; });
    }
    return H.map(x => (x >>> 0).toString(16)).join(''); } },
  'integer: fannkuch': { run() {
    const n = 7, p = [], q = [], s = []; let sign = 1, most = 0, sum = 0; for (let i = 0; i < n; i++) p[i] = q[i] = s[i] = i;
    for (;;) {
      let q0 = p[0]; if (q0) { for (let i = 1; i < n; i++) q[i] = p[i]; let flips = 1; for (;;) { const qq = q[q0]; if (!qq) { sum += sign * flips; if (flips > most) most = flips; break; } q[q0] = q0; if (q0 >= 3) { let i = 1, j = q0 - 1; do { const t = q[i]; q[i] = q[j]; q[j] = t; i++; j--; } while (i < j); } q0 = qq; flips++; } }
      if (sign === 1) { const t = p[0]; p[0] = p[1]; p[1] = t; sign = -1; } else { const t = p[1]; p[1] = p[2]; p[2] = t; sign = 1; for (let i = 2; i < n; i++) { const sx = s[i]; if (sx) { s[i] = sx - 1; break; } if (i === n - 1) return sum + '/' + most; s[i] = i; const u = p[0]; for (let j = 0; j <= i; j++) p[j] = p[j + 1]; p[i + 1] = u; } }
    } } },
  'float: n-body': { run() {
    const S = 4 * Math.PI * Math.PI, Y = 365.24, all = [new Body(0, 0, 0, 0, 0, 0, S), new Body(4.84, -1.16, -.103, .00166 * Y, .0077 * Y, -.000069 * Y, .000954 * S), new Body(8.34, 4.12, -.403, -.00276 * Y, .00499 * Y, .000023 * Y, .000285 * S), new Body(12.89, -15.11, -.223, .00296 * Y, .00237 * Y, -.0000296 * Y, .0000436 * S), new Body(15.37, -25.9, .179, .00268 * Y, .00162 * Y, -.000095 * Y, .0000515 * S)];
    for (let n = 0; n < 300; n++) { for (let i = 0; i < all.length; i++) { const a = all[i]; for (let j = i + 1; j < all.length; j++) { const b = all[j], dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z, d = dx * dx + dy * dy + dz * dz, m = .01 / (d * Math.sqrt(d)); a.vx -= dx * b.mass * m; a.vy -= dy * b.mass * m; a.vz -= dz * b.mass * m; b.vx += dx * a.mass * m; b.vy += dy * a.mass * m; b.vz += dz * a.mass * m; } } for (const b of all) { b.x += .01 * b.vx; b.y += .01 * b.vy; b.z += .01 * b.vz; } }
    return all.map(b => b.x.toFixed(9)).join(); } },
  'float: picture filter': { run() {
    const W = 160, H = 100, a = this.a ??= Uint8ClampedArray.from({ length: W * H * 4 }, (_, i) => i * 37 % 256), b = new Uint8ClampedArray(a.length), k = [1 / 16, 2 / 16, 1 / 16, 2 / 16, 4 / 16, 2 / 16, 1 / 16, 2 / 16, 1 / 16]; let h = 0;
    for (let y = 1; y < H - 1; y++) for (let x = 1; x < W - 1; x++) for (let c = 0; c < 3; c++) { let s = 0; for (let j = -1; j <= 1; j++) for (let i = -1; i <= 1; i++) s += a[((y + j) * W + x + i) * 4 + c] * k[(j + 1) * 3 + i + 1]; b[(y * W + x) * 4 + c] = s; }
    for (let i = 0; i < b.length; i++) h = h * 31 + b[i] | 0; return h; } },
  'objects: balanced tree': { run() {
    const height = n => n ? n.height : 0, fix = n => { n.height = Math.max(height(n.left), height(n.right)) + 1; return n; }, right = n => { const l = n.left; n.left = l.right; l.right = fix(n); return fix(l); }, left = n => { const r = n.right; n.right = r.left; r.left = fix(n); return fix(r); };
    const put = (n, key, value) => { if (!n) return { key, value, height: 1, left: null, right: null }; if (key === n.key) { n.value = value; return n; } if (key < n.key) n.left = put(n.left, key, value); else n.right = put(n.right, key, value); const d = height(n.left) - height(n.right); if (d > 1) { if (key > n.left.key) n.left = left(n.left); return right(n); } if (d < -1) { if (key < n.right.key) n.right = right(n.right); return left(n); } return fix(n); };
    let root = null, x = 1; for (let i = 0; i < 2000; i++) { x = x * 48271 % 2147483647; root = put(root, x % 10007, i); } let s = 0; const walk = n => { if (n) { walk(n.left); s = (s * 31 + n.key + n.value) % 1000003; walk(n.right); } }; walk(root); return s + '/' + root.height; } },
  'strings: read and write csv': { run() {
    const text = this.text ??= Array.from({ length: 300 }, (_, i) => `${i},"Name ${i}, with ""quotes""",${(i * 7.31).toFixed(2)},city ${i % 17},${i % 3 ? 'yes' : 'no'}`).join('\n'), rows = []; let row = [], cell = '', quoted = false;
    for (let i = 0; i < text.length; i++) { const c = text[i]; if (quoted) { if (c === '"') { if (text[i + 1] === '"') { cell += '"'; i++; } else quoted = false; } else cell += c; } else if (c === '"') quoted = true; else if (c === ',') { row.push(cell); cell = ''; } else if (c === '\n') { row.push(cell); rows.push(row); row = []; cell = ''; } else cell += c; } row.push(cell); rows.push(row);
    const out = rows.filter(r => r[4] === 'yes').map(r => `<td>${r[1].toUpperCase().replace(/"/g, '&quot;')}</td><td>${Number(r[2]).toFixed(1).padStart(8)}</td><td>${r[3].slice(5)}</td>`).join('</tr><tr>'); let h = 0; for (let i = 0; i < out.length; i++) h = h * 31 + out.charCodeAt(i) | 0; return rows.length + '/' + out.length + '/' + h; } },
  'arrays: orders': { run() {
    const all = this.all ??= Array.from({ length: 2000 }, (_, i) => ({ id: i, customer: 'c' + i * 7919 % 100, total: i * 7919 % 1000 / 10, tags: ['a' + i % 5, 'b' + i % 3], open: i % 4 !== 0 }));
    const top = all.filter(o => o.open && o.total > 10).map(o => ({ ...o, tax: o.total * .19 })).sort((a, b) => b.total - a.total || a.id - b.id).slice(0, 500), sum = top.reduce((s, o) => s + o.tax, 0), tags = [...new Set(top.flatMap(o => o.tags))].sort(), [first, ...rest] = top; return [sum.toFixed(3), tags.join('|'), first.id, rest.findIndex(o => o.customer === 'c7'), rest.some(o => o.id === 3), top.every(o => o.open)].join(); } },
  'maps: cache and groups': { run() {
    const c = new Cache(200), groups = new Map(), seen = new Set(); let hits = 0, x = 1; for (let i = 0; i < 4000; i++) { x = x * 48271 % 2147483647; const k = 'key' + x % 300; if (c.get(k) !== undefined) hits++; else c.set(k, i); const g = x % 64; let l = groups.get(g); if (!l) groups.set(g, l = []); l.push(i); seen.add(x % 1000); } let s = 0; for (const [k, v] of groups) s += k * v.length; return [hits, s, seen.size].join(); } },
  'closures: pipeline and generators': { run() {
    const pipe = (...f) => x => f.reduce((v, g) => g(v), x), map = f => function* (it) { for (const x of it) yield f(x); }, filter = f => function* (it) { for (const x of it) if (f(x)) yield x; }, take = n => function* (it) { let i = 0; for (const x of it) { if (i++ >= n) return; yield x; } }, count = function* () { for (let i = 0; ; i++) yield i; };
    const memo = f => { const m = {}; return n => m[n] ?? (m[n] = f(n)); }, curry = a => b => c => a * b + c, store = (s, subs = []) => ({ get: () => s, set: f => { s = { ...s, ...f(s) }; for (const g of subs) g(s); }, on: g => subs.push(g) });
    const n = pipe(count, map(x => x * 3), filter(x => x % 2 === 0), map(curry(2)(5)), take(400), it => { let s = 0; for (const x of it) s += x; return s; })(); const f = memo(k => k < 2 ? k : (f(k - 1) + f(k - 2)) % 1000007), s = store({ a: 0, b: 0 }); let heard = 0; s.on(v => { heard += v.a; }); for (let i = 0; i < 400; i++) s.set(v => i % 2 ? { a: v.a + 1 } : { b: v.b + i }); return [n, f(90), heard, s.get().b].join(); } },
  'regular expressions: a log': { run() {
    const text = this.text ??= Array.from({ length: 200 }, (_, i) => `2026-12-${String(i % 28 + 1).padStart(2, '0')}T10:${String(i % 60).padStart(2, '0')}:07Z [${['INFO', 'WARN', 'ERROR'][i % 3]}] user.${i}@mail${i % 9}.example.org GET /api/items/${i * 13}?sort=name&page=${i % 7} ${200 + i % 5} ${i * 3}ms`).join('\n'), line = /^(\d{4})-(\d\d)-(\d\d)T([\d:]+)Z \[(\w+)\] (\S+@[\w.]+) (GET|POST) (\/\S*) (\d{3}) (\d+)ms$/gm; let n = 0, ms = 0; const hosts = {};
    for (const m of text.matchAll(line)) { n++; ms += +m[10]; const host = m[6].replace(/^.*@/, ''); hosts[host] = (hosts[host] || 0) + 1; if (/[?&]page=([3-6])\b/.test(m[8])) ms++; } return [n, ms, Object.keys(hosts).length, text.split(/\s+/).length, text.replace(/\b[a-z]+\b/g, w => w[0].toUpperCase()).length].join(); } },
  'garbage: many small trees': { run() { const make = d => d ? { l: make(d - 1), r: make(d - 1) } : { l: null, r: null }, count = t => t.l ? 1 + count(t.l) + count(t.r) : 1; let s = 0; for (let i = 0; i < 8; i++) s += count(make(9)); return s; } },
};
