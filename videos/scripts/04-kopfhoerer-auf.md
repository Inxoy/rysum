# 04 – Kopfhörer auf / Headphones on

**Hook:** "Headphones on." Every pipe is its own sound source in the room, and they move around you.
**Platform:** Reels, TikTok, Shorts (9:16). **Length:** 21 s.
**Plan:** `scripts/video/plans/04-kopfhoerer-auf.json`. **Tone:** an invitation; the first two seconds
must make people reach for their headphones.

**All shots automatic.**

**Look:** *Kopfhörer auf* in Fraktur, centred, before anything else; then the pipes moving around. Slow, hypnotic, one dissolve. Captions short, at the top.

## Shots

| TC in–out | On screen | Voiceover (slot, max) | Caption | Cut | Audio |
|-----------|-----------|-----------------------|---------|-----|-------|
| 0:00.0–0:10.0 | Patch *34 Doppler-Karussell* (its own room and arrangement), camera `front`. Two held chords: C, then A minor, 5 s each. | **01** (3.6 s, max 3.6): "Jede Pfeife dieser Orgel ist eine eigene Klangquelle." / "Every pipe of this organ is a sound source of its own." | *Kopfhörer auf* (title, centre, 0–3.2 s) → *jede Pfeife: eine eigene Klangquelle im Raum* | fade in 0.2 s | the organ alone for the first 3.6 s, then −10 dB under the voice |
| 0:09.4–0:20.9 | Patch *99 Wolke kreist im Saal*, camera `orbit`. F, then C, held. | **02** (10.2 s, max 3.4): "Und die Pfeifen bewegen sich um dich herum." / "And the pipes move around you." | *binaural · Ambisonics · 3D* → *Rysum* (title, centre) | dissolve 0.6 s | ducked under 02, then full; fade out 1.5 s |

**Checked on the first render (8 Dec 2026):** in *34 Doppler-Karussell* the pipes do travel along the
row, but from the `front` camera the motion is small; it reads best with sound. If it is too quiet on
screen, swap the clip's patch for *27 Kirche dreht sich* or *19 Raum folgt dem Schwarm* in the plan and
run the script again (only that clip is rendered anew). A closer camera (`close`, asked of the film
tool) would also help.

## Recording the voiceover

Two takes, folder `video-renders\social\voiceover\04-kopfhoerer-auf\`: `de_01`, `de_02` (`en_…`).
Close to the microphone, almost whispered: the listener has headphones on.

```powershell
.\scripts\video\assemble-video.ps1 -Plan 04 -Lang de
```
