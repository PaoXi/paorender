// Same scenes in Chromium and Firefox: time per frame with a moving camera, and is the picture the same, byte for byte? node bench/browsers.js [threads]
import { execFileSync } from 'node:child_process'; import p from './browser.js'; import { serve } from '../server.js';
if (process.argv[3]) {
  const s = await serve(8447), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] }), g = await b.newPage(); await g.goto('http://localhost:8447/bench.html'); await g.waitForFunction('window.ready');
  console.log(JSON.stringify(await g.evaluate(async threads => {
    const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), out = {};
    for (const n of Object.keys(scenes)) {
      const r = await PaoRenderer.create({ threads }), sc = await scenes[n].make(), t = [], pr = [], cam = sc.camera; r.setSize(1280, 720, false); r.toneMapping = sc.toneMapping ?? 0; r.targetMs = r.budget = 0;
      await r.render(sc.scene, cam); await r.lodsReady();
      for (let i = 0; i < 50; i++) { sc.update(5 + i / 30); cam.position.x += .001 * i; cam.updateMatrixWorld(); await r.render(sc.scene, cam); if (i > 15) { t.push(r.info.total); pr.push(r.info.present); } await new Promise(q => setTimeout(q)); }
      const d = r.ctx.getImageData(0, 0, 1280, 720).data; let h = 0; for (let i = 0; i < d.length; i++) h = Math.imul(h, 31) + d[i] | 0; const med = l => l.sort((x, y) => x - y)[l.length >> 1];
      out[n] = [med(t), med(pr), h]; r.dispose();
    }
    return out;
  }, +process.argv[2]))); await b.close(); s.close();
} else {
  const T = process.argv[2] || 4, get = B => JSON.parse(execFileSync(process.execPath, [import.meta.filename, T, 'child'], { env: { ...process.env, BROWSER: B } }).toString().trim().split('\n').pop()), a = get('chromium'), f = get('firefox'), a2 = get('chromium'), f2 = get('firefox'), o = {};
  for (const n in a) { const c = Math.min(a[n][0], a2[n][0]), x = Math.min(f[n][0], f2[n][0]); o[n] = { 'Chromium ms': +c.toFixed(1), 'Firefox ms': +x.toFixed(1), 'of which showing it (C / F)': a[n][1].toFixed(1) + ' / ' + f[n][1].toFixed(1), 'same picture': a[n][2] === f[n][2] }; }
  console.table(o);
}
