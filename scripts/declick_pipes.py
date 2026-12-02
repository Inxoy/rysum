"""Take the recorded key clicks out of the pipe samples (prototype).

The pipes were recorded close up, so each sample holds the key going down (20-50 ms into the attack)
and the key coming up (around the key-up), each a few milliseconds of broadband spike with a low thump.
The plugin plays its own clicks, so those in the samples are heard twice and do not follow the
Tastenklick / Loslassklick controls.

How (the classic declicker: Vaseghi & Rayner 1990, Janssen et al. 1986):
* Find: an autoregressive predictor (order 32, fitted on 43 ms blocks) predicts each sample from the ones
  before it. The pipe's tone and its chiff are predictable or steady noise; a click is a burst of
  prediction error far above the error around it (5 x the robust spread over 40 ms). Each burst, padded
  by 0.5 ms and joined across gaps under 1 ms, is a stretch to repair (at most 12 ms).
* Repair: the stretch is rebuilt over the full band from the sound on both sides: least-squares AR
  interpolation (order 64, fitted on 43 ms either side), driven by noise at the context's own
  prediction-error level, so wind and breath carry on through it instead of leaving a hole. Nothing is
  turned down or filtered; only the samples of a click are replaced.
* Only from the start to 250 ms after the onset and from 150 ms before the key-up to the end; never in
  the loop. Every other sample stays exactly as it was and every file keeps its length, so the
  positions in rysum_samples.json stay valid.

    python scripts/declick_pipes.py --out D:/somewhere            # a few pipes per stop, before/after
    python scripts/declick_pipes.py --out D:/somewhere --all      # every pipe (still into --out)

It never writes into the sample library. Requires numpy, scipy, soundfile.
"""
import argparse, json
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.linalg import solve_toeplitz
from scipy.ndimage import median_filter
from scipy.signal import butter, lfilter, sosfiltfilt

REPO_ROOT = Path(__file__).resolve().parents[1]
DOWN_AFTER = 0.25               # s after the onset: end of the key-down window
UP_BEFORE = 0.15                # s before the key-up: start of the key-up window
LOOP_GUARD = 2048               # samples kept away from the loop
DET_ORDER, DET_BLOCK = 32, 2048 # the detecting predictor
DET_K = 8.0                     # a click: prediction error over this many robust spreads
SPREAD_S = 0.040                # s, the spread around a sample
PAD_S, JOIN_S, MAX_GAP_S = 0.0005, 0.001, 0.012
REP_ORDER, REP_CONTEXT = 64, 2048
PASSES = 2
# measuring only: a 1 ms frame of the band above 2 kHz this far above the 41 ms around it is a click
SPLIT_HZ, FRAME, CONTEXT, OVER_DB, FLOOR_DB = 2000.0, 0.001, 0.041, 8.0, 60.0


def windows(n, sr, onset, release, loop_start=None, loop_end=None):
    """1 where the repair may act (key-down and key-up windows), 0 elsewhere and always in the loop"""
    w = np.zeros(n)
    a0, a1 = 0, min(n, onset + int(DOWN_AFTER * sr))
    b0, b1 = max(0, release - int(UP_BEFORE * sr)), n
    if loop_start is not None:
        a1 = min(a1, loop_start - LOOP_GUARD)
    if loop_end is not None:
        b0 = max(b0, loop_end + LOOP_GUARD)
    if a1 > a0:
        w[a0:a1] = 1.0
    if b1 > b0:
        w[b0:b1] = 1.0
    return w


def autocorr(x, order):
    x = x * np.hanning(len(x))
    return np.correlate(x, x, 'full')[len(x) - 1:len(x) + order] / len(x)


def ar_from_r(r, order):
    """AR coefficients a (a[0] = 1, minimum phase: autocorrelation method) and the prediction-error variance"""
    r = r.copy()
    r[0] *= 1.0 + 1e-5
    c = solve_toeplitz(r[:order], -r[1:order + 1])
    return np.r_[1.0, c], max(1e-20, float(r[0] + np.dot(c, r[1:order + 1])))


def ar_fit(x, order):
    return ar_from_r(autocorr(x, order), order)


def residual(y):
    """prediction error of each sample (blockwise AR, blocks overlapped by half)"""
    n = len(y)
    e, wsum = np.zeros(n), np.zeros(n)
    win = np.hanning(DET_BLOCK)
    for b in range(0, n - DET_BLOCK + 1, DET_BLOCK // 2):
        seg = y[b:b + DET_BLOCK]
        a, _ = ar_fit(seg, DET_ORDER)
        er = lfilter(a, [1.0], seg)
        er[:DET_ORDER] = 0.0
        e[b:b + DET_BLOCK] += win * er
        wsum[b:b + DET_BLOCK] += win
    return e / np.maximum(wsum, 1e-3)


def find_clicks(y, sr, w):
    """stretches [g0, g1) to repair, inside the windows"""
    e = np.abs(residual(y))
    spread = 1.4826 * median_filter(e, size=int(SPREAD_S * sr) | 1, mode='nearest') + 1e-12
    hit = e > DET_K * spread
    # ... or the band above 2 kHz jumps out of the 41 ms around it (a click under a loud low pipe)
    F = int(FRAME * sr)
    over = spikes(y, sr, butter(4, SPLIT_HZ / (sr / 2), 'highpass', output='sos'))
    hf = np.repeat(over > OVER_DB, F)
    hit[:len(hf)] |= hf
    idx = np.where(hit & (w > 0.5))[0]
    if len(idx) == 0:
        return []
    pad, join, mx = int(PAD_S * sr), int(JOIN_S * sr), int(MAX_GAP_S * sr)
    runs, g0, g1 = [], idx[0], idx[0] + 1
    for i in idx[1:]:
        if i - g1 <= join:
            g1 = i + 1
        else:
            runs.append((g0, g1))
            g0, g1 = i, i + 1
    runs.append((g0, g1))
    out = []
    for g0, g1 in runs:
        g0, g1 = max(0, g0 - pad), min(len(y), g1 + pad)
        if w[g0] <= 0.5 or w[g1 - 1] <= 0.5 or g1 - g0 > 4 * mx:
            continue
        for a in range(g0, g1, mx):          # a longer one in pieces, each rebuilt from the one before
            out.append((a, min(g1, a + mx)))
    return out


def repair(x, g0, g1, rng):
    """rebuild x[g0:g1] from both sides: least-squares AR interpolation driven by noise of the context's level"""
    n, p = len(x), REP_ORDER
    ctx = [c for c in (x[max(0, g0 - REP_CONTEXT):g0], x[g1:min(n, g1 + REP_CONTEXT)]) if len(c) > 4 * p]
    if not ctx:
        return False
    # one predictor for both sides (their autocorrelations summed: still minimum phase, so stable)
    a, var = ar_from_r(sum(autocorr(c, p) for c in ctx) / len(ctx), p)
    s0, s1 = max(0, g0 - p), min(n, g1 + p)
    seg = x[s0:s1].copy()
    L = len(seg)
    rows = L - p
    if rows <= 0:
        return False
    A = np.zeros((rows, L))
    r = np.arange(rows)
    for k in range(p + 1):
        A[r, r + p - k] = a[k]
    unk = np.zeros(L, bool)
    unk[g0 - s0:g1 - s0] = True
    target = rng.normal(0.0, np.sqrt(var), rows) - A[:, ~unk] @ seg[~unk]
    Au = A[:, unk]
    xu = np.linalg.solve(Au.T @ Au + 1e-9 * np.eye(Au.shape[1]), Au.T @ target)
    # a rebuild louder than the sound around it is wrong: keep the original there
    around = max(float(np.sqrt(np.mean(c ** 2))) for c in ctx)
    if not np.all(np.isfinite(xu)) or float(np.sqrt(np.mean(xu ** 2))) > 1.5 * around:
        return False
    # ... or brighter than it (a rebuild must not make a click of its own); brightness = the change from
    # sample to sample, measured across the seams too
    near = 256
    edge = np.r_[x[max(0, g0 - 4):g0], xu, x[g1:g1 + 4]]
    bright = lambda v: float(np.sqrt(np.mean(np.diff(v) ** 2)))
    ctx_b = max(bright(x[max(0, g0 - near):g0]) if g0 > 8 else 0.0, bright(x[g1:g1 + near]) if g1 + 8 < n else 0.0)
    if bright(edge) > 1.6 * ctx_b:
        return False
    x[g0:g1] = xu
    return True


def declick(y, sr, onset, release, loop_start=None, loop_end=None, seed=1):
    """y: mono float64. Returns (cleaned, window, stretches); only the samples of clicks are replaced."""
    w = windows(len(y), sr, onset, release, loop_start, loop_end)
    x = y.copy()
    rng = np.random.default_rng(seed)
    done = []
    for _ in range(PASSES):
        for g in find_clicks(x, sr, w):
            if repair(x, *g, rng):
                done.append(g)
    return x, w, done


def spikes(y, sr, sos):
    """(measuring) per 1 ms frame: how far the band above 2 kHz sticks out of its surroundings"""
    h = sosfiltfilt(sos, y)
    F = int(FRAME * sr)
    m = len(h) // F
    e = 10 * np.log10(np.mean(h[:m * F].reshape(m, F) ** 2, 1) + 1e-20)
    over = e - median_filter(e, size=int(CONTEXT / FRAME) | 1, mode='nearest')
    over[e < np.percentile(e, 99) - FLOOR_DB] = 0.0
    return over


def db(x):
    return 10 * np.log10(np.sum(x ** 2) + 1e-20)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--lib', default=str(REPO_ROOT / 'rysum-samples'))
    ap.add_argument('--out', required=True, help='output folder (never the library)')
    ap.add_argument('--all', action='store_true', help='every pipe, not a few per stop')
    args = ap.parse_args()
    lib, out = Path(args.lib).resolve(), Path(args.out).resolve()
    if out == lib or lib in out.parents:
        raise SystemExit('--out must be outside the sample library')
    meta = json.load(open(lib / 'rysum_samples.json', encoding='utf-8'))
    out.mkdir(parents=True, exist_ok=True)
    rows, ab = [], []
    for st in meta['stops']:
        pipes = [p for p in st['pipes'] if (lib / p['file']).exists()]
        pick = pipes if args.all else [pipes[i] for i in sorted({0, len(pipes) // 3, 2 * len(pipes) // 3, len(pipes) - 1})]
        (out / st['id']).mkdir(exist_ok=True)
        for p in pick:
            y, sr = sf.read(lib / p['file'], dtype='float64')
            if y.ndim > 1:
                y = y.mean(1)
            clean, w, gaps = declick(y, sr, p['onset'], p['release'], p.get('loop_start'), p.get('loop_end'))
            stem = Path(p['file']).stem
            sf.write(out / st['id'] / f'{stem}_before.wav', y, sr, subtype='PCM_16')
            sf.write(out / st['id'] / f'{stem}_after.wav', clean, sr, subtype='PCM_16')
            sf.write(out / st['id'] / f'{stem}_removed.wav', y - clean, sr, subtype='PCM_16')
            on, rel = p['onset'], p['release']
            ls, le = p.get('loop_start'), p.get('loop_end')
            sos = butter(4, SPLIT_HZ / (sr / 2), 'highpass', output='sos')
            wf = w[::int(FRAME * sr)] > 0.5

            def count(x):
                o = spikes(x, sr, sos)
                m = wf[:len(o)]
                return int(np.sum((o[:len(m)] > OVER_DB) & m)), float(np.max(np.where(m, o[:len(m)], 0)))
            c0, m0 = count(y)
            c1, m1 = count(clean)
            att = slice(on, on + int(0.12 * sr))
            rows.append(dict(stop=st['id'], pipe=p['name'], file=stem,
                             repaired=len(gaps), repaired_ms=round(sum(b - a for a, b in gaps) / sr * 1000, 1),
                             clicks_before=c0, clicks_after=c1, worst_before_db=round(m0, 1), worst_after_db=round(m1, 1),
                             attack_change_db=round(db(clean[att]) - db(y[att]), 2),
                             loop_unchanged=ls is None or bool(np.array_equal(clean[ls:le], y[ls:le])),
                             length_same=len(clean) == len(y)))
            # A/B: attack before, after; release before, after
            s1, s2, s3 = (np.zeros(int(t * sr)) for t in (0.35, 0.7, 1.2))
            a_ = slice(0, min(len(y), on + int(0.6 * sr)))
            r_ = slice(max(0, rel - int(0.3 * sr)), len(y))
            ab += [y[a_], s1, clean[a_], s2, y[r_], s1, clean[r_], s3]
        print(f"{st['id']}: {len(pick)} pipes")
    sf.write(out / 'AB_all_stops.wav', np.concatenate(ab), sr, subtype='PCM_16')
    json.dump(rows, open(out / 'declick_report.json', 'w', encoding='utf-8'), indent=1)
    for r in rows:
        print(f"  {r['stop']:13s} {r['pipe']:5s} {r['repaired']:3d} stretches ({r['repaired_ms']:5.1f} ms) rebuilt; "
              f"click frames {r['clicks_before']:3d} -> {r['clicks_after']:3d}, worst {r['worst_before_db']:5.1f} -> "
              f"{r['worst_after_db']:5.1f} dB; attack {r['attack_change_db']:+.2f} dB; loop unchanged {r['loop_unchanged']}, "
              f"length same {r['length_same']}")


if __name__ == '__main__':
    main()
