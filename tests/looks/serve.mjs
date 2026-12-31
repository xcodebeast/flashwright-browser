// The pages of OUT/www and the apps of Flashwright's benchmarks on local ports.
import { createReadStream, existsSync, statSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join } from 'node:path';

const types = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.css': 'text/css', '.svg': 'image/svg+xml', '.png': 'image/png', '.jpg': 'image/jpeg', '.webp': 'image/webp', '.woff2': 'font/woff2', '.woff': 'font/woff', '.ttf': 'font/ttf', '.json': 'application/json', '.webm': 'video/webm', '.mp4': 'video/mp4', '.mp3': 'audio/mpeg' };
export async function serve(out, flashwright) {
const server = createServer((req, res) => {
  let f = join(out, 'www', decodeURIComponent(new URL(req.url, 'http://x').pathname));
  if (existsSync(f) && statSync(f).isDirectory()) f = join(f, 'index.html');
  if (!existsSync(f)) { res.writeHead(404).end(); return; }
  res.writeHead(200, { 'content-type': types[extname(f)] ?? 'application/octet-stream', 'content-length': statSync(f).size });
  createReadStream(f).pipe(res);
}).listen(0, '127.0.0.1');
await new Promise(r => server.on('listening', r));
const shop = await (await import(join(flashwright, 'bench/apps/shop/server.mjs'))).startShopServer();
const inventory = await (await import(join(flashwright, 'bench/apps/inventory/server.mjs'))).startInventoryServer();
const bases = { '': `http://127.0.0.1:${server.address().port}`, shop: shop.url, inventory: inventory.url };
return { bases, close: async () => { await shop.close(); await inventory.close(); server.close(); } };
}
