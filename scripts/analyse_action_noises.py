#!/usr/bin/env python3
"""Modal fits of Rysum's recorded action noises (key down / key up / other, stop pulls).

Phase 2 of docs/in-progress/PHYSICAL_MODELLING_SKETCH.md, the action noises. Each click is
described as up to 8 damped modes (frequency, decay time, level) struck by a short pulse (its
rise time and brightness), so the engine can strike them anew for every key event instead of
replaying a recording - many recorded clicks are hardly there (peaks of -60 dBFS and below).

Per click: the onset and peak; the modes as the strongest separate peaks of the first 250 ms;
each mode's decay from the slope of its STFT bin; the pulse's 10-90 % rise and the spectral
centroid of its first 3 ms. A check resynthesises modes + pulse and compares third-octave levels
of the first 50 ms with the recording (flagged above 6 dB). Clicks peaking below -55 dBFS are kept
but marked unusable. Writes "noises" into rysum_model.json next to rysum_samples.json.

    python scripts/analyse_action_noises.py --samples <library>
"""
import argparse
import json
import math
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.optimize import least_squares, nnls
from scipy.signal import hilbert

EPS = 1e-12
QUIET_DBFS = -55.0
MAX_MODES = 8


def third_octaves(x, sr):
    n = 1 << int(math.ceil(math.log2(max(len(x), 256))))
    p = np.abs(np.fft.rfft(x * np.hanning(len(x)), n=n)) ** 2
    fr = np.fft.rfftfreq(n, 1.0 / sr)
    centres = 1000.0 * 2.0 ** (np.arange(-17, 14) / 3.0)  # 20 Hz .. 20 kHz
    out = []
    for c in centres:
        m = (fr >= c * 2 ** (-1 / 6)) & (fr < c * 2 ** (1 / 6))
        out.append(p[m].sum() if m.any() else 0.0)
    return np.array(out)


def fit_click(x, sr):
    x = x - np.mean(x)
    peak_i = int(np.argmax(np.abs(x)))
    peak = float(np.abs(x[peak_i]))
    peak_db = 20 * math.log10(peak + EPS)
    above = np.where(np.abs(x[:peak_i + 1]) >= 0.1 * peak)[0]
    on = int(above[0]) if len(above) else peak_i
    seg = x[on:on + int(0.25 * sr)]
    tail = x[-int(0.05 * sr):] if len(x) > int(0.3 * sr) else x[:max(16, on)]
    floor = float(np.sqrt(np.mean(tail ** 2))) + EPS
    # how far the hit stands above what was there before it (wind, a pipe, the room)
    before = x[max(0, on - int(0.03 * sr)):max(1, on - int(0.002 * sr))]
    hit = x[on:on + int(0.03 * sr)]
    snr_db = 20 * math.log10((np.sqrt(np.mean(hit ** 2)) + EPS) / (np.sqrt(np.mean(before ** 2)) + EPS)) \
        if len(before) > 32 else 40.0

    # the modes: the strongest separate peaks (>= 1/6 octave apart) of the first 250 ms
    n = 1 << 15
    spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), n=n))
    fr = np.fft.rfftfreq(n, 1.0 / sr)
    band = (fr >= 60.0) & (fr <= 12000.0)
    sm = np.convolve(spec, np.ones(5) / 5.0, mode="same")
    # the smooth spectrum (a running median over +-1/3 octave): the broad thump the pulse carries;
    # modes are the peaks that stand out of it, at most two per octave
    lf = np.log2(np.maximum(fr, 1.0))
    smooth = np.empty_like(sm)
    step = 8
    for j in range(0, len(sm), step):
        lo, hi = np.searchsorted(lf, lf[j] - 1 / 3), np.searchsorted(lf, lf[j] + 1 / 3)
        smooth[j:j + step] = np.median(sm[lo:max(hi, lo + 1)])
    prom = sm / (smooth + EPS)
    cand = [i for i in np.where(band)[0][1:-1]
            if sm[i] >= sm[i - 1] and sm[i] >= sm[i + 1] and prom[i] >= 2.0]
    cand.sort(key=lambda i: -(sm[i] * prom[i]))
    picked = []
    for i in cand:
        octave = int(math.floor(lf[i]))
        if all(abs(math.log2(fr[i] / fr[j])) > 1 / 6 for j in picked) and \
                sum(int(math.floor(lf[j])) == octave for j in picked) < 2:
            picked.append(i)
        if len(picked) == MAX_MODES:
            break
    if picked:
        strongest = max(sm[i] for i in picked)
        picked = [i for i in picked if sm[i] > strongest * 10 ** (-40 / 20)]

    # each mode's decay: the slope of its STFT bin from the peak on
    nf, hop = 1024, 128
    w = np.hanning(nf)
    frames = [seg[s:s + nf] * w for s in range(0, max(1, len(seg) - nf), hop)]
    st = np.abs(np.fft.rfft(np.array(frames), axis=1)) if frames else np.zeros((1, nf // 2 + 1))
    sfr = np.fft.rfftfreq(nf, 1.0 / sr)
    modes = []
    for i in picked:
        b = int(np.argmin(np.abs(sfr - fr[i])))
        lo, hi = max(0, b - 1), min(st.shape[1], b + 2)
        e = 20 * np.log10(st[:, lo:hi].max(axis=1) + EPS)
        t0 = int(np.argmax(e))
        stop = t0
        while stop + 1 < len(e) and e[stop + 1] > e[t0] - 30 and e[stop + 1] > 20 * math.log10(floor * nf / 4) + 6:
            stop += 1
        if stop - t0 >= 2:
            t = np.arange(t0, stop + 1) * hop / sr
            slope = np.polyfit(t, e[t0:stop + 1], 1)[0]
        else:
            slope = -60.0 / 0.01
        t60 = float(np.clip(-60.0 / min(slope, -1.0), 0.002, 2.0))
        modes.append(dict(hz=round(float(fr[i]), 1), t60_ms=round(t60 * 1000.0, 1),
                          level_db=round(float(20 * math.log10(sm[i] / (strongest + EPS))), 1),
                          above_db=round(float(20 * math.log10(prom[i])), 1)))

    # the pulse that strikes them: its rise and brightness
    env = np.abs(hilbert(seg[:int(0.02 * sr)])) if len(seg) > 64 else np.abs(seg)
    k = np.ones(max(1, int(0.0002 * sr))) / max(1, int(0.0002 * sr))
    env = np.convolve(env, k, mode="same")
    pk = int(np.argmax(env))
    r10 = np.where(env[:pk + 1] >= 0.1 * env[pk])[0]
    r90 = np.where(env[:pk + 1] >= 0.9 * env[pk])[0]
    rise_ms = float((r90[0] - r10[0]) / sr * 1000.0) if len(r10) and len(r90) else 0.0
    # the pulse's spectrum (octave bands of the smooth spectrum, 31.5 Hz .. 16 kHz) and its decay
    oct_c = 1000.0 * 2.0 ** np.arange(-5, 5)
    h50 = seg[:int(0.05 * sr)]
    hs = np.abs(np.fft.rfft(h50 * np.hanning(len(h50)), n=1 << 14)) ** 2
    hf = np.fft.rfftfreq(1 << 14, 1.0 / sr)
    oct_db = []
    for c in oct_c:
        m = (hf >= c / math.sqrt(2)) & (hf < c * math.sqrt(2))
        oct_db.append(float(10 * math.log10(np.mean(hs[m]) + EPS)) if m.any() else -120.0)
    top = max(oct_db)
    oct_db = [round(v - top, 1) for v in oct_db]
    e_full = 20 * np.log10(np.array([np.sqrt(np.mean(seg[i:i + 240] ** 2)) + EPS
                                     for i in range(0, max(1, len(seg) - 240), 240)]))
    i0 = int(np.argmax(e_full))
    tail_i = np.where(e_full[i0:] < e_full[i0] - 20)[0]
    decay_ms = float(tail_i[0] * 5.0 * 3.0) if len(tail_i) else 750.0  # -20 dB time x 3 = T60
    head = seg[:int(0.003 * sr)]
    hp = np.abs(np.fft.rfft(head * np.hanning(len(head)), n=4096)) ** 2
    hf = np.fft.rfftfreq(4096, 1.0 / sr)
    centroid = float(np.sum(hf * hp) / (hp.sum() + EPS))

    # the check: modes + pulse against the recording, third octaves of the first 50 ms; the
    # balance of modes and pulse is fitted (non-negative, per band relative to the recording)
    L = int(0.05 * sr)
    t = np.arange(L) / sr
    cols = []
    for m in modes:
        tau = m["t60_ms"] / 1000.0 / math.log(1000.0)
        cols.append(np.exp(-t / tau) * np.sin(2 * np.pi * m["hz"] * t))
    rng = np.random.default_rng(3)
    spec_n = np.fft.rfft(rng.standard_normal(L))
    fn_ = np.fft.rfftfreq(L, 1.0 / sr)
    gain_n = np.interp(np.log2(np.maximum(fn_, 1.0)), np.log2(oct_c), 10 ** (np.array(oct_db) / 20))
    yp = np.fft.irfft(spec_n * gain_n, n=L)
    width = max(rise_ms, 0.2) / 1000.0
    tau_p = decay_ms / 1000.0 / math.log(1000.0)
    yp *= np.minimum(t / width, 1.0) * np.exp(-np.maximum(t - width, 0.0) / tau_p)
    a = third_octaves(seg[:L] if len(seg) >= L else np.pad(seg, (0, L - len(seg))), sr)
    bands = [third_octaves(c, sr) for c in cols] + [third_octaves(yp, sr)]
    use = a > a.max() * 1e-4
    w = 1.0 / (a[use] + EPS)
    # each mode's strength and the pulse's, fitted together (energies, relative to the recording)
    gains, _ = nnls(np.stack([bb[use] * w for bb in bands], axis=1), np.ones(int(use.sum())))
    # then on the dB error itself (a linear fit lets the model fall far short in weak bands)
    B = np.stack([bb[use] for bb in bands], axis=1)
    la = 10 * np.log10(a[use] + EPS)
    sol = least_squares(lambda q: 10 * np.log10(B @ np.exp(q) + EPS) - la,
                        np.log(np.maximum(gains, 1e-6 * max(gains.max(), EPS))), method="lm" if B.shape[0] > B.shape[1] else "trf")
    gains = np.exp(sol.x)
    b = sum(g * bb for g, bb in zip(gains, bands))
    dist = float(np.sqrt(np.mean((10 * np.log10(a[use] + EPS) - 10 * np.log10(b[use] + EPS)) ** 2)))
    energies = [g * bb.sum() for g, bb in zip(gains, bands)]
    pulse_share = float(energies[-1] / (sum(energies) + EPS))
    amp = [math.sqrt(g) for g in gains[:-1]]
    top_amp = max(amp) if amp and max(amp) > 0 else 1.0
    for m, am in zip(modes, amp):
        m["level_db"] = round(20 * math.log10(am / top_amp + EPS), 1)  # amplitude at the strike
    modes = [m for m in modes if m["level_db"] > -60]
    flags = []
    if peak_db < QUIET_DBFS:
        flags.append("hardly recorded")
    if snr_db < 6.0:
        flags.append(f"masked: only {snr_db:.0f} dB above what came before")
    if dist > 6.0:
        flags.append(f"modes + pulse differ from the click by {dist:.1f} dB")
    if len(modes) < 2:
        flags.append("fewer than two modes")
    return dict(peak_db=round(peak_db, 1), onset_ms=round(on / sr * 1000.0, 1), modes=modes,
                pulse=dict(rise_ms=round(rise_ms, 2), decay_t60_ms=round(decay_ms, 0),
                           centroid_hz=round(centroid, 0), octave_hz=[float(c) for c in oct_c], octave_db=oct_db,
                           energy_share=round(pulse_share, 3)),
                check=dict(third_octave_distance_db=round(dist, 2), snr_db=round(snr_db, 1), flags=flags),
                usable=peak_db >= QUIET_DBFS and snr_db >= 6.0 and dist <= 6.0 and len(modes) >= 2)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--samples", type=Path, required=True)
    ap.add_argument("--out", type=Path, help="default: rysum_model.json next to rysum_samples.json")
    args = ap.parse_args()
    lib = json.loads((args.samples / "rysum_samples.json").read_text(encoding="utf-8"))
    out = args.out or args.samples / "rysum_model.json"
    model = json.loads(out.read_text(encoding="utf-8")) if out.exists() else {}
    noises = {}
    groups = [("clicks", lib["noise"].get("clicks", [])), ("stop_pulls", lib["noise"].get("stop_pulls", []))]
    for group, items in groups:
        for it in items:
            if not (args.samples / it["file"]).exists():
                print(f"missing  {it['file']}")
                continue
            x, sr = sf.read(str(args.samples / it["file"]), dtype="float64", always_2d=True)
            res = fit_click(x.mean(axis=1), sr)
            res["file"] = it["file"]
            kind = it.get("kind") or group
            noises.setdefault(kind, []).append(res)
            m = ", ".join(f"{q['hz']:.0f} Hz/{q['t60_ms']:.0f} ms" for q in res["modes"][:4])
            print(f"{kind:6s} {Path(it['file']).name:16s} peak {res['peak_db']:6.1f} dBFS  rise {res['pulse']['rise_ms']:5.2f} ms"
                  f"  bright {res['pulse']['centroid_hz']:6.0f} Hz  modes {len(res['modes'])}: {m}"
                  f"  check {res['check']['third_octave_distance_db']:.1f} dB {'; '.join(res['check']['flags'])}")
    summary = {}
    for kind, rows in noises.items():
        ok = [r for r in rows if r["usable"]]
        summary[kind] = dict(count=len(rows), usable=len(ok),
                             median_peak_db=round(float(np.median([r["peak_db"] for r in ok])), 1) if ok else None,
                             median_modes=int(np.median([len(r["modes"]) for r in ok])) if ok else 0)
        print(kind, summary[kind])
    model["noises"] = dict(items=noises, summary=summary)
    out.write_text(json.dumps(model, indent=1), encoding="utf-8")
    print(f"written {out}")


if __name__ == "__main__":
    main()
