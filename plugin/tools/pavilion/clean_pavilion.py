"""Cleans the downloaded Philips Pavilion OBJ for Rysum (pure Python, no packages needed).
usage: py -3 clean_pavilion.py <in.obj> <out.obj> <triangles of the shell> <thickness_m>
       (the shipped model: "Philips Pavilon12.obj" -> rysum_philips_pavillon.obj, 16000 0.10)
- millimetres -> metres; keeps the shell and the edge tubes; drops the foundations (below the ground),
  the small joint spheres ("Morph") and a stray sliver lying on the ground
- the shell is a thin solid (two sheets 1.4 cm apart): welded, simplified by quadric edge collapse
  (qem.py), and thickened to about <thickness_m> - so close, the two sheets flicker through each other
- the shell gets the material "schale" (Rysum draws it as a wall however it lies)
- ground at z = 0 (nothing below), a floor under all of it, the lowest corner at 0 / 0 / 0"""
import sys, os, math
from collections import defaultdict, deque
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qem

src, dst, target, skin = sys.argv[1], sys.argv[2], int(sys.argv[3]), float(sys.argv[4])

def keep_group(g):
    if 'Morph' in g or g.startswith('Shell_-_Roof Paint_-_Glossy_White FLAT_PART'):
        return None
    if g.startswith('Shell_-_Roof'):
        return 'shell'
    if 'Structural_-_Bearing Paint_-_Titanium_White' in g:
        return 'tube'
    return None

V = []
faces = {'shell': [], 'tube': []}
g = ''
with open(src, 'r', encoding='latin-1') as f:
    for line in f:
        if line.startswith('v '):
            p = line.split()
            V.append((float(p[1]) / 1000.0, float(p[2]) / 1000.0, float(p[3]) / 1000.0))
        elif line.startswith('g '):
            g = line[2:].strip()
        elif line.startswith('f '):
            k = keep_group(g)
            if k is None:
                continue
            idx = [int(t.split('/')[0]) for t in line.split()[1:]]
            idx = [i - 1 if i > 0 else len(V) + i for i in idx]
            for j in range(1, len(idx) - 1):
                faces[k].append((idx[0], idx[j], idx[j + 1]))
print('kept triangles: shell', len(faces['shell']), 'tubes', len(faces['tube']))

def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def norm(a):
    l = math.sqrt(dot(a, a))
    return (a[0] / l, a[1] / l, a[2] / l) if l > 1e-12 else (0.0, 0.0, 0.0)

def weld(tris):
    """same place (5 mm) = same vertex; degenerate and duplicate faces go"""
    key, P, ids = {}, [], {}
    for t in tris:
        for i in t:
            if i in key:
                continue
            p = V[i]
            k = (round(p[0] * 200), round(p[1] * 200), round(p[2] * 200))
            if k not in ids:
                ids[k] = len(P)
                P.append(p)
            key[i] = ids[k]
    out, seen = [], set()
    for t in tris:
        a, b, c = key[t[0]], key[t[1]], key[t[2]]
        if a == b or b == c or a == c:
            continue
        s = tuple(sorted((a, b, c)))
        if s in seen:
            continue
        seen.add(s)
        out.append((a, b, c))
    return P, out

# ---- the shell: weld, keep the inner sheet, simplify
P, T = weld(faces['shell'])
print('shell welded:', len(P), 'vertices,', len(T), 'triangles')
P, T = qem.simplify(P, T, target)
P = [(x, y, max(0.0, z)) for (x, y, z) in P]
edges = defaultdict(list)
for fi, (a, b, c) in enumerate(T):
    for u, v in ((a, b), (b, c), (c, a)):
        edges[(min(u, v), max(u, v))].append(fi)
print('edges: open', sum(1 for e in edges.values() if len(e) == 1), 'non-manifold', sum(1 for e in edges.values() if len(e) > 2))
# (the shell is already a thin solid: two sheets 1.4 cm apart). So close, the two sheets flicker
# through each other in the picture: every face is turned away from the other sheet (found within
# 4 cm), and each vertex moved 'skin / 2' along its normal - the sheets move apart, about 'skin'.
def has_dir(t, u, v):
    a, b, c = t
    return (a, b) == (u, v) or (b, c) == (u, v) or (c, a) == (u, v)
flip = [None] * len(T)
pc = [-1] * len(T)
npc = 0
for s0 in range(len(T)):
    if flip[s0] is not None:
        continue
    flip[s0] = False
    pc[s0] = npc
    q = deque([s0])
    while q:
        fi = q.popleft()
        a, b, c = T[fi]
        t = (a, c, b) if flip[fi] else (a, b, c)
        for u, v in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0])):
            for fj in edges[(min(u, v), max(u, v))]:
                if fj == fi or flip[fj] is not None:
                    continue
                flip[fj] = has_dir(T[fj], u, v)
                pc[fj] = npc
                q.append(fj)
    npc += 1
T = [(a, c, b) if fl else (a, b, c) for (a, b, c), fl in zip(T, flip)]
vol = [0.0] * npc
for fi, (a, b, c) in enumerate(T):
    A, B, C = P[a], P[b], P[c]
    vol[pc[fi]] += dot(A, cross(B, C)) / 6.0
T = [(a, c, b) if vol[pc[fi]] < 0 else (a, b, c) for fi, (a, b, c) in enumerate(T)]
print('pieces:', npc)
# outwards, face by face: away from the other sheet (looked for within 4 cm on either side)
grid3 = defaultdict(list)
for fi, (a, b, c) in enumerate(T):
    A, B, C = P[a], P[b], P[c]
    for gx in range(int(min(A[0], B[0], C[0]) // 0.5), int(max(A[0], B[0], C[0]) // 0.5) + 1):
        for gy in range(int(min(A[1], B[1], C[1]) // 0.5), int(max(A[1], B[1], C[1]) // 0.5) + 1):
            for gz in range(int(min(A[2], B[2], C[2]) // 0.5), int(max(A[2], B[2], C[2]) // 0.5) + 1):
                grid3[(gx, gy, gz)].append(fi)
def ray_hit(o, d, tmax, skip):
    best = None
    k = (int(o[0] // 0.5), int(o[1] // 0.5), int(o[2] // 0.5))
    cand = set()
    for dx in (-1, 0, 1):
        for dy in (-1, 0, 1):
            for dz in (-1, 0, 1):
                cand.update(grid3.get((k[0] + dx, k[1] + dy, k[2] + dz), ()))
    for fj in cand:
        if fj == skip:
            continue
        a, b, c = T[fj]
        A, B, C = P[a], P[b], P[c]
        e1 = sub(B, A); e2 = sub(C, A)
        p = cross(d, e2); det = dot(e1, p)
        if abs(det) < 1e-14:
            continue
        s = sub(o, A); u = dot(s, p) / det
        if u < 0 or u > 1:
            continue
        qv = cross(s, e1); v = dot(d, qv) / det
        if v < 0 or u + v > 1:
            continue
        t = dot(e2, qv) / det
        if 0 < t < tmax and (best is None or t < best):
            best = t
    return best
fixed = 0
decided = 0
for fi, (a, b, c) in enumerate(T):
    A, B, C = P[a], P[b], P[c]
    n = norm(cross(sub(B, A), sub(C, A)))
    o = ((A[0] + B[0] + C[0]) / 3, (A[1] + B[1] + C[1]) / 3, (A[2] + B[2] + C[2]) / 3)
    front = ray_hit(o, n, 0.04, fi)
    back = ray_hit(o, (-n[0], -n[1], -n[2]), 0.04, fi)
    if front is not None and (back is None or front < back):
        T[fi] = (a, c, b)  # the other sheet is in front: outwards is the other way
        fixed += 1
    if front is not None or back is not None:
        decided += 1
print('faces with the other sheet near:', decided, 'of', len(T), '- turned:', fixed)
N = [[0.0, 0.0, 0.0] for _ in P]
for (a, b, c) in T:
    n = cross(sub(P[b], P[a]), sub(P[c], P[a]))
    for i in (a, b, c):
        N[i][0] += n[0]; N[i][1] += n[1]; N[i][2] += n[2]
N = [norm(n) for n in N]
P = [(p[0] + 0.5 * skin * n[0], p[1] + 0.5 * skin * n[1], max(0.0, p[2] + 0.5 * skin * n[2])) for p, n in zip(P, N)]
allP = P
inner, outer, rim = T, [], []

# ---- the edge tubes
TP, TT = weld(faces['tube'])
TP, TT = qem.simplify(TP, TT, max(200, len(TT) // 3))
TP = [(x, y, max(0.0, z)) for (x, y, z) in TP]

# ---- placement and the floor
lo = [min(p[c] for p in allP + TP) for c in range(3)]
hi = [max(p[c] for p in allP + TP) for c in range(3)]
lo[2] = 0.0
size = [hi[c] - lo[c] for c in range(3)]
print('size (m): %.2f x %.2f x %.2f' % tuple(size), ' moved by', [round(-x, 3) for x in lo])
with open(dst, 'w', encoding='ascii', newline='\n') as f:
    f.write('# Philips Pavilion (Expo 58), from a model found online, cleaned for Rysum: metres, z up, lowest corner at 0 0 0\n')
    f.write('mtllib rysum_modelle.mtl\n')
    def vtx(p):
        f.write('v %.3f %.3f %.3f\n' % (p[0] - lo[0], p[1] - lo[1], p[2] - lo[2]))
    f.write('usemtl boden\n')
    for p in ((lo[0], lo[1], 0.0), (hi[0], lo[1], 0.0), (hi[0], hi[1], 0.0), (lo[0], hi[1], 0.0)):
        vtx(p)
    f.write('f 1 2 3 4\n')
    n = 4
    for p in allP:
        vtx(p)
    f.write('usemtl schale\n')  # (a shell: Rysum's 3D view draws it as a wall however it lies)
    for (a, b, c) in inner:
        f.write('f %d %d %d\n' % (a + 1 + n, b + 1 + n, c + 1 + n))
    f.write('usemtl stein\n')
    for (a, b, c) in outer + rim:
        f.write('f %d %d %d\n' % (a + 1 + n, b + 1 + n, c + 1 + n))
    n += len(allP)
    for p in TP:
        vtx(p)
    f.write('usemtl dunkel\n')
    for (a, b, c) in TT:
        f.write('f %d %d %d\n' % (a + 1 + n, b + 1 + n, c + 1 + n))
print('written', dst, 'triangles', 2 + len(inner) + len(outer) + len(rim) + len(TT))
