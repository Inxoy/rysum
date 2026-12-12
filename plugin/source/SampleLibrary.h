#pragma once

#include "Common.h"
#include "Waveguide.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <memory>
#include <vector>

namespace rysum
{
/** one mono sample in memory */
struct Sample
{
    std::vector<float> data;
    double sampleRate = kSampleFileRate;
    int size() const noexcept
    {
        return (int)data.size();
    }
};

/** what the hybrid playback needs of one pipe, made from rysum_model.json when the library loads
    (scripts/analyse_pipe_model.py; the physical modelling, phase 3). All at the recording's rate,
    the noises read at the pipe's own speed so they move with its pitch. */
struct PipeModel
{
    std::shared_ptr<const Sample> attackTone; // the attack without its noise: the tracked partials
                                              // from the file start to ~120 ms past the attack end
    std::vector<float> chiff; // the attack's noise from its fitted bands, from the onset on, at the
                              // recording's level (it ends with the attack tone)
    std::vector<float> air;   // a seamless loop with the steady breath's spectrum, unit RMS
    std::vector<float> puff;  // a seamless loop with the release's spectrum, unit RMS
    float pulseDepth = 0.0f;  // how much the breath pulses at f0 in the recording
    float puffGain = 1.0f;    // the puff's strength from the measured release (1 = average)
    int toneEnd = 0;          // where the attack tone hands over to the recording (fully)
    WaveguideParams wg;       // the built pipe (Quelle = Modell; scripts/fit_pipe_waveguide.py)
    static constexpr int kHandOver = 960; // over the last 20 ms
};

/** one pipe of one stop, as described by rysum_samples.json */
struct Pipe
{
    std::shared_ptr<const Sample> sample;
    std::shared_ptr<const PipeModel> model; // the hybrid model (null without rysum_model.json)
    int onset = 0, attackEnd = 0, release = 0, loopStart = -1, loopEnd = -1;

    // Native pitch transposition, excluding sample-rate conversion.
    double nativePitchRatio = 1.0;
    double rawReferenceHz = 0.0;
    double calibrationRatio = 1.0; // nominal pitch / checked raw sample frequency

    bool valid = false;
    bool substituted = false;
    int substituteFrom = -1; // key index of the source pipe

    // info for the "Pfeifen" view
    int midi = 0;
    float levelDb = -100.0f, loopNcc = 0.0f;
    double nominalHz = 0, measuredHz = 0, cents = 0;
    bool hasCents = false;
    juce::String file, source, monoMethod;
    double sourceTime = 0;
    juce::StringArray flags;
    int takes = 1;

    bool hasLoop() const noexcept
    {
        return loopStart >= 0 && loopEnd > loopStart + 64;
    }
};

struct NoiseSample
{
    std::shared_ptr<const Sample> sample;
    juce::String kind;
    float peakDb = 0;
    float norm = 1.0f; // gain that brings the sample to a -6 dBFS peak (effects use it, the console
                       // clicks don't)
    float level = 1.0f; // console clicks: gain that brings an outlier back to within 6 dB of its kind's
                        // median peak (1 for the rest; see tidyClicks)
};

class SampleLibrary
{
public:
    std::array<std::array<Pipe, kNumKeys>, kNumStops> pipes;
    std::vector<NoiseSample> clicksDown, clicksUp, clicksOther, stopPulls;
    std::vector<NoiseSample> custom; // own sounds from noise/eigene (screws, clanks, ...)
    // the key clicks struck anew from their modal fits (rysum_model.json "noises"): a few variants
    // of every well-fitted recorded click, each with its modes a little detuned and its own pulse
    std::vector<NoiseSample> modelClicksDown, modelClicksUp, modelClicksOther;
    int modelPipes = 0; // pipes with a hybrid model
    std::vector<std::shared_ptr<const Sample>> wind;
    /** impulse responses measured in the room ("irs" in rysum_samples.json); the first is the
        default for a new instance */
    struct BuiltinIr
    {
        juce::String name;
        juce::File file;
    };
    std::vector<BuiltinIr> irs;
    juce::File folder;
    juce::StringArray warnings;
    int loadedPipes = 0, substitutedPipes = 0;

    /** Loads rysum_samples.json and all WAVs from 'folder'. Returns nullptr and fills
        'error' when the folder can't be used. Runs on a background thread. */
    static std::unique_ptr<SampleLibrary> load(const juce::File &folder, juce::String &error,
                                               std::function<bool()> shouldExit = {});

    /** typical places where the samples folder may live */
    static juce::Array<juce::File> candidateFolders();
    /** folder for own sounds: <sample-library>/noise/eigene */
    static juce::File customFolder(const juce::File &sampleFolder)
    {
        return sampleFolder.getChildFile("noise").getChildFile("eigene");
    }

    /** reads all audio files of the own-sounds folder (mono, trimmed, peak-normalised) */
    static std::vector<NoiseSample> loadCustom(const juce::File &sampleFolder,
                                               std::function<bool()> shouldExit = {});
    /** the same from any folder (with its subfolders) */
    static std::vector<NoiseSample> loadCustomDir(const juce::File &dir,
                                                  std::function<bool()> shouldExit = {});

    /** reads rysum_model.json next to rysum_samples.json (if there is one) and builds the pipes'
        models and the modal clicks; 'read' loads a mono WAV of the library (PipeModel.cpp) */
    void loadModel(const std::function<std::shared_ptr<const Sample>(const juce::File &)> &read,
                   const std::function<bool()> &shouldExit);

    static bool looksLikeSampleFolder(const juce::File &f)
    {
        // (a folder, or the packed archive standing for it: "<folder>.rysum")
        return f.getChildFile("rysum_samples.json").existsAsFile() ||
               juce::File(f.getFullPathName() + ".rysum").existsAsFile();
    }
};
} // namespace rysum
