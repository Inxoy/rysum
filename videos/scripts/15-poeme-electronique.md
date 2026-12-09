# 15 – Poème électronique

**Hook (0–1 s):** *Expo 58. A building made for one piece of music.* over the pavilion's strange
tent-like walls, with the camera already moving.
**Twist:** it's rebuilt, and a 600-year-old organ plays in it (patch *198 Poème électronique – drei
Klangwege im Pavillon*, whose sound travels on paths through the room).
**Platform:** 9:16. **Length:** 18 s. **Plan:** `scripts/video/plans/15-poeme-electronique.json`.
**All shots automatic.** **Format:** twist, fast cuts then one long shot.

**Look:** six cuts at 1.5 s between `orbit`, `rise` and `front` with faint scanlines, like old film of
Expo 58. A whip into a long orbit for the title. Facts on screen: the Philips Pavilion was built by Le
Corbusier with Iannis Xenakis for Edgard Varèse's *Poème électronique*.

## Shots

| TC in–out | Kind | On screen | Caption (no sound needed) | Cut | Audio |
|-----------|------|-----------|---------------------------|-----|-------|
| 0:00.0–0:09.0 | auto | Philips-Pavillon, *198*, multicam `orbit`/`rise`/`front`, `cut: 1.5`, every third shot punched in. Four slow chords | *Expo 58. A building made for one piece of music.* → *the Philips Pavilion: Le Corbusier, Xenakis, Varèse* → *rebuilt. With a 600-year-old organ in it.* | hard cuts every 1.5 s; scanlines | the chords moving through the room |
| 0:08.8–0:15.8 | auto | `orbit`, the last chord held | *Poème électronique* (title) | **whip** | full |
| 0:15.4–0:18.0 | card | *Rysum*, *patch 198 · Poème électronique* | (on the card) | dip to black | tail out |

## Making it

No voiceover: the captions carry it (add a line in the plan's `voiceover` if you want one).

```powershell
.\scripts\video\assemble-video.ps1 -Plan 15
```
