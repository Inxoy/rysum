# Rysum – organ plugin (VST3 + Standalone)

Sample-based plugin of the Rysum organ (c. 1457, ¼-comma meantone, a′ ≈ 444.5 Hz),
7 stops, short octave C/E – a″ (41 keys), with a key-click/noise layer, per-pipe
placement in stereo or AmbiX up to 7th order, moving pipes and a degradation
("Verfall") section.

## 1. Build (Windows, once)

Needs: Visual Studio 2022 (workload "Desktop development with C++") and CMake.
Git is **not** needed – JUCE is downloaded as a zip on the first configure.

Open **PowerShell** and run:

```powershell
cd D:\RYSUM_plugin\rysum_plugin\plugin
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The first `cmake -B build …` downloads JUCE (~100 MB) and takes a few minutes.
The build itself takes a few minutes too. When it is done you have:

| what | where |
|---|---|
| VST3 plugin | `build\Rysum_artefacts\Release\VST3\Rysum.vst3` |
| Standalone app | `build\Rysum_artefacts\Release\Standalone\Rysum.exe` |
| effect version (for audio tracks) | `build\RysumFX_artefacts\Release\VST3\Rysum FX.vst3` |

The effect version **Rysum FX** is the same plugin as an audio effect (see *Eingang* below).
To build only the instrument (faster), configure once with `-DRYSUM_BUILD_FX=OFF`.

After changing code, only the second command (`cmake --build build --config Release`) is needed.

### Trying a new version next to the stable one

Build a second copy called **Rysum Dev** into its own folder. It has its own plugin ID, so
Reaper lists both and your old projects keep using the stable "Rysum":

```powershell
cd D:\RYSUM_plugin\rysum_plugin\plugin
cmake -B build-dev -G "Visual Studio 17 2022" -A x64 -DRYSUM_DEV=ON
cmake --build build-dev --config Release
```

Result: `build-dev\Rysum_artefacts\Release\VST3\Rysum Dev.vst3`. Add
`D:\RYSUM_plugin\rysum_plugin\plugin\build-dev\Rysum_artefacts\Release\VST3` to Reaper's VST
paths once and re-scan. When you're happy with a new version, rebuild the stable one
(`cmake --build build --config Release`, with Reaper closed).

## 2. Use it in Reaper

Either copy the whole `Rysum.vst3` folder to `C:\Program Files\Common Files\VST3`
(needs admin rights), **or** add the build folder to Reaper:
*Options → Preferences → Plug-ins → VST → Edit path list → add*
`D:\RYSUM_plugin\rysum_plugin\plugin\build\Rysum_artefacts\Release\VST3`, then *Re-scan*.

The plugin finds the samples by itself in `D:\RYSUM_plugin\rysum_plugin\samples_declicked_loudnorm`
(the library as released, see below) or, without it, in `D:\RYSUM_plugin\rysum_plugin\rysum-samples`
(the output of `scripts/rysum_preprocess.py`, run from the repository root). A session or Reaper project
that remembers a folder keeps it. If they are somewhere else, click
**Samples-Ordner …** on the Spieltisch page and choose the folder that contains
`rysum_samples.json`.

Two derived libraries can be loaded the same way (both are made from a copy, the recorded
library is never changed): `samples_declicked` (the key clicks taken out of the pipes,
`scripts/declick_learned.py apply --write-lib`) and `samples_declicked_loudnorm` (the same, with
every pipe of a stop equally loud: `scripts/loudness_normalize.py`). The loudness is Zwicker's
(ISO 532-1, in sone) of each pipe's sustain; each pipe gets the gain that brings it to the median
of its stop, so the stops keep their balance and only the differences from key to key go
(they were up to 1.7 doublings of loudness, the Gedackt; gains -7.1 to +9.6 dB). The recorded
library keeps the organ's own voicing. `scripts/declick_layers.py` makes a better declicked copy
of it (thump and loop ticks gone, the tone untouched; see the paper, *Declicking*); choose its
folder with **Samples-Ordner …** to compare.

When a key is let go, the voice enters the recorded release in phase with what it is playing (else
the two would cancel each other for some 20 ms at every few key-ups), and the oldest tails fade out
before the 384 voices run out, so a new note never cuts one off.

### Stereo
Output "Stereo" (dropdown at the top right). The plugin writes to channels 1/2.

### Ambisonics (AmbiX, ACN/SN3D)
1. Set the track to enough channels: click the track's **Route** button →
   *Track channels*: 4 (1st order), 9, 16, 25, **36 (5th order)**, 49 or 64 (7th order).
2. In the plugin choose the output format in the dropdown at the top right (Stereo or
   AmbiX 1–7; AmbiX 6 and 7 are at the end of the list). Next to it you see how many channels
   that needs; it turns white with a warning if the track has fewer.
3. Decode after the plugin, e.g. IEM *BinauralDecoder* (headphones) or *AllRADecoder*
   (speakers) – the format is the same as the IEM suite (ACN order, SN3D).

The plugin's output bus is declared as 5th-order Ambisonics (36 ch), so projects keep their
pins; it accepts up to 64 channels where the host offers them (the listener plugin *Rysum Konzert*
declares 64). The orders nest: the first 36 channels of AmbiX 7 are exactly AmbiX 5, so a 7th-order
signal can feed a lower-order decoder as it is. AmbiX 7 costs about 15 % more CPU than AmbiX 5
(the room's reflections stay at up to 3rd order, the direct sound of each pipe uses all orders).
In stereo and binaural mode only channels 1/2 carry sound.

### Binaural (headphones) – also in Ableton and the standalone app
Output "Binaural (Kopfhörer)". The plugin renders Ambisonics internally and decodes it to
two ears with head-related transfer functions, so a normal stereo track is enough (Ableton,
Reaper stereo track, the standalone app – which starts in this mode). Settings are on the
**Klang** page (*Kopfhörer*):
- *Ordnung* 1–5 (default 3): higher = sharper directions, more CPU.
- *SOFA laden …*: your own HRTF set in the SOFA format (convention SimpleFreeFieldHRIR, e.g.
  an individually measured one or one from the SOFA databases); *FABIAN* goes back to the
  built-in set. The file path is saved with the project (not in patches).
- *Kopfdrehung*: turns the whole scene as if you turned your head (also a modulation target –
  an LFO on it is a quick way to check what is where).
- *Diffusfeld-Entzerrung* (on): removes the average colouration of the HRTF set, for
  diffuse-field-tuned headphones. Off = the dummy head as measured.

How it works – the same approach as the IEM *BinauralDecoder*: from the HRTF set the plugin
computes a magnitude-least-squares (MagLS) decoder for the chosen order (Schörkhuber,
Zaunschirm & Höldrich 2018): below ~620 Hz × order the HRTFs are fitted exactly (correct
interaural time differences), above only their magnitude (no dull treble at low orders), then
the diffuse-field energy is matched. This takes about half a second in the background whenever
the order, the HRTF or the sample rate changes. The built-in HRTF is the **FABIAN** head and
torso simulator of the TU Berlin (2000 of the 11 950 measured directions). Latency of the
binaural decoder: 128 samples.

### Two loudspeakers (transaural) – the binaural image over a pair of speakers

Output *Transaural (2 LS)*, or *Transaural an* on the Klang page (box *Zwei Lautsprecher*, below
Freeze). It is the binaural mode – same order, HRTF (FABIAN or an own SOFA file), Kopfdrehung,
Diffusfeld-Entzerrung – followed by a crosstalk cancellation: each speaker also reaches the far
ear, a little later (the ITD) and quieter (the head shadow); two filters (on (L+R)/2 and (L−R)/2)
cancel that path, so each ear gets (nearly) only its own binaural channel.
- *Lautsprecher bei* ±10…150° (default ±90°: the two speakers on opposite sides of the room,
  facing each other, you in the middle between them – a good layout for this, because the head
  already shades each ear from the far speaker);
- *Übersprechen aus* 0–100 %: 0 % = the binaural signal plainly over the speakers, 100 % = full
  cancellation (more spatial, more sensitive to where you sit);
- *höchste Anhebung* 3–20 dB: cancellation needs a bass lift in the side signal (the head is
  small against long waves); this limits it (regularised inverse). Below ~80 Hz and above ~12 kHz
  the filters fade to plain;
- *Seitenklang ausgleichen*: also takes out the colour of the speakers' own direction (the
  near-ear HRTF at the angle, 1/3 octave smoothed, at most ±10 dB).

The filters come from the HRTF in use at the set angle: the measured far-ear/near-ear ratio with
the ITD taken out, smoothed over 1/12 octave, regularised; designed in the background (a few
hundred ms) and crossfaded in. Extra delay: 5.3 ms. Against FABIAN itself the far ear drops from
−13 dB to −28 dB at ±90° (250 Hz–6 kHz; −13 → −26 dB at ±60°, −7 → −20 dB at ±30°) – with a real
head and a real room expect less, and the effect is best on the line between the speakers,
equally far from both.

### Gelernter Raum – two loudspeakers without a sweet spot

Output *Gelernter Raum (2 LS)*, or *Gelernter Raum an* on the Klang page (box *Zwei Lautsprecher*,
next to *Transaural an*). Transaural is exact but only in the middle between the speakers. This
mode gives that up: the directions are coded only in cues that arrive the same from any seat,
and you learn the code, the way people get used to changed ears (Hofman et al. 1998).
- **left / right** is only a level difference between the speakers (*links/rechts*, default
  ±12 dB for a sound fully from the side). There are no time differences of any kind: both
  speakers get the same phase.
- **front / back** (code *Blauert*) uses exaggerated directional bands after Blauert. In front
  there is more energy around 350 Hz and 3.8 kHz, behind more around 1 kHz and 11 kHz, and the
  front is a little brighter.
- **up / down**: a broad notch (½ octave) moves from 5 kHz at −45° to 12 kHz at +60°. Above about
  +45° there is also a band around 8 kHz ("overhead").

The spectral cues are the same in both speakers; only the level differs. So a direction's two
feeds differ by a gain alone. The design is sampled on ~2000 directions and handed to the same
MagLS builder as an HRTF set (without diffuse-field EQ). The whole Ambisonics field then carries
the code: pipes, Saal, IR, Eingang, Wolke and effects.

Settings:
- *Code* (append-only):
  - *Blauert*: as above.
  - *Kerbe*: the height notch only.
  - *Formant*: vowel-like formants per direction, F1 by height and F2 from back to front. It is
    stronger and easier to learn.
  - *Datei*: your own design (JSON; load it with *…* next to the code). The format:
    ```json
    { "name": "Meine Kerbe", "version": 2, "lrDb": 12,
      "bands": [ { "hz": 3500, "octaves": 0.8, "db": 6, "toward": { "az": 0, "el": 0 },
                   "shape": "cap", "focus": 2 } ],
      "notch": { "hzLow": 5000, "hzHigh": 12000, "elLow": -45, "elHigh": 60, "db": 15, "octaves": 0.5 } }
    ```
    The fields:
    - *linear* weights a band by the cosine to *toward* (the opposite side gets the inverse).
    - *cap* weights it by ((1 + cos)/2)^focus.
    - All dB values are scaled by *Deutlichkeit*.

  Every code has an id with a version (*blauert-v1*, *datei:Meine Kerbe-v2*). The Hörschule logs
  it, because learning depends on the code staying the same.
- *Deutlichkeit* 0–200 %: 0 = plain stereo (level only), 100 % = the code, 200 % = exaggerated.
  It can be automated. A change rebuilds the filters (under a second), which then cross-fade in
  over 50 ms.
- *links/rechts* 0–24 dB, *Höhen-Spanne* and *vorn/hinten* 0–200 %.
- *Ordnung* 1–5 (default 3).

The late reverb (the Saal's tail, an IR) is decoded apart. Each speaker then sends it through its
own short burst of decaying noise, so the two speakers' reverb is uncorrelated: −0.03 measured in
the plugin, against 0.75 for a diffuse field through the decoder alone. It carries the
envelopment, which does not depend on the seat. Flüstern is off in this mode, because its ear
signals carry time differences. These settings are not stored in patches or scenes.

Measured offline (`RYSUM_ONLY_LEARNED=1 RysumRenderTest`):
- At order 3 the decoder reproduces the design within 0.5 dB RMS (1/3 octave, 250 Hz–12 kHz,
  ten directions). The worst bin is 3.7 dB, at the notch.
- The left/right level is within 0.2 dB.
- The lag between the speakers is 0 in every direction.
- Order 1 smears the notch (13 dB off).

**Hörschule** (*Hörschule …* in the box) is a page for learning and testing the code. At the top
you type the *Person* and the *Sitzplatz*; both go into the log. The side has three tabs.

*Training*: a sound plays from a direction, dry, ±6 dB at random so loudness is no cue. You click
the direction on the top view and the height on the strip beside it, then press Space (*R* plays
it again).
- **Sounds**: *Orgelpfeifen* (the default) are the organ's own samples, a random stop and key each
  time, from their onset and held on their loop. The alternatives are *Rauschen* (a noise burst),
  *Ton* (an organ-like tone) or all in turn.
- **bewegt**: the sounds travel. Each trial is an eased arc of 2.4 s, 60–150° around and to
  another height. You answer where it *ended*, and afterwards the page draws the way it took.
  Moving sounds are much easier to follow, and they teach how the code changes along the way.
- **Modes**:
  - *Vorführen* plays the directions in turn and shows them. With *bewegt*, one sound travels
    slowly all round (every 12 s) and up and down (every 24 s), with the marker following it.
  - *Erkunden* plays a pipe for as long as you like. Drag it around on the circle and the strip
    and hear each direction. With *bewegt* it circles by itself when you let go, and *R* takes
    another pipe. Nothing is logged.
  - *Üben* shows the answer after each try. It starts with four directions (front, back, up, down),
    then eight, then any direction: 8 of the last 10 right moves up a level, under 4 moves down.
  - *Test*: 24 sounds from any direction, without feedback.
  - *Vergleich*: the same test in Stereo, Transaural and Gelernter Raum, in random order, 12 sounds
    each. The output is switched for it and set back afterwards.

*Eigener Code*: each participant builds their own code, saved under their name.
- Start from a template (*Blauert-ähnlich*, *nur Kerbe*, *leer*).
- Set the level difference *links/rechts*.
- Add up to six bands. Each band has a centre, a width in octaves, a strength in dB, the direction
  where it is strongest (azimuth, height) and a shape: *lin* is strong in that direction and
  inverted on the opposite side; *Kappe* acts only around that direction.
- The height notch has its frequency at the lower and upper height, its depth and its width.

Every change is heard at once: the output must be Gelernter Raum (*Mit diesem Code hören* sets it),
and the code switches to *Datei*. *Speichern* writes `Documents/Rysum/Hörschule/Codes/<Person>.json`
as the next version. Typing a person's name loads their saved code. The log records the code as
`datei:<Person>-v<n>`, and a change not yet saved as `…-v<n+1>-entwurf`.

*Ergebnisse*:
- The mean error per session over the days, for the person above or for everyone.
- A table by person, code and output, with practice (ü) apart from tests (t): mean error, share of
  front/back confusions, number of answers.

Every answer is appended to `Documents/Rysum/Hörschule/<date>.csv` with these fields: time, session,
mode, code id and version, output, true and answered direction, angle error, front/back confusion,
reaction time, seat, level, stimulus (0 noise, 1 tone, 2 pipe), roving, person, moving, and the
start of a moving sound.

**Sweet-spot map** (`scripts/sweetspot_map.py`, needs numpy and matplotlib): a free-field model
with two speakers and a listener anywhere around the middle, using FABIAN HRTFs to each speaker
from that listener. It reads the cues each method delivers to the ears (notch frequency, the
3.8 k/1 k band ratio, the level difference between the ears) and maps how far they drift from the
middle. The method's cue error, averaged within 1 m of the middle (speakers ±30° at 2 m):

| cue | Gelernter Raum | Binaural→Transaural |
|---|---|---|
| level difference between the ears | 2.0 dB (48 % of the area within 3 dB) | 3.8 dB (5 %) |
| notch frequency | 0.12 octave | 0.17 octave |
| band ratio 3.8 kHz / 1 kHz | 3.6 dB (45 % within 3 dB) | 3.5 dB (21 %) |

So the level difference holds much better off the middle. The front/back band ratio drifts about
as much as with transaural: the comb filtering between the two speakers reaches its bands.
With the two speakers' coded sound treated as uncorrelated above 2 kHz (`--decorrelate-above
2000`, the limit of the outline's "partial decorrelation"), the band ratio drifts only 2.2 dB, and
80 % of the area stays within 3 dB. The plugin does not do this to the direct sound yet.
This is a model, not a listening test.

### Loudspeakers (AllRAD) – a speaker array straight from the plugin or the standalone app
Output "Lautsprecher". The plugin decodes its Ambisonics to your loudspeaker layout, the
approach of the IEM *AllRADecoder* (Zotter & Frank 2012): a dense virtual sphere (5000
directions) is decoded with max-rE weighting and every virtual loudspeaker is panned to the real
ones with VBAP (triangulated convex hull). Where there are no loudspeakers (below a dome, behind
a frontal setup) imaginary loudspeakers fill the gap; their signal is dropped. The decoder output
is normalised to the same loudness as stereo / binaural.

Set it up on the page **Lautsprecher** – click the channel display next to the output menu
(top right), or *Lautsprecher (AllRAD) …* on the Klang page:
- *Vorlage*: stereo, quad, 5.1, 7.1.4, octagon, cube, octagon + 4, a 19-speaker dome;
  *IEM-Datei laden / Speichern*: layouts in the JSON format of the IEM Plug-in Suite (files
  from the AllRADecoder work directly, and the other way round).
- The list: output channel, azimuth (0° = front, +90° = left), elevation, distance, gain,
  imaginary – double-click a value to type a new one. *+ Lautsprecher*, *Entfernen*. In the map
  loudspeakers can be dragged.
- *Ordnung* 1–5, *Abstand ausgleichen* (closer loudspeakers quieter and delayed, as if all stood
  as far away as the farthest).
- *Test* puts noise (about −20 dBFS) on the selected loudspeaker's channel; *Rundgang* moves
  it to the next one every second – to check the wiring.
- *Höhe auf dem Ring* (layouts without height: every loudspeaker within ±20°): a horizontal ring
  cannot place a sound above or below, so this carries the elevation as a timbre – the moving
  notch of *Gelernter Raum* (15 dB deep, 5 kHz at −45° up to 12 kHz at +60°, a lift at 8 kHz
  overhead). The decoder is split into nine elevation bands of 20°, each filtered by its notch;
  the control blends from the plain decode, so height can be faded in and out on a ring that
  physically has none.
- The map shows the triangulation and the decoder's energy (red = quieter, white = louder than
  the mean); below it the energy spread and the localisation (rE) error.

The layout belongs to the project (not to patches) and the last one is remembered for new
instances (`Documents\Rysum\Lautsprecher.json`). In Reaper give the track as many channels as
the highest loudspeaker channel.

### ASIO (standalone app, Windows)
The standalone app is built with ASIO (JUCE 8 brings Steinberg's ASIO headers): *Options →
Audio/MIDI settings → Audio device type: ASIO*, choose the driver and the output channels –
with *Lautsprecher* this plays a speaker array directly. (Build without it: configure once with
`-DRYSUM_ASIO=OFF`.)

## 3. The pages

**Top bar, next to the patches:**
- *Tastatur*: play with the computer keyboard. `A W S E D F T G Z H U J K O L P` = C up to
  d♯ of the next octave (German layout: Z is the black key between G and H), `Y` / `X` = octave
  down / up (the button shows the octave), `C` / `V` = softer / harder touch (key clicks). In a
  host click into the plugin window first; in Ableton switch off Live's own computer MIDI keyboard
  (the keyboard button at the top right of Live) so the keys reach the plugin.
- *Halten*: strike a key twice quickly and the note stays down, as if you kept holding it – the
  pipes sound normally (no Freeze), so you can pull stops, change the wind and modulate with free
  hands. Strike it once more to let it go; switching *Halten* off lets all held notes go. The
  button shows how many notes are held. Works with MIDI, the computer keyboard and the keyboard
  on the Spieltisch page.
- *Zufall* (dice): random settings. *Sanft* takes small steps away from the current sound,
  *Wild* sets everything anew – but playable: at least one stop pulled, stop volumes between
  −12 and +6 dB, stop wind at least 30 %, slow movement, effects either off or moderate.
  Below in the menu: which areas are diced (Register, Raum, Saal, Klang, Traktur und Verfall,
  Effekte, Modulation, Lucier – Saal and Lucier are off at first). Never touched: master volume,
  output, tuning, MIDI, Freeze, the pipe layouts. Ctrl+Z takes it back.
- *Alles* (next to *Zufall*): dices everything at once, wildly – every area whatever the menu
  says, and also the arrangement of every stop's pipes (*Anordnung* with width, centre, height,
  spread, distance), the three arpeggiators (which stops they play, step, rhythm, tempo) and the
  global tempo. Still playable (at least one stop pulled, as with *Wild*). Never touched: master
  volume, output, tuning, MIDI, Freeze, the scenes, the VR effects. Ctrl+Z takes it back.
- **The organ itself**: click the *Rysum* in the top left. A page about the organ in Rysum –
  its history, the stops and where their pipes come from, photos. Click *Rysum* again to go back.

- **Full screen** (the square at the far right of the top bar, or `F11`): the whole interface fills
  the screen the plugin window is on, scaled up as far as the screen allows. `Esc`, `F11` or the button
  again brings it back into the plugin window. While it is full screen, the plugin window just shows
  where it went; clicking it also brings the interface back. This works the same in Reaper, Ableton
  and the standalone app. The interface is 16:9 (1280 x 720), so on a full-HD screen it fills the
  whole screen at 1.5x.
- **Several windows** (the button under it, two small frames; or a right click on a page's tab): any page in a
  window of its own, on any screen. *Show all pages* gives every page a window and spreads them over the screens the
  main window is not on (with one screen: over that one). *3D Saal immersive on screen n* puts the 3D view alone on a
  screen while you work in the other windows: `Esc` gives the mouse back and the picture stays, a click into it goes on
  walking, a second `Esc` leaves it. Every window can also go full screen (`F11`). The 3D view, the timeline, the
  recordings and the hexagonal keyboard are open in one window at a time: asking for them elsewhere brings that window
  to the front. The standalone program opens the windows again at its next start (switched off in the same menu); in a
  DAW they belong to the plugin window and close with it. Every window costs some drawing.
- **Window size**: the first time, the plugin window opens about as large as the screen allows
  (on a 1920 x 1080 screen roughly 1.3x). Drag the corner to change it (half to twice the size); the
  size you leave it at is remembered for every new instance (`Documents/Rysum/Fenster.xml`;
  delete that file to get the automatic size again).

**Every slider:** click its value to type a number (in the units shown: `50` on a % slider
= 50 %, `300 ms` or `1.5 s`, `440` on the Stimmton = A4 in Hz, `22` on Abtastrate = 22 kHz),
Return applies. Double-click the slider = default. Right-click = modulation.

**Stops:** eight – the seven recorded ones plus a *Praestant 16′*, made from the Praestant 8′
samples played an octave lower (it comes first in the lists; its parameters are added after the
others, so older projects and patches still load). Default volumes are set so all stops start
about equally loud (measured K-weighted loudness of all pipes, including their default distance).

**Glocken** (Spieltisch, the knob after the Vox humana; settings under *Gl. …*): a struck register
made by synthesis, for bright, transient sounds that place well in the room.
- **The sound:** every note is a body ringing in its own modes. It is struck by a mallet, a short
  pulse that excites the modes; the shorter the pulse, the brighter the note.
- **Materials:**
  - *Glocke*: a church bell's partials. Hum, prime, minor third, fifth, nominal and the ones above.
  - *Stab*: a metal bar, as in a glockenspiel.
  - *Holz*: a tuned wooden bar, as in a marimba.
  - *Platte*: a plate, with dense partials.
  - *Schale*: a singing bowl. Its long partials sound in beating pairs.
- **Settings:**
  - *Schlegelhärte* and the velocity set the contact time (5 ms to 0.12 ms).
  - *Anschlagstelle* sets which partials ring; *Schlag* sets the mallet's own knock.
  - *Nachklang* and *Dämpfung der Höhen* set how long it rings.
  - *Schimmer* splits partials into beating pairs and detunes them a little.
  - *Dämpfer beim Loslassen*: 0 lets the note ring on, 100 % stops it at key-up.
- **In the room:** every note is its own source. It stands where the pipe of a chosen stop (*Ort*)
  stands for that key, moves with that stop and sounds in its Saal. It has its own early
  reflections and reverb send. *Teiltöne verteilen* moves the upper partials up to ±70° to both
  sides of the note.
- **Playing:**
  - It plays on every MIDI note, not only the organ's 41 keys, in every tuning: free tunings,
    31-EDO, Scala and MTS-ESP.
  - MPE bend retunes a ringing note without a new stroke.
  - The note arpeggio plays it. The stop arpeggio and *Noten auf einzelne Pfeifen* don't.
  - Striking a note that is still ringing hits the moving body again.
  - Each stroke starts at its exact sample.
- **Limits:** up to 48 notes at once; the quietest one gives way.

**Wind** (Spieltisch, above *Testton*): the organ's wind supply, on or off.
- **Off:** the blower coasts down over about a quarter of a minute, and its noise with it. The
  reservoir sinks; its own leaks and every sounding pipe take from it, so a big chord empties it
  sooner. The pressure sags slowly with it, from early on: a held chord of eight notes holds for
  about half a minute, then thins out and is silent after about a minute.
- **Auslauf** (under the button, 10 s to 10 min, 1 min by default): how long that takes – about how
  long a held chord lasts once the wind is off.
- **Each pipe on its own:** each pipe needs a little more or less pressure to speak, the big pipes a
  little more, and gets the falling pressure a little late, by its own way through the wind trunks.
  So the pipes starve close together, each only slightly after the other (the big ones a moment
  first): flatter, unsteady, duller, quieter, then silent. The wind chests and leaks fall quiet
  with the pressure.
- **On:** the blower comes up to speed, the reservoir fills and the pipes speak again.
- With the wind on, the sound is unchanged. *Größe des Balgs* (Lebendige Orgel) also sets how long
  the reservoir lasts.

**Scenes** (Spieltisch, under *Ausgang*): four snapshots *A–D* of the whole sound – every
slider and switch except master volume, output, tuning and MIDI (not the pipe layouts, drawn
paths and routings: those stay). Click an empty letter = store the current sound there (and go
there); click a stored one = go there; right-click = store again / clear. *Überblenden* blends
between the stored scenes (empty ones are skipped): sliders glide, switches change half way.
It is a normal parameter – automate it, learn a MIDI fader for it, or let an LFO wander through
the scenes. Only moving it blends: between two moves you can change the sound freely and store
it. Scenes are saved in the project and in patches.

**Reparatur** (right of the scenes, or **F9** anywhere): all decay of the sound off at once –
*Verfall* (amount, Stottern, Schnitte, Lücken, Übersteuern), *Verfall · Raum* (all seven) and the
sound's glitches – and the amount of every modulation routing aimed at them set to 0 (the routing
stays), so no LFO brings it back. Lanes of the *Verlauf* on these controls still play; stop the
Verlauf first if it carries decay. The audio counterpart of *Alles ruhig* in VR.

**Absturz** (beside it, or **F8**): a staged crash, the machinery shown. The last moment of the
output loops (*Schleife*, 5–500 ms, the buzz of a hanging machine) for *Hängt* seconds, then
*Stille*, then everything comes back with a short fade-in. In the standalone app the window
really freezes meanwhile (*Fenster friert ein*; Windows greys it and writes "Keine Rückmeldung"
after about five seconds – don't click it, the keys still work). **Esc** ends it at once, **F9**
ends it and repairs the sound; it never lasts longer than a minute. *Danach* may go to a scene
A–D. Right-click the button for these settings. *Absturz los* is a parameter: a MIDI button or a
step in the Verlauf can crash it on cue. In a DAW only the sound crashes.

**Spieltisch** – click the stop knobs (photos) to pull/push stops. Under every stop:
*Lautst.* (volume, −48…+12 dB) and *Wind* – how far the stop is drawn: below 100 % the
pipes get quieter, flatter, unsteady and duller, at 0 % they are silent (move it while
holding chords). *Traktur* is the noise layer (key click; *Klick → ins Anschlagen*: how much of the key-down
and the key-up click comes from the pipes instead of the console – that part is heard from every
pulled pipe of the key at once, each in its direction and as loud as its distance makes it, with
its reflections from where the pipes stand; release click, stop-pull sound, *Motor*: how loud the organ's
motor is heard, the blower behind the pipes, from silent (0 %) through quietly
beneath a soft stop (50 %) to a little louder than a single soft pipe (100 %) – only that,
the pipes stay exactly as they are). The recorded clicks are tidied when the library loads:
recordings of the noise floor or of a late event are left out, and the rest keep their own level
within 6 dB of the typical one, so every key clicks about equally (key-ups are the quieter
recordings). *Verfall* is the degradation: amount, grain,
bit depth, sample rate, unstable wind (pitch/level wobble), dropouts – applied to
each pipe before it is placed in space ("pro Pfeife") or to the whole output
("Summe"); *Windschwankung* also gets disproportionately wilder towards 100 %. The
keyboard strip can be clicked to play.

*Verfall · Raum* (tab *Raum* in the Verfall title; everything off by default): the same idea for
the spatial image – the Ambisonics sphere wears away. It works on the whole output after the
impulse response / Saal, before the binaural or loudspeaker decoder, so it needs an Ambisonics
output (AmbiX, binaural, loudspeakers); in stereo only the direction grid is heard.
- *Ordnung abtragen*: the higher orders fade out from the top, continuously (50 % of 3rd order =
  1st order full, 2nd at half, 3rd gone); 100 % = only W, everything from everywhere.
- *Verwittern*: the sphere wears away by itself while something sounds – after this time it is
  completely eroded; in silence it grows back four times as fast (the title shows how far).
- *Richtungsraster*: every direction snaps to the nearest of a few grid points (64 down to 4,
  evenly over the sphere) – moving pipes jump from point to point. Also in stereo.
- *Raum-Bittiefe* / *Raum-Abtastrate*: bit crushing and sample-and-hold of the directional
  channels; the higher the order, the coarser (W stays clean) – fine directions decay first.
- *Raum-Aussetzer*: single channels or whole orders fall out for 50–400 ms (5 ms ramps) – the
  sound tips to one side or goes flat for a moment. The button *Raumglitch* under the sliders opens
  a window of their own, with every detail (the defaults are the Aussetzer as described here):
  - **Which channels:** the Ambisonics channels as a pyramid, one row per order (W at the top, ACN
    from left to right). Click a channel to pick it, drag over several, click a row's number to let
    the whole order be hit or not (W is off by default). *Alle*, *Keine*, *Ohne W*, *Umkehren*.
    While it plays, each channel shows what is happening to it: a hole (erased), crumbs (degraded),
    a red frame (its order turned), and each order's angle on a small dial.
  - **When:** *Auslöser* at random (with *Tempo*, per channel and second at 100 %), *im Takt* (every
    *Schritt*, 1/1 to 1/64 and triplets, in the project's tempo; locked to the host while it plays)
    or *auf Anschläge*. On the beat and on attacks *Menge* is the chance of each hit, and *Ziele je
    Schlag* how many channels it takes.
  - **How long, how hard:** *Länge min* / *max* (2 ms to 4 s), *Kanten* (the fade in and out;
    0 = hard, a click in space), *ganze Ordnung* (how often the whole order is hit, 30 %).
  - **What it does:** *Auslöschen* (silence), *Drehen* (the order turns about the vertical axis
    by ±*Drehwinkel*, so it points somewhere else than the other orders and the image tears),
    *Zersetzen* (crushed to *Bittiefe* and held at *Abtastrate*); the three are weights, an event
    does one of them. *Kreiseln* turns the chosen orders all the time, each faster the higher it
    is, so they drift apart (it needs no *Menge*; *Reparieren* stops it).
  - Under the pyramid the rest of the Raumverfall, so all of it is in one place.
  The channel selection is saved with the patch; the rest are parameters like any other
  (modulation, Verlauf, MIDI).
- *Raum-Aliasing*: the field is sampled at too few points and encoded again (fewer points the
  higher the amount): ghost directions, slowly wandering as the sampling grid turns.
All of them are modulation targets (group "Verfall") and part of the dice group Traktur und Verfall.

**Raum** – every pipe of every stop as a small dot (top view: centre = zenith, edge = horizon,
outside the circle = below the horizon). Select a stop on the right, then
- drag a dot to move one pipe,
- drag on empty space to turn the whole stop around you,
- *Anordnung*: layout generators (organ case C/C♯ side, pitch, scatter, ring,
  spiral, zone, and from the tuning: Tonnetz, Helix, Erzeuger-Gitter – see below) with width / centre / height / spread / *Abstand* (distance, 1–40 m;
  bigger dots = nearer). All six (the form too) are parameters per stop ("Gedackt 8' Breite",
  "… Mitte", "… Höhe", "… Streuung", "… Entfernung", "… Anordnung", group *Register*): they can be
  MIDI-mapped, and the five sliders modulated and drawn in the Verlauf (the form is a choice: MIDI
  only). Right-click one of the five sliders for the usual menu: *Modulieren mit* a source (for the
  selected stop), MIDI learn, a Verlauf lane. A right-click on a form button gives MIDI learn for the
  stop's form, on a motion button MIDI learn and a Verlauf lane for its motion. Modulation moves the placed
  pipes as the sliders would – centre turns them, width stretches them about the centre, height
  lifts, spread stretches them about the height, distance scales – without placing them anew,
  so even drawn-by-hand places keep their shape. A value set from outside (MIDI, host, the dice)
  builds the arrangement anew, and the sliders follow. The Raum page and the 3D view draw the
  pipes where the modulation puts them (the sliders stay at their own value).
- *für alle Register* (beside the forms): gives this stop's arrangement and motion to every
  stop – form, width, centre, height, spread, distance, and the motion with its tempo, depth,
  ellipse, path spread, hard jumps and drawn path.
- The lower part has two tabs, *Bewegung* and *Hall* (buttons in its title line).
- *Bewegung*: Statisch, Rotation (horizontal), Pendel, Drift, Vertikal (turns over your
  head: front → up → back → down), Sprünge (every pipe suddenly jumps to a new random place
  around its position, each at its own moment; *Tiefe* = how far), Gezeichnet (see below),
  Schwebung, and four motions in the Saal: Flug, Fall, Schwarm, Strömung (see *Im Saal* below).
  *Geschwindigkeit* runs from −500 to +500 Hz (fine at slow speeds, the knob gets coarser
  towards the top): negative = the other direction. Changing the speed never resets the
  position, so you can do smooth speed glissandi (also by automation). Positions are
  computed every 64 samples, so above ~300 Hz the motion itself starts to alias – a sound of its own.
  - *harte Sprünge* (Sprünge only): no smoothing at all. The place changes at the exact sample,
    so jumps click; from ~50 Hz on it buzzes and rattles.
- **Im Saal** – four motions that leave the sphere around the listener: every pipe becomes a body
  with a place and a speed in the Saal (its floor plan, floor and ceiling; the Saal of the stop's
  room, also when *Saal an* is off), and is heard, reflected and hidden behind corners from where
  it really is (Doppler included). *Geschwindigkeit*: 1 Hz = 10 m/s (at most 40 m/s; with *Sync*
  faster at a faster tempo, not locked to the bar). The pipes start where they were.
  - *Flug*: straight lines, bouncing off the walls. *Tiefe* = how roughly the walls throw them off.
  - *Fall*: gravity. The pipes fall, bounce on the floor with their whole length (a long one
    stands tall), slide to a halt and are thrown up again after a moment (*Geschwindigkeit* = how
    hard). *Tiefe* = how bouncy.
  - *Schwerkraft*: only gravity. The pipes fall, bounce (*Tiefe* = how bouncy), slide to a halt
    and stay down – nothing throws them up again. Pushed, thrown or blown they fly and fall again.
  - *Schwarm*: the pipes of the stop flock – together, in one direction, never too close.
    *Tiefe* = how much each one wants its own way.
  - *Strömung*: a slow current through the room carries them. *Tiefe* = turbulence.
  - The motion runs in fixed steps (1/480 s): the same paths and impacts at any buffer size.
  - Where a pipe hits a wall, the floor or the ceiling it knocks – *Aufprall* on the Effekte page,
    tab *Lebendige Orgel*: *Lautstärke* (off by default), *von* klingenden / allen Pfeifen,
    *Nachklang des Rohrs*. The faster the hit, the louder and the brighter (a shorter contact
    excites the higher modes of the tube); an absorbing wall, floor or curtain makes it quieter
    and duller (the Saal's absorption and high damping). The struck pipe rings with the bending
    modes of its tube (long pipes deep, short ones high) and faintly its own note; the wall adds a
    thump. The Gedackt is of wood: its knock is softer and duller, its tube rings short and low,
    and its hollow box answers with a dry "tock". Each knock comes from where it happened and goes
    into the room. In the 3D view a knock flashes.
  - With a room model loaded (3D view) the flying pipes also bounce off the model: its walls,
    columns, steps and floors throw them back, falling ones land on its floors and steps, and the
    knock comes from where they hit. A pipe that starts inside a solid of the model (a thick wall)
    passes through until it is out.
- *Gezeichnet* – draw your own trajectory: press *✎ Bahn zeichnen*, then draw a line in the top
  view with the mouse held down (centre = overhead, edge = horizon, outside = below). When you
  let go, the stop switches to *Gezeichnet* and its pipes travel along the line like a train
  (the line stays visible in red). *Geschwindigkeit* = passes per second.
  - *Verteilung auf der Bahn*: 0 % = all pipes of the stop together at one point, 100 % = spread
    over the whole path (along the keyboard). It is modulatable.
  - *Schleife*: at the end back to the start (the path closes). *Hin & zurück*: forwards, then
    backwards.
  - *gleichmäßig*: even speed along the path. *Zeichentempo*: as fast as you drew, so fast
    where you drew fast and slow where you drew slowly.
  - The distance stays the pipe's own (*Abstand*, layout). The ellipse below still applies.
  - Paths are saved with the project and in patches; drawing again replaces the path.
- *Ellipse* – the shape of the orbit, for every motion. *Ellipse* = how much nearer the near
  side is (and the far side farther); this gives Doppler (see Klang).
  - *Richtung*: where the near side is (0° = front); modulate it and the ellipse turns.
  - *Form*: *1* = one near side (you are at a focus, as before), *2* = near on two opposite sides
    (you in the centre of the ellipse), *3* / *4* = triangle / square-like orbits.
  - *Neigung*: the orbit tilts – higher towards the near side, lower on the far side (negative:
    the other way).
  - The small picture shows the orbit from above (front up). Defaults are as before, so older
    projects sound the same.
- *Hall*: load an impulse response (*IR laden …*: WAV/AIFF/FLAC, up to 10 s). 4/9/16/25/36
  channels are read as AmbiX (ACN/SN3D); switch on *N3D* for N3D-normalised files, *FuMa* for
  first-order B-format in FuMa order (W X Y Z). 2 channels = stereo, 1 = mono. Files with other
  channel counts (e.g. 32 raw Eigenmike capsules) have to be encoded to Ambisonics first.
  - *folgt Pfeifen*: the IR is turned so that its direct sound and early reflections (first
    ~80 ms) come from each pipe's own direction – every pipe gets "its" room. Off = the room
    exactly as measured (early reflections from where the measurement loudspeaker stood).
  - *Umhüllung*: blends the late tail with an even, decorrelated field from all sides
    (energy per order like a real diffuse field). This also turns mono / stereo / first-order
    IRs into an enveloping room up to the *Ord.* chosen.
  - *Direktschall der IR*: how much of the IR's own direct sound is kept (the dry pipes already
    are the direct sound; default 20 %).
  - *Ord.*: highest Ambisonics order of the room (default 3; the pipes stay at full order).
    Higher orders cost more CPU: a 5th-order room with a long IR is heavy.
  - *Direkt* and *Hall* set the dry and room levels, *x* removes the IR. The IR is resampled to
    the project rate and normalised automatically; changing these settings or the output format
    rebuilds the room in the background (~½ s).

**Wolke** (Raum page, third tab next to *Bewegung* / *Hall*, per stop, off by default): every
sounding pipe of the stop scatters grains of its own sound over the sphere around it.
*Menge* dissolves the pipe into the cloud (equal power: 100 % = only grains), *Dichte* grains per
second and pipe, *Streuung* how far around the pipe (a few degrees = a shimmering spot, 180° =
the whole sphere), *Korngröße*, *Zeitstreuung* how far back in the pipe's
sound a grain reaches (up to 150 ms – smears attacks and movement). The cloud follows the pipe's
motion. *Im Raum* throws that share of the grains not around the pipe but anywhere into the
room: each to a point of its own in the Saal's box, louder near, softer far and as late as the
sound takes from there. In the Saal the pipe goes into the reverb as faded as it sounds, and
every grain goes in from its own direction (grains at the pipe also into its early reflections).
Drawn anew for every grain (as in the IEM GranularEncoder; the modulation matrix still moves the
values themselves): *Dichte zufällig* how irregularly the grains come (0 % = evenly spaced, 100 % =
anywhere between half and one and a half of the mean gap), *Größe zufällig* how much each grain's
length varies (default ±30 %), *Tonhöhe* ±12 semitones for all grains (they read the pipe's sound
faster or slower) and *Tonhöhe zufällig* up to ±12 semitones more per grain, *Anstieg* / *Abklingen*
the window's rise and fall as shares of the grain (50 % / 50 % = Hann, 0 % = a hard edge),
*Verteilung* where in the spread the grains gather (+ around the pipe, − towards the edge) and
*Waagerecht* keeps them at the pipe's height, up to *Streuung* to the left and right (2D).
*für alle Register übernehmen* copies all of these to every stop. Up to 64 pipes at once
have a cloud (256 grains in all); more pipes stay whole.

**Hauch** (breath; Raum page, tab *Pfeife*, under *Abriss*, per stop): the air of the sounding
pipe, the first step towards modelled pipes (see `docs/in-progress/PHYSICAL_MODELLING_SKETCH.md`).
Noise through three resonators at the pipe's first partials (f0, 2·f0, 3·f0) and a gentle hiss
band above them, pulsing a little with the tone (the jet swings at f0; in the recordings the air
hardly pulses, depth ≈ 0.01, so only 0.1). It sits in the pipe's own signal,
so it has the pipe's place, width and reflections. It rises when the wind is short (a half-drawn
stop, a starving supply: at 45 % wind the noise between the partials is 34 dB up instead of 16),
with a soft key and in the attack, and it ends ~35 ms after the pallet closes. 100 % = −29 dB
against the tone. The recordings already have their own air – about −36 dB against the tone
in every stop (`scripts/analyse_pipe_model.py`) – so the defaults are low and Hauch mostly adds
what a recording cannot do (more air with short wind and soft keys): Gedackt 25 % (−41 dB), the
principals, Sesquialtera 20 %, Mixtur 15 %, Trompete off. Off, it costs
nothing and the sound is bit for bit as before; with the defaults and all 93 pipes sounding it
costs about 3 % of one core (RysumBench `ambi3_dry` against `ambi3_nohauch`).

**Quelle** (source; Raum page, tab *Pfeife*, the first row, per stop; *Aufnahme* by default):
where a stop's sound comes from. *Aufnahme* plays the recordings as they are. *Hybrid* uses the
analysis of the library (`rysum_model.json` and the folder `model/`, written by
`scripts/analyse_pipe_model.py`; without them Hybrid sounds like Aufnahme). The attack becomes
the recording's tone alone – its partials, tracked and resynthesised – plus a chiff made anew
from the attack's fitted noise (24 Bark bands in 10 ms frames, every note its own level within
±1.5 dB and its own sign). About 120 ms after the measured attack end, Hybrid hands back to the
recording over 20 ms. *Ansprache* then drives the chiff, not the tone: −1 removes it, +1 makes it
four times as loud, and *Schärfe* sharpens only the chiff. *Hauch* and *Abriss* use the measured
spectra: the breath's loop from the steady air, the puff from the release, each as strong as
measured. *Modell* builds the pipe instead of playing it, where a stop has a fitted model – the
four flue stops Gedackt, Praestant, Oktave 4′ and Oktave 2′ (the Sesquialtera, Mixtur and Trompete
play Hybrid). Each voice is a jet-drive waveguide: the wave in the bore comes back to the mouth
through a lossy low-pass, inverted in the stopped Gedackt (the odd partials of a stopped pipe) and
upright in the open pipes (all partials; a DC blocker in their loop, since an open pipe has no
resonance at 0 Hz); the jet, delayed by its way
across the mouth, drives it through a saturation whose offset makes the even partials, and the
mouth also radiates the jet's flow. `scripts/fit_pipe_waveguide.py` fits the seven values per pipe
to the recording's steady partials, tunes the bore to its pitch and matches its level; the stop's
wind is the jet's drive, so a starving stop stops speaking by itself. All Modell voices of a block
are computed together in one bank. An open pipe overblows easily (to its octave or twelfth), so its fit is
confined to a short jet and a strong loss filter, tunes every candidate before scoring it, and
retries a pipe from a fresh start when it does not speak on its pitch; the plug-in's own pitch
correction is checked in the script. All 164 pipes speak, within a median 3.7 dB (Gedackt) and
4.0 dB (open stops) of the recording's partials, at most 10.6 dB. On a′ the built Gedackt is 1 cent,
0.1 dB and 4.8 dB (partials 2–6) from the recording, the built Praestant 1.5 cents, 0.2 dB and
2.8 dB. The Gedackt alone costs about one percent of a core more than the recording (RysumBench
`model3_dry`), all four flue stops six to ten (`model3_flues`).
*Klicks aus* (Aktion page, beside the click levels) does the same for the key clicks. *Modell*
strikes each click anew from its fitted modes and pulse: three variants of every well-fitted click,
a little detuned, as loud as the recorded ones in the median. With Aufnahme everything is bit for
bit as before. Hybrid costs no more than the recording (RysumBench `ambi3_hybrid`: 15–16 % of one
core against 16–20 % for `ambi3_dry`; its Hauch reads a loop instead of filtering), and the
model takes about 90 MB of memory (the pipes 54, the clicks 35).

**Klangerzeugung** (engine; Spieltisch, in the stops' header; *Je Register* by default) switches
the whole organ at once: *Je Register* keeps each stop's own Quelle and the Klicks aus setting,
*Aufnahme* plays every stop and click from the recording, *Hybrid* every stop hybrid with the
modelled clicks, *Modell* the four flue stops built and the rest hybrid, with the modelled clicks.
It overrides the per-stop settings without changing them, so going back to *Je Register* restores
them.

**How the pipes radiate** (Raum page, tab *Pfeife*, the last five rows, per stop, all off by
default):
- *Ausdehnung* (extent): from a sharp point to all around. Up to about 50 % the pipe becomes a
  source with a real width: two short comb filters (a few ms, every pipe its own) split its sound
  into four parts that add up to it exactly, each at a corner of a spot up to ±30° wide, so every
  partial leans towards another corner. The ears get different signals – a wide source, not a
  blurred point – and the mono sum and the level do not change. The share that becomes diffuse
  (w²) stays on the pipe's side, in twelve directional fields around the pipe (decorrelated by
  short noise filters); only towards 100 % does it move into the one field that surrounds you
  (24 taps over ~24 ms per channel – a plain omni signal would sit inside your head on
  headphones). An envelope
  on *Pfeife: Ausdehnung* lets a held note start as a point and slowly wrap around you; velocity
  on it makes soft notes clouds and hard ones points. The early reflections and the room send
  stay as they are.
- *Form* (under *Ausdehnung*): the shape of that spot – *breit* (a row: wide across only), *rund*,
  or *hoch* (a column: up and down only). Measured at 50 % with virtual microphones beside and
  above the pipe: breit 0.22 correlation across / 0.97 up and down, hoch 0.99 / 0.52; a point 1 / 1.
  What it costs: a pipe that stands still keeps its corners and fields from the last block (they
  are worked out anew only when it moves by half a degree, widens or the encoding changes), a
  *breit* or *hoch* spot skips the tap it has no use for, and the taps stop at the 3rd order (the
  width lives in the low orders; at 5th order a tap costs 16 channels, not 36). RysumBench with
  every stop at 50 %, 3rd order, on a Ryzen 5 5500U: 49 % → about 25 % of one core on average
  (the dry scene 22 %), worst block 130 % → 52–89 %.
- *Abstrahlung* (pattern): *Kugel* (omni, as before), *Niere* (cardioid, at 50 %), up to *Acht*
  (figure-eight). *Ausrichtung* (facing): 0° = towards the listener, 180° = away from you, + =
  turned to the left. The direct sound gets the pattern towards the listener; every early
  reflection gets it in the direction in which its path leaves the pipe (worked out from its
  mirror image, through the walls); the late reverb gets what the pattern sends into all
  directions (a cardioid a third less). A pipe turned away is heard through the room.
- *Drehung* (spin): the pipe turns on the spot, in turns per second (±8). It stays where it is,
  but its reflections sweep round the room; turned fast, a cardioid becomes a rotary sound. The
  reflections need no new geometry for this (only their gains change), so it costs almost nothing.
- Targets in the modulation list: *Pfeife: Ausdehnung / Abstrahlung* ±100 %, *Ausrichtung* ±180°,
  *Drehung* ±4 turns per second (submenu *Pfeife: Abstrahlung*).

**Lucier** (Saal page, middle column) – after Alvin Lucier's *I am sitting in a room* (1969):
a recording is played into a room and recorded again, over and over, until only the room's
resonances are left. Two ways (buttons under *Lucier an*):

**Stück (Aufnahme)** – the piece as it is performed. *Aufnehmen*, speak / sing / play (up to
5 minutes), *Aufnahme fertig*: the recording is played back, then generation 1 – the recording
played into the room and recorded again – then generation 2, 3 … each one as long as the recording,
all by itself, until *Generationen* is reached (1 minute × 32 generations ≈ 33 minutes).
- Every generation is a real pass: the whole previous generation convolved with the room
  (undamped, the full reverberation, with loudspeaker and microphone), brought back to the level
  of the recording like Lucier re-recording at full level. The next one is computed in the
  background while the current one plays (about a second per minute of recording).
- *Aufnahme von*: everything Rysum plays (organ + input) or only the audio input.
- *Pause zwischen den Generationen*, *Anteil* (live sound vs. the playback while the piece runs).
- *Abspielen* starts the piece again from the recording, ■ stops. Every recording is saved in
  `Documents\Rysum\Lucier` and the project remembers it; *Aufnahme laden …* takes any audio file
  (e.g. a recording of your voice). *Stück als WAV …* computes the whole piece into one file in
  the background, faster than real time.
- The playback comes out of the middle (W in Ambisonics); the display shows the room's response
  for the generation playing and how long the piece still runs.

**Live** – everything that sounds goes through the room *n* times at once (*Generation*): every
pass multiplies the spectrum by the room's response once more, so its strongest resonances rise
above everything else; it rings out when you stop. (Factory patches 59–63 use this.)
- *Raum*: the simulated hall (its eigenmodes, computed from the dimensions up to about twice the
  Schroeder frequency, with a diffuse field above) or the impulse response loaded on the Raum page –
  e.g. a recording from the church in Rysum itself. Loudspeaker and microphone are part of every
  pass, as in Lucier's setup (about 60 Hz – 10 kHz).
- *Generation* 1–40, fractions blend two passes; modulatable. *Wachsen*: the generation rises by
  itself while Lucier is on (generations per minute) – over a whole piece. *Wachsen neu beginnen*
  goes back to the set generation.
- *Nachklingen je Durchgang*: a real pass lasts the whole recording; here each pass is damped so
  the resonances swell up within seconds. Short = fast and broader, long = slow and very narrow.
- *Anteil*: 0 = only the organ, 100 % = only the room's resonances. The resonances are kept about
  as loud as the organ (like Lucier bringing every generation back up to level); a chord that hits
  a resonance is caught at once, so nothing bursts out.
- The display shows the response after *n* passes, its strongest resonances (Hz and the nearest
  note, from a′ = 444.5 Hz) and how loud the room sings right now. The response is rebuilt in the
  background whenever something changes and crossfaded in. Switched off, the room rings out.

**Saal** – a simulated room instead of the impulse response, made to be played. *Saal an*
switches it on (the IR on the Raum page pauses meanwhile and comes back when it is off).
- **Four rooms** (*Räume*, above the plan): every stop and the audio input sound in one of
  *Saal 1–4* – row *im Saal*: click a stop's number for the next room, right-click to choose.
  Each room has its own size, surfaces and listener position (the tabs choose which one the plan
  and the sliders show); reflection order and the two levels are shared. Every room in use gets
  its own early reflections and its own late reverb (built in the background like room 1), so
  the cost grows with the number of rooms used. Clicks, own sounds and effects stay in room 1.
  Everything starts in room 1, so older projects sound as before.
- How it works:
  - *Early reflections*, per sound: every sounding pipe (and every click / own sound) gets its own
    mirror-image sources in the shoebox room, up to the 1st, 2nd or 3rd order (6, 24 or 62
    reflections), each from its own direction, with its own delay, wall and air damping. Pipes
    that move get their reflections moving with them, with their own Doppler shift. The first
    reflections are encoded at up to 3rd order, the later ones at 1st order (cheaper, and they
    are diffuse anyway).
  - *Offline: höchste Qualität* (the fourth choice next to the orders) is for rendering, not
    for playing: reflections up to the 6th order (376 mirror images per sound in the shoebox;
    in the other floor plans still at most 3 wall reflections, with floor and ceiling up to 6
    in all, and no cap of 62 on the visible paths, every path searched as soon as it is
    needed), every reflection encoded at the full order (up to 3rd), and the late reverb traced
    with 24000 rays instead of 4000. A 3-stop chord with rotating pipes runs at about 1.4–2×
    real time on one laptop core, so bounce offline (or freeze the track). With the tail the
    whole is about 0.5 dB louder than at 3rd order; the three other choices sound exactly as
    before.
  - *Late reverb*: the way room-acoustics software (e.g. RAVEN) does it. **Ray tracing**
    (4000 rays with specular and diffuse reflections and air absorption) gives the room's decay
    in two bands; from it a dense noise response is synthesised – one independent noise per
    Ambisonics channel with the energy of a diffuse field (up to 2nd order; stereo: two) – and
    convolved with the organ. A noise response has no modes. Ray tracing matters when
    the absorption is uneven or the room is not diffuse: a corridor with hard walls rings far
    longer than Eyring's formula says. The tail's level follows the room's critical distance
    (big, damped rooms are drier, small hard ones wetter).
  - *Nachhall: Faltung / FDN* (buttons in the *Hörer · Pegel* title): the late reverb can also
    be a **feedback delay network**, the earlier model: 16 delay lines around the room's mean
    free path, a random orthogonal mixing matrix, slowly modulated delays, decay per band from
    the same ray tracing, the lines spread over 16 directions. It sounds a little more alive
    and grainy and needs less CPU. Both are set to the same level. When you switch while
    playing, the old tail rings out underneath, so there is no gap. (The ringing heard in
    earlier versions was a precision bug in the delay lines of the early reflections and of
    the FDN, which made both alias after a few minutes of running. It is fixed in both.)
  - When the room changes – also while it is modulated – a new response is built in the
    background (about four times a second while it keeps changing) and crossfaded in. The
    convolution keeps the input history apart from the response, so the reverb that is already
    sounding simply turns into the new room's, without a gap; the noise is the same for every
    rebuild, so held tones do not jump. The tail follows the room ~¼–½ s late, the early
    reflections immediately. Responses are at most 6 s long.
- **Grundriss** (floor plan, the row of small pictures above the plan, per room): *Quader* (the
  shoebox, exactly as before and the default), *L-Form* (a corner missing front right: the
  reflections go round the corner, some paths are hidden), *Fächer* (narrow at the organ, wide at
  the back), *Sechseck*, *Achteck* (a central building), *Rund* (twelve walls around an ellipse:
  concave, it gathers the sound), *Kreuz* (nave with a transept), *Apsis* (nave ending in a round
  apse) and *Gezeichnet* (your own plan). *Form (Grundriss)* below the pictures sets how far the
  plan departs from the rectangle (modulatable: the room changes shape while you play).
  Width and length are the plan's bounding box; the walls are vertical, floor and ceiling flat.
  - *Gezeichnet*: 3–12 corners. Drag the corners in the plan, double-click on a wall for a new
    corner, right-click a corner to remove it; a plan that would cross itself is refused. Right-
    click into the plan: *Diesen Grundriss zum Zeichnen übernehmen* (start from the shape you see)
    or reset. The drawn plan is saved in the project and in patches.
  - How it works: the mirror images of a polygon are found by reflecting over every sequence of
    walls (up to the chosen order) and keeping only the paths that really hit the walls – in
    non-convex rooms (L, Kreuz, Apsis, drawn ones) also only those not blocked by another wall.
    Floor and ceiling images combine with them as in the shoebox. At most the 62 nearest are
    played. This search is expensive, so it runs only when a pipe has moved ~12 cm, the room
    changed or a sound starts – and spread so each sound searches at most every 6th block;
    in between the known paths simply move with the pipe. Paths that appear or vanish (a
    reflection sliding past the end of a wall) fade in / out over 25 ms, so nothing clicks.
    The ray tracer follows the same walls, so the reverb's decay belongs to the plan. Pipes and
    the listener are kept inside the plan (a pipe stops 0.3 m before the wall along its line to
    the listener, so its direct sound always reaches you). Lucier's room modes use a shoebox of
    the same floor area (the exact modes of an arbitrary plan would need a wave solver).
  - CPU: about the same as the shoebox (worst case 48 moving pipes at 3rd order: ~10–20 % more
    in non-convex plans).
- The plan shows the room from above, the pipes of the pulled stops inside it (pipes outside
  the walls are pushed in), the listener (drag it), the four mirrored rooms and, in red, the
  reflections of the last pipe you played: its mirror images and the paths over the walls
  (other floor plans: the plan mirrored at every wall, and the real paths up to 2nd order).
- *Maße*: width, length, height and *Größe* (scales all three – the easiest knob to modulate).
  Room buttons: Kapelle, Dorfkirche, Kathedrale, Flur (flutter echo), Würfel (a small, almost
  lossless box that rings like an instrument), Halle.
- *Oberflächen*: absorption of the walls and of floor/ceiling, extra damping of the highs,
  *Streuung* (how much is reflected diffusely: less in the reflections, more in the tail).
  Material buttons set them: Stein, Putz, Holz, Glas, Vorhang, Spiegel (nothing is absorbed –
  an impossible room).
- *Hörer · Pegel*: where you stand (also by dragging in the plan), level of the early
  reflections and of the tail.
- **Tür** (door, the strip under the plan, per room): a Saal can have a door in one of its walls
  into another Saal (*Tür zu*: *keine* / Saal 1–4, the wall, *offen* 0–100 %). What sounds in the
  Saal goes through the door and excites the Saal behind it; that Saal's late reverb comes back
  through the door, from the door's direction (blurred to its width). A Saal with no stops of its
  own is heard only through the door. Open a small wooden room onto a large stone hall and you get
  the double decay of coupled spaces: the small room dies away first, then the hall's long tail
  comes through the opening. *offen* is a swell box made of architecture: put it on a pedal
  (MIDI learn) or an envelope. A shut door is no door (the sound is exactly as without one). When
  you choose another Saal behind the door, the door shuts first and opens onto the new one. The
  plan shows the door as a gap with its leaf open as far as the door is.
- **Offen** (same strip, per room): a Saal under the open sky – *ohne Decke (Hof)*, *Ruine* (no
  ceiling, the walls half broken away), *Pavillon (ohne Wände)* or *Feld (nur Boden)*, and *wie offen*
  (0–100 %, gliding like the room keyboard, modulatable: a roof that opens). What is missing reflects
  nothing: it goes the same way as the room keyboard's walls (early reflections, the tail's RT by
  Sabine, the convolution response rebuilt). In the 3D Saal the missing parts are gone and the sky
  shows, as bright as the time of day. In the test a courtyard's tail is 12 dB below the closed
  Saal's, a field's 23 dB.
- **Raumtastatur** (room keyboard, same strip): a MIDI channel whose keys make no sound and play
  the room instead (*aus* by default). One hand plays notes, the other plays the room. The
  velocity says how far; *Gleiten* sets how fast it happens and goes back (0.01–10 s).
  - From C4 (MIDI 60) up: **places**, on a clock face: C = in front, every semitone 30° clockwise
    (D = 2 o'clock, F# = behind you, A = 9 o'clock on the left). C4–B4 at ear height, C5–B5
    40° up, from C6 75° up. Holding a key pulls the sounding pipes there; with several keys held,
    every pipe goes to one of them. A note that starts while a place is held sounds from there at
    once.
  - C3–B3 (48–59): **walls**, on the same clock face: the wall in that direction from the
    listener disappears while the key is down. Its reflections go at once, and the room rings
    shorter (Sabine: the open surface absorbs everything); the convolution tail's response is built
    anew without the surface in the background, a fraction of a second later. The plan shows it
    dashed in red.
  - C2–F2 (36–41): the floor, F#2–B2 (42–47): the ceiling.
  - C1–B1 (24–35): the pipes dance a figure (*Choreografie*, below): every key one of the six
    (repeating after F1), the velocity how far.
  - The source *Raumtastatur* in the modulation list follows how far the held keys pull, so the
    room keys can also open a door, widen the pipes or anything else.
  - Pipes that are bodies in the Saal (room motion) are not pulled.
- Everything is a modulation target ("Saal" in the list): an LFO on *Größe* makes the room
  breathe, envelopes can shrink it while a chord is held, LFOs on the listener let you walk
  through it. Patches 49–55 show some of this.
- CPU: reflections up to 2nd order are the sensible default; 3rd order with many pipes is heavy.
  Up to 48 sounds get their own reflections at a time (all of them still reach the tail).

**Klang**
- *Stimmung*: besides the historical temperaments below there are exotic tunings. Twelve notes
  per octave: just intonation (5-limit on C, septimal 7-limit), the harmonic series on C
  (partials 16–30: the 7th, 11th and 13th partials sound very foreign), 12 of 31-EDO, 12 of 19-EDO,
  12 of 53-EDO (almost just), Maqam Rast (E and B a quarter tone low). Step tunings – every MIDI
  note is one step, so the keyboard becomes microtonal: 31-EDO (38.7 ct), 19-EDO (63.2 ct),
  quarter tones (50 ct), Bohlen–Pierce (13 steps per twelfth, 146.3 ct, no octaves at all) and
  Wendy Carlos's Alpha (78 ct). For those every key takes the recorded pipe closest to its new
  pitch, so the pipes hardly need to be shifted (31-EDO: at most 40 ct). a′ stays where it is.
  The step tunings use all 128 MIDI notes: beyond the organ's compass the outermost pipes play,
  up to two octaves away (as in free tuning), so 31-EDO spans about A1 to f‴ (4.1 octaves) and the
  whole Hex-Tastatur sounds. (The twelve-note tunings keep the compass, or MIDI 24–108 with
  *Erweiterter Tonumfang*.)
- **Free tuning – Scala and MTS-ESP** (the last two entries of the list). Here every MIDI note,
  on every MIDI channel and over the whole range 0–127, gets its own pitch. The recorded pipe
  nearest to that pitch plays, shifted by the rest. Its sound comes from that pipe's place.
  Notes that land on the same pipe (31-EDO steps, clusters) each get their own voice. Notes
  beyond the organ's compass are shifted from the outermost pipes, up to two octaves (further
  out they stay silent). Velocity, modulation, Halten and Freeze work as usual.
  - *Scala-Datei (.scl / .kbm)*: without a loaded file, this plays 12edo at A4 = 440 Hz
    and displays Stimmton C4 (MIDI 60), 261.625565 Hz. *Scala laden …* takes a scale (`.scl`, cents or ratios) and,
    loaded afterwards, a keyboard mapping (`.kbm`: which key plays which degree, unmapped keys,
    reference key and frequency). *KBM entfernen* goes back to the default mapping: degree 0 on
    C4 (MIDI 60) at 261.625565 Hz, the 12edo C at A4 = 440 Hz. The Stimmton row shows
    the reference MIDI note and frequency supplied by the KBM, or this default reference.
    Scala tuning uses these absolute frequencies independently of the normal Stimmton setting.
    The files themselves are saved in the project and in patches, so they also work on
    another computer. Loading a file selects this entry.
  - *MIDI Tuning (MTS-ESP)*: follows an **MTS-ESP master** (ODDSound; e.g. the free
    *MTS-ESP Mini*, or a master in another plugin), including multi-channel tables (keyboards with
    more than 128 keys, e.g. Lumatone layouts) and keys the master leaves unmapped. Without a
    master it takes **MIDI Tuning Standard SysEx** from the MIDI input: that is what Hexatone
    and similar isomorphic-keyboard tools send. *Töne folgen*: held notes follow a tuning change
    at once (off: each note keeps the pitch it was struck with). Until a master is connected or
    SysEx has arrived, it plays calibrated 12edo at A4 = 440 Hz, independently of the stored
    Stimmton setting. This mode hides Stimmton and puts *Töne folgen* in its place. The status
    identifies the fallback; received tuning is shown as *MIDI Tuning (MTS-ESP) empfangen*.
    MTS-ESP needs its library installed (it comes with every MTS-ESP master); without it the
    plugin works as before.
  - **Hexatone via MIDI loopback** (loopMIDI on Windows, IAC on macOS): in the **standalone
    app** choose the loopback port as MIDI input (*Options → Audio/MIDI Settings*), select
    *MIDI Tuning (MTS-ESP)*, and let Hexatone send MTS SysEx on that port. In **Reaper** the
    track's MIDI input passes SysEx on. **Ableton Live does not pass SysEx to plugins.** There,
    use an MTS-ESP master (e.g. MTS-ESP Mini with the same scale) and send Hexatone only notes.
- **Hex-Tastatur …** (next to *Erweiterter Tonumfang*) opens a page with the tuning on a
  **hexagonal keyboard**, in the manner of Marc Sabat's [Hexatone](https://github.com/PLAINSOUND/hexatone)
  (PLAINSOUND). See *Hex-Tastatur* below.
- Historical temperaments (¼-comma meantone = the original recording, ⅙-comma,
  Werckmeister III, Kirnberger III, Vallotti, Pythagorean, equal). a′ stays put, the other
  pitch classes are shifted. *Stimmton* moves everything (±200 ct, shown as A4 in Hz).
  *Verstimmung* gives every pipe its own fixed random detune (0–60 ct).
- *Tremulant*: on/off, speed, depth – pitch + level wave shared by all pipes, plus a bit
  of wind noise.
- *Registerwind* – the wind model of the stops, i.e. what the *Wind* slider of each stop
  (Spieltisch) does when it is turned down:
  - *klassisch* (default, as before): a half-drawn stop gets quieter, flatter, duller and unsteady.
  - *instabil*: the same, and below roughly half wind each pipe also gets a mouth tone. That is
    the slow jet oscillating at the upper lip. It belongs to the pipe: it starts a few partials
    above the pipe's note and comes down towards it as the wind falls. It is no clean whistle - a
    slow jet is turbulent, so most of it is breath (noise in a band around its pitch) with only a
    core of tone, and both waver in pitch and loudness all the time, the more the weaker the wind.
    Like on a real organ it is
    - steady as long as the wind is steady;
    - lower and quieter as the wind falls (its pitch follows the jet speed, about the square root of
      the pressure);
    - pulled towards the pipe's own resonances, so on some pipes it moves in small hops instead of
      gliding (a stopped Gedackt only has the odd ones);
    - different from pipe to pipe (where it appears, how high, some pipes have a second, weaker
      one), but always the same for the same pipe.
    The pipe also breathes (noise coloured by the pipe, a few partials above its note, swelling
    and sinking a little), and at very low wind (below ~15 %) the speech sputters. The Trompete
    chatters instead. At full wind nothing changes, so patches sound the same in both models.
    Try a slow LFO or an envelope on a stop's wind, or a MIDI fader (see section 4). Patches 56–58 show it.
- *Freeze*: while on, released notes do not stop but turn into a grain cloud from the
  pipe's sustain. *Verwischen* = longer, more detuned grains. Switching it off lets the
  frozen notes fade over *Ausklang*.
- *Entfernung · Doppler* also holds **Tiefe**, three controls that make distance stronger in
  every output (all at 0 = exactly as before; the reference renders stay bit-identical):
  - *Tiefe betonen* makes far pipes fall off faster in level (exponent up to ×2.5) and in the
    highs (air up to ×3), and lets the room come forward against the direct sound.
  - *Nahbass* gives pipes nearer than 1.5 m a bass boost of up to +9 dB below 250 Hz.
  - *Nah trocken* gives pipes nearer than 1.2 m almost no room (−90 %) and spreads them, so they
    are less alike in the channels and sound at the head.
- *Entfernung · Doppler*: *Doppler* (pitch shift when a pipe's distance changes – with
  Ellipse or Drift; Sprünge never glide), *Entfernung → Lautstärke* (far pipes quieter),
  *Luft* (far pipes duller). Far pipes also send more into the Hall.
  The Doppler as an instrument, for playing intonation with movement: *höchstens* (the shift never
  goes past so many cents, approached softly; *Oktave* = as before), *hin (höher)* and *weg (tiefer)*
  (how much a pipe coming towards you rises and one moving away falls, each on its own – 0 turns that
  side off), and *einrasten* with its grid (*Halbton* … *Oktave*, or *Stimmung*: the notes of the
  tuning itself, temperament or Scala file): 0 % glides freely, 100 % steps from one step to the next
  (gliding briefly across, and staying on a step until the shift is a tenth of a step past the middle),
  so a pipe flying past plays a scale. All of them can be modulated and automated.
- *MIDI*: *MIDI-CC an* switches the fixed CC mapping (section 4); *Eigene Zuordnungen …*
  opens your own controller assignments (MIDI learn); *Bewegung im Tempo* locks all
  motion to the host tempo and song position (speeds count as written at 120 BPM; for
  free speed glissandi switch it off); *MPE* and *MPE-Beugung*: see section 4.
- *Kopfhörer (binaural)*: *Binaural an* switches the output to binaural (and back to
  stereo), order, own SOFA file, head rotation, diffuse-field EQ – see section 2.

**Hex-Tastatur** (*Klang → Stimmung → Hex-Tastatur …*) – the tuning on a hexagonal keyboard,
after Marc Sabat's [Hexatone](https://github.com/PLAINSOUND/hexatone) (PLAINSOUND, GPL-3.0; the
layout maths and the Lumatone key positions are ported from it).
- Every hexagon is a MIDI note: the hex *x* steps to the right and *y* steps down-right of the
  centre plays note *Mitte + x · rechts + y · rechts unten* (Hexatone's *Right-Facing* and
  *Right-Downward Steps*; up-right is their difference). So it sounds exactly what that note
  sounds in the tuning now: a temperament, a step tuning (31-EDO, quarter tones, Bohlen–Pierce …),
  a Scala file or MTS-ESP. *Standard* gives each tuning a layout of its own: a whole tone (9:8) to
  the right, a diatonic semitone (16:15) down-right – 2/1 for twelve notes, 5/3 for 31-EDO, 3/2
  for 19-EDO, as in Hexatone – with the centre on C4 (twelve-note tunings) or a′ (step tunings).
- Colours per scale degree: by default from the pitch (light and dark keys of the nearest
  twelve-tone note, greenish above it, violet below, the degree 0 pink); click a swatch to give a
  degree its own colour. *Farbgrundton* draws the colours from another note: with *C* the pattern of
  white and black keys starts on C and the degree nearest to C is pink (in 31-EDO, whose degree 0 is
  a′, this gives c+10 pink); with *D* it is D's major pattern, and so on.
- **Hexatone tunings** (*Hexatone …* next to the tuning list): the tunings of Hexatone's library
  that Rysum does not have yet – 74 of its 85, in Hexatone's categories (Marc Sabat's NYKY ensemble
  tunings such as Partch's 43 and Tenney's 55, just intonation, extended meantone, equal divisions,
  harmonic and subharmonic series, odd-partial sets, Arabic, Persian and Indian systems, scordatura).
  One loads as a Scala scale (degree 0 on MIDI 60, Hexatone's fundamental on its reference degree,
  saved in the project and in patches like any Scala file) together with Hexatone's layout, colours
  and note names. Left out: the 8 that sound exactly like a built-in tuning (12edo, ¼-comma meantone,
  5-limit just intonation on C, two 19-EDO and three 31-EDO spellings – checked degree by degree,
  within 0.1 ct) and 3 scordatura templates without a period (a piano or harp retuned key by key),
  which a Scala scale cannot hold. The note names are in Helmholtz–Ellis notation (HEJI), drawn with
  *Rysum HEJI*, a 41-glyph subset of Steinberg's Bravura Text (SIL OFL). Nine signs of Hexatone's own
  font are not in SMuFL and appear as text: ° and u for harmonic / subharmonic partials, dots for
  Vicentino's dieses, ↑ ↓ for two arrows. Labels: note name, degree, cents within the period, Hz, or none. Hexes
  the organ does not play in this tuning are dimmed; held notes (from here, MIDI or the computer
  keyboard) light up.
- Click or touch to play (several fingers at once; dragging glides from hex to hex). The notes go
  in like the computer keyboard's; two fingers on the same note use two MIDI channels.
- **Controllers.** Rysum looks for a MIDI output named *Lumatone* (or *MIDI Function*) or
  *LinnStrument*, or you choose one (LinnStrument 200 always by hand). Nothing is sent until you
  press *Senden*: then it gets the page's layout and colours, and with *nachsenden* again whenever
  the layout or the tuning changes (only the keys that changed). Press *Senden* again after loading
  a project or switching the controller on.
  - *Lumatone*: every key gets the note of its hex (SysEx 00h; keys with the same note get
    different channels) and its LED colour (SysEx 01h, firmware 1.0.11 or later), one message at a
    time after the Lumatone's answer – 560 messages, roughly 10–20 s. Its keys then play the right
    pitches through the normal MIDI input (no MPE needed). If its answers do not reach Rysum (its
    MIDI input not enabled), Rysum sends slowly without them (about 35 s). The Lumatone keeps the
    layout until a preset is chosen on it.
  - *LinnStrument*: Rysum switches it to *User Firmware Mode* (NRPN 245), turns on slide mode and
    the finger's X position for every row (CC 9 / 10) and colours every cell (CC 20/21/22). In that
    mode each cell sends its column and row; Rysum turns each touch into one MPE note of its hex on a
    channel of its own (2–16; per-note bends are on while a LinnStrument is set up, with the *MPE-Beugung*
    range). Sliding along a row **glides**: the note is bent to the pitch under the finger (between two
    hexes: in between), and a slide into the next cell carries the same note on – no new attack.
    *Gleiten* (Hex page, next to *nachsenden*, on by default, saved with the project) switches this
    off: then the finger's movement is ignored and every cell is struck as a note of its own.
    *Stufen* (next to it, off by default) makes the glide a **glissando in the tuning's own steps**:
    the bend rests on the note of the tuning nearest the finger and moves on to the next only once
    the finger is clearly nearer to it – every step exact (38.7 ct in 31-EDO, the uneven steps of a
    Scala or Hexatone scale), still one held note, no new attack.
    With *Gleiten über Pfeifen* (Klang page) the glide also blends from pipe to pipe and travels
    with them (see MIDI → MPE). This happens only while a LinnStrument is set up, and then for every
    input: notes 0–31 and controllers 0–63 on channels 1–8 are taken as LinnStrument cells, so
    another keyboard on those channels at the same time would be remapped too. Its LEDs
    have eleven colours (red, yellow, green, cyan, blue, magenta, white, orange, lime, pink, unlit):
    the tonic (degree 0, or the colour base note's degree) is red and nothing else is; every other
    colour takes the LinnStrument colour Hexatone's hand-made table gives it (white keys white, black
    keys unlit, Vicentino's flats lime, its "diesis down" orange …), a colour not in the table that
    of the nearest entry, and dark colours stay unlit. With a LinnStrument as the controller the Hex
    page draws its hexes and swatches in these colours, so the screen shows what the device shows. The LEDs are sent four cells per 10 ms and every colour
    twice: the LinnStrument does not confirm anything, and a single lost message would light the
    cell beside (seen as a red cell next to a C). It returns to its own layout when Rysum closes or
    *Controller: keiner* is chosen.
  - **Limits.** The plugin has no MIDI output to the host, so Rysum opens the controller's port
    itself. That works in the standalone app; in a DAW the port is often already open (always so
    on Windows when the DAW uses that device) – then the page says so and you set the controller up
    from the standalone app. Notes still come in through the host's or the app's MIDI input, which
    must include the controller. The controller code was written from the protocols' sources
    (Lumatone Editor, LinnStrument firmware, Hexatone) and checked byte for byte in the tests. It
    has **not been tried on a Lumatone**. A LinnStrument 128 was connected once while testing: Rysum
    opened its port, sent User Firmware Mode and the colours and later switched it back, without
    errors, but nobody looked at its LEDs or played its cells, so that part is still unconfirmed.

**Effekte** – sounds that are easy to locate (short, bright, full of transients) and that
follow the pipes. Everything is off in older patches.
- *Eigene Geräusche*: your own recordings, played by the keys. Put WAV/AIFF/FLAC files
  (up to 20 s, up to 64 files, subfolders too) into `samples\noise\eigene`, **or** pick any
  folder with *Ordner wählen …* (saved in the project and in patches; *x* goes back to the
  standard folder). *Öffnen* shows the folder in Explorer, *Neu einlesen* reads it again
  without reloading the pipes. Each file is trimmed
  to its first transient and set to the same peak level. With an empty folder the recorded key
  clicks are used. *Ort*: at a pipe of a pulled stop, anywhere in the room, at the
  console, or circling. *Beim Anschlag / Loslassen* = probability per key, *Tonhöhe folgt der
  Taste* = pitch follows the key (100 % = semitones), *Streuung* adds delayed copies at other
  times and places, *Wandern* lets each sound travel around you (°/s). Velocity sets level and
  brightness, like the key clicks.
- *Trakturweg*: small ticks travel from the console to the pipes of the pulled stops (the
  trackers), *Laufzeit* = travel time, *Schritte* = number of ticks, *Streuung* = how far the path
  bends. *Pfeifen warten*: the pipe only speaks when the path arrives.
- *Knistern*: short crackles at every sounding pipe – they move with the pipe, so the ear finds
  it. *Dichte* per pipe (Hz), *Länge* of a crackle (ms).
- *Windlecks*: up to eight hissing leaks at fixed places (they can wander). *Gebläse ringsum*:
  the blower noise (*Motor* on the Spieltisch) comes from all sides instead of one signal. *folgen dem
  Balg*: the leaks (the global ones and each stop's own) hiss as hard as the wind pressure of the shared
  bellows (Lebendige Orgel) – softer as it empties, louder when the Kalkant treads (0 = as before).
  *Windladen-Rauschen* (*Rauschen: Farbe*): under every drawn stop's pipes its wind chest rushes, from
  the direction of its pipes a little lower, as strongly as the wind (the bellows, the stop's wind) and
  more the more of its pallets are open; the colour goes from a low rumble to an airy hiss.
- *Obertöne verteilen*: above *Trennung* (× the pipe's fundamental) each pipe's sound is moved
  sideways (randomly left or right per pipe) – the fundamental stays at the pipe. *Kreisen*
  turns the upper part around you.
- *Wandernde Echos*: up to eight repeats of the whole organ, each from the next direction
  (*Drehung*, *Neigung* per repeat), quieter by *Abnahme* and darker by *Dämpfung*. *Im Tempo*
  uses a note value instead of *Zeit*. The little circle shows where the repeats come from
  (top view, front up). Echoes also go into the Hall from their own direction.

*Effekte · Stimmung & Belichtung* (second tab, everything off by default):
- **Schwebungsraum** – the tuning moves the room. For every two sounding pipes the engine finds
  the lowest partials that nearly coincide (n × f1 ≈ m × f2) and their beat rate. With the
  motion *Schwebung* (Raum page, Bewegung) every pipe turns as fast as it beats with the others
  (*Geschwindigkeit* = turns per beat): in ¼-comma meantone pure major thirds stand still, the
  fifths drift (c′–g′ about 2.5 Hz), minor thirds go faster (about 6 Hz), the wolf fifth G♯–E♭
  spins (about 13 Hz) and the wolf thirds even faster. A pipe stops where it is when its
  interval becomes pure. *Schwebungen aus*: the tuning as it is meant (ideal) or the pipes as
  recorded (they are only accurate to about ±5 ct, so even pure thirds beat a little). The
  modulation source *Schwebung* (per pipe, 0 = still … 1 = 32 Hz, logarithmic) lets the beats
  drive anything else (e.g. *Schwebung* → *Pfeife: Verfall*: impure intervals crumble). The beats
  are those of the tuning, at the pipes: the Doppler shift of moving pipes is left out, so routed to
  the pipes' place it settles once and stays. *Schwebung folgt*: *gleitend* (the rates glide over a
  quarter of a second, so nothing jumps when notes come and go) or *sofort* (the source and the
  motion take a chord's beats from its first block and drop them when it is let go).
  *Schwebung misst*: *Schwebungen (Hz)* (the beats themselves: the nearest coinciding partials
  below 35 Hz, so the same chord beats twice as fast an octave higher) or *Verhältnis (Cent von
  rein)*: every pair's interval is folded into one octave and compared with the nearest pure
  interval (the table *Reinheit* uses); the source is how far it is off, 0 = pure … 1 = 50 cents,
  logarithmic. That is the same in every register and works for any tuning, Scala and MTS-ESP
  included (a meantone C major chord: 0.47 in every octave, its pure third alone 0). Per pipe the
  largest deviation from any other sounding pipe, global targets the largest of all. The motion
  *Schwebung* always turns with the beats in Hz.
  *Zittern mit der Schwebung* (on top of any motion, flying pipes too): every sounding pipe sways
  round a small circle at the very rate it beats – a slow beat rocks it slowly, a fast one makes it
  tremble (smaller), a pure interval leaves it still (up to 12°, or 0.4 m for a flying pipe).
  *Harmonie zieht an*: flying pipes (Schweben, Flug …) that sound together pull at each other – a
  pure, simple interval (octave, fifth, a pure third) draws them to about a metre apart, a rough one
  (a second, the tritone, a tempered third) pushes them away; where they come to rest, they stay, so
  the swarm shows the harmony. (In the test a held octave's two pipes come closer, a minor second's
  move apart.)
- **Differenztöne** (resultant ghosts) – every two held pipes sound their difference tone
  (higher minus lower frequency), like the resultant with which organ builders suggest a 32′:
  a fifth gives the octave below its lower note, a pure third two octaves below the root of the
  triad. Up to 12 at once, fading in over ~0.4 s while the interval is held. *Ort*: between the
  two pipes … deep below the listener; *nur Konsonanzen*: 0 = every pair, 100 % = only simple
  ratios. Below ~80 Hz no Ambisonics system places sound well – the deepest ghosts are felt
  more than located.
- **Tonnetz** – an arrangement (Raum page, *Anordnung*): every key gets its place in the
  lattice of the tuning, fifths to the right, major thirds upwards. The tuning's own fifth and
  third decide: pure intervals are short, impure ones long, and each key takes the lattice point
  that is cheapest to reach. In ¼-comma the triads form tight groups and G♯ and E♭ end up on
  opposite edges (the wolf is the seam); in Pythagorean tuning the keys line up as one chain of
  fifths; in equal temperament the thirds are drawn long. Changing the tuning redraws the map.
- **Helix** – an arrangement (Raum page, *Anordnung*): every pipe by the pitch it plays in the
  tuning, once round per octave (per tritave in Bohlen-Pierce, per period with a Scala file), c' in
  the middle and the pitches going to the right, each octave one *Streuung* higher. Equal
  temperament gives equal steps (30° a semitone); in ¼-comma meantone the pure third e' is 116° from
  c' instead of 120°. *Breite* 120° = once all the way round.
- **Erzeuger-Gitter** (generator lattice) – an arrangement for any tuning: the pipes as a chain of
  the tuning's generator across, the octaves (periods) above each other. The generator is found
  from the scale itself: the interval that reaches all its notes in the fewest steps, and among
  equals the one nearest a simple just interval (3/2, 5/4 …; for a tritave 9/7, 5/3 …). ¼-comma
  meantone: one chain of fifths E♭ … G♯ (696.6 ct); Pythagorean: pure fifths; 12edo and
  Werckmeister III: 700 ct (a well-temperament gets its mean fifth); 31edo: 18 steps; Bohlen-Pierce:
  3 steps (439 ct, near 9/7); a Scala file: its own generator and period.
  Both forms place a pipe by the note it actually plays. In a step tuning or with a Scala file a
  pipe can play several notes (the engine gives every note the nearest pipe, retuned); it stands
  where the one nearest its own pitch belongs. **Every other note gets a place of its own**: it
  sounds where its pitch belongs in the form – in 31edo a′ and the step above share the a′ pipe
  but sound 11.6° apart round the helix. The place is kept as an offset from the borrowed pipe, so
  the note moves with it (dragged, turned, modulated, in motion). Only these two forms do this –
  with the others a note keeps the place of the pipe it borrows – and not with MTS-ESP; the Raum
  page still shows the pipes, not the notes. Both follow a change of tuning, of the Scala file
  and of *Erweiterter Tonumfang*. (MTS-ESP: the keys as recorded – its table lives in the host.)
- **Doppelbelichtung** (double exposure) – the field of a few seconds ago (*Abstand* 0.05–8 s),
  turned (*Drehung*), mirrored (*Spiegeln*: left/right, front/back, up/down), faded (*Verblassen*,
  a low-pass) and laid over the present; *mehrfach belichten* feeds the copy back (more, fainter
  images further back). On the whole field after Hall and Saal, up to 3rd order (stereo: mirrored
  = sides swapped).
- **Belichtung** (long exposure) – 24 directions of the sphere each keep what passes through
  them and let it go slowly (*Belichtungszeit* = −60 dB, 0.2–60 s; *Helligkeit der Spuren*):
  moving pipes leave light trails, fast ones paint arcs and rings. Up to 3rd order.

*Effekte · Lebendige Orgel* (third tab, everything off by default) – the organ as one physical
thing instead of a set of independent samples:
- **Balg** (bellows) – one finite wind supply for all stops. *Windverbrauch* 0 % = endless wind
  (as before); above that every sounding pipe draws from the same supply, low pipes and many
  stops the most. When wind is short, all pipes get flatter, quieter, duller and unsteady
  together (with the wind model *instabil* also their edge tones). *Windquelle*:
  - *Gebläse*: a blower feeds steadily; a big chord pulls the pressure down for as long as it
    sounds, a single pipe hardly at all. *Größe des Balgs* = how slowly the pressure answers.
  - *Kalkant tritt*: a bellows treader lifts the bellows every few seconds (*Tritte* per minute,
    or *im Tempo*: every 8 … ¼ bars). In between it sinks as the pipes use the wind
    (*Größe* = seconds a twelve-pipe chord lasts at 100 %). Play too much and the organ runs out
    of breath until the next tread. *Trittgeräusch* = the thump at the console.
  *Windunruhe* (any wind source): gusts that shake the pitch and level of all pipes together, wild at
  100 %; 0 % = a steady wind. Until 12/2026 these gusts came with the console's knob *Wind (global)* from
  35 % up; that knob is now *Motor*, the blower's loudness alone. Saved sounds: the motor stays as loud as
  it was. Patches, scenes and drawn curves keep their gusts as *Windunruhe*, and so do projects that hold
  one of the factory patches made with them (13, 26, 28, 47); any other project opens with a steady wind.
  The two bars show the supply and the pressure. The modulation source *Balg (Winddruck)*
  (0 = empty … 1 = full) lets the pressure drive anything else.
- **Ventil** (pallet) – the pallet under the pipe no longer opens instantly. *Anschlag*: a slowly
  pressed key (low velocity) lets the wind in hesitantly - the pipe speaks flat and dull (with the
  wind model *instabil* also breathy, with its mouth tone), and only then finds its tone (up to
  1.6 s); a fast key speaks at once.
  *Druck* / *Gleiten*: the finger holds the pallet itself (MPE pressure, aftertouch or CC 74) –
  at 100 % no pressure means no tone. The slider sets how far the pallet can stay closed.
- **Hörer** (listener) – you leave the usual listening place. *links / rechts* and
  *zurück / vor* (metres, both can be automated and modulated) set where you stand; *Hörer
  geht* walks around that place by itself (circle, left / right, forward / back, figure
  eight; *Tempo*, *Weite*). Pipes you pass get louder, brighter and move past you, with
  Doppler; in the Saal the early reflections are heard from where you are (the late reverb
  stays that of the usual place, and the Saal page shows you walking). The little map shows
  the pipes of the pulled stops and you (red). Clicks stay with you at the console. You keep
  looking forward – turn the head with *Kopfdrehung* (Klang, binaural).
- **Mitklingen** (sympathetic pipes) – silent pipes, also those of stops that are not pulled,
  ring quietly when a partial of a sounding pipe meets their pitch (within 25 ct), each at its
  own place: up to 16 at once. Pure intervals wake more pipes than impure ones, another tuning
  wakes others. *Nachklang* = how long they ring on.
- **Verschleiß** (wear) – every pipe remembers how long it has sounded. *Lebensdauer* = minutes
  of sounding until a pipe is worn out; *Wie stark man ihn hört* = how much of that is audible.
  Worn pipes go out of tune (most of them flat), waver, and crumble with the grain / bit depth /
  sample rate / dropouts set under *Verfall* on the Spieltisch – so the keys a piece uses most
  fall apart first. The map shows every pipe (one row per stop, red = worn). The wear is saved
  with the project (not in patches: a patch does not make the instrument young again);
  *Alle Pfeifen neu* resets it. It only accumulates while the slider is above 0.
- **Reinheit** (adaptive pure tuning) – held notes pull each other towards pure intervals
  (springs between every pair of notes, strongest for octaves, fifths and thirds; a weak one
  holds the chord at its tempered pitch). New notes start in the chosen tuning and glide
  (*Zeit bis rein*): the beats calm down and the chord locks in. Even the wolf fifth is tamed.
  With the motion *Schwebung* the pipes stop turning as the chord becomes pure; the difference
  tones settle too. The title shows the largest correction in cents.
- **Tonnetz-Wanderer** – while you hold keys, a walker steps through the lattice of the tuning
  (fifths to the right, major thirds up) and sounds every key it comes to, starting at the key
  struck last. *Weg*: along the fifths (after eleven steps: the wolf), a chain of thirds
  (major, minor, major …), random, random with homesickness, or a spiral around the first key.
  *Schritt*: free (*Tempo*) or a note value of the project tempo. *Tonlänge* above 1 step lets
  the notes overlap. With the arrangement *Tonnetz* (Raum page) the sound takes the same walk
  through the room. Your own keys sound as usual. Not available with free tuning (Scala / MTS)
  or MPE. Patches 148–159 show all of this.

*Saal · Eis* (Saal page, below *Nachhall*): the walls turn to ice – in every early reflection
the low frequencies travel slower than the high ones (an all-pass chain per Ambisonics channel of
the reflections), so each reflection becomes a falling chirp from its own direction; the later
reflections (longer ways) chirp more. *Eis* blends from the plain reflections to only the chirps,
*Eis Länge* sets how long a chirp is (about 5–50 ms).

*Saal · Begehen* (button *3D begehen* on the floor plan): the Saal in 3D, seen through your own
eyes. The pipes float where Ambisonics places them (with their motion and modulation); sounding
pipes glow. **W A S D** walk, **dragging the mouse** looks around, the left and right arrow keys
turn, **Shift** runs, **Space** jumps, the **mouse wheel** changes the field of view, **Esc**
goes back. Walking is smooth: the speed builds up and dies away, the view follows the mouse
within a few hundredths of a second, and the ears go up with a jump. The
camera is the listener: walking moves the listener of the room simulation and the direct sound
(as *Hörer* on the living-organ tab does), the walls stop you. Turning your head is heard with
headphones (binaural, transaural) only; with the Ambisonics or loudspeaker outputs the field
stays still. A small map (bottom right) is turned with your view. While the view has the keyboard
the walking keys do not play notes: play over MIDI, or hold a chord with *Halten*.
*Fliegen* (**V**, button above the map) takes the weight away: forward goes where you look, up and
down with it, **Space** rises, **X** sinks, **Shift** is faster; switched off you fall back to the
floor. Without *Durch Wände* the floor, the ceiling and the walls still hold you. *Durch Wände*
(**N**) lets you walk or fly through the walls, floor, ceiling and the room model, up to 40 m around
the Saal; the engine keeps hearing from the nearest place inside the room, so outside you hear the
Saal as from its wall. Switched off, you are put back inside.
*VR* (standalone app only, Windows; the button above *Fliegen*) shows the Saal in a headset through
OpenXR, so any runtime works that speaks it (SteamVR, VIVE Hub / VIVE Streaming, Meta's, ...). Start
the headset's PC software first, click into the 3D Saal so it has the keyboard, then press *VR*; the
graphics card (*G*) must be on. Your head looks and listens: the ears turn with it (yaw and pitch) and
move with it when you step or lean. Every way of looking works: the print, *Fotoreal* (**O**), the
*Klangfeld*, *Licht aus*, the light rays and trails; switch them as always, with the headset on. **W A S D** still walk, towards where the head looks, and the mouse
and arrow keys turn the body; flying and *Durch Wände* work as before. Each eye gets its own picture of
the same frame (the processor projects the frame's triangles once more per eye, about 1.5 ms for both;
the card fills them at the headset's resolution), and the headset is handed exactly the view it asked for:
until v2026.12.24 each eye got a wider, even picture, and headset software that did not go by that laid
the two some eight degrees apart, seen double. *Fotoreal* draws everything twice and is heavy: its
resolution steps down by itself (100 to 50 %) until both eyes are done in about two thirds of the time
the headset gives. In *Fotoreal* and the *Klangfeld* the window shows what the left eye sees.

**The controllers in VR.** *Tap* is under a third of a second; *held* opens a wheel that hangs in front of you: choose
with the stick of the same hand, let go of the button to do it, or let go with the stick at rest to do nothing.

| | |
|---|---|
| left stick | walk, towards where you look; pressed: run |
| right stick | turn in steps of 30°; up: jump, or rise while flying; down: sink; with a pipe in the hand: nearer and further; pressed: all of *VR-Taumel* off |
| trigger on a pipe | knock (harder the further it is pulled); held: the pipe sounds; swept over pipes: strums them |
| grip on a pipe | take it, one in each hand; let go: throw it with the hand's swing |
| grip + trigger | pin the pipe exactly there; grabbing it again frees it |
| grip in empty air | the magnet: the pipes gather 1.6 m ahead of the hand; let go with a swing: they are all flung that way |
| grip in empty air + a thrust forward | the force push: everything up to 12 m ahead of the hand is driven away, harder the faster the thrust |
| both grips in empty air | the whole organ (or the chosen pipes) in your hands: carry, turn it like a steering wheel lying flat, pull it apart or press it together |
| **A** | shockwave; held and let go: stronger |
| **B** | starts or stops the choreography; held: a wheel of its figures |
| **X** | whirlwind where the left hand points; held: a wheel to arrange (row, circle, spiral, grid, scattered, *Linie zeichnen*, *Alle lösen*, *Alle heim*) |
| **X** + right trigger | choose pipes; arranging and carrying then only touch these |
| **Y** | undo; held: a wheel for the view (*Fotoreal*, *Klangfeld*, light, *Fliegen*, *Durch Wände*, lantern, *Zeitlupe*, *Hilfe*) |
| clap your hands | a clap in the Saal |

*Linie zeichnen*: hold a trigger and draw in the air; the pipes line up along the line, low to high. The controllers
tremble with a knock, a grab, a push and while a pipe sounds. *Hilfe* hangs this list in the Saal. If the pipes stand
still (*Bewegung*), the magnet, the push and the organ in the hands set the pulled stops to *Schweben* first. A take
records all of it. Listeners at an online concert have walking, knocking and one hand, as before.
Bindings are suggested for VIVE Focus 3 / Focus
Vision, Meta Touch, Touch Plus (Quest 3) and Touch Pro, Valve Index, Vive wands and simple controllers
(the runtime maps others). **Meta Quest:** connect it with Link (cable) or Air Link, and in the Meta
Quest Link app on the PC set it as the active OpenXR runtime (Settings > General); Virtual Desktop or
Steam Link through SteamVR work as well. *Meta XR Simulator*, a tool for developers, makes itself the
OpenXR runtime of the whole computer and cannot draw OpenGL: Rysum says so, and the headset's own
program has to be made the runtime again. The scene is built as often as the headset shows pictures
(72, 90 or 120 a second, as the runtime says; 90 if it does not). Left out in the headset: depth of
field (your own eyes focus) and the *Klangfeld* from outside. What the runtime said is written to `%APPDATA%\Rysum\vr-log.txt`. Built with Khronos' OpenXR loader 1.1.65
(Apache 2.0, linked in statically; `-DRYSUM_VR=OFF` leaves it out).
To test without a headset, the target `RysumFakeHeadset` is a small OpenXR runtime with a Quest 3's eyes that keeps
every picture it is handed: `XR_RUNTIME_JSON=<build>/Release/fake_headset.json RYSUM_FAKE_XR_DIR=<folder>
RYSUM_ONLY_WALK=1 RYSUM_WALK_VR=print,photo,field,light` on RysumUiSnapshot, then
`python plugin/tests/check_vr_eyes.py <folder>/print <folder>/photo ...` says whether the two eyes agree. Scenes named `wheel`, `help` and `press` show the boards and press buttons through
OpenXR (`RYSUM_FAKE_XR_PRESS="figure:60:66;shock:110:116"`: action, from frame, to frame). `RYSUM_ONLY_WALK=1
RYSUM_WALK_HANDS=1` tries every button and gesture on the pipes without any headset.
**VR-Taumel** (the button beside *VR*) makes the headset unsettling on purpose: what the eyes see no
longer agrees with what the head and body feel. Thirteen controls, each also on a MIDI controller (group
*VR* in the MIDI map), modulation and the *Verlauf*: *Augen verzerrt* (each eye its own size, tilt and
height, slowly changing), *Ein Auge wandert* (the left eye looks and moves on its own), *Ruckeln*
(pictures held for 1–7 frames at random and moving with the head), *Verzögerung* (the picture up to
0.4 s late, the Saal swims after the head), *Ein Auge verspätet* (the right eye up to 150 ms behind the
left), *Augenabstand* (1 = real; more: the Saal a model; 0: flat; below 0: the eyes swapped, near and far
reversed), *Kopfdrehung* (the view turns up to 3× as far as the head, or the other way), *Welt
schaukelt* (rolls, pitches and heaves like a ship), *Welt dreht sich* (up to 30°/s around you), *Blick
atmet* (the view widens and narrows), *Ein Auge dunkel* (the right eye darker: the Pulfrich effect),
*Tempo*, and *Gesamt*, which scales them all. A controller's jump glides in over about 0.2 s. The window's
view stays calm. **All off at once:** press the right stick (on Vive wands the right trackpad), **U**,
or *Alles ruhig* – each sets *Gesamt* to 0. Use it seated; nothing flickers.

The same for **the ears** (four more rows, also scaled by *Gesamt* and calmed by *Alles ruhig*): *Ohren
verspätet* (the head's turn reaches the binaural sound up to 500 ms late), *Ohren Kopfdrehung* (the
sound field turns ×−1…3 as far as the head; −1: the wrong way), *Ohren treiben* (the field drifts by
up to 10°/s around you), *Klang am Kopf* (the field turns with the head: at 100 % the sound sits in
the head). So one lag can be shown once to the eyes and once to the ears. Wenzel (2001) found
localisation robust up to about 500 ms of head-tracking latency, while a lagging picture makes people
sick; and head-locked sound collapses into the head (Brimijoin et al. 2013: 23 % externalised against
63 % with tracking). Hearing forgives the lag, the eyes don't.
*Raummodell laden …* takes an OBJ file (with its MTL colours, up to 80,000 triangles) as the
room you see; *Meter / Zentimeter / …* and *Z oben* (Z instead of Y as the up axis) fix the
import. The model is seen, walked (its walls stop you, steps up to 45 cm are climbed) and –
with *Modell hörbar* – heard: a pipe behind a wall or pillar of the model comes around its edge,
quieter and duller the longer the detour, and the late reverb is ray-traced through the model's
triangles. The Saal's shoebox stays underneath (not drawn): it gives the early
reflections, closes a model that is open somewhere, and its floor and ceiling are drawn far
beyond the model, so a model without a floor or a roof never shows a black void.
*Maße übernehmen* gives the Saal the model's width, length and height (as a rectangle).
*Zum Platz* goes back to the listener's place. The model's file and where you stand are saved
with the project (not with patches); a missing file is kept by name.
Eight rooms come with the plugin, in the menu of *Raummodell laden …*: *Kapelle* (12 × 24 × 9 m,
columns, pews, altar steps), *Hallenkirche* (21 × 40 × 15 m, three aisles, a west gallery
reached by a stair), *Krypta* (13 × 17 × 4 m, sixteen short columns under ribs), *Rotunde*
(18 m round, a ring of eight columns under a dome), *Kreuzgang* (a covered walk around an open
court with a well), *Treppenturm* (9 × 9 × 23 m, five flights of twenty steps up to a landing
20 m above the floor), *Kathedrale* (40 × 90 × 32 m, Gothic and cruciform: a nave of seven bays
between aisles, a transept, a choir and an apse with an ambulatory; clustered piers, pointed
arcades, a triforium and paired clerestory lancets, rib vaults 31 m high, three rose windows,
the organ on a west gallery, pews, a pulpit, choir stalls and the altar up three steps; the menu
gives the Saal its stone lining), *Philips-Pavillon* and *Roter Raum* (both below). Choosing one writes it as an ordinary
OBJ (with `rysum_modelle.mtl`) into
`Documents/Rysum/Modelle`, loads it z up in metres, gives the Saal its size and puts the listener
at a free place in it. They are closed (except the court), their walls have a thickness, and
their steps are 18–20 cm, so everything meant to be climbed can be.
*Roter Raum*: a waiting room as in a certain dream (11 × 13 × 5.2 m with a passage of 5 m straight ahead): red
velvet in real folds all round, a lacquered floor in dark and light zigzag, black leather armchairs, five
standard lamps, and three marble statues in long gowns, two beside the opening and one without arms at the
end of the passage. Everything is made in code, nothing is copied from the series. The print shows it in
greys, so choosing it from the menu switches *Fotoreal* on (**O** switches back); there it has no daylight,
only its lamps, which glimmer with the light off (**L**), and the floor mirrors the whole room. Its lining is
velvet: walls 0.45, floor and ceiling 0.12, highs 0.75.
Its materials work in models of one's own too: a material whose name starts with `samt` (velvet; dark if its
Kd is), `marmor`, `lack` (a lacquered floor), `leder` or `schirm` (a lamp shade: it becomes a lamp, and the
room then has no sun) is drawn as that in *Fotoreal*, with smoothed edges in both pictures.
*Philips-Pavillon*: the pavilion Le Corbusier and Iannis Xenakis built for Philips at the Expo 58
in Brussels (pulled down in January 1959), where Varèse's *Poème électronique* sounded from some
350 loudspeakers in its walls. The model is by Rysum's author (*Philips Pavilon12.obj*, an ArchiCAD export).
`plugin/tools/pavilion/build_pavilion.py` (Python with numpy and scipy) builds the shipped file from it: the axes of the
14 straight ribs are measured, nine ruled surfaces are laid between them on even grids and moved onto the model's surface
(median distance 1.4 cm, the thickness of its double sheet), two sheets 10 cm apart, round ribs, a floor under all of
it, the lowest corner at 0 / 0 / 0. It is about 37.9 × 29.3 m; its three spikes are
19.9, 17.7 and 13.1 m high; from the listening place one reaches about 500 m² of floor
with the shell at least 1.6 m above it, 4,150 m³ of air over it (counted in cells of 10 cm). The shell's
material is `schale`: faces of a material named so (in models of one's own too) are drawn smooth, with the file's own
surface coordinates (`vt`, in metres) if it has any, and never with curtains or panelling. 20,012 triangles in all.
Choosing it from the menu also sets the Saal's lining: walls 0.55, floor/ceiling 0.17 (the bare
floor and the lined, nearly level stretches of the shell together), high damping 0.6, scattering
0.5. The Saal's own values are kept: choosing another room, a file of one's own or *Modell
entfernen* gives them back (unless they were changed meanwhile; within a session only – after
reopening a project the lining stays); a patch that keeps the pavilion keeps its own Saal
settings.
Factory patch *198 Poème électronique – drei Klangwege im Pavillon* (set 21, rewritten in set 22
for this model where it was not changed) loads the pavilion with the light off and its lining,
and hangs the 41 pipes of three stops, lowest key to highest, in rows along three loudspeaker
routes on the shells, as seen from the listening place (each pipe 0.4 m in front of where its
line meets the shell): Gedackt round the walls 12° up (five of its pipes hang in a doorway),
Trompete from low on the wall half way round up towards the highest spike (2.0 m to 12.8 m: the
spike's inside narrows long before its 19.9 m tip), Mixtur from the second spike over to the
third and down. A scale walks the route, and each pipe glows as it sounds. Three stops for
Varèse's three tracks, rows for the sound routes of the 350 loudspeakers; the real routes are not
known in detail, so these are made up after the descriptions.
  - Sources: 5 cm prestressed concrete shells, nine hyperbolic paraboloids, 20 m high, a 17 m
    span, sprayed concrete inside (Summum Engineering, *Philips Pavilion*); asbestos on the inner
    walls, "a dark and sound absorbing cavern" (TU Berlin, *Virtual Electronic Poem – The Audio
    Reconstruction*; CIRMA Turin, *Virtual Electronic Poem: The Pavilion*); 350 loudspeakers in
    20 amplifier groups and the sound routes (Zouhar, Lorenz, Musil, Zmölnig, Höldrich, *Hearing
    Varèse's Poème électronique inside a virtual Philips Pavilion*, ICAD 2005). The model's height
    is 19.9 m against the published 20 m.
  - Acoustics: the TU Berlin EASE model, with asbestos absorption on the walls, gives 0.7 s
    (simulated, no frequencies or occupancy stated); Graz calls the original "very dry", Turin a
    sound-absorbing cavern (Wikipedia's "cavernous acoustic" points the other way). The lining
    above is an assumption chosen to meet the 0.7 s, not a measured or cited coefficient: the
    rays traced through the shells give 0.70 s (highs 0.37 s), Eyring for the measured inside
    0.53 s (the doorways and seams let some rays out into the Saal's box, which the formula does
    not know), a note through the engine dies away in about 0.8 s; the shoebox around the model
    alone would ring 1.6 s. As with every model, the early reflections come from the Saal's
    shoebox fitted around it (37.9 × 29.3 × 19.9 m), not from the shells (the Graz reconstruction
    did the same: a box, mirror sources to the 2nd order). Floor and ceiling share one absorption
    (0.17), so the box's flat ceiling 20 m up gives a first reflection roughly 0.1 s late and
    15–20 dB down (estimated from the geometry, not measured) that the lined, sloping shells
    would not have; and the two bands cannot show that the lining took little of the bass.
The room is drawn in greys like an old print, with moving film grain, and its surfaces follow
the Saal's acoustics: the wall absorption and high damping pick the nearest of the Saal page's
materials (*Stein*: ashlar blocks, *Putz*: plaster, *Holz*: panelling, *Glas*: leaded panes,
*Vorhang*: heavy folds, *Spiegel*: bright and smooth); the more a surface swallows, the darker it
is, *Streuung* makes it rougher, high damping duller. The floor and ceiling follow their own
absorption (stone slabs, boards, carpet).
*Single surfaces*: the floor, the ceiling and every wall can be of its own material. On the Saal
page choose the surface next to *Oberflächen* and press a material (again: back to the sliders);
in the 3D view look at a surface and press **M**. A surface with its own material reflects,
damps the highs and feeds the ray-traced reverb with that material's absorption, and looks like
it; they are saved with the project.
*The player and the pipes* (*Pfeifen: …* in the 3D view, or *Spieler bewegt die Pfeifen* on
Effekte · Lebendige Orgel): the listener pulls the pipes like a mass (*zieht an*), pushes them
away (*stößt ab*), lets them circle (*Umlaufbahn*) or drags them along (*Sog*), with *Kraft* and
*Reichweite*. It acts on stops whose motion takes place in the Saal (Flug, Fall, Schwerkraft,
Schwarm, Strömung) – and on the new motion *Schweben*, where the pipes rest at their place until the
player moves them (*Tiefe* = how free they are, *Geschwindigkeit* = an unrest of their own).
**G** lets the graphics card or the processor draw the picture (see chapter 6; the card is the default).
**L** (or *L Licht aus* in the row at the bottom) turns the light off: the room goes dark – with nothing sounding it can
barely be made out, the silent pipes only a ghost of an outline – and the sounding pipes light it - each a small lamp, brighter the
louder it sounds, lighting what faces it and fading with distance (no shadows); a knock flashes
as a spark. A full chord is brighter than one pipe, but not without end. Saved with the project.
The pipes look like what they are: the Gedackt as square wooden pipes with a mouth cut into the
front and a stopper on top, the Trompete as reed pipes - a round boot below and a long funnel
widening up to its open top; the others as tin flue pipes.

*Atmosphäre* (button in the row at the bottom) opens the look of the Saal: 28 controls in four columns,
all off at first except the shadows and the relief, each a plugin parameter (so modulation, scenes and the Verlauf move them; right-click
a slider for its modulation). *Tageslicht* and *Uhrzeit*: the light's direction, colour and strength from
the time of day (golden low morning sun from the right, white at noon, orange evening from the left,
dark blue moonlight at night), and the pipes cast shadows on the floor, longer the lower the sun.
*Lichtstrahlen* (*Strahlbreite*): shafts of light falling in through the wall on the sun's side; in the
dark they fall from the brightest sounding pipes. *Staub* (*Staub aufwirbeln*): dust drifting in the air,
lit by the rays and the pipes, stirred up when the Kalkant treads, a loud chord sets in or a pipe hits
something. *Pfeifenlicht* (*Lichtfarbe*, *Reichweite*): the sounding pipes light floor and walls in colour,
also with the light on, from warm white to each stop's own colour (Praestant gold, Gedackt amber,
Octave 4' green, Octave 2' sky blue, Sesquialtera violet, Mixtur ice, Trompete red, 16' warm white).
*Leuchtspuren* (*Spurlänge*): pipes that fly, fall, swarm or drift as bodies leave trails of light like
a long exposure. *Hallnebel* (*Nebel folgt Hall*): a mist as dense as the late reverb is loud – the
engine integrates what goes into each Saal's tail and lets it decay 60 dB in RT60, as a diffuse field
does, so after a chord the mist hangs as long as the hall rings and then clears. *Türen sichtbar*
(*Nachbarsaal hell*): the door of Saal 1 is an opening in its wall with a wooden leaf, open as far as
the door is, and the other Saal behind it, dimmer. *Wände vergehen* (*Zerfall in Stücke*): what the room
keyboard takes away dissolves – point by point, or in pieces up to 65 cm – and comes back when the key is
let go. *Gebrauchsspuren*: water stains on stone and plaster, stronger grain in wood, tarnished metal.
*Glanz*: glass, mirrors and metal catch brighter highlights. *Wellen*: a knock sends a ripple over the
surfaces near it. *Kamera schwankt*: the view sways more while walking and breathes while standing;
*Kamera bebt*: a hard knock nearby shakes it; *Schärfentiefe*: what is under the cross (a pipe, else the
middle of the view) is sharp, nearer and further things blur. The graphics card and the processor draw
all of it the same way (the GPU test compares them, including a frame with every effect on: 0.06 of 255).
The rays, dust and trails lie over the picture and are not in the 360° recording.
The shadows fall on the floor and the walls: from the sun of the time of day, and from the four
strongest lamps – the lanterns, the sounding pipes in the dark or with *Pfeifenlicht* (at most 1500
shadows a frame; none over the door's opening). *Schatten* (100 % at first) makes them fainter, 0 takes
them away – from the sun and the lamps alike. *Stimmung laden …* (in the panel) sets a named look
at once – *Klarer Blick* (all off), *Morgenandacht*, *Mittagslicht*, *Abendrot*, *Mitternachtsmesse*
(the light off), *Ruine im Nebel* (an open ruin), *Hof unter Sternen*, *Verlassene Kirche*; what it
does not name goes back to its start, and everything can be changed afterwards.

**Relief** (in the *Atmosphäre*, half-way up at first; needs the graphics card): every material is a texture with depth. Joints
between ashlars, the gaps between boards and slabs, the frames of a panelling, the folds of a curtain, and the pile of
a carpet shift against each other as you move and throw small shadows from the
lamp or the sun. The print, *Fotoreal* and the headset share the same surfaces; the *Klangfeld* sets part of its points into
the joints and folds, so its walls, too, show what they are made of. At 0 the print is as flat as before.

**Fotoreal** (the switch over the map in the corner, or **O**; the parameter `lookPhoto`) shows the same Saal
as if photographed instead of as a print: ashlar, plaster, oak, slabs, velvet and carpet with their own colour,
relief and polish (joints, folds and boards are really deep: they hide what lies behind and shade each other), pipes of tin that mirror the room, lancet windows with leaded glass cut half a metre deep
into the walls, the sun falling through them onto floor and walls, soft shadows, the light thrown back by every
surface, the pipes' mirror image in a polished floor, haze, bloom, and an exposure that adapts like an eye.
Everything else stays as it is (walking, grabbing, the cross, the map), and the *Atmosphäre* works here too:
*Tageslicht* and *Uhrzeit* move the sun (without them it stands half-way up, on the right), *Lichtstrahlen*
thicken the shafts in the windows' light, *Hallnebel*, *Pfeifenlicht*, *Gebrauchsspuren*, *Schärfentiefe*,
*Schatten* and *Wellen* do what they say, open Säle show the sky (a ruin has torn holes). The windows are
the picture's own: they change nothing in the sound. Walls of stone, plaster and wood have them where they
are high and long enough, a glass wall is all window, curtains and mirrors have none; a Saal without any is
lit by lamps under its ceiling. With the light off the lanterns and the sounding pipes light the room.
A loaded model gets the materials and the sun, but no windows.
It needs the graphics card (*G*). It lowers its resolution in five steps (100 to 50 %) until a picture takes
less than about 13 ms on the card; **Ctrl+Shift+P** shows the time and the step.
What it does not do: the lamps throw no shadows, a wall of mirrors shows the room only softly and without the
pipes, and the 360° recording and the films made by `make-video.ps1` keep the print (films from a score show it).

**Klangfeld** (the switch over the map in the corner of the 3D Saal; the parameter `fieldOn`) shows the
same Saal and what sounds in it as an abstract picture instead of the Saal's own. Everything else of the
3D Saal stays as it is: walking, looking, jumping, the cross, grabbing, knocking, clapping, the map,
*Immersiv* – and the ears go wherever you walk. The room is a cloud of points on its walls, floor and
ceiling, partly drawn anew every frame so it shimmers, partly standing in the joints and folds of the materials, lit where the sound reaches it; its edges are dotted
lines. A plane a little below the eyes shows the field of the sounding pipes as waves that cross, cancel
and add up, and the mirror images of the strongest pipes in the walls, floor and ceiling (the first
reflections) take part in it and glow faintly beyond the walls. Every attack sends out a wavefront, and
the walls throw it back: what is shown of a mirror image's front is the part inside the room. The late
reverb is a haze drifting through the room, as dense as the tail is loud. Each pipe is a bloom of its
stop's colour. Everything leaves trails (the picture falls back into itself, a little zoomed and turned
and drifting up), patches of coloured light wander through it, and it is grainy, with colour fringes and
dark edges. *Von außen* (`fieldOutside`) puts the camera outside, circling the room; looking around turns
it, you keep walking (the small ring is your ears, with dotted lines to the loudest pipes).

The light is gathered in a small picture (560 pixels wide) that is scaled up – the grain is part of the
look. Where the 3D Saal's picture comes from the graphics card (*G*), the Klangfeld does too, in the same
OpenGL context: the processor works out the field and where its points and discs fall (about 6 ms a
frame) and keeps the Saal's depths at a third of the size for the cross (under 1 ms); the card gathers
the light, lets the picture fall back into itself and puts tone, fringes and grain on it. Without a card
the processor draws all of it (about 20 ms a frame). Its controls replace the Saal's in the
*Atmosphäre* panel while it is on, each a plugin parameter (`field*`, modulated, in scenes and the
Verlauf, left out of the dice): *Nachleuchten*, *Korn*, *Wellen*, *Wellenfronten*, *Spiegelquellen*,
*Farbrausch*, *Zeitlupe* (how slowly the sound spreads, from 31.5 m/s down to 1.5 m/s), *Kamerafahrt*
and *Schwarzweiß* (towards the luminance, after the colour fringes; 100 % is black and white).

*Choreografie* (*Dauer*, *Weite*, in the same panel): a figure all the pipes dance once and come back
from – *Spirale aufwärts*, *Einsturz*, *Erblühen*, *Wirbel*, *Welle*, *Zerstreuen* –, every pipe a little
later than the one below it, so it runs through the keyboard. **J** or *Los (J)* starts it, so does
the switch *Choreografie los* (MIDI learn, a lane in the Verlauf: a bounce dances it the same) and
C1–B1 on the room keyboard's channel. The sound moves with the pipes. Pipes flying as bodies in the
Saal (Schweben, Flug, Fall, Schwarm, Strömung, and so whenever *Publikum* is on) dance it too: they are
carried through the figure around where they were when it started (kept inside the walls), and go on
from there afterwards.

**B** paints the material of the brush onto the square metre under the cross (walls, floor,
ceiling of the Saal, not of a loaded model), **Shift+B** wipes it off, **Ctrl+B** takes the next
material (*Stein*, *Putz*, *Holz*, *Glas*, *Vorhang*, *Spiegel*). The patch is seen, and heard: each
surface absorbs as the area-weighted mix of its own material and its painted part (curtain over the
whole front and back wall of a 14 × 28 × 11 m Saal: RT60 3.0 → 1.8 s). Saved with the project.

*Immersiv* (button in the top row, or the key **I**): nothing but the picture. The 3D view fills
the whole screen (the window goes to full screen for it and comes back afterwards), with no
buttons, no writing and no map – only the small cross in the middle stays. The mouse looks around
without a button held: the pointer is hidden and kept inside the view. A click knocks on the
pipe under the cross. **Esc** or **I** goes back; so does switching to another program, which
also frees the pointer at once.

The hands are also buttons in a row at the bottom (*E Druckwelle*, *Q Greifen*, *F Anhalten*,
*R Zurückrufen*, *C Klatschen*, *M Material*, *Springen*, *L Licht aus*), so each can be put on a MIDI button
(see *MIDI buttons for any button* in chapter 4) – also *Immersiv* itself. *Greifen*, *Anhalten*
and *Springen* act for as long as the MIDI button is held.

**Arranging the pipes.** Hold *Tab* to see every key of the 3D view. *Ctrl+click* chooses a pipe (again:
out of the choice), *Ctrl+double-click* its whole stop, *Ctrl+drag* a frame around several; *Esc* empties
the choice (red lozenges mark it). The keys **1 to 5** set the chosen pipes – or, with none chosen, all
pipes of the pulled stops – into a formation around where you stand: a row across the view (low notes on
the left, more than 24 in rows behind), a circle around you, a spiral, a grid ahead, or scattered at all
heights. They fly there and stay. **Ctrl+F1 … F8** keeps where the pipes stand now as a layout (saved
with the project, not with a patch), **F1 … F8** brings it back in one flight. **Ctrl+Z** undoes the
last shockwave, throw, call home, formation, layout or magnet (up to 24 steps). **Holding the right
mouse button** is a magnet a few metres ahead (where you look): the pipes gather around it in a loose
cloud, with *Shift* they flee from it, the wheel moves it nearer or further; moving the mouse meanwhile
still looks around, so the cloud can be led through the room. **Alt+drag** strokes over the pipes like
a hand over strings: every pipe the pointer passes is knocked once, as hard as the pointer is fast. In
the immersive view all of this happens at the cross. Stops that stand still start to hover when they
are arranged or drawn (as with E and Q).

**More hands.** *Holding the click* on a pipe (still, a little longer than a knock) sounds it like a
held key until the button is let go. With a pipe in the hand (Q held), the **right mouse button sets it
down** where the cross points – on the floor, against a wall, or in the air – and there it stays. The
**middle mouse button pins** a pipe: shockwaves, wind, magnet and whirlwind leave it where it is (a
small nail head marks it; again: free). **T** starts a **whirlwind** up to five metres ahead for four
seconds (Shift: stronger): the pipes near it go round and are lifted. **P** pauses everything that moves
until P again; **Z held** is slow motion (the pipes' time at a quarter).

**The room.** **Ctrl+wheel** makes the Saal larger or smaller (its *Größe*, 0.25 to 3 times), and the
reverberation grows with it (not with a room model loaded: it has its own size). **Alt+M** gives every
surface of the Saal the next material of the one under the cross (M alone: that surface only). **K**
puts a lantern where the cross points (up to 16, saved with the project): with the light off (L) each
lights the room around it like a sounding pipe; *Shift+K* takes the nearest away, *Ctrl+K* all of them.
**H** leaves your ears where you stand: you walk on and watch while you hear from there (a red ring
marks the place); H again brings them back.

**Controls of this computer** (the button *Steuerung …*, kept in Documents/Rysum/Steuerung.xml): how
fast the mouse looks around, the mouse upside down (up = look down), and the walking pace (also
*Shift+wheel*).

*Publikum* (the last button of that row): the audience plays along with their phones. A QR code
appears in the corner of the 3D view (also in the immersive view, so it can be projected) with the
address under it; phones on the same network open a small page there, nothing to install. Every
phone gets one pipe of its own, marked with a ring of its colour in the view, and its name on the
phone. **Holding the pipe's picture** plays it like a held key (for as long as the finger stays on
it; a phone that goes quiet lets it go after 0.7 s; two phones on one pipe share it), **tapping**
beside the picture knocks the pipe, a quick **swipe** sends it off with a shockwave from where the
player stands, **holding and dragging** blows it like wind (up on the phone = the way the view
looks). Every phone moves only its own pipe. Only pipes that are free in the Saal take part; when *Publikum* is switched on, the pulled
stops that stand still start to hover (once, then the phones change no settings). A phone can knock
about ten times a second and send a shockwave every 1.5 s; all together, at most one shockwave every
0.15 s. At most 24 pipes are held by phones at once. Up to 48 phones; a phone that leaves gives its pipe back after a few seconds. *Publikum* is
never saved: opening a project does not open the page. The page is plain HTTP on port 8787 (8788 …
for a second Rysum). Windows asks once whether Rysum may use the network – allow it for private
networks. If that question was cancelled, Windows quietly blocks Rysum: the page then opens on the
PC itself but not on a phone, and after 20 s without a phone a red line under the QR code says so.
Then open *Windows-Firewall → Erweiterte Einstellungen → Eingehende Regeln*, open the two rules
named *Rysum* (or the DAW's) and set them to *Verbindung zulassen*. Guest and public Wi-Fi often keep phones from reaching other devices; then a phone hotspot
or a small router of one's own is the way. Tilting the phone is not used: phones only give their
motion sensors to secure (HTTPS) pages.

**Bruch** – under the pipe every phone has four buttons, *Klang*, *Raum*, *Bild*, *Maschine*: press
the one that fits when the illusion breaks for you. The 3D view (and the projection) shows the
running count per kind under the QR code, the latest kind lit red for a moment; every phone shows
the counts too. A phone counts at most once every 1.5 s. Each press is written to
`Documents\Rysum\Publikum\Brüche <date time>.csv` – a new file and a new count every time
*Publikum* is switched on – with the second of the session, the *Verlauf* clock (beats and seconds at
its tempo), the phone, the kind, and what was going on: Verfall, Verfall · Raum, the sound's and the
picture's glitches, *Bild gegen Klang* / *Bild unscharf*, the ears' latency and head-locking, the eyes'
latency, *Höhe auf dem Ring*, the scene and the staged crash's phase. So the room answers live which
breaks sharpen the listening and which only hurt; the file lines up with a take of the Verlauf.

*Illusions* (the row of sliders under the buttons; all off at first, all of them parameters – they
can be modulated, automated and put on MIDI knobs with a right-click):

- **Selbstspiel** – the room plays itself. A pipe that knocks against a wall, the floor or the
  ceiling sounds its own note, longer the harder it hits. Needs stops whose motion happens in
  the Saal (*Flug*, *Fall*, *Schwarm*, *Strömung*); nobody has to play. At most 40 such notes
  at once, and never at the cost of what you play.
- **Wachsen & Brechen** – pipes that are not sounding slowly grow and sink in pitch (up to twice
  their length, an octave down: half a minute at 100 %, a quarter of an hour at 10 %). A hard
  knock breaks a pipe in two: it is half as long and an octave higher (down to a quarter), with
  a crack. You see the lengths. Turned to *aus*, every pipe finds back within a few seconds;
  **R** mends them all at once. One pipe stays one pipe: the broken-off half is heard as the
  crack, it does not fly on as a second pipe.
- **Flüstern** – a pipe within arm's reach of your head (1.4 m) is also heard at the two ears
  themselves, and leaves the room sound as it comes: the near ear much louder (more than 10 dB
  at 15 cm), the far one later and duller, the tone warmer. Take a pipe with **Q** and bring it nearer with the **mouse wheel** (down to 20 cm),
  or let the pipes come to you (*Pfeifen: ich ziehe an*). Headphones (binaural, also over two
  loudspeakers) and stereo only; with Ambisonics or loudspeaker output it does nothing.
- **Zeit als Entfernung** – the front of the room plays the past. At your usual place you hear
  the present; at the front wall what sounded so many seconds ago (up to 20 s; with many
  Ambisonics channels the memory is shorter, e.g. about 14 s with third-order binaural at
  48 kHz). Walk forwards quickly and time runs backwards; walk back and it catches up, at up to
  four times the speed. The top line says how far back you are hearing. It also follows the
  listener's automatic walk (*Effekte → Hörer*), without the 3D view.
- **Hörraum** – the late reverb belongs to a room of another size than the one you see and walk
  in (× 0.25 … × 8): see a chapel, hear a cathedral. The early reflections stay those of the
  room you see – that contradiction is the illusion. Needs *Saal an*.
- **Wandnähe** – the nearer you come to a wall (from 3 m), the larger and louder the late
  reverb, as if another room opened behind it. Needs *Saal an*. The reverb is recalculated as
  you walk (a few times a second, crossfaded).

*The player's hands* (keys in the 3D view; with **Shift** stronger):


**E** – a shockwave: a deep burst pushes every pipe away from you, the nearer the harder, and
they knock on the walls. **Q** (held) – takes the pipe under the cross (it gets a ring when a
pipe is within 9 m), carries it ahead of you, and throws it when you let go – with the speed
of your hand and your walk; a hovering pipe stays where it comes to rest. **F** (held) – holds
everything that moves still. **R** – calls every pipe back to its place in the organ.
**C** – a hand clap where you stand, to hear the room from there. In a concert everyone may clap,
whatever the hands may do, and everyone hears every clap from where the clapper stands. A **click** on a pipe knocks
on it: it rings with its own modes and faintly its note, without its key.
Pushing, carrying and throwing need the pipes to be bodies in the Saal: a stop that stands still
is given the motion *Schweben* by E and Q (the 3D view says so); stops with another motion
(Rotation, Pendel …) are left as they are. Pipes the player has just moved knock on walls even
when *Aufprall* is turned down.
The pipes are real 3D pipes – a conical foot, the
round body, the mouth turned towards the listener's place. The view is drawn on several
threads at the screen's full resolution and lowers it by itself when a frame takes too long.
*Out of sight* (floor plans that are not convex: L, cross, apse …, also when walking with
*Hörer*): when a wall stands between you and a pipe, its direct sound comes around the corner –
from the corner's direction, over the longer way, quieter and duller the sharper it bends
(over two corners into the far arm of a cross). The reflections still come from where they
reach you. The 3D view shows how many sounding pipes are heard around a corner.

**Modulation**
- *LFO 1–4*: shape (sine, triangle, saw, square, random steps, smooth random), *Tempo*
  0.01–20 Hz or *Sync* to the project tempo (note values), *Versatz je Pfeife* (spread):
  0 % = all pipes move together, 100 % = one full cycle spread across the pipes – along the
  keyboard (a wave running from low to high) or randomly. The dots in the display show
  where each key's pipe is on the wave. Spread only acts on the *Pfeife:* targets.
- *Hüllkurve 1–2* (envelopes): delay, attack, decay, sustain, release. *Pro Pfeife* = every
  note runs its own envelope; *Global* = one envelope, every key restarts it from zero
  (also a key added to a held chord) and it releases when all keys are up. Global targets (any parameter) always follow the global
  envelope.
- Further sources: *Tastenlage* (low key −1 … high key +1), *Modrad* (CC 1), *Zufall je Ton*
  (a new random value per key press), *Anschlag* (key velocity 0 … 1, per note – each pipe keeps
  the velocity its key was struck with; global targets follow the last note), *Tonhöhenrad*
  (pitch wheel −1 … +1; it bends nothing by itself – route it to *Pfeife: Tonhöhe*, e.g. 17 %
  = ±2 semitones, or anywhere else), *Schwebung* (per pipe: how fast it beats with the other
  sounding pipes, see Effekte · Stimmung & Belichtung), *Balg (Winddruck)* (the pressure of the shared
  bellows, 0 … 1, see Effekte · Lebendige Orgel), *Raumtastatur* (how far the room keyboard's
  held keys pull now, 0 … 1, see Saal).
- *Zuordnungen* (24 slots, scroll the list): source → target, amount ±100 % (click the
  amount to type it), and **± / +**: ± = bipolar (an LFO swings around the slider value),
  + = unipolar (it only pushes one way, 0 … amount; envelopes and the mod wheel are 0 … 1 anyway).
  Targets:
  - *Pfeife: Richtung / Höhe / Abstand / Lautstärke / Tonhöhe / Helligkeit / Hall-Anteil* –
    act on every pipe separately (at 100 %: ±180°, ±90°, ×8 distance, ±36 dB, ±12 semitones,
    ±6 octaves of brightness, ±24 dB room send);
  - *Pfeife: Wind / Verfall / Windschwankung / Knistern* – also per pipe: the pipe's own stop wind
    (added to the stop's *Wind* slider, ±100 %; 0 % = the pipe falls silent, low wind = flatter,
    duller, unsteady – with wind model *instabil* also its edge tone), its amount of *Verfall*
    (mode *pro Pfeife*, using the Verfall section's grain / bits / rate / dropouts), its
    *Windschwankung* and its crackle (*Knistern*, Effekte page). Example: *Hüllkurve 1 pro Pfeife*
    → *Pfeife: Wind* −80 % with a slow attack lets every note start full and sag on its own;
    *Tastenlage* → *Pfeife: Verfall* wears out only the high pipes;
  - in submenus, added on top of the pipe's stop setting (Raum · Pfeife / Wolke, Verfall, Glitch):
    *Ansprache · Abriss · Obertöne* (Ansprache ±1, Schärfe / Nur Ansprache / Wiederholen /
    Abriss ±100 %, Obertöne ab ±4 octaves, Pegel ±24 dB, Anschlag ±100 %, Luft umkehren ±100 %),
    *Wolke* (Menge ±100 %, Dichte and Korngröße ×8 / :8, Streuung ±180°, Zeitstreuung ±150 ms),
    *Verfall* (Körnung / Aussetzer ±100 %, Bittiefe ±13 bits, Abtastrate ±6 octaves – only in the
    mode *pro Pfeife*, and only where the pipe's *Verfall* amount is above 0) and *Glitch*
    (Stottern, Bandschnitt, harte Kanten, Clipping ±100 %), *Abstrahlung* (Ausdehnung and
    Abstrahlung ±100 %, Ausrichtung ±180°, Drehung ±4 turns per second). *Wiederholen* and the hard start of
    *harte Kanten* are taken when the note starts, *Abriss* and the hard release when the key
    is let go; everything else follows the modulation all the time (Obertöne Pegel and Luft
    umkehren glide over ~4 ms). Example: *Zufall je Ton* → *Pfeife: Ansprache* +60 % gives every
    note its own chiff; *Tastenlage* → *Pfeife: Wolke Menge* dissolves only the high pipes;
  - every continuous parameter of the plugin (stop volume, motion speed, wind, Verfall,
    Doppler, Hall, even the LFO speeds themselves …), amount = share of the slider's range.
    **These are global:** one value for the whole instrument. There the per-pipe sources act
    as one: an envelope *pro Pfeife* behaves like the global one (every key restarts it), the
    LFOs' *Versatz* does nothing, *Tastenlage* / *Anschlag* are those of the last note. For
    something to differ from pipe to pipe, use a *Pfeife:* target (the target menu lists them
    first, the tooltip on a routing's target says which kind it is).
- **At the slider itself:** a modulated slider shows each routing's range as a red bar with a
  small red lozenge at the full-amount end – drag the lozenge to set the amount right there
  (Shift = 5 % steps); the white tick shows where the modulation is right now.
- **Right-click any slider** → *Modulieren mit …* picks a free slot directly (or removes an
  existing one). A modulated slider shows a white bar and arrow where the modulation takes it
  right now. In the Raum view the pipes move with *Pfeife: Richtung / Höhe / Abstand*
  modulation (silent pipes show the LFO part; sounding ones also their envelopes).
- Everything is updated every 64 samples (≈1.3 ms), so even fast LFOs stay smooth. Amounts
  are automatable parameters; sources and targets of the slots are saved with the project.
- **MIDI-Regler** (the second tab of *Zuordnungen*): knobs, faders and buttons of your MIDI
  keyboard on any control of the plugin – see section 4.

Pipes the preprocessing flagged as unusable (Gedackt f and f♯ in the current
samples) are replaced by the neighbouring pipe, pitch-shifted to the exact
meantone pitch. Noise samples you delete from `samples\noise` are simply skipped. Your own sounds live in
`samples\noise\eigene` (see Effekte); the preprocessing never touches that folder.

### Aufnahme – recording, playing back, exporting

The square with the red dot in the top bar opens the page *Aufnahme* (click it again to go back). It records what you play
as **notes and sound at once**: every MIDI message (all channels, velocity, bends, pressure, controllers) and the sound that
goes out, to the sample at the same time. The dot blinks while something is recorded, whatever page is open.

- *● Aufnahme* (key R) begins, pressing it again ends. *Start* chooses when: at once, after one or two bars counted in, with
  the first key, or with the host's playback (then it also ends with it). *Metronom* clicks on the beats of *Tempo* (the
  organ's own tempo, or the host's when the organ follows it); the click is only heard, never recorded. Notes already held
  when it begins belong to the recording.
- **Playing back** (space bar): *Noten durch die Orgel* plays the notes through the organ *as it is set now*, so you can
  change stops, room, wind and effects afterwards and while it plays. *Aufgenommener Ton* plays the sound as it was.
  Controllers that moved stops, wind or assigned controls stay out unless *Regler mitspielen* is on; pedal, bends and MPE
  always play. *Klang von damals* sets the organ as it was when the recording began (undo takes it back).
- *+ Dazuspielen*: the chosen recording plays while you play along. The result is a new recording with one more track; the
  old one stays. Tracks can be switched off, renamed and deleted. You hear the recording a little later than it is
  computed and play to that, so the new notes are written that much earlier: by the delay of the audio device (*▾* beside
  the button shows it), or by a value of your own – Bluetooth headphones add 150 to 250 ms the device does not tell.
  The recorded *sound* stays as you heard it.
- **The timeline**: the sound as a waveform, under it the notes of each track. Click: go there. Mouse wheel: closer or
  wider, with Shift along. In the band above the ruler drag the part that is played, looped and exported (Shift: to the
  beat, double-click: everything). The recording itself is never cut. *Quantisieren* moves the part's notes to the grid by
  25 to 100 %, their lengths stay. Ctrl+Z takes back changes to the recording.
- **The list** on the left: rename (double-click), delete (Del, into the recycle bin), show the folder. Every recording is a
  folder in `Documents/Rysum/Aufnahmen` with `Ton.wav` (32-bit float, the channels of the output), the notes and the
  settings. A project remembers which recording was chosen, not the recording itself.
- **Export**: the recorded sound, or *Noten neu gespielt* – a second, silent organ plays the notes again, with the settings
  of now or of then, independent of real time, with the reverb to its end. WAV with 16, 24 or 32 bit (float) at the
  recorded rate or 44.1 to 96 kHz, MP3 with 128 to 320 kbit/s, or a MIDI file (.mid, one track per track, with the tempo).
  *Pegel* keeps the level (only what would clip is written quieter, and it says so) or brings the loudest place to −1 dB.
  With AmbiX or a loudspeaker layout as the output a WAV keeps all channels; MP3 has only two, so AmbiX becomes the
  headphone mix (binaural) and loudspeakers a stereo mix. MP3 uses the encoder that Windows brings along; on other
  systems, and on editions of Windows without it, the MP3 entries are greyed out.
- **Film …** makes a finished video (MP4 with sound) of the chosen recording: the notes play the organ again while a camera
  moves through the 3D Saal. *Kamera*: a concert film with cuts where the music breathes and close shots of pipes that are
  sounding, one long way without a cut, around the pipes, close to them, or from the listener's place. *Raum*: as set, or one
  of the built-in rooms. *Bild*: photoreal, the engraving, the Klangfeld. *Orgel*: as it is set now, or as it was then.
  *Ton*: played anew for headphones or in stereo, or the recorded sound. *Format*: wide, tall for phones, square, or a small
  draft to look at first. Every picture is drawn on its own: in 1920 x 1080 a film takes about four times its length on a laptop with built-in graphics; the page
  says how long it still takes, you can go on playing meanwhile, and closing Rysum ends it. Films are drawn by
  `RysumVideo.exe`, which has to lie next to `Rysum.exe` (it does in the download), and written by the encoders of Windows.
  It needs about 2.5 GB of free memory. In a DAW, open the recording in the standalone program instead: the recordings are
  the same.
- In a **Konzert** the organ is recorded, the voices of the listeners are not, and the page says so.
- The sound is written while you play, so a long recording does not fill the memory. If the program or the computer
  crashes, all but the last second or so is there, and the list marks it as rescued. When the disk is nearly full the
  recording ends and is saved. Closing the program finishes a running recording.
- In a DAW the plugin can do all this too, but it only runs while the host processes audio. The host does not
  tell the delay of its audio device, so set the one for overdubs by hand there (*▾* beside *+ Dazuspielen*).

### Patches

The bar at the top left: ◀ / ▶ step through the patches, the name opens the list,
*Speichern* saves (same name = replace). A patch holds everything that makes the sound:
stops, all sliders, pipe layouts and positions, muted pipes, modulation routings and the
loaded impulse response (by file path). It does **not** change the output format
(stereo / AmbiX order belongs to the track) or the samples folder.

Patches are plain files in `Documents\Rysum\Patches\*.rysum` – copy, rename, back up or
share them. Example patches are written there on first start, and new ones with each new
set (deleted ones are not re-created). Set 9 (59–79) shows the newer features:
59–63 Lucier (live), 80 Lucier as a piece (74 too, with the input), 64–67 expression (MPE pressure / slide – polyphonic or channel aftertouch
work as pressure too), 68–71 scenes (move *Überblenden* on the Spieltisch; 70 moves by itself
with an LFO), 72–79 the audio input (they switch it on); set 11 (81–85): notes spread to single
pipes and stops in different rooms; set 12 (86–99): Saal floor plans (86 L-shape round the
corner, 87 rotunda / whispering gallery, 88 cruciform church, 89 fan, 90 a plan that breathes
with an LFO), Verfall · Raum (91 weathering, 92 direction grid, 93 sphere of sand – crushed and
dropping out, 94 ghost directions, 95 an LFO erodes the sphere and lets it grow back) and grain
clouds (96 shimmering Mixtur, 97 the organ dissolves – move *Überblenden* A → D, 98 a choir from
all directions, 99 clouds circling in an octagonal hall while the sphere weathers). 91–95 need an
Ambisonics output (AmbiX, binaural or loudspeakers); in stereo only 92's grid is heard. Set 13 (100–117): Ansprache (100 soft speech, 101 sharp chiff on the high
registers, 102 only the chiff, 103 repeated chiff), Abriss (104 breath, 105 sighs in a cruciform
church), upper partials (106 glass organ, 107 under the ceiling, 108 needle attack), 109 inverted
air (distant presence), key-click resonance (110, 111), glitches (112 stutter, 113 tape splices,
114 hard edges, 115 clipping storm), 116 an LFO breathes the Ansprache, 117 everything decays.
101, 102, 110, 111 and 114 use registers other than the Praestant 8′, so they are quiet or silent
in a build that only has the Praestant samples. Set 14 (118–133) is made for playing with the hands – velocity,
pitch wheel (±2 semitones per pipe unless noted), mod wheel, pressure / slide: 118 from a breath to
a scream (velocity shapes chiff, brightness, level, overtones, distance, the ringing keys), 119 a
church becomes a machine (mod wheel through four scenes), 120 out of breath (pitch wheel down
starves the wind, wind model *instabil*), 121 the pipe under the finger (pressure blows it – needs
aftertouch or MPE), 122 a long walk (four slow random LFOs, never the same), 123 glass shatters
(hard notes cut and clip), 124 no note like the last (*Zufall je Ton*), 125 the organ evaporates
(mod wheel: only the chiffs remain, in a cloud, far away), 126 clockwork (every pipe gated at its
own phase), 127 the organist has been drinking, 128 every note crumbles on its own (pressure holds
it together), 129 four organs on the mod wheel, 130 gravity (pitch wheel lifts the pipes into the
vault), 131 continuum (MPE pressure and slide), 132 slow erosion (ten minutes and more), 133
explosion (velocity, pitch wheel ±12 semitones). Set 15 (134–147): the tuning in space – 134 the tuning dances
(motion *Schwebung*), 135 wolf howl (beats make the impure intervals crumble), 136 beats as light
(impure intervals dissolve into clouds), 137 resultant bass, 138 ghosts between the pipes, 139
ice hall, 140 frozen rotunda, 141 mirror image, 142 echo of the past (double exposure, again and
again), 143 light trails, 144 twenty seconds (long exposure of jumping pipes), 145 the tuning as a
map (Tonnetz), 146 the map floats (Tonnetz + beats), 147 the tuning becomes space (everything on
the mod wheel). Set 14 also re-issues 70: factory scenes used to
store the routes at 0 %, so moving through the scenes switched the LFO off that moves them.
Set 23 (199–207): the grain cloud's per-grain values – 199 an octave of grains over the
Praestant (mod wheel: more of them), 200 glass rain (short, random grains from the edge, many
thrown into the Saal), 201 the horizon (2D; the mod wheel draws the grains in), 202 a low choir
an octave down, 203 clockwork (grains in strict time with hard edges, two paces), 204 the tuning
crumbles (mod wheel: each grain up to an octave off); 205 the wind runs out (scene B: wind off,
45 s; scene C: three minutes), 206 a metal glockenspiel over the Gedackt, 207 a note arpeggio
whose grains fly off into the Saal. Set 24 (208–217): expressive patches that bring several
effects together – 208 an evening song on the flutes (MPE: pressure opens the tone, slide lets an
octave of grains bloom; tremulant, wind chest, sympathetic pipes), 209 a cathedral in fog
(released chords stay as a smeared cloud, a long exposure layers them; mod wheel: more of the
past), 210 a Vox humana choir drifting over the Gedackt (mod wheel: deeper tremulant), 211 bells
over a Praestant that tunes itself pure, with swaying beats and difference tones (mod wheel:
shimmer), 212 glass Mixtur with a double exposure that the mod wheel turns around the room, 213
the Trompete in a storm (velocity barks, pressure brightens, turning pipes draw a Doppler), 214
fragile silence (a quiet Gedackt that whispers, crackles and leaks; mod wheel: more wear), 215
three clouds on three stops at three pitches (MPE: pressure dissolves, slide widens), 216 pure
tuning that blooms while the chord is held (mod wheel: purer and faster), 217 night rain (a
random arpeggio with wooden bells, grains into the room and an echo turned in it).

A patch made with the input on switches the input on when it loads; every other patch leaves
the input as it is (on or off belongs to your setup, like MPE).
The project in Reaper still remembers everything on its own, patches are extra.

### Eingang – audio input (page Raum, last row of the list)

Live audio – a voice, an instrument, another track – placed and moved in the same space as the
pipes. Switch it on with the square left of **Eingang (Audio)**; click the row for its panel:
*Mono / Stereo* (two sources, *Breite* apart), *Pegel*, *Richtung*, *Höhe*, *Abstand* (level,
air and travel time like a pipe: moving sources get Doppler), *Kreisen* (turns around you, °/s),
*Hall-Anteil*, and **Ort**: *eigener Ort*, or *auf <Register>* – the input rides on the pipes of
that stop and makes its motion (left on the low, right on the high side) –, or *beim Spieler*: where
the player stands in the 3D Saal. In a concert every listener hears it from the player's figure
(as it walks); the player hears it just before its own face. **Tasten öffnen**:
the input only sounds while keys are held (*Ausklang* = how fast it closes). Drag the input
in the top view to place it.

Everything after the pipes works on it too: simulated room (Saal) or impulse response, echoes,
Verfall on the sum, Lucier, the output (stereo / AmbiX / binaural). Its loudness is also the
modulation source **Eingang (Pegel)** – even with the input off, so a voice can open the
organ's wind or brightness without being heard.

How the audio gets in:

- **Reaper:** the instrument has inputs. Audio on Rysum's own track goes in directly
  (record or route it to the track); other tracks: a send to channels 3/4 (side chain).
- **Ableton Live:** put **Rysum FX** on the audio track (for a microphone: monitoring *In*).
  To play the organ as well, set a MIDI track's *MIDI To* to that track / Rysum FX. The
  instrument also has a side-chain input for hosts that offer it.
- **Standalone app:** *Options → Audio/MIDI settings*, choose the input, and untick *Mute audio
  input* (use headphones – speakers feed back).

**Plugins on the input** (standalone app): the button **Plugins …** in the input's panel opens a
window with four slots. Load a VST3 into a slot (*Laden ▾*: the plugins found in the usual VST3
folders, or *Datei wählen …*) – a guitar amp simulation, then a feedback canceller, say. The input
runs through them from the top down before it sounds in the room (and before it goes to the
listeners of a concert). *Fenster* opens a plugin's own window, *an* switches it off and on
(bypass), *×* removes it; the window shows the latency they add. A mono plugin gets both sides
together and its output goes to both. The chain is saved with the project and restored when the
app starts; a project without plugins leaves the chain as it is, and a plugin missing on this
computer is kept (shown as *fehlt*) so saving the project again does not lose it. A plugin that
crashes takes the app with it – it runs in the same process.
- **Rysum FX** works the same in every host: its input is the track's audio, MIDI routed to it
  plays the organ. The input is on by default there.

### Pipes on / off, notes to single pipes

- **Pipes** (Raum page, under *Anordnung*): the 41 pipes of the selected stop; click to mute
  one, drag across several, right-click for patterns (all on, all off, every other one, lower /
  upper half, half at random, invert). Muted pipes do not speak; in the top view they are faint
  rings. Saved with the project and in patches.
- **Töne verteilen** (Spieltisch, Traktur): instead of every pulled stop sounding each note,
  every note goes to a single pipe of one stop:
  - *der Reihe nach*: 1st note on the first pulled stop (console order, left to right), 2nd note
    on the next, …;
  - *nach Lage*: by position in the chord at the moment it is played – the lowest held note on
    the first stop, the next one up on the second …;
  - *zufällig*: a random stop, never twice the same in a row.
  Muted pipes are skipped (the note goes to the next stop that has that pipe). Pulling a stop
  while notes are held does not add them to it.
- **Register-Arpeggio** (Spieltisch, Traktur, tab *Arpeggio*): while a chord is held, the pulled
  stops join it one after another at the project tempo. *aufbauen*: one stop, then two … then all,
  and they stay; *auf und ab*: up to all and back down to one, again and again; *im Kreis*: up to all,
  then from the first alone again; *einzeln wandern*: always one stop, the next one every step;
  *Raster*: the steps you draw. *Raster …* opens a grid with a row per stop and 1–16 steps (*Schritte*):
  click a cell to turn it on or off, drag to paint, *Leeren* empties it; the step being played is marked.
  The grid is saved with the project and in patches.
  *Art*: *schalten* (a stop that comes in strikes anew, one that leaves falls silent) or *Wind* (all pulled
  stops sound with the chord, and the arpeggio gives each stop its wind or takes it away: the pipes breathe
  in and out, sinking and darkening while the wind is missing). *Windzeit* (10 ms … 4 s) sets how long the
  wind takes to come or go.
  *Schritt*: a note value (1/1 … 1/64, and triplets), counted from the chord's first note (a key added
  later joins the stops sounding now). *Reihenfolge*: as on the console, low to high (by footage, 16′ first;
  stops of one pitch as on the console), high to low, or shuffled for every chord. With *Töne verteilen* each note also keeps
  sounding on its own stop, and the arpeggio adds the others. A stop pulled during a chord comes in on
  its turn. All three are automatable (not touched by the dice). Works in every tuning and with MPE.
- **Arpeggios as modulation sources**: *Arpeggio Ton* (the note arpeggio's step that struck the key) and
  *Arpeggio Register* (the stop arpeggio's step at which the stop came in) go from −1 to +1 over the
  cycle. Routed to *Pfeife: Richtung* at 100 %, each step sounds from its own place around you; with
  *aufbauen* every stop comes from its own direction.
- **Arpeggiatoren** (Spieltisch, Traktur, tab *Arp 1-3*): three arpeggiators, each playing **only the
  stops given to it**, while the other stops play the keys as they are held. Pick an arpeggiator with
  *1 / 2 / 3*, then click the stop buttons below (*P 16*, *P 8*, *G 8*, *4*, *2*, *Sq*, *Mx*, *Tr*) to give
  it a stop or take it back; a number after a stop's name says it belongs to another arpeggiator. Each
  has its own mode (*aufwärts*, *abwärts*, *auf und ab*, *wie gespielt*, *zufällig*, *Akkord*), *Schritt*
  (1/1 … 1/64 and triplets), *Oktaven*, *Tonlänge*, **its own tempo** (all the way left: *= Tempo*, it
  follows the global tempo) and **a rhythm**: *Treffer* of *Länge* steps sound, spread as evenly as
  they go (3 of 8: x..x..x., a tresillo; 4 of 4: every step), the others are rests. Two or three of
  them at different steps, tempos and rhythms play **polyrhythms** over one held chord, e.g. Gedackt
  in 3 of 8 sixteenths against Mixtur in quarter triplets at 90 BPM. All of it is in the MIDI map
  (group *Arpeggio*) and can be modulated; the dice leave it alone. They step through the keys the
  organ gets, so with the *Noten-Arpeggio* on as well they follow its notes.
- **Tempo** (same tab): the tempo of everything that runs in time – the arpeggios, LFOs in sync, the
  echo. With *Host* on (default) a host's tempo wins when it has one; off, or in the standalone app,
  this slider sets it (20–300 BPM, default 120).

## 4. MIDI

MIDI note = sounding pitch (C2 = 36 … a″ = 81). Velocity shapes the key clicks: a light touch
gives a quieter and duller click, also when the key comes up. C♯2, D♯2, F♯2, G♯2 and g♯″ do not
exist on the organ and stay silent (short octave). Sustain pedal (CC64) works.

With a free tuning (Scala or MTS-ESP, Klang page) every MIDI note 0–127 on every channel can sound,
each at the pitch the tuning gives it (see *Stimmung*). MIDI Tuning Standard SysEx is read there.
The pitch wheel and velocity are also modulation sources (*Tonhöhenrad*, *Anschlag*), and so are
pressure and slide (*Druck (MPE)*: MPE pressure, polyphonic aftertouch or channel pressure;
*Gleiten Y (MPE, CC 74)*), per note, and how far a finger has slid sideways since it struck
(*Gleiten X (Linn / MPE)*, below).

### MPE (Lumatone, LinnStrument, Seaboard, Osmose …)

Switch on *MPE* (Klang page, MIDI). Then every note is on its own MIDI channel (2–16) and is
bent, pressed and slid on its own:
- *Pitch bend* on a note channel bends only that note; *MPE-Beugung* is the bend range for a full
  bend (default 48 semitones, as most MPE controllers send; set it to what yours sends). The pipe
  keeps sounding and is shifted, so a long slide sounds like the pipe being pitched, not like
  changing pipes.
- *Pressure* and *slide* (CC 74) are modulation sources per note: route them on the Modulation page
  (e.g. *Druck* → *Pfeife: Lautstärke* or → *Pfeife: Helligkeit*, *Gleiten Y* → *Pfeife: Richtung*).
- *Gleiten X (Linn / MPE)* is the sideways glide as a source per note, −1 … +1: how far the finger has
  moved left or right since the note struck, 5 cells (or 5 semitones of bend) for the full range. A
  LinnStrument on the Hex page gives its own X position (also with *Gleiten* off, and across the cells
  a slide passes); any other MPE controller gives its note channel's bend. So a LinnStrument has both
  glides as sources: X (*Gleiten X*) and Y (*Gleiten Y*).
- *MPE-Glättung* (beside the bend range, 0–200 ms, 20 ms by default): pressure and both glides, as
  modulation sources, glide to each new value over this time, so the 7-bit steps of CC 74 and
  pressure and a restless finger do not step what they modulate. A new note starts from its own
  values, not from where the last note on its channel left them. The pitch follows the bend at once.
  Like the bend range it belongs to the controller and patches do not change it.
- Channel 1 is the whole instrument: its pitch wheel is the *Tonhöhenrad* modulation source.
- With a free tuning (Scala, MTS-ESP) the tuning of channel 1 applies to all channels (MPE uses the
  channels for the notes, not for different tunings).
- *Gleiten über Pfeifen* (next to *MIDI-CC an*, off by default): a bent note no longer only retunes
  its pipe. Once bent, it sounds on the two pipes around its pitch, crossfaded (equal power) by where
  it lies between them, so a long slide passes from pipe to pipe and travels to their places in the
  room (the pipes stand alternately left and right, so it also crosses from side to side). A pipe
  that joins in starts inside its sustained sound, in phase with the pipe already sounding, so
  there is no new attack and no cancellation; within the first semitone of bend the note still
  leans on its own pipe. Off: as before.
- MPE, its bend range and *Gleiten über Pfeifen* belong to your controller, not to the sound: patches do not change them.
- A Lumatone or LinnStrument does not need MPE to play a tuning: the *Hex-Tastatur* page (Klang →
  Stimmung) sets its keys to the notes of a hexagonal layout of the tuning and colours them.

With *MIDI-CC an* (Klang page):

| CC | function |
|----|----------|
| 20–26 | stops on/off (Praestant, Gedackt, Octave 4′, Octave 2′, Sesquialtera, Mixtur, Trompete) |
| 19 | Praestant 16′ on/off |
| 27–33 | stop wind (same order) |
| 34 | Praestant 16′ wind |
| 66 | Freeze (sostenuto pedal) |
| 1 | Tremulant depth (mod wheel) |
| 64 | Sustain |

All stops and settings are plugin parameters, so they can be automated or
MIDI-learned in Reaper.

### Your own knobs and faders (MIDI learn)

The knobs, faders and pads of a MIDI keyboard send *control change* messages (CC): a
controller number (0–119) and a value 0–127, on a MIDI channel. A host like Ableton maps
them to plugin parameters itself (MIDI Map mode). Rysum can also do this on its own, and that
works the same way in Ableton, Reaper and the standalone app:

- **Right-click any slider → *MIDI lernen***, then move the knob. The slider shows
  *MIDI: Regler bewegen …* while it waits, and afterwards a small *CC 21* tag next to its value.
  The same menu removes the assignment.
- **Modulation page → Zuordnungen → *MIDI-Regler*** shows the assignments (up to 1024;
  the list grows as you fill it):
  - *lernen*: click it, move a controller (click again to cancel). It shows the CC number and
    channel (*K2*) it learned. Only that channel counts.
  - *Ziel*: any parameter, including switches like stops, Freeze and Tremulant.
    Picking a target in an empty row starts learning right away.
  - Range (the bar with two lozenges): the controller sweeps from the left lozenge (knob down)
    to the right one (knob up). Swap them to reverse the direction. Double-click = full range,
    Shift = 5 % steps. The values are shown at both ends.
  - *Taster*: for buttons and pads. Every press switches between the two ends of the range.
    It is on by default for switches.
  - ×: remove.
  - Top right shows the last controller that came in (number, channel, value). Use it to find
    out what a knob sends.
- A learned CC takes precedence over the fixed mapping above. For example, if you learn CC 1
  onto something else, it no longer moves the tremulant. The expression pedal (CC 11) moves nothing
  until you learn it onto a control. The fixed mapping can be switched off
  completely (*MIDI-CC an*). Learned assignments always work.
- The assignments belong to your setup, not to the sound. They are saved in the project / session
  and in `Documents\Rysum\MIDI-Regler.xml`, and every new instance starts with the last ones
  used. Patches do not change them.
- The parameter moves exactly as if you turned it with the mouse. When Ableton or Reaper record
  automation, the knob movement is recorded too.

### Mapping presets

At the top of the *MIDI-Regler* list you choose a whole set of assignments (‹ › step through them):

| preset | what it expects |
|---|---|
| **Novation Launch Control XL 3** | the link described below: thirteen filled pages, three free |
| Launch Control XL 3 · nur CC | the same device without the link (faders CC 5–12, encoders 13–36, buttons 37–52): faders wind, encoders volume / speed / depth of the motion |
| Korg nanoKONTROL2 | faders CC 0–7 volume, knobs 16–23 wind, S 32–39 stops, M 48–55 switches |
| Akai MIDImix | faders volume, three rows of knobs wind / speed / depth, Mute stops, Rec switches |
| 8 Drehregler (CC 70–77) | small keyboards: volume, wind, tremulant rate and depth, reverb, detune, Doppler, Verfall |
| Leer | nothing |

- ***Speichern*** keeps the list as it is now, with the MIDI buttons for buttons on screen, under a name of
  yours (`Documents\Rysum\MIDI-Presets\*.xml`). Your presets are in the same menu under *Eigene*, where the
  chosen one can also be moved to the recycle bin. A `*` after the name: changed since it was loaded.
- Choosing a preset replaces the whole list. If what was there is in no preset, it is kept as
  *Vorige Zuordnung* first (only the last one).
- The presets for the Korg and the Akai follow the devices' factory settings. They have not been tried
  with the devices.

### Novation Launch Control XL 3

Choose the preset *Novation Launch Control XL 3*, or press *Launch Control XL 3* at the top right of the
list to switch only the link on. Rysum then talks to the device directly. Nothing has to be set up
in Novation's Components, and the device's own Custom Modes are not changed.

**To print:** [docs/launch-control/Rysum-Launch-Control-XL3.pdf](../docs/launch-control/Rysum-Launch-Control-XL3.pdf) shows every control of
every page, how they behave, and an empty sheet for your own (A4 landscape; made by `scripts/make_launch_guide.py` from the program's own table).

Each column is a stop, from the left: Praestant 16′, Praestant 8′, Gedackt, Octave 4′, Octave 2′,
Sesquialtera, Mixtur, Trompete.

On every page but 8 and 9 the big faders are the **wind** of the stops, and on every page but 8 the first row of buttons pulls the stops.

| page | encoders, rows 1 / 2 / 3 | second row of buttons |
|---|---|---|
| 1 *Orgel* | volume / amount of grain cloud / speed of the motion | Freeze, tremulant, wind, Saal, motion in tempo, Vox humana, bells, Lucier |
| 2 *Wind* | breath (*Hauch*) / wind leak / tremulant of the stop | **held:** the stop gets full wind |
| 3 *Körner* | cloud: amount / width / grain size | cloud on / off |
| 4 *Körner fein* | cloud: density / scatter in time / random pitch | grains level with the ear |
| 5 *Pfeifen* | speech / level of the overtones / repeated speech | only the attack |
| 6 *Bewegung* | figure / speed / depth | **held:** the stop stands still |
| 7 *Ort* | distance / height / size of the source | **held:** the stop is close by |
| 8 *Ein Register* | everything of one stop, see below | stop on, full wind (held), cloud, level grains, only the attack, stand still (held), close by (held), repeat |
| 9 *Makros* | wind / volume / master, motor, tempo, pitch, IR direct sound, tail, size, damping | **held:** the macro thrown to its end |
| 10 *Klang und Raum* | reverb and room / volume, wind, tremulant, detune, pitch, Doppler, Verwischen / Verfall, erosion, weathering, bellows, pure tuning, exposure, double exposure, ice | the effect above on / off |
| 11 *Glitch* | glitches of the pipes / of the room / of the picture | **held:** the picture's glitch at full |
| 12 *3D-Saal* | light and weather / relief, trails, pipe light, shine, wear / choreography, ripples, focus, walls | shockwave, choreography, whirlwind, call back, magnet (held), *Fotoreal*, *Klangfeld*, light |
| 13 *Verlauf* | the clock / the chosen point / the chosen lane, see below | tools for points, markers, A–B, undo |
| 14–16 | free | |

- **Page ▲ ▼** goes through the pages. **Shift + a button** jumps straight to one: the first row is pages 1–8, the
  second 9–16. While Shift is held the buttons light up as the pages, the present one bright.
- **Page 8, one stop in depth.** Choose the stop with the first row of buttons or **Track ◄ ►**; the screen shows its name. Faders: wind, volume,
  cloud amount, width, grain size, density, distance, source size. Row 1: the rest of the cloud (scatter, random density and size,
  pitch, random pitch, attack, decay, distribution). Row 2: the pipe (speech, sharpness, only the attack, repeat, cut-off, overtones from / level / attack).
  Row 3: motion figure, speed, depth, ellipse, then height, breath, leak, tremulant.
- **Page 9, macros.** One fader takes many things along:

  | fader | moves |
  |---|---|
  | *Sturm* | tremulant (switched on from the middle) with its depth and speed, wind leaks, bellows, breath of every stop |
  | *Nebel* | reverb, scattering, air, fog in the 3D view, size of every source |
  | *Zerstäuben* | every stop into its grain cloud: amount, width, scatter up, grain size down |
  | *Ferne* | distance of every stop, *Entfernung*, *Tiefe betonen* |
  | *Wirbel* | depth and speed of every motion, Doppler; stops that stand still start to turn from the middle on |
  | *Verfall* | Verfall, dropouts, room erosion, the walls and wear in the 3D view |
  | *Glas* | ice, detune, overtones of every stop, shine |
  | *Traum* | double exposure, exposure, echoes, Verwischen, light trails |

  Nothing jumps: each parameter goes on from where it is, and all of them reach the end together. Pulled right down, a
  macro's parameters are at its lower ends, not where they were before (undo brings that back).
- **Play and Record** belong to the page *Aufnahme*: Record starts a new recording and ends it, Shift+Record plays along to the chosen one,
  Play plays it and stops, Shift+Play goes to its start. Record blinks while it waits or counts in.
- **On page 13** they work the Verlauf instead: Play starts and stops its own clock, Shift+Play goes to the start
  (or to A while *A–B* is on), Record switches *Aufnahme* on and off, Shift+Record changes between touch and *Latch*. Record blinks while it waits for Play.
  With the host's clock, start in the host.
- **Your own.** Every page can be changed: *lernen* in the list, then move the control on the page you want. The list calls the controls
  `LC2 Regler 3.1` (page 2, row 3, first encoder). Two or more entries on the same control make a macro. With *Taster* off and both ends
  of the range at the same place, a button holds that value while it is down and then gives back what was. What you learn on page 8 for a
  parameter of a stop always goes to the chosen stop.
- A preset loaded before this version keeps its old pages; choose *Novation Launch Control XL 3* once more to get these.
  Page 13 comes by itself if it was empty and the preset is the built-in one; to have it in a preset of your own, choose the built-in one and save it anew.
- **The screen** shows the stop or group, the parameter and its value in Rysum's own units.
- **Encoders** always go on from where the parameter is, also after a patch or a move of the mouse.
  **Shift** makes them ten times finer.
- **Faders** have no motors. After a patch a fader does nothing until it reaches the parameter's value;
  the screen shows that value and an arrow (`^` up, `v` down) until then.
- **Lights**: the encoders glow as far as the parameter is up, the buttons are bright when they are on.
- The buttons of the 3D view need Rysum's window open. Magnet needs the 3D view itself.
- The device's second port (*MIDIIN2 / MIDIOUT2*, in Novation's words the DAW port) should belong to one
  program only. Switch the Launch Control off as a control surface in Ableton, close Components, and switch the
  link on in one Rysum only. Where Windows gives a port to one program at a time, the line under the button says
  that it is in use, and Rysum tries again every three seconds. Newer Windows 11 lets several programs open it:
  then there is no warning, and they write over each other's screen and lights. It may also be ticked as a MIDI input of the standalone app: while the link is on, the faders and encoders count once only.
- When the link is switched off or Rysum closes, the device goes back to its own mode.

#### Page 13: the Verlauf

Left hand on the faders, right hand on the buttons. The same lane and point are chosen here and on screen.

| | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|---|
| encoders 1: **clock** | position | zoom | A | B | tempo | grid | | |
| encoders 2: **point** | which one | time | value | bend | shape | rate | depth | |
| encoders 3: **lane** | length | stretch | offset | loop | | | | |
| faders | lane 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
| buttons 1 | lane 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
| buttons 2 | point ◄ | point ► | set a point | delete it | marker ◄ | marker ► | A–B | undo |

- **To record**: Record, Play, then move the faders. A fader first has to reach its lane's value (`^` / `v` on the screen), so nothing
  jumps. It writes while a finger is on it, afterwards the curve counts again; with *Latch* it writes until Stop.
  The encoders and faders of all other pages are recorded in the same way. A macro writes only into lanes that are there already.
- **Buttons 1** choose a lane (blue). The button *Mute/Select* turns them into mute (green = on), *Solo/Arm* into arm (red = may be written)
  and, pressed again, solo (yellow).
- **Track ◄ ►** goes to the next lane; from the ninth on, faders and buttons show the next eight.
- *Set a point* puts one at the clock, with the value the lane has there (or the one your finger holds).
- **Shift** makes the times and values fine.
- What you learn on this page yourself comes before all this.

Play, Record, the two buttons beside the rows and the touch of the faders follow Novation's programmer's guide. They have only been
tried with a pretended device. A fader that does not report touch is let go of 0.4 s after its last movement.

The tests: `RYSUM_ONLY_VERLAUF=1` on RysumUiSnapshot for this page and the Verlauf's recording, `RYSUM_ONLY_MIDI=1` for the rest (with a pretended device; with `RYSUM_LAUNCH_REAL=1` it also
opens the one plugged in). `RYSUM_ONLY_MOTOR=1` tests the motor's knob on RysumRenderTest (sound) and
RysumUiSnapshot (saved sounds, all outputs). The tests keep their assignments in a folder of their own (`RYSUM_MIDI_DIR`), the patches too if `RYSUM_PATCH_DIR` names one.

### MIDI buttons for any button

Every button of the interface can be put on a MIDI button: a pad, a controller button or a key.

- **Ctrl+M**, or *Modulation → Zuordnungen → MIDI-Regler → Knöpfe der Oberfläche zuordnen …*,
  lays a veil over the interface in which every button is framed. **Click a button, then press
  the MIDI button.** The button gets a red tag with what it listens to (`CC 30 · K1`,
  `Note C2 · K10`).
- **Right-click** removes the assignment. **Ctrl+click** operates the button as usual (to get to
  another page). **Esc** ends it. While assigning, MIDI buttons operate nothing.
- A MIDI button may send a controller (pressed = 64 or more) or a **note**. A note that is
  assigned no longer plays a pipe. Pick pads or keys outside the range you play.
- Switches that are parameters (the stops, *Saal an*, the on/off buttons of the effects …) get an
  ordinary entry in the *MIDI-Regler* list: each press flips them, and they work while the
  window is closed.
- All other buttons (pages, patches, *Zufall*, *Vollbild*, the buttons of the 3D view …) are
  clicked by the window, so **the plugin window has to be open** for them. The buttons that act
  while held in the 3D view follow the MIDI button: down = held, up = let go.
- Saved like the other assignments: in the project and in `Documents\Rysum\MIDI-Regler.xml`.
  A button is remembered by its place in the interface, so an assignment may need to be made
  again after an update that rearranges a page.

### A dataset for a neural network

`scripts\make_dataset.ps1` samples the plugin into a dataset for training a neural synthesis
network: the plugin plays by itself and every clip is written with its notes and settings.

```powershell
cd D:\RYSUM_plugin\rysum_plugin
.\scripts\make_dataset.ps1
```

That makes ten hours (3600 clips of 10 s, stereo, 48 kHz, 16-bit WAV, about 7 GB, roughly twenty
minutes) in `rysum-dataset` next to the repository:

| file | what |
|---|---|
| `audio\000000.wav` … | the clips |
| `midi\000000.mid` … | the notes of each clip |
| `metadata.jsonl` | one line per clip: file, `train` / `valid`, kind, stops, notes (on / off in seconds, MIDI note, velocity), levels, and the parameters that differ from the opened plugin |
| `dataset.json` | the format, and the table of all parameters with defaults and ranges |

- **What is played:** 40 % single pipes (one stop, one held note), 40 % registrations of one to
  five stops playing a phrase (lines, chords, a line over a held chord, free notes), 20 % factory
  patches playing a phrase. `-Mix "100,0,0"` changes the shares.
- **Options:** `-Hours`, `-Clip` (seconds, at least 4), `-Rate`, `-Mono`, `-Bits 24`, `-Flac`,
  `-Seed`, `-Dry` (no room in any clip), `-Valid` (per cent validation clips), `-Out`.
- Stopped with Ctrl+C and started again with the same options, it carries on where it was. The
  same seed gives the same notes and settings; the sound has the organ's own chance in it, so
  two runs are not identical sample for sample.
- Clips that would clip are turned down (`gain_db` says by how much); a silent draw is repeated.
- The 3D view's illusions are not part of it.

### Kanalregister: every MIDI channel its own stops

A patch can give each MIDI channel its own stops. Notes on that channel then sound only those of
the pulled stops, and a channel without an entry plays all of them, as an organ does. This is how
a piece's voices are orchestrated on Rysum's single manual: melody on the Trompete, accompaniment
on Gedackt and Octave 4′, bass on the Praestant 16′. Two channels on the same key each sound their
own stops, and each lets go of its own. A stop pulled while a key is held joins only the channels it
belongs to. It works in free tuning too.

The registration is saved with the patch and the project (`KANALREGISTER`, e.g.
`ch1="trompete" ch3="praestant16 praestant"`). For now it is set by the film tool's Besetzung file
(below); the plugin's pages have no control for it yet.

### Films for Reels, TikTok, Shorts and YouTube

`scripts\make-video.ps1` makes short films of the plugin: a MIDI file played through the whole
plugin while a camera moves through the 3D Saal. Each film is rendered **offline, frame by frame**,
not captured from the screen. Every frame lasts exactly 48000 / fps samples, so sound and picture
cannot drift apart. Two takes with the same settings draw the same pictures pixel for pixel and play
the same sound sample for sample. Only the H.264 encoder may round differently from one run to the
next, by about one step of brightness, which cannot be seen. `RYSUM_VIDEO_HASH=1` prints a hash of
every frame as drawn, before the encoder, for checking this. The camera is the listener: in binaural
output the sound turns with the view. The plugin's latency (0 in binaural output) is taken off the
front of the sound.

```powershell
cmake --build plugin/build-dev2 --config Release --target RysumVideo     # once
py scripts\video\make_example_midi.py D:\RYSUM_plugin\video-renders\midi\rysum_beispiel.mid
.\scripts\make-video.ps1 -Midi D:\RYSUM_plugin\video-renders\midi\rysum_beispiel.mid `
                         -Besetzung scripts\video\beispiel.besetzung.json -Camera orbit
```

That writes one `.mp4` (H.264 at up to 16 Mbit/s plus AAC 256 kbit/s, 30 fps) per format into
`video-renders` beside the repository: **vertical** 1080×1920 (Reels, TikTok, Shorts), **square**
1080×1080 and **landscape** 1920×1080. It then prints what ffprobe sees in each file. A 28 s film in
all three formats takes about four minutes. ffmpeg and ffprobe must be on the PATH
(`winget install Gyan.FFmpeg`).

- **Camera** (`-Camera`): `orbit` circles the pipes from one side of their front to the other, slowly
  rising and sinking. `front` stands still in front of them. `nave` walks up the middle towards them.
  `dolly` rides slowly from the middle of the room to the pipes. `rise` goes up from the floor to
  above them. `still` keeps the place and view the patch has. The moves are built from the Saal's
  size and where the pipes stand, so they fit every room and arrangement. In a room model (the
  built-in rooms), the walk starts and the orbit circles only where the pipes are in sight, never
  inside a wall or behind a pillar.
- **What is seen** (`-View`): `saal` shows the 3D view alone. `page:klang` shows a page of the plugin
  (`spieltisch raum saal klang effekte mod orgel lautsprecher verlauf hoerschule hex`).
  `split:raum` puts both in one picture: the page under the Saal when the frame is tall, inset in a
  corner when it is wide.
- **Room and patch:** `-Room Kathedrale` loads one of the built-in rooms, as the 3D view's menu does.
  `-Patch 198` loads the first patch whose name starts with (or contains) the text.
- **Length:** by default the piece plus a 4 s tail (`-Tail`), at most 90 s. `-Seconds 30 -Start 12`
  cuts a part out; a cut fades out over 1.5 s. `-Tempo 0.9` plays slower.
- **Sound:** `-Output binaural` (default) or `stereo`. `-Ears fixed` keeps the listener at its place
  while the camera moves. The loudest moment is set to −1 dBFS.
- `-Caption "text"` writes a line of text in the Rysum style (see below) above where the apps put their
  own buttons; `-Subtitles file.srt` writes timed ones (SubRip, times from the film's start).
  `-Grain 0` turns off the paper grain over the picture, `-Fade 0,0` the fades at the start and end
  (for clips that are cut into an edit later). `-List` shows a MIDI file's tracks (number, name,
  notes, range, channels) and renders nothing.

**The Besetzung** says which MIDI track plays which stops. It is a small JSON file
(`scripts\video\beispiel.besetzung.json`):

```json
{
  "room": "Kapelle",
  "voices": [
    { "track": "Melodie",    "stops": ["trompete"] },
    { "track": "Begleitung", "stops": ["gedackt", "oktave4"] },
    { "track": 3,            "stops": ["praestant16", "praestant"], "transpose": 0 }
  ]
}
```

A track is named by its number (as `-List` shows it) or by part of its name; `"track": [2, 3]` gives
one voice several tracks. Each voice gets its own MIDI channel and its stops through the
*Kanalregister*. The stops of all voices are pulled and the others pushed in. Optional fields:
`patch`, `tempo`, `transpose` and `velocity` (1–127, the same for every note) per voice.
`-SavePatch <name>` also saves the patch as the film plays it, stops and Kanalregister
included, so a host can play the same piece in the plugin from MIDI tracks on the same channels.
`"fold": false` drops the notes the organ has no key for instead of moving them by octaves into its
compass. `"raw": true` on a voice plays its notes as written, for the room keyboard: the voice's
channel is its place in the list, so the second voice of `195 Tanzende Pfeifen` (channel 2) plays
the dance figures on C1–B1. The tool reports per voice how many notes were moved or dropped. Without a Besetzung, all
tracks play on channel 1 with the patch's stops.

**Pieces:** `scripts\video\stuecke.md` lists organ works whose MIDI editions on the Mutopia Project
are public domain or CC BY-SA, each with its licence as stated on its page. A CC BY-SA edition must
be credited in the film, and what is built on it must be shared under the same licence. The public
domain editions have no such conditions. Downloaded MIDI files belong in a folder outside the repository and are
never committed. The example piece is an own chorale written by `make_example_midi.py`, so it needs
no download.

`plugin\tools\video\RysumVideo.cpp` does the work: `RysumVideo --samples … --out … [--midi …]
[--besetzung …] [--camera …] [--formats vertical,square,landscape] …` (all options are listed at the
top of the file). It writes `<name>_<format>.video.mp4` (picture only, piped straight into ffmpeg)
and `<name>.wav`, and the script puts the two together.

### Films from a score

`RysumVideo --score film.json --midi piece.mid --samples … --out …` makes a film whose camera, light and
controls are written down over time, like another voice beside the music. The file holds the Besetzung's
fields (`room`, `voices` …) and:

- `shots`: each lasts until the next one begins. Its `keys` are places the camera passes at given seconds
  (`eye`, `at`, `fov`, `focus`), joined to one smooth curve: at rest at both ends (`"ease": "smooth"`), in
  passing (`glide`) or straight (`linear`). Places are metres in the Saal, or seen from the pipes
  (`"space": "stage"`), or a pipe (`{"pipe": [1, 12]}`): the camera then goes with it as it flies.
- `look` of a shot: `photo` (*Fotoreal*, drawn by the graphics card in a context without a window), `field`
  (the *Klangfeld*, with as many more points as the picture is larger) or `print`.
- `set` and `auto`: any parameter by its id, fixed or over time (`"lookHour": [[0, 5.7], [90, 8.4]]`).
  `picture` in `auto` dims the finished picture. `exposure` fixes the photograph's exposure: left alone it adapts
  like an eye, and a room whose lamps go out one after another stays equally bright. `glow` is how bright a sounding
  pipe itself is, `air` how thick the air is (a long room is pale otherwise).
- `events`: another room under the held notes, the light off (`dark`), pipes that fly to places and stay
  (`arrange`, for a stop with the motion *Schweben*), a knock, a shockwave, *home*.
  Pipes fly straight and bump into walls. In a room whose columns stand where the organ is, gather them in another
  room during the `preroll` and change the room then (`scripts\video\filme\06_hinter_dem_ruecken.py`).
- `titles`: a line in the plugin's Fell type. `fade`, `soundFade`, `preroll` (played before the film begins).

A film from a recording needs no score: `RysumVideo --film job.json` is what the button *Film …* on the page *Aufnahme*
starts. `source/RecordFilm.h` describes the job, `tools/video/AutoFilm.h` composes the camera, `tools/video/Mp4Writer.h`
writes the MP4 without ffmpeg (`--stills 5,30` with a job draws single moments).

Everything is described at the top of `tools/video/FilmScore.h`. `--stills 5,30` draws single moments,
`--sound-only` and `--part 0-40` render a long film in pieces (what lies before a part is played, not drawn),
`--size`, `--over` and `--field-width` set how fine the picture is. `RysumVideo --test-score <folder>` checks how a score is read and the camera's curve. `RysumVideo --params look --samples …` lists the
parameters whose id or name contains a text, with their ranges.

`py scripts\video\make_film.py 01` makes a finished film of the series *Filme für eine Orgel*
(`videos\scripts\README.md`): a small Python script per film composes the notes and the score together. The sound gets
one gain for the whole film (−18 LUFS, never above −1.2 dBTP), no compressor. A contact sheet, a spectrogram and the
measured levels come with it.

With `RYSUM_DATA_DIR=<folder>` the plugin and the film tool use that folder instead of `Documents\Rysum`
(patches, models, settings), so renders and tests leave your own files alone.

### Takes: films of what you played

A film can also show a performance: you walk through the 3D Saal, look around, grab, carry and
throw pipes, knock them with the shockwave, play MIDI, turn knobs, and Rysum records **what you did**,
not the screen. Press **F9** in the 3D view to start a take; a red *REC* with the time shows in the
top left corner, and F9 again ends it. The take goes to `<video folder>\video-renders\takes\take_<date>.rysumtake`
(see *The video folder* below).
Then:

```powershell
.\scripts\make-video.ps1 -Take "D:\RYSUM_plugin\video-renders\takes\take_2026-12-08_20-15-00.rysumtake"
.\scripts\make-video.ps1 -Take <file> -Camera follow -Subtitles wurf.srt     # from behind you, with captions
```

The take is replayed at full quality and a steady 60 fps, in all three formats, with the engine's own
sound. `-Camera performed` (the default) shows what you saw. `-Camera follow` films you from behind
and a little above, with your figure in the picture. Every other camera (`front`, `orbit`, …) shows
your figure from there. `-Room <another>` plays the take in another room. The throws are then
simulated anew between its walls, so they land elsewhere.

**Why the throws come out the same.** The pipes in the room modes are bodies with a fixed time step,
and every random generator in them is seeded, so given the same inputs on the same blocks they fly
the same way. A take therefore records, block by block, everything the engine is given:
- the parameters that changed;
- the MIDI as it reached the engine (the screen keyboard and pads included);
- your walk, look and hands (where the hand holds a pipe, the magnet, frozen or slow motion, pinned
  pipes);
- the acts of your hands (throw, knock, clap, arrange, whirl) at the block that took them.

It also records the length of every block and the sample rate. At the start it saves the state of
the plugin and the whole world of the bodies, with their places, speeds and dice, so a replay starts
where you were, thrown pipes lying around included. Every half second it stores a fingerprint of all
bodies. The replay checks each one and reports `take: 12 keyframes compared, all as recorded`; when
one differs, the film still renders and the report says from where. To make this exact, the engine
now reads the player's inputs once at the start of each block and takes the hands' acts only there.
They used to be read at any 64-sample slice, wherever the screen's timer happened to write them.

Things a take does not record: settings that are not parameters, changed while recording (a new room
model, the stops' places in the layout editor, the Kanalregister). Set those up before pressing F9. Notes
that already sound when you press F9 are not in the take either. A take belongs to the version of
Rysum that recorded it: its header gives the layout's sizes, and another version refuses it instead
of replaying it wrongly.

`RysumVideo --take <file> --info` prints the take's header as JSON: length, sample rate, notes, and
the acts with their times (`{"t": 2.502, "act": "throw", "stop": 0, "key": 5}`), so an edit plan can
cut to the throw. `RysumVideo --take <file> --notes attacks.csv` writes the note attacks the take
played (`seconds,note,velocity,channel`, seconds from the take's start), for effects that follow
them. `RysumVideo --test-take <folder> --samples <folder> [--room Kathedrale]` checks it
all without a screen. It records a synthetic take at 44.1 kHz in blocks of ten different sizes, with
pipes already flying before the take, a grab, a carry, a throw, a pinned pipe, a shockwave, an
arrangement, the magnet, a parameter change and a note. It then replays the take in a fresh plugin
the way RysumVideo does, and every keyframe must agree bit for bit. A copy with the throw moved one
block later must not agree.

### The video folder

Everything a film needs goes into one folder you choose per computer, so nothing large lands on `C:`:
takes (F9), 360° recordings, the renders, the copy of RysumVideo the scripts run, and their working
files. The button **Videoordner** at the top of the 3D view picks it. It is stored for this computer
only, in `%APPDATA%\Rysum\video-root.txt`, not in patches or projects. Inside it:

| Folder | What |
| --- | --- |
| `video-renders` | renders of `make-video.ps1` and `assemble-video.ps1` |
| `video-renders\takes` | takes recorded with F9 |
| `video-renders\360` | 360° recordings (unless you chose another place for them) |
| `video-renders\bin` | the copy of RysumVideo the scripts run |
| `video-renders\tmp` | working files: the scripts point `TEMP` and `TMP` here, for ffmpeg and Python too |

Without a choice it is `Documents\Rysum`. The environment variable `RYSUM_VIDEO_ROOT` goes before the
choice, and both scripts take `-VideoRoot <folder>`, which goes before both. Takes recorded by older
versions in `Documents\Rysum\Takes` are still found by `assemble-video.ps1`.

### Glitch: the picture broken on purpose

The button **Glitch** at the bottom of the 3D view opens seven effects that break its picture, in the
Klangfeld too. Each is a control like any other: modulation (right-click), MIDI learn, the Verlauf.

| Control | What it does |
| --- | --- |
| Datamosh | blocks keep the last picture and drag it along the camera's motion, as when a video loses its key frame; other blocks on every note attack |
| Pixel sortieren | in each column, runs of pixels between two brightnesses ordered dark to bright, tinted red |
| Farbversatz | red and blue slide apart |
| Blöcke | the picture in blocks of few colours, some a block off |
| Risse | bands of rows torn sideways |
| Zeilen | every fourth row darker |
| Stottern | the picture stands for a few frames (on attacks and by chance); tears and colour split go on |
| Auf Anschläge | 0: as strong as set. More: only on each note attack, as strong as its velocity, dying away over *Abklingen* |
| Bild gegen Klang | the picture's camera turned by −180…180° against the sound field (the ears stay): the ventriloquist |
| Bild unscharf | the whole picture blurred (the depth-of-field pass, up to 2.5× wider), whatever the focus |

Sizes are shares of the picture, and every chance is a hash of the frame number, never the clock. A
film therefore shows exactly what the view showed, and two renders of the same film are identical.
The graphics card draws the effects as a shader; without it the processor draws the same formulas
(on all cores; about 90 ms for a 1080 × 1920 frame with everything on). In the headset they are
milder: no stuttering, no datamosh, the rest at half strength.

For a film without a take, `RysumVideo --set glitchSort=0.5,glitchAttack=1` (any parameter by its
id, in its own units) turns them on. A take carries the controls as you moved them. Datamosh and
blocks done with a real codec stay in `assemble-video.ps1`; the effects here are the live versions.
The test: `RYSUM_ONLY_WALK=1 RYSUM_WALK_GLITCH=1` on RysumUiSnapshot.

*Bild gegen Klang* and *Bild unscharf* are the ventriloquist (Alais & Burr 2004): a sharp picture
pulls a blurred sound image to itself, a blurred picture lets it go. Turn the Saal 20–30° against a
degraded Ambisonic field (low order, *Verfall · Raum*) and the sound follows the picture; blur the
picture and it slides back to where it is. They act on the window and the projection, not in the
headset.

### The Rysum style for films

Captions, subtitles, title cards, lower thirds and transitions look like the plugin. They use its
palette (black and white, one rubric red), Rysum Fell (roman for text, italic for second lines),
Unifraktur for titles, the thick-thin double rule with the red lozenge, the red initial of its
section heads, and the grain of its panels and of this paper's pages. The definition is
`scripts\video\rysum-style.json`: colours, fonts (with their files), the grain, the timings, and per
format the text sizes and the **safe margins**. The vertical format keeps 250 px free at the top,
480 px at the bottom and 160 px on the right, where Reels and TikTok put their buttons and text.
RysumVideo has the same values built in; `--style <file>` reads a changed copy. Everything is drawn
by RysumVideo with JUCE, not by ffmpeg's drawtext:

- in a film: `--caption`, `--subtitles`, the grain (`--grain`), and fades through the background
  colour (`--fade`);
- for an edit: `RysumVideo --overlay spec.json --out <folder> --formats vertical,square,landscape`
  renders the style's elements alone, on a transparent picture
  (`<name>_<format>.overlay.mov`, PNG frames with alpha, about 9 MB per second while a title card
  is up), timed by a small JSON file (`scripts\video\beispiel.overlay.json`):
  `title` (title, subtitle, credit), `lower` (title, subtitle), `caption` (text), `dip` (a
  transition through the background colour at `at`), `srt` (a subtitle file), `grain`. ffmpeg lays
  it over the cut film: `[film][overlay]overlay=format=auto`. `--png 2.5` writes the frame at 2.5 s
  as a PNG instead, to check a look.

### Finished films with a voiceover

`videos\scripts\` holds ideas and shot-by-shot scripts for short films about Rysum. Each has an edit
plan in `scripts\video\plans\` (JSON): the clips to render, the shots in order with their in and out
points and transitions, the captions, and the voiceover slots. `scripts\video\assemble-video.ps1`
makes the finished film from it:

```powershell
.\scripts\video\assemble-video.ps1 -Plan 03 -Lang de -Sheet   # the lines to record, and which are missing
.\scripts\video\assemble-video.ps1 -Plan 03 -Lang de          # the film, one .mp4 per format
```

It renders each clip with RysumVideo and keeps it in a cache, so a changed plan only renders what
changed. It cuts or dissolves the shots and lays the takes from
`video-renders\social\voiceover\<plan>\de_01.wav …` into their slots. Under every slot it lowers the
organ, burns in the captions, sets the loudness to −14 LUFS and writes an `.srt` of the voice lines.
If a take is missing, the film is a draft (`…_draft.mp4`) with the voice lines as subtitles.
`-Placeholder` uses test pictures instead of the renderer.

All text on screen is in the Rysum look: the plugin's fonts (Rysum Fell, UnifrakturMaguntia), the
`col::` palette with rubric initials, lower thirds with a red rule, and title cards on the Rysum black
with a fine grain (`scripts\video\rysum-style.json`). A plan's `effects` break the picture on purpose:
datamosh, pixel sort, macroblock crush, stutter, RGB split, tears, scanlines, trails and flashes. Each
is set in a window of the film or pulsed on every note attack (`"sync": "notes"`), with a fixed seed so
the film repeats exactly (`scripts\video\glitch.py`, Python standard library; `-NoEffects` for a clean
version). A shot can be **performed**: a take you play once in the standalone (walking, looking around,
throwing pipes), replayed by the renderer. Until it is recorded, the shot's camera preset stands in.
For fast edits, a *multicam* shot cuts one stretch of music between clips of the same MIDI (other cameras
or rooms) on its note attacks or at a fixed interval, with punch-in zooms. One clip gives jump cuts. Shots
can also run at another speed, and `whip` is a quick slide transition.

## 5. Files

```
plugin/
  CMakeLists.txt        build description
  Source/               C++ code
    OrganEngine.*       voices, loops, releases, noise layer, encoder, degradation
    SampleLibrary.*     reads rysum_samples.json + WAVs, replaces unusable pipes
    Spatial.h           AmbiX encoder (ACN/SN3D), stereo panning, layouts, motion
    Degrade.h           "Verfall"
    SpatialDegrade.h    "Verfall · Raum" (spatial erosion) and the grain cloud parameters
    PluginProcessor.*   parameters, state, sample loading
    Convolver.*         impulse-response reverb (stereo / AmbiX)
    PartConv.h          partitioned convolution with its work spread over time (used by all convolutions)
    FastFFT.h           PFFFT wrapper (real FFT, spectra products), aligned buffers
    Kernels.*           innermost loops, plain + AVX2/FMA (chosen at start-up)
    Binaural.*          HRTF sets (built-in FABIAN, SOFA via libmysofa), MagLS design, binaural decoder
    SofaGunzip.cpp      zlib inflate for libmysofa (JUCE's zlib)
    Modulation.h        LFOs, envelopes, routing definitions
    RoomSim.h           simulated room: image sources, Eyring, ray tracer
    RoomTail.*          late reverb of the simulated room: synthesised responses, partitioned convolution
    Scala.h             Scala files (.scl scales, .kbm keyboard mappings)
    Hexboard.h          Hex-Tastatur: layout maths, Lumatone SysEx, LinnStrument CCs (pure functions)
    LaunchLink.*        Launch Control XL 3: its DAW port, pages, encoders, faders, lights and screen
    Recorder.*          Aufnahme: recording notes and sound, playing back, editing, the files of a recording
    RecordExport.*      Aufnahme: WAV, MP3 (Media Foundation), MIDI files, the second organ that plays again
    RecorderView.*      the page Aufnahme
    ProcessorMidi.cpp   the presets of the MIDI assignments, learning from the Launch Control
    HexLink.*           Hex-Tastatur: the controller's MIDI port, the paced / acknowledged sending
    ProcessorHex.cpp    Hex-Tastatur: the tuning per MIDI note, LinnStrument cells -> notes, state
    HexTunings.h        Hexatone's tuning library (Resources/hexatone_tunings.json, tools/hexatone/)
    WindChaos.h         wind model "instabil": resonances, intermittent speech, hiss of starving pipes
    PluginEditor.*, ConsoleView.*, SpaceView.*, SaalView.*, KlangView.*, EffectsView.*, ModView.*,
    MidiMapView.*, HexView.*, Theme.h   interface
  Resources/            photos, fonts (OFL), grain texture, fabian_hrir.bin (FABIAN HRIRs)
  ThirdParty/libmysofa/ SOFA reader (BSD-3, see its LICENSE and README_RYSUM.txt)
  ThirdParty/MTS-ESP/   MTS-ESP client by ODDSound (0BSD, see its LICENSE and README_RYSUM.txt)
  ThirdParty/pffft/     PFFFT by Julien Pommier (FFTPACK licence, BSD-like, see its LICENSE and README_RYSUM.txt)
  tools/make_fabian.py  rebuilds Resources/fabian_hrir.bin from the FABIAN SOFA file
  Tests/                offline render test + UI snapshot tool (optional)
```

Optional tests (not needed for normal use):
`cmake -B build -DRYSUM_BUILD_TESTS=ON` builds `RysumRenderTest` (renders MIDI scenes
to WAV and checks the encoder maths) and `RysumUiSnapshot`.

CPU benchmark (optional): `cmake -B build-bench -G "Visual Studio 17 2022" -A x64 -DRYSUM_BUILD_BENCH=ON`,
then `cmake --build build-bench --config Release --target RysumBench`, and run
`build-bench\RysumBench_artefacts\Release\RysumBench.exe D:\RYSUM_plugin\rysum_plugin\rysum-samples 128 8`
(samples folder, block size, seconds per scenario, optionally a filter such as `saal`). It plays all
eight stops with a ten-note chord and moving pipes through the whole plugin in several set-ups
(stereo, AmbiX 3 / 5 with an impulse response, binaural, Saal) and prints for each the average load
and the worst blocks in % of one core's real-time budget. The worst blocks are what cause dropouts.
A second line says where the time went (before the pipes, the pipes, the reflections with their
geometry, the late reverb, what follows the engine). `walk3d` are two scenes of the 3D view with
everything on; `RYSUM_AUDIO_THREADS=1` (an environment variable) measures without the helper
threads, and `RYSUM_BENCH_WAV=<folder>` writes what was measured as WAV files for comparing two
builds.

## 6. CPU

**The picture**: the interface draws 60 times a second (the 3D view lowers its resolution by itself when a
frame gets slow). **Ctrl+Shift+P** shows a readout: pictures per second, milliseconds per picture, how
much of the window is redrawn, whether the interface thread falls behind, the renderer (Direct2D or
software) and the pixel scale; once a second it is also written to `Documents/Rysum/paint-stats.txt`.
**Ctrl+Shift+R** switches the renderer (for comparing; Direct2D is the fast one).

**The sound** is in the same readout: *Ton* is the share of its time an audio block takes, with the
worst block since the last line (towards 100 % it crackles), and *Kerne* the processor cores the audio
uses. The next line says where the engine's time goes, in % of real time: before the pipes (their
motion in the Saal, their places), the pipes, the reflections, the late reverb. On the 3D page a last
line gives the picture's cost: milliseconds per picture, how much of it is geometry, drawing the
pixels, and the resolution it has stepped down to.

**Several cores.** The Saal's early reflections - by far the largest part of a full scene - are
rendered in twelve groups of sounds, each into its own bus, and spread over helper threads: by
default half the processor's cores, at most four. With 48 reflected sounds and reflections up to 3rd
order the load of the audio thread falls from 88 % to 45 % of its time and the worst block from 150 %
to 68 % (Ryzen 5 2600X, blocks of 128); the 3D view with everything on from 62 % to 42 %. The sound is
the same, bit for bit, whichever thread did what. *Kerne für den Ton* is a parameter (*automatisch*,
1 ... 4); **Ctrl+Shift+K** steps through it. In a host that already fills every core with other
tracks, 1 can be the better choice. The helpers sleep while there are fewer than eight reflected
sounds.

**Pipes flying in a shaped Saal.** A pipe remembers how far the nearest wall was and only asks the
walls again when it may have come near one; the walls and the listener's place are worked out once
per slice, not for every pipe. The result is the same to the last bit; in a drawn room with all
pipes flying the audio thread's load fell from 36 - 42 % to 29 - 35 %.

**The graphics card draws the 3D view** (OpenGL 3.2, which the built-in graphics of laptops of the
last ten years offer too - measured only on a desktop card so far).
The processor still places the room and the pipes; the card fills the pixels - the patterns of the
surfaces, fog, grain and the grey of the print are the same formulas, as a shader - and draws the
glow of the sounding pipes. The picture is as sharp as the screen at any window size (the
processor's picture steps its resolution down to keep up), and the whole program needs about a
quarter of the processor time: with a full scene 0.7 instead of 2.6 to 3.1 cores on a Ryzen 5 2600X
with a Radeon RX 6700 XT, the sound included.
**G** in the 3D view switches between the card and the processor (remembered for this computer in
`Documents/Rysum/Grafik.xml`); the line of hints at the bottom says who is drawing. If the card or
its driver cannot do it, the processor draws, as before, and while buttons are being assigned to
MIDI (Ctrl+M) too. Should a host misbehave with it: **G**, or `grafikkarte="0"` in that file, or
`RYSUM_GPU=0` (an environment variable) - each gives the processor's picture back.
`RYSUM_GPU_TEST=1` writes frames drawn both ways and their difference (the scene, every kind of
surface, a model, the glitch effects) to `Documents/Rysum/gpu-test`; each `result.txt` also says
whether the glitch shaders built. (On an RX 6700 XT the glitch frame differs from the processor's by
0.36 of 255 on average.)

**Fotoreal** is a renderer of its own (`PhotoGpu`, `PhotoShaders.inl`) in the same OpenGL context. The processor
only hands over the triangles as they stand in the room (the room's part once, until it changes). On the built-in
graphics of a Ryzen 5 5500U a picture of 1280 × 760 at full resolution takes 13 to 20 ms. The test:
`RYSUM_ONLY_WALK=1 RYSUM_WALK_PHOTO=1` on RysumUiSnapshot (or part of a scene's name instead of the 1)
draws rooms and lights in a hidden context, checks and saves them; `RYSUM_PHOTO_SHADERS=<folder>` takes
`scene.glsl`, `film.glsl` ... from there instead of the built-in ones, for working on them without a build.

**For the sound the graphics card is not used**, and it would not help: the work is thousands of
small jobs that must each be done within about a millisecond, and the way to the card and back takes
longer than the job.

What costs the most, roughly in this order: the simulated room (*Saal*, every sounding pipe has its
own early reflections - up to 48 sounds × 24 or 62 mirror images), a long impulse response at a high
Ambisonics order, the number of sounding pipes × output channels (8 stops × 10 notes = 80 pipes, each
into 36 channels at 5th order), binaural / loudspeaker decoding. How the plugin keeps it down:

- **Convolutions without spikes.** All real-time convolutions (impulse response, binaural decoder,
  the Saal tail, Lucier) use PFFFT (SIMD) instead of JUCE's FFT, which on Windows is a plain scalar
  one. The impulse response is partitioned non-uniformly: the early part and the first 75 ms of the
  tail in blocks of 512, the rest in blocks of 2048 and 8192 - about 12× fewer operations for a 3 s
  response. The large blocks spread their work evenly over the time they cover instead of computing
  everything in the one audio block where a partition is complete (before, every 512 / 8192 samples
  a single block had to do the whole convolution - the CPU meter's peaks). Latency unchanged.
- **AVX2.** The innermost loops (`Source/Kernels.*`) exist twice; on CPUs with AVX2 + FMA (Intel
  since 2013, AMD since 2015) the faster version runs, otherwise the plain one - decided at start-up.
- **Early reflections** eight mirror images at a time (their filters side by side, SSE2), and a new sound clears
  only as much of its delay line as its reflections read, not all 256 KB (a full chord wrote 12 MB in one block); the Ambisonics encoder without per-channel
  trigonometry; the mixing of every pipe into the output channels in one pass per four channels.

If it is still too much: the reflection order of the Saal (1st order = 6 instead of 24 / 62 mirror
images per sound), the Ambisonics / binaural order (3rd instead of 5th: 16 instead of 36 channels),
and fewer stops or shorter impulse responses help the most. A larger audio buffer in the host
(256 or 512 instead of 64 / 128) lowers the overhead per block.

Fonts: "Rysum Fell" = IM FELL DW Pica by Igino Marini with a few symbols (arrows, primes, ♯ …)
added from DejaVu Serif and renamed as the OFL requires (built by `tools/make_fell.py`);
UnifrakturMaguntia for the title; IBM Plex (no longer used in the interface). All SIL Open
Font License (see `Resources/OFL_*.txt`).

HRTF: FABIAN head-related transfer function database, Audio Communication Group, TU Berlin –
F. Brinkmann et al., "A High Resolution and Full-Spherical Head-Related Transfer Function
Database for Different Head-Above-Torso Orientations", JAES 65(10), 2017, data DOI
10.14279/depositonce-5718, licence CC BY 4.0 (see `Resources/FABIAN_LICENSE.txt`).
SOFA files are read with libmysofa by Christian Hoene / Symonics (BSD 3-clause).
Microtuning via the MTS-ESP client library by ODDSound Ltd. (0BSD).
FFTs: PFFFT by Julien Pommier, based on FFTPACKv4 by Paul N. Swarztrauber, NCAR (FFTPACK licence,
see `ThirdParty/pffft/LICENSE` - its copyright notice has to go with binary distributions too).
