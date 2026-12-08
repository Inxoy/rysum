# 01 – Bezahlt mit zehn Kühen / Paid for with ten cows

**Hook:** "This organ is almost 600 years old, and the farmers of Rysum are said to have paid for it with
their ten best cows."
**Platform:** Reels, TikTok, Shorts (9:16); the square version for the Instagram feed. **Length:** 31 s.
**Plan:** `scripts/video/plans/01-zehn-kuehe.json`. **Tone:** quiet, a story told at the organ bench.

The facts come from the organ page of the plugin (`plugin/resources/orgel_en.txt`): built around
1440 (by tradition 1457), probably by Master Harmannus of Groningen, paid for with ten cows according to
Eggerik Beninga's chronicle, one of the oldest playable organs in the world. The organ is still tuned in
¼-comma meantone, as it was recorded.

**All shots automatic.**

**Look:** storytelling pace: long shots (9–12 s), slow camera moves, a dissolve and a dip to black, no hard cuts. The year *around 1440* and the closing *Rysum* in Fraktur with the rubric initial; the other captions in Rysum Fell at the top, fading in over 0.3 s. Nothing glitches: this is the film that earns trust.

## Shots

| TC in–out | On screen | Voiceover (slot, max) | Caption | Cut | Audio |
|-----------|-----------|-----------------------|---------|-----|-------|
| 0:00.0–0:09.0 | Kapelle, camera `rise`: from the floor up the façade. Praestant 8′ alone plays a slow line (C D E F E D C, 52 bpm). | **01** (0.6 s, max 3.0): "This organ is almost 600 years old." · **02** (4.0 s, max 4.4): "Legend says the farmers paid for it with their ten best cows." | *around 1440* (title) → *the price: ten cows* | fade in 0.3 s | Praestant −13 dB under the voice, full between the lines |
| 0:08.2–0:20.2 | Kapelle, camera `orbit` around the pipes. The example chorale: Trompete melody, Gedackt + Octave 4′, Praestant 16′ + 8′ pedal. | **03** (9.4 s, max 4.2): "It's still in the village church, and you can still play it." · **04** (14.2 s, max 4.6): "I recorded it into my computer, one note at a time." | *Rysum, East Frisia* → *one of the oldest playable organs anywhere* | dissolve 0.8 s | chorale ducked under 03 and 04, full from 18.8 s |
| 0:19.4–0:31.2 | Kathedrale, camera `dolly` towards the organ. Plenum with 16′ (patch *08 Plenum mit 16′*): C – F – G – C, big. | **05** (20.6 s, max 4.8): "And now it's playing in a cathedral it's never even been to." | *now: a 90 m cathedral* → *Rysum* (title, centre) | dip to black 0.8 s | ducked under 05, then the full plenum and the cathedral's tail; fade out 1.5 s |

Line 04 is in the first person: change it if it isn't right for you, for example to "Jeder ihrer Töne
ist einzeln aufgenommen." / "Every one of its notes was recorded on its own."

## Recording the voiceover

Five takes, folder `video-renders\social\voiceover\01-zehn-kuehe\`:
`en_01.wav` … `en_05.wav` (or `en_01.wav` … `en_05.wav`). Calm, close to the microphone, no hurry:
the longest slot (05) leaves 4.8 s for twelve words. Trim the silence before the first word.

```powershell
.\scripts\video\assemble-video.ps1 -Plan 01 -Lang en -Sheet
.\scripts\video\assemble-video.ps1 -Plan 01 -Lang en
```
