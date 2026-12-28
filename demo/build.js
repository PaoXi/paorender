// Builds the demo as a folder of plain files for any static host, also in a subfolder: node demo/build.js -> dist/
import fs from 'node:fs'; import path from 'node:path'; import { fileURLToPath } from 'node:url';
const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..'), out = path.join(root, 'dist'), three = process.env.THREE_DIR || path.join(root, 'node_modules/three'), cp = (a, b) => { fs.mkdirSync(path.dirname(path.join(out, b)), { recursive: true }); fs.copyFileSync(a, path.join(out, b)); };
fs.rmSync(out, { recursive: true, force: true });
for (const f of ['index.html', 'main.js']) cp(path.join(root, 'demo', f), f);
cp(path.join(root, 'lib/isolate.js'), 'isolate.js'); for (const f of ['paorender.js', 'worker.js', 'lod.js', 'dfg.js', 'upscale.js', 'core.wasm']) cp(path.join(root, 'lib', f), 'lib/' + f);
for (const f of ['Fox.glb', 'WaterBottle.glb', 'studio.hdr']) cp(path.join(root, 'web/assets', f), 'assets/' + f);
const built = f => path.join(three, 'build', f), min = fs.existsSync(built('three.module.min.js')) ? '.min' : '';   // r188 has no minified files
cp(built(`three.module${min}.js`), 'three/three.module.min.js'); if (fs.existsSync(built(`three.core${min}.js`))) cp(built(`three.core${min}.js`), `three/three.core${min}.js`);
 const done = new Set(), addon = f => { if (done.has(f)) return; done.add(f); const src = path.join(three, 'examples/jsm', f); cp(src, 'three/addons/' + f); for (const [, i] of fs.readFileSync(src, 'utf8').matchAll(/from '(\.[^']+)'/g)) addon(path.join(path.dirname(f), i)); };
['loaders/GLTFLoader.js', 'loaders/RGBELoader.js', 'controls/OrbitControls.js'].forEach(addon);
const credits = fs.readFileSync(path.join(root, 'README.md'), 'utf8').match(/^WaterBottle and BoomBox.*$/m)[0];
fs.writeFileSync(path.join(out, 'NOTICE.txt'), `PaoRender\n${fs.readFileSync(path.join(root, 'LICENSE'), 'utf8')}\nTest assets\n${credits}\n\nthree.js\n${fs.readFileSync(path.join(three, 'LICENSE'), 'utf8')}`); fs.writeFileSync(path.join(out, '.nojekyll'), '');
let n = 0, b = 0; const walk = d => { for (const f of fs.readdirSync(d, { withFileTypes: true })) { const p = path.join(d, f.name); if (f.isDirectory()) walk(p); else { n++; b += fs.statSync(p).size; } } }; walk(out); console.log(`dist/: ${n} files, ${(b / 1e6).toFixed(1)} MB`);
