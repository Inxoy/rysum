#include "DeviceDelay.h"

#include <juce_audio_utils/juce_audio_utils.h>
#if JucePlugin_Build_Standalone
#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif

namespace rysum
{
double deviceDelaySeconds()
{
#if JucePlugin_Build_Standalone
    // (in the VST3, which shares this code, there is none)
    if (auto *h = juce::StandalonePluginHolder::getInstance())
        if (auto *d = h->deviceManager.getCurrentAudioDevice(); d != nullptr && d->getCurrentSampleRate() > 0.0)
            return (double)(juce::jmax(0, d->getOutputLatencyInSamples()) + d->getCurrentBufferSizeSamples()) / d->getCurrentSampleRate();
#endif
    return -1.0;
}
} // namespace rysum
