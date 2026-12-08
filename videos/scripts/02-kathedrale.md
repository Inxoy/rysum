# 02 – Eine Dorforgel in der Kathedrale / A village organ in a cathedral

**Hook:** One long walk up the nave of a 90 m Gothic cathedral towards an organ that never stood there.
**Platform:** Reels, TikTok, Shorts (9:16) and YouTube (16:9). **Length:** 38 s.
**Plan:** `scripts/video/plans/02-kathedrale.json`. **Tone:** slow, wide, almost no talking. The organ
carries the film; the voice only frames it.

## Shots

| TC in–out | On screen | Voiceover (slot, max) | Caption | Cut | Audio |
|-----------|-----------|-----------------------|---------|-----|-------|
| 0:00.0–0:28.5 | Kathedrale (40 × 90 × 32 m), patch *52 Kathedrale*, camera `nave`: walking at eye height up the middle towards the pipes. The example chorale at 0.8× tempo. | **01** (1.2 s, max 3.6): "Diese Orgel hat nie in einer Kathedrale gestanden." / "This organ has never stood in a cathedral." · **02** (5.8 s, max 4.2): "Sie kommt aus einer kleinen Dorfkirche in Ostfriesland." / "It comes from a small village church in East Frisia." · **03** (13.4 s, max 5.2): "Hier hörst du sie in einem Raum, der nur gerechnet ist. Neunzig Meter Stein." / "Here you hear it in a room that is only computed. Ninety metres of stone." | *Kathedrale* (title) → *90 m lang · 32 m hoch · Kreuzrippengewölbe* → *Kopfhörer: der Hall kommt von den Wänden, die du siehst* | fade in 0.8 s | chorale −11 dB under the voice; from 19 s to 28 s the organ alone, full |
| 0:27.3–0:38.3 | Kathedrale, camera `rise`: in front of the organ, rising from the floor to above the pipes. Slow cadence C – G – C with 16′ pedal. | **04** (29.4 s, max 3.8): "Jeder Ton kommt von der Stelle, wo die Pfeife steht." / "Every note comes from where its pipe stands." | *Orgel: Rysum, um 1440* → *Rysum* (title, centre) | dissolve 1.2 s | ducked under 04, then the last chord and its 8 s tail; fade out 2.5 s |

**Sound:** binaural, the ears go with the camera: with headphones the organ comes closer and the reverb
turns as the camera turns. The 16:9 version is for YouTube; post the 9:16 one with "Kopfhörer!" in the
first line of the description.

## Recording the voiceover

Four takes, folder `video-renders\social\voiceover\02-kathedrale\`: `de_01` … `de_04` (`en_…` for
English). Speak softly, as in a church; leave air between the sentences of slot 03.

```powershell
.\scripts\video\assemble-video.ps1 -Plan 02 -Lang de
```
