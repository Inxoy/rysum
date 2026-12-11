#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <atomic>
#include <memory>

namespace rysum
{
// ===========================================================================
/** Plugins on the live input (the standalone app): up to four VST3 effects in a row - a guitar amp
    simulation, then a feedback canceller, say. The input (guitar, microphone) runs through them before it
    sounds in the room, and before it goes to the listeners of a concert.

    Threads: loading, unloading, editors and the state are the message thread's; process() is the audio
    thread's. A slot's plugin is swapped under a spin lock that the audio thread only tries: in the one
    block it is busy, the input passes unprocessed. */
class PluginChain : public juce::ChangeBroadcaster
{
public:
    static constexpr int kSlots = 4;

    PluginChain();
    ~PluginChain() override;

    /** built with VST3 hosting (the instrument; not the effect or the listener) */
    static bool available() noexcept;

    // --- audio thread (prepare: also the message thread)
    void prepare(double sampleRate, int maxBlock);
    /** the input, stereo, in place */
    void process(float *l, float *r, int n) noexcept;

    // --- message thread
    /** loads a plugin (a .vst3 file or bundle) into a slot; its state, if given, is restored */
    bool load(int slot, const juce::String &file, juce::String &error, const juce::MemoryBlock *state = nullptr);
    void unload(int slot);
    void setBypassed(int slot, bool bypassed);
    bool isBypassed(int slot) const;
    bool isLoaded(int slot) const;
    /** a plugin saved with the project that could not be loaded here */
    bool isMissing(int slot) const;
    juce::String nameOf(int slot) const;
    /** "Amp -> Canceller", or empty */
    juce::String summary() const;
    /** the latency of the plugins switched on, in samples */
    int latencySamples() const;
    double sampleRate() const noexcept { return sr; }
    /** the plugin's own window (its editor; a generic one if it has none) */
    void showEditor(int slot);
    bool empty() const;

    /** "PLUGINS": a SLOT per used slot (file, name, bypass, the plugin's state) */
    juce::ValueTree getState() const;
    void setState(const juce::ValueTree &t);

    /** the .vst3 plugins in the usual folders (Common Files\VST3 and the like) */
    static juce::StringArray findInstalled();

private:
    struct Slot
    {
        std::unique_ptr<juce::AudioPluginInstance> inst;
        juce::String file, name;
        juce::MemoryBlock missingState; // (not found: kept, so saving the project again keeps it)
        bool missing = false;
        int mainIn = 0, mainOut = 0, channels = 0;
        std::atomic<bool> bypass{false};
    };
    class EditorWindow;

    void swapIn(int slot, std::unique_ptr<juce::AudioPluginInstance> inst);
    void closeEditor(int slot);

    static constexpr int kMaxChannels = 32;
    std::array<Slot, kSlots> slots;
    std::unique_ptr<juce::AudioPluginFormat> format; // (VST3; null without hosting)
    juce::SpinLock swapLock;
    std::atomic<bool> anyLoaded{false};
    double sr = 48000.0;
    int block = 512;
    juce::AudioBuffer<float> work;
    juce::MidiBuffer midi;
    // (declared after the slots: the editors go before their plugins)
    std::array<std::unique_ptr<juce::DocumentWindow>, kSlots> editors;
};
} // namespace rysum
