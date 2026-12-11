#include "PluginChain.h"

namespace rysum
{
// the plugin's own window; closing it only hides it (it goes with its plugin)
class PluginChain::EditorWindow : public juce::DocumentWindow
{
public:
    EditorWindow(juce::AudioProcessor &p, const juce::String &title)
        : DocumentWindow(title, juce::Colours::darkgrey, DocumentWindow::closeButton | DocumentWindow::minimiseButton)
    {
        setUsingNativeTitleBar(true);
        juce::AudioProcessorEditor *ed = p.hasEditor() ? p.createEditorIfNeeded() : nullptr;
        const bool generic = ed == nullptr;
        if (generic)
            ed = new juce::GenericAudioProcessorEditor(p);
        setContentOwned(ed, true);
        if (generic)
            setSize(juce::jmax(420, getWidth()), juce::jlimit(200, 700, getHeight()));
        setResizable(generic || ed->isResizable(), false);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }

    void closeButtonPressed() override { setVisible(false); }
};

PluginChain::PluginChain()
{
#if JUCE_PLUGINHOST_VST3
    format = std::make_unique<juce::VST3PluginFormat>();
#endif
    work.setSize(kMaxChannels, block);
}

PluginChain::~PluginChain()
{
    for (auto &e : editors)
        e.reset();
    for (auto &s : slots)
        if (s.inst != nullptr)
            s.inst->releaseResources();
}

bool PluginChain::available() noexcept
{
#if JUCE_PLUGINHOST_VST3
    return true;
#else
    return false;
#endif
}

void PluginChain::prepare(double sampleRate, int maxBlock)
{
    const juce::SpinLock::ScopedLockType lock(swapLock);
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    block = juce::jmax(32, maxBlock);
    work.setSize(kMaxChannels, block, false, false, true);
    for (auto &s : slots)
        if (s.inst != nullptr)
        {
            s.inst->releaseResources();
            s.inst->setRateAndBufferSizeDetails(sr, block);
            s.inst->prepareToPlay(sr, block);
        }
}

void PluginChain::process(float *l, float *r, int n) noexcept
{
    if (!anyLoaded.load(std::memory_order_acquire) || n <= 0)
        return;
    const juce::SpinLock::ScopedTryLockType lock(swapLock);
    if (!lock.isLocked())
        return; // (a plugin is being swapped: this block passes as it is)
    for (auto &s : slots)
    {
        if (s.inst == nullptr || s.bypass.load(std::memory_order_relaxed))
            continue;
        for (int pos = 0; pos < n; pos += block)
        {
            const int m = juce::jmin(block, n - pos);
            juce::AudioBuffer<float> b(work.getArrayOfWritePointers(), s.channels, m);
            b.clear();
            float *a = b.getWritePointer(0);
            if (s.mainIn == 1)
            {
                // a mono input: both sides together
                for (int i = 0; i < m; ++i)
                    a[i] = 0.5f * (l[pos + i] + r[pos + i]);
            }
            else if (s.mainIn >= 2)
            {
                juce::FloatVectorOperations::copy(a, l + pos, m);
                juce::FloatVectorOperations::copy(b.getWritePointer(1), r + pos, m);
            }
            midi.clear();
            s.inst->processBlock(b, midi);
            if (s.mainOut == 1)
            {
                juce::FloatVectorOperations::copy(l + pos, a, m);
                juce::FloatVectorOperations::copy(r + pos, a, m);
            }
            else if (s.mainOut >= 2)
            {
                juce::FloatVectorOperations::copy(l + pos, a, m);
                juce::FloatVectorOperations::copy(r + pos, b.getReadPointer(1), m);
            }
        }
    }
}

bool PluginChain::load(int slot, const juce::String &file, juce::String &error, const juce::MemoryBlock *state)
{
    if (slot < 0 || slot >= kSlots)
        return false;
    if (format == nullptr)
    {
        error = "VST3 hosting is not built in";
        return false;
    }
    juce::OwnedArray<juce::PluginDescription> types;
    format->findAllTypesForFile(types, file);
    if (types.isEmpty())
    {
        error = "no VST3 plugin in " + file;
        return false;
    }
    // an effect rather than an instrument, if the file has both
    const juce::PluginDescription *desc = types[0];
    for (auto *t : types)
        if (!t->isInstrument)
        {
            desc = t;
            break;
        }
    auto inst = format->createInstanceFromDescription(*desc, sr, block, error);
    if (inst == nullptr)
    {
        if (error.isEmpty())
            error = "the plugin did not start";
        return false;
    }
    // stereo in and out if it can; else mono in (both sides together), else mono throughout
    const auto base = inst->getBusesLayout();
    auto trySet = [&](const juce::AudioChannelSet &in, const juce::AudioChannelSet &out)
    {
        auto l = base;
        if (!l.inputBuses.isEmpty())
            l.inputBuses.getReference(0) = in;
        if (!l.outputBuses.isEmpty())
            l.outputBuses.getReference(0) = out;
        return inst->setBusesLayout(l);
    };
    const auto st = juce::AudioChannelSet::stereo(), mo = juce::AudioChannelSet::mono();
    if (!trySet(st, st) && !trySet(mo, st))
        trySet(mo, mo);
    const int channels = juce::jmax(2, inst->getTotalNumInputChannels(), inst->getTotalNumOutputChannels());
    if (channels > kMaxChannels)
    {
        error = "the plugin wants too many channels (" + juce::String(channels) + ")";
        return false;
    }
    if (state != nullptr && state->getSize() > 0)
        inst->setStateInformation(state->getData(), (int)state->getSize());
    inst->setRateAndBufferSizeDetails(sr, block);
    inst->prepareToPlay(sr, block);

    closeEditor(slot);
    auto &s = slots[(size_t)slot];
    s.name = desc->name;
    s.file = file;
    s.missing = false;
    s.missingState.reset();
    s.bypass = false;
    swapIn(slot, std::move(inst));
    return true;
}

void PluginChain::swapIn(int slot, std::unique_ptr<juce::AudioPluginInstance> inst)
{
    auto &s = slots[(size_t)slot];
    {
        const juce::SpinLock::ScopedLockType lock(swapLock);
        std::swap(s.inst, inst);
        s.mainIn = s.inst != nullptr ? s.inst->getMainBusNumInputChannels() : 0;
        s.mainOut = s.inst != nullptr ? s.inst->getMainBusNumOutputChannels() : 0;
        s.channels = s.inst != nullptr ? juce::jmax(2, s.inst->getTotalNumInputChannels(),
                                                     s.inst->getTotalNumOutputChannels())
                                       : 0;
        bool any = false;
        for (auto &o : slots)
            any = any || o.inst != nullptr;
        anyLoaded.store(any, std::memory_order_release);
    }
    // (the old plugin goes outside the lock)
    if (inst != nullptr)
        inst->releaseResources();
    inst.reset();
    sendChangeMessage();
}

void PluginChain::unload(int slot)
{
    if (slot < 0 || slot >= kSlots)
        return;
    closeEditor(slot);
    auto &s = slots[(size_t)slot];
    s.file.clear();
    s.name.clear();
    s.missing = false;
    s.missingState.reset();
    s.bypass = false;
    swapIn(slot, nullptr);
}

void PluginChain::closeEditor(int slot) { editors[(size_t)slot].reset(); }

void PluginChain::setBypassed(int slot, bool bypassed)
{
    if (slot >= 0 && slot < kSlots)
    {
        slots[(size_t)slot].bypass = bypassed;
        sendChangeMessage();
    }
}

bool PluginChain::isBypassed(int slot) const { return slots[(size_t)slot].bypass.load(); }
bool PluginChain::isLoaded(int slot) const { return slots[(size_t)slot].inst != nullptr; }
bool PluginChain::isMissing(int slot) const { return slots[(size_t)slot].missing; }
juce::String PluginChain::nameOf(int slot) const { return slots[(size_t)slot].name; }

bool PluginChain::empty() const
{
    for (auto &s : slots)
        if (s.inst != nullptr || s.missing)
            return false;
    return true;
}

juce::String PluginChain::summary() const
{
    juce::StringArray names;
    for (auto &s : slots)
        if (s.inst != nullptr && !s.bypass.load())
            names.add(s.name);
    return names.joinIntoString(juce::String::fromUTF8(" \xe2\x86\x92 "));
}

int PluginChain::latencySamples() const
{
    int total = 0;
    for (auto &s : slots)
        if (s.inst != nullptr && !s.bypass.load())
            total += juce::jmax(0, s.inst->getLatencySamples());
    return total;
}

void PluginChain::showEditor(int slot)
{
    if (slot < 0 || slot >= kSlots || slots[(size_t)slot].inst == nullptr)
        return;
    auto &e = editors[(size_t)slot];
    if (e == nullptr)
        e = std::make_unique<EditorWindow>(*slots[(size_t)slot].inst, slots[(size_t)slot].name);
    e->setVisible(true);
    e->toFront(true);
}

juce::ValueTree PluginChain::getState() const
{
    juce::ValueTree t("PLUGINS");
    for (int i = 0; i < kSlots; ++i)
    {
        const auto &s = slots[(size_t)i];
        if (s.inst == nullptr && !s.missing)
            continue;
        juce::ValueTree c("SLOT");
        c.setProperty("index", i, nullptr);
        c.setProperty("file", s.file, nullptr);
        c.setProperty("name", s.name, nullptr);
        c.setProperty("bypass", s.bypass.load(), nullptr);
        juce::MemoryBlock mb;
        if (s.inst != nullptr)
            s.inst->getStateInformation(mb);
        else
            mb = s.missingState;
        c.setProperty("state", mb.toBase64Encoding(), nullptr);
        t.appendChild(c, nullptr);
    }
    return t;
}

void PluginChain::setState(const juce::ValueTree &t)
{
    for (int i = 0; i < kSlots; ++i)
        unload(i);
    for (const auto &c : t)
    {
        if (!c.hasType("SLOT"))
            continue;
        const int i = (int)c.getProperty("index", -1);
        if (i < 0 || i >= kSlots)
            continue;
        juce::MemoryBlock mb;
        mb.fromBase64Encoding(c.getProperty("state").toString());
        juce::String err;
        const auto file = c.getProperty("file").toString();
        auto &s = slots[(size_t)i];
        if (!load(i, file, err, &mb))
        {
            // not here (another computer, uninstalled): kept as it was, shown as missing
            s.file = file;
            s.name = c.getProperty("name").toString();
            s.missing = true;
            s.missingState = mb;
        }
        s.bypass = (bool)c.getProperty("bypass", false);
    }
    sendChangeMessage();
}

juce::StringArray PluginChain::findInstalled()
{
#if JUCE_PLUGINHOST_VST3
    juce::VST3PluginFormat fmt;
    auto found = fmt.searchPathsForPlugins(fmt.getDefaultLocationsToSearch(), true, false);
    found.sort(true);
    return found;
#else
    return {};
#endif
}
} // namespace rysum
