#include "LaunchLink.h"
#include "Lang.h"

namespace rysum
{
namespace
{
double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }
// keys of what the device is told (one state each)
constexpr int kLed = 0, kConfig = 1000, kText = 2000, kSetup = 9000;
constexpr int kHome = 0x35, kOver = 0x36; // the screen at rest, the picture over it
constexpr float kCatch = 3.0f / 127.0f;
constexpr int kTouchMs = 1000; // how long a touched control stays held without being renewed
// red, orange, yellow encoders, green and blue buttons
constexpr int kColour[5][3]{{127, 6, 4}, {127, 45, 0}, {120, 110, 0}, {10, 127, 20}, {0, 80, 127}};
int rowOf(int i) { return i < 8 ? -1 : (i - 8) / 8; }
} // namespace

LaunchLink::LaunchLink(RysumProcessor &p) : proc(p)
{
    pageNow = juce::jlimit(0, RysumProcessor::kLaunchPages - 1, proc.launchPage.load());
    startTimer(15);
}

LaunchLink::LaunchLink(RysumProcessor &p, std::function<void(const juce::MidiMessage &)> s) : proc(p), sink(std::move(s))
{
    now = State::connected;
    begin();
}

LaunchLink::~LaunchLink()
{
    stopTimer();
    letGo();
    close();
}

int LaunchLink::findPort(const juce::StringArray &names)
{
    // Windows: "MIDIIN2 (LCXL3 1 MIDI)" / "MIDIOUT2 (...)", elsewhere "LCXL3 1 DAW In" / "... DAW Out"
    for (int i = 0; i < names.size(); ++i)
    {
        const auto &n = names[i];
        if (n.containsIgnoreCase("LCXL3") &&
            (n.startsWithIgnoreCase("MIDIIN2") || n.startsWithIgnoreCase("MIDIOUT2") || n.containsIgnoreCase("DAW")))
            return i;
    }
    return -1;
}

juce::String LaunchLink::plain(const juce::String &t, int n)
{
    juce::String s;
    for (auto p = t.getCharPointer(); !p.isEmpty();)
    {
        const auto c = p.getAndAdvance();
        switch (c)
        {
            case 0xe4: s << "ae"; break;
            case 0xf6: s << "oe"; break;
            case 0xfc: s << "ue"; break;
            case 0xc4: s << "Ae"; break;
            case 0xd6: s << "Oe"; break;
            case 0xdc: s << "Ue"; break;
            case 0xdf: s << "ss"; break;
            case 0xb1: s << "+-"; break;
            case 0xb7: s << "-"; break;
            case 0xd7: s << "x"; break;
            case 0xb0: s << " deg"; break;
            case 0x2032: case 0x2019: case 0x2018: s << "'"; break;
            case 0x2033: case 0x201c: case 0x201d: case 0x201e: s << '"'; break;
            case 0x2013: case 0x2014: case 0x2212: s << "-"; break;
            case 0x2026: s << "..."; break;
            case 0x266d: s << (juce::juce_wchar)0x1d; break; // (the device's own flat sign)
            case 0x266f: s << "#"; break;
            case 0xa0: case 0x202f: case 0x2009: s << " "; break;
            default: if (c >= 32 && c < 127) s << c; break;
        }
    }
    return s.substring(0, n).trim();
}

// ---------------------------------------------------------------------------
// the ports
// ---------------------------------------------------------------------------
void LaunchLink::Sender::run()
{
    while (!threadShouldExit())
    {
        std::pair<int, juce::MidiMessage> m;
        bool any = false;
        {
            const juce::ScopedLock sl(lock);
            if (!queue.empty()) { m = std::move(queue.front()); queue.pop_front(); any = true; }
        }
        if (any && out != nullptr) out->sendMessageNow(m.second);
        else wait(50);
    }
}

void LaunchLink::open()
{
    const auto ins = juce::MidiInput::getAvailableDevices(), outs = juce::MidiOutput::getAvailableDevices();
    juce::StringArray in1, out1;
    for (auto &d : ins) in1.add(d.name);
    for (auto &d : outs) out1.add(d.name);
    const int i = findPort(in1), o = findPort(out1);
    if (i < 0 || o < 0) { now = State::searching; return; }
    sender.out = juce::MidiOutput::openDevice(outs[o].identifier);
    if (sender.out != nullptr) in = juce::MidiInput::openDevice(ins[i].identifier, this);
    if (sender.out == nullptr || in == nullptr)
    {
        in.reset();
        sender.out.reset();
        now = State::busy;       // (a DAW has it, or another Rysum)
        return;
    }
    now = State::connected;
    in->start();
    sender.startThread();
    begin();
}

void LaunchLink::close()
{
    proc.launchHeard = false;
    if (in != nullptr) in->stop();
    in.reset();
    sender.signalThreadShouldExit();
    sender.notify();
    sender.stopThread(3000);
    sender.queue.clear();
    if (sender.out != nullptr) sender.out->sendMessageNow(juce::MidiMessage(0x9f, 0x0c, 0x00)); // DAW mode off
    sender.out.reset();
    if (sink) sink(juce::MidiMessage(0x9f, 0x0c, 0x00));
    known.clear();
    homeShown.clear();
    now = State::searching;
}

juce::String LaunchLink::status() const
{
    switch (now)
    {
        case State::searching: return rysum::tr("nicht gefunden \xe2\x80\x93 angesteckt?");
        case State::busy: return rysum::tr("sein DAW-Anschluss ist belegt (Ableton, Components oder ein zweites Rysum)");
        case State::connected: return rysum::tr("verbunden \xc2\xb7 Seite ") + juce::String(pageNow + 1) + ": " + pageTitle();
    }
    return {};
}

void LaunchLink::begin()
{
    proc.launchHeard = true;
    known.clear();
    homeShown.clear();
    boundVersion = -1;
    shift = false;
    send(kSetup, juce::MidiMessage(0x9f, 0x0c, 0x7f), true);         // DAW mode
    send(kSetup + 1, juce::MidiMessage(0xb6, 0x1e, 0x02), true);     // its page "DAW Control"
}

// ---------------------------------------------------------------------------
// the device is told something
// ---------------------------------------------------------------------------
void LaunchLink::send(int key, const juce::MidiMessage &m, bool always)
{
    juce::MemoryBlock b(m.getRawData(), (size_t)m.getRawDataSize());
    if (!always)
    {
        auto &k = known[key];
        if (k == b) return;
        k = b;
    }
    if (sink) { sink(m); return; }
    {
        const juce::ScopedLock sl(sender.lock);
        bool put = false;
        if (!always)
            for (auto &q : sender.queue)
                if (q.first == key) { q.second = m; put = true; break; }
        if (!put) sender.queue.emplace_back(always ? -1 : key, m);
    }
    sender.notify();
}

void LaunchLink::sysex(int key, std::initializer_list<int> head, const juce::String &text, bool always)
{
    juce::MemoryBlock b;
    for (int v : {0xf0, 0x00, 0x20, 0x29, 0x02, 0x15}) { const auto c = (juce::uint8)v; b.append(&c, 1); }
    for (int v : head) { const auto c = (juce::uint8)(v & 0x7f); b.append(&c, 1); }
    b.append(text.toRawUTF8(), text.getNumBytesAsUTF8());
    const juce::uint8 end = 0xf7;
    b.append(&end, 1);
    send(key, juce::MidiMessage(b.getData(), (int)b.getSize()), always);
}

juce::String LaunchLink::pageTitle() const
{
    if (proc.isLaunchStopPage(pageNow)) return prettyLabel(kStops[(size_t)stopNow].label);
    const auto n = proc.getLaunchPageName(pageNow);
    return n.isNotEmpty() ? rysum::tr(n) : rysum::tr("frei");
}

void LaunchLink::home()
{
    const bool time = proc.isLaunchTimePage(pageNow);
    const auto patch = time ? plain(deck.clockLine(), 24) : plain(proc.getPatchName(), 24);
    if (time)
    {
        const auto lane = plain(deck.laneLine(), 24);
        const auto shown = juce::String(pageNow) + lane + "|" + patch;
        if (shown == homeShown) return;
        homeShown = shown;
        sysex(kConfig + kHome, {0x04, kHome, 0x02});
        sysex(kText + kHome * 4, {0x06, kHome, 0}, plain(pageTitle(), 24));
        sysex(kText + kHome * 4 + 1, {0x06, kHome, 1}, lane);
        sysex(kText + kHome * 4 + 2, {0x06, kHome, 2}, patch);
        sysex(-1, {0x04, kHome, 0x7f}, {}, true);
        return;
    }
    const auto all = juce::String(pageNow) + pageTitle() + "|" + patch;
    if (all == homeShown) return;
    homeShown = all;
    sysex(kConfig + kHome, {0x04, kHome, 0x02});
    sysex(kText + kHome * 4, {0x06, kHome, 0}, plain("Rysum " + juce::String(pageNow + 1) + "/" + juce::String(RysumProcessor::kLaunchPages), 24));
    sysex(kText + kHome * 4 + 1, {0x06, kHome, 1}, plain(pageTitle(), 24));
    sysex(kText + kHome * 4 + 2, {0x06, kHome, 2}, patch);
    sysex(-1, {0x04, kHome, 0x7f}, {}, true);
}

void LaunchLink::overlay(const juce::String &title, const juce::String &name, const juce::String &value)
{
    sysex(kConfig + kOver, {0x04, kOver, 0x02});
    sysex(kText + kOver * 4, {0x06, kOver, 0}, plain(title, 24));
    sysex(kText + kOver * 4 + 1, {0x06, kOver, 1}, plain(name, 24));
    sysex(kText + kOver * 4 + 2, {0x06, kOver, 2}, plain(value, 24));
    sysex(-1, {0x04, kOver, 0x7f}, {}, true);
}

float LaunchLink::paramNorm(int param) const
{
    auto *p = proc.getParamAt(param);
    return p != nullptr ? p->getValue() : 0.0f;
}

float LaunchLink::seenNorm(int param) const
{
    const float a = proc.getAutomatedNorm(param);
    return std::isnan(a) || proc.isAutoTouched(param) ? paramNorm(param) : a;
}

juce::String LaunchLink::valueText(const Control &c, float norm) const
{
    if (c.macro()) return juce::String(juce::roundToInt(c.pos * 100.0)) + " %";
    auto *p = proc.getParamAt(c.param);
    if (p == nullptr) return {};
    auto t = rysum::trText(p->getText(norm, 24));
    if (p->getLabel().isNotEmpty() && !t.contains(p->getLabel())) t << " " << p->getLabel();
    return plain(t, 22);
}

void LaunchLink::showValue(int i, const juce::String &before)
{
    const auto &c = controls[(size_t)i];
    const int t = ccOf(i);
    sysex(kText + t * 4 + 2, {0x06, t, 2}, before + valueText(c, paramNorm(c.param)));
    sysex(-1, {0x04, t, 0x7f}, {}, true);
}

void LaunchLink::light(int i)
{
    if (isFader(i)) return;
    const auto &c = controls[(size_t)i];
    const int row = rowOf(i), cc = ccOf(i);
    float on = 0.0f;
    std::array<int, 3> own{};
    if (shift && row >= 3)
    {
        // while Shift is held the buttons are the pages
        const int p = i - kFaders - kEncoders;
        on = p == pageNow ? 1.0f : proc.getLaunchPageName(p).isNotEmpty() ? 0.3f : 0.0f;
    }
    else if (c.deck)
    {
        const auto k = row < 3 ? deck.encoder(i - kFaders) : deck.button(i - kFaders - kEncoders);
        on = !k.used ? 0.0f : row < 3 ? 0.10f + 0.90f * k.level : k.level;
        own = k.rgb;
    }
    else if (const int st = stopOfButton(i); st >= 0) on = st == stopNow ? 1.0f : 0.15f;
    else if (c.holds()) on = c.down ? 1.0f : 0.22f;
    else if (c.macro() && row < 3) on = 0.10f + 0.90f * (float)c.pos;
    else if (c.param >= 0)
    {
        const float v = seenNorm(c.param), lo = c.map.lo, hi = c.map.hi;
        if (row < 3) on = 0.10f + 0.90f * (std::abs(hi - lo) < 1e-6f ? 1.0f : juce::jlimit(0.0f, 1.0f, (v - lo) / (hi - lo)));
        else on = std::abs(v - hi) < std::abs(v - lo) ? 1.0f : 0.08f;
    }
    else if (!c.buttons.empty()) on = c.down ? 1.0f : 0.22f;
    const int *k = own[0] + own[1] + own[2] > 0 ? own.data() : kColour[row];
    auto part = [on](int v) { return v == 0 || on <= 0.0f ? 0 : juce::jmax(1, juce::roundToInt((float)v * on * on)); };
    sysex(kLed + cc, {0x01, 0x53, cc, part(k[0]), part(k[1]), part(k[2])});
}

// ---------------------------------------------------------------------------
// which control does what on this page
// ---------------------------------------------------------------------------
void LaunchLink::bind()
{
    boundVersion = proc.midiMapVersion.load();
    std::array<Control, (size_t)kN> fresh;
    auto indexOf = [this](int code)
    {
        const int k = code - RysumProcessor::kLaunchCode - pageNow * RysumProcessor::kLaunchStride;
        return k >= 0 && k < kN ? k : -1;
    };
    for (int s = 0; s < RysumProcessor::kNumMidiMaps; ++s)
    {
        auto m = proc.getMidiMap(s);
        const int i = m.param >= 0 ? indexOf(m.cc) : -1;
        if (i < 0) continue;
        if (proc.isLaunchStopPage(pageNow)) m.param = proc.paramOfStop(m.param, stopNow);
        auto &c = fresh[(size_t)i];
        c.maps.push_back(m);
        if (c.param < 0) { c.param = m.param; c.map = m; }
    }
    for (int s = 0; s < RysumProcessor::kNumButtonMaps; ++s)
    {
        const auto m = proc.getButtonMap(s);
        const int i = m.used() ? indexOf(m.code) : -1;
        if (i < 0) continue;
        auto &c = fresh[(size_t)i];
        c.buttons.push_back(s);
        if (c.param < 0) c.name = proc.buttonTargetName(m.target);
    }
    for (int i = 0; i < kN; ++i)
    {
        auto &c = fresh[(size_t)i];
        const auto &was = controls[(size_t)i];
        c.down = was.down;
        c.held = was.held;
        c.pos2 = was.pos2; // (a fader stays where it is, whatever it does now)
        if (c.param >= 0)
        {
            const auto full = rysum::trText(proc.getParamAt(c.param)->getName(64));
            // "Gedackt 8' Wind": the stop above, what it is below; else the first word above
            for (const auto &st : kStops)
            {
                const auto l = prettyLabel(st.label);
                if (full.startsWith(l + " ")) { c.title = l; c.name = full.substring(l.length() + 1); }
                else if (full == l) { c.title = pageTitle(); c.name = l; }
            }
            if (c.name.isEmpty())
            {
                const int sp = full.indexOfChar(' ');
                c.title = sp > 0 ? full.substring(0, sp) : pageTitle();
                c.name = sp > 0 ? full.substring(sp + 1) : full;
            }
            if (was.param == c.param)
            {
                c.set = was.set; c.pos = was.pos; c.caught = was.caught;
            }
        }
        else c.title = pageTitle();
        c.touched = was.touched;
        c.deck = proc.isLaunchTimePage(pageNow) && c.maps.empty() && c.buttons.empty();
        if (const auto n = proc.getLaunchName(RysumProcessor::launchCode(pageNow, i)); n.isNotEmpty())
        {
            c.title = pageTitle();
            c.name = rysum::tr(n);
        }
        if (c.macro())
        {
            // where it is: the mean of where its parameters are on their ways
            double sum = 0.0;
            int n = 0;
            for (const auto &m : c.maps)
                if (std::abs(m.hi - m.lo) > 1e-6f && !proc.getParamAt(m.param)->isDiscrete())
                {
                    sum += juce::jlimit(0.0f, 1.0f, (paramNorm(m.param) - m.lo) / (m.hi - m.lo));
                    ++n;
                }
            c.pos = n > 0 ? sum / n : 0.0;
        }
        if (const int st = stopOfButton(i); st >= 0) c.name = prettyLabel(kStops[(size_t)st].label);
    }
    controls = std::move(fresh);
    for (int i = 0; i < kN; ++i)
    {
        const auto &c = controls[(size_t)i];
        light(i);
        if (i >= kFaders + kEncoders || c.deck) continue;
        const int t = ccOf(i);
        const bool used = c.param >= 0;
        // (the device brings this up by itself when the control moves or is touched with Shift held)
        sysex(kConfig + t, {0x04, t, 0x62});
        sysex(kText + t * 4, {0x06, t, 0}, plain(c.title, 24));
        sysex(kText + t * 4 + 1, {0x06, t, 1}, used ? plain(c.name, 24) : juce::String("-"));
        sysex(kText + t * 4 + 2, {0x06, t, 2}, used ? valueText(c, paramNorm(c.param)) : juce::String());
    }
    const bool time = proc.isLaunchTimePage(pageNow);
    if (time) showDeck(true);
    else for (int cc : {65, 66}) send(kLed + cc, juce::MidiMessage(0xb0, cc, 0));
    for (int cc : {102, 103}) send(kLed + cc, juce::MidiMessage(0xb0, cc, time || proc.isLaunchStopPage(pageNow) ? 3 : 0)); // (Track: the stop, the lane)
    // the Page buttons are lit where there is a page to go to
    send(kLed + 106, juce::MidiMessage(0xb0, 106, pageNow > 0 ? 3 : 0));
    send(kLed + 107, juce::MidiMessage(0xb0, 107, pageNow < RysumProcessor::kLaunchPages - 1 ? 3 : 0));
}

void LaunchLink::showDeck(bool texts)
{
    for (int i = 0; i < kN; ++i)
    {
        if (!controls[(size_t)i].deck) continue;
        light(i);
        if (!texts || i >= kFaders + kEncoders) continue;
        const auto k = isFader(i) ? deck.fader(i) : deck.encoder(i - kFaders);
        const int t = ccOf(i);
        sysex(kConfig + t, {0x04, t, 0x62});
        sysex(kText + t * 4, {0x06, t, 0}, plain(k.title, 24));
        sysex(kText + t * 4 + 1, {0x06, t, 1}, plain(k.name, 24));
        sysex(kText + t * 4 + 2, {0x06, t, 2}, plain(k.value, 22));
    }
    // (65 Solo/Arm, 66 Mute/Select: which of the two pairs the upper buttons are in)
    const bool lower = deck.row() == TimelineDeck::Row::select || deck.row() == TimelineDeck::Row::mute;
    for (int cc : {65, 66}) send(kLed + cc, juce::MidiMessage(0xb0, cc, (cc == 66) == lower ? 3 : 1));
}

void LaunchLink::fingers(int i, bool on)
{
    auto &c = controls[(size_t)i];
    c.touched = on;
    if (c.deck) deck.fingers(i, on);
    else if (!on && c.caught)
        for (const auto &m : c.maps) proc.autoHandOff(m.param);
}

void LaunchLink::setPage(int p)
{
    p = juce::jlimit(0, RysumProcessor::kLaunchPages - 1, p);
    if (p == pageNow) return;
    letGo();
    pageNow = p;
    proc.launchPage = p;
    bind();
    if (now == State::connected) overlay("Rysum", pageTitle(), juce::String(p + 1) + " / " + juce::String(RysumProcessor::kLaunchPages));
}

void LaunchLink::letGo()
{
    for (int i = 0; i < kN; ++i)
        if (controls[(size_t)i].down) pressed(i, false);
    for (int i = 0; i < kFaders; ++i)
        if (controls[(size_t)i].touched) fingers(i, false);
    deck.letGo();
}

int LaunchLink::stopOfButton(int i) const
{
    const int b = i - kFaders - kEncoders;
    return proc.isLaunchStopPage(pageNow) && b >= 0 && b < 8 && controls[(size_t)i].maps.empty() ? kDisplayOrder[(size_t)b] : -1;
}

void LaunchLink::setStop(int s)
{
    if (s == stopNow) return;
    letGo();
    stopNow = s;
    bind();
}

void LaunchLink::sweep(Control &c, double from, double to)
{
    for (const auto &m : c.maps)
    {
        auto *p = proc.getParamAt(m.param);
        if (p->isDiscrete())
        {
            // a switch or a choice: over at the middle, and only from the one end to the other (what else is chosen stays)
            const float v = p->getValue();
            if (from < 0.5 && to >= 0.5 && std::abs(v - m.lo) < 1e-3f) setParam(m.param, m.hi, 300, false);
            if (from >= 0.5 && to < 0.5 && std::abs(v - m.hi) < 1e-3f) setParam(m.param, m.lo, 300, false);
            continue;
        }
        // the share of the way that is left: all of them arrive at the end together, from wherever they are
        const bool up = to > from;
        const double left = up ? 1.0 - from : from, f = left < 1e-6 ? 1.0 : juce::jlimit(0.0, 1.0, std::abs(to - from) / left);
        const float v = p->getValue(), end = up ? m.hi : m.lo;
        setParam(m.param, to >= 1.0 ? m.hi : to <= 0.0 ? m.lo : v + (end - v) * (float)f, 300, false);
    }
    c.pos = to;
}

void LaunchLink::follow()
{
    for (int i = 0; i < kN; ++i)
    {
        auto &c = controls[(size_t)i];
        if (c.param < 0) continue;
        const float v = seenNorm(c.param);
        if (std::abs(v - c.set) > 1.0e-4f && !c.macro())
        {
            // moved from elsewhere (a patch, the mouse, automation)
            const float span = c.map.hi - c.map.lo;
            c.pos = std::abs(span) < 1e-6f ? 0.0 : juce::jlimit(0.0, 1.0, (double)((v - c.map.lo) / span));
            if (std::abs(v - c.set) > kCatch) c.caught = false;
            c.set = v;
        }
        if (juce::exactlyEqual(v, c.shown)) continue;
        // (a curve of the Verlauf moves it all the time: every fourth look is enough for the eye)
        if (ticks % 4 != 0 && !std::isnan(proc.getAutomatedNorm(c.param))) continue;
        c.shown = v;
        light(i);
        if (i < kFaders + kEncoders) sysex(kText + ccOf(i) * 4 + 2, {0x06, ccOf(i), 2}, valueText(c, v));
    }
}

// ---------------------------------------------------------------------------
// the device says something
// ---------------------------------------------------------------------------
void LaunchLink::handleIncomingMidiMessage(juce::MidiInput *, const juce::MidiMessage &m)
{
    if (!m.isController()) return;
    if (m.getControllerNumber() == 66 && m.getChannel() == 1) proc.launchSideMs = juce::Time::getMillisecondCounter();
    const juce::ScopedLock sl(inLock);
    if (incoming.size() < 4096) incoming.push_back(m);
}

void LaunchLink::handle(const juce::MidiMessage &m)
{
    if (!m.isController()) return;
    const int ch = m.getChannel(), cc = m.getControllerNumber(), v = m.getControllerValue();
    if (ch == 7)
    {
        if (cc == 63)
        {
            shift = v > 0;
            for (int i = kFaders + kEncoders; i < kN; ++i) light(i);
        }
        // (back from a Custom Mode, or the mode asked for: the device starts from its own lights and texts again)
        else if (cc == 30 && (v == 1 || v == 2)) againAt = nowMs() + 60.0;
        return;
    }
    if (ch == 16)
    {
        if (cc >= 5 && cc <= 12) faded(cc - 5, v);
        else if (cc >= 77 && cc <= 100) turned(cc - 77 + kFaders, v - 64);
        return;
    }
    if (ch == 15)
    {
        // (touch: DAW mode's "continuous control touch events")
        if (cc >= 5 && cc <= 12) fingers(cc - 5, v > 0);
        return;
    }
    if (ch != 1) return;
    const bool time = proc.isLaunchTimePage(pageNow);
    if (cc == 116 || cc == 118)
    {
        // Play and Record: the Verlauf's, unless somebody else takes them
        if (v == 0) return;
        if (!(proc.deckTransport.press && proc.deckTransport.press(cc == 118, shift, pageNow, time)))
            say(deck.transport(cc == 118, shift));
        else
        {
            const auto st = proc.recorder.state();
            overlay(rysum::tr("Aufnahme"), proc.recorder.currentName(),
                    st == Recorder::State::idle && proc.recorder.messageBad ? rysum::tr("geht nicht, siehe Rysum")
                    : st == Recorder::State::idle ? rysum::tr("steht")
                    : st == Recorder::State::playing ? rysum::tr("spielt")
                    : st == Recorder::State::recording ? rysum::tr("nimmt auf") : rysum::tr("wartet"));
        }
        return;
    }
    if (time && (cc == 102 || cc == 103 || cc == 65 || cc == 66))
    {
        if (v == 0) return;
        say(cc >= 102 ? deck.track(cc == 102 ? 1 : -1) : deck.rowMode(cc == 66));
        showDeck(true);
        return;
    }
    if (cc == 106 || cc == 107) { if (v > 0) setPage(pageNow + (cc == 106 ? -1 : 1)); }
    else if ((cc == 102 || cc == 103) && v > 0 && proc.isLaunchStopPage(pageNow))
    {
        setStop(kDisplayOrder[(size_t)((displaySlot(stopNow) + (cc == 102 ? 1 : kNumStops - 1)) % kNumStops)]);
        overlay("Rysum", pageTitle(), {});
    }
    else if (cc >= 37 && cc <= 52)
    {
        if (shift && v > 0) setPage(cc - 37);
        else pressed(cc - 5, v > 0);
    }
}

void LaunchLink::setParam(int param, float norm, int holdMs, bool newLane)
{
    // (a lane of the Verlauf on it gives way meanwhile, or records the movement)
    proc.autoHand(param, newLane, holdMs);
    if (auto *p = proc.getParamAt(param))
        if (std::abs(p->getValue() - norm) > 1.0e-6f)
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost(norm);
            p->endChangeGesture();
        }
}

void LaunchLink::turned(int i, int delta)
{
    if (delta == 0) return;
    if (proc.learnFromLaunch(RysumProcessor::launchCode(pageNow, i), false)) { bind(); }
    auto &c = controls[(size_t)i];
    if (c.deck)
    {
        deck.turned(i - kFaders, delta, shift);
        const auto k = deck.encoder(i - kFaders);
        const int t = ccOf(i);
        light(i);
        if (k.used)
        {
            sysex(kText + t * 4 + 2, {0x06, t, 2}, plain(k.value, 22));
            sysex(-1, {0x04, t, 0x7f}, {}, true);
        }
        return;
    }
    if (c.param < 0) return;
    follow();
    auto *p = proc.getParamAt(c.param);
    // (a list of a few choices: about five steps of the encoder to each)
    const int steps = p->getNumSteps();
    const double one = p->isDiscrete() && steps > 1 && steps < 24 ? 1.0 / (5.0 * (steps - 1)) : (shift ? 0.1 : 1.0) / 127.0;
    const double to = juce::jlimit(0.0, 1.0, c.pos + delta * one);
    if (c.macro()) sweep(c, c.pos, to);
    else
    {
        c.pos = to;
        setParam(c.param, c.map.lo + (c.map.hi - c.map.lo) * (float)to);
    }
    c.set = c.shown = paramNorm(c.param);
    light(i);
    showValue(i);
}

void LaunchLink::faded(int i, int value)
{
    if (proc.learnFromLaunch(RysumProcessor::launchCode(pageNow, i), false)) bind();
    auto &c = controls[(size_t)i];
    if (c.deck)
    {
        deck.faded(i, value);
        const int t = ccOf(i);
        sysex(kText + t * 4 + 2, {0x06, t, 2}, plain(deck.fader(i).value, 22));
        sysex(-1, {0x04, t, 0x7f}, {}, true);
        return;
    }
    if (c.param < 0) return;
    follow();
    const float x = (float)value / 127.0f, span = c.map.hi - c.map.lo;
    const float at = std::abs(span) < 1e-6f ? x : (seenNorm(c.param) - c.map.lo) / span;
    const float was = (float)c.pos2;
    if (c.macro())
    {
        // (the first message only says where the fader is)
        if (was >= 0.0f && !juce::exactlyEqual(was, x)) sweep(c, was, x);
        c.pos = c.pos2 = x;
        c.set = c.shown = paramNorm(c.param);
        showValue(i);
        return;
    }
    if (!c.caught)
        c.caught = std::abs(x - at) <= kCatch || (was >= 0.0f && (was - at) * (x - at) <= 0.0f);
    c.pos2 = x;
    if (!c.caught)
    {
        // not there yet: the value as it is, and which way the fader has to go
        showValue(i, x < at ? "^ " : "v ");
        return;
    }
    setParam(c.param, c.map.lo + (c.map.hi - c.map.lo) * x, c.touched ? kTouchMs : 300);
    c.set = c.shown = paramNorm(c.param);
    showValue(i);
}

void LaunchLink::pressed(int i, bool down)
{
    if (down && proc.learnFromLaunch(RysumProcessor::launchCode(pageNow, i), true))
    {
        bind(); // (this press only assigns)
        return;
    }
    auto &c = controls[(size_t)i];
    if (c.down == down) return;
    c.down = down;
    if (c.deck)
    {
        if (down) { say(deck.pressed(i - kFaders - kEncoders)); showDeck(true); }
        return;
    }
    if (const int st = stopOfButton(i); st >= 0)
    {
        if (down) { setStop(st); overlay("Rysum", pageTitle(), {}); }
        return;
    }
    if (down && c.holds())
    {
        c.held.clear();
        for (const auto &m : c.maps) c.held.emplace_back(m.param, paramNorm(m.param));
    }
    for (int s : c.buttons) proc.launchButton(s, down);
    for (const auto &m : c.maps)
    {
        const float cur = paramNorm(m.param);
        if (m.toggle)
        {
            if (down) setParam(m.param, std::abs(cur - m.hi) < std::abs(cur - m.lo) ? m.lo : m.hi);
        }
        else if (down || !juce::exactlyEqual(m.lo, m.hi)) setParam(m.param, down ? m.hi : m.lo, down && c.holds() ? kTouchMs : 300, !c.macro());
    }
    if (!down)
    {
        for (const auto &h : c.held) { proc.autoHandOff(h.first); setParam(h.first, h.second, 60, !c.macro()); }
        c.held.clear();
    }
    light(i);
    if (!down) return;
    if (c.param >= 0) overlay(c.title, c.name, c.holds() ? rysum::tr("gehalten") : valueText(c, paramNorm(c.param)));
    else if (!c.buttons.empty()) overlay(c.title, c.name, proc.isEditorOpen() ? juce::String() : rysum::tr("Fenster \xc3\xb6" "ffnen"));
}

// ---------------------------------------------------------------------------
void LaunchLink::timerCallback()
{
    const double t = nowMs();
    if (t >= nextScan)
    {
        nextScan = t + 3000.0;
        if (now != State::connected) open();
        else
        {
            juce::StringArray names;
            for (auto &d : juce::MidiOutput::getAvailableDevices()) names.add(d.name);
            if (findPort(names) < 0) close(); // (unplugged)
        }
    }
    if (now == State::connected) step();
}

void LaunchLink::step()
{
    {
        const juce::ScopedLock sl(inLock);
        taken.clear();
        std::swap(taken, incoming);
    }
    for (const auto &m : taken) handle(m);
    if (againAt > 0.0 && nowMs() >= againAt)
    {
        againAt = 0.0;
        known.clear();
        homeShown.clear();
        boundVersion = -1;
    }
    for (int cc : {0x45, 0x48, 0x49}) send(kSetup + cc, juce::MidiMessage(0xb6, cc, 0x7f)); // encoders without ends
    send(kSetup + 0x46, juce::MidiMessage(0xb6, 0x46, 0x00));                              // (the faders are caught here)
    send(kSetup + 0x47, juce::MidiMessage(0xb6, 0x47, 0x7f)); // a finger on a fader is told
    if (boundVersion != proc.midiMapVersion.load()) bind();
    ++ticks;
    // what a finger is on stays held (renewed here: with the device gone nothing does)
    if (ticks % 8 == 0)
    {
        deck.keep();
        for (auto &c : controls)
            if ((c.touched && c.caught) || (c.down && c.holds()))
                for (const auto &m : c.maps) proc.autoHand(m.param, !c.macro(), kTouchMs);
    }
    follow();
    if (proc.isLaunchTimePage(pageNow) && ticks % 4 == 0) showDeck(ticks % 16 == 0);
    {
        // Play green while it runs; Record bright while it writes, dim while it waits for Play
        bool playing = proc.isAutoMoving(), recording = proc.isAutoRecord();
        if (!(proc.deckTransport.state && proc.deckTransport.state(pageNow, proc.isLaunchTimePage(pageNow), playing, recording)))
            recording = recording && (playing || (ticks / 32) % 2 == 0);
        sysex(kLed + 116, {0x01, 0x53, 116, 0, playing ? 127 : 8, 0});
        sysex(kLed + 118, {0x01, 0x53, 118, recording ? 127 : 8, 0, 0});
    }
    home();
}
} // namespace rysum
