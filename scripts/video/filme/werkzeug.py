"""What the films of the series "Filme fuer eine Orgel" share: a MIDI writer in seconds and the plan's file.

Each film is one script here (01_tenebrae.py ...) that composes both: compose() returns the voices (notes in
seconds) and the score for RysumVideo --score (camera, light, controls, events; plugin/tools/video/FilmScore.h).
Written together, a pipe goes out exactly where its note ends. scripts/video/make_film.py calls them, renders and
puts the film together; run alone, a film script only writes its plan to scripts/video/plans/film-NN-name.json.
Standard library only.
"""

import json
import os
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
PLANS = os.path.join(HERE, "..", "plans")
PPQ = 960

# the organ's keys, C to a'' with a short octave: MIDI notes, in the order of the pipes (index = the key)
KEYS = [36, 41, 38, 43, 40] + list(range(45, 80)) + [81]
assert len(KEYS) == 41
STOPS = {"praestant": 0, "gedackt": 1, "oktave4": 2, "oktave2": 3, "sesquialtera": 4, "mixtur": 5, "trompete": 6,
         "praestant16": 7}


def key_of(note):
    """the pipe's number (0 .. 40) of a MIDI note: the keys' order from the left, short octave and all"""
    return KEYS.index(note)


def aside(stop, notes):
    """an event that takes the pipes of these notes out of the picture (under the floor): only what sounds is seen"""
    return {"t": -1000.0, "arrange": {"stop": stop, "keys": [key_of(n) for n in notes], "at": [[1.0, 1.0, -8.0]] * len(notes)}}


def _var(n):
    out = [n & 0x7F]
    n >>= 7
    while n:
        out.insert(0, (n & 0x7F) | 0x80)
        n >>= 7
    return bytes(out)


def write_midi(path, voices):
    """voices: [(name, [(start s, end s, note, velocity)])], one track and channel each; 1 beat = 1 second"""
    chunks = []
    for ch, (name, notes) in enumerate(voices):
        ev = []
        for start, end, note, vel in notes:
            if note not in KEYS:
                raise ValueError(f"{name}: the organ has no key {note} (at {start:.2f} s)")
            on = int(round(start * PPQ))
            off = max(on + 1, int(round(end * PPQ)))
            ev.append((on, 1, bytes([0x90 | ch, note, int(vel)])))
            ev.append((off, 0, bytes([0x80 | ch, note, 0])))
        ev.sort(key=lambda e: (e[0], e[1]))
        raw = name.encode("utf-8")
        data = bytearray(b"\x00\xff\x03" + _var(len(raw)) + raw)
        data += b"\x00\xff\x51\x03" + (1_000_000).to_bytes(3, "big")
        last = 0
        for tick, _, msg in ev:
            data += _var(tick - last) + msg
            last = tick
        data += b"\x00\xff\x2f\x00"
        chunks.append(b"MTrk" + struct.pack(">I", len(data)) + bytes(data))
    with open(path, "wb") as f:
        f.write(b"MThd" + struct.pack(">IHHH", 6, 1, len(chunks), PPQ) + b"".join(chunks))


def write_plan(name, score):
    """the score as the film tool reads it; numbers rounded, one key a line"""
    def tidy(v):
        if isinstance(v, float):
            return round(v, 3)
        if isinstance(v, (list, tuple)):
            return [tidy(x) for x in v]
        if isinstance(v, dict):
            return {k: tidy(x) for k, x in v.items()}
        return v

    def flat(v):
        return json.dumps(tidy(v), ensure_ascii=False)

    lines = []
    for k, v in score.items():
        if isinstance(v, list) and v and isinstance(v[0], dict):
            body = ",\n    ".join(flat(x) for x in v)
            lines.append(f"  {json.dumps(k)}: [\n    {body}\n  ]")
        elif isinstance(v, dict):
            body = ",\n    ".join(f"{json.dumps(a)}: {flat(b)}" for a, b in v.items())
            lines.append(f"  {json.dumps(k)}: {{\n    {body}\n  }}")
        else:
            lines.append(f"  {json.dumps(k)}: {flat(v)}")
    path = os.path.normpath(os.path.join(PLANS, name + ".json"))
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("{\n" + ",\n".join(lines) + "\n}\n")
    return path


def alone(name, compose):
    """a film script run by itself: its plan written, the notes counted"""
    voices, score = compose()
    print(write_plan(name, score), "-", sum(len(n) for _, n in voices), "notes,", score["seconds"], "s")
