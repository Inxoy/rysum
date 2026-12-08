# 03 – Ein Akkord, acht Räume / One chord, eight rooms

**Hook:** The same chord on the same pipes, cut through eight rooms on the beat. Each room answers
differently.
**Platform:** Reels, TikTok, Shorts (9:16); square for the feed. **Length:** 30 s.
**Plan:** `scripts/video/plans/03-ein-akkord-acht-raeume.json`. **Tone:** rhythmic, almost no words; a
film to watch twice. The hard cuts carry it.

Every clip is the same plenum chord (C in five octaves, patch *02 Plenum*), held 1.8 s, then the room's
tail. The camera stands still in front of the pipes (`front`), so only the room changes, until the last
shot rides into the cathedral (`dolly`).

**All shots automatic.**

**Look:** a beat film: hard cuts exactly on the chord's attack, every shot from the same frontal place so only the room changes. Each room's name as a caption at the top, in Rysum Fell with a rubric initial, changing with the cut. Then the cathedral is given time: a slow dolly and the Fraktur wordmark.

## Shots

| TC in–out | On screen | Voiceover (slot, max) | Caption | Cut | Audio |
|-----------|-----------|-----------------------|---------|-----|-------|
| 0:00.0–0:03.0 | Kapelle, `front` | **01** (0.4 s, max 2.4): "Ein Akkord. Dieselben Pfeifen." / "One chord. The same pipes." | *Kapelle · 12 × 24 m* | fade in 0.2 s | chord −12 dB under the voice |
| 0:03.0–0:05.6 | Krypta (4 m high, sixteen columns) | – | *Krypta · 4 m hoch* | hard cut | full: short, dull tail |
| 0:05.6–0:08.6 | Hallenkirche | – | *Hallenkirche · drei Schiffe* | hard cut | full |
| 0:08.6–0:11.6 | Rotunde (dome) | – | *Rotunde · Kuppel, 15 m* | hard cut | full |
| 0:11.6–0:14.2 | Kreuzgang (around a courtyard) | – | *Kreuzgang · um einen Hof* | hard cut | full: open, the walls far |
| 0:14.2–0:17.2 | Treppenturm (23 m high) | – | *Treppenturm · 23 m hoch* | hard cut | full: a tall, ringing tail |
| 0:17.2–0:19.6 | Philips-Pavillon (Expo 58, dry) | – | *Philips-Pavillon · Expo 58* | hard cut | full: almost no reverb |
| 0:19.6–0:30.0 | Kathedrale, `dolly` towards the organ, the whole 9 s tail | **02** (23.8 s, max 2.4): "Acht Räume, die es nicht gibt." / "Eight rooms that don't exist." | *Kathedrale · 90 m lang* → *Rysum* (title, centre, 26 s) | hard cut | full, ducked under 02, fade out 1.2 s |

The cuts fall on the chord's attack: every clip starts at its note-on, so the beat is the cut.

## Recording the voiceover

Two takes, folder `video-renders\social\voiceover\03-ein-akkord-acht-raeume\`: `de_01`, `de_02`
(`en_…`). Short and dry; each slot is only 2.4 s.

```powershell
.\scripts\video\assemble-video.ps1 -Plan 03 -Lang de
```
