// As people use it. The version is in package.json.
import * as acorn from 'acorn';
const plain = Array.from({ length: 12 }, (_, i) => `class Box${i} extends Base { #n = 1; constructor(size) { super(); this.size = size; } add(item, ...rest) { for (const x of [item, ...rest]) { if (x?.id > this.size) this.items.push(x); else a(\`n\${x.name ?? 'none'}\`); } return { ...this, [key]: /a+b/gi.test(s) }; } }\n`).join('');
globalThis.kernel = { run: () => { const t = acorn.parse(plain, { ecmaVersion: 2024 }); return t.body.length + '/' + t.end; } };
