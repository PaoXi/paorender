// Match against WebGL with other three.js versions. node bench/versions.js <folder with three folders> [scenes]
import { spawnSync } from 'node:child_process'; import fs from 'node:fs'; import path from 'node:path'; import p from './browser.js'; import { serve } from '../server.js';
if (process.env.SHOTS) fs.mkdirSync(process.env.SHOTS, { recursive: true });
if (process.argv[3] === 'child') {
  const s = await serve(8452), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--use-angle=gl', '--ignore-gpu-blocklist'] }), out = {}, notes = new Set();
  for (const n of process.argv[4].split(',')) {
    const g = await b.newPage(); g.on('console', m => /warn|error/.test(m.type()) && !/GPU stall|GL Driver|favicon/.test(m.text()) && notes.add(m.text().slice(0, 160))); g.on('pageerror', e => notes.add('ERR ' + e.message.slice(0, 160)));
    try { await g.goto('http://localhost:8452/bench.html'); await g.waitForFunction('window.ready', { timeout: 8000 }); const q = await g.evaluate(n => quality(n), n); out[n] = q.psnr.toFixed(1); if (process.argv[5]) for (const k of ['gl', 'cpu']) fs.writeFileSync(`${process.argv[5]}-${n}-${k}.png`, Buffer.from(q.last[k].split(',')[1], 'base64')); } catch (e) { out[n] = 'FAIL'; notes.add(e.message.split('\n')[0].slice(0, 160)); } await g.close();
  }
  console.log(JSON.stringify({ out, notes: [...notes] })); await b.close(); s.close();
} else {
  const dir = path.resolve(process.argv[2]), names = process.argv[3] || 'simple,gallery,product,glass,fox,bottle,leaves,dense,stage,room,lantern', all = {}, said = {};
  for (const v of fs.readdirSync(dir).filter(f => fs.existsSync(path.join(dir, f, 'build')))) {
    const r = spawnSync(process.execPath, [import.meta.filename, 'x', 'child', names, ...(process.env.SHOTS ? [path.join(process.env.SHOTS, v)] : [])], { env: { ...process.env, THREE_DIR: path.join(dir, v) } }), line = r.stdout.toString().trim().split('\n').pop();
    try { const o = JSON.parse(line); all[v] = o.out; for (const n of o.notes) (said[n] ??= []).push(v); } catch { all[v] = { error: r.stderr.toString().slice(0, 80) }; }
  }
  console.table(all); for (const n in said) console.log(said[n].join(' ') + ': ' + n);
}
