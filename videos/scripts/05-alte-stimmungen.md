# 05 – Der Wolf in der Orgel / The wolf in the organ

**Hook:** The organ is still tuned in meantone: C major sounds pure, A♭ major howls. Then tunings no
organ ever had.
**Platform:** Reels, TikTok, Shorts (9:16): the 3D Saal on top, the Hex page below (`split:hex`).
**Length:** 32 s. **Plan:** `scripts/video/plans/05-alte-stimmungen.json`. **Tone:** a small music
lesson with a punchline; for musicians and tuning nerds.

In ¼-comma meantone the major thirds are pure, but the twelve notes don't close the circle: G♯ stands
where A♭ should be, and the fifth G♯–E♭ is far too wide. That is the wolf. C major and E major (all
their notes exist) sound clean; A♭ major (played as G♯–C–E♭) howls.

**All shots automatic.**

**Look:** a small lesson: the 3D Saal over the Hex page, still cameras, one chord at a time so you can hear each. *As-Dur: der Wolf* as a Fraktur title when the wolf sounds; the rest in Rysum Fell at the top, the voice subtitles above the Hex page.

## Shots

| TC in–out | On screen | Voiceover (slot, max) | Caption | Cut | Audio |
|-----------|-----------|-----------------------|---------|-----|-------|
| 0:00.0–0:13.0 | Kapelle, patch *02 Plenum* in the organ's own tuning (¼-comma meantone, as recorded), Praestant 8′ + Gedackt 8′ + Octave 4′, `front`, Hex page below. Chords C (3.5 s), E (3.5 s), A♭ (4.5 s). | **01** (0.4 s, max 3.2): "Die Orgel in Rysum ist bis heute mitteltönig gestimmt." / "The Rysum organ is still tuned in meantone." · **02** (5.6 s, max 1.4): "Und jetzt As-Dur." / "Now A-flat major." · **03** (10.5 s, max 2.2): "Organisten nennen das den Wolf." / "Organists call that the wolf." | *mitteltönig, wie die Orgel bis heute: C-Dur* → *E-Dur: noch rein* → *As-Dur: der Wolf* (title) | fade in 0.3 s | C −12 dB under 01; E full from 3.6 s; the wolf **full from 7.3 to 10.1 s**, then ducked under 03 |
| 0:12.5–0:22.5 | Kapelle, patch *186 Pythagoreisch – Der Wolf dreht sich*, `front`, Hex page below. Open fifths C–G (4 s), then C major (3.5 s), then D. | **04** (12.9 s, max 3.8): "Rysum kann auch andere alte Stimmungen, hier pythagoreisch." / "Rysum can play other old tunings too, here Pythagorean." | *pythagoreisch: reine Quinten, scharfe Terzen* | dissolve 0.5 s | the fifths ducked under 04; the sharp C major third full from 17 s |
| 0:22.0–0:32.5 | Patch *147 Die Stimmung wird Raum*, camera `rise`: the pipes arranged by pitch. A scale over a fifth drone. | **05** (22.6 s, max 4.0): "Und in Stimmungen, die keine Orgel je hatte." / "And in tunings no organ ever had." | *Hex-Seite: 31-EDO, Bohlen-Pierce und Dutzende mehr* → *Rysum* (title) | dissolve 0.5 s | ducked under 05, then full; fade out 1.5 s |

The voice subtitles sit above the Hex page (`"subtitle_bottom": 0.63` in the plan).

**Possible second part** (once a patch with 31-EDO or Bohlen–Pierce is saved): the same scale on the Hex
keyboard in 31-EDO, then Bohlen–Pierce, which has no octaves at all. Add a clip with that patch and
`"view": "split:hex"` to the plan.

## Recording the voiceover

Five takes, folder `video-renders\social\voiceover\05-alte-stimmungen\`: `de_01` … `de_05` (`en_…`).
Slot 03 is the punchline, after the wolf has howled for three seconds on its own.

```powershell
.\scripts\video\assemble-video.ps1 -Plan 05 -Lang de
```
