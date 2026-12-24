// CPU time per frame of two builds, alternating: node bench/ab.js <folder with another lib/> [scenes] [threads]. Camera still, content moving; MOVE=1 moves the camera too.
import p from './browser.js'; import fs from 'node:fs'; import { serve } from '../server.js';
const ticks = root => { const kids = {}, t = {}; for (const d of fs.readdirSync('/proc')) if (/^\d+$/.test(d)) try { const f = fs.readFileSync(`/proc/${d}/stat`, 'utf8'), a = f.slice(f.lastIndexOf(')') + 2).split(' '); (kids[a[1]] ??= []).push(d); t[d] = +a[11] + +a[12]; } catch {} let n = 0; const go = q => { n += t[q] ?? 0; (kids[q] ?? []).forEach(go); }; go(String(root)); return n; };
const other = process.argv[2], names = (process.argv[3] || 'simple,product,hidden,fox,bottle,glass').split(','), threads = +(process.argv[4] || 0) || undefined, s = await serve(8440), med = a => a.sort((x, y) => x - y)[a.length >> 1], N = 150, out = {};
for (const n of names) {
  const res = { a: [], b: [] }, wall = { a: [], b: [] };
  for (let round = 0; round < 3; round++) for (const k of round & 1 ? ['b', 'a'] : ['a', 'b']) {
    const b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] }), g = await b.newPage();
    if (k === 'a') { await g.setRequestInterception(true); g.on('request', q => { const m = new URL(q.url()).pathname.match(/^\/lib\/(.+)/); m ? q.respond({ status: 200, headers: { 'Cross-Origin-Embedder-Policy': 'require-corp', 'Cross-Origin-Resource-Policy': 'same-origin' }, contentType: m[1].endsWith('wasm') ? 'application/wasm' : 'text/javascript', body: fs.readFileSync(`${other}/lib/${m[1]}`) }) : q.continue(); }); }
    await g.goto('http://localhost:8440/bench.html'); await g.waitForFunction('window.ready');
    const go = (n, N, from, threads) => g.evaluate(async (n, N, from, threads, move) => {
      if (!window.st) { const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), r = await PaoRenderer.create({ threads }), sc = await scenes[n].make(); r.setSize(1280, 720, false); r.targetMs = 0; r.toneMapping = sc.toneMapping ?? 0; sc.update(5); const cam = sc.camera.clone(); cam.updateMatrixWorld(); window.st = { r, sc, cam }; }
      const { r, sc, cam } = st, t = []; await r.lodsReady?.(); for (let i = from; i < from + N; i++) { sc.update(5 + i / 30); if (move) { if (n !== 'fox' && n !== 'product' && n !== 'hidden') cam.copy(sc.camera); else { cam.position.applyAxisAngle(cam.up, .01); cam.lookAt(0, .8, 0); } cam.updateMatrixWorld(); } await r.render(sc.scene, cam); t.push(r.info.total); if (i % 8 === 7) await new Promise(q => setTimeout(q)); } return t.sort((x, y) => x - y)[t.length >> 1];
    }, n, N, from, threads, !!process.env.MOVE);
    await go(n, 60, 0, threads); const t0 = ticks(b.process().pid), w = await go(n, N, 60, threads); res[k].push((ticks(b.process().pid) - t0) * 10 / N); wall[k].push(w); await b.close();
  }
  out[n] = { 'other: CPU ms': +med(res.a).toFixed(1), 'this: CPU ms': +med(res.b).toFixed(1), 'saved %': Math.round((1 - med(res.b) / med(res.a)) * 100), 'other: frame ms': +med(wall.a).toFixed(1), 'this: frame ms': +med(wall.b).toFixed(1) };
}
console.table(out); s.close();
