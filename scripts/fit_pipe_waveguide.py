#!/usr/bin/env python3
"""Fits a jet-drive waveguide to each pipe of a flue rank (physical modelling, phase 4).

The model (the same equations as the plug-in's WaveguideBank, plugin/source/Waveguide.h):

    r   = s * loss * LP( bore(D) )                  the wave back at the mouth, low-passed (loss);
                                                    s = -1 for a stopped pipe, +1 for an open one
    e   = env * (soft(G * r(J) + bias) - soft(bias)) + env * g_n * noise
                                                    the jet, driven by the wave a little later (J),
                                                    saturating; its offset makes even partials
    bore <- r + e
    out  = DC(r + mouth * e)                        the mouth also radiates the jet's flow

A stopped pipe's wave comes back inverted: its loop is two bore delays, its partials the odd ones,
D = sr / (2 f0). An open pipe's comes back upright: all partials, D = sr / f0. Per pipe the script
fits (LP, J/period, G, bias, loss, g_n, mouth) by differential evolution to the steady partial
levels (rysum_model.json, partials.levels_db, k = 1..10), finds the delay correction that puts the
fundamental on the measured pitch, and the gain that makes the steady tone as loud as the
recording. Writes "waveguide" per pipe into rysum_model.json. Requires NumPy, SciPy, SoundFile and
Numba.

    python scripts/fit_pipe_waveguide.py --samples <library> [--stop gedackt|praestant|oktave4|oktave2] [--wav DIR]
"""
import argparse
import json
import math
from pathlib import Path

import numpy as np
import soundfile as sf
from numba import njit
from scipy.optimize import differential_evolution

SR = 48000.0
NPART = 10


@njit(cache=True)
def soft(x):
    """tanh, as a rational approximation (the same in the plug-in)"""
    if x > 3.0:
        return 1.0
    if x < -3.0:
        return -1.0
    x2 = x * x
    return x * (27.0 + x2) / (27.0 + 9.0 * x2)


@njit(cache=True)
def simulate(sr, n, D, J, lp_a, G, bias, loss, g_n, mouth, refl, att_s, seed):
    size = 8192
    bore = np.zeros(size)
    jet = np.zeros(size)
    w = 0
    lp = 0.0
    hx = 0.0
    hy = 0.0
    hR = 1.0 - 2.0 * math.pi * 20.0 / sr  # the open loop's DC blocker (20 Hz)
    dcx = 0.0
    dcy = 0.0
    env = 0.0
    k_att = 1.0 - math.exp(-1.0 / (max(att_s, 1e-4) * sr))
    t0 = soft(bias)
    out = np.zeros(n)
    s = np.uint32(seed)
    for i in range(n):
        # xorshift32, as in the plug-in
        s ^= (s << np.uint32(13)) & np.uint32(0xFFFFFFFF)
        s ^= s >> np.uint32(17)
        s ^= (s << np.uint32(5)) & np.uint32(0xFFFFFFFF)
        nz = (float(s) / 4294967296.0) * 2.0 - 1.0
        env += (1.0 - env) * k_att
        # the wave back at the mouth: low-passed (loss), reflected inverted
        rp = w - D
        while rp < 0.0:
            rp += size
        i0 = int(rp)
        fr = rp - i0
        b = bore[i0 % size] * (1.0 - fr) + bore[(i0 + 1) % size] * fr
        lp = (1.0 - lp_a) * b + lp_a * lp
        if refl > 0.0:
            # an open pipe returns the wave upright: no resonance at 0 Hz, so none in the loop
            hy = lp - hx + hR * hy
            hx = lp
            r = loss * hy
        else:
            r = -loss * lp
        # the jet: driven by that wave a little later, saturating; its offset makes even partials
        jet[w] = r
        rp = w - J
        while rp < 0.0:
            rp += size
        i0 = int(rp)
        fr = rp - i0
        u = jet[i0 % size] * (1.0 - fr) + jet[(i0 + 1) % size] * fr
        exc = env * (soft(G * u + bias) - t0) + env * g_n * nz
        bore[w] = r + exc
        w = (w + 1) % size
        o = r + mouth * exc  # the mouth also radiates the jet's flow (its even partials)
        y = o - dcx + 0.995 * dcy
        dcx = o
        dcy = y
        out[i] = y
    return out


def partials(x, sr, f0, nk=NPART, nfft=1 << 17):
    """steady partial amplitudes (dB re the strongest) and the measured fundamental"""
    seg = x[len(x) // 2:]
    spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), n=nfft))
    fr = np.fft.rfftfreq(nfft, 1.0 / sr)
    amps = []
    f1 = f0
    for k in range(1, nk + 1):
        m = (fr > (k - 0.3) * f0) & (fr < (k + 0.3) * f0)
        if not m.any():
            amps.append(1e-9)
            continue
        idx = np.where(m)[0]
        i = idx[np.argmax(spec[m])]
        amps.append(spec[i])
        if k == 1 and 0 < i < len(spec) - 1:
            # parabolic interpolation of the peak (log magnitude)
            a, b, c = np.log(spec[i - 1] + 1e-20), np.log(spec[i] + 1e-20), np.log(spec[i + 1] + 1e-20)
            dd = 0.5 * (a - c) / (a - 2 * b + c) if (a - 2 * b + c) != 0 else 0.0
            f1 = (i + float(np.clip(dd, -0.5, 0.5))) * sr / nfft
    amps = np.array(amps)
    return 20 * np.log10(amps / (amps.max() + 1e-12) + 1e-9), f1


OPEN = False  # set by main: the rank's pipes are open (all partials) rather than stopped


def delays(f0, jr, corr):
    # the loop is the bore (D) alone: the jet taps it; jr is the jet's delay as a share of the period
    D = (SR / f0 if OPEN else SR / (2.0 * f0)) - corr
    return D, jr * SR / f0


def run(params, f0, corr, n, att_s=0.02, seed=1):
    lp_a, jr, G, bias, loss, g_n, mouth = params
    D, J = delays(f0, jr, corr)
    if D < 2 or J < 0.5:
        return None
    return simulate(SR, n, D, J, lp_a, G, bias, loss, g_n, mouth, 1.0 if OPEN else -1.0, att_s, seed)


def tune(params, f0, n, att_s, hint=1.5):
    """the delay correction that puts the fundamental on f0: the pitch rises with it (a shorter
    bore), but not linearly (the jet's delay shifts the phase), so by bisection, at the length and
    attack the pipe is rendered with"""
    def cents(corr):
        x = run(params, f0, corr, n, att_s=att_s)
        if x is None or not np.all(np.isfinite(x)) or np.std(x[n // 2:]) < 1e-5:
            return None
        _, f1 = partials(x, SR, f0)
        return 1200 * math.log2(max(f1, 1.0) / f0)
    # scan for the crossing on the same mode (both sides speaking, within a tritone), then bisect
    grid = np.arange(-30.0, 60.01, 1.25)
    vals = [cents(g) for g in grid]
    lo = hi = None
    for g0, g1, c0, c1 in zip(grid[:-1], grid[1:], vals[:-1], vals[1:]):
        # the crossing nearest the fit's own delay: the regime the fit scored
        if c0 is not None and c1 is not None and c0 <= 0 <= c1 and abs(c0) < 600 and abs(c1) < 600:
            if lo is None or abs(0.5 * (g0 + g1) - hint) < abs(0.5 * (lo + hi) - hint):
                lo, hi = float(g0), float(g1)
    if lo is None:
        return 1.5, False
    corr = 0.5 * (lo + hi)
    for _ in range(30):
        corr = 0.5 * (lo + hi)
        c = cents(corr)
        if c is None:
            return corr, False
        if abs(c) < 0.3:
            break
        if c < 0:
            lo = corr
        else:
            hi = corr
    return corr, True


def secant(q, f0, n, att_s, nk, iters=3):
    """a few secant steps of the delay correction from 1.5 samples: (corr, partials, cents) or None"""
    corr = 1.5
    got = c = None
    for it in range(iters):
        x = run(q, f0, corr, n, att_s=att_s)
        if x is None or not np.all(np.isfinite(x)) or np.std(x[n // 2:]) < 1e-4:
            return None
        got, f1 = partials(x, SR, f0, nk, 1 << 15)
        c = 1200 * math.log2(max(f1, 1.0) / f0)
        if abs(c) > 300:  # it speaks at another mode
            return None
        if it < iters - 1:
            T = SR / f0 if OPEN else SR / (2.0 * f0)
            corr = float(np.clip(SR / ((1.0 if OPEN else 2.0) * f1) - (T - corr), -30.0, 60.0))
    return corr, got, c


def fit_pipe(target_db, f0, start, att_s=0.02, seed=1):
    n = int(max(0.7, 60.0 / f0) * SR)  # (low pipes settle slowly; the regime must have settled)
    # an open pipe speaks its fundamental only with a short jet and a strong loss filter (else it
    # overblows): the box is that region
    lo = np.array([0.3 if OPEN else 0.0, 0.01, 0.8, 0.0, 0.8, 0.0, 0.0])
    hi = np.array([0.995 if OPEN else 0.95, 0.18 if OPEN else 0.3, 12.0, 1.5, 0.995, 0.02, 2.0])

    def cost(q):
        q = np.clip(q, lo, hi)
        # the tuning's secant steps, so the spectrum scored is the one at (about) the right pitch:
        # an open pipe's regime can change with its delay
        res = secant(q, f0, n, att_s, len(target_db))
        if res is None:
            return 1e4
        _, got, c = res
        t = np.maximum(target_db, -60.0)
        g = np.maximum(got, -60.0)
        w = np.where(np.arange(len(t)) < 4, 2.0, 1.0)
        return float(np.sum(w * (g - t) ** 2) / np.sum(w)) + (c / 20.0) ** 2

    # a global search over the box (many points do not speak at all), seeded with the last pipe's fit
    rng = np.random.default_rng(seed)
    pop = lo + (hi - lo) * rng.random((40, len(lo)))
    if start is not None:
        pop[0] = np.clip(start, lo, hi)
    best = differential_evolution(cost, list(zip(lo, hi)), init=pop, maxiter=40, tol=1e-3,
                                  mutation=(0.5, 0.9), recombination=0.8, seed=seed, polish=False)
    q = np.clip(best.x, lo, hi)
    return q, best.fun


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--samples", type=Path, required=True)
    ap.add_argument("--stop", default="gedackt")
    ap.add_argument("--wav", type=Path)
    ap.add_argument("--keys", type=int, nargs="*", help="only these keys (MIDI)")
    ap.add_argument("--open", choices=["auto", "yes", "no"], default="auto",
                    help="open pipes (all partials); auto: every stop but the Gedackt")
    args = ap.parse_args()
    global OPEN
    OPEN = args.open == "yes" or (args.open == "auto" and args.stop != "gedackt")
    lib = json.loads((args.samples / "rysum_samples.json").read_text(encoding="utf-8"))
    mp = args.samples / "rysum_model.json"
    model = json.loads(mp.read_text(encoding="utf-8"))
    rows = {r["key"]: r for r in model["stops"][args.stop]}
    stop = [s for s in lib["stops"] if s["id"] == args.stop][0]
    start = np.array([0.7 if OPEN else 0.3, 0.08 if OPEN else 0.05, 2.0, 0.3, 0.95, 0.005, 0.3])
    for pipe in stop["pipes"]:
        if args.keys and pipe["key"] not in args.keys:
            continue
        row = rows.get(pipe["key"])
        if row is None:
            continue
        f0 = float(pipe.get("measured_hz") or pipe["nominal_hz"])
        lv = row["partials"]["levels_db"][:NPART]
        target = np.array([v if v is not None else -80.0 for v in lv], dtype=float)
        target = target - target.max()
        nk = int(min(NPART, (0.45 * SR) // f0))
        target = target[:nk]
        nk = len(target)
        att_s = max(0.002, (pipe["attack_end"] - pipe["onset"]) / SR / 3.0)
        for attempt in range(3):
            # a pipe that does not speak on its pitch: again, from a fresh random start
            q, err = fit_pipe(target, f0, start if attempt == 0 else None, att_s, seed=1 + attempt)
            sres = secant(q, f0, int(max(0.7, 60.0 / f0) * SR), att_s, nk)
            corr, ok = tune(q, f0, int(1.0 * SR), att_s, hint=sres[0] if sres else 1.5)
            x = run(q, f0, corr, int(1.0 * SR), att_s=att_s)
            got, f1 = partials(x, SR, f0, nk)
            # the gain: the steady model as loud as the recording's loop
            rec, _ = sf.read(str(args.samples / pipe["file"]))
            rec = rec if rec.ndim == 1 else rec.mean(axis=1)
            ls, le = pipe.get("loop_start"), pipe.get("loop_end")
            if ls is None or le is None or le <= ls:
                ls, le = pipe["attack_end"], pipe["release"]
            gain = float(np.sqrt(np.mean(rec[ls:le] ** 2)) / (np.sqrt(np.mean(x[len(x) // 2:] ** 2)) + 1e-12))
            cents = 1200 * math.log2(max(f1, 1.0) / f0)
            played = cents
            if ok and abs(cents) > 1.0:
                # the plug-in plays it at f0 * 2^(-cents/1200), the delays shortened accordingly: check
                # that this lands on f0 (it need not, near a jump between regimes)
                x2 = run(q, f0 * 2.0 ** (-cents / 1200.0), corr, int(1.0 * SR), att_s=att_s)
                if x2 is not None and np.all(np.isfinite(x2)):
                    g2, f2 = partials(x2, SR, f0, nk)
                    played = 1200 * math.log2(max(f2, 1.0) / f0)
                    if abs(played) < 3.0:
                        x, got = x2, g2
            if err < 1e3:  # the distance of what is played, not of the search's estimate
                wt = np.where(np.arange(nk) < 4, 2.0, 1.0)
                err = float(np.sum(wt * (np.maximum(got, -60) - np.maximum(target, -60)) ** 2) / np.sum(wt))
            if ok and err < 1e3 and abs(played) < 3.0:
                break
        row["waveguide"] = dict(lp_a=round(float(q[0]), 5), jet_ratio=round(float(q[1]), 5),
                                drive=round(float(q[2]), 5), bias=round(float(q[3]), 5),
                                loss=round(float(q[4]), 5), noise=round(float(q[5]), 5),
                                mouth=round(float(q[6]), 5),
                                delay_corr=round(float(corr), 4), gain=round(gain, 6),
                                fit_db=round(math.sqrt(err), 2) if err < 1e3 else None,
                                cents=round(cents, 1), open=bool(OPEN), speaks=bool(ok and err < 1e3 and abs(played) < 3.0))
        print(f"{args.stop} {pipe['key']:3d} f0 {f0:8.2f}  fit {row['waveguide']['fit_db']} dB rms over {nk} partials,"
              f" pitch {cents:+.1f} ct (played {played:+.1f}), gain {gain:.3f}  target {np.round(target[:6], 1)}  got {np.round(got[:6], 1)}")
        if args.wav:
            args.wav.mkdir(parents=True, exist_ok=True)
            stem = Path(pipe["file"]).stem
            sf.write(str(args.wav / f"{stem}_waveguide.wav"), np.clip(gain * x, -1, 1), int(SR), subtype="PCM_24")
        start = q  # the next pipe starts from this one
    mp.write_text(json.dumps(model, indent=1), encoding="utf-8")
    print(f"written {mp}")


if __name__ == "__main__":
    main()
