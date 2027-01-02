// As people use it. The version is in package.json.
import { marked } from 'marked';
const page = `# Title\n\nSome *text* with **bold**, \`code\` and a [link](https://example.org "t").\n\n- one\n- two\n  - three\n\n> quote\n\n| a | b |\n|---|---|\n| 1 | 2 |\n\n\`\`\`js\nlet x = 1;\n\`\`\`\n\n`.repeat(5);
globalThis.kernel = { run: () => marked.parse(page).length };
