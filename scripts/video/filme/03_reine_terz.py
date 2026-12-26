"""Reine Terz (Pure Third) - a chord that beats comes to rest while the sun finds the window.

One shot. The first chord and the last are the same D major: at first in equal temperament, its thirds beating, in
the dark before dawn; at the end pure, still, in full light. Between them the notes are drawn towards each other a
little more with every chord (Reinheit), as the hour goes on.
"""
from werkzeug import alone

NAME = "film-03-reine-terz"
# (seconds, notes): common notes are held over
CHORDS = [(21.0, [38, 45, 50, 54, 57, 62, 66]),        # D, note after note from below
          (11.0, [38, 50, 55, 59, 62, 67]),            # G over D
          (10.0, [38, 50, 55, 59, 64, 71]),            # e7 over D
          (10.5, [45, 52, 57, 61, 64, 69]),            # A
          (9.5, [47, 54, 59, 62, 66, 74]),             # b
          (10.5, [43, 50, 55, 59, 62, 67, 74]),        # G
          (6.0, [45, 50, 57, 62, 64, 69, 76]),         # A, the fourth held
          (6.5, [45, 52, 57, 61, 64, 69, 76]),         # A
          (20.0, [38, 45, 50, 54, 57, 62, 66, 69, 74, 78])]  # D


def compose():
    t0, notes, bass = 4.0, [], []
    held, t = {}, t0
    for i, (d, chord) in enumerate(CHORDS):
        for n in list(held):
            if n not in chord:
                notes.append((held.pop(n), t - 0.04, n, 88))
        for j, n in enumerate(sorted(chord)):
            if n not in held:
                held[n] = t + (2.3 * j if i == 0 else 0.10 * j if i < len(CHORDS) - 1 else 0.22 * j)
        if i >= 5:
            bass.append((t, t + d - (0.05 if i < len(CHORDS) - 1 else 0.0), sorted(chord)[0], 88))
        t += d
    last = t
    notes += [(s, last, n, 88) for n, s in held.items()]
    notes.sort()
    seconds = last + 9.0
    final = last - CHORDS[-1][0]
    score = {
        "title": "Reine Terz", "room": "Kathedrale", "seconds": round(seconds, 2), "fps": 24, "preroll": 4,
        "fade": [5.0, 6.0], "soundFade": [0.05, 5.0], "ears": "fixed",
        "voices": [{"track": "Manual", "stops": ["praestant", "gedackt"]}, {"track": "Pedal", "stops": ["praestant16"]}],
        "set": {"lookDay": 1, "lookRays": 0.8, "lookDust": 0.0, "lookFog": 0.0, "temperament": 6,
                "lvPureTime": 3.5, "fxChestLevel": 0.08, "master": -12},
        "auto": {"exposure": [[0, 0.22], [final, 0.16]], "glow": [[0, 0.45]], "air": [[0, 0.08]], "lvPure": [[0, 0], [t0 + 30, 0], [final + 1, 1]],
                 "lookHour": [[0, 5.6], [final + 4, 6.5], [seconds, 6.6, "linear"]]},
        "shots": [{"from": 0, "ease": "smooth", "keys": [
            {"t": 0, "eye": [19.8, 22.5, 1.7], "at": [19.8, 60, 9.0], "fov": 62},
            {"t": seconds, "eye": [19.8, 28.0, 3.4], "at": [19.8, 60, 10.5], "fov": 62}]}],
    }
    return [("Manual", notes), ("Pedal", bass)], score


if __name__ == "__main__":
    alone(NAME, compose)
