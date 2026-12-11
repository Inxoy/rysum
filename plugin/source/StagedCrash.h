#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <atomic>

namespace rysum
{
// ===========================================================================
/** "Absturz": a crash that is only played. The output's last moment loops (the buzz of a machine that
    hangs), then it falls silent, then everything comes back (a short fade). In the standalone app the
    window freezes for as long as it lasts (the editor's thread really stops: Windows greys it and writes
    "Keine Rueckmeldung" after a few seconds) - the machinery shown (Brecht). Esc ends it at once, F9 ends it
    and repairs the sound ("Reparatur"); afterwards a scene may follow.

    Audio thread: process() at the very end of the block. start() / abort(): any thread. */
class StagedCrash
{
public:
    enum Phase
    {
        off = 0,
        looping,
        silent,
        back
    };

    void prepare(double sampleRate, int channels)
    {
        sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        ring.setSize(juce::jmax(2, channels), juce::jmax(1024, (int)(0.6 * sr)), false, true, false);
        w = 0;
        phase = off;
    }

    /** loopMs: how much of the end loops; holdS: how long it loops; silenceS: how long it is silent */
    void start(float loopMs, float holdS, float silenceS) noexcept
    {
        reqLoop = loopMs;
        reqHold = holdS;
        reqSilence = silenceS;
        req = true;
    }
    void abort() noexcept { abortReq = true; }
    Phase now() const noexcept { return (Phase)phase.load(); }
    bool running() const noexcept { return phase.load() == looping || phase.load() == silent; }

    /** what it was at a time (ms of Time::getMillisecondCounterHiRes): "Schleife", "Stille", "zurueck" or "" -
        the last crash only (the log of the audience's breaks) */
    juce::String phaseAt(double ms) const
    {
        const double a = t0.load(), b = t1.load(), c = t2.load();
        if (a <= 0.0 || ms < a)
            return {};
        if ((b < a || ms < b) && (c < a || ms < c))
            return "Schleife";
        if (b >= a && ms >= b && (c < b || ms < c))
            return "Stille";
        if (c >= a && ms >= c && ms < c + 1500.0)
            return juce::String::fromUTF8("zur\xc3\xbc" "ck");
        return {};
    }

    void process(juce::AudioBuffer<float> &buf, int n) noexcept
    {
        const int len = ring.getNumSamples(), nc = juce::jmin(buf.getNumChannels(), ring.getNumChannels());
        if (len <= 0)
            return;
        if (req.exchange(false) && phase.load() == off)
        {
            loopLen = juce::jlimit(16, len - 1, (int)(reqLoop.load() * 0.001 * sr));
            loopStart = (w - loopLen + len) % len;
            readPos = 0;
            left = (int64_t)(juce::jmax(0.05f, reqHold.load()) * sr);
            silence = (int64_t)(juce::jmax(0.0f, reqSilence.load()) * sr);
            t0 = juce::Time::getMillisecondCounterHiRes();
            phase = looping;
        }
        if (abortReq.exchange(false) && (phase.load() == looping || phase.load() == silent))
            goBack();
        switch (phase.load())
        {
        case looping:
            for (int i = 0; i < n; ++i)
            {
                const int idx = (loopStart + readPos) % len;
                for (int c = 0; c < nc; ++c)
                    buf.getWritePointer(c)[i] = ring.getSample(c, idx);
                readPos = (readPos + 1) % loopLen;
            }
            for (int c = nc; c < buf.getNumChannels(); ++c)
                buf.clear(c, 0, n);
            if ((left -= n) <= 0)
            {
                t1 = juce::Time::getMillisecondCounterHiRes();
                if (silence > 0)
                {
                    left = silence;
                    phase = silent;
                }
                else
                    goBack();
            }
            return;
        case silent:
            buf.clear(0, n);
            if ((left -= n) <= 0)
                goBack();
            return;
        case back:
        {
            // everything returns (what plays now), faded in over a third of a second
            const int fadeLen = juce::jmax(1, (int)(0.3 * sr));
            for (int i = 0; i < n; ++i)
            {
                const float g = juce::jmin(1.0f, (float)(fade + i) / (float)fadeLen);
                for (int c = 0; c < buf.getNumChannels(); ++c)
                    buf.getWritePointer(c)[i] *= g * g;
            }
            fade += n;
            if (fade >= fadeLen)
                phase = off;
            break;
        }
        default:
            break;
        }
        // (recorded all the time it is not looping: the moment the crash will hang on)
        for (int i = 0; i < n;)
        {
            const int m = juce::jmin(n - i, len - w);
            for (int c = 0; c < nc; ++c)
                ring.copyFrom(c, w, buf, c, i, m);
            w = (w + m) % len;
            i += m;
        }
    }

private:
    void goBack() noexcept
    {
        t2 = juce::Time::getMillisecondCounterHiRes();
        fade = 0;
        phase = back;
    }

    juce::AudioBuffer<float> ring;
    double sr = 48000.0;
    int w = 0, loopStart = 0, loopLen = 1, readPos = 0, fade = 0;
    int64_t left = 0, silence = 0;
    std::atomic<int> phase{off};
    std::atomic<bool> req{false}, abortReq{false};
    std::atomic<float> reqLoop{40.0f}, reqHold{3.0f}, reqSilence{3.0f};
    std::atomic<double> t0{0.0}, t1{0.0}, t2{0.0};
};
} // namespace rysum
