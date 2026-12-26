#include "OrganEngine.h"
#include "Automation.h"
#include "Kernels.h"
#include "SamplePitch.h"
#if JUCE_INTEL
#include <emmintrin.h> // (_mm_prefetch, the reflections' filters)
#endif

namespace rysum
{
static constexpr float kSpeedOfSound = 343.0f;
static constexpr float kChaosLevel =
    0.009f; // wind model 2: level of the whistles / hiss against the pipe samples
static constexpr float kFdnLevel =
    6.03f; // late reverb FDN: level against the convolution tail (same room, same energy)

// ---------------------------------------------------------------------------
// mixing: one signal into many channels with per-channel gains (the inner loop of every pipe). Four
// channels per pass, so the signal is read once for four outputs (Kernels.h: AVX2 / FMA where the
// CPU has it).
// ---------------------------------------------------------------------------
#if defined(_MSC_VER)
#define RYSUM_RESTRICT __restrict
#else
#define RYSUM_RESTRICT __restrict__
#endif

static inline void mix1(float *RYSUM_RESTRICT o, const float *RYSUM_RESTRICT x,
                        const float *RYSUM_RESTRICT r, float a, float d, int n) noexcept
{
    if (r != nullptr)
        for (int i = 0; i < n; ++i)
            o[i] += x[i] * a + r[i] * d;
    else
        for (int i = 0; i < n; ++i)
            o[i] += x[i] * a;
}

/** dst_c[i] += sum_j y_j[i] * e_j[c] for four signals y_j (e_j: their channel gains) */
static void mixGroup4(float *const *dst, int numCh, float *const *y, const float *const *e,
                      int n) noexcept
{
    static const kern::Table &K = kern::get();
    int c = 0;
    for (; c + 4 <= numCh; c += 4)
    {
        float g[16];
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k)
                g[4 * j + k] = e[j][c + k];
        K.mix4x4(dst[c], dst[c + 1], dst[c + 2], dst[c + 3], y[0], y[1], y[2], y[3], g, n);
    }
    for (; c < numCh; ++c)
    {
        float *RYSUM_RESTRICT o = dst[c];
        const float *RYSUM_RESTRICT y0 = y[0];
        const float *RYSUM_RESTRICT y1 = y[1];
        const float *RYSUM_RESTRICT y2 = y[2];
        const float *RYSUM_RESTRICT y3 = y[3];
        const float a = e[0][c], b = e[1][c], cc = e[2][c], d = e[3][c];
        for (int i = 0; i < n; ++i)
            o[i] += y0[i] * a + y1[i] * b + y2[i] * cc + y3[i] * d;
    }
}

/** dst_c[off + i] += x[i] * a_c + ramp[i] * d_c   (ramp may be null = constant gains; d may be null
   too). Channels with negligible gains are left out. */
static void mixInto(float *const *dst, int off, int numCh, const float *x, const float *ramp,
                    const float *a, const float *d, int n, float eps = 1.0e-9f) noexcept
{
    if (n <= 0)
        return;
    static const kern::Table &K = kern::get();
    bool useRamp = ramp != nullptr && d != nullptr;
    if (useRamp)
    {
        bool any = false;
        for (int c = 0; c < numCh; ++c)
            any = any || std::abs(d[c]) > 1.0e-12f;
        useRamp = any;
    }
    int c = 0;
    while (c + 4 <= numCh)
    {
        const bool live =
            std::abs(a[c]) > eps || std::abs(a[c + 1]) > eps || std::abs(a[c + 2]) > eps ||
            std::abs(a[c + 3]) > eps ||
            (useRamp && (std::abs(d[c]) > 1.0e-12f || std::abs(d[c + 1]) > 1.0e-12f ||
                         std::abs(d[c + 2]) > 1.0e-12f || std::abs(d[c + 3]) > 1.0e-12f));
        if (live)
        {
            if (useRamp)
                K.mix4(dst[c] + off, dst[c + 1] + off, dst[c + 2] + off, dst[c + 3] + off, x, ramp,
                       a + c, d + c, n);
            else
                K.mix4c(dst[c] + off, dst[c + 1] + off, dst[c + 2] + off, dst[c + 3] + off, x,
                        a + c, n);
        }
        c += 4;
    }
    for (; c < numCh; ++c)
        if (std::abs(a[c]) > eps || (useRamp && std::abs(d[c]) > 1.0e-12f))
            mix1(dst[c] + off, x, useRamp && std::abs(d[c]) > 1.0e-12f ? ramp : nullptr, a[c],
                 useRamp ? d[c] : 0.0f, n);
}

OrganEngine::OrganEngine()
{
    for (int r = 0; r < kNumRooms; ++r)
    {
        drawnPlans[(size_t)r][0] = drawnPlans[(size_t)r][1] = defaultDrawnPlan();
        drawnPlanActive[(size_t)r] = 0;
    }
    voices.resize((size_t)kMaxVoices);
    noise.resize((size_t)kMaxNoiseVoices);
    for (int k = 0; k < kNumKeys; ++k)
    {
        keySource[(size_t)k] = k;
        slotHz[(size_t)k] = (float)meantoneHz(kPhysKeys[(size_t)k]);
    }
    pitchOrder = keysByPitch();
    for (int i = 0; i < kNumKeys; ++i)
        pitchRank[(size_t)pitchOrder[(size_t)i]] = i;
    for (int s = 0; s < kNumStops; ++s)
    {
        std::array<Pos, kNumKeys> pos{};
        generateLayout(defaultLayout(s), s, pos);
        for (int k = 0; k < kNumKeys; ++k)
        {
            baseAz[(size_t)s][(size_t)k] = pos[(size_t)k].az;
            baseEl[(size_t)s][(size_t)k] = pos[(size_t)k].el;
            baseDist[(size_t)s][(size_t)k] = pos[(size_t)k].dist;
            muted[(size_t)s][(size_t)k] = false;
            beatTurn[(size_t)s][(size_t)k] = 0.0f;
            swayAz[(size_t)s][(size_t)k] = 0.0f;
            swayEl[(size_t)s][(size_t)k] = 0.0f;
            wear[(size_t)s][(size_t)k] = 0.0f;
            pipeLen[(size_t)s][(size_t)k] = 1.0f;
        }
    }
    uint32_t seed = 1;
    for (auto &v : voices)
    {
        v.deg.reset(seed++ * 7919u);
        XorShift r(seed * 31u);
        v.wobble.init(r);
        v.breath.init(r);
        v.breath.f1 *= 6.0f;
        v.breath.f2 *= 4.0f;
        v.breath.f3 *= 2.0f;
        v.grainRng = XorShift(seed * 104729u + 17u);
        v.hzRng = XorShift(seed * 2654435761u + 91u);
        v.mRng = XorShift(seed * 2246822519u + 13u);
    }
}

void OrganEngine::prepare(double sampleRate, int maxBlockSize)
{
    sr = sampleRate > 0 ? sampleRate : 48000.0;
    maxBlock = juce::jmax(1, maxBlockSize);
    if (wgBank == nullptr)
        wgBank = std::make_unique<WaveguideBank>();
    wgBank->prepare(sr);
    for (auto &vv : voices)
        vv.wgSlot = -1;
    scratch.assign((size_t)maxBlock, 0.0f);
    bodyMode.fill(-1);
    bodySamples = 0;
    bodyStepCount = 0;
    numImpacts = 0; // (the same paths after every start)
    for (auto &mv : modalVoices)
        mv = ModalVoice{};
    modalRng = XorShift{90210u};
    modalRunning = false;
    midiAtNow = 0;
    for (auto &v : impactVoices)
        v.on = false;
    impactRng = XorShift(4711u);
    for (auto &b : bodyOn)
        b = false;
    scratchRamp.assign((size_t)maxBlock, 0.0f);
    hidBuf.assign(2 * (size_t)maxBlock, 0.0f);
    nearL.assign((size_t)maxBlock, 0.0f);
    nearR.assign((size_t)maxBlock, 0.0f);
    nearUsed = false;
    for (auto &r : roomSend)
        r.assign((size_t)maxBlock, 0.0f);
    gust.assign((size_t)(maxBlock / 16 + 4), 0.0f);
    trem.assign((size_t)(maxBlock / 16 + 4), 0.0f);
    chunkMidi.ensureSize(8192);
    for (auto &v : voices)
        v.active = false;
    for (auto &n : noise)
        n.active = false;
    // effects
    echoBuf.assign((size_t)(16.5 * sr) + (size_t)maxBlock, 0.0f);
    echoWrite = 0;
    echoDelay = -1.0;
    echoLp.fill(0.0f);
    fxScratch.assign((size_t)maxBlock * 12, 0.0f);
    // simulated room (all memory here, nothing is allocated while playing)
    erSlots.assign((size_t)kErSlots, ErSlot{});
    for (int ri = 0; ri < kNumRooms; ++ri)
    {
        erListener[(size_t)ri] = listenerPos(roomsEr[(size_t)ri]);
        erGeo[(size_t)ri] = planGeo(roomsEr[(size_t)ri]);
    }
    for (auto &w : erWork)
    {
        const size_t slice = (size_t)juce::jmax(maxBlock, kSubBlock);
        w.y.assign(16 * slice, 0.0f);
        w.bus.assign(20 * slice, 0.0f);
        w.paths.assign((size_t)kPlanPaths, PlanPath{});
        w.cands.assign((size_t)kPlanCandHq, PlanImage{});
        w.active = 0;
        w.used = false;
    }
    // spatial degradation and the grain cloud (all memory here)
    eroder.prepare(sr);
    // photographic operations, ice walls, difference tones
    dexFx.prepare(sr, 8);
    expoFx.prepare(sr);
    iceHi.reset();
    iceLo.reset();
    iceWasOn = false;
    iceBus.assign((size_t)20 * (size_t)maxBlock, 0.0f);
    for (auto &g : ghosts)
        g = Ghost{};
    {
        int rs = 1;
        while (rs < (int)(1.0 * sr) + maxBlock + 8)
            rs <<= 1;
        ringSize = rs;
        ringMask = (uint32_t)(rs - 1);
        cloudData.assign((size_t)kCloudRings * (size_t)ringSize, 0.0f);
        ringPos.fill(0);
        ringOwner.fill(0);
        ringRefs.fill(0);
        for (auto &g : grains)
            g = CloudGrain{};
    }
    erRing.assign((size_t)kErSlots * (size_t)kErRing, 0.0f);
    for (auto &v : voices)
        v.erSlot = -1;
    for (auto &n : noise)
        n.erSlot = -1;
    inRing.assign((size_t)2 * (size_t)kInRing, 0.0f);
    for (auto &is : inSrc)
    {
        is = InSrc{};
    }
    inRunning = false;
    for (auto &is : voxSrc)
        is = InSrc{};
    voxPhase = 0.0;
    voxRunning = false;
    voxLevelSm = 0.0f;
    inGate = inLevelSm = inEnv = inFollowVal = 0.0f;
    for (auto &R : rt)
    {
        R.tail.prepare(sr);
        R.tailGain = 0.0f;
        R.tailWasOn = false;
        R.fdnBuf.assign((size_t)kFdnLines * (size_t)kFdnLen, 0.0f);
        R.fdnPre.assign((size_t)kFdnLen, 0.0f);
        R.convRingOut = R.fdnRingOut = 0;
        R.send.assign((size_t)juce::jmax(maxBlock, kSubBlock) + 16, 0.0f);
        R.running = false;
        resetFdn(R);
    }
    room0In.assign((size_t)juce::jmax(maxBlock, kSubBlock) + 16, 0.0f);
    lucier.prepare(sr);
    lucIn.assign((size_t)juce::jmax(maxBlock, kSubBlock) + 16, 0.0f);
    lucWet.assign(lucIn.size(), 0.0f);
    lucRunning = false;
    lucRing = 0;
    lucDry = 1.0f;
    lucWetGain = 0.0f;
    zeroIn.assign((size_t)juce::jmax(maxBlock, kSubBlock) + 16, 0.0f);
    // how the pipes radiate: the diffuse field's filters (sparse noise, every channel its own), all
    // walls there, the doors shut
    difBus.assign((size_t)juce::jmax(maxBlock, kSubBlock) + 16, 0.0f);
    difRing.assign((size_t)kDifRing, 0.0f);
    difW = difLeft = 0;
    difUsed = false;
    {
        // the directional fields: the corners of an icosahedron, four places around each (24 deg
        // across and up), each place its own sparse noise filter
        const size_t len = (size_t)juce::jmax(maxBlock, kSubBlock) + 16;
        wideBuf.assign(2 * len, 0.0f);
        ddTmp.assign(len, 0.0f);
        const float ph = 1.6180340f;
        const float ico[kDirDif][3]{{0, 1, ph},  {0, -1, ph},  {0, 1, -ph},  {0, -1, -ph},
                                    {1, ph, 0},  {-1, ph, 0},  {1, -ph, 0},  {-1, -ph, 0},
                                    {ph, 0, 1},  {-ph, 0, 1},  {ph, 0, -1},  {-ph, 0, -1}};
        XorShift dr(4711u);
        const int dlen = juce::jlimit(64, kDifRing - 1, (int)(0.024 * sr));
        for (int k = 0; k < kDirDif; ++k)
        {
            const float nrm = std::sqrt(1.0f + ph * ph);
            // (turned so that a corner looks straight ahead: x <- z, y <- x, z <- y)
            const float x = ico[k][1] / nrm, y = ico[k][2] / nrm, z = ico[k][0] / nrm;
            ddVec[(size_t)k] = {x, y, z};
            const float az = juce::radiansToDegrees(std::atan2(-x, y)),
                        el = juce::radiansToDegrees(std::asin(juce::jlimit(-1.0f, 1.0f, z)));
            const float ce = juce::jmax(0.3f, std::cos(juce::degreesToRadians(el)));
            const float off[kDirDifParts][2]{{24.0f / ce, 0.0f}, {-24.0f / ce, 0.0f}, {0.0f, 24.0f}, {0.0f, -24.0f}};
            for (int m = 0; m < kDirDifParts; ++m)
            {
                ddPart[(size_t)k][(size_t)m] = {wrapAz(az + off[m][0]), juce::jlimit(-90.0f, 90.0f, el + off[m][1]), 6.0f};
                const float seg = (float)dlen / (float)kDirDifTaps;
                float e = 0.0f;
                for (int t = 0; t < kDirDifTaps; ++t)
                {
                    const int at = juce::jlimit(0, dlen - 1, (int)((float)t * seg + dr.uni() * seg));
                    const float g = (dr.uni() < 0.5f ? -1.0f : 1.0f) * std::exp(-2.5f * (float)at / (float)dlen);
                    ddPos[(size_t)k][(size_t)m][(size_t)t] = at;
                    ddGain[(size_t)k][(size_t)m][(size_t)t] = g;
                    e += g * g;
                }
                // (unit energy; the four places share the field's power)
                for (auto &g : ddGain[(size_t)k][(size_t)m])
                    g *= 0.5f / std::sqrt(juce::jmax(1.0e-9f, e));
            }
            ddBus[(size_t)k].assign(len, 0.0f);
            ddRing[(size_t)k].assign((size_t)kDifRing, 0.0f);
            ddLeft[(size_t)k] = 0;
            ddUsed[(size_t)k] = false;
        }
        ddW = 0;
    }
    {
        difLen = juce::jlimit(64, kDifRing - 1, (int)(0.024 * sr));
        XorShift dr(90210u);
        const float seg = (float)difLen / (float)kDifTaps;
        for (int c = 0; c < kMaxAmbiChannels; ++c)
        {
            float e = 0.0f;
            for (int k = 0; k < kDifTaps; ++k)
            {
                const int at = juce::jlimit(0, difLen - 1, (int)((float)k * seg + dr.uni() * seg));
                difPos[(size_t)c][(size_t)k] = at;
                const float g = (dr.uni() < 0.5f ? -1.0f : 1.0f) *
                                std::exp(-2.5f * (float)at / (float)difLen);
                difGain[(size_t)c][(size_t)k] = g;
                e += g * g;
            }
            // unit energy, then the channel's share of an even field (SN3D: each channel of order
            // l carries 1 / (2l + 1) of W's power)
            const int l = (int)std::sqrt((float)c + 0.5f);
            const float w = 1.0f / std::sqrt(juce::jmax(1.0e-9f, e) * (float)(2 * l + 1));
            for (auto &g : difGain[(size_t)c])
                g *= w;
        }
    }
    for (auto &wk : wallKeep)
        wk.fill(1.0f);
    wallsOpen.fill(false);
    for (auto &wg : wallsGone)
        wg.store(0u);
    roomKeyLevel = 0.0f;
    doorToNow.fill(-1);
    doorOpenSm.fill(0.0f);
    doorIn.assign((size_t)kNumRooms * (size_t)kDoorCap, 0.0f);
    doorOut.assign((size_t)kNumRooms * (size_t)kMaxAmbiChannels * (size_t)kDoorCap, 0.0f);
    // living organ
    sympBus.assign((size_t)juce::jmax(maxBlock, kSubBlock) + 16, 0.0f);
    for (auto &s : symps)
        s = Symp{};
    for (auto &nn : netNotes)
        nn = NetNote{};
    netRunning = false;
    netKeyNow = -1;
    bellowsP = bellowsV = 1.0f;
    bellowsRising = false;
    supplyV = supplyP = motorRun = windP = 1.0f;
    treadEnv = treadAtk1 = treadAtk2 = 0.0f;
    treadTone = 0.0;
    treadLp = treadLp2 = 0.0f;
    {
        // FDN mixing matrix: a fixed random orthogonal matrix (Gram-Schmidt) instead of a Hadamard
        // matrix (that one left isolated modes around 1.5-2 kHz). Together with a slow, small
        // modulation of every delay (different rate per line) the modes are smeared out.
        XorShift r(3);
        std::array<std::array<double, kFdnLines>, kFdnLines> m{};
        for (auto &row : m)
            for (auto &x : row)
                x = r.bi();
        for (int i = 0; i < kFdnLines; ++i)
        {
            for (int j = 0; j < i; ++j)
            {
                double dot = 0;
                for (int k = 0; k < kFdnLines; ++k)
                    dot += m[(size_t)i][(size_t)k] * m[(size_t)j][(size_t)k];
                for (int k = 0; k < kFdnLines; ++k)
                    m[(size_t)i][(size_t)k] -= dot * m[(size_t)j][(size_t)k];
            }
            double len = 0;
            for (int k = 0; k < kFdnLines; ++k)
                len += m[(size_t)i][(size_t)k] * m[(size_t)i][(size_t)k];
            len = std::sqrt(len);
            for (int k = 0; k < kFdnLines; ++k)
                m[(size_t)i][(size_t)k] /= len;
        }
        for (int i = 0; i < kFdnLines; ++i)
            for (int k = 0; k < kFdnLines; ++k)
                fdnMatrix[(size_t)i][(size_t)k] = (float)m[(size_t)i][(size_t)k];
        for (int j = 0; j < kFdnLines; ++j)
        {
            const double rate = 0.3 + 0.9 * r.uni(),
                         ph = juce::MathConstants<double>::twoPi * r.uni();
            for (auto &R : rt)
            {
                R.fdnModC[(size_t)j] = (float)std::cos(ph);
                R.fdnModS[(size_t)j] = (float)std::sin(ph);
            }
            const double w = juce::MathConstants<double>::twoPi * rate / sr;
            fdnModStepC[(size_t)j] = (float)std::cos(w);
            fdnModStepS[(size_t)j] = (float)std::sin(w);
        }
    }
    numScheduled = 0;
    {
        XorShift r(77);
        for (size_t i = 0; i < leaks.size(); ++i)
        {
            auto &L = leaks[i];
            L.pos = {180.0f * r.bi(), -5.0f + 50.0f * r.uni(), 3.0f + 6.0f * r.uni()};
            L.freqMul = 0.7f + 0.7f * r.uni();
            L.dir = r.uni() < 0.5f ? -1.0f : 1.0f;
            L.rng = XorShift((uint32_t)(i * 7919 + 13));
            L.s1 = L.s2 = L.amp = 0.0f;
        }
        for (size_t i = 0; i < stopLeaks.size(); ++i)
        {
            auto &L = stopLeaks[i];
            L.freqMul = 0.7f + 0.7f * r.uni();
            L.rng = XorShift((uint32_t)(i * 6151 + 101));
            L.s1 = L.s2 = L.amp = 0.0f;
            L.g1.fill(0.0f);
        }
        for (size_t i = 0; i < chests.size(); ++i)
        {
            auto &L = chests[i];
            L.freqMul = 0.85f + 0.3f * r.uni();
            L.rng = XorShift((uint32_t)(i * 4447 + 211));
            L.s1 = L.s2 = L.amp = 0.0f;
            L.g1.fill(0.0f);
        }
    }
    keyHeld.fill(false);
    keySustained.fill(false);
    firstBlock = true;
}

void OrganEngine::setLibrary(std::shared_ptr<const SampleLibrary> lib)
{
    for (auto &v : voices)
    {
        v.active = false;
        releaseSlot(v.erSlot);
    }
    for (auto &n : noise)
    {
        n.active = false;
        releaseSlot(n.erSlot);
    }
    library = std::move(lib);
    windPos = 0.0;
    windHold = windFadeLeft = 0;
    numScheduled = 0; // (audio thread: no allocation here)
}

// ---------------------------------------------------------------------------
// effects: placed sounds, tracker path, scheduling
// ---------------------------------------------------------------------------
const std::vector<NoiseSample> &OrganEngine::customPool() const noexcept
{
    // no own sounds: the recorded clicks (the "other" ones are the most varied)
    if (library == nullptr)
        return noSounds;
    if (!library->custom.empty())
        return library->custom;
    if (!library->clicksDown.empty())
        return library->clicksDown;
    if (!library->clicksOther.empty())
        return library->clicksOther;
    return library->stopPulls;
}

void OrganEngine::roomWeights(float az, float *w) const noexcept
{
    const double a = juce::degreesToRadians((double)(roomFollowNow ? az : roomBaseAzNow));
    w[0] = 1.0f;
    for (int m = 1; 2 * m < kMaxRoomSends; ++m)
    {
        w[2 * m - 1] = (float)std::cos(m * a);
        w[2 * m] = (float)std::sin(m * a);
    }
}

void OrganEngine::placedGains(NoiseVoice &nv) noexcept
{
    gainsFor(nv.where, nv.g.data());
    const float dg = distanceGain(nv.where.dist, distAmountNow);
    for (auto &x : nv.g)
        x *= dg;
    roomWeights(nv.where.az, nv.sendW.data());
}

void OrganEngine::spawnSound(const Sample &s, float gain, float tone, double rate, Pos pos,
                             float azVel, float send)
{
    if (gain <= 0.00001f || s.size() < 4)
        return;
    NoiseVoice *nv = nullptr;
    for (auto &n : noise)
        if (!n.active)
        {
            nv = &n;
            break;
        }
    if (nv == nullptr)
        nv = &noise[(size_t)(rng.next() % noise.size())];
    if (nv->active)
        releaseSlot(nv->erSlot);
    nv->active = true;
    nv->erSlot = roomOnNow ? allocSlot(-1, (int)(nv - noise.data())) : -1;
    nv->data = s.data.data();
    nv->length = s.size();
    nv->pos = 0.0;
    nv->where = pos;
    nv->rate = s.sampleRate / sr * rate;
    nv->gain = gain;
    nv->send = send;
    nv->lp = 0.0f;
    nv->lpA = juce::jlimit(0.02f, 1.0f, tone);
    nv->azVel = azVel;
    nv->resN = 0;
    nv->resTail = 0;
    nv->where.dist = juce::jlimit(kMinDist, kMaxDist, pos.dist);
    placedGains(*nv);
}

void OrganEngine::schedule(const Scheduled &e)
{
    if (numScheduled < (int)scheduled.size())
        scheduled[(size_t)numScheduled++] = e;
}

void OrganEngine::customSounds(int key, float velocity, const EngineParams &p)
{
    const auto &pool = customPool();
    const auto &fx = p.fx;
    if (pool.empty() || fx.custLevel <= 0.0001f)
        return;
    const int copies = 1 + (int)std::floor(fx.custScatter * (1.0f + 4.0f * rng.uni()));
    std::array<int, kNumStops> pulled{};
    int nPulled = 0;
    for (int s = 0; s < kNumStops; ++s)
        if (p.stopOn[(size_t)s])
            pulled[(size_t)nPulled++] = s;
    for (int c = 0; c < copies; ++c)
    {
        int idx = (int)(rng.uni() * (float)pool.size());
        if (pool.size() > 1 && idx == lastCustom)
            idx = (idx + 1) % (int)pool.size();
        idx = juce::jlimit(0, (int)pool.size() - 1, idx);
        lastCustom = idx;
        const auto *smp = pool[(size_t)idx].sample.get();
        if (smp == nullptr)
            continue;
        const float norm = pool[(size_t)idx].norm;

        Pos pos{p.consoleAz, p.consoleEl, 2.0f};
        switch (fx.custPlace)
        {
        case 0: // at the pipe of a pulled stop (or the console when none is pulled)
            if (nPulled > 0)
                pos = currentPosition(pulled[(size_t)(rng.next() % (uint32_t)nPulled)], key, p);
            pos.az = wrapAz(pos.az + 35.0f * fx.custScatter * rng.bi());
            break;
        case 1:
            pos = {180.0f * rng.bi(), -10.0f + 70.0f * rng.uni(), 2.5f + 9.0f * rng.uni()};
            break;
        case 2:
            break;
        default:
            pos = {180.0f * rng.bi(), 30.0f * rng.uni(), 4.0f + 3.0f * rng.uni()};
            break;
        }
        float azVel = fx.custWander * (rng.uni() < 0.5f ? -1.0f : 1.0f) * (0.6f + 0.8f * rng.uni());
        if (fx.custPlace == 3 && std::abs(azVel) < 1.0f)
            azVel = (rng.uni() < 0.5f ? -1.0f : 1.0f) * 90.0f;
        const double rate = std::exp2((double)(kPhysKeys[(size_t)key] - 60) / 12.0 * fx.custPitch) *
                            (0.97 + 0.06 * rng.uni());
        const float gain = fx.custLevel * norm * clickCurve(velocity) * 0.7f *
                           (c == 0 ? 1.0f : 0.45f + 0.45f * rng.uni());
        const int delay = c == 0 ? 0 : (int)(rng.uni() * (0.05 + 0.75 * fx.custScatter) * sr);
        if (delay <= 0)
            spawnSound(*smp, gain, clickTone(velocity), rate, pos, azVel, 0.6f);
        else
        {
            Scheduled e;
            e.delay = delay;
            e.sample = smp;
            e.gain = gain;
            e.tone = clickTone(velocity);
            e.rate = rate;
            e.pos = pos;
            e.azVel = azVel;
            e.send = 0.6f;
            schedule(e);
        }
    }
}

void OrganEngine::trackerPath(int key, float velocity, const EngineParams &p)
{
    const auto &fx = p.fx;
    if (fx.pathLevel <= 0.0001f || library == nullptr)
        return;
    const auto &pool = !library->clicksDown.empty() ? library->clicksDown : library->clicksOther;
    if (pool.empty())
        return;
    std::array<int, kNumStops> pulled{};
    int nPulled = 0;
    for (int s = 0; s < kNumStops; ++s)
        if (p.stopOn[(size_t)s])
            pulled[(size_t)nPulled++] = s;
    const int targets = juce::jmin(3, juce::jmax(1, nPulled));
    const int ticks = juce::jlimit(2, 16, fx.pathTicks);
    const Pos console{p.consoleAz, p.consoleEl, 2.0f};
    for (int t = 0; t < targets; ++t)
    {
        const Pos dst = nPulled > 0
                            ? currentPosition(pulled[(size_t)((t * nPulled) / targets)], key, p)
                            : Pos{0.0f, 20.0f, 6.0f};
        const float daz = wrapAz(dst.az - console.az);
        for (int i = 1; i <= ticks; ++i)
        {
            const float f = (float)i / (float)ticks;
            const float bulge = std::sin(juce::MathConstants<float>::pi * f);
            Pos q{wrapAz(console.az + daz * f + fx.pathSpread * bulge * rng.bi()),
                  juce::jlimit(-90.0f, 90.0f,
                               console.el + (dst.el - console.el) * f +
                                   0.5f * fx.pathSpread * bulge * rng.bi()),
                  console.dist + (dst.dist - console.dist) * f};
            const auto &ns = pool[(size_t)(rng.next() % (uint32_t)pool.size())];
            const auto &smp = *ns.sample;
            const float gain = fx.pathLevel * ns.norm * clickCurve(velocity) * 0.25f *
                               (0.45f + 0.55f * f) / std::sqrt((float)targets);
            const double rate = 1.7 + 1.5 * rng.uni(); // small, high ticks
            const int delay = (int)(fx.pathTime * sr * f * (0.85f + 0.3f * rng.uni()));
            if (delay <= 0)
                spawnSound(smp, gain, clickTone(velocity), rate, q, 0.0f, 0.3f);
            else
            {
                Scheduled e;
                e.delay = delay;
                e.sample = &smp;
                e.gain = gain;
                e.tone = clickTone(velocity);
                e.rate = rate;
                e.pos = q;
                e.send = 0.3f;
                schedule(e);
            }
        }
    }
}

void OrganEngine::requestPreview(int stop, int key)
{
    const auto scope = previewFifo.write(1);
    if (scope.blockSize1 > 0)
        previewQueue[(size_t)scope.startIndex1] = {stop, key};
    else if (scope.blockSize2 > 0)
        previewQueue[(size_t)scope.startIndex2] = {stop, key};
}

void OrganEngine::triggerChoreo(int pattern, float extent) noexcept
{
    choreoDur.store(juce::jlimit(0.5f, 30.0f, choreoNextTime), std::memory_order_relaxed);
    choreoExt.store(juce::jlimit(0.0f, 1.0f, extent * choreoNextAmt), std::memory_order_relaxed);
    choreoT0.store(timeSeconds.load(), std::memory_order_relaxed);
    choreoPat.store(juce::jlimit(0, 5, pattern), std::memory_order_relaxed);
}

/** the choreography: where a pipe is while the figure runs - every pipe a little later than the one below it (a
    wave through the keyboard), out and back again within the figure's length */
Pos OrganEngine::choreoApply(Pos q, int stop, int key) const noexcept
{
    const int pat = choreoPat.load(std::memory_order_relaxed);
    if (pat < 0)
        return q;
    const float dur = juce::jmax(0.1f, choreoDur.load(std::memory_order_relaxed));
    const float t = (float)((timeSeconds.load(std::memory_order_relaxed) - choreoT0.load(std::memory_order_relaxed)) / dur);
    q = choreoAt(q, stop, key, t, pat);
    q.dist = juce::jlimit(kMinDist, kMaxDist, q.dist);
    return q;
}

/** the figure at its time t (0..1 over its length): where a pipe at q goes, seen from the listening place */
Pos OrganEngine::choreoAt(Pos q, int stop, int key, float t, int pat) const noexcept
{
    if (pat < 0 || t <= 0.0f || t >= 1.0f)
        return q;
    const float kk = (float)key / (float)(kNumKeys - 1);
    const float tk = juce::jlimit(0.0f, 1.0f, (t - 0.3f * kk) / 0.7f);
    const float pi = juce::MathConstants<float>::pi;
    const float e = std::sin(pi * tk) * choreoExt.load(std::memory_order_relaxed);
    const float h1 = (float)((stop * 131 + key * 71) % 997) / 997.0f, h2 = (float)((stop * 37 + key * 113) % 991) / 991.0f;
    switch (pat)
    {
    case 0: // spiral up: once round, up and in
        q.az = wrapAz(q.az + 360.0f * tk * (e > 0.0f ? 1.0f : 0.0f) * juce::jmin(1.0f, 4.0f * e));
        q.el = juce::jlimit(-90.0f, 90.0f, q.el + 60.0f * e);
        q.dist *= 1.0f - 0.35f * e;
        break;
    case 1: // collapse: down to the floor, scattering a little outwards
        q.el = q.el + (-70.0f - q.el) * e;
        q.az = wrapAz(q.az + 25.0f * (h1 - 0.5f) * e);
        q.dist *= 1.0f + 0.4f * e;
        break;
    case 2: // bloom: drawn in to a point, then opening wider than before, rising
        q.dist *= std::exp2(2.0f * e * (tk < 0.5f ? -1.0f : 0.6f));
        q.el = juce::jlimit(-90.0f, 90.0f, q.el + 30.0f * e);
        break;
    case 3: // whirl: one and a half turns, bobbing
        q.az = wrapAz(q.az + 540.0f * e);
        q.el = juce::jlimit(-90.0f, 90.0f, q.el + 15.0f * std::sin(6.0f * pi * t) * e);
        break;
    case 4: // a wave running through the keyboard
        q.el = juce::jlimit(-90.0f, 90.0f, q.el + 35.0f * e * std::sin(2.0f * pi * (2.0f * t - kk)));
        break;
    default: // scatter: every pipe its own way, and back
        q.az = wrapAz(q.az + 240.0f * (h1 - 0.5f) * e);
        q.el = juce::jlimit(-90.0f, 90.0f, q.el + 120.0f * (h2 - 0.5f) * e);
        q.dist *= 1.0f + 0.8f * e;
        break;
    }
    return q;
}

Pos OrganEngine::currentPosition(int stop, int key, const EngineParams &p, const PlaceOffset *off) const noexcept
{
    // (a pipe flying as a body in the Saal is where its body is: the figure leaves it alone, and it sways
    //  as a body)
    if (isRoomMotion(p.motionMode[(size_t)stop]))
        return currentPositionBase(stop, key, p);
    Pos q = choreoApply(currentPositionBase(stop, key, p, off), stop, key);
    // Zittern: swaying at the beat it makes
    const float sa = swayAz[(size_t)stop][(size_t)key].load(std::memory_order_relaxed);
    const float se = swayEl[(size_t)stop][(size_t)key].load(std::memory_order_relaxed);
    if (sa != 0.0f || se != 0.0f)
    {
        q.az = wrapAz(q.az + sa);
        q.el = juce::jlimit(-90.0f, 90.0f, q.el + se);
    }
    return q;
}

float OrganEngine::consonance(float f1, float f2) noexcept
{
    if (!(f1 > 1.0f && f2 > 1.0f))
        return 0.0f;
    if (f1 > f2)
        std::swap(f1, f2);
    // the simplest pair of partials that nearly coincide (n f1 ~ m f2), and how fast it beats
    int bestNm = 1000;
    float beat = 0.0f;
    for (int m = 1; m <= 6; ++m)
    {
        const int nn = (int)std::lround((double)m * f2 / f1);
        if (nn < 1 || nn > 8 || nn * m >= bestNm)
            continue;
        const float b = std::abs((float)nn * f1 - (float)m * f2);
        if (b < 35.0f)
        {
            bestNm = nn * m;
            beat = b;
        }
    }
    // simple (unison, octave, fifth 1; fourth 0.5; major third 0.3 ...) and pure (beating slowly)
    const float simple = bestNm < 1000 ? juce::jmin(1.0f, 6.0f / (float)bestNm) : 0.0f;
    const float pure = simple * std::exp(-beat / 4.0f);
    // rough: not simple, or beating fast (a tritone, a second, a tempered third)
    const float rough = 1.0f - simple * std::exp(-beat / 8.0f);
    return juce::jlimit(-1.0f, 1.0f, 1.5f * pure - 0.5f * rough);
}

Pos OrganEngine::currentPositionBase(int stop, int key, const EngineParams &p, const PlaceOffset *off) const noexcept
{
    // in the room modes the pipe is a body in the Saal: seen from the usual listening place (no
    // orbit, no shaping)
    if (isRoomMotion(p.motionMode[(size_t)stop]))
    {
        Vec3f b;
        if (bodyAt(stop, key, b))
        {
            const int ri = juce::jlimit(0, kNumRooms - 1, p.stopRoom[(size_t)stop]);
            Pos q = seenFrom(
                {homeX[(size_t)ri].load(), homeY[(size_t)ri].load(), homeZ[(size_t)ri].load()}, b);
            q.dist = juce::jlimit(kMinDist, kMaxDist, q.dist);
            return q;
        }
    }
    const Pos base = layShaped(withOffset({baseAz[(size_t)stop][(size_t)key].load(), baseEl[(size_t)stop][(size_t)key].load(),
                                           baseDist[(size_t)stop][(size_t)key].load()},
                                          off),
                               p.layMod[(size_t)stop]);
    if ((Motion)p.motionMode[(size_t)stop] ==
        Motion::Beat) // every pipe its own turn, as fast as it beats
        return applyMotion(base, Motion::Rotation,
                           (double)beatTurn[(size_t)stop][(size_t)key].load() / 360.0,
                           p.motionDepth[(size_t)stop], (uint32_t)(stop * 101 + key * 7 + 1),
                           shapeFor(stop, key, p));
    // (the turning motions: every pipe at its own speed when the stop's pipes are spread)
    const auto mode = (Motion)p.motionMode[(size_t)stop];
    const bool own = mode == Motion::Rotation || mode == Motion::Vertical || mode == Motion::Pendulum ||
                     mode == Motion::Drift;
    // (a timed path per note: the pipe's own place on it)
    if (mode == Motion::Drawn && pathPerNote[(size_t)stop].load(std::memory_order_relaxed))
        return applyMotion(base, mode, (double)pathPhase[(size_t)stop][(size_t)key].load(std::memory_order_relaxed),
                           p.motionDepth[(size_t)stop], (uint32_t)(stop * 101 + key * 7 + 1), shapeFor(stop, key, p));
    return applyMotion(base, mode, own ? pipePhase(stop, key) : motionPhase[(size_t)stop].load(),
                       p.motionDepth[(size_t)stop], (uint32_t)(stop * 101 + key * 7 + 1),
                       shapeFor(stop, key, p));
}

MotionShape OrganEngine::shapeFor(int stop, int key, const EngineParams &p) const noexcept
{
    MotionShape sh;
    sh.ellipse = p.ellipse[(size_t)stop];
    sh.ellipseDir = p.ellipseDir[(size_t)stop];
    sh.ellipseTilt = p.ellipseTilt[(size_t)stop];
    sh.ellipseLobes = p.ellipseLobes[(size_t)stop];
    sh.path = &getPath(stop);
    sh.pathSpread = p.pathSpread[(size_t)stop];
    sh.keyFrac = (float)key / (float)kNumKeys;
    return sh;
}

void OrganEngine::setPath(int stop, const MotionPath &path) noexcept
{
    if (stop < 0 || stop >= kNumStops)
        return;
    const int next = 1 - pathActive[(size_t)stop].load();
    paths[(size_t)stop][(size_t)next] = path;
    pathActive[(size_t)stop] = next;
}

void OrganEngine::hardJumpGains(const Voice &v, const EngineParams &p, double phase, float *g,
                                float *gh) const noexcept
{
    const Pos base = layShaped(withOffset({baseAz[(size_t)v.stop][(size_t)v.key].load(), baseEl[(size_t)v.stop][(size_t)v.key].load(),
                                           baseDist[(size_t)v.stop][(size_t)v.key].load()},
                                          v.placeOn ? &v.place : nullptr),
                               p.layMod[(size_t)v.stop]);
    Pos pos = applyMotion(base, Motion::Jumps, phase, p.motionDepth[(size_t)v.stop],
                          (uint32_t)(v.stop * 101 + v.key * 7 + 1), shapeFor(v.stop, v.key, p));
    pos.az = wrapAz(pos.az + v.pmAz);
    pos.el = juce::jlimit(-90.0f, 90.0f, pos.el + v.pmEl);
    pos.dist = juce::jlimit(kMinDist, kMaxDist, pos.dist * v.pmDist);
    pos = heardFrom(pos);
    const float k = v.gainLin * distanceGain(pos.dist, p.distAmount) * v.cloudDry * v.dirNow;
    gainsFor(pos, g);
    for (int c = 0; c < kMaxAmbiChannels; ++c)
        g[c] *= k;
    spreadGains(v.widNow, g);
    if (gh != nullptr)
    {
        Pos ph = pos;
        ph.az = wrapAz(pos.az + p.fx.partSpread * v.partSide + (float)partRot);
        gainsFor(ph, gh);
        for (int c = 0; c < kMaxAmbiChannels; ++c)
            gh[c] *= k;
        spreadGains(v.widNow, gh);
    }
}

void OrganEngine::spreadGains(float width, float *g) const noexcept
{
    if (width <= 1.0e-4f)
        return;
    // the part that becomes diffuse (w^2) leaves; the rest is blurred a little, like a spot of light
    // spreading on the sphere (each order l fades as exp(-l (l + 1) s^2 / 2), s up to about 40
    // degrees: the width itself comes from the corners of the spot, see mixWide - a strong blur
    // would wash their differences out). W stays here: the pressure is the same.
    const float w = juce::jmin(1.0f, width);
    const float keep = std::sqrt(juce::jmax(0.0f, 1.0f - w * w));
    const float s2 = (0.7f * w) * (0.7f * w);
    if (order == 0)
    {
        // stereo: towards the middle
        const float b = 1.0f - std::exp(-s2), m = std::sqrt(0.5f * (g[0] * g[0] + g[1] * g[1]));
        g[0] = keep * ((1.0f - b) * g[0] + b * m);
        g[1] = keep * ((1.0f - b) * g[1] + b * m);
        return;
    }
    // (W, the pressure, is left whole: the diffuse field fills only the directional channels, so
    // the level and the mono sum stay exactly as they were)
    for (int l = 1; l <= juce::jmin(order, kMaxOrder); ++l)
    {
        const float a = keep * std::exp(-0.5f * (float)(l * (l + 1)) * s2);
        for (int c = l * l; c < (l + 1) * (l + 1); ++c)
            g[c] *= a;
    }
}

void OrganEngine::gainsFor(Pos pos, float *out) const noexcept
{
    std::fill(out, out + kMaxAmbiChannels, 0.0f);
    if (gridN > 0)
    {
        // "Richtungsraster": the direction snaps to the nearest of a few grid directions
        const float a = juce::degreesToRadians(pos.az), e = juce::degreesToRadians(pos.el);
        const float x = -std::sin(a) * std::cos(e), y = std::cos(a) * std::cos(e), z = std::sin(e);
        int best = 0;
        float bd = -2.0f;
        for (int i = 0; i < gridN; ++i)
        {
            const float d = x * gridX[(size_t)i] + y * gridY[(size_t)i] + z * gridZ[(size_t)i];
            if (d > bd)
            {
                bd = d;
                best = i;
            }
        }
        pos.az = gridAz[(size_t)best];
        pos.el = gridEl[(size_t)best];
    }
    if (order == 0)
        encodeStereo(pos.az, out);
    else
        encodeAmbiX(pos.az, pos.el, order, out);
}

PipeSoundParams OrganEngine::pipeSndFor(const PipeSoundParams &b, const Voice &v) noexcept
{
    if (!v.pmNew)
        return b;
    const auto &m = v.pmx;
    auto s = b;
    if (m[tgtAttack] != 0.0f)
        s.attGain = juce::jlimit(-1.0f, 1.0f, b.attGain + m[tgtAttack]);
    if (m[tgtAttSharp] != 0.0f)
        s.attSharp = juce::jlimit(0.0f, 1.0f, b.attSharp + m[tgtAttSharp]);
    if (m[tgtAttIso] != 0.0f)
        s.attIso = juce::jlimit(0.0f, 1.0f, b.attIso + m[tgtAttIso]);
    if (m[tgtAttRep] != 0.0f)
        s.attRep = juce::jlimit(0.0f, 1.0f, b.attRep + m[tgtAttRep]);
    if (m[tgtPuff] != 0.0f)
        s.puff = juce::jlimit(0.0f, 1.0f, b.puff + m[tgtPuff]);
    if (m[tgtHiFreq] != 0.0f)
        s.hiFreq = juce::jlimit(
            500.0f, 16000.0f, b.hiFreq * std::exp2(4.0f * juce::jlimit(-2.0f, 2.0f, m[tgtHiFreq])));
    if (m[tgtHiGain] != 0.0f)
        s.hiGain = juce::jlimit(-24.0f, 18.0f, b.hiGain + 24.0f * m[tgtHiGain]);
    if (m[tgtHiShape] != 0.0f)
        s.hiShape = juce::jlimit(-1.0f, 1.0f, b.hiShape + m[tgtHiShape]);
    return s;
}

GlitchParams OrganEngine::glitchFor(const GlitchParams &b, const Voice &v) noexcept
{
    if (!v.pmNew)
        return b;
    const auto &m = v.pmx;
    auto g = b;
    g.stutter = juce::jlimit(0.0f, 1.0f, b.stutter + m[tgtStutter]);
    g.splice = juce::jlimit(0.0f, 1.0f, b.splice + m[tgtSplice]);
    g.zero = juce::jlimit(0.0f, 1.0f, b.zero + m[tgtZero]);
    g.clip = juce::jlimit(0.0f, 1.0f, b.clip + m[tgtClip]);
    return g;
}

CloudParams OrganEngine::cloudFor(const CloudParams &b, const Voice &v) noexcept
{
    if (!v.pmNew)
        return b;
    const auto &m = v.pmx;
    auto c = b;
    if (m[tgtCloudMix] != 0.0f)
        c.mix = juce::jlimit(0.0f, 1.0f, b.mix + m[tgtCloudMix]);
    if (m[tgtCloudDens] != 0.0f)
        c.density = juce::jlimit(
            1.0f, 200.0f, b.density * std::exp2(3.0f * juce::jlimit(-2.0f, 2.0f, m[tgtCloudDens])));
    if (m[tgtCloudSpread] != 0.0f)
        c.spread = juce::jlimit(0.0f, 180.0f, b.spread + 180.0f * m[tgtCloudSpread]);
    if (m[tgtCloudSize] != 0.0f)
        c.sizeMs = juce::jlimit(
            10.0f, 500.0f, b.sizeMs * std::exp2(3.0f * juce::jlimit(-2.0f, 2.0f, m[tgtCloudSize])));
    if (m[tgtCloudScatter] != 0.0f)
        c.scatterMs = juce::jlimit(0.0f, 150.0f, b.scatterMs + 150.0f * m[tgtCloudScatter]);
    return c;
}

namespace
{
/** adds the time a scope took to a stage's sum (only while measuring) */
struct ProfScope
{
    ProfScope(bool on, double &sum) : acc(on ? &sum : nullptr),
                                      t0(on ? juce::Time::getMillisecondCounterHiRes() : 0.0)
    {
    }
    ~ProfScope()
    {
        if (acc != nullptr)
            *acc += juce::Time::getMillisecondCounterHiRes() - t0;
    }
    double *acc;
    double t0;
};
} // namespace

/** direction gains, distance level, air absorption, room send and Doppler of one voice for this
 * block */
void OrganEngine::updateVoiceSpatial(Voice &v, const EngineParams &p, double blockSeconds) noexcept
{
    double profT = profOn ? juce::Time::getMillisecondCounterHiRes() : 0.0;
    auto profMark = [&](int stage)
    {
        if (!profOn)
            return;
        const double now = juce::Time::getMillisecondCounterHiRes();
        prof[(size_t)stage] += now - profT;
        profT = now;
    };
    // per-pipe envelopes
    for (int j = 0; j < kNumEnvs; ++j)
    {
        auto &e = v.menv[(size_t)j];
        if (!v.held && e.gate)
            e.releaseGate();
        e.advance(p.mod.env[(size_t)j], (float)blockSeconds);
    }
    // per-pipe modulation targets
    std::array<float, kNumPipeTargets> pm{};
    bool anyMod = false;
    for (const auto &r : p.mod.routes)
        if (r.src >= 0 && r.target >= 0 && r.target < kNumPipeTargets && r.amount != 0.0f)
        {
            pm[(size_t)r.target] += r.amount * shapeSource(r.src, voiceSource(v, r.src, p), r.uni);
            anyMod = true;
        }
    // where the pipe is, how loud and how bright: the modulation glides there (~5 ms) instead of
    // stepping every slice - a step of the mod wheel or a stepped LFO would click
    const float glide = v.fresh ? 1.0f : 1.0f - std::exp(-(float)blockSeconds / 0.005f);
    for (const int t : {(int)tgtAz, (int)tgtEl, (int)tgtDist, (int)tgtLevel, (int)tgtBright, (int)tgtSend,
                        (int)tgtFacing})
    {
        auto &gl = v.pmGlide[(size_t)t];
        gl += glide * (pm[(size_t)t] - gl);
        if (std::abs(gl - pm[(size_t)t]) < 1.0e-6f)
            gl = pm[(size_t)t];
        pm[(size_t)t] = gl;
        anyMod = anyMod || gl != 0.0f; // (a routing just removed glides back too)
    }

    Pos pos = currentPosition(v.stop, v.key, p, v.placeOn ? &v.place : nullptr);
    // Verlauf: per-pipe lanes, each pipe at its own moment of a gesture spreading through the room
    if (p.autoView != nullptr && p.autoView->addPipe(pm.data(), p.autoBeats, pos.az, pos.el, pos.dist,
                                                     v.stop, noteBeatsOf(v.key, p), p.autoNoteBase.data()))
        anyMod = true;
    if (anyMod)
    {
        pos.az = wrapAz(pos.az + 180.0f * pm[tgtAz]);
        pos.el = juce::jlimit(-90.0f, 90.0f, pos.el + 90.0f * pm[tgtEl]);
        const float dm = std::exp2(3.0f * juce::jlimit(-2.0f, 2.0f, pm[tgtDist]));
        pos.dist = juce::jlimit(kMinDist, kMaxDist, pos.dist * dm);
    }
    {
        // the room keyboard: the held places pull the sounding pipes there (each pipe to one of
        // them), over the glide time; a note that starts while a place is held sounds from there
        const auto &rk = p.roomKeys;
        float tx = v.pullX, ty = v.pullY, tz = v.pullZ, ta = 0.0f;
        if (rk.numPlaces > 0)
        {
            const int np = juce::jmin(rk.numPlaces, EngineParams::RoomKeys::kMax);
            const int k = juce::jlimit(
                0, np - 1,
                (int)(hash01((uint32_t)(v.stop * 7919 + v.key * 131 + 5)) * (float)np));
            const float a = juce::degreesToRadians(rk.placeAz[(size_t)k]),
                        e = juce::degreesToRadians(rk.placeEl[(size_t)k]);
            tx = -std::sin(a) * std::cos(e);
            ty = std::cos(a) * std::cos(e);
            tz = std::sin(e);
            ta = juce::jlimit(0.0f, 1.0f, rk.placeDepth[(size_t)k]);
        }
        if (v.fresh)
        {
            v.pullX = tx;
            v.pullY = ty;
            v.pullZ = tz;
            v.pullAmt = ta;
        }
        else
        {
            const float kk =
                1.0f - (float)std::exp(-blockSeconds / juce::jmax(0.005, (double)rk.glide));
            v.pullX += kk * (tx - v.pullX);
            v.pullY += kk * (ty - v.pullY);
            v.pullZ += kk * (tz - v.pullZ);
            v.pullAmt += kk * (ta - v.pullAmt);
            if (v.pullAmt < 1.0e-5f && ta <= 0.0f)
                v.pullAmt = 0.0f;
        }
        const float pl = std::sqrt(v.pullX * v.pullX + v.pullY * v.pullY + v.pullZ * v.pullZ);
        // (pipes that are bodies in the Saal stay where they fly)
        if (v.pullAmt > 1.0e-5f && pl > 1.0e-4f && !isRoomMotion(p.motionMode[(size_t)v.stop]))
        {
            const float a = juce::degreesToRadians(pos.az), e = juce::degreesToRadians(pos.el);
            const float w = juce::jlimit(0.0f, 1.0f, v.pullAmt);
            float x = (1.0f - w) * (-std::sin(a) * std::cos(e)) + w * v.pullX / pl,
                  y = (1.0f - w) * (std::cos(a) * std::cos(e)) + w * v.pullY / pl,
                  z = (1.0f - w) * std::sin(e) + w * v.pullZ / pl;
            const float h = std::sqrt(x * x + y * y);
            if (h + std::abs(z) > 1.0e-4f)
            {
                pos.az = juce::radiansToDegrees(std::atan2(-x, y));
                pos.el = juce::radiansToDegrees(std::atan2(z, h));
            }
        }
    }
    const Pos homePos = pos;
    pos = heardFrom(pos); // the listener walks: the pipe as heard from there
    profMark(8);
    {
        // Wachsen & Brechen: the pitch follows the pipe's length (a glide of a few hundredths of
        // a second, so a pipe that breaks while it sounds jumps without a click)
        const float lc = -1200.0f * std::log2(juce::jlimit(0.2f, 4.0f, pipeLen[(size_t)v.stop][(size_t)v.key].load()));
        if (blockSeconds != spatialDt)
        {
            spatialDt = blockSeconds;
            spatialLenK = 1.0f - (float)std::exp(-blockSeconds / 0.03);
            spatialCrk = (float)std::exp(-blockSeconds / 0.15);
        }
        v.lenCents = v.fresh ? lc : v.lenCents + (lc - v.lenCents) * spatialLenK;
        if (std::abs(v.lenCents - lc) < 0.01f)
            v.lenCents = lc;
    }
    // out of sight (a corner of the plan in between): the direct sound comes around the corner,
    // quieter and duller. 'dpos' is only the direct sound; the reflections and the room send keep
    // the pipe where it is.
    Pos dpos = pos;
    float hidDb = 0.0f, hidFc = 20000.0f;
    // a body in the room (room motion) is where it is - not placed by a ray from the listener's
    // usual place
    v.hasBody = isRoomMotion(p.motionMode[(size_t)v.stop]) && bodyAt(v.stop, v.key, v.bodyPos);
    if (v.fresh)
        v.mocc.valid = false;
    if (aroundCorner(p.stopRoom[(size_t)v.stop], homePos, dpos, hidDb, hidFc,
                     v.hasBody ? &v.bodyPos : nullptr, &v.mocc) == 2)
        ++occCount;
    profMark(9);
    {
        // Ventil: how far this pipe's pallet is open (a slow key opens it slowly; or the finger's
        // pressure / slide)
        const auto &lv = p.live;
        if (lv.pallet <= 0.0001f)
            v.palOpen = v.palWind = 1.0f;
        else if (lv.palletSrc == 0)
        {
            const float slow = (1.0f - v.velMod) * (1.0f - v.velMod);
            const float T = 1.6f * lv.pallet * slow;
            if (v.fresh)
                v.palOpen =
                    T > 0.002f ? juce::jmax(0.1f, 1.0f - lv.pallet * (0.3f + 0.7f * slow)) : 1.0f;
            else if (v.palOpen < 1.0f)
                v.palOpen =
                    T > 0.002f ? juce::jmin(1.0f, v.palOpen + (float)blockSeconds / T) : 1.0f;
            v.palWind = v.palOpen;
        }
        else
        {
            const float t = lv.palletSrc == 1 ? voicePressure(v) : voiceSlide(v);
            if (v.fresh)
                v.palOpen = t;
            else
                v.palOpen += (1.0f - std::exp(-(float)blockSeconds / 0.012f)) * (t - v.palOpen);
            v.palWind = 1.0f - lv.pallet * (1.0f - v.palOpen);
        }
    }
    modAz[(size_t)v.stop][(size_t)v.key] = 180.0f * pm[tgtAz];
    modEl[(size_t)v.stop][(size_t)v.key] = 90.0f * pm[tgtEl];
    modDistMul[(size_t)v.stop][(size_t)v.key] =
        std::exp2(3.0f * juce::jlimit(-2.0f, 2.0f, pm[tgtDist]));
    v.modCents1 = 1200.0f * juce::jlimit(-4.0f, 4.0f, pm[tgtPitch]);
    v.pmWind = pm[tgtWind];
    v.pmDeg = pm[tgtDegrade];
    v.pmWob = pm[tgtWobble];
    v.pmCrk = pm[tgtCrackle];
    {
        // the frequency this pipe sounds at now: as recorded (measured) or as the tuning means it
        // (nominal)
        const Pipe &pp = *v.pipe;
        double ratio = 1.0;
        if (pp.substituted && pp.substituteFrom >= 0)
            ratio = meantoneHz(pp.midi) /
                    meantoneHz(kPhysKeys[(size_t)juce::jlimit(0, kNumKeys - 1, pp.substituteFrom)]);
        const double rec = (pp.measuredHz > 0.0 ? pp.measuredHz : pp.nominalHz) * ratio,
                     ideal = (pp.nominalHz > 0.0 ? pp.nominalHz : pp.measuredHz) * ratio;
        const float cents = v.lenCents + (v.noteId >= 0 ? v.noteCents : p.tuning.cents[(size_t)v.key]) +
                            p.pitchCents + p.detune * v.detuneRnd + v.modCents1 +
                            (mpeNow ? v.bendSm : 0.0f) + v.pureC;
        // (at the pipe: without the Doppler shift a moving pipe is heard with. The beats are those
        // of the tuning - with it, the source "Schwebung" routed to the pipes' place moved them,
        // their motion changed the beats, and the source settled a second time)
        v.hzNow = (float)((p.beatIdeal ? ideal : rec) * std::exp2(cents / 1200.0));
    }
    v.pmx = pm;
    v.pmNew = false;
    for (int t = tgtAttack; t < kNumPipeTargets; ++t)
        if (pm[(size_t)t] != 0.0f)
        {
            v.pmNew = true;
            break;
        }
    if (v.fresh && v.pmNew)
    {
        // what is decided when the note starts: how often the chiff repeats, a hard start, the
        // first glitch
        const auto ps = pipeSndFor(p.pipeSnd[(size_t)v.stop], v);
        if (pm[tgtAttRep] != 0.0f)
            v.chLeft = ps.attRep > 0.0001f ? 1 + (int)std::round(ps.attRep * 5.0f) : 0;
        const auto gl = glitchFor(p.glitch, v);
        if (gl.on() && !p.glitch.on())
        {
            v.glTimer = (int)(rng.uni() * 0.3 * sr) + 1;
            v.clipTimer = (int)(rng.uni() * 0.3 * sr) + 1;
        }
        if (p.glitch.zero <= 0.0001f && gl.zero > 0.0001f && v.pos == 0.0 && rng.uni() < gl.zero)
            v.pos = (double)rng.uni() * gl.zero * (v.pipe->onset + 0.03 * kSampleFileRate);
    }

    profMark(10);
    gainsFor(dpos, v.g1.data());
    const float sg = p.stopGain[(size_t)v.stop];
    const float lvl = anyMod ? dbToGain(juce::jlimit(-100.0f, 12.0f, 36.0f * pm[tgtLevel])) : 1.0f;
    v.hard = (Motion)p.motionMode[(size_t)v.stop] == Motion::Jumps && p.jumpHard[(size_t)v.stop];
    v.pmAz = anyMod ? 180.0f * pm[tgtAz] : 0.0f;
    v.pmEl = anyMod ? 90.0f * pm[tgtEl] : 0.0f;
    v.pmDist = anyMod ? std::exp2(3.0f * juce::jlimit(-2.0f, 2.0f, pm[tgtDist])) : 1.0f;
    v.gainLin = sg * lvl;
    float g =
        sg * lvl *
        distanceGain(dpos.dist, p.depthEmph > 0.0f ? p.distAmount * (1.0f + 1.5f * p.depthEmph) : p.distAmount) *
        (hidDb > 0.0f ? dbToGain(-hidDb) : 1.0f);
    // Tiefe: how near the pipe is - 0 from 1.5 m (bass) / 1.2 m (dry) on, 1 at half a metre
    auto nearness = [&](float from)
    {
        const float t = juce::jlimit(0.0f, 1.0f, (from - dpos.dist) / (from - kMinDist));
        return t * t * (3.0f - 2.0f * t);
    };
    const float nearDryNow = p.nearDry > 0.0f ? p.nearDry * nearness(1.2f) : 0.0f;
    if (p.nearBass > 0.0f || v.nbG != 0.0f)
    {
        // (a low shelf: the bass of the pipe added again, up to +9 dB below ~250 Hz)
        v.nbG = p.nearBass > 0.0f ? dbToGain(9.0f * p.nearBass * nearness(1.5f)) - 1.0f : 0.0f;
        v.nbA = 1.0f - std::exp(-juce::MathConstants<float>::twoPi * 250.0f / (float)sr);
        v.nbGlide = 1.0f - std::exp(-1.0f / (0.02f * (float)sr));
        if (v.fresh)
            v.nbGs = v.nbG;
    }
    {
        // how it radiates: its pattern turned to its facing (and its own turning). The direct
        // sound leaves it towards the listener; the reflections take the pattern where they leave
        // (renderErGroup), the room as much as the pattern sends into all directions.
        const auto st = (size_t)v.stop;
        // (the pattern and the Ausdehnung glide too: the stop's own setting and its modulation)
        v.patGlide += glide * (juce::jlimit(0.0f, 1.0f, p.stopDirPat[st] + pm[tgtDirPat]) - v.patGlide);
        const float pat = v.patGlide;
        const float spin = p.stopSpin[st] + 4.0f * pm[tgtSpin];
        v.facePhase =
            v.fresh ? v.facePhase : std::fmod(v.facePhase + 360.0 * (double)spin * blockSeconds, 360.0);
        v.erFace = p.stopFace[st] + 180.0f * pm[tgtFacing] + (float)v.facePhase;
        {
            // (the pipe keeps the turn; the 3D Saal shows it)
            const auto kk = (size_t)juce::jlimit(0, kNumKeys - 1, v.key);
            pipeTurn[st][kk] = v.facePhase;
            faceVoice[st][kk] = 1;
            faceNow[st][kk].store(v.erFace, std::memory_order_relaxed);
        }
        v.erPat = pat;
        v.dirNow = pat > 1.0e-4f ? (1.0f - pat) + pat * std::cos(juce::degreesToRadians(dpos.el)) *
                                                      std::cos(juce::degreesToRadians(v.erFace))
                                 : 1.0f;
        v.widGlide += glide * (juce::jlimit(0.0f, 1.0f, p.stopWidth[st] + pm[tgtWidth]) - v.widGlide);
        v.widNow = v.widGlide;
        if (nearDryNow > 0.0f) // (Tiefe: at the head the sound is everywhere at once)
            v.widNow = juce::jmax(v.widNow, 0.5f * nearDryNow);
        g *= v.dirNow;
    }
    {
        // Fluestern: a pipe within arm's reach of the head is also heard at the two ears
        // themselves - each ear by its own distance (a strong difference, as nothing far away
        // has), the far one later and in the head's shadow, and warmer the nearer it is
        v.near.q0 = v.near.q1;
        Voice::NearQ q;
        const float w = p.live.whisper;
        if (w > 0.0001f && nearHeard.load())
        {
            const float a = juce::degreesToRadians(homePos.az), e = juce::degreesToRadians(homePos.el);
            float x = -std::sin(a) * std::cos(e) * homePos.dist - walkX,
                  y = std::cos(a) * std::cos(e) * homePos.dist - walkY,
                  z = std::sin(e) * homePos.dist - walkZ;
            if (v.hasBody)
            {
                // a pipe that flies or is carried is where it is in the Saal (directions never
                // come nearer than half a metre; this one may be at the ear)
                const Vec3f L = erListener[(size_t)juce::jlimit(0, kNumRooms - 1, p.stopRoom[(size_t)v.stop])];
                x = v.bodyPos.x - L.x;
                y = v.bodyPos.y - L.y;
                z = v.bodyPos.z - L.z;
            }
            const float d = std::sqrt(x * x + y * y + z * z);
            constexpr float kReach = 1.4f, kEar = 0.0875f;
            if (d < kReach)
            {
                float t = juce::jlimit(0.0f, 1.0f, (kReach - d) / (kReach - 0.2f));
                t = t * t * (3.0f - 2.0f * t);
                const float yaw = juce::degreesToRadians(headYaw.load());
                const float side = x * std::cos(yaw) + y * std::sin(yaw),
                            front = -x * std::sin(yaw) + y * std::cos(yaw);
                const float dR = std::sqrt((side - kEar) * (side - kEar) + front * front + z * z),
                            dL = std::sqrt((side + kEar) * (side + kEar) + front * front + z * z);
                const float base = 0.9f * w * t * sg * lvl * (hidDb > 0.0f ? dbToGain(-hidDb) : 1.0f);
                const float nearest = juce::jmin(dL, dR), perM = (float)sr / kSpeedOfSoundRoom;
                // (the far ear loses more than its distance alone would take: so close, the head
                // shadows the low notes too)
                auto ear = [&](float de)
                {
                    return base * juce::jmin(12.0f, 1.0f / juce::jmax(0.05f, de)) *
                           std::pow(juce::jmax(0.03f, nearest) / juce::jmax(0.03f, de), 0.7f);
                };
                q.gL = ear(dL);
                q.gR = ear(dR);
                q.dL = juce::jmin(100.0f, (dL - nearest) * perM);
                q.dR = juce::jmin(100.0f, (dR - nearest) * perM);
                auto shadow = [&](float de)
                {
                    const float fc = juce::jlimit(1500.0f, 18000.0f, 18000.0f / (1.0f + 4.0f * (de / juce::jmax(0.03f, nearest) - 1.0f)));
                    return 1.0f - std::exp(-juce::MathConstants<float>::twoPi * juce::jmin(0.45f * (float)sr, fc) / (float)sr);
                };
                q.aL = dL > nearest ? shadow(dL) : 1.0f;
                q.aR = dR > nearest ? shadow(dR) : 1.0f;
                q.bass = t;
                // (it leaves the room's own picture as it comes into the ears: both at once would
                // colour each other)
                g *= 1.0f - 0.85f * w * t;
            }
        }
        if (q.gL + q.gR <= 0.0f)
        {
            // (fading out: the delays and filters stay as they were)
            q.dL = v.near.q0.dL;
            q.dR = v.near.q0.dR;
            q.aL = v.near.q0.aL;
            q.aR = v.near.q0.aR;
            q.bass = v.near.q0.bass;
        }
        v.near.q1 = q;
        if (v.fresh)
            v.near.q0 = q;
    }
    // grain cloud: where the pipe is (the grains scatter around it); the pipe itself fades as it
    // dissolves (equal power)
    v.spPos = dpos;
    v.spK = g;
    {
        const auto cl = cloudFor(p.cloud[(size_t)v.stop], v);
        v.cloudDry =
            cl.on()
                ? std::cos(0.5f * juce::MathConstants<float>::pi * juce::jlimit(0.0f, 1.0f, cl.mix))
                : 1.0f;
        g *= v.cloudDry;
    }
    for (int c = 0; c < kMaxAmbiChannels; ++c)
        v.g1[(size_t)c] *= g;
    if (p.fx.partSpread > 0.5f)
    {
        Pos ph = dpos;
        ph.az = wrapAz(dpos.az + p.fx.partSpread * v.partSide + (float)partRot);
        gainsFor(ph, v.gh1.data());
        for (int c = 0; c < kMaxAmbiChannels; ++c)
            v.gh1[(size_t)c] *= g;
    }
    else
        v.gh1 = v.g1;
    // Ausdehnung: the spot grows on the sphere, and the part that surrounds the listener goes to
    // the diffuse field
    v.dif1 = 0.0f;
    v.dd1.fill(0.0f);
    v.wide1 = false;
    if (v.widNow > 1.0e-4f)
    {
        const float w = juce::jmin(1.0f, v.widNow);
        // wide, not only blurred: four parts at the corners of the spot, half its spread across
        // and up as the Form says (the ears hear them decorrelated: a source with a width). Up to
        // +-30 deg at 50 %; the corners' mean is the pipe's gains, their differences the taps'.
        const float S = 60.0f * w;
        const float form = juce::jlimit(-1.0f, 1.0f, p.stopWidForm[(size_t)v.stop]);
        const float sh = S * std::sqrt(0.5f * (1.0f + form)), sv = S * std::sqrt(0.5f * (1.0f - form));
        const int nc = order == 0 ? 2 : juce::jmin(kMaxAmbiChannels, (order + 1) * (order + 1));
        if (sh + sv > 0.5f)
        {
            const bool same = std::abs(std::remainder(dpos.az - v.wKeyAz, 360.0f)) < 0.5f &&
                              std::abs(dpos.el - v.wKeyEl) < 0.5f && std::abs(sh - v.wKeySh) < 0.25f &&
                              std::abs(sv - v.wKeySv) < 0.25f && std::abs(v.widNow - v.wKeyW) < 2.0e-3f &&
                              order == v.wKeyOrder && gridN == v.wKeyGrid;
            if (!same)
            {
                const float ce = juce::jmax(0.25f, std::cos(juce::degreesToRadians(dpos.el)));
                std::array<std::array<float, kMaxAmbiChannels>, 4> q;
                for (int j = 0; j < 4; ++j)
                {
                    Pos pj = dpos;
                    pj.az = wrapAz(dpos.az + (j < 2 ? 1.0f : -1.0f) * v.wideSH * sh / ce);
                    pj.el = juce::jlimit(-90.0f, 90.0f, dpos.el + (j % 2 == 0 ? 1.0f : -1.0f) * v.wideSV * sv);
                    gainsFor(pj, q[(size_t)j].data());
                }
                const int nd = juce::jmin(nc, kWideChannels);
                for (int c = 0; c < nc; ++c)
                {
                    const float a = q[0][(size_t)c], b = q[1][(size_t)c], cc = q[2][(size_t)c], d = q[3][(size_t)c];
                    v.wMean[(size_t)c] = 0.25f * (a + b + cc + d);
                    v.wDiff[0][(size_t)c] = c < nd ? 0.25f * (a + b - cc - d) : 0.0f;
                    v.wDiff[1][(size_t)c] = c < nd ? 0.25f * (a - b + cc - d) : 0.0f;
                    v.wDiff[2][(size_t)c] = c < nd ? 0.25f * (a - b - cc + d) : 0.0f;
                }
                spreadGains(v.widNow, v.wMean.data());
                for (auto &wd : v.wDiff)
                    spreadGains(v.widNow, wd.data());
                v.wKeyAz = dpos.az;
                v.wKeyEl = dpos.el;
                v.wKeySh = sh;
                v.wKeySv = sv;
                v.wKeyW = v.widNow;
                v.wKeyOrder = order;
                v.wKeyGrid = gridN;
            }
            for (int c = 0; c < nc; ++c)
            {
                v.g1[(size_t)c] = g * v.wMean[(size_t)c];
                v.wg1[0][(size_t)c] = g * v.wDiff[0][(size_t)c];
                v.wg1[1][(size_t)c] = g * v.wDiff[1][(size_t)c];
                v.wg1[2][(size_t)c] = g * v.wDiff[2][(size_t)c];
            }
            v.wide1 = true;
        }
        else
            spreadGains(v.widNow, v.g1.data());
        spreadGains(v.widNow, v.gh1.data());
        // the part that becomes diffuse: all around only towards 100 % (and at the head, Tiefe);
        // the rest stays where the pipe is, in the directional fields near it
        const float D = w * g;
        const float omni = juce::jlimit(0.0f, 1.0f, juce::jmax(w * w, nearDryNow));
        v.dif1 = D * omni;
        const float dirA = D * std::sqrt(juce::jmax(0.0f, 1.0f - omni * omni));
        // (the directional fields carry pressure too - a field with a direction has one; the pipe's
        // own W gives up as much, so the power stays what it was)
        const float wKeep = std::sqrt(juce::jmax(0.0f, 1.0f - w * w * (1.0f - omni * omni)));
        v.g1[0] *= wKeep;
        v.gh1[0] *= wKeep;
        if (dirA > 1.0e-7f)
        {
            if (std::abs(std::remainder(dpos.az - v.ddKeyAz, 360.0f)) >= 0.5f || std::abs(dpos.el - v.ddKeyEl) >= 0.5f)
            {
                const float a = juce::degreesToRadians(dpos.az), e = juce::degreesToRadians(dpos.el);
                const float x = -std::sin(a) * std::cos(e), y = std::cos(a) * std::cos(e), z = std::sin(e);
                // (a spot about 50 deg wide on the fields near it - all of them: with only the three
                // nearest, a steady tone's level and width came out by chance, +-1 dB)
                std::array<float, kDirDif> pk{};
                for (int k = 0; k < kDirDif; ++k)
                {
                    const auto &u = ddVec[(size_t)k];
                    pk[(size_t)k] = std::exp(5.0f * (x * u[0] + y * u[1] + z * u[2] - 1.0f));
                }
                float sum = 0.0f;
                for (int k = 0; k < kDirDif; ++k)
                {
                    v.ddUnit[(size_t)k] = pk[(size_t)k] < 0.02f ? 0.0f : pk[(size_t)k];
                    sum += v.ddUnit[(size_t)k];
                }
                for (auto &d : v.ddUnit)
                    d = d > 0.0f ? std::sqrt(d / sum) : 0.0f;
                v.ddKeyAz = dpos.az;
                v.ddKeyEl = dpos.el;
            }
            for (int k = 0; k < kDirDif; ++k)
                v.dd1[(size_t)k] = dirA * v.ddUnit[(size_t)k];
        }
    }
    if (!v.wide1 && v.wide0) // (once, when it stops being wide)
        for (auto &wg : v.wg1)
            wg.fill(0.0f);
    v.crkEnv = v.held ? 1.0f : v.crkEnv * spatialCrk;
    v.send1 =
        sg * lvl *
        distanceGain(pos.dist, p.depthEmph > 0.0f ? p.distAmount * 0.35f * (1.0f - 0.8f * p.depthEmph)
                                                  : p.distAmount * 0.35f); // the room fades much less with distance
    if (nearDryNow > 0.0f)
        v.send1 *= 1.0f - 0.9f * nearDryNow;
    v.erBase = sg * lvl;
    v.erPos = homePos; // (from the usual place: the reflections place it from there)
    v.sendAz1 = p.roomFollow ? pos.az : p.roomBaseAz;
    if (anyMod && pm[tgtSend] != 0.0f)
        v.send1 *= dbToGain(juce::jlimit(-100.0f, 24.0f, 24.0f * pm[tgtSend]));
    if (v.erPat > 1.0e-4f) // (its power over all directions: a cardioid sends a third less)
        v.send1 *= std::sqrt((1.0f - v.erPat) * (1.0f - v.erPat) + v.erPat * v.erPat / 3.0f);
    // the grain cloud: the pipe goes into the room as faded as it sounds; its grains take the rest
    // there (renderCloud), so the reverb rings with the cloud, not with the whole pipe
    v.sendRaw = v.send1;
    v.send1 *= v.cloudDry;

    // jumps: a ~4 ms glide so the teleport is sudden but does not click
    if (!v.fresh && !v.hard && (Motion)p.motionMode[(size_t)v.stop] == Motion::Jumps &&
        blockSeconds > 0.0)
    {
        const float k = 1.0f - (float)std::exp(-blockSeconds / 0.004);
        for (int c = 0; c < kMaxAmbiChannels; ++c)
            v.g1[(size_t)c] = v.g0[(size_t)c] + k * (v.g1[(size_t)c] - v.g0[(size_t)c]);
        for (size_t j = 0; j < v.wg1.size(); ++j)
            for (size_t c = 0; c < (size_t)kMaxAmbiChannels; ++c)
                v.wg1[j][c] = v.wg0[j][c] + k * (v.wg1[j][c] - v.wg0[j][c]);
    }

    // air: far pipes lose their highs
    float fc = juce::jlimit(1200.0f, 20000.0f,
                            20000.0f / (1.0f + (p.depthEmph > 0.0f ? p.air * (1.0f + 2.0f * p.depthEmph) : p.air) *
                                                   pos.dist / 5.0f));
    if (anyMod && pm[tgtBright] != 0.0f)
        fc = juce::jlimit(40.0f, 20000.0f, fc * std::exp2(6.0f * pm[tgtBright]));
    v.airA = fc >= 19999.0f ? 1.0f
                            : 1.0f - std::exp(-juce::MathConstants<float>::twoPi * fc / (float)sr);
    // around a corner: the direct sound alone gets duller (the reflections reach the listener's
    // side as they are)
    v.hidA = hidFc >= 19999.0f ? 1.0f
                               : 1.0f - std::exp(-juce::MathConstants<float>::twoPi *
                                                 juce::jmax(200.0f, hidFc) / (float)sr);

    // Doppler from the radial speed (not for teleporting pipes)
    if (v.prevDist < 0.0f || (Motion)p.motionMode[(size_t)v.stop] == Motion::Jumps ||
        p.doppler <= 0.0f || blockSeconds <= 0.0)
        v.dopTarget = 1.0f;
    else
    {
        const float vr =
            juce::jlimit(-120.0f, 120.0f, (float)((pos.dist - v.prevDist) / blockSeconds));
        v.dopTarget = std::exp2(dopplerCents(vr, v.key, v.dopStep, p) / 1200.0f);
    }
    v.prevDist = pos.dist;
    profMark(11);
}

float OrganEngine::dopplerCents(float vr, int key, float &step, const EngineParams &p) noexcept
{
    // as physics has it (times "Doppler"), within an octave either way
    const float ratio = juce::jlimit(0.5f, 2.0f, kSpeedOfSound / juce::jmax(1.0f, kSpeedOfSound + p.doppler * vr));
    float c = 1200.0f * std::log2(ratio);
    // towards the listener (sharp) and away (flat), each by its own amount
    c *= c > 0.0f ? p.dopUp : p.dopDown;
    // at most so many cents: approached softly (1200 = the octave as before)
    const float lim = juce::jlimit(1.0f, 1200.0f, p.dopLimit);
    c = lim < 1199.5f ? lim * std::tanh(c / lim) : juce::jlimit(-1200.0f, 1200.0f, c);
    if (p.dopSnap <= 0.0f)
    {
        step = 0.0f;
        return c;
    }
    // einrasten: the nearest step of the grid, held until the shift has gone a tenth of a step past the
    // middle (no flicker at the border)
    if (p.dopGrid >= 7)
    {
        // the tuning's own notes: where key j sounds against this key (keys beyond the keyboard: an octave of one on it)
        auto at = [&p](int j)
        {
            int jj = j;
            while (jj < 0)
                jj += 12;
            while (jj >= kNumKeys)
                jj -= 12;
            return 100.0f * (float)j + p.tuning.cents[(size_t)jj];
        };
        const float here = at(key);
        float best = step, bestD = std::abs(c - step) - 10.0f;
        for (int j = key - 13; j <= key + 13; ++j)
        {
            const float s = at(j) - here, d = std::abs(c - s);
            if (d < bestD)
            {
                bestD = d;
                best = s;
            }
        }
        step = best;
    }
    else
    {
        static const float grid[7]{100.0f, 200.0f, 300.0f, 400.0f, 500.0f, 700.0f, 1200.0f};
        const float g = grid[juce::jlimit(0, 6, p.dopGrid)];
        const float n = std::round(c / g) * g;
        if (std::abs(c - n) < std::abs(c - step) - 0.1f * g)
            step = n;
        if (std::abs(step) > 1200.0f + 0.5f * g)
            step = n;
    }
    return c + juce::jlimit(0.0f, 1.0f, p.dopSnap) * (step - c);
}

// ---------------------------------------------------------------------------
/** freeze: overlapping grains taken from the sustain of the pipe, slightly detuned */
float OrganEngine::grainSample(Voice &v, double rate, float smear) noexcept
{
    const Pipe &pipe = *v.pipe;
    if (--v.grainTimer <= 0)
    {
        int regionStart = pipe.hasLoop() ? pipe.loopStart
                                         : juce::jmin(pipe.attackEnd + (int)(0.1 * kSampleFileRate),
                                                      pipe.release);
        int regionEnd = pipe.hasLoop() ? pipe.loopEnd : pipe.release;
        if (regionEnd - regionStart < 4096)
        {
            regionStart = juce::jmax(0, pipe.attackEnd);
            regionEnd = juce::jmax(regionStart + 16, pipe.release);
        }
        const int glen = (int)((0.06 + 0.5 * smear) * sr);
        for (auto &g : v.grains)
            if (!g.on)
            {
                const double span =
                    juce::jmax(1.0, (double)(regionEnd - regionStart) - glen * rate * 1.1);
                g.pos = regionStart + v.grainRng.uni() * span;
                g.len = juce::jmax(64, glen);
                g.age = 0;
                g.rateMul = std::exp2(smear * 25.0f * v.grainRng.bi() / 1200.0f);
                g.on = true;
                break;
            }
        v.grainTimer = juce::jmax(16, (int)((float)glen / 3.0f * (0.7f + 0.6f * v.grainRng.uni())));
    }
    float s = 0.0f;
    for (auto &g : v.grains)
    {
        if (!g.on)
            continue;
        const float ph = (float)g.age / (float)g.len;
        const float w = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * ph);
        s += w * readSample(v.data, v.length, g.pos);
        g.pos += rate * g.rateMul;
        if (++g.age >= g.len)
            g.on = false;
    }
    return s * (1.0f / 1.5f);
}

void OrganEngine::setVoicePlace(Voice &v, int stop, int key, int noteId) noexcept
{
    // a note of its own pitch on a borrowed pipe (a step tuning, a Scala file, the extended range): with Helix
    // and Erzeuger-Gitter it stands where its pitch belongs - as an offset from the pipe, so it moves with the
    // pipe (dragged, turned, modulated, in motion). The note the pipe stands for gets none.
    v.placeOn = false;
    v.place = {};
    if (noteId < 0 || notesNow == nullptr)
        return;
    const float hz = notesNow->hz[(size_t)tableIndex(noteId)];
    if (!(hz > 1.0f))
        return;
    const juce::SpinLock::ScopedTryLockType tl(placeLock);
    if (!tl.isLocked())
        return;
    const auto &r = placeRules[(size_t)stop];
    if (r.type < 0 || r.tag != placeTagNow)
        return; // (no rule, or one made for another tuning: the pipe's place)
    const double c = 1200.0 * std::log2((double)hz / kA4), own = (double)r.pipeCents[(size_t)key];
    if (std::abs(c - own) < 0.01)
        return;
    const Pos n = notePlace(r, c), o = notePlace(r, own);
    v.place = {wrapAz(n.az - o.az), n.el - o.el, n.dist / juce::jmax(0.01f, o.dist)};
    v.placeOn = true;
}

OrganEngine::Voice *OrganEngine::startVoice(int stop, int key, int previewSamples, int noteId)
{
    if (library == nullptr)
        return nullptr;
    const int src = noteId >= 0 ? key : juce::jlimit(0, kNumKeys - 1, keySource[(size_t)key]);
    const Pipe &pipe = library->pipes[(size_t)stop][(size_t)src];
    if (!pipe.valid || pipe.sample == nullptr)
        return nullptr;

    SamplePitchRequest pitchRequest;
    pitchRequest.sourceSampleRate = pipe.sample->sampleRate;
    pitchRequest.outputSampleRate = sr;
    pitchRequest.nativePitchRatio = pipe.nativePitchRatio;

    const auto nativeRate = samplePlaybackRate(pitchRequest, SampleTuningMode::native);

    if (!nativeRate.has_value())
        return nullptr;

    if (previewSamples < 0 && muted[(size_t)stop][(size_t)key].load())
        return nullptr;

    Voice *v = nullptr;
    for (auto &c : voices)
        if (!c.active)
        {
            v = &c;
            break;
        }
    if (v == nullptr)
    {
        // steal the oldest releasing voice, else the oldest one
        Voice *oldest = nullptr;
        for (auto &c : voices)
            if (!c.held && (oldest == nullptr || c.age < oldest->age))
                oldest = &c;
        if (oldest == nullptr)
            for (auto &c : voices)
                if (oldest == nullptr || c.age < oldest->age)
                    oldest = &c;
        v = oldest;
    }

    if (v->active)
        releaseSlot(v->erSlot);
    v->active = true;
    v->lane = 0;
    v->erSlot = roomOnNow ? allocSlot((int)(v - voices.data()), -1) : -1;
    if (previewSamples < 0)
    {
        lastStruckStop = stop;
        lastStruckKey = key;
    }
    v->stop = stop;
    v->key = key;
    v->sourceKey = src;
    setVoicePlace(*v, stop, key, noteId);
    v->pipe = &pipe;
    v->data = pipe.sample->data.data();
    v->length = pipe.sample->size();
    v->pos = 0.0;
    v->baseRate = *nativeRate;
    v->looping = pipe.hasLoop();
    if (v->looping)
    {
        const int loopLen = pipe.loopEnd - pipe.loopStart;
        v->loopXf = juce::jlimit(16, juce::jmax(16, pipe.loopStart), juce::jmin(1440, loopLen / 3));
    }
    v->held = true;
    v->relXfade = false;
    v->killing = false;
    v->killGain = 1.0f;
    v->killStep = (float)(1.0 / (0.005 * sr));
    v->glideOn = false;
    v->glideGain = v->glideTarget = 1.0f;
    v->previewRemain = previewSamples;
    v->near = {};
    v->lenCents = -1200.0f * std::log2(juce::jlimit(0.2f, 4.0f, pipeLen[(size_t)stop][(size_t)key].load()));
    v->age = ++ageCounter;
    v->cloudRing = -1;
    v->cloudAcc = 0.0;
    v->cloudDry = 1.0f;
    v->dif0 = v->dif1 = 0.0f;
    for (auto &w : v->wg0)
        w.fill(0.0f);
    for (auto &w : v->wg1)
        w.fill(0.0f);
    v->wide0 = v->wide1 = false;
    v->wideHist.fill(0.0f);
    v->wideW = 0;
    v->dd0.fill(0.0f);
    v->dd1.fill(0.0f);
    v->wKeyAz = v->ddKeyAz = 1.0e9f;
    v->wKeyW = -1.0f;
    {
        // the two combs of the wide spot: their delays (a few ms, every pipe its own, so the
        // teeth of many pipes do not line up) and which corner is which
        const float d1 = 1.1f + 1.6f * hash01((uint32_t)(stop * 409 + key * 53 + 3)),
                    d2 = 2.9f + 1.8f * hash01((uint32_t)(stop * 211 + key * 29 + 17));
        const double s = juce::jmin(1.0, 1000.0 / ((double)(d1 + d2) * 0.001 * sr));
        v->wideD1 = juce::jmax(1, (int)std::lround(d1 * 0.001 * sr * s));
        v->wideD2 = juce::jmax(1, (int)std::lround(d2 * 0.001 * sr * s));
        v->wideSH = hash01((uint32_t)(stop * 71 + key * 7 + 23)) < 0.5f ? -1.0f : 1.0f;
        v->wideSV = hash01((uint32_t)(stop * 43 + key * 19 + 29)) < 0.5f ? -1.0f : 1.0f;
    }
    v->facePhase = pipeTurn[(size_t)stop][(size_t)juce::jlimit(0, kNumKeys - 1, key)];
    v->widNow = 0.0f;
    v->dirNow = 1.0f;
    v->pmx.fill(0.0f);
    v->pmNew = false;
    v->hiGSm = v->airInvSm = -1.0f;
    v->hzNow = 0.0f;
    v->beatT = v->beatHz = v->beatNorm = 0.0f;
    v->devT = v->devC = 0.0f;
    {
        // Ansprache: the chiff repeated as a short burst (a second reader over the attack)
        const auto &ps = pipeSndNow[(size_t)stop];
        v->attLp = 0.0f;
        v->chLeft = ps.attRep > 0.0001f ? 1 + (int)std::round(ps.attRep * 5.0f) : 0;
        v->chLen =
            juce::jmax(64, juce::jmin(pipe.attackEnd - pipe.onset, (int)(0.09 * kSampleFileRate)));
        v->chWait = (int)((double)(pipe.onset + v->chLen * 0.7) / juce::jmax(1.0e-6, v->baseRate));
        v->chAge = -1;
        v->chCount = 0;
        v->chPos = 0.0;
        // Hybrid: every note its own chiff (+-1.5 dB, either sign) and its own place in the loops
        v->mChLp = 0.0f;
        v->mPuff = false;
        v->mChG = 1.0f;
        v->mAirPos = v->mPuffPos = 0.0;
        // Modell: a slot in the waveguide bank where the stop has a built pipe
        if (v->wgSlot >= 0 && wgBank != nullptr && wgBank->ownerOf(v->wgSlot) == (int)(v - voices.data()))
            wgBank->stop(v->wgSlot);
        v->wgSlot = -1;
        v->wgRate = v->baseRate;
        if (pipeSourceNow[(size_t)stop] == 2 && pipe.model != nullptr && pipe.model->wg.valid && wgBank != nullptr)
            v->wgSlot = wgBank->start((int)(v - voices.data()), pipe.model->wg,
                                      juce::jmax(0.002, (pipe.attackEnd - pipe.onset) / kSampleFileRate / 3.0),
                                      v->mRng.next() | 1u);
        if (pipeSourceNow[(size_t)stop] > 0 && pipe.model != nullptr)
        {
            v->mChG = (0.84f + 0.35f * v->mRng.uni()) * (v->mRng.uni() < 0.5f ? -1.0f : 1.0f);
            v->mAirPos = v->mRng.uni() * (float)pipe.model->air.size();
            v->mPuffPos = v->mRng.uni() * (float)pipe.model->puff.size();
        }
        // Abriss, upper partials, glitches
        v->puffPending = false;
        v->puffEnv = 0.0f;
        v->hzEnv = v->hzG = v->hzF = 0.0f;
        v->hzX1 = v->hzX2 = v->hzHpY = v->hzHpX = v->hzLpY = 0.0f;
        v->hzY1.fill(0.0f);
        v->hzY2.fill(0.0f);
        v->hzC = 1.0f;
        v->hzS = 0.0f;
        v->py1 = v->py2 = 0.0f;
        v->pLp = 0.0f;
        v->hiS1 = v->hiS2 = 0.0f;
        v->hiEf = v->hiEs = 0.0f;
        v->stCount = 0;
        v->stAcc = 0;
        v->clipLeft = 0;
        v->splLeft = 0;
        v->glTimer = v->clipTimer = 1;
        if (glitchNow.on())
        {
            v->glTimer = (int)(rng.uni() * 0.3 * sr) + 1;
            v->clipTimer = (int)(rng.uni() * 0.3 * sr) + 1;
        }
        // no care for zero crossings: the note may start anywhere in its first moments (a hard
        // edge)
        if (glitchNow.zero > 0.0001f && rng.uni() < glitchNow.zero)
            v->pos = (double)rng.uni() * glitchNow.zero * (pipe.onset + 0.03 * kSampleFileRate);
    }
    v->fresh = true;
    v->env = 0.0f;
    v->held1 = 0.0f;
    v->windSm = -1.0f;
    v->supplyW = -1.0f;
    v->lp = 0.0f;
    v->lpA = 1.0f;
    v->lpAir = 0.0f;
    v->airA = 1.0f;
    v->nbLp = 0.0f; // (nbG / nbGs: set by the first spatial update, which may come first)
    v->hidLp = 0.0f;
    v->hidA = 1.0f;
    v->hidAc = 1.0f;
    v->chaos.reset((uint32_t)(stop * 7919 + key * 104729) ^ (ageCounter * 2654435761u),
                   (uint32_t)(stop * 131 + key + 1),
                   (float)(pipe.measuredHz > 0.0 ? pipe.measuredHz : pipe.nominalHz), (float)sr);
    v->chAir = 0.0f;
    v->prevDist = -1.0f;
    v->dop = 1.0f;
    v->dopTarget = 1.0f;
    v->dopStep = 0.0f;
    XorShift dr((uint32_t)(stop * 7919 + key * 104729 + 3));
    dr.next();
    v->detuneRnd = dr.bi();
    v->frozen = false;
    v->freezeMix = 0.0f;
    v->grainTimer = 0;
    for (auto &g : v->grains)
        g.on = false;
    for (auto &e : v->menv)
    {
        e.reset();
        e.trigger();
    }
    v->keyPos = (float)key / (float)(kNumKeys - 1) * 2.0f - 1.0f;
    v->randMod = lastRandom;
    v->arpNoteMod = keyArpNote[(size_t)juce::jlimit(0, kNumKeys - 1, key)];
    v->arpStopMod = arpStepNow >= 0 ? arpEnter[(size_t)juce::jlimit(0, kNumStops - 1, stop)] : 0.0f;
    v->noteId = noteId;
    v->noteCents = noteId >= 0 ? centsFor(noteId, key) : 0.0f;
    v->bendSm = voiceBendTarget(*v);
    v->velMod = keyVelocity[(
        size_t)key]; // (a stop pulled later takes the velocity the key was struck with)
    v->modCents0 = v->modCents1 = 0.0f;
    v->palOpen = v->palWind = 1.0f;
    v->wearNow = wear[(size_t)stop][(size_t)key].load();
    v->wearSign = hash01((uint32_t)(stop * 613 + key * 89 + 11)) < 0.6f
                      ? -1.0f
                      : 1.0f; // most worn pipes go flat
    v->pureT = v->pureC = 0.0f;
    v->crkAmp = 0.0f;
    v->crkEnv = 1.0f;
    v->crkCount = 1 + (int)(rng.uni() * 0.2f * (float)sr);
    v->partLp = 0.0f;
    v->partSide = (hash01((uint32_t)(stop * 977 + key * 31 + 5)) < 0.5f ? -1.0f : 1.0f) *
                  (0.6f + 0.4f * hash01((uint32_t)(stop * 13 + key * 101 + 9)));
    return v;
}

void OrganEngine::releaseVoice(Voice &v)
{
    if (!v.held)
        return;
    v.held = false;
    if (pipeSndFor(pipeSndNow[(size_t)v.stop], v).puff > 0.0001f)
        v.puffPending = true; // Abriss: the pallet closes
    const Pipe &p = *v.pipe;
    const int relLenFile = (int)(0.04 * kSampleFileRate);
    const double target = (double)juce::jmax(0, p.release - relLenFile);
    if (v.pos < target)
    {
        // crossfade from wherever we are (usually inside the loop) to just before the
        // recorded key release, then let the real release tail play
        v.relXfade = true;
        // (in phase with what sounds now: two stretches of one tone at opposite phases would cancel each other
        // half-way, a gap of some 20 ms at the key-up; the glitch that asks for hard cuts gets none of this)
        v.relPos = v.wgSlot < 0 && glitchFor(glitchNow, v).zero <= 0.0001f ? alignedRelease(v, target) : target;
        v.relCount = 0;
        v.relLen = juce::jmax(
            1, (int)(0.04 * sr *
                     (1.0 - 0.995 * glitchFor(glitchNow, v).zero))); // glitch: a hard cut instead
    }
    else
    {
        v.looping = false;
    }
}

void OrganEngine::freezeVoice(Voice &v)
{
    if (!v.held)
        return;
    v.held = false; // no longer belongs to a key
    v.frozen = true;
    v.freezeMix = 0.0f;
    v.grainTimer = 0;
}

void OrganEngine::releaseStopKey(int stop, int key, int noteId)
{
    for (auto &v : voices)
        if (v.active && v.held && v.stop == stop && v.key == key && v.previewRemain < 0 &&
            (noteId < 0 || v.noteId == noteId))
            releaseVoice(v);
}

// ---------------------------------------------------------------------------
// free tuning: every MIDI note its own pitch (Scala file, MTS-ESP)
// ---------------------------------------------------------------------------
float OrganEngine::centsFor(int noteId, int key) const noexcept
{
    if (notesNow == nullptr || noteId < 0 || noteId >= NoteTable::kSize)
        return 0.0f;
    const float hz = notesNow->hz[(size_t)tableIndex(noteId)];
    if (!(hz > 1.0f))
        return 0.0f;
    return 1200.0f * std::log2(hz / slotHz[(size_t)key]);
}

/** the place within half a period of 'target' (the recorded key-up of the same pipe) whose wave runs in phase
    with what the voice plays now. Two periods compared, 48 points each, at 48 places: some 5000 products. */
double OrganEngine::alignedRelease(const Voice &v, double target) const noexcept
{
    const Pipe &pp = *v.pipe;
    const double hz = pp.rawReferenceHz > 0.0 ? pp.rawReferenceHz : pp.measuredHz > 0.0 ? pp.measuredHz : pp.nominalHz;
    if (!(hz > 1.0) || pp.sample == nullptr || v.data == nullptr || v.length < 4)
        return target;
    const double per = pp.sample->sampleRate / hz, from = target - 0.5 * per;
    constexpr int perPts = 48, n = 2 * perPts;
    if (!(per > 2.0) || from < 0.0)
        return target;
    std::array<float, n> a;
    std::array<float, n + perPts> b;
    auto fill = [&v, per, perPts](float *out, int count, double x0)
    {
        for (int k = 0; k < count; ++k)
        {
            const double x = juce::jlimit(0.0, (double)(v.length - 2), x0 + per * k / perPts);
            const int i = (int)x;
            const float t = (float)(x - i);
            out[k] = v.data[i] + t * (v.data[i + 1] - v.data[i]);
        }
    };
    fill(a.data(), n, v.pos);
    fill(b.data(), n + perPts, from);
    float eb = 0.0f, bestScore = -1.0e9f;
    for (int k = 0; k < n; ++k)
        eb += b[(size_t)k] * b[(size_t)k];
    int best = perPts / 2;
    for (int t = 0; t < perPts; ++t)
    {
        float ab = 0.0f;
        for (int k = 0; k < n; ++k)
            ab += a[(size_t)k] * b[(size_t)(k + t)];
        const float score = ab / std::sqrt(juce::jmax(1.0e-12f, eb));
        if (score > bestScore)
        {
            bestScore = score;
            best = t;
        }
        eb += b[(size_t)(n + t)] * b[(size_t)(n + t)] - b[(size_t)t] * b[(size_t)t];
    }
    return from + per * best / perPts;
}

double OrganEngine::alignedStart(const Voice &ref, const Voice &v, double from) const noexcept
{
    // one period of each recording (in its own samples), from the frequency it was recorded at
    auto period = [](const Pipe &pp)
    {
        const double rec = pp.calibrationRatio > 0.0 && pp.nominalHz > 0.0 ? pp.nominalHz / pp.calibrationRatio
                           : pp.measuredHz > 0.0                          ? pp.measuredHz
                                                                          : pp.nominalHz;
        return rec > 1.0 && pp.sample != nullptr ? pp.sample->sampleRate / rec : 0.0;
    };
    const double pa = period(*ref.pipe), pb = period(*v.pipe);
    if (!(pa > 2.0) || !(pb > 2.0) || ref.data == nullptr || v.data == nullptr)
        return from;
    auto at = [](const float *d, int len, double x)
    {
        const int i = juce::jlimit(0, len - 2, (int)x);
        const float t = (float)juce::jlimit(0.0, 1.0, x - i);
        return d[i] + t * (d[i + 1] - d[i]);
    };
    // the two waves compared over two periods, 32 points each; the newcomer's start tried at 48 places
    // within one of its periods
    constexpr int n = 64, tries = 48;
    std::array<float, n> a{};
    double ea = 0.0;
    for (int k = 0; k < n; ++k)
    {
        a[(size_t)k] = at(ref.data, ref.length, ref.pos + pa * k / 32.0);
        ea += (double)a[(size_t)k] * a[(size_t)k];
    }
    double best = from, bestScore = -2.0;
    for (int t = 0; t < tries; ++t)
    {
        const double c = from + pb * t / tries;
        double ab = 0.0, eb = 0.0;
        for (int k = 0; k < n; ++k)
        {
            const float b = at(v.data, v.length, c + pb * k / 32.0);
            ab += (double)a[(size_t)k] * b;
            eb += (double)b * b;
        }
        const double score = ab / std::sqrt(juce::jmax(1.0e-12, ea * eb));
        if (score > bestScore)
        {
            bestScore = score;
            best = c;
        }
    }
    return best;
}

void OrganEngine::updateGlides(const EngineParams &p)
{
    // where a pitch lies among the pipes, as a fractional place in their order from low to high
    auto place = [this](double hz)
    {
        const auto at = [this](int i) { return (double)slotHz[(size_t)pitchOrder[(size_t)i]]; };
        if (hz <= at(0))
            return 0.0;
        if (hz >= at(kNumKeys - 1))
            return (double)(kNumKeys - 1);
        int i = 0;
        while (i < kNumKeys - 2 && hz > at(i + 1))
            ++i;
        return i + std::log(hz / at(i)) / std::log(at(i + 1) / at(i));
    };
    for (int id = 128; id < NoteTable::kSize; ++id) // (MPE: the note channels 2..16 bend)
    {
        const auto &fn = freeNotes[(size_t)id];
        if (!fn.held)
            continue;
        const float hzNote = notesNow->hz[(size_t)tableIndex(id)];
        if (!(hzNote > 1.0f))
            continue;
        const double bend = (double)chBend[(size_t)(id >> 7)] * mpeBendCents;
        bool any = false, gliding = false;
        std::array<bool, kNumStops> stops{};
        for (const auto &v : voices)
            if (v.active && v.held && !v.killing && v.noteId == id && !v.frozen)
            {
                stops[(size_t)v.stop] = true;
                any = true;
                gliding = gliding || v.glideOn;
            }
        if (!any || (!gliding && std::abs(bend) < 1.0))
            continue; // (not bent: the note keeps its own pipe)
        // the note starts on its own pipe; bent further than a semitone it is among the pipes around its
        // pitch (in between: the anchor on its own pipe fades)
        const double anchor = juce::jlimit(0.0, 1.0, 1.0 - std::abs(bend) / 100.0);
        const double u = juce::jlimit(0.0, (double)(kNumKeys - 1),
                                      place(hzNote * std::exp2(bend / 1200.0)) +
                                          anchor * ((double)pitchRank[(size_t)fn.key] - place(hzNote)));
        int lo = juce::jlimit(0, kNumKeys - 1, (int)std::floor(u));
        double f = u - lo;
        if (f > 0.99) // (at a pipe's pitch: that pipe alone)
        {
            lo = juce::jmin(kNumKeys - 1, lo + 1);
            f = 0.0;
        }
        else if (f < 0.01)
            f = 0.0;
        const int hi = juce::jmin(kNumKeys - 1, lo + 1);
        const int keyLo = pitchOrder[(size_t)lo], keyHi = pitchOrder[(size_t)hi];
        const float wLo = (float)std::cos(f * juce::MathConstants<double>::halfPi);
        const float wHi = hi == lo ? 0.0f : (float)std::sin(f * juce::MathConstants<double>::halfPi);
        for (int s = 0; s < kNumStops; ++s)
        {
            if (!stops[(size_t)s])
                continue;
            bool haveLo = false, haveHi = false;
            for (auto &v : voices)
                if (v.active && v.held && !v.killing && v.noteId == id && v.stop == s)
                {
                    if (!v.glideOn)
                    {
                        v.glideOn = true;
                        v.glideGain = 1.0f;
                    }
                    v.glideTarget = v.key == keyLo ? wLo : v.key == keyHi ? wHi : 0.0f;
                    haveLo = haveLo || v.key == keyLo;
                    haveHi = haveHi || v.key == keyHi;
                    if (v.glideTarget <= 0.0f && v.glideGain < 0.002f)
                    {
                        v.killing = true; // (faded out: gone)
                        v.killStep = 1.0f;
                    }
                }
            // a pipe joins in: inside its sound already (past the attack), faded in from silence
            for (const auto &[key, w, have] : {std::tuple<int, float, bool>{keyLo, wLo, haveLo},
                                               std::tuple<int, float, bool>{keyHi, wHi, haveHi}})
            {
                if (have || w < 0.01f)
                    continue;
                // the pipe that sounds loudest now: the newcomer starts in phase with it (two pipes at the same
                // pitch would otherwise cancel each other where their waves are opposite)
                const Voice *ref = nullptr;
                for (const auto &v : voices)
                    if (v.active && v.held && !v.killing && v.noteId == id && v.stop == s &&
                        (ref == nullptr || v.glideGain > ref->glideGain))
                        ref = &v;
                const int refIndex = ref != nullptr ? (int)(ref - voices.data()) : -1;
                startVoice(s, key, -1, id);
                for (auto &v : voices)
                    if (v.active && v.held && v.noteId == id && v.stop == s && v.key == key && !v.glideOn)
                    {
                        const Pipe &pipe = *v.pipe;
                        const double from = v.looping ? (double)pipe.loopStart : (double)juce::jmin(v.length - 1, pipe.attackEnd);
                        v.pos = refIndex >= 0 && &voices[(size_t)refIndex] != &v ? alignedStart(voices[(size_t)refIndex], v, from) : from;
                        v.chLeft = 0;
                        v.glideOn = true;
                        v.glideGain = 0.0f;
                        v.glideTarget = w;
                    }
            }
        }
    }
    juce::ignoreUnused(p);
}

int OrganEngine::pipeForFreeNote(int id, const EngineParams &p) const noexcept
{
    if (notesNow == nullptr || id < 0 || id >= NoteTable::kSize ||
        !notesNow->mapped[(size_t)tableIndex(id)])
        return -1;
    const float hz = notesNow->hz[(size_t)tableIndex(id)];
    if (!(hz > 1.0f))
        return -1;
    const int midi = id & 127;
    const int key = keyIndexForMidi(midi);
    if (notesNow == &keyboardTable && key >= 0)
        return juce::jlimit(0, kNumKeys - 1, p.tuning.source[static_cast<std::size_t>(key)]);
    // For a chromatic gap or external tuning, use the nearest pipe.
    int k = 0;
    float best = 1.0e9f;
    for (int i = 0; i < kNumKeys; ++i)
    {
        const float distance = std::abs(std::log2(hz / slotHz[static_cast<std::size_t>(i)]));
        if (distance < best)
        {
            best = distance;
            k = i;
        }
    }
    const bool extended =
        p.extendedRange && midi >= kExtendedLowestMidiNote && midi <= kExtendedHighestMidiNote;
    return best > 2.0f && !extended ? -1 : k;
}

void OrganEngine::noteOnFree(const juce::MidiMessage &m, const EngineParams &p)
{
    const int id = (juce::jlimit(1, 16, m.getChannel()) - 1) * 128 + m.getNoteNumber();
    const int k = pipeForFreeNote(id, p);
    if (k < 0)
        return;
    auto &fn = freeNotes[(size_t)id];
    if (fn.held)
        keyUp(fn.key, p, id); // struck again without a note-off
    fn.held = true;
    fn.sustained = false;
    fn.key = k;
    ++keyNoteCount[(size_t)k];
    keyDown(k, m.getFloatVelocity(), p, id, p.chanStopsOn ? chanStopMask(m.getChannel(), p) : (uint8_t)0xFF);
}

void OrganEngine::noteOffFree(const juce::MidiMessage &m, const EngineParams &p)
{
    const int id = (juce::jlimit(1, 16, m.getChannel()) - 1) * 128 + m.getNoteNumber();
    auto &fn = freeNotes[(size_t)id];
    if (!fn.held)
        return;
    if (sustainPedal)
    {
        fn.sustained = true;
        return;
    }
    keyUp(fn.key, p, id);
}

void OrganEngine::releaseAllKeys(const EngineParams &p)
{
    for (auto &v : modalVoices)
        if (v.on && v.held)
        {
            v.held = v.pedal = false;
            modalDamp(v, p);
        }
    for (int id = 0; id < NoteTable::kSize; ++id)
        if (freeNotes[(size_t)id].held)
            keyUp(freeNotes[(size_t)id].key, p, id);
    for (int k = 0; k < kNumKeys; ++k)
    {
        keySustained[(size_t)k] = false;
        if (keyHeld[(size_t)k])
            keyUp(k, p);
        keyNoteCount[(size_t)k] = 0;
    }
}

OrganEngine::NoiseVoice *OrganEngine::playNoise(const std::vector<NoiseSample> &pool, float gain,
                                                const float *gains, int &lastIndex, float send,
                                                float tone)
{
    if (pool.empty() || gain <= 0.0001f)
        return nullptr;
    int idx = (int)(rng.uni() * (float)pool.size());
    if (pool.size() > 1 && idx == lastIndex)
        idx = (idx + 1) % (int)pool.size();
    idx = juce::jlimit(0, (int)pool.size() - 1, idx);
    lastIndex = idx;
    const double rate = 0.97 + 0.06 * rng.uni(); // tiny variation per click
    const float g = gain * pool[(size_t)idx].level * (0.85f + 0.3f * rng.uni());
    return startNoise(*pool[(size_t)idx].sample, g, rate, gains, {consoleAzNow, consoleElNow, 2.0f},
                      noiseRoomW.data(), send, tone); // reflections: from the console
}

OrganEngine::NoiseVoice *OrganEngine::startNoise(const Sample &s, float gain, double rate, const float *gains,
                                                 Pos where, const float *sendW, float send, float tone)
{
    NoiseVoice *nv = nullptr;
    for (auto &n : noise)
        if (!n.active)
        {
            nv = &n;
            break;
        }
    if (nv == nullptr)
        nv = &noise[(size_t)(rng.next() % noise.size())];
    if (nv->active)
        releaseSlot(nv->erSlot);
    nv->active = true;
    nv->where = where;
    nv->erSlot = roomOnNow ? allocSlot(-1, (int)(nv - noise.data())) : -1;
    nv->data = s.data.data();
    nv->length = s.size();
    nv->pos = 0.0;
    nv->rate = s.sampleRate / sr * rate;
    nv->gain = gain;
    nv->send = send;
    nv->lp = 0.0f;
    nv->lpA = juce::jlimit(0.02f, 1.0f, tone);
    nv->azVel = 0.0f;
    nv->resN = 0;
    nv->resTail = 0;
    std::copy(gains, gains + kMaxAmbiChannels, nv->g.begin());
    std::copy(sendW, sendW + kMaxRoomSends, nv->sendW.begin());
    return nv;
}

void OrganEngine::keyClick(const std::vector<NoiseSample> &pool, float gain, int key, float velocity,
                           const EngineParams &p, int &lastIndex)
{
    if (pool.empty() || gain <= 0.0001f)
        return;
    // the pipes this key opens: each in its direction, as loud as its distance makes it (the same click from
    // all of them - the encodings summed, one voice); its reflections from their middle
    std::array<float, kMaxAmbiChannels> pipes{}, tmp{};
    float mx = 0.0f, my = 0.0f, mz = 0.0f, md = 0.0f;
    int n = 0;
    for (int s = 0; s < kNumStops; ++s)
    {
        if (!p.stopOn[(size_t)s])
            continue;
        Pos q = currentPosition(s, key, p);
        q.dist = juce::jlimit(kMinDist, kMaxDist, q.dist);
        gainsFor(q, tmp.data());
        const float dg = distanceGain(q.dist, p.distAmount);
        for (int c = 0; c < kMaxAmbiChannels; ++c)
            pipes[(size_t)c] += tmp[(size_t)c] * dg;
        const float a = juce::degreesToRadians(q.az), e = juce::degreesToRadians(q.el);
        mx += -std::sin(a) * std::cos(e);
        my += std::cos(a) * std::cos(e);
        mz += std::sin(e);
        md += q.dist;
        ++n;
    }
    const float atPipes = n > 0 ? juce::jlimit(0.0f, 1.0f, p.clickBlend) : 0.0f;

    // one sample and one speed for both parts (the same click, heard from both places)
    int idx = (int)(rng.uni() * (float)pool.size());
    if (pool.size() > 1 && idx == lastIndex)
        idx = (idx + 1) % (int)pool.size();
    idx = juce::jlimit(0, (int)pool.size() - 1, idx);
    lastIndex = idx;
    const double rate = 0.97 + 0.06 * rng.uni();
    const float g = gain * pool[(size_t)idx].level * (0.85f + 0.3f * rng.uni());
    const auto &smp = *pool[(size_t)idx].sample;
    const float tone = clickTone(velocity);

    if (atPipes < 0.9999f)
    {
        std::array<float, kMaxAmbiChannels> console{};
        gainsFor({p.consoleAz, p.consoleEl}, console.data());
        if (auto *nv = startNoise(smp, g * (1.0f - atPipes), rate, console.data(), {consoleAzNow, consoleElNow, 2.0f},
                                  noiseRoomW.data(), 0.5f, tone))
            setupResonators(*nv, key, velocity, p);
    }
    if (atPipes > 0.0001f)
    {
        for (auto &x : pipes)
            x /= (float)n;
        const float h = std::sqrt(mx * mx + my * my);
        const Pos mid{h > 1.0e-6f ? juce::radiansToDegrees(std::atan2(-mx, my)) : 0.0f,
                      juce::radiansToDegrees(std::atan2(mz, juce::jmax(1.0e-6f, h))),
                      juce::jlimit(kMinDist, kMaxDist, md / (float)n)};
        std::array<float, kMaxRoomSends> w{};
        roomWeights(mid.az, w.data());
        if (auto *nv = startNoise(smp, g * atPipes, rate, pipes.data(), mid, w.data(), 0.5f, tone))
            setupResonators(*nv, key, velocity, p);
    }
}

/** resonated clicks: the click rings the harmonics of the pressed key (in the current tuning) */
void OrganEngine::setupResonators(NoiseVoice &nv, int key, float velocity,
                                  const EngineParams &p) noexcept
{
    if (p.resClick <= 0.0001f || library == nullptr)
        return;
    // the key's pitch at 8': the Praestant pipe of this key (or the nominal pitch), moved by the
    // tuning
    const auto &pp = library->pipes[0][(size_t)juce::jlimit(0, kNumKeys - 1, key)];
    double hz = pp.valid ? (pp.measuredHz > 0.0 ? pp.measuredHz : pp.nominalHz) : 0.0;
    if (hz <= 0.0)
        hz = kA4 *
             std::pow(2.0, ((double)kPhysKeys[(size_t)juce::jlimit(0, kNumKeys - 1, key)] - 69.0) /
                               12.0);
    hz *= std::exp2((p.tuning.cents[(size_t)juce::jlimit(0, kNumKeys - 1, key)] + p.pitchCents) /
                    1200.0);
    const float decay = juce::jlimit(0.02f, 4.0f, p.resDecay);
    int n = 0;
    for (int h = 1; h <= 6 && n < 6; ++h)
    {
        const double f = hz * h;
        if (f > 0.45 * sr)
            break;
        const double tau = decay / std::sqrt((double)h); // the upper harmonics die sooner
        const double r = std::exp(-1.0 / (tau * sr));
        const double w = juce::MathConstants<double>::twoPi * f / sr;
        nv.rb1[(size_t)n] = (float)(2.0 * r * std::cos(w));
        nv.rb2[(size_t)n] = (float)(-r * r);
        // peak gain of a two-pole resonator ~ 1 / (1 - r): normalised, then tilted by brightness
        const float tilt =
            std::pow((float)h, -1.6f * (1.0f - juce::jlimit(0.0f, 1.0f, p.resBright)));
        nv.rg[(size_t)n] = (float)((1.0 - r) * 0.5) * tilt * 6.0f;
        nv.ry1[(size_t)n] = nv.ry2[(size_t)n] = 0.0f;
        ++n;
    }
    nv.resN = n;
    nv.resMix =
        juce::jlimit(0.0f, 1.0f, p.resClick) * (0.6f + 0.4f * juce::jlimit(0.0f, 1.0f, velocity));
    nv.resTail = (int)(decay * 6.0 * sr);
}

void OrganEngine::keyDown(int key, float velocity, const EngineParams &p, int noteId, uint8_t stopMask)
{
    keyArpNote[(size_t)key] = lastArpNote = pendingArpNote; // ("Arpeggio Ton": the step that struck it)
    pendingArpNote = 0.0f;
    keyHeld[(size_t)key] = true;
    keySustained[(size_t)key] = false;
    globalTrig = true;
    ++spaceAttacks; // (the Raumglitch on attacks)
    lastKeyPos = (float)key / (float)(kNumKeys - 1) * 2.0f - 1.0f;
    lastRandom = rng.bi();
    lastVelocity = juce::jlimit(0.0f, 1.0f, velocity);
    keyVelocity[(size_t)key] = lastVelocity;
    keyClock[(size_t)key] = lastKeyClock = p.noteClock; // (Verlauf: the lanes per note start here)
    lastDownKey = key;
    lastDownNote = noteId;
    laneKeyDown(key, noteId, lastVelocity);

    // click: part at the console, part at the pipes (Klick ins Anschlagen)
    if (library != nullptr)
    {
        // velocity: a light touch gives a quieter and duller click
        const float v = juce::jlimit(0.0f, 1.0f, velocity);
        keyVelocity[(size_t)key] = v;
        const bool modal = p.clickSource == 1 && !library->modelClicksDown.empty();
        keyClick(modal ? library->modelClicksDown
                       : (library->clicksDown.empty() ? library->clicksOther : library->clicksDown),
                 p.clickLevel * clickCurve(v) * 1.6f, key, v, p, lastDown);
    }

    // effects: own sounds, ticks running to the pipes
    if (p.fx.custLevel > 0.0001f && rng.uni() < p.fx.custDown)
        customSounds(key, velocity, p);
    trackerPath(key, velocity, p);
    const bool wait = p.fx.pathWait && p.fx.pathLevel > 0.0001f && p.fx.pathTime > 0.005f;

    // notes to single pipes: only one stop sounds this note (the others still let an old one on
    // this key go)
    const int only = p.noteSpread > 0 ? spreadStopFor(key, p) : -2;
    keySpreadStop[(size_t)key] = only;
    // the stop arpeggio: the first key of a chord starts it on its first step; a key added later joins
    // the stops it is on now (also in free tuning: every note of the chord follows the steps)
    const bool arp = p.stopArp > 0;
    if (arp)
    {
        bool others = false;
        for (int k = 0; k < kNumKeys; ++k)
            others = others || (k != key && (keyHeld[(size_t)k] || keySustained[(size_t)k]));
        // (a chord let go only for a moment - the note arpeggio between its steps - goes on)
        if (!arpChord || (!others && arpIdle >= p.stopArpHold))
        {
            arpChord = true;
            arpBeats = 0.0;
            arpStepNow = 0;
            arpShuffle();
            arpIn = arpSetFor(0, p);
            arpEnter.fill(arpCyclePos(0, p));
            arpShownStep = 0;
            if (p.stopArpStyle == 1)
                for (int s = 0; s < kNumStops; ++s)
                {
                    // (by wind: every pulled stop sounds, the ones not in the first step without wind)
                    arpWindStop[(size_t)s] = arpIn[(size_t)s] ? 1.0f : 0.0f;
                    arpVoiced[(size_t)s] = p.stopOn[(size_t)s];
                }
        }
    }
    const bool windArp = arp && p.stopArpStyle == 1;
    for (int s = 0; s < kNumStops; ++s)
        if (p.stopOn[(size_t)s] && !laneOwns(s, p))
        {
            if (!((stopMask >> s) & 1))
                continue; // ("Kanalregister": not a stop of this note's channel)
            releaseStopKey(s, key, noteId);
            if (arp && !windArp ? !(arpIn[(size_t)s] || (only >= 0 && s == only)) : (only != -2 && s != only))
                continue;
            if (wait)
            {
                Scheduled e;
                e.voice = true;
                e.stop = s;
                e.key = key;
                e.noteId = noteId;
                e.delay = (int)(p.fx.pathTime * sr);
                schedule(e);
            }
            else
                startVoice(s, key, -1, noteId);
        }
}

double OrganEngine::arpStepBeats(int rate) noexcept
{
    static const double beats[13]{4.0,       2.0,       1.0,       0.5,   0.25,   4.0 / 3.0,  2.0 / 3.0,
                                  1.0 / 3.0, 1.0 / 6.0, 0.125, 0.0625, 1.0 / 12.0, 1.0 / 24.0};
    return beats[juce::jlimit(0, 12, rate)];
}

/** where a step of the stop arpeggio lies in its cycle, -1 (the first step) .. towards +1 (the steps spread
    evenly, so a full turn of a direction puts the last step one step before the first) */
float OrganEngine::arpCyclePos(int step, const EngineParams &p) const noexcept
{
    int n = 0;
    for (int s = 0; s < kNumStops; ++s)
        n += p.stopOn[(size_t)s] ? 1 : 0;
    n = juce::jmax(1, n);
    step = juce::jmax(0, step);
    int period = n, i = step % n;
    switch (p.stopArp)
    {
    case 1: // building up: the step stays on the last
        i = juce::jmin(step, n - 1);
        break;
    case 2:
        period = juce::jmax(1, 2 * n - 2);
        i = step % period;
        break;
    case 5:
        period = juce::jlimit(1, EngineParams::kArpGridSteps, p.stopArpLen);
        i = step % period;
        break;
    default:
        break;
    }
    return 2.0f * (float)i / (float)period - 1.0f;
}

uint32_t OrganEngine::stopsHeldNow() const noexcept
{
    uint32_t m = 0;
    for (const auto &v : voices)
        if (v.active && v.held && v.previewRemain < 0)
            m |= 1u << v.stop;
    return m;
}

void OrganEngine::arpShuffle() noexcept
{
    for (auto &r : arpRank)
        r = rng.uni();
}

/** the stops the arpeggio's step sounds: the pulled ones in its order, so many of them as the step says */
std::array<bool, kNumStops> OrganEngine::arpSetFor(int step, const EngineParams &p) const noexcept
{
    std::array<int, kNumStops> list{};
    std::array<float, kNumStops> ord{};
    int n = 0;
    for (int slot = 0; slot < kNumStops; ++slot)
    {
        const int s = kDisplayOrder[(size_t)slot];
        if (!p.stopOn[(size_t)s])
            continue;
        // (the order: the console's, the lowest stop first or last by its pitch in feet - a stopped Gedackt
        //  sounds 8' -, at random; stops of one pitch as on the console)
        static const float feet[kNumStops]{8.0f, 8.0f, 4.0f, 2.0f, 2.6667f, 1.3333f, 8.0f, 16.0f};
        const float ft = feet[(size_t)s] + 0.001f * (float)slot * (p.stopArpOrder == 1 ? -1.0f : 1.0f);
        ord[(size_t)n] = p.stopArpOrder == 1 ? -ft : p.stopArpOrder == 2 ? ft : p.stopArpOrder == 3 ? arpRank[(size_t)s] : (float)slot;
        list[(size_t)n++] = s;
    }
    std::array<bool, kNumStops> in{};
    if (n == 0)
        return in;
    // (a stable sort of a handful)
    for (int i = 1; i < n; ++i)
        for (int j = i; j > 0 && ord[(size_t)j] < ord[(size_t)j - 1]; --j)
        {
            std::swap(ord[(size_t)j], ord[(size_t)j - 1]);
            std::swap(list[(size_t)j], list[(size_t)j - 1]);
        }
    step = juce::jmax(0, step);
    int count = 1, from = 0;
    switch (p.stopArp)
    {
    case 1: // building up, and staying full
        count = juce::jmin(step + 1, n);
        break;
    case 2: // up and down: 1, 2 .. n .. 2, 1, 2 ..
    {
        const int period = juce::jmax(1, 2 * n - 2), j = step % period;
        count = j < n ? j + 1 : 2 * n - 1 - j;
        break;
    }
    case 3: // building up, and from the first one again
        count = step % n + 1;
        break;
    case 5: // the grid: the stops each step has drawn (the pulled ones among them)
    {
        const auto cells = p.stopArpGrid[(size_t)(step % juce::jlimit(1, EngineParams::kArpGridSteps, p.stopArpLen))];
        for (int s = 0; s < kNumStops; ++s)
            in[(size_t)s] = p.stopOn[(size_t)s] && ((cells >> s) & 1u) != 0u;
        return in;
    }
    default: // one stop at a time, walking through them
        from = step % n;
        break;
    }
    for (int i = from; i < from + count && i < n; ++i)
        in[(size_t)list[(size_t)i]] = true;
    return in;
}

/** the stop arpeggio, every slice: the held chord moves on to the next step at the tempo; the stops that
    come in start on every held key, those that leave let go */
void OrganEngine::stepStopArp(const EngineParams &p, double seconds) noexcept
{
    bool anyHeld = false;
    for (int k = 0; k < kNumKeys && !anyHeld; ++k)
        anyHeld = keyHeld[(size_t)k] || keySustained[(size_t)k];
    arpIdle = anyHeld ? 0.0 : arpIdle + seconds;
    const bool windArp = p.stopArp > 0 && p.stopArpStyle == 1;
    // by wind: each stop's wind glides to where the step wants it (reaching ~95 % within the wind time); else
    // (and when the chord ends) back to its full wind
    auto windFollow = [&]
    {
        const float k = 1.0f - std::exp(-(float)seconds / juce::jmax(0.001f, p.stopArpWindTime / 3.0f));
        for (int s = 0; s < kNumStops; ++s)
        {
            const float target = windArp && arpChord && !laneOwns(s, p) ? (arpIn[(size_t)s] ? 1.0f : 0.0f) : 1.0f;
            auto &w = arpWindStop[(size_t)s];
            w += k * (target - w);
            if (std::abs(target - w) < 1.0e-5f)
                w = target;
        }
    };
    if (p.stopArp <= 0 || (!anyHeld && (!arpChord || arpIdle >= p.stopArpHold)))
    {
        arpChord = false;
        arpStepNow = -1;
        arpShownStep = -1;
        windFollow();
        return;
    }
    if (!arpChord)
    {
        // (switched on while a chord is held: it starts from here)
        arpChord = true;
        arpBeats = 0.0;
        arpShuffle();
        for (int s = 0; s < kNumStops; ++s)
        {
            arpIn[(size_t)s] = p.stopOn[(size_t)s];
            arpVoiced[(size_t)s] = p.stopOn[(size_t)s]; // (the held keys sound on all of them already)
        }
        arpEnter.fill(arpCyclePos(0, p));
    }
    const int step = (int)std::floor(arpBeats / arpStepBeats(p.stopArpRate) + 1.0e-9);
    arpBeats += seconds * juce::jmax(1.0, p.bpm) / 60.0;
    arpStepNow = step;
    arpShownStep = step;
    const auto want = arpSetFor(step, p); // (every slice: a stop pulled or pushed in joins at once)
    for (int s = 0; s < kNumStops; ++s)
    {
        if (laneOwns(s, p))
            continue;
        if (want[(size_t)s] == arpIn[(size_t)s])
            continue;
        arpIn[(size_t)s] = want[(size_t)s];
        if (want[(size_t)s])
            arpEnter[(size_t)s] = arpCyclePos(step, p); // ("Arpeggio Register": the step it came in on)
        if (windArp)
        {
            // by wind: the pipes keep sounding (the wind comes and goes, windFollow); only a stop that has
            // not sounded with this chord yet (pulled since) starts on the held keys
            if (!p.stopOn[(size_t)s])
                arpVoiced[(size_t)s] = false;
            else if (want[(size_t)s] && !arpVoiced[(size_t)s])
            {
                arpVoiced[(size_t)s] = true;
                arpWindStop[(size_t)s] = 0.0f; // (it breathes in)
                if (freeMode)
                {
                    for (int id = 0; id < NoteTable::kSize; ++id)
                    {
                        const auto &fn = freeNotes[(size_t)id];
                        if (fn.held && fn.key >= 0 && keySpreadStop[(size_t)fn.key] != s && stopPlays(s, fn.key, id, p))
                        {
                            releaseStopKey(s, fn.key, id); // (switched to wind during the chord: no pipe twice)
                            startVoice(s, fn.key, -1, id);
                        }
                    }
                }
                else
                    for (int k = 0; k < kNumKeys; ++k)
                        if ((keyHeld[(size_t)k] || keySustained[(size_t)k]) && keySpreadStop[(size_t)k] != s &&
                            stopPlays(s, k, -1, p))
                        {
                            releaseStopKey(s, k);
                            startVoice(s, k);
                        }
            }
            continue;
        }
        if (freeMode)
        {
            // free tuning: every held note sounds on its own pipe at its own pitch
            for (int id = 0; id < NoteTable::kSize; ++id)
            {
                const auto &fn = freeNotes[(size_t)id];
                if (!fn.held || fn.key < 0 || keySpreadStop[(size_t)fn.key] == s || !stopPlays(s, fn.key, id, p))
                    continue;
                releaseStopKey(s, fn.key, id);
                if (want[(size_t)s] && p.stopOn[(size_t)s])
                    startVoice(s, fn.key, -1, id);
            }
            continue;
        }
        for (int k = 0; k < kNumKeys; ++k)
        {
            if (!(keyHeld[(size_t)k] || keySustained[(size_t)k]) || keySpreadStop[(size_t)k] == s || !stopPlays(s, k, -1, p))
                continue; // (a note's own stop of "Toene verteilen" sounds throughout)
            if (want[(size_t)s] && p.stopOn[(size_t)s])
            {
                releaseStopKey(s, k);
                startVoice(s, k);
            }
            else
                releaseStopKey(s, k);
        }
    }
    windFollow();
}

int OrganEngine::spreadStopFor(int key, const EngineParams &p) noexcept
{
    // the pulled stops in the order of the console (left to right); a muted pipe on this key is
    // skipped
    std::array<int, kNumStops> list{};
    int n = 0;
    for (int slot = 0; slot < kNumStops; ++slot)
    {
        const int s = kDisplayOrder[(size_t)slot];
        if (p.stopOn[(size_t)s] && !muted[(size_t)s][(size_t)key].load())
            list[(size_t)n++] = s;
    }
    if (n == 0)
        return -1;
    int idx = 0;
    if (p.noteSpread == 1)
        idx = (int)(spreadCounter++ % (uint32_t)n); // in turn
    else if (p.noteSpread == 2)
    {
        // by position: the lowest of the held notes on the first stop, the next one up on the
        // second ...
        int rank = 0;
        for (int k = 0; k < key; ++k)
            rank += keyHeld[(size_t)k] ? 1 : 0;
        idx = rank % n;
    }
    else
    {
        idx = (int)(rng.next() % (uint32_t)n); // at random (not twice the same)
        if (n > 1 && list[(size_t)idx] == lastSpreadStop)
            idx = (idx + 1) % n;
    }
    lastSpreadStop = list[(size_t)idx];
    return list[(size_t)idx];
}

void OrganEngine::keyUp(int key, const EngineParams &p, int noteId)
{
    if (noteId >= 0)
    {
        // free tuning: this note lets go; the pipe stays "held" while other notes still sound on it
        auto &fn = freeNotes[(size_t)noteId];
        if (!fn.held)
            return;
        fn.held = false;
        fn.sustained = false;
        keyNoteCount[(size_t)key] = juce::jmax(0, keyNoteCount[(size_t)key] - 1);
        keyHeld[(size_t)key] = keyNoteCount[(size_t)key] > 0;
    }
    else
    {
        if (!keyHeld[(size_t)key])
            return;
        keyHeld[(size_t)key] = false;
    }
    laneKeyUp(key, noteId);
    if (library != nullptr)
    {
        // the key comes up about as hard as it went down; placed like the key-down click (the pallet
        // closing under the pipes, the key at the console)
        const float v = keyVelocity[(size_t)key];
        const bool modal = p.clickSource == 1 && !library->modelClicksUp.empty();
        keyClick(modal ? library->modelClicksUp
                       : (library->clicksUp.empty() ? library->clicksOther : library->clicksUp),
                 p.releaseClick * clickCurve(v) * 1.6f, key, v, p, lastUp);
    }
    if (p.fx.custLevel > 0.0001f && rng.uni() < p.fx.custUp)
        customSounds(key, 0.8f * keyVelocity[(size_t)key], p);
    for (auto &v : voices)
        if (v.active && v.held && v.lane == 0 && (v.key == key || (v.glideOn && noteId >= 0)) && v.previewRemain < 0 &&
            (noteId < 0 || v.noteId == noteId))
        {
            if (p.freeze)
                freezeVoice(v); // freeze: the pipe keeps sounding as a grain cloud
            else
                releaseVoice(v);
        }
}

void OrganEngine::handleMidi(const juce::MidiMessage &m, const EngineParams &p)
{
    const int ch = juce::jlimit(1, 16, m.getChannel());
    // Glocken: on every MIDI note (also where the organ has no pipe), before the pipes' own handling
    if (m.isNoteOn() && p.modal.on)
        modalNoteOn(m, p);
    else if (m.isNoteOff())
        modalNoteOff((ch - 1) * 128 + m.getNoteNumber(), p);
    else if (m.isAllNotesOff() || m.isAllSoundOff())
        for (auto &v : modalVoices)
            if (v.on)
            {
                v.held = v.pedal = false;
                if (m.isAllSoundOff())
                {
                    v.on = false;
                    releaseSlot(v.src.erSlot);
                }
                else
                    modalDamp(v, p);
            }
    if (m.isNoteOn())
    {
        noteOnVel.store(m.getFloatVelocity(), std::memory_order_relaxed);
        noteOnCount.fetch_add(1, std::memory_order_relaxed);
        notePress[(size_t)((ch - 1) * 128 + m.getNoteNumber())] =
            0.0f; // (a new note starts unpressed)
        // "Gleiten Y (ab Anschlag)": counted from where the finger strikes (MPE sends CC 74 before the note)
        chSlideStart[(size_t)(ch - 1)] = chSlide[(size_t)(ch - 1)];
        lastSlideStart = lastSlide;
        pendingArpNote = arpNoteOn ? arpNoteTable[(size_t)((ch - 1) * 128 + m.getNoteNumber())] : 0.0f;
        {
            // the smoothed expression of this channel starts from the new note's own values (not gliding
            // over from where the last note on the channel left it)
            const size_t c = (size_t)(ch - 1);
            sSlide[c] = chSlide[c];
            sPress[c] = chPress[c];
            sBend[c] = chBend[c];
            sGlideX[c] = p.glideX[c];
            sLastSlide = lastSlide;
            sLastPress = lastPress;
            sLastChanPress = lastChanPress;
        }
        if (notesNow != nullptr)
        {
            noteOnFree(m, p);
            return;
        }
        const int k = keyIndexForMidi(m.getNoteNumber());
        if (k >= 0)
        {
            uint8_t mask = 0xFF;
            if (p.chanStopsOn)
            {
                // "Kanalregister": the key sounds the stops of every channel holding it
                if (!keyHeld[(size_t)k])
                    keyChans[(size_t)k] = 0;
                keyChans[(size_t)k] |= (uint16_t)(1u << (ch - 1));
                keyBlocked[(size_t)k] = (uint8_t)~keyChansMask(k, p);
                mask = chanStopMask(ch, p);
            }
            keyDown(k, m.getFloatVelocity(), p, -1, mask);
        }
    }
    else if (m.isNoteOff())
    {
        if (notesNow != nullptr)
        {
            noteOffFree(m, p);
            return;
        }
        const int k = keyIndexForMidi(m.getNoteNumber());
        if (k < 0)
            return;
        if (p.chanStopsOn && keyHeld[(size_t)k] && keyChans[(size_t)k] != 0)
        {
            // "Kanalregister": another channel still holds the key - only this channel's own stops let go
            const uint16_t bit = (uint16_t)(1u << (ch - 1));
            if ((keyChans[(size_t)k] & bit) == 0)
                return;
            keyChans[(size_t)k] &= (uint16_t)~bit;
            if (keyChans[(size_t)k] != 0)
            {
                const uint8_t rest = keyChansMask(k, p);
                const uint8_t mine = (uint8_t)(chanStopMask(ch, p) & ~rest);
                keyBlocked[(size_t)k] = (uint8_t)~rest;
                if (!sustainPedal)
                    for (int s = 0; s < kNumStops; ++s)
                        if ((mine >> s) & 1)
                            releaseStopKey(s, k);
                return;
            }
        }
        if (sustainPedal)
        {
            keySustained[(size_t)k] = true;
            return;
        }
        keyUp(k, p);
    }
    else if (m.isController() && m.getControllerNumber() == 1)
        modWheel = (float)m.getControllerValue() / 127.0f;
    else if (m.isController() && m.getControllerNumber() == 74)
    {
        chSlide[(size_t)(ch - 1)] = lastSlide = (float)m.getControllerValue() / 127.0f;
    }
    else if (m.isPitchWheel())
    {
        const float b = juce::jlimit(-1.0f, 1.0f, (float)(m.getPitchWheelValue() - 8192) / 8191.0f);
        chBend[(size_t)(ch - 1)] = b;
        if (!mpeNow || ch == 1)
            pitchWheel = b; // MPE: note channels bend their own notes, channel 1 is the wheel
    }
    else if (m.isChannelPressure())
    {
        chPress[(size_t)(ch - 1)] = lastPress = lastChanPress =
            (float)m.getChannelPressureValue() / 127.0f;
    }
    else if (m.isAftertouch())
    {
        const float a = (float)m.getAfterTouchValue() / 127.0f;
        notePress[(size_t)((ch - 1) * 128 + m.getNoteNumber())] = lastPress = a;
        const int k = keyIndexForMidi(m.getNoteNumber());
        if (k >= 0)
            keyPress[(size_t)k] = a;
    }
    else if (m.isSustainPedalOn())
        sustainPedal = true;
    else if (m.isSustainPedalOff())
    {
        sustainPedal = false;
        for (int k = 0; k < kNumKeys; ++k)
            if (keySustained[(size_t)k])
            {
                keySustained[(size_t)k] = false;
                keyUp(k, p);
            }
        for (int id = 0; id < NoteTable::kSize; ++id)
            if (freeNotes[(size_t)id].held && freeNotes[(size_t)id].sustained)
                keyUp(freeNotes[(size_t)id].key, p, id);
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
    {
        for (int id = 0; id < NoteTable::kSize; ++id)
            if (freeNotes[(size_t)id].held)
                keyUp(freeNotes[(size_t)id].key, p, id);
        for (int k = 0; k < kNumKeys; ++k)
            if (keyHeld[(size_t)k])
                keyUp(k, p);
        if (m.isAllSoundOff())
            for (auto &v : voices)
                if (v.active)
                {
                    v.killing = true;
                }
    }
}

// ---------------------------------------------------------------------------
void OrganEngine::renderRange(juce::AudioBuffer<float> &out, int start, int end, int blockLen,
                              const EngineParams &p)
{
    const int n = end - start;
    if (n <= 0)
        return;
    // (Verfall / Windschwankung per pipe: see the voice loop - they can be modulated pipe by pipe)
    // Windunruhe: the wind supply shakes – shared by all pipes (same wind chest)
    const float turbLin = juce::jlimit(0.0f, 1.0f, p.windUnrest);
    const float turb = turbLin * turbLin;
    const float turbCents = 190.0f * turb, turbAmp = 0.75f * turb;
    const double dt = 1.0 / sr;
    const float twoPiOverSr = (float)(juce::MathConstants<double>::twoPi / sr);
    const float freezeStep = (float)(1.0 / (0.15 * sr));
    const float glideCoef = (float)(1.0 - std::exp(-1.0 / (0.015 * sr)));
    // (per-pipe coefficients that only depend on the sample rate: once per slice, not per pipe)
    const float attLpA = 1.0f - std::exp(-twoPiOverSr * 2500.0f);
    const float efA = 1.0f - std::exp(-1.0f / (0.0007f * (float)sr)),
                efR = 1.0f - std::exp(-1.0f / (0.006f * (float)sr));
    const float esA = 1.0f - std::exp(-1.0f / (0.025f * (float)sr)),
                esR = 1.0f - std::exp(-1.0f / (0.12f * (float)sr));
    // (the tremulant: the global one, plus each stop's own amount on top - "Pfeife" tab)
    const float tremGlobal = p.tremOn ? p.tremDepth : 0.0f;
    bool anyStopTrem = false;
    for (float x : p.stopTrem)
        anyStopTrem = anyStopTrem || x > 0.0001f;
    const bool tremRuns = p.tremOn || anyStopTrem;

    // shared curves for this range (one value per 16 samples): wind gusts and tremulant
    const int steps = n / 16 + 2;
    if ((int)gust.size() < steps)
    {
        gust.assign((size_t)steps, 0.0f);
        trem.assign((size_t)steps, 0.0f);
    }
    for (int j = 0; j < steps; ++j)
    {
        gust[(size_t)j] =
            turb > 0.0f ? smoothNoise(gustPhase + j * 16.0 * dt * (0.5 + 6.0 * turb), 4242u) : 0.0f;
        // a tremulant is a periodic interruption of the wind: slightly asymmetric wave
        const double tp =
            juce::MathConstants<double>::twoPi * (tremPhase + j * 16.0 * dt * p.tremRate);
        trem[(size_t)j] =
            tremRuns ? (float)(std::sin(tp) + 0.25 * std::sin(2.0 * tp + 0.7)) / 1.2f : 0.0f;
    }
    gustPhase += n * dt * (0.5 + 6.0 * turb);
    tremPhase = std::fmod(tremPhase + n * dt * p.tremRate, 1.0);

    const float inv = 1.0f / (float)blockLen;
    float *const *outs = out.getArrayOfWritePointers();

#if JUCE_INTEL
    // the samples every pipe will read in this slice, asked for from memory before the first pipe
    // is computed: they arrive while the others are (a pipe would otherwise wait for its own)
    for (const auto &v : voices)
    {
        if (!v.active || v.data == nullptr || v.frozen)
            continue;
        const int i0 = juce::jmax(0, (int)v.pos - 1);
        const int i1 = juce::jmin(v.length - 1, (int)(v.pos + v.baseRate * 1.25 * (double)n) + 3);
        for (int k = i0; k <= i1; k += 16)
            _mm_prefetch((const char *)(v.data + k), _MM_HINT_T0);
        _mm_prefetch((const char *)(v.data + i1), _MM_HINT_T0);
    }
#endif

    renderWaveguides(n);
    for (auto &v : voices)
    {
        if (!v.active)
            continue;
        const float *d = v.data;
        const int len = v.length;
        const Pipe &pipe = *v.pipe;
        const int loopLen = pipe.loopEnd - pipe.loopStart;
        float *buf = scratch.data();
        bool finished = false;
        // (the shared bellows and this pipe's pallet let only part of the stop's wind through)
        if (supplyP < 1.0f || v.supplyW < 1.0f)
        {
            // the wind supply as this pipe gets it: each pipe needs a little more or less pressure to
            // speak (the big ones a little more) and gets the change a little late by its own way
            // through the trunks - close together: the pipes give up only slightly one after another
            const uint32_t h = (uint32_t)(v.stop * 7919 + v.key * 131 + 77);
            const double hz = pipe.measuredHz > 0.0 ? pipe.measuredHz : juce::jmax(16.0, pipe.nominalHz);
            const float bass = juce::jlimit(0.0f, 1.0f, (float)std::log2(523.0 / hz) / 5.0f);
            const float lo = 0.12f + 0.03f * hash01(h) + 0.04f * bass;
            const float hi = lo + 0.4f + 0.06f * hash01(h * 2654435761u + 1u);
            const float t = juce::jlimit(0.0f, 1.0f, (supplyP - lo) / (hi - lo));
            const float target = t * t * (3.0f - 2.0f * t);
            if (v.supplyW < 0.0f)
                v.supplyW = target;
            else
            {
                const float tau = 0.1f + 0.3f * hash01(h * 40503u + 7u) + 0.1f * bass;
                v.supplyW += (1.0f - std::exp(-(float)(n * dt) / tau)) * (target - v.supplyW);
                if (target >= 1.0f && v.supplyW > 0.9995f)
                    v.supplyW = 1.0f;
                else if (target <= 0.0f && v.supplyW < 1.0e-6f)
                    v.supplyW = 0.0f;
            }
        }
        const float windTarget = juce::jlimit(0.0f, 1.0f, p.stopWind[(size_t)v.stop] + v.pmWind) *
                                 juce::jmin(1.0f, bellowsP) * v.palWind * v.supplyW *
                                 arpWindStop[(size_t)v.stop]; // (the stop arpeggio by wind)
        // Verschleiss: a worn pipe crumbles, wavers and goes out of tune
        const float wr =
            p.live.wear > 0.0001f ? juce::jlimit(0.0f, 1.0f, v.wearNow * p.live.wear) : 0.0f;
        // Verfall and Windschwankung of this pipe (the global settings, plus its own modulation)
        DegradeParams degV = p.deg;
        degV.amount = juce::jlimit(0.0f, 1.0f, p.deg.amount + v.pmDeg);
        degV.wobble = juce::jlimit(0.0f, 1.0f, p.deg.wobble + v.pmWob);
        if (v.pmNew && (v.pmx[tgtDegGrain] != 0.0f || v.pmx[tgtDegBits] != 0.0f ||
                        v.pmx[tgtDegRate] != 0.0f || v.pmx[tgtDegDrops] != 0.0f))
        {
            degV.grain = juce::jlimit(0.0f, 1.0f, p.deg.grain + v.pmx[tgtDegGrain]);
            degV.bits = juce::jlimit(3.0f, 16.0f, p.deg.bits + 13.0f * v.pmx[tgtDegBits]);
            degV.rateHz = juce::jlimit(
                600.0f, 48000.0f,
                p.deg.rateHz * std::exp2(6.0f * juce::jlimit(-2.0f, 2.0f, v.pmx[tgtDegRate])));
            degV.dropouts = juce::jlimit(0.0f, 1.0f, p.deg.dropouts + v.pmx[tgtDegDrops]);
            degV.prepareBlock(sr);
        }
        const float wobAmt = juce::jlimit(0.0f, 1.0f, degV.amount * degV.wobble + 0.45f * wr * wr);
        if (wr > 0.0f)
            degV.amount = juce::jlimit(0.0f, 1.0f, (p.deg.perPipe ? degV.amount : 0.0f) + wr);
        const bool perPipeDeg = (p.deg.perPipe || wr > 0.0f) && degV.amount > 0.0001f;
        // "Windschwankung" gets disproportionately wilder towards 100 %
        const float wobCents = 30.0f * wobAmt + 320.0f * wobAmt * wobAmt * wobAmt * wobAmt;
        const float wobLevel = 0.3f * wobAmt + 0.6f * wobAmt * wobAmt * wobAmt * wobAmt;
        const float wobSpeed = 1.0f + 5.0f * wobAmt * wobAmt * wobAmt;
        double tuneCents = v.lenCents + (v.noteId >= 0 ? v.noteCents : p.tuning.cents[(size_t)v.key]) +
                           p.pitchCents + p.detune * v.detuneRnd + v.pureC +
                           38.0f * wr * wr * v.wearSign * (0.4f + 0.6f * std::abs(v.detuneRnd));
        if (v.noteId < 0)
        {
            // The tuning describes the target relative to its preferred pipe.
            // A held voice may still be playing a pipe from the previous tuning.
            const int targetSource = juce::jlimit(0, kNumKeys - 1, keySource[(size_t)v.key]);
            if (targetSource != v.sourceKey)
                tuneCents += 1200.0 * std::log2(static_cast<double>(slotHz[(size_t)targetSource]) /
                                                slotHz[(size_t)v.sourceKey]);
        }

        const double baseRate = v.baseRate * (p.correctSamplePitch ? pipe.calibrationRatio : 1.0);
        double rate = baseRate;
        float amp = 1.0f;
        // effects: upper partials split off (sent elsewhere), crackle bursts at the pipe
        const bool split = p.fx.partSpread > 0.5f;
        float *bufH = fxScratch.data();
        const float splitA =
            split ? 1.0f -
                        std::exp(-twoPiOverSr * juce::jmin(0.45f * (float)sr,
                                                           (float)juce::jmax(20.0, pipe.nominalHz) *
                                                               p.fx.partSplit))
                  : 1.0f;
        // crackle and tremulant: the global amount plus this stop's own ("Pfeife" tab)
        const float crkLevel =
            juce::jlimit(0.0f, 1.0f, p.fx.crackLevel + p.stopCrack[(size_t)v.stop] + v.pmCrk);
        const float tremD = juce::jlimit(0.0f, 2.0f, tremGlobal + p.stopTrem[(size_t)v.stop]);
        const float tremCents = 16.0f * tremD, tremAmp = 0.32f * tremD;
        const bool crackle = crkLevel > 0.0001f && v.crkEnv > 0.001f;
        const float crkDecay =
            std::exp(-1.0f / juce::jmax(1.0f, p.fx.crackLen * 0.001f * (float)sr));
        const float crkMean = (float)sr / juce::jmax(0.05f, p.fx.crackRate);
        const float crkGain = 0.25f * crkLevel * v.crkEnv;
        // (only where it is asked for: "Ventil" alone no longer brings the mouth tones of the
        // unstable model with it - in "klassisch" a half-open pallet is quieter, flatter, duller)
        const bool chaosModel = p.windModel == 1;
        // ---- the sound of this pipe: Ansprache, Abriss, upper partials; glitches
        const PipeSoundParams ps = pipeSndFor(p.pipeSnd[(size_t)v.stop], v);
        // Hybrid: the attack is the analysis' tone plus a chiff made from its fitted bands (Ansprache
        // drives that chiff: -1 none .. 0 as recorded .. +1 four times), handing over to the recording
        // over 20 ms about 120 ms after the measured attack end
        const PipeModel *pm =
            p.pipeSource[(size_t)v.stop] > 0 && pipe.model != nullptr ? pipe.model.get() : nullptr;
        // Modell: the built pipe's output replaces the recording (its attack is its own)
        const float *wgOut = v.wgSlot >= 0 && wgBank != nullptr && n <= WaveguideBank::kMaxBlock
                                 ? wgBank->output(v.wgSlot)
                                 : nullptr;
        const bool pmAtt = pm != nullptr && wgOut == nullptr && v.pos < (double)pm->toneEnd;
        const float pmChG =
            pm != nullptr ? v.mChG * (ps.attGain >= 0.0f ? 1.0f + 3.0f * ps.attGain : 1.0f + ps.attGain)
                          : 0.0f;
        const bool attOn = ps.attOn();
        const int attA = pipe.onset, attB = juce::jmax(pipe.onset + 16, pipe.attackEnd);
        const double attInv = 1.0 / (double)(attB - attA);
        const float attBoost = ps.attGain > 0.0f ? 3.0f * ps.attGain : 0.0f,
                    attCut = ps.attGain < 0.0f ? -ps.attGain : 0.0f;
        const float attSharpG = 3.0f * ps.attSharp;
        const bool chOn = v.chLeft > 0 || v.chAge >= 0;
        const bool hiOn = ps.hiOn();
        // a 2nd-order high-pass (state variable, Butterworth): the layer above hiFreq; out = x +
        // (gain - 1) * layer
        const float hiG0 = hiOn ? (float)std::tan(juce::MathConstants<double>::pi *
                                                  juce::jlimit(200.0, 0.45 * sr, (double)ps.hiFreq) /
                                                  sr)
                                : 0.0f;
        const float hiK = 1.41421356f, hiA1 = 1.0f / (1.0f + hiG0 * (hiG0 + hiK)),
                    hiA2 = hiG0 * hiA1, hiA3 = hiG0 * hiA2;
        const float hiGT = juce::Decibels::decibelsToGain(ps.hiGain);
        if (!v.pmNew || v.hiGSm < 0.0f)
            v.hiGSm = hiGT;
        float hiG = v.hiGSm;
        const float airInvT =
            v.pmNew ? juce::jlimit(0.0f, 1.0f, p.airInvert + v.pmx[tgtAirInvert]) : p.airInvert;
        if (!v.pmNew || v.airInvSm < 0.0f)
            v.airInvSm = airInvT;
        float airInv = v.airInvSm;
        if (v.puffPending)
        {
            // Abriss: a puff of air, shaped by the register and the pitch; as hard as the key was
            // struck
            v.puffPending = false;
            static constexpr float kPuffMult[kNumStops]{4.0f, 2.5f, 4.0f, 4.5f,
                                                        6.0f, 8.0f, 3.0f, 3.0f};
            const double hz =
                pipe.measuredHz > 0.0 ? pipe.measuredHz : juce::jmax(30.0, pipe.nominalHz);
            const float fc = juce::jlimit(250.0f, 12000.0f, (float)hz * kPuffMult[(size_t)v.stop]);
            const float tau = juce::jlimit(0.008f, 0.09f, 0.04f * std::sqrt(130.0f / (float)hz));
            const double w = juce::MathConstants<double>::twoPi * fc / sr,
                         r = std::exp(-juce::MathConstants<double>::pi * fc / (1.4 * sr));
            v.pb1 = (float)(2.0 * r * std::cos(w));
            v.pb2 = (float)(-r * r);
            v.pLpA = 1.0f - std::exp(-twoPiOverSr * juce::jmin(0.45f * (float)sr, 2.5f * fc));
            v.puffDec = std::exp(-1.0f / (tau * (float)sr));
            const float vel = keyVelocity[(size_t)v.key];
            v.puffAmp = ps.puff * clickCurve(vel) * 0.9f *
                        juce::Decibels::decibelsToGain(juce::jlimit(-60.0f, 0.0f, pipe.levelDb)) *
                        (1.0f - (float)r);
            v.puffEnv = 1.0f;
            // Hybrid: the release's own spectrum, as strong as the measured puff (half in dB)
            v.mPuff = pm != nullptr;
            if (pm != nullptr)
                v.puffAmp = ps.puff * clickCurve(vel) * 0.9f *
                            juce::Decibels::decibelsToGain(juce::jlimit(-60.0f, 0.0f, pipe.levelDb)) *
                            0.45f * pm->puffGain;
        }
        const bool puffOn = v.puffEnv > 1.0e-4f;
        const GlitchParams gl = glitchFor(p.glitch, v);
        const bool glOn = gl.on();
        const int xfEff = gl.splice > 0.0f
                              ? juce::jmax(1, (int)((float)v.loopXf * (1.0f - gl.splice)))
                              : v.loopXf;
        // control rate: every 16 samples
        auto control = [&](const int i)
        {
            {
                if (v.pmNew)
                {
                    // modulated upper-partial level and air inversion glide (about 4 ms) instead of
                    // stepping per block
                    v.hiGSm += 0.08f * (hiGT - v.hiGSm);
                    hiG = v.hiGSm;
                    v.airInvSm += 0.08f * (airInvT - v.airInvSm);
                    airInv = v.airInvSm;
                }
                // stop wind: a half-drawn stop starves the pipe – quieter, flatter, unsteady,
                // duller
                if (v.windSm < 0.0f)
                    v.windSm = windTarget;
                v.windSm += 0.03f * (windTarget - v.windSm);
                const float w = v.windSm, lack = 1.0f - w;
                double cents = tuneCents - 75.0f * lack * std::sqrt(lack);
                float a = std::pow(w, 1.6f);
                if (lack > 0.001f)
                {
                    v.breath.advance(dt * 16.0 * (1.0 + 3.0 * lack));
                    const float br = v.breath.value();
                    cents += 35.0f * lack * lack * br;
                    a *= 1.0f + 0.4f * lack * br;
                }
                v.lpA =
                    w > 0.995f ? 1.0f : 1.0f - std::exp(-twoPiOverSr * (250.0f + 16000.0f * w * w));

                if (wobAmt > 0.0001f)
                {
                    v.wobble.advance(dt * 16.0 * wobSpeed);
                    const float wv = v.wobble.value();
                    cents += wobCents * wv;
                    a *= juce::jmax(0.0f, 1.0f + wobLevel * wv);
                }
                if (turb > 0.0f)
                {
                    const float g = gust[(size_t)(i >> 4)];
                    cents += turbCents * g;
                    a *= juce::jmax(0.05f, 1.0f + turbAmp * g);
                }
                if (tremCents > 0.0f)
                {
                    const float t = trem[(size_t)(i >> 4)];
                    cents += tremCents * t;
                    a *= 1.0f + tremAmp * t;
                }
                v.dop += 0.08f * (v.dopTarget - v.dop);
                cents += v.modCents0 + (v.modCents1 - v.modCents0) * (float)(start + i) * inv;
                if (mpeNow)
                {
                    v.bendSm += 0.2f * (voiceBendTarget(v) - v.bendSm);
                    cents += v.bendSm;
                }
                rate = baseRate * std::exp2(cents / 1200.0f) * v.dop;
                if (chaosModel)
                {
                    // wind model 2: the starving pipe's edge tone (steady at steady wind, lower and
                    // quieter as it falls)
                    const double hz = pipe.measuredHz > 0.0 ? pipe.measuredHz : pipe.nominalHz;
                    v.chaos.control(w, (float)(hz * rate / v.baseRate), v.stop == 1, v.stop == 6,
                                    v.held || v.frozen, (float)sr);
                    a *= v.chaos.toneGain();
                }
                amp = a;
            }
        };

        // the common case - a plain sounding pipe, none of the effects below at work in this
        // slice - in a loop of its own: the same arithmetic in the same order (bit for bit), but
        // with its state in registers and none of the other branches in the way
        const bool plain = !v.frozen && !v.relXfade && v.splLeft <= 0 && !glOn &&
                           gl.splice <= 0.0f && !attOn && ps.attIso <= 0.0f && !chOn && !pmAtt && wgOut == nullptr &&
                           !hiOn && !puffOn && !split && !crackle &&
                           (v.previewRemain <= 0 || v.previewRemain > n);
        if (plain)
        {
            double pos = v.pos;
            float lp = v.lp, lpAir = v.lpAir;
            const float airA = v.airA;
            float lpA = v.lpA;
            const bool looping = v.looping, killing = v.killing, glideOn = v.glideOn;
            const int xfStart = pipe.loopEnd - xfEff, loopEnd = pipe.loopEnd;
            int done = n;
            for (int i = 0; i < n; ++i)
            {
                if ((i & 15) == 0)
                {
                    control(i);
                    lpA = v.lpA;
                }
                float x;
                if (looping && pos >= xfStart)
                {
                    const float t = (float)((pos - xfStart) / xfEff);
                    x = (1.0f - t) * readSample(d, len, pos) + t * readSample(d, len, pos - loopLen);
                }
                else
                    x = readSample(d, len, pos);
                pos += rate;
                if (looping && pos >= loopEnd)
                    pos -= loopLen;
                if (killing)
                {
                    v.killGain -= v.killStep;
                    if (v.killGain <= 0.0f)
                    {
                        finished = true;
                        x = 0.0f;
                    }
                    x *= juce::jmax(0.0f, v.killGain);
                }
                if (glideOn)
                {
                    v.glideGain += glideCoef * (v.glideTarget - v.glideGain);
                    x *= v.glideGain;
                }

                lp += lpA * (x - lp);
                lpAir += airA * (lp - lpAir);
                x = (airInv > 0.0f ? lpAir + 2.0f * airInv * (lp - lpAir) : lpAir) * amp;
                if (v.nbG != 0.0f || v.nbGs != 0.0f)
                {
                    v.nbGs += v.nbGlide * (v.nbG - v.nbGs);
                    if (v.nbG == 0.0f && std::abs(v.nbGs) < 1.0e-5f)
                        v.nbGs = 0.0f;
                    v.nbLp += v.nbA * (x - v.nbLp);
                    x += v.nbGs * v.nbLp;
                }
                if (chaosModel && !v.chaos.idle)
                {
                    v.chAir += airA * (kChaosLevel * v.chaos.sample() - v.chAir);
                    x += v.chAir * (killing ? juce::jmax(0.0f, v.killGain) : 1.0f);
                }
                if (perPipeDeg)
                {
                    const auto f = v.deg.frame(degV, sr);
                    x = DegradeState::process(x, v.held1, v.env, f, degV);
                }
                buf[i] = x;
                if (pos >= len - 2 || finished)
                {
                    finished = true;
                    done = i + 1;
                    for (int j = i + 1; j < n; ++j)
                    {
                        buf[j] = 0.0f;
                        bufH[j] = 0.0f;
                    }
                    break;
                }
            }
            // (a timed note that ends later than this slice: counted down for the samples played)
            if (v.previewRemain > 0)
                v.previewRemain -= done;
            v.pos = pos;
            v.lp = lp;
            v.lpAir = lpAir;
        }
        else
        for (int i = 0; i < n; ++i)
        {
            if ((i & 15) == 0)
                control(i);

            float x = 0.0f;
            if (!v.frozen || v.freezeMix < 1.0f)
            {
                if (v.looping && v.pos >= pipe.loopEnd - xfEff)
                {
                    const float t = (float)((v.pos - (pipe.loopEnd - xfEff)) / xfEff);
                    x = (1.0f - t) * readSample(d, len, v.pos) +
                        t * readSample(d, len, v.pos - loopLen);
                }
                else
                    x = readSample(d, len, v.pos);
                if (pmAtt && v.pos < (double)pm->toneEnd)
                {
                    const auto &td = pm->attackTone->data;
                    float t = readSample(td.data(), (int)td.size(), v.pos);
                    const double ci = v.pos - (double)pipe.onset;
                    if (ci >= 0.0 && ci < (double)pm->chiff.size() - 2.0)
                    {
                        float c = readSample(pm->chiff.data(), (int)pm->chiff.size(), ci);
                        v.mChLp += attLpA * (c - v.mChLp);
                        c += attSharpG * (c - v.mChLp); // (Ansprache Schärfe: on the chiff alone)
                        t += pmChG * c;
                    }
                    const double h =
                        (v.pos - (double)(pm->toneEnd - PipeModel::kHandOver)) / (double)PipeModel::kHandOver;
                    x = h <= 0.0 ? t : t + (x - t) * (float)h;
                }
                if (wgOut != nullptr)
                    x = wgOut[i];

                bool jumped = false;
                if (v.relXfade)
                {
                    const float g = (float)v.relCount / (float)v.relLen;
                    x = x * (1.0f - g) + readSample(d, len, v.relPos) * g;
                    v.relPos += rate;
                    if (++v.relCount >= v.relLen)
                    {
                        // crossfade done: continue from the release reader, no more looping
                        v.relXfade = false;
                        v.looping = false;
                        v.pos = v.relPos;
                        jumped = true;
                    }
                }
                if (!jumped)
                {
                    v.pos += rate;
                    if (v.looping && v.pos >= pipe.loopEnd)
                    {
                        v.pos -= loopLen;
                        if (gl.splice > 0.0f)
                            v.splLeft = (int)(0.012 * sr); // a tape splice: a tick and a short dip
                    }
                }
                if (v.splLeft > 0)
                {
                    const int total = (int)(0.012 * sr), age = total - v.splLeft--;
                    const float tick = age < (int)(0.0025 * sr)
                                           ? std::exp(-(float)age / (0.0006f * (float)sr))
                                           : 0.0f;
                    const float level =
                        juce::Decibels::decibelsToGain(juce::jlimit(-60.0f, 0.0f, pipe.levelDb));
                    x = x * (1.0f - 0.85f * gl.splice * (1.0f - (float)age / (float)total)) +
                        gl.splice * 1.5f * level * tick * v.grainRng.bi();
                }
                if (glOn && !v.relXfade)
                {
                    // glitch: stutter - a short slice of the pipe repeats a few times (hard jumps
                    // back)
                    if (v.stCount > 0)
                    {
                        if (++v.stAcc >= v.stLen)
                        {
                            v.stAcc = 0;
                            v.pos = v.stStart;
                            --v.stCount;
                        }
                    }
                    else if (gl.stutter > 0.0f && --v.glTimer <= 0)
                    {
                        const float u = juce::jmax(1.0e-4f, v.grainRng.uni());
                        v.glTimer = 1 + (int)(-std::log(u) * (float)sr /
                                              juce::jmax(0.02f, 2.5f * gl.stutter * gl.stutter));
                        v.stStart = v.pos;
                        v.stLen = (int)((0.02f + 0.13f * v.grainRng.uni()) * (float)sr);
                        v.stCount = 1 + (int)(v.grainRng.uni() * 5.0f);
                        v.stAcc = 0;
                    }
                }
                if (attOn && v.pos < attB + 0.05 * kSampleFileRate)
                {
                    // Ansprache: e = 1 at the onset, falling to 0 at the end of the measured attack
                    const double u = (v.pos - attA) * attInv;
                    const float e =
                        u <= 0.0
                            ? 1.0f
                            : (u >= 1.0 ? 0.0f
                                        : 0.5f + 0.5f * (float)std::cos(
                                                            juce::MathConstants<double>::pi * u));
                    if (pm != nullptr)
                        x *= 1.0f - attCut * e; // (Hybrid: the boost and the sharpening are the chiff's)
                    else
                    {
                        v.attLp += attLpA * (x - v.attLp);
                        x += attSharpG * e * (x - v.attLp);
                        x *= (1.0f + attBoost * e) * (1.0f - attCut * e);
                    }
                }
                if (ps.attIso > 0.0f)
                {
                    const double u = (v.pos - attA) * attInv;
                    const float e =
                        u <= 0.0
                            ? 1.0f
                            : (u >= 1.0 ? 0.0f
                                        : 0.5f + 0.5f * (float)std::cos(
                                                            juce::MathConstants<double>::pi * u));
                    x *= 1.0f - ps.attIso * (1.0f - e);
                }
                if (chOn)
                {
                    // the chiff once more, and again: a short burst (each repeat a little quieter)
                    if (v.chAge < 0 && v.chLeft > 0 && --v.chWait <= 0)
                    {
                        v.chAge = 0;
                        v.chPos = attA;
                        --v.chLeft;
                        ++v.chCount;
                    }
                    if (v.chAge >= 0)
                    {
                        const int lenOut = juce::jmax(16, (int)((double)v.chLen / rate));
                        const float w = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi *
                                                               (float)v.chAge / (float)lenOut);
                        x += readSample(d, len, v.chPos) * w * std::pow(0.82f, (float)v.chCount) *
                             (1.0f + attBoost);
                        v.chPos += rate;
                        if (++v.chAge >= lenOut)
                        {
                            v.chAge = -1;
                            v.chWait = (int)((0.55f + 0.4f * v.grainRng.uni()) * (float)lenOut);
                        }
                    }
                }
            }
            if (v.frozen)
            {
                const float gs = grainSample(v, rate, p.freezeSmear);
                if (v.freezeMix < 1.0f)
                    v.freezeMix = juce::jmin(1.0f, v.freezeMix + freezeStep);
                x = x * (1.0f - v.freezeMix) + gs * v.freezeMix;
            }

            if (v.killing)
            {
                v.killGain -= v.killStep;
                if (v.killGain <= 0.0f)
                {
                    finished = true;
                    x = 0.0f;
                }
                x *= juce::jmax(0.0f, v.killGain);
            }
            if (v.glideOn)
            {
                // Gleiten ueber Pfeifen: fade towards this pipe's share (about 15 ms)
                v.glideGain += glideCoef * (v.glideTarget - v.glideGain);
                x *= v.glideGain;
            }

            v.lp += v.lpA * (x - v.lp);
            v.lpAir += v.airA * (v.lp - v.lpAir);
            // air inversion: the highs the distance took away given back (0.5) or more (1)
            x = (airInv > 0.0f ? v.lpAir + 2.0f * airInv * (v.lp - v.lpAir) : v.lpAir) * amp;
            if (v.nbG != 0.0f || v.nbGs != 0.0f)
            {
                // Tiefe: a near pipe's bass
                v.nbGs += v.nbGlide * (v.nbG - v.nbGs);
                if (v.nbG == 0.0f && std::abs(v.nbGs) < 1.0e-5f)
                    v.nbGs = 0.0f;
                v.nbLp += v.nbA * (x - v.nbLp);
                x += v.nbGs * v.nbLp;
            }
            if (chaosModel && !v.chaos.idle)
            {
                v.chAir += v.airA * (kChaosLevel * v.chaos.sample() - v.chAir);
                x += v.chAir * (v.killing ? juce::jmax(0.0f, v.killGain) : 1.0f);
            }

            if (perPipeDeg)
            {
                const auto f = v.deg.frame(degV, sr);
                x = DegradeState::process(x, v.held1, v.env, f, degV);
            }

            if (hiOn)
            {
                // upper partials as their own layer: gain, and a transient shaper (fast / slow
                // envelope)
                const float v3 = x - v.hiS2, v1 = hiA1 * v.hiS1 + hiA2 * v3,
                            v2 = v.hiS2 + hiA2 * v.hiS1 + hiA3 * v3;
                v.hiS1 = 2.0f * v1 - v.hiS1;
                v.hiS2 = 2.0f * v2 - v.hiS2;
                const float h = x - hiK * v1 - v2, ah = std::abs(h);
                v.hiEf += (ah > v.hiEf ? efA : efR) * (ah - v.hiEf);
                v.hiEs += (ah > v.hiEs ? esA : esR) * (ah - v.hiEs);
                const float tg =
                    ps.hiShape != 0.0f
                        ? juce::jlimit(
                              0.2f, 5.0f,
                              std::pow((v.hiEf + 1.0e-7f) / (v.hiEs + 1.0e-7f), 1.5f * ps.hiShape))
                        : 1.0f;
                x += h * (hiG * tg - 1.0f);
            }
            if (glOn && gl.clip > 0.0f)
            {
                // glitch: a short burst of hard clipping
                if (v.clipLeft > 0)
                {
                    --v.clipLeft;
                    const float lim = 0.02f;
                    x = juce::jlimit(-lim, lim, x * v.clipDrive) * (1.5f / std::sqrt(v.clipDrive));
                }
                else if (--v.clipTimer <= 0)
                {
                    const float u = juce::jmax(1.0e-4f, v.grainRng.uni());
                    v.clipTimer = 1 + (int)(-std::log(u) * (float)sr /
                                            juce::jmax(0.02f, 3.0f * gl.clip * gl.clip));
                    v.clipLeft = (int)((0.008f + 0.07f * v.grainRng.uni()) * (float)sr);
                    v.clipDrive = 4.0f + 30.0f * gl.clip * v.grainRng.uni();
                }
            }
            if (puffOn)
            {
                // Abriss: band-passed noise with a fast decay, at the pipe
                float y;
                if (v.mPuff && pm != nullptr)
                {
                    const int np = (int)pm->puff.size();
                    y = pm->puff[(size_t)((int)v.mPuffPos % np)];
                    v.mPuffPos += rate;
                    if (v.mPuffPos >= (double)np)
                        v.mPuffPos -= (double)np;
                }
                else
                {
                    const float nz = v.grainRng.bi();
                    v.pLp += v.pLpA * (nz - v.pLp);
                    y = v.pLp + v.pb1 * v.py1 + v.pb2 * v.py2;
                    v.py2 = v.py1;
                    v.py1 = y;
                }
                x += v.puffAmp * v.puffEnv * y * (v.killing ? juce::jmax(0.0f, v.killGain) : 1.0f);
                v.puffEnv *= v.puffDec;
            }
            if (split)
            {
                v.partLp += splitA * (x - v.partLp);
                bufH[i] = x - v.partLp;
                x = v.partLp;
            }
            if (crackle)
            {
                if (--v.crkCount <= 0)
                {
                    const float u = juce::jmax(1.0e-4f, v.grainRng.uni());
                    v.crkCount = 1 + (int)(-std::log(u) * crkMean);
                    const float r = v.grainRng.uni();
                    v.crkAmp = 0.2f + 0.8f * r * r;
                }
                if (v.crkAmp > 1.0e-4f)
                {
                    x += crkGain * v.crkAmp * v.grainRng.bi();
                    v.crkAmp *= crkDecay;
                }
            }

            buf[i] = x;

            if (v.previewRemain > 0 && --v.previewRemain == 0)
                releaseVoice(v);
            if (!v.frozen && v.pos >= len - 2)
            {
                finished = true;
                for (int j = i + 1; j < n; ++j)
                {
                    buf[j] = 0.0f;
                    bufH[j] = 0.0f;
                }
                break;
            }
            if (finished)
            {
                for (int j = i + 1; j < n; ++j)
                {
                    buf[j] = 0.0f;
                    bufH[j] = 0.0f;
                }
                break;
            }
        }

        if (ps.hauch > 0.0f && !finished)
            addHauch(v, pipe, ps, pm, buf, n, rate);
        v.wgRate = rate;

        float *bufRamp = scratchRamp.data();
        if (v.hard)
        {
            // hard jumps: constant gains between the jumps, switched at the exact sample (audible
            // clicks at high speed)
            const double ph0 = phasePrev[(size_t)v.stop], dph = phaseNow[(size_t)v.stop] - ph0;
            const double off = jumpOffset((uint32_t)(v.stop * 101 + v.key * 7 + 1));
            std::array<float, kMaxAmbiChannels> g{}, gh{};
            int i = start;
            while (i < end)
            {
                const double phI = ph0 + dph * (double)i / (double)blockLen;
                const double cell = std::floor(phI + off);
                int j = end;
                if (dph > 1.0e-12)
                    j = (int)std::ceil((cell + 1.0 - off - ph0) * (double)blockLen / dph);
                else if (dph < -1.0e-12)
                    j = (int)std::floor((cell - off - ph0) * (double)blockLen / dph) + 1;
                j = juce::jlimit(i + 1, end, j);
                hardJumpGains(v, p, cell + 0.5 - off, g.data(), split ? gh.data() : nullptr);
                mixInto(outs, i, usedChannels, buf + (i - start), nullptr, g.data(), nullptr,
                        j - i);
                if (split)
                    mixInto(outs, i, usedChannels, bufH + (i - start), nullptr, gh.data(), nullptr,
                            j - i);
                i = j;
            }
            if (split)
                juce::FloatVectorOperations::add(buf, bufH, n);
            for (int k2 = 0; k2 < n; ++k2)
                bufRamp[k2] = buf[k2] * (float)k2;
            if (v.dif1 != 0.0f && (int)difBus.size() >= end)
            {
                juce::FloatVectorOperations::addWithMultiply(difBus.data() + start, buf, v.dif1, n);
                difUsed = true;
            }
            for (int k = 0; k < kDirDif; ++k)
                if (v.dd1[(size_t)k] != 0.0f && (int)ddBus[(size_t)k].size() >= end)
                {
                    juce::FloatVectorOperations::addWithMultiply(ddBus[(size_t)k].data() + start, buf,
                                                                 v.dd1[(size_t)k], n);
                    ddUsed[(size_t)k] = true;
                }
        }
        else
        {
            // add to the output with the gain ramp of this block:
            // o += buf * (ga + d*i)  ==  o += ga*buf + d*(buf*i)   (two vectorised passes per
            // channel)
            for (int i = 0; i < n; ++i)
                bufRamp[i] = buf[i] * (float)i;
            // out of sight: the direct sound through its own low-pass (the room sends below keep
            // 'buf')
            float *dirBuf = buf;
            float *dirRamp = bufRamp;
            // (its strength glides over ~30 ms: switched on or off at once the duller signal would
            // jump to the clear one)
            const float hA0 = v.hidAc,
                        hA1 = hA0 +
                              (v.hidA - hA0) * (1.0f - std::exp(-(float)n / (0.03f * (float)sr)));
            v.hidAc = hA1 > 0.9995f && v.hidA >= 1.0f ? 1.0f : hA1;
            if ((hA0 < 1.0f || v.hidAc < 1.0f) && (int)hidBuf.size() >= 2 * n)
            {
                dirBuf = hidBuf.data();
                dirRamp = hidBuf.data() + hidBuf.size() / 2;
                float s = v.hidLp;
                const float da = (v.hidAc - hA0) / (float)juce::jmax(1, n);
                for (int i = 0; i < n; ++i)
                {
                    const float a = hA0 + da * (float)(i + 1);
                    s += a * (buf[i] - s);
                    dirBuf[i] = s;
                    dirRamp[i] = s * (float)i;
                }
                v.hidLp = s;
            }
            else if (n > 0)
                v.hidLp = buf[n - 1]; // (follows, so hiding starts without a click)
            float ga[kMaxAmbiChannels], dg[kMaxAmbiChannels];
            for (int c = 0; c < usedChannels; ++c)
            {
                const float a = v.g0[(size_t)c], b = v.g1[(size_t)c];
                ga[c] = a + (b - a) * (float)start * inv;
                dg[c] = (b - a) * inv;
            }
            mixInto(outs, start, usedChannels, dirBuf, dirRamp, ga, dg, n);
            // (wide: the comb taps at the corners of the spot)
            mixWide(v, outs, start, n, inv, dirBuf);
            // Ausdehnung: the part that surrounds the listener, into the diffuse field (and the part
            // that stays near the pipe, into the directional fields)
            auto toDiffuse = [&](const float *x, const float *xr)
            {
                if ((v.dif0 != 0.0f || v.dif1 != 0.0f) && (int)difBus.size() >= end)
                {
                    const float da = v.dif0 + (v.dif1 - v.dif0) * (float)start * inv,
                                dd = (v.dif1 - v.dif0) * inv;
                    float *db = difBus.data() + start;
                    for (int i = 0; i < n; ++i)
                        db[i] += da * x[i] + dd * xr[i];
                    difUsed = true;
                }
                for (int k = 0; k < kDirDif; ++k)
                {
                    const float a0 = v.dd0[(size_t)k], a1 = v.dd1[(size_t)k];
                    if ((a0 == 0.0f && a1 == 0.0f) || (int)ddBus[(size_t)k].size() < end)
                        continue;
                    const float da = a0 + (a1 - a0) * (float)start * inv, dd = (a1 - a0) * inv;
                    float *db = ddBus[(size_t)k].data() + start;
                    for (int i = 0; i < n; ++i)
                        db[i] += da * x[i] + dd * xr[i];
                    ddUsed[(size_t)k] = true;
                }
            };
            toDiffuse(dirBuf, dirRamp);
            if (v.near.q0.gL + v.near.q0.gR + v.near.q1.gL + v.near.q1.gR > 1.0e-7f &&
                (int)nearL.size() >= start + n)
            {
                // Fluestern: the same signal straight to the two ears
                auto &N = v.near;
                const auto &a = N.q0, &b = N.q1;
                float *nl = nearL.data() + start, *nr = nearR.data() + start;
                const float aLow = 1.0f - std::exp(-twoPiOverSr * 180.0f);
                for (int i = 0; i < n; ++i)
                {
                    const float t = (float)(start + i + 1) * inv;
                    N.lp += aLow * (dirBuf[i] - N.lp);
                    N.hist[(size_t)N.w] = dirBuf[i] + 0.9f * (a.bass + (b.bass - a.bass) * t) * N.lp;
                    auto tap = [&](float d)
                    {
                        const int di = (int)d;
                        const float fr = d - (float)di;
                        return N.hist[(size_t)((N.w - di) & 127)] * (1.0f - fr) +
                               N.hist[(size_t)((N.w - di - 1) & 127)] * fr;
                    };
                    N.sL += (a.aL + (b.aL - a.aL) * t) * (tap(a.dL + (b.dL - a.dL) * t) - N.sL);
                    N.sR += (a.aR + (b.aR - a.aR) * t) * (tap(a.dR + (b.dR - a.dR) * t) - N.sR);
                    nl[i] += (a.gL + (b.gL - a.gL) * t) * N.sL;
                    nr[i] += (a.gR + (b.gR - a.gR) * t) * N.sR;
                    N.w = (N.w + 1) & 127;
                }
                nearUsed = true;
            }
            if (split)
            {
                // upper partials with their own direction; afterwards both parts go to the room
                // together
                float *bufHRamp = fxScratch.data() + maxBlock;
                for (int i = 0; i < n; ++i)
                    bufHRamp[i] = bufH[i] * (float)i;
                for (int c = 0; c < usedChannels; ++c)
                {
                    const float a = v.gh0[(size_t)c], b = v.gh1[(size_t)c];
                    ga[c] = a + (b - a) * (float)start * inv;
                    dg[c] = (b - a) * inv;
                }
                mixInto(outs, start, usedChannels, bufH, bufHRamp, ga, dg, n);
                toDiffuse(bufH, bufHRamp);
                juce::FloatVectorOperations::add(buf, bufH, n);
                juce::FloatVectorOperations::add(bufRamp, bufHRamp, n);
            }
        }
        if (v.cloudRing >= 0 || cloudFor(p.cloud[(size_t)v.stop], v).on())
            cloudWrite(v, buf, nullptr, n, p);
        if (sympBusOn)
            juce::FloatVectorOperations::addWithMultiply(sympBus.data() + start, buf, v.gainLin,
                                                         n); // what the silent pipes hear
        {
            // room sends: plain sum + circular harmonics of the pipe direction (start / end of the
            // slice)
            const double a0 = juce::degreesToRadians((double)v.sendAz0),
                         a1 = juce::degreesToRadians((double)v.sendAz1);
            const double c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
            double cm0 = 1.0, sm0 = 0.0, cm1 = 1.0, sm1 = 0.0; // cos / sin (m * angle), m = 0
            float sendA[kMaxRoomSends], sendD[kMaxRoomSends];
            float *sendDst[kMaxRoomSends];
            for (int k = 0; k < roomSends; ++k)
            {
                float w0 = 1.0f, w1 = 1.0f;
                if (k > 0)
                {
                    if (k % 2 == 1)
                    {
                        // next m: rotate (cos, sin) by the angle
                        const double t0 = cm0 * c0 - sm0 * s0;
                        sm0 = sm0 * c0 + cm0 * s0;
                        cm0 = t0;
                        const double t1 = cm1 * c1 - sm1 * s1;
                        sm1 = sm1 * c1 + cm1 * s1;
                        cm1 = t1;
                        w0 = (float)cm0;
                        w1 = (float)cm1;
                    }
                    else
                    {
                        w0 = (float)sm0;
                        w1 = (float)sm1;
                    }
                }
                const float g0 = v.send0 * w0, g1 = v.send1 * w1;
                sendA[k] = g0 + (g1 - g0) * (float)start * inv;
                sendD[k] = (g1 - g0) * inv;
                sendDst[k] = roomSend[(size_t)k].data() + roomOffset;
            }
            mixInto(sendDst, start, roomSends, buf, bufRamp, sendA, sendD, n, 1.0e-12f);
            // a stop in another simulated room: its late reverb gets the same send
            const int vr = juce::jlimit(0, kNumRooms - 1, p.stopRoom[(size_t)v.stop]);
            if (vr > 0 && roomOnNow)
            {
                const float sa = v.send0 + (v.send1 - v.send0) * (float)start * inv,
                            sd = (v.send1 - v.send0) * inv;
                float *dst = rt[(size_t)vr].send.data() + roomOffset + start;
                if (std::abs(sa) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(dst, buf, sa, n);
                if (std::abs(sd) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(dst, bufRamp, sd, n);
            }
        }
        if (v.erSlot >= 0)
        {
            float *ring = erRing.data() + (size_t)v.erSlot * (size_t)kErRing;
            const uint32_t base = erClock + (uint32_t)start;
            for (int i = 0; i < n; ++i)
                ring[(base + (uint32_t)i) & (kErRing - 1)] += buf[i] * v.cloudDry;
        }
        if (finished)
        {
            v.active = false;
            releaseSlot(v.erSlot);
        }
    }
    renderCloud(outs, start, n);
    renderDiffuse(outs, start, n);
    renderDirDiffuse(outs, start, n);

    // noise one-shots
    for (auto &nv : noise)
    {
        if (!nv.active)
            continue;
        float *buf = scratch.data();
        int m = 0;
        bool ended = false;
        if (nv.resN == 0)
        {
            for (; m < n; ++m)
            {
                if (nv.pos >= nv.length - 2)
                {
                    ended = true;
                    break;
                }
                nv.lp += nv.lpA * (readSample(nv.data, nv.length, nv.pos) - nv.lp);
                buf[m] = nv.lp * nv.gain;
                nv.pos += nv.rate;
            }
        }
        else
        {
            // resonated click: the click excites the key's harmonics, which ring on after it
            const float dry = 1.0f - 0.6f * nv.resMix;
            for (; m < n; ++m)
            {
                float x = 0.0f;
                if (nv.pos < nv.length - 2)
                {
                    nv.lp += nv.lpA * (readSample(nv.data, nv.length, nv.pos) - nv.lp);
                    x = nv.lp * nv.gain;
                    nv.pos += nv.rate;
                }
                else if (--nv.resTail <= 0)
                {
                    ended = true;
                    break;
                }
                float r = 0.0f;
                for (int k = 0; k < nv.resN; ++k)
                {
                    const float y = nv.rg[(size_t)k] * x + nv.rb1[(size_t)k] * nv.ry1[(size_t)k] +
                                    nv.rb2[(size_t)k] * nv.ry2[(size_t)k];
                    nv.ry2[(size_t)k] = nv.ry1[(size_t)k];
                    nv.ry1[(size_t)k] = y;
                    r += y;
                }
                buf[m] = dry * x + nv.resMix * r;
            }
        }
        if (nv.erSlot >= 0)
        {
            float *ring = erRing.data() + (size_t)nv.erSlot * (size_t)kErRing;
            for (int i = 0; i < m; ++i)
                ring[(erClock + (uint32_t)(start + i)) & (kErRing - 1)] += buf[i];
        }
        mixInto(outs, start, usedChannels, buf, nullptr, nv.g.data(), nullptr, m);
        float sendW[kMaxRoomSends], sendZero[kMaxRoomSends]{};
        float *sendDst[kMaxRoomSends];
        for (int k = 0; k < roomSends; ++k)
        {
            sendW[k] = nv.send * nv.sendW[(size_t)k];
            sendDst[k] = roomSend[(size_t)k].data() + roomOffset;
        }
        mixInto(sendDst, start, roomSends, buf, nullptr, sendW, sendZero, m, 0.0f);
        if (ended)
        {
            nv.active = false;
            releaseSlot(nv.erSlot);
        }
    }

    // the motor: omnidirectional (W) in Ambisonics, centre in stereo. A machine beside the pipes: only its
    // own knob, the wind switch and (where set) the gusts of the Windunruhe touch it, no tremulant
    if (library != nullptr && !library->wind.empty())
    {
        const auto &w = *library->wind.front();
        const int wl = w.size();
        const float target = motorGainFor(p.wind) * motorRun; // (the blower runs down when the wind is off)
        if (wl > 4 && (target > 0.0001f || windGain > 0.0001f))
        {
            const double span = (double)(wl - 2), wr = w.sampleRate / sr;
            const int fadeLen = juce::jmax(1, (int)(0.25 * sr));
            const bool round = p.fx.windRound;
            // ringsum: four uncorrelated parts of the recording from four directions (tetrahedron), the
            // blower is all around
            static const float dirs[4][2]{
                {45.0f, 35.0f}, {135.0f, -35.0f}, {-135.0f, 35.0f}, {-45.0f, -35.0f}};
            std::array<std::array<float, kMaxAmbiChannels>, 4> wg{};
            if (round)
                for (int d = 0; d < 4; ++d)
                    gainsFor({dirs[d][0], dirs[d][1], kRefDist}, wg[(size_t)d].data());
            auto wrap = [span](double x) { return x >= span ? x - span : x; };
            for (int i = 0; i < n; ++i)
            {
                windGain += 0.0005f * (target - windGain);
                const float gst = turb > 0.0f ? gust[(size_t)(i >> 4)] : 0.0f;
                const float g = windGain * juce::jmax(0.0f, 1.0f + 1.6f * turb * gst + 1.5f * turb);
                // the wandering playhead: equal power, the two places are uncorrelated
                float ga = 1.0f, gb = 0.0f;
                if (windFadeLeft > 0)
                {
                    const float x = juce::MathConstants<float>::halfPi * (float)windFadeLeft / (float)fadeLen;
                    ga = std::sin(x);
                    gb = std::cos(x);
                }
                auto read = [&](double offset)
                {
                    float x = ga * readSample(w.data.data(), wl, wrap(windPos + offset));
                    if (windFadeLeft > 0)
                        x += gb * readSample(w.data.data(), wl, wrap(windNext + offset));
                    return x;
                };
                if (round)
                {
                    for (int d = 0; d < 4; ++d)
                    {
                        const float x = 0.5f * g * read(0.25 * span * d);
                        for (int c = 0; c < usedChannels; ++c)
                            out.getWritePointer(c)[start + i] += x * wg[(size_t)d][(size_t)c];
                    }
                }
                else if (order == 0)
                {
                    const float x = 0.7071f * g * read(0.0);
                    out.getWritePointer(0)[start + i] += x;
                    if (usedChannels > 1)
                        out.getWritePointer(1)[start + i] += x;
                }
                else
                    out.getWritePointer(0)[start + i] += g * read(0.0);

                windPos = wrap(windPos + wr);
                if (windFadeLeft > 0)
                {
                    windNext = wrap(windNext + wr);
                    if (--windFadeLeft == 0)
                    {
                        windPos = windNext;
                        windHold = (int)((0.5 + 1.0 * windRng.uni()) * sr);
                    }
                }
                else if (--windHold <= 0)
                {
                    // (never right beside where it is: that would sound like an echo of itself)
                    windNext = wrap(windPos + span * (0.15 + 0.7 * windRng.uni()));
                    windFadeLeft = fadeLen;
                }
            }
        }
    }
    // difference tones of the sounding pairs ("Differenzt\u00f6ne")
    if (p.ghostLevel > 0.0f || ghostsNow.load() > 0)
        renderGhosts(outs, start, n, inv);
}

/** Ausdehnung: the shared diffuse field. Every channel hears the field through its own sparse
    noise filter (24 taps of +-1 over about 24 ms, decaying): the channels are decorrelated, so the
    sound comes from everywhere at once instead of from inside the head. */
void OrganEngine::renderDiffuse(float *const *outs, int start, int n) noexcept
{
    if (n <= 0 || (!difUsed && difLeft <= 0) || (int)difBus.size() < start + n ||
        (int)difRing.size() < kDifRing)
        return;
    if (difUsed)
        difLeft = difLen + n; // (rings out for the filters' length after the last sound)
    float *db = difBus.data() + start;
    const uint32_t mask = (uint32_t)kDifRing - 1u;
    for (int i = 0; i < n; ++i)
        difRing[(size_t)(((uint32_t)difW + (uint32_t)i) & mask)] = db[i];
    const int K = order == 0 ? juce::jmin(2, usedChannels)
                             : juce::jmin(usedChannels, (order + 1) * (order + 1));
    // (Ambisonics: W keeps the pipe's own signal, see spreadGains - the field is in the directional
    // channels, uncorrelated with it)
    for (int c = order == 0 ? 0 : 1; c < K; ++c)
    {
        // (stereo: both sides as loud as an even field's middle)
        const float cs = order == 0 ? (c == 0 ? 0.70710678f : 0.70710678f * 1.7320508f) : 1.0f;
        float *o = outs[c] + start;
        for (int k = 0; k < kDifTaps; ++k)
        {
            const float g = difGain[(size_t)c][(size_t)k] * cs;
            const uint32_t from = (uint32_t)difW - (uint32_t)difPos[(size_t)c][(size_t)k];
            for (int i = 0; i < n; ++i)
                o[i] += g * difRing[(size_t)((from + (uint32_t)i) & mask)];
        }
    }
    difW = (int)(((uint32_t)difW + (uint32_t)n) & mask);
    std::fill_n(db, n, 0.0f);
    difLeft -= n;
    difUsed = false;
}

/** Ausdehnung, wide: the delayed taps of the two combs with the corners' difference gains. With the
    pipe's own gains (the corners' mean) on x the four parts are  (x +- x(d1) +- x(d2) +- x(d1+d2)) / 4,
    each at its corner: they sum to x (W and the mono sum are untouched) and share its power, every
    frequency leaning to another corner - the ears hear a source with a width, not a blurred point. */
/** Modell: the bank's slots follow their voices (pitch, wind, the pallet), free the ones whose voice
    is gone, and render the block for all of them at once */
void OrganEngine::renderWaveguides(int n) noexcept
{
    if (wgBank == nullptr)
        return;
    for (int s = 0; s < WaveguideBank::kSlots; ++s)
    {
        const int o = wgBank->ownerOf(s);
        if (o < 0)
            continue;
        auto &v = voices[(size_t)o];
        if (!v.active || v.wgSlot != s || v.pipe == nullptr)
        {
            wgBank->stop(s);
            continue;
        }
        const Pipe &pipe = *v.pipe;
        const double hz0 = pipe.measuredHz > 0.0 ? pipe.measuredHz : juce::jmax(30.0, pipe.nominalHz);
        wgBank->set(s, hz0 * v.wgRate * sr / kSampleFileRate, v.windSm < 0.0f ? 1.0f : v.windSm,
                    v.held && !v.killing);
    }
    wgBank->render(n);
}

void OrganEngine::addHauch(Voice &v, const Pipe &pipe, const PipeSoundParams &ps, const PipeModel *pm,
                           float *buf, int n, double rate) noexcept
{
    // the level it aims for this block: the pipe's level, the amount, more with less wind (but
    // none without), more for a soft key and in the attack; the pallet closing ends it in ~35 ms
    const float lack = 1.0f - juce::jlimit(0.0f, 1.0f, v.windSm < 0.0f ? 1.0f : v.windSm);
    const float windF = std::sqrt(1.0f - lack) * (1.0f + 3.0f * lack);
    const float vel = juce::jlimit(0.0f, 1.0f, keyVelocity[(size_t)v.key]);
    const float velF = 1.0f + 0.8f * (1.0f - vel);
    float attF = 1.0f;
    {
        const double a = (double)pipe.onset, b = (double)juce::jmax(pipe.onset + 16, pipe.attackEnd);
        if (v.pos < b)
        {
            const double u = (v.pos - a) / (b - a);
            attF += 1.5f * (u <= 0.0 ? 1.0f : 0.5f + 0.5f * (float)std::cos(juce::MathConstants<double>::pi * u));
        }
    }
    const float bn = (float)n / (float)sr;
    if (v.held && !v.killing)
        v.hzEnv += (1.0f - v.hzEnv) * (1.0f - std::exp(-bn / 0.004f));
    else
        v.hzEnv *= std::exp(-bn / 0.035f);
    const float lvl = juce::Decibels::decibelsToGain(juce::jlimit(-60.0f, 0.0f, pipe.levelDb)) *
                      juce::jlimit(0.0f, 1.0f, ps.hauch) * 0.0355f; // -29 dB
    float g1 = lvl * windF * velF * attF * v.hzEnv;
    if (v.killing)
        g1 *= juce::jmax(0.0f, v.killGain);
    if (g1 < 1.0e-7f && v.hzG < 1.0e-7f)
    {
        v.hzG = 0.0f;
        return;
    }

    // the resonators follow the pitch (anew when it moved by more than half a percent)
    const double hz0 = pipe.measuredHz > 0.0 ? pipe.measuredHz : juce::jmax(30.0, pipe.nominalHz);
    const float f = (float)(hz0 * rate / kSampleFileRate * sr);
    if (std::abs(f - v.hzF) > 0.005f * f)
    {
        v.hzF = f;
        static constexpr float kW[3]{1.0f, 0.7f, 0.45f};
        const float wH = 0.35f;
        float sum = wH * wH;
        for (int k = 0; k < 3; ++k)
        {
            const float fk = f * (float)(k + 1);
            if (fk > 0.45f * (float)sr)
            {
                v.hzN[(size_t)k] = 0.0f;
                v.hzA1[(size_t)k] = v.hzA2[(size_t)k] = v.hzB0[(size_t)k] = 0.0f;
                continue;
            }
            const float bw = 0.1f * fk + 25.0f; // Hz
            const float r = std::exp(-juce::MathConstants<float>::pi * bw / (float)sr);
            v.hzA1[(size_t)k] = 2.0f * r * std::cos(juce::MathConstants<float>::twoPi * fk / (float)sr);
            v.hzA2[(size_t)k] = -r * r;
            v.hzB0[(size_t)k] = 0.5f * (1.0f - r * r); // (peak gain 1)
            // unit power from uniform noise (variance 1/3) through about pi/2 times the bandwidth
            v.hzN[(size_t)k] = kW[k] * std::sqrt(3.0f * (float)sr / (juce::MathConstants<float>::pi * bw));
            sum += kW[k] * kW[k];
        }
        const float fh = juce::jlimit(2500.0f, 0.4f * (float)sr, 5.0f * f),
                    fl = juce::jmin(14000.0f, 0.45f * (float)sr);
        v.hzHpA = std::exp(-juce::MathConstants<float>::twoPi * fh / (float)sr);
        v.hzLpA = 1.0f - std::exp(-juce::MathConstants<float>::twoPi * fl / (float)sr);
        v.hzHN = wH * std::sqrt(3.0f / juce::jmax(0.05f, (fl - fh) / (0.5f * (float)sr)));
        const float norm = 1.0f / std::sqrt(sum);
        for (auto &x : v.hzN)
            x *= norm;
        v.hzHN *= norm;
        const float ph = juce::MathConstants<float>::twoPi * f / (float)sr;
        v.hzRc = std::cos(ph);
        v.hzRs = std::sin(ph);
    }

    float g = v.hzG;
    const float dg = (g1 - g) / (float)n;
    if (pm != nullptr)
    {
        // Hybrid: the breath's own spectrum (a seamless loop made from the analysis, read at the
        // pipe's speed), pulsing at f0 as deep as measured
        const float *a = pm->air.data();
        const int na = (int)pm->air.size();
        const float depth = pm->pulseDepth, rc = v.hzRc, rs = v.hzRs;
        double ap = v.mAirPos;
        float c = v.hzC, s = v.hzS;
        for (int i = 0; i < n; ++i)
        {
            const float c2 = c * rc - s * rs;
            s = s * rc + c * rs;
            c = c2;
            g += dg;
            buf[i] += g * a[(int)ap] * (1.0f + depth * s);
            ap += rate;
            if (ap >= (double)na)
                ap -= (double)na;
        }
        const float m = 1.0f / std::sqrt(juce::jmax(1.0e-12f, c * c + s * s));
        v.hzC = c * m;
        v.hzS = s * m;
        v.hzG = g1;
        v.mAirPos = ap;
        return;
    }
    float x1 = v.hzX1, x2 = v.hzX2, c = v.hzC, s = v.hzS, hpY = v.hzHpY, hpX = v.hzHpX,
          lpY = v.hzLpY;
    std::array<float, 3> y1 = v.hzY1, y2 = v.hzY2;
    const float rc = v.hzRc, rs = v.hzRs, hpA = v.hzHpA, lpA = v.hzLpA, hN = v.hzHN;
    for (int i = 0; i < n; ++i)
    {
        const float nz = v.hzRng.bi();
        float band = 0.0f;
        for (int k = 0; k < 3; ++k)
        {
            const float y = v.hzB0[(size_t)k] * (nz - x2) + v.hzA1[(size_t)k] * y1[(size_t)k] +
                            v.hzA2[(size_t)k] * y2[(size_t)k];
            y2[(size_t)k] = y1[(size_t)k];
            y1[(size_t)k] = y;
            band += v.hzN[(size_t)k] * y;
        }
        x2 = x1;
        x1 = nz;
        // the hiss above the partials: a first-order high-pass, then a gentle low-pass
        hpY = hpA * (hpY + nz - hpX);
        hpX = nz;
        lpY += lpA * (hpY - lpY);
        // the breath pulses a little with the tone (the jet swings at f0; in the recordings the air
        // pulses hardly at all - a depth of about 0.01 - so only a trace)
        const float c2 = c * rc - s * rs;
        s = s * rc + c * rs;
        c = c2;
        g += dg;
        buf[i] += g * (band * (1.0f + 0.1f * s) + hN * lpY);
    }
    const float m = 1.0f / std::sqrt(juce::jmax(1.0e-12f, c * c + s * s));
    v.hzC = c * m;
    v.hzS = s * m;
    v.hzG = g1;
    v.hzX1 = x1;
    v.hzX2 = x2;
    v.hzY1 = y1;
    v.hzY2 = y2;
    v.hzHpY = hpY;
    v.hzHpX = hpX;
    v.hzLpY = lpY;
}

void OrganEngine::mixWide(Voice &v, float *const *outs, int start, int n, float inv, const float *x) noexcept
{
    constexpr int mask = (int)std::tuple_size<decltype(v.wideHist)>::value - 1;
    const int cap = (int)wideBuf.size() / 2;
    if ((v.wide0 || v.wide1) && n <= cap)
    {
        float *y = wideBuf.data(), *yr = wideBuf.data() + cap;
        const int ds[3]{v.wideD1, v.wideD2, v.wideD1 + v.wideD2};
        float ga[kMaxAmbiChannels], dg[kMaxAmbiChannels];
        const int nd = juce::jmin(usedChannels, kWideChannels);
        for (int j = 0; j < 3; ++j)
        {
            bool any = false, moving = false;
            for (int c = 0; c < nd; ++c)
            {
                const float a = v.wg0[(size_t)j][(size_t)c], b = v.wg1[(size_t)j][(size_t)c];
                ga[c] = a + (b - a) * (float)start * inv;
                dg[c] = (b - a) * inv;
                any = any || std::abs(a) > 1.0e-9f || std::abs(b) > 1.0e-9f;
                moving = moving || std::abs(dg[c]) > 1.0e-12f;
            }
            if (!any)
                continue; // (a row has no tap for up and down, a column none across)
            const int d = juce::jmin(ds[j], mask);
            const int head = juce::jmin(d, n);
            for (int i = 0; i < head; ++i)
                y[i] = v.wideHist[(size_t)((v.wideW + i - d) & mask)];
            if (n > head)
                std::copy(x, x + (n - head), y + head);
            if (moving)
                for (int i = 0; i < n; ++i)
                    yr[i] = y[i] * (float)i;
            mixInto(outs, start, nd, y, moving ? yr : nullptr, ga, moving ? dg : nullptr, n);
        }
    }
    // (the history is kept always: a pipe that becomes wide has its past at hand)
    for (int i = 0; i < n; ++i)
        v.wideHist[(size_t)((v.wideW + i) & mask)] = x[i];
    v.wideW = (v.wideW + n) & mask;
}

/** the directional fields of the Ausdehnung: each heard through four sparse noise filters at four
    places around its corner, with their pressure (the pipes' own W has given it up) */
void OrganEngine::renderDirDiffuse(float *const *outs, int start, int n) noexcept
{
    if (n <= 0 || (int)ddTmp.size() < n)
        return;
    const uint32_t mask = (uint32_t)kDifRing - 1u;
    const int c0 = 0;
    const int K = order == 0 ? juce::jmin(2, usedChannels) : juce::jmin(usedChannels, (order + 1) * (order + 1));
    float *y = ddTmp.data();
    for (int k = 0; k < kDirDif; ++k)
    {
        auto &bus = ddBus[(size_t)k];
        auto &ring = ddRing[(size_t)k];
        if ((!ddUsed[(size_t)k] && ddLeft[(size_t)k] <= 0) || (int)bus.size() < start + n ||
            (int)ring.size() < kDifRing)
            continue;
        if (ddUsed[(size_t)k])
        {
            if (ddLeft[(size_t)k] <= 0)
                std::fill(ring.begin(), ring.end(), 0.0f); // (woken: no stale past)
            ddLeft[(size_t)k] = difLen + n;
        }
        const float *db = bus.data() + start;
        for (int i = 0; i < n; ++i)
            ring[(size_t)(((uint32_t)ddW + (uint32_t)i) & mask)] = db[i];
        for (int m = 0; m < kDirDifParts; ++m)
        {
            std::fill_n(y, n, 0.0f);
            for (int t = 0; t < kDirDifTaps; ++t)
            {
                const float g = ddGain[(size_t)k][(size_t)m][(size_t)t];
                const uint32_t from = (uint32_t)ddW - (uint32_t)ddPos[(size_t)k][(size_t)m][(size_t)t];
                for (int i = 0; i < n; ++i)
                    y[i] += g * ring[(size_t)((from + (uint32_t)i) & mask)];
            }
            float gm[kMaxAmbiChannels];
            gainsFor(ddPart[(size_t)k][(size_t)m], gm);
            for (int c = c0; c < K; ++c)
                if (std::abs(gm[c]) > 1.0e-6f)
                    juce::FloatVectorOperations::addWithMultiply(outs[c] + start, y, gm[c], n);
        }
        std::fill_n(bus.data() + start, n, 0.0f);
        ddLeft[(size_t)k] -= n;
        ddUsed[(size_t)k] = false;
    }
    ddW = (int)(((uint32_t)ddW + (uint32_t)n) & mask);
}

// ---------------------------------------------------------------------------
// tuning made audible in space: beats between the sounding pipes, and their difference tones
// ---------------------------------------------------------------------------
void OrganEngine::updateBeats(const EngineParams &p, double blockSeconds) noexcept
{
    // the sounding pipes
    int idx[kMaxVoices];
    int nv = 0;
    for (int i = 0; i < (int)voices.size(); ++i)
    {
        auto &v = voices[(size_t)i];
        v.beatT = 0.0f;
        v.devT = 0.0f;
        if (v.active && !v.killing && v.hzNow > 8.0f && v.gainLin > 1.0e-4f && nv < kMaxVoices)
            idx[nv++] = i;
    }
    bool anyBeatMotion = false;
    for (int s = 0; s < kNumStops; ++s)
        anyBeatMotion = anyBeatMotion || (Motion)p.motionMode[(size_t)s] == Motion::Beat;
    const bool ghostsOn = p.ghostLevel > 0.0f;
    bool beatRouted = false;
    for (const auto &r : p.mod.routes)
        beatRouted = beatRouted || (r.src == srcBeat && r.amount != 0.0f);
    const bool swayOn = p.beatSway > 0.0f, consOn = p.consForce > 0.0f;
    if (consAny)
        for (auto &row : consAcc)
            row.fill({});
    consAny = false;
    if (!anyBeatMotion && !ghostsOn && !beatRouted && ghostsNow.load() == 0 && !swayOn && !consOn)
    {
        for (int s = 0; s < kNumStops; ++s)
            for (int kk = 0; kk < kNumKeys; ++kk)
            {
                swayAz[(size_t)s][(size_t)kk].store(0.0f, std::memory_order_relaxed);
                swayEl[(size_t)s][(size_t)kk].store(0.0f, std::memory_order_relaxed);
            }
        // nothing listens: no pairs to compare
        for (auto &v : voices)
        {
            v.beatHz = 0.0f;
            v.beatNorm = 0.0f;
            v.devC = 0.0f;
        }
        beatMaxNow = 0.0f;
        devMaxNow = 0.0f;
        return;
    }
    // the strongest pairs for difference tones
    struct Cand
    {
        float w = 0.0f, hz = 0.0f;
        int a = -1, b = -1;
    };
    std::array<Cand, kGhosts> best{};
    for (int ia = 0; ia < nv; ++ia)
        for (int ib = ia + 1; ib < nv; ++ib)
        {
            auto &A = voices[(size_t)idx[ia]];
            auto &B = voices[(size_t)idx[ib]];
            const bool aLow = A.hzNow <= B.hzNow;
            const float f1 = aLow ? A.hzNow : B.hzNow, f2 = aLow ? B.hzNow : A.hzNow;
            // beats: the lowest pair of partials that nearly coincide (n * f1 ~ m * f2), slower
            // than 35 Hz
            int bestNm = 1000;
            float beat = -1.0f;
            for (int m = 1; m <= 6; ++m)
            {
                const int nn = (int)std::lround((double)m * f2 / f1);
                if (nn < 1 || nn > 8 || nn * m >= bestNm)
                    continue;
                const float b = std::abs((float)nn * f1 - (float)m * f2);
                if (b < 35.0f)
                {
                    bestNm = nn * m;
                    beat = b;
                }
            }
            if (beat >= 0.0f)
            {
                A.beatT = juce::jmax(A.beatT, beat);
                B.beatT = juce::jmax(B.beatT, beat);
            }
            // Harmonie: two flying pipes sounding together pull at each other (a pure simple interval
            // draws them to a metre or so apart, a rough one pushes them away)
            if (consOn && A.held && B.held && (A.stop != B.stop || A.key != B.key))
            {
                Vec3f pa, pb;
                if (bodyAt(A.stop, A.key, pa) && bodyAt(B.stop, B.key, pb) && isRoomMotion(p.motionMode[(size_t)A.stop]) &&
                    isRoomMotion(p.motionMode[(size_t)B.stop]))
                {
                    const float c = consonance(f1, f2);
                    const float dx = pb.x - pa.x, dy = pb.y - pa.y, dz = pb.z - pa.z;
                    const float d = juce::jmax(0.05f, std::sqrt(dx * dx + dy * dy + dz * dz));
                    // attraction: towards a metre apart (closer: apart again); repulsion: fading over ~8 m
                    const float a = c > 0.0f ? 4.0f * p.consForce * c * juce::jlimit(-1.0f, 1.0f, (d - 1.0f) / 2.0f)
                                             : 4.0f * p.consForce * c / (1.0f + d / 4.0f);
                    auto &ca = consAcc[(size_t)A.stop][(size_t)A.key];
                    auto &cb = consAcc[(size_t)B.stop][(size_t)B.key];
                    ca.x += a * dx / d; ca.y += a * dy / d; ca.z += 0.3f * a * dz / d;
                    cb.x -= a * dx / d; cb.y -= a * dy / d; cb.z -= 0.3f * a * dz / d;
                    consAny = true;
                }
            }
            if (p.beatRatio)
            {
                // the ratio: the interval folded into an octave, and how far it is from the pure
                // interval it is nearest to (the most consonant one within reach, as Reinheit
                // finds it)
                const float d = std::fmod(1200.0f * std::log2(f2 / f1), 1200.0f);
                float bestScore = 0.0f, dev = 0.0f;
                for (const auto &jn : justIntervals())
                {
                    const float e = std::abs(jn.cents - d), score = jn.w * (1.0f - e / jn.reach);
                    if (score > bestScore)
                    {
                        bestScore = score;
                        dev = e;
                    }
                }
                if (bestScore > 0.0f)
                {
                    A.devT = juce::jmax(A.devT, dev);
                    B.devT = juce::jmax(B.devT, dev);
                }
            }
            if (ghostsOn && A.held && B.held)
            {
                // the difference tone (below the lower pipe, as the resultant 32' of the organ
                // builders)
                const float fd = f2 - f1;
                if (fd >= 16.0f && fd <= f1 * 1.02f)
                {
                    const float cons = beat >= 0.0f ? juce::jmin(1.0f, 6.0f / (float)bestNm) : 0.0f;
                    const float w = std::sqrt(A.gainLin * B.gainLin) *
                                    (1.0f - p.ghostCons + p.ghostCons * cons);
                    if (w > 1.0e-4f)
                    {
                        int k = kGhosts - 1;
                        if (w > best[(size_t)k].w)
                        {
                            while (k > 0 && best[(size_t)(k - 1)].w < w)
                            {
                                best[(size_t)k] = best[(size_t)(k - 1)];
                                --k;
                            }
                            best[(size_t)k] = {w, fd, idx[ia], idx[ib]};
                        }
                    }
                }
            }
        }
    // smoothed beat rates; the "Schwebung" motion turns every pipe by its own beat
    const float k = p.beatInstant ? 1.0f : 1.0f - std::exp(-(float)blockSeconds / 0.25f);
    float maxBeat = 0.0f, maxDev = 0.0f;
    for (int i = 0; i < nv; ++i)
    {
        auto &v = voices[(size_t)idx[i]];
        v.beatHz += k * (v.beatT - v.beatHz);
        v.devC += k * (v.devT - v.devC);
        v.beatNorm = p.beatRatio
                         ? juce::jlimit(0.0f, 1.0f, std::log2(1.0f + v.devC) / 5.672f) // 50 ct = 1
                         : juce::jlimit(0.0f, 1.0f, std::log2(1.0f + v.beatHz) / 5.044f); // 32 Hz = 1
        maxBeat = juce::jmax(maxBeat, v.beatHz);
        maxDev = juce::jmax(maxDev, v.devC);
        if (swayOn && v.held)
        {
            // Zittern: the pipe sways round a small circle at the beat it makes - pure (no beat) stands still,
            // fast beats tremble (smaller)
            auto &ph = swayPhase[(size_t)v.stop][(size_t)v.key];
            ph += juce::MathConstants<float>::twoPi * juce::jmin(v.beatHz, 30.0f) * (float)blockSeconds;
            ph -= juce::MathConstants<float>::twoPi * std::floor(ph / juce::MathConstants<float>::twoPi);
            const float amp = 12.0f * p.beatSway * juce::jmin(1.0f, v.beatHz / 0.5f) / (1.0f + v.beatHz / 10.0f);
            swayAz[(size_t)v.stop][(size_t)v.key].store(amp * std::cos(ph), std::memory_order_relaxed);
            swayEl[(size_t)v.stop][(size_t)v.key].store(0.5f * amp * std::sin(ph), std::memory_order_relaxed);
        }
        if (anyBeatMotion && (Motion)p.motionMode[(size_t)v.stop] == Motion::Beat && v.held)
        {
            auto &t = beatTurn[(size_t)v.stop][(size_t)v.key];
            float a = t.load() + (float)(360.0 * (double)p.motionRate[(size_t)v.stop] *
                                         (double)v.beatHz * blockSeconds);
            a -= 360.0f * std::floor(a / 360.0f);
            t = a;
        }
    }
    for (auto &v : voices)
        if (!v.active)
        {
            v.beatHz = 0.0f;
            v.beatNorm = 0.0f;
            v.devC = 0.0f;
        }
    // (a pipe that no longer sounds - or sways no more - comes to rest)
    {
        std::array<uint64_t, kNumStops> on{};
        if (swayOn)
            for (int i = 0; i < nv; ++i)
            {
                const auto &v = voices[(size_t)idx[i]];
                if (v.held)
                    on[(size_t)v.stop] |= (uint64_t)1 << v.key;
            }
        for (int s = 0; s < kNumStops; ++s)
            for (int kk = 0; kk < kNumKeys; ++kk)
                if (((on[(size_t)s] >> kk) & 1u) == 0u)
                {
                    auto &a = swayAz[(size_t)s][(size_t)kk];
                    auto &e = swayEl[(size_t)s][(size_t)kk];
                    const float av = a.load(std::memory_order_relaxed), ev = e.load(std::memory_order_relaxed);
                    if (av != 0.0f || ev != 0.0f)
                    {
                        a.store(std::abs(av) < 0.01f ? 0.0f : av * 0.9f, std::memory_order_relaxed);
                        e.store(std::abs(ev) < 0.01f ? 0.0f : ev * 0.9f, std::memory_order_relaxed);
                    }
                }
    }
    beatMaxNow = maxBeat;
    devMaxNow = maxDev;

    // difference tones: keep a ghost on its pair (continuous phase), new pairs get free ghosts,
    // gone pairs fade
    for (auto &g : ghosts)
    {
        g.seen = false;
        std::copy(g.g1.begin(), g.g1.end(), g.g0.begin());
    }
    int live = 0;
    for (const auto &c : best)
    {
        if (c.a < 0)
            continue;
        const auto &A = voices[(size_t)c.a];
        const auto &B = voices[(size_t)c.b];
        Ghost *g = nullptr;
        for (auto &x : ghosts)
            if (x.on &&
                ((x.ageA == A.age && x.ageB == B.age) || (x.ageA == B.age && x.ageB == A.age)))
            {
                g = &x;
                break;
            }
        if (g == nullptr)
            for (auto &x : ghosts)
                if (!x.on)
                {
                    g = &x;
                    break;
                }
        if (g == nullptr)
            continue;
        if (!g->on)
        {
            *g = Ghost{};
            g->on = true;
            g->ageA = A.age;
            g->ageB = B.age;
            g->hz = c.hz;
        }
        g->seen = true;
        g->hzT = c.hz;
        g->ampT = 0.06f * p.ghostLevel * c.w;
        // where: between the two pipes (direction of the sum of their unit vectors), towards the
        // floor with 'place'
        auto unit = [](const Pos &q, float &x, float &y, float &z)
        {
            const float a = juce::degreesToRadians(q.az), e = juce::degreesToRadians(q.el);
            x = -std::sin(a) * std::cos(e);
            y = std::cos(a) * std::cos(e);
            z = std::sin(e);
        };
        float ax, ay, az, bx, by, bz;
        unit(A.spPos, ax, ay, az);
        unit(B.spPos, bx, by, bz);
        const float sx = ax + bx, sy = ay + by, sz = az + bz;
        Pos gp;
        gp.az = std::abs(sx) + std::abs(sy) > 1.0e-4f ? juce::radiansToDegrees(std::atan2(-sx, sy))
                                                      : A.spPos.az;
        const float elMid = juce::radiansToDegrees(std::atan2(sz, std::sqrt(sx * sx + sy * sy)));
        gp.el = juce::jlimit(-89.0f, 89.0f, elMid + p.ghostPlace * (-75.0f - elMid));
        gp.dist = juce::jlimit(kMinDist, kMaxDist,
                               0.5f * (A.spPos.dist + B.spPos.dist) * (1.0f + 0.5f * p.ghostPlace));
        float gg[kMaxAmbiChannels];
        gainsFor(gp, gg);
        const float dg = distanceGain(gp.dist, p.distAmount);
        for (int ch = 0; ch < kMaxAmbiChannels; ++ch)
            g->g1[(size_t)ch] = gg[ch] * dg;
        if (g->amp <= 0.0f)
            std::copy(g->g1.begin(), g->g1.end(),
                      g->g0.begin()); // a new ghost: no sweep from nowhere
    }
    for (auto &g : ghosts)
    {
        if (!g.on)
            continue;
        if (!g.seen)
            g.ampT = 0.0f;
        if (g.ampT <= 0.0f && g.amp < 1.0e-6f)
        {
            g.on = false;
            continue;
        }
        ++live;
    }
    ghostsNow = live;
}

void OrganEngine::renderGhosts(float *const *outs, int start, int n, float inv) noexcept
{
    float *y = fxScratch.data() + 10 * (size_t)maxBlock;
    float *yr = fxScratch.data() + 11 * (size_t)maxBlock;
    // fade in over ~0.4 s once the interval is held, out over ~0.3 s
    const float upA = 1.0f - std::exp(-1.0f / (0.4f * (float)sr)),
                downA = 1.0f - std::exp(-1.0f / (0.3f * (float)sr));
    const float glideA = 1.0f - std::exp(-1.0f / (0.03f * (float)sr));
    const double twoPi = juce::MathConstants<double>::twoPi;
    for (auto &g : ghosts)
    {
        if (!g.on)
            continue;
        for (int i = 0; i < n; ++i)
        {
            g.amp += (g.ampT > g.amp ? upA : downA) * (g.ampT - g.amp);
            g.hz += glideA * (g.hzT - g.hz);
            g.ph += (double)g.hz / sr;
            if (g.ph >= 1.0)
                g.ph -= 1.0;
            // a soft, round tone (a little 2nd and 3rd partial so the low ones are heard on small
            // speakers)
            const double a = twoPi * g.ph;
            const float x =
                (float)(std::sin(a) + 0.18 * std::sin(2.0 * a) + 0.08 * std::sin(3.0 * a)) * g.amp;
            y[i] = x;
            yr[i] = x * (float)i;
        }
        float ga[kMaxAmbiChannels], dg[kMaxAmbiChannels];
        for (int c = 0; c < kMaxAmbiChannels; ++c)
        {
            const float a = g.g0[(size_t)c], b = g.g1[(size_t)c];
            ga[c] = a + (b - a) * (float)start * inv;
            dg[c] = (b - a) * inv;
        }
        mixInto(outs, start, usedChannels, y, yr, ga, dg, n);
    }
}

// ---------------------------------------------------------------------------
// Doppelbelichtung / Belichtung on the finished field
// ---------------------------------------------------------------------------
void OrganEngine::applyPhotoFx(float *const *ch, int outputMode, int n,
                               const EngineParams &p) noexcept
{
    const bool stereo = outputMode == 0;
    // (no more than the buffer holds: a track may have fewer channels than the chosen order)
    const int numCh = stereo ? juce::jmin(2, usedChannels) : juce::jmin(usedChannels, (outputMode + 1) * (outputMode + 1));
    dexFx.process(ch, numCh, stereo, n, p.dex);
    expoFx.process(ch, numCh, stereo, n, p.expo);
}

// ---------------------------------------------------------------------------
// simulated room ("Saal"): early reflections (image sources, per sound) and the late tail (FDN)
// ---------------------------------------------------------------------------
static void clearRing(float *ring, int size, uint32_t from, int count) noexcept
{
    const int at = (int)(from & (uint32_t)(size - 1)), first = juce::jmin(count, size - at);
    std::fill_n(ring + at, first, 0.0f);
    std::fill_n(ring, count - first, 0.0f);
}

int OrganEngine::allocSlot(int voice, int noiseVoice) noexcept
{
    int best = -1, bestDrain = std::numeric_limits<int>::max();
    for (int i = 0; i < (int)erSlots.size(); ++i)
    {
        auto &s = erSlots[(size_t)i];
        if (!s.active)
        {
            best = i;
            break;
        }
        if (s.voice < 0 && s.noiseVoice < 0 && s.drain < bestDrain)
        {
            bestDrain = s.drain;
            best = i;
        } // ringing out: the oldest may go
    }
    if (best < 0)
        return -1; // all busy: this sound gets no own reflections (the tail still has it)
    auto &s = erSlots[(size_t)best];
    s.active = true;
    s.fresh = true;
    s.voice = voice;
    s.noiseVoice = noiseVoice;
    s.input = -1;
    s.drain = 0;
    s.numTaps = 0;
    for (int i = 0, used = juce::jmin(s.tapsUsed, kMaxTaps); i < used; ++i)
    {
        auto &t = s.taps[(size_t)i];
        t.lp = 0.0f;
        t.code = -1;
        t.vis = t.visT = 0.0f;
        t.hold = t.born = false;
    }
    s.visValid = false;
    s.fading = false;
    s.visShape = -1;
    s.visN = -1;
    s.tapsUsed = 0;
    // this chunk's part of the ring; what lies before it is cleared as far as the reflections reach
    // (renderErGroup)
    s.cleanFrom = erClock;
    s.ringClean = false;
    clearRing(erRing.data() + (size_t)best * (size_t)kErRing, kErRing, erClock, 2 * kSubBlock);
    return best;
}

void OrganEngine::releaseSlot(int &slot) noexcept
{
    if (slot < 0 || slot >= (int)erSlots.size())
    {
        slot = -1;
        return;
    }
    auto &s = erSlots[(size_t)slot];
    s.voice = -1;
    s.noiseVoice = -1;
    s.input = -1;
    float maxD = 0.0f;
    for (int t = 0; t < s.numTaps; ++t)
        maxD = juce::jmax(maxD, s.taps[(size_t)t].d1);
    s.drain = (int)maxD + 512;
    slot = -1;
}

// The reflections of a pipe are worked out again only when something changed. A pipe's own place
// drifts slowly in most motions (hundredths of a degree per block): that moves its reflections by a
// fraction of a sample, and working all of them out again every block cost a quarter of the audio
// time with the Saal on (and its worst blocks went over the time). So its place counts as changed
// once it has moved a quarter of a degree or half a percent in distance since the taps were made
// (fast motions still move that far every block; the delays glide to the new values within the block
// as before). The same for the listener walking (4 mm a block at a walk): a centimetre. Everything
// else in the key still has to be equal. (Key: az, el, dist, base, W, L, H, listenerX, listenerY, ...)
template <size_t N>
static bool erKeyStill(const std::array<float, N> &now, const std::array<float, N> &made) noexcept
{
    if (std::abs(wrapAz(now[0] - made[0])) > 0.25f || std::abs(now[1] - made[1]) > 0.25f ||
        std::abs(now[2] - made[2]) > 0.005f * juce::jmax(0.1f, made[2]))
        return false;
    if (!std::equal(now.begin() + 3, now.begin() + 7, made.begin() + 3))
        return false;
    if (std::abs(now[7] - made[7]) * now[4] > 0.01f || std::abs(now[8] - made[8]) * now[5] > 0.01f)
        return false;
    return std::equal(now.begin() + 9, now.end(), made.begin() + 9);
}

void OrganEngine::updateSlotTaps(ErSlot &s, ErWork &w, Pos srcPos, float base,
                                 const EngineParams &p,
                                 const RoomParams &r, const RoomParams *placeFrom,
                                 const Vec3f *fixedSrc) noexcept
{
    ProfScope profGeo(profOn, w.geoMs);
    if (!r.box())
    {
        updateSlotTapsPlan(s, w, srcPos, base, p, r, placeFrom, fixedSrc);
        return;
    }
    {
        // a source that has not moved in an unchanged room: the taps are still right
        const std::array<float, ErSlot::kKey> key{
            srcPos.az, srcPos.el,      srcPos.dist, base,          r.W(),      r.L(),
            r.H(),     r.listenerX,    r.listenerY, r.absWalls,    r.absFloor, r.highDamp,
            r.scatter, (float)erOrder(r), r.erGain, distAmountNow, p.air,      (float)order,
            surfKey(r), r.listenerZ,   0.0f};
        if (!s.fresh && s.keyValid && erKeyStill(key, s.key))
            return;
        s.key = key;
        s.keyValid = true;
    }
    const Vec3f L = listenerPos(r),
                S = fixedSrc != nullptr ? *fixedSrc
                                        : roomPoint(placeFrom != nullptr ? *placeFrom : r, srcPos);
    const float rd = seenFrom(L, S).dist;
    std::array<ImageSource, kMaxTaps> ims;
    const int n = imageSources(r, S, erOrder(r), ims.data(), r.offlineHq ? kMaxTaps : kMaxTapsRt);
    // every surface with its own absorption (walls, floor and ceiling can be of different stuff):
    // the reflection factor and the loss of highs per hit
    const auto ab = SurfAbs::from(r);
    float Rs[kMaxSurf], Sh[kMaxSurf];
    for (int k = 0; k < kMaxSurf; ++k)
    {
        Rs[k] = std::sqrt(1.0f - ab.low[(size_t)k]);
        Sh[k] = std::sqrt((1.0f - ab.high[(size_t)k]) / juce::jmax(1e-4f, 1.0f - ab.low[(size_t)k]));
    }
    const float spec = std::sqrt(
        juce::jlimit(0.0f, 1.0f, 1.0f - r.scatter)); // the scattered part goes to the tail
    const float airDiff = 0.5f * (airHigh(p.air) - airLow());
    const int encOrder = order == 0 ? 0 : juce::jmin(order, 3);
    const float maxDelay = (float)(kErRing - 4 * kSubBlock);
    float tmp[kMaxAmbiChannels];
    // (the specular part after 0..6 reflections)
    float specPow[kHqOrder + 1]{1.0f};
    for (int k = 1; k <= kHqOrder; ++k)
        specPow[k] = specPow[k - 1] * spec;
    // the walls an image's path meets, from its numbers: along x the left / right wall, along y the
    // back / front wall, along z floor / ceiling
    auto imageLoss = [&](const ImageSource &im, float &g, float &sh)
    {
        g = sh = 1.0f;
        auto hit = [&](int surf, int times)
        {
            for (int q = 0; q < times; ++q)
            {
                g *= Rs[surf];
                sh *= Sh[surf];
            }
        };
        int lo, hi;
        axisHits(im.mx, lo, hi);
        hit(kSurfWall0 + 3, lo);
        hit(kSurfWall0 + 1, hi);
        axisHits(im.my, lo, hi);
        hit(kSurfWall0 + 0, lo);
        hit(kSurfWall0 + 2, hi);
        axisHits(im.mz, lo, hi);
        hit(kSurfFloor, lo);
        hit(kSurfCeiling, hi);
        g *= specPow[juce::jlimit(0, kHqOrder, im.hitsWalls + im.hitsFloor)];
    };
    for (int i = 0; i < n; ++i)
    {
        const auto &im = ims[(size_t)i];
        // direction and distance seen from the listener (as seenFrom, without the angles: the
        // encoder only needs their cos / sin)
        const float dx = im.pos.x - L.x, dy = im.pos.y - L.y, dz = im.pos.z - L.z;
        const float rh = std::sqrt(dx * dx + dy * dy);
        Pos seen;
        seen.dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        const int hw = juce::jlimit(0, 3, im.hitsWalls), hf = juce::jlimit(0, 3, im.hitsFloor);
        float delay = (seen.dist - rd) / kSpeedOfSoundRoom * (float)sr;
        float refl, shelf;
        imageLoss(im, refl, shelf);
        juce::ignoreUnused(hw, hf);
        float gain = base * distanceGain(seen.dist, distAmountNow) * r.erGain * refl;
        gain *= juce::jlimit(0.0f, 1.0f,
                             (maxDelay - delay) /
                                 (0.15f * maxDelay)); // longer than the buffer: left to the tail
                                                      // (faded out before it, no click)
        delay = juce::jmin(delay, maxDelay);
        auto &t = s.taps[(size_t)i];
        t.d1 = juce::jmax(0.0f, delay);
        t.g1 = gain;
        t.r1 = shelf * std::exp(-airDiff * seen.dist);
        std::fill(tmp, tmp + kMaxAmbiChannels, 0.0f);
        // first reflections sharp (up to 3rd order), the later ones at first order: they are many,
        // quieter and more diffuse anyway, and this keeps the cost down (offline: all sharp)
        const int o = (r.offlineHq || im.hitsWalls + im.hitsFloor == 1) ? encOrder
                                                                         : juce::jmin(encOrder, 1);
        const double cosAz = rh > 1.0e-6f ? dy / rh : 1.0, sinAz = rh > 1.0e-6f ? -dx / rh : 0.0;
        const double sinEl =
            seen.dist > 1.0e-6f ? juce::jlimit(-1.0, 1.0, (double)(dz / seen.dist)) : 0.0;
        const double cosEl = seen.dist > 1.0e-6f ? (double)(rh / seen.dist) : 1.0;
        if (encOrder == 0)
        {
            encodeStereo(juce::radiansToDegrees(std::atan2(-dx, dy)), tmp);
            t.ch = 2;
        }
        else
        {
            encodeAmbiXDir(cosAz, sinAz, sinEl, cosEl, o, tmp);
            t.ch = (o + 1) * (o + 1);
        }
        std::copy(tmp, tmp + kErCh, t.enc.begin());
        {
            // where the sound leaves the source: from the image towards the listener, turned back
            // through the walls (an axis with an odd number of reflections flips); the surfaces
            // on the way
            float ex = -dx, ey = -dy, ez = -dz;
            if (std::abs(im.mx) % 2 == 1)
                ex = -ex;
            if (std::abs(im.my) % 2 == 1)
                ey = -ey;
            if (std::abs(im.mz) % 2 == 1)
                ez = -ez;
            const float el = 1.0f / juce::jmax(1.0e-6f, seen.dist);
            t.ex = ex * el;
            t.ey = ey * el;
            t.ez = ez * el;
            t.nsf = 0;
            auto addSurf = [&](int surf, int times)
            {
                for (int q = 0; q < times && t.nsf < (int)t.sf.size(); ++q)
                    t.sf[(size_t)t.nsf++] = (uint8_t)surf;
            };
            int lo, hi;
            axisHits(im.mx, lo, hi);
            addSurf(kSurfWall0 + 3, lo);
            addSurf(kSurfWall0 + 1, hi);
            axisHits(im.my, lo, hi);
            addSurf(kSurfWall0 + 0, lo);
            addSurf(kSurfWall0 + 2, hi);
            axisHits(im.mz, lo, hi);
            addSurf(kSurfFloor, lo);
            addSurf(kSurfCeiling, hi);
        }
        if (s.fresh || i >= s.numTaps)
        {
            t.d0 = t.d1;
            t.g0 = t.g1;
            t.r0 = t.r1;
            t.lp = 0.0f;
        }
    }
    for (int i = n; i < s.numTaps; ++i)
        s.taps[(size_t)i].g1 = 0.0f; // order lowered: fade the extra taps out
    s.numTaps = juce::jmax(n, s.fresh ? n : s.numTaps);
    s.tapsUsed = juce::jmax(s.tapsUsed, s.numTaps);
    s.lastS = S;
    s.lastL = L;
    s.fresh = false;
}

/** Early reflections in a polygon room. Finding the visible reflection paths is expensive (a search
   over all wall sequences, with occlusion tests in non-convex rooms), so it runs only when the
   source has moved noticeably, the room changed or a new sound starts - and at most a few times per
   block (the rest wait for the next block). In between, every tap keeps its path and only the image
   position is recomputed (cheap and smooth). Paths that appear or disappear fade in / out over 25
   ms, like a reflection that slides past the end of a wall. */
void OrganEngine::updateSlotTapsPlan(ErSlot &s, ErWork &w, Pos srcPos, float base,
                                     const EngineParams &p,
                                     const RoomParams &r, const RoomParams *placeFrom,
                                     const Vec3f *fixedSrc) noexcept
{
    const std::array<float, ErSlot::kKey> key{
        srcPos.az,      srcPos.el,      srcPos.dist,    base,          r.W(),      r.L(),
        r.H(),          r.listenerX,    r.listenerY,    r.absWalls,    r.absFloor, r.highDamp,
        r.scatter,      (float)erOrder(r), r.erGain,    distAmountNow, p.air,      (float)order,
        (float)r.shape, r.shapeAmt,     (float)r.plan.n, surfKey(r),   r.listenerZ};
    if (!s.fresh && s.keyValid && erKeyStill(key, s.key) && !s.fading)
        return;
    bool roomChanged = !s.keyValid;
    // Cache identity is exact: even small parameter edits invalidate the room.
    roomChanged = roomChanged || !std::equal(key.begin() + 4, key.end(), s.key.begin() + 4);
    s.key = key;
    s.keyValid = true;

    // (one of the rooms of this slice: its walls and the listener's place are known already)
    const ptrdiff_t known = &r - roomsEr.data();
    const bool isKnown = known >= 0 && known < (ptrdiff_t)kNumRooms;
    PlanGeo gOwn;
    if (!isKnown)
        gOwn = planGeo(r);
    const PlanGeo &g = isKnown ? erGeo[(size_t)known] : gOwn;
    // the pipe placed from the usual place (a ray from where the listener walked to would end on
    // other walls behind every corner: the pipe and all its reflections would jump), heard from
    // where the listener stands
    const Vec3f L = isKnown ? erListener[(size_t)known] : listenerPos(r),
                S = fixedSrc != nullptr ? *fixedSrc
                                        : roomPoint(placeFrom != nullptr ? *placeFrom : r, srcPos);
    const float rd = seenFrom(L, S).dist;
    const bool topo = s.visShape != r.shape ||
                      s.visN != r.plan.n; // other walls: the old paths mean nothing any more
    const float moved = std::sqrt((S.x - s.visSrc.x) * (S.x - s.visSrc.x) +
                                  (S.y - s.visSrc.y) * (S.y - s.visSrc.y) +
                                  (S.z - s.visSrc.z) * (S.z - s.visSrc.z));
    const bool need = s.fresh || !s.visValid || topo || roomChanged || moved > 0.12f;
    // the searches are spread evenly: every slot may search in one block out of kPlanEvery (new
    // sounds and new plans at once)
    // (offline: every slot searches whenever it needs to)
    const bool myTurn = r.offlineHq || ((static_cast<uint32_t>(w.slotIndex) + erBlockCount) %
                                        static_cast<uint32_t>(kPlanEvery)) == 0;
    const int cap = r.offlineHq ? kMaxTaps : kMaxTapsRt;
    if (need && (s.fresh || topo || !s.visValid || myTurn))
    {
        const int nc = planImageSources(r, g, S, L, erOrder(r), w.paths.data(), kPlanPaths,
                                        w.cands.data(), r.offlineHq ? kPlanCandHq : kPlanCand, cap);

        if (topo && !s.fresh)
            for (int i = 0; i < s.numTaps; ++i)
            {
                auto &t = s.taps[(size_t)i];
                if (t.code == -1)
                    continue;
                t.code = -2;
                t.hold = true;
                t.visT = 0.0f; // fade out where it is
            }
        bool keep[kMaxTaps]{};
        int fresh[kMaxTaps], nFresh = 0;
        for (int c = 0; c < nc; ++c)
        {
            const auto &im = w.cands[(size_t)c];
            int found = -1;
            for (int i = 0; i < s.numTaps && found < 0; ++i)
                if (s.taps[(size_t)i].code == im.code)
                    found = i;
            if (found >= 0)
            {
                keep[found] = true;
                s.taps[(size_t)found].visT = 1.0f;
            }
            else
                fresh[nFresh++] = c;
        }
        for (int i = 0; i < s.numTaps; ++i)
        {
            auto &t = s.taps[(size_t)i];
            if (t.code >= 0 && !keep[i])
                t.visT = 0.0f;
        }
        int slot = 0;
        for (int f = 0; f < nFresh; ++f)
        {
            while (slot < cap && s.taps[(size_t)slot].code != -1)
                ++slot;
            if (slot >= cap)
                break; // full of fading taps: the rest come at the next search
            const auto &im = w.cands[(size_t)fresh[f]];
            auto &t = s.taps[(size_t)slot];
            t.code = im.code;
            t.k = im.k;
            t.w = im.w;
            t.mz = im.mz;
            t.hw = juce::jlimit(0, 3, im.hitsWalls);
            t.hf = juce::jlimit(0, kHqOrder, im.hitsFloor);
            t.hold = false;
            t.born = true;
            t.vis = s.fresh ? 1.0f : 0.0f;
            t.visT = 1.0f;
        }
        s.visSrc = S;
        s.visValid = true;
        s.visShape = r.shape;
        s.visN = r.plan.n;
    }

    // every surface with its own absorption (walls, floor and ceiling can be of different stuff):
    // the reflection factor and the loss of highs per hit
    const auto ab = SurfAbs::from(r);
    float Rs[kMaxSurf], Sh[kMaxSurf];
    for (int k = 0; k < kMaxSurf; ++k)
    {
        Rs[k] = std::sqrt(1.0f - ab.low[(size_t)k]);
        Sh[k] = std::sqrt((1.0f - ab.high[(size_t)k]) / juce::jmax(1e-4f, 1.0f - ab.low[(size_t)k]));
    }
    const float spec = std::sqrt(juce::jlimit(0.0f, 1.0f, 1.0f - r.scatter));
    const float airDiff = 0.5f * (airHigh(p.air) - airLow());
    const int encOrder = order == 0 ? 0 : juce::jmin(order, 3);
    const float maxDelay = (float)(kErRing - 4 * kSubBlock);
    const float step = (float)erBlockN / (float)(0.025 * sr);
    // (the specular part after 0..6 reflections)
    float specPow[kHqOrder + 1]{1.0f};
    for (int k = 1; k <= kHqOrder; ++k)
        specPow[k] = specPow[k - 1] * spec;
    // the walls a path meets (in order), floor and ceiling from its image number
    auto tapLoss = [&](const ErTap &t, float &g, float &sh)
    {
        g = sh = 1.0f;
        for (int j = 0; j < juce::jmin(3, t.k); ++j)
        {
            const int surf = kSurfWall0 + juce::jmin((int)t.w[(size_t)j], kMaxPlanVerts - 1);
            g *= Rs[surf];
            sh *= Sh[surf];
        }
        int lo, hi;
        axisHits(t.mz, lo, hi);
        for (int q = 0; q < lo; ++q)
        {
            g *= Rs[kSurfFloor];
            sh *= Sh[kSurfFloor];
        }
        for (int q = 0; q < hi; ++q)
        {
            g *= Rs[kSurfCeiling];
            sh *= Sh[kSurfCeiling];
        }
        g *= specPow[juce::jlimit(0, kHqOrder, t.hw + t.hf)];
    };
    float tmp[kMaxAmbiChannels];
    bool fading = false;
    int last = -1;
    for (int i = 0, lim = juce::jmax(cap, s.numTaps); i < lim; ++i)
    {
        auto &t = s.taps[(size_t)i];
        if (t.code == -1)
        {
            if (i < s.numTaps && (t.g0 > 0.0f || t.g1 > 0.0f))
            {
                t.g1 = 0.0f;
                last = i;
            }
            continue;
        }
        last = i;
        t.vis =
            t.visT > t.vis ? juce::jmin(t.visT, t.vis + step) : juce::jmax(t.visT, t.vis - step);
        // The step above clamps to the exact endpoint; this tests completion.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wfloat-equal"
#endif
        if (t.vis != t.visT)
            fading = true;
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
        float ix = 0.0f, iy = 0.0f;
        if (!t.hold && !planImageOf(g, t.k, t.w, S.x, S.y, ix, iy))
        {
            t.hold = true;
            t.visT = 0.0f;
            fading = true;
        }
        if (t.hold)
        {
            t.g1 = t.gFull * t.vis; // where it was, only fading
        }
        else
        {
            const float iz = imageCoord(t.mz, r.H(), S.z);
            const float dx = ix - L.x, dy = iy - L.y, dz = iz - L.z;
            const float rh = std::sqrt(dx * dx + dy * dy);
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            float delay = (dist - rd) / kSpeedOfSoundRoom * (float)sr;
            float refl, shelf;
            tapLoss(t, refl, shelf);
            float gain = base * distanceGain(dist, distAmountNow) * r.erGain * refl;
            gain *=
                juce::jlimit(0.0f, 1.0f,
                             (maxDelay - delay) /
                                 (0.15f * maxDelay)); // (faded out before the end of the buffer)
            delay = juce::jmin(delay, maxDelay);
            t.d1 = juce::jmax(0.0f, delay);
            t.gFull = gain;
            t.g1 = gain * t.vis;
            t.r1 = shelf * std::exp(-airDiff * dist);
            std::fill(tmp, tmp + kMaxAmbiChannels, 0.0f);
            const int o =
                (r.offlineHq || t.hw + t.hf == 1) ? encOrder : juce::jmin(encOrder, 1);
            const double cosAz = rh > 1.0e-6f ? dy / rh : 1.0,
                         sinAz = rh > 1.0e-6f ? -dx / rh : 0.0;
            const double sinEl =
                dist > 1.0e-6f ? juce::jlimit(-1.0, 1.0, (double)(dz / dist)) : 0.0;
            const double cosEl = dist > 1.0e-6f ? (double)(rh / dist) : 1.0;
            if (encOrder == 0)
            {
                encodeStereo(juce::radiansToDegrees(std::atan2(-dx, dy)), tmp);
                t.ch = 2;
            }
            else
            {
                encodeAmbiXDir(cosAz, sinAz, sinEl, cosEl, o, tmp);
                t.ch = (o + 1) * (o + 1);
            }
            std::copy(tmp, tmp + kErCh, t.enc.begin());
            {
                // where the sound leaves the source: from the image towards the listener, turned
                // back through the walls of its path (the last wall first), floor and ceiling
                // flipping the height; the surfaces on the way
                float vx = L.x - ix, vy = L.y - iy, vz = L.z - iz;
                const int kw = juce::jmin(3, t.k);
                for (int j = kw - 1; j >= 0; --j)
                {
                    const int wi = juce::jmin((int)t.w[(size_t)j], juce::jmax(0, g.n - 1));
                    const auto &wl = g.w[(size_t)wi];
                    const float dd = vx * wl.nx + vy * wl.ny;
                    vx -= 2.0f * dd * wl.nx;
                    vy -= 2.0f * dd * wl.ny;
                }
                if (std::abs(t.mz) % 2 == 1)
                    vz = -vz;
                const float vl = 1.0f / juce::jmax(1.0e-6f, std::sqrt(vx * vx + vy * vy + vz * vz));
                t.ex = vx * vl;
                t.ey = vy * vl;
                t.ez = vz * vl;
                t.nsf = 0;
                for (int j = 0; j < kw && t.nsf < (int)t.sf.size(); ++j)
                    t.sf[(size_t)t.nsf++] =
                        (uint8_t)(kSurfWall0 + juce::jmin((int)t.w[(size_t)j], kMaxPlanVerts - 1));
                int lo, hi;
                axisHits(t.mz, lo, hi);
                for (int q = 0; q < lo && t.nsf < (int)t.sf.size(); ++q)
                    t.sf[(size_t)t.nsf++] = (uint8_t)kSurfFloor;
                for (int q = 0; q < hi && t.nsf < (int)t.sf.size(); ++q)
                    t.sf[(size_t)t.nsf++] = (uint8_t)kSurfCeiling;
            }
        }
        if (t.born || s.fresh)
        {
            t.d0 = t.d1;
            t.r0 = t.r1;
            t.lp = 0.0f;
            t.g0 = s.fresh ? t.g1 : 0.0f;
            t.born = false;
        }
        if (t.vis <= 0.0f && t.visT <= 0.0f)
        {
            t.code = -1;
            t.hold = false;
            t.g1 = 0.0f;
        }
    }
    s.numTaps = last + 1;
    s.tapsUsed = juce::jmax(s.tapsUsed, cap, s.numTaps);
    s.fading = fading;
    s.lastS = S;
    s.lastL = L;
    s.fresh = false;
}

void OrganEngine::applyTapLive(ErSlot &s, int room, float face, float pat, bool wasFresh) noexcept
{
    room = juce::jlimit(0, kNumRooms - 1, room);
    const bool walls = wallsOpen[(size_t)room], dir = pat > 1.0e-4f;
    const auto &keep = wallKeep[(size_t)room];
    // the facing in the plane: 'face' degrees (counter-clockwise seen from above) from the
    // direction towards the listener
    float fx = 0.0f, fy = 1.0f;
    if (dir)
    {
        float hx = s.lastL.x - s.lastS.x, hy = s.lastL.y - s.lastS.y;
        const float h = std::sqrt(hx * hx + hy * hy);
        if (h > 1.0e-4f)
        {
            hx /= h;
            hy /= h;
        }
        else
        {
            hx = 0.0f; // (right above or below the listener: as if it stood in front)
            hy = -1.0f;
        }
        const float a = juce::degreesToRadians(face), c = std::cos(a), sn = std::sin(a);
        fx = hx * c - hy * sn;
        fy = hx * sn + hy * c;
    }
    for (int i = 0; i < s.numTaps; ++i)
    {
        auto &t = s.taps[(size_t)i];
        t.gb = t.g1;
        float f = 1.0f;
        if (dir)
            f = (1.0f - pat) + pat * (t.ex * fx + t.ey * fy);
        if (walls)
            for (int j = 0; j < t.nsf; ++j)
                f *= keep[(size_t)t.sf[(size_t)j]];
        t.g1 = t.gb * f;
        if (wasFresh)
            t.g0 = t.g1;
    }
}

/** the filters of eight (or four) reflections side by side */
struct ShelfLanes
{
    alignas(16) float lp[8]{}, r0[8]{}, dr[8]{}, g0[8]{}, dg[8]{};
};

/** ys = high shelf (one-pole low part) and ramped level of xs. A one-pole filter has to wait for its own
    last value, so it is the number of filters running side by side that counts: eight at a time, four to a
    register. The arithmetic is that of the plain loop below, operation by operation (the same bits). */
static void shelfAndGain(ShelfLanes &q, float *const *xs, float *const *ys, int lanes, float a, int n) noexcept
{
    const float k1 = 1.0f - a;
    int i = 0;
#if JUCE_INTEL
    // (written out for two registers, without arrays: the compiler kept those in memory, and the filters
    // then waited for the store as long as the plain loop)
    const __m128 vk = _mm_set1_ps(k1), va = _mm_set1_ps(a);
    __m128 lpA = _mm_load_ps(q.lp), lpB = _mm_load_ps(q.lp + 4);
    const __m128 rA = _mm_load_ps(q.r0), rB = _mm_load_ps(q.r0 + 4), drA = _mm_load_ps(q.dr), drB = _mm_load_ps(q.dr + 4),
                 gA = _mm_load_ps(q.g0), gB = _mm_load_ps(q.g0 + 4), dgA = _mm_load_ps(q.dg), dgB = _mm_load_ps(q.dg + 4);
    auto step = [&](__m128 &x, __m128 &lp, __m128 f, __m128 r0, __m128 dr, __m128 g0, __m128 dg)
    {
        lp = _mm_add_ps(_mm_mul_ps(lp, vk), _mm_mul_ps(va, x));
        const __m128 hi = _mm_mul_ps(_mm_add_ps(r0, _mm_mul_ps(dr, f)), _mm_sub_ps(x, lp));
        x = _mm_mul_ps(_mm_add_ps(lp, hi), _mm_add_ps(g0, _mm_mul_ps(dg, f)));
    };
    const __m128 four = _mm_set1_ps(4.0f);
    __m128 f0 = _mm_set1_ps(1.0f), f1 = _mm_set1_ps(2.0f), f2 = _mm_set1_ps(3.0f), f3 = four;
    for (; i + 4 <= n; i += 4)
    {
        __m128 a0 = _mm_loadu_ps(xs[0] + i), a1 = _mm_loadu_ps(xs[1] + i), a2 = _mm_loadu_ps(xs[2] + i), a3 = _mm_loadu_ps(xs[3] + i);
        _MM_TRANSPOSE4_PS(a0, a1, a2, a3);
        step(a0, lpA, f0, rA, drA, gA, dgA);
        step(a1, lpA, f1, rA, drA, gA, dgA);
        step(a2, lpA, f2, rA, drA, gA, dgA);
        step(a3, lpA, f3, rA, drA, gA, dgA);
        _MM_TRANSPOSE4_PS(a0, a1, a2, a3);
        _mm_storeu_ps(ys[0] + i, a0);
        _mm_storeu_ps(ys[1] + i, a1);
        _mm_storeu_ps(ys[2] + i, a2);
        _mm_storeu_ps(ys[3] + i, a3);
        if (lanes > 4)
        {
            __m128 b0 = _mm_loadu_ps(xs[4] + i), b1 = _mm_loadu_ps(xs[5] + i), b2 = _mm_loadu_ps(xs[6] + i), b3 = _mm_loadu_ps(xs[7] + i);
            _MM_TRANSPOSE4_PS(b0, b1, b2, b3);
            step(b0, lpB, f0, rB, drB, gB, dgB);
            step(b1, lpB, f1, rB, drB, gB, dgB);
            step(b2, lpB, f2, rB, drB, gB, dgB);
            step(b3, lpB, f3, rB, drB, gB, dgB);
            _MM_TRANSPOSE4_PS(b0, b1, b2, b3);
            _mm_storeu_ps(ys[4] + i, b0);
            _mm_storeu_ps(ys[5] + i, b1);
            _mm_storeu_ps(ys[6] + i, b2);
            _mm_storeu_ps(ys[7] + i, b3);
        }
        f0 = _mm_add_ps(f0, four); // (whole numbers: exact)
        f1 = _mm_add_ps(f1, four);
        f2 = _mm_add_ps(f2, four);
        f3 = _mm_add_ps(f3, four);
    }
    _mm_store_ps(q.lp, lpA);
    _mm_store_ps(q.lp + 4, lpB);
#endif
    for (; i < n; ++i)
    {
        const float f = (float)(i + 1);
        for (int j = 0; j < lanes; ++j)
        {
            const float x = xs[j][i];
            const float l = q.lp[j] * k1 + a * x;
            q.lp[j] = l;
            ys[j][i] = (l + (q.r0[j] + q.dr[j] * f) * (x - l)) * (q.g0[j] + q.dg[j] * f);
        }
    }
}

/** the early reflections of one group of slots, into the group's own bus */
void OrganEngine::renderErGroup(int group) noexcept
{
    // (the taps' own gains back, before the geometry may be worked out again: the pattern and the
    // walls go on top afterwards)
    auto tapsToBase = [](ErSlot &s)
    {
        for (int i = 0; i < s.numTaps; ++i)
            s.taps[(size_t)i].g1 = s.taps[(size_t)i].gb;
    };
    auto &w = erWork[(size_t)group];
    const EngineParams &p = *erJob.p;
    const int n = erJob.n, K = erJob.K;
    const float inv = erJob.inv, shelfA = erJob.shelfA;
    const bool iceOn = erJob.ice;
    w.active = 0;
    w.used = false;
    const size_t first = (size_t)group * (size_t)kErGroupSlots,
                 last = juce::jmin(erSlots.size(), first + (size_t)kErGroupSlots);
    bool any = false;
    for (size_t si = first; si < last; ++si)
        any = any || erSlots[si].active;
    if (!any)
        return;
    w.used = true;
    float *y = w.y.data();
    std::array<float *, 20> busP{};
    for (int c = 0; c < 20; ++c)
        busP[(size_t)c] = w.bus.data() + (size_t)c * (size_t)n;
    std::fill_n(w.bus.data(), (size_t)(iceOn ? 20 : K) * (size_t)n, 0.0f);
    for (size_t si = first; si < last; ++si)
    {
        auto &s = erSlots[si];
        if (!s.active)
            continue;
        ++w.active;
        w.slotIndex = (int)si;
        if (s.voice >= 0)
        {
            const auto &v = voices[(size_t)s.voice];
            if (v.active && v.erSlot == (int)si)
            {
                const int vr = juce::jlimit(0, kNumRooms - 1, p.stopRoom[(size_t)v.stop]);
                const bool wasFresh = s.fresh;
                tapsToBase(s);
                updateSlotTaps(s, w, v.erPos, v.erBase, p, roomsEr[(size_t)vr], &roomsNow[(size_t)vr],
                               v.hasBody ? &v.bodyPos : nullptr);
                applyTapLive(s, vr, v.erFace, v.erPat, wasFresh);
            }
            else
            {
                s.voice = -1;
                s.drain = kErRing;
            }
        }
        else if (s.noiseVoice >= 0)
        {
            const auto &nv = noise[(size_t)s.noiseVoice];
            if (nv.active && nv.erSlot == (int)si)
            {
                const bool wasFresh = s.fresh;
                tapsToBase(s);
                updateSlotTaps(s, w, nv.where, 1.0f, p, roomsEr[0]);
                applyTapLive(s, 0, 0.0f, 0.0f, wasFresh);
            }
            else
            {
                s.noiseVoice = -1;
                s.drain = kErRing;
            }
        }
        else if (s.input >= kModalInput)
        {
            const auto &mv = modalVoices[(size_t)juce::jlimit(0, kModalVoices - 1, s.input - kModalInput)];
            if (mv.on && mv.src.erSlot == (int)si)
            {
                const bool wasFresh = s.fresh;
                tapsToBase(s);
                updateSlotTaps(s, w, mv.src.pos, 1.0f, p, roomsEr[(size_t)mv.room]);
                applyTapLive(s, mv.room, 0.0f, 0.0f, wasFresh);
            }
            else
            {
                s.input = -1;
                s.drain = kErRing;
            }
        }
        else if (s.input >= 0)
        {
            const bool vox = s.input >= kVoxInput;
            const auto &is = vox ? voxSrc[(size_t)juce::jlimit(0, kVoxSources - 1, s.input - kVoxInput)] : inSrc[(size_t)juce::jmin(s.input, 1)];
            if ((vox ? voxRunning : inRunning) && is.erSlot == (int)si)
            {
                const int ir = juce::jlimit(0, kNumRooms - 1, vox ? p.vox.room : p.inputRoom);
                const bool wasFresh = s.fresh;
                tapsToBase(s);
                updateSlotTaps(s, w, is.pos, 1.0f, p, roomsEr[(size_t)ir]);
                applyTapLive(s, ir, 0.0f, 0.0f, wasFresh);
            }
            else
            {
                s.input = -1;
                s.drain = kErRing;
            }
        }
        else if ((s.drain -= n) <= 0)
        {
            s.active = false;
            continue;
        }

        float *ring = erRing.data() + si * (size_t)kErRing;
        // the audible taps, sorted by how many channels they are encoded to (first reflections up
        // to 3rd order, later ones at 1st order), then rendered four at a time: four independent
        // filters per sample, and the four results mixed into the channels in one pass
        int hi[kMaxTaps], lo[kMaxTaps], nHi = 0, nLo = 0;
        float reach = 0.0f;
        for (int ti = 0; ti < s.numTaps; ++ti)
        {
            auto &t = s.taps[(size_t)ti];
            if (std::abs(t.g0) < 3.0e-5f && std::abs(t.g1) < 3.0e-5f) // (a figure-eight's rear lobe is negative)
            {
                t.d0 = t.d1;
                t.g0 = t.g1;
                t.r0 = t.r1;
                continue;
            } // below -90 dB
            reach = juce::jmax(reach, t.d0, t.d1);
            if (t.ch > 4)
                hi[nHi++] = ti;
            else
                lo[nLo++] = ti;
        }
        if (!s.ringClean)
        {
            // (a sound that has only just begun: the ring before it still holds the slot's last one)
            const uint32_t age = erClock - s.cleanFrom;
            const uint32_t need = (uint32_t)juce::jmin(kErRing - 2 * kSubBlock, (int)reach + 8);
            if (age >= (uint32_t)kErRing)
                s.ringClean = true;
            else if (need > age)
            {
                clearRing(ring, kErRing, erClock - need, (int)(need - age));
                s.cleanFrom = erClock - need;
            }
        }
        for (int list = 0; list < 2; ++list)
        {
            const int *idx = list == 0 ? hi : lo;
            const int cnt = list == 0 ? nHi : nLo;
            for (int g0i = 0; g0i < cnt; g0i += 8)
            {
                const int J = juce::jmin(8, cnt - g0i), lanes = J > 4 ? 8 : 4;
                ErTap *tp[8]{};
                float *xs[8];
                float *ys[8];
                for (int j = 0; j < 8; ++j)
                {
                    xs[j] = y + (size_t)j * (size_t)n;
                    ys[j] = y + (size_t)(8 + j) * (size_t)n;
                }
                int kc[2]{0, 0}; // (the channels of the first four and of the second four)
                for (int j = 0; j < J; ++j)
                {
                    auto &t = s.taps[(size_t)idx[g0i + j]];
                    tp[j] = &t;
                    kc[j / 4] = juce::jmax(kc[j / 4], juce::jmin(K, t.ch));
                    // the delayed signal (fractional delay ramped over the slice). Integer and
                    // fractional part of the delay kept apart: the clock itself grows without end,
                    // and as a float it would lose the fraction after a few minutes (aliasing, a
                    // high ringing)
                    float *x = xs[j];
                    const float dd = (t.d1 - t.d0) * inv;
                    if (dd == 0.0f)
                    {
                        // (the usual case: a reflection that stays put in this slice. The same
                        // arithmetic as below with one read position: a straight run through the
                        // ring the compiler can vectorise - the general loop was more than half of
                        // the reflections' time)
                        const int di = (int)t.d0;
                        const float fd = t.d0 - (float)di;
                        const uint32_t at0 = (erClock - (uint32_t)di) & (kErRing - 1);
                        if (at0 >= 1u && at0 + (uint32_t)n <= (uint32_t)kErRing)
                        {
                            const float *RYSUM_RESTRICT rb = ring + at0;
                            const float *RYSUM_RESTRICT ra = ring + at0 - 1;
                            float *RYSUM_RESTRICT xo = x;
                            for (int i = 0; i < n; ++i)
                                xo[i] = rb[i] + fd * (ra[i] - rb[i]);
                            continue;
                        }
                    }
                    for (int i = 0; i < n; ++i)
                    {
                        const float d = t.d0 + dd * (float)(i + 1);
                        const int di = (int)d;
                        const float fd = d - (float)di;
                        const uint32_t at = erClock + (uint32_t)i -
                                            (uint32_t)di; // read position + fd samples earlier
                        const float a = ring[(at - 1u) & (kErRing - 1)],
                                    b = ring[at & (kErRing - 1)];
                        x[i] = b + fd * (a - b);
                    }
                }
                for (int j = J; j < lanes; ++j)
                    std::fill_n(xs[j], n, 0.0f);
                // high shelf (one-pole low part), then the shelf's gain and the level, ramped
                {
                    ShelfLanes q;
                    for (int j = 0; j < J; ++j)
                    {
                        const auto &t = *tp[j];
                        q.lp[j] = t.lp;
                        q.r0[j] = t.r0;
                        q.dr[j] = (t.r1 - t.r0) * inv;
                        q.g0[j] = t.g0;
                        q.dg[j] = (t.g1 - t.g0) * inv;
                    }
                    shelfAndGain(q, xs, ys, lanes, shelfA, n);
                    for (int j = 0; j < J; ++j)
                        tp[j]->lp = q.lp[j];
                }
                static const float zeroEnc[kErCh]{};
                for (int q = 0; q < lanes; q += 4)
                {
                    const float *e[4];
                    for (int j = 0; j < 4; ++j)
                        e[j] = q + j < J ? tp[q + j]->enc.data() : zeroEnc;
                    const int k = kc[q / 4];
                    if (iceOn)
                        mixGroup4(list == 0 ? busP.data() : busP.data() + 16,
                                  list == 0 ? juce::jmin(k, 16) : juce::jmin(k, 4), ys + q, e, n);
                    else
                        mixGroup4(busP.data(), k, ys + q, e, n);
                }
                for (int j = 0; j < J; ++j)
                {
                    auto &t = *tp[j];
                    t.d0 = t.d1;
                    t.g0 = t.g1;
                    t.r0 = t.r1;
                }
            }
        }
    }
}

void OrganEngine::renderRoom(juce::AudioBuffer<float> &out, int n, const EngineParams &p)
{
    const auto &r = p.room;
    roomW = r.W();
    roomL = r.L();
    roomH = r.H();
    roomLx = r.listenerX;
    roomLy = r.listenerY;
    roomAbsW = r.absWalls;
    roomAbsF = r.absFloor;
    roomHighD = r.highDamp;
    roomScat = r.scatter;
    roomAir = p.air;
    roomOutOrder = order;
    roomOn = roomOnNow;
    // which rooms have sources (room 0 always: clicks, effects ...)
    int used = 1;
    for (int st = 0; st < kNumStops; ++st)
        used |= 1 << juce::jlimit(0, kNumRooms - 1, p.stopRoom[(size_t)st]);
    if (p.input.on)
        used |= 1 << juce::jlimit(0, kNumRooms - 1, p.inputRoom);
    if (p.vox.on || voxRunning)
        used |= 1 << juce::jlimit(0, kNumRooms - 1, p.vox.room);
    {
        // (a Saal behind a door of a Saal in use needs its late reverb too: the processor builds the
        // responses of these)
        int behind = 0;
        for (int ri = 0; ri < kNumRooms; ++ri)
        {
            const auto &d = p.doors[(size_t)ri];
            if (((used >> ri) & 1) && d.to >= 0 && d.to < kNumRooms && d.to != ri)
                behind |= 1 << d.to;
        }
        roomsUsed = used | behind;
    }
    for (int ri = 0; ri < kNumRooms; ++ri)
    {
        auto &rr = roomsNow[(size_t)ri];
        rr = p.roomAt(ri);
        finishPlan(rr,
                   getDrawnPlan(ri)); // (the shape amount may be modulated: the plan of this block)
        auto &h = heard[(size_t)ri];
        h.W = rr.W();
        h.L = rr.L();
        h.H = rr.H();
        h.Lx = rr.listenerX;
        h.Ly = rr.listenerY;
        {
            // Unmoeglicher Raum: the late reverb of a room of another size; nearer than three
            // metres to a wall it grows (and gets louder) the closer the listener comes
            const auto &lv = p.live;
            float scale = juce::jlimit(0.25f, 8.0f, lv.roomHear), wallGain = 1.0f;
            if (lv.wallPull > 0.0001f)
            {
                const Vec3f lp = listenerPos(rr);
                const float x = lp.x + walkX, y = lp.y + walkY;
                const float d = juce::jmax(0.0f, juce::jmin(juce::jmin(x, rr.W() - x), juce::jmin(y, rr.L() - y)));
                float nearWall = juce::jlimit(0.0f, 1.0f, 1.0f - d / 3.0f);
                nearWall *= nearWall;
                scale *= 1.0f + 3.0f * lv.wallPull * nearWall;
                wallGain = 1.0f + 1.5f * lv.wallPull * nearWall;
            }
            auto &sm = tailScaleSm[(size_t)ri];
            const float k = 1.0f - std::exp(-(float)n / (0.3f * (float)sr));
            sm += k * (scale - sm);
            if (std::abs(sm - scale) < 1.0e-4f)
                sm = scale;
            wallGainNow[(size_t)ri] += k * (wallGain - wallGainNow[(size_t)ri]);
            if (std::abs(wallGainNow[(size_t)ri] - wallGain) < 1.0e-4f)
                wallGainNow[(size_t)ri] = wallGain;
            h.tailScale = sm;
        }
        // the reflections are heard from where the listener has walked to (the late reverb stays
        // that of the usual place)
        roomsEr[(size_t)ri] = rr;
        roomsEr[(size_t)ri].listenerZ = walkZ; // (the reflections are heard from the ears' height)
        if (liveWalk && !rr.box() && rr.plan.n >= 3)
        {
            // a shaped room: the listener walks there and slides along the walls - pushed back onto
            // the nearest wall instead, it would jump at the inner corners (and every reflection
            // with it: a click)
            const auto geo = planGeo(rr);
            const Vec3f home = listenerPos(rr);
            auto &sp = walkSlid[(size_t)ri];
            if (!walkSlidOk[(size_t)ri])
            {
                sp = home;
                walkSlidOk[(size_t)ri] = true;
            } // starts walking: from the usual place
            else if (!planFree(geo, sp.x, sp.y, 0.28f))
                keepInsidePlan(
                    geo, sp.x, sp.y,
                    0.3f); // (the room changed under the listener: a nudge, not a restart)
            planSlide(geo, sp.x, sp.y, home.x + walkX, home.y + walkY, 0.3f,
                      juce::jmax(0.02f, 40.0f * (float)n / (float)sr)); // (at most 40 m/s: a sprint stays with its sound)
            roomsEr[(size_t)ri].listenerX = juce::jlimit(0.0f, 1.0f, sp.x / rr.W());
            roomsEr[(size_t)ri].listenerY = juce::jlimit(0.0f, 1.0f, sp.y / rr.L());
        }
        else if (liveWalk)
        {
            walkSlidOk[(size_t)ri] = false;
            roomsEr[(size_t)ri].listenerX =
                juce::jlimit(0.02f, 0.98f, rr.listenerX + walkX / rr.W());
            roomsEr[(size_t)ri].listenerY =
                juce::jlimit(0.02f, 0.98f, rr.listenerY + walkY / rr.L());
        }
        else
            walkSlidOk[(size_t)ri] = false;
        erListener[(size_t)ri] = listenerPos(roomsEr[(size_t)ri]);
        if (!roomsEr[(size_t)ri].box())
            erGeo[(size_t)ri] = planGeo(roomsEr[(size_t)ri]);
        {
            // the room keyboard: the surfaces its held keys take out (floor, ceiling, the wall in
            // a key's direction from the listener), over the glide time
            std::array<float, kMaxSurf> T;
            T.fill(1.0f);
            const auto &rk = p.roomKeys;
            T[(size_t)kSurfFloor] = 1.0f - juce::jlimit(0.0f, 1.0f, rk.floorDepth);
            T[(size_t)kSurfCeiling] = 1.0f - juce::jlimit(0.0f, 1.0f, rk.ceilingDepth);
            // ... and what is open of the Saal for good (a courtyard, a ruin, a field)
            {
                const auto &op = p.opens[(size_t)juce::jlimit(0, 3, ri)];
                if (op.shape > 0)
                    for (int sfc = 0; sfc < kMaxSurf; ++sfc)
                        T[(size_t)sfc] = juce::jmin(T[(size_t)sfc], 1.0f - openGone(op.shape, op.amount, sfc));
            }
            for (int k = 0; k < juce::jmin(rk.numWalls, EngineParams::RoomKeys::kMax); ++k)
            {
                const int wi = wallToward(ri, rk.wallAz[(size_t)k]);
                if (wi >= 0 && kSurfWall0 + wi < kMaxSurf)
                    T[(size_t)(kSurfWall0 + wi)] =
                        juce::jmin(T[(size_t)(kSurfWall0 + wi)],
                                   1.0f - juce::jlimit(0.0f, 1.0f, rk.wallDepth[(size_t)k]));
            }
            const float kk =
                1.0f - std::exp(-(float)juce::jmax(1, n) / (juce::jmax(0.005f, rk.glide) * (float)sr));
            auto &keep = wallKeep[(size_t)ri];
            bool open = false;
            uint32_t gone = 0;
            for (int sfc = 0; sfc < kMaxSurf; ++sfc)
            {
                float &kv = keep[(size_t)sfc];
                kv += kk * (T[(size_t)sfc] - kv);
                if (std::abs(kv - T[(size_t)sfc]) < 1.0e-4f)
                    kv = T[(size_t)sfc];
                open = open || kv < 0.9999f;
                if (kv < 0.5f)
                    gone |= 1u << sfc;
            }
            wallsOpen[(size_t)ri] = open;
            wallsGone[(size_t)ri].store(gone, std::memory_order_relaxed);
            for (int sfc = 0; sfc < kMaxSurf; ++sfc)
                wallGoneNow[(size_t)ri][(size_t)sfc].store(1.0f - keep[(size_t)sfc],
                                                           std::memory_order_relaxed);
        }
        h.absW = rr.absWalls;
        h.absF = rr.absFloor;
        h.highD = rr.highDamp;
        h.scat = rr.scatter;
        h.shape = rr.shape;
        h.shapeAmt = rr.shapeAmt;
    }
    ++erBlockCount;
    erBlockN = juce::jmax(1, n);
    if (!roomOnNow || n <= 0)
    {
        erClock += (uint32_t)juce::jmax(0, n);
        for (int ri = 0; ri < kNumRooms; ++ri)
        {
            auto &R = rt[(size_t)ri];
            R.tailGain = 0.0f;
            R.tailWasOn = false;
            resetFdn(R);
            R.convRingOut = R.fdnRingOut = 0;
            R.running = false;
            tailSerialInUseR[(size_t)ri] = R.tail.oldestSerialInUse();
        }
        erActive = 0;
        roomTailSeconds.store(0.0f, std::memory_order_relaxed);
        tailLevelNow.store(-120.0f, std::memory_order_relaxed);
        for (auto &R : rt)
            R.tailEnergy = 0.0;
        tailSerialInUse = rt[0].tail.oldestSerialInUse();
        return;
    }
    const int K = juce::jmin(
        usedChannels, order == 0 ? 2 : (juce::jmin(order, 3) + 1) * (juce::jmin(order, 3) + 1));
    const float inv = 1.0f / (float)n;

    // ---- early reflections
    const double profT3 = profOn ? juce::Time::getMillisecondCounterHiRes() : 0.0;
    const float shelfA
 = 1.0f - std::exp(-juce::MathConstants<float>::twoPi * 2500.0f / (float)sr);
    int activeCount = 0;
    // "Eis": the reflections are collected (first ones up to 3rd order, later ones at 1st order),
    // made dispersive, added
    const bool iceOn = p.ice > 1.0e-4f && n <= maxBlock && (int)iceBus.size() >= 20 * n;
    if (iceOn && !iceWasOn)
    {
        iceHi.reset();
        iceLo.reset();
    }
    std::array<float *, 20> busP{};
    if (iceOn)
    {
        for (int c = 0; c < 20; ++c)
            busP[(size_t)c] = iceBus.data() + (size_t)c * (size_t)n;
        std::fill_n(iceBus.data(), (size_t)20 * (size_t)n, 0.0f);
    }
    // (in groups of slots, each into its own bus: AudioWorkers spreads them over the threads)
    {
        int sounding = 0;
        for (const auto &s : erSlots)
            sounding += s.active ? 1 : 0;
        erJob.p = &p;
        erJob.n = n;
        erJob.K = K;
        erJob.inv = inv;
        erJob.shelfA = shelfA;
        erJob.ice = iceOn;
        // (a few sounds are done sooner than the helpers are woken)
        const int want = p.audioThreads > 0 ? p.audioThreads : AudioWorkers::wantedThreads();
        audioWorkers->run(
            kErGroups, [](void *self, int g) { static_cast<OrganEngine *>(self)->renderErGroup(g); },
            this, sounding >= 8 ? want : 1);
        const int busCh = iceOn ? 20 : K;
        float *const *dst = iceOn ? busP.data() : out.getArrayOfWritePointers();
        for (auto &w : erWork)
        {
            if (!w.used)
                continue;
            activeCount += w.active;
            for (int c = 0; c < busCh; ++c)
                juce::FloatVectorOperations::add(dst[c], w.bus.data() + (size_t)c * (size_t)n, n);
            if (profOn)
                prof[5] += w.geoMs;
            w.geoMs = 0.0;
        }
    }
    erActive = activeCount;
    if (profOn)
        prof[3] += juce::Time::getMillisecondCounterHiRes() - profT3;
    ProfScope profTail(profOn, prof[4]);
    if (iceOn)
    {
        // all-pass chains: the later reflections (longer ways) disperse more; 'iceLen' sets how
        // long a chirp is
        const float a = -juce::jmap(juce::jlimit(0.0f, 1.0f, p.iceLen), 0.55f, 0.95f);
        const int Khi = juce::jmin(K, 16), Klo = juce::jmin(K, 4);
        // "Eis" 0..1: from the plain reflections to only the chirps
        const float wet = juce::jlimit(0.0f, 1.0f, p.ice);
        for (int c = 0; c < Khi; ++c)
            juce::FloatVectorOperations::addWithMultiply(out.getWritePointer(c), busP[(size_t)c],
                                                         1.0f - wet, n);
        for (int c = 0; c < Klo; ++c)
            juce::FloatVectorOperations::addWithMultiply(out.getWritePointer(c),
                                                         busP[(size_t)(16 + c)], 1.0f - wet, n);
        iceHi.process(busP.data(), Khi, n, 64, a);
        iceLo.process(busP.data() + 16, Klo, n, 96, a);
        for (int c = 0; c < Khi; ++c)
            juce::FloatVectorOperations::addWithMultiply(out.getWritePointer(c), busP[(size_t)c],
                                                         wet, n);
        for (int c = 0; c < Klo; ++c)
            juce::FloatVectorOperations::addWithMultiply(out.getWritePointer(c),
                                                         busP[(size_t)(16 + c)], wet, n);
    }
    iceWasOn = iceOn;

    // ---- late reverb, one per room in use. The decay comes from the ray tracer (the processor
    // builds the responses in the background); two ways to make the tail: convolution with a
    // synthesised response, or a feedback delay network.
    const int tailCh = juce::jmin(usedChannels, kMaxAmbiChannels);
    std::array<float *, kMaxAmbiChannels> o{};
    for (int c = 0; c < tailCh; ++c)
        o[(size_t)c] = out.getWritePointer(c);
    // room 0 hears everything that is not in one of the other rooms
    {
        float *in0 = room0In.data();
        std::copy_n(roomSend[0].data() + roomOffset, n, in0);
        for (int ri = 1; ri < kNumRooms; ++ri)
            if ((used >> ri) & 1)
                juce::FloatVectorOperations::subtract(in0, rt[(size_t)ri].send.data() + roomOffset,
                                                      n);
    }
    // doors: what sounds in a Saal goes through its door into the Saal behind it; the late reverb
    // of that Saal comes back through the door, from where the door is. A Saal behind a door is
    // rendered into scratch: heard directly only if it has sound of its own.
    constexpr float kDoorIn = 0.5f, kDoorOut = 0.7f;
    std::array<bool, kNumRooms> doorFed{}, doorTarget{};
    std::array<float, kNumRooms> doorG0{}, doorG1{};
    bool anyDoor = false;
    if (n <= kDoorCap && (int)doorOut.size() >= kNumRooms * kMaxAmbiChannels * kDoorCap &&
        (int)doorIn.size() >= kNumRooms * kDoorCap)
    {
        const float kd = 1.0f - std::exp(-(float)n / (0.03f * (float)sr));
        for (int ri = 0; ri < kNumRooms; ++ri)
        {
            const auto &d = p.doors[(size_t)ri];
            const int to = d.to >= 0 && d.to < kNumRooms && d.to != ri ? d.to : -1;
            // (another Saal behind the door: it shuts first, then opens onto the new one)
            if (to != doorToNow[(size_t)ri] && doorOpenSm[(size_t)ri] < 1.0e-4f)
            {
                doorToNow[(size_t)ri] = to;
                doorOpenSm[(size_t)ri] = 0.0f;
            }
            const float target =
                to >= 0 && to == doorToNow[(size_t)ri] ? juce::jlimit(0.0f, 1.0f, d.open) : 0.0f;
            float &sm = doorOpenSm[(size_t)ri];
            doorG0[(size_t)ri] = sm;
            sm += kd * (target - sm);
            if (std::abs(sm - target) < 1.0e-5f)
                sm = target;
            doorG1[(size_t)ri] = sm;
            const int t = doorToNow[(size_t)ri];
            if (t >= 0 && (doorG0[(size_t)ri] > 0.0f || doorG1[(size_t)ri] > 0.0f))
            {
                anyDoor = true;
                doorTarget[(size_t)t] = true;
            }
        }
        if (anyDoor)
        {
            std::fill(doorIn.begin(), doorIn.end(), 0.0f);
            for (int t = 0; t < kNumRooms; ++t)
                if (doorTarget[(size_t)t])
                    std::fill_n(doorOut.data() + (size_t)t * (size_t)kMaxAmbiChannels * (size_t)kDoorCap,
                                (size_t)kMaxAmbiChannels * (size_t)kDoorCap, 0.0f);
            for (int ri = 0; ri < kNumRooms; ++ri)
            {
                const int t = doorToNow[(size_t)ri];
                if (t < 0 || !((used >> ri) & 1) ||
                    (doorG0[(size_t)ri] <= 0.0f && doorG1[(size_t)ri] <= 0.0f))
                    continue;
                const float *src = ri == 0 ? room0In.data() : rt[(size_t)ri].send.data() + roomOffset;
                float *dst = doorIn.data() + (size_t)t * (size_t)kDoorCap;
                const float a = kDoorIn * doorG0[(size_t)ri], b = kDoorIn * doorG1[(size_t)ri];
                for (int i = 0; i < n; ++i)
                    dst[i] += src[i] * (a + (b - a) * (float)(i + 1) * inv);
                doorFed[(size_t)t] = true;
            }
        }
    }
    float usedRoomsTail = 0.0f;
    float tailLevelMax = -120.0f; // (the 3D Saal's fog)
    for (int ri = 0; ri < kNumRooms; ++ri)
    {
        auto &R = rt[(size_t)ri];
        auto rm = roomsNow[(size_t)ri];
        {
            // (the late reverb's room: "Unmoeglicher Raum")
            const float ts = tailScaleSm[(size_t)ri];
            if (ts != 1.0f)
            {
                rm.width *= ts;
                rm.length *= ts;
                rm.height *= ts;
            }
        }
        const bool own = (used >> ri) & 1, fed = doorFed[(size_t)ri];
        if (!own && !fed)
        {
            // not used (any more): rings out with a silent input, then rests
            if (!R.running)
            {
                tailSerialInUseR[(size_t)ri] = R.tail.oldestSerialInUse();
                continue;
            }
        }
        R.running = true;
        const float *in = own ? (ri == 0 ? room0In.data() : R.send.data() + roomOffset)
                              : zeroIn.data();
        if (fed)
        {
            // (what comes through a door, with the room's own sound)
            float *din = doorIn.data() + (size_t)ri * (size_t)kDoorCap;
            if (own)
                juce::FloatVectorOperations::add(din, in, n);
            in = din;
        }
        // a Saal behind a door: into scratch (see the doors above)
        std::array<float *, kMaxAmbiChannels> oScr{};
        const bool scr = doorTarget[(size_t)ri];
        if (scr)
            for (int c = 0; c < kMaxAmbiChannels; ++c)
                oScr[(size_t)c] =
                    doorOut.data() + ((size_t)ri * (size_t)kMaxAmbiChannels + (size_t)c) * (size_t)kDoorCap;
        float *const *oo = scr ? oScr.data() : tailBus != nullptr ? tailBus : o.data();
        const TailIR *ir = R.tail.current();
        float rtL = ir != nullptr ? ir->rtLow : eyringRt(rm, false, p.air);
        float rtH = ir != nullptr ? ir->rtHigh : eyringRt(rm, true, p.air);
        {
            // surfaces taken out by the room keyboard: the sound leaves there, the room rings
            // shorter (and so quieter). The processor builds the response anew without them (a
            // fraction of a second later); until then the decay is scaled by what the response in
            // use does not yet know.
            bool builtOpen = false;
            std::array<float, kMaxSurf> builtKeep;
            for (int sfc = 0; sfc < kMaxSurf; ++sfc)
            {
                const float g = ir != nullptr ? ir->gone[(size_t)sfc] : 0.0f;
                builtKeep[(size_t)sfc] = 1.0f - g;
                builtOpen = builtOpen || g > 0.0f;
            }
            if (wallsOpen[(size_t)ri] || builtOpen)
            {
                float fL = 1.0f, fH = 1.0f, bL = 1.0f, bH = 1.0f;
                openedRt(rm, wallKeep[(size_t)ri], fL, fH);
                if (builtOpen)
                    openedRt(rm, builtKeep, bL, bH);
                rtL = juce::jlimit(0.05f, 30.0f, rtL * fL / juce::jmax(0.03f, bL));
                rtH = juce::jlimit(0.05f, 30.0f, rtH * fH / juce::jmax(0.03f, bH));
            }
        }
        const float V = roomVolume(rm);
        const float rc = juce::jmax(0.2f, 0.057f * std::sqrt(V / rtL)); // critical distance
        heard[(size_t)ri].rtLow = rtL;
        heard[(size_t)ri].rtHigh = rtH;
        usedRoomsTail = juce::jmax(usedRoomsTail,
                                   rm.tailModel == 1 ? juce::jmin(30.0f, 1.5f * rtL)
                                   : ir != nullptr   ? (float)ir->length / (float)sr
                                                     : 1.25f * rtL);
        if (ri == 0)
        {
            roomRtLow = rtL;
            roomRtHigh = rtH;
            roomCritDist = rc;
        }
        // reverberant level from the critical distance, softly capped at +4 dB so very long, hard
        // rooms do not drown everything
        const bool usedNow = own || fed;
        const bool useFdn = rm.tailModel == 1;
        // (a room no source plays into any more: its input is silent, and what it holds rings out
        //  at the level it had - the gain sits on the reverb's output, so turning it down would cut
        //  the tail off instead of letting it decay)
        if (!usedNow && R.wasUsed)
            R.idleLeft = juce::jmax(ir != nullptr ? ir->length : TailIR::roomMaxLength(sr),
                                    (int)(juce::jmin(30.0f, 1.5f * juce::jmax(rtL, 0.1f)) * (float)sr));
        R.wasUsed = usedNow;
        const float level = usedNow
                                ? juce::jmin(1.6f, distanceGain(rc, distAmountNow)) * rm.tailGain * wallGainNow[(size_t)ri]
                                : (useFdn ? R.fdnLevelLast : R.tailGain);
        {
            // the late energy: what is fed in (times the reverb's level) and decaying 60 dB in RT60;
            // normalised so a steady input reads as its own level
            double e = 0.0;
            for (int i = 0; i < n; ++i)
                e += (double)in[i] * (double)in[i];
            const double rt = juce::jmax(0.05, (double)rtL), dec = std::exp(-13.815510558 * (double)n / (sr * rt));
            R.tailEnergy = R.tailEnergy * dec + e * (double)(level * level);
            const double steady = juce::jmax(1.0, (double)n / juce::jmax(1.0e-9, 1.0 - dec));
            tailLevelMax = juce::jmax(tailLevelMax, (float)(10.0 * std::log10(R.tailEnergy / steady + 1.0e-12)));
        }
        if (useFdn != (R.lastTailModel == 1))
        {
            // switched: the other one keeps ringing out with a silent input
            if (useFdn)
                R.convRingOut = ir != nullptr ? ir->length : TailIR::roomMaxLength(sr);
            else
                R.fdnRingOut = (int)(juce::jmin(30.0f, 1.5f * juce::jmax(rtL, 0.1f)) * (float)sr);
            R.lastTailModel = useFdn ? 1 : 0;
        }
        if (!useFdn || R.convRingOut > 0)
        {
            if (!R.tailWasOn)
            {
                R.tail.reset();
                R.tailWasOn = true;
            }
            const float g0 = R.tailGain,
                        g1 = useFdn ? g0
                                    : g0 + (level - g0) *
                                               (1.0f - std::exp(-(float)n / (0.05f * (float)sr)));
            R.tailGain = g1;
            // the response has unit energy (W)
            R.tail.process(useFdn ? zeroIn.data() : in, oo, tailCh, n, g0, g1);
            if (useFdn && (R.convRingOut -= n) <= 0)
            {
                R.convRingOut = 0;
                R.tailWasOn = false;
                R.tailGain = 0.0f;
            }
        }
        if (useFdn && R.convRingOut == 0)
            R.tail.adoptLatest(); // keeps the ray-traced decay current for the FDN
        if (useFdn || R.fdnRingOut > 0)
        {
            // ringing out: the same room level as while it was on (not its own output gain - that
            // would compound)
            if (useFdn)
                R.fdnLevelLast = level;
            renderFdn(R, oo, K, useFdn ? in : zeroIn.data(), n, rtL, rtH, R.fdnLevelLast, rm);
            if (!useFdn && (R.fdnRingOut -= n) <= 0)
            {
                R.fdnRingOut = 0;
                resetFdn(R);
            }
        }
        // an unused room stops once its tail has faded
        if (!usedNow)
            R.idleLeft = juce::jmax(0, R.idleLeft - n);
        if (!usedNow && R.idleLeft == 0 && R.convRingOut == 0 && R.fdnRingOut == 0)
        {
            R.tailGain = 0.0f;
            R.tailWasOn = false;
            resetFdn(R);
            R.running = false;
        }
        if (scr && own)
            for (int c = 0; c < tailCh; ++c)
                juce::FloatVectorOperations::add(tailBus != nullptr ? tailBus[c] : o[(size_t)c], oScr[(size_t)c], n);
        tailSerialInUseR[(size_t)ri] = R.tail.oldestSerialInUse();
    }
    if (anyDoor)
        for (int ri = 0; ri < kNumRooms; ++ri)
        {
            const int t = doorToNow[(size_t)ri];
            if (t < 0 || (doorG0[(size_t)ri] <= 0.0f && doorG1[(size_t)ri] <= 0.0f))
                continue;
            // the Saal behind, through the door: its W (stereo: the middle), from the door's
            // direction as the listener in this Saal sees it, blurred to the door's size
            const float *t0 = doorOut.data() + (size_t)t * (size_t)kMaxAmbiChannels * (size_t)kDoorCap;
            float mono[kDoorCap];
            if (order == 0)
                for (int i = 0; i < n; ++i)
                    mono[i] = 0.70710678f * (t0[i] + t0[(size_t)kDoorCap + (size_t)i]);
            else
                std::copy_n(t0, n, mono);
            const Vec3f L = erListener[(size_t)ri], D = doorPoint(ri, p.doors[(size_t)ri].wall);
            const float dx = D.x - L.x, dy = D.y - L.y, dz = D.z - L.z;
            const float rh = std::sqrt(dx * dx + dy * dy), dist = std::sqrt(rh * rh + dz * dz);
            const float az = juce::radiansToDegrees(std::atan2(-dx, dy)),
                        el = juce::radiansToDegrees(std::atan2(dz, juce::jmax(1.0e-4f, rh)));
            float e[kMaxAmbiChannels]{};
            if (order == 0)
                encodeStereo(az, e);
            else
            {
                encodeAmbiX(az, el, order, e);
                const float sg = std::atan(1.2f / juce::jmax(0.5f, dist)), s2 = sg * sg;
                for (int l = 1; l <= juce::jmin(order, kMaxOrder); ++l)
                {
                    const float a = std::exp(-0.5f * (float)(l * (l + 1)) * s2);
                    for (int c = l * l; c < (l + 1) * (l + 1); ++c)
                        e[c] *= a;
                }
            }
            const float a = kDoorOut * doorG0[(size_t)ri], b = kDoorOut * doorG1[(size_t)ri];
            for (int c = 0; c < tailCh; ++c)
            {
                if (std::abs(e[c]) < 1.0e-7f)
                    continue;
                float *dst = o[(size_t)c];
                for (int i = 0; i < n; ++i)
                    dst[i] += e[c] * mono[i] * (a + (b - a) * (float)(i + 1) * inv);
            }
        }
    roomTailSeconds.store(usedRoomsTail, std::memory_order_relaxed);
    tailLevelNow.store(juce::jmax(-120.0f, tailLevelMax), std::memory_order_relaxed);
    tailSerialInUse = rt[0].tail.oldestSerialInUse();
    erClock += (uint32_t)n;
}

int OrganEngine::wallToward(int room, float azDeg) const noexcept
{
    room = juce::jlimit(0, kNumRooms - 1, room);
    const auto &rr = roomsEr[(size_t)room];
    const Vec3f L = erListener[(size_t)room];
    const float a = juce::degreesToRadians(azDeg), dx = -std::sin(a), dy = std::cos(a);
    float best = 1.0e9f;
    int wi = -1;
    if (rr.box())
    {
        auto tryWall = [&](int i, float t)
        {
            if (t > 0.0f && t < best)
            {
                best = t;
                wi = i;
            }
        };
        if (dy < -1.0e-6f)
            tryWall(0, -L.y / dy);
        if (dx > 1.0e-6f)
            tryWall(1, (rr.W() - L.x) / dx);
        if (dy > 1.0e-6f)
            tryWall(2, (rr.L() - L.y) / dy);
        if (dx < -1.0e-6f)
            tryWall(3, -L.x / dx);
        return wi;
    }
    const auto &g = erGeo[(size_t)room];
    for (int i = 0; i < g.n; ++i)
    {
        // the ray L + t d meets the wall a + u (b - a)
        const auto &w = g.w[(size_t)i];
        const float sx = w.bx - w.ax, sy = w.by - w.ay;
        const float den = dx * sy - dy * sx;
        if (std::abs(den) < 1.0e-9f)
            continue;
        const float ox = w.ax - L.x, oy = w.ay - L.y;
        const float t = (ox * sy - oy * sx) / den, u = (ox * dy - oy * dx) / den;
        if (t > 1.0e-4f && u >= -1.0e-4f && u <= 1.0f + 1.0e-4f && t < best)
        {
            best = t;
            wi = i;
        }
    }
    return wi;
}

Vec3f OrganEngine::doorPoint(int room, int wall) const noexcept
{
    room = juce::jlimit(0, kNumRooms - 1, room);
    const auto &rr = roomsEr[(size_t)room];
    const float z = juce::jmin(1.6f, 0.45f * rr.H());
    if (rr.box())
    {
        const float W = rr.W(), L = rr.L();
        switch (((wall % 4) + 4) % 4)
        {
        case 0:
            return {0.5f * W, 0.0f, z};
        case 1:
            return {W, 0.5f * L, z};
        case 2:
            return {0.5f * W, L, z};
        default:
            return {0.0f, 0.5f * L, z};
        }
    }
    const auto &g = erGeo[(size_t)room];
    if (g.n <= 0)
        return {0.5f * rr.W(), rr.L(), z};
    const auto &w = g.w[(size_t)(((wall % g.n) + g.n) % g.n)];
    return {0.5f * (w.ax + w.bx), 0.5f * (w.ay + w.by), z};
}

void OrganEngine::openedRt(const RoomParams &rm, const std::array<float, kMaxSurf> &keep,
                           float &fLow, float &fHigh) const noexcept
{
    // Sabine: the decay time goes with the volume over the absorption. A surface taken out
    // absorbs everything that reaches it.
    fLow = fHigh = 1.0f;
    const auto ab = SurfAbs::from(rm);
    const float W = rm.W(), L = rm.L(), H = rm.H();
    float area[kMaxSurf]{};
    if (rm.box())
    {
        area[kSurfFloor] = area[kSurfCeiling] = W * L;
        area[kSurfWall0 + 0] = area[kSurfWall0 + 2] = W * H;
        area[kSurfWall0 + 1] = area[kSurfWall0 + 3] = L * H;
    }
    else
    {
        const auto g = planGeo(rm);
        area[kSurfFloor] = area[kSurfCeiling] = g.area;
        for (int i = 0; i < g.n && kSurfWall0 + i < kMaxSurf; ++i)
            area[kSurfWall0 + i] = g.w[(size_t)i].len * H;
    }
    float aL = 0.0f, aH = 0.0f, oL = 0.0f, oH = 0.0f;
    for (int sfc = 0; sfc < kMaxSurf; ++sfc)
    {
        const float lo = ab.low[(size_t)sfc], hi = ab.high[(size_t)sfc], A = area[sfc];
        const float gone = 1.0f - keep[(size_t)sfc];
        aL += lo * A;
        aH += hi * A;
        oL += gone * A * (1.0f - lo);
        oH += gone * A * (1.0f - hi);
    }
    fLow = juce::jlimit(0.03f, 1.0f, aL / juce::jmax(1.0e-3f, aL + oL));
    fHigh = juce::jlimit(0.03f, 1.0f, aH / juce::jmax(1.0e-3f, aH + oH));
}

void OrganEngine::resetFdn(RoomTail &R) noexcept
{
    R.fdnGain = 0.0f;
    R.fdnPreDelay = -1.0f;
    R.fdnEncOrder = -1; // the next use clears the lines
}

void OrganEngine::renderFdn(RoomTail &R, float *const *o, int K, const float *in, int n, float rtL,
                            float rtH, float gainLevel, const RoomParams &r)
{
    // 16 delay lines (lengths around the mean free path), a random orthogonal mixing matrix,
    // two-band decay per line (ray-traced reverberation times), slow delay modulation, lines spread
    // over 16 directions
    const float mfp = meanFreePath(r);
    rtL = juce::jlimit(0.05f, 30.0f, rtL);
    rtH = juce::jlimit(0.05f, 30.0f, juce::jmin(rtH, rtL));
    const float inv = 1.0f / (float)n;
    static const float ratios[kFdnLines]{0.53f, 0.59f, 0.67f, 0.71f, 0.77f, 0.83f, 0.89f, 0.97f,
                                         1.03f, 1.09f, 1.13f, 1.21f, 1.27f, 1.33f, 1.41f, 1.49f};
    const float k = 1.0f - std::exp(-(float)n / (0.08f * (float)sr));
    std::array<float, kFdnLines> dOld = R.fdnDelay, dNew{};
    const bool first = R.fdnPreDelay < 0.0f;
    if (first)
    {
        std::fill(R.fdnBuf.begin(), R.fdnBuf.end(), 0.0f);
        std::fill(R.fdnPre.begin(), R.fdnPre.end(), 0.0f);
        R.fdnLp.fill(0.0f);
    }
    float gMean = 0.0f;
    for (int j = 0; j < kFdnLines; ++j)
    {
        const float target = juce::jlimit(64.0f, (float)(kFdnLen - 4 * kSubBlock),
                                          mfp / kSpeedOfSoundRoom * ratios[j] * (float)sr);
        if (first)
            dOld[(size_t)j] = target;
        dNew[(size_t)j] = dOld[(size_t)j] + (target - dOld[(size_t)j]) * k;
        R.fdnGL[(size_t)j] = std::pow(10.0f, -3.0f * dNew[(size_t)j] / ((float)sr * rtL));
        R.fdnGH[(size_t)j] = std::pow(10.0f, -3.0f * dNew[(size_t)j] / ((float)sr * rtH));
        gMean += R.fdnGL[(size_t)j] / (float)kFdnLines;
    }
    R.fdnDelay = dNew;
    const float preTarget = juce::jlimit(0.0f, (float)(kFdnLen - 4 * kSubBlock),
                                         0.5f * mfp / kSpeedOfSoundRoom * (float)sr);
    const float pre0 = first ? preTarget : R.fdnPreDelay;
    const float pre1 = pre0 + (preTarget - pre0) * k;
    R.fdnPreDelay = pre1;
    const float gainTarget =
        std::sqrt(juce::jmax(1.0e-6f, 1.0f - gMean * gMean)) * kFdnLevel * gainLevel;
    const float gain0 = first ? 0.0f : R.fdnGain, gain1 = gain0 + (gainTarget - gain0) * k;
    R.fdnGain = gain1;
    const int encOrder = order == 0 ? 0 : juce::jmin(order, 3);
    if (encOrder != R.fdnEncOrder)
    {
        R.fdnEncOrder = encOrder;
        for (int j = 0; j < kFdnLines; ++j)
        {
            const float zz = 1.0f - 2.0f * ((float)j + 0.5f) / (float)kFdnLines;
            const float az = std::fmod(137.508f * (float)j, 360.0f) - 180.0f;
            const float el = juce::radiansToDegrees(std::asin(zz));
            auto &e = R.fdnEnc[(size_t)j];
            std::fill(e.begin(), e.end(), 0.0f);
            if (encOrder == 0)
                encodeStereo(az, e.data());
            else
                encodeAmbiX(az, el, encOrder, e.data());
        }
    }
    const float splitA = 1.0f - std::exp(-juce::MathConstants<float>::twoPi * 1500.0f / (float)sr);
    constexpr uint32_t mask = kFdnLen - 1;
    std::array<float, kFdnLines> yl{};
    const float modDepth = (float)(8.0 * sr / 48000.0);
    // read position: the integer clock and the fractional delay are kept apart (a float clock would
    // lose the fraction after a few minutes - aliasing, a high ringing)
    auto readLine = [mask](const float *line, uint32_t now, float d)
    {
        const int di = (int)d;
        const float fd = d - (float)di;
        const uint32_t at = now - (uint32_t)di;
        const float b = line[at & mask], a = line[(at - 1u) & mask];
        return b + fd * (a - b);
    };
    for (int i = 0; i < n; ++i)
    {
        const float f = (float)(i + 1) * inv;
        R.fdnPre[R.fdnPos & mask] = in[i];
        const float x = readLine(R.fdnPre.data(), R.fdnPos, pre0 + (pre1 - pre0) * f);
        for (int j = 0; j < kFdnLines; ++j)
        {
            // slow modulation of the delay (+-8 samples at 48 kHz): no fixed modes that ring
            const float c = R.fdnModC[(size_t)j], sn = R.fdnModS[(size_t)j];
            R.fdnModC[(size_t)j] = c * fdnModStepC[(size_t)j] - sn * fdnModStepS[(size_t)j];
            R.fdnModS[(size_t)j] = sn * fdnModStepC[(size_t)j] + c * fdnModStepS[(size_t)j];
            const float d =
                dOld[(size_t)j] + (dNew[(size_t)j] - dOld[(size_t)j]) * f + modDepth * sn;
            const float v = readLine(R.fdnBuf.data() + (size_t)j * (size_t)kFdnLen, R.fdnPos, d);
            R.fdnLp[(size_t)j] += splitA * (v - R.fdnLp[(size_t)j]);
            yl[(size_t)j] = R.fdnGL[(size_t)j] * R.fdnLp[(size_t)j] +
                            R.fdnGH[(size_t)j] * (v - R.fdnLp[(size_t)j]);
        }
        for (int j = 0; j < kFdnLines; ++j)
        {
            const auto &row = fdnMatrix[(size_t)j];
            float h = 0.0f;
            for (int k2 = 0; k2 < kFdnLines; ++k2)
                h += row[(size_t)k2] * yl[(size_t)k2];
            R.fdnBuf[(size_t)j * (size_t)kFdnLen + (R.fdnPos & mask)] =
                h + ((j & 1) ? -0.25f : 0.25f) * x;
        }
        const float g = gain0 + (gain1 - gain0) * f;
        for (int c = 0; c < K; ++c)
        {
            float s = 0.0f;
            for (int j = 0; j < kFdnLines; ++j)
                s += yl[(size_t)j] * R.fdnEnc[(size_t)j][(size_t)c];
            o[c][i] += s * g;
        }
        ++R.fdnPos;
    }
    for (int j = 0; j < kFdnLines; ++j) // keep the modulation phasors on the unit circle
    {
        const float len = std::sqrt(R.fdnModC[(size_t)j] * R.fdnModC[(size_t)j] +
                                    R.fdnModS[(size_t)j] * R.fdnModS[(size_t)j]);
        if (len > 0.0f)
        {
            R.fdnModC[(size_t)j] /= len;
            R.fdnModS[(size_t)j] /= len;
        }
    }
}

// ---------------------------------------------------------------------------
// wind leaks and wandering echoes
// ---------------------------------------------------------------------------
void OrganEngine::renderLeaks(juce::AudioBuffer<float> &out, int n, const EngineParams &p)
{
    const auto &fx = p.fx;
    const float inv = 1.0f / (float)n;
    float *buf = fxScratch.data();
    float *ramp = fxScratch.data() + maxBlock;
    const float ampK = 1.0f - std::exp(-1.0f / (0.02f * (float)sr)); // 20 ms smoothing
    auto silence = [](Leak &L)
    {
        L.amp = 0.0f;
        L.s1 = L.s2 = 0.0f;
        L.g1.fill(0.0f);
    };
    // one hissing spot at L.pos (already placed for this block), at a level (chest: a low-passed rush, steadier)
    auto render = [&](Leak &L, float level, bool chest = false)
    {
        L.g0 = L.g1;
        gainsFor(L.pos, L.g1.data());
        const float dg = distanceGain(L.pos.dist, distAmountNow);
        for (auto &x : L.g1)
            x *= dg;

        const float fc = juce::jmin(0.45f * (float)sr, chest ? 110.0f * std::exp2(5.0f * fx.chestTone) * L.freqMul
                                                              : fx.leakFreq * L.freqMul);
        const float g = std::tan(juce::MathConstants<float>::pi * fc / (float)sr);
        const float k = chest ? 1.3f : 1.0f / 3.0f; // Q 3 (a chest: broad)
        const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
        const float lvl = 0.9f * level;
        for (int i = 0; i < n; ++i)
        {
            if (--L.ampCount <= 0)
            {
                // a leak hisses unevenly: it swells, flutters, sometimes stops for a moment
                const float u = L.rng.uni();
                if (chest)
                {
                    // (a chest under pressure: a steady rush that swells a little)
                    L.ampTarget = 0.75f + 0.25f * u;
                    L.ampCount = (int)((0.3f + 0.9f * L.rng.uni()) * (float)sr);
                }
                else
                {
                    L.ampTarget = u < 0.12f ? 0.0f : 0.25f + 0.75f * L.rng.uni();
                    L.ampCount = (int)((0.04f + 0.7f * L.rng.uni() * L.rng.uni()) * (float)sr);
                }
            }
            L.amp += ampK * (L.ampTarget - L.amp);
            const float x = L.rng.bi();
            const float v3 = x - L.s2;
            const float v1 = a1 * L.s1 + a2 * v3;
            const float v2 = L.s2 + a2 * L.s1 + a3 * v3;
            L.s1 = 2.0f * v1 - L.s1;
            L.s2 = 2.0f * v2 - L.s2;
            buf[i] = (chest ? v2 : v1 * k) * L.amp * lvl;
            ramp[i] = buf[i] * (float)i;
        }
        {
            float d[kMaxAmbiChannels];
            for (int c = 0; c < usedChannels; ++c)
                d[c] = (L.g1[(size_t)c] - L.g0[(size_t)c]) * inv;
            mixInto(out.getArrayOfWritePointers(), 0, usedChannels, buf, ramp, L.g0.data(), d, n);
        }
        // a little of it into the room, from its own direction
        const double az =
            juce::degreesToRadians((double)(roomFollowNow ? L.pos.az : roomBaseAzNow));
        for (int kk = 0; kk < roomSends; ++kk)
        {
            const int m = (kk + 1) / 2;
            const float w =
                kk == 0 ? 1.0f : (float)(kk % 2 == 1 ? std::cos(m * az) : std::sin(m * az));
            juce::FloatVectorOperations::addWithMultiply(roomSend[(size_t)kk].data() + roomOffset,
                                                         buf, 0.3f * w, n);
        }
    };

    // the wind's pressure (the shared bellows; 1 without it): the chests follow it, the leaks as far as they are set to
    const float press = juce::jlimit(0.0f, 1.2f, windP);
    const float leakPress = 1.0f - fx.leakFollow + fx.leakFollow * press;
    // the organ's leaks: spots of their own, wandering slowly
    const int count = juce::jlimit(1, (int)leaks.size(), fx.leakCount);
    for (int li = 0; li < (int)leaks.size(); ++li)
    {
        auto &L = leaks[(size_t)li];
        if (fx.leakLevel <= 0.0001f || li >= count)
        {
            silence(L);
            continue;
        }
        L.pos.az =
            wrapAz(L.pos.az + L.dir * fx.leakWander * chunkSeconds * (0.6f + 0.4f * L.freqMul));
        render(L, fx.leakLevel * leakPress);
    }
    // a stop's own leaks ("Pfeife" tab): two spots at its pipes, moving with them, hissing while
    // the stop is drawn and has wind
    for (int s = 0; s < kNumStops; ++s)
        for (int j = 0; j < 2; ++j)
        {
            auto &L = stopLeaks[(size_t)(s * 2 + j)];
            const float level = p.stopOn[(size_t)s] ? p.stopLeak[(size_t)s] * p.stopWind[(size_t)s] : 0.0f;
            if (level <= 0.0001f)
            {
                silence(L);
                continue;
            }
            const int key = (s * 17 + j * 23 + 5) % kNumKeys;
            L.pos = currentPosition(s, key, p);
            render(L, level * leakPress);
        }
    // the wind chests: under each drawn stop's pipes (the middle of its lowest, middle and highest pipe, a little
    // lower), rushing as hard as the wind is - and more, the more of its pallets are open
    for (int s = 0; s < kNumStops; ++s)
    {
        auto &L = chests[(size_t)s];
        const int sounding = juce::countNumberOfBits((juce::uint64)soundingMask[(size_t)s].load(std::memory_order_relaxed));
        const float level = p.stopOn[(size_t)s] && fx.chestLevel > 0.0f
                                ? fx.chestLevel * p.stopWind[(size_t)s] * press * (0.6f + 0.4f * juce::jmin(1.0f, (float)sounding / 6.0f))
                                : 0.0f;
        if (level <= 0.0001f)
        {
            silence(L);
            continue;
        }
        float x = 0.0f, y = 0.0f, el = 0.0f, dist = 0.0f;
        for (int key : {0, kNumKeys / 2, kNumKeys - 1})
        {
            const Pos q = currentPosition(s, key, p);
            x += std::cos(juce::degreesToRadians(q.az));
            y += std::sin(juce::degreesToRadians(q.az));
            el += q.el / 3.0f;
            dist += q.dist / 3.0f;
        }
        L.pos = {juce::radiansToDegrees(std::atan2(y, x)), juce::jlimit(-90.0f, 90.0f, el - 12.0f),
                 juce::jlimit(kMinDist, kMaxDist, dist)};
        render(L, 0.5f * level, true);
    }
}

void OrganEngine::renderEchoes(juce::AudioBuffer<float> &out, int n, const EngineParams &p)
{
    const auto &fx = p.fx;
    const int len = (int)echoBuf.size();
    if (len < 4 * n || n <= 0)
        return;
    // input: the whole dry organ (W, or the middle of the stereo pair)
    const float *in0 = out.getReadPointer(0);
    const float *in1 = usedChannels > 1 ? out.getReadPointer(1) : in0;
    for (int i = 0; i < n; ++i)
    {
        const float x = order == 0 ? 0.5f * (in0[i] + in1[i]) : in0[i];
        echoBuf[(size_t)((echoWrite + i) % len)] = x;
    }
    if (fx.echoLevel > 0.0001f)
    {
        const int repeats = juce::jlimit(1, 8, fx.echoRepeats);
        double target = (fx.echoSync ? lfoDivQuarters(fx.echoDiv) * 60.0 / juce::jmax(20.0, p.bpm)
                                     : (double)fx.echoTime) *
                        sr;
        target = juce::jlimit((double)n + 4.0, (double)(len - n - 8) / repeats, target);
        if (echoDelay < 0.0)
            echoDelay = target;
        const double d0 = echoDelay;
        const double d1 = d0 + (target - d0) * (1.0 - std::exp(-(double)chunkSeconds / 0.12));
        echoDelay = d1;
        float *y = fxScratch.data();
        std::array<float, kMaxAmbiChannels> tg{};
        for (int r = 1; r <= repeats; ++r)
        {
            const float gain = fx.echoLevel * std::pow(fx.echoFeedback, (float)(r - 1));
            if (gain < 1.0e-4f)
                break;
            const Pos dir{wrapAz(fx.echoTurn * (float)r),
                          juce::jlimit(-80.0f, 80.0f, fx.echoTilt * (float)r), kRefDist};
            gainsFor(dir, tg.data());
            const float fc =
                juce::jmax(250.0f, 18000.0f * std::pow(1.0f - 0.85f * fx.echoDamp, (float)r));
            const float a =
                fc >= 17000.0f
                    ? 1.0f
                    : 1.0f - std::exp(-juce::MathConstants<float>::twoPi * fc / (float)sr);
            float &lp = echoLp[(size_t)(r - 1)];
            for (int i = 0; i < n; ++i)
            {
                const double dd = (d0 + (d1 - d0) * (double)i / (double)n) * r;
                double rp = (double)(echoWrite + i) - dd;
                while (rp < 0.0)
                    rp += len;
                const int i0 = (int)rp;
                const float f = (float)(rp - i0);
                const float x0 = echoBuf[(size_t)(i0 % len)],
                            x1 = echoBuf[(size_t)((i0 + 1) % len)];
                lp += a * (x0 + f * (x1 - x0) - lp);
                y[i] = lp * gain;
            }
            mixInto(out.getArrayOfWritePointers(), 0, usedChannels, y, nullptr, tg.data(), nullptr,
                    n);
            const double az =
                juce::degreesToRadians((double)(roomFollowNow ? dir.az : roomBaseAzNow));
            for (int kk = 0; kk < roomSends; ++kk)
            {
                const int m = (kk + 1) / 2;
                const float w =
                    kk == 0 ? 1.0f : (float)(kk % 2 == 1 ? std::cos(m * az) : std::sin(m * az));
                juce::FloatVectorOperations::addWithMultiply(
                    roomSend[(size_t)kk].data() + roomOffset, y, 0.35f * w, n);
            }
        }
    }
    else
        echoDelay = -1.0;
    echoWrite = (echoWrite + n) % len;
}

// ---------------------------------------------------------------------------
// modulation
// ---------------------------------------------------------------------------
void OrganEngine::smoothExpression(const EngineParams &p, double dt) noexcept
{
    const float a = p.mpeSmoothMs <= 0.0f ? 1.0f : (float)(1.0 - std::exp(-dt * 1000.0 / (double)p.mpeSmoothMs));
    for (size_t c = 0; c < 16; ++c)
    {
        sBend[c] += a * (chBend[c] - sBend[c]);
        sPress[c] += a * (chPress[c] - sPress[c]);
        sSlide[c] += a * (chSlide[c] - sSlide[c]);
        sGlideX[c] += a * (p.glideX[c] - sGlideX[c]);
    }
    sLastPress += a * (lastPress - sLastPress);
    sLastSlide += a * (lastSlide - sLastSlide);
    sLastChanPress += a * (lastChanPress - sLastChanPress);
}

void OrganEngine::advanceModulation(const EngineParams &p, double dt) noexcept
{
    smoothExpression(p, dt);
    const ModParams &m =
        haveLastMod ? lastMod : p.mod; // last slice's (possibly modulated) settings
    for (int i = 0; i < kNumLfos; ++i)
    {
        const auto &L = m.lfo[(size_t)i];
        const double q = lfoDivQuarters(L.div);
        double ph = lfoPhase[(size_t)i];
        if (L.sync && p.playing)
            ph = p.ppq / q;
        else
            ph += (L.sync ? p.bpm / 60.0 / q : (double)L.rate) * dt;
        if (std::abs(ph) > 1.0e6)
            ph = std::fmod(ph, 1000.0);
        lfoPhase[(size_t)i] = ph;
        lfoPhaseOut[(size_t)i] = ph;
        globalSrc[(size_t)(srcLfo1 + i)] = lfoValue(L.shape, ph, 0);
    }
    bool any = false;
    for (int k = 0; k < kNumKeys; ++k)
        any = any || keyHeld[(size_t)k] || keySustained[(size_t)k];
    for (int j = 0; j < kNumEnvs; ++j)
    {
        auto &e = globalEnv[(size_t)j];
        if (globalTrig)
        { // every key starts it again from zero, like a pipe's own envelope (the modulation
          // glide takes out the step)
            e.reset();
            e.trigger();
        }
        if (!any && e.gate)
            e.releaseGate();
        e.advance(m.env[(size_t)j], (float)dt);
        globalSrc[(size_t)(srcEnv1 + j)] = e.level;
    }
    globalTrig = false;
    globalSrc[srcKey] = lastKeyPos;
    globalSrc[srcModWheel] = modWheel;
    globalSrc[srcRandom] = lastRandom;
    globalSrc[srcVelocity] = lastVelocity;
    globalSrc[srcPitchWheel] = pitchWheel;
    globalSrc[srcPressure] = sLastPress;
    globalSrc[srcSlide] = sLastSlide;
    globalSrc[srcInput] = inFollowVal;
    globalSrc[srcBeat] = p.beatRatio
                             ? juce::jlimit(0.0f, 1.0f, std::log2(1.0f + devMaxNow.load()) / 5.672f)
                             : juce::jlimit(0.0f, 1.0f, std::log2(1.0f + beatMaxNow.load()) / 5.044f);
    globalSrc[srcBellows] = juce::jlimit(0.0f, 1.0f, windP);
    {
        // the room keyboard: how far its held keys pull now (the strongest, over the glide time)
        const auto &rk = p.roomKeys;
        float t = juce::jmax(rk.floorDepth, rk.ceilingDepth);
        for (int k = 0; k < juce::jmin(rk.numPlaces, EngineParams::RoomKeys::kMax); ++k)
            t = juce::jmax(t, rk.placeDepth[(size_t)k]);
        for (int k = 0; k < juce::jmin(rk.numWalls, EngineParams::RoomKeys::kMax); ++k)
            t = juce::jmax(t, rk.wallDepth[(size_t)k]);
        roomKeyLevel += (1.0f - (float)std::exp(-dt / juce::jmax(0.005, (double)rk.glide))) *
                        (juce::jlimit(0.0f, 1.0f, t) - roomKeyLevel);
        globalSrc[srcRoomKeys] = roomKeyLevel;
    }
    globalSrc[srcArpNote] = lastArpNote; // (the last note's)
    globalSrc[srcArpStop] = arpStepNow >= 0 ? arpCyclePos(arpStepNow, p) : 0.0f; // (the step it is on)
    for (const int s : {(int)srcGlideX, (int)srcGlideX1, (int)srcSlideMid, (int)srcSlideMoved})
        globalSrc[(size_t)s] = glideSource(s, -1, p); // (the last note's)
    for (int i = 0; i < kNumSources; ++i)
        sourceOut[(size_t)i] = globalSrc[(size_t)i];
}

static inline float lfoSpreadOffset(const LfoParams &L, int stop, int key) noexcept
{
    if (L.spread <= 0.0f)
        return 0.0f;
    return L.spread * (L.spreadMode == 0 ? (float)key / (float)kNumKeys
                                         : hash01((uint32_t)(stop * 131 + key * 7 + 1)));
}

Pos OrganEngine::displayPosition(int stop, int key, const EngineParams &p) const noexcept
{
    Pos pos = currentPosition(stop, key, p);
    float az = 0.0f, el = 0.0f, dm = 1.0f;
    if ((soundingMask[(size_t)stop].load() >> key) & 1)
    {
        az = modAz[(size_t)stop][(size_t)key].load();
        el = modEl[(size_t)stop][(size_t)key].load();
        dm = modDistMul[(size_t)stop][(size_t)key].load();
    }
    else
    {
        std::array<float, kNumPipeTargets> pm{};
        bool any = false;
        for (const auto &r : p.mod.routes)
        {
            if (r.src < 0 || r.target < 0 || r.target > tgtDist || r.amount == 0.0f)
                continue;
            float v = 0.0f;
            if (r.src >= srcLfo1 && r.src < srcLfo1 + kNumLfos)
            {
                const auto &L = p.mod.lfo[(size_t)(r.src - srcLfo1)];
                v = lfoValue(L.shape,
                             lfoPhaseOut[(size_t)(r.src - srcLfo1)].load() +
                                 lfoSpreadOffset(L, stop, key),
                             0);
            }
            else if (r.src >= srcEnv1 && r.src < srcEnv1 + kNumEnvs)
                v = p.mod.env[(size_t)(r.src - srcEnv1)].perPipe ? 0.0f
                                                                 : sourceOut[(size_t)r.src].load();
            else if (r.src == srcKey)
                v = (float)key / (float)(kNumKeys - 1) * 2.0f - 1.0f;
            else if (r.src == srcModWheel || r.src == srcPitchWheel || r.src == srcVelocity ||
                     r.src == srcPressure || r.src == srcSlide || r.src == srcInput ||
                     r.src == srcBellows || r.src == srcRoomKeys || r.src == srcGlideX || r.src == srcGlideX1 ||
                     r.src == srcSlideMid || r.src == srcSlideMoved || r.src == srcArpNote || r.src == srcArpStop)
                v = sourceOut[(size_t)r.src].load();
            pm[(size_t)r.target] += r.amount * shapeSource(r.src, v, r.uni);
            any = true;
        }
        if (p.autoView != nullptr &&
            p.autoView->addPipe(pm.data(), p.autoBeats, pos.az, pos.el, pos.dist, stop,
                                noteBeatsOf(key, p), p.autoNoteBase.data()))
            any = true;
        if (!any)
            return pos;
        az = 180.0f * pm[tgtAz];
        el = 90.0f * pm[tgtEl];
        dm = std::exp2(3.0f * juce::jlimit(-2.0f, 2.0f, pm[tgtDist]));
    }
    pos.az = wrapAz(pos.az + az);
    pos.el = juce::jlimit(-90.0f, 90.0f, pos.el + el);
    pos.dist = juce::jlimit(kMinDist, kMaxDist, pos.dist * dm);
    return pos;
}

float OrganEngine::voicePressure(const Voice &v) const noexcept
{
    // MPE: the note's channel; otherwise channel pressure (any channel) - polyphonic aftertouch
    // wins when higher
    const float poly = v.noteId >= 0 ? notePress[(size_t)v.noteId] : keyPress[(size_t)v.key];
    const float chan =
        mpeNow && v.noteId >= 128 ? sPress[(size_t)(v.noteId >> 7)] : sLastChanPress;
    return juce::jmax(poly, chan);
}

float OrganEngine::voiceSlide(const Voice &v) const noexcept
{
    return mpeNow && v.noteId >= 128 ? sSlide[(size_t)(v.noteId >> 7)] : sLastSlide;
}

float OrganEngine::voiceSource(const Voice &v, int src, const EngineParams &p) const noexcept
{
    if (src >= srcLfo1 && src < srcLfo1 + kNumLfos)
    {
        const int i = src - srcLfo1;
        const auto &L = p.mod.lfo[(size_t)i];
        return lfoValue(L.shape, lfoPhase[(size_t)i] + lfoSpreadOffset(L, v.stop, v.key), 0);
    }
    if (src >= srcEnv1 && src < srcEnv1 + kNumEnvs)
    {
        const int j = src - srcEnv1;
        return p.mod.env[(size_t)j].perPipe ? v.menv[(size_t)j].level : globalEnv[(size_t)j].level;
    }
    switch (src)
    {
    case srcKey:
        return v.keyPos;
    case srcModWheel:
        return modWheel;
    case srcRandom:
        return v.randMod;
    case srcVelocity:
        return v.velMod;
    case srcPitchWheel:
        return pitchWheel;
    case srcPressure:
        return voicePressure(v);
    case srcSlide:
        return voiceSlide(v);
    case srcInput:
        return inFollowVal;
    case srcBeat:
        return v.beatNorm;
    case srcBellows:
        return juce::jlimit(0.0f, 1.0f, windP);
    case srcRoomKeys:
        return roomKeyLevel;
    case srcGlideX:
    case srcGlideX1:
    case srcSlideMid:
    case srcSlideMoved:
        return glideSource(src, v.noteId, p);
    case srcArpNote:
        return v.arpNoteMod;
    case srcArpStop:
        return v.arpStopMod;
    default:
        return 0.0f;
    }
}

// ---------------------------------------------------------------------------
// "Raumverfall" and "Körnerwolke"
// ---------------------------------------------------------------------------
void OrganEngine::updateGrid(float amount) noexcept
{
    const int n = gridCount(amount);
    if (n == gridN)
        return;
    if (n > 0)
    {
        fibonacciDirs(n, gridAz.data(), gridEl.data());
        for (int i = 0; i < n; ++i)
        {
            const float a = juce::degreesToRadians(gridAz[(size_t)i]),
                        e = juce::degreesToRadians(gridEl[(size_t)i]);
            gridX[(size_t)i] = -std::sin(a) * std::cos(e);
            gridY[(size_t)i] = std::cos(a) * std::cos(e);
            gridZ[(size_t)i] = std::sin(e);
        }
    }
    gridN = n;
}

/** the pipe's sound into its history ring; new grains are born from it */
void OrganEngine::cloudWrite(Voice &v, const float *buf, const float *bufH, int n,
                             const EngineParams &p) noexcept
{
    if (ringSize <= 0)
        return;
    const auto cl = cloudFor(p.cloud[(size_t)v.stop], v);
    if (v.cloudRing < 0)
    {
        if (!cl.on())
            return;
        for (int r = 0; r < kCloudRings; ++r)
            if (ringOwner[(size_t)r] == 0 && ringRefs[(size_t)r] == 0)
            {
                v.cloudRing = r;
                ringOwner[(size_t)r] = v.age;
                ringPos[(size_t)r] = 0;
                std::fill_n(cloudData.data() + (size_t)r * (size_t)ringSize, ringSize, 0.0f);
                break;
            }
        if (v.cloudRing < 0)
            return; // all rings in use: this pipe stays whole
    }
    const int r = v.cloudRing;
    float *ring = cloudData.data() + (size_t)r * (size_t)ringSize;
    const uint32_t w = ringPos[(size_t)r];
    for (int i = 0; i < n; ++i)
        ring[(w + (uint32_t)i) & ringMask] = buf[i] + (bufH != nullptr ? bufH[i] : 0.0f);
    ringPos[(size_t)r] = w + (uint32_t)n;
    if (!cl.on())
        return;

    // new grains: on average 'density' per second, each from a little earlier in the pipe's sound,
    // somewhere on the sphere around the pipe
    const double rr = juce::jlimit(0.0, 1.0, (double)cl.rateRnd);
    v.cloudAcc += (double)cl.density * n / sr * ((1.0 - rr) + 2.0 * rr * cloudRng.uni());
    const float sizeS = juce::jmax(0.005f, cl.sizeMs * 0.001f);
    const float wet =
        std::sin(0.5f * juce::MathConstants<float>::pi * juce::jlimit(0.0f, 1.0f, cl.mix));
    // overlapping grains add up in energy; a Hann window keeps 3/8 of it (rise and fall 3/8 each,
    // the flat middle all of it)
    const float attS = juce::jlimit(0.0f, 0.5f, cl.attack), decS = juce::jlimit(0.0f, 0.5f, cl.decay);
    const bool hann = attS == 0.5f && decS == 0.5f;
    const float winK = hann ? 1.633f : 1.0f / std::sqrt(juce::jmax(0.05f, 0.375f * (attS + decS) + (1.0f - attS - decS)));
    const float amp = wet * winK / std::sqrt(juce::jmax(1.0f, cl.density * sizeS));
    const int maxDelay = ringSize - maxBlock - 4;
    while (v.cloudAcc >= 1.0)
    {
        v.cloudAcc -= 1.0;
        int gi = -1;
        for (int k = 0; k < kCloudGrains; ++k)
            if (!grains[(size_t)k].on)
            {
                gi = k;
                break;
            }
        if (gi < 0)
        {
            v.cloudAcc = 0.0;
            break;
        } // the pool is full
        auto &g = grains[(size_t)gi];
        // direction: uniform in the cap of 'spread' degrees around the pipe
        const float a0 = juce::degreesToRadians(v.spPos.az),
                    e0 = juce::degreesToRadians(v.spPos.el);
        const float ux = -std::sin(a0) * std::cos(e0), uy = std::cos(a0) * std::cos(e0),
                    uz = std::sin(e0);
        float t1x = -uy, t1y = ux, t1z = 0.0f; // a tangent (horizontal unless at the pole)
        float tl = std::sqrt(t1x * t1x + t1y * t1y);
        if (tl < 1.0e-4f)
        {
            t1x = 1.0f;
            t1y = 0.0f;
            tl = 1.0f;
        }
        t1x /= tl;
        t1y /= tl;
        const float t2x = uy * t1z - uz * t1y, t2y = uz * t1x - ux * t1z, t2z = ux * t1y - uy * t1x;
        const float cosMax =
            std::cos(juce::degreesToRadians(juce::jlimit(0.0f, 180.0f, cl.spread)));
        // (Verteilung: the draw bent towards the pipe (+) or the spread's edge (-); 0 = evenly)
        auto spreadDraw = [&]
        {
            const float u = cloudRng.uni();
            return cl.shape == 0.0f ? u : std::pow(u, std::exp2(2.0f * juce::jlimit(-1.0f, 1.0f, cl.shape)));
        };
        Pos gp;
        if (cl.flat)
        {
            // (2D: along the horizon at the pipe's height, up to 'spread' to either side)
            const float off = spreadDraw() * juce::jlimit(0.0f, 180.0f, cl.spread);
            gp.az = wrapAz(v.spPos.az + (cloudRng.uni() < 0.5f ? -off : off));
            gp.el = v.spPos.el;
        }
        else
        {
            const float ct = 1.0f - spreadDraw() * (1.0f - cosMax),
                        st = std::sqrt(juce::jmax(0.0f, 1.0f - ct * ct));
            const float ph = juce::MathConstants<float>::twoPi * cloudRng.uni();
            const float dx = ux * ct + st * (std::cos(ph) * t1x + std::sin(ph) * t2x);
            const float dy = uy * ct + st * (std::cos(ph) * t1y + std::sin(ph) * t2y);
            const float dz = uz * ct + st * (std::cos(ph) * t1z + std::sin(ph) * t2z);
            gp.az = juce::radiansToDegrees(std::atan2(-dx, dy));
            gp.el = juce::radiansToDegrees(std::asin(juce::jlimit(-1.0f, 1.0f, dz)));
        }
        gp.dist = v.spPos.dist;
        // "Im Raum": this grain lands anywhere in the room instead - a point in the hall's box
        // around the listener, at its own distance (louder near, softer far) and heard as late
        // as the sound takes from there; no early reflections of the pipe (it is not at the pipe)
        float roomGain = 1.0f, roomDelayS = 0.0f;
        bool inRoom = false;
        if (cl.room > 1.0e-4f && cloudRng.uni() < cl.room)
        {
            const float W = p.room.W(), L = p.room.L(), H = p.room.H(), ear = listenerHeight(p.room);
            const float left = (0.5f - cloudRng.uni()) * W, front = (cloudRng.uni() - p.room.listenerY) * L,
                        up = cloudRng.uni() * H - ear;
            const float d = juce::jmax(1.0f, std::sqrt(left * left + front * front + up * up));
            gp.az = juce::radiansToDegrees(std::atan2(left, front));
            gp.el = juce::radiansToDegrees(std::asin(juce::jlimit(-1.0f, 1.0f, up / d)));
            gp.dist = d;
            roomGain = distanceGain(d, p.distAmount) / juce::jmax(1.0e-4f, distanceGain(v.spPos.dist, p.distAmount));
            roomDelayS = juce::jmax(0.0f, d - v.spPos.dist) / 343.0f;
            inRoom = true;
        }
        gainsFor(gp, g.g.data());
        const float k = v.spK * amp * roomGain;
        for (auto &x : g.g)
            x *= k;
        g.send = v.sendRaw * amp;
        g.sendAz = p.roomFollow ? gp.az : p.roomBaseAz;
        g.room = juce::jlimit(0, kNumRooms - 1, p.stopRoom[(size_t)v.stop]);
        g.erSlot = inRoom ? -1 : v.erSlot;
        g.erAmp = amp;
        int delay = juce::jlimit(
            1, maxDelay,
            1 + (int)(cloudRng.uni() * cl.scatterMs * 0.001f * (float)sr) + (int)(roomDelayS * (float)sr));
        const float sr2 = juce::jlimit(0.0f, 1.0f, cl.sizeRnd);
        int len = juce::jmax(32, (int)(sizeS * ((1.0f - sr2) + 2.0f * sr2 * cloudRng.uni()) * (float)sr));
        // pitch: the grain reads its pipe's sound faster or slower; pitched up it must start far enough
        // back not to overtake the present (and is shortened if the ring cannot hold that)
        float ratio = 1.0f;
        if (cl.pitch != 0.0f || cl.pitchRnd > 0.0f)
        {
            const float semis = juce::jlimit(-24.0f, 24.0f,
                                             cl.pitch + (cl.pitchRnd > 0.0f ? cl.pitchRnd * (2.0f * cloudRng.uni() - 1.0f) : 0.0f));
            ratio = std::exp2(semis / 12.0f);
            if (ratio > 1.0f)
            {
                const int need = (int)std::ceil((float)len * (ratio - 1.0f)) + 2;
                if (need > maxDelay)
                    len = juce::jmax(32, (int)((float)(maxDelay - 2) / (ratio - 1.0f)));
                delay = juce::jlimit(1, maxDelay, juce::jmax(delay, (int)std::ceil((float)len * (ratio - 1.0f)) + 2));
            }
        }
        g.on = true;
        g.dying = false;
        g.fade = 1.0f;
        g.ring = r;
        g.owner = v.age;
        g.ratio = ratio;
        g.frac = 0.0f;
        g.att = attS;
        g.dec = decS;
        g.len = len;
        g.age = 0;
        g.rp = ringPos[(size_t)r] - (uint32_t)n -
               (uint32_t)delay; // this block's first sample, 'delay' earlier
        ++ringRefs[(size_t)r];
    }
}

void OrganEngine::renderCloud(float *const *outs, int start, int n) noexcept
{
    if (ringSize <= 0)
        return;
    // rings whose pipe has gone: no owner any more (freed when no grain reads them)
    for (int r = 0; r < kCloudRings; ++r)
    {
        const uint32_t own = ringOwner[(size_t)r];
        if (own == 0)
            continue;
        bool alive = false;
        for (const auto &v : voices)
            if (v.active && v.age == own && v.cloudRing == r)
            {
                alive = true;
                break;
            }
        if (!alive)
            ringOwner[(size_t)r] = 0;
    }
    float *y = fxScratch.data() + 2 * (size_t)maxBlock;
    const float fadeStep = (float)(1.0 / (0.005 * sr));
    const float twoPi = juce::MathConstants<float>::twoPi;
    int count = 0;
    for (auto &g : grains)
    {
        if (!g.on)
            continue;
        ++count;
        if (!g.dying && ringOwner[(size_t)g.ring] != g.owner)
            g.dying = true; // the pipe is gone: fade out quickly
        const float *ring = cloudData.data() + (size_t)g.ring * (size_t)ringSize;
        const float inc = 1.0f / (float)g.len;
        int m = 0;
        bool ended = false;
        for (; m < n; ++m)
        {
            if (g.age >= g.len)
            {
                ended = true;
                break;
            }
            float w;
            if (g.att == 0.5f && g.dec == 0.5f)
                w = 0.5f - 0.5f * std::cos(twoPi * (float)g.age * inc);
            else
            {
                // rise (sin^2) over 'att' of the grain, fall (cos^2) over 'dec', flat between
                const float t = (float)g.age * inc;
                const float halfPi = 0.5f * juce::MathConstants<float>::pi;
                if (t < g.att)
                {
                    const float s = std::sin(halfPi * t / g.att);
                    w = s * s;
                }
                else if (t > 1.0f - g.dec)
                {
                    const float c = std::cos(halfPi * (t - (1.0f - g.dec)) / g.dec);
                    w = c * c;
                }
                else
                    w = 1.0f;
            }
            if (g.dying)
            {
                g.fade -= fadeStep;
                if (g.fade <= 0.0f)
                {
                    ended = true;
                    break;
                }
                w *= g.fade;
            }
            if (g.ratio == 1.0f)
                y[m] = ring[(g.rp + (uint32_t)m) & ringMask] * w;
            else
            {
                // (pitched: rp is where this block's reading starts, frac between two samples)
                const float a = ring[g.rp & ringMask], b = ring[(g.rp + 1u) & ringMask];
                y[m] = (a + (b - a) * g.frac) * w;
                g.frac += g.ratio;
                const int k = (int)g.frac;
                g.rp += (uint32_t)k;
                g.frac -= (float)k;
            }
            ++g.age;
        }
        for (int i = m; i < n; ++i)
            y[i] = 0.0f;
        if (g.ratio == 1.0f)
            g.rp += (uint32_t)n;
        if (m > 0)
        {
            mixInto(outs, start, usedChannels, y, nullptr, g.g.data(), nullptr, m);
            // the room hears the grain too, from where it is: the late reverb (circular harmonics of
            // its direction, as the pipes send) and, while its pipe sounds, the pipe's reflections
            if (std::abs(g.send) > 1.0e-12f)
            {
                const double a = juce::degreesToRadians((double)g.sendAz);
                float sg[kMaxRoomSends];
                float *dst[kMaxRoomSends];
                for (int k = 0; k < roomSends; ++k)
                {
                    const int mm = (k + 1) / 2;
                    const float w = k == 0 ? 1.0f : (float)(k % 2 == 1 ? std::cos(mm * a) : std::sin(mm * a));
                    sg[k] = g.send * w;
                    dst[k] = roomSend[(size_t)k].data() + roomOffset;
                }
                mixInto(dst, start, roomSends, y, nullptr, sg, nullptr, m, 1.0e-12f);
                if (g.room > 0 && roomOnNow)
                    juce::FloatVectorOperations::addWithMultiply(rt[(size_t)g.room].send.data() + roomOffset + start,
                                                                 y, g.send, m);
            }
            if (!g.dying && g.erSlot >= 0)
            {
                float *er = erRing.data() + (size_t)g.erSlot * (size_t)kErRing;
                const uint32_t base = erClock + (uint32_t)start;
                for (int i = 0; i < m; ++i)
                    er[(base + (uint32_t)i) & (kErRing - 1)] += y[i] * g.erAmp;
            }
        }
        if (ended)
        {
            g.on = false;
            --ringRefs[(size_t)g.ring];
        }
    }
    cloudGrainsActive = count;
}

void OrganEngine::process(juce::AudioBuffer<float> &out, const juce::MidiBuffer &midi,
                          const EngineParams &pIn)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = out.getNumSamples();
    if (n <= 0)
        return;
    placeTagNow = pIn.placeTag;
    if (!plinLatched)
        latchPlayer(); // (hosted without the processor: the inputs as they are now)
    plinLatched = false;
    for (auto &r : roomSend)
        if ((int)r.size() < n)
            r.assign((size_t)n, 0.0f); // safety (prepare() sizes them)

    // render in short slices: every slice gets fresh positions, so even 10 Hz motion stays smooth
    for (int start = 0; start < n; start += kSubBlock)
    {
        const int len = juce::jmin(kSubBlock, n - start);
        chunkStartNow = start;
        juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), out.getNumChannels(), start,
                                      len);
        chunkMidi.clear();
        chunkMidi.addEvents(midi, start, len, -start);
        EngineParams pc = pIn;
        pc.ppq = pIn.ppq + (start / sr) * pIn.bpm / 60.0;
        pc.autoBeats = pIn.autoBeats + (start / sr) * pIn.autoBeatRate;
        pc.noteClock = noteClock;
        pc.lastKeyClock = lastKeyClock;
        noteClock += (len / sr) * pIn.noteBeatRate;
        followInput(start, len, pIn);
        advanceModulation(pc, len / sr);
        if (modHook != nullptr)
            modHook->modulate(pc, globalSrc.data());
        {
            // the choreography: what it is set to, set off by its switch (a lane, a MIDI button) or the view's button
            choreoNextPattern = pc.choreoPattern;
            choreoNextTime = pc.choreoTime;
            choreoNextAmt = pc.choreoAmt;
            // (the view's button: latched with the player's inputs, once per block - a take records it)
            if ((pc.choreoGo && !choreoGoWas) || (start == 0 && plin.choreoUi > 0))
                triggerChoreo(pc.choreoPattern, 1.0f);
            choreoGoWas = pc.choreoGo;
            if (choreoPat.load(std::memory_order_relaxed) >= 0 &&
                timeSeconds.load() - choreoT0.load() > (double)choreoDur.load() + 0.1)
                choreoPat.store(-1, std::memory_order_relaxed);
        }
        stepStopArp(pc, len / sr);
        stepLanes(pc, len / sr);
        lastMod = pc.mod;
        haveLastMod = true;
        roomOffset = start;
        processChunk(view, chunkMidi, pc);
    }
    roomOffset = 0;
    renderLucier(out, n, pIn);

    // meters
    const float pk0 = out.getNumChannels() > 0 ? out.getMagnitude(0, 0, n) : 0.0f;
    const float pk1 =
        out.getNumChannels() > 1 ? (order == 0 ? out.getMagnitude(1, 0, n) : pk0) : 0.0f;
    meterL = juce::jmax(pk0, meterL.load() * 0.9f);
    meterR = juce::jmax(pk1, meterR.load() * 0.9f);
}

// ---------------------------------------------------------------------------
// Lucier mode: the output (W / L+R) through the room n times, added back as one (omni / centre)
// signal
// ---------------------------------------------------------------------------
void OrganEngine::renderLucier(juce::AudioBuffer<float> &out, int n, const EngineParams &p) noexcept
{
    const bool on = p.lucierOn && lucier.current() != nullptr;
    if (!on && !lucRunning)
    {
        lucierSerialInUse = lucier.oldestSerialInUse();
        lucierLevel = 0.0f;
        return;
    }
    if (on && !lucRunning)
    {
        lucier.reset();
        lucRunning = true;
        lucInEnv = lucOutEnv = 0.0f;
        lucAgc = 1.0f;
    }
    if (on)
        lucRing = TailIR::maxLength(sr);
    const int chans = out.getNumChannels();
    if (chans <= 0 || n > (int)lucIn.size())
        return;
    const bool stereo = order == 0 && chans > 1;
    // input: what the listener hears (omni)
    const float *a = out.getReadPointer(0);
    if (on)
    {
        if (stereo)
        {
            const float *b = out.getReadPointer(1);
            for (int i = 0; i < n; ++i)
                lucIn[(size_t)i] = 0.5f * (a[i] + b[i]);
        }
        else
            std::copy_n(a, n, lucIn.data());
    }
    else
        std::fill_n(lucIn.data(), n, 0.0f); // switched off: the room rings out
    std::fill_n(lucWet.data(), n, 0.0f);
    // dry part fades with the mix (equal power), the wet part comes in; the response has unit-ish
    // energy
    const float mix = juce::jlimit(0.0f, 1.0f, p.lucierMix);
    const float dryT = on ? std::cos(mix * juce::MathConstants<float>::halfPi) : 1.0f;
    const float wetT = std::sin(mix * juce::MathConstants<float>::halfPi);
    const float k = 1.0f - std::exp(-(float)n / (0.05f * (float)sr));
    const float d0 = lucDry, d1 = lucDry + (dryT - lucDry) * k;
    const float w0 = lucWetGain, w1 = lucWetGain + (wetT - lucWetGain) * k;
    lucDry = d1;
    lucWetGain = w1;
    float *wp = lucWet.data();
    lucier.process(lucIn.data(), &wp, 1, n, 1.0f, 1.0f);
    // level: the passes keep only narrow resonances - an organ's partials may hit them or not. Like
    // Lucier's re-recording (each generation brought back up to level), the result is kept about as
    // loud as what went in; in silence the gain holds, so the room rings out naturally
    {
        double ei = 0.0, eo = 0.0;
        for (int i = 0; i < n; ++i)
        {
            ei += (double)lucIn[(size_t)i] * lucIn[(size_t)i];
            eo += (double)lucWet[(size_t)i] * lucWet[(size_t)i];
        }
        auto coef = [&](float seconds)
        { return 1.0f - std::exp(-(float)n / (seconds * (float)sr)); };
        const float pi = (float)(ei / n), po = (float)(eo / n);
        lucInEnv += coef(0.4f) * (pi - lucInEnv);
        lucOutEnv += (po > lucOutEnv ? coef(0.03f) : coef(0.4f)) *
                     (po - lucOutEnv); // a resonance that is hit: noticed at once
        if (on && lucInEnv > 1.0e-9f && lucOutEnv > 1.0e-14f)
        {
            const float target = juce::jlimit(0.25f, 100.0f, std::sqrt(lucInEnv / lucOutEnv));
            // down quickly (no bursts when a chord hits a resonance), up slowly
            lucAgc *= std::pow(target / lucAgc, target < lucAgc ? coef(0.03f) : coef(1.5f));
        }
        const float g0 = w0 * lucAgc, g1 = w1 * lucAgc;
        const float inv0 = 1.0f / (float)n;
        for (int i = 0; i < n; ++i)
            lucWet[(size_t)i] *= g0 + (g1 - g0) * (float)(i + 1) * inv0;
    }
    // soft limit: the strongest resonance of a high generation can be very narrow and loud
    float pk = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const float x = lucWet[(size_t)i];
        lucWet[(size_t)i] = x / std::sqrt(1.0f + 0.25f * x * x);
        pk = juce::jmax(pk, std::abs(lucWet[(size_t)i]));
    }
    lucierLevel = juce::jmax(pk, lucierLevel.load() * 0.9f);
    const float inv = 1.0f / (float)n;
    for (int c = 0; c < chans; ++c)
    {
        float *o = out.getWritePointer(c);
        const bool takes = stereo ? c < 2 : c == 0;
        const float wg = stereo ? 0.7071f : 1.0f;
        for (int i = 0; i < n; ++i)
        {
            const float dg = d0 + (d1 - d0) * (float)(i + 1) * inv;
            o[i] = o[i] * dg + (takes ? wg * lucWet[(size_t)i] : 0.0f);
        }
    }
    if (!on && (lucRing -= n) <= 0)
    {
        lucRing = 0;
        lucRunning = false;
        lucDry = 1.0f;
        lucWetGain = 0.0f;
    }
    lucierSerialInUse = lucier.oldestSerialInUse();
}

// ---------------------------------------------------------------------------
// audio input: one or two sources (left / right) placed and moved in the same space as the pipes
// ---------------------------------------------------------------------------
void OrganEngine::followInput(int start, int len, const EngineParams &p) noexcept
{
    // loudness of the input (after its level) as a modulation source - also while the input itself
    // is not heard
    double e = 0.0;
    const float *l = inPtr[0];
    const float *r = inPtr[1] != nullptr ? inPtr[1] : l;
    if (l != nullptr && start + len <= inLen)
        for (int i = start; i < start + len; ++i)
            e += 0.5 * ((double)l[i] * l[i] + (double)r[i] * r[i]);
    const float pw = (float)(e / juce::jmax(1, len)) * p.input.level * p.input.level;
    const float k = 1.0f - std::exp(-(float)len / ((pw > inEnv ? 0.01f : 0.2f) * (float)sr));
    inEnv += k * (pw - inEnv);
    const float db = 10.0f * std::log10(inEnv + 1.0e-12f);
    inFollowVal = juce::jlimit(0.0f, 1.0f, (db + 54.0f) / 54.0f);
}

void OrganEngine::renderInput(juce::AudioBuffer<float> &out, int n, const EngineParams &p) noexcept
{
    const auto &ip = p.input;
    if (n <= 0 || n > kSubBlock || inRing.empty())
        return;
    // raw peak for the meter
    {
        float pk = 0.0f;
        for (int c = 0; c < 2; ++c)
            if (inPtr[c] != nullptr && roomOffset + n <= inLen)
                pk = juce::jmax(
                    pk, juce::FloatVectorOperations::findMaximum(inPtr[c] + roomOffset, n),
                    -juce::FloatVectorOperations::findMinimum(inPtr[c] + roomOffset, n));
        inPeak = juce::jmax(pk, inPeak.load() * 0.93f);
    }
    if (!ip.on && !inRunning)
    {
        inShowCount = 0;
        return;
    }
    if (!inRunning)
    {
        std::fill(inRing.begin(), inRing.end(), 0.0f);
        inRunning = true;
        inGate = 0.0f;
        inLevelSm = 0.0f;
        for (auto &is : inSrc)
        {
            is.fresh = true;
            is.lp = 0.0f;
        }
    }

    // level and gate (keys open it), per sample
    std::array<float, kSubBlock> amp{};
    bool anyKey = false;
    for (int k = 0; k < kNumKeys && !anyKey; ++k)
        anyKey = keyHeld[(size_t)k] || keySustained[(size_t)k];
    const float gateT = ip.gate ? (anyKey ? 1.0f : 0.0f) : 1.0f;
    const float levelT = ip.on ? ip.level : 0.0f;
    const float ca = 1.0f - std::exp(-1.0f / (0.005f * (float)sr));
    const float cr = 1.0f - std::exp(-1.0f / (juce::jmax(0.01f, ip.release) * (float)sr));
    const float cl = 1.0f - std::exp(-1.0f / (0.02f * (float)sr));
    for (int i = 0; i < n; ++i)
    {
        inGate += (gateT > inGate ? ca : cr) * (gateT - inGate);
        inLevelSm += cl * (levelT - inLevelSm);
        amp[(size_t)i] = inGate * inLevelSm;
    }

    // places (end of this slice; ramped from the last ones)
    const double secs = (double)n / sr;
    inSpin = std::fmod(inSpin + (double)ip.spin * secs, 360.0);
    const int nSrc = ip.stereo ? 2 : 1;
    const int mid = kNumKeys / 2;
    for (int c = 0; c < 2; ++c)
    {
        auto &is = inSrc[(size_t)c];
        if (c >= nSrc)
        {
            releaseSlot(is.erSlot);
            is.fresh = true;
            continue;
        }
        Pos pos;
        if (ip.follow >= 0 && ip.follow < kNumStops)
        {
            // riding on the pipes of a stop: left on the low side, right on the high side (width =
            // how far apart)
            const int w =
                nSrc == 2 ? juce::jlimit(0, mid, juce::roundToInt(ip.width / 180.0f * (float)mid))
                          : 0;
            const int key = juce::jlimit(0, kNumKeys - 1, c == 0 ? mid - w : mid + w);
            pos = currentPosition(ip.follow, key, p);
            pos.az = wrapAz(pos.az + ip.az + (float)inSpin);
        }
        else if (ip.follow == kNumStops)
        {
            // at the player: a listener hears it from where the player's figure stands (left and right a
            // shoulder apart); the player itself just before its face, as its own voice
            const float off = nSrc == 2 ? (c == 0 ? 0.5f : -0.5f) * ip.width : 0.0f;
            if (playerFigOn.load())
            {
                pos = seenFrom(erListener[0], {playerFigX.load(), playerFigY.load(), playerFigZ.load()});
                pos.az = wrapAz(pos.az + off * juce::jlimit(0.02f, 0.3f, 0.5f / juce::jmax(0.5f, pos.dist)));
                pos.dist = juce::jlimit(kMinDist, kMaxDist, pos.dist);
            }
            else
                pos = {wrapAz(0.25f * off), 0.0f, kMinDist};
        }
        else
        {
            const float off = nSrc == 2 ? (c == 0 ? 0.5f : -0.5f) * ip.width : 0.0f;
            pos = {wrapAz(ip.az + off + (float)inSpin), juce::jlimit(-90.0f, 90.0f, ip.el),
                   juce::jlimit(kMinDist, kMaxDist, ip.dist)};
        }
        is.pos = pos;
        gainsFor(pos, is.g1.data());
        const float dg = distanceGain(pos.dist, p.distAmount);
        for (auto &g : is.g1)
            g *= dg;
        is.send1 = distanceGain(pos.dist, p.distAmount * 0.35f) * ip.send;
        is.sendAz1 = p.roomFollow ? pos.az : p.roomBaseAz;
        // distance takes time (sound travels): moving sources are Doppler-shifted, like the pipes
        is.d1 = p.doppler > 0.0f
                    ? juce::jlimit(0.0f, (float)(kInRing - 4 * kSubBlock),
                                   p.doppler * (pos.dist - kMinDist) / kSpeedOfSound * (float)sr)
                    : 0.0f;
        const float fc =
            juce::jlimit(1200.0f, 20000.0f, 20000.0f / (1.0f + p.air * pos.dist / 5.0f));
        is.airA = fc >= 19999.0f
                      ? 1.0f
                      : 1.0f - std::exp(-juce::MathConstants<float>::twoPi * fc / (float)sr);
        if (is.fresh)
        {
            is.g0 = is.g1;
            is.send0 = is.send1;
            is.sendAz0 = is.sendAz1;
            is.d0 = is.d1;
            is.fresh = false;
        }
        if (roomOnNow && ip.on)
        {
            if (is.erSlot < 0)
            {
                is.erSlot = allocSlot(-1, -1);
                if (is.erSlot >= 0)
                    erSlots[(size_t)is.erSlot].input = c;
            }
        }
        else
            releaseSlot(is.erSlot);
        inShowAz[(size_t)c] = pos.az;
        inShowEl[(size_t)c] = pos.el;
        inShowDist[(size_t)c] = pos.dist;
    }
    inShowCount = ip.on ? nSrc : 0;

    // into the delay lines
    const float *l = inPtr[0];
    const float *r = inPtr[1] != nullptr ? inPtr[1] : l;
    const bool have = l != nullptr && roomOffset + n <= inLen;
    for (int i = 0; i < n; ++i)
    {
        const uint32_t w = (inClock + (uint32_t)i) & (kInRing - 1);
        const float a = have ? l[roomOffset + i] : 0.0f, b = have ? r[roomOffset + i] : 0.0f;
        const float g = amp[(size_t)i];
        if (nSrc == 2)
        {
            inRing[w] = a * g;
            inRing[(size_t)kInRing + w] = b * g;
        }
        else
        {
            inRing[w] = 0.5f * (a + b) * g;
            inRing[(size_t)kInRing + w] = 0.0f;
        }
    }

    // out of them: delayed, air-filtered, placed, into the room
    std::array<float, kSubBlock> buf{}, bufRamp{};
    const float inv = 1.0f / (float)n;
    for (int c = 0; c < nSrc; ++c)
    {
        auto &is = inSrc[(size_t)c];
        const float *ring = inRing.data() + (size_t)c * (size_t)kInRing;
        float peak = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float d = is.d0 + (is.d1 - is.d0) * (float)(i + 1) * inv;
            const int di = (int)d;
            const float fd = d - (float)di;
            const uint32_t at = inClock + (uint32_t)i - (uint32_t)di;
            const float x0 = ring[(at - 1u) & (kInRing - 1)], x1 = ring[at & (kInRing - 1)];
            is.lp += is.airA * (x1 + fd * (x0 - x1) - is.lp);
            buf[(size_t)i] = is.lp;
            bufRamp[(size_t)i] = is.lp * (float)i;
            peak = juce::jmax(peak, std::abs(is.lp));
        }
        if (peak > 1.0e-9f)
        {
            for (int ch = 0; ch < usedChannels; ++ch)
            {
                const float a = is.g0[(size_t)ch], b = is.g1[(size_t)ch];
                const float dg = (b - a) * inv;
                float *o = out.getWritePointer(ch);
                if (std::abs(a) > 1.0e-9f)
                    juce::FloatVectorOperations::addWithMultiply(o, buf.data(), a, n);
                if (std::abs(dg) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(o, bufRamp.data(), dg, n);
            }
            const double a0 = juce::degreesToRadians((double)is.sendAz0),
                         a1 = juce::degreesToRadians((double)is.sendAz1);
            for (int k = 0; k < roomSends; ++k)
            {
                const int m = (k + 1) / 2;
                const float w0 =
                    k == 0 ? 1.0f : (float)(k % 2 == 1 ? std::cos(m * a0) : std::sin(m * a0));
                const float w1 =
                    k == 0 ? 1.0f : (float)(k % 2 == 1 ? std::cos(m * a1) : std::sin(m * a1));
                const float g0 = is.send0 * w0, g1 = is.send1 * w1;
                float *dst = roomSend[(size_t)k].data() + roomOffset;
                if (std::abs(g0) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(dst, buf.data(), g0, n);
                if (std::abs(g1 - g0) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(dst, bufRamp.data(),
                                                                 (g1 - g0) * inv, n);
                if (k == 0 && p.inputRoom > 0 && roomOnNow)
                {
                    float *d2 =
                        rt[(size_t)juce::jlimit(0, kNumRooms - 1, p.inputRoom)].send.data() +
                        roomOffset;
                    if (std::abs(g0) > 1.0e-12f)
                        juce::FloatVectorOperations::addWithMultiply(d2, buf.data(), g0, n);
                    if (std::abs(g1 - g0) > 1.0e-12f)
                        juce::FloatVectorOperations::addWithMultiply(d2, bufRamp.data(),
                                                                     (g1 - g0) * inv, n);
                }
            }
            if (is.erSlot >= 0)
            {
                float *er = erRing.data() + (size_t)is.erSlot * (size_t)kErRing;
                for (int i = 0; i < n; ++i)
                    er[(erClock + (uint32_t)i) & (kErRing - 1)] += buf[(size_t)i];
            }
        }
        is.g0 = is.g1;
        is.send0 = is.send1;
        is.sendAz0 = is.sendAz1;
        is.d0 = is.d1;
    }
    inClock += (uint32_t)n;

    // switched off: runs on until the delay lines and the fade are empty
    if (ip.on || inLevelSm >= 1.0e-5f)
        inDrain = -1;
    else if (inDrain < 0)
        inDrain = (int)juce::jmax(inSrc[0].d1, inSrc[1].d1) + 2 * kSubBlock;
    else if ((inDrain -= n) <= 0)
    {
        inDrain = -1;
        inRunning = false;
        for (auto &is : inSrc)
        {
            releaseSlot(is.erSlot);
            is.fresh = true;
        }
        inShowCount = 0;
    }
}

void OrganEngine::renderVox(juce::AudioBuffer<float> &out, int n, const EngineParams &p) noexcept
{
    const auto &vp = p.vox;
    if (n <= 0 || n > kSubBlock)
        return;
    if (!vp.on && !voxRunning)
        return;
    if (!voxRunning)
    {
        voxRunning = true;
        voxLevelSm = 0.0f;
        for (auto &is : voxSrc)
        {
            is.fresh = true;
            is.lp = 0.0f;
        }
    }
    // the motion: one clock for the whole stop (Rotation turns the row of pipes as one; Drift and
    // Jumps take every pipe its own way)
    voxPhase += (double)vp.rate * (double)n / sr;
    if (std::abs(voxPhase) > 1.0e6)
        voxPhase -= std::floor(voxPhase);
    const auto mode = (Motion)juce::jlimit(0, (int)Motion::Jumps, vp.motion);
    const float cl = 1.0f - std::exp(-1.0f / (0.02f * (float)sr));
    const float levelT = vp.on ? vp.level : 0.0f;
    std::array<float, kSubBlock> lvl{};
    for (int i = 0; i < n; ++i)
    {
        voxLevelSm += cl * (levelT - voxLevelSm);
        lvl[(size_t)i] = voxLevelSm;
    }
    const float inv = 1.0f / (float)n;
    float peakAll = 0.0f;
    for (int j = 0; j < kVoxSources; ++j)
    {
        auto &is = voxSrc[(size_t)j];
        const bool tail = j == kVoxSources - 1; // the learned room's tail: at the centre, no own reflections
        const float off = tail ? 0.0f : vp.width * ((float)j - 3.5f) / 7.0f;
        const Pos base{wrapAz(vp.az + off), juce::jlimit(-90.0f, 90.0f, vp.el),
                       juce::jlimit(kMinDist, kMaxDist, vp.dist)};
        const Pos pos = applyMotion(base, mode, voxPhase, vp.depth, 7001u + (uint32_t)j * 13u);
        is.pos = pos;
        voxShowAz[(size_t)j] = pos.az;
        voxShowEl[(size_t)j] = pos.el;
        voxShowDist[(size_t)j] = pos.dist;
        gainsFor(pos, is.g1.data());
        const float dg = distanceGain(pos.dist, p.distAmount);
        for (auto &g : is.g1)
            g *= dg;
        is.send1 = distanceGain(pos.dist, p.distAmount * 0.35f) * vp.send;
        is.sendAz1 = p.roomFollow ? pos.az : p.roomBaseAz;
        const float fc = juce::jlimit(1200.0f, 20000.0f, 20000.0f / (1.0f + p.air * pos.dist / 5.0f));
        is.airA = fc >= 19999.0f ? 1.0f : 1.0f - std::exp(-juce::MathConstants<float>::twoPi * fc / (float)sr);
        if (is.fresh)
        {
            is.g0 = is.g1;
            is.send0 = is.send1;
            is.sendAz0 = is.sendAz1;
            is.fresh = false;
        }
        if (roomOnNow && vp.on && !tail)
        {
            if (is.erSlot < 0)
            {
                is.erSlot = allocSlot(-1, -1);
                if (is.erSlot >= 0)
                    erSlots[(size_t)is.erSlot].input = kVoxInput + j;
            }
        }
        else
            releaseSlot(is.erSlot);

        // the signal: level (smoothed: pulling / pushing never clicks), air
        const float *src = j < voxChannels ? voxPtr[(size_t)j] : nullptr;
        const bool have = src != nullptr && roomOffset + n <= voxLen;
        std::array<float, kSubBlock> buf{}, bufRamp{};
        float peak = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float x = have ? src[roomOffset + i] * lvl[(size_t)i] : 0.0f;
            is.lp += is.airA * (x - is.lp);
            buf[(size_t)i] = is.lp;
            bufRamp[(size_t)i] = is.lp * (float)i;
            peak = juce::jmax(peak, std::abs(is.lp));
        }
        peakAll = juce::jmax(peakAll, peak);
        if (peak > 1.0e-9f)
        {
            for (int ch = 0; ch < usedChannels; ++ch)
            {
                const float a = is.g0[(size_t)ch], b = is.g1[(size_t)ch];
                const float d = (b - a) * inv;
                float *o = out.getWritePointer(ch);
                if (std::abs(a) > 1.0e-9f)
                    juce::FloatVectorOperations::addWithMultiply(o, buf.data(), a, n);
                if (std::abs(d) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(o, bufRamp.data(), d, n);
            }
            const double a0 = juce::degreesToRadians((double)is.sendAz0), a1 = juce::degreesToRadians((double)is.sendAz1);
            for (int k = 0; k < roomSends; ++k)
            {
                const int m = (k + 1) / 2;
                const float w0 = k == 0 ? 1.0f : (float)(k % 2 == 1 ? std::cos(m * a0) : std::sin(m * a0));
                const float w1 = k == 0 ? 1.0f : (float)(k % 2 == 1 ? std::cos(m * a1) : std::sin(m * a1));
                const float g0 = is.send0 * w0, g1 = is.send1 * w1;
                float *dst = roomSend[(size_t)k].data() + roomOffset;
                if (std::abs(g0) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(dst, buf.data(), g0, n);
                if (std::abs(g1 - g0) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(dst, bufRamp.data(), (g1 - g0) * inv, n);
                if (k == 0 && vp.room > 0 && roomOnNow)
                {
                    float *d2 = rt[(size_t)juce::jlimit(0, kNumRooms - 1, vp.room)].send.data() + roomOffset;
                    if (std::abs(g0) > 1.0e-12f)
                        juce::FloatVectorOperations::addWithMultiply(d2, buf.data(), g0, n);
                    if (std::abs(g1 - g0) > 1.0e-12f)
                        juce::FloatVectorOperations::addWithMultiply(d2, bufRamp.data(), (g1 - g0) * inv, n);
                }
            }
            if (is.erSlot >= 0)
            {
                float *er = erRing.data() + (size_t)is.erSlot * (size_t)kErRing;
                for (int i = 0; i < n; ++i)
                    er[(erClock + (uint32_t)i) & (kErRing - 1)] += buf[(size_t)i];
            }
        }
        is.g0 = is.g1;
        is.send0 = is.send1;
        is.sendAz0 = is.sendAz1;
    }
    voxPeak = juce::jmax(peakAll, voxPeak.load() * 0.93f);
    // pushed in: runs on until the fade is done
    if (!vp.on && voxLevelSm < 1.0e-5f && peakAll < 1.0e-7f)
    {
        voxRunning = false;
        for (auto &is : voxSrc)
        {
            releaseSlot(is.erSlot);
            is.fresh = true;
        }
    }
}

void OrganEngine::processChunk(juce::AudioBuffer<float> &out, const juce::MidiBuffer &midi,
                               const EngineParams &pIn)
{
    EngineParams p = pIn; // local copy with derived values
    double profT = profOn ? juce::Time::getMillisecondCounterHiRes() : 0.0;
    auto profMark = [&](int stage)
    {
        if (!profOn)
            return;
        const double now = juce::Time::getMillisecondCounterHiRes();
        prof[(size_t)stage] += now - profT;
        profT = now;
    };
    p.deg.prepareBlock(sr);
    out.clear();
    const int numSamples = out.getNumSamples();
    if (numSamples <= 0)
        return;
    if ((int)scratch.size() < numSamples) // safety (should not happen: prepare() sizes them)
    {
        scratch.assign((size_t)numSamples, 0.0f);
        scratchRamp.assign((size_t)numSamples, 0.0f);
        hidBuf.assign(2 * (size_t)numSamples, 0.0f);
        nearL.assign((size_t)numSamples, 0.0f);
        nearR.assign((size_t)numSamples, 0.0f);
    }
    roomSends = 2 * juce::jlimit(0, kMaxOrder, p.roomHarmonics) + 1;
    for (int k = 0; k < roomSends; ++k)
        std::fill(roomSend[(size_t)k].begin() + roomOffset,
                  roomSend[(size_t)k].begin() + roomOffset + numSamples, 0.0f);
    for (int ri = 1; ri < kNumRooms; ++ri)
        std::fill(rt[(size_t)ri].send.begin() + roomOffset,
                  rt[(size_t)ri].send.begin() + roomOffset + numSamples, 0.0f);
    {
        // clicks and stop pulls come from the console (or the common direction when not following)
        const double a =
            juce::degreesToRadians((double)(p.roomFollow ? p.consoleAz : p.roomBaseAz));
        noiseRoomW[0] = 1.0f;
        for (int m = 1; 2 * m < roomSends; ++m)
        {
            noiseRoomW[(size_t)(2 * m - 1)] = (float)std::cos(m * a);
            noiseRoomW[(size_t)(2 * m)] = (float)std::sin(m * a);
        }
    }
    const double blockSeconds = numSamples / sr;

    order = juce::jlimit(0, kMaxOrder, p.outputMode);
    usedChannels = juce::jmin(out.getNumChannels(), order == 0 ? 2 : (order + 1) * (order + 1));
    distAmountNow = p.distAmount;
    consoleAzNow = p.consoleAz;
    consoleElNow = p.consoleEl;
    if (roomOnNow && !p.room.on)
    {
        // room switched off: reflections stop
        for (auto &v : voices)
            v.erSlot = -1;
        for (auto &nv : noise)
            nv.erSlot = -1;
        for (auto &s : erSlots)
            s.active = false;
    }
    roomOnNow = p.room.on && !erSlots.empty();
    if (roomOnNow)
        for (size_t si = 0; si < erSlots.size(); ++si)
            if (erSlots[si].active)
            {
                // this chunk's part of the ring is rewritten by the owner (or stays silent while
                // ringing out)
                float *ring = erRing.data() + si * (size_t)kErRing;
                for (int i = 0; i < numSamples; ++i)
                    ring[(erClock + (uint32_t)i) & (kErRing - 1)] = 0.0f;
            }
    keySource = p.tuning.source;
    {
        // Per-note routing keeps two MIDI keys independent when they share a pipe.
        mpeNow = p.mpe;
        mpeBendCents = 100.0f * p.mpeBendRange;
        const NoteTable *table = p.notes;
        const bool fillChromaticGaps = p.correctSamplePitch;
        bool mappingChanged = false;
        if (table == nullptr && (mpeNow || fillChromaticGaps))
        {
            const bool extended = fillChromaticGaps && p.extendedRange;
            // the step tunings (every MIDI note one step: 31-EDO, quarter tones, Bohlen-Pierce ...) use
            // all 128 notes, so a scale of many steps gets its whole range; beyond the compass the
            // outermost pipes play, up to two octaves away (pipeForFreeNote), as in free tuning
            const bool allNotes = fillChromaticGaps && steppedTuningCents(p.tuning.temperament, 69).has_value();
            const int first = allNotes ? 0 : extended ? kExtendedLowestMidiNote : kPhysKeys.front();
            const int last = allNotes ? 127 : extended ? kExtendedHighestMidiNote : kPhysKeys.back();
            for (int n = allNotes ? 0 : kExtendedLowestMidiNote; n <= (allNotes ? 127 : kExtendedHighestMidiNote); ++n)
            {
                const auto index = static_cast<std::size_t>(n);
                const bool mapped =
                    n >= first && n <= last && (fillChromaticGaps || keyIndexForMidi(n) >= 0);
                mappingChanged |= (keyboardTable.mapped[index] != 0) != mapped;
                keyboardTable.mapped[index] = mapped ? 1 : 0;
                keyboardTable.hz[index] =
                    mapped ? static_cast<float>(keyboardTuningHz(p.tuning, n)) : 0.0f;
            }
            table = &keyboardTable;
        }
        const bool fm = table != nullptr;
        const bool tableChanged = table != notesNow;
        if (fm != freeMode)
        {
            releaseAllKeys(p);
            freeMode = fm;
        }
        notesNow = table;
        if (notesNow != nullptr && (tableChanged || mappingChanged))
            for (int id = 0; id < NoteTable::kSize; ++id)
                if (freeNotes[static_cast<std::size_t>(id)].held &&
                    !notesNow->mapped[static_cast<std::size_t>(tableIndex(id))])
                    keyUp(freeNotes[static_cast<std::size_t>(id)].key, p, id);

        // A held voice keeps its sample and phase when the tuning source changes.
        // Refresh its offset for the new table even when MTS follow is disabled.
        notesContinuous = tableChanged || table == &keyboardTable || p.notesContinuous;
    }
    roomFollowNow = p.roomFollow;
    roomBaseAzNow = p.roomBaseAz;
    chunkSeconds = (float)blockSeconds;

    // ---- stops pulled / pushed
    if (firstBlock)
    {
        lastStopOn = p.stopOn;
        firstBlock = false;
    }
    for (int s = 0; s < kNumStops; ++s)
    {
        if (p.stopOn[(size_t)s] == lastStopOn[(size_t)s])
            continue;
        std::array<float, kMaxAmbiChannels> console{};
        gainsFor({p.consoleAz, p.consoleEl}, console.data());
        if (library != nullptr)
            playNoise(library->stopPulls, p.stopPull * (p.stopOn[(size_t)s] ? 1.4f : 1.1f),
                      console.data(), lastPull, 0.5f);
        for (int k = 0; k < kNumKeys; ++k)
        {
            if (p.stopOn[(size_t)s] && keyHeld[(size_t)k] && !freeMode && p.noteSpread == 0 && p.stopArp == 0 &&
                !laneOwns(s, p) && stopPlays(s, k, -1, p))
                startVoice(s, k);
            if (!p.stopOn[(size_t)s])
                releaseStopKey(s, k);
        }
        if (p.stopOn[(size_t)s] && freeMode && p.noteSpread == 0 && p.stopArp == 0 && !laneOwns(s, p))
            for (int id = 0; id < NoteTable::kSize; ++id)
                if (freeNotes[(size_t)id].held && stopPlays(s, freeNotes[(size_t)id].key, id, p))
                    startVoice(s, freeNotes[(size_t)id].key, -1, id);
    }
    lastStopOn = p.stopOn;

    // ---- freeze switched off: frozen pipes fade out
    if (!p.freeze)
    {
        const float step = (float)(1.0 / (juce::jmax(0.05f, p.freezeRelease) * sr));
        for (auto &v : voices)
            if (v.active && v.frozen && !v.killing)
            {
                v.killing = true;
                v.killStep = step;
            }
    }

    // ---- a new note takes over the oldest tail when no voice is free, and that cut is a click: so when few are
    // left (a ten-finger chord on every stop takes 80), the oldest tails fade out (30 ms) before they are needed
    {
        constexpr int kSpare = 96;
        int taken = 0;
        for (const auto &v : voices)
            taken += v.active && !v.killing ? 1 : 0;
        for (int over = taken - (kMaxVoices - kSpare); over > 0; --over)
        {
            Voice *oldest = nullptr;
            for (auto &v : voices)
                if (v.active && !v.held && !v.frozen && !v.killing && (oldest == nullptr || v.age < oldest->age))
                    oldest = &v;
            if (oldest == nullptr)
                break;
            oldest->killing = true;
            oldest->killStep = (float)(1.0 / (0.03 * sr));
        }
    }

    // ---- previews requested by the UI
    {
        const auto scope = previewFifo.read(previewFifo.getNumReady());
        auto doOne = [this](int idx)
        {
            auto r = previewQueue[(size_t)idx];
            startVoice(r.first, r.second, (int)(1.6 * sr));
        };
        for (int i = 0; i < scope.blockSize1; ++i)
            doOne(scope.startIndex1 + i);
        for (int i = 0; i < scope.blockSize2; ++i)
            doOne(scope.startIndex2 + i);
    }

    // ---- motion phases: speed * time, or locked to the host's musical position
    for (int s = 0; s < kNumStops; ++s)
    {
        double ph;
        if (p.sync && p.playing)
        {
            // speeds count at 120 BPM (a quarter note = 0.5 s): cycles = speed * quarters * 0.5
            const double ppqEnd = p.ppq + blockSeconds * p.bpm / 60.0;
            ph = (double)p.motionRate[(size_t)s] * ppqEnd * 0.5;
        }
        else
        {
            // (the player holds everything still: "freeze" in the 3D view)
            const double scale = plin.freeze != 0 ? 0.0 : (p.sync ? p.bpm / 120.0 : 1.0);
            ph = motionPhase[(size_t)s].load() +
                 (double)p.motionRate[(size_t)s] * scale * blockSeconds;
        }
        // Verlauf: a timed path - where along its drawn path the stop is comes from its lane
        // (a there-and-back path is walked forward in the first half of the phase)
        if (p.autoView != nullptr && p.autoView->path[(size_t)s] != nullptr &&
            (Motion)p.motionMode[(size_t)s] == Motion::Drawn)
        {
            // ("mit jedem Anschlag neu": from the last key pressed)
            const auto &pl = *p.autoView->path[(size_t)s];
            const float u = autoValue(pl, pl.perNote ? p.noteClock - p.lastKeyClock + blockSeconds * p.noteBeatRate
                                                     : p.autoBeats + blockSeconds * p.autoBeatRate);
            if (!std::isnan(u))
                ph = getPath(s).pingPong ? 0.5 * (double)u : (double)u;
            // ... and "mit jedem Anschlag neu": every pipe from its own key press
            if (pl.perNote)
                for (int k = 0; k < kNumKeys; ++k)
                {
                    const float uk = autoValue(pl, p.noteClock - keyClock[(size_t)k] + blockSeconds * p.noteBeatRate);
                    if (!std::isnan(uk))
                        pathPhase[(size_t)s][(size_t)k].store(getPath(s).pingPong ? 0.5f * uk : uk, std::memory_order_relaxed);
                }
            pathPerNote[(size_t)s].store(pl.perNote, std::memory_order_relaxed);
        }
        else
            pathPerNote[(size_t)s].store(false, std::memory_order_relaxed);
        if (std::abs(ph) > 1.0e7)
            ph = std::fmod(ph, 1000.0);
        // the silent pipes turn on at their stop's speed (Drehung), facing its Ausrichtung
        for (int k = 0; k < kNumKeys; ++k)
        {
            auto &fv = faceVoice[(size_t)s][(size_t)k];
            auto &tu = pipeTurn[(size_t)s][(size_t)k];
            if (fv != 0)
            {
                fv = 0; // (a voice turned it in the last slice)
                continue;
            }
            if (p.stopSpin[(size_t)s] != 0.0f)
                tu = std::fmod(tu + 360.0 * (double)p.stopSpin[(size_t)s] * blockSeconds, 360.0);
            faceNow[(size_t)s][(size_t)k].store(p.stopFace[(size_t)s] + (float)tu, std::memory_order_relaxed);
        }
        // hard jumps need the phase at every sample of this block: start and end (a relocation = no
        // movement)
        phasePrev[(size_t)s] = motionPhase[(size_t)s].load();
        if (std::abs(ph - phasePrev[(size_t)s]) > 1000.0)
            phasePrev[(size_t)s] = ph;
        phaseNow[(size_t)s] = ph;
        motionPhase[(size_t)s] = ph;
        // the pipes' own speeds: a new spread keeps every pipe where it is (only its speed changes)
        const float spNew = juce::jlimit(0.0f, 1.0f, p.rateSpread[(size_t)s]),
                    spOld = spreadNow[(size_t)s].load(std::memory_order_relaxed);
        if (spNew != spOld)
        {
            for (int k = 0; k < kNumKeys; ++k)
            {
                auto &off = pipePhaseOff[(size_t)s][(size_t)k];
                off.store(off.load(std::memory_order_relaxed) + ph * (double)(pipeRateFactor(s, k) * (spOld - spNew)),
                          std::memory_order_relaxed);
            }
            spreadNow[(size_t)s].store(spNew, std::memory_order_relaxed);
        }
    }

    // ---- effects: due events (delayed sounds, pipes waiting for the tracker path), moving sounds
    {
        int w = 0;
        for (int i = 0; i < numScheduled; ++i)
        {
            auto e = scheduled[(size_t)i];
            if (e.delay >= numSamples)
            {
                e.delay -= numSamples;
                scheduled[(size_t)w++] = e;
                continue;
            }
            if (!e.voice)
            {
                if (e.sample != nullptr && library != nullptr)
                    spawnSound(*e.sample, e.gain, e.tone, e.rate, e.pos, e.azVel, e.send);
            }
            else if (library != nullptr && p.stopOn[(size_t)e.stop])
            {
                startVoice(e.stop, e.key, -1, e.noteId);
                // key already let go: the pallet still opened, but closes right away
                const bool stillDown =
                    e.noteId >= 0 ? freeNotes[(size_t)e.noteId].held
                                  : (keyHeld[(size_t)e.key] || keySustained[(size_t)e.key]);
                if (!stillDown)
                    for (auto &v : voices)
                        if (v.active && v.held && v.stop == e.stop && v.key == e.key &&
                            v.previewRemain < 0 && v.noteId == e.noteId)
                            releaseVoice(v);
            }
        }
        numScheduled = w;
    }
    for (auto &nv : noise)
        if (nv.active && nv.azVel != 0.0f)
        {
            nv.where.az = wrapAz(nv.where.az + nv.azVel * (float)blockSeconds);
            placedGains(nv);
        }
    partRot = std::fmod(partRot + (double)p.fx.partTurn * 360.0 * blockSeconds, 360.0);

    updateGrid(p.space.grid);
    pipeSndNow = p.pipeSnd;
    pipeSourceNow = p.pipeSource;
    glitchNow = p.glitch;
    // ---- the living organ: bellows, the walking listener, wear, pure tuning, sympathetic pipes;
    // the Tonnetz walker
    {
        ProfScope profBodies(profOn, prof[6]);
        stepBodies(p, blockSeconds); // the room motion modes: the pipes as bodies in the Saal (and their impacts)
    }
    stepGrowth(p, blockSeconds);      // Wachsen & Brechen: the pipes' lengths
    startSelfVoices(p, blockSeconds); // Selbstspiel: knocks become notes
    {
        // Fluestern: the two ear signals of this block
        const bool had = nearUsed;
        nearUsed = false;
        if ((had || p.live.whisper > 0.0001f) && (int)nearL.size() >= numSamples)
        {
            std::fill_n(nearL.data(), numSamples, 0.0f);
            std::fill_n(nearR.data(), numSamples, 0.0f);
        }
    }
    updateLive(p, blockSeconds);
    stepWalker(p, numSamples);
    if (p.mpeGlide && mpeNow && notesNow != nullptr)
        updateGlides(p);
    // ---- spatial data for this block (end-of-block targets, ramped from the previous ones)
    const double profSpatial = profOn ? juce::Time::getMillisecondCounterHiRes() : 0.0;
    for (auto &v : voices)
    {
        if (!v.active)
            continue;
        if (v.noteId >= 0 && notesContinuous && v.held && notesNow != nullptr &&
            notesNow->hz[(size_t)tableIndex(v.noteId)] > 1.0f)
            v.noteCents = centsFor(v.noteId, v.key); // MTS-ESP: held notes follow a changing tuning
        if (!v.fresh)
        {
            v.g0 = v.g1;
            v.gh0 = v.gh1;
            v.dif0 = v.dif1;
            v.dd0 = v.dd1;
            if (v.wide0 || v.wide1)
                v.wg0 = v.wg1;
            v.wide0 = v.wide1;
            v.send0 = v.send1;
            v.sendAz0 = v.sendAz1;
            v.modCents0 = v.modCents1;
        }
        updateVoiceSpatial(v, p, blockSeconds);
        if (v.fresh)
        {
            v.g0 = v.g1;
            v.gh0 = v.gh1;
            v.dif0 = v.dif1;
            v.dd0 = v.dd1;
            if (v.wide0 || v.wide1)
                v.wg0 = v.wg1;
            v.wide0 = v.wide1;
            v.send0 = v.send1;
            v.sendAz0 = v.sendAz1;
            v.modCents0 = v.modCents1;
            v.fresh = false;
        }
    }
    if (profOn)
        prof[7] += juce::Time::getMillisecondCounterHiRes() - profSpatial;
    updateBeats(p, blockSeconds);
    auto initFresh = [&]()
    {
        for (auto &v : voices)
            if (v.active && v.fresh)
            {
                updateVoiceSpatial(v, p, blockSeconds);
                v.g0 = v.g1;
                v.gh0 = v.gh1;
                v.dif0 = v.dif1;
                v.dd0 = v.dd1;
                if (v.wide0 || v.wide1)
                    v.wg0 = v.wg1;
                v.wide0 = v.wide1;
                v.send0 = v.send1;
                v.sendAz0 = v.sendAz1;
                v.modCents0 = v.modCents1;
                v.fresh = false;
                v.dop = v.dopTarget;
            }
    };

    profMark(0);
    // ---- render, split at MIDI events
    int pos = 0;
    for (const auto meta : midi)
    {
        const int at = juce::jlimit(0, numSamples, meta.samplePosition);
        renderRange(out, pos, at, numSamples, p);
        pos = at;
        midiAtNow = at; // (Glocken: struck at this very sample)
        handleMidi(meta.getMessage(), p);
        initFresh(); // voices started mid-block take the end-of-block values right away
    }
    initFresh(); // voices started by stop changes / previews before any MIDI
    renderRange(out, pos, numSamples, numSamples, p);
    profMark(1);
    renderLive(out.getArrayOfWritePointers(), numSamples, p);
    renderImpacts(out.getArrayOfWritePointers(), numSamples,
                  p); // pipes flying in the Saal knocking on its walls
    renderLeaks(out, numSamples, p);
    renderInput(out, numSamples, p); // the audio input: placed like a pipe, then everything below
                                     // (wear, echoes, room, Lucier)
    renderVox(out, numSamples, p);   // the Vox humana, the same way
    renderModal(out, numSamples, p); // Glocken: every struck note a source of its own

    // ---- degradation on the sum
    if (!p.deg.perPipe && p.deg.amount > 0.0001f)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const auto f = sumDeg.frame(p.deg, sr);
            for (int c = 0; c < usedChannels; ++c)
            {
                float *o = out.getWritePointer(c);
                o[i] = DegradeState::process(o[i], sumHeld[(size_t)c], sumEnv[(size_t)c], f, p.deg);
            }
        }
    }

    renderEchoes(out, numSamples, p);
    profMark(2);
    renderRoom(out, numSamples, p);

    // ---- "Raumverfall" on the Ambisonics channels (the plugin does it after the impulse response
    // instead)
    if (spaceDegInProcess && order > 0)
        applySpaceDegradation(out.getArrayOfWritePointers(), juce::jmin(order, kMaxOrder),
                              numSamples, p);
    spaceErosionNow = eroder.erosionNow(p.space);
    cloudGrainsNow = cloudGrainsActive;

    // ---- master gain (smoothed) + meters
    const float step = (p.masterGain - masterSmoothed) / (float)numSamples;
    for (int c = 0; c < usedChannels; ++c)
    {
        float g = masterSmoothed;
        float *o = out.getWritePointer(c);
        for (int i = 0; i < numSamples; ++i)
        {
            g += step;
            o[i] *= g;
        }
    }
    {
        for (int k = 0; k < roomSends; ++k)
        {
            float gk = masterSmoothed;
            for (int i = 0; i < numSamples; ++i)
            {
                gk += step;
                roomSend[(size_t)k][(size_t)(roomOffset + i)] *= gk;
            }
        }
    }
    if (nearUsed)
    {
        float g = masterSmoothed;
        for (int i = 0; i < numSamples; ++i)
        {
            g += step;
            nearL[(size_t)i] *= g;
            nearR[(size_t)i] *= g;
        }
    }
    masterSmoothed = p.masterGain;

    // ---- bookkeeping for the UI
    int count = 0, frozen = 0;
    std::array<uint64_t, kNumStops> sounding{};
    for (auto &v : voices)
        if (v.active)
        {
            ++count;
            frozen += v.frozen ? 1 : 0;
            // (the wind it gets, for the light; two voices of one pipe: the stronger)
            const float w = v.windSm < 0.0f ? 1.0f : v.windSm;
            auto &wn = windNow[(size_t)v.stop][(size_t)v.key];
            const uint64_t bit = (uint64_t)1 << v.key;
            if ((sounding[(size_t)v.stop] & bit) == 0 || w > wn.load(std::memory_order_relaxed))
                wn.store(w, std::memory_order_relaxed);
            sounding[(size_t)v.stop] |= bit;
        }
    for (int s = 0; s < kNumStops; ++s)
        soundingMask[(size_t)s] = sounding[(size_t)s];
    activeVoices = count;
    frozenVoices = frozen;
    uint64_t mask = 0;
    for (int k = 0; k < kNumKeys; ++k)
        if (keyHeld[(size_t)k] || keySustained[(size_t)k])
            mask |= (uint64_t)1 << k;
    heldMask = mask;
    timeSeconds = timeSeconds.load() + blockSeconds;
}
} // namespace rysum

namespace rysum
{
void OrganEngine::syncPhases(const double *motion, const double *lfo) noexcept
{
    auto pull = [](double cur, double target)
    {
        const double err = target - cur;
        return std::abs(err) > 0.25 ? target : cur + 0.3 * err;
    };
    for (int s = 0; s < kNumStops; ++s)
        motionPhase[(size_t)s] = pull(motionPhase[(size_t)s].load(), motion[s]);
    for (int i = 0; i < kNumLfos; ++i)
    {
        lfoPhase[(size_t)i] = pull(lfoPhase[(size_t)i], lfo[i]);
        lfoPhaseOut[(size_t)i] = lfoPhase[(size_t)i];
    }
}
} // namespace rysum
