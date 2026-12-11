// The plugins on the input, without the app: loads the VST3 files given into the chain's slots, runs a
// plucked tone through them, saves and restores the chain and runs it again.
//   RysumPluginChainTest <a.vst3> [<b.vst3> ...]
#include "PluginChain.h"
#include <cmath>
#include <cstdio>

static double rms(const std::vector<float> &x)
{
    double s = 0.0;
    for (float v : x)
        s += (double)v * v;
    return std::sqrt(s / juce::jmax<size_t>(1, x.size()));
}

static double run(rysum::PluginChain &chain, double sr, int block, double seconds)
{
    const int n = (int)(sr * seconds);
    std::vector<float> l((size_t)n), r((size_t)n);
    for (int i = 0; i < n; ++i)
    {
        // a guitar-like pluck every half second (110 Hz, decaying)
        const double t = std::fmod(i / sr, 0.5);
        l[(size_t)i] = r[(size_t)i] = (float)(0.3 * std::exp(-4.0 * t) * std::sin(2.0 * juce::MathConstants<double>::pi * 110.0 * i / sr));
    }
    const double in = rms(l);
    for (int pos = 0; pos < n; pos += block)
        chain.process(l.data() + pos, r.data() + pos, juce::jmin(block, n - pos));
    bool finite = true;
    for (float v : l)
        finite = finite && std::isfinite(v);
    const double out = 0.5 * (rms(l) + rms(r));
    std::printf("  in %.4f  out %.4f  (%.1f dB)%s\n", in, out, 20.0 * std::log10(juce::jmax(1.0e-9, out / in)),
                finite ? "" : "  NOT FINITE");
    return finite ? out : -1.0;
}

int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 2)
    {
        std::printf("usage: RysumPluginChainTest <a.vst3> [<b.vst3> ...]\n");
        for (auto &f : rysum::PluginChain::findInstalled())
            std::printf("  installed: %s\n", f.toRawUTF8());
        return 1;
    }
    const double sr = 48000.0;
    const int block = 256;
    rysum::PluginChain chain;
    chain.prepare(sr, block);
    int failures = 0;
    for (int i = 1; i < argc && i <= rysum::PluginChain::kSlots; ++i)
    {
        juce::String err;
        if (chain.load(i - 1, juce::String::fromUTF8(argv[i]), err))
            std::printf("slot %d: %s\n", i, chain.nameOf(i - 1).toRawUTF8());
        else
        {
            std::printf("slot %d: FAILED %s\n", i, err.toRawUTF8());
            ++failures;
        }
    }
    std::printf("chain: %s, latency %d samples\n", chain.summary().toRawUTF8(), chain.latencySamples());
    if (run(chain, sr, block, 3.0) < 0.0)
        ++failures;
    // bypassed: the input passes as it is
    chain.setBypassed(0, true);
    std::printf("first slot bypassed:\n");
    run(chain, sr, block, 1.0);
    chain.setBypassed(0, false);

    // saved and restored, then prepared at another rate with an uneven block
    const auto state = chain.getState();
    std::printf("state: %d slots, %d bytes of XML\n", state.getNumChildren(), (int)state.toXmlString().length());
    rysum::PluginChain again;
    again.prepare(44100.0, 512);
    again.setState(state);
    std::printf("restored: %s\n", again.summary().toRawUTF8());
    if (again.summary() != chain.summary())
        ++failures;
    if (run(again, 44100.0, 700, 2.0) < 0.0)
        ++failures;
    std::printf(failures == 0 ? "OK\n" : "FAILURES: %d\n", failures);
    return failures == 0 ? 0 : 2;
}
