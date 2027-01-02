// As people use it. The version is in package.json.
import ts from 'typescript';
const code = `import { a } from './a'; export interface Item { id: number; name?: string } enum Color { Red, Green = 'g' }\nexport class Box<T extends Item> extends Base { private items: T[] = []; constructor(readonly size: number) { super(); } add = async (item: T, ...rest: T[]): Promise<void> => { for (const x of [item, ...rest]) if (x?.id! > this.size) this.items.push(x as T); else await a(\`n\${x.name ?? 'none'}\`); } }\nfunction area(w: number, h = 2): number { return w * h / 2; }\n`;
globalThis.kernel = { run: () => ts.transpileModule(code, { compilerOptions: { target: ts.ScriptTarget.ES2017, module: ts.ModuleKind.CommonJS } }).outputText.length };
