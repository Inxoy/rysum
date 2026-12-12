// The hybrid model of the pipes and the modal key clicks, built from rysum_model.json when the
// library loads (the physical modelling, phase 3; the analysis is scripts/analyse_pipe_model.py and
// scripts/analyse_action_noises.py). Everything here runs on the loading thread: the audio thread
// only reads the buffers it makes.
#include "SampleLibrary.h"
#include "SampleArchive.h"

#include <juce_dsp/juce_dsp.h>

namespace rysum
{
namespace
{
constexpr int kBands = 24;
// Zwicker's critical bands (the analysis' bark_edges_hz)
constexpr float kBarkEdges[kBands + 1]{0,    100,  200,  300,  400,  510,  630,  770,   920,
                                       1080, 1270, 1480, 1720, 2000, 2320, 2700, 3150,  3700,
                                       4400, 5300, 6400, 7700, 9500, 12000, 15500};

/** noise of length n (a power of two) with the given mean square per Bark band, made in the
    frequency domain with random phases - so it loops without a seam. 'pow' is linear power. */
std::vector<float> bandNoise(const float *pow, int n, double sr, juce::Random &rnd)
{
    const int order = juce::roundToInt(std::log2((double)n));
    juce::dsp::FFT fft(order);
    std::vector<float> d((size_t)(2 * n), 0.0f);
    // bins per band, then each bin's amplitude so the band holds its power
    std::array<int, kBands> count{};
    const double binHz = sr / n;
    auto bandOf = [&](double f)
    {
        if (f < 20.0)
            return -1;
        for (int b = 0; b < kBands; ++b)
            if (f < kBarkEdges[b + 1])
                return b;
        return kBands; // above 15.5 kHz: the last band's density, halved
    };
    for (int k = 1; k < n / 2; ++k)
    {
        const int b = bandOf(k * binHz);
        if (b >= 0 && b < kBands)
            ++count[(size_t)b];
    }
    for (int k = 1; k < n / 2; ++k)
    {
        const int b = bandOf(k * binHz);
        if (b < 0)
            continue;
        const int bb = juce::jmin(b, kBands - 1);
        const double dens = count[(size_t)bb] > 0 ? (double)pow[bb] / count[(size_t)bb] : 0.0;
        const double a = std::sqrt(juce::jmax(0.0, dens)) * (b == kBands ? 0.5 : 1.0);
        const double ph = juce::MathConstants<double>::twoPi * rnd.nextDouble();
        d[(size_t)(2 * k)] = (float)(a * std::cos(ph));
        d[(size_t)(2 * k + 1)] = (float)(a * std::sin(ph));
    }
    fft.performRealOnlyInverseTransform(d.data());
    d.resize((size_t)n);
    return d;
}

double meanSquare(const std::vector<float> &v, size_t a = 0, size_t b = (size_t)-1)
{
    b = juce::jmin(b, v.size());
    double s = 0.0;
    for (size_t i = a; i < b; ++i)
        s += (double)v[i] * v[i];
    return b > a ? s / (double)(b - a) : 0.0;
}

void scaleTo(std::vector<float> &v, double rms)
{
    const double ms = meanSquare(v);
    if (ms <= 0.0)
        return;
    const float g = (float)(rms / std::sqrt(ms));
    for (auto &x : v)
        x *= g;
}

bool readBands(const juce::var &arr, float *dst)
{
    auto *a = arr.getArray();
    if (a == nullptr || a->size() != kBands)
        return false;
    for (int b = 0; b < kBands; ++b)
        dst[b] = (float)std::pow(10.0, juce::jlimit(-140.0, 40.0, (double)(*a)[b]) / 10.0);
    return true;
}

/** one pipe: the attack tone, the chiff from the attack's bands (10 ms frames, overlap-added
    with a Hann window at a constant variance), the breath and the puff as loops */
std::shared_ptr<const PipeModel> buildPipe(const juce::var &row, const Pipe &pipe, const juce::File &folder,
                                           const std::function<std::shared_ptr<const Sample>(const juce::File &)> &read,
                                           juce::Random &rnd)
{
    const auto toneFile = row["attack_tone"].toString();
    if (toneFile.isEmpty() || pipe.sample == nullptr)
        return nullptr;
    auto tone = read(folder.getChildFile(toneFile));
    if (tone == nullptr || tone->size() < pipe.onset + 2 * PipeModel::kHandOver ||
        tone->size() > pipe.sample->size())
        return nullptr;
    auto m = std::make_shared<PipeModel>();
    m->attackTone = tone;
    m->toneEnd = tone->size() - 1;
    const double sr = pipe.sample->sampleRate > 0.0 ? pipe.sample->sampleRate : 48000.0;

    // the tone's mean square in the loop (the bands are relative to it)
    const auto &d = pipe.sample->data;
    const int la = pipe.hasLoop() ? pipe.loopStart : juce::jmin((int)d.size() - 1, pipe.attackEnd);
    const int lb = pipe.hasLoop() ? pipe.loopEnd : juce::jmax(la + 1, pipe.release);
    const double toneMs = juce::jmax(1.0e-14, meanSquare(d, (size_t)la, (size_t)lb));

    float steady[kBands]{}, rel[kBands]{};
    const bool haveSteady = readBands(row["steady"]["bands_db"], steady);
    if (!haveSteady)
        return nullptr;
    // the breath: a loop of 16384 samples (0.34 s), unit RMS
    m->air = bandNoise(steady, 16384, sr, rnd);
    scaleTo(m->air, 1.0);
    // the puff: the release's spectrum (where the release has hardly anything, the breath's)
    if (!readBands(row["release"]["bands_db"], rel))
        std::copy(std::begin(steady), std::end(steady), std::begin(rel));
    {
        double sum = 0.0;
        for (float p : rel)
            sum += p;
        if (sum < 1.0e-12)
            std::copy(std::begin(steady), std::end(steady), std::begin(rel));
    }
    m->puff = bandNoise(rel, 8192, sr, rnd);
    scaleTo(m->puff, 1.0);
    if (const auto &g = row["waveguide"]; g.isObject() && (bool)g["speaks"])
    {
        auto &w = m->wg;
        auto f = [&g](const char *k, float def) { return g.hasProperty(k) ? (float)(double)g[k] : def; };
        w.lpA = f("lp_a", 0.3f);
        w.jetRatio = f("jet_ratio", 0.05f);
        w.drive = f("drive", 2.0f);
        w.bias = f("bias", 0.3f);
        w.loss = f("loss", 0.95f);
        w.noise = f("noise", 0.005f);
        w.mouth = f("mouth", 0.3f);
        w.delayCorr = f("delay_corr", 1.5f);
        w.gain = f("gain", 0.01f);
        w.cents = f("cents", 0.0f);
        w.open = (bool)g["open"];
        w.valid = w.gain > 0.0f && w.loss < 1.0f;
    }
    m->pulseDepth = juce::jlimit(0.0f, 0.5f, (float)(double)row["steady"]["pulse_depth"]);
    m->puffGain = (float)std::pow(10.0, juce::jlimit(-6.0, 12.0, (double)row["release"]["noise_rise_db"]) / 40.0);

    // the chiff: frame by frame from the onset; after the measured frames the steady breath,
    // until the attack tone ends
    const int hop = juce::roundToInt(0.01 * sr);
    constexpr int win = 1024;
    const int len = juce::jmax(0, m->toneEnd - pipe.onset);
    std::vector<float> out((size_t)len + (size_t)win, 0.0f), wsum((size_t)len + (size_t)win, 0.0f);
    const auto *frames = row["attack"]["bands_db"].getArray();
    std::array<float, win> w{};
    for (int i = 0; i < win; ++i)
        w[(size_t)i] = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float)i / (float)win);
    for (int f = 0; f * hop < len; ++f)
    {
        float pw[kBands]{};
        if (frames == nullptr || f >= frames->size() || !readBands((*frames)[f], pw))
            std::copy(std::begin(steady), std::end(steady), std::begin(pw));
        double total = 0.0;
        for (int b = 0; b < kBands; ++b)
        {
            pw[b] *= (float)toneMs;
            total += pw[b];
        }
        auto seg = bandNoise(pw, win, sr, rnd);
        scaleTo(seg, std::sqrt(total));
        const size_t at = (size_t)(f * hop);
        for (int i = 0; i < win && at + (size_t)i < out.size(); ++i)
        {
            out[at + (size_t)i] += w[(size_t)i] * seg[(size_t)i];
            wsum[at + (size_t)i] += w[(size_t)i] * w[(size_t)i];
        }
    }
    out.resize((size_t)len);
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = wsum[i] > 1.0e-6f ? out[i] / std::sqrt(wsum[i]) : 0.0f;
    // (the frames start at the onset: the first window's rise is the chiff's own; 2 ms more)
    const int fadeIn = juce::jmin(len, juce::roundToInt(0.002 * sr));
    for (int i = 0; i < fadeIn; ++i)
        out[(size_t)i] *= (float)i / (float)fadeIn;
    m->chiff = std::move(out);
    return m;
}

/** a key click struck anew from its fit: up to eight damped modes, a little detuned, and a pulse
    with the click's octave spectrum, rise and decay, balanced as fitted and as loud as recorded */
std::shared_ptr<const Sample> strikeClick(const juce::var &fit, double sr, juce::Random &rnd)
{
    const auto *modes = fit["modes"].getArray();
    const auto &pulse = fit["pulse"];
    if (modes == nullptr || modes->isEmpty())
        return nullptr;
    double longest = (double)pulse["decay_t60_ms"];
    for (auto &mo : *modes)
        if ((double)mo["level_db"] > -30.0)
            longest = juce::jmax(longest, (double)mo["t60_ms"]);
    const int pre = juce::roundToInt(juce::jlimit(0.0, 0.06, (double)fit["onset_ms"] / 1000.0) * sr);
    // (at most 0.7 s: what rings longer is mostly the room, and it would cost memory)
    const int n = juce::roundToInt(juce::jlimit(0.15, 0.7, 1.3 * longest / 1000.0) * sr);
    std::vector<float> ym((size_t)n, 0.0f);
    for (auto &mo : *modes)
    {
        const double a = std::pow(10.0, (double)mo["level_db"] / 20.0);
        const double tau = juce::jmax(0.001, (double)mo["t60_ms"] / 1000.0 / std::log(1000.0));
        const double f = (double)mo["hz"] * (1.0 + 0.012 * (rnd.nextDouble() * 2.0 - 1.0));
        if (f <= 0.0 || f >= 0.45 * sr)
            continue;
        const double w = juce::MathConstants<double>::twoPi * f / sr, dec = std::exp(-1.0 / (tau * sr));
        double e = a;
        for (int i = 0; i < n; ++i, e *= dec)
            ym[(size_t)i] += (float)(e * std::sin(w * i));
    }
    // the pulse: noise with the octave spectrum (31.25 Hz .. 16 kHz), rising, then decaying
    int fftN = 1;
    while (fftN < n)
        fftN <<= 1;
    std::vector<float> yp;
    {
        const auto *oc = pulse["octave_db"].getArray();
        float pw[kBands]{};
        for (int b = 0; b < kBands; ++b)
        {
            const double fc = 0.5 * (kBarkEdges[b] + kBarkEdges[b + 1]);
            double db = -60.0;
            if (oc != nullptr && oc->size() == 10)
            {
                const double o = juce::jlimit(0.0, 9.0, std::log2(fc / 31.25));
                const int i0 = juce::jmin(8, (int)o);
                db = (double)(*oc)[i0] + (o - i0) * ((double)(*oc)[i0 + 1] - (double)(*oc)[i0]);
            }
            pw[b] = (float)(std::pow(10.0, db / 10.0) * (kBarkEdges[b + 1] - kBarkEdges[b]));
        }
        yp = bandNoise(pw, fftN, sr, rnd);
        yp.resize((size_t)n);
        const double rise = juce::jmax(0.0002, (double)pulse["rise_ms"] / 1000.0);
        const double tauP = juce::jmax(0.002, (double)pulse["decay_t60_ms"] / 1000.0 / std::log(1000.0));
        for (int i = 0; i < n; ++i)
        {
            const double t = i / sr;
            yp[(size_t)i] *= (float)(juce::jmin(1.0, t / rise) * std::exp(-juce::jmax(0.0, t - rise) / tauP));
        }
    }
    // the balance of the first 50 ms as fitted
    const size_t n50 = (size_t)juce::jmin(n, juce::roundToInt(0.05 * sr));
    const double em = meanSquare(ym, 0, n50), ep = meanSquare(yp, 0, n50);
    const double share = juce::jlimit(0.0, 0.98, (double)pulse["energy_share"]);
    const float kp = (float)(ep > 0.0 && em > 0.0 ? std::sqrt(share * em / ((1.0 - share) * ep)) : 1.0);
    auto s = std::make_shared<Sample>();
    s->sampleRate = sr;
    s->data.assign((size_t)(pre + n), 0.0f);
    float pk = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const float v = ym[(size_t)i] + kp * yp[(size_t)i];
        s->data[(size_t)(pre + i)] = v;
        pk = juce::jmax(pk, std::abs(v));
    }
    // the last 60 ms fade; then as loud as the recording
    const int fade = juce::jmin(n / 2, juce::roundToInt(0.06 * sr));
    for (int i = 0; i < fade; ++i)
        s->data[s->data.size() - 1 - (size_t)i] *= (float)i / (float)fade;
    const float g = pk > 0.0f ? (float)std::pow(10.0, (double)fit["peak_db"] / 20.0) / pk : 0.0f;
    for (auto &v : s->data)
        v *= g;
    return s;
}
} // namespace

void SampleLibrary::loadModel(const std::function<std::shared_ptr<const Sample>(const juce::File &)> &read,
                              const std::function<bool()> &shouldExit)
{
    const auto file = folder.getChildFile("rysum_model.json");
    const auto packed = SampleArchive::find(file);
    if (!file.existsAsFile() && packed == nullptr)
        return;
    const juce::var root = packed != nullptr
                               ? juce::JSON::parse(juce::String::fromUTF8(static_cast<const char *>(packed->getData()),
                                                                          (int)packed->getSize()))
                               : juce::JSON::parse(file);
    if (!root.isObject())
    {
        warnings.add("rysum_model.json could not be read");
        return;
    }
    juce::Random rnd(20261212);
    if (auto *stops = root["stops"].getDynamicObject())
        for (auto &prop : stops->getProperties())
        {
            const int si = stopIndexForId(prop.name.toString());
            if (si < 0 || prop.value.getArray() == nullptr)
                continue;
            for (auto &row : *prop.value.getArray())
            {
                if (shouldExit && shouldExit())
                    return;
                const int ki = keyIndexForMidi((int)row["key"]);
                if (ki < 0)
                    continue;
                auto &pipe = pipes[(size_t)si][(size_t)ki];
                if (!pipe.valid)
                    continue;
                if (auto m = buildPipe(row, pipe, folder, read, rnd))
                {
                    pipe.model = std::move(m);
                    ++modelPipes;
                }
            }
        }
    // the clicks: three strikes of every click whose fit is good
    if (auto *items = root["noises"]["items"].getDynamicObject())
        for (auto &prop : items->getProperties())
        {
            const auto kind = prop.name.toString();
            auto &pool = kind == "down" ? modelClicksDown : kind == "up" ? modelClicksUp : modelClicksOther;
            if (kind == "pull" || prop.value.getArray() == nullptr)
                continue;
            for (auto &fit : *prop.value.getArray())
            {
                if (!(bool)fit["usable"])
                    continue;
                for (int v = 0; v < 3; ++v)
                    if (auto s = strikeClick(fit, 48000.0, rnd))
                    {
                        NoiseSample ns;
                        ns.sample = s;
                        ns.kind = kind;
                        ns.peakDb = (float)(double)fit["peak_db"];
                        float pk = 0.0f;
                        for (auto x : s->data)
                            pk = juce::jmax(pk, std::abs(x));
                        ns.norm = juce::jlimit(0.25f, 16.0f, 0.5f / juce::jmax(1.0e-6f, pk));
                        pool.push_back(ns);
                    }
            }
        }
}
} // namespace rysum
