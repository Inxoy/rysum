#pragma once
#include "OrganEngine.h"
#include <juce_audio_processors/juce_audio_processors.h>

// ===========================================================================
// Takes: a performance in the plugin recorded as what it is made of, not as a picture. Block by block: the
// parameters that changed, the MIDI the engine played, the player's walk, look and hands (the engine's latched
// PlayerIn), the acts its hands did (grab, throw, knock, clap, arrange), and at the start the world the pipes fly
// in. A replay gives every block back on the same grid of samples: the pipes fly exactly as they flew, and every
// half second a fingerprint of all bodies shows that they did.
//
// File (.rysumtake): "RYSUMTAKE1\n", u32 length + a JSON header (readable: duration, sample rate, the parameter IDs,
// the acts with their times), u32 length + the plugin's state when recording began, then chunks to the end:
// u8 type, u32 length, payload. 'W' the world (OrganEngine::World as it is: a take belongs to the build layout
// that recorded it, the header says the sizes), 'B' a block, 'K' a keyframe (bodies' places and the fingerprint).
// ===========================================================================
namespace rysum
{
/** a parameter as a take sees it: its ID, the parameter, and the value the audio thread reads */
struct TakeParam
{
    juce::String id;
    juce::RangedAudioParameter *param = nullptr;
    std::atomic<float> *raw = nullptr; // (the APVTS value; nullptr: the normalised value is used)
    float read() const noexcept { return raw != nullptr ? raw->load() : param->getValue(); }
};

/** Records a take. Made and finished on the message thread; begin/beginBlock/midi/endBlock on the audio thread
    (no locks, no allocation: chunks go through a ring the writer thread empties into a file). */
class TakeRecorder : private juce::Thread
{
  public:
    TakeRecorder(const juce::File &target, const juce::MemoryBlock &state, double sampleRate,
                 std::vector<TakeParam> params, const juce::String &roomName);
    ~TakeRecorder() override;

    // ---- audio thread
    void beginBlock(OrganEngine &engine, int numSamples) noexcept;
    void midi(const juce::MidiBuffer &m) noexcept;
    void endBlock(OrganEngine &engine) noexcept;

    // ---- message thread
    /** after the audio thread stopped calling: writes the file. Returns false (and why) if it could not. */
    bool finish(juce::String &error);
    double seconds() const noexcept { return (double)samples.load() / sr; }
    bool lost() const noexcept { return overflow.load(); }
    const juce::File &file() const noexcept { return target; }

  private:
    void run() override;
    void drain();
    void put(const void *d, size_t n) noexcept;
    template <typename T> void put(const T &v) noexcept { put(&v, sizeof(T)); }
    void commit(uint8_t type) noexcept;

    juce::File target, temp;
    juce::MemoryBlock state;
    double sr;
    std::vector<TakeParam> params;
    std::vector<float> last; // the values as the take has them
    juce::String room;
    juce::String created;

    // the chunk being built (audio thread), the ring to the writer
    std::vector<uint8_t> chunk;
    size_t used = 0;
    bool full = false;
    std::vector<uint8_t> ring;
    juce::AbstractFifo fifo;
    std::atomic<bool> overflow{false};
    std::atomic<int64_t> samples{0};
    int64_t nextKey = 0, keyEvery = 0;
    int blockN = 0, blocks = 0;
    bool started = false, havePlin = false;
    OrganEngine::PlayerIn lastPlin;
    std::unique_ptr<OrganEngine::World> world; // (scratch: the world, and the keyframes' bodies)

    // writer thread
    std::unique_ptr<juce::FileOutputStream> out;
    // (what the header lists: the acts, the notes)
    juce::Array<juce::var> actList;
    int noteCount = 0, keyCount = 0;
    std::vector<uint8_t> parseBuf;
    int64_t parsedSamples = 0;
    void summarise(const uint8_t *d, size_t n);
};

/** A take read back: the header, the state it began in, the world, and every block with its inputs in full
    (the player's inputs as they were in it, not only where they changed). */
struct Take
{
    struct Act
    {
        int act = 0, stop = -1, key = -1;
        float vx = 0, vy = 0, vz = 0, amount = 1;
        std::vector<OrganEngine::TapGo> gos;
    };
    struct Block
    {
        int n = 0;
        int64_t start = 0; // samples from the take's start
        OrganEngine::PlayerIn plin;
        std::vector<std::pair<int, float>> params; // (index into ids, value)
        juce::MidiBuffer midi;
        std::vector<Act> acts;
    };
    struct Key
    {
        int64_t end = 0; // after this many samples
        uint64_t hash = 0;
        struct Body
        {
            int s, k;
            float x, y, z, vx, vy, vz;
        };
        std::vector<Body> bodies;
    };
    juce::var header;
    double sampleRate = 48000.0;
    int64_t samples = 0;
    juce::MemoryBlock state;
    std::unique_ptr<OrganEngine::World> world;
    juce::StringArray ids;
    std::vector<Block> blocks;
    std::vector<Key> keys;
    int maxBlock = 0;

    bool load(const juce::File &f, juce::String &error);
    double seconds() const { return (double)samples / sampleRate; }
    /** the block that plays the sample t (clamped) */
    int blockAt(int64_t t) const;
};

/** Plays a take into a processor, block by block (RysumVideo; the test). The processor calls blockStart and
    midi from its processBlock while this is set as its takePlayer. */
class TakePlayer
{
  public:
    TakePlayer(const Take &t, juce::AudioProcessor &proc, std::function<std::atomic<float> *(const juce::String &)> rawFor);
    /** the parameters of every block up to and including b, as the take began (before the settle) */
    void applyBaseline();
    /** before processBlock of block b: its parameter changes (message thread, through the parameters) */
    void prepareBlock(int b);
    /** past the end: the last inputs held, nothing new */
    void hold() { holding = true; }

    // ---- from processBlock
    void blockStart(OrganEngine &engine) noexcept;
    void midi(juce::MidiBuffer &m) noexcept;
    /** after processBlock: the keyframe check (when the block ends one). Returns false on a mismatch. */
    bool blockEnd(const OrganEngine &engine);

    /** keyframes compared and the first one that differed (-1: none) */
    int compared = 0, firstBad = -1;
    bool checkKeys = true;
    int current = -1;

  private:
    const Take &take;
    juce::AudioProcessor &proc;
    struct P
    {
        juce::RangedAudioParameter *param = nullptr;
        std::atomic<float> *raw = nullptr;
    };
    std::vector<P> map;
    size_t nextKey = 0;
    bool holding = false;
    void set(int index, float v);
};
} // namespace rysum
