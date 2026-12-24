// Where the worker threads spend their time, by function, camera moving. node bench/profile.js [scenes]
import p from './browser.js'; import { serve } from '../server.js';
const s = await serve(8439), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] });
for (const n of (process.argv[2] || 'leaves').split(',')) {
  const g = await b.newPage(); await g.goto('http://localhost:8439/bench.html'); await g.waitForFunction('window.ready');
  await g.evaluate(async n => { const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), r = await PaoRenderer.create({ threads: 4 }), sc = await scenes[n].make(); r.budget = r.targetMs = 0; r.setSize(1280, 720, false); r.toneMapping = sc.toneMapping ?? 0; window.run = async (N, o) => { for (let i = 0; i < N; i++) { sc.update(5 + (o + i) / 30); await r.render(sc.scene, sc.camera); } }; await run(15, 0); await r.lodsReady(); await run(15, 15); }, n);
  const t = {}, cs = g.workers().map(w => w.client); for (const c of cs) { await c.send('Profiler.enable'); await c.send('Profiler.setSamplingInterval', { interval: 250 }); await c.send('Profiler.start'); } await g.evaluate(() => run(60, 30));
  for (const c of cs) { const { profile } = await c.send('Profiler.stop'), by = {}; for (const x of profile.nodes) by[x.id] = x; profile.samples.forEach((id, i) => { const f = by[id].callFrame.functionName || '?'; t[f] = (t[f] || 0) + profile.timeDeltas[i] / 60000; }); }
  console.log(n, 'CPU ms per frame:', Object.entries(t).sort((a, x) => x[1] - a[1]).filter(e => e[1] > .5).map(([k, v]) => `${k === 'onmessage' ? 'waiting' : k} ${v.toFixed(1)}`).join(', ')); await g.close();
}
await b.close(); s.close();
