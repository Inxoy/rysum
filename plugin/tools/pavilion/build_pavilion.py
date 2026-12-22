"""Builds Rysum's Philips Pavilion from the author's own model (numpy + scipy).
usage: py -3 build_pavilion.py "Philips Pavilon12.obj" ../../resources/rysum_philips_pavillon.obj [cell_m]

The model (an ArchiCAD export, millimetres) has seven thin double sheets with very uneven triangles, along 14 straight
ribs. Here the pavilion is built anew along its own structure instead of reducing those triangles:
- the ribs' axes are measured from the model's tubes (30 cm thick) and joined where they meet
- between them span nine surfaces; each gets an even grid: four are skew quadrilaterals (the ruled surface through
  their corners), five stand on a curve on the ground, read from the model
- every grid point is then moved onto the model's surface along the normal, so the form is the model's (measured below)
- two sheets SKIN apart, closed at the edges; round ribs, balls where they meet; surface coordinates (vt, metres),
  each surface flattened with little stretch, v upwards
- metres, z up, floor at z = 0; same place in its box as the versions before (patches hang pipes in it)"""
import sys
import numpy as np
from scipy.interpolate import RegularGridInterpolator
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
from scipy.sparse.linalg import lsqr
from scipy.spatial import cKDTree

SRC, DST = sys.argv[1], sys.argv[2]
CELL = float(sys.argv[3]) if len(sys.argv) > 3 else 1.15
SKIN, RIB = 0.10, 0.15
ORIGIN, BOX = np.array([85.938, -2.455, 0.0]), (37.899, 29.285)

# ---- the model: its shell faces and its tubes
V, faces = [], {'shell': [], 'tube': []}
kind = None
with open(SRC, encoding='latin-1') as f:
    for line in f:
        if line.startswith('v '):
            V.append([float(x) / 1000.0 for x in line.split()[1:4]])
        elif line.startswith('g '):
            g = line[2:].strip()
            kind = 'shell' if g.startswith('Shell_-_Roof') else 'tube' if 'Structural_-_Bearing Paint_-_Titanium_White' in g else None
        elif line.startswith('f ') and kind:
            i = [int(t.split('/')[0]) - 1 for t in line.split()[1:]]
            faces[kind] += [(i[0], i[j], i[j + 1]) for j in range(1, len(i) - 1)]
V = np.array(V)

def welded(tri, tol):
    _, inv = np.unique(np.round(V / tol).astype(np.int64), axis=0, return_inverse=True)
    inv = inv.ravel()
    P = np.zeros((inv.max() + 1, 3))
    P[inv] = V
    T = inv[np.array(tri)]
    T = T[(T[:, 0] != T[:, 1]) & (T[:, 1] != T[:, 2]) & (T[:, 0] != T[:, 2])]
    c, lab = connected_components(coo_matrix((np.ones(2 * len(T)), (np.r_[T[:, 0], T[:, 1]], np.r_[T[:, 1], T[:, 2]])), shape=(len(P),) * 2), directed=False)
    return P, T, lab

# ---- the ribs' axes; ends closer than 0.4 m to each other are one joint, a foot stands at z = 0
P, T, lab = welded(faces['tube'], 2e-5)
ribs = []
for k in np.unique(lab[T[:, 0]]):
    q = P[np.unique(T[lab[T[:, 0]] == k])]
    c = q.mean(0)
    d = np.linalg.svd(q - c, full_matrices=False)[2][0]
    x = (q - c) @ d
    ribs.append([q[x < x.min() + 0.4].mean(0), q[x > x.max() - 0.4].mean(0)])
ribs = np.array(ribs)
ends = ribs.reshape(-1, 3)
joint = np.stack([ends[np.linalg.norm(ends - e, axis=1) < 0.4].mean(0) for e in ends])
joint[np.abs(joint[:, 2]) < 0.05, 2] = 0.0
ribs = joint.reshape(-1, 2, 3)
def node(x, y, z):
    d = np.linalg.norm(joint - np.array([x, y, z]), axis=1)
    assert d.min() < 0.1, (x, y, z)
    return joint[d.argmin()]
A, B, C = node(89.34, -1.62, 19.79), node(123.63, 2.03, 17.51), node(97.35, 26.72, 12.99)      # the three spikes
D, E, M = node(95.15, 10.70, 7.16), node(99.22, 21.30, 8.09), node(102.60, 2.95, 10.28)
f0, f1, f2, f3 = node(86.09, 12.09, 0), node(86.63, 7.25, 0), node(98.44, 17.68, 0), node(116.92, 7.89, 0)
f6, f10, f12, f13 = node(105.18, 21.32, 0), node(102.14, -0.17, 0), node(122.10, 5.78, 0), node(123.69, 8.71, 0)
print('ribs', len(ribs))

# ---- the model's surface as points (4 cm apart) with normals
P, T, lab = welded(faces['shell'], 2e-3)
a, b, c = P[T[:, 0]], P[T[:, 1]], P[T[:, 2]]
n = np.cross(b - a, c - a)
area = np.linalg.norm(n, axis=1) / 2
ok = area > 1e-7
a, b, c, n, area, shellOf = a[ok], b[ok], c[ok], n[ok] / (2 * area[ok])[:, None], area[ok], lab[T[ok][:, 0]]
rng = np.random.default_rng(58)
cnt = np.maximum(1, np.ceil(area / 0.04 ** 2).astype(int))
fi = np.repeat(np.arange(len(a)), cnt)
r1, r2 = np.sqrt(rng.random(len(fi))), rng.random(len(fi))
cloud = a[fi] * (1 - r1)[:, None] + b[fi] * (r1 * (1 - r2))[:, None] + c[fi] * (r1 * r2)[:, None]
cloudN, cloudS = n[fi], shellOf[fi]
tree = cKDTree(cloud)
print('model: %.0f m2 of shell, %d points' % (area.sum() / 2, len(cloud)))

def ground(p, q, via):
    """the curve on the ground from foot p to foot q through the shell that passes near 'via' (metres along it even)"""
    s = cloudS[tree.query(np.array([via[0], via[1], 0.05]))[1]]
    g = cloud[(cloudS == s) & (cloud[:, 2] < 0.12)][:, :2]
    kd = cKDTree(g)
    line, at = [p[:2]], p[:2].copy()
    aim = np.array(via, float) - p[:2]
    dir_ = aim / np.linalg.norm(aim)
    for _ in range(400):
        if np.linalg.norm(at - q[:2]) < 0.45 and len(line) > 3:
            break
        near = g[kd.query_ball_point(at + 0.3 * dir_, 0.16)]
        new = near.mean(0) if len(near) else at + 0.3 * dir_
        step = new - at
        dir_ = 0.5 * dir_ + 0.5 * step / np.linalg.norm(step)
        dir_ /= np.linalg.norm(dir_)
        at = new
        line.append(at)
    else:
        raise SystemExit('ground curve lost')
    line = np.array(line + [q[:2]])
    for _ in range(6):                      # (the steps' own unevenness)
        line[1:-1] = 0.25 * line[:-2] + 0.5 * line[1:-1] + 0.25 * line[2:]
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1))]
    print('ground curve %.1f m' % s[-1])
    return lambda u: np.c_[np.interp(u * s[-1], s, line[:, 0]), np.interp(u * s[-1], s, line[:, 1]), 0 * u]
def straight(p, q):
    return lambda u: p + np.outer(u, q - p)

# (name, lower edge, upper edge: both run the same way) - the surface is ruled between the two to begin with
surfaces = [
    ('1 A-B over f3', straight(D, B), straight(A, f3)),
    ('2 D-B-E-f2', straight(D, B), straight(f2, E)),
    ('3 E-B-f13-C', straight(E, B), straight(C, f13)),
    ('4 A, f1..f10', ground(f1, f10, (90.14, 1.62)), straight(A, M)),
    ('5 M, f10..f3', ground(f10, f3, (105.5, -1.4)), straight(M, f3)),
    ('6 A, f0..f2', ground(f0, f2, (90.0, 9.0)), [straight(A, f2), straight(f0, A)]),
    ('7 C, f6..f13', ground(f6, f13, (108.59, 22.13)), [straight(C, f13), straight(f6, C)]),
    ('8 E-C, f2..f6', ground(f2, f6, (103.42, 20.57)), straight(E, C)),
    ('9 B, f3..f12', ground(f3, f12, (117.65, 6.28)), [straight(B, f12), straight(f3, B)])]

def normals(G):
    du, dv = np.gradient(G, axis=0), np.gradient(G, axis=1)
    m = np.cross(du, dv)
    l = np.linalg.norm(m, axis=2, keepdims=True)
    bad = l[..., 0] < 1e-6                 # (a row that is one point: the row beside it)
    m = m / np.maximum(l, 1e-12)
    for j, k in ((0, 1), (-1, -2)):
        m[bad[:, j], j] = m[bad[:, j], k]
        m[j, bad[j]] = m[k, bad[j]]
    return m

def onto(G):
    """moves the grid onto the model along the normals; the edges stay"""
    for it in range(12):
        N = normals(G)
        q = G.reshape(-1, 3)
        d, k = tree.query(q, k=24)
        m = N.reshape(-1, 3)
        face = np.abs(np.einsum('ijk,ik->ij', cloudN[k], m)) > 0.75          # (not the rims, not the neighbour)
        off = np.einsum('ijk,ik->ij', cloud[k] - q[:, None], m)
        w = face * np.exp(-((d - d[:, :1]) / 0.08) ** 2)
        s = w.sum(1)
        move = np.where(s > 0, (w * off).sum(1) / np.maximum(s, 1e-9), 0.0).reshape(G.shape[:2])
        move[[0, -1], :] = 0
        move[:, [0, -1]] = 0
        x = move.copy()                      # (a little smoothing: the grid's rows stay even)
        x[1:-1, 1:-1] = 0.5 * move[1:-1, 1:-1] + 0.125 * (move[:-2, 1:-1] + move[2:, 1:-1] + move[1:-1, :-2] + move[1:-1, 2:])
        G = G + 0.8 * x[..., None] * N
        G[..., 2] = np.maximum(G[..., 2], 0.0)
    return G

def flatten(X, T):
    """least squares conformal map: the surface laid flat, its angles kept; scaled to the true area, v up"""
    a, b, c = X[T[:, 0]], X[T[:, 1]], X[T[:, 2]]
    e1 = b - a
    l1 = np.linalg.norm(e1, axis=1)
    e1 /= l1[:, None]
    nn = np.cross(b - a, c - a)
    ar = np.linalg.norm(nn, axis=1)
    e2 = np.cross(nn / ar[:, None], e1)
    z = [np.zeros(len(T), complex), l1 + 0j, ((c - a) * e1).sum(1) + 1j * ((c - a) * e2).sum(1)]
    s = 1 / np.sqrt(ar)
    r = np.arange(len(T))
    W = coo_matrix((np.concatenate([(z[2] - z[1]) * s, (z[0] - z[2]) * s, (z[1] - z[0]) * s]), (np.r_[r, r, r], T.T.ravel())), shape=(len(T), len(X))).tocsr()
    p0 = 0
    p1 = int(np.linalg.norm(X - X[0], axis=1).argmax())
    free = np.setdiff1d(np.arange(len(X)), [p0, p1])
    dist = np.linalg.norm(X[p1] - X[p0])
    rhs = -(W[:, [p1]] @ np.array([dist + 0j]))
    Wf = W[:, free]
    from scipy.sparse import bmat
    M_ = bmat([[Wf.real, -Wf.imag], [Wf.imag, Wf.real]]).tocsr()
    sol = lsqr(M_, np.r_[rhs.real, rhs.imag], atol=1e-10, btol=1e-10, iter_lim=20000)[0]
    w = np.zeros(len(X), complex)
    w[p1] = dist
    w[free] = sol[:len(free)] + 1j * sol[len(free):]
    d1, d2 = w[T[:, 1]] - w[T[:, 0]], w[T[:, 2]] - w[T[:, 0]]
    w *= np.sqrt(ar.sum() / np.abs((np.conj(d1) * d2).imag).sum())
    up = np.linalg.lstsq(np.c_[w.real, w.imag, np.ones(len(w))], X[:, 2], rcond=None)[0]
    w = w * np.exp(1j * (np.pi / 2 - np.angle(up[0] + 1j * up[1])))
    return np.c_[w.real - w.real.min(), w.imag - w.imag.min()]

out_v, out_t, out_f = [], [], []        # (faces: material, three (vertex, vt) pairs, counted from 0)
def add(X, UV, T, mat):
    bv, bt = len(out_v), len(out_t)
    out_v.extend(X)
    out_t.extend(UV)
    out_f.extend((mat, [(bv + i, bt + i) for i in t]) for t in T)

allG = []
for name, lo, hi in surfaces:
    u = np.linspace(0, 1, 97)
    v = np.linspace(0, 1, 97)
    best = None                             # (a spike's surface: ruled towards the one or the other of its two ribs)
    for h in hi if isinstance(hi, list) else [hi]:
        L, H = lo(u), h(u)
        g = L[:, None] * (1 - v)[None, :, None] + H[:, None] * v[None, :, None]
        o = tree.query(g.reshape(-1, 3))[0]
        if best is None or o.max() < best[1].max():
            best = (g, o)
    G, off0 = best
    G = onto(G)
    off = tree.query(G[2:-2, 2:-2].reshape(-1, 3))[0]
    # the grid of the size wanted, the fine one read at even steps
    nu = max(2, int(np.ceil(np.linalg.norm(np.diff(G, axis=0), axis=2).sum(0).max() / CELL)))
    nv = max(2, int(np.ceil(np.linalg.norm(np.diff(G, axis=1), axis=2).sum(1).max() / CELL)))
    uu, vv = np.linspace(0, 1, nu + 1), np.linspace(0, 1, nv + 1)
    at = np.stack(np.meshgrid(uu, vv, indexing='ij'), -1)
    N = np.dstack([RegularGridInterpolator((u, v), normals(G)[..., k])(at) for k in range(3)])
    N /= np.linalg.norm(N, axis=2, keepdims=True)
    X = np.dstack([RegularGridInterpolator((u, v), G[..., k])(at) for k in range(3)])
    idx = np.arange((nu + 1) * (nv + 1)).reshape(nu + 1, nv + 1)
    T = []
    for i in range(nu):
        for j in range(nv):
            p, q, r, s = idx[i, j], idx[i + 1, j], idx[i + 1, j + 1], idx[i, j + 1]
            # (the shorter diagonal)
            pt = X.reshape(-1, 3)
            two = [(p, q, r), (p, r, s)] if np.linalg.norm(pt[p] - pt[r]) < np.linalg.norm(pt[q] - pt[s]) else [(p, q, s), (q, r, s)]
            T += [t for t in two if np.linalg.norm(np.cross(pt[t[1]] - pt[t[0]], pt[t[2]] - pt[t[0]])) > 1e-5]
    T = np.array(T)
    X, N = X.reshape(-1, 3), N.reshape(-1, 3)
    # (points that are one point - a spike's tip - are one for the flattening)
    _, first, inv = np.unique(np.round(X, 5), axis=0, return_index=True, return_inverse=True)
    UV = flatten(X[first], inv.ravel()[T])[inv.ravel()]
    e3 = np.linalg.norm(X[T[:, 1]] - X[T[:, 0]], axis=1)
    e2 = np.linalg.norm(UV[T[:, 1]] - UV[T[:, 0]], axis=1)
    ar3 = np.linalg.norm(np.cross(X[T[:, 1]] - X[T[:, 0]], X[T[:, 2]] - X[T[:, 0]]), axis=1).sum() / 2
    print('%-16s %3d x %2d, %5.1f m2, ruled surface off by up to %.2f m, now median %.3f, 99 %% %.3f m; stretch %.2f..%.2f'
          % (name, nu, nv, ar3, off0.max(), np.median(off), np.percentile(off, 99), *np.percentile(e2 / e3, [5, 95])))
    allG.append((X, T))
    for side in (1, -1):
        Y = X + side * SKIN / 2 * N
        Y[:, 2] = np.maximum(Y[:, 2], 0.0)
        Y[X[:, 2] < 1e-6, 2] = 0.0
        add(Y, UV, T if side > 0 else T[:, ::-1], 'schale')
    rim = np.r_[idx[:, 0], idx[-1, 1:], idx[-2::-1, -1], idx[0, -2::-1]]
    for p, q in zip(rim[:-1], rim[1:]):
        if np.linalg.norm(X[p] - X[q]) < 1e-4 or max(X[p][2], X[q][2]) < 1e-6:
            continue
        Y = np.array([X[p] + SKIN / 2 * N[p], X[q] + SKIN / 2 * N[q], X[q] - SKIN / 2 * N[q], X[p] - SKIN / 2 * N[p]])
        Y[:, 2] = np.maximum(Y[:, 2], 0.0)
        add(Y, [(0, 0), (1, 0), (1, .1), (0, .1)], [(0, 1, 2), (0, 2, 3)], 'schale')

# ---- how far the model lies from what was built (the other way round)
bt = cKDTree(np.concatenate([X[T].mean(1) for X, T in allG] + [X[T[:, k]] for X, T in allG for k in range(3)] +
                            [(X[T] * w[None, :, None]).sum(1) for X, T in allG for w in rng.dirichlet((1, 1, 1), 60)]))
back = bt.query(cloud[::40])[0]
print('model to new surface: median %.3f, 99 %% %.3f, most %.2f m' % (np.median(back), np.percentile(back, 99), back.max()))

# ---- the ribs, round, and the balls where they meet
SIDES = 14
for p, q in ribs:
    d = (q - p) / np.linalg.norm(q - p)
    s = np.cross(d, [0, 0, 1.0])
    s /= np.linalg.norm(s)
    t = np.cross(d, s)
    m = max(1, int(round(np.linalg.norm(q - p) / 3.0)))
    ang = np.linspace(0, 2 * np.pi, SIDES + 1)
    ring = RIB * (np.outer(np.cos(ang), s) + np.outer(np.sin(ang), t))
    Y, UV = [], []
    for i in range(m + 1):
        for k in range(SIDES + 1):
            c = p + (q - p) * i / m
            for end, sign in ((p, -1), (q, 1)):              # (a foot is cut level with the ground, going down to it)
                if end[2] == 0 and i == (0 if sign < 0 else m):
                    c = end - d * ring[k][2] / d[2]
            Y.append(c + ring[k])
            UV.append((RIB * ang[k], np.linalg.norm(q - p) * i / m))
    T = []
    for i in range(m):
        for k in range(SIDES):
            o = i * (SIDES + 1) + k
            T += [(o, o + 1, o + SIDES + 2), (o, o + SIDES + 2, o + SIDES + 1)]
    Y = np.array(Y)
    Y[:, 2] = np.maximum(Y[:, 2], 0)
    add(Y, UV, T, 'schale_rippe')
for c in np.unique(np.round(joint[joint[:, 2] > 0], 4), axis=0):
    Y, UV, T = [], [], []
    for i in range(7):
        for k in range(SIDES + 1):
            th, ph = np.pi * i / 6, 2 * np.pi * k / SIDES
            Y.append(c + 1.12 * RIB * np.array([np.sin(th) * np.cos(ph), np.sin(th) * np.sin(ph), np.cos(th)]))
            UV.append((RIB * ph, RIB * th))
    for i in range(6):
        for k in range(SIDES):
            o = i * (SIDES + 1) + k
            T += ([(o, o + SIDES + 1, o + SIDES + 2)] if i < 5 else []) + ([(o, o + SIDES + 2, o + 1)] if i > 0 else [])
    add(Y, UV, T, 'schale_rippe')

# ---- the floor (it gives the box its size), then all of it
X = np.array(out_v) - ORIGIN
assert X.min() > -0.02 and X[:, 0].max() < BOX[0] + 0.2 and X[:, 1].max() < BOX[1] + 0.2, (X.min(0), X.max(0))
# (a leaning rib is cut by the ground in an ellipse: its outer end, outside the building, ends at the box - so the
#  listening place, kept as a part of the size, stays where it was)
X = np.clip(X, 0, [BOX[0], BOX[1], 99])
with open(DST, 'w', encoding='ascii', newline='\n') as f:
    f.write('# Philips Pavilion (Expo 58), built for Rysum from its author\'s own model: metres, z up, lowest corner at 0 0 0\nmtllib rysum_modelle.mtl\n')
    f.write('usemtl boden\nv 0 0 0\nv %.3f 0 0\nv %.3f %.3f 0\nv 0 %.3f 0\nf 1 2 3 4\n' % (BOX[0], *BOX, BOX[1]))
    f.write(''.join('v %.3f %.3f %.3f\n' % tuple(p) for p in X))
    f.write(''.join('vt %.2f %.2f\n' % tuple(p) for p in out_t))
    mat = None
    for m, t in out_f:
        if m != mat:
            f.write('usemtl %s\n' % m)
            mat = m
        f.write('f ' + ' '.join('%d/%d' % (i + 5, j + 1) for i, j in t) + '\n')
print('written: %d triangles, tips at %s m' % (len(out_f) + 2, ', '.join('%.1f' % (p[2] + RIB) for p in (A, B, C))))
