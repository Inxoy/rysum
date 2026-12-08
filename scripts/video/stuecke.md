# Organ pieces for Rysum films: a catalogue

Suggested pieces for `scripts/make-video.ps1`. Every composition here is in the public domain. The MIDI
files are Mutopia Project editions, typeset with LilyPond. Each Mutopia edition carries its own licence,
copied below from its piece page (checked 2026-12-08). The `.mid` links are listed as found; nothing has
been downloaded.

**Never commit the MIDI files.** The repository is public. Keep downloads in a folder of their own outside
it, for example `D:\RYSUM_plugin\midi-downloads`.

| Piece | Composer | Mutopia page | Licence of the edition | MIDI |
|---|---|---|---|---|
| Toccata and Fugue in D minor, BWV 565 | J. S. Bach | [id=1780](https://www.mutopiaproject.org/cgibin/piece-info.cgi?id=1780) | Public Domain | `ftp/BachJS/BWV565/ToccataFugue/ToccataFugue.mid` |
| Fantasia et Fuga in g, BWV 542 | J. S. Bach | [id=984](https://www.mutopiaproject.org/cgibin/piece-info.cgi?id=984) | Public Domain | `ftp/BachJS/BWV542/bwv542/bwv542-mids.zip` (zipped) |
| Prélude (Prelude and Fugue in C minor), BWV 549 | J. S. Bach | [id=1202](https://www.mutopiaproject.org/cgibin/piece-info.cgi?id=1202) | Public Domain | `ftp/BachJS/BWV549/BWV549prelude/BWV549prelude.mid` |
| Prélude en mi mineur, BWV 533 | J. S. Bach | [id=1843](https://www.mutopiaproject.org/cgibin/piece-info.cgi?id=1843) | Public Domain | `ftp/BachJS/BWV533/BWV533/BWV533.mid` |
| Trio Sonata V in C major, BWV 529 | J. S. Bach | [id=703](https://www.mutopiaproject.org/cgibin/piece-info.cgi?id=703) | Public Domain | `ftp/BachJS/BWV529/bwv529/bwv529-mids.zip` (zipped) |
| Trio Sonata IV in E minor, BWV 528 | J. S. Bach | [id=780](https://www.mutopiaproject.org/cgibin/piece-info.cgi?id=780) | Public Domain | `ftp/BachJS/BWV528/SonataIV/SonataIV-mids.zip` (zipped) |
| Praeludium et Fuga in B minor, BWV 544 | J. S. Bach | [id=1624](https://www.mutopiaproject.org/cgibin/piece-info.cgi?id=1624) | CC BY-SA 3.0 | `ftp/BachJS/BWV544/bwv544/bwv544-mids.zip` (zipped) |
| Prélude et fugue en la majeur, BWV 536 | J. S. Bach | [id=954](https://www.mutopiaproject.org/cgibin/piece-info.cgi?id=954) | CC BY-SA 3.0 | `ftp/BachJS/BWV536/Prelude-et-fugue-en-la-majeur/Prelude-et-fugue-en-la-majeur-mids.zip` (zipped) |

The `.mid` paths are relative to `https://www.mutopiaproject.org/`.

According to Mutopia's [legal page](https://www.mutopiaproject.org/legal.html), its music may be
downloaded, copied, performed and recorded freely. A **CC BY-SA** edition comes with two conditions. A
film made from it must credit the edition, for example: "MIDI: Mutopia Project, typeset by Urs Metzger,
CC BY-SA 3.0". And whatever is built on it must be shared under the same licence, which may well include
the film. If in doubt, **use the Public Domain editions**: they carry no conditions at all, though a
credit is still good practice.

Not yet checked: the Little Fugue BWV 578, the Passacaglia BWV 582, the Schübler chorales (BWV 645 ff.),
and works by Buxtehude, Pachelbel, Böhm, Scheidt and Sweelinck. Before using any of them, look up its
Mutopia page and copy its licence here.

## Writing a Besetzung

1. List the file's tracks: `scripts/make-video.ps1 -Midi <file> -List`.
2. Give each track (or a part of its name) its stops in a JSON file. Use
   `scripts/video/beispiel.besetzung.json` as a model. Each voice gets its own MIDI channel. The plugin's
   "Kanalregister" then plays that voice on its own stops, which is how the voices are orchestrated on
   Rysum's single manual.
3. Notes outside the organ's 41 keys (C to a'', with a short octave) are moved by octaves into its compass,
   and the tool reports how many. `"fold": false` drops them instead.
