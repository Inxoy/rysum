"""Tenebrae - fifteen pipes stand as the fifteen candles of the Holy Week office; one after another goes out.

The chord is written so that every note taken away leaves another harmony, from the open D at the bottom and the
bright steps at the top to a fourth and at last a' alone. Outermost first, left and right in turn, as the candles.
"""
from werkzeug import KEYS, alone, aside, key_of

NAME = "film-01-tenebrae"
LOW = [38, 45, 50, 53, 57, 60, 64]            # D A d f a c' e'   (left arm, bottom to apex)
HIGH = [81, 79, 77, 76, 74, 72, 71]           # a'' g'' f'' e'' d'' c'' b'   (right arm, bottom to apex)
APEX = 69                                     # a'
X, FAR = 7.2, 14.0                            # the crypt's middle aisle; the apex stands before the tomb (m)


def places():
    """the hearse laid along the aisle: two rows that draw together towards the apex, rising a little"""
    at = {}
    for side, notes in ((-1, LOW), (1, HIGH)):
        for i, n in enumerate(notes):
            r = 7 - i
            at[n] = [X + side * (0.08 + 0.09 * r), FAR - 1.3 * r, 2.0 - 0.09 * r]
    at[APEX] = [X, FAR, 2.05]
    return at


def compose():
    order = [n for pair in zip(HIGH, LOW) for n in pair]       # the order of going out
    # they are lit from the apex outwards, quickly; then the fourteen silences, no two the same distance apart
    lit, t = {}, 2.0
    for i, n in enumerate([APEX] + order[::-1]):
        lit[n] = t
        t += 2.6 if i == 0 else 1.5 - 0.075 * i
    gaps = [7.0, 5.6, 5.2, 4.8, 5.6, 4.4, 4.0, 5.0, 3.6, 4.2, 4.8, 5.4, 6.2, 7.0]
    out, t = {}, t + 1.0
    for n, g in zip(order, gaps):
        t += g
        out[n] = t
    out[APEX] = t + 7.5
    dark = out[APEX]
    notes = [(lit[n], out[n], n, 90) for n in [APEX] + order]
    # strepitus: the noise in the dark - pipes knocked, not played; then the one light again
    strep = dark + 5.0
    back = strep + 6.5
    notes.append((back, back + 11.0, APEX, 90))
    events = [aside(1, [n for n in KEYS if n not in places()]),
              {"t": -9.0, "arrange": {"stop": 1, "keys": [key_of(n) for n in places()], "at": list(places().values())}}]
    seed = 7
    for i in range(46):
        seed = (seed * 1103515245 + 12345) % 2 ** 31
        n = ([APEX] + order)[seed // 65536 % 15]
        u = i / 45
        p = places()[n]
        events.append({"t": round(strep + 3.4 * u + 0.05 * ((seed >> 8) % 7) / 7, 3), "act": "strike", "stop": 1, "key": key_of(n),
                       "v": p, "amount": round(0.25 + 0.75 * (1 - abs(2 * u - 0.8)), 2)})
    seconds = back + 11.0 + 7.0
    score = {
        "title": "Tenebrae", "room": "Krypta", "seconds": round(seconds, 2), "fps": 24, "dark": True, "preroll": 10,
        "fade": [2.0, 3.0], "soundFade": [0.05, 4.0],
        "voices": [{"track": "Kerzen", "stops": ["gedackt"]}],
        "set": {"motion1": 12, "rate1": 0, "depth1": 0, "lookPipeLight": 0.3, "lookPipeHue": 0.35, "lookPipeReach": 7.0,
                "lookFog": 0.0, "lookWear": 0.5, "master": -8},
        "auto": {"exposure": [[0, 0.5], [8, 0.5], [19, 0.13], [44, 0.13], [dark - 6, 0.6]], "glow": [[0, 1.6]]},
        "shots": [
            {"from": 0, "keys": [{"t": 0, "eye": [X, 1.7, 1.55], "at": [X, FAR, 1.75], "fov": 54}]},
            # (the camera moves while nothing can be seen)
            {"from": round(dark + 2.5, 2), "ease": "linear",
             "keys": [{"t": dark, "eye": [X + 0.5, FAR - 3.2, 1.6], "at": [X, FAR, 1.95], "fov": 40},
                      {"t": seconds, "eye": [X + 0.4, FAR - 2.8, 1.6], "at": [X, FAR, 1.95], "fov": 40}]}],
        "events": events,
        "titles": [{"text": "Tenebrae", "from": 0.4, "to": 4.4, "size": 0.05, "y": 0.9, "italic": True}],
    }
    return [("Kerzen", notes)], score


if __name__ == "__main__":
    alone(NAME, compose)
