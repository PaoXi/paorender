// Simplified copies of a mesh, made in a background worker. Corners are pulled onto a neighbour, cheapest first (quadric error,
// Garland & Heckbert 1997). A corner only ever lands on an existing one, and only where texture and normals continue, so seams stay closed.
// Each level carries its error: about how far, in the mesh's own units, the surface, its texture or its lighting may have moved.
// Math.hypot may round differently from browser to browser; this cannot, so every browser makes the same copies.
const hypot = (a, b, c = 0) => Math.sqrt(a * a + b * b + c * c);
export function simplify({ pos, nrm, uv, idx, group }, ready) {   // ready(level): called for each one as soon as it exists
  const N = pos.length / 3, tris = idx.length / 3, weld = new Uint32Array(N), at = new Uint32Array(N), byAll = new Map(), byPos = new Map();
  for (let i = 0; i < N; i++) {                          // weld: corners equal in everything. at: corners in the same place
    const p = pos[i*3] + ',' + pos[i*3+1] + ',' + pos[i*3+2], k = p + ',' + nrm[i*3].toFixed(3) + ',' + nrm[i*3+1].toFixed(3) + ',' + nrm[i*3+2].toFixed(3) + (uv ? ',' + uv[i*2].toFixed(5) + ',' + uv[i*2+1].toFixed(5) : '');
    if (!byAll.has(k)) byAll.set(k, i); weld[i] = byAll.get(k); if (!byPos.has(p)) byPos.set(p, i); at[i] = byPos.get(p);
  }
  const T = Uint32Array.from(idx, i => weld[i]), alive = new Uint8Array(tris), of = Array.from({ length: N }, () => null), Q = new Float64Array(N * 10), W = new Float64Array(N), extra = new Float64Array(N), ver = new Uint32Array(N); let count = 0, size = 0;
  const n = [0, 0, 0], cross = (a, b, c) => {            // positions of corners a b c -> normal * 2 area
    const ax = pos[a*3], ay = pos[a*3+1], az = pos[a*3+2], ux = pos[b*3] - ax, uy = pos[b*3+1] - ay, uz = pos[b*3+2] - az, vx = pos[c*3] - ax, vy = pos[c*3+1] - ay, vz = pos[c*3+2] - az;
    n[0] = uy*vz - uz*vy; n[1] = uz*vx - ux*vz; n[2] = ux*vy - uy*vx; return hypot(n[0], n[1], n[2]);
  };
  const plane = (v, a, b, c, d, w) => { const q = v * 10; Q[q] += w*a*a; Q[q+1] += w*a*b; Q[q+2] += w*a*c; Q[q+3] += w*a*d; Q[q+4] += w*b*b; Q[q+5] += w*b*c; Q[q+6] += w*b*d; Q[q+7] += w*c*c; Q[q+8] += w*c*d; Q[q+9] += w*d*d; };
  const edges = new Map();
  for (let t = 0; t < tris; t++) {
    const [a, b, c] = [T[t*3], T[t*3+1], T[t*3+2]], A = [at[a], at[b], at[c]]; if (A[0] === A[1] || A[1] === A[2] || A[2] === A[0]) continue;
    const l = cross(a, b, c); if (!(l > 0)) continue; alive[t] = 1; count++;
    const x = n[0]/l, y = n[1]/l, z = n[2]/l, d = -(x*pos[a*3] + y*pos[a*3+1] + z*pos[a*3+2]);
    for (let k = 0; k < 3; k++) {
      (of[A[k]] ??= []).push(t); plane(A[k], x, y, z, d, l); W[A[k]] += l; const p = A[k], q = A[(k+1) % 3], key = p < q ? p * N + q : q * N + p, e = edges.get(key); if (e) e.n++; else edges.set(key, { p, q, x, y, z, n: 1 });
      size = Math.max(size, Math.abs(pos[p*3]), Math.abs(pos[p*3+1]), Math.abs(pos[p*3+2]));
    }
  }
  for (const { p, q, x, y, z, n: m } of edges.values()) if (m === 1) {   // open borders: also stay on the border line
    const ex = pos[q*3] - pos[p*3], ey = pos[q*3+1] - pos[p*3+1], ez = pos[q*3+2] - pos[p*3+2]; let a = ey*z - ez*y, b = ez*x - ex*z, c = ex*y - ey*x; const l = hypot(a, b, c); if (!l) continue; a /= l; b /= l; c /= l;
    const d = -(a*pos[p*3] + b*pos[p*3+1] + c*pos[p*3+2]), w = (ex*ex + ey*ey + ez*ez) * 4; plane(p, a, b, c, d, w); plane(q, a, b, c, d, w);
  }
  const flat = (u, v) => {                               // distance of v from the surfaces u stands for
    let e = 0; const x = pos[v*3], y = pos[v*3+1], z = pos[v*3+2], q = u * 10; e = Q[q]*x*x + Q[q+4]*y*y + Q[q+7]*z*z + 2*(Q[q+1]*x*y + Q[q+2]*x*z + Q[q+5]*y*z + Q[q+3]*x + Q[q+6]*y + Q[q+8]*z) + Q[q+9];
    return Math.sqrt(Math.max(0, e) / (W[u] || 1)) * 1.4;   // measured: the farthest original corner is about 1.4 times the average
  };
  // Would moving place u onto place v be allowed, and what would it cost? Leaves in from/to which corner each corner of u becomes.
  const from = [], to = [], low = [], who = [], mark = new Uint32Array(N); let stamp = 0;
  const become = c => { for (let i = 0; i < from.length; i++) if (from[i] === c) return to[i]; return -1; };
  const judge = (u, v) => {
    from.length = to.length = 0; const tu = of[u]; if (!tu) return -1; let shared = 0;
    for (const t of tu) { let cu = -1, cv = -1; for (let k = t*3; k < t*3 + 3; k++) { const c = T[k], p = at[c]; if (p === u) cu = c; else if (p === v) cv = c; } if (cv < 0) continue; shared++; const old = become(cu); if (old < 0) { from.push(cu); to.push(cv); } else if (old !== cv) return -1; }
    if (!shared || shared > 2) return -1;
    const ring = ++stamp, seen = ++stamp; for (const t of tu) for (let k = t*3; k < t*3 + 3; k++) { const c = T[k], p = at[c]; if (p === u) { if (become(c) < 0) return -1; } else if (p !== v) mark[p] = ring; }
    let common = 0; for (const t of of[v]) for (let k = t*3; k < t*3 + 3; k++) { const p = at[T[k]]; if (mark[p] === ring) { mark[p] = seen; common++; } } if (common > shared) return -1;   // would pinch the surface
    const ux = pos[u*3], uy = pos[u*3+1], uz = pos[u*3+2]; let off = 0; for (let i = 0; i < from.length; i++) low[i] = -Infinity;
    for (const t of tu) {
      let a = T[t*3], b = T[t*3+1], d = T[t*3+2]; if (at[a] === v || at[b] === v || at[d] === v) continue;
      const lo = cross(a, b, d), ox = n[0]/lo, oy = n[1]/lo, oz = n[2]/lo, was = at[a] === u ? a : at[b] === u ? b : d, is = become(was); if (a === was) a = is; else if (b === was) b = is; else d = is; const ln = cross(a, b, d), nx = n[0], ny = n[1], nz = n[2];
      if (!(ln > lo * 1e-4) || nx*ox + ny*oy + nz*oz < .35 * ln) return -1;   // folds over
      // where u used to be, on the new triangle: what normal and texture place is there now?
      const l2 = ln * ln, ax = pos[a*3] - ux, ay = pos[a*3+1] - uy, az = pos[a*3+2] - uz, bx = pos[b*3] - ux, by = pos[b*3+1] - uy, bz = pos[b*3+2] - uz, dx = pos[d*3] - ux, dy = pos[d*3+1] - uy, dz = pos[d*3+2] - uz;
      const g0 = ((by*dz - bz*dy)*nx + (bz*dx - bx*dz)*ny + (bx*dy - by*dx)*nz) / l2, g1 = ((dy*az - dz*ay)*nx + (dz*ax - dx*az)*ny + (dx*ay - dy*ax)*nz) / l2, g2 = ((ay*bz - az*by)*nx + (az*bx - ax*bz)*ny + (ax*by - ay*bx)*nz) / l2;
      const m = Math.min(g0, g1, g2); let i = 0; while (from[i] !== was) i++; if (m > low[i]) { low[i] = m; const w = who[i] ??= []; w[0] = a; w[1] = b; w[2] = d; w[3] = Math.max(0, g0); w[4] = Math.max(0, g1); w[5] = Math.max(0, g2); w[6] = ln; }
    }
    for (let i = 0; i < from.length; i++) {
      if (low[i] === -Infinity) continue; const was = from[i], w = who[i], s = w[3] + w[4] + w[5] || 1, ln = w[6]; let nx = 0, ny = 0, nz = 0, tu0 = 0, tv0 = 0; for (let k = 0; k < 3; k++) { const f = w[3+k]/s, i = w[k]; nx += f*nrm[i*3]; ny += f*nrm[i*3+1]; nz += f*nrm[i*3+2]; if (uv) { tu0 += f*uv[i*2]; tv0 += f*uv[i*2+1]; } }
      const l = hypot(nx, ny, nz) || 1, dn = hypot(nx/l - nrm[was*3], ny/l - nrm[was*3+1], nz/l - nrm[was*3+2]); if (dn > .5) return -1; off = Math.max(off, dn * Math.sqrt(ln) * .25);
      if (uv) { const a = w[0], b = w[1], d = w[2], au = Math.abs((uv[b*2] - uv[a*2])*(uv[d*2+1] - uv[a*2+1]) - (uv[b*2+1] - uv[a*2+1])*(uv[d*2] - uv[a*2])), du = hypot(tu0 - uv[was*2], tv0 - uv[was*2+1]); if (du > 1e-6) off = Math.max(off, au > 1e-12 ? du * Math.sqrt(ln / au) : size); }
    }
    return Math.max(flat(u, v), off + extra[u]);
  };
  const heap = [], less = (a, b) => a.e < b.e, push = x => { let i = heap.push(x) - 1; while (i) { const p = i - 1 >> 1; if (!less(x, heap[p])) break; heap[i] = heap[p]; i = p; } heap[i] = x; }, pop = () => { const r = heap[0], x = heap.pop(), m = heap.length; if (m) { let i = 0; for (;;) { let c = i*2 + 1; if (c >= m) break; if (c + 1 < m && less(heap[c+1], heap[c])) c++; if (!less(heap[c], x)) break; heap[i] = heap[c]; i = c; } heap[i] = x; } return r; };
  const cost = [], cand = [], offer = u => {                                   // cheapest neighbour to move to; the full check only for those that can still win
    let e = Infinity, best = -1, m = 0; const s = ++stamp; for (const t of of[u] ?? []) for (let k = t*3; k < t*3 + 3; k++) { const v = at[T[k]]; if (v === u || mark[v] === s) continue; mark[v] = s; const f = flat(u, v); let i = m++; for (; i && cost[i-1] > f; i--) { cost[i] = cost[i-1]; cand[i] = cand[i-1]; } cost[i] = f; cand[i] = v; }
    for (let i = 0; i < m && cost[i] < e; i++) { const c = judge(u, cand[i]); if (c >= 0 && c < e) { e = c; best = cand[i]; } }
    ver[u]++; if (best >= 0) push({ e, u, to: best, ver: ver[u] });
  };
  for (let u = 0; u < N; u++) if (of[u]) offer(u);
  const levels = []; let next = count / 2, err = 0;
  const snap = () => {
    const ix = new Map(), I = [], G = []; for (let t = 0; t < tris; t++) if (alive[t]) { G.push(group[t]); for (let k = 0; k < 3; k++) { const c = T[t*3+k]; if (!ix.has(c)) ix.set(c, ix.size); I.push(ix.get(c)); } }
    const m = ix.size, o = { err, n: m, tris: G.length, pos: new Float32Array(m*3), nrm: new Float32Array(m*3), uv: uv ? new Float32Array(m*2) : null, idx: Uint32Array.from(I), group: Uint32Array.from(G) };
    for (const [c, i] of ix) { for (let k = 0; k < 3; k++) { o.pos[i*3+k] = pos[c*3+k]; o.nrm[i*3+k] = nrm[c*3+k]; } if (uv) { o.uv[i*2] = uv[c*2]; o.uv[i*2+1] = uv[c*2+1]; } } levels.push(o); ready?.(o);
  };
  while (heap.length && count > 24) {
    const { e, u, to: goal, ver: k } = pop(); if (k !== ver[u] || !of[u]) continue; if (e > size * .1) break;
    if (judge(u, goal) < 0) { offer(u); continue; } err = Math.max(err, e); const e0 = flat(u, goal), near = new Set();
    for (const t of of[u]) {
      const c = [0, 1, 2].map(k => at[T[t*3+k]]); c.forEach(i => i !== u && near.add(i));
      if (c.includes(goal)) { alive[t] = 0; count--; for (const i of c) if (i !== u) of[i] = of[i].filter(x => x !== t); }
      else { for (let k = 0; k < 3; k++) if (c[k] === u) T[t*3+k] = become(T[t*3+k]); of[goal].push(t); }
    }
    of[u] = null; for (let i = 0; i < 10; i++) Q[goal*10+i] += Q[u*10+i]; W[goal] += W[u]; extra[goal] = Math.max(extra[goal], extra[u], e > e0 ? e : 0);
    for (const v of near) offer(v); if (count <= next) { snap(); next = count / 2; }
  }
  return levels;
}
if (typeof WorkerGlobalScope !== 'undefined' && self instanceof WorkerGlobalScope) self.onmessage = ({ data }) => {
  try { simplify(data, l => self.postMessage({ id: data.id, level: l }, [l.pos, l.nrm, l.uv, l.idx, l.group].filter(Boolean).map(a => a.buffer))); } catch (e) { console.warn('PaoRender: no simplified copy: ' + e.message); }
  self.postMessage({ id: data.id });
};
