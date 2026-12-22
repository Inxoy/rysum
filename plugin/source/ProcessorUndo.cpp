// Undo and redo of RysumProcessor. A step is what one move of the hand changed: the parameters that were touched (their
// values before and after) and, if it changed too, everything beside them - pipes, routes, plans, scenes, the 3D Saal's
// model, layouts and lanterns, the patch's name. What moves by itself (automation of the host, LFOs, scenes following a
// modulation) makes no step. The page Verlauf and the pipes moved by hand in the 3D Saal have steps of their own.
#include "PluginProcessor.h"

using namespace rysum;

namespace
{
constexpr size_t kMaxSteps = 80;
constexpr juce::uint32 kSettleMs = 350, kHandMs = 700;
} // namespace

juce::ValueTree RysumProcessor::undoExtra()
{
    auto e = makeState(true).getChildWithName("EXTRA").createCopy();
    // (the input's switch is a parameter; the room comes with the whole of the 3D Saal, but where one stands is no edit)
    e.removeProperty("input", nullptr);
    if (auto s3 = e.getChildWithName("SAAL3D"); s3.isValid())
        e.removeChild(s3, nullptr);
    auto wk = walkState();
    for (const char *id : {"x", "y", "yaw", "pitch"})
        wk.removeProperty(id, nullptr);
    e.appendChild(wk, nullptr);
    return e;
}

void RysumProcessor::undoRebase()
{
    undoSteps.clear();
    redoSteps.clear();
    undoTouched.assign(prmList.size(), 0);
    undoValues.resize(prmList.size());
    for (size_t i = 0; i < prmList.size(); ++i)
        undoValues[i] = prmList[i]->getValue();
    undoRest = undoExtra();
    undoWhole = undoDirty = false;
    ++undoVersion;
}

void RysumProcessor::undoTouch(int list, bool gesture)
{
    // (only from the message thread: there the hand, the MIDI knobs and the patches arrive)
    if (undoing || undoTouched.empty() || list < 0 || list >= (int)undoTouched.size() ||
        !juce::MessageManager::existsAndIsCurrentThread())
        return;
    const auto now = juce::Time::getMillisecondCounter();
    if (!gesture && now - undoHandMs > kHandMs)
        return;
    undoTouched[(size_t)list] = 1;
    undoDirty = true;
    undoLastMs = now;
}

void RysumProcessor::undoHand()
{
    undoHandMs = undoLastMs = juce::Time::getMillisecondCounter();
    undoDirty = true;
}

void RysumProcessor::undoTick()
{
    if (concert.ownSetupWhileListening().isValid())
    {
        undoReset = true; // (listening: what changes is the player's)
        return;
    }
    if (undoReset.exchange(false) || undoTouched.empty())
    {
        undoRebase();
        return;
    }
    const auto &desk = juce::Desktop::getInstance();
    const int moves = desk.getMouseButtonClickCounter() + desk.getMouseWheelMoveCounter();
    const bool down = juce::ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown();
    if (moves != undoMoves || down)
        undoHand();
    undoMoves = moves;
    if (undoDirty && !down && undoGestures <= 0 && juce::Time::getMillisecondCounter() - undoLastMs > kSettleMs)
        undoCommit();
}

void RysumProcessor::undoCommit()
{
    if (undoTouched.empty())
        return;
    UndoStep st;
    int named = -1;
    for (size_t i = 0; i < prmList.size(); ++i)
    {
        const float v = prmList[i]->getValue();
        if ((undoWhole || undoTouched[i] != 0) && std::abs(v - undoValues[i]) > 1.0e-6f)
        {
            st.params.push_back({(int)i, undoValues[i], v});
            named = (int)i;
        }
        undoValues[i] = v;
    }
    auto rest = undoExtra();
    if (!rest.isEquivalentTo(undoRest))
    {
        st.before = undoRest;
        st.after = rest;
        const auto patch = rest["patch"].toString();
        if (patch != undoRest["patch"].toString() && patch.isNotEmpty())
            st.what = "Patch " + patch;
        undoRest = rest;
    }
    std::fill(undoTouched.begin(), undoTouched.end(), (char)0);
    undoWhole = undoDirty = false;
    if (st.params.empty() && !st.after.isValid())
        return;
    if (st.what.isEmpty())
        st.what = st.params.size() == 1 ? tr(prmList[(size_t)named]->getName(60))
                  : st.params.empty()   ? tr("Anordnung")
                                        : juce::String((int)st.params.size()) + tr(" Regler");
    undoSteps.push_back(std::move(st));
    if (undoSteps.size() > kMaxSteps)
        undoSteps.erase(undoSteps.begin());
    redoSteps.clear();
    ++undoVersion;
}

void RysumProcessor::undoApply(const UndoStep &st, bool back)
{
    undoing = true;
    if (const auto &rest = back ? st.before : st.after; rest.isValid())
    {
        // everything beside the parameters goes the way a patch's does, with the parameters as they are
        auto state = apvts.copyState();
        state.removeChild(state.getChildWithName("EXTRA"), nullptr);
        auto extra = rest.createCopy();
        const auto wk = extra.getChildWithName("WALK").createCopy();
        extra.removeChild(extra.getChildWithName("WALK"), nullptr);
        state.appendChild(extra, nullptr);
        const bool tuning = loadPresetTuning.exchange(true);
        const bool irGoes = extra["irFile"].toString().isEmpty() && irFile != juce::File();
        const bool soundsGo = extra["customFolder"].toString().isEmpty() && customOverride != juce::File();
        applyState(state, true);
        loadPresetTuning = tuning;
        // (what a patch leaves alone when it does not name it)
        if (extra["scl"].toString().isEmpty() && sclText.isNotEmpty())
            setScala({}, {}, {}, {});
        if (irGoes)
            clearIr();
        if (soundsGo)
        {
            customOverride = juce::File();
            reloadCustomSounds();
        }
        auto now = walkState();
        for (const char *id : {"x", "y", "yaw", "pitch"})
            now.removeProperty(id, nullptr);
        if (!now.isEquivalentTo(wk))
        {
            applyWalkState(wk, false);
            ++walkSerial;
        }
        ++patchVersion;
    }
    for (const auto &p : st.params)
    {
        auto *prm = prmList[(size_t)p.index];
        prm->beginChangeGesture();
        prm->setValueNotifyingHost(back ? p.before : p.after);
        prm->endChangeGesture();
    }
    // (the scenes' control may have moved with the rest: that is no order to blend)
    if (auto *m = apvts.getParameter("sceneMorph"))
        morphApplied = m->convertFrom0to1(m->getValue());
    sceneVersionApplied = sceneVersion;
    liningSaved = false; // (the lining kept aside belongs to a room that may be another now)
    for (size_t i = 0; i < prmList.size(); ++i)
        undoValues[i] = prmList[i]->getValue();
    undoRest = undoExtra();
    std::fill(undoTouched.begin(), undoTouched.end(), (char)0);
    undoWhole = undoDirty = false;
    undoing = false;
    ++changeCounter;
    ++undoVersion;
}

bool RysumProcessor::undoOnce()
{
    if (concert.ownSetupWhileListening().isValid())
        return false;
    undoCommit(); // (what the hand has only just let go of)
    if (undoSteps.empty())
        return false;
    auto st = std::move(undoSteps.back());
    undoSteps.pop_back();
    undoApply(st, true);
    redoSteps.push_back(std::move(st));
    return true;
}

bool RysumProcessor::redoOnce()
{
    if (concert.ownSetupWhileListening().isValid())
        return false;
    undoCommit();
    if (redoSteps.empty())
        return false;
    auto st = std::move(redoSteps.back());
    redoSteps.pop_back();
    undoApply(st, false);
    undoSteps.push_back(std::move(st));
    return true;
}
