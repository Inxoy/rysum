"""Abstract black-and-white thumbnails and album covers for Rysum, with no text.

Made from Rysum's own pictures: the organ photos in plugin/resources and
clean frames of the plugin itself, namely the 3D Saal with the light off
(360 degree pictures) and the Klangfeld in black and white. Get those
frames from the snapshot tool (headless, no window):

    RYSUM_ONLY_WALK=1 RYSUM_THUMB_SHOTS=1 \
      plugin/build-dev2/RysumUiSnapshot_artefacts/Release/RysumUiSnapshot.exe \
      ../samples_declicked_loudnorm D:/RYSUM_plugin/video-renders/thumb_src

(run it from plugin/; in PowerShell through Start-Process -Wait -NoNewWindow)
and then

    .venv/Scripts/python videos/thumbnails/make_thumbnails.py \
      --src D:/RYSUM_plugin/video-renders/thumb_src --out DIR

Everything is code: ffmpeg only reads and writes the files; every
projection, mirror, smear, glitch, grain and scratch happens in numpy.
Each picture has its own seed, so the same run gives the same pictures.

Writes  DIR/youtube/NN-name.jpg   1280 x 720
        DIR/album/NN-name.jpg     3000 x 3000
        DIR/contact_youtube.jpg, DIR/contact_album.jpg   overview sheets
Only numpy and ffmpeg are needed (no PIL).
"""
import argparse
import subprocess
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
RES = ROOT / "plugin" / "resources"
SRC = ROOT.parent / "video-renders" / "thumb_src"


# ---------------------------------------------------------------- input/output
def ffmpeg(args, data=None):
    r = subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", *args],
                       input=data, stdout=subprocess.PIPE, check=True)
    return r.stdout


def size_of(path):
    w, h = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=width,height", "-of",
                           "csv=p=0", str(path)], stdout=subprocess.PIPE, text=True,
                          check=True).stdout.strip().split(",")
    return int(w), int(h)


def load(path, W=None, H=None, focus=(0.5, 0.5)):
    """Gray picture as floats 0..1. With W and H: scaled to cover W x H; focus
    picks the part that stays when the sides or top and bottom are cut."""
    if W is None:
        W, H = size_of(path)
        vf = "format=gray16le"
    else:
        fx, fy = focus
        vf = (f"scale={W}:{H}:force_original_aspect_ratio=increase:flags=lanczos,"
              f"crop={W}:{H}:(iw-{W})*{fx}:(ih-{H})*{fy},format=gray16le")
    raw = ffmpeg(["-i", str(path), "-vf", vf, "-frames:v", "1",
                  "-f", "rawvideo", "-pix_fmt", "gray16le", "-"])
    return np.frombuffer(raw, np.uint16).reshape(H, W).astype(np.float32) / 65535


def save(a, path, quality=2):
    H, W = a.shape
    data = (np.clip(a, 0, 1) * 65535 + 0.5).astype("<u2").tobytes()
    path.parent.mkdir(parents=True, exist_ok=True)
    ffmpeg(["-f", "rawvideo", "-pix_fmt", "gray16le", "-s", f"{W}x{H}", "-i", "-",
            "-pix_fmt", "yuvj444p", "-q:v", str(quality), str(path)], data)


def sample(a, sx, sy):
    """Bilinear lookup of a at the (float) positions sx, sy."""
    H, W = a.shape
    sx = np.clip(sx, 0, W - 1.001)
    sy = np.clip(sy, 0, H - 1.001)
    x0, y0 = sx.astype(int), sy.astype(int)
    fx, fy = sx - x0, sy - y0
    return ((a[y0, x0] * (1 - fx) + a[y0, x0 + 1] * fx) * (1 - fy)
            + (a[y0 + 1, x0] * (1 - fx) + a[y0 + 1, x0 + 1] * fx) * fy)


def fit(a, W, H, focus=(0.5, 0.5), zoom=1.0):
    """Scale an array to cover W x H (bilinear), with an extra zoom into focus."""
    h, w = a.shape
    s = max(W / w, H / h) * zoom
    fx, fy = focus
    x0 = (w * s - W) * fx
    y0 = (h * s - H) * fy
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    return sample(a, (x + x0) / s, (y + y0) / s)


# ------------------------------------------------------------------- effects
def blur(a, r):
    """Three box blurs in a row: close to a Gaussian of about r pixels."""
    r = max(1, int(r))
    for _ in range(3):
        for ax in (0, 1):
            p = np.pad(a, [(r + 1, r) if d == ax else (0, 0) for d in (0, 1)], mode="edge")
            c = np.cumsum(p, axis=ax, dtype=np.float64)
            a = ((np.take(c, range(2 * r + 1, c.shape[ax]), axis=ax)
                  - np.take(c, range(0, c.shape[ax] - 2 * r - 1), axis=ax)) / (2 * r + 1)).astype(np.float32)
    return a


def levels(a, lo=0.0, hi=1.0, gamma=1.0):
    return np.clip((a - lo) / (hi - lo), 0, 1) ** gamma


def screen(a, b):
    return 1 - (1 - a) * (1 - b)


def vignette(a, strength=0.6, power=2.2):
    H, W = a.shape
    y, x = np.mgrid[-1:1:H * 1j, -1:1:W * 1j]
    r = np.sqrt(x * x * (W / max(W, H)) ** 2 + y * y * (H / max(W, H)) ** 2) / 0.75
    return a * (1 - strength * np.clip(r, 0, 1.4) ** power)


def halation(a, threshold=0.7, radius=20, amount=0.8):
    return screen(a, amount * blur(np.clip(a - threshold, 0, 1) / (1 - threshold), radius))


def grain(a, rng, amount=0.035, size=1.5):
    """Film grain: coarser than a pixel, strongest in the mid tones."""
    H, W = a.shape
    h, w = int(H / size) + 2, int(W / size) + 2
    n = rng.standard_normal((h, w)).astype(np.float32)
    yi = (np.arange(H) / size).astype(int)
    xi = (np.arange(W) / size).astype(int)
    n = blur(n[yi][:, xi], max(1, size / 2))
    n /= n.std() + 1e-6
    mid = 0.35 + 2.6 * a * (1 - a)
    return a + amount * n * mid


def dust(a, rng, specks=120, hairs=4, scratches=2):
    """A few specks, hairs and vertical scratches, as on an old print."""
    H, W = a.shape
    s = max(H, W) / 1280
    layer = np.zeros_like(a)
    for _ in range(specks):
        x, y = rng.integers(0, W), rng.integers(0, H)
        r = int(rng.uniform(0.6, 2.2) * s)
        layer[max(0, y - r):y + r + 1, max(0, x - r):x + r + 1] += rng.uniform(-0.6, 0.6)
    for _ in range(hairs):
        x, y = rng.uniform(0, W), rng.uniform(0, H)
        ang = rng.uniform(0, np.pi)
        for t in np.linspace(0, rng.uniform(20, 90) * s, 200):
            ang += rng.normal(0, 0.05)
            xi, yi = int(x + t * np.cos(ang)), int(y + t * np.sin(ang))
            if 0 <= xi < W and 0 <= yi < H:
                layer[yi, xi] = 0.5
    for _ in range(scratches):
        x = rng.integers(0, W)
        y0, y1 = rng.integers(0, H // 2), rng.integers(H // 2, H)
        w = max(1, int(s))
        wob = np.cumsum(rng.normal(0, 0.15, y1 - y0)).astype(int)
        for i, y in enumerate(range(y0, y1)):
            xx = np.clip(x + wob[i], 0, W - w)
            layer[y, xx:xx + w] += rng.uniform(0.1, 0.35)
    return a + 0.5 * blur(layer, max(1, s * 0.6))


def glitch(a, rng, bands=14, shift=80, height=(4, 40)):
    """Horizontal bands slid sideways: the Raumglitch of the plugin, on paper."""
    a = a.copy()
    H, W = a.shape
    s = max(H, W) / 1280
    for _ in range(bands):
        y = rng.integers(0, H)
        h = int(rng.uniform(*height) * s)
        a[y:y + h] = np.roll(a[y:y + h], int(rng.normal(0, shift * s)), axis=1)
    return a


def drip(a, threshold=0.35, decay=0.985, up=False):
    """Light that runs down (or up) from everything brighter than threshold,
    like a sorted column of pixels."""
    src = np.clip(a - threshold, 0, 1) / (1 - threshold)
    out = np.empty_like(a)
    rows = range(a.shape[0] - 1, -1, -1) if up else range(a.shape[0])
    prev = np.zeros(a.shape[1], np.float32)
    for y in rows:
        prev = np.maximum(src[y], prev * decay)
        out[y] = prev
    return np.maximum(a, out)


def echo(a, dx, dy, copies=6, decay=0.6):
    """A long exposure: the picture repeated along (dx, dy), each fainter."""
    out = a.copy()
    w = 1.0
    for i in range(1, copies + 1):
        w *= decay
        out = np.maximum(out, w * np.roll(a, (int(dy * i), int(dx * i)), axis=(0, 1)))
    return out


def reflect(a, horizon=0.55, ripple=6.0, fade=0.55, rng=None):
    """Everything above the horizon mirrored below it, as on black water."""
    H, W = a.shape
    h = int(H * horizon)
    out = a.copy()
    y = np.arange(H - h)
    src_rows = np.clip(h - 1 - y, 0, H - 1)
    shift = (ripple * np.sin(y * 0.35) * (1 + y / (H - h) * 3)).astype(int)
    xs = (np.arange(W)[None, :] + shift[:, None]) % W
    low = a[src_rows][:, None, :][:, 0, :]
    low = np.take_along_axis(low, xs, axis=1)
    out[h:] = blur(low, 2) * fade * (1 - y / (H - h))[:, None] ** 0.7
    return out


def little_planet(pano, W, H, scale=0.42, turn=0.0, inside=False):
    """A 360 degree picture bent into a small planet: the floor in the
    middle and the walls standing round it (inside=True: the ceiling)."""
    ox = oy = 0.0
    ph, pw = pano.shape
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    m = min(W, H)
    x = (x - W / 2) / m + ox
    y = (y - H / 2) / m + oy
    r = np.sqrt(x * x + y * y)
    lon = (np.arctan2(y, x) + turn) % (2 * np.pi)
    lat = 2 * np.arctan(r / scale) - np.pi / 2          # -90 deg (down) in the middle
    if inside:
        lat = -lat
    sx = lon / (2 * np.pi) * pw
    sy = (np.pi / 2 - lat) / np.pi * (ph - 1)
    return sample(pano, sx % (pw - 1), sy)


def framed_planet(pano, W, H, scale=0.42, inside=False, at=np.pi / 2, k=1.6):
    """A little planet turned so that its light lies at the angle at (pi/2:
    below the middle), drawn larger and cut out round that light."""
    lo = little_planet(pano, 256, 256, scale, 0.0, inside) ** 4
    yy, xx = np.mgrid[0:256, 0:256] - 128.0
    phi = np.arctan2((lo * yy).sum(), (lo * xx).sum())
    BW, BH = int(W * k), int(H * k)
    big = little_planet(pano, BW, BH, scale / k, phi - at, inside)
    st = max(1, BW // 400)
    sm = big[::st, ::st] ** 4
    yy, xx = np.mgrid[0:sm.shape[0], 0:sm.shape[1]]
    cx = int((sm * xx).sum() / sm.sum() * st)
    cy = int((sm * yy).sum() / sm.sum() * st)
    x0 = int(np.clip(cx - W / 2, 0, BW - W))
    y0 = int(np.clip(cy - H / 2, 0, BH - H))
    return big[y0:y0 + H, x0:x0 + W]


def kaleido(a, W, H, segments=8, scale=1.0, turn=0.0):
    """The picture folded round its middle into a mirrored star."""
    h, w = a.shape
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    m = min(W, H)
    x = (x - W / 2) / m
    y = (y - H / 2) / m
    r = np.sqrt(x * x + y * y) * scale
    seg = 2 * np.pi / segments
    th = (np.arctan2(y, x) + turn) % seg
    th = np.minimum(th, seg - th)
    sx = w / 2 + r * np.cos(th) * w * 0.9
    sy = h / 2 + r * np.sin(th) * h * 0.9 * (w / h)
    return sample(a, sx, sy)


def finish(a, rng, grain_amount=0.035, grain_size=1.5, vig=0.35):
    a = vignette(a, vig, 2.4)
    a = dust(a, rng, specks=min(500, int(120 * a.size / (1280 * 720))))
    return np.clip(grain(a, rng, grain_amount, grain_size), 0, 1)


# ------------------------------------------------------------------ pictures
def pano(i):
    return load(SRC / f"thumb_dark360_{i}.png")


def field(i, W, H, focus=(0.5, 0.5)):
    return load(SRC / f"thumb_field_{i}.png", W, H, focus)


def fieldsaal(i, W, H, focus=(0.5, 0.5)):
    return load(SRC / f"thumb_fieldsaal_{i}.png", W, H, focus)


def lit_pipes(i, W, H, zoom=1.0, focus=(0.5, 0.5)):
    """The front of a dark 360 picture: the pipes that sound, and little else."""
    p = pano(i)
    ph, pw = p.shape
    front = p[int(ph * 0.18):int(ph * 0.62), int(pw * 0.25):int(pw * 0.75)]
    return fit(front, W, H, focus, zoom)


def yt_wasser(rng, W, H):
    """The sounding pipes in the dark, mirrored in black water."""
    a = levels(lit_pipes(4, W, H, 1.25, (0.5, 0.45)), 0.04, 0.6, 1.3)
    a = reflect(halation(a, 0.5, 14, 0.9), 0.6, 5, 0.6)
    return a


def yt_planet(rng, W, H):
    """The dark Saal bent into a ring of light."""
    a = levels(framed_planet(pano(4), W, H, 0.30), 0.05, 0.6, 1.5)
    return halation(a, 0.45, 16, 0.9)


def yt_feld(rng, W, H):
    """Two moments of the Klangfeld, one upside down, laid over each other."""
    a = levels(field(0, W, H), 0.02, 0.85, 1.2)
    b = levels(field(4, W, H), 0.02, 0.85, 1.2)[::-1, ::-1]
    return halation(screen(a, 0.7 * b), 0.6, 24, 0.6)


def yt_tropfen(rng, W, H):
    """The lit pipes running down like wax."""
    a = levels(lit_pipes(1, W, H, 1.6, (0.5, 0.3)), 0.05, 0.6, 1.4)
    a = drip(a, 0.45, 0.992)
    return glitch(halation(a, 0.6, 10, 0.6), rng, bands=5, shift=40, height=(2, 10))


def yt_sog(rng, W, H):
    """The sounding pipes rolled into a tunnel that pulls toward its middle."""
    front = levels(lit_pipes(4, 1600, 900, 1.1, (0.5, 0.45)), 0.04, 0.55, 1.4)
    h, w = front.shape
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    x = (x - W / 2) / H
    y = (y - H / 2) / H
    r = np.sqrt(x * x + y * y) + 1e-4
    th = (np.arctan2(y, x) / (2 * np.pi) + 0.5) * 3 % 1.0
    th = 1 - np.abs(2 * th - 1)
    a = sample(front, th * (w - 1), (1 - np.clip(0.12 / r, 0, 1)) * (h - 1))
    a = a * np.clip(r * 6 - 0.3, 0, 1)
    return halation(glitch(a, rng, bands=6, shift=30, height=(2, 12)), 0.5, 14, 0.8)


def yt_geister(rng, W, H):
    """The real front pipes as a negative, haunted by the Klangfeld from inside."""
    photo = levels(load(RES / "org_pipes.jpg", W, H, (0.5, 0.3)), 0.1, 0.9)
    neg = (1 - photo) * 0.35
    f = levels(fieldsaal(0, W, H), 0.02, 0.5, 1.1)
    return halation(screen(neg * (0.4 + f), f), 0.5, 18, 0.7)


def yt_spirale(rng, W, H):
    """A Klangfeld seen from above, folded into an eight-pointed star."""
    a = levels(field(1, 640, 360), 0.05, 0.5, 1.5)
    k = kaleido(a, W, H, 8, 0.5, 0.3)
    return halation(k, 0.55, 18, 0.7)


def yt_aufstieg(rng, W, H):
    """The Klangfeld inside the Saal, rising as a long exposure."""
    a = levels(fieldsaal(3, W, H), 0.02, 0.55, 1.2)
    a = echo(a, 0, -10, copies=12, decay=0.82)
    return halation(a, 0.5, 20, 0.8)


YOUTUBE = [
    ("01-wasser", yt_wasser),
    ("02-planet", yt_planet),
    ("03-feld", yt_feld),
    ("04-tropfen", yt_tropfen),
    ("05-sog", yt_sog),
    ("06-geister", yt_geister),
    ("07-stern", yt_spirale),
    ("08-aufstieg", yt_aufstieg),
]


# album covers, 3000 x 3000
def al_planet(rng, W, H):
    """The dark Saal as a small planet, pipes standing round its rim."""
    a = levels(framed_planet(pano(4), W, H, 0.3), 0.04, 0.55, 1.5)
    return halation(a, 0.45, 40, 0.9)


def al_himmel(rng, W, H):
    """The same Saal turned inside out: the ceiling in the middle, the lit pipes hanging into it."""
    a = levels(framed_planet(pano(1), W, H, 0.6, inside=True, at=-np.pi / 2), 0.04, 0.6, 1.4)
    a = halation(a, 0.45, 50, 0.9)
    return np.maximum(a, 0.0)


def al_rose(rng, W, H):
    """The Klangfeld from inside the Saal folded into a rose window."""
    a = levels(load(SRC / "thumb_field_0.png"), 0.05, 1.0, 1.8)
    k = kaleido(a, W, H, 12, 0.5, 0.0)
    r = np.sqrt(((np.mgrid[0:H, 0:W][1] - W / 2) / W) ** 2 + ((np.mgrid[0:H, 0:W][0] - H / 2) / H) ** 2)
    k = k * np.clip((0.48 - r) * 30, 0, 1)
    return halation(k, 0.5, 40, 0.8)


def al_saeulen(rng, W, H):
    """Lit pipes dripping into a reflection of themselves."""
    a = levels(lit_pipes(4, W, H, 1.0, (0.5, 0.4)), 0.04, 0.45, 1.4)
    a = drip(a, 0.55, 0.994)
    a = reflect(a, 0.62, 9, 0.5)
    return halation(a, 0.5, 30, 0.7)


ALBUM = [
    ("01-planet", al_planet),
    ("02-himmel", al_himmel),
    ("03-rose", al_rose),
    ("04-saeulen", al_saeulen),
]


def main():
    global SRC
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=str(SRC), help="folder with the snapshot tool's thumb_*.png")
    ap.add_argument("--out", default=str(ROOT.parent / "video-renders" / "thumbnails"))
    ap.add_argument("--only", help="make only pictures whose name contains this")
    args = ap.parse_args()
    SRC = Path(args.src)
    out = Path(args.out)
    made = {"youtube": [], "album": []}

    for i, (name, make) in enumerate(YOUTUBE):
        if args.only and args.only not in name:
            continue
        a = make(np.random.default_rng(1000 + i), 1280, 720)
        a = finish(a, np.random.default_rng(2000 + i))
        save(a, out / "youtube" / f"{name}.jpg")
        made["youtube"].append(out / "youtube" / f"{name}.jpg")
        print("youtube", name)

    for i, (name, make) in enumerate(ALBUM):
        if args.only and args.only not in name:
            continue
        a = make(np.random.default_rng(3000 + i), 3000, 3000)
        a = finish(a, np.random.default_rng(4000 + i), grain_amount=0.04, grain_size=2.4, vig=0.3)
        save(a, out / "album" / f"{name}.jpg")
        made["album"].append(out / "album" / f"{name}.jpg")
        print("album", name)

    for kind, cols, w in (("youtube", 2, 640), ("album", 2, 900)):
        ps = made[kind]
        if len(ps) < 2:
            continue
        ins = sum((["-i", str(p)] for p in ps), [])
        sc = ";".join(f"[{i}]scale={w}:-2[c{i}]" for i in range(len(ps)))
        h = w * 720 // 1280 if kind == "youtube" else w
        lay = "|".join(f"{(i % cols) * w}_{(i // cols) * h}" for i in range(len(ps)))
        ffmpeg(ins + ["-filter_complex", sc + ";" + "".join(f"[c{i}]" for i in range(len(ps)))
                      + f"xstack=inputs={len(ps)}:layout={lay}:fill=black", "-q:v", "3",
                      str(out / f"contact_{kind}.jpg")])
    print("written to", out)


if __name__ == "__main__":
    main()
