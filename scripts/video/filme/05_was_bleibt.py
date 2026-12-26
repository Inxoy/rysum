"""Was bleibt (What Stays) - the organ stands still and the world around it changes, always on a resolution.

A chain of suspensions: a held note grates against a new bass and gives way by a step. At that step, and only there,
the room becomes another. The picture keeps the pipes where they were in the frame.
"""
from werkzeug import alone

NAME = "film-05-was-bleibt"
ROOMS = ["Kapelle", "Kreuzgang", "Krypta", "Rotunde", "Hallenkirche", "Kathedrale", "Kapelle"]
LIGHT = {"Kapelle": 0.26, "Kreuzgang": 0.3, "Krypta": 0.32, "Rotunde": 0.27, "Hallenkirche": 0.24, "Kathedrale": 0.15}
# bass, tenor, alto, and the soprano's suspension -> resolution: sevenths that give way to sixths over a falling bass
LINKS = [(50, 57, 65, 74, 74), (52, 55, 64, 74, 72), (50, 53, 65, 72, 71), (48, 55, 64, 71, 69), (47, 50, 62, 69, 67),
         (45, 57, 60, 67, 65), (43, 50, 59, 65, 64)]
CODA = [(45, 57, 61, 64, 4.5), (38, 53, 57, 62, 9.0)]   # the only full close, in the room where it began
HOLD, GIVE = 5.0, 6.0


def compose():
    t, cuts = 2.0, []
    line = {k: [] for k in ("Sopran", "Alt", "Tenor", "Bass")}   # (start, end, note), a repeated note held over

    def add(k, a, e, n):
        if line[k] and line[k][-1][2] == n and abs(line[k][-1][1] - a) < 1e-6:
            line[k][-1] = (line[k][-1][0], e, n)
        else:
            line[k].append((a, e, n))

    for i, (b, te, al, tied, res) in enumerate(LINKS):
        m, e = t + HOLD, t + HOLD + GIVE
        for k, n in (("Bass", b), ("Tenor", te), ("Alt", al)):
            add(k, t, e, n)
        add("Sopran", t, m, tied)
        add("Sopran", m, e, res)
        if i:
            cuts.append((m, ROOMS[i]))
        t = e
    for b, te, al, so, d in CODA:
        for k, n in (("Bass", b), ("Tenor", te), ("Alt", al), ("Sopran", so)):
            add(k, t, t + d, n)
        t += d
    voices = {k: [(a, e - 0.04, n, 88) for a, e, n in v] for k, v in line.items()}
    seconds = t + 8.0
    eye, at = [0.0, 5.2, 1.7], [0.0, 0.0, 2.6]
    shots = [{"from": s, "space": "stage", "keys": [{"t": s, "eye": eye, "at": at, "fov": 72}]}
             for s in [0.0] + [c for c, _ in cuts]]
    score = {
        "title": "Was bleibt", "room": ROOMS[0], "seconds": round(seconds, 2), "fps": 24, "preroll": 4,
        "fade": [3.0, 5.0], "soundFade": [0.05, 5.0],
        "voices": [{"track": v, "stops": ["praestant"]} for v in voices],
        "set": {"lookDay": 1, "lookHour": 9.5, "lookRays": 0.6, "fxChestLevel": 0.08, "master": -10},
        "auto": {"air": [[0, 0.05]], "exposure": [[s, LIGHT[r], "hold"] for s, r in [(0, ROOMS[0])] + [(c - 0.02, r) for c, r in cuts]],
                 "glow": [[0, 0.75]]},
        "shots": shots,
        "events": [{"t": round(c - 1 / 24, 3), "room": r} for c, r in cuts],
    }
    return list(voices.items()), score


if __name__ == "__main__":
    alone(NAME, compose)
