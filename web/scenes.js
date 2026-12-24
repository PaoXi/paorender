// Deterministic test scenes, shared by the CPU renderer and the three.js WebGL reference.
import * as THREE from 'three';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js'; import { RGBELoader } from 'three/addons/loaders/RGBELoader.js';
const cache = {}, gltf = n => cache[n] ??= new GLTFLoader().loadAsync(`./assets/${n}.glb`), hdr = n => cache[n] ??= new RGBELoader().loadAsync(`./assets/${n}.hdr`).then(t => { t.mapping = THREE.EquirectangularReflectionMapping; return t; });
function rng(s) { return () => ((s = Math.imul(s ^ s >>> 15, 1 | s) + 0x6D2B79F5 | 0) >>> 0) / 4294967296; }
function tiles(size = 512) {
  const d = new Uint8Array(size * size * 4), r = rng(7);
  for (let y = 0; y < size; y++) for (let x = 0; x < size; x++) {
    const cx = x >> 6, cy = y >> 6, edge = (x & 63) < 2 || (y & 63) < 2, n = r() * 22, b = edge ? 60 : ((cx + cy) & 1 ? 205 : 150);
    d.set([b + n, b * .95 + n, b * .86 + n, 255], (y * size + x) * 4);
  }
  const t = new THREE.DataTexture(d, size, size); t.colorSpace = THREE.SRGBColorSpace; t.wrapS = t.wrapT = THREE.RepeatWrapping;
  t.magFilter = THREE.LinearFilter; t.minFilter = THREE.LinearMipmapLinearFilter; t.generateMipmaps = true; t.needsUpdate = true; return t;
}
const std = o => new THREE.MeshStandardMaterial(o);
function base(bg) {
  const scene = new THREE.Scene(); scene.background = new THREE.Color(bg);
  const camera = new THREE.PerspectiveCamera(50, 16 / 9, .1, 200);
  const mesh = (g, m, x, y, z) => { const o = new THREE.Mesh(g, m); o.position.set(x, y, z); o.castShadow = o.receiveShadow = true; scene.add(o); return o; };
  const floor = (s, rep, rough = .6) => { const t = tiles(); t.repeat.set(rep, rep); const f = mesh(new THREE.PlaneGeometry(s, s, 8, 8), std({ map: t, roughness: rough }), 0, 0, 0); f.rotation.x = -Math.PI / 2; return f; };
  const shapes = () => [new THREE.TorusKnotGeometry(.55, .2, 128, 20), new THREE.SphereGeometry(.8, 48, 32), new THREE.BoxGeometry(1.2, 1.2, 1.2), new THREE.CylinderGeometry(.6, .6, 1.4, 48), new THREE.TorusGeometry(.6, .25, 24, 64)];
  const sun = (color, power, r) => { const d = new THREE.DirectionalLight(color, power); d.position.set(4, 8, 3).multiplyScalar(r / 6); d.castShadow = true; const c = d.shadow.camera; c.left = c.bottom = -r; c.right = c.top = r; c.near = .5; c.far = r * 4; d.shadow.mapSize.set(1024, 1024); d.shadow.normalBias = .03; scene.add(d); return d; };
  return { scene, camera, mesh, floor, shapes, sun };
}
export const scenes = {
  gallery: { label: 'Gallery: 40 objects, 9 lights, moving camera', make() {
    const s = base(0x10141c), r = rng(3), g = s.shapes(), objs = [], pts = []; s.floor(40, 10);
    for (let i = 0; i < 40; i++) { const o = s.mesh(g[i % 5], std({ color: new THREE.Color().setHSL(r(), .65, .55), roughness: .2 + r() * .6, metalness: r() < .35 ? 1 : 0 }), (i % 8 - 3.5) * 2.4, 1, ((i / 8 | 0) - 2) * 2.6); objs.push(o); }
    for (let i = 0; i < 8; i++) { const l = new THREE.PointLight(new THREE.Color().setHSL(i / 8, .7, .6), 30, 14); s.scene.add(l); pts.push(l); }
    s.sun(0xffffff, 1.6, 13); s.scene.add(new THREE.HemisphereLight(0x8899bb, 0x332a22, .8));
    return { ...s, update(t) { objs.forEach((o, i) => o.rotation.set(t * .5 + i, t * .7, 0)); pts.forEach((l, i) => l.position.set(Math.cos(t * .4 + i * .785) * 7, 3, Math.sin(t * .4 + i * .785) * 6)); s.camera.position.set(Math.sin(t * .25) * 13, 5.5, Math.cos(t * .25) * 13); s.camera.lookAt(0, .5, 0); } };
  } },
  simple: { label: 'Simple: 12 objects, 1 light, moving camera', make() {
    const s = base(0xbfd1e5), g = s.shapes(), objs = []; s.floor(24, 6);
    for (let i = 0; i < 12; i++) objs.push(s.mesh(g[i % 5], std({ color: new THREE.Color().setHSL(i / 12, .6, .5), roughness: .5 }), (i % 4 - 1.5) * 2.6, 1, ((i / 4 | 0) - 1) * 2.6));
    s.sun(0xffffff, 2.5, 8); s.scene.add(new THREE.AmbientLight(0xffffff, .9));
    return { ...s, update(t) { objs.forEach((o, i) => { o.rotation.y = t + i; }); s.camera.position.set(Math.sin(t * .3) * 10, 4.5, Math.cos(t * .3) * 10); s.camera.lookAt(0, .5, 0); } };
  } },
  product: { label: 'Product viewer: still camera, one moving object, 9 lights', make() {
    const x = scenes.gallery.make(), knot = x.mesh(new THREE.TorusKnotGeometry(.9, .3, 200, 32), std({ color: 0xffb84d, metalness: 1, roughness: .3 }), 0, 3.4, 3); x.update(1);
    return { ...x, update(t) { knot.rotation.set(t, t * 1.3, 0); } };
  } },
  hidden: { label: 'Hidden motion: 20 spinning objects behind a wall', make() {
    const s = base(0xcad3dd), g = s.shapes(), objs = []; s.floor(24, 6); s.mesh(new THREE.BoxGeometry(9, 4, .3), std({ color: 0xc9b79c, roughness: .8 }), 0, 2, 2).castShadow = false;
    for (let i = 0; i < 20; i++) objs.push(s.mesh(g[i % 5], std({ color: new THREE.Color().setHSL(i / 20, .6, .5), roughness: .5 }), (i % 5 - 2) * 1.5, 1, -((i / 5 | 0)) * 1.4));
    const ball = s.mesh(g[0], std({ color: 0xd2552f, roughness: .4 }), 2.5, 1, 4); s.sun(0xffffff, 2.5, 8); s.scene.add(new THREE.AmbientLight(0xffffff, .9));
    return { ...s, update(t) { objs.forEach((o, i) => { o.rotation.set(t + i, t * 1.4, 0); }); ball.rotation.y = t; s.camera.position.set(0, 2, 11); s.camera.lookAt(0, 1.4, 0); } };
  } },
  glass: { label: 'Glass: 14 see-through objects, moving camera', make() {
    const s = base(0xdfe6ee), g = s.shapes(), objs = []; s.floor(24, 6);
    for (let i = 0; i < 14; i++) objs.push(s.mesh(g[i % 5], std({ color: new THREE.Color().setHSL(i / 14, .7, .5), roughness: .25, transparent: i % 3 !== 0, opacity: .45, side: i % 2 ? THREE.DoubleSide : THREE.FrontSide }), (i % 5 - 2) * 2.2, 1, ((i / 5 | 0) - 1) * 2.4));
    s.sun(0xffffff, 2.5, 8); s.scene.add(new THREE.AmbientLight(0xffffff, .9));
    return { ...s, update(t) { objs.forEach((o, i) => { o.rotation.y = t + i; }); s.camera.position.set(Math.sin(t * .3) * 10, 4, Math.cos(t * .3) * 10); s.camera.lookAt(0, .8, 0); } };
  } },
  dense: { label: 'Dense: 300 objects, about 700k triangles, 1 light', make() {
    const s = base(0x182028), r = rng(9), g = [new THREE.TorusKnotGeometry(.5, .17, 128, 12), new THREE.SphereGeometry(.7, 48, 24)], objs = []; s.floor(60, 15);
    for (let i = 0; i < 300; i++) objs.push(s.mesh(g[i % 2], std({ color: new THREE.Color().setHSL(r(), .5, .55), roughness: .45 }), (i % 20 - 9.5) * 1.7, .8, ((i / 20 | 0) - 7) * 1.7));
    s.sun(0xffffff, 2.5, 22); s.scene.add(new THREE.AmbientLight(0xffffff, .7));
    return { ...s, update(t) { objs.forEach((o, i) => { o.rotation.y = t + i; }); s.camera.position.set(Math.sin(t * .2) * 20, 9, Math.cos(t * .2) * 20); s.camera.lookAt(0, 0, 0); } };
  } },
  bottle: { label: 'Real model: water bottle and radio (glTF), studio light', async make() {
    const s = base(0), [a, b, e] = await Promise.all([gltf('WaterBottle'), gltf('BoomBox'), hdr('studio')]); s.scene.background = s.scene.environment = e;
    const put = (m, size, x) => { const o = m.scene.clone(), box = new THREE.Box3().setFromObject(o), g = new THREE.Group(), k = size / box.getSize(new THREE.Vector3()).y; o.scale.multiplyScalar(k); o.position.set(0, -box.min.y * k, 0); g.add(o); g.position.x = x; s.scene.add(g); g.traverse(o => { o.castShadow = o.receiveShadow = true; }); return g; };
    const A = put(a, 2.6, -1.5), B = put(b, 2, 1.4), f = s.mesh(new THREE.CylinderGeometry(4, 4, .2, 96), std({ color: 0xb8b2a8, roughness: .35 }), 0, -.1, 0); f.castShadow = false; s.sun(0xffffff, 1.5, 5);
    return { ...s, toneMapping: THREE.ACESFilmicToneMapping, update(t) { A.rotation.y = t * .6; B.rotation.y = -t * .5; s.camera.position.set(Math.sin(t * .2) * 6, 2.6, Math.cos(t * .2) * 6); s.camera.lookAt(0, 1.1, 0); } };
  } },
  fox: { label: 'Animated character: foxes (glTF), studio light', async make() {
    const s = base(0x9fb4c8), [a, e] = await Promise.all([gltf('Fox'), hdr('studio')]), { clone } = await import('three/addons/utils/SkeletonUtils.js'); s.scene.environment = e; s.floor(24, 6);
    const mix = []; for (let i = 0; i < 5; i++) { const o = clone(a.scene); o.scale.setScalar(.022); o.position.set((i - 2) * 1.7, 0, (i % 2) * 1.6); o.traverse(q => { q.castShadow = q.receiveShadow = true; }); s.scene.add(o); const m = new THREE.AnimationMixer(o); m.clipAction(a.animations[i % 3]).play(); mix.push(m); }
    s.sun(0xffffff, 2, 8);
    return { ...s, toneMapping: THREE.ACESFilmicToneMapping, update(t) { mix.forEach((m, i) => m.setTime(t + i * .3)); s.camera.position.set(4, 3, 8); s.camera.lookAt(0, .8, 0); } };
  } },
  leaves: { label: 'Cut-outs: 400 instanced leaves with holes', make() {
    const s = base(0xcfe0ea), r = rng(5), n = 128, d = new Uint8Array(n * n * 4);
    for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) { const u = x / n * 2 - 1, v = y / n * 2 - 1, w = .75 * (1 - v * v) * (.8 + .2 * Math.cos(v * 40)), a = Math.abs(u) < w && Math.hypot(Math.abs(u) - .3, v - .1) > .12; d.set([60 + 40 * (1 - Math.abs(u)), 120 + 60 * (1 - Math.abs(u)), 40, a ? 255 : 0], (y * n + x) * 4); }
    const t = new THREE.DataTexture(d, n, n); t.colorSpace = THREE.SRGBColorSpace; t.magFilter = THREE.LinearFilter; t.minFilter = THREE.LinearMipmapLinearFilter; t.generateMipmaps = true; t.needsUpdate = true; s.floor(24, 6);
    const m = new THREE.InstancedMesh(new THREE.PlaneGeometry(.9, 1.3), std({ map: t, alphaTest: .5, side: THREE.DoubleSide, roughness: .6 }), 400), o = new THREE.Object3D(); m.castShadow = m.receiveShadow = true; s.scene.add(m);
    for (let i = 0; i < 400; i++) { const a = r() * 6.28, q = 2.6 * Math.sqrt(r()); o.position.set(Math.cos(a) * q, 1 + r() * 3.2, Math.sin(a) * q); o.rotation.set(r() * 6, r() * 6, r() * 6); o.updateMatrix(); m.setMatrixAt(i, o.matrix); m.setColorAt(i, new THREE.Color().setHSL(.08 + r() * .25, .8, .6)); }
    s.sun(0xffffff, 2.5, 7); s.scene.add(new THREE.AmbientLight(0xffffff, .9));
    return { ...s, update(t) { s.camera.position.set(Math.sin(t * .3) * 8, 3.5, Math.cos(t * .3) * 8); s.camera.lookAt(0, 1.8, 0); } };
  } },
  stage: { label: 'Stage: 4 spot lights with shadows', make() {
    const s = base(0x05060a), g = s.shapes(), objs = [], spots = []; s.floor(30, 8); s.mesh(new THREE.BoxGeometry(16, 7, .3), std({ color: 0x8a8f9c, roughness: .8 }), 0, 3.5, -5);
    for (let i = 0; i < 10; i++) objs.push(s.mesh(g[i % 5], std({ color: new THREE.Color().setHSL(i / 10, .45, .6), roughness: .35, metalness: i % 4 === 3 ? 1 : 0 }), (i % 5 - 2) * 2.3, 1, (i / 5 | 0) * 2.4 - 1.8));
    const fence = new THREE.DataTexture(new Uint8Array(64 * 64 * 4).map((_, i) => (i & 3) < 3 ? 190 : ((i >> 2) & 15) < 5 || (i >> 8) % 16 < 5 ? 255 : 0), 64, 64); fence.colorSpace = THREE.SRGBColorSpace; fence.magFilter = THREE.LinearFilter; fence.minFilter = THREE.LinearMipmapLinearFilter; fence.generateMipmaps = fence.needsUpdate = true;
    s.mesh(new THREE.PlaneGeometry(4, 4), std({ map: fence, alphaTest: .5, side: THREE.DoubleSide }), 4.5, 2, 2.6);
    [[0xffd9a8, 260, .42, 0, 0, 1024], [0x7fb0ff, 220, .5, .4, 0, 1024], [0xff7f9f, 200, .36, 1, 26, 512], [0xffffff, 120, .6, .2, 0, 512]].forEach(([c, power, angle, penumbra, distance, size], i) => {
      const l = new THREE.SpotLight(c, power, distance, angle, penumbra); l.castShadow = true; l.shadow.mapSize.set(size, size); l.shadow.bias = -.0005; l.shadow.normalBias = .02; l.position.set((i - 1.5) * 4, 7.5, 6 - i); l.target.position.set((1.5 - i) * 1.5, 0, 0); s.scene.add(l, l.target); spots.push(l); });
    s.scene.add(new THREE.AmbientLight(0xffffff, .15));
    return { ...s, update(t) { objs.forEach((o, i) => { if (i % 2) o.rotation.y = t + i; }); spots[1].target.position.x = Math.sin(t * .7) * 4; s.camera.position.set(Math.sin(t * .15) * 9, 5, 11); s.camera.lookAt(0, 1.2, 0); } };
  } },
  room: { label: 'Room: a swinging lamp and a torch', make() {
    const s = base(0x000000), g = s.shapes(), wall = std({ color: 0xc8b89c, roughness: .9, side: THREE.DoubleSide }), r = s.mesh(new THREE.BoxGeometry(10, 5, 8), wall, 0, 2.5, 0); r.material.side = THREE.BackSide; r.material.shadowSide = THREE.DoubleSide;
    for (let i = 0; i < 5; i++) s.mesh(g[i], std({ color: new THREE.Color().setHSL(i / 5, .5, .6), roughness: .4 }), i * 1.7 - 3.4, .9, i % 2 * 1.6 - 1.5);
    const leaf = new THREE.DataTexture(new Uint8Array(32 * 32 * 4).map((_, i) => (i & 3) < 3 ? 160 : Math.hypot(((i >> 2) & 31) - 16, (i >> 7) - 16) < 11 ? 0 : 255), 32, 32); leaf.colorSpace = THREE.SRGBColorSpace; leaf.wrapS = leaf.wrapT = THREE.RepeatWrapping; leaf.repeat.set(12, 5); leaf.magFilter = THREE.LinearFilter; leaf.minFilter = THREE.LinearMipmapLinearFilter; leaf.generateMipmaps = leaf.needsUpdate = true;
    s.mesh(new THREE.PlaneGeometry(9.8, 4), std({ map: leaf, alphaTest: .5, side: THREE.DoubleSide }), 0, 2, -1.2);
    const lamp = new THREE.SpotLight(0xffe0b0, 25, 0, 1.25, .3, 1), torch = new THREE.SpotLight(0xa8c8ff, 40, 12, .35, 0, 1.4);
    for (const l of [lamp, torch]) { l.castShadow = true; l.shadow.bias = -.001; l.shadow.normalBias = .03; l.shadow.mapSize.set(1024, 1024); s.scene.add(l, l.target); }
    torch.position.set(-3, 2, 3.8); torch.target.position.set(2, 1, -3); s.scene.add(new THREE.AmbientLight(0xffffff, .2));
    return { ...s, update(t) { const a = Math.sin(t * 1.5) * .5; lamp.position.set(Math.sin(a) * 1.5, 4.8 - Math.cos(a), 0); lamp.target.position.set(Math.sin(a) * 4, 0, -.4); s.camera.position.set(3.5, 2.6, 3.6); s.camera.lookAt(-.5, 1.6, -1); } };
  } },
  lantern: { label: 'Lantern: a point light among pillars, and a lamp', make() {
    const s = base(0x020306), g = s.shapes(), objs = []; s.floor(26, 7); const w = std({ color: 0x9aa0ad, roughness: .85 }); s.mesh(new THREE.BoxGeometry(18, 7, .3), w, 0, 3.5, -7); s.mesh(new THREE.BoxGeometry(.3, 7, 14), w, -9, 3.5, 0);
    for (let i = 0; i < 8; i++) s.mesh(new THREE.CylinderGeometry(.3, .35, 5, 24), std({ color: 0xc9a27a, roughness: .7 }), Math.cos(i * .785 + .3) * 4.6, 2.5, Math.sin(i * .785 + .3) * 4.6);
    for (let i = 0; i < 6; i++) objs.push(s.mesh(g[i % 5], std({ color: new THREE.Color().setHSL(i / 6, .5, .6), roughness: .4 }), Math.cos(i * 1.047) * 2.6, .9, Math.sin(i * 1.047) * 2.6));
    const grid = new THREE.DataTexture(new Uint8Array(64 * 64 * 4).map((_, i) => (i & 3) < 3 ? 120 : ((i >> 2) & 15) < 4 || (i >> 8) % 16 < 4 ? 255 : 0), 64, 64); grid.colorSpace = THREE.SRGBColorSpace; grid.magFilter = THREE.LinearFilter; grid.minFilter = THREE.LinearMipmapLinearFilter; grid.generateMipmaps = grid.needsUpdate = true;
    const cage = s.mesh(new THREE.BoxGeometry(1.3, 1.3, 1.3), std({ map: grid, alphaTest: .5, side: THREE.DoubleSide }), 0, 3, 0);
    const a = new THREE.PointLight(0xffc98a, 60), b = new THREE.PointLight(0x86b4ff, 40, 16); b.shadow.mapSize.set(1024, 1024); b.position.set(6, 5, 5);
    for (const l of [a, b]) { l.castShadow = true; l.shadow.camera.near = .2; l.shadow.bias = -.002; l.shadow.normalBias = .03; s.scene.add(l); } s.scene.add(new THREE.AmbientLight(0xffffff, .12));
    return { ...s, update(t) { objs.forEach((o, i) => { if (i % 2) o.rotation.y = t + i; }); cage.rotation.y = t * .5; a.position.set(.1, 3 + Math.sin(t) * .1, 0); s.camera.position.set(Math.sin(t * .15) * 5 + 3, 5.5, 11); s.camera.lookAt(-.5, 1.4, 0); } };
  } },
};
