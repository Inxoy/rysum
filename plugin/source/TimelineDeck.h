#pragma once

#include "PluginProcessor.h"

namespace rysum
{
/** The page "Verlauf" of a Launch Control XL 3: what its faders, encoders and buttons do with the lanes, and what
    its screen and lights say about them. It knows nothing of MIDI (LaunchLink does); message thread.
      faders      the lanes of a bank of eight: held, a lane gives way; while recording it is written
      row 1       the clock: position, zoom, A, B, tempo, grid
      row 2       the chosen point: which, time, value, bend, shape, rate, depth
      row 3       the chosen lane: length, stretch, offset, loop
      buttons 1   the lanes: choose / mute (Mute/Select), arm / solo (Solo/Arm)
      buttons 2   point back, point on, set, delete, marker back, marker on, A-B, undo
    What is chosen is the same as on the page on screen (RysumProcessor::autoSel). */
class TimelineDeck
{
public:
    explicit TimelineDeck(RysumProcessor &p) : proc(p) {}
    static constexpr int kColumns = 8;

    /** what a control shows; level 0..1 = its light, rgb all 0 = the row's own colour */
    struct Look
    {
        juce::String title, name, value;
        float level = 0.0f;
        std::array<int, 3> rgb{};
        bool used = false;
    };
    /** a line for the screen after a button */
    struct Say
    {
        juce::String title, name, value;
    };
    Look fader(int column) const;
    Look encoder(int i) const; // 0..23
    Look button(int i) const;  // 0..15

    void faded(int column, int value); // (while it is not where the lane is, its Look says which way to go)
    void fingers(int column, bool on); // the device says a fader is touched / let go of
    void turned(int i, int delta, bool fine);
    Say pressed(int i);
    /** the two buttons beside the rows: lower = Mute/Select, else Solo/Arm */
    Say rowMode(bool lower);
    enum class Row { select, mute, arm, solo };
    Row row() const noexcept { return mode; }
    Say track(int direction); // the lane before / after
    void keep();              // called again and again: what a finger is on stays held
    void letGo();             // the page is left: no fader holds anything

    /** Play and Record, on every page */
    Say transport(bool record, bool shift);

    juce::String laneLine() const, clockLine() const; // the screen at rest

private:
    RysumProcessor &proc;
    Row mode = Row::select;
    struct Fader
    {
        double pos = -1.0; // where it was last (-1 = not known)
        bool caught = false, touched = false;
        juce::uint32 last = 0;
    };
    std::array<Fader, (size_t)kColumns> faders;
    struct Turn
    {
        double sum = 0.0;
        juce::uint32 last = 0;
    };
    std::array<Turn, 24> turns;
    int stepping = -1; // the encoder whose movement has its undo step
    juce::uint32 stepMs = 0;
    double scrubAt = 0.0;
    juce::uint32 scrubMs = 0;

    AutoSet &set() const { return proc.getAuto(); }
    int bank() const { return juce::jmax(0, proc.autoSel.lane) / kColumns; }
    int laneOf(int column) const;
    AutoLane *lane() const;    // the chosen one
    AutoPoint *point() const;  // ... and its chosen point
    double laneTime(const AutoLane &) const;
    int steps(int encoder, int delta, int each); // every "each" ticks one step
    void step(int encoder);                      // undo: one step for a movement
    void choose(int lane);
    void choosePoint(int direction);
    Say setPoint();
    Say sayPoint() const;
    double gridStep() const;
};
} // namespace rysum
