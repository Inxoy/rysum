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

juce::ValueTree novation()
{
    Table T;
    static const char *const sound[3][8]{
        {"irWet", "irDirect", "simTail", "simEr", "simSize", "simAbs", "simHigh", "simScatter"},
        {"master", "wind", "tremRate", "tremDepth", "detune", "pitch", "doppler", "freezeSmear"},
        {"degAmount", "spcErode", "spcWeather", "lvBellows", "lvPure", "fxExpoMix", "fxDexMix", "simIce"}};
    static const char *const saal[3][8]{
        {"lookDay", "lookHour", "lookRays", "lookRayWidth", "lookFog", "lookDust", "lookDustStir", "lookShadows"},
        {"lookRelief", "lookTrails", "lookTrailLen", "lookPipeLight", "lookPipeHue", "lookPipeReach", "lookShine", "lookWear"},
        {"choreoPattern", "choreoTime", "choreoAmt", "glitchTime", "lookRipple", "lookFocus", "lookWalls", "beatSway"}};
    for (int page = 0; page < 3; ++page)
    {
        for (int row = 0; row < 3; ++row)
            for (int c = 0; c < 8; ++c)
            {
                const int s = stopAt(c);
                T.map(P::launchCode(page, kLaunchEnc + row * 8 + c),
                      page == 1   ? juce::String(sound[row][c])
                      : page == 2 ? juce::String(saal[row][c])
                      : row == 0  ? P::windParamId(s)
                      : row == 1  ? P::rateParamId(s)
                                  : P::depthParamId(s));
            }
        // the faders and the first row of buttons: the stops, on every page
        for (int c = 0; c < 8; ++c) T.map(P::launchCode(page, kLaunchFaders + c), P::volParamId(stopAt(c)));
        for (int c = 0; c < 8; ++c) T.map(P::launchCode(page, kLaunchButtons + c), P::stopParamId(stopAt(c)), true);
        const int second = kLaunchButtons + 8;
        if (page == 0)
            for (int c = 0; c < 8; ++c) T.map(P::launchCode(0, second + c), kSwitches[c], true);
        else if (page == 1) // each under its encoder: off, or half way up
            for (int c = 0; c < 8; ++c)
                T.map(P::launchCode(1, second + c), sound[2][c], true, 0.0f, c == 4 ? 1.0f : 0.5f);
    }
    const int hands = kLaunchButtons + 8;
    const char *const targets[5]{"@begehen/E Druckwelle", "@begehen/Los (J)", "@begehen/Wirbelwind",
                                 "@begehen/R Zur\xc3\xbc" "ckrufen", "@begehen/Magnet"};
    for (int c = 0; c < 5; ++c) T.button(P::launchCode(2, hands + c), juce::String::fromUTF8(targets[c]));
    T.map(P::launchCode(2, hands + 5), "lookPhoto", true);
    T.map(P::launchCode(2, hands + 6), "fieldOn", true);
    T.button(P::launchCode(2, hands + 7), "@begehen/L Licht aus");
    T.t.setProperty("launch", true, nullptr);
    T.t.setProperty("page0", "Orgel", nullptr);
    T.t.setProperty("page1", "Klang und Raum", nullptr);
    T.t.setProperty("page2", "3D-Saal", nullptr);
    return T.t;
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
         const int base[6]{5, 13, 21, 29, 37, 45};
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
