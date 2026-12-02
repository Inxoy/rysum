#include "HexLink.h"
#include "Lang.h"

namespace rysum
{
namespace
{
juce::MidiMessage toMidi(const hex::Bytes &b)
{
    return juce::MidiMessage(b.data(), (int)b.size());
}
juce::MidiMessage toMidi(const hex::Msg3 &m)
{
    return juce::MidiMessage(m[0], m[1], m[2]);
}
double nowMs()
{
    return juce::Time::getMillisecondCounterHiRes();
}
// the Lumatone answers within a few milliseconds; without answers (its MIDI input not reaching the
// plugin) the messages go out this far apart
constexpr double kAnswerTimeoutMs = 300.0, kBlindGapMs = 60.0, kBusyRetryMs = 40.0;
constexpr int kBusyTries = 8;
} // namespace

HexLink::HexLink(RysumProcessor &p) : proc(p)
{
    settingsChanged();
    startTimer(10);
}

HexLink::~HexLink()
{
    stopTimer();
    closePort();
}

juce::StringArray HexLink::outputNames()
{
    juce::StringArray n;
    for (const auto &d : juce::MidiOutput::getAvailableDevices())
        n.add(d.name);
    return n;
}

void HexLink::send(const juce::MidiMessage &m)
{
    if (sink != nullptr)
        sink(m);
    else if (out != nullptr)
        out->sendMessageNow(m);
}

void HexLink::closePort()
{
    // a LinnStrument goes back to its own layout
    if (portOpen() && linnUf)
        for (const auto &m : hex::linnUserFirmware(false))
            send(toMidi(m));
    linnUf = false;
    proc.hexLinnUf.store(false);
    proc.hexListen.store(false);
    out.reset();
    openName.clear();
    queue.clear();
    sent.clear();
    waiting = blind = false;
    answers = timeouts = total = done = 0;
    nextSend = 0.0;
}

void HexLink::openPort()
{
    closePort();
    problem.clear();
    const auto &s = proc.hexSettings;
    const hex::Device chosen = s.device == 2   ? hex::Device::lumatone
                               : s.device == 3 ? hex::Device::linn128
                               : s.device == 4 ? hex::Device::linn200
                                               : hex::Device::none;
    dev = hex::Device::none;
    if (s.device == 1)
        return;
    const auto devices = juce::MidiOutput::getAvailableDevices();
    const juce::MidiDeviceInfo *pick = nullptr;
    for (const auto &d : devices)
    {
        if (s.port.isNotEmpty())
        {
            if (d.name == s.port)
                pick = &d;
        }
        else
        {
            const auto found = hex::detectDevice(d.name);
            const bool linnBoth = (found == hex::Device::linn128) &&
                                  (chosen == hex::Device::linn128 || chosen == hex::Device::linn200);
            if (found != hex::Device::none && (chosen == hex::Device::none || found == chosen || linnBoth))
                pick = &d;
        }
        if (pick != nullptr)
            break;
    }
    if (pick == nullptr)
    {
        problem = s.port.isNotEmpty() ? juce::String("missing") : juce::String("none");
        if (s.port.isNotEmpty())
            openName = s.port;
        return;
    }
    dev = chosen != hex::Device::none ? chosen : hex::detectDevice(pick->name);
    openName = pick->name;
    if (dev == hex::Device::none)
    {
        problem = "unknown";
        return;
    }
    out = juce::MidiOutput::openDevice(pick->identifier);
    if (out == nullptr)
    {
        problem = "busy";
        return;
    }
    proc.hexListen.store(dev == hex::Device::lumatone);
    // (nothing is sent before "Senden": a controller found at a port is not reprogrammed unasked; after
    // that "nachsenden" keeps it up to date)
}

void HexLink::settingsChanged()
{
    openPort();
    nextScan = nowMs() + 2000.0;
}

void HexLink::sendNow()
{
    if (!portOpen())
        openPort();
    if (portOpen())
        plan(true);
}

std::vector<HexLink::Key> HexLink::planKeys(hex::Device d, const hex::Layout &l,
                                            const RysumProcessor::HexNotes &notes)
{
    std::vector<Key> keys;
    if (d == hex::Device::lumatone)
    {
        for (int b = 1; b <= hex::kLumaBoards; ++b)
            for (int k = 0; k < hex::kLumaKeys; ++k)
            {
                Key key;
                key.a = b;
                key.b = k;
                const auto c = hex::lumatoneCoords(b, k);
                key.note = hex::noteAt(l, c[0], c[1]);
                keys.push_back(key);
            }
    }
    else if (d == hex::Device::linn128 || d == hex::Device::linn200)
    {
        const int cols = hex::linnColumns(d);
        for (int row = 0; row < hex::kLinnRows; ++row)
            for (int col = 1; col <= cols; ++col)
            {
                Key key;
                key.a = col;
                key.b = row;
                const auto c = hex::linnCoords(col, row, cols);
                key.note = hex::noteAt(l, c[0], c[1]);
                keys.push_back(key);
            }
    }
    std::vector<int> ns;
    for (auto &k : keys)
    {
        if (k.note < 0 || k.note > 127)
            k.note = -1;
        ns.push_back(k.note);
    }
    const auto ch = hex::duplicateChannels(ns);
    for (size_t i = 0; i < keys.size(); ++i)
    {
        auto &k = keys[i];
        k.channel = ch[i] > 0 ? ch[i] : 1;
        if (k.note >= 0)
        {
            const auto &n = notes[(size_t)k.note];
            k.sounds = n.hz > 0.0;
            k.screen = n.colour;
            k.tonic = n.tonic;
        }
    }
    return keys;
}

hex::Rgb HexLink::keyLed(const Key &k)
{
    if (k.note < 0)
        return {};
    const auto c = hex::ledColour(k.screen);
    if (k.sounds)
        return c;
    // silent in this tuning: a faint glow, so the layout is still seen
    return {(uint8_t)(c.r / 8), (uint8_t)(c.g / 8), (uint8_t)(c.b / 8)};
}

std::vector<juce::MidiMessage> HexLink::messagesFor(hex::Device d, const std::vector<Key> &before,
                                                    const std::vector<Key> &now)
{
    std::vector<juce::MidiMessage> m;
    const bool all = before.size() != now.size();
    if (d == hex::Device::lumatone)
    {
        for (size_t i = 0; i < now.size(); ++i)
        {
            const auto &k = now[i];
            const bool noteChanged = all || before[i].note != k.note || before[i].channel != k.channel;
            if (noteChanged)
                m.push_back(toMidi(k.note >= 0 ? hex::lumatoneKeyFunction(k.a, k.b, k.note, k.channel)
                                               : hex::lumatoneKeyFunction(k.a, k.b, 0, 1, hex::lumaDisabledDefault)));
            if (all || keyLed(before[i]) != keyLed(k))
                m.push_back(toMidi(hex::lumatoneKeyColour(k.a, k.b, keyLed(k))));
        }
    }
    else if (d == hex::Device::linn128 || d == hex::Device::linn200)
    {
        if (all)
        {
            for (const auto &x : hex::linnUserFirmware(true))
                m.push_back(toMidi(x));
            for (const auto &x : hex::linnSlideAndX())
                m.push_back(toMidi(x));
        }
        for (size_t i = 0; i < now.size(); ++i)
        {
            const auto &k = now[i];
            // (the tonic red, as in Hexatone; red for nothing else)
            auto colourOf = [](const Key &c)
            { return c.note < 0 || !c.sounds ? (int)hex::linnOff : c.tonic ? (int)hex::linnRed : hex::linnPalette(c.screen); };
            const int colour = colourOf(k);
            const int was = all ? -1 : colourOf(before[i]);
            if (colour != was)
                for (const auto &x : hex::linnCellColour(k.a, k.b, colour))
                    m.push_back(toMidi(x));
        }
        // a second pass: the LinnStrument does not answer, and one lost CC 20 / 21 puts a colour on the cell
        // beside (seen: a red cell next to a C); sent again, a single lost message is put right
        const size_t first = all ? 6 + hex::linnSlideAndX().size() : 0, end = m.size();
        for (size_t i = first; i < end; ++i)
            m.push_back(m[i]);
    }
    return m;
}

void HexLink::plan(bool everything)
{
    if (!portOpen() || dev == hex::Device::none)
        return;
    const auto keys = planKeys(dev, proc.hexLayout(), proc.hexNotes());
    if (everything)
    {
        // (a message waiting for its answer stays; the rest is replaced)
        if (waiting && !queue.empty())
            queue.erase(queue.begin() + 1, queue.end());
        else
            queue.clear();
        sent.clear();
        total = done = 0;
    }
    const auto msgs = messagesFor(dev, sent, keys);
    bool notesChanged = sent.size() != keys.size();
    for (size_t i = 0; i < keys.size() && !notesChanged; ++i)
        notesChanged = sent[i].note != keys[i].note || sent[i].channel != keys[i].channel;
    if (msgs.empty() && !notesChanged)
        return;
    if (queue.empty() || (waiting && queue.size() == 1))
        total = done = 0;
    for (const auto &m : msgs)
        queue.push_back({m, dev == hex::Device::lumatone, 0});
    total += (int)msgs.size();
    sent = keys;
    if (dev != hex::Device::lumatone)
    {
        // the LinnStrument's cells -> the notes of their hexes (from now on: User Firmware Mode)
        for (auto &m : proc.hexLinnMap)
            m.store(-1);
        for (auto &c : proc.hexLinnCents)
            c.store(std::numeric_limits<float>::quiet_NaN());
        const auto notes = proc.hexNotes();
        for (int n = 0; n < 128; ++n)
            proc.hexNoteCents[(size_t)n].store(notes[(size_t)n].hz > 0.0
                                                   ? (float)(1200.0 * std::log2(notes[(size_t)n].hz / 440.0))
                                                   : std::numeric_limits<float>::quiet_NaN());
        for (const auto &k : keys)
            if (k.note >= 0 && k.a < RysumProcessor::kHexLinnCols)
            {
                const size_t cell = (size_t)(k.b * RysumProcessor::kHexLinnCols + k.a);
                proc.hexLinnMap[cell].store((int16_t)(((k.channel - 1) << 7) | k.note));
                const double hz = notes[(size_t)k.note].hz;
                proc.hexLinnCents[cell].store(hz > 0.0 ? (float)(1200.0 * std::log2(hz / 440.0))
                                                       : std::numeric_limits<float>::quiet_NaN());
            }
        linnUf = true;
        proc.hexLinnUf.store(true);
    }
}

void HexLink::pump(double now)
{
    // the Lumatone's answers
    std::array<uint8_t, 8> a{};
    while (proc.popHexAnswer(a))
    {
        hex::LumaAnswer ans;
        if (!hex::parseLumatoneAnswer(a.data(), 8, ans) || !waiting || queue.empty())
            continue;
        const auto *d = queue.front().msg.getSysExData();
        if (queue.front().msg.getSysExDataSize() < 5 || ans.board != d[3] || ans.cmd != d[4])
            continue;
        ++answers;
        blind = false;
        waiting = false;
        if (ans.status == hex::kLumaBusy && queue.front().tries < kBusyTries)
        {
            ++queue.front().tries;
            nextSend = now + kBusyRetryMs;
        }
        else
        {
            queue.pop_front();
            ++done;
        }
    }
    if (waiting && now - waitStart > kAnswerTimeoutMs)
    {
        waiting = false;
        queue.pop_front();
        ++done;
        if (answers == 0 && ++timeouts >= 3)
            blind = true; // no answers: the Lumatone's MIDI input does not reach the plugin
    }
    if (!portOpen())
        return;
    // (the LinnStrument: 12 messages - four cells - per 10 ms; sent faster, a lost CC 20 / 21 put a colour on the
    // cell beside)
    int budget = dev == hex::Device::lumatone ? 1 : 12;
    while (!waiting && !queue.empty() && now >= nextSend && budget-- > 0)
    {
        const bool ack = queue.front().ack;
        send(queue.front().msg);
        if (ack && !blind)
        {
            waiting = true;
            waitStart = now;
        }
        else
        {
            queue.pop_front();
            ++done;
            if (ack)
                nextSend = now + kBlindGapMs;
        }
    }
}

void HexLink::timerCallback()
{
    const double now = nowMs();
    // a controller plugged in later
    if (!portOpen() && proc.hexSettings.device != 1 && now > nextScan)
    {
        nextScan = now + 2000.0;
        const auto names = outputNames();
        bool any = false;
        for (const auto &n : names)
            any = any || n == proc.hexSettings.port ||
                  (proc.hexSettings.port.isEmpty() && hex::detectDevice(n) != hex::Device::none);
        if (any)
            openPort();
    }
    // the layout or the tuning changed: send what is different
    if (portOpen() && proc.hexSettings.autoSend && now > nextPlan && !sent.empty())
    {
        nextPlan = now + 250.0;
        plan(false);
    }
    pump(now);
}

juce::String HexLink::status() const
{
    const auto &s = proc.hexSettings;
    if (s.device == 1)
        return rysum::tr("Kein Controller");
    if (problem == "none")
        return rysum::tr("Kein Lumatone / LinnStrument an einem MIDI-Ausgang gefunden");
    if (problem == "missing")
        return rysum::tr("MIDI-Ausgang nicht da: ") + openName;
    if (problem == "unknown")
        return rysum::tr("Welcher Controller? Bitte oben w\xc3\xa4hlen: ") + openName;
    if (problem == "busy")
        return rysum::tr("MIDI-Ausgang l\xc3\xa4sst sich nicht \xc3\xb6"
                         "ffnen (von einem anderen Programm belegt?): ") +
               openName;
    if (!portOpen())
        return {};
    juce::String t = (dev == hex::Device::lumatone ? juce::String("Lumatone")
                      : dev == hex::Device::linn200 ? juce::String("LinnStrument 200")
                                                    : juce::String("LinnStrument 128")) +
                     juce::String::fromUTF8(" \xc2\xb7 ") + openName + juce::String::fromUTF8(" \xc2\xb7 ");
    if (sent.empty())
        t << rysum::tr("noch nichts gesendet");
    else if (!queue.empty())
        t << rysum::tr("sende ") << done << " / " << total;
    else
        t << rysum::tr("Belegung und Farben gesendet");
    if (dev == hex::Device::lumatone && blind)
        t << "\n" << rysum::tr("Keine Antwort der Lumatone (ihr MIDI-Eingang ist im Plugin nicht aktiv?) "
                               "\xe2\x80\x93 sende langsam ohne Best\xc3\xa4tigung");
    return t;
}
} // namespace rysum
