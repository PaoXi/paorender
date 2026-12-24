// The first moments of a scene on a simulated weak PC: every early frame, and when the simplified copies are ready. node bench/start.js [scenes] [threads]
import p from './browser.js'; import { serve } from '../server.js';
const names = (process.argv[2] || 'bottle,fox,gallery,leaves,dense').split(','), threads = +(process.argv[3] || 2), s = await serve(8448), out = {};
for (const n of names) {
  const b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] }), g = await b.newPage(); await g.goto('http://localhost:8448/bench.html'); await g.waitForFunction('window.ready');
  const o = await g.evaluate(async (n, threads) => {
    const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), sc = await scenes[n].make(), t0 = performance.now(), r = await PaoRenderer.create({ threads }), made = performance.now() - t0, f = []; r.setSize(1280, 720, false); r.toneMapping = sc.toneMapping ?? 0; const t1 = performance.now(); let lods = 0, calm = 0;
    for (let i = 0; i < 400 && performance.now() - t1 < 12000; i++) { sc.update(5 + i / 30); await r.render(sc.scene, sc.camera); f.push([r.info.setup + (r.info.prepare ?? 0), r.info.core + r.info.present, r.info.scale * 100]); if (!lods && i > 1 && r.lodJobs === 0) lods = performance.now() - t1; await new Promise(q => setTimeout(q)); }
    const slow = f.findLastIndex((x, i) => i < 40 && x[0] + x[1] > 50); let sum = 0; for (let i = 0; i <= slow; i++) sum += f[i][0] + f[i][1];
    return { made, f: f.slice(0, 10), lods, slow: slow + 1, sum }; }, n, threads);
  console.log(n, '| setup+draw ms @ resolution:', o.f.map(x => `${x[0].toFixed(0)}+${x[1].toFixed(0)}@${x[2].toFixed(0)}`).join(' '));
  out[n] = { 'renderer ready ms': Math.round(o.made), 'first frame ms': Math.round(o.f[0][0] + o.f[0][1]), 'second ms': Math.round(o.f[1][0] + o.f[1][1]), 'third ms': Math.round(o.f[2][0] + o.f[2][1]), 'last frame over 50 ms': o.slow, 'copies ready ms': Math.round(o.lods) }; await b.close();
}
console.table(out); s.close();
