# 14 – Wait for the 16-foot

**Hook (0–1 s):** *turn your sound up* over a thin, wobbly flute in the chapel, with jump cuts that push
closer every 1.1 s. It feels like a build-up.
**Twist / payoff:** at 5.4 s the low 16′ comes in. The picture flashes, crushes into macroblocks and
stutters, and the camera rises up the pipes.
**Platform:** 9:16. **Length:** 12.4 s. **Plan:** `scripts/video/plans/14-wait-for-the-sixteen-foot.json`.
**All shots automatic.** **Format:** twist, "wait for the drop".

**Look:** the build-up is five jump cuts on one clip, each a step further in (zoom 1, 1.2, 1.4, 1.2, 1.6).
The drop is one long shot, so the effects have room.

## Shots

| TC in–out | Kind | On screen | Caption (no sound needed) | Cut | Audio |
|-----------|------|-----------|---------------------------|-----|-------|
| 0:00.0–0:05.4 | auto | Kapelle, *09 Tremulant-Flöte*, camera `front`, a soft line (C D E G E D C). Multicam on itself, `cut: 1.1`, punch-ins | *turn your sound up* → *wait for it* | jump cuts every 1.1 s | quiet flute, nothing else |
| 0:05.4–0:12.4 | auto | Kapelle, *26 16′ Erdbeben*, camera `rise`, a low C chord, full force | *16′* (title) → *a 16-foot pipe is about 5 m of metal* | hard cut; **flash + crush** 5.4 s, **stutter** 6.1 s, RGB split | the drop; fade out 1 s |

**Rewatch:** people play it again to catch the moment of the drop.

## Making it

No voiceover: the captions carry it (add a line in the plan's `voiceover` if you want one).

```powershell
.\scripts\video\assemble-video.ps1 -Plan 14
```
