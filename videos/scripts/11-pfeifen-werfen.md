# 11 – Pfeifen werfen / Throwing pipes

**Hook:** "Please don't try this in the real church." You grab a 15th-century pipe and throw it across
the cloister; you hear it fly. Then the shockwave.
**Twist:** reverence broken on purpose, a sacred object as a toy. The film shows the pipes are bodies
in a room, each sounding from where it is.
**Platform:** 9:16. **Length:** 18 s. **Plan:** `scripts/video/plans/11-pfeifen-werfen.json`.
**One performed shot** (take `11-wurf`); camera `front` stands in until it is recorded.

**Look:** handheld first person, unbroken. At the shockwave (10 s) the picture is hit too: a rubric
flash, an RGB split and a datamosh bloom that smears the flying pipes. Then a short calm and the
wordmark card with the keys (Q, E) as a small italic line.

## Shots

| TC in–out | Kind | On screen | Voiceover (slot, max) | Caption | Cut | Audio |
|-----------|------|-----------|-----------------------|---------|-----|-------|
| 0:00.0–0:15.5 | **performed** `11-wurf` | Kreuzgang, *02 Plenum*: take a pipe (Q), throw it, a second one, then the shockwave (E) at 10 s | **01** (0.4 s, max 3.0): "Bitte nicht in der echten Kirche nachmachen." / "Please don't try this in the real church." · **02** (4.2 s, max 3.4): "Jede Pfeife klingt von da, wo sie gerade ist." / "Every pipe sounds from wherever it is." | *eine Pfeife von 1440* → *man hört sie fliegen* → *E* (title) | fade in | held chords from the plan's MIDI; ducked under the voice. At 10 s: flash, RGB split, **mosh bloom** 1.6 s |
| 0:15.0–0:18.0 | card | *Rysum*, *Q greifen · loslassen: werfen · E: Druckwelle* | – | – | dip to black | tail out |

## Performing the take `11-wurf` (about 16 s)

Standalone, patch *02 Plenum*, room *Kreuzgang* (3D view menu). Stand about 6 m in front of the
pipes. Press **F9** (a REC mark shows).
1. 0–2 s: look at the pipes.
2. 2–3 s: aim at one pipe, hold **Q** (it gets a ring), carry it a step or two.
3. ~4 s: turn and throw it (let go of Q while turning). Watch it fly.
4. 6–8 s: take a second one (Q) and throw it the other way.
5. **10 s exactly** (count from the start): press **E**, the shockwave. The plan's effects hit at 10 s;
   if you're off, change `"t": 10.0` of the three effects in the plan.
6. 11–15 s: look around at the scattered pipes. Press F9 again.

Rysum saves the take in `Documents\Rysum\Takes\`; rename it to `11-wurf.rysumtake`. `-Sheet` then
prints the times of your throws and of the shockwave, to set the effects' `t` to.

**Sound:** if you hold the chord on a MIDI keyboard while you throw (a sustain pedal helps), the take
keeps it and you hear each pipe fly from where it is. If you play nothing, the plan's chords are laid
under the take instead; they don't move with the pipes.

## Recording the voiceover

Two takes, `…\voiceover\11-pfeifen-werfen\de_01`, `de_02`. 01 with a grin, 02 matter-of-fact.
