"""The pipes' model (rysum_model.json, model/*: scripts/analyse_pipe_model.py) made from the recorded library, brought to a
library whose pipes were evened out in loudness (scripts/loudness_normalize.py): every attack tone and every built pipe gets
its pipe's own gain, or Hybrid's attacks would jump by up to 10 dB against the recording that follows. The tones are written
as 24 bit PCM, which RysumPack takes (it packs no float files). The chiff, the breath and the puff follow the recording by
themselves.

    python scripts/model_to_library.py <recorded library with the model> <evened-out library> [--check]

--check writes nothing: how far the gains are from the level the two recordings really differ by."""
import argparse
import json
import os

import numpy as np
import soundfile as sf


def rows(path):
    """(stop id, key) -> the pipe's entry in rysum_samples.json"""
    stops = json.load(open(os.path.join(path, "rysum_samples.json"), encoding="utf8"))["stops"]
    items = stops.items() if isinstance(stops, dict) else ((s.get("id"), s) for s in stops)
    out = {}
    for sid, s in items:
        for p in (s if isinstance(s, list) else next(v for v in s.values() if isinstance(v, list) and v and "file" in v[0])):
            out[sid, p["key"]] = p
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("recorded")
    ap.add_argument("library")
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    old, new = rows(a.recorded), rows(a.library)
    model = json.load(open(os.path.join(a.recorded, "rysum_model.json"), encoding="utf8"))
    off, done, peak = [], 0, 0.0
    for sid, pipes in model["stops"].items():
        for m in pipes:
            p, q = old.get((sid, m["key"])), new.get((sid, m["key"]))
            if p is None or q is None:
                raise SystemExit(f"{sid} {m['key']}: not in both libraries")
            # (a pipe whose beginning was cut away: its model begins as much later)
            shift = p["release"] - q["release"]
            if shift < 0 or p["length"] - q["length"] != shift:
                raise SystemExit(f"{sid} {m['key']}: another cut than the model was made from")
            db = float(q.get("loudness_gain_db", 0.0)) - float(p.get("loudness_gain_db", 0.0))
            # (where both loop: the same stretch of the same tone)
            la = lb = 0
            if None not in (p["loop_start"], q["loop_start"]) and min(p["loop_start"], q["loop_start"]) >= 0:
                la, lb = max(p["loop_start"] - shift, q["loop_start"]), min(p["loop_end"] - shift, q["loop_end"])
            if lb > la:
                x = sf.read(os.path.join(a.recorded, p["file"]), always_2d=True)[0][la + shift:lb + shift]
                y = sf.read(os.path.join(a.library, q["file"]), always_2d=True)[0][la:lb]
                off.append((abs(10 * np.log10(np.mean(y ** 2) / np.mean(x ** 2)) - db), sid, m["key"]))
            g = 10 ** (db / 20)
            if isinstance(m.get("waveguide"), dict) and "gain" in m["waveguide"]:
                m["waveguide"]["gain"] *= g
            if m.get("attack_tone"):
                x, sr = sf.read(os.path.join(a.recorded, m["attack_tone"]))
                if shift > 0:
                    x = x[shift:].copy()
                    x[:48] *= np.linspace(0.0, 1.0, 48)
                    later = q["onset"] + shift - p["onset"]
                    m["attack"]["bands_db"] = m["attack"]["bands_db"][round(later / (0.01 * sr)):]
                    print(f"{sid} {m['key']}: begins {later / sr * 1000:.0f} ms later")
                peak = max(peak, float(np.abs(x * g).max()))
                if not a.check:
                    out = os.path.join(a.library, m["attack_tone"])
                    os.makedirs(os.path.dirname(out), exist_ok=True)
                    sf.write(out, x * g, sr, subtype="PCM_24")
                done += 1
    off.sort(reverse=True)
    print(f"{done} attack tones, loudest peak {20 * np.log10(peak):.1f} dBFS; gain against the recordings' real difference: "
          f"worst {off[0][0]:.2f} dB ({off[0][1]} {off[0][2]}), median {off[len(off) // 2][0]:.2f} dB")
    if peak >= 1.0:
        raise SystemExit("a tone clips: nothing more written")
    if not a.check:
        json.dump(model, open(os.path.join(a.library, "rysum_model.json"), "w", encoding="utf8"))


if __name__ == "__main__":
    main()
