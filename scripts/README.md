# Repository utilities

Run the examples below from the repository root. Python dependencies are separate from the C++ plugin build. Sample-preparation commands write their outputs; they are not needed to compile or use the existing library.

| Script | Purpose / output |
|---|---|
| `rysum_preprocess.py` | Current preparation pipeline: `raw_unprocessed_files/` → `rysum-samples/`, including `rysum_samples.json` and analysis images |
| `process_oct30.py` | Measurements of 30 Oct 2026: `october30_samples/` → wind loop without the phone-like interference, best clap IRs (`rysum-samples/irs/`, built into the plugin), extra key clicks; updates `rysum_samples.json` (`--plots DIR` for analysis plots) |
| `declick_pipes.py` | Prototype: takes the recorded key-down / key-up clicks out of the pipe samples: each click (a spike above 2 kHz or a burst of prediction error) is rebuilt over the full band from the sound on both sides (least-squares AR interpolation), only around the onset and the key-up, never in the loop; lengths kept. Writes before / after / removed files, an A/B file and a report to `--out` (never into the library) |
| `declick_learned.py` | The declicker used for `samples_declicked/`: AR repair plus a learned deep filter (PyTorch) on the onset and key-up windows; `train`, `score`, `apply [--write-lib DIR]`. Never writes into the library |
| `declick_layers.py` | The successor, for the next library: takes the sound apart into tone (partials fitted per frame, passed on unchanged), breath and click, and turns down only what stands out of the breath on both sides; under the lowest partial (nothing but thump) down to the held sound's level; ticks inside the loops too. `--lib` is the recorded library, `--ref` the processed one whose gains, loops and metadata to keep and to guard against (key-down, key-up and loop of each pipe fall back to it where the new one measures louder), `--out` a new folder; four processes, about 5 minutes. `--bench N` tests every Nth pipe with a known truth. Never writes into `--lib` / `--ref`; its report is `declick_layers.json` in the new folder |
| `loudness_normalize.py` | Every pipe of a stop equally loud: measures the sustain with Zwicker loudness (ISO 532-1, via MOSQITO) and writes a copy of a library with each pipe at the median loudness of its stop (`--lib samples_declicked --out samples_declicked_loudnorm`; `--check` only measures). Run with `.venv/Scripts/python` |
| `model_to_library.py` | Brings the pipes' model (`rysum_model.json`, `model/`) from the recorded library to an evened-out one, so that Hybrid's attacks are as loud as the recording that follows: `model_to_library.py <recorded> <library>` (`--check` only measures). Writes 24 bit, which RysumPack takes |
| `analyse_pipe_model.py` | Hybrid analysis of the pipes (physical modelling, phase 2): tracks the partials, subtracts them and describes what is left – the attack as 24 Bark bands × 10 ms with its resonances, the steady breath (above 0.75 f0) and the rumble (below), how much the breath pulses at f0, the release puff – plus the partials' levels, beating, vibrato, onset times and overshoot. Checks tone + shaped noise against the sample and flags pipes. Writes `rysum_model.json` next to `rysum_samples.json` (`--stop ID`, `--wav DIR` for tone/residual files, `--out FILE`). Also writes each pipe's attack without its noise to `model/<stop>/<file>` (tracked with a two-period window, the recording itself before the onset, up to 120 ms past the attack end) for the plug-in's *Hybrid* source; `--attack-only` rewrites just these |
| `fit_pipe_waveguide.py` | Fits a jet-drive waveguide to every pipe of a flue rank (`--stop gedackt` stopped; `praestant`, `oktave4`, `oktave2` open; physical modelling, phase 4): the loss filter, the jet's delay, drive and offset, the loop loss, the turbulence and the mouth's direct sound, by differential evolution against the steady partial levels in `rysum_model.json`; then the bore delay by bisection to the measured pitch and the gain to the recording's level. Simulated with Numba, the same equations as the plug-in's `Waveguide.h`. Open pipes are fitted in the region where they speak their fundamental, each candidate tuned before it is scored; a pipe that does not speak on its pitch is retried from a fresh start. Adds `waveguide` per pipe (`--keys`, `--wav DIR` for the modelled tones). 2–20 s per pipe |
| `analyse_action_noises.py` | Modal fits of the key clicks and stop pulls: up to 8 damped modes (frequency, T60, level) standing out of the smoothed spectrum, struck by a pulse (rise, decay, octave spectrum), the balance fitted on third-octave levels; flags clicks that are hardly recorded, masked or badly fitted. Adds `noises` to `rysum_model.json` |
| `repair_splices.py` | Finds splices in the held sound of every pipe (a 2nd difference over 15× the RMS of the 100 ms around it – the measure of the RenderTest's click check; inside a loop such a join comes back on every pass) and bridges each by AR interpolation from both sides (`declick_pipes.repair`), 1–8 ms, until it stands out less than 6×. Report only by default; `--write --backup DIR` changes the files in place, originals first to DIR. Run on `samples_declicked_loudnorm` on 14 Dec 2026: 13 joins in 8 pipes (Gedackt c′, e′, c″, f♯; Praestant D, c♯, e; Oktave 4′ f♯′) |
| `analyse_sample_pitch.py` | Non-destructive final-WAV audit → `docs/in-progress/pitch-analysis/` |
| `test_analyse_sample_pitch.py`, `test_pitch_metadata.py` | Synthetic estimator checks and metadata/evidence validation |
| `make_photos.py` | Current image preparation → `plugin/resources/`; reads original photos from `_archive/newpics/` and `_archive/photos/` |
| `make_fabian.py` | Converts a supplied FABIAN SOFA file → `plugin/resources/fabian_hrir.bin` |
| `make_fell.py` | Builds modified Fell fonts from supplied source fonts; currently expects DejaVu donor fonts at Linux system paths |
| `note_isolation.py` | Legacy extraction experiment → ignored `scripts/output_notes/`; does not overwrite archived extraction sets |
| `register_processing_check.py` | Legacy spectrogram inspection; reads `_archive/output_notes_1/register1/` → `scripts/img/check1.png` |

Current sample preparation (rewrites the selected output library):

```sh
python scripts/rysum_preprocess.py --raw raw_unprocessed_files --out rysum-samples
```

Model analysis (needs NumPy, SciPy and SoundFile; about 15 minutes for all 287 pipes):

```sh
python scripts/analyse_pipe_model.py --samples rysum-samples
python scripts/analyse_action_noises.py --samples rysum-samples
```

Declicking again, on top of the shipped library (the old one is only read; the new folder is a drop-in for it):

```sh
python scripts/declick_layers.py --lib rysum-samples --ref samples_declicked_loudnorm --out samples_declicked2_loudnorm
python scripts/repair_splices.py --lib samples_declicked2_loudnorm --write --backup splice_backup
```

Pitch analysis and validation:

```sh
python -m pip install -r scripts/pitch-analysis-requirements.txt
python scripts/analyse_sample_pitch.py --samples rysum-samples --out docs/in-progress/pitch-analysis
PYTHONDONTWRITEBYTECODE=1 python -m unittest discover -s scripts -p 'test_*pitch*.py'
```

Sample preparation additionally needs SciPy, SoundFile, librosa and matplotlib. Image preparation needs Pillow and NumPy; FABIAN preparation needs h5py and NumPy; font preparation needs fontTools. None is installed automatically by CMake.

Photo preparation:

```sh
python scripts/make_photos.py \
  _archive/newpics/drive-download-20261030T145157Z-1-001 \
  plugin/resources _archive/photos
```

The default input/output paths for audio preprocessing, legacy inspection and pitch analysis are anchored to the repository location. Explicit relative command-line paths are relative to your current working directory.
