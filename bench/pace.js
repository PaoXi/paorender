// Every frame of a moving camera on a simulated weak PC: time, resolution, awake workers. node bench/pace.js [scene] [threads] [frames]
import p from 'puppeteer-core'; import { serve } from '../server.js';
const [scene = 'leaves', threads = 2, frames = 120] = process.argv.slice(2), s = await serve(8446), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] });
const g = await b.newPage(); await g.goto('http://localhost:8446/bench.html'); await g.waitForFunction('window.ready');
const rows = await g.evaluate(async (n, threads, frames) => {
  const { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), r = await PaoRenderer.create({ threads }), sc = await scenes[n].make(), cam = sc.camera.clone(), out = []; r.setSize(1280, 720, false); r.toneMapping = sc.toneMapping ?? 0;
  for (let i = 0; i < frames; i++) { sc.update(5 + i / 30); cam.copy(sc.camera); cam.updateMatrixWorld(); await r.render(sc.scene, cam); const f = r.info; out.push([f.total, f.setup, f.core, f.present, r.domElement.width / 1280 * 100, f.workers]); }
  return out;
}, scene, +threads, +frames);
console.log('frame total setup core present res% workers'); rows.forEach((r, i) => console.log(i, ...r.map(x => +(+x).toFixed(1))));
const t = rows.slice(30).map(r => r[0]).sort((x, y) => x - y); console.log('from frame 30: median', t[t.length >> 1].toFixed(1), '95%', t[Math.floor(t.length * .95)].toFixed(1), 'worst', t.at(-1).toFixed(1));
await b.close(); s.close();
