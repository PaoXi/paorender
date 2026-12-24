import p from 'puppeteer-core'; import { serve } from '../server.js';
const s = await serve(8431), b = await p.launch({ executablePath: '/usr/bin/chromium', args: ['--no-first-run', ...(process.env.ARGS || '').split(' ').filter(Boolean)] });
const g = await b.newPage(); await g.goto('http://localhost:8431/bench.html'); await g.waitForFunction('window.ready');
for (const n of (process.argv[2] || 'simple').split(',')) for (const T of (process.argv[3] || '1,2,4,8').split(',')) for (const a of [false, true]) for (const aa of [false, true]) {
  const t = await g.evaluate((n, a, T, aa) => benchCPU(n, 200, { adaptive: a, antialias: aa }, T), n, a, +T, aa);
  console.log(n, 'threads', T, a ? 'adaptive' : 'full    ', aa ? 'aa' : '--', 'median', t.median.toFixed(1), 'p95', t.p95.toFixed(1), 'core', t.core.toFixed(1), 'setup', t.setup.toFixed(1), 'present', t.present.toFixed(1));
}
await b.close(); s.close();
