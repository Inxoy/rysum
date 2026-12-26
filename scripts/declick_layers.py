"""Take the recorded key clicks out of the pipe samples without touching the tone: declicking by layers.

declick_pipes.py replaces the whole band of a click by a prediction and declick_learned.py turns bins down; both
also take some of the tone with the click (dents of up to 10 ms at the key-up, partials turned down). Here the
sound is taken apart first, and only the layer the click is in is turned down:

* Tone: the partials found in the held sound (the loop's long spectrum), fitted by least squares in every short
  frame (three periods, 24 ms at least) with their own amplitude and phase, so they follow the attack and the decay.
  The frequencies are fixed, so one pseudo-inverse serves all frames. The tone goes through unchanged.
* The rest (breath, chiff, click, thump) is split into bands that add up to it again. In each band the short
  level is compared with the level on both sides of it (medians 8-40 ms away): what stands above BOTH is a
  click and is turned down to them; a chiff that lasts, or an onset that stays, does not stand above both.
* Below the lowest partial a pipe has no sound of its own: there the key's thump is turned down to the level
  of the held sound (from the start of the file to the loop, and from the key-up on).
* The tone fit is repeated on the cleaned sound (the click leaks a little into the first fit).

* A tick inside the loop (a key or a knock while the pipe was held) comes back on every pass of a held note. There
  only what stands 10 dB and more above both sides, above the lowest partial, is turned down.

Nothing is synthesised and no gain is ever above 1. Loop points, lengths and metadata stay; a loop without a tick
stays bit for bit.
Key-down, key-up and loop of each pipe are then compared with a reference version of it, if one is given (--ref,
e.g. the library declicked before): the new one is only taken where the measured clicks are not louder (see faults()
and cracks()), else the layers on top of the reference, else the reference as it is.

    python scripts/declick_layers.py --lib rysum-samples --out samples_declicked2 --ref samples_declicked_loudnorm

    python scripts/declick_layers.py --lib rysum-samples --bench 6          (a test with a known truth)

--lib is the recorded library (its clicks still in). With --ref, gains and trims of the reference are applied, its
metadata, loops and noises are copied, and the result is a drop-in for it. --out must be a new folder; nothing
is ever written into --lib or --ref. A report (declick_layers.json) goes next to the pipes. Needs numpy, scipy, soundfile.
"""
import argparse
import json
import shutil
import sys
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.fft import irfft, next_fast_len, rfft
from scipy.ndimage import maximum_filter1d, minimum_filter1d, uniform_filter1d
from scipy.signal import butter, find_peaks, sosfiltfilt

SR = 48000
LOOP_GUARD = 2048               # samples before the loop left alone (the loop's crossfade reads up to 1440 there)
END_GUARD = 16                  # samples after the loop's end left alone (interpolation reads one)
FADE = 240                      # samples of crossfade at the edges of the windows towards the loop
HOP = 96                        # samples between the frames of the tone fit
MAX_PARTIALS = 60
SPLITS = (250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0)  # band edges above the lowest partial
SUB = 0.75                      # below this times the lowest partial a pipe has no sound of its own
CRACK_AFTER, THUMP_AFTER = 0.25, 0.8  # s after the onset: how long the click / the thump is looked for
NEAR, FAR = 8, 40               # ms: the surroundings a click is compared with, on either side
OVER = 1.5                      # a band standing at least this much (amplitude) above its surroundings holds a click
WIDE = 2                        # ... times this under 500 Hz
PERIODS = 3.0                   # of the lowest spacing of partials in a frame of the tone fit
LOOP_OVER = 3.0                 # OVER inside the loop: only what clearly ticks
LEAK = 0.3                      # of a tone's change of level within a frame, how much may be left in the rest


# ---------------------------------------------------------------- the tone
def partials(x, ls, le):
    """frequencies of the partials of the held sound, strongest first (at most MAX_PARTIALS)"""
    s = x[ls:le][:SR * 2]
    n = 1 << 18
    X = np.abs(np.fft.rfft(s * np.blackman(len(s)), n))
    f = np.fft.rfftfreq(n, 1 / SR)
    X[f < 45] = 0
    k = int(20.0 * n / SR)
    lv = 20 * np.log10(X + 1e-12)
    step = k
    med = np.array([np.median(lv[max(0, i - 4 * k):i + 4 * k]) for i in range(0, len(lv), step)])
    floor = np.interp(np.arange(len(lv)), np.arange(len(med)) * step, med)
    top = lv.max()
    pk = find_peaks(lv, height=top - 75, distance=max(1, int(18.0 * n / SR)))[0]
    pk = pk[lv[pk] > floor[pk] + 14]
    pk = pk[np.argsort(-lv[pk])][:MAX_PARTIALS]
    return f[pk], lv[pk]


class ToneFit:
    """the partials' own waveforms: each short frame fitted by least squares (weighted by its window), overlap-added.
    No partial gets louder than 3 dB over its loudest in the held sound: what is above that came from the click"""

    def __init__(self, held, freqs, period):
        W = self.W = int(max(PERIODS * period, 0.024 * SR)) // 2 * 2
        t = np.arange(W) - W / 2
        keep = []       # (of partials closer than a frame can tell apart the stronger one stands for both)
        for f in freqs:
            if all(abs(f - g) > 0.8 * SR / W for g in keep) and f < 0.45 * SR:
                keep.append(f)
        self.K = len(keep)
        self.w = np.hanning(W + 1)[:W]
        ph = 2 * np.pi * np.outer(t, keep) / SR
        self.A = np.concatenate([np.cos(ph), np.sin(ph)], 1)
        self.P = np.linalg.pinv(self.A * self.w[:, None], rcond=1e-3) * self.w[None]
        self.top = None
        if len(held) > 2 * W:
            at = np.linspace(0, len(held) - W, 300).astype(int)
            C = held[at[:, None] + np.arange(W)[None]] @ self.P.T
            self.top = 1.41 * np.percentile(np.hypot(C[:, :self.K], C[:, self.K:]), 98, axis=0)

    def __call__(self, x):
        W, K = self.W, self.K
        pad = np.r_[np.zeros(W), x, np.zeros(W)]
        y, g = np.zeros(len(pad)), np.zeros(len(pad))
        start = np.arange(W // 2, len(x) + W, HOP)
        C = np.lib.stride_tricks.sliding_window_view(pad, W)[start] @ self.P.T
        if self.top is not None:
            s = np.minimum(1.0, self.top / (np.hypot(C[:, :K], C[:, K:]) + 1e-12))
            C = C * np.concatenate([s, s], 1)
        w2 = self.w ** 2
        for i, row in zip(start, C @ self.A.T * w2[None]):
            y[i:i + W] += row
            g[i:i + W] += w2
        return (y / np.maximum(g, 1e-6))[W:-W]


# ---------------------------------------------------------------- the rest, in bands
def bands(r, edges):
    """r split at the edges (raised-cosine, a third of an octave wide): the bands add up to r"""
    n = next_fast_len(len(r) + 9600, True)
    X = rfft(r, n)
    lf = np.log2(np.maximum(np.fft.rfftfreq(n, 1 / SR), 1.0))
    prev = np.zeros(len(lf))
    out = []
    for e in list(edges) + [None]:
        c = np.ones(len(lf)) if e is None else 0.5 + 0.5 * np.cos(np.pi * np.clip((lf - np.log2(e)) * 3 + 0.5, 0, 1))
        out.append(irfft(X * (c - prev), n)[:len(r)])
        prev = c
    return out


def level(y, n):
    return np.sqrt(uniform_filter1d(y ** 2, max(1, int(n)), mode='constant') + 1e-14)


def sides(e, near, far):
    """the larger of the medians of e on both sides, near..far samples away (e every 48 samples)"""
    m = far - near + 1
    pad = np.r_[np.full(far, 1e-7), e, np.full(far, 1e-7)]
    M = np.median(np.lib.stride_tricks.sliding_window_view(pad, m), 1)
    n = len(e)
    return np.maximum(M[:n], M[far + near:far + near + n])


def smooth_gain(g, n, size):
    """gain per ms -> per sample: the lowest of the neighbours held, then smoothed"""
    k = max(1, int(size))
    g = uniform_filter1d(minimum_filter1d(g, 2 * k + 1, mode='nearest'), 2 * k + 1, mode='nearest')
    return np.interp(np.arange(n), np.arange(len(g)) * 48 + 24, g)


def band_edges(flow):
    """octaves below the lowest partial (under it only the room and the thump), then SPLITS; -> edges, how many below"""
    low = [SUB * flow]
    while low[0] > 140.0:
        low.insert(0, low[0] / 2)
    return low + [e for e in SPLITS if e > 1.1 * flow], len(low)


def time_scale(hi):
    """of a band up to 'hi' Hz: ms its level is taken over, and how far off its surroundings are looked for"""
    return (20 if hi <= 250 else 10 if hi <= 500 else 5 if hi <= 1000 else 2), (WIDE if hi <= 500 else 1)


def habits(rest, edges):
    """per band of the held sound: its level, and how far it stands above its surroundings on its own:
    a reed or a beating mixture flickers, and that is no click"""
    out = []
    for i, b in enumerate(rest):
        ms, wide = time_scale(edges[i] if i < len(edges) else SR / 2)
        e = level(b, ms * 48)[24::48]
        e = e[20:-20] if len(e) > 100 else e
        near = e / sides(e, NEAR * wide, FAR * wide)
        near = near[FAR * wide:-FAR * wide] if len(near) > 4 * FAR * wide else near
        out.append((float(np.median(e)), max(OVER, 1.25 * float(np.percentile(near, 97)))))
    return out


def clean_rest(r, tone, W, flow, w, w_low, habit, part):
    """the rest with what stands out of it turned down; w / w_low = 1 where it may change, above / below the
    lowest partial; part: 'down', 'up' or 'loop'"""
    edges, below = band_edges(flow)
    out = np.zeros(len(r))
    tones = bands(tone, edges)
    for i, b in enumerate(bands(r, edges)):
        hi = edges[i] if i < len(edges) else SR / 2
        ms, wide = time_scale(hi)
        floor, over = habit[i]
        e = level(b, ms * 48)[24::48]
        # what a tone rising or stopping within a frame leaves behind in the rest: no click
        et = level(tones[i], ms * 48)[24::48]
        k = 2 * (W // 96) + 1
        leak = (LEAK if part == 'down' else 0.0) * (maximum_filter1d(et, k) - minimum_filter1d(et, k))
        if part == 'loop':
            # a tick of the action or the room while the pipe was held: it would come back on every pass of the loop
            around = np.maximum(sides(e, NEAR * wide, FAR * wide), floor)
            g = np.where((e > max(over, LOOP_OVER) * around) & (i >= below), around / e, 1.0)
        elif i < below:
            g = np.minimum(1.0, (1.2 * floor + leak) / e)
        elif part == 'up':
            # after the key-up nothing speaks any more: no breath louder than while the pipe was held
            g = np.minimum(1.0, over * np.maximum(floor, leak) / e)
        else:
            around = np.maximum(sides(e, NEAR * wide, FAR * wide), np.maximum(floor, leak))
            g = np.where(e > over * around, around / e, 1.0)
        gs = smooth_gain(g, len(r), ms / 2)
        out += b * (1.0 + (w_low if i < below else w) * (gs - 1.0))
    return out


def windows(n, p, after):
    """the two stretches that may change, as a gain 0..1: to 'after' s past the onset, and from the loop's end on"""
    ls, le = p.get('loop_start'), p.get('loop_end')
    w = np.zeros(n)
    a = min(n, p['onset'] + int(after * SR), (ls - LOOP_GUARD) if ls is not None else n)
    b = max(0, (le + END_GUARD) if le is not None else p['release'] - int(0.15 * SR))
    if ls is None:
        a = min(a, b)
    ramp = 0.5 - 0.5 * np.cos(np.pi * (np.arange(FADE) + 0.5) / FADE)
    if a > FADE:
        w[:a] = 1
        w[a - FADE:a] = ramp[::-1]
    if n - b > FADE:
        w[b:] = 1
        w[b:b + FADE] = ramp
    return w


def declick(x, p, passes=2):
    """x: mono float64 at 48 kHz, p: its entry in rysum_samples.json -> the cleaned sound"""
    ls, le = p.get('loop_start') or p['attack_end'], p.get('loop_end') or p['release']
    f, lv = partials(x, ls, le)
    flow = float(f[lv > lv.max() - 40].min())
    f, lv = f[f > 0.95 * flow], lv[f > 0.95 * flow]
    # the spacing of the partials sets the frame: three periods of it
    fs = np.sort(f[lv > lv.max() - 50])
    gap = np.diff(np.r_[0.0, fs])
    gap = float(np.percentile(gap[gap > 25], 20)) if np.any(gap > 25) else flow
    period = SR / max(45.0, min(gap, flow))
    w, w_low = windows(len(x), p, CRACK_AFTER), windows(len(x), p, THUMP_AFTER)
    may = np.maximum(w, w_low) > 0
    edges, _n = band_edges(flow)
    held = x[ls:le]
    tone = ToneFit(held, f, period)
    mid = held[:SR * 2]
    habit = habits(bands(mid - tone(mid), edges), edges)
    y = x.copy()
    # the two ends of the pipe, each with some of the held sound
    for a, z in ((0, ls), (le, len(x))) if p.get('loop_start') else ((0, len(x)),):
        a0, z0 = max(0, a - 7200), min(len(x), z + 7200)
        s = x[a0:z0]
        for _ in range(passes):
            t = tone(s)
            s = t + clean_rest(s - t, t, tone.W, flow, w[a0:z0], w_low[a0:z0], habit, 'up' if a > 0 else 'down')
        y[a:z] = np.where(may[a:z], s[a - a0:z - a0], x[a:z])
    if p.get('loop_start'):
        a, z = max(0, ls - LOOP_GUARD), min(len(x), le + END_GUARD)
        a0, z0 = max(0, a - 7200), min(len(x), z + 7200)
        s, inside = x[a0:z0], np.zeros(z0 - a0)
        inside[a - a0:z - a0] = np.minimum(1.0, (np.minimum(np.arange(z - a), np.arange(z - a)[::-1]) + 0.5) / FADE)
        for _ in range(passes):
            t = tone(s)
            s = t + clean_rest(s - t, t, tone.W, flow, inside, inside, habit, 'loop')
        y[a:z] = s[a - a0:z - a0]
    return y, dict(low_hz=round(flow, 1), partials=len(f), frame_ms=round(1000 * tone.W / SR, 1))


# ---------------------------------------------------------------- measuring (knows nothing of the method)
OCTAVES = [(60, 125), (125, 250), (250, 500), (500, 1000), (1000, 2000), (2000, 4000), (4000, 8000), (8000, 16000)]


def a_weight(f):
    f2 = np.asarray(f, float) ** 2
    return 20 * np.log10(12194.0 ** 2 * f2 ** 2 / ((f2 + 20.6 ** 2) * np.sqrt((f2 + 107.7 ** 2) * (f2 + 737.9 ** 2))
                                                   * (f2 + 12194.0 ** 2)) + 1e-12) + 2.0


def octave(x, lo, hi):
    n = next_fast_len(len(x) + 9600, True)          # (longer, or the end would ring into the start)
    X = rfft(x, n)
    lf = np.log2(np.maximum(np.fft.rfftfreq(n, 1 / SR), 1.0))
    w = np.clip((lf - np.log2(lo)) * 4 + 0.5, 0, 1) * np.clip((np.log2(hi) - lf) * 4 + 0.5, 0, 1)
    return irfft(X * np.sin(w * np.pi / 2) ** 2, n)[:len(x)]


PARTS = ('key-down', 'key-up', 'loop')


def bumps(y, a, z):
    """energy (A-weighted, all octaves) of what stands 6 dB and more above BOTH sides between a and z (a pipe's own
    beating and flicker stays below that)"""
    a0, z0 = max(0, a - 4800), min(len(y), z + 4800)
    total = 0.0
    for lo, hi in OCTAVES:
        e = level(octave(y[a0:z0], lo, hi), 48 * (10 if hi <= 500 else 5 if hi <= 1000 else 3))[24::48]
        ref = sides(e, NEAR, FAR) ** 2
        ex = np.where(e ** 2 > 4 * ref, e ** 2 - ref, 0.0)[(a - a0) // 48:(z - a0) // 48]
        total += (ex.max() if len(ex) else 0.0) * 10 ** (float(a_weight(np.sqrt(lo * hi))) / 10)
    return total


def faults(y, p):
    """(key-down, key-up, loop): the loudest bump, dB(A) against the held tone. The key-up from where a release reads."""
    ls, le = p.get('loop_start') or p['attack_end'], p.get('loop_end') or p['release']
    s = y[ls:le]
    n = next_fast_len(len(s), True)
    X = np.abs(rfft(s * np.hanning(len(s)), n)) ** 2
    f = np.maximum(np.fft.rfftfreq(n, 1 / SR), 1.0)
    held = np.sum(X * 10 ** (a_weight(f) / 10)) / (len(s) * n) * 2 / 0.375 + 1e-20
    on = bumps(y, 0, min(p['onset'] + SR // 4, ls))
    up = bumps(y, max(le, p['release'] - 1920), max(le + 4800, len(y) - 2400))
    loop = bumps(y, ls, le) if p.get('loop_start') else 0.0
    return tuple(round(float(10 * np.log10(v / held + 1e-9)), 1) for v in (on, up, loop))


def cracks(y, p):
    """(key-down, key-up): the loudest 1 ms above 2 kHz that stands 8 dB out of the 41 ms around it (the old score's
    spike), dB against the held tone; -50 = none that loud"""
    from declick_pipes import FRAME, OVER_DB, SPLIT_HZ, spikes
    ls, le = p.get('loop_start') or p['attack_end'], p.get('loop_end') or p['release']
    sos = butter(4, SPLIT_HZ / (SR / 2), 'highpass', output='sos')
    n = int(FRAME * SR)
    over = spikes(y, SR, sos)
    h = sosfiltfilt(sos, y)[:len(over) * n].reshape(-1, n)
    e = np.where(over > OVER_DB, 10 * np.log10(np.mean(h ** 2, 1) / np.mean(y[ls:le] ** 2) + 1e-12), -120.0)
    return tuple(round(max(-50.0, float(v.max())) if len(v) else -50.0, 1) for v in (e[:ls // n], e[le // n + 1:]))


# ---------------------------------------------------------------- files
def read(path):
    y, sr = sf.read(path, dtype='float64', always_2d=True)
    if sr != SR:
        raise SystemExit(f'{path}: {sr} Hz, 48000 expected')
    return y.mean(1)


# ---------------------------------------------------------------- with a known truth
def made_pipe(x, p, rng):
    """a pipe without a click: its own held sound with a made attack (10-80 ms), a chiff of 40-150 ms and a made
    decay -> sound, metadata"""
    ls, le = p['loop_start'], p['loop_end']
    s = x[ls:le].copy()
    f = min(1440, len(s) // 3)
    r = np.linspace(0, 1, f)
    s[-f:] = s[-f:] * (1 - r) + x[ls - f:ls] * r
    t = np.tile(s, int(np.ceil(2.6 * SR / len(s))))[:int(2.6 * SR)]
    on, rel = 960, 960 + int(1.7 * SR)
    env = np.zeros(len(t))
    rise = int(rng.uniform(0.010, 0.080) * SR)
    env[on:on + rise] = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, rise))
    env[on + rise:] = 1
    env[rel:] = np.exp(-np.arange(len(t) - rel) / (rng.uniform(0.04, 0.2) * SR))
    y = t * env
    n = int(rng.uniform(0.04, 0.15) * SR)
    b = octave(rng.standard_normal(n + 9600), rng.uniform(300, 1200), rng.uniform(3000, 9000))[4800:4800 + n]
    k = np.arange(n) / n
    b *= np.minimum(1, k / 0.15) * (1 - k) ** 1.5
    y[on:on + n] += b / np.sqrt(np.mean(b ** 2)) * np.sqrt(np.mean(t ** 2)) * 10 ** (rng.uniform(-28, -12) / 20)
    y += rng.standard_normal(len(y)) * 1e-4
    return y, dict(onset=on, attack_end=on + rise, release=rel, loop_start=on + int(0.5 * SR), loop_end=rel - 3840)


def bench(lib, step):
    """clicks of the click recordings (at 0.5-2 times their level) on made pipes: how much of the click is left, against
    the truth; and what each method does to the pipe when there is no click"""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import declick_pipes as ar
    meta = json.load(open(lib / 'rysum_samples.json', encoding='utf-8'))
    pool = {k: [read(f) for f in sorted((lib / 'noise' / 'clicks').glob(k + '_*.wav'))] for k in ('down', 'up')}
    rng = np.random.default_rng(11)
    rows = []
    for st in meta['stops']:
        for q in st['pipes'][::step]:
            if not q.get('loop_start'):
                continue
            c, p = made_pipe(read(lib / q['file']), q, rng)
            click = np.zeros(len(c))
            for kind, at in (('down', p['onset'] + int(rng.uniform(0, 0.04) * SR)),
                             ('up', p['release'] + int(rng.uniform(-0.03, 0.02) * SR))):
                k = pool[kind][rng.integers(len(pool[kind]))] * 10 ** (rng.uniform(-6, 6) / 20)
                a = max(0, at - int(np.argmax(np.abs(k[:int(0.3 * SR)]))))
                k = k[:len(c) - a]
                click[a:a + len(k)] += k
            guard = windows(len(c), p, THUMP_AFTER) > 0
            click *= guard                              # (what lies in the loop no method may touch)
            err = lambda e, w: sum(np.sum(octave(e * w, lo, hi) ** 2) * 10 ** (float(a_weight(np.sqrt(lo * hi))) / 10)
                                   for lo, hi in OCTAVES)
            half = np.arange(len(c)) < p['loop_start']
            row = [st['id']]
            for method in (lambda v: ar.declick(v, SR, p['onset'], p['release'], p['loop_start'], p['loop_end'])[0],
                           lambda v: declick(v, p)[0]):
                y, y0 = method(c + click), method(c)
                row += [10 * np.log10(err(y - c, w) / err(click, w)) for w in (half, ~half)]
                row += [10 * np.log10(err(y0 - c, w) / err(c, w) + 1e-12) for w in (half, ~half)]
                row += [faults(y, p)[0] - faults(c, p)[0], faults(y, p)[1] - faults(c, p)[1]]
            rows.append(row)
    v = np.array([r[1:] for r in rows])
    print(len(rows), 'made pipes with recorded clicks (median; the worst tenth in brackets), all A-weighted')
    for j, name in ((0, 'error left against the click, key-down'), (1, '... key-up'), (2, 'change of a pipe without a click, key-down'),
                    (3, '... key-up'), (4, 'loudest bump over the true one, key-down'), (5, '... key-up')):
        print(f'  {name:45s}' + '   '.join(f'{n} {np.median(v[:, o + j]):6.1f} ({np.percentile(v[:, o + j], 90):6.1f}) dB'
                                          for n, o in (('AR repair', 0), ('layers', 6))))
    for st in meta['stops']:
        m = np.array([r[0] == st['id'] for r in rows])
        print(f"  {st['id']:13s} error left, key-down / key-up: AR {np.median(v[m, 0]):6.1f} /{np.median(v[m, 1]):6.1f}   "
              f"layers {np.median(v[m, 6]):6.1f} /{np.median(v[m, 7]):6.1f} dB")


# ---------------------------------------------------------------- a whole library
def base_sound(rec, ref, q):
    """the recorded pipe at the reference's gain and trim, with the reference's own samples from the loop's guard to
    the loop's end (it may have been repaired there): what the declicking starts from"""
    x = rec[len(rec) - len(ref):] if len(rec) >= len(ref) else None
    ls, le = q.get('loop_start') or q['attack_end'], q.get('loop_end') or q['release']
    if x is None:
        return None
    g = float(np.dot(x[ls:le], ref[ls:le]) / max(1e-20, np.dot(x[ls:le], x[ls:le])))
    x = x * g
    if np.sum((ref - x)[ls:le] ** 2) > 1e-3 * np.sum(ref[ls:le] ** 2):
        return None                                  # (another take, or loop: nothing to start from)
    a = max(0, ls - LOOP_GUARD)
    x[a:le + END_GUARD] = ref[a:le + END_GUARD]
    return x


def one_pipe(job):
    """one pipe of the library (in a process of its own): cleaned, compared, written -> its line of the report"""
    lib, ref, out, q, src, always = job
    old = read(ref / q['file'])
    row = dict(file=q['file'], taken='reference')
    x = base_sound(read(lib / src), old, q) if src and (lib / src).exists() else None
    if x is None:
        row['why'] = 'no matching recording'
    else:
        y, info = declick(x, q)
        fr, fo, fn = faults(x, q), faults(old, q), faults(y, q)
        co, cn = cracks(old, q), cracks(y, q)
        row.update(info, recorded=fr, reference=fo, layers=fn)
        ls, a, z = q.get('loop_start'), max(0, (q.get('loop_start') or q['release']) - LOOP_GUARD), q.get('loop_end') or q['release']
        parts = (slice(0, a), slice(z, None), slice(a, z))
        taken = ['layers'] * 3
        if not always:
            # each part of the pipe on its own: from the recording; where that leaves a louder bump than the reference
            # has, the layers on top of the reference; and where that is no better, the reference as it is.
            # (Bumps under -45 dB(A) are nothing to choose by)
            y2 = None
            worse = lambda f, c, i: max(f[i], -45.0) > max(fo[i], -45.0) + 0.5 or c[i] > co[i] + 0.5
            for i in (0, 1):
                if worse(fn, cn, i):
                    if y2 is None:
                        y2 = declick(old, q)[0]
                        f2, c2 = faults(y2, q), cracks(y2, q)
                    if not worse(f2, c2, i):
                        y[parts[i]], taken[i] = y2[parts[i]], 'both'
                    else:
                        # a loud knock hides the little crack in it: a crack uncovered is fine if the louder of the
                        # two is still 6 dB under what the reference has
                        left, how, z2 = min(((max(f[i], c[i]), h, z) for f, c, h, z in ((fn, cn, 'layers', y), (f2, c2, 'both', y2))),
                                            key=lambda t: t[0])
                        if left > max(fo[i], co[i]) - 6.0:
                            how, z2 = 'reference', old
                        y[parts[i]], taken[i] = z2[parts[i]], how
        if fn[2] > max(fo[2], -50.0) - 3.0 or not ls:
            y[parts[2]], taken[2] = (old if not always else x)[parts[2]], 'untouched'   # (no tick to speak of)
        row['taken'] = dict(zip(PARTS, taken))
        fn = row['new'] = faults(y, q)
        row['cracks'] = dict(reference=co, new=cracks(y, q))
        row['loop_changed'] = int(np.sum(np.abs(y - old)[a:z] > 0.5 / 32768))   # (samples)
        row['level_db'] = round(float(10 * np.log10(np.sum(y[a:z] ** 2) / np.sum(old[a:z] ** 2))), 3)
        if any(t in ('layers', 'both') for t in taken):
            sinfo = sf.info(ref / q['file'])
            peak = float(np.max(np.abs(y)))
            if peak >= 1.0:
                row['clipped'] = round(peak, 3)
            # (the reference's own 16-bit samples wherever nothing was changed: bit for bit)
            q16 = np.rint(np.clip(y, -1.0, 1.0 - 2.0 ** -15) * 32768).astype(np.int16)
            if sinfo.subtype != 'PCM_16' or sinfo.channels != 1:
                raise SystemExit(f"{q['file']}: {sinfo.subtype}, {sinfo.channels} channels: mono 16 bit expected")
            sf.write(out / q['file'], q16, SR, subtype='PCM_16')
    return row


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--lib', type=Path, required=True, help='the recorded library (clicks still in)')
    ap.add_argument('--ref', type=Path, help='a processed copy of it whose gains, trims, loops and metadata to keep; '
                                             'a pipe that would get worse stays as it is there')
    ap.add_argument('--out', type=Path, help='a new folder')
    ap.add_argument('--bench', type=int, metavar='N', help='no library: every Nth pipe with a known truth, against declick_pipes.py')
    ap.add_argument('--workers', type=int, default=4)
    args = ap.parse_args()
    if args.bench:
        return bench(args.lib.resolve(), args.bench)
    if args.out is None:
        ap.error('--out is needed')
    lib, ref, out = args.lib.resolve(), (args.ref or args.lib).resolve(), args.out.resolve()
    if out.exists() or lib in out.parents or ref in out.parents:
        raise SystemExit('--out must be a new folder outside the libraries')
    meta = json.load(open(ref / 'rysum_samples.json', encoding='utf-8'))
    recorded = {(s['id'], p['key']): p['file'] for s in json.load(
        open(lib / 'rysum_samples.json', encoding='utf-8'))['stops'] for p in s['pipes']}
    shutil.copytree(ref, out)
    jobs = [(lib, ref, out, q, recorded.get((st['id'], q['key'])), args.ref is None)
            for st in meta['stops'] for q in st['pipes']]
    with ProcessPoolExecutor(args.workers) as pool:
        rows = list(pool.map(one_pipe, jobs, chunksize=8))
    json.dump(rows, open(out / 'declick_layers.json', 'w', encoding='utf-8'), indent=1)
    done = [r for r in rows if 'new' in r]
    for r in rows:
        if 'why' in r or 'clipped' in r:
            print(f"  {r['file']}: {r.get('why') or 'clipped at %.3f' % r['clipped']}")
    for i, name in enumerate(PARTS):
        print(f'{name}:', ', '.join(f"{n} {t}" for t, n in Counter(r['taken'][name] for r in done).items()))
        for k in ('recorded', 'reference', 'new'):
            v = np.array([r[k][i] for r in done])
            print(f'{name:9s} {k:10s} loudest bump, dB(A) re the held tone: median {np.median(v):6.1f}, 90 % '
                  f'{np.percentile(v, 90):6.1f}, worst {v.max():6.1f}; louder than -30: {int((v > -30).sum())}')


if __name__ == '__main__':
    main()
