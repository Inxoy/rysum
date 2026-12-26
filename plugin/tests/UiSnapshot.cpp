#include <functional>
#include <thread>
// Renders the three views of the editor into PNG files (for checking the UI without a host).
//   RysumUiSnapshot <samples folder> <output folder>
#include "ConsoleView.h"
#include "SpaceGlitchView.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "SpaceView.h"
#include "WalkView.h"
#include "ListenerView.h"
#include "FieldView.h"
#include "MidiMapTests.h"
#include "TimelineTests.h"
#include "WindowTests.h"
#include "SectionTests.h"
#include "VerlaufView.h"
#include "RoomModels.h"
#include "SpatialMeta.h"
#include <set>
#include <typeinfo>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#include <windows.h>
#include <psapi.h>
#undef near
#undef far
#undef small
#endif

namespace rysum
{
// (PanoGpu.cpp: an OpenGL context without a window to be seen)
bool openPanoContext(void *&handle, juce::String &why);
void closePanoContext(void *&handle);
} // namespace rysum

// ---------------------------------------------------------------------------
// layout audit (RYSUM_UI_AUDIT=1): on every page shot, visible sibling controls that lie over one
// another, controls that reach out of their parent, and button / label texts wider than their box
static juce::String auditDesc(juce::Component *c)
{
    juce::String t = typeid(*c).name();
    t = t.fromLastOccurrenceOf("::", false, false).fromLastOccurrenceOf(" ", false, false);
    juce::String text;
    if (auto *b = dynamic_cast<juce::Button *>(c))
        text = b->getButtonText();
    else if (auto *l = dynamic_cast<juce::Label *>(c))
        text = l->getText();
    else if (auto *cb = dynamic_cast<juce::ComboBox *>(c))
        text = cb->getText();
    if (text.isEmpty())
        text = c->getName();
    auto r = c->getBounds();
    return t + " '" + text.substring(0, 40) + "' [" + juce::String(r.getX()) + "," + juce::String(r.getY()) +
           " " + juce::String(r.getWidth()) + "x" + juce::String(r.getHeight()) + "]";
}

static bool auditIsControl(juce::Component *c)
{
    return dynamic_cast<juce::Button *>(c) != nullptr || dynamic_cast<juce::Slider *>(c) != nullptr ||
           dynamic_cast<juce::ComboBox *>(c) != nullptr || dynamic_cast<juce::Label *>(c) != nullptr ||
           dynamic_cast<juce::TextEditor *>(c) != nullptr;
}

static bool auditHasControls(juce::Component *c)
{
    if (auditIsControl(c))
        return true;
    for (auto *ch : c->getChildren())
        if (ch->isVisible() && auditHasControls(ch))
            return true;
    return false;
}

static void auditLayout(juce::Component *c, const juce::String &where, std::set<std::string> &seen, int &found)
{
    auto report = [&](const juce::String &line)
    {
        const std::string key = line.toStdString();
        if (seen.insert(key).second)
        {
            std::cout << "AUDIT " << where << ": " << line << std::endl;
            ++found;
        }
    };
    const auto kids = c->getChildren();
    for (int i = 0; i < kids.size(); ++i)
    {
        auto *a = kids[i];
        if (!a->isVisible() || a->getWidth() <= 0 || a->getHeight() <= 0)
            continue;
        // out of the parent (cut off)
        const auto pr = c->getLocalBounds();
        const auto ar = a->getBounds();
        // (a scrolled list inside its viewport is meant to be larger)
        if (auditHasControls(a) && !pr.expanded(2).contains(ar) &&
            dynamic_cast<juce::Viewport *>(c->getParentComponent()) == nullptr)
            report("OUTSIDE " + auditDesc(a) + " in " + auditDesc(c));
        // text wider than its box
        if (auto *l = dynamic_cast<juce::Label *>(a))
        {
            const auto f = l->getFont();
            const auto bd = l->getBorderSize();
            const float tw = juce::GlyphArrangement::getStringWidth(f, l->getText());
            const int avail = l->getWidth() - bd.getLeftAndRight();
            if (l->getText().isNotEmpty() && tw > (float)avail * (float)juce::jmax(1, (int)(l->getHeight() / juce::jmax(1.0f, f.getHeight()))) + 1.0f &&
                l->getMinimumHorizontalScale() >= 0.99f)
                report("TEXT-CUT " + auditDesc(a) + " needs " + juce::String((int)tw) + " px");
        }
        if (auto *row = dynamic_cast<rysum::ui::ParamRow *>(a))
            if (const int lack = row->titleShortfall(); lack > 2)
                report("ROW-SQUEEZED " + auditDesc(a) + " '" + row->titleText() + "' lacks " + juce::String(lack) +
                       " px beside its value");
        if (auto *b = dynamic_cast<juce::TextButton *>(a))
        {
            const auto f = b->getLookAndFeel().getTextButtonFont(*b, b->getHeight());
            const float tw = juce::GlyphArrangement::getStringWidth(f, b->getButtonText());
            if (b->getButtonText().isNotEmpty() && tw > (float)b->getWidth() - 4.0f)
                report("TEXT-CUT " + auditDesc(a) + " needs " + juce::String((int)tw) + " px");
        }
        for (int j = i + 1; j < kids.size(); ++j)
        {
            auto *b = kids[j];
            if (!b->isVisible() || b->getWidth() <= 0 || b->getHeight() <= 0)
                continue;
            const auto in = a->getBounds().getIntersection(b->getBounds());
            if (in.getWidth() < 2 || in.getHeight() < 2)
                continue;
            if (!auditHasControls(a) || !auditHasControls(b))
                continue;
            report("OVERLAP " + auditDesc(a) + " / " + auditDesc(b) + " in " + auditDesc(c));
        }
        auditLayout(a, where, seen, found);
    }
}


/** RYSUM_ONLY_PATCHES=i/n: only the patches, and of them every n-th from the i-th on (n runs side by side) */
static juce::String patchPart()
{
    const char *e = std::getenv("RYSUM_ONLY_PATCHES");
    return e != nullptr ? juce::String(e) : juce::String();
}
static bool inPatchPart(const juce::File &f)
{
    const auto p = patchPart();
    if (p.isEmpty())
        return true;
    const int n = juce::jmax(1, p.fromFirstOccurrenceOf("/", false, false).getIntValue());
    return RysumProcessor::getPatchFiles().indexOf(f) % n == p.getIntValue() % n;
}

class SnapshotApp : public juce::JUCEApplication, private juce::Timer
{
public:
    const juce::String getApplicationName() override
    {
        return "RysumUiSnapshot";
    }
    const juce::String getApplicationVersion() override
    {
        return "0.1";
    }

    void initialise(const juce::String &cmd) override
    {
        // a crash prints where it happened (function names need a build with symbols, e.g.
        // RelWithDebInfo)
        juce::SystemStats::setApplicationCrashHandler(
            [](void *)
            {
                std::cout << "CRASH\n" << juce::SystemStats::getStackBacktrace() << std::endl;
                std::cout.flush();
            });
        // the language: English unless RYSUM_LANG says otherwise - always forced, so the language
        // switch tested here never writes this computer's Documents/Rysum/Sprache.xml
        if (std::getenv("RYSUM_LANG") == nullptr)
        {
#if JUCE_WINDOWS
            _putenv_s("RYSUM_LANG", "en");
#else
            setenv("RYSUM_LANG", "en", 1);
#endif
        }
        // the MIDI assignments and their presets: a folder of the tests' own, never the user's
        if (std::getenv("RYSUM_MIDI_DIR") == nullptr)
        {
            const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                 .getChildFile("rysum-midi-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt()));
            dir.createDirectory();
#if JUCE_WINDOWS
            _putenv_s("RYSUM_MIDI_DIR", dir.getFullPathName().toRawUTF8());
#else
            setenv("RYSUM_MIDI_DIR", dir.getFullPathName().toRawUTF8(), 1);
#endif
        }
        // the recordings too
        if (std::getenv("RYSUM_REC_DIR") == nullptr)
            setRecordingFolder(juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("rysum-aufnahmen-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt())));
        auto args = juce::StringArray::fromTokens(cmd, true);
        if (args.size() < 2)
        {
            std::cout << "usage: RysumUiSnapshot <samples> <outdir>" << std::endl;
            quit();
            return;
        }
        samples = juce::File::getCurrentWorkingDirectory().getChildFile(args[0].unquoted());
        outDir = juce::File::getCurrentWorkingDirectory().getChildFile(args[1].unquoted());
        outDir.createDirectory();
        proc = std::make_unique<RysumProcessor>();
        proc->loadSamples(samples);
        startTimer(100);
    }

    /** RYSUM_ONLY_ACTION: the action's clicks through the processor (no stops, no wind): channel 1 at two
        velocities, MPE notes on channels 2..5, MPE with "Gleiten ueber Pfeifen". Prints the peak of every
        key-down and key-up window. */
    void actionChecks()
    {
        auto say = [](const juce::String &what, bool ok)
        { std::cout << what << (ok ? "  ok" : "  FAIL") << std::endl; };
        proc->setRateAndBufferSizeDetails(48000.0, 512);
        proc->prepareToPlay(48000.0, 512);
        auto setReal = [&](const juce::String &id, float v)
        {
            if (auto *q = proc->apvts.getParameter(id))
                q->setValueNotifyingHost(q->convertTo0to1(v));
        };
        for (int s = 0; s < rysum::kNumStops; ++s)
            setReal(RysumProcessor::stopParamId(s), 0.0f);
        setReal("wind", 0.0f);
        std::cout << "click " << proc->apvts.getRawParameterValue("click")->load() << " releaseClick "
                  << proc->apvts.getRawParameterValue("releaseClick")->load() << std::endl;
        juce::AudioBuffer<float> st(juce::jmax(2, proc->getTotalNumOutputChannels()), 512);
        auto block = [&](juce::MidiBuffer &mb)
        {
            st.clear();
            proc->processBlock(st, mb);
            return st.getMagnitude(0, 0, 512);
        };
        auto scenario = [&](const juce::String &name, int channels, int vel, bool bend, bool require = true)
        {
            int heardD = 0, heardU = 0, n = 0;
            juce::String line;
            for (int k = 0; k < 8; ++k, ++n)
            {
                const int ch = channels == 1 ? 1 : 2 + (k % channels);
                const int note = 48 + 3 * k;
                float pd = 0, pu = 0;
                for (int b = 0; b < 60; ++b) // 0.64 s held
                {
                    juce::MidiBuffer mb;
                    if (b == 0)
                    {
                        if (bend)
                            mb.addEvent(juce::MidiMessage::pitchWheel(ch, 8192), 0);
                        mb.addEvent(juce::MidiMessage::noteOn(ch, note, (juce::uint8)vel), 1);
                    }
                    if (bend && b > 5 && b < 40)
                        mb.addEvent(juce::MidiMessage::pitchWheel(ch, 8192 + (b - 5) * 40), 0);
                    pd = juce::jmax(pd, block(mb));
                }
                for (int b = 0; b < 60; ++b)
                {
                    juce::MidiBuffer mb;
                    if (b == 0)
                        mb.addEvent(juce::MidiMessage::noteOff(ch, note), 0);
                    pu = juce::jmax(pu, block(mb));
                }
                const float dd = juce::Decibels::gainToDecibels(pd, -120.0f), du = juce::Decibels::gainToDecibels(pu, -120.0f);
                line << juce::String(dd, 0) << "/" << juce::String(du, 0) << " ";
                heardD += dd > -60 ? 1 : 0;
                heardU += du > -75 ? 1 : 0; // (the key-up is the quieter recording, at Loslassklick 0.2)
            }
            std::cout << name << ": down/up dB " << line << std::endl;
            say(name + ": " + juce::String(heardD) + "/" + juce::String(n) + " key-down and " + juce::String(heardU) + "/" +
                    juce::String(n) + " key-up clicks heard",
                !require || (heardD == n && heardU == n));
        };
        scenario("channel 1, velocity 100", 1, 100, false);
        scenario("channel 1, velocity 30 (a light touch: quiet and dull, not checked)", 1, 30, false, false);
        setReal("mpe", 1.0f);
        scenario("MPE channels 2..5, bent", 4, 100, true);
        setReal("mpeGlide", 1.0f);
        scenario("MPE + Gleiten ueber Pfeifen, bent", 4, 100, true);
        setReal("mpeGlide", 0.0f);
        setReal("mpe", 0.0f);
    }

    /** RYSUM_ONLY_PERNOTE: Verlauf lanes "mit jedem Anschlag neu" - every key on its own clock, a
        lane for one stop only, a parameter lane restarted by the last key, while no clock runs */
    void perNoteChecks()
    {
        using namespace rysum;
        auto say = [](const juce::String &what, bool ok)
        { std::cout << what << (ok ? "  ok" : "  FAIL") << std::endl; };
        proc->setRateAndBufferSizeDetails(48000.0, 512);
        proc->prepareToPlay(48000.0, 512);
        auto setReal = [&](const juce::String &id, float v)
        {
            if (auto *q = proc->apvts.getParameter(id))
                q->setValueNotifyingHost(q->convertTo0to1(v));
        };
        juce::AudioBuffer<float> st(juce::jmax(2, proc->getTotalNumOutputChannels()), 512);
        auto run = [&](double seconds, std::initializer_list<int> on)
        {
            const int blocks = juce::roundToInt(seconds * 48000.0 / 512.0);
            for (int b = 0; b < blocks; ++b)
            {
                juce::MidiBuffer mb;
                if (b == 0)
                    for (int n : on)
                        mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                st.clear();
                proc->processBlock(st, mb);
            }
        };
        const int sA = kDisplayOrder[1], sB = kDisplayOrder[3];
        for (int s = 0; s < kNumStops; ++s)
            setReal(RysumProcessor::stopParamId(s), (s == sA || s == sB) ? 1.0f : 0.0f);
        // the own clock at 60 BPM, standing still; one per-pipe lane (direction), per note, only stop A:
        // from no change to +180 degrees in 4 beats; a parameter lane per note (the dry level)
        auto &as = proc->getAuto();
        as = AutoSet{};
        as.clock = 1;
        as.tempo = 60.0;
        proc->autoPlay(false);
        AutoLane l;
        l.paramId = pipeTargetId(tgtAz);
        l.perNote = true;
        l.stop = sA;
        l.pts = {{0.0, 0.5f}, {4.0, 1.0f}};
        as.lanes.push_back(l);
        proc->autoChanged();
        proc->autoPublish();
        run(0.5, {});
        run(2.0, {60});      // key 1 at 0 s
        run(1.0, {67});      // key 2 at 2 s; now 3 s
        std::vector<float> a, b;
        for (int k = 0; k < kNumKeys; ++k)
        {
            const float va = proc->engine.modAz[(size_t)sA][(size_t)k].load();
            const float vb = proc->engine.modAz[(size_t)sB][(size_t)k].load();
            if (std::abs(va) > 0.5f)
                a.push_back(va);
            if (std::abs(vb) > 0.5f)
                b.push_back(vb);
        }
        std::sort(a.begin(), a.end());
        juce::String got;
        for (float v : a)
            got << juce::String(v, 1) << " ";
        // key 1 is 3 beats in (0.875 -> +135 degrees), key 2 is 1 beat in (0.625 -> +45 degrees)
        say("Verlauf per note: stop A turned by " + got + "(want 45 and 135, each key on its own clock), stop B by " +
                juce::String((int)b.size()) + " pipes (want none), the own clock standing still",
            a.size() == 2 && std::abs(a[0] - 45.0f) < 4.0f && std::abs(a[1] - 135.0f) < 4.0f && b.empty());
        std::cout << "seconds since the last key (beats): " << juce::String(proc->getAutoSinceKey(), 3) << std::endl;
        say("Verlauf per note: the page's marker counts from the last key (1 beat)",
            std::abs(proc->getAutoSinceKey() - 1.0) < 0.05);
        // saved and loaded again
        const auto back = autoFromTree(autoToTree(as));
        say("Verlauf per note: saved and loaded", back.lanes.size() == 1 && back.lanes[0].perNote && back.lanes[0].stop == sA);

        // an ordinary control per note (a stop's Ausrichtung, which also exists per pipe) and a timed path per note:
        // every pipe from its own key press
        auto release = [&]
        {
            juce::MidiBuffer offs;
            for (int n = 0; n < 128; ++n)
                offs.addEvent(juce::MidiMessage::noteOff(1, n), 0);
            st.clear();
            proc->processBlock(st, offs);
            run(3.0, {});
        };
        release();
        as.lanes.clear();
        AutoLane face;
        face.paramId = RysumProcessor::pipeSndParamId("Face", sA);
        face.perNote = true;
        face.pts = {{0.0, 0.5f}, {4.0, 1.0f}};          // 0 .. +180 degrees in 4 beats
        as.lanes.push_back(face);
        setReal(RysumProcessor::motionParamId(sB), (float)Motion::Drawn);
        AutoLane path;
        path.paramId = autoPathLaneId(sB);
        path.perNote = true;
        path.pts = {{0.0, 0.0f}, {4.0, 1.0f}};
        as.lanes.push_back(path);
        proc->autoChanged();
        proc->autoPublish();
        run(0.5, {});
        run(2.0, {60});
        run(1.0, {67});
        const int k60 = keyIndexForMidi(60), k67 = keyIndexForMidi(67);
        const float f60 = proc->engine.facingShown(sA, k60), f67 = proc->engine.facingShown(sA, k67);
        say("Verlauf per note on a control (Ausrichtung): key 1 faces " + juce::String(f60, 1) + " deg, key 2 " +
                juce::String(f67, 1) + " deg (want 135 and 45), the control itself " +
                juce::String(proc->apvts.getRawParameterValue(face.paramId)->load(), 1),
            std::abs(f60 - 135.0f) < 6.0f && std::abs(f67 - 45.0f) < 6.0f);
        const float p60 = proc->engine.pathPhaseShown(sB, k60), p67 = proc->engine.pathPhaseShown(sB, k67);
        say("Verlauf per note on a timed path: key 1 at " + juce::String(p60, 3) + ", key 2 at " + juce::String(p67, 3) +
                " of the path (want 3 : 1)",
            p67 > 0.05f && std::abs(p60 / p67 - 3.0f) < 0.3f);
        release();
        setReal(RysumProcessor::motionParamId(sB), 0.0f);
        as = AutoSet{};
        proc->autoChanged();
        proc->autoPublish();
    }

    static void setRecordingFolder(const juce::File &f)
    {
#if JUCE_WINDOWS
        _putenv_s("RYSUM_REC_DIR", f.getFullPathName().toRawUTF8());
#else
        setenv("RYSUM_REC_DIR", f.getFullPathName().toRawUTF8(), 1);
#endif
    }
#include "RecorderTests.inc"
    /** RYSUM_ONLY_UNDO: undo / redo and the patch browser */
    /** The motor's knob (RYSUM_ONLY_MOTOR alone; RYSUM_PATCH_DIR = a folder of the tests' own for the factory
        patches): saved sounds from when it also made the wind gust, the patches that want the gusts, every output */
    void motorChecks()
    {
        using namespace rysum;
        auto say = [](const juce::String &what, bool ok) { std::cout << (ok ? "ok   " : "FAIL ") << what << std::endl; };
        auto val = [&](const char *id) { return proc->apvts.getParameter(id)->getValue(); };
        auto near3 = [](float a, float b) { return std::abs(a - b) < 0.003f; };
        juce::MemoryBlock keepAll;
        proc->getStateInformation(keepAll);

        // a state as a version before 12/2026 wrote it: no "windUnruhe"
        auto oldState = [&](float knob, const juce::String &patch, const juce::String &sceneValues = {})
        {
            auto t = proc->makeState(false).createCopy();
            t.removeChild(t.getChildWithProperty("id", "windUnruhe"), nullptr);
            t.getChildWithProperty("id", "wind").setProperty("value", knob, nullptr);
            auto extra = t.getChildWithName("EXTRA");
            extra.setProperty("patch", patch, nullptr);
            extra.removeChild(extra.getChildWithName("SCENES"), nullptr);
            extra.removeChild(extra.getChildWithName("VERLAUF"), nullptr);
            if (sceneValues.isNotEmpty())
            {
                juce::ValueTree scs("SCENES"), sc("SCENE");
                sc.setProperty("slot", 0, nullptr);
                sc.setProperty("values", sceneValues, nullptr);
                scs.appendChild(sc, nullptr);
                extra.appendChild(scs, nullptr);
            }
            return t;
        };
        auto asProject = [&](const juce::ValueTree &t)
        {
            juce::MemoryBlock mb;
            juce::AudioProcessor::copyXmlToBinary(*t.createXml(), mb);
            proc->setStateInformation(mb.getData(), (int)mb.getSize());
        };
        auto inScene = [&](int child, const char *id)
        {
            const auto v = ";" + proc->scenesState().getChild(child)["values"].toString();
            return v.fromFirstOccurrenceOf(";" + juce::String(id) + "=", false, false).getFloatValue();
        };
        asProject(oldState(0.6f, "Mein Klang"));
        say("motor: an old project, the knob at 60 %: the motor as loud as it was (" + juce::String(val("wind"), 3) + "), the wind steady",
            std::abs(motorGainFor(val("wind")) - 1.2f) < 0.02f && juce::exactlyEqual(val("windUnruhe"), 0.0f));
        asProject(oldState(1.0f, "28 Gefrorener Sturm"));
        say("motor: an old project with the patch Gefrorener Sturm keeps its gusts", near3(val("windUnruhe"), 1.0f) && near3(val("wind"), 0.289f));
        asProject(oldState(0.6f, "", "wind=0.100000;air=0.5"));
        const bool quietScene = juce::exactlyEqual(val("windUnruhe"), 0.0f);
        asProject(oldState(0.6f, "", "wind=0.700000;air=0.5"));
        say("motor: an old scene keeps motor and gusts (" + juce::String(inScene(0, "wind"), 3) + ", " + juce::String(inScene(0, "windUnruhe"), 3) + ")",
            quietScene && near3(inScene(0, "wind"), 0.242f) && near3(inScene(0, "windUnruhe"), 0.538f) && near3(val("windUnruhe"), 0.385f));
        {
            const auto f = juce::File::createTempFile(".rysum");
            oldState(0.6f, "Eigener Sturm").createXml()->writeTo(f);
            const bool in = proc->loadPatch(f);
            f.deleteFile();
            say("motor: an old patch of one's own keeps its gusts", in && near3(val("wind"), 0.224f) && near3(val("windUnruhe"), 0.385f));
        }
        {
            // what this version saves comes back as it was
            proc->apvts.getParameter("wind")->setValueNotifyingHost(0.9f);
            proc->apvts.getParameter("windUnruhe")->setValueNotifyingHost(0.0f);
            juce::MemoryBlock mb;
            proc->getStateInformation(mb);
            proc->apvts.getParameter("wind")->setValueNotifyingHost(0.1f);
            proc->setStateInformation(mb.getData(), (int)mb.getSize());
            say("motor: a project of this version comes back unchanged", near3(val("wind"), 0.9f) && juce::exactlyEqual(val("windUnruhe"), 0.0f));
        }
        {
            AutoSet s;
            AutoLane l;
            l.paramId = "wind";
            l.pts = {{0.0, 0.1f}, {8.0, 0.8f}};
            s.lanes.push_back(l);
            auto t = autoToTree(s);
            const auto same = autoFromTree(t);
            t.removeProperty("motor", nullptr);
            const auto old = autoFromTree(t);
            bool ok = same.lanes.size() == 1 && near3(same.lanes[0].pts[1].v, 0.8f) && old.lanes.size() == 2;
            for (const auto &q : old.lanes)
                ok = ok && (q.paramId == "wind" ? near3(q.pts[1].v, 0.258f)
                                                : q.paramId == "windUnruhe" && near3(q.pts[0].v, 0.0f) && near3(q.pts[1].v, 0.692f));
            say("motor: an old curve of the knob becomes one of the motor and one of the gusts", ok);
        }
        if (std::getenv("RYSUM_PATCH_DIR") != nullptr)
        {
            // the factory patches with motor or gusts (scene >= 0: in that scene), from this version's files or
            // older ones alike
            struct Want
            {
                const char *name;
                float motor, gusts;
                int scene;
            };
            for (const auto &w : {Want{"13 Sterbende Orgel", 0.214f, 0.308f, -1}, Want{"26 16\xe2\x80\xb2 Erdbeben", 0.281f, 0.923f, -1},
                                  Want{"28 Gefrorener Sturm", 0.289f, 1.0f, -1}, Want{"47 Geisterorgel", 0.183f, 0.077f, -1},
                                  Want{"39 Undichte Lade", 0.171f, 0.0f, -1}, Want{"148 Kalkant \xe2\x80\x93 Der Atem geht aus", 0.091f, 0.0f, -1},
                                  Want{"231 Tutti in der Kathedrale", 0.112f, 0.0f, -1},
                                  Want{"71 Szenen \xe2\x80\x93 Verfall in vier Stufen", 0.242f, 0.538f, 3},
                                  Want{"228 Vom Solo zum Sturm (Modrad)", 0.258f, 0.692f, 3}})
            {
                const auto name = juce::String::fromUTF8(w.name) + ".rysum";
                auto f = RysumProcessor::getPatchFolder().getChildFile(name);
                if (!f.existsAsFile())
                    f = RysumProcessor::getPatchArchive().getChildFile(name);
                const bool in = f.existsAsFile() && proc->loadPatch(f);
                const float m = w.scene < 0 ? val("wind") : inScene(w.scene, "wind"),
                            g = w.scene < 0 ? val("windUnruhe") : inScene(w.scene, "windUnruhe");
                say("motor: patch " + name + (in ? "" : " (no file)") + ": motor " + juce::String(m, 3) + ", gusts " + juce::String(g, 3),
                    in && near3(m, w.motor) && near3(g, w.gusts));
            }
        }
        // every output format, no stops: the motor is there, and about as loud as in the others
        if (const auto f = RysumProcessor::getPatchFolder().getChildFile("01 Init.rysum"); f.existsAsFile())
            proc->loadPatch(f);
        for (int s = 0; s < kNumStops; ++s)
            proc->apvts.getParameter(RysumProcessor::stopParamId(s))->setValueNotifyingHost(0.0f);
        for (const char *id : {"stopPull", "windUnruhe", "voxOn", "glkOn", "lucOn"})
            proc->apvts.getParameter(id)->setValueNotifyingHost(0.0f);
        auto *out = dynamic_cast<juce::AudioParameterChoice *>(proc->apvts.getParameter("output"));
        juce::AudioBuffer<float> buf(proc->getTotalNumOutputChannels(), 512);
        juce::MidiBuffer none;
        float lo = 0.0f, hi = -200.0f;
        for (int mode = 0; mode < out->choices.size(); ++mode)
        {
            out->setValueNotifyingHost(out->convertTo0to1((float)mode));
            const bool ambi = out->choices[mode].startsWith("AmbiX"), speakers = out->choices[mode] == "Lautsprecher";
            // (AmbiX: W; the loudspeakers: their sum - all play the same low noise, which adds up in amplitude at
            // the listener; else both ears)
            const int nch = ambi ? 1 : speakers ? buf.getNumChannels() : juce::jmin(2, buf.getNumChannels());
            float level[2]{};
            for (int half = 0; half < 2; ++half)
            {
                proc->apvts.getParameter("wind")->setValueNotifyingHost(half == 0 ? 0.0f : 0.5f);
                double acc = 0.0;
                for (int b = 0; b < 400; ++b)
                {
                    if (b % 20 == 0 && b < 200)
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(20); // (the decoders are made there)
                    buf.clear(), proc->processBlock(buf, none);
                    for (int i = 0; i < 512 && b >= 200; ++i)
                    {
                        double sum = 0.0;
                        for (int c = 0; c < nch; ++c)
                        {
                            const double x = buf.getSample(c, i);
                            sum += x;
                            acc += speakers ? 0.0 : x * x;
                        }
                        acc += speakers ? sum * sum : 0.0;
                    }
                }
                level[half] = juce::Decibels::gainToDecibels((float)std::sqrt(acc / (200.0 * 512.0)), -200.0f);
            }
            say("motor in " + out->choices[mode] + ": " + juce::String(level[1], 1) + " dB at 50 %, " + juce::String(level[0], 1) + " dB at 0 %",
                level[1] > -52.0f && level[0] < -120.0f);
            lo = juce::jmin(lo, level[1]);
            hi = juce::jmax(hi, level[1]);
        }
        say("motor: all formats within " + juce::String(hi - lo, 1) + " dB", hi - lo < 9.0f);
        proc->setStateInformation(keepAll.getData(), (int)keepAll.getSize());
    }

    /** ... and the pages it is on, in the language of RYSUM_LANG */
    void motorShots()
    {
        editor.reset(dynamic_cast<RysumEditor *>(proc->createEditor()));
        editor->setSize(1280, 820);
        auto shot = [&](const juce::String &name)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
            const auto img = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
            const auto f = outDir.getChildFile(name + "_" + juce::String(std::getenv("RYSUM_LANG")) + ".png");
            f.deleteFile();
            juce::FileOutputStream os(f);
            juce::PNGImageFormat().writeImageToStream(img, os);
        };
        std::function<juce::TextButton *(juce::Component &)> tabButton = [&](juce::Component &at) -> juce::TextButton *
        {
            for (auto *k : at.getChildren())
            {
                if (auto *b = dynamic_cast<juce::TextButton *>(k); b != nullptr && (b->getButtonText() == "Lebendige Orgel" || b->getButtonText() == rysum::tr("Lebendige Orgel")))
                    return b;
                if (auto *b = tabButton(*k))
                    return b;
            }
            return nullptr;
        };
        if (auto *c = dynamic_cast<RysumContent *>(editor->getChildComponent(0)))
        {
            proc->apvts.getParameter("wind")->setValueNotifyingHost(0.5f);
            c->showView(0);
            shot("motor_spieltisch");
            c->showView(3);
            shot("motor_klang");
            c->showView(4);
            if (auto *b = tabButton(*c))
                b->triggerClick();
            shot("motor_lebendige_orgel");
        }
        editor.reset();
    }

    void undoAndBrowserChecks()
    {
        using namespace rysum;
        auto say = [](const juce::String &what, bool ok) { std::cout << (ok ? "ok   " : "FAIL ") << what << std::endl; };
        auto spin = [](int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); };
        auto val = [&](const char *id) { return proc->apvts.getParameter(id)->getValue(); };
        auto knob = [&](const char *id, float v)
        {
            auto *q = proc->apvts.getParameter(id);
            q->beginChangeGesture();
            q->setValueNotifyingHost(v);
            q->endChangeGesture();
        };
        spin(1500);
        proc->undoReset = true;
        spin(200);
        say("undo: nothing to undo at first", proc->undoLabel().isEmpty() && !proc->undoOnce());
        const float v0 = val("vol1"), s0 = val("stop1");
        knob("vol1", 0.2f); knob("vol1", 0.3f); knob("vol1", 0.4f);
        spin(600);
        const auto label = proc->undoLabel();
        knob("stop1", s0 > 0.5f ? 0.0f : 1.0f);
        spin(600);
        proc->undoOnce();
        const bool one = std::abs(val("stop1") - s0) < 1e-5f && std::abs(val("vol1") - 0.4f) < 1e-2f;
        proc->undoOnce();
        say("undo: one step a move (" + label + "), two steps back", one && std::abs(val("vol1") - v0) < 1e-5f && proc->undoLabel().isEmpty());
        proc->redoOnce(); proc->redoOnce();
        say("redo: both again", std::abs(val("vol1") - 0.4f) < 1e-2f && std::abs(val("stop1") - s0) > 0.5f && proc->redoLabel().isEmpty());
        // what the host moves is no step, and undo leaves it alone
        const auto version = proc->undoVersion;
        proc->undoHandMs = 0;
        proc->apvts.getParameter("vol2")->setValueNotifyingHost(0.33f);
        spin(600);
        const bool still = proc->undoVersion == version;
        knob("vol3", 0.1f);
        proc->undoOnce();
        say("undo: the host's automation makes no step and stays", still && std::abs(val("vol2") - 0.33f) < 1e-2f);
        // whole patches, dice, routes, pipes, a room, lanterns
        auto whole = [&]
        {
            juce::StringArray l;
            for (auto *q : proc->prmList) l.add(juce::String(q->getValue(), 4));
            return l.joinIntoString(" ") + proc->undoExtra().toXmlString();
        };
        auto roundTrip = [&](const juce::String &what, std::function<void()> act)
        {
            spin(500);
            const auto a = whole();
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            act();
            spin(600);
            const auto b = whole();
            const int steps = (int)proc->undoSteps.size();
            const double t1 = juce::Time::getMillisecondCounterHiRes();
            const bool did = proc->undoOnce();
            const double ms = juce::Time::getMillisecondCounterHiRes() - t1;
            const auto back = whole();
            proc->redoOnce();
            const auto again = whole();
            juce::ignoreUnused(t0, steps);
            if (back != a || again != b)
            {
                outDir.getChildFile("undo_a.txt").replaceWithText(back != a ? a : b);
                outDir.getChildFile("undo_b.txt").replaceWithText(back != a ? back : again);
            }
            say("undo: " + what + " (changed " + juce::String((int)(a != b)) + ", back " + juce::String((int)(back == a)) + ", again " + juce::String((int)(again == b)) + ", " +
                    juce::String(ms, 0) + " ms)", did && a != b && back == a && again == b);
        };
        auto patch = [&](const char *start)
        {
            for (const auto &f : RysumProcessor::getPatchFiles())
                if (f.getFileName().startsWith(start)) return f;
            return juce::File();
        };
        roundTrip("a patch", [&] { proc->loadPatch(patch("83 ")); });
        roundTrip("a patch that brings a room", [&] { proc->loadPatch(patch("198 ")); });
        roundTrip("a patch with scenes", [&] { proc->loadPatch(patch("68 ")); });
        roundTrip("the scenes' control", [&] { knob("sceneMorph", 1.0f); });
        roundTrip("the dice", [&] { proc->dice(true, true); });
        roundTrip("a route", [&] { proc->undoHand(); proc->setRoute(3, 1, 2); });
        roundTrip("pipes muted and moved", [&] { proc->undoHand(); proc->engine.muted[1][5] = true; proc->engine.baseAz[1][7] = 33.0f; });
        roundTrip("a lantern", [&] { proc->undoHand(); proc->walkLanterns.push_back({1.0f, 2.0f, 1.5f}); });
        {
            // the 3D Saal's own keys: K hangs a lantern, and with no pipe moved by hand Ctrl+Z is the window's
            rysum::ui::WalkView wv(*proc);
            wv.setSize(800, 500);
            const juce::KeyPress k('k', juce::ModifierKeys::noModifiers, 'k');
            roundTrip("the key K in the 3D Saal", [&] { wv.keyPressed(k); });
            say("undo: Ctrl+Z in the 3D Saal goes on to the window", !wv.keyPressed(juce::KeyPress('z', juce::ModifierKeys::ctrlModifier, 0)));
        }
        roundTrip("a floor's material", [&] { proc->undoHand(); proc->setSurfaceMaterial(0, kSurfFloor, 2); });
        {
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            for (int i = 0; i < 20; ++i) { proc->undoHand(); proc->undoCommit(); }
            const double ms = (juce::Time::getMillisecondCounterHiRes() - t0) / 20.0;
            say("undo: a click costs " + juce::String(ms, 1) + " ms", ms < 25.0);
        }
        // the browser
        auto *c = dynamic_cast<RysumContent *>(editor->getChildComponent(0));
        auto &b = c->patchBrowser();
        const auto favFile = RysumProcessor::getPatchFolder().getParentDirectory().getChildFile("Favoriten.txt");
        const bool hadFav = favFile.existsAsFile();
        const auto keep = favFile.loadFileAsString();
        auto shot = [&](const char *name)
        {
            c->tick();
            const auto img = editor->createComponentSnapshot(editor->getLocalBounds());
            auto f = outDir.getChildFile(name);
            f.deleteFile();
            juce::FileOutputStream os(f);
            juce::PNGImageFormat().writeImageToStream(img, os);
        };
        c->showPatchMenu();
        const auto allNames = b.shownForTest();
        int texts = 0;
        for (const auto &g : RysumProcessor::getPatchGroups())
            for (const auto &f : g.files) texts += RysumProcessor::isFactoryPatch(f.getFileNameWithoutExtension()) ? 1 : 0;
        say("browser: " + juce::String(allNames.size()) + " patches (" + juce::String(texts) + " of the factory), the archive apart", allNames.size() >= texts && texts == 82);
        b.searchForTest("modrad sonne");
        const auto found = b.shownForTest();
        say("browser: \"modrad sonne\" finds " + found.joinIntoString(" | "), found.size() >= 3 && found.size() < 8);
        b.searchForTest("zzzz");
        const bool none = b.shownForTest().isEmpty();
        b.searchForTest("");
        say("browser: nonsense finds nothing, an empty search everything again", none && b.shownForTest() == allNames);
        b.searchForTest("Kometen");
        b.clickForTest(0);
        say("browser: a click loads " + proc->getPatchName(), proc->getPatchName().startsWith("225 "));
        const bool was = rysum::ui::PatchBrowser::isFavourite(proc->getPatchName());
        b.starForTest(0);
        const bool now = rysum::ui::PatchBrowser::isFavourite(proc->getPatchName());
        b.themeForTest(1);
        say("browser: the star keeps it, the favourites show it", was != now && b.shownForTest().contains(proc->getPatchName()) == now);
        shot("browser_favourites.png");
        b.themeForTest(0);
        const auto lang = rysum::language();
        shot("browser_all.png");
        b.themeForTest(3);
        shot("browser_theme.png");
        c->showPatchMenu();
        say("browser: closed again", !b.isVisible());
        juce::ignoreUnused(lang);
        if (hadFav) favFile.replaceWithText(keep, false, false, "\n"); else favFile.deleteFile();
        shot("header.png");
    }

    /** RYSUM_ONLY_WALK: only the 3D view ("Begehen"), in several rooms and from several places
        (RYSUM_WALK_OBJ = a model to load as well) */
    void walkShots()
    {
        proc->setRateAndBufferSizeDetails(48000.0, 512);
        proc->prepareToPlay(48000.0, 512);
        auto setReal = [&](const juce::String &id, float v)
        {
            if (auto *q = proc->apvts.getParameter(id))
                q->setValueNotifyingHost(q->convertTo0to1(v));
        };
        juce::AudioBuffer<float> st(
            juce::jmax(2, proc->getTotalNumInputChannels(), proc->getTotalNumOutputChannels()),
            512);
        auto run = [&](int blocks, std::initializer_list<int> on)
        {
            for (int b = 0; b < blocks; ++b)
            {
                juce::MidiBuffer mb;
                if (b == 0)
                    for (int n : on)
                        mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                st.clear();
                proc->processBlock(st, mb);
            }
        };
        setReal("simOn", 1.0f);
        juce::SharedResourcePointer<rysum::ui::Assets> assets; // (fonts: alive while an editor is)
        juce::SharedResourcePointer<rysum::ui::LookAndFeel> lnf;
        rysum::ui::WalkView wv(*proc);
        wv.setLookAndFeel(&lnf.get());
        wv.setSize(1280, 760);
        wv.setTestMode(true);
        wv.setVisible(true);
        auto shot = [&](const juce::String &name)
        {
            auto img = wv.createComponentSnapshot(wv.getLocalBounds(), true, 1.0f);
            juce::PNGImageFormat png;
            auto f = outDir.getChildFile(name);
            f.deleteFile();
            juce::FileOutputStream os(f);
            png.writeImageToStream(img, os);
            std::cout << "wrote " << f.getFullPathName() << "  (" << wv.renderStats() << ")"
                      << std::endl;
        };
        if (std::getenv("RYSUM_WALK_VR") != nullptr)
        {
            vrHeadsetShots(wv, setReal, run);
            wv.setLookAndFeel(nullptr);
            return;
        }
        if (std::getenv("RYSUM_WALK_HANDS") != nullptr)
        {
            // (only the controllers' gestures)
            for (int s = 0; s < rysum::kNumStops; ++s) setReal(RysumProcessor::stopParamId(s), s == 0 ? 1.0f : 0.0f);
            run(20, {});
            namespace xv = rysum::vr;
            xv::Located v;
            v.valid = v.floor = true;
            v.head.py = 1.6f;
            for (int e = 0; e < 2; ++e) { v.eye[e].pose = v.head; v.eye[e].pose.px = e == 0 ? -0.032f : 0.032f; v.eye[e].fov = {-1.0f, 1.0f, -1.0f, 1.0f}; }
            vrHandChecks(wv, setReal, run, v);
            wv.setLookAndFeel(nullptr);
            return;
        }
        if (std::getenv("RYSUM_WALK_360") != nullptr)
        {
            pano360Checks(wv, setReal);
            wv.setLookAndFeel(nullptr);
            return;
        }
        if (std::getenv("RYSUM_WALK_GLITCH") != nullptr)
        {
            glitchChecks(wv, setReal, run, shot);
            wv.setLookAndFeel(nullptr);
            return;
        }
        if (const char *which = std::getenv("RYSUM_WALK_PHOTO"))
        {
            photoChecks(wv, setReal, run, which);
            wv.setLookAndFeel(nullptr);
            return;
        }
        if (std::getenv("RYSUM_THUMB_SHOTS") != nullptr)
        {
            // pictures without any controls, for thumbnails and covers (videos/thumbnails/make_thumbnails.py):
            // the Klangfeld in black and white, and the Saal with the light off as 360 degree pictures
            auto save = [&](const juce::Image &img, const juce::String &name)
            {
                auto f = outDir.getChildFile(name);
                f.deleteFile();
                juce::FileOutputStream os(f);
                juce::PNGImageFormat().writeImageToStream(img, os);
                std::cout << "wrote " << f.getFullPathName() << std::endl;
            };
            setReal(RysumProcessor::stopParamId(6), 1.0f);
            setReal(RysumProcessor::stopParamId(2), 1.0f);
            setReal(RysumProcessor::stopParamId(0), 1.0f);
            const std::vector<std::vector<int>> chords{{36, 43, 48, 55, 60, 64, 67}, {50, 57, 62, 65}, {41, 48, 53, 56, 60}, {38, 45, 52, 59, 66}};
            auto hold = [&](const std::vector<int> &notes, int blocks)
            {
                juce::MidiBuffer mb;
                for (int n : notes)
                    mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                st.clear();
                proc->processBlock(st, mb);
                run(blocks, {});
            };
            auto release = [&]()
            {
                juce::MidiBuffer mb;
                mb.addEvent(juce::MidiMessage::allNotesOff(1), 0);
                st.clear();
                proc->processBlock(st, mb);
                run(20, {});
            };
            {
                rysum::ui::FieldView fv(*proc);
                fv.setLookAndFeel(&lnf.get());
                fv.setTestMode(true);
                fv.setSize(1920, 1080);
                fv.setVisible(true);
                setReal("fieldMono", 1.0f);
                struct FieldShot { int shape; int chord; float yaw, pitch, zoom, waves, echo, trails; };
                const FieldShot shots[] = {{0, 0, 0, 20, 1.0f, 0.7f, 0.5f, 0.6f},  {0, 1, -40, 60, 1.3f, 1.0f, 1.0f, 1.0f},
                                           {6, 2, 90, 10, 1.6f, 1.0f, 0.5f, 1.0f}, {3, 3, 180, 80, 1.0f, 0.4f, 1.0f, 1.0f},
                                           {1, 0, 30, -10, 2.0f, 1.0f, 0.0f, 1.0f}, {5, 2, -120, 45, 0.8f, 1.0f, 1.0f, 0.3f},
                                           {2, 1, 60, 30, 2.4f, 0.0f, 1.0f, 1.0f},  {7, 3, -70, 5, 1.2f, 1.0f, 0.7f, 1.0f}};
                int i = 0;
                for (const auto &s : shots)
                {
                    setReal(RysumProcessor::roomParamId(0, "Shape"), (float)s.shape);
                    setReal("fieldWaves", s.waves);
                    setReal("fieldEcho", s.echo);
                    setReal("fieldTrails", s.trails);
                    fv.setOrbitForTest(s.yaw, s.pitch, s.zoom);
                    hold(chords[(size_t)s.chord], 0);
                    for (int f = 0; f < 40; ++f)
                    {
                        run(2, {});
                        fv.stepForTest(1, 1.0 / 30.0);
                    }
                    save(fv.pictureForTest(), "thumb_field_" + juce::String(i++) + ".png");
                    release();
                }
                setReal("fieldMono", 0.0f);
                setReal(RysumProcessor::roomParamId(0, "Shape"), 0.0f);
                fv.setLookAndFeel(nullptr);
            }
            {
                // the Saal in the dark: only the sounding pipes light it
                wv.setDarkForTest(true);
                struct Place { float x, y, yaw; int chord; };
                const Place places[] = {{0, -2, 0, 0}, {0, 0, 0, 1}, {3, 4, 120, 2}, {-4, 2, -60, 3}, {0, 3, 180, 0}, {-2, -3, 30, 2}};
                int i = 0;
                for (const auto &p : places)
                {
                    wv.setPoseForTest(p.x, p.y, p.yaw);
                    hold(chords[(size_t)p.chord], 60);
                    save(wv.panoramaForTest(4096), "thumb_dark360_" + juce::String(i++) + ".png");
                    release();
                }
                // the Klangfeld as seen from inside the Saal
                setReal("fieldOn", 1.0f);
                setReal("fieldMono", 1.0f);
                i = 0;
                for (const auto &p : places)
                {
                    wv.setPoseForTest(p.x, p.y, p.yaw);
                    hold(chords[(size_t)p.chord], 0);
                    for (int f = 0; f < 30; ++f)
                    {
                        run(1, {});
                        wv.fieldFrameForTest(1.0 / 30.0);
                    }
                    save(wv.fieldPictureForTest(), "thumb_fieldsaal_" + juce::String(i++) + ".png");
                    release();
                }
                setReal("fieldOn", 0.0f);
                setReal("fieldMono", 0.0f);
                wv.setDarkForTest(false);
            }
            wv.setLookAndFeel(nullptr);
            return;
        }
        if (std::getenv("RYSUM_ONLY_FIELD") != nullptr)
        {
            // "Klangfeld": the abstract view of the Saal and its sound field
            auto say = [](const juce::String &what, bool ok)
            { std::cout << what << (ok ? "  ok" : "  FAIL") << std::endl; };
            rysum::ui::FieldView fv(*proc);
            fv.setLookAndFeel(&lnf.get());
            fv.setTestMode(true);
            fv.setSize(1280, 720);
            fv.setVisible(true);
            auto fshot = [&](const juce::String &name)
            {
                auto img = fv.createComponentSnapshot(fv.getLocalBounds(), true, 1.0f);
                auto f = outDir.getChildFile(name);
                f.deleteFile();
                juce::FileOutputStream os(f);
                juce::PNGImageFormat().writeImageToStream(img, os);
                std::cout << "wrote " << f.getFullPathName() << "  (" << juce::String(fv.frameMs(), 1) << " ms a frame)" << std::endl;
            };
            auto stats = [](const juce::Image &a, double &mean, double &colour)
            {
                double s = 0, c = 0;
                int n = 0;
                for (int y = 0; y < a.getHeight(); y += 2)
                    for (int x = 0; x < a.getWidth(); x += 2, ++n)
                    {
                        const auto p = a.getPixelAt(x, y);
                        s += (p.getRed() + p.getGreen() + p.getBlue()) / 3.0;
                        c += std::abs((int)p.getRed() - (int)p.getBlue()) + std::abs((int)p.getGreen() - (int)p.getBlue());
                    }
                mean = s / juce::jmax(1, n);
                colour = c / juce::jmax(1, n);
            };
            auto differ = [](const juce::Image &a, const juce::Image &b)
            {
                int c = 0, n = 0;
                for (int y = 0; y < a.getHeight(); y += 2)
                    for (int x = 0; x < a.getWidth(); x += 2, ++n)
                    {
                        const auto p = a.getPixelAt(x, y), q = b.getPixelAt(x, y);
                        if (std::abs((int)p.getRed() - (int)q.getRed()) + std::abs((int)p.getGreen() - (int)q.getGreen()) +
                                std::abs((int)p.getBlue() - (int)q.getBlue()) > 30)
                            ++c;
                    }
                return 100.0 * c / juce::jmax(1, n);
            };
            auto play = [&](int frames)
            {
                for (int i = 0; i < frames; ++i)
                {
                    run(2, {});
                    fv.stepForTest(1, 1.0 / 30.0);
                }
            };
            setReal(RysumProcessor::roomParamId(0, "Shape"), 0.0f);
            fv.stepForTest(40);
            double mSilent, cSilent;
            stats(fv.pictureForTest(), mSilent, cSilent);
            fshot("field_silent.png");
            const int silentSources = fv.sourcesForTest();
            setReal(RysumProcessor::stopParamId(6), 1.0f);
            setReal(RysumProcessor::stopParamId(2), 1.0f);
            run(1, {48, 55, 60, 64, 67});
            play(6);
            const int shellsEarly = fv.shellsForTest();
            play(30);
            const auto chord = fv.pictureForTest().createCopy();
            double mChord, cChord;
            stats(chord, mChord, cChord);
            fshot("field_chord.png");
            say("Klangfeld: silent " + juce::String(silentSources) + " sources, brightness " + juce::String(mSilent, 1) +
                    "; a chord: " + juce::String(fv.sourcesForTest()) + " sources, " + juce::String(fv.imagesForTest()) +
                    " mirror images, " + juce::String(shellsEarly) + " wavefronts, brightness " + juce::String(mChord, 1) +
                    ", colour " + juce::String(cChord, 1) + " (silent " + juce::String(cSilent, 1) + "), " +
                    juce::String(fv.frameMs(), 1) + " ms a frame",
                silentSources == 0 && fv.sourcesForTest() >= 10 && fv.imagesForTest() >= 30 && shellsEarly >= 10 &&
                    mChord > mSilent + 4.0 && cChord > cSilent + 3.0);
            {
                // the graphics card's frames: what is left for the processor (here no card draws them)
                float cpuMs = 0.0f, cardMs = 0.0f;
                for (int i = 0; i < 10; ++i) { fv.stepForTest(1, 1.0 / 60.0); cpuMs += fv.frameMs(); }
                fv.setCardFramesForTest(true);
                for (int i = 0; i < 10; ++i) { fv.stepForTest(1, 1.0 / 60.0); cardMs += fv.frameMs(); }
                fv.setCardFramesForTest(false);
                say("Klangfeld for the card: " + juce::String(cardMs / 10.0f, 1) + " ms a frame on the processor (" +
                        juce::String(fv.cardPointsForTest()) + " points and discs), drawing it here: " + juce::String(cpuMs / 10.0f, 1) + " ms",
                    fv.cardPointsForTest() > 5000 && cardMs < cpuMs);
                fv.stepForTest(4, 1.0 / 60.0);
            }
            play(3);
            const double moving = differ(chord, fv.pictureForTest());
            say("Klangfeld: it moves (" + juce::String(moving, 1) + " % of the picture changes in 0.1 s)", moving > 2.0);
            // without the mirror images: none, and the picture changes
            setReal("fieldEcho", 0.0f);
            play(20);
            const int noImages = fv.imagesForTest();
            fshot("field_no_echo.png");
            setReal("fieldEcho", 0.5f);
            // no waves and no trails, no grain: darker, plainer
            setReal("fieldWaves", 0.0f);
            setReal("fieldTrails", 0.0f);
            play(20);
            double mPlain, cPlain;
            stats(fv.pictureForTest(), mPlain, cPlain);
            fshot("field_plain.png");
            setReal("fieldWaves", 1.0f);
            setReal("fieldTrails", 1.0f);
            setReal("fieldGrain", 1.0f);
            setReal("fieldColour", 1.0f);
            setReal("fieldSlow", 1.0f);
            run(1, {50, 57, 62});
            play(40);
            double mWild, cWild;
            stats(fv.pictureForTest(), mWild, cWild);
            fshot("field_wild.png");
            say("Klangfeld controls: Spiegelquellen 0 leaves " + juce::String(noImages) + " mirror images; no waves or trails: brightness " +
                    juce::String(mPlain, 1) + ", all up: " + juce::String(mWild, 1),
                noImages == 0 && mWild > mPlain + 3.0);
            // Schwarzweiss: no colour left
            setReal("fieldMono", 1.0f);
            play(10);
            double mMono, cMono;
            stats(fv.pictureForTest(), mMono, cMono);
            fshot("field_mono.png");
            setReal("fieldMono", 0.0f);
            say("Klangfeld Schwarzweiss: colour " + juce::String(cMono, 2) + " (in colour " + juce::String(cWild, 1) + "), brightness " +
                    juce::String(mMono, 1),
                cMono < 1.0 && cWild > 5.0 && mMono > 8.0);
            // another room shape, another angle; the controls shown
            setReal(RysumProcessor::roomParamId(0, "Shape"), 6.0f);
            fv.setOrbitForTest(-40.0f, 60.0f, 1.3f);
            play(30);
            fshot("field_shape6_above.png");
            {
                // the switch in the 3D Saal: its walking, the cross and the hands as always, the Klangfeld's picture
                setReal(RysumProcessor::roomParamId(0, "Shape"), 0.0f);
                setReal("fieldOn", 1.0f);
                wv.setPoseForTest(0.0f, 0.0f, 0.0f);
                run(1, {48, 55, 60, 64, 67});
                for (int i = 0; i < 20; ++i)
                {
                    run(1, {});
                    wv.fieldFrameForTest(1.0 / 30.0);
                }
                double mSaal, cSaal;
                stats(wv.fieldPictureForTest(), mSaal, cSaal);
                shot("field_saal.png");
                // the cross finds a sounding pipe in the Klangfeld too, and a click knocks on it
                int aimed = -1;
                float aimYaw = 0.0f;
                for (int step = 0; step < 72 && aimed < 0; ++step)
                    for (float pitchDeg : {0.0f, 12.0f, 25.0f, -10.0f})
                    {
                        wv.setPoseForTest(0.0f, 0.0f, (float)step * 5.0f);
                        wv.setPitchForTest(pitchDeg);
                        wv.fieldFrameForTest(1.0 / 60.0);
                        if (wv.aimStopForTest() >= 0)
                        {
                            aimed = wv.aimStopForTest();
                            aimYaw = (float)step * 5.0f;
                            break;
                        }
                    }
                const uint32_t knocks0 = proc->engine.impactCount.load();
                const bool hit = aimed >= 0 && wv.strikeAt(wv.getLocalBounds().getCentre().toFloat());
                run(4, {});
                const uint32_t knocks1 = proc->engine.impactCount.load();
                shot("field_saal_aim.png");
                // walking: the eyes (the Klangfeld's camera) and the ears go along
                wv.setPitchForTest(0.0f);
                const auto e0 = wv.eyeForTest();
                const float vx0 = proc->engine.viewX.load(), vy0 = proc->engine.viewY.load();
                wv.advanceForTest(1.5, true, false, false, false, false);
                wv.fieldFrameForTest(1.0 / 60.0);
                const auto e1 = wv.eyeForTest();
                const float walked = std::sqrt((e1.x - e0.x) * (e1.x - e0.x) + (e1.y - e0.y) * (e1.y - e0.y));
                const float heard = std::sqrt((proc->engine.viewX.load() - vx0) * (proc->engine.viewX.load() - vx0) +
                                              (proc->engine.viewY.load() - vy0) * (proc->engine.viewY.load() - vy0));
                say("Klangfeld in the 3D Saal: brightness " + juce::String(mSaal, 1) + ", " + juce::String(wv.fieldMsForTest(), 1) +
                        " ms a frame (and the scene " + juce::String(wv.frameMs(), 1) + " ms); the cross on stop " + juce::String(aimed) +
                        " (looking " + juce::String(aimYaw, 0) + " degrees), a click: " + juce::String((int)(knocks1 - knocks0)) +
                        " knock; walked " + juce::String(walked, 2) + " m, the ears " + juce::String(heard, 2) + " m",
                    mSaal > mSilent + 2.0 && aimed >= 0 && hit && knocks1 == knocks0 + 1 && walked > 1.0f && std::abs(heard - walked) < 0.05f);
                // from outside: the camera leaves the eyes
                setReal("fieldOutside", 1.0f);
                for (int i = 0; i < 10; ++i) wv.fieldFrameForTest(1.0 / 30.0);
                shot("field_saal_outside.png");
                setReal("fieldOutside", 0.0f);
                // off: the Saal's own picture again
                setReal("fieldOn", 0.0f);
                wv.setPoseForTest(0.0f, 0.0f, 0.0f);
                wv.frameForTest();
                shot("field_saal_off.png");
            }
            for (auto id : {"fieldWaves", "fieldTrails", "fieldGrain", "fieldColour", "fieldSlow"})
                if (auto *q = proc->apvts.getParameter(id))
                    q->setValueNotifyingHost(q->getDefaultValue());
            fv.setLookAndFeel(nullptr);
            wv.setLookAndFeel(nullptr);
            std::cout << "field: done" << std::endl;
            return;
        }
        {
            // "Stimmung": every look changes the picture, and all of them off it stays as it was
            auto say = [](const juce::String &what, bool ok)
            { std::cout << what << (ok ? "  ok" : "  FAIL") << std::endl; };
            auto snap = [&] { return wv.createComponentSnapshot(wv.getLocalBounds(), true, 1.0f); };
            auto changed = [](const juce::Image &a, const juce::Image &b)
            {
                int c = 0, n = 0;
                for (int y = 0; y < a.getHeight(); y += 2)
                    for (int x = 0; x < a.getWidth(); x += 2, ++n)
                    {
                        const auto p = a.getPixelAt(x, y), q = b.getPixelAt(x, y);
                        if (std::abs((int)p.getRed() - (int)q.getRed()) + std::abs((int)p.getGreen() - (int)q.getGreen()) +
                                std::abs((int)p.getBlue() - (int)q.getBlue()) > 24)
                            ++c;
                    }
                return 100.0 * c / juce::jmax(1, n);
            };
            auto colourOf = [](const juce::Image &a)
            {
                // how far from grey the picture is (mean |r - b| + |g - b|)
                double s = 0;
                int n = 0;
                for (int y = 0; y < a.getHeight(); y += 4)
                    for (int x = 0; x < a.getWidth(); x += 4, ++n)
                    {
                        const auto p = a.getPixelAt(x, y);
                        s += std::abs((int)p.getRed() - (int)p.getBlue()) + std::abs((int)p.getGreen() - (int)p.getBlue());
                    }
                return s / juce::jmax(1, n);
            };
            setReal(RysumProcessor::roomParamId(0, "Shape"), 0.0f);
            setReal(RysumProcessor::stopParamId(6), 1.0f);
            run(30, {48, 55, 60, 64, 67});
            wv.setPoseForTest(0.0f, -2.0f, 0.0f);
            wv.setPitchForTest(-8.0f);
            run(6, {});
            wv.setLookOpenForTest(true);
            run(2, {});
            shot("walk_look_panel.png");
            wv.setLookOpenForTest(false);
            run(2, {});
            const auto base = snap();
            run(2, {});
            const auto base2 = snap();
            const double noise = changed(base, base2);
            shot("walk_look_0_off.png");
            say("Stimmung all off: frame to frame " + juce::String(noise, 2) + " % of the picture changes (grain, the pipes' breath)",
                noise < 30.0);
            struct Try
            {
                const char *id;
                float on, off;
                const char *what;
                double atLeast;
            };
            const Try tries[]{{"lookDay", 1.0f, 0.0f, "Tageslicht (evening, 19:30)", 5.0},
                              {"lookPipeLight", 1.0f, 0.0f, "Pfeifenlicht (coloured)", 2.0},
                              {"lookFog", 1.0f, 0.0f, "Hallnebel (constant)", 5.0},
                              {"lookWear", 1.0f, 0.0f, "Gebrauchsspuren", 1.0}};
            setReal("lookHour", 19.5f);
            setReal("lookFogFollow", 0.0f);
            for (const auto &t : tries)
            {
                setReal(t.id, t.on);
                run(30, {});
                const auto img = snap();
                shot(juce::String("walk_look_") + t.id + ".png");
                const double pc = changed(img, base2);
                juce::String extra;
                if (juce::String(t.id) == "lookPipeLight" || juce::String(t.id) == "lookDay")
                    extra = ", colour " + juce::String(colourOf(base2), 1) + " -> " + juce::String(colourOf(img), 1);
                say(juce::String("Stimmung ") + t.what + ": " + juce::String(pc, 1) + " % of the picture changes" + extra,
                    pc >= t.atLeast + noise);
                setReal(t.id, t.off);
            }
            setReal("lookHour", 12.0f);
            setReal("lookFogFollow", 1.0f);
            {
                // the fog follows the late reverb: loud chord -> dense, later clears
                setReal("lookFog", 1.0f);
                run(60, {});
                const float hung = proc->engine.tailLevelNow.load();
                const auto withChord = snap();
                juce::MidiBuffer offs;
                for (int n2 : {48, 55, 60, 64, 67})
                    offs.addEvent(juce::MidiMessage::noteOff(1, n2), 0);
                st.clear();
                proc->processBlock(st, offs);
                run(900, {}); // ~10 s
                const float cleared = proc->engine.tailLevelNow.load();
                for (int f = 0; f < 40; ++f)
                    snap(); // (the fog glides)
                const auto after = snap();
                shot("walk_look_fog_cleared.png");
                const double pc = changed(withChord, after);
                say("Hallnebel follows the reverb: tail " + juce::String(hung, 1) + " dB with the chord, " +
                        juce::String(cleared, 1) + " dB 10 s after; the picture changes " + juce::String(pc, 1) + " %",
                    hung > cleared + 20.0f && pc > 3.0);
                setReal("lookFog", 0.0f);
                run(30, {48, 55, 60, 64, 67});
            }
            {
                // the room keyboard takes walls away (channel 2, C3 .. B3); "Waende vergehen" shows it
                setReal("simKbCh", 2.0f);
                setReal("simKbGlide", 0.2f);
                setReal("lookWalls", 1.0f);
                juce::MidiBuffer mb;
                for (int n2 = 48; n2 < 60; ++n2)
                    mb.addEvent(juce::MidiMessage::noteOn(2, n2, (juce::uint8)100), 0);
                st.clear();
                proc->processBlock(st, mb);
                run(80, {});
                const auto gone = snap();
                shot("walk_look_lookWalls.png");
                const double pc = changed(gone, base2);
                say("Waende vergehen: walls taken away by the room keyboard dissolve, " + juce::String(pc, 1) +
                        " % of the picture changes",
                    pc > 5.0 + noise);
                juce::MidiBuffer offs;
                for (int n2 = 48; n2 < 60; ++n2)
                    offs.addEvent(juce::MidiMessage::noteOff(2, n2), 0);
                st.clear();
                proc->processBlock(st, offs);
                run(80, {});
                const double back = changed(snap(), base2);
                say("Waende vergehen: let go, the walls come back (" + juce::String(back, 1) + " % differs)",
                    back < noise + 3.0);
                setReal("lookWalls", 0.0f);
                setReal("simKbCh", 0.0f);
            }
            {
                // a door to Saal 2 in the front wall: the opening, the leaf half open, the Saal behind
                setReal("simDoorTo", 2.0f);
                setReal("simDoorWall", 2.0f);
                setReal("simDoorOpen", 0.6f);
                run(10, {});
                const auto noDoor = snap();
                setReal("lookDoors", 1.0f);
                run(10, {});
                const auto withDoor = snap();
                shot("walk_look_lookDoors.png");
                const double pc = changed(withDoor, noDoor);
                say("Tueren sichtbar: the door to Saal 2 and the Saal behind it, " + juce::String(pc, 1) + " % of the picture changes",
                    pc > 1.0);
                setReal("lookDoors", 0.0f);
                setReal("simDoorTo", 0.0f);
                // the pipes' shadows with a low morning sun (seen from the side)
                setReal("lookDay", 1.0f);
                setReal("lookHour", 7.5f);
                wv.setPoseForTest(-4.0f, 2.0f, -60.0f);
                wv.setPitchForTest(-25.0f);
                run(10, {});
                shot("walk_look_shadows.png");
                const int sunQuads = wv.shadowQuadsForTest();
                {
                    // "Schatten" 0: none at all (the sun and the lamps), the rest of the picture as it was
                    const auto withShadows = snap();
                    setReal("lookShadows", 0.0f);
                    snap();
                    const auto noShadows = snap();
                    const int offQuads = wv.shadowQuadsForTest();
                    shot("walk_look_shadows_off.png");
                    const double pc = changed(withShadows, noShadows);
                    say("Schatten 0: " + juce::String(offQuads) + " shadow quads (with: " + juce::String(sunQuads) + "), " +
                            juce::String(pc, 1) + " % of the picture changes",
                        offQuads == 0 && sunQuads > 20 && pc > 0.2 && pc < 40.0);
                    setReal("lookShadows", 1.0f);
                    snap();
                }
                // a low sun from the side throws the pipes' shadows up the far wall
                setReal("lookHour", 6.2f);
                wv.setPoseForTest(3.0f, 4.0f, 120.0f);
                wv.setPitchForTest(5.0f);
                run(10, {});
                snap();
                shot("walk_look_shadows_wall.png");
                // in the dark the sounding pipes throw the shadows of the others
                setReal("lookDay", 0.0f);
                wv.setDarkForTest(true);
                wv.setPoseForTest(0.0f, -2.0f, 0.0f);
                wv.setPitchForTest(-8.0f);
                run(10, {});
                snap();
                shot("walk_look_shadows_dark.png");
                const int darkQuads = wv.shadowQuadsForTest();
                wv.setDarkForTest(false);
                say("Schatten: " + juce::String(sunQuads) + " cast by the morning sun, " + juce::String(darkQuads) +
                        " by the sounding pipes in the dark",
                    sunQuads > 20 && darkQuads > 20 && darkQuads <= 1500);
                setReal("lookDay", 0.0f);
                setReal("lookHour", 12.0f);
                wv.setPoseForTest(0.0f, -2.0f, 0.0f);
                wv.setPitchForTest(-8.0f);
            }
            {
                // rays of the morning sun with dust in them; then in the dark from the pipes
                setReal("lookDay", 1.0f);
                setReal("lookHour", 9.0f);
                run(10, {});
                const auto sunOnly = snap();
                {
                    // "Sonne": one click, from the dark and with every control as at first
                    setReal("lookDay", 0.0f);
                    setReal("lookHour", 12.0f);
                    wv.setDarkForTest(true);
                    const bool before = wv.sunShinesForTest();
                    wv.setSunForTest(true);
                    run(5, {});
                    const auto sunny = snap();
                    shot("walk_look_sun.png");
                    const double pcs = changed(sunny, sunOnly);
                    const bool on = wv.sunShinesForTest() && !proc->walkDark;
                    wv.setSunForTest(false);
                    say("Sonne: one click from the dark, rays in the room, " + juce::String(pcs, 1) + " % of the picture changes; and off again",
                        !before && on && pcs > 3.0 + noise && !wv.sunShinesForTest());
                    setReal("lookDay", 1.0f);
                    setReal("lookHour", 9.0f);
                }
                setReal("lookRays", 1.0f);
                setReal("lookDust", 1.0f);
                run(20, {});
                for (int f = 0; f < 6; ++f)
                    snap(); // (the dust drifts frame by frame)
                const auto rays = snap();
                shot("walk_look_rays.png");
                const double pc = changed(rays, sunOnly);
                say("Lichtstrahlen und Staub: " + juce::String(pc, 1) + " % of the picture changes", pc > 3.0 + noise);
                setReal("lookDay", 0.0f);
                setReal("lookHour", 12.0f);
                wv.setDarkForTest(true);
                run(10, {});
                for (int f = 0; f < 6; ++f)
                    snap();
                shot("walk_look_rays_dark.png");
                wv.setDarkForTest(false);
                setReal("lookRays", 0.0f);
                setReal("lookDust", 0.0f);
            }
            {
                // trails: the Praestant flies through the Saal
                setReal(RysumProcessor::motionParamId(0), 8.0f); // Flug
                setReal("rate0", 0.6f);
                run(60, {});
                setReal("lookTrails", 1.0f);
                setReal("lookTrailLen", 3.0f);
                for (int f = 0; f < 90; ++f)
                {
                    run(2, {});
                    snap();
                }
                const auto withTrails = snap();
                shot("walk_look_trails.png");
                setReal("lookTrails", 0.0f);
                run(2, {});
                const auto without = snap();
                const double pc = changed(withTrails, without);
                say("Leuchtspuren: flying pipes leave trails, " + juce::String(pc, 1) + " % of the picture changes", pc > 1.0);
                setReal(RysumProcessor::motionParamId(0), 0.0f);
                run(30, {});
            }
            {
                // an open Saal: a field at evening - no walls, no ceiling, the sky
                auto topBright = [](const juce::Image &a)
                {
                    double s = 0;
                    int n = 0;
                    for (int y = 130; y < 200; y += 3)
                        for (int x = 0; x < a.getWidth(); x += 6, ++n)
                            s += a.getPixelAt(x, y).getBrightness();
                    return s / juce::jmax(1, n);
                };
                const double before = topBright(snap());
                setReal("simOpen", 4.0f);
                setReal("lookDay", 1.0f);
                setReal("lookHour", 17.0f);
                run(150, {});
                const auto field = snap();
                shot("walk_look_open_field.png");
                const double after = topBright(field);
                say("Saal offen (Feld): walls and ceiling gone, the sky " + juce::String(before, 3) + " -> " + juce::String(after, 3),
                    after > before + 0.05);
                setReal("simOpen", 2.0f);
                run(150, {});
                snap();
                shot("walk_look_open_ruin.png");
                setReal("simOpen", 0.0f);
                setReal("lookDay", 0.0f);
                setReal("lookHour", 12.0f);
                run(150, {});
            }
            {
                // painting: B paints the cell under the cross; then whole walls in curtain - the reverb gets shorter
                wv.setPoseForTest(0.0f, 0.0f, 0.0f);
                wv.setPitchForTest(4.0f);
                run(4, {});
                const auto plain = snap();
                wv.setBrushForTest(4); // Vorhang
                wv.paintForTest(false);
                const int one = (int)proc->getPaint(0).size();
                const float rt0 = proc->engine.heard[0].rtLow.load();
                const auto r0 = proc->readParams().roomAt(0);
                for (int surf : {rysum::kSurfWall0 + 0, rysum::kSurfWall0 + 2})
                    for (int iu = 0; iu < (int)std::ceil(r0.W()); ++iu)
                        for (int iv = 0; iv < (int)std::ceil(r0.H()); ++iv)
                            proc->paintCell(0, surf, iu, iv, 4);
                run(60, {});
                const float rt1 = proc->engine.heard[0].rtLow.load();
                const auto painted = snap();
                shot("walk_look_paint.png");
                const double pc = changed(painted, plain);
                say("Malen: B painted " + juce::String(one) + " cell, front and back walls in curtain: " + juce::String(pc, 1) +
                        " % of the picture changes, RT60 " + juce::String(rt0, 2) + " -> " + juce::String(rt1, 2) + " s",
                    one == 1 && pc > 5.0 && rt1 < rt0 * 0.85f);
                // saved with the project and back
                juce::MemoryBlock mbk;
                proc->getStateInformation(mbk);
                const int n = (int)proc->getPaint(0).size();
                proc->clearPaint(0);
                proc->setStateInformation(mbk.getData(), (int)mbk.getSize());
                say("Malen: saved and loaded (" + juce::String((int)proc->getPaint(0).size()) + " of " + juce::String(n) + " cells)",
                    (int)proc->getPaint(0).size() == n);
                proc->clearPaint(0);
                run(30, {});
                wv.setPoseForTest(0.0f, -2.0f, 0.0f);
                wv.setPitchForTest(-8.0f);
            }
            {
                // depth of field: looking at the near wall the pipes far off blur
                wv.setPoseForTest(0.0f, -2.0f, 0.0f);
                wv.setPitchForTest(-8.0f);
                run(4, {});
                const auto sharp = snap();
                setReal("lookFocus", 1.0f);
                for (int f = 0; f < 30; ++f)
                    snap(); // (the focus follows over a quarter of a second)
                const auto soft = snap();
                shot("walk_look_lookFocus.png");
                // (blur lowers the contrast between neighbouring pixels)
                auto edges = [](const juce::Image &a)
                {
                    double s = 0;
                    for (int y = 100; y < a.getHeight() - 100; y += 2)
                        for (int x = 1; x < a.getWidth(); x += 2)
                            s += std::abs(a.getPixelAt(x, y).getBrightness() - a.getPixelAt(x - 1, y).getBrightness());
                    return s;
                };
                const double e0 = edges(sharp), e1 = edges(soft);
                say("Schaerfentiefe: the picture's fine contrast " + juce::String(e0, 0) + " -> " + juce::String(e1, 0), e1 < e0 * 0.92);
                setReal("lookFocus", 0.0f);
            }
            {
                // a named look: all at once, and back to the clear view
                wv.applyLookPreset(5); // Ruine im Nebel
                run(150, {});
                for (int f = 0; f < 10; ++f)
                    snap();
                shot("walk_look_preset_ruin.png");
                const bool ruin = proc->apvts.getRawParameterValue("simOpen")->load() > 1.5f &&
                                  proc->apvts.getRawParameterValue("lookFog")->load() > 0.7f;
                wv.applyLookPreset(4); // Mitternachtsmesse
                run(10, {});
                snap();
                shot("walk_look_preset_midnight.png");
                const bool mid = proc->walkDark && proc->apvts.getRawParameterValue("lookPipeLight")->load() > 0.9f &&
                                 proc->apvts.getRawParameterValue("lookFog")->load() < 0.5f &&
                                 proc->apvts.getRawParameterValue("simOpen")->load() < 0.5f;
                wv.applyLookPreset(0);
                run(150, {});
                const bool clear = !proc->walkDark && proc->apvts.getRawParameterValue("lookPipeLight")->load() < 0.01f;
                say("Stimmungen: Ruine im Nebel, Mitternachtsmesse, Klarer Blick set all at once", ruin && mid && clear);
            }
            if (std::getenv("RYSUM_ONLY_LOOK") != nullptr)
            {
                wv.setLookAndFeel(nullptr);
                return;
            }
        }
        struct View
        {
            float x, y, yaw, pitch;
        };
        const View views[]{{0, 0, 0, 0},     {0, 0, 0, -35},   {0, 0, 0, 40},    {3, -6, 60, -10},
                           {-4, 5, -120, 5}, {5, 8, 90, -50},  {-5, -9, 180, 30}};
        const int shapes[]{0, 1, 6, 7, 5, 2};
        const auto only = juce::SystemStats::getEnvironmentVariable("RYSUM_WALK_SHAPE", {});
        for (int sh : shapes)
        {
            if (only.isNotEmpty() && only.getIntValue() != sh)
                continue;
            setReal(RysumProcessor::roomParamId(0, "Shape"), (float)sh);
            run(20, sh == shapes[0] ? std::initializer_list<int>{48, 55, 60, 64, 67}
                                    : std::initializer_list<int>{});
            int i = 0;
            for (const auto &v : views)
            {
                wv.setPoseForTest(v.x, v.y, v.yaw);
                wv.setPitchForTest(v.pitch);
                run(4, {});
                shot("walk_s" + juce::String(sh) + "_" + juce::String(i++) + ".png");
            }
        }
        const auto obj = juce::SystemStats::getEnvironmentVariable("RYSUM_WALK_OBJ", {});
        if (obj.isNotEmpty())
        {
            setReal(RysumProcessor::roomParamId(0, "Shape"), 0.0f);
            auto objFile = obj == "test" ? outDir.getChildFile("test_kapelle.obj") : juce::File(obj);
            if (obj == "test")
            {
                objFile.replaceWithText(rysum::makeTestObj());
                proc->walkZUp = true;
            }
            wv.loadModelForTest(objFile);
            run(20, {});
            int i = 0;
            for (const auto &v : views)
            {
                wv.setPoseForTest(v.x, v.y, v.yaw);
                wv.setPitchForTest(v.pitch);
                run(4, {});
                shot("walk_obj_" + juce::String(i++) + ".png");
            }
        }
        if (std::getenv("RYSUM_WALK_NOCHECKS") == nullptr)
            walkChecks(wv, setReal, run, shot);
        std::cout << "walk: done" << std::endl;
        wv.setLookAndFeel(nullptr);
        std::cout << "walk: look reset" << std::endl;
    }

    /** "Fotoreal": the 3D Saal as a photograph, drawn by the graphics card in a hidden context, in several rooms and
        lights (which = part of a name: only those). Checked: the shaders compile, no OpenGL error, every picture
        properly exposed and with contrast, the light and the window reaching it; the card's time is printed. */
    /** VR: what the controllers' buttons and gestures do to the pipes (RYSUM_WALK_HANDS: only this) */
    template <typename Set, typename Run> void vrHandChecks(rysum::ui::WalkView &wv, Set &&setReal, Run &&run, rysum::vr::Located v)
    {
        using namespace rysum;
        namespace xv = rysum::vr;
        auto say = [](const juce::String &what, bool ok) { std::cout << what << (ok ? "  ok" : "  FAIL") << std::endl; };
        auto &en = proc->engine;
        const auto motion0 = RysumProcessor::motionParamId(0);
        const float motionWas = proc->apvts.getRawParameterValue(motion0)->load();
        const float patternWas = proc->apvts.getRawParameterValue("choreoPattern")->load();
        // (the chord the suite holds goes on; its other stops are away meanwhile)
        // (one stop alone: both hands carry every pulled one about their common middle, which would move with the others)
        std::vector<float> stopsWere;
        for (int s = 0; s < kNumStops; ++s)
        {
            stopsWere.push_back(proc->apvts.getRawParameterValue(RysumProcessor::stopParamId(s))->load());
            setReal(RysumProcessor::stopParamId(s), s == 0 ? 1.0f : 0.0f);
        }
        setReal(motion0, (float)(int)Motion::Hover);
        wv.setVrViewForTest(xv::Located{});
        wv.frameForTest();
        wv.setPoseForTest(0, 0, 0);
        run(60, {});
        wv.setVrViewForTest(v);
        wv.frameForTest();
        // (one of the headset's frames, and the sound that belongs to it)
        auto tick = [&](int n = 1) { for (int i = 0; i < n; ++i) { wv.setVrViewForTest(v); wv.frameForTest(); wv.vrPadForTest(1.0 / 60.0); run(i % 2 + 1, {}); } };
        auto rest = [&] { v.hand[0] = v.hand[1] = {}; v.pad.moveX = v.pad.moveY = v.pad.turnX = v.pad.turnY = 0.0f; tick(2); en.playerAct(OrganEngine::Act::Home); run(260, {}); tick(2); };
        // a hand at a place of the Saal, pointing somewhere: its pose in the headset's space
        auto put = [&](int h, V3 at, V3 dir) {
            const auto an = wv.vrAnchorForTest();
            const float back = -(an.yaw - an.refYaw);
            const V3 rel = xv::turnZ(at - an.feet, back), dl = xv::turnZ(normalised(dir), back);
            auto &hd = v.hand[h];
            hd.active = true;
            hd.aim.px = rel.x + an.refX; hd.aim.py = rel.z - an.lift; hd.aim.pz = -rel.y + an.refZ;
            float hx = dl.x, hy = dl.z, hz = -dl.y - 1.0f;
            const float hl = std::sqrt(hx * hx + hy * hy + hz * hz);
            hx /= hl; hy /= hl; hz /= hl;
            hd.aim.qx = hy; hd.aim.qy = -hx; hd.aim.qz = 0.0f; hd.aim.qw = -hz;
        };
        auto press = [&](int b) { ++v.pad.downs[b]; };
        auto let = [&](int b) { v.pad.ups[b] = v.pad.downs[b]; };
        auto places = [&] { std::vector<V3> p; for (int k = 0; k < kNumKeys; ++k) { Vec3f q; if (en.bodyAt(0, k, q)) p.push_back({q.x, q.y, q.z}); } return p; };
        auto moved = [](const std::vector<V3> &a, const std::vector<V3> &b) { float s = 0; for (size_t i = 0; i < juce::jmin(a.size(), b.size()); ++i) s += std::sqrt(dot(a[i] - b[i], a[i] - b[i])); return a.empty() ? 0.0f : s / (float)a.size(); };
        auto middle = [](const std::vector<V3> &a) { V3 m{0, 0, 0}; for (auto &p : a) m = m + p; return m * (1.0f / (float)juce::jmax((size_t)1, a.size())); };
        auto spread = [&](const std::vector<V3> &a) { const V3 m = middle(a); float s = 0; for (auto &p : a) s += std::sqrt(dot(p - m, p - m)); return s / (float)juce::jmax((size_t)1, a.size()); };
        auto sounding = [&] { juce::String t; for (int k = 0; k < kNumKeys; ++k) if ((en.soundingMask[0].load() >> k) & 1u) t << ' ' << k; return t; };
        run(200, {});
        const auto soundingBefore = sounding();
        auto trace = [&](const char *after) { if (std::getenv("RYSUM_WALK_HANDS") != nullptr) std::cout << "   sounding after " << after << ':' << sounding() << std::endl; };
        const V3 eye = xv::toSaal(v.head, wv.vrAnchorForTest()).eye;
        const V3 hip[2]{eye + V3{-0.25f, 0.25f, -0.4f}, eye + V3{0.25f, 0.25f, -0.4f}};
        rest();
        const auto home = places();

        // ---- A: a tap, and held longer: stronger
        press(xv::Pad::a); tick(3); let(xv::Pad::a); tick(20);
        const float weak = moved(home, places());
        rest();
        press(xv::Pad::a); tick(80); let(xv::Pad::a); tick(20);
        const float strong = moved(home, places());
        rest();
        say("vr A: the shockwave moves the pipes " + juce::String(weak, 2) + " m tapped, " + juce::String(strong, 2) + " m gathered", weak > 0.3f && strong > weak * 1.2f);

        // ---- B: a tap starts the figure, held it is a wheel (the third of six to the lower right: Erbluehen)
        const int c0 = en.choreoUiCount.load();
        press(xv::Pad::b); tick(3); let(xv::Pad::b); tick(2);
        const int c1 = en.choreoUiCount.load();
        press(xv::Pad::b); tick(30);
        const int open = wv.vrWheelForTest();
        v.pad.turnX = 0.87f; v.pad.turnY = -0.5f; tick(4);
        const int pick = wv.vrWheelPickForTest();
        const float yawB = wv.yawForTest();
        v.pad.turnX = v.pad.turnY = 0.0f; let(xv::Pad::b); tick(2);
        const int c2 = en.choreoUiCount.load(), pattern = juce::roundToInt(proc->apvts.getRawParameterValue("choreoPattern")->load());
        press(xv::Pad::b); tick(30); let(xv::Pad::b); tick(2);
        say("vr B: tapped the figure started (" + juce::String(c1 - c0) + "), held a wheel (" + juce::String(open) + ") with choice " + juce::String(pick) + " -> pattern " + juce::String(pattern) + ", started (" + juce::String(c2 - c1) + "), nothing chosen: nothing done (" + juce::String(en.choreoUiCount.load() - c2) + ")",
            c1 == c0 + 1 && open == 1 && pick == 2 && pattern == 2 && c2 == c1 + 1 && en.choreoUiCount.load() == c2 && wv.yawForTest() == yawB && wv.vrWheelForTest() == 0);
        run(700, {});
        rest();

        // ---- X: the whirlwind; held: the row; Y: undone
        put(0, hip[0], {0.0f, 1.0f, 0.1f});
        press(xv::Pad::x); tick(3); let(xv::Pad::x); tick(40);
        const float spun = moved(home, places());
        run(500, {});
        rest();
        const auto before = places();
        press(xv::Pad::x); tick(30);
        v.pad.moveY = 1.0f; tick(4);
        v.pad.moveY = 0.0f; let(xv::Pad::x); tick(150);
        const auto row = places();
        const float rowed = moved(before, row);
        press(xv::Pad::y); tick(3); let(xv::Pad::y); tick(150);
        const float undone = moved(before, places());
        say("vr X, Y: the whirlwind moves them " + juce::String(spun, 2) + " m, the row " + juce::String(rowed, 2) + " m, undone " + juce::String(undone, 2) + " m from where they were",
            spun > 0.1f && rowed > 0.5f && undone < 0.1f);
        rest();

        trace("the buttons");
        // ---- two pipes pointed at from where the hands are
        V3 pc[2];
        int ps[2]{-1, -1}, pk[2]{-1, -1};
        for (int h = 0; h < 2; ++h)
            for (int k = 0; k < kNumKeys && ps[h] < 0; ++k)
            {
                Vec3f q;
                if (!en.bodyAt(0, k, q) || (h == 1 && k == pk[0])) continue;
                const V3 c{q.x, q.y, q.z};
                if (std::sqrt(dot(c - eye, c - eye)) > 9.0f) continue;
                put(h, hip[h], c - hip[h]); tick();
                Vec3f q2;
                if (wv.vrHandStopForTest(h) == 0 && en.bodyAt(0, wv.vrHandKeyForTest(h), q2) && (h == 0 || wv.vrHandKeyForTest(h) != pk[0])) { ps[h] = 0; pk[h] = wv.vrHandKeyForTest(h); pc[h] = {q2.x, q2.y, q2.z}; }
            }
        const bool aimed = ps[0] >= 0 && ps[1] >= 0;
        // the trigger held: it sounds, until let go
        put(1, hip[1], pc[1] - hip[1]); put(0, hip[0], pc[0] - hip[0]);
        tick();
        v.hand[1].trigger = 1.0f; tick(30);
        const int bowed = wv.vrBowForTest();
        v.hand[1].trigger = 0.0f; tick(2);
        say("vr trigger: held on a pipe it sounds (stop " + juce::String(bowed) + "), let go it stops (" + juce::String(wv.vrBowForTest()) + ")", aimed && bowed == 0 && wv.vrBowForTest() < 0);
        run(200, {}); trace("the held trigger");
        // each hand takes one; the second follows its hand; the trigger pins it
        v.hand[0].squeeze = 1.0f; tick(2);
        v.hand[1].squeeze = 1.0f; tick(2);
        const int h0 = wv.vrHeldForTest(0), h1 = wv.vrHeldForTest(1), k1 = wv.vrHeldKeyForTest(1);
        const V3 to{0.5f, 1.0f, 0.2f};
        const V3 at1 = hip[1] + V3{0.2f, 0.0f, 0.3f};
        for (int i = 0; i < 20; ++i) { const float f = (float)(i + 1) / 20.0f; put(1, hip[1] + (at1 - hip[1]) * f, (pc[1] - hip[1]) * (1.0f - f) + to * f); v.hand[1].squeeze = 1.0f; tick(); }
        tick(60);
        Vec3f b1;
        const bool has = k1 >= 0 && en.bodyAt(0, k1, b1);
        const V3 dirTo = normalised(to), rel{b1.x - at1.x, b1.y - at1.y, b1.z - at1.z};
        const float off = has ? std::sqrt(juce::jmax(0.0f, dot(rel, rel) - dot(rel, dirTo) * dot(rel, dirTo))) : 9.0f;
        v.hand[1].trigger = 1.0f; tick(2);
        const bool pinned = k1 >= 0 && ((en.pinMask[0].load() >> k1) & 1u) != 0u, emptied = wv.vrHeldForTest(1) < 0;
        v.hand[1].trigger = 0.0f; v.hand[1].squeeze = 0.0f; v.hand[0].squeeze = 0.0f; tick(30);
        Vec3f b2;
        en.bodyAt(0, juce::jmax(0, k1), b2);
        const float drift = std::sqrt((b2.x - b1.x) * (b2.x - b1.x) + (b2.y - b1.y) * (b2.y - b1.y) + (b2.z - b1.z) * (b2.z - b1.z));
        say("vr two hands: left holds stop " + juce::String(h0) + ", right " + juce::String(h1) + ", " + juce::String(off, 3) + " m beside the right hand's line; the trigger pins it (" + (pinned ? "pinned" : "not pinned") + ", hand " + (emptied ? "empty" : "full") + "), it stays (" + juce::String(drift, 3) + " m)",
            h0 == 0 && h1 == 0 && off < 0.15f && pinned && emptied && drift < 0.1f);
        for (auto &m : en.pinMask) m = 0;
        rest();

        trace("two hands");
        // ---- a direction with no pipe in it, for the hands closing on the air
        V3 airDir{0, 1, 0};
        bool air = false;
        for (int i = 0; i < 40 && !air; ++i)
        {
            const float a = (float)i * 2.4f, z = 0.9f - 0.03f * (float)i;
            airDir = normalised(V3{std::cos(a) * 0.6f, 0.4f + 0.5f * std::sin(a), z});
            put(0, hip[0], airDir); put(1, hip[1], airDir); tick();
            air = wv.vrHandStopForTest(0) < 0 && wv.vrHandStopForTest(1) < 0;
        }
        auto toPoint = [&](V3 p) { float s = 0; const auto all = places(); for (auto &q : all) s += std::sqrt(dot(q - p, q - p)); return s / (float)juce::jmax((size_t)1, all.size()); };
        const V3 mag = hip[1] + airDir * 1.6f;
        const float far = toPoint(mag);
        v.hand[1].squeeze = 1.0f; tick(100);
        const bool drawing = wv.vrMagnetForTest();
        const float near = toPoint(mag);
        // (the swing: to the side at 3 m/s, letting go on the way)
        for (int i = 0; i < 6; ++i) { put(1, hip[1] + V3{0.05f * (float)(i + 1), 0, 0}, airDir); v.hand[1].squeeze = i < 4 ? 1.0f : 0.0f; tick(); }
        tick(3);
        const int flung = en.flungLast.exchange(0);
        say("vr magnet: the grip in the air draws them from " + juce::String(far, 2) + " to " + juce::String(near, 2) + " m, a swing flings " + juce::String(flung),
            air && drawing && near < far * 0.7f && flung > 0 && !wv.vrMagnetForTest());
        run(400, {});
        rest();

        trace("the magnet");
        // ---- the thrust: what is ahead of the hand is pushed away
        const V3 ahead = normalised(middle(places()) - hip[1] + V3{0.0f, 0.0f, 0.0f});
        V3 push = ahead;
        for (int i = 0; i < 40; ++i)
        {
            const float a = (float)i * 2.4f, r = 0.02f * (float)i;
            push = normalised(ahead + V3{std::cos(a) * r, 0.0f, std::sin(a) * r});
            put(1, hip[1], push); tick();
            if (wv.vrHandStopForTest(1) < 0) break;
        }
        const auto p0 = places();
        v.hand[1].squeeze = 1.0f; tick(5);
        for (int i = 0; i < 6; ++i) { put(1, hip[1] + push * (0.05f * (float)(i + 1)), push); v.hand[1].squeeze = 1.0f; tick(); }
        tick(20);
        const int pushed = en.flungLast.exchange(0);
        const float went = dot(middle(places()) - middle(p0), push);
        say("vr thrust: " + juce::String(pushed) + " pipes pushed, " + juce::String(went, 2) + " m further on average", pushed > 0 && went > 0.2f && !wv.vrMagnetForTest());
        v.hand[1].squeeze = 0.0f; tick(2);
        run(400, {});
        rest();

        // ---- both grips in the air: the organ stretched, turned and lifted
        put(0, hip[0], airDir); put(1, hip[1], airDir); tick();
        const auto o0 = places();
        v.hand[0].squeeze = v.hand[1].squeeze = 1.0f; tick(6);
        const bool organ = wv.vrOrganForTest();
        // (together to half as far apart, and 0.1 m up: half as wide, 0.3 m higher)
        for (int i = 0; i < 30; ++i)
        {
            const float f = (float)(i + 1) / 30.0f;
            for (int h = 0; h < 2; ++h) { put(h, hip[h] + V3{(h == 0 ? 0.125f : -0.125f) * f, 0.0f, 0.1f * f}, airDir); v.hand[h].squeeze = 1.0f; }
            tick();
        }
        tick(120);
        const auto o1 = places();
        const float lift = middle(o1).z - middle(o0).z, ratio = spread(o1) / juce::jmax(0.01f, spread(o0));
        v.hand[0].squeeze = v.hand[1].squeeze = 0.0f; tick(30);
        say("vr organ: in both hands (" + juce::String(organ ? "yes" : "no") + "), pressed together it is " + juce::String(ratio, 2) + " times as wide and " + juce::String(lift, 2) + " m higher, and stays (" + juce::String(moved(o1, places()), 2) + " m)",
            organ && ratio > 0.4f && ratio < 0.65f && lift > 0.15f && lift < 0.45f && moved(o1, places()) < 0.1f);
        rest();

        trace("the thrust and the organ");
        // ---- a line drawn in the air (the wheel's sixth choice of eight: to the lower left)
        put(0, hip[0], airDir);
        press(xv::Pad::x); tick(30);
        v.pad.moveX = -0.707f; v.pad.moveY = -0.707f; tick(4);
        v.pad.moveX = v.pad.moveY = 0.0f; let(xv::Pad::x); tick(2);
        for (int i = 0; i <= 40; ++i) { const float f = (float)i / 40.0f; put(1, hip[1], V3{-0.8f + 1.6f * f, 1.0f, 0.1f}); v.hand[1].trigger = i < 40 ? 1.0f : 0.0f; tick(); }
        tick(150);
        const auto line = places();
        float worst = 0.0f;
        bool rising = line.size() > 4 && line.front().x < line.back().x;
        for (auto &q : line) { const V3 r = q - hip[1]; worst = juce::jmax(worst, std::abs(std::sqrt(dot(r, r)) - 2.0f)); }
        say("vr line: the pipes stand on it, " + juce::String(worst, 2) + " m off at worst, low to high along it: " + (rising ? "yes" : "no"), worst < 0.6f && rising);
        rest();

        trace("the line");
        // ---- X held and the right trigger: a pipe chosen; clapping
        put(0, hip[0], airDir); put(1, hip[1], pc[1] - hip[1]); tick();
        press(xv::Pad::x); tick(3);
        v.hand[1].trigger = 1.0f; tick(3);
        const int chosen = wv.selectedCount();
        v.hand[1].trigger = 0.0f; let(xv::Pad::x); tick(2);
        wv.clearSelection();
        const int claps0 = en.clapsHeard.load();
        for (int i = 0; i < 16; ++i) { const float g = juce::jmax(0.05f, 0.25f - 0.02f * (float)i); put(0, eye + V3{-g, 0.4f, -0.3f}, {0, 0, 1}); put(1, eye + V3{g, 0.4f, -0.3f}, {0, 0, 1}); tick(); }
        const int claps = en.clapsHeard.load() - claps0;
        say("vr choosing: " + juce::String(chosen) + " pipe; clapping: " + juce::String(claps) + "; the hands trembled " + juce::String(wv.vrBuzzesForTest()) + " times", chosen == 1 && claps == 1 && wv.vrBuzzesForTest() > 10);
        v.hand[0] = v.hand[1] = {};
        tick(2);
        wv.setVrViewForTest(xv::Located{});
        wv.vrPadForTest(1.0 / 60.0);
        wv.frameForTest();
        setReal("choreoPattern", patternWas);
        setReal(motion0, motionWas);
        for (int s = 0; s < kNumStops; ++s) setReal(RysumProcessor::stopParamId(s), stopsWere[(size_t)s]);
        en.playerAct(OrganEngine::Act::Home);
        run(200, {});
        say("vr hands gone: sounding on the stop they played before:" + soundingBefore + ", after:" + sounding(), sounding() == soundingBefore);
    }

    /** RYSUM_WALK_VR=<scenes, e.g. print,photo,field,light,model (RYSUM_WALK_OBJ)> (with RYSUM_ONLY_WALK): the whole way to a headset, through
        the pretended one (XR_RUNTIME_JSON names its description; RYSUM_FAKE_XR_DIR: where it keeps what it is handed).
        tests/check_vr_eyes.py then looks at the pictures as the eyes would see them */
    template <typename Set, typename Run> void vrHeadsetShots(rysum::ui::WalkView &wv, Set &&setReal, Run &&run)
    {
        const juce::String which = std::getenv("RYSUM_WALK_VR");
        const juce::File base = juce::File::getCurrentWorkingDirectory().getChildFile(juce::String(std::getenv("RYSUM_FAKE_XR_DIR")));
        auto say = [](const juce::String &what, bool ok) { std::cout << (ok ? "ok   " : "FAIL ") << "headset: " << what << std::endl; };
        auto spin = [](int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); };
        for (int s = 0; s < rysum::kNumStops; ++s)
            setReal(RysumProcessor::stopParamId(s), s == 0 || s == 1 || s == 2 || s == 5 ? 1.0f : 0.0f);
        run(20, {48, 55, 60, 64});
        wv.setSize(640, 400);
        wv.setTestMode(false);
        wv.addToDesktop(0);
        wv.setTopLeftPosition(40, 40);
        wv.setVisible(true);
        spin(2500);
        int boardsWanted = 0;
        bool helpWanted = false;
        for (const auto &scene : juce::StringArray::fromTokens(which, ",", ""))
        {
            const auto dir = base.getChildFile(scene);
            dir.deleteRecursively();
            dir.createDirectory();
            _putenv_s("RYSUM_FAKE_XR_DIR", dir.getFullPathName().replaceCharacter('\\', '/').toRawUTF8());
            _putenv_s("RYSUM_FAKE_XR_PRESS", scene.contains("press") ? "figure:60:66;figure:90:95;shock:110:116" : "");
            setReal("lookPhoto", scene.contains("photo") ? 1.0f : 0.0f);
            setReal("fieldOn", scene.contains("field") ? 1.0f : 0.0f);
            setReal("lookRays", scene.contains("light") ? 0.9f : 0.0f);
            setReal("lookTrails", scene.contains("light") ? 1.0f : 0.0f);
            setReal(RysumProcessor::motionParamId(0), scene.contains("light") ? 8.0f : 0.0f);
            proc->walkDark = scene.contains("dark");
            setReal("vrsAll", 1.0f);
            setReal("vrsDark", scene.contains("sick") ? 0.6f : 0.0f);
            setReal("vrsStutter", scene.contains("sick") ? 0.4f : 0.0f);
            setReal("glitchMosh", scene.contains("glitch") ? 0.5f : 0.0f);
            setReal("glitchStutter", scene.contains("glitch") ? 0.4f : 0.0f);
            if (scene.contains("model"))
                wv.loadModelForTest(juce::File(juce::SystemStats::getEnvironmentVariable("RYSUM_WALK_OBJ", {})));
            // (stuff: slabs, wood, mirrors, stone; curtain: all curtains, a carpet; plaster)
            proc->setSurfaceMaterial(0, -1, scene.contains("curtain") ? 4 : scene.contains("plaster") ? 1 : -1);
            if (scene.contains("stuff"))
            {
                proc->setSurfaceMaterial(0, rysum::kSurfFloor, 0); proc->setSurfaceMaterial(0, rysum::kSurfWall0 + 1, 0);
                proc->setSurfaceMaterial(0, rysum::kSurfWall0 + 2, 0); proc->setSurfaceMaterial(0, rysum::kSurfWall0 + 3, 2);
            }
            setReal("lookRelief", scene.contains("smooth") ? 0.0f : 0.5f);
            boardsWanted = scene.contains("wheel") ? (scene.contains("view") ? 3 : scene.contains("arrange") ? 2 : 1) : 0;
            helpWanted = scene.contains("help");
            wv.setPoseForTest(scene.contains("close") ? -3.6f : 0.0f, 0.0f, scene.contains("close") ? 35.0f : 0.0f);
            spin(300);
            wv.setVrForTest(true);
            for (int i = 0; i < 400 && !wv.vrLiveForTest(); ++i) spin(50);      // (the first time the card compiles its shaders: seconds)
            const bool live = wv.vrLiveForTest();
            wv.vrShowForTest(boardsWanted, 1, helpWanted);
            const int figures = proc->engine.choreoUiCount.load();
            for (int i = 0; i < 60; ++i) { run(4, {}); spin(50); }
            if (scene.contains("press"))
            {
                // (B tapped twice, A once: through the runtime's own actions, and the hands tremble)
                const int n = proc->engine.choreoUiCount.load() - figures;
                const auto felt = juce::StringArray::fromLines(dir.getChildFile("haptics.txt").loadFileAsString().trim()).size();
                say("the buttons through OpenXR: B started " + juce::String(n) + " figures, the hands trembled " + juce::String(felt) + " times", n == 2 && felt >= 4);
            }
            const auto kept = dir.findChildFiles(juce::File::findFiles, false, "eye*.ppm").size();
            say(scene + ": the session " + (live ? "runs" : "does not run (" + wv.vrSaidForTest() + "; " + wv.renderStats() + ")") + ", " + juce::String(kept) + " pictures handed over, " + wv.vrCostForTest() + ", both eyes prepared in " + juce::String(wv.vrEyesMsForTest(), 1) + " ms", live && kept >= 4);
            wv.vrShowForTest(0, -1, false);
            wv.setVrForTest(false);
            spin(500);
        }
        wv.removeFromDesktop();
    }

    template <typename Set, typename Run> void photoChecks(rysum::ui::WalkView &wv, Set &&setReal, Run &&run, const juce::String &which)
    {
        using namespace rysum;
        using namespace juce::gl;
        auto say = [](const juce::String &what, bool ok)
        { std::cout << (ok ? "ok   " : "FAIL ") << "photo: " << what << std::endl; };
        void *ctx = nullptr;
        juce::String why;
        if (!openPanoContext(ctx, why))
        {
            std::cout << "photo: skipped, no OpenGL here (" << why << ")" << std::endl;
            return;
        }
        juce::gl::loadFunctions();
        std::cout << "photo: " << (const char *)glGetString(GL_RENDERER) << std::endl;
        {
            PhotoGpu gpu;
            LightGpu light;
            const bool lightMade = light.create();
            say("the light in the air: its shaders are made", lightMade);
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            const bool made = gpu.create(why);
            say("shaders and textures made in " + juce::String(juce::Time::getMillisecondCounterHiRes() - t0, 0) + " ms " + why, made);
            const int w = 1280, h = 760;
            GLuint fbo = 0, tex = 0;
            glGenFramebuffers(1, &fbo);
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
            auto wanted = [&](const char *name) { return which.length() < 2 || juce::String(name).contains(which); };
            auto photo = [&](const char *name)
            {
                gpu.fixScaleForTest(0);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                glViewport(0, 0, w, h);
                PhotoFrame f = wv.photoFrameForTest();
                const LightFrame air = wv.lightFrameForTest();
                // (the probe, a face a picture, and the exposure need some pictures to settle)
                for (int i = 0; i < 70; ++i)
                {
                    ++f.frameNo;
                    gpu.render(f, w, h);
                }
                glFinish();
                // (the time of a picture as the clock has it, every one waited for)
                const double t1 = juce::Time::getMillisecondCounterHiRes();
                for (int i = 0; i < 12; ++i)
                {
                    ++f.frameNo;
                    gpu.render(f, w, h);
                    glFinish();
                }
                const double msEach = (juce::Time::getMillisecondCounterHiRes() - t1) / 12.0;
                if (!air.empty())
                {
                    // (rays of the pipes, trails: laid over it, as in the window)
                    const double t2 = juce::Time::getMillisecondCounterHiRes();
                    light.draw(air);
                    glFinish();
                    std::cout << "photo: " << name << ": " << air.beams.size() / 12 << " rays, " << air.strip.size() / 24 << " triangles of trails, "
                              << juce::Time::getMillisecondCounterHiRes() - t2 << " ms" << std::endl;
                }
                std::vector<uint8_t> px((size_t)(w * h * 4));
                glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                const auto err = glGetError();
                juce::Image img(juce::Image::RGB, w, h, false);
                double sum = 0.0, sq = 0.0;
                int white = 0;
                {
                    juce::Image::BitmapData bd(img, juce::Image::BitmapData::writeOnly);
                    for (int y = 0; y < h; ++y)
                        for (int x = 0; x < w; ++x)
                        {
                            const auto *p = px.data() + 4 * ((h - 1 - y) * w + x);
                            bd.setPixelColour(x, y, juce::Colour(p[0], p[1], p[2]));
                            const double l = (0.3 * p[0] + 0.59 * p[1] + 0.11 * p[2]) / 255.0;
                            sum += l;
                            sq += l * l;
                            white += l > 0.985 ? 1 : 0;
                        }
                }
                const double n = (double)w * h, mean = sum / n, dev = std::sqrt(juce::jmax(0.0, sq / n - mean * mean));
                auto file = outDir.getChildFile(juce::String("photo_") + name + ".png");
                file.deleteFile();
                juce::FileOutputStream os(file);
                juce::PNGImageFormat().writeImageToStream(img, os);
                const bool night = juce::String(name).contains("dark");
                say(juce::String(name) + ": " + juce::String(msEach, 1) + " ms a picture (the card says " + juce::String(gpu.gpuMs(), 1) + "), brightness " + juce::String(mean, 2) +
                        ", contrast " + juce::String(dev, 2) + ", burnt out " + juce::String(100.0 * white / n, 1) + " %, " +
                        juce::String((int)(((f.fixed != nullptr ? f.fixed->size() : 0) + f.moving.size()) / PhotoFrame::kFloats / 3)) +
                        " triangles, OpenGL " + juce::String((int)err),
                    gpu.isOk() && f.on && f.moving.size() > 1000 && err == GL_NO_ERROR && mean > (night ? 0.01 : 0.12) && mean < 0.75 && dev > (night ? 0.02 : 0.07) && white < 0.12 * n);
                return img;
            };
            auto pose = [&](float x, float y, float yaw, float pitch)
            {
                wv.setPoseForTest(x, y, yaw);
                wv.setPitchForTest(pitch);
            };
            if (made)
            {
                setReal("lookPhoto", 1.0f);
                for (int s = 0; s < kNumStops; ++s)
                    setReal(RysumProcessor::stopParamId(s), s == 0 || s == 1 || s == 2 || s == 5 || s == 6 ? 1.0f : 0.0f);
                if (wanted("hall")) { pose(0.0f, 0.0f, 0.0f, 0.0f); run(20, {}); photo("hall"); }
                if (wanted("side")) { pose(-3.0f, 2.0f, -70.0f, 4.0f); run(5, {}); photo("side"); }
                if (wanted("floor")) { pose(2.0f, 1.0f, 40.0f, -28.0f); run(5, {}); photo("floor"); }
                if (wanted("evening"))
                {
                    setReal("lookDay", 1.0f); setReal("lookHour", 18.8f); setReal("lookRays", 0.8f);
                    pose(-3.0f, 2.0f, -70.0f, 4.0f); run(5, {}); photo("evening");
                    setReal("lookDay", 0.0f); setReal("lookHour", 12.0f); setReal("lookRays", 0.0f);
                }
                if (wanted("sun"))
                {
                    // the button, with the light off and nothing set
                    proc->walkDark = true;
                    wv.setSunForTest(true);
                    pose(0.0f, 0.0f, 0.0f, 0.0f); run(5, {}); photo("sun");
                    wv.setSunForTest(false);
                }
                if (wanted("trails"))
                {
                    setReal(RysumProcessor::motionParamId(0), 8.0f); setReal("rate0", 0.6f);
                    setReal("lookTrails", 1.0f); setReal("lookTrailLen", 3.0f);
                    pose(0.0f, -4.0f, 0.0f, 0.0f);
                    run(60, {48, 55, 60, 64, 67});
                    for (int i = 0; i < 160; ++i) { run(3, {}); wv.photoFrameForTest(); }
                    photo("trails");
                    proc->walkDark = true; setReal("lookRays", 0.8f);
                    for (int i = 0; i < 20; ++i) { run(3, {}); wv.photoFrameForTest(); }
                    photo("trails_dark");
                    proc->walkDark = false; setReal("lookRays", 0.0f);
                    setReal("lookTrails", 0.0f); setReal(RysumProcessor::motionParamId(0), 0.0f);
                }
                if (wanted("dark"))
                {
                    proc->walkDark = true;
                    pose(0.0f, 0.0f, 0.0f, 0.0f); run(20, {60, 64, 67}); photo("dark");
                    proc->walkDark = false;
                }
                const auto shapeId = RysumProcessor::roomParamId(0, "Shape");
                if (wanted("shape"))
                {
                    setReal(shapeId, 7.0f); // (with an apse)
                    pose(0.0f, -2.0f, 10.0f, 5.0f); run(5, {}); photo("shape_apse");
                    setReal(shapeId, 6.0f);
                    pose(0.0f, 0.0f, 35.0f, 5.0f); run(5, {}); photo("shape_cross");
                    setReal(shapeId, 0.0f);
                }
                if (wanted("stuff"))
                {
                    // slabs, a wall of glass, one of mirrors, one of wood
                    proc->setSurfaceMaterial(0, kSurfFloor, 0); proc->setSurfaceMaterial(0, kSurfWall0 + 1, 3);
                    proc->setSurfaceMaterial(0, kSurfWall0 + 2, 5); proc->setSurfaceMaterial(0, kSurfWall0 + 3, 2);
                    pose(1.0f, -1.0f, 20.0f, -4.0f); run(5, {}); photo("stuff");
                    // all curtains, a carpet: no window (its own lamps)
                    proc->setSurfaceMaterial(0, -1, 4);
                    run(5, {}); photo("stuff_curtains");
                    proc->setSurfaceMaterial(0, -1, 1);
                    run(5, {}); photo("stuff_plaster");
                    proc->setSurfaceMaterial(0, -1, -1);
                }
                if (wanted("open"))
                {
                    setReal("simOpen", 2.0f); pose(0.0f, -3.0f, 15.0f, 8.0f); run(40, {}); photo("open_ruin"); setReal("simOpen", 0.0f);
                    run(40, {});
                }
                if (wanted("model"))
                {
                    auto objFile = outDir.getChildFile("photo_room.obj");
                    objFile.replaceWithText(rysum::makeTestObj());
                    proc->walkZUp = true;
                    wv.loadModelForTest(objFile);
                    pose(0.0f, 0.0f, 0.0f, 0.0f); run(5, {}); photo("model");
                }
                if (wanted("red"))
                {
                    // the red room: its materials reach the renderer, its lamps are found, no daylight comes in
                    int red = -1;
                    for (int i = 0; i < (int)rysum::builtInRooms().size(); ++i)
                        if (juce::String(rysum::builtInRooms()[(size_t)i].file) == rysum::kRedRoomFile) red = i;
                    wv.loadBuiltInRoomForTest(red);
                    run(5, {});
                    const auto m = proc->getWalkMesh();
                    say("red room: " + juce::String(m != nullptr ? (int)m->tris.size() : 0) + " triangles, " +
                            juce::String(m != nullptr ? (int)m->lampsAt.size() : 0) + " lamps",
                        m != nullptr && m->lampsAt.size() == 5 && m->lacquered && m->normals.size() == 3 * m->tris.size());
                    pose(0.0f, 0.0f, 0.0f, 2.0f); run(5, {}); photo("red_room");
                    pose(0.0f, 6.0f, 0.0f, 0.0f); run(5, {}); photo("red_statue");
                    pose(-1.2f, 4.6f, 28.0f, 2.0f); run(5, {}); photo("red_gown");
                    pose(3.2f, -3.2f, 38.0f, -3.0f); run(5, {}); photo("red_corner");
                    wv.setDarkForTest(true); pose(0.0f, 0.0f, 0.0f, 2.0f); run(5, {}); photo("red_dark"); wv.setDarkForTest(false);
                }
                if (wanted("pavillon"))
                {
                    // the pavilion: round shells with coordinates of their own, seen from the listening place and from a doorway
                    wv.loadBuiltInRoomForTest(rysum::builtInRoomIndex("rysum_philips_pavillon.obj"));
                    run(5, {});
                    const auto m = proc->getWalkMesh();
                    int shells = 0, withUv = 0;
                    if (m != nullptr)
                        for (const auto &t : m->tris) { shells += t.look == rysum::MeshLook::shell; withUv += t.hasUv; }
                    say("pavilion: " + juce::String(m != nullptr ? (int)m->tris.size() : 0) + " triangles, " + juce::String(shells) + " of the shells and ribs, " +
                            juce::String(withUv) + " with coordinates",
                        shells > 5000 && withUv == shells && m->normals.size() == 3 * m->tris.size());
                    pose(0.0f, 0.0f, 0.0f, 30.0f); run(5, {}); photo("pavillon_up");
                    pose(0.0f, 0.0f, 90.0f, 12.0f); run(5, {}); photo("pavillon_left");
                    pose(0.0f, 0.0f, 200.0f, 12.0f); run(5, {}); photo("pavillon_back");
                    pose(4.0f, -2.0f, 60.0f, 20.0f); run(5, {}); photo("pavillon_spike");
                    setReal("lookPhoto", 0.0f);
                    auto shotPlain = [&](const char *name)
                    {
                        const auto img = wv.createComponentSnapshot(wv.getLocalBounds(), true, 1.0f);
                        auto file = outDir.getChildFile(name);
                        file.deleteFile();
                        juce::FileOutputStream os(file);
                        juce::PNGImageFormat().writeImageToStream(img, os);
                    };
                    pose(0.0f, 0.0f, 0.0f, 30.0f); run(5, {}); shotPlain("photo_pavillon_print_up.png");
                    pose(0.0f, 0.0f, 90.0f, 12.0f); run(5, {}); shotPlain("photo_pavillon_print_left.png");
                    setReal("lookPhoto", 1.0f);
                }
                setReal("lookPhoto", 0.0f);
                say("switched off: nothing is gathered for the card", !wv.photoFrameForTest().on);
            }
            gpu.release();
            light.release();
            glDeleteFramebuffers(1, &fbo);
            glDeleteTextures(1, &tex);
            say("everything released, OpenGL " + juce::String((int)glGetError()), true);
        }
        closePanoContext(ctx);
    }

    /** the 360 degree picture of the last panoramaForTest drawn again by the graphics card (on a thread of its
        own, as the recorder does it) and compared with the processor's */
    template <typename Save, typename Say>
    void gpuPanoCheck(rysum::ui::WalkView &wv, const juce::String &what, Save &&saveJpg, Say &&say)
    {
        using namespace rysum;
        const PanoJob job = wv.panoJobForTest();
        for (int w : {2048, 3840})
        {
            juce::Image cpu, gpuImg;
            double msCpu = 0.0, msGpu = 0.0, msJpg = 0.0;
            juce::String why, card, lost;
            bool opened = false;
            std::thread t([&]
            {
                Raster face;
                double t0 = juce::Time::getMillisecondCounterHiRes();
                cpu = renderPanorama(job, w, face);
                msCpu = juce::Time::getMillisecondCounterHiRes() - t0;
                PanoGpu g;
                opened = g.open(why);
                card = g.cardName();
                if (opened)
                {
                    gpuImg = renderPanorama(job, w, face, &g, &lost); // (the first: the targets are made)
                    t0 = juce::Time::getMillisecondCounterHiRes();
                    for (int k = 0; k < 5; ++k)
                        gpuImg = renderPanorama(job, w, face, &g, &lost);
                    msGpu = (juce::Time::getMillisecondCounterHiRes() - t0) / 5.0;
                    if (!g.isOpen())
                        opened = false;
                }
                juce::MemoryOutputStream mo;
                juce::JPEGImageFormat jpg;
                jpg.setQuality(0.92f);
                t0 = juce::Time::getMillisecondCounterHiRes();
                jpg.writeImageToStream(cpu, mo);
                msJpg = juce::Time::getMillisecondCounterHiRes() - t0;
                g.close();
                if (opened && w == 2048)
                {
                    // the card failing on the way (the fourth face of the second frame): the processor draws that
                    // very frame and the ones after it
                    PanoGpu g2;
                    juce::String why2, lost2;
                    if (g2.open(why2))
                    {
                        g2.failAtFrameForTest(2);
                        const auto f1 = renderPanorama(job, w, face, &g2, &lost2);
                        const bool openAfter1 = g2.isOpen();
                        const auto f2 = renderPanorama(job, w, face, &g2, &lost2);
                        const auto f3 = renderPanorama(job, w, face, &g2, &lost2);
                        auto same = [&](const juce::Image &a, const juce::Image &b)
                        {
                            if (a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight())
                                return false;
                            for (int y = 0; y < a.getHeight(); y += 3)
                                for (int x = 0; x < a.getWidth(); x += 3)
                                    if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
                                        return false;
                            return true;
                        };
                        say("360: the card failing at the 4th face of the 2nd frame (" + lost2 +
                                "): the 1st from the card, the 2nd and 3rd from the processor, as it draws them",
                            openAfter1 && !g2.isOpen() && lost2 == "failAtFrameForTest" && f1.getWidth() == w &&
                                same(f2, cpu) && same(f3, cpu));
                    }
                }
            });
            t.join();
            if (!opened)
            {
                say("360 on the graphics card (" + what + "): not available (" + why + lost + "); the processor " +
                        juce::String(msCpu, 0) + " ms",
                    false);
                continue;
            }
            double sum = 0.0;
            int worst = 0;
            int64_t over8 = 0;
            {
                juce::Image::BitmapData a(cpu, juce::Image::BitmapData::readOnly), b(gpuImg, juce::Image::BitmapData::readOnly);
                for (int y = 0; y < cpu.getHeight(); ++y)
                    for (int x = 0; x < cpu.getWidth(); ++x)
                    {
                        const uint8_t *pa = a.getPixelPointer(x, y), *pb = b.getPixelPointer(x, y);
                        for (int k = 0; k < 3; ++k)
                        {
                            const int d = std::abs((int)pa[k] - (int)pb[k]);
                            sum += d;
                            worst = juce::jmax(worst, d);
                            over8 += d > 8 ? 1 : 0;
                        }
                    }
            }
            const double n = 3.0 * cpu.getWidth() * cpu.getHeight();
            if (w == 3840)
                saveJpg(gpuImg, "walk360_gpu_" + what.replace(",", "").replace(" ", "_") + ".jpg");
            say("360 on the graphics card (" + what + ", " + card + "), " + juce::String(w) + " wide: " +
                    juce::String(msGpu, 0) + " ms a frame (the processor " + juce::String(msCpu, 0) +
                    " ms, writing the JPEG " + juce::String(msJpg, 0) + " ms); apart from the processor's by " +
                    juce::String(sum / n, 2) + " of 255 on average, " + juce::String(100.0 * over8 / n, 3) +
                    " % more than 8, worst " + juce::String(worst),
                gpuImg.getWidth() == w && sum / n < 1.5 && 100.0 * over8 / n < 1.0 && lost.isEmpty());
        }
    }

    /** the video ffmpeg made of a recording, and its marks for YouTube */
    template <typename Say> void videoCheck(const juce::File &dir, Say &&say)
    {
        using namespace rysum;
        const auto mov = dir.getChildFile("rysum360.mov");
        if (Pano360Recorder::findFfmpeg() == juce::File())
        {
            say("360 video: no ffmpeg here - the folder has make_video.bat instead", dir.getChildFile("make_video.bat").existsAsFile() && !mov.exists());
            return;
        }
        const auto info = readSpatialMetadata(mov);
        say("360 video: " + mov.getFileName() + " " + juce::String(mov.getSize() >> 10) + " kB, spherical V1 " +
                (info.v1 ? "yes" : "no") + ", V2 " + (info.v2 ? "yes" : "no") + ", SA3D " + (info.sa3d ? "yes" : "no") +
                " (order " + juce::String(info.sa3dOrder) + ", " + juce::String(info.sa3dChannels) + " ch), sound '" +
                info.soundFormat + "' " + juce::String(info.soundChannels) + " ch; the version without the marks " +
                (dir.getChildFile("rysum360_ohne_metadaten.mov").exists() ? "still there" : "gone"),
            mov.existsAsFile() && info.v1 && info.v2 && info.sa3d && info.sa3dOrder == 1 && info.sa3dChannels == 4 &&
                info.soundChannels == 4 && !dir.getChildFile("rysum360_ohne_metadaten.mov").exists());
        // the whole video decodes (ffmpeg reads every frame and sample) - and a "fast start" file, its 'moov'
        // before the media, marked too: the chunk offsets must move with the grown 'moov'
        auto run = [](const juce::StringArray &a, juce::String &out)
        {
            juce::ChildProcess p;
            if (!p.start(a, juce::ChildProcess::wantStdErr | juce::ChildProcess::wantStdOut))
                return -1;
            out = p.readAllProcessOutput();
            p.waitForProcessToFinish(60000);
            return (int)p.getExitCode();
        };
        const auto ff = Pano360Recorder::findFfmpeg().getFullPathName();
        juce::String o1, o2, o3;
        const int dec = run({ff, "-v", "error", "-i", mov.getFullPathName(), "-f", "null", "-"}, o1);
        const auto fsRaw = dir.getChildFile("faststart_raw.mov"), fs = dir.getChildFile("faststart_360.mov");
        auto args = Pano360Recorder::ffmpegArgs(Pano360Recorder::Settings{1024, 30, 92}, dir.getChildFile("frames"),
                                                dir.getChildFile("ambix.wav"), fsRaw);
        args.insert(args.size() - 1, "-movflags");
        args.insert(args.size() - 1, "+faststart");
        args.insert(0, ff);
        const int made = run(args, o2);
        juce::String err;
        const bool marked = made == 0 && injectSpatialMetadata(fsRaw, fs, err);
        const int dec2 = marked ? run({ff, "-v", "error", "-i", fs.getFullPathName(), "-f", "null", "-"}, o3) : -1;
        const auto fsInfo = readSpatialMetadata(fs);
        say("360 video decodes without an error (" + juce::String(dec) + ": " + o1.trim().substring(0, 200) +
                "); a fast-start file marked " + (marked ? "ok" : err) + ", decodes (" + juce::String(dec2) + ": " +
                o3.trim().substring(0, 200) + "), V1/V2/SA3D " + (fsInfo.v1 ? "y" : "n") + (fsInfo.v2 ? "y" : "n") +
                (fsInfo.sa3d ? "y" : "n"),
            dec == 0 && o1.trim().isEmpty() && marked && dec2 == 0 && o3.trim().isEmpty() && fsInfo.v1 && fsInfo.v2 &&
                fsInfo.sa3d);
        fsRaw.deleteFile();
    }

    /** RYSUM_WALK_GLITCH (with RYSUM_ONLY_WALK): "Glitch" - every effect breaks the picture, all off it stays whole,
        the same frames give the same pictures, the attacks and the headset's limits, the processor's time a frame */
    template <typename SetReal, typename Run, typename Shot>
    void glitchChecks(rysum::ui::WalkView &wv, SetReal &&setReal, Run &&run, Shot &&shot)
    {
        using namespace rysum;
        auto say = [](const juce::String &what, bool ok)
        { std::cout << what << (ok ? "  ok" : "  FAIL") << std::endl; };
        auto snap = [&] { return wv.createComponentSnapshot(wv.getLocalBounds(), true, 1.0f); };
        auto changed = [](const juce::Image &a, const juce::Image &b)
        {
            int c = 0, n = 0;
            for (int y = 0; y < a.getHeight(); y += 2)
                for (int x = 0; x < a.getWidth(); x += 2, ++n)
                {
                    const auto p = a.getPixelAt(x, y), q = b.getPixelAt(x, y);
                    if (std::abs((int)p.getRed() - (int)q.getRed()) + std::abs((int)p.getGreen() - (int)q.getGreen()) +
                            std::abs((int)p.getBlue() - (int)q.getBlue()) > 24)
                        ++c;
                }
            return 100.0 * c / juce::jmax(1, n);
        };
        auto same = [](const juce::Image &a, const juce::Image &b)
        {
            if (a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight())
                return false;
            for (int y = 0; y < a.getHeight(); ++y)
                for (int x = 0; x < a.getWidth(); ++x)
                    if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
                        return false;
            return true;
        };
        const char *ids[]{"glitchMosh", "glitchSort", "glitchSplit", "glitchCrush", "glitchTear", "glitchScan", "glitchStutter"};
        auto allOff = [&]
        {
            for (auto id : ids)
                setReal(id, 0.0f);
            setReal("glitchAttack", 0.0f);
        };
        allOff();
        setReal(RysumProcessor::roomParamId(0, "Shape"), 0.0f);
        setReal(RysumProcessor::stopParamId(6), 1.0f);
        run(30, {48, 55, 60, 64, 67});
        wv.setPoseForTest(0.0f, -2.0f, 0.0f);
        wv.setPitchForTest(-8.0f);
        run(6, {});
        wv.setGlitchOpenForTest(true);
        run(2, {});
        shot("walk_glitch_panel.png");
        wv.setGlitchOpenForTest(false);
        const auto base = snap();
        const auto base2 = snap();
        const double noise = changed(base, base2);
        say("Glitch all off: nothing broken (" + juce::String(noise, 2) + " % changes frame to frame), the processor's pass not run",
            !wv.glitchFrameForTest().active() && noise < 30.0);

        // the pass alone, on a picture of the view: every effect changes it; the same frames give the same pictures
        juce::Image src = base.rescaled(1080, 642);
        {
            const float amounts[]{0.8f, 0.8f, 0.6f, 0.6f, 1.0f, 1.0f, 0.0f};
            for (int e = 0; e < 6; ++e)
            {
                glitch::Settings s;
                float *a[]{&s.a.mosh, &s.a.sort, &s.a.split, &s.a.crush, &s.a.tear, &s.a.scan};
                *a[e] = amounts[e];
                glitch::Driver d;
                glitch::Pass p;
                juce::Image out;
                // (moved: the mosh needs a last frame and a camera that turns; the tear rows change by frame)
                for (int f = 0; f < 6; ++f)
                    out = p.run(src, d.step(s, 0, 0.0f, 1.0f / 30.0f, 0.01f, 0.0f, false)).createCopy();
                const double pc = changed(out, src);
                say(juce::String("Glitch ") + ids[e] + " alone: " + juce::String(pc, 1) + " % of the picture broken, " +
                        juce::String(p.lastMs, 1) + " ms",
                    pc > (e == 5 ? 3.0 : 1.0));
            }
            // determinism: two passes over the same frames, with attacks and stuttering
            glitch::Settings s;
            s.a = {0.5f, 0.6f, 0.4f, 0.3f, 0.6f, 0.5f, 0.6f};
            s.attack = 0.5f;
            glitch::Driver d1, d2;
            glitch::Pass p1, p2;
            bool equal = true, held = false;
            for (int f = 0; f < 24; ++f)
            {
                const int attacks = f / 5;
                const auto f1 = d1.step(s, attacks, 0.8f, 1.0f / 60.0f, 0.004f * (float)f, -0.002f, false);
                const auto f2 = d2.step(s, attacks, 0.8f, 1.0f / 60.0f, 0.004f * (float)f, -0.002f, false);
                held = held || f1.hold;
                equal = equal && same(p1.run(src, f1), p2.run(src, f2));
            }
            say("Glitch: the same frames give the same pictures (24 frames, attacks, stuttering " + juce::String(held ? "held" : "never held") + ")",
                equal && held);
            // the headset: no stuttering, no mosh, the rest at half
            glitch::Driver dh;
            s.attack = 0.0f;
            const auto fh = dh.step(s, 0, 0.0f, 1.0f / 90.0f, 0.0f, 0.0f, true);
            say("Glitch in the headset: mosh " + juce::String(fh.a.mosh, 2) + ", stutter " + juce::String(fh.a.stutter, 2) + ", sort " +
                    juce::String(fh.a.sort, 2) + " of 0.6",
                fh.a.mosh == 0.0f && fh.a.stutter == 0.0f && std::abs(fh.a.sort - 0.3f) < 1e-4f && !fh.hold);
            // the processor's time a frame at a film's size (1080 x 1920), everything on
            juce::Image big = base.rescaled(1080, 1920);
            glitch::Driver db;
            glitch::Pass pb;
            s.a.stutter = 0.0f;
            double worst = 0.0, sum = 0.0;
            for (int f = 0; f < 6; ++f)
            {
                pb.run(big, db.step(s, 0, 0.0f, 1.0f / 60.0f, 0.003f, 0.0f, false));
                sum += pb.lastMs;
                worst = juce::jmax(worst, pb.lastMs);
            }
            say("Glitch at 1080 x 1920, all on: " + juce::String(sum / 6.0, 1) + " ms a frame on average, " + juce::String(worst, 1) +
                    " ms at most (the processor's pass; the card's is a shader)",
                worst < 1500.0);
        }

        // in the view: the controls break the picture; on attacks only, quiet until a note
        setReal("glitchSplit", 0.6f);
        setReal("glitchTear", 1.0f);
        setReal("glitchScan", 0.8f);
        setReal("glitchCrush", 0.3f);
        setReal("glitchSort", 0.6f);
        setReal("glitchMosh", 0.4f);
        snap();
        const auto broken = snap();
        shot("walk_glitch_on.png");
        const double pcOn = changed(broken, base2);
        say("Glitch in the 3D view: " + juce::String(pcOn, 1) + " % of the picture broken, the pass " +
                juce::String(wv.glitchMsForTest(), 1) + " ms",
            wv.glitchFrameForTest().active() && pcOn > noise + 5.0);
        setReal("glitchAttack", 1.0f);
        setReal("glitchTime", 0.2f);
        for (int i = 0; i < 40; ++i)
            snap();
        const auto quiet = snap();
        const double pcQuiet = changed(quiet, base2);
        run(1, {72});
        snap();
        const auto hit = snap();
        shot("walk_glitch_attack.png");
        const double pcHit = changed(hit, base2);
        say("Glitch on attacks: before a note " + juce::String(pcQuiet, 1) + " % broken, after one " + juce::String(pcHit, 1) + " %",
            pcQuiet < noise + 3.0 && pcHit > pcQuiet + 3.0);
        allOff();
        setReal("glitchTime", 0.35f);
        snap();
        say("Glitch all off again: the frame decides nothing", !wv.glitchFrameForTest().active());
        std::cout << "glitch: done" << std::endl;
    }

    /** RYSUM_WALK_360 (with RYSUM_ONLY_WALK): the 360° picture and a short recording */
    template <typename SetReal> void pano360Checks(rysum::ui::WalkView &wv, SetReal &&setReal)
    {
        using namespace rysum;
        auto say = [](const juce::String &what, bool ok)
        { std::cout << what << (ok ? "  ok" : "  FAIL") << std::endl; };
        juce::AudioBuffer<float> b4(juce::jmax(4, proc->getTotalNumOutputChannels()), 512);
        auto run = [&](int blocks, std::initializer_list<int> on)
        {
            for (int b = 0; b < blocks; ++b)
            {
                juce::MidiBuffer mb;
                if (b == 0)
                    for (int n : on)
                        mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                b4.clear();
                proc->processBlock(b4, mb);
            }
        };
        auto saveJpg = [&](const juce::Image &img, const juce::String &name)
        {
            auto f = outDir.getChildFile(name);
            f.deleteFile();
            juce::FileOutputStream os(f);
            juce::JPEGImageFormat jpg;
            jpg.setQuality(0.9f);
            jpg.writeImageToStream(img, os);
            std::cout << "wrote " << f.getFullPathName() << std::endl;
        };
        setReal("output", 1.0f); // AmbiX 1
        setReal(RysumProcessor::roomParamId(0, "Shape"), 0.0f);
        run(30, {48, 55, 60, 64, 67, 72});
        wv.setPoseForTest(0, 0, 30); // (the view turned: the panorama stays with the room)
        run(4, {});
        for (int w : {2048, 3840})
        {
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            auto pano = wv.panoramaForTest(w);
            const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
            say("360: " + juce::String((int)wv.panoTrianglesForTest()) + " triangles, " + juce::String(pano.getWidth()) + " x " + juce::String(pano.getHeight()) + " in " +
                    juce::String(ms, 0) + " ms",
                pano.getWidth() == w && pano.getHeight() == w / 2);
            saveJpg(pano, "walk360_" + juce::String(w) + ".jpg");
        }
        gpuPanoCheck(wv, "Saal", saveJpg, say);
        // which way round: a lantern 2 m to the left of the eye, in the dark, lights the left quarter
        {
            const auto eye = wv.eyeForTest();
            proc->walkLanterns.clear();
            proc->walkLanterns.push_back({eye.x - 2.0f, eye.y, eye.z});
            wv.setDarkForTest(true);
            run(4, {});
            auto pano = wv.panoramaForTest(1024);
            saveJpg(pano, "walk360_lantern_left.jpg");
            auto lum = [&](int x, int y)
            {
                float s = 0.0f;
                for (int dy = -6; dy <= 6; ++dy)
                    for (int dx = -6; dx <= 6; ++dx)
                        s += pano.getPixelAt(x + dx, y + dy).getBrightness();
                return s / 169.0f;
            };
            const float left = lum(256, 256), right = lum(768, 256), front = lum(512, 256);
            say("360: a lantern on the left lights x = W/4 (" + juce::String(left, 3) + ") more than the right (" +
                    juce::String(right, 3) + ") and the front (" + juce::String(front, 3) + ")",
                left > right + 0.05f && left > front + 0.05f);
            proc->walkLanterns.clear();
            wv.setDarkForTest(false);
        }
        // a recording of two seconds: the audio is the clock
        {
            auto dir = outDir.getChildFile("rec360");
            dir.deleteRecursively();
            const bool started = wv.startPanoForTest(dir, juce::SystemStats::getEnvironmentVariable("RYSUM_360_WIDTH", "1024").getIntValue(), 30);
            for (int i = 0; i < 40; ++i)
            {
                run(5, i == 0 ? std::initializer_list<int>{50, 57, 62} : std::initializer_list<int>{});
                wv.frameForTest(); // (a frame of the view: its scene kept when one is due)
            }
            const double secs = proc->pano360.secondsRecorded();
            const auto pics = proc->pano360.scenesKept();
            const auto sceneBytes = dir.getChildFile("scene.bin").getSize();
            wv.stopPanoForTest();
            const double tDraw = juce::Time::getMillisecondCounterHiRes();
            while (proc->pano360.state() != Pano360Recorder::State::idle &&
                   juce::Time::getMillisecondCounterHiRes() - tDraw < 120000.0)
                juce::Thread::sleep(20);
            std::cout << "360 recording: " << pics << " scenes, scene.bin " << (sceneBytes >> 10)
                      << " kB before the end, drawn in "
                      << juce::String((juce::Time::getMillisecondCounterHiRes() - tDraw) / 1000.0, 1) << " s ("
                      << juce::String(proc->pano360.lastFrameMs(), 0) << " ms per frame)" << std::endl;
            const auto givenAfter = proc->pano360.framesTotal();
            const int frames = dir.getChildFile("frames").getNumberOfChildFiles(juce::File::findFiles, "*.jpg");
            const int want = (int)givenAfter;
            videoCheck(dir, say);
            juce::WavAudioFormat wavFmt;
            std::unique_ptr<juce::AudioFormatReader> rd(
                wavFmt.createReaderFor(dir.getChildFile("ambix.wav").createInputStream().release(), true));
            float peak = 0.0f;
            if (rd != nullptr)
            {
                juce::AudioBuffer<float> a((int)rd->numChannels, (int)rd->lengthInSamples);
                rd->read(&a, 0, (int)rd->lengthInSamples, 0, true, true);
                for (int c = 0; c < a.getNumChannels(); ++c)
                    peak = juce::jmax(peak, a.getMagnitude(c, 0, a.getNumSamples()));
            }
            say("360 recording: " + juce::String(secs, 2) + " s, " + juce::String(frames) + " frames (" +
                    juce::String(want) + " due, " + juce::String(pics) + " drawn), ambix.wav " +
                    (rd != nullptr ? juce::String((int)rd->numChannels) + " ch, " +
                                         juce::String((double)rd->lengthInSamples / rd->sampleRate, 2) + " s"
                                   : juce::String("missing")) +
                    ", peak " + juce::String(peak, 3),
                started && frames == want && std::abs((double)frames - secs * 30.0) <= 1.5 && rd != nullptr && rd->numChannels == 4 &&
                    std::abs((double)rd->lengthInSamples / rd->sampleRate - secs) < 0.01 && peak > 1.0e-4f &&
                    dir.getChildFile("make_video.bat").existsAsFile() && !dir.getChildFile("scene.bin").exists());
        }
        // with a built-in model (thousands of triangles, kept once) and the light off
        {
            wv.loadBuiltInRoomForTest(1);
            wv.setDarkForTest(true);
            wv.setPoseForTest(0, 0, 0);
            run(10, {48, 60, 64, 67});
            auto dir = outDir.getChildFile("rec360_model");
            dir.deleteRecursively();
            const bool started = wv.startPanoForTest(dir, 2048, 30);
            int64_t sceneBytes = 0;
            for (int i = 0; i < 20; ++i)
            {
                run(5, {});
                wv.frameForTest();
                if (i == 19)
                    sceneBytes = dir.getChildFile("scene.bin").getSize();
            }
            const auto scenes = proc->pano360.scenesKept();
            wv.stopPanoForTest();
            const double tDraw = juce::Time::getMillisecondCounterHiRes();
            while (proc->pano360.state() != Pano360Recorder::State::idle &&
                   juce::Time::getMillisecondCounterHiRes() - tDraw < 120000.0)
                juce::Thread::sleep(20);
            const int frames = dir.getChildFile("frames").getNumberOfChildFiles(juce::File::findFiles, "*.jpg");
            say("360 recording with a model, light off: " + juce::String(scenes) + " scenes, scene.bin " +
                    juce::String(sceneBytes >> 10) + " kB, " + juce::String(frames) + " frames of " +
                    juce::String(proc->pano360.framesTotal()) + ", " +
                    juce::String(proc->pano360.lastFrameMs(), 0) + " ms per frame",
                started && frames == (int)proc->pano360.framesTotal() && frames > 25 &&
                    !dir.getChildFile("scene.bin").exists());
            auto last = juce::ImageFileFormat::loadFrom(
                dir.getChildFile("frames").getChildFile("f_" + juce::String(frames / 2).paddedLeft('0', 6) + ".jpg"));
            if (last.isValid())
                saveJpg(last, "walk360_model_dark.jpg");
            videoCheck(dir, say);
            {
                // the same scene of the model, light off, on the card and from the processor
                wv.panoramaForTest(1024);
                gpuPanoCheck(wv, "model, light off", saveJpg, say);
            }
            wv.setDarkForTest(false);
            proc->clearWalkModel();
        }
    }

    /** the walk itself: smooth walking, a jump, materials of single surfaces, a model that stops the
        walker and hides pipes, the player pulling the pipes */
    template <typename SetReal, typename Run, typename Shot>
    void walkChecks(rysum::ui::WalkView &wv, SetReal &&setReal, Run &&run, Shot &&shot)
    {
        using namespace rysum;
        auto say = [](const juce::String &what, bool ok)
        { std::cout << what << (ok ? "  ok" : "  FAIL") << std::endl; };
        auto roomOf = [&]
        {
            RoomParams r = proc->readParams().roomAt(0);
            finishPlan(r, proc->getDrawnPlan(0));
            return r;
        };
        proc->clearWalkModel();
        setReal(RysumProcessor::roomParamId(0, "Shape"), 0.0f);
        run(10, {});
        // ---- smooth walking: the speed builds up, and dies away after the key is let go
        // (at the usual pace: this computer's own walking pace, Steuerung, is given back afterwards)
        const auto ownControls = rysum::ui::WalkView::controls();
        {
            auto c = ownControls;
            c.walk = 1.0f;
            rysum::ui::WalkView::setControls(c);
        }
        wv.setPoseForTest(0, 0, 0);
        const float y0 = proc->walkPose[1].load();
        for (int i = 0; i < 6; ++i)
            wv.advanceForTest(1.0 / 60.0, true, false, false, false, false);
        const float yEarly = proc->walkPose[1].load() - y0;
        for (int i = 0; i < 54; ++i)
            wv.advanceForTest(1.0 / 60.0, true, false, false, false, false);
        const float y1 = proc->walkPose[1].load() - y0;
        for (int i = 0; i < 60; ++i)
            wv.advanceForTest(1.0 / 60.0, false, false, false, false, false);
        const float y2 = proc->walkPose[1].load() - y0;
        say("walk: 0.1 s " + juce::String(yEarly, 3) + " m (at once it would be 0.16), 1 s " +
                juce::String(y1, 2) + " m, coasting on " + juce::String(y2 - y1, 2) + " m",
            yEarly > 0.01f && yEarly < 0.1f && y1 > 1.2f && y1 < 1.6f && y2 - y1 > 0.05f &&
                y2 - y1 < 0.5f);
        rysum::ui::WalkView::setControls(ownControls);
        // ---- a jump: up, and down again
        float top = 0.0f;
        wv.advanceForTest(1.0 / 60.0, false, false, false, false, true);
        int frames = 1;
        for (; frames < 240; ++frames)
        {
            wv.advanceForTest(1.0 / 60.0, false, false, false, false, false);
            top = juce::jmax(top, wv.heightForTest());
            if (frames > 3 && wv.heightForTest() <= 0.0f)
                break;
        }
        say("jump: " + juce::String(top, 2) + " m high, back on the floor after " +
                juce::String(frames / 60.0, 2) + " s, the engine's listener at " +
                juce::String(proc->engine.viewZ.load(), 2) + " m",
            top > 0.6f && top < 1.2f && frames < 80 && wv.heightForTest() == 0.0f &&
                proc->engine.viewZ.load() == 0.0f);
        // ---- flying: Space rises, X sinks, letting go of flying falls back to the floor
        {
            wv.setPoseForTest(0, 0, 0);
            wv.setFlyingForTest(true);
            for (int i = 0; i < 60; ++i)
                wv.advanceForTest(1.0 / 60.0, false, false, false, false, true);
            const float up = wv.heightForTest();
            for (int i = 0; i < 60; ++i)
                wv.advanceForTest(1.0 / 60.0, false, false, false, false, false);
            const float hover = wv.heightForTest();
            wv.setDownForTest(true);
            for (int i = 0; i < 30; ++i)
                wv.advanceForTest(1.0 / 60.0, false, false, false, false, false);
            wv.setDownForTest(false);
            const float sunk = wv.heightForTest();
            wv.setFlyingForTest(false);
            for (int i = 0; i < 180; ++i)
                wv.advanceForTest(1.0 / 60.0, false, false, false, false, false);
            const float landed = wv.heightForTest();
            say("fly: 1 s of Space " + juce::String(up, 2) + " m up, hovering at " + juce::String(hover, 2) +
                    " m, X down to " + juce::String(sunk, 2) + " m, walking again " + juce::String(landed, 2) + " m",
                up > 1.5f && hover >= up && sunk < hover - 0.5f && landed == 0.0f);
        }
        // ---- through the walls: walking on and on goes out of the Saal; switched off, back inside
        {
            const float L = proc->engine.heard[0].L.load();
            wv.setPoseForTest(0, 0, 0);
            wv.setNoclipForTest(true);
            for (int i = 0; i < 60 * 12; ++i)
                wv.advanceForTest(1.0 / 60.0, true, false, false, false, false, true);
            const float outY = wv.eyeForTest().y;
            wv.setNoclipForTest(false);
            const float backY = wv.eyeForTest().y;
            say("noclip: the Saal " + juce::String(L, 1) + " m long, walked to y " + juce::String(outY, 1) +
                    " m, walls back on: " + juce::String(backY, 1) + " m",
                outY > L + 2.0f && backY < L);
            wv.setPoseForTest(0, 0, 0);
        }
        // ---- VR: the headset's poses in the Saal's terms, the eyes' views as the renderer projects them, and a
        //      headset that is only pretended (no runtime is started here)
        {
            namespace xv = rysum::vr;
            auto quat = [](float ax, float ay, float az, float deg) {
                const float h = juce::degreesToRadians(deg) * 0.5f;
                xv::Pose p;
                p.qx = ax * std::sin(h); p.qy = ay * std::sin(h); p.qz = az * std::sin(h); p.qw = std::cos(h);
                return p;
            };
            xv::Anchor an;
            const auto c0 = xv::toSaal(xv::Pose{}, an);
            const bool idOk = std::abs(c0.fwd.y - 1.0f) < 1.0e-5f && std::abs(c0.up.z - 1.0f) < 1.0e-5f &&
                              std::abs(c0.right.x - 1.0f) < 1.0e-5f;
            const float left90 = xv::headYaw(quat(0, 1, 0, 90.0f));
            const float up30 = xv::pitchOf(xv::toSaal(quat(1, 0, 0, 30.0f), an).fwd);
            xv::Anchor turned;
            turned.yaw = 90.0f;
            xv::Pose ahead;
            ahead.pz = -0.5f;
            const auto c1 = xv::toSaal(ahead, turned);
            // the eye's symmetric view: the renderer's projection and the headset's must agree
            xv::Pose eyeP = quat(0.3f, 0.9f, 0.3f, 25.0f);
            eyeP.px = 0.03f; eyeP.py = 1.6f;
            const auto ce = xv::toSaal(eyeP, an);
            const float th = 1.3f, tv = 1.1f;
            rysum::Raster R;
            R.setSize(512, juce::roundToInt(512.0f * tv / th));
            R.setCameraTan(ce.eye, ce.right, ce.fwd, th);
            float worst = 0.0f;
            for (int i = 0; i < 20; ++i)
            {
                const V3 p = ce.eye + ce.fwd * (2.0f + (float)i * 0.3f) + ce.right * (0.15f * (float)(i % 7) - 0.4f) +
                             ce.up * (0.1f * (float)(i % 5) - 0.2f);
                float sx, sy, d, x, y;
                if (!R.project(p, sx, sy, d) || !xv::project(ce, th, tv, p, x, y)) { worst = 1.0f; break; }
                worst = juce::jmax(worst, std::abs(sx / (float)R.width() * 2.0f - 1.0f - x),
                                   std::abs(1.0f - sy / (float)R.height() * 2.0f - y));
            }
            say("vr maths: straight ahead " + juce::String(idOk ? "ok" : "wrong") + ", head turned left " +
                    juce::String(left90, 1) + " deg, up " + juce::String(up30, 1) + " deg, a step ahead with the body at 90 deg -> (" +
                    juce::String(c1.eye.x, 2) + ", " + juce::String(c1.eye.y, 2) + "), eye view vs renderer " +
                    juce::String(worst, 6),
                idOk && std::abs(left90 - 90.0f) < 0.01f && std::abs(up30 - 30.0f) < 0.01f &&
                    std::abs(c1.eye.x + 0.5f) < 1.0e-4f && std::abs(c1.eye.y) < 1.0e-4f && worst < 1.0e-4f);

            // a pretended headset: standing 1.6 m tall, eyes 6.4 cm apart, looking ahead
            auto located = [&](float headYawDeg) {
                xv::Located v;
                v.valid = true;
                v.floor = true;
                v.head = quat(0, 1, 0, headYawDeg);
                v.head.py = 1.6f;
                for (int e = 0; e < 2; ++e)
                {
                    v.eye[e].pose = v.head;
                    float ox, oy, oz;
                    xv::rotate(v.head, e == 0 ? -0.032f : 0.032f, 0.0f, 0.0f, ox, oy, oz);
                    v.eye[e].pose.px += ox; v.eye[e].pose.py += oy; v.eye[e].pose.pz += oz;
                    v.eye[e].fov = { -1.2f, e == 0 ? 1.0f : 1.2f, -1.15f, 1.05f };
                    if (e == 1) v.eye[e].fov.l = -1.0f;
                }
                return v;
            };
            wv.setPoseForTest(0, 0, 0);
            wv.setVrViewForTest(located(0.0f));
            for (int i = 0; i < 3; ++i) wv.frameForTest();
            const auto& vf = wv.vrFrameForTest();
            const size_t nL = vf.eye[0].verts.size() / 12, nR = vf.eye[1].verts.size() / 12;
            double mx[2] {};
            for (int e = 0; e < 2; ++e)
            {
                const auto& v = vf.eye[e].verts;
                for (size_t i = 0; i < v.size(); i += 12) mx[e] += v[i];
                mx[e] /= juce::jmax((size_t)1, v.size() / 12);
            }
            const float ms = wv.vrEyesMsForTest();
            // the head turned 90 degrees to the left: the ears follow, and walking goes that way
            wv.setVrViewForTest(located(90.0f));
            wv.frameForTest();
            const float earYaw = proc->engine.viewYaw.load();
            const float x0 = proc->walkPose[0].load();
            for (int i = 0; i < 60; ++i)
            {
                wv.advanceForTest(1.0 / 60.0, true, false, false, false, false);
            }
            const float moved = proc->walkPose[0].load() - x0;
            say("vr eyes: " + juce::String((int)nL) + " / " + juce::String((int)nR) + " triangles, the left eye's middle " +
                    juce::String(mx[0], 3) + " right of the right eye's " + juce::String(mx[1], 3) + ", both eyes " +
                    juce::String(ms, 2) + " ms; head turned left: the ears at " + juce::String(earYaw, 1) +
                    " deg, walking went " + juce::String(moved, 2) + " m along x",
                nL > 100 && nR > 100 && mx[0] > mx[1] && std::abs(earYaw - 90.0f) < 1.0f && moved < -0.8f && ms < 40.0f);

            // the controllers: the right stick turns in steps and rises, the left one walks, Y held is the wheel that flies
            {
                auto v = located(0.0f);
                wv.setVrViewForTest(xv::Located{});
                wv.frameForTest();
                wv.setPoseForTest(0, 0, 0);
                wv.setVrViewForTest(v);
                wv.frameForTest();
                const float yaw0 = wv.yawForTest();
                v.pad.turnX = 1.0f;
                wv.setVrViewForTest(v); wv.frameForTest();
                for (int i = 0; i < 10; ++i) wv.vrPadForTest(1.0 / 60.0);           // (held: one step only)
                const float yaw1 = wv.yawForTest();
                v.pad.turnX = 0.0f;
                wv.setVrViewForTest(v); wv.frameForTest();
                wv.vrPadForTest(1.0 / 60.0);
                v.pad.turnX = 1.0f;
                wv.setVrViewForTest(v); wv.frameForTest();
                wv.vrPadForTest(1.0 / 60.0);
                const float yaw2 = wv.yawForTest();
                v.pad.turnX = 0.0f;
                wv.setPoseForTest(0, 0, 0);
                v.pad.moveY = 1.0f;
                wv.setVrViewForTest(v); wv.frameForTest();
                const float y0 = proc->walkPose[1].load();
                for (int i = 0; i < 60; ++i) wv.vrPadForTest(1.0 / 60.0);
                const float walked = proc->walkPose[1].load() - y0;
                v.pad.moveY = 0.0f;
                for (int i = 0; i < 60; ++i) wv.vrPadForTest(1.0 / 60.0);
                // (Y held: the wheel; its fourth choice, to the lower right, flies)
                auto flyByWheel = [&] {
                    ++v.pad.downs[xv::Pad::y];
                    wv.setVrViewForTest(v); wv.frameForTest();
                    for (int i = 0; i < 30; ++i) wv.vrPadForTest(1.0 / 60.0);
                    v.pad.moveX = 0.707f; v.pad.moveY = -0.707f;
                    wv.setVrViewForTest(v); wv.frameForTest();
                    for (int i = 0; i < 5; ++i) wv.vrPadForTest(1.0 / 60.0);
                    v.pad.moveX = v.pad.moveY = 0.0f;
                    ++v.pad.ups[xv::Pad::y];
                    wv.setVrViewForTest(v); wv.frameForTest();
                    wv.vrPadForTest(1.0 / 60.0);
                };
                flyByWheel();
                v.pad.turnY = 1.0f;
                wv.setVrViewForTest(v); wv.frameForTest();
                for (int i = 0; i < 30; ++i) wv.vrPadForTest(1.0 / 60.0);
                const float rose = wv.heightForTest();
                v.pad.turnY = 0.0f;
                flyByWheel();
                wv.setVrViewForTest(v); wv.frameForTest();
                for (int i = 0; i < 240; ++i) wv.vrPadForTest(1.0 / 60.0);
                const float landed = wv.heightForTest();
                say("vr sticks: turned " + juce::String(yaw1 - yaw0, 1) + " deg held, " + juce::String(yaw2 - yaw0, 1) +
                        " deg after a second push; walked " + juce::String(walked, 2) + " m in 1 s; flying by the wheel, the right stick up: " +
                        juce::String(rose, 2) + " m up, flying off: back at " + juce::String(landed, 2) + " m",
                    std::abs(juce::jmax(yaw1 - yaw0, yaw0 - yaw1) - 30.0f) < 0.01f && std::abs(std::abs(yaw2 - yaw0) - 60.0f) < 0.01f &&
                        walked > 0.5f && rose > 0.5f && landed == 0.0f);

                // a hand pointing at a pipe: it is found, the trigger knocks it, the grip takes it, letting go throws it
                wv.setPoseForTest(0, 0, 0);
                v = located(0.0f);
                wv.setVrViewForTest(v);
                for (int i = 0; i < 3; ++i) wv.frameForTest();
                const auto motion0 = RysumProcessor::motionParamId(0);
                const float motionWas = proc->apvts.getRawParameterValue(motion0)->load();
                V3 pc;
                const int ps = wv.anyPipeForTest(pc, xv::toSaal(v.head, wv.vrAnchorForTest()).eye);
                bool found = false, held = false, gone = false;
                if (ps >= 0)
                {
                    // the hand 30 cm below the eyes, pointing at the pipe: its pose in the headset's space
                    const auto an = wv.vrAnchorForTest();
                    const auto head = xv::toSaal(v.head, an);
                    const V3 hand = head.eye - V3{0.0f, 0.0f, 0.3f};
                    const V3 dS = normalised(pc - hand);
                    const float back = -(an.yaw - an.refYaw);
                    const V3 rel = xv::turnZ(hand - an.feet, back), dl = xv::turnZ(dS, back);
                    xv::Hand hd;
                    hd.active = true;
                    hd.aim.px = rel.x + an.refX; hd.aim.py = rel.z - an.lift; hd.aim.pz = -rel.y + an.refZ;
                    // (the turn that brings -z onto the direction: half way between them)
                    const float vx = dl.x, vy = dl.z, vz = -dl.y;
                    float hx = vx + 0.0f, hy = vy + 0.0f, hz = vz - 1.0f;
                    const float hl = std::sqrt(hx * hx + hy * hy + hz * hz);
                    hx /= hl; hy /= hl; hz /= hl;
                    // q = (cross(a, h), dot(a, h)) with a = (0, 0, -1)
                    hd.aim.qx = 0.0f * hz - (-1.0f) * hy; hd.aim.qy = (-1.0f) * hx - 0.0f * hz; hd.aim.qz = 0.0f; hd.aim.qw = -hz;
                    v.hand[1] = hd;
                    wv.setVrViewForTest(v); wv.frameForTest();
                    wv.vrPadForTest(1.0 / 60.0);
                    found = wv.vrHandStopForTest(1) >= 0;
                    v.hand[1].trigger = 1.0f;
                    wv.setVrViewForTest(v); wv.frameForTest();
                    wv.vrPadForTest(1.0 / 60.0);
                    v.hand[1].trigger = 0.0f;
                    v.hand[1].squeeze = 1.0f;
                    wv.setVrViewForTest(v); wv.frameForTest();
                    for (int i = 0; i < 5; ++i) wv.vrPadForTest(1.0 / 60.0);
                    held = wv.heldStopForTest() >= 0;
                    v.hand[1].squeeze = 0.0f;
                    wv.setVrViewForTest(v); wv.frameForTest();
                    wv.vrPadForTest(1.0 / 60.0);
                    gone = wv.heldStopForTest() < 0;
                }
                setReal(motion0, motionWas);         // (the grip made the stop hover: as it was for the tests after)
                proc->engine.playerAct(OrganEngine::Act::Home);
                run(20, {});
                say("vr hands: a pipe of stop " + juce::String(ps) + " pointed at " + juce::String(found ? "found" : "missed") +
                        ", the grip " + juce::String(held ? "took it" : "took nothing") + ", let go " + juce::String(gone ? "it flew" : "it stayed"),
                    ps >= 0 && found && held && gone);
                vrHandChecks(wv, setReal, run, located(0.0f));
            }
            // VR-Taumel: all calm = each eye's camera as the headset has it and nothing claimed; an effect bends the
            // eye's camera but not what the headset is told; late pictures come from the older view; calm stops all
            {
                wv.setVrViewForTest(xv::Located{});
                wv.frameForTest();
                wv.setPoseForTest(0, 0, 0);
                double clock = 1000.0;
                auto step = [&](const xv::Located& v, int n, double ms) {
                    for (int i = 0; i < n; ++i)
                    {
                        clock += ms;
                        wv.setSickClockForTest(clock);
                        wv.setVrViewForTest(v);
                        wv.frameForTest();
                    }
                };
                auto settle = [&](const xv::Located& v) { step(v, 12, 250.0); };   // (the eased controls arrive)
                auto camErr = [&](const xv::Located& v) {
                    const auto an = wv.vrAnchorForTest();
                    float err = 0.0f;
                    for (int e = 0; e < 2; ++e)
                    {
                        const auto c = wv.vrEyeCamForTest(e), w = xv::toSaal(v.eye[e].pose, an);
                        float th, tv;
                        xv::enclosing(v.eye[e].fov, th, tv);
                        auto len = [](V3 d) { return std::sqrt(dot(d, d)); };
                        err = juce::jmax(err, len(c.eye - w.eye), len(c.fwd - w.fwd), len(c.right - w.right));
                        err = juce::jmax(err, std::abs(wv.vrEyeTanForTest(e) - th));
                    }
                    return err;
                };
                auto toldTrue = [&](const xv::Located& v) {
                    const auto& f = wv.vrFrameForTest();
                    for (int e = 0; e < 2; ++e)
                        if (f.used[e].pose.qw != v.eye[e].pose.qw || f.used[e].pose.px != v.eye[e].pose.px) return false;
                    return true;
                };
                const auto v0 = located(0.0f), v1 = located(40.0f);
                settle(v0);
                const float calm0 = camErr(v0);
                const bool claim0 = wv.vrFrameForTest().claimNow;
                // the eyes swapped: the left eye's camera on the right
                setReal("vrsStereo", -1.0f);
                settle(v0);
                const auto head = xv::toSaal(v0.head, wv.vrAnchorForTest());
                const float swapped = dot(wv.vrEyeCamForTest(0).eye - wv.vrEyeCamForTest(1).eye, head.right);
                setReal("vrsStereo", 1.0f);
                // each eye bent its own way
                setReal("vrsWarp", 1.0f);
                settle(v0);
                const float warped = camErr(v0);
                const bool warpTold = toldTrue(v0);
                setReal("vrsWarp", 0.0f);
                settle(v0);
                // 0.4 s late: the head turned 40 degrees 55 ms ago - the eyes still look ahead, and say so as now
                setReal("vrsLatency", 1.0f);
                settle(v0);
                step(v1, 5, 11.0);
                const float lateYaw = xv::yawOf(wv.vrEyeCamForTest(0).fwd);
                const bool lateClaim = wv.vrFrameForTest().claimNow;
                settle(v1);
                const float caughtYaw = xv::yawOf(wv.vrEyeCamForTest(0).fwd);
                setReal("vrsLatency", 0.0f);
                // calm: the world rocking and the head turning three times as far - all off at once
                setReal("vrsSway", 1.0f);
                setReal("vrsGain", 3.0f);
                settle(v1);
                const float rocked = camErr(v1);
                wv.vrCalmForTest();
                step(v1, 1, 11.0);
                const float calmed = camErr(v1);
                const float allNow = proc->apvts.getRawParameterValue("vrsAll")->load();
                setReal("vrsSway", 0.0f);
                setReal("vrsGain", 1.0f);
                setReal("vrsAll", 1.0f);
                settle(v1);
                wv.setSickClockForTest(-1.0);
                say("vr vertigo: calm " + juce::String(calm0, 6) + (claim0 ? " (claimed)" : "") + ", swapped eyes " +
                        juce::String(swapped, 3) + " m, warped " + juce::String(warped, 3) + (warpTold ? " (headset told the truth)" : " (headset told wrong)") +
                        ", late: " + juce::String(lateYaw, 1) + " deg, then " + juce::String(caughtYaw, 1) + " deg" +
                        (lateClaim ? " (claimed as now)" : "") + ", rocked " + juce::String(rocked, 3) + " then calm " +
                        juce::String(calmed, 6) + " (gesamt " + juce::String(allNow, 2) + ")",
                    calm0 < 1.0e-5f && ! claim0 && swapped > 0.05f && warped > 1.0e-3f && warpTold && std::abs(lateYaw) < 1.0f &&
                        std::abs(std::abs(caughtYaw) - 40.0f) < 1.0f && lateClaim && rocked > 0.01f && calmed < 1.0e-5f && allNow == 0.0f);
            }
            wv.setVrViewForTest(xv::Located{});
            wv.frameForTest();
            wv.setPoseForTest(0, 0, 0);
        }
        // ---- a material for one wall: point at the right wall, M -> stone ... ; the reverb follows
        wv.setPoseForTest(0, 0, -90);
        run(4, {});
        shot("walk_mat_0.png");
        const int aim = wv.aimForTest();
        wv.cycleMaterialForTest();
        const int m1 = proc->getSurfaceMaterial(0, aim);
        for (int i = 0; i < 3; ++i)
            wv.cycleMaterialForTest(); // -> glass
        const int m2 = proc->getSurfaceMaterial(0, aim);
        say("material: the cross points at surface " + juce::String(aim) + " (right wall = 3), M: " +
                juce::String(m1) + ", then " + juce::String(m2) + " (" +
                juce::String(surfMaterial(m2).name) + ")",
            aim == kSurfWall0 + 1 && m1 == 0 && m2 == 3);
        proc->setSurfaceMaterial(0, kSurfFloor, 2);        // a wooden floor
        proc->setSurfaceMaterial(0, kSurfWall0 + 2, 5);    // a mirror in front
        run(6, {});
        wv.setPoseForTest(0, 0, -50);
        wv.setPitchForTest(-8);
        run(4, {});
        shot("walk_mat_1.png");
        {
            // the decay: all hard against one wall a curtain / all walls curtains
            RoomParams r = roomOf();
            auto rt = [&](std::array<int8_t, kMaxSurf> surf)
            {
                r.plan.surf = surf;
                return traceRoom(r, 0.3f, 1500).rtLow;
            };
            auto all = FloorPlan::noSurf();
            all.fill(0);
            auto one = all;
            one[kSurfWall0 + 1] = 4;
            auto walls = all;
            for (int i = 0; i < 4; ++i)
                walls[(size_t)(kSurfWall0 + i)] = 4;
            const float tAll = rt(all), tOne = rt(one), tWalls = rt(walls);
            r.plan.surf = one;
            const float eOne = eyringRt(r, false, 0.3f);
            say("material: T30 all stone " + juce::String(tAll, 2) + " s, one wall a curtain " +
                    juce::String(tOne, 2) + " s (Eyring " + juce::String(eOne, 2) +
                    " s), all walls curtains " + juce::String(tWalls, 2) + " s",
                tOne < 0.8f * tAll && tWalls < 0.7f * tOne && eOne < tAll);
        }
        {
            // a state round trip keeps the materials
            juce::MemoryBlock mb;
            proc->getStateInformation(mb);
            proc->setSurfaceMaterial(0, -1, -1);
            const bool cleared = proc->getSurfaceMaterial(0, kSurfFloor) == -1;
            proc->setStateInformation(mb.getData(), (int)mb.getSize());
            say("material: stored with the project",
                cleared && proc->getSurfaceMaterial(0, kSurfFloor) == 2 &&
                    proc->getSurfaceMaterial(0, kSurfWall0 + 1) == 3 &&
                    proc->getSurfaceMaterial(0, kSurfWall0 + 2) == 5);
            proc->setSurfaceMaterial(0, -1, -1);
        }
        // ---- the rooms that come with the plugin: each loads, the Saal takes its size, the
        // listener stands free (not inside a wall or column); in the stair tower one climbs
        {
            const auto &rooms = builtInRooms();
            const float absBefore = roomOf().absWalls, highBefore = roomOf().highDamp;
            for (int i = 0; i < (int)rooms.size(); ++i)
            {
                wv.loadBuiltInRoomForTest(i);
                run(20, {});
                auto m = proc->getWalkMesh();
                const RoomParams r = roomOf();
                const int n = m != nullptr ? (int)m->tris.size() : 0;
                // standing at home, a few steps forwards: it moves (nothing holds the listener)
                wv.setPoseForTest(0, 0, 0);
                for (int k = 0; k < 30; ++k)
                    wv.advanceForTest(1.0 / 60.0, true, false, false, false, false);
                const float moved = proc->walkPose[1].load();
                say(juce::String("built-in room ") + rooms[(size_t)i].name + ": " + juce::String(n) +
                        " triangles, " + juce::String(m ? m->size.x : 0.0f, 1) + " x " +
                        juce::String(m ? m->size.y : 0.0f, 1) + " x " + juce::String(m ? m->size.z : 0.0f, 1) +
                        " m, Saal " + juce::String(r.W(), 1) + " x " + juce::String(r.L(), 1) + " x " +
                        juce::String(r.H(), 1) + ", walked " + juce::String(moved, 2) + " m",
                    m != nullptr && n > 100 && n < 30000 && std::abs(r.W() - m->size.x) < 0.2f &&
                        std::abs(r.L() - juce::jmin(100.0f, m->size.y)) < 0.2f && moved > 0.3f);
                wv.setPoseForTest(0, 0, 0);
                run(4, {});
                shot(juce::String("walk_room_") + juce::String(i) + "_a.png");
                wv.setPoseForTest(0, 0, 180);
                run(4, {});
                shot(juce::String("walk_room_") + juce::String(i) + "_b.png");
                if (juce::String(rooms[(size_t)i].name) == "Treppenturm" && m != nullptr)
                {
                    // the foot of the first flight (inner corner 1.5 / 1.5 m, the wall 0.8 m):
                    // walking up it for six seconds
                    const auto home = listenerPos(r);
                    wv.setPoseForTest(0.8f + 0.75f - home.x, 0.8f + 1.0f - home.y, 0);
                    for (int k = 0; k < 360; ++k)
                        wv.advanceForTest(1.0 / 60.0, true, false, false, false, false);
                    const float up = wv.heightForTest();
                    shot("walk_room_stairs.png");
                    say("built-in room Treppenturm: up the first flight to " + juce::String(up, 2) +
                            " m (its top 4 m)",
                        up > 3.0f);
                }
                if (juce::String(rooms[(size_t)i].file) == "rysum_kathedrale.obj" && m != nullptr)
                {
                    // the cathedral: from the crossing (19.8 / 54 m) up the three steps into the choir (0.54 m);
                    // a look up into the vaults of the crossing and the choir
                    const auto home = listenerPos(r);
                    wv.setPoseForTest(19.8f - home.x, 54.0f - home.y, 0);
                    for (int k = 0; k < 240; ++k)
                        wv.advanceForTest(1.0 / 60.0, true, false, false, false, false);
                    const float up = wv.heightForTest();
                    say("built-in room Kathedrale: up the steps into the choir to " + juce::String(up, 2) + " m (0.54)",
                        up > 0.45f && up < 0.7f);
                    wv.setPoseForTest(19.8f - home.x, 50.0f - home.y, 0);
                    wv.setPitchForTest(38.0f);
                    run(4, {});
                    shot("walk_kathedrale_gewoelbe.png");
                    wv.setPoseForTest(30.0f - home.x, 40.0f - home.y, 150.0f);
                    wv.setPitchForTest(12.0f);
                    run(4, {});
                    shot("walk_kathedrale_seitenschiff.png");
                }
                if (juce::String(rooms[(size_t)i].file) == "rysum_philips_pavillon.obj" && m != nullptr)
                {
                    // the Philips Pavilion: the menu sets its lining (sprayed asbestos) on the Saal; from the
                    // listening place no pipe of the first stop is behind the shell (its sound in the engine:
                    // at the end of these checks, as it needs the background build of the reverb)
                    const auto ac = proc->getWalkAcoustics();
                    const auto home = listenerPos(r);
                    int behind = 0;
                    if (ac != nullptr)
                        for (int key = 0; key < kNumKeys; ++key)
                        {
                            const Pos q = proc->engine.displayPosition(0, key, proc->readParams());
                            const float ce = std::cos(juce::degreesToRadians(q.el));
                            const float az = juce::degreesToRadians(q.az);
                            const Vec3f L{home.x, home.y, 1.6f},
                                S{L.x - q.dist * ce * std::sin(az), L.y + q.dist * ce * std::cos(az),
                                  L.z + q.dist * std::sin(juce::degreesToRadians(q.el))};
                            behind += ac->blocked(L, S) ? 1 : 0;
                        }
                    const bool free = ac != nullptr && !ac->insideSolid({home.x, home.y, 1.6f});
                    say("built-in room Philips-Pavillon: walls absorb " + juce::String(r.absWalls, 2) + ", floor/roof " +
                            juce::String(r.absFloor, 2) + ", " + juce::String(behind) +
                            " pipes of the first stop behind the shell, listener free: " + juce::String((int)free),
                        std::abs(r.absWalls - 0.55f) < 0.01f && std::abs(r.absFloor - 0.17f) < 0.01f && behind == 0 && free);
                    wv.setPoseForTest(0, 0, 0);
                    wv.setPitchForTest(30);
                    run(4, {});
                    shot("walk_room_pavillon_up.png");
                    wv.setPitchForTest(0);
                }
            }
            // ---- pipes flying in the crypt bounce off its columns and walls: none goes into a solid
            // (a pipe that started inside one may still be in it: only new ones count)
            {
                wv.loadBuiltInRoomForTest(2);
                {
                    // (after the pavilion: its lining goes with it, the Saal's own absorption is back)
                    const RoomParams back = roomOf();
                    say("built-in rooms: after the Philips-Pavillon the crypt has the Saal's own walls again (" +
                            juce::String(back.absWalls, 3) + ", before " + juce::String(absBefore, 3) + ")",
                        std::abs(back.absWalls - absBefore) < 1.0e-3f && std::abs(back.highDamp - highBefore) < 1.0e-3f);
                }
                setReal(RysumProcessor::stopParamId(1), 1.0f);
                setReal(RysumProcessor::motionParamId(0), (float)Motion::Flight);
                setReal(RysumProcessor::motionParamId(1), (float)Motion::Fall);
                setReal(RysumProcessor::rateParamId(0), 0.5f);
                setReal(RysumProcessor::rateParamId(1), 0.6f);
                run(20, {48, 55, 60, 64, 67});
                const auto ac = proc->getWalkAcoustics();
                auto inside = [&](int s, int k)
                {
                    Vec3f q;
                    if (ac == nullptr || !proc->engine.bodyAt(s, k, q))
                        return false;
                    return ac->insideSolid(q);
                };
                std::array<std::array<bool, kNumKeys>, 2> was{};
                for (int s = 0; s < 2; ++s)
                    for (int k = 0; k < kNumKeys; ++k)
                        was[(size_t)s][(size_t)k] = inside(s, k);
                int went = 0, startedIn = 0;
                for (auto &st : was)
                    for (bool b : st)
                        startedIn += b ? 1 : 0;
                const uint32_t knocks0 = proc->engine.impactCount.load();
                for (int round = 0; round < 60; ++round)
                {
                    run(10, {});
                    for (int s = 0; s < 2; ++s)
                        for (int k = 0; k < kNumKeys; ++k)
                        {
                            const bool now = inside(s, k);
                            if (now && !was[(size_t)s][(size_t)k])
                                ++went;
                            was[(size_t)s][(size_t)k] = now;
                        }
                }
                say("model: pipes flying and falling in the crypt for 6.4 s - " + juce::String(went) +
                        " went into a column or wall (" + juce::String(startedIn) + " started inside one), " +
                        juce::String((int)(proc->engine.impactCount.load() - knocks0)) + " knocks",
                    went == 0);
                shot("walk_room_krypta_flug.png");
                // ---- light off: the room dark, lit by the sounding pipes
                auto meanOf = [&]
                {
                    auto img = wv.createComponentSnapshot(wv.getLocalBounds().reduced(0, 120), true, 1.0f);
                    double sum = 0;
                    int n = 0;
                    for (int y = 0; y < img.getHeight(); y += 4)
                        for (int x = 0; x < img.getWidth(); x += 4)
                        {
                            sum += img.getPixelAt(x, y).getBrightness();
                            ++n;
                        }
                    return sum / juce::jmax(1, n);
                };
                setReal(RysumProcessor::motionParamId(0), 0.0f);
                setReal(RysumProcessor::motionParamId(1), 0.0f);
                setReal(RysumProcessor::stopParamId(6), 1.0f); // (the Trompete too: its funnels)
                wv.setPoseForTest(0, 0, 0);
                run(20, {48, 55, 60, 64, 67});
                shot("walk_pipes_kinds.png");
                const double lightOn = meanOf();
                wv.setDarkForTest(true);
                run(20, {48, 55, 60, 64, 67});
                const double lit = meanOf();
                shot("walk_dark_lit.png");
                run(1, {});
                {
                    juce::MidiBuffer offs;
                    for (int n2 : {48, 55, 60, 64, 67})
                        offs.addEvent(juce::MidiMessage::noteOff(1, n2), 0);
                    juce::AudioBuffer<float> sb(16, 512);
                    proc->processBlock(sb, offs);
                }
                run(150, {});
                for (int f = 0; f < 40; ++f) // (the glow of a pipe fades frame by frame)
                    meanOf();
                const double unlit = meanOf();
                shot("walk_dark_silent.png");
                say("light off: the picture " + juce::String(lightOn, 3) + " with the light on, " +
                        juce::String(lit, 3) + " dark with a chord, " + juce::String(unlit, 3) +
                        " dark and silent",
                    lit < lightOn && unlit < lit * 0.85 && unlit < 0.058); // (0.051: the ink black itself)
                wv.setDarkForTest(false);
                {
                    // (close up: only the wooden Gedackt and the Trompete with its funnels, in the bare Saal)
                    proc->clearWalkModel();
                    auto *p0 = proc->apvts.getRawParameterValue(RysumProcessor::stopParamId(0));
                    const float was0 = p0 != nullptr ? p0->load() : 1.0f;
                    setReal(RysumProcessor::stopParamId(0), 0.0f);
                    setReal(RysumProcessor::roomParamId(0, "W"), 20.0f);
                    setReal(RysumProcessor::roomParamId(0, "L"), 30.0f);
                    setReal(RysumProcessor::roomParamId(0, "H"), 12.0f);
                    run(10, {});
                    wv.setPoseForTest(0.0f, -1.5f, 0.0f);
                    wv.setPitchForTest(8.0f);
                    run(4, {});
                    shot("walk_pipes_close.png");
                    {
                        // Ausrichtung: the pipes turn their mouths a quarter round (and back)
                        const auto before = wv.createComponentSnapshot(wv.getLocalBounds());
                        setReal("pipeFace1", 90.0f);
                        setReal("pipeFace6", 90.0f);
                        run(4, {});
                        shot("walk_pipes_turned.png");
                        const auto after = wv.createComponentSnapshot(wv.getLocalBounds());
                        int changed = 0, n = 0;
                        for (int y = 0; y < after.getHeight(); y += 2)
                            for (int x = 0; x < after.getWidth(); x += 2, ++n)
                                if (std::abs(after.getPixelAt(x, y).getBrightness() -
                                             before.getPixelAt(x, y).getBrightness()) > 0.05f)
                                    ++changed;
                        setReal("pipeFace1", 0.0f);
                        setReal("pipeFace6", 0.0f);
                        run(4, {});
                        say("Ausrichtung turns the pipes in the 3D Saal: " +
                                juce::String(100.0 * changed / juce::jmax(1, n), 1) + " % of the picture changes",
                            changed > n / 200);
                    }
                    setReal(RysumProcessor::stopParamId(1), 0.0f); run(4, {}); wv.setPoseForTest(-1.0f, 1.0f, 20.0f); wv.setPitchForTest(48.0f);
                    run(4, {});
                    shot("walk_pipes_close2.png");
                    setReal(RysumProcessor::stopParamId(0), was0);
                }
                setReal(RysumProcessor::stopParamId(1), 0.0f);
                setReal(RysumProcessor::stopParamId(6), 0.0f);
            }
            proc->clearWalkModel();
            setReal(RysumProcessor::roomParamId(0, "Lx"), 0.5f);
            setReal(RysumProcessor::roomParamId(0, "Ly"), 0.4f);
            run(10, {});
        }
        // ---- a model: the chapel. Its walls stop the walker, its altar carries, its pillars hide pipes
        {
            auto objFile = outDir.getChildFile("test_kapelle.obj");
            objFile.replaceWithText(makeTestObj());
            proc->walkZUp = true;
            wv.loadModelForTest(objFile);
            // the Saal as large as the model
            setReal(RysumProcessor::roomParamId(0, "W"), 12.8f);
            setReal(RysumProcessor::roomParamId(0, "L"), 24.8f);
            setReal(RysumProcessor::roomParamId(0, "H"), 9.2f);
            setReal(RysumProcessor::roomParamId(0, "Size"), 1.0f);
            run(20, {});
            const auto ac = proc->getWalkAcoustics();
            const RoomParams r = roomOf();
            const auto home = listenerPos(r);
            say("model: " + juce::String(ac != nullptr ? (int)ac->tris.size() : 0) +
                    " triangles for the rays, the engine uses it: " +
                    juce::String((int)proc->engine.meshActive.load()),
                ac != nullptr && ac->tris.size() > 100 && proc->engine.meshActive.load());
            if (ac != nullptr)
            {
                // a pillar stands at x 3.0 .. 3.6, y 4.4 .. 5.0 (the model is moved by its corner:
                // +0.4 m): walking into it from the left stops in front of it
                wv.setPoseForTest(1.5f - home.x, 4.7f - home.y, -90);
                for (int i = 0; i < 180; ++i)
                    wv.advanceForTest(1.0 / 60.0, true, false, false, false, false);
                const float xStop = home.x + proc->walkPose[0].load();
                say("model: walking into a pillar stops at x = " + juce::String(xStop, 2) +
                        " m (the pillar begins at 3.0)",
                    xStop > 2.2f && xStop < 3.0f);
                shot("walk_obj_pillar.png");
                // the same walk a metre to the side passes
                wv.setPoseForTest(1.5f - home.x, 6.5f - home.y, -90);
                for (int i = 0; i < 180; ++i)
                    wv.advanceForTest(1.0 / 60.0, true, false, false, false, false);
                say("model: beside the pillar the way is free (x = " +
                        juce::String(home.x + proc->walkPose[0].load(), 2) + " m)",
                    home.x + proc->walkPose[0].load() > 5.0f);
                // line of sight: behind the pillar a point is hidden, the way around bends
                Pos heard;
                float loss = 0, fc = 0;
                const Vec3f L{2.0f, 4.7f, 1.6f}, S{6.0f, 4.7f, 1.6f}, S2{6.0f, 7.5f, 1.6f};
                const bool hid = meshDetour(*ac, L, S, heard, loss, fc);
                const bool hid2 = meshDetour(*ac, L, S2, heard, loss, fc);
                Pos h1;
                float l1 = 0, f1 = 0;
                meshDetour(*ac, L, S, h1, l1, f1);
                say("model: a pipe behind the pillar is hidden (" + juce::String(l1, 1) +
                        " dB, lowpass " + juce::String(f1, 0) + " Hz, heard from " +
                        juce::String(h1.az, 0) + " deg), one beside it is in sight",
                    hid && !hid2 && l1 > 0.2f && l1 < 12.0f && f1 < 15000.0f);
                // the reverb: rays through the model against the bare shoebox
                const auto bare = traceRoom(r, 0.3f, 1500), inModel = traceMesh(*ac, r, 0.3f, 1500);
                say("model: T30 traced through the model " + juce::String(inModel.rtLow, 2) +
                        " s, the bare Saal " + juce::String(bare.rtLow, 2) + " s",
                    inModel.valid && inModel.rtLow > 0.3f * bare.rtLow &&
                        inModel.rtLow < 1.5f * bare.rtLow);
                // the engine: a chord, the listener behind a pillar -> some pipes around the corner
                wv.setPoseForTest(2.0f - home.x, 4.7f - home.y, -90);
                run(60, {48, 52, 55, 60, 64, 67, 72});
                say("model: the engine hears " + juce::String(proc->engine.hiddenNow.load()) +
                        " sounding pipes around the model's corners",
                    proc->engine.hiddenNow.load() >= 0);
                wv.setPoseForTest(0, -6, 0);
                wv.setPitchForTest(25);
                run(4, {});
                shot("walk_obj_up.png");
                wv.setPoseForTest(0, 0, 150);
                wv.setPitchForTest(-5);
                run(4, {});
                shot("walk_obj_door.png");
            }
            proc->clearWalkModel();
        }
        // ---- the choreography through the 3D view's key J: a plain stop dances it, and so does one whose pipes
        // hover in the Saal as bodies
        {
            setReal("choreoPattern", 3.0f); // Wirbel
            setReal("choreoTime", 1.0f);
            setReal("choreoAmt", 1.0f);
            const auto homeC = listenerPos(roomOf());
            auto angleOf = [&](int key)
            {
                Vec3f b;
                if (proc->engine.bodyAt(0, key, b))
                    return juce::radiansToDegrees(std::atan2(-(b.x - homeC.x), b.y - homeC.y));
                return proc->engine.displayPosition(0, key, proc->readParams()).az;
            };
            auto turned = [](float a, float b) { return std::abs(std::remainder(a - b, 360.0f)); };
            const float modeWas = proc->apvts.getRawParameterValue(RysumProcessor::motionParamId(0))->load();
            for (int pass = 0; pass < 2; ++pass)
            {
                if (pass == 1)
                {
                    setReal(RysumProcessor::motionParamId(0), (float)(int)Motion::Hover);
                    run(200, {});
                }
                const float a0 = angleOf(30);
                wv.keyPressed(juce::KeyPress('j'));
                run(40, {}); // (0.43 s of the 1 s figure)
                const float aMid = angleOf(30);
                const bool running = proc->engine.choreoRunning();
                run(150, {});
                const float aEnd = angleOf(30);
                say(juce::String(pass == 0 ? "choreography: J whirls a plain stop's pipe: "
                                           : "choreography: J whirls a hovering stop's pipe too: ") +
                        juce::String(a0, 0) + " -> " + juce::String(aMid, 0) + " -> " + juce::String(aEnd, 0) + " deg",
                    running && turned(aMid, a0) > 30.0f && turned(aEnd, a0) < (pass == 0 ? 1.0f : 8.0f));
            }
            {
                // the harmony pulls (the stop still hovers): a held octave draws its two pipes together, a held
                // minor second pushes its two apart
                setReal("consForce", 1.0f);
                auto apart = [&](int m1, int m2)
                {
                    Vec3f a, b;
                    if (!proc->engine.bodyAt(0, keyIndexForMidi(m1), a) || !proc->engine.bodyAt(0, keyIndexForMidi(m2), b))
                        return -1.0f;
                    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
                };
                auto holdFor = [&](int m1, int m2, float &before, float &after)
                {
                    before = apart(m1, m2);
                    run(300, {m1, m2});
                    after = apart(m1, m2);
                    juce::MidiBuffer off;
                    off.addEvent(juce::MidiMessage::noteOff(1, m1), 0);
                    off.addEvent(juce::MidiMessage::noteOff(1, m2), 0);
                    juce::AudioBuffer<float> ob(juce::jmax(2, proc->getTotalNumInputChannels(), proc->getTotalNumOutputChannels()),
                                                512);
                    ob.clear();
                    proc->processBlock(ob, off);
                    run(60, {});
                };
                float o0, o1, s0, s1;
                holdFor(48, 60, o0, o1);
                holdFor(55, 56, s0, s1);
                setReal("consForce", 0.0f);
                say("harmony attracts: a held octave's hovering pipes " + juce::String(o0, 2) + " -> " + juce::String(o1, 2) +
                        " m apart, a minor second's " + juce::String(s0, 2) + " -> " + juce::String(s1, 2) + " m",
                    o0 > 0.0f && o1 < o0 - 0.3f && s1 > s0 + 0.3f);
                wv.callHome();
                run(400, {});
            }
            setReal(RysumProcessor::motionParamId(0), modeWas);
            run(30, {});
        }
        // ---- the player and the pipes: a stop hovers in the Saal, the player pulls / pushes
        {
            setReal(RysumProcessor::motionParamId(0), (float)(int)Motion::Hover);
            setReal(RysumProcessor::depthParamId(0), 180.0f);
            setReal("lvPlayerForce", 1.0f);
            wv.setPoseForTest(0, 0, 0);
            run(30, {});
            const RoomParams r = roomOf();
            const auto home = listenerPos(r);
            auto meanDist = [&]
            {
                float sum = 0.0f;
                int n = 0;
                for (int k = 0; k < kNumKeys; ++k)
                {
                    Vec3f b;
                    if (!proc->engine.bodyAt(0, k, b))
                        continue;
                    sum += std::sqrt((b.x - home.x) * (b.x - home.x) + (b.y - home.y) * (b.y - home.y));
                    ++n;
                }
                return n > 0 ? sum / (float)n : -1.0f;
            };
            const float d0 = meanDist();
            run(200, {});
            const float dRest = meanDist();
            setReal("lvPlayerMode", 1.0f);
            run(300, {});
            const float dPull = meanDist();
            wv.setPoseForTest(0, 0, 0);
            shot("walk_player_pull.png");
            setReal("lvPlayerMode", 2.0f);
            run(300, {});
            const float dPush = meanDist();
            shot("walk_player_push.png");
            say("player: the hovering pipes rest at " + juce::String(d0, 2) + " m (" +
                    juce::String(dRest, 2) + " m after 2 s), pulled to " + juce::String(dPull, 2) +
                    " m, pushed away to " + juce::String(dPush, 2) + " m",
                d0 > 0.0f && std::abs(dRest - d0) < 0.2f && dPull < d0 - 1.0f && dPush > dPull + 2.0f);
            setReal("lvPlayerMode", 0.0f);

            // ---- the player's hands: shockwave, freeze, call home, carry and throw, knock, clap
            setReal(RysumProcessor::depthParamId(0), 60.0f);
            wv.setPoseForTest(0, 0, 0);
            wv.callHome();
            run(400, {});
            const float dA = meanDist();
            wv.shock();
            run(40, {});
            const float dB = meanDist();
            wv.setFreeze(true);
            run(4, {});
            const float dF0 = meanDist();
            run(60, {});
            const float dF1 = meanDist();
            wv.setFreeze(false);
            shot("walk_shock.png");
            wv.callHome();
            run(400, {});
            const float dC = meanDist();
            say("hands: at home " + juce::String(dA, 2) + " m, after a shockwave " + juce::String(dB, 2) +
                    " m, frozen " + juce::String(dF0, 3) + " -> " + juce::String(dF1, 3) +
                    " m, called home " + juce::String(dC, 2) + " m",
                dB > dA + 0.5f && std::abs(dF1 - dF0) < 0.005f && std::abs(dC - dA) < 0.1f);

            // look at the nearest pipe ahead, take it, turn a quarter and let go
            int kNear = -1;
            float best = 1.0e9f;
            for (int k = 0; k < kNumKeys; ++k)
            {
                Vec3f b;
                if (!proc->engine.bodyAt(0, k, b))
                    continue;
                const float d = std::sqrt((b.x - home.x) * (b.x - home.x) + (b.y - home.y) * (b.y - home.y));
                if (d > 1.5f && d < best)
                {
                    best = d;
                    kNear = k;
                }
            }
            Vec3f at;
            proc->engine.bodyAt(0, juce::jmax(0, kNear), at);
            const float yawTo = juce::radiansToDegrees(std::atan2(-(at.x - home.x), at.y - home.y));
            wv.setPoseForTest(0, 0, yawTo);
            wv.setPitchForTest(juce::radiansToDegrees(std::atan2(at.z - home.z, best)));
            run(2, {});
            shot("walk_aim.png");
            const int aS = wv.aimStopForTest(), aK = wv.aimKeyForTest();
            const uint32_t knocks0 = proc->engine.impactCount.load();
            const bool hit = wv.strikeAt(wv.getLocalBounds().getCentre().toFloat());
            run(4, {});
            const uint32_t knocks1 = proc->engine.impactCount.load();
            say("hands: the cross is on pipe " + juce::String(aS) + "/" + juce::String(aK) + " (" +
                    juce::String(best, 1) + " m away), a click knocks on it: " +
                    juce::String((int)(knocks1 - knocks0)) + " knock",
                aS == 0 && aK >= 0 && hit && knocks1 == knocks0 + 1);
            wv.setGrab(true);
            wv.setPitchForTest(0.0f);
            for (int i = 0; i < 120; ++i)
            {
                wv.setPoseForTest(0, 0, yawTo + juce::jmin(90.0f, (float)i * 1.5f));
                wv.updateActionsForTest();
                run(1, {});
            }
            Vec3f held;
            proc->engine.bodyAt(0, juce::jmax(0, aK), held);
            const float ya = juce::degreesToRadians(yawTo + 90.0f);
            const float hd = std::sqrt((held.x - home.x) * (held.x - home.x) + (held.y - home.y) * (held.y - home.y));
            const float along = (held.x - home.x) * -std::sin(ya) + (held.y - home.y) * std::cos(ya);
            shot("walk_carry.png");
            wv.setGrab(false);
            run(300, {});
            Vec3f thrown;
            proc->engine.bodyAt(0, juce::jmax(0, aK), thrown);
            run(200, {});
            Vec3f rest;
            proc->engine.bodyAt(0, juce::jmax(0, aK), rest);
            const float flew = std::sqrt((thrown.x - held.x) * (thrown.x - held.x) + (thrown.y - held.y) * (thrown.y - held.y));
            const float crept = std::sqrt((rest.x - thrown.x) * (rest.x - thrown.x) + (rest.y - thrown.y) * (rest.y - thrown.y));
            say("hands: carried " + juce::String(hd, 2) + " m ahead (" + juce::String(along, 2) +
                    " m along the view), thrown " + juce::String(flew, 2) + " m, then it stays (" +
                    juce::String(crept, 3) + " m in 2 s)",
                hd > 1.0f && hd < 3.2f && along > 0.9f * hd && flew > 1.0f && crept < 0.3f);

            // ---- arranging: choosing pipes, a formation, undo, a layout kept and brought back (also through the
            // project), the magnet, the sweep, the list of the keys
            {
                auto& en = proc->engine;
                auto snapshot = [&]
                {
                    std::array<Vec3f, kNumKeys> a{};
                    for (int k = 0; k < kNumKeys; ++k)
                        en.bodyAt(0, k, a[(size_t)k]);
                    return a;
                };
                auto apart = [&](const std::array<Vec3f, kNumKeys> &a, int keys)
                {
                    float sum = 0.0f;
                    int n = 0;
                    for (int k = 0; k < keys; ++k)
                    {
                        Vec3f b;
                        if (!en.bodyAt(0, k, b))
                            continue;
                        const auto &p = a[(size_t)k];
                        sum += std::sqrt((b.x - p.x) * (b.x - p.x) + (b.y - p.y) * (b.y - p.y));
                        ++n;
                    }
                    return n > 0 ? sum / (float)n : 99.0f;
                };
                auto targets = [&]
                {
                    std::array<Vec3f, kNumKeys> a{};
                    for (int k = 0; k < kNumKeys; ++k)
                        a[(size_t)k] = {en.goX[0][(size_t)k].load(), en.goY[0][(size_t)k].load(), en.goZ[0][(size_t)k].load()};
                    return a;
                };
                wv.setPoseForTest(0, 0, 0);
                wv.setPitchForTest(0.0f);
                run(20, {});
                const auto before = snapshot();
                for (int k = 0; k < 12; ++k)
                    wv.selectPipe(0, k, false);
                const int chosen = wv.selectedCount();
                const bool row = wv.formation(1);
                run(400, {});
                const float offRow = apart(targets(), 12);
                Vec3f lo, hi;
                en.bodyAt(0, 0, lo);
                en.bodyAt(0, 11, hi);
                shot("walk_row.png");
                say("arranging: " + juce::String(chosen) + " pipes chosen, a row: they stand " + juce::String(offRow, 2) +
                        " m from their places in it, low on the left (" + juce::String(lo.x, 1) + " < " + juce::String(hi.x, 1) + " m)",
                    chosen == 12 && row && offRow < 0.25f && lo.x < hi.x);

                // knocked over the row like strings: Alt+drag across the view
                const uint32_t i0 = en.impactCount.load();
                const auto mid = wv.getLocalBounds().getCentre().toFloat();
                int swept = 0;
                for (float x = 60.0f; x < (float)wv.getWidth() - 60.0f; x += 40.0f)
                    swept += wv.sweepTo({x, mid.y + 10.0f}, {x + 40.0f, mid.y + 10.0f}, 1.0f);
                run(10, {});
                const uint32_t i1 = en.impactCount.load();
                say("arranging: a sweep over the row knocks " + juce::String(swept) + " pipes (the row and those behind it), each once (" +
                        juce::String((int)(i1 - i0)) + " knocks)",
                    swept >= 6 && (int)(i1 - i0) == swept);
                run(150, {});

                const int depth = wv.undoDepth();
                wv.undo();
                run(400, {});
                const float offUndo = apart(before, kNumKeys);
                say("arranging: undo brings them back (" + juce::String(offUndo, 2) + " m from where they stood)",
                    depth >= 1 && offUndo < 0.25f && wv.undoDepth() == depth - 1);

                wv.clearSelection();
                const bool kept = wv.storeLayout(0);
                wv.formation(2);
                run(400, {});
                const float offCircle = apart(before, kNumKeys);
                wv.recallLayout(0);
                run(400, {});
                const float offBack = apart(before, kNumKeys);
                // (kept with the project)
                const auto keptHas = proc->walkLayouts[0].has[0];
                const auto keptAt = proc->walkLayouts[0].at[0][3];
                juce::MemoryBlock ls;
                proc->getStateInformation(ls);
                proc->walkLayouts[0] = {};
                proc->setStateInformation(ls.getData(), (int)ls.getSize());
                const auto &back = proc->walkLayouts[0];
                const bool inProject = back.has[0] == keptHas && keptHas != 0 &&
                                       std::abs(back.at[0][3].x - keptAt.x) < 0.01f && std::abs(back.at[0][3].z - keptAt.z) < 0.01f;
                say("arranging: F1 keeps the layout, a circle takes them " + juce::String(offCircle, 1) + " m away, F1 brings them back (" +
                        juce::String(offBack, 2) + " m), the layout is in the project: " + (inProject ? "yes" : "no"),
                    kept && offCircle > 0.5f && offBack < 0.25f && inProject);

                // the magnet: three metres ahead; everything comes closer
                wv.setPoseForTest(0, 0, 0);
                wv.setPitchForTest(0.0f);
                run(2, {});
                auto toMagnet = [&]
                {
                    float sum = 0.0f;
                    int n = 0;
                    for (int k = 0; k < kNumKeys; ++k)
                    {
                        Vec3f b;
                        if (!en.bodyAt(0, k, b))
                            continue;
                        const float dx = b.x - en.magnetX.load(), dy = b.y - en.magnetY.load(), dz = b.z - en.magnetZ.load();
                        sum += std::sqrt(dx * dx + dy * dy + dz * dz);
                        ++n;
                    }
                    return n > 0 ? sum / (float)n : 99.0f;
                };
                wv.setMagnet(1);
                wv.updateActionsForTest();
                const float m0 = toMagnet();
                for (int i = 0; i < 300; ++i)
                {
                    wv.updateActionsForTest();
                    run(1, {});
                }
                const float m1 = toMagnet();
                shot("walk_magnet.png");
                wv.setMagnet(0);
                say("arranging: the magnet draws the pipes from " + juce::String(m0, 2) + " m to " + juce::String(m1, 2) + " m around its point",
                    m1 < m0 - 1.0f && m1 < 2.0f);
                wv.undo();
                run(400, {});

                // ---- more hands: a pinned pipe stays, pause, slow motion, a pipe held sounding, the whirlwind
                {
                    wv.setPoseForTest(0, 0, 0);
                    run(10, {});
                    const auto a = snapshot();
                    wv.togglePin(0, 5);
                    en.playerAct(OrganEngine::Act::Shock, -1, -1, {}, 1.5f);
                    run(60, {});
                    Vec3f p5;
                    en.bodyAt(0, 5, p5);
                    const float pinMoved = std::sqrt((p5.x - a[5].x) * (p5.x - a[5].x) + (p5.y - a[5].y) * (p5.y - a[5].y));
                    const float othersMoved = apart(a, kNumKeys);
                    wv.togglePin(0, 5);
                    say("more hands: a pinned pipe stays (" + juce::String(pinMoved, 3) + " m) while a shockwave drives the others " +
                            juce::String(othersMoved, 2) + " m",
                        pinMoved < 0.01f && othersMoved > 0.3f);
                    wv.undo();
                    run(400, {});

                    // pause: a shockwave waits until it is over
                    const auto b = snapshot();
                    wv.setPause(true);
                    en.playerAct(OrganEngine::Act::Shock, -1, -1, {}, 1.5f);
                    run(60, {});
                    const float duringPause = apart(b, kNumKeys);
                    wv.setPause(false);
                    run(60, {});
                    const float afterPause = apart(b, kNumKeys);
                    say("more hands: paused, a shockwave moves nothing (" + juce::String(duringPause, 3) + " m), then they fly (" +
                            juce::String(afterPause, 2) + " m)",
                        duringPause < 0.005f && afterPause > 0.3f);
                    en.playerAct(OrganEngine::Act::Home);
                    run(400, {});

                    // slow motion: the same shockwave goes a quarter as far in the same time
                    auto flight = [&](bool slowly)
                    {
                        const auto c0 = snapshot();
                        wv.setSlow(slowly);
                        en.playerAct(OrganEngine::Act::Shock, -1, -1, {}, 1.5f);
                        run(20, {});
                        const float d = apart(c0, kNumKeys);
                        wv.setSlow(false);
                        en.playerAct(OrganEngine::Act::Home);
                        run(500, {});
                        return d;
                    };
                    const float normal = flight(false), slowly = flight(true);
                    say("more hands: in slow motion a shockwave takes them " + juce::String(slowly, 2) + " m in the time it otherwise takes them " +
                            juce::String(normal, 2) + " m",
                        slowly < 0.45f * normal && slowly > 0.0f);

                    // a pipe held sounding: a voice while held, none after
                    run(300, {});
                    const int v0 = en.activeVoices.load();
                    wv.bowStart(0, 20);
                    run(20, {});
                    const int v1 = en.activeVoices.load();
                    wv.bowStop();
                    run(500, {});
                    const int v2 = en.activeVoices.load();
                    say("more hands: a pipe held sounding: " + juce::String(v0) + " -> " + juce::String(v1) + " voices, let go: " + juce::String(v2),
                        v1 > v0 && v2 <= v0);

                    // the whirlwind: the pipes near it go round
                    shot("walk_whirl_before.png");
                    const auto w0 = snapshot();
                    wv.whirl();
                    run(150, {});
                    const float whirled = apart(w0, kNumKeys);
                    shot("walk_whirl.png");
                    say("more hands: a whirlwind takes the pipes round, " + juce::String(whirled, 2) + " m on average",
                        whirled > 0.5f);
                    run(400, {});
                    wv.undo();
                    run(400, {});
                }

                // ---- the room: larger, lanterns (kept with the project), the ears left behind
                {
                    auto *sizeP = proc->apvts.getParameter(RysumProcessor::roomParamId(0, "Size"));
                    const float s0 = sizeP->convertFrom0to1(sizeP->getValue());
                    const bool grown = wv.scaleRoom(1.5f);
                    const float s1 = sizeP->convertFrom0to1(sizeP->getValue());
                    wv.scaleRoom(1.0f / 1.5f);
                    const float s2 = sizeP->convertFrom0to1(sizeP->getValue());
                    say("room: Ctrl+wheel makes the Saal larger (" + juce::String(s0, 2) + " -> " + juce::String(s1, 2) + ") and back (" +
                            juce::String(s2, 2) + ")",
                        grown && std::abs(s1 - 1.5f * s0) < 0.01f && std::abs(s2 - s0) < 0.01f);

                    // (in the dark, with nothing sounding: what a lantern on the floor ahead lights)
                    auto brightness = [&]
                    {
                        auto img = wv.createComponentSnapshot(wv.getLocalBounds().reduced(0, 120), true, 1.0f);
                        double sum = 0;
                        int n = 0;
                        for (int y = 0; y < img.getHeight(); y += 4)
                            for (int x = 0; x < img.getWidth(); x += 4)
                            {
                                sum += img.getPixelAt(x, y).getBrightness();
                                ++n;
                            }
                        return sum / juce::jmax(1, n);
                    };
                    run(800, {});
                    wv.setPoseForTest(0, 0, 0);
                    wv.setPitchForTest(-30.0f);
                    wv.setDarkForTest(true);
                    run(4, {});
                    shot("walk_dark_nolantern.png");
                    const double darkB = brightness();
                    wv.placeLantern();
                    run(4, {});
                    shot("walk_lantern.png");
                    const double lanternB = brightness();
                    wv.setPoseForTest(0, 0, 40);
                    wv.setPitchForTest(-30.0f);
                    run(2, {});
                    shot("walk_aim_lantern.png");
                    wv.placeLantern();
                    wv.setPoseForTest(0, 0, 0);
                    run(4, {});
                    shot("walk_lanterns.png");
                    say("room: in the dark a lantern on the floor lights the room (" + juce::String(darkB, 3) + " -> " +
                            juce::String(lanternB, 3) + ")",
                        lanternB > darkB * 1.15);
                    const auto lanterns = proc->walkLanterns;
                    juce::MemoryBlock lsb;
                    proc->getStateInformation(lsb);
                    proc->walkLanterns.clear();
                    proc->setStateInformation(lsb.getData(), (int)lsb.getSize());
                    const bool keptL = proc->walkLanterns.size() == 2 && lanterns.size() == 2 &&
                                       std::abs(proc->walkLanterns[1].x - lanterns[1].x) < 0.01f;
                    wv.removeLantern();
                    const size_t afterRemove = proc->walkLanterns.size();
                    wv.clearLanterns();
                    wv.setDarkForTest(false);
                    say("room: two lanterns, kept with the project: " + juce::String(keptL ? "yes" : "no") + ", Shift+K takes one away (" +
                            juce::String((int)afterRemove) + " left), Ctrl+K all (" + juce::String((int)proc->walkLanterns.size()) + ")",
                        keptL && afterRemove == 1 && proc->walkLanterns.empty());

                    wv.setPoseForTest(0, 0, 0);
                    wv.leaveEars(true);
                    wv.setPoseForTest(3.0f, 2.0f, 90.0f);
                    const float earX = en.viewX.load(), earYaw = en.viewYaw.load();
                    shot("walk_ears.png");
                    wv.leaveEars(false);
                    const float backX = en.viewX.load();
                    say("room: the ears stay behind (heard from x " + juce::String(earX, 1) + ", yaw " + juce::String(earYaw, 0) +
                            " while you stand at 3.0), H brings them back (x " + juce::String(backX, 1) + ")",
                        std::abs(earX) < 0.01f && std::abs(earYaw) < 0.01f && std::abs(backX - 3.0f) < 0.01f);
                    wv.setPoseForTest(0, 0, 0);
                }

                wv.setHelpForTest(true);
                shot("walk_keys.png");
                wv.setHelpForTest(false);
            }

            // ---- the audience: a "phone" (this computer, 127.0.0.1) opens the page, gets a pipe,
            // knocks it, sends a shockwave, blows wind; a connection that never sends holds nothing up
            {
                const bool on = wv.setAudienceForTest(true);
                auto *au = proc->getAudience();
                const int port = au != nullptr ? au->serverForTest().portNumber() : 0;
                auto http = [&](const juce::String &req, double *ms = nullptr) -> juce::String
                {
                    const double t0 = juce::Time::getMillisecondCounterHiRes();
                    juce::StreamingSocket s;
                    if (port <= 0 || !s.connect("127.0.0.1", port, 1000))
                        return {};
                    const auto raw = req + " HTTP/1.1\r\nHost: test\r\nContent-Length: 0\r\n\r\n";
                    s.write(raw.toRawUTF8(), (int)std::strlen(raw.toRawUTF8()));
                    juce::MemoryBlock got;
                    while (juce::Time::getMillisecondCounterHiRes() - t0 < 3000.0)
                    {
                        if (s.waitUntilReady(true, 100) != 1)
                            continue;
                        char buf[4096];
                        const int n = s.read(buf, (int)sizeof(buf), false);
                        if (n <= 0)
                            break;
                        got.append(buf, (size_t)n);
                    }
                    if (ms != nullptr)
                        *ms = juce::Time::getMillisecondCounterHiRes() - t0;
                    return juce::String::fromUTF8((const char *)got.getData(), (int)got.getSize());
                };
                const auto page = http("GET /");
                http("POST /hi?p=testphone1");
                au->tickForTest();
                const auto hello = http("POST /hi?p=testphone1");
                const bool gotPipe = hello.contains("\"c\":\"#") && au->phoneCount() == 1 && au->hands()[0].stop == 0;
                say("audience: the page is served (" + juce::String(page.length()) + " bytes), the phone gets a pipe: " +
                        hello.fromFirstOccurrenceOf("\r\n\r\n", false, false),
                    on && page.startsWith("HTTP/1.1 200") && page.contains("Druckwelle") && gotPipe);
                {
                    // the page in the plugin's hand: its fonts and the stops' photographs, from the plugin's data
                    const auto font = http("GET /f/roman.ttf"), knob = http("GET /i/k1.jpg"), none = http("GET /i/k9.jpg");
                    say("audience: the page gets the plugin's font and the stop's photograph, and nothing else",
                        font.startsWith("HTTP/1.1 200") && font.contains("font/ttf") && knob.startsWith("HTTP/1.1 200") &&
                            knob.contains("image/jpeg") && none.startsWith("HTTP/1.1 404") && hello.contains("\"s\":0"));
                }

                const uint32_t k0 = proc->engine.impactCount.load();
                http("POST /act?p=testphone1&a=k&s=1");
                au->tickForTest();
                run(4, {});
                const uint32_t k1 = proc->engine.impactCount.load();
                http("POST /act?p=testphone1&a=k&s=1"); // (at once again: too fast, dropped)
                au->tickForTest();
                run(4, {});
                const uint32_t k2 = proc->engine.impactCount.load();
                say("audience: a tap knocks the phone's pipe (" + juce::String((int)(k1 - k0)) +
                        " knock), a second tap within 90 ms does not (" + juce::String((int)(k2 - k1)) + ")",
                    k1 == k0 + 1 && k2 == k1);

                // ---- holding the picture plays the phone's pipe like a key; letting go (or a phone gone quiet) ends it
                // (the phone gets any pipe: b rings for 1.86 s after its key, the longest of the stop - 250 blocks are 2.7 s)
                const int myKey = au->hands()[0].key, otherKey = (myKey + 17) % kNumKeys;
                {
                    auto sounds = [&] { return ((proc->engine.soundingMask[0].load() >> myKey) & 1u) != 0u; };
                    run(100, {});
                    const bool before = sounds();
                    http("POST /act?p=testphone1&a=n");
                    au->tickForTest();
                    run(10, {});
                    const bool held = sounds() && au->holdingCount() == 1;
                    http("POST /act?p=testphone1&a=n"); // (the page says it again while held: nothing new starts)
                    au->tickForTest();
                    run(10, {});
                    const bool still = sounds();
                    http("POST /act?p=testphone1&a=o");
                    au->tickForTest();
                    run(250, {});
                    const bool gone = !sounds() && au->holdingCount() == 0;
                    say("audience: holding the picture plays the phone's pipe (" + juce::String(before ? "sounding before: chance gave it a pipe of the chord held here" : "silent") +
                            " -> " + (held ? "sounds" : "silent") + ", " + (still ? "held on" : "cut") + "), letting go ends it (" +
                            (gone ? "silent" : "still sounding") + ")",
                        held && still && gone);
                    http("POST /act?p=testphone1&a=n");
                    au->tickForTest();
                    run(10, {});
                    const bool held2 = sounds();
                    juce::Thread::sleep((int)AudienceHands::kHoldTimeoutMs + 150); // (the phone goes quiet)
                    au->tickForTest();
                    run(250, {});
                    say("audience: a phone that goes quiet while holding lets its pipe go after " +
                            juce::String(AudienceHands::kHoldTimeoutMs / 1000.0, 1) + " s",
                        held2 && !sounds() && au->holdingCount() == 0);
                }

                auto distOf = [&](int k)
                {
                    Vec3f b;
                    if (!proc->engine.bodyAt(0, k, b))
                        return -1.0f;
                    return std::sqrt((b.x - home.x) * (b.x - home.x) + (b.y - home.y) * (b.y - home.y));
                };
                wv.callHome();
                run(400, {});
                const float s0 = distOf(myKey), o0 = distOf(otherKey);
                http("POST /act?p=testphone1&a=s&s=1.2");
                au->tickForTest();
                run(60, {});
                const float s1 = distOf(myKey), o1 = distOf(otherKey);
                say("audience: a swipe sends the phone's own pipe off: " + juce::String(s0, 2) + " -> " + juce::String(s1, 2) +
                        " m away, another pipe stays (" + juce::String(o0, 2) + " -> " + juce::String(o1, 2) + ")",
                    s1 > s0 + 0.5f && std::abs(o1 - o0) < 0.15f);

                wv.callHome();
                run(400, {});
                auto alongRight = [&](int k)
                {
                    const float ya = juce::degreesToRadians(proc->walkPose[2].load());
                    Vec3f b;
                    if (!proc->engine.bodyAt(0, k, b))
                        return 0.0f;
                    return (b.x - home.x) * std::cos(ya) + (b.y - home.y) * std::sin(ya);
                };
                const float w0 = alongRight(myKey), wo0 = alongRight(otherKey);
                for (int i = 0; i < 10; ++i)
                {
                    http("POST /act?p=testphone1&a=w&x=1&y=0");
                    au->tickForTest();
                    run(8, {});
                }
                const float w1 = alongRight(myKey), wo1 = alongRight(otherKey);
                say("audience: dragging to the right blows the phone's own pipe to the right of the view: " + juce::String(w0, 2) +
                        " -> " + juce::String(w1, 2) + " m, another pipe stays (" + juce::String(wo0, 2) + " -> " + juce::String(wo1, 2) + ")",
                    w1 > w0 + 0.3f && std::abs(wo1 - wo0) < 0.15f);

                juce::StreamingSocket idle;
                idle.connect("127.0.0.1", port, 1000); // (opened, never sends)
                double ms = 0.0;
                const auto r = http("POST /hi?p=testphone2", &ms);
                AudienceServer second;
                const bool secondOk = second.start(port, true);
                say("audience: an idle connection holds nothing up (" + juce::String(ms, 0) + " ms), a second instance opens port " +
                        juce::String(second.portNumber()) + " instead of " + juce::String(port),
                    r.startsWith("HTTP/1.1 200") && ms < 500.0 && secondOk && second.portNumber() != port);
                second.stop();
                idle.close();

                // the QR code as a picture, for a decoder outside the test
                // (and codes of other lengths: versions 3 to 6, several blocks)
                const char *texts[]{"http://192.168.178.123:8796/",
                                    "http://192.168.178.123:8796/abcdefghijklmnopqrstuvwxyz0123",
                                    "http://192.168.178.123:8796/abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz012345"};
                for (int t = 0; t <= 3; ++t)
                {
                    const QrCode extra = t > 0 ? QrCode::encode(texts[t - 1]) : QrCode{};
                    const auto &q = t > 0 ? extra : au->qr();
                    juce::Image img(juce::Image::RGB, (q.size + 8) * 8, (q.size + 8) * 8, true);
                    {
                        // (the drawing reaches the image when the Graphics goes)
                        juce::Graphics g(img);
                        g.fillAll(juce::Colours::white);
                        g.setColour(juce::Colours::black);
                        for (int y = 0; y < q.size; ++y)
                            for (int x = 0; x < q.size; ++x)
                                if (q.at(x, y))
                                    g.fillRect((x + 4) * 8, (y + 4) * 8, 8, 8);
                    }
                    juce::PNGImageFormat png;
                    auto f = outDir.getChildFile("audience_qr" + juce::String(t) + ".png");
                    f.deleteFile();
                    juce::FileOutputStream os(f);
                    png.writeImageToStream(img, os);
                    std::cout << "audience: QR for " << (t > 0 ? juce::String(texts[t - 1]) : au->url()) << " (" << q.size
                              << " modules) in " << f.getFullPathName() << std::endl;
                }
                // (look at the phone's pipe, which has just knocked: its ring in the phone's colour)
                if (!au->hands().empty() && au->hands()[0].stop >= 0)
                {
                    Vec3f pp;
                    proc->engine.bodyAt(au->hands()[0].stop, au->hands()[0].key, pp);
                    wv.setPoseForTest(0, 0, juce::radiansToDegrees(std::atan2(-(pp.x - home.x), pp.y - home.y)));
                    wv.setPitchForTest(0.0f);
                    http("POST /act?p=testphone1&a=k&s=1");
                    au->tickForTest();
                    run(2, {});
                }
                shot("walk_audience.png");
                if (const char *serve = std::getenv("RYSUM_AUDIENCE_SERVE"))
                {
                    // (by hand: a browser on this computer plays the phone for so many seconds)
                    const uint32_t k0 = proc->engine.impactCount.load();
                    const int taps0 = au->serverForTest().knocksServed();
                    const double until = juce::Time::getMillisecondCounterHiRes() + 1000.0 * std::atof(serve);
                    std::cout << "audience: serving " << au->url() << " for " << serve << " s" << std::endl;
                    while (juce::Time::getMillisecondCounterHiRes() < until)
                    {
                        au->tickForTest();
                        run(2, {});
                        juce::Thread::sleep(15);
                    }
                    std::cout << "audience: phones " << au->phoneCount() << ", taps received "
                              << au->serverForTest().knocksServed() - taps0 << ", knocks "
                              << (int)(proc->engine.impactCount.load() - k0) << std::endl;
                    shot("walk_audience_live.png");
                }
                wv.setAudienceForTest(false);
                juce::StreamingSocket after;
                say("audience: switched off, the port is closed",
                    proc->getAudience() == nullptr && !after.connect("127.0.0.1", port, 500));
            }

            // a clap is heard (the late reverb is built in the background by the plugin, not in this test)
            {
                juce::AudioBuffer<float> buf(
                    juce::jmax(2, proc->getTotalNumInputChannels(), proc->getTotalNumOutputChannels()), 512);
                auto level = [&](int blocks)
                {
                    double sum = 0.0;
                    for (int b = 0; b < blocks; ++b)
                    {
                        juce::MidiBuffer mb;
                        mb.addEvent(juce::MidiMessage::allNotesOff(1), 0);
                        for (int n : {48, 55, 60, 64, 67})
                            mb.addEvent(juce::MidiMessage::noteOff(1, n), 0);
                        buf.clear();
                        proc->processBlock(buf, mb);
                        sum += (double)buf.getRMSLevel(0, 0, 512) * (double)buf.getRMSLevel(0, 0, 512);
                    }
                    return 10.0 * std::log10(sum / blocks + 1.0e-12);
                };
                wv.callHome();
                level(900); // (the notes of the pictures let go, their reverb gone)
                const double quiet = level(20);
                wv.clap();
                const double loud = level(10);
                level(30);
                const double after = level(20);
                say("hands: a clap " + juce::String(loud, 1) + " dB, over after half a second (" +
                        juce::String(after, 1) + " dB; silence before " + juce::String(quiet, 1) + " dB)",
                    loud > quiet + 20.0 && loud > -50.0 && after < loud - 40.0);
            }
            setReal(RysumProcessor::motionParamId(0), 0.0f);
            // "Alles zuruecksetzen" (patch menu): a loaded church, lanterns, a pose and changed parameters are
            // gone; a new instance's state
            {
                wv.loadBuiltInRoomForTest(1);
                proc->walkLanterns.push_back({3.0f, 4.0f, 2.0f});
                proc->walkPose[0] = 2.5f;
                setReal("lvSelfPlay", 0.7f);
                setReal(RysumProcessor::stopParamId(3), 1.0f);
                const bool had = proc->getWalkMesh() != nullptr;
                wv.resetView();
                proc->resetEverything();
                auto atDefault = [&](const juce::String &id)
                {
                    auto *q = proc->apvts.getParameter(id);
                    return q != nullptr && std::abs(q->getValue() - q->getDefaultValue()) < 1.0e-4f;
                };
                const bool ok = had && proc->getWalkMesh() == nullptr && proc->walkModelFile == juce::File() &&
                                proc->walkLanterns.empty() && proc->walkPose[0].load() == 0.0f &&
                                atDefault("lvSelfPlay") && atDefault(RysumProcessor::stopParamId(3)) &&
                                proc->getPatchName().isEmpty();
                say(juce::String("reset everything: the model, lanterns, pose and parameters as in a new instance (model was ") +
                        (had ? "loaded" : "NOT loaded") + ")",
                    ok);
            }
            // AmbiX out: turning the head in the 3D view turns the scene sent out. A held chord, its
            // direction from the first-order intensity (ACN: W, Y = left, Z, X = front); the head
            // turned 90 degrees to the left moves it 90 degrees to the right
            {
                setReal("output", 1.0f);
                setReal("simOn", 0.0f);
                setReal(RysumProcessor::stopParamId(0), 1.0f);
                setReal(RysumProcessor::motionParamId(0), 0.0f);
                juce::AudioBuffer<float> ab(36, 512);
                double lastEl = 0.0;
                auto direction = [&](float yaw, double &level, float pitch = 0.0f)
                {
                    proc->engine.viewWalkOn = true;
                    proc->engine.viewYaw = yaw;
                    proc->engine.viewPitch = pitch;
                    double wx = 0.0, wy = 0.0, wz = 0.0, ww = 0.0;
                    for (int b = 0; b < 60; ++b)
                    {
                        juce::MidiBuffer mb;
                        if (b == 0)
                            for (int m : {60, 64, 67})
                                mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
                        ab.clear();
                        proc->processBlock(ab, mb);
                        if (b < 20)
                            continue;
                        const float *w = ab.getReadPointer(0), *y = ab.getReadPointer(1), *z = ab.getReadPointer(2),
                                    *x = ab.getReadPointer(3);
                        for (int i = 0; i < ab.getNumSamples(); ++i)
                        {
                            wx += (double)w[i] * x[i];
                            wy += (double)w[i] * y[i];
                            wz += (double)w[i] * z[i];
                            ww += (double)w[i] * w[i];
                        }
                    }
                    for (int b = 0; b < 60; ++b)
                    {
                        juce::MidiBuffer mb;
                        if (b == 0)
                            mb.addEvent(juce::MidiMessage::allNotesOff(1), 0);
                        ab.clear();
                        proc->processBlock(ab, mb);
                    }
                    level = ww;
                    lastEl = juce::radiansToDegrees(std::atan2(wz, std::sqrt(wx * wx + wy * wy)));
                    return juce::radiansToDegrees(std::atan2(wy, wx));
                };
                double l0 = 0.0, l1 = 0.0, l2 = 0.0;
                const double a0 = direction(0.0f, l0);
                const double e0 = lastEl;
                const double a1 = direction(90.0f, l1);
                const double a2 = direction(0.0f, l2, 30.0f);
                const double e2 = lastEl;
                proc->engine.viewYaw = 0.0f;
                proc->engine.viewPitch = 0.0f;
                say("AmbiX out: looking up 30 deg lowers the scene from " + juce::String(e0, 1) + " to " + juce::String(e2, 1) +
                        " deg (expected about -30), its direction stays at " + juce::String(a2, 1) + " deg",
                    l2 > 1.0e-6 && std::abs((e2 - e0) + 30.0) < 8.0 && std::abs(rysum::wrapAz((float)(a2 - a0))) < 10.0f);
                const double turned = rysum::wrapAz((float)(a1 - a0));
                say("AmbiX out: the scene at " + juce::String(a0, 1) + " deg, with the head turned 90 deg left at " +
                        juce::String(a1, 1) + " deg (turned " + juce::String(turned, 1) + ", expected -90)",
                    l0 > 1.0e-6 && l1 > 1.0e-6 && std::abs(turned + 90.0) < 5.0);
                // the menu's AmbiX 6 and 7 (at its end) are those orders - not binaural or the loudspeakers,
                // whose positions their orders share - and the others keep their meaning
                {
                    auto orderFor = [&](int choice)
                    {
                        setReal("output", (float)choice);
                        return proc->readParams().outputMode;
                    };
                    const int o6 = orderFor(RysumProcessor::outputOfAmbixOrder(6));
                    const int o7 = orderFor(RysumProcessor::outputOfAmbixOrder(7));
                    const int o5 = orderFor(5);
                    const int oBin = orderFor(RysumProcessor::kBinauralOutput);
                    const int oSpk = orderFor(RysumProcessor::kSpeakerOutput);
                    const auto *ch = dynamic_cast<juce::AudioParameterChoice *>(proc->apvts.getParameter("output"));
                    say("AmbiX out: the menu's AmbiX 6 and 7 render orders " + juce::String(o6) + " and " + juce::String(o7) +
                            ", AmbiX 5 " + juce::String(o5) + ", binaural its decoder's " + juce::String(oBin) +
                            ", loudspeakers their decoder's " + juce::String(oSpk),
                        o6 == 6 && o7 == 7 && o5 == 5 && oBin == 1 + juce::roundToInt(proc->apvts.getRawParameterValue("binOrder")->load()) &&
                            oSpk >= 1 && oSpk <= 5 && ch != nullptr &&
                            ch->choices[RysumProcessor::outputOfAmbixOrder(7)] == "AmbiX 7" &&
                            ch->choices[RysumProcessor::kBinauralOutput] == "Binaural");
                }
                setReal("output", 0.0f);
            }
        }
        // ---- the Philips Pavilion heard (last: it lets the processor build its reverb in the background):
        // a chord at the listening place, no pipe hidden, and the reverb the engine uses is the one traced
        // through the shells, as dry as published (about 0.7 s)
        {
            const int pav = builtInRoomIndex("rysum_philips_pavillon.obj");
            setReal("simOn", 1.0f); // (the checks before left the Saal off)
            wv.loadBuiltInRoomForTest(pav);
            wv.setPoseForTest(0, 0, 0);
            const int chord[]{48, 55, 60, 64, 67, 72};
            run(4, {48, 55, 60, 64, 67, 72});
            for (int k = 0; k < 60; ++k)
            {
                run(4, {});
                juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
            }
            const float rt = proc->engine.heard[0].rtLow.load();
            const int hidden = proc->engine.hiddenNow.load();
            const auto ac = proc->getWalkAcoustics();
            const auto traced =
                ac != nullptr ? traceMesh(*ac, roomOf(), proc->engine.roomAir.load(), 1500, 1234u) : RayResult{};
            say("Philips-Pavillon heard: the engine's reverb " + juce::String(rt, 2) + " s (traced through the shells " +
                    juce::String(traced.rtLow, 2) + " s), " + juce::String(hidden) + " sounding pipes hidden",
                pav >= 0 && traced.valid && rt > 0.5f && rt < 0.95f && std::abs(rt - traced.rtLow) < 0.1f * traced.rtLow &&
                    hidden == 0);
            {
                juce::MidiBuffer offs;
                for (int n : chord)
                    offs.addEvent(juce::MidiMessage::noteOff(1, n), 0);
                juce::AudioBuffer<float> sb(16, 512);
                proc->processBlock(sb, offs);
            }
            proc->clearWalkModel();
            proc->applyBuiltInLining(-1);
        }
        // ---- the factory patch "198 Poeme electronique": it brings the pavilion, and the pipes of its three stops
        // hang along the loudspeaker routes on the shells, key by key (Gedackt round the walls, Trompete up to the
        // highest peak, Mixtur along the ridge)
        {
            const auto f = RysumProcessor::getPatchFolder().getChildFile(
                juce::String::fromUTF8("198 Po\xc3\xa8me \xc3\xa9lectronique \xe2\x80\x93 drei Klangwege im Pavillon") + ".rysum");
            const bool loaded = f.existsAsFile() && proc->loadPatch(f);
            run(10, {});
            const auto ac = proc->getWalkAcoustics();
            const bool inPavilion = builtInRoomIndex(proc->walkModelFile.getFileName()) ==
                                    builtInRoomIndex("rysum_philips_pavillon.obj");
            const auto home = listenerPos(roomOf());
            const Vec3f L{home.x, home.y, RoomParams::kEarHeight};
            const int stopOf[kPavilionRoutes]{1, 6, 5};
            float worst = 0.0f, lowZ = 0.0f, highZ = 0.0f, offShell = 0.0f;
            int inDoorway = 0;
            int behind = 0, on = 0;
            for (int r = 0; r < kPavilionRoutes; ++r)
            {
                const auto want = pavilionRoute(r, kNumKeys);
                on += proc->apvts.getRawParameterValue(RysumProcessor::stopParamId(stopOf[r]))->load() > 0.5f ? 1 : 0;
                for (int key = 0; key < kNumKeys && key < (int)want.size(); ++key)
                {
                    const Pos q = proc->engine.displayPosition(stopOf[r], key, proc->readParams());
                    const float ce = std::cos(juce::degreesToRadians(q.el)), az = juce::degreesToRadians(q.az);
                    const Vec3f S{L.x - q.dist * ce * std::sin(az), L.y + q.dist * ce * std::cos(az),
                                  L.z + q.dist * std::sin(juce::degreesToRadians(q.el))};
                    const float ex = S.x - want[(size_t)key][0], ey = S.y - want[(size_t)key][1],
                                ez = S.z - want[(size_t)key][2];
                    worst = juce::jmax(worst, std::sqrt(ex * ex + ey * ey + ez * ez));
                    if (ac != nullptr && ac->blocked(L, S))
                    {
                        ++behind;
                        std::cout << "  (behind the shell: route " << r << " key " << key << " at " << S.x << " / " << S.y << " / " << S.z << ")" << std::endl;
                    }
                    if (ac != nullptr)
                    {
                        // (on the line from the listener, the shell just behind the pipe)
                        const float dl = std::sqrt((S.x - L.x) * (S.x - L.x) + (S.y - L.y) * (S.y - L.y) + (S.z - L.z) * (S.z - L.z));
                        // (the nearest of five rays close together: one alone may slip through a seam)
                        float nearest = 99.0f;
                        const Vec3f d0{(S.x - L.x) / dl, (S.y - L.y) / dl, (S.z - L.z) / dl};
                        for (const Vec3f j : {Vec3f{0, 0, 0}, Vec3f{0.009f, 0, 0}, Vec3f{-0.009f, 0, 0}, Vec3f{0, 0.009f, 0},
                                              Vec3f{0, 0, 0.009f}})
                        {
                            float th = 0.0f;
                            if (dl > 1.0e-3f && ac->cast(L, {d0.x + j.x, d0.y + j.y, d0.z + j.z}, dl + 5.0f, th) >= 0)
                                nearest = juce::jmin(nearest, std::abs(th - dl));
                        }
                        if (nearest > 0.6f)
                            ++inDoorway; // (no shell right behind it: a pipe hanging in a doorway)
                        else
                            offShell = juce::jmax(offShell, nearest);
                    }
                    if (r == 1 && key == 0)
                        lowZ = S.z;
                    if (r == 1 && key == kNumKeys - 1)
                        highZ = S.z;
                }
            }
            wv.setPoseForTest(0, 0, 0);
            wv.setPitchForTest(20);
            run(20, {36, 48, 60, 72});
            shot("walk_poeme.png");
            wv.setPitchForTest(0);
            {
                juce::MidiBuffer offs;
                for (int n : {36, 48, 60, 72})
                    offs.addEvent(juce::MidiMessage::noteOff(1, n), 0);
                juce::AudioBuffer<float> sb(16, 512);
                proc->processBlock(sb, offs);
            }
            say("patch Poeme electronique: loaded " + juce::String((int)loaded) + ", in the pavilion " +
                    juce::String((int)inPavilion) + ", " + juce::String(on) + " stops on; every pipe within " +
                    juce::String(worst, 2) + " m of its place on the route, " + juce::String(behind) +
                    " behind the shell, the shell at most " + juce::String(offShell, 2) + " m behind a pipe (" + juce::String(inDoorway) + " in doorways), walls absorb " + juce::String(roomOf().absWalls, 2) + "; the Trompete climbs from " + juce::String(lowZ, 1) + " to " + juce::String(highZ, 1) + " m",
                loaded && inPavilion && on == 3 && worst < 0.3f && behind == 0 && highZ > lowZ + 8.0f &&
                    std::abs(roomOf().absWalls - 0.55f) < 0.01f && inDoorway <= 6);
            proc->clearWalkModel();
            proc->applyBuiltInLining(-1);
        }
    }

    void timerCallback() override
    {
        if (proc->getLibrary() == nullptr && ++waited < 200)
            return;
        if (std::getenv("RYSUM_ONLY_MTS") != nullptr || std::getenv("RYSUM_ONLY_SCALA") != nullptr)
        {
            stopTimer();
            if (std::getenv("RYSUM_ONLY_SCALA") != nullptr)
                testScalaTuning();
            else
                testMidiTuning();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_CONCERT") != nullptr)
        {
            stopTimer();
            testConcert();
            quit();
            return;
        }
        if (std::getenv("RYSUM_CONCERT_SERVE") != nullptr)
        {
            stopTimer();
            serveConcert();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_ACTION") != nullptr)
        {
            stopTimer();
            actionChecks();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_PERNOTE") != nullptr)
        {
            stopTimer();
            perNoteChecks();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_REC") != nullptr)
        {
            stopTimer();
            testRecorder();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_UNDO") != nullptr)
        {
            stopTimer();
            proc->setRateAndBufferSizeDetails(48000.0, 512);
            proc->prepareToPlay(48000.0, 512);
            editor.reset(dynamic_cast<RysumEditor *>(proc->createEditor()));
            editor->setSize(1280, 720);
            undoAndBrowserChecks();
            editor.reset();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_MOTOR") != nullptr)
        {
            stopTimer();
            proc->setRateAndBufferSizeDetails(48000.0, 512);
            proc->prepareToPlay(48000.0, 512);
            motorChecks();
            motorShots();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_VERLAUF") != nullptr)
        {
            stopTimer();
            proc->setRateAndBufferSizeDetails(48000.0, 256);
            proc->prepareToPlay(48000.0, 256);
            editor.reset(dynamic_cast<RysumEditor *>(proc->createEditor()));
            editor->setSize(1280, 720);
            if (auto *c = dynamic_cast<RysumContent *>(editor->getChildComponent(0)))
            {
                c->showView(9);
                timelineTests(*proc, *c, [this] { return proc->midiMapState(); },
                              [this](const juce::ValueTree &t) { proc->applyMidiMapState(t); });
                {
                    juce::Component *page = nullptr;
                    for (auto *ch : c->getChildren())
                        if (dynamic_cast<rysum::ui::VerlaufView *>(ch) != nullptr)
                            page = ch;
                    sectionTests(*proc, page);
                }
                // pictures: a piece, and recording into it with a chosen point
                auto shot = [&](const juce::String &name)
                {
                    c->showView(9);
                    c->tick();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
                    const auto img = c->createComponentSnapshot(c->getLocalBounds(), true, 1.0f);
                    juce::FileOutputStream f(outDir.getChildFile(name));
                    f.setPosition(0); f.truncate();
                    juce::PNGImageFormat().writeImageToStream(img, f);
                };
                const juce::String tail = rysum::german() ? "_de.png" : "_en.png";
                shot("verlauf_32" + tail);
                proc->loadFactoryPiece(0);
                proc->autoSeek(6.0);
                juce::AudioBuffer<float> b(proc->getTotalNumOutputChannels(), 256);
                juce::MidiBuffer none;
                proc->processBlock(b, none);
                shot("verlauf_piece" + tail);
                proc->autoSel = {1, 1};
                proc->setAutoRecord(true);
                shot("verlauf_record" + tail);
                proc->setAutoRecord(false);
                proc->newPiece();
                shot("verlauf_empty" + tail);
            }
            editor.reset();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_FENSTER") != nullptr)
        {
            stopTimer();
            proc->setRateAndBufferSizeDetails(48000.0, 512);
            proc->prepareToPlay(48000.0, 512);
            editor.reset(dynamic_cast<RysumEditor *>(proc->createEditor()));
            editor->setSize(1280, 720);
            if (auto *c = dynamic_cast<RysumContent *>(editor->getChildComponent(0)))
                pageWindowTests(*proc, *editor, *c, outDir);
            editor.reset();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_MIDI") != nullptr)
        {
            stopTimer();
            proc->setRateAndBufferSizeDetails(48000.0, 512);
            proc->prepareToPlay(48000.0, 512);
            editor.reset(dynamic_cast<RysumEditor *>(proc->createEditor()));
            editor->setSize(1280, 720);
            midiMapTests(*proc, *editor->getChildComponent(0));
            proc->loadMidiPreset(RysumProcessor::midiPresetNames(false)[0], false);
            proc->setLaunchOn(false);
            if (auto *c = dynamic_cast<RysumContent *>(editor->getChildComponent(0)))
            {
                c->openMidiMap();
                juce::MessageManager::getInstance()->runDispatchLoopUntil(400);
                auto shot = [&](const char *name)
                {
                    const auto img = c->createComponentSnapshot(c->getLocalBounds(), true, 1.0f);
                    juce::FileOutputStream f(outDir.getChildFile(name));
                    f.setPosition(0); f.truncate();
                    juce::PNGImageFormat().writeImageToStream(img, f);
                };
                shot("midi_top.png");
                proc->learnMidi(140);
                c->openMidiMap();
                proc->learnMidi(-1);
            }
            editor.reset();
            quit();
            return;
        }
        if (std::getenv("RYSUM_ONLY_WALK") != nullptr)
        {
            stopTimer();
            walkShots();
            std::cout << "walk: view gone" << std::endl;
            quit();
            return;
        }
        if (stage == 0)
        {
            std::cout << "status: " << proc->getLoadStatus() << std::endl;
            // a synthetic 4-channel AmbiX IR to exercise the room path
            {
                // like a host: main input and side chain stereo, 5th-order output
                juce::AudioProcessor::BusesLayout lay;
                lay.inputBuses.add(juce::AudioChannelSet::stereo());
                lay.inputBuses.add(juce::AudioChannelSet::stereo());
                lay.outputBuses.add(juce::AudioChannelSet::ambisonic(5));
                const bool okLayout = proc->setBusesLayout(lay);
                proc->setRateAndBufferSizeDetails(48000.0, 512);
                std::cout << "bus layout with inputs: "
                          << (okLayout && proc->getTotalNumInputChannels() == 4 ? "ok" : "FAIL")
                          << std::endl;
            }
            proc->prepareToPlay(48000.0, 512);
            juce::AudioBuffer<float> ir(4, 48000);
            juce::Random rnd(5);
            for (int c = 0; c < 4; ++c)
                for (int i = 0; i < 48000; ++i)
                    ir.setSample(c, i,
                                 (rnd.nextFloat() * 2 - 1) *
                                     std::exp(-5.0f * static_cast<float>(i) / 48000.0f));
            irFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("Testkirche_ambix" + patchPart().replaceCharacter('/', '_') + ".wav");
            irFile.deleteFile();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> os(irFile.createOutputStream());
            if (auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions()
                                                     .withSampleRate(44100.0)
                                                     .withNumChannels(4)
                                                     .withBitsPerSample(24)))
                w->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
            proc->loadIr(irFile);
            stage = 1;
            waited = 0;
            return;
        }
        if (!proc->getIrStatus().contains("AmbiX") && ++waited < 100)
            return;
        stopTimer();
        std::cout << "ir: " << proc->getIrStatus() << std::endl;

        // play something so held keys / sounding pipes / meters show
        for (auto *id : {"stop0", "stop1", "stop2", "stop6"})
            proc->apvts.getParameter(id)->setValueNotifyingHost(1.0f);
        proc->apvts.getParameter("motion6")->setValueNotifyingHost(
            proc->apvts.getParameter("motion6")->convertTo0to1(1.0f));
        juce::AudioBuffer<float> buf(36, 512);
        for (int b = 0; b < 40; ++b)
        {
            juce::MidiBuffer mb;
            if (b == 2)
                for (int m : {57, 64, 69})
                    mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
            if (b == 1)
            {
                proc->apvts.getParameter("swind2")->setValueNotifyingHost(0.4f);
                proc->apvts.getParameter("vol1")->setValueNotifyingHost(0.6f);
            }
            buf.clear(), proc->processBlock(buf, mb);
        }
        // the room must add sound: same phrase with and without IR, compare the energy
        {
            proc->apvts.getParameter("wind")->setValueNotifyingHost(0.0f);
            proc->apvts.getParameter("click")->setValueNotifyingHost(0.0f);
            proc->apvts.getParameter("releaseClick")->setValueNotifyingHost(0.0f);
            proc->apvts.getParameter("output")->setValueNotifyingHost(
                proc->apvts.getParameter("output")->convertTo0to1(1.0f));
            auto phrase = [&]()
            {
                double e = 0;
                for (int b = 0; b < 200; ++b)
                {
                    juce::MidiBuffer mb;
                    if (b == 10)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                    if (b == 40)
                        mb.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
                    buf.clear(), proc->processBlock(buf, mb);
                    for (int c = 0; c < 4; ++c)
                        for (int i = 0; i < 512; ++i)
                            e += (double)buf.getSample(c, i) * buf.getSample(c, i);
                }
                return e;
            };
            const double withIr = phrase();
            proc->clearIr();
            {
                juce::MidiBuffer none;
                buf.clear(), proc->processBlock(buf, none);
            }
            const double dry = phrase();
            std::cout << "energy with IR / dry: " << withIr / dry
                      << (withIr > dry * 1.2 ? "  ok" : "  FAIL") << std::endl;
            proc->loadIr(irFile);
        }

        // typed values
        {
            auto P = [&](const char *id) { return proc->apvts.getParameter(id); };
            struct T
            {
                const char *id;
                const char *txt;
                float expect;
            };
            const T tests[]{{"click", "50", 0.5f},     {"click", "35 %", 0.35f},
                            {"lfo1Rate", "1,5", 1.5f}, {"env1Attack", "2 s", 2.0f},
                            {"rate0", "-2.5", -2.5f},  {"degRate", "22", 22000.0f},
                            {"mod1Amt", "-40", -0.4f}, {"master", "-6", -6.0f}};
            bool ok = true;
            for (auto &t : tests)
            {
                const float v = rysum::ui::parseValueText(*P(t.id), t.txt);
                if (std::abs(v - t.expect) > 1e-3f * std::max(1.0f, std::abs(t.expect)))
                {
                    ok = false;
                    std::cout << "  parse " << t.id << " '" << t.txt << "' -> " << v << std::endl;
                }
            }
            // ms when the parameter shows ms
            P("env1Attack")->setValueNotifyingHost(P("env1Attack")->convertTo0to1(0.3f));
            ok = ok && std::abs(rysum::ui::parseValueText(*P("env1Attack"), "500") - 0.5f) < 1e-4f;
            P("env1Attack")->setValueNotifyingHost(P("env1Attack")->getDefaultValue());
            const float cents = rysum::ui::parseValueText(*P("pitch"), "440");
            ok = ok && std::abs(cents - 1200.0f * std::log2(440.0f / (float)rysum::kA4)) < 0.1f;
            std::cout << "typed values: " << (ok ? "ok" : "FAIL") << std::endl;
        }

        // binaural: output on "Binaural", decoder designed in the background, 2-channel host buffer
        {
            auto P = [&](const char *id) { return proc->apvts.getParameter(id); };
            const float outBefore = P("output")->getValue();
            P("output")->setValueNotifyingHost(
                P("output")->convertTo0to1((float)RysumProcessor::kBinauralOutput));
            auto pump = [&](std::function<bool()> done)
            {
                for (int i = 0; i < 100 && !done(); ++i)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
            };
            pump([&] { return proc->binauralReady(); });
            std::cout << "binaural: " << proc->getBinauralStatus()
                      << (proc->binauralReady() ? "  ok" : "  FAIL") << std::endl;
            for (auto *id : {"stop1", "stop2", "stop6"})
                P(id)->setValueNotifyingHost(0.0f);
            const float irWetBefore = P("irWet")->getValue();
            P("irWet")->setValueNotifyingHost(0.0f);
            auto play = [&](int ch)
            {
                juce::AudioBuffer<float> st(ch, 512);
                double l = 0, r = 0, rest = 0;
                for (int b = 0; b < 260; ++b)
                {
                    juce::MidiBuffer mb;
                    if (b == 0)
                        for (int m : {57, 60, 64, 69})
                            mb.addEvent(juce::MidiMessage::noteOff(1, m),
                                        0); // earlier tests left keys down
                    if (b == 150)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)100), 0);
                    if (b == 250)
                        mb.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
                    st.clear(), proc->processBlock(st, mb);
                    if (b > 170 && b < 250)
                        for (int i = 0; i < 512; ++i)
                        {
                            l += (double)st.getSample(0, i) * st.getSample(0, i);
                            if (ch > 1)
                                r += (double)st.getSample(1, i) * st.getSample(1, i);
                            for (int c = 2; c < ch; ++c)
                                rest += (double)st.getSample(c, i) * st.getSample(c, i);
                        }
                }
                return std::array<double, 3>{l, r, rest};
            };
            const auto e2 = play(2), e36 = play(36);
            const double pipeAz =
                proc->engine.currentPosition(0, rysum::keyIndexForMidi(69), proc->readParams()).az;
            std::cout << "binaural Praestant a' (az " << pipeAz << "): L/R "
                      << 10 * std::log10(e2[0] / e2[1]) << " dB, 36-ch bus: L/R "
                      << 10 * std::log10(e36[0] / e36[1]) << " dB, other channels " << e36[2]
                      << ((e2[0] > 1e-6 &&
                           (pipeAz < 0 ? e2[1] > 1.5 * e2[0] : e2[0] > 1.5 * e2[1]) &&
                           e36[2] == 0.0)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;

            // an own SOFA file (the full FABIAN set)
            const juce::File sofa(
                juce::SystemStats::getEnvironmentVariable("RYSUM_TEST_SOFA", {})); // optional
            if (sofa.existsAsFile())
            {
                proc->setSofaFile(sofa);
                pump([&] { return proc->getBinauralStatus().contains("11950"); });
                std::cout << "own SOFA: " << proc->getBinauralStatus()
                          << (proc->getBinauralStatus().contains("11950") ? "  ok" : "  FAIL")
                          << std::endl;
                juce::MemoryBlock mb;
                proc->getStateInformation(mb);
                std::cout << "SOFA path in state: "
                          << (proc->getXmlFromBinary(mb.getData(), (int)mb.getSize())
                                      ->toString()
                                      .contains("HATO_0_48k.sofa")
                                  ? "ok"
                                  : "FAIL")
                          << std::endl;
                P("binOrder")->setValueNotifyingHost(P("binOrder")->convertTo0to1(4.0f));
                pump([&] { return proc->getBinauralStatus().contains("5. Ordnung"); });
                std::cout << "5th order: " << proc->getBinauralStatus()
                          << (proc->getBinauralStatus().contains("5. Ordnung") ? "  ok" : "  FAIL")
                          << std::endl;
                const auto e5 = play(2);
                std::cout << "5th order own SOFA: L/R " << 10 * std::log10(e5[0] / e5[1]) << " dB"
                          << std::endl;
                proc->setSofaFile({});
                P("binOrder")->setValueNotifyingHost(P("binOrder")->getDefaultValue());
                pump(
                    [&]
                    {
                        return proc->getBinauralStatus().startsWith("FABIAN") &&
                               proc->getBinauralStatus().contains("3. Ordnung");
                    });
            }
            for (auto *id : {"stop1", "stop2", "stop6"})
                P(id)->setValueNotifyingHost(1.0f);
            P("irWet")->setValueNotifyingHost(irWetBefore);
            P("output")->setValueNotifyingHost(outBefore);
        }

        // "Halten": two quick strikes keep the note down, a third strike lets it go; computer
        // keyboard notes
        {
            juce::AudioBuffer<float> st(2, 512);
            auto block = [&](std::initializer_list<juce::MidiMessage> msgs)
            {
                juce::MidiBuffer mb;
                int pos = 0;
                for (auto &m : msgs)
                    mb.addEvent(m, pos += 40);
                st.clear(), proc->processBlock(st, mb);
            };
            const int k62 = rysum::keyIndexForMidi(62);
            auto held = [&] { return (proc->engine.heldMask.load() >> k62) & 1u; };
            proc->latchOn = true;
            block({juce::MidiMessage::noteOn(1, 62, (juce::uint8)90),
                   juce::MidiMessage::noteOff(1, 62),
                   juce::MidiMessage::noteOn(1, 62, (juce::uint8)90)});
            for (int i = 0; i < 5; ++i)
                block({});
            block({juce::MidiMessage::noteOff(1, 62)});
            for (int i = 0; i < 50; ++i)
                block({});
            const bool latchedOk = held() != 0 && proc->latchedCount.load() == 1;
            block({juce::MidiMessage::noteOn(1, 62, (juce::uint8)90)});
            const bool stillDown = held() != 0;
            block({juce::MidiMessage::noteOff(1, 62)});
            const bool released = held() == 0 && proc->latchedCount.load() == 0;
            // single strike: normal
            block({juce::MidiMessage::noteOn(1, 64, (juce::uint8)90)});
            for (int i = 0; i < 40; ++i)
                block({});
            block({juce::MidiMessage::noteOff(1, 64)});
            const bool normal =
                ((proc->engine.heldMask.load() >> rysum::keyIndexForMidi(64)) & 1u) == 0;
            // switching it off lets everything go
            block({juce::MidiMessage::noteOn(1, 62, (juce::uint8)90),
                   juce::MidiMessage::noteOff(1, 62),
                   juce::MidiMessage::noteOn(1, 62, (juce::uint8)90),
                   juce::MidiMessage::noteOff(1, 62)});
            const bool again = held() != 0;
            proc->latchOn = false;
            block({});
            const bool offReleases = held() == 0;
            std::cout << "Halten: latched " << latchedOk << ", third strike keeps it until key up "
                      << stillDown << ", released " << released << ", single strike normal "
                      << normal << ", switching off releases " << (again && offReleases)
                      << ((latchedOk && stillDown && released && normal && again && offReleases)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            proc->keyboardState.noteOn(1, 60, 0.8f);
            block({});
            const bool kbOn =
                ((proc->engine.heldMask.load() >> rysum::keyIndexForMidi(60)) & 1u) != 0;
            proc->keyboardState.noteOff(1, 60, 0.0f);
            block({});
            std::cout << "on-screen / computer keyboard notes reach the engine: "
                      << (kbOn ? "ok" : "FAIL") << std::endl;
        }

        // patches
        if (patchPart().isEmpty())
        {
            auto files = RysumProcessor::getPatchFiles();
            std::cout << "factory patches: " << files.size()
                      << (files.size() >= 6 ? "  ok" : "  FAIL") << std::endl;
            juce::File welle;
            for (auto &f : files)
                if (f.getFileName().contains("Welle"))
                    welle = f;
            const float outBefore = proc->apvts.getRawParameterValue("output")->load();
            const bool loaded = proc->loadPatch(welle);
            std::cout << "load factory patch: "
                      << ((loaded && proc->getRouteSrc(0) == rysum::srcLfo2 &&
                           proc->getRouteTgt(0) == rysum::tgtAz &&
                           proc->apvts.getRawParameterValue("stop0")->load() > 0.5f &&
                           juce::exactlyEqual(proc->apvts.getRawParameterValue("output")->load(),
                                              outBefore))
                              ? "ok"
                              : "FAIL")
                      << std::endl;
            auto *w = proc->apvts.getParameter("wind");
            w->setValueNotifyingHost(0.33f);
            proc->savePatch("Test Patch");
            w->setValueNotifyingHost(0.9f);
            proc->setRoute(0, -1, -1);
            proc->loadPatch(RysumProcessor::getPatchFolder().getChildFile("Test Patch.rysum"));
            std::cout << "save / load patch: "
                      << ((std::abs(w->getValue() - 0.33f) < 0.01f &&
                           proc->getRouteSrc(0) == rysum::srcLfo2 &&
                           proc->getPatchName() == "Test Patch")
                              ? "ok"
                              : "FAIL")
                      << std::endl;
            w->setValueNotifyingHost(0.0f);
        }

        motorChecks();

        // every factory patch: play a chord through it (with the test room loaded), report the
        // level
        {
            std::cout << "factory warnings: "
                      << (proc->factoryWarnings.isEmpty()
                              ? juce::String("none")
                              : proc->factoryWarnings.joinIntoString("; "))
                      << std::endl;
            proc->loadIr(irFile);
            for (int w = 0; w < 100 && !proc->getIrStatus().contains("AmbiX"); ++w)
                juce::Thread::sleep(20);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
            bool allOk = true;
            // RYSUM_QUICK: skip playing every factory patch (for quick looks at the pages)
            const bool quick = std::getenv("RYSUM_QUICK") != nullptr;
            // RYSUM_PATCHES_FROM=n: only the patches numbered n and up (a new set)
            const int fromNum = std::getenv("RYSUM_PATCHES_FROM") != nullptr
                                    ? juce::String(std::getenv("RYSUM_PATCHES_FROM")).getIntValue()
                                    : 0;
            bool roomsOk = true, knocksOk = true;
            // (the state before the factory patches: given back afterwards, so the later checks
            // start from the same state with and without RYSUM_QUICK)
            juce::MemoryBlock beforePatches;
            if (!quick)
                proc->getStateInformation(beforePatches);
            for (auto &f : quick ? juce::Array<juce::File>() : RysumProcessor::getPatchFiles())
            {
                const int num = f.getFileNameWithoutExtension().getIntValue();
                if (num < fromNum || !inPatchPart(f))
                    continue;
                proc->loadPatch(f);
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
                // a patch that brings a room for the 3D view: that model loaded, the Saal its size,
                // the light as it says
                juce::String roomNote;
                if (auto xml = juce::XmlDocument::parse(f))
                    if (auto *ex = xml->getChildByName("EXTRA"))
                        if (auto *s3 = ex->getChildByName("SAAL3D"))
                        {
                            const auto want = s3->getStringAttribute("room");
                            auto m = proc->getWalkMesh();
                            const bool okRoom =
                                want.isEmpty() ||
                                (m != nullptr && proc->walkModelFile.getFileName() == want &&
                                 std::abs(proc->apvts.getRawParameterValue("simW")->load() -
                                          juce::jlimit(2.0f, 40.0f, m->size.x)) < 0.05f &&
                                 std::abs(proc->apvts.getRawParameterValue("simH")->load() -
                                          juce::jlimit(2.0f, 40.0f, m->size.z)) < 0.05f);
                            const bool okDark = !s3->hasAttribute("dark") ||
                                                s3->getBoolAttribute("dark") == proc->walkDark;
                            roomsOk = roomsOk && okRoom && okDark;
                            roomNote = ", room " + want + (proc->walkDark ? " (dark)" : "") +
                                       (okRoom && okDark ? "" : " NOT LOADED");
                        }
                const uint32_t impactsBefore = proc->engine.impactCount.load();
                const bool wantKnocks =
                    num >= 160 && proc->apvts.getRawParameterValue("lvImpLevel")->load() > -59.9f;
                float peak = 0.0f;
                double e = 0.0;
                bool finite = true;
                long cnt = 0;
                int maxGrains = 0;
                float maxErode = 0.0f;
                const bool feedInput = proc->apvts.getRawParameterValue("inpOn")->load() > 0.5f;
                rysum::XorShift noise(11);
                // the routes that are on when the patch is loaded must stay on (scenes used to
                // switch them off) (taken from the file: loading has already applied scene A)
                std::vector<int> liveRoutes;
                if (auto xml = juce::XmlDocument::parse(f))
                    for (int r = 0; r < rysum::kNumRoutes; ++r)
                        for (auto *e : xml->getChildWithTagNameIterator("PARAM"))
                            if (e->getStringAttribute("id") == proc->getModAmountId(r) &&
                                std::abs(e->getDoubleAttribute("value")) > 1.0e-4 &&
                                proc->getRouteSrc(r) >= 0)
                                liveRoutes.push_back(r);
                for (int b = 0; b < 600; ++b) // 6.4 s
                {
                    juce::MidiBuffer mb;
                    if (b == 5)
                        for (int m : {41, 53, 57, 60, 65, 69, 72})
                            mb.addEvent(
                                juce::MidiMessage::noteOn(1, m, (juce::uint8)(b % 2 ? 60 : 110)),
                                0);
                    // the hands: mod wheel up and down, pitch wheel swinging, while the chord
                    // sounds
                    if (b >= 60 && b < 420 && b % 6 == 0)
                    {
                        const double ph = (double)(b - 60) / 360.0;
                        mb.addEvent(
                            juce::MidiMessage::controllerEvent(
                                1, 1,
                                juce::jlimit(
                                    0, 127,
                                    (int)std::round(
                                        127.0 * std::sin(juce::MathConstants<double>::pi * ph)))),
                            0);
                        mb.addEvent(
                            juce::MidiMessage::pitchWheel(
                                1, juce::jlimit(
                                       0, 16383,
                                       8192 + (int)(8000.0 *
                                                    std::sin(juce::MathConstants<double>::twoPi *
                                                             2.0 * ph)))),
                            1);
                    }
                    if (b == 420)
                    {
                        mb.addEvent(juce::MidiMessage::controllerEvent(1, 1, 0), 0);
                        mb.addEvent(juce::MidiMessage::pitchWheel(1, 8192), 0);
                    }
                    if (b % 20 == 0)
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(
                            2); // the scene timer (moving through the scenes)
                    if (b == 420)
                        for (int m : {41, 53, 57, 60, 65, 69, 72})
                            mb.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                    buf.clear();
                    if (feedInput)
                        for (int c = 0; c < 2; ++c)
                            for (int i = 0; i < 512; ++i)
                                buf.setSample(
                                    c, i,
                                    0.1f * noise.bi()); // a patch for the input: something to hear
                    proc->processBlock(buf, mb);
                    maxGrains = std::max(maxGrains, proc->engine.cloudGrainsNow.load());
                    maxErode = std::max(maxErode, proc->engine.spaceErosionNow.load());
                    for (int c = 0; c < 4; ++c)
                        for (int i = 0; i < 512; ++i)
                        {
                            const float v = buf.getSample(c, i);
                            if (!std::isfinite(v))
                                finite = false;
                            peak = std::max(peak, std::abs(v));
                            if (c == 0)
                            {
                                e += (double)v * v;
                                ++cnt;
                            }
                        }
                }
                juce::MidiBuffer off;
                for (int m = 36; m < 82; ++m)
                    off.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                buf.clear(), proc->processBlock(buf, off);
                for (int b = 0; b < 300; ++b)
                {
                    juce::MidiBuffer none;
                    buf.clear(), proc->processBlock(buf, none);
                } // let tails / freeze die
                const float rmsDb = juce::Decibels::gainToDecibels(
                    (float)std::sqrt(e / static_cast<double>(juce::jmax(1L, cnt))));
                bool routesKept = true;
                for (int r : liveRoutes)
                    if (std::abs(
                            proc->apvts.getRawParameterValue(proc->getModAmountId(r))->load()) <
                        1.0e-4f)
                        routesKept = false;
                const uint32_t impacts = proc->engine.impactCount.load() - impactsBefore;
                if (wantKnocks && impacts == 0)
                    knocksOk = false;
                const bool ok = finite && peak > 1.0e-4f && routesKept;
                allOk = allOk && ok;
                if (feedInput && std::getenv("RYSUM_DEBUG_INPUT") != nullptr)
                {
                    const auto pp = proc->readParams();
                    std::cout << "    input: on " << pp.input.on << " level " << pp.input.level
                              << " dist " << pp.input.dist << " shown "
                              << proc->engine.inShowCount.load() << " peak "
                              << proc->engine.inPeak.load() << " out " << pp.outputMode
                              << std::endl;
                }
                if (auto *io = proc->apvts.getParameter("inpOn"))
                    io->setValueNotifyingHost(0.0f); // the next patch: without the input again
                std::cout << "  " << f.getFileNameWithoutExtension()
                          << (feedInput ? " [Eingang]" : "") << ": peak "
                          << juce::Decibels::gainToDecibels(peak) << " dB, rms W " << rmsDb << " dB"
                          << (maxGrains > 0 ? ", grains up to " + juce::String(maxGrains)
                                            : juce::String())
                          << (maxErode > 0.0f ? ", erosion up to " + juce::String(maxErode, 2)
                                              : juce::String())
                          << (routesKept ? "" : ", a route was switched off")
                          << (impacts > 0 ? ", knocks " + juce::String((int)impacts) : juce::String())
                          << (wantKnocks && impacts == 0 ? ", NO KNOCKS" : "") << roomNote
                          << (ok ? "" : "  FAIL") << std::endl;
            }
            std::cout << "all factory patches play: " << (allOk ? "ok" : "FAIL") << std::endl;
            if (!quick)
            {
                std::cout << "patches with a room load it: " << (roomsOk ? "ok" : "FAIL")
                          << std::endl;
                std::cout << "the 3D Saal's patches knock: " << (knocksOk ? "ok" : "FAIL")
                          << std::endl;
                // one's own patch saved in a built-in room keeps the room and the light
                if (rysum::builtInRoomIndex(proc->walkModelFile.getFileName()) >= 0 &&
                    proc->getWalkMesh() != nullptr)
                {
                    const auto had = proc->walkModelFile.getFileName();
                    const bool dark = proc->walkDark;
                    proc->savePatch("Test Raum" + patchPart().replaceCharacter('/', '_'));
                    const auto tf = RysumProcessor::getPatchFolder().getChildFile("Test Raum" + patchPart().replaceCharacter('/', '_') + ".rysum");
                    bool kept = false;
                    if (auto xml = juce::XmlDocument::parse(tf))
                        if (auto *ex = xml->getChildByName("EXTRA"))
                            if (auto *s3 = ex->getChildByName("SAAL3D"))
                                kept = s3->getStringAttribute("room") == had &&
                                       s3->getBoolAttribute("dark") == dark;
                    tf.deleteFile();
                    std::cout << "a saved patch keeps its built-in room: " << (kept ? "ok" : "FAIL")
                              << std::endl;
                }
            }

            // set 14 (playing with the hands): how much one note a' changes with velocity, mod
            // wheel and pitch wheel (W channel, first 1.5 s: level difference, and the share of the
            // highs (first difference) as brightness)
            for (auto &f : quick ? juce::Array<juce::File>() : RysumProcessor::getPatchFiles())
            {
                const int num = f.getFileNameWithoutExtension().getIntValue();
                if (((num < 118 || num > 133) && num < 176) || !inPatchPart(f))
                    continue;
                auto play = [&](int vel, int wheel, int bend, double &level, double &bright,
                                juce::AudioBuffer<float> *keep)
                {
                    proc->loadPatch(f);
                    juce::MidiBuffer pre;
                    pre.addEvent(juce::MidiMessage::controllerEvent(1, 1, wheel), 0);
                    pre.addEvent(juce::MidiMessage::pitchWheel(1, bend), 0);
                    buf.clear();
                    proc->processBlock(buf, pre);
                    for (int w = 0; w < 6; ++w)
                    {
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
                        juce::MidiBuffer none;
                        buf.clear();
                        proc->processBlock(buf, none);
                    }
                    double e = 0, d = 0;
                    float prev = 0.0f;
                    for (int b = 0; b < 141; ++b)
                    {
                        juce::MidiBuffer mb;
                        if (b == 0)
                            mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)vel), 0);
                        buf.clear();
                        proc->processBlock(buf, mb);
                        if (b % 20 == 0)
                            juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
                        for (int i = 0; i < 512; ++i)
                        {
                            const float v = buf.getSample(0, i);
                            e += (double)v * v;
                            d += (double)(v - prev) * (v - prev);
                            prev = v;
                        }
                        if (keep != nullptr)
                            for (int i = 0; i < 512 && b * 512 + i < keep->getNumSamples(); ++i)
                                keep->setSample(0, b * 512 + i, buf.getSample(0, i));
                    }
                    juce::MidiBuffer off;
                    for (int m = 36; m < 82; ++m)
                        off.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                    off.addEvent(juce::MidiMessage::controllerEvent(1, 1, 0), 1);
                    off.addEvent(juce::MidiMessage::pitchWheel(1, 8192), 1);
                    buf.clear();
                    proc->processBlock(buf, off);
                    for (int b = 0; b < 400; ++b)
                    {
                        juce::MidiBuffer none;
                        buf.clear();
                        proc->processBlock(buf, none);
                    }
                    level = 10.0 * std::log10(juce::jmax(1e-30, e));
                    bright = 10.0 * std::log10(juce::jmax(1e-30, d) / juce::jmax(1e-30, e));
                };
                juce::AudioBuffer<float> a(1, 141 * 512), b2(1, 141 * 512);
                auto diffDb =
                    [](const juce::AudioBuffer<float> &x, const juce::AudioBuffer<float> &y)
                {
                    double dd = 0, ee = 0;
                    for (int i = 0; i < x.getNumSamples(); ++i)
                    {
                        const double t = x.getSample(0, i) - y.getSample(0, i);
                        dd += t * t;
                        ee += (double)y.getSample(0, i) * y.getSample(0, i);
                    }
                    return 10.0 * std::log10(juce::jmax(1e-30, dd) / juce::jmax(1e-30, ee));
                };
                double l0, b0, l1, b1, lw, bw, lb, bb;
                play(25, 0, 8192, l0, b0, nullptr);
                play(120, 0, 8192, l1, b1, &a);
                play(120, 127, 8192, lw, bw, &b2);
                const double wheelDiff = diffDb(b2, a);
                play(120, 0, 0, lb, bb, &b2);
                const double bendDiff = diffDb(b2, a);
                std::cout << "  expression " << f.getFileNameWithoutExtension()
                          << ": velocity 25 -> 120: level " << juce::String(l1 - l0, 1)
                          << " dB, brightness " << juce::String(b1 - b0, 1)
                          << " dB; mod wheel 0 -> 127: level " << juce::String(lw - l1, 1)
                          << " dB, brightness " << juce::String(bw - b1, 1) << " dB, change "
                          << juce::String(wheelDiff, 1) << " dB; pitch wheel down: change "
                          << juce::String(bendDiff, 1) << " dB" << std::endl;
            }
            if (patchPart().isNotEmpty())
            {
                std::cout << "patches: part " << patchPart() << " played" << std::endl;
                quit();
                return;
            }
            // back to a plain state for the rest of the test
            proc->setRoute(0, -1, -1);
            // (after playing the factory patches the last one is still loaded and would sound in
            // the checks below, which expect the state they have with RYSUM_QUICK)
            if (!quick)
            {
                proc->setStateInformation(beforePatches.getData(), (int)beforePatches.getSize());
                for (int b = 0; b < 400; ++b)
                {
                    if (b % 20 == 0)
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
                    juce::MidiBuffer none;
                    buf.clear();
                    proc->processBlock(buf, none);
                }
            }
        }

        // modulation: LFO 1 -> global wind (a parameter), LFO 2 -> pipe direction with spread,
        // envelope -> distance
        {
            using namespace rysum;
            auto setP = [&](const char *id, float v)
            {
                auto *a = proc->apvts.getParameter(id);
                a->setValueNotifyingHost(a->convertTo0to1(v));
            };
            const int windIdx = proc->getParamIndex("wind");
            proc->setRoute(0, srcLfo1, kGlobalTargetBase + windIdx);
            setP("mod1Amt", 0.4f);
            proc->setRoute(1, srcLfo2, tgtAz);
            setP("mod2Amt", 0.5f);
            proc->setRoute(2, srcEnv1, tgtDist);
            setP("mod3Amt", 0.3f);
            proc->setRoute(3, srcLfo3, kGlobalTargetBase + proc->getParamIndex("irWet"));
            setP("mod4Amt", -0.3f);
            setP("lfo1Rate", 2.0f);
            setP("lfo2Spread", 1.0f);
            setP("lfo2Rate", 0.7f);
            setP("lfo4Spread", 0.6f);
            setP("lfo3Shape", 4.0f);
            float lo = 2, hi = -1;
            for (int b = 0; b < 120; ++b)
            {
                juce::MidiBuffer mb;
                if (b == 1)
                    for (int m : {45, 52, 57, 64, 69, 72})
                        mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
                buf.clear(), proc->processBlock(buf, mb);
                const float n = proc->getModulatedNorm(windIdx);
                if (!std::isnan(n))
                {
                    lo = juce::jmin(lo, n);
                    hi = juce::jmax(hi, n);
                }
            }
            for (int b = 0; b < 200 && !(proc->getModulatedNorm(windIdx) > 0.3f); ++b)
            {
                juce::MidiBuffer none;
                buf.clear(), proc->processBlock(buf, none);
            }
            const float base = proc->apvts.getParameter("wind")->getValue();
            std::cout << "wind modulated: base " << base << " range " << lo << " .. " << hi
                      << ((hi - lo > 0.3f && lo <= base + 1e-4f && hi > base) ? "  ok" : "  FAIL")
                      << std::endl;
            {
                auto prm = proc->readParams();
                // a silent pipe (Praestant C, not played) and a sounding one (a)
                float dSilent = 0, dSound = 0;
                for (int k : {0, 20})
                {
                    const auto a = proc->engine.currentPosition(0, k, prm),
                               b = proc->engine.displayPosition(0, k, prm);
                    (k == 0 ? dSilent : dSound) =
                        std::abs(rysum::wrapAz(b.az - a.az)) + std::abs(b.dist - a.dist);
                }
                std::cout << "raum shows modulation: silent " << dSilent << ", sounding " << dSound
                          << ((dSilent > 0.5f && dSound > 0.5f) ? "  ok" : "  FAIL") << std::endl;
                proc->setRoute(19, rysum::srcLfo4, rysum::tgtEl);
                setP("mod20Amt", 0.2f);
                juce::MidiBuffer none;
                buf.clear(), proc->processBlock(buf, none);
                auto prm2 = proc->readParams();
                std::cout << "slot 20: "
                          << ((prm2.mod.routes[19].src == rysum::srcLfo4 &&
                               std::abs(prm2.mod.routes[19].amount - 0.2f) < 1e-4f)
                                  ? "ok"
                                  : "FAIL")
                          << std::endl;
            }
            std::cout << "not modulated -> NaN: "
                      << (std::isnan(proc->getModulatedNorm(proc->getParamIndex("air"))) ? "ok"
                                                                                         : "FAIL")
                      << std::endl;
        }

        // Verlauf (automation): a lane takes its parameter over at the clock's time, a switch
        // steps, a held control makes its lane give way, a hand records, the project keeps it
        {
            using namespace rysum;
            juce::AudioBuffer<float> abuf(proc->getTotalNumOutputChannels(), 256);
            juce::MidiBuffer none;
            auto block = [&]
            {
                abuf.clear();
                proc->processBlock(abuf, none);
            };
            const int air = proc->getParamIndex("air"), stop = proc->getParamIndex("stop2");
            auto &S = proc->getAuto();
            S = AutoSet();
            AutoLane la;
            la.paramId = "air";
            la.pts = {{0.0, 0.2f}, {8.0, 0.8f}};
            AutoLane ls;
            ls.paramId = "stop2";
            AutoPoint s0{0.0, 0.0f}, s1{2.0, 1.0f};
            s0.shape = asStep;
            ls.pts = {s0, s1};
            S.clock = 1; // own clock
            S.lanes = {la, ls};
            proc->autoPublish();
            proc->autoPlay(false);
            proc->autoSeek(4.0);
            block();
            block();
            const float a4 = proc->getAutomatedNorm(air), m4 = proc->getModulatedNorm(air);
            const float st4 = proc->getAutomatedNorm(stop);
            proc->autoSeek(1.0);
            block();
            const float st1 = proc->getAutomatedNorm(stop);
            std::cout << "verlauf: air at beat 4 = " << a4 << " (mod " << m4 << "), stop 2 at beat 1 / 4 = "
                      << st1 << " / " << st4
                      << ((std::abs(a4 - 0.5f) < 0.01f && std::abs(m4 - 0.5f) < 0.01f && st1 == 0.0f &&
                           st4 == 1.0f)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            // the own clock runs: 60 BPM = one beat per second
            proc->autoSeek(0.0);
            proc->autoPlay(true);
            block();
            const double t0 = proc->getAutoNow();
            const int nb = (int)std::round(proc->getSampleRate() / 256.0);
            for (int i = 0; i < nb; ++i)
                block();
            const double t1 = proc->getAutoNow();
            std::cout << "verlauf clock: one second = " << (t1 - t0) << " beats"
                      << (std::abs(t1 - t0 - 1.0) < 0.02 ? "  ok" : "  FAIL") << std::endl;
            // the tempo lane drives the own clock (120 BPM: two beats a second); a repeated section
            // (A-B) keeps the clock inside it; solo: only the solo lane acts
            {
                AutoLane tl;
                tl.paramId = kAutoTempoId;
                tl.pts = {{0.0, autoTempoNorm(120.0)}};
                S.lanes.push_back(tl);
                proc->autoPublish();
                proc->autoSeek(0.0);
                block();
                const double u0 = proc->getAutoNow();
                for (int i = 0; i < nb; ++i)
                    block();
                const double tempoBeats = proc->getAutoNow() - u0;
                S.lanes.pop_back();
                S.cycle = true;
                S.cycleStart = 1.0;
                S.cycleEnd = 3.0;
                proc->autoPublish();
                proc->autoSeek(1.0);
                double lo = 1.0e9, hi = -1.0e9;
                for (int i = 0; i < nb * 5; ++i)
                {
                    block();
                    lo = std::min(lo, proc->getAutoNow());
                    hi = std::max(hi, proc->getAutoNow());
                }
                S.cycle = false;
                S.lanes[1].solo = true; // stop 2 solo: air is not driven
                proc->autoPublish();
                block();
                block();
                const bool soloOk = std::isnan(proc->getAutomatedNorm(air)) && !std::isnan(proc->getAutomatedNorm(stop));
                S.lanes[1].solo = false;
                proc->autoPublish();
                block();
                const bool tempoOk = std::abs(tempoBeats - 2.0) < 0.05, cycleOk = lo >= 1.0 && hi < 3.0 && hi > 2.8;
                std::cout << "verlauf tempo lane: one second at 120 BPM = " << tempoBeats << " beats; A-B 1..3: clock "
                          << lo << " .. " << hi << "; solo " << (int)soloOk
                          << ((tempoOk && cycleOk && soloOk) ? "  ok" : "  FAIL") << std::endl;
            }
            // variation from pass to pass of a looping lane: chance 50 % moves in about half the
            // passes, "every 3rd" in exactly passes 2, 5, 8 ..., "Streuung" changes the value per
            // pass, and the same pass is always the same
            {
                AutoLane v;
                v.paramId = "air";
                v.loop = true;
                v.length = 4.0;
                v.pts = {{0.0, 0.2f}, {4.0, 0.8f}};
                v.pts[0].chance = 0.5f;
                int moved = 0;
                for (int p = 0; p < 200; ++p)
                    moved += autoValue(v, p * 4.0 + 2.0) > 0.3f ? 1 : 0;
                v.pts[0].chance = 1.0f;
                v.pts[0].every = 3;
                bool everyOk = true;
                for (int p = 0; p < 12; ++p)
                    everyOk = everyOk && ((autoValue(v, p * 4.0 + 2.0) > 0.3f) == (p % 3 == 2));
                v.pts[0].every = 1;
                v.pts[0].vary = 0.2f;
                const float va = autoValue(v, 0.0), vb = autoValue(v, 4.0), vc = autoValue(v, 8.0);
                const bool varyOk = (std::abs(va - vb) > 1e-3f || std::abs(vb - vc) > 1e-3f) &&
                                    autoValue(v, 4.0) == vb && va >= 0.0f && va <= 0.4f;
                // saved and loaded: the variations, the markers, the section
                AutoSet vs;
                v.pts[0].chance = 0.7f;
                v.pts[0].every = 2;
                vs.lanes = {v};
                vs.markers = {{4.0, "A"}, {12.0, "Schluss"}};
                vs.cycle = true;
                vs.cycleStart = 4.0;
                vs.cycleEnd = 12.0;
                const auto back = autoFromTree(autoToTree(vs));
                const bool savedOk = back.markers.size() == 2 && back.markers[1].name == "Schluss" && back.cycle &&
                                     back.cycleEnd == 12.0 && back.lanes.size() == 1 &&
                                     std::abs(back.lanes[0].pts[0].chance - 0.7f) < 1e-3f &&
                                     back.lanes[0].pts[0].every == 2 && std::abs(back.lanes[0].pts[0].vary - 0.2f) < 1e-3f;
                std::cout << "verlauf variation: chance 50 % moved in " << moved << " of 200 passes, every 3rd "
                          << (int)everyOk << ", Streuung " << (int)varyOk << ", saved " << (int)savedOk
                          << ((moved > 70 && moved < 130 && everyOk && varyOk && savedOk) ? "  ok" : "  FAIL")
                          << std::endl;
            }
            // loop, stretch, reverse: pure functions of the time
            {
                AutoLane l = la;
                l.length = 8.0;
                l.loop = true;
                const bool loopOk = std::abs(autoValue(l, 2.0) - autoValue(l, 10.0)) < 1e-5f;
                l.speed = 2.0f;
                const bool speedOk = std::abs(autoValue(l, 2.0) - autoValue(la, 4.0)) < 1e-5f;
                l.speed = 1.0f;
                l.reverse = true;
                const bool revOk = std::abs(autoValue(l, 2.0) - autoValue(la, 6.0)) < 1e-5f;
                AutoLane w = la;
                w.pts[0].shape = asJitter;
                w.pts[0].depth = 0.5f;
                const bool jitterSame = autoValue(w, 3.3) == autoValue(w, 3.3) &&
                                        std::abs(autoValue(w, 3.3) - autoValue(la, 3.3)) > 1e-4f;
                std::cout << "verlauf loop / stretch / reverse / jitter: " << loopOk << speedOk << revOk
                          << jitterSame << ((loopOk && speedOk && revOk && jitterSame) ? "  ok" : "  FAIL")
                          << std::endl;
            }
            // a hand on the control: the lane gives way; armed + recording: it writes
            auto *airP = proc->getParamAt(air);
            S.lanes[0].armed = true;
            proc->autoPublish();
            proc->setAutoRecord(true);
            airP->beginChangeGesture();
            airP->setValueNotifyingHost(0.9f);
            for (int i = 0; i < nb / 2; ++i)
                block();
            const bool gaveWay = std::isnan(proc->getAutomatedNorm(air));
            juce::MessageManager::getInstance()->runDispatchLoopUntil(200); // (the 40 Hz timer)
            airP->endChangeGesture();
            proc->setAutoRecord(false);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
            int recorded = 0;
            for (auto &p : S.lanes[0].pts)
                if (std::abs(p.v - 0.9f) < 0.01f)
                    ++recorded;
            block();
            const bool back = !std::isnan(proc->getAutomatedNorm(air));
            std::cout << "verlauf hand: gives way " << gaveWay << ", recorded points at 0.9: " << recorded
                      << ", takes over again " << back << ((gaveWay && recorded >= 1 && back) ? "  ok" : "  FAIL")
                      << std::endl;
            // spreading: a pipe 2 m from the origin hears a step at beat 2 two beats later, one 6 m
            // away six beats later; through the engine, a silent pipe's shown direction follows
            {
                AutoLane w;
                w.paramId = pipeTargetId(tgtAz);
                w.spread = true;
                w.ox = w.oy = w.oz = 0.0f;
                w.waveSpeed = 1.0f;
                AutoPoint a0{0.0, 0.5f}, a1{2.0, 0.75f};
                a0.shape = asStep;
                w.pts = {a0, a1};
                const float nearV = autoValue(w, autoPipeTime(w, 5.0, 0.0f, 2.0f, 0.0f)),
                            farV = autoValue(w, autoPipeTime(w, 5.0, 0.0f, 6.0f, 0.0f));
                w.inward = true; // from 25 m in: the far pipe first
                const float farIn = autoValue(w, autoPipeTime(w, 22.0, 0.0f, 6.0f, 0.0f)),
                            nearIn = autoValue(w, autoPipeTime(w, 22.0, 0.0f, 2.0f, 0.0f));
                w.inward = false;
                AutoEngineView view;
                view.pipe[0] = {&w, tgtAz};
                view.numPipe = 1;
                auto prm = proc->readParams();
                const auto base = proc->engine.displayPosition(0, 3, prm);
                float bx = 0, by = 0, bz = 0;
                const auto home = proc->engine.currentPosition(0, 3, prm); // (what the lanes measure from)
                autoPosToXyz(home.az, home.el, home.dist, bx, by, bz);
                const double reach = std::sqrt(bx * bx + by * by + bz * bz); // beats until it arrives
                prm.autoView = &view;
                prm.autoBeats = 2.0 + reach - 0.5;
                const float before = proc->engine.displayPosition(0, 3, prm).az;
                prm.autoBeats = 2.0 + reach + 0.5;
                const float after = proc->engine.displayPosition(0, 3, prm).az;
                const bool engineOk = std::abs(wrapAz(before - base.az)) < 0.01f &&
                                      std::abs(wrapAz(after - before - 90.0f)) < 0.5f;
                // saved and loaded with the lane
                AutoSet ss;
                w.ox = 3.5f;
                w.waveSpeed = 7.0f;
                w.inward = true;
                ss.lanes = {w};
                const auto back = autoFromTree(autoToTree(ss));
                const bool savedOk = back.lanes.size() == 1 && back.lanes[0].spread &&
                                     std::abs(back.lanes[0].ox - 3.5f) < 1e-4f &&
                                     std::abs(back.lanes[0].waveSpeed - 7.0f) < 1e-4f && back.lanes[0].inward &&
                                     std::abs(back.lanes[0].speed - 1.0f) < 1e-6f;
                const bool ok = std::abs(nearV - 0.75f) < 1e-5f && std::abs(farV - 0.5f) < 1e-5f &&
                                std::abs(farIn - 0.75f) < 1e-5f && std::abs(nearIn - 0.5f) < 1e-5f &&
                                engineOk && savedOk;
                std::cout << "verlauf spreads: near " << nearV << " far " << farV << ", inward far " << farIn
                          << " near " << nearIn << ", engine " << engineOk << " (az " << before - base.az
                          << " -> " << after - base.az << "), saved " << savedOk << (ok ? "  ok" : "  FAIL")
                          << std::endl;
            }
            // a timetable: where along its drawn path a stop is comes from its lane
            {
                const auto pathBefore = proc->getDrawnPath(0);
                auto *motion0 = proc->apvts.getParameter(RysumProcessor::motionParamId(0));
                const float motionBefore = motion0->getValue();
                std::vector<RysumProcessor::DrawnPath::Pt> pts;
                for (int i = 0; i <= 20; ++i)
                    pts.push_back({-90.0f + 9.0f * (float)i, 10.0f, 0.1f * (float)i});
                proc->setDrawnPath(0, pts);
                proc->setPathOptions(0, false, false);
                motion0->setValueNotifyingHost(motion0->convertTo0to1((float)rysum::Motion::Drawn));
                AutoLane tl;
                tl.paramId = autoPathLaneId(0);
                tl.pts = {{0.0, 0.0f}, {8.0, 1.0f}};
                const auto lanesBefore = S.lanes;
                S.lanes.push_back(tl);
                proc->autoPublish();
                proc->autoPlay(false);
                proc->autoSeek(2.0);
                block();
                block();
                const double loopPh = proc->engine.motionPhase[0].load();
                proc->setPathOptions(0, true, false);
                proc->autoSeek(6.0);
                block();
                block();
                const double pingPh = proc->engine.motionPhase[0].load();
                S.lanes = lanesBefore;
                proc->autoPublish();
                proc->setDrawnPath(0, pathBefore.points);
                proc->setPathOptions(0, pathBefore.pingPong, pathBefore.drawnTiming);
                motion0->setValueNotifyingHost(motionBefore);
                block();
                const bool ok = std::abs(loopPh - 0.25) < 0.01 && std::abs(pingPh - 0.375) < 0.01;
                std::cout << "verlauf timetable: phase at beat 2 (loop) " << loopPh << ", at beat 6 (there and back) "
                          << pingPh << (ok ? "  ok" : "  FAIL") << std::endl;
            }
            // the host's clock: its song position (also standing still), else the own clock
            {
                struct FakeHead : juce::AudioPlayHead
                {
                    juce::Optional<PositionInfo> getPosition() const override
                    {
                        PositionInfo p;
                        if (hasPpq)
                            p.setPpqPosition(ppq);
                        p.setBpm(120.0);
                        p.setIsPlaying(playing);
                        return p;
                    }
                    double ppq = 4.0;
                    bool playing = false, hasPpq = true;
                } head;
                S.lanes[0].armed = false;
                S.lanes[0].pts = la.pts; // (without what the hand recorded)
                S.clock = 0;
                proc->autoPublish();
                proc->autoPlay(false);
                proc->setPlayHead(&head);
                block();
                block();
                const float stopped = proc->getAutomatedNorm(air);
                const bool hostNow = proc->isAutoHostClock(), stillNow = !proc->isAutoMoving();
                head.playing = true;
                head.ppq = 6.0;
                block();
                const float playing = proc->getAutomatedNorm(air);
                const bool moving = proc->isAutoMoving();
                head.hasPpq = false;
                head.playing = false;
                proc->autoSeek(2.0);
                block();
                const bool fallback = !proc->isAutoHostClock() && std::abs(proc->getAutoNow() - 2.0) < 1e-6;
                proc->setPlayHead(nullptr);
                const bool ok = std::abs(stopped - 0.5f) < 0.01f && hostNow && stillNow &&
                                std::abs(playing - 0.65f) < 0.01f && moving && fallback;
                std::cout << "verlauf host clock: at ppq 4 (stopped) " << stopped << ", ppq 6 (playing) "
                          << playing << ", no position -> own clock " << fallback << (ok ? "  ok" : "  FAIL")
                          << std::endl;
                S.clock = 1;
                proc->autoPublish();
            }
            // an LFO routed to the automated parameter swings around the curve, not the hand
            {
                airP->setValueNotifyingHost(0.95f);
                proc->setRoute(19, srcLfo1, kGlobalTargetBase + air);
                proc->apvts.getParameter("mod20Amt")->setValueNotifyingHost(
                    proc->apvts.getParameter("mod20Amt")->convertTo0to1(0.2f));
                proc->autoPlay(false);
                proc->autoSeek(4.0);
                float lo = 1.0f, hi = 0.0f;
                for (int i = 0; i < nb * 3; ++i)
                {
                    block();
                    const float n = proc->getModulatedNorm(air);
                    lo = juce::jmin(lo, n);
                    hi = juce::jmax(hi, n);
                }
                proc->setRoute(19, -1, -1);
                proc->apvts.getParameter("mod20Amt")->setValueNotifyingHost(
                    proc->apvts.getParameter("mod20Amt")->convertTo0to1(0.0f));
                airP->setValueNotifyingHost(airP->getDefaultValue());
                const bool ok = hi - lo > 0.2f && lo > 0.25f && hi < 0.75f;
                std::cout << "verlauf + LFO: range " << lo << " .. " << hi << " around the curve's 0.5"
                          << (ok ? "  ok" : "  FAIL") << std::endl;
            }
            // a lane pulls the only stop while a key is held: silent before, sound after
            {
                std::array<float, kNumStops> stopsBefore{};
                for (int s = 0; s < kNumStops; ++s)
                {
                    auto *sp = proc->apvts.getParameter(RysumProcessor::stopParamId(s));
                    stopsBefore[(size_t)s] = sp->getValue();
                    sp->setValueNotifyingHost(0.0f);
                }
                S.lanes.resize(2); // air, stop2 (0 until beat 2, then 1)
                proc->autoPublish();
                proc->autoSeek(0.0);
                proc->autoPlay(true);
                double before = 0.0, after = 0.0;
                juce::MidiBuffer on;
                on.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                abuf.clear();
                proc->processBlock(abuf, on);
                for (int i = 0; i < nb * 3; ++i)
                {
                    block();
                    const double now = proc->getAutoNow();
                    const double e = abuf.getRMSLevel(0, 0, abuf.getNumSamples());
                    if (now > 1.0 && now < 1.9)
                        before = juce::jmax(before, e);
                    if (now > 2.5)
                        after = juce::jmax(after, e);
                }
                juce::MidiBuffer off;
                off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
                abuf.clear();
                proc->processBlock(abuf, off);
                proc->autoPlay(false);
                for (int s = 0; s < kNumStops; ++s)
                    proc->apvts.getParameter(RysumProcessor::stopParamId(s))
                        ->setValueNotifyingHost(stopsBefore[(size_t)s]);
                std::cout << "verlauf pulls a stop: rms before " << before << ", after " << after
                          << ((after > 1e-4 && after > before * 8.0) ? "  ok" : "  FAIL") << std::endl;
            }
            // saved with the project, and loaded back
            juce::MemoryBlock mb;
            proc->getStateInformation(mb);
            const auto xml = juce::AudioProcessor::getXmlFromBinary(mb.getData(), (int)mb.getSize());
            const bool saved = xml != nullptr && xml->toString().contains("VERLAUF") &&
                               xml->toString().contains("stop2");
            const auto lanesSaved = S.lanes.size();
            const auto ptsSaved = S.lanes[0].pts.size();
            S = AutoSet();
            proc->setStateInformation(mb.getData(), (int)mb.getSize());
            const bool loaded = S.lanes.size() == lanesSaved && S.lanes[1].paramId == "stop2" &&
                                S.lanes[0].pts.size() == ptsSaved && S.clock == 1;
            std::cout << "verlauf saved with the project and loaded back: " << ((saved && loaded) ? "ok" : "FAIL")
                      << std::endl;
            proc->autoPlay(false);
            proc->autoSeek(0.0);
            airP->setValueNotifyingHost(airP->getDefaultValue());
            S = AutoSet();
            proc->autoPublish();
            block();
            block();
            std::cout << "verlauf removed -> NaN: "
                      << (std::isnan(proc->getAutomatedNorm(air)) && std::isnan(proc->getModulatedNorm(air))
                              ? "ok"
                              : "FAIL")
                      << std::endl;
        }

        // MIDI learn: a knob, a range, a button, and a learned CC wins over the fixed map
        {
            for (int i = 0; i < RysumProcessor::kNumMidiMaps; ++i)
                proc->clearMidiMap(i);
            auto P = [&](const char *id) { return proc->apvts.getParameter(id); };
            juce::AudioBuffer<float> st(2, 512);
            auto cc = [&](int ch, int num, int val)
            {
                juce::MidiBuffer mb;
                mb.addEvent(juce::MidiMessage::controllerEvent(ch, num, val), 10);
                st.clear(), proc->processBlock(st, mb);
                juce::MessageManager::getInstance()->runDispatchLoopUntil(40);
            };
            const int knob = proc->learnMidiFor(proc->getParamIndex("swind0"));
            const bool waiting = proc->getLearningSlot() == knob;
            cc(2, 21, 64);
            const auto m = proc->getMidiMap(knob);
            const bool learned = m.cc == 21 && m.channel == 2 && proc->getLearningSlot() < 0;
            const bool follows = std::abs(P("swind0")->getValue() - 64.0f / 127.0f) < 0.002f;
            auto r = m;
            r.lo = 0.2f;
            r.hi = 0.8f;
            proc->setMidiMap(knob, r);
            cc(2, 21, 127);
            const float top = P("swind0")->getValue();
            cc(2, 21, 0);
            const float bottom = P("swind0")->getValue();
            cc(3, 21, 127);
            const bool otherChannel = std::abs(P("swind0")->getValue() - bottom) < 1e-4f;
            std::cout << "MIDI learn knob: waiting " << waiting << ", learned CC 21 ch 2 "
                      << learned << ", follows " << follows << ", range " << bottom << ".." << top
                      << ", other channel ignored " << otherChannel
                      << ((waiting && learned && follows && std::abs(top - 0.8f) < 0.002f &&
                           std::abs(bottom - 0.2f) < 0.002f && otherChannel)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;

            P("tremOn")->setValueNotifyingHost(0.0f);
            const int button = proc->learnMidiFor(proc->getParamIndex("tremOn"));
            cc(1, 80, 127); // the learning press itself does not switch
            const bool learnNoFlip =
                P("tremOn")->getValue() < 0.5f && proc->getMidiMap(button).toggle;
            cc(1, 80, 0);
            cc(1, 80, 127);
            const bool on = P("tremOn")->getValue() > 0.5f;
            cc(1, 80, 0);
            const bool stays = P("tremOn")->getValue() > 0.5f;
            cc(1, 80, 127);
            const bool off = P("tremOn")->getValue() < 0.5f;
            cc(1, 80, 0);
            std::cout << "MIDI learn button: " << learnNoFlip << on << stays << off
                      << ((learnNoFlip && on && stays && off) ? "  ok" : "  FAIL") << std::endl;

            P("tremDepth")->setValueNotifyingHost(0.0f);
            cc(1, 1, 64);
            const bool wheel = std::abs(P("tremDepth")->getValue() - 64.0f / 127.0f) < 0.01f; // (the fixed map)
            P("tremDepth")->setValueNotifyingHost(0.0f);
            const int over = proc->learnMidiFor(proc->getParamIndex("click"));
            cc(1, 1, 100);
            cc(1, 1, 127);
            const bool clickMoved = std::abs(P("click")->getValue() - 1.0f) < 0.002f,
                       tremStill = P("tremDepth")->getValue() < 0.001f;
            std::cout << "learned CC 1 replaces the fixed map: " << wheel << clickMoved << tremStill
                      << ((wheel && clickMoved && tremStill) ? "  ok" : "  FAIL") << std::endl;
            P("tremDepth")->setValueNotifyingHost(P("tremDepth")->getDefaultValue());
            proc->clearMidiMap(over);
            P("click")->setValueNotifyingHost(P("click")->getDefaultValue());
            P("tremOn")->setValueNotifyingHost(0.0f);

            juce::MemoryBlock mbm;
            proc->getStateInformation(mbm);
            const auto xml = proc->getXmlFromBinary(mbm.getData(), (int)mbm.getSize())->toString();
            for (int i = 0; i < 8; ++i)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(
                    100); // saved as the default for new instances
            const auto saved = RysumProcessor::midiMapFile().loadFileAsString();
            std::cout << "MIDI assignments in the state " << xml.contains("swind0")
                      << ", saved for new instances " << saved.contains("tremOn")
                      << ((xml.contains("swind0") && saved.contains("tremOn")) ? "  ok" : "  FAIL")
                      << std::endl;
            {
                // (on the heap: a processor is close to a megabyte, more than this function's stack can spare)
                const auto freshOwner = std::make_unique<RysumProcessor>();
                auto &fresh = *freshOwner;
                const bool inherits =
                    fresh.getMidiMap(knob).cc == 21 &&
                    fresh.getMidiMap(button).param == fresh.getParamIndex("tremOn");
                std::cout << "a new instance starts with them: " << (inherits ? "ok" : "FAIL")
                          << std::endl;
            }
            proc->learnMidiFor(
                proc->getParamIndex("simTail")); // shows "bewegen ..." in the snapshot
        }

        // free tuning: a Scala file (kept in the state), MIDI Tuning Standard SysEx (as Hexatone
        // sends it)
        {
            auto P = [&](const char *id) { return proc->apvts.getParameter(id); };
            const auto scl = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                 .getChildFile("rysum_test_19edo.scl");
            juce::String txt("! 19-EDO\n19 equal\n 19\n");
            for (int i = 1; i <= 19; ++i)
                txt << juce::String(1200.0 * i / 19.0, 4) << "\n";
            scl.replaceWithText(txt);
            const bool loaded = proc->loadTuningFile(scl);
            const int t = juce::roundToInt(proc->apvts.getRawParameterValue("temperament")->load());
            const bool free = proc->readParams().notes != nullptr;
            juce::MemoryBlock mb;
            proc->getStateInformation(mb);
            const bool inState = proc->getXmlFromBinary(mb.getData(), (int)mb.getSize())
                                     ->toString()
                                     .contains("19 equal");
            std::cout << "scala file: loaded " << loaded << ", tuning " << t << ", free notes "
                      << free << ", in the state " << inState << " ("
                      << proc->getTuningStatus().upToFirstOccurrenceOf("\n", false, false) << ")"
                      << ((loaded && t == RysumProcessor::kScalaTuning && free && inState)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;

            // MTS: without a master, a real-time single-note tuning change SysEx retunes note 69 to
            // b-flat (466.16 Hz)
            proc->loadPatch(RysumProcessor::getPatchFolder().getChildFile(
                "01 Init.rysum")); // a clean sound (earlier tests leave all sorts)
            P("temperament")
                ->setValueNotifyingHost(
                    P("temperament")->convertTo0to1((float)RysumProcessor::kMtsTuning));
            juce::AudioBuffer<float> st(2, 512);
            const juce::uint8 sx[]{0xF0, 0x7F, 0x7F, 0x08, 0x02, 0x00,
                                   0x01, 69,   70,   0x00, 0x00, 0xF7};
            for (auto *id : {"stop1", "stop2", "stop6"})
                P(id)->setValueNotifyingHost(0.0f);
            for (auto *id : {"click", "releaseClick", "wind", "irWet"})
                P(id)->setValueNotifyingHost(0.0f);
            for (int r = 0; r < rysum::kNumRoutes; ++r)
                proc->clearRoute(r); // earlier tests modulate the wind (pitch gusts)
            P("output")->setValueNotifyingHost(0.0f);
            {
                juce::MidiBuffer m;
                m.addEvent(juce::MidiMessage(sx, (int)sizeof(sx)), 0);
                st.clear(), proc->processBlock(st, m);
            }
            const auto status = proc->getTuningStatus();
            std::vector<float> rec;
            for (int b = 0; b < 140; ++b)
            {
                juce::MidiBuffer m;
                if (b == 0)
                    m.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)100), 0);
                if (b == 139)
                    m.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
                st.clear(), proc->processBlock(st, m);
                if (b >= 60)
                    for (int i = 0; i < 512; ++i)
                        rec.push_back(st.getSample(0, i));
            }
            const double sr = proc->getSampleRate() > 0 ? proc->getSampleRate() : 48000.0;
            auto ac = [&](int lag)
            {
                double s2 = 0;
                for (size_t i = 0; i + (size_t)lag < rec.size(); ++i)
                    s2 += (double)rec[i] * rec[i + (size_t)lag];
                return s2;
            };
            int best = 0;
            double bv = -1e18;
            for (int lag = (int)(sr / 520.0); lag <= (int)(sr / 420.0); ++lag)
            {
                const double v = ac(lag);
                if (v > bv)
                {
                    bv = v;
                    best = lag;
                }
            }
            const double y0 = ac(best - 1), y1 = ac(best), y2 = ac(best + 1);
            const double hz = sr / (best + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2));
            const double err = 1200.0 * std::log2(hz / 466.1638);
            std::cout << "MTS SysEx: " << status << "; note 69 sounds at " << hz << " Hz (" << err
                      << " ct from 466.16)"
                      << ((status == "MIDI Tuning (MTS-ESP) empfangen" && std::abs(err) < 6.0)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            for (auto *id : {"stop1", "stop2", "stop6"})
                P(id)->setValueNotifyingHost(1.0f);
            P("temperament")->setValueNotifyingHost(P("temperament")->convertTo0to1(0.0f));
        }

        // drawn trajectory (Trompete): kept in the state, the engine follows it; ellipse settings
        // for the picture
        {
            auto setP = [&](const juce::String &id, float v)
            {
                auto *a = proc->apvts.getParameter(id);
                a->setValueNotifyingHost(a->convertTo0to1(v));
            };
            std::vector<RysumProcessor::DrawnPath::Pt> pts;
            for (int i = 0; i < 120; ++i)
            {
                const float t = (float)i / 119.0f;
                pts.push_back({160.0f * std::sin(6.283f * t), 30.0f + 25.0f * std::sin(12.566f * t),
                               2.0f * t * t}); // a figure eight, drawn faster at the end
            }
            proc->setDrawnPath(6, pts);
            setP(RysumProcessor::motionParamId(6), (float)rysum::Motion::Drawn);
            setP(RysumProcessor::rateParamId(6), 0.05f);
            setP(RysumProcessor::ellipseParamId(6), 0.5f);
            setP(RysumProcessor::ellDirParamId(6), 45.0f);
            setP(RysumProcessor::ellFormParamId(6), 1.0f);
            const auto prm = proc->readParams();
            const auto pos = proc->engine.currentPosition(6, 0, prm);
            juce::MemoryBlock mb;
            proc->getStateInformation(mb);
            proc->setDrawnPath(6, {});
            proc->setStateInformation(mb.getData(), (int)mb.getSize());
            const auto &back = proc->getDrawnPath(6);
            std::cout << "drawn path: " << back.points.size()
                      << " points after the state round trip, pipe 0 at az " << pos.az << " el "
                      << pos.el
                      << ((back.points.size() == 120 &&
                           std::abs(back.points[60].az - pts[60].az) < 0.01f &&
                           proc->engine.getPath(6).n > 100)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
        }

        editor.reset(dynamic_cast<RysumEditor *>(proc->createEditor()));
        if (std::getenv("RYSUM_D2D_BENCH") != nullptr)
        {
            // a real window at full-HD size (the interface 1.5x, as in full screen): how many whole
            // repaints per second each renderer manages per page, and what leaving out single
            // drawing effects gains
            editor->setSize(1920, 1080);
            editor->addToDesktop(juce::ComponentPeer::windowAppearsOnTaskbar);
            editor->setTopLeftPosition(
                juce::SystemStats::getEnvironmentVariable("RYSUM_BENCH_X", "0").getIntValue(), 0);
            editor->setVisible(true);
            auto *c = dynamic_cast<RysumContent *>(editor->getChildComponent(0));
            auto *peer = editor->getPeer();
            if (c == nullptr || peer == nullptr)
            {
                std::cout << "BENCH: no window" << std::endl;
                std::_Exit(1);
            }
            const auto engines = peer->getAvailableRenderingEngines();
            auto measure = [&](int view, int skip, const juce::String &label)
            {
                rysum::ui::dbg::skip = skip;
                c->showView(view);
                auto spin = [&](double ms)
                {
                    const double end = juce::Time::getMillisecondCounterHiRes() + ms;
                    while (juce::Time::getMillisecondCounterHiRes() < end)
                    {
                        editor->repaint();
                        c->tick();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
                    }
                };
                spin(400);
                const int p0 = c->paintsDone;
                const double t0 = juce::Time::getMillisecondCounterHiRes();
                spin(1500);
                const double fps = (c->paintsDone - p0) /
                                   ((juce::Time::getMillisecondCounterHiRes() - t0) * 0.001);
                std::cout << "BENCH " << engines[peer->getCurrentRenderingEngine()] << "  " << label
                          << ": " << fps << " repaints/s" << std::endl;
            };
            const char *names[]{"Spieltisch", "Raum", "Saal", "Klang",  "Effekte",
                                "Modulation", "",     "",     "Begehen"};
            {
                // as in the app: audio running in real time (a held chord), repaints only from the
                // interface's own timers
                std::atomic<bool> audioRun{true};
                std::thread audio(
                    [&]
                    {
                        juce::AudioBuffer<float> b(16, 512);
                        bool first = true;
                        double next = juce::Time::getMillisecondCounterHiRes();
                        while (audioRun.load())
                        {
                            juce::MidiBuffer mb;
                            if (first)
                            {
                                for (int n : {48, 55, 60, 64, 67})
                                    mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100),
                                                0);
                                first = false;
                            }
                            b.clear();
                            proc->processBlock(b, mb);
                            next += 512.0 / 48.0;
                            const double wait = next - juce::Time::getMillisecondCounterHiRes();
                            if (wait > 0)
                                std::this_thread::sleep_for(
                                    std::chrono::microseconds((int)(wait * 1000.0)));
                        }
                    });
                for (int e = 0; e < engines.size(); ++e)
                {
                    peer->setCurrentRenderingEngine(e);
                    for (int v : {0, 5, 8})
                    {
                        c->showView(v);
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(600);
                        const int p0 = c->paintsDone;
                        const double t0 = juce::Time::getMillisecondCounterHiRes();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(2000);
                        const double fps =
                            (c->paintsDone - p0) /
                            ((juce::Time::getMillisecondCounterHiRes() - t0) * 0.001);
                        std::cout << "BENCH natural, audio running, " << engines[e] << "  "
                                  << names[v] << ": " << fps << " paints/s" << std::endl;
                    }
                }
                // the full-screen window (kiosk mode), as F11 opens it
                if (c->onToggleFullscreen)
                    c->onToggleFullscreen();
                juce::MessageManager::getInstance()->runDispatchLoopUntil(800);
                if (auto *fp = c->getPeer())
                {
                    const auto fe = fp->getAvailableRenderingEngines();
                    for (int e = 0; e < fe.size(); ++e)
                    {
                        fp->setCurrentRenderingEngine(e);
                        for (int v : {0, 5, 8})
                        {
                            c->showView(v);
                            juce::MessageManager::getInstance()->runDispatchLoopUntil(600);
                            const int p0 = c->paintsDone;
                            const double t0 = juce::Time::getMillisecondCounterHiRes();
                            juce::MessageManager::getInstance()->runDispatchLoopUntil(2000);
                            const double fps =
                                (c->paintsDone - p0) /
                                ((juce::Time::getMillisecondCounterHiRes() - t0) * 0.001);
                            std::cout << "BENCH full screen, audio running, " << fe[e] << "  "
                                      << names[v] << ": " << fps << " paints/s   (screen "
                                      << fp->getBounds().getWidth() << " x "
                                      << fp->getBounds().getHeight() << ", scale "
                                      << fp->getPlatformScaleFactor() << ")" << std::endl;
                        }
                    }
                    fp->setCurrentRenderingEngine(
                        fe.indexOf("Direct2D") >= 0 ? fe.indexOf("Direct2D") : 0);
                }
                if (c->onToggleFullscreen)
                    c->onToggleFullscreen();
                juce::MessageManager::getInstance()->runDispatchLoopUntil(800);
                audioRun = false;
                audio.join();
                for (int e = 0; e < engines.size(); ++e)
                {
                    peer->setCurrentRenderingEngine(e);
                    for (int v : {0, 5})
                    {
                        c->showView(v);
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(600);
                        const int p0 = c->paintsDone;
                        const double t0 = juce::Time::getMillisecondCounterHiRes();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(2000);
                        const double fps =
                            (c->paintsDone - p0) /
                            ((juce::Time::getMillisecondCounterHiRes() - t0) * 0.001);
                        std::cout << "BENCH natural, no audio, " << engines[e] << "  " << names[v]
                                  << ": " << fps << " paints/s" << std::endl;
                    }
                }
            }
            for (int e = 0; e < engines.size(); ++e)
            {
                peer->setCurrentRenderingEngine(e);
                for (int v : {0, 1, 2, 3, 4, 5, 8})
                    measure(v, 0, names[v]);
            }
            peer->setCurrentRenderingEngine(
                engines.indexOf("Direct2D") >= 0 ? engines.indexOf("Direct2D") : 0);
            namespace D = rysum::ui::dbg;
            for (int v : {0, 5})
            {
                measure(v, D::skipOverlay, juce::String(names[v]) + " without the overlay");
                measure(v, D::skipCover, juce::String(names[v]) + " without photos (drawCover)");
                measure(v, D::skipGrain, juce::String(names[v]) + " without grain tiles");
                measure(v, D::skipClipPath, juce::String(names[v]) + " without round clips");
                measure(v, D::skipTranslucent, juce::String(names[v]) + " without the faint wall");
                measure(v, 31, juce::String(names[v]) + " without all of these");
            }
            std::cout.flush();
            std::_Exit(0);
        }
        editor->setSize(1280, 720);
        auto *content = editor->getChildComponent(0);
        auto shoot = [&](int view, const juce::String &name)
        {
            if (auto *c = dynamic_cast<RysumContent *>(content))
            {
                c->showView(view);
                c->tick();
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil(
                120); // slider timers (modulation, MIDI tags)
            auto img = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
            if (std::getenv("RYSUM_UI_AUDIT") != nullptr)
            {
                static std::set<std::string> seen;
                static int found = 0;
                auditLayout(editor.get(), name, seen, found);
            }
            juce::PNGImageFormat png;
            auto f = outDir.getChildFile(name);
            f.deleteFile();
            juce::FileOutputStream os(f);
            png.writeImageToStream(img, os);
            std::cout << "wrote " << f.getFullPathName() << std::endl;
        };
        shoot(0, "ui_spieltisch.png");
        {
            // the spatial degradation tab and the grain cloud tab (found by their button text)
            std::function<juce::Button *(juce::Component *, const juce::String &)> findButton =
                [&](juce::Component *c, const juce::String &t) -> juce::Button *
            {
                if (!c->isVisible())
                    return nullptr;
                if (auto *b = dynamic_cast<juce::TextButton *>(c))
                    if (b->getButtonText() == t || b->getButtonText() == rysum::tr(t))
                        return b;
                for (auto *ch : c->getChildren())
                    if (auto *f = findButton(ch, t))
                        return f;
                return nullptr;
            };
            auto setN = [&](const juce::String &id, float v)
            {
                if (auto *prm = proc->apvts.getParameter(id))
                    prm->setValueNotifyingHost(prm->convertTo0to1(v));
            };
            setN("spcErode", 0.35f);
            setN("spcGrid", 0.4f);
            setN("spcDrops", 0.2f);
            if (auto *c = dynamic_cast<RysumContent *>(content))
            {
                c->showView(0);
                c->tick();
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            std::function<juce::Component *(juce::Component *, bool)> findView =
                [&](juce::Component *c, bool console) -> juce::Component *
            {
                if (console ? dynamic_cast<rysum::ui::ConsoleView *>(c) != nullptr
                            : dynamic_cast<rysum::ui::SpaceView *>(c) != nullptr)
                    return c;
                for (auto *ch : c->getChildren())
                    if (auto *f = findView(ch, console))
                        return f;
                return nullptr;
            };
            // the buttons of the Spieltisch must not cover one another ("pro Pfeife" / "Summe" used
            // to lie over the Glitch tab)
            if (auto *cv = findView(content, true))
            {
                bool clear = true;
                for (auto *a : cv->getChildren())
                    for (auto *b : cv->getChildren())
                        if (a != b && a->isVisible() && b->isVisible() &&
                            dynamic_cast<juce::TextButton *>(a) != nullptr &&
                            dynamic_cast<juce::TextButton *>(b) != nullptr &&
                            a->getBounds().intersects(b->getBounds()))
                            clear = false;
                std::cout << "Spieltisch buttons do not overlap: " << (clear ? "ok" : "FAIL")
                          << std::endl;
            }
            if (auto *b =
                    findView(content, true) ? findButton(findView(content, true), "Raum") : nullptr)
                b->triggerClick();
            else
                std::cout << "Raum tab button not found  FAIL" << std::endl;
            juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
            shoot(0, "ui_spieltisch_raumverfall.png");
            // the Raumglitch window: its button on the Raum tab; a click on a channel picks it, on a row's number
            // the whole order; the mask goes into the patch and comes back
            {
                bool btn = false;
                if (auto *cv = findView(content, true))
                    if (auto *b = findButton(cv, "Raumglitch"))
                        btn = b->isVisible() && b->getWidth() > 40;
                rysum::ui::SpaceGlitchPanel panel(*proc);
                panel.setSize(panel.getWidth(), panel.getHeight());
                const uint64_t before = proc->spaceGlitchMask.load();
                auto click = [&](juce::Point<float> at)
                {
                    auto &src = juce::Desktop::getInstance().getMainMouseSource();
                    const auto now = juce::Time::getCurrentTime();
                    juce::MouseEvent e(src, at, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &panel, &panel, now, at, now,
                                       1, false);
                    panel.mouseDown(e);
                };
                click(panel.cellBounds(5).getCentre());
                const uint64_t after = proc->spaceGlitchMask.load();
                const bool ord0Before = proc->apvts.getRawParameterValue("spcGlOrd0")->load() > 0.5f;
                click(panel.orderLabelBounds(0).getCentre());
                const bool ord0After = proc->apvts.getRawParameterValue("spcGlOrd0")->load() > 0.5f;
                // the saved state keeps the mask (as a host saves and restores the plugin)
                juce::MemoryBlock saved;
                proc->getStateInformation(saved);
                proc->spaceGlitchMask.store(~(uint64_t)0);
                proc->setStateInformation(saved.getData(), (int)saved.getSize());
                juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
                const uint64_t restored = proc->spaceGlitchMask.load();
                auto img = panel.createComponentSnapshot(panel.getLocalBounds(), true, 1.0f);
                {
                    juce::PNGImageFormat png;
                    auto f = outDir.getChildFile("ui_raumglitch.png");
                    f.deleteFile();
                    juce::FileOutputStream os(f);
                    png.writeImageToStream(img, os);
                }
                const bool ok = btn && before == ~(uint64_t)0 && after == (before & ~((uint64_t)1 << 5)) && !ord0Before &&
                                ord0After && restored == after;
                std::cout << "Raumglitch window: button " << (btn ? "yes" : "no") << ", channel 5 off "
                          << ((after >> 5) & 1u ? "no" : "yes") << ", order 0 on " << (ord0After ? "yes" : "no")
                          << ", mask through the patch " << (restored == after ? "yes" : "no") << (ok ? "  ok" : "  FAIL")
                          << std::endl;
                proc->spaceGlitchMask.store(~(uint64_t)0);
                setN("spcGlOrd0", 0.0f);
            }
            if (auto *b = findView(content, true) ? findButton(findView(content, true), "Glitch")
                                                  : nullptr)
                b->triggerClick();
            else
                std::cout << "Glitch tab button not found  FAIL" << std::endl;
            if (auto *b = findView(content, true) ? findButton(findView(content, true), "Resonanz")
                                                  : nullptr)
                b->triggerClick();
            else
                std::cout << "Resonanz tab button not found  FAIL" << std::endl;
            setN("degStutter", 0.4f);
            setN("clickRes", 0.6f);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
            shoot(0, "ui_spieltisch_glitch_resonanz.png");
            setN("degStutter", 0.0f);
            setN("clickRes", 0.0f);
            if (auto *b = findView(content, true) ? findButton(findView(content, true), "Arpeggio") : nullptr)
            {
                b->triggerClick();
                juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
                shoot(0, "ui_spieltisch_arpeggio.png");
            }
            else
                std::cout << "Arpeggio tab button not found  FAIL" << std::endl;
            // the arpeggiators' tab: Gedackt on arpeggiator 1, Mixtur and Trompete on 2 (up and down, 90 BPM,
            // 3 of 8), arpeggiator 1 shown. Then through the processor: a chord held with Gedackt, Octave 4'
            // and Mixtur pulled - arpeggiator 1 strikes only Gedackt, 2 only Mixtur, the keys only Octave 4'
            if (auto *b = findView(content, true) ? findButton(findView(content, true), "Arp 1-3") : nullptr)
            {
                setN("stopLane1", 1.0f);
                setN("stopLane5", 2.0f);
                setN("stopLane6", 2.0f);
                setN("lane1Arp", 1.0f);
                setN("lane2Arp", 3.0f);
                setN("lane2Bpm", 90.0f);
                setN("lane2Hits", 3.0f);
                setN("lane2Len", 8.0f);
                b->triggerClick();
                juce::MessageManager::getInstance()->runDispatchLoopUntil(150);
                shoot(0, "ui_spieltisch_arpeggiatoren.png");
                {
                    std::array<float, rysum::kNumStops> was{};
                    for (int s = 0; s < rysum::kNumStops; ++s)
                    {
                        was[(size_t)s] = proc->apvts.getRawParameterValue(RysumProcessor::stopParamId(s))->load();
                        setN(RysumProcessor::stopParamId(s), s == 1 || s == 2 || s == 5 ? 1.0f : 0.0f);
                    }
                    juce::AudioBuffer<float> buf(proc->getTotalNumOutputChannels(), 512);
                    auto run = [&](std::initializer_list<juce::MidiMessage> ms)
                    {
                        juce::MidiBuffer mb;
                        for (const auto &m : ms)
                            mb.addEvent(m, 0);
                        buf.clear();
                        proc->processBlock(buf, mb);
                    };
                    run({juce::MidiMessage::noteOn(1, 48, (juce::uint8)100), juce::MidiMessage::noteOn(1, 55, (juce::uint8)100)});
                    run({});
                    const int g1 = proc->engine.laneVoicesForTest(1, 1), m2 = proc->engine.laneVoicesForTest(2, 5),
                              k4 = proc->engine.laneVoicesForTest(0, 2);
                    const int stray = proc->engine.laneVoicesForTest(0, 1) + proc->engine.laneVoicesForTest(0, 5) +
                                      proc->engine.laneVoicesForTest(1, 2) + proc->engine.laneVoicesForTest(2, 2);
                    run({juce::MidiMessage::noteOff(1, 48), juce::MidiMessage::noteOff(1, 55)});
                    for (int i = 0; i < 20; ++i)
                        run({});
                    int left = 0;
                    for (int l = 0; l <= 3; ++l)
                        for (int s = 0; s < rysum::kNumStops; ++s)
                            left += proc->engine.laneVoicesForTest(l, s);
                    std::cout << "arpeggiators in the processor: Gedackt by 1 " << g1 << ", Mixtur by 2 " << m2
                              << ", Octave 4' by the keys " << k4 << ", stray " << stray << ", left " << left
                              << (g1 == 1 && m2 >= 1 && k4 == 2 && stray == 0 && left == 0 ? "  ok" : "  FAIL") << std::endl;
                    for (int s = 0; s < rysum::kNumStops; ++s)
                        setN(RysumProcessor::stopParamId(s), was[(size_t)s]);
                }
                for (auto *id : {"stopLane1", "stopLane3", "stopLane5", "stopLane6", "lane1Arp", "lane2Arp", "lane2Bpm", "lane2Hits",
                                 "lane2Len"})
                    if (auto *prm = proc->apvts.getParameter(id))
                        prm->setValueNotifyingHost(prm->getDefaultValue());
            }
            else
                std::cout << "Arp 1-3 tab button not found  FAIL" << std::endl;
            {
                // the arrangement as parameters: one moved from outside (MIDI, the Verlauf) rebuilds the layout,
                // the layout changed on the page moves the parameters
                const auto keepL = proc->layouts;
                std::vector<float> start;
                for (auto *q : proc->getParameters())
                    start.push_back(q->getValue());
                setN("layWidth0", 200.0f);
                setN("layCentre0", 40.0f);
                proc->syncLayouts();
                const bool p2l = std::abs(proc->layouts[0].width - 200.0f) < 0.5f &&
                                 std::abs(proc->layouts[0].center - 40.0f) < 0.5f;
                proc->layouts[0].elevation = 33.0f;
                proc->layouts[0].distance = 12.0f;
                proc->syncLayouts();
                auto raw = [&](const char *id) { return proc->apvts.getRawParameterValue(id)->load(); };
                const bool l2p = std::abs(raw("layElev0") - 33.0f) < 0.5f && std::abs(raw("layDist0") - 12.0f) < 0.05f &&
                                 std::abs(raw("layWidth0") - 200.0f) < 0.5f;
                std::cout << "arrangement parameters: width/centre set from outside -> layout " << proc->layouts[0].width
                          << " / " << proc->layouts[0].center << "; height/distance on the page -> parameters "
                          << raw("layElev0") << " / " << raw("layDist0") << (p2l && l2p ? "  ok" : "  FAIL") << std::endl;
                {
                    // the width modulated (the mod wheel): the views (Raum page, 3D view) draw the pipes where the
                    // engine sounds them - not where the slider alone would have them
                    juce::AudioBuffer<float> buf(proc->getTotalNumOutputChannels(), 512);
                    auto run = [&](std::initializer_list<juce::MidiMessage> ms)
                    {
                        juce::MidiBuffer mb;
                        for (const auto &m : ms)
                            mb.addEvent(m, 0);
                        buf.clear();
                        proc->processBlock(buf, mb);
                    };
                    for (int i = 0; i < 4; ++i)
                        run({});
                    // (the pipe farthest from the centre, 40 deg: it moves the most)
                    int far = 0;
                    {
                        const auto pp = proc->readParams();
                        for (int k = 1; k < rysum::kNumKeys; ++k)
                            if (std::abs(rysum::wrapAz(proc->engine.displayPosition(0, k, pp).az - 40.0f)) >
                                std::abs(rysum::wrapAz(proc->engine.displayPosition(0, far, pp).az - 40.0f)))
                                far = k;
                    }
                    auto shown = [&] { return proc->engine.displayPosition(0, far, proc->readParams()).az; };
                    const float az0 = shown();
                    const int wIdx = proc->getParamIndex("layWidth0");
                    const int r = proc->addRoute(rysum::srcModWheel, rysum::kGlobalTargetBase + proc->getParamIndex("layWidth0"), -0.3f);
                    run({juce::MidiMessage::controllerEvent(1, 1, 127)});
                    for (int i = 0; i < 4; ++i)
                        run({});
                    const float az1 = shown();
                    // the width the modulation gives it now: the pipe's offset from the centre scales with it
                    const float wNow = proc->getParamAt(wIdx)->convertFrom0to1(proc->getModulatedNorm(wIdx));
                    const float want = rysum::wrapAz(az0 - 40.0f) * wNow / 200.0f;
                    run({juce::MidiMessage::controllerEvent(1, 1, 0)});
                    for (int i = 0; i < 4; ++i)
                        run({});
                    const float az2 = shown();
                    if (r >= 0)
                        proc->clearRoute(r);
                    for (int i = 0; i < 4; ++i)
                        run({});
                    std::cout << "arrangement width modulated (200 -> " << wNow << " deg): pipe " << far << " shown at " << az0
                              << " -> " << az1 << " (wheel up, want " << 40.0f + want << ") -> " << az2 << " (down)"
                              << (r >= 0 && std::abs(rysum::wrapAz(az0 - 40.0f)) > 30.0f &&
                                          std::abs(rysum::wrapAz(az1 - 40.0f) - want) < 0.5f && std::abs(rysum::wrapAz(az2 - az0)) < 0.5f
                                      ? "  ok"
                                      : "  FAIL")
                              << std::endl;
                }
                // "fuer alle Register": stop 3's arrangement and motion on every stop
                proc->layouts[3] = {2, 77.0f, -50.0f, 12.0f, 5.0f, 9.0f};
                proc->applyLayout(3);
                setN("motion3", 2.0f);
                proc->layoutForAll(3);
                bool all = true;
                for (int s = 0; s < rysum::kNumStops; ++s)
                {
                    const auto &L = proc->layouts[(size_t)s];
                    all = all && L.type == 2 && L.width == 77.0f && L.center == -50.0f && L.elevation == 12.0f &&
                          L.spread == 5.0f && L.distance == 9.0f &&
                          std::abs(raw(("motion" + juce::String(s)).toRawUTF8()) - 2.0f) < 0.01f &&
                          std::abs(raw(("layWidth" + juce::String(s)).toRawUTF8()) - 77.0f) < 0.5f;
                }
                std::cout << "one stop's arrangement for all stops" << (all ? "  ok" : "  FAIL") << std::endl;
                // the dice, "Alles": every group and the arrangements, arpeggios and tempo; never the volume,
                // the output or the VR effects
                std::vector<float> before;
                const auto &ps = proc->getParameters();
                for (auto *q : ps)
                    before.push_back(q->getValue());
                proc->dice(true, true);
                int lay = 0, lanes = 0, groups = 0, kept = 0;
                for (int i = 0; i < ps.size(); ++i)
                {
                    auto *rp = dynamic_cast<juce::RangedAudioParameter *>(ps[i]);
                    if (rp == nullptr || ps[i]->getValue() == before[(size_t)i])
                        continue;
                    const auto id = rp->getParameterID();
                    if (id.startsWith("lay"))
                        ++lay;
                    else if (id.startsWith("lane") || id.startsWith("stopLane") || id == "tempo")
                        ++lanes;
                    else if (id == "master" || id == "output" || id.startsWith("vrs"))
                        ++kept;
                    else
                        ++groups;
                }
                std::cout << "dice everything: changed " << lay << " arrangement, " << lanes << " arpeggio/tempo, "
                          << groups << " other; master/output/VR changed " << kept
                          << (lay > 20 && lanes > 5 && groups > 50 && kept == 0 ? "  ok" : "  FAIL") << std::endl;
                juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
                shoot(0, "ui_alles_gewuerfelt.png");
                for (int i = 0; i < ps.size(); ++i)
                    ps[i]->setValueNotifyingHost(start[(size_t)i]);
                proc->layouts = keepL;
                for (int s = 0; s < rysum::kNumStops; ++s)
                    proc->applyLayout(s);
                proc->syncLayouts();
            }
            {
                // Helix in 31edo, every key one step: the engine gives each note a pipe (a' its own, a note
                // an octave above the keys the a'' pipe), and each pipe stands where the pitch it plays is -
                // the two a's in the same direction, one spread apart
                const auto keepL = proc->layouts;
                std::vector<float> start;
                for (auto *q : proc->getParameters())
                    start.push_back(q->getValue());
                setN("temperament", 14.0f);
                for (int s = 0; s < rysum::kNumStops; ++s)
                    setN(RysumProcessor::stopParamId(s), s == 1 ? 1.0f : 0.0f);
                proc->layouts[1] = {(int)rysum::Layout::Helix, 120.0f, 0.0f, 10.0f, 12.0f, 6.0f};
                proc->applyLayout(1);
                juce::AudioBuffer<float> buf(proc->getTotalNumOutputChannels(), 512);
                auto run = [&](std::initializer_list<juce::MidiMessage> ms)
                {
                    juce::MidiBuffer mb;
                    for (const auto &m : ms)
                        mb.addEvent(m, 0);
                    buf.clear();
                    proc->processBlock(buf, mb);
                };
                run({});
                run({juce::MidiMessage::noteOn(1, 69, (juce::uint8)100), juce::MidiMessage::noteOn(1, 70, (juce::uint8)100),
                     juce::MidiMessage::noteOn(1, 100, (juce::uint8)100)});
                run({});
                int k69 = -1, k70 = -1, k100 = -1;
                proc->engine.heldVoicesOfNote(69, &k69, 1);
                proc->engine.heldVoicesOfNote(70, &k70, 1);
                proc->engine.heldVoicesOfNote(100, &k100, 1);
                // per-note places: a' and one step up (38.7 ct) share the a' pipe, but the step stands 11.6 deg
                // further round the helix; dragging the pipe carries both
                const auto ep = proc->readParams();
                rysum::Pos n69, n70, n69b, n70b;
                const bool got = proc->engine.notePlaceForTest(69, 1, ep, n69) && proc->engine.notePlaceForTest(70, 1, ep, n70);
                const int ownPlaces = proc->engine.notePlacesOnForTest();
                const rysum::Pos pipeWas{proc->engine.baseAz[1][(size_t)juce::jmax(0, k69)].load(),
                                         proc->engine.baseEl[1][(size_t)juce::jmax(0, k69)].load(),
                                         proc->engine.baseDist[1][(size_t)juce::jmax(0, k69)].load()};
                proc->setPipePosition(1, juce::jmax(0, k69), {pipeWas.az + 20.0f, pipeWas.el, pipeWas.dist});
                proc->engine.notePlaceForTest(69, 1, ep, n69b);
                proc->engine.notePlaceForTest(70, 1, ep, n70b);
                proc->setPipePosition(1, juce::jmax(0, k69), pipeWas);
                const float stepDeg = rysum::wrapAz(n70.az - n69.az);
                std::cout << "per-note places, helix in 31edo: a' and the step above on pipes " << k69 << " / " << k70
                          << ", " << stepDeg << " deg apart (want -11.6), " << ownPlaces
                          << " voice(s) with a place of their own; the pipe dragged 20 deg: a' moved "
                          << rysum::wrapAz(n69b.az - n69.az) << ", the step " << rysum::wrapAz(n70b.az - n70.az)
                          << (got && k70 == k69 && std::abs(stepDeg + 360.0f * 38.7097f / 1200.0f) < 0.05f && ownPlaces == 1 &&
                                      std::abs(rysum::wrapAz(n69b.az - n69.az) - 20.0f) < 0.05f &&
                                      std::abs(rysum::wrapAz(n70b.az - n70.az) - 20.0f) < 0.05f
                                  ? "  ok"
                                  : "  FAIL")
                          << std::endl;
                run({juce::MidiMessage::noteOff(1, 69), juce::MidiMessage::noteOff(1, 70), juce::MidiMessage::noteOff(1, 100)});
                for (int i = 0; i < 8; ++i)
                    run({});
                {
                    // a new tuning and a note in the same block, before the layouts follow: the old rule is not used;
                    // a 12-note temperament and the tuning as recorded: no note has a place of its own
                    setN("temperament", 15.0f);
                    run({juce::MidiMessage::noteOn(1, 70, (juce::uint8)100)});
                    const int stale = proc->engine.notePlacesOnForTest();
                    run({juce::MidiMessage::noteOff(1, 70)});
                    int twelve = 0;
                    for (float tt : {2.0f, 0.0f})
                    {
                        setN("temperament", tt);
                        proc->followTuningLayouts();
                        for (int i = 0; i < 8; ++i)
                            run({});
                        run({juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), juce::MidiMessage::noteOn(1, 64, (juce::uint8)100),
                             juce::MidiMessage::noteOn(1, 67, (juce::uint8)100)});
                        run({});
                        twelve += proc->engine.notePlacesOnForTest();
                        run({juce::MidiMessage::noteOff(1, 60), juce::MidiMessage::noteOff(1, 64), juce::MidiMessage::noteOff(1, 67)});
                    }
                    std::cout << "per-note places: with a rule of the old tuning " << stale << ", in Werckmeister III and as recorded "
                              << twelve << (stale == 0 && twelve == 0 ? "  ok" : "  FAIL") << std::endl;
                    setN("temperament", 14.0f);
                    proc->followTuningLayouts();
                }
                const auto at = [&](int k)
                {
                    return k < 0 ? rysum::Pos{} : rysum::Pos{proc->engine.baseAz[1][(size_t)k].load(),
                                                             proc->engine.baseEl[1][(size_t)k].load(), 6.0f};
                };
                const auto p69 = at(k69), p100 = at(k100);
                std::cout << "helix in 31edo: a' on pipe " << k69 << " at " << p69.az << " / " << p69.el << ", MIDI 100 on pipe "
                          << k100 << " at " << p100.az << " / " << p100.el
                          << (k69 == rysum::keyIndexForMidi(69) && k100 == rysum::keyIndexForMidi(81) &&
                                      std::abs(rysum::wrapAz(p100.az - p69.az)) < 0.5f && std::abs(p100.el - p69.el - 12.0f) < 0.2f
                                  ? "  ok"
                                  : "  FAIL")
                          << std::endl;
                // (the page: stop 2 (Octave 4') as the lattice of 1/4-comma meantone, the Praestant 8' as a helix)
                setN("temperament", 21.0f);
                proc->layouts[2] = {(int)rysum::Layout::Lattice, 120.0f, 0.0f, 20.0f, 14.0f, 6.0f};
                proc->applyLayout(2);
                proc->applyLayout(1);
                if (auto *c = dynamic_cast<RysumContent *>(content))
                {
                    c->showView(1);
                    c->selectRaumStop(2);
                    c->tick();
                }
                juce::MessageManager::getInstance()->runDispatchLoopUntil(120);
                shoot(1, "ui_raum_erzeuger_gitter.png");
                for (int i = 0; i < proc->getParameters().size(); ++i)
                    proc->getParameters()[i]->setValueNotifyingHost(start[(size_t)i]);
                proc->layouts = keepL;
                for (int s = 0; s < rysum::kNumStops; ++s)
                    proc->applyLayout(s);
                proc->syncLayouts();
                for (int i = 0; i < 4; ++i)
                    run({});
                if (auto *c = dynamic_cast<RysumContent *>(content))
                {
                    c->selectRaumStop(7);
                    c->showView(0); // (the console again: the tabs below are clicked there)
                }
            }
            if (auto *b = findView(content, true)
                              ? findButton(findView(content, true),
                                           juce::String::fromUTF8("Ger\xc3\xa4usche"))
                              : nullptr)
                b->triggerClick();
            if (auto *b = findView(content, true) ? findButton(findView(content, true), "Klang")
                                                  : nullptr)
                b->triggerClick();
            for (auto *id : {"spcErode", "spcGrid", "spcDrops"})
                if (auto *prm = proc->apvts.getParameter(id))
                    prm->setValueNotifyingHost(prm->getDefaultValue());
            setN(RysumProcessor::cloudParamId("Mix", 6), 0.6f);
            if (auto *c = dynamic_cast<RysumContent *>(content))
            {
                c->showView(1);
                c->tick();
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            if (auto *b = findView(content, false) ? findButton(findView(content, false), "Wolke")
                                                   : nullptr)
                b->triggerClick();
            else
                std::cout << "Wolke tab button not found  FAIL" << std::endl;
            juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
            auto img = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
            {
                juce::PNGImageFormat png;
                auto f = outDir.getChildFile("ui_raum_wolke.png");
                f.deleteFile();
                juce::FileOutputStream os(f);
                png.writeImageToStream(img, os);
            }
            setN(RysumProcessor::pipeSndParamId("Att", 6), 0.5f);
            setN(RysumProcessor::pipeSndParamId("HiGain", 6), 6.0f);
            if (auto *b = findView(content, false) ? findButton(findView(content, false), "Pfeife")
                                                   : nullptr)
                b->triggerClick();
            else
                std::cout << "Pfeife tab button not found  FAIL" << std::endl;
            juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
            {
                auto img2 = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
                juce::PNGImageFormat png;
                auto f = outDir.getChildFile("ui_raum_pfeife.png");
                f.deleteFile();
                juce::FileOutputStream os(f);
                png.writeImageToStream(img2, os);
            }
            setN(RysumProcessor::pipeSndParamId("Att", 6), 0.0f);
            setN(RysumProcessor::pipeSndParamId("HiGain", 6), 0.0f);
            if (auto *b = findView(content, false)
                              ? findButton(findView(content, false), "Bewegung")
                              : nullptr)
                b->triggerClick();
            setN(RysumProcessor::cloudParamId("Mix", 6), 0.0f);
        }
        for (int k = 0; k < rysum::kNumKeys; k += 3)
            proc->setPipeMuted(6, k, true); // some Trompete pipes muted
        shoot(1, "ui_raum.png");
        {
            // the arrangement "Tonnetz" and the motion "Schwebung" (their buttons, found by text)
            std::function<juce::Button *(juce::Component *, const juce::String &)> fb =
                [&](juce::Component *c, const juce::String &t) -> juce::Button *
            {
                if (!c->isVisible())
                    return nullptr;
                if (auto *b = dynamic_cast<juce::TextButton *>(c))
                    if (b->getButtonText() == t || b->getButtonText() == rysum::tr(t))
                        return b;
                for (auto *ch : c->getChildren())
                    if (auto *f = fb(ch, t))
                        return f;
                return nullptr;
            };
            const int before = proc->layouts[0].type;
            bool found = true;
            if (auto *b = fb(content, "Tonnetz"))
                b->triggerClick();
            else
                found = false;
            if (auto *b = fb(content, "Schwebung"))
                b->triggerClick();
            else
                found = false;
            juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
            shoot(1, "ui_raum_tonnetz.png");
            std::cout << "Raum: Tonnetz and Schwebung buttons "
                      << (found ? "ok" : "not found  FAIL") << std::endl;
            (void)before;
        }
        for (int k = 0; k < rysum::kNumKeys; ++k)
            proc->setPipeMuted(6, k, false);
        {
            // the audio input: on, stereo, kreisend; some noise through the processor so the meter
            // and the places show
            auto setN = [&](const char *id, float v)
            {
                if (auto *prm = proc->apvts.getParameter(id))
                    prm->setValueNotifyingHost(prm->convertTo0to1(v));
            };
            setN("inpOn", 1.0f);
            setN("inpSpin", 20.0f);
            setN("inpWidth", 90.0f);
            setN("inpAz", 30.0f);
            setN("inpDist", 3.0f);
            juce::AudioBuffer<float> io(36, 512);
            rysum::XorShift r(5);
            float meanAbs = 0.0f;
            for (int b = 0; b < 40; ++b)
            {
                io.clear();
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < 512; ++i)
                        io.setSample(c, i, 0.2f * r.bi());
                juce::MidiBuffer mb;
                proc->processBlock(io, mb);
                if (b > 30)
                    meanAbs += io.getMagnitude(0, 0, 512) + io.getMagnitude(1, 0, 512);
            }
            std::cout << "input through the processor: out peak " << meanAbs / 18.0f
                      << ", shown sources " << proc->engine.inShowCount.load()
                      << ((proc->engine.inShowCount.load() == 2 && meanAbs > 0.01f) ? "  ok"
                                                                                    : "  FAIL")
                      << std::endl;
            rysum::ui::SpaceView *sv = nullptr;
            std::function<void(juce::Component *)> find = [&](juce::Component *c)
            {
                if (auto *v = dynamic_cast<rysum::ui::SpaceView *>(c))
                    sv = v;
                for (auto *ch : c->getChildren())
                    if (sv == nullptr)
                        find(ch);
            };
            find(editor.get());
            if (sv != nullptr)
                sv->selectInput();
            shoot(1, "ui_eingang.png");
            if (sv != nullptr)
                sv->selectStop(6);
            setN("inpOn", 0.0f);
            setN("inpSpin", 0.0f);
            setN("inpWidth", 60.0f);
            setN("inpAz", 0.0f);
            setN("inpDist", 4.0f);
        }
        shoot(3, "ui_klang.png");
        {
            // two loudspeakers (transaural): the output switched, the HRTF decoder and then the
            // crosstalk filters designed
            if (auto *o = proc->apvts.getParameter("output"))
                o->setValueNotifyingHost(
                    o->convertTo0to1((float)RysumProcessor::kTransauralOutput));
            for (int t = 0; t < 300 && proc->getTransauralFilters() == nullptr; ++t)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
            shoot(3, "ui_klang_transaural.png");
            const auto f = proc->getTransauralFilters();
            std::cout << "transaural in the plugin: "
                      << (f != nullptr ? f->description : juce::String("not designed  FAIL"))
                      << std::endl;
            if (auto *o = proc->apvts.getParameter("output"))
                o->setValueNotifyingHost(o->getDefaultValue());
            juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
        }
        {
            // "Gelernter Raum": the output switched, the designed decoder made (its own, not the HRTF's);
            // a probe from the left louder on the left speaker, from the right on the right, both in time;
            // the late reverb decoded apart and decorrelated
            auto *o = proc->apvts.getParameter("output");
            const float outBefore = o->getValue();
            o->setValueNotifyingHost(o->convertTo0to1((float)RysumProcessor::kLearnedOutput));
            for (int t = 0; t < 400 && !proc->outputReady(); ++t)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            std::cout << "gelernter raum: decoder " << (proc->outputReady() ? "ready" : "not ready") << ", "
                      << proc->getBinauralStatus() << (proc->outputReady() ? "  ok" : "  FAIL") << std::endl;
            juce::MidiBuffer none;
            auto probe = [&](float az, float el, double &lagOut)
            {
                juce::AudioBuffer<float> io(2, 512);
                for (int b = 0; b < 30; ++b)
                {
                    io.clear();
                    proc->processBlock(io, none);
                }
                proc->hoerProbe(az, el, 0, 60, 0.0f);
                std::vector<float> L, R;
                for (int b = 0; b < 40; ++b)
                {
                    io.clear();
                    proc->processBlock(io, none);
                    L.insert(L.end(), io.getReadPointer(0), io.getReadPointer(0) + 512);
                    R.insert(R.end(), io.getReadPointer(1), io.getReadPointer(1) + 512);
                }
                double eL = 0, eR = 0;
                for (size_t i = 0; i < L.size(); ++i)
                {
                    eL += (double)L[i] * L[i];
                    eR += (double)R[i] * R[i];
                }
                int best = 0;
                double bv = -1e30;
                for (int lag = -48; lag <= 48; ++lag)
                {
                    double acc = 0;
                    for (size_t i = 64; i + 64 < L.size(); ++i)
                        acc += (double)L[i] * R[(size_t)((int)i + lag)];
                    if (acc > bv)
                    {
                        bv = acc;
                        best = lag;
                    }
                }
                lagOut = best;
                return 10.0 * std::log10((eL + 1e-20) / (eR + 1e-20));
            };
            double lagL = 0, lagR = 0, lagF = 0;
            const double left = probe(90.0f, 0.0f, lagL), right = probe(-90.0f, 0.0f, lagR), front = probe(0.0f, 0.0f, lagF);
            std::cout << "gelernter raum: probe from the left " << left << " dB (left - right speaker), right "
                      << right << " dB, ahead " << front << " dB, lags " << lagL << " / " << lagR << " / " << lagF
                      << ((left > 6.0 && right < -6.0 && std::abs(front) < 1.0 && lagL == 0 && lagR == 0 && lagF == 0)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            // the late reverb (the simulated Saal): chords, let go; the correlation of the speakers in the
            // tail (1 = alike)
            {
                auto *sim = proc->apvts.getParameter("simOn");
                const float simBefore = sim->getValue();
                sim->setValueNotifyingHost(1.0f);
                for (int t = 0; t < 30; ++t) // (the Saal's reverb is made in the background)
                {
                    juce::AudioBuffer<float> warm(2, 512);
                    warm.clear();
                    proc->processBlock(warm, none);
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
                }
                juce::AudioBuffer<float> io(2, 512);
                std::vector<float> L, R;
                for (int b = 0; b < 200; ++b)
                {
                    io.clear();
                    juce::MidiBuffer mb;
                    if (b == 0)
                        for (int m : {48, 55, 60, 64, 67})
                            mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)110), 0);
                    if (b == 40)
                        for (int m : {48, 55, 60, 64, 67})
                            mb.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                    proc->processBlock(io, mb);
                    if (b >= 50)
                    {
                        L.insert(L.end(), io.getReadPointer(0), io.getReadPointer(0) + 512);
                        R.insert(R.end(), io.getReadPointer(1), io.getReadPointer(1) + 512);
                    }
                }
                double lr = 0, ll = 0, rr = 0;
                for (size_t i = 0; i < L.size(); ++i)
                {
                    lr += (double)L[i] * R[i];
                    ll += (double)L[i] * L[i];
                    rr += (double)R[i] * R[i];
                }
                const double corr = lr / std::sqrt(ll * rr + 1e-30);
                // (how the energy falls: 0.1 s after letting go, and a second later)
                auto win = [&](size_t a0, size_t a1)
                {
                    double e = 0;
                    for (size_t i = a0; i < a1 && i < L.size(); ++i)
                        e += (double)L[i] * L[i] + (double)R[i] * R[i];
                    return e;
                };
                std::cout << "gelernter raum: the speakers' correlation in the late reverb " << corr << " (energy "
                          << ll + rr << ", first 0.1 s " << win(0, 4800) << ", 1 s later " << win(48000, 52800) << ")"
                          << ((ll + rr > 1e-8 && corr < 0.5) ? "  ok" : "  FAIL") << std::endl;
                sim->setValueNotifyingHost(simBefore);
            }
            // the Hoerschule: a practice run answered right ten times climbs a level; every answer logged with
            // the code and its version
            if (auto *c = dynamic_cast<RysumContent *>(content))
            {
                auto &h = c->hoerschule();
                auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("rysum-hoer-test");
                dir.deleteRecursively();
                h.setLogFolderForTest(dir);
                c->showView(10);
                h.startForTest(rysum::hoer::Practice);
                for (int i = 0; i < 10; ++i)
                {
                    h.answerForTest(h.truthForTest());
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(1800);
                }
                const int lvl = h.levelNow();
                shoot(10, "ui_hoerschule.png");
                h.stop();
                const auto all = rysum::hoer::readAll(dir);
                const bool design = !all.empty() && all.front().design == proc->learnedDesignId() &&
                                    all.front().design.contains("-v");
                std::cout << "hoerschule: " << all.size() << " trials logged, level after ten right answers " << lvl
                          << ", design " << (all.empty() ? juce::String("-") : all.front().design)
                          << ((all.size() == 10 && lvl == 1 && design) ? "  ok" : "  FAIL") << std::endl;
                const bool pipes = !all.empty() && all.front().stimulus == 2;
                std::cout << "hoerschule: the sounds are the organ's pipes (stimulus " << (all.empty() ? -1 : all.front().stimulus)
                          << ")" << (pipes ? "  ok" : "  FAIL") << std::endl;

                // a real pipe from the left, then moved to the right while it sounds; then stopped
                {
                    juce::MidiBuffer none2;
                    juce::AudioBuffer<float> io(2, 512);
                    auto blocks = [&](int nb, double &l, double &r)
                    {
                        l = r = 0.0;
                        for (int b = 0; b < nb; ++b)
                        {
                            io.clear();
                            proc->processBlock(io, none2);
                            for (int i = 0; i < 512; ++i)
                            {
                                l += (double)io.getSample(0, i) * io.getSample(0, i);
                                r += (double)io.getSample(1, i) * io.getSample(1, i);
                            }
                        }
                    };
                    double l0, r0, l1, r1, l2, r2;
                    blocks(20, l0, r0);
                    juce::Random rr(7);
                    const int pipe = proc->randomPlayablePipe(rr);
                    proc->hoerProbe(90.0f, 0.0f, 2, pipe, 0.0f, 3.0f);
                    blocks(40, l0, r0);
                    proc->hoerMove(-90.0f, 0.0f);
                    blocks(5, l1, r1);
                    blocks(40, l1, r1);
                    proc->hoerStop();
                    blocks(10, l2, r2);
                    blocks(20, l2, r2);
                    const double left = 10 * std::log10((l0 + 1e-20) / (r0 + 1e-20)),
                                 right = 10 * std::log10((l1 + 1e-20) / (r1 + 1e-20));
                    std::cout << "hoerschule: a real pipe (" << pipe << ") from the left " << left << " dB, moved to the right "
                              << right << " dB, energy " << l0 + r0 << ", after stopping " << l2 + r2
                              << ((pipe >= 0 && left > 6.0 && right < -6.0 && l0 + r0 > 1e-4 && l2 + r2 < 1e-9 * (l0 + r0) + 1e-12)
                                      ? "  ok"
                                      : "  FAIL")
                              << std::endl;
                }

                // a participant's own code: saved as version 1, changed (heard at once, logged as a draft),
                // saved as version 2; moving trials logged with their start
                {
                    h.setParticipantForTest("Testperson");
                    auto &ce = h.codeEditor();
                    const bool saved1 = ce.save();
                    const auto f = dir.getChildFile("Codes").getChildFile("Testperson.json");
                    ce.addBandForTest(2500.0f, 8.0f, 0.0f, 45.0f);
                    const auto draftId = ce.logId();
                    const bool live = proc->getCueDesign() != nullptr && proc->getCueDesign()->bands.size() == 6 &&
                                      juce::roundToInt(proc->apvts.getRawParameterValue("cueDesign")->load()) ==
                                          rysum::CueParams::Datei;
                    for (int t = 0; t < 100 && !proc->outputReady(); ++t)
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
                    h.setMovingForTest(true);
                    h.startForTest(rysum::hoer::Test);
                    for (int i = 0; i < 3; ++i)
                    {
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(400);
                        h.answerForTest(h.truthForTest());
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(900);
                    }
                    shoot(10, "ui_hoerschule_moving.png");
                    h.stop();
                    const bool saved2 = ce.save();
                    const auto mine = rysum::hoer::readAll(dir);
                    int movingLogged = 0, draftLogged = 0;
                    for (const auto &t : mine)
                    {
                        movingLogged += t.moving && t.participant == "Testperson" &&
                                                rysum::hoer::angleBetween(t.start, t.truth) > 30.0
                                            ? 1
                                            : 0;
                        draftLogged += t.design == draftId ? 1 : 0;
                    }
                    juce::String err;
                    auto back = rysum::CueFileDesign::parse(f.loadFileAsString(), err);
                    std::cout << "hoerschule: own code saved v1 " << (int)saved1 << ", draft " << draftId << " heard at once "
                              << (int)live << ", logged " << draftLogged << "x, " << movingLogged
                              << " moving trials logged; saved v" << (back != nullptr ? back->version : 0) << " with "
                              << (back != nullptr ? (int)back->bands.size() : 0) << " bands"
                              << ((saved1 && saved2 && live && draftId == "datei:Testperson-v2-entwurf" && draftLogged == 3 &&
                                   movingLogged == 3 && back != nullptr && back->version == 2 && back->bands.size() == 6)
                                      ? "  ok"
                                      : "  FAIL")
                              << std::endl;
                    h.setMovingForTest(false);
                    h.showTabForTest(1);
                    shoot(10, "ui_hoerschule_code.png");
                    h.showTabForTest(2);
                    shoot(10, "ui_hoerschule_results.png");
                    h.showTabForTest(0);
                    h.setParticipantForTest("");
                    if (auto *cd = proc->apvts.getParameter("cueDesign"))
                        cd->setValueNotifyingHost(cd->getDefaultValue());
                }
                dir.deleteRecursively();
            }
            shoot(3, "ui_klang_learned.png");
            o->setValueNotifyingHost(outBefore);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
        }
        {
            // loudspeakers: 7.1.4 at 3rd order through the processor - sound on the layout's
            // channels only, the LFE channel silent
            auto l714 = rysum::speakerPresets()[3];
            proc->setSpeakerLayout(l714, false);
            auto *o = proc->apvts.getParameter("output");
            const float outBefore = o->getValue();
            o->setValueNotifyingHost(o->convertTo0to1((float)RysumProcessor::kSpeakerOutput));
            juce::AudioBuffer<float> io(36, 512);
            double e[36]{};
            for (int b = 0; b < 60; ++b)
            {
                io.clear();
                juce::MidiBuffer mb;
                if (b == 2)
                    for (int m : {48, 55, 60, 64})
                        mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
                proc->processBlock(io, mb);
                if (b > 20)
                    for (int c = 0; c < 36; ++c)
                        e[c] += io.getRMSLevel(c, 0, 512);
            }
            int sounding = 0;
            for (int c = 0; c < 12; ++c)
                sounding += e[c] > 1.0e-4 ? 1 : 0;
            double rest = 0;
            for (int c = 12; c < 36; ++c)
                rest += e[c];
            proc->speakerTest = 0;
            io.clear();
            {
                juce::MidiBuffer none;
                proc->processBlock(io, none);
            }
            proc->speakerTest = -1;
            std::cout << "loudspeakers 7.1.4: " << sounding << " of 12 channels sound, LFE " << e[3]
                      << ", above 12: " << rest
                      << ((sounding == 11 && e[3] == 0.0 && rest == 0.0) ? "  ok" : "  FAIL")
                      << std::endl;
            juce::MemoryBlock mb;
            proc->getStateInformation(mb);
            proc->setSpeakerLayout(rysum::speakerPresets()[0], false);
            proc->setStateInformation(mb.getData(), (int)mb.getSize());
            std::cout << "loudspeaker layout in the state: "
                      << (proc->getSpeakerLayout().speakers.size() == 11 ? "ok" : "FAIL")
                      << std::endl;
            shoot(7, "ui_lautsprecher.png");
            for (int b = 0; b < 20; ++b)
            {
                io.clear();
                juce::MidiBuffer noteOffs;
                if (b == 0)
                    for (int m : {48, 55, 60, 64})
                        noteOffs.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                proc->processBlock(io, noteOffs);
            }
            o->setValueNotifyingHost(outBefore);
            proc->setSpeakerLayout(rysum::speakerPresets()[4], false);
        }
        shoot(5, "ui_mod.png");
        {
            // the Verlauf page with a few lanes: a wave, a loop with a pencil line, stepped stops
            using namespace rysum;
            auto &S = proc->getAuto();
            S = AutoSet();
            S.clock = 1;
            AutoLane a;
            a.paramId = "wind";
            a.pts = {{0.0, 0.1f}, {6.0, 0.7f}, {14.0, 0.4f}, {22.0, 0.9f}};
            a.pts[1].shape = asWave;
            a.pts[1].rate = 1.5f;
            a.pts[1].depth = 0.25f;
            a.pts[2].bend = 0.7f;
            AutoLane b;
            b.paramId = "air";
            b.loop = true;
            b.length = 6.0;
            b.pts = {{0.0, 0.3f}, {2.0, 0.85f}, {4.0, 0.5f}, {6.0, 0.3f}};
            b.pts[2].shape = asJitter;
            b.pts[2].depth = 0.3f;
            AutoLane c;
            c.paramId = "stop2";
            c.armed = true;
            for (int k = 0; k < 8; ++k)
            {
                AutoPoint p{k * 3.0, (float)(k % 2)};
                p.shape = asStep;
                c.pts.push_back(p);
            }
            AutoLane d;
            d.paramId = "doppler";
            d.speed = 0.5f;
            d.pts = {{0.0, 0.0f}, {8.0, 1.0f}};
            d.pts[0].shape = asStairs;
            d.pts[0].rate = 1.0f;
            AutoLane e; // a swell of brightness running through the room from front left
            e.paramId = pipeTargetId(tgtBright);
            e.spread = true;
            e.ox = -6.0f;
            e.oy = 8.0f;
            e.waveSpeed = 3.0f;
            e.pts = {{0.0, 0.5f}, {2.0, 0.9f}, {5.0, 0.5f}, {7.0, 0.2f}, {10.0, 0.5f}};
            e.pts[1].shape = asWave;
            e.pts[1].rate = 2.0f;
            e.pts[1].depth = 0.15f;
            AutoLane f; // the Praestant's timetable: there in 6 beats, wait, back by beat 16
            f.paramId = autoPathLaneId(0);
            f.pts = {{0.0, 0.0f}, {6.0, 0.45f}, {10.0, 0.45f}, {16.0, 1.0f}};
            f.pts[0].bend = 0.6f;
            S.lanes = {e, a, b, c, d, f};
            const auto pathBefore = proc->getDrawnPath(0);
            auto *motion0 = proc->apvts.getParameter(RysumProcessor::motionParamId(0));
            const float motionBefore = motion0->getValue();
            {
                std::vector<RysumProcessor::DrawnPath::Pt> pts;
                for (int i = 0; i <= 40; ++i)
                {
                    const float u = (float)i / 40.0f;
                    pts.push_back({-120.0f + 240.0f * u, 15.0f + 45.0f * std::sin(u * 3.14159f), u});
                }
                proc->setDrawnPath(0, pts);
                proc->setPathOptions(0, true, false);
                motion0->setValueNotifyingHost(motion0->convertTo0to1((float)rysum::Motion::Drawn));
            }
            proc->autoChanged();
            proc->autoPublish();
            proc->autoSeek(9.0);
            {
                juce::AudioBuffer<float> abuf(proc->getTotalNumOutputChannels(), 256);
                juce::MidiBuffer none;
                proc->processBlock(abuf, none);
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
            shoot(9, "ui_verlauf.png");
            if (auto *rc = dynamic_cast<RysumContent *>(content))
                rc->selectRaumStop(0);
            shoot(1, "ui_raum_fahrplan.png");
            proc->setDrawnPath(0, pathBefore.points);
            proc->setPathOptions(0, pathBefore.pingPong, pathBefore.drawnTiming);
            motion0->setValueNotifyingHost(motionBefore);
            // the sliders follow their curves (their timers run only in a window on screen)
            if (auto *rc = dynamic_cast<RysumContent *>(content))
            {
                std::function<rysum::ui::ParamRow *(juce::Component &, const juce::String &)> findRow;
                findRow = [&](juce::Component &parent, const juce::String &id) -> rysum::ui::ParamRow *
                {
                    for (auto *ch : parent.getChildren())
                    {
                        if (auto *pr = dynamic_cast<rysum::ui::ParamRow *>(ch))
                            if (pr->getParamId() == id && pr->isShowing())
                                return pr;
                        if (auto *f = findRow(*ch, id))
                            return f;
                    }
                    return nullptr;
                };
                editor->addToDesktop(0);
                editor->setVisible(true);
                rc->showView(0);
                juce::MessageManager::getInstance()->runDispatchLoopUntil(400);
                const int windIdx = proc->getParamIndex("wind");
                auto *windP = proc->getParamAt(windIdx);
                auto *row = findRow(*rc, "wind");
                const float curve = proc->getAutomatedNorm(windIdx);
                const double follows = row != nullptr ? row->slider.getValue() : -1.0;
                const bool followOk = row != nullptr && !std::isnan(curve) &&
                                      std::abs(follows - windP->convertFrom0to1(curve)) < 1e-3 &&
                                      std::abs(curve - windP->getValue()) > 0.02f;
                S = AutoSet();
                proc->autoPublish();
                {
                    juce::AudioBuffer<float> abuf(proc->getTotalNumOutputChannels(), 256);
                    juce::MidiBuffer none;
                    proc->processBlock(abuf, none);
                    proc->processBlock(abuf, none);
                }
                juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
                const bool backOk = row != nullptr && std::abs(row->slider.getValue() -
                                                               windP->convertFrom0to1(windP->getValue())) < 1e-3;
                editor->removeFromDesktop();
                std::cout << "verlauf: the wind slider follows its curve " << followOk << " ("
                          << follows << "), back to the parameter after " << backOk
                          << ((followOk && backOk) ? "  ok" : "  FAIL") << std::endl;
            }
            // editing on the page with the mouse and the keys: a click sets a point, a click on the
            // line chooses its section and a drag bends it, a frame chooses points that then move
            // together, Entf deletes them, Strg+Z brings them back, a lane's lower edge sets its
            // height, the hint line names what is under the mouse, and while recording a touched
            // control gets its own lane
            {
                S = AutoSet();
                S.clock = 1;
                S.grid = 1.0;
                S.lanes = {e, a, b, c, d, f};
                proc->autoChanged();
                proc->autoPublish();
                shoot(9, "ui_verlauf.png");
                {
                    // "Je Anschlag neu": two lanes on the stop wind, one per stop, crossfading in every note
                    // (Gedackt in, Praestant out over 8 beats); a chord played a moment before the picture
                    AutoLane in, out;
                    in.paramId = out.paramId = pipeTargetId(tgtWind);
                    in.perNote = out.perNote = true;
                    in.stop = 1;
                    out.stop = 0;
                    in.pts = {{0.0, 0.0f, 0.4f}, {8.0, 0.5f}};
                    out.pts = {{0.0, 0.5f, -0.4f}, {8.0, 0.0f}};
                    in.height = out.height = 110;
                    S.lanes = {in, out};
                    proc->autoChanged();
                    proc->autoPublish();
                    juce::AudioBuffer<float> abuf(proc->getTotalNumOutputChannels(), 512);
                    for (int i = 0; i < 280; ++i)
                    {
                        juce::MidiBuffer mb;
                        if (i == 0)
                            mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                        if (i == 140)
                            mb.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 0);
                        proc->processBlock(abuf, mb);
                    }
                    if (auto *rc2 = dynamic_cast<RysumContent *>(content))
                        rc2->showView(0); // (shown again: the page takes the new lanes into its controls)
                    shoot(9, "ui_verlauf_pernote.png");
                    S.lanes = {e, a, b, c, d, f};
                    proc->autoChanged();
                    proc->autoPublish();
                }
                std::function<rysum::ui::VerlaufView *(juce::Component &)> findView;
                findView = [&](juce::Component &parent) -> rysum::ui::VerlaufView *
                {
                    for (auto *ch : parent.getChildren())
                    {
                        if (auto *v = dynamic_cast<rysum::ui::VerlaufView *>(ch))
                            return v;
                        if (auto *v = findView(*ch))
                            return v;
                    }
                    return nullptr;
                };
                auto *vv = findView(*content);
                rysum::ui::VerlaufTimeline *tl = nullptr;
                if (vv != nullptr)
                    for (auto *ch : vv->getChildren())
                        if (auto *t = dynamic_cast<rysum::ui::VerlaufTimeline *>(ch))
                            tl = t;
                bool editOk = false;
                juce::String why;
                if (tl != nullptr && tl->getWidth() > 400)
                {
                    using TL = rysum::ui::VerlaufTimeline;
                    const auto left = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);
                    auto ev = [&](juce::Point<float> p, juce::Point<float> down, int clicks, bool dragged,
                                  juce::ModifierKeys mods)
                    {
                        const auto now = juce::Time::getCurrentTime();
                        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p, mods,
                                                juce::MouseInputSource::defaultPressure,
                                                juce::MouseInputSource::defaultOrientation,
                                                juce::MouseInputSource::defaultRotation,
                                                juce::MouseInputSource::defaultTiltX,
                                                juce::MouseInputSource::defaultTiltY, tl, tl, now, down, now, clicks,
                                                dragged);
                    };
                    auto click = [&](juce::Point<float> p, juce::ModifierKeys mods = {})
                    {
                        tl->mouseDown(ev(p, p, 1, false, mods.withFlags(juce::ModifierKeys::leftButtonModifier)));
                        tl->mouseUp(ev(p, p, 1, false, mods));
                    };
                    auto dragTo = [&](juce::Point<float> from, juce::Point<float> to, juce::ModifierKeys mods = {})
                    {
                        const auto m = mods.withFlags(juce::ModifierKeys::leftButtonModifier);
                        tl->mouseDown(ev(from, from, 1, false, m));
                        for (int i = 1; i <= 8; ++i)
                            tl->mouseDrag(ev(from + (to - from) * ((float)i / 8.0f), from, 1, true, m));
                        tl->mouseUp(ev(to, from, 1, true, mods));
                    };
                    juce::ignoreUnused(left);
                    const int li = 1; // the wind lane
                    auto curve = [&]
                    {
                        return tl->laneRect(li).withTrimmedLeft(TL::kHeaderW).reduced(0, 7);
                    };
                    auto at = [&](double beat, float v)
                    {
                        const auto c = curve();
                        return juce::Point<float>(tl->xOfBeat(beat), (float)c.getBottom() - v * (float)c.getHeight());
                    };
                    // (the lane chosen first: a click into a lane that is not chosen only chooses it)
                    click({60.0f, (float)tl->laneRect(li).getY() + 10.0f});
                    auto &W = S.lanes[(size_t)li];
                    const size_t n0 = W.pts.size();
                    // 1: a click on empty space sets a point (on the grid)
                    click(at(18.2, 0.08f));
                    const bool added = W.pts.size() == n0 + 1 &&
                                       std::any_of(W.pts.begin(), W.pts.end(),
                                                   [](const AutoPoint &p) { return std::abs(p.t - 18.0) < 1e-6; });
                    // 2: on the line: a click adds nothing, a drag bends that section
                    const float onLine = rysum::autoValue(W, 10.0);
                    click(at(10.0, onLine));
                    const bool lineNoPoint = W.pts.size() == n0 + 1;
                    W.pts[1].bend = 0.0f;
                    dragTo(at(10.0, onLine), at(10.0, onLine) + juce::Point<float>(0.0f, 40.0f));
                    const bool bent = std::abs(W.pts[1].bend) > 0.1f && W.pts.size() == n0 + 1;
                    // 3: a frame around the points at 6 and 14, then both moved by two beats
                    dragTo(at(5.3, 0.98f), at(14.7, 0.02f));
                    const bool frameNoPoint = W.pts.size() == n0 + 1;
                    const float v6 = W.pts[1].v, v14 = W.pts[2].v;
                    dragTo(at(6.0, v6), at(8.0, v6));
                    auto has = [&](double t, float v)
                    {
                        // (the lane looked up anew: undo replaces the lanes)
                        const auto &P = S.lanes[(size_t)li].pts;
                        return std::any_of(P.begin(), P.end(), [&](const AutoPoint &p)
                                           { return std::abs(p.t - t) < 1e-6 && std::abs(p.v - v) < 1e-4f; });
                    };
                    const bool movedBoth = has(8.0, v6) && has(16.0, v14) && W.pts.size() == n0 + 1;
                    if (!movedBoth)
                    {
                        std::cout << "  verlauf move: wanted 8 / " << v6 << " and 16 / " << v14 << ", have";
                        for (auto &p : W.pts)
                            std::cout << "  " << p.t << " / " << p.v;
                        std::cout << std::endl;
                    }
                    // 4: Entf deletes both, Strg+Z brings them back; Strg+C / Strg+V copies them
                    vv->keyPressed(juce::KeyPress(juce::KeyPress::deleteKey));
                    const bool deleted = S.lanes[(size_t)li].pts.size() == n0 - 1;
                    vv->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0));
                    const bool undone = S.lanes[(size_t)li].pts.size() == n0 + 1 && has(8.0, v6);
                    dragTo(at(7.3, 0.98f), at(16.7, 0.02f));
                    vv->keyPressed(juce::KeyPress('c', juce::ModifierKeys::commandModifier, 0));
                    proc->autoSeek(40.0);
                    {
                        juce::AudioBuffer<float> abuf(proc->getTotalNumOutputChannels(), 64);
                        juce::MidiBuffer none;
                        proc->processBlock(abuf, none);
                    }
                    const size_t before = S.lanes[(size_t)li].pts.size();
                    vv->keyPressed(juce::KeyPress('v', juce::ModifierKeys::commandModifier, 0));
                    const auto &W3 = S.lanes[(size_t)li];
                    const bool pasted = W3.pts.size() == before + 2;
                    // 5: the lane's lower edge sets its height; a double-click there makes it automatic
                    const auto r = tl->laneRect(li);
                    const int h0 = r.getHeight();
                    dragTo({60.0f, (float)r.getBottom() - 2.0f}, {60.0f, (float)r.getBottom() + 38.0f});
                    const bool resized = std::abs(S.lanes[(size_t)li].height - (h0 + 40)) <= 1;
                    // 6: the hint line follows the mouse
                    tl->mouseMove(ev(at(8.0, v6), at(8.0, v6), 1, false, {}));
                    const auto hintPoint = tl->hintText();
                    tl->mouseMove(ev({60.0f, (float)tl->laneRect(li).getCentreY() - 10.0f}, {}, 1, false, {}));
                    const auto hintHeader = tl->hintText();
                    const bool hints = hintPoint.contains(rysum::tr("Punkt: ziehen verschiebt")) && hintHeader.contains(rysum::tr("Spurkopf: klicken w\xc3\xa4hlt die Spur (ihre Einstellungen unten links)"));
                    // markers and the repeated section, in the band over the ruler
                    {
                        const float by = (float)TL::kMarkH * 0.5f;
                        const auto mp = juce::Point<float>(tl->xOfBeat(4.0), by);
                        tl->mouseDoubleClick(ev(mp, mp, 2, false, left));
                        const bool markerOk = S.markers.size() == 1 && S.markers[0].name == "A" &&
                                              std::abs(S.markers[0].beat - 4.0) < 1e-6;
                        dragTo({tl->xOfBeat(8.0), by}, {tl->xOfBeat(16.0), by});
                        const bool cycleOk = S.cycle && std::abs(S.cycleStart - 8.0) < 1e-6 &&
                                             std::abs(S.cycleEnd - 16.0) < 1e-6;
                        // a Euclidean rhythm (5 of 8, one per beat) into the visible range
                        vv->testFill(11);
                        int hits = 0;
                        for (auto &p : S.lanes[(size_t)li].pts)
                            hits += p.shape == asStep && p.v > 0.5f && p.t >= 0.0 && p.t < 8.0 ? 1 : 0;
                        std::cout << "verlauf markers: double-click sets A " << (int)markerOk
                                  << ", A-B by dragging " << (int)cycleOk << ", 5 of 8 = " << hits << " hits"
                                  << ((markerOk && cycleOk && hits == 5) ? "  ok" : "  FAIL") << std::endl;
                    }
                    shoot(9, "ui_verlauf_edit.png");
                    // 7: recording: a control without a lane gets one when touched
                    int free = -1;
                    for (int i = 0; i < proc->getNumParams() && free < 0; ++i)
                        if (proc->isAutoTarget(i) && proc->isModTarget(i))
                        {
                            const auto id = proc->getParamAt(i)->getParameterID();
                            if (std::none_of(S.lanes.begin(), S.lanes.end(),
                                             [&](const AutoLane &l) { return l.paramId == id; }))
                                free = i;
                        }
                    bool recLane = false;
                    if (free >= 0)
                    {
                        const size_t lanes0 = S.lanes.size();
                        auto *fp = proc->getParamAt(free);
                        proc->setAutoRecord(true);
                        fp->beginChangeGesture();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(150);
                        fp->endChangeGesture();
                        proc->setAutoRecord(false);
                        recLane = S.lanes.size() == lanes0 + 1 && S.lanes.back().armed &&
                                  S.lanes.back().paramId == fp->getParameterID();
                    }
                    editOk = added && lineNoPoint && bent && frameNoPoint && movedBoth && deleted && undone &&
                             pasted && resized && hints && recLane;
                    why << "click " << (int)added << ", line " << (int)lineNoPoint << (int)bent << ", frame "
                        << (int)frameNoPoint << ", move " << (int)movedBoth << ", delete/undo " << (int)deleted
                        << (int)undone << ", paste " << (int)pasted << ", height " << (int)resized << ", hints "
                        << (int)hints << ", lane by recording " << (int)recLane;
                }
                else
                    why = "page not found";
                std::cout << "verlauf editing: " << why << (editOk ? "  ok" : "  FAIL") << std::endl;
            }
            // pieces: every one that comes with Rysum loads, each lane drives something real; a
            // piece saved to a file comes back the same; "Fahrt" brings its drawn path along
            {
                auto *m0 = proc->apvts.getParameter(RysumProcessor::motionParamId(0));
                const float m0Before = m0->getValue(); // ("Fahrt" sets the Praestant to its drawn path)
                bool factoryOk = true;
                juce::String bad;
                const auto names = RysumProcessor::factoryPieceNames();
                for (int i = 0; i < names.size(); ++i)
                {
                    proc->loadFactoryPiece(i);
                    bool ok = !S.lanes.empty() && proc->getPieceName() == names[i] && !proc->isPieceChanged();
                    for (auto &l : S.lanes)
                    {
                        const int pi = proc->getParamIndex(l.paramId);
                        const bool real = (pi >= 0 && proc->isAutoTarget(pi)) || autoPipeTarget(l.paramId) >= 0 ||
                                          autoPathStop(l.paramId) >= 0;
                        ok = ok && real && l.pts.size() >= 2;
                        if (!real)
                            bad << " " << l.paramId;
                    }
                    if (!ok)
                        bad << " [" << names[i] << "]";
                    factoryOk = factoryOk && ok;
                    if (i == 0)
                        shoot(9, "ui_verlauf_stueck.png");
                }
                const bool pathOk = proc->getDrawnPath(0).points.size() > 10;
                const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                     .getChildFile("rysum-test-stueck")
                                     .getChildFile(juce::String("Probe") + RysumProcessor::kPieceExtension);
                juce::String err;
                const auto before = rysum::autoToTree(S).toXmlString();
                const bool saved = proc->savePiece(tmp, err) && tmp.existsAsFile() && proc->getPieceName() == "Probe";
                proc->newPiece();
                const bool emptied = S.lanes.empty() && proc->getPieceName().isEmpty();
                const bool loaded = proc->loadPiece(tmp, err) && rysum::autoToTree(S).toXmlString() == before &&
                                    !proc->isPieceChanged() && proc->getPieceFile() == tmp;
                tmp.getParentDirectory().deleteRecursively();
                std::cout << "verlauf pieces: the 6 that come with it " << (int)factoryOk << bad << ", its path "
                          << (int)pathOk << ", saved " << (int)saved << ", new = empty " << (int)emptied
                          << ", loaded back the same " << (int)loaded
                          << ((factoryOk && pathOk && saved && emptied && loaded) ? "  ok" : "  FAIL") << std::endl;
                proc->setDrawnPath(0, {});
                m0->setValueNotifyingHost(m0Before);
                proc->newPiece();
            }
            S = AutoSet();
            proc->autoChanged();
            proc->autoPublish();
            proc->autoSeek(0.0);
        }
        {
            proc->apvts.getParameter("windModel")->setValueNotifyingHost(1.0f);
            shoot(3, "ui_klang_wind2.png");
            proc->apvts.getParameter("windModel")->setValueNotifyingHost(0.0f);
            if (auto *c = dynamic_cast<RysumContent *>(content))
                c->openMidiMap();
            shoot(5, "ui_midi.png");
            for (int i = 0; i < RysumProcessor::kNumMidiMaps; ++i)
                proc->clearMidiMap(i);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(400);
        }
        {
            // right-click menus are top-level windows without a parent: they must get the plugin's
            // look by default
            auto &lf = juce::LookAndFeel::getDefaultLookAndFeel();
            const bool ours = &lf == &editor->getLookAndFeel();
            std::cout << "default look = plugin look (menus, dialogs): " << (ours ? "ok" : "FAIL")
                      << std::endl;
            // paint a menu the way JUCE does, to look at it
            juce::Image img(juce::Image::ARGB, 260, 150, true);
            {
                juce::Graphics g(img);
                lf.drawPopupMenuBackground(g, 260, 150);
                const char *items[]{"Verstimmung", "Modulieren mit", "Entfernen: LFO 1 (+25 %)",
                                    "Modulationsseite \xc3\xb6"
                                    "ffnen"};
                for (int i = 0; i < 4; ++i)
                    lf.drawPopupMenuItem(g, {4, 6 + i * 34, 252, 30}, false, true, i == 2, false,
                                         i == 1, juce::String::fromUTF8(items[i]), {}, nullptr,
                                         nullptr);
            }
            juce::PNGImageFormat png;
            auto f = outDir.getChildFile("ui_menu.png");
            f.deleteFile();
            juce::FileOutputStream os(f);
            png.writeImageToStream(img, os);
            std::cout << "wrote " << f.getFullPathName() << std::endl;
        }
        {
            // effects page with some effects switched on (so the diagrams show something)
            for (auto [id, v] : {std::pair<const char *, float>{"fxEchoLevel", 0.5f},
                                 {"fxPartSpread", 70.0f},
                                 {"fxEchoTilt", 10.0f}})
                if (auto *prm = proc->apvts.getParameter(id))
                    prm->setValueNotifyingHost(prm->convertTo0to1(v));
            {
                // own sounds from a chosen folder (not <sample-library>/noise/eigene): read, kept
                // in the state, back to standard
                auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("rysum_own_sounds_test");
                dir.deleteRecursively();
                dir.getChildFile("sub").createDirectory();
                juce::AudioBuffer<float> snd(1, 9600);
                for (int i = 0; i < 9600; ++i)
                    snd.setSample(0, i,
                                  0.3f * std::exp(-static_cast<float>(i) / 900.0f) *
                                      std::sin(static_cast<float>(i) * 0.7f));
                for (auto name : {"a.wav", "sub/b.wav"})
                {
                    juce::WavAudioFormat wav;
                    std::unique_ptr<juce::OutputStream> stream(
                        dir.getChildFile(name).createOutputStream());
                    const auto options = juce::AudioFormatWriterOptions{}
                                             .withSampleRate(48000.0)
                                             .withNumChannels(1)
                                             .withBitsPerSample(24);
                    auto writer = wav.createWriterFor(stream, options);
                    if (writer == nullptr || !writer->writeFromAudioSampleBuffer(snd, 0, 9600))
                    {
                        std::cerr << "Failed to write custom sound fixture: " << name << std::endl;
                        setApplicationReturnValue(1);
                        quit();
                        return;
                    }
                }
                auto waitFor = [&](int n)
                {
                    for (int k = 0; k < 150 && proc->getNumCustomSounds() != n; ++k)
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
                };
                const int before = proc->getNumCustomSounds();
                proc->setCustomFolder(dir);
                waitFor(2);
                const int got = proc->getNumCustomSounds();
                juce::MemoryBlock mb;
                proc->getStateInformation(mb);
                proc->setCustomFolder({});
                waitFor(before);
                proc->setStateInformation(mb.getData(), (int)mb.getSize());
                waitFor(2);
                const bool restored =
                    proc->getCustomFolder() == dir && proc->getNumCustomSounds() == 2;
                shoot(4, "ui_effekte_ordner.png");
                proc->setCustomFolder({});
                waitFor(before);
                std::cout << "own sounds from a chosen folder: read " << got << ", from the state "
                          << restored << ", back to standard "
                          << (!proc->hasOwnCustomFolder() && proc->getNumCustomSounds() == before)
                          << ((got == 2 && restored && !proc->hasOwnCustomFolder()) ? "  ok"
                                                                                    : "  FAIL")
                          << std::endl;
                dir.deleteRecursively();
            }
            shoot(4, "ui_effekte.png");
            for (auto *id : {"fxEchoLevel", "fxPartSpread", "fxEchoTilt"})
                if (auto *prm = proc->apvts.getParameter(id))
                    prm->setValueNotifyingHost(prm->getDefaultValue());
            {
                // second tab: Stimmung & Belichtung
                std::function<juce::Button *(juce::Component *, const juce::String &)> fb =
                    [&](juce::Component *c, const juce::String &t) -> juce::Button *
                {
                    if (!c->isVisible())
                        return nullptr;
                    if (auto *b = dynamic_cast<juce::TextButton *>(c))
                        if (b->getButtonText() == t || b->getButtonText() == rysum::tr(t))
                            return b;
                    for (auto *ch : c->getChildren())
                        if (auto *f = fb(ch, t))
                            return f;
                    return nullptr;
                };
                auto setV = [&](const char *id, float v)
                {
                    if (auto *prm = proc->apvts.getParameter(id))
                        prm->setValueNotifyingHost(prm->convertTo0to1(v));
                };
                setV("fxGhostLevel", -6.0f);
                setV("fxDexMix", 0.5f);
                setV("fxExpoMix", 0.4f);
                if (auto *c = dynamic_cast<RysumContent *>(content))
                {
                    c->showView(4);
                    c->tick();
                }
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
                if (auto *b = fb(content, juce::String::fromUTF8("Stimmung & Belichtung")))
                    b->triggerClick();
                else
                    std::cout << "Stimmung & Belichtung tab button not found  FAIL" << std::endl;
                juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
                shoot(4, "ui_effekte_stimmung_belichtung.png");
                {
                    // third tab: the living organ - a Kalkant, a walking listener, some worn pipes
                    // (the bellows' own size and pace: the patch loaded before this may have brought others)
                    for (auto *id : {"lvBellowsSize", "lvTreadRate"})
                        proc->apvts.getParameter(id)->setValueNotifyingHost(proc->apvts.getParameter(id)->getDefaultValue());
                    setV("lvBellows", 0.8f);
                    setV("lvBlower", 1.0f);
                    setV("lvWalkShape", 4.0f);
                    setV("lvWalkSize", 5.0f);
                    setV("lvWear", 1.0f);
                    for (int k = 0; k < rysum::kNumKeys; ++k)
                        proc->engine.wear[0][(size_t)k] = (float)((k * 7) % 11) / 11.0f;
                    {
                        // the wear belongs to the project, not to a patch
                        juce::MemoryBlock ws;
                        proc->getStateInformation(ws);
                        proc->engine.wear[0][5] = 0.0f;
                        proc->setStateInformation(ws.getData(), (int)ws.getSize());
                        std::cout << "wear in the project state: "
                                  << (std::abs(proc->engine.wear[0][5].load() - 2.0f / 11.0f) <
                                              0.001f
                                          ? "ok"
                                          : "FAIL")
                                  << std::endl;
                    }
                    juce::AudioBuffer<float> lb(36, 512);
                    // (the lowest pressure while the chord sounds: at one instant it may just have been
                    // lifted by a tread; a tread every 3 s, whose phase nobody sets: 7 s hold at least one whole
                    // sinking from tread to tread)
                    float lowest = 1.0f, lowestEarly = 1.0f, emptiest = 1.0f;
                    const auto treads0 = proc->engine.treadCount.load();
                    for (int b2 = 0; b2 < 660; ++b2)
                    {
                        juce::MidiBuffer mb2;
                        if (b2 == 0)
                            for (int m : {48, 55, 60, 64, 67})
                                mb2.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)90), 0);
                        lb.clear(), proc->processBlock(lb, mb2);
                        lowest = juce::jmin(lowest, proc->engine.bellowsNow.load());
                        emptiest = juce::jmin(emptiest, proc->engine.bellowsFillNow.load());
                        if (b2 < 300) lowestEarly = lowest;
                    }
                    if (auto *b = fb(content, "Lebendige Orgel"))
                        b->triggerClick();
                    else
                        std::cout << "Lebendige Orgel tab button not found  FAIL" << std::endl;
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
                    shoot(4, "ui_effekte_lebendige_orgel.png");
                    // the "Summe": EQ and compressor on the output
                    {
                        using rysum::MasterBus;
                        rysum::MasterSettings ms;
                        ms.eqOn = true;
                        ms.midDb = 6.0f;
                        ms.lowDb = -6.0f;
                        const float atMid = MasterBus::responseDb(ms, 48000.0, 1000.0f),
                                    atLow = MasterBus::responseDb(ms, 48000.0, 30.0f),
                                    atHigh = MasterBus::responseDb(ms, 48000.0, 15000.0f);
                        // a 1 kHz tone at 0.25 through it: twice as loud; then the compressor on a
                        // loud tone (0 dBFS, threshold -20 dB, 4:1): about -15 dB
                        auto peakAfter = [](rysum::MasterBus &mb, const rysum::MasterSettings &st, float amp)
                        {
                            mb.prepare(48000.0);
                            std::vector<float> a(48000), b2(48000);
                            for (int i = 0; i < 48000; ++i)
                                a[(size_t)i] = b2[(size_t)i] = amp * std::sin(juce::MathConstants<float>::twoPi * 1000.0f * (float)i / 48000.0f);
                            float *ch[2]{a.data(), b2.data()};
                            for (int i = 0; i < 48000; i += 480)
                            {
                                float *c2[2]{ch[0] + i, ch[1] + i};
                                mb.process(c2, 2, 480, st);
                            }
                            float p = 0.0f;
                            for (int i = 24000; i < 48000; ++i)
                                p = juce::jmax(p, std::abs(a[(size_t)i]));
                            return p;
                        };
                        rysum::MasterBus mb;
                        const float eqPeak = peakAfter(mb, ms, 0.25f);
                        rysum::MasterSettings cs;
                        cs.compOn = true;
                        cs.threshDb = -20.0f;
                        cs.ratio = 4.0f;
                        cs.attackMs = 0.1f; // (the static curve: the detector on every crest)
                        const float compDb = 20.0f * std::log10(peakAfter(mb, cs, 1.0f));
                        const bool ok = std::abs(atMid - 6.0f) < 0.2f && std::abs(atLow + 6.0f) < 0.5f &&
                                        std::abs(atHigh) < 0.3f && std::abs(eqPeak - 0.5f) < 0.03f &&
                                        std::abs(compDb + 15.0f) < 1.0f;
                        std::cout << "Summe: EQ +6 dB at 1 kHz = " << atMid << ", -6 dB low shelf at 30 Hz = " << atLow
                                  << ", 15 kHz = " << atHigh << ", tone 0.25 -> " << eqPeak
                                  << "; compressor 0 dBFS at -20 dB, 4:1 -> " << compDb << " dB"
                                  << (ok ? "  ok" : "  FAIL") << std::endl;
                        proc->apvts.getParameter("mstEqOn")->setValueNotifyingHost(1.0f);
                        proc->apvts.getParameter("mstMidDb")->setValueNotifyingHost(
                            proc->apvts.getParameter("mstMidDb")->convertTo0to1(4.0f));
                        proc->apvts.getParameter("mstCompOn")->setValueNotifyingHost(1.0f);
                        if (auto *b = fb(content, "Summe"))
                            b->triggerClick();
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
                        shoot(4, "ui_effekte_summe.png");
                        for (auto *id : {"mstEqOn", "mstMidDb", "mstCompOn"})
                        {
                            auto *pp = proc->apvts.getParameter(id);
                            pp->setValueNotifyingHost(pp->getDefaultValue());
                        }
                        if (auto *b = fb(content, "Lebendige Orgel"))
                            b->triggerClick();
                    }
                    std::cout << "living organ in the plugin: bellows pressure down to "
                              << lowest << ", listener at "
                              << proc->engine.listenerXNow.load() << " / "
                              << proc->engine.listenerYNow.load() << " m, "
                              << proc->engine.activeVoices.load() << " voices, " << proc->engine.treadCount.load() - treads0
                              << " treads, the bellows down to " << emptiest << " full (in the first 3.2 s: pressure " << lowestEarly << ")"
                              << (lowest < 0.999f ? "  ok" : "  FAIL")
                              << std::endl;
                    juce::MidiBuffer offs;
                    for (int m : {48, 55, 60, 64, 67})
                        offs.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                    lb.clear(), proc->processBlock(lb, offs);
                    for (auto *id :
                         {"lvBellows", "lvBlower", "lvWalkShape", "lvWalkSize", "lvWear"})
                        if (auto *prm = proc->apvts.getParameter(id))
                            prm->setValueNotifyingHost(prm->getDefaultValue());
                    proc->resetWear();
                    for (int b2 = 0; b2 < 60; ++b2)
                    {
                        juce::MidiBuffer none;
                        lb.clear(), proc->processBlock(lb, none);
                    }
                }
                if (auto *b = fb(content, juce::String::fromUTF8("Kl\xc3\xa4nge")))
                    b->triggerClick();
                for (auto *id : {"fxGhostLevel", "fxDexMix", "fxExpoMix"})
                    if (auto *prm = proc->apvts.getParameter(id))
                        prm->setValueNotifyingHost(prm->getDefaultValue());
            }
        }
        {
            // the simulated room: on, a note played, ray tracing done in the background
            auto *P = proc->apvts.getParameter("simOn");
            P->setValueNotifyingHost(1.0f);
            juce::AudioBuffer<float> st(16, 512);
            for (int b = 0; b < 60; ++b)
            {
                juce::MidiBuffer mb;
                if (b == 2)
                    mb.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 0);
                st.clear(), proc->processBlock(st, mb);
            }
            for (int i = 0; i < 40 && !proc->getRoomStatus().contains("Strahlen"); ++i)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
            for (int b = 0; b < 20; ++b)
            {
                juce::MidiBuffer mb;
                st.clear(), proc->processBlock(st, mb);
            } // the engine takes the response
            std::cout << "Saal: " << proc->getRoomStatus()
                      << (proc->getRoomStatus().contains("Strahlen") ? "  ok" : "  FAIL")
                      << std::endl;
            std::cout << "Saal: engine RT " << proc->engine.roomRtLow.load() << " s, tail in use "
                      << proc->engine.tailSerialInUse.load() << ", " << proc->engine.erActive.load()
                      << " sounds with reflections"
                      << (proc->engine.erActive.load() > 0 &&
                                  proc->engine.tailSerialInUse.load() != 0xffffffffu
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            // Lucier mode on: the response of 12 passes is built in the background, the engine
            // takes it
            auto *L = proc->apvts.getParameter("lucOn");
            if (auto *md = proc->apvts.getParameter("lucMode"))
                md->setValueNotifyingHost(1.0f); // live
            L->setValueNotifyingHost(1.0f);
            if (auto *g = proc->apvts.getParameter("lucGen"))
                g->setValueNotifyingHost(g->convertTo0to1(12.0f));
            for (int i = 0; i < 60 && proc->getLucierView().curve.empty(); ++i)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
            for (int b = 0; b < 200; ++b)
            {
                juce::MidiBuffer mb;
                st.clear(), proc->processBlock(st, mb);
            }
            const auto &lv = proc->getLucierView();
            std::cout << "Lucier: " << lv.what << ", gen " << lv.generation << ", "
                      << lv.peaks.size() << " resonances, first "
                      << (lv.peaks.empty() ? 0.0f : lv.peaks[0]) << " Hz, engine level "
                      << proc->engine.lucierLevel.load()
                      << (lv.curve.size() > 10 &&
                                  proc->engine.lucierSerialInUse.load() != 0xffffffffu
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            shoot(2, "ui_saal.png");
            {
                // the piece: record 3 s of the organ, then it plays: the recording, generation 1, 2
                // - by itself, then it ends
                auto setReal = [&](const char *id, float v)
                {
                    if (auto *q = proc->apvts.getParameter(id))
                        q->setValueNotifyingHost(q->convertTo0to1(v));
                };
                setReal("lucGen", 2.0f);
                setReal("lucGap", 0.5f);
                setReal("lucMix", 0.5f);
                setReal("lucRecSrc", 0.0f);
                proc->lucierRecord();
                auto &pc = proc->getLucierPiece();
                const bool modeOk = proc->isLucierPieceMode();
                for (int b = 0; b < 280; ++b) // 3 s
                {
                    juce::MidiBuffer mb;
                    if (b == 10)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                    if (b == 200)
                        mb.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
                    st.clear(), proc->processBlock(st, mb);
                }
                for (int i = 0; i < 20 && proc->getLucierView().curve.empty(); ++i)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
                proc->lucierStopRecording();
                const double recSec = (double)pc.getRecording().size() / pc.recordingRate();
                const bool saved = juce::File(pc.recordingFile).existsAsFile();
                // play it through: blocks of audio, the message thread computing the generations in
                // between
                int maxGen = 0;
                float peak1 = 0.0f;
                bool ended = false;
                for (int b = 0; b < 4000 && !ended; ++b)
                {
                    juce::MidiBuffer mb;
                    st.clear(), proc->processBlock(st, mb);
                    if (b % 8 == 0)
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
                    maxGen = std::max(maxGen, pc.playingGen.load());
                    if (pc.playingGen.load() >= 1)
                        peak1 = std::max(peak1, st.getMagnitude(0, 0, 512));
                    ended = pc.state.load() == rysum::LucierPiece::stFinished;
                }
                std::cout << "Lucier piece: mode " << modeOk << ", recorded " << recSec
                          << " s, saved " << saved << ", reached generation " << maxGen
                          << ", level from gen 1 " << peak1 << ", ended " << ended
                          << ((modeOk && recSec > 1.0 && saved && maxGen == 2 && peak1 > 0.01f &&
                               ended)
                                  ? "  ok"
                                  : "  FAIL")
                          << std::endl;
                proc->lucierPlay();
                for (int b = 0; b < 300; ++b)
                {
                    juce::MidiBuffer mb;
                    st.clear(), proc->processBlock(st, mb);
                    if (b % 8 == 0)
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
                }
                shoot(2, "ui_saal_stueck.png");
                proc->lucierStop();
                juce::File(pc.recordingFile).deleteFile();
                if (auto *md = proc->apvts.getParameter("lucMode"))
                    md->setValueNotifyingHost(1.0f);
            }
            {
                // several rooms: the Gedackt in Saal 2 (a chapel) - its own late reverb is built
                // and used
                auto setReal = [&](const juce::String &id, float v)
                {
                    if (auto *q = proc->apvts.getParameter(id))
                        q->setValueNotifyingHost(q->convertTo0to1(v));
                };
                setReal(RysumProcessor::stopRoomParamId(1), 1.0f);
                setReal("stop1", 1.0f);
                for (int b = 0; b < 40; ++b)
                {
                    juce::MidiBuffer mb;
                    if (b == 1)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                    st.clear(), proc->processBlock(st, mb);
                }
                for (int i = 0; i < 80 && proc->engine.tailSerialInUseR[1].load() == 0xffffffffu;
                     ++i)
                {
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
                    juce::MidiBuffer mb;
                    st.clear(), proc->processBlock(st, mb);
                }
                const int used = proc->engine.roomsUsed.load();
                std::cout << "rooms: used mask " << used << ", room 2 RT "
                          << proc->engine.heard[1].rtLow.load() << " s, tail in use "
                          << proc->engine.tailSerialInUseR[1].load()
                          << (((used & 2) != 0 &&
                               proc->engine.tailSerialInUseR[1].load() != 0xffffffffu &&
                               proc->engine.heard[1].rtLow.load() > 1.0f)
                                  ? "  ok"
                                  : "  FAIL")
                          << std::endl;
                shoot(2, "ui_saal_raeume.png");
                {
                    juce::MidiBuffer mb;
                    mb.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
                    st.clear(), proc->processBlock(st, mb);
                }
                setReal(RysumProcessor::stopRoomParamId(1), 0.0f);
            }
            {
                // floor plans: L-shape, cross, drawn - the late reverb is rebuilt for each, the
                // page shows the plan
                L->setValueNotifyingHost(0.0f);
                auto setReal = [&](const juce::String &id, float v)
                {
                    if (auto *q = proc->apvts.getParameter(id))
                        q->setValueNotifyingHost(q->convertTo0to1(v));
                };
                auto settle = [&]
                {
                    for (int b = 0; b < 30; ++b)
                    {
                        juce::MidiBuffer mb;
                        st.clear(), proc->processBlock(st, mb);
                    }
                    for (int i = 0; i < 40; ++i)
                    {
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
                        juce::MidiBuffer mb;
                        st.clear(), proc->processBlock(st, mb);
                    }
                };
                const float rtBox = proc->engine.roomRtLow.load();
                const juce::String names[]{"l", "kreuz", "rund", "gezeichnet"};
                const int shapes[]{rysum::shapeL, rysum::shapeCross, rysum::shapeRound,
                                   rysum::shapeDrawn};
                for (int i = 0; i < 4; ++i)
                {
                    setReal("simShape", (float)shapes[i]);
                    setReal("simShapeAmt", 0.7f);
                    {
                        juce::MidiBuffer mb;
                        mb.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 0);
                        st.clear(), proc->processBlock(st, mb);
                    }
                    settle();
                    std::cout << "Saal plan " << names[i] << ": RT "
                              << proc->engine.roomRtLow.load() << " s (shoebox " << rtBox << " s), "
                              << proc->engine.erActive.load() << " sounds with reflections, "
                              << proc->getRoomStatus() << std::endl;
                    shoot(2, "ui_saal_plan_" + names[i] + ".png");
                }
                // the drawn plan goes through the project state
                rysum::FloorPlan d;
                d.n = 5;
                const float xs[]{0.0f, 1.0f, 0.8f, 0.3f, 0.1f}, ys[]{0.1f, 0.0f, 1.0f, 0.85f, 0.6f};
                for (int k = 0; k < 5; ++k)
                {
                    d.x[(size_t)k] = xs[k];
                    d.y[(size_t)k] = ys[k];
                }
                proc->setDrawnPlan(2, d);
                juce::MemoryBlock mb2;
                proc->getStateInformation(mb2);
                proc->setDrawnPlan(2, rysum::defaultDrawnPlan());
                proc->setStateInformation(mb2.getData(), (int)mb2.getSize());
                const auto &back = proc->getDrawnPlan(2);
                std::cout << "drawn floor plan: " << back.n << " corners after the state round trip"
                          << ((back.n == 5 && std::abs(back.x[2] - 0.8f) < 1e-3f &&
                               proc->engine.getDrawnPlan(2).n == 5)
                                  ? "  ok"
                                  : "  FAIL")
                          << std::endl;
                setReal("simShape", 0.0f);
                setReal("simShapeAmt", 0.5f);
                L->setValueNotifyingHost(1.0f);
            }
            L->setValueNotifyingHost(0.0f);
            {
                juce::MidiBuffer mb;
                mb.addEvent(juce::MidiMessage::noteOff(1, 64), 0);
                st.clear(), proc->processBlock(st, mb);
            }
            P->setValueNotifyingHost(0.0f);
        }

        if (auto *c = dynamic_cast<RysumContent *>(content))
        {
            // MIDI buttons -> buttons on screen ("MIDI-Tasten zuordnen"), and the immersive 3D view
            juce::AudioBuffer<float> st(16, 512);
            auto send = [&](const juce::MidiMessage &m)
            {
                juce::MidiBuffer mb;
                mb.addEvent(m, 0);
                st.clear(), proc->processBlock(st, mb);
            };
            auto pump = [&]
            {
                c->tick();
                juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
            };
            auto &learn = c->buttonLearn();
            // every button of every page has a path of its own that leads back to it
            int count = 0, wrong = 0;
            {
                juce::StringArray seen;
                std::function<void(juce::Component *)> each = [&](juce::Component *p)
                {
                    for (auto *ch : p->getChildren())
                    {
                        if (auto *b = dynamic_cast<juce::Button *>(ch))
                        {
                            const auto path = rysum::ui::buttonPath(*c, *b);
                            ++count;
                            if (path.isEmpty() || seen.contains(path) ||
                                rysum::ui::findButton(*c, path) != b)
                                ++wrong;
                            seen.add(path);
                        }
                        each(ch);
                    }
                };
                each(c);
            }
            std::cout << "MIDI-Tasten: " << count << " buttons, " << wrong
                      << " without a path of their own" << (count > 100 && wrong == 0 ? "  ok" : "  FAIL")
                      << std::endl;
            // a button without a parameter (the page "Klang"): a controller button clicks it
            c->showView(0);
            auto *tab = rysum::ui::findButton(*c, "@seite-3");
            bool tabOk = false;
            juce::String tabName;
            if (tab != nullptr)
            {
                c->startButtonLearn();
                const bool waits = learn.learn(*tab);
                send(juce::MidiMessage::controllerEvent(1, 30, 127));
                send(juce::MidiMessage::controllerEvent(1, 30, 0));
                pump();
                tabName = learn.mappingOf(*tab);
                const bool notYet = !tab->getToggleState(); // (assigning does not operate)
                c->stopButtonLearn();
                send(juce::MidiMessage::controllerEvent(1, 30, 127));
                send(juce::MidiMessage::controllerEvent(1, 30, 0));
                pump();
                tabOk = waits && notYet && tab->getToggleState() && tabName.startsWith("CC 30");
            }
            std::cout << "MIDI-Tasten: CC -> page button: \"" << tabName << "\""
                      << (tabOk ? "  ok" : "  FAIL") << std::endl;
            // a switch with a parameter ("Saal an"), learned from a pad that sends a note: the
            // note flips the parameter and plays no pipe
            {
                juce::Button *sw = nullptr;
                std::function<void(juce::Component *)> each = [&](juce::Component *p)
                {
                    for (auto *ch : p->getChildren())
                    {
                        if (auto *b = dynamic_cast<juce::Button *>(ch))
                            if (b->getProperties()["midiParam"].toString() == "simOn")
                                sw = b;
                        each(ch);
                    }
                };
                each(c);
                bool ok = false;
                juce::String name;
                if (sw != nullptr)
                {
                    auto *q = proc->apvts.getParameter("simOn");
                    const float before = q->getValue();
                    c->startButtonLearn();
                    learn.learn(*sw);
                    send(juce::MidiMessage::noteOn(10, 36, (juce::uint8)100));
                    send(juce::MidiMessage::noteOff(10, 36));
                    pump();
                    name = learn.mappingOf(*sw);
                    c->stopButtonLearn();
                    const bool same = std::abs(q->getValue() - before) < 0.01f;
                    const int heldBefore = proc->keyboardState.isNoteOn(10, 36) ? 1 : 0;
                    send(juce::MidiMessage::noteOn(10, 36, (juce::uint8)100));
                    const bool silent = !proc->keyboardState.isNoteOn(10, 36);
                    send(juce::MidiMessage::noteOff(10, 36));
                    pump();
                    const bool flipped = std::abs(q->getValue() - before) > 0.5f;
                    // ... and it goes through the project
                    juce::MemoryBlock state;
                    proc->getStateInformation(state);
                    learn.forget(*sw);
                    const bool gone = learn.mappingOf(*sw).isEmpty();
                    proc->setStateInformation(state.getData(), (int)state.getSize());
                    pump();
                    const bool back = learn.mappingOf(*sw) == name && tab != nullptr &&
                                      learn.mappingOf(*tab) == tabName;
                    ok = same && heldBefore == 0 && silent && flipped && gone && back &&
                         name.startsWith("Note");
                    std::cout << "MIDI-Tasten: note -> switch: \"" << name << "\"  not while assigning "
                              << same << ", silent " << silent << ", flipped " << flipped
                              << ", saved " << (gone && back) << (ok ? "  ok" : "  FAIL")
                              << std::endl;
                    learn.forget(*sw);
                    q->setValueNotifyingHost(before);
                }
                else
                    std::cout << "MIDI-Tasten: switch not found  FAIL" << std::endl;
            }
            // the page of assignments, as a picture
            c->showView(0);
            c->startButtonLearn();
            shoot(0, "ui_midi_tasten.png");
            c->stopButtonLearn();
            // the 3D view: a held button (Q Greifen) follows the MIDI button; "Immersiv" shows
            // nothing but the picture, over the whole window
            std::function<rysum::ui::WalkView *(juce::Component *)> findWalk =
                [&](juce::Component *p) -> rysum::ui::WalkView *
            {
                if (auto *w = dynamic_cast<rysum::ui::WalkView *>(p))
                    return w;
                for (auto *ch : p->getChildren())
                    if (auto *f = findWalk(ch))
                        return f;
                return nullptr;
            };
            if (auto *wv = findWalk(c))
            {
                wv->setTestMode(true);
                c->showView(8);
                auto *grab = dynamic_cast<rysum::ui::HoldButton *>(
                    rysum::ui::findButton(*c, "@begehen/Q Greifen"));
                bool holdOk = false;
                if (grab != nullptr)
                {
                    c->startButtonLearn();
                    learn.learn(*grab);
                    send(juce::MidiMessage::controllerEvent(1, 31, 127));
                    send(juce::MidiMessage::controllerEvent(1, 31, 0));
                    pump();
                    c->stopButtonLearn();
                    send(juce::MidiMessage::controllerEvent(1, 31, 127));
                    c->tick();
                    const bool down = grab->held();
                    send(juce::MidiMessage::controllerEvent(1, 31, 0));
                    c->tick();
                    holdOk = down && !grab->held();
                    learn.forget(*grab);
                }
                std::cout << "MIDI-Tasten: held button follows the MIDI button"
                          << (holdOk ? "  ok" : "  FAIL") << std::endl;
                const auto windowed = wv->getBounds();
                wv->setImmersive(true);
                int visibleChildren = 0;
                for (auto *ch : wv->getChildren())
                    visibleChildren += ch->isVisible() ? 1 : 0;
                const bool fills = wv->getBounds() == c->getLocalBounds();
                shoot(8, "ui_begehen_immersiv.png");
                const bool stays = wv->isImmersive();
                wv->setImmersive(false);
                int shownAgain = 0;
                for (auto *ch : wv->getChildren())
                    shownAgain += ch->isVisible() ? 1 : 0;
                std::cout << "Begehen immersiv: fills the window " << fills << ", controls shown "
                          << visibleChildren << ", afterwards " << shownAgain
                          << (fills && stays && visibleChildren == 0 && shownAgain > 10 &&
                                      wv->getBounds() == windowed
                                  ? "  ok"
                                  : "  FAIL")
                          << std::endl;
            }
            if (tab != nullptr)
                learn.forget(*tab);
            c->showView(0);
        }

        {
            // the 3D Saal's illusions through the whole plugin: Zeit als Entfernung (the memory is
            // made by the timer, the output falls back in time), Hoerraum (the late reverb is
            // built for the larger room), Fluestern (the ears' difference at the output)
            auto setReal = [&](const char *id, float v)
            {
                if (auto *q = proc->apvts.getParameter(id))
                    q->setValueNotifyingHost(q->convertTo0to1(v));
            };
            juce::AudioBuffer<float> st(16, 512);
            auto run = [&](int blocks, std::initializer_list<int> on, double *l = nullptr, double *r = nullptr)
            {
                for (int b = 0; b < blocks; ++b)
                {
                    juce::MidiBuffer mb;
                    if (b == 0)
                        for (int n : on)
                            mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                    st.clear(), proc->processBlock(st, mb);
                    for (int i = 0; i < 512 && l != nullptr; ++i)
                    {
                        *l += (double)st.getSample(0, i) * st.getSample(0, i);
                        *r += (double)st.getSample(1, i) * st.getSample(1, i);
                    }
                }
            };
            auto pumpRun = [&](int times)
            {
                for (int i = 0; i < times; ++i)
                {
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
                    run(8, {});
                }
            };
            auto off = [&]
            {
                juce::MidiBuffer mb;
                for (int n : {48, 55, 60})
                    mb.addEvent(juce::MidiMessage::noteOff(1, n), 0);
                st.clear(), proc->processBlock(st, mb);
            };
            // Zeit als Entfernung
            setReal("lvListenY", 8.0f);
            setReal("lvTimeDepth", 10.0f);
            run(8, {48, 55, 60});
            pumpRun(40); // (~3.4 s of sound, the timer in between)
            const float back = proc->timeBackNow.load();
            double pastL = 0, pastR = 0;
            run(20, {}, &pastL, &pastR); // (so far back nothing was played yet: silence)
            setReal("lvTimeDepth", 0.0f);
            pumpRun(40);
            double nowL = 0, nowR = 0;
            run(20, {}, &nowL, &nowR);
            std::cout << "Zeit als Entfernung (plugin): hearing " << back << " s back; energy there " << pastL + pastR
                      << ", back in the present " << nowL + nowR << ", then " << proc->timeBackNow.load() << " s back"
                      << (back > 3.0f && pastL + pastR < 1.0e-6 * (nowL + nowR) && nowL + nowR > 1.0e-4 &&
                                  proc->timeBackNow.load() == 0.0f
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            setReal("lvListenY", 0.0f);
            off();
            // Hoerraum: the Saal's late reverb (ray-traced) for a room four times the size
            setReal("simOn", 1.0f);
            pumpRun(60);
            const float rtSeen = proc->engine.heard[0].rtLow.load();
            setReal("lvRoomHear", 4.0f);
            pumpRun(120);
            const float rtHeard = proc->engine.heard[0].rtLow.load();
            setReal("lvRoomHear", 1.0f);
            pumpRun(60);
            std::cout << "Hoerraum (plugin): reverb time as seen " << rtSeen << " s, four times the size " << rtHeard
                      << " s, back " << proc->engine.heard[0].rtLow.load() << " s"
                      << (rtSeen > 0.2f && rtHeard > 2.0f * rtSeen &&
                                  std::abs(proc->engine.heard[0].rtLow.load() - rtSeen) < 0.1f * rtSeen
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            setReal("simOn", 0.0f);
            // Fluestern: binaural, the stop's pipes half a metre to the left, the listener walks
            // up to 15 cm - the left ear gains much more than the right
            auto *out = proc->apvts.getParameter("output");
            const float outBefore = out->getValue();
            out->setValueNotifyingHost(out->convertTo0to1((float)RysumProcessor::kBinauralOutput));
            for (int t = 0; t < 100 && !proc->outputReady(); ++t) // (its own decoder: made when needed)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
            if (proc->binauralReady())
            {
                std::array<float, rysum::kNumKeys> az{}, dist{};
                for (int k = 0; k < rysum::kNumKeys; ++k)
                {
                    az[(size_t)k] = proc->engine.baseAz[0][(size_t)k].load();
                    dist[(size_t)k] = proc->engine.baseDist[0][(size_t)k].load();
                    proc->engine.baseAz[0][(size_t)k] = 90.0f;
                    proc->engine.baseEl[0][(size_t)k] = 0.0f;
                    proc->engine.baseDist[0][(size_t)k] = 0.5f;
                }
                setReal("lvListenX", -0.35f);
                auto ears = [&](float whisper)
                {
                    setReal("lvWhisper", whisper);
                    run(40, {60});
                    double l = 0, r = 0;
                    run(60, {}, &l, &r);
                    juce::MidiBuffer mb;
                    mb.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
                    st.clear(), proc->processBlock(st, mb);
                    run(80, {});
                    return std::make_pair(10.0 * std::log10(juce::jmax(1e-30, l)), 10.0 * std::log10(juce::jmax(1e-30, r)));
                };
                const auto without = ears(0.0f), with = ears(1.0f);
                std::cout << "Fluestern (plugin, binaural): left - right without " << without.first - without.second
                          << " dB, with " << with.first - with.second << " dB; the left ear changes by "
                          << with.first - without.first << " dB"
                          << (with.first - with.second > without.first - without.second + 6.0
                                  ? "  ok"
                                  : "  FAIL")
                          << std::endl;
                setReal("lvWhisper", 0.0f);
                setReal("lvListenX", 0.0f);
                for (int k = 0; k < rysum::kNumKeys; ++k)
                {
                    proc->engine.baseAz[0][(size_t)k] = az[(size_t)k];
                    proc->engine.baseDist[0][(size_t)k] = dist[(size_t)k];
                }
                out->setValueNotifyingHost(outBefore);
                pumpRun(10);
            }
            else
            {
                std::cout << "Fluestern (plugin): no binaural decoder  FAIL" << std::endl;
                out->setValueNotifyingHost(outBefore);
            }
        }

        {
            // "Begehen": the Saal in 3D. A chord sounds; walking moves the listener in the engine;
            // a model loads and goes through the project state
            auto setReal = [&](const char *id, float v)
            {
                if (auto *q = proc->apvts.getParameter(id))
                    q->setValueNotifyingHost(q->convertTo0to1(v));
            };
            setReal("simOn", 1.0f);
            juce::AudioBuffer<float> st(16, 512);
            auto run = [&](int blocks, std::initializer_list<int> on)
            {
                for (int b = 0; b < blocks; ++b)
                {
                    juce::MidiBuffer mb;
                    if (b == 0)
                        for (int n : on)
                            mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                    st.clear(), proc->processBlock(st, mb);
                }
            };
            std::function<rysum::ui::WalkView *(juce::Component *)> findWalk =
                [&](juce::Component *c) -> rysum::ui::WalkView *
            {
                if (auto *w = dynamic_cast<rysum::ui::WalkView *>(c))
                    return w;
                for (auto *ch : c->getChildren())
                    if (auto *f = findWalk(ch))
                        return f;
                return nullptr;
            };
            auto *wv = findWalk(content);
            if (wv != nullptr)
                wv->setTestMode(true);
            for (int i = 0; i < 4; ++i)
                proc->walkPose[(size_t)i] = 0.0f;
            proc->clearWalkModel();
            if (auto *c = dynamic_cast<RysumContent *>(content))
                c->showView(8);
            run(30, {48, 55, 60, 64, 67});
            shoot(8, "ui_begehen.png");
            std::cout << "Begehen: view on " << proc->engine.viewWalkOn.load()
                      << (proc->engine.viewWalkOn.load() && wv != nullptr ? "  ok" : "  FAIL")
                      << std::endl;
            if (wv != nullptr)
            {
                // two seconds forwards, then turned to the left by 90 degrees: the engine's
                // listener follows
                for (int i = 0; i < 40; ++i)
                    wv->stepForTest(0.05, true, false, false, false, 0.0f);
                run(40, {});
                const float wy = proc->engine.viewY.load(), ly = proc->engine.listenerYNow.load();
                std::cout << "Begehen: walked " << wy << " m forwards, listener in the engine "
                          << ly << " m"
                          << (wy > 2.5f && std::abs(ly - wy) < 0.1f ? "  ok" : "  FAIL")
                          << std::endl;
                wv->stepForTest(0.05, false, false, false, false, 90.0f);
                std::cout << "Begehen: yaw " << proc->engine.viewYaw.load()
                          << (std::abs(proc->engine.viewYaw.load() - 90.0f) < 0.01f ? "  ok"
                                                                                    : "  FAIL")
                          << std::endl;
                shoot(8, "ui_begehen_gedreht.png");
                // a room model (OBJ, z up): the small chapel from Walk3D
                auto objFile = outDir.getChildFile("test_kapelle.obj");
                objFile.replaceWithText(rysum::makeTestObj());
                proc->walkZUp = true;
                wv->loadModelForTest(objFile);
                for (int i = 0; i < 4; ++i)
                    proc->walkPose[(size_t)i] = 0.0f;
                if (auto *c = dynamic_cast<RysumContent *>(content))
                {
                    c->showView(2);
                    c->showView(8);
                }
                auto m = proc->getWalkMesh();
                std::cout << "Begehen: model " << (m ? (int)m->tris.size() : 0) << " triangles, "
                          << (m ? m->size.x : 0.0f) << " x " << (m ? m->size.y : 0.0f) << " x "
                          << (m ? m->size.z : 0.0f) << " m"
                          << (m && m->tris.size() == 16 * 12 &&
                                      std::abs(m->size.x - 12.8f) < 0.01f &&
                                      std::abs(m->size.z - 9.2f) < 0.01f
                                  ? "  ok"
                                  : "  FAIL")
                          << std::endl;
                shoot(8, "ui_begehen_modell.png");
                juce::MemoryBlock mb;
                proc->getStateInformation(mb);
                proc->clearWalkModel();
                proc->setStateInformation(mb.getData(), (int)mb.getSize());
                std::cout << "Begehen: model after the state round trip "
                          << (proc->getWalkMesh() != nullptr ? "loaded" : "missing")
                          << (proc->getWalkMesh() != nullptr && proc->walkZUp ? "  ok" : "  FAIL")
                          << std::endl;
                {
                    // the same file read with Y up (the usual OBJ convention): its height becomes
                    // the length
                    juce::String e;
                    auto m2 = rysum::loadObjRoom(objFile, false, 1.0f, e);
                    std::cout << "Begehen: read with Y up " << (m2 ? m2->size.x : 0.0f) << " x "
                              << (m2 ? m2->size.y : 0.0f) << " x " << (m2 ? m2->size.z : 0.0f)
                              << " m"
                              << (m2 && std::abs(m2->size.x - 12.8f) < 0.01f &&
                                          std::abs(m2->size.y - 9.2f) < 0.01f &&
                                          std::abs(m2->size.z - 24.8f) < 0.01f
                                      ? "  ok"
                                      : "  FAIL")
                              << std::endl;
                    // no line end after the last face, decimals (read the same whatever the locale)
                    auto f2 = outDir.getChildFile("test_dreieck.obj");
                    f2.replaceWithText("v 0 0 0\nv 1.5 0 0\nv 0 2.25 0.5\nf 1 2 3");
                    auto m3 = rysum::loadObjRoom(f2, true, 1.0f, e);
                    std::cout << "Begehen: one triangle without a final line end: "
                              << (m3 ? (int)m3->tris.size() : 0) << ", " << (m3 ? m3->size.x : 0.0f)
                              << " x " << (m3 ? m3->size.y : 0.0f) << " x "
                              << (m3 ? m3->size.z : 0.0f)
                              << (m3 && m3->tris.size() == 1 &&
                                          std::abs(m3->size.x - 1.5f) < 1e-4f &&
                                          std::abs(m3->size.y - 2.25f) < 1e-4f
                                      ? "  ok"
                                      : "  FAIL")
                              << std::endl;
                }
                {
                    // speed: a model at the limit (200 x 200 quads = 80,000 triangles, a wavy floor
                    // over 24 m), painted 20 times
                    juce::MemoryOutputStream os;
                    const int N = 200;
                    for (int y = 0; y <= N; ++y)
                        for (int x = 0; x <= N; ++x)
                            os << "v " << juce::String(x * 0.12f, 3) << " "
                               << juce::String(y * 0.12f, 3) << " "
                               << juce::String(0.4f * std::sin(x * 0.2f) * std::cos(y * 0.17f), 3)
                               << "\n";
                    for (int y = 0; y < N; ++y)
                        for (int x = 0; x < N; ++x)
                        {
                            const int a = y * (N + 1) + x + 1;
                            os << "f " << a << " " << a + 1 << " " << a + N + 2 << " " << a + N + 1
                               << "\n";
                        }
                    auto big = outDir.getChildFile("test_gross.obj");
                    big.replaceWithText(os.toString());
                    proc->loadWalkModel(big, true, 1.0f);
                    auto mb3 = proc->getWalkMesh();
                    juce::Image frame(juce::Image::ARGB, wv->getWidth(), wv->getHeight(), true);
                    const double t0 = juce::Time::getMillisecondCounterHiRes();
                    for (int i = 0; i < 20; ++i)
                    {
                        juce::Graphics g(frame);
                        wv->paintEntireComponent(g, false);
                    }
                    const double ms = (juce::Time::getMillisecondCounterHiRes() - t0) / 20.0;
                    std::cout << "Begehen: " << (mb3 ? (int)mb3->tris.size() : 0)
                              << " triangles: " << ms << " ms per frame (" << wv->renderWidth()
                              << " px wide)"
                              << (mb3 && mb3->tris.size() == 80000 ? "  ok" : "  FAIL")
                              << std::endl;
                }
                proc->clearWalkModel();
                {
                    // the Saal's own room with all eight stops on and a chord sounding: the frame
                    // time at full resolution, then the way the app runs it (the resolution
                    // adapting), for the Saal and for the largest model
                    std::array<float, rysum::kNumStops> stopWas{};
                    for (int s = 0; s < rysum::kNumStops; ++s)
                    {
                        stopWas[(size_t)s] =
                            proc->apvts.getRawParameterValue(RysumProcessor::stopParamId(s))
                                ->load();
                        setReal(RysumProcessor::stopParamId(s).toRawUTF8(), 1.0f);
                    }
                    run(20, {48, 55, 60, 64, 67});
                    if (auto *c = dynamic_cast<RysumContent *>(content))
                    {
                        c->showView(2);
                        c->showView(8);
                    }
                    juce::Image frame(juce::Image::ARGB, wv->getWidth(), wv->getHeight(), true);
                    double t0 = juce::Time::getMillisecondCounterHiRes();
                    for (int i = 0; i < 20; ++i)
                    {
                        juce::Graphics g(frame);
                        wv->paintEntireComponent(g, false);
                    }
                    double ms = (juce::Time::getMillisecondCounterHiRes() - t0) / 20.0;
                    std::cout << "Begehen: all stops: " << ms << " ms per frame (geometry "
                              << wv->geometryMs() << " ms, 3D total " << wv->frameMs() << " ms, "
                              << wv->renderStats() << ", " << wv->renderWidth() << " px wide)"
                              << (wv->renderWidth() >= wv->getWidth() ? "  ok" : "  FAIL")
                              << std::endl;
                    wv->setTestMode(false);
                    for (int i = 0; i < 100; ++i)
                    {
                        juce::Graphics g(frame);
                        wv->paintEntireComponent(g, false);
                    }
                    std::cout << "Begehen: adapting, the Saal settles at " << wv->renderWidth()
                              << " px wide (3D " << wv->frameMs() << " ms, geometry "
                              << wv->geometryMs() << " ms)"
                              << (wv->renderWidth() >= (int)(0.4f * (float)wv->getWidth())
                                      ? "  ok"
                                      : "  FAIL")
                              << std::endl;
                    proc->loadWalkModel(outDir.getChildFile("test_gross.obj"), true, 1.0f);
                    for (int i = 0; i < 100; ++i)
                    {
                        juce::Graphics g(frame);
                        wv->paintEntireComponent(g, false);
                    }
                    std::cout << "Begehen: adapting, 80,000 triangles settle at "
                              << wv->renderWidth() << " px wide (3D " << wv->frameMs()
                              << " ms, geometry " << wv->geometryMs() << " ms)"
                              << (wv->renderWidth() >= (int)(0.4f * (float)wv->getWidth())
                                      ? "  ok"
                                      : "  FAIL")
                              << std::endl;
                    proc->clearWalkModel();
                    wv->setTestMode(true);
                    for (int s = 0; s < rysum::kNumStops; ++s)
                        setReal(RysumProcessor::stopParamId(s).toRawUTF8(), stopWas[(size_t)s]);
                    shoot(8, "ui_begehen_alle.png");
                }
                // what the walls look like follows the absorption (the Saal page's materials)
                {
                    const bool okM =
                        rysum::wallMaterial(0.5f, 0.85f, 0.3f).kind == rysum::Material::curtain &&
                        rysum::wallMaterial(0.12f, 0.55f, 0.3f).kind == rysum::Material::wood &&
                        rysum::wallMaterial(0.02f, 0.3f, 0.3f).kind == rysum::Material::stone &&
                        rysum::wallMaterial(0.04f, 0.1f, 0.3f, true).kind == rysum::Material::glass &&
                        rysum::wallMaterial(0.0f, 0.0f, 0.0f, true).kind == rysum::Material::mirror &&
                        // (the sliders alone never make glass or mirrors: the defaults are stone)
                        rysum::wallMaterial(0.06f, 0.15f, 0.3f).kind == rysum::Material::stone &&
                        rysum::wallMaterial(0.04f, 0.1f, 0.3f).kind != rysum::Material::glass &&
                        rysum::wallMaterial(0.5f, 0.85f, 0.3f).tone <
                            rysum::wallMaterial(0.02f, 0.3f, 0.3f).tone;
                    std::cout << "Begehen: materials from the absorption (curtain, wood, stone, "
                                 "glass, mirror only when chosen, the default room stone; curtain darker than stone)"
                              << (okM ? "  ok" : "  FAIL") << std::endl;
                    const struct
                    {
                        float aw, af, hi;
                        const char *name;
                    } looks[]{{0.5f, 0.35f, 0.85f, "vorhang"},
                              {0.12f, 0.15f, 0.55f, "holz"},
                              {0.04f, 0.06f, 0.1f, "glas"}};
                    for (auto &lk : looks)
                    {
                        setReal("simAbs", lk.aw);
                        setReal("simAbsFloor", lk.af);
                        setReal("simHigh", lk.hi);
                        run(4, {});
                        shoot(8, juce::String("ui_begehen_") + lk.name + ".png");
                    }
                    setReal("simAbs", 0.1f);
                    setReal("simAbsFloor", 0.25f);
                    setReal("simHigh", 0.5f);
                }
                // a cross-shaped church: walked (held inside the walls, as when walking) into an
                // arm until pipes are out of sight
                {
                    setReal("simShape", (float)rysum::shapeCross);
                    setReal("simShapeAmt", 0.8f);
                    for (int i = 0; i < 4; ++i)
                        proc->walkPose[(size_t)i] = 0.0f;
                    if (auto *c = dynamic_cast<RysumContent *>(content))
                    {
                        c->showView(2);
                        c->showView(8);
                    }
                    run(10, {});
                    int bestHidden = 0;
                    float bx = 0, by = 0;
                    // (a snake over the grid: the listener walks - at most 6 m/s - from one point
                    // to the next)
                    for (int ix = 0; ix <= 14; ++ix)
                        for (int j = 0; j <= 13; ++j)
                        {
                            const float ox = -7.0f + (float)ix,
                                        oy = (ix % 2 == 0) ? -10.0f + (float)j : 3.0f - (float)j;
                            wv->setPoseForTest(ox, oy, 0.0f);
                            run(24, {});
                            const int hid = proc->engine.hiddenNow.load();
                            if (hid > bestHidden)
                            {
                                bestHidden = hid;
                                bx = proc->walkPose[0].load();
                                by = proc->walkPose[1].load();
                            }
                        }
                    // look towards the crossing (the middle of the plan)
                    const float W = proc->engine.heard[0].W.load(),
                                L = proc->engine.heard[0].L.load();
                    const float hx = proc->engine.heard[0].Lx.load() * W,
                                hy = proc->engine.heard[0].Ly.load() * L;
                    const float dx = 0.5f * W - (hx + bx), dy = 0.5f * L - (hy + by);
                    wv->setPoseForTest(bx, by, juce::radiansToDegrees(std::atan2(-dx, dy)));
                    run(400, {}); // (walks back there)
                    std::cout << "Begehen: cross-shaped plan, at " << bx << " / " << by << " m "
                              << proc->engine.hiddenNow.load()
                              << " sounding pipes heard around the corner"
                              << (proc->engine.hiddenNow.load() > 0 ? "  ok" : "  FAIL")
                              << std::endl;
                    shoot(8, "ui_begehen_kreuz.png");
                    setReal("simShape", 0.0f);
                    setReal("simShapeAmt", 0.5f);
                    for (int i = 0; i < 4; ++i)
                        proc->walkPose[(size_t)i] = 0.0f;
                }
                // room motion: the Praestant flies, the Gedackt falls, and they knock (through the whole processor)
                {
                    setReal (RysumProcessor::stopParamId (1).toRawUTF8(), 1.0f);
                    setReal (RysumProcessor::motionParamId (0).toRawUTF8(), (float) rysum::Motion::Flight);
                    setReal (RysumProcessor::motionParamId (1).toRawUTF8(), (float) rysum::Motion::Fall);
                    setReal (RysumProcessor::rateParamId (0).toRawUTF8(), 0.5f);
                    setReal (RysumProcessor::rateParamId (1).toRawUTF8(), 0.6f);
                    setReal ("lvImpLevel", 0.0f); setReal ("lvImpSrc", 1.0f);
                    const uint32_t before = proc->engine.impactCount.load();
                    run (300, { 48, 55, 60, 64, 67 });
                    const uint32_t knocks = proc->engine.impactCount.load() - before;
                    float maxPeak = 0.0f;
                    {
                        juce::AudioBuffer<float> st2 (16, 512);
                        for (int b = 0; b < 100; ++b) { juce::MidiBuffer mb; st2.clear(); proc->processBlock (st2, mb); maxPeak = juce::jmax (maxPeak, st2.getMagnitude (0, 512)); }
                    }
                    rysum::Vec3f q;
                    std::cout << "room motion: " << knocks << " knocks in 3.2 s, output peak " << juce::Decibels::gainToDecibels (maxPeak) << " dB, body shown "
                              << (proc->engine.bodyAt (1, 10, q) ? "yes" : "no") << (knocks > 5 && proc->engine.bodyAt (1, 10, q) && maxPeak < 4.0f ? "  ok" : "  FAIL") << std::endl;
                    shoot (8, "ui_begehen_flug.png");
                    shoot (2, "ui_saal_flug.png");
                    if (auto* c = dynamic_cast<RysumContent*> (content)) c->showView (4);
                    std::function<juce::TextButton* (juce::Component*)> liveTab = [&] (juce::Component* c) -> juce::TextButton*
                    {
                        if (auto* b = dynamic_cast<juce::TextButton*> (c)) if (b->getButtonText() == "Lebendige Orgel" || b->getButtonText() == rysum::tr("Lebendige Orgel")) return b;
                        for (auto* ch : c->getChildren()) if (auto* f = liveTab (ch)) return f;
                        return nullptr;
                    };
                    if (auto* b = liveTab (content)) b->triggerClick();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
                    shoot (4, "ui_effekte_aufprall.png");
                    setReal (RysumProcessor::motionParamId (0).toRawUTF8(), 0.0f); setReal (RysumProcessor::motionParamId (1).toRawUTF8(), 0.0f);
                    setReal (RysumProcessor::stopParamId (1).toRawUTF8(), 0.0f);
                    setReal ("lvImpLevel", -60.0f); setReal ("lvImpSrc", 0.0f);
                }
            }
            if (auto *c = dynamic_cast<RysumContent *>(content))
                c->showView(2);
            std::cout << "Begehen: leaving the view gives the listener back "
                      << (proc->engine.viewWalkOn.load() ? "no" : "yes")
                      << (!proc->engine.viewWalkOn.load() ? "  ok" : "  FAIL") << std::endl;
            juce::MidiBuffer off;
            for (int n : {48, 55, 60, 64, 67})
                off.addEvent(juce::MidiMessage::noteOff(1, n), 0);
            st.clear(), proc->processBlock(st, off);
            setReal("simOn", 0.0f);
        }

        {
            // scenes: A with a soft Gedackt, B louder with more wind leaks; half way glides,
            // switches change at the middle
            auto setReal = [&](const char *id, float v)
            {
                if (auto *q = proc->apvts.getParameter(id))
                    q->setValueNotifyingHost(q->convertTo0to1(v));
            };
            auto real = [&](const char *id)
            { return proc->apvts.getRawParameterValue(id)->load(); };
            setReal("vol1", -10.0f);
            setReal("fxLeakLevel", 0.0f);
            setReal("tremOn", 0.0f);
            setReal("sceneMorph", 0.0f);
            proc->storeScene(0);
            setReal("vol1", 2.0f);
            setReal("fxLeakLevel", 0.8f);
            setReal("tremOn", 1.0f);
            proc->storeScene(1);
            const float master0 = real("master");
            setReal("sceneMorph", 0.25f);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(150);
            const float v25 = real("vol1"), t25 = real("tremOn");
            setReal("sceneMorph", 0.75f);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(150);
            const float v75 = real("vol1"), t75 = real("tremOn"), l75 = real("fxLeakLevel");
            // stored in the state
            juce::MemoryBlock mb;
            proc->getStateInformation(mb);
            proc->clearScene(0);
            proc->clearScene(1);
            proc->setStateInformation(mb.getData(), (int)mb.getSize());
            const bool kept =
                proc->isSceneStored(0) && proc->isSceneStored(1) && !proc->isSceneStored(2);
            std::cout << "scenes: at 25 % vol " << v25 << " dB trem " << t25 << ", at 75 % vol "
                      << v75 << " dB trem " << t75 << " leaks " << l75 << ", master unchanged "
                      << juce::exactlyEqual(real("master"), master0) << ", kept in the state "
                      << kept
                      << ((std::abs(v25 - (-7.0f)) < 0.6f && t25 < 0.5f &&
                           std::abs(v75 - (-1.0f)) < 0.6f && t75 > 0.5f && kept)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            shoot(0, "ui_spieltisch.png");
            proc->clearScene(0);
            proc->clearScene(1);
            setReal("sceneMorph", 0.0f);
            setReal("vol1", 0.0f);
            setReal("fxLeakLevel", 0.0f);
            setReal("tremOn", 0.0f);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(100);

            // dice: wild changes things, keeps master/output, at least one stop; undo restores
            juce::MemoryBlock before;
            proc->getStateInformation(before);
            std::vector<float> normBefore;
            for (auto *q : proc->getParameters())
                normBefore.push_back(q->getValue());
            const float m0 = real("master");
            proc->dice(true);
            int stops = 0, changed = 0;
            for (int s2 = 0; s2 < rysum::kNumStops; ++s2)
                stops += real(RysumProcessor::stopParamId(s2).toRawUTF8()) > 0.5f;
            juce::MemoryBlock after;
            proc->getStateInformation(after);
            changed = after == before ? 0 : 1;
            proc->undoDice();
            juce::MemoryBlock undone;
            proc->getStateInformation(undone);
            float worstUndo = 0.0f;
            {
                int i = 0;
                for (auto *q : proc->getParameters())
                    worstUndo =
                        std::max(worstUndo, std::abs(q->getValue() - normBefore[(size_t)i++]));
            }
            const bool restored = worstUndo < 1.0e-4f;
            std::cout << "dice: changed " << changed << ", stops pulled " << stops
                      << ", master kept " << juce::exactlyEqual(real("master"), m0)
                      << ", undo restores (worst " << worstUndo << ")"
                      << ((changed && stops > 0 && juce::exactlyEqual(real("master"), m0) &&
                           restored)
                              ? "  ok"
                              : "  FAIL")
                      << std::endl;
            if (!restored)
            {
                auto xa =
                    proc->getXmlFromBinary(before.getData(), (int)before.getSize())->toString();
                auto xb =
                    proc->getXmlFromBinary(undone.getData(), (int)undone.getSize())->toString();
                juce::StringArray la, lb;
                la.addLines(xa);
                lb.addLines(xb);
                for (int i = 0, shown = 0; i < juce::jmax(la.size(), lb.size()) && shown < 6; ++i)
                    if (la[i] != lb[i])
                    {
                        std::cout << "- " << la[i].substring(0, 200) << "\n+ "
                                  << lb[i].substring(0, 200) << std::endl;
                        ++shown;
                    }
            }
            shoot(6, "ui_orgel.png");
        }

        // the Hex-Tastatur (view 11): the tuning on a hexagonal grid; a click plays the hex's note; the
        // Lumatone's and LinnStrument's messages; a LinnStrument cell played in User Firmware Mode
        if (auto *c = dynamic_cast<RysumContent *>(content))
        {
            auto hexOk = [](bool b, const juce::String &what)
            { std::cout << "hex: " << what << (b ? "  ok" : "  FAIL") << std::endl; };
            using rysum::HexLink;
            namespace hx = rysum::hex;
            auto *tp = proc->apvts.getParameter("temperament");
            const float tBefore = tp->getValue();
            const auto settingsBefore = proc->hexSettings;
            proc->hexSettings = hx::Settings();
            proc->hexSettings.device = 1; // (no controller: the test machine's MIDI ports stay closed)
            tp->setValueNotifyingHost(tp->convertTo0to1(6.0f)); // 12edo
            auto &h = c->hexKeyboard();
            c->showView(11);
            h.refreshForTest();
            const auto lay = proc->hexLayout();
            hexOk(lay.rSteps == 2 && lay.drSteps == 1 && lay.root == 60, "12edo: right 2, down-right 1, centre C4");
            const auto n12 = proc->hexNotes();
            hexOk(n12[69].hz > 420.0 && n12[69].hz < 460.0 &&
                      n12[0].hz == 0.0 && n12[60].degree == 0 && n12[61].degree == 1 && n12[72].degree == 0,
                  "12edo: a' sounds, MIDI 0 does not, degrees by pitch class");
            shoot(11, "ui_hex.png");
            const auto pt = h.hexCentreForTest(1, 0);
            hexOk(h.noteAtPointForTest(pt) == 62 && h.noteAtPointForTest(h.hexCentreForTest(1, -1)) == 61,
                  "the hex right of the centre is D4, up-right C#4");
            h.pressForTest(pt);
            hexOk(proc->keyboardState.isNoteOn(1, 62), "clicking it plays MIDI 62 on channel 1");
            h.releaseForTest();
            hexOk(!proc->keyboardState.isNoteOn(1, 62), "letting go stops it");

            // 31edo, every key a step: the standard layout, a' in the middle
            tp->setValueNotifyingHost(tp->convertTo0to1(14.0f));
            h.refreshForTest();
            const auto l31 = proc->hexLayout();
            const auto n31 = proc->hexNotes();
            hexOk(l31.rSteps == 5 && l31.drSteps == 3 && l31.root == 69 && proc->hexScale().period == 31 &&
                      n31[69].degree == 0 && n31[100].degree == 0 &&
                      std::abs(n31[70].hz / n31[69].hz - std::exp2(1.0 / 31.0)) < 1e-6,
                  "31edo: right 5, down-right 3, centre a', 31 degrees, one step 38.7 cents");
            shoot(11, "ui_hex_31edo.png");

            // the Lumatone: 280 keys, a note and a colour message each; afterwards only changes
            const auto keys = HexLink::planKeys(hx::Device::lumatone, l31, n31);
            const auto msgs = HexLink::messagesFor(hx::Device::lumatone, {}, keys);
            const HexLink::Key *centre = nullptr;
            for (const auto &k : keys)
                if (k.a == 3 && k.b == 26)
                    centre = &k;
            hexOk(keys.size() == 280 && msgs.size() == 560 && centre != nullptr && centre->note == 69 &&
                      centre->channel == 1,
                  "Lumatone: 280 keys, 560 messages, board 3 key 26 plays a'");
            const auto first = hx::lumatoneKeyFunction(keys[0].a, keys[0].b, keys[0].note >= 0 ? keys[0].note : 0,
                                                       keys[0].note >= 0 ? keys[0].channel : 1,
                                                       keys[0].note >= 0 ? hx::lumaNoteOnOff : hx::lumaDisabledDefault);
            hexOk(msgs[0].getRawDataSize() == (int)first.size() &&
                      std::memcmp(msgs[0].getRawData(), first.data(), first.size()) == 0 && msgs[1].isSysEx(),
                  "Lumatone: the first key's note message, then its colour");
            hexOk(HexLink::messagesFor(hx::Device::lumatone, keys, keys).empty(), "Lumatone: nothing changed, nothing sent");
            {
                auto changed = keys;
                for (auto &k : changed)
                    if (k.note >= 0 && k.sounds)
                    {
                        k.screen = hx::Rgb{10, 200, 30};
                        break;
                    }
                hexOk(HexLink::messagesFor(hx::Device::lumatone, keys, changed).size() == 1,
                      "Lumatone: one colour changed, one message");
            }
            int dup = 0;
            for (const auto &k : keys)
                dup += k.channel > 1 ? 1 : 0;
            std::cout << "hex: Lumatone keys on a second (or later) channel in 31edo: " << dup << std::endl;

            // the LinnStrument: User Firmware Mode, 128 cells; a cell played comes in as its hex's note
            const auto lk = HexLink::planKeys(hx::Device::linn128, l31, n31);
            const auto lm = HexLink::messagesFor(hx::Device::linn128, {}, lk);
            bool slideX = lm.size() == 6 + 32 + 2 * 128 * 3; // (the colours twice)
            for (int r = 0; r < 8 && slideX; ++r)
                for (int j = 0; j < 4 && slideX; ++j)
                {
                    const auto &m = lm[(size_t)(6 + 4 * r + j)];
                    slideX = m.getChannel() == r + 1 && m.getControllerNumber() == 9 + j && m.getControllerValue() == 1;
                }
            hexOk(lk.size() == 128 && slideX && lm[0].isController() && lm[0].getControllerNumber() == 99,
                  "LinnStrument: NRPN 245 = 1, slide mode + X, Y, Z per row (CC 9 .. 12), then 128 cells x CC 20 / 21 / 22");
            for (auto &m : proc->hexLinnMap)
                m.store(-1);
            for (const auto &k : lk)
                if (k.note >= 0)
                    proc->hexLinnMap[(size_t)(k.b * RysumProcessor::kHexLinnCols + k.a)].store(
                        (int16_t)(((k.channel - 1) << 7) | k.note));
            for (auto &c : proc->hexLinnCents)
                c.store(std::numeric_limits<float>::quiet_NaN());
            for (const auto &k : lk)
                if (k.note >= 0 && n31[(size_t)k.note].hz > 0.0)
                    proc->hexLinnCents[(size_t)(k.b * RysumProcessor::kHexLinnCols + k.a)].store(
                        (float)(1200.0 * std::log2(n31[(size_t)k.note].hz / 440.0)));
            proc->hexLinnUf = true;
            {
                juce::AudioBuffer<float> audio(juce::jmax(2, proc->getTotalNumOutputChannels()), 256);
                auto block = [&](const juce::MidiMessage &m)
                {
                    juce::MidiBuffer mb;
                    mb.addEvent(m, 0);
                    audio.clear();
                    proc->processBlock(audio, mb);
                };
                block(juce::MidiMessage::noteOn(4, 9, (juce::uint8)100)); // column 9 of the fourth row: the centre
                // (each touch on a channel of its own, 2..16)
                const bool centreOn = proc->keyboardState.isNoteOnForChannels(0xfffe, 69) && !proc->keyboardState.isNoteOn(4, 9);
                block(juce::MidiMessage::noteOn(4, 10, (juce::uint8)100)); // one to the right: 5 steps up
                const bool rightOn = proc->keyboardState.isNoteOnForChannels(0xfffe, 74);
                block(juce::MidiMessage::noteOff(4, 9));
                block(juce::MidiMessage::noteOff(4, 10));
                const bool off = !proc->keyboardState.isNoteOnForChannels(0xffff, 69) &&
                                 !proc->keyboardState.isNoteOnForChannels(0xffff, 74);
                hexOk(centreOn && rightOn && off, "LinnStrument cells (row 4, columns 9 / 10) play a' and 5 steps up, and stop");
                // a slide: the finger moves from column 9 to the middle of column 10 (X data), then over into it
                // (CC 119, the new cell's note-on, the old cell's note-off): one note, bent, no second attack
                {
                    juce::MidiBuffer in;
                    auto run = [&](std::initializer_list<juce::MidiMessage> ms)
                    {
                        in.clear();
                        for (const auto &m : ms)
                            in.addEvent(m, 0);
                        proc->hexMidiInForTest(in);
                        std::vector<juce::MidiMessage> out;
                        for (const auto meta : in)
                            out.push_back(meta.getMessage());
                        return out;
                    };
                    const auto o1 = run({juce::MidiMessage::noteOn(4, 9, (juce::uint8)90)});
                    const int ch = o1.size() == 4 && o1[3].isNoteOn() ? o1[3].getChannel() : -1;
                    const bool start = ch >= 2 && o1[0].isPitchWheel() && o1[0].getPitchWheelValue() == 8192 &&
                                       o1[3].getNoteNumber() == 69;
                    const int x = juce::roundToInt(170.625 * 9.5); // the middle of column 10 (0 = left edge of column 1)
                    const auto o2 = run({juce::MidiMessage::controllerEvent(4, 9, x >> 7),
                                         juce::MidiMessage::controllerEvent(4, 9 + 32, x & 127)});
                    const float range = proc->apvts.getRawParameterValue("mpeBend")->load() * 100.0f;
                    const double fifthSteps = 1200.0 * std::log2(n31[74].hz / n31[69].hz);
                    const int want = 8192 + juce::roundToInt(fifthSteps / range * 8191.0);
                    const bool bent = o2.size() == 1 && o2[0].isPitchWheel() && o2[0].getChannel() == ch &&
                                      std::abs(o2[0].getPitchWheelValue() - want) <= 1;
                    const auto o3 = run({juce::MidiMessage::controllerEvent(4, 119, 9),
                                         juce::MidiMessage::noteOn(4, 10, (juce::uint8)90), juce::MidiMessage::noteOff(4, 9)});
                    bool noAttack = true;
                    for (const auto &m : o3)
                        noAttack = noAttack && !m.isNoteOnOrOff();
                    const auto o4 = run({juce::MidiMessage::noteOff(4, 10)});
                    const bool end = o4.size() == 1 && o4[0].isNoteOff() && o4[0].getChannel() == ch && o4[0].getNoteNumber() == 69;
                    std::cout << "hex: slide channel " << ch << ", bend " << (o2.empty() ? -1 : o2[0].getPitchWheelValue())
                              << " (want " << want << ")" << std::endl;
                    hexOk(start && bent && noAttack && end,
                          "LinnStrument slide: one MPE note, bent to the pitch under the finger, carried into the next "
                          "cell without a new attack, released there");
                    // glide off (the Hex page's "Gleiten"): the X position is ignored, the next cell is a new note
                    proc->hexLinnGlide = false;
                    const auto p1 = run({juce::MidiMessage::noteOn(4, 9, (juce::uint8)90)});
                    const auto p2 = run({juce::MidiMessage::controllerEvent(4, 9, x >> 7),
                                         juce::MidiMessage::controllerEvent(4, 9 + 32, x & 127)});
                    const auto p3 = run({juce::MidiMessage::controllerEvent(4, 119, 9),
                                         juce::MidiMessage::noteOn(4, 10, (juce::uint8)90), juce::MidiMessage::noteOff(4, 9)});
                    const auto p4 = run({juce::MidiMessage::noteOff(4, 10)});
                    int ons = 0, offs = 0, newNote = -1;
                    for (const auto &m : p3)
                    {
                        ons += m.isNoteOn() ? 1 : 0;
                        offs += m.isNoteOff() ? 1 : 0;
                        if (m.isNoteOn())
                            newNote = m.getNoteNumber();
                    }
                    const bool offOk = p1.size() == 4 && p2.empty() && ons == 1 && offs == 1 && newNote == 74 &&
                                       p4.size() == 1 && p4[0].isNoteOff() && p4[0].getNoteNumber() == 74;
                    hexOk(offOk, "LinnStrument glide off: the finger's X is ignored, the next cell is struck as a new note");
                    proc->hexLinnGlide = true;
                    // "Gleiten X": the way the finger has slid since it struck, in cells (5 = 1): 0 at the first
                    // X, 0.5 after 2.5 cells; with glide off as well; and the engine's source sees it
                    {
                        auto xAt = [&](int col, double cells)
                        {
                            const int xv = juce::roundToInt(170.625 * cells);
                            return run({juce::MidiMessage::controllerEvent(4, col, xv >> 7),
                                        juce::MidiMessage::controllerEvent(4, col + 32, xv & 127)});
                        };
                        const auto g1 = run({juce::MidiMessage::noteOn(4, 9, (juce::uint8)90)});
                        const int gc = g1.size() == 4 ? g1[3].getChannel() : -1;
                        xAt(9, 8.5);
                        const float ga = proc->hexGlideXForTest(gc);
                        xAt(9, 11.0);
                        const float gb = proc->hexGlideXForTest(gc);
                        xAt(9, 6.0);
                        const float gl = proc->hexGlideXForTest(gc);
                        run({juce::MidiMessage::noteOff(4, 9)});
                        proc->hexLinnGlide = false;
                        const auto g2 = run({juce::MidiMessage::noteOn(4, 9, (juce::uint8)90)});
                        const int gc2 = g2.size() == 4 ? g2[3].getChannel() : -1;
                        xAt(9, 8.5);
                        xAt(9, 9.5);
                        const float go = proc->hexGlideXForTest(gc2);
                        run({juce::MidiMessage::noteOff(4, 9)});
                        proc->hexLinnGlide = true;
                        auto blockX = [&](double cells)
                        {
                            const int xv = juce::roundToInt(170.625 * cells);
                            block(juce::MidiMessage::controllerEvent(4, 9, xv >> 7));
                            block(juce::MidiMessage::controllerEvent(4, 9 + 32, xv & 127));
                        };
                        auto smoothMs = [&](float ms)
                        {
                            auto *prm = proc->apvts.getParameter("mpeSmooth");
                            prm->setValueNotifyingHost(prm->convertTo0to1(ms));
                        };
                        smoothMs(0.0f); // (the mapping, without the smoothing)
                        block(juce::MidiMessage::noteOn(4, 9, (juce::uint8)90));
                        blockX(8.5);
                        blockX(10.0);
                        const float ge = proc->engine.sourceOut[(size_t)rysum::srcGlideX].load();
                        block(juce::MidiMessage::noteOff(4, 9));
                        {
                            // MPE-Glaettung (50 ms): the source glides to the new value, arrives within a few
                            // time constants; the next note starts from its own value (no sweep from the last)
                            smoothMs(50.0f);
                            block(juce::MidiMessage::noteOn(4, 9, (juce::uint8)90));
                            blockX(8.5);
                            blockX(10.0);
                            const float s1 = proc->engine.sourceOut[(size_t)rysum::srcGlideX].load();
                            for (int i = 0; i < 60; ++i)
                                block(juce::MidiMessage::controllerEvent(1, 110, 0));
                            const float s2 = proc->engine.sourceOut[(size_t)rysum::srcGlideX].load();
                            block(juce::MidiMessage::noteOff(4, 9));
                            block(juce::MidiMessage::noteOn(4, 9, (juce::uint8)90));
                            blockX(8.5);
                            const float s3 = proc->engine.sourceOut[(size_t)rysum::srcGlideX].load();
                            block(juce::MidiMessage::noteOff(4, 9));
                            smoothMs(20.0f);
                            std::cout << "MPE smoothing 50 ms: Gleiten X right after the slide " << s1 << ", 320 ms later " << s2
                                      << " (want 0.3), the next note at its strike " << s3 << std::endl;
                            hexOk(s1 > 0.02f && s1 < 0.25f && std::abs(s2 - 0.3f) < 0.01f && std::abs(s3) < 0.02f,
                                  "MPE smoothing: the expression glides to each new value, a new note starts from its own");
                        }
                        std::cout << "hex: Gleiten X " << ga << " / " << gb << " / " << gl << ", glide off " << go
                                  << ", engine " << ge << std::endl;
                        hexOk(gc >= 2 && std::abs(ga) < 1.0e-6f && std::abs(gb - 0.5f) < 0.01f && std::abs(gl + 0.5f) < 0.01f &&
                                  std::abs(go - 0.2f) < 0.01f && std::abs(ge - 0.3f) < 0.01f,
                              "LinnStrument Gleiten X: the way slid since the touch struck (5 cells = 1), also with glide off, "
                              "reaches the engine's source");
                    }
                    // the finger's pressure (Z, poly aftertouch on the cell) and Y (CC 64 + column): MPE pressure and
                    // slide (CC 74) on the touch's channel - a pressure that came before the note-on starts it
                    {
                        const auto z0 = run({juce::MidiMessage::aftertouchChange(4, 9, 40)});
                        const auto z1 = run({juce::MidiMessage::noteOn(4, 9, (juce::uint8)90)});
                        const int zc = z1.size() == 4 ? z1[3].getChannel() : -1;
                        const bool first = z0.empty() && zc >= 2 && z1[1].isChannelPressure() &&
                                           z1[1].getChannelPressureValue() == 40 && z1[1].getChannel() == zc &&
                                           z1[2].isController() && z1[2].getControllerNumber() == 74;
                        const auto z2 = run({juce::MidiMessage::aftertouchChange(4, 9, 100),
                                             juce::MidiMessage::controllerEvent(4, 64 + 9, 90)});
                        const bool moved = z2.size() == 2 && z2[0].isChannelPressure() && z2[0].getChannel() == zc &&
                                           z2[0].getChannelPressureValue() == 100 && z2[1].isController() &&
                                           z2[1].getChannel() == zc && z2[1].getControllerNumber() == 74 &&
                                           z2[1].getControllerValue() == 90;
                        run({juce::MidiMessage::noteOff(4, 9)});
                        // and through the whole processor: the engine's pressure / slide sources see it
                        block(juce::MidiMessage::noteOn(4, 9, (juce::uint8)90));
                        block(juce::MidiMessage::aftertouchChange(4, 9, 127));
                        block(juce::MidiMessage::controllerEvent(4, 64 + 9, 127));
                        const float pr = proc->engine.lastPressNow(),
                                    sl = proc->engine.lastSlideNow();
                        block(juce::MidiMessage::noteOff(4, 9));
                        std::cout << "hex: LinnStrument Z / Y -> pressure " << pr << ", slide " << sl << std::endl;
                        hexOk(first && moved && pr > 0.99f && sl > 0.99f,
                              "LinnStrument pressure (Z) and Y reach the engine as the note's MPE pressure and slide");
                    }
                    // "Stufen": the bend rests on the tuning's steps. 40 % of the way from column 9 to 10 (a' and
                    // 5 steps up) is 2 steps up; the wheel says exactly 2 steps of 31-EDO; a little further no
                    // change (it stays on the step), past the middle to the next step: 3 steps
                    for (int n = 0; n < 128; ++n)
                        proc->hexNoteCents[(size_t)n].store(n31[(size_t)n].hz > 0.0
                                                                ? (float)(1200.0 * std::log2(n31[(size_t)n].hz / 440.0))
                                                                : std::numeric_limits<float>::quiet_NaN());
                    proc->hexLinnSnap = true;
                    const auto s1 = run({juce::MidiMessage::noteOn(4, 9, (juce::uint8)90)});
                    auto xAt = [&](double colF)
                    {
                        const int xx = juce::roundToInt(170.625 * (colF - 0.5));
                        return run({juce::MidiMessage::controllerEvent(4, 9, xx >> 7),
                                    juce::MidiMessage::controllerEvent(4, 9 + 32, xx & 127)});
                    };
                    auto wheelFor = [&](int steps)
                    {
                        const double c = 1200.0 * std::log2(n31[(size_t)(69 + steps)].hz / n31[69].hz);
                        return 8192 + juce::roundToInt(c / range * 8191.0);
                    };
                    const auto s2 = xAt(9.4);  // 2.0 steps
                    const auto s3 = xAt(9.48); // 2.4 steps: stays on 2
                    const auto s4 = xAt(9.62); // 3.1 steps: 3
                    run({juce::MidiMessage::noteOff(4, 9)});
                    proc->hexLinnSnap = false;
                    const bool snapOk = s1.size() == 4 && s2.size() == 1 && s2[0].isPitchWheel() &&
                                        s2[0].getPitchWheelValue() == wheelFor(2) && s3.empty() && s4.size() == 1 &&
                                        s4[0].getPitchWheelValue() == wheelFor(3);
                    std::cout << "hex: Stufen wheel " << (s2.empty() ? -1 : s2[0].getPitchWheelValue()) << " / "
                              << wheelFor(2) << ", then " << s3.size() << " messages, then "
                              << (s4.empty() ? -1 : s4[0].getPitchWheelValue()) << " / " << wheelFor(3) << std::endl;
                    hexOk(snapOk, "LinnStrument Stufen: the glide rests exactly on the tuning's steps (no flicker in between)");
                    // red only for the tonic
                    {
                        int reds = 0, tonics = 0;
                        bool onlyTonic = true;
                        for (const auto &k : lk)
                            tonics += k.note >= 0 && k.sounds && k.tonic ? 1 : 0;
                        for (size_t i = 6 + 32; i + 2 < 6 + 32 + 128 * 3; i += 3)
                            if (lm[i + 2].getControllerValue() == hx::linnRed)
                            {
                                ++reds;
                                const int col = lm[i].getControllerValue(), rowL = lm[i + 1].getControllerValue();
                                for (const auto &k : lk)
                                    if (k.a == col && k.b == rowL)
                                        onlyTonic = onlyTonic && k.tonic;
                            }
                        hexOk(reds == tonics && reds > 0 && onlyTonic,
                              "LinnStrument colours: red only on the tonic's cells (" + juce::String(reds) + ")");
                    }
                }
                proc->hexLinnUf = false;
                block(juce::MidiMessage::noteOn(4, 9, (juce::uint8)100));
                const bool plain = proc->keyboardState.isNoteOn(4, 9);
                block(juce::MidiMessage::noteOff(4, 9));
                hexOk(plain, "without a LinnStrument set up, notes come in unchanged");
            }
            // the link's queue without a port (a sink instead), the Lumatone's answers coming in through
            // processBlock: wait for the answer, BUSY = again after 40 ms, ACK = the next one; no answers at
            // all = after three timeouts without waiting, 60 ms apart; the LinnStrument in and out of User
            // Firmware Mode
            {
                auto &link = proc->hexLink();
                std::vector<juce::MidiMessage> got;
                auto collect = [&got](const juce::MidiMessage &m) { got.push_back(m); };
                juce::AudioBuffer<float> audio(juce::jmax(2, proc->getTotalNumOutputChannels()), 256);
                auto answer = [&](const juce::MidiMessage &to, int status)
                {
                    const auto *d = to.getSysExData();
                    const juce::uint8 a[]{0x00, 0x21, 0x50, d[3], d[4], (juce::uint8)status};
                    juce::MidiBuffer mb;
                    mb.addEvent(juce::MidiMessage::createSysExMessage(a, 6), 0);
                    audio.clear();
                    proc->processBlock(audio, mb);
                };
                auto same = [](const juce::MidiMessage &a, const juce::MidiMessage &b)
                {
                    return a.getRawDataSize() == b.getRawDataSize() &&
                           std::memcmp(a.getRawData(), b.getRawData(), (size_t)a.getRawDataSize()) == 0;
                };
                link.attachForTest(hx::Device::lumatone, collect);
                const int total = link.pending();
                double t = 1.0e7;
                link.pumpForTest(t);
                link.pumpForTest(t += 10);
                const bool waits = got.size() == 1 && total == 560;
                answer(got.back(), hx::kLumaBusy);
                link.pumpForTest(t += 10);
                const bool notYet = got.size() == 1;
                link.pumpForTest(t += 50);
                const bool resent = got.size() == 2 && same(got[0], got[1]);
                answer(got.back(), hx::kLumaAck);
                link.pumpForTest(t += 10);
                const bool next = got.size() == 3 && link.pending() == total - 1 && !same(got[1], got[2]);
                hexOk(waits && notYet && resent && next,
                      "Lumatone queue: waits for the answer, BUSY sends again after 40 ms, ACK sends the next");
                link.detachForTest();
                got.clear();
                link.attachForTest(hx::Device::lumatone, collect);
                link.pumpForTest(t += 1000);
                for (int i = 0; i < 3; ++i)
                    link.pumpForTest(t += 310);
                const bool blind = link.blindForTest() && got.size() == 4;
                link.pumpForTest(t += 30);
                const bool gap = got.size() == 4;
                link.pumpForTest(t += 40);
                hexOk(blind && gap && got.size() == 5,
                      "Lumatone queue: no answers - after three timeouts it sends without waiting, 60 ms apart");
                link.detachForTest();
                got.clear();
                link.attachForTest(hx::Device::linn128, collect);
                link.pumpForTest(t += 10);
                const bool paced = got.size() == 12; // (four cells' worth per 10 ms)
                for (int i = 0; i < 80; ++i)
                    link.pumpForTest(t += 10);
                const auto ufOn = hx::linnUserFirmware(true);
                bool startOk = got.size() == 6 + 32 + 2 * 128 * 3 && proc->hexLinnUf.load();
                for (size_t i = 0; i < 6 && startOk; ++i)
                    startOk = got[i].getRawData()[1] == ufOn[i][1] && got[i].getRawData()[2] == ufOn[i][2];
                got.clear();
                link.detachForTest();
                const auto ufOff = hx::linnUserFirmware(false);
                bool offOk = got.size() == 6 && !proc->hexLinnUf.load();
                for (size_t i = 0; i < got.size() && offOk; ++i)
                    offOk = got[i].getRawData()[1] == ufOff[i][1] && got[i].getRawData()[2] == ufOff[i][2];
                hexOk(startOk && offOk && paced,
                      "LinnStrument: User Firmware Mode on + 128 cells sent (12 messages per 10 ms), the remap on; off "
                      "again when it goes");
                link.detachForTest();
            }
            // the colour base note: 12edo drawn from D (D pink, its D-major pattern), 31edo drawn from C
            {
                tp->setValueNotifyingHost(tp->convertTo0to1(6.0f));
                proc->hexSettings.colourBase = 2;
                const auto n = proc->hexNotes();
                const bool fromD = n[62].colour == hx::Rgb::fromHex(hx::kTonic) && n[74].colour == hx::Rgb::fromHex(hx::kTonic) &&
                                   n[63].colour == hx::Rgb::fromHex(hx::kBlackKey) && n[66].colour == hx::Rgb::fromHex(hx::kWhiteKey) &&
                                   n[65].colour == hx::Rgb::fromHex(hx::kBlackKey) && n[60].colour != hx::Rgb::fromHex(hx::kTonic);
                tp->setValueNotifyingHost(tp->convertTo0to1(14.0f));
                proc->hexSettings.colourBase = 0;
                const auto m = proc->hexNotes();
                // C nearest in 31edo from a' (69): 23 steps down = 890.3 ct below a', 9.7 ct from c'
                const bool fromC = m[46].colour == hx::Rgb::fromHex(hx::kTonic) && m[77].colour == hx::Rgb::fromHex(hx::kTonic) &&
                                   m[69].colour != hx::Rgb::fromHex(hx::kTonic);
                hexOk(fromD && fromC, "colour base note: 12edo from D (D pink, D# and F black, F# white), 31edo from C");
                c->hexKeyboard().refreshForTest();
                shoot(11, "ui_hex_31edo_from_c.png");
                proc->hexSettings.colourBase = -1;
            }
            // a tuning of Hexatone's library: Partch's 43 as a Scala scale, with Hexatone's layout, colours and
            // HEJI names
            {
                const rysum::hex::Preset *partch = nullptr;
                for (const auto *pr : rysum::hex::libraryPresets())
                    if (pr->file.endsWith("harry-partch-43-tone-just-intonation-scale.json"))
                        partch = pr;
                const bool loaded = partch != nullptr && proc->loadHexPreset(*partch);
                c->hexKeyboard().refreshForTest();
                const auto l = proc->hexLayout();
                const auto n = proc->hexNotes();
                const auto sc = proc->hexScale();
                const bool ok = loaded && juce::roundToInt(tp->convertFrom0to1(tp->getValue())) == RysumProcessor::kScalaTuning &&
                                proc->hexPresetActive() && sc.period == 43 && l.rSteps == partch->rSteps &&
                                l.drSteps == partch->drSteps && l.root == 60 + partch->center && n[60].degree == 0 &&
                                n[61].colour == hx::Rgb::fromHex(partch->colours[1]) &&
                                proc->hexLabel(n, sc, 61, 0) == partch->names[1] &&
                                std::abs(1200.0 * std::log2(n[61].hz / n[60].hz) - 1200.0 * std::log2(81.0 / 80.0)) < 1e-3;
                hexOk(ok, "Hexatone library: Partch's 43 loads as Scala with Hexatone's layout, colours and names");
                // Vicentino's 31 on a LinnStrument 128: the LED colour Rysum sends to every cell (red = 1 only where
                // the cell plays degree 0)
                for (const auto *pr : rysum::hex::libraryPresets())
                    if (pr->file.contains("vicentino-i-1555"))
                    {
                        proc->loadHexPreset(*pr);
                        const auto vk = HexLink::planKeys(hx::Device::linn128, proc->hexLayout(), proc->hexNotes());
                        const auto vm = HexLink::messagesFor(hx::Device::linn128, {}, vk);
                        std::map<std::pair<int, int>, int> led;
                        for (size_t i = 6 + 32; i + 2 < vm.size(); i += 3)
                            led[{vm[i].getControllerValue(), vm[i + 1].getControllerValue()}] = vm[i + 2].getControllerValue();
                        const auto vn = proc->hexNotes();
                        bool redOnlyC = true;
                        for (int row = 7; row >= 0; --row)
                        {
                            juce::String line;
                            for (int col = 1; col <= 16; ++col)
                            {
                                int note = -1;
                                for (const auto &k : vk)
                                    if (k.a == col && k.b == row)
                                        note = k.note;
                                const int c = led[{col, row}];
                                const bool deg0 = note >= 0 && vn[(size_t)note].degree == 0;
                                redOnlyC = redOnlyC && ((c == hx::linnRed) == deg0);
                                line << juce::String(note).paddedLeft(' ', 4) << (c == hx::linnRed ? "R" : juce::String(c)).paddedRight(' ', 3);
                            }
                            std::cout << "hex: vicentino row " << row << ":" << line << std::endl;
                        }
                        hexOk(redOnlyC, "LinnStrument LEDs for Vicentino's 31: red exactly on the cells that play degree 0 (C)");
                        // the page with a LinnStrument chosen: drawn in its eleven colours
                        const int devBefore = proc->hexSettings.device;
                        proc->hexSettings.device = 3;
                        c->hexKeyboard().refreshForTest();
                        shoot(11, "ui_hex_linnstrument.png");
                        proc->hexSettings.device = devBefore;
                        c->hexKeyboard().refreshForTest();
                    }
                shoot(11, "ui_hex_hexatone_partch43.png");
            }
            for (auto &m : proc->hexLinnMap)
                m.store(-1);
            proc->hexSettings = settingsBefore;
            tp->setValueNotifyingHost(tBefore);
            c->showView(0);
        }

        // full screen: the interface moves into a window covering the screen, and back
        if (std::getenv("RYSUM_SKIP_FULLSCREEN") == nullptr)
        {
            auto *c = dynamic_cast<RysumContent *>(content);
            c->showView(0);
            editor->toggleFullscreen();
            juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
            auto *top = c->getTopLevelComponent();
            const auto screen =
                juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->totalArea;
            const bool moved = editor->isFullscreen() && top != editor.get() &&
                               top->getBounds() == screen && c->isShowing();
            if (moved)
            {
                auto img = top->createComponentSnapshot(top->getLocalBounds(), true, 1.0f);
                juce::PNGImageFormat png;
                auto f = outDir.getChildFile("ui_fullscreen.png");
                f.deleteFile();
                juce::FileOutputStream os(f);
                png.writeImageToStream(img, os);
            }
            // F11 / Esc are handled by the interface itself
            c->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
            juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
            const bool back = !editor->isFullscreen() && c->getParentComponent() == editor.get();
            std::cout << "full screen: " << screen.toString() << ", moved " << moved
                      << ", back with Esc " << back << ((moved && back) ? "  ok" : "  FAIL")
                      << std::endl;
        }

        // the language switch (EN / DE in the header): the interface is made anew, in the other
        // language, on the same page; and back (RYSUM_LANG is set for this run: nothing is saved)
        // - on the Klang page, on Begehen (the 3D view, its GPU picture) and in full screen
        {
            auto switchTwice = [&](int view, bool full) -> bool
            {
                const bool wasGerman = rysum::german();
                auto *c = dynamic_cast<RysumContent *>(editor->getChildComponent(0));
                if (c == nullptr)
                    return false;
                c->showView(view);
                if (full)
                {
                    editor->toggleFullscreen();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
                    if (!editor->isFullscreen())
                        return false;
                }
                juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
                auto *parent = c->getParentComponent();
                bool ok = parent != nullptr;
                for (int round = 0; round < 2 && ok; ++round)
                {
                    auto *b = rysum::ui::findButton(*c, "@sprache");
                    if (b == nullptr)
                        return false;
                    juce::Component::SafePointer<juce::Component> before(c);
                    b->triggerClick();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(400);
                    c = dynamic_cast<RysumContent *>(parent->getChildComponent(0));
                    content = c; // (shoot() paints the content on screen)
                    ok = c != nullptr && before == nullptr && c->currentView() == view &&
                         (full ? c->isShowing() : c->isVisible()) &&
                         rysum::german() == (round == 0 ? !wasGerman : wasGerman);
                    if (!ok)
                        std::cout << "  (page " << view << (full ? " full screen" : "")
                                  << ", round " << round << ": new " << (before == nullptr)
                                  << ", view " << (c != nullptr ? c->currentView() : -1)
                                  << ", german " << (int)rysum::german() << ")" << std::endl;
                    if (round == 0 && ok && view == 3 && !full)
                        shoot(3, wasGerman ? "ui_klang_en.png" : "ui_klang_de.png");
                }
                if (full)
                {
                    editor->toggleFullscreen();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
                    ok = ok && !editor->isFullscreen() &&
                         dynamic_cast<RysumContent *>(editor->getChildComponent(0)) != nullptr;
                }
                content = editor->getChildComponent(0);
                return ok;
            };
            const bool onKlang = switchTwice(3, false);
            const bool onWalk = switchTwice(8, false);
            const bool inFull = std::getenv("RYSUM_SKIP_FULLSCREEN") != nullptr || switchTwice(0, true);
            std::cout << "language switch: built anew in the other language and back (Klang "
                      << onKlang << ", Begehen " << onWalk << ", full screen " << inFull << ")"
                      << ((onKlang && onWalk && inFull) ? "  ok" : "  FAIL") << std::endl;
        }

        {
            // the MPE bend range: from a cent up, logarithmic, shown in cents below a semitone
            auto *bp = proc->apvts.getParameter("mpeBend");
            const auto &rg = proc->apvts.getParameterRange("mpeBend");
            juce::String shown;
            bool ok = true;
            for (float v : {0.01f, 0.33f, 1.0f, 2.5f, 12.0f, 48.0f, 96.0f})
            {
                const float back = rg.convertFrom0to1(rg.convertTo0to1(v));
                shown << bp->getText(rg.convertTo0to1(v), 32) << " | ";
                ok = ok && std::abs(back - v) < 0.006f * juce::jmax(1.0f, v);
            }
            const float fromText = bp->getValueForText("50 ct");
            ok = ok && std::abs(rg.convertFrom0to1(fromText) - 0.5f) < 0.006f &&
                 std::abs(rg.convertTo0to1(1.0f) - 0.5f) < 0.02f; // (a semitone in the middle of the slider)
            std::cout << "MPE bend range down to a cent: " << shown << (ok ? " ok" : " FAIL") << std::endl;
        }
        // state round trip
        juce::MemoryBlock mbk;
        proc->getStateInformation(mbk);
        proc->setStateInformation(mbk.getData(), (int)mbk.getSize());
        juce::MemoryBlock mbk2;
        proc->getStateInformation(mbk2);
        std::cout << "state bytes: " << mbk.getSize()
                  << (mbk == mbk2 ? "  round trip identical" : "  ROUND TRIP DIFFERS") << std::endl;
        // pluginval-style: wiggle each parameter, restore, compare
        {
            juce::Random rnd(1);
            for (auto *prm : proc->getParameters())
            {
                prm->setValue(rnd.nextFloat());
                proc->setStateInformation(mbk.getData(), (int)mbk.getSize());
                juce::MemoryBlock m3;
                proc->getStateInformation(m3);
                if (!(m3 == mbk))
                {
                    std::cout << "state differs after wiggling " << prm->getName(64) << std::endl;
                    mbk2 = m3;
                    break;
                }
            }
        }
        if (!(mbk == mbk2))
        {
            auto a = proc->getXmlFromBinary(mbk.getData(), (int)mbk.getSize())->toString();
            auto b = proc->getXmlFromBinary(mbk2.getData(), (int)mbk2.getSize())->toString();
            juce::StringArray la, lb;
            la.addLines(a);
            lb.addLines(b);
            for (int i = 0; i < juce::jmax(la.size(), lb.size()); ++i)
                if (la[i] != lb[i])
                    std::cout << "- " << la[i].substring(0, 300) << "\n+ "
                              << lb[i].substring(0, 300) << std::endl;
        }

        editor.reset();
        proc.reset();
        std::cout << "done" << std::endl;
        quit();
    }

    void shutdown() override
    {
        editor.reset();
        proc.reset();
        std::cout << "shutdown: done" << std::endl;
    }

private:
    void testScalaTuning()
    {
        bool passed = true;
        auto check = [&](bool ok, const char *message)
        {
            std::cout << (ok ? "  ok    " : "  FAIL  ") << message << std::endl;
            passed = passed && ok;
        };
        auto set = [&](const char *id, float value)
        {
            auto *parameter = proc->apvts.getParameter(id);
            parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        };
        check(proc->getLibrary() != nullptr, "Scala test loaded the sample library");
        if (proc->getLibrary() == nullptr)
        {
            setApplicationReturnValue(1);
            return;
        }
        proc->setRateAndBufferSizeDetails(48000.0, 512);
        proc->prepareToPlay(48000.0, 512);
        set("output", 0.0f);
        set("dsfOn", 1.0f);
        set("dsfMidi", 1.0f);
        set("dsfOffset", 0.0f);
        set("dsfFootage", 2.0f);
        set("dsfMixtur", 1.0f);
        set("temperament", (float)RysumProcessor::kScalaTuning);
        set("pitch", 100.0f);
        {
            juce::AudioBuffer<float> fallbackAudio(36, 512);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
            fallbackAudio.clear();
            proc->processBlock(fallbackAudio, midi);
            const auto params = proc->readParams();
            bool correct = params.notes != nullptr && params.pitchCents == 0.0 &&
                           params.correctSamplePitch;
            if (params.notes != nullptr)
                for (int n = 0; n < 128; ++n)
                    correct = correct && params.notes->mapped[(size_t)n] != 0 &&
                              std::abs(params.notes->hz[(size_t)n] -
                                       440.0 * std::exp2((n - 69) / 12.0)) < 0.001;
            check(correct, "empty Scala selection uses calibrated 12edo at A440 for every MIDI note");
            check(proc->getScalaReferenceText().contains("C4 (MIDI 60)") &&
                      proc->getTuningStatus().contains("12edo, A4 = 440 Hz") &&
                      std::abs(proc->getReferenceToneFrequency() - rysum::kScalaDefaultReferenceHz) < 0.001,
                  "empty Scala selection displays C4 and Testton follows its default reference");
        }
        juce::String scale("Reference test\n31\n");
        for (int degree = 1; degree <= 31; ++degree)
            scale << juce::String(1200.0 * degree / 31.0, 8) << "\n";
        const auto scl = outDir.getChildFile("reference.scl");
        const auto kbm = outDir.getChildFile("reference.kbm");
        check(scl.replaceWithText(scale) && proc->loadTuningFile(scl), "Scala scale loaded");
        juce::AudioBuffer<float> audio(36, 512);
        auto play = [&](int note)
        {
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::allSoundOff(1), 0);
            midi.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100)), 1);
            audio.clear();
            proc->processBlock(audio, midi);
        };
        for (const float pitch : {-200.0f, 0.0f, 100.0f})
        {
            set("pitch", pitch);
            play(60);
            const auto params = proc->readParams();
            check(params.notes != nullptr && params.pitchCents == 0.0 &&
                      std::abs(params.notes->hz[60] - rysum::kScalaDefaultReferenceHz) < 0.001 &&
                      std::abs(proc->getReferenceToneFrequency() - rysum::kScalaDefaultReferenceHz) < 0.001,
                  "Scala degree zero and Testton use C4 at the 12edo A440 reference independently of Stimmton");
        }
        check(proc->getScalaReferenceText().contains("C4 (MIDI 60)") &&
                  proc->getScalaReferenceText().contains("261.625565") &&
                  proc->getTuningStatus().contains("Stufe 0 = C4"),
              "default Scala display identifies its MIDI reference, frequency and degree zero");
        check(kbm.replaceWithText("0\n0\n127\n55\n57\n432.1255\n0\n") && proc->loadTuningFile(kbm),
              "KBM with a distinct middle and reference note loaded");
        play(57);
        auto params = proc->readParams();
        check(params.notes != nullptr && params.pitchCents == 0.0 &&
                  std::abs(params.notes->hz[57] - 432.1255) < 0.001 &&
                  std::abs(proc->getReferenceToneFrequency() - 432.1255) < 0.001,
              "organ target and Testton follow the KBM reference frequency");
        check(proc->getScalaReferenceText().contains("A3 (MIDI 57)") &&
                  proc->getScalaReferenceText().contains("432.125500") &&
                  proc->getTuningStatus().contains("Mittelnote: MIDI 55"),
              "KBM display distinguishes reference note and middle note");
        juce::MemoryBlock saved;
        proc->getStateInformation(saved);
        proc->clearKbm();
        play(60);
        params = proc->readParams();
        check(!proc->hasKbm() && params.notes != nullptr &&
                  std::abs(params.notes->hz[60] - rysum::kScalaDefaultReferenceHz) < 0.001 &&
                  proc->getScalaReferenceText().contains("C4 (MIDI 60)"),
              "clearing KBM restores the default C4 reference and display");
        proc->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        play(57);
        params = proc->readParams();
        check(proc->hasKbm() && params.notes != nullptr &&
                  std::abs(params.notes->hz[57] - 432.1255) < 0.001 &&
                  proc->getScalaReferenceText().contains("A3 (MIDI 57)"),
              "project restoration restores the KBM reference and display");
        check(proc->apvts.getParameter("pitch")->getCurrentValueAsText().startsWith("A4 = "),
              "normal Stimmton uses scientific A4 notation");
        proc->releaseResources();
        setApplicationReturnValue(passed ? 0 : 1);
    }

    /** the listeners' voices, through the relay: B talks, the player and a second listener (C: only its link, driven
        block by block) hear it, B does not hear itself; both at once; muted, not allowed, silent, off */
    template <typename Run, typename Say>
    void guestsTalk(RysumProcessor &A, RysumProcessor &B, std::atomic<float> &micB, std::function<void()> &everyBlock, Run &&run, Say &&say)
    {
        constexpr int bs = 256;
        constexpr double sr = 48000.0;
        auto C = std::make_unique<RysumProcessor>();
        C->concert.setPassword("orgel");
        C->concert.setName("Carl");
        double tC = 0.0;
        long long kC = 0;
        float micC = 0.0f;
        std::vector<float> in((size_t)bs), out((size_t)bs), heardC;
        everyBlock = [&]
        {
            C->concert.setAudioTime(tC);
            for (int i = 0; i < bs; ++i)
                in[(size_t)i] = micC * (float)std::sin(2.0 * juce::MathConstants<double>::pi * 500.0 * (double)(kC * bs + i) / sr);
            C->concert.captureVoice(in.data(), nullptr, bs, tC, sr);
            juce::MidiBuffer m;
            C->concert.playInto(m, tC, bs, sr);
            if (!C->concert.playGuestVoicesInto(out.data(), bs, sr))
                std::fill(out.begin(), out.end(), 0.0f);
            heardC.insert(heardC.end(), out.begin(), out.end());
            tC += bs / sr;
            ++kC;
        };
        auto reset = [&]
        {
            for (auto *l : {&A.concert, &B.concert, &C->concert})
                l->testResetLoud();
            heardC.clear();
        };
        auto peaks = [&]
        {
            return "player " + juce::String(A.concert.testGuestPeak(), 3) + ", B " + juce::String(B.concert.testGuestPeak(), 3) + ", C " +
                   juce::String(C->concert.testGuestPeak(), 3);
        };
        C->concert.startListener("127.0.0.1:8797/probe");
        for (int i = 0; i < 60 && !C->concert.joined(); ++i)
            run(0.1);
        run(0.6);
        // the microphone is off: nothing
        reset();
        micB = 0.4f;
        run(0.6);
        say("voices: a second listener joins (" + juce::String(A.concert.listenerCount()) + "); with the microphone off nobody hears anything (" + peaks() + ")",
            C->concert.joined() && A.concert.listenerCount() == 2 && B.concert.mayTalk() && A.concert.testGuestPeak() == 0.0f && C->concert.testGuestPeak() == 0.0f);
        // B talks
        B.concert.setTalking(true);
        run(0.8);
        reset();
        run(1.5);
        // (how clean it arrives: pieces of 40 ms against the tone that fits them best)
        double worst = 0.0;
        for (size_t at = 0; at + 1920 <= heardC.size(); at += 1920)
        {
            double best = 1.0;
            for (double f = 297.0; f <= 303.0; f += 0.5)
            {
                double ss = 0, cc = 0, sc = 0, xs = 0, xc = 0, xx = 1e-12;
                for (size_t i = 0; i < 1920; ++i)
                {
                    const double w = 2.0 * juce::MathConstants<double>::pi * f * (double)i / sr, a = std::sin(w), b = std::cos(w), x = heardC[at + i];
                    ss += a * a; cc += b * b; sc += a * b; xs += x * a; xc += x * b; xx += x * x;
                }
                const double det = ss * cc - sc * sc, p = (xs * cc - xc * sc) / det, q = (xc * ss - xs * sc) / det;
                best = juce::jmin(best, 1.0 - (p * xs + q * xc) / xx);
            }
            worst = juce::jmax(worst, best);
        }
        const auto namesA = A.concert.talkingNames(), namesC = C->concert.talkingNames();
        say("voices: one listener talks - the player and the other listener hear it, not itself (" + peaks() + "; shown: " + namesA.joinIntoString(",") + " / " +
                namesC.joinIntoString(",") + "), clean to " + juce::String(10.0 * std::log10(worst + 1e-12), 1) + " dB",
            A.concert.testGuestPeak() > 0.3f && A.concert.testGuestPeak() < 0.5f && C->concert.testGuestPeak() > 0.3f && C->concert.testGuestPeak() < 0.5f &&
                B.concert.testGuestPeak() == 0.0f && namesA.size() == 1 && namesC == namesA && B.concert.voiceGoesOut() && worst < 0.01);
        {
            juce::SharedResourcePointer<rysum::ui::Assets> assets;
            juce::SharedResourcePointer<rysum::ui::LookAndFeel> lnf;
            auto panel = rysum::ui::makeConcertPanel(A);
            panel->setLookAndFeel(&lnf.get());
            auto img = panel->createComponentSnapshot(panel->getLocalBounds(), true, 1.5f);
            panel->setLookAndFeel(nullptr);
            auto f = outDir.getChildFile("ui_konzert_stimmen.png");
            f.deleteFile();
            juce::FileOutputStream os(f);
            juce::PNGImageFormat().writeImageToStream(img, os);
        }
        {
            // Aufnahme: what the listener says is heard at the player, but not in the player's recording
            juce::String err;
            const bool began = A.recorder.record(false, err);
            A.concert.testResetLoud();
            run(1.2);
            A.recorder.stop();
            const auto r = A.recorder.current();
            std::unique_ptr<juce::AudioFormatReader> rd(r != nullptr ? rysum::openWav(r->audioFile()) : nullptr);
            double level = 1.0;
            int n = 0;
            if (rd != nullptr)
            {
                juce::AudioBuffer<float> b((int)rd->numChannels, (int)rd->lengthInSamples);
                rd->read(&b, 0, b.getNumSamples(), 0, true, true);
                n = b.getNumSamples();
                double re = 0, im = 0;
                for (int i = 0; i < n; ++i)
                {
                    const double w = 2.0 * juce::MathConstants<double>::pi * 300.0 * i / sr;
                    re += std::cos(w) * b.getSample(0, i);
                    im += std::sin(w) * b.getSample(0, i);
                }
                level = 2.0 * std::sqrt(re * re + im * im) / juce::jmax(1, n);
            }
            say("voices: heard at the player (" + juce::String(A.concert.testGuestPeak(), 3) + "), not in the player's recording (" + juce::String(n / sr, 2) +
                    " s, the voice's tone at " + juce::String(level, 5) + "), and the recording says so " + err,
                began && A.concert.testGuestPeak() > 0.3f && n > 24000 && level < 0.01 && r->concert && A.recorder.message.isNotEmpty());
        }
        // both at once
        C->concert.setTalking(true);
        micC = 0.3f;
        run(0.5);
        reset();
        run(0.8);
        say("voices: two talk at once (" + peaks() + ", at the player " + juce::String((int)A.concert.talkingIds().size()) + ")",
            A.concert.talkingIds().size() == 2 && B.concert.testGuestPeak() > 0.2f && B.concert.testGuestPeak() < 0.4f && C->concert.testGuestPeak() > 0.3f);
        // B muted by the player: C still heard
        int idB = 0;
        for (const auto &f : A.concert.figures())
            if (f.name != "Carl")
                idB = f.id;
        A.concert.setMuted(idB, true);
        run(0.8);
        reset();
        run(0.6);
        const bool mutedOnly = C->concert.testGuestPeak() == 0.0f && B.concert.testGuestPeak() > 0.2f && !B.concert.mayTalk() && C->concert.mayTalk();
        const auto pm = peaks();
        A.concert.setMuted(idB, false);
        A.concert.setGuestsMayTalk(false);
        run(0.8);
        reset();
        run(0.6);
        const bool allOff = A.concert.testGuestPeak() == 0.0f && B.concert.testGuestPeak() == 0.0f && C->concert.testGuestPeak() == 0.0f && !C->concert.mayTalk();
        A.concert.setGuestsMayTalk(true);
        run(0.8);
        say("voices: one muted by the player (" + pm + "), all muted, and back again (" + peaks() + ")",
            mutedOnly && allOff && A.concert.testGuestPeak() > 0.3f && C->concert.testGuestPeak() > 0.3f);
        // silence is not sent; a microphone that is switched off neither
        micB = 0.0f;
        run(1.2);
        const bool quietNotSent = B.concert.isTalking() && !B.concert.voiceGoesOut();
        C->concert.setTalking(false);
        run(0.7);
        reset();
        run(0.4);
        say("voices: a silent microphone sends nothing, nor one that is off (" + peaks() + ")",
            quietNotSent && A.concert.testGuestPeak() == 0.0f && B.concert.testGuestPeak() == 0.0f && A.concert.talkingIds().empty());
        B.concert.setTalking(false);
        everyBlock = {};
        C->concert.stop();
        run(0.3);
    }

    /** RYSUM_ONLY_CONCERT: a player and a listener in this process, over 127.0.0.1, in real time,
        with up to 80 ms of uneven arrival at the listener */
    void testConcert()
    {
        auto say = [](const juce::String &what, bool ok)
        { std::cout << what << (ok ? "  ok" : "  FAIL") << std::endl; };
        auto &A = *proc;
        auto B = std::make_unique<RysumProcessor>();
        B->loadSamples(samples);
        for (int i = 0; i < 400 && B->getLibrary() == nullptr; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        if (B->getLibrary() == nullptr)
        {
            say("concert: the listener's samples load", false);
            return;
        }
        constexpr int bs = 256;
        constexpr double sr = 48000.0;
        for (auto *p : {&A, B.get()})
        {
            p->setRateAndBufferSizeDetails(sr, bs);
            p->prepareToPlay(sr, bs);
        }
        const int chans = juce::jmax(2, A.getTotalNumInputChannels(), A.getTotalNumOutputChannels());
        juce::AudioBuffer<float> ba(chans, bs), bb(chans, bs);
        auto setN = [](RysumProcessor &p, const juce::String &id, float n)
        {
            if (auto *q = p.apvts.getParameter(id))
                q->setValueNotifyingHost(n);
        };
        auto getN = [](RysumProcessor &p, const juce::String &id)
        { return p.apvts.getParameter(id)->getValue(); };
        // both play in real time: the player here (with the message thread), the listener on a
        // thread of its own, as an audio device would drive it
        double wallStart = juce::Time::getMillisecondCounterHiRes();
        long long blocks = 0;
        juce::SpinLock rmsLock;
        std::vector<double> rmsB;
        struct ListenerAudio : juce::Thread
        {
            ListenerAudio(RysumProcessor &p, juce::AudioBuffer<float> &b, juce::SpinLock &l, std::vector<double> &r)
                : juce::Thread("listener audio"), proc(p), buf(b), lock(l), rms(r)
            {
            }
            void run() override
            {
                const double start = juce::Time::getMillisecondCounterHiRes();
                for (long long k = 0; !threadShouldExit(); ++k)
                {
                    juce::MidiBuffer none;
                    buf.clear();
                    if (const float m = mic.load(); m > 0.0f)
                        for (int c = 0; c < juce::jmin(2, proc.getTotalNumInputChannels()); ++c)
                            for (int i = 0; i < buf.getNumSamples(); ++i)
                                buf.setSample(c, i, m * (float)std::sin(2.0 * juce::MathConstants<double>::pi * 300.0 * (double)(k * buf.getNumSamples() + i) / 48000.0));
                    proc.processBlock(buf, none);
                    {
                        const juce::SpinLock::ScopedLockType sl(lock);
                        rms.push_back(buf.getRMSLevel(0, 0, buf.getNumSamples()));
                    }
                    const double due = start + (double)(k + 1) * buf.getNumSamples() / 48000.0 * 1000.0;
                    while (juce::Time::getMillisecondCounterHiRes() < due && !threadShouldExit())
                        juce::Thread::sleep(1);
                }
            }
            RysumProcessor &proc;
            juce::AudioBuffer<float> &buf;
            juce::SpinLock &lock;
            std::vector<double> &rms;
            std::atomic<float> mic{0.0f}; // a tone of 300 Hz into the listener's microphone
        } listenerAudio(*B, bb, rmsLock, rmsB);
        listenerAudio.startThread(juce::Thread::Priority::highest);
        std::function<void(long long)> feedA; // (the player's audio input, block by block)
        std::function<void()> alsoEveryBlock;
        auto run = [&](double seconds, const std::function<void(long long, juce::MidiBuffer &)> &playA = {})
        {
            const long long n = (long long)std::ceil(seconds * sr / bs);
            for (long long k = 0; k < n; ++k, ++blocks)
            {
                juce::MidiBuffer ma;
                if (playA)
                    playA(k, ma);
                ba.clear();
                if (feedA)
                    feedA(k);
                A.processBlock(ba, ma);
                if (alsoEveryBlock)
                    alsoEveryBlock();
                const double due = wallStart + (double)(blocks + 1) * bs / sr * 1000.0;
                while (juce::Time::getMillisecondCounterHiRes() < due)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(1);
            }
        };
        auto rmsLast = [&](double seconds)
        {
            const juce::SpinLock::ScopedLockType sl(rmsLock);
            const size_t n = juce::jmin(rmsB.size(), (size_t)(seconds * sr / bs));
            double e = 0.0;
            for (size_t i = rmsB.size() - n; i < rmsB.size(); ++i)
                e = juce::jmax(e, (double)rmsB[i]);
            return e;
        };
        // the listener's own setup, which must stay theirs
        const float outBefore = getN(*B, "output");
        setN(*B, "output", B->apvts.getParameter("output")->convertTo0to1(1.0f));
        const float outOwn = getN(*B, "output");
        B->walkPose[0] = 3.25f;
        const auto folderBefore = B->getSamplesFolder();
        const float airOwn = getN(*B, "air");
        // the player's piece
        for (int s = 0; s < rysum::kNumStops; ++s)
            setN(A, RysumProcessor::stopParamId(s), s == 0 ? 1.0f : 0.0f);
        setN(A, "air", 0.3f);
        {
            auto &S = A.getAuto();
            S = rysum::AutoSet();
            S.clock = 1;
            rysum::AutoLane l;
            l.paramId = "doppler";
            l.pts = {{0.0, 0.0f}, {16.0, 1.0f}};
            S.lanes = {l};
            A.autoPublish();
        }
        setN(A, RysumProcessor::motionParamId(0),
             A.apvts.getParameter(RysumProcessor::motionParamId(0))->convertTo0to1((float)rysum::Motion::Rotation));
        setN(A, RysumProcessor::rateParamId(0), A.apvts.getParameter(RysumProcessor::rateParamId(0))->convertTo0to1(0.5f));

        {
            // the password's answer: SHA-256 (the FIPS test vector), and the address forms
            const char abc[] = "abc";
            const auto h = rysum::ConcertLink::sha256Hex(abc, 3);
            juce::String ah, ar, bh, br;
            int ap = 0, bp = 0;
            const bool a1 = rysum::ConcertLink::parseAddress("relay.example.org:9000/Abend", ah, ap, ar);
            const bool a2 = rysum::ConcertLink::parseAddress("192.168.1.20", bh, bp, br);
            juce::String xh, xr;
            int xp = 0;
            const bool a3 = rysum::ConcertLink::parseAddress("server/raum mit leer", xh, xp, xr);
            say("concert: SHA-256 of 'abc' " + h.substring(0, 16) + "..., addresses read (" + ah + " " + juce::String(ap) + " " + ar +
                    "; " + bh + " " + juce::String(bp) + ")",
                h == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" && a1 && ah == "relay.example.org" &&
                    ap == 9000 && ar == "abend" && a2 && bh == "192.168.1.20" && bp == rysum::ConcertLink::kDefaultPort &&
                    br.isEmpty() && !a3);
        }
        A.concert.setPassword("orgel");
        B->concert.setPassword("orgel");
        const bool started = A.concert.startPerformer(8791, true);
        B->concert.setDelayMs(200.0);
        B->concert.testJitterMs = 80.0;
        B->concert.startListener("127.0.0.1", 8791);
        run(1.5);
        say("concert: the listener joins with the password (player sees " + juce::String(A.concert.listenerCount()) + ")",
            started && B->concert.joined() && A.concert.listenerCount() == 1);
        {
            // the panel, as the player sees it
            juce::SharedResourcePointer<rysum::ui::Assets> assets;
            juce::SharedResourcePointer<rysum::ui::LookAndFeel> lnf;
            auto panel = rysum::ui::makeConcertPanel(A);
            panel->setLookAndFeel(&*lnf);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
            auto img = panel->createComponentSnapshot(panel->getLocalBounds(), true, 2.0f);
            auto f = outDir.getChildFile("ui_konzert.png");
            f.deleteFile();
            juce::FileOutputStream os(f);
            juce::PNGImageFormat().writeImageToStream(img, os);
            panel->setLookAndFeel(nullptr);
            wallStart = juce::Time::getMillisecondCounterHiRes() - (double)blocks * bs / sr * 1000.0;
        }
        // the same sound: every parameter that is not the listener's own
        {
            setN(A, "air", 0.71f);
            run(0.8);
            int differ = 0;
            juce::String first;
            for (int i = 0; i < A.getNumParams(); ++i)
            {
                const auto id = A.getParamAt(i)->getParameterID();
                if (id == "output" || id == "master" || id.startsWith("bin") || id.startsWith("spk") ||
                    id.startsWith("dsf") || id == "audioThreads" || id == "midiCC" || id == "inpOn" ||
                    id == "trAngle" || id == "trAmount" || id == "trBoost" || id == "trSideEq")
                    continue;
                if (std::abs(A.getParamAt(i)->getValue() - B->getParamAt(i)->getValue()) > 1e-4f)
                {
                    if (differ++ == 0)
                        first = id + " " + juce::String(A.getParamAt(i)->getValue()) + " / " +
                                juce::String(B->getParamAt(i)->getValue());
                }
            }
            say("concert: the listener's controls are the player's (" + juce::String(differ) + " differ" +
                    (differ > 0 ? ", e.g. " + first : juce::String()) + "), the Verlauf came with it (" +
                    juce::String((int)B->getAuto().lanes.size()) + " lane)",
                differ == 0 && B->getAuto().lanes.size() == 1);
            say("concert: the listener keeps its own output, place and samples",
                std::abs(getN(*B, "output") - outOwn) < 1e-6f && B->walkPose[0].load() == 3.25f &&
                    B->getSamplesFolder() == folderBefore);
            // saving while listening (a host, the standalone on quit) keeps the listener's own
            juce::MemoryBlock saved;
            B->getStateInformation(saved);
            float airSaved = -1.0f;
            if (auto xml = juce::AudioProcessor::getXmlFromBinary(saved.getData(), (int)saved.getSize()))
                for (auto *e : xml->getChildWithTagNameIterator("PARAM"))
                    if (e->getStringAttribute("id") == "air")
                        airSaved = (float)e->getDoubleAttribute("value");
            const float airOwnPlain = B->apvts.getParameter("air")->convertFrom0to1(airOwn);
            say("concert: saving while listening keeps the listener's own setup (air " + juce::String(airSaved, 3) +
                    ", own " + juce::String(airOwnPlain, 3) + ")",
                std::abs(airSaved - airOwnPlain) < 1e-3f);
            // what makes sound of its own on the player stays off at the listener
            setN(A, "lvSelfPlay", 0.5f);
            run(0.6);
            say("concert: Selbstspiel stays off at the listener (" + juce::String(getN(*B, "lvSelfPlay"), 2) + ")",
                getN(*B, "lvSelfPlay") == 0.0f);
            setN(A, "lvSelfPlay", 0.0f);
        }
        // a built-in room on the player, the listener walks in it; a held note goes on sounding
        // while the player changes things that travel as the whole state
        {
            juce::ValueTree s3("SAAL3D");
            s3.setProperty("room", juce::String(rysum::builtInRooms()[0].file), nullptr);
            A.applyPatchRoom(s3);
            run(1.5);
            const bool roomCame = B->walkModelFile.getFileName() == A.walkModelFile.getFileName() &&
                                  A.walkModelFile.existsAsFile();
            B->walkPose[0] = 2.5f; // (the listener walks)
            const int seq0 = A.concert.stateSendsForTest();
            run(0.6, [&](long long k, juce::MidiBuffer &m)
                { if (k == 0) m.addEvent(juce::MidiMessage::noteOn(1, 62, (juce::uint8)100), 0); });
            A.setPipePosition(0, 5, {30.0f, 10.0f, 6.0f});
            run(1.2);
            const auto afterState = rmsLast(0.4);
            // dragging a pipe for a second: the state goes out at most twice a second
            run(1.0, [&](long long k, juce::MidiBuffer &)
                { A.setPipePosition(0, 6, {(float)k * 0.5f, 12.0f, 6.0f}); });
            run(0.8);
            const auto afterDrag = rmsLast(0.4);
            const int sends = A.concert.stateSendsForTest() - seq0;
            run(0.2, [&](long long k, juce::MidiBuffer &m)
                { if (k == 0) m.addEvent(juce::MidiMessage::noteOff(1, 62), 0); });
            say("concert: the player's built-in room comes (" + juce::String(roomCame ? "yes" : "no") +
                    "), the listener stays where it walked (" + juce::String(B->walkPose[0].load(), 2) + ")",
                roomCame && B->walkPose[0].load() == 2.5f);
            say("concert: a held note sounds on through state changes (rms " + juce::String(afterState, 4) + ", " +
                    juce::String(afterDrag, 4) + "), " + juce::String(sends) + " states sent",
                afterState > 1e-3 && afterDrag > 1e-3 && sends >= 2 && sends <= 5);
        }
        // two notes 100 ms apart arrive 100 ms apart (despite the uneven network)
        {
            const long long b0 = 3;
            run(0.6,
                [&](long long k, juce::MidiBuffer &m)
                {
                    if (k == b0)
                        m.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                    if (k == b0 + 18)
                        m.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 192); // +4800 samples
                    if (k == b0 + 60)
                    {
                        m.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
                        m.addEvent(juce::MidiMessage::noteOff(1, 64), 0);
                    }
                });
            run(0.3);
            const auto t = B->concert.testNoteTimes();
            const double gap = t.size() >= 2 ? t[t.size() - 1] - t[t.size() - 2] : -1.0;
            say("concert: two notes 100 ms apart are " + juce::String(gap * 1000.0, 2) + " ms apart at the listener",
                std::abs(gap - 0.1) <= (double)bs / sr + 1e-6);
            say("concert: and they sounded (rms " + juce::String(rmsLast(0.6), 4) + ")", rmsLast(0.6) > 1e-3);
        }
        // the clocks: the Verlauf and the motion follow the player's, the delay later
        {
            A.autoPlay(true);
            run(2.5);
            const double lagBeats = A.getAutoNow() - B->getAutoNow(); // expected 0.2 s at 60 BPM
            const double phA = A.engine.motionPhase[0].load(), phB = B->engine.motionPhase[0].load();
            const double lagPhase = phA - phB; // expected 0.5 Hz * 0.2 s = 0.1
            say("concert: the Verlauf clock trails by " + juce::String(lagBeats, 3) + " beats, the motion by " +
                    juce::String(lagPhase, 3) + " cycles (expected 0.2 / 0.1)",
                std::abs(lagBeats - 0.2) < 0.03 && std::abs(lagPhase - 0.1) < 0.02);
            A.autoPlay(false);
        }
        // a stop pulled, a note 2 ms later: it sounds at the listener
        {
            setN(A, RysumProcessor::stopParamId(0), 0.0f);
            run(3.0); // (the room of the last notes has died away)
            const auto before = rmsLast(0.2);
            setN(A, RysumProcessor::stopParamId(2), 1.0f);
            run(0.5,
                [&](long long k, juce::MidiBuffer &m)
                {
                    if (k == 0)
                        m.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8)100), 96);
                });
            const auto after = rmsLast(0.25);
            say("concert: a stop pulled and a note 2 ms later sound (rms " + juce::String(before, 4) + " -> " +
                    juce::String(after, 4) + ")",
                after > 1e-3 && after > before * 4.0);
            run(0.2, [&](long long k, juce::MidiBuffer &m)
                { if (k == 0) m.addEvent(juce::MidiMessage::noteOff(1, 67), 0); });
        }
        // the pipes as bodies in the Saal: the player throws one and knocks on another - the
        // listener (standing somewhere else) sees them fly the same way, the delay later, and
        // hears the knock
        {
            setN(A, RysumProcessor::motionParamId(2),
                 A.apvts.getParameter(RysumProcessor::motionParamId(2))->convertTo0to1((float)rysum::Motion::Hover));
            B->engine.viewWalkOn = true;
            B->engine.viewX = 3.0f; // (the listener elsewhere: its own physics would push differently)
            run(1.0);
            rysum::Vec3f a0{}, b0{};
            const bool bodies = A.engine.bodyAt(2, 10, a0) && B->engine.bodyAt(2, 10, b0);
            const int knocks0 = B->concert.knocksHeardForTest();
            A.engine.playerAct(rysum::OrganEngine::Act::Throw, 2, 10, {5.0f, 3.0f, 2.0f});
            A.engine.playerAct(rysum::OrganEngine::Act::Strike, 2, 12, {a0.x, a0.y, a0.z}, 1.0f);
            std::vector<rysum::Vec3f> histA, histB;
            run(1.5, [&](long long, juce::MidiBuffer &)
                {
                    rysum::Vec3f a{}, b{};
                    A.engine.bodyAt(2, 10, a);
                    B->engine.bodyAt(2, 10, b);
                    histA.push_back(a);
                    histB.push_back(b);
                });
            // while it flies: the listener's pipe is where the player's was 200 ms before
            const int lag = (int)std::lround(0.2 * sr / bs);
            float worst = 0.0f;
            for (size_t i = (size_t)lag + 4; i < histB.size(); ++i)
            {
                float best = 1.0e9f;
                for (int d = -4; d <= 4; ++d)
                {
                    const auto &a = histA[i - (size_t)lag + (size_t)d < histA.size() ? i - (size_t)lag + (size_t)d : i];
                    const auto &b = histB[i];
                    best = juce::jmin(best, std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) +
                                                      (a.z - b.z) * (a.z - b.z)));
                }
                worst = juce::jmax(worst, best);
            }
            run(2.5);
            rysum::Vec3f a1{}, b1{};
            A.engine.bodyAt(2, 10, a1);
            B->engine.bodyAt(2, 10, b1);
            const float moved = std::sqrt((a1.x - a0.x) * (a1.x - a0.x) + (a1.y - a0.y) * (a1.y - a0.y));
            const float apart = std::sqrt((a1.x - b1.x) * (a1.x - b1.x) + (a1.y - b1.y) * (a1.y - b1.y) +
                                          (a1.z - b1.z) * (a1.z - b1.z));
            say("concert: a pipe thrown by the player flies the same at the listener (moved " + juce::String(moved, 2) +
                    " m, at most " + juce::String(worst, 3) + " m off in flight, " + juce::String(apart, 3) +
                    " m apart at rest)",
                bodies && moved > 1.0f && worst < 0.25f && apart < 0.05f);
            say("concert: the player's knock is heard at the listener (" +
                    juce::String(B->concert.knocksHeardForTest() - knocks0) + ")",
                B->concert.knocksHeardForTest() > knocks0);
            setN(A, RysumProcessor::motionParamId(2), 0.0f);
            B->engine.viewWalkOn = false;
            B->engine.viewX = 0.0f;
            run(0.5);
        }
        // the player's audio input: a click with a note at the same moment arrive together, a tone
        // goes on into the listener's input
        {
            setN(A, "inpOn", 1.0f);
            run(0.5);
            const bool switchCame = getN(*B, "inpOn") > 0.5f;
            B->concert.testResetLoud();
            float peakB = 0.0f;
            feedA = [&](long long k)
            {
                if (k == 10)
                    for (int c = 0; c < juce::jmin(2, A.getTotalNumInputChannels()); ++c)
                        ba.setSample(c, 100, 0.9f);
                if (k >= 40)
                    for (int c = 0; c < juce::jmin(2, A.getTotalNumInputChannels()); ++c)
                        for (int i = 0; i < bs; ++i)
                            ba.setSample(c, i, 0.3f * (float)std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * (double)(k * bs + i) / sr));
            };
            run(1.6,
                [&](long long k, juce::MidiBuffer &m)
                {
                    if (k == 10)
                        m.addEvent(juce::MidiMessage::noteOn(1, 72, (juce::uint8)100), 100);
                    if (k == 30)
                        m.addEvent(juce::MidiMessage::noteOff(1, 72), 0);
                    if (k > 200)
                        peakB = juce::jmax(peakB, B->engine.inPeak.load());
                });
            feedA = {};
            const auto notes = B->concert.testNoteTimes();
            const double apart = notes.empty() ? 1.0 : B->concert.testLoudAt() - notes.back();
            say("concert: the player's input comes (switch " + juce::String(switchCame ? "on" : "off") +
                    "), a click and a note played together are " + juce::String(apart * 1000.0, 2) +
                    " ms apart at the listener, a tone reaches its input (peak " + juce::String(peakB, 3) + ")",
                A.getTotalNumInputChannels() > 0 && switchCame && B->concert.testLoudAt() > 0.0 &&
                    std::abs(apart) < 0.002 && peakB > 0.2f && peakB < 0.4f);
            setN(A, "inpOn", 0.0f);
            run(0.5);
        }
        // the player talks: the input goes to the listeners as a voice (the input itself is off)
        {
            B->concert.testResetLoud();
            A.concert.setTalking(true);
            feedA = [&](long long k)
            {
                for (int c = 0; c < juce::jmin(2, A.getTotalNumInputChannels()); ++c)
                    for (int i = 0; i < bs; ++i)
                        ba.setSample(c, i, 0.5f * (float)std::sin(2.0 * juce::MathConstants<double>::pi * 300.0 * (double)(k * bs + i) / sr));
            };
            run(1.2);
            const float spoke = B->concert.testVoicePeak();
            const bool heard = B->concert.voiceHeard();
            A.concert.setTalking(false);
            run(0.3);
            B->concert.testResetLoud();
            run(1.0);
            feedA = {};
            const float after = B->concert.testVoicePeak();
            say("concert: the player talks - the listener hears the voice (peak " + juce::String(spoke, 3) + ", " +
                    (heard ? "shown" : "not shown") + "), not after the button is off (" + juce::String(after, 4) + ")",
                A.getTotalNumInputChannels() > 0 && spoke > 0.3f && spoke < 0.7f && heard && after < 1.0e-3f);
        }
        // the others in the Saal: the player sees the listener where it stands, the listener the player
        {
            B->concert.setName("Anna");
            B->walkPose[0] = 2.0f;
            B->walkPose[1] = 3.0f;
            B->walkPose[2] = 45.0f;
            A.walkPose[0] = -1.0f;
            A.walkPose[1] = 4.0f;
            A.walkPose[2] = 180.0f;
            run(0.6);
            const auto fa = A.concert.figures(), fb = B->concert.figures();
            const bool seesListener = fa.size() == 1 && fa[0].name == "Anna" && std::abs(fa[0].x - 2.0f) < 1e-4f &&
                                      std::abs(fa[0].y - 3.0f) < 1e-4f && std::abs(fa[0].yaw - 45.0f) < 1e-4f;
            const bool seesPlayer = fb.size() == 1 && fb[0].id == 0 && std::abs(fb[0].x + 1.0f) < 1e-4f &&
                                    std::abs(fb[0].y - 4.0f) < 1e-4f && std::abs(fb[0].yaw - 180.0f) < 1e-4f;
            say("concert: the player sees the listener in the Saal (" + juce::String((int)fa.size()) + " figure" +
                    (fa.empty() ? juce::String() : ", " + fa[0].name) + "), the listener sees the player (" +
                    juce::String((int)fb.size()) + ", not itself)",
                seesListener && seesPlayer);
            A.walkPose[0] = A.walkPose[1] = A.walkPose[2] = 0.0f;
        }
        // claps: everyone's, heard by everyone from where the clapper stands - the listener its own at once
        // (no leave needed); the pipes react to a listener the player chose; the input where the player stands
        {
            using Act = rysum::OrganEngine::Act;
            auto setPlain = [](RysumProcessor &p, const juce::String &id, float v)
            {
                if (auto *q = p.apvts.getParameter(id))
                    q->setValueNotifyingHost(q->convertTo0to1(v));
            };
            A.concert.setGuestHands(0);
            B->walkPose[0] = 2.0f;
            B->walkPose[1] = 3.0f;
            A.walkPose[0] = -1.0f;
            A.walkPose[1] = 4.0f;
            run(0.8);
            const int aPlaced0 = A.engine.clapsPlaced.load(), bHeard0 = B->engine.clapsHeard.load(),
                      bPlaced0 = B->engine.clapsPlaced.load();
            // the listener claps, as its key C does
            B->engine.localAct(Act::Clap);
            B->engine.playerAct(Act::Clap);
            run(1.0);
            const int playerHeard = A.engine.clapsPlaced.load() - aPlaced0;
            const float fromListener = A.engine.lastClapDist.load();
            const int ownHeard = B->engine.clapsHeard.load() - bHeard0, echo = B->engine.clapsPlaced.load() - bPlaced0;
            // the player claps where it stands (its ears two metres to the left of the listening place)
            A.engine.viewWalkOn = true;
            A.engine.viewX = -2.0f;
            run(0.4);
            A.engine.playerAct(Act::Clap);
            run(1.0);
            const int listenerHeard = B->engine.clapsPlaced.load() - bPlaced0 - echo;
            const float fromPlayer = B->engine.lastClapDist.load();
            A.engine.viewWalkOn = false;
            A.engine.viewX = 0.0f;
            say("concert: claps - the listener's (without leave) is heard at the player from " + juce::String(fromListener, 2) +
                    " m (expected 3.6), at the listener itself at once and once (" + juce::String(ownHeard) + ", echo " +
                    juce::String(echo) + "); the player's at the listener from " + juce::String(fromPlayer, 2) +
                    " m (expected 2) (" + juce::String(listenerHeard) + ")",
                playerHeard == 1 && std::abs(fromListener - 3.6f) < 0.5f && ownHeard == 1 && echo == 0 &&
                    listenerHeard == 1 && std::abs(fromPlayer - 2.0f) < 0.5f);

            // the pipes react to the listener the player chose: drawn to it as to the player
            const auto fa = A.concert.figures();
            const int bId = fa.empty() ? -1 : fa[0].id;
            setN(A, RysumProcessor::motionParamId(2),
                 A.apvts.getParameter(RysumProcessor::motionParamId(2))->convertTo0to1((float)rysum::Motion::Hover));
            setPlain(A, "lvPlayerMode", 1.0f);
            setPlain(A, "lvPlayerForce", 1.0f);
            setPlain(A, "lvPlayerRange", 3.0f);
            const rysum::Vec3f bAt{A.engine.homeX[0].load() + 2.0f, A.engine.homeY[0].load() + 3.0f, A.engine.homeZ[0].load()};
            auto meanTo = [&](rysum::Vec3f q)
            {
                double sum = 0.0;
                int cnt = 0;
                for (int k = 0; k < rysum::kNumKeys; ++k)
                {
                    rysum::Vec3f v{};
                    if (A.engine.bodyAt(2, k, v))
                    {
                        sum += std::sqrt((v.x - q.x) * (v.x - q.x) + (v.y - q.y) * (v.y - q.y));
                        ++cnt;
                    }
                }
                return cnt > 0 ? sum / cnt : 1.0e9;
            };
            A.engine.playerAct(Act::Home);
            run(2.0);
            run(3.0);
            const double off = meanTo(bAt);
            A.engine.playerAct(Act::Home);
            run(2.0);
            A.concert.setPulls(bId, true);
            run(3.0);
            const double on = meanTo(bAt);
            const bool chosen = A.concert.pulls(bId) && A.engine.numPeople.load() == 1 && A.engine.people[0].pulls.load();
            A.concert.setPulls(bId, false);
            setPlain(A, "lvPlayerMode", 0.0f);
            A.engine.playerAct(Act::Home);
            say("concert: the pipes react to a listener the player chose - on average " + juce::String(on, 2) +
                    " m from it, " + juce::String(off, 2) + " m when not chosen",
                bId > 0 && chosen && on < off - 0.3);

            // the input where the player stands: the listener hears it from the player's figure, the player at its face
            setPlain(A, "inpFollow", (float)(rysum::kNumStops + 1));
            setN(A, "inpOn", 1.0f);
            run(1.0);
            const float distB = B->engine.inShowDist[0].load(), distA = A.engine.inShowDist[0].load();
            const bool followCame = juce::roundToInt(B->apvts.getRawParameterValue("inpFollow")->load()) == rysum::kNumStops + 1;
            setN(A, "inpOn", 0.0f);
            setPlain(A, "inpFollow", 0.0f);
            setN(A, RysumProcessor::motionParamId(2), 0.0f);
            A.walkPose[0] = A.walkPose[1] = 0.0f;
            B->walkPose[0] = B->walkPose[1] = 0.0f;
            run(1.0);
            say("concert: the input where the player stands - the listener hears it " + juce::String(distB, 2) +
                    " m away (expected about 4.1), the player at its face (" + juce::String(distA, 2) + " m)",
                followCame && std::abs(distB - 4.12f) < 0.5f && distA < 0.6f);
        }
        // the listeners' hands: only as far as the player allows, and they act at the player
        {
            using Act = rysum::OrganEngine::Act;
            setN(A, RysumProcessor::motionParamId(2),
                 A.apvts.getParameter(RysumProcessor::motionParamId(2))->convertTo0to1((float)rysum::Motion::Hover));
            A.concert.setGuestHands(0);
            run(1.0);
            auto at = [&](RysumProcessor &p) { rysum::Vec3f v{}; p.engine.bodyAt(2, 5, v); return v; };
            auto dist = [](rysum::Vec3f a, rysum::Vec3f b)
            { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); };
            const auto p0 = at(A);
            const auto knocks0 = A.engine.impactCount.load();
            B->engine.playerAct(Act::Throw, 2, 5, {0.0f, 6.0f, 2.0f});
            B->engine.playerAct(Act::Strike, 2, 6, p0, 1.0f);
            run(1.0);
            const bool refused = dist(at(A), p0) < 0.05f && A.engine.impactCount.load() == knocks0;
            A.concert.setGuestHands(1);
            run(0.3);
            const int levelSeen1 = B->concert.allowedHands();
            B->engine.playerAct(Act::Throw, 2, 5, {0.0f, 6.0f, 2.0f});
            B->engine.playerAct(Act::Strike, 2, 6, p0, 1.0f);
            run(1.0);
            const bool knockOnly = dist(at(A), p0) < 0.05f && A.engine.impactCount.load() > knocks0;
            A.concert.setGuestHands(2);
            run(0.3);
            const int levelSeen2 = B->concert.allowedHands();
            // the listener takes the pipe: it follows the listener's hand at the player
            const rysum::Vec3f hand{p0.x + 1.5f, p0.y, p0.z + 0.5f};
            B->engine.grabX = hand.x;
            B->engine.grabY = hand.y;
            B->engine.grabZ = hand.z;
            B->engine.grabKey = 5;
            B->engine.grabStop = 2;
            run(0.8);
            const float carried = dist(at(A), hand), ownHand = dist(at(*B), hand);
            // and throws it
            B->engine.grabStop = -1;
            B->engine.grabKey = -1;
            B->engine.playerAct(Act::Throw, 2, 5, {0.0f, 6.0f, 2.0f});
            run(4.5);
            const float thrown = dist(at(A), hand), apart = dist(at(A), at(*B));
            say("concert: a listener's hands - nothing without leave (" + juce::String(refused ? "yes" : "no") +
                    "), knocking only with the first (" + juce::String(knockOnly ? "yes" : "no") + ", leave seen " +
                    juce::String(levelSeen1) + "/" + juce::String(levelSeen2) + "), the carried pipe follows its hand at the player (" +
                    juce::String(carried, 2) + " m off, " + juce::String(ownHand, 2) + " m in its own view), thrown " +
                    juce::String(thrown, 1) + " m, both see it at the same place (" + juce::String(apart, 2) + " m)",
                refused && knockOnly && levelSeen1 == 1 && levelSeen2 == 2 && carried < 0.3f && ownHand < 0.05f &&
                    thrown > 1.0f && apart < 0.1f);
            A.concert.setGuestHands(0);
            setN(A, RysumProcessor::motionParamId(2), 0.0f);
            run(0.5);
        }
        // nothing changes: the state is not sent again and again
        {
            run(0.5);
            const int seq0 = A.concert.stateSendsForTest();
            run(3.0);
            const int sends = A.concert.stateSendsForTest() - seq0;
            say("concert: an unchanged piece sends no state (" + juce::String(sends) + " in 3 s)", sends == 0);
        }
        // someone joins late while a chord is held: they hear it
        {
            B->concert.stop();
            run(1.2, [&](long long k, juce::MidiBuffer &m)
                {
                    if (k == 0)
                        for (int n : {60, 64, 67})
                            m.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                });
            const auto quiet = rmsLast(0.3);
            B->concert.startListener("127.0.0.1", 8791);
            run(1.5);
            const auto heard = rmsLast(0.5);
            say("concert: a late listener hears the held chord (rms " + juce::String(quiet, 4) + " -> " +
                    juce::String(heard, 4) + ")",
                B->concert.joined() && heard > 1e-3 && heard > quiet * 4.0);
        }
        // a wrong password: no way in
        {
            B->concert.stop();
            B->concert.setPassword("falsch");
            B->concert.startListener("127.0.0.1", 8791);
            run(1.5);
            const auto why = B->concert.status();
            say("concert: a wrong password is refused (" + why + ")", !B->concert.joined() && why.contains("Passwort") &&
                                                                     A.concert.listenerCount() == 0);
            B->concert.stop();
            B->concert.setPassword("orgel");
        }
        // through a relay (scripts/rysum_relay.py on this computer): the player and the listener both connect out
        juce::ChildProcess relay;
        {
            const auto script = samples.getParentDirectory().getChildFile("scripts").getChildFile("rysum_relay.py");
            bool up = false;
            for (auto *py : {"py", "python3", "python"})
            {
                juce::StringArray cmd;
                cmd.add(py);
                if (juce::String(py) == "py")
                    cmd.add("-3");
                cmd.addArray({script.getFullPathName(), "--host", "127.0.0.1", "--port", "8797", "--quiet", "--lifetime", "90"});
                if (!script.existsAsFile() || !relay.start(cmd, 0))
                    continue;
                for (int i = 0; i < 60 && !up; ++i)
                {
                    juce::StreamingSocket probe;
                    up = probe.connect("127.0.0.1", 8797, 200);
                    if (!up)
                        juce::Thread::sleep(100);
                }
                if (up)
                    break;
                relay.kill();
            }
            if (!up)
                say("concert: the relay starts (Python 3 and scripts/rysum_relay.py)", false);
            else
            {
                run(0.2, [&](long long k, juce::MidiBuffer &m)
                    {
                        if (k == 0)
                            m.addEvent(juce::MidiMessage::allNotesOff(1), 0);
                    });
                A.concert.stop();
                run(1.5);
                A.concert.startPerformerRelay("127.0.0.1:8797/probe");
                run(1.0);
                const auto playerSays = A.concert.status();
                B->concert.startListener("127.0.0.1:8797/probe");
                double took = 0.0;
                while (took < 6.0 && !(B->concert.joined() && A.concert.listenerCount() == 1))
                {
                    run(0.1);
                    took += 0.1;
                }
                const bool joinedVia = B->concert.joined() && A.concert.listenerCount() == 1;
                std::cout << "concert: through the relay the listener joined after " << took << " s (" << B->concert.status()
                          << ")" << std::endl;
                run(0.5);
                const auto quiet = rmsLast(0.3);
                run(1.2, [&](long long k, juce::MidiBuffer &m)
                    {
                        if (k == 0)
                            for (int n : {60, 64, 67})
                                m.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                    });
                const auto heard = rmsLast(0.5);
                run(0.2, [&](long long k, juce::MidiBuffer &m)
                    {
                        if (k == 0)
                            m.addEvent(juce::MidiMessage::allNotesOff(1), 0);
                    });
                say("concert: through the relay - the player is there (" + playerSays + "), the listener joins (" +
                        juce::String(A.concert.listenerCount()) + ") and hears a chord (rms " + juce::String(quiet, 4) + " -> " +
                        juce::String(heard, 4) + ")",
                    A.concert.viaRelay() && joinedVia && heard > 1e-3 && heard > quiet * 4.0);
                guestsTalk(A, *B, listenerAudio.mic, alsoEveryBlock, [&](double t) { run(t); }, say);
            }
        }
        // the guest's way in: the invitation as the player sends it, found in its message, the app's window with it
        {
            using rysum::ConcertLink;
            juce::SharedResourcePointer<rysum::ui::Assets> assets;
            juce::SharedResourcePointer<rysum::ui::LookAndFeel> lnf;
            juce::String a, w, a2 = "-", w2;
            const auto line = ConcertLink::makeInvite("relay.example.org:9000/abend", juce::String::fromUTF8("K\xc3\xb6nig #1/+?"));
            const bool there = ConcertLink::findInvite(ConcertLink::inviteMessage(line), a, w);
            const bool chat = ConcertLink::findInvite("> *" + line + "* (heute 20 Uhr)", a2, w2);
            juce::String x, y;
            const bool none = !ConcertLink::findInvite("rysum-konzert: morgen?", x, y) && !ConcertLink::findInvite("rysum-konzert:host/zu/viel", x, y) &&
                              !ConcertLink::findInvite("rysum-konzert:host#%%%", x, y) && !ConcertLink::findInvite("https://example.org/", x, y);
            say("concert: an invitation is found in its message (" + a + "), in a chat's quotation, and nowhere else",
                there && a == "relay.example.org:9000/abend" && w == juce::String::fromUTF8("K\xc3\xb6nig #1/+?") && chat && a2 == a && w2 == w && none);

            B->concert.stop();
            A.concert.stop();
            run(0.3);
            A.concert.setPassword("orgel");
            juce::PropertiesFile::Options po;
            po.applicationName = "guest-test";
            po.filenameSuffix = ".settings";
            auto file = outDir.getChildFile("guest-test.settings");
            file.deleteFile();
            {
                juce::PropertiesFile set(file, po);
                rysum::ui::konzert::ListenerMain guest(*B, nullptr, set);
                guest.setLookAndFeel(&lnf.get());
                guest.setSize(1280, 760);
                auto shoot = [&](const char *name)
                {
                    auto img = guest.createComponentSnapshot(guest.getLocalBounds(), true, 1.0f);
                    auto f = outDir.getChildFile(name);
                    f.deleteFile();
                    juce::FileOutputStream os(f);
                    juce::PNGImageFormat().writeImageToStream(img, os);
                };
                const bool lobbyFirst = guest.inLobby();
                shoot("ui_gast_ohne.png");
                auto until = [&](double most, auto done)
                {
                    double t = 0.0;
                    for (; t < most && !done(); t += 0.1) { run(0.1); guest.refreshForTest(); }
                    return t;
                };
                // a wrong password: back to the fields, with the reason
                A.concert.startPerformer(8791, true);
                guest.takeInvite(ConcertLink::makeInvite("127.0.0.1:8791", "falsch"));
                guest.joinForTest();
                until(6.0, [&] { return guest.troubleForTest().isNotEmpty(); });
                const auto why = guest.troubleForTest();
                shoot("ui_gast_falsch.png");
                say("concert: the guest with a wrong password is back at the fields (" + why + ")",
                    lobbyFirst && why.contains("Passwort") && guest.inLobby() && B->concert.role() == ConcertLink::Role::off);
                // early, and with an address that leads nowhere first: it waits, and comes in once the player plays
                A.concert.stop();
                guest.takeInvite(ConcertLink::inviteMessage(ConcertLink::makeInvite("127.0.0.1:8799,127.0.0.1:8791", "orgel")));
                shoot("ui_gast_einladung.png");
                guest.joinForTest();
                until(3.0, [&] { return false; });
                const bool waits = guest.inLobby() && B->concert.role() == ConcertLink::Role::listener && !B->concert.gaveUp();
                A.concert.startPerformer(8791, true);
                A.concert.setGuestHands(2);
                const double took = until(15.0, [&] { return !guest.inLobby(); });
                until(1.0, [&] { return B->concert.allowedHands() == 2; });
                say("concert: a guest who comes early waits, and enters " + juce::String(took, 1) + " s after the player starts, by the second address; may touch the pipes: " +
                        juce::String(B->concert.allowedHands()),
                    waits && B->concert.joined() && !guest.inLobby() && B->concert.allowedHands() == 2);
                guest.micForTest(true);
                listenerAudio.mic = 0.4f;
                until(1.0, [&] { return false; });
                shoot("ui_gast_im_saal.png");
                guest.micForTest(false);
                listenerAudio.mic = 0.0f;
                guest.joinForTest();
                run(0.3);
                guest.refreshForTest();
                say("concert: the guest leaves and is before the door again", guest.inLobby() && B->concert.role() == ConcertLink::Role::off);
                // in again, for what follows
                guest.joinForTest();
                until(10.0, [&] { return B->concert.joined(); });
                guest.setLookAndFeel(nullptr);
            }
            {
                auto panel = rysum::ui::makeConcertPanel(A);
                panel->setLookAndFeel(&lnf.get());
                auto img = panel->createComponentSnapshot(panel->getLocalBounds(), true, 1.5f);
                panel->setLookAndFeel(nullptr);
                auto f = outDir.getChildFile("ui_konzert_einladung.png");
                f.deleteFile();
                juce::FileOutputStream os(f);
                juce::PNGImageFormat().writeImageToStream(img, os);
            }
        }
        // the player leaves: the listener falls silent and gets its own setup back
        {
            A.concert.stop();
            run(3.0);
            const auto silent = rmsLast(0.5);
            say("concert: the player gone, the listener falls silent (rms " + juce::String(silent, 5) + ")",
                silent < 2e-4);
            B->concert.stop();
            run(0.2);
            say("concert: the listener's own setup is back (air " + juce::String(getN(*B, "air"), 3) + ")",
                std::abs(getN(*B, "air") - airOwn) < 1e-4f && std::abs(getN(*B, "output") - outOwn) < 1e-6f);
        }
        setN(*B, "output", outBefore);
        relay.kill();
        listenerAudio.stopThread(3000);
        B->releaseResources();
        B.reset();
    }

    /** a player for the listener app (RYSUM_CONCERT_SERVE=port): waits for a listener on this
        computer, then plays a chord and throws a pipe for a few seconds, in real time */
    void serveConcert()
    {
        auto &A = *proc;
        const int port = juce::String(std::getenv("RYSUM_CONCERT_SERVE")).getIntValue();
        constexpr int bs = 256;
        constexpr double sr = 48000.0;
        A.setRateAndBufferSizeDetails(sr, bs);
        A.prepareToPlay(sr, bs);
        juce::AudioBuffer<float> buf(juce::jmax(2, A.getTotalNumOutputChannels()), bs);
        auto setN = [&](const juce::String &id, float plain)
        {
            if (auto *q = A.apvts.getParameter(id))
                q->setValueNotifyingHost(q->convertTo0to1(plain));
        };
        for (int s = 0; s < rysum::kNumStops; ++s)
            setN(RysumProcessor::stopParamId(s), s == 0 ? 1.0f : 0.0f);
        setN(RysumProcessor::motionParamId(0), (float)rysum::Motion::Hover);
        // (the player stands five metres ahead of the listening place, facing it)
        A.walkPose[0] = 0.0f;
        A.walkPose[1] = 5.0f;
        A.walkPose[2] = 180.0f;
        const bool ok = A.concert.startPerformer(port, true);
        A.concert.setGuestHands(2); // (the listener app shows its hands)
        std::cout << "serve: playing on port " << port << (ok ? "" : " FAILED") << std::endl;
        double start = juce::Time::getMillisecondCounterHiRes();
        long long k = 0;
        int joinedAt = -1;
        for (; k < (long long)(40.0 * sr / bs); ++k)
        {
            juce::MidiBuffer m;
            if (joinedAt < 0 && A.concert.listenerCount() > 0)
                joinedAt = (int)k;
            if (joinedAt >= 0)
            {
                const long long j = k - joinedAt;
                if (j == (long long)(1.0 * sr / bs))
                    for (int n : {48, 55, 60, 64})
                        m.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                if (j == (long long)(2.0 * sr / bs))
                {
                    A.engine.playerAct(rysum::OrganEngine::Act::Throw, 0, 12, {4.0f, 6.0f, 3.0f});
                    rysum::Vec3f p{};
                    A.engine.bodyAt(0, 14, p);
                    A.engine.playerAct(rysum::OrganEngine::Act::Strike, 0, 14, {p.x, p.y, p.z}, 1.2f);
                }
                if (j == (long long)(7.0 * sr / bs))
                    for (int n : {48, 55, 60, 64})
                        m.addEvent(juce::MidiMessage::noteOff(1, n), 0);
                if (j > (long long)(16.0 * sr / bs))
                    break;
            }
            buf.clear();
            A.processBlock(buf, m);
            const double due = start + (double)(k + 1) * bs / sr * 1000.0;
            while (juce::Time::getMillisecondCounterHiRes() < due)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(1);
        }
        rysum::Vec3f p{};
        A.engine.bodyAt(0, 12, p);
        std::cout << "serve: listener came " << (joinedAt >= 0 ? "yes" : "no") << ", thrown pipe at " << p.x << " "
                  << p.y << " " << p.z << std::endl;
        A.concert.stop();
    }

    void testMidiTuning()
    {
        bool passed = true;
        auto check = [&](bool ok, const char *message)
        {
            std::cout << (ok ? "  ok    " : "  FAIL  ") << message << std::endl;
            passed = passed && ok;
        };
        auto set = [&](const char *id, float value)
        {
            auto *parameter = proc->apvts.getParameter(id);
            parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        };
        check(proc->getLibrary() != nullptr, "MIDI tuning test loaded the sample library");
        check(!proc->mtsHasMaster(), "MIDI tuning fallback test has no external master");
        if (proc->mtsHasMaster() || proc->getLibrary() == nullptr)
        {
            setApplicationReturnValue(1);
            return;
        }
        proc->setRateAndBufferSizeDetails(48000.0, 512);
        proc->prepareToPlay(48000.0, 512);
        set("temperament", static_cast<float>(RysumProcessor::kMtsTuning));
        set("output", 0.0f);
        set("dsfOn", 1.0f);
        set("dsfMidi", 1.0f);
        set("dsfOffset", 0.0f);
        set("dsfFootage", 2.0f);
        set("dsfMixtur", 1.0f);
        juce::AudioBuffer<float> audio(36, 512);
        for (const float pitch : {-200.0f, 0.0f, 100.0f})
        {
            set("pitch", pitch);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100)), 0);
            audio.clear();
            proc->processBlock(audio, midi);
            const auto params = proc->readParams();
            check(params.notes != nullptr && params.correctSamplePitch && params.pitchCents == 0.0,
                  "MIDI fallback uses calibrated absolute frequencies independently of Stimmton");
            bool equalTemperament = params.notes != nullptr;
            if (params.notes != nullptr)
                for (int channel = 0; channel < 16; ++channel)
                    for (const int note : {36, 60, 69, 81})
                    {
                        const auto index = static_cast<std::size_t>(channel * 128 + note);
                        const double expected = 440.0 * std::exp2((note - 69.0) / 12.0);
                        equalTemperament = equalTemperament && params.notes->mapped[index] != 0 &&
                                           std::abs(params.notes->hz[index] - expected) < 0.001;
                    }
            check(equalTemperament, "MIDI fallback is 12edo at A4 = 440 Hz on all channels");
            check(std::abs(proc->getReferenceToneFrequency() - 440.0) < 0.001,
                  "Testton follows the 440 Hz fallback");
        }
        const auto fallback = proc->getTuningStatus();
        check(fallback.contains("12edo") && fallback.contains("440 Hz") &&
                  !fallback.contains("Originalstimmung"),
              "fallback status identifies 12edo and 440 Hz");
        const juce::uint8 sysex[]{0xF0, 0x7F, 0x7F, 0x08, 0x02, 0x00,
                                 0x01, 69, 70, 0x00, 0x00, 0xF7};
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage(sysex, static_cast<int>(sizeof(sysex))), 0);
        audio.clear();
        proc->processBlock(audio, midi);
        const auto params = proc->readParams();
        const double expected = 440.0 * std::exp2(1.0 / 12.0);
        check(params.notes != nullptr && std::abs(params.notes->hz[69] - expected) < 0.001 &&
                  params.pitchCents == 0.0,
              "received MTS SysEx replaces the fallback with its absolute pitch");
        check(std::abs(proc->getReferenceToneFrequency() - expected) < 0.001,
              "held Testton follows the received MIDI tuning");
        check(proc->getTuningStatus() == "MIDI Tuning (MTS-ESP) empfangen",
              "received tuning status has no equal-temperament scale name");
        proc->releaseResources();
        setApplicationReturnValue(passed ? 0 : 1);
    }

    juce::File samples, outDir;
    std::unique_ptr<RysumProcessor> proc;
    std::unique_ptr<RysumEditor> editor;
    int waited = 0, stage = 0;
    juce::File irFile;
};

START_JUCE_APPLICATION(SnapshotApp)
