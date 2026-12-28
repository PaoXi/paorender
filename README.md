# PaoRender

A CPU renderer for ordinary three.js apps, for people without a usable GPU. No WebGL or WebGPU needed. Early prototype.

**[Try the live demo](https://paoxi.github.io/paorender/)**

## Use it in a three.js app
PaoRender is not on npm yet. Copy it into your project and install it from there:

    git clone https://github.com/PaoXi/paorender
    npm install ./paorender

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

On hosts where you cannot set headers, such as GitHub Pages, copy `lib/isolate.js` next to your page and load it first:

```html
<script src="isolate.js"></script>
```

It adds the headers in the browser with a service worker, and reloads the page once on the first visit. It needs HTTPS (or localhost) and does not work where service workers are blocked, as in some private windows.

Differences to know about: shadows are on by default, `render()` returns a promise and skips a frame if the previous one is still being drawn, and `maxPixelRatio` is 1.

## Develop

    npm install
    npm start          # http://localhost:8420
    npm run demo       # builds the demo page into dist/, ready for any static host
    npm test           # drop-in app + pixel-exact reuse (needs Chromium; CHROME=/path overrides; BROWSER=firefox uses Firefox)
    npm run bench      # speed and match against WebGL
    npm run build      # rebuild lib/core.wasm from src/core.c (needs clang and python3)

## For browser developers
PaoRender is a library for web pages, not a WebGL implementation, so it cannot be dropped into a browser as it is: it reads the three.js scene, while a browser sees only WebGL calls. These parts may still be useful in a software renderer, and the MIT license lets you reuse them:

- the rasteriser and lighting in `src/core.c`: plain C with 128-bit WebAssembly SIMD
- the ways of skipping work in the next section, such as not lighting hidden surfaces, not drawing unchanged frames and testing cut-outs by blocks
- the measurements in "Tried and dropped", to save you from trying the same

## How it saves work
Like an eye, it spends effort where the picture changes.

1. **Nothing changed:** the frame is skipped entirely.
2. **Something moved, camera still:** three filters, each on what the one before let through.
   - 8x8 blocks that no moved triangle touches, and that no changed shadow falls on, are skipped.
   - In the rest, hidden surfaces are removed first. Only pixels that now see a different triangle are lit, so motion behind a wall is never lit.
   - A changed shadow map wakes a pixel only if the depths that changed there include the pixel's own. A shadow that stays a shadow wakes nothing.

   Triangles of things that did not move are kept too. The result matches full redraws bit for bit in `node bench/exact.js` (9 scenes, 80 frames each). Changes are found by comparing 32 and 64 bit hashes, so a missed change is possible in theory, but very unlikely.
3. **Camera moving:** every pixel changes, so everything is redrawn. `renderer.focus` (experimental, off by default) lights the background more coarsely than moving objects, but showed no speedup in the test scenes.
4. **CPU cores:** only as many workers wake as needed to finish a frame in `renderer.budget` ms (14; 0 = always all).
5. **Always:** hidden surfaces are never lit; smooth areas are lit from 4 points per 8x8 or 4x4 block (`renderer.threshold`); antialiasing runs only on outline pixels.
6. **Cut-outs (`alphaTest`, e.g. leaves):** each texture stores the lowest and highest opacity of every 4x4 texels, so whole blocks are known to be solid or hole without testing pixels, and solid ones hide what is behind them. This cut the CPU time of the `leaves` scene by 28% with the camera moving.
7. **Detail levels:** in scenes with 150,000 triangles or more (`renderer.lodMinTriangles`), simplified copies of the meshes are made in a background worker. While the camera moves, each object uses the coarsest copy whose estimated error is under half a drawn pixel (`renderer.lodPixels`; 0 = off). Shadows may use copies within a quarter of a shadow-map texel (`renderer.lodShadow`), also at rest. At rest the objects themselves always have full detail. Simplification follows quadric error metrics (Garland & Heckbert 1997); the idea of detail levels is not new.

**Automatic resolution:** if frames take longer than `renderer.targetMs` (33, about 30 fps; 0 = off) while the camera, objects or lights move, fewer pixels are drawn (`renderer.minScale`, .4 of the width and height at least); once everything rests the picture is always full resolution. The shadow map is kept when the resolution changes, so a change costs no slow frame of its own. This changes the canvas's own `width` and `height`, not its size on the page. Simulated weak PC, 2 threads (`node bench/weak.js`):

| Scene | Fixed resolution | Automatic | Resolution while moving |
|---|---|---|---|
| `bottle` | 45 ms | 30 ms | 73% |
| `glass` | 57 ms | 27 ms | 57% |
| `gallery` | 60 ms | 28 ms | 47% |
| `leaves` | 83 ms | 29 ms | 45% |
| `dense` (700,000 triangles) | 99 ms | 37 ms | 40% (the lowest allowed) |

With the camera still and only objects or lights moving, changes of resolution are easier to see. So the size changes in few steps, only after several slow frames; time that does not depend on the size (geometry, shadow maps) is measured separately; and a reduction that did not help is undone. Same PC with other apps running (`node bench/busy.js`): `stage` 84 -> 30 ms, `room` 126 -> 46 ms, `lantern` 170 -> 71 ms, `dense` to 60 ms. The last three are at the lowest resolution and mostly limited by geometry and shadow maps.

**Enlarging:** frames of half the resolution or less are doubled in size with learned weights instead of being stretched by the browser (`renderer.upscale`), and textures are drawn as sharp as at full resolution (`renderer.detail`). Each new pixel is a weighted sum of 4x4 small ones; which of 72 sets of weights is used depends on the direction, straightness and strength of the edge there. Areas without contrast are only interpolated, and with a still camera only 32x32 areas that changed are enlarged again. The weights are 9 KB.

At half resolution, on scenes left out of the training, the match with the full picture rises from 31.4 to 33.7 dB on average (SSIM 0.927 to 0.961), and moving pictures flicker less in most scenes. It adds 2-5 ms per frame on 2 threads, about what drawing at 59% resolution and stretching would cost; against that, it matches the full picture better in 4 of 7 scenes (three of those were in the training) and about equally in `bottle`, `room` and `dense` (`node bench/enlarge.js`). Most test scenes share one floor texture, so scenes with other textures may gain less: `bottle` and `room` gain 1.3-1.4 dB.

The method is known: [RAISR](https://arxiv.org/abs/1606.01299) (Romano et al., 2016), which [Intel's video library](https://github.com/OpenVisualCloud/Video-Super-Resolution-Library) runs on server CPUs, and sharper textures are standard advice for GPU upscalers. We found no other CPU renderer in the browser that does it. To train again: `tools/upscale/export.mjs`, then `tools/upscale/train.py`.

**Start-up:** textures and environment light are prepared by all workers together, so the page stays responsive during that part. Reading image pixels still happens on the page's own thread. First frame on the simulated weak PC (`node bench/start.js`): `bottle` 0.49 s, `fox` 0.26 s, `gallery` 0.16 s, `leaves` 0.20 s, `dense` 0.30 s.

**Browsers:** tested in Chromium and in Firefox 162, both on Linux. All 9 scenes come out byte for byte the same in both, at similar speed (`node bench/browsers.js`). Safari is untested.

Camera drift under `renderer.stillness` (0.05 px) counts as standing still.

How much is redrawn, 1280x720, still camera (`node bench/attention.js`):

| Scene | Really changes | Before | Now |
|---|---|---|---|
| `product`: one object turning, 9 lights | 3.3% | 6.2% | 5.0% |
| `hidden`: 20 objects turning behind a wall, one in front | 1.7% | 11.3% | 4.6% |
| `fox`: 5 animated characters | 4.1% | 10.2% | 8.7% |
| `bottle`: 2 turning models | 7.8% | 13.0% | 11.9% |
| `glass`: 14 turning objects, most see-through | 7.3% | 19.3% | 17.8% |
| `simple`: 12 turning objects | 5.8% | 21.4% | 18.8% |
| `dense`: 300 turning objects | 26.7% | 60.2% | 56.2% |
| `gallery`: 40 turning objects, 8 moving lights | 46.9% | 71.1% | 70.4% |

"Before" is the first version, which redrew every 8x8 block touched by a change.

What is left over the minimum is mostly surfaces that turn but look the same, such as a spinning ball: that can only be known after lighting them.

## Tried and dropped
- **Carrying colours along while the camera moves** (reprojecting the last frame, with some blocks lit again to check the guesses). Up to a third of the pixels needed no light, but finding a pixel in the last frame costs about as much as drawing it, because smooth areas are already lit from 4 points per block. Even when every guess was trusted, CPU use was between 9% worse and 3% better, and the picture was visibly worse.
- **Coarser lighting while the camera moves** (one light sample per 2x2 pixels, textures still per pixel). Unchecked it saved 5-20%, but showed dashed edges and blocky reflections. With checks that removed those, at most about 6% was left. Drawing at 90% resolution usually saves more.
- **Testing a pixel's 17 shadow samples exactly** before lighting it again: slower than lighting it.
- **Redrawing the shadow map by 8x8 blocks:** the bookkeeping cost as much as it saved.

- **Tuning the enlargement weights with an SSIM loss** after the least squares solution: 0.001 better, not worth a second step.
- **Small neural networks for enlarging:** far more arithmetic per pixel than the budget allows, and the one that trained properly was no better than the 72 filters.

## Related work
Skipping unchanged tiles by hashing their input is known from GPU hardware research: [Rendering Elimination](https://arxiv.org/abs/1807.09449) (Anglada et al., 2018). [@tinypoly/cpu-renderer](https://github.com/tinypoly/cpu-renderer) also renders three.js scenes on the CPU, progressively. We found no other three.js renderer that combines a WebAssembly SIMD rasteriser with redrawing only changed pixels, but the search was not exhaustive.

## Supported
- Meshes, `InstancedMesh`, `SkinnedMesh` (animated characters), models from `GLTFLoader`
- `MeshStandardMaterial`: color, map, normal, roughness, metalness, AO and emissive maps, opacity, alphaTest, flat shading, both sides. `MeshBasicMaterial`, `MeshLambertMaterial`
- `scene.environment` and `scene.background` from equirectangular images (e.g. `RGBELoader`), solid backgrounds
- Directional, spot, point, ambient and hemisphere lights; shadows from up to four of the directional, spot and point lights (PCFShadowMap; maps up to 2048, point lights up to 1024 per face). A light that moves only wakes the objects it reaches
- 4x antialiasing; tone mapping: Linear, Reinhard, ACES, Neutral

## three.js versions
r152 and newer; tested up to r188. three.js changed how it draws light, soft shadows and reflections in r181, r182, r186, r187 and r188, so PaoRender looks at `THREE.REVISION` and draws the way that version's `WebGLRenderer` does. Match against WebGL (PSNR in dB, higher is closer; above about 40 is hard to see):

| | simple | gallery | product | glass | fox | bottle | leaves | dense |
|---|---|---|---|---|---|---|---|---|
| r152 | 49.4 | 45.7 | 44.3 | 43.7 | 46.5 | 37.2 | 33.4 | 41.3 |
| r170 | 50.8 | 46.6 | 45.5 | 44.5 | 43.1 | 38.4 | 33.9 | 42.6 |
| r181 | 50.8 | 46.6 | 45.4 | 44.5 | 42.8 | 37.4 | 33.9 | 42.6 |
| r182 | 50.9 | 46.6 | 45.4 | 44.5 | 49.0 | 38.6 | 33.9 | 42.7 |
| r187 | 51.1 | 46.5 | 45.3 | 44.6 | 47.8 | 39.5 | 33.9 | 42.5 |
| r188 | 51.4 | 46.7 | 45.7 | 45.0 | 47.8 | 39.4 | 34.8 | 42.9 |

Three later scenes. Spot lights: stage 42.1 (r152) and 49.0-49.6 (r155 to r188), room 36.5 and 38.5-38.7. Point light shadows: lantern 40.2-40.5 (up to r181) and 44.3-44.4 (r182 to r188).

The newer lighting does more work: r188 costs 6-23% more CPU time than r170 in our scenes. A three.js version newer than r188 is drawn like r188.

## Not yet
Custom shaders, shadows from more than four lights, spot light textures, morph targets, glass refraction, clearcoat, per-map texture transforms, compressed glTF (Draco, KTX2 need their loaders and are untested), post-processing. Unsupported features log a warning.

## Pages
`/` test scenes with overlays, `/viewer.html` open any .glb file, `/app.html` ordinary three.js app (`?force=cpu` or `?force=gpu`).

## Checks
`node bench/run.js` speed and match against WebGL, `node bench/usage.js` CPU usage, `node bench/exact.js` reuse correctness, `node bench/lights.js` the same while shadow lights come, go and change, `node bench/attention.js` share of the screen redrawn, `node bench/ab.js <folder>` CPU time against another build (`MOVE=1` moves the camera; check both), `node bench/auto.js`, `node bench/weak.js` (moving camera) and `node bench/busy.js` (still camera) automatic resolution, `node bench/enlarge.js` the learned enlargement, `node bench/start.js` the first frames, `node bench/pace.js [scene]` every frame's time and resolution, `node bench/settings.js` cost and quality of renderer settings, `node bench/profile.js` CPU time per function (Chromium only), `node bench/browsers.js` Chromium against Firefox, `node bench/viewer.js` viewer page, `node bench/demo.js` the built demo on a host without headers, `node bench/versions.js <folder>` match against WebGL for every three.js version in a folder. `THREE_DIR=<three folder>` runs the pages, the demo build and all checks with another three.js.

## Third-party data
`lib/dfg.js` holds a small reflectance table from three.js (MIT, Copyright 2010-2026 three.js authors).

## Test assets
WaterBottle and BoomBox (Microsoft, CC0) and Fox (PixelMannen CC0, rigging tomkranis and conversion @AsoboStudio and @scurest CC-BY 4.0) from the Khronos glTF Sample Assets. studio.hdr: "studio_small_09" from Poly Haven (CC0).

## License
MIT, see LICENSE. The test assets above keep their own licenses.
