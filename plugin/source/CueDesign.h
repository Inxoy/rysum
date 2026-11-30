#pragma once

#include "Binaural.h"
#include "Common.h"
#include <array>
#include <memory>
#include <vector>

namespace rysum
{
/** "Gelernter Raum": a designed "HRTF" for two loudspeakers.

    The two loudspeakers are treated like the two ears of a synthetic HRTF set. Every direction gets
    one magnitude response per speaker, made only of cues that survive any listening position:

    - left / right: a plain level difference from the lateral component (at most +-lrDb between the
      speakers), no delay of any kind - both speakers get the same phase;
    - front / back (design "Blauert"): exaggerated directional bands (Blauert 1969/1974): in front
      more around 350 Hz and 3.8 kHz, behind more around 1 kHz and 11 kHz, the front a little
      brighter;
    - elevation: a broad pinna-like notch that moves with the elevation (5 kHz at -45 degrees up to
      12 kHz at +60 degrees), and a band around 8 kHz above about +45 degrees ("overhead").

    The spectral cues are the same in both speakers (only the level differs), so the two feeds of a
    direction differ by a gain alone: the same minimum phase, no time difference between them.
    'strength' scales the spectral cues (0 = a plain stereo decode, 1 = the design, 2 = exaggerated);
    the level difference stays.

    The design is sampled on an even grid (Fibonacci, ~2000 directions like FABIAN) and handed to the
    MagLS decoder builder as an ordinary HRIR set: the whole Ambisonics field then carries the code.
    The same parameters always give bit-identical filters. Learning depends on the code staying the
    same: every design has an id with a version (see designId), the Hoerschule logs it. */
struct CueParams
{
    enum Design
    {
        Blauert = 0,
        Kerbe,   // the elevation notch only
        Formant, // vowel-like formants per direction: F1 by elevation, F2 by front / back
        Datei,   // a design read from a JSON file
        kNumDesigns
    };
    int design = Blauert;
    float strength = 1.0f;  // 0..2: the spectral cues
    float lrDb = 12.0f;     // level difference between the speakers at the side (0..24 dB)
    float elevRange = 1.0f; // 0..2: how far the notch moves with the elevation
    float frontBack = 1.0f; // 0..2: the front / back cue's depth
};

/** a design from a file (design "Datei"):
    {
      "name": "Meine Kerbe", "version": 2,
      "lrDb": 12,                                        (optional: else the setting)
      "bands": [ { "hz": 3500, "octaves": 0.8, "db": 6,  (a bump, FWHM in octaves, dB at full weight)
                   "toward": { "az": 0, "el": 0 },       (where it is strongest)
                   "shape": "linear" | "cap", "focus": 1 } ],
                   (linear: weight = cos of the angle to 'toward', -1..1 (the opposite side gets the
                    inverse); cap: ((1 + cos) / 2) ^ focus, 0..1)
      "notch": { "hzLow": 5000, "hzHigh": 12000, "elLow": -45, "elHigh": 60, "db": 15, "octaves": 0.5 }
    }
    All "db" values are scaled by the strength. */
struct CueFileDesign
{
    struct Band
    {
        float hz = 1000.0f, octaves = 1.0f, db = 0.0f, az = 0.0f, el = 0.0f, focus = 1.0f;
        bool cap = false;
    };
    juce::String name;
    int version = 1;
    float lrDb = -1.0f; // < 0: the setting
    std::vector<Band> bands;
    bool notch = false;
    float notchLow = 5000.0f, notchHigh = 12000.0f, notchElLow = -45.0f, notchElHigh = 60.0f,
          notchDb = 15.0f, notchOct = 0.5f;

    static std::shared_ptr<const CueFileDesign> parse(const juce::String &json, juce::String &error);
    juce::String toJson() const;
};

struct CueDesign
{
    /** the version of the built-in designs' formulas: raised whenever they change, so logs taken with
     * an older code can be told apart */
    static constexpr int kVersion = 1;
    static const char *designName(int design) noexcept;
    /** e.g. "blauert-v1", "datei:Meine Kerbe-v2" */
    static juce::String designId(const CueParams &, const CueFileDesign *file);

    /** dB of one speaker (0 = left, 1 = right; -1 = the spectral cues alone, without the level
     * difference) for a sound from az / el (degrees, AmbiX: +az = left) at f Hz */
    static double dbAt(double f, float az, float el, int speaker, const CueParams &,
                       const CueFileDesign *file) noexcept;

    /** the fixed frequency grid (1/12 octave, 20 Hz .. 20 kHz) */
    static constexpr int kGrid = 120;
    static double gridHz(int i) noexcept
    {
        return 20.0 * std::pow(2.0, i / 12.0);
    }
    struct Mag
    {
        std::array<float, kGrid> l{}, r{}; // dB
    };
    static Mag magnitudes(float az, float el, const CueParams &, const CueFileDesign *file) noexcept;

    /** the design as an HRIR set: numDirs directions on a Fibonacci grid, minimum phase, the same
     * bulk delay in both speakers */
    static std::unique_ptr<HrirSet> buildHrirSet(const CueParams &, const CueFileDesign *file,
                                                 int numDirs = 2000, double rate = 48000.0,
                                                 int length = 256);
};
/** "Gelernter Raum": the late reverb, decoded apart, made unlike in the two speakers - each through
    its own short burst of decaying noise (20 ms, time constant 6 ms, unit energy; a fixed seed per side,
    so it is the same every time). Two independent noises: the two speakers' reverb is uncorrelated at
    all but the lowest frequencies, and keeps its level and (on average) its colour. The direct sound
    and the early reflections do not pass through it (they carry the code); the reverb carries the
    envelopment, which does not depend on where one sits. */
class TailDecorrelator
{
public:
    /** (message thread: the filters are loaded in the background by juce::dsp::Convolution) */
    void prepare(double sampleRate, int maxBlock)
    {
        juce::dsp::ProcessSpec spec{sampleRate, (juce::uint32)juce::jmax(1, maxBlock), 1};
        const int len = juce::jmax(32, (int)std::lround(0.02 * sampleRate));
        for (int s = 0; s < 2; ++s)
        {
            juce::AudioBuffer<float> h(1, len);
            juce::Random rng(0x52797375 + 7919 * s);
            double e = 0.0;
            for (int i = 0; i < len; ++i)
            {
                const float v = (2.0f * rng.nextFloat() - 1.0f) * std::exp(-(float)i / (0.006f * (float)sampleRate));
                h.setSample(0, i, v);
                e += (double)v * v;
            }
            h.applyGain((float)(1.0 / std::sqrt(juce::jmax(1e-12, e))));
            conv[(size_t)s].prepare(spec);
            conv[(size_t)s].loadImpulseResponse(std::move(h), sampleRate, juce::dsp::Convolution::Stereo::no,
                                                juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
        }
        maxN = juce::jmax(1, maxBlock);
        prepared = true;
    }
    void reset() noexcept
    {
        for (auto &c : conv)
            c.reset();
    }
    void process(float *l, float *r, int n) noexcept
    {
        if (!prepared || n <= 0 || n > maxN)
            return;
        float *ch[2]{l, r};
        for (int s = 0; s < 2; ++s)
        {
            juce::dsp::AudioBlock<float> b(&ch[s], 1, (size_t)n);
            conv[(size_t)s].process(juce::dsp::ProcessContextReplacing<float>(b));
        }
    }

private:
    std::array<juce::dsp::Convolution, 2> conv;
    int maxN = 0;
    bool prepared = false;
};
} // namespace rysum
