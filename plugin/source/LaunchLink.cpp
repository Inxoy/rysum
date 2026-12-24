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
    const auto n = proc.getLaunchPageName(pageNow);
    return n.isNotEmpty() ? rysum::tr(n) : rysum::tr("frei");
}

void LaunchLink::home()
{
    const auto patch = plain(proc.getPatchName(), 24);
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

juce::String LaunchLink::valueText(const Control &c, float norm) const
{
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
    if (c.param >= 0)
    {
        const float v = paramNorm(c.param), lo = c.map.lo, hi = c.map.hi;
        if (row < 3) on = 0.10f + 0.90f * (std::abs(hi - lo) < 1e-6f ? 1.0f : juce::jlimit(0.0f, 1.0f, (v - lo) / (hi - lo)));
        else on = std::abs(v - hi) < std::abs(v - lo) ? 1.0f : 0.08f;
    }
    else if (!c.buttons.empty()) on = c.down ? 1.0f : 0.22f;
    const auto &k = kColour[row];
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
        const auto m = proc.getMidiMap(s);
        const int i = m.param >= 0 ? indexOf(m.cc) : -1;
        if (i < 0) continue;
        auto &c = fresh[(size_t)i];
        c.maps.push_back(s);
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
    }
    controls = std::move(fresh);
    for (int i = 0; i < kN; ++i)
    {
        const auto &c = controls[(size_t)i];
        light(i);
        if (i >= kFaders + kEncoders) continue;
        const int t = ccOf(i);
        const bool used = c.param >= 0;
        // (the device brings this up by itself when the control moves or is touched with Shift held)
        sysex(kConfig + t, {0x04, t, 0x62});
        sysex(kText + t * 4, {0x06, t, 0}, plain(c.title, 24));
        sysex(kText + t * 4 + 1, {0x06, t, 1}, used ? plain(c.name, 24) : juce::String("-"));
        sysex(kText + t * 4 + 2, {0x06, t, 2}, used ? valueText(c, paramNorm(c.param)) : juce::String());
    }
    // the Page buttons are lit where there is a page to go to
    send(kLed + 106, juce::MidiMessage(0xb0, 106, pageNow > 0 ? 3 : 0));
    send(kLed + 107, juce::MidiMessage(0xb0, 107, pageNow < RysumProcessor::kLaunchPages - 1 ? 3 : 0));
}

void LaunchLink::setPage(int p)
{
    p = juce::jlimit(0, RysumProcessor::kLaunchPages - 1, p);
    if (p == pageNow) return;
    // (what is held on this page is let go on it)
    for (int i = 0; i < kN; ++i)
        if (controls[(size_t)i].down) pressed(i, false);
    pageNow = p;
    proc.launchPage = p;
    bind();
    if (now == State::connected) overlay("Rysum", pageTitle(), juce::String(p + 1) + " / " + juce::String(RysumProcessor::kLaunchPages));
}

void LaunchLink::follow()
{
    for (int i = 0; i < kN; ++i)
    {
        auto &c = controls[(size_t)i];
        if (c.param < 0) continue;
        const float v = paramNorm(c.param);
        if (std::abs(v - c.set) > 1.0e-4f)
        {
            // moved from elsewhere (a patch, the mouse, automation)
            const float span = c.map.hi - c.map.lo;
            c.pos = std::abs(span) < 1e-6f ? 0.0 : juce::jlimit(0.0, 1.0, (double)((v - c.map.lo) / span));
            if (std::abs(v - c.set) > kCatch) c.caught = false;
            c.set = v;
        }
        if (juce::exactlyEqual(v, c.shown)) continue;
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
    const juce::ScopedLock sl(inLock);
    if (incoming.size() < 4096) incoming.push_back(m);
}

void LaunchLink::handle(const juce::MidiMessage &m)
{
    if (!m.isController()) return;
    const int ch = m.getChannel(), cc = m.getControllerNumber(), v = m.getControllerValue();
    if (ch == 7)
    {
        if (cc == 63) shift = v > 0;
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
    if (ch != 1) return;
    if (cc == 106 || cc == 107) { if (v > 0) setPage(pageNow + (cc == 106 ? -1 : 1)); }
    else if (cc >= 37 && cc <= 52) pressed(cc - 5, v > 0);
}

void LaunchLink::setParam(int slot, float norm)
{
    const auto m = proc.getMidiMap(slot);
    if (auto *p = proc.getParamAt(m.param))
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
    if (c.param < 0) return;
    follow();
    auto *p = proc.getParamAt(c.param);
    // (a list of a few choices: about five steps of the encoder to each)
    const int steps = p->getNumSteps();
    const double one = p->isDiscrete() && steps > 1 && steps < 24 ? 1.0 / (5.0 * (steps - 1)) : (shift ? 0.1 : 1.0) / 127.0;
    c.pos = juce::jlimit(0.0, 1.0, c.pos + delta * one);
    for (int s : c.maps)
    {
        const auto m = proc.getMidiMap(s);
        setParam(s, m.lo + (m.hi - m.lo) * (float)c.pos);
    }
    c.set = c.shown = paramNorm(c.param);
    light(i);
    showValue(i);
}

void LaunchLink::faded(int i, int value)
{
    if (proc.learnFromLaunch(RysumProcessor::launchCode(pageNow, i), false)) bind();
    auto &c = controls[(size_t)i];
    if (c.param < 0) return;
    follow();
    const float x = (float)value / 127.0f, span = c.map.hi - c.map.lo;
    const float at = std::abs(span) < 1e-6f ? x : (paramNorm(c.param) - c.map.lo) / span;
    const float was = (float)c.pos2;
    if (!c.caught)
        c.caught = std::abs(x - at) <= kCatch || (was >= 0.0f && (was - at) * (x - at) <= 0.0f);
    c.pos2 = x;
    if (!c.caught)
    {
        // not there yet: the value as it is, and which way the fader has to go
        showValue(i, x < at ? "^ " : "v ");
        return;
    }
    for (int s : c.maps)
    {
        const auto m = proc.getMidiMap(s);
        setParam(s, m.lo + (m.hi - m.lo) * x);
    }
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
    for (int s : c.buttons) proc.launchButton(s, down);
    for (int s : c.maps)
    {
        const auto m = proc.getMidiMap(s);
        const float cur = paramNorm(m.param);
        if (m.toggle)
        {
            if (down) setParam(s, std::abs(cur - m.hi) < std::abs(cur - m.lo) ? m.lo : m.hi);
        }
        else setParam(s, down ? m.hi : m.lo);
    }
    light(i);
    if (!down) return;
    if (c.param >= 0) overlay(c.title, c.name, valueText(c, paramNorm(c.param)));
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
    if (boundVersion != proc.midiMapVersion.load()) bind();
    follow();
    home();
}
} // namespace rysum
