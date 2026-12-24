import p from 'puppeteer-core'; import fs from 'node:fs'; import { serve } from '../server.js';
const s = await serve(8431), b = await p.launch({ executablePath: '/usr/bin/chromium', args: ['--no-first-run', '--use-angle=gl', '--ignore-gpu-blocklist'] });
const g = await b.newPage(); g.on('console', m => console.log('[page]', m.text())); g.on('pageerror', e => console.log('[err]', e.message));
await g.goto('http://localhost:8431/bench.html'); await g.waitForFunction('window.ready');
console.log(await g.evaluate(() => gpuName()));
for (const n of (process.argv[3] || 'gallery,simple,product,glass,dense').split(',')) for (const a of [false, true]) {
  const q = await g.evaluate((n, a) => quality(n, { adaptive: a }), n, a);
  for (const k in q.last) fs.writeFileSync(`${process.argv[2]}/${n}-${a ? 'adaptive' : 'full'}-${k}.png`, Buffer.from(q.last[k].split(',')[1], 'base64'));
  const t = await g.evaluate((n, a) => benchCPU(n, 40, { adaptive: a }), n, a);
  console.log(n, a ? 'adaptive' : 'full', 'psnr', q.psnr.toFixed(1), 'off%', q.off.toFixed(2), 'ms', t.median.toFixed(1), 'core', t.core.toFixed(1), 'setup', t.setup.toFixed(1), 'present', t.present.toFixed(1), 'shaded', (t.samples / t.covered * 100).toFixed(0) + '%', 'blocks', (t.blocksDrawn / t.blocks * 100).toFixed(1) + '%', t.triangles);
}
await b.close(); s.close();
