// Camera still, things and lights moving, on a simulated weak PC: speed and resolution, then rest. node bench/busy.js [threads] [scenes]
import p from './browser.js'; import { serve } from '../server.js';
const s = await serve(8447), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] }), out = {};
for (const n of (process.argv[3] || 'simple,product,bottle,fox,gallery,dense,stage,room,lantern').split(',')) for (const target of [0, 33]) {
  const g = await b.newPage(); await g.goto('http://localhost:8447/bench.html'); await g.waitForFunction('window.ready');
  out[`${n} ${target ? 'automatic' : 'fixed'}`] = await g.evaluate(async (n, target, threads) => {
    const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), r = await PaoRenderer.create({ threads }), sc = await scenes[n].make(), t = [], sizes = []; r.setSize(1280, 720, false); r.targetMs = target; r.toneMapping = sc.toneMapping ?? 0; sc.update(5); const cam = sc.camera.clone(); cam.updateMatrixWorld();
    for (let i = 0; i < 160; i++) { sc.update(5 + i / 30); await r.render(sc.scene, cam); if (i === 5) await r.lodsReady(); if (i >= 60) { t.push(r.info.total); sizes.push(r.domElement.width); } }
    let sharp = -1; for (let i = 0; i < 12; i++) { await r.render(sc.scene, cam); if (sharp < 0 && r.domElement.width === 1280 && r.info.asleep) sharp = i + 1; }
    const c = await PaoRenderer.create({ threads }); c.setSize(1280, 720, false); c.targetMs = 0; c.toneMapping = r.toneMapping; await c.render(sc.scene, cam); const A = r.ctx.getImageData(0, 0, 1280, 720).data, C = c.ctx.getImageData(0, 0, 1280, 720).data; let d = 0; for (let k = 0; k < A.length; k++) if (A[k] !== C[k]) d++;
    t.sort((x, y) => x - y); r.dispose(); c.dispose();
    return { 'median ms': +t[50].toFixed(1), '95% ms': +t[95].toFixed(1), 'resolution %': Math.round(sizes.reduce((a, x) => a + x, 0) / sizes.length / 12.8), 'size changes': sizes.filter((x, i) => i && x !== sizes[i - 1]).length, 'frames until sharp': sharp, 'wrong bytes at rest': d };
  }, n, target, +(process.argv[2] || 2)); await g.close();
}
console.table(out); await b.close(); s.close();
