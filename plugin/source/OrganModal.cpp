// "Glocken": a struck register made by synthesis. Every note is a body ringing in its own modes,
// struck by a mallet, and a source of its own in the room (at the place of a chosen stop's pipe).
#include "OrganEngine.h"

namespace rysum
{
namespace
{
/** one mode of a body: frequency ratio to the named pitch, level, decay relative to the body's,
    and how far it is split into a beating pair (a fraction of its frequency) */
struct ModeSpec
{
    float ratio, gain, t;
};

struct Material
{
    const ModeSpec *modes;
    int count;
    float decayMul; // the body's ring against the "Nachklang" setting
    float split;    // its own split pairs (a bell, a bowl), before "Schimmer"
};

// a church bell: hum, prime, tierce (minor), quint, nominal and the partials above (Rayleigh; the
// "strike note" sounds at the prime)
constexpr ModeSpec kBell[]{{0.5f, 0.55f, 1.6f},   {1.0f, 0.6f, 1.0f},     {1.183f, 0.7f, 0.8f},
                           {1.506f, 0.35f, 0.6f}, {2.0f, 0.9f, 0.55f},    {2.514f, 0.45f, 0.4f},
                           {2.662f, 0.5f, 0.38f}, {3.011f, 0.4f, 0.3f},   {4.166f, 0.3f, 0.22f},
                           {4.84f, 0.2f, 0.18f},  {5.433f, 0.25f, 0.15f}, {6.796f, 0.15f, 0.1f}};
// a metal bar free at both ends (glockenspiel, celesta)
constexpr ModeSpec kBar[]{{1.0f, 1.0f, 1.0f},    {2.756f, 0.55f, 0.5f}, {5.404f, 0.35f, 0.3f},
                          {8.933f, 0.22f, 0.18f}, {13.344f, 0.14f, 0.11f}, {18.64f, 0.09f, 0.07f},
                          {24.81f, 0.06f, 0.05f}};
// a tuned wooden bar (marimba: the first overtone tuned two octaves up)
constexpr ModeSpec kWood[]{{1.0f, 1.0f, 1.0f},   {3.99f, 0.45f, 0.35f}, {9.14f, 0.25f, 0.12f},
                           {15.5f, 0.12f, 0.06f}, {23.0f, 0.06f, 0.04f}};
// a thin rectangular plate (sides 1 : 1.4): f ~ m^2 + (n / 1.4)^2, sorted
constexpr ModeSpec kPlate[]{{1.0f, 1.0f, 1.0f},    {1.98f, 0.8f, 0.85f},  {2.53f, 0.75f, 0.8f},
                            {3.51f, 0.6f, 0.7f},   {3.62f, 0.6f, 0.7f},   {5.06f, 0.5f, 0.6f},
                            {5.41f, 0.45f, 0.55f}, {6.08f, 0.45f, 0.5f},  {7.03f, 0.4f, 0.45f},
                            {7.69f, 0.35f, 0.42f}, {8.62f, 0.3f, 0.38f},  {9.5f, 0.28f, 0.35f},
                            {10.2f, 0.25f, 0.3f},  {11.9f, 0.2f, 0.26f}};
// a singing bowl: few, long modes, every one a beating pair
constexpr ModeSpec kBowl[]{{1.0f, 1.0f, 1.0f},   {2.71f, 0.6f, 0.8f},   {5.02f, 0.45f, 0.6f},
                           {7.9f, 0.3f, 0.45f},   {11.4f, 0.2f, 0.35f},  {15.4f, 0.12f, 0.25f}};

constexpr Material kMaterials[]{{kBell, 12, 1.5f, 0.0015f},
                                {kBar, 7, 1.0f, 0.0f},
                                {kWood, 5, 0.25f, 0.0f},
                                {kPlate, 14, 1.2f, 0.0f},
                                {kBowl, 6, 2.0f, 0.004f}};
constexpr int kNumMaterials = (int)(sizeof(kMaterials) / sizeof(kMaterials[0]));

// (calibrated in RenderTest: a full stroke of the middle c' is about as loud as one pipe)
constexpr float kModalGain = 0.35f;
// below this a mode (or a whole note) is gone (-110 dB)
constexpr float kModalFloor = 3.0e-6f;
} // namespace

Pos OrganEngine::modalPlace(const ModalVoice &v, const EngineParams &p) const noexcept
{
    return currentPosition(juce::jlimit(0, kNumStops - 1, v.stop), juce::jlimit(0, kNumKeys - 1, v.key), p);
}

void OrganEngine::modalTune(ModalVoice &v, float cents) noexcept
{
    const float k = std::exp2(cents / 1200.0f);
    for (int m = 0; m < v.numModes; ++m)
    {
        const float wm = juce::jmin(v.w[(size_t)m] * k, 0.47f * juce::MathConstants<float>::twoPi);
        v.pr[(size_t)m] = v.rad[(size_t)m] * std::cos(wm);
        v.pi[(size_t)m] = v.rad[(size_t)m] * std::sin(wm);
    }
    v.bendNow = cents;
}

void OrganEngine::modalNoteOn(const juce::MidiMessage &m, const EngineParams &p) noexcept
{
    const auto &mp = p.modal;
    const int ch = juce::jlimit(1, 16, m.getChannel());
    const int midi = m.getNoteNumber();
    const int id = (ch - 1) * 128 + midi;
    // the pitch: the tuning's own (free tuning: its table; else the keyboard's tuning, on every MIDI
    // note, not only on the organ's keys), and the Stimmton
    double hz = 0.0;
    int key = -1;
    if (notesNow != nullptr)
    {
        const int ti = tableIndex(id);
        if (!notesNow->mapped[(size_t)ti])
            return;
        hz = notesNow->hz[(size_t)ti];
        key = pipeForFreeNote(id, p);
    }
    else
    {
        hz = keyboardTuningHz(p.tuning, midi);
        key = keyIndexForMidi(midi);
    }
    if (!(hz > 1.0))
        return;
    hz *= std::exp2(p.pitchCents / 1200.0) * (double)juce::jlimit(0.125f, 8.0f, mp.octave);
    if (key < 0) // (no pipe of its own: it stands at the pipe nearest in pitch)
    {
        int best = 0, bd = 1000;
        for (int k = 0; k < kNumKeys; ++k)
            if (const int d = std::abs(kPhysKeys[(size_t)k] - midi); d < bd)
            {
                bd = d;
                best = k;
            }
        key = best;
    }
    const float vel = juce::jlimit(0.0f, 1.0f, m.getFloatVelocity());
    const float fsr = (float)sr;

    // the voice: this note ringing still (struck again: the mallet hits the body as it moves), else a
    // free one, else the quietest
    ModalVoice *v = nullptr;
    for (auto &c : modalVoices)
        if (c.on && c.noteId == id && c.startAt < 0 && c.numModes == c.fullModes)
        {
            v = &c;
            break;
        }
    const bool again = v != nullptr;
    if (v == nullptr)
        for (auto &c : modalVoices)
            if (!c.on)
            {
                v = &c;
                break;
            }
    if (v == nullptr)
    {
        float q = 1.0e9f;
        for (auto &c : modalVoices)
            if (c.startAt < 0 && c.peak < q)
            {
                q = c.peak;
                v = &c;
            }
        if (v == nullptr)
            return;
        releaseSlot(v->src.erSlot);
    }
    if (!again)
    {
        const int keepSlot = v->src.erSlot;
        *v = ModalVoice{};
        v->src.erSlot = keepSlot;
        v->src.fresh = true;
    }
    v->on = true;
    v->held = true;
    v->pedal = false;
    v->noteId = id;
    v->ch = ch;
    v->key = key;
    v->stop = juce::jlimit(0, kNumStops - 1, mp.place);
    v->room = juce::jlimit(0, kNumRooms - 1, p.stopRoom[(size_t)v->stop]);
    v->startAt = juce::jlimit(0, kSubBlock - 1, midiAtNow);
    v->hz = hz;
    v->posTick = 0;

    // the mallet: a raised-cosine contact, shorter (brighter) the harder the mallet and the stroke
    const float hard = juce::jlimit(0.0f, 1.0f, mp.hard);
    const float contact = (0.005f * std::pow(0.024f, hard)) * (1.6f - 0.9f * vel); // 5 ms .. 0.12 ms
    v->exN = juce::jmax(2, (int)(contact * fsr));
    v->exPos = 0;
    const float level = mp.level * kModalGain * (0.08f + 0.92f * std::pow(vel, 1.6f));
    v->exGain = level * 2.0f / (float)v->exN; // (the pulse's area = level)
    v->noiseGain = level * 0.6f * juce::jlimit(0.0f, 1.0f, mp.noise) * (0.3f + 0.7f * vel);
    const float nfc = juce::jlimit(400.0f, 0.45f * fsr, 1.2f / contact);
    v->noiseA = 1.0f - std::exp(-juce::MathConstants<float>::twoPi * nfc / fsr);

    if (again)
    {
        v->damped = false; // (the damper lifts: its modes ring as long as before)
        for (int i = 0; i < v->numModes; ++i)
        {
            v->rad[(size_t)i] = std::exp(-6.91f / (juce::jmax(0.01f, v->env[(size_t)i]) * fsr));
        }
        modalTune(*v, v->bendNow);
        return;
    }

    // the body: its modes, struck where "Anschlagstelle" says, decaying by "Nachklang" / "Daempfung"
    const auto &mat = kMaterials[juce::jlimit(0, kNumMaterials - 1, mp.material)];
    const float xs = 0.05f + 0.45f * juce::jlimit(0.0f, 1.0f, mp.strike);
    const float shim = juce::jlimit(0.0f, 1.0f, mp.shimmer);
    const float split = mat.split + 0.006f * shim * shim;
    const float f1 = (float)hz;
    XorShift r(0x5bd1e995u ^ (uint32_t)(id * 2654435761u));
    float norm = 0.0f;
    int n = 0;
    for (int i = 0; i < mat.count && n < kModalModes; ++i)
    {
        const auto &ms = mat.modes[i];
        const float f = f1 * ms.ratio * (1.0f + 0.003f * shim * r.bi());
        if (f >= 0.45f * fsr || f < 20.0f)
            continue;
        float t60 = juce::jmax(0.05f, mp.decay) * mat.decayMul * ms.t *
                    std::pow(juce::jmin(1.0f, f1 / f), 0.8f * juce::jlimit(0.0f, 1.0f, mp.damp));
        if (f > 3000.0f) // (the air and the body's own losses take the highest soonest)
            t60 *= std::pow(3000.0f / f, 0.6f + 0.8f * mp.damp);
        t60 = juce::jlimit(0.01f, 60.0f, t60);
        const float where = 0.25f + 0.75f * std::abs(std::sin(juce::MathConstants<float>::pi * (float)(i + 1) * xs));
        const float g = ms.gain * where;
        norm += g * g;
        const bool pair = split > 0.0f && n + 1 < kModalModes && f * (1.0f + split) < 0.45f * fsr;
        for (int h = 0; h < (pair ? 2 : 1); ++h)
        {
            const float fh = h == 0 ? f : f * (1.0f + split);
            const size_t k = (size_t)n;
            v->w[k] = juce::MathConstants<float>::twoPi * fh / fsr;
            v->env[k] = t60;
            v->rad[k] = std::exp(-6.91f / (t60 * fsr));
            v->amp[k] = pair ? g * 0.7071f : g;
            v->grp[k] = (uint8_t)(i == 0 || i == 1 ? 0 : 1 + (i & 1)); // the upper ones: the sides
            v->zr[k] = v->zi[k] = 0.0f;
            ++n;
        }
    }
    v->numModes = v->fullModes = n;
    const float inv = norm > 0.0f ? 1.0f / std::sqrt(norm) : 1.0f;
    for (int i = 0; i < n; ++i)
        v->amp[(size_t)i] *= inv;
    v->bendNow = 0.0f;
    const float bend = mpeNow && ch >= 2 ? chBend[(size_t)(ch - 1)] * mpeBendCents : 0.0f;
    modalTune(*v, bend);
    if (n == 0)
        v->on = false;
}

void OrganEngine::modalDamp(ModalVoice &v, const EngineParams &p) noexcept
{
    const float d = juce::jlimit(0.0f, 1.0f, p.modal.release);
    if (d <= 0.0f || v.damped)
        return;
    v.damped = true;
    const float fsr = (float)sr;
    for (int m = 0; m < v.numModes; ++m)
    {
        const float t = v.env[(size_t)m];
        const float td = juce::jmin(t, t * std::pow(0.06f / juce::jmax(0.06f, t), d));
        v.rad[(size_t)m] = std::exp(-6.91f / (juce::jmax(0.01f, td) * fsr));
    }
    modalTune(v, v.bendNow);
}

void OrganEngine::modalNoteOff(int noteId, const EngineParams &p) noexcept
{
    for (auto &v : modalVoices)
        if (v.on && v.held && v.noteId == noteId)
        {
            if (sustainPedal)
            {
                v.pedal = true;
                continue;
            }
            v.held = false;
            modalDamp(v, p);
        }
}

void OrganEngine::renderModal(juce::AudioBuffer<float> &out, int n, const EngineParams &p) noexcept
{
    if (n <= 0 || n > kSubBlock)
        return;
    if (!modalRunning)
    {
        bool any = false;
        for (const auto &v : modalVoices)
            any = any || v.on;
        if (!any)
            return;
        modalRunning = true;
    }
    const auto &mp = p.modal;
    const float inv = 1.0f / (float)n;
    const float spread = juce::jlimit(0.0f, 1.0f, mp.spread);
    const int vgroups = spread > 0.001f ? 3 : 1;
    bool anyOn = false;
    for (int vi = 0; vi < kModalVoices; ++vi)
    {
        auto &v = modalVoices[(size_t)vi];
        if (!v.on)
            continue;
        anyOn = true;
        // the pedal let go: the notes it held are let go now
        if (v.pedal && !sustainPedal)
        {
            v.pedal = false;
            v.held = false;
            modalDamp(v, p);
        }
        // MPE: the note's own bend retunes its modes (the rings go on)
        const float bend = mpeNow && v.ch >= 2 ? chBend[(size_t)(v.ch - 1)] * mpeBendCents : 0.0f;
        if (std::abs(bend - v.bendNow) > 0.05f)
            modalTune(v, bend);

        // the place: where its pipe stands (moving with the stop), from the walking listener; asked
        // every fourth sub-block (and at the stroke)
        if (v.posTick-- <= 0 || v.src.fresh)
        {
            v.posTick = 3;
            const Pos home = modalPlace(v, p);
            v.src.pos = home;
            const Pos pos = heardFrom(home);
            gainsFor(pos, v.src.g1.data());
            const float dg = distanceGain(pos.dist, p.distAmount);
            for (auto &g : v.src.g1)
                g *= dg;
            if (vgroups > 1)
            {
                const float off = 70.0f * spread;
                for (int s = 0; s < 2; ++s)
                {
                    const Pos q{wrapAz(pos.az + (s == 0 ? off : -off)), pos.el, pos.dist};
                    gainsFor(q, v.sg1[(size_t)s].data());
                    for (auto &g : v.sg1[(size_t)s])
                        g *= dg;
                }
            }
            v.src.send1 = distanceGain(pos.dist, p.distAmount * 0.35f) * mp.send;
            v.src.sendAz1 = p.roomFollow ? pos.az : p.roomBaseAz;
            const float fc = juce::jlimit(1200.0f, 20000.0f, 20000.0f / (1.0f + p.air * pos.dist / 5.0f));
            v.src.airA = fc >= 19999.0f ? 1.0f : 1.0f - std::exp(-juce::MathConstants<float>::twoPi * fc / (float)sr);
            if (v.src.fresh)
            {
                v.src.g0 = v.src.g1;
                v.sg0 = v.sg1;
                v.src.send0 = v.src.send1;
                v.src.sendAz0 = v.src.sendAz1;
                v.src.fresh = false;
            }
        }
        if (roomOnNow)
        {
            if (v.src.erSlot < 0)
            {
                v.src.erSlot = allocSlot(-1, -1);
                if (v.src.erSlot >= 0)
                    erSlots[(size_t)v.src.erSlot].input = kModalInput + vi;
            }
        }
        else
            releaseSlot(v.src.erSlot);

        // the sound: the mallet's pulse into every mode, from the sample it is struck at
        std::array<std::array<float, kSubBlock>, 3> y{};
        const int from = v.startAt >= 0 ? v.startAt : 0;
        v.startAt = -1;
        for (int i = from; i < n; ++i)
        {
            float x = 0.0f, knock = 0.0f;
            if (v.exPos < v.exN)
            {
                const float ph = ((float)v.exPos + 0.5f) / (float)v.exN;
                const float pulse = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * ph);
                x = v.exGain * pulse;
                v.noiseLp += v.noiseA * (modalRng.bi() - v.noiseLp);
                knock = v.noiseGain * pulse * v.noiseLp;
                ++v.exPos;
            }
            y[0][(size_t)i] += knock;
            for (int m = 0; m < v.numModes; ++m)
            {
                const size_t k = (size_t)m;
                const float zr = v.zr[k] * v.pr[k] - v.zi[k] * v.pi[k] + x;
                const float zi = v.zr[k] * v.pi[k] + v.zi[k] * v.pr[k];
                v.zr[k] = zr;
                v.zi[k] = zi;
                y[(size_t)(vgroups > 1 ? v.grp[k] : 0)][(size_t)i] += v.amp[k] * zi;
            }
        }
        // modes that have died are dropped (the last one takes the place)
        for (int m = 0; m < v.numModes;)
        {
            const size_t k = (size_t)m;
            const float mag = v.amp[k] * (std::abs(v.zr[k]) + std::abs(v.zi[k]));
            if (v.exPos >= v.exN && mag < kModalFloor * 0.25f)
            {
                const size_t l = (size_t)(v.numModes - 1);
                v.zr[k] = v.zr[l]; v.zi[k] = v.zi[l]; v.pr[k] = v.pr[l]; v.pi[k] = v.pi[l];
                v.rad[k] = v.rad[l]; v.amp[k] = v.amp[l]; v.w[k] = v.w[l]; v.env[k] = v.env[l];
                v.grp[k] = v.grp[l];
                --v.numModes;
            }
            else
                ++m;
        }

        // the air between it and the listener, then into the channels (gains glide over the block)
        float peak = 0.0f;
        for (int g = 0; g < vgroups; ++g)
        {
            float a = v.air[(size_t)g];
            auto &yg = y[(size_t)g];
            for (int i = 0; i < n; ++i)
            {
                a += v.src.airA * (yg[(size_t)i] - a);
                yg[(size_t)i] = a;
                peak = juce::jmax(peak, std::abs(a));
            }
            v.air[(size_t)g] = std::abs(a) < 1.0e-20f ? 0.0f : a;
        }
        v.peak = peak;
        if (peak > 1.0e-9f)
        {
            std::array<float, kSubBlock> ramp{}, mono{}, monoRamp{};
            for (int g = 0; g < vgroups; ++g)
            {
                auto &yg = y[(size_t)g];
                for (int i = 0; i < n; ++i)
                {
                    ramp[(size_t)i] = yg[(size_t)i] * (float)i;
                    mono[(size_t)i] += yg[(size_t)i];
                }
                const auto &G0 = g == 0 ? v.src.g0 : v.sg0[(size_t)(g - 1)];
                const auto &G1 = g == 0 ? v.src.g1 : v.sg1[(size_t)(g - 1)];
                for (int ch = 0; ch < usedChannels; ++ch)
                {
                    const float a = G0[(size_t)ch], d = (G1[(size_t)ch] - a) * inv;
                    float *o = out.getWritePointer(ch);
                    if (std::abs(a) > 1.0e-9f)
                        juce::FloatVectorOperations::addWithMultiply(o, yg.data(), a, n);
                    if (std::abs(d) > 1.0e-12f)
                        juce::FloatVectorOperations::addWithMultiply(o, ramp.data(), d, n);
                }
            }
            // the room hears the whole note from its place
            for (int i = 0; i < n; ++i)
                monoRamp[(size_t)i] = mono[(size_t)i] * (float)i;
            const double a0 = juce::degreesToRadians((double)v.src.sendAz0),
                         a1 = juce::degreesToRadians((double)v.src.sendAz1);
            for (int k = 0; k < roomSends; ++k)
            {
                const int mm = (k + 1) / 2;
                const float w0 = k == 0 ? 1.0f : (float)(k % 2 == 1 ? std::cos(mm * a0) : std::sin(mm * a0));
                const float w1 = k == 0 ? 1.0f : (float)(k % 2 == 1 ? std::cos(mm * a1) : std::sin(mm * a1));
                const float g0 = v.src.send0 * w0, g1 = v.src.send1 * w1;
                float *dst = roomSend[(size_t)k].data() + roomOffset;
                if (std::abs(g0) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(dst, mono.data(), g0, n);
                if (std::abs(g1 - g0) > 1.0e-12f)
                    juce::FloatVectorOperations::addWithMultiply(dst, monoRamp.data(), (g1 - g0) * inv, n);
                if (k == 0 && v.room > 0 && roomOnNow)
                {
                    float *d2 = rt[(size_t)v.room].send.data() + roomOffset;
                    if (std::abs(g0) > 1.0e-12f)
                        juce::FloatVectorOperations::addWithMultiply(d2, mono.data(), g0, n);
                    if (std::abs(g1 - g0) > 1.0e-12f)
                        juce::FloatVectorOperations::addWithMultiply(d2, monoRamp.data(), (g1 - g0) * inv, n);
                }
            }
            if (v.src.erSlot >= 0)
            {
                float *er = erRing.data() + (size_t)v.src.erSlot * (size_t)kErRing;
                for (int i = 0; i < n; ++i)
                    er[(erClock + (uint32_t)i) & (kErRing - 1)] += mono[(size_t)i];
            }
        }
        v.src.g0 = v.src.g1;
        v.sg0 = v.sg1;
        v.src.send0 = v.src.send1;
        v.src.sendAz0 = v.src.sendAz1;
        v.age += n;
        // rung out
        if (v.exPos >= v.exN && (v.numModes == 0 || (peak < kModalFloor && v.age > (int)(0.05 * sr))))
        {
            v.on = false;
            releaseSlot(v.src.erSlot);
        }
    }
    if (!anyOn)
        modalRunning = false;
}
} // namespace rysum
