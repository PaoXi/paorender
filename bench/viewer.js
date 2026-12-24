// Smoke test: viewer page, file opening, automatic resolution while orbiting, rest state.
import p from 'puppeteer-core'; import { fileURLToPath } from 'node:url'; import { serve } from '../server.js';
const s = await serve(8439), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'], defaultViewport: { width: 1280, height: 820 } }), g = await b.newPage(), wait = ms => new Promise(r => setTimeout(r, ms));
g.on('pageerror', e => console.log('ERR', e.message)); g.on('console', m => console.log('LOG', m.text())); const st = async l => console.log(l + ':', await g.$eval('#s', e => e.textContent));
await g.goto('http://localhost:8439/viewer.html'); await wait(5000); await st('example at rest');
await g.mouse.move(640, 400); await g.mouse.down(); for (let i = 0; i < 90; i++) { await g.mouse.move(640 + i * 3, 400 - i * .5); await wait(16); } await st('while orbiting'); await g.mouse.up(); await wait(2500); await st('after orbiting');
await (await g.$('#f')).uploadFile(fileURLToPath(new URL('../web/assets/BoomBox.glb', import.meta.url))); await wait(5000); await st('opened file'); if (process.argv[2]) await g.screenshot({ path: process.argv[2] });
await g.select('#e', 'Fox'); await wait(3000); await st('animated'); await b.close(); s.close();
