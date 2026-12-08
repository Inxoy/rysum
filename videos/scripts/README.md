# Rysum – short films for Reels, TikTok, Shorts and YouTube

Ideas for short films about Rysum, ranked by **how striking** they are and **how easy** they are to
make. Each finished idea has a script here (`NN-name.md`, shot by shot, with the voiceover lines) and
an edit plan in `scripts/video/plans/NN-name.json`. The edit plan is the source of truth for timing:
`scripts/video/assemble-video.ps1` renders the clips, cuts them, puts your voice in, ducks the organ
under it, burns in the captions and writes the finished `.mp4`s.

**What you do:** record the voiceover lines (see *Recording the voiceover* below), drop the files into
the voiceover folder, run one command. Everything else is automatic.

```powershell
.\scripts\video\assemble-video.ps1 -Plan 01 -Lang de -Sheet     # what to record, and what is still missing
.\scripts\video\assemble-video.ps1 -Plan 01 -Lang de            # the film (a draft until every take is there)
.\scripts\video\assemble-video.ps1 -All -Lang de                # every film
```

The films land in `D:\RYSUM_plugin\video-renders\social\<id>\<id>_<lang>_<format>.mp4` (beside the
repository, never in it), with an `.srt` of the voiceover for the apps' own subtitles.

## The ideas

★ = how striking (out of 3), ⚒ = how much work beyond recording the voice (1 = none).
"Renderer: ok" means the film tool can already make every shot. Otherwise the line says what is still
missing in RysumVideo.

| # | Film | Hook | Platform, format | Length | ★ | ⚒ | Status |
|---|------|------|------------------|--------|---|---|--------|
| 01 | [Bezahlt mit zehn Kühen](01-zehn-kuehe.md) | "This organ is almost 600 years old, and the farmers paid for it with their ten best cows." | Reels / TikTok / Shorts 9:16, square for the feed | 31 s | ★★★ | 1 | script + plan, renderer: ok |
| 02 | [Eine Dorforgel in der Kathedrale](02-kathedrale.md) | Walking up the nave of a 90 m Gothic cathedral towards an organ that never stood there. | 9:16 and YouTube 16:9 | 38 s | ★★★ | 1 | script + plan, renderer: ok |
| 03 | [Ein Akkord, acht Räume](03-ein-akkord-acht-raeume.md) | The same chord, the same pipes, cut through eight rooms on the beat. | 9:16, square | 30 s | ★★★ | 1 | script + plan, **made end to end** |
| 04 | [Kopfhörer auf](04-kopfhoerer-auf.md) | "Headphones on." Every pipe is its own sound source, and they circle around you. | 9:16 | 21 s | ★★☆ | 1 | script + plan, renderer: ok |
| 05 | [Der Wolf in der Orgel](05-alte-stimmungen.md) | The organ is still in meantone: C major sounds pure, A♭ major howls. Then tunings no organ had. | 9:16 (3D Saal over the Hex page) | 32 s | ★★☆ | 1 | script + plan, renderer: ok |
| 06 | Poème électronique | Xenakis' Philips Pavilion from Expo 58, rebuilt, with a 15th-century organ in it (patch *198*). | 9:16, 16:9 | 40 s | ★★★ | 1 | idea; renderer: ok (patch 198, room Philips-Pavillon, `orbit`) |
| 07 | Der Kalkant geht | The bellows boy stops pumping: the wind runs out mid-chorale and the organ sinks (patch *148*). Funny, 15 s, loops well. | 9:16 | 15 s | ★★☆ | 1 | idea; renderer: ok (patch 148, chorale, `front`) |
| 08 | Helix: die Stimmung wird Raum | The pipes stand where their pitch is: a helix you walk around, the Erzeuger-Gitter from above (patches *147*, *145*). | 9:16 | 25 s | ★★★ | 2 | idea; renderer: ok for `rise`/`orbit`; wants a top-down camera (`top`) |
| 09 | Drei Arpeggiatoren | Three arpeggiators throw sparks through the room from one held chord (patches *207*, *217*). | 9:16 | 20 s | ★★☆ | 1 | idea; renderer: ok if the patch's arpeggiators run from the held MIDI chord (check the first render) |
| 10 | I am sitting in a room | Alvin Lucier's piece played by the organ in the cathedral: each generation the room eats more of it (patch *63*). | 16:9, 9:16 | 45 s | ★★☆ | 1 | idea; renderer: ok |
| 11 | Vorher / nachher: die Klicks | The raw recordings click and thump; the declicked ones don't. A/B on the same chorale, waveform on screen. | 9:16 | 20 s | ★☆☆ | 2 | idea; **needs** a second sample folder with the raw recordings (`--samples` already takes one) |
| 12 | Gleiten mit MPE | One finger slides a pipe from one note to the next on a LinnStrument; the pipe bends like a voice (patch *188*). | 9:16 | 20 s | ★★★ | 2 | idea; **needs** RysumVideo to pass pitch bend, pressure and CC from the MIDI file (it passes notes only) |
| 13 | Pfeifen werfen | Grab a pipe, throw it across the Saal, hear it fly past; then the shockwave (`E`) scatters them all. | 9:16 | 15 s | ★★★ | 3 | idea; **needs** scripted interactions in RysumVideo (grab/throw/shockwave at given times) |
| 14 | Klangfeld | The same Saal as a shimmering point cloud lit where the sound reaches it. | 9:16 | 20 s | ★★★ | 2 | idea; **needs** a way to switch `fieldOn` (a `--set param=value`, or a patch that saves it) |
| 15 | VR-Taumel | What your eyes see stops agreeing with your body: the Saal rolls, one eye lags behind. | 9:16 | 15 s | ★★☆ | 3 | idea; **needs** the VR effects in film mode |
| 16 | Konzert | Listeners join online and walk through the same Saal while the organ plays. | 16:9 | 60 s | ★★☆ | 3 | idea; needs a real session, so screen recording by you: the one film that can't be fully automatic |
| 17 | Was ist Rysum? (explainer) | Two minutes: the organ, the recordings, the Saal, the rooms, tunings, how to get it. Stitched from 01–10. | YouTube 16:9 | 2:30 | ★★☆ | 2 | idea; reuses the clips of the other plans |

Order to make them in: 03 (done end to end; check it), 01, 02, 04, 05, then 06, 07, 10 (each
renderable as it is, about an hour of writing per plan from the scripts above), then the ones that
wait for the renderer.

## Recording the voiceover

- **Files:** `D:\RYSUM_plugin\video-renders\social\voiceover\<id>\<lang>_<slot>.wav`, for example
  `...\voiceover\01-zehn-kuehe\de_03.wav`. `.flac`, `.mp3` and `.m4a` work too. One file per slot.
  Take the slot numbers from the script's table or from `-Sheet`.
- **Length:** each slot has a maximum (the *max* column). A take that is longer is still used, but the
  script warns: it runs into what follows. Shorter is always fine.
- **Trim the silence** at the start of each take: the take starts at the slot's time, so a breath at
  the start comes out late. Half a second of silence at the end does no harm.
- **Several takes:** record into `de_03a.wav`, `de_03b.wav` …, listen, and copy the best to `de_03.wav`.
  Only the exact name is used.
- **Mono or stereo**, any sample rate: the script converts. A low cut at 80 Hz and a gentle compressor
  are applied to every take. The whole film is then set to −14 LUFS, as the apps expect.
- **Language:** `-Lang de` or `-Lang en` picks the voice files (`de_…` or `en_…`), the captions and the
  subtitles. Both texts are in every plan.
- Lines are written to be spoken, not read: change the words freely (the plan's text only feeds the
  subtitles; edit the line in the `.json` too so the subtitles match).

## Captions and safe zones

Captions are burnt in with IBM Plex Sans Condensed (from `plugin/resources`, OFL). In 9:16 nothing goes
into the bottom quarter or the top strip, where the apps put their buttons and the account name:
`top` is at 10 %, `upper` at 22 %, `lower` ends at 66 %, the voice subtitles end at 73 %. A draft (any
take missing) always shows the voice lines as subtitles, so it can be judged without sound.
`-NoSubtitles` leaves them out.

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
  ],
  "shots": [                                  // in order; in/out are seconds of the clip
    { "clip": "kapelle", "in": 0, "out": 3 },
    { "clip": "krypta", "in": 0, "out": 2.6, "transition": "dissolve", "tdur": 0.5, "organ_db": -3 }
  ],                                          // transition: cut | dissolve | black | white | any ffmpeg xfade
  "captions": [ { "t": 0, "d": 3, "pos": "top", "style": "line", "text": { "de": "…", "en": "…" } } ],
                                              // pos: top | upper | center | lower; style: title | line | small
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
