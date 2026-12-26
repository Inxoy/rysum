#pragma once

#include "Recorder.h"

// ===========================================================================
// A film of a recording: the notes play the organ again while a camera moves through the 3D Saal, and out comes a
// finished .mp4. Drawing it takes much longer than playing it and wants an organ and a view of its own, so another
// program does it (RysumVideo, beside this one; tools/video), started and watched from here: this one goes on playing.
// It reads a job, a JSON file in a folder of its own among the temporary ones:
//   recording (folder), state (file: how the organ is set), wav (the recorded sound at 48 kHz, else played anew), part,
//   controls, output (binaural | stereo), camera (konzert | ruhig | rundgang | nah | platz), look (photo | print |
//   field), room (a built-in room's name, empty: as set), size (1920x1080), fps, title, samples, parent (process), out
// ===========================================================================
namespace rysum
{
struct FilmSpec
{
    enum Sound
    {
        headphones = 0, // played anew, binaural
        speakers,       // played anew, stereo
        recorded        // as it was recorded
    };
    int sound = headphones;
    bool then = false;    // the organ as it was when the recording began, else as it is set now
    juce::String camera = "konzert", look = "photo", room, title;
    int width = 1920, height = 1080, fps = 24;
    bool part = true;     // only the part chosen
};

class RecordFilm : private juce::Timer
{
  public:
    explicit RecordFilm(RysumProcessor &p);
    ~RecordFilm() override;

    /** the program that draws; not there: juce::File() */
    static juce::File tool();
    /** message thread. false: error says why (nothing has begun then) */
    bool start(const Recording &r, const FilmSpec &spec, const juce::File &out, juce::String &error);
    void cancel();
    bool busy() const { return job != nullptr; }
    float progress() const;
    /** seconds that are left, by how fast it went so far; < 0: too early to say */
    double secondsLeft() const;
    std::function<void(bool ok, const juce::String &message)> done;
    /** the last one that was finished, until the next begins */
    juce::File last;

  private:
    void timerCallback() override;
    struct Job;
    RysumProcessor &proc;
    std::unique_ptr<Job> job;
};
} // namespace rysum
