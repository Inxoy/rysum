# 21 – Is your phone broken?

**Hook (0–1 s):** *is your phone broken?* over a stuttering, tearing picture, from the very first frame.
It's a pattern interrupt in the feed.
**Payoff:** *nope. that's the organ.* The sound clips into a crushed chord: patch *112 Glitch –
Stottern*, then *115 Glitch – Clipping-Gewitter*.
**Platform:** 9:16. **Length:** 9 s. **Plan:** `scripts/video/plans/21-is-your-phone-broken.json`.
**All shots automatic.** **Format:** short loop with a twist.

**Look:** jump cuts every 0.8 s with punch-ins, stutter and tears pulsing on the chords, a macroblock
crush at the turn. No fades, so the loop starts broken again.

## Shots

| TC in–out | Kind | On screen | Caption (no sound needed) | Cut | Audio |
|-----------|------|-----------|---------------------------|-----|-------|
| 0:00.0–0:05.0 | auto | Kapelle, *112 Glitch – Stottern*, camera `front`, three chords. Multicam on itself, `cut: 0.8`, punch-ins | *is your phone broken?* | jump cuts; **stutter** and **tear** on the notes | the stuttering organ |
| 0:05.0–0:09.0 | auto | Kapelle, *115 Glitch – Clipping-Gewitter*, camera `rise`, one big chord | *nope. that's the organ.* → lower third *Patch 112 + 115 · Glitch* | hard cut; **crush** 1 s; RGB split | the clipping chord, cut off by the loop |

**Loop:** it ends mid-chord and starts broken again, so it's hard to tell where it loops.

## Making it

No voiceover: the captions carry it (add a line in the plan's `voiceover` if you want one).

```powershell
.\scripts\video\assemble-video.ps1 -Plan 21
```
