"""Digital-artifact effects for the films, used by assemble-video.ps1 on short segments of a film.
Standard library and ffmpeg only; every effect is deterministic (a seed, no clock).

    py glitch.py mosh      <in> <out> --fps 30 [--cuts 12,40] [--bloom 20:8] [--q 4]
    py glitch.py pixelsort <in> <out> --fps 30 [--dir v|h] [--lo 0.25] [--hi 0.85] [--scale 0.5] [--tint 0.2] [--seed 1]
    py glitch.py onsets    <file.mid> <out.json>

mosh: the segment is encoded as MPEG-4 part 2 (no B-frames, one key frame at the start and one at each
  --cuts frame), then the key frames at the cuts are removed: the next shot's motion is drawn onto the
  last picture of the one before (the classic datamosh). --bloom k:n repeats the P-frame at frame k n
  times: its motion is applied again and again, so the picture smears ("bloom"). The frame count stays.
pixelsort: within every column (v) or row (h), runs of pixels whose brightness lies between lo and hi
  are sorted by brightness; the threshold breathes over the segment. Sorted pixels are pulled towards the
  rubric red by --tint. Worked at --scale of the size and scaled back without smoothing (blocky, on
  purpose).
onsets: the note-on times (seconds) of a MIDI file, tempo changes included, as JSON.
"""

import argparse
import json
import random
import struct
import subprocess
import sys

RUBRIC = (0xA8, 0x44, 0x2E)


def probe(path):
    out = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-count_frames",
                          "-show_entries", "stream=width,height,nb_read_frames", "-of", "json", path],
                         capture_output=True, text=True, check=True).stdout
    s = json.loads(out)["streams"][0]
    return int(s["width"]), int(s["height"]), int(s["nb_read_frames"])


def encode_args(fps, out):
    return ["-r", str(fps), "-c:v", "libx264", "-preset", "veryfast", "-crf", "12", "-pix_fmt", "yuv420p",
            "-threads", "1", "-an", out]


# ---------------------------------------------------------------------------------------------------------
def mosh(a):
    w, h, n = probe(a.inp)
    cuts = [int(c) for c in a.cuts.split(",") if c.strip()] if a.cuts else []
    kf = "expr:" + "+".join(["eq(n,0)"] + ["eq(n,%d)" % c for c in cuts])
    m4v = a.out + ".m4v"
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", a.inp, "-an", "-c:v", "mpeg4",
                    "-q:v", str(a.q), "-bf", "0", "-g", "100000", "-sc_threshold", "1000000000",
                    "-force_key_frames", kf, "-threads", "1", "-f", "m4v", m4v], check=True)
    data = open(m4v, "rb").read()
    marks = []
    i = data.find(b"\x00\x00\x01\xb6")
    while i >= 0:
        marks.append(i)
        i = data.find(b"\x00\x00\x01\xb6", i + 4)
    head = data[: marks[0]]
    vops = [data[marks[k]: marks[k + 1] if k + 1 < len(marks) else len(data)] for k in range(len(marks))]
    kind = lambda v: (v[4] >> 6) & 3  # 0 = I, 1 = P
    # the key frames at the cuts: replaced by the P-frame after them (the count stays)
    for c in cuts:
        if 0 < c < len(vops) and kind(vops[c]) == 0:
            nxt = c + 1
            while nxt < len(vops) and kind(vops[nxt]) != 1:
                nxt += 1
            if nxt < len(vops):
                vops[c] = vops[nxt]
    if a.bloom:
        for spec in a.bloom.split(","):
            k, m = (int(x) for x in spec.split(":"))
            if 0 < k < len(vops) and kind(vops[k]) == 1:
                for j in range(k + 1, min(len(vops), k + 1 + m)):
                    vops[j] = vops[k]
    open(m4v, "wb").write(head + b"".join(vops))
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-fflags", "+genpts", "-r", str(a.fps),
                    "-f", "m4v", "-i", m4v, "-vf", "scale=%d:%d,tpad=stop=-1:stop_mode=clone" % (w, h),
                    "-frames:v", str(n)] + encode_args(a.fps, a.out), check=True)


# ---------------------------------------------------------------------------------------------------------
def pixelsort(a):
    w, h, n = probe(a.inp)
    sw, sh = max(2, int(w * a.scale) // 2 * 2), max(2, int(h * a.scale) // 2 * 2)
    vf = "scale=%d:%d:flags=area" % (sw, sh)
    if a.dir == "v":
        vf += ",transpose=1"
        rw, rh = sh, sw
    else:
        rw, rh = sw, sh
    dec = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", a.inp, "-vf", vf,
                            "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], stdout=subprocess.PIPE)
    back = ("transpose=2," if a.dir == "v" else "") + "scale=%d:%d:flags=neighbor" % (w, h)
    enc = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo",
                            "-pix_fmt", "rgb24", "-s", "%dx%d" % (rw, rh), "-r", str(a.fps), "-i", "-",
                            "-vf", back] + encode_args(a.fps, a.out), stdin=subprocess.PIPE)
    rnd = random.Random(a.seed)
    size = rw * rh * 3
    t = a.tint
    tr, tg, tb = RUBRIC
    f = 0
    while True:
        buf = dec.stdout.read(size)
        if len(buf) < size:
            break
        # the threshold breathes: wide open in the middle of the segment, a little jitter per frame
        u = f / max(1, n - 1)
        open_ = 4 * u * (1 - u)
        lo = int(255 * (a.lo + (1 - open_) * 0.5 + rnd.uniform(-0.03, 0.03)))
        hi = int(255 * a.hi)
        out = bytearray(buf)
        for y in range(rh):
            row = y * rw * 3
            lum = [(buf[row + 3 * x] * 3 + buf[row + 3 * x + 1] * 6 + buf[row + 3 * x + 2]) // 10 for x in range(rw)]
            x = 0
            while x < rw:
                if lo <= lum[x] <= hi:
                    s = x
                    while x < rw and lo <= lum[x] <= hi:
                        x += 1
                    if x - s > 2:
                        px = sorted((lum[i], buf[row + 3 * i], buf[row + 3 * i + 1], buf[row + 3 * i + 2]) for i in range(s, x))
                        o = row + 3 * s
                        for _, r, g, b in px:
                            out[o] = int(r + (tr - r) * t)
                            out[o + 1] = int(g + (tg - g) * t)
                            out[o + 2] = int(b + (tb - b) * t)
                            o += 3
                else:
                    x += 1
        enc.stdin.write(out)
        f += 1
    enc.stdin.close()
    enc.wait()
    dec.wait()
    if enc.returncode != 0:
        sys.exit("pixelsort: encoder failed")


# ---------------------------------------------------------------------------------------------------------
def var_len(d, i):
    v = 0
    while True:
        b = d[i]
        i += 1
        v = (v << 7) | (b & 0x7F)
        if not b & 0x80:
            return v, i


def onsets(a):
    d = open(a.inp, "rb").read()
    _, _, ntrk, ppq = struct.unpack(">IHHH", d[4:14])
    i, events = 14, []  # (tick, kind, value)
    for _ in range(ntrk):
        ln = struct.unpack(">I", d[i + 4: i + 8])[0]
        j, end, tick, status = i + 8, i + 8 + ln, 0, 0
        while j < end:
            dt, j = var_len(d, j)
            tick += dt
            b = d[j]
            if b == 0xFF:
                typ = d[j + 1]
                l, k = var_len(d, j + 2)
                if typ == 0x51:
                    events.append((tick, 0, int.from_bytes(d[k: k + 3], "big")))
                j = k + l
                continue
            if b in (0xF0, 0xF7):
                l, k = var_len(d, j + 1)
                j = k + l
                continue
            if b & 0x80:
                status = b
                j += 1
            hi = status & 0xF0
            if hi in (0xC0, 0xD0):
                j += 1
            else:
                if hi == 0x90 and d[j + 1] > 0:
                    events.append((tick, 1, d[j]))
                j += 2
        i = end
    events.sort(key=lambda e: (e[0], e[1]))
    us, last, sec, out = 500000, 0, 0.0, []
    for tick, kind, val in events:
        sec += (tick - last) * us / 1e6 / ppq
        last = tick
        if kind == 0:
            us = val
        else:
            out.append(round(sec, 4))
    json.dump(sorted(set(out)), open(a.out, "w"))


def main():
    p = argparse.ArgumentParser()
    sp = p.add_subparsers(dest="cmd", required=True)
    m = sp.add_parser("mosh")
    m.add_argument("inp"); m.add_argument("out")
    m.add_argument("--fps", type=int, default=30); m.add_argument("--cuts", default="")
    m.add_argument("--bloom", default=""); m.add_argument("--q", type=int, default=4)
    s = sp.add_parser("pixelsort")
    s.add_argument("inp"); s.add_argument("out")
    s.add_argument("--fps", type=int, default=30); s.add_argument("--dir", default="v")
    s.add_argument("--lo", type=float, default=0.25); s.add_argument("--hi", type=float, default=0.85)
    s.add_argument("--scale", type=float, default=0.5); s.add_argument("--tint", type=float, default=0.2)
    s.add_argument("--seed", type=int, default=1)
    o = sp.add_parser("onsets")
    o.add_argument("inp"); o.add_argument("out")
    a = p.parse_args()
    {"mosh": mosh, "pixelsort": pixelsort, "onsets": onsets}[a.cmd](a)


if __name__ == "__main__":
    main()
