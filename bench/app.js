// Drop-in test: the same ordinary app must pick the CPU without a GPU, WebGL with one, and actually draw and survive a resize.
import p from 'puppeteer-core'; import { serve } from '../server.js';
const s = await serve(8441), exe = process.env.CHROME || '/usr/bin/chromium', wait = ms => new Promise(r => setTimeout(r, ms)); let ok = true;
const soft = ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader'];
for (const [name, args, query, want] of [['no GPU', ['--disable-gpu'], '', 'CPU'], ['software WebGL only', soft, '', 'CPU'], ['GPU', ['--use-angle=gl', '--ignore-gpu-blocklist'], '', 'GPU'], ['GPU, forced CPU', ['--use-angle=gl', '--ignore-gpu-blocklist'], '?force=cpu', 'CPU']]) {
  const b = await p.launch({ executablePath: exe, args: ['--no-first-run', ...args], defaultViewport: { width: 900, height: 600 } }), g = await b.newPage(), errs = []; g.on('pageerror', e => errs.push(e.message)); g.on('console', m => /error/.test(m.type()) && errs.push(m.text()));
  await g.goto('http://localhost:8441/app.html' + query); await wait(2000); await g.setViewport({ width: 1100, height: 700 }); await wait(800); const a = await g.screenshot({ encoding: 'base64' }); await wait(300); const c = await g.screenshot({ encoding: 'base64' });
  const who = await g.$eval('#who', e => e.textContent), size = await g.$eval('canvas', e => [e.width, e.height].join('x')).catch(() => 'none'), pass = who.includes(want) && a !== c && size === '1100x700' && !errs.length; ok &&= pass;
  if (process.argv[2] && want === 'CPU') await g.screenshot({ path: process.argv[2] }); console.log(pass ? 'PASS' : 'FAIL', name, '->', who, size, errs.join(' | ')); await b.close();
}
s.close(); process.exitCode = ok ? 0 : 1;
