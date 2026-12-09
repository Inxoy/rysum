# 16 – The bellows guy takes a break

**Hook (0–1 s):** *POV: the guy pumping the bellows takes a break*. The chord is already playing.
**Payoff:** the chord sinks and wheezes out as the wind runs out (patch *148 Kalkant – Der Atem geht
aus*). It ends in near silence and loops straight back to the full chord.
**Platform:** 9:16. **Length:** 9 s. **Plan:** `scripts/video/plans/16-the-bellows-guy.json`.
**All shots automatic.** **Format:** short loop.

**Look:** three punch-ins on one held chord (zoom 1, 1.18, 1.4), each 3 s. Scanlines creep in for the
last 3 s. No fade at either end, so the loop is seamless.

## Shots

| TC in–out | Kind | On screen | Caption (no sound needed) | Cut | Audio |
|-----------|------|-----------|---------------------------|-----|-------|
| 0:00.0–0:09.0 | auto | Kapelle, *148 Kalkant*, camera `front`, one C major chord held 9 s. Multicam on itself, `cut: 3`, punch-ins | *POV: the guy pumping the bellows takes a break* → *in 1440 someone had to pump the wind by hand* → lower third *Patch 148 · Kalkant* | jump cuts at 3 s and 6 s; scanlines from 6 s | the chord running out of wind |

**Loop:** the last frame is almost silent; the first frame is the full chord again. Viewers hear the wind come back.

## Making it

No voiceover: the captions carry it (add a line in the plan's `voiceover` if you want one).

```powershell
.\scripts\video\assemble-video.ps1 -Plan 16
```
