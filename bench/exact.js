// 60 frames of motion under a still camera, a camera move, more motion, then rest; every frame is compared.
// Proves reuse is lossless: with a still camera, frames built by skipping unchanged blocks must equal full redraws, bit for bit.
import p from './browser.js'; import { serve } from '../server.js';
const s = await serve(8434), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] }), g = await b.newPage(); g.on('pageerror', e => console.log('ERR', e.message));
await g.goto('http://localhost:8434/bench.html'); await g.waitForFunction('window.ready');
const bad = await g.evaluate(async () => {
  const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), out = {};
  for (const n of Object.keys(scenes)) {
    const a = await PaoRenderer.create({ threads: 4 }), c = await PaoRenderer.create({ threads: 4 }); a.setSize(1280, 720, false); c.setSize(1280, 720, false); c.reuse = false; a.targetMs = c.targetMs = 0;
    const sc = await scenes[n].make(); a.toneMapping = c.toneMapping = sc.toneMapping ?? 0; sc.update(5); let cam = sc.camera.clone(); let worst = 0, sharp = -1;
    for (let i = 0; i < 80; i++) {
      if (i < 68) sc.update(5 + i / 30);                    // things move, then rest
      if (i >= 60 && i < 64) cam.position.x += .05; cam.updateMatrixWorld();   // brief camera move in the middle
      if (i === 20 || i === 72) for (const r of [a, c]) r.setSize(800, 450, false);      // resolution changes, once in motion and once at rest
      if (i === 27 || i === 74) for (const r of [a, c]) r.setSize(1280, 720, false);
      await a.render(sc.scene, cam); await c.render(sc.scene, cam); if (!i) await Promise.all([a.lodsReady(), c.lodsReady()]);
      const A = a.ctx.getImageData(0, 0, 1280, 720).data, C = c.ctx.getImageData(0, 0, 1280, 720).data; let d = 0; for (let k = 0; k < A.length; k++) if (A[k] !== C[k]) d++;
      worst = Math.max(worst, d); if (a.info.asleep && sharp < 0 && i >= 68) sharp = i - 67; if (i % 8 === 7) await new Promise(q => setTimeout(q));
    }
    out[n] = { wrongBytes: worst, framesToSleep: sharp, asleepAtEnd: a.info.asleep }; a.dispose(); c.dispose();
  }
  return out;
}); console.log(bad); await b.close(); s.close();
