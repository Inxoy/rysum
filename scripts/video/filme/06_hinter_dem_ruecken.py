"""Hinter dem Ruecken (Behind You) - the camera turns, always at one speed; the pipes move only while nobody looks.

A round room, a small ostinato. Four times round. One hears behind oneself where the pipes have gone
before one sees it; each time they stand nearer. The last time round the place is empty: they turn with the camera and play on behind.
"""
import math
from werkzeug import KEYS, alone, key_of

NAME = "film-06-hinter-dem-ruecken"
TURN = 24.0                                             # seconds once round
PIPES = [45, 46, 48, 50, 52, 53, 57, 60, 64, 65, 67]     # every pipe that plays, the low ones on the left
BASS = [(50, 57), (48, 57), (46, 53), (45, 52)]
TUNE = [(65, 3), (64, 1), (60, 2), (None, 2), (67, 3), (65, 1), (64, 2), (None, 2)]
CENTRE = (9.7, 9.7, 1.6)


def ring(heading, distance, spread, height):
    """the pipes on an arc: heading in degrees (0 = along the room, + = to the left)"""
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
    where = [(0, 3.7, 62, 1.6), (0, 2.9, 74, 1.6), (0, 2.2, 90, 1.55)]
    # the others: to the middle, then up into the dome where the camera never looks (under the floor they would have to
    # go past the feet of the columns, and some stayed there)
    rest = [n for n in KEYS if n not in PIPES]
    circle = [(CENTRE[0] + 1.8 * math.cos(2 * math.pi * i / len(rest)), CENTRE[1] + 1.8 * math.sin(2 * math.pi * i / len(rest)))
              for i in range(len(rest))]
    # (in the Rotunde two places of the organ lie inside a column and their pipes would never get out: they are gathered
    # in another room, and the Rotunde is put round them before the film begins)
    events = [{"t": t, "arrange": {"stop": 1, "keys": list(range(len(KEYS))), "at": [
        [CENTRE[0] - 3.2 * math.sin(math.radians(a + i)), CENTRE[1] + 3.2 * math.cos(math.radians(a + i)), 1.2 + 0.09 * i]
        for i in range(len(KEYS))]}} for t, a in ((-38.0, 70), (-34.0, 70), (-27.0, 70))]
    events.append({"t": -30.0, "room": "Rotunde"})
    events += [{"t": t, "arrange": {"stop": 1, "keys": [key_of(n) for n in rest], "at": [[x, y, z] for x, y in circle]}}
               for t, z in ((-23.0, 3.0), (-18.0, 11.5), (-13.0, 11.5))]
    events += [{"t": t, "arrange": {"stop": 1, "keys": [key_of(n) for n in PIPES], "at": ring(*where[0])}} for t in (-14.0, -9.0, -5.0)]
    for r in range(1, len(where)):                       # (in the middle of a turn: the camera looks the other way)
        events.append({"t": lead + (r - 0.5) * TURN - 2.0, "arrange": {"stop": 1, "keys": [key_of(n) for n in PIPES], "at": ring(*where[r])}})
    # the third time they are passed; when they are exactly behind (180 degrees on) they begin to turn with the camera
    # and are never seen again: half a second is one step, a little ahead because a pipe needs time to follow
    t = lead + 2.5 * TURN
    while t <= lead + turns * TURN:
        looks = 360.0 * min(t + 0.8 - lead, turns * TURN) / TURN
        events.append({"t": t, "arrange": {"stop": 1, "keys": [key_of(n) for n in PIPES], "at": ring(looks + 180.0, 2.0, 90, 1.55)}})
        t += 0.5
    keys = []
    for i in range(turns * 24 + 1):
        a = math.radians(360.0 * i / 24)
        keys.append({"t": lead + i * TURN / 24, "eye": list(CENTRE), "at": [CENTRE[0] - 5 * math.sin(a), CENTRE[1] + 5 * math.cos(a), 1.75]})
    keys[0]["fov"] = 64
    score = {
        "title": "Hinter dem Ruecken", "room": "Roter Raum", "seconds": round(seconds, 2), "fps": 24, "dark": True, "preroll": 39,
        "fade": [2.0, 4.0], "soundFade": [0.05, 4.0],
        "voices": [{"track": "Weise", "stops": ["gedackt"]}, {"track": "Grund", "stops": ["gedackt"]}],
        "set": {"motion1": 12, "rate1": 0, "depth1": 0, "lookPipeLight": 0.6, "lookPipeHue": 0.3, "lookPipeReach": 8.0,
                "fxChestLevel": 0.08, "master": -8},
        "auto": {"exposure": [[0, 0.45]], "glow": [[0, 1.3]]},
        "shots": [{"from": 0, "ease": "linear", "keys": keys}],
        "events": events,
    }
    return [("Weise", tune), ("Grund", bass)], score


if __name__ == "__main__":
    alone(NAME, compose)
