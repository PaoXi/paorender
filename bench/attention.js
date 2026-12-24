// How much of the screen is recomputed, compared with how much really changed? Camera still, scene content moving at 30 fps.
import p from 'puppeteer-core'; import fs from 'node:fs'; import { serve } from '../server.js';
const s = await serve(8437), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] }), g = await b.newPage(); g.on('pageerror', e => console.log('ERR', e.message));
await g.goto('http://localhost:8437/bench.html'); await g.waitForFunction('window.ready');
const out = await g.evaluate(async only => {
  const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), out = {}, W = 1280, H = 720, N = 40, med = a => a.sort((x, y) => x - y)[a.length >> 1];
  for (const n of only ? only.split(',') : Object.keys(scenes)) {
    const r = await PaoRenderer.create(); r.budget = r.targetMs = 0; r.setSize(W, H, false); const sc = await scenes[n].make(); r.toneMapping = sc.toneMapping ?? 0; sc.update(5); const cam = sc.camera.clone(); cam.updateMatrixWorld();
    let prev, px = 0, bl = 0, drawn = 0, samples = 0, shaded = 0; const ms = [], total = r.stride * r.rows / 64;
    for (let i = 0; i < N + 5; i++) {
      sc.update(5 + i / 30); await r.render(sc.scene, cam); if (i % 8 === 7) await new Promise(q => setTimeout(q));
      const A = new Uint32Array(r.ctx.getImageData(0, 0, W, H).data.buffer);
      if (i >= 5) { ms.push(r.info.total); drawn += r.info.blocksDrawn; samples += r.info.samples; shaded += r.info.pixelsDrawn ?? r.info.blocksDrawn * 64; for (let y = 0; y < H; y += 8) for (let x = 0; x < W; x += 8) { let c = 0; for (let j = 0; j < 8; j++) for (let k = 0; k < 8; k++) if (A[(y + j) * W + x + k] !== prev[(y + j) * W + x + k]) c++; px += c; if (c) bl++; } }
      prev = A;
    }
    const pc = v => +(v / N * 100).toFixed(2); r.dispose();
    out[n] = { 'changed px %': pc(px / (W * H)), 'changed blocks %': pc(bl * 64 / (W * H)), 'redrawn blocks %': pc(drawn / total), 'shaded px %': pc(shaded / (W * H)), samples: Math.round(samples / N), ms: +med(ms).toFixed(1) };
  }
  return out;
}, process.env.SCENES); console.table(out); if (process.argv[2]) fs.writeFileSync(process.argv[2], JSON.stringify(out, null, 1)); await b.close(); s.close();
