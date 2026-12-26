"""Hinter dem Ruecken (Behind You) - the camera turns, always at one speed; the pipes move only while nobody looks.

A room full of curtains, a small ostinato. Four times round. One hears behind oneself where the pipes have gone
before one sees it; each time they stand nearer. The last time round the place is empty and they play on behind.
"""
import math
from werkzeug import KEYS, alone, aside, key_of

NAME = "film-06-hinter-dem-ruecken"
TURN = 24.0                                             # seconds once round
PIPES = [50, 57, 60, 64, 65, 67, 69, 72]                # d a c' e' f' g' a' c''
BASS = [(50, 57), (48, 57), (46, 53), (45, 52)]
TUNE = [(65, 3), (64, 1), (60, 2), (None, 2), (67, 3), (65, 1), (64, 2), (None, 2)]
CENTRE = (9.7, 9.7, 1.6)


def ring(heading, distance, spread, height):
    """the eight pipes on an arc: heading in degrees (0 = along the room, + = to the left)"""
    out = []
    for i in range(len(PIPES)):
        a = math.radians(heading + spread * (i / (len(PIPES) - 1) - 0.5))
        out.append([CENTRE[0] - distance * math.sin(a), CENTRE[1] + distance * math.cos(a), height])
    return out


def compose():
    lead, turns = 3.0, 4
    beat = TURN / 24.0
    tune, bass = [], []
    for r in range(turns):
        for half in range(2):
            t = lead + r * TURN + half * TURN / 2
            for i in range(2):
                b = BASS[(2 * half + i)]
                for n in b:
                    bass.append((t + i * 6 * beat, t + i * 6 * beat + 5.2 * beat, n, 74))
            t += beat
            for n, d in TUNE[4 * half:4 * half + 4]:
                if n:
                    tune.append((t, t + d * beat * 1.3 - 0.1, n, 88))
                t += d * beat * 1.3
    seconds = lead + turns * TURN + 8.0
    where = [(0, 4.4, 60, 1.6), (0, 3.4, 70, 1.6), (0, 2.5, 90, 1.6), (180, 1.8, 120, 1.6)]
    events = [aside(1, [n for n in KEYS if n not in PIPES]), {"t": -5.5, "arrange": {"stop": 1, "keys": [key_of(n) for n in PIPES], "at": ring(*where[0])}}]
    for r in range(1, turns):                           # (in the middle of a turn: the camera looks the other way)
        events.append({"t": lead + (r - 0.5) * TURN - 2.0, "arrange": {"stop": 1, "keys": [key_of(n) for n in PIPES], "at": ring(*where[r])}})
    keys = []
    for i in range(turns * 24 + 1):
        a = math.radians(360.0 * i / 24)
        keys.append({"t": lead + i * TURN / 24, "eye": list(CENTRE), "at": [CENTRE[0] - 5 * math.sin(a), CENTRE[1] + 5 * math.cos(a), 1.75]})
    keys[0]["fov"] = 64
    score = {
        "title": "Hinter dem Ruecken", "room": "Rotunde", "seconds": round(seconds, 2), "fps": 24, "preroll": 6,
        "fade": [2.0, 4.0], "soundFade": [0.05, 4.0],
        "voices": [{"track": "Weise", "stops": ["gedackt"]}, {"track": "Grund", "stops": ["gedackt"]}],
        "set": {"motion1": 12, "rate1": 0, "depth1": 0, "master": -8},
        "shots": [{"from": 0, "ease": "linear", "keys": keys}],
        "events": events,
    }
    return [("Weise", tune), ("Grund", bass)], score


if __name__ == "__main__":
    alone(NAME, compose)
