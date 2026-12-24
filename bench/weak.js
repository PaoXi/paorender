// A weak PC (2 threads by default), camera moving then stopping: does automatic resolution keep it usable? node bench/weak.js [threads]
import p from './browser.js'; import { serve } from '../server.js';
const s = await serve(8445), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] }), out = {};
for (const n of ['simple', 'bottle', 'fox', 'glass', 'gallery', 'leaves', 'dense']) for (const target of [0, 33]) {
  const g = await b.newPage(); await g.goto('http://localhost:8445/bench.html'); await g.waitForFunction('window.ready');
  out[`${n} ${target ? 'automatic' : 'fixed'}`] = await g.evaluate(async (n, target, threads) => {
    const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), r = await PaoRenderer.create({ threads }), sc = await scenes[n].make(), cam = sc.camera.clone(), t = []; r.setSize(1280, 720, false); r.targetMs = target; r.toneMapping = sc.toneMapping ?? 0; let size = 0, sizes = new Set();
    for (let i = 0; i < 70; i++) { sc.update(5 + i / 30); cam.copy(sc.camera); if (n === 'fox') { cam.position.applyAxisAngle(cam.up, i * .01); cam.lookAt(0, .8, 0); } cam.updateMatrixWorld(); await r.render(sc.scene, cam); if (i === 5) await r.lodsReady(); if (i >= 30) { t.push(r.info.total); sizes.add(r.domElement.width); size += r.domElement.width / 1280; } }
    for (let i = 0; i < 8; i++) await r.render(sc.scene, cam); const rest = r.domElement.width; t.sort((x, y) => x - y); r.dispose();
    return { 'median ms': +t[20].toFixed(1), 'slow frames (95%) ms': +t[37].toFixed(1), 'resolution moving %': Math.round(size / 40 * 100), 'size changes': sizes.size - 1, 'resolution at rest %': Math.round(rest / 1280 * 100) };
  }, n, target, +(process.argv[2] || 2)); await g.close();
}
console.table(out); await b.close(); s.close();
