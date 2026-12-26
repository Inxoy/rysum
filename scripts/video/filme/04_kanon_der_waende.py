"""Kanon der Waende (Canon of the Walls) - three voices follow one another as the echoes follow each voice.

Seen in the Klangfeld: every note sends out its front, the walls answer it later and from elsewhere, the next voice
answers it later and from elsewhere. In the end the canon stops and the walls have the last word.
"""
from werkzeug import alone

NAME = "film-04-kanon-der-waende"
STEP = 1.7                                              # half a cell; a cell: two notes over one harmony
# d minor, C, B flat, A: every phrase fits every other (the harmonies repeat at the distance of the canon)
PHRASES = [
    [(69, 2), (67, 2), (65, 1), (67, 1), (64, 2)],
    [(77, 2), (76, 2), (74, 1), (76, 1), (73, 2)],
    [(62, 1), (65, 1), (67, 1), (64, 1), (62, 1), (58, 1), (57, 1), (61, 1)],
    [(74, 1), (69, 1), (72, 1), (67, 1), (70, 1), (74, 1), (69, 1), (64, 1)],
    [(81, 1), (77, 1), (79, 1), (76, 1), (77, 1), (74, 1), (76, 2)],
    [(65, 2), (64, 2), (62, 2), (61, 2)],
]
DISTANCE = 8 * STEP                                     # a voice waits one phrase


def compose():
    voices = []
    for v, vel in enumerate((92, 86, 86)):
        t = 2.5 + v * DISTANCE
        line = []
        for p in PHRASES[:len(PHRASES) - v]:            # (they end together, each a phrase shorter)
            for n, steps in p:
                line.append((t, t + steps * STEP - 0.25, n - (12 if v == 2 else 0), vel))
                t += steps * STEP
        line.append((t, t + 5.0, (74, 69, 50)[v], vel))
        voices.append(line)
    end = 2.5 + len(PHRASES) * DISTANCE + 5.0
    seconds = end + 7.0
    score = {
        "title": "Kanon der Waende", "seconds": round(seconds, 2), "fps": 24, "preroll": 2,
        "fade": [2.0, 4.0], "soundFade": [0.05, 4.0], "ears": "fixed", "room": "Kapelle",
        "voices": [{"track": "Dux", "stops": ["gedackt"]}, {"track": "Comes", "stops": ["praestant"]},
                   {"track": "Tertius", "stops": ["trompete"]}],
        "set": {"fieldMono": 0.85, "fieldColour": 0.0, "fieldTrails": 0.55, "fieldGrain": 0.4, "fieldShells": 1.0,
                "fieldEcho": 0.8, "fieldWaves": 0.8, "fieldDrift": 0.0, "fxChestLevel": 0.05, "master": -10},
        "auto": {"exposure": [[0, 5], [68, 5], [90, 10]], "fieldSlow": [[0, 0.62], [end, 0.62], [seconds, 0.95]]},
        "shots": [{"from": 0, "look": "field", "ease": "smooth", "keys": [
            {"t": 0, "eye": [6, -9.0, 13.0], "at": [6, 11, 2.5], "fov": 58},
            {"t": seconds * 0.6, "eye": [16, -3.0, 9.0], "at": [6, 12, 3.0], "fov": 58},
            {"t": seconds, "eye": [9.5, -1.0, 3.4], "at": [6, 8, 2.6], "fov": 62}]}],
    }
    return [("Dux", voices[0]), ("Comes", voices[1]), ("Tertius", voices[2])], score


if __name__ == "__main__":
    alone(NAME, compose)
