# 02 – Eine Dorforgel in der Kathedrale / A village organ in a cathedral

**Hook:** One long walk up the nave of a 90 m Gothic cathedral towards an organ that never stood there.
**Platform:** Reels, TikTok, Shorts (9:16) and YouTube (16:9). **Length:** 38 s.
**Plan:** `scripts/video/plans/02-kathedrale.json`. **Tone:** slow, wide, almost no talking. The organ
carries the film; the voice only frames it.

**One performed shot: the walk up the nave (take `02-gang-kathedrale`). Until it is recorded, the camera `nave` stands in.**

**Look:** one long, unhurried walk, as if you had just come in: natural steps, looking up into the vault now and then, stopping once. Captions sparse, at the top; the Fraktur *Kathedrale* at the start. A long dissolve into the rising shot. No effects.

## Shots

| TC in–out | On screen | Voiceover (slot, max) | Caption | Cut | Audio |
|-----------|-----------|-----------------------|---------|-----|-------|
| 0:00.0–0:28.5 | Kathedrale (40 × 90 × 32 m), patch *52 Kathedrale*, **performed** take `02-gang-kathedrale` (stand-in: camera `nave`): walking at eye height up the middle towards the pipes. The example chorale at 0.8× tempo. | **01** (1.2 s, max 3.6): "This organ has never been inside a cathedral." · **02** (5.8 s, max 4.2): "It lives in a tiny village church in East Frisia." · **03** (13.4 s, max 5.2): "You're hearing a room that only exists as math. Ninety metres of stone." | *Kathedrale* (title) → *90 m long · 32 m high · rib vaults* → *headphones: the reverb comes off the walls you see* | fade in 0.8 s | chorale −11 dB under the voice; from 19 s to 28 s the organ alone, full |
| 0:27.3–0:38.3 | Kathedrale, camera `rise`: in front of the organ, rising from the floor to above the pipes. Slow cadence C – G – C with 16′ pedal. | **04** (29.4 s, max 3.8): "Every note comes from where its pipe is." | *organ: Rysum, around 1440* → *Rysum* (title, centre) | dissolve 1.2 s | ducked under 04, then the last chord and its 8 s tail; fade out 2.5 s |

**Sound:** binaural, the ears go with the camera: with headphones the organ comes closer and the reverb
turns as the camera turns. The 16:9 version is for YouTube; post the 9:16 one with "Kopfhörer!" in the
first line of the description.

## Performing the take `02-gang-kathedrale` (about 30 s)

Standalone, patch *52 Kathedrale* (it loads the Kathedrale). Start at the west end of the nave, facing
the organ, and press **F9** (a REC mark shows).
1. 0–5 s: stand, look up into the vault, then back to the organ.
2. 5–20 s: walk slowly up the middle (W), now and then a glance to the side aisles.
3. 20–23 s: stop, look up once more.
4. 23–30 s: walk on until the pipes fill the view. Press F9 again.

Don't play: a take without notes gets the plan's chorale laid under it. Rysum saves the take in
`Documents\Rysum\Takes\`; rename it to `02-gang-kathedrale.rysumtake`.

## Recording the voiceover

Four takes, folder `video-renders\social\voiceover\02-kathedrale\`: `en_01` … `en_04` (`de_…` for a German
version). Speak softly, as in a church; leave air between the sentences of slot 03.

```powershell
.\scripts\video\assemble-video.ps1 -Plan 02 -Lang en
```
