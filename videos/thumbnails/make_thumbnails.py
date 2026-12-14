"""Grainy black-and-white thumbnails and album covers for Rysum, made from
the organ photos and the walk screenshots that are already in the repo.

Everything is code: ffmpeg only reads the pictures, sets the type and writes
the files; every blend, glitch, grain, scratch and dither happens in numpy.
Each picture has its own seed, so the same run gives the same pictures.

    .venv/Scripts/python videos/thumbnails/make_thumbnails.py --out DIR

Writes  DIR/youtube/NN-name.jpg       1280 x 720, with title
        DIR/youtube/NN-name_clean.jpg the same without the title
        DIR/album/NN-name.jpg         3000 x 3000
        DIR/contact_youtube.jpg, DIR/contact_album.jpg   overview sheets
Only numpy and ffmpeg are needed (no PIL).
"""
import argparse
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
RES = ROOT / "plugin" / "resources"
SCREENS = ROOT / "PaperDoc" / "rysum_paper" / "screens"
FONTS = ROOT / "PaperDoc" / "rysum_paper" / "fonts"
ENGINE = ROOT / "plugin" / "source" / "OrganEngine.cpp"

FELL = "RysumFell-Roman.ttf"
FELL_I = "RysumFell-Italic.ttf"
FRAKTUR = "UnifrakturMaguntia-Book.ttf"
MONO = "IBMPlexMono-Regular.ttf"

# The walk screenshots are 1280 x 760 with buttons above and below and the
# map in the lower right; this is the part with only the room in it.
WALK_VIEW = (0, 120, 1280, 440)

TMP = Path(tempfile.mkdtemp(prefix="rysum_thumbs_"))
for f in (FELL, FELL_I, FRAKTUR, MONO):
    shutil.copy(FONTS / f, TMP / f)


# ---------------------------------------------------------------- input/output
def ffmpeg(args, data=None):
    r = subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", *args],
                       input=data, stdout=subprocess.PIPE, cwd=TMP, check=True)
    return r.stdout


def load(path, W, H, crop=None, focus=(0.5, 0.5)):
    """Gray picture as floats 0..1, scaled to cover W x H; focus picks the
    part that stays when the sides or top and bottom are cut."""
    vf = []
    if crop:
        x, y, w, h = crop
        vf.append(f"crop={w}:{h}:{x}:{y}")
    fx, fy = focus
    vf += [f"scale={W}:{H}:force_original_aspect_ratio=increase:flags=lanczos",
           f"crop={W}:{H}:(iw-{W})*{fx}:(ih-{H})*{fy}", "format=gray16le"]
    raw = ffmpeg(["-i", str(path), "-vf", ",".join(vf), "-frames:v", "1",
                  "-f", "rawvideo", "-pix_fmt", "gray16le", "-"])
    return np.frombuffer(raw, np.uint16).reshape(H, W).astype(np.float32) / 65535


def save(a, path, quality=2):
    H, W = a.shape
    data = (np.clip(a, 0, 1) * 65535 + 0.5).astype("<u2").tobytes()
    path.parent.mkdir(parents=True, exist_ok=True)
    ffmpeg(["-f", "rawvideo", "-pix_fmt", "gray16le", "-s", f"{W}x{H}", "-i", "-",
            "-pix_fmt", "yuvj444p", "-q:v", str(quality), str(path)], data)


def text(W, H, s, font, size, x="(w-text_w)/2", y="(h-text_h)/2", spacing=0):
    """A white-on-black mask of the text, set by ffmpeg's drawtext."""
    (TMP / "t.txt").write_bytes(s.encode("utf-8"))
    vf = (f"drawtext=fontfile={font}:textfile=t.txt:fontsize={size}:fontcolor=white"
          f":x={x}:y={y}:line_spacing={spacing}:expansion=none,format=gray16le")
    raw = ffmpeg(["-f", "lavfi", "-i", f"color=c=black:s={W}x{H}", "-vf", vf,
                  "-frames:v", "1", "-f", "rawvideo", "-pix_fmt", "gray16le", "-"])
    return np.frombuffer(raw, np.uint16).reshape(H, W).astype(np.float32) / 65535


def engine_code(lines=46):
    """Rysum's own code: the key click that is heard from the pipes."""
    src = ENGINE.read_text(encoding="utf-8").splitlines()
    i = next(n for n, l in enumerate(src) if l.startswith("void OrganEngine::keyClick"))
    return "\n".join(l.replace("\t", "    ") for l in src[i:i + lines])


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


def grain(a, rng, amount=0.08, size=1.6):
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


def dust(a, rng, specks=400, hairs=12, scratches=5):
    """Specks, hairs and vertical scratches, as on an old print."""
    H, W = a.shape
    s = max(H, W) / 1280
    layer = np.zeros_like(a)
    for _ in range(specks):
        x, y = rng.integers(0, W), rng.integers(0, H)
        r = int(rng.uniform(0.6, 2.6) * s)
        layer[max(0, y - r):y + r + 1, max(0, x - r):x + r + 1] += rng.uniform(-1, 1)
    for _ in range(hairs):
        x, y = rng.uniform(0, W), rng.uniform(0, H)
        ang = rng.uniform(0, np.pi)
        for t in np.linspace(0, rng.uniform(20, 90) * s, 200):
            ang += rng.normal(0, 0.05)
            xi, yi = int(x + t * np.cos(ang)), int(y + t * np.sin(ang))
            if 0 <= xi < W and 0 <= yi < H:
                layer[yi, xi] = -0.8
    for _ in range(scratches):
        x = rng.integers(0, W)
        y0 = rng.integers(0, H // 2)
        y1 = rng.integers(H // 2, H)
        sign = rng.choice([-1, 1])
        w = max(1, int(s))
        wob = (np.cumsum(rng.normal(0, 0.15, y1 - y0)) ).astype(int)
        for i, y in enumerate(range(y0, y1)):
            xx = np.clip(x + wob[i], 0, W - w)
            layer[y, xx:xx + w] += sign * rng.uniform(0.2, 0.6)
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


def smear(a, rng, x0, x1, y_from, strength=1.0):
    """Pull the columns between x0 and x1 down from row y_from, like a slit scan."""
    a = a.copy()
    H, W = a.shape
    for x in range(int(x0 * W), int(x1 * W)):
        y = int(y_from * H + rng.normal(0, 0.04 * H))
        y = int(np.clip(y, 0, H - 1))
        a[y:, x] = a[y:, x] * (1 - strength) + strength * a[y, x]
    return a


def echo(a, dx, dy, copies=6, decay=0.6):
    """A long exposure: the picture repeated along (dx, dy), each fainter."""
    out = a.copy()
    w = 1.0
    for i in range(1, copies + 1):
        w *= decay
        out = np.maximum(out, w * np.roll(a, (int(dy * i), int(dx * i)), axis=(0, 1)))
    return out


def mirror(a, quad=False):
    H, W = a.shape
    left = a[:, : W // 2]
    a = np.concatenate([left, left[:, ::-1]], axis=1)
    if W % 2:
        a = np.concatenate([a, a[:, -1:]], axis=1)
    if quad:
        top = a[: H // 2]
        a = np.concatenate([top, top[::-1]], axis=0)
        if H % 2:
            a = np.concatenate([a, a[-1:]], axis=0)
    return a


def dither(a, cell=6):
    """One-bit ordered dither with big dots, like a photocopy."""
    bayer = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) / 16 + 1 / 32
    H, W = a.shape
    t = np.kron(bayer, np.ones((cell, cell)))
    t = np.tile(t, (H // t.shape[0] + 1, W // t.shape[1] + 1))[:H, :W]
    small = blur(a, cell / 2)
    return (small > t).astype(np.float32)


def title(a, mask, glow=16, darken=0.75):
    """Lay the text over the picture with a soft dark halo behind it."""
    halo = np.clip(blur(mask, glow) * 2.2, 0, 1)
    return np.maximum(a * (1 - darken * halo), mask)


def finish(a, rng, grain_amount=0.07, grain_size=1.6, dirt=True):
    """Dust and grain over everything, the title included."""
    if dirt:
        a = dust(a, rng, specks=min(1500, int(350 * a.size / (1280 * 720))))
    return np.clip(grain(a, rng, grain_amount, grain_size), 0, 1)


# ------------------------------------------------------------------ pictures
YT = (1280, 720)


def yt_zerfaellt(rng, W, H):
    """08 Die Orgel zerfällt: the real front pipes, mirrored, sliding apart."""
    a = load(RES / "org_pipes.jpg", W, H, focus=(0.5, 0.35))
    a = mirror(levels(a, 0.04, 0.8, 0.9))
    a = glitch(a, rng, bands=16, shift=110, height=(3, 50))
    a = smear(a, rng, 0.42, 0.58, 0.55, 0.9)
    return halation(a, 0.75, 14, 0.5)


def yt_licht_aus(rng, W, H):
    """09 Licht aus: the dark crypt, only the lit pipes glowing."""
    a = load(SCREENS / "ui_begehen_dunkel.jpg", W, H, WALK_VIEW, focus=(0.3, 0.5))
    a = levels(a, 0.05, 0.75, 1.6)
    return halation(a, 0.55, 26, 1.0)


def yt_kathedrale(rng, W, H):
    """02 Kathedrale: the walk's hall church and the real pipes, one exposure."""
    hall = levels(load(SCREENS / "ui_begehen_hallenkirche.jpg", W, H, WALK_VIEW), 0.1, 0.85)
    pipes = levels(load(RES / "org_pipes.jpg", W, H, focus=(0.5, 0.2)), 0.05, 0.95, 1.3)
    a = screen(0.85 * hall, 0.55 * np.fliplr(pipes))
    return halation(levels(a, 0.12, 1.0, 1.2), 0.7, 20, 0.6)


def yt_kopfhoerer(rng, W, H):
    """04 Kopfhörer auf: the keys, drifting, with the click's code behind them."""
    keys = levels(load(RES / "keys.jpg", W, H, focus=(0.5, 0.55)), 0.1, 0.95, 1.2)
    a = echo(keys, 9, -6, copies=7, decay=0.62)
    code = text(W, H, engine_code(40), MONO, 15, x=40, y=30, spacing=4)
    a = screen(a * 0.9, 0.35 * code)
    return glitch(a, rng, bands=6, shift=40)


def yt_stimmungen(rng, W, H):
    """05 Alte Stimmungen: the stop knobs with their old labels."""
    a = load(RES / "org_jamb_l.jpg", W, H, focus=(0.5, 0.52))
    b = load(RES / "org_jamb_r.jpg", W, H, focus=(0.5, 0.6))
    a = np.maximum(levels(a, 0.1, 0.9, 1.3), 0.45 * np.roll(levels(b, 0.1, 0.9), W // 3, axis=1))
    return halation(a, 0.8, 12, 0.4)


def yt_flieht(rng, W, H):
    """10 Die Orgel flieht: the row of pipes, streaking upward."""
    a = levels(load(SCREENS / "ui_begehen_reihe.jpg", W, H, WALK_VIEW, focus=(0.5, 0.7)), 0.1, 0.9, 1.3)
    a = echo(a, 0, -14, copies=10, decay=0.78)
    return halation(a, 0.7, 18, 0.7)


def yt_sechzehn(rng, W, H):
    """14 Wait for the sixteen foot: the wooden draw of the 16', a huge 16' behind it."""
    a = load(RES / "k_praestant16.jpg", W, H, focus=(0.5, 0.4))
    a = levels(a, 0.3, 0.95, 2.2)
    big = text(W, H, "16'", FRAKTUR, 640, x="w*0.06", y="(h-text_h)/2-30")
    a = screen(a, 0.22 * blur(big, 2))
    return halation(a, 0.7, 16, 0.6)


def yt_something_off(rng, W, H):
    """20 Something is off: the Trompete knob, its right half in negative."""
    a = levels(load(RES / "k_trompete.jpg", W, H, focus=(0.5, 0.55)), 0.08, 0.85, 1.2)
    seam = int(W * 0.56)
    a[:, seam:] = 0.92 - 0.8 * a[:, seam:]
    a = glitch(a, rng, bands=9, shift=30, height=(2, 18))
    return levels(a, 0.0, 1.0, 1.2)


YOUTUBE = [
    ("08-die-orgel-zerfaellt", yt_zerfaellt, "DIE ORGEL\nZERFÄLLT", "left"),
    ("09-licht-aus", yt_licht_aus, "LICHT AUS", "right"),
    ("02-kathedrale", yt_kathedrale, "KATHEDRALE", "bottom"),
    ("04-kopfhoerer-auf", yt_kopfhoerer, "KOPFHÖRER\nAUF.", "right"),
    ("05-alte-stimmungen", yt_stimmungen, "ALTE\nSTIMMUNGEN", "right"),
    ("10-die-orgel-flieht", yt_flieht, "DIE ORGEL\nFLIEHT", "left"),
    ("14-wait-for-the-sixteen-foot", yt_sechzehn, "wait for\nthe 16'", "right"),
    ("20-something-is-off", yt_something_off, "something\nis off", "left"),
]


def yt_title(a, words, where):
    W, H = a.shape[1], a.shape[0]
    pos = {"left": ("70", "h-text_h-80"), "right": ("w-text_w-70", "h-text_h-80"),
           "bottom": ("(w-text_w)/2", "h-text_h-70")}[where]
    big = text(W, H, words, FELL, 112, *pos, spacing=-6)
    small = text(W, H, "Rysum", FRAKTUR, 54, x="w-text_w-40" if where != "right" else "40", y="30")
    return title(title(a, big, 22, 0.8), 0.9 * small, 10, 0.6)


# album covers, 3000 x 3000
AL = (3000, 3000)


def al_knopf(rng, W, H):
    """The pull knob of the Praestant, alone in the dark."""
    a = load(RES / "k_praestant.jpg", W, H, focus=(0.5, 0.5))
    a = vignette(levels(a, 0.15, 0.9, 1.6), 0.8, 1.6)
    return halation(a, 0.7, 60, 0.5)


def al_rosette(rng, W, H, segments=12):
    """The front pipes bent round into a rose window: the angle runs across
    the photo (mirrored in every segment), the radius runs down it."""
    src = levels(load(RES / "org_pipes.jpg", 840, 1338), 0.05, 0.9, 1.1)
    sh, sw = src.shape
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    x = (x - W / 2) / (W / 2)
    y = (y - H / 2) / (H / 2)
    r = np.sqrt(x * x + y * y)
    th = np.arctan2(y, x) % (2 * np.pi / segments) / (2 * np.pi / segments)
    th = 1 - np.abs(2 * th - 1)
    sx = np.clip(0.15 * sw + th * 0.7 * sw, 0, sw - 1).astype(int)
    sy = np.clip(r / 0.95 * (sh - 1), 0, sh - 1).astype(int)
    a = src[sy, sx] * np.clip((1.0 - r) * 8, 0, 1)
    a = a * (0.35 + 0.65 * np.clip(r * 3, 0, 1))
    return halation(levels(a, 0.05, 0.95, 1.1), 0.75, 30, 0.6)


def al_code(rng, W, H):
    """The keys as a photocopy, on a wall of the engine's code."""
    code = text(W, H, engine_code(120), MONO, 34, x=60, y=40, spacing=7)
    keys = load(RES / "keys.jpg", 2400, 1100, focus=(0.5, 0.5))
    keys = dither(levels(keys, 0.12, 0.92, 1.1), cell=5)
    a = 0.4 * code
    y0 = (H - keys.shape[0]) // 2
    x0 = (W - keys.shape[1]) // 2
    a[y0:y0 + keys.shape[0], x0:x0 + keys.shape[1]] = np.maximum(
        keys * 0.92, a[y0:y0 + keys.shape[0], x0:x0 + keys.shape[1]])
    return glitch(a, rng, bands=10, shift=60, height=(6, 40))


def al_wand(rng, W, H):
    """The church wall and its painted cross, with the crypt behind it."""
    wall = levels(load(RES / "wall.jpg", W, H, focus=(0.32, 0.22)), 0.25, 0.95, 1.6)
    crypt = levels(load(SCREENS / "ui_begehen_dunkel.jpg", W, H, WALK_VIEW, focus=(0.3, 0.5)), 0.05, 0.8, 1.4)
    a = wall * 0.75 + 0.55 * halation(crypt, 0.5, 40, 1.0) * (1 - wall * 0.6)
    return levels(a, 0.08, 1.0, 1.1)


ALBUM = [
    ("01-knopf", al_knopf, "RYSUM", "Praestant 8'"),
    ("02-rosette", al_rosette, "RYSUM", None),
    ("03-code", al_code, "rysum", "OrganEngine::keyClick"),
    ("04-wand", al_wand, "RYSUM", "Licht aus"),
]


def al_title(a, name, words, sub):
    W, H = a.shape[1], a.shape[0]
    if name == "03-code":
        big = text(W, H, words, MONO, 220, x="(w-text_w)/2", y="h-text_h-260")
        s = text(W, H, sub, MONO, 70, x="(w-text_w)/2", y="h-text_h-150")
    else:
        big = text(W, H, words, FELL, 300, x="(w-text_w)/2", y="160")
        s = text(W, H, sub or "", FELL_I, 96, x="(w-text_w)/2", y="h-text_h-170")
    big = big * 0.95
    return title(title(a, big, 40, 0.75), 0.8 * s, 20, 0.5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(ROOT.parent / "video-renders" / "thumbnails"))
    ap.add_argument("--only", help="make only pictures whose name contains this")
    args = ap.parse_args()
    out = Path(args.out)
    made = {"youtube": [], "album": []}

    for i, (name, make, words, where) in enumerate(YOUTUBE):
        if args.only and args.only not in name:
            continue
        rng = np.random.default_rng(1000 + i)
        a = vignette(make(rng, *YT), 0.35, 2.6)
        clean = finish(a, np.random.default_rng(2000 + i))
        save(clean, out / "youtube" / f"{name}_clean.jpg")
        t = finish(yt_title(a, words, where), np.random.default_rng(2000 + i))
        save(t, out / "youtube" / f"{name}.jpg")
        made["youtube"].append(out / "youtube" / f"{name}.jpg")
        print("youtube", name)

    for i, (name, make, words, sub) in enumerate(ALBUM):
        if args.only and args.only not in name:
            continue
        rng = np.random.default_rng(3000 + i)
        a = vignette(make(rng, *AL), 0.4, 2.2)
        a = al_title(a, name, words, sub)
        a = finish(a, np.random.default_rng(4000 + i), grain_amount=0.075, grain_size=3.2)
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
    shutil.rmtree(TMP, ignore_errors=True)
    print("written to", out)


if __name__ == "__main__":
    main()
