# 18 – Six dance moves

**Hook (0–1 s):** *these organ pipes know 6 dance moves*. Two seconds in, the pipes start to spiral.
**Payoff:** the last move is *Einsturz*: the whole organ collapses, with a crush and a flash.
**Platform:** 9:16. **Length:** 22.6 s. **Plan:** `scripts/video/plans/18-six-dance-moves.json`.
**All shots automatic** (the moves come from notes C1 to F1 on channel 2, patch *195 Tanzende Pfeifen*).
**Format:** fast-cut montage with a payoff.

**Look:** cuts every 1.5 s between `front` and `rise`, so every move is seen from two sides. Each move's
name in Fraktur with an English gloss; a small rubric flash on every move, a big one on the collapse.

## Shots

| TC in–out | Kind | On screen | Caption (no sound needed) | Cut | Audio |
|-----------|------|-----------|---------------------------|-----|-------|
| 0:00.0–0:20.4 | auto | *195*, a slow chorale on channel 1, a move every 3 s on channel 2: Spirale 2 s, Erblühen 5 s, Welle 8 s, Wirbel 11 s, Zerstreuen 14 s, Einsturz 17 s. Multicam `front`/`rise`, `cut: 1.5` | *these organ pipes know 6 dance moves* → *Spirale (spiral)* → *Erblühen (bloom)* → *Welle (wave)* → *Wirbel (whirl)* → *Zerstreuen (scatter)* → *Einsturz (collapse)* | hard cuts every 1.5 s; flash on each move; **crush + flash** at 17 s | the chorale |
| 0:20.0–0:22.6 | card | *Rysum*, *6 moves on keys C1 to B1* | (on the card) | dip to black | tail out |

**Check after the first render:** each move should start on its caption. If a move doesn't play, the room keyboard of patch 195 isn't on channel 2 in the film tool.

## Making it

No voiceover: the captions carry it (add a line in the plan's `voiceover` if you want one).

```powershell
.\scripts\video\assemble-video.ps1 -Plan 18
```
