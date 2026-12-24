# PaoRender

A CPU renderer for ordinary three.js apps, for people without a usable GPU. No WebGL or WebGPU needed. Early prototype.

## Use it in a three.js app
Change the line that creates the renderer:

```js
import { createRenderer } from 'paorender';

// before: const renderer = new THREE.WebGLRenderer({ canvas });
const renderer = await createRenderer({ canvas });   // GPU if there is one, otherwise the CPU
```

The rest stays the same: `setSize`, `setPixelRatio`, `setAnimationLoop`, `shadowMap`, `toneMapping`, `render(scene, camera)`. Use `createRenderer({ canvas, force: 'cpu' })` to try the CPU version on a PC with a GPU. See `web/app.html` for a complete example.

Your site must send these two headers, because the renderer shares memory between threads:

    Cross-Origin-Opener-Policy: same-origin
    Cross-Origin-Embedder-Policy: require-corp

Differences to know about: shadows are on by default, `render()` returns a promise and skips a frame if the previous one is still being drawn, and `maxPixelRatio` is 1.

## Develop

    npm install
    npm start          # http://localhost:8420
    npm test           # drop-in app + pixel-exact reuse (needs Chromium; CHROME=/path overrides)
    npm run bench      # speed and match against WebGL
    npm run build      # rebuild lib/core.wasm from src/core.c (needs clang and python3)

## How it saves work
Like an eye, it spends effort where the picture changes.

1. **Nothing changed:** the frame is skipped entirely.
2. **Something moved, camera still:** only the 8x8 pixel blocks that see the change are redrawn, including blocks where a moving shadow falls. This is lossless: `node bench/exact.js` checks it bit for bit against full redraws.
3. **Camera moving:** every pixel changes, so everything is redrawn. `renderer.focus` (experimental, off by default) lights the background more coarsely than moving objects, but showed no speedup in the test scenes.
4. **Always:** hidden surfaces are never lit; smooth areas are lit from 4 points per 8x8 or 4x4 block (`renderer.threshold`); antialiasing runs only on outline pixels.

`renderer.targetMs = 20` also lowers the resolution while the camera moves if frames take longer than that, and returns to full resolution at rest. Camera drift under `renderer.stillness` (0.05 px) counts as standing still.

## Supported
- Meshes, `InstancedMesh`, `SkinnedMesh` (animated characters), models from `GLTFLoader`
- `MeshStandardMaterial`: color, map, normal, roughness, metalness, AO and emissive maps, opacity, alphaTest, flat shading, both sides. `MeshBasicMaterial`, `MeshLambertMaterial`
- `scene.environment` and `scene.background` from equirectangular images (e.g. `RGBELoader`), solid backgrounds
- Directional, point, ambient and hemisphere lights; shadows from one directional light (PCFShadowMap)
- 4x antialiasing; tone mapping: Linear, Reinhard, ACES, Neutral

## Not yet
Custom shaders, spot lights, shadows from other or several lights, morph targets, glass refraction, clearcoat, per-map texture transforms, compressed glTF (Draco, KTX2 need their loaders and are untested), post-processing. Unsupported features log a warning.

## Pages
`/` test scenes with overlays, `/viewer.html` open any .glb file, `/app.html` ordinary three.js app (`?force=cpu` or `?force=gpu`).

## Checks
`node bench/run.js` speed and match against WebGL, `node bench/usage.js` CPU usage, `node bench/exact.js` reuse correctness, `node bench/auto.js` automatic resolution, `node bench/viewer.js` viewer page.

## Test assets
WaterBottle and BoomBox (Microsoft, CC0) and Fox (PixelMannen CC0, rigging tomkranis and conversion @AsoboStudio and @scurest CC-BY 4.0) from the Khronos glTF Sample Assets. studio.hdr: "studio_small_09" from Poly Haven (CC0).

## License
MIT, see LICENSE. The test assets above keep their own licenses.
