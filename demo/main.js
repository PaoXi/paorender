import * as THREE from 'three'; import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js'; import { RGBELoader } from 'three/addons/loaders/RGBELoader.js'; import { OrbitControls } from 'three/addons/controls/OrbitControls.js'; import { PaoRenderer } from 'paorender';
const $ = i => document.getElementById(i), say = t => { $('msg').textContent = t; }, gltf = new GLTFLoader(), SKY = 0xb9d9d6;
const std = o => new THREE.MeshStandardMaterial({ roughness: .8, ...o }), rng = s => () => ((s = Math.imul(s ^ s >>> 15, 1 | s) + 0x6D2B79F5 | 0) >>> 0) / 4294967296;
const stage = (r, near = 1) => {
  const scene = new THREE.Scene(); scene.background = new THREE.Color(SKY); const sun = new THREE.DirectionalLight(0xfff0d8, 3.2), c = sun.shadow.camera; sun.position.set(5, 8, 4).multiplyScalar(r / 5); sun.castShadow = true; c.left = c.bottom = -r; c.right = c.top = r; c.near = .1; c.far = r * 5; sun.shadow.mapSize.set(1024, 1024); sun.shadow.normalBias = .02 * near;
  scene.add(sun, new THREE.HemisphereLight(0xdff3f5, 0x7c8a55, 1.5)); return scene;
};
const put = (scene, g, m, x = 0, y = 0, z = 0) => { const o = new THREE.Mesh(g, m); o.position.set(x, y, z); o.castShadow = o.receiveShadow = true; scene.add(o); return o; };
function leafTexture() {
  const n = 128, d = new Uint8Array(n * n * 4); for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) { const u = Math.abs(x / n * 2 - 1), v = y / n, w = .8 * Math.sin(Math.PI * Math.pow(v, .7)) + .04, rib = u < .04 || Math.abs((v * 9 + u * 3) % 1 - .5) < .05; d.set([255, 255, rib ? 190 : 235, u < w ? 255 : 0], (y * n + x) * 4); }
  const t = new THREE.DataTexture(d, n, n); t.colorSpace = THREE.SRGBColorSpace; t.magFilter = THREE.LinearFilter; t.minFilter = THREE.LinearMipmapLinearFilter; t.generateMipmaps = true; t.needsUpdate = true; return t;
}
const scenes = {
  async garden() {
    const s = stage(6), r = rng(11), fox = await gltf.loadAsync('./assets/Fox.glb'), o = new THREE.Object3D(), col = new THREE.Color();
    put(s, new THREE.CylinderGeometry(5.2, 4.7, .5, 72), std({ color: 0x86a34f }), 0, -.25); put(s, new THREE.CylinderGeometry(4.7, 3.2, 1, 72), std({ color: 0x7a5a3c }), 0, -1);
    const free = () => { for (;;) { const a = r() * 6.283, d = 1.7 + r() * 2.9; if (!(Math.sin(a) > .35 && Math.abs(Math.cos(a)) < .8)) return [Math.cos(a) * d, Math.sin(a) * d]; } };   // keep the view of the fox open
    const N = 260, leaves = new THREE.InstancedMesh(new THREE.PlaneGeometry(.24, .62).translate(0, .31, 0), std({ map: leafTexture(), alphaTest: .5, side: THREE.DoubleSide }), N); leaves.castShadow = leaves.receiveShadow = true;
    for (let i = 0, x, z; i < N; i++) { if (i % 10 === 0) [x, z] = free(); o.position.set(x, -.02, z); o.rotation.set(0, i * 2.4, 0); o.rotateX(.35 + r() * .5); o.scale.setScalar(.8 + r() * .7); o.updateMatrix(); leaves.setMatrixAt(i, o.matrix); leaves.setColorAt(i, col.setHSL(.2 + r() * .1, .5, .32 + r() * .16)); } s.add(leaves);
    for (const [x, z, k] of [[-3.1, -2, 1.25], [-1.6, -3.5, 1], [2.9, -2.4, 1.15], [3.9, -.4, .9], [.9, -4, 1.1]]) { put(s, new THREE.CylinderGeometry(.09 * k, .13 * k, .8 * k, 10), std({ color: 0x6d4a30 }), x, .4 * k, z); for (let i = 0; i < 3; i++) put(s, new THREE.ConeGeometry((.85 - i * .2) * k, 1.05 * k, 9), std({ color: new THREE.Color().setHSL(.33 + .03 * i, .35, .3 + .05 * i), flatShading: true }), x, (1.05 + i * .55) * k, z); }
    for (let i = 0; i < 9; i++) { const [x, z] = free(), k = .15 + r() * .28, m = put(s, new THREE.IcosahedronGeometry(k, 0), std({ color: 0x9a9c94, flatShading: true }), x, k * .4, z); m.rotation.set(r() * 6, r() * 6, 0); }
    const f = fox.scene; f.scale.setScalar(.0165); f.rotation.y = .75; f.position.set(-.2, 0, .6); f.traverse(o => { o.castShadow = o.receiveShadow = true; }); s.add(f); const mix = new THREE.AnimationMixer(f); mix.clipAction(fox.animations[0]).play();
    return { scene: s, eye: [2.7, 2.7, 8.2], at: [0, 1, 0], step: dt => mix.update(dt) };
  },
  async bottle() { const [g, env] = await Promise.all([gltf.loadAsync('./assets/WaterBottle.glb'), studio()]); return model(g, env); },
  async heavy() {
    const s = stage(20), r = rng(9), g = [new THREE.TorusKnotGeometry(.5, .17, 128, 12), new THREE.SphereGeometry(.7, 48, 24)], l = []; put(s, new THREE.PlaneGeometry(60, 60), std({ color: 0xdfe9c8 })).rotation.x = -Math.PI / 2;
    for (let i = 0; i < 300; i++) l.push(put(s, g[i % 2], std({ color: new THREE.Color().setHSL([.04, .1, .45, .5][r() * 4 | 0], .55, .5), roughness: .45 }), (i % 20 - 9.5) * 1.7, .8, ((i / 20 | 0) - 7) * 1.7));
    let t = 0; return { scene: s, eye: [9, 8, 17], at: [0, 0, 0], step: dt => { t += dt; for (let i = 145; i < 156; i += 2) l[i - 1].rotation.y = t; } };
  }
};
let env; const studio = () => env ??= new RGBELoader().loadAsync('./assets/studio.hdr').then(t => { t.mapping = THREE.EquirectangularReflectionMapping; return t; });
function model(g, env) {
  const s = stage(3), o = g.scene, box = new THREE.Box3().setFromObject(o), size = box.getSize(new THREE.Vector3()), mid = box.getCenter(new THREE.Vector3()), k = 1.8 / Math.max(size.x, size.y, size.z), p = new THREE.Group(); s.environment = env; s.children[1].intensity = .2; s.children[0].intensity = 1.6;
  o.position.sub(new THREE.Vector3(mid.x, box.min.y, mid.z)); p.scale.setScalar(k); p.add(o); p.traverse(o => { o.castShadow = o.receiveShadow = true; }); s.add(p); put(s, new THREE.CylinderGeometry(1.7, 1.6, .16, 72), std({ color: 0xdfe9c8 }), 0, -.08);
  const mix = g.animations.length ? new THREE.AnimationMixer(o) : null; mix?.clipAction(g.animations[0]).play(); return { scene: s, eye: [2, 1.6, 3.4], at: [0, size.y * k / 2, 0], step: dt => mix?.update(dt), tone: THREE.ACESFilmicToneMapping };
}
async function start() {
  const r = await PaoRenderer.create({ canvas: $('c') }), camera = new THREE.PerspectiveCamera(38, 1, .1, 120), controls = new OrbitControls(camera, $('v')), made = {}, still = matchMedia('(prefers-reduced-motion: reduce)').matches; r.shadowMap.enabled = true; controls.enableDamping = true; controls.enableZoom = false; controls.enablePan = false; controls.maxPolarAngle = 1.5; controls.autoRotateSpeed = 1.2; $('v').style.touchAction = 'pan-y';
  let now, last = 0, shown = 0, seen = true, ms = 0, busy = 0; const on = id => $(id).getAttribute('aria-pressed') === 'true', flip = (id, v = !on(id)) => $(id).setAttribute('aria-pressed', v); for (const id of ['eye', 'turn', 'stop']) $(id).onclick = () => flip(id); flip('stop', still);
  const show = async (name, load) => {
    const me = ++busy; say(name === 'own' ? 'Opening your model…' : 'Loading the scene…');
    try { const s = load ? await load() : made[name] ??= await scenes[name](); if (me !== busy) return; if (load) made.own = s; now = s; r.toneMapping = s.tone ?? THREE.NoToneMapping; camera.position.set(...s.eye); controls.target.set(...s.at); fit(); say(''); }
    catch (e) { if (me === busy) say((name === 'own' ? 'This file could not be opened: ' : 'The scene could not be loaded: ') + e.message); }
  };
  const fit = () => { const w = $('v').clientWidth, h = $('v').clientHeight, k = Math.min(1, Math.sqrt(1280 * 720 / (w * h))); r.setSize(Math.round(w * k), Math.round(h * k), false); camera.aspect = w / h; const wide = Math.min(1, camera.aspect / 1.5); camera.fov = 2 * Math.atan(Math.tan(.33) / wide) * 180 / Math.PI; camera.updateProjectionMatrix(); };
  new ResizeObserver(fit).observe($('v')); new IntersectionObserver(l => { seen = l.at(-1).isIntersecting; }).observe($('v'));
  $('scene').onchange = () => show($('scene').value);
  const open = f => { if (!f) return; show('own', async () => { const [g, e] = await Promise.all([f.arrayBuffer().then(b => gltf.parseAsync(b, '')), studio()]); $('scene').querySelector('[value=own]').hidden = false; $('scene').value = 'own'; return model(g, e); }); }; $('file').onchange = () => open($('file').files[0]);
  const v = $('v'); v.ondragover = e => { e.preventDefault(); v.classList.add('drop'); }; v.ondragleave = () => v.classList.remove('drop'); v.ondrop = e => { e.preventDefault(); v.classList.remove('drop'); open(e.dataTransfer.files[0]); };
  const overlay = () => {
    const { bits, tilesX, width: w, height: h } = r.attention(), o = $('o'), g = o.getContext('2d'); if (o.width !== w || o.height !== h) { o.width = w; o.height = h; }
    const im = g.createImageData(w, h), px = new Uint32Array(im.data.buffer); for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) if (!(bits[((y >> 6) * tilesX + (x >> 6)) * 512 + (y & 63) * 8 + (x >> 3 & 7)] >> (x & 7) & 1)) px[y * w + x] = 0xd02f3012; g.putImageData(im, 0, 0);
  };
  const frame = async t => {
    const dt = Math.min(.1, (t - last) / 1000); last = t;
    if (now && seen) {
      controls.autoRotate = on('turn'); controls.update(dt); if (!on('stop')) now.step(dt);
      try { await r.render(now.scene, camera); } catch (e) { return say('Drawing stopped: ' + e.message); }
      $('o').hidden = !on('eye'); if (on('eye')) overlay(); const i = r.info; ms = i.asleep ? 0 : ms ? ms * .85 + i.total * .15 : i.total;
      if (t - shown > 250) { shown = t; const part = i.asleep ? 0 : i.pixelsDrawn / (r.w * r.h) * 100; $('n1').textContent = (part && part < 10 ? part.toFixed(1) : Math.min(100, Math.round(part))) + '%'; $('n2').textContent = i.asleep ? 'resting' : ms.toFixed(0) + ' ms'; $('n3').textContent = `${i.asleep ? 0 : i.workers} of ${r.threads}`; $('n4').textContent = Math.round(r.cur * 100) + '%'; }
    }
    requestAnimationFrame(frame);
  };
  await show('garden'); requestAnimationFrame(frame);
}
const fail = why => say('This browser cannot run the demo: ' + why);
if (window.crossOriginIsolated) start().catch(e => fail(e.message)); else if (!window.isolating) fail('it does not allow shared memory here. A private window or an old browser can cause this.'); else addEventListener('isolate-failed', () => fail('its service worker is switched off, which happens in some private windows.'));
