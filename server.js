// Static server that sends the cross-origin isolation headers SharedArrayBuffer needs.
import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path'; import { fileURLToPath } from 'node:url';
const root = path.dirname(fileURLToPath(import.meta.url)), three = path.resolve(process.env.THREE_DIR || path.join(root, 'node_modules/three'));   // THREE_DIR: test against another three.js version
const types = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm' };
export function serve(port = 8420) {
  return new Promise(res => { const s = http.createServer((q, r) => {
    if (q.url === '/favicon.ico') { r.writeHead(204); return r.end(); }
    const u = decodeURIComponent(new URL(q.url, 'http://x').pathname);
    const base = u.startsWith('/lib/') ? path.join(root, 'lib') : u.startsWith('/three/addons/') ? path.join(three, 'examples/jsm') : u.startsWith('/three/') ? path.join(three, 'build') : path.join(root, 'web');
    const f = path.join(base, u.startsWith('/lib/') ? u.slice(5) : u.startsWith('/three/addons/') ? u.slice(14) : u.startsWith('/three/') ? u.slice(7) : u === '/' ? 'index.html' : u);
    if (!f.startsWith(base + path.sep)) { r.writeHead(403); return r.end(); }
    fs.readFile(f, (e, d) => { r.writeHead(e ? 404 : 200, { 'content-type': types[path.extname(f)] ?? 'text/plain', 'cache-control': 'no-store',
      'cross-origin-opener-policy': 'same-origin', 'cross-origin-embedder-policy': 'require-corp', 'cross-origin-resource-policy': 'same-origin' }); r.end(e ? 'not found' : d); });
  }); s.listen(port, '127.0.0.1', () => res(s)); });
}
if (process.argv[1] === fileURLToPath(import.meta.url)) { await serve(+process.env.PORT || 8420); console.log('http://localhost:' + (process.env.PORT || 8420)); }
