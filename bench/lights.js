// Shadow lights that come, go, move and change size while running: every frame must equal one drawn from scratch. node bench/lights.js
import p from './browser.js'; import { serve } from '../server.js';
const s = await serve(8435), b = await p.launch({ executablePath: process.env.CHROME || '/usr/bin/chromium', args: ['--no-first-run', '--disable-gpu'] }), g = await b.newPage(); g.on('pageerror', e => console.log('ERR', e.message)); g.on('console', m => m.type() === 'warn' && console.log(m.text()));
await g.goto('http://localhost:8435/bench.html'); await g.waitForFunction('window.ready');
console.log(await g.evaluate(async () => {
  const THREE = await import('three'), { PaoRenderer } = await import('/lib/paorender.js'), { scenes } = await import('./scenes.js'), a = await PaoRenderer.create({ threads: 4 }), sc = await scenes.stage.make(), out = {}; a.setSize(800, 450, false); a.targetMs = 0; sc.update(5); sc.camera.aspect = 16 / 9; sc.camera.updateProjectionMatrix();
  const l = sc.scene.children.filter(o => o.isSpotLight), sun = new THREE.DirectionalLight(0xffffff, .6); sun.position.set(3, 9, 5); sun.castShadow = true; Object.assign(sun.shadow.camera, { left: -9, right: 9, top: 9, bottom: -9 }); sun.shadow.mapSize.set(2048, 2048); sun.shadow.normalBias = .03;
  const bulb = new THREE.PointLight(0xffc98a, 60); bulb.position.set(.3, 2.6, 1); bulb.castShadow = true; bulb.shadow.camera.near = .2; bulb.shadow.normalBias = .03; const flyer = new THREE.Mesh(new THREE.TorusKnotGeometry(.3, .1, 64, 12), new THREE.MeshStandardMaterial()); flyer.castShadow = flyer.receiveShadow = true; let fly = false;
  const steps = { start() {}, 'one light stops casting': () => l[1].castShadow = false, 'and casts again': () => l[1].castShadow = true, 'one light moves': () => l[2].position.x += .4, 'one map grows': () => { l[3].shadow.mapSize.set(2048, 2048); l[3].shadow.map?.dispose(); }, 'one light hidden': () => l[0].visible = false, 'sun joins': () => sc.scene.add(sun), 'fifth caster': () => l[0].visible = true, 'narrower cone': () => { l[1].angle = .3; }, 'no shadows': () => l.concat(sun).forEach(x => x.castShadow = false), 'one shadow': () => sun.castShadow = true, 'point light': () => sc.scene.add(bulb), 'object circles it': () => { sc.scene.add(flyer); fly = true; }, 'bigger map, softer': () => { bulb.shadow.mapSize.set(1024, 1024); bulb.shadow.radius = 4; }, 'point light alone': () => { sun.castShadow = false; }, 'small map': () => bulb.shadow.mapSize.set(128, 128), 'with spots': () => l.forEach(x => x.castShadow = true), 'it moves': () => { bulb.position.x += .5; } };
  for (const [name, f] of Object.entries(steps)) {
    f(); let worst = 0;
    for (let i = 0; i < (fly ? 14 : 4); i++) {
      sc.update(5); flyer.position.set(bulb.position.x + Math.cos(i * .23) * 1.1, bulb.position.y + Math.sin(i * .37) * 1.1, bulb.position.z + Math.sin(i * .23) * 1.1); sc.scene.children.filter(o => o.isMesh)[3].rotation.y = i * .3; await a.render(sc.scene, sc.camera);
      const c = await PaoRenderer.create({ threads: 2 }); c.setSize(800, 450, false); c.targetMs = 0; await c.render(sc.scene, sc.camera);
      const A = a.ctx.getImageData(0, 0, 800, 450).data, C = c.ctx.getImageData(0, 0, 800, 450).data; let d = 0; for (let k = 0; k < A.length; k++) if (A[k] !== C[k]) d++; worst = Math.max(worst, d); c.dispose();
    }
    out[name] = worst;
  }
  return out;
})); await b.close(); s.close();
