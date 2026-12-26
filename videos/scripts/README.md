# Films of Rysum

Two series live here. [**Filme für eine Orgel**](#filme-für-eine-orgel) are six films made as films: one idea each, carried by
picture and sound. The [earlier series](#the-earlier-series-short-films-for-reels-tiktok-shorts-and-youtube) (01–21) was written
for social media.

## Filme für eine Orgel

| | Film | Idea | Music | Room, light | Length |
|---|---|---|---|---|---|
| 01 | [Tenebrae](film-01-tenebrae.md) | Fifteen pipes are fifteen candles. They go out one by one, and with them a chord and a room | own, one fifteen-note chord | Krypta, only the pipes give light | 2:09 |
| 02 | [Praeludium](film-02-praeludium.md) | Harmony has a shape: the pipes on a helix, an octave to a turn | Bach, BWV 846 | Rotunde, only the pipes give light | 1:48 |
| 03 | [Reine Terz](film-03-reine-terz.md) | A beating chord comes to rest while the sun comes up | own, nine chords | Kathedrale, dawn | 1:58 |
| 04 | [Kanon der Wände](film-04-kanon-der-waende.md) | An echo is a canon sung by a wall | own, a three-part canon | Kapelle as *Klangfeld* | 1:36 |
| 05 | [Was bleibt](film-05-was-bleibt.md) | The chord stays, the world round it changes when it resolves | own, a chain of suspensions | six rooms, morning | 1:41 |
| 06 | [Hinter dem Rücken](film-06-hinter-dem-ruecken.md) | The camera turns; the pipes move only while nobody looks | own, a small passacaglia | Rotunde | 1:47 |

Each script has the concept, the form, a shot list timed against the music, and the light. No voice, no captions; at most a
title. The films are 16:9, 24 pictures a second, sound for headphones (binaural).

**Why a new series.** The earlier scripts begin with the viewer's thumb: a hook in the first second (*same riff, 8 rooms*), cuts every
half second, a gag or a question at the end (*which one wins?*). The rooms and the organ are the material of a joke, and captions
say what the picture could show; in number 03 one C major chord is struck eight times under signs with the rooms' measurements.
Rendered and looked at, the pictures are one fixed preset each, in the same grey light, whatever is played; nothing in them
answers the music, and nothing in the music needs a film.

### Making one

```powershell
py scripts\video\make_film.py 01 --samples C:\path\to\samples --draft      # small and quick
py scripts\video\make_film.py 01 --stills 10,45,96 --size 960x540         # single moments
py scripts\video\make_film.py 01 --out $HOME\Videos\Rysum                 # 1920x1080
```

`scripts/video/filme/NN_*.py` composes the notes and the score of a film together, so a cut or a light can sit exactly on a
suspension; it writes the MIDI file and `scripts/video/plans/film-NN-*.json`. `make_film.py` calls `RysumVideo`, first for the sound,
then for the pictures in parts, joins them, sets one gain and measures the result. What a score can say is described at the
top of `plugin/tools/video/FilmScore.h` and in `plugin/README.md` (*Films from a score*).

What the tool does with it:

- The plugin runs offline, picture by picture, on the film's clock. The camera carries the ears unless the score says `"ears": "fixed"`.
- *Fotoreal* needs a graphics card with OpenGL 3.2, but no window.
- The exposure adapts like an eye. Where a light is meant to go out, fix it (`"exposure"`).
- Pipes that take part in an arrangement need the motion *Schweben* (12) with speed and depth 0.

## The earlier series: short films for Reels, TikTok, Shorts and YouTube

Ideas for short films about Rysum, ranked by **how striking** they are and **how easy** they are to
make. Each finished idea has a script here (`NN-name.md`, shot by shot, with the voiceover lines) and
an edit plan in `scripts/video/plans/NN-name.json`. The edit plan is the source of truth for timing:
`scripts/video/assemble-video.ps1` renders the clips, cuts them, puts your voice in, ducks the organ
under it, burns in the captions and writes the finished `.mp4`s.

**What you do:** record the voiceover lines (see *Recording the voiceover* below), drop the files into
the voiceover folder, run one command. Everything else is automatic.

```powershell
.\scripts\video\assemble-video.ps1 -Plan 01 -Lang en -Sheet     # what to record, and what is still missing
.\scripts\video\assemble-video.ps1 -Plan 01 -Lang en            # the film (a draft until every take is there)
.\scripts\video\assemble-video.ps1 -All -Lang en                # every film
```

The films land in `D:\RYSUM_plugin\video-renders\social\<id>\<id>_<lang>_<format>.mp4` (beside the
repository, never in it), with an `.srt` of the voiceover for the apps' own subtitles.

## The ideas

★ = how striking (out of 3), ⚒ = how much work beyond recording the voice (1 = none).
"Renderer: ok" means the film tool can already make every shot. Otherwise the line says what is still
missing in RysumVideo.

### Batch 1: the organ, plainly

| # | Film | Hook | Platform, format | Length | ★ | ⚒ | Status |
|---|------|------|------------------|--------|---|---|--------|
| 01 | [Bezahlt mit zehn Kühen](01-zehn-kuehe.md) | "This organ is almost 600 years old, and the farmers paid for it with their ten best cows." | Reels / TikTok / Shorts 9:16, square for the feed | 31 s | ★★★ | 1 | script + plan, renderer: ok |
| 02 | [Eine Dorforgel in der Kathedrale](02-kathedrale.md) | Walking up the nave of a 90 m Gothic cathedral towards an organ that never stood there. | 9:16 and YouTube 16:9 | 38 s | ★★★ | 2 | script + plan; one **performed** take (`02-gang-kathedrale`), `nave` stands in |
| 03 | [Ein Akkord, acht Räume](03-ein-akkord-acht-raeume.md) | The same chord, the same pipes, cut through eight rooms on the beat. | 9:16, square | 30 s | ★★★ | 1 | script + plan, **made end to end** |
| 04 | [Kopfhörer auf](04-kopfhoerer-auf.md) | "Headphones on." Every pipe is its own sound source, and they circle around you. | 9:16 | 21 s | ★★☆ | 1 | script + plan, renderer: ok |
| 05 | [Der Wolf in der Orgel](05-alte-stimmungen.md) | The organ is still in meantone: C major sounds pure, A♭ major howls. Then tunings no organ had. | 9:16 (3D Saal over the Hex page) | 32 s | ★★☆ | 1 | script + plan, renderer: ok |

### Batch 2: weird, with a twist, and with digital artifacts

Each of these has a turn the viewer doesn't see coming, and most break the picture on purpose:
datamosh, pixel sort, macroblocks, tears, stutter (see *Effects* below). The twist is named at the top
of every script.

| # | Film | Hook → twist | Platform | Length | ★ | ⚒ | Effects | Status |
|---|------|--------------|----------|--------|---|---|---------|--------|
| 06 | [Kapelle sehen, Kathedrale hören](06-kapelle-sehen-kathedrale-hoeren.md) | "This is a small chapel." → you've been hearing a 90 m cathedral all along. | 9:16, square | 23 s | ★★★ | 1 | mosh cut, flash, RGB split | script + plan, renderer: ok |
| 07 | [Der Organist hat getrunken](07-der-organist-hat-getrunken.md) | Sunday, 9 a.m., the first chorale → the organist's evening catches up with him. | 9:16 | 21 s | ★★★ | 1 | stutter, tear, RGB split on the notes | script + plan, renderer: ok |
| 08 | [Die Orgel zerfällt](08-die-orgel-zerfaellt.md) | Six hundred years of decay in 35 s → "It still plays." | 9:16 | 35 s | ★★★ | 1 | mosh, pixel sort, scanlines, crush, tear | script + plan, **made as a draft with every effect** |
| 09 | [Licht aus](09-licht-aus.md) | Darkness; the pipes light up as they sound → a white flash shows how big the room is. | 9:16 | 21 s | ★★☆ | 1 | trails, note flash, white cut | script + plan, renderer: ok |
| 10 | [Die Orgel flieht](10-die-orgel-flieht.md) | "I just want a look at the trumpets." → they back away, and end up behind you. | 9:16 | 21 s | ★★★ | 3 | tear, RGB split | script + plan; **performed** take `10-flucht`, `nave` stands in |
| 11 | [Pfeifen werfen](11-pfeifen-werfen.md) | "Please don't try this in the real church." → a pipe flies across the cloister; then the shockwave. | 9:16 | 18 s | ★★★ | 3 | flash, mosh bloom, RGB split | script + plan; **performed** take `11-wurf`, `front` stands in |
| 12 | [Einsturz](12-einsturz.md) | "A perfectly normal chorale." → the pipes whirl and the organ collapses mid-chord. | 9:16 | 20 s | ★★★ | 1 | stutter, crush, flash | script + plan; check the choreography on channel 2 in the first render |

### Batch 3: viral hooks, fast cuts, loops

Built for the feed: the hook is on screen in the first second, cuts run at 0.5–1.5 s in the hook and the
build-up, every caption works with the sound off, there's a payoff near the end, and most end where they
begin so they loop. No voiceover; the captions carry them.

| # | Film | Hook → payoff | Kind | Length | ★ | ⚒ | Cutting | Status |
|---|------|---------------|------|--------|---|---|---------|--------|
| 13 | [Same riff, eight rooms](13-same-riff-eight-rooms.md) | *same riff, 8 rooms*, a new room every second note → a whip into the cathedral | montage, loop | 12 s | ★★★ | 1 | multicam on the notes (0.54 s), whip | script + plan, renderer: ok |
| 14 | [Wait for the 16-foot](14-wait-for-the-sixteen-foot.md) | *turn your sound up*, a thin flute → the 16′ drops in | twist | 12 s | ★★★ | 1 | jump cuts with punch-ins, flash + crush + stutter on the drop | script + plan, renderer: ok |
| 15 | [Poème électronique](15-poeme-electronique.md) | *Expo 58. A building made for one piece of music.* → rebuilt, with a 600-year-old organ in it | twist | 18 s | ★★★ | 1 | cuts every 1.5 s, whip | script + plan, renderer: ok |
| 16 | [The bellows guy takes a break](16-the-bellows-guy.md) | *POV: the guy pumping the bellows takes a break* → the chord runs out of wind | loop | 9 s | ★★☆ | 1 | three punch-ins | script + plan, renderer: ok |
| 17 | [One scale, eight rooms](17-one-scale-eight-rooms.md) | *one scale. eight rooms.*, one room per note → *which one wins?* | loop | 6 s | ★★★ | 1 | a cut on every note (0.5 s) | script + plan, renderer: ok |
| 18 | [Six dance moves](18-six-dance-moves.md) | *these organ pipes know 6 dance moves* → the organ collapses | montage | 23 s | ★★★ | 1 | cuts every 1.5 s, a title per move | script + plan; check the moves on channel 2 |
| 19 | [Pipe pool](19-pipe-pool.md) | *pool, but the balls are 15th-century organ pipes* → the break shot | twist | 15 s | ★★★ | 3 | one performed shot | script + plan; **performed** take `19-billard`, `orbit` stands in |
| 20 | [Something is off](20-something-is-off.md) | *something is off about these chords* → they come out of the reverb backwards | twist | 13 s | ★★☆ | 1 | jump cuts, mosh into slow motion | script + plan; check what patch 170 does |
| 21 | [Is your phone broken?](21-is-your-phone-broken.md) | *is your phone broken?* over a broken picture → *nope. that's the organ.* | loop | 9 s | ★★★ | 1 | jump cuts at 0.8 s, stutter, tear, crush | script + plan, renderer: ok |

### More ideas (no script yet)

| # | Film | Hook | Platform | Length | ★ | ⚒ | Status |
|---|------|------|----------|--------|---|---|--------|
| 22 | Helix: die Stimmung wird Raum | The pipes stand where their pitch is: a helix you walk around (patches *147*, *145*). | 9:16 | 25 s | ★★★ | 2 | ok for `rise`/`orbit`; a top view would need a take |
| 23 | Drei Arpeggiatoren | Three arpeggiators throw sparks through the room from one held chord (patches *207*, *217*). | 9:16 | 20 s | ★★☆ | 1 | check that the arpeggiators run from the held MIDI chord |
| 24 | I am sitting in a room | Lucier's piece played by the organ in the cathedral: each generation the room eats more of it (patch *63*). | 16:9, 9:16 | 45 s | ★★☆ | 1 | renderer: ok; datamosh one generation into the next |
| 25 | Vorher / nachher: die Klicks | The raw recordings click and thump; the declicked ones don't. A/B on the same chorale. | 9:16 | 20 s | ★☆☆ | 2 | needs a second sample folder with the raw recordings |
| 26 | Gleiten mit MPE | One finger slides a pipe from note to note on a LinnStrument (patch *188*). | 9:16 | 20 s | ★★★ | 2 | needs pitch bend and pressure from the MIDI file (notes only today) |
| 27 | Klangfeld | The Saal as a shimmering point cloud lit where the sound reaches it → it was the room all along. | 9:16 | 20 s | ★★★ | 2 | needs a way to switch `fieldOn` (a patch that saves it) |
| 28 | VR-Taumel | What your eyes see stops agreeing with your body: the Saal rolls, one eye lags behind. | 9:16 | 15 s | ★★☆ | 3 | needs the VR effects in film mode, or a take |
| 29 | Wachsen & Brechen | The organ grows pipe by pipe from one note → at full plenum it breaks into macroblocks. | 9:16 | 20 s | ★★★ | 2 | crush + mosh ready; needs a growing patch |
| 30 | Doppelbelichtung | Two rooms laid over each other, the same chorale in both → one of them is out of tune. | 9:16 | 20 s | ★★☆ | 2 | needs a blend transition held for a whole shot |
| 31 | 31 Töne in der Oktave | "This organ has 31 notes per octave now." → a chorale in 31-EDO that sounds strangely sweet. | 9:16 | 25 s | ★★☆ | 1 | renderer: ok if a 31-EDO patch exists |
| 32 | Konzert | Listeners join online and walk through the same Saal while the organ plays. | 16:9 | 60 s | ★★☆ | 3 | needs a real session, recorded by you |
| 33 | Was ist Rysum? (explainer) | Two minutes: the organ, the recordings, the Saal, the rooms, tunings. Stitched from 01–21. | YouTube 16:9 | 2:30 | ★★☆ | 2 | reuses the clips of the other plans |

Order to make them in: the loops and montages 17, 13, 21, 14 first (short, renderable now, the best bets for reach), then 01, 06, 07, 12, 15, 18, 09, 04, 05, 03, 08, 16, 20, and the performed ones 02, 10, 11, 19 after the take session below.

## Takes to record (one session)

A **performed** shot is played once by you in the standalone: walking, looking around, grabbing and
throwing pipes. Rysum records the take (your movements and inputs) and the film tool replays it
offline, frame by frame, so it comes out smooth and exact. Every other shot is **automatic** (a camera
preset) or a **card** (text on the Rysum black). Each script's table says which.

Record all of them in one sitting, about 15 minutes with retries. In the standalone's 3D view **F9**
starts and stops a take (a REC mark shows). Rysum saves it in `video-renders\takes\` (on this PC
`D:\RYSUM_plugin\video-renders\takes\`) with the date in its name: rename it to the name below
(`10-flucht.rysumtake`). `-Sheet`
lists the takes, says which are missing and prints a recorded take's acts (throws, shockwave) with their
times. Until a take is there, the shot's camera stands in, so a draft can always be made.

| Take | Film | Patch (loads the room) | Length | What to do |
|------|------|------------------------|--------|------------|
| `02-gang-kathedrale` | 02 | *52 Kathedrale* | ~30 s | walk slowly up the nave towards the organ; look up into the vault twice, stop once |
| `10-flucht` | 10 | *167 Fliehende Pfeifen* | ~20 s | walk towards the trumpets, follow them as they back away, then turn round slowly |
| `11-wurf` | 11 | *02 Plenum*, room Kreuzgang | ~16 s | grab a pipe, throw it across the courtyard, watch it, then the shockwave (`E`) |
| `19-billard` | 19 | *164 Rotunde – Billard* | ~14 s | shoot three pipes off the walls of the Rotunde, then the shockwave (`E`) at 10 s |

The full directions are in each script under *Performing the take*. A take holds the whole
performance: patch, room, your path, what you grabbed and threw, and the notes you played. It is
replayed exactly, from your own eyes (`"take_camera": "performed"`, the default) or from behind you
(`"follow"`). If you played no notes, the plan's music is laid under the take (`"take_sound"`: `auto`,
`take` or `plan`). The renderer checks every recorded keyframe while it replays.

## Recording the voiceover

- **Files:** `D:\RYSUM_plugin\video-renders\social\voiceover\<id>\<lang>_<slot>.wav`, for example
  `...\voiceover\01-zehn-kuehe\en_03.wav`. `.flac`, `.mp3` and `.m4a` work too. One file per slot.
  Take the slot numbers from the script's table or from `-Sheet`.
- **Length:** each slot has a maximum (the *max* column). A take that is longer is still used, but the
  script warns: it runs into what follows. Shorter is always fine.
- **Trim the silence** at the start of each take: the take starts at the slot's time, so a breath at
  the start comes out late. Half a second of silence at the end does no harm.
- **Several takes:** record into `en_03a.wav`, `en_03b.wav` …, listen, and copy the best to `en_03.wav`.
  Only the exact name is used.
- **Mono or stereo**, any sample rate: the script converts. A low cut at 80 Hz and a gentle compressor
  are applied to every take. The whole film is then set to −14 LUFS, as the apps expect.
- **Language:** English is the default (`-Lang en`); `-Lang de` switches the voice files (`de_…` instead of `en_…`), the captions and the
  subtitles. Both texts are in every plan.
- Lines are written to be spoken, not read: change the words freely (the plan's text only feeds the
  subtitles; edit the line in the `.json` too so the subtitles match).

## The Rysum look: captions, subtitles, cards

Everything written on screen looks like the plugin. It uses the plugin's own fonts (Rysum Fell, Roman and
Italic, and UnifrakturMaguntia, from `plugin/resources`, OFL) and the `col::` palette of
`plugin/source/Theme.h`: ink `#e9e7e2` on the near-black `#0d0d0c`, the rubric red `#a8442e` for
initials and rules, and the stop labels' paper `#e2e0da`. The definitions live in
`scripts/video/rysum-style.json`. Change a colour or size there and every film follows.

| Style | Looks like | Used for |
|-------|-----------|----------|
| `line` (default) | Rysum Fell, ink, soft dark halo, **red initial** | captions |
| `title` | Fraktur, large, red initial | names of rooms, figures, the *Rysum* wordmark |
| `sub` | Rysum Fell Italic | the voice subtitles |
| `small` | Italic, dim | small print under a title |
| `label` | Fraktur, dark on a paper plate | like a stop label of the plugin |
| `lower` | Roman, left-aligned, a thin red rule underneath | lower thirds (place, patch) |
| `hook` | Rysum Fell, larger, no initial | the first caption of a fast film, readable in a scroll |

Captions fade in and out over 0.28 s. A **card** is a shot of its own: the Rysum black with a faint
moving grain and a text on it (`{ "card": { "text": {…}, "style": "title", "sub": {…} }, "d": 3 }`).
It is used for title and end cards and for the turn in a weird film.

**Pacing and transitions** are written into each script's *Look* section. Batch 1 is calm, with
dissolves and dips to black. Batch 2 uses hard cuts on the note, `mosh` cuts and white flashes.

**Safe zones in 9:16:** nothing goes into the bottom quarter or the top strip, where the apps put their
buttons and the account name. `top` is at 10 %, `upper` at 22 % (the default), `center` in the
middle, `lower` ends at 66 %, the voice subtitles end at 73 % (`subtitle_bottom` moves them up, for
example above the Hex page). A draft (any take missing) always shows the voice lines as subtitles, so
it can be judged without sound. `-NoSubtitles` leaves them out.

## Effects: datamosh and other digital artifacts

The plan's `effects` list breaks the picture on purpose, each effect in a window of the film's
timeline. All of them are made with ffmpeg and a small Python script (`scripts/video/glitch.py`,
standard library only, nothing to install). They are **deterministic**: the same plan gives the same
film. Their colours come from the Rysum palette (the pixel sort is tinted rubric, the scanlines are the
Rysum black).

```jsonc
"effects": [
  { "type": "pixelsort", "t": 14.5, "d": 2.5, "dir": "v", "tint": 0.25 },
  { "type": "tear", "t": 24, "d": 6, "sync": "notes", "pulse": 0.1, "amount": 70 },
  { "type": "crush", "t": 25.8, "d": 1.2, "q": 31, "block": 3, "audio": true }
]
```

| Type | What it does | Settings (default) |
|------|--------------|--------------------|
| `mosh` | datamosh: the next shot's movement smears over the last one's picture | `q` (4), `cut`, `bloom` (repeat a frame's motion n times) |
| `pixelsort` | rows of pixels sorted by brightness, as if the picture melts | `dir` v/h, `lo` (0.25), `hi` (0.85), `tint` (0.2), `scale` (0.5) |
| `crush` | bitrate crush: big macroblocks | `q` (31), `block` (2) |
| `stutter` | the picture sticks and jumps | `hold` frames (4) |
| `rgbsplit` | red and blue pulled apart | `amount` px (14) |
| `tear` | lines torn sideways like a bad video signal | `amount` px (60), `band` |
| `scanlines` | dark lines like an old screen | `opacity` (0.45) |
| `trails` | bright things leave trails | `decay` (0.94) |
| `flash` | the frame flashes in a colour | `color` (rubric), `opacity` (0.3) |

- **On the music:** `"sync": "notes"` puts a short pulse on every note attack inside the window
  (`pulse` seconds long, `lead` seconds early), so the picture breaks exactly on the beat.
- **Cuts:** a shot's `"transition": "mosh"` is a datamosh cut; it adds the `mosh` effect around it.
- **Sound too:** `"audio": true` crushes the sound in the same window (bits, downsample).
- **Seed:** every effect has a fixed seed from the plan (`"seed"` sets it). `-NoEffects` leaves all
  effects out, for a clean version.

## How an edit plan is built

```jsonc
{
  "id": "03-ein-akkord-acht-raeume",          // also the folder of the voice takes and of the films
  "formats": ["vertical", "square"],          // vertical 1080x1920, square 1080x1080, landscape 1920x1080
  "fade_in": 0.2, "fade_out": 1.2,            // picture and sound, seconds
  "loudness": -14,                            // LUFS of the finished film
  "duck": { "db": -12, "fade": 0.3 },         // the organ under every voice slot
  "voice_db": 0,                              // the voice's gain before the mix
  "subtitles": true,                          // the voice lines on screen also in the finished film
  "subtitle_bottom": 0.63,                    // (optional) where they end in 9:16, as a share of the height
  "clips": [                                  // what RysumVideo renders (cached by its settings)
    { "id": "kapelle", "room": "Kapelle", "patch": "02 Plenum", "camera": "front", "view": "saal",
      "seconds": 5, "tail": 4, "start": 0, "tempo": 0, "output": "binaural", "ears": "camera",
      "besetzung": { "voices": [ { "track": "Akkord", "stops": ["praestant"] } ] },   // or a file in the repo
      "midi": { "bpm": 60, "tracks": [ { "name": "Akkord", "chords": [[[48, 55, 60], 2]] } ] } }
      // "midi": "bwv578.mid" takes a file from video-renders\midi; { "gen": "beispiel" } the example chorale
    { "id": "flucht", "take": "10-flucht", "camera": "nave", "patch": "167 Fliehende", "seconds": 20 }
      // a performed shot: replays video-renders	akes-flucht.*; the camera stands in while it is missing
  ],
  "shots": [                                  // in order; in/out are seconds of the clip
    { "clip": "kapelle", "in": 0, "out": 3 },
    { "clip": "krypta", "in": 0, "out": 2.6, "transition": "dissolve", "tdur": 0.5, "organ_db": -3 },
    { "card": { "text": { "de": "Sie spielt noch.", "en": "It still plays." }, "style": "title" }, "d": 3, "transition": "black" }
  ],                                          // transition: cut | mosh | dissolve | black | white | any ffmpeg xfade
  "effects": [ { "type": "tear", "t": 24, "d": 6, "sync": "notes", "pulse": 0.1 } ],   // see Effects above
  // fast cutting, in "shots":
  //   { "multicam": ["front", "orbit", "rise"], "in": 0, "out": 6, "cut": "notes", "every": 2, "min": 0.4,
  //     "zoom": [1, 1.25], "inner": "cut" }   cuts one stretch of music between clips (the same MIDI from
  //     other cameras or rooms) on the note attacks of the first clip, or every "cut" seconds; the zooms
  //     (punch-ins) cycle with the cuts. One clip in the list gives jump cuts.
  //   { "clip": "orbit", "in": 6, "out": 9, "speed": 0.6 }   slow motion (or > 1: faster), sound too
  //   "transition": "whip" (also whipright, whipup) a quick slide with an RGB split; "zoom" a zoom-in
  "captions": [ { "t": 0, "d": 3, "pos": "top", "style": "line", "text": { "de": "…", "en": "…" } } ],
                                              // pos: top | upper | center | lower; style: line | title | sub | small | label | lower
  "voiceover": [ { "slot": "01", "t": 0.4, "max": 2.4, "text": { "de": "…", "en": "…" } } ]
}
```

A clip's `seconds` and the shots' `in`/`out` count from its first note. Generated MIDI is rendered
with one second of silence before it (`"preroll": 1`, the default), because a film's light fades up
over its first 0.6 s; the script shifts the in and out points by that much. A MIDI file from
`video-renders\midi` is taken as it is, so leave its first shot at least 0.6 s in or start it with a
dissolve.

Times of captions and voice slots are on the finished film's timeline. A dissolve lets the next shot
begin `tdur` earlier, so the film is shorter by that much. The camera presets, rooms, views and the
Besetzung are those of `scripts/make-video.ps1` (see `plugin/README.md`, *Films*).
