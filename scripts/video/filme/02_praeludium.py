"""Praeludium - J. S. Bach, Praeludium C-Dur BWV 846 (1722, public domain). The harmony is a shape in the room.

The pipes stand on a helix: once round is an octave, so the same chord always has the same shape and a modulation is
a turn. Every arpeggio runs up it as light.
"""
import math
from werkzeug import KEYS, alone, key_of

NAME = "film-02-praeludium"
# bass, tenor and three upper notes of every bar (a' = 69); bars 22 and 23 have their bass an octave higher: the short
# octave has no F sharp and no G sharp
BARS = [
    (60, 64, 67, 72, 76), (60, 62, 69, 74, 77), (59, 62, 67, 74, 77), (60, 64, 67, 72, 76), (60, 64, 69, 76, 81),
    (60, 62, 66, 69, 74), (59, 62, 67, 74, 79), (59, 60, 64, 67, 72), (57, 60, 64, 67, 72), (50, 57, 62, 66, 72),
    (55, 59, 62, 67, 71), (55, 58, 64, 67, 73), (53, 57, 62, 69, 74), (53, 56, 62, 65, 71), (52, 55, 60, 67, 72),
    (52, 53, 57, 60, 65), (50, 53, 57, 60, 65), (43, 50, 55, 59, 65), (48, 52, 55, 60, 64), (48, 55, 58, 60, 64),
    (41, 53, 57, 60, 64), (54, 48, 57, 60, 63), (56, 53, 59, 60, 62), (43, 53, 55, 59, 62), (43, 52, 55, 60, 64),
    (43, 50, 55, 60, 65), (43, 50, 55, 59, 65), (43, 51, 57, 60, 66), (43, 52, 55, 60, 67), (43, 50, 55, 60, 65),
    (43, 50, 55, 59, 65), (36, 48, 55, 58, 64)]
END = [(36, 48, [53, 57, 60, 65, 60, 57, 60, 57, 53, 57, 53, 50, 53, 50]),
       (36, 47, [67, 71, 74, 77, 74, 71, 74, 71, 67, 71, 62, 65, 64, 62])]


def places(centre, radius, foot, rise):
    """key -> place: thirty degrees a semitone, 'rise' metres an octave"""
    at = {}
    for n in KEYS:
        a = math.radians(30 * (n - 60)) - math.pi / 2
        at[n] = [centre[0] + radius * math.cos(a), centre[1] + radius * math.sin(a), foot + rise * (n - 36) / 12]
    return at


def tempo(bar):
    """seconds of a bar: a slow walk that leans on the two dissonant bars and widens towards the end"""
    base = 2.55
    lean = {13: 1.08, 21: 1.08, 22: 1.22, 23: 1.05, 27: 1.06, 31: 1.12, 32: 1.22, 33: 1.42}
    return base * lean.get(bar, 1.0)


def compose():
    t, notes, pedal = 3.0, [], []
    for b, bar in enumerate(BARS):
        d = tempo(b) / 16
        for half in (0, 8):
            s = t + half * d
            end = s + 8 * d
            notes.append((s, end - 0.02, bar[0], 92))
            notes.append((s + d, end - 0.02, bar[1], 84))
            for r in (2, 5):
                for i in range(3):
                    a = s + (r + i) * d
                    notes.append((a, min(a + 2.6 * d, end - 0.02), bar[2 + i], 78 + 3 * i))
        t += tempo(b)
    for b, (bass, tenor, run) in enumerate(END):
        d = tempo(32 + b) / 16
        notes.append((t, t + 16 * d - 0.02, bass, 92))
        notes.append((t + d, t + 16 * d - 0.02, tenor, 84))
        for i, n in enumerate(run):
            slow = 1.0
            a = t + (2 + i) * d * slow
            notes.append((a, a + 1.7 * d, n, 80))
        t += 16 * d
    last = t
    for i, n in enumerate((36, 48, 64, 67, 72)):
        notes.append((t + 0.09 * i, t + 7.5, n, 90))
    # (a note struck again must be let go first)
    notes.sort()
    clean = []
    for i, (a, e, n, v) in enumerate(notes):
        nxt = min((x[0] for x in notes[i + 1:] if x[2] == n), default=1e9)
        clean.append((a, min(e, nxt - 0.03), n, v))
    seconds = last + 7.5 + 7.5
    c = (9.7, 9.7)                                      # (the middle of the Rotunde)
    at = places(c, 2.5, 0.35, 1.7)
    # the camera: half a round inside the ring of columns, then in between two bass pipes, and up
    keys, steps = [], 60
    soft = lambda x: (lambda u: u * u * u * (u * (6 * u - 15) + 10))(min(1.0, max(0.0, x)))
    for i in range(steps + 1):
        u = i / steps
        a = math.radians(120 + 180 * (0.35 * u / 0.74 + 0.65 * soft(u / 0.74) if u < 0.74 else 1.0))
        go = soft((u - 0.66) / 0.31)
        r = 4.75 - 4.3 * go
        keys.append({"t": seconds * u, "eye": [c[0] + r * math.cos(a), c[1] + r * math.sin(a), 1.7 + 0.7 * soft(u / 0.6) - 1.3 * go],
                     "at": [c[0], c[1], 3.9 + 0.5 * soft(u / 0.6) + 5.0 * go], "fov": 70 + 8 * go})
    score = {
        "title": "Praeludium", "room": "Rotunde", "seconds": round(seconds, 2), "fps": 24, "dark": True, "preroll": 14,
        "fade": [2.5, 5.0], "soundFade": [0.05, 5.0],
        "voices": [{"track": "Praeludium", "stops": ["praestant"]}],
        "set": {"motion0": 12, "rate0": 0, "depth0": 0, "lookPipeLight": 0.7, "lookPipeHue": 0.25, "lookPipeReach": 6.0,
                "fxChestLevel": 0.08, "master": -8},
        "auto": {"exposure": [[0, 0.17]], "glow": [[0, 0.9]]},
        "shots": [{"from": 0, "ease": "glide", "keys": keys}],
        "events": [{"t": -13.0, "arrange": {"stop": 0, "keys": [key_of(n) for n in at], "at": list(at.values())}}],
    }
    return [("Praeludium", clean)], score


if __name__ == "__main__":
    alone(NAME, compose)
