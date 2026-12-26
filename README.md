# Rysum – organ plugin (VST3 + Standalone)

Sample-based plugin of the Rysum organ (c. 1457, ¼-comma meantone, a′ ≈ 444.5 Hz),
7 stops, short octave C/E – a″ (41 keys), with a key-click/noise layer, per-pipe
placement in stereo or AmbiX up to 7th order, moving pipes and a degradation
("Verfall") section.

![Rysum: the organ page](PaperDoc/rysum_paper/screens/ui_orgel.jpg)

## Download (Windows)

Ready-made builds are on the [Releases page](https://github.com/Inxoy/rysum/releases):

- **Rysum-…-win64.zip** – the plugin (VST3), the standalone app and the organ's samples. Copy
  `rysum-samples.rysum` into `Documents\Rysum\`, the folder `Rysum.vst3` into
  `C:\Program Files\Common Files\VST3\` (or start `Rysum.exe`).
- **Rysum-Konzert-…-win64.zip** – the listener for concerts: the app (unpack, start) and the same
  listener as a VST3, `Rysum Konzert.vst3`, for venues that decode Ambisonics themselves.

The samples come as one packed file, `rysum-samples.rysum`: the recordings as lossless FLAC, scrambled,
read by the program in memory (nothing is unpacked to disk). It opens in no audio program – it is
meant for playing this instrument, not for taking the recordings out of it. The builds are not signed:
Windows may ask ("More info" → "Run anyway"). Player and listeners must use the same release.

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

**The samples are not part of this repository.** The recordings of the Rysum organ belong to the author and
are not published here; the code, the documentation and the build are. Without the sample library the plugin
builds and opens, but the seven sampled stops stay silent (the Vox humana, the synthesised sounds and the effects
still work). If you have the library, the plugin finds it by itself in a folder `rysum-samples` at the root of the
repository; if it is somewhere else, click **Samples-Ordner …** on the Spieltisch page and choose the folder that
contains `rysum_samples.json`. The preparation script `scripts/rysum_preprocess.py` makes that folder from the raw
recordings. Instead of the folder, the packed `rysum-samples.rysum` from a release works in the same places (next to
the program, in `Documents\Rysum\`, at the repository's root); `RysumPack <folder>` makes one, and
`scripts/make_release.ps1 -Tag vX` builds both release zips (without ASIO, whose SDK licence does not cover handing it out).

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

### Gelernter Raum – two loudspeakers without a sweet spot
Output "Gelernter Raum (2 LS)" (Klang page, box *Zwei Lautsprecher*). The directions go over two
speakers as a code that arrives the same from any seat:
- left/right only as a level difference, with no time differences at all;
- front/back as exaggerated directional bands (after Blauert);
- up/down as a broad notch that moves with the height.

You learn the code on the **Hörschule** page with the organ's own pipes, standing or travelling:
show, explore (drag a sounding pipe around), practise (adaptive, four → eight → any direction),
test, and compare against Stereo and Transaural. Each participant can build their own code there.
Every answer is logged to `Documents/Rysum/Hörschule` with the person, the code and its version, and
the page shows results by person and code. The box *Entfernung* also has **Tiefe** (stronger distance cues for
every output). Details, the design file format and a sweet-spot model
(`scripts/sweetspot_map.py`) are in [plugin/README.md](plugin/README.md).

## 3. The pages

**Language (English / Deutsch):** the interface is in English by default. The small **EN / DE**
button at the far right of the top bar (next to the full-screen square) switches it to German and
back; the lit code is the current language. The switch is immediate: the interface is rebuilt on the
same page, nothing about the sound changes. The choice is remembered on this computer
(`Documents/Rysum/Sprache.xml`) for the plugin and the standalone app; `RYSUM_LANG=de` or `en` forces
a language for one run without saving it. Parameter IDs, patches, projects and MIDI mappings do not
depend on the language; host automation lists keep the German parameter names. Patch names and
the bundled pieces stay German. This README and the paper use the German control names; in English
the pages are *Console* (Spieltisch), *Sound* (Klang), *Effects* (Effekte), *Modulation*,
*Timeline* (Verlauf), *Saal*, *Room* (Raum) and *Walk* (Begehen).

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

![Spieltisch page](PaperDoc/rysum_paper/screens/ui_spieltisch.jpg)

**Spieltisch** – click the stop knobs (photos) to pull/push stops. Under every stop:
*Lautst.* (volume, −48…+12 dB) and *Wind* – how far the stop is drawn: below 100 % the
pipes get quieter, flatter, unsteady and duller, at 0 % they are silent (move it while
holding chords). *Traktur* is the noise layer (key click, how much of the click goes into
the pipe's attack position, release click, stop-pull sound, *Motor*: how loud the organ's
motor is heard, the blower behind the pipes, from silent (0 %) through quietly
beneath a soft stop (50 %) to a little louder than a single soft pipe (100 %) – only that,
the pipes stay exactly as they are). *Verfall* is the degradation: amount, grain,
bit depth, sample rate, unstable wind (pitch/level wobble), dropouts – applied to
each pipe before it is placed in space ("pro Pfeife") or to the whole output
("Summe"); *Windschwankung* also gets disproportionately wilder towards 100 %. The
keyboard strip can be clicked to play.

**Vox humana** – a ninth stop without samples: a neural network (NeuralRysum v2, trained on
renderings of this plugin; see `docs/NeuralRysum_v2_paper.md`) synthesises the organ from the
held keys, in the plugin's tuning (temperaments, Stimmton, Scala, MTS-ESP). On the Spieltisch it
has a knob like the other stops with *Lautstärke* and *Wind* (less wind = duller, breathier,
quieter). *Vox …* opens the rest:
- the timbre: *Klangfarbe X / Y* (moves through the registrations the network has learned),
  *Helligkeit*, *Hauch* (noise), *Breite*; *Klangfarbe folgt dem Eingang* lets the audio input's
  brightness steer the timbre instead of the knobs;
- *Eingang spielt die Orgel*: the network listens to the audio input (a voice, a guitar, a mix),
  finds up to 8 notes in it and plays them – on the Vox humana and, as notes on MIDI channel 16
  folded into the compass, on the pulled sample stops. *Erkennungsschwelle* (higher = fewer, surer
  notes), *Bestätigung* (how long a pitch must be heard before it starts), *Stimmen* (1–8).
- On the Raum page it has its own row under the audio input: *Lautstärke*, *Hall-Anteil*,
  *Richtung*, *Höhe*, *Abstand* and *eigener Raum* (its learned room); drag its symbol in the top
  view. It is placed like the audio input (rooms, early reflections, everything after the pipes).
- In the 3D Saal its eight voices are glass pipes as long as the pitch they sing, with collars that
  light up with the bands of their harmonics (16′, 8′, 5⅓′, 4′ …).
- All its controls are modulation targets (group *Vox humana*) and can have Verlauf lanes.
- Weak spots: the lowest octave is detected slowly and sometimes an octave too high, a key repeated
  quickly becomes one note, a dense mix is reduced to its 8 strongest pitches. CPU: about 4 % of
  one core played from the keys, 15 % with the input playing it.

![Raum page](PaperDoc/rysum_paper/screens/ui_raum.jpg)

![Raum page with the audio input selected](PaperDoc/rysum_paper/screens/ui_eingang.jpg)

**Raum** – every pipe of every stop as a small dot (top view: centre = zenith, edge = horizon,
outside the circle = below the horizon). Select a stop on the right, then
- drag a dot to move one pipe,
- drag on empty space to turn the whole stop around you,
- *Anordnung*: layout generators (organ case C/C♯ side, pitch, scatter, ring,
  spiral, zone) with width / centre / height / spread / *Abstand* (distance, 1–40 m,
  continuous; bigger dots = nearer),
- The lower part has two tabs, *Bewegung* and *Hall* (buttons in its title line).
- Tab *Pfeife* (the sound of this stop's pipes): besides Ansprache, Abriss and Obertöne, the stop's
  own effects on top of the global ones – *Tremulant* (a tremulant for this stop alone, at the
  tremulant's tempo from the Klang page), *Knistern* (crackle at its sounding pipes),
  *Windleck* (two leaks at its pipes that hiss while the stop is drawn and move with the pipes),
  *Tempo-Streuung* (every pipe turns, tilts, swings or drifts a little faster or slower than the
  stop: a circle becomes a swarm that pulls apart; changing it never makes a pipe jump).
  *für alle Register übernehmen* copies all of them to every stop.
- *Bewegung*: Statisch, Rotation (horizontal), Pendel, Drift, Vertikal (turns over your
  head: front → up → back → down), Sprünge (every pipe suddenly jumps to a new random place
  around its position, each at its own moment; *Tiefe* = how far), Gezeichnet (see below).
  *Geschwindigkeit* runs from −500 to +500 Hz (fine at slow speeds, the knob gets coarser
  towards the top): negative = the other direction. Changing the speed never resets the
  position, so you can do smooth speed glissandi (also by automation). Positions are
  computed every 64 samples, so above ~300 Hz the motion itself starts to alias – a sound of its own.
  - *harte Sprünge* (Sprünge only): no smoothing at all. The place changes at the exact sample,
    so jumps click; from ~50 Hz on it buzzes and rattles.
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

![Saal page](PaperDoc/rysum_paper/screens/ui_saal.jpg)

![The 3D Saal (Begehen)](PaperDoc/rysum_paper/screens/ui_begehen.jpg)

**Built-in rooms** of the 3D Saal (*Raummodell laden …*): *Kapelle*, *Hallenkirche*, *Krypta*,
*Rotunde*, *Kreuzgang*, *Treppenturm*, the *Roter Raum* (red velvet curtains, a zigzag floor, three statues;
it switches *Fotoreal* on, key **O**) and the *Philips-Pavillon* – the pavilion of Le Corbusier and
Iannis Xenakis at the Expo 58 in Brussels, where Varèse's *Poème électronique* was played. Its
model is by Rysum's author, rebuilt for Rysum on smooth, even grids: about 38 × 29 m, three spikes of 19.9, 17.7 and 13.1 m (published: 20 m high). Choosing it
also lines the Saal with what lined the shells (asbestos), so it is about as dry as the published
reconstruction says (0.7 s, simulated; traced here 0.70 s). Patch 198 *Poème électronique* hangs
three stops' pipes along three loudspeaker routes on its shells. Details, sources and assumptions:
[plugin/README.md](plugin/README.md).

**Sun, rays and trails.** *Sonne* (beside *Fotoreal*) switches the sun on in one click: the light, full daylight and
rays through the hall; a second click takes them away. Where it stands and how wide the rays are is set in *Atmosphäre*
(*Uhrzeit*, *Strahlbreite*). In the dark the rays come down from the sounding pipes instead, and *Leuchtspuren* lets
flying pipes draw a trail. A room with lamps of its own (*Roter Raum*) has no windows and so no sun.

**Saal** – a simulated room instead of the impulse response, made to be played. *Saal an*
switches it on (the IR on the Raum page pauses meanwhile and comes back when it is off).
- How it works:
  - *Early reflections*, per sound: every sounding pipe (and every click / own sound) gets its own
    mirror-image sources in the shoebox room, up to the 1st, 2nd or 3rd order (6, 24 or 62
    reflections), each from its own direction, with its own delay, wall and air damping. Pipes
    that move get their reflections moving with them, with their own Doppler shift. The first
    reflections are encoded at up to 3rd order, the later ones at 1st order (cheaper, and they
    are diffuse anyway).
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
- The plan shows the room from above, the pipes of the pulled stops inside it (pipes outside
  the walls are pushed in), the listener (drag it), the four mirrored rooms and, in red, the
  reflections of the last pipe you played: its mirror images and the paths over the walls.
- *Maße*: width, length, height and *Größe* (scales all three – the easiest knob to modulate).
  Room buttons: Kapelle, Dorfkirche, Kathedrale, Flur (flutter echo), Würfel (a small, almost
  lossless box that rings like an instrument), Halle.
- *Oberflächen*: absorption of the walls and of floor/ceiling, extra damping of the highs,
  *Streuung* (how much is reflected diffusely: less in the reflections, more in the tail).
  Material buttons set them: Stein, Putz, Holz, Glas, Vorhang, Spiegel (nothing is absorbed –
  an impossible room).
- *Hörer · Pegel*: where you stand (also by dragging in the plan), level of the early
  reflections and of the tail.
- Everything is a modulation target ("Saal" in the list): an LFO on *Größe* makes the room
  breathe, envelopes can shrink it while a chord is held, LFOs on the listener let you walk
  through it. Patches 49–55 show some of this.
- CPU: reflections up to 2nd order are the sensible default; 3rd order with many pipes is heavy.
  Up to 48 sounds get their own reflections at a time (all of them still reach the tail).

![Klang page](PaperDoc/rysum_paper/screens/ui_klang.jpg)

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
  - *instabil*: the same, and below roughly half wind each pipe also gets an edge tone. That is
    the slow jet oscillating at the upper lip: a thin whistle (roughly 1.5–8 kHz) next to the pipe tone.
    Like on a real organ it is
    - steady as long as the wind is steady;
    - lower and quieter as the wind falls (its pitch follows the jet speed, about the square root of
      the pressure);
    - pulled towards the pipe's own resonances, so on some pipes it moves in small hops instead of
      gliding (a stopped Gedackt only has the odd ones);
    - different from pipe to pipe (where it appears, how high, some pipes have a second, weaker
      one), but always the same for the same pipe.
    The mouth also hisses, and at very low wind (below ~15 %) the speech sputters. The Trompete
    chatters instead. At full wind nothing changes, so patches sound the same in both models.
    Try a slow LFO or an envelope on a stop's wind, or a MIDI fader (see section 4). Patches 56–58 show it.
- *Freeze*: while on, released notes do not stop but turn into a grain cloud from the
  pipe's sustain. *Verwischen* = longer, more detuned grains. Switching it off lets the
  frozen notes fade over *Ausklang*.
- *Entfernung · Doppler*: *Doppler* (pitch shift when a pipe's distance changes – with
  Ellipse or Drift; Sprünge never glide), *Entfernung → Lautstärke* (far pipes quieter),
  *Luft* (far pipes duller). Far pipes also send more into the Hall.
- *MIDI*: *MIDI-CC an* switches the fixed CC mapping (section 4); *Eigene Zuordnungen …*
  opens your own controller assignments (MIDI learn); *Bewegung im Tempo* locks all
  motion to the host tempo and song position (speeds count as written at 120 BPM; for
  free speed glissandi switch it off).
- *Kopfhörer (binaural)*: *Binaural an* switches the output to binaural (and back to
  stereo), order, own SOFA file, head rotation, diffuse-field EQ – see section 2.

![Hex-Tastatur page, 31-EDO](PaperDoc/rysum_paper/screens/ui_hex.jpg)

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

![Effekte page](PaperDoc/rysum_paper/screens/ui_effekte.jpg)

![Effekte page, tab Summe](PaperDoc/rysum_paper/screens/ui_effekte_summe.jpg)

**Effekte** – sounds that are easy to locate (short, bright, full of transients) and that
follow the pipes. Everything is off in older patches.
- Tab *Summe* (mixing / mastering): the last step of everything that goes out – stereo,
  headphones, Ambisonics or loudspeakers. An *EQ* with three bands (low shelf, a bell with
  *Güte*, high shelf; the curve is drawn) and a *Kompressor* (Schwelle, Verhältnis with a soft knee,
  Ansprache, Ausklang, Aufholen; its line and how much it turns down now are drawn). The loudest
  channel decides and all channels are turned down together, so the spatial image stays put.
  Every control can have a lane in the Verlauf.
- *Eigene Geräusche*: your own recordings, played by the keys. Put WAV/AIFF/FLAC files
  (up to 20 s, up to 64 files) into `samples\noise\eigene` – *Ordner öffnen* creates the folder
  and opens it, *Neu einlesen* reads it again without reloading the pipes. Each file is trimmed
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
  the blower noise (*Motor* on the Spieltisch) comes from all sides instead of one signal.
- *Obertöne verteilen*: above *Trennung* (× the pipe's fundamental) each pipe's sound is moved
  sideways (randomly left or right per pipe) – the fundamental stays at the pipe. *Kreisen*
  turns the upper part around you.
- *Wandernde Echos*: up to eight repeats of the whole organ, each from the next direction
  (*Drehung*, *Neigung* per repeat), quieter by *Abnahme* and darker by *Dämpfung*. *Im Tempo*
  uses a note value instead of *Zeit*. The little circle shows where the repeats come from
  (top view, front up). Echoes also go into the Hall from their own direction.

![Modulation page](PaperDoc/rysum_paper/screens/ui_mod.jpg)

**Modulation**
- *LFO 1–4*: shape (sine, triangle, saw, square, random steps, smooth random), *Tempo*
  0.01–20 Hz or *Sync* to the project tempo (note values), *Versatz je Pfeife* (spread):
  0 % = all pipes move together, 100 % = one full cycle spread across the pipes – along the
  keyboard (a wave running from low to high) or randomly. The dots in the display show
  where each key's pipe is on the wave. Spread only acts on the *Pfeife:* targets.
- *Hüllkurve 1–2* (envelopes): delay, attack, decay, sustain, release. *Pro Pfeife* = every
  note runs its own envelope; *Global* = one envelope, every key restarts it and it
  releases when all keys are up. Global targets (any parameter) always follow the global
  envelope.
- Further sources: *Tastenlage* (low key −1 … high key +1), *Modrad* (CC 1), *Zufall je Ton*
  (a new random value per key press), *Anschlag* (key velocity 0 … 1, per note – each pipe keeps
  the velocity its key was struck with; global targets follow the last note), *Tonhöhenrad*
  (pitch wheel −1 … +1; it bends nothing by itself – route it to *Pfeife: Tonhöhe*, e.g. 17 %
  = ±2 semitones, or anywhere else).
- *Zuordnungen* (24 slots, scroll the list): source → target, amount ±100 % (click the
  amount to type it), and **± / +**: ± = bipolar (an LFO swings around the slider value),
  + = unipolar (it only pushes one way, 0 … amount; envelopes and the mod wheel are 0 … 1 anyway).
  Targets:
  - *Pfeife: Richtung / Höhe / Abstand / Lautstärke / Tonhöhe / Helligkeit / Hall-Anteil* –
    act on every pipe separately (at 100 %: ±180°, ±90°, ×8 distance, ±36 dB, ±12 semitones,
    ±6 octaves of brightness, ±24 dB room send);
  - every continuous parameter of the plugin (stop volume, motion speed, wind, Verfall,
    Doppler, Hall, even the LFO speeds themselves …), amount = share of the slider's range.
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

![Verlauf page](PaperDoc/rysum_paper/screens/ui_verlauf.jpg)

**Verlauf** – automation over time, like the automation lanes of a DAW, but inside the plugin
and with things a hand can't do: exact, long, synchronised changes of many controls, textures,
loops of different lengths running against each other.
- *+ Spur* adds a lane for a control (up to 32; the control you moved last stands at the top), or right-click any slider → *Im Verlauf
  automatisieren*. Besides every slider, a few switches can have a lane too: the stops
  (*gezogen*), the motion of each stop and its *harte Sprünge*, Freeze, Tremulant and the wind
  model (*Registerwind*). Switches move in steps. (Saal, Lucier, Stimmung and the IR switches are
  read once per block or in the background, so they have no lanes.)
- A lane **takes its control over** while it is on: the slider follows the curve (a small red
  *Verlauf* next to its value), and modulation (LFOs, envelopes …) adds on top, as it does on
  the slider. Grab the slider and the lane gives way for as long as you hold it. A fixed MIDI CC
  (section 4) still wins over a lane.
- **Clock**: *Host* follows the song position of the DAW in beats, also when it is stopped (the
  value at the cursor). Without a host (standalone) the own clock runs instead. *Eigene Uhr* is the
  plugin's own clock: ▶ / ■ (a second ■ goes back to the start) / ⏮, the space bar, or
  *Start mit Taste* (the first key starts it). *Tempo* sets its speed (60 BPM = one beat per
  second). Click into the ruler to move the own clock there. The ruler counts **bars.beats** with
  either clock (4 beats = 1 bar, the unit of every lane setting); with the own clock the seconds
  stand under it.
- **The hint line** under the lanes always says what the mouse can do where it is (on a point, on
  the line, in empty space, in a lane's head, on its lower edge, in the ruler), and a small box
  next to the mouse shows the time and value of the point under it, or what a click would set.
  Each lane shows what its top and bottom mean.
- **Tools**: *Punkte* – click into empty space sets a point (on the *Raster*; Shift: off the
  grid), drag a point to move it (Ctrl: only its value, Alt: only its time), double-click or Delete removes it,
  right-click chooses a shape or lets you type value and time (*Wert und Zeit eingeben …*). **Click on the line** to choose that section (it lights up; its shape
  is set in *Abschnitt*), drag the line up or down to bend it; Alt + click on the line sets a point
  there. Points and lines can be taken in any lane; a click into the empty space of a lane that is
  not chosen only chooses it. *Stift* – draw
  freehand; the line is thinned to the points that matter and replaces the points under it.
  *Treppe* – draw one step per grid cell.
- **Several points**: drag a frame in empty space (Shift: add to the selection), Shift + click a
  point, or Ctrl+A for all points of the lane. Dragging one of them moves them all (they stay
  between the points that are not chosen); Delete removes them; Ctrl+C / Ctrl+X copy / cut, Ctrl+V
  pastes them under the mouse or at the clock, Ctrl+D puts a copy right behind them; Esc lets them go.
  The **arrow keys** move what is chosen (← → by the grid, ↑ ↓ by 1 %; Shift: finely). With no point
  chosen, ← → move the clock and ↑ ↓ change the lane.
- **Lane heads**: *an / aus*, ● (armed for recording) and *…* (the lane's menu: loop, reverse,
  collapse, height, move up / down, clear, delete). Drag a lane's lower edge to give it a height of
  its own (double-click the edge: automatic again). A looping lane marks each repeat (×2, ×3 …)
  and shows its points faintly where they come again.
- **Segment shapes** (*Abschnitt*, for the section from the chosen point to the next):
  *Kurve* (straight or bent), *Stufe* (holds, then jumps), *Welle* (the line plus a sine wave:
  *Tempo* = waves per beat, *Tiefe*), *Zittern* (the line plus smooth random wandering – the same
  every time, so a bounce sounds like the playback), *Treppe* (the line in steps).
- **Lane** (*Spur*): *Länge* of its region, *Schleife* (the region repeats), *Rückwärts* (read
  backwards), *Dehnung* (× 2 = twice as fast, × 0.5 = half), *Versatz* (where it starts on the
  clock). Lanes with different lengths and stretches drift against each other (polymetric).
- **Gestures that spread through the room** (*+ Spur → Je Pfeife – breitet sich im Raum aus*): a
  lane on one of the per-pipe targets (*Richtung, Höhe, Abstand, Lautstärke, Tonhöhe, Helligkeit,
  Wind, Verfall …*, the same as in the modulation matrix). The middle of the lane is "no change",
  top and bottom are the target's full swing (like a routing at ±100 %). With *Ausbreitung* on, the
  gesture starts at an **origin** and runs through the room as a front: every pipe hears the curve
  as late as the front takes to reach it (distance ÷ *Geschwindigkeit der Front*, in metres per
  beat). Draw one swell of brightness and it ripples through the case, near pipes first; slow the
  front down and one gesture becomes a canon in space. *nach innen*: the front comes from far away
  (25 m) towards the origin, the far pipes first. The small plan next to it shows the room from
  above (front up, 20 m to the edge) with the pipes of the pulled stops: drag the origin
  (double-click: at the listener) and watch the fronts run. Moving pipes hear the front where they
  are at that moment. Without *Ausbreitung* all pipes change together.
- **Timetables for drawn paths** (*Fahrplan*): on the Raum page, a stop with a drawn path
  (*Gezeichnet*) gets a *Fahrplan* button. It adds a lane *Bahn: …* whose value is *where on its path*
  the stop is (0 % = the start, 100 % = the end) at each moment of the clock, instead of running
  round at a fixed speed. Its points show on the path in the top view as marks with their times:
  drag a mark along the path to change where the stop is then; Alt + click on the path sets a mark
  at the clock's present time. Two marks at the same place = the stop waits there ("0:06 – 0:10").
  Everything a lane can do works on the journey: bent segments arrive slowly, *Stufe* jumps,
  *Welle* shivers back and forth along the path, *Schleife* makes it a round trip. *Verteilung auf
  der Bahn* still spreads the pipes behind each other like a train. *Fahrplan* again switches it
  off (the stop runs at its *Geschwindigkeit* again).
- **Recording**: *● Aufnahme* (or *R*), ▶ (or the space bar), move what should move – with the mouse
  or with a MIDI controller. The movement is written into the control's lane, thinned to a few
  points you can edit afterwards; the curve before and after it stays as it was. A control that has
  no lane yet gets one. Switch ● off in a lane's head to protect it (if no lane is armed, *Aufnahme*
  arms them all); while you hold a control its lane's head says whether it is being written.
  *Latch* off: a control writes for as long as you hold it. *Latch* on: once moved, it goes on
  writing until the clock or the recording stops. Every take is one step for Ctrl+Z.
- **With a Launch Control XL 3** ([every page to print](docs/launch-control/Rysum-Launch-Control-XL3.pdf)): page 13 is the Verlauf – lanes on the faders, the clock, the chosen
  point and the lane on the encoders. See [plugin/README.md](plugin/README.md#page-13-the-verlauf).
- **Markers and a repeated section** (the band over the ruler, for performing): double-click the
  band (or press *M* for the clock's place) to set a named marker (A, B, C …; double-click it to
  rename it), click a marker to jump there, drag it to move it, *Bild auf / Bild ab* jump to the
  previous / next one. Drag in the band to lay the repeated section; *A–B* in the bar turns it on,
  and the own clock then runs from A to B and round again (a marker's menu: *bis zur nächsten Marke
  wiederholen*). A jump past B stays there.
- **A section of all lanes at once**: the stretch *A–B* (shaded over the lanes; the repeat need not be
  on) can be copied, cut, pasted, doubled, cleared or deleted in every lane together, with its
  markers: *▾* beside *A–B*, a right click into the band, or Ctrl+Shift+C / X / V / D and
  Ctrl+Shift+Del. Cutting closes the gap, pasting and doubling move the rest back (*Darüberlegen*
  replaces what is there instead). The curves on both sides stay exactly as they were. Lanes that
  loop, run backwards or start with every key have no single place on the clock and stay as they
  are; the hint line says how many. Each step is one undo.
- **Tempo lane** (*+ Spur → Tempo der eigenen Uhr*): 20–300 BPM, drives the own clock –
  accelerandi, ritardandi, a sudden half time. The ruler's seconds follow it. (With the host's
  clock it rests: the host has its own tempo.)
- **Variation from pass to pass** (*Abschnitt*, third row; for looping lanes): *Chance* – in that
  share of the passes the section moves, in the others it holds its start value; *Nur jedes
  n-te Mal* – it moves only every n-th pass; *Streuung* – the point's value wanders by up to so
  much from pass to pass. Each pass decides anew but the same way every time it comes round
  (seeking and bouncing give the same result); *Variationen neu würfeln* in the lane's menu throws
  the dice again. The section's tag in the lane shows its chance / n / ±.
- **Editing tools** (the lane's menu *…*, or right-click on a chosen point): *Auswahl bearbeiten*
  (the chosen points, or all of the lane): stretch ×2, squeeze ×½, reverse in time, mirror the
  values, towards the middle, apart, onto the grid, a little off at random. *Füllen* (into the loop
  of a looping lane, else into what is in view): a wave, a random walk, random steps, ramps, and
  Euclidean rhythms (3 of 8, 5 of 8, 5 of 16, 7 of 16, 9 of 16 – one cell per grid step). *Kopie
  für einen anderen Regler*: the same curve on another control. *Solo*: while any lane is solo,
  only the solo lanes act (the tempo lane always does).
- Ctrl+Z / Ctrl+Y undo / redo, Ctrl + mouse wheel zooms, Shift + wheel scrolls in time, the
  middle mouse button drags the view; *Alles* shows all points. *Pos1* goes to the start. If you move
  the view away from the running clock it stays there; *F* follows the clock again.
- The lanes are saved with the project, not in patches: loading a patch mid-piece keeps them.
- **Pieces** (*Stück ▾*, left in the bar): a piece is the whole Verlauf – its lanes, the clock and
  its tempo, and the drawn paths its timetables ride on – as a file of its own
  (`Documents/Rysum/Stücke/<name>.rysumstueck`), so you can keep several and go back and forth.
  *Neues Stück*, *Öffnen …* (any `.rysumstueck`, also one someone sent you), *Speichern* (Ctrl+S),
  *Speichern unter …*, *Ordner zeigen*; below, *Meine Stücke* lists the folder. The title shows the
  piece's name and *(geändert)* while it has unsaved changes; opening another one asks first
  (*Speichern / Verwerfen / Abbrechen*). The project remembers which piece it was.
- **Pieces that come with Rysum** (*Stück ▾ → Mitgeliefert*; they start with the first key):
  *Atem* (three stops breathe at their own pace – 12, 16, 20 beats – and their light with them),
  *Welle durch den Raum* (a swell of brightness runs from the front through the room every 8 beats,
  a wave of loudness comes back from far away), *Registerkanon* (five stops come and go in loops of
  12 to 36 beats), *Verfall* (over 64 beats the organ crumbles, detunes and gets unsteady wind),
  *Schwebung* (the tremulant comes in, swells, drifts in speed, the pipes beat), *Fahrt* (the
  Praestant rides an arc in front of you on a timetable, louder and brighter as it comes near).
  *Speichern unter* makes one your own.
- Only the slider rows follow their curves on screen; switches (stop knobs, buttons) sound as
  the lane says but do not move.

Pipes the preprocessing flagged as unusable (Gedackt f and f♯ in the current
samples) are replaced by the neighbouring pipe, pitch-shifted to the exact
meantone pitch. Noise samples you delete from `samples\noise` are simply skipped. Your own sounds live in
`samples\noise\eigene` (see Effekte); the preprocessing never touches that folder.

### Aufnahme – recordings, and films of them

● in the bar at the top records what you play, as notes and as sound. The page *Aufnahme* plays recordings back,
overdubs, quantises and exports them (WAV, MP3, MIDI). *Film …* makes a video (MP4) of one: choose a camera, a
room and a kind of picture, and the notes play the organ again while the camera moves through the 3D Saal. It is drawn
by `RysumVideo.exe`, which has to stay next to `Rysum.exe`. Everything about the page is in `plugin/README.md`.

### Patches

The bar at the top left: ◀ / ▶ step through the patches, the name opens the list,
*Speichern* saves (same name = replace). A patch holds everything that makes the sound:
stops, all sliders, pipe layouts and positions, muted pipes, modulation routings and the
loaded impulse response (by file path). It does **not** change the output format
(stereo / AmbiX order belongs to the track) or the samples folder.

The 3D view's room model belongs to the project, with one exception: when one of the nine
built-in rooms is loaded, a saved patch remembers that room and whether the light is off.
Loading such a patch loads the room again, fits the Saal to it and puts you at its listening
place. Patches without a room leave the model and the light as they are.

**Undo.** The two arrows at the top left (Ctrl+Z, Ctrl+Y) take back and repeat what you changed by hand, up to 80 steps:
faders, switches, routes, pipes, rooms, a whole patch or a roll of the dice. The tooltip says what comes next. Automation
of the host makes no step. On the *Verlauf* page and for pipes moved by hand in the 3D Saal, Ctrl+Z works there first.

**The patch browser.** A click on the patch's name (or Ctrl+F) opens it: themes on the left, a search field, and for
every factory patch a sentence about what it does, its stops and what it reacts to (mod wheel, pressure …). A click loads
it and you can play at once; a click on the star keeps it under *Favoriten*.

The patches are sorted by theme: your own patches first (*Eigene*), then *Neu*, *Klassisch*, *Zum Spielen*,
*Raum und Bewegung*, *Wolken und Stillstand*, *Stimmung und Schwebung*, *Verfall und Wind*, *Lucier und Eingang*
and *Der 3D Saal*. There are 82 factory patches; the other 149 of earlier versions, mostly one effect each, are in
*Archiv* at the end of the list (the folder `Patches\Archiv`) and still play. An update moves a patch there only
if you have not changed it.

Patches 160–175 are made for the 3D Saal (some are in the *Archiv*). Their pipes are bodies in the room (Flug, Fall,
Schwarm, Strömung, Schweben) that knock, play themselves, flee, orbit or whisper. Twelve of
them bring a built-in room, five of those with the light off. Each one is played with the
hands: the mod wheel drives the motion (speed, force, scenes, where you stand), velocity
and pressure shape the pipes, and the pitch wheel bends ±2 semitones.

Patches are plain files in `Documents\Rysum\Patches\*.rysum` – copy, rename, back up or
share them. On first start the factory patches are written there; deleted ones are not re-created.
The project in Reaper still remembers everything on its own, patches are extra.

### Konzert – playing for listeners on other computers

![Konzert window](PaperDoc/rysum_paper/screens/ui_konzert.jpg)

One person plays, others listen, each on their own computer with the plugin (best the standalone)
and the samples. **No sound travels over the network, only the playing**: every listener's computer
renders the organ itself, from wherever they stand and walk in the 3D Saal, with their own output
(headphones, loudspeakers, AmbiX).

- Open it from the patch list (the name at the top left) → *Konzert …*.
- **In short:** the player clicks *Spielen*, then *Einladung kopieren*, and sends the copied message
  to the guests. A guest gets *Rysum Konzert* from the link in it, copies the message, starts the
  program and clicks *Eintreten* (*Enter*). No address or password to type.
- **The invitation** says (in German and English) where the program is and what to do, and ends with
  one line, `rysum-konzert:address#password`. The password in it is packed, not encrypted: whoever
  has the message may come in, so send it only to those you want there. It holds the relay's room,
  the outside address, or this computer's addresses at home, which the guest's program tries in turn.
- **The player** clicks *Spielen*. The window shows the address listeners use (this computer in
  the home network, port 8790). The first time, Windows asks whether the program may use the
  network: allow it for private networks.
- **A listener** types that address and clicks *Zuhören bei*. Within a moment they have the
  player's whole sound: stops, every slider, layouts, paths, modulation, the Verlauf, the tuning.
  Then they hear what the player plays, *Verzögerung* later (250 ms by default; more if the network
  is uneven, less to be closer). Notes held down when someone joins sound for them too.
- What is mirrored: the MIDI the player plays (after *Halten* and the controller assignments, also
  the computer keyboard and the on-screen keys), every parameter change, every other change of the
  sound (a new patch, a moved pipe, a drawn path, a Verlauf edit), and 20 times a second the
  clocks that move things – the motions of the stops, the LFOs and the Verlauf clock – so pipes
  fly in the same places at the same moments.
- The player's hands in the 3D Saal come along too: pipes that are bodies in the Saal (*Schweben*,
  *Flug*, *Fall*, *Schwarm*, *Strömung*) are where the player's are – thrown, carried, pushed by a
  shockwave, called home, arranged – sent 50 times a second while they move. Their knocks, claps,
  bowed pipes and the lengths of *Wachsen & Brechen* are heard at the listener as well, from the
  listener's own place.
- Everyone in the Saal is a figure the others see: the player and every listener, with their names
  over their heads (red dots on the map). A listener sets their name in the listener app. The
  player is of pipe metal, in a robe that widens to the floor, with a ring over the head.
- **Claps**: everyone may clap (C), whatever the hands may do, and everyone hears every clap from
  where the clapper stands; the clapper hears their own at once.
- **The pipes react to chosen listeners**: in the Konzert window the player lights the names of the
  listeners the pipes should react to as to the player itself – drawn to them, fleeing them,
  circling them or carried along, as *Spieler bewegt Pfeifen*, *Kraft* and *Reichweite* say.
- **The input where the player stands**: *Eingang · Ort: beim Spieler* puts the audio input at the
  player's place in the 3D Saal; every listener hears it from the player's figure as it walks.
- The player's audio input (*Eingang*) travels too: while it is on, the input goes out as plain
  16-bit audio (about 1.5 Mbit/s per listener) on the player's clock, and every listener places and
  processes it themselves, in time with the notes. Lucier works at the listener on that input.
- **The listeners' hands**: in the Konzert window the player chooses what listeners may do in the
  3D Saal - nothing, knock, push with the shockwave and clap, or everything (the default): also
  carry and throw pipes, call them home, whirl and sound pipes by holding them. What a listener
  does happens at the player (who stays in charge), so everyone sees and hears the same; a pipe in
  a listener's own hand follows that hand at once on their screen. Otherwise, while listening the
  3D Saal only walks and looks: the room model buttons and the Saal's settings are the player's.
- What stays the listener's: output format, headphone and loudspeaker settings, the volume, the
  samples folder and where they stand. A listener's own changes of the player's controls go back
  to the player's within half a second. *Beenden* gives the listener their own setup back.
- If the player stops or the connection breaks off, the listener's organ falls silent; the
  listener keeps trying to reconnect and joins again (with the notes held down at that moment).
- While someone listens, saving (the standalone on quit, a host's project) keeps their own setup,
  not the player's piece.
- Not mirrored yet (the Tonnetz-Wanderer and *Selbstspiel* stay off at listeners): the
  Tonnetz-Wanderer, *Selbstspiel*, *Publikum* and loaded room models other than the built-in
  ones. MIDI Tuning SysEx is not forwarded (Scala files are).
- **Password**: type one into *Passwort* before *Spielen*; listeners type the same. It never
  travels itself: the player sends every listener a random challenge and the listener answers with
  SHA-256 of the challenge and the password. A wrong one is refused ("Falsches Passwort"); ten wrong
  ones within a minute shut the door for half a minute. Empty = anyone who reaches you may listen.
- **Sprechen** (talk): the player's audio input (the microphone of the standalone's audio device)
  goes to the listeners as a voice of its own – mono, about 16 kHz, ~250 kbit/s per listener – also
  with *Eingang* off. It is not put into the room and not heard at the player (no feedback); the
  listener hears it on top of the organ (both ears, W in AmbiX, every loudspeaker), in time with the
  playing, as loud as *Stimmen der anderen* says (the listener app: the small slider next to the
  volume). The listener's status line says "der Spieler spricht".
- **Listeners can talk too**: *Mikrofon* in *Rysum Konzert* (at the door and in the bar at the top), or
  *Sprechen* when you listen with the whole plugin. The player hears them and passes their voices on to all
  other listeners, also through the relay; whoever speaks has their name in red over their figure and in the
  status line. Up to eight at once. The microphone is off at every start, and nothing is sent while it is
  silent; the status line says whether one is heard. All voices sit on top of the organ, not in the room,
  about a tenth of a second late plus the network's way.
  The player can mute a single listener (*Stumm stellen*) or all of them (*Zuhörer dürfen sprechen* off).
  **Everyone who talks should wear headphones**: there is no echo cancelling, and a microphone beside
  loudspeakers sends the organ and the others back to them. Each voice costs the player about 140 kbit/s of
  upload per other listener while it speaks. With the plugin in a host, the voices are in its output, so
  also in a recording of it (*Stimmen der anderen* at 0 keeps them out). The VST3 *Rysum Konzert* for venues
  has no input and only hears.
- **Over the internet: the relay.** `scripts/rysum_relay.py` is a small relay server (Python 3.8+,
  nothing to install). Run it on a computer the internet can reach – a small rented server (VPS) is
  enough – and open its port (TCP 8790) in that server's firewall:

  ```
  python3 rysum_relay.py               # port 8790
  python3 rysum_relay.py --port 9000
  ```

  The player types `server[:port]/room` under *Relay* (e.g. `relay.example.org/abendmusik`) and clicks
  *Spielen*; the window then shows exactly what listeners type as their address. Neither side needs
  an open port or a router setting: both connect out to the relay, which joins a fresh connection of
  the player's to each listener's and passes the bytes on – the password check is still between the
  two of them. Room names: letters, digits, `-` and `_`, up to 32. If the relay or the player is not
  there yet, listeners keep trying. The relay is remembered for
  the next concert. Without a relay, a tunnel or a router port forward (TCP 8790 to the player's
  computer) works too: type its outside address, `host:port` without a `/room`, in the same field, and
  it goes into the invitation. So does a VPN such as Tailscale, if the guests are in it.
- Both sides must have the same version of the plugin (the protocol changed with the password and
  the voices: older listener apps are told so).

#### Rysum Konzert – the app for listeners

Listeners do not need the organ itself: *Rysum Konzert* is a program of its own that is only the
3D Saal and a line to join a player – nothing in it plays the organ (it opens no MIDI). The
samples come with it: hand out the zip from the Releases page (or build the target `RysumKonzertZip`;
it holds the program and the packed `rysum-samples.rysum` next to it), unpack it anywhere and start the
program.

![The guest's entrance](PaperDoc/rysum_paper/screens/ui_konzert_gast.jpg)

- It opens at the door: name, invitation, how one hears (*Binaural* for headphones by default, stereo,
  loudspeakers …), volume, and *Eintreten*. When its window comes to the front it looks for an
  invitation in the clipboard and fills it in; nothing else in the clipboard is used. Pasting the
  whole message into the address field works too, and so does typing an address (an IP at home,
  `server/room` through a relay) and the password.
- With an invitation one may come early: it keeps trying until the player plays. If it does not work,
  the door says why – a wrong password, another version (with a button to the latest one), or the
  recordings missing because the program was started from inside the zip.
- *Erst allein umsehen* opens the Saal without a concert.
- In the concert, at the top: *Verlassen*, the delay (more = safer on an uneven network), the output,
  the microphone, the others' voices (small slider), the volume and *Audio …* (devices, sample rate, buffer).
- Below, the Saal: W A S D to walk, drag the mouse to look, space to jump, C to clap; Q grabs and
  carries a pipe, E pushes pipes away, R calls them back (if the player allows it); I for the immersive
  view, L for the light, H to leave the ears where one stands.
- The address, delay, output and volume are remembered (in AppData, folder Rysum).
- The player still uses the organ (standalone or plugin) and *Konzert … → Spielen*; player and
  listener app must come from the same version.

#### Rysum Konzert as a plugin – for venues

The app gives stereo, binaural or a loudspeaker layout of its own. A venue with its own speakers
and Ambisonics decoder uses the listener as a VST3 instead: `Rysum Konzert.vst3` (in the Konzert zip,
or the target `RysumKonzertPlugin_VST3`). It is the same window and the same listener, but the host
gets every channel: AmbiX (ACN / SN3D) up to the 7th order, 64 channels.

- Copy `Rysum Konzert.vst3` into `C:\Program Files\Common Files\VST3\` and `rysum-samples.rysum`
  into `Documents\Rysum\` (or next to the `.vst3` folder).
- Reaper: make a track with 36 channels (*Routing → Track channels: 36*), insert *Rysum Konzert*
  as an instrument, and after it the decoder (for example IEM *AllRADecoder* or *SimpleDecoder*,
  order 5). For another order, choose it in the plugin's menu (*AmbiX 1–5*, and *AmbiX 6* / *7*
  at the end of the list) and give the track (order+1)² channels: 49 or 64 for 6th / 7th order.
- The plugin starts in *AmbiX 5*. Looking around in its 3D view turns the AmbiX scene, as in the
  organ: leave the view facing the front (or the place one stands) for a fixed orientation.
- It plays nothing of the host's: MIDI is ignored and it has no inputs (the player's *Eingang*
  arrives over the network). There is no *Audio …* button; the host's audio settings apply.
- The host must keep processing the track (monitored, or "Run FX when stopped"). If Reaper's
  anticipative FX processing makes it stutter, choose a longer delay in the plugin.
- Click into the 3D view before W A S D, so the keys go to the plugin and not to the host.

## 4. MIDI

MIDI note = sounding pitch (C2 = 36 … a″ = 81). Velocity shapes the key clicks: a light touch
gives a quieter and duller click, also when the key comes up. C♯2, D♯2, F♯2, G♯2 and g♯″ do not
exist on the organ and stay silent (short octave). Sustain pedal (CC64) works.

With a free tuning (Scala or MTS-ESP, Klang page) every MIDI note 0–127 on every channel can sound,
each at the pitch the tuning gives it (see *Stimmung*). MIDI Tuning Standard SysEx is read there.
The pitch wheel and velocity are also modulation sources (*Tonhöhenrad*, *Anschlag*).

With *MPE* (Klang page) every note is bent on its own channel; *Gleiten über Pfeifen* lets a bent
note blend from pipe to pipe and travel with its pitch (no new attack). See `plugin/README.md`, MPE.
The finger is also a modulation source: *Gleiten X* (sideways, full at 5 cells), *Gleiten X (1 Zelle)* (full at
one cell), *Gleiten Y* (CC 74, one way), *Gleiten Y (Mitte)* (both ways around the middle of the key) and
*Gleiten Y (ab Anschlag)* (both ways from where the finger struck).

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

![MIDI learn: the Zuordnungen on the Modulation page](PaperDoc/rysum_paper/screens/ui_midi.jpg)

The knobs, faders and pads of a MIDI keyboard send *control change* messages (CC): a
controller number (0–119) and a value 0–127, on a MIDI channel. A host like Ableton maps
them to plugin parameters itself (MIDI Map mode). Rysum can also do this on its own, and that
works the same way in Ableton, Reaper and the standalone app:

- **Right-click any slider → *MIDI lernen***, then move the knob. The slider shows
  *MIDI: Regler bewegen …* while it waits, and afterwards a small *CC 21* tag next to its value.
  The same menu removes the assignment.
- **Modulation page → Zuordnungen → *MIDI-Regler*** shows all 32 assignments:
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

## 5. Files

The maintained application is in `plugin/`. Repository-wide utilities are in
`scripts/`; sample preparation and analysis are documented in `scripts/README.md`.
`docs/` contains the current [macOS build guide](docs/MAC_BUILD.md),
[Testton documentation](docs/DSF_TEST_TONE.md) and
[structure review](docs/STRUCTURE_REVIEW.md).
Ongoing pitch research and reports are in `docs/in-progress/`;
stereo and release-velocity plans are in `docs/to-do/`. Historical source copies, extracted
notes and original photos are retained in `_archive/` and are not built.

All paths in the following tree are relative to the repository root.

```
plugin/
  CMakeLists.txt        build description
  source/               C++ code
    OrganEngine.*       voices, loops, releases, noise layer, encoder, degradation
    SampleLibrary.*     reads rysum_samples.json + WAVs, replaces unusable pipes
    Spatial.h           AmbiX encoder (ACN/SN3D), stereo panning, layouts, motion
    Degrade.h           "Verfall"
    PluginProcessor.*   parameters, state, sample loading
    Convolver.*         impulse-response reverb (stereo / AmbiX)
    Binaural.*          HRTF sets (built-in FABIAN, SOFA via libmysofa), MagLS design, binaural decoder
    SofaGunzip.cpp      zlib inflate for libmysofa (JUCE's zlib)
    Modulation.h        LFOs, envelopes, routing definitions
    RoomSim.h           simulated room: image sources, Eyring, ray tracer
    RoomTail.*          late reverb of the simulated room: synthesised responses, partitioned convolution
    Scala.h             Scala files (.scl scales, .kbm keyboard mappings)
    Hexboard.h, HexLink.*, ProcessorHex.cpp, HexView.*   Hex-Tastatur (layout, Lumatone / LinnStrument, page)
    HexTunings.h        Hexatone's tuning library (resources/hexatone_tunings.json, tools/hexatone/)
    WindChaos.h         wind model "instabil": resonances, intermittent speech, hiss of starving pipes
    PluginEditor.*, ConsoleView.*, SpaceView.*, SaalView.*, KlangView.*, EffectsView.*, ModView.*,
    MidiMapView.*, Theme.h   interface
  resources/            photos, fonts (OFL), grain texture, fabian_hrir.bin (FABIAN HRIRs)
  third-party/libmysofa/ SOFA reader (BSD-3, see its LICENSE and README_RYSUM.txt)
  third-party/MTS-ESP/   MTS-ESP client by ODDSound (0BSD, see its LICENSE and README_RYSUM.txt)
  tests/                offline render test + UI snapshot tool (optional)
```

Optional tests (not needed for normal use):
`cmake -B build -DRYSUM_BUILD_TESTS=ON` builds `RysumRenderTest` (renders MIDI scenes
to WAV and checks the encoder maths) and `RysumUiSnapshot`.

Hexatone's tunings (`plugin/resources/hexatone_tunings.json`, made by
`plugin/tools/hexatone/convert_presets.py`): Marc Sabat / PLAINSOUND, from Hexatone, GPL-3.0.
"Rysum HEJI" (`plugin/resources/RysumHEJI.otf`, made by `plugin/tools/hexatone/make_heji_font.py`) is a
subset of Bravura Text by Steinberg Media Technologies, SIL Open Font License, renamed as the licence
asks of a modified version (`plugin/resources/OFL_RysumHEJI.txt`).

Fonts: "Rysum Fell" = IM FELL DW Pica by Igino Marini with a few symbols (arrows, primes, ♯ …)
added from DejaVu Serif and renamed as the OFL requires (built by `scripts/make_fell.py`);
UnifrakturMaguntia for the title; IBM Plex (no longer used in the interface). All SIL Open
Font License (see `plugin/resources/OFL_*.txt`).

HRTF: FABIAN head-related transfer function database, Audio Communication Group, TU Berlin –
F. Brinkmann et al., "A High Resolution and Full-Spherical Head-Related Transfer Function
Database for Different Head-Above-Torso Orientations", JAES 65(10), 2017, data DOI
10.14279/depositonce-5718, licence CC BY 4.0 (see `plugin/resources/FABIAN_LICENSE.txt`).
SOFA files are read with libmysofa by Christian Hoene / Symonics (BSD 3-clause).
Microtuning via the MTS-ESP client library by ODDSound Ltd. (0BSD).

## How to cite

If you use Rysum or parts of its code in your work, please cite it:

> Christoffer Schöne and Marc Sabat. *Rysum: a spatial sample instrument of a fifteenth-century meantone
> organ.* Software, 2026. https://github.com/Inxoy/rysum

The technical documentation (about 150 pages, with the mathematics of the instrument) can be cited as:

> Christoffer Schöne. *Rysum: A spatial sample instrument of a fifteenth-century meantone organ. Technical
> documentation of the plug-in (VST3 / Standalone).* Technische Universität Berlin, 2026.
> https://github.com/Inxoy/rysum/releases/download/paper/rysum_paper.pdf

BibTeX:

```bibtex
@software{rysum,
  author = {Schöne, Christoffer and Sabat, Marc},
  title  = {Rysum: a spatial sample instrument of a fifteenth-century meantone organ},
  year   = {2026},
  url    = {https://github.com/Inxoy/rysum},
  note   = {Licensed under the GNU Affero General Public License v3.0}
}
```

GitHub's "Cite this repository" button (from `CITATION.cff`) gives the same in other formats.

## License

Copyright (C) 2026 Christoffer Schöne and the Rysum contributors.

The source code is free software: you can redistribute it and/or modify it under the terms of the GNU
Affero General Public License, version 3, as published by the Free Software Foundation (see `LICENSE`). It
is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. Anyone who changes it and passes it on, or
runs a changed version as a network service, must publish the changes under the same license and keep
this copyright notice.

The recordings of the Rysum organ (the sample library) are not part of this repository and not covered
by this license; all rights to them are reserved. The third-party parts keep their own licenses: JUCE
(used under the AGPLv3), and libmysofa, MTS-ESP, the FABIAN HRTFs and the fonts as listed above.
