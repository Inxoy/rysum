#pragma once

#include "PluginProcessor.h"
#include "TimelineDeck.h"

#include <deque>
#include <juce_audio_devices/juce_audio_devices.h>

namespace rysum
{
/** The link to a Novation Launch Control XL 3 (owned by the processor, works on the message thread). It opens
    the device's DAW port itself (its second MIDI interface), switches its DAW mode on, and then:
    - every encoder, fader and button is a trigger of its own on each of sixteen pages (RysumProcessor::launchCode),
      assigned in the MIDI-Regler list like any other controller; the Page buttons change the page;
    - its screen says what a control does and the value in the parameter's own units, its lights how far up a
      parameter is and which switches are on;
    - the encoders are endless (relative), so they always go on from where the parameter is, also after a patch;
      with Shift they are ten times finer. A fader takes over when it passes the parameter's value;
    - a control with several parameters is a macro: it takes each of them along from where it is, all of them
      arriving at their ends together, so nothing jumps;
    - a button whose range has no width holds the parameters there while it is down and then gives back what was;
    - on a "stop page" everything belongs to one stop, chosen with the first row of buttons or Track;
    - Shift and a button go straight to one of the pages;
    - on a page for the Verlauf what is not assigned works the lanes over time (TimelineDeck), and Play and
      Record work its clock and its recording on every page (RysumProcessor::deckTransport may take them).
    After Novation's "Launch Control XL 3 programmer's reference guide", version 1.0. */
class LaunchLink : private juce::Timer, private juce::MidiInputCallback
{
public:
    explicit LaunchLink(RysumProcessor &);
    ~LaunchLink() override;

    enum class State { searching, busy, connected };
    State state() const noexcept { return now; }
    juce::String status() const; // (translated)
    int page() const noexcept { return pageNow; }
    void setPage(int p);

    /** the DAW port among these names (in or out), -1 = not there */
    static int findPort(const juce::StringArray &names);
    /** what the screen can show: ASCII, at most n characters */
    static juce::String plain(const juce::String &, int n);

    /** (tests) no ports: what would be sent goes to the sink, what the device sends comes in by receiveForTest,
        stepForTest is one tick */
    LaunchLink(RysumProcessor &, std::function<void(const juce::MidiMessage &)> sink);
    void receiveForTest(const juce::MidiMessage &m) { handle(m); }
    void stepForTest() { step(); }

private:
    static constexpr int kFaders = 8, kEncoders = 24, kN = RysumProcessor::kLaunchControls;
    static bool isFader(int i) noexcept { return i < kFaders; }
    static bool isEncoder(int i) noexcept { return i >= kFaders && i < kFaders + kEncoders; }
    static int ccOf(int i) noexcept { return 5 + i; }         // faders 5-12, encoders 13-36, buttons 37-52
    struct Control
    {
        std::vector<RysumProcessor::MidiMap> maps; // (of a stop page: already those of the chosen stop)
        std::vector<std::pair<int, float>> held;   // what a holding button gives back: parameter, value
        std::vector<int> buttons; // slots of the MIDI buttons
        int param = -1;          // the first one's parameter: what is shown
        RysumProcessor::MidiMap map;
        juce::String title, name;
        float shown = -9.0f;     // the parameter's value (normalised) the device knows
        float set = -9.0f;       // ... and as this control left it
        double pos = 0.0;        // an encoder's own place (0..1 of the range), finer than the parameter may be
        double pos2 = -1.0;      // where a fader was last (-1 = not known)
        bool caught = false;     // a fader has the parameter
        bool down = false;
        bool touched = false;    // a finger is on the fader
        bool deck = false;       // it works the Verlauf
        bool macro() const noexcept { return maps.size() > 1; }
        bool holds() const noexcept { return !maps.empty() && !maps[0].toggle && juce::exactlyEqual(maps[0].lo, maps[0].hi); }
    };
    /** sends on a thread of its own: Windows waits for each system exclusive message */
    struct Sender : juce::Thread
    {
        Sender() : juce::Thread("Rysum Launch Control") {}
        std::unique_ptr<juce::MidiOutput> out;
        std::deque<std::pair<int, juce::MidiMessage>> queue; // (key: a newer message takes an older one's place)
        juce::CriticalSection lock;
        void run() override;
    };

    void timerCallback() override;
    void handleIncomingMidiMessage(juce::MidiInput *, const juce::MidiMessage &) override;
    void open();
    void close();
    void begin();                 // DAW mode on, everything sent anew
    void step();
    void bind();
    void handle(const juce::MidiMessage &);
    void turned(int i, int delta);
    void faded(int i, int value);
    void pressed(int i, bool down);
    void setParam(int param, float norm, int holdMs = 300, bool newLane = true);
    void sweep(Control &, double from, double to); // a macro goes from one place to another (0..1)
    void letGo();                                  // everything held on this page
    void setStop(int s);
    int stopOfButton(int i) const;                 // a stop page: the stop this button chooses, else -1
    float paramNorm(int param) const;
    float seenNorm(int param) const; // ... or where its curve in the Verlauf has it now
    void fingers(int i, bool on);    // a fader is touched / let go of
    void showDeck(bool texts);       // the page "Verlauf": lights, and the texts of the screen
    void say(const TimelineDeck::Say &s) { overlay(s.title, s.name, s.value); }
    void follow();                // parameters that moved: screen texts, lights, encoders' places
    void light(int i);
    void home();                  // what the screen shows at rest
    void overlay(const juce::String &title, const juce::String &name, const juce::String &value);
    void showValue(int i, const juce::String &before = {});
    juce::String valueText(const Control &c, float norm) const;
    juce::String pageTitle() const;
    void send(int key, const juce::MidiMessage &, bool always = false);
    void sysex(int key, std::initializer_list<int> head, const juce::String &text = {}, bool always = false);

    RysumProcessor &proc;
    State now = State::searching;
    std::unique_ptr<juce::MidiInput> in;
    Sender sender;
    std::function<void(const juce::MidiMessage &)> sink;
    juce::CriticalSection inLock;
    std::vector<juce::MidiMessage> incoming, taken;
    std::map<int, juce::MemoryBlock> known; // what the device has been told, by key
    std::array<Control, (size_t)kN> controls;
    int pageNow = 0, boundVersion = -1, stopNow = kDisplayOrder[0];
    bool shift = false;
    TimelineDeck deck{proc};
    int ticks = 0;
    double nextScan = 0.0, againAt = 0.0;
    juce::String homeShown;
};
} // namespace rysum
