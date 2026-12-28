// PaoRender core: tiled, multithreaded, SIMD visibility-buffer rasteriser that spends its work where
// the picture changes. Order of a frame: vertices -> triangle setup/binning -> shadow tiles -> screen tiles.
#include <wasm_simd128.h>
#include <stdint.h>
typedef uint32_t u32; typedef uint64_t u64; typedef float f32; typedef v128_t v4;
#define TILE 64
#define ST 72                                          // tile buffer stride: 4 px apron left/right, 1 row above/below
#define AT(x, y) (((y) + 1)*ST + (x) + 4)
#define TJOB 256
#define MAXT 32
#define MAXS 4                                          // lights with shadows
#define LISTN 131072
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define INL static inline __attribute__((always_inline))
#define add wasm_f32x4_add
#define sub wasm_f32x4_sub
#define mul wasm_f32x4_mul
#define dvd wasm_f32x4_div
#define vmin wasm_f32x4_pmin
#define vmax wasm_f32x4_pmax
#define sqr wasm_f32x4_sqrt
#define S(x) wasm_f32x4_splat(x)
#define sel wasm_v128_bitselect

typedef struct { u32 W, H, stride, rows, tx, ty, nV, nVJ, nTJ; f32 p00, p11, p02, p12, near;
  u32 draws, vjobs, tjobs, verts, tris, chunks, cap, heads, hashes, thash, shadow; } View;   // 25 words
typedef struct { // mirrored by lib/paorender.js
  u32 seq, jobV, jobT, jobS, jobTile, bar[3], done, refined, lowqLeft;         // 0..10
  u32 nThreads, reuse, still, quota, debug, sdirtyAny;                         // 11..16
  u32 adaptive, aa, bg; f32 thr, amb[3]; u32 nLights, nS, ssize; f32 texk; u32 unused[14]; // 17..41 (hashed)
  f32 relax; u32 lights, smap, smin, smax, sdirty, bhash, bbb, lowq, touched, color, tslot;           // 42..53
  u32 env, tone; f32 expo; u32 bgenv; f32 bgint, v2w[9], envint;               // 54..68 (hashed)
  View v[2];                                                                   // 69.. (screen, shadow)
  u32 samples[MAXT], covered[MAXT], tilesDrawn[MAXT], blocks[MAXT], overflow, pixels[MAXT]; // 119..
  u32 sig, slo, shi, tkey[2], seat, assets, nAssets, jobA, rev, dfg, shadows; f32 before; u32 big, small, bigw, bigdirty, bigall, jobC, jobU, bar3, bar4;                                                   // 280.. per-pixel signatures, changed shadow depths
} Frame;
typedef struct { // 64 words, all hashed except moving
  f32 mv[12], nm[9];
  u32 pos, nrm, uv, idx, group, vbase, groupBase;   // 21..27
  f32 col[3], rough, metal, emi[3];                 // 28..35
  u32 tex, side, flip, recv;                        // 36..39
  f32 uvx[4], opacity; u32 lmask, dw, moving;       // 40..47
  u32 ntex, rtex, mtex, aotex, etex; f32 nsx, nsy, aoint; u32 unlit, nospec, version, detail, facet; f32 atest; u32 pad[2];  // 48..63
} Draw;
typedef struct { u32 type; f32 p[3], c[3], cut, dir[3], outer, inner, decay; u32 shadow, pad; } Light;   // type 0 sun, 1 point, 2 sky, 3 spot; shadow: 1 + index
typedef struct {                                       // one light's square of the shadow map
  f32 M[16], rad, strength, nb; u32 size, persp;        // view space -> texels, 2 - depth, w; everything that changes the picture
  f32 zb, b, bl, near, far, eps, reach; u32 w, h;       // point lights: depth = zb + b/distance. eps: how much that may differ between samples. reach: how far they lie, in texels
  u32 ox, oy, map, mn, mx, dirty, lo, hi, pad[2];       // where the map is, and the pointers to its corner
} Shadow;                                              // 40 words, 30 hashed. persp: 0 sun, 1 spot, 2 point (six faces, 3 x 2; M gives the direction from the light)
#define SHADOWS ((const Shadow *)F.shadows)
typedef struct { f32 sx, sy, iw, w, vx, vy, vz, u, nx, ny, nz, v; } Vert;
typedef struct {
  u32 v[3], draw;
  f32 A[3], B[3], cx[3], cy[3]; u32 incl[3];
  f32 x0, y0, iw0, iwA, iwB, q1A, q1B, q2A, q2B;
  short minx, maxx, miny, maxy, ax0, ax1, ay0, ay1; // pixel centres / any overlap
  u32 group, flat; f32 nsgn; u32 h;
} Tri;                                              // 144 bytes
typedef struct { u32 first, count, draw, slot; } Job;
typedef struct { u32 next, n, e[30]; } Chunk;
typedef struct { u64 key; u32 n, pad; } Kept;
typedef struct { u32 w, h, levels, clamp, bytes, off[15], cell[15]; } Tex;   // bytes: 1 = RGBA8 data map, 0 = linear colour, 15 bits per channel
typedef struct { u32 levels; f32 maxmip; u32 ptr[16], size[16]; } Env;  // octahedral maps, float RGBA, 1 texel border

static Frame F;
__attribute__((export_name("frame_ptr"))) Frame *frame_ptr(void) { return &F; }
#define VERTS ((Vert *)F.v[0].verts)
#define DRAWS ((Draw *)F.v[0].draws)

typedef struct {
  _Alignas(16) u32 id[ST*66]; _Alignas(16) f32 iw[ST*66]; _Alignas(16) f32 iwSave[ST*66];
  _Alignas(16) u32 ids[TILE*TILE][4]; _Alignas(16) f32 iws[TILE*TILE][4];
  _Alignas(16) u32 src[TILE*TILE], dst[TILE*TILE];
  v4 eacc[TILE*TILE], bb[64][MAXS*2], eb[64][MAXS*2]; u64 want[64], out[64], full, sd, se; int opaque; unsigned short epos[TILE*TILE];
  u64 em[64], sf[64]; f32 hiz[64], hizSave[64], thr;
  f32 slo[MAXS], shi[MAXS]; u32 samples, covered, blocks, pixels, lastid, lastg; int ox, oy, curb, shadow;
  u32 list[LISTN], order[LISTN/16];
} TileCtx;
typedef struct { unsigned short x0, y0, x1, y1; f32 z0, z1; } Look;          // a box of the shadow map (8 texel units) and the depths compared there
typedef struct { Look px[MAXS], edge[MAXS]; u32 mode, pad; u64 th; } Block;   // what an 8x8 block remembers: where it looks in the shadow map, how it was shaded, its glass
static _Alignas(16) TileCtx ctxs[MAXT];
INL f32 fmn(f32 a, f32 b) { return a < b ? a : b; }
INL f32 fmx(f32 a, f32 b) { return a > b ? a : b; }
INL u64 mix(u64 h, u64 v) { h ^= v; h *= 0x9E3779B97F4A7C15ull; return h ^ (h >> 29); }
static u64 hashw(u64 h, const u32 *p, int n) { for (int i = 0; i < n; i++) h = mix(h, p[i]); return h; }

static void barrier(u32 *k) {
  u32 n = __atomic_add_fetch(k, 1, __ATOMIC_SEQ_CST);
  if (n == F.nThreads) { __builtin_wasm_memory_atomic_notify((int *)k, MAXT); return; }
  for (int i = 0; i < 4000; i++) if (__atomic_load_n(k, __ATOMIC_SEQ_CST) == F.nThreads) return;
  while ((n = __atomic_load_n(k, __ATOMIC_SEQ_CST)) != F.nThreads)
    __builtin_wasm_memory_atomic_wait32((int *)k, n, -1);
}


// ---------- geometry ----------
INL void project(const View *w, Vert *o) {
  o->w = -o->vz;
  if (o->w < w->near) { o->iw = 0; return; }
  f32 iw = 1.f / o->w;
  o->iw = iw;
  o->sx = ((w->p00 * o->vx + w->p02 * o->vz) * iw * .5f + .5f) * w->W;
  o->sy = (.5f - (w->p11 * o->vy + w->p12 * o->vz) * iw * .5f) * w->H;
}
INL void shadow_project(const Draw *d, Vert *o) {
  if (o->w < d->nm[4]) { o->iw = 0; return; }
  f32 q = 1.f/o->w; o->sx = o->vx*q + d->nm[5]; o->sy = o->vy*q + d->nm[6]; o->iw = o->vz*q;
}
static void vertex_job(const View *w, const Job *j) {
  const Draw *d = (Draw *)w->draws + j->draw; Vert *o = (Vert *)w->verts + d->vbase + j->first;
  const f32 *p = (f32 *)d->pos + j->first * 3, *n = (f32 *)d->nrm + j->first * 3, *t = d->uv ? (f32 *)d->uv + j->first * 2 : 0;
  const f32 *m = d->mv, *k = d->nm;
  if (w->shadow) {                                      // mv maps straight to (texel x, texel y, 2 - depth), k[0..3] to w; k[4] near plane of a spot light, k[5..7] its square
    for (u32 i = 0; i < j->count; i++, o++, p += 3) {
      f32 x = m[0]*p[0] + m[3]*p[1] + m[6]*p[2] + m[9], y = m[1]*p[0] + m[4]*p[1] + m[7]*p[2] + m[10], z = m[2]*p[0] + m[5]*p[1] + m[8]*p[2] + m[11];
      if (k[4] > 0) { o->vx = x; o->vy = y; o->vz = z; o->w = k[0]*p[0] + k[1]*p[1] + k[2]*p[2] + k[3]; shadow_project(d, o); }
      else { o->sx = x + k[5]; o->sy = y + k[6]; o->iw = z; o->w = 1; }
      if (t) { o->u = t[0]*d->uvx[0] + d->uvx[2]; o->v = t[1]*d->uvx[1] + d->uvx[3]; t += 2; }
    }
    return;
  }
  for (u32 i = 0; i < j->count; i++, o++, p += 3, n += 3) {
    o->vx = m[0]*p[0] + m[3]*p[1] + m[6]*p[2] + m[9];
    o->vy = m[1]*p[0] + m[4]*p[1] + m[7]*p[2] + m[10];
    o->vz = m[2]*p[0] + m[5]*p[1] + m[8]*p[2] + m[11];
    f32 x = k[0]*n[0] + k[3]*n[1] + k[6]*n[2], y = k[1]*n[0] + k[4]*n[1] + k[7]*n[2], z = k[2]*n[0] + k[5]*n[1] + k[8]*n[2];
    f32 l = 1.f / __builtin_sqrtf(x*x + y*y + z*z + 1e-30f);
    o->nx = x*l; o->ny = y*l; o->nz = z*l;
    if (t) { o->u = t[0]*d->uvx[0] + d->uvx[2]; o->v = t[1]*d->uvx[1] + d->uvx[3]; t += 2; } else o->u = o->v = 0;
    project(w, o);
  }
}
typedef struct { Chunk *base; u32 used, *heads; u64 *hash; } Bins;
INL void bin_push(const View *w, Bins *b, u32 tile, u32 id, u32 h) {
  u32 c = b->heads[tile];
  if (!c || b->base[c].n == 30) {
    if (b->used >= w->cap) { F.overflow = 1; return; }
    u32 k = b->used++; b->base[k].next = c; b->base[k].n = 0; b->heads[tile] = c = k;
  }
  b->base[c].e[b->base[c].n++] = id; b->hash[tile] += mix(h, id);
}
INL int outside(const Tri *t, f32 X, f32 Y, f32 n) {    // box [X,X+n]x[Y,Y+n] entirely off one edge?
  for (int i = 0; i < 3; i++) {
    f32 a = t->A[i], b = t->B[i], e = a*(X - t->cx[i]) + b*(Y - t->cy[i]);
    if (e + fmx(a*n, 0) + fmx(b*n, 0) < -1e-5f*(__builtin_fabsf(e) + 1)) return 1;
  }
  return 0;
}
INL void bin_tri(const View *w, Bins *bins, const Tri *t, u32 id) {
  int aa = F.aa && !w->shadow;
  int m = aa, mx = w->tx - 1, my = w->ty - 1;            // with AA a tile also needs its 1 px surroundings
  int tx0 = aa ? t->ax0 - m : t->minx, tx1 = aa ? t->ax1 + m : t->maxx, ty0 = aa ? t->ay0 - m : t->miny, ty1 = aa ? t->ay1 + m : t->maxy;
  tx0 = tx0 < 0 ? 0 : tx0 / TILE; ty0 = ty0 < 0 ? 0 : ty0 / TILE; tx1 /= TILE; ty1 /= TILE;
  if (tx1 > mx) tx1 = mx;
  if (ty1 > my) ty1 = my;
  int big = (tx1-tx0+1)*(ty1-ty0+1) > 2;
  for (int ty = ty0; ty <= ty1; ty++) for (int tx = tx0; tx <= tx1; tx++)
    if (!big || !outside(t, tx*TILE - m, ty*TILE - m, TILE + 2*m)) bin_push(w, bins, ty*w->tx + tx, id + 1, t->h);
}
static int emit(const View *w, Tri *t, u32 a, u32 b, u32 c, const Draw *d, u32 di, u32 group, u32 id, Bins *bins, u64 h) {
  const Vert *V = (Vert *)w->verts, *p0 = V + a, *p1 = V + b, *p2 = V + c;
  f32 area = (p1->sx - p0->sx)*(p2->sy - p0->sy) - (p2->sx - p0->sx)*(p1->sy - p0->sy);
  int front = (area < 0) ^ d->flip;                    // screen y points down
  if (!(area != 0) || (!front && d->side == 0) || (front && d->side == 1)) return 0;
  if (area < 0) { const Vert *q = p1; p1 = p2; p2 = q; u32 z = b; b = c; c = z; area = -area; }
  f32 lx = fmn(p0->sx, fmn(p1->sx, p2->sx)), hx = fmx(p0->sx, fmx(p1->sx, p2->sx));
  f32 ly = fmn(p0->sy, fmn(p1->sy, p2->sy)), hy = fmx(p0->sy, fmx(p1->sy, p2->sy));
  f32 X0 = 0, Y0 = 0, X1 = w->W, Y1 = w->H; if (w->shadow) { X0 = d->nm[5]; Y0 = d->nm[6]; X1 = X0 + d->nm[7]; Y1 = Y0 + d->nm[7]; }
  if (hx < X0 || hy < Y0 || lx >= X1 || ly >= Y1) return 0;
  lx = fmx(lx, X0); ly = fmx(ly, Y0); hx = fmn(hx, X1); hy = fmn(hy, Y1);
  int x0 = (int)__builtin_ceilf(lx - .5f), x1 = (int)__builtin_floorf(hx - .5f), y0 = (int)__builtin_ceilf(ly - .5f), y1 = (int)__builtin_floorf(hy - .5f);
  int aa = F.aa && !w->shadow;
  if (!aa && (x0 > x1 || y0 > y1)) return 0;
  t->v[0] = a; t->v[1] = b; t->v[2] = c; t->draw = di; t->group = group;
  t->minx = x0; t->maxx = x1; t->miny = y0; t->maxy = y1;
  t->ax0 = (int)lx; t->ax1 = (int)hx; t->ay0 = (int)ly; t->ay1 = (int)hy;
  const Vert *e[4] = { p1, p2, p0, p1 };
  for (int i = 0; i < 3; i++) {                        // edge i is opposite vertex i; canonical anchor => watertight
    const Vert *s = e[i], *q = e[i+1];
    int fwd = s->sx < q->sx || (s->sx == q->sx && s->sy < q->sy);
    t->A[i] = s->sy - q->sy; t->B[i] = q->sx - s->sx;
    t->cx[i] = fwd ? s->sx : q->sx; t->cy[i] = fwd ? s->sy : q->sy; t->incl[i] = fwd ? ~0u : 0;
  }
  f32 ia = 1.f / area, a1 = t->A[1]*ia, b1 = t->B[1]*ia, a2 = t->A[2]*ia, b2 = t->B[2]*ia;
  t->x0 = p0->sx; t->y0 = p0->sy; t->iw0 = p0->iw;
  t->iwA = a1*(p1->iw - p0->iw) + a2*(p2->iw - p0->iw); t->iwB = b1*(p1->iw - p0->iw) + b2*(p2->iw - p0->iw);
  t->q1A = a1*p1->iw; t->q1B = b1*p1->iw; t->q2A = a2*p2->iw; t->q2B = b2*p2->iw;
  t->nsgn = (d->side == 2 && !front) || d->side == 1 ? -1.f : 1.f;
  f32 n1 = p0->nx*p1->nx + p0->ny*p1->ny + p0->nz*p1->nz, n2 = p0->nx*p2->nx + p0->ny*p2->ny + p0->nz*p2->nz;
  t->flat = n1 > .999999f && n2 > .999999f; t->group |= d->atest > 0 ? 0x80000000u : 0;   // top bit: has cut-outs
  t->h = (u32)(mix(h, id) >> 16);
  bin_tri(w, bins, t, id); return 1;
}
static void lerpv(const View *w, const Draw *d, Vert *o, const Vert *a, const Vert *b) {
  f32 near = w->shadow ? d->nm[4] : w->near, t = (near - a->w) / (b->w - a->w);
#define L(f) o->f = a->f + t*(b->f - a->f)
  L(vx); L(vy); L(u); L(v); if (w->shadow) { L(vz); o->w = near*1.000001f; shadow_project(d, o); return; } L(nx); L(ny); L(nz);
#undef L
  o->vz = -w->near * 1.000001f; project(w, o);
}
static void tri_job(const View *w, const Job *j, Bins *bins, u64 h) {
  const Draw *d = (Draw *)w->draws + j->draw; const Vert *V = (Vert *)w->verts;
  const u32 *ix = (u32 *)d->idx + j->first*3, *g = (u32 *)d->group + j->first;
  u32 slot = j->slot, xv = w->nV + slot; Tri *T = (Tri *)w->tris;
  h = hashw(hashw(h, (u32 *)d, 47), &d->ntex, 16);
  if (!w->shadow) for (u32 i = 0; i < F.nLights; i++) if (i >= 31 || d->lmask >> i & 1) { const Light *l = (Light *)F.lights + i; h = hashw(h, (u32 *)l, 16); if (l->shadow && d->recv) h = hashw(h, (u32 *)(SHADOWS + l->shadow - 1), 30); }
  // Same object, camera, lights and place as when these slots were filled? Then the triangles are still there; only list them.
  Kept *K = (Kept *)F.tkey[w->shadow] + slot/TJOB; u64 key = mix(mix(mix(mix(h, (u64)j->first << 32 | j->count), (u64)j->draw << 32 | slot), (u64)w->nV << 32 | w->W), (u64)w->H << 32 | F.aa) | 2;
  if (F.reuse && K->key == key) { for (u32 i = 0; i < K->n; i++) bin_tri(w, bins, T + slot + i, slot + i); return; }
  if (K->key == 1) K[-1].key = 0;                       // was the overflow half of the job before it
  K->key = 0;
  for (u32 i = 0; i < j->count; i++, ix += 3) {
    u32 v[3] = { ix[0] + d->vbase, ix[1] + d->vbase, ix[2] + d->vbase };
    int in = (V[v[0]].iw > 0) + (V[v[1]].iw > 0) + (V[v[2]].iw > 0);
    if (!in || (w->shadow && in < 3 && !(d->nm[4] > 0))) continue;
    u32 gr = d->groupBase + g[i];
    if (in == 3) { slot += emit(w, T + slot, v[0], v[1], v[2], d, j->draw, gr, slot, bins, h); continue; }
    u32 poly[4]; int n = 0;                             // near-plane clip
    for (int e = 0; e < 3; e++) {
      u32 a = v[e], b = v[(e+1) % 3]; int ia = V[a].iw > 0, ib = V[b].iw > 0;
      if (ia) poly[n++] = a;
      if (ia != ib) { lerpv(w, d, (Vert *)V + xv, ia ? V+b : V+a, ia ? V+a : V+b); poly[n++] = xv++; }
    }
    for (int k = 2; k < n; k++) slot += emit(w, T + slot, poly[0], poly[k-1], poly[k], d, j->draw, gr, slot, bins, h);
  }
  K->n = slot - j->slot; K->key = key; if (K->n > TJOB) K[1].key = 1;
}

// ---------- visibility ----------
// Cut-outs (alphaTest). One setup per triangle: texture coordinates as straight lines on screen, mip level, limit.
typedef struct { const Tri *t; const Tex *x; f32 x0, y0, w0, wA, wB, u0, uA, uB, v0, vA, vB, f, lim; int l; } Cut;
static void cut_setup(Cut *q, int shadow, const Tri *t);
static v4 solid4(const Cut *q, v4 px, v4 py);
static int cut_box(const Cut *q, f32 X, f32 Y, f32 w, f32 h);   // 1 all solid, 0 all hole, -1 mixed
INL v4 edge4(const Tri *t, int i, v4 px, f32 py) {
  v4 e = add(mul(S(t->A[i]), sub(px, S(t->cx[i]))), S(t->B[i]*(py - t->cy[i])));
  return wasm_v128_or(wasm_f32x4_gt(e, S(0)), wasm_v128_and(wasm_f32x4_eq(e, S(0)), wasm_u32x4_splat(t->incl[i])));
}
INL v4 inside(const Tri *t, v4 px, f32 py) { return wasm_v128_and(edge4(t,0,px,py), wasm_v128_and(edge4(t,1,px,py), edge4(t,2,px,py))); }
INL v4 depth4(const Tri *t, v4 px, f32 py) { return add(S(t->iw0 + t->iwB*(py - t->y0)), mul(S(t->iwA), sub(px, S(t->x0)))); }
INL int span(TileCtx *c, const Tri *t, u32 id, int x, int y, int full, const Cut *cut) {   // tile-local, x multiple of 4
  int o = AT(x, y); f32 fy = c->oy + y + .5f;
  v4 px = add(S(c->ox + x + .5f), wasm_f32x4_const(0,1,2,3)), z = depth4(t, px, fy), old = wasm_v128_load(c->iw + o);
  v4 oid = wasm_v128_load(c->id + o), nid = wasm_u32x4_splat(id), m = wasm_v128_or(wasm_f32x4_gt(z, old), wasm_v128_and(wasm_f32x4_eq(z, old), wasm_u32x4_gt(nid, oid)));
  if (!wasm_v128_any_true(m)) return 0;
  if (!full) m = wasm_v128_and(m, inside(t, px, fy));
  if (!wasm_v128_any_true(m)) return 0;
  if (cut) { m = wasm_v128_and(m, solid4(cut, px, S(fy))); if (!wasm_v128_any_true(m)) return 0; }
  wasm_v128_store(c->iw + o, sel(z, old, m));
  wasm_v128_store(c->id + o, sel(nid, oid, m));
  return 1;
}
INL u64 boxmask(int x0, int x1, int y0, int y1) {       // 8x8-block mask of a tile-local pixel box
  x0 = CLAMP(x0, 0, 63) >> 3; x1 = CLAMP(x1, 0, 63) >> 3; y0 = CLAMP(y0, 0, 63) >> 3; y1 = CLAMP(y1, 0, 63) >> 3;
  u64 r = (0xffull >> (7 - (x1 - x0))) << x0, m = 0; for (int y = y0; y <= y1; y++) m |= r << (y*8);
  return m;
}
INL u64 trimask(const TileCtx *c, const Tri *t) { return boxmask(t->ax0-1-c->ox, t->ax1+1-c->ox, t->ay0-1-c->oy, t->ay1+1-c->oy); }
static void raster(TileCtx *c, const Tri *t, u32 id, u64 mask, int ring) {
  int x0 = t->minx - c->ox, x1 = t->maxx - c->ox, y0 = t->miny - c->oy, y1 = t->maxy - c->oy, r = ring;
  if (x0 > x1 || y0 > y1 || x1 < -r || y1 < -r || x0 > 63+r || y0 > 63+r) return;
  if (~mask && !(mask & boxmask(x0-1, x1+1, y0-1, y1+1))) return;
  if (x0 < -r) x0 = -r;
  if (y0 < -r) y0 = -r;
  if (x1 > 63+r) x1 = 63+r;
  if (y1 > 63+r) y1 = 63+r;
  Cut cs; const Cut *cut = 0; if (t->group >> 31) { cut_setup(&cs, c->shadow, t); cut = &cs; }
  if (x1 - x0 < 12 && y1 - y0 < 12) {
    if (cut) { int k = cut_box(cut, c->ox + (x0 & ~3) + .5f, c->oy + y0 + .5f, (x1 | 3) - (x0 & ~3), y1 - y0); if (!k) return; if (k > 0) cut = 0; }
    for (int y = y0; y <= y1; y++) for (int x = x0 & ~3; x <= x1; x += 4) span(c, t, id, x, y, 0, cut);
    return;
  }
  if (r) {
    if (y0 < 0) for (int x = x0 & ~3; x <= x1; x += 4) span(c, t, id, x, -1, 0, cut);
    if (y1 > 63) for (int x = x0 & ~3; x <= x1; x += 4) span(c, t, id, x, 64, 0, cut);
    if (x0 < 0) for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < 64; y++) span(c, t, id, -4, y, 0, cut);
    if (x1 > 63) for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < 64; y++) span(c, t, id, 64, y, 0, cut);
    x0 = CLAMP(x0, 0, 63); x1 = CLAMP(x1, 0, 63); y0 = CLAMP(y0, 0, 63); y1 = CLAMP(y1, 0, 63);
  }
  for (int by = y0 >> 3; by <= y1 >> 3; by++) for (int bx = x0 >> 3; bx <= x1 >> 3; bx++) {
    if (!(mask >> (by*8 + bx) & 1)) continue;
    f32 X = c->ox + bx*8 + .5f, Y = c->oy + by*8 + .5f; int full = 1, out = 0;
    f32 mz = t->iw0 + t->iwA*(X + (t->iwA > 0 ? 7 : 0) - t->x0) + t->iwB*(Y + (t->iwB > 0 ? 7 : 0) - t->y0);
    if (mz * 1.00001f < c->hiz[by*8 + bx]) continue;
    for (int i = 0; i < 3; i++) {
      f32 a = t->A[i], b = t->B[i], e = a*(X - t->cx[i]) + b*(Y - t->cy[i]);
      f32 hi = e + fmx(a*7, 0) + fmx(b*7, 0), lo = e + fmn(a*7, 0) + fmn(b*7, 0), eps = 1e-5f*(__builtin_fabsf(e) + 1);
      out |= hi < -eps; full &= lo > eps;
    }
    if (out) continue;
    const Cut *here = cut; if (cut) { int k = cut_box(cut, X, Y, 7, 7); if (!k) continue; if (k > 0) here = 0; }
    int hit = 0;
    for (int y = by*8; y < by*8 + 8; y++) { hit |= span(c, t, id, bx*8, y, full, here); hit |= span(c, t, id, bx*8 + 4, y, full, here); }
    if (hit) {                                          // blocks fill up from several pieces, so any hit can raise the floor
      v4 m = S(1e30f);
      for (int y = by*8; y < by*8 + 8; y++) m = vmin(m, vmin(wasm_v128_load(c->iw + AT(bx*8, y)), wasm_v128_load(c->iw + AT(bx*8 + 4, y))));
      f32 q[4]; wasm_v128_store(q, m); c->hiz[by*8 + bx] = fmn(fmn(q[0], q[1]), fmn(q[2], q[3]));
    }
  }
}

// ---------- shadow map ----------
INL f32 hmin(v4 v) { f32 q[4]; wasm_v128_store(q, v); return fmn(fmn(q[0],q[1]),fmn(q[2],q[3])); }
INL f32 hmax(v4 v) { f32 q[4]; wasm_v128_store(q, v); return fmx(fmx(q[0],q[1]),fmx(q[2],q[3])); }
static u32 fill_list(const View *w, TileCtx *c, u32 ti, u32 *trans) {   // opaque ids from the front, transparent from the back
  u32 n = 0, m = LISTN, nT = w->tx*w->ty, *heads = (u32 *)w->heads, lim = w->shadow ? ~0u : F.tslot;
  u32 from[MAXT + 1], k = 0, most = 0; from[0] = 0;
  for (u32 t = 0; t < F.nThreads; t++) {                // each thread listed its triangles near to far, newest chunk first
    const Chunk *base = (Chunk *)w->chunks + t*w->cap;
    for (u32 i = heads[t*nT + ti]; i && k < LISTN/16; i = base[i].next) c->order[k++] = i;
    from[t + 1] = k; if (k - from[t] > most) most = k - from[t];
  }
  for (u32 q = 1; q <= most; q++) for (u32 t = 0; t < F.nThreads; t++) {   // take turns, so the whole list runs roughly near to far
    if (from[t] + q > from[t + 1]) continue;
    const Chunk *h = (Chunk *)w->chunks + t*w->cap + c->order[from[t + 1] - q];
    if (n + 32 > m) { F.overflow = 1; break; }
    for (u32 i = 0; i < h->n; i++) { u32 e = h->e[i]; if (e > lim) c->list[--m] = e; else c->list[n++] = e; }
  }
  *trans = m; return n;
}
INL u64 tile_hash(const View *w, u32 ti, u64 h) { for (u32 t = 0; t < F.nThreads; t++) h += ((u64 *)w->thash)[t*w->tx*w->ty + ti]; return h; }
static void shadow_tile(u32 ti, TileCtx *c) {
  const View *w = &F.v[1]; u32 sb = F.ssize >> 3, tx = ti % w->tx, ty = ti / w->tx, m; unsigned char *dirty = (unsigned char *)F.sdirty;
  u64 h = tile_hash(w, ti, 77 + F.ssize), *old = (u64 *)w->hashes + ti;
  for (int y = 0; y < 8; y++) __builtin_memset(dirty + (ty*8 + y)*sb + tx*8, 0, 8);
  if (F.reuse && *old == h) return;
  *old = h; c->shadow = 1; c->ox = tx*TILE; c->oy = ty*TILE;
  __builtin_memset(c->iw, 0, sizeof c->iw); __builtin_memset(c->hiz, 0, sizeof c->hiz);
  u32 n = fill_list(w, c, ti, &m);
  for (u32 i = 0; i < n; i++) raster(c, (Tri *)w->tris + c->list[i] - 1, 1, ~0ull, 0);
  for (int by = 0; by < 8; by++) for (int bx = 0; bx < 8; bx++) {
    f32 *map = (f32 *)F.smap + (c->oy + by*8)*F.ssize + c->ox + bx*8; v4 df = wasm_i32x4_splat(0), mn = S(1e30f), mx = S(0), lo = S(1e30f), hi = S(-1e30f);
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x += 4) {
      v4 a = wasm_v128_load(c->iw + AT(bx*8 + x, by*8 + y)), was = wasm_v128_load(map + y*F.ssize + x), ne = wasm_f32x4_ne(a, was); df = wasm_v128_or(df, ne);
      lo = vmin(lo, sel(vmin(a, was), lo, ne)); hi = vmax(hi, sel(vmax(a, was), hi, ne));
      wasm_v128_store(map + y*F.ssize + x, a); mn = vmin(mn, a); mx = vmax(mx, a);
    }
    if (!wasm_v128_any_true(df)) continue;
    u32 b = (ty*8 + by)*sb + tx*8 + bx; dirty[b] = 1; F.sdirtyAny = 1; ((f32 *)F.slo)[b] = hmin(lo); ((f32 *)F.shi)[b] = hmax(hi); ((f32 *)F.smin)[b] = hmin(mn); ((f32 *)F.smax)[b] = hmax(mx);
  }
}
// -1 mixed, 0 dark, 1 lit: is every receiver depth in [dmin,dmax] on the same side of the map over this texel box?
INL int shadow_box(const Shadow *s, f32 x0, f32 y0, f32 x1, f32 y1, f32 dmin, f32 dmax) {
  int m = s->w - 1, mh = s->h - 1, sb = F.ssize >> 3, a = CLAMP((int)x0, 0, m) >> 3, b = CLAMP((int)x1, 0, m) >> 3, e = CLAMP((int)y0, 0, mh) >> 3, g = CLAMP((int)y1, 0, mh) >> 3;
  if (s->eps) { dmin = s->zb + (dmin - s->zb)*(1 - s->eps); dmax = s->zb + (dmax - s->zb)*(1 + s->eps); }
  if ((b-a+1)*(g-e+1) > 64) return -1;
  int lit = 1, dark = 1;
  for (int y = e; y <= g; y++) for (int x = a; x <= b; x++) { lit &= ((f32 *)s->mx)[y*sb + x] <= dmin; dark &= ((f32 *)s->mn)[y*sb + x] > dmax; if (!lit && !dark) return -1; }
  return lit;
}
static const signed char T17[17][2] = {{-2,-2},{0,-2},{2,-2},{-1,-1},{0,-1},{1,-1},{-2,0},{-1,0},{0,0},{1,0},{2,0},{-1,1},{0,1},{1,1},{-2,2},{0,2},{2,2}};
static f32 pcf(const Shadow *s, f32 x, f32 y, f32 d) {                   // three.js PCFShadowMap, 17 taps
  f32 r = s->rad; int q = shadow_box(s, x - r, y - r, x + r, y + r, d, d), n = 0, m = s->size - 1; if (q >= 0) return q;
  for (int i = 0; i < 17; i++) {
    int X = (int)(x + T17[i][0]*.5f*r), Y = (int)(y + T17[i][1]*.5f*r); X = CLAMP(X, 0, m); Y = CLAMP(Y, 0, m);
    n += ((f32 *)s->map)[Y*F.ssize + X] <= d;
  }
  return n / 17.f;
}
// Since r182: five bilinear samples on a disk, turned per pixel by a fixed noise pattern
static const f32 G5[5][2] = { {.31622777f, 0}, {-.40387357f, .36998127f}, {.06181932f, -.70439930f}, {.50905647f, .66397403f}, {-.93418124f, -.16524351f} };
static f32 pcf5(const Shadow *s, f32 x, f32 y, f32 d, f32 fx, f32 fy) {
  f32 r = s->rad; int q = shadow_box(s, x - r - 1, y - r - 1, x + r + 1, y + r + 1, d, d), m = s->size - 1; if (q >= 0) return q;
  fx = __builtin_floorf(fx) + .5f; fy = F.v[0].H - (__builtin_floorf(fy) + .5f);
  f32 n = fx*.06711056f + fy*.00583715f; n = 52.9829189f*(n - __builtin_floorf(n)); n -= __builtin_floorf(n);
  f32 a = (n - .5f)*6.28318531f, b = a*a, sn = -a*(1 - b*(1.f/6 - b*(1.f/120 - b*(1.f/5040 - b*(1.f/362880 - b*(1.f/39916800 - b/6227020800.f)))))), cs = -(1 - b*(.5f - b*(1.f/24 - b*(1.f/720 - b*(1.f/40320 - b*(1.f/3628800 - b*(1.f/479001600 - b/87178291200.f)))))));
  f32 sum = 0;
  for (int i = 0; i < 5; i++) {
    f32 u = x + (G5[i][0]*cs - G5[i][1]*sn)*r - .5f, v = y - (G5[i][0]*sn + G5[i][1]*cs)*r - .5f, iu = __builtin_floorf(u), iv = __builtin_floorf(v); u -= iu; v -= iv;
    int X = CLAMP((int)iu, 0, m), Y = CLAMP((int)iv, 0, m), X1 = CLAMP((int)iu + 1, 0, m), Y1 = CLAMP((int)iv + 1, 0, m); const f32 *p = (f32 *)s->map + Y*F.ssize, *q = (f32 *)s->map + Y1*F.ssize;
    sum += (1 - v)*((p[X] <= d)*(1 - u) + (p[X1] <= d)*u) + v*((q[X] <= d)*(1 - u) + (q[X1] <= d)*u);
  }
  return sum*.2f;
}
INL f32 noise1(f32 fx, f32 fy) {                        // the pattern three.js turns its samples by: -.5 .. .5
  fx = __builtin_floorf(fx) + .5f; fy = F.v[0].H - (__builtin_floorf(fy) + .5f);
  f32 n = fx*.06711056f + fy*.00583715f; n = 52.9829189f*(n - __builtin_floorf(n)); return n - __builtin_floorf(n) - .5f;
}
INL void turn(f32 a, f32 *sn, f32 *cs) {                // sine and cosine of a + half a turn
  f32 b = a*a; *sn = -a*(1 - b*(1.f/6 - b*(1.f/120 - b*(1.f/5040 - b*(1.f/362880 - b*(1.f/39916800 - b/6227020800.f)))))); *cs = -(1 - b*(.5f - b*(1.f/24 - b*(1.f/720 - b*(1.f/40320 - b*(1.f/3628800 - b*(1.f/479001600 - b/87178291200.f)))))));
}
// ---------- point lights: six faces. Face 2k looks along +axis k, 2k+1 along -axis k; its x and y are the next two axes.
INL void transpose(v4 *r);
INL int cube_face(const f32 *v, f32 *u, f32 *w) {       // u, w: -1 .. 1 on the face; returns it
  f32 x = __builtin_fabsf(v[0]), y = __builtin_fabsf(v[1]), z = __builtin_fabsf(v[2]); int k = x >= y && x >= z ? 0 : y >= z ? 1 : 2; f32 i = 1.f/fmx(__builtin_fabsf(v[k]), 1e-20f);
  *u = v[(k+1)%3]*i; *w = v[(k+2)%3]*i; return k*2 + (v[k] < 0);
}
INL f32 cube_texel(const Shadow *s, int f, int x, int y) {   // one step over an edge continues on the neighbouring face
  int n = s->size;
  if ((u32)x >= (u32)n || (u32)y >= (u32)n) {
    if ((u32)x >= (u32)n && (u32)y >= (u32)n) { x = CLAMP(x, 0, n - 1); y = CLAMP(y, 0, n - 1); }
    else { f32 v[3], a, b; v[f/2] = f & 1 ? -1 : 1; v[(f/2 + 1)%3] = (x + .5f)*2/n - 1; v[(f/2 + 2)%3] = (y + .5f)*2/n - 1; f = cube_face(v, &a, &b); x = CLAMP((int)((a*.5f + .5f)*n), 0, n - 1); y = CLAMP((int)((b*.5f + .5f)*n), 0, n - 1); }
  }
  return ((f32 *)s->map)[(f/3*n + y)*F.ssize + f%3*n + x];
}
static f32 pcf_cube(const Shadow *s, const f32 *v, f32 x, f32 y, f32 d, f32 fx, f32 fy, int filter5) {   // v: from the light to the point; x, y, d: where that is in the map
  int n = s->size; f32 e = s->reach, lx = x - (int)(x/n)*n, ly = y - (int)(y/n)*n;
  int in = lx > e && ly > e && lx < n - e && ly < n - e, home = 0; if (in) { f32 a, b; home = cube_face(v, &a, &b); int q = shadow_box(s, x - e, y - e, x + e, y + e, d, d); if (q >= 0) return q; }
  f32 D = __builtin_sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]), i = 1.f/D, g[3] = { v[0]*i, v[1]*i, v[2]*i }, sum = 0;
  if (!filter5) {                                       // before r182: nine nearest texels, true distances compared
    f32 o = s->rad*.5f/n, shrink = 1 - 1.f/n, edge = 1 - .75f/n; D += s->bl; if (D <= 1e-6f) return 1;
    if (in) {                                           // usual case: all on one face, eight of them at once
      int k = home/2; f32 sg = home & 1 ? -1.f : 1.f, w = g[(k+1)%3], z = g[(k+2)%3], bd = s->b/D, k2 = 2.f/n; const f32 *map = (f32 *)s->map + home/3*n*F.ssize + home%3*n; u32 hits = 0;
      const v4 pm = wasm_f32x4_const(-1,1,-1,1), pq = wasm_f32x4_const(-1,-1,1,1), half = S(.5f), nn = S(n), O = S(o);
      for (int h = 0; h < 3; h++) {
        v4 m, a, c; _Alignas(16) int at[4];
        if (h < 2) { m = dvd(S(shrink), S(g[k]*sg + (h ? o : -o))); a = mul(add(S(w), mul(pm, O)), m); c = mul(add(S(z), mul(pq, O)), m); } else { m = S(shrink/(g[k]*sg)); a = mul(S(w), m); c = mul(S(z), m); }
        v4 X = wasm_f32x4_floor(mul(add(mul(a, half), half), nn)), Y = wasm_f32x4_floor(mul(add(mul(c, half), half), nn)), cx = sub(mul(add(X, half), S(k2)), S(1)), cy = sub(mul(add(Y, half), S(k2)), S(1));
        v4 lim = add(S(s->zb), mul(S(bd), sqr(add(S(1), add(mul(cx, cx), mul(cy, cy))))));
        wasm_v128_store(at, wasm_i32x4_add(wasm_i32x4_mul(wasm_i32x4_trunc_sat_f32x4(Y), wasm_i32x4_splat(F.ssize)), wasm_i32x4_trunc_sat_f32x4(X)));
        u32 q = wasm_i32x4_bitmask(wasm_f32x4_le(wasm_f32x4_make(map[at[0]], map[at[1]], map[at[2]], map[at[3]]), lim)); hits += h < 2 ? __builtin_popcount(q) : q & 1;
      }
      return hits*(1.f/9);
    }
    for (int t = 0; t < 9; t++) {
      f32 q[3], a[3], m; for (int k = 0; k < 3; k++) q[k] = t == 8 ? g[k] : g[k] + (t >> k & 1 ? o : -o);
      for (int k = 0; k < 3; k++) a[k] = __builtin_fabsf(q[k]);
      m = fmx(a[0], fmx(a[1], a[2])); int k = a[2] >= edge*m ? 2 : a[0] >= edge*m ? 0 : 1; m = shrink/m; f32 tu = q[(k+1)%3]*m, tw = q[(k+2)%3]*m;
      int X = CLAMP((int)((tu*.5f + .5f)*n), 0, n - 1), Y = CLAMP((int)((tw*.5f + .5f)*n), 0, n - 1); f32 cx = (X + .5f)*2/n - 1, cy = (Y + .5f)*2/n - 1;
      sum += cube_texel(s, k*2 + (q[k] < 0), X, Y) <= s->zb + s->b*__builtin_sqrtf(1 + cx*cx + cy*cy)/D;
    }
    return sum/9;
  }
  f32 T[3], B[3], sn, cs, o = s->rad/n; turn(noise1(fx, fy)*6.28318531f, &sn, &cs);
  if (__builtin_fabsf(g[0]) > __builtin_fabsf(g[2])) { T[0] = -g[2]; T[1] = 0; T[2] = g[0]; } else { T[0] = 0; T[1] = g[2]; T[2] = -g[1]; }
  f32 l = 1.f/__builtin_sqrtf(T[0]*T[0] + T[1]*T[1] + T[2]*T[2]); for (int k = 0; k < 3; k++) T[k] *= l;
  for (int k = 0; k < 3; k++) B[k] = g[(k+1)%3]*T[(k+2)%3] - g[(k+2)%3]*T[(k+1)%3];
  int t0 = 0;
  if (in) {                                             // the first four at once
    static const _Alignas(16) f32 GX[4] = { .31622777f, -.40387357f, .06181932f, .50905647f }, GY[4] = { 0, .36998127f, -.70439930f, .66397403f };
    int k = home/2, k1 = (k+1)%3, k2 = (k+2)%3; const f32 *map = (f32 *)s->map + home/3*n*F.ssize + home%3*n; const v4 gx = wasm_v128_load(GX), gy = wasm_v128_load(GY), half = S(.5f), nn = S(n);
    v4 p = mul(sub(mul(gx, S(cs)), mul(gy, S(sn))), S(o)), r = mul(add(mul(gx, S(sn)), mul(gy, S(cs))), S(o)), m = dvd(S(1), wasm_f32x4_abs(add(S(g[k]), add(mul(S(T[k]), p), mul(S(B[k]), r)))));
    v4 u = sub(mul(add(mul(mul(add(S(g[k1]), add(mul(S(T[k1]), p), mul(S(B[k1]), r))), m), half), half), nn), half), w = sub(mul(add(mul(mul(add(S(g[k2]), add(mul(S(T[k2]), p), mul(S(B[k2]), r))), m), half), half), nn), half);
    v4 X = wasm_f32x4_floor(u), Y = wasm_f32x4_floor(w), c = F.rev >= 187 ? add(S(s->zb), mul(S(s->b*i), m)) : S(d), one = S(1), q[4]; u = sub(u, X); w = sub(w, Y); _Alignas(16) int at[4];
    wasm_v128_store(at, wasm_i32x4_add(wasm_i32x4_mul(wasm_i32x4_trunc_sat_f32x4(Y), wasm_i32x4_splat(F.ssize)), wasm_i32x4_trunc_sat_f32x4(X)));
    for (int j = 0; j < 4; j++) q[j] = wasm_i64x2_make(*(long long *)(map + at[j]), *(long long *)(map + at[j] + F.ssize));
    transpose(q); for (int j = 0; j < 4; j++) q[j] = wasm_v128_and(wasm_f32x4_le(q[j], c), one);
    v4 e0 = add(q[0], mul(u, sub(q[1], q[0]))), e1 = add(q[2], mul(u, sub(q[3], q[2]))); e0 = add(e0, mul(w, sub(e1, e0)));
    f32 h[4]; wasm_v128_store(h, e0); sum = h[0] + h[1] + h[2] + h[3]; t0 = 4;
  }
  for (int t = t0; t < 5; t++) {
    f32 p = (G5[t][0]*cs - G5[t][1]*sn)*o, r = (G5[t][0]*sn + G5[t][1]*cs)*o, q[3], u, w; for (int k = 0; k < 3; k++) q[k] = g[k] + T[k]*p + B[k]*r;
    int f = home; if (in) { int k = f/2; f32 m = 1.f/__builtin_fabsf(q[k]); u = q[(k+1)%3]*m; w = q[(k+2)%3]*m; } else f = cube_face(q, &u, &w);
    f32 c = F.rev >= 187 ? s->zb + s->b*i/__builtin_fabsf(q[f/2]) : d;   // since r187 each sample has its own depth
    u = (u*.5f + .5f)*n - .5f; w = (w*.5f + .5f)*n - .5f; f32 iu = __builtin_floorf(u), iw = __builtin_floorf(w); u -= iu; w -= iw; int X = iu, Y = iw;
    if (in) { const f32 *p = (f32 *)s->map + (f/3*n + Y)*F.ssize + f%3*n + X, *q = p + F.ssize; sum += (1 - w)*((p[0] <= c)*(1 - u) + (p[1] <= c)*u) + w*((q[0] <= c)*(1 - u) + (q[1] <= c)*u); continue; }
    sum += (1 - w)*((cube_texel(s, f, X, Y) <= c)*(1 - u) + (cube_texel(s, f, X + 1, Y) <= c)*u) + w*((cube_texel(s, f, X, Y + 1) <= c)*(1 - u) + (cube_texel(s, f, X + 1, Y + 1) <= c)*u);
  }
  return sum*.2f;
}
INL int shadow_moved(const TileCtx *c, const Shadow *s, f32 x0, f32 y0, f32 x1, f32 y1, f32 z0, f32 z1) {   // did any texel of this box cross a depth in [z0,z1]?
  int m = s->w - 1, mh = s->h - 1, sb = F.ssize >> 3; if (x1 < 0 || y1 < 0 || x0 > m + 1 || y0 > mh + 1) return 0;
  if (s->eps) { z0 = s->zb + (z0 - s->zb)*(1 - s->eps); z1 = s->zb + (z1 - s->zb)*(1 + s->eps); }
  int a = CLAMP((int)x0, 0, m) >> 3, b = CLAMP((int)x1, 0, m) >> 3, e = CLAMP((int)y0, 0, mh) >> 3, g = CLAMP((int)y1, 0, mh) >> 3, q = s - SHADOWS;
  if (!(z1 >= c->slo[q] && z0 < c->shi[q])) return 0;
  if (!a && !e && b == m >> 3 && g == mh >> 3) return 1;
  for (int y = e; y <= g; y++) for (int x = a; x <= b; x++) { int i = y*sb + x; if (((unsigned char *)s->dirty)[i] && z1 >= ((f32 *)s->lo)[i] && z0 < ((f32 *)s->hi)[i]) return 1; }
  return 0;
}
// ---------- shading ----------
typedef struct { v4 d[3], s[3], n[3], b[4], rough, seat[MAXS][3]; int smix, cone; } Lit;   // diffuse light (x albedo), specular+emissive
INL v4 dot3(const v4 *a, const v4 *b) { return add(add(mul(a[0], b[0]), mul(a[1], b[1])), mul(a[2], b[2])); }
INL void norm3(v4 *a) { v4 l = dvd(S(1), sqr(vmax(dot3(a, a), S(1e-30f)))); for (int i = 0; i < 3; i++) a[i] = mul(a[i], l); }
INL v4 sat(v4 x) { return vmin(vmax(x, S(0)), S(1)); }
INL v4 vabs(v4 x) { return wasm_f32x4_abs(x); }
INL v4 madd3(v4 a, v4 b1, v4 e1, v4 b2, v4 e2) { return add(a, add(mul(b1, e1), mul(b2, e2))); }
INL f32 log2a(f32 x) {
  union { f32 f; u32 u; } a = { x }; f32 e = (int)(a.u >> 23) - 127; a.u = (a.u & 0x7fffff) | 0x3f800000; f32 m = a.f;
  return e + (-1.7417939f + m*(2.8212026f + m*(-1.4699568f + m*(0.44717955f - 0.056570851f*m))));
}
INL v4 texel(const Tex *t, u32 base, u32 i) {
  if (t->bytes) return wasm_f32x4_convert_u32x4(wasm_u32x4_extend_low_u16x8(wasm_u16x8_extend_low_u8x16(wasm_v128_load32_zero((u32 *)base + i))));
  return wasm_f32x4_convert_u32x4(wasm_u32x4_load16x4((u64 *)base + i));
}
INL v4 bilin(const Tex *t, int l, f32 u, f32 v) {
  int w = t->w >> l, h = t->h >> l; if (w < 1) w = 1; if (h < 1) h = 1;
  if (!t->clamp) { u -= __builtin_floorf(u); v -= __builtin_floorf(v); }
  f32 x = u*w - .5f, y = v*h - .5f, fx = __builtin_floorf(x), fy = __builtin_floorf(y);
  int xi = (int)fx, yi = (int)fy, xj = xi + 1, yj = yi + 1; x -= fx; y -= fy;
  if (t->clamp) { xi = CLAMP(xi, 0, w-1); xj = CLAMP(xj, 0, w-1); yi = CLAMP(yi, 0, h-1); yj = CLAMP(yj, 0, h-1); }
  else { if (xi < 0) xi += w; if (yi < 0) yi += h; if (xi >= w) xi -= w; if (yi >= h) yi -= h; if (xj >= w) xj -= w; if (yj >= h) yj -= h; }
  u32 p = t->off[l]; v4 X = S(x), c = texel(t, p, yi*w + xi), e = texel(t, p, yj*w + xi);
  c = add(c, mul(X, sub(texel(t, p, yi*w + xj), c))); e = add(e, mul(X, sub(texel(t, p, yj*w + xj), e)));
  return add(c, mul(S(y), sub(e, c)));
}
INL f32 tscale(const Tex *t) { return t->bytes ? 1.f/255.f : 1.f/32767.f; }
INL v4 texlod(const Tex *t, f32 u, f32 v, f32 lod) {
  f32 mx = t->levels - 1; v4 r;
  if (!(lod > 0)) r = bilin(t, 0, u, v);
  else if (lod >= mx) r = bilin(t, t->levels - 1, u, v);
  else { int l = (int)lod; r = bilin(t, l, u, v); r = add(r, mul(S(lod - l), sub(bilin(t, l+1, u, v), r))); }
  return mul(r, S(tscale(t)));
}
static void cut_setup(Cut *q, int shadow, const Tri *t) {
  const View *w = &F.v[shadow]; const Draw *d = (Draw *)w->draws + t->draw; const Tex *tx = (Tex *)d->tex; const Vert *V = (Vert *)w->verts, *a = V + t->v[0], *b = V + t->v[1], *e = V + t->v[2];
  f32 wa = 1, k1 = 1, k2 = 1, g1 = 0, g2 = 0; if (shadow) { f32 wb = 1.f/b->w, we = 1.f/e->w; wa = 1.f/a->w; k1 = wb/b->iw; k2 = we/e->iw; g1 = (wb - wa)/b->iw; g2 = (we - wa)/e->iw; }   // the shadow map's iw is a depth, not 1/w
  f32 e1u = (b->u - a->u)*k1, e1v = (b->v - a->v)*k1, e2u = (e->u - a->u)*k2, e2v = (e->v - a->v)*k2;
  q->t = t; q->x = tx; q->x0 = t->x0; q->y0 = t->y0; q->w0 = shadow ? wa : t->iw0; q->wA = shadow ? t->q1A*g1 + t->q2A*g2 : t->iwA; q->wB = shadow ? t->q1B*g1 + t->q2B*g2 : t->iwB;
  q->u0 = a->u*q->w0; q->uA = a->u*q->wA + t->q1A*e1u + t->q2A*e2u; q->uB = a->u*q->wB + t->q1B*e1u + t->q2B*e2u;
  q->v0 = a->v*q->w0; q->vA = a->v*q->wA + t->q1A*e1v + t->q2A*e2v; q->vB = a->v*q->wB + t->q1B*e1v + t->q2B*e2v;
  // mip level from texel area / pixel area of the triangle
  f32 px2 = __builtin_fabsf((b->sx - a->sx)*(e->sy - a->sy) - (e->sx - a->sx)*(b->sy - a->sy)), rho = __builtin_fabsf((b->u - a->u)*(e->v - a->v) - (b->v - a->v)*(e->u - a->u))*tx->w*tx->h/fmx(px2, 1e-6f)*(shadow ? 1 : F.texk);
  f32 lod = rho > 1 ? fmn(.5f*log2a(rho), tx->levels - 1) : 0; if (lod < 0) lod = 0;
  q->l = (int)lod; q->f = lod - q->l; if (q->f <= .004f) q->f = 0;
  q->lim = d->atest/fmx(d->opacity, 1e-6f)*(tx->bytes ? 255.f : 32767.f);   // in stored units
}
INL v4 alpha4(const Tex *t, int l, v4 u, v4 v) {        // bilinear, opacity channel only
  int w = t->w >> l, h = t->h >> l; if (w < 1) w = 1; if (h < 1) h = 1;
  if (!t->clamp) { u = sub(u, wasm_f32x4_floor(u)); v = sub(v, wasm_f32x4_floor(v)); }
  v4 x = sub(mul(u, S(w)), S(.5f)), y = sub(mul(v, S(h)), S(.5f)), fx = wasm_f32x4_floor(x), fy = wasm_f32x4_floor(y); _Alignas(16) int xi[4], yi[4]; f32 c[4][4];
  wasm_v128_store(xi, wasm_i32x4_trunc_sat_f32x4(fx)); wasm_v128_store(yi, wasm_i32x4_trunc_sat_f32x4(fy)); x = sub(x, fx); y = sub(y, fy); u32 p = t->off[l];
  for (int i = 0; i < 4; i++) {
    int a = xi[i], b = yi[i], e = a + 1, g = b + 1;
    if (t->clamp) { a = CLAMP(a, 0, w-1); e = CLAMP(e, 0, w-1); b = CLAMP(b, 0, h-1); g = CLAMP(g, 0, h-1); }
    else { if (a < 0) a += w; if (b < 0) b += h; if (a >= w) a -= w; if (b >= h) b -= h; if (e >= w) e -= w; if (g >= h) g -= h; }
    b *= w; g *= w;
#define AL(n) (t->bytes ? ((unsigned char *)p)[(n)*4 + 3] : ((unsigned short *)p)[(n)*4 + 3])
    c[0][i] = AL(b + a); c[1][i] = AL(b + e); c[2][i] = AL(g + a); c[3][i] = AL(g + e);
  }
  v4 A = wasm_v128_load(c[0]), B = wasm_v128_load(c[2]); A = add(A, mul(x, sub(wasm_v128_load(c[1]), A))); B = add(B, mul(x, sub(wasm_v128_load(c[3]), B)));
  return add(A, mul(y, sub(B, A)));
}
static __attribute__((noinline)) v4 solid4(const Cut *q, v4 px, v4 py) {
  v4 dx = sub(px, S(q->x0)), dy = sub(py, S(q->y0)), w = dvd(S(1), add(S(q->w0), add(mul(dx, S(q->wA)), mul(dy, S(q->wB)))));
  v4 u = mul(w, add(S(q->u0), add(mul(dx, S(q->uA)), mul(dy, S(q->uB))))), v = mul(w, add(S(q->v0), add(mul(dx, S(q->vA)), mul(dy, S(q->vB)))));
  v4 a = alpha4(q->x, q->l, u, v); if (q->f > 0) a = add(a, mul(S(q->f), sub(alpha4(q->x, q->l + 1, u, v), a)));
  return wasm_f32x4_ge(a, S(q->lim));
}
// Lowest and highest opacity a box of pixels can read, from 4x4 texel summaries
static int cut_box(const Cut *q, f32 X, f32 Y, f32 w, f32 h) {
  const Tex *t = q->x; if (!t->cell[0]) return -1;
  v4 dx = wasm_f32x4_make(X - q->x0, X + w - q->x0, X - q->x0, X + w - q->x0), dy = wasm_f32x4_make(Y - q->y0, Y - q->y0, Y + h - q->y0, Y + h - q->y0), iw = add(S(q->w0), add(mul(dx, S(q->wA)), mul(dy, S(q->wB))));
  if (hmin(iw) <= 1e-9f) return -1;
  v4 u = dvd(add(S(q->u0), add(mul(dx, S(q->uA)), mul(dy, S(q->uB)))), iw), v = dvd(add(S(q->v0), add(mul(dx, S(q->vA)), mul(dy, S(q->vB)))), iw);
  f32 u0 = hmin(u), u1 = hmax(u), v0 = hmin(v), v1 = hmax(v), lo = 1e9f, hi = -1; if (!(u1 - u0 < 1 && v1 - v0 < 1)) return -1;
  if (!t->clamp) { f32 a = __builtin_floorf(u0), b = __builtin_floorf(v0); u0 -= a; u1 -= a; v0 -= b; v1 -= b; }
  for (int l = q->l; l <= q->l + (q->f > 0); l++) {
    int W = t->w >> l, H = t->h >> l; if (W < 1) W = 1; if (H < 1) H = 1;
    int x0 = (int)__builtin_floorf(u0*W - .52f), x1 = (int)__builtin_floorf(u1*W - .48f), y0 = (int)__builtin_floorf(v0*H - .52f), y1 = (int)__builtin_floorf(v1*H - .48f), cw = (W + 3) >> 2;
    if (x1 - x0 > 24 || y1 - y0 > 24) return -1;
    if (t->clamp) { x0 = CLAMP(x0, 0, W-1); x1 = CLAMP(x1, 0, W-1); y0 = CLAMP(y0, 0, H-1); y1 = CLAMP(y1, 0, H-1); }
    const unsigned short *cell = (unsigned short *)t->cell[l];
    for (int y = y0; y <= y1;) {
      int yy = y < 0 ? y + H : y >= H ? y - H : y; if (yy < 0 || yy >= H) return -1;
      for (int x = x0; x <= x1;) {
        int xx = x < 0 ? x + W : x >= W ? x - W : x; if (xx < 0 || xx >= W) return -1;
        const unsigned short *k = cell + ((yy >> 2)*cw + (xx >> 2))*2; lo = fmn(lo, k[0]); hi = fmx(hi, k[1]); if (lo < q->lim && hi >= q->lim) return -1;
        int n = 4 - (xx & 3); if (n > W - xx) n = W - xx; x += n;
      }
      int n = 4 - (yy & 3); if (n > H - yy) n = H - yy; y += n;
    }
  }
  return lo > q->lim*1.0001f + .01f ? 1 : hi < q->lim*.9999f - .01f ? 0 : -1;
}
INL int same4(const u32 *id) { return id[0] == id[1] && id[0] == id[2] && id[0] == id[3]; }
INL void transpose(v4 *r) {
  v4 a = wasm_i32x4_shuffle(r[0],r[1],0,4,1,5), b = wasm_i32x4_shuffle(r[0],r[1],2,6,3,7);
  v4 c = wasm_i32x4_shuffle(r[2],r[3],0,4,1,5), d = wasm_i32x4_shuffle(r[2],r[3],2,6,3,7);
  r[0] = wasm_i64x2_shuffle(a,c,0,2); r[1] = wasm_i64x2_shuffle(a,c,1,3); r[2] = wasm_i64x2_shuffle(b,d,0,2); r[3] = wasm_i64x2_shuffle(b,d,1,3);
}
typedef struct { v4 x0,y0,iw0,iwA,iwB,q1A,q1B,q2A,q2B; } Plane;
#define TRI(i) ((const Tri *)F.v[0].tris + (i) - 1)
#define PL(f) (same ? S(TRI(id[0])->f) : wasm_f32x4_make(TRI(id[0])->f, TRI(id[1])->f, TRI(id[2])->f, TRI(id[3])->f))
INL void planes(Plane *p, const u32 *id, int same) {
  p->x0 = PL(x0); p->y0 = PL(y0); p->iw0 = PL(iw0); p->iwA = PL(iwA); p->iwB = PL(iwB);
  p->q1A = PL(q1A); p->q1B = PL(q1B); p->q2A = PL(q2A); p->q2B = PL(q2B);
}
INL const Draw *drawOf(u32 id) { return DRAWS + TRI(id)->draw; }

// 4 pixels, one texture, one mip pair
INL void bilin4(const Tex *t, int l, v4 u, v4 v, v4 *r) {
  int w = t->w >> l, h = t->h >> l; if (w < 1) w = 1; if (h < 1) h = 1;
  if (!t->clamp) { u = sub(u, wasm_f32x4_floor(u)); v = sub(v, wasm_f32x4_floor(v)); }
  v4 x = sub(mul(u, S(w)), S(.5f)), y = sub(mul(v, S(h)), S(.5f)), fx = wasm_f32x4_floor(x), fy = wasm_f32x4_floor(y);
  v4 xi = wasm_i32x4_trunc_sat_f32x4(fx), yi = wasm_i32x4_trunc_sat_f32x4(fy), one = wasm_i32x4_splat(1), W = wasm_i32x4_splat(w), H = wasm_i32x4_splat(h), z = wasm_i32x4_splat(0);
  x = sub(x, fx); y = sub(y, fy); v4 xj = wasm_i32x4_add(xi, one), yj = wasm_i32x4_add(yi, one), mw = wasm_i32x4_sub(W, one), mh = wasm_i32x4_sub(H, one);
  if (t->clamp) { xi = wasm_i32x4_min(wasm_i32x4_max(xi, z), mw); xj = wasm_i32x4_min(wasm_i32x4_max(xj, z), mw); yi = wasm_i32x4_min(wasm_i32x4_max(yi, z), mh); yj = wasm_i32x4_min(wasm_i32x4_max(yj, z), mh); }
  else {
#define UP(a, N) a = wasm_i32x4_add(a, wasm_v128_and(N, wasm_i32x4_lt(a, z)))
#define DOWN(a, N) a = wasm_i32x4_sub(a, wasm_v128_and(N, wasm_i32x4_ge(a, N)))
    UP(xi, W); UP(yi, H); DOWN(xi, W); DOWN(yi, H); DOWN(xj, W); DOWN(yj, H);
  }
  yi = wasm_i32x4_mul(yi, W); yj = wasm_i32x4_mul(yj, W); u32 p = t->off[l]; int wrap = wasm_v128_any_true(wasm_i32x4_ne(xj, wasm_i32x4_add(xi, one)));
  v4 a = wasm_i32x4_add(yi, xi), b = wasm_i32x4_add(yi, xj), c = wasm_i32x4_add(yj, xi), d = wasm_i32x4_add(yj, xj), q = wasm_i32x4_trunc_sat_f32x4(mul(x, S(32767))), g = wasm_i32x4_trunc_sat_f32x4(mul(y, S(32767)));
  q = wasm_v128_or(q, wasm_i32x4_shl(q, 16)); g = wasm_v128_or(g, wasm_i32x4_shl(g, 16));
#define LERP(A, B, f) wasm_i16x8_add(A, wasm_i16x8_q15mulr_sat(wasm_i16x8_sub(B, A), f))
#define ONE(k) { u32 ia = wasm_i32x4_extract_lane(a, k), ic = wasm_i32x4_extract_lane(c, k); v4 A, C; \
    if (t->bytes) { A = wasm_i16x8_shl(wasm_u16x8_extend_low_u8x16(wrap ? wasm_v128_load32_lane((u32 *)p + wasm_i32x4_extract_lane(b, k), wasm_v128_load32_zero((u32 *)p + ia), 1) : wasm_v128_load64_zero((u32 *)p + ia)), 7); \
                    C = wasm_i16x8_shl(wasm_u16x8_extend_low_u8x16(wrap ? wasm_v128_load32_lane((u32 *)p + wasm_i32x4_extract_lane(d, k), wasm_v128_load32_zero((u32 *)p + ic), 1) : wasm_v128_load64_zero((u32 *)p + ic)), 7); } \
    else if (wrap) { A = wasm_v128_load64_lane((u64 *)p + wasm_i32x4_extract_lane(b, k), wasm_v128_load64_zero((u64 *)p + ia), 1); C = wasm_v128_load64_lane((u64 *)p + wasm_i32x4_extract_lane(d, k), wasm_v128_load64_zero((u64 *)p + ic), 1); } \
    else { A = wasm_v128_load((u64 *)p + ia); C = wasm_v128_load((u64 *)p + ic); } \
    A = LERP(A, C, wasm_i32x4_shuffle(g, g, k, k, k, k)); C = wasm_i64x2_shuffle(A, A, 1, 0); r[k] = LERP(A, C, wasm_i32x4_shuffle(q, q, k, k, k, k)); }   // rgba in the low half
  ONE(0) ONE(1) ONE(2) ONE(3)
#undef ONE
}
INL void tex4(const Tex *t, v4 u, v4 v, f32 lod, v4 *o) {   // rrrr gggg bbbb aaaa
  f32 mx = t->levels - 1; int l = lod > 0 ? (int)fmn(lod, mx) : 0; f32 f = lod > 0 && lod < mx ? lod - l : 0; v4 r[4], k = S(t->bytes ? 1.f/32640.f : 1.f/32767.f);
  bilin4(t, l, u, v, r);
  if (f > .004f) { v4 q[4], g = wasm_i16x8_splat((int)(f*32767)); bilin4(t, l + 1, u, v, q); for (int i = 0; i < 4; i++) r[i] = LERP(r[i], q[i], g); }
  v4 a = wasm_i16x8_shuffle(r[0], r[1], 0, 8, 1, 9, 2, 10, 3, 11), b = wasm_i16x8_shuffle(r[2], r[3], 0, 8, 1, 9, 2, 10, 3, 11), rg = wasm_i32x4_shuffle(a, b, 0, 4, 1, 5), ba = wasm_i32x4_shuffle(a, b, 2, 6, 3, 7);
  o[0] = mul(wasm_f32x4_convert_i32x4(wasm_i32x4_extend_low_i16x8(rg)), k); o[1] = mul(wasm_f32x4_convert_i32x4(wasm_i32x4_extend_high_i16x8(rg)), k);
  o[2] = mul(wasm_f32x4_convert_i32x4(wasm_i32x4_extend_low_i16x8(ba)), k); o[3] = mul(wasm_f32x4_convert_i32x4(wasm_i32x4_extend_high_i16x8(ba)), k);
}
typedef struct { v4 u, v, ux, uy, vx, vy, e1u, e1v, e2u, e2v; } UV;     // coordinates, screen derivatives, triangle edges
INL void uv4(const u32 *id, int same, const Plane *pl, v4 px, v4 py, UV *o) {
  const Vert *V = VERTS; v4 c[6];
#define VF(n, f) (same ? S(V[TRI(id[0])->v[n]].f) : wasm_f32x4_make(V[TRI(id[0])->v[n]].f, V[TRI(id[1])->v[n]].f, V[TRI(id[2])->v[n]].f, V[TRI(id[3])->v[n]].f))
  for (int n = 0; n < 3; n++) { c[n*2] = VF(n, u); c[n*2+1] = VF(n, v); }
  v4 dx = sub(px, pl->x0), dy = sub(py, pl->y0);
  v4 w = dvd(S(1), add(pl->iw0, add(mul(dx, pl->iwA), mul(dy, pl->iwB))));
  v4 b1 = mul(w, add(mul(dx, pl->q1A), mul(dy, pl->q1B))), b2 = mul(w, add(mul(dx, pl->q2A), mul(dy, pl->q2B)));
  v4 b1x = mul(w, sub(pl->q1A, mul(b1, pl->iwA))), b1y = mul(w, sub(pl->q1B, mul(b1, pl->iwB)));
  v4 b2x = mul(w, sub(pl->q2A, mul(b2, pl->iwA))), b2y = mul(w, sub(pl->q2B, mul(b2, pl->iwB)));
  o->e1u = sub(c[2], c[0]); o->e1v = sub(c[3], c[1]); o->e2u = sub(c[4], c[0]); o->e2v = sub(c[5], c[1]);
  o->u = madd3(c[0], b1, o->e1u, b2, o->e2u); o->v = madd3(c[1], b1, o->e1v, b2, o->e2v);
  o->ux = add(mul(b1x, o->e1u), mul(b2x, o->e2u)); o->uy = add(mul(b1y, o->e1u), mul(b2y, o->e2u));
  o->vx = add(mul(b1x, o->e1v), mul(b2x, o->e2v)); o->vy = add(mul(b1y, o->e1v), mul(b2y, o->e2v));
}
// rgba of up to 4 different textures (0 = white). coh: the 4 pixels are neighbours, so they may share a mip level.
INL void fetch4(const u32 *tx, const UV *q, v4 *out, int coh) {
  if (coh > 0 && same4(tx)) {
    const Tex *t = (Tex *)tx[0]; v4 tw = S(t->w), th = S(t->h), a = mul(tw, q->ux), b = mul(th, q->vx), e = mul(tw, q->uy), g = mul(th, q->vy);
    v4 rho = vmax(add(mul(a, a), mul(b, b)), add(mul(e, e), mul(g, g))); rho = mul(rho, S(F.texk)); f32 lo = hmin(rho), hi = hmax(rho);
    if (hi < lo*1.3f || hi <= 1) { f32 m = .5f*(lo + hi); tex4(t, q->u, q->v, m > 1 ? .5f*log2a(m) : 0, out); return; }
  }
  f32 u[4], v[4], ux[4], uy[4], vx[4], vy[4];
  wasm_v128_store(u, q->u); wasm_v128_store(v, q->v); wasm_v128_store(ux, q->ux); wasm_v128_store(uy, q->uy); wasm_v128_store(vx, q->vx); wasm_v128_store(vy, q->vy);
  for (int i = 0; i < 4; i++) {
    const Tex *t = (Tex *)tx[i];
    if (!t) { out[i] = S(1); continue; }
    f32 a = ux[i]*t->w, b = vx[i]*t->h, e = uy[i]*t->w, g = vy[i]*t->h, rho = fmx(a*a + b*b, e*e + g*g)*F.texk;
    out[i] = texlod(t, u[i], v[i], rho > 1 ? .5f*log2a(rho) : 0);
  }
  transpose(out);
}
#define DF(f) (same ? S(d[0]->f) : wasm_f32x4_make(d[0]->f, d[1]->f, d[2]->f, d[3]->f))
#define DT(n, f) u32 n[4] = { d[0]->f, d[1]->f, d[2]->f, d[3]->f }
#define ANY(n) (n[0] | n[1] | n[2] | n[3])
// base colour for 4 pixels (full-resolution texture detail). out: rgba. uv is only read if a texture is used
INL void albedo4(const u32 *id, int same, const UV *uv, v4 *out, int coh) {
  const Draw *d[4]; for (int i = 0; i < 4; i++) d[i] = i && same ? d[0] : drawOf(id[i]);
  for (int k = 0; k < 3; k++) out[k] = DF(col[k]);
  out[3] = DF(opacity); DT(tx, tex);
  if (!ANY(tx)) return;
  v4 q[4]; fetch4(tx, uv, q, coh); for (int k = 0; k < 4; k++) out[k] = mul(out[k], q[k]);
}
// ---------- environment light ----------
INL v4 exp2v(v4 x) {
  x = vmax(vmin(x, S(126)), S(-126)); v4 i = wasm_f32x4_floor(x), f = sub(x, i);
  v4 y = add(S(1), mul(f, add(S(.6931472f), mul(f, add(S(.2402265f), mul(f, add(S(.0555041f), mul(f, add(S(.0096181f), mul(f, S(.0013333f)))))))))));
  return mul(y, wasm_i32x4_shl(wasm_i32x4_add(wasm_i32x4_trunc_sat_f32x4(i), wasm_i32x4_splat(127)), 23));
}
INL void octa(v4 x, v4 y, v4 z, v4 *u, v4 *v) {          // unit direction -> [0,1]^2
  v4 k = dvd(S(.5f), add(add(vabs(x), vabs(y)), vabs(z))), a = mul(x, k), b = mul(z, k), sb = wasm_f32x4_const_splat(-0.f);
  v4 fa = wasm_v128_or(sub(S(.5f), vabs(b)), wasm_v128_and(a, sb)), fb = wasm_v128_or(sub(S(.5f), vabs(a)), wasm_v128_and(b, sb)), low = wasm_f32x4_lt(y, S(0));
  *u = add(sel(fa, a, low), S(.5f)); *v = add(sel(fb, b, low), S(.5f));
}
INL v4 octfetch(u32 ptr, int N, f32 u, f32 v) {         // bilinear, map has a 1 texel border
  f32 x = u*N + .5f, y = v*N + .5f; int xi = (int)x, yi = (int)y, w = N + 2; x -= xi; y -= yi;
  const f32 *p = (f32 *)ptr + (yi*w + xi)*4; v4 a = wasm_v128_load(p), b = wasm_v128_load(p + w*4), X = S(x);
  a = add(a, mul(X, sub(wasm_v128_load(p + 4), a))); b = add(b, mul(X, sub(wasm_v128_load(p + w*4 + 4), b)));
  return add(a, mul(S(y), sub(b, a)));
}
INL f32 rough2mip(f32 r) {                              // same table as three.js textureCubeUV
  if (r >= .8f) return (1.f - r)*5.f - 2.f;
  if (r >= .4f) return (.8f - r)*7.5f - 1.f;
  if (r >= .305f) return (.4f - r)*(1.f/.095f) + 2.f;
  if (r >= .21f) return (.305f - r)*(1.f/.095f) + 3.f;
  return -2.f*log2a(1.16f*r);
}
INL void toworld(const v4 *d, v4 *w) { const f32 *m = F.v2w; for (int k = 0; k < 3; k++) w[k] = add(add(mul(d[0], S(m[k])), mul(d[1], S(m[3+k]))), mul(d[2], S(m[6+k]))); }
INL void env4(const v4 *dir, v4 rough, v4 *out) {       // view-space direction
  const Env *e = (Env *)F.env; v4 w[3], U, W; toworld(dir, w); octa(w[0], w[1], w[2], &U, &W);
  f32 u[4], v[4], r[4]; wasm_v128_store(u, U); wasm_v128_store(v, W); wasm_v128_store(r, rough);
  for (int i = 0; i < 4; i++) {
    f32 l = F.rev >= 187 ? e->maxmip*r[i]*(2 - r[i]) : e->maxmip - CLAMP(rough2mip(r[i]), -2.f, e->maxmip); int k = (int)l; l -= k;
    out[i] = octfetch(e->ptr[k], e->size[k], u[i], v[i]);
    if (l > .004f) out[i] = add(out[i], mul(S(l), sub(octfetch(e->ptr[k+1], e->size[k+1], u[i], v[i]), out[i])));
  }
  transpose(out); for (int k = 0; k < 3; k++) out[k] = mul(out[k], S(F.envint));
}

INL void dfg4(v4 rough, v4 cosv, v4 *x, v4 *y) {        // reflectance table, see lib/dfg.js
  v4 u = vmin(vmax(sub(mul(rough, S(16)), S(.5f)), S(0)), S(15)), v = vmin(vmax(sub(mul(cosv, S(16)), S(.5f)), S(0)), S(15)), iu = wasm_f32x4_floor(vmin(u, S(14))), iv = wasm_f32x4_floor(vmin(v, S(14))), q[4]; u = sub(u, iu); v = sub(v, iv);
  _Alignas(16) int k[4]; wasm_v128_store(k, wasm_i32x4_trunc_sat_f32x4(add(mul(iv, S(16)), iu))); f32 fu[4], fv[4]; wasm_v128_store(fu, u); wasm_v128_store(fv, v);
  for (int i = 0; i < 4; i++) { const f32 *p = (f32 *)F.dfg + k[i]*2; v4 a = wasm_v128_load(p), b = wasm_v128_load(p + 32); a = add(a, mul(S(fv[i]), sub(b, a))); q[i] = add(a, mul(S(fu[i]), sub(wasm_i32x4_shuffle(a, a, 2, 3, 2, 3), a))); }
  transpose(q); *x = q[0]; *y = q[1];
}
INL v4 bounce(v4 a, v4 c) {                             // occlusion with light bouncing off a surface of colour c
  v4 p = sub(mul(c, S(2.0404f)), S(.3324f)), q = sub(S(.6417f), mul(c, S(4.7951f))), t = add(mul(c, S(2.7552f)), S(.6903f)); return vmax(a, mul(add(mul(add(mul(a, p), q), a), t), a));
}
INL void shadow_at(const Shadow *s, const v4 *P, const v4 *Nv, v4 sg, v4 *X, v4 *Y, v4 *Z, v4 *V3) {
  v4 q[3]; const f32 *M = s->M;
  for (int k = 0; k < 3; k++) q[k] = P[k];
  if (s->nb != 0) for (int k = 0; k < 3; k++) q[k] = add(q[k], mul(mul(Nv[k], sg), S(s->nb)));
#define ROW(r) add(add(mul(q[0], S(M[r])), mul(q[1], S(M[4 + r]))), add(mul(q[2], S(M[8 + r])), S(M[12 + r])))
  *X = ROW(0); *Y = ROW(1); *Z = ROW(2);
  if (s->persp == 2) {                                  // the point's face, its place there and its depth along that face's axis
    f32 v[3][4], x[4], y[4], z[4]; V3[0] = *X; V3[1] = *Y; V3[2] = *Z; for (int k = 0; k < 3; k++) wasm_v128_store(v[k], V3[k]);
    for (int i = 0; i < 4; i++) {
      f32 p[3] = { v[0][i], v[1][i], v[2][i] }, a, b, D = __builtin_sqrtf(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]); int f = cube_face(p, &a, &b), n = s->size; f32 m = __builtin_fabsf(p[f/2]), far = F.rev >= 182 ? m : D;
      x[i] = (a*.5f + .5f)*n; y[i] = (b*.5f + .5f)*n; z[i] = far >= s->near && far <= s->far ? s->zb + s->b/m*(s->bl ? D/fmx(D + s->bl, 1e-6f) : 1) : -1; x[i] = fmn(x[i], n - .01f) + f%3*n; y[i] = fmn(y[i], n - .01f) + f/3*n;
    }
    *X = wasm_v128_load(x); *Y = wasm_v128_load(y); *Z = wasm_v128_load(z);
  } else if (s->persp) { v4 w = ROW(3), i = dvd(S(1), vmax(w, S(1e-4f))); *X = mul(*X, i); *Y = mul(*Y, i); *Z = sel(mul(*Z, i), S(-1), wasm_f32x4_gt(w, S(0))); }
}
INL v4 vpow(v4 x, f32 e) {                              // x^e for the few exponents in use exactly, the rest closely
  if (e == 2) return mul(x, x);
  if (e == 1) return x;
  if (e == 0) return S(1);
  if (e == .5f) return sqr(x);
  f32 a[4]; wasm_v128_store(a, x);
  for (int i = 0; i < 4; i++) {
    union { f32 f; int i; } u = { fmx(a[i], 1e-12f) }; int k = (u.i - 0x3f3504f3) >> 23; u.i -= k << 23;
    f32 q = (u.f - 1)/(u.f + 1), z = q*q, y = e*(k + 2.88539008f*q*(1 + z*(1.f/3 + z*(.2f + z*(1.f/7))))); y = CLAMP(y, -126.f, 126.f);
    f32 n = __builtin_floorf(y + .5f), t = (y - n)*.693147181f; u.i = ((int)n + 127) << 23; a[i] = u.f*(1 + t*(1 + t*(.5f + t*(1.f/6 + t*(1.f/24 + t*(1.f/120 + t*(1.f/720)))))));
  }
  return wasm_v128_load(a);
}
INL void shade_as(const u32 rev, TileCtx *c, const u32 *id, v4 px, v4 py, Lit *o, v4 *bb, int coh) {   // rev: three.js version
  int same = same4(id); Plane pl; planes(&pl, id, same);
  const Vert *V = VERTS; v4 a0[8], a1[8], a2[8];
  v4 *as[3] = { a0, a1, a2 };
  for (int n = 0; n < 3; n++) {
    v4 *a = as[n];
    if (same) {
      const Vert *q = V + TRI(id[0])->v[n];
      a[0] = S(q->vx); a[1] = S(q->vy); a[2] = S(q->vz); a[4] = S(q->nx); a[5] = S(q->ny); a[6] = S(q->nz);
    } else {
      for (int i = 0; i < 4; i++) { const Vert *q = V + TRI(id[i])->v[n]; a[i] = wasm_v128_load(&q->vx); a[4+i] = wasm_v128_load(&q->nx); }
      transpose(a); transpose(a + 4);
    }
  }
  for (int k = 0; k < 7; k++) if (k != 3) { a1[k] = sub(a1[k], a0[k]); a2[k] = sub(a2[k], a0[k]); }
  v4 dx = sub(px, pl.x0), dy = sub(py, pl.y0);
  v4 iw = add(pl.iw0, add(mul(dx, pl.iwA), mul(dy, pl.iwB)));
  v4 q1 = add(mul(dx, pl.q1A), mul(dy, pl.q1B)), q2 = add(mul(dx, pl.q2A), mul(dy, pl.q2B));
  v4 w = dvd(S(1), iw), b1 = mul(q1, w), b2 = mul(q2, w), P[3], N[3], Vw[3], sg = PL(nsgn);
  for (int k = 0; k < 3; k++) { P[k] = madd3(a0[k], b1, a1[k], b2, a2[k]); N[k] = madd3(a0[4+k], b1, a1[4+k], b2, a2[4+k]); Vw[k] = wasm_f32x4_neg(P[k]); }
  norm3(N); norm3(Vw);
  const Draw *d[4]; for (int i = 0; i < 4; i++) d[i] = i && same ? d[0] : drawOf(id[i]);
  DT(fc, facet); v4 facet = wasm_i32x4_ne(wasm_u32x4_make(fc[0], fc[1], fc[2], fc[3]), wasm_i32x4_splat(0));
  if (ANY(fc)) {                                        // flatShading: the triangle's own normal, facing the viewer
    v4 M[3]; for (int k = 0; k < 3; k++) M[k] = sub(mul(a1[(k+1)%3], a2[(k+2)%3]), mul(a1[(k+2)%3], a2[(k+1)%3]));
    norm3(M); v4 s = wasm_v128_and(dot3(M, Vw), wasm_f32x4_const_splat(-0.f));
    for (int k = 0; k < 3; k++) N[k] = sel(wasm_v128_xor(M[k], s), N[k], facet);
    sg = sel(S(1), sg, facet);
  }
  v4 gr = S(0);                                         // three.js "geometryRoughness" (normal derivative)
  if (!(TRI(id[0])->flat & TRI(id[1])->flat & TRI(id[2])->flat & TRI(id[3])->flat)) {
    for (int s = 0; s < 2; s++) {
      v4 w2 = dvd(S(1), add(iw, s ? pl.iwB : pl.iwA)), c1 = mul(w2, add(q1, s ? pl.q1B : pl.q1A)), c2 = mul(w2, add(q2, s ? pl.q2B : pl.q2A)), M[3];
      for (int k = 0; k < 3; k++) M[k] = madd3(a0[4+k], c1, a1[4+k], c2, a2[4+k]);
      norm3(M);
      for (int k = 0; k < 3; k++) gr = vmax(gr, vabs(sub(M[k], N[k])));
    }
    gr = wasm_v128_andnot(gr, facet);
    gr = wasm_v128_and(gr, wasm_i32x4_make((int)TRI(id[0])->flat - 1, (int)TRI(id[1])->flat - 1, (int)TRI(id[2])->flat - 1, (int)TRI(id[3])->flat - 1));
  }
  for (int k = 0; k < 3; k++) N[k] = mul(N[k], sg);
  DT(tB, tex); DT(tN, ntex); DT(tR, rtex); DT(tM, mtex); DT(tO, aotex); DT(tE, etex); DT(un, unlit); DT(ns, nospec);
  u32 maps = ANY(tN) | ANY(tR) | ANY(tM) | ANY(tO) | ANY(tE); UV uv; v4 Nv[3] = { N[0], N[1], N[2] };
  if (maps | ANY(tB)) uv4(id, same, &pl, px, py, &uv);
  v4 metal = DF(metal), ro = DF(rough), ao = S(1), emi[3] = { DF(emi[0]), DF(emi[1]), DF(emi[2]) }, *base = o->b, F0[3], D[3], Di[3], Sp[3];
  if (coh < 0) { for (int k = 0; k < 3; k++) base[k] = DF(col[k]); base[3] = DF(opacity); } else albedo4(id, same, &uv, base, coh);   // block corners: the caller applies the texture; metals with a texture never get here
  if (maps) {
    v4 q[4]; const u32 *have = 0;
#define NEED(t) if (!have || have[0] != t[0] || have[1] != t[1] || have[2] != t[2] || have[3] != t[3]) { fetch4(t, &uv, q, coh); have = t; }
    if (ANY(tR)) { NEED(tR); ro = mul(ro, q[1]); }
    if (ANY(tM)) { NEED(tM); metal = mul(metal, q[2]); }
    if (ANY(tO)) { NEED(tO); ao = add(mul(sub(q[0], S(1)), DF(aoint)), S(1)); }
    if (ANY(tE)) { NEED(tE); for (int k = 0; k < 3; k++) emi[k] = mul(emi[k], q[k]); }
    if (ANY(tN)) {                                      // tangent frame from the triangle's own uv layout
      NEED(tN); v4 *e1 = a1, *e2 = a2, n[3], c1[3], c2[3], T[3], B[3], M[3];
      for (int k = 0; k < 3; k++) n[k] = mul(Nv[k], sg);
#define CR(o, a, b) for (int k = 0; k < 3; k++) o[k] = sub(mul(a[(k+1)%3], b[(k+2)%3]), mul(a[(k+2)%3], b[(k+1)%3]))
      CR(c1, n, e2); CR(c2, e1, n);                     // (screen y points down, hence the swapped order)
      for (int k = 0; k < 3; k++) { T[k] = add(mul(c1[k], uv.e1u), mul(c2[k], uv.e2u)); B[k] = add(mul(c1[k], uv.e1v), mul(c2[k], uv.e2v)); }
      v4 sc = dvd(S(1), sqr(vmax(vmax(dot3(T, T), dot3(B, B)), S(1e-30f))));
      v4 mx = mul(mul(sub(add(q[0], q[0]), S(1)), DF(nsx)), sc), my = mul(mul(sub(add(q[1], q[1]), S(1)), DF(nsy)), sc), mz = sub(add(q[2], q[2]), S(1));
      for (int k = 0; k < 3; k++) M[k] = add(add(mul(T[k], mx), mul(B[k], my)), mul(Nv[k], mz));
      norm3(M); v4 has = wasm_i32x4_ne(wasm_u32x4_make(tN[0], tN[1], tN[2], tN[3]), wasm_i32x4_splat(0));
      for (int k = 0; k < 3; k++) N[k] = sel(M[k], N[k], has);
    }
  }
  v4 rough = vmin(add(vmax(ro, S(rev >= 187 ? .045f : .0525f)), gr), S(1)), al = mul(rough, rough), al2 = mul(al, al), ial2 = sub(S(1), al2);
  v4 spec = sel(S(0), S(1), wasm_i32x4_ne(wasm_u32x4_make(ns[0], ns[1], ns[2], ns[3]), wasm_i32x4_splat(0))), shiny = wasm_i32x4_eq(wasm_u32x4_make(ns[0], ns[1], ns[2], ns[3]), wasm_i32x4_splat(0));
  for (int k = 0; k < 3; k++) { F0[k] = add(S(.04f), mul(metal, sub(base[k], S(.04f)))); D[k] = Sp[k] = S(0); Di[k] = S(F.amb[k]); }
  v4 NV = sat(dot3(N, Vw)), gvl = sqr(add(al2, mul(ial2, mul(NV, NV))));
  v4 fx = S(0), fy = S(0), lack = S(0), comp[3] = { S(1), S(1), S(1) }, ssd = S(0), msd = S(0); u32 hemi = 0;   // newer three.js: energy lost between microfacets is given back
  if (rev >= 181) {
    dfg4(rough, NV, &fx, &fy); lack = sub(S(1), add(fx, fy)); ssd = add(mul(S(.04f), fx), fy); msd = mul(dvd(mul(ssd, S(.08571424f)), sub(S(1), mul(lack, S(.08571424f)))), lack);
    if (rev >= 186) for (int k = 0; k < 3; k++) comp[k] = add(S(1), mul(F0[k], sub(dvd(S(1), add(fx, fy)), S(1))));
  }
  const Light *L = (Light *)F.lights; o->smix = o->cone = 0; for (u32 i = 0; i < F.nS; i++) o->seat[i][2] = S(-1);
  u32 lm = d[0]->lmask | d[1]->lmask | d[2]->lmask | d[3]->lmask, recv = d[0]->recv | d[1]->recv | d[2]->recv | d[3]->recv;
  for (u32 li = 0; li < F.nLights && !(un[0] & un[1] & un[2] & un[3]); li++, L++) {
    if (li < 31 && !(lm >> li & 1)) continue;
    v4 l[3], att = S(1);
    if (L->type == 0) for (int k = 0; k < 3; k++) l[k] = S(L->p[k]);
    else if (L->type != 2) {
      for (int k = 0; k < 3; k++) l[k] = sub(S(L->p[k]), P[k]);
      v4 r2 = dot3(l, l), ir = dvd(S(1), sqr(r2)), cone = S(1);
      if (L->type == 3) {                               // spot light: fades between two angles
        v4 a = mul(ir, add(add(mul(l[0], S(L->dir[0])), mul(l[1], S(L->dir[1]))), mul(l[2], S(L->dir[2])))), t = sat(mul(sub(a, S(L->outer)), S(1.f/fmx(L->inner - L->outer, 1e-7f))));
        if (coh < 0) { f32 lo = hmin(a), hi = hmax(a), g = (hi - lo)*.25f; o->cone |= lo - g < L->inner && hi + g > L->outer && L->inner - L->outer < 4*(hi - lo); }   // the rim crosses this block
        cone = mul(mul(t, t), sub(S(3), add(t, t))); if (!wasm_v128_any_true(wasm_f32x4_gt(cone, S(0)))) continue;
      }
      if (L->cut > 0) {
        v4 x = mul(r2, S(1.f/(L->cut*L->cut))); x = sat(sub(S(1), mul(x, x))); att = mul(x, x);
        if (!wasm_v128_any_true(wasm_f32x4_gt(att, S(0)))) continue;
      }
      if (L->cut < 0) { att = vpow(sat(add(S(1), mul(sqr(r2), S(1.f/L->cut)))), L->decay); if (!wasm_v128_any_true(wasm_f32x4_gt(att, S(0)))) continue; }   // three.js before r155
      else att = dvd(att, vmax(L->decay == 2 ? r2 : vpow(r2, L->decay*.5f), S(.01f)));
      if (L->type == 3) att = mul(att, cone);
      for (int k = 0; k < 3; k++) l[k] = mul(l[k], ir);
    } else {                                            // hemisphere: c = sky, cut/pad unused; ground stored in next slot
      const Light *g = L + 1; for (int k = 0; k < 3; k++) l[k] = S(L->p[k]);
      v4 t = add(mul(dot3(N, l), S(.5f)), S(.5f));
      for (int k = 0; k < 3; k++) Di[k] = add(Di[k], add(S(g->c[k]), mul(t, S(L->c[k] - g->c[k]))));
      hemi = 1; li++; L++; continue;
    }
    v4 NL = dot3(N, l);
    if (!wasm_v128_any_true(wasm_f32x4_gt(NL, S(0)))) continue;
    NL = sat(NL);
    if (L->shadow && recv) {
      const u32 si = L->shadow - 1; const Shadow *sh = SHADOWS + si; v4 X, Y, Z, V3[3], sz = S(sh->size); shadow_at(sh, P, Nv, sh->nb != 0 ? sel(S(1), sg, wasm_i32x4_eq(wasm_u32x4_make(d[0]->side, d[1]->side, d[2]->side, d[3]->side), wasm_i32x4_splat(1))) : sg, &X, &Y, &Z, V3);   // three.js flips normals here for BackSide only
      v4 ok = sh->persp == 2 ? wasm_f32x4_gt(Z, S(0)) : wasm_v128_and(wasm_v128_and(wasm_f32x4_ge(X, S(0)), wasm_f32x4_le(X, sz)), wasm_v128_and(wasm_v128_and(wasm_f32x4_ge(Y, S(0)), wasm_f32x4_le(Y, sz)), wasm_f32x4_ge(Z, S(1))));
      int in = wasm_i32x4_bitmask(ok); f32 x[4], y[4], z[4], s[4], r = sh->reach;
      v4 X0 = X, Y0 = Y; if (sh->persp == 2) {            // samples near an edge spill onto other faces: such pixels look everywhere
        v4 fx = sub(X, mul(sz, wasm_f32x4_floor(mul(X, S(1.f/sh->size))))), fy = sub(Y, mul(sz, wasm_f32x4_floor(mul(Y, S(1.f/sh->size))))), in4 = vmin(vmin(fx, fy), vmin(sub(sz, fx), sub(sz, fy)));
        if (wasm_v128_any_true(wasm_v128_and(ok, wasm_f32x4_le(in4, S(r))))) { f32 w = sh->w, h = sh->h; X = wasm_f32x4_make(0, w, 0, w); Y = wasm_f32x4_make(0, 0, h, h); }
      }
      f32 bx0 = hmin(X) - r, by0 = hmin(Y) - r, bx1 = hmax(X) + r, by1 = hmax(Y) + r;
      bb[si*2] = vmin(bb[si*2], wasm_f32x4_make(bx0, by0, -bx1, -by1)); bb[si*2 + 1] = vmin(bb[si*2 + 1], wasm_f32x4_make(hmin(Z), -hmax(Z), 0, 0));   // remembered so a moving shadow can wake this block
      o->seat[si][0] = X; o->seat[si][1] = Y; o->seat[si][2] = sel(Z, S(-1), wasm_v128_and(wasm_v128_and(ok, wasm_f32x4_gt(mul(att, NL), S(0))), wasm_i32x4_ne(wasm_u32x4_make(d[0]->recv, d[1]->recv, d[2]->recv, d[3]->recv), wasm_i32x4_splat(0))));
      if (in) {
        int u = in == 15 ? shadow_box(sh, bx0, by0, bx1, by1, hmin(Z), hmax(Z)) : -1; o->smix |= u < 0;
        if (u >= 0) { if (!u) att = mul(att, S(1.f - sh->strength)); }
        else {
          f32 dir[3][4]; if (sh->persp == 2) for (int k = 0; k < 3; k++) wasm_v128_store(dir[k], V3[k]);
          wasm_v128_store(x, X0); wasm_v128_store(y, Y0); wasm_v128_store(z, Z); f32 fpx[4], fpy[4]; wasm_v128_store(fpx, px); wasm_v128_store(fpy, py);
          for (int i = 0; i < 4; i++) s[i] = (in >> i & 1) && d[i]->recv ? 1.f - sh->strength*(1.f - (sh->persp == 2 ? pcf_cube(sh, (f32[3]){ dir[0][i], dir[1][i], dir[2][i] }, x[i], y[i], z[i], fpx[i], fpy[i], rev >= 182) : rev >= 182 ? pcf5(sh, x[i], y[i], z[i], fpx[i], fpy[i]) : pcf(sh, x[i], y[i], z[i]))) : 1.f;
          att = mul(att, wasm_v128_load(s));
        }
        if (!wasm_v128_any_true(wasm_f32x4_gt(mul(att, NL), S(0)))) continue;
      }
    }
    v4 h[3]; for (int k = 0; k < 3; k++) h[k] = add(l[k], Vw[k]);
    norm3(h);
    v4 NH = sat(dot3(N, h)), VH = sat(dot3(Vw, h));
    v4 f = sub(S(1), VH), f2 = mul(f, f), fr = mul(mul(f2, f2), f);
    v4 vis = dvd(S(.5f), vmax(add(mul(NL, gvl), mul(NV, sqr(add(al2, mul(ial2, mul(NL, NL)))))), S(1e-6f)));
    v4 dn = add(mul(mul(NH, NH), sub(al2, S(1))), S(1));
    v4 e = mul(NL, att), sp = mul(e, mul(vis, dvd(mul(al2, S(.318309886f)), mul(dn, dn))));
    v4 dl = e, lx, ly, El; if (rev >= 186) dl = mul(e, sub(S(1), wasm_v128_and(add(S(.04f), mul(S(.96f), fr)), shiny))); else if (rev >= 181) { dfg4(rough, NL, &lx, &ly); El = sub(S(1), add(lx, ly)); }
    for (int k = 0; k < 3; k++) {
      v4 f = mul(sp, add(F0[k], mul(sub(S(1), F0[k]), fr)));
      if (rev >= 186) f = mul(f, comp[k]); else if (rev >= 181) { v4 fa = add(F0[k], mul(sub(S(1), F0[k]), S(.047619f))), q = mul(lack, El); f = add(f, mul(e, mul(q, dvd(mul(mul(add(mul(F0[k], fx), fy), add(mul(F0[k], lx), ly)), fa), add(sub(S(1), mul(q, fa)), S(1e-6f)))))); }
      D[k] = add(D[k], mul(dl, S(L->c[k]))); Sp[k] = add(Sp[k], mul(f, S(L->c[k])));
    }
  }
  v4 aod[3] = { ao, ao, ao };
  if (rev < 181 && F.env) {                                          // image-based light, three.js RE_IndirectSpecular_Physical
    v4 E[4], R[4], r[3], nv2 = dot3(N, Vw), Is[3], tot = S(0); nv2 = add(nv2, nv2);
    for (int k = 0; k < 3; k++) { r[k] = sub(mul(N[k], nv2), Vw[k]); r[k] = add(r[k], mul(al, sub(N[k], r[k]))); }
    env4(N, S(1), E); env4(r, rough, R);
    v4 rx = sub(S(1), rough), ry = add(mul(rough, S(-.0275f)), S(.0425f)), rz = add(mul(rough, S(-.572f)), S(1.04f)), rw = add(mul(rough, S(.022f)), S(-.04f));
    v4 a4 = add(mul(vmin(mul(rx, rx), exp2v(mul(NV, S(-9.28f)))), rx), ry), fx = add(mul(a4, S(-1.04f)), rz), fy = add(mul(a4, S(1.04f)), rw), Ems = sub(S(1), add(fx, fy));
    for (int k = 0; k < 3; k++) {
      v4 ss = add(mul(F0[k], fx), fy), fa = add(F0[k], mul(sub(S(1), F0[k]), S(.047619f))), ms = mul(dvd(mul(ss, fa), sub(S(1), mul(Ems, fa))), Ems);
      Is[k] = add(mul(R[k], ss), mul(ms, E[k])); tot = vmax(tot, add(ss, ms));
    }
    v4 so = S(1);
    if (ANY(tO)) { f32 a[4], b[4]; wasm_v128_store(a, add(NV, ao)); for (int i = 0; i < 4; i++) b[i] = log2a(fmx(a[i], 1e-6f)); so = sat(add(sub(exp2v(mul(wasm_v128_load(b), exp2v(add(mul(rough, S(-16)), S(-1))))), S(1)), ao)); }
    v4 dk = mul(sub(S(1), tot), S(3.14159265f));
    dk = sel(S(0), dk, wasm_f32x4_eq(spec, S(0)));
    for (int k = 0; k < 3; k++) { Di[k] = add(Di[k], mul(E[k], dk)); Sp[k] = add(Sp[k], mul(Is[k], so)); }
  }
  if (rev >= 181 && (F.env || rev >= 186)) {
    v4 E[4], R[4], r[3], nv2 = dot3(N, Vw), so = S(1), td = wasm_v128_and(add(ssd, msd), shiny), G[3] = { S(0), S(0), S(0) }; nv2 = add(nv2, nv2);
    for (int k = 0; k < 3; k++) { r[k] = sub(mul(N[k], nv2), Vw[k]); r[k] = add(r[k], mul(al2, sub(N[k], r[k]))); }
    if (ANY(tO)) { f32 a[4], b[4]; wasm_v128_store(a, add(NV, ao)); for (int i = 0; i < 4; i++) b[i] = log2a(fmx(a[i], 1e-6f)); so = sat(add(sub(exp2v(mul(wasm_v128_load(b), exp2v(add(mul(rough, S(-16)), S(-1))))), S(1)), ao)); }
    if (rev >= 186) for (int k = 0; k < 3; k++) Di[k] = mul(Di[k], sub(S(1), td));
    if (rev >= 188) {                                   // ambient and sky light are reflected too
      for (int k = 0; k < 3; k++) G[k] = S(F.amb[k]*.318309886f);
      if (hemi) {
        v4 q[3] = { r[0], r[1], r[2] }, t = dvd(add(al, al), add(S(1), al)); norm3(q); t = mul(t, t); const Light *l = (Light *)F.lights;
        for (u32 li = 0; li < F.nLights; li++, l++) if (l->type == 2) {
          v4 x[3] = { S(l->p[0]), S(l->p[1]), S(l->p[2]) }, d = dot3(q, x), d2 = mul(d, d), u = sat(add(dvd(d, vmax(mul(S(2), sqr(add(d2, mul(t, sub(S(1), d2))))), S(2e-4f))), S(.5f)));
          for (int k = 0; k < 3; k++) G[k] = add(G[k], mul(add(S(l[1].c[k]), mul(u, S(l->c[k] - l[1].c[k]))), S(.318309886f))); li++; l++;
        }
      }
    }
    if (F.env) { env4(N, S(1), E); env4(r, rough, R); }
    if (rev == 181) { v4 m = S(0); for (int k = 0; k < 3; k++) { v4 f = add(mul(F0[k], fx), fy), a = add(F0[k], mul(sub(S(1), F0[k]), S(.047619f))); m = vmax(m, add(f, mul(dvd(mul(f, a), sub(S(1), mul(lack, a))), lack))); } td = wasm_v128_and(m, shiny); }
    for (int k = 0; k < 3; k++) {
      v4 b = base[k], sm = add(mul(b, fx), fy), fa = add(b, mul(sub(S(1), b), S(.047619f))), mm = mul(dvd(mul(sm, fa), sub(S(1), mul(lack, fa))), lack), ss = add(ssd, mul(metal, sub(sm, ssd))), ms = add(msd, mul(metal, sub(mm, msd))), I = S(0), o = so;
      if (rev == 181) { v4 a = add(F0[k], mul(sub(S(1), F0[k]), S(.047619f))); ss = add(mul(F0[k], fx), fy); ms = mul(dvd(mul(ss, a), sub(S(1), mul(lack, a))), lack); }
      if (F.env) { I = rev >= 188 ? mul(R[k], add(ss, ms)) : add(mul(R[k], ss), mul(ms, E[k])); Di[k] = add(Di[k], sel(S(0), mul(E[k], mul(sub(S(1), td), S(3.14159265f))), wasm_v128_not(shiny))); }
      if (rev >= 188) { I = add(I, mul(G[k], add(ss, ms))); if (ANY(tO)) { o = bounce(so, F0[k]); aod[k] = sel(bounce(ao, mul(b, sub(S(1), metal))), ao, shiny); } }
      Sp[k] = add(Sp[k], mul(I, o));
    }
  }
  v4 kd = mul(sub(S(1), metal), S(.318309886f)), U = wasm_i32x4_ne(wasm_u32x4_make(un[0], un[1], un[2], un[3]), wasm_i32x4_splat(0));
  for (int k = 0; k < 3; k++) { o->d[k] = sel(S(1), mul(add(D[k], mul(Di[k], aod[k])), kd), U); o->s[k] = sel(S(0), add(mul(Sp[k], spec), emi[k]), U); o->n[k] = N[k]; }
  o->rough = al;
}
static __attribute__((noinline)) void shade_old(TileCtx *c, const u32 *id, v4 px, v4 py, Lit *o, v4 *bb, int coh) { shade_as(170, c, id, px, py, o, bb, coh); }
static __attribute__((noinline)) void shade_new(TileCtx *c, const u32 *id, v4 px, v4 py, Lit *o, v4 *bb, int coh) { shade_as(F.rev, c, id, px, py, o, bb, coh); }
INL void shade4(TileCtx *c, const u32 *id, v4 px, v4 py, Lit *o, v4 *bb, int coh) { (F.rev < 181 ? shade_old : shade_new)(c, id, px, py, o, bb, coh); }
INL void tonemap(v4 *c) {
  v4 g = S(F.expo);
  if (F.tone == 1) { for (int k = 0; k < 3; k++) c[k] = mul(c[k], g); return; }                                        // linear
  if (F.tone == 2) { for (int k = 0; k < 3; k++) { v4 x = mul(c[k], g); c[k] = dvd(x, add(x, S(1))); } return; }       // Reinhard
  if (F.tone == 4) {                                                                                                    // ACES filmic
    v4 r = mul(c[0], S(F.expo/.6f)), y = mul(c[1], S(F.expo/.6f)), b = mul(c[2], S(F.expo/.6f)), q[3] = {
      add(add(mul(r, S(.59719f)), mul(y, S(.35458f))), mul(b, S(.04823f))), add(add(mul(r, S(.076f)), mul(y, S(.90834f))), mul(b, S(.01566f))), add(add(mul(r, S(.0284f)), mul(y, S(.13383f))), mul(b, S(.83777f))) };
    for (int k = 0; k < 3; k++) q[k] = dvd(sub(mul(q[k], add(q[k], S(.0245786f))), S(.000090537f)), add(mul(q[k], add(mul(q[k], S(.983729f)), S(.432951f))), S(.238081f)));
    c[0] = add(add(mul(q[0], S(1.60475f)), mul(q[1], S(-.53108f))), mul(q[2], S(-.07367f))); c[1] = add(add(mul(q[0], S(-.10208f)), mul(q[1], S(1.10813f))), mul(q[2], S(-.00605f)));
    c[2] = add(add(mul(q[0], S(-.00327f)), mul(q[1], S(-.07276f))), mul(q[2], S(1.07602f))); return;
  }
  if (F.tone == 7) {                                                                                                    // Khronos PBR neutral
    for (int k = 0; k < 3; k++) c[k] = mul(c[k], g);
    v4 x = vmin(c[0], vmin(c[1], c[2])), of = sel(sub(x, mul(S(6.25f), mul(x, x))), S(.04f), wasm_f32x4_lt(x, S(.08f)));
    for (int k = 0; k < 3; k++) c[k] = sub(c[k], of);
    v4 pk = vmax(c[0], vmax(c[1], c[2])), hot = wasm_f32x4_ge(pk, S(.76f)); if (!wasm_v128_any_true(hot)) return;
    v4 np = sub(S(1), dvd(S(.0576f), add(pk, S(.24f - .76f)))), s = dvd(np, vmax(pk, S(1e-6f))), m = sub(S(1), dvd(S(1), add(mul(S(.15f), sub(pk, np)), S(1))));
    for (int k = 0; k < 3; k++) { v4 y = mul(c[k], s); c[k] = sel(add(y, mul(m, sub(np, y))), c[k], hot); }
  }
}
INL v4 pack(const v4 *in, v4 a) {                        // linear -> sRGB8 + alpha
  v4 r = wasm_i32x4_shl(wasm_i32x4_trunc_sat_f32x4(add(mul(sat(a), S(255)), S(.5f))), 24), c[3] = { in[0], in[1], in[2] };
  if (F.tone) tonemap(c);
  for (int k = 0; k < 3; k++) {
    v4 x = sat(c[k]), s1 = sqr(x), s2 = sqr(s1), s3 = sqr(s2);
    v4 y = sub(add(mul(S(.662002687f), s1), mul(S(.684122060f), s2)), add(mul(S(.323583601f), s3), mul(S(.0225411470f), x)));
    y = sel(mul(x, S(12.92f)), y, wasm_f32x4_lt(x, S(.0031308f)));
    r = wasm_v128_or(r, wasm_i32x4_shl(wasm_i32x4_trunc_sat_f32x4(add(mul(sat(y), S(255)), S(.5f))), k*8));
  }
  return r;
}

static const u32 dbgcol[3] = { 0xffb06020, 0xff30c0f0, 0xff3030e0 };   // ABGR: 8x8 blue, 4x4 yellow, per-pixel red
INL void put(u32 *dst, v4 c, int dbg) {
  if (F.debug) c = sel(c, wasm_u8x16_avgr(c, wasm_u32x4_splat(dbgcol[dbg])), wasm_u32x4_splat(0xff000000u));
  wasm_v128_store(dst, c);
}
// colour 4 arbitrary (triangle, position) pairs
INL v4 colour4(TileCtx *c, const u32 *id, v4 px, v4 py, v4 *bb, int coh, v4 (*seat)[3]) {
  v4 col[3]; Lit l; shade4(c, id, px, py, &l, bb, coh); if (seat) for (u32 s = 0; s < F.nS; s++) for (int k = 0; k < 3; k++) seat[s][k] = l.seat[s][k]; c->samples += 4;
  for (int k = 0; k < 3; k++) col[k] = add(mul(l.b[k], l.d[k]), l.s[k]);
  return pack(col, l.b[3]);
}
static void shade_px(TileCtx *c, int x, int y) {        // 4x1 pixels, fully shaded
  v4 ids = wasm_v128_load(c->id + AT(x, y)); int m = wasm_i32x4_bitmask(wasm_i32x4_eq(ids, wasm_i32x4_splat(0)));
  f32 *seat = (f32 *)F.seat + ((c->oy + y)*F.v[0].stride + c->ox + x)*3; v4 st[MAXS][3]; const u32 plane = F.v[0].stride*F.v[0].rows*3;   // where these pixels look in the shadow maps
  if (m == 15) { if (c->opaque) for (u32 s = 0; s < F.nS; s++) wasm_v128_store(seat + s*plane + 8, S(-1)); return; }
  _Alignas(16) u32 id[4]; wasm_v128_store(id, ids);
  if (m) { u32 g = id[__builtin_ctz(~m)]; for (int i = 0; i < 4; i++) if (!id[i]) id[i] = g; }
  put(c->src + y*TILE + x, colour4(c, id, add(S(c->ox + x + .5f), wasm_f32x4_const(0,1,2,3)), S(c->oy + y + .5f), c->bb[c->curb], 1, st), 2);
  if (c->opaque) for (u32 s = 0; s < F.nS; s++) { st[s][2] = sel(S(-1), st[s][2], wasm_i32x4_eq(ids, wasm_i32x4_splat(0))); for (int k = 0; k < 3; k++) wasm_v128_store(seat + s*plane + k*4, st[s][k]); }
  c->samples -= __builtin_popcount(m);
}
INL f32 range4(v4 v) { f32 q[4]; wasm_v128_store(q, v); return fmx(fmx(q[0],q[1]),fmx(q[2],q[3])) - fmn(fmn(q[0],q[1]),fmn(q[2],q[3])); }

// Try to light an n*n block from its 4 corners. Returns 0 if that would be visibly wrong, -1 if only a shadow edge is in the way.
static int interp_block(TileCtx *c, int x, int y, int n) {
  int o = AT(x, y), e = n - 1; const u32 *id = c->id + o; const f32 *z = c->iw + o;
  _Alignas(16) u32 k[4] = { id[0], id[e], id[e*ST], id[e*ST + e] };
  if (!k[0] || !k[1] || !k[2] || !k[3]) return 0;
  if (drawOf(k[0])->detail) return 0;                   // per-pixel maps change the lighting itself
  // 1. one smooth surface?
  u32 g = TRI(k[0])->group, last = k[0]; int one = 1;
  for (int j = 0; j < n; j++) for (int i = 0; i < n; i += 4) {
    v4 v = wasm_v128_load(id + j*ST + i);
    if (wasm_i32x4_all_true(wasm_i32x4_eq(v, wasm_u32x4_splat(last)))) continue;
    one = 0;
    for (int q = 0; q < 4; q++) { u32 t = id[j*ST + i + q]; if (t != last) { if (!t || TRI(t)->group != g) return 0; last = t; } }
  }
  f32 inv = 1.f/e; v4 fx0 = wasm_f32x4_const(0,1,2,3);
  if (!one && drawOf(k[0])->facet) return 0;
  if (!one) {                                           // 2. no depth fold (surface overlapping itself)
    f32 z0 = z[0], z1 = z[e], z2 = z[e*ST], z3 = z[e*ST + e]; v4 lim = S(.02f*z0);
    for (int j = 0; j < n; j++) {
      f32 t = j*inv, a = z0 + t*(z2 - z0), b = z1 + t*(z3 - z1);
      for (int i = 0; i < n; i += 4) {
        v4 zi = add(S(a), mul(S((b - a)*inv), add(fx0, S(i))));
        if (wasm_v128_any_true(wasm_f32x4_gt(vabs(sub(zi, wasm_v128_load(z + j*ST + i))), lim))) return 0;
      }
    }
  }
  // 3. shade the corners
  f32 X = c->ox + x + .5f, Y = c->oy + y + .5f; Lit l; v4 cc[3];
  shade4(c, k, wasm_f32x4_make(X, X+e, X, X+e), wasm_f32x4_make(Y, Y, Y+e, Y+e), &l, c->bb[c->curb], -1); c->samples += 4;
  if (l.cone) return 0;
  if (l.smix) return -1;                                // a shadow edge crosses this block
  // 4. lighting smooth enough? contrast in display space, and normal spread vs. highlight width
  const Draw *d = drawOf(k[0]); f32 thr = c->thr;
  for (int q = 0; q < 3; q++) { v4 x = add(l.d[q], l.s[q]); if (F.tone) { x = mul(x, S(F.expo)); x = dvd(x, add(x, S(.5f))); } if (range4(sqr(sat(x))) > thr) return 0; }
  if (!one || !TRI(k[0])->flat) {
    f32 r = 0, al[4]; for (int q = 0; q < 3; q++) r = fmx(r, range4(l.n[q]));
    wasm_v128_store(al, l.rough); if (r > al[0]*thr*8.f) return 0;
  }
  int tex = d->tex; Plane pl; UV uv;
  if (!tex) for (int q = 0; q < 3; q++) l.s[q] = add(l.s[q], mul(l.d[q], S(d->col[q])));
  f32 lod[4], su = 0, sv = 0, ux = 0, uy = 0, vx = 0, vy = 0; const Tri *tr = TRI(k[0]); int line = tex && one;
  if (line) {                                           // u/w, v/w and 1/w are linear on screen; the mip level nearly so
    const Vert *a = VERTS + tr->v[0], *b = VERTS + tr->v[1], *g = VERTS + tr->v[2]; const Tex *t = (Tex *)tex;
    f32 e1u = b->u - a->u, e2u = g->u - a->u, e1v = b->v - a->v, e2v = g->v - a->v;
    su = a->u*tr->iw0; ux = a->u*tr->iwA + tr->q1A*e1u + tr->q2A*e2u; uy = a->u*tr->iwB + tr->q1B*e1u + tr->q2B*e2u;
    sv = a->v*tr->iw0; vx = a->v*tr->iwA + tr->q1A*e1v + tr->q2A*e2v; vy = a->v*tr->iwB + tr->q1B*e1v + tr->q2B*e2v;
    v4 dx = sub(wasm_f32x4_make(X, X+e, X, X+e), S(tr->x0)), dy = sub(wasm_f32x4_make(Y, Y, Y+e, Y+e), S(tr->y0)), w = dvd(S(1), add(S(tr->iw0), add(mul(dx, S(tr->iwA)), mul(dy, S(tr->iwB)))));
    v4 U = mul(w, add(S(su), add(mul(dx, S(ux)), mul(dy, S(uy))))), V = mul(w, add(S(sv), add(mul(dx, S(vx)), mul(dy, S(vy))))), tw = mul(w, S(t->w)), th = mul(w, S(t->h));
    v4 p = mul(tw, sub(S(ux), mul(U, S(tr->iwA)))), q = mul(th, sub(S(vx), mul(V, S(tr->iwA)))), m = mul(tw, sub(S(uy), mul(U, S(tr->iwB)))), n4 = mul(th, sub(S(vy), mul(V, S(tr->iwB))));
    wasm_v128_store(lod, mul(vmax(add(mul(p, p), mul(q, q)), add(mul(m, m), mul(n4, n4))), S(F.texk))); for (int q = 0; q < 4; q++) lod[q] = lod[q] > 1 ? .5f*log2a(lod[q]) : 0;
  }
  f32 s[3][4], dd[3][4]; for (int q = 0; q < 3; q++) { wasm_v128_store(s[q], l.s[q]); wasm_v128_store(dd[q], l.d[q]); }
  for (int j = 0; j < n; j++) {
    f32 t = j*inv; u32 *dst = c->src + (y + j)*TILE + x;
    for (int i = 0; i < n; i += 4) {
      v4 f = mul(add(fx0, S(i)), S(inv)), col[4];
      for (int q = 0; q < 3; q++) { f32 a = s[q][0] + t*(s[q][2]-s[q][0]), b = s[q][1] + t*(s[q][3]-s[q][1]); cc[q] = add(S(a), mul(f, S(b-a))); }
      col[3] = S(d->opacity);
      if (tex) {
        if (line) {
          v4 dx = sub(add(S(X + i), fx0), S(tr->x0)), w, *o = col; f32 dy = Y + j - tr->y0, h = (i + 1.5f)*inv; w = dvd(S(1), add(S(tr->iw0 + dy*tr->iwB), mul(dx, S(tr->iwA))));
          f32 l0 = lod[0] + t*(lod[2] - lod[0]), l1 = lod[1] + t*(lod[3] - lod[1]);
          tex4((Tex *)tex, mul(w, add(S(su + dy*uy), mul(dx, S(ux)))), mul(w, add(S(sv + dy*vy), mul(dx, S(vx)))), l0 + h*(l1 - l0), o);
          for (int q = 0; q < 3; q++) col[q] = mul(col[q], S(d->col[q]));
          col[3] = mul(col[3], S(d->opacity));
        } else {
        const u32 *ip = id + j*ST + i; int sm = same4(ip); planes(&pl, ip, sm);
        uv4(ip, sm, &pl, add(S(X + i), fx0), S(Y + j), &uv); albedo4(ip, sm, &uv, col, 1); }
        for (int q = 0; q < 3; q++) { f32 a = dd[q][0] + t*(dd[q][2]-dd[q][0]), b = dd[q][1] + t*(dd[q][3]-dd[q][1]); cc[q] = add(cc[q], mul(col[q], add(S(a), mul(f, S(b-a))))); }
      }
      put(dst + i, pack(cc, col[3]), n == 8 ? 0 : 1);
    }
  }
  return 1;
}

// ---------- antialiasing ----------
static const _Alignas(16) f32 SX[4] = { .375f, .875f, .125f, .625f }, SY[4] = { .875f, .625f, .375f, .125f };
INL u32 grp(TileCtx *c, u32 id) { if (!id) return ~0u; if (id != c->lastid) { c->lastid = id; c->lastg = TRI(id)->group; } return c->lastg; }
INL v4 grpv(TileCtx *c, v4 ids) {
  _Alignas(16) u32 q[4]; wasm_v128_store(q, ids);
  if (same4(q)) return wasm_u32x4_splat(grp(c, q[0]));
  for (int i = 0; i < 4; i++) q[i] = grp(c, q[i]);
  return wasm_v128_load(q);
}
static int detect(TileCtx *c, u64 mask) {               // pixels next to an outline, crease or depth step
  int any = 0; __builtin_memset(c->em, 0, sizeof c->em); c->lastid = 0;
  for (; mask; mask &= mask - 1) {
    int b = __builtin_ctzll(mask), bx = (b & 7)*8, by = (b >> 3)*8;
    for (int y = by; y < by + 8; y++) for (int x = bx; x < bx + 8; x += 4) {
      const u32 *p = c->id + AT(x, y); v4 i = wasm_v128_load(p), n[4] = { wasm_v128_load(p-1), wasm_v128_load(p+1), wasm_v128_load(p-ST), wasm_v128_load(p+ST) };
      v4 d = wasm_i32x4_splat(0); for (int k = 0; k < 4; k++) d = wasm_v128_or(d, wasm_v128_xor(i, n[k]));
      if (!wasm_v128_any_true(d)) continue;
      v4 g = grpv(c, i), e = wasm_i32x4_splat(0); for (int k = 0; k < 4; k++) e = wasm_v128_or(e, wasm_i32x4_ne(g, grpv(c, n[k])));
      const f32 *z = c->iw + AT(x, y); v4 zc = wasm_v128_load(z), z2 = add(zc, zc), lim = mul(zc, S(.01f));
      e = wasm_v128_or(e, wasm_f32x4_gt(vabs(sub(add(wasm_v128_load(z-1), wasm_v128_load(z+1)), z2)), lim));
      e = wasm_v128_or(e, wasm_f32x4_gt(vabs(sub(add(wasm_v128_load(z-ST), wasm_v128_load(z+ST)), z2)), lim));
      u32 m = wasm_i32x4_bitmask(e); if (m) { c->em[y] |= (u64)m << x; any = 1; }
    }
  }
  return any;
}
INL v4 edgeS(const Tri *t, int i, v4 px, v4 py) {
  v4 e = add(mul(S(t->A[i]), sub(px, S(t->cx[i]))), mul(S(t->B[i]), sub(py, S(t->cy[i]))));
  return wasm_v128_or(wasm_f32x4_gt(e, S(0)), wasm_v128_and(wasm_f32x4_eq(e, S(0)), wasm_u32x4_splat(t->incl[i])));
}
INL u32 sample_rows(TileCtx *c, const Tri *t, u32 id, int y0, int y1, u64 range, const Cut *cut) {
  const v4 sx = wasm_v128_load(SX), sy = wasm_v128_load(SY); u32 hits = 0;
  for (int y = y0; y <= y1; y++) for (u64 m = c->em[y] & range; m; m &= m - 1) {
    int x = __builtin_ctzll(m), o = y*TILE + x; v4 px = add(S(c->ox + x), sx), py = add(S(c->oy + y), sy), old = wasm_v128_load(c->iws[o]);
    v4 z = add(add(S(t->iw0), mul(S(t->iwB), sub(py, S(t->y0)))), mul(S(t->iwA), sub(px, S(t->x0))));
    v4 oid = wasm_v128_load(c->ids[o]), nid = wasm_u32x4_splat(id), k = wasm_v128_or(wasm_f32x4_gt(z, old), wasm_v128_and(wasm_f32x4_eq(z, old), wasm_u32x4_gt(nid, oid)));
    if (!wasm_v128_any_true(k)) continue;
    k = wasm_v128_and(k, wasm_v128_and(edgeS(t,0,px,py), wasm_v128_and(edgeS(t,1,px,py), edgeS(t,2,px,py)))); if (!wasm_v128_any_true(k)) continue;
    if (cut) { k = wasm_v128_and(k, solid4(cut, px, py)); if (!wasm_v128_any_true(k)) continue; }
    wasm_v128_store(c->iws[o], sel(z, old, k)); wasm_v128_store(c->ids[o], sel(nid, oid, k)); hits++;
  }
  return hits;
}
static void sample_raster(TileCtx *c, const u32 *list, u32 n) {   // 4 samples per outline pixel, one SIMD test each
  int lo = 64, hi = -1; u64 used = 0; f32 far[64]; u32 cnt[64], fresh[64];
  __builtin_memset(far, 0, sizeof far); __builtin_memset(cnt, 0, sizeof cnt); __builtin_memset(fresh, 0, sizeof fresh);
  for (int y = 0; y < 64; y++) for (u64 m = c->em[y]; m; m &= m - 1) {
    int x = __builtin_ctzll(m), o = y*TILE + x, b = (y >> 3)*8 + (x >> 3); used |= 1ull << b; cnt[b]++; if (y < lo) lo = y;
    hi = y;
    wasm_v128_store(c->ids[o], wasm_i32x4_splat(0));
    if (!(c->sf[y] >> x & 1)) { c->sf[y] |= 1ull << x; wasm_v128_store(c->iws[o], S(c->iwSave[AT(x, y)])); }
  }
  for (u32 i = 0; i < n; i++) {
    u32 id = list[i]; const Tri *t = TRI(id); int x0 = t->ax0 - c->ox, x1 = t->ax1 - c->ox, y0 = t->ay0 - c->oy, y1 = t->ay1 - c->oy;
    if (x1 < 0 || y1 < lo || x0 > 63 || y0 > hi) continue;
    x0 = CLAMP(x0, 0, 63); x1 = CLAMP(x1, 0, 63); y0 = CLAMP(y0, lo, hi); y1 = CLAMP(y1, lo, hi); Cut cs; int cut = t->group >> 31, ready = 0;
    u64 range = (~0ull >> (63 - x1)) & (~0ull << x0);
    if (!cut && x1 - x0 < 12 && y1 - y0 < 12) { sample_rows(c, t, id, y0, y1, range, 0); continue; }   // small: just try its pixels
    u64 q = boxmask(x0, x1, y0, y1) & used; int big = q & (q - 1) ? 1 : 0;
    for (; q; q &= q - 1) {                             // block by block: skip those where it is behind every sample, off the triangle, or all hole
      int b = __builtin_ctzll(q), bx = (b & 7)*8, by = (b >> 3)*8, test = cut; f32 X = c->ox + bx, Y = c->oy + by;
      f32 mz = t->iw0 + t->iwA*(X + (t->iwA > 0 ? 8 : 0) - t->x0) + t->iwB*(Y + (t->iwB > 0 ? 8 : 0) - t->y0);
      if (mz*1.00001f < far[b] || (big && outside(t, X, Y, 8))) continue;
      if (cut) { if (!ready) { cut_setup(&cs, 0, t); ready = 1; } int k = cut_box(&cs, X, Y, 8, 8); if (!k) continue; if (k > 0) test = 0; }
      fresh[b] += sample_rows(c, t, id, by < y0 ? y0 : by, y1 < by + 7 ? y1 : by + 7, range & 0xffull << bx, test ? &cs : 0);
      if (fresh[b] >= cnt[b]) {                         // enough new samples to be worth looking up the farthest again
        v4 f = S(1e30f); fresh[b] = 0;
        for (int y = by; y < by + 8; y++) for (u64 m = c->em[y] & 0xffull << bx; m; m &= m - 1) f = vmin(f, wasm_v128_load(c->iws[y*TILE + __builtin_ctzll(m)]));
        far[b] = hmin(f);
      }
    }
  }
}
INL v4 unpack(u32 p) { return wasm_f32x4_convert_u32x4(wasm_u32x4_extend_low_u16x8(wasm_u16x8_extend_low_u8x16(wasm_v128_load32_zero(&p)))); }
INL u32 pack1(v4 a) { a = wasm_i32x4_trunc_sat_f32x4(add(a, S(.5f))); a = wasm_u16x8_narrow_i32x4(a, a); return wasm_i32x4_extract_lane(wasm_u8x16_narrow_i16x8(a, a), 0); }
INL v4 premul(u32 p, int opaque) {                      // rgb*a, a (a in 0..1)
  v4 v = unpack(p); f32 a = opaque ? 1.f : wasm_f32x4_extract_lane(v, 3)*(1.f/255.f);
  return wasm_f32x4_replace_lane(mul(v, S(a)), 3, a);
}
INL v4 over(v4 pre, u32 dst) { f32 a = wasm_f32x4_extract_lane(pre, 3); return wasm_f32x4_replace_lane(add(pre, mul(unpack(dst), S(1 - a))), 3, 255); }
typedef struct { u32 id[4], e[4], n; f32 x[4], y[4], w[4]; } Queue;
static void flush(TileCtx *c, Queue *q, int opaque) {
  if (!q->n) return;
  for (u32 i = q->n; i < 4; i++) { q->id[i] = q->id[0]; q->x[i] = q->x[0]; q->y[i] = q->y[0]; }
  v4 bb[MAXS*2]; for (u32 k = 0; k < F.nS*2; k++) bb[k] = S(1e9f);
  u32 p[4]; wasm_v128_store(p, colour4(c, q->id, wasm_v128_load(q->x), wasm_v128_load(q->y), bb, 0, 0));
  for (u32 i = 0; i < q->n; i++) {
    c->eacc[q->e[i]] = add(c->eacc[q->e[i]], mul(premul(p[i], opaque), S(q->w[i])));
    int o = c->epos[q->e[i]], b = (o >> 9)*8 + ((o & 63) >> 3); for (u32 k = 0; k < F.nS*2; k++) c->eb[b][k] = vmin(c->eb[b][k], bb[k]);
  }
  q->n = 0;
}
static void resolve(TileCtx *c, int opaque) {
  Queue q; q.n = 0; u32 ne = 0;
  for (int y = 0; y < 64; y++) for (u64 m = c->em[y]; m; m &= m - 1) {
    int x = __builtin_ctzll(m), o = y*TILE + x, r = AT(x, y), cN = 0; u32 cid = c->id[r], cg = grp(c, cid); f32 cz = c->iw[r];
    u32 seen[4], k = 0; f32 sx[4], sy[4], w[4];
    for (int s = 0; s < 4; s++) {
      u32 id = c->ids[o][s]; if (!id) continue;
      if (cid && (id == cid || (grp(c, id) == cg && __builtin_fabsf(c->iws[o][s] - cz) < .03f*cz))) { cN++; continue; }
      u32 g = grp(c, id), j = 0; while (j < k && seen[j] != g) j++;
      if (j < k) { w[j] += .25f; continue; }
      seen[k] = g; sx[k] = c->ox + x + SX[s]; sy[k] = c->oy + y + SY[s]; w[k] = .25f;
      // keep the id with its slot: slots are pushed below once weights are known
      c->ids[o][k] = id; k++;
    }
    c->epos[ne] = o; c->eacc[ne] = cN ? mul(premul(c->src[o], opaque), S(cN*.25f)) : S(0);
    for (u32 j = 0; j < k; j++) {
      q.id[q.n] = c->ids[o][j]; q.x[q.n] = sx[j]; q.y[q.n] = sy[j]; q.w[q.n] = w[j]; q.e[q.n] = ne;
      if (++q.n == 4) flush(c, &q, opaque);
    }
    ne++;
  }
  flush(c, &q, opaque);
  for (u32 e = 0; e < ne; e++) { int o = c->epos[e]; c->dst[o] = pack1(over(c->eacc[e], c->dst[o])); }
}

// ---------- one surface layer of a tile (all opaque geometry, or one transparent object) ----------
static void backdrop(TileCtx *c, u64 mask) {            // environment map as background, only where something can show it
  const View *w = &F.v[0];
  for (u64 q = mask; q; q &= q - 1) {
    int b = __builtin_ctzll(q), x = (b & 7)*8, y = (b >> 3)*8, open = 0; const Env *e = (Env *)F.bgenv;
    for (int j = y - 1; j < y + 9 && !open; j++) for (int i = x - 1; i < x + 9; i++) if (!c->id[AT(i, j)]) { open = 1; break; }
    if (open) for (int j = y; j < y + 8; j++) for (int i = x; i < x + 8; i += 4) {
      v4 px = add(S(c->ox + i + .5f), wasm_f32x4_const(0,1,2,3)), d[3] = { mul(add(sub(mul(px, S(2.f/w->W)), S(1)), S(w->p02)), S(1.f/w->p00)), S((1.f - (c->oy + j + .5f)*2.f/w->H + w->p12)/w->p11), S(-1) }, r[3], U, W, o[4];
      toworld(d, r); octa(r[0], r[1], r[2], &U, &W);
      if (e->levels == 2) {                             // already in display colours
        int N = e->size[0], R = N + 2; U = add(mul(U, S(N)), S(.5f)); W = add(mul(W, S(N)), S(.5f)); v4 ui = wasm_i32x4_trunc_sat_f32x4(U), wi = wasm_i32x4_trunc_sat_f32x4(W);
        v4 at = wasm_i32x4_add(wasm_i32x4_mul(wi, wasm_i32x4_splat(R)), ui), fx = wasm_i32x4_trunc_sat_f32x4(mul(sub(U, wasm_f32x4_convert_i32x4(ui)), S(32767))), fy = wasm_i32x4_trunc_sat_f32x4(mul(sub(W, wasm_f32x4_convert_i32x4(wi)), S(32767))), p[4];
        fx = wasm_v128_or(fx, wasm_i32x4_shl(fx, 16)); fy = wasm_v128_or(fy, wasm_i32x4_shl(fy, 16));
#define SKY(k) { const u32 *m = (u32 *)e->ptr[0] + wasm_i32x4_extract_lane(at, k); v4 A = wasm_i16x8_shl(wasm_u16x8_load8x8(m), 7), C = wasm_i16x8_shl(wasm_u16x8_load8x8(m + R), 7); \
          A = LERP(A, C, wasm_i32x4_shuffle(fy, fy, k, k, k, k)); C = wasm_i64x2_shuffle(A, A, 1, 0); p[k] = LERP(A, C, wasm_i32x4_shuffle(fx, fx, k, k, k, k)); }
        SKY(0) SKY(1) SKY(2) SKY(3)
        v4 half = wasm_i16x8_splat(64), a = wasm_i16x8_shr(wasm_i16x8_add(wasm_i64x2_shuffle(p[0], p[1], 0, 2), half), 7), g = wasm_i16x8_shr(wasm_i16x8_add(wasm_i64x2_shuffle(p[2], p[3], 0, 2), half), 7);
        wasm_v128_store(c->dst + j*TILE + i, wasm_u8x16_narrow_i16x8(a, g)); continue;
      }
      f32 u[4], v[4]; wasm_v128_store(u, U); wasm_v128_store(v, W);
      for (int k = 0; k < 4; k++) o[k] = octfetch(e->ptr[0], e->size[0], u[k], v[k]);
      transpose(o); for (int k = 0; k < 3; k++) o[k] = mul(o[k], S(F.bgint)); wasm_v128_store(c->dst + j*TILE + i, pack(o, S(1)));
    }
  }
}
// Which pixels see something different? A pixel's colour is a function of the triangles visible at its centre and, on
// outlines, at its 4 samples; t->h covers their geometry, material and lights. Compared after hidden surfaces are gone.
static u64 changed(TileCtx *c, u64 mask, u32 sky, const Block *B) {
  u64 live = 0; u32 id = 0, h = sky, *sig = (u32 *)F.sig + c->oy*F.v[0].stride + c->ox;
  for (u64 q = mask; q; q &= q - 1) {
    int b = __builtin_ctzll(q), x = (b & 7)*8, y = (b >> 3)*8; u64 any = 0;
    for (int j = y; j < y + 8; j++) {
      const u32 *v = c->id + AT(0, j); u32 *o = sig + j*F.v[0].stride; u64 m = 0;
      if (!(c->em[j] >> x & 255)) {                     // usual case: the whole row sees one triangle, the same as last time
        v4 l = wasm_v128_load(v + x), w = wasm_v128_load(v + x + 4), f = wasm_i32x4_splat(v[x]);
        if (!wasm_v128_any_true(wasm_v128_or(wasm_v128_xor(l, f), wasm_v128_xor(w, f)))) {
          if (v[x] != id) { id = v[x]; h = id ? TRI(id)->h : sky; }
          v4 g = wasm_i32x4_splat(h), a = wasm_i32x4_ne(wasm_v128_load(o + x), g), b2 = wasm_i32x4_ne(wasm_v128_load(o + x + 4), g);
          if (wasm_v128_any_true(wasm_v128_or(a, b2))) { m = (u64)(wasm_i32x4_bitmask(a) | wasm_i32x4_bitmask(b2) << 4) << x; wasm_v128_store(o + x, g); wasm_v128_store(o + x + 4, g); c->want[j] |= m; any |= m; }
          continue;
        }
      }
      for (int i = x; i < x + 8; i++) {
        if (v[i] != id) { id = v[i]; h = id ? TRI(id)->h : sky; }
        u32 g = h;
        if (c->em[j] >> i & 1) { u64 k = mix(h, 1); const u32 *e = c->ids[j*TILE + i]; for (int s = 0; s < 4; s++) k = mix(k, e[s] ? TRI(e[s])->h : sky); g = (u32)(k >> 16); }
        if (o[i] != g) { o[i] = g; m |= 1ull << i; }
      }
      c->want[j] |= m; any |= m;
    }
    if (c->se >> b & 1) for (int j = y; j < y + 8; j++) { u64 m = c->em[j] & 0xffull << x; c->want[j] |= m; any |= m; }   // or its outline pixels
    if (c->sd >> b & 1 && !(c->full >> b & 1)) {        // a shadow moved here: which pixels does it cross?
      if (B[b].mode & 16 || B[b].th) c->full |= 1ull << b; else for (int k4 = 0; k4 < 4; k4++) {
       int qx = x + (k4 & 1)*4, qy = y + (k4 >> 1)*4, corner = B[b].mode >> k4 & 1; v4 X[4], Y[4], Z[4];
       if (corner) { for (int j = qy; j < qy + 4; j++) c->want[j] |= 15ull << qx; any = 1; continue; }
       for (u32 s = 0; s < F.nS; s++) {                 // pixels that did not move look where they looked before
         const Shadow *sh = SHADOWS + s; const f32 *seat = (f32 *)F.seat + (s*F.v[0].rows*F.v[0].stride + (c->oy + qy)*F.v[0].stride + c->ox + qx)*3;
         v4 lo = S(1e9f), hi = S(-1e9f);
         for (int j = 0; j < 4; j++) {
           const f32 *q = seat + j*F.v[0].stride*3; X[j] = wasm_v128_load(q); Y[j] = wasm_v128_load(q + 4); Z[j] = wasm_v128_load(q + 8);
           v4 off = wasm_f32x4_lt(Z[j], S(0)); lo = vmin(lo, sel(S(1e9f), Z[j], off)); hi = vmax(hi, sel(S(-1e9f), Z[j], off));
         }
         f32 e = sh->reach, z1 = hmax(hi);
         if (!(z1 > 0 && shadow_moved(c, sh, hmin(vmin(vmin(X[0], X[1]), vmin(X[2], X[3]))) - e, hmin(vmin(vmin(Y[0], Y[1]), vmin(Y[2], Y[3]))) - e, hmax(vmax(vmax(X[0], X[1]), vmax(X[2], X[3]))) + e, hmax(vmax(vmax(Y[0], Y[1]), vmax(Y[2], Y[3]))) + e, hmin(lo), z1))) continue;
         for (int i = 0; i < 4; i++) {
           if ((c->want[qy + i] >> qx & 15) == 15) continue;
           v4 zz = Z[i]; f32 z1 = hmax(zz);
           if (z1 > 0 && shadow_moved(c, sh, hmin(X[i]) - e, hmin(Y[i]) - e, hmax(X[i]) + e, hmax(Y[i]) + e, hmin(sel(S(1e9f), zz, wasm_f32x4_lt(zz, S(0)))), z1)) { c->want[qy + i] |= 15ull << qx; any = 1; }
         }
       }
      }
      if (B[b].mode >> 5) any = 1;                      // a quarter kept from corner lighting only by a shadow edge gets another try
    }
    if (!any && !(c->full >> b & 1)) continue;
    live |= 1ull << b;
    if (B[b].th) c->full |= 1ull << b;                  // seen through glass: blend the whole block again
  }
  for (u64 q = c->full & mask; q; q &= q - 1) { int b = __builtin_ctzll(q); for (int j = 0; j < 8; j++) c->want[(b >> 3)*8 + j] |= 0xffull << (b & 7)*8; }
  return live;
}
static u64 layer(TileCtx *c, u64 mask, const u32 *list, u32 n, int opaque, u32 sky) {
  Block *B = (Block *)F.bbb + (c->oy / TILE * F.v[0].tx + c->ox / TILE)*64; unsigned char *lowq = (unsigned char *)F.lowq + (B - (Block *)F.bbb)/64;
  c->opaque = opaque; int edges = F.aa && detect(c, mask);
  if (edges) sample_raster(c, list, n);
  if (opaque) { if (!F.aa) __builtin_memset(c->em, 0, sizeof c->em); if (F.still) mask = changed(c, mask, sky, B); else __builtin_memset(c->want, 255, sizeof c->want); if (F.bgenv) backdrop(c, mask); }
  for (u64 q = mask; q; q &= q - 1) {
    int b = __builtin_ctzll(q), x = (b & 7)*8, y = (b >> 3)*8, focus = F.still, cov = 0; u32 last = 0, was = B[b].mode, mode = 0; c->curb = b;
    for (int j = 0; j < 8; j++) for (int i = 0; i < 8; i += 4) {
      v4 v = wasm_v128_load(c->id + AT(x + i, y + j)); int m = 15 ^ wasm_i32x4_bitmask(wasm_i32x4_eq(v, wasm_i32x4_splat(0)));
      if (!m) continue;
      cov += __builtin_popcount(m);
      if (!focus && !wasm_i32x4_all_true(wasm_i32x4_eq(v, wasm_u32x4_splat(last)))) for (int k = 0; k < 4; k++) { u32 id = c->id[AT(x+i+k, y+j)]; if (id && id != last) { last = id; focus |= drawOf(id)->moving; } }
    }
    c->covered += cov; c->thr = focus ? F.thr : F.thr*F.relax;
    if (cov && !focus && F.relax > 1 && F.adaptive) *lowq = 1;
    // A block lit from its corners depends on all of itself, so it is redone whole, as is one that stops being so.
    // Otherwise its four quarters are independent, and within a quarter that is lit per pixel, so are the 4x1 runs.
    int t8 = F.adaptive && cov == 64 ? interp_block(c, x, y, 8) : 0; if (t8 < 0) mode = 512;
    if (t8 > 0) { for (int j = y; j < y + 8; j++) c->out[j] |= 0xffull << x; if (opaque) B[b].mode = 16; continue; }
    if ((was & 16) || F.debug) for (int j = y; j < y + 8; j++) c->want[j] |= 0xffull << x;
    for (int by = 0; by < 8; by += 4) for (int bx = 0; bx < 8; bx += 4) {
      int s = x + bx, k = by/2 + bx/4, t = 0; u64 all = 15ull << s, any = 0; for (int j = y + by; j < y + by + 4; j++) any |= c->want[j] & all;
      if (!any && !(c->sd >> b & 1 && was >> (5 + k) & 1)) { mode |= was & 33u << k; continue; }
      if (F.adaptive && (t = interp_block(c, s, y + by, 4)) > 0) { mode |= 1u << k; for (int j = y + by; j < y + by + 4; j++) c->out[j] |= all; continue; }
      if (t < 0) mode |= 32u << k;
      for (int j = y + by; j < y + by + 4; j++) if ((was >> k & 1) || (c->want[j] & all)) { shade_px(c, s, j); c->out[j] |= all; }
    }
    for (int j = y; j < y + 8; j++) c->out[j] |= c->want[j] & 0xffull << x;
    if (opaque) B[b].mode = mode;
  }
  if (edges) for (int y = 0; y < 64; y++) c->em[y] &= c->out[y];
  for (u64 q = mask; q; q &= q - 1) {
    int b = __builtin_ctzll(q), x = (b & 7)*8, y = (b >> 3)*8;
    for (int j = y; j < y + 8; j++) for (int i = x; i < x + 8; i += 4) {
      if (!(c->out[j] >> i & 15)) continue;
      v4 cover = wasm_i32x4_ne(wasm_v128_load(c->id + AT(i, j)), wasm_i32x4_splat(0)); u32 e = c->em[j] >> i & 15;
      if (edges && e) cover = wasm_v128_andnot(cover, wasm_i32x4_make(-(int)(e & 1), -(int)(e >> 1 & 1), -(int)(e >> 2 & 1), -(int)(e >> 3 & 1)));
      if (!wasm_v128_any_true(cover)) continue;
      u32 *d = c->dst + j*TILE + i; v4 s = wasm_v128_load(c->src + j*TILE + i);
      if (opaque) { wasm_v128_store(d, sel(wasm_v128_or(s, wasm_u32x4_splat(0xff000000u)), wasm_v128_load(d), cover)); continue; }
      int m = wasm_i32x4_bitmask(cover); for (int k = 0; k < 4; k++) if (m >> k & 1) d[k] = pack1(over(premul(c->src[j*TILE + i + k], 0), d[k]));
    }
  }
  if (edges) resolve(c, opaque);
  return mask;
}
static void sort_ids(u32 *a, u32 n) {                   // draw order = id order
  for (u32 g = n/2; g; g /= 2) for (u32 i = g; i < n; i++) { u32 v = a[i], j = i; for (; j >= g && a[j-g] > v; j -= g) a[j] = a[j-g]; a[j] = v; }
}
static int woken(const TileCtx *c, const Shadow *s, const Look *l) {
  // only if a texel there crossed one of the depths compared: a shadow that stays a shadow wakes nobody
  u32 x0 = l->x0, y0 = l->y0, x1 = l->x1, y1 = l->y1, sb = F.ssize >> 3, q = s - SHADOWS; if (x0 > x1 || !(l->z1 >= c->slo[q] && l->z0 < c->shi[q])) return 0;
  if (!x0 && !y0 && x1 == (s->w - 1) >> 3 && y1 == (s->h - 1) >> 3) return 1;
  for (u32 y = y0; y <= y1; y++) for (u32 x = x0; x <= x1; x++) { u32 i = y*sb + x; if (((unsigned char *)s->dirty)[i] && l->z1 >= ((f32 *)s->lo)[i] && l->z0 < ((f32 *)s->hi)[i]) return 1; }
  return 0;
}
static void moved_range(TileCtx *c) {                   // the depths crossed anywhere in each map
  for (u32 q = 0; q < F.nS; q++) {
    const Shadow *s = SHADOWS + q; u32 sb = F.ssize >> 3; f32 lo = 1e30f, hi = -1e30f;
    for (u32 y = 0; y < s->h >> 3; y++) for (u32 x = 0; x < s->w >> 3; x += 8) { if (!*(u64 *)(s->dirty + y*sb + x)) continue; for (u32 k = x; k < x + 8; k++) { u32 i = y*sb + k; if (((unsigned char *)s->dirty)[i]) { lo = fmn(lo, ((f32 *)s->lo)[i]); hi = fmx(hi, ((f32 *)s->hi)[i]); } } }
    c->slo[q] = lo; c->shi[q] = hi;
  }
}
static void look(const Shadow *sh, Look *o, const v4 *bb, int whole) {
  f32 a[4], z[4]; wasm_v128_store(a, bb[0]); wasm_v128_store(z, bb[1]); int s = sh->w - 1, t = sh->h - 1; Look n = { 1, 0, 0, 0, z[0], -z[1] };   // empty box
  if (sh->eps) { n.z0 = sh->zb + (n.z0 - sh->zb)*(1 - sh->eps); n.z1 = sh->zb + (n.z1 - sh->zb)*(1 + sh->eps); }
  if (!(a[0] > 1e8f || a[0] > s || a[1] > t || a[2] > 0 || a[3] > 0)) { n.x0 = CLAMP((int)a[0], 0, s) >> 3; n.y0 = CLAMP((int)a[1], 0, t) >> 3; n.x1 = CLAMP((int)-a[2], 0, s) >> 3; n.y1 = CLAMP((int)-a[3], 0, t) >> 3; }
  if (!whole && o->x0 <= o->x1) {                       // the part that was kept still looks where it did
    if (n.x0 > n.x1) return;
    if (o->x0 < n.x0) n.x0 = o->x0;
    if (o->y0 < n.y0) n.y0 = o->y0;
    if (o->x1 > n.x1) n.x1 = o->x1;
    if (o->y1 > n.y1) n.y1 = o->y1;
    n.z0 = fmn(n.z0, o->z0); n.z1 = fmx(n.z1, o->z1);
  }
  *o = n;
}
static void tile(u32 ti, TileCtx *c, u32 tid, u64 fh) {
  const View *w = &F.v[0]; u64 h = tile_hash(w, ti, fh), *old = (u64 *)w->hashes + ti, *bh = (u64 *)F.bhash + ti*64, sd = 0, mask = ~0ull, bg = fh | 1;
  unsigned char *lowq = (unsigned char *)F.lowq + ti; int same = F.reuse && *old == h; Block *B = (Block *)F.bbb + ti*64; u32 m;
  c->sd = c->se = 0;
  if (F.sdirtyAny && F.reuse && F.still) for (int b = 0; b < 64; b++) for (u32 s = 0; s < F.nS; s++) { c->sd |= (u64)woken(c, SHADOWS + s, B[b].px + s) << b; c->se |= (u64)woken(c, SHADOWS + s, B[b].edge + s) << b; }   // did a shadow change where this block looks?
  sd = c->sd | c->se;
  if (same && !sd) {
    if (!*lowq) return;
    if (__atomic_fetch_add(&F.refined, 1, __ATOMIC_RELAXED) >= F.quota) { __atomic_fetch_add(&F.lowqLeft, 1, __ATOMIC_RELAXED); return; }
    *old = 0;
  }
  c->shadow = 0; c->ox = ti % w->tx * TILE; c->oy = ti / w->tx * TILE;
  u32 n = fill_list(w, c, ti, &m), refine = same && !sd; c->full = 0;
  if (F.still && F.reuse) {                             // which 8x8 blocks see something different?
    u64 nb[64], th[64], diff = 0; for (int b = 0; b < 64; b++) { nb[b] = bg; th[b] = 0; }
    for (u32 i = 0; i < LISTN; i++) {
      if (i == n) i = m;
      if (i >= LISTN) break;
      u32 id = c->list[i]; const Tri *t = TRI(id); u64 q = trimask(c, t); int big = __builtin_popcountll(q) > 4; u64 k = mix(t->h, id);
      for (; q; q &= q - 1) { int b = __builtin_ctzll(q); if (!big || !outside(t, c->ox + (b & 7)*8 - 1, c->oy + (b >> 3)*8 - 1, 10)) { nb[b] += k; if (i >= m) th[b] += k; } }
    }
    for (int b = 0; b < 64; b++) { if (nb[b] != bh[b]) diff |= 1ull << b; if (!bh[b] || th[b] != B[b].th) c->full |= 1ull << b; bh[b] = nb[b]; B[b].th = th[b]; }
    mask = refine ? ~0ull : diff | sd; if (refine || F.relax > 1 || F.debug) c->full = ~0ull;
  } else { c->full = ~0ull; for (int b = 0; b < 64; b++) { bh[b] = 0; B[b].th = 0; } }
  *old = h;
  int cw = w->stride - c->ox, ch = w->rows - c->oy; mask &= boxmask(0, cw - 1, 0, ch - 1);
  if (!mask) return;
  if (refine || !F.still || mask == boxmask(0, cw - 1, 0, ch - 1)) *lowq = 0;
  const u64 L = 0x0101010101010101ull; u64 r = mask | (mask & ~(L << 7)) << 1 | (mask & ~L) >> 1; r |= r << 8 | r >> 8;
  __builtin_memset(c->id, 0, sizeof c->id); __builtin_memset(c->iw, 0, sizeof c->iw); __builtin_memset(c->hiz, 0, sizeof c->hiz); __builtin_memset(c->sf, 0, sizeof c->sf);
  __builtin_memset(c->iwSave, 0, sizeof c->iwSave); __builtin_memset(c->want, 0, sizeof c->want); __builtin_memset(c->out, 0, sizeof c->out);
  for (int i = 0; i < TILE*TILE; i += 4) wasm_v128_store(c->dst + i, wasm_u32x4_splat(F.bg));
  for (int b = 0; b < 64; b++) for (u32 k = 0; k < F.nS*2; k++) c->bb[b][k] = c->eb[b][k] = S(1e9f);
  for (u32 i = 0; i < n; i++) raster(c, TRI(c->list[i]), c->list[i], r, F.aa);
  mask = layer(c, mask, c->list, n, 1, (u32)(fh >> 20) | 1); if (!mask) return;
  F.tilesDrawn[tid]++; c->blocks += __builtin_popcountll(mask);
  if (m < LISTN) {
    sort_ids(c->list + m, LISTN - m);
    for (u32 i = m, e; i < LISTN; i = e) {
      u32 dr = TRI(c->list[i])->draw; u64 lm = 0; const Draw *d = DRAWS + dr;
      for (e = i; e < LISTN && TRI(c->list[e])->draw == dr; e++) lm |= trimask(c, TRI(c->list[e]));
      if (!(lm &= mask)) continue;
      __builtin_memset(c->id, 0, sizeof c->id); __builtin_memcpy(c->iwSave, c->iw, sizeof c->iw); __builtin_memcpy(c->hizSave, c->hiz, sizeof c->hiz);
      for (u32 k = i; k < e; k++) raster(c, TRI(c->list[k]), c->list[k], r, F.aa);
      layer(c, lm, c->list + i, e - i, 0, 0);
      if (!d->dw) { __builtin_memcpy(c->iw, c->iwSave, sizeof c->iw); __builtin_memcpy(c->hiz, c->hizSave, sizeof c->hiz); __builtin_memset(c->sf, 0, sizeof c->sf); }
    }
  }
  for (u64 q = mask; q; q &= q - 1) {
    int b = __builtin_ctzll(q), x = (b & 7)*8, y = (b >> 3)*8;
    u64 whole = ~0ull;
    for (int j = y; j < y + 8; j++) {
      u32 *o = (u32 *)F.color + (c->oy + j)*w->stride + c->ox + x, *d = c->dst + j*TILE + x, m = c->out[j] >> x & 255; if (m != 255) whole = 0;
      if (m == 255) { wasm_v128_store(o, wasm_v128_load(d)); wasm_v128_store(o + 4, wasm_v128_load(d + 4)); } else for (; m; m &= m - 1) { int i = __builtin_ctz(m); o[i] = d[i]; }
    }
    for (u32 s = 0; s < F.nS; s++) { look(SHADOWS + s, B[b].px + s, c->bb[b] + s*2, whole); look(SHADOWS + s, B[b].edge + s, c->eb[b] + s*2, whole); }
  }
  for (int y = 0; y < 64; y++) c->pixels += __builtin_popcountll(c->out[y]);
  __builtin_memcpy((u64 *)F.touched + ti*64, c->out, sizeof c->out);
}

// ---------- enlarging a frame drawn at a low resolution ----------
// Twice the size. Each new pixel is a weighted sum of 4x4 small ones; the 72 sets of weights, one per edge direction, straightness
// and strength, were learned from pairs of small and full frames (the idea of RAISR, Romano et al. 2016). Blocks without contrast
// are just interpolated, and areas that did not change since the last frame are kept.
INL void classes(const u32 *p, int st, u32 *cl) {         // edge direction, straightness and strength for 4x4 pixels
  v4 L[8][2], X[6][2], Y[6][2], D[6][2];                  // luma of 8x8, then gradient products of 6x6 (in 8 wide rows)
  for (int y = 0; y < 8; y++) for (int h = 0; h < 2; h++) { v4 c = wasm_v128_load(p + (y - 2)*st - 2 + h*4), m = wasm_i32x4_const_splat(255);
    L[y][h] = add(add(mul(wasm_f32x4_convert_i32x4(wasm_v128_and(c, m)), S(.299f)), mul(wasm_f32x4_convert_i32x4(wasm_v128_and(wasm_u32x4_shr(c, 8), m)), S(.587f))), mul(wasm_f32x4_convert_i32x4(wasm_v128_and(wasm_u32x4_shr(c, 16), m)), S(.114f))); }
  for (int y = 0; y < 6; y++) {                           // columns 0..3 and 2..5 of the 6
    v4 a = L[y+1][0], b = L[y+1][1], n0 = L[y][0], n1 = L[y][1], s0 = L[y+2][0], s1 = L[y+2][1];
    v4 gx0 = sub(wasm_i32x4_shuffle(a, b, 2, 3, 4, 5), a), gx1 = sub(b, wasm_i32x4_shuffle(a, b, 2, 3, 4, 5));
    v4 d0 = sub(s0, n0), d1 = sub(s1, n1), gy0 = wasm_i32x4_shuffle(d0, d1, 1, 2, 3, 4), gy1 = wasm_i32x4_shuffle(d0, d1, 3, 4, 5, 6);
    X[y][0] = mul(gx0, gx0); X[y][1] = mul(gx1, gx1); Y[y][0] = mul(gy0, gy0); Y[y][1] = mul(gy1, gy1); D[y][0] = mul(gx0, gy0); D[y][1] = mul(gx1, gy1);
  }
#define ROW(M, y) add(add(M[y][0], wasm_i32x4_shuffle(M[y][0], M[y][1], 1, 2, 3, 5)), M[y][1])   /* sums of columns i, i+1, i+2; [0] holds 0..3, [1] holds 2..5 */
  v4 rx[6], ry[6], rd[6]; for (int y = 0; y < 6; y++) { rx[y] = ROW(X, y); ry[y] = ROW(Y, y); rd[y] = ROW(D, y); }
  for (int y = 0; y < 4; y++) {
    const v4 k = S(1.f/(9*4*65025.f)); v4 a = mul(add(add(rx[y], rx[y+1]), rx[y+2]), k), d = mul(add(add(ry[y], ry[y+1]), ry[y+2]), k), c = mul(add(add(rd[y], rd[y+1]), rd[y+2]), k);
    v4 x = sub(a, d), yy = add(c, c), h = mul(add(a, d), S(.5f)), s = mul(wasm_f32x4_sqrt(add(mul(x, x), mul(yy, yy))), S(.5f)), l1 = add(h, s), l2 = wasm_f32x4_max(sub(h, s), S(0));
    v4 ax = wasm_f32x4_abs(x), ay = wasm_f32x4_abs(yy), t = S(.41421356f), one = wasm_i32x4_const_splat(1);
    v4 hy = wasm_f32x4_gt(ay, mul(ax, t)), hx = wasm_f32x4_gt(ax, mul(ay, t)), nx = wasm_f32x4_lt(x, S(0)), ny = wasm_f32x4_lt(yy, S(0));
    // octant 0..7 counter-clockwise: 0 = +x, 2 = +y, 4 = -x, 6 = -y
    v4 o = wasm_v128_bitselect(wasm_v128_bitselect(one, wasm_i32x4_const_splat(2), hx), wasm_i32x4_const_splat(0), hy);
    o = wasm_v128_bitselect(wasm_i32x4_sub(wasm_i32x4_const_splat(4), o), o, nx); o = wasm_v128_bitselect(wasm_i32x4_sub(wasm_i32x4_const_splat(8), o), o, ny); o = wasm_v128_and(o, wasm_i32x4_const_splat(7));
    v4 co = wasm_i32x4_neg(wasm_i32x4_add(wasm_f32x4_lt(l2, mul(l1, S(.28994083f))), wasm_f32x4_lt(l2, mul(l1, S(.031141869f))))), g = wasm_i32x4_neg(wasm_i32x4_add(wasm_f32x4_gt(l1, S(6.4e-5f)), wasm_f32x4_gt(l1, S(1.6e-3f))));
    wasm_v128_store(cl + y*4, wasm_i32x4_add(wasm_i32x4_mul(o, wasm_i32x4_const_splat(9)), wasm_i32x4_add(wasm_i32x4_mul(co, wasm_i32x4_const_splat(3)), g)));
  }
}
static void enlarge(const u32 *src, int st, u32 *dst, int dt, int x0, int x1, int y0, int y1, const short *W) {
  const v4 lim = wasm_i8x16_splat(8);
  for (int y = y0; y < y1; y += 4) for (int x = x0; x < x1; x += 4) {
    const u32 *p = src + y*st + x; u32 *o = dst + 2*y*dt + 2*x; v4 lo = wasm_v128_load(p - st - 1), hi = lo;
    for (int j = -1; j < 5; j++) { v4 a = wasm_v128_load(p + j*st - 1), b = wasm_v128_load(p + j*st + 1); lo = wasm_u8x16_min(lo, wasm_u8x16_min(a, b)); hi = wasm_u8x16_max(hi, wasm_u8x16_max(a, b)); }
    lo = wasm_u8x16_min(lo, wasm_i32x4_shuffle(lo, lo, 2, 3, 0, 1)); lo = wasm_u8x16_min(lo, wasm_i32x4_shuffle(lo, lo, 1, 0, 3, 2)); hi = wasm_u8x16_max(hi, wasm_i32x4_shuffle(hi, hi, 2, 3, 0, 1)); hi = wasm_u8x16_max(hi, wasm_i32x4_shuffle(hi, hi, 1, 0, 3, 2));
    if (!wasm_v128_any_true(wasm_u8x16_sub_sat(wasm_i8x16_sub(hi, lo), lim))) {
      for (int j = 0; j < 4; j++) for (int s = 0; s < 2; s++) {     // 9 3 3 1 on 16 bit channels
        const u32 *r = p + j*st, *q = r + (s ? st : -st);
        for (int h = 0; h < 4; h += 2) {
#define W16(a) wasm_u16x8_load8x8(a)
          v4 c = wasm_i16x8_add(wasm_i16x8_mul(W16(r + h), wasm_i16x8_const_splat(3)), W16(q + h)), l = wasm_i16x8_add(wasm_i16x8_mul(W16(r + h - 1), wasm_i16x8_const_splat(3)), W16(q + h - 1)), g = wasm_i16x8_add(wasm_i16x8_mul(W16(r + h + 1), wasm_i16x8_const_splat(3)), W16(q + h + 1));
          c = wasm_i16x8_add(wasm_i16x8_mul(c, wasm_i16x8_const_splat(3)), wasm_i16x8_const_splat(8)); l = wasm_u16x8_shr(wasm_i16x8_add(c, l), 4); g = wasm_u16x8_shr(wasm_i16x8_add(c, g), 4);
          wasm_v128_store(o + (2*j + s)*dt + 2*h, wasm_u8x16_narrow_i16x8(wasm_i64x2_shuffle(l, g, 0, 2), wasm_i64x2_shuffle(l, g, 1, 3)));
        }
      }
      continue;
    }
    _Alignas(16) u32 cl[16]; classes(p, st, cl);
    for (int j = 0; j < 4; j++) {
      v4 P[5][7];                                          // pairs of neighbours, rgba interleaved: r0 r1 g0 g1 b0 b1 a0 a1
      for (int k = 0; k < 5; k++) { const u32 *r = p + (j + k - 2)*st - 2; for (int i = 0; i < 7; i++) { v4 c = wasm_v128_load64_zero(r + i); P[k][i] = wasm_u16x8_extend_low_u8x16(wasm_i8x16_shuffle(c, c, 0,4,1,5,2,6,3,7, 0,4,1,5,2,6,3,7)); } }
      for (int i = 0; i < 4; i++) {
        const short *k = W + cl[j*4 + i]*64; v4 out[4];
        for (int ph = 0; ph < 4; ph++, k += 16) {
          int a = ph >> 1, b = i + (ph & 1); v4 s = wasm_i32x4_const_splat(4096), k0 = wasm_v128_load(k), k1 = wasm_v128_load(k + 8);
#define DOT(r, c, kk, n) s = wasm_i32x4_add(s, wasm_i32x4_dot_i16x8(P[a + r][b + c], wasm_i32x4_shuffle(kk, kk, n, n, n, n)));
          DOT(0, 0, k0, 0) DOT(0, 2, k0, 1) DOT(1, 0, k0, 2) DOT(1, 2, k0, 3) DOT(2, 0, k1, 0) DOT(2, 2, k1, 1) DOT(3, 0, k1, 2) DOT(3, 2, k1, 3)
          out[ph] = wasm_i32x4_shr(s, 13);
        }
        v4 r = wasm_u8x16_narrow_i16x8(wasm_i16x8_narrow_i32x4(out[0], out[1]), wasm_i16x8_narrow_i32x4(out[2], out[3]));
        r = wasm_v128_or(r, wasm_i32x4_const_splat((int)0xff000000)); wasm_v128_store64_lane(o + 2*j*dt + 2*i, r, 0); wasm_v128_store64_lane(o + (2*j + 1)*dt + 2*i, r, 1);
      }
    }
  }
}
static void keep_small(u32 t) {                          // 32 rows: copy them into the padded picture and note what changed
  const View *w = F.v; int W = w->W, H = w->H, st = (W + 23) & ~7, tx = (W + 31) >> 5, y1 = t*32 + 32 < H ? t*32 + 32 : H; u32 *f = (u32 *)F.bigdirty + t*tx; for (int i = 0; i < tx; i++) f[i] = F.bigall;
  for (int y = t*32; y < y1; y++) {
    const u32 *s = (u32 *)F.color + y*w->stride; u32 *d = (u32 *)F.small + (y + 4)*st + 4;
    for (int i = 0; i < tx; i++) { v4 e = S(0); int k = i*32, x1 = k + 32 < W ? k + 32 : W; for (; k + 4 <= x1; k += 4) { v4 a = wasm_v128_load(s + k); e = wasm_v128_or(e, wasm_v128_xor(a, wasm_v128_load(d + k))); wasm_v128_store(d + k, a); } u32 q = 0; for (; k < x1; k++) { q |= s[k] ^ d[k]; d[k] = s[k]; } if (q || wasm_v128_any_true(e)) f[i] = 1; }
    for (int k = 1; k <= 4; k++) d[-k] = d[0];
    for (int k = W; k < st - 4; k++) d[k] = d[W - 1];
    for (int k = 1; k <= 4 && !y; k++) __builtin_memcpy(d - 4 - k*st, d - 4, st*4);
    for (int k = 1; k <= 8 && y == H - 1; k++) __builtin_memcpy(d - 4 + k*st, d - 4, st*4);
  }
}
static void enlarge_tile(u32 t) {
  const View *w = F.v; int W = w->W, H = w->H, st = (W + 23) & ~7, tx = (W + 31) >> 5, ty = (H + 31) >> 5, x = t%tx, y = t/tx; u32 any = 0;
  for (int j = y ? y - 1 : 0; j <= y + 1 && j < ty; j++) for (int i = x ? x - 1 : 0; i <= x + 1 && i < tx; i++) any |= ((u32 *)F.bigdirty)[j*tx + i];
  if (any) enlarge((u32 *)F.small + 4*st + 4, st, (u32 *)F.big, w->stride*2, x*32, x*32 + 32 < W ? x*32 + 32 : W, y*32, y*32 + 32 < H ? y*32 + 32 : H, (short *)F.bigw);
}

static void asset(const u32 *a);
__attribute__((import_module("env"), import_name("now"))) double now(void);
__attribute__((export_name("run_frame"))) int run_frame(u32 tid) {
  u32 i;
  if (F.nAssets) { while ((i = __atomic_fetch_add(&F.jobA, 1, __ATOMIC_RELAXED)) < F.nAssets) asset((u32 *)F.assets + i*12); return __atomic_add_fetch(&F.done, 1, __ATOMIC_SEQ_CST) == F.nThreads; }
  TileCtx *c = ctxs + tid; Bins b[2]; View *v = F.v; double t0 = tid ? 0 : now();
  c->samples = c->covered = c->blocks = c->pixels = 0; F.tilesDrawn[tid] = 0;
  while ((i = __atomic_fetch_add(&F.jobV, 1, __ATOMIC_RELAXED)) < v[0].nVJ + v[1].nVJ) { int s = i >= v[0].nVJ; vertex_job(v + s, (Job *)v[s].vjobs + (s ? i - v[0].nVJ : i)); }
  barrier(F.bar + 0);
  u64 h[2] = { hashw(hashw(99, &F.adaptive, 25), &v[0].W, 2), 5 }; h[0] = hashw(hashw(h[0], (u32 *)&v[0].p00, 5), &F.env, 15);
  for (int s = 0; s < 2; s++) {
    u32 nt = v[s].tx*v[s].ty; b[s] = (Bins){ (Chunk *)v[s].chunks + tid*v[s].cap, 1, (u32 *)v[s].heads + tid*nt, (u64 *)v[s].thash + tid*nt };
    if (nt) { __builtin_memset(b[s].heads, 0, nt*4); __builtin_memset(b[s].hash, 0, nt*8); }
  }
  while ((i = __atomic_fetch_add(&F.jobT, 1, __ATOMIC_RELAXED)) < v[0].nTJ + v[1].nTJ) { int s = i >= v[0].nTJ; tri_job(v + s, (Job *)v[s].tjobs + (s ? i - v[0].nTJ : i), b + s, h[s]); }
  barrier(F.bar + 1);
  while ((i = __atomic_fetch_add(&F.jobS, 1, __ATOMIC_RELAXED)) < v[1].tx*v[1].ty) shadow_tile(i, c);
  barrier(F.bar + 2); if (!tid) F.before = now() - t0;          // ms before the first pixel: geometry and shadow maps, the same at any resolution
  if (F.sdirtyAny) moved_range(c);
  while ((i = __atomic_fetch_add(&F.jobTile, 1, __ATOMIC_RELAXED)) < v[0].tx*v[0].ty) tile(i, c, tid, h[0]);
  if (F.big) {
    barrier(&F.bar3); while ((i = __atomic_fetch_add(&F.jobC, 1, __ATOMIC_RELAXED)) < (v[0].H + 31) >> 5) keep_small(i);
    barrier(&F.bar4); while ((i = __atomic_fetch_add(&F.jobU, 1, __ATOMIC_RELAXED)) < ((v[0].W + 31) >> 5)*((v[0].H + 31) >> 5)) enlarge_tile(i);
  }
  F.samples[tid] = c->samples; F.covered[tid] = c->covered; F.blocks[tid] = c->blocks; F.pixels[tid] = c->pixels;
  return __atomic_add_fetch(&F.done, 1, __ATOMIC_SEQ_CST) == F.nThreads;
}

// ---------- asset preparation, called from the main thread ----------
#define EXPORT(n) __attribute__((export_name(#n)))
static void tex_level0(u32 dst, const unsigned char *src, u32 n, const f32 *lut, u32 bytes) {
  if (bytes) { __builtin_memcpy((void *)dst, src, n*4); return; }
  unsigned short *d = (unsigned short *)dst, c[256], o[256]; for (int i = 0; i < 256; i++) { o[i] = (unsigned short)(i*(1.f/255.f)*32767.f + .5f); c[i] = lut ? (unsigned short)(lut[i]*32767.f + .5f) : o[i]; }
  for (u32 i = 0; i < n*4; i += 4) { d[i] = c[src[i]]; d[i+1] = c[src[i+1]]; d[i+2] = c[src[i+2]]; d[i+3] = o[src[i+3]]; }
}
EXPORT(tex_cells) void tex_cells(Tex *t) {               // lowest and highest opacity around every 4x4 texels, for cut-outs
  for (u32 l = 0; l < t->levels; l++) {
    int w = t->w >> l, h = t->h >> l; if (w < 1) w = 1; if (h < 1) h = 1; u32 p = t->off[l]; unsigned short *o = (unsigned short *)t->cell[l];
    for (int y = 0; y < h; y += 4) for (int x = 0; x < w; x += 4) {
      u32 lo = 65535, hi = 0;
      for (int j = y; j <= y + 4 && j <= h; j++) for (int i = x; i <= x + 4 && i <= w; i++) { u32 a = AL((j == h ? t->clamp ? h-1 : 0 : j)*w + (i == w ? t->clamp ? w-1 : 0 : i)); if (a < lo) lo = a; if (a > hi) hi = a; }
      *o++ = lo; *o++ = hi;
    }
  }
}
static void tex_mip(u32 dst, u32 src, int w, int h, u32 bytes) {
  int W = w > 1 ? w/2 : 1, H = h > 1 ? h/2 : 1;
  int even = !(w & 1) && !(h & 1);
  if (even) for (int y = 0; y < H; y++) {               // usual case, 2x2 texels at once
    if (bytes) {
      const unsigned char *a = (unsigned char *)src + y*2*w*4, *b = a + w*4; unsigned char *o = (unsigned char *)dst + y*W*4; int x = 0;
      for (; x + 2 <= W; x += 2) {
        v4 p = wasm_v128_load(a + x*8), q = wasm_v128_load(b + x*8), l = wasm_i16x8_add(wasm_u16x8_extend_low_u8x16(p), wasm_u16x8_extend_low_u8x16(q)), m = wasm_i16x8_add(wasm_u16x8_extend_high_u8x16(p), wasm_u16x8_extend_high_u8x16(q));
        l = wasm_u16x8_shr(wasm_i16x8_add(wasm_i16x8_add(wasm_i64x2_shuffle(l, m, 0, 2), wasm_i64x2_shuffle(l, m, 1, 3)), wasm_i16x8_splat(2)), 2); wasm_v128_store64_lane(o + x*4, wasm_u8x16_narrow_i16x8(l, l), 0);
      }
      for (; x < W; x++) for (int k = 0; k < 4; k++) o[x*4+k] = (a[x*8+k] + a[x*8+4+k] + b[x*8+k] + b[x*8+4+k] + 2) >> 2;
    } else for (int x = 0; x < W; x++) {
      v4 p = wasm_v128_load((unsigned short *)src + (y*2*w + x*2)*4), q = wasm_v128_load((unsigned short *)src + ((y*2 + 1)*w + x*2)*4);
      p = wasm_i32x4_add(wasm_i32x4_add(wasm_u32x4_extend_low_u16x8(p), wasm_u32x4_extend_high_u16x8(p)), wasm_i32x4_add(wasm_u32x4_extend_low_u16x8(q), wasm_u32x4_extend_high_u16x8(q)));
      p = wasm_u32x4_shr(wasm_i32x4_add(p, wasm_i32x4_splat(2)), 2); wasm_v128_store64_lane((unsigned short *)dst + (y*W + x)*4, wasm_u16x8_narrow_i32x4(p, p), 0);
    }
  }
  else for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) for (int k = 0; k < 4; k++) {
    int x1 = x*2 + 1 < w ? x*2 + 1 : w - 1, y1 = y*2 + 1 < h ? y*2 + 1 : h - 1, a = (y*2*w + x*2)*4 + k, b = (y*2*w + x1)*4 + k, c = (y1*w + x*2)*4 + k, d = (y1*w + x1)*4 + k, o = (y*W + x)*4 + k;
#define AVG(T) ((T *)dst)[o] = (((T *)src)[a] + ((T *)src)[b] + ((T *)src)[c] + ((T *)src)[d] + 2) >> 2
    if (bytes) AVG(unsigned char); else AVG(unsigned short);
  }
}
// Background map in final display colours, so that the sky needs no tone mapping per pixel
EXPORT(oct_cook) void oct_cook(u32 *d, const f32 *s, u32 n) {
  for (u32 i = 0; i + 4 <= n; i += 4) { v4 o[4]; for (int k = 0; k < 4; k++) o[k] = wasm_v128_load(s + (i + k)*4); transpose(o); for (int k = 0; k < 3; k++) o[k] = mul(o[k], S(F.bgint)); wasm_v128_store(d + i, pack(o, S(1))); }
}
EXPORT(oct_border) void oct_border(f32 *p, int N) {
  int w = N + 2;
#define CP(x, y, X, Y) wasm_v128_store(p + ((y)*w + (x))*4, wasm_v128_load(p + ((Y)*w + (X))*4))
  for (int i = 1; i <= N; i++) { CP(i, 0, N+1-i, 1); CP(i, N+1, N+1-i, N); CP(0, i, 1, N+1-i); CP(N+1, i, N, N+1-i); }
  CP(0, 0, N, N); CP(N+1, N+1, 1, 1); CP(0, N+1, N, 1); CP(N+1, 0, 1, N);
}
EXPORT(oct_half) void oct_half(f32 *d, const f32 *s, int N) {   // N = destination size
  for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
    const f32 *a = s + ((y*2+1)*(N*2+2) + x*2+1)*4, *b = a + (N*2+2)*4;
    wasm_v128_store(d + ((y+1)*(N+2) + x+1)*4, mul(add(add(wasm_v128_load(a), wasm_v128_load(a+4)), add(wasm_v128_load(b), wasm_v128_load(b+4))), S(.25f)));
  }
  oct_border(d, N);
}
// gaussian blur on the sphere; taps = n * (cos t, sin t cos p, sin t sin p, weight)
static void oct_blur(f32 *d, int N, const f32 *taps, int n, int y0, int y1) {   // after the taps: which map (address, size) each four of them read
  const u32 *from = (u32 *)(taps + n*4);
  for (int y = y0; y < y1; y++) for (int x = 0; x < N; x++) {
    f32 a = (x + .5f)/N*2 - 1, b = (y + .5f)/N*2 - 1, h = 1 - __builtin_fabsf(a) - __builtin_fabsf(b), A = a, B = b;
    if (h < 0) { A = (1 - __builtin_fabsf(b))*(a < 0 ? -1 : 1); B = (1 - __builtin_fabsf(a))*(b < 0 ? -1 : 1); }
    f32 l = 1.f/__builtin_sqrtf(A*A + h*h + B*B), X = A*l, Y = h*l, Z = B*l, tx, ty, tz;
    if (__builtin_fabsf(Y) < .9f) { f32 q = 1.f/__builtin_sqrtf(X*X + Z*Z); tx = Z*q; ty = 0; tz = -X*q; } else { f32 q = 1.f/__builtin_sqrtf(Y*Y + Z*Z); tx = 0; ty = -Z*q; tz = Y*q; }
    f32 bx = Y*tz - Z*ty, by = Z*tx - X*tz, bz = X*ty - Y*tx; v4 sum = S(0);
    for (int i = 0; i + 3 < n; i += 4) {
      v4 q[4]; for (int k = 0; k < 4; k++) q[k] = wasm_v128_load(taps + (i + k)*4);
      transpose(q); v4 U, W, dx = add(add(mul(S(X), q[0]), mul(S(tx), q[1])), mul(S(bx), q[2])), dy = add(add(mul(S(Y), q[0]), mul(S(ty), q[1])), mul(S(by), q[2])), dz = add(add(mul(S(Z), q[0]), mul(S(tz), q[1])), mul(S(bz), q[2]));
      octa(dx, dy, dz, &U, &W); f32 u[4], v[4], g[4]; wasm_v128_store(u, U); wasm_v128_store(v, W); wasm_v128_store(g, q[3]);
      for (int k = 0; k < 4; k++) sum = add(sum, mul(octfetch(from[i/2], from[i/2 + 1], u[k], v[k]), S(g[k])));
    }
    wasm_v128_store(d + ((y+1)*(N+2) + x+1)*4, sum);
  }
}
static double atan01(double x) {                         // 0..1
  double add = 0; if (x > .41421356237309503) { x = (x - 1)/(x + 1); add = .78539816339744831; }
  double q = x*x; return add + x*(1 - q*(1./3 - q*(1./5 - q*(1./7 - q*(1./9 - q*(1./11 - q*(1./13 - q*(1./15 - q/17))))))));
}
static double angle(double y, double x) {
  double a = y < 0 ? -y : y, b = x < 0 ? -x : x, r = a > b ? 1.5707963267948966 - atan01(b/a) : b > 0 ? atan01(a/b) : 0;
  if (x < 0) r = 3.1415926535897931 - r; return y < 0 ? -r : r;
}
static f32 half(u32 h) { u32 e = h >> 10 & 31, m = h & 1023; union { u32 u; f32 f; } v; if (!e) return (h >> 15 ? -1 : 1)*(f32)m*(1.f/16777216); v.u = (h & 0x8000) << 16 | (e == 31 ? 255 : e + 112) << 23 | m << 13; return v.f; }
// Equirectangular image -> octahedral map, rows y0..y1. type: 0 float, 1 half, 2 bytes, 3 bytes sRGB
static void oct_fill(f32 *out, int N, u32 src, int w, int h, int ch, int type, int flip, const f32 *lut, int y0, int y1) {
  for (int y = y0; y < y1; y++) for (int x = 0; x < N; x++) {
    double a = (x + .5)/N*2 - 1, b = (y + .5)/N*2 - 1, fa = __builtin_fabs(a), fb = __builtin_fabs(b), Y = 1 - fa - fb; if (Y < 0) { double A = (1 - fb)*(a < 0 ? -1 : 1), B = (1 - fa)*(b < 0 ? -1 : 1); a = A; b = B; }
    double u = (angle(b, a)/(2*3.1415926535897931) + .5)*w - .5, v = (angle(Y, __builtin_sqrt(a*a + b*b))/3.1415926535897931 + .5)*h - .5; if (v < 0) v = 0; if (v > h - 1) v = h - 1;
    int i = (int)__builtin_floor(u), j = (int)v, g[4]; if (j > h - 2) j = h > 1 ? h - 2 : 0; double fu = u - i, fv = v - j; int i0 = (i + w) % w, i1 = (i + 1) % w, k1 = h > 1 ? j + 1 : j, j0 = j; if (flip) { j0 = h - 1 - j0; k1 = h - 1 - k1; }
    g[0] = (j0*w + i0)*ch; g[1] = (j0*w + i1)*ch; g[2] = (k1*w + i0)*ch; g[3] = (k1*w + i1)*ch; f32 *o = out + ((y + 1)*(N + 2) + x + 1)*4;
    for (int k = 0; k < 3; k++) { f32 c[4]; for (int q = 0; q < 4; q++) { int e = g[q] + k; c[q] = type == 0 ? ((f32 *)src)[e] : type == 1 ? half(((unsigned short *)src)[e]) : type == 3 ? lut[((unsigned char *)src)[e]] : ((unsigned char *)src)[e]*(1.f/255.f); } o[k] = (c[0]*(1 - fu) + c[1]*fu)*(1 - fv) + (c[2]*(1 - fu) + c[3]*fu)*fv; }
  }
}
// Textures and environment light are prepared by the workers too: a list of 12-word jobs instead of a frame
static void asset(const u32 *a) {
  if (a[0] == 1) {
    Tex *t = (Tex *)a[1]; tex_level0(t->off[0], (unsigned char *)a[2], t->w*t->h, (f32 *)a[3], t->bytes);
    for (u32 l = 1; l < t->levels; l++) tex_mip(t->off[l], t->off[l-1], t->w >> (l-1) ? t->w >> (l-1) : 1, t->h >> (l-1) ? t->h >> (l-1) : 1, t->bytes);
    if (t->cell[0]) tex_cells(t);
  } else if (a[0] == 2) oct_fill((f32 *)a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], (f32 *)a[9], a[10], a[11]);
  else oct_blur((f32 *)a[1], a[2], (f32 *)a[3], a[4], a[5], a[6]);
}
// linear-blend skinning. bones = column-major mat4 per bone, already in mesh space
EXPORT(skin) void skin(f32 *dp, f32 *dn, const f32 *p, const f32 *q, const unsigned short *ji, const f32 *jw, const f32 *bones, u32 n) {
  for (u32 i = 0; i < n; i++, p += 3, q += 3, dp += 3, dn += 3, ji += 4, jw += 4) {
    v4 m[4] = { S(0), S(0), S(0), S(0) };
    for (int k = 0; k < 4; k++) if (jw[k] != 0) { const f32 *b = bones + ji[k]*16; v4 w = S(jw[k]); for (int c = 0; c < 4; c++) m[c] = add(m[c], mul(w, wasm_v128_load(b + c*4))); }
    v4 a = add(add(mul(m[0], S(p[0])), mul(m[1], S(p[1]))), add(mul(m[2], S(p[2])), m[3])), b = add(add(mul(m[0], S(q[0])), mul(m[1], S(q[1]))), mul(m[2], S(q[2])));
    f32 t[4]; wasm_v128_store(t, a); dp[0] = t[0]; dp[1] = t[1]; dp[2] = t[2]; wasm_v128_store(t, b); dn[0] = t[0]; dn[1] = t[1]; dn[2] = t[2];
  }
}
