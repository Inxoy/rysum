// MIDI-Regler: the presets of the assignments (built in and the user's own) and what the link to a
// Launch Control XL 3 needs of the processor. Message thread.
#include "Lang.h"
#include "LaunchLink.h"
#include "PluginProcessor.h"

using namespace rysum;

namespace
{
constexpr int kLaunchFaders = 0, kLaunchEnc = 8, kLaunchButtons = 32; // first control of each kind (LaunchLink)

/** collects one preset */
struct Table
{
    juce::ValueTree t{"MIDIMAP"};
    int slot = 0;
    void map(int code, const juce::String &param, bool toggle = false, float lo = 0.0f, float hi = 1.0f)
    {
        juce::ValueTree e("MAP");
        e.setProperty("slot", slot++, nullptr);
        e.setProperty("cc", code, nullptr);
        e.setProperty("channel", 0, nullptr);
        e.setProperty("param", param, nullptr);
        e.setProperty("lo", lo, nullptr);
        e.setProperty("hi", hi, nullptr);
        e.setProperty("toggle", toggle, nullptr);
        t.appendChild(e, nullptr);
    }
    void name(int code, const char *n)
    {
        juce::ValueTree e("NAME");
        e.setProperty("code", code, nullptr);
        e.setProperty("name", juce::String::fromUTF8(n), nullptr);
        t.appendChild(e, nullptr);
    }
    void button(int code, const juce::String &target)
    {
        juce::ValueTree e("BUTTON");
        e.setProperty("code", code, nullptr);
        e.setProperty("channel", 0, nullptr);
        e.setProperty("target", target, nullptr);
        t.appendChild(e, nullptr);
    }
};

using P = RysumProcessor;
const char *const kSwitches[8]{"freeze", "tremOn", "windOn", "simOn", "motionSync", "voxOn", "glkOn", "lucOn"};
int stopAt(int column) { return kDisplayOrder[(size_t)column]; }

// ---- the pages of the Launch Control XL 3
const char *const kTimePageName = "Verlauf";
constexpr int kTimePage = 12;
/** one thing of each stop, in the order of the columns */
juce::String ofStop(const char *base, int column) { return base + juce::String(stopAt(column)); }

/** one thing a macro takes along ("*" at the end: of all eight stops) */
struct Part
{
    const char *id;
    float lo, hi;
};
struct Macro
{
    const char *name;
    std::vector<Part> parts;
};
const std::vector<Macro> &macros()
{
    static const std::vector<Macro> m{
        {"Sturm", {{"tremDepth", 0.2f, 1.0f}, {"tremRate", 0.35f, 0.8f}, {"tremOn", 0.0f, 1.0f}, {"fxLeakLevel", 0.0f, 0.8f}, {"lvBellows", 0.0f, 0.9f}, {"pipeHauch*", 0.1f, 0.8f}}},
        {"Nebel", {{"irWet", 0.5f, 0.9f}, {"simScatter", 0.3f, 1.0f}, {"air", 0.5f, 1.0f}, {"lookFog", 0.0f, 0.9f}, {"pipeWidth*", 0.0f, 0.7f}}},
        {"Zerst\xc3\xa4uben", {{"cloudMix*", 0.0f, 1.0f}, {"cloudSpread*", 0.15f, 1.0f}, {"cloudSize*", 0.6f, 0.2f}, {"cloudScatter*", 0.1f, 0.9f}}},
        {"Ferne", {{"depthEmph", 0.0f, 0.8f}, {"distAmount", 0.7f, 1.0f}, {"layDist*", 0.25f, 0.9f}}},
        {"Wirbel", {{"depth*", 0.15f, 1.0f}, {"rate*", 0.5f, 0.7f}, {"doppler", 0.2f, 0.6f}, {"motion*", 0.0f, 0.0f}}},
        {"Verfall", {{"degAmount", 0.0f, 0.9f}, {"spcErode", 0.0f, 0.8f}, {"degDropouts", 0.1f, 0.7f}, {"lookWalls", 0.0f, 0.9f}, {"lookWear", 0.0f, 1.0f}}},
        {"Glas", {{"simIce", 0.0f, 0.9f}, {"detune", 0.0f, 0.4f}, {"lookShine", 0.0f, 1.0f}, {"pipeHiGain*", 0.57f, 0.95f}}},
        {"Traum", {{"fxDexMix", 0.0f, 0.8f}, {"fxExpoMix", 0.0f, 0.8f}, {"fxEchoLevel", 0.0f, 0.6f}, {"freezeSmear", 0.3f, 1.0f}, {"lookTrails", 0.0f, 1.0f}}}};
    return m;
}

void addMacro(Table &T, int code, const Macro &m, bool hold)
{
    for (const auto &p : m.parts)
    {
        const juce::String id(p.id);
        for (int c = 0; c < (id.endsWithChar('*') ? 8 : 1); ++c)
        {
            // (the figure of the motion: "Rotation" from the middle on)
            const float hi = id == "motion*" ? 1.0f / (float)(motionNames().size() - 1) : p.hi;
            T.map(code, id.endsWithChar('*') ? ofStop(id.dropLastCharacters(1).toRawUTF8(), c) : id, false, hold ? hi : p.lo, hi);
        }
    }
    T.name(code, m.name);
}

juce::ValueTree novation()
{
    Table T;
    int page = 0;
    auto enc = [&](int row, int c) { return P::launchCode(page, kLaunchEnc + row * 8 + c); };
    auto low = [&](int c) { return P::launchCode(page, kLaunchButtons + 8 + c); };
    auto title = [&](const char *n) { T.t.setProperty("page" + juce::String(page), juce::String::fromUTF8(n), nullptr); };
    // the wind on the big faders, the stops on the buttons under them: on nearly every page
    auto winds = [&] { for (int c = 0; c < 8; ++c) T.map(P::launchCode(page, kLaunchFaders + c), P::windParamId(stopAt(c))); };
    auto stops = [&] { for (int c = 0; c < 8; ++c) T.map(P::launchCode(page, kLaunchButtons + c), P::stopParamId(stopAt(c)), true); };
    // a page where every column is a stop: three things of it
    auto perStop = [&](const char *n, std::array<Part, 3> rows)
    {
        title(n);
        winds();
        stops();
        for (int row = 0; row < 3; ++row)
            for (int c = 0; c < 8; ++c) T.map(enc(row, c), ofStop(rows[(size_t)row].id, c), false, rows[(size_t)row].lo, rows[(size_t)row].hi);
    };
    // a page of everything else, the stops still at hand
    auto shared = [&](const char *n, const char *const (&ids)[3][8])
    {
        title(n);
        winds();
        stops();
        for (int row = 0; row < 3; ++row)
            for (int c = 0; c < 8; ++c) T.map(enc(row, c), ids[row][c]);
    };

    // 1: the organ
    perStop("Orgel", {{{"vol", 0, 1}, {"cloudMix", 0, 1}, {"rate", 0.25f, 0.75f}}});
    for (int c = 0; c < 8; ++c) T.map(low(c), kSwitches[c], true);
    // 2: wind; the lower buttons blow a stop at full wind while held
    ++page;
    perStop("Wind", {{{"pipeHauch", 0, 1}, {"pipeLeak", 0, 1}, {"pipeTrem", 0, 1}}});
    for (int c = 0; c < 8; ++c) { T.map(low(c), P::windParamId(stopAt(c)), false, 1.0f, 1.0f); T.name(low(c), "Voller Wind"); }
    // 3, 4: the grain cloud; the lower buttons switch it on and lay it flat
    ++page;
    perStop("K\xc3\xb6rner", {{{"cloudMix", 0, 1}, {"cloudSpread", 0, 1}, {"cloudSize", 0, 1}}});
    for (int c = 0; c < 8; ++c) T.map(low(c), ofStop("cloudMix", c), true, 0.0f, 0.7f);
    ++page;
    perStop("K\xc3\xb6rner fein", {{{"cloudDens", 0, 1}, {"cloudScatter", 0, 1}, {"cloudPitchRnd", 0, 1}}});
    for (int c = 0; c < 8; ++c) T.map(low(c), ofStop("cloudFlat", c), true);
    // 5: the speech of the pipes; the lower buttons leave only the attack
    ++page;
    perStop("Pfeifen", {{{"pipeAtt", 0, 1}, {"pipeHiGain", 0, 1}, {"pipeRep", 0, 1}}});
    for (int c = 0; c < 8; ++c) T.map(low(c), ofStop("pipeIso", c), true);
    // 6: motion; the lower buttons hold a stop still
    ++page;
    perStop("Bewegung", {{{"motion", 0, 1}, {"rate", 0.25f, 0.75f}, {"depth", 0, 1}}});
    for (int c = 0; c < 8; ++c) { T.map(low(c), P::rateParamId(stopAt(c)), false, 0.5f, 0.5f); T.name(low(c), "Steht still"); }
    // 7: where each stop is; the lower buttons fetch it close while held
    ++page;
    perStop("Ort", {{{"layDist", 0, 1}, {"layElev", 0, 1}, {"pipeWidth", 0, 1}}});
    for (int c = 0; c < 8; ++c) { T.map(low(c), ofStop("layDist", c), false, 0.0f, 0.0f); T.name(low(c), "Ganz nah"); }

    // 8: one stop in depth, chosen with the first row of buttons or Track (written down for the first stop)
    ++page;
    title("Ein Register");
    T.t.setProperty("stopPages", 1 << page, nullptr);
    {
        static const char *const faders[8]{"swind0", "vol0", "cloudMix0", "cloudSpread0", "cloudSize0", "cloudDens0", "layDist0", "pipeWidth0"};
        static const char *const rows[3][8]{
            {"cloudScatter0", "cloudRateRnd0", "cloudSizeRnd0", "cloudPitch0", "cloudPitchRnd0", "cloudAtt0", "cloudDec0", "cloudShape0"},
            {"pipeAtt0", "pipeSharp0", "pipeIso0", "pipeRep0", "pipePuff0", "pipeHiFreq0", "pipeHiGain0", "pipeHiShape0"},
            {"motion0", "rate0", "depth0", "ellipse0", "layElev0", "pipeHauch0", "pipeLeak0", "pipeTrem0"}};
        for (int c = 0; c < 8; ++c) T.map(P::launchCode(page, kLaunchFaders + c), faders[c]);
        for (int row = 0; row < 3; ++row)
            for (int c = 0; c < 8; ++c)
            {
                const bool rate = juce::String(rows[row][c]) == "rate0";
                T.map(enc(row, c), rows[row][c], false, rate ? 0.25f : 0.0f, rate ? 0.75f : 1.0f);
            }
        T.map(low(0), "stop0", true);
        T.map(low(1), "swind0", false, 1.0f, 1.0f); T.name(low(1), "Voller Wind");
        T.map(low(2), "cloudMix0", true, 0.0f, 0.7f);
        T.map(low(3), "cloudFlat0", true);
        T.map(low(4), "pipeIso0", true);
        T.map(low(5), "rate0", false, 0.5f, 0.5f); T.name(low(5), "Steht still");
        T.map(low(6), "layDist0", false, 0.0f, 0.0f); T.name(low(6), "Ganz nah");
        T.map(low(7), "pipeRep0", true);
    }

    // 9: macros on the faders, the wind above them; the lower buttons throw a macro to its end while held
    ++page;
    title("Makros");
    stops();
    for (int c = 0; c < 8; ++c)
    {
        static const char *const world[8]{"master", "wind", "tempo", "pitch", "irDirect", "simTail", "simSize", "simHigh"};
        addMacro(T, P::launchCode(page, kLaunchFaders + c), macros()[(size_t)c], false);
        T.map(enc(0, c), P::windParamId(stopAt(c)));
        T.map(enc(1, c), P::volParamId(stopAt(c)));
        T.map(enc(2, c), world[c]);
        addMacro(T, low(c), macros()[(size_t)c], true);
    }

    // 10: sound and room; the lower buttons: the effect above, off or half way up
    ++page;
    static const char *const sound[3][8]{
        {"irWet", "irDirect", "simTail", "simEr", "simSize", "simAbs", "simHigh", "simScatter"},
        {"master", "wind", "tremRate", "tremDepth", "detune", "pitch", "doppler", "freezeSmear"},
        {"degAmount", "spcErode", "spcWeather", "lvBellows", "lvPure", "fxExpoMix", "fxDexMix", "simIce"}};
    shared("Klang und Raum", sound);
    for (int c = 0; c < 8; ++c) T.map(low(c), sound[2][c], true, 0.0f, c == 4 ? 1.0f : 0.5f);

    // 11: glitches of the pipes, the room and the picture; the lower buttons: the picture's at full while held
    ++page;
    static const char *const broken[3][8]{
        {"degGrain", "degDropouts", "degWobble", "degBits", "degRate", "degStutter", "degSplice", "degZero"},
        {"spcGlRate", "spcGlCount", "spcGlLenMax", "spcGlEdge", "spcGlErase", "spcGlRotate", "spcGlDegrade", "spcGlAngle"},
        {"glitchMosh", "glitchSort", "glitchSplit", "glitchCrush", "glitchTear", "glitchScan", "glitchStutter", "glitchAttack"}};
    shared("Glitch", broken);
    for (int c = 0; c < 8; ++c) T.map(low(c), broken[2][c], false, 1.0f, 1.0f);

    // 12: the 3D view and the hands
    ++page;
    static const char *const saal[3][8]{
        {"lookDay", "lookHour", "lookRays", "lookRayWidth", "lookFog", "lookDust", "lookDustStir", "lookShadows"},
        {"lookRelief", "lookTrails", "lookTrailLen", "lookPipeLight", "lookPipeHue", "lookPipeReach", "lookShine", "lookWear"},
        {"choreoPattern", "choreoTime", "choreoAmt", "glitchTime", "lookRipple", "lookFocus", "lookWalls", "beatSway"}};
    shared("3D-Saal", saal);
    const char *const targets[5]{"@begehen/E Druckwelle", "@begehen/Los (J)", "@begehen/Wirbelwind",
                                 "@begehen/R Zur\xc3\xbc" "ckrufen", "@begehen/Magnet"};
    for (int c = 0; c < 5; ++c) T.button(low(c), juce::String::fromUTF8(targets[c]));
    T.map(low(5), "lookPhoto", true);
    T.map(low(6), "fieldOn", true);
    T.button(low(7), "@begehen/L Licht aus");
    T.t.setProperty("launch", true, nullptr);

    // 13: the Verlauf (TimelineDeck: nothing of it is an assignment, so all of it can still be learned over)
    ++page;
    title(kTimePageName);
    T.t.setProperty("timePages", 1 << page, nullptr);
    return T.t; // (14 to 16 are free)
}

/** any controller of eight columns: faders, up to three rows of knobs, rows of buttons (-1 = none) */
juce::ValueTree eightColumns(std::function<int(int kind, int column)> code)
{
    Table T;
    for (int kind = 0; kind < 6; ++kind)
        for (int c = 0; c < 8; ++c)
        {
            const int s = stopAt(c), k = code(kind, c);
            if (k < 0) continue;
            switch (kind)
            {
                case 0: T.map(k, P::volParamId(s)); break;
                case 1: T.map(k, P::windParamId(s)); break;
                case 2: T.map(k, P::rateParamId(s)); break;
                case 3: T.map(k, P::depthParamId(s)); break;
                case 4: T.map(k, P::stopParamId(s), true); break;
                default: T.map(k, kSwitches[c], true); break;
            }
        }
    return T.t;
}

struct Factory
{
    const char *name;
    juce::ValueTree (*make)();
};
const Factory kFactory[]{
    {"Novation Launch Control XL 3", novation},
    // (what it sends by itself, without the link: Rysum's first page)
    {"Launch Control XL 3 \xc2\xb7 nur CC", [] { return eightColumns([](int k, int c) {
         const int base[6]{13, 5, 21, 29, 37, 45}; // (the wind on its faders)
         return base[k] + c; }); }},
    {"Korg nanoKONTROL2", [] { return eightColumns([](int k, int c) {
         const int base[6]{0, 16, -1, -1, 32, 48}; // (S pulls the stop, M the switches)
         return base[k] < 0 ? -1 : base[k] + c; }); }},
    {"Akai MIDImix", [] { return eightColumns([](int k, int c) {
         const int block = (c < 4 ? 16 : 46) + 4 * (c % 4);
         if (k == 0) return block + 3;
         if (k <= 3) return block + k - 1;
         return P::kNoteCode + (k == 4 ? 1 : 3) + 3 * c; }); }}, // (Mute pulls the stop, Rec the switches)
    {"8 Drehregler (CC 70\xe2\x80\x93" "77)", [] { Table T;
         const char *const ids[8]{"master", "wind", "tremRate", "tremDepth", "irWet", "detune", "doppler", "degAmount"};
         for (int c = 0; c < 8; ++c) T.map(70 + c, ids[c]);
         return T.t; }},
    {"Leer", [] { return Table().t; }}};

juce::String tidy(const juce::ValueTree &t)
{
    // what counts when two tables are compared: the assignments by slot, whatever wrote them
    juce::StringArray l;
    for (auto e : t)
        if (e.hasType("BUTTON"))
            l.add("b" + e["code"].toString() + "/" + e["channel"].toString() + "/" + e["target"].toString());
        else if (e.hasType("MAP"))
            l.add("m" + e["slot"].toString() + "/" + e["cc"].toString() + "/" + e["channel"].toString() + "/" + e["param"].toString() +
                  "/" + juce::String((float)e["lo"], 3) + "/" + juce::String((float)e["hi"], 3) + "/" + ((bool)e["toggle"] ? "1" : "0"));
    l.sort(false);
    return l.joinIntoString("|");
}
} // namespace

juce::File RysumProcessor::midiPresetFolder()
{
    return midiMapFile().getParentDirectory().getChildFile("MIDI-Presets");
}

juce::StringArray RysumProcessor::midiPresetNames(bool own)
{
    juce::StringArray n;
    if (!own)
    {
        for (const auto &f : kFactory) n.add(juce::String::fromUTF8(f.name));
        return n;
    }
    for (const auto &f : midiPresetFolder().findChildFiles(juce::File::findFiles, false, "*.xml"))
        n.add(f.getFileNameWithoutExtension());
    n.sortNatural();
    return n;
}

juce::ValueTree RysumProcessor::midiPreset(const juce::String &name, bool own)
{
    if (!own)
    {
        for (const auto &f : kFactory)
            if (name == juce::String::fromUTF8(f.name)) return f.make();
        return {};
    }
    if (cleanPatchName(name).isEmpty()) return {};
    if (auto xml = juce::XmlDocument::parse(midiPresetFolder().getChildFile(cleanPatchName(name) + ".xml")))
    {
        auto t = juce::ValueTree::fromXml(*xml);
        if (t.hasType("MIDIMAP")) return t;
    }
    return {};
}

bool RysumProcessor::midiPresetChanged() const
{
    return tidy(midiMapState()) != tidy(midiPreset(mapPreset, mapPresetOwn));
}

bool RysumProcessor::loadMidiPreset(const juce::String &name, bool own)
{
    auto t = midiPreset(name, own);
    if (!t.isValid()) return false;
    // assignments that are in no preset would be gone: they are kept as one
    if (midiMapState().getNumChildren() > 0 && midiPresetChanged())
        writeMidiPreset(juce::String::fromUTF8("Vorige Zuordnung"));
    t.setProperty("preset", name, nullptr);
    t.setProperty("presetOwn", own, nullptr);
    applyMidiMapState(t);
    return true;
}

bool RysumProcessor::writeMidiPreset(const juce::String &name)
{
    const auto n = cleanPatchName(name);
    if (n.isEmpty()) return false;
    auto t = midiMapState();
    t.removeProperty("preset", nullptr);
    t.removeProperty("presetOwn", nullptr);
    const auto f = midiPresetFolder().getChildFile(n + ".xml");
    f.getParentDirectory().createDirectory();
    const auto xml = t.createXml();
    return xml != nullptr && xml->writeTo(f);
}

bool RysumProcessor::saveMidiPreset(const juce::String &name)
{
    if (!writeMidiPreset(name)) return false;
    mapPreset = cleanPatchName(name);
    mapPresetOwn = true;
    ++midiMapVersion;
    return true;
}

bool RysumProcessor::deleteMidiPreset(const juce::String &name)
{
    const auto f = midiPresetFolder().getChildFile(cleanPatchName(name) + ".xml");
    if (cleanPatchName(name).isEmpty() || !f.existsAsFile() || !f.moveToTrash()) return false;
    if (mapPresetOwn && mapPreset == name) mapPreset.clear();
    ++midiMapVersion;
    return true;
}

// ---------------------------------------------------------------------------
// the Launch Control XL 3
// ---------------------------------------------------------------------------
void RysumProcessor::setLaunchOn(bool on)
{
    if (launchOn == on) return;
    launchOn = on;
    ++midiMapVersion; // (kept with the assignments)
    launchTimer();
}

void RysumProcessor::launchTimer()
{
    if (launchOn == (launchLinkPtr != nullptr)) return;
    if (launchOn) launchLinkPtr = std::make_unique<LaunchLink>(*this);
    else launchLinkPtr.reset();
}

void RysumProcessor::deckToRecorder()
{
    // Record: a new recording, again: it ends. Shift+Record plays along to the chosen one. Play: plays it, again: stops;
    // Shift+Play goes to its start. The page Verlauf (13) keeps both for its own clock.
    deckTransport.press = [this](bool record, bool shift, int, bool timeline)
    {
        if (timeline)
            return false;
        juce::String error;
        if (recorder.isRecording())
            recorder.stop();
        else if (record)
            recorder.record(shift, error);
        else if (shift)
            recorder.seek(recorder.current() != nullptr ? recorder.current()->from : 0);
        else if (recorder.busy())
            recorder.stop();
        else
            recorder.play(error);
        if (error.isNotEmpty())
            recorder.say(error, true);
        return true;
    };
    deckTransport.state = [this](int, bool timeline, bool &playing, bool &recording)
    {
        if (timeline)
            return false;
        const auto s = recorder.state();
        playing = s == rysum::Recorder::State::playing || (recorder.isOverdub() && s == rysum::Recorder::State::recording);
        recording = s == rysum::Recorder::State::recording ||
                    (recorder.isRecording() && (juce::Time::getMillisecondCounter() / 250) % 2 == 0); // (waiting, counting in: it blinks)
        return true;
    };
}

void RysumProcessor::launchPageForOldTable(const juce::ValueTree &t)
{
    // the built-in preset had its 13th page empty: a table made of it gets the Verlauf there, unless the user has put
    // something on that page
    if (mapPresetOwn || mapPreset != juce::String::fromUTF8(kFactory[0].name) || launchPageName[(size_t)kTimePage].isNotEmpty())
        return;
    for (auto e : t)
    {
        const int code = (int)e[e.hasType("MAP") ? "cc" : "code"];
        if (code >= launchCode(kTimePage, 0) && code < launchCode(kTimePage + 1, 0))
            return;
    }
    launchTimePages = 1 << kTimePage;
    launchPageName[(size_t)kTimePage] = kTimePageName;
}

int RysumProcessor::paramOfStop(int param, int stop) const
{
    auto *p = getParamAt(param);
    if (p == nullptr) return param;
    const auto id = p->getParameterID();
    const auto last = id.getLastCharacter();
    if (last < '0' || last > '7') return param;
    const auto base = id.dropLastCharacters(1);
    // (of all eight stops: "stop3", not "mod4" or "lfo1")
    if (getParamIndex(base + "0") < 0 || getParamIndex(base + "7") < 0 || getParamIndex(base + "8") >= 0) return param;
    const int i = getParamIndex(base + juce::String(stop));
    return i >= 0 ? i : param;
}

bool RysumProcessor::learnFromLaunch(int code, bool button)
{
    int l = mmLearn.load();
    if (l >= 0 && l < kNumMidiMaps && mmLearn.compare_exchange_strong(l, -1))
    {
        mmCc[(size_t)l] = code;
        mmChan[(size_t)l] = 0;
        ++midiMapVersion;
        return true;
    }
    int b = button ? bmLearn.load() : -1;
    if (b >= 0 && b < kNumButtonMaps && bmLearn.compare_exchange_strong(b, -1))
    {
        bmCode[(size_t)b] = code;
        bmChan[(size_t)b] = 0;
        ++midiMapVersion;
        return true;
    }
    return false;
}

void RysumProcessor::launchButton(int slot, bool down)
{
    // (the editor takes them; without one a press does nothing and is not made up for later)
    if (launchPresses.size() < 256) launchPresses.emplace_back(slot, down);
}

juce::String RysumProcessor::buttonTargetName(const juce::String &target)
{
    auto n = target.fromLastOccurrenceOf("/", false, false).upToFirstOccurrenceOf("~", false, false).trimCharactersAtStart("@");
    if (n == "Los (J)") return rysum::tr("Choreografie");
    n = rysum::tr(n);
    // "E Druckwelle": the key in front is the computer keyboard's
    if (n.length() > 2 && n[1] == ' ') n = n.substring(2);
    n = n.replaceCharacter('-', ' ');
    return n.substring(0, 1).toUpperCase() + n.substring(1);
}
