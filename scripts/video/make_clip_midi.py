"""Writes the MIDI file of one clip of an edit plan (scripts/video/plans/*.json) for RysumVideo.

    py scripts/video/make_clip_midi.py <spec.json> <out.mid>

The spec is the "midi" object of a clip in an edit plan, for example

    {"bpm": 60, "tracks": [
        {"name": "Akkord", "chords": [[[48, 55, 60, 64, 67], 8]], "vel": 90},
        {"name": "Linie",  "line": [[72, 1], [74, 1], [76, 2], [null, 1], [79, 3]]},
        {"name": "Funken", "arp": [[[60, 64, 67, 72], 4]], "step": 0.25, "start": 2}
    ]}

or {"gen": "beispiel"} for the little chorale of make_example_midi.py (an own piece, no download).

Per track: "chords" holds [[notes], beats] (all notes of a chord together), "line" holds [note, beats]
(null = a rest), "arp" holds [[notes], beats] played one after the other every "step" beats, "notes"
holds raw [start beat, beats, note, velocity]. "start" (beats) moves the whole track, "vel" is the
velocity (default 90). "preroll" (seconds, set by assemble-video.ps1) moves every note later. The note-on times (seconds)
are written beside the file as <out.mid>.onsets.json. Standard library only; the files belong outside the repository.
"""

import json
import os
import struct
import sys

PPQ = 480


def var_len(n):
    out = [n & 0x7F]
    n >>= 7
    while n:
        out.insert(0, (n & 0x7F) | 0x80)
        n >>= 7
    return bytes(out)


def track_chunk(name, notes, channel, bpm=None):
    """notes: (start beat, length in beats, midi note, velocity)"""
    ev = []
    for start, length, note, vel in notes:
        on = int(round(start * PPQ))
        off = max(on + 1, int(round((start + length) * PPQ)) - 12)
        ev.append((on, 1, bytes([0x90 | channel, note, vel])))
        ev.append((off, 0, bytes([0x80 | channel, note, 0])))
    ev.sort(key=lambda e: (e[0], e[1]))
    data = bytearray()
    raw = name.encode("utf-8")
    data += b"\x00\xff\x03" + var_len(len(raw)) + raw
    if bpm:
        us = int(60_000_000 / bpm)
        data += b"\x00\xff\x51\x03" + us.to_bytes(3, "big")
        data += b"\x00\xff\x58\x04\x04\x02\x18\x08"
    last = 0
    for tick, _, msg in ev:
        data += var_len(tick - last) + msg
        last = tick
    data += b"\x00\xff\x2f\x00"
    return b"MTrk" + struct.pack(">I", len(data)) + bytes(data)


def notes_of(t):
    vel = int(t.get("vel", 90))
    at = float(t.get("start", 0))
    out = []
    if "notes" in t:
        out += [(at + s, l, int(n), int(v)) for s, l, n, v in t["notes"]]
    if "chords" in t:
        x = at
        for chord, beats in t["chords"]:
            out += [(x, beats, int(n), vel) for n in chord]
            x += beats
    if "line" in t:
        x = at
        for n, beats in t["line"]:
            if n is not None:
                out.append((x, beats, int(n), vel))
            x += beats
    if "arp" in t:
        step = float(t.get("step", 0.25))
        x = at
        for chord, beats in t["arp"]:
            k, y = 0, x
            while y < x + beats - 1e-6:
                out.append((y, step, int(chord[k % len(chord)]), vel))
                k += 1
                y += step
            x += beats
    return out


def example_tracks():
    here = os.path.dirname(os.path.abspath(__file__))
    sys.path.insert(0, here)
    import make_example_midi as ex  # the chorale, written for Rysum

    melody, t = [], 0.0
    for note, beats in ex.MELODY:
        melody.append((t, beats, note, 96))
        t += beats
    chords, bass = [], []
    for i, (tones, b) in enumerate(ex.HARMONY):
        chords += [(i * 2.0, 2.0, n, 80) for n in tones]
        bass.append((i * 2.0, 2.0, b, 90))
    return ex.BPM, [("Melodie", melody), ("Begleitung", chords), ("Pedal", bass)]


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(2)
    with open(sys.argv[1], encoding="utf-8") as f:
        spec = json.load(f)
    if spec.get("gen") == "beispiel":
        bpm, tracks = example_tracks()
    elif spec.get("gen"):
        sys.exit("unknown gen: " + str(spec["gen"]))
    else:
        bpm = float(spec.get("bpm", 60))
        tracks = [(t.get("name", "Spur %d" % (i + 1)), notes_of(t)) for i, t in enumerate(spec["tracks"])]
    # "preroll": seconds of silence before the first note (the film's light settles in them)
    shift = float(spec.get("preroll", 0)) * bpm / 60.0
    if shift:
        tracks = [(name, [(s + shift, l, n, v) for s, l, n, v in notes]) for name, notes in tracks]
    chunks = [track_chunk(name, notes, i % 16, bpm if i == 0 else None) for i, (name, notes) in enumerate(tracks)]
    with open(sys.argv[2], "wb") as f:
        f.write(b"MThd" + struct.pack(">IHHH", 6, 1, len(chunks), PPQ))
        for c in chunks:
            f.write(c)
    # the note-on times in seconds (for effects that land on the attacks), beside the file
    ons = sorted({round(s * 60.0 / bpm, 4) for _, notes in tracks for s, _, _, _ in notes})
    with open(sys.argv[2] + ".onsets.json", "w") as f:
        json.dump(ons, f)
    print("wrote", sys.argv[2])


if __name__ == "__main__":
    main()
