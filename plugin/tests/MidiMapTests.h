#pragma once
// The presets of the MIDI assignments and the link to a Launch Control XL 3, with a pretended device
// (RYSUM_ONLY_MIDI: only these; RYSUM_LAUNCH_REAL as well: the device plugged in here, for some seconds).
#include "LaunchLink.h"
#include "PluginEditor.h"

#include <iostream>
#include <set>

inline void midiMapTests(RysumProcessor &proc, juce::Component &content)
{
    using P = RysumProcessor;
    auto say = [](const juce::String &what, bool ok) { std::cout << "midi: " << what << (ok ? "  ok" : "  FAIL") << std::endl; };
    auto spin = [](int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); };
    auto par = [&](const char *id) { return proc.apvts.getParameter(id); };
    const auto novation = P::midiPresetNames(false)[0];
    auto count = [&]
    {
        int n = 0;
        for (int i = 0; i < P::kNumMidiMaps; ++i) n += proc.getMidiMap(i).param >= 0 && proc.getMidiMap(i).cc >= 0;
        return n;
    };

    // every built-in preset: whole, every parameter and every button on screen is there
    for (const auto &name : P::midiPresetNames(false))
    {
        const auto t = P::midiPreset(name, false);
        int maps = 0, buttons = 0, found = 0;
        std::set<int> codes;
        bool twice = false;
        juce::String missing;
        for (auto e : t)
        {
            if (e.hasType("NAME")) continue;
            const bool b = e.hasType("BUTTON");
            const int code = (int)e[b ? "code" : "cc"];
            // (several on one control: only the macros, on their faders and buttons)
            const bool macro = code >= P::launchCode(8, 0) && code < P::launchCode(9, 0);
            twice = twice || (!codes.insert(code).second && !macro);
            if (b)
            {
                ++buttons;
                if (rysum::ui::findButton(content, e["target"].toString()) != nullptr) ++found;
                else missing << " " << e["target"].toString();
            }
            else
            {
                ++maps;
                if (proc.getParamIndex(e["param"].toString()) < 0) missing << " " << e["param"].toString();
            }
        }
        const bool loaded = proc.loadMidiPreset(name, false);
        say("preset " + name + ": " + juce::String(maps) + " controls, " + juce::String(buttons) + " buttons on screen" +
                (missing.isEmpty() ? juce::String() : ", missing:" + missing),
            loaded && missing.isEmpty() && found == buttons && !twice && count() == maps && !proc.midiPresetChanged() &&
                proc.getMidiPresetName() == name);
    }

    // the table behind the printed guide (scripts/make_launch_guide.py): what every control does, in the words of the program
    if (const auto to = juce::SystemStats::getEnvironmentVariable("RYSUM_LAUNCH_DUMP", {}); to.isNotEmpty())
    {
        proc.loadMidiPreset(novation, false);
        juce::Array<juce::var> pages;
        for (int page = 0; page < P::kLaunchPages; ++page)
        {
            juce::Array<juce::var> list;
            for (int i = 0; i < P::kLaunchControls; ++i)
            {
                juce::StringArray params, ids;
                bool toggle = false, hold = false;
                float lo = 0.0f, hi = 1.0f;
                for (int s = 0; s < P::kNumMidiMaps; ++s)
                    if (const auto m = proc.getMidiMap(s); m.param >= 0 && m.cc == P::launchCode(page, i))
                    {
                        auto *p = dynamic_cast<juce::AudioProcessorParameterWithID *>(proc.getParameters()[m.param]);
                        params.add(rysum::trText(p->getName(64)));
                        ids.add(p->getParameterID());
                        toggle = m.toggle;
                        hold = !m.toggle && juce::exactlyEqual(m.lo, m.hi);
                        lo = m.lo;
                        hi = m.hi;
                    }
                for (int s = 0; s < P::kNumButtonMaps; ++s)
                    if (const auto b = proc.getButtonMap(s); b.code == P::launchCode(page, i) && b.target.isNotEmpty())
                        params.add(proc.buttonTargetName(b.target));
                auto *o = new juce::DynamicObject();
                o->setProperty("name", rysum::tr(proc.getLaunchName(P::launchCode(page, i))));
                o->setProperty("params", params);
                o->setProperty("ids", ids);
                o->setProperty("toggle", toggle);
                o->setProperty("hold", hold);
                o->setProperty("lo", lo);
                o->setProperty("hi", hi);
                list.add(juce::var(o));
            }
            auto *o = new juce::DynamicObject();
            o->setProperty("page", rysum::tr(proc.getLaunchPageName(page)));
            o->setProperty("controls", list);
            pages.add(juce::var(o));
        }
        say("table of the guide written", juce::File(to).replaceWithText(juce::JSON::toString(juce::var(pages))));
    }

    // the user's own: saved, changed, gone back to; what is in no preset is kept
    {
        P::midiPresetFolder().deleteRecursively(); // (the tests' own folder: RYSUM_MIDI_DIR)
        proc.loadMidiPreset(novation, false);
        auto m = proc.getMidiMap(1000);
        m.param = proc.getParamIndex("master"); m.cc = 99; m.lo = 0.25f;
        proc.setMidiMap(1000, m);
        const bool changed = proc.midiPresetChanged();
        const bool saved = proc.saveMidiPreset("Test 1") && !proc.midiPresetChanged() && proc.isMidiPresetOwn();
        proc.clearMidiMap(1000);
        const bool again = proc.midiPresetChanged();
        proc.loadMidiPreset("Leer", false);
        const bool empty = count() == 0 && !proc.isLaunchOn();
        const auto own = P::midiPresetNames(true);
        const bool back = proc.loadMidiPreset("Test 1", true) && proc.getMidiMap(1000).cc == 99 &&
                          std::abs(proc.getMidiMap(1000).lo - 0.25f) < 1e-4f && proc.isLaunchOn();
        say("own presets: " + own.joinIntoString(", "), changed && saved && again && empty && back && own.size() == 2);
        juce::MemoryBlock mb;
        proc.getStateInformation(mb);
        proc.loadMidiPreset("Leer", false);
        proc.setStateInformation(mb.getData(), (int)mb.getSize());
        say("a project brings its assignments, preset and pages back: " + proc.getMidiPresetName() + ", " + proc.getLaunchPageName(11),
            proc.getMidiMap(1000).cc == 99 && proc.getMidiPresetName() == "Test 1" && proc.getLaunchPageName(11) == "3D-Saal" && proc.isLaunchOn());
    }

    // ---- the link, with a pretended device
    proc.loadMidiPreset(novation, false);
    proc.setLaunchOn(false); // (no port is opened for the tests)
    proc.launchPage = 0;
    std::vector<juce::MidiMessage> out;
    auto sent = [&](std::function<bool(const juce::MidiMessage &)> f) { return (int)std::count_if(out.begin(), out.end(), f); };
    auto text = [&](int target, int field)
    {
        // the last text sent for this field of the screen
        for (auto it = out.rbegin(); it != out.rend(); ++it)
        {
            const auto *d = it->getSysExData();
            const int n = it->isSysEx() ? it->getSysExDataSize() : 0;
            if (n >= 8 && d[5] == 6 && d[6] == target && d[7] == field) return juce::String::fromUTF8((const char *)d + 8, n - 8);
        }
        return juce::String("?");
    };
    auto led = [&](int cc)
    {
        for (auto it = out.rbegin(); it != out.rend(); ++it)
        {
            const auto *d = it->getSysExData();
            if (it->isSysEx() && it->getSysExDataSize() == 11 && d[5] == 1 && d[7] == cc) return (int)d[8] + d[9] + d[10];
        }
        return -1;
    };
    auto is = [](const juce::MidiMessage &m, int a, int b, int c)
    { const auto *d = m.getRawData(); return m.getRawDataSize() == 3 && d[0] == a && d[1] == b && d[2] == c; };
    {
        for (int s = 0; s < rysum::kNumStops; ++s) par(P::stopParamId(s).toRawUTF8())->setValueNotifyingHost(0.0f);
        par("vol7")->setValueNotifyingHost(0.5f);
        rysum::LaunchLink link(proc, [&](const juce::MidiMessage &m) { out.push_back(m); });
        auto cc = [&](int ch, int num, int v) { link.receiveForTest(juce::MidiMessage::controllerEvent(ch, num, v)); };
        link.stepForTest();
        say("DAW mode on, encoders without ends: " + text(13, 0) + " / " + text(13, 1) + " / " + text(13, 2) + ", at rest " + text(0x35, 1),
            sent([&](auto &m) { return is(m, 0x9f, 0x0c, 0x7f); }) == 1 && sent([&](auto &m) { return is(m, 0xb6, 0x45, 0x7f); }) == 1 &&
                text(13, 0) == "Praestant 16'" && text(13, 1).isNotEmpty() && text(0x35, 1).isNotEmpty());
        bool ascii = true;
        size_t longest = 0;
        for (auto &m : out)
        {
            for (int i = 1; m.isSysEx() && i < m.getRawDataSize() - 1; ++i) ascii = ascii && m.getRawData()[i] < 128;
            longest = juce::jmax(longest, (size_t)m.getRawDataSize());
        }
        const size_t first = out.size();
        link.stepForTest();
        say(juce::String((int)first) + " messages to begin with, all seven bits, the longest " + juce::String((int)longest) + " bytes; then none while nothing changes",
            ascii && out.size() == first && longest < 40);

        cc(16, 77, 64 + 10);
        const float up = par("vol7")->getValue();
        cc(7, 63, 127); cc(16, 77, 64 - 10); cc(7, 63, 0);
        const float fine = par("vol7")->getValue();
        say("an encoder goes on from the value: 0.5 -> " + juce::String(up, 3) + ", with Shift " + juce::String(fine, 3) + ", screen " + text(13, 2),
            std::abs(up - 0.5f - 10.0f / 127.0f) < 0.006f && std::abs(up - fine - 1.0f / 127.0f) < 0.006f);

        // a fader takes over only where the value is
        par("swind7")->setValueNotifyingHost(0.6f);
        link.stepForTest();
        cc(16, 5, 10); cc(16, 5, 40);
        const float still = par("swind7")->getValue();
        const auto hint = text(5, 2);
        cc(16, 5, 90);
        const float caught = par("swind7")->getValue();
        cc(16, 5, 50);
        const float led1 = par("swind7")->getValue();
        par("swind7")->setValueNotifyingHost(0.9f); // (a patch)
        link.stepForTest();
        cc(16, 5, 45);
        const float held = par("swind7")->getValue();
        say("a fader waits (" + hint + "), then holds the value: " + juce::String(still, 2) + " " + juce::String(caught, 2) + " " +
                juce::String(led1, 2) + ", after a jump " + juce::String(held, 2),
            std::abs(still - 0.6f) < 0.01f && hint.startsWith("^") && std::abs(caught - 90.0f / 127.0f) < 0.01f &&
                std::abs(led1 - 50.0f / 127.0f) < 0.01f && std::abs(held - 0.9f) < 0.01f);

        link.stepForTest();
        const int dark = led(37);
        cc(1, 37, 127); cc(1, 37, 0);
        const bool on = par("stop7")->getValue() > 0.5f;
        const int bright = led(37);
        cc(1, 37, 127); cc(1, 37, 0);
        say("a button pulls the stop and its light says so: " + juce::String(dark) + " -> " + juce::String(bright),
            on && par("stop7")->getValue() < 0.5f && bright > 4 * juce::jmax(1, dark));
        par("stop0")->setValueNotifyingHost(1.0f);
        link.stepForTest();
        say("a stop pulled with the mouse lights up", led(38) == bright);
        par("stop0")->setValueNotifyingHost(0.0f);

        // straight to a page with Shift, and one on with Page
        cc(7, 63, 127);
        const int here = led(37), named = led(38), freePage = led(52);
        cc(1, 47, 127); cc(1, 47, 0); cc(7, 63, 0);
        const bool jumped = link.page() == 10;
        cc(1, 107, 127); cc(1, 107, 0);
        link.stepForTest();
        say("Shift shows the pages (" + juce::String(here) + " " + juce::String(named) + " " + juce::String(freePage) + ") and goes to one", jumped && here > named && named > 0 && freePage == 0);
        say("Page: " + text(0x35, 0) + " " + text(0x35, 1) + ", encoder " + text(13, 0) + " / " + text(13, 1) + " / " + text(13, 2) + ", figure " + text(29, 2),
            link.page() == 11 && text(29, 0).isNotEmpty());
        const float day = par("lookDay")->getValue();
        cc(16, 77, 64 + 30);
        say("the same encoder is another parameter there", par("lookDay")->getValue() > day + 0.2f || day > 0.9f);
        par("lookDay")->setValueNotifyingHost(day);
        // a list of figures: a few steps to each
        par("choreoPattern")->setValueNotifyingHost(0.0f);
        link.stepForTest();
        for (int i = 0; i < 5; ++i) cc(16, 93, 65);
        const float fig = par("choreoPattern")->convertFrom0to1(par("choreoPattern")->getValue());
        say("a list goes on by one in five steps: " + juce::String(fig), std::abs(fig - 1.0f) < 0.01f);
        par("choreoPattern")->setValueNotifyingHost(0.0f);

        // buttons on screen (the window is open here)
        const bool darkWas = proc.walkDark;
        const int choreoWas = proc.engine.choreoUiCount.load();
        cc(1, 52, 127); cc(1, 52, 0); // light
        cc(1, 46, 127); cc(1, 46, 0); // choreography
        spin(400);
        say("buttons on screen: " + text(0x36, 1) + ", light " + juce::String((int)proc.walkDark), proc.walkDark != darkWas && proc.engine.choreoUiCount.load() == choreoWas + 1);
        cc(1, 52, 127); cc(1, 52, 0);
        spin(300);

        // held: there while the button is down, then what was before
        auto go = [&](int page) { while (link.page() > page) cc(1, 106, 127); while (link.page() < page) cc(1, 107, 127); link.stepForTest(); };
        go(1);
        par("swind0")->setValueNotifyingHost(0.3f);
        link.stepForTest();
        cc(1, 46, 127);
        const float blown = par("swind0")->getValue();
        const auto blownText = text(0x36, 1);
        cc(1, 107, 127); // (the page changes while it is held)
        say("full wind while held (" + blownText + "): " + juce::String(blown, 2) + ", then " + juce::String(par("swind0")->getValue(), 2) + " again",
            blown > 0.99f && std::abs(par("swind0")->getValue() - 0.3f) < 0.005f);
        cc(1, 46, 0);

        // one stop in depth: the buttons and Track choose it
        go(7);
        const auto firstStop = text(5, 0) + " " + text(7, 1);
        cc(1, 40, 127); cc(1, 40, 0);
        link.stepForTest();
        const auto second = text(5, 0);
        const float other = par("cloudSpread0")->getValue();
        par("cloudSpread2")->setValueNotifyingHost(0.5f);
        link.stepForTest();
        cc(16, 8, 60); cc(16, 8, 70); cc(16, 8, 100);
        const bool third = std::abs(par("cloudSpread2")->getValue() - 100.0f / 127.0f) < 0.01f && juce::exactlyEqual(other, par("cloudSpread0")->getValue());
        const bool shown = led(40) > 3 * led(39);
        cc(1, 102, 127); cc(1, 102, 0);
        link.stepForTest();
        say("one stop in depth: " + firstStop + ", button 4 " + second + ", Track " + text(5, 0), third && shown && second == "Octave 4'" && text(5, 0) == "Octave 2'");
        {
            const int a = proc.getParamIndex("mod1Amt"), b = proc.getParamIndex("lfo1Rate"), c = proc.getParamIndex("cloudMix0");
            say("only what belongs to a stop follows", proc.paramOfStop(a, 3) == a && proc.paramOfStop(b, 3) == b && proc.paramOfStop(c, 3) == proc.getParamIndex("cloudMix3"));
        }

        // a macro: nothing jumps, all arrive together, and a chosen motion stays
        go(8);
        for (int st = 0; st < 8; ++st) par(P::depthParamId(st).toRawUTF8())->setValueNotifyingHost(0.1f * (float)st);
        const auto fig3 = par("motion3")->convertTo0to1(3.0f);
        for (int st = 0; st < 8; ++st) par(P::motionParamId(st).toRawUTF8())->setValueNotifyingHost(st == 3 ? fig3 : 0.0f);
        link.stepForTest();
        cc(16, 9, 30);
        const bool nothing = std::abs(par("depth5")->getValue() - 0.5f) < 0.005f;
        cc(16, 9, 31);
        const bool little = std::abs(par("depth5")->getValue() - 0.5f) < 0.02f;
        const auto name = text(9, 1) + " " + text(9, 2);
        for (int v = 32; v <= 127; ++v) cc(16, 9, v);
        bool all = true;
        for (int st = 0; st < 8; ++st) all = all && par(P::depthParamId(st).toRawUTF8())->getValue() > 0.99f;
        const bool turning = std::abs(par("motion0")->convertFrom0to1(par("motion0")->getValue()) - 1.0f) < 0.01f && std::abs(par("motion3")->getValue() - fig3) < 1e-4f;
        for (int v = 126; v >= 0; --v) cc(16, 9, v);
        bool back = true;
        for (int st = 0; st < 8; ++st) back = back && std::abs(par(P::depthParamId(st).toRawUTF8())->getValue() - 0.15f) < 0.01f;
        say("macro " + name + ": no jump " + juce::String((int)nothing) + juce::String((int)little) + ", all at the top " + juce::String((int)all) + ", the figures " + juce::String((int)turning) + ", and down " + juce::String((int)back),
            nothing && little && all && turning && back && std::abs(par("motion0")->getValue()) < 1e-4f && std::abs(par("motion3")->getValue() - fig3) < 1e-4f);
        par("cloudMix4")->setValueNotifyingHost(0.2f);
        cc(1, 47, 127);
        const float thrown = par("cloudMix4")->getValue();
        cc(1, 47, 0);
        say("a macro thrown to its end while held: " + juce::String(thrown, 2) + ", then " + juce::String(par("cloudMix4")->getValue(), 2),
            thrown > 0.99f && std::abs(par("cloudMix4")->getValue() - 0.2f) < 0.005f);

        // the device's port is also a MIDI input of the app: its faders are not a second controller (the seventh sends
        // CC 11, the expression pedal's), and a real expression pedal leaves the motor alone, too
        {
            auto played = [&](int channel, int number, int value)
            {
                juce::AudioBuffer<float> audio(juce::jmax(proc.getTotalNumInputChannels(), proc.getTotalNumOutputChannels()), 512);
                audio.clear();
                juce::MidiBuffer midi;
                midi.addEvent(juce::MidiMessage::controllerEvent(channel, number, value), 0);
                proc.processBlock(audio, midi);
                spin(60);
                return par("wind")->getValue();
            };
            const float before = par("wind")->getValue();
            par("wind")->setValueNotifyingHost(0.25f);
            const float touch = played(15, 11, 127), fader = juce::jmax(touch, played(16, 11, 100)), pedal = played(1, 11, 100);
            par("wind")->setValueNotifyingHost(before);
            par("freeze")->setValueNotifyingHost(0.0f);
            proc.launchSideMs = juce::Time::getMillisecondCounter();
            played(1, 66, 127);
            const bool side = par("freeze")->getValue() > 0.5f;
            spin(150);
            played(1, 66, 127);
            const bool sostenuto = par("freeze")->getValue() > 0.5f;
            par("freeze")->setValueNotifyingHost(0.0f);
            say("the device's side button is no sostenuto pedal, a pedal is one", !side && sostenuto);
            say("the seventh fader leaves the motor alone: " + juce::String(fader, 2) + ", an expression pedal the motor: " + juce::String(pedal, 2),
                std::abs(touch - 0.25f) < 0.01f && std::abs(fader - 0.25f) < 0.01f && std::abs(pedal - 0.25f) < 0.01f);
        }

        // learned like any other controller, on the free page
        go(13); // (12 is the Verlauf)
        const int slot = proc.learnMidiFor(proc.getParamIndex("air"));
        cc(16, 78, 65);
        const auto l = proc.getMidiMap(slot);
        cc(16, 78, 64 + 20);
        say("learned: " + P::triggerName(l.cc, l.channel), l.cc == P::launchCode(13, 9) && proc.getLearningSlot() < 0 && text(14, 1) != "-");
        proc.clearMidiMap(slot);
        const int bs = proc.learnButton("@begehen/C Klatschen");
        cc(16, 79, 65); // (an encoder is no button)
        const bool waits = proc.getLearningButton() == bs;
        cc(1, 40, 127); cc(1, 40, 0);
        say("a button on screen learned: " + P::triggerName(proc.getButtonMap(bs).code, 0) + " " + P::buttonTargetName("@begehen/C Klatschen"),
            waits && proc.getButtonMap(bs).code == P::launchCode(13, 35));
        proc.clearButtonMap(bs);
        out.clear();
    }
    say("DAW mode off at the end", sent([&](auto &m) { return is(m, 0x9f, 0x0c, 0x00); }) == 1);
    say("ports: " + juce::String(rysum::LaunchLink::findPort({"Komplete", "LCXL3 1 MIDI", "MIDIIN2 (LCXL3 1 MIDI)", "MIDIIN3 (LCXL3 1 MIDI)"})),
        rysum::LaunchLink::findPort({"Komplete", "LCXL3 1 MIDI", "MIDIIN2 (LCXL3 1 MIDI)"}) == 2 && rysum::LaunchLink::findPort({"MIDIIN2 (Other)", "LCXL3 1 MIDI"}) == -1);

    if (std::getenv("RYSUM_LAUNCH_REAL") != nullptr)
    {
        for (auto &d : juce::MidiInput::getAvailableDevices()) std::cout << "in:  " << d.name << std::endl;
        for (auto &d : juce::MidiOutput::getAvailableDevices()) std::cout << "out: " << d.name << std::endl;
        proc.launchPage = 0;
        proc.setLaunchOn(true);
        for (int i = 0; i < 6; ++i)
        {
            spin(1000);
            std::cout << "real: " << (proc.launchLink() != nullptr ? proc.launchLink()->status() : juce::String("off")) << std::endl;
        }
        say("the device here", proc.launchLink() != nullptr && proc.launchLink()->state() == rysum::LaunchLink::State::connected);
        proc.setLaunchOn(false);
    }
    proc.loadMidiPreset("Leer", false);
}
