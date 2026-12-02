#pragma once

#include "Hexboard.h"
#include "PluginProcessor.h"

#include <deque>
#include <juce_audio_devices/juce_audio_devices.h>

namespace rysum
{
/** The Hex-Tastatur's link to an isomorphic controller (owned by the processor, works on the message
    thread). It opens the controller's MIDI output itself (juce::MidiOutput: the plugin has no MIDI output
    to the host), and sends what the page shows:
    - Lumatone: every key's note and channel (SysEx CMD 00h) and LED colour (CMD 01h), one message at a
      time, each after the Lumatone's answer (read from the plugin's MIDI input); without answers slowly.
      The keys then send the notes of their hexes, so nothing has to be translated on the way in.
    - LinnStrument: User Firmware Mode (NRPN 245) and every cell's colour (CC 20 / 21 / 22); its cells then
      send column / row, which the processor turns into the notes of their hexes (hexLinnMap).
    After the first transfer only what changed is sent again (with "nachsenden": when the layout or the
    tuning changes). */
class HexLink : private juce::Timer
{
public:
    explicit HexLink(RysumProcessor &);
    ~HexLink() override;

    /** the MIDI outputs there are now */
    static juce::StringArray outputNames();
    /** the settings (device, port) changed: open the port again and send everything */
    void settingsChanged();
    /** send everything now (the button "Senden") */
    void sendNow();
    hex::Device device() const
    {
        return dev;
    }
    juce::String portName() const
    {
        return openName;
    }
    bool portOpen() const
    {
        return out != nullptr || sink != nullptr;
    }
    /** a line for the page (translated) */
    juce::String status() const;
    /** messages waiting to be sent */
    int pending() const
    {
        return (int)queue.size();
    }

    /** one key / cell of a controller: where it is, what it plays, how it is lit */
    struct Key
    {
        int a = 0, b = 0;    // Lumatone: board 1..5, key 0..55 - LinnStrument: column 1..25, row 0..7
        int note = -1;       // -1 = outside the MIDI range (the key does nothing)
        int channel = 1;     // 1..16 (keys with the same note on different channels)
        bool sounds = false; // the organ plays this note in the tuning now
        bool tonic = false;  // the marked degree (red on the LinnStrument)
        hex::Rgb screen;     // the colour on the page
    };
    /** (the snapshot tool) a controller without a port: what would be sent goes to the sink; pump() runs
        the queue at a given time (ms) instead of the timer */
    void attachForTest(hex::Device d, std::function<void(const juce::MidiMessage &)> s)
    {
        stopTimer();
        closePort();
        dev = d;
        sink = std::move(s);
        openName = "test";
        proc.hexListen.store(d == hex::Device::lumatone);
        plan(true);
    }
    void detachForTest()
    {
        closePort();
        sink = nullptr;
        dev = hex::Device::none;
        startTimer(10);
    }
    void pumpForTest(double nowMs)
    {
        pump(nowMs);
    }
    bool blindForTest() const
    {
        return blind;
    }
    /** (pure, for the tests) the keys of a controller for a layout and the tuning's notes */
    static std::vector<Key> planKeys(hex::Device, const hex::Layout &, const RysumProcessor::HexNotes &);
    /** the LED colour of a key (silent keys dim) */
    static hex::Rgb keyLed(const Key &);
    /** the messages that bring a controller from `before` (empty = unknown: everything) to `now` */
    static std::vector<juce::MidiMessage> messagesFor(hex::Device, const std::vector<Key> &before,
                                                      const std::vector<Key> &now);

private:
    void timerCallback() override;
    void openPort();
    void closePort();
    void plan(bool everything);
    void pump(double now);
    void send(const juce::MidiMessage &);
    std::function<void(const juce::MidiMessage &)> sink; // (tests: instead of the port)

    RysumProcessor &proc;
    hex::Device dev = hex::Device::none;
    std::unique_ptr<juce::MidiOutput> out;
    juce::String openName, problem;
    std::vector<Key> sent; // what the controller has now
    struct Item
    {
        juce::MidiMessage msg;
        bool ack = false; // wait for the Lumatone's answer
        int tries = 0;
    };
    std::deque<Item> queue;
    int total = 0, done = 0;
    bool waiting = false, blind = false, linnUf = false;
    int answers = 0, timeouts = 0;
    double waitStart = 0.0, nextSend = 0.0, nextPlan = 0.0, nextScan = 0.0;
};
} // namespace rysum
