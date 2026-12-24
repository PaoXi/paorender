// Compares: Chrome software WebGL (SwiftShader), this renderer (full / adaptive), and the real GPU. Same scenes, 1280x720.
import p from 'puppeteer-core'; import fs from 'node:fs'; import os from 'node:os'; import { serve } from '../server.js';
const N = +process.env.FRAMES || 90, ROUNDS = 3, names = (process.env.SCENES || 'simple,gallery,glass,leaves,product,bottle,fox,dense').split(','), sleep = ms => new Promise(r => setTimeout(r, ms));
const chrome = process.env.CHROME || '/usr/bin/chromium', med = a => [...a].sort((x, y) => x - y)[a.length >> 1];
const busy = async () => { const s = () => os.cpus().reduce((a, c) => { const t = Object.values(c.times).reduce((x, y) => x + y); return [a[0] + t - c.times.idle, a[1] + t]; }, [0, 0]); const a = s(); await sleep(1500); const b = s(); return (b[0] - a[0]) / (b[1] - a[1]); };
const waits = []; async function quiet() { let u, i = 0; while ((u = await busy()) > .2 && i++ < 40); waits.push(+u.toFixed(2)); }
const open = async args => { const b = await p.launch({ executablePath: chrome, protocolTimeout: 600000, args: ['--no-first-run', ...args] }); const g = await b.newPage(); await g.goto('http://localhost:8432/bench.html'); await g.waitForFunction('window.ready'); return [b, g]; };
const s = await serve(8432), out = { cpu: os.cpus()[0].model, logical: os.cpus().length, size: '1280x720', frames: N, rounds: ROUNDS, runs: {}, quality: {} };
const soft = ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader'], hard = ['--use-angle=gl', '--ignore-gpu-blocklist'];
const jobs = { software: [soft, (g, n) => g.evaluate((n, N) => benchGL(n, N), n, 15)], full: [['--disable-gpu'], (g, n) => g.evaluate((n, N) => benchCPU(n, N, { adaptive: false, reuse: false }), n, N)], ours: [['--disable-gpu'], (g, n) => g.evaluate((n, N) => benchCPU(n, N), n, N)], gpu: [hard, (g, n) => g.evaluate((n, N) => benchGL(n, N), n, N)] };
for (let r = 0; r < ROUNDS; r++) for (const n of names) for (const [k, [args, fn]] of Object.entries(jobs)) {
  const [b, g] = await open(args); if (k === 'software' || k === 'gpu') out[k + 'Name'] ??= await g.evaluate(() => gpuName());
  await quiet(); const x = await fn(g, n); await b.close(); ((out.runs[n] ??= {})[k] ??= []).push(x);
}
{ const [b, g] = await open(hard); for (const n of names) { const { psnr, off } = await g.evaluate(n => quality(n), n); out.quality[n] = { psnr, off }; } await b.close(); }
s.close(); out.busyBefore = waits; { const f = new URL('./results.json', import.meta.url); let old = {}; if (process.env.SCENES) try { old = JSON.parse(fs.readFileSync(f)); } catch {} fs.writeFileSync(f, JSON.stringify({ ...out, runs: { ...old.runs, ...out.runs }, quality: { ...old.quality, ...out.quality } }, null, 1)); }
console.log(out.softwareName, '|', out.gpuName, '| busy max', Math.max(...waits));
for (const n of names) { const R = out.runs[n], m = k => med(R[k].map(x => x.median)); const o = R.ours[0];
  console.log(n.padEnd(8), Object.keys(jobs).map(k => `${k} ${m(k).toFixed(1)} [${R[k].map(x => x.median.toFixed(0))}] p95 ${med(R[k].map(x => x.p95)).toFixed(0)}`).join(' | '), `| ${(m('software') / m('ours')).toFixed(1)}x | shaded ${(o.samples / o.covered * 100).toFixed(0)}% screen ${(o.blocksDrawn / o.blocks * 100).toFixed(1)}% | psnr ${out.quality[n].psnr.toFixed(1)} off ${out.quality[n].off.toFixed(2)}%`); }
