#pragma once

#include "Common.h"
#include "Spatial.h"
#include <array>
#include <cmath>
#include <vector>

namespace rysum
{
/** "Raumverfall" – degradation of the spatial image (the counterpart of Körnung / Bittiefe / Abtastrate).
    Everything except the direction grid works on the Ambisonics channels, so it needs an Ambisonics
    output (AmbiX, binaural, loudspeakers); in stereo only the grid is heard.
    erode    : the order drops (0 = full order .. 1 = only W, omni), continuously between the orders
    weather  : seconds until the sphere has eroded completely while something sounds (0 = off);
               in silence it grows back four times as fast
    grid     : directions snap to a coarse grid (0 = off .. 1 = four directions)
    bits     : bit depth of the directional channels (16 = off); the higher the order, the coarser
    rateHz   : sample-and-hold rate of the directional channels (48000 = off); the higher the order, the lower
    drops    : spatial dropouts: single channels or whole orders fall silent for 50..400 ms
    alias    : the field is sampled at too few points and encoded again: spatial aliasing (ghost directions) */
struct SpaceDegParams
{
    float erode = 0.0f, weather = 0.0f, grid = 0.0f, bits = 16.0f, rateHz = 48000.0f, drops = 0.0f, alias = 0.0f;

    /* "Raumglitch" (its own window): how the dropouts ('drops', the amount) happen. At the defaults they are
       the Raum-Aussetzer as they always were: at random, 50..400 ms, 5 ms edges, 30 % whole orders, erased.
       glTrigger    : 0 at random (glRate events per channel and second at 100 %, times drops^2),
                      1 on the beat (every glDiv step, glCount targets, each with the chance 'drops'),
                      2 on note attacks (the same, at every attack)
       glLenMin/Max : how long an event lasts (ms)
       glEdge       : its fade in and out (ms; 0 = hard)
       glOrderShare : share of events that take the whole order instead of one channel
       glErase / glRotate / glDegrade : what an event does (weights): the channel falls silent; its order
                      turns about the vertical axis by +-glAngle degrees; it is crushed to glBits and held at glHoldHz
       glSpin       : the selected orders keep turning, glSpin degrees per second times the order (they drift apart)
       glOrders     : which orders may be hit (bit l), glMask which channels (bit ACN); W only if both allow it */
    int glTrigger = 0, glDiv = 3, glCount = 1;
    float glRate = 3.0f, glLenMin = 50.0f, glLenMax = 400.0f, glEdge = 5.0f, glOrderShare = 0.3f;
    float glErase = 1.0f, glRotate = 0.0f, glDegrade = 0.0f, glAngle = 90.0f, glSpin = 0.0f;
    float glBits = 4.0f, glHoldHz = 1000.0f;
    uint32_t glOrders = 0xFEu; // (W not, as always)
    uint64_t glMask = ~(uint64_t) 0;

    bool eligible (int acn, int l) const noexcept { return ((glOrders >> l) & 1u) != 0 && ((glMask >> acn) & 1u) != 0; }
    bool spinning() const noexcept { return std::abs (glSpin) > 1.0e-3f && (glOrders & 0xFEu) != 0; }
    bool active() const noexcept
    {
        return erode > 1.0e-4f || weather > 0.0f || bits < 15.95f || rateHz < 47999.0f || drops > 1.0e-4f || alias > 1.0e-4f
            || spinning();
    }
};

/** what the Raumglitch needs from outside each block: the tempo and where the music is, the note attacks */
struct SpaceGlitchClock
{
    double bpm = 120.0, ppq = 0.0;
    bool playing = false;
    int attacks = 0; // note attacks since the last block
};

/** the length of a step on the beat, in quarter notes (the arpeggiators' list: 1/1 .. 1/64 T) */
inline double spaceGlitchStepBeats (int div) noexcept
{
    static const double beats[13] { 4.0, 2.0, 1.0, 0.5, 0.25, 4.0 / 3.0, 2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0,
                                    0.125, 0.0625, 1.0 / 12.0, 1.0 / 24.0 };
    return beats[juce::jlimit (0, 12, div)];
}

/** "Körnerwolke" per stop: every pipe's sound is scattered as grains over the sphere around the pipe */
struct CloudParams
{
    float mix = 0.0f;          // 0 = off .. 1 = the pipe is dissolved into the cloud (equal power)
    float density = 30.0f;     // grains per second and pipe
    float spread = 60.0f;      // degrees around the pipe (180 = whole sphere)
    float sizeMs = 80.0f;      // grain length
    float scatterMs = 40.0f;   // how far back in the pipe's sound a grain may reach
    float room = 0.0f;         // share of the grains thrown into the room (anywhere in it, at their
                               // own distance) instead of around the pipe
    // per grain, drawn anew for each (as the IEM GranularEncoder): how much the time to the next grain
    // and the grain's length vary (0..1 = +-0..100 %), its pitch and how much that varies (semitones)
    float rateRnd = 0.5f, sizeRnd = 0.3f, pitch = 0.0f, pitchRnd = 0.0f;
    float attack = 0.5f, decay = 0.5f; // the grain's window: rise and fall, shares of its length (0..0.5)
    float shape = 0.0f;  // where in the spread: -1 towards its edge .. 0 evenly .. +1 towards the pipe
    bool flat = false;   // only around the horizon at the pipe's height (2D)
    bool on() const noexcept { return mix > 1.0e-4f; }
};

/** number of grid directions for an amount 0..1 (0 = no grid) */
inline int gridCount (float grid) noexcept
{
    if (grid <= 1.0e-4f) return 0;
    return juce::jlimit (4, 64, juce::roundToInt (64.0f * std::pow (1.0f - juce::jlimit (0.0f, 1.0f, grid), 2.0f) + 4.0f * grid));
}

/** n directions spread evenly over the sphere (Fibonacci), as azimuth / elevation in degrees */
inline void fibonacciDirs (int n, float* az, float* el, float turnDeg = 0.0f) noexcept
{
    const double ga = juce::MathConstants<double>::pi * (3.0 - std::sqrt (5.0));
    for (int i = 0; i < n; ++i)
    {
        const double z = 1.0 - (2.0 * i + 1.0) / n;
        el[i] = (float) juce::radiansToDegrees (std::asin (z));
        az[i] = (float) std::remainder (juce::radiansToDegrees (ga * i) + turnDeg, 360.0);
    }
}

class SpaceEroder
{
public:
    void prepare (double sampleRate) { sr = sampleRate; reset(); }
    void reset() noexcept
    {
        held.fill (0.0f); holdPhase.fill (1.0); dropGain.fill (1.0f); dropRemain.fill (0); weight.fill (1.0f);
        degMix.fill (0.0f); degHeld.fill (0.0f); degPhase.fill (1.0); degRemain.fill (0); startAt.fill (-1);
        rotRemain.fill (0); rotTarget.fill (0.0f); rotNow.fill (0.0f); spinPos.fill (0.0f);
        beatPos = 0.0; wasRunning = lastPlaying = false; clearUi();
        age = 0.0; matrixOrder = -1; matrixK = -1; sinceRebuild = 0; turn = 0.0f; sub = 0;
    }

    /** the erosion heard right now (for the display), 0..1 */
    float erosionNow (const SpaceDegParams& p) const noexcept
    {
        return juce::jlimit (0.0f, 1.0f, p.erode + (p.weather > 0.0f ? (float) (age / p.weather) : 0.0f));
    }

    /** ch: the Ambisonics channels (AmbiX, ACN / SN3D) of 'order'; 'sounding': something plays (weathering) */
    void process (float* const* ch, int order, int n, const SpaceDegParams& p, bool sounding,
                  const SpaceGlitchClock& clk = {}) noexcept
    {
        uiOrder.store (juce::jmax (0, order), std::memory_order_relaxed);
        if (order <= 0 || n <= 0) { clearUi(); return; }
        const int C = juce::jmin (kMaxAmbiChannels, (order + 1) * (order + 1));
        // weathering: the sphere wears away while something sounds, and grows back in silence
        if (p.weather > 0.0f) age = juce::jlimit (0.0, (double) p.weather, age + (sounding ? 1.0 : -4.0) * n / sr);
        else age = 0.0;
        if (! p.active() && allQuiet()) { clearUi(); wasRunning = false; return; }

        // ---- spatial aliasing: decode to K points (too few for the order), encode again
        if (p.alias > 1.0e-4f)
        {
            const int full = (order + 1) * (order + 1);
            const int K = juce::jlimit (4, full, juce::roundToInt ((float) full * (1.0f - 0.85f * p.alias)));
            sinceRebuild += n;
            if (K != matrixK || order != matrixOrder || sinceRebuild >= 1024) { buildMatrix (order, K, sinceRebuild); sinceRebuild = 0; }
            const float wet = juce::jmin (1.0f, 2.0f * p.alias);
            float x[kMaxAmbiChannels];
            for (int i = 0; i < n; ++i)
            {
                for (int c = 0; c < C; ++c) x[c] = ch[c][i];
                for (int r = 0; r < C; ++r)
                {
                    const float* m = M.data() + (size_t) r * kMaxAmbiChannels;
                    float s = 0.0f;
                    for (int c = 0; c < C; ++c) s += m[c] * x[c];
                    ch[r][i] = x[r] + wet * (s - x[r]);
                }
            }
        }
        else matrixK = -1;

        // ---- erosion: the orders fade away from the top, continuously
        const float e = erosionNow (p);
        const float oEff = (float) order * (1.0f - e);
        // ---- bit depth / sample-and-hold per order (higher orders coarser), dropouts per channel
        const bool crush = p.bits < 15.95f, hold = p.rateHz < 47999.0f;
        float q[kMaxOrder + 1] {}, inc[kMaxOrder + 1] {}; // (one per order: AmbiX 6 and 7 too)
        inc[0] = 1.0f;                                     // (W: never held by Raum-Abtastrate)
        for (int l = 1; l <= order; ++l)
        {
            const float f = (float) l / (float) order;
            const float b = 16.0f - (16.0f - p.bits) * f;
            q[l] = crush ? std::pow (2.0f, b - 1.0f) : 0.0f;
            inc[l] = hold ? (float) (juce::jlimit (60.0, sr, 48000.0 * std::pow ((double) p.rateHz / 48000.0, (double) f)) / sr) : 1.0f;
        }
        // the Raumglitch: the events' edges, lengths and what they do
        const double edgeS = (double) p.glEdge / 1000.0; // (5 ms: as always, to the bit)
        const float dropStep = p.glEdge > 0.01f ? (float) (1.0 / (edgeS * sr)) : 2.0f;
        const double dropPerSec = p.glTrigger == 0 ? (double) p.drops * p.drops * (double) p.glRate : 0.0;
        const float gq = std::pow (2.0f, juce::jlimit (1.0f, 16.0f, p.glBits) - 1.0f);
        const float ginc = (float) (juce::jlimit (20.0, sr, (double) p.glHoldHz) / sr);
        // on the beat / on attacks: whom it hits in this block, and at which sample
        startAt.fill (-1);
        if (p.glTrigger != 0 && p.drops > 1.0e-4f)
        {
            int at = -1;
            if (p.glTrigger == 1)
            {
                // the next step boundary at or after the block's start: does it fall in this block?
                const double step = spaceGlitchStepBeats (p.glDiv);
                const double bps = juce::jmax (1.0, clk.bpm) / 60.0;
                if (! wasRunning || (! clk.playing && lastPlaying)) beatPos = 0.0; // (free running: from now)
                const double pos0 = clk.playing ? clk.ppq : beatPos;
                const double pos1 = pos0 + bps * n / sr;
                const double b = std::ceil (pos0 / step - 1.0e-9) * step;
                if (b < pos1) at = juce::jlimit (0, n - 1, (int) ((b - pos0) / bps * sr));
                beatPos = pos1;
            }
            else if (clk.attacks > 0) at = 0;
            wasRunning = true;
            if (at >= 0) pickTargets (p, order, C, at, p.glTrigger == 2 ? juce::jmin (clk.attacks, 8) : 1);
        }
        else wasRunning = false;
        lastPlaying = clk.playing;

        for (int c = 0; c < C; ++c)
        {
            const int l = degreeOf (c);
            const bool ok = p.eligible (c, l);
            if (c == 0 && dropRemain[0] <= 0 && degRemain[0] <= 0 && dropGain[0] >= 1.0f && degMix[0] <= 0.0f && (! ok || p.drops <= 1.0e-4f))
                continue; // (W untouched, as always)
            const float target = c == 0 ? 1.0f : juce::jlimit (0.0f, 1.0f, oEff - (float) (l - 1));
            const float w0 = weight[(size_t) c], dw = (target - w0) / (float) n;
            float* x = ch[c];
            float& hd = held[(size_t) c];
            double& ph = holdPhase[(size_t) c];
            float& dg = dropGain[(size_t) c];
            int& dr = dropRemain[(size_t) c];
            float& dm = degMix[(size_t) c];
            int& gr = degRemain[(size_t) c];
            float& gh = degHeld[(size_t) c];
            double& gp = degPhase[(size_t) c];
            const int st = startAt[(size_t) c];
            for (int i = 0; i < n; ++i)
            {
                float y = x[i];
                if (hold) { ph += inc[l]; if (ph >= 1.0) { ph -= 1.0; hd = y; } y = hd; }
                if (q[l] > 0.0f) { const float t = y * q[l]; y = (float) (int) (t + (t >= 0.0f ? 0.5f : -0.5f)) / q[l]; }
                if (ok && ((sub + i) & 63) == 0 && dr <= 0 && gr <= 0 && dropPerSec > 0.0 && rng.uni() < (float) (dropPerSec * 64.0 / sr))
                    beginEvent (p, c, l, C);
                if (i == st) beginEvent (p, c, l, C);
                if (dr > 0) --dr;
                dg += juce::jlimit (-dropStep, dropStep, (dr > 0 ? 0.0f : 1.0f) - dg);
                // degrade: crushed and held, faded in and out like the dropouts
                if (gr > 0) --gr;
                dm += juce::jlimit (-dropStep, dropStep, (gr > 0 ? 1.0f : 0.0f) - dm);
                if (dm > 0.0f)
                {
                    gp += ginc; if (gp >= 1.0) { gp -= 1.0; gh = y; }
                    const float t = gh * gq;
                    const float z = (float) (int) (t + (t >= 0.0f ? 0.5f : -0.5f)) / gq;
                    y += dm * (z - y);
                }
                x[i] = y * (w0 + dw * (float) (i + 1)) * dg;
            }
            weight[(size_t) c] = target;
        }

        // rotate: each order turns about the vertical axis by its event's angle and its spin (cos / sin pairs)
        for (int l = 1; l <= order; ++l)
        {
            const float want = rotRemain[(size_t) l] > 0 ? rotTarget[(size_t) l] : 0.0f;
            const float maxStep = p.glEdge > 0.01f ? (float) (juce::jmax (1.0f, std::abs (p.glAngle)) * n / (edgeS * sr)) : 1.0e9f;
            const float a0 = rotNow[(size_t) l] + spinPos[(size_t) l];
            rotNow[(size_t) l] += juce::jlimit (-maxStep, maxStep, want - rotNow[(size_t) l]);
            rotRemain[(size_t) l] = juce::jmax (0, rotRemain[(size_t) l] - n);
            if (p.spinning() && ((p.glOrders >> l) & 1u) != 0)
                spinPos[(size_t) l] = (float) std::fmod ((double) spinPos[(size_t) l] + (double) p.glSpin * l * n / sr, 360.0);
            else if (std::abs (spinPos[(size_t) l]) > 1.0e-3f) // back home by the shorter way, within the edge
            {
                const float s = (float) std::remainder ((double) spinPos[(size_t) l], 360.0);
                spinPos[(size_t) l] = s - juce::jlimit (-maxStep, maxStep, s);
            }
            else spinPos[(size_t) l] = 0.0f;
            const float a1 = rotNow[(size_t) l] + spinPos[(size_t) l];
            uiAngle[(size_t) l].store (a1, std::memory_order_relaxed);
            if (std::abs (std::remainder (a0, 360.0f)) < 1.0e-3f && std::abs (std::remainder (a1, 360.0f)) < 1.0e-3f) continue;
            // (hard edges: the new angle at once; else swept over the block)
            const float d = p.glEdge > 0.01f ? std::remainder (a1 - a0, 360.0f) : 0.0f;
            const float aStart = p.glEdge > 0.01f ? a0 : a1;
            for (int s0 = 0; s0 < n; s0 += 16)
            {
                const int s1 = juce::jmin (n, s0 + 16);
                const float a = juce::degreesToRadians (aStart + d * (float) (s0 + s1) * 0.5f / (float) n);
                for (int m = 1; m <= l; ++m)
                {
                    const int cc = l * l + l + m, cs = l * l + l - m;
                    if (cc >= C) continue;
                    const float cm = std::cos ((float) m * a), sm = std::sin ((float) m * a);
                    float* xc = ch[cc];
                    float* xs = ch[cs];
                    for (int i = s0; i < s1; ++i)
                    {
                        const float vc = xc[i], vs = xs[i];
                        xc[i] = vc * cm - vs * sm;
                        xs[i] = vs * cm + vc * sm;
                    }
                }
            }
        }
        // what the window shows: per channel what is happening to it now
        for (int c = 0; c < kMaxAmbiChannels; ++c)
        {
            const int l = degreeOf (c);
            uint8_t s = 0;
            if (c < C)
            {
                if (dropGain[(size_t) c] < 0.99f) s |= 1;
                if (degMix[(size_t) c] > 0.01f) s |= 2;
                if (l > 0 && std::abs (std::remainder (rotNow[(size_t) l] + spinPos[(size_t) l], 360.0f)) > 0.5f) s |= 4;
            }
            uiState[(size_t) c].store (s, std::memory_order_relaxed);
        }
        sub += n;
    }

    /** for the window: per channel (ACN) what happens to it now (bit 0 erased, 1 degraded, 2 turned), and each
        order's angle (degrees) */
    std::array<std::atomic<uint8_t>, kMaxAmbiChannels> uiState {};
    std::array<std::atomic<float>, kMaxOrder + 1> uiAngle {};
    std::atomic<int> uiOrder { 0 }; // the Ambisonics order it last worked on (0 = stereo)

private:
    static int degreeOf (int acn) noexcept { return (int) std::floor (std::sqrt ((double) acn) + 1.0e-9); }
    bool allQuiet() const noexcept
    {
        for (int c = 0; c < kMaxAmbiChannels; ++c)
            if (weight[(size_t) c] < 1.0f || dropGain[(size_t) c] < 1.0f || degMix[(size_t) c] > 0.0f || dropRemain[(size_t) c] > 0
                || degRemain[(size_t) c] > 0) return false;
        for (int l = 0; l <= kMaxOrder; ++l)
            if (rotRemain[(size_t) l] > 0 || rotNow[(size_t) l] != 0.0f || spinPos[(size_t) l] != 0.0f) return false;
        return true;
    }
    void clearUi() noexcept
    {
        for (auto& s : uiState) s.store (0, std::memory_order_relaxed);
        for (auto& a : uiAngle) a.store (0.0f, std::memory_order_relaxed);
    }

    /** an event starts on channel c (of order l): how long, whether the whole order, what it does. The random
        draws come in the order the Raum-Aussetzer always drew them (when, how long, whole order), then the action */
    void beginEvent (const SpaceDegParams& p, int c, int l, int C) noexcept
    {
        // (as 0.05 + 0.35 u at the defaults, to the bit)
        const double lo = (double) juce::jmin (p.glLenMin, p.glLenMax) / 1000.0;
        const double span = (double) std::abs (p.glLenMax - p.glLenMin) / 1000.0;
        const int len = juce::jmax (1, (int) ((lo + span * rng.uni()) * sr));
        const bool whole = rng.uni() < p.glOrderShare;
        const float we = juce::jmax (0.0f, p.glErase), wr = juce::jmax (0.0f, p.glRotate), wd = juce::jmax (0.0f, p.glDegrade);
        const float sum = we + wr + wd;
        int action = 0; // 0 erase, 1 rotate, 2 degrade
        if (sum <= 0.0f) action = 0;
        else if (wr <= 0.0f && wd <= 0.0f) action = 0;
        else if (we <= 0.0f && wd <= 0.0f) action = 1;
        else if (we <= 0.0f && wr <= 0.0f) action = 2;
        else
        {
            const float r = rng.uni() * sum;
            action = r < we ? 0 : (r < we + wr ? 1 : 2);
        }
        if (action == 1 || l == 0)
        {
            if (l == 0) action = action == 1 ? 0 : action; // (W cannot turn: it is erased instead)
            else
            {
                rotRemain[(size_t) l] = juce::jmax (rotRemain[(size_t) l], len);
                rotTarget[(size_t) l] = (rng.uni() < 0.5f ? -1.0f : 1.0f) * p.glAngle;
                return;
            }
        }
        auto hit = [&] (int c2) { if (action == 0) dropRemain[(size_t) c2] = juce::jmax (dropRemain[(size_t) c2], len);
                                  else degRemain[(size_t) c2] = juce::jmax (degRemain[(size_t) c2], len); };
        if (whole)
        {
            for (int c2 = l * l; c2 < (l + 1) * (l + 1) && c2 < C; ++c2)
                if (p.eligible (c2, l)) hit (c2);
        }
        else hit (c);
    }

    /** on the beat / on attacks: 'times' x glCount targets among the allowed channels, each with the chance 'drops' */
    void pickTargets (const SpaceDegParams& p, int order, int C, int at, int times) noexcept
    {
        int ok[kMaxAmbiChannels], k = 0;
        for (int c = 0; c < C; ++c)
            if (p.eligible (c, degreeOf (c))) ok[k++] = c;
        if (k == 0) return;
        juce::ignoreUnused (order);
        for (int t = 0; t < times * juce::jlimit (1, 16, p.glCount); ++t)
            if (rng.uni() < p.drops)
                startAt[(size_t) ok[juce::jmin (k - 1, (int) (rng.uni() * (float) k))]] = at;
    }
    void buildMatrix (int order, int K, int elapsed) noexcept
    {
        // M = sum_k y_k (w o y_k)^T / K, w = 2l+1 (SN3D): with enough points M = identity, with too few: aliasing.
        // The sampling grid turns slowly, so the ghost directions wander.
        turn = std::fmod (turn + (float) (elapsed / sr) * 7.0f, 360.0f);
        float az[kMaxAmbiChannels], el[kMaxAmbiChannels];
        fibonacciDirs (K, az, el, turn);
        M.fill (0.0f);
        const int C = (order + 1) * (order + 1);
        float y[kMaxAmbiChannels];
        for (int k = 0; k < K; ++k)
        {
            std::fill (y, y + kMaxAmbiChannels, 0.0f);
            encodeAmbiX (az[k], el[k], order, y);
            for (int r = 0; r < C; ++r)
                for (int c = 0; c < C; ++c)
                    M[(size_t) r * kMaxAmbiChannels + (size_t) c] += y[r] * y[c] * (float) (2 * degreeOf (c) + 1) / (float) K;
        }
        matrixOrder = order; matrixK = K;
    }

    double sr = 48000.0;
    std::array<float, kMaxAmbiChannels> held {}, dropGain {}, weight {};
    std::array<double, kMaxAmbiChannels> holdPhase {};
    std::array<int, kMaxAmbiChannels> dropRemain {};
    // the Raumglitch: degrading per channel, turning per order, the targets of this block, the free beat
    std::array<float, kMaxAmbiChannels> degMix {}, degHeld {};
    std::array<double, kMaxAmbiChannels> degPhase {};
    std::array<int, kMaxAmbiChannels> degRemain {}, startAt {};
    std::array<int, kMaxOrder + 1> rotRemain {};
    std::array<float, kMaxOrder + 1> rotTarget {}, rotNow {}, spinPos {};
    double beatPos = 0.0;
    bool wasRunning = false, lastPlaying = false;
    std::array<float, kMaxAmbiChannels * kMaxAmbiChannels> M {};
    int matrixOrder = -1, matrixK = -1, sinceRebuild = 0;
    uint32_t sub = 0;
    float turn = 0.0f;
    double age = 0.0;
    XorShift rng { 0x5bace };
};
} // namespace rysum
