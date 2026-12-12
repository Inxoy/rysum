#pragma once
// A jet-drive waveguide for flue pipes (the physical modelling, phase 4): the Gedackt (stopped) and the
// Praestant and Oktaves (open) built rather than recorded. The equations are those of scripts/fit_pipe_waveguide.py, which fits them per
// pipe to the recording's steady partials; the plug-in plays them for every voice whose stop has
// Quelle = Modell. All voices of a block are rendered together: one write position for all, each
// voice's state in arrays, the voices the inner loop - the arithmetic runs across the voices.
#include <juce_core/juce_core.h>
#include <algorithm>

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace rysum
{
/** a pipe's fitted waveguide (rysum_model.json "waveguide"; all at 48 kHz) */
struct WaveguideParams
{
    bool valid = false;
    float lpA = 0.3f;      // one-pole loss filter in the bore
    float jetRatio = 0.05f; // the jet's delay as a share of the period
    float drive = 2.0f;    // the jet's gain into its saturation
    float bias = 0.3f;     // the jet's offset (even partials)
    float loss = 0.95f;    // the round trip's loss
    float noise = 0.005f;  // turbulence in the jet
    float mouth = 0.3f;    // the jet's flow radiated directly
    float delayCorr = 1.5f; // samples (at 48 kHz) the filters add to the loop
    float gain = 0.01f;    // the steady tone as loud as the recording's
    float cents = 0.0f;    // the fitted pitch's remaining error
    bool open = false;     // an open pipe: the wave returns upright (all partials), else inverted (stopped)
};

class WaveguideBank
{
public:
    static constexpr int kSlots = 192, kRing = 8192, kMask = kRing - 1, kMaxBlock = 4096;

    void prepare(double sampleRate) noexcept
    {
        sr = sampleRate;
        r48 = 48000.0 / sr;
        // (the rings and the outputs live on the heap, made here - never on the audio thread)
        bore.assign((size_t)kSlots * kRing, 0.0f);
        jet.assign((size_t)kSlots * kRing, 0.0f);
        out.assign((size_t)kSlots * kMaxBlock, 0.0f);
        dcR = (float)(1.0 - 0.005 * r48);
        hR = (float)(1.0 - juce::MathConstants<double>::twoPi * 20.0 / sr);
        w = 0;
        for (auto &o : owner)
            o = -1;
        count = 0;
    }
    /** a slot for voice 'voice' (or -1 when all are taken); its rings and state cleared */
    int start(int voice, const WaveguideParams &p, double attackSeconds, uint32_t seed) noexcept
    {
        if (bore.empty())
            return -1;
        int s = -1;
        for (int i = 0; i < kSlots; ++i)
            if (owner[(size_t)i] < 0)
            {
                s = i;
                break;
            }
        if (s < 0)
            return -1;
        owner[(size_t)s] = voice;
        std::fill_n(ring(bore, s), kRing, 0.0f);
        std::fill_n(ring(jet, s), kRing, 0.0f);
        lp[(size_t)s] = dcx[(size_t)s] = dcy[(size_t)s] = env[(size_t)s] = hx[(size_t)s] = hy[(size_t)s] = 0.0f;
        isOpen[(size_t)s] = p.open ? 1 : 0;
        lpA[(size_t)s] = (float)std::pow((double)p.lpA, r48); // (the same corner at any rate)
        drive[(size_t)s] = p.drive;
        bias[(size_t)s] = p.bias;
        t0[(size_t)s] = soft(p.bias);
        loss[(size_t)s] = p.loss;
        noise[(size_t)s] = p.noise;
        mouth[(size_t)s] = p.mouth;
        gain[(size_t)s] = p.gain;
        kAtt[(size_t)s] = (float)(1.0 - std::exp(-1.0 / (juce::jmax(1.0e-4, attackSeconds) * sr)));
        rng[(size_t)s] = seed != 0 ? seed : 1u;
        par[(size_t)s] = p;
        D[(size_t)s] = J[(size_t)s] = 0.0f;
        return s;
    }
    void stop(int s) noexcept
    {
        if (s >= 0 && s < kSlots)
            owner[(size_t)s] = -1;
    }
    int ownerOf(int s) const noexcept
    {
        return owner[(size_t)s];
    }
    /** the block's pitch (Hz), wind (0..1: the jet's drive) and whether the pallet is open */
    void set(int s, double hz, float wind, bool open) noexcept
    {
        const auto &p = par[(size_t)s];
        hz = juce::jlimit(8.0, 0.2 * sr, hz * std::exp2(-(double)p.cents / 1200.0));
        D[(size_t)s] = (float)juce::jlimit(2.0, (double)kRing / 2 - 4, sr / ((p.open ? 1.0 : 2.0) * hz) - p.delayCorr / r48);
        J[(size_t)s] = (float)juce::jlimit(0.5, (double)kRing / 2 - 4, p.jetRatio * sr / hz);
        target[(size_t)s] = open ? 1.0f : 0.0f;
        driveNow[(size_t)s] = drive[(size_t)s] * juce::jlimit(0.0f, 1.0f, wind);
        kEnv[(size_t)s] = open ? kAtt[(size_t)s] : kRel;
    }
    /** all slots in use, n samples, into out(s) */
    void render(int n) noexcept
    {
        n = juce::jmin(n, kMaxBlock);
        kRel = (float)(1.0 - std::exp(-1.0 / (0.02 * sr)));
        int act[kSlots];
        int na = 0;
        for (int s = 0; s < kSlots; ++s)
            if (owner[(size_t)s] >= 0)
                act[na++] = s;
        if (na == 0 || bore.empty())
        {
            w = (w + n) & kMask;
            return;
        }
        for (int i = 0; i < n; ++i)
        {
            const int wi = (w + i) & kMask;
            for (int k = 0; k < na; ++k)
            {
                const int s = act[k];
                uint32_t x = rng[(size_t)s];
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                rng[(size_t)s] = x;
                const float nz = (float)((double)x / 4294967296.0) * 2.0f - 1.0f;
                float e = env[(size_t)s];
                e += (target[(size_t)s] - e) * kEnv[(size_t)s];
                env[(size_t)s] = e;
                // the wave back at the mouth: low-passed (loss), reflected inverted
                float *bs = ring(bore, s), *js = ring(jet, s);
                const float b = read(bs, wi, D[(size_t)s]);
                float l = lp[(size_t)s];
                l = (1.0f - lpA[(size_t)s]) * b + lpA[(size_t)s] * l;
                lp[(size_t)s] = l;
                float r;
                if (isOpen[(size_t)s] != 0)
                {
                    // an open pipe returns the wave upright: no resonance at 0 Hz, so a DC blocker in the loop
                    const float h = l - hx[(size_t)s] + hR * hy[(size_t)s];
                    hx[(size_t)s] = l;
                    hy[(size_t)s] = h;
                    r = loss[(size_t)s] * h;
                }
                else
                    r = -loss[(size_t)s] * l;
                // the jet, driven by it a little later, saturating
                js[wi] = r;
                const float u = read(js, wi, J[(size_t)s]);
                const float exc = e * (soft(driveNow[(size_t)s] * u + bias[(size_t)s]) - t0[(size_t)s]) +
                                  e * noise[(size_t)s] * nz;
                bs[wi] = r + exc;
                const float o = r + mouth[(size_t)s] * exc;
                const float y = o - dcx[(size_t)s] + dcR * dcy[(size_t)s];
                dcx[(size_t)s] = o;
                dcy[(size_t)s] = y;
                out[(size_t)s * kMaxBlock + (size_t)i] = gain[(size_t)s] * y;
            }
        }
        w = (w + n) & kMask;
    }
    const float *output(int s) const noexcept
    {
        return out.data() + (size_t)s * kMaxBlock;
    }
    /** tanh as a rational approximation (the same in the fitting script) */
    static inline float soft(float x) noexcept
    {
        if (x > 3.0f)
            return 1.0f;
        if (x < -3.0f)
            return -1.0f;
        const float x2 = x * x;
        return x * (27.0f + x2) / (27.0f + 9.0f * x2);
    }

private:
    static float *ring(std::vector<float> &v, int s) noexcept
    {
        return v.data() + (size_t)s * kRing;
    }
    static inline float read(const float *ring, int wi, float d) noexcept
    {
        float rp = (float)wi - d;
        if (rp < 0.0f)
            rp += (float)kRing;
        const int i0 = (int)rp;
        const float fr = rp - (float)i0;
        return ring[i0 & kMask] * (1.0f - fr) + ring[(i0 + 1) & kMask] * fr;
    }

    double sr = 48000.0, r48 = 1.0;
    float dcR = 0.995f, hR = 0.997f, kRel = 0.001f;
    int w = 0, count = 0;
    std::array<int, kSlots> owner{};
    std::vector<float> bore, jet, out; // kSlots rings of kRing, kSlots blocks of kMaxBlock
    std::array<float, kSlots> lp{}, dcx{}, dcy{}, env{}, lpA{}, drive{}, driveNow{}, bias{}, t0{}, loss{}, noise{},
        mouth{}, gain{}, kAtt{}, kEnv{}, target{}, D{}, J{}, hx{}, hy{};
    std::array<uint8_t, kSlots> isOpen{};
    std::array<uint32_t, kSlots> rng{};
    std::array<WaveguideParams, kSlots> par{};
};
} // namespace rysum
