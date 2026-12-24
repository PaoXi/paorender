// Automatic resolution: moving camera in a heavy scene, then rest.
import p from './browser.js'; import { serve } from '../server.js';
const s = await serve(8440), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] }), g = await b.newPage(); await g.goto('http://localhost:8440/bench.html'); await g.waitForFunction('window.ready');
for (const n of ['gallery', 'leaves', 'dense']) console.log(n, await g.evaluate(async n => {
  const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), a = await PaoRenderer.create(), c = await PaoRenderer.create({ threads: 4 }), sc = await scenes[n].make(), med = l => l.sort((x, y) => x - y)[l.length >> 1], o = {};
  a.setSize(1280, 720, false); c.setSize(1280, 720, false); c.targetMs = 0; for (const t of [0, 25]) { a.targetMs = t; const l = []; for (let i = 0; i < 120; i++) { sc.update(5 + i / 30); await a.render(sc.scene, sc.camera); if (i > 40) l.push(a.info.total); } o[t ? 'target 25 ms' : 'full resolution'] = med(l).toFixed(1) + ' ms at ' + Math.round(a.cur * 100) + '%'; }
  for (let i = 0; i < 6; i++) await a.render(sc.scene, sc.camera); await c.render(sc.scene, sc.camera); await Promise.all([a.lodsReady(), c.lodsReady()]); c.lodPixels = 0; await a.render(sc.scene, sc.camera); await c.render(sc.scene, sc.camera); const A = a.ctx.getImageData(0, 0, 1280, 720).data, C = c.ctx.getImageData(0, 0, 1280, 720).data; let d = 0; for (let k = 0; k < A.length; k++) if (A[k] !== C[k]) d++;
  o['wrong bytes at rest'] = d; a.dispose(); c.dispose(); return o;
}, n)); await b.close(); s.close();
