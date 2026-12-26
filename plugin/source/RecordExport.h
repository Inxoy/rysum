#pragma once

#include "Recorder.h"

// ===========================================================================
// What a recording becomes outside: WAV (16, 24 bit, 32-bit float), MP3 (the encoder that comes with Windows, through
// Media Foundation - nothing is brought along or downloaded), a standard MIDI file. The sound is either the recorded
// one or the notes played again by a second organ that is never heard: the same instrument with the settings of now
// (or of then), as fast as the computer can.
// ===========================================================================
namespace rysum
{
struct SpeakerLayout;

juce::AudioFormatReader *openWav(const juce::File &f); // nullptr: not there or not readable
/** channels of a file: mono, stereo, or numbered ones without a loudspeaker meaning (AmbiX, layouts) */
juce::AudioChannelSet wavLayout(int channels);

/** a file read at another speed (ratio = its frames per frame asked for) with a windowed sinc: any place, any order.
    Below the file's rate the kernel is wider, so nothing folds back. ratio 1: the samples themselves. */
class RateReader
{
  public:
    RateReader(juce::AudioFormatReader &r, double ratio);
    /** frames pos .. pos + n - 1 (at the new rate; before the start and after the end: silence) */
    void read(int64_t pos, int n, juce::AudioBuffer<float> &out);

  private:
    juce::AudioFormatReader &reader;
    double ratio;
    float cut = 1.0f;
    int half = 0;
    std::vector<float> table;
    juce::AudioBuffer<float> in;
    static constexpr int kZeros = 32, kSteps = 512;
};

/** per channel its share in left and right: stereo as it is, AmbiX as two cardioids to the sides, loudspeakers panned
    by where they stand */
std::vector<std::pair<float, float>> stereoMatrix(RecFormat f, int channels, const juce::String &speakersJson);

struct ExportSpec
{
    enum Kind
    {
        wav = 0,
        mp3,
        midi
    };
    int kind = wav;
    int bits = 24;       // 16, 24, 32 (float)
    int kbps = 256;      // MP3: 128, 192, 256, 320
    double rate = 0.0;   // 0: the recording's (MP3: the nearest it can)
    bool replay = false; // the notes played again instead of the recorded sound
    bool then = false;   // ... with the settings the recording began with
    bool controls = false;
    bool normalise = false; // to -1 dB
    bool part = true;       // only the part chosen
};

/** Windows' MP3 encoder is there (some editions of Windows and other systems have none) */
bool mp3Available();

/** sound file -> WAV or MP3: the part [from, to) of its frames, mixed down where the format needs it, at the rate and
    depth asked for. note: what had to be done differently. Any thread. */
struct ConvertJob
{
    juce::File in, out;
    int64_t from = 0, to = 0; // to = 0: the end
    RecFormat format = RecFormat::stereo;
    juce::String speakers;
    ExportSpec spec;
    bool twoChannels = false;               // a WAV too: mixed down to stereo
    bool fadeIn = false, fadeOut = false; // a part cut out of the middle: 5 ms at its ends
};
bool convertSound(const ConvertJob &job, std::atomic<float> &progress, const std::atomic<bool> &cancel, juce::String &error,
                  juce::String &note);

/** the tracks as a standard MIDI file (type 1, 960 ticks per beat at the recording's tempo) */
bool writeMidiFile(const Recording &r, bool part, const juce::File &out, juce::String &error);

/** One export at a time, from the message thread; done() is called there. */
class RecordExporter : private juce::Timer
{
  public:
    explicit RecordExporter(RysumProcessor &p);
    ~RecordExporter() override;

    bool start(const Recording &r, const ExportSpec &spec, const juce::File &out, juce::String &error);
    void cancel();
    bool busy() const { return job != nullptr; }
    float progress() const;
    /** what it does now ("Orgel wird vorbereitet", "Orgel spielt", "wird geschrieben") */
    juce::String stage() const;
    std::function<void(bool ok, const juce::String &message)> done;

    /** the file name's end for a spec */
    static juce::String extension(const ExportSpec &s) { return s.kind == ExportSpec::mp3 ? ".mp3" : s.kind == ExportSpec::midi ? ".mid" : ".wav"; }

  private:
    void timerCallback() override;
    void finish(bool ok, const juce::String &message);
    struct Job;
    RysumProcessor &proc;
    std::unique_ptr<Job> job;
};
} // namespace rysum
