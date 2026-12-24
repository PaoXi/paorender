import p from 'puppeteer-core'; import { serve } from '../server.js';
const s = await serve(8433), b = await p.launch({ executablePath: '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'], defaultViewport: { width: 1320, height: 960 } }), g = await b.newPage();
g.on('pageerror', e => console.log('ERR', e.message)); g.on('console', m => console.log(m.text()));
await g.goto('http://localhost:8433/'); await new Promise(r => setTimeout(r, 4000)); await g.select('#scene', 'product'); await g.click('#eye'); await new Promise(r => setTimeout(r, 2500)); await g.screenshot({ path: process.argv[2] });
await g.click('#eye'); for (const k of ['simple', 'glass', 'dense']) { await g.select('#scene', k); await new Promise(r => setTimeout(r, 2500)); console.log(k, await g.$eval('#s', e => e.innerText.replace(/\n/g, ' '))); }
await b.close(); s.close();
