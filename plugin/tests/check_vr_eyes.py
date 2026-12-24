"""Looks at the pictures a pretended headset was handed (tests/FakeHeadset.cpp) as the two eyes would see them.

    python check_vr_eyes.py <RYSUM_FAKE_XR_DIR>/<scene> [...]

Each eye's picture is laid out by the angle it is seen at, once by a runtime that goes by the field of view it is
told and once by one that takes the picture for the eye's own view, whatever it is told. In both the two eyes must
agree: things some metres away lie within about a degree of each other, and at the same height. Writes both.png
(left red, right cyan) beside the pictures."""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

N, R = 640, 0.75                       # the part both eyes see: tangents -0.75 .. 0.75


def seen(img, fov):
    """the picture sampled at the tangents x, y of the grid; fov: l r d u (tangents of the whole picture)"""
    h, w = img.shape[:2]
    l, r, d, u = fov
    t = np.linspace(-R, R, N)
    x = np.clip(((t - l) / (r - l) * w).astype(int), 0, w - 1)
    y = np.clip(((u - (-t)) / (u - d) * h).astype(int), 0, h - 1)
    return img[y][:, x]


def shift(a, b):
    """how far b lies beside a (tangent units: right, down), by the best match of their edges; how good it is"""
    def edges(p):
        g = p.astype(float).mean(axis=2)
        k = 5
        g = np.apply_along_axis(lambda v: np.convolve(v, np.ones(k) / k, "same"), 0, g)
        g = np.apply_along_axis(lambda v: np.convolve(v, np.ones(k) / k, "same"), 1, g)
        e = np.hypot(*np.gradient(g))
        e = e[8:-8, 8:-8]
        win = np.outer(np.hanning(e.shape[0]), np.hanning(e.shape[1]))
        return (e - e.mean()) * win
    ea, eb = edges(a), edges(b)
    n = 2 * ea.shape[0]
    c = np.fft.irfft2(np.conj(np.fft.rfft2(ea, (n, n))) * np.fft.rfft2(eb, (n, n)), (n, n))
    c /= np.sqrt((ea ** 2).sum() * (eb ** 2).sum()) + 1e-9
    dy, dx = np.unravel_index(np.argmax(c), c.shape)
    dy, dx = (dy - n if dy > n // 2 else dy), (dx - n if dx > n // 2 else dx)
    return dx * 2 * R / N, dy * 2 * R / N, float(c.max())


bad = 0
for arg in sys.argv[1:]:
    d = Path(arg)
    rows = [list(map(float, l.split())) for l in (d / "frames.txt").read_text().splitlines()]
    n = int(rows[-1][0])
    eyes = {int(r[1]): r for r in rows if int(r[0]) == n}
    pics = {e: np.asarray(Image.open(d / f"eye{e}_{n}.ppm").convert("RGB")) for e in eyes}
    for name, col in (("goes by the fov it is told", 8), ("takes the eye's own fov", 12)):
        v = {}
        for e, r in eyes.items():
            x, y, w, h, W, H = map(int, r[2:8])
            v[e] = seen(pics[e][H - y - h:H - y, x:x + w], r[col:col + 4])
        dx, dy, q = shift(v[0], v[1])
        # (a wheel of choices hangs 0.7 m ahead: there the eyes lie 5.2 degrees apart, as they must)
        want = -0.064 / 0.7 if "wheel" in d.name else 0.0
        ok = abs(dx - want) < 0.045 and abs(dy) < 0.006 and q > 0.3
        bad += not ok
        print(f"{'ok  ' if ok else 'FAIL'} {d.name}, a runtime that {name}: the right eye's picture lies "
              f"{np.degrees(np.arctan(dx)):+.1f} deg beside and {np.degrees(np.arctan(dy)):+.1f} deg below the left one's (match {q:.2f})")
        if col == 8:
            both = np.dstack([v[0].mean(axis=2), v[1].mean(axis=2), v[1].mean(axis=2)]).astype(np.uint8)
            Image.fromarray(both).save(d / "both.png")
    if eyes[0][16:19] == eyes[1][16:19]:
        # (the eyes in one place: where both look they must see the same, pixel by pixel)
        W, H = map(int, eyes[0][6:8])
        off = round((eyes[1][8] - eyes[0][8]) / (eyes[0][9] - eyes[0][8]) * W)
        diff = np.abs(pics[0][:, off:].astype(int) - pics[1][:, :W - off].astype(int)).max(axis=2)
        far = float((diff > 12).mean())
        bad += far > 0.004
        print(f"{'ok  ' if far <= 0.004 else 'FAIL'} {d.name}, both eyes in one place: {100 * far:.2f} % of the common picture differs")
        Image.fromarray(np.clip(diff * 4, 0, 255).astype(np.uint8)).save(d / "differs.png")
    print(f"     {d.name}: told {eyes[0][8:12]} / {eyes[1][8:12]}, the eye's own {eyes[0][12:16]}, picture {eyes[0][4:8]}")
sys.exit(1 if bad else 0)
