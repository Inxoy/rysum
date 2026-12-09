# 20 – Something is off

**Hook (0–1 s):** *something is off about these chords*. Jump cuts in the hall church make you look for
what's wrong.
**Twist:** the chords come out of the reverb backwards (patch *170 Hallenkirche – Rückwärts durch die
Zeit*). The reveal is a datamosh into slow motion.
**Platform:** 9:16. **Length:** 13.2 s. **Plan:** `scripts/video/plans/20-something-is-off.json`.
**All shots automatic.** **Format:** twist.

**Look:** five jump cuts at 1.2 s with uneven punch-ins (1, 1.25, 1, 1.5, 1.15), then a mosh cut (bloom
10) into an orbit at 0.6× speed. Slowing down is the "rewind" feeling.

## Shots

| TC in–out | Kind | On screen | Caption (no sound needed) | Cut | Audio |
|-----------|------|-----------|---------------------------|-----|-------|
| 0:00.0–0:06.0 | auto | Hallenkirche, *170*, camera `front`, C, F, C chords. Multicam on itself, `cut: 1.2`, punch-ins | *something is off about these chords* → *listen to how they start* | jump cuts every 1.2 s | the chords |
| 0:06.0–0:11.0 | auto | `orbit`, the same music from 6 s, at **0.6× speed** | *they come out of the reverb backwards* | **mosh cut** (1.2 s, bloom 10) | slowed with the picture |
| 0:10.6–0:13.2 | card | *Rysum*, *patch 170 · Rückwärts durch die Zeit (backwards through time)* | (on the card) | dip to black | tail out |

**Check after the first render:** the caption claims the onsets swell backwards; listen that patch 170 does that in the film, and soften the line if it doesn't.

## Making it

No voiceover: the captions carry it (add a line in the plan's `voiceover` if you want one).

```powershell
.\scripts\video\assemble-video.ps1 -Plan 20
```
