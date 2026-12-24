// CPU usage (in cores) of the whole browser while showing a scene at a fixed 30 fps.
import p from 'puppeteer-core'; import fs from 'node:fs'; import { serve } from '../server.js';
const s = await serve(8436), out = {}, soft = ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader'];
const ticks = root => { const kids = {}, t = {}; for (const d of fs.readdirSync('/proc')) if (/^\d+$/.test(d)) try { const f = fs.readFileSync(`/proc/${d}/stat`, 'utf8'); const a = f.slice(f.lastIndexOf(')') + 2).split(' '); (kids[a[1]] ??= []).push(d); t[d] = +a[11] + +a[12]; } catch {} let n = 0; const go = q => { n += t[q] ?? 0; (kids[q] ?? []).forEach(go); }; go(String(root)); return n; };
for (const [label, mode] of [['still', 'still'], ['one moving object', 'product']]) for (const kind of ['software', 'noskip', 'ours']) {
  const b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', ...(kind === 'software' ? soft : ['--disable-gpu'])] }), g = await b.newPage(); await g.goto('http://localhost:8436/bench.html'); await g.waitForFunction('window.ready');
  await g.evaluate(async (mode, kind) => {
    const THREE = await import('three'), { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), sc = await scenes.product.make(); sc.update(1); let r, draw; window.frames = 0;
    if (kind === 'software') { r = new THREE.WebGLRenderer({ antialias: true }); r.shadowMap.enabled = true; r.setSize(1280, 720, false); const px = new Uint8Array(4), x = r.getContext(); draw = () => { r.render(sc.scene, sc.camera); x.readPixels(0, 0, 1, 1, x.RGBA, x.UNSIGNED_BYTE, px); }; }
    else { r = await PaoRenderer.create(); r.setSize(1280, 720, false); r.reuse = kind === 'ours'; r.targetMs = 0; draw = () => r.render(sc.scene, sc.camera); }
    let t = 1; const loop = async () => { const a = performance.now(); if (mode === 'product') sc.update(t += 1 / 30); await draw(); window.frames++; setTimeout(loop, Math.max(0, 1000 / 30 - (performance.now() - a))); }; loop();
  }, mode, kind);
  await new Promise(r => setTimeout(r, 4000)); const pid = b.process().pid, a = ticks(pid), f = await g.evaluate(() => frames), t0 = Date.now(); await new Promise(r => setTimeout(r, 6000));
  const sec = (Date.now() - t0) / 1000, cores = (ticks(pid) - a) / 100 / sec, fps = (await g.evaluate(() => frames) - f) / sec; await b.close();
  (out[label] ??= {})[kind] = { cores: +cores.toFixed(2), fps: +fps.toFixed(1), cpuMsPerFrame: +(cores * 1000 / fps).toFixed(1) };
}
s.close(); fs.writeFileSync(new URL('./usage.json', import.meta.url), JSON.stringify(out, null, 1)); console.log(out);
