# 13 – Same riff, eight rooms

**Hook (0–1 s):** the riff starts on the first frame, with *same riff, 8 rooms* already on screen. The
picture changes room every second note, so the eye can't settle.
**Payoff:** a whip into the Kathedrale on the last chord, held long enough to hear its tail.
**Platform:** 9:16. **Length:** 11.8 s. **Plan:** `scripts/video/plans/13-same-riff-eight-rooms.json`.
**All shots automatic.** **Format:** fast-cut montage.

**Look:** twelve hard cuts at 0.54 s, one per two notes, through seven rooms (Kapelle, Krypta,
Hallenkirche, Rotunde, Kreuzgang, Treppenturm, Philips-Pavillon), all on *02 Plenum*. Every clip plays the
same MIDI, so the music runs on unbroken across the cuts. A rubric flash, then a whip with an RGB split
into the cathedral. The cathedral shot is the only slow one.

## Shots

| TC in–out | Kind | On screen | Caption (no sound needed) | Cut | Audio |
|-----------|------|-----------|---------------------------|-----|-------|
| 0:00.0–0:06.4 | auto | Multicam over the 7 rooms, `cut: notes, every: 2`: 12 shots of 0.54 s. Riff C G C E G E C G at 112 bpm, three times | *same riff, 8 rooms* → *pick your favourite* | hard cuts on the notes | the riff, never interrupted |
| 0:06.2–0:11.8 | auto | Kathedrale, `dolly`, the closing chord with 16′ | *Kathedrale · 90 m* → *Rysum* (title) | **whip** 0.22 s, flash | the chord and its long tail; fade out 0.8 s |

**Loop:** the cathedral tail fades into silence and the riff starts again on the next play. Low C to low C, so the loop lands.

## Making it

No voiceover: the captions carry it (add a line in the plan's `voiceover` if you want one).

```powershell
.\scripts\video\assemble-video.ps1 -Plan 13
```
