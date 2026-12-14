"""Finds and repairs splices in the pipe samples: single-sample steps in the held sound (the recordings were cut
and joined; a few joins jump, and inside a loop the jump comes back on every pass of a held note).

A splice is a 2nd difference far above the 100 ms around it (the same measure as the RenderTest's click check).
Each is bridged by least-squares AR interpolation from both sides (declick_pipes.repair) over a few ms - wider
until the join no longer stands out. Only the bridged samples change; lengths, loops and metadata stay.

    .venv/Scripts/python scripts/repair_splices.py --lib samples_declicked_loudnorm            (report only)
    .venv/Scripts/python scripts/repair_splices.py --lib samples_declicked_loudnorm --write --backup DIR

--write replaces the files in the library (the originals go to --backup first, which is required).
"""
import argparse
import json
import shutil
import sys
from pathlib import Path

import numpy as np
import soundfile as sf

sys.path.insert(0, str(Path(__file__).resolve().parent))
from declick_pipes import repair  # noqa: E402

LIMIT = 15.0                    # a splice: the 2nd difference this many times the RMS around it
AFTER = 6.0                     # repaired: no sample left above this
RMS_WIN = 4800                  # samples (100 ms) for the RMS around
GAPS_MS = (1.0, 2.0, 4.0, 6.0, 8.0)


def stand_out(x):
    """the 2nd difference of each sample against the RMS of the 2nd difference around it"""
    d2 = np.zeros(len(x))
    d2[2:] = np.abs(x[2:] - 2 * x[1:-1] + x[:-2])
    c = np.cumsum(np.r_[0.0, d2 ** 2])
    i = np.arange(len(d2))
    a, b = np.clip(i - RMS_WIN // 2, 0, len(d2)), np.clip(i + RMS_WIN // 2, 0, len(d2))
    return d2 / np.maximum(np.sqrt((c[b] - c[a]) / np.maximum(1, b - a)), 1e-9)


def splices(x, lo, hi):
    r = stand_out(x)
    r[:lo] = 0
    r[hi:] = 0
    out = []
    for i in np.argsort(r)[::-1]:
        if r[i] < LIMIT:
            break
        if all(abs(i - k) > 960 for k in out):
            out.append(int(i))
    return sorted(out), r


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lib", type=Path, required=True, help="the folder with rysum_samples.json")
    ap.add_argument("--write", action="store_true", help="replace the repaired files in the library")
    ap.add_argument("--backup", type=Path, help="where the originals go before --write (required with it)")
    args = ap.parse_args()
    if args.write and args.backup is None:
        ap.error("--write needs --backup")
    meta = json.load(open(args.lib / "rysum_samples.json"))
    rng = np.random.default_rng(1)
    total = fixed = 0
    for s in meta["stops"]:
        for p in s["pipes"]:
            path = args.lib / p["file"]
            info = sf.info(path)
            x2, sr = sf.read(path, always_2d=True)
            x = x2[:, 0].astype(np.float64)
            lo, hi = p["attack_end"], min(len(x), p.get("release", len(x)))
            found, r0 = splices(x, lo, hi)
            if not found:
                continue
            y = x.copy()
            ok_all = True
            for k in found:
                total += 1
                where = "loop" if p.get("loop_start", 0) <= k < p.get("loop_end", 0) else "once"
                done = None
                # (the bridge is driven by noise of the surroundings' level: a few draws per width, then wider)
                for g in GAPS_MS:
                    half = max(2, int(g * 1e-3 * sr / 2))
                    for _ in range(4):
                        t = y.copy()
                        if not repair(t, k - half, k + half, rng):
                            continue
                        r = stand_out(t)
                        left = float(r[k - half - 4:k + half + 4].max())   # the bridge and its two seams
                        if left < AFTER:
                            y, done = t, (g, left)
                            break
                    if done:
                        break
                if done:
                    fixed += 1
                    print(f"{p['file']:28s} {k:7d} ({k / sr:6.3f} s, {where}) x{r0[k]:5.1f}  -> bridged {done[0]:.0f} ms, "
                          f"x{done[1]:.1f} left")
                else:
                    ok_all = False
                    print(f"{p['file']:28s} {k:7d} ({k / sr:6.3f} s, {where}) x{r0[k]:5.1f}  -> NOT repaired")
            if args.write and not np.array_equal(y, x):
                dst = args.backup / p["file"]
                dst.parent.mkdir(parents=True, exist_ok=True)
                if not dst.exists():
                    shutil.copy2(path, dst)
                out = x2.copy()
                out[:, 0] = y
                for c in range(1, out.shape[1]):
                    out[:, c] = x2[:, c] + (y - x)
                sf.write(path, np.clip(out, -1.0, 1.0 - 2.0 ** -15), sr, subtype=info.subtype)
            if not ok_all:
                print("   (left as it was where not repaired)")
    print(f"{fixed} of {total} splices repaired" + ("" if args.write else " (report only: --write to change the files)"))


if __name__ == "__main__":
    main()
