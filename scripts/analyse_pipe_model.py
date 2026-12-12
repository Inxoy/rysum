#!/usr/bin/env python3
"""Hybrid analysis of Rysum's pipe samples: tone (partials) vs residual (air, chiff, puff).

Phase 2 of docs/in-progress/PHYSICAL_MODELLING_SKETCH.md. Per pipe:

1. Partial tracking: an STFT (Hann, at least four periods long, hop = window / 8); for every
   frame and every partial k (k * f0 below 16 kHz) the peak near k * f0, its frequency by parabolic
   interpolation, and its complex amplitude by a least-squares fit of the window's own spectrum.
2. The residual: those fitted sinusoids are subtracted in the STFT (exact for a steady partial
   within a frame) and the rest is turned back into sound. Tone + residual = the sample.
3. A description of the residual, not the residual itself: the attack as 24 Bark bands x 10 ms
   frames, its resonances near the partials, the steady breath spectrum and how strongly it
   pulses at f0, and the release puff.
4. A check: the sample's band spectrum against the tone plus noise shaped by the description,
   and flags for pipes whose analysis looks wrong.

Writes (or updates) rysum_model.json next to rysum_samples.json; with --wav, the tone and the
residual of every pipe for listening. Requires Python 3, NumPy, SciPy and SoundFile.

    python scripts/analyse_pipe_model.py --samples <library> --stop gedackt --wav <dir>
"""
import argparse
import json
import math
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.signal import hilbert, butter, sosfiltfilt

VERSION = "0.1.0"
# Zwicker's critical bands: 24 bands up to 15.5 kHz
BARK_EDGES = [0, 100, 200, 300, 400, 510, 630, 770, 920, 1080, 1270, 1480, 1720, 2000, 2320,
              2700, 3150, 3700, 4400, 5300, 6400, 7700, 9500, 12000, 15500]
MAX_PARTIAL_HZ = 16000.0
EPS = 1e-12


def db(x):
    return 10.0 * np.log10(np.maximum(x, EPS))


# ----------------------------------------------------------------------------- the STFT
def hann_kernel(nu, n):
    """The spectrum of an n-point periodic Hann window at an offset of nu bins (complex)."""
    nu = np.asarray(nu, dtype=float)

    def dirichlet(v):
        s = np.sin(np.pi * v / n)
        out = np.where(np.abs(s) < 1e-12, float(n), np.sin(np.pi * v) / np.where(np.abs(s) < 1e-12, 1.0, s))
        return out * np.exp(-1j * np.pi * v * (n - 1) / n)

    return 0.5 * dirichlet(nu) - 0.25 * dirichlet(nu - 1) - 0.25 * dirichlet(nu + 1)


def stft(x, n, hop):
    w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)
    pad = np.concatenate([np.zeros(n), x, np.zeros(n)])
    starts = np.arange(0, len(pad) - n, hop)
    frames = np.stack([pad[s:s + n] * w for s in starts])
    return np.fft.rfft(frames, axis=1), starts - n, w


def istft(spec, starts, w, length, hop):
    n = len(w)
    frames = np.fft.irfft(spec, n=n, axis=1)
    out = np.zeros(length + 2 * n)
    norm = np.zeros(length + 2 * n)
    for f, s in zip(frames, starts):
        out[s + n:s + 2 * n] += f * w
        norm[s + n:s + 2 * n] += w * w
    return (out / np.maximum(norm, 1e-6))[n:n + length]


# ----------------------------------------------------------------------------- partials
def track_partials(x, sr, f0, periods=4.0, min_n=2048):
    """Per frame and partial: amplitude, frequency; and the spectrum with the partials removed."""
    n = 1 << int(math.ceil(math.log2(max(min_n, periods * sr / f0))))
    hop = n // 8
    spec, starts, w = stft(x, n, hop)
    mag = np.abs(spec)
    nk = int(min(MAX_PARTIAL_HZ, 0.45 * sr) // f0)
    amp = np.zeros((len(starts), nk))
    freq = np.full((len(starts), nk), np.nan)
    resid = spec.copy()
    bin_hz = sr / n
    half = max(1, int(round(0.35 * f0 / bin_hz)))
    span = 4
    for t in range(len(starts)):
        floor = np.median(mag[t]) + EPS
        for k in range(1, nk + 1):
            centre = int(round(k * f0 / bin_hz))
            lo, hi = max(1, centre - half), min(len(mag[t]) - 2, centre + half)
            if hi <= lo:
                continue
            p = lo + int(np.argmax(mag[t, lo:hi + 1]))
            if mag[t, p] < 4.0 * floor:
                continue  # nothing standing out: the partial is absent here
            a, b, c = np.log(mag[t, p - 1] + EPS), np.log(mag[t, p] + EPS), np.log(mag[t, p + 1] + EPS)
            d = 0.5 * (a - c) / (a - 2 * b + c) if (a - 2 * b + c) != 0 else 0.0
            d = float(np.clip(d, -0.5, 0.5))
            pos = p + d
            m = np.arange(max(1, p - span), min(len(mag[t]) - 1, p + span + 1))
            kern = hann_kernel(m - pos, n)
            coef = np.vdot(kern, resid[t, m]) / np.vdot(kern, kern).real
            resid[t, m] -= coef * kern
            amp[t, k - 1] = 2.0 * abs(coef)
            freq[t, k - 1] = pos * bin_hz
    centres = (starts + n / 2) / sr
    return dict(n=n, hop=hop, starts=starts, window=w, amp=amp, freq=freq, spec=spec,
                resid=resid, centres=centres)


# ----------------------------------------------------------------------------- residual description
def band_levels(x, sr, frame=480):
    """24 Bark band energies per 10 ms frame (mean square per band)."""
    n = 1024
    w = np.hanning(n)
    edges = np.array(BARK_EDGES, dtype=float)
    fr = np.fft.rfftfreq(n, 1.0 / sr)
    idx = [np.where((fr >= edges[i]) & (fr < edges[i + 1]))[0] for i in range(24)]
    out = []
    norm = np.sum(w * w) * n / 2.0
    for s in range(0, max(1, len(x) - n), frame):
        p = np.abs(np.fft.rfft(x[s:s + n] * w)) ** 2 / norm
        out.append([p[i].sum() if len(i) else 0.0 for i in idx])
    return np.array(out)


def resonances(r, sr, f0, nk=8):
    """Peaks of the attack residual near the first partials: detune (cents), Q, level."""
    n = 1 << int(math.ceil(math.log2(max(len(r), 1024))))
    spec = np.abs(np.fft.rfft(r * np.hanning(len(r)), n=n)) ** 2
    bin_hz = sr / n
    out = []
    floor = np.median(spec) + EPS
    for k in range(1, nk + 1):
        lo, hi = int((k - 0.5) * f0 / bin_hz), int((k + 0.5) * f0 / bin_hz)
        if hi >= len(spec) - 1 or hi <= lo:
            break
        p = lo + int(np.argmax(spec[lo:hi]))
        if spec[p] < 8.0 * floor:
            continue
        half = spec[p] * 0.5
        a = p
        while a > lo and spec[a] > half:
            a -= 1
        b = p
        while b < hi and spec[b] > half:
            b += 1
        width = max(1, b - a) * bin_hz
        hz = p * bin_hz
        out.append(dict(k=k, detune_cents=round(1200 * math.log2(hz / (k * f0)), 1),
                        q=round(hz / width, 1), level_db=round(float(db(spec[p] / floor)), 1)))
    return out


def pulse_depth(r, sr, f0):
    """How strongly the breath pulses at f0: the envelope of the residual above 1 kHz."""
    if len(r) < sr // 4:
        return 0.0
    sos = butter(4, [1000.0, min(10000.0, 0.45 * sr)], btype="band", fs=sr, output="sos")
    env = np.abs(hilbert(sosfiltfilt(sos, r)))
    env = env - 0.0
    e = np.fft.rfft(env * np.hanning(len(env)))
    fr = np.fft.rfftfreq(len(env), 1.0 / sr)
    k = int(np.argmin(np.abs(fr - f0)))
    lo, hi = max(1, k - 3), k + 4
    return float(2.0 * np.max(np.abs(e[lo:hi])) / (np.abs(e[0]) + EPS))


def split_power(v, sr, f0):
    """Mean power of a stretch of residual: below 0.75 f0 (rumble), from there up (air), and
    between the partials above 1 kHz (+-15 % of f0 around each partial left out: the least
    touched by the tone)."""
    if len(v) < 256:
        return 0.0, 0.0, 0.0
    n = 1 << int(math.ceil(math.log2(len(v))))
    w = np.hanning(len(v))
    p = np.abs(np.fft.rfft(v * w, n=n)) ** 2 / (np.sum(w * w) * n / 2.0)
    fr = np.fft.rfftfreq(n, 1.0 / sr)
    low = fr < 0.75 * f0
    rel = (fr / f0) % 1.0
    between = (fr >= 1000.0) & (fr < 16000.0) & (rel > 0.15) & (rel < 0.85)
    return float(p[low].sum()), float(p[~low].sum()), float(p[between].sum())


def shaped_noise(levels, length, sr, rng):
    """Noise with the given mean-square per Bark band."""
    spec = np.fft.rfft(rng.standard_normal(length))
    fr = np.fft.rfftfreq(length, 1.0 / sr)
    out = np.zeros_like(spec)
    for i in range(24):
        m = (fr >= BARK_EDGES[i]) & (fr < BARK_EDGES[i + 1])
        if not m.any():
            continue
        band = np.zeros_like(spec)
        band[m] = spec[m]
        y = np.fft.irfft(band, n=length)
        out[m] = spec[m] * math.sqrt(levels[i] / (np.mean(y * y) + EPS))
    return np.fft.irfft(out, n=length)


# ----------------------------------------------------------------------------- one pipe
def analyse_pipe(path, pipe, sr_lib, rng, compound=False):
    x, sr = sf.read(str(path), dtype="float64", always_2d=True)
    x = x.mean(axis=1)
    assert sr == sr_lib
    f0 = float(pipe.get("measured_hz") or pipe["nominal_hz"])
    if compound:
        # a mixture's measured pitch is one of its ranks: analyse it on the key's 8' series, of
        # which every rank is a harmonic
        f0 /= max(1, round(f0 / float(pipe["nominal_hz"])))
    on, att_end, rel = pipe["onset"], pipe["attack_end"], pipe["release"]
    ls, le = pipe.get("loop_start"), pipe.get("loop_end")
    if ls is None or le is None or ls < 0 or le <= ls:
        ls, le = att_end, rel
    tr = track_partials(x, sr, f0)
    resid = istft(tr["resid"], tr["starts"], tr["window"], len(x), tr["hop"])
    tone = x - resid
    c = tr["centres"]
    loop = (c * sr >= ls) & (c * sr < le)
    amp, freq = tr["amp"], tr["freq"]
    nk = amp.shape[1]

    # the steady partials, their beating / vibrato in the loop, and when each one speaks
    steady = np.median(amp[loop], axis=0) if loop.any() else amp.max(axis=0)
    tone_rms = float(np.sqrt(np.mean(tone[ls:le] ** 2))) + EPS
    levels_db, am_db, fm_cents, onset_ms, overshoot_db = [], [], [], [], []
    for k in range(nk):
        s = steady[k]
        levels_db.append(round(float(20 * math.log10(s / tone_rms)), 2) if s > 0 else None)
        a = amp[loop, k]
        a = a[a > 0]
        am_db.append(round(float(np.std(20 * np.log10(a))), 2) if len(a) > 4 else None)
        f = freq[loop, k]
        f = f[~np.isnan(f)]
        fm_cents.append(round(float(np.std(1200 * np.log2(f / np.median(f)))), 2) if len(f) > 4 else None)
        if s > 0:
            after = np.where((c * sr >= on) & (amp[:, k] >= 0.5 * s))[0]
            onset_ms.append(round(float((c[after[0]] - on / sr) * 1000.0), 1) if len(after) else None)
            att = (c * sr >= on) & (c * sr < att_end + 0.05 * sr)
            overshoot_db.append(round(float(20 * math.log10((amp[att, k].max() + EPS) / s)), 2)
                                if att.any() else None)
        else:
            onset_ms.append(None)
            overshoot_db.append(None)
    # the pitch check on the strongest partial (a mixture has no 8' fundamental)
    kmax = int(np.argmax(steady)) if np.any(steady > 0) else 0
    f1 = freq[loop, kmax]
    f1 = f1[~np.isnan(f1)] / (kmax + 1)
    f1_hz = float(np.median(f1)) if len(f1) else float("nan")

    # the residual: the attack (bands x 10 ms), the breath, the release puff
    ref = tone_rms ** 2
    a0, a1 = on, min(len(x), att_end + int(0.05 * sr))
    attack_bands = band_levels(resid[a0:a1], sr)
    steady_bands = band_levels(resid[ls:le], sr).mean(axis=0)
    r0, r1 = rel, min(len(x), rel + int(0.15 * sr))
    release_bands = band_levels(resid[r0:r1], sr) if r1 - r0 > 1024 else np.zeros((1, 24))
    rel_mean = release_bands.mean(axis=0)
    centres_hz = [0.5 * (BARK_EDGES[i] + BARK_EDGES[i + 1]) for i in range(24)]
    att_frame_rms = np.sqrt(attack_bands.sum(axis=1)) if len(attack_bands) else np.zeros(1)
    steady_rms = math.sqrt(float(steady_bands.sum()))
    s_rumble, s_air, s_between = split_power(resid[ls:le], sr, f0)
    _, _, a_between = split_power(resid[a0:a1], sr, f0)
    _, r_air, r_between = split_power(resid[r0:r1], sr, f0)

    # the check: the sample's band spectrum in the loop against tone + modelled breath
    model = tone[ls:le] + shaped_noise(steady_bands, le - ls, sr, rng)
    orig_b = band_levels(x[ls:le], sr).mean(axis=0)
    mod_b = band_levels(model, sr).mean(axis=0)
    audible = orig_b > orig_b.max() * 1e-6
    lsd = float(np.sqrt(np.mean((db(orig_b[audible]) - db(mod_b[audible])) ** 2)))
    # what of the partials is left in the residual (a badly tracked pipe leaves a lot)
    leak = 0.0
    for k in range(nk):
        if steady[k] > 0:
            leak += np.mean(np.abs(tr["resid"][loop, int(round((k + 1) * f0 * tr["n"] / sr))]) ** 2)
    tone_peak = np.mean(np.abs(tr["spec"][loop]).max(axis=1) ** 2) if loop.any() else 1.0
    leak_db = float(db(leak / (tone_peak + EPS)))

    flags = []
    if not np.isfinite(f1_hz) or abs(1200 * math.log2(f1_hz / f0)) > 10:
        flags.append("f0 not found where measured")
    if lsd > 3.0:
        flags.append(f"tone + breath differs from the sample by {lsd:.1f} dB")
    if leak_db > -25:
        flags.append(f"partials leak into the residual ({leak_db:.0f} dB)")
    if 10 * math.log10(s_air / ref + EPS) > -10:
        flags.append("very noisy steady state")

    res = dict(
        key=pipe["key"], file=pipe["file"], f0=round(f0, 3), f1_tracked=round(f1_hz, 3),
        partials=dict(levels_db=levels_db, am_db=am_db, fm_cents=fm_cents, onset_ms=onset_ms,
                      overshoot_db=overshoot_db),
        attack=dict(frame_ms=10, bands_db=[[round(float(v), 1) for v in db(fr / ref)] for fr in attack_bands],
                    peak_db=round(float(20 * math.log10(att_frame_rms.max() / tone_rms + EPS)), 1),
                    noise_rise_db=round(float(10 * math.log10((a_between + EPS) / (s_between + EPS))), 1),
                    resonances=resonances(resid[a0:a1], sr, f0)),
        steady=dict(bands_db=[round(float(v), 1) for v in db(steady_bands / ref)],
                    level_db=round(float(10 * math.log10(s_air / ref + EPS)), 1),
                    rumble_db=round(float(10 * math.log10(s_rumble / ref + EPS)), 1),
                    pulse_depth=round(pulse_depth(resid[ls:le], sr, f0), 3)),
        release=dict(bands_db=[round(float(v), 1) for v in db(rel_mean / ref)],
                     level_db=round(float(10 * math.log10(rel_mean.sum() / ref + EPS)), 1),
                     noise_rise_db=round(float(10 * math.log10((r_between + EPS) / (s_between + EPS))), 1),
                     centroid_hz=round(float(np.sum(np.array(centres_hz) * rel_mean) / (rel_mean.sum() + EPS)), 0)),
        check=dict(band_distance_db=round(lsd, 2), partial_leak_db=round(leak_db, 1), flags=flags),
    )
    return res, tone, resid, sr


ATTACK_AFTER_S = 0.12  # the attack tone runs this far past the attack end (the plug-in fades over the last 20 ms)


def attack_tone(x, sr, f0, pipe):
    """The pipe's attack without its noise: the partials, tracked with a window of two periods
    (less smearing than the analysis), up to ATTACK_AFTER_S after the attack end; before the
    onset the recording itself (the partials are not there yet), joined over 5 ms."""
    end = min(len(x), pipe["attack_end"] + int(ATTACK_AFTER_S * sr))
    seg = x[:min(len(x), end + int(0.1 * sr))]
    tr = track_partials(seg, sr, f0, periods=2.0, min_n=512)
    tone = seg - istft(tr["resid"], tr["starts"], tr["window"], len(seg), tr["hop"])
    tone = tone[:end]
    on, fade = pipe["onset"], int(0.005 * sr)
    a = max(0, on - fade)
    ramp = np.linspace(0.0, 1.0, on - a) if on > a else np.zeros(0)
    tone[:a] = x[:a]
    tone[a:on] = (1.0 - ramp) * x[a:on] + ramp * tone[a:on]
    return tone


def write_attack_tone(samples, stop, pipe, compound, sr_lib):
    x, sr = sf.read(str(samples / pipe["file"]), dtype="float64", always_2d=True)
    x = x.mean(axis=1)
    f0 = float(pipe.get("measured_hz") or pipe["nominal_hz"])
    if compound:
        f0 /= max(1, round(f0 / float(pipe["nominal_hz"])))
    rel = Path("model") / pipe["file"]
    (samples / rel).parent.mkdir(parents=True, exist_ok=True)
    sf.write(str(samples / rel), attack_tone(x, sr, f0, pipe), sr, subtype="FLOAT")
    return rel.as_posix()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--samples", type=Path, required=True, help="the folder with rysum_samples.json")
    ap.add_argument("--stop", action="append", help="stop id (repeatable); default all")
    ap.add_argument("--wav", type=Path, help="write each pipe's tone and residual here")
    ap.add_argument("--out", type=Path, help="default: rysum_model.json next to rysum_samples.json")
    ap.add_argument("--attack-only", action="store_true",
                    help="only (re)write the attack tones (model/<stop>/<file>) into an existing model")
    args = ap.parse_args()
    lib = json.loads((args.samples / "rysum_samples.json").read_text(encoding="utf-8"))
    out = args.out or args.samples / "rysum_model.json"
    model = json.loads(out.read_text(encoding="utf-8")) if out.exists() else {}
    model.update(version=VERSION, bark_edges_hz=BARK_EDGES, stops=model.get("stops", {}))
    rng = np.random.default_rng(1)
    if args.attack_only:
        for stop in lib["stops"]:
            if args.stop and stop["id"] not in args.stop:
                continue
            rows = {r["key"]: r for r in model["stops"].get(stop["id"], [])}
            for pipe in stop["pipes"]:
                rel = write_attack_tone(args.samples, stop, pipe, bool(stop.get("compound")), lib["sample_rate"])
                if pipe["key"] in rows:
                    rows[pipe["key"]]["attack_tone"] = rel
                print(stop["id"], pipe["key"], rel)
        out.write_text(json.dumps(model, indent=1), encoding="utf-8")
        print(f"written {out}")
        return
    for stop in lib["stops"]:
        if args.stop and stop["id"] not in args.stop:
            continue
        rows = []
        for pipe in stop["pipes"]:
            res, tone, resid, sr = analyse_pipe(args.samples / pipe["file"], pipe, lib["sample_rate"], rng,
                                                bool(stop.get("compound")))
            res["attack_tone"] = write_attack_tone(args.samples, stop, pipe, bool(stop.get("compound")),
                                                   lib["sample_rate"])
            rows.append(res)
            if args.wav:
                d = args.wav / stop["id"]
                d.mkdir(parents=True, exist_ok=True)
                stem = Path(pipe["file"]).stem
                sf.write(str(d / f"{stem}_tone.wav"), tone, sr, subtype="PCM_24")
                sf.write(str(d / f"{stem}_residual.wav"), resid, sr, subtype="PCM_24")
            print(f"{stop['id']:12s} {pipe['key']:3d} f0 {res['f0']:8.2f} ({res['f1_tracked']:8.2f})"
                  f"  air {res['steady']['level_db']:6.1f}  rumble {res['steady']['rumble_db']:6.1f} dB"
                  f"  attack noise {res['attack']['noise_rise_db']:+5.1f}  release noise {res['release']['noise_rise_db']:+5.1f} dB"
                  f"  pulse {res['steady']['pulse_depth']:.2f}  res {len(res['attack']['resonances'])}"
                  f"  check {res['check']['band_distance_db']:.2f} dB {'; '.join(res['check']['flags'])}")
        model["stops"][stop["id"]] = rows
    out.write_text(json.dumps(model, indent=1), encoding="utf-8")
    print(f"written {out}")


if __name__ == "__main__":
    main()
