#pragma once

#include <functional>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include <map>

class RysumProcessor;

// ===========================================================================
// Aufnahme: what is played, recorded as notes and as sound at once - the same block gives both, so sample n of
// the sound file and time n of the notes are the same moment. A take (Take.h) keeps a performance to be flown again
// exactly, for films; a recording here is for music: the notes play the organ as it stands NOW (other stops, another
// room), can be put on a grid, played along to, and everything goes out as WAV, MP3 or MIDI (RecordExport.h).
//
// One folder per recording (Documents/Rysum/Aufnahmen/<name>; RYSUM_REC_DIR: elsewhere, for the tests):
//   Ton.wav           32-bit float, the channels that went out (over 4 GB it becomes RF64 by itself)
//   noten.bin         every MIDI message with its time in samples, appended while playing
//   aufnahme.json     the rest: rate, format, tempo, the part chosen, the tracks' names
//   zustand.bin       the plugin's state when the recording began
//   huelle.bin        the waveform as it is drawn (made again when it is missing)
// While recording, the sound file's header is brought up to date once a second: after a crash all but the last
// second is there, and the list shows the recording as rescued.
// ===========================================================================
namespace rysum
{
enum class RecFormat
{
    stereo = 0,
    binaural, // headphones, transaural, "Gelernter Raum": two finished channels
    ambix,    // ACN / SN3D
    speakers  // one channel per loudspeaker
};

struct RecEvent
{
    int64_t t = 0; // samples from the recording's start, at the recording's rate
    juce::MidiMessage m;
};

struct RecTrack
{
    juce::String name;
    bool on = true; // (off: kept, not played)
    std::vector<RecEvent> ev;
};

/** the waveform for the screen: the loudest sample up and down in every 256 frames, over all channels */
struct RecEnvelope
{
    static constexpr int kFrames = 256;
    juce::CriticalSection lock; // (writer or loader thread, message thread; never the audio thread)
    std::vector<int8_t> lo, hi;
    float peak = 0.0f; // of the whole recording, linear
    std::atomic<bool> complete{false};
    void add(const juce::AudioBuffer<float> &b, int n); // (frames follow each other)
    void finish();
    bool save(const juce::File &) const;
    bool load(const juce::File &);

  private:
    float curLo = 0.0f, curHi = 0.0f;
    int filled = 0;
};

struct Recording
{
    juce::File folder;
    double rate = 48000.0;
    int64_t samples = 0; // of sound
    int channels = 2;
    RecFormat format = RecFormat::stereo;
    juce::String speakers; // the loudspeaker layout (JSON), for the mixdown to two channels
    juce::Time created;
    double bpm = 120.0;
    int beatsPerBar = 4;
    int64_t from = 0, to = 0; // the part chosen; to = 0: up to the end
    double autoBeats = -1.0;  // where the Verlauf's own clock stood when it began; < 0: it did not run
    bool concert = false;     // recorded in a concert: the listeners' voices are not in it
    bool rescued = false;     // the program ended while it was being recorded
    std::vector<RecTrack> tracks;
    std::shared_ptr<RecEnvelope> envelope = std::make_shared<RecEnvelope>();

    juce::String name() const { return folder.getFileName(); }
    juce::File audioFile() const { return folder.getChildFile("Ton.wav"); }
    juce::File notesFile() const { return folder.getChildFile("noten.bin"); }
    juce::File metaFile() const { return folder.getChildFile("aufnahme.json"); }
    juce::File stateFile() const { return folder.getChildFile("zustand.bin"); }
    juce::File envelopeFile() const { return folder.getChildFile("huelle.bin"); }
    int64_t lastNote() const; // the last message's time
    int64_t length() const { return juce::jmax(samples, lastNote()); }
    int64_t end() const { return to > 0 ? juce::jmin(to, length()) : length(); }
    bool partChosen() const { return from > 0 || (to > 0 && to < length()); }
    int notes() const;
    double samplesPerBeat() const { return rate * 60.0 / juce::jmax(1.0, bpm); }

    bool saveMeta(bool running = false) const;
    bool saveNotes() const;
    /** reads a folder; false when it is no recording */
    static bool load(const juce::File &folder, Recording &out);
};

// ---- what is done to notes (RecordNotes in Recorder.cpp; no plugin needed)
/** a controller that is part of the playing (pedal, MPE slide, bend range ...), not of the registration */
bool isPlayingController(int cc) noexcept;
/** all tracks that are on, in one, in time; keep decides per message (nullptr: all) */
std::vector<RecEvent> mergedEvents(const Recording &r, const std::function<bool(const juce::MidiMessage &)> &keep = {});
/** what has to be sent at time t so that it sounds as if played from the start: the notes held there, pedals, bends */
std::vector<juce::MidiMessage> chaseEvents(const std::vector<RecEvent> &ev, int64_t t);
/** the part [a, b) with its start at 0: held notes begin at 0, those sounding at b end there */
std::vector<RecEvent> cutEvents(const std::vector<RecEvent> &ev, int64_t a, int64_t b);
/** every note still held at the end is let go at t */
void closeNotes(std::vector<RecEvent> &ev, int64_t t);
/** the notes that begin in [a, b) moved towards the grid (samples) by strength 0..1; their lengths stay */
int quantiseNotes(std::vector<RecEvent> &ev, double grid, float strength, int64_t a, int64_t b);
/** times at another sample rate */
void rescaleEvents(std::vector<RecEvent> &ev, double factor);

/** one pass of recording and / or playing: made on the message thread, run by the audio thread, which marks it done
    in its last block */
struct RecRun;

class Recorder : private juce::Timer
{
  public:
    explicit Recorder(RysumProcessor &);
    ~Recorder() override;

    enum class Start
    {
        now = 0,
        bar1,
        bar2,
        firstKey,
        host
    };
    enum class State
    {
        idle = 0,
        waiting, // for the first key or the host
        counting,
        recording,
        playing
    };

    // ---- message thread: the recordings
    static juce::File folder();
    /** reads the folder again */
    void refresh();
    const std::vector<std::shared_ptr<Recording>> &list()
    {
        if (!listRead)
            refresh();
        return recs;
    }
    std::shared_ptr<Recording> current() const { return cur; }
    void select(std::shared_ptr<Recording> r);
    void selectByName(const juce::String &name);
    juce::String currentName() const { return cur != nullptr ? cur->name() : wantedName; }
    bool rename(std::shared_ptr<Recording> r, const juce::String &name, juce::String &error);
    /** to the recycle bin */
    bool remove(std::shared_ptr<Recording> r, juce::String &error);

    // ---- transport
    /** overdub: the chosen recording plays along through the organ; what comes out is a NEW recording with its
        tracks and one more (the old one stays as it is) */
    bool record(bool overdub, juce::String &error);
    bool play(juce::String &error);
    void stop();
    void toggle(); // the space bar
    void seek(int64_t sample); // (of the current recording)
    State state() const;
    bool busy() const { return state() != State::idle; }
    bool isRecording() const;
    bool isOverdub() const;
    int64_t position() const; // samples of the current recording; negative: counting in
    double recordedSeconds() const;
    /** the notes of the track being recorded, as far as they are written */
    void withLiveNotes(const std::function<void(const std::vector<RecEvent> &)> &f);
    /** the audio thread is alive (a device runs, the host calls) */
    bool audioRuns() const;
    double tempoNow() const { return bpmNow.load(); }
    /** the recording being made (for the page), else the current one */
    std::shared_ptr<Recording> shown() const;

    // ---- settings of the page
    Start startMode = Start::now;
    bool metronome = false;
    int beatsPerBar = 4;
    bool loop = false;
    bool playSound = false;    // play the recorded sound instead of the notes
    bool playControls = false; // the notes' controllers too that move the registration
    /** Played along to a recording: one hears it later than it is computed, and a key waits for its block - the new notes
        come that much too late and are written that much earlier. Milliseconds, or -1: as the audio device says (nothing
        where that is not known, in a host). */
    double overdubMs = -1.0;
    /** what it comes to now, in seconds (0 .. 1) */
    double overdubDelay() const;
    /** they changed while something plays: it goes on from where it is with the new ones */
    void settingsChanged();

    // ---- edits of the current recording (each one undo step)
    void setPart(int64_t from, int64_t to, bool undoStep = true);
    int quantise(double beats, float strength); // returns how many notes moved
    void setTrackOn(int track, bool on);
    void renameTrack(int track, const juce::String &name);
    void removeTrack(int track);
    bool canUndo() const { return !undoStack.empty(); }
    void undo();
    /** puts the organ as it was when the recording began */
    bool restoreState(juce::String &error);

    /** the last message for the page: what happened, and whether it is a failure */
    juce::String message;
    bool messageBad = false;
    void say(const juce::String &m, bool bad = false);
    /** counts up when the list, the recording or a setting changed */
    int version = 0;

    // ---- tests: below this much free space recording ends itself
    static std::atomic<int64_t> minFreeBytes;

    // ---- audio thread, in this order, from processBlock
    void prepare(double rate); // (also when nothing runs)
    void blockBegin(int numSamples, double hostBpm, bool hostPlaying, bool offline) noexcept;
    /** takes the live notes, then adds the played ones to midi (and shows them on the keyboard) */
    void blockMidi(juce::MidiBuffer &midi, juce::MidiKeyboardState &keys) noexcept;
    /** the finished output, without the listeners' voices */
    void blockCapture(const juce::AudioBuffer<float> &out, RecFormat format, int channels) noexcept;
    /** the recorded sound and the metronome on top, and on to the next block */
    void blockEnd(juce::AudioBuffer<float> &out, RecFormat format, int channels) noexcept;

  private:
    void timerCallback() override;
    std::shared_ptr<RecRun> makePlayback(const Recording &r, int64_t from, double rate, bool overdub);
    void launch(const std::shared_ptr<RecRun> &);
    /** ends the run; wait: until the audio thread has let go (it is taken from it after a while) */
    void endRun();
    void finishRun(); // writes what was recorded, message thread
    void pushUndo();
    void edited(bool notes = true); // saves, and what plays goes on with it
    void readEnvelope(const std::shared_ptr<Recording> &r);

    RysumProcessor &proc;
    std::vector<std::shared_ptr<Recording>> recs;
    bool listRead = false;
    std::shared_ptr<Recording> cur;
    juce::String wantedName; // (a project names a recording before the list is read)
    std::shared_ptr<RecRun> run;
    int64_t restPos = 0; // where it stands while nothing runs

    struct Undo
    {
        juce::File folder;
        std::vector<RecTrack> tracks;
        int64_t from, to;
    };
    std::vector<Undo> undoStack;
    juce::ThreadPool pool{1};

    // audio thread
    juce::SpinLock runLock; // held for a block; the message thread takes it to give or take a run
    bool locked = false;
    std::shared_ptr<RecRun> live; // (changed under runLock, on the message thread only)
    std::atomic<double> devRate{0.0};
    std::atomic<uint32_t> lastBlockMs{0};
    std::atomic<int> fmtNow{0}, chNow{2};
    std::atomic<bool> rateBroke{false};
    int blockN = 0;
    std::array<std::array<uint8_t, 128>, 16> held{};
    std::array<std::array<uint8_t, 128>, 16> ccNow{}; // 255: not seen
    std::array<int, 16> bendNow{}, pressNow{};
    juce::MidiBuffer added;
    bool offlineNow = false;
    std::atomic<double> bpmNow{120.0};
    // what the played notes have set and has to be let go when they stop
    std::array<std::array<bool, 128>, 16> sounding{};
    std::array<bool, 16> bent{}, pedalled{};
    bool anySounding = false;
    void track(const juce::MidiMessage &m) noexcept;
};
} // namespace rysum
