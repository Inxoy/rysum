#pragma once
// The Verlauf under the hand: recording by mouse and by a Launch Control (a pretended one), touch and latch, undo of a
// take, the page "Verlauf" of the device, its Play and Record, the page's keys, and what drawing costs
// (RYSUM_ONLY_VERLAUF: only these).
#include "LaunchLink.h"
#include "PluginEditor.h"
#include "VerlaufView.h"

#include <iostream>

inline void timelineTests(RysumProcessor &proc, juce::Component &content, std::function<juce::ValueTree()> table,
                          std::function<void(const juce::ValueTree &)> applyTable)
{
    using namespace rysum;
    using P = RysumProcessor;
    auto say = [](const juce::String &what, bool ok) { std::cout << "timeline: " << what << (ok ? "  ok" : "  FAIL") << std::endl; };
    auto &S = proc.getAuto();
    juce::AudioBuffer<float> buf(proc.getTotalNumOutputChannels(), 256);
    juce::MidiBuffer none;
    std::vector<juce::MidiMessage> out;
    proc.loadMidiPreset(P::midiPresetNames(false)[0], false);
    proc.setLaunchOn(false);
    auto link = std::make_unique<LaunchLink>(proc, [&](const juce::MidiMessage &m) { out.push_back(m); });
    auto cc = [&](int ch, int num, int v) { link->receiveForTest(juce::MidiMessage::controllerEvent(ch, num, v)); };
    auto press = [&](int num) { cc(1, num, 127); cc(1, num, 0); };
    auto shift = [&](bool on) { cc(7, 63, on ? 127 : 0); };
    const auto recorderHook = proc.deckTransport; // (Play and Record elsewhere: the page Aufnahme. Here first the Verlauf on every page)
    proc.deckTransport = {};
    while (link->page() < 12) press(107); // (the pretended one begins on page 1)
    // so many beats at 60 BPM, about in real time: the hands' timeouts are real ones
    auto run = [&](double seconds)
    {
        const int n = (int)std::ceil(seconds * proc.getSampleRate() / 256.0);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        for (int i = 0; i < n; ++i)
        {
            buf.clear();
            proc.processBlock(buf, none);
            if (i % 3 == 0 && link != nullptr) link->stepForTest();
            const double ahead = i * 256000.0 / proc.getSampleRate() - (juce::Time::getMillisecondCounterHiRes() - t0);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(juce::jmax(1, (int)ahead));
        }
    };
    auto text = [&](int target, int field)
    {
        for (auto it = out.rbegin(); it != out.rend(); ++it)
        {
            const auto *d = it->getSysExData();
            const int n = it->isSysEx() ? it->getSysExDataSize() : 0;
            if (n >= 8 && d[5] == 6 && d[6] == target && d[7] == field) return juce::String::fromUTF8((const char *)d + 8, n - 8);
        }
        return juce::String("?");
    };
    auto led = [&](int num)
    {
        for (auto it = out.rbegin(); it != out.rend(); ++it)
        {
            const auto *d = it->getSysExData();
            if (it->isSysEx() && it->getSysExDataSize() == 11 && d[5] == 1 && d[7] == num) return (int)d[8] + d[9] + d[10];
        }
        return -1;
    };
    const int air = proc.getParamIndex("air"), wind = proc.getParamIndex("wind");
    auto fresh = [&]
    {
        proc.setAutoRecord(false);
        proc.autoPlay(false);
        run(0.4);
        S = AutoSet();
        S.clock = 1;
        S.grid = 1.0;
        AutoLane a, w, s, b;
        a.paramId = "air";
        a.pts = {{0.0, 0.2f}, {8.0, 0.8f}};
        w.paramId = "wind";
        w.pts = {{0.0, 0.5f}, {8.0, 0.5f}};
        s.paramId = "stop2";
        AutoPoint off{0.0, 0.0f};
        off.shape = asStep;
        s.pts = {off};
        b.paramId = pipeTargetId(tgtBright);
        b.pts = {{0.0, 0.5f}, {8.0, 0.5f}};
        for (auto *l : {&a, &w, &s, &b}) l->armed = true;
        S.lanes = {a, w, s, b};
        proc.autoSel = {0, -1};
        proc.autoForgetUndo();
        proc.autoChanged();
        proc.autoPublish();
        proc.autoSeek(0.0);
        run(0.05);
    };
    auto at = [&](int lane, double t) { return autoValue(S.lanes[(size_t)lane], t); };
    auto n2 = [](double v) { return juce::String(v, 2); };

    // ---- a fader of the page writes its lane: touch
    fresh();
    run(0.4); // (the texts follow four times a second)
    say("page 13: " + text(0x35, 0) + ", " + text(0x35, 1) + ", fader 1 " + text(5, 0) + " / " + text(5, 1) + " / " + text(5, 2) + ", encoder 1 " + text(13, 1) + " " + text(13, 2),
        link->page() == 12 && proc.isLaunchTimePage(12) && text(5, 1).isNotEmpty() && text(5, 1) != "-" && text(0x35, 1).startsWith("1 "));
    press(118);
    press(116);
    run(2.0);
    const bool writing = proc.isAutoRecord() && proc.isAutoMoving();
    cc(15, 5, 127);
    cc(16, 5, 5); // (far below the curve: nothing yet)
    run(0.2);
    const bool waits = !proc.isAutoTouched(air) && text(5, 2).startsWith("^");
    cc(16, 5, 60); // over the curve: it has it
    cc(16, 5, 114);
    const double from = proc.getAutoNow();
    run(1.5); // (held still: it goes on writing)
    const double to = proc.getAutoNow();
    cc(15, 5, 0);
    run(1.0);
    press(116);
    press(118);
    run(0.4);
    const double mid = 0.5 * (from + to), after = to + 0.4;
    say("a fader writes while it is held: before " + n2(at(0, 1.0)) + " (0.28), under it " + n2(at(0, mid)) + " (0.90), after it " +
            n2(at(0, after)) + " (" + n2(0.2 + 0.075 * after) + "), waits first " + juce::String((int)waits),
        writing && waits && std::abs(at(0, 1.0) - 0.275f) < 0.02f && std::abs(at(0, mid) - 114.0f / 127.0f) < 0.02f &&
            std::abs(at(0, after) - (0.2 + 0.075 * after)) < 0.02 && std::abs(at(0, 7.5) - 0.7625f) < 0.02f);
    const bool others = S.lanes[1].pts.size() == 2 && S.lanes[2].pts.size() == 1 && S.lanes[3].pts.size() == 2;
    press(52); // undo
    const bool undone = S.lanes[0].pts.size() == 2 && !proc.canAutoUndo();
    proc.autoRedo();
    say("one take is one step back, nobody else is written: " + juce::String((int)others) + juce::String((int)undone), others && undone && S.lanes[0].pts.size() > 2);

    // ---- a lane without a control of its own (per pipe), and a second take
    fresh();
    press(118); press(116);
    run(1.0);
    cc(15, 8, 127); cc(16, 8, 64); cc(16, 8, 100);
    run(1.0);
    cc(15, 8, 0);
    run(1.2);
    cc(15, 5, 127); cc(16, 5, 0); cc(16, 5, 127);
    run(0.5);
    cc(15, 5, 0);
    press(116);
    run(0.8);
    const bool pipe = std::abs(at(3, 1.6) - 100.0f / 127.0f) < 0.02f && std::abs(at(3, 6.0) - 0.5f) < 0.02f;
    const size_t airPts = S.lanes[0].pts.size();
    proc.autoUndo();
    const bool two = airPts > 2 && S.lanes[0].pts.size() == 2 && S.lanes[3].pts.size() > 2;
    say("a lane per pipe is written too (" + n2(at(3, 1.6)) + "), two takes are two steps", pipe && two);
    proc.setAutoRecord(false);

    // ---- latch: on after the hand is gone, until Stop
    fresh();
    shift(true); press(118); shift(false);
    const bool latchOn = S.latch;
    press(118); press(116);
    run(1.0);
    cc(15, 5, 127); cc(16, 5, 0); cc(16, 5, 127); cc(16, 5, 30);
    run(0.3);
    cc(15, 5, 0);
    run(2.0);
    const double stopAt = proc.getAutoNow();
    press(116);
    run(0.3);
    const bool letGo = !proc.isAutoTouched(air);
    say("latch writes on until Stop: " + n2(at(0, stopAt - 0.3)) + " (0.24), then the curve " + n2(at(0, 7.0)) + " (0.73)",
        latchOn && letGo && std::abs(at(0, stopAt - 0.3) - 30.0f / 127.0f) < 0.02f && std::abs(at(0, 7.0) - 0.725f) < 0.02f);
    {
        const auto t = autoToTree(S);
        S.latch = false;
        const auto t2 = autoToTree(S);
        say("latch is saved, and a Verlauf without it is written as before", autoFromTree(t).latch && !t2.hasProperty("latch") && !autoFromTree(t2).latch);
    }

    // ---- an ordinary page: an encoder on a parameter with a lane, and one without
    fresh();
    {
        const int slot = proc.learnMidiFor(wind);
        { auto m = proc.getMidiMap(slot); m.cc = P::launchCode(14, 8); proc.setMidiMap(slot, m); }
        proc.learnMidi(-1);
        while (link->page() < 14) press(107);
        proc.setAutoRecord(true);
        proc.autoPlay(true);
        run(1.0);
        for (int i = 0; i < 12; ++i) { cc(16, 77, 64 + 3); run(0.05); }
        const float knob = proc.getParamAt(wind)->getValue();
        const double here = proc.getAutoNow();
        run(1.0);
        proc.autoPlay(false);
        proc.setAutoRecord(false);
        run(0.3);
        say("an encoder on any page is recorded: " + n2(at(1, here)) + " (" + n2(knob) + "), later the curve again " + n2(at(1, 6.0)),
            knob > 0.6f && std::abs(at(1, here) - knob) < 0.04f && std::abs(at(1, 6.0) - 0.5f) < 0.02f);
        proc.clearMidiMap(slot);
        while (link->page() > 12) press(106);
    }

    // ---- the tools
    fresh();
    press(38); // lane 2
    const bool lane2 = proc.autoSel.lane == 1;
    press(37);
    proc.autoSeek(4.0);
    run(0.05);
    press(47); // a point at the clock
    const bool set = S.lanes[0].pts.size() == 3 && proc.autoSel.point == 1 && std::abs(S.lanes[0].pts[1].t - 4.0) < 0.01 && std::abs(S.lanes[0].pts[1].v - 0.5f) < 0.01f;
    for (int i = 0; i < 6; ++i) cc(16, 86, 65); // its time: two grid steps on
    const bool later = std::abs(S.lanes[0].pts[1].t - 6.0) < 1.0e-6;
    cc(16, 87, 64 + 20);
    const bool higher = std::abs(S.lanes[0].pts[1].v - 0.5f - 20.0f / 127.0f) < 0.01f;
    cc(16, 88, 64 + 20);
    const bool bent = S.lanes[0].pts[1].bend > 0.2f;
    press(45); press(46);
    const bool walked = proc.autoSel.point == 1;
    press(48);
    const bool gone = S.lanes[0].pts.size() == 2;
    press(52); press(52); press(52); press(52); press(52);
    const bool allBack = S.lanes[0].pts.size() == 2 && !proc.canAutoUndo();
    say("lane " + juce::String((int)lane2) + ", set " + juce::String((int)set) + ", time " + juce::String((int)later) + ", value " + juce::String((int)higher) + ", bend " +
            juce::String((int)bent) + ", back and on " + juce::String((int)walked) + ", delete " + juce::String((int)gone) + ", undo " + juce::String((int)allBack),
        lane2 && set && later && higher && bent && walked && gone && allBack);
    press(66); press(38);
    link->stepForTest();
    const bool muted = !S.lanes[1].on;
    press(38); press(65); press(39);
    const bool safe = S.lanes[1].on && !S.lanes[2].armed;
    press(65); press(37);
    const bool solo = S.lanes[0].solo;
    press(37); press(66);
    press(51);
    const bool ab = S.cycle;
    press(51);
    press(102);
    const bool next = proc.autoSel.lane == 1;
    for (int i = 0; i < 4; ++i) cc(16, 77, 65);
    run(0.05);
    const double scrub = proc.getAutoNow();
    shift(true); cc(16, 77, 66); shift(false);
    run(0.05);
    const double fine = proc.getAutoNow() - scrub;
    shift(true); press(116); shift(false);
    run(0.05);
    say("mute " + juce::String((int)muted) + ", protect " + juce::String((int)safe) + ", solo " + juce::String((int)solo) + ", A-B " + juce::String((int)ab) + ", Track " + juce::String((int)next) +
            ", the clock by hand " + n2(scrub) + " +" + juce::String(fine, 4) + ", Shift+Play " + n2(proc.getAutoNow()),
        muted && safe && solo && ab && next && std::abs(scrub - std::round(scrub)) < 1e-6 && scrub > 4.5 && std::abs(fine - 0.0625) < 1e-6 && proc.getAutoNow() < 0.01);

    // ---- its lights, the hook, and quiet while nothing happens
    link->stepForTest();
    const int playDark = led(116);
    press(116);
    run(0.1);
    const int playBright = led(116);
    press(116);
    int hooked = 0;
    proc.deckTransport.press = [&](bool rec, bool, int page, bool timeline) { hooked += rec && page == 0 && !timeline; return !timeline; };
    proc.deckTransport.state = [](int, bool timeline, bool &p, bool &r) { p = false; r = true; return !timeline; };
    press(118);
    const bool ours = proc.isAutoRecord() && hooked == 0;
    press(118);
    while (link->page() > 0) press(106);
    link->stepForTest();
    press(118);
    say("Play's light " + juce::String(playDark) + " -> " + juce::String(playBright) + "; somebody else's Record on page 1: taken " + juce::String(hooked) + ", light " + juce::String(led(118)),
        playBright > playDark && ours && hooked == 1 && !proc.isAutoRecord() && led(118) == 127);
    proc.deckTransport = recorderHook;
    if (std::getenv("RYSUM_REC_DIR") != nullptr) // (never into the user's folder)
    {
        // page 1: Record makes a recording, Play plays it; page 13 keeps the Verlauf
        auto blocks = [&](int n) { for (int i = 0; i < n; ++i) { buf.clear(); none.clear(); proc.processBlock(buf, none); } };
        const int before = (int)proc.recorder.list().size(), was = link->page();
        while (link->page() > 0) press(106);
        blocks(4);
        press(118);
        const bool on = proc.recorder.isRecording();
        for (int i = 0; i < 40; ++i)
        {
            buf.clear();
            juce::MidiBuffer m;
            if (i == 5) m.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
            if (i == 30) m.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
            proc.processBlock(buf, m);
            juce::Thread::sleep(2);
        }
        link->stepForTest();
        const int bright = led(118);
        press(118);
        const bool made = !proc.recorder.isRecording() && (int)proc.recorder.list().size() == before + 1 && proc.recorder.current() != nullptr && proc.recorder.current()->notes() == 1;
        blocks(2);
        press(116);
        const bool plays = proc.recorder.state() == Recorder::State::playing;
        press(116);
        const bool stopped = !proc.recorder.busy();
        while (link->page() < 12) press(107);
        press(118);
        const bool verlauf = proc.isAutoRecord() && !proc.recorder.isRecording();
        press(118);
        while (link->page() > was) press(106);
        say("Record and Play on page 1 record and play (light " + juce::String(bright) + "), on page 13 the Verlauf: " + juce::String((int)on) + juce::String((int)made) + juce::String((int)plays) + juce::String((int)stopped) + juce::String((int)verlauf),
            on && bright == 127 && made && plays && stopped && verlauf);
    }
    while (link->page() < 12) press(107);
    run(0.6);
    const size_t quiet = out.size();
    for (int i = 0; i < 64; ++i) link->stepForTest();
    say("nothing is sent while nothing happens: " + juce::String((int)(out.size() - quiet)), out.size() == quiet);
    link.reset();

    // ---- tables saved before there was this page
    {
        auto old = table().createCopy();
        old.removeProperty("timePages", nullptr);
        old.removeProperty("page12", nullptr);
        applyTable(old);
        const bool gets = proc.isLaunchTimePage(12) && proc.getLaunchPageName(12).isNotEmpty();
        auto used = old.createCopy();
        juce::ValueTree m("MAP");
        for (auto e : old)
            if (e.hasType("MAP")) { m = e.createCopy(); break; }
        m.setProperty("cc", P::launchCode(12, 3), nullptr);
        used.appendChild(m, nullptr);
        applyTable(used);
        const bool keeps = !proc.isLaunchTimePage(12);
        auto own = old.createCopy();
        own.setProperty("preset", "Meins", nullptr);
        own.setProperty("presetOwn", true, nullptr);
        applyTable(own);
        const bool leaves = !proc.isLaunchTimePage(12);
        say("an old table: gets the page " + juce::String((int)gets) + ", not over its own things " + juce::String((int)keeps) + ", not into a table of one's own " + juce::String((int)leaves),
            gets && keeps && leaves);
        proc.loadMidiPreset(P::midiPresetNames(false)[0], false);
    }

    // ---- times as text
    {
        bool same = true;
        for (double b : {0.0, 1.0, 4.0, 6.5, 63.25, 400.0}) same = same && std::abs(autoBarBeats(autoBarText(b)) - b) < 1.0e-6;
        say("bar.beat to and fro, nonsense refused", same && autoBarBeats("abc") < 0.0 && autoBarBeats("") < 0.0 && autoBarBeats("0.1") < 0.0);
    }

    // ---- the page on screen
    std::function<ui::VerlaufView *(juce::Component &)> find = [&](juce::Component &c) -> ui::VerlaufView *
    {
        for (auto *k : c.getChildren())
        {
            if (auto *v = dynamic_cast<ui::VerlaufView *>(k)) return v;
            if (auto *v = find(*k)) return v;
        }
        return nullptr;
    };
    auto *view = find(content);
    ui::VerlaufTimeline *tl = nullptr;
    if (view != nullptr)
        for (auto *k : view->getChildren())
            if (auto *t = dynamic_cast<ui::VerlaufTimeline *>(k)) tl = t;
    if (tl == nullptr) { say("the page is there", false); return; }
    fresh();
    using K = juce::KeyPress;
    proc.autoSel = {0, 0};
    S.lanes[0].pts.insert(S.lanes[0].pts.begin() + 1, AutoPoint{4.0, 0.5f});
    proc.autoSel.point = 1;
    view->keyPressed(K(K::rightKey));
    view->keyPressed(K(K::upKey));
    const bool nudged = std::abs(S.lanes[0].pts[1].t - 5.0) < 1.0e-6 && std::abs(S.lanes[0].pts[1].v - 0.51f) < 1.0e-4f;
    view->keyPressed(K('z', juce::ModifierKeys::commandModifier, 0));
    const bool oneStep = std::abs(S.lanes[0].pts[1].t - 4.0) < 1.0e-6;
    proc.autoSel.point = 1;
    view->keyPressed(K('d', juce::ModifierKeys::commandModifier, 0));
    const bool doubled = S.lanes[0].pts.size() == 4 && std::abs(S.lanes[0].pts[2].t - 5.0) < 1.0e-6;
    view->keyPressed(K(K::escapeKey));
    view->keyPressed(K(K::rightKey));
    run(0.05);
    const bool clock = std::abs(proc.getAutoNow() - 1.0) < 1.0e-6;
    view->keyPressed(K(K::downKey));
    say("arrows move the point " + juce::String((int)nudged) + " in one step " + juce::String((int)oneStep) + ", Ctrl+D " + juce::String((int)doubled) + ", without a point the clock " +
            juce::String((int)clock) + " and the lane " + juce::String(proc.autoSel.lane + 1),
        nudged && oneStep && doubled && clock && proc.autoSel.lane == 1);

    // what a moment of the running clock costs to draw: everything (as it was) and only the strips
    {
        for (int i = 0; i < proc.getNumParams() && (int)S.lanes.size() < 32; ++i)
            if (proc.isAutoTarget(i) && proc.isModTarget(i))
            {
                AutoLane l;
                l.paramId = proc.getParamAt(i)->getParameterID();
                if (std::any_of(S.lanes.begin(), S.lanes.end(), [&](const AutoLane &x) { return x.paramId == l.paramId; })) continue;
                for (int k = 0; k < 60; ++k) l.pts.push_back({k * 0.5, 0.5f + 0.4f * std::sin((float)(k + i)), 0.3f});
                S.lanes.push_back(l);
            }
        proc.autoChanged();
        proc.autoPublish();
        juce::Image img(juce::Image::ARGB, tl->getWidth(), tl->getHeight(), true);
        auto ms = [&](bool whole)
        {
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            constexpr int n = 20;
            for (int i = 0; i < n; ++i)
            {
                if (whole) proc.autoChanged();
                juce::Graphics g(img);
                if (!whole) g.reduceClipRegion(juce::Rectangle<int>(400 + 2 * i, 0, 12, img.getHeight()));
                tl->paint(g);
            }
            return (juce::Time::getMillisecondCounterHiRes() - t0) / n;
        };
        const double all = ms(true);
        ms(false);
        const double strip = ms(false);
        say(juce::String((int)S.lanes.size()) + " lanes: the whole timeline " + n2(all) + " ms, a step of the clock " + n2(strip) + " ms", S.lanes.size() == 32 && strip < all * 0.5);
        // all 32 reach the parameters
        proc.autoSeek(2.0);
        run(0.1);
        const bool last = !std::isnan(proc.getAutomatedNorm(proc.getParamIndex(S.lanes.back().paramId)));
        say("the 32nd lane plays", last);
        const auto back = autoFromTree(autoToTree(S));
        say("32 lanes saved and loaded", back.lanes.size() == 32);
    }
}
