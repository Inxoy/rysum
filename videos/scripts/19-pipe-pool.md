# 19 – Pipe pool

**Hook (0–1 s):** *pool, but the balls are 15th-century organ pipes*, as the first pipe hits the wall of
the Rotunde.
**Twist:** a sacred instrument as a pool table (patch *164 Rotunde – Billard*). Ends on the break shot:
the shockwave.
**Platform:** 9:16. **Length:** 15.2 s. **Plan:** `scripts/video/plans/19-pipe-pool.json`.
**One performed shot** (take `19-billard`); camera `orbit` stands in until it is recorded.
**Format:** twist, one take.

**Look:** one unbroken performed shot. The RGB split pulses on the notes; a rubric flash on the break.

## Shots

| TC in–out | Kind | On screen | Caption (no sound needed) | Cut | Audio |
|-----------|------|-----------|---------------------------|-----|-------|
| 0:00.0–0:13.0 | **performed** | Take `19-billard` in the Rotunde (stand-in: `orbit`): grab a pipe, shoot it off the wall, two more, then the shockwave at 10 s | *pool, but the balls are 15th-century organ pipes* → *each pipe sounds from wherever it rolls* → *break shot* (title) | one shot; RGB split on the notes; **flash** at 10 s | the take's own notes, or the plan's chords under a silent take |
| 0:12.6–0:15.2 | card | *Rysum*, *Q grab · let go: throw · E: shockwave* | (on the card) | dip to black | tail out |

## Performing the take `19-billard` (about 14 s)

Standalone, patch *164 Rotunde – Billard* (it loads the Rotunde). Stand near the middle, facing a wall.
Press **F9** (a REC mark shows).
1. 0–1 s: look at the pipes.
2. 1–3 s: grab one (**Q**) and throw it hard at the wall so it bounces back.
3. 4–8 s: two more, at different walls. Follow each with your eyes.
4. **10 s:** press **E**, the shockwave (the break shot).
5. 10–14 s: look around at the pipes rolling. Press F9 again.

If you hold a chord on a MIDI keyboard while you play, every pipe sounds from where it rolls. Rename the
take to `19-billard.rysumtake` in `video-renders\takes\`; `-Sheet` prints your shockwave's time, so the
flash at 10 s can be moved onto it.

## Making it

No voiceover: the captions carry it (add a line in the plan's `voiceover` if you want one).

```powershell
.\scripts\video\assemble-video.ps1 -Plan 19
```
