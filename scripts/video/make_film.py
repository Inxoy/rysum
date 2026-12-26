"""Makes a film of the series "Filme fuer eine Orgel" (videos/scripts/README.md) from its script to the finished .mp4.

    py scripts/video/make_film.py 01 --draft                  # small and quick, to look at
    py scripts/video/make_film.py 01 --stills 5,30,60         # a few moments as pictures
    py scripts/video/make_film.py 01                          # 1920x1080, finished

It calls scripts/video/filme/NN_name.py (which composes the notes and the camera, light and events together), lets
RysumVideo --score render the sound and then the pictures - long films in parts, so no job runs for long -, joins the
parts, sets the loudness (one gain for the whole film, never a compressor: quiet stays quiet) and checks the result: length,
loudness, true peak, silence, clipped samples, how the sound ends. A contact sheet and a spectrogram are laid beside it.

Options: --samples <folder>, --exe <RysumVideo.exe>, --out <folder> (the finished film), --work <folder> (parts,
sound; may be deleted), --only midi|sound|picture|join, --part N (only that part of the pictures, from 1), --lufs -18,
--size 1920x1080, --part-seconds 40, --over 1.
Where the films go: --out, else <video folder>/video-renders/filme (the video folder of this computer: RYSUM_VIDEO_ROOT,
else %APPDATA%/Rysum/video-root.txt, else Documents/Rysum). Needs ffmpeg on the PATH; standard library only.
"""

import argparse
import glob
import importlib.util
import json
import math
import os
import re
import subprocess
import sys
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(HERE, "filme"))


def video_root():
    """the video folder, as the plugin and video-root.ps1 have it"""
    if os.environ.get("RYSUM_VIDEO_ROOT"):
        return os.environ["RYSUM_VIDEO_ROOT"]
    f = os.path.join(os.environ.get("APPDATA", ""), "Rysum", "video-root.txt")
    if os.path.isfile(f):
        with open(f, encoding="utf-8-sig") as h:
            line = h.readline().strip()
        if line:
            return line
    return os.path.join(os.path.expanduser("~"), "Documents", "Rysum")


def run(cmd, quiet=False):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
    if not quiet or r.returncode:
        print(r.stdout.strip())
    if r.returncode:
        sys.exit(f"failed ({r.returncode}): {' '.join(cmd[:3])} ...")
    return r.stdout


def loudness(path):
    """integrated loudness (LUFS), loudness range (LU), true peak (dBTP)"""
    out = run(["ffmpeg", "-hide_banner", "-nostats", "-i", path, "-map", "0:a", "-af", "ebur128=peak=true", "-f", "null", "-"], quiet=True)
    out = out[out.rindex("Summary:"):]
    get = lambda pat: float(re.search(pat, out).group(1))
    return get(r"I:\s+(-?[\d.]+) LUFS"), get(r"LRA:\s+(-?[\d.]+) LU"), get(r"Peak:\s+(-?[\d.]+) dBFS")


def measure(path):
    """per second: the level (dBFS) of a 24-bit wav; samples at full scale"""
    with wave.open(path, "rb") as w:
        ch, width, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        assert width == 3
        levels, full = [], 0
        while True:
            data = w.readframes(rate)
            if not data:
                break
            s = 0.0
            step = 3 * 7                                  # (every seventh sample is enough for a level)
            cnt = 0
            for i in range(0, len(data) - 2, step):
                v = int.from_bytes(data[i:i + 3], "little", signed=True)
                s += v * v
                cnt += 1
                full += abs(v) >= 8388600
            levels.append(20 * math.log10(max(1e-7, math.sqrt(s / max(1, cnt)) / 8388608)))
    return levels, full


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("film")
    ap.add_argument("--samples", default=os.environ.get("RYSUM_SAMPLES", os.path.join(REPO, "rysum-samples")))
    ap.add_argument("--exe", default=os.path.join(REPO, "plugin", "build", "RysumVideo_artefacts", "Release", "RysumVideo.exe"))
    ap.add_argument("--out")
    ap.add_argument("--work")
    ap.add_argument("--only", choices=["midi", "sound", "picture", "join"])
    ap.add_argument("--part", type=int)
    ap.add_argument("--part-seconds", type=float, default=40.0)
    ap.add_argument("--size", default="1920x1080")
    ap.add_argument("--over", type=float, default=1.0)
    ap.add_argument("--lufs", type=float, default=-18.0)
    ap.add_argument("--draft", action="store_true")
    ap.add_argument("--stills")
    a = ap.parse_args()
    if a.part is not None:
        a.only = "picture"                                  # (one part alone: joined later with --only join)

    hits = [f for f in sorted(glob.glob(os.path.join(HERE, "filme", "[0-9]*.py"))) if os.path.basename(f).startswith(a.film)]
    if not hits:
        sys.exit("no film " + a.film)
    spec = importlib.util.spec_from_file_location("film", hits[0])
    film = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(film)
    import werkzeug

    out = a.out or os.path.join(video_root(), "video-renders", "filme")
    work = os.path.join(a.work or os.path.join(out, "arbeit"), film.NAME + ("_entwurf" if a.draft else ""))
    os.makedirs(out, exist_ok=True)
    os.makedirs(work, exist_ok=True)
    size = "640x360" if a.draft else a.size
    voices, score = film.compose()
    plan = werkzeug.write_plan(film.NAME, score)
    midi = os.path.join(work, film.NAME + ".mid")
    werkzeug.write_midi(midi, voices)
    seconds = math.ceil(score["seconds"] * score["fps"]) / score["fps"]
    print(f"{score['title']}: {seconds:.1f} s, {plan}")
    if a.only == "midi":
        return
    tool = [a.exe, "--score", plan, "--midi", midi, "--samples", a.samples, "--out", work, "--name", film.NAME, "--size", size,
            "--over", str(a.over)]
    if a.stills:
        run(tool + ["--stills", a.stills])
        return
    if a.only in (None, "sound"):
        run(tool + ["--sound-only"])
    # the parts: cut where a shot begins if one begins nearby
    cuts, t = [0.0], 0.0
    starts = [s["from"] for s in score["shots"]]
    while seconds - t > 1.35 * a.part_seconds:
        want = t + a.part_seconds
        near = [s for s in starts if abs(s - want) < 0.3 * a.part_seconds]
        t = round((min(near, key=lambda s: abs(s - want)) if near else want) * score["fps"]) / score["fps"]
        cuts.append(t)
    cuts.append(seconds)
    parts = [f"{x:.4f}-{y:.4f}" for x, y in zip(cuts, cuts[1:])]
    if a.only in (None, "picture"):
        for i, p in enumerate(parts):
            if a.part in (None, i + 1):
                print(f"part {i + 1} of {len(parts)}: {p} s")
                run(tool + ["--part", p])
    if a.only not in (None, "join"):
        return

    # together: one gain for the whole sound, as loud as asked but never above -1.2 dB true peak
    wav = os.path.join(work, film.NAME + ".wav")
    i0, lra, tp = loudness(wav)
    gain = min(a.lufs - i0, -1.2 - tp)
    lst = os.path.join(work, "parts.txt")
    with open(lst, "w", encoding="utf-8") as f:
        for p in parts:
            f.write("file '" + os.path.join(work, f"{film.NAME}_{p}_film.video.mp4").replace("\\", "/") + "'\n")
    done = os.path.join(out if not a.draft else work, film.NAME + ("_entwurf" if a.draft else "") + ".mp4")
    run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "concat", "-safe", "0", "-i", lst, "-i", wav, "-map", "0:v", "-map", "1:a",
         "-c:v", "copy", "-af", f"volume={gain:.3f}dB", "-c:a", "aac", "-b:a", "320k", "-movflags", "+faststart",
         "-metadata", "title=" + score["title"], done])
    # what came of it
    i1, lra, tp = loudness(done)
    levels, full = measure(wav)
    shown = json.loads(run(["ffprobe", "-v", "error", "-show_entries", "stream=codec_type,width,height,nb_frames,duration", "-of", "json", done], quiet=True))
    print("streams:", ", ".join(f"{s['codec_type']} {s.get('width', '')}x{s.get('height', '')} {float(s['duration']):.2f} s" for s in shown["streams"]))
    print(f"loudness {i1:.1f} LUFS, range {lra:.1f} LU, true peak {tp:.1f} dBTP (gain {gain:+.1f} dB); samples at full scale {full}")
    print("level each second (dBFS):", " ".join(f"{x + gain:.0f}" for x in levels))
    rows = max(4, math.ceil(seconds / 5 / 5))
    base = os.path.join(work, film.NAME)
    run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", done, "-vf", f"fps=1/5,scale=384:-1,tile=5x{rows}:padding=4", "-frames:v", "1", base + "_bogen.png"])
    run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", wav, "-lavfi",
         "showspectrumpic=s=1600x700:legend=1:scale=log:fscale=log:start=30:stop=12000:drange=90", base + "_spektrum.png"])
    print("film:", done, "\nsheet:", base + "_bogen.png", "\nspectrum:", base + "_spektrum.png")


if __name__ == "__main__":
    main()
