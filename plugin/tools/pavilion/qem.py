"""Quadric edge-collapse simplification (Garland & Heckbert), pure Python.
simplify(P, T, target) -> (P2, T2). Open edges are kept by strong penalty planes; collapses that flip
or squash a face are refused."""
import heapq, math
from collections import defaultdict

def _plane_q(n, d, w):
    a, b, c = n
    return [w * a * a, w * a * b, w * a * c, w * a * d,
            w * b * b, w * b * c, w * b * d,
            w * c * c, w * c * d,
            w * d * d]

def _add(q, r):
    for i in range(10):
        q[i] += r[i]

def _err(q, p):
    x, y, z = p
    return (q[0] * x * x + 2 * q[1] * x * y + 2 * q[2] * x * z + 2 * q[3] * x +
            q[4] * y * y + 2 * q[5] * y * z + 2 * q[6] * y +
            q[7] * z * z + 2 * q[8] * z + q[9])

def _sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def _cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def _dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]

def simplify(P, T, target, boundary_weight=200.0, log=print):
    P = [tuple(p) for p in P]
    faces = [list(t) for t in T]
    alive = [True] * len(faces)
    vf = defaultdict(set)
    for fi, t in enumerate(faces):
        for v in t:
            vf[v].add(fi)
    Q = [[0.0] * 10 for _ in P]
    edges = defaultdict(int)
    for fi, (a, b, c) in enumerate(faces):
        n = _cross(_sub(P[b], P[a]), _sub(P[c], P[a]))
        l = math.sqrt(_dot(n, n))
        if l < 1e-15:
            continue
        nn = (n[0] / l, n[1] / l, n[2] / l)
        q = _plane_q(nn, -_dot(nn, P[a]), 0.5 * l)
        for v in (a, b, c):
            _add(Q[v], q)
        for u, v in ((a, b), (b, c), (c, a)):
            edges[(min(u, v), max(u, v))] += 1
    # open edges: a plane through the edge, upright on the face, keeps the outline
    for fi, (a, b, c) in enumerate(faces):
        n = _cross(_sub(P[b], P[a]), _sub(P[c], P[a]))
        for u, v in ((a, b), (b, c), (c, a)):
            if edges[(min(u, v), max(u, v))] != 1:
                continue
            e = _sub(P[v], P[u])
            m = _cross(e, n)
            l = math.sqrt(_dot(m, m))
            if l < 1e-15:
                continue
            mm = (m[0] / l, m[1] / l, m[2] / l)
            q = _plane_q(mm, -_dot(mm, P[u]), boundary_weight * _dot(e, e))
            _add(Q[u], q)
            _add(Q[v], q)
    ver = [0] * len(P)
    heap = []

    def push(u, v):
        if u == v:
            return
        q = [Q[u][i] + Q[v][i] for i in range(10)]
        best = None
        for p in (P[u], P[v], ((P[u][0] + P[v][0]) / 2, (P[u][1] + P[v][1]) / 2, (P[u][2] + P[v][2]) / 2)):
            e = _err(q, p)
            if best is None or e < best[0]:
                best = (e, p)
        heapq.heappush(heap, (best[0], u, v, ver[u], ver[v], best[1]))

    for (u, v) in edges:
        push(u, v)
    nf = sum(alive)
    removed_v = set()
    while nf > target and heap:
        cost, u, v, vu, vv, p = heapq.heappop(heap)
        if u in removed_v or v in removed_v or ver[u] != vu or ver[v] != vv:
            continue
        # refuse a collapse that flips or squashes a face around u or v
        bad = False
        for w in (u, v):
            for fi in vf[w]:
                if not alive[fi]:
                    continue
                t = faces[fi]
                if u in t and v in t:
                    continue
                old = [P[x] for x in t]
                new = [p if x in (u, v) else P[x] for x in t]
                n0 = _cross(_sub(old[1], old[0]), _sub(old[2], old[0]))
                n1 = _cross(_sub(new[1], new[0]), _sub(new[2], new[0]))
                l0 = math.sqrt(_dot(n0, n0)); l1 = math.sqrt(_dot(n1, n1))
                if l1 < 1e-9 or _dot(n0, n1) < 0.2 * l0 * l1:
                    bad = True
                    break
                # (no slivers)
                e2 = max(_dot(_sub(new[1], new[0]), _sub(new[1], new[0])), _dot(_sub(new[2], new[1]), _sub(new[2], new[1])),
                         _dot(_sub(new[0], new[2]), _sub(new[0], new[2])))
                if l1 < 0.02 * e2:
                    bad = True
                    break
            if bad:
                break
        if bad:
            continue
        # collapse v into u at p
        P[u] = p
        _add(Q[u], Q[v])
        for fi in list(vf[v]):
            if not alive[fi]:
                continue
            t = faces[fi]
            if u in t:
                alive[fi] = False
                nf -= 1
                for x in t:
                    vf[x].discard(fi)
                continue
            faces[fi] = [u if x == v else x for x in t]
            vf[u].add(fi)
        vf[v].clear()
        removed_v.add(v)
        ver[u] += 1
        nbrs = set()
        for fi in vf[u]:
            for x in faces[fi]:
                if x != u:
                    nbrs.add(x)
        for x in nbrs:
            ver[x] += 0  # (their own stamps stay; the pair is pushed anew with u's new stamp)
            push(u, x) if u < x else push(x, u)
    # compact
    keep = sorted(set(x for fi, t in enumerate(faces) if alive[fi] for x in t))
    idx = {v: i for i, v in enumerate(keep)}
    P2 = [P[v] for v in keep]
    T2 = [tuple(idx[x] for x in t) for fi, t in enumerate(faces) if alive[fi]]
    # (duplicates)
    seen, T3 = set(), []
    for t in T2:
        s = tuple(sorted(t))
        if s in seen or len(set(t)) < 3:
            continue
        seen.add(s)
        T3.append(t)
    log('simplified to %d vertices, %d triangles' % (len(P2), len(T3)))
    return P2, T3
