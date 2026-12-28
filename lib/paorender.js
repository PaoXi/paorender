// PaoRenderer: draws a three.js scene on the CPU. Usage:
//   const renderer = await PaoRenderer.create({ canvas });       always the CPU
//   const renderer = await createRenderer({ canvas });           WebGL if there is a real GPU, else the CPU
import * as THREE from 'three';
import { dfg } from './dfg.js'; import upscale from './upscale.js';
const REV = parseInt(THREE.REVISION);                    // three.js draws light, shadows and reflections differently from version to version
const part = (a, i, k) => k ? k > 1 ? k > 2 ? a.getW(i) : a.getZ(i) : a.getY(i) : a.getX(i);
const MAXT = 32, DRAW = 64, TJOB = 256, VJOB = 1024, V0 = 69, V1 = 94, STATS = 119, TRI = 144, VERT = 48, BLOCK = 144, ASSETS = STATS + 5 * MAXT + 7;
const srgb = new Float32Array(256).map((_, i) => { const c = i / 255; return c <= .04045 ? c / 12.92 : ((c + .055) / 1.055) ** 2.4; });
const align = (n, a) => Math.ceil(n / a) * a;
const warned = new Set(), warn = m => { if (!warned.has(m)) { warned.add(m); console.warn('PaoRenderer: ' + m); } };

/** Name of the hardware GPU WebGL would use, or null if there is none (or only slow software emulation). */
export function detectGPU() {
  try {
    const gl = document.createElement('canvas').getContext('webgl2'); if (!gl) return null;
    const e = gl.getExtension('WEBGL_debug_renderer_info'), name = String(gl.getParameter(e ? e.UNMASKED_RENDERER_WEBGL : gl.RENDERER)); gl.getExtension('WEBGL_lose_context')?.loseContext();
    return /swiftshader|llvmpipe|softpipe|software|basic render|\bwarp\b/i.test(name) ? null : name;
  } catch { return null; }
}

/** Drop-in choice for three.js apps. force: 'cpu' or 'gpu' overrides detection. Other options go to the chosen renderer. */
export async function createRenderer({ force, ...options } = {}) {
  if (force === 'gpu' || (force !== 'cpu' && detectGPU())) return new THREE.WebGLRenderer({ antialias: true, ...options });
  return PaoRenderer.create(options);
}

export class PaoRenderer {
  static async create({ canvas = document.createElement('canvas'), threads = navigator.hardwareConcurrency || 4, antialias = true, wasm = "./core.wasm" } = {}) {
    if (!globalThis.crossOriginIsolated) throw new Error('PaoRenderer needs COOP/COEP headers (cross-origin isolation)');
    const r = new PaoRenderer();
    r.domElement = canvas; r.ctx = canvas.getContext('2d', { alpha: false, willReadFrequently: true });
    r.threads = Math.min(MAXT, Math.max(1, threads));
    r.isPaoRenderer = true; r.antialias = antialias; r.pixelRatio = 1; r.outputColorSpace = THREE.SRGBColorSpace; r.clear = new THREE.Color(0, 0, 0);
    r.maxPixelRatio = 1;     // high-density screens multiply the work; raise this for sharper output on fast CPUs
    r.shadowMap = { enabled: true, type: THREE.PCFShadowMap };
    r.toneMapping = THREE.NoToneMapping; r.toneMappingExposure = 1; r.maxTextureSize = 2048;
    r.stillness = .05; r.nearest = 1;   // camera movement below this many pixels counts as standing still
    r.useLegacyLights = REV < 155; if (REV < 152) console.warn('PaoRenderer: needs three.js r152 or newer, colours will be wrong');
    r.targetMs = 33;         // lower the resolution while things move if frames take longer than this; full resolution at rest. 0 = never
    r.minScale = .4;         // never fewer pixels than this share of the width and height
    r.upscale = true;        // enlarge frames of half the resolution or less with learned weights instead of a plain stretch
    r.detail = 1;            // sharper textures at a lower resolution: 1 = as sharp as at full resolution, 0 = off
    r.adaptive = true;       // light smooth areas from a few points
    r.reuse = true;          // redraw only 8x8 blocks whose content, light or shadow changed
    r.focus = 1;             // experimental, while the camera moves: how much coarser lighting may be outside moving objects (1 = off)
    r.lodPixels = .5;        // while the camera moves, use simplified copies of meshes that differ by less than this many pixels. 0 = never
    r.lodShadow = .25;       // the same for shadows, always, in shadow-map texels
    r.lodMinTriangles = 150000;   // scenes with fewer triangles are left alone
    r.lodJobs = 0; r.todo = []; r.drawn = 0; r.steady = { scale: 1, calm: 0, n: 0, fixed: 0, pixels: 0, patience: 30 }; r.settle = 1 / 8;        // share of tiles sharpened per frame once the camera rests
    r.budget = 14;           // ms per frame that is fast enough: only as many workers wake as that takes. 0 = always all
    r.crew = [r.threads, r.threads]; r.pace = [0, 0]; r.held = [0, 0]; r.threshold = .08;  r.debug = false; r.info = {};
    r.geos = new WeakMap(); r.mats = new WeakMap(); r.skins = new WeakMap(); r.envs = new WeakMap(); r.texs = new WeakMap(); r.blocks = {}; r.binScale = 1;
    r.memory = new WebAssembly.Memory({ initial: 2048, maximum: 32768, shared: true });
    const module = await WebAssembly.compileStreaming(fetch(new URL(wasm, import.meta.url)));
    const { exports: x } = await WebAssembly.instantiate(module, { env: { memory: r.memory, now: () => performance.now() } });
    r.exports = x; r.f = x.frame_ptr() >> 2; r.brk = align(x.__heap_base.value, 16); r.views(); r.lut = r.alloc(1024); r.X.set(srgb, r.lut >> 2);
    const table = r.alloc(2048 + 16), half = new Uint16Array(Uint8Array.from(atob(dfg), c => c.charCodeAt(0)).buffer); for (let i = 0; i < 512; i++) r.X[(table >> 2) + i] = THREE.DataUtils.fromHalfFloat(half[i]); r.U.set([REV, table], r.f + ASSETS + 3);
    r.weights = r.alloc(9216); new Uint8Array(r.memory.buffer, r.weights, 9216).set(Uint8Array.from(atob(upscale), c => c.charCodeAt(0)));
    r.workers = await Promise.all(Array.from({ length: r.threads }, (_, tid) => new Promise((ok, no) => {
      const w = new Worker(new URL('./worker.js', import.meta.url)); w.onerror = no;
      w.onmessage = () => { w.onmessage = ({ data }) => { if (!data.error) return r.onDone(); r.dead = new Error('PaoRenderer worker crashed: ' + data.error); r._fail?.(r.dead); }; ok(w); };
      w.postMessage({ module, memory: r.memory, tid, sp: r.alloc(262144) + 262144, seqPtr: r.f << 2 });
    })));
    return r;
  }
  views() { const b = this.memory.buffer; this.U = new Uint32Array(b); this.I = new Int32Array(b); this.X = new Float32Array(b); this.H = new Uint16Array(b); }
  alloc(bytes) {
    const p = this.brk; this.brk = align(p + bytes, 16);
    const need = this.brk - this.memory.buffer.byteLength;
    if (need > 0) { this.memory.grow(Math.ceil(need / 65536)); this.views(); }
    return p;
  }
  block(name, bytes) {                                  // per-frame arrays that only ever grow
    const b = this.blocks[name]; if (b && b.size >= bytes) return b.p;
    const size = b ? Math.max(bytes, b.size * 2) : bytes; return (this.blocks[name] = { p: this.alloc(size), size }).p;
  }
  // ---- the parts of WebGLRenderer's interface that ordinary apps use ----
  setPixelRatio(k) { this.pixelRatio = k; if (this.cssW) this.setSize(this.cssW, this.cssH, false); }
  getPixelRatio() { return this.pixelRatio; }
  getSize(v) { return v.set(this.cssW, this.cssH); }
  setClearColor(c) { this.clear.set(c); }
  setAnimationLoop(fn) {
    cancelAnimationFrame(this.raf); if (!fn) return;
    const step = t => { this.raf = requestAnimationFrame(step); if (!this._ok) fn(t); }; this.raf = requestAnimationFrame(step);   // waits while a frame is still being drawn
  }
  setSize(w, h, updateStyle = true) {
    this.cssW = w; this.cssH = h; if (updateStyle) { this.domElement.style.width = w + 'px'; this.domElement.style.height = h + 'px'; }
    const k = Math.min(this.pixelRatio, this.maxPixelRatio); this.fullW = Math.max(1, Math.floor(w * k)); this.fullH = Math.max(1, Math.floor(h * k)); this.scale = this.scale ?? 1; this._resize(1);
  }
  /** The resolution at which frames like the last few, with the camera still, would take `part` of the target. */
  _fit(scale, part) {
    const { fixed, pixels } = this.steady, room = Math.max(this.targetMs * part - fixed, fixed * .5);   // geometry and shadows cost the same at any size: do not blur the picture for a gain nobody sees
    const k = scale * Math.sqrt(room / Math.max(pixels, .01)); return Math.max(this.minScale, [1, .84375, .71875, .59375, .5].find(x => x <= k * 1.04 && !(this.upscale && x === .59375)) ?? .40625);   // few sizes, so that it seldom changes
  }
  /** Camera still, things moving: fewer pixels if frames stay late, more once there is time again. */
  _steady(info, before, fresh, awake) {
    const Q = this.steady; if (info.asleep || !info.pixelsDrawn) { Q.calm++; return; } Q.calm = 0; if (fresh) return;   // the first frame after a change of size draws everything
    const fixed = info.setup + before, pixels = Math.max(0, info.total - fixed), mid = i => Q.log.map(x => x[i]).sort((a, b) => a - b)[Q.log.length >> 1]; if (!Q.n) Q.log = []; Q.log.push([fixed, pixels * awake]);   // as if all workers were awake
    if (Q.log.length > 9) Q.log.shift(); Q.fixed = mid(0); Q.pixels = mid(1); Q.n++;   // medians, so that a single slow frame decides nothing
    if (this.rest < 3) return;
    const total = Q.fixed + Q.pixels, late = total > this.targetMs * 1.1 && awake === 1, k = this._fit(Q.scale, late ? .95 : .9), go = (scale, up) => { Q.up = up; Q.scale = scale; Q.n = 0; };
    if (Q.mute > 0) Q.mute--;
    if (Q.hope && Q.n > 8) {                             // did fewer pixels help? If something else is slowing the PC down, the sharper picture is worth more
      const { from, was, want } = Q.hope; Q.hope = null; if (total > was - (was - want) * .4) { Q.mute = 240; return go(from, false); }
    }
    if (late && k < Q.scale && Q.n > 8 && !(Q.mute > 0)) {
      if (Q.up) Q.patience = Math.min(480, Q.patience * 2);   // went up too early: wait longer next time
      Q.hope = { from: Q.scale, was: total, want: Q.fixed + Q.pixels * (k / Q.scale) ** 2 }; go(k, false);
    } else if (!late && k > Q.scale && Q.n > Q.patience) { Q.hope = null; go(k, true); }
  }
  /** Changes the resolution, never the size on the page (a canvas without CSS size would otherwise shrink). */
  _resize(k) {
    const c = this.domElement, st = c.style, w = c.offsetWidth, h = c.offsetHeight;
    if (k === 1 && this.pinned) { st.width = st.height = ''; this.pinned = false; }
    this._setPixels(k);
    if (k !== 1 && w && !st.width && !st.height && (Math.abs(c.offsetWidth - w) > 1 || Math.abs(c.offsetHeight - h) > 1)) { const q = getComputedStyle(c), n = l => l.reduce((a, e) => a + (parseFloat(q[e]) || 0), 0), box = q.boxSizing === 'border-box'; st.width = w - (box ? 0 : n(['paddingLeft', 'paddingRight', 'borderLeftWidth', 'borderRightWidth'])) + 'px'; st.height = h - (box ? 0 : n(['paddingTop', 'paddingBottom', 'borderTopWidth', 'borderBottomWidth'])) + 'px'; this.pinned = true; }
  }
  _setPixels(k) {
    const w = Math.max(16, Math.round(this.fullW * k)), h = Math.max(16, Math.round(this.fullH * k)); this.cur = k;
    this.w = w; this.h = h; this.stride = align(w, 8); this.rows = align(h, 8);
    this.big = this.upscale && k <= .5; const n = this.big ? 2 : 1;   // the browser stretches the rest
    this.domElement.width = Math.min(w * n, this.fullW); this.domElement.height = Math.min(h * n, this.fullH);
    this.image = new ImageData(this.stride * n, this.rows * n); this.resized = this.freshSize = true;
  }
  geometry(g) {
    let e = this.geos.get(g); if (e) return e;
    const pos = g.attributes.position, n = pos.count, uv = g.attributes.uv;
    if (!g.attributes.normal) g.computeVertexNormals();
    const nrm = g.attributes.normal, tris = (g.index ? g.index.count : n) / 3 | 0;
    const idx = new Uint32Array(tris * 3); for (let i = 0; i < idx.length; i++) idx[i] = g.index ? g.index.getX(i) : i;
    // smooth groups: triangles joined by vertices with the same position and normal
    const par = new Uint32Array(n).map((_, i) => i), find = i => { while (par[i] !== i) i = par[i] = par[par[i]]; return i; }, seen = new Map();
    for (let i = 0; i < n; i++) {
      const k = [pos.getX(i), pos.getY(i), pos.getZ(i), nrm.getX(i), nrm.getY(i), nrm.getZ(i)].map(v => Math.round(v * 1e4)).join();
      if (seen.has(k)) par[i] = find(seen.get(k)); else seen.set(k, i);
    }
    for (let t = 0; t < idx.length; t += 3) { const a = find(idx[t]); par[find(idx[t + 1])] = a; par[find(idx[t + 2])] = a; }
    const ids = new Map(), group = new Uint32Array(tris);
    for (let t = 0; t < tris; t++) { const r = find(idx[t * 3]); if (!ids.has(r)) ids.set(r, ids.size); group[t] = ids.get(r); }
    const putF = (a, c) => { const p = this.alloc(n * c * 4); for (let i = 0; i < n; i++) for (let k = 0; k < c; k++) this.X[(p >> 2) + i * c + k] = part(a, i, k); return p; };
    e = { n, tris, groups: ids.size, pos: putF(pos, 3), nrm: putF(nrm, 3), uv: uv ? putF(uv, 2) : 0, idx: this.alloc(tris * 12), group: this.alloc(tris * 4) };
    this.U.set(idx, e.idx >> 2); this.U.set(group, e.group >> 2);
    if (!g.boundingSphere) g.computeBoundingSphere();
    this.geos.set(g, e); return e;
  }
  /** Lets the workers prepare new textures and environment light, a few at a time to limit the memory for the originals. */
  async _prepare() {
    let mark, top; const run = async jobs => {
      if (!jobs.length) return; const p = this.alloc(jobs.length * 48); top = this.brk; const { U, f } = this; jobs.forEach((j, i) => { U.fill(0, (p >> 2) + i * 12, (p >> 2) + i * 12 + 12); U.set(j, (p >> 2) + i * 12); });
      for (let i = 1; i < 11; i++) U[f + i] = 0; U[f + 11] = this.threads; U.set([p, jobs.length, 0], f + ASSETS); await this._wake(this.threads); U[f + ASSETS + 1] = 0;
    };
    while (this.todo.length) {
      const now = []; let bytes = 0; mark = this.brk; while (this.todo.length && (!now.length || bytes + this.todo[0].bytes < 1 << 26)) { bytes += this.todo[0].bytes; now.push(this.todo.shift()); }
      const jobs = now.flatMap(x => { const src = this.alloc(x.bytes); x.put(src); return x.jobs(src); }); await run(jobs);
      for (let next = now; (next = next.map(x => x.then?.()).filter(Boolean)).length;) await run(next.flatMap(x => x.jobs));   // steps that build on the ones before
      if (this.brk === top) this.brk = mark;   // the originals are no longer needed (unless something else was stored after them meanwhile)
    }
  }
  _wake(crew) {
    const done = new Promise((ok, no) => { this._ok = ok; this._fail = no; });
    Atomics.store(this.I, this.f, ((this.I[this.f] >> 6) + 1 & 0xffffff) << 6 | crew); Atomics.notify(this.I, this.f); return done;
  }
  /** Simplified copies of an uploaded mesh, finest first; made in the background, so at first there are none. */
  lods(e, uv) {
    if (e.tris < 256) return []; const kind = uv && e.uv ? 'lodUV' : 'lod'; if (e[kind]) return e[kind];
    if (!this.simplifier) {
      this.lodWait = new Map(); const w = this.simplifier = new Worker(new URL('./lod.js', import.meta.url), { type: 'module' });
      w.onerror = () => { warn('simplified copies are unavailable (lib/lod.js did not load)'); this.lodJobs = 0; this._lods?.forEach(f => f()); this._lods = null; };
      w.onmessage = ({ data: { id, level: l } }) => {   // finest first, one by one; without a level: that mesh is finished
        const [e, kind] = this.lodWait.get(id), put = a => { const p = this.alloc(a.byteLength); new a.constructor(this.memory.buffer, p, a.length).set(a); return p; };
        if (l) { e[kind].push({ err: l.err, n: l.n, tris: l.tris, groups: e.groups, pos: put(l.pos), nrm: put(l.nrm), uv: l.uv ? put(l.uv) : 0, idx: put(l.idx), group: put(l.group) }); return; }
        this.lodWait.delete(id);
        if (!--this.lodJobs) { this._lods?.forEach(f => f()); this._lods = null; }
      };
    }
    const { U, X } = this, f = (p, n) => X.slice(p >> 2, (p >> 2) + n), u = (p, n) => U.slice(p >> 2, (p >> 2) + n), id = this.lodId = (this.lodId ?? 0) + 1; e[kind] = []; this.lodWait.set(id, [e, kind]); this.lodJobs++;
    this.simplifier.postMessage({ id, pos: f(e.pos, e.n * 3), nrm: f(e.nrm, e.n * 3), uv: kind === 'lodUV' ? f(e.uv, e.n * 2) : null, idx: u(e.idx, e.tris * 3), group: u(e.group, e.tris) }); return e[kind];
  }
  /** Resolves once no simplified copies are being made (for tests and benchmarks). */
  lodsReady() { return this.lodJobs ? new Promise(ok => (this._lods ??= []).push(ok)) : Promise.resolve(); }
  /** Uploads a texture with mipmaps. Data maps (normal, roughness...) keep 8 bits; colour maps are stored linear in 16. */
  texture(t, data = false) {
    if (!t || !t.image) return 0;
    const e = this.texs.get(t); if (e && e.v === t.version) return e.p;
    let { width: w, height: h, data: px } = t.image; const color = t.colorSpace === THREE.SRGBColorSpace, bytes = data && !color ? 1 : 0, B = bytes ? 4 : 8;
    if (!w || !h) return 0;
    if (!px || !(px instanceof Uint8Array || px instanceof Uint8ClampedArray) || px.length !== w * h * 4) {
      if (px) { warn('only RGBA8 data textures are supported'); return 0; }
      const k = Math.min(1, this.maxTextureSize / Math.max(w, h)), W = Math.max(1, Math.round(w * k)), H = Math.max(1, Math.round(h * k)), c = new OffscreenCanvas(W, H).getContext('2d', { willReadFrequently: true });
      c.drawImage(t.image, 0, 0, W, H); px = c.getImageData(0, 0, W, H).data; w = W; h = H;
    }
    const mips = t.minFilter !== THREE.LinearFilter && t.minFilter !== THREE.NearestFilter, levels = mips ? Math.min(15, Math.floor(Math.log2(Math.max(w, h))) + 1) : 1;
    if (t.wrapS !== t.wrapT) warn('wrapS and wrapT must match; using wrapS'); if (t.wrapS === THREE.MirroredRepeatWrapping) warn('mirrored textures are repeated instead');
    const p = this.alloc(140), offs = []; let W = w, H = h;
    for (let l = 0; l < levels; l++) { offs.push(this.alloc(W * H * B)); W = Math.max(1, W >> 1); H = Math.max(1, H >> 1); }
    const lut = color ? this.lut : 0; this.todo.push({ tex: p, bytes: w * h * 4, jobs: src => [[1, p, src, lut]], put: src => {
      const U8 = new Uint8Array(this.memory.buffer, src, w * h * 4); if (t.flipY) for (let y = 0; y < h; y++) U8.set(px.subarray(y * w * 4, (y + 1) * w * 4), (h - 1 - y) * w * 4); else U8.set(px); } });
    this.U.set([w, h, levels, t.wrapS === THREE.ClampToEdgeWrapping ? 1 : 0, bytes, ...offs, ...Array(30 - offs.length).fill(0)], p >> 2);
    this.texs.set(t, { p, v: t.version }); return p;
  }
  /** Lowest and highest opacity around every 4x4 texels: lets cut-outs (alphaTest) skip whole blocks of holes or solid leaf. */
  cells(p) {
    const U = this.U, q = p >> 2; if (!p || U[q + 20]) return p; const [w, h, levels] = U.subarray(q, q + 3), at = [];
    for (let l = 0; l < levels; l++) at.push(this.alloc((Math.max(1, w >> l) + 3 >> 2) * (Math.max(1, h >> l) + 3 >> 2) * 4));
    this.U.set(at, q + 20); if (!this.todo.some(x => x.tex === p)) this.exports.tex_cells(p); return p;
  }
  /** Equirectangular image -> octahedral sky plus blurred copies for rough reflections (same blur widths as three.js). */
  environment(t) {
    if (!t?.image?.data || t.isRenderTargetTexture) { if (t) warn('scene.environment must be an equirectangular data texture (for example from RGBELoader)'); return null; }
    const e = this.envs.get(t); if (e && e.v === t.version) return e;
    const { width: w, height: h, data } = t.image, ch = data.length / (w * h), type = data instanceof Uint16Array ? 1 : data instanceof Uint8Array || data instanceof Uint8ClampedArray ? t.colorSpace === THREE.SRGBColorSpace ? 3 : 2 : 0, raw = type || data instanceof Float32Array ? data : Float32Array.from(data);
    const N = Math.min(1024, THREE.MathUtils.ceilPowerOfTwo(w)), sizeOf = n => (n + 2) * (n + 2) * 16, base = this.alloc(sizeOf(N)), rows = (n, step, f) => Array.from({ length: Math.ceil(n / step) }, (_, i) => f(i * step, Math.min(n, (i + 1) * step))), blurs = [];
    let maxmip = Math.max(4, Math.min(8, Math.floor(Math.log2(w / 4)))); const pyr = [[base, N]]; for (let n = N / 2; n >= 16; n /= 2) pyr.push([this.alloc(sizeOf(n)), n]);
    const ptr = [], size = [], near = n => pyr.reduce((a, q) => Math.abs(Math.log2(q[1] / n)) < Math.abs(Math.log2(a[1] / n)) ? q : a);
    // One blur: directions around the pole (cos, sin cos, sin sin), weight, and which map each four of them read
    const blur = (n, list, from) => {
      const T = new Float32Array(list.length * 4), sum = list.reduce((a, t) => a + t[3], 0); list.forEach(([a, b, c, k], i) => T.set([a, b, c, k / sum], i * 4)); const p = this.alloc(list.length * 24), q = this.alloc(sizeOf(n)); this.X.set(T, p >> 2);
      for (let i = 0; i < list.length; i += 4) this.U.set(from(i), (p >> 2) + list.length * 4 + i / 2); ptr.push(q); size.push(n); return [q, n, p, list.length];
    };
    const flip = i => { let r = 0; for (let k = .5; i; i >>= 1, k /= 2) if (i & 1) r += k; return r; };
    if (REV >= 187) {                                    // mirror-like to matt, each straight from the source: GGX lobe, wider samples read smaller maps
      const cube = Math.max(256, THREE.MathUtils.floorPowerOfTwo(w / 4)), count = 128; maxmip = Math.log2(cube) - 3;
      for (let l = 0; l <= maxmip; l++) {
        const rough = 1 - Math.sqrt(1 - l / maxmip), a2 = rough ** 4; if (!l) { const q = near(cube * 2); ptr.push(q[0]); size.push(q[1]); continue; }
        const list = [], lod = []; for (let i = 0; i < count; i++) { const x = (i + .5) / count, q = 1 / (1 - x + a2 * x), c = (1 - x - a2 * x) * q, ph = 2 * Math.PI * flip(i), sn = 2 * rough * rough * Math.sqrt(x * (1 - x)) * q; list.push([c, sn * Math.cos(ph), sn * Math.sin(ph), Math.max(0, c)]); lod.push(Math.max(0, Math.log2(a2 * q) + Math.log2(cube) + .5 * Math.log2(6 / (count * a2)) + .5)); }
        blurs.push([blur(Math.max(32, cube * 2 >> l), list, i => near(cube * 2 / 2 ** lod[Math.min(count - 1, i + 1)]))]);
      }
      blurs.splice(0, blurs.length, blurs.flat());       // all at once
    } else {
      const sigmas = []; for (let m = maxmip; m >= 4; m--) sigmas.push([Math.min(N, 2 ** (m + 1)), m === maxmip ? 0 : 2 ** -m]); for (const g of [.125, .215, .35, .446, .526, .582]) sigmas.push([32, g]);
      sigmas.forEach(([n, g], l) => {
        if (!g) { const q = near(n); ptr.push(q[0]); size.push(q[1]); return; }
        const list = [];
        if (REV >= 181) {                                // each level blurs the one before a little more
          const t = l / (sigmas.length - 1), a = (Math.sqrt(t * t - ((l - 1) / (sigmas.length - 1)) ** 2) * (REV > 181 ? t * 1.25 : .05 + t * .95)) ** 2, src = [ptr.at(-1), size.at(-1)];
          for (let i = 0; i < 96; i++) { const x = (i + .5) / 96, ph = 2 * Math.PI * flip(i), r = Math.sqrt(x), h = Math.hypot(a * r, Math.sqrt(1 - x)), hz = Math.sqrt(1 - x) / h, hr = a * r / h, c = 2 * hz * hz - 1; list.push([c, 2 * hz * hr * Math.cos(ph), 2 * hz * hr * Math.sin(ph), Math.max(0, c)]); }
          return blurs.push([blur(n, list, () => src)]);
        }
        for (let i = 0; i < 96; i++) { const th = Math.min(Math.PI, 3 * g * Math.sqrt((i + .5) / 96)), ph = i * 2.399963; list.push([Math.cos(th), Math.sin(th) * Math.cos(ph), Math.sin(th) * Math.sin(ph), Math.exp(-th * th / (2 * g * g)) * Math.sin(th) / th]); }
        const gap = 3 * g * Math.sqrt(Math.PI / 96), src = pyr.find(q => 4 / q[1] >= gap) ?? pyr.at(-1); (blurs[0] ??= []).push(blur(n, list, () => src));
      });
    }
    const steps = i => i < blurs.length ? { jobs: blurs[i].flatMap(([q, n, p, count]) => rows(n, 8, (a, b) => [3, q, n, p, count, a, b])), then: () => { for (const [q, n] of blurs[i]) this.exports.oct_border(q, n); return steps(i + 1); } } : null;
    this.todo.push({ bytes: raw.byteLength, put: src => new raw.constructor(this.memory.buffer, src, raw.length).set(raw), jobs: src => rows(N, 32, (a, b) => [2, base, N, src, w, h, ch, type, t.flipY ? 1 : 0, this.lut, a, b]),
      then: () => { this.exports.oct_border(base, N); for (let i = 1; i < pyr.length; i++) this.exports.oct_half(pyr[i][0], pyr[i - 1][0], pyr[i][1]); return steps(0); } });
    const mk = (p, z) => { const q = this.alloc(136); this.U[q >> 2] = p.length; this.X[(q >> 2) + 1] = maxmip; this.U.set(p, (q >> 2) + 2); this.U.set(z, (q >> 2) + 18); return q; };
    const r = { v: t.version, light: mk(ptr, size), sky: mk([base], [N]), base, N }; this.envs.set(t, r); return r;
  }
  /** Skinned meshes get their own copy of positions and normals, updated only when a bone moved. */
  skinned(o) {
    const g = o.geometry; let e = this.skins.get(o);
    if (!e) {
      const b = this.geometry(g), si = g.attributes.skinIndex, sw = g.attributes.skinWeight, n = b.n, nb = o.skeleton.bones.length;
      e = { ...b, src: b, pos: this.alloc(n * 12), nrm: this.alloc(n * 12), ji: this.alloc(n * 8), jw: this.alloc(n * 16), bones: this.alloc(nb * 64), version: 0, last: null };
      for (let i = 0; i < n; i++) { let t = 0; for (let k = 0; k < 4; k++) t += part(sw, i, k); for (let k = 0; k < 4; k++) { this.H[(e.ji >> 1) + i * 4 + k] = part(si, i, k); this.X[(e.jw >> 2) + i * 4 + k] = part(sw, i, k) / (t || 1); } }
      this.skins.set(o, e);
    }
    const m = new THREE.Matrix4(), all = new Float32Array(o.skeleton.bones.length * 16);
    o.skeleton.bones.forEach((b, i) => { m.multiplyMatrices(o.bindMatrixInverse, b.matrixWorld).multiply(o.skeleton.boneInverses[i]).multiply(o.bindMatrix).toArray(all, i * 16); });
    if (!e.last || all.some((v, i) => v !== e.last[i])) { e.last = all; e.version++; this.X.set(all, e.bones >> 2); this.exports.skin(e.pos, e.nrm, e.src.pos, e.src.nrm, e.ji, e.jw, e.bones, e.n); }
    return e;
  }
  onDone() { const r = this._ok; this._ok = null; r(); }

  /** Draws one frame. Resolves true when presented, or false if the previous frame was still running. */
  async render(scene, camera) {
    if (this.dead) throw this.dead;
    if (this._ok) return false;
    const t0 = performance.now();
    if (!camera.isPerspectiveCamera) throw new Error('only PerspectiveCamera is supported so far');
    scene.updateMatrixWorld(); if (!camera.parent) camera.updateMatrixWorld();
    // ignore camera drift too small to see (measured against the last camera actually drawn, so it cannot add up)
    const last = this.eye, E = camera.matrixWorld.elements; let hold = false;
    if (last && last.proj === camera.projectionMatrix.elements.join()) {
      let turn = 0, move = 0; for (let i = 0; i < 11; i++) turn = Math.max(turn, Math.abs(E[i] - last.world.elements[i])); for (let i = 12; i < 15; i++) move = Math.max(move, Math.abs(E[i] - last.world.elements[i]));
      const px = camera.projectionMatrix.elements[5] * this.fullH / 2; hold = (turn + move / this.nearest) * px < this.stillness;
    }
    if (!hold) this.eye = { proj: camera.projectionMatrix.elements.join(), world: camera.matrixWorld.clone(), inverse: camera.matrixWorldInverse.clone() };
    const CW = this.eye.world;
    { const key = [...CW.elements, ...camera.projectionMatrix.elements].join(); this.rest = key === this.lastCam ? this.rest + 1 : 0; this.lastCam = key;
      const Q = this.steady; const start = this.rest && this.drawn < 5;   // the camera has hardly moved yet: nothing learned from it
      if (this.rest < 3) { Q.scale = start ? 1 : this.scale; if (!this.rest) { Q.n = Q.calm = 0; Q.hope = null; } }   // the camera stops: carry on from its resolution, unless nothing moves
      else if (this.rest === 3 && Q.n && !start) Q.scale = this._fit(Q.scale, .87);
      if (Q.calm > 1) Q.scale = 1;
      const want = !this.targetMs ? 1 : this.rest < 3 && !start ? this.scale : Q.scale; if (want !== this.cur) this._resize(want); }
    const V = this.eye.inverse, m4 = new THREE.Matrix4(), fr = new THREE.Frustum().setFromProjectionMatrix(m4.multiplyMatrices(camera.projectionMatrix, V));
    const legacy = this.useLegacyLights, unit = legacy ? Math.PI : 1;   // before r155 lights were set up differently by default
    const all = [], lights = [], reach = [], amb = new THREE.Color(0, 0, 0), v = new THREE.Vector3(), q = new THREE.Vector3(), sph = new THREE.Sphere();
    const suns = [], cast = o => { if (!o.castShadow || !this.shadowMap.enabled) return 0; if (suns.length === 4) { warn('at most four lights can cast shadows'); return 0; } return suns.push(o); };
    scene.traverseVisible(o => {
      if (o.isMesh) {
        if (Array.isArray(o.material)) return warn('skipping a mesh with several materials');
        const m = o.material, std = m.isMeshStandardMaterial;
        if (!std && !m.isMeshBasicMaterial && !m.isMeshLambertMaterial) return warn(`skipping unsupported material ${m.type}`);
        if (m.envMap) warn('material.envMap is ignored; use scene.environment');
        if (m.alphaMap || m.transmission || m.clearcoat || m.sheen || m.iridescence || m.bumpMap || m.displacementMap || m.lightMap) warn(`${m.name || m.type}: alphaMap, bump, displacement, light map, transmission, clearcoat, sheen and iridescence are ignored`);
        if (o.geometry.morphAttributes.position && o.morphTargetInfluences?.some(Boolean)) warn('morph targets are ignored');
        if (m.transparent && m.blending !== THREE.NormalBlending) warn('only NormalBlending is supported');
        const g = o.isSkinnedMesh ? this.skinned(o) : this.geometry(o.geometry);
        const add = (mw, tint) => {
          if (o.isSkinnedMesh) sph.set(v.setFromMatrixPosition(mw), Infinity); else sph.copy(o.geometry.boundingSphere).applyMatrix4(mw);
          const seen = !o.frustumCulled || o.isSkinnedMesh || fr.intersectsSphere(sph), world = sph.clone(); sph.applyMatrix4(V);
          all.push({ o, m, g, mw, tint, world, cut: !(sph.center.z + sph.radius <= -camera.near * 1.01) ? 2 : 1, seen, z: v.setFromMatrixPosition(mw).applyMatrix4(V).z });
        };
        if (o.isInstancedMesh) for (let i = 0; i < o.count; i++) { const mw = new THREE.Matrix4(); o.getMatrixAt(i, mw); mw.premultiply(o.matrixWorld); add(mw, o.instanceColor ? new THREE.Color().fromBufferAttribute(o.instanceColor, i) : null); }
        else add(o.matrixWorld, null);
      } else if (o.isLight) {
        const c = o.color.clone().multiplyScalar(o.intensity * unit);
        if (o.isAmbientLight) amb.add(c);
        else if (o.isDirectionalLight) {
          v.setFromMatrixPosition(o.matrixWorld).sub(q.setFromMatrixPosition(o.target.matrixWorld)).transformDirection(V); lights.push([0, v.x, v.y, v.z, c.r, c.g, c.b, 0, 0, 0, 0, 0, 0, 0, cast(o)]); reach.push(null);
        } else if (o.isPointLight || o.isSpotLight) {
          if (o.map) warn('spot light textures are ignored');
          const at = new THREE.Vector3().setFromMatrixPosition(o.matrixWorld), ball = o.distance > 0 ? new THREE.Sphere(at, o.distance) : null; let where = ball, more = [0, 0, 0, 0, 0, o.decay, o.isPointLight ? cast(o) : 0];
          if (o.isSpotLight) {
            const d = at.clone().sub(q.setFromMatrixPosition(o.target.matrixWorld)).normalize(), cos = Math.cos(o.angle), sin = Math.sin(o.angle); v.copy(d).transformDirection(V);
            more = [v.x, v.y, v.z, cos, Math.cos(o.angle * (1 - o.penumbra)), o.decay, cast(o)];
            where = { intersectsSphere: s => { if (ball && !ball.intersectsSphere(s)) return false; const x = s.center.x - at.x, y = s.center.y - at.y, z = s.center.z - at.z, along = -(x * d.x + y * d.y + z * d.z), off = Math.sqrt(Math.max(0, x * x + y * y + z * z - along * along)); return cos <= 0 || (along >= -s.radius && cos * off - along * sin <= s.radius); } };
          }
          reach.push(where); v.copy(at).applyMatrix4(V); lights.push([o.isSpotLight ? 3 : 1, v.x, v.y, v.z, c.r, c.g, c.b, legacy ? -(o.distance || 1e9) : o.distance, ...more]);
        } else if (o.isHemisphereLight) { const g = o.groundColor.clone().multiplyScalar(o.intensity * unit); v.setFromMatrixPosition(o.matrixWorld).transformDirection(V); lights.push([2, v.x, v.y, v.z, c.r, c.g, c.b, 0], [2, 0, 0, 0, g.r, g.g, g.b, 0]); reach.push(null, null); }
        else warn(`unsupported light ${o.type}`);
      }
    });
    for (const e of all) { const old = this.mats.get(e.m); if (old && old.v === e.m.version) { e.cpu = old; continue; }
      const m = e.m, s = m.isMeshStandardMaterial; e.cpu = { v: m.version, tex: m.map && m.alphaTest > 0 ? this.cells(this.texture(m.map)) : this.texture(m.map), maps: [s && this.texture(m.normalMap, true), s && this.texture(m.roughnessMap, true), s && this.texture(m.metalnessMap, true), s && this.texture(m.aoMap, true), !m.isMeshBasicMaterial && this.texture(m.emissiveMap)].map(Number) }; this.mats.set(m, e.cpu);
    }
    // How near is the nearest surface? By its sphere first, then by its box: a camera above a wide floor is inside the floor's sphere, but not near it.
    const eyePos = new THREE.Vector3().setFromMatrixPosition(CW); let near = 1e9;
    for (const e of all) if (e.seen && !e.o.isSkinnedMesh && e.world.center.distanceTo(eyePos) - e.world.radius < near) {
      const g = e.o.geometry; if (!g.boundingBox) g.computeBoundingBox(); const x = e.mw.elements, k = Math.min(Math.hypot(x[0], x[1], x[2]), Math.hypot(x[4], x[5], x[6]), Math.hypot(x[8], x[9], x[10]));
      near = Math.min(near, k > 0 ? Math.max(e.world.center.distanceTo(eyePos) - e.world.radius, g.boundingBox.distanceToPoint(v.copy(eyePos).applyMatrix4(m4.copy(e.mw).invert())) * k) : 0);
    }
    this.nearest = Math.max(camera.near, near);
    // draw list: opaque in scene order (stable ids = stable tiles), then transparent back to front
    const seen = all.filter(e => e.seen), list = seen.filter(e => !e.m.transparent).map(e => ({ ...e, side: e.m.side }));
    const nOpaque = list.length, dense = all.reduce((a, e) => a + e.g.tris, 0) >= this.lodMinTriangles;
    // detail levels: the coarsest copy whose error stays invisible at this distance
    const coarser = (l, most, perUnit) => { if (dense && most > 0) for (const e of l) {
      if (e.o.isSkinnedMesh) continue; const c = this.lods(e.g, e.m.map || e.m.normalMap || e.m.roughnessMap || e.m.metalnessMap || e.m.aoMap || e.m.emissiveMap), k = perUnit(e) * e.mw.getMaxScaleOnAxis(); let g = e.g; for (const x of c) if (x.err * k <= most) g = x; e.g = g;
    } };
    for (const e of seen.filter(e => e.m.transparent).sort((a, b) => a.o.renderOrder - b.o.renderOrder || a.z - b.z || a.o.id - b.o.id)) {
      if (e.m.side === THREE.DoubleSide && !e.m.forceSinglePass) list.push({ ...e, side: 1 }, { ...e, side: 0 }); else list.push({ ...e, side: e.m.side });
    }
    const eyeAt = v.setFromMatrixPosition(CW).clone(), px = camera.projectionMatrix.elements[5] * this.h / 2; coarser(list, this.rest < 3 || this.cur < 1 ? this.lodPixels : 0, e => camera.isOrthographicCamera ? px : px / Math.max(camera.near, e.world.center.distanceTo(eyeAt) - e.world.radius));
    const size = l => { let nV = 0, vj = 0, tj = 0, slots = 0; for (const { g, cut } of l) { slots += Math.ceil(g.tris / TJOB) * TJOB * cut; nV += g.n; vj += Math.ceil(g.n / VJOB); tj += Math.ceil(g.tris / TJOB); } return { nV, vj, tj, slots, nT: l.reduce((a, e) => a + e.g.tris, 0) }; };
    const room = size(all.flatMap(e => e.m.transparent ? [e, e] : [e]));   // sized for the whole scene, so turning the camera never reallocates
    const T = this.threads, A = size(list), tx = Math.ceil(this.stride / 64), ty = Math.ceil(this.rows / 64), nt = tx * ty;
    const env = scene.environment ? this.environment(scene.environment) : null, sky = scene.background?.isTexture ? this.environment(scene.background) : null;
    let prepare = 0; if (this.todo.length) { const t = performance.now(); await this._prepare(); prepare = performance.now() - t; }

    // shadow view
    // Shadow maps: every light has its own square in one big map, a point light six of them (3 x 2). Tallest first, in rows.
    let casters = [], S = 64, SH = 64, B = { nV: 0, vj: 0, tj: 0, nT: 0, slots: 0 };
    const maps = suns.map((o, i) => {
      const sh = o.shadow, point = o.isPointLight, most = point ? 1024 : 2048, size = Math.min(most, Math.max(64, THREE.MathUtils.ceilPowerOfTwo(sh.mapSize.x)));
      if (sh.mapSize.x !== sh.mapSize.y || sh.mapSize.x !== size) warn(`shadow maps are square powers of two up to ${most}`);
      const m = { o, sh, i, size, point, w: point ? size * 3 : size, h: point ? size * 2 : size, near: o.isDirectionalLight ? 0 : sh.camera.near, at: new THREE.Vector3().setFromMatrixPosition(o.matrixWorld) };
      if (point) { m.far = o.distance || sh.camera.far; m.M = new THREE.Matrix4().makeTranslation(-m.at.x, -m.at.y, -m.at.z); }
      else { sh.updateMatrices(o); m.M = new THREE.Matrix4().set(size, 0, 0, 0, 0, -size, 0, size, 0, 0, -1, 2, 0, 0, 0, 1).multiply(sh.matrix); }
      return m;
    });
    if (maps.length) {
      S = Math.max(...maps.map(m => m.w)); let x = 0, y = 0, row = 0; for (const m of [...maps].sort((p, q) => q.h - p.h)) { if (x + m.w > S) { x = 0; y += row; row = 0; } m.x = x; m.y = y; x += m.w; row = Math.max(row, m.h); } SH = y + row;
      const throws = all.filter(e => e.o.castShadow), add = (mine, view, perUnit, along) => { const l = mine.map(e => ({ ...e, map: view, side: e.m.shadowSide ?? [1, 0, 2][e.m.side], cut: along && !(along(e) - e.world.radius > view.near * 1.01) ? 2 : 1 })); coarser(l, this.lodShadow, perUnit); casters.push(...l); }, always = e => !e.o.frustumCulled || e.o.isSkinnedMesh;
      for (const m of maps) {
        const c = m.sh.camera, away = e => Math.max(m.near, e.world.center.distanceTo(m.at) - e.world.radius);
        if (m.point) {
          const { size: n, near, far } = m, a = far / (far - near), b = a * near;
          for (let f = 0; f < 6; f++) {                 // face 2k looks along +axis k, 2k+1 along -axis k; its x and y are the next two axes
            const k = f >> 1, s = f & 1 ? -1 : 1, g = new Array(16).fill(0), C = [m.at.x, m.at.y, m.at.z], set = (row, axis, v) => { g[row * 4 + axis] += v; g[row * 4 + 3] -= v * C[axis]; };
            set(0, (k + 1) % 3, n / 2); set(0, k, s * n / 2); set(1, (k + 2) % 3, n / 2); set(1, k, s * n / 2); set(2, k, s * (2 - a)); g[11] += b; set(3, k, s);
            const at = e => [e.world.center.x - C[0], e.world.center.y - C[1], e.world.center.z - C[2]], seen = e => { const p = at(e), z = p[k] * s, r = e.world.radius, q = r * Math.SQRT2; return z + r >= near && z - r <= far && z + q >= Math.abs(p[(k + 1) % 3]) && z + q >= Math.abs(p[(k + 2) % 3]); };
            add(throws.filter(e => always(e) || seen(e)), { M: new THREE.Matrix4().set(...g), near, x: m.x + f % 3 * n, y: m.y + (f / 3 | 0) * n, size: n, mirror: f & 1 }, e => n / 2 / away(e), e => at(e)[k] * s);
          }
        } else {
          const to = new THREE.Vector3().setFromMatrixPosition(m.o.target.matrixWorld).sub(m.at).normalize(), seen = m.sh.getFrustum();
          add(throws.filter(e => always(e) || seen.intersectsSphere(e.world)), m, m.near ? e => m.size * c.projectionMatrix.elements[5] / 2 / away(e) : () => m.size * c.zoom / Math.min(c.right - c.left, c.top - c.bottom), m.near ? e => q.copy(e.world.center).sub(m.at).dot(to) : null);
        }
      }
      B = size(casters);
    }
    const st = S / 64, sh8 = SH / 8, sb = S / 8, cells = sb * sh8, tilesB = st * SH / 64, many = maps.length, views = maps.reduce((n, m) => n + (m.point ? 2 : 1), 0), cap = (n, tiles) => Math.ceil((1024 + tiles * 2 + n * .3 / T) * this.binScale), capA = cap(room.nT, nt), capB = cap(Math.max(B.nT, room.nT * Math.max(1, views)), tilesB);
    const Z = { ...room, slots: Math.max(room.slots, A.slots) }, ZB = Object.fromEntries(['nV', 'vj', 'tj', 'slots'].map(k => [k, Math.max(B[k], room[k] * views)])), blk = (n, l, z, cap, tiles) => ({ D: this.block(n + 'draws', l * DRAW * 4 + 16), VJ: this.block(n + 'vj', z.vj * 16 + 16) + 16, TJ: this.block(n + 'tj', z.tj * 16 + 16) + 16, VB: this.block(n + 'verts', (z.nV + (n === 'a' || maps.some(m => m.near) ? z.slots : 0)) * VERT + 16), TB: this.block(n + 'tris', z.slots * TRI + 16), TK: this.block(n + 'kept', z.slots / TJOB * 16 + 32), CH: this.block(n + 'chunks', T * cap * 128), HD: this.block(n + 'heads', T * tiles * 4), TH: this.block(n + 'thash', T * tiles * 8), HS: this.block(n + 'hash', tiles * 8) });
    const a = blk('a', all.length * 2, Z, capA, nt), b = blk('b', Math.max(casters.length, all.length * views), ZB, capB, tilesB);
    const L = this.block('lights', lights.length * 64 + 64), ST = this.block('shadows', 640), CO = this.block('color', this.stride * this.rows * 4), BH = this.block('bhash', nt * 512), BB = this.block('bbb', nt * BLOCK * 64), LQ = this.block('lowq', nt), TO = this.block('touched', nt * 512), SG = this.block('sig', this.stride * this.rows * 4);
    const MP = this.block('smap', S * SH * 4), MN = this.block('smin', cells * 4), MX = this.block('smax', cells * 4), SD = this.block('sdirty', cells), SR = this.block('srange', cells * 8), SE = this.block('seat', this.stride * this.rows * 12 * Math.max(1, many));
    // What was drawn before is kept only while it lies where it did. The shadow map does not depend on the screen, so it survives a change of resolution.
    const { U, X, f } = this, screen = [CO, BH, nt, a.HS, a.TB, a.VB, a.TK, this.debug, SE, many].join(), shade = [MP, S, SH, maps.map(m => [m.x, m.y, m.w]), b.HS, b.TB, b.VB, b.TK].join(), all0 = this.invalid || this.shade !== shade, zero = (p, words) => U.fill(0, p >> 2, (p >> 2) + words), kept = (k, z) => zero(k.TK, z.slots / TJOB * 4 + 8);
    if (all0 || this.resized || this.screen !== screen) {
      zero(a.HS, nt * 2); zero(BH, nt * 128); zero(BB, nt * BLOCK * 16); zero(LQ, nt + 3 >> 2); kept(a, Z);
      if (all0) { kept(b, ZB); zero(b.HS, tilesB * 2); zero(MP, S * SH); zero(MN, cells); zero(MX, cells); }
      this.prev = all0 || !this.prev ? null : { ...this.prev, camKey: '', a: null }; this.invalid = this.resized = false; this.screen = screen; this.shade = shade;
    }

    // header (words 17..41 are part of every tile's change signature)
    const bg = scene.background?.isColor ? scene.background.clone().convertLinearToSRGB() : this.clear.clone().convertLinearToSRGB(), by = c => Math.round(Math.min(1, Math.max(0, c)) * 255);
    U.set([this.adaptive ? 1 : 0, this.antialias ? 1 : 0, (0xff000000 | by(bg.b) << 16 | by(bg.g) << 8 | by(bg.r)) >>> 0], f + 17);
    X.set([this.threshold, amb.r, amb.g, amb.b], f + 20); U.set([lights.length, many, S], f + 24); U.fill(0, f + 27, f + 42); X[f + 27] = this.cur ** (2 * this.detail);
    for (const { sh, i, size, near, far, point, M, x, y, w, h } of maps) {
      const e = m4.multiplyMatrices(M, CW).elements, p = (ST >> 2) + i * 40, c = (y >> 3) * sb + (x >> 3), a = point ? far / (far - near) : 0, late = REV >= 182; X.set(e, p); if (!point) for (let k = 0; k < 4; k++) X[p + k * 4 + 2] -= sh.bias * e[k * 4 + 3];
      X.set([sh.radius, sh.intensity ?? 1, sh.normalBias], p + 16); U.set([size, point ? 2 : near ? 1 : 0], p + 19);
      X.set(point ? [2 - a - (late ? sh.bias : 0), a * near, late ? 0 : sh.bias * (far - near), near, far, late ? REV >= 187 ? 1.5 * sh.radius / size : 0 : 2.4 * (.9 * sh.radius + 1.05) / size, late ? 1.75 * sh.radius + 1.1 : .9 * sh.radius + 1.1] : [0, 0, 0, 0, 0, 0, sh.radius + 1], p + 21);
      U.set([w, h, x, y, MP + (y * S + x) * 4, MN + c * 4, MX + c * 4, SD + c, SR + c * 4, SR + (cells + c) * 4], p + 28);
    }
    U[f + ASSETS + 5] = ST;
    const rot = CW.elements, any = env || sky; U.set([env ? env.light : 0, this.toneMapping], f + 54); X[f + 56] = this.toneMappingExposure; U[f + 57] = sky ? sky.sky : 0; X[f + 58] = scene.backgroundIntensity ?? 1;
    if (sky) {                                           // cook the background once its tone mapping holds still
      const how = [this.toneMapping, this.toneMappingExposure, X[f + 58]].join(); this.skyHeld = this.skyHow === how ? this.skyHeld + 1 : 0; const first = this.skyHow === undefined; this.skyHow = how;
      if (sky.how !== how && (first || this.skyHeld > 3)) { const n = (sky.N + 2) ** 2; if (!sky.cooked) { const q = this.alloc(n * 4), h = this.alloc(136); sky.cooked = h; this.U[h >> 2] = 2; this.U[(h >> 2) + 2] = q; this.U[(h >> 2) + 18] = sky.N; } this.exports.oct_cook(this.U[(sky.cooked >> 2) + 2], sky.base, n); sky.how = how; }
      if (sky.how === how) this.U[f + 57] = sky.cooked;
    }
    X.set(any ? [rot[0], rot[1], rot[2], rot[4], rot[5], rot[6], rot[8], rot[9], rot[10]] : [0, 0, 0, 0, 0, 0, 0, 0, 0], f + 59); X[f + 68] = scene.environmentIntensity ?? 1;
    U.fill(0, L >> 2, (L >> 2) + lights.length * 16); lights.forEach((l, i) => { const p = (L >> 2) + i * 16; X.set(l, p); U[p] = l[0]; U[p + 14] = l[14] ?? 0; });

    // draws + jobs. Vertices of things that did not move since last frame are kept.
    const old = this.prev, mv = new THREE.Matrix4(), nm = new THREE.Matrix3(), P = camera.projectionMatrix.elements;
    const camKey = [...V.elements, ...P, this.w, this.h].join(), still = !!old && old.camKey === camKey, worlds = new Map();
    const cutout = (m, cpu, d) => { if (!(m.alphaTest > 0) || !cpu.tex) return; X[d + 61] = m.alphaTest; X[d + 44] = m.opacity; X.set([m.map.repeat.x, m.map.repeat.y, m.map.offset.x, m.map.offset.y], d + 40); };
    const fill = (k, l, z, tr) => {
      const D = k.D >> 2, was = old && old[tr ? 'b' : 'a'], jobs = []; let vb = 0, gb = 0, j = k.VJ >> 2, nj = 0, slot = 0, tslot = 0;
      l.forEach(({ o, m, g, cpu, side, mw, tint, world, cut, z: depth, map }, i) => {
        const d = D + i * DRAW, e = mv.multiplyMatrices(tr ? map.M : V, mw).elements;
        for (let c = 0; c < 4; c++) for (let r = 0; r < 3; r++) X[d + c * 3 + r] = e[c * 4 + r];
        X.set(tr ? map.near ? [e[3], e[7], e[11], e[15], map.near, map.x, map.y, map.size, 0] : [0, 0, 0, 0, 0, map.x, map.y, map.size, 0] : nm.getNormalMatrix(mv).elements, d + 12);
        U.set([g.pos, g.nrm, g.uv, g.idx, g.group, vb, gb], d + 21);
        U.fill(0, d + 28, d + 64); U[d + 58] = g.version ?? 0;
        if (tr) cutout(m, cpu, d); else {
          const std = m.isMeshStandardMaterial, basic = m.isMeshBasicMaterial, c = tint ? tint.clone().multiply(m.color) : m.color, em = basic ? 0 : m.emissiveIntensity, uvt = m.map ?? m.normalMap ?? m.roughnessMap ?? m.emissiveMap, maps = cpu.maps;
          X.set([c.r, c.g, c.b, std ? m.roughness : 1, std ? m.metalness : 0, em && m.emissive.r * em, em && m.emissive.g * em, em && m.emissive.b * em], d + 28);
          X.set(uvt ? [uvt.repeat.x, uvt.repeat.y, uvt.offset.x, uvt.offset.y] : [1, 1, 0, 0], d + 40); X[d + 44] = m.transparent ? m.opacity : 1;
          let mask = 0; reach.forEach((r, n) => { if (n < 31 && (!r || r.intersectsSphere(world))) mask |= 1 << n; });
          let moving = 0; if (this.focus > 1) { const w = mw.elements.join(); worlds.set(o, w); moving = old && old.worlds.get(o) !== w ? 1 : 0; }
          U.set([mask >>> 0, m.depthWrite ? 1 : 0, moving, ...maps], d + 45); X.set([m.normalScale?.x ?? 1, (m.normalScale?.y ?? 1) * (m.normalMap && o.geometry.attributes.tangent ? -1 : 1), m.aoMapIntensity ?? 1], d + 53);
          U.set([basic ? 1 : 0, std ? 0 : 1, g.version ?? 0, maps.some(Boolean) || (cpu.tex && std && m.metalness > 0) ? 1 : 0, m.flatShading ? 1 : 0], d + 56); if (std || basic || m.isMeshLambertMaterial) cutout(m, cpu, d);
        }
        U.set([tr && !X[d + 61] ? 0 : cpu.tex, side, mw.determinant() < 0 !== !!map?.mirror ? 1 : 0, !tr && o.receiveShadow ? 1 : 0], d + 36);
        let same = this.reuse && !!was && was.VB === k.VB && was.n > i; const p = i * DRAW;
        for (let w = 0; same && w < 59; w++) if ((w < 27 || (w >= 40 && w < 44) || w === 58) && was.draws[p + w] !== U[d + w]) same = false;
        if (!same) for (let n = 0; n < g.n; n += VJOB) { U[j++] = n; U[j++] = Math.min(VJOB, g.n - n); U[j++] = i; U[j++] = 0; nj++; }
        const mine = []; for (let n = 0; n < g.tris; n += TJOB) { mine.push(n, Math.min(TJOB, g.tris - n), i, slot); slot += TJOB * cut; }
        jobs.push({ depth, mine }); vb += g.n; gb += g.groups; if (tr || i < nOpaque) tslot = slot;
      });
      if (!tr) jobs.sort((x, y) => y.depth - x.depth);   // near first, so hidden surfaces are rejected early
      let n = k.TJ >> 2; for (const { mine } of jobs) { U.set(mine, n); n += mine.length; }
      return { VB: k.VB, n: l.length, draws: U.slice(D, D + l.length * DRAW), nj, tslot };
    };
    const na = fill(a, list, A), nb = fill(b, casters, B, true);
    const eq = (x, y) => { if (!x || x.length !== y.length) return false; for (let i = 0; i < x.length; i++) if (x[i] !== y[i] && i % DRAW !== 47) return false; return true; };
    const headNow = [...U.subarray(f + 17, f + 42), ...U.subarray(f + 54, f + 69)], lightNow = U.slice(L >> 2, (L >> 2) + lights.length * 16), str = [this.reuse, this.focus, ...U.subarray(ST >> 2, (ST >> 2) + many * 40)].join();
    const shadowSame = this.reuse && !!old && eq(old.b.draws, nb.draws), sceneSame = still && shadowSame && eq(old.a.draws, na.draws) && old.head.join() === headNow.join() && old.light.join() === lightNow.join() && old.str === str;
    this.prev = { camKey, worlds, a: na, b: nb, head: headNow, light: lightNow, str };
    const info = { triangles: A.nT, tiles: nt, blocks: this.stride * this.rows / 64 };
    if (sceneSame && this.reuse && !this.pending) {     // nothing changed at all: do nothing
      U.fill(0, TO >> 2, (TO >> 2) + nt * 128); this.touched = TO;
      this.info = { ...info, setup: performance.now() - t0, core: 0, present: 0, total: performance.now() - t0, samples: 0, covered: 0, tilesDrawn: 0, blocksDrawn: 0, pixelsDrawn: 0, asleep: true }; if (this.targetMs) this._steady(this.info); return true;
    }
    if (shadowSame || !many) U.fill(0, SD >> 2, (SD >> 2) + (cells >> 2));
    for (let i = 1; i < 11; i++) U[f + i] = 0;
    const crew = this.budget ? this.crew[+still] : T; U.set([crew, this.reuse ? 1 : 0, still ? 1 : 0, Math.max(1, Math.ceil(nt * this.settle)), this.debug ? 1 : 0, 0], f + 11);
    { const e = f + ASSETS + 7, [big, small, flags] = this.big ? [this.block('big', this.stride * this.rows * 16), this.block('small', (this.w + 24) * (this.h + 12) * 4), this.block('flags', (this.w + 31 >> 5) * (this.h + 31 >> 5) * 4)] : [0, 0, 0], key = [big, small, this.w, this.h].join();
      U.set([big, small, this.weights, flags, key === this.bigKey ? 0 : 1, 0, 0, 0, 0], e); if (big) this.bigKey = key; }
    X[f + 42] = old ? Math.max(1, this.focus) : 1; U.set([L, MP, MN, MX, SD, BH, BB, LQ, TO, CO, na.tslot], f + 43); U.set([SG, SR, SR + cells * 4, a.TK, b.TK, SE], f + STATS + 5 * MAXT + 1);
    U.set([this.w, this.h, this.stride, this.rows, tx, ty, A.nV, na.nj, A.tj], f + V0); X.set([P[0], P[5], P[8], P[9], camera.near], f + V0 + 9);
    U.set([a.D, a.VJ, a.TJ, a.VB, a.TB, a.CH, capA, a.HD, a.HS, a.TH, 0], f + V0 + 14);
    const run = many && !shadowSame; U.set([S, SH, S, SH, run ? st : 0, run ? SH / 64 : 0, B.nV, run ? nb.nj : 0, run ? B.tj : 0], f + V1);
    U.set([b.D, b.VJ, b.TJ, b.VB, b.TB, b.CH, capB, b.HD, b.HS, b.TH, 1], f + V1 + 14);
    U.fill(0, TO >> 2, (TO >> 2) + nt * 128);
    const fresh = this.freshSize; this.freshSize = false; const t1 = performance.now();
    U.fill(0, f + STATS, f + STATS + 4 * MAXT); U.fill(0, f + STATS + 4 * MAXT + 1, f + STATS + 5 * MAXT + 1);
    await this._wake(crew);
    const t2 = performance.now(), sum = k => { let s = 0; for (let i = 0; i < T; i++) s += U[f + STATS + k * MAXT + i]; return s; };
    const pixels = U.subarray(f + STATS + 4 * MAXT + 1, f + STATS + 4 * MAXT + 1 + T).reduce((x, y) => x + y, 0);
    if (sum(2)) { this._present(this.big ? U[f + ASSETS + 7] : CO, this.big ? U[f + ASSETS + 10] : 0); }
    if (U[f + STATS + 4 * MAXT]) {                       // a work list was too small: enlarge it and draw this frame again
      U[f + STATS + 4 * MAXT] = 0; if (this.binScale < 16) { this.binScale *= 2; this.invalid = true; return this.render(scene, camera); } warn('scene too dense; some geometry is missing');
    }
    this.pending = !still || U[f + 10] > 0; this.touched = TO;
    this.info = { ...info, prepare, setup: t1 - t0 - prepare, core: t2 - t1, present: performance.now() - t2, total: performance.now() - t0 - prepare, samples: sum(0), covered: sum(1), tilesDrawn: sum(2), blocksDrawn: sum(3), pixelsDrawn: pixels, asleep: false, scale: this.cur };
    if (this.budget) {                                   // wake more workers at once when late, send one home after a calm while
      const t = this.info.total, k = +still, limit = this.targetMs ? Math.min(this.budget, this.targetMs * .8) : this.budget, late = t > limit * 1.5; this.info.workers = crew;
      const mean = this.pace[k] = this.pace[k] && !late ? this.pace[k] * .8 + t * .2 : t; this.held[k]++;
      const go = n => { if (n !== crew) this.pace[k] = 0; this.crew[k] = n; this.held[k] = 0; };
      if (late || (mean > limit && this.held[k] > 4)) go(Math.min(T, Math.max(crew + 1, Math.ceil(crew * mean / limit))));
      else if (crew > 1 && this.cur === 1 && this.held[k] > 8 && mean * crew / (crew - 1) < limit * .95) go(crew - 1);
    }
    if (this.targetMs && this.rest) this._steady(this.info, X[f + ASSETS + 6], fresh || prepare > 0 || this.lodJobs > 0, crew / T);
    if (this.targetMs && this.rest === 0 && (!this.budget || crew === T)) {   // all workers awake and still late: fewer pixels
      const cold = this.drawn < 4, t = this.info.total / (this.drawn ? 1 : 2); this.avg = this.avg && !cold ? this.avg * .7 + t * .3 : t; this.drawn++;   // the very first frame takes about twice as long as the next: the code is still being compiled
      if (this.avg > this.targetMs * 1.05 || (this.avg < this.targetMs * .8 && this.scale < 1)) { let k = Math.min(1, Math.max(this.minScale, Math.round(this.scale * Math.min(1.15, Math.max(cold ? .4 : .7, Math.sqrt(this.targetMs * .92 / this.avg))) * 32) / 32)), room = this.scale * Math.sqrt(this.targetMs * .92 / this.avg); if (this.upscale && k > .5 && k < .625) k = this.scale > .5 || room < .625 ? Math.max(.5, this.minScale) : .625;   // half the resolution, enlarged, looks better than anything just above it
        if (k !== this.scale) { this.avg *= (k / this.scale) ** 2; this.scale = k; } }
    }
    return true;
  }
  /** Copies the picture to the canvas; of an enlarged one only the box around the 32x32 areas that changed. */
  _present(from, flags) {
    const { image } = this, W = image.width * 4, bytes = new Uint8Array(this.memory.buffer, from, image.data.length); let x0 = 0, y0 = 0, x1 = image.width, y1 = image.height;
    if (flags) {
      const tx = this.w + 31 >> 5, ty = this.h + 31 >> 5, F = this.U.subarray(flags >> 2, (flags >> 2) + tx * ty); let l = tx, r = -1, t = ty, b = -1;
      for (let y = 0, i = 0; y < ty; y++) for (let x = 0; x < tx; x++) if (F[i++]) { l = Math.min(l, x); r = Math.max(r, x); t = Math.min(t, y); b = y; }
      if (r < 0) return;
      x0 = Math.max(0, l - 1) * 64; y0 = Math.max(0, t - 1) * 64; x1 = Math.min(x1, (r + 2) * 64); y1 = Math.min(y1, (b + 2) * 64);   // a change reaches into the areas around it
    }
    if (x0 === 0 && x1 === image.width) image.data.set(bytes.subarray(y0 * W, y1 * W), y0 * W); else for (let y = y0; y < y1; y++) image.data.set(bytes.subarray(y * W + x0 * 4, y * W + x1 * 4), y * W + x0 * 4);
    this.ctx.putImageData(image, 0, 0, x0, y0, x1 - x0, y1 - y0);
  }
  /** Which pixels the last frame recomputed: one bit per pixel, 64x64 tiles of 64 rows of 8 bytes, bit 0 leftmost. */
  attention() { return { bits: new Uint8Array(this.memory.buffer, this.touched, Math.ceil(this.stride / 64) * Math.ceil(this.rows / 64) * 512), tilesX: Math.ceil(this.stride / 64), width: this.stride, height: this.rows }; }
  dispose() { this.setAnimationLoop(null); this.workers.forEach(w => w.terminate()); this.simplifier?.terminate(); }
}
