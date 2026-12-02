"""Take the recorded key clicks out of the pipe samples (prototype).

The pipes were recorded close up, so each sample holds the key going down (in the 20 ms preroll and
the first moments of the attack) and the key coming up (in the release tail). The plugin plays its own
clicks, so those in the samples are heard twice and do not follow the Tastenklick / Loslassklick
controls.

How: a harmonic / percussive split by median filtering of the spectrogram (Fitzgerald 2010). A click is
short in time and wide in frequency, so it stands out against the median across frequency; the pipe's
partials and its chiff last longer and stand out against the median across time. Only what is clearly
percussive (margin 2) is taken out, and only in two windows: from the start to 120 ms after the onset,
and from 30 ms before the key-up to the end. Outside those windows (the loop above all) every sample
stays exactly as it was, and every file keeps its length, so the positions in rysum_samples.json stay
valid.

    python scripts/declick_pipes.py --out D:/somewhere            # a few pipes per stop, before/after
    python scripts/declick_pipes.py --out D:/somewhere --all      # every pipe (still into --out)

It never writes into the sample library. Requires numpy, scipy, soundfile.
"""
import argparse, json, os
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.ndimage import median_filter
from scipy.signal import butter, sosfiltfilt

REPO_ROOT = Path(__file__).resolve().parents[1]
SPLIT_HZ = 2000.0               # the clicks live above this; the pipe's body below stays untouched
FRAME = 0.001                   # s, envelope frames
CONTEXT = 0.041                 # s, the median around a frame: what is 'normal' there (chiff lasts longer)
OVER_DB = 8.0                   # a frame this far above its surroundings is a click
KEEP_DB = 2.0                   # ... and is brought down to this far above them
DOWN_AFTER = 0.20               # s after the onset: end of the key-down window
UP_BEFORE = 0.10                # s before the key-up: start of the key-up window
RAMP = 0.010                    # s, the windows fade in / out
LOOP_GUARD = 2048               # samples kept away from the loop


def windows(n, sr, onset, release, loop_start=None, loop_end=None):
    """0..1 per sample: where the repair may act (key-down and key-up windows, never the loop)"""
    w = np.zeros(n)
    a0, a1 = 0, min(n, onset + int(DOWN_AFTER * sr))
    b0, b1 = max(0, release - int(UP_BEFORE * sr)), n
    if loop_start is not None:
        a1 = min(a1, loop_start - LOOP_GUARD)
    if loop_end is not None:
        b0 = max(b0, loop_end + LOOP_GUARD)
    r = int(RAMP * sr)
    ramp = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, r))
    if a1 - a0 > 2 * r:
        w[a0:a1] = 1.0
        w[a1 - r:a1] = ramp[::-1]
    if b1 - b0 > 2 * r:
        w[b0:b1] = 1.0
        w[b0:b0 + r] = ramp
    return w


def hf_frames(h, sr):
    F = int(FRAME * sr)
    m = len(h) // F
    e = 10 * np.log10(np.mean(h[:m * F].reshape(m, F) ** 2, 1) + 1e-20)
    return e, F


FLOOR_DB = 60.0                 # frames this far under the pipe's loudest high band are left alone (the faded end)
PASSES = 3                      # a wide click lifts its own surroundings: repeat


def spikes(y, sr, sos):
    """frames (1 ms) whose high band sticks out of their surroundings (0 where it is near silence)"""
    h = sosfiltfilt(sos, y)
    e, F = hf_frames(h, sr)
    med = median_filter(e, size=int(CONTEXT / FRAME) | 1, mode='nearest')
    over = e - med
    over[e < np.percentile(e, 99) - FLOOR_DB] = 0.0
    return over, h, F


def declick(y, sr, onset, release, loop_start=None, loop_end=None, f0=None):
    """y: mono float64. Returns (cleaned, removed, window), each len(y) samples. The high band (> 2 kHz) is
    turned down only in the frames where it jumps out of its surroundings by more than OVER_DB."""
    n = len(y)
    w = windows(n, sr, onset, release, loop_start, loop_end)
    x = y.copy()
    for _ in range(PASSES):
        x = x - one_pass(x, sr, w)
    return x, y - x, w


def one_pass(y, sr, w):
    n = len(y)
    sos = butter(4, SPLIT_HZ / (sr / 2), 'highpass', output='sos')
    over, h, F = spikes(y, sr, sos)
    cut_db = np.where(over > OVER_DB, -(over - KEEP_DB), 0.0)           # per frame, <= 0
    # widen each click by a frame on both sides, then smooth (no zipper)
    cut_db = np.minimum(cut_db, np.minimum(np.r_[cut_db[1:], 0], np.r_[0, cut_db[:-1]]))
    g = 10 ** (np.repeat(cut_db, F) / 20)
    g = np.r_[g, np.ones(n - len(g))]
    k = np.hanning(2 * F + 1)
    g = np.convolve(g, k / k.sum(), mode='same')
    return w * (1.0 - g) * h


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
            clean, removed, w = declick(y, sr, p['onset'], p['release'], p.get('loop_start'), p.get('loop_end'),
                                        p.get('measured_hz') or p.get('nominal_hz'))
            stem = Path(p['file']).stem
            sf.write(out / st['id'] / f'{stem}_before.wav', y, sr, subtype='PCM_16')
            sf.write(out / st['id'] / f'{stem}_after.wav', clean, sr, subtype='PCM_16')
            sf.write(out / st['id'] / f'{stem}_removed.wav', removed, sr, subtype='PCM_16')
            # numbers: what came out of each window (vs what was in it), and the loop unchanged
            on, rel = p['onset'], p['release']
            dwin = slice(0, min(len(y), on + int(DOWN_AFTER * sr)))
            uwin = slice(max(0, rel - int(UP_BEFORE * sr)), len(y))
            ls, le = p.get('loop_start'), p.get('loop_end')
            loop_same = ls is None or bool(np.array_equal(clean[ls:le], y[ls:le]))
            sos = butter(4, SPLIT_HZ / (sr / 2), 'highpass', output='sos')
            wf = w[::int(FRAME * sr)] > 0.5
            def count(x):
                o, _, _ = spikes(x, sr, sos)
                o = o[:len(wf)]
                return int(np.sum((o > OVER_DB) & wf[:len(o)])), float(np.max(np.where(wf[:len(o)], o, 0)))
            c0, m0 = count(y)
            c1, m1 = count(clean)
            rows.append(dict(stop=st['id'], pipe=p['name'], file=stem, clicks_before=c0, clicks_after=c1,
                             worst_before_db=round(m0, 1), worst_after_db=round(m1, 1),
                             chiff_change_db=round(db(sosfiltfilt(sos, clean)[on:on + int(0.12 * sr)]) -
                                                   db(sosfiltfilt(sos, y)[on:on + int(0.12 * sr)]), 2),
                             down_removed_db=round(db(removed[dwin]) - db(y[dwin]), 1),
                             up_removed_db=round(db(removed[uwin]) - db(y[uwin]), 1),
                             attack_change_db=round(db(clean[on:on + int(0.12 * sr)]) - db(y[on:on + int(0.12 * sr)]), 2),
                             loop_unchanged=loop_same, length_same=len(clean) == len(y)))
            # A/B: attack before, after; release before, after (each with a little silence)
            gap = np.zeros(int(0.35 * sr))
            att = slice(0, min(len(y), on + int(0.6 * sr)))
            rl = slice(max(0, rel - int(0.3 * sr)), len(y))
            ab += [y[att], gap, clean[att], gap * 2, y[rl], gap, clean[rl], gap * 3]
        print(f"{st['id']}: {len(pick)} pipes")
    sf.write(out / 'AB_all_stops.wav', np.concatenate(ab), sr, subtype='PCM_16')
    json.dump(rows, open(out / 'declick_report.json', 'w', encoding='utf-8'), indent=1)
    for r in rows:
        print(f"  {r['stop']:13s} {r['pipe']:6s} click frames {r['clicks_before']:3d} -> {r['clicks_after']:3d}, worst {r['worst_before_db']:5.1f} -> {r['worst_after_db']:5.1f} dB over its surroundings; key-down window: {r['down_removed_db']:6.1f} dB removed, "
              f"key-up window: {r['up_removed_db']:6.1f} dB, attack {r['attack_change_db']:+.2f} dB, high band of the attack (chiff) {r['chiff_change_db']:+.2f} dB, "
              f"loop unchanged {r['loop_unchanged']}, length same {r['length_same']}")


if __name__ == '__main__':
    main()
