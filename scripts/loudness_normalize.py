"""Loudness normalisation of a Rysum sample library: every pipe of a stop equally loud.

Every pipe's sustain (its loop) is measured with Zwicker's loudness for stationary sounds
(ISO 532-1, in sone, through MOSQITO), and the pipe gets the gain that brings it to the median
loudness of its stop. The stops keep their own overall loudness, so the balance between them (and
the plug-in's default stop volumes) stays as it was; only the differences from key to key go.
Loudness grows non-linearly with level, so the gain is found by bisection, not by a ratio.

The level at which the ear judges matters (the equal-loudness contours flatten as the level rises):
--spl sets the sound pressure of a full-scale sine (default 100 dB SPL, so a pipe at -20 dBFS RMS
is heard at 80 dB SPL, about a church organ at the listener).

The source library is never changed: the result is a copy in a new folder, with every pipe file
rewritten in its own format, level_db updated and the measurement stored in rysum_samples.json
(loudness_sone, loudness_gain_db per pipe; loudness_normalisation at the top). If a pipe would
clip, the whole stop's target is lowered so that every pipe still fits.

    .venv/Scripts/python scripts/loudness_normalize.py --lib samples_declicked --out samples_declicked_loudnorm
    .venv/Scripts/python scripts/loudness_normalize.py --lib samples_declicked_loudnorm --check
"""
import argparse, json, shutil, sys, types
from pathlib import Path

import numpy as np
import soundfile as sf

# MOSQITO's package imports matplotlib for plots that the loudness does not use
if 'matplotlib' not in sys.modules:
    try:
        import matplotlib  # noqa: F401
    except ImportError:
        _m = types.ModuleType('matplotlib')
        _m.pyplot = types.ModuleType('matplotlib.pyplot')
        sys.modules['matplotlib'] = _m
        sys.modules['matplotlib.pyplot'] = _m.pyplot
from mosqito.sq_metrics import loudness_zwst  # noqa: E402

P_REF = 2e-5
MAX_SECONDS = 2.0      # of the loop measured (stationary: enough for any pipe)
PEAK_LIMIT = 0.98      # of full scale


def sustain(x, pipe, sr):
    def at(k, d):
        v = pipe.get(k)
        return int(v) if v is not None else d
    a, b = at('loop_start', 0), at('loop_end', 0)
    if b - a < sr // 4:                      # no usable loop: between attack and release
        a, b = at('attack_end', 0), at('release', len(x))
    seg = x[a:b]
    n = int(MAX_SECONDS * sr)
    if len(seg) > n:
        m = (len(seg) - n) // 2
        seg = seg[m:m + n]
    return seg


def sone(seg, sr, gain_db, spl):
    pa = seg * (10 ** ((gain_db + spl) / 20) * P_REF * np.sqrt(2))   # full-scale sine at spl dB
    return float(loudness_zwst(pa, sr, field_type='free')[0])


def gain_for(seg, sr, target, spl, lo=-30.0, hi=30.0):
    """the gain in dB that makes the segment target sone (loudness rises with gain)"""
    for _ in range(40):
        mid = 0.5 * (lo + hi)
        if sone(seg, sr, mid, spl) < target:
            lo = mid
        else:
            hi = mid
        if hi - lo < 0.005:
            break
    return 0.5 * (lo + hi)


def measure(lib, meta, spl):
    sr = int(meta['sample_rate'])
    out = {}
    for st in meta['stops']:
        rows = []
        for p in st['pipes']:
            x, fs = sf.read(lib / p['file'], dtype='float64', always_2d=True)
            x = x.mean(axis=1)
            seg = sustain(x, p, fs)
            rows.append(dict(pipe=p, x=x, seg=seg, fs=fs, sone=sone(seg, fs, 0.0, spl),
                             peak=float(np.max(np.abs(x)) + 1e-12)))
        out[st['id']] = rows
    return out


def spread(vals):
    v = np.log2(np.asarray(vals))           # loudness ratio in "doublings" (1 = twice as loud)
    return float(np.percentile(v, 90) - np.percentile(v, 10)), float(v.max() - v.min())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--lib', required=True, help='the sample library (folder with rysum_samples.json)')
    ap.add_argument('--out', help='a new folder for the normalised copy')
    ap.add_argument('--spl', type=float, default=100.0, help='dB SPL of a full-scale sine (default 100)')
    ap.add_argument('--check', action='store_true', help='only measure and report')
    a = ap.parse_args()

    lib = Path(a.lib).resolve()
    meta = json.loads((lib / 'rysum_samples.json').read_text(encoding='utf-8'))
    data = measure(lib, meta, a.spl)

    print(f'loudness of the sustain, ISO 532-1 (full scale = {a.spl:.0f} dB SPL)')
    print(f'{"stop":14s} {"median":>8s} {"min":>7s} {"max":>7s}  {"10-90 %":>9s} {"range":>7s} (in doublings of loudness)')
    for sid, rows in data.items():
        s = [r['sone'] for r in rows]
        p, r = spread(s)
        print(f'{sid:14s} {np.median(s):7.2f}s {min(s):6.2f}s {max(s):6.2f}s  {p:9.2f} {r:7.2f}')
    if a.check:
        return
    if not a.out:
        sys.exit('--out is needed (or --check)')
    out = Path(a.out).resolve()
    if out == lib or lib in out.parents or out.exists():
        sys.exit('--out must be a new folder outside the sample library')

    shutil.copytree(lib, out)
    report = {}
    for st in meta['stops']:
        rows = data[st['id']]
        target = float(np.median([r['sone'] for r in rows]))
        for _ in range(8):                   # lower the stop's target until no pipe clips
            gains = [gain_for(r['seg'], r['fs'], target, a.spl) for r in rows]
            over = max(20 * np.log10(r['peak']) + g for r, g in zip(rows, gains)) - 20 * np.log10(PEAK_LIMIT)
            if over <= 0:
                break
            target *= 2 ** (-(over + 0.1) / 10)   # about twice as loud per 10 dB
        report[st['id']] = dict(target_sone=round(target, 3), gains_db=[round(g, 2) for g in gains])
        for r, g in zip(rows, gains):
            p = r['pipe']
            info = sf.info(lib / p['file'])
            y, fs = sf.read(lib / p['file'], dtype='float64', always_2d=True)
            y = np.clip(y * 10 ** (g / 20), -1.0, 1.0)
            sf.write(out / p['file'], y if info.channels > 1 else y[:, 0], fs, subtype=info.subtype)
            p['level_db'] = round(float(p['level_db']) + g, 2)
            p['loudness_sone'] = round(target, 3)
            p['loudness_gain_db'] = round(g, 2)
        print(f'{st["id"]:14s} target {target:6.2f} sone   gains {min(gains):+6.1f} .. {max(gains):+6.1f} dB')
    meta['loudness_normalisation'] = dict(method='ISO 532-1 (Zwicker, stationary) on the loop, MOSQITO',
                                          scope='per stop, to the median of the stop', spl_full_scale=a.spl,
                                          source=str(lib.name))
    (out / 'rysum_samples.json').write_text(json.dumps(meta, indent=1, ensure_ascii=False), encoding='utf-8')
    (out / 'loudness_report.json').write_text(json.dumps(report, indent=1), encoding='utf-8')
    print('written', out)


if __name__ == '__main__':
    main()
