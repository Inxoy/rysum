# 17 – One scale, eight rooms

**Hook (0–1 s):** *one scale. eight rooms.* and the first note in the chapel; the second note is already in
the crypt.
**Payoff:** the top C lands in the Kathedrale and rings. *which one wins?* asks for a comment.
**Platform:** 9:16. **Length:** 5.6 s. **Plan:** `scripts/video/plans/17-one-scale-eight-rooms.json`.
**All shots automatic.** **Format:** pure loop, the shortest film.

**Look:** a hard cut on every note, eight rooms in 4 s, all from the same frontal place, so only the room
changes.

## Shots

| TC in–out | Kind | On screen | Caption (no sound needed) | Cut | Audio |
|-----------|------|-----------|---------------------------|-----|-------|
| 0:00.0–0:05.6 | auto | C major scale at 120 bpm, *02 Plenum*, camera `front`, multicam over Kapelle, Krypta, Hallenkirche, Rotunde, Kreuzgang, Treppenturm, Philips-Pavillon, Kathedrale, `cut: notes` | *one scale. eight rooms.* → *which one wins?* | a hard cut on each note (0.5 s), the last shot 2.1 s | the scale, each note in its room |

**Loop:** top C to bottom C. On a loop it reads as an endless rising scale.

## Making it

No voiceover: the captions carry it (add a line in the plan's `voiceover` if you want one).

```powershell
.\scripts\video\assemble-video.ps1 -Plan 17
```
