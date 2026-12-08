"""Writes a small example piece for the video tool: an own eight-bar chorale in three tracks
(Melodie, Begleitung, Pedal), so a film can be made without downloading anything.

    python scripts/video/make_example_midi.py <out.mid>

Standard library only. The piece is written here for Rysum (no copyright questions); see
scripts/video/beispiel.besetzung.json for how its tracks are given to the stops.
"""

import struct
import sys

PPQ = 480
BPM = 80

# (chord tones for the left hand, bass) per half bar; the melody as (note, beats)
HARMONY = [
    ((55, 60, 64), 48), ((55, 59, 62), 47),   # C   G/B
    ((57, 60, 64), 45), ((57, 60, 65), 41),   # Am  F
    ((57, 62, 65), 50), ((55, 59, 62), 43),   # Dm  G
    ((55, 60, 64), 48), ((55, 60, 64), 48),   # C
    ((57, 60, 65), 41), ((55, 60, 64), 40),   # F   C/E
    ((57, 62, 65), 38), ((55, 59, 62), 43),   # Dm  G
    ((57, 60, 65), 41), ((55, 59, 62), 43),   # F   G
    ((55, 60, 64), 36), ((55, 60, 64), 36),   # C
]
MELODY = [
    (76, 1), (77, 1), (79, 2),
    (76, 2), (77, 2),
    (77, 1), (76, 1), (74, 2),
    (72, 4),
    (69, 1), (72, 1), (76, 1), (79, 1),
    (77, 2), (74, 2),
    (72, 1), (69, 1), (71, 2),
    (72, 4),
]


def var_len(n):
    out = [n & 0x7F]
    n >>= 7
    while n:
        out.insert(0, (n & 0x7F) | 0x80)
        n >>= 7
    return bytes(out)


def track(name, notes, channel, tempo=False):
    """notes: (start beat, length in beats, midi note, velocity)"""
    ev = []
    for start, length, note, vel in notes:
        on = int(round(start * PPQ))
        off = int(round((start + length) * PPQ)) - 24  # (a little air between repeated notes)
        ev.append((on, 1, bytes([0x90 | channel, note, vel])))
        ev.append((off, 0, bytes([0x80 | channel, note, 0])))
    ev.sort(key=lambda e: (e[0], e[1]))
    data = bytearray()
    data += b"\x00\xff\x03" + var_len(len(name)) + name.encode("ascii")
    if tempo:
        us = int(60_000_000 / BPM)
        data += b"\x00\xff\x51\x03" + us.to_bytes(3, "big")
        data += b"\x00\xff\x58\x04\x04\x02\x18\x08"
    last = 0
    for tick, _, msg in ev:
        data += var_len(tick - last) + msg
        last = tick
    data += b"\x00\xff\x2f\x00"
    return b"MTrk" + struct.pack(">I", len(data)) + bytes(data)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "rysum_beispiel.mid"
    melody, t = [], 0.0
    for note, beats in MELODY:
        melody.append((t, beats, note, 96))
        t += beats
    chords, bass = [], []
    for i, (tones, b) in enumerate(HARMONY):
        for n in tones:
            chords.append((i * 2.0, 2.0, n, 80))
        bass.append((i * 2.0, 2.0, b, 90))
    tracks = [
        track("Melodie", melody, 0, tempo=True),
        track("Begleitung", chords, 1),
        track("Pedal", bass, 2),
    ]
    with open(out, "wb") as f:
        f.write(b"MThd" + struct.pack(">IHHH", 6, 1, len(tracks), PPQ))
        for tr in tracks:
            f.write(tr)
    print("wrote", out)


if __name__ == "__main__":
    main()
