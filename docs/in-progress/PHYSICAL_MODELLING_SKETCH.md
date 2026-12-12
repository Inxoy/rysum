# Physical modelling for Rysum's pipes – a sketch

Status: idea / design sketch (2026-12-12). Nothing implemented yet.

Two ways to use the existing samples for physically modelled sound:

1. **Hybrid**: split every sample into a *tone* part and a *noise* part; the tone stays
   sampled, the speech (chiff), breath and noises become models driven by playing and wind.
2. **Full model**: a flue pipe as jet + resonator, its parameters fitted per pipe so that it
   sounds like the sample.

(1) is the recommended first step. It reuses everything that exists and costs little CPU. (2) can
grow out of it later, one stop at a time.

---

## What already exists (to build on, not duplicate)

| Where | What it does |
|---|---|
| `SampleLibrary.h` `Pipe` | `onset`, `attackEnd`, `release`, loop points, measured pitch per pipe |
| `OrganEngine.h` *Ansprache* (`attGain`, `attSharp`, `attIso`, `attRep`) | Scales/sharpens the **recorded** attack, repeats the chiff by re-reading it |
| `Voice` *Abriss* (`puff…`) | Release puff: band-passed noise at key-up |
| `NoiseSample`, `clickLevel`, `releaseClick`, `stopPull` | Action noises from recorded clicks (`tidyClicks` levels them) |
| `OrganLive.cpp` | Shared wind supply, starving, sympathetic pipes |
| `WindChaos.h` | Unstable wind (gusts) |
| `OrganModal.cpp`, `OrganBodies.cpp` | Modal synthesis (bells, knocks of flying pipes): a working modal-resonator bank |
| `vox/` | A small neural model running in real time (the Vox Humana) |

Most of the *controls* (Ansprache, Abriss, wind) exist already. What's missing is a sound
source behind them that isn't a frozen recording.

---

## 1. Hybrid: sampled tone + modelled noise

### 1.1 Offline analysis (a preprocessing step, like the pitch analysis)

Per pipe, from the sample:

1. **Partial tracking** over the whole sample (STFT, hop ~256 at 48 kHz, peaks near
   `k · f0`, using the measured `measuredHz`). For each partial *k*: frequency, an
   amplitude envelope, and the phase at the loop start.
   - *Steady state*: the mean level per partial, beating/vibrato (slow AM/FM) in the loop.
   - *Attack*: each partial's own onset time and rise. In a flue pipe the upper partials
     often speak first, or the octave overblows briefly. This is a big part of the speech.
2. **Residual** = sample − resynthesised partials (time-domain subtraction with the tracked
   phases). What remains is the chiff, breath and wind noise, and any recorded action noise.
3. **Describe the residual**, without storing it:
   - *Attack residual* (onset … attackEnd + ~50 ms): a spectral envelope over time (e.g. 24
     Bark bands × 10 ms frames), the peak level relative to the steady tone, and the
     **resonance peaks** (the chiff rings at the pipe's own partials, slightly detuned).
   - *Steady residual* (the loop): a stationary noise spectrum (24 bands) plus its
     modulation by the tone (breath noise is often pulsed at f0: measure the
     noise-envelope correlation with the waveform period).
   - *Release residual*: the band and level of the release puff (it replaces the
     guessed `puff…` values).
4. **Action noises**: cluster the `NoiseSample`s per kind (key-down, key-up, stop) and fit
   each with a small **modal model**: 4–8 damped modes (frequency, decay, level) plus an
   excitation (a contact pulse with a width and brightness). The code for this is in
   `OrganModal.cpp`.

Output: a JSON or binary sidecar per stop, next to `rysum_samples.json`, e.g.
`rysum_model.json`, read by `SampleLibrary`. It holds a few hundred numbers per pipe, which
is tiny compared with the samples.

Tool: a Python script in `scripts/` (numpy/scipy) for the analysis. Write a check like the
pitch analysis: resynthesise tone + modelled noise, compare with the sample (band levels,
attack time, spectral distance), and flag outliers.

### 1.2 Playback in the engine

Two layers per voice, both into the existing per-voice mix:

```
                 ┌────────────── tone: the sample as now (loop, pitch, Ansprache gain)
key / velocity ──┤                      − optionally with its own residual removed
wind pressure ───┤
                 └── noise model ─┬─ chiff: noise burst → bank of resonators at k·f0 (detuned),
                                  │         envelope + spectrum from the analysis,
                                  │         scaled by velocity / key speed / wind
                                  ├─ breath: stationary noise, band-shaped, AM at f0,
                                  │         level follows the wind (starving → more breath)
                                  └─ release puff: from the analysis instead of the guesses
```

- **Chiff**: white noise → 24-band shaper (or 3–4 biquads following the fitted envelope)
  → 4–8 resonators at the first partials, Q from the analysis. Every attack is new: random
  noise, and small random detuning of the resonators. Velocity (or key-down speed) scales
  level and brightness. This replaces "repeat the recorded chiff" (`attRep`) with
  "excite it again", so it never sounds the same twice.
- **Removing the recorded chiff from the tone**: two options.
  - (a) Crossfade the sample's attack with a *clean* attack resynthesised from the partials.
    Simple; the partials come from the analysis.
  - (b) Store a *de-chiffed* copy of the attack segment only (onset…attackEnd, typically
    50–300 ms), which is a small amount of extra memory.
  Then *Ansprache* (+12 dB chiff … soft swell) controls the model, not a gain on a fixed
  recording.
- **Breath**: tied to `OrganLive`'s wind. When the supply drops, breath rises and the
  tone loses partials. That is the physical behaviour, and it's audible.
- **Action noises**: the modal models play the clicks, struck by the key velocity and
  the time between key events. They replace re-reading `NoiseSample`s (or are layered with
  them at first). This should also make the key-click checks pass independently of the
  library.

### 1.3 Cost and order

- CPU: about 8 resonators + 1 noise generator + a few filters per sounding voice, and only
  during the attack and release. The breath is one filtered noise per voice, or one per
  wind chest, shared. This is well below the width taps.
- Steps:
  1. Write the analysis script and run it on one stop; listen to tone vs. residual.
  2. Read the model sidecar in `SampleLibrary`; add the chiff model behind a switch
     (A/B against the recording).
  3. Breath tied to wind.
  4. Action noises as modal models.
  5. Render-test checks: every attack differs (but stays within N dB); the chiff
     spectrum matches the analysis; noise levels rise when the wind starves.

---

## 2. Full model: a flue pipe as jet + resonator

### 2.1 The physics (minimal version)

A flue pipe is a **jet** of air from the windway that swings across the **labium** (the
upper lip), driving an **air column** that feeds back on the jet:

```
  wind p(t) ──► jet velocity U = √(2p/ρ)
                     │
                     ▼
   jet delay τ = (mouth cut-up W) / (≈0.5·U)   ← jet travel time across the mouth
                     │
   jet deflection η(t) = G · v_ac(t − τ)        ← driven by the acoustic flow at the mouth
                     │
   nonlinearity: Q_in(t) = b·U · tanh((η(t) − y0)/b)   ← jet splitting at the labium (y0 = offset)
                     │
                     ▼
   air column: a digital waveguide (two delay lines, length L + end corrections),
               open or stopped end (Gedackt = reflection sign), losses as a low-pass in the loop,
               and the mouth as a radiating end
                     │
                     └─ v_ac(t) fed back to the jet
   + turbulence noise injected at the jet (level ∝ U, shaped), which gives the breath and the chiff
```

This is the classic jet-drive model (Fletcher & Rossing, *The Physics of Musical
Instruments*; Verge et al.; Coltman). In code it's a waveguide + a delay + a tanh + noise
per pipe. The attack (chiff, overblowing to the octave, a slow build-up) **emerges by
itself** from the loop instead of being recorded.

What it gives:
- Real response to **wind**: lower pressure → flatter and softer, then failing to speak.
  Half-drawn stops, a starving wind and gusts all become physical.
- **Voicing** controls: cut-up, offset y0 and the noise level are the voicer's
  parameters. This would make a new "Intonation" page possible.
- Coupling between pipes on one chest (shared p(t)) and in the room (mouth near mouth).

### 2.2 Fitting each pipe to its sample

Parameters per pipe (≈ 8–10): L (from the pitch), the end correction, the loop low-pass
(damping per partial), the open/stopped reflection, the jet gain G, the offset y0, the
cut-up (τ), the noise level and colour, and the radiation filter (a body/EQ curve).

Targets from the analysis in 1.1: the partial levels in the steady state, the attack
times per partial, the residual spectrum, and the pitch.

Procedure (offline):
1. **Initial guess** from the physics: L from f0, open/stopped from the stop (`kStopFootage`,
   stop 1 = Gedackt), and the damping from the partials' decay after release.
2. **Steady state**: fit the loop filter + G + y0 to the partial levels (the spectrum
   depends mostly on y0, the jet offset, which sets the even/odd balance). A
   gradient-free optimiser (CMA-ES / Nelder–Mead) over short renders (0.5 s), with a
   loss of log-spectral distance on the partials.
3. **Attack**: fit τ / the cut-up and the noise level to the partials' onset times and
   the chiff spectrum.
4. **Radiation EQ**: whatever remains between the model and the sample, as a smooth
   per-pipe EQ (8–12 bands). This absorbs the microphone and room colouring of the
   recording.
5. **Interpolate** across a rank: fit every ~3rd pipe, smooth the parameters along the
   keyboard (scaling is regular within a rank), and check the in-between pipes.

Better, later: a **differentiable** version (the waveguide in PyTorch/JAX) for gradient
fitting, or DDSP-style, where a small network predicts the parameters from (key,
velocity, wind). This is the "learned model" route, and `vox/` already shows how to run such
a network in real time.

### 2.3 In the engine

- A new voice source type next to the sample reader: `PipeModel` (waveguide state ~
  a few hundred floats; delay length up to ~2,000 samples for a 16' C at 48 kHz).
- It runs per sample (feedback loop, can't be block-vectorised across time), so it
  *vectorises across voices*: 8 pipes per AVX2 register in `Kernels`. For a
  full organ (~90 voices) this is in the same range as the pipe voices now. **Measure
  with RysumBench** (a `model3_dry` scenario) before deciding.
- Per stop: a switch *Sample / Hybrid / Modell*, so a stop can be compared and
  rolled back.
- Oversampling may be needed for the nonlinearity at high pipes (the tanh produces
  partials above Nyquist); 2× for the top octave(s) only.

### 2.4 Risks

- **Richness**: real pipes have irregularities (voicing, tuning slides, the pipe metal)
  that a 10-parameter model misses. A fully modelled stop can sound clean and generic.
  The radiation EQ and the noise help; the hybrid (1) doesn't have this risk at all.
- **Stability**: a feedback loop with a nonlinearity can squeal or not speak at extreme
  settings. Clamp the parameters, and test every pipe at minimum and maximum wind in the
  render test.
- **Effort**: fitting is the big part. Start with one simple rank (an open flute or a
  Gedackt), not a reed. Reeds need a different model (a beating reed instead of a jet).

---

## Recommendation / order

1. Hybrid analysis script + chiff model on one stop (A/B with the recording).
2. Breath tied to wind; action noises as modal models.
3. Then a full model for a single Gedackt rank as an experiment, measured in RysumBench
   and judged by listening against the samples.

## References

- N. H. Fletcher, T. D. Rossing: *The Physics of Musical Instruments*, ch. 16–17 (flue pipes, jet drive).
- M.-P. Verge, A. Hirschberg, R. Caussé: "Sound production in recorderlike instruments II: a simulation model", JASA 1997.
- J. W. Coltman: "Jet drive mechanisms in edge tones and organ pipes", JASA 1976.
- X. Serra, J. Smith: "Spectral Modeling Synthesis: a sound analysis/synthesis system based on a deterministic plus stochastic decomposition", CMJ 1990. This is the method behind the hybrid's split.
- J. Engel et al.: "DDSP: Differentiable Digital Signal Processing", ICLR 2020.
- J. O. Smith: *Physical Audio Signal Processing* (digital waveguides), online book.
