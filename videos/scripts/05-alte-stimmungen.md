# 05 – Der Wolf in der Orgel / The wolf in the organ

**Hook:** The organ is still tuned in meantone: C major sounds pure, A♭ major howls. Then tunings no
organ ever had.
**Platform:** Reels, TikTok, Shorts (9:16): the 3D Saal on top, the Hex page below (`split:hex`).
**Length:** 28 s. **Plan:** `scripts/video/plans/05-alte-stimmungen.json`. **Tone:** a small music
lesson with a punchline; for musicians and tuning nerds.

In ¼-comma meantone the major thirds are pure, but the twelve notes don't close the circle: G♯ stands
where A♭ should be, and the fifth G♯–E♭ is far too wide. That is the wolf. C major and E major (all
their notes exist) sound clean; A♭ major (played as G♯–C–E♭) howls.

## Shots

| TC in–out | On screen | Voiceover (slot, max) | Caption | Cut | Audio |
|-----------|-----------|-----------------------|---------|-----|-------|
| 0:00.0–0:10.0 | Patch *187 Mittelton – Ferne Tonarten*, `front`, Hex page below. Chords C (3 s), E (3 s), A♭ (3.5 s). | **01** (0.4 s, max 3.4): "Die Orgel in Rysum ist bis heute mitteltönig gestimmt." / "The Rysum organ is still tuned in meantone." · **02** (6.2 s, max 3.4): "Und das ist As-Dur. Organisten nennen das den Wolf." / "And this is A-flat major. Organists call it the wolf." | *mitteltönig, wie die Orgel bis heute: C-Dur* → *E-Dur: noch rein* → *As-Dur: der Wolf* | fade in 0.3 s | −12 dB under the voice; E major full; the wolf comes in under 02 and is full at its end |
| 0:09.5–0:18.0 | Patch *186 Pythagoreisch – Der Wolf dreht sich*, `front`, Hex page below. Open fifths C–G, then C major, then D. | **03** (10.4 s, max 3.8): "Rysum kann auch andere alte Stimmungen, hier pythagoreisch." / "Rysum can play other old tunings too, here Pythagorean." | *pythagoreisch: reine Quinten, scharfe Terzen* | dissolve 0.5 s | ducked under 03, the sharp third full after it |
| 0:17.5–0:28.0 | Patch *147 Die Stimmung wird Raum*, camera `rise`: the pipes arranged by pitch. A scale over a fifth drone. | **04** (18.4 s, max 4.2): "Und in Stimmungen, die keine Orgel je hatte." / "And in tunings no organ ever had." | *Hex-Seite: 31-EDO, Bohlen-Pierce und Dutzende mehr* → *Rysum* (title) | dissolve 0.5 s | ducked under 04, then full; fade out 1.5 s |

**Possible second part** (once a patch with 31-EDO or Bohlen–Pierce is saved): the same scale on the Hex
keyboard in 31-EDO, then Bohlen–Pierce, which has no octaves at all. Add a clip with that patch and
`"view": "split:hex"` to the plan.

## Recording the voiceover

Four takes, folder `video-renders\social\voiceover\05-alte-stimmungen\`: `de_01` … `de_04` (`en_…`).
Slot 02 is the punchline; leave a short pause before "den Wolf".

```powershell
.\scripts\video\assemble-video.ps1 -Plan 05 -Lang de
```
