// Hex-Tastatur: the tuning as the hexagonal keyboard sees it, a LinnStrument's cells turned into notes,
// the page's settings in the project. (The layout maths and controller messages: Hexboard.h.)

#include "HexLink.h"
#include "PluginProcessor.h"
#include "libMTSClient.h"
#include <cstring>
#include <limits>

using rysum::hex::Rgb;

RysumProcessor::HexScale RysumProcessor::hexScale() const
{
    HexScale s;
    const int t = juce::roundToInt(apvts.getRawParameterValue("temperament")->load());
    if (t == kScalaTuning && scalaReady.load() && scala.size() > 0)
    {
        s.twelve = false;
        s.period = scala.size();
        s.periodCents = scala.cents.back();
        const int notesPerPeriod = scala.hasKbm && scala.mapSize > 0 ? scala.mapSize : scala.size();
        s.stepCents = s.periodCents / juce::jmax(1, notesPerPeriod);
        s.degreeRef = scala.middleNote;
        s.defaultRoot = scala.middleNote;
        return s;
    }
    if (t == rysum::kJustBohlenPierce || rysum::tuningStepCents(t) > 0.0)
    {
        // the step tunings: every MIDI note one step, a' (69) stays put
        s.twelve = false;
        s.degreeRef = s.defaultRoot = 69;
        if (t == rysum::kJustBohlenPierce || t == 17)
        {
            s.period = 13;
            s.periodCents = 1200.0 * std::log2(3.0);
        }
        else if (t == 14 || t == 15 || t == 16)
        {
            s.period = t == 14 ? 31 : (t == 15 ? 19 : 24);
            s.periodCents = 1200.0;
        }
        else
        {
            s.period = 0; // Carlos Alpha: no period
            s.periodCents = 0.0;
        }
        s.stepCents = t == rysum::kJustBohlenPierce ? 1200.0 * std::log2(3.0) / 13.0 : rysum::tuningStepCents(t);
        return s;
    }
    return s; // the twelve-note temperaments, MTS-ESP, an empty Scala selection
}

RysumProcessor::HexNotes RysumProcessor::hexNotes() const
{
    HexNotes out{};
    const int t = juce::roundToInt(apvts.getRawParameterValue("temperament")->load());
    const auto sc = hexScale();
    // the frequency of every note, as the engine plays it
    std::array<double, 128> hz{};
    if (t == kScalaTuning)
    {
        if (scalaReady.load())
            hz = scala.frequencies();
        else
            for (int n = 0; n < 128; ++n)
                hz[(size_t)n] = 440.0 * std::exp2((n - 69) / 12.0);
    }
    else if (t == kMtsTuning)
    {
        for (int n = 0; n < 128; ++n)
            hz[(size_t)n] = MTS_ShouldFilterNote(mts, (char)n, (signed char)0)
                                ? 0.0
                                : MTS_NoteToFrequency(mts, (char)n, (signed char)0);
    }
    if (t == kScalaTuning || t == kMtsTuning)
    {
        // as the engine (pipeForFreeNote): silent when the nearest pipe is more than two octaves away,
        // unless "Erweiterter Tonumfang" covers the note
        double lo = 1e9, hi = 0.0;
        for (const int k : rysum::kPhysKeys)
        {
            lo = juce::jmin(lo, rysum::meantoneHz(k));
            hi = juce::jmax(hi, rysum::meantoneHz(k));
        }
        for (int n = 0; n < 128; ++n)
        {
            const bool extended =
                extendedRange.load() && n >= rysum::kExtendedLowestMidiNote && n <= rysum::kExtendedHighestMidiNote;
            if (!extended && (hz[(size_t)n] < lo / 4.0 || hz[(size_t)n] > hi * 4.0))
                hz[(size_t)n] = 0.0;
        }
    }
    else
    {
        const auto &kt = tunings[(size_t)juce::jlimit(0, (int)tunings.size() - 1, t)];
        const double shift =
            t == 0 ? 1.0 : std::exp2(rysum::effectiveStimmtonCents(apvts.getRawParameterValue("pitch")->load()) / 1200.0);
        // the notes that sound: the organ's keys in the original tuning; the whole range between its
        // lowest and highest key when retuned (MIDI 24..108 with "Erweiterter Tonumfang")
        const bool extended = t != 0 && extendedRange.load();
        // (the step tunings: all 128 notes, as far as two octaves beyond the outermost pipes - the engine's rule)
        const bool stepped = t != 0 && rysum::steppedTuningCents(t, 69).has_value();
        const int first = stepped ? 0 : extended ? rysum::kExtendedLowestMidiNote : rysum::kPhysKeys.front();
        const int last = stepped ? 127 : extended ? rysum::kExtendedHighestMidiNote : rysum::kPhysKeys.back();
        double lo = 1e9, hi = 0.0;
        for (const int k : rysum::kPhysKeys)
        {
            lo = juce::jmin(lo, rysum::meantoneHz(k));
            hi = juce::jmax(hi, rysum::meantoneHz(k));
        }
        for (int n = 0; n < 128; ++n)
        {
            const bool sounds = n >= first && n <= last && (t != 0 || rysum::keyIndexForMidi(n) >= 0);
            if (!sounds)
                continue;
            const double f = rysum::keyboardTuningHz(kt, n);
            const bool inReach = !stepped || (f >= lo / 4.0 && f <= hi * 4.0) ||
                                 (extended && n >= rysum::kExtendedLowestMidiNote && n <= rysum::kExtendedHighestMidiNote);
            if (inReach)
                hz[(size_t)n] = f * shift;
        }
    }
    // a' of the tuning (for the colours and names: how far a note is from the twelve-tone note)
    double aRef = 440.0;
    if (t != kScalaTuning && t != kMtsTuning)
        aRef = rysum::keyboardTuningHz(tunings[(size_t)juce::jlimit(0, (int)tunings.size() - 1, t)], 69) *
               (t == 0 ? 1.0 : std::exp2(rysum::effectiveStimmtonCents(apvts.getRawParameterValue("pitch")->load()) / 1200.0));
    const auto &st = hexSettings;
    const bool ownColours = st.colourPeriod > 0 && st.colourPeriod == sc.period && (int)st.colours.size() == sc.period;
    // degree 0's pitch, for the cents within the period
    double refHz = 0.0;
    if (sc.degreeRef >= 0 && sc.degreeRef < 128)
        refHz = hz[(size_t)sc.degreeRef];
    for (int n = 0; n < 128; ++n)
    {
        auto &o = out[(size_t)n];
        o.hz = hz[(size_t)n] > 1.0 ? hz[(size_t)n] : 0.0;
        if (sc.period > 0)
        {
            int d = n - sc.degreeRef;
            bool mapped = true;
            if (t == kScalaTuning && scalaReady.load())
                mapped = scala.noteDegree(n, d);
            o.degree = mapped ? ((d % sc.period) + sc.period) % sc.period : -1;
        }
        const double cAbs = o.hz > 0.0 ? 1200.0 * std::log2(o.hz / aRef) : 0.0; // above a'
        o.aboveA = cAbs;
        if (sc.period > 0 && refHz > 0.0 && o.hz > 0.0 && sc.periodCents > 0.0)
        {
            const double c = 1200.0 * std::log2(o.hz / refHz);
            o.cents = c - sc.periodCents * std::floor(c / sc.periodCents + 1e-9);
        }
        else
            o.cents = cAbs;
    }
    // the colours: own ones per degree, else drawn from the pitch - from C with degree 0 marked, or (with a
    // chosen colour base note) as if the base note were C: the white / black pattern starts on it and the
    // degree nearest to it is marked
    const int base = st.colourBase;
    auto fromBase = [base](const HexNote &o)
    {
        const double c = o.aboveA + 900.0 - 100.0 * base;
        return c - 1200.0 * std::round(c / 1200.0);
    };
    int baseDegree = -1;
    if (base >= 0 && !sc.twelve && sc.period > 0)
    {
        double best = 1e9;
        for (const auto &o : out)
            if (o.hz > 0.0 && o.degree >= 0 && std::abs(fromBase(o)) < best)
            {
                best = std::abs(fromBase(o));
                baseDegree = o.degree;
            }
    }
    for (int n = 0; n < 128; ++n)
    {
        auto &o = out[(size_t)n];
        if (ownColours && o.degree >= 0)
        {
            o.colour = Rgb::fromHex(st.colours[(size_t)o.degree]);
            o.tonic = o.degree == 0;
        }
        else if (base < 0)
        {
            // the twelve-note tunings are coloured by the key (a meantone G# is still a black key)
            const double aboveC = sc.twelve ? (double)(n % 12) * 100.0 : o.aboveA + 900.0;
            o.tonic = o.degree == 0;
            o.colour = rysum::hex::autoColour(aboveC, o.tonic);
        }
        else if (sc.twelve)
        {
            o.tonic = n % 12 == base;
            o.colour = rysum::hex::autoColour((double)(((n - base) % 12 + 12) % 12) * 100.0, o.tonic);
        }
        else
        {
            o.tonic = sc.period > 0 ? o.degree >= 0 && o.degree == baseDegree : std::abs(fromBase(o)) < 0.5 * sc.stepCents;
            o.colour = rysum::hex::autoColour(o.aboveA + 900.0 - 100.0 * base, o.tonic);
        }
    }
    return out;
}

bool RysumProcessor::hexPresetActive() const
{
    const int t = juce::roundToInt(apvts.getRawParameterValue("temperament")->load());
    return hexSettings.presetName.isNotEmpty() && t == kScalaTuning && scalaReady.load() &&
           scala.description == hexSettings.presetName.replaceCharacters("\r\n", "  ").trim();
}

bool RysumProcessor::loadHexPreset(const rysum::hex::Preset &p)
{
    const auto file = p.file.fromLastOccurrenceOf("/", false, false).upToLastOccurrenceOf(".", false, false);
    if (!setScala(p.scl(), file + ".scl", p.kbm(), file + ".kbm"))
        return false;
    if (auto *t = apvts.getParameter("temperament"))
        t->setValueNotifyingHost(t->convertTo0to1((float)kScalaTuning));
    auto &s = hexSettings;
    s.rSteps = p.rSteps != 0 ? p.rSteps : 1;
    s.drSteps = p.drSteps != 0 ? p.drSteps : 1;
    // the centre degree on the hex in the middle (degree 0 is MIDI 60)
    int root = 60 + p.center;
    while (root > 127)
        root -= p.size();
    while (root < 0)
        root += p.size();
    s.root = juce::jlimit(0, 127, root);
    s.colourPeriod = p.size();
    s.colours = p.colours;
    s.names = p.names;
    s.presetName = p.name;
    s.labels = 0;
    return true;
}

rysum::hex::Layout RysumProcessor::hexLayout() const
{
    const auto sc = hexScale();
    rysum::hex::Layout l;
    const auto def = rysum::hex::defaultSteps(sc.stepCents);
    l.rSteps = hexSettings.rSteps != 0 ? hexSettings.rSteps : def[0];
    l.drSteps = hexSettings.drSteps != 0 ? hexSettings.drSteps : def[1];
    l.root = hexSettings.root >= 0 ? juce::jlimit(0, 127, hexSettings.root) : sc.defaultRoot;
    return l;
}

juce::String RysumProcessor::hexLabel(const HexNotes &notes, const HexScale &sc, int note, int mode) const
{
    if (note < 0 || note > 127 || mode >= 4)
        return {};
    const auto &o = notes[(size_t)note];
    switch (mode)
    {
    case 1:
        return o.degree >= 0 ? juce::String(o.degree) : juce::String();
    case 2:
        return o.hz > 0.0 ? juce::String(juce::roundToInt(o.cents)) : juce::String();
    case 3:
        return o.hz > 0.0 ? juce::String(o.hz, o.hz < 100.0 ? 2 : 1) : juce::String();
    default:
        break;
    }
    // a Hexatone tuning's own names (HEJI accidentals: drawn with the music font)
    // (only while that tuning is the Scala scale in use)
    if (o.degree >= 0 && hexSettings.names.size() == sc.period && hexPresetActive())
        return hexSettings.names[o.degree];
    if (sc.twelve)
        return rysum::helmholtzName(note);
    if (o.hz <= 0.0)
        return {};
    // the nearest twelve-tone note and how many cents away
    const int m = 69 + (int)std::lround(o.aboveA / 100.0);
    const int dev = (int)std::lround(o.aboveA - 100.0 * (m - 69));
    if (m < 0 || m > 127)
        return {};
    return rysum::helmholtzName(m) + (dev > 0 ? "+" + juce::String(dev) : dev < 0 ? juce::String(dev) : juce::String());
}

rysum::HexLink &RysumProcessor::hexLink()
{
    if (hexLinkPtr == nullptr)
        hexLinkPtr = std::make_unique<rysum::HexLink>(*this);
    return *hexLinkPtr;
}

bool RysumProcessor::popHexAnswer(std::array<uint8_t, 8> &bytes)
{
    int s1, n1, s2, n2;
    hexFifo.prepareToRead(1, s1, n1, s2, n2);
    if (n1 + n2 < 1)
        return false;
    bytes = hexFifoData[(size_t)(n1 > 0 ? s1 : s2)];
    hexFifo.finishedRead(1);
    return true;
}

void RysumProcessor::hexMidiIn(juce::MidiBuffer &midi)
{
    const bool linn = hexLinnUf.load(std::memory_order_relaxed);
    const bool listen = hexListen.load(std::memory_order_relaxed);
    if (listen)
        for (const auto meta : midi)
        {
            const auto m = meta.getMessage();
            if (!m.isSysEx())
                continue;
            rysum::hex::LumaAnswer a;
            if (!rysum::hex::parseLumatoneAnswer(m.getSysExData(), m.getSysExDataSize(), a))
                continue;
            int s1, n1, s2, n2;
            hexFifo.prepareToWrite(1, s1, n1, s2, n2);
            if (n1 + n2 < 1)
                continue;
            auto &slot = hexFifoData[(size_t)(n1 > 0 ? s1 : s2)];
            slot.fill(0);
            const int n = juce::jmin(8, m.getSysExDataSize());
            std::memcpy(slot.data(), m.getSysExData(), (size_t)n);
            hexFifo.finishedWrite(1);
        }
    if (!linn)
        return;
    // User Firmware Mode (HexLink also switches on slide mode, CC 9, and the X position, CC 10, per row):
    // - a cell sends note = column (1..25) on channel = row + 1 (1..8);
    // - a touch sliding into the next cell sends CC 119 = the column it comes from, the new cell's note-on,
    //   then the old cell's note-off;
    // - the finger's X position comes as a 14-bit CC: column (MSB) and column + 32 (LSB), 0 at the left
    //   edge of column 1, 170.625 per cell (linnstrument-firmware: ls_handleTouches.ino, FXD_CALX_FULL_UNIT).
    // Each touch becomes one MPE note on a channel of its own (2..16): it starts on its hex's note and is
    // bent to the pitch under the finger, between two hexes in between - a slide glides, no new attack.
    const float bendRange = juce::jmax(0.01f, apvts.getRawParameterValue("mpeBend")->load()) * 100.0f; // cents
    // (glide off: the X position is ignored and a slide into the next cell strikes it as a new note)
    const bool glide = hexLinnGlide.load(std::memory_order_relaxed);
    // "Stufen": the bend moves in the tuning's own steps - it rests on the note nearest the finger, and
    // changes to the next only when the finger is clearly nearer to it (no flicker on the border)
    const bool snap = hexLinnSnap.load(std::memory_order_relaxed);
    auto snapped = [this](HexTouch &t, double cents)
    {
        if (std::isnan(cents))
            return cents;
        int best = -1;
        double bd = 1e9;
        for (int n = 0; n < 128; ++n)
        {
            const float c = hexNoteCents[(size_t)n].load(std::memory_order_relaxed);
            if (!std::isnan(c) && std::abs(c - cents) < bd)
            {
                bd = std::abs(c - cents);
                best = n;
            }
        }
        if (best < 0)
            return cents;
        if (t.snapNote >= 0 && t.snapNote != best)
        {
            const float cur = hexNoteCents[(size_t)t.snapNote].load(std::memory_order_relaxed);
            const float nxt = hexNoteCents[(size_t)best].load(std::memory_order_relaxed);
            if (!std::isnan(cur) && std::abs(cents - cur) < bd + 0.2 * std::abs(nxt - cur))
                best = t.snapNote; // (not clearly past the middle yet)
        }
        t.snapNote = best;
        return (double)hexNoteCents[(size_t)best].load(std::memory_order_relaxed);
    };
    auto centsAt = [this](int row, double colF)
    {
        const int c0 = juce::jlimit(1, kHexLinnCols - 2, (int)std::floor(colF));
        const double f = juce::jlimit(0.0, 1.0, colF - c0);
        const float a = hexLinnCents[(size_t)(row * kHexLinnCols + c0)].load(std::memory_order_relaxed);
        const float b = hexLinnCents[(size_t)(row * kHexLinnCols + c0 + 1)].load(std::memory_order_relaxed);
        if (std::isnan(a))
            return std::isnan(b) ? std::numeric_limits<double>::quiet_NaN() : (double)b;
        if (std::isnan(b))
            return (double)a;
        return a + f * (b - a);
    };
    auto bendTo = [&](const HexTouch &t, double cents, int pos)
    {
        if (t.channel < 2 || std::isnan(cents) || std::isnan(t.startCents))
            return;
        const int v = juce::jlimit(0, 16383, 8192 + juce::roundToInt((cents - t.startCents) / bendRange * 8191.0));
        hexScratch.addEvent(juce::MidiMessage::pitchWheel(t.channel, v), pos);
    };
    hexScratch.clear();
    for (const auto meta : midi)
    {
        const auto m = meta.getMessage();
        const int ch = m.getChannel();
        if (ch < 1 || ch > rysum::hex::kLinnRows)
        {
            hexScratch.addEvent(meta.data, meta.numBytes, meta.samplePosition);
            continue;
        }
        const int row = ch - 1;
        if (m.isController())
        {
            const int cc = m.getControllerNumber(), val = m.getControllerValue();
            if (cc == 119)
                hexSibling[(size_t)row] = (int8_t)val;
            else if (cc < kHexLinnCols)
                hexXMsb[(size_t)(row * kHexLinnCols + cc)] = (uint8_t)val;
            else if (cc >= 32 && cc < 32 + kHexLinnCols)
            {
                // the X position of the touch in this cell
                const int col = cc - 32;
                auto &t = hexTouch[(size_t)(row * kHexLinnCols + col)];
                if (t.channel >= 2)
                {
                    // "Gleiten X": the way from where the touch struck, in cells (also with glide off)
                    const int x = (hexXMsb[(size_t)(row * kHexLinnCols + col)] << 7) | val;
                    if (std::isnan(t.startX))
                        t.startX = (float)x;
                    hexGlideX[(size_t)(t.channel - 1)] =
                        juce::jlimit(-1.0f, 1.0f, ((float)x - t.startX) / (170.625f * 5.0f));
                }
                if (t.channel >= 2 && glide)
                {
                    const int x = (hexXMsb[(size_t)(row * kHexLinnCols + col)] << 7) | val;
                    const double c = centsAt(row, x / 170.625 + 0.5);
                    const int was = t.snapNote;
                    const double to = snap ? snapped(t, c) : c;
                    if (!snap || t.snapNote != was)
                        bendTo(t, to, meta.samplePosition);
                }
            }
            else if (cc > 64 && cc < 64 + kHexLinnCols)
            {
                // the Y position of the touch in this cell: the note's slide (MPE: CC 74 on its channel)
                const size_t cell = (size_t)(row * kHexLinnCols + cc - 64);
                hexY[cell] = (uint8_t)val;
                if (hexTouch[cell].channel >= 2)
                    hexScratch.addEvent(juce::MidiMessage::controllerEvent(hexTouch[cell].channel, 74, val),
                                        meta.samplePosition);
            }
            // (the rest of the LinnStrument's own: not for the organ)
            continue;
        }
        if (m.isAftertouch() && m.getNoteNumber() < kHexLinnCols)
        {
            // the touch's pressure (Z): the note's pressure (MPE: channel pressure on its channel)
            const size_t cell = (size_t)(row * kHexLinnCols + m.getNoteNumber());
            hexZ[cell] = (uint8_t)m.getAfterTouchValue();
            if (hexTouch[cell].channel >= 2)
                hexScratch.addEvent(juce::MidiMessage::channelPressureChange(hexTouch[cell].channel, hexZ[cell]),
                                    meta.samplePosition);
            continue;
        }
        if (m.isNoteOnOrOff() && m.getNoteNumber() < kHexLinnCols)
        {
            const size_t cell = (size_t)(row * kHexLinnCols + m.getNoteNumber());
            auto &t = hexTouch[cell];
            if (m.isNoteOn())
            {
                const int from = hexSibling[(size_t)row];
                hexSibling[(size_t)row] = -1;
                if (glide && from >= 0 && from < kHexLinnCols && hexTouch[(size_t)(row * kHexLinnCols + from)].channel >= 2)
                {
                    // the touch slid in from the cell beside: it keeps sounding, now bent to this cell
                    auto &old = hexTouch[(size_t)(row * kHexLinnCols + from)];
                    if (t.channel >= 2)
                    {
                        hexScratch.addEvent(juce::MidiMessage::noteOff(t.channel, t.note), meta.samplePosition);
                        hexChanBusy[(size_t)t.channel] = false;
                    }
                    t = old;
                    old = HexTouch{};
                    t.snapNote = -1;
                    const double c = (double)hexLinnCents[cell].load(std::memory_order_relaxed);
                    bendTo(t, snap ? snapped(t, c) : c, meta.samplePosition);
                    hexScratch.addEvent(juce::MidiMessage::channelPressureChange(t.channel, hexZ[cell]), meta.samplePosition);
                    hexScratch.addEvent(juce::MidiMessage::controllerEvent(t.channel, 74, hexY[cell]), meta.samplePosition);
                    continue;
                }
                if (t.channel >= 2) // (struck again without a release)
                {
                    hexScratch.addEvent(juce::MidiMessage::noteOff(t.channel, t.note), meta.samplePosition);
                    hexChanBusy[(size_t)t.channel] = false;
                    t = HexTouch{};
                }
                const int16_t to = hexLinnMap[cell].load(std::memory_order_relaxed);
                if (to < 0)
                    continue;
                // a free channel for this touch (the oldest is taken over when all 15 are in use)
                int chOut = -1;
                for (int i = 0; i < 15 && chOut < 0; ++i)
                {
                    const int c = 2 + (hexNextChan + i) % 15;
                    if (!hexChanBusy[(size_t)c])
                        chOut = c;
                }
                if (chOut < 0)
                    chOut = 2 + hexNextChan % 15;
                hexNextChan = (chOut - 2 + 1) % 15;
                hexChanBusy[(size_t)chOut] = true;
                t.channel = (int8_t)chOut;
                t.note = (int16_t)(to & 127);
                t.startCents = hexLinnCents[cell].load(std::memory_order_relaxed);
                t.startX = std::numeric_limits<float>::quiet_NaN();
                hexGlideX[(size_t)(chOut - 1)] = 0.0f;
                hexScratch.addEvent(juce::MidiMessage::pitchWheel(chOut, 8192), meta.samplePosition);
                hexScratch.addEvent(juce::MidiMessage::channelPressureChange(chOut, hexZ[cell]), meta.samplePosition);
                hexScratch.addEvent(juce::MidiMessage::controllerEvent(chOut, 74, hexY[cell]), meta.samplePosition);
                hexScratch.addEvent(juce::MidiMessage::noteOn(chOut, t.note, m.getVelocity()), meta.samplePosition);
            }
            else if (t.channel >= 2)
            {
                hexScratch.addEvent(juce::MidiMessage::noteOff(t.channel, t.note, m.getVelocity()), meta.samplePosition);
                hexChanBusy[(size_t)t.channel] = false;
                t = HexTouch{};
            }
            if (m.isNoteOff())
                hexZ[cell] = 0;
            continue;
        }
        if (m.isChannelPressure() || m.isPitchWheel())
            continue; // (not sent in User Firmware Mode)
        hexScratch.addEvent(meta.data, meta.numBytes, meta.samplePosition);
    }
    midi.clear();
    midi.addEvents(hexScratch, 0, -1, 0);
}

juce::ValueTree RysumProcessor::hexState() const
{
    const auto &s = hexSettings;
    juce::ValueTree t("HEX");
    t.setProperty("r", s.rSteps, nullptr);
    t.setProperty("dr", s.drSteps, nullptr);
    t.setProperty("root", s.root, nullptr);
    t.setProperty("size", s.size, nullptr);
    t.setProperty("rotation", s.rotation, nullptr);
    t.setProperty("labels", s.labels, nullptr);
    t.setProperty("colourPeriod", s.colourPeriod, nullptr);
    juce::StringArray cols;
    for (auto c : s.colours)
        cols.add(Rgb::fromHex(c).toHex());
    t.setProperty("colours", cols.joinIntoString(" "), nullptr);
    t.setProperty("names", s.names.joinIntoString("\n"), nullptr);
    t.setProperty("preset", s.presetName, nullptr);
    t.setProperty("colourBase", s.colourBase, nullptr);
    t.setProperty("device", s.device, nullptr);
    t.setProperty("port", s.port, nullptr);
    t.setProperty("autoSend", s.autoSend, nullptr);
    t.setProperty("linnGlide", s.linnGlide, nullptr);
    t.setProperty("linnSnap", s.linnSnap, nullptr);
    return t;
}

void RysumProcessor::setHexState(const juce::ValueTree &t)
{
    rysum::hex::Settings s;
    if (t.isValid())
    {
        s.rSteps = juce::jlimit(-127, 127, (int)t.getProperty("r", 0));
        s.drSteps = juce::jlimit(-127, 127, (int)t.getProperty("dr", 0));
        s.root = juce::jlimit(-1, 127, (int)t.getProperty("root", -1));
        s.size = juce::jlimit(12.0, 80.0, (double)t.getProperty("size", s.size));
        s.rotation = juce::jlimit(-180.0, 180.0, (double)t.getProperty("rotation", s.rotation));
        s.labels = juce::jlimit(0, 4, (int)t.getProperty("labels", 0));
        s.colourPeriod = juce::jmax(0, (int)t.getProperty("colourPeriod", 0));
        for (const auto &c : juce::StringArray::fromTokens(t.getProperty("colours").toString(), " ", ""))
            if (c.isNotEmpty())
                s.colours.push_back((uint32_t)c.getHexValue32() & 0xffffffu);
        s.device = juce::jlimit(0, 4, (int)t.getProperty("device", 0));
        s.port = t.getProperty("port").toString();
        s.autoSend = (bool)t.getProperty("autoSend", true);
        s.linnGlide = (bool)t.getProperty("linnGlide", true);
        s.linnSnap = (bool)t.getProperty("linnSnap", false);
        const auto names = t.getProperty("names").toString();
        if (names.isNotEmpty())
            s.names = juce::StringArray::fromLines(names);
        s.presetName = t.getProperty("preset").toString();
        s.colourBase = juce::jlimit(-1, 11, (int)t.getProperty("colourBase", -1));
    }
    const bool sameLink = s.device == hexSettings.device && s.port == hexSettings.port;
    hexSettings = s;
    hexLinnGlide.store(s.linnGlide);
    hexLinnSnap.store(s.linnSnap);
    // (the processor's timer opens the controller's port again on the message thread: a project with a
    // controller set up gets it back without the page being opened; with "nachsenden" the link sends
    // what changed by itself)
    if ((hexLinkPtr != nullptr && !sameLink) || (hexLinkPtr == nullptr && (s.device >= 2 || s.port.isNotEmpty())))
        hexLinkWanted.store(true);
}

void RysumProcessor::hexTimer()
{
    if (!hexLinkWanted.exchange(false))
        return;
    if (hexLinkPtr == nullptr)
        hexLink(); // (opens the port)
    else
        hexLinkPtr->settingsChanged();
}
