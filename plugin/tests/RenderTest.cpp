// Offline test: loads the sample folder, renders a few MIDI scenes through the engine
// in stereo and in AmbiX 5th order, writes WAV files and checks the results.
//   RysumRenderTest <samples folder> <output folder>
#include "Binaural.h"
#include "Convolver.h"
#include "Hexboard.h"
#include "HexTunings.h"
#include "CueDesign.h"
#include "SampleArchive.h"
#include "Lucier.h"
#include "LucierPiece.h"
#include "MeshAcoustics.h"
#include "OrganEngine.h"
#include "TimeDistance.h"
#include "RoomModels.h"
#include "RoomSim.h"
#include "RoomTail.h"
#include "Scala.h"
#include "Speakers.h"
#include "Transaural.h"
#include <chrono>
#include <functional>
#include <complex>
#include <set>
#include <iostream>
#include <juce_audio_formats/juce_audio_formats.h>

using namespace rysum;

static int failures = 0;
static void check(bool ok, const juce::String &what)
{
    std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
    if (!ok)
        ++failures;
}

static void testEncoder()
{
    std::cout << "encoder" << std::endl;
    float g[kMaxAmbiChannels];
    encodeAmbiX(90.0f, 0.0f, 1, g); // left
    check(std::abs(g[0] - 1) < 1e-5 && std::abs(g[1] - 1) < 1e-5 && std::abs(g[2]) < 1e-5 &&
              std::abs(g[3]) < 1e-5,
          "order 1, left: W=1 Y=1 Z=0 X=0");
    encodeAmbiX(0.0f, 90.0f, 1, g); // up
    check(std::abs(g[2] - 1) < 1e-5 && std::abs(g[1]) < 1e-5, "order 1, zenith: Z=1");
    encodeAmbiX(30.0f, 20.0f, 2, g);
    const double az = juce::degreesToRadians(30.0), el = juce::degreesToRadians(20.0);
    check(std::abs(g[4] - std::sqrt(3.0) / 2 * std::cos(el) * std::cos(el) * std::sin(2 * az)) <
              1e-5,
          "ACN4 = sqrt(3)/2 cos^2(el) sin(2az)");
    check(std::abs(g[6] - 0.5 * (3 * std::sin(el) * std::sin(el) - 1)) < 1e-5,
          "ACN6 = (3 sin^2 el - 1)/2");

    // SN3D orthogonality: mean over the sphere of Y_i*Y_j = delta_ij / (2l+1), up to the 7th order
    const int N = 240;
    std::vector<std::array<double, 64>> M(64);
    double wsum = 0;
    for (int a = 0; a < N; ++a)
        for (int b = 0; b < N; ++b)
        {
            const float azd =
                -180.0f + 360.0f * (static_cast<float>(a) + 0.5f) / static_cast<float>(N);
            const double u = -1.0 + 2.0 * (b + 0.5) / N; // sin(el) uniform -> equal area
            const float eld = (float)juce::radiansToDegrees(std::asin(u));
            encodeAmbiX(azd, eld, 7, g);
            for (int i = 0; i < 64; ++i)
                for (int j = 0; j < 64; ++j)
                    M[(size_t)i][(size_t)j] += (double)g[i] * g[j];
            wsum += 1;
        }
    double maxErr = 0;
    for (int i = 0; i < 64; ++i)
        for (int j = 0; j < 64; ++j)
        {
            const int l = (int)std::floor(std::sqrt((double)i));
            const double expect = i == j ? 1.0 / (2 * l + 1) : 0.0;
            maxErr = std::max(maxErr, std::abs(M[(size_t)i][(size_t)j] / wsum - expect));
        }
    check(maxErr < 2e-3,
          "SN3D orthogonality up to order 7 (max err " + juce::String(maxErr, 5) + ")");

    float s[2];
    encodeStereo(90.0f, s);
    check(s[0] > 0.999f && s[1] < 0.001f, "stereo: +90 = left");
    encodeStereo(0.0f, s);
    check(std::abs(s[0] - s[1]) < 1e-5 && std::abs(s[0] * s[0] + s[1] * s[1] - 1) < 1e-5,
          "stereo: centre equal power");
}

static void writeWav(const juce::File &f, const juce::AudioBuffer<float> &b, double sr);

// ---------------------------------------------------------------------------
// binaural: HRIR sets, MagLS filters, real-time decoder
// ---------------------------------------------------------------------------
static double bandDb(const std::vector<float> &x, double fs, double f0, double f1)
{
    const int n = 4096;
    juce::dsp::FFT fft(12);
    std::vector<float> b((size_t)(2 * n), 0.0f);
    for (int i = 0; i < juce::jmin((int)x.size(), n); ++i)
        b[(size_t)i] = x[(size_t)i];
    fft.performFrequencyOnlyForwardTransform(b.data(), true);
    double e = 0;
    int cnt = 0;
    for (int k = 1; k < n / 2; ++k)
    {
        const double f = k * fs / n;
        if (f >= f0 && f < f1)
        {
            e += (double)b[(size_t)k] * b[(size_t)k];
            ++cnt;
        }
    }
    return 10.0 * std::log10(juce::jmax(1e-30, e / juce::jmax(1, cnt)));
}

static double itdMs(const std::vector<float> &l, const std::vector<float> &r, double fs)
{
    // interaural phase delay, averaged over 200..500 Hz (no phase ambiguity for |ITD| < 1 ms)
    double sum = 0;
    int cnt = 0;
    for (double f = 200; f <= 500; f += 25)
    {
        std::complex<double> L, R;
        for (size_t i = 0; i < l.size(); ++i)
            L += (double)l[i] *
                 std::polar(1.0, -2.0 * juce::MathConstants<double>::pi * f * (double)i / fs);
        for (size_t i = 0; i < r.size(); ++i)
            R += (double)r[i] *
                 std::polar(1.0, -2.0 * juce::MathConstants<double>::pi * f * (double)i / fs);
        sum += std::arg(R / L) / (2.0 * juce::MathConstants<double>::pi * f);
        ++cnt;
    }
    return 1000.0 * sum / cnt;
}

[[maybe_unused]] static double itdXcorrMs(const std::vector<float> &l, const std::vector<float> &r,
                                          double fs)
{
    // cross-correlation of the low-passed ears (< 700 Hz: no ambiguity within +-1 ms); positive =
    // left ear first
    auto lp = [&](std::vector<float> x)
    {
        juce::IIRFilter f;
        f.setCoefficients(juce::IIRCoefficients::makeLowPass(fs, 700.0));
        f.processSamples(x.data(), (int)x.size());
        return x;
    };
    const auto a = lp(l), b = lp(r);
    const int maxLag = (int)(0.0012 * fs);
    int best = 0;
    double bv = -1e30;
    for (int lag = -maxLag; lag <= maxLag; ++lag)
    {
        double s = 0;
        for (int i = 0; i < (int)a.size(); ++i)
        {
            const int j = i + lag;
            if (j >= 0 && j < (int)b.size())
                s += (double)a[(size_t)i] * b[(size_t)j];
        }
        if (s > bv)
        {
            bv = s;
            best = lag;
        }
    }
    return 1000.0 * best / fs;
}

static void testBinaural(const juce::File &sofa)
{
    juce::String loadError;
    auto fab = HrirSet::fabian(loadError);
    check(fab != nullptr && fab->numDirections() > 1900,
          "FABIAN set built in (" + juce::String(fab != nullptr ? fab->numDirections() : 0) +
              " directions) " + loadError);
    if (fab == nullptr)
        return;

    std::unique_ptr<HrirSet> full;
    if (sofa.existsAsFile())
    {
        auto t0 = std::chrono::high_resolution_clock::now();
        full = HrirSet::fromSofa(sofa, loadError);
        const double secs =
            std::chrono::duration<double>(std::chrono::high_resolution_clock::now() - t0).count();
        check(full != nullptr && full->numDirections() == 11950 && full->length == 279,
              "SOFA read with libmysofa (" + juce::String(secs, 2) + " s) " + loadError);
        if (full != nullptr)
        {
            // the same direction in both: identical data (up to the 16-bit storage)
            int a = 0;
            double bestA = 1e9;
            for (int q = 0; q < fab->numDirections(); ++q)
            {
                const double dd =
                    std::abs(fab->az[(size_t)q] - 90.0f) + std::abs(fab->el[(size_t)q]);
                if (dd < bestA)
                {
                    bestA = dd;
                    a = q;
                }
            }
            std::cout << "comparing direction " << fab->az[(size_t)a] << " / " << fab->el[(size_t)a]
                      << std::endl;
            int b = -1;
            for (int q = 0; q < full->numDirections(); ++q)
                if (std::abs(full->az[(size_t)q] - fab->az[(size_t)a]) < 0.01f &&
                    std::abs(full->el[(size_t)q] - fab->el[(size_t)a]) < 0.01f)
                    b = q;
            double d = 0, e = 0;
            if (b >= 0)
                for (int i = 0; i < 240; ++i)
                {
                    const double x = full->get(b, 0)[i], y = fab->get(a, 0)[i];
                    d += (x - y) * (x - y);
                    e += x * x;
                }
            check(b >= 0 && d / e < 1e-6, "built-in FABIAN = SOFA file");
            // left source: left ear louder (coordinate convention of the SOFA reader)
            double el = 0, er = 0;
            for (int i = 0; i < full->length; ++i)
            {
                el += full->get(b, 0)[i] * full->get(b, 0)[i];
                er += full->get(b, 1)[i] * full->get(b, 1)[i];
            }
            check(b >= 0 && el > 4 * er, "SOFA: +90 deg is on the left");
        }
    }
    { // broken file
        auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                       .getChildFile("rysum_bad.sofa");
        tmp.replaceWithText("not a sofa file");
        auto bad = HrirSet::fromSofa(tmp, loadError);
        check(bad == nullptr && loadError.isNotEmpty(), "broken SOFA rejected: " + loadError);
        tmp.deleteFile();
    }

    const auto &ref = full != nullptr ? *full : *fab;
    auto nearest = [&](float az, float el)
    {
        int best = 0;
        double bd = 1e9;
        for (int q = 0; q < ref.numDirections(); ++q)
        {
            const double d = std::abs(wrapAz(ref.az[(size_t)q] - az)) *
                                 std::cos(juce::degreesToRadians((double)el)) +
                             std::abs(ref.el[(size_t)q] - el);
            if (d < bd)
            {
                bd = d;
                best = q;
            }
        }
        return best;
    };
    auto render = [](const BinauralFilters &f, float az, float el, int ear)
    {
        float g[kMaxAmbiChannels]{};
        encodeAmbiX(az, el, f.order, g);
        std::vector<float> y((size_t)f.length, 0.0f);
        for (int c = 0; c < f.numChannels; ++c)
            for (int i = 0; i < f.length; ++i)
                y[(size_t)i] += g[c] * f.get(ear, c)[i];
        return y;
    };
    const float dirsTest[][2]{{0, 0},   {30, 0},  {90, 0},     {135, 0}, {-60, 0},
                              {180, 0}, {45, 40}, {-120, -30}, {0, 70}};
    const double bands[]{250, 500, 1000, 2000, 4000, 8000, 16000};

    for (int order : {1, 3, 5})
    {
        auto t0 = std::chrono::high_resolution_clock::now();
        auto f = BinauralFilters::design(*fab, order, 48000.0, false);
        const double secs =
            std::chrono::duration<double>(std::chrono::high_resolution_clock::now() - t0).count();
        check(f != nullptr,
              "MagLS design order " + juce::String(order) + " (" + juce::String(secs, 2) + " s)");
        if (f == nullptr)
            continue;
        // compare with the measured HRIRs: band levels (after removing the overall gain) and ITD
        std::vector<double> diffs;
        double worstItd = 0, worstIld = 0;
        for (auto &d : dirsTest)
        {
            const int q = nearest(d[0], d[1]);
            std::vector<float> hl(ref.get(q, 0), ref.get(q, 0) + ref.length),
                hr(ref.get(q, 1), ref.get(q, 1) + ref.length);
            const auto yl = render(*f, ref.az[(size_t)q], ref.el[(size_t)q], 0),
                       yr = render(*f, ref.az[(size_t)q], ref.el[(size_t)q], 1);
            for (int b = 0; b + 1 < 7; ++b)
            {
                diffs.push_back(bandDb(yl, 48000, bands[b], bands[b + 1]) -
                                bandDb(hl, 48000, bands[b], bands[b + 1]));
                diffs.push_back(bandDb(yr, 48000, bands[b], bands[b + 1]) -
                                bandDb(hr, 48000, bands[b], bands[b + 1]));
            }
            worstItd = juce::jmax(worstItd, std::abs(itdMs(yl, yr, 48000) - itdMs(hl, hr, 48000)));
            const double ildH = bandDb(hl, 48000, 2000, 12000) - bandDb(hr, 48000, 2000, 12000);
            const double ildY = bandDb(yl, 48000, 2000, 12000) - bandDb(yr, 48000, 2000, 12000);
            worstIld = juce::jmax(worstIld, std::abs(ildH - ildY));
        }
        double mean = 0;
        for (auto x : diffs)
            mean += x;
        mean /= (double)diffs.size();
        double rms = 0;
        for (auto x : diffs)
            rms += (x - mean) * (x - mean);
        rms = std::sqrt(rms / (double)diffs.size());
        std::cout << "binaural order " << order << ": band error " << rms << " dB rms (gain "
                  << mean << " dB), worst ITD error " << worstItd * 1000.0
                  << " us, worst ILD error " << worstIld << " dB" << std::endl;
        if (order == 5)
            check(rms < 1.5 && worstItd < 0.03 && worstIld < 5.0,
                  "order 5 matches the measured HRTFs");
        if (order == 3)
            check(rms < 1.5 && worstItd < 0.04, "order 3 close to the measured HRTFs");
        if (order == 1)
            check(rms < 3.5 && worstItd < 0.1, "order 1: ITDs right");
    }

    // real-time decoder = direct convolution, 128 samples later; head rotation
    {
        auto f = BinauralFilters::design(*fab, 3, 48000.0, true);
        check(f != nullptr, "design with diffuse-field EQ");
        BinauralDecoder dec(*f);
        const int n = 4096, K = f->numChannels;
        std::vector<std::vector<float>> in((size_t)K, std::vector<float>((size_t)n, 0.0f));
        float g[kMaxAmbiChannels]{};
        encodeAmbiX(60.0f, 10.0f, 3, g);
        juce::Random rnd(3);
        std::vector<float> src((size_t)n);
        for (auto &x : src)
            x = rnd.nextFloat() * 2.0f - 1.0f;
        for (int c = 0; c < K; ++c)
            for (int i = 0; i < n; ++i)
                in[(size_t)c][(size_t)i] = src[(size_t)i] * g[c];
        std::vector<float> L((size_t)n), R((size_t)n);
        std::vector<float *> ptr;
        for (auto &v : in)
            ptr.push_back(v.data());
        for (int start = 0; start < n; start += 100) // odd block size
        {
            const int m = juce::jmin(100, n - start);
            std::vector<float *> p2;
            for (auto *q : ptr)
                p2.push_back(q + start);
            dec.process(p2.data(), m, L.data() + start, R.data() + start, 0.0f);
        }
        double err = 0, en = 0;
        for (int i = 1000; i < n; ++i)
        {
            double y = 0;
            for (int c = 0; c < K; ++c)
                for (int j = 0; j < f->length; ++j)
                {
                    const int s = i - BinauralDecoder::kBlock - j;
                    if (s >= 0)
                        y += (double)f->get(0, c)[j] * src[(size_t)s] * g[c];
                }
            err += (y - L[(size_t)i]) * (y - L[(size_t)i]);
            en += y * y;
        }
        std::cout << "binaural decoder vs direct convolution: " << 10 * std::log10(err / en)
                  << " dB" << std::endl;
        check(err / en < 1e-8, "decoder = convolution with the filters (128 samples latency)");

        // a source in front, head turned 90 deg to the left: it is now on the right
        auto turned = [&](float yaw)
        {
            BinauralDecoder d2(*f);
            std::vector<std::vector<float>> x((size_t)K, std::vector<float>((size_t)n, 0.0f));
            float gg[kMaxAmbiChannels]{};
            encodeAmbiX(0.0f, 0.0f, 3, gg);
            for (int c = 0; c < K; ++c)
                for (int i = 0; i < n; ++i)
                    x[(size_t)c][(size_t)i] = src[(size_t)i] * gg[c];
            std::vector<float *> p;
            for (auto &v : x)
                p.push_back(v.data());
            std::vector<float> l((size_t)n), r((size_t)n);
            for (int start = 0; start < n; start += 256)
            {
                std::vector<float *> p2;
                for (auto *q : p)
                    p2.push_back(q + start);
                d2.process(p2.data(), 256, l.data() + start, r.data() + start, yaw);
            }
            double el = 0, er = 0;
            for (int i = 1024; i < n; ++i)
            {
                el += l[(size_t)i] * l[(size_t)i];
                er += r[(size_t)i] * r[(size_t)i];
            }
            return 10.0 * std::log10(el / er);
        };
        const double ild0 = turned(0.0f), ild90 = turned(90.0f);
        std::cout << "head rotation: front L/R " << ild0
                  << " dB, head turned left 90 deg: " << ild90 << " dB" << std::endl;
        check(std::abs(ild0) < 2.0 && ild90 < -6.0, "head rotation turns the scene");

        {
            // the Doppler shift as an instrument: as before by default; a limit in cents; up and down apart; snapped
            EngineParams dp;
            float step = 0.0f;
            const float phys = 1200.0f * std::log2(343.0f / (343.0f + 10.0f));
            const float c0 = OrganEngine::dopplerCents(10.0f, 30, step, dp);
            dp.doppler = 4.0f;
            dp.dopLimit = 50.0f;
            const float cLim = OrganEngine::dopplerCents(-30.0f, 30, step, dp);
            dp.dopLimit = 1200.0f;
            dp.doppler = 1.0f;
            dp.dopUp = 0.0f;
            dp.dopDown = 2.0f;
            const float cUp = OrganEngine::dopplerCents(-10.0f, 30, step, dp), cDown = OrganEngine::dopplerCents(10.0f, 30, step, dp);
            dp.dopUp = dp.dopDown = 1.0f;
            dp.dopSnap = 1.0f;
            dp.dopGrid = 0; // semitones
            step = 0.0f;
            const float s1 = OrganEngine::dopplerCents(20.0f, 30, step, dp);  // ~ -97 ct: onto -100
            const float s2 = OrganEngine::dopplerCents(11.0f, 30, step, dp);  // ~ -55 ct: stays on -100 (just past the middle)
            const float s3 = OrganEngine::dopplerCents(8.0f, 30, step, dp);   // ~ -40 ct: back to 0
            dp.dopGrid = 7; // the tuning's notes: the key below sounds 10 ct high
            dp.tuning.cents.fill(0.0f);
            dp.tuning.cents[29] = 10.0f;
            step = 0.0f;
            const float s4 = OrganEngine::dopplerCents(20.0f, 30, step, dp);
            dp.dopSnap = 0.5f;
            const float s5 = OrganEngine::dopplerCents(20.0f, 30, step, dp);
            std::cout << "Doppler: 10 m/s away " << c0 << " ct (physics " << phys << "); x4 at 30 m/s towards, at most 50 ct: "
                      << cLim << "; up off / down x2: " << cUp << ", " << cDown << "; snapped to semitones: " << s1 << ", "
                      << s2 << ", " << s3 << "; to the tuning's notes: " << s4 << ", half snapped " << s5 << std::endl;
            check(std::abs(c0 - phys) < 0.01f && cLim > 40.0f && cLim <= 50.0f && cUp == 0.0f &&
                      std::abs(cDown - 2.0f * phys) < 0.05f && s1 == -100.0f && s2 == -100.0f && s3 == 0.0f &&
                      std::abs(s4 + 90.0f) < 0.01f && std::abs(s5 - 0.5f * (OrganEngine::dopplerCents(20.0f, 30, step, EngineParams{}) - 90.0f)) < 0.05f,
                  "the Doppler as an instrument: limit, up and down apart, snapped to a grid and to the tuning's notes");
        }

        {
            // the full turn of the AmbiX out (looking around and up in the 3D view): a source encoded and then
            // turned is the source encoded where the turn puts it, at every order up to 7
            double worst = 0.0;
            juce::Random rr(7);
            for (int trial = 0; trial < 56; ++trial)
            {
                const int order = 1 + trial % 7;
                const float yaw = rr.nextFloat() * 360.0f - 180.0f, pitch = rr.nextFloat() * 170.0f - 85.0f;
                const float az = rr.nextFloat() * 360.0f - 180.0f, elv = rr.nextFloat() * 170.0f - 85.0f;
                float m[AmbiRotator::kSize], in[64], out[64], want[64];
                AmbiRotator::matrices(yaw, pitch, order, m);
                encodeAmbiX(az, elv, order, in);
                AmbiRotator::apply(m, order, in, out);
                // where it goes: Ry(pitch) Rz(-yaw) of its direction (x front, y left, z up)
                const double a = juce::degreesToRadians((double)az), e = juce::degreesToRadians((double)elv);
                double x = std::cos(e) * std::cos(a), y = std::cos(e) * std::sin(a), z = std::sin(e);
                const double ya = -juce::degreesToRadians((double)yaw), pa = juce::degreesToRadians((double)pitch);
                const double x1 = x * std::cos(ya) - y * std::sin(ya), y1 = x * std::sin(ya) + y * std::cos(ya);
                x = x1 * std::cos(pa) + z * std::sin(pa);
                z = -x1 * std::sin(pa) + z * std::cos(pa);
                y = y1;
                encodeAmbiX((float)juce::radiansToDegrees(std::atan2(y, x)),
                            (float)juce::radiansToDegrees(std::asin(juce::jlimit(-1.0, 1.0, z))), order, want);
                for (int c = 0; c < (order + 1) * (order + 1); ++c)
                    worst = std::max(worst, (double)std::abs(out[c] - want[c]));
            }
            // and a turn about the vertical alone is what the yaw rotator does
            double vsYaw = 0.0;
            {
                std::vector<std::vector<float>> s1(36, std::vector<float>(256)), s2 = s1;
                for (int c = 0; c < 36; ++c)
                    for (int i = 0; i < 256; ++i)
                        s1[(size_t)c][(size_t)i] = s2[(size_t)c][(size_t)i] = rr.nextFloat() - 0.5f;
                std::vector<float *> q1, q2;
                for (int c = 0; c < 36; ++c)
                {
                    q1.push_back(s1[(size_t)c].data());
                    q2.push_back(s2[(size_t)c].data());
                }
                AmbiYawRotator yr;
                AmbiRotator fr;
                yr.process(q1.data(), 0, 5, 40.0f); // (already there: no glide)
                fr.process(q2.data(), 0, 5, 40.0f, 0.0f);
                yr.process(q1.data(), 256, 5, 40.0f);
                fr.process(q2.data(), 256, 5, 40.0f, 0.0f);
                for (int c = 0; c < 36; ++c)
                    for (int i = 0; i < 256; ++i)
                        vsYaw = std::max(vsYaw, (double)std::abs(s1[(size_t)c][(size_t)i] - s2[(size_t)c][(size_t)i]));
            }
            std::cout << "AmbiX turn (yaw and pitch, orders 1-7): worst error " << worst
                      << ", against the yaw rotator " << vsYaw << std::endl;
            check(worst < 1.0e-4 && vsYaw < 1.0e-4, "the AmbiX turn with looking up and down is exact at every order");
        }

        // level: diffuse noise (random directions) about as loud per ear as an equal-power stereo
        // pan
        double eOut = 0, eIn = 0;
        BinauralDecoder d3(*f);
        std::vector<std::vector<float>> x((size_t)K, std::vector<float>((size_t)n, 0.0f));
        for (int s = 0; s < 64; ++s)
        {
            float gg[kMaxAmbiChannels]{};
            encodeAmbiX(360.0f * rnd.nextFloat() - 180.0f,
                        juce::radiansToDegrees(std::asin(2.0f * rnd.nextFloat() - 1.0f)), 3, gg);
            for (int i = 0; i < n; ++i)
            {
                const float v = (rnd.nextFloat() * 2.0f - 1.0f) * 0.125f;
                eIn += v * v;
                for (int c = 0; c < K; ++c)
                    x[(size_t)c][(size_t)i] += v * gg[c];
            }
        }
        std::vector<float *> p;
        for (auto &v : x)
            p.push_back(v.data());
        d3.process(p.data(), n, L.data(), R.data(), 0.0f);
        for (int i = 1024; i < n; ++i)
            eOut +=
                0.5 * ((double)L[(size_t)i] * L[(size_t)i] + (double)R[(size_t)i] * R[(size_t)i]);
        const double lvl = 10.0 * std::log10(eOut / (eIn * (n - 1024) / n));
        std::cout << "binaural level of a diffuse field per ear: " << lvl
                  << " dB (stereo pan: -3 dB)" << std::endl;
        check(std::abs(lvl + 3.0) < 2.5, "binaural level like stereo");
    }

    // other host rates: same sound
    {
        auto a = BinauralFilters::design(*fab, 3, 48000.0, false),
             b = BinauralFilters::design(*fab, 3, 44100.0, false),
             c = BinauralFilters::design(*fab, 3, 96000.0, false);
        check(a && b && c, "design at 44.1 / 96 kHz");
        if (a && b && c)
        {
            const auto ya = render(*a, 30, 0, 0), yb = render(*b, 30, 0, 0),
                       yc = render(*c, 30, 0, 0);
            double worst = 0;
            for (double fr : {300.0, 1000.0, 3000.0, 8000.0})
            {
                const double la = bandDb(ya, 48000, fr, fr * 1.5),
                             lb = bandDb(yb, 44100, fr, fr * 1.5),
                             lc = bandDb(yc, 96000, fr, fr * 1.5);
                worst = juce::jmax(worst, std::abs(lb - la), std::abs(lc - la));
            }
            std::cout << "binaural 44.1 / 96 kHz vs 48 kHz: worst band difference " << worst
                      << " dB" << std::endl;
            check(worst < 1.0, "resampled filters sound the same");
        }
    }

    // CPU: 5th order, 36 channels
    {
        auto f = BinauralFilters::design(*fab, 5, 48000.0, true);
        BinauralDecoder dec(*f);
        const int n = 512;
        std::vector<std::vector<float>> x(36, std::vector<float>((size_t)n, 0.1f));
        std::vector<float *> p;
        for (auto &v : x)
            p.push_back(v.data());
        std::vector<float> l((size_t)n), r((size_t)n);
        auto t0 = std::chrono::high_resolution_clock::now();
        const int blocks = 48000 * 10 / n;
        for (int i = 0; i < blocks; ++i)
            dec.process(p.data(), n, l.data(), r.data(), 20.0f * (float)(i % 7));
        const double rt =
            10.0 /
            std::chrono::duration<double>(std::chrono::high_resolution_clock::now() - t0).count();
        std::cout << "binaural decoder 5th order: " << rt << " x real time" << std::endl;
        check(rt > 8.0, "binaural decoder is cheap");
    }
}

// transaural: binaural over two loudspeakers - the crosstalk to the far ear cancelled
/** "Gelernter Raum": the designed two-speaker "HRTF" and its decoder */
static void testLearnedSpace(const juce::File &outDir)
{
    std::cout << "learned space (Gelernter Raum)" << std::endl;
    CueParams cp;
    // ---- the design itself
    {
        // the notch rises steadily with the elevation (straight ahead, 3 .. 16 kHz)
        float last = 0.0f;
        bool rising = true;
        juce::String notches;
        for (int el = -45; el <= 60; el += 15)
        {
            double best = 1e9, at = 0.0;
            for (double f = 3000.0; f <= 16000.0; f *= std::pow(2.0, 1.0 / 96.0))
            {
                const double v = CueDesign::dbAt(f, 0.0f, (float)el, 0, cp, nullptr);
                if (v < best)
                {
                    best = v;
                    at = f;
                }
            }
            rising = rising && (float)at > last;
            last = (float)at;
            notches << juce::String(at / 1000.0, 1) << " ";
        }
        std::cout << "  notch (kHz) at -45..60 deg: " << notches << std::endl;
        check(rising, "learned space: the notch frequency rises steadily with the elevation");
        // the level difference stays within +-lrDb; no difference straight ahead
        float maxLr = 0.0f, aheadLr = 0.0f;
        for (int az = -180; az < 180; az += 15)
            for (int el = -60; el <= 60; el += 30)
                for (int i = 0; i < CueDesign::kGrid; i += 7)
                {
                    const double f = CueDesign::gridHz(i);
                    const float d = (float)(CueDesign::dbAt(f, (float)az, (float)el, 0, cp, nullptr) -
                                            CueDesign::dbAt(f, (float)az, (float)el, 1, cp, nullptr));
                    maxLr = juce::jmax(maxLr, std::abs(d));
                    if (az == 0 && el == 0)
                        aheadLr = juce::jmax(aheadLr, std::abs(d));
                }
        std::cout << "  level difference: at most " << maxLr << " dB (lrDb " << cp.lrDb << ")" << std::endl;
        check(maxLr <= cp.lrDb + 1.0e-3f && maxLr > 0.9f * cp.lrDb && aheadLr < 1.0e-4f,
              "learned space: left / right only by level, within +-lrDb");
        // front / back: in front more at 3.8 kHz than at 1 kHz, behind the other way round
        auto ratio = [&](float az)
        {
            return CueDesign::dbAt(3800.0, az, 0.0f, 0, cp, nullptr) - CueDesign::dbAt(1000.0, az, 0.0f, 0, cp, nullptr);
        };
        std::cout << "  3.8 kHz - 1 kHz: front " << ratio(0.0f) << " dB, back " << ratio(180.0f) << " dB" << std::endl;
        check(ratio(0.0f) > 3.0 && ratio(180.0f) < -3.0, "learned space: the front / back band ratio has the right sign");
        // strength 0: a plain stereo decode (no spectral cues)
        CueParams flat = cp;
        flat.strength = 0.0f;
        bool plain = true;
        for (int i = 0; i < CueDesign::kGrid; ++i)
            plain = plain && std::abs(CueDesign::dbAt(CueDesign::gridHz(i), 30.0f, 40.0f, 0, flat, nullptr) -
                                      CueDesign::dbAt(100.0, 30.0f, 40.0f, 0, flat, nullptr)) < 1e-9;
        check(plain, "learned space: strength 0 = level only, flat");
        // ids
        check(CueDesign::designId(cp, nullptr) == "blauert-v" + juce::String(CueDesign::kVersion),
              "learned space: the design id carries the version");
        // a file design: round trip
        juce::String err;
        auto fd = CueFileDesign::parse(R"({"name":"Probe","version":3,"bands":[{"hz":3000,"octaves":1,"db":8,"toward":{"az":0,"el":0},"shape":"cap","focus":2}],"notch":{"hzLow":6000,"hzHigh":11000,"db":12}})", err);
        auto fd2 = fd != nullptr ? CueFileDesign::parse(fd->toJson(), err) : nullptr;
        CueParams fp = cp;
        fp.design = CueParams::Datei;
        check(fd2 != nullptr && CueDesign::designId(fp, fd2.get()) == "datei:Probe-v3" &&
                  std::abs(CueDesign::dbAt(3000.0, 0.0f, 0.0f, 0, fp, fd.get()) -
                           CueDesign::dbAt(3000.0, 0.0f, 0.0f, 0, fp, fd2.get())) < 1e-6,
              "learned space: a design file reads back the same (" + err + ")");
    }
    // ---- the HRIR set: deterministic, no time difference
    const auto t0 = std::chrono::steady_clock::now();
    auto set = CueDesign::buildHrirSet(cp, nullptr);
    const double buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    auto set2 = CueDesign::buildHrirSet(cp, nullptr);
    check(set != nullptr && set2 != nullptr && set->ir == set2->ir && set->az == set2->az,
          "learned space: the same parameters give bit-identical filters (" + juce::String(buildMs, 0) + " ms for " +
              juce::String(set->numDirections()) + " directions)");
    auto lagOf = [](const float *a, const float *b, int len)
    {
        int best = 0;
        double bv = -1e30;
        for (int lag = -24; lag <= 24; ++lag)
        {
            double acc = 0.0;
            for (int i = 0; i < len; ++i)
                if (i + lag >= 0 && i + lag < len)
                    acc += (double)a[i] * b[i + lag];
            if (acc > bv)
            {
                bv = acc;
                best = lag;
            }
        }
        return best;
    };
    {
        int worst = 0;
        for (int d = 0; d < set->numDirections(); d += 3)
            worst = juce::jmax(worst, std::abs(lagOf(set->get(d, 0), set->get(d, 1), set->length)));
        check(worst == 0, "learned space: the two speakers' filters have no time difference (lag " + juce::String(worst) + ")");
    }
    // ---- the decoder (MagLS, no diffuse-field EQ) at order 3: how well does it carry the design?
    for (int order : {3, 1, 5})
    {
        auto f = BinauralFilters::design(*set, order, 48000.0, false);
        if (f == nullptr)
        {
            check(false, "learned space: decoder design");
            return;
        }
        const int K = f->numChannels, L = f->length;
        constexpr int kFft = 4096;
        juce::dsp::FFT fft(12);
        struct Dir
        {
            float az, el;
        };
        const Dir dirs[]{{0, 0}, {90, 0}, {180, 0}, {-90, 0}, {45, 30}, {-135, 20}, {0, 60}, {30, -40}, {120, 45}, {-60, -20}};
        // the response of a plane wave from a direction at each speaker
        std::vector<double> errs;
        double meanDiff = 0.0;
        int nDiff = 0, worstLag = 0;
        std::vector<std::array<std::vector<double>, 2>> resp;
        for (const auto &dd : dirs)
        {
            float y[kMaxAmbiChannels];
            encodeAmbiX(dd.az, dd.el, order, y);
            std::array<std::vector<float>, 2> ir;
            std::array<std::vector<double>, 2> db;
            for (int e = 0; e < 2; ++e)
            {
                ir[(size_t)e].assign((size_t)L, 0.0f);
                for (int k = 0; k < K; ++k)
                    for (int n = 0; n < L; ++n)
                        ir[(size_t)e][(size_t)n] += y[k] * f->get(e, k)[n];
                std::vector<float> b((size_t)(2 * kFft), 0.0f);
                std::copy(ir[(size_t)e].begin(), ir[(size_t)e].end(), b.begin());
                fft.performFrequencyOnlyForwardTransform(b.data(), true);
                // 1/3 octave smoothed (power), on the design grid
                db[(size_t)e].resize(CueDesign::kGrid);
                for (int i = 0; i < CueDesign::kGrid; ++i)
                {
                    const double fc = CueDesign::gridHz(i);
                    const int lo = juce::jmax(1, (int)(fc / std::pow(2.0, 1.0 / 6.0) * kFft / 48000.0)),
                              hi = juce::jmin(kFft / 2, juce::jmax(lo, (int)(fc * std::pow(2.0, 1.0 / 6.0) * kFft / 48000.0)));
                    double pw = 0.0;
                    for (int k = lo; k <= hi; ++k)
                        pw += (double)b[(size_t)k] * b[(size_t)k];
                    db[(size_t)e][(size_t)i] = 10.0 * std::log10(pw / (hi - lo + 1) + 1e-20);
                }
            }
            worstLag = juce::jmax(worstLag, std::abs(lagOf(ir[0].data(), ir[1].data(), L)));
            resp.push_back(db);
        }
        // the design, smoothed the same way (power over the band)
        auto designDb = [&](const Dir &dd, int e, int i)
        {
            const double fc = CueDesign::gridHz(i);
            double pw = 0.0;
            int cnt = 0;
            for (double ff = fc / std::pow(2.0, 1.0 / 6.0); ff <= fc * std::pow(2.0, 1.0 / 6.0); ff *= std::pow(2.0, 1.0 / 48.0))
            {
                pw += std::pow(10.0, CueDesign::dbAt(ff, dd.az, dd.el, e, cp, nullptr) / 10.0);
                ++cnt;
            }
            return 10.0 * std::log10(pw / cnt);
        };
        auto inBand = [](int i) { return CueDesign::gridHz(i) >= 250.0 && CueDesign::gridHz(i) <= 12000.0; };
        for (size_t di = 0; di < std::size(dirs); ++di)
            for (int e = 0; e < 2; ++e)
                for (int i = 0; i < CueDesign::kGrid; ++i)
                    if (inBand(i))
                    {
                        meanDiff += resp[di][(size_t)e][(size_t)i] - designDb(dirs[di], e, i);
                        ++nDiff;
                    }
        meanDiff /= juce::jmax(1, nDiff);
        double worst = 0.0, rms = 0.0;
        int cnt = 0;
        juce::String worstAt;
        for (size_t di = 0; di < std::size(dirs); ++di)
            for (int e = 0; e < 2; ++e)
                for (int i = 0; i < CueDesign::kGrid; ++i)
                    if (inBand(i))
                    {
                        const double d = resp[di][(size_t)e][(size_t)i] - designDb(dirs[di], e, i) - meanDiff;
                        rms += d * d;
                        ++cnt;
                        if (std::abs(d) > worst)
                        {
                            worst = std::abs(d);
                            worstAt = juce::String(dirs[di].az) + "/" + juce::String(dirs[di].el) + " " +
                                      (e == 0 ? "L" : "R") + " " + juce::String(CueDesign::gridHz(i) / 1000.0, 2) + " kHz";
                        }
                    }
        rms = std::sqrt(rms / juce::jmax(1, cnt));
        // the left / right level difference as decoded (250 Hz .. 12 kHz mean) against the design
        double lrErr = 0.0;
        for (size_t di = 0; di < std::size(dirs); ++di)
        {
            double dec = 0.0, des = 0.0;
            int c2 = 0;
            for (int i = 0; i < CueDesign::kGrid; ++i)
                if (inBand(i))
                {
                    dec += resp[di][0][(size_t)i] - resp[di][1][(size_t)i];
                    des += designDb(dirs[di], 0, i) - designDb(dirs[di], 1, i);
                    ++c2;
                }
            lrErr = juce::jmax(lrErr, std::abs(dec - des) / c2);
        }
        // a diffuse field through the decoder: the coherence of the two speakers (SN3D: channel
        // power 1 / (2l + 1))
        double cohSum = 0.0;
        int cohN = 0;
        {
            std::vector<std::vector<std::complex<float>>> sp((size_t)(2 * K));
            for (int e = 0; e < 2; ++e)
                for (int k = 0; k < K; ++k)
                {
                    std::vector<float> b((size_t)(2 * kFft), 0.0f);
                    std::copy(f->get(e, k), f->get(e, k) + L, b.begin());
                    fft.performRealOnlyForwardTransform(b.data(), true);
                    auto &v = sp[(size_t)(e * K + k)];
                    v.resize(kFft / 2 + 1);
                    for (int bb = 0; bb <= kFft / 2; ++bb)
                        v[(size_t)bb] = {b[(size_t)(2 * bb)], b[(size_t)(2 * bb + 1)]};
                }
            for (int bb = (int)(200.0 * kFft / 48000.0); bb <= (int)(4000.0 * kFft / 48000.0); ++bb)
            {
                std::complex<double> x = 0.0;
                double pl = 0.0, pr = 0.0;
                for (int k = 0; k < K; ++k)
                {
                    const int l = (int)std::floor(std::sqrt((double)k) + 1e-9);
                    const double w = 1.0 / (2 * l + 1);
                    const std::complex<double> a = sp[(size_t)k][(size_t)bb], b = sp[(size_t)(K + k)][(size_t)bb];
                    x += w * std::conj(a) * b;
                    pl += w * std::norm(a);
                    pr += w * std::norm(b);
                }
                cohSum += std::abs(x) / std::sqrt(pl * pr + 1e-30);
                ++cohN;
            }
        }
        std::cout << "  order " << order << ": against the design (1/3 octave, 250 Hz .. 12 kHz) rms " << rms
                  << " dB, worst " << worst << " dB (" << worstAt << "), left/right level off by at most " << lrErr
                  << " dB, lag " << worstLag << ", diffuse-field coherence 200 Hz .. 4 kHz " << cohSum / juce::jmax(1, cohN)
                  << std::endl;
        if (order == 3)
        {
            check(worstLag == 0, "learned space: decoded, the two speakers have no time difference");
            check(rms < 2.0 && lrErr < 2.0, "learned space: order 3 carries the design (rms within 2 dB, level difference within 2 dB)");
        }
        if (order == 3 && outDir != juce::File())
        {
            // the design and the decoded responses for the sweet-spot script (scripts/sweetspot_map.py)
            juce::String csv = "az,el,speaker,hz,design_db\n";
            for (int az = -180; az < 180; az += 15)
                for (int el = -60; el <= 90; el += 15)
                    for (int e = 0; e < 2; ++e)
                        for (int i = 0; i < CueDesign::kGrid; i += 2)
                            csv << az << "," << el << "," << e << "," << juce::String(CueDesign::gridHz(i), 1) << ","
                                << juce::String(CueDesign::dbAt(CueDesign::gridHz(i), (float)az, (float)el, e, cp, nullptr), 3) << "\n";
            outDir.getChildFile("learned_space_design.csv").replaceWithText(csv);
        }
    }
}

static void testTransaural()
{
    juce::String err;
    auto fab = HrirSet::fabian(err);
    if (fab == nullptr)
    {
        check(false, "transaural: FABIAN " + err);
        return;
    }
    const double fs = 48000.0;
    // the acoustic way: speaker feeds -> ears (FABIAN at +-angle), by direct convolution
    auto conv = [](const std::vector<float> &x, const float *h, int hl)
    {
        std::vector<float> y(x.size() + (size_t)hl, 0.0f);
        for (size_t i = 0; i < x.size(); ++i)
            if (x[i] != 0.0f)
                for (int k = 0; k < hl; ++k)
                    y[i + (size_t)k] += x[i] * h[k];
        return y;
    };
    auto nearest = [&](float az)
    {
        int best = 0;
        float bd = 1e9f;
        for (int d = 0; d < fab->numDirections(); ++d)
        {
            const float da = std::abs(std::remainder(fab->az[(size_t)d] - az, 360.0f)),
                        de = std::abs(fab->el[(size_t)d]);
            if (da + de < bd)
            {
                bd = da + de;
                best = d;
            }
        }
        return best;
    };
    auto band = [&](std::vector<float> x, double lo, double hi)
    {
        juce::IIRFilter a, b;
        a.setCoefficients(juce::IIRCoefficients::makeHighPass(fs, lo));
        b.setCoefficients(juce::IIRCoefficients::makeLowPass(fs, hi));
        double e = 0;
        for (auto v : x)
        {
            const double y = b.processSingleSampleRaw(a.processSingleSampleRaw(v));
            e += y * y;
        }
        return e;
    };
    for (float angle : {90.0f, 60.0f, 30.0f})
    {
        auto run = [&](float amount, double &farOverNearDb, double &nearDbRel)
        {
            auto f = TransauralFilters::design(*fab, angle, amount, 10.0f, false, fs);
            // a click meant only for the left ear (binaural L = impulse, R = 0)
            std::vector<float> L((size_t)4096, 0.0f), R((size_t)4096, 0.0f);
            L[0] = 1.0f;
            std::vector<float> mid((size_t)4096), side((size_t)4096);
            for (size_t i = 0; i < L.size(); ++i)
            {
                mid[i] = 0.5f * (L[i] + R[i]);
                side[i] = 0.5f * (L[i] - R[i]);
            }
            const auto m = conv(mid, f->cs.data(), f->length),
                       sd = conv(side, f->cd.data(), f->length);
            std::vector<float> spL(m.size()), spR(m.size());
            for (size_t i = 0; i < m.size(); ++i)
            {
                spL[i] = m[i] + sd[i];
                spR[i] = m[i] - sd[i];
            }
            const int dl = nearest(angle), dr = nearest(-angle);
            const int hl = fab->length;
            auto add = [](std::vector<float> a, const std::vector<float> &b)
            {
                for (size_t i = 0; i < a.size() && i < b.size(); ++i)
                    a[i] += b[i];
                return a;
            };
            const auto earL = add(conv(spL, fab->get(dl, 0), hl), conv(spR, fab->get(dr, 0), hl));
            const auto earR = add(conv(spL, fab->get(dl, 1), hl), conv(spR, fab->get(dr, 1), hl));
            const double nearE = band(earL, 250.0, 6000.0), farE = band(earR, 250.0, 6000.0);
            farOverNearDb = 10.0 * std::log10(farE / juce::jmax(1e-30, nearE));
            nearDbRel = 10.0 * std::log10(nearE);
            return f;
        };
        double plainX, plainN, ctcX, ctcN;
        auto f0 = run(0.0f, plainX, plainN);
        auto f1 = run(1.0f, ctcX, ctcN);
        std::cout << "transaural +-" << angle << " deg: far ear / near ear " << plainX
                  << " dB plain, " << ctcX << " dB cancelled (design says " << f1->crossDb
                  << " dB); ITD " << f1->itdMs << " ms; near ear level change " << (ctcN - plainN)
                  << " dB" << std::endl;
        check(std::isfinite(ctcX) && ctcX < plainX - (angle >= 60.0f ? 10.0 : 6.0),
              juce::String("transaural: crosstalk cancelled at +-") + juce::String(angle, 0) +
                  " deg");
        // amount 0 = a pure delay (the plain binaural signal over the speakers)
        if (angle == 90.0f)
        {
            double off = 0;
            for (int i = 0; i < f0->length; ++i)
                if (i != f0->delay)
                    off = juce::jmax(off, (double)std::abs(f0->cs[(size_t)i]) +
                                              std::abs(f0->cd[(size_t)i]));
            std::cout << "transaural amount 0: tap at " << f0->delay << " = "
                      << f0->cs[(size_t)f0->delay] << " / " << f0->cd[(size_t)f0->delay]
                      << ", elsewhere at most " << off << std::endl;
            check(std::abs(f0->cs[(size_t)f0->delay] - 1.0f) < 1e-3f &&
                      std::abs(f0->cd[(size_t)f0->delay] - 1.0f) < 1e-3f && off < 1e-3,
                  "transaural: amount 0 = the binaural signal, only delayed");
            // the boost limit holds (side filter, the low end)
            for (float lim : {6.0f, 15.0f})
            {
                auto fl = TransauralFilters::design(*fab, 90.0f, 1.0f, lim, false, fs);
                juce::dsp::FFT fft(13);
                std::vector<float> b((size_t)16384, 0.0f);
                std::copy(fl->cd.begin(), fl->cd.end(), b.begin());
                fft.performFrequencyOnlyForwardTransform(b.data());
                float mx = 0;
                for (int k = 0; k <= 4096; ++k)
                    mx = juce::jmax(mx, b[(size_t)k]);
                std::cout << "transaural limit " << lim << " dB: side filter peaks at "
                          << juce::Decibels::gainToDecibels(mx) << " dB" << std::endl;
                check(juce::Decibels::gainToDecibels(mx) < lim + 1.5f,
                      juce::String("transaural: boost limited to ") + juce::String(lim, 0) + " dB");
            }
            // real time: the convolutions run (filters loaded in the background), output finite and
            // the click comes through
            auto ff = TransauralFilters::design(*fab, 90.0f, 1.0f, 10.0f, true, fs);
            TransauralCtc ctc;
            ctc.prepare(fs, 512);
            ctc.load(*ff);
            std::vector<float> l(512), r(512);
            double e = 0;
            bool fin = true;
            for (int b = 0; b < 400; ++b)
            {
                std::fill(l.begin(), l.end(), 0.0f);
                std::fill(r.begin(), r.end(), 0.0f);
                if (b % 50 == 0)
                    l[0] = 1.0f;
                ctc.process(l.data(), r.data(), 512);
                for (int i = 0; i < 512; ++i)
                {
                    e += l[(size_t)i] * l[(size_t)i];
                    fin = fin && std::isfinite(l[(size_t)i]) && std::isfinite(r[(size_t)i]);
                }
                if (b % 50 == 0)
                    juce::Thread::sleep(20);
            }
            std::cout << "transaural real time: " << ff->description << ", energy out " << e
                      << std::endl;
            check(fin && e > 1e-3, "transaural: real-time convolution runs");
        }
    }
}

static void testConvolver()
{
    std::cout << "convolver" << std::endl;
    const double sr = 48000.0;
    const int L = (int)(0.7 * sr);
    XorShift r(99);
    // synthetic first-order IR: direct sound from 60 deg left at sample 100, then a decaying noise
    // tail
    juce::AudioBuffer<float> ir(4, L);
    ir.clear();
    const float az = juce::degreesToRadians(60.0f);
    ir.setSample(0, 100, 1.0f);
    ir.setSample(1, 100, std::sin(az));
    ir.setSample(3, 100, std::cos(az));
    for (int c = 0; c < 4; ++c)
        for (int i = 300; i < L; ++i)
            ir.setSample(c, i,
                         r.bi() * 0.25f * std::exp(-6.0f * (float)i / (float)L) *
                             (c == 0 ? 1.0f : 0.5f));
    auto f =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("rysum_test_ir.wav");
    writeWav(f, ir, sr);

    auto run = [&](Convolver &cv, std::function<void(int, std::vector<std::vector<float>> &)> fill,
                   int nIn, int numOut, int N)
    {
        juce::AudioBuffer<float> out(numOut, N);
        out.clear();
        cv.reset();
        int pos = 0, bs = 37;
        while (pos < N)
        {
            const int n = juce::jmin(bs, N - pos);
            std::vector<std::vector<float>> ins((size_t)nIn, std::vector<float>((size_t)n, 0.0f));
            for (int i = 0; i < n; ++i)
            {
                std::vector<std::vector<float>> one((size_t)nIn, std::vector<float>(1));
                fill(pos + i, one);
                for (int k = 0; k < nIn; ++k)
                    ins[(size_t)k][(size_t)i] = one[(size_t)k][0];
            }
            std::vector<const float *> ip;
            for (auto &v : ins)
                ip.push_back(v.data());
            std::vector<float *> o;
            for (int c = 0; c < numOut; ++c)
                o.push_back(out.getWritePointer(c, pos));
            cv.process(ip.data(), n, o.data(), numOut, 1.0f);
            pos += n;
            bs = bs == 37 ? 501 : (bs == 501 ? 1024 : 37);
        }
        return out;
    };

    juce::String err;
    Convolver::Settings st;
    st.outOrder = 1;
    st.direct = 1.0f;
    st.envelop = 0.0f;
    st.hostRate = sr;
    auto cv = Convolver::create(f, st, err);
    check(cv != nullptr, "IR loaded " + err);
    if (!cv)
        return;
    std::cout << "  " << cv->getInfo().description << ", direct sound at "
              << cv->getInfo().baseAzDeg << " deg" << std::endl;
    check(std::abs(cv->getInfo().baseAzDeg - 60.0f) < 1.0f,
          "direction of the IR's direct sound found");

    // 1) exactness: all 'pipes' at the measured direction (= not following) must give plain
    // convolution
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd(fm.createReaderFor(f));
    juce::AudioBuffer<float> ref(4, L);
    rd->read(&ref, 0, L, 0, true, true);
    double e = 0;
    for (int i = 0; i < L; ++i)
        e += (double)ref.getSample(0, i) * ref.getSample(0, i);
    ref.applyGain((float)(1.0 / std::sqrt(e)));
    const int fade = juce::jmin(L / 4, (int)(0.05 * sr));
    for (int c = 0; c < 4; ++c)
        ref.applyGainRamp(c, L - fade, fade, 1.0f, 0.0f);
    const int N = 9000;
    std::vector<float> x((size_t)N);
    for (int i = 0; i < 6000; ++i)
        x[(size_t)i] = r.bi();
    const float a0 = juce::degreesToRadians(cv->getInfo().baseAzDeg);
    auto out = run(
        *cv,
        [&](int t, std::vector<std::vector<float>> &v)
        {
            v[0][0] = x[(size_t)t];
            v[1][0] = std::cos(a0) * x[(size_t)t];
            v[2][0] = std::sin(a0) * x[(size_t)t];
        },
        3, 4, N);
    double maxErr = 0, maxRef = 0;
    for (int c = 0; c < 4; ++c)
        for (int t = Convolver::kBlock; t < N; t += 7)
        {
            double y = 0;
            const int tt = t - Convolver::kBlock;
            for (int k = juce::jmax(0, tt - 6000 + 1); k <= juce::jmin(tt, L - 1); ++k)
                y += (double)ref.getSample(c, k) * x[(size_t)(tt - k)];
            maxErr = std::max(maxErr, std::abs(y - out.getSample(c, t)));
            maxRef = std::max(maxRef, std::abs(y));
        }
    check(maxErr < 2.0e-3 * maxRef, "not following = the measured room exactly (rel err " +
                                        juce::String(maxErr / maxRef, 7) + ")");
    {
        // the same over the whole response: the tail's large partitions (2048 from 3584 samples,
        // 8192 from 15872), whose work is spread over time, must line up exactly with the early
        // part
        const int N2 = L + 12000, X2 = 26000;
        std::vector<float> x2((size_t)N2, 0.0f);
        for (int i = 0; i < X2; ++i)
            x2[(size_t)i] = r.bi();
        auto out2 = run(
            *cv,
            [&](int t, std::vector<std::vector<float>> &v)
            {
                v[0][0] = x2[(size_t)t];
                v[1][0] = std::cos(a0) * x2[(size_t)t];
                v[2][0] = std::sin(a0) * x2[(size_t)t];
            },
            3, 4, N2);
        double err2 = 0, ref2 = 0;
        for (int c = 0; c < 4; ++c)
            for (int t = Convolver::kBlock; t < N2; t += 13)
            {
                double y = 0;
                const int tt = t - Convolver::kBlock;
                for (int k = juce::jmax(0, tt - X2 + 1); k <= juce::jmin(tt, L - 1); ++k)
                    y += (double)ref.getSample(c, k) * x2[(size_t)(tt - k)];
                err2 = std::max(err2, std::abs(y - out2.getSample(c, t)));
                ref2 = std::max(ref2, std::abs(y));
            }
        check(err2 < 2.0e-3 * ref2, "whole response exact, all partition sizes (rel err " +
                                        juce::String(err2 / ref2, 7) + ")");
    }

    // 2) following: a pipe at -30 deg gets its direct sound / early reflections from -30 deg
    auto impulseAt = [&](Convolver &c, float deg, int nIn, int numOut)
    {
        const float a = juce::degreesToRadians(deg);
        return run(
            c,
            [&](int t, std::vector<std::vector<float>> &v)
            {
                const float s = t == 0 ? 1.0f : 0.0f;
                v[0][0] = s;
                for (int m = 1; 2 * m < nIn; ++m)
                {
                    v[(size_t)(2 * m - 1)][0] = std::cos((float)m * a) * s;
                    v[(size_t)(2 * m)][0] = std::sin((float)m * a) * s;
                }
            },
            nIn, numOut, (int)(0.7 * sr));
    };
    auto o2 = impulseAt(*cv, -30.0f, 3, 4);
    const int td = Convolver::kBlock + 100;
    const float dir = juce::radiansToDegrees(std::atan2(o2.getSample(1, td), o2.getSample(3, td)));
    std::cout << "  pipe at -30 deg -> direct sound of the room from " << dir << " deg"
              << std::endl;
    check(std::abs(dir + 30.0f) < 1.0f, "early reflections turn with the pipe");

    // 3) the IR's own direct sound turned down
    Convolver::Settings st2 = st;
    st2.direct = 0.2f;
    auto cvD = Convolver::create(f, st2, err);
    auto o3 = impulseAt(*cvD, -30.0f, 3, 4);
    check(std::abs(o3.getSample(0, td) / o2.getSample(0, td) - 0.2f) < 0.01f,
          "direct sound of the IR at 20 %");

    // 4) envelopment: mono IR, 3rd order output, fully diffuse tail -> energies 1/(2l+1),
    // decorrelated from W
    juce::AudioBuffer<float> mono(1, L);
    for (int i = 0; i < L; ++i)
        mono.setSample(0, i, r.bi() * std::exp(-6.0f * (float)i / (float)L));
    auto fm1 = juce::File::getSpecialLocation(juce::File::tempDirectory)
                   .getChildFile("rysum_test_ir_mono.wav");
    writeWav(fm1, mono, sr);
    Convolver::Settings st3;
    st3.outOrder = 3;
    st3.envelop = 1.0f;
    st3.hostRate = sr;
    auto cvM = Convolver::create(fm1, st3, err);
    check(cvM != nullptr && cvM->getInfo().numInputs == 7, "mono IR lifted to 3rd order (7 sends)");
    if (cvM)
    {
        auto o4 = impulseAt(*cvM, 0.0f, 7, 16);
        const int a = Convolver::kBlock + (int)(0.15 * sr), n = (int)(0.4 * sr);
        auto en = [&](int c)
        {
            double s = 0;
            for (int i = a; i < a + n; ++i)
                s += (double)o4.getSample(c, i) * o4.getSample(c, i);
            return s;
        };
        const double eW = en(0);
        double corr = 0;
        for (int i = a; i < a + n; ++i)
            corr += (double)o4.getSample(0, i) * o4.getSample(1, i);
        corr /= std::sqrt(eW * en(1));
        juce::String ratios;
        bool ok = true;
        for (int l = 1; l <= 3; ++l)
        {
            const double rr = en(l * l + l) / eW * (2 * l + 1);
            ratios << " l" << l << "=" << juce::String(rr, 2);
            ok = ok && std::abs(rr - 1.0) < 0.35;
        }
        std::cout << "  diffuse tail energy x(2l+1)/W:" << ratios << ", corr(W,Y) "
                  << juce::String(corr, 3) << std::endl;
        check(ok && std::abs(corr) < 0.2, "enveloping tail: isotropic energies, decorrelated");
    }

    // 6) cost: 4 s, 5th order IR, 5th order output, following (11 sends)
    {
        juce::AudioBuffer<float> big(36, (int)(4.0 * sr));
        for (int c = 0; c < 36; ++c)
            for (int i = 0; i < big.getNumSamples(); ++i)
                big.setSample(c, i,
                              r.bi() * std::exp(-4.0f * (float)i / (float)big.getNumSamples()) *
                                  (c == 0 ? 1.0f : 0.4f));
        auto fb = juce::File::getSpecialLocation(juce::File::tempDirectory)
                      .getChildFile("rysum_test_ir_big.wav");
        writeWav(fb, big, sr);
        Convolver::Settings s5;
        s5.outOrder = 5;
        s5.hostRate = sr;
        auto t0 = std::chrono::high_resolution_clock::now();
        auto cvB = Convolver::create(fb, s5, err);
        auto t1 = std::chrono::high_resolution_clock::now();
        if (cvB)
        {
            const int n = 512, blocks = (int)(5.0 * sr / n);
            std::vector<std::vector<float>> ins(11, std::vector<float>((size_t)n));
            for (auto &v : ins)
                for (auto &q : v)
                    q = r.bi() * 0.1f;
            std::vector<const float *> ip;
            for (auto &v : ins)
                ip.push_back(v.data());
            juce::AudioBuffer<float> o(36, n);
            std::vector<float *> op;
            for (int c = 0; c < 36; ++c)
                op.push_back(o.getWritePointer(c));
            auto t2 = std::chrono::high_resolution_clock::now();
            for (int b = 0; b < blocks; ++b)
                cvB->process(ip.data(), n, op.data(), 36, 1.0f);
            auto t3 = std::chrono::high_resolution_clock::now();
            const double rt = 5.0 / std::chrono::duration<double>(t3 - t2).count();
            std::cout << "  5th order, 4 s IR: build "
                      << std::chrono::duration<double>(t1 - t0).count() << " s, " << rt
                      << "x realtime" << std::endl;
            check(rt > 0.8, "5th-order room runs in real time (this slow test machine: ~1x)");
        }
        fb.deleteFile();
    }

    // 5) resampling path
    Convolver::Settings st4 = st;
    st4.hostRate = 44100.0;
    auto cv2 = Convolver::create(f, st4, err);
    check(cv2 != nullptr && std::abs(cv2->getInfo().seconds - 0.7) < 0.02,
          "IR resampled to 44.1 kHz, length " +
              (cv2 ? juce::String(cv2->getInfo().seconds, 3) : juce::String()));
    f.deleteFile();
    fm1.deleteFile();
}

/** the simulated room's tail convolver (three partition sizes, the large ones spread over time)
   against a plain convolution, and a crossfade to a second response */
static void testTailConvolver()
{
    std::cout << "tail convolver" << std::endl;
    const double sr = 48000.0;
    const int L = 60000, C = 3;
    XorShift r(7);
    std::vector<std::vector<float>> h((size_t)C, std::vector<float>((size_t)L, 0.0f));
    for (auto &ch : h)
        for (int i = 0; i < L; ++i)
            ch[(size_t)i] = r.bi() * std::exp(-3.0f * (float)i / (float)L);
    auto ir = TailIR::fromResponses(h, sr, 1);
    TailConvolver tc;
    tc.prepare(sr);
    tc.setIR(ir);
    const int N = L + 30000, X = 50000;
    std::vector<float> x((size_t)N, 0.0f);
    std::vector<std::vector<float>> y((size_t)C, std::vector<float>((size_t)N, 0.0f));
    for (int i = 0; i < X; ++i)
        x[(size_t)i] = r.bi();
    int pos = 0, bs = 37;
    // (the response takes effect at the next block start of each stage: feed silence first)
    {
        std::vector<float> z(40000, 0.0f), o0(40000), o1(40000), o2(40000);
        float *oo[3]{o0.data(), o1.data(), o2.data()};
        tc.process(z.data(), oo, 3, 40000, 1.0f, 1.0f);
    }
    while (pos < N)
    {
        const int n = juce::jmin(bs, N - pos);
        float *o[3]{y[0].data() + pos, y[1].data() + pos, y[2].data() + pos};
        tc.process(x.data() + pos, o, C, n, 1.0f, 1.0f);
        pos += n;
        bs = bs == 37 ? 501 : (bs == 501 ? 1024 : 37);
    }
    double err = 0, ref = 0;
    for (int c = 0; c < C; ++c)
        for (int t = 0; t < N; t += 11)
        {
            double v = 0;
            for (int k = TailIR::kStart[0]; k <= juce::jmin(t, L - 1); ++k)
                if (t - k < X)
                    v += (double)h[(size_t)c][(size_t)k] * x[(size_t)(t - k)];
            err = std::max(err, std::abs(v - y[(size_t)c][(size_t)t]));
            ref = std::max(ref, std::abs(v));
        }
    check(err < 1.0e-3 * ref,
          "tail convolver = plain convolution (rel err " + juce::String(err / ref, 7) + ")");
}

/** a very long room (reverberation longer than the response can hold): it decays to silence
    smoothly, without being cut off at the end */
static void testLongTail()
{
    std::cout << "long late reverb" << std::endl;
    const double sr = 48000.0;
    RoomParams r;
    r.on = true;
    r.width = 40;
    r.length = 80;
    r.height = 25;
    r.absWalls = 0.01f;
    r.absFloor = 0.01f;
    r.highDamp = 0.0f;
    r.scatter = 0.3f;
    auto ir = TailIR::build(r, 0.0f, 0, sr, 1);
    std::cout << "  RT " << ir->rtLow << " / " << ir->rtHigh << " s, response "
              << (double)ir->length / sr << " s" << std::endl;
    check(ir->rtLow > 1.2 * TailIR::kRoomMaxSeconds, "long tail: the room rings longer than the response holds");
    TailConvolver tc;
    tc.prepare(sr);
    tc.setIR(ir);
    // (the response takes effect at the next block start of each stage: silence first)
    const int B = 512;
    std::vector<float> z((size_t)B, 0.0f), o0((size_t)B), o1((size_t)B);
    for (int i = 0; i < 80; ++i)
    {
        float *oo[2]{o0.data(), o1.data()};
        tc.process(z.data(), oo, 2, B, 1.0f, 1.0f);
    }
    const int N = ir->length + 2 * B;
    std::vector<float> y((size_t)N, 0.0f);
    for (int pos = 0; pos < N; pos += B)
    {
        std::vector<float> x((size_t)B, 0.0f);
        if (pos == 0)
            x[0] = 1.0f;
        float *oo[2]{o0.data(), o1.data()};
        std::fill(o0.begin(), o0.end(), 0.0f);
        std::fill(o1.begin(), o1.end(), 0.0f);
        tc.process(x.data(), oo, 2, B, 1.0f, 1.0f);
        for (int i = 0; i < B && pos + i < N; ++i)
            y[(size_t)(pos + i)] = o0[(size_t)i] + o1[(size_t)i];
    }
    // level in 50 ms windows (dB against the loudest)
    const int W = (int)(0.05 * sr);
    std::vector<double> db;
    double top = -1e9;
    for (int a = 0; a + W <= N; a += W)
    {
        double e = 0.0;
        for (int i = 0; i < W; ++i)
            e += (double)y[(size_t)(a + i)] * y[(size_t)(a + i)];
        db.push_back(10.0 * std::log10(e / W + 1e-30));
        top = std::max(top, db.back());
    }
    // the steepest fall from one window to the next while it is still audible (above -70 dB), and
    // the level shortly before the end
    double worst = 0.0;
    for (size_t i = 1; i < db.size(); ++i)
        if (db[i - 1] - top > -70.0)
            worst = std::max(worst, db[i - 1] - db[i]);
    const size_t endW = (size_t)juce::jmax(0, (int)((ir->length - (int)(0.15 * sr)) / W));
    const double nearEnd = endW < db.size() ? db[endW] - top : 0.0;
    std::cout << "  steepest fall per 50 ms (while above -70 dB): " << worst
              << " dB, 0.15 s before the end: " << nearEnd << " dB" << std::endl;
    check(worst < 4.0, "long tail: decays smoothly (no cut)");
    check(nearEnd < -65.0, "long tail: has died away before the response ends");
}

static void testMotion()
{
    std::cout << "motion" << std::endl;
    // continuity: position as a function of phase must not jump (except Jumps mode)
    for (int m : {1, 2, 3, 4})
    {
        float worst = 0;
        Pos b{30.0f, 20.0f};
        Pos prev = applyMotion(b, (Motion)m, -3.0, 40.0f, 5);
        for (int i = 1; i < 20000; ++i)
        {
            const double ph = -3.0 + i * 0.0003;
            Pos q = applyMotion(b, (Motion)m, ph, 40.0f, 5);
            float da = std::abs(wrapAz(q.az - prev.az));
            if (std::abs(q.el) > 85.0f || std::abs(prev.el) > 85.0f)
                da = 0; // azimuth is undefined at the poles
            worst = std::max(worst, da + std::abs(q.el - prev.el));
            prev = q;
        }
        check(worst < 3.0f, motionNames()[m] + " moves continuously (max step " +
                                juce::String(worst, 2) + " deg)");
    }
    // vertical rotation passes over the top
    Pos top = applyMotion({0.0f, 0.0f}, Motion::Vertical, 0.25, 0, 1);
    check(top.el > 89.0f, "vertical rotation: front -> zenith after a quarter turn");
    Pos back = applyMotion({0.0f, 0.0f}, Motion::Vertical, 0.5, 0, 1);
    check(std::abs(std::abs(back.az) - 180.0f) < 1.0f && std::abs(back.el) < 1.0f,
          "vertical rotation: behind after half a turn");
    // jumps: constant within one step, different after
    Pos j1 = applyMotion({0, 0}, Motion::Jumps, 0.10, 90.0f, 3),
        j2 = applyMotion({0, 0}, Motion::Jumps, 0.11, 90.0f, 3);
    int changes = 0;
    Pos pj = j1;
    for (int i = 0; i < 1000; ++i)
    {
        Pos q = applyMotion({0, 0}, Motion::Jumps, i * 0.01, 90.0f, 3);
        if (std::abs(q.az - pj.az) > 1.0e-6f)
            ++changes;
        pj = q;
    }
    check(std::abs(j1.az - j2.az) < 1.0e-6f || changes > 0, "jumps hold still between jumps");
    check(changes >= 8 && changes <= 11,
          "about one jump per cycle (" + juce::String(changes) + " in 10 cycles)");
}

static void writeWav(const juce::File &f, const juce::AudioBuffer<float> &b, double sr)
{
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os(f.createOutputStream());
    auto opts = juce::AudioFormatWriterOptions()
                    .withSampleRate(sr)
                    .withNumChannels(b.getNumChannels())
                    .withBitsPerSample(24);
    if (auto w = wav.createWriterFor(os, opts))
    {
        if (!w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples()))
            check(false, "WAV write failed: " + f.getFullPathName());
    }
    else
        check(false, "WAV writer creation failed: " + f.getFullPathName());
}

struct Scene
{
    juce::String name;
    int outputMode;
    int channels;
    std::function<void(EngineParams &, double t)> params;
    juce::MidiBuffer midiAll; // positions in samples from the start
    double seconds;
};

static juce::AudioBuffer<float> render(OrganEngine &e, Scene &sc, double sr, int block,
                                       double &rtFactor, int &maxVoices)
{
    const int total = (int)(sc.seconds * sr);
    juce::AudioBuffer<float> out(sc.channels, total), tmp(sc.channels, block);
    EngineParams p;
    p.outputMode = sc.outputMode;
    auto t0 = std::chrono::high_resolution_clock::now();
    maxVoices = 0;
    for (int pos = 0; pos < total; pos += block)
    {
        const int n = std::min(block, total - pos);
        tmp.setSize(sc.channels, n, false, false, true);
        juce::MidiBuffer mb;
        for (const auto m : sc.midiAll)
            if (m.samplePosition >= pos && m.samplePosition < pos + n)
                mb.addEvent(m.getMessage(), m.samplePosition - pos);
        sc.params(p, pos / sr);
        e.process(tmp, mb, p);
        maxVoices = std::max(maxVoices, e.activeVoices.load());
        for (int c = 0; c < sc.channels; ++c)
            out.copyFrom(c, pos, tmp, c, 0, n);
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    rtFactor = sc.seconds / std::chrono::duration<double>(t1 - t0).count();
    return out;
}

// ---------------- Lucier mode ----------------
static void testLucier(std::shared_ptr<const SampleLibrary> lib)
{
    RoomParams rp; // the default hall
    auto baseStarted = std::chrono::high_resolution_clock::now();
    auto base = lucierFromRoom(rp, 0.5f, 48000.0);
    auto baseFinished = std::chrono::high_resolution_clock::now();
    auto resonanceContrast = [](const LucierResult &r) // how far the strongest resonance stands out
                                                       // (curve: max 0 dB, median below)
    {
        auto c = r.curve;
        std::sort(c.begin(), c.end());
        return -c[c.size() / 2];
    };
    std::vector<LucierResult> res;
    double buildMs = 0;
    for (float g : {1.0f, 4.0f, 12.0f, 30.0f, 12.5f})
    {
        auto a0 = std::chrono::high_resolution_clock::now();
        res.push_back(buildLucier(*base, g, 0.3f, 1));
        buildMs = std::max(buildMs, std::chrono::duration<double, std::milli>(
                                        std::chrono::high_resolution_clock::now() - a0)
                                        .count());
    }
    std::cout << "lucier: base '" << base->what << "' in "
              << std::chrono::duration<double, std::milli>(baseFinished - baseStarted).count()
              << " ms; builds up to " << buildMs
              << " ms; contrast gen 1/4/12/30: " << resonanceContrast(res[0]) << " / "
              << resonanceContrast(res[1]) << " / " << resonanceContrast(res[2]) << " / "
              << resonanceContrast(res[3]) << " dB; strongest at gen 30:";
    for (auto f : res[3].peaks)
        std::cout << " " << f;
    std::cout << " Hz" << std::endl;
    check(resonanceContrast(res[1]) > resonanceContrast(res[0]) + 3.0f &&
              resonanceContrast(res[2]) > resonanceContrast(res[1]) + 3.0f &&
              resonanceContrast(res[3]) > resonanceContrast(res[2]),
          "lucier: the room's resonances stand out more with every generation");
    check(!res[3].peaks.empty() && res[3].peaks[0] > 30.0f && res[3].peaks[0] < 12000.0f,
          "lucier: resonances found");

    // in the engine: a chord through 12 generations, all wet; then off: the room rings out, the
    // organ is back unchanged
    auto run = [&](bool on, float mix, float &wetDb, float &afterDb, bool &finite, float &peak)
    {
        OrganEngine e;
        e.prepare(48000.0, 512);
        e.setLibrary(lib);
        e.setLucierIR(res[2].ir);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[1] = true;
        p.clickLevel = 0;
        p.releaseClick = 0;
        p.wind = 0;
        p.stopPull = 0;
        p.lucierOn = on;
        p.lucierMix = mix;
        juce::AudioBuffer<float> b(2, 512);
        double eOn = 0, eAfter = 0;
        finite = true;
        peak = 0;
        for (int pos = 0; pos < 48000 * 12; pos += 512)
        {
            juce::MidiBuffer mb;
            if (pos == 0)
                for (int nn : {48, 55, 60, 64})
                    mb.addEvent(juce::MidiMessage::noteOn(1, nn, (juce::uint8)100), 0);
            if (pos >= 48000 * 6)
                p.lucierOn = false;
            e.process(b, mb, p);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 512; ++i)
                {
                    const float v = b.getSample(c, i);
                    finite = finite && std::isfinite(v);
                    peak = std::max(peak, std::abs(v));
                }
            const double r = b.getRMSLevel(0, 0, 512);
            if (pos > 48000 * 3 && pos < 48000 * 6)
                eOn += r * r;
            if (pos > 48000 * 10)
                eAfter += r * r;
            if (std::getenv("RYSUM_DEBUG_LUCIER") != nullptr && pos % 48128 == 0)
                std::cout << "   t " << pos / 48000.0 << " rms " << r << std::endl;
        }
        wetDb = (float)(10.0 * std::log10(eOn + 1e-20));
        afterDb = (float)(10.0 * std::log10(eAfter + 1e-20));
    };
    float dryOn, dryAfter, wetOn, wetAfter, pk1, pk2;
    bool f1, f2;
    run(false, 1.0f, dryOn, dryAfter, f1, pk1);
    run(true, 1.0f, wetOn, wetAfter, f2, pk2);
    std::cout << "lucier in the engine: dry " << dryOn << " dB, all wet (gen 12) " << wetOn
              << " dB, peak " << pk2 << "; after switching off " << wetAfter << " dB (dry "
              << dryAfter << ")" << std::endl;
    check(f2 && pk2 < 2.0f, "lucier: output finite and limited");
    check(std::abs(wetOn - dryOn) < 12.0f, "lucier: the wet sound is about as loud as the organ");
    check(std::abs(wetAfter - dryAfter) < 0.5f,
          "lucier: switched off, the organ sounds as before (after the room rang out)");

    // a response from a file (a recorded room): read, trimmed to the direct sound
    juce::File tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("rysum_lucier_test.wav");
    {
        juce::AudioBuffer<float> ir(1, 96000);
        ir.clear();
        XorShift rng(7);
        for (int i = 4800; i < 96000; ++i)
            ir.setSample(0, i,
                         (i == 4800 ? 1.0f : 0.3f * rng.bi()) *
                             std::exp(-(float)(i - 4800) / 9000.0f));
        writeWav(tmp, ir, 44100.0);
    }
    juce::String fileError;
    auto fb = lucierFromFile(tmp, 48000.0, fileError);
    int argMax = 0;
    if (fb != nullptr)
        for (int i = 0; i < (int)fb->h.size(); ++i)
            if (std::abs(fb->h[(size_t)i]) > std::abs(fb->h[(size_t)argMax]))
                argMax = i;
    const bool fileOk =
        fb != nullptr && fb->h.size() > 48000 && argMax > 0.001 * 48000 && argMax < 0.004 * 48000;
    std::cout << "lucier from a file (44.1 kHz, 100 ms silence before): "
              << (fb != nullptr ? fb->what : fileError)
              << ", starts at the direct sound: " << fileOk << std::endl;
    check(fileOk, "lucier: impulse response file read, resampled and trimmed");
    tmp.deleteFile();

    // the piece: whole recordings through the room, generation after generation
    {
        RoomParams rp2;
        rp2.width = 6.0f;
        rp2.length = 8.0f;
        rp2.height = 3.0f;
        auto b2 = lucierFromRoom(rp2, 0.5f, 48000.0);
        const auto pass = lucierPassResponse(*b2);
        std::vector<float> imp(4800, 0.0f);
        imp[0] = 1.0f;
        const auto y1 = lucierPass(imp, pass, 1 << 22);
        double err = 0.0, ref = 0.0;
        for (size_t i = 0; i < pass.size() && i < y1.size(); ++i)
        {
            err += std::pow(y1[i] - pass[i], 2.0);
            ref += (double)pass[i] * pass[i];
        }
        std::cout << "lucier piece: impulse through one pass, error "
                  << 10.0 * std::log10(err / ref + 1e-30) << " dB, pass "
                  << static_cast<double>(pass.size()) / 48000.0 << " s" << std::endl;
        check(y1.size() == imp.size() + pass.size() - 1 && err < 1.0e-8 * ref,
              "lucier piece: one pass = convolution with the room");
        // 10 s of noise through 12 generations: the spectrum becomes a few lines (contrast grows),
        // the level stays
        XorShift rr(5);
        std::vector<float> x(480000);
        for (auto &v : x)
            v = 0.2f * rr.bi();
        double rms0 = 0;
        for (auto v : x)
            rms0 += (double)v * v;
        rms0 = std::sqrt(rms0 / (double)x.size());
        auto contrast = [](const std::vector<float> &v)
        {
            juce::dsp::FFT fft(16);
            std::vector<float> buf(1 << 17, 0.0f);
            std::vector<double> mag(1 << 15, 0.0);
            for (size_t st = 48000; st + 65536 < v.size(); st += 65536)
            {
                std::fill(buf.begin(), buf.end(), 0.0f);
                std::copy_n(v.begin() + (std::ptrdiff_t)st, 65536, buf.begin());
                fft.performFrequencyOnlyForwardTransform(buf.data());
                for (size_t k = 0; k < mag.size(); ++k)
                    mag[k] += buf[k];
            }
            std::vector<double> band(mag.begin() + 82, mag.begin() + 13650); // 60 Hz .. 10 kHz
            std::sort(band.begin(), band.end());
            return 20.0 * std::log10(band.back() / band[band.size() / 2]);
        };
        std::vector<double> c;
        c.push_back(contrast(x));
        auto t0 = std::chrono::high_resolution_clock::now();
        for (int gnr = 1; gnr <= 12; ++gnr)
        {
            x = lucierPass(x, pass, 480000 + 144000);
            lucierLevelMatch(x, rms0);
            if (gnr == 1 || gnr == 4 || gnr == 12)
                c.push_back(contrast(x));
        }
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::high_resolution_clock::now() - t0)
                              .count();
        double rms = 0;
        float pk = 0;
        for (auto v : x)
        {
            rms += (double)v * v;
            pk = std::max(pk, std::abs(v));
        }
        rms = std::sqrt(rms / (double)x.size());
        std::cout << "lucier piece: contrast gen 0/1/4/12: " << c[0] << " / " << c[1] << " / "
                  << c[2] << " / " << c[3] << " dB; rms " << 20 * std::log10(rms / rms0)
                  << " dB re recording, peak " << pk << "; 12 generations of 10 s in " << ms
                  << " ms" << std::endl;
        check(c[3] > c[2] && c[2] > c[1] && c[1] > c[0] + 3.0,
              "lucier piece: every generation more of the room's resonances");
        check(pk <= 0.9f && std::isfinite(rms), "lucier piece: level held, no clipping");
    }
}

// ---------------------------------------------------------------------------
// the audio input: placed like a pipe (direction, distance delay, gate, its loudness as a
// modulation source)
// ---------------------------------------------------------------------------
static void testInput(std::shared_ptr<const SampleLibrary> lib)
{
    const double sr = 48000.0;
    const int B = 256;
    auto makeEngine = [&](int outMode)
    {
        auto e = std::make_unique<OrganEngine>();
        e->prepare(sr, B);
        e->setLibrary(lib);
        (void)outMode;
        return e;
    };
    auto quiet = [](EngineParams &p)
    {
        p.stopOn = {};
        p.clickLevel = 0;
        p.releaseClick = 0;
        p.wind = 0;
        p.stopPull = 0;
    };
    XorShift rng(99);
    // render 'secs' of noise (left, right or both) through the input; returns per-channel energy of
    // the last half
    auto run = [&](EngineParams p, int chans, bool feedL, bool feedR, double secs,
                   std::vector<double> &energy,
                   std::function<void(int, juce::MidiBuffer &)> midi = {},
                   OrganEngine *keep = nullptr, float *srcOut = nullptr)
    {
        std::unique_ptr<OrganEngine> own;
        OrganEngine *e = keep;
        if (e == nullptr)
        {
            own = makeEngine(p.outputMode);
            e = own.get();
        }
        juce::AudioBuffer<float> out(chans, B), in(2, B);
        energy.assign((size_t)chans, 0.0);
        const int blocks = (int)(secs * sr / B);
        for (int k = 0; k < blocks; ++k)
        {
            for (int i = 0; i < B; ++i)
            {
                in.setSample(0, i, feedL ? 0.3f * rng.bi() : 0.0f);
                in.setSample(1, i, feedR ? 0.3f * rng.bi() : 0.0f);
            }
            juce::MidiBuffer mb;
            if (midi)
                midi(k, mb);
            e->setInput(in.getReadPointer(0), in.getReadPointer(1), B);
            e->process(out, mb, p);
            e->setInput(nullptr, nullptr, 0);
            if (k >= blocks / 2)
                for (int c = 0; c < chans; ++c)
                {
                    const double r = out.getRMSLevel(c, 0, B);
                    energy[(size_t)c] += r * r;
                }
            if (srcOut != nullptr)
                *srcOut = e->sourceOut[(size_t)srcInput].load();
        }
    };
    auto db = [](double e) { return 10.0 * std::log10(e + 1e-20); };
    std::vector<double> en;

    EngineParams p;
    quiet(p);
    run(p, 2, true, true, 0.5, en);
    check(db(en[0] + en[1]) < -150.0, "input: off by default - silent");

    p.input.on = true;
    p.input.stereo = false;
    p.input.az = 90.0f; // left
    run(p, 2, true, true, 0.5, en);
    const double l1 = db(en[0]), r1 = db(en[1]);
    p.input.az = -90.0f; // right
    run(p, 2, true, true, 0.5, en);
    const double l2 = db(en[0]), r2 = db(en[1]);
    std::cout << "input mono at +90 deg: L " << l1 << " R " << r1 << " dB; at -90 deg: L " << l2
              << " R " << r2 << " dB" << std::endl;
    check(l1 > r1 + 10.0 && r2 > l2 + 10.0, "input: placed left / right");

    // stereo input, 180 deg wide: the left input channel comes from the left
    p.input.stereo = true;
    p.input.az = 0.0f;
    p.input.width = 180.0f;
    run(p, 2, true, false, 0.5, en);
    std::cout << "input stereo, only left fed: L " << db(en[0]) << " R " << db(en[1]) << " dB"
              << std::endl;
    check(db(en[0]) > db(en[1]) + 10.0, "input: stereo - left channel on the left");

    // Ambisonics (1st order): a source at +90 deg (left) shows up in Y with the sign of W
    {
        EngineParams pa = p;
        pa.outputMode = 1;
        pa.input.stereo = false;
        pa.input.az = 90.0f;
        pa.input.el = 0.0f;
        auto e = makeEngine(1);
        juce::AudioBuffer<float> out(4, B), in(2, B);
        double wy = 0, ww = 0, wx = 0;
        for (int k = 0; k < 100; ++k)
        {
            for (int i = 0; i < B; ++i)
            {
                const float v = 0.3f * rng.bi();
                in.setSample(0, i, v);
                in.setSample(1, i, v);
            }
            e->setInput(in.getReadPointer(0), in.getReadPointer(1), B);
            e->process(out, {}, pa);
            if (k > 50)
                for (int i = 0; i < B; ++i)
                {
                    ww += out.getSample(0, i) * out.getSample(0, i);
                    wy += out.getSample(0, i) * out.getSample(1, i);
                    wx += out.getSample(0, i) * out.getSample(3, i);
                }
        }
        std::cout << "input in ambisonics at +90 deg: <W,Y>/<W,W> " << wy / ww << ", <W,X>/<W,W> "
                  << wx / ww << std::endl;
        check(wy / ww > 0.8 && std::abs(wx / ww) < 0.1,
              "input: encoded in Ambisonics from the left");
    }

    // distance takes time: 10 m with Doppler = 1 -> (10 - 0.5) / 343 s
    {
        EngineParams pd = p;
        pd.input.stereo = false;
        pd.input.az = 0.0f;
        pd.input.dist = 10.0f;
        pd.doppler = 1.0f;
        auto e = makeEngine(0);
        juce::AudioBuffer<float> out(2, B), in(2, B);
        int first = -1;
        for (int k = 0; k < 40 && first < 0; ++k)
        {
            in.clear();
            if (k == 4)
            {
                in.setSample(0, 0, 1.0f);
                in.setSample(1, 0, 1.0f);
            } // a click at block 4
            e->setInput(in.getReadPointer(0), in.getReadPointer(1), B);
            e->process(out, {}, pd);
            for (int i = 0; i < B && first < 0; ++i)
                if (std::abs(out.getSample(0, i)) > 1.0e-3f)
                    first = k * B + i - 4 * B;
        }
        const int expect = (int)((10.0 - 0.5) / 343.0 * sr);
        std::cout << "input at 10 m: arrives after " << first << " samples (expected ~" << expect
                  << ")" << std::endl;
        check(std::abs(first - expect) < 8,
              "input: distance delays the sound (Doppler when it moves)");
    }

    // gate: keys open the input
    {
        EngineParams pg = p;
        pg.input.stereo = false;
        pg.input.gate = true;
        pg.input.release = 0.05f;
        run(pg, 2, true, true, 0.5, en);
        const double closed = db(en[0] + en[1]);
        run(pg, 2, true, true, 0.5, en,
            [](int k, juce::MidiBuffer &mb)
            {
                if (k == 0)
                    mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
            });
        const double open = db(en[0] + en[1]);
        std::cout << "input with gate: no keys " << closed << " dB, key held " << open << " dB"
                  << std::endl;
        check(closed < -100.0 && open > -40.0, "input: keys open the gate");
    }

    // its loudness is a modulation source (also when it is not heard)
    {
        EngineParams pm = p;
        pm.input.on = false;
        float loud = 0, silent = 0;
        run(pm, 2, true, true, 0.3, en, {}, nullptr, &loud);
        run(pm, 2, false, false, 0.3, en, {}, nullptr, &silent);
        std::cout << "input as modulation source: noise " << loud << ", silence " << silent
                  << std::endl;
        check(loud > 0.6f && silent < 0.01f, "input: loudness as a modulation source");
    }

    // riding on a stop (Praestant, rotating) and in the simulated room; then Lucier: finite and not
    // silent
    {
        EngineParams pr = p;
        pr.input.follow = 1;
        pr.motionMode[1] = (int)Motion::Rotation;
        pr.motionRate[1] = 0.5f;
        pr.room.on = true;
        pr.lucierOn = false;
        run(pr, 2, true, true, 1.0, en);
        std::cout << "input on the Praestant in the simulated room: " << db(en[0] + en[1]) << " dB"
                  << std::endl;
        check(std::isfinite(en[0]) && db(en[0] + en[1]) > -40.0,
              "input: follows a stop, in the simulated room");
        RoomParams rp;
        auto base = lucierFromRoom(rp, 0.5f, sr);
        auto e = makeEngine(0);
        e->setLucierIR(buildLucier(*base, 8.0f, 0.3f, 1).ir);
        EngineParams pl = p;
        pl.lucierOn = true;
        pl.lucierMix = 1.0f;
        run(pl, 2, true, true, 3.0, en, {}, e.get());
        std::cout << "input through Lucier (gen 8, all wet): " << db(en[0] + en[1]) << " dB"
                  << std::endl;
        check(std::isfinite(en[0]) && db(en[0] + en[1]) > -40.0 && db(en[0] + en[1]) < 40.0,
              "input: through the Lucier passes");
    }
    // switched off: silent again after the delay line ran out
    {
        auto e = makeEngine(0);
        EngineParams po = p;
        po.input.dist = 20.0f;
        run(po, 2, true, true, 0.5, en, {}, e.get());
        po.input.on = false;
        run(po, 2, true, true, 2.0, en, {}, e.get());
        check(db(en[0] + en[1]) < -150.0, "input: switched off - silent");
    }
}

// ---------------------------------------------------------------------------
// loudspeaker decoding (AllRAD)
// ---------------------------------------------------------------------------
static void testSpeakers()
{
    for (const auto &L : speakerPresets())
    {
        for (int order : {1, 3, 5})
        {
            auto t0 = std::chrono::high_resolution_clock::now();
            auto D = buildAllRad(L, order, true, 1);
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::high_resolution_clock::now() - t0)
                                  .count();
            if (order == 3 || !D->error.isEmpty())
                std::cout << "allrad " << L.name << " order " << order << ": "
                          << (D->error.isEmpty() ? juce::String("ok") : D->error) << ", "
                          << D->triangles.size() << " triangles, +" << D->addedImaginary
                          << " imaginary, energy " << D->energyMinDb << " .. " << D->energyMaxDb
                          << " dB, rE error mean " << D->angleErrMean << " max " << D->angleErrMax
                          << " deg, " << ms << " ms" << std::endl;
            check(D->error.isEmpty() && D->matrix.size() == L.speakers.size(),
                  "allrad: " + L.name + " builds");
        }
    }
    // the cube at 1st order: a regular layout - flat energy, small localisation error
    {
        auto presets = speakerPresets();
        const SpeakerLayout *cube = nullptr;
        for (auto &L : presets)
            if (L.speakers.size() == 8 && L.speakers[0].el > 30.0f)
                cube = &L;
        auto D = buildAllRad(*cube, 1, false, 1);
        check(D->energyMaxDb - D->energyMinDb < 1.5f && D->angleErrMax < 15.0f,
              "allrad: cube, 1st order: even energy, rE towards the source");
        // a source exactly at loudspeaker 1: that one is the loudest
        float y[kMaxAmbiChannels];
        encodeAmbiX(cube->speakers[0].az, cube->speakers[0].el, 1, y);
        int best = -1;
        float bestV = 0;
        for (size_t r = 0; r < D->matrix.size(); ++r)
        {
            float v = 0;
            for (int k = 0; k < 4; ++k)
                v += D->matrix[r][(size_t)k] * y[k];
            if (std::abs(v) > bestV)
            {
                bestV = std::abs(v);
                best = (int)r;
            }
        }
        check(best == 0, "allrad: a source at a loudspeaker comes mostly from it");
    }
    // 7.1.4 at 3rd order: the renderer puts a source at +30 deg (L, channel 1) out of channel 1,
    // the LFE channel stays silent
    {
        auto presets = speakerPresets();
        const SpeakerLayout *l714 = nullptr;
        for (auto &L : presets)
            if (L.speakers.size() == 11)
                l714 = &L;
        auto D = buildAllRad(*l714, 3, true, 2);
        SpeakerRenderer R;
        R.prepare(48000.0, 256);
        R.setDecoder(D);
        juce::AudioBuffer<float> ambi(16, 256), out(12, 256);
        float y[kMaxAmbiChannels];
        encodeAmbiX(30.0f, 0.0f, 3, y);
        XorShift rng(3);
        double e[12]{};
        for (int b = 0; b < 20; ++b)
        {
            for (int i = 0; i < 256; ++i)
            {
                const float v = 0.2f * rng.bi();
                for (int k = 0; k < 16; ++k)
                    ambi.setSample(k, i, v * y[k]);
            }
            R.process(ambi.getArrayOfReadPointers(), 16, out.getArrayOfWritePointers(), 12, 256);
            for (int c = 0; c < 12; ++c)
                e[c] += out.getRMSLevel(c, 0, 256);
        }
        int loud = 0;
        for (int c = 1; c < 12; ++c)
            if (e[c] > e[loud])
                loud = c;
        std::cout << "allrad 7.1.4 renderer, source at +30 deg: loudest channel " << loud + 1
                  << ", LFE " << e[3] << std::endl;
        check(loud == 0 && e[3] == 0.0, "allrad: renderer routes to the right channels");
    }
    // ring of 8 at ear level: imaginary poles are added, nothing comes from above
    {
        SpeakerLayout ringL;
        for (int i = 0; i < 8; ++i)
        {
            Speaker s;
            s.az = -180.0f + 45.0f * static_cast<float>(i);
            s.channel = i + 1;
            ringL.speakers.push_back(s);
        }
        auto D = buildAllRad(ringL, 3, false, 3);
        check(D->error.isEmpty() && D->addedImaginary == 2,
              "allrad: ring - imaginary loudspeakers above and below");
    }
    // IEM JSON round trip
    {
        auto L = speakerPresets()[3];
        L.speakers[2].radius = 3.5f;
        L.speakers[4].gainDb = -3.0f;
        L.speakers[1].imaginary = true;
        SpeakerLayout back;
        juce::String err;
        const bool ok = speakerLayoutFromJson(speakerLayoutToJson(L), back, err);
        check(ok && back.speakers.size() == L.speakers.size() &&
                  std::abs(back.speakers[2].radius - 3.5f) < 1e-4f &&
                  std::abs(back.speakers[4].gainDb + 3.0f) < 0.01f && back.speakers[1].imaginary &&
                  back.speakers[6].channel == L.speakers[6].channel,
              "allrad: IEM JSON layout round trip");
        // a real IEM file looks like this
        const char *iem =
            R"({"Name":"t","Description":"x","LoudspeakerLayout":{"Name":"t","Loudspeakers":[
            {"Azimuth":0.0,"Elevation":0.0,"Radius":1.0,"IsImaginary":false,"Channel":1,"Gain":1.0},
            {"Azimuth":120.0,"Elevation":0.0,"Radius":1.0,"IsImaginary":false,"Channel":2,"Gain":1.0},
            {"Azimuth":-120.0,"Elevation":0.0,"Radius":1.0,"IsImaginary":false,"Channel":3,"Gain":1.0},
            {"Azimuth":0.0,"Elevation":-90.0,"Radius":1.0,"IsImaginary":true,"Channel":4,"Gain":1.0}]}})";
        SpeakerLayout t;
        check(speakerLayoutFromJson(iem, t, err) && t.speakers.size() == 4 &&
                  t.speakers[3].imaginary && buildAllRad(t, 1, true, 4)->error.isEmpty(),
              "allrad: reads IEM AllRADecoder files");
    }
}

// ---------------------------------------------------------------------------
// several simulated rooms (one per stop) and notes spread to single pipes
// ---------------------------------------------------------------------------
/** per-pipe modulation: "Pfeife: Wind" driven by the key position / a per-pipe envelope / an LFO
   with "Versatz" must give every pipe its own value (two notes, rendered on their own, compared) */
/** a stop's own effects (Raum page, "Pfeife" tab): tremulant, crackle and wind leaks of that stop
    alone, and its pipes turning at their own speeds - without jumping when that is changed */
static void testStopEffects(std::shared_ptr<const SampleLibrary> lib)
{
    std::cout << "a stop's own effects" << std::endl;
    const double sr = 48000.0;
    const int B = 256;
    // one held note of stop 1 (2 s): the spread of its level in 10 ms windows (dB), the energy
    // above 6 kHz relative to all, and the level of the silence without a note
    struct Out
    {
        double wobbleDb = 0, highShare = 0, idleDb = -200;
    };
    auto run = [&](std::function<void(EngineParams &)> setup, bool note)
    {
        OrganEngine e;
        e.prepare(sr, B);
        e.setLibrary(lib);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[1] = true;
        p.clickLevel = 0;
        p.releaseClick = 0;
        p.wind = 0;
        p.stopPull = 0;
        p.doppler = 0;
        setup(p);
        juce::AudioBuffer<float> b(2, B);
        std::vector<float> x;
        for (int k = 0; k < (int)(2.0 * sr / B); ++k)
        {
            juce::MidiBuffer mb;
            if (k == 1 && note)
                mb.addEvent(juce::MidiMessage::noteOn(1, 57, (juce::uint8)100), 0);
            e.process(b, mb, p);
            for (int i = 0; i < B; ++i)
                x.push_back(b.getSample(0, i));
        }
        Out o;
        // level in 10 ms windows after 0.8 s
        std::vector<double> db;
        const int W = 480;
        double all = 0, hi = 0, lp = 0;
        for (size_t i = (size_t)(0.8 * sr); i + W <= x.size(); i += W)
        {
            double e2 = 0;
            for (int j = 0; j < W; ++j)
                e2 += (double)x[i + (size_t)j] * x[i + (size_t)j];
            db.push_back(10.0 * std::log10(e2 / W + 1e-20));
        }
        for (size_t i = (size_t)(0.8 * sr); i < x.size(); ++i)
        {
            lp += 0.55 * (x[i] - lp); // (a one-pole low pass around 6 kHz: what is left is high)
            all += (double)x[i] * x[i];
            hi += (double)(x[i] - lp) * (x[i] - lp);
        }
        std::sort(db.begin(), db.end());
        o.wobbleDb = db[(size_t)(0.95 * (db.size() - 1))] - db[(size_t)(0.05 * (db.size() - 1))];
        o.highShare = hi / (all + 1e-20);
        o.idleDb = 10.0 * std::log10(all / (double)(x.size() - (size_t)(0.8 * sr)) + 1e-20);
        return o;
    };
    const auto plain = run([](EngineParams &) {}, true);
    const auto trem = run([](EngineParams &p) { p.stopTrem[1] = 1.0f; }, true);
    const auto tremOther = run([](EngineParams &p) { p.stopTrem[2] = 1.0f; }, true);
    const auto crack = run([](EngineParams &p) { p.stopCrack[1] = 1.0f; }, true);
    const auto quiet = run([](EngineParams &) {}, false);
    const auto leak = run([](EngineParams &p) { p.stopLeak[1] = 1.0f; }, false);
    const auto leakOff = run([](EngineParams &p) { p.stopLeak[1] = 1.0f; p.stopOn[1] = false; }, false);
    std::cout << "  level spread (5..95 %): plain " << plain.wobbleDb << " dB, own tremulant " << trem.wobbleDb
              << " dB, another stop's " << tremOther.wobbleDb << " dB" << std::endl;
    std::cout << "  share above ~6 kHz: plain " << plain.highShare << ", own crackle " << crack.highShare << std::endl;
    std::cout << "  no note: " << quiet.idleDb << " dB, own leaks " << leak.idleDb << " dB, stop pushed in "
              << leakOff.idleDb << " dB" << std::endl;
    check(trem.wobbleDb > plain.wobbleDb + 2.0 && std::abs(tremOther.wobbleDb - plain.wobbleDb) < 1.0,
          "a stop's own tremulant moves only that stop");
    check(crack.highShare > plain.highShare * 1.5, "a stop's own crackle");
    check(leak.idleDb > quiet.idleDb + 30.0 && leakOff.idleDb < quiet.idleDb + 3.0,
          "a stop's own wind leaks hiss while it is drawn");

    // speed spread: the pipes of a turning stop drift apart; changing it makes no pipe jump
    {
        OrganEngine e;
        e.prepare(sr, B);
        e.setLibrary(lib);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[1] = true;
        p.motionMode[1] = (int)Motion::Rotation;
        p.motionRate[1] = 0.25f;
        juce::AudioBuffer<float> b(2, B);
        juce::MidiBuffer none;
        auto runFor = [&](double secs)
        {
            for (int k = 0; k < (int)(secs * sr / B); ++k)
                e.process(b, none, p);
        };
        auto gapDeg = [&]
        {
            const float a = e.currentPosition(1, 10, p).az, c = e.currentPosition(1, 30, p).az;
            return std::abs(wrapAz(a - c));
        };
        runFor(3.0);
        const float gap0 = gapDeg();
        const auto before = e.currentPosition(1, 10, p);
        p.rateSpread[1] = 1.0f;
        e.process(b, none, p);
        const auto after = e.currentPosition(1, 10, p);
        const float jump = std::abs(wrapAz(after.az - before.az)); // one block of turning: ~0.5 deg
        runFor(4.0);
        const float gap1 = gapDeg();
        std::cout << "  speed spread: two pipes " << gap0 << " deg apart, after 4 s of spread " << gap1
                  << " deg; when it was switched on a pipe moved " << jump << " deg" << std::endl;
        check(std::abs(gap1 - gap0) > 5.0f && jump < 2.0f, "a stop's pipes turn at their own speeds, without jumping");
    }
}

static void testHelixLattice()
{
    std::cout << "arrangements from the tuning: Helix and Erzeuger-Gitter" << std::endl;
    LayoutSettings L;
    L.center = 0.0f;
    L.width = 120.0f;
    L.elevation = 10.0f;
    L.spread = 12.0f;
    L.distance = 6.0f;
    auto place = [&](int type, int tuning, int midi)
    {
        L.type = type;
        const auto kt = makeKeyTuning(tuning);
        std::array<Pos, kNumKeys> pos{};
        generateLayout(L, 1, pos, &kt, tuningStepCents(tuning));
        return pos[(size_t)keyIndexForMidi(midi)];
    };
    // Helix: c' in the middle; in 12edo every semitone 30 deg on, an octave up 12 deg higher; in 1/4-comma
    // meantone e' (a pure third, 386 ct) 116 deg from c', not 120
    const int helix = (int)Layout::Helix, lattice = (int)Layout::Lattice;
    const auto c1 = place(helix, 6, 60), e1 = place(helix, 6, 64), cs1 = place(helix, 6, 61), c2 = place(helix, 6, 72);
    const auto me1 = place(helix, 21, 64), mc1 = place(helix, 21, 60);
    std::cout << "  helix 12edo: c' " << c1.az << " / " << c1.el << ", c#' " << cs1.az << ", e' " << e1.az << ", c'' "
              << c2.az << " / " << c2.el << "; 1/4-comma meantone: e' " << wrapAz(me1.az - mc1.az) << " from c'" << std::endl;
    check(std::abs(wrapAz(c1.az)) < 0.5f && std::abs(wrapAz(cs1.az - c1.az) + 30.0f) < 0.5f &&
              std::abs(wrapAz(e1.az - c1.az) + 120.0f) < 0.5f && std::abs(wrapAz(c2.az - c1.az)) < 0.5f &&
              std::abs(c2.el - c1.el - 12.0f) < 0.1f,
          "helix: once round per octave from c', equal steps in 12edo, an octave one spread higher");
    check(std::abs(wrapAz(me1.az - mc1.az) + 115.9f) < 0.6f, "helix: in meantone the pure third is a shorter step than in 12edo");
    // Bohlen-Pierce: once round per tritave
    const auto b0 = place(helix, 17, 69), b13 = place(helix, 17, 69 - 13);
    std::cout << "  helix Bohlen-Pierce: a' " << b0.az << " / " << b0.el << ", 13 steps down " << b13.az << " / " << b13.el
              << std::endl;
    check(std::abs(wrapAz(b13.az - b0.az)) < 0.5f && b13.el < b0.el - 5.0f, "helix: Bohlen-Pierce comes round once per tritave");
    // the lattice: the generator found for each tuning, and the chain
    auto gen = [](int tuning)
    {
        double g = 0.0;
        latticePlaces(pipePitchesOf(makeKeyTuning(tuning)), &g);
        return g;
    };
    auto chain = [](int tuning, int midi)
    {
        return latticePlaces(pipePitchesOf(makeKeyTuning(tuning)))[(size_t)keyIndexForMidi(midi)].n;
    };
    const double gMean = gen(21), g12 = gen(6), gPy = gen(5), g31 = gen(14), gBP = gen(17), gW = gen(2);
    std::cout << "  generators: 1/4-comma " << gMean << ", 12edo " << g12 << ", Pythagorean " << gPy << ", 31edo " << g31
              << ", Bohlen-Pierce " << gBP << ", Werckmeister III " << gW << " ct; meantone chain Eb " << chain(21, 63)
              << " ... G# " << chain(21, 68) << ", c' " << chain(21, 60) << ", e' " << chain(21, 64) << std::endl;
    check(std::abs(gMean - 696.58) < 0.1 && std::abs(g12 - 700.0) < 0.1 && std::abs(gPy - 701.955) < 0.1 &&
              std::abs(g31 - 18.0 * 1200.0 / 31.0) < 0.1 && std::abs(gBP - 3.0 * 1200.0 * std::log2(3.0) / 13.0) < 0.1 &&
              std::abs(gW - 700.0) < 0.1,
          "lattice: the generator is the fifth (meantone, 12edo, Pythagorean, 31edo, Werckmeister: its mean fifth), 3 steps in Bohlen-Pierce");
    check(chain(21, 63) == -3 && chain(21, 68) == 8 && chain(21, 60) == 0 && chain(21, 64) == 4,
          "lattice: 1/4-comma meantone is one chain of fifths, Eb -3 ... c 0 ... e 4 ... G# 8");
    const auto lc = place(lattice, 21, 60), lg = place(lattice, 21, 67), lc2 = place(lattice, 21, 72);
    std::cout << "  lattice places: c' " << lc.az << " / " << lc.el << ", g' " << lg.az << ", c'' " << lc2.az << " / "
              << lc2.el << std::endl;
    check(lg.az < lc.az && std::abs(lc2.az - lc.az) < 0.01f && std::abs(lc2.el - lc.el - 12.0f) < 0.01f,
          "lattice: a fifth up is one step to the right, an octave up one spread higher in the same place");
}

static void testLayoutMod(std::shared_ptr<const SampleLibrary> lib)
{
    std::cout << "the arrangement modulated (width, centre, height, spread, distance)" << std::endl;
    const double sr = 48000.0;
    const int B = 256;
    OrganEngine e;
    e.prepare(sr, B);
    e.setLibrary(lib);
    EngineParams p;
    p.stopOn = {};
    p.stopOn[1] = true;
    // three pipes placed around a centre of 30 deg, height 10
    for (int k = 0; k < kNumKeys; ++k)
    {
        e.baseAz[1][(size_t)k] = 30.0f + (float)(k % 3 - 1) * 20.0f;
        e.baseEl[1][(size_t)k] = 10.0f + (float)(k % 3 - 1) * 4.0f;
        e.baseDist[1][(size_t)k] = 6.0f;
    }
    const auto off0 = e.currentPosition(1, 11, p);
    auto &m = p.layMod[1];
    m.centre = 30.0f;
    m.elev = 10.0f;
    m.on = true; // on, but nothing moved: the same places
    const auto same = e.currentPosition(1, 11, p);
    m.wScale = 2.0f;
    m.dCentre = -60.0f;
    m.sScale = 0.5f;
    m.dElev = 20.0f;
    m.dScale = 1.5f;
    const auto moved = e.currentPosition(1, 11, p);
    const float wantAz = wrapAz(30.0f - 60.0f + wrapAz(off0.az - 30.0f) * 2.0f);
    const float wantEl = 10.0f + 20.0f + (off0.el - 10.0f) * 0.5f;
    std::cout << "  pipe 11 at " << off0.az << " / " << off0.el << " / " << off0.dist << "; unmoved "
              << same.az << " / " << same.el << "; moved " << moved.az << " / " << moved.el << " / " << moved.dist
              << " (want " << wantAz << " / " << wantEl << " / " << off0.dist * 1.5f << ")" << std::endl;
    check(std::abs(same.az - off0.az) < 1e-4f && std::abs(same.el - off0.el) < 1e-4f && same.dist == off0.dist,
          "the arrangement's modulation with nothing moved leaves every pipe where it was");
    check(std::abs(wrapAz(moved.az - wantAz)) < 0.01f && std::abs(moved.el - wantEl) < 0.01f &&
              std::abs(moved.dist - off0.dist * 1.5f) < 0.01f,
          "width, centre, height, spread and distance modulated move the pipes as the page would");
}

static void testPipeTargets(std::shared_ptr<const SampleLibrary> lib)
{
    std::cout << "per-pipe modulation" << std::endl;
    const double sr = 48000.0;
    const int B = 256;
    // level (dB) of one note after 'secs', with a route on Pfeife: Wind; the second note struck
    // 'lateBy' s after the first
    auto level = [&](int note, std::function<void(EngineParams &)> setup, int otherNote = -1,
                     double otherAt = 0.0) -> double
    {
        OrganEngine e;
        e.prepare(sr, B);
        e.setLibrary(lib);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[1] = true;
        p.clickLevel = 0;
        p.releaseClick = 0;
        p.wind = 0;
        p.stopPull = 0;
        p.doppler = 0;
        setup(p);
        juce::AudioBuffer<float> b(2, B);
        double en = 0;
        int cnt = 0;
        for (int k = 0; k < (int)(2.0 * sr / B); ++k)
        {
            juce::MidiBuffer mb;
            if (k == 1)
                mb.addEvent(juce::MidiMessage::noteOn(1, note, (juce::uint8)100), 0);
            if (otherNote >= 0 && k == 1 + (int)(otherAt * sr / B))
                mb.addEvent(juce::MidiMessage::noteOn(1, otherNote, (juce::uint8)100), 0);
            e.process(b, mb, p);
            if (k * B > (int)(1.5 * sr))
            {
                en += (double)b.getRMSLevel(0, 0, B) * b.getRMSLevel(0, 0, B);
                ++cnt;
            }
        }
        return 10.0 * std::log10(en / juce::jmax(1, cnt) + 1e-20);
    };
    // key position -> wind: low keys keep their wind, high keys lose most of it
    auto keyRoute = [](EngineParams &p) { p.mod.routes[0] = {srcKey, tgtWind, -0.4f, false}; };
    const double low = level(41, keyRoute), high = level(77, keyRoute),
                 lowRef = level(41, [](EngineParams &) {}),
                 highRef = level(77, [](EngineParams &) {});
    std::cout << "  Tastenlage -> Pfeife: Wind: low note " << (low - lowRef) << " dB, high note "
              << (high - highRef) << " dB (against no modulation)" << std::endl;
    check(high - highRef < -3.0 && low - lowRef > -1.0 && low - lowRef < 3.0,
          "per-pipe wind follows the key position");
    // LFO with Versatz along the keyboard (a whole cycle): the lowest pipe is at the start of the
    // square wave (+1: less wind), the highest near its end (-1: full wind)
    auto lfoRoute = [](EngineParams &p)
    {
        p.mod.lfo[0].shape = shSquare;
        p.mod.lfo[0].rate = 0.01f;
        p.mod.lfo[0].spread = 1.0f;
        p.mod.lfo[0].spreadMode = 0;
        p.mod.routes[0] = {srcLfo1, tgtWind, -0.5f, false};
    };
    const double a = level(41, lfoRoute), c = level(77, lfoRoute);
    std::cout << "  LFO Versatz entlang der Tastatur -> Pfeife: Wind: " << (a - lowRef) << " dB / "
              << (c - highRef) << " dB" << std::endl;
    check(std::abs((a - lowRef) - (c - highRef)) > 3.0,
          "LFO Versatz gives the pipes different values");
    // Pfeife: Verfall on one note only (key position): the low note stays clean
    auto degRoute = [](EngineParams &p)
    {
        p.deg.perPipe = true;
        p.deg.amount = 0.0f;
        p.deg.bits = 3.0f;
        p.mod.routes[0] = {srcKey, tgtDegrade, 1.0f, true};
    };
    const double dLow = level(41, degRoute), dHigh = level(77, degRoute);
    std::cout << "  Pfeife: Verfall (3 bit) by key position: low " << (dLow - lowRef)
              << " dB, high " << (dHigh - highRef) << " dB" << std::endl;
    check(std::abs(dLow - lowRef) < 0.5 && std::abs(dHigh - highRef) > 0.5, "per-pipe Verfall");
}

// ---------------- AmbiX up to the 7th order ----------------
// a held note, the pipe hovering: rendered at AmbiX 5 (36 channels) and AmbiX 7 (64), the 7th order's
// first 36 channels are the 5th order's (Ambisonics orders nest), and orders 6 and 7 carry sound too
// The Saal's reflections at 1st..3rd order in a shoebox and two polygon rooms, rotating pipes: a
// fingerprint of every output sample (changing the engine for the offline mode must not change
// these), plus the energy of the reflections for the comparison with the offline mode.
struct ErRender
{
    uint64_t hash = 1469598103934665603ull;
    double energy = 0.0;
    int active = 0;
    bool finite = true;
};
static ErRender renderEr(std::shared_ptr<const SampleLibrary> lib, int shape, int order, bool hq,
                         bool tail, double secs = 3.0)
{
    const double sr = 48000.0;
    const int B = 256;
    OrganEngine e;
    e.prepare(sr, B);
    e.setLibrary(lib);
    EngineParams p;
    p.stopOn = {};
    p.stopOn[0] = p.stopOn[1] = p.stopOn[2] = true;
    p.clickLevel = 0;
    p.releaseClick = 0;
    p.motionMode.fill((int)Motion::Rotation);
    p.motionRate.fill(0.3f);
    p.outputMode = 3;
    p.room.on = true;
    p.room.order = order;
    p.room.offlineHq = hq;
    p.room.shape = shape;
    p.room.shapeAmt = 0.5f;
    p.room.absWalls = 0.03f;
    p.room.absFloor = 0.05f;
    p.room.scatter = 0.1f;
    if (!tail)
        p.room.tailGain = 0.0f;
    else
        e.setTailIR(TailIR::build(p.room, p.air, 3, sr, 1));
    ErRender out;
    juce::AudioBuffer<float> b(16, B);
    const int blocks = (int)(secs * sr / B);
    for (int i = 0; i < blocks; ++i)
    {
        juce::MidiBuffer mb;
        if (i == 0)
            for (int m : {48, 55, 60, 64, 67, 72})
                mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)90), 0);
        if (i == blocks / 2)
            for (int m : {48, 55, 60, 64, 67, 72})
                mb.addEvent(juce::MidiMessage::noteOff(1, m), 0);
        e.process(b, mb, p);
        out.active = juce::jmax(out.active, e.erActive.load());
        for (int c = 0; c < b.getNumChannels(); ++c)
        {
            const float *d = b.getReadPointer(c);
            for (int s = 0; s < B; ++s)
            {
                uint32_t bits;
                std::memcpy(&bits, d + s, 4);
                out.hash = (out.hash ^ bits) * 1099511628211ull;
                out.finite = out.finite && std::isfinite(d[s]);
                if (c == 0)
                    out.energy += (double)d[s] * (double)d[s];
            }
        }
    }
    return out;
}

static void testErFingerprints(std::shared_ptr<const SampleLibrary> lib)
{
    const int shapes[]{shapeBox, shapeCross, shapeRound};
    const char *names[]{"box", "cross", "round"};
    for (int si = 0; si < 3; ++si)
        for (int ord = 1; ord <= 3; ++ord)
        {
            const auto r = renderEr(lib, shapes[si], ord, false, false);
            std::cout << "er fingerprint " << names[si] << " order " << ord << ": " << std::hex
                      << r.hash << std::dec << " energy " << r.energy << std::endl;
        }
    // the offline mode (highest quality): more reflections, the same every time, and the whole
    // (with the tail) not much louder than 3rd order
    for (int si = 0; si < 3; ++si)
    {
        const auto t0 = std::chrono::high_resolution_clock::now();
        const auto a = renderEr(lib, shapes[si], 3, true, false);
        const double rt = 3.0 / std::chrono::duration<double>(
                                    std::chrono::high_resolution_clock::now() - t0)
                                    .count();
        const auto b = renderEr(lib, shapes[si], 3, true, false);
        const auto o3 = renderEr(lib, shapes[si], 3, false, false);
        std::cout << "er offline " << names[si] << ": " << std::hex << a.hash << std::dec
                  << " energy " << a.energy << " (3rd order " << o3.energy << "), "
                  << rt << " x real time" << std::endl;
        check(a.finite && a.hash == b.hash, juce::String("er offline ") + names[si] +
                                                ": finite and the same every time");
        check(a.energy > o3.energy, juce::String("er offline ") + names[si] +
                                        ": more reflections than at 3rd order");
        const auto wa = renderEr(lib, shapes[si], 3, true, true, 4.0);
        const auto w3 = renderEr(lib, shapes[si], 3, false, true, 4.0);
        const double db = 10.0 * std::log10(wa.energy / juce::jmax(1.0e-12, w3.energy));
        std::cout << "er offline " << names[si] << " with the tail: " << db
                  << " dB against 3rd order" << std::endl;
        check(wa.finite && db > 0.0 && db < 3.0, juce::String("er offline ") + names[si] +
                                                    ": with the tail at most 3 dB louder");
    }
    {
        RoomParams r;
        r.offlineHq = true;
        r.absWalls = 0.03f;
        const auto t0 = std::chrono::high_resolution_clock::now();
        auto ir = TailIR::build(r, 0.5f, 3, 48000.0, 1);
        const double s = std::chrono::duration<double>(
                             std::chrono::high_resolution_clock::now() - t0)
                             .count();
        r.offlineHq = false;
        auto ir0 = TailIR::build(r, 0.5f, 3, 48000.0, 1);
        std::cout << "er offline tail: " << ir->rays << " rays in " << s << " s, T30 low "
                  << ir->rtLow << " s (4000 rays: " << ir0->rtLow << " s)" << std::endl;
        check(ir->rays == kHqRays && std::abs(ir->rtLow - ir0->rtLow) < 0.1f * ir0->rtLow,
              "er offline tail: more rays, the same decay");
    }
}

static void testHighOrders(std::shared_ptr<const SampleLibrary> lib)
{
    const double sr = 48000.0;
    const int B = 256;
    auto renderAt = [&](int order, std::array<double, 8> &perOrder) -> juce::AudioBuffer<float>
    {
        OrganEngine e;
        e.prepare(sr, B);
        e.setLibrary(lib);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[0] = true;
        p.clickLevel = 0;
        p.releaseClick = 0;
        p.wind = 0;
        p.stopPull = 0;
        p.outputMode = order;
        const int nch = (order + 1) * (order + 1);
        const int blocks = (int)(1.5 * sr / B);
        juce::AudioBuffer<float> all(nch, blocks * B), b(nch, B);
        perOrder.fill(0.0);
        for (int k = 0; k < blocks; ++k)
        {
            juce::MidiBuffer mb;
            if (k == 2)
                mb.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 0);
            b.clear();
            e.process(b, mb, p);
            for (int c = 0; c < nch; ++c)
            {
                all.copyFrom(c, k * B, b, c, 0, B);
                const double r = b.getRMSLevel(c, 0, B);
                perOrder[(size_t)(int)std::floor(std::sqrt((double)c) + 1e-9)] += r * r;
            }
        }
        return all;
    };
    std::array<double, 8> e5{}, e7{};
    const auto a5 = renderAt(5, e5);
    const auto a7 = renderAt(7, e7);
    double diff = 0.0, ref = 0.0;
    for (int c = 0; c < 36; ++c)
        for (int i = 0; i < a5.getNumSamples(); ++i)
        {
            diff = std::max(diff, (double)std::abs(a5.getSample(c, i) - a7.getSample(c, i)));
            ref = std::max(ref, (double)std::abs(a5.getSample(c, i)));
        }
    juce::String levels;
    for (int o = 0; o <= 7; ++o)
        levels << " " << juce::String(std::sqrt(e7[(size_t)o]), 4);
    std::cout << "AmbiX 7: energy per order" << levels << ", the first 36 channels against AmbiX 5: " << diff
              << " (peak " << ref << ")" << std::endl;
    check(ref > 0.01 && diff < 1.0e-4 * ref + 1.0e-6, "AmbiX 7's first 36 channels are AmbiX 5's");
    bool all = true;
    for (int o = 0; o <= 7; ++o)
        all = all && e7[(size_t)o] > 1.0e-6;
    check(all, "AmbiX 7: every order up to 7 carries the pipe");
}

static void testRoomsAndSpread(std::shared_ptr<const SampleLibrary> lib)
{
    const double sr = 48000.0;
    const int B = 256;
    // the Praestant in a small dry room or in a cathedral (room 2): the cathedral rings much longer
    // after the note
    auto tailAfter = [&](int roomOfStop) -> double
    {
        OrganEngine e;
        e.prepare(sr, B);
        e.setLibrary(lib);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[0] = true;
        p.clickLevel = 0;
        p.releaseClick = 0;
        p.wind = 0;
        p.stopPull = 0;
        p.room.on = true;
        p.room.width = 4;
        p.room.length = 5;
        p.room.height = 3;
        p.room.absWalls = 0.4f;
        p.room.absFloor = 0.4f;
        p.moreRooms[0] = p.room;
        p.moreRooms[0].width = 30;
        p.moreRooms[0].length = 90;
        p.moreRooms[0].height = 32;
        p.moreRooms[0].absWalls = 0.03f;
        p.moreRooms[0].absFloor = 0.05f;
        p.stopRoom[0] = roomOfStop;
        e.setTailIR(TailIR::build(p.room, p.air, 0, sr, 1), 0);
        e.setTailIR(TailIR::build(p.moreRooms[0], p.air, 0, sr, 2), 1);
        juce::AudioBuffer<float> b(2, B);
        double after = 0.0;
        for (int k = 0; k < (int)(6.0 * sr / B); ++k)
        {
            juce::MidiBuffer mb;
            if (k == 2)
                mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
            if (k == (int)(1.5 * sr / B))
                mb.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
            e.process(b, mb, p);
            const double t = k * B / sr;
            if (t > 3.0 && t < 5.0)
                after += b.getRMSLevel(0, 0, B) * b.getRMSLevel(0, 0, B);
        }
        return 10.0 * std::log10(after + 1e-20);
    };
    const double small = tailAfter(0), cath = tailAfter(1);
    std::cout << "rooms: 1.5-3.5 s after the note, Praestant in the small room " << small
              << " dB, in room 2 (cathedral) " << cath << " dB" << std::endl;
    check(cath > small + 15.0, "rooms: a stop sounds in its own simulated room");

    // notes to single pipes
    auto spread = [&](int mode, std::vector<int> notes, std::array<uint64_t, kNumStops> &mask,
                      int mutedStop = -1, int mutedKey = -1)
    {
        OrganEngine e;
        e.prepare(sr, B);
        e.setLibrary(lib);
        if (mutedStop >= 0)
            e.muted[(size_t)mutedStop][(size_t)mutedKey] = true;
        EngineParams p;
        p.stopOn = {};
        for (int s2 : {0, 1, 2, 6})
            p.stopOn[(size_t)s2] = true;
        p.clickLevel = 0;
        p.noteSpread = mode;
        juce::AudioBuffer<float> b(2, B);
        for (int k = 0; k < 8; ++k)
        {
            juce::MidiBuffer mb;
            if (k == 1)
            {
                int pos = 0;
                for (int n : notes)
                    mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), pos++);
            }
            e.process(b, mb, p);
        }
        for (int s2 = 0; s2 < kNumStops; ++s2)
            mask[(size_t)s2] = e.soundingMask[(size_t)s2].load();
    };
    auto count = [](const std::array<uint64_t, kNumStops> &m)
    {
        int c = 0;
        for (auto v : m)
            for (uint64_t b = v; b != 0; b &= b - 1)
                ++c;
        return c;
    };
    std::array<uint64_t, kNumStops> m0{}, m1{}, m2{}, m3{};
    spread(0, {48, 52, 55, 60}, m0);
    spread(1, {48, 52, 55, 60}, m1);
    spread(2, {60, 55, 52, 48}, m2); // played from the top: still the lowest note on the first
                                     // stop? (by position at note-on)
    int stopsUsed = 0;
    for (auto v : m1)
        stopsUsed += v != 0 ? 1 : 0;
    std::cout << "spread: all stops " << count(m0) << " pipes, in turn " << count(m1)
              << " pipes on " << stopsUsed << " stops" << std::endl;
    check(count(m0) == 16 && count(m1) == 4 && stopsUsed == 4,
          "spread: one pipe per note, every note on another stop");
    // by position, played from below: lowest note -> first stop on the console (Praestant 8', then
    // Gedackt, Octave 4', Trompete)
    spread(2, {48, 52, 55, 60}, m3);
    const int k48 = keyIndexForMidi(48);
    check(k48 >= 0 && ((m3[0] >> k48) & 1) == 1,
          "spread: by position, the lowest note on the first stop");

    {
        // the stop arpeggio: a chord held for 4 s at 120 BPM in quarters (a step every 0.5 s), four stops pulled;
        // how many stops sound late in every step, and which one comes first
        auto arpRun = [&](int mode, int order, std::vector<int> &counts, int &first, bool freeTuning = false)
        {
            OrganEngine e;
            e.prepare(sr, B);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            for (int s2 : {0, 1, 2, 6})
                p.stopOn[(size_t)s2] = true;
            p.clickLevel = 0;
            p.stopArp = mode;
            p.stopArpRate = 2;
            p.stopArpOrder = order;
            p.correctSamplePitch = freeTuning; // (any tuning but the original: every note its own pitch)
            p.bpm = 120.0;
            juce::AudioBuffer<float> b(2, B);
            counts.clear();
            first = -1;
            const int total = (int)(4.0 * sr / B);
            int nextStep = 0;
            for (int k = 0; k < total; ++k)
            {
                juce::MidiBuffer mb;
                if (k == 0)
                    for (int n : {48, 52, 55})
                        mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                e.process(b, mb, p);
                const double t = (double)(k + 1) * B / sr;
                const uint32_t held = e.stopsHeldNow();
                if (k == 1)
                    for (int s2 = 0; s2 < kNumStops; ++s2)
                        if (((held >> s2) & 1u) != 0u)
                            first = s2;
                if (t >= 0.5 * nextStep + 0.25 && nextStep < 8)
                {
                    int c = 0;
                    for (int s2 = 0; s2 < kNumStops; ++s2)
                        c += ((held >> s2) & 1u) != 0u ? 1 : 0;
                    counts.push_back(c);
                    ++nextStep;
                }
            }
        };
        auto str = [](const std::vector<int> &v)
        {
            juce::String s;
            for (int x : v)
                s << x << " ";
            return s.trim();
        };
        std::vector<int> build, updown, round, single, low;
        int f0 = -1, f1 = -1, f2 = -1, f3 = -1, f4 = -1;
        arpRun(1, 0, build, f0);
        arpRun(2, 0, updown, f1);
        arpRun(3, 0, round, f2);
        arpRun(4, 0, single, f3);
        arpRun(1, 2, low, f4);
        std::vector<int> buildFree;
        int f5 = -1;
        arpRun(1, 0, buildFree, f5, true);
        std::cout << "stop arpeggio, stops sounding step by step: building up " << str(build) << " (first stop " << f0
                  << "); up and down " << str(updown) << "; round " << str(round) << "; one at a time " << str(single)
                  << "; high to low starts on stop " << f4 << std::endl;
        check(build == std::vector<int>{1, 2, 3, 4, 4, 4, 4, 4} && f0 == 0 &&
                  updown == std::vector<int>{1, 2, 3, 4, 3, 2, 1, 2} && round == std::vector<int>{1, 2, 3, 4, 1, 2, 3, 4} &&
                  single == std::vector<int>{1, 1, 1, 1, 1, 1, 1, 1} && f4 == 2,
              "stop arpeggio: the pulled stops join a held chord at the tempo (building up, up and down, round, one at a time, "
              "high to low)");
        std::cout << "stop arpeggio in a tuning of its own: building up " << str(buildFree) << " (first stop " << f5 << ")"
                  << std::endl;
        check(buildFree == build && f5 == f0, "stop arpeggio: also in a tuning other than the original (every note its own pitch)");
    }

    {
        // the arpeggiators: a chord held 3 s. Praestant 8' (stop 0) on arpeggiator 1, eighths at 120 BPM in a
        // rhythm of 3 of 8 (x..x..x.), half-length notes; Gedackt (1) on arpeggiator 2, quarters at its own
        // 90 BPM; Octave 4' (2) and Trompete (6) play the keys. When each one's notes start, that the keys'
        // stops hold the chord throughout, that nothing is left after the keys let go - and arpeggiator 1
        // switched off in the middle gives its stop back to the keys
        auto laneRun = [&](bool offMidway, std::vector<double> &on1, std::vector<double> &on2, int &keysMin,
                           int &keysMax, int &stray, int &left, int &back)
        {
            OrganEngine e;
            e.prepare(sr, B);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            for (int s2 : {0, 1, 2, 6})
                p.stopOn[(size_t)s2] = true;
            p.clickLevel = 0;
            p.bpm = 120.0;
            p.stopLane[0] = 1;
            p.stopLane[1] = 2;
            p.lanes[0].mode = 1;
            p.lanes[0].rate = 3; // 1/8
            p.lanes[0].gate = 0.5f;
            p.lanes[0].hits = 3;
            p.lanes[0].length = 8;
            p.lanes[0].bpm = 120.0;
            p.lanes[1].mode = 1;
            p.lanes[1].rate = 2; // 1/4
            p.lanes[1].gate = 0.5f;
            p.lanes[1].hits = 4;
            p.lanes[1].length = 4;
            p.lanes[1].bpm = 90.0;
            juce::AudioBuffer<float> b(2, B);
            on1.clear();
            on2.clear();
            keysMin = 99;
            keysMax = 0;
            stray = 0;
            left = -1;
            back = -1;
            int was1 = 0, was2 = 0;
            const int total = (int)(3.5 * sr / B), release = (int)(3.0 * sr / B), half = (int)(1.6 * sr / B);
            for (int k = 0; k < total; ++k)
            {
                juce::MidiBuffer mb;
                if (k == 0)
                    for (int n : {48, 52, 55})
                        mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                if (k == release)
                    for (int n : {48, 52, 55})
                        mb.addEvent(juce::MidiMessage::noteOff(1, n), 0);
                if (offMidway && k == half)
                    p.lanes[0].mode = 0;
                e.process(b, mb, p);
                const double t0 = (double)k * B / sr;
                const int n1 = e.laneVoicesForTest(1, 0), n2 = e.laneVoicesForTest(2, 1);
                if (n1 > 0 && was1 == 0)
                    on1.push_back(t0);
                if (n2 > 0 && was2 == 0)
                    on2.push_back(t0);
                was1 = n1;
                was2 = n2;
                if (k > 2 && k < release)
                {
                    const int keys = e.laneVoicesForTest(0, 2) + e.laneVoicesForTest(0, 6);
                    keysMin = juce::jmin(keysMin, keys);
                    keysMax = juce::jmax(keysMax, keys);
                    // (the arpeggiators' stops never struck by the keys, the keys' stops never by them)
                    stray += e.laneVoicesForTest(0, 1) + e.laneVoicesForTest(1, 2) + e.laneVoicesForTest(2, 6);
                    if (!offMidway || k < half)
                        stray += e.laneVoicesForTest(0, 0);
                }
                if (offMidway && k == half + 4)
                    back = e.laneVoicesForTest(0, 0) * 10 + e.laneVoicesForTest(1, 0);
            }
            left = 0;
            for (int l = 0; l <= 3; ++l)
                for (int s2 = 0; s2 < kNumStops; ++s2)
                    left += e.laneVoicesForTest(l, s2);
        };
        auto near = [](const std::vector<double> &got, std::initializer_list<double> want)
        {
            if (got.size() != want.size())
                return false;
            size_t i = 0;
            for (double w : want)
                if (std::abs(got[i++] - w) > 0.02)
                    return false;
            return true;
        };
        auto times = [](const std::vector<double> &v)
        {
            juce::String s;
            for (double x : v)
                s << juce::String(x, 3) << " ";
            return s.trim();
        };
        std::vector<double> a1, a2, b1, b2;
        int kMin = 0, kMax = 0, stray = 0, left = 0, back = 0, kMin2 = 0, kMax2 = 0, stray2 = 0, left2 = 0, back2 = 0;
        laneRun(false, a1, a2, kMin, kMax, stray, left, back);
        laneRun(true, b1, b2, kMin2, kMax2, stray2, left2, back2);
        std::cout << "arpeggiators: 1 (3 of 8 eighths, 120 BPM) starts at " << times(a1) << " s; 2 (quarters, 90 BPM) at "
                  << times(a2) << " s; the keys' stops hold " << kMin << ".." << kMax << " pipes, stray " << stray
                  << ", left after the keys " << left << "; 1 off midway: keys / arpeggiator voices on its stop " << back2
                  << ", left " << left2 << std::endl;
        check(near(a1, {0.0, 0.75, 1.5, 2.0, 2.75}) && near(a2, {0.0, 2.0 / 3.0, 4.0 / 3.0, 2.0, 8.0 / 3.0}),
              "arpeggiators: two at once, each at its own tempo and rhythm (3 of 8 against quarters at 90 BPM)");
        check(kMin == 6 && kMax == 6 && stray == 0 && left == 0 && left2 == 0,
              "arpeggiators: each plays only its stops, the other stops hold the keys, nothing is left when they let go");
        check(back2 == 30 && stray2 == 0 && near(b2, {0.0, 2.0 / 3.0, 4.0 / 3.0, 2.0, 8.0 / 3.0}),
              "arpeggiators: one switched off gives its stop back to the keys held, the other runs on");
    }

    {
        // the harmony moves the pipes: how consonant two pipes are, and a sway at the beat each makes
        const float cFifth = OrganEngine::consonance(200.0f, 300.0f), cOct = OrganEngine::consonance(200.0f, 400.0f),
                    cEtFifth = OrganEngine::consonance(200.0f, 299.66f), cThird = OrganEngine::consonance(200.0f, 250.0f),
                    cEtThird = OrganEngine::consonance(400.0f, 503.97f), cSecond = OrganEngine::consonance(200.0f, 211.89f),
                    cTri = OrganEngine::consonance(200.0f, 282.84f);
        std::cout << "consonance: fifth " << cFifth << ", octave " << cOct << ", equal fifth " << cEtFifth << ", pure third "
                  << cThird << ", equal third " << cEtThird << ", minor second " << cSecond << ", tritone " << cTri << std::endl;
        check(cFifth > 0.9f && cOct > 0.9f && cEtFifth > 0.5f && cThird > 0.0f && cEtThird < 0.0f && cSecond < -0.3f &&
                  cTri < -0.3f,
              "consonance: pure simple intervals attract, rough ones repel (an equal third repels, a pure one attracts)");

        auto swayRange = [&](float amount, int stopKey)
        {
            OrganEngine e;
            e.prepare(sr, B);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            p.stopOn[0] = true;
            p.clickLevel = 0;
            p.beatSway = amount;
            juce::AudioBuffer<float> b(2, B);
            float lo = 1.0e9f, hi = -1.0e9f;
            const int total = (int)(3.0 * sr / B);
            for (int k = 0; k < total; ++k)
            {
                juce::MidiBuffer mb;
                if (k == 0)
                    for (int n : {48, 51}) // a minor third: it beats in the organ's meantone
                        mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                e.process(b, mb, p);
                if ((double)k * B / sr > 1.0)
                {
                    const float az = e.currentPosition(0, stopKey, p).az;
                    lo = juce::jmin(lo, az);
                    hi = juce::jmax(hi, az);
                }
            }
            return hi - lo;
        };
        const int k48b = keyIndexForMidi(48), k60b = keyIndexForMidi(60);
        const float still = swayRange(0.0f, k48b), sway = swayRange(1.0f, k48b), quiet = swayRange(1.0f, k60b);
        std::cout << "sway with the beating: a pipe of a minor third moves " << sway << " deg (off: " << still
                  << "), a silent pipe " << quiet << " deg" << std::endl;
        check(still < 0.01f && sway > 3.0f && quiet < 0.01f, "sway with the beating: a beating pipe sways, a silent one and "
                                                              "the switch off leave it still");
    }
    // a muted pipe is skipped: in turn, the first note would go to the Praestant - muted there, it
    // goes to the Gedackt
    std::array<uint64_t, kNumStops> m4{};
    spread(1, {48}, m4, 0, k48);
    check(((m4[0] >> k48) & 1) == 0 && ((m4[1] >> k48) & 1) == 1,
          "spread: muted pipes are skipped");
}

// the factory patch "148 Kalkant - Der Atem geht aus" on the engine: a Kalkant treads every four
// seconds (thump at the console), four stops, a big chord held. The tread must not click, and the
// held chord must run out of wind before every tread, whenever the chord starts.
static void testKalkantPatch(std::shared_ptr<const SampleLibrary> lib, const juce::File &outDir)
{
    const double sr = 48000.0;
    const int B = 512;
    auto patch = [](EngineParams &p)
    {
        p.stopOn = {};
        for (int s : {0, 1, 2, 7})
            p.stopOn[(size_t)s] = true;
        // (as the patch has them: with 0.8 / 3 s a middle triad lasted nearly the whole cycle and
        // a high one never ran out)
        p.live.bellows = 1.0f;
        p.live.bellowsSize = 2.2f;
        p.live.blower = 1;
        p.live.treadRate = 15.0f;
        p.live.treadNoise = 0.5f;
        p.windModel = 1;
        p.wind = 0.1f;
    };
    // the step at a tread (the thump starts in the block where the tread count changes): the
    // biggest jump from one sample to the next in the first 2 ms against the biggest jump inside
    // the thump afterwards (a thump at 40-80 Hz moves slowly; a click is one big step at once), and
    // the first samples' level against the thump's peak
    struct Onset
    {
        float stepRatio, firstRatio;
    };
    auto onsetAt = [&](const juce::AudioBuffer<float> &b, int at)
    {
        float onset = 0.0f, body = 1.0e-9f, first = 0.0f, peak = 1.0e-9f;
        for (int c = 0; c < b.getNumChannels(); ++c)
        {
            const float *x = b.getReadPointer(c);
            const int end = b.getNumSamples();
            for (int i = juce::jmax(1, at); i < juce::jmin(end, at + (int)(0.002 * sr)); ++i)
                onset = juce::jmax(onset, std::abs(x[i] - x[i - 1]));
            for (int i = at; i < juce::jmin(end, at + 4); ++i)
                first = juce::jmax(first, std::abs(x[i]));
            for (int i = at + (int)(0.004 * sr); i < juce::jmin(end, at + (int)(0.12 * sr)); ++i)
            {
                body = juce::jmax(body, std::abs(x[i] - x[i - 1]));
                peak = juce::jmax(peak, std::abs(x[i]));
            }
        }
        return Onset{onset / body, first / peak};
    };
    // 1) the tread alone (no keys, no wind noise): every thump starts without a click - at the
    //    patch's rate, and fast (the next tread while the last thump still sounds), at two block
    //    sizes
    for (const float rate : {15.0f, 120.0f})
        for (const int blk : {512, 64})
        {
            OrganEngine e;
            e.prepare(sr, blk);
            e.setLibrary(lib);
            EngineParams p;
            patch(p);
            p.wind = 0.0f;
            p.live.treadRate = rate;
            const int total = (int)((rate > 60.0f ? 6.0 : 42.0) * sr);
            juce::AudioBuffer<float> keep(2, total), b(2, blk);
            keep.clear();
            std::vector<int> treads;
            int lastCount = e.treadCount.load();
            for (int pos = 0; pos + blk <= total; pos += blk)
            {
                juce::MidiBuffer mb;
                b.clear();
                e.process(b, mb, p);
                for (int c = 0; c < 2; ++c)
                    keep.copyFrom(c, pos, b, c, 0, blk);
                if (e.treadCount.load() != lastCount)
                {
                    lastCount = e.treadCount.load();
                    treads.push_back(pos);
                }
            }
            float worstStep = 0.0f, worstFirst = 0.0f;
            for (int at : treads)
                if (at + (int)(0.12 * sr) < total)
                {
                    const auto o = onsetAt(keep, at);
                    worstStep = juce::jmax(worstStep, o.stepRatio);
                    worstFirst = juce::jmax(worstFirst, o.firstRatio);
                }
            std::cout << "Kalkant patch, tread alone (" << rate << "/min, block " << blk
                      << "): " << treads.size() << " treads, worst onset step / thump step "
                      << worstStep << ", worst first samples / thump peak " << worstFirst
                      << std::endl;
            // (at 120 /min the last thump and its room still sound when the next one starts: there
            // only the step counts)
            check(treads.size() >= 9 && worstStep < 1.2f && (rate > 60.0f || worstFirst < 0.05f),
                  "Kalkant: the tread's thump starts without a click (" + juce::String(rate) +
                      "/min, block " + juce::String(blk) + ")");
            if (rate < 60.0f && blk == 512)
                writeWav(outDir.getChildFile("83_kalkant_tritt.wav"), keep, sr);
        }
    // 2) a chord held - the big one and plain triads low, middle and high - started at different
    //    points of the Kalkant's cycle: the wind runs out before every tread (the pressure falls
    //    low) and comes back with it. With the thump off: the pipes come back without a click.
    {
        struct Chord
        {
            const char *name;
            std::vector<int> notes;
        };
        const Chord chords[]{{"big chord", {41, 53, 57, 60, 65, 69, 72}},
                             {"triad C3", {48, 52, 55}},
                             {"triad C4", {60, 64, 67}},
                             {"triad C5", {72, 76, 79}}};
        int fine = 0, runs = 0;
        float worstHigh = 0.0f, worstBack = 0.0f;
        bool heard = true;
        for (const auto &ch : chords)
            for (int k = 0; k < 4; ++k)
            {
                OrganEngine e;
                e.prepare(sr, B);
                e.setLibrary(lib);
                EngineParams p;
                patch(p);
                const bool quietTread = k == 1; // one run per chord without the thump
                if (quietTread)
                {
                    p.live.treadNoise = 0.0f;
                    p.wind = 0.0f; // (the pipes alone: the motor's hiss is no steady tone to compare an edge with)
                }
                const double pre = 1.0 * k; // silence before the chord: its place in the cycle
                const int total = (int)((pre + 13.0) * sr), start = (int)(pre * sr);
                juce::AudioBuffer<float> keep(2, total), b(2, B);
                keep.clear();
                std::vector<int> treads;
                std::vector<float> minP;
                float lowSince = 2.0f;
                std::vector<double> lasts; // how long the chord sounds after a tread until the pressure is half gone
                bool full = false;
                int lastCount = e.treadCount.load();
                for (int pos = 0; pos + B <= total; pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos <= start && start < pos + B)
                        for (int m : ch.notes)
                            mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), start - pos);
                    b.clear();
                    e.process(b, mb, p);
                    for (int c = 0; c < 2; ++c)
                        keep.copyFrom(c, pos, b, c, 0, B);
                    lowSince = juce::jmin(lowSince, e.bellowsNow.load());
                    if (!treads.empty() && e.bellowsNow.load() > 0.9f)
                        full = true;
                    if (full && e.bellowsNow.load() < 0.5f)
                    {
                        full = false;
                        lasts.push_back((pos - treads.back()) / sr);
                    }
                    if (e.treadCount.load() != lastCount)
                    {
                        lastCount = e.treadCount.load();
                        if (pos > start)
                        {
                            treads.push_back(pos);
                            // (the first tread after the chord began: the chord held only part of
                            // a cycle)
                            if (treads.size() > 1)
                                minP.push_back(lowSince);
                        }
                        lowSince = 2.0f;
                    }
                }
                // every full cycle the chord held: was the wind gone just before the tread?
                bool ok = minP.size() >= 2;
                float high = 0.0f;
                for (float m : minP)
                {
                    high = juce::jmax(high, m);
                    ok = ok && m < 0.1f;
                }
                // the pipes coming back with the wind: no sharper edge than while they sound
                // steadily (second difference: a click stands out of a pipe's tone)
                if (quietTread)
                    for (size_t t = 1; t < treads.size(); ++t)
                    {
                        const int at = treads[t];
                        int where = 0;
                        auto d2max = [&](int i0, int i1)
                        {
                            float m = 1.0e-9f;
                            for (int c = 0; c < 2; ++c)
                            {
                                const float *x = keep.getReadPointer(c);
                                for (int i = juce::jmax(2, i0); i < juce::jmin(total, i1); ++i)
                                {
                                    const float d = std::abs(x[i] - 2.0f * x[i - 1] + x[i - 2]);
                                    if (d > m)
                                    {
                                        m = d;
                                        where = i - i0;
                                    }
                                }
                            }
                            return m;
                        };
                        const float back = d2max(at, at + (int)(0.4 * sr));
                        const int backAt = where;
                        const float steady = d2max(at + (int)(0.5 * sr), at + (int)(1.0 * sr));
                        const float struck = d2max(start, start + (int)(0.4 * sr)); // (the chord's own beginning)
                        // (a pipe that speaks again is sharper for some 100 ms, rising and falling: a click is
                        // one 20 ms step standing out of the steps on both its sides)
                        auto lone = [&]
                        {
                            const int n = (int)(0.02 * sr);
                            float most = 0.0f;
                            for (int i = at; i < at + (int)(0.4 * sr); i += n / 2)
                                most = juce::jmax(most, d2max(i, i + n) / juce::jmax(1.0e-5f, d2max(i - n, i), d2max(i + n, i + 2 * n)));
                            return most;
                        };
                        const float alone = lone();
                        if (back >= 1.5f * steady)
                            worstBack = juce::jmax(worstBack, alone);
                        // the measure hears a click: a small step (a third of the chord's level) put into the return
                        const int hit = at + (int)(0.1 * sr);
                        const auto before = keep;
                        const float step = 0.3f * keep.getMagnitude(at, (int)(0.4 * sr));
                        for (int c = 0; c < 2; ++c)
                            for (int i = hit; i < juce::jmin(total, hit + (int)(0.005 * sr)); ++i)
                                keep.addSample(c, i, step * (1.0f - (float)(i - hit) / (float)(0.005 * sr)));
                        heard = heard && d2max(at, at + (int)(0.4 * sr)) >= 1.5f * steady && lone() >= 2.0f;
                        keep = before;
                        std::cout << "  (" << ch.name << ", tread " << t << ": pipes coming back, sharpest edge "
                                  << back << " at +" << backAt * 1000.0 / sr << " ms / steady " << steady
                                  << " / struck " << struck << ", stands out " << alone << " times)" << std::endl;
                    }
                worstHigh = juce::jmax(worstHigh, high);
                fine += ok ? 1 : 0;
                ++runs;
                std::cout << "Kalkant patch, " << ch.name << " after " << pre << " s: "
                          << treads.size() << " treads, lowest pressure before each:";
                for (float m : minP)
                    std::cout << " " << m;
                std::cout << "; the wind lasts (s):";
                for (double l : lasts)
                    std::cout << " " << l;
                std::cout << std::endl;
                if (quietTread)
                    writeWav(outDir.getChildFile(juce::String("84_kalkant_still_") + juce::String(ch.name).replaceCharacter(' ', '_') + ".wav"), keep, sr);
                if (k == 0)
                    writeWav(outDir.getChildFile(juce::String("84_kalkant_") +
                                                 juce::String(ch.name).replaceCharacter(' ', '_') +
                                                 ".wav"),
                             keep, sr);
            }
        std::cout << "Kalkant patch: the wind ran out before every tread in " << fine << " of "
                  << runs << " runs (highest low " << worstHigh
                  << "); pipes coming back, an edge sharper than the tone stands out " << worstBack << " times" << std::endl;
        check(fine == runs, "Kalkant: a held chord runs out of wind before every tread");
        check(worstBack < 2.0f, "Kalkant: the pipes come back with the tread without a click");
        check(heard, "Kalkant: (the measure hears a click put into the return)");
    }
}

static void testHeldPipeTuning()
{
    constexpr double sampleRate = 48000.0;
    constexpr double measuredHz = 240.0;
    constexpr int midi = 60;
    const int key = keyIndexForMidi(midi);
    auto library = std::make_shared<SampleLibrary>();
    auto sample = std::make_shared<Sample>();
    sample->sampleRate = sampleRate;
    sample->data.resize(96000);
    for (std::size_t i = 0; i < sample->data.size(); ++i)
        sample->data[i] = static_cast<float>(0.5 * std::sin(2.0 * std::acos(-1.0) * measuredHz *
                                                            static_cast<double>(i) / sampleRate));

    auto &pipe = library->pipes[0][static_cast<std::size_t>(key)];
    pipe.valid = true;
    pipe.sample = sample;
    pipe.midi = midi;
    pipe.nominalHz = meantoneHz(midi);
    pipe.calibrationRatio = pipe.nominalHz / measuredHz;
    pipe.release = 72000;
    pipe.loopStart = 4800;
    pipe.loopEnd = 48000;
    for (const int neighbour : {36, 38, 81})
    {
        auto &adjacent = library->pipes[0][static_cast<std::size_t>(keyIndexForMidi(neighbour))];
        adjacent = pipe;
        adjacent.midi = neighbour;
        adjacent.nominalHz = meantoneHz(neighbour);
        adjacent.calibrationRatio = adjacent.nominalHz / measuredHz;
    }

    OrganEngine engine;
    engine.prepare(sampleRate, 512);
    engine.setLibrary(library);
    EngineParams params;
    params.stopOn[0] = true;
    params.correctSamplePitch = true;
    params.doppler = 0.0f;
    params.pitchCents = effectiveStimmtonCents(kStimmton440Detent);
    params.tuning = makeKeyTuning(6);
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midiEvents;
    midiEvents.addEvent(juce::MidiMessage::noteOn(1, midi, static_cast<juce::uint8>(100)), 0);

    auto renderPitch = [&]()
    {
        double first = 0.0, last = 0.0;
        int crossings = 0;
        float previous = 0.0f;
        for (int block = 0; block < 80; ++block)
        {
            engine.process(audio, midiEvents, params);
            midiEvents.clear();
            for (int i = 0; i < audio.getNumSamples(); ++i)
            {
                const float current = audio.getSample(0, i);
                if (block >= 8 && previous < 0.0f && current >= 0.0f)
                {
                    last = static_cast<double>(block * 512 + i - 1) -
                           previous / static_cast<double>(current - previous);
                    if (crossings++ == 0)
                        first = last;
                }
                previous = current;
            }
        }
        return crossings > 1 ? sampleRate * (crossings - 1) / (last - first) : 0.0;
    };

    check(std::abs(renderPitch() - 440.0 * std::exp2(-9.0 / 12.0)) < 0.02,
          "calibrated pipe follows the 12-EDO target");
    params.tuning = makeKeyTuning(14);
    check(params.tuning.source[static_cast<std::size_t>(key)] != key,
          "31-EDO changes the preferred source pipe");
    check(std::abs(renderPitch() - 440.0 * std::exp2(-9.0 / 31.0)) < 0.02,
          "held pipe follows the 31-EDO target across a source mapping change");

    engine.setLibrary(library);
    params.correctSamplePitch = false;
    params.tuning = makeKeyTuning(0);
    params.pitchCents = 0.0;
    midiEvents.addEvent(juce::MidiMessage::noteOn(2, 37, static_cast<juce::uint8>(100)), 0);
    check(renderPitch() <= 0.0, "recorded tuning leaves the short-octave C-sharp silent");

    params.correctSamplePitch = true;
    params.tuning = makeKeyTuning(6);
    params.pitchCents = effectiveStimmtonCents(kStimmton440Detent);
    midiEvents.addEvent(juce::MidiMessage::noteOn(2, 37, static_cast<juce::uint8>(100)), 0);
    check(std::abs(renderPitch() - 440.0 * std::exp2(-32.0 / 12.0)) < 0.02,
          "retuned short-octave C-sharp uses a neighbouring pipe at the target pitch");

    params.tuning = makeKeyTuning(5); // Pythagorean
    const double stimmton = effectiveStimmtonCents(kStimmton440Detent);
    const double pythagoreanHz =
        keyboardTuningHz(params.tuning, midi) * std::exp2(stimmton / 1200.0);
    NoteTable mts;
    mts.mapped[static_cast<std::size_t>(midi)] = 1;
    mts.hz[static_cast<std::size_t>(midi)] = static_cast<float>(pythagoreanHz);
    engine.setLibrary(library);
    params.notes = &mts;
    params.notesContinuous = false;
    params.pitchCents = 0.0;
    midiEvents.addEvent(juce::MidiMessage::noteOn(1, midi, static_cast<juce::uint8>(100)), 0);
    check(std::abs(renderPitch() - pythagoreanHz) < 0.02,
          "MTS renders the Pythagorean target at A440");
    params.notes = nullptr;
    params.pitchCents = stimmton;
    check(std::abs(renderPitch() - pythagoreanHz) < 0.02,
          "held MTS note keeps its pitch when switching to Pythagorean A440");
    params.notes = &mts;
    params.pitchCents = 0.0;
    check(std::abs(renderPitch() - pythagoreanHz) < 0.02,
          "held Pythagorean note keeps its pitch when switching back to MTS");
    midiEvents.addEvent(juce::MidiMessage::allSoundOff(1), 0);
    engine.process(audio, midiEvents, params);
    midiEvents.clear();
    params.notes = nullptr;
    params.notesContinuous = true;
    params.pitchCents = stimmton;

    for (const int note : {kExtendedLowestMidiNote, kExtendedHighestMidiNote})
    {
        engine.setLibrary(library);
        params.extendedRange = false;
        midiEvents.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100)), 0);
        check(renderPitch() <= 0.0, "standard range leaves MIDI " + juce::String(note) + " silent");
        params.extendedRange = true;
        midiEvents.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100)), 0);
        const double target =
            keyboardTuningHz(params.tuning, note) * std::exp2(params.pitchCents / 1200.0);
        check(std::abs(renderPitch() - target) < 0.02,
              "extended range renders MIDI " + juce::String(note) + " at its target pitch");
        midiEvents.addEvent(juce::MidiMessage::allSoundOff(1), 0);
        engine.process(audio, midiEvents, params);
        midiEvents.clear();
    }
}

/** The step tunings over all 128 MIDI notes, and "Gleiten ueber Pfeifen": a bent MPE note blends from pipe to
    pipe (two at a time, faded by its place between them), without a gap and ending on the pipe of its pitch */
static void testGlideAndRange()
{
    std::cout << "glide over the pipes, step tunings over all notes" << std::endl;
    constexpr double sampleRate = 48000.0;
    constexpr double measuredHz = 240.0;
    auto library = std::make_shared<SampleLibrary>();
    auto sample = std::make_shared<Sample>();
    sample->sampleRate = sampleRate;
    sample->data.resize(96000);
    for (std::size_t i = 0; i < sample->data.size(); ++i)
        sample->data[i] = static_cast<float>(0.5 * std::sin(2.0 * std::acos(-1.0) * measuredHz *
                                                            static_cast<double>(i) / sampleRate));
    for (int k = 0; k < kNumKeys; ++k)
    {
        auto &pipe = library->pipes[0][static_cast<std::size_t>(k)];
        pipe.valid = true;
        pipe.sample = sample;
        pipe.midi = kPhysKeys[static_cast<std::size_t>(k)];
        pipe.nominalHz = meantoneHz(pipe.midi);
        pipe.calibrationRatio = pipe.nominalHz / measuredHz;
        pipe.release = 72000;
        pipe.loopStart = 4800;
        pipe.loopEnd = 48000;
    }
    OrganEngine engine;
    engine.prepare(sampleRate, 512);
    engine.setLibrary(library);
    EngineParams params;
    params.stopOn[0] = true;
    params.correctSamplePitch = true;
    params.doppler = 0.0f;
    params.pitchCents = effectiveStimmtonCents(kStimmton440Detent);
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midiEvents;
    auto pitchOf = [&](int blocks, double *rmsMin = nullptr, std::function<void(int)> each = nullptr)
    {
        double first = 0.0, last = 0.0, lowest = 1e9;
        int crossings = 0;
        float previous = 0.0f;
        for (int block = 0; block < blocks; ++block)
        {
            if (each)
                each(block);
            engine.process(audio, midiEvents, params);
            midiEvents.clear();
            double e = 0.0;
            for (int i = 0; i < audio.getNumSamples(); ++i)
            {
                const float current = audio.getSample(0, i);
                // (the level of both channels: the pipes stand alternately left and right, so a glide
                // travels from side to side)
                e += (double)current * current + (double)audio.getSample(1, i) * audio.getSample(1, i);
                if (block >= blocks - 30 && previous < 0.0f && current >= 0.0f)
                {
                    last = static_cast<double>(block * 512 + i - 1) - previous / static_cast<double>(current - previous);
                    if (crossings++ == 0)
                        first = last;
                }
                previous = current;
            }
            if (block >= 8)
                lowest = juce::jmin(lowest, std::sqrt(e / audio.getNumSamples()));
        }
        if (rmsMin != nullptr)
            *rmsMin = lowest;
        return crossings > 1 ? sampleRate * (crossings - 1) / (last - first) : 0.0;
    };
    auto silence = [&]
    {
        midiEvents.addEvent(juce::MidiMessage::allSoundOff(1), 0);
        midiEvents.addEvent(juce::MidiMessage::allSoundOff(2), 0);
        for (int i = 0; i < 40; ++i)
        {
            engine.process(audio, midiEvents, params);
            midiEvents.clear();
        }
    };

    // ---- 31-EDO (every key a step): the whole MIDI range sounds, beyond the compass from the outermost pipes
    params.tuning = makeKeyTuning(14);
    bool all = true;
    juce::String got;
    for (const int note : {0, 10, 24, 108, 120, 127})
    {
        midiEvents.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100)), 0);
        const double target = keyboardTuningHz(params.tuning, note) * std::exp2(params.pitchCents / 1200.0);
        const double hz = pitchOf(80);
        got << note << ": " << juce::String(hz, 2) << " / " << juce::String(target, 2) << "  ";
        all = all && std::abs(hz - target) < 0.05 * target / 100.0 + 0.05;
        silence();
    }
    std::cout << "  31-EDO " << got << std::endl;
    check(all, "31-EDO: MIDI 0, 10, 24, 108, 120 and 127 sound at their step pitches (A1 .. f''')");
    params.tuning = makeKeyTuning(6);
    midiEvents.addEvent(juce::MidiMessage::noteOn(1, 24, static_cast<juce::uint8>(100)), 0);
    check(pitchOf(60) <= 0.0, "12-EDO (a twelve-note tuning) keeps its compass: MIDI 24 silent");
    silence();

    // ---- a note bent by MPE from c' up a fifth (to g'), slowly
    params.mpe = true;
    params.mpeBendRange = 48.0f;
    const int id = 1 * 128 + 60; // channel 2, note 60
    const int keyC = keyIndexForMidi(60), keyG = keyIndexForMidi(67);
    for (const bool glide : {true, false})
    {
        params.mpeGlide = glide;
        midiEvents.addEvent(juce::MidiMessage::pitchWheel(2, 8192), 0);
        midiEvents.addEvent(juce::MidiMessage::noteOn(2, 60, static_cast<juce::uint8>(100)), 0);
        double steadyRms = 0.0;
        pitchOf(30, &steadyRms);
        int most = 0, keysSeen = 0;
        bool twoMidway = false;
        bool noAttack = true; // (every pipe the note passes is read inside its sustain: none starts from its attack)
        std::array<bool, kNumKeys> seen{};
        double glideRms = 0.0;
        pitchOf(
            70, &glideRms,
            [&](int block)
            {
                const int steps = juce::jmin(60, block);
                const int v = 8192 + juce::roundToInt(8191.0 * 7.0 / 48.0 * steps / 60.0);
                midiEvents.addEvent(juce::MidiMessage::pitchWheel(2, v), 0);
                int keys[8]{};
                const int n = engine.heldVoicesOfNote(id, keys, 8);
                most = juce::jmax(most, n);
                twoMidway = twoMidway || n == 2;
                for (int i = 0; i < juce::jmin(n, 8); ++i)
                {
                    seen[(size_t)keys[i]] = true;
                    noAttack = noAttack && engine.posOfVoiceForTest(id, keys[i]) >= 4800.0; // (loopStart)
                }
            });
        for (auto b : seen)
            keysSeen += b ? 1 : 0;
        const double hz = pitchOf(60);
        int keys[8]{};
        const int n = engine.heldVoicesOfNote(id, keys, 8);
        // (the 14-bit wheel lands a little above the fifth: 1195 / 8191 of 48 semitones)
        const double target = 440.0 * std::exp2((-9.0 + 48.0 * juce::roundToInt(8191.0 * 7.0 / 48.0) / 8191.0) / 12.0);
        // the two pipes around that pitch (the organ's pipes are in meantone at a' = 444.5 Hz)
        int below = -1, above = -1;
        for (int k = 0; k < kNumKeys; ++k)
        {
            const double h = meantoneHz(kPhysKeys[(size_t)k]);
            if (h <= target && (below < 0 || h > meantoneHz(kPhysKeys[(size_t)below])))
                below = k;
            if (h > target && (above < 0 || h < meantoneHz(kPhysKeys[(size_t)above])))
                above = k;
        }
        const bool endsAround = n >= 1 && n <= 2 && (keys[0] == below || keys[0] == above) &&
                                (n < 2 || keys[1] == below || keys[1] == above);
        std::cout << "  glide " << (glide ? "on" : "off") << ": " << juce::String(hz, 2) << " Hz (" << target
                  << "), pipes passed " << keysSeen << ", at most " << most << " at once, at the end " << n
                  << " on key " << keys[0] << " (g' = " << keyG << "), quietest block " << glideRms << " of "
                  << steadyRms << std::endl;
        if (glide)
        {
            check(std::abs(hz - target) < 0.05 && endsAround && most <= 2 && twoMidway && keysSeen >= 5,
                  "glide over the pipes: c' bent a fifth up passes the pipes in between two at a time and ends on "
                  "the pipes around g' (" + juce::String(below) + ", " + juce::String(above) + "), at g'");
            check(glideRms > 0.6 * steadyRms, "glide over the pipes: no gap while the pipes take over");
            check(noAttack, "glide over the pipes: crossing the organ's keys strikes no pipe anew (all read inside "
                            "their sustain)");
        }
        else
            check(std::abs(hz - target) < 0.05 && n == 1 && keys[0] == keyC && keysSeen == 1,
                  "glide off: the c' pipe is bent to g' and stays the only one (as before)");
        midiEvents.addEvent(juce::MidiMessage::noteOff(2, 60), 0);
        pitchOf(20);
        check(engine.heldVoicesOfNote(id) == 0, juce::String("the note lets go of all its pipes (glide ") +
                                                    (glide ? "on)" : "off)"));
        silence();
    }
}

/** "Tiefe": the distance cues made stronger (Tiefe betonen, Nahbass, Nah trocken) */
static void testDepth(std::shared_ptr<const SampleLibrary> lib)
{
    std::cout << "depth (Tiefe)" << std::endl;
    const double fsr = 48000.0;
    constexpr int B = 512;
    int keyA = -1;
    for (int k = 0; k < kNumKeys; ++k)
        if (kPhysKeys[(size_t)k] == 69)
            keyA = k;
    auto run = [&](std::function<void(EngineParams &)> setup, double secs, double offAt, const juce::String &,
                   int ch, OrganEngine *keep)
    {
        OrganEngine &e = *keep;
        e.prepare(fsr, B);
        e.setLibrary(lib);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[0] = true;
        p.clickLevel = 0;
        p.releaseClick = 0;
        p.wind = 0;
        p.stopPull = 0;
        p.outputMode = ch == 4 ? 1 : (ch == 2 ? 0 : 3);
        setup(p);
        if (p.room.on)
            e.setTailIR(TailIR::build(p.room, p.air, p.outputMode, fsr, 1));
        juce::AudioBuffer<float> b(ch, B), all(ch, (int)(fsr * secs));
        for (int pos = 0; pos < all.getNumSamples(); pos += B)
        {
            juce::MidiBuffer mb;
            if (pos == 0)
                mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)110), 0);
            if (offAt > 0 && pos == ((int)(offAt * fsr) / B) * B)
                mb.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
            e.process(b, mb, p);
            for (int c = 0; c < ch; ++c)
                all.copyFrom(c, pos, b, c, 0, juce::jmin(B, all.getNumSamples() - pos));
        }
        return all;
    };
    auto en = [&](const juce::AudioBuffer<float> &a, int c, double t0, double t1)
    {
        double sum = 0.0;
        const int i0 = juce::jlimit(0, a.getNumSamples(), (int)(t0 * fsr)),
                  i1 = juce::jlimit(0, a.getNumSamples(), (int)(t1 * fsr));
        const float *x = a.getReadPointer(c);
        for (int i = i0; i < i1; ++i)
            sum += (double)x[i] * x[i];
        return sum;
    };
    auto dB = [](double a, double b) { return 10.0 * std::log10((a + 1.0e-30) / (b + 1.0e-30)); };
    // 0) "Tiefe": the distance cues made stronger
    {
        auto at = [&](OrganEngine &e, float dist)
        {
            e.baseAz[0][(size_t)keyA] = 0.0f;
            e.baseEl[0][(size_t)keyA] = 0.0f;
            e.baseDist[0][(size_t)keyA] = dist;
        };
            auto dryAt = [&](float dist, std::function<void(EngineParams &)> more)
        {
            OrganEngine e;
            at(e, dist);
            return run([&](EngineParams &p) { p.room.on = false; more(p); }, 1.0, -1, "", 4, &e);
        };
        auto none = [](EngineParams &) {};
        auto emph = [](EngineParams &p) { p.depthEmph = 1.0f; };
        const double plain = dB(en(dryAt(12.0f, none), 0, 0.3, 1.0), en(dryAt(2.0f, none), 0, 0.3, 1.0)),
                     strong = dB(en(dryAt(12.0f, emph), 0, 0.3, 1.0), en(dryAt(2.0f, emph), 0, 0.3, 1.0));
        std::cout << "tiefe: 12 m against 2 m " << plain << " dB, emphasised " << strong << " dB" << std::endl;
        check(strong < plain - 3.0, "tiefe: 'Tiefe betonen' lets far pipes fall off faster");
        auto bass = [](EngineParams &p) { p.nearBass = 1.0f; };
        // (the A4 pipe is nearly a pure 440 Hz tone: its level rises with the shelf, about +4 dB there;
    //  at 4 m nothing changes)
    auto lowBand = [&](const juce::AudioBuffer<float> &a)
    {
        juce::IIRFilter lo;
        lo.setCoefficients(juce::IIRCoefficients::makeLowPass(fsr, 600.0));
        double e = 0;
        for (int i = (int)(0.3 * fsr); i < a.getNumSamples(); ++i)
        {
            const double y = lo.processSingleSampleRaw(a.getSample(0, i));
            e += y * y;
        }
        return e;
    };
    const double nearGain = dB(lowBand(dryAt(0.6f, bass)), lowBand(dryAt(0.6f, none))),
                 farGain = dB(lowBand(dryAt(4.0f, bass)), lowBand(dryAt(4.0f, none)));
    std::cout << "tiefe: Nahbass, 440 Hz and below: at 0.6 m " << nearGain << " dB, at 4 m " << farGain << " dB" << std::endl;
    check(nearGain > 3.0 && std::abs(farGain) < 1e-9, "tiefe: 'Nahbass' lifts the bass of near pipes only");
        auto roomAt = [&](float dist, float nearDry)
        {
            OrganEngine e;
            at(e, dist);
            return run(
                [&](EngineParams &p)
                {
                    p.room.on = true;
                    p.nearDry = nearDry;
                },
                2.0, 0.5, "", 4, &e);
        };
        const auto wet0 = roomAt(0.6f, 0.0f), wet1 = roomAt(0.6f, 1.0f);
        const double tail = dB(en(wet1, 0, 0.7, 1.6), en(wet0, 0, 0.7, 1.6));
        std::cout << "tiefe: the room's tail of a pipe at 0.6 m with 'Nah trocken' " << tail << " dB" << std::endl;
        check(tail < -6.0, "tiefe: 'Nah trocken' takes the room from near pipes");
    }
}

// ---------------------------------------------------------------------------
// the Philips Pavilion (a built-in room model): closed, the right size, as dry as published
// ---------------------------------------------------------------------------
static void testPavilion(std::shared_ptr<const SampleLibrary> lib)
{
    std::cout << "Philips Pavilion" << std::endl;
    const int idx = builtInRoomIndex("rysum_philips_pavillon.obj");
    check(idx >= 0, "pavilion: among the built-in rooms");
    if (idx < 0)
        return;
    const auto &room = builtInRooms()[(size_t)idx];
    float size[3];
    auto v = builtInRoomTriangles(idx, size);
    const int nt = (int)(v.size() / 9);
    std::cout << "  " << nt << " triangles, " << size[0] << " x " << size[1] << " x " << size[2] << " m" << std::endl;
    // (the model of the real shells: about 38 x 29 m, its highest spike 19.9 m - published: 20 m)
    check(nt > 5000 && nt < 25000 && size[0] > 37.0f && size[0] < 39.0f && size[1] > 28.5f && size[1] < 30.0f &&
              size[2] > 19.5f && size[2] < 20.3f,
          "pavilion: about 38 x 29 m, the highest spike 19.9 m");
    auto m = MeshAcoustics::build(v.data(), nt, {size[0], size[1], size[2]}, 1);
    check(m != nullptr, "pavilion: the rays' model builds");
    if (m == nullptr)
        return;
    // the three spike tips: straight down from just above each, the shell is met close under it
    {
        const float tips[3][3]{{3.48f, 0.81f, 19.91f}, {37.65f, 4.46f, 17.65f}, {11.46f, 29.09f, 13.13f}};
        int ok = 0;
        juce::String heights;
        for (const auto &tp : tips)
        {
            float t = 0.0f;
            const bool hit = m->cast({tp[0], tp[1], tp[2] + 1.0f}, {0.0f, 0.0f, -1.0f}, 3.0f, t) >= 0;
            heights << juce::String(tp[2] + 1.0f - t, 1) << " ";
            ok += hit && t < 1.3f ? 1 : 0;
        }
        check(ok == 3, "pavilion: its spikes reach " + heights + "m");
    }
    // closed (nearly) all round: from the listening place the rays meet the shell, the place is free
    const Vec3f L{room.listenX * size[0], room.listenY * size[1], 1.6f};
    int escaped = 0;
    XorShift rng(77);
    for (int k = 0; k < 2000; ++k)
    {
        const float z = rng.bi(), ph = juce::MathConstants<float>::twoPi * rng.uni(),
                    s = std::sqrt(juce::jmax(0.0f, 1.0f - z * z));
        float t;
        escaped += m->cast(L, {s * std::cos(ph), s * std::sin(ph), z}, 200.0f, t) < 0 ? 1 : 0;
    }
    check(escaped < 40 && !m->insideSolid(L),
          "pavilion: closed (" + juce::String(escaped) + " of 2000 rays from the listening place get out), the listener stands free");
    // the inside: from the listening place, cell by cell (0.5 m) wherever one sees the next cell at ear
    // height; its floor, and its volume up to the shell above each cell
    constexpr float kCell = 0.5f;
    const int nx = (int)(size[0] / kCell), ny = (int)(size[1] / kCell);
    std::vector<uint8_t> seen((size_t)(nx * ny), 0);
    std::vector<int> todo{(int)(L.y / kCell) * nx + (int)(L.x / kCell)};
    seen[(size_t)todo[0]] = 1;
    int atEdge = 0;
    double floorIn = 0.0, V = 0.0;
    while (!todo.empty())
    {
        const int c = todo.back();
        todo.pop_back();
        const int ix = c % nx, iy = c / nx;
        const Vec3f p{(ix + 0.5f) * kCell, (iy + 0.5f) * kCell, 1.6f};
        float up = 0.0f;
        if (m->cast({p.x, p.y, 0.05f}, {0.0f, 0.0f, 1.0f}, 30.0f, up) >= 0)
        {
            floorIn += kCell * kCell;
            V += (up + 0.05f) * kCell * kCell;
        }
        if (ix == 0 || iy == 0 || ix == nx - 1 || iy == ny - 1)
            ++atEdge;
        for (auto [dx, dy] : {std::pair<int, int>{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
        {
            const int jx = ix + dx, jy = iy + dy;
            if (jx < 0 || jy < 0 || jx >= nx || jy >= ny || seen[(size_t)(jy * nx + jx)] != 0)
                continue;
            const Vec3f q{(jx + 0.5f) * kCell, (jy + 0.5f) * kCell, 1.6f};
            if (m->blocked(p, q))
                continue;
            seen[(size_t)(jy * nx + jx)] = 1;
            todo.push_back(jy * nx + jx);
        }
    }
    // the surfaces: the shell is a thin solid (two sheets), so half of it faces the inside
    double shellSteep = 0.0, shellLevel = 0.0;
    for (const auto &tr : m->tris)
    {
        const double ar = 0.5 * std::sqrt((double)((tr.e1.y * tr.e2.z - tr.e1.z * tr.e2.y) * (tr.e1.y * tr.e2.z - tr.e1.z * tr.e2.y) +
                                                   (tr.e1.z * tr.e2.x - tr.e1.x * tr.e2.z) * (tr.e1.z * tr.e2.x - tr.e1.x * tr.e2.z) +
                                                   (tr.e1.x * tr.e2.y - tr.e1.y * tr.e2.x) * (tr.e1.x * tr.e2.y - tr.e1.y * tr.e2.x)));
        if (tr.kind == MeshAcoustics::floor && tr.a.z < 0.01f && std::abs(tr.n.z) > 0.99f && ar > 100.0)
            continue; // (the floor under all of it)
        (tr.kind == MeshAcoustics::wall ? shellSteep : shellLevel) += 0.5 * ar;
    }
    std::cout << "  inside: " << juce::roundToInt(floorIn) << " m2 of floor (" << atEdge << " cells at the model's edge: "
              << (atEdge > 0 ? "a way out" : "closed") << "), " << juce::roundToInt(V) << " m3; the shell facing it "
              << juce::roundToInt(shellSteep) << " m2 steep, " << juce::roundToInt(shellLevel) << " m2 level" << std::endl;
    check(floorIn > 300.0 && floorIn < 1000.0 && V > 2000.0 && V < 7000.0, "pavilion: an inside of a few thousand m3");
    // the reverb traced through the shells with the room's own lining, against Eyring for the same
    // surfaces and the 0.7 s of the reconstruction
    RoomParams r;
    r.on = true;
    r.width = size[0];
    r.length = size[1];
    r.height = size[2];
    r.listenerX = room.listenX;
    r.listenerY = room.listenY;
    r.absWalls = room.absWalls;
    r.absFloor = room.absFloor;
    r.highDamp = room.highDamp;
    r.scatter = room.scatter;
    const float air = 0.5f;
    const auto traced = traceMesh(*m, r, air, 1500, 1234u);
    const double S = floorIn + shellSteep + shellLevel;
    const double A = room.absFloor * (floorIn + shellLevel) + room.absWalls * shellSteep;
    const double am = A / juce::jmax(1.0, S);
    const double eyr = 0.161 * V / (-S * std::log(1.0 - am) + 4.0 * airLow() * V);
    std::cout << "  mean absorption " << am << ": Eyring " << eyr << " s, traced " << traced.rtLow << " s (highs "
              << traced.rtHigh << " s)" << std::endl;
    check(traced.valid && traced.rtLow > 0.55f && traced.rtLow < 0.9f && traced.rtHigh < traced.rtLow &&
              std::abs(traced.rtLow - eyr) < 0.35 * eyr,
          "pavilion: reverberation time near the 0.7 s of the reconstruction, close to Eyring");
    // the same Saal without the model (the shoebox around it) rings far longer: the shells matter
    const auto bare = traceRoom(r, air, 1500, 1234u);
    check(bare.rtLow > 1.2f * traced.rtLow, "pavilion: the shoebox around it alone rings longer (" +
                                                juce::String(bare.rtLow, 2) + " s)");
    // heard: a note through the engine with the model's response - the decay after the note follows it
    const double sr = 48000.0;
    const int B = 256;
    auto ir = TailIR::build(r, air, 0, sr, 1, m.get(), 1.0f);
    check(std::abs(ir->rtLow - traced.rtLow) < 0.05f * traced.rtLow, "pavilion: the late reverb is built from the model");
    OrganEngine e;
    e.prepare(sr, B);
    e.setLibrary(lib);
    EngineParams p;
    p.stopOn = {};
    p.stopOn[0] = true;
    p.clickLevel = 0;
    p.releaseClick = 0;
    p.wind = 0;
    p.stopPull = 0;
    p.room = r;
    p.air = air;
    e.setMesh(m);
    e.setTailIR(ir, 0);
    juce::AudioBuffer<float> b(2, B);
    std::vector<double> env;
    const int offAt = (int)(1.5 * sr / B);
    for (int k = 0; k < (int)(4.0 * sr / B); ++k)
    {
        juce::MidiBuffer mb;
        if (k == 2)
            mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
        if (k == offAt)
            mb.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        e.process(b, mb, p);
        if (k >= offAt)
            env.push_back(b.getRMSLevel(0, 0, B) * b.getRMSLevel(0, 0, B) + b.getRMSLevel(1, 0, B) * b.getRMSLevel(1, 0, B));
    }
    // backward integration from the note's end; the slope from -10 to -30 dB
    std::vector<double> sch(env.size(), 0.0);
    double acc = 0.0;
    for (size_t i = env.size(); i-- > 0;)
        sch[i] = (acc += env[i]);
    auto when = [&](double db)
    {
        for (size_t i = 0; i < sch.size(); ++i)
            if (10.0 * std::log10(sch[i] / sch[0] + 1e-30) < db)
                return (double)i * B / sr;
        return 1e9;
    };
    const double heardRt = 3.0 * (when(-30.0) - when(-10.0));
    std::cout << "  after the note: the decay heard " << heardRt << " s (the response " << ir->rtLow << " s)"
              << std::endl;
    check(heardRt > 0.4 && heardRt < 1.3, "pavilion: heard through the engine, the sound dies away as dry as it was");
}

// ---------------------------------------------------------------------------------------------
// Hex-Tastatur: the layout maths and the controller messages, byte for byte against the protocols'
// sources (Lumatone Editor: LumatoneFirmwareDefinitions.h / TerpstraMidiDriver.cpp; LinnStrument
// firmware: ls_midi.ino, linnstrument-firmware.ino; Hexatone for the layout and the Lumatone's keys)
// ---------------------------------------------------------------------------------------------
static void testHexboard()
{
    using namespace rysum::hex;
    std::cout << "Hex-Tastatur (layout, Lumatone, LinnStrument)" << std::endl;
    // ---- Lumatone SysEx
    check(lumatoneKeyFunction(3, 26, 60, 1) ==
              Bytes{0xF0, 0x00, 0x21, 0x50, 0x03, 0x00, 0x1A, 0x3C, 0x00, 0x01, 0xF7},
          "Lumatone CMD 00h: F0 00 21 50 board 00 key note channel-1 type F7");
    check(lumatoneKeyFunction(1, 0, 127, 16) ==
              Bytes{0xF0, 0x00, 0x21, 0x50, 0x01, 0x00, 0x00, 0x7F, 0x0F, 0x01, 0xF7},
          "Lumatone CMD 00h: channel 16 is 0x0F, note 127");
    check(lumatoneKeyFunction(2, 5, 0, 1, lumaDisabledDefault)[9] == 0x00, "Lumatone key type 0 = disabled");
    check(lumatoneKeyColour(5, 55, Rgb{0xDE, 0x8E, 0x84}) ==
              Bytes{0xF0, 0x00, 0x21, 0x50, 0x05, 0x01, 0x37, 0x0D, 0x0E, 0x08, 0x0E, 0x08, 0x04, 0xF7},
          "Lumatone CMD 01h: 8-bit colours as high / low nibbles");
    {
        const uint8_t ack[]{0x00, 0x21, 0x50, 0x03, 0x01, 0x01};
        LumaAnswer a;
        check(parseLumatoneAnswer(ack, 6, a) && a.board == 3 && a.cmd == 1 && a.status == kLumaAck,
              "Lumatone answer: board, command, ACK");
        const uint8_t other[]{0x00, 0x20, 0x29, 0x03, 0x01, 0x01};
        check(!parseLumatoneAnswer(other, 6, a), "Lumatone answer: another maker's SysEx is not one");
    }
    // ---- Lumatone keys on the grid (Hexatone's neighbours of key 26)
    {
        auto rel = [](int key)
        {
            const auto c = lumatoneCoords(3, key);
            return juce::String(c[0]) + "," + juce::String(c[1]);
        };
        check(rel(26) == "0,0" && rel(25) == "-1,0" && rel(27) == "1,0" && rel(20) == "0,-1" && rel(21) == "1,-1" &&
                  rel(32) == "-1,1" && rel(33) == "0,1",
              "Lumatone: key 26 of board 3 is the centre, its six neighbours around it");
        std::set<std::pair<int, int>> seen;
        for (int b = 1; b <= kLumaBoards; ++b)
            for (int k = 0; k < kLumaKeys; ++k)
            {
                const auto c = lumatoneCoords(b, k);
                seen.insert({c[0], c[1]});
            }
        check(seen.size() == 280, "Lumatone: 280 keys on 280 different hexes");
        const auto b2 = lumatoneCoords(2, 26), b4 = lumatoneCoords(4, 26);
        check(b2[0] == -5 && b2[1] == -2 && b4[0] == 5 && b4[1] == 2, "Lumatone: boards (5, 2) apart");
    }
    // ---- LinnStrument
    {
        const auto uf = linnUserFirmware(true);
        const std::vector<Msg3> want{{0xB0, 99, 1}, {0xB0, 98, 117}, {0xB0, 6, 0},
                                     {0xB0, 38, 1}, {0xB0, 101, 127}, {0xB0, 100, 127}};
        check(uf == want, "LinnStrument NRPN 245 = 1: CC 99 / 98 / 6 / 38, then 101 / 100 = 127");
        check(linnUserFirmware(false)[3][2] == 0, "LinnStrument NRPN 245 = 0 leaves User Firmware Mode");
        const std::vector<Msg3> cell{{0xB0, 20, 1}, {0xB0, 21, 0}, {0xB0, 22, linnWhite}};
        check(linnCellColour(1, 0, linnWhite) == cell, "LinnStrument cell LED: CC 20 column, CC 21 row, CC 22 colour");
        check(linnWhite == 8 && linnOff == 7 && linnPink == 11 && linnOrange == 9, "LinnStrument colour numbers");
        const auto c0 = linnCoords(9, 3, 16), c1 = linnCoords(10, 3, 16), c2 = linnCoords(9, 4, 16);
        check(c0[0] == 0 && c0[1] == 0 && c1[0] == 1 && c1[1] == 0 && c2[0] == 1 && c2[1] == -1,
              "LinnStrument: column 9 row 3 is the centre, a column right / a row up = the hex right / up-right");
        {
            // Hexatone's table (white keys white, black keys unlit, Vicentino's cream flats lime, its "diesis down"
            // orange), the nearest entry otherwise, dark unlit, and red for nothing but the tonic
            bool neverRed = true;
            for (int r = 0; r < 256; r += 17)
                for (int g = 0; g < 256; g += 17)
                    for (int b = 0; b < 256; b += 17)
                        neverRed = neverRed && linnPalette(Rgb{(uint8_t)r, (uint8_t)g, (uint8_t)b}) != linnRed;
            check(linnPalette(Rgb::fromHex(kWhiteKey)) == linnWhite && linnPalette(Rgb{0, 0, 0}) == linnOff &&
                      linnPalette(Rgb::fromHex(kBlackKey)) == linnOff && linnPalette(Rgb::fromHex(0xe2dfcf)) == linnLime &&
                      linnPalette(Rgb::fromHex(0xdddae2)) == linnOrange && linnPalette(Rgb::fromHex(0xffe0dc)) == linnPink &&
                      neverRed,
                  "LinnStrument palette: Hexatone's table, the nearest entry otherwise, dark unlit, red kept for the tonic");
        }
    }
    // ---- layout
    {
        rysum::hex::Layout l;
        l.rSteps = 5;
        l.drSteps = 3;
        l.root = 62;
        check(noteAt(l, 0, 0) == 62 && noteAt(l, 1, 0) == 67 && noteAt(l, 0, 1) == 65 && noteAt(l, 1, -1) == 64 &&
                  upRightSteps(l) == 2,
              "hex (x, y) plays root + x * right + y * down-right");
        auto ds = [](double step) { const auto d = defaultSteps(step); return juce::String(d[0]) + "/" + juce::String(d[1]); };
        check(ds(100.0) == "2/1" && ds(1200.0 / 31) == "5/3" && ds(1200.0 / 19) == "3/2" && ds(50.0) == "4/3" &&
                  ds(1200.0 / 53) == "9/5" && ds(146.3) == "2/1" && ds(78.0) == "3/1",
              "standard layouts: 12 2/1, 31 5/3, 19 3/2 (as Hexatone), 24 4/3, 53 9/5, Bohlen-Pierce 2/1, Alpha 3/1");
        bool round = true;
        for (const double rot : {0.0, kLumatoneTilt, 33.0})
            for (int y = -6; y <= 6; ++y)
                for (int x = -9; x <= 9; ++x)
                {
                    auto p = hexToPlane(x, y, 27.0);
                    p.x += 9.0; // (off the centre, still inside)
                    p.y -= 7.0;
                    const auto q = rotate(rotate(p, rot), -rot);
                    const auto h = planeToHex(q, 27.0);
                    round = round && h[0] == x && h[1] == y;
                }
        check(round, "a point inside a hex finds that hex (also turned)");
        const auto ch = duplicateChannels({60, 61, 60, 200, 60});
        check(ch == std::vector<int>{1, 1, 2, -1, 3}, "keys with the same note get channels 1, 2, 3");
    }
    check(detectDevice("Lumatone") == Device::lumatone && detectDevice("LinnStrument MIDI") == Device::linn128 &&
              detectDevice("Arturia KeyStep") == Device::none,
          "controllers found by their port names");
    check(ledColour(Rgb::fromHex(kWhiteKey)) == Rgb::fromHex(0xe1e1f8) &&
              ledColour(Rgb::fromHex(kBlackKey)) == Rgb::fromHex(0x6378a8),
          "LED colours of the white and black keys (Hexatone's measured pairs)");
    check(autoColour(0.0, true) == Rgb::fromHex(kTonic) && autoColour(100.0, false) == Rgb::fromHex(kBlackKey) &&
              autoColour(200.0, false) == Rgb::fromHex(kWhiteKey) && autoColour(240.0, false) != Rgb::fromHex(kWhiteKey),
          "screen colours: 1/1 pink, C# black key, D white key, D + 40 cents tinted");

    // ---- Hexatone's tuning library
    {
        const auto &all = allPresets();
        bool parsed = all.size() == 85;
        int noPeriod = 0;
        for (const auto &p : all)
        {
            const auto tu = p.tuning();
            if (tu.size() != p.size())
            {
                // (the scordatura templates: no period, the last step is 0.0 or 1/1)
                ++noPeriod;
                const auto last = p.scale[p.size() - 1];
                parsed = parsed && p.category == "Scordatura" && (last == "1/1" || !(last.getDoubleValue() > 0.0));
            }
            parsed = parsed && p.names.size() == p.size() && (int)p.colours.size() == p.size();
        }
        check(parsed && noPeriod == 3,
              "Hexatone library: 85 tunings, all scales parse but the 3 scordatura templates without a period, "
              "a name and a colour per degree");
        juce::StringArray same;
        const Preset *edo12 = nullptr, *edo31 = nullptr, *partch = nullptr;
        for (const auto &p : all)
        {
            const int b = sameAsBuiltIn(p);
            if (b >= 0)
                same.add(p.name + " = " + temperamentNames()[b]);
            if (p.file.endsWith("12edo-12-tone-equal-temperament.json"))
                edo12 = &p;
            if (p.file.endsWith("31edo-quartertone-notation.json"))
                edo31 = &p;
            if (p.file.endsWith("harry-partch-43-tone-just-intonation-scale.json"))
                partch = &p;
        }
        std::cout << "  already built in (left out of the menu):" << std::endl;
        for (const auto &s : same)
            std::cout << "    " << s << std::endl;
        check(edo12 != nullptr && sameAsBuiltIn(*edo12) == 6 && edo31 != nullptr && sameAsBuiltIn(*edo31) == 14 &&
                  partch != nullptr && sameAsBuiltIn(*partch) < 0 &&
                  libraryPresets().size() + (size_t)same.size() + (size_t)noPeriod == all.size(),
              "Hexatone library: 12edo and 31edo are Rysum's own, Partch's 43 is new (" +
                  juce::String((int)libraryPresets().size()) + " offered)");
        if (partch != nullptr)
        {
            // Partch's 43: degree 0 on MIDI 60, Hexatone's fundamental at the reference degree
            auto tu = partch->tuning();
            juce::String err;
            const bool kbmOk = ScalaTuning::parseKbm(partch->kbm(), tu, err);
            const auto f = tu.frequencies();
            const double refHz = f[(size_t)juce::jlimit(0, 127, 60 + partch->ref)];
            const double d1 = 1200.0 * std::log2(f[61] / f[60]);
            std::cout << "  Partch 43: " << partch->size() << " degrees, fundamental " << partch->fundamental
                      << " Hz at degree " << partch->ref << " -> " << refHz << " Hz, first step " << d1 << " ct" << std::endl;
            check(kbmOk && partch->size() == 43 && std::abs(refHz - partch->fundamental) < 1e-6 &&
                      std::abs(d1 - 1200.0 * std::log2(81.0 / 80.0)) < 1e-6,
                  "Hexatone library: Partch's 43 loads with its fundamental, the first step 81/80");
        }
    }
}

// The key-up: the voice crosses over within 40 ms from the held loop into the recorded release. Both are the same tone,
// so they must meet in phase - otherwise they cancel each other half-way and every other key-up has a small hole.
// And with every voice taken, a new note must not cut a sounding tail off.
static void testKeyUpJoins(std::shared_ptr<const SampleLibrary> lib)
{
    constexpr double sr = 48000.0;
    constexpr int B = 256;
    auto plainParams = []
    {
        EngineParams p;
        p.stopOn = {};
        p.outputMode = 0;
        p.wind = 0;
        p.stopPull = 0;
        p.clickLevel = 0;
        p.releaseClick = 0;
        return p;
    };
    int joins = 0;
    std::array<int, 2> deep{}, dips{};
    std::array<double, 2> worst{};
    juce::String worstName;
    for (int s = 0; s < 7; ++s)
        for (int k = 1; k < kNumKeys; k += 5)
        {
            const auto &pipe = lib->pipes[(size_t)s][(size_t)k];
            if (!pipe.valid || !pipe.hasLoop() || pipe.release - pipe.loopEnd > 9600)
                continue;
            for (int r = 0; r < 3; ++r)
            {
                const int up = pipe.loopStart + 9600 + r * 3331;
                for (int way = 0; way < 2; ++way) // 0 = as it was (a trace of the hard-cut glitch), 1 = in phase
                {
                    OrganEngine e;
                    e.prepare(sr, B);
                    e.setLibrary(lib);
                    auto p = plainParams();
                    p.stopOn[(size_t)s] = true;
                    if (way == 0)
                        p.glitch.zero = 0.0002f;
                    juce::AudioBuffer<float> b(2, B);
                    std::vector<float> x;
                    for (int pos = 0; pos < up + 9600; pos += B)
                    {
                        juce::MidiBuffer m;
                        if (pos == 0)
                            m.addEvent(juce::MidiMessage::noteOn(1, kPhysKeys[(size_t)k], (juce::uint8)100), 0);
                        if (pos <= up && up < pos + B)
                            m.addEvent(juce::MidiMessage::noteOff(1, kPhysKeys[(size_t)k]), up - pos);
                        e.process(b, m, p);
                        x.insert(x.end(), b.getReadPointer(0), b.getReadPointer(0) + B);
                    }
                    // the level over two periods (10 ms at least): the lowest in the join against the lower end of it
                    const int w = juce::jmax(480, (int)(2.0 * sr / juce::jmax(30.0, pipe.measuredHz)));
                    auto level = [&](int at)
                    {
                        double sum = 1.0e-20;
                        for (int i = at - w / 2; i < at + w / 2; ++i)
                            sum += (double)x[(size_t)i] * x[(size_t)i];
                        return 10.0 * std::log10(sum);
                    };
                    double lo = 1000.0;
                    for (int i = 300; i <= 1700; i += 50)
                        lo = juce::jmin(lo, level(up + i));
                    const double dip = lo - juce::jmin(level(up - w / 2), level(up + 1920 + w / 2));
                    if (dip < -6.0)
                        ++deep[(size_t)way];
                    if (dip < -3.0)
                        ++dips[(size_t)way];
                    if (dip < worst[(size_t)way])
                    {
                        worst[(size_t)way] = dip;
                        if (way == 1)
                            worstName = pipe.file;
                    }
                }
                ++joins;
            }
        }
    std::cout << "key-up joins: " << joins << "; a hole over 6 dB: " << deep[0] << " unaligned, " << deep[1]
              << " in phase; over 3 dB: " << dips[0] << " / " << dips[1] << "; deepest " << worst[0] << " / " << worst[1]
              << " dB (" << worstName << ")" << std::endl;
    check(joins > 100 && deep[1] * 50 <= joins && deep[1] * 5 <= deep[0],
          "key-up: the loop and the recorded release meet in phase (a hole over 6 dB in 2 % of the joins at most)");

    // all stops, ten-finger chords struck and let go eight times a second: more tails than voices
    {
        OrganEngine e;
        e.prepare(sr, B);
        e.setLibrary(lib);
        auto p = plainParams();
        p.stopOn.fill(true);
        juce::AudioBuffer<float> b(2, B);
        std::vector<float> x;
        int most = 0;
        const int step = 6000;
        for (int pos = 0; pos < 24 * step; pos += B)
        {
            juce::MidiBuffer m;
            for (int c = 0; c < 24; ++c)
                for (int f = 0; f < 10; ++f)
                {
                    const int key = kPhysKeys[(size_t)((f * 4 + c * 3) % kNumKeys)];
                    if (c * step >= pos && c * step < pos + B)
                        m.addEvent(juce::MidiMessage::noteOn(1, key, (juce::uint8)100), c * step - pos);
                    const int off = c * step + step - 1200;
                    if (off >= pos && off < pos + B)
                        m.addEvent(juce::MidiMessage::noteOff(1, key), off - pos);
                }
            e.process(b, m, p);
            most = juce::jmax(most, e.activeVoices.load());
            x.insert(x.end(), b.getReadPointer(0), b.getReadPointer(0) + B);
        }
        // a cut tail is one step: the second difference against its RMS over the 20 ms around
        double top = 0.0, sum = 0.0;
        std::vector<double> d(x.size(), 0.0);
        for (size_t i = 2; i < x.size(); ++i)
            d[i] = (double)x[i] - 2.0 * x[i - 1] + x[i - 2];
        constexpr size_t W = 960;
        for (size_t i = 2; i + W / 2 < d.size(); ++i)
        {
            sum += d[i + W / 2] * d[i + W / 2] - (i > W / 2 + 1 ? d[i - W / 2 - 1] * d[i - W / 2 - 1] : 0.0);
            if (i > 48000)
                top = juce::jmax(top, std::abs(d[i]) / std::sqrt(juce::jmax(1.0e-16, sum / (double)W)));
        }
        std::cout << "voices: at most " << most << " of 384 at once in fast tutti chords; the sharpest edge " << top
                  << " x the RMS around it" << std::endl;
        check(most > 300 && most < 384 && top < 12.0, "voices: the oldest tails fade before a new note needs their voice");
    }
}

// the action's own sounds with the real library: key-down / key-up clicks and stop pulls, alone (no pipes), at the
// default levels. Every event must be heard, none may be cut off or jump.
static void testActionNoises(std::shared_ptr<const SampleLibrary> lib, const juce::File &outDir)
{
    std::cout << "action noises: " << lib->clicksDown.size() << " down, " << lib->clicksUp.size() << " up, "
              << lib->clicksOther.size() << " other, " << lib->stopPulls.size() << " pulls" << std::endl;
    constexpr double sr = 48000.0;
    constexpr int bs = 512;
    OrganEngine e;
    e.prepare(sr, bs);
    e.setLibrary(lib);
    EngineParams p;
    p.stopOn = {};
    p.wind = 0;
    const int total = (int)(sr * 20);
    juce::AudioBuffer<float> all(2, total), b(2, bs);
    all.clear();
    // keys: down every 1.2 s, up 0.6 s later; from 12 s on: a stop pulled and pushed every 1 s
    for (int pos = 0; pos + bs <= total; pos += bs)
    {
        juce::MidiBuffer mb;
        for (int i = 0; i < bs; ++i)
        {
            const int t = pos + i;
            const int per = (int)(1.2 * sr);
            if (t < (int)(11 * sr) && t % per == (int)(0.1 * sr))
                mb.addEvent(juce::MidiMessage::noteOn(1, 48 + (t / per) * 3, (juce::uint8)100), i);
            if (t < (int)(11 * sr) && t % per == (int)(0.7 * sr))
                mb.addEvent(juce::MidiMessage::noteOff(1, 48 + (t / per) * 3), i);
        }
        if (pos >= (int)(12 * sr))
        {
            const int sec = (pos - (int)(12 * sr)) / (int)sr;
            p.stopOn[0] = (sec % 2) == 0;
        }
        b.clear();
        e.process(b, mb, p);
        for (int c = 0; c < 2; ++c)
            all.copyFrom(c, pos, b, c, 0, bs);
    }
    writeWav(outDir.getChildFile("90_action_noises.wav"), all, sr);
    auto peakDb = [&](double t0, double t1)
    {
        float pk = 0;
        for (int c = 0; c < 2; ++c)
            pk = juce::jmax(pk, all.getMagnitude(c, (int)(t0 * sr), (int)((t1 - t0) * sr)));
        return 20.0f * std::log10(pk + 1e-9f);
    };
    float maxStep = 0;
    for (int c = 0; c < 2; ++c)
        for (int i = 1; i < total; ++i)
            maxStep = juce::jmax(maxStep, std::abs(all.getSample(c, i) - all.getSample(c, i - 1)));
    int heardDown = 0, heardUp = 0, heardPull = 0;
    float dLo = 0, dHi = -200, uLo = 0, uHi = -200;
    for (int k = 0; k < 9; ++k)
    {
        const double t = k * 1.2;
        const float d = peakDb(t + 0.1, t + 0.7), u = peakDb(t + 0.7, t + 1.3);
        std::cout << "  key " << k << ": down " << d << " dB, up " << u << " dB" << std::endl;
        heardDown += d > -60 ? 1 : 0;
        dLo = juce::jmin(dLo, d), dHi = juce::jmax(dHi, d), uLo = juce::jmin(uLo, u), uHi = juce::jmax(uHi, u);
        heardUp += u > -60 ? 1 : 0;
    }
    for (int s = 0; s < 8; ++s)
    {
        const float d = peakDb(12.0 + s, 13.0 + s);
        std::cout << "  stop " << (s % 2 == 0 ? "pulled" : "pushed") << ": " << d << " dB" << std::endl;
        heardPull += d > -60 ? 1 : 0;
    }
    std::cout << "  biggest sample step " << maxStep << std::endl;
    check(heardDown == 9 && heardUp == 9, "action noises: every key-down and key-up click is heard");
    check(heardPull >= 7, "action noises: every stop pull and push is heard");
    check(dHi - dLo < 16.0f && uHi - uLo < 16.0f,
          "action noises: clicks of one kind within 16 dB of each other (key-down " + juce::String(dHi - dLo, 1) +
              " dB, key-up " + juce::String(uHi - uLo, 1) + " dB)");
}

/** Glocken (OrganModal.cpp): silent when off, struck at the very sample, at the tuning's pitch (also
    where the organ has no pipe, and in a free tuning), MPE bend, brighter when struck harder, rings
    out and frees its voices; a demo of the five materials; the cost of a dense arpeggio */
// ---------------------------------------------------------------------------
// "Motor" (the console's knob, EngineParams::wind) is the blower's loudness and nothing else: with a chord held the
// output at any setting is the output at 0 plus the motor alone, sample for sample
static void testMotor(std::shared_ptr<const SampleLibrary> lib, const juce::File &outDir)
{
    constexpr double sr = 48000.0;
    constexpr int bs = 512;
    struct Setup
    {
        float motor = 0.0f, unrest = 0.0f;
        int order = 0;
        bool pipes = true, round = false, trem = false, starve = false;
        double off = -1.0, secs = 3.0; // the wind switched off at
        bool soft = false;             // one Gedackt pipe after two seconds instead of the chord
    };
    auto render = [&](const Setup &u)
    {
        OrganEngine e;
        e.prepare(sr, bs);
        e.setLibrary(lib);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[0] = u.pipes && !u.soft;
        p.stopOn[1] = u.pipes;
        if (u.starve)
        {
            p.stopWind[1] = 0.3f;
            p.windModel = 1;
        }
        p.outputMode = u.order;
        p.wind = u.motor;
        p.windUnrest = u.unrest;
        p.fx.windRound = u.round;
        p.tremOn = u.trem;
        p.tremDepth = 0.6f;
        const int nch = u.order == 0 ? 2 : (u.order + 1) * (u.order + 1), total = (int)(u.secs * sr) / bs * bs;
        juce::AudioBuffer<float> all(nch, total), b(nch, bs);
        for (int pos = 0; pos < total; pos += bs)
        {
            juce::MidiBuffer mb;
            if (u.pipes && !u.soft && pos == 0)
                for (int m : {48, 60, 64, 67})
                    mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
            if (u.soft && pos / bs == 187)
                mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
            p.live.windSupply = u.off < 0.0 || pos < (int)(u.off * sr);
            b.clear();
            e.process(b, mb, p);
            for (int c = 0; c < nch; ++c)
                all.copyFrom(c, pos, b, c, 0, bs);
        }
        return all;
    };
    auto db = [&](const juce::AudioBuffer<float> &b, double t0, double t1)
    { return juce::Decibels::gainToDecibels(b.getRMSLevel(0, (int)(t0 * sr), (int)((t1 - t0) * sr)), -200.0f); };
    // the biggest difference between two outputs, or between one and the sum of two others
    auto apart = [](const juce::AudioBuffer<float> &a, const juce::AudioBuffer<float> &b, const juce::AudioBuffer<float> *plus = nullptr)
    {
        float worst = 0.0f;
        for (int c = 0; c < a.getNumChannels(); ++c)
            for (int i = 0; i < a.getNumSamples(); ++i)
                worst = juce::jmax(worst, std::abs(a.getSample(c, i) - b.getSample(c, i) - (plus != nullptr ? plus->getSample(c, i) : 0.0f)));
        return worst;
    };
    auto pipesMoved = [&](const Setup &u)
    {
        auto alone = u, without = u;
        alone.pipes = false;
        without.motor = 0.0f;
        const auto motor = render(alone);
        return apart(render(u), render(without), &motor);
    };
    float worst = 0.0f;
    for (float m : {0.3f, 0.6f, 1.0f})
    {
        Setup u;
        u.motor = m;
        worst = juce::jmax(worst, pipesMoved(u));
        u.trem = u.starve = true;
        worst = juce::jmax(worst, pipesMoved(u));
        u.order = 3;
        u.round = true;
        worst = juce::jmax(worst, pipesMoved(u));
    }
    std::cout << "        motor: the pipes differ by at most " << worst << " with the knob anywhere" << std::endl;
    check(worst < 1.0e-6f, "Motor: the knob leaves the pipes exactly as they are (stereo, 3rd order; tremulant, little wind)");

    Setup only;
    only.pipes = false;
    const auto silent = render(only);
    check(juce::exactlyEqual(silent.getMagnitude(0, silent.getNumSamples()), 0.0f), "Motor at 0: silent");
    float before = -200.0f, peak = 0.0f;
    bool rises = true;
    std::cout << "        motor level:";
    for (float m : {0.05f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f})
    {
        only.motor = m;
        const auto a = render(only);
        const float now = db(a, 1.0, 3.0);
        std::cout << " " << juce::roundToInt(100 * m) << " % " << juce::String(now, 1);
        rises = rises && now > before + 0.5f;
        before = now;
        peak = a.getMagnitude(0, a.getNumSamples());
    }
    std::cout << " dB, peak at the top " << juce::Decibels::gainToDecibels(peak) << " dB" << std::endl;
    check(rises, "Motor: louder all the way up");
    check(before > -42.0f && peak < 0.4f, "Motor at 100 %: loud, far from clipping");

    only.motor = 0.6f;
    {
        auto t = only;
        t.trem = true;
        check(juce::exactlyEqual(apart(render(only), render(t)), 0.0f), "Motor: steady under a tremulant");
    }
    {
        // the same loudness in every format: W carries what both stereo channels carry together
        std::cout << "        motor at 60 % by format (power of L+R, or of W):";
        float lo = 0.0f, hi = -200.0f;
        for (int order : {0, 1, 3, 5, 7})
            for (bool round : {false, true})
            {
                auto t = only;
                t.order = order;
                t.round = round;
                const float now = db(render(t), 0.5, 3.0) + (order == 0 ? 3.01f : 0.0f);
                std::cout << " " << order << (round ? "r " : " ") << juce::String(now, 1);
                lo = juce::jmin(lo, now);
                hi = juce::jmax(hi, now);
            }
        std::cout << std::endl;
        check(hi - lo < 3.0f, "Motor: as loud in stereo as in every Ambisonics order, ringsum or not");
    }
    {
        auto t = only;
        t.off = 1.0;
        t.secs = 20.0;
        const auto a = render(t);
        writeWav(outDir.getChildFile("93_motor_off.wav"), a, sr);
        const float on = db(a, 0.4, 1.0), five = db(a, 5.0, 7.0), gone = db(a, 18.0, 19.5);
        std::cout << "        motor switched off: " << on << " dB, after 5 s " << five << ", after 17 s " << gone << std::endl;
        check(five < on - 2.0f && five > on - 12.0f && gone < -100.0f, "Motor: with the wind off it runs down to silence");
    }
    {
        // the loop does not come round: no likeness with itself one loop later
        auto t = only;
        t.secs = 16.0;
        const auto a = render(t);
        writeWav(outDir.getChildFile("93_motor_60.wav"), a, sr);
        const auto &w = *lib->wind.front();
        const int lag = juce::roundToInt((double)(w.size() - 2) * sr / w.sampleRate), from = (int)sr, n = a.getNumSamples() - lag - from;
        double xy = 0, xx = 0, yy = 0;
        for (int i = from; i < from + n; ++i)
        {
            const double x = a.getSample(0, i), y = a.getSample(0, i + lag);
            xy += x * y, xx += x * x, yy += y * y;
        }
        const double like = xy / std::sqrt(xx * yy);
        std::cout << "        motor against itself one loop (" << (double)lag / sr << " s) later: " << like << std::endl;
        check(std::abs(like) < 0.5, "Motor: the recording's loop is not heard coming round");
    }
    {
        // Windunruhe: the gusts, without the motor; at 0 none
        Setup u;
        const auto still = render(u);
        u.unrest = 0.7f;
        const auto gusty = render(u);
        u.pipes = false;
        const auto none = render(u);
        check(apart(still, gusty) > 0.02f && juce::exactlyEqual(none.getMagnitude(0, none.getNumSamples()), 0.0f),
              "Windunruhe: shakes the pipes, makes no noise of its own");
        writeWav(outDir.getChildFile("93_windunruhe_70.wav"), gusty, sr);
    }
    // for the ear: the motor alone, then a soft pipe above it
    for (float m : {0.0f, 0.3f, 0.5f, 0.7f, 1.0f})
    {
        Setup u;
        u.motor = m;
        u.soft = true;
        u.secs = 6.0;
        writeWav(outDir.getChildFile("93_gedackt_c1_motor_" + juce::String(juce::roundToInt(100 * m)) + ".wav"), render(u), sr);
    }
}

// ---------------------------------------------------------------------------
// Wind (console): the wind supply off - the reservoir holds for a while, then the pipes starve, each
// at its own moment (the big ones first); on again, the organ comes back
static void testWindSupply(std::shared_ptr<const SampleLibrary> lib, const juce::File &outDir)
{
    constexpr double sr = 48000.0;
    constexpr int bs = 512;
    OrganEngine e;
    e.prepare(sr, bs);
    e.setLibrary(lib);
    EngineParams p;
    p.stopOn = {};
    p.stopOn[0] = true;
    p.wind = 0.15f;
    p.clickLevel = 0;
    p.releaseClick = 0;
    const int notes[]{36, 43, 48, 55, 60, 67, 72, 79};
    constexpr int numNotes = 8;
    const int total = (int)(150.0 * sr), offAt = (int)(3.0 * sr), onAt = (int)(140.0 * sr);
    juce::AudioBuffer<float> all(2, total), b(2, bs);
    all.clear();
    // per pipe: when its wind first fell below a half / a tenth; the spread of all of them while the
    // supply is half down
    double halfAt[numNotes], tenthAt[numNotes];
    for (int k = 0; k < numNotes; ++k)
        halfAt[k] = tenthAt[k] = 999.0;
    float spreadAtHalf = -1.0f, lowMean = 0.0f, highMean = 0.0f;
    for (int pos = 0; pos + bs <= total; pos += bs)
    {
        juce::MidiBuffer mb;
        if (pos == 0)
            for (int nn : notes)
                mb.addEvent(juce::MidiMessage::noteOn(1, nn, (juce::uint8)100), 100);
        p.live.windSupply = !(pos >= offAt && pos < onAt);
        b.clear();
        e.process(b, mb, p);
        for (int c = 0; c < 2; ++c)
            all.copyFrom(c, pos, b, c, 0, bs);
        if (pos >= offAt && pos < onAt)
        {
            const double t = (double)(pos + bs - offAt) / sr;
            float lo = 2.0f, hi = -1.0f;
            for (int k = 0; k < numNotes; ++k)
            {
                const float w = e.pipeSupplyNow(0, rysum::keyIndexForMidi(notes[k]));
                if (w < 0.5f && halfAt[k] > 900.0)
                    halfAt[k] = t;
                if (w < 0.1f && tenthAt[k] > 900.0)
                    tenthAt[k] = t;
                lo = juce::jmin(lo, w);
                hi = juce::jmax(hi, w);
            }
            if (std::getenv("RYSUM_WIND_TRACE") != nullptr && (pos / bs) % 200 == 0)
            {
                std::cout << "          t " << juce::String(t, 2) << " P " << e.windSupplyNow() << " V "
                          << e.bellowsFillNow.load() << "  w";
                for (int k = 0; k < numNotes; ++k)
                    std::cout << " " << juce::String(e.pipeSupplyNow(0, rysum::keyIndexForMidi(notes[k])), 2);
                std::cout << std::endl;
            }
            if (spreadAtHalf < 0.0f && e.windSupplyNow() < 0.5f)
            {
                spreadAtHalf = hi - lo;
                for (int k = 0; k < 3; ++k)
                    lowMean += e.pipeSupplyNow(0, rysum::keyIndexForMidi(notes[k])) / 3.0f;
                for (int k = numNotes - 3; k < numNotes; ++k)
                    highMean += e.pipeSupplyNow(0, rysum::keyIndexForMidi(notes[k])) / 3.0f;
            }
        }
    }
    writeWav(outDir.getChildFile("92_wind_off_on.wav"), all, sr);
    auto rms = [&](double t0, double t1)
    {
        double acc = 0.0;
        const int a = (int)(t0 * sr), z = (int)(t1 * sr);
        for (int i = a; i < z; ++i)
            acc += 0.5 * ((double)all.getSample(0, i) * all.getSample(0, i) + (double)all.getSample(1, i) * all.getSample(1, i));
        return std::sqrt(acc / juce::jmax(1, z - a));
    };
    double first = 999.0, last = 0.0;
    std::cout << "        wind: each pipe's wind below a tenth at";
    for (int k = 0; k < numNotes; ++k)
    {
        std::cout << " " << juce::String(tenthAt[k], 2);
        first = juce::jmin(first, tenthAt[k]);
        last = juce::jmax(last, tenthAt[k]);
    }
    const double ref = rms(2.0, 3.0), held = rms(3.0, 8.0), gone = rms(136.0, 140.0), back = rms(146.0, 150.0);
    std::cout << " s after off; spread at half pressure " << spreadAtHalf << " (low pipes " << lowMean
              << ", high " << highMean << "); level before " << juce::Decibels::gainToDecibels(ref)
              << " dB, just off " << juce::Decibels::gainToDecibels(held) << ", starved "
              << juce::Decibels::gainToDecibels(gone) << ", on again " << juce::Decibels::gainToDecibels(back)
              << std::endl;
    check(held > 0.7 * ref, "Wind off: the reservoir holds the pressure for a while (5 s)");
    check(first > 20.0 && last < 135.0 && last - first > 0.5 && last - first < 8.0 && spreadAtHalf > 0.02f &&
              spreadAtHalf < 0.3f,
          "Wind off: the pipes starve slowly (the first after 20 s or more), close together but not all at once");
    check(lowMean < highMean, "Wind off: the big pipes starve first");
    check(gone < 0.01 * ref, "Wind off: the organ falls silent");
    check(back > 0.7 * ref && back < 1.4 * ref, "Wind on again: the organ sounds as before");

    // "Auslauf": the run-down time - at 15 s the same chord is gone in about a quarter of the time,
    // at 4 minutes it still sounds after two
    auto silentAfter = [&](float fadeS, double secs)
    {
        OrganEngine f;
        f.prepare(sr, bs);
        f.setLibrary(lib);
        EngineParams q = p;
        q.live.windFadeS = fadeS;
        double lastHeard = 0.0;
        juce::AudioBuffer<float> blk(2, bs);
        for (int pos = 0; pos + bs <= (int)(secs * sr); pos += bs)
        {
            juce::MidiBuffer mb;
            if (pos == 0)
                for (int nn : notes)
                    mb.addEvent(juce::MidiMessage::noteOn(1, nn, (juce::uint8)100), 100);
            q.live.windSupply = pos < offAt;
            blk.clear();
            f.process(blk, mb, q);
            if (pos >= offAt && blk.getRMSLevel(0, 0, bs) > 0.01f * (float)ref)
                lastHeard = (double)(pos - offAt) / sr;
        }
        return lastHeard;
    };
    const double quick = silentAfter(15.0f, 40.0), slowEnd = silentAfter(240.0f, 125.0);
    std::cout << "        wind: Auslauf 15 s - last heard " << quick << " s after off; 4 min - still heard at "
              << slowEnd << " s" << std::endl;
    check(quick > 5.0 && quick < 30.0 && slowEnd > 110.0, "Wind: 'Auslauf' sets how long the organ takes to fall silent");
}

static void testModal(std::shared_ptr<const SampleLibrary> lib, const juce::File &outDir)
{
    constexpr double sr = 48000.0;
    constexpr int bs = 512;
    auto baseParams = []
    {
        EngineParams p;
        p.stopOn = {};
        p.wind = 0;
        p.clickLevel = 0;
        p.releaseClick = 0;
        p.modal.on = true;
        p.modal.material = 1; // a bar: the fundamental is the strongest mode
        p.modal.shimmer = 0;
        p.modal.strike = 0.5f;
        p.modal.octave = 1.0f;
        return p;
    };
    struct Ev
    {
        int at;
        juce::MidiMessage m;
    };
    auto render = [&](OrganEngine &e, EngineParams &p, std::vector<Ev> evs, int total)
    {
        juce::AudioBuffer<float> all(2, total), b(2, bs);
        all.clear();
        for (int pos = 0; pos + bs <= total; pos += bs)
        {
            juce::MidiBuffer mb;
            for (auto &ev : evs)
                if (ev.at >= pos && ev.at < pos + bs)
                    mb.addEvent(ev.m, ev.at - pos);
            b.clear();
            e.process(b, mb, p);
            for (int c = 0; c < 2; ++c)
                all.copyFrom(c, pos, b, c, 0, bs);
        }
        return all;
    };
    auto fresh = [&](OrganEngine &e)
    {
        e.prepare(sr, bs);
        e.setLibrary(lib);
    };
    // the strongest frequency of [t0, t0 + 1.36 s) (Hann, parabolic peak)
    auto peakHz = [&](const juce::AudioBuffer<float> &a, int t0)
    {
        constexpr int order = 16, N = 1 << order;
        juce::dsp::FFT fft(order);
        std::vector<float> d((size_t)(2 * N), 0.0f);
        for (int i = 0; i < N && t0 + i < a.getNumSamples(); ++i)
        {
            const float w = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float)i / (float)N);
            d[(size_t)i] = w * (a.getSample(0, t0 + i) + a.getSample(1, t0 + i));
        }
        fft.performFrequencyOnlyForwardTransform(d.data());
        int k = 2;
        for (int i = 2; i < N / 2 - 1; ++i)
            if (d[(size_t)i] > d[(size_t)k])
                k = i;
        const float l = std::log(d[(size_t)k - 1] + 1e-20f), c = std::log(d[(size_t)k] + 1e-20f),
                    r = std::log(d[(size_t)k + 1] + 1e-20f);
        const float off = 0.5f * (l - r) / (l - 2.0f * c + r);
        return ((float)k + off) * (float)sr / (float)N;
    };
    auto cents = [](double a, double b) { return 1200.0 * std::log2(a / b); };

    // off: no sound at all
    {
        OrganEngine e;
        fresh(e);
        auto p = baseParams();
        p.modal.on = false;
        auto a = render(e, p, {{1000, juce::MidiMessage::noteOn(1, 69, (juce::uint8)110)}}, (int)sr);
        check(a.getMagnitude(0, a.getNumSamples()) + a.getMagnitude(1, a.getNumSamples()) < 1.0e-7f,
              "Glocken: off = silent");
    }
    // the onset: within a few samples of a note-on in the middle of a block (and of a sub-block)
    {
        OrganEngine e;
        fresh(e);
        auto p = baseParams();
        const int at = 3 * bs + 301;
        auto a = render(e, p, {{at, juce::MidiMessage::noteOn(1, 69, (juce::uint8)110)}}, (int)sr);
        int first = -1;
        for (int i = 0; i < a.getNumSamples() && first < 0; ++i)
            if (std::abs(a.getSample(0, i)) + std::abs(a.getSample(1, i)) > 1.0e-6f)
                first = i;
        std::cout << "  Glocken onset: note-on at " << at << ", first sound at " << first << std::endl;
        check(first >= at && first <= at + 4, "Glocken: struck at the sample of the note-on");
        check(e.modalVoicesActive() == 1, "Glocken: one voice for one note");
    }
    // pitch: key mode on an organ key and on a note without a pipe; a free tuning; an MPE bend
    {
        for (int note : {69, 96})
        {
            OrganEngine e;
            fresh(e);
            auto p = baseParams();
            auto a = render(e, p, {{0, juce::MidiMessage::noteOn(1, note, (juce::uint8)100)}}, (int)(2 * sr));
            const double want = keyboardTuningHz(p.tuning, note) * std::exp2(p.pitchCents / 1200.0);
            const double got = peakHz(a, (int)(0.05 * sr));
            std::cout << "  Glocken MIDI " << note << ": " << got << " Hz, wanted " << want << std::endl;
            check(std::abs(cents(got, want)) < 3.0, "Glocken: MIDI " + juce::String(note) + " at the tuning's pitch");
        }
        {
            OrganEngine e;
            fresh(e);
            auto p = baseParams();
            NoteTable t;
            for (int n = 0; n < 128; ++n)
            {
                t.hz[(size_t)n] = (float)(440.0 * std::exp2((n - 69) / 31.0));
                t.mapped[(size_t)n] = 1;
            }
            p.notes = &t;
            auto a = render(e, p, {{0, juce::MidiMessage::noteOn(1, 75, (juce::uint8)100)}}, (int)(2 * sr));
            const double want = 440.0 * std::exp2(6 / 31.0) * std::exp2(p.pitchCents / 1200.0);
            const double got = peakHz(a, (int)(0.05 * sr));
            std::cout << "  Glocken 31-EDO step 6: " << got << " Hz, wanted " << want << std::endl;
            check(std::abs(cents(got, want)) < 3.0, "Glocken: a free tuning's pitch");
        }
        {
            OrganEngine e;
            fresh(e);
            auto p = baseParams();
            p.mpe = true;
            p.mpeBendRange = 48.0f;
            std::vector<Ev> evs{{0, juce::MidiMessage::noteOn(2, 69, (juce::uint8)100)},
                                {(int)(1.5 * sr), juce::MidiMessage::pitchWheel(2, 8192 + (int)std::lround(8191.0 * 2.0 / 48.0))}};
            p.modal.decay = 8.0f;
            auto a = render(e, p, evs, (int)(3.5 * sr));
            const double before = peakHz(a, 0), after = peakHz(a, (int)(1.55 * sr));
            std::cout << "  Glocken MPE bend: " << before << " -> " << after << " Hz" << std::endl;
            check(std::abs(cents(after, before) - 200.0) < 4.0, "Glocken: an MPE bend retunes the ringing note");
        }
    }
    // a harder stroke is brighter (spectral centroid of the first 100 ms)
    {
        auto centroid = [&](int vel)
        {
            OrganEngine e;
            fresh(e);
            auto p = baseParams();
            p.modal.material = 0;
            auto a = render(e, p, {{0, juce::MidiMessage::noteOn(1, 60, (juce::uint8)vel)}}, (int)(0.5 * sr));
            constexpr int order = 12, N = 1 << order;
            juce::dsp::FFT fft(order);
            std::vector<float> d((size_t)(2 * N), 0.0f);
            for (int i = 0; i < N; ++i)
                d[(size_t)i] = a.getSample(0, i) + a.getSample(1, i);
            fft.performFrequencyOnlyForwardTransform(d.data());
            double num = 0, den = 0;
            for (int i = 1; i < N / 2; ++i)
            {
                num += (double)i * d[(size_t)i];
                den += d[(size_t)i];
            }
            return num / juce::jmax(1e-12, den) * sr / N;
        };
        const double soft = centroid(30), hard = centroid(127);
        std::cout << "  Glocken centroid: soft " << soft << " Hz, hard " << hard << " Hz" << std::endl;
        check(hard > soft * 1.15, "Glocken: a harder stroke is brighter");
    }
    // rings out: twenty notes, then quiet - every voice is free again, nothing but finite numbers
    {
        OrganEngine e;
        fresh(e);
        auto p = baseParams();
        p.modal.decay = 1.0f;
        std::vector<Ev> evs;
        for (int k = 0; k < 20; ++k)
            evs.push_back({(int)(k * 0.05 * sr), juce::MidiMessage::noteOn(1, 60 + k, (juce::uint8)120)});
        auto a = render(e, p, evs, (int)(12 * sr));
        bool finite = true;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < a.getNumSamples(); ++i)
                finite = finite && std::isfinite(a.getSample(c, i));
        std::cout << "  Glocken after 12 s: " << e.modalVoicesActive() << " voices, peak "
                  << a.getMagnitude(0, a.getNumSamples()) << std::endl;
        check(finite, "Glocken: finite output");
        check(e.modalVoicesActive() == 0, "Glocken: every voice rings out and is freed");
    }
    // the demo: the five materials (a phrase each, two hands), then a dense arpeggio; and its cost
    {
        OrganEngine e;
        fresh(e);
        auto p = baseParams();
        p.modal.octave = 2.0f;
        p.modal.shimmer = 0.3f;
        p.modal.spread = 0.4f;
        const int phrase[]{60, 64, 67, 72, 71, 67, 64, 69, 65, 62, 60};
        const int per = (int)(7 * sr);
        juce::AudioBuffer<float> all(2, 5 * per + (int)(12 * sr)), b(2, bs);
        all.clear();
        double cpu = 0;
        int dense = 0;
        for (int pos = 0; pos + bs <= all.getNumSamples(); pos += bs)
        {
            const int mat = juce::jmin(4, pos / per);
            p.modal.material = mat;
            p.modal.decay = mat == 2 ? 4.0f : 3.0f;
            juce::MidiBuffer mb;
            for (int i = 0; i < bs; ++i)
            {
                const int t = pos + i;
                if (t < 5 * per)
                {
                    const int u = t % per, step = (int)(0.32 * sr);
                    if (u % step == 0 && u / step < 11)
                    {
                        const int n = phrase[u / step];
                        mb.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)(70 + 40 * ((u / step) % 3 == 0))), i);
                        if ((u / step) % 4 == 0)
                            mb.addEvent(juce::MidiMessage::noteOn(1, n - 24, (juce::uint8)80), i);
                    }
                }
                else
                {
                    // the arpeggio: 1/64 at 120 bpm (31 ms) over four octaves
                    const int u = t - 5 * per, step = (int)(sr * 60.0 / 120.0 / 16.0);
                    if (u % step == 0 && u < (int)(8 * sr))
                    {
                        const int chord[]{48, 55, 60, 64, 67, 72, 76, 79, 84, 88};
                        const int k = (u / step) % 18;
                        mb.addEvent(juce::MidiMessage::noteOn(1, chord[k < 10 ? k : 18 - k], (juce::uint8)96), i);
                        ++dense;
                    }
                }
            }
            if (pos >= 5 * per)
                p.modal.material = 1;
            b.clear();
            const auto t0 = juce::Time::getHighResolutionTicks();
            e.process(b, mb, p);
            const auto t1 = juce::Time::getHighResolutionTicks();
            if (pos >= 5 * per && pos < 5 * per + (int)(8 * sr))
                cpu += juce::Time::highResolutionTicksToSeconds(t1 - t0);
            for (int c = 0; c < 2; ++c)
                all.copyFrom(c, pos, b, c, 0, bs);
        }
        writeWav(outDir.getChildFile("91_glocken.wav"), all, sr);
        std::cout << "  Glocken arpeggio: " << dense << " notes in 8 s, " << (100.0 * cpu / 8.0)
                  << " % of one core (engine incl. room)" << std::endl;
        check(cpu / 8.0 < 0.5, "Glocken: a 1/64 arpeggio costs less than half a core");
    }
}

/** "Kanalregister": every MIDI channel its own stops - two channels on one key, one letting go, a stop
    pulled while a key is held, and the same in free tuning (every note its own pipe) */
static void testKanalregister()
{
    std::cout << "Kanalregister: each MIDI channel its own stops" << std::endl;
    constexpr double sampleRate = 48000.0;
    auto library = std::make_shared<SampleLibrary>();
    auto sample = std::make_shared<Sample>();
    sample->sampleRate = sampleRate;
    sample->data.resize(96000);
    for (std::size_t i = 0; i < sample->data.size(); ++i)
        sample->data[i] = static_cast<float>(0.3 * std::sin(2.0 * std::acos(-1.0) * 220.0 *
                                                            static_cast<double>(i) / sampleRate));
    for (int s = 0; s < kNumStops; ++s)
        for (int k = 0; k < kNumKeys; ++k)
        {
            auto &pipe = library->pipes[(size_t)s][static_cast<std::size_t>(k)];
            pipe.valid = true;
            pipe.sample = sample;
            pipe.midi = kPhysKeys[static_cast<std::size_t>(k)];
            pipe.nominalHz = meantoneHz(pipe.midi);
            pipe.calibrationRatio = pipe.nominalHz / 220.0;
            pipe.release = 72000;
            pipe.loopStart = 4800;
            pipe.loopEnd = 48000;
        }
    for (const bool freeTuning : {false, true})
    {
        OrganEngine e;
        e.prepare(sampleRate, 512);
        e.setLibrary(library);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[1] = p.stopOn[6] = true; // Gedackt, Trompete
        p.clickLevel = 0;
        p.correctSamplePitch = freeTuning;
        p.chanStops[0] = 1 << 1;   // channel 1: the Gedackt
        p.chanStops[1] = 1 << 6;   // channel 2: the Trompete
        p.chanStopsOn = true;      // channel 3: every pulled stop
        juce::AudioBuffer<float> b(2, 512);
        auto run = [&](std::initializer_list<juce::MidiMessage> msgs)
        {
            juce::MidiBuffer mb;
            for (const auto &m : msgs)
                mb.addEvent(m, 0);
            for (int i = 0; i < 4; ++i)
            {
                e.process(b, mb, p);
                mb.clear();
            }
            return e.stopsHeldNow();
        };
        const juce::String tag = freeTuning ? " (free tuning)" : "";
        const uint32_t a = run({juce::MidiMessage::noteOn(1, 60, (juce::uint8)100)});
        const uint32_t ab = run({juce::MidiMessage::noteOn(2, 60, (juce::uint8)100)});
        const uint32_t b2 = run({juce::MidiMessage::noteOff(1, 60)});
        const uint32_t none = run({juce::MidiMessage::noteOff(2, 60)});
        std::cout << "  held stops: ch1 " << a << ", +ch2 same key " << ab << ", ch1 up " << b2 << ", ch2 up " << none
                  << std::endl;
        check(a == (1u << 1) && ab == ((1u << 1) | (1u << 6)) && b2 == (1u << 6) && none == 0,
              "Kanalregister" + tag + ": two channels on one key sound their own stops, each lets go of its own");
        const uint32_t all = run({juce::MidiMessage::noteOn(3, 64, (juce::uint8)100)});
        run({juce::MidiMessage::noteOff(3, 64)});
        check(all == ((1u << 1) | (1u << 6)), "Kanalregister" + tag + ": a free channel plays every pulled stop");
        run({juce::MidiMessage::noteOn(1, 60, (juce::uint8)100)});
        p.stopOn[0] = true; // the Praestant pulled while channel 1 holds its key: not channel 1's stop
        const uint32_t pulled = run({});
        p.stopOn[0] = false;
        run({juce::MidiMessage::noteOff(1, 60)});
        check(pulled == (1u << 1), "Kanalregister" + tag + ": a stop pulled during a held note joins only its channels");
    }
}

int main(int argc, char **argv)
{
    if (std::getenv("RYSUM_ONLY_KANAL") != nullptr)
    {
        testKanalregister();
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_GLIDE") != nullptr)
    {
        testGlideAndRange();
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_HEX") != nullptr)
    {
        testHexboard();
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_PITCH") != nullptr)
    {
        testHeldPipeTuning();
        return failures;
    }
    testHeldPipeTuning();
    testGlideAndRange();
    testHexboard();
    testKanalregister();
    const bool onlyRoom =
        std::getenv("RYSUM_ONLY_ROOM") != nullptr; // quick run: just the room tests
    const bool onlyWind = onlyRoom || std::getenv("RYSUM_ONLY_WIND") !=
                                          nullptr; // quick run: just the wind model tests
    const bool onlyLucier = std::getenv("RYSUM_ONLY_LUCIER") != nullptr;
    const bool onlyInput = std::getenv("RYSUM_ONLY_INPUT") != nullptr;
    if (std::getenv("RYSUM_ONLY_TRANSAURAL") != nullptr)
    {
        testTransaural();
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_LEARNED") != nullptr)
    {
        testLearnedSpace(argc > 2 ? juce::File(argv[2]) : juce::File());
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_SPEAKERS") != nullptr)
    {
        testSpeakers();
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    if (!onlyWind && !onlyLucier && !onlyInput)
    {
        testEncoder();
        testConvolver();
        testTailConvolver();
        testLongTail();
        testMotion();
        testBinaural(argc > 3 ? juce::File(argv[3])
                              : juce::File()); // optional 3rd argument: a SOFA file to test with
        testTransaural();
        testLearnedSpace(argc > 2 ? juce::File(argv[2]) : juce::File());
        testSpeakers();
    }
    if (argc < 3)
    {
        std::cout << "usage: RysumRenderTest <samples> <outdir> [hrtf.sofa]" << std::endl;
        return failures;
    }

    juce::File folder(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]));
    juce::File outDir(juce::File::getCurrentWorkingDirectory().getChildFile(argv[2]));
    outDir.createDirectory();

    std::cout << "loading " << folder.getFullPathName() << std::endl;
    juce::String loadError;
    auto loadStarted = std::chrono::high_resolution_clock::now();
    std::shared_ptr<const SampleLibrary> lib(SampleLibrary::load(folder, loadError).release());
    auto loadFinished = std::chrono::high_resolution_clock::now();
    check(lib != nullptr, "library loaded " + loadError);
    if (lib == nullptr)
        return 1;
    {
        // the samples packed into the scrambled archive (what releases ship): the same library, sample for
        // sample, read in memory; the room's impulse responses too
        const auto dir = outDir.getChildFile("archive");
        dir.deleteRecursively();
        dir.createDirectory();
        const auto stand = dir.getChildFile("rysum-samples"); // (no such folder: only "rysum-samples.rysum")
        juce::String packErr, err2;
        const bool packed = SampleArchive::pack(folder, SampleArchive::archiveFor(stand), packErr);
        juce::MemoryBlock head;
        SampleArchive::archiveFor(stand).loadFileAsData(head);
        // (no WAV header to be found anywhere in it)
        bool riff = false;
        // (eight known bytes: four alone turn up by chance in every fortieth archive)
        const auto *raw = static_cast<const char *>(head.getData());
        for (size_t i = 0; i + 12 < head.getSize() && !riff; ++i)
            riff = (std::memcmp(raw + i, "RIFF", 4) == 0 && std::memcmp(raw + i + 8, "WAVE", 4) == 0) ||
                   (std::memcmp(raw + i, "fLaC", 4) == 0 && std::memcmp(raw + i + 5, "\0\0\x22", 3) == 0);
        std::unique_ptr<SampleLibrary> fromArc(packed ? SampleLibrary::load(stand, err2).release() : nullptr);
        int same = 0, differ = 0;
        if (fromArc != nullptr)
            for (int s = 0; s < kNumStops; ++s)
                for (int k = 0; k < kNumKeys; ++k)
                {
                    const auto &a = lib->pipes[(size_t)s][(size_t)k].sample, &b = fromArc->pipes[(size_t)s][(size_t)k].sample;
                    if (a == nullptr && b == nullptr)
                        continue;
                    if (a != nullptr && b != nullptr && a->data == b->data && a->sampleRate == b->sampleRate)
                        ++same;
                    else
                    {
                        ++differ;
                        std::cout << "  differs: stop " << s << " key " << k << " " << lib->pipes[(size_t)s][(size_t)k].file
                                  << " sizes " << (a ? (int)a->data.size() : -1) << " / " << (b ? (int)b->data.size() : -1)
                                  << " rates " << (a ? a->sampleRate : 0.0) << " / " << (b ? b->sampleRate : 0.0) << std::endl;
                        if (a && b && a->data.size() == b->data.size())
                        {
                            float md = 0.0f;
                            for (size_t i = 0; i < a->data.size(); ++i)
                                md = juce::jmax(md, std::abs(a->data[i] - b->data[i]));
                            std::cout << "  max difference " << md << std::endl;
                        }
                    }
                }
        juce::String irErr;
        Convolver::Settings ist;
        const bool irOk = fromArc != nullptr && !fromArc->irs.empty() &&
                          Convolver::create(fromArc->irs.front().file, ist, irErr) != nullptr &&
                          !fromArc->irs.front().file.existsAsFile();
        std::cout << "sample archive: " << (head.getSize() >> 20) << " MB, " << same << " pipes identical, " << differ
                  << " differ, " << (fromArc != nullptr ? (int)fromArc->irs.size() : 0) << " IRs (the first loads: "
                  << (irOk ? "yes" : "no") << "), header found " << (riff ? "yes" : "no") << ", loaded " << (fromArc ? fromArc->loadedPipes : -1) << "/" << lib->loadedPipes << ", clicks " << (fromArc ? (int)fromArc->clicksDown.size() : -1) << "/" << (int)lib->clicksDown.size() << ", wind " << (fromArc ? (int)fromArc->wind.size() : -1) << "/" << (int)lib->wind.size() << " " << packErr << err2 << irErr << std::endl;
        check(packed && !riff && fromArc != nullptr && same >= lib->loadedPipes && differ == 0 &&
                  fromArc->loadedPipes == lib->loadedPipes && fromArc->clicksDown.size() == lib->clicksDown.size() &&
                  fromArc->wind.size() == lib->wind.size() && irOk,
              "the scrambled sample archive gives the same library, read in memory (no audio visible in the file)");
        dir.deleteRecursively();
    }
    testMotor(lib, outDir);
    if (std::getenv("RYSUM_ONLY_MOTOR") != nullptr)
    {
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
        return failures;
    }
    testWindSupply(lib, outDir);
    if (std::getenv("RYSUM_ONLY_WIND") != nullptr)
    {
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
        return failures;
    }
    testModal(lib, outDir);
    if (std::getenv("RYSUM_ONLY_MODAL") != nullptr)
    {
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
        return failures;
    }
    testKeyUpJoins(lib);
    if (std::getenv("RYSUM_ONLY_KEYUP") != nullptr)
    {
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
        return failures;
    }
    testActionNoises(lib, outDir);
    if (std::getenv("RYSUM_ONLY_ACTION") != nullptr)
    {
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_DEPTH") != nullptr)
    {
        testDepth(lib);
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_LUCIER_DEMO") != nullptr)
    {
        // a demo for the ears: a slow chord progression while the generation grows from 1 to 20
        // (all wet towards the end)
        RoomParams rp;
        auto base = lucierFromRoom(rp, 0.5f, 48000.0);
        OrganEngine e;
        e.prepare(48000.0, 512);
        e.setLibrary(lib);
        EngineParams p;
        p.stopOn = {};
        p.stopOn[1] = true;
        p.stopOn[2] = true;
        p.clickLevel = 0.3f;
        p.wind = 0.1f;
        p.lucierOn = true;
        p.lucierMix = 0.35f;
        const int secs = 48;
        juce::AudioBuffer<float> all(2, 48000 * secs), b(2, 512);
        const int chords[4][4]{
            {48, 55, 60, 64}, {45, 52, 57, 60}, {41, 53, 57, 60}, {43, 50, 55, 59}};
        int lastGen = -1;
        for (int pos = 0; pos + 512 <= all.getNumSamples(); pos += 512)
        {
            const double t = pos / 48000.0;
            const float gen = 1.0f + 19.0f * (float)juce::jlimit(0.0, 1.0, t / 40.0);
            if ((int)(gen * 2) != lastGen)
            {
                lastGen = (int)(gen * 2);
                e.setLucierIR(buildLucier(*base, gen, 0.3f, (uint32_t)lastGen).ir);
            }
            p.lucierMix = 0.35f + 0.6f * (float)juce::jlimit(0.0, 1.0, t / 40.0);
            juce::MidiBuffer mb;
            const int c = (int)(t / 6.0) % 4, cPrev = (int)((t - 512 / 48000.0) / 6.0) % 4;
            if (pos == 0 || (c != cPrev && t < 42.0))
            {
                if (pos > 0)
                    for (int nn : chords[cPrev])
                        mb.addEvent(juce::MidiMessage::noteOff(1, nn), 0);
                for (int nn : chords[c])
                    mb.addEvent(juce::MidiMessage::noteOn(1, nn, (juce::uint8)90), 1);
            }
            if (t >= 42.0 && t < 42.0 + 512 / 48000.0)
                for (int nn : chords[c])
                    mb.addEvent(juce::MidiMessage::noteOff(1, nn), 0);
            e.process(b, mb, p);
            for (int ch = 0; ch < 2; ++ch)
                all.copyFrom(ch, pos, b, ch, 0, 512);
        }
        all.applyGain(0.8f / juce::jmax(0.01f, all.getMagnitude(0, all.getNumSamples())));
        auto f = outDir.getChildFile("lucier_demo.wav");
        writeWav(f, all, 48000.0);
        std::cout << "wrote " << f.getFullPathName() << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_PAVILION") != nullptr)
    {
        testPavilion(lib);
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_PIPEMOD") != nullptr)
    {
        testHelixLattice();
        testLayoutMod(lib);
        testPipeTargets(lib);
        testStopEffects(lib);
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_KALKANT") != nullptr)
    {
        testKalkantPatch(lib, outDir);
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_ERHQ") != nullptr)
    {
        testErFingerprints(lib);
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    if (std::getenv("RYSUM_ONLY_ROOMS") != nullptr)
    {
        testHighOrders(lib);
        testRoomsAndSpread(lib);
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    if (onlyInput)
    {
        testInput(lib);
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    if (onlyLucier)
    {
        testLucier(lib);
        std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                  << std::endl;
        return failures;
    }
    std::cout << "  " << lib->loadedPipes << " pipes, " << lib->substitutedPipes << " substituted, "
              << lib->clicksDown.size() << "/" << lib->clicksUp.size() << "/"
              << lib->clicksOther.size() << " clicks, " << lib->stopPulls.size() << " pulls, "
              << lib->wind.size() << " wind, "
              << std::chrono::duration<double>(loadFinished - loadStarted).count() << " s"
              << std::endl;
    for (int s = 0; s < kNumStops; ++s)
        for (int k = 0; k < kNumKeys; ++k)
        {
            const auto &p = lib->pipes[(size_t)s][(size_t)k];
            if (p.substituted)
                std::cout << "  substituted " << kStops[(size_t)s].id << " "
                          << helmholtzName(p.midi) << " <- " << p.flags.joinIntoString(", ")
                          << std::endl;
            if (!p.valid)
                std::cout << "  INVALID " << kStops[(size_t)s].id << " " << helmholtzName(p.midi)
                          << std::endl;
        }

    const double sr = 48000.0;
    const int block = 256;
    auto note = [sr](juce::MidiBuffer &mb, int midi, double on, double off)
    {
        mb.addEvent(juce::MidiMessage::noteOn(1, midi, (juce::uint8)100), (int)(on * sr));
        mb.addEvent(juce::MidiMessage::noteOff(1, midi), (int)(off * sr));
    };

    std::vector<Scene> scenes;
    { // 1. Praestant alone: a slow walk through all keys (stereo)
        Scene s{"01_praestant_scale_stereo", 0, 2, nullptr, {}, 0};
        double t = 0.2;
        for (int k = 0; k < kNumKeys; ++k)
        {
            note(s.midiAll, kPhysKeys[(size_t)k], t, t + 0.55);
            t += 0.6;
        }
        s.seconds = t + 1.5;
        s.params = [](EngineParams &p, double)
        {
            p.stopOn = {};
            p.stopOn[0] = true;
        };
        scenes.push_back(s);
    }
    { // 2. held chord, stops pulled one after another, long hold (loops!), stereo
        Scene s{"02_plenum_build_stereo", 0, 2, nullptr, {}, 14.0};
        for (int m : {48, 55, 60, 64, 67})
            note(s.midiAll, m, 0.3, 12.0);
        s.params = [](EngineParams &p, double t)
        {
            p.stopOn = {};
            for (int i = 0; i < kNumStops; ++i)
                p.stopOn[(size_t)i] = t > 0.2 + 1.3 * i;
        };
        scenes.push_back(s);
    }
    { // 3. same in AmbiX 5th order with motion
        Scene s{"03_plenum_ambix5_motion", 5, 36, nullptr, {}, 12.0};
        for (int m : {41, 53, 60, 65, 69, 72})
            note(s.midiAll, m, 0.3, 10.0);
        s.params = [](EngineParams &p, double)
        {
            p.stopOn.fill(true);
            p.motionMode.fill((int)Motion::Rotation);
            p.motionRate.fill(0.15f);
            p.motionDepth.fill(40.0f);
            p.motionMode[1] = (int)Motion::Drift;
        };
        scenes.push_back(s);
    }
    { // 4. degradation per pipe, then on the sum (stereo)
        Scene s{"04_verfall_stereo", 0, 2, nullptr, {}, 12.0};
        for (int m : {45, 52, 57, 61, 64})
            note(s.midiAll, m, 0.2, 5.5);
        for (int m : {45, 52, 57, 61, 64})
            note(s.midiAll, m, 6.2, 11.0);
        s.params = [](EngineParams &p, double t)
        {
            p.stopOn = {};
            p.stopOn[0] = p.stopOn[1] = p.stopOn[2] = true;
            p.deg.amount = 0.9f;
            p.deg.grain = 0.6f;
            p.deg.bits = 7.0f;
            p.deg.rateHz = 6000.0f;
            p.deg.wobble = 0.7f;
            p.deg.dropouts = 0.4f;
            p.deg.perPipe = t < 6.0;
        };
        scenes.push_back(s);
    }
    { // 5. stress: all stops, all 41 keys at once, AmbiX 5
        Scene s{"05_stress_all_keys_ambix5", 5, 36, nullptr, {}, 6.0};
        for (int k = 0; k < kNumKeys; ++k)
            note(s.midiAll, kPhysKeys[(size_t)k], 0.1 + 0.01 * k, 4.0);
        s.params = [](EngineParams &p, double)
        {
            p.stopOn.fill(true);
            p.motionMode.fill((int)Motion::Drift);
            p.motionRate.fill(0.3f);
            p.motionDepth.fill(60.0f);
            p.deg.amount = 0.5f;
            p.deg.perPipe = true;
        };
        scenes.push_back(s);
        Scene s2 = s;
        s2.name = "06_stress_all_keys_ambix5_clean";
        s2.params = [](EngineParams &p, double) { p.stopOn.fill(true); };
        scenes.push_back(s2);
    }

    { // 7. stop wind: Praestant slowly closed and opened again (like pulling the stop in and out)
        Scene s{"07_stopwind_sweep_stereo", 0, 2, nullptr, {}, 12.0};
        for (int m : {53, 60, 65, 69})
            note(s.midiAll, m, 0.2, 11.0);
        s.params = [](EngineParams &p, double t)
        {
            p.stopOn = {};
            p.stopOn[0] = true;
            const double x = juce::jlimit(0.0, 1.0, (t - 1.0) / 10.0); // 0..1 over 1..11 s
            p.stopWind[0] = (float)std::abs(1.0 - 2.0 * x);            // 1 -> 0 -> 1
        };
        scenes.push_back(s);
    }
    { // 8. the motor 0 -> 100 %, and gusts in the wind with it
        Scene s{"08_global_wind_ramp_stereo", 0, 2, nullptr, {}, 14.0};
        for (int m : {48, 55, 60, 64})
            note(s.midiAll, m, 0.2, 13.0);
        s.params = [](EngineParams &p, double t)
        {
            p.stopOn = {};
            p.stopOn[0] = p.stopOn[2] = true;
            p.wind = (float)juce::jlimit(0.0, 1.0, t / 12.0);
            p.windUnrest = juce::jmax(0.0f, (p.wind - 0.35f) / 0.65f);
        };
        scenes.push_back(s);
    }

    { // 9. speed glissando of a rotation, -2 Hz .. +2 Hz, first order (must stay click-free)
        Scene s{"09_rotation_glissando_ambix1", 1, 4, nullptr, {}, 12.0};
        for (int m : {57, 64, 69})
            note(s.midiAll, m, 0.2, 11.5);
        s.params = [](EngineParams &p, double t)
        {
            p.stopOn = {};
            p.stopOn[0] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.motionMode[0] = (int)Motion::Rotation;
            p.motionRate[0] = (float)(-2.0 + 4.0 * juce::jlimit(0.0, 1.0, t / 11.0));
        };
        scenes.push_back(s);
    }

    { // 13. fast: rotation glissando -10 Hz .. +10 Hz in 5th order, then jumps at 10 Hz
        Scene s{"13_fast_rotation_ambix5", 5, 36, nullptr, {}, 14.0};
        for (int m : {57, 64, 69})
            note(s.midiAll, m, 0.2, 13.5);
        s.params = [](EngineParams &p, double t)
        {
            p.stopOn = {};
            p.stopOn[0] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.motionMode[0] = (int)(t < 10.0 ? Motion::Rotation : Motion::Jumps);
            p.motionRate[0] =
                t < 10.0 ? (float)(-10.0 + 20.0 * juce::jlimit(0.0, 1.0, t / 10.0)) : 10.0f;
            p.motionDepth[0] = 90.0f;
        };
        scenes.push_back(s);
    }

    { // 10. Doppler: rotation 0.5 Hz with an elliptic orbit (closest in front)
        Scene s{"10_doppler_ellipse_stereo", 0, 2, nullptr, {}, 9.0};
        note(s.midiAll, 69, 0.2, 8.5);
        s.params = [](EngineParams &p, double)
        {
            p.stopOn = {};
            p.stopOn[0] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.motionMode[0] = (int)Motion::Rotation;
            p.motionRate[0] = 0.5f;
            p.ellipse[0] = 0.8f;
            p.doppler = 1.0f;
        };
        scenes.push_back(s);
    }
    { // 11. tremulant
        Scene s{"11_tremulant_stereo", 0, 2, nullptr, {}, 6.0};
        for (int m : {53, 60, 65, 69})
            note(s.midiAll, m, 0.2, 5.5);
        s.params = [](EngineParams &p, double)
        {
            p.stopOn = {};
            p.stopOn[1] = true;
            p.tremOn = true;
            p.tremRate = 5.5f;
            p.tremDepth = 0.8f;
        };
        scenes.push_back(s);
    }
    { // 12. freeze: chord released at 1.5 s keeps sounding, freeze off at 6 s -> fades in 2 s
        Scene s{"12_freeze_stereo", 0, 2, nullptr, {}, 10.0};
        for (int m : {57, 64, 69, 72})
            note(s.midiAll, m, 0.2, 1.5);
        s.params = [](EngineParams &p, double t)
        {
            p.stopOn = {};
            p.stopOn[0] = p.stopOn[2] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.freeze = t < 6.0;
            p.freezeSmear = 0.6f;
            p.freezeRelease = 2.0f;
        };
        scenes.push_back(s);
    }

    if (onlyWind)
        scenes.clear();
    for (auto &sc : scenes)
    {
        OrganEngine e;
        e.prepare(sr, block);
        e.setLibrary(lib);
        double rt = 0;
        int maxV = 0;
        auto b = render(e, sc, sr, block, rt, maxV);
        bool finite = true;
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int i = 0; i < b.getNumSamples(); ++i)
                if (!std::isfinite(b.getSample(c, i)))
                {
                    finite = false;
                    break;
                }
        const float peak = b.getMagnitude(0, b.getNumSamples());
        const float rms0 = b.getRMSLevel(0, 0, b.getNumSamples());
        std::cout << sc.name << ": peak " << juce::Decibels::gainToDecibels(peak)
                  << " dBFS, rms ch0 " << juce::Decibels::gainToDecibels(rms0) << " dB, " << rt
                  << "x realtime, max voices " << maxV << std::endl;
        check(finite, sc.name + " finite");
        check(peak > 0.001f, sc.name + " not silent");
        // the 328-voice stress scene with per-pipe degradation is a worst case; on slow test
        // machines it may sit just below 1x
        check(rt > (sc.name.startsWith("05_stress") ? 0.7 : 1.0),
              sc.name + " faster than realtime");
        writeWav(outDir.getChildFile(sc.name + ".wav"), b, sr);
        if (sc.name.startsWith("12_freeze"))
        {
            const float held = b.getRMSLevel(0, (int)(4.0 * sr), (int)(1.0 * sr));
            const float after = b.getRMSLevel(0, (int)(9.0 * sr), (int)(0.9 * sr));
            std::cout << "  freeze: rms 4-5 s " << juce::Decibels::gainToDecibels(held)
                      << " dB, 9-10 s " << juce::Decibels::gainToDecibels(after) << " dB"
                      << std::endl;
            check(held > 0.01f && after < held * 0.01f,
                  "freeze holds after release and fades when switched off");
        }
    }
    // pitch check at a different host sample rate: Praestant a' must stay at its recorded pitch,
    // the substituted Gedackt f must land on meantone f
    if (!onlyWind)
        for (double hostSr : {44100.0, 48000.0, 96000.0})
            for (auto [stop, midi] : {std::pair<int, int>{0, 69}, std::pair<int, int>{1, 53},
                                      std::pair<int, int>{kPraestant16, 69}})
            {
                OrganEngine e;
                e.prepare(hostSr, 512);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[(size_t)stop] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                juce::AudioBuffer<float> b(2, 512), all(1, (int)(hostSr * 2));
                for (int pos = 0; pos < all.getNumSamples(); pos += 512)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, midi, (juce::uint8)100), 0);
                    e.process(b, mb, p);
                    all.copyFrom(0, pos, b, 0, 0, juce::jmin(512, all.getNumSamples() - pos));
                }
                // autocorrelation pitch on 0.5..1.5 s
                const float *x = all.getReadPointer(0) + (int)(0.5 * hostSr);
                const int N = (int)hostSr;
                const double f0nom =
                    meantoneHz(midi) *
                    (stop == kPraestant16 ? 0.5 : 1.0); // the 16' sounds an octave lower
                int bestLag = 0;
                double best = -1e9;
                for (int lag = (int)(hostSr / (f0nom * 1.1)); lag <= (int)(hostSr / (f0nom / 1.1));
                     ++lag)
                {
                    double s = 0;
                    for (int i = 0; i < N - lag; ++i)
                        s += (double)x[i] * x[i + lag];
                    if (s > best)
                    {
                        best = s;
                        bestLag = lag;
                    }
                }
                // parabolic refinement
                auto ac = [&](int lag)
                {
                    double s = 0;
                    for (int i = 0; i < N - lag; ++i)
                        s += (double)x[i] * x[i + lag];
                    return s;
                };
                const double y0 = ac(bestLag - 1), y1 = ac(bestLag), y2 = ac(bestLag + 1);
                const double lagF = bestLag + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2);
                const double f = hostSr / lagF;
                const double cents = 1200.0 * std::log2(f / f0nom);
                std::cout << "pitch " << kStops[(size_t)stop].id << " " << helmholtzName(midi)
                          << " @" << hostSr << ": " << f << " Hz (" << cents << " ct vs meantone)"
                          << std::endl;
                check(std::abs(cents) < 8.0, "pitch within 8 ct of meantone");
            }

    {
        auto measure = [&](int temperament, double pitchCents, int midi = 60, double expectHz = 0.0)
        {
            OrganEngine e;
            e.prepare(48000.0, 512);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            p.stopOn[0] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.tuning = makeKeyTuning(temperament);
            p.pitchCents = (float)pitchCents;
            juce::AudioBuffer<float> b(2, 512), all(1, 96000);
            for (int pos = 0; pos < all.getNumSamples(); pos += 512)
            {
                juce::MidiBuffer mb;
                if (pos == 0)
                    mb.addEvent(juce::MidiMessage::noteOn(1, midi, (juce::uint8)100), 0);
                e.process(b, mb, p);
                all.copyFrom(0, pos, b, 0, 0, juce::jmin(512, all.getNumSamples() - pos));
            }
            const float *x = all.getReadPointer(0) + 24000;
            const int N = 48000;
            if (expectHz <= 0.0)
                expectHz = 265.0;
            auto ac = [&](int lag)
            {
                double s2 = 0;
                for (int i = 0; i < N - lag; ++i)
                    s2 += (double)x[i] * x[i + lag];
                return s2;
            };
            int best = 0;
            double bv = -1e9;
            for (int lag = (int)(48000.0 / (expectHz * 1.15));
                 lag <= (int)(48000.0 / (expectHz / 1.15)); ++lag)
            {
                const double v = ac(lag);
                if (v > bv)
                {
                    bv = v;
                    best = lag;
                }
            }
            const double y0 = ac(best - 1), y1 = ac(best), y2 = ac(best + 1);
            return 48000.0 / (best + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2));
        };
        {
            // exotic tunings: a' is the reference (444.5 Hz as recorded)
            const double a1 = measure(0, 0, 69, 444.5);
            struct Case
            {
                int t, midi;
                double cents;
                const char *what;
            };
            const Case cases[]{
                {14, 70, 1200.0 / 31.0, "31-EDO step: b-flat' one 31st above a'"},
                {14, 66, -3 * 1200.0 / 31.0, "31-EDO step: 3 steps below a'"},
                {7, 64, 1200.0 * std::log2((5.0 / 4.0) / (5.0 / 3.0)),
                 "just intonation: e' = 5/4 over c, a' = 5/3"},
                {9, 70, 1200.0 * std::log2(28.0 / 27.0), "harmonic series: b-flat' = 7th partial"},
                {13, 64, 350.0 - 900.0, "Maqam Rast: e' a quarter tone low"},
                {17, 60, -9 * 1200.0 * std::log2(3.0) / 13.0, "Bohlen-Pierce: 9 steps below a'"}};
            for (auto &c : cases)
            {
                const double want = a1 * std::pow(2.0, c.cents / 1200.0);
                const double got = measure(c.t, 0, c.midi, want);
                const double err = 1200.0 * std::log2(got / want);
                std::cout << "tuning " << c.what << ": " << got << " Hz (want " << want << ", "
                          << err << " ct)" << std::endl;
                check(std::abs(err) < 3.0, juce::String("tuning: ") + c.what);
            }
            // step tunings use the nearest recorded pipe: inside the organ's range no pipe moves
            // more than ~70 ct
            const auto q = makeKeyTuning(14);
            float worst = 0;
            for (int k = 0; k < kNumKeys; ++k)
                worst = std::max(worst, std::abs(q.cents[(size_t)k]));
            std::cout << "31-EDO step: largest shift of a pipe " << worst << " ct" << std::endl;
            check(worst < 80.0f, "31-EDO step tuning picks the nearest pipes");
        }
        const double mt = measure(0, 0), eq = measure(6, 0), up = measure(0, 100);
        const double dEq = 1200 * std::log2(eq / mt), dUp = 1200 * std::log2(up / mt);
        std::cout << "tuning c': meantone " << mt << " Hz, equal " << eq << " Hz (" << dEq
                  << " ct), +100 ct " << dUp << " ct" << std::endl;
        check(std::abs(dEq - (-10.3)) < 1.0, "equal temperament moves c' by -10.3 ct");
        check(std::abs(dUp - 100.0) < 1.0, "pitch +100 ct");
    }
    {
        // tempo sync: phase locked to the host position
        OrganEngine e;
        e.prepare(48000.0, 512);
        EngineParams p;
        p.sync = true;
        p.playing = true;
        p.bpm = 90;
        p.ppq = 8.0;
        p.motionRate[2] = 0.25f;
        juce::AudioBuffer<float> b(2, 512);
        juce::MidiBuffer mb;
        e.process(b, mb, p);
        const double expect = 0.25 * (8.0 + 512.0 / 48000.0 * 90.0 / 60.0) * 0.5;
        check(std::abs(e.motionPhase[2].load() - expect) < 1.0e-9,
              "tempo sync: phase follows the host position");
    }

    // ---------------- wind model 2: a starving pipe whistles, stutters and hisses ----------------
    {
        const double wsr = 48000.0;
        auto renderWind = [&](int stop, int model, std::vector<int> midis,
                              std::function<float(double)> windAt, double secs)
        {
            OrganEngine e;
            e.prepare(wsr, 256);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            p.stopOn[(size_t)stop] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.stopPull = 0;
            p.windModel = model;
            juce::AudioBuffer<float> b(2, 256), all(2, (int)(wsr * secs));
            auto t0 = std::chrono::high_resolution_clock::now();
            for (int pos = 0; pos < all.getNumSamples(); pos += 256)
            {
                juce::MidiBuffer mb;
                if (pos == 0)
                    for (int m : midis)
                        mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
                p.stopWind[(size_t)stop] = windAt(pos / wsr);
                e.process(b, mb, p);
                for (int c = 0; c < 2; ++c)
                    all.copyFrom(c, pos, b, c, 0, juce::jmin(256, all.getNumSamples() - pos));
            }
            const double took =
                std::chrono::duration<double>(std::chrono::high_resolution_clock::now() - t0)
                    .count();
            return std::make_pair(all, secs / took);
        };
        auto highpassed = [&](const juce::AudioBuffer<float> &b)
        {
            std::vector<float> y((size_t)b.getNumSamples());
            juce::IIRFilter f1, f2;
            f1.setCoefficients(juce::IIRCoefficients::makeHighPass(wsr, 2500.0));
            f2.setCoefficients(juce::IIRCoefficients::makeHighPass(wsr, 2500.0));
            for (int i = 0; i < b.getNumSamples(); ++i)
                y[(size_t)i] =
                    f2.processSingleSampleRaw(f1.processSingleSampleRaw(b.getSample(0, i)));
            return y;
        };
        auto rmsDb = [&](const float *x, int n)
        {
            double s = 0;
            for (int i = 0; i < n; ++i)
                s += (double)x[i] * x[i];
            return 10.0 * std::log10(s / juce::jmax(1, n) + 1e-30);
        };
        auto starve = [](double t) { return t < 2.0 ? 1.0f : 0.12f; };
        for (int stop : {0, 1, 6})
        {
            const std::vector<int> chord{53, 60, 65};
            auto [m0, rt0] = renderWind(stop, 0, chord, starve, 8.0);
            auto [m1, rt1] = renderWind(stop, 1, chord, starve, 8.0);
            const juce::String id = kStops[(size_t)stop].id;
            writeWav(outDir.getChildFile("46_wind2_" + id + ".wav"), m1, wsr);
            // full wind: the new model changes nothing
            float maxDiff = 0.0f;
            for (int i = 0; i < (int)(1.9 * wsr); ++i)
                maxDiff = std::max(maxDiff, std::abs(m0.getSample(0, i) - m1.getSample(0, i)));
            check(maxDiff == 0.0f,
                  "wind model 2 at full wind is identical to the classic model (" + id + ")");
            bool finite = true;
            for (int i = 0; i < m1.getNumSamples(); ++i)
                finite = finite && std::isfinite(m1.getSample(0, i));
            check(finite, "wind model 2 finite (" + id + ")");
            const auto h0 = highpassed(m0), h1 = highpassed(m1);
            const int a = (int)(3.0 * wsr), n = (int)(5.0 * wsr);
            const double full = rmsDb(m0.getReadPointer(0) + (int)(0.8 * wsr), (int)wsr);
            const double low0 = rmsDb(m0.getReadPointer(0) + a, n),
                         low1 = rmsDb(m1.getReadPointer(0) + a, n);
            const double hf0 = rmsDb(h0.data() + a, n), hf1 = rmsDb(h1.data() + a, n);
            std::cout << "wind model 2 " << id << ": full wind " << full
                      << " dB; at 12 % wind classic " << low0 << " dB, new " << low1
                      << " dB; above 2.5 kHz classic " << hf0 << " dB, new " << hf1 << " dB; "
                      << rt1 << "x realtime" << std::endl;
            check(hf1 > hf0 + 2.0, "wind model 2 adds breath above the pipe at low wind (" + id + ")");
            check(low1 < full - 6.0,
                  "a starving pipe stays quieter than at full wind (" + id + ")");
        }
        // the edge tone of one pipe: strongest spectral peak above 1.2 kHz in a 4096-sample frame
        auto edgePeak = [&](const float *x, double lo = 1200.0,
                            double hi = 10000.0) -> std::pair<double, double>
        {
            juce::dsp::FFT fft(12);
            std::vector<float> b(8192, 0.0f);
            for (int i = 0; i < 4096; ++i)
                b[(size_t)i] = x[i] * (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi *
                                                              (float)i / 4096.0f));
            fft.performFrequencyOnlyForwardTransform(b.data(), true);
            int best = 0;
            float bv = 0.0f;
            for (int k = (int)(lo * 4096 / wsr); k < (int)(hi * 4096 / wsr); ++k)
                if (b[(size_t)k] > bv)
                {
                    bv = b[(size_t)k];
                    best = k;
                }
            const double y0 = b[(size_t)best - 1], y1 = b[(size_t)best], y2 = b[(size_t)best + 1];
            const double kf = best + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2);
            return {kf * wsr / 4096.0, 20.0 * std::log10(bv + 1e-12)};
        };
        {
            // (to listen to: one pipe at a steady low wind, and with the wind sinking)
            auto [b, rt] =
                renderWind(0, 1, {60}, [](double t) { return t < 1.0 ? 1.0f : 0.22f; }, 8.0);
            writeWav(outDir.getChildFile("46_wind2_steady_c1.wav"), b, wsr);
            auto [c, rt2] = renderWind(
                0, 1, {60}, [](double t)
                { return (float)juce::jlimit(0.06, 1.0, 0.5 - 0.06 * (t - 1.0)); }, 8.0);
            writeWav(outDir.getChildFile("46_wind2_falling_c1.wav"), c, wsr);
            juce::ignoreUnused(rt, rt2, edgePeak);
        }
        {
            // The mouth tone itself (the model alone, without the pipe - through the engine the
            // pipe's own partials lie where it is). What is measured of a stretch of it: where its
            // weight lies (the middle of the band around its strongest line), how
            // loud it is, and how far its strongest line stands above its neighbourhood - a clean
            // whistle would stand 30 dB and more above it, breath stays far below.
            struct Mouth
            {
                double hz = 0, db = 0, lineDb = 0;
            };
            auto mouth = [&](uint32_t noiseSeed, uint32_t pipeSeed, float f0, float w0, float w1,
                             double seconds, double from, double to)
            {
                WindChaos ch;
                ch.reset(noiseSeed, pipeSeed, f0, (float)wsr);
                const int n = (int)(seconds * wsr);
                std::vector<float> x((size_t)n + 8192, 0.0f);
                for (int i = 0; i < n; ++i)
                {
                    const float w = w0 + (w1 - w0) * (float)i / (float)n;
                    if ((i & 15) == 0)
                        ch.control(w, f0, false, false, true, (float)wsr);
                    x[(size_t)i] = ch.idle ? 0.0f : ch.sample();
                }
                juce::dsp::FFT fft(12);
                std::vector<double> pw(2048, 0.0);
                double e = 0;
                int cnt = 0;
                for (int at = (int)(from * wsr); at + 4096 <= (int)(to * wsr); at += 2048)
                {
                    std::vector<float> b(8192, 0.0f);
                    for (int i = 0; i < 4096; ++i)
                    {
                        b[(size_t)i] = x[(size_t)(at + i)] *
                                       (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi *
                                                               (float)i / 4096.0f));
                        e += (double)x[(size_t)(at + i)] * x[(size_t)(at + i)];
                        ++cnt;
                    }
                    fft.performFrequencyOnlyForwardTransform(b.data(), true);
                    for (int k = 0; k < 2048; ++k)
                        pw[(size_t)k] += (double)b[(size_t)k] * b[(size_t)k];
                }
                Mouth m;
                double sw = 0, sl = 0;
                int best = 0;
                const int k0 = (int)(150.0 * 4096 / wsr), k1 = (int)(9000.0 * 4096 / wsr);
                for (int k = k0; k < k1; ++k)
                {
                    sw += pw[(size_t)k];
                    sl += pw[(size_t)k] * std::log2((double)k * wsr / 4096.0);
                    if (pw[(size_t)k] > pw[(size_t)best])
                        best = k;
                }
                {
                    // (the mouth tone's own band: the weight around the strongest line - the pipe's
                    // general breath lies beside it and grows as the wind sinks)
                    sw = sl = 0;
                    for (int k = juce::jmax(k0, (int)(best / 1.12)); k <= juce::jmin(k1 - 1, (int)(best * 1.12)); ++k)
                    {
                        sw += pw[(size_t)k];
                        sl += pw[(size_t)k] * std::log2((double)k * wsr / 4096.0);
                    }
                }
                m.hz = std::exp2(sl / juce::jmax(1e-30, sw));
                m.db = 10.0 * std::log10(e / juce::jmax(1, cnt) + 1e-30);
                double around = 0;
                int na = 0;
                for (int k = juce::jmax(k0, best - 60); k < juce::jmin(k1, best + 60); ++k)
                    if (std::abs(k - best) > 3)
                    {
                        around += pw[(size_t)k];
                        ++na;
                    }
                m.lineDb = 10.0 * std::log10(pw[(size_t)best] / juce::jmax(1e-30, around / juce::jmax(1, na)));
                return m;
            };
            auto cents = [](double a, double b) { return 1200.0 * std::log2(a / b); };
            const float c1 = 262.0f;
            const uint32_t pipeC = 12345u, pipeE = 12349u;
            // a steady wind: it stays where it is and as loud as it is (first half against second)
            const auto s1 = mouth(1, pipeC, c1, 0.22f, 0.22f, 9.0, 1.0, 5.0),
                       s2 = mouth(1, pipeC, c1, 0.22f, 0.22f, 9.0, 5.0, 9.0);
            std::cout << "wind model 2, the mouth tone of c' at a steady 22 % wind: around " << s1.hz
                      << " Hz, later " << s2.hz << " Hz (" << cents(s2.hz, s1.hz) << " ct), level "
                      << s1.db << " / " << s2.db << " dB; its strongest line " << s1.lineDb
                      << " dB above its surroundings" << std::endl;
            check(std::abs(cents(s2.hz, s1.hz)) < 60.0 && std::abs(s2.db - s1.db) < 1.5,
                  "wind model 2: steady wind -> the mouth tone stays where it is");
            check(s1.hz > 1.5 * c1 && s1.hz < 9.0 * c1,
                  "wind model 2: the mouth tone lies a few partials above the pipe's note");
            check(s1.lineDb > 6.0 && s1.lineDb < 24.0,
                  "wind model 2: the mouth tone is breath with a core of tone, not a clean whistle");
            // the same pipe again (another note, other noise): the same mouth tone
            const auto again = mouth(977, pipeC, c1, 0.22f, 0.22f, 9.0, 1.0, 9.0),
                       whole = mouth(1, pipeC, c1, 0.22f, 0.22f, 9.0, 1.0, 9.0);
            std::cout << "wind model 2, c' struck twice: " << whole.hz << " / " << again.hz << " Hz"
                      << std::endl;
            check(std::abs(cents(again.hz, whole.hz)) < 60.0,
                  "wind model 2: the same pipe has the same mouth tone every time");
            // the wind sinks: it comes down and gets quieter
            const auto early = mouth(1, pipeC, c1, 0.28f, 0.05f, 8.0, 0.5, 2.5),
                       late = mouth(1, pipeC, c1, 0.28f, 0.05f, 8.0, 5.0, 7.0);
            std::cout << "wind model 2, c' with falling wind: " << early.hz << " Hz " << early.db
                      << " dB -> " << late.hz << " Hz " << late.db << " dB" << std::endl;
            check(late.hz < early.hz * 0.85 && late.db < early.db - 3.0,
                  "wind model 2: falling wind -> the mouth tone comes down and fades");
            // another pipe: another mouth tone
            const auto other = mouth(1, pipeE, 330.0f, 0.22f, 0.22f, 9.0, 1.0, 9.0);
            std::cout << "wind model 2, e' at 22 % wind: " << other.hz << " Hz (c' " << whole.hz
                      << " Hz)" << std::endl;
            check(std::abs(cents(other.hz / 330.0, whole.hz / (double)c1)) > 50.0,
                  "wind model 2: neighbouring pipes have their own mouth tones");
        }
        {
            // 18 pipes starving at once
            std::vector<int> many;
            for (int k = 0; k < 18; ++k)
                many.push_back(kPhysKeys[(size_t)(k * 2)]);
            auto [b, rt] = renderWind(
                0, 1, many, [](double t)
                { return (float)juce::jlimit(0.0, 1.0, 1.0 - t / 4.0) * 0.9f + 0.05f; }, 6.0);
            writeWav(outDir.getChildFile("46_wind2_sweep_18_pipes.wav"), b, wsr);
            std::cout << "wind model 2, 18 pipes sweeping down: " << rt << "x realtime, peak "
                      << juce::Decibels::gainToDecibels(b.getMagnitude(0, b.getNumSamples()))
                      << " dBFS" << std::endl;
            check(rt > 1.0, "wind model 2 with 18 pipes faster than realtime");
        }
        // ---------------- free tuning (Scala, MTS-ESP) and the new modulation sources
        // ----------------
        {
            // Scala parser
            {
                ScalaTuning t;
                juce::String err;
                const bool ok = ScalaTuning::parseScl(
                    "! test.scl\n!\n31-EDO\n 31\n!\n" +
                        []
                        {
                            juce::String s;
                            for (int i = 1; i <= 31; ++i)
                                s << juce::String(1200.0 * i / 31.0, 5) << "\n";
                            return s;
                        }(),
                    t, err);
                const auto f = t.frequencies();
                const double c70 = 1200.0 * std::log2(f[70] / f[69]),
                             c38 = 1200.0 * std::log2(f[69 + 31] / f[69]);
                std::cout << "scala: 31edo parsed " << ok << ", C4 " << f[60] << " Hz, one step "
                          << c70 << " ct, 31 steps " << c38 << " ct" << std::endl;
                check(ok && std::abs(f[60] - kScalaDefaultReferenceHz) < 1e-6 &&
                          std::abs(c70 - 1200.0 / 31.0) < 1e-3 &&
                          std::abs(c38 - 1200.0) < 1e-3,
                      "scala: 31edo, degree zero at C4 from 12edo A4 = 440 Hz");
                ScalaTuning j;
                juce::String e2;
                const bool ok2 =
                    ScalaTuning::parseScl("just\n7\n9/8\n5/4\n4/3\n3/2\n5/3\n15/8\n2/1\n", j, e2) &&
                    ScalaTuning::parseKbm(
                        "! white keys "
                        "only\n12\n0\n127\n60\n69\n440.0\n7\n0\nx\n1\nx\n2\n3\nx\n4\nx\n5\nx\n6\n",
                        j, e2);
                const auto g = j.frequencies();
                std::cout << "scala: just C major on the white keys: c' " << g[60] << ", e' "
                          << g[64] << ", g' " << g[67] << ", c'' " << g[72] << ", c#' " << g[61]
                          << std::endl;
                check(ok2 && std::abs(g[69] - 440.0) < 1e-6 &&
                          std::abs(g[64] / g[60] - 1.25) < 1e-9 &&
                          std::abs(g[67] / g[60] - 1.5) < 1e-9 &&
                          std::abs(g[72] / g[60] - 2.0) < 1e-9 && g[61] == 0.0,
                      "scala: ratios, .kbm with unmapped keys and reference frequency");
                const bool customReference = ScalaTuning::parseKbm(
                    "0\n0\n127\n55\n57\n432.1255\n0\n", j, e2);
                check(customReference && j.middleNote == 55 && j.refNote == 57 &&
                          std::abs(j.frequencies()[57] - 432.1255) < 1.0e-9,
                      "scala: KBM reference note and frequency are independent of the middle note");
                j.clearKbm();
                check(!j.hasKbm && j.middleNote == 60 && j.refNote == 60 &&
                          std::abs(j.frequencies()[60] - kScalaDefaultReferenceHz) < 1.0e-9,
                      "scala: removing KBM restores the C4 reference");
                ScalaTuning bad;
                juce::String e3;
                check(!ScalaTuning::parseScl("bad\n3\n100.0\n", bad, e3) && e3.isNotEmpty(),
                      "scala: a broken file is refused with a message");
            }
            // free tuning in the engine
            auto pitchOf = [&](const juce::AudioBuffer<float> &b, double f0)
            {
                const float *x = b.getReadPointer(0) + (int)(0.6 * 48000);
                const int N = 24000;
                auto ac = [&](int lag)
                {
                    double s2 = 0;
                    for (int i = 0; i < N - lag; ++i)
                        s2 += (double)x[i] * x[i + lag];
                    return s2;
                };
                int best = 0;
                double bv = -1e18;
                for (int lag = (int)(48000.0 / (f0 * 1.1)); lag <= (int)(48000.0 / (f0 / 1.1));
                     ++lag)
                {
                    const double v = ac(lag);
                    if (v > bv)
                    {
                        bv = v;
                        best = lag;
                    }
                }
                const double y0 = ac(best - 1), y1 = ac(best), y2 = ac(best + 1);
                return 48000.0 / (best + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2));
            };
            NoteTable table;
            for (int ch = 0; ch < 16; ++ch)
                for (int n = 0; n < 128; ++n)
                {
                    table.hz[(size_t)(ch * 128 + n)] =
                        (float)(kA4 * std::pow(2.0, (n - 69 + ch * 0.5) / 31.0 *
                                                        1.0)); // 31-EDO, channel 2 half a step up
                    table.mapped[(size_t)(ch * 128 + n)] = n == 72 ? 0 : 1;
                }
            auto play = [&](std::vector<std::pair<int, int>> notes,
                            std::function<void(EngineParams &)> setup, double secs,
                            int *voices = nullptr)
            {
                OrganEngine e;
                e.prepare(48000.0, 512);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.notes = &table;
                setup(p);
                juce::AudioBuffer<float> b(2, 512), all(1, (int)(48000 * secs));
                for (int pos = 0; pos < all.getNumSamples(); pos += 512)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        for (auto [ch, n] : notes)
                            mb.addEvent(juce::MidiMessage::noteOn(ch, n, (juce::uint8)100), 0);
                    e.process(b, mb, p);
                    if (voices != nullptr && pos == 512 * 10)
                        *voices = e.activeVoices.load();
                    all.copyFrom(0, pos, b, 0, 0, juce::jmin(512, all.getNumSamples() - pos));
                }
                return all;
            };
            auto none = [](EngineParams &) {};
            double worst = 0;
            for (int n : {60, 69, 70, 71, 80})
            {
                const double want = table.hz[(size_t)n];
                const double got = pitchOf(play({{1, n}}, none, 1.5), want);
                worst = std::max(worst, std::abs(1200.0 * std::log2(got / want)));
            }
            int v2 = 0, vUnmapped = 0, vFar = 0, vCh = 0;
            play({{1, 69}, {1, 70}}, none, 0.5, &v2); // 38.7 ct apart: the same pipe, two voices
            play({{1, 72}}, none, 0.5, &vUnmapped);
            play({{1, 127}}, none, 0.5, &vFar); // 31-EDO note 127: 22 ct below a'' + 1 oct ->
                                                // shifted from a'' (allowed: up to 2 octaves)
            play({{1, 60}, {2, 60}}, none, 0.5, &vCh);
            const double gotCh2 = pitchOf(play({{2, 69}}, none, 1.5), table.hz[128 + 69]);
            const double errCh2 = 1200.0 * std::log2(gotCh2 / table.hz[128 + 69]);
            std::cout << "free tuning (31-EDO table): worst pitch error " << worst
                      << " ct; a' + one step together: " << v2
                      << " voices; unmapped note: " << vUnmapped << "; far above: " << vFar
                      << "; same note on two channels: " << vCh << " voices, channel 2 error "
                      << errCh2 << " ct" << std::endl;
            check(worst < 5.0, "free tuning: every MIDI note sounds at its own pitch (within the "
                               "recordings' own accuracy)");
            check(v2 == 2, "free tuning: two notes on one pipe sound as two voices");
            check(vUnmapped == 0, "free tuning: unmapped notes stay silent");
            check(vCh == 2 && std::abs(errCh2) < 3.0,
                  "free tuning: MIDI channels have their own pitches (multi-channel tables)");
            // velocity and pitch wheel as modulation sources
            auto levelAt = [&](int vel)
            {
                OrganEngine e;
                e.prepare(48000.0, 512);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.mod.routes[0] = {srcVelocity, tgtLevel, 0.3f};
                juce::AudioBuffer<float> b(2, 512);
                double en = 0;
                for (int pos = 0; pos < 48000; pos += 512)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)vel), 0);
                    e.process(b, mb, p);
                    if (pos > 24000)
                        en += b.getRMSLevel(0, 0, 512);
                }
                return juce::Decibels::gainToDecibels((float)en);
            };
            const float soft = levelAt(20), hard = levelAt(127);
            OrganEngine e;
            e.prepare(48000.0, 512);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            p.stopOn[0] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.stopPull = 0;
            p.mod.routes[0] = {srcPitchWheel, tgtPitch, 1.0f / 6.0f}; // full wheel = +2 semitones
            juce::AudioBuffer<float> b(2, 512), all(1, 72000);
            for (int pos = 0; pos < all.getNumSamples(); pos += 512)
            {
                juce::MidiBuffer mb;
                if (pos == 0)
                    mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)100), 0);
                if (pos == 0)
                    mb.addEvent(juce::MidiMessage::pitchWheel(1, 16383), 1);
                e.process(b, mb, p);
                all.copyFrom(0, pos, b, 0, 0, juce::jmin(512, all.getNumSamples() - pos));
            }
            const double bent =
                1200.0 * std::log2(pitchOf(all, kA4 * std::pow(2.0, 2.0 / 12.0)) / kA4);
            std::cout << "modulation: velocity 20 -> " << soft << " dB, 127 -> " << hard
                      << " dB; pitch wheel up: " << bent << " ct" << std::endl;
            check(hard - soft > 8.0f, "modulation source: key velocity");
            check(std::abs(bent - 200.0) < 4.0, "modulation source: pitch wheel");

            // MPE: two notes on their own channels; channel 2 bends its note +2 semitones (range
            // 48), channel 3 stays; pressure on channel 3 makes only that note louder; MPE off: the
            // same bend does nothing to the pitch
            auto mpePlay = [&](bool mpe, int onlyCh,
                               std::function<void(juce::MidiBuffer &, int)> extra,
                               EngineParams *out = nullptr)
            {
                OrganEngine mpeEngine;
                mpeEngine.prepare(48000.0, 512);
                mpeEngine.setLibrary(lib);
                EngineParams mpeParams;
                mpeParams.stopOn = {};
                mpeParams.stopOn[0] = true;
                mpeParams.clickLevel = 0;
                mpeParams.releaseClick = 0;
                mpeParams.wind = 0;
                mpeParams.stopPull = 0;
                mpeParams.mpe = mpe;
                mpeParams.mpeBendRange = 48.0f;
                mpeParams.mod.routes[0] = {srcPressure, tgtLevel, 0.4f};
                if (out != nullptr)
                    *out = mpeParams;
                juce::AudioBuffer<float> blockBuffer(2, 512), rendered(1, 72000);
                for (int pos = 0; pos < rendered.getNumSamples(); pos += 512)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                    {
                        if (onlyCh == 0 || onlyCh == 2)
                            mb.addEvent(juce::MidiMessage::noteOn(2, 69, (juce::uint8)100), 0);
                        if (onlyCh == 0 || onlyCh == 3)
                            mb.addEvent(juce::MidiMessage::noteOn(3, 57, (juce::uint8)100), 0);
                    }
                    extra(mb, pos);
                    mpeEngine.process(blockBuffer, mb, mpeParams);
                    rendered.copyFrom(0, pos, blockBuffer, 0, 0,
                                      juce::jmin(512, rendered.getNumSamples() - pos));
                }
                return rendered;
            };
            const int bend2 = 8192 + juce::roundToInt(8191.0 * 2.0 / 48.0);
            auto bendCh2 = [&](juce::MidiBuffer &mb, int pos)
            {
                if (pos == 4096)
                    mb.addEvent(juce::MidiMessage::pitchWheel(2, bend2), 0);
            };
            const double mpeBent = 1200.0 * std::log2(pitchOf(mpePlay(true, 2, bendCh2),
                                                              kA4 * std::pow(2.0, 2.0 / 12.0)) /
                                                      kA4);
            const double other =
                1200.0 * std::log2(pitchOf(mpePlay(true, 3, bendCh2), kA4 / 2.0) / (kA4 / 2.0));
            const double offBent =
                1200.0 * std::log2(pitchOf(mpePlay(false, 2, bendCh2), kA4) / kA4);
            auto rmsLate = [](const juce::AudioBuffer<float> &buffer)
            { return juce::Decibels::gainToDecibels(buffer.getRMSLevel(0, 36000, 30000)); };
            auto press3 = [&](juce::MidiBuffer &mb, int pos)
            {
                if (pos == 4096)
                    mb.addEvent(juce::MidiMessage::channelPressureChange(3, 127), 0);
            };
            const float quiet2 = rmsLate(mpePlay(true, 2, [](juce::MidiBuffer &, int) {})),
                        pressed2 = rmsLate(mpePlay(true, 2, press3));
            const float quiet3 = rmsLate(mpePlay(true, 3, [](juce::MidiBuffer &, int) {})),
                        pressed3 = rmsLate(mpePlay(true, 3, press3));
            auto polyAt = [&](juce::MidiBuffer &mb, int pos)
            {
                if (pos == 4096)
                    mb.addEvent(juce::MidiMessage::aftertouchChange(3, 57, 127), 0);
            };
            const float poly3 = rmsLate(mpePlay(false, 3, polyAt));
            const float plain3 = rmsLate(mpePlay(false, 3, [](juce::MidiBuffer &, int) {}));
            std::cout << "MPE: channel 2 bent +2 HT -> " << mpeBent
                      << " ct; channel 3 note meanwhile " << other << " ct; MPE off: " << offBent
                      << " ct; pressure on ch 3: ch 2 note " << pressed2 - quiet2
                      << " dB, ch 3 note " << pressed3 - quiet3 << " dB; poly aftertouch (MPE off) "
                      << poly3 - plain3 << " dB" << std::endl;
            check(std::abs(mpeBent - 200.0) < 5.0 && std::abs(other) < 5.0,
                  "MPE: every note channel bends its own note");
            check(std::abs(offBent) < 5.0, "MPE off: pitch bend does not bend (unchanged)");
            check(std::abs(pressed2 - quiet2) < 0.5f && pressed3 - quiet3 > 6.0f,
                  "MPE: pressure modulates only its own note");
            check(poly3 - plain3 > 6.0f, "polyphonic aftertouch as pressure");
        }

        testLucier(lib);
        testInput(lib);
        testHighOrders(lib);
        testRoomsAndSpread(lib);
        testKalkantPatch(lib, outDir);
        testHelixLattice();
        testLayoutMod(lib);
        testPipeTargets(lib);
        testStopEffects(lib);
        testPavilion(lib);

        // ---------------- motion: ellipse shape, drawn paths, hard jumps ----------------
        {
            // ellipse: near side where the direction says, 1 or 2 near sides, tilt
            auto distAt = [](float az, float dir, int lobes, float tilt, float &el)
            {
                MotionShape sh;
                sh.ellipse = 0.5f;
                sh.ellipseDir = dir;
                sh.ellipseLobes = lobes;
                sh.ellipseTilt = tilt;
                const Pos p = applyMotion({az, 10.0f, 6.0f}, Motion::Static, 0.0, 0.0f, 1u, sh);
                el = p.el;
                return p.dist;
            };
            float el = 0;
            const float near1 = distAt(90, 90, 1, 0, el), far1 = distAt(-90, 90, 1, 0, el),
                        side1 = distAt(0, 90, 1, 0, el);
            const float n2a = distAt(90, 90, 2, 0, el), n2b = distAt(-90, 90, 2, 0, el),
                        s2 = distAt(0, 90, 2, 0, el);
            float elNear = 0, elFar = 0;
            distAt(30, 30, 1, 20, elNear);
            distAt(-150, 30, 1, 20, elFar);
            MotionShape old;
            old.ellipse = 0.5f;
            const float oldFormula = 6.0f * (1.0f - 0.5f * std::cos(juce::degreesToRadians(10.0f)) *
                                                        std::cos(juce::degreesToRadians(40.0f)));
            const float now =
                applyMotion({40.0f, 10.0f, 6.0f}, Motion::Static, 0.0, 0.0f, 1u, old).dist;
            std::cout << "ellipse: dir 90: near " << near1 << " m, far " << far1 << " m, side "
                      << side1 << "; two near sides " << n2a << " / " << n2b << ", side " << s2
                      << "; tilt 20: near side el " << elNear << ", far side " << elFar
                      << std::endl;
            check(near1 < side1 && side1 < far1, "ellipse: the near side follows the direction");
            check(std::abs(n2a - n2b) < 1e-4f && n2a < s2, "ellipse form 2: near on both sides");
            check(std::abs(elNear - (10.0f + 20.0f * std::cos(juce::degreesToRadians(10.0f)))) <
                          0.01f &&
                      elFar < 10.0f - 15.0f,
                  "ellipse: tilted orbit");
            check(std::abs(now - oldFormula) < 1e-4f,
                  "ellipse: default settings unchanged (older patches sound the same)");

            // drawn path: a square loop; the pipes follow it, spread along it
            MotionPath path;
            const float corners[4][2]{{0, 0}, {90, 0}, {180, 0}, {-90, 0}};
            for (int i = 0; i < 4; ++i)
            {
                const float a = juce::degreesToRadians(corners[i][0]);
                path.x[(size_t)i] = std::cos(a);
                path.y[(size_t)i] = std::sin(a);
                path.z[(size_t)i] = 0.0f;
                path.u[(size_t)i] = (float)i / 4.0f;
            }
            path.x[4] = 1.0f;
            path.y[4] = 0.0f;
            path.z[4] = 0.0f;
            path.u[4] = 1.0f;
            path.n = 5;
            MotionShape sh;
            sh.path = &path;
            sh.pathSpread = 0.0f;
            const Pos q0 = applyMotion({33.0f, 20.0f, 7.0f}, Motion::Drawn, 0.25, 0.0f, 1u, sh);
            const Pos q1 = applyMotion({33.0f, 20.0f, 7.0f}, Motion::Drawn, 0.625, 0.0f, 1u, sh);
            sh.pathSpread = 1.0f;
            sh.keyFrac = 0.5f;
            const Pos q2 = applyMotion({33.0f, 20.0f, 7.0f}, Motion::Drawn, 0.0, 0.0f, 1u, sh);
            path.pingPong = true;
            sh.pathSpread = 0.0f;
            const Pos q3 = applyMotion({33.0f, 20.0f, 7.0f}, Motion::Drawn, 0.75, 0.0f, 1u, sh);
            std::cout << "drawn path: at 1/4 az " << q0.az << ", at 5/8 az " << q1.az
                      << " (between 180 and -90), spread pipe at 1/2: az " << q2.az
                      << ", there-and-back at 3/4: az " << q3.az << ", distance kept " << q0.dist
                      << " m" << std::endl;
            check(std::abs(q0.az - 90.0f) < 0.5f && q1.az < -90.0f && q1.az > -180.0f &&
                      std::abs(std::abs(q2.az) - 180.0f) < 0.5f &&
                      std::abs(std::abs(q3.az) - 180.0f) < 0.5f && std::abs(q0.dist - 7.0f) < 1e-4f,
                  "drawn path: pipes follow the path (loop, spread, there and back)");

            // hard jumps: same jump rate, with and without the glide: the hard ones click (much
            // more energy above 8 kHz)
            auto jumps = [&](bool hard)
            {
                OrganEngine e;
                e.prepare(48000.0, 512);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[1] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.motionMode[1] = (int)Motion::Jumps;
                p.motionRate[1] = 150.0f;
                p.motionDepth[1] = 120.0f;
                p.jumpHard[1] = hard;
                juce::AudioBuffer<float> b(2, 512), all(2, 48000 * 2);
                for (int pos = 0; pos < all.getNumSamples(); pos += 512)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 53, (juce::uint8)100), 0);
                    e.process(b, mb, p);
                    for (int c = 0; c < 2; ++c)
                        all.copyFrom(c, pos, b, c, 0, juce::jmin(512, all.getNumSamples() - pos));
                }
                writeWav(outDir.getChildFile(hard ? "47_jumps_hard_150hz.wav"
                                                  : "47_jumps_soft_150hz.wav"),
                         all, 48000.0);
                juce::IIRFilter f1, f2;
                f1.setCoefficients(juce::IIRCoefficients::makeHighPass(48000.0, 8000.0));
                f2.setCoefficients(juce::IIRCoefficients::makeHighPass(48000.0, 8000.0));
                double eh = 0, et = 0;
                bool finite = true;
                for (int i = 24000; i < all.getNumSamples(); ++i)
                {
                    const float x = all.getSample(0, i);
                    finite = finite && std::isfinite(x);
                    const float h = f2.processSingleSampleRaw(f1.processSingleSampleRaw(x));
                    eh += (double)h * h;
                    et += (double)x * x;
                }
                return finite ? 10.0 * std::log10(eh / juce::jmax(1e-30, et)) : 999.0;
            };
            const double soft = jumps(false), hard = jumps(true);
            std::cout << "jumps at 150 Hz: energy above 8 kHz relative to all: glided " << soft
                      << " dB, hard " << hard << " dB" << std::endl;
            check(hard < 900.0 && hard > soft + 10.0, "hard jumps: they click (and stay finite)");
            // very fast rotation stays clean (finite)
            {
                OrganEngine e;
                e.prepare(48000.0, 512);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.motionMode[0] = (int)Motion::Rotation;
                p.motionRate[0] = 500.0f;
                p.ellipse[0] = 0.8f;
                juce::AudioBuffer<float> b(2, 512);
                bool finite = true;
                for (int pos = 0; pos < 48000; pos += 512)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)100), 0);
                    e.process(b, mb, p);
                    for (int i = 0; i < 512; ++i)
                        finite = finite && std::isfinite(b.getSample(0, i));
                }
                check(finite, "rotation at 500 Hz with an ellipse stays finite");
            }
        }

        if (onlyWind && !onlyRoom)
        {
            std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                      << std::endl;
            return failures;
        }
    }

    // ---------------- modulation ----------------
    {
        const double msr = 48000.0;
        auto run = [&](std::function<void(EngineParams &)> setup, std::vector<int> midis,
                       double secs, int mode, int ch, double offAt, const juce::String &name)
        {
            OrganEngine e;
            e.prepare(msr, 512);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            p.stopOn[0] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.stopPull = 0;
            p.outputMode = mode;
            setup(p);
            juce::AudioBuffer<float> b(ch, 512), all(ch, (int)(msr * secs));
            for (int pos = 0; pos < all.getNumSamples(); pos += 512)
            {
                juce::MidiBuffer mb;
                if (pos == 0)
                    for (int m : midis)
                        mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
                if (offAt > 0 && pos == ((int)(offAt * msr) / 512) * 512)
                    for (int m : midis)
                        mb.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                e.process(b, mb, p);
                for (int c = 0; c < ch; ++c)
                    all.copyFrom(c, pos, b, c, 0, juce::jmin(512, all.getNumSamples() - pos));
            }
            writeWav(outDir.getChildFile(name + ".wav"), all, msr);
            return all;
        };
        auto rms = [&](const juce::AudioBuffer<float> &b, double t0, double t1)
        {
            return juce::Decibels::gainToDecibels(
                b.getRMSLevel(0, (int)(t0 * msr), (int)((t1 - t0) * msr)));
        };
        auto pitchAt = [&](const juce::AudioBuffer<float> &b, double t0, double len, double f0)
        {
            const float *x = b.getReadPointer(0) + (int)(t0 * msr);
            const int N = (int)(len * msr);
            auto ac = [&](int lag)
            {
                double s = 0;
                for (int i = 0; i < N - lag; ++i)
                    s += (double)x[i] * x[i + lag];
                return s;
            };
            int bestLag = 0;
            double best = -1e18;
            for (int lag = (int)(msr / (f0 * 1.15)); lag <= (int)(msr / (f0 / 1.15)); ++lag)
            {
                const double v = ac(lag);
                if (v > best)
                {
                    best = v;
                    bestLag = lag;
                }
            }
            const double y0 = ac(bestLag - 1), y1 = ac(bestLag), y2 = ac(bestLag + 1);
            return msr / (bestLag + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2));
        };

        { // LFO square 1 Hz -> pipe level +-10.8 dB
            auto b = run(
                [](EngineParams &p)
                {
                    p.mod.lfo[0].shape = shSquare;
                    p.mod.lfo[0].rate = 1.0f;
                    p.mod.routes[0] = {srcLfo1, tgtLevel, 0.3f};
                },
                {69}, 3.0, 0, 2, -1, "14_mod_lfo_level");
            const float hi = rms(b, 1.1, 1.4), lo = rms(b, 1.6, 1.9);
            std::cout << "mod level: high " << hi << " dB, low " << lo << " dB" << std::endl;
            check(hi - lo > 18.0f && hi - lo < 25.0f, "LFO -> pipe level (expect 21.6 dB swing)");
        }
        { // LFO square 1 Hz -> pitch +-24 ct
            auto b = run(
                [](EngineParams &p)
                {
                    p.mod.lfo[1].shape = shSquare;
                    p.mod.lfo[1].rate = 1.0f;
                    p.mod.routes[3] = {srcLfo2, tgtPitch, 0.02f};
                },
                {69}, 3.0, 0, 2, -1, "15_mod_lfo_pitch");
            const double fHi = pitchAt(b, 1.1, 0.3, meantoneHz(69)),
                         fLo = pitchAt(b, 1.6, 0.3, meantoneHz(69));
            const double d = 1200.0 * std::log2(fHi / fLo);
            std::cout << "mod pitch: " << fHi << " / " << fLo << " Hz = " << d << " ct"
                      << std::endl;
            check(std::abs(d - 48.0) < 3.0, "LFO -> pipe pitch (expect 48 ct)");
        }
        { // per-pipe envelope -> distance: far at the envelope peak, back to base when it has
          // decayed
            auto b = run(
                [](EngineParams &p)
                {
                    p.mod.env[0] = {true, 0.0f, 0.4f, 0.8f, 0.0f, 1.0f};
                    p.mod.routes[5] = {srcEnv1, tgtDist, 0.5f};
                },
                {57, 64, 69}, 4.0, 1, 4, -1, "16_mod_env_distance");
            const float farL = rms(b, 0.4, 0.5), nearL = rms(b, 3.0, 3.5);
            std::cout << "mod env->distance: at peak " << farL << " dB, later " << nearL << " dB"
                      << std::endl;
            check(nearL - farL > 4.0f, "per-pipe envelope -> distance");
        }
        { // global envelope with release: level follows the key
            auto b = run(
                [](EngineParams &p)
                {
                    p.mod.env[1] = {false, 0.0f, 0.01f, 0.1f, 1.0f, 0.5f};
                    p.mod.routes[7] = {srcEnv2, tgtLevel, 0.0f};
                },
                {69}, 2.0, 0, 2, 1.0, "17_mod_global_env");
            check(rms(b, 0.5, 0.9) > -60.0f, "global envelope scene renders");
        }
        { // the wave: sine LFO 0.5 Hz on direction with full keyboard spread (listen in AmbiX)
            auto b = run(
                [](EngineParams &p)
                {
                    p.mod.lfo[2].rate = 0.5f;
                    p.mod.lfo[2].spread = 1.0f;
                    p.mod.routes[2] = {srcLfo3, tgtAz, 0.5f};
                    p.mod.lfo[3].shape = shSmooth;
                    p.mod.lfo[3].rate = 3.0f;
                    p.mod.lfo[3].spread = 1.0f;
                    p.mod.lfo[3].spreadMode = 1;
                    p.mod.routes[9] = {srcLfo4, tgtBright, -0.4f};
                },
                {45, 48, 52, 57, 60, 64, 69, 72, 76}, 8.0, 3, 16, -1, "18_mod_wave_ambix3");
            check(rms(b, 1.0, 7.0) > -60.0f, "spread wave scene renders");
        }
        { // spread maths: offset along the keyboard
            check(std::abs(lfoValue(shSine, 0.25, 0) - 1.0f) < 1e-6f &&
                      std::abs(lfoValue(shTriangle, 0.75, 0) + 1.0f) < 1e-6f,
                  "LFO shapes");
            EnvState es;
            EnvParams ep{true, 0.0f, 0.1f, 0.1f, 0.5f, 0.1f};
            es.trigger();
            for (int i = 0; i < 100; ++i)
                es.advance(ep, 0.01f);
            const float sus = es.level;
            es.releaseGate();
            for (int i = 0; i < 200; ++i)
                es.advance(ep, 0.01f);
            check(std::abs(sus - 0.5f) < 0.01f && es.level == 0.0f, "envelope sustain + release");
        }
        { // the Raumglitch: erase on the beat, turn on an attack, degrade, spin, only the chosen channels, order 7
            constexpr int N = 256;
            const double gsr = 48000.0;
            // a steady source straight ahead (az 0): X (ACN 3) carries it, Y (ACN 1) is silent
            auto field = [&](int order, std::vector<std::vector<float>> &buf)
            {
                const int C = (order + 1) * (order + 1);
                float y[kMaxAmbiChannels]{};
                encodeAmbiX(0.0f, 0.0f, order, y);
                buf.assign((size_t)C, std::vector<float>(N, 0.0f));
                for (int c = 0; c < C; ++c)
                    for (int i = 0; i < N; ++i)
                        buf[(size_t)c][(size_t)i] = 0.5f * y[c];
            };
            auto run = [&](SpaceEroder &er, int order, const SpaceDegParams &sp, SpaceGlitchClock clk,
                           std::vector<std::vector<float>> &buf)
            {
                field(order, buf);
                float *ptr[kMaxAmbiChannels]{};
                for (size_t c = 0; c < buf.size(); ++c)
                    ptr[c] = buf[c].data();
                er.process(ptr, order, N, sp, true, clk);
            };
            std::vector<std::vector<float>> buf;
            float y1[kMaxAmbiChannels]{};
            encodeAmbiX(0.0f, 0.0f, 1, y1);
            const float x0 = 0.5f * y1[3];
            { // erase on the beat: only ACN 2 (Z), hard edges, 100 ms, every quarter at 120 BPM (0.5 s)
                SpaceEroder er;
                er.prepare(gsr);
                SpaceDegParams sp;
                sp.drops = 1.0f;
                sp.glTrigger = 1;
                sp.glDiv = 2;
                sp.glLenMin = sp.glLenMax = 100.0f;
                sp.glEdge = 0.0f;
                sp.glOrderShare = 0.0f;
                sp.glMask = (uint64_t)1 << 2;
                SpaceGlitchClock clk;
                float zFirst = 1.0f, zLater = 0.0f, zAgain = 1.0f, xMin = 1.0f;
                for (int b = 0; b < (int)(0.6 * gsr / N); ++b)
                {
                    clk.ppq = b * N / gsr * 2.0; // (the free beat is used: not playing)
                    // a constant Z so the erasing shows
                    field(1, buf);
                    for (auto &v : buf[2])
                        v = 0.3f;
                    float *ptr[4]{buf[0].data(), buf[1].data(), buf[2].data(), buf[3].data()};
                    er.process(ptr, 1, N, sp, true, clk);
                    const double t = b * N / gsr;
                    if (t > 0.02 && t < 0.08)
                        zFirst = juce::jmin(zFirst, std::abs(buf[2][N / 2]));
                    if (t > 0.2 && t < 0.4)
                        zLater = juce::jmax(zLater, std::abs(buf[2][N / 2]));
                    if (t > 0.52 && t < 0.58)
                        zAgain = juce::jmin(zAgain, std::abs(buf[2][N / 2]));
                    xMin = juce::jmin(xMin, std::abs(buf[3][N / 2]));
                }
                check(zFirst < 1.0e-6f && zLater > 0.29f && zAgain < 1.0e-6f && std::abs(xMin - std::abs(x0)) < 1.0e-5f,
                      "Raumglitch on the beat erases only the chosen channel, for its length, on every quarter (Z " +
                          juce::String(zFirst) + " / " + juce::String(zLater) + " / " + juce::String(zAgain) + ")");
            }
            { // turn on an attack: order 1, 90 degrees, hard: X moves into Y
                SpaceEroder er;
                er.prepare(gsr);
                SpaceDegParams sp;
                sp.drops = 1.0f;
                sp.glTrigger = 2;
                sp.glErase = 0.0f;
                sp.glRotate = 1.0f;
                sp.glAngle = 90.0f;
                sp.glEdge = 0.0f;
                sp.glLenMin = sp.glLenMax = 500.0f;
                sp.glOrders = 1u << 1;
                SpaceGlitchClock clk;
                clk.attacks = 1;
                run(er, 1, sp, clk, buf); // (the event starts; this block turns into it)
                clk.attacks = 0;
                run(er, 1, sp, clk, buf);
                const float xs = buf[3][N / 2], ys = buf[1][N / 2];
                check(std::abs(xs) < 1.0e-4f && std::abs(std::abs(ys) - std::abs(x0)) < 1.0e-4f && buf[0][N / 2] == 0.5f * y1[0],
                      "Raumglitch turns order 1 by 90 degrees on an attack (X " + juce::String(xs) + ", Y " + juce::String(ys) + ")");
                for (int b = 0; b < (int)(0.6 * gsr / N); ++b)
                    run(er, 1, sp, clk, buf);
                check(std::abs(buf[3][N / 2] - x0) < 1.0e-4f, "... and turns back when the event ends");
            }
            { // spin: 90 degrees per second at order 1, two seconds = 180: X flips
                SpaceEroder er;
                er.prepare(gsr);
                SpaceDegParams sp;
                sp.glSpin = 90.0f;
                for (int b = 0; b < (int)(2.0 * gsr / N); ++b)
                    run(er, 1, sp, {}, buf);
                const float ang = er.uiAngle[1].load();
                check(std::abs(std::remainder(ang, 360.0f) - 180.0f) < 2.0f || std::abs(std::remainder(ang, 360.0f) + 180.0f) < 2.0f,
                      "Raumglitch Kreiseln turns order 1 at its speed (" + juce::String(ang) + " deg after 2 s)");
            }
            { // degrade: only ACN 1..3 at 2 bit: few levels left, W clean
                SpaceEroder er;
                er.prepare(gsr);
                SpaceDegParams sp;
                sp.drops = 1.0f;
                sp.glTrigger = 2;
                sp.glErase = 0.0f;
                sp.glDegrade = 1.0f;
                sp.glBits = 2.0f;
                sp.glEdge = 0.0f;
                sp.glOrderShare = 1.0f;
                sp.glLenMin = sp.glLenMax = 300.0f;
                SpaceGlitchClock clk;
                clk.attacks = 1;
                run(er, 1, sp, clk, buf);
                clk.attacks = 0;
                run(er, 1, sp, clk, buf);
                const float xv = buf[3][N / 2];
                check(std::abs(xv) < 1.0e-6f || std::abs(std::abs(xv) - 0.5f) < 1.0e-6f,
                      "Raumglitch Zersetzen crushes the order (X " + juce::String(xv) + " at 2 bit)");
                check(buf[0][N / 2] == 0.5f * y1[0], "... and leaves W alone");
            }
            { // at random, only the chosen channels; and order 7 with the old Raum-Bittiefe (its arrays)
                SpaceEroder er;
                er.prepare(gsr);
                SpaceDegParams sp;
                sp.drops = 1.0f;
                sp.glRate = 40.0f;
                sp.glMask = ((uint64_t)1 << 5) | ((uint64_t)1 << 6);
                sp.bits = 8.0f;
                bool others = true, hit = false;
                for (int b = 0; b < (int)(1.0 * gsr / N); ++b)
                {
                    run(er, 3, sp, {}, buf);
                    for (int c = 0; c < 16; ++c)
                        if (c != 5 && c != 6 && c != 0)
                            others = others && std::abs(er.uiState[(size_t)c].load() & 1) == 0;
                    hit = hit || (er.uiState[5].load() & 1) != 0 || (er.uiState[6].load() & 1) != 0;
                }
                check(others && hit, "Raumglitch at random hits only the chosen channels");
                SpaceEroder e7;
                e7.prepare(gsr);
                bool finite = true;
                for (int b = 0; b < 20; ++b)
                {
                    run(e7, 7, sp, {}, buf);
                    for (auto &chn : buf)
                        for (float v : chn)
                            finite = finite && std::isfinite(v);
                }
                check(finite && buf.size() == 64, "Raum-Bittiefe and the Raumglitch at order 7");
            }
        }
        { // a global envelope starts again from zero with every key, also while a chord is held
            OrganEngine e;
            constexpr int B = 512;
            const double fsr = 48000.0;
            e.prepare(fsr, B);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            p.stopOn[0] = true;
            p.mod.env[0] = {false, 0.0f, 0.5f, 0.2f, 0.8f, 0.5f}; // global, attack 0.5 s
            juce::AudioBuffer<float> b(4, B);
            auto block = [&](std::vector<int> on)
            {
                juce::MidiBuffer mb;
                for (int m : on)
                    mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
                e.process(b, mb, p);
                return e.sourceOut[(size_t)srcEnv1].load();
            };
            block({48, 52, 55});
            float held = 0.0f;
            for (int i = 0; i < (int)(2.0 * fsr / B); ++i)
                held = block({});
            const float after = block({60}); // one block (10.7 ms) after the new key
            check(std::abs(held - 0.8f) < 0.02f && after < 0.05f,
                  "global envelope restarts on a key added to a held chord (held " +
                      juce::String(held) + ", after the key " + juce::String(after) + ")");
        }
    }

    // ---------------- effects (page "Effekte") ----------------
    {
        const double fsr = 48000.0;
        constexpr int B = 512;
        auto run = [&](std::function<void(EngineParams &)> setup, std::vector<int> midis,
                       double secs, double offAt, const juce::String &name,
                       OrganEngine *keep = nullptr)
        {
            OrganEngine local;
            OrganEngine &e = keep != nullptr ? *keep : local;
            e.prepare(fsr, B);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            p.stopOn[0] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.stopPull = 0;
            p.outputMode = 1;
            setup(p);
            juce::AudioBuffer<float> b(4, B), all(4, (int)(fsr * secs));
            for (int pos = 0; pos < all.getNumSamples(); pos += B)
            {
                juce::MidiBuffer mb;
                if (pos == 0)
                    for (int m : midis)
                        mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
                if (offAt > 0 && pos == ((int)(offAt * fsr) / B) * B)
                    for (int m : midis)
                        mb.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                e.process(b, mb, p);
                for (int c = 0; c < 4; ++c)
                    all.copyFrom(c, pos, b, c, 0, juce::jmin(B, all.getNumSamples() - pos));
            }
            writeWav(outDir.getChildFile(name + ".wav"), all, fsr);
            return all;
        };
        // direction of the energy (intensity vector) in a window, optionally above a frequency
        struct Dir
        {
            float az, el, dirness, firstOrderRatio, db;
        };
        auto direction =
            [&](const juce::AudioBuffer<float> &in, double t0, double t1, float hpHz = 0.0f)
        {
            const int a = (int)(t0 * fsr), n = (int)((t1 - t0) * fsr);
            std::array<std::vector<float>, 4> x;
            for (int c = 0; c < 4; ++c)
            {
                x[(size_t)c].assign(in.getReadPointer(c) + a, in.getReadPointer(c) + a + n);
                if (hpHz > 0.0f)
                {
                    // 4th order: two passes of a 2nd order Butterworth high-pass
                    for (int pass = 0; pass < 2; ++pass)
                    {
                        auto co = juce::IIRCoefficients::makeHighPass(fsr, hpHz);
                        juce::IIRFilter f;
                        f.setCoefficients(co);
                        f.processSamples(x[(size_t)c].data(), n);
                    }
                }
            }
            double ww = 0, wy = 0, wz = 0, wx = 0, e1 = 0;
            for (int i = 0; i < n; ++i)
            {
                const double w = x[0][(size_t)i];
                ww += w * w;
                wy += w * x[1][(size_t)i];
                wz += w * x[2][(size_t)i];
                wx += w * x[3][(size_t)i];
                e1 += (double)x[1][(size_t)i] * x[1][(size_t)i] +
                      (double)x[2][(size_t)i] * x[2][(size_t)i] +
                      (double)x[3][(size_t)i] * x[3][(size_t)i];
            }
            Dir d;
            d.az = (float)juce::radiansToDegrees(std::atan2(wy, wx));
            d.el = (float)juce::radiansToDegrees(std::atan2(wz, std::sqrt(wx * wx + wy * wy)));
            d.dirness = (float)(std::sqrt(wx * wx + wy * wy + wz * wz) / juce::jmax(1.0e-20, ww));
            d.firstOrderRatio = (float)(e1 / juce::jmax(1.0e-20, ww));
            d.db = juce::Decibels::gainToDecibels((float)std::sqrt(ww / juce::jmax(1, n)), -200.0f);
            return d;
        };
        auto angleDiff = [](float a, float b) { return std::abs(wrapAz(a - b)); };
        OrganEngine probe;
        probe.prepare(fsr, B);
        probe.setLibrary(lib);
        const EngineParams dflt;
        int keyA = -1;
        for (int k = 0; k < kNumKeys; ++k)
            if (kPhysKeys[(size_t)k] == 69)
                keyA = k;
        const Pos posA = probe.currentPosition(0, keyA, dflt);
        std::cout << "pipe a' (Praestant) at az " << posA.az << ", el " << posA.el << std::endl;

        { // wandering echoes: 1st repeat from +90 deg, 2nd from 180 deg
            auto b = run(
                [](EngineParams &p)
                {
                    p.fx.echoLevel = 1.0f;
                    p.fx.echoTime = 1.5f;
                    p.fx.echoRepeats = 2;
                    p.fx.echoFeedback = 1.0f;
                    p.fx.echoTurn = 90.0f;
                    p.fx.echoDamp = 0.0f;
                },
                {69}, 3.8, 0.35, "30_fx_echo_ambix1");
            const auto d0 = direction(b, 0.05, 0.3), d1 = direction(b, 1.55, 1.8),
                       d2 = direction(b, 3.05, 3.3);
            std::cout << "echo: dry az " << d0.az << ", 1st " << d1.az << " (" << d1.db
                      << " dB), 2nd " << d2.az << " (" << d2.db << " dB)" << std::endl;
            check(angleDiff(d1.az, 90.0f) < 25.0f && angleDiff(d2.az, 180.0f) < 25.0f,
                  "echoes: every repeat from the next direction");
            check(std::abs(d1.db - d0.db) < 6.0f, "echo level about like the dry sound at 100 %");
        }
        { // upper partials 90 deg away; the fundamental stays at the pipe
            auto b = run(
                [](EngineParams &p)
                {
                    p.fx.partSpread = 90.0f;
                    p.fx.partSplit = 2.5f;
                },
                {69}, 1.5, -1, "31_fx_partials_ambix1");
            const auto lo = direction(b, 0.5, 1.4),
                       hi = direction(b, 0.5, 1.4, (float)meantoneHz(69) * 5.0f);
            std::cout << "partials: whole az " << lo.az << ", above 5x f0 az " << hi.az << " (pipe "
                      << posA.az << ")" << std::endl;
            check(angleDiff(hi.az, posA.az) > 40.0f, "upper partials placed away from the pipe");
            auto off = run([](EngineParams &) {}, {69}, 1.5, -1, "31_fx_partials_off");
            const float a = off.getRMSLevel(0, (int)(0.5 * fsr), (int)(0.9 * fsr)),
                        c = b.getRMSLevel(0, (int)(0.5 * fsr), (int)(0.9 * fsr));
            check(std::abs(juce::Decibels::gainToDecibels(c / a)) < 1.0f,
                  "partial split keeps the level (W)");
        }
        { // crackle: (on - off) is only the crackle, and it sits at the pipe
            auto on = run(
                [](EngineParams &p)
                {
                    p.fx.crackLevel = 1.0f;
                    p.fx.crackRate = 30.0f;
                },
                {69}, 2.0, 1.2, "32_fx_crackle_ambix1");
            auto off = run([](EngineParams &) {}, {69}, 2.0, 1.2, "32_fx_crackle_off");
            juce::AudioBuffer<float> diff(on);
            for (int c = 0; c < 4; ++c)
                diff.addFrom(c, 0, off, c, 0, off.getNumSamples(), -1.0f);
            const auto d = direction(diff, 0.1, 1.1);
            const auto late = direction(diff, 1.9, 2.0);
            std::cout << "crackle: " << d.db << " dB at az " << d.az << ", el " << d.el
                      << "; after release " << late.db << " dB" << std::endl;
            check(d.db > -50.0f && angleDiff(d.az, posA.az) < 8.0f, "crackle at the pipe");
            check(late.db < d.db - 30.0f, "crackle fades after the key is released");
        }
        { // wind leaks: one leak = one direction; the diffuse blower = all around
            auto b = run(
                [](EngineParams &p)
                {
                    p.stopOn = {};
                    p.fx.leakLevel = 1.0f;
                    p.fx.leakCount = 1;
                },
                {}, 2.0, -1, "33_fx_leak_ambix1");
            const auto d = direction(b, 0.3, 2.0);
            std::cout << "leak: " << d.db << " dB, az " << d.az << ", directedness " << d.dirness
                      << std::endl;
            check(d.db > -50.0f && d.db < -12.0f && d.dirness > 0.9f,
                  "one wind leak: a point source");
            auto w = run(
                [](EngineParams &p)
                {
                    p.stopOn = {};
                    p.wind = 0.5f;
                    p.fx.windRound = true;
                },
                {}, 3.0, -1, "34_fx_wind_round_ambix1");
            const auto dw = direction(w, 1.0, 3.0);
            std::cout << "blower all around: directedness " << dw.dirness << ", 1st order / W "
                      << dw.firstOrderRatio << std::endl;
            check(dw.dirness < 0.25f && dw.firstOrderRatio > 0.6f && dw.firstOrderRatio < 1.4f,
                  "diffuse blower");
            auto w0 = run(
                [](EngineParams &p)
                {
                    p.stopOn = {};
                    p.wind = 0.5f;
                },
                {}, 3.0, -1, "34_fx_wind_omni");
            const float a = w0.getRMSLevel(0, (int)fsr, (int)(2 * fsr)),
                        c = w.getRMSLevel(0, (int)fsr, (int)(2 * fsr));
            std::cout << "blower level: omni " << juce::Decibels::gainToDecibels(a)
                      << " dB, all around " << juce::Decibels::gainToDecibels(c) << " dB"
                      << std::endl;
            check(std::abs(juce::Decibels::gainToDecibels(c / a)) < 2.0f,
                  "diffuse blower keeps the level");
        }
        { // tracker path: with "pipes wait" the pipe speaks after the path time
            auto lowRms = [&](const juce::AudioBuffer<float> &b, double t0, double t1)
            {
                std::vector<float> x(b.getReadPointer(0) + (int)(t0 * fsr),
                                     b.getReadPointer(0) + (int)(t1 * fsr));
                juce::IIRFilter f;
                f.setCoefficients(juce::IIRCoefficients::makeLowPass(fsr, 1500.0));
                f.processSamples(x.data(), (int)x.size());
                double s = 0;
                for (auto v : x)
                    s += (double)v * v;
                return juce::Decibels::gainToDecibels((float)std::sqrt(s / (double)x.size()),
                                                      -200.0f);
            };
            auto wait = run(
                [](EngineParams &p)
                {
                    p.fx.pathLevel = 1.0f;
                    p.fx.pathTime = 0.3f;
                    p.fx.pathTicks = 8;
                    p.fx.pathWait = true;
                },
                {69}, 1.2, -1, "35_fx_path_wait_ambix1");
            auto noWait = run(
                [](EngineParams &p)
                {
                    p.fx.pathLevel = 1.0f;
                    p.fx.pathTime = 0.3f;
                    p.fx.pathTicks = 8;
                },
                {69}, 1.2, -1, "35_fx_path_ambix1");
            const float wEarly = lowRms(wait, 0.08, 0.25), nEarly = lowRms(noWait, 0.08, 0.25),
                        wLate = lowRms(wait, 0.6, 1.0);
            std::cout << "tracker path: pipe band early " << wEarly << " dB (waiting) vs " << nEarly
                      << " dB, later " << wLate << " dB" << std::endl;
            // (what is left early while waiting is the ticks, about -37 dB with any library; how far
            // the pipe lies above them depends on its level - 17.5 dB in rysum-samples, 13.5 dB in the
            // loudness-matched library, ~0 if it did not wait)
            check(nEarly - wEarly > 10.0f && wLate > nEarly - 3.0f,
                  "pipes wait for the tracker path");
            auto ticks = run(
                [](EngineParams &p)
                {
                    p.stopGain[0] = 0.0f;
                    p.fx.pathLevel = 1.0f;
                    p.fx.pathTime = 0.4f;
                    p.fx.pathTicks = 8;
                    p.fx.pathSpread = 0.0f;
                },
                {69}, 0.6, -1, "35_fx_path_ticks_only");
            const auto first = direction(ticks, 0.0, 0.07), last = direction(ticks, 0.33, 0.45);
            std::cout << "tracker ticks: first at az " << first.az << " el " << first.el
                      << ", last at az " << last.az << " el " << last.el << std::endl;
            check(angleDiff(first.az, 0.0f) < 20.0f && angleDiff(last.az, posA.az) < 12.0f,
                  "tracker ticks run from the console to the pipe");
        }
        { // own sounds: at the pipe (fallback = the recorded clicks when the folder is empty)
            auto b = run(
                [](EngineParams &p)
                {
                    p.stopGain[0] = 0.0f;
                    p.fx.custLevel = 1.0f;
                    p.fx.custPlace = 0;
                },
                {69}, 0.8, -1, "36_fx_own_at_pipe");
            const auto d = direction(b, 0.0, 0.5);
            std::cout << "own sound at pipe: " << d.db << " dB, az " << d.az << std::endl;
            check(d.db > -60.0f && angleDiff(d.az, posA.az) < 10.0f, "own sound at the pipe");
            auto c = run(
                [](EngineParams &p)
                {
                    p.stopGain[0] = 0.0f;
                    p.fx.custLevel = 1.0f;
                    p.fx.custPlace = 3;
                    p.fx.custWander = 180.0f;
                    p.fx.custScatter = 1.0f;
                },
                {69}, 2.0, 0.5, "36_fx_own_circling");
            check(c.getRMSLevel(0, 0, c.getNumSamples()) > 1.0e-5f, "own sounds circling render");

            // loading: transient at the start, peak -6 dBFS
            auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                           .getChildFile("rysum_custom_test");
            tmp.deleteRecursively();
            auto dir = SampleLibrary::customFolder(tmp);
            dir.createDirectory();
            juce::AudioBuffer<float> snd(2, 24000);
            snd.clear();
            for (int i = 12000; i < 24000; ++i)
            {
                const float v = 0.2f * std::exp(-static_cast<float>(i - 12000) / 800.0f) *
                                (float)std::sin(i * 0.9);
                snd.setSample(0, i, v);
                snd.setSample(1, i, v);
            }
            writeWav(dir.getChildFile("schraube.wav"), snd, 48000.0);
            auto list = SampleLibrary::loadCustom(tmp);
            float pk = 0;
            for (auto v : list.empty() ? std::vector<float>() : list[0].sample->data)
                pk = std::max(pk, std::abs(v));
            check(list.size() == 1 && list[0].sample->size() < 12100 && std::abs(pk - 0.5f) < 0.01f,
                  "own sounds folder: trimmed + normalised");
            tmp.deleteRecursively();
        }
        { // timing: everything on, 3rd order
            OrganEngine e;
            e.prepare(fsr, B);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn.fill(true);
            p.outputMode = 3;
            p.fx.custLevel = 0.5f;
            p.fx.custScatter = 1.0f;
            p.fx.pathLevel = 0.5f;
            p.fx.crackLevel = 0.5f;
            p.fx.crackRate = 40.0f;
            p.fx.leakLevel = 0.5f;
            p.fx.leakCount = 8;
            p.fx.leakWander = 30.0f;
            p.fx.windRound = true;
            p.wind = 0.3f;
            p.fx.partSpread = 60.0f;
            p.fx.partTurn = 0.3f;
            p.fx.echoLevel = 0.5f;
            p.fx.echoRepeats = 8;
            juce::AudioBuffer<float> b(16, B);
            const int blocks = (int)(6.0 * fsr / B);
            auto t0 = std::chrono::high_resolution_clock::now();
            for (int i = 0; i < blocks; ++i)
            {
                juce::MidiBuffer mb;
                if (i == 0)
                    for (int m : {48, 55, 60, 64, 67, 72})
                        mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)90), 0);
                e.process(b, mb, p);
            }
            const double rt =
                6.0 / std::chrono::duration<double>(std::chrono::high_resolution_clock::now() - t0)
                          .count();
            std::cout << "all effects, 8 stops x 6 keys, 3rd order: " << rt << " x real time"
                      << std::endl;
            check(rt > 2.0, "effects are cheap enough");
        }
    }

    // ---------------- simulated room ("Saal") ----------------
    {
        // ray tracer vs Eyring
        {
            RoomParams r;
            r.on = true;
            r.width = r.length = r.height = 10.0f;
            r.absWalls = r.absFloor = 0.2f;
            r.scatter = 0.5f;
            r.highDamp = 0.0f;
            auto t0 = std::chrono::high_resolution_clock::now();
            const auto rt = traceRoom(r, 0.5f);
            const double ms = 1000.0 * std::chrono::duration<double>(
                                           std::chrono::high_resolution_clock::now() - t0)
                                           .count();
            const float ey = eyringRt(r, false, 0.5f);
            std::cout << "room: cube 10 m, alpha 0.2: ray traced " << rt.rtLow << " s, Eyring "
                      << ey << " s (" << ms << " ms, " << rt.reflections << " reflections)"
                      << std::endl;
            check(std::abs(rt.rtLow / ey - 1.0f) < 0.12f,
                  "ray tracer agrees with Eyring in a diffuse cube");
            RoomParams c = r;
            c.width = 3.0f;
            c.length = 40.0f;
            c.height = 3.0f;
            c.absWalls = 0.02f;
            c.absFloor = 0.6f;
            c.scatter = 0.02f;
            const auto rc = traceRoom(c, 0.5f);
            std::cout << "room: corridor, hard walls, dead floor/ceiling: ray traced " << rc.rtLow
                      << " s, Eyring " << eyringRt(c, false, 0.5f) << " s" << std::endl;
            check(rc.rtLow > 1.3f * eyringRt(c, false, 0.5f),
                  "ray tracer: non-diffuse corridor rings longer than Eyring says");
        }

        const double fsr = 48000.0;
        constexpr int B = 512;
        int keyA = -1;
        for (int k = 0; k < kNumKeys; ++k)
            if (kPhysKeys[(size_t)k] == 69)
                keyA = k;
        auto run = [&](std::function<void(EngineParams &)> setup, double secs, double offAt,
                       const juce::String &name, int ch = 4, OrganEngine *keep = nullptr)
        {
            OrganEngine local;
            OrganEngine &e = keep != nullptr ? *keep : local;
            e.prepare(fsr, B);
            e.setLibrary(lib);
            EngineParams p;
            p.stopOn = {};
            p.stopOn[0] = true;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.stopPull = 0;
            p.outputMode = ch == 4 ? 1 : (ch == 2 ? 0 : 3);
            setup(p);
            if (p.room.on)
                e.setTailIR(TailIR::build(p.room, p.air, p.outputMode, fsr,
                                          1)); // (the plugin builds it in the background)
            juce::AudioBuffer<float> b(ch, B), all(ch, (int)(fsr * secs));
            for (int pos = 0; pos < all.getNumSamples(); pos += B)
            {
                juce::MidiBuffer mb;
                if (pos == 0)
                    mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)110), 0);
                if (offAt > 0 && pos == ((int)(offAt * fsr) / B) * B)
                    mb.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
                e.process(b, mb, p);
                for (int c = 0; c < ch; ++c)
                    all.copyFrom(c, pos, b, c, 0, juce::jmin(B, all.getNumSamples() - pos));
            }
            if (name.isNotEmpty())
                writeWav(outDir.getChildFile(name + ".wav"), all, fsr);
            return all;
        };

        testDepth(lib);

        // ---------------- how the pipes radiate, doors, the room keyboard ----------------
        {
            auto en = [&](const juce::AudioBuffer<float> &a, int c, double t0, double t1)
            {
                double sum = 0.0;
                const int i0 = juce::jlimit(0, a.getNumSamples(), (int)(t0 * fsr)),
                          i1 = juce::jlimit(0, a.getNumSamples(), (int)(t1 * fsr));
                const float *x = a.getReadPointer(c);
                for (int i = i0; i < i1; ++i)
                    sum += (double)x[i] * x[i];
                return sum;
            };
            auto dB = [](double a, double b) { return 10.0 * std::log10((a + 1.0e-30) / (b + 1.0e-30)); };
            auto finite = [](const juce::AudioBuffer<float> &a)
            {
                for (int c = 0; c < a.getNumChannels(); ++c)
                    for (int i = 0; i < a.getNumSamples(); ++i)
                        if (!std::isfinite(a.getSample(c, i)))
                            return false;
                return true;
            };
            // 1) the pattern and the facing, the room off: the direct sound only
            auto dry = [&](float pat, float face)
            {
                return run(
                    [&](EngineParams &p)
                    {
                        p.room.on = false;
                        p.stopDirPat[0] = pat;
                        p.stopFace[0] = face;
                    },
                    1.0, 0.0, {});
            };
            const auto omni = dry(0.0f, 0.0f), front = dry(0.5f, 0.0f), back = dry(0.5f, 180.0f),
                       side8 = dry(1.0f, 90.0f);
            const double eO = en(omni, 0, 0.3, 0.9);
            std::cout << "radiation (direct): cardioid facing " << dB(en(front, 0, 0.3, 0.9), eO)
                      << " dB, facing away " << dB(en(back, 0, 0.3, 0.9), eO)
                      << " dB, figure-eight sideways " << dB(en(side8, 0, 0.3, 0.9), eO) << " dB"
                      << std::endl;
            check(std::abs(dB(en(front, 0, 0.3, 0.9), eO)) < 1.0 &&
                      dB(en(back, 0, 0.3, 0.9), eO) < -25.0 && dB(en(side8, 0, 0.3, 0.9), eO) < -40.0,
                  "radiation: a cardioid facing the listener is as loud as a ball, turned away or "
                  "a figure-eight sideways it is gone");
            // 2) in the Saal a pipe turned away is heard through the room
            auto inSaal = [&](float pat, float face, float spin, const juce::String &name)
            {
                return run(
                    [&](EngineParams &p)
                    {
                        p.room.on = true;
                        p.room.tailModel = 1;
                        p.stopDirPat[0] = pat;
                        p.stopFace[0] = face;
                        p.stopSpin[0] = spin;
                    },
                    3.0, 2.0, name);
            };
            const auto sO = inSaal(0.0f, 0.0f, 0.0f, {}), sB = inSaal(0.5f, 180.0f, 0.0f, "radiate_away");
            const double tail = dB(en(sB, 0, 2.2, 2.9), en(sO, 0, 2.2, 2.9)),
                         during = dB(en(sB, 0, 0.5, 1.9), en(sO, 0, 0.5, 1.9));
            std::cout << "radiation in the Saal, cardioid turned away: " << during
                      << " dB while it sounds, tail " << tail << " dB" << std::endl;
            check(finite(sB) && tail > -10.0 && tail < -1.0 && during < -2.0,
                  "radiation: turned away, the pipe is heard through the room (the room gets a "
                  "little less)");
            // 3) turning on the spot: the direct sound swings once a turn; in the Saal the
            // reflected sound sweeps round (its direction moves), the pipe stays where it is
            auto swing = [&](const juce::AudioBuffer<float> &a)
            {
                double lo = 1.0e30, hi = 0.0;
                for (double t = 0.6; t < 1.8; t += 0.05)
                {
                    const double e = en(a, 0, t, t + 0.05);
                    lo = juce::jmin(lo, e);
                    hi = juce::jmax(hi, e);
                }
                return dB(hi, lo);
            };
            auto drySpin = [&](float spin)
            {
                return run(
                    [&](EngineParams &p)
                    {
                        p.room.on = false;
                        p.stopDirPat[0] = 0.5f;
                        p.stopSpin[0] = spin;
                    },
                    2.0, 0.0, {});
            };
            const auto dS = drySpin(1.0f), dC = drySpin(0.0f);
            std::cout << "radiation: turning once a second, the direct sound swings " << swing(dS)
                      << " dB, standing " << swing(dC) << " dB" << std::endl;
            check(finite(dS) && swing(dS) > 15.0 && swing(dC) < 1.5,
                  "radiation: a turning cardioid swings once a turn (direct sound)");
            auto spread = [&](const juce::AudioBuffer<float> &a)
            {
                // the directions of the sound in windows of 0.1 s: how far apart they lie
                std::vector<double> az;
                for (double t = 0.6; t < 1.8; t += 0.1)
                {
                    double cx2 = 0.0, cy2 = 0.0;
                    for (int i = (int)(t * fsr); i < (int)((t + 0.1) * fsr); ++i)
                    {
                        cy2 += (double)a.getSample(0, i) * a.getSample(1, i);
                        cx2 += (double)a.getSample(0, i) * a.getSample(3, i);
                    }
                    az.push_back(std::atan2(cy2, cx2));
                }
                double worst = 0.0;
                for (size_t i = 0; i < az.size(); ++i)
                    for (size_t j = i + 1; j < az.size(); ++j)
                        worst = juce::jmax(worst, std::abs(std::remainder(az[i] - az[j], 2.0 * juce::MathConstants<double>::pi)));
                return juce::radiansToDegrees(worst);
            };
            // (the early reflections and the direct sound only: the late reverb's direction wanders
            // in short windows anyway)
            auto erOnly = [&](float spin, const juce::String &name)
            {
                return run(
                    [&](EngineParams &p)
                    {
                        p.room.on = true;
                        p.room.tailModel = 1;
                        p.room.tailGain = 0.0f;
                        p.stopDirPat[0] = 0.5f;
                        p.stopSpin[0] = spin;
                    },
                    3.0, 2.0, name);
            };
            const auto sS = erOnly(1.0f, "radiate_spin"), sC = erOnly(0.0f, {});
            std::cout << "radiation in the Saal: the sound's direction moves over " << spread(sS)
                      << " deg turning, " << spread(sC) << " deg standing" << std::endl;
            check(finite(sS) && spread(sS) > 2.0 * spread(sC) + 10.0,
                  "radiation: a turning cardioid sweeps its reflections round the room");

            // a figure-eight's rear lobe is negative: turned round, everything (direct sound and
            // every reflection) only changes its sign - nothing may be dropped
            {
                auto eight = [&](float face) { return run(
                    [&](EngineParams &p)
                    {
                        p.room.on = true;
                        p.room.tailModel = 1;
                        p.room.tailGain = 0.0f;
                        p.stopDirPat[0] = 1.0f;
                        p.stopFace[0] = face;
                    },
                    1.5, 0.0, {}); };
                const auto f0 = eight(0.0f), f1 = eight(180.0f);
                double sum = 0.0, ref = 0.0;
                for (int c = 0; c < 4; ++c)
                    for (int i = 0; i < f0.getNumSamples(); ++i)
                    {
                        const double a = f0.getSample(c, i), b = f1.getSample(c, i);
                        sum += (a + b) * (a + b);
                        ref += a * a;
                    }
                std::cout << "radiation: figure-eight turned round, residue " << dB(sum, ref)
                          << " dB, level " << dB(en(f1, 0, 0.3, 1.4), en(f0, 0, 0.3, 1.4)) << " dB"
                          << std::endl;
                check(ref > 0.0 && sum < 1.0e-8 * ref,
                      "radiation: a figure-eight turned round only changes its sign (the rear "
                      "lobe's reflections are kept)");
            }

            // 4) Ausdehnung: the same pressure, but no longer one direction
            auto wide = [&](float w)
            {
                return run(
                    [&](EngineParams &p)
                    {
                        p.room.on = false;
                        p.stopWidth[0] = w;
                    },
                    1.0, 0.0, w > 0.5f ? "radiate_wide" : "");
            };
            const auto w0 = wide(0.0f), w1 = wide(1.0f);
            auto coherence = [&](const juce::AudioBuffer<float> &a)
            {
                // the first-order channel with the most energy: how much of it is W itself
                int best = 1;
                for (int c = 2; c < 4; ++c)
                    if (en(a, c, 0.3, 0.9) > en(a, best, 0.3, 0.9))
                        best = c;
                double sxy = 0.0;
                const float *x = a.getReadPointer(0), *y = a.getReadPointer(best);
                for (int i = (int)(0.3 * fsr); i < (int)(0.9 * fsr); ++i)
                    sxy += (double)x[i] * y[i];
                return std::abs(sxy) / std::sqrt(en(a, 0, 0.3, 0.9) * en(a, best, 0.3, 0.9) + 1.0e-30);
            };
            const double lvl = dB(en(w1, 0, 0.3, 0.9), en(w0, 0, 0.3, 0.9));
            const double r1 = (en(w1, 1, 0.3, 0.9) + en(w1, 2, 0.3, 0.9) + en(w1, 3, 0.3, 0.9)) /
                              juce::jmax(1.0e-30, en(w1, 0, 0.3, 0.9));
            std::cout << "Ausdehnung: W " << lvl << " dB, coherence point " << coherence(w0)
                      << ", all around " << coherence(w1) << ", first order / W " << r1 << std::endl;
            check(finite(w1) && std::abs(lvl) < 0.5 && coherence(w0) > 0.95 && coherence(w1) < 0.7 &&
                      r1 > 0.6 && r1 < 1.4,
                  "Ausdehnung: all around, the pipe keeps its level but comes from everywhere "
                  "(decorrelated, an even field)");

            // 4b) Ausdehnung made wide (3rd order): beside the pipe two virtual microphones hear
            // different signals (a width), above and below it the same - or the other way round
            // for a column; W keeps the pipe's pressure; the diffuse part stays on the pipe's side
            {
                auto wideRun = [&](float w, float form)
                {
                    return run(
                        [&](EngineParams &p)
                        {
                            p.room.on = false;
                            p.stopWidth[0] = w;
                            p.stopWidForm[0] = form;
                        },
                        1.0, 0.0, w > 0.0f && form > 0.5f ? "radiate_wide_row" : "", 16);
                };
                const int N = 3;
                float wl[N + 1];
                {
                    // max-rE weights (Zotter & Frank) times 2l + 1: a beam of SN3D signals
                    const double c = std::cos(juce::degreesToRadians(137.9 / (N + 1.51)));
                    double P0 = 1.0, P1 = c;
                    wl[0] = 1.0f;
                    wl[1] = (float)P1;
                    for (int l = 2; l <= N; ++l)
                    {
                        const double P2 = ((2 * l - 1) * c * P1 - (l - 1) * P0) / l;
                        wl[l] = (float)P2;
                        P0 = P1;
                        P1 = P2;
                    }
                }
                auto mic = [&](const juce::AudioBuffer<float> &a, float az, float el)
                {
                    float g[kMaxAmbiChannels];
                    encodeAmbiX(az, el, N, g);
                    std::vector<float> y((size_t)a.getNumSamples(), 0.0f);
                    for (int c = 0; c < (N + 1) * (N + 1); ++c)
                    {
                        const int l = (int)std::sqrt((float)c + 0.5f);
                        const float k = g[c] * (float)(2 * l + 1) * wl[l];
                        const float *x = a.getReadPointer(c);
                        for (int i = 0; i < a.getNumSamples(); ++i)
                            y[(size_t)i] += k * x[i];
                    }
                    return y;
                };
                auto where = [&](const juce::AudioBuffer<float> &a, float &az, float &el)
                {
                    double sx = 0.0, sy = 0.0, sz = 0.0;
                    for (int i = (int)(0.3 * fsr); i < (int)(0.9 * fsr); ++i)
                    {
                        const double w = a.getSample(0, i);
                        sy += w * a.getSample(1, i);
                        sz += w * a.getSample(2, i);
                        sx += w * a.getSample(3, i);
                    }
                    az = (float)juce::radiansToDegrees(std::atan2(sy, sx));
                    el = (float)juce::radiansToDegrees(std::atan2(sz, std::sqrt(sx * sx + sy * sy)));
                };
                // how alike the two microphones are (zero lag: a steady pipe's harmonics would match
                // themselves at some lag whatever the filtering)
                auto coh = [&](const std::vector<float> &x, const std::vector<float> &y)
                {
                    double sxy = 0.0, ex = 0.0, ey = 0.0;
                    for (int i = (int)(0.3 * fsr); i < (int)(0.9 * fsr); ++i)
                    {
                        sxy += (double)x[(size_t)i] * y[(size_t)i];
                        ex += (double)x[(size_t)i] * x[(size_t)i];
                        ey += (double)y[(size_t)i] * y[(size_t)i];
                    }
                    return std::abs(sxy) / std::sqrt(ex * ey + 1.0e-30);
                };
                // the direction of every frequency (the intensity of the first order per FFT bin), and
                // how far those directions spread across and up (energy-weighted, in degrees)
                auto spreadOf = [&](const juce::AudioBuffer<float> &a, double &sAz, double &sEl)
                {
                    const int M = 16384, i0 = (int)(0.35 * fsr);
                    using cd = std::complex<double>;
                    auto fft = [](std::vector<cd> &v)
                    {
                        const size_t n = v.size();
                        for (size_t i = 1, j = 0; i < n; ++i)
                        {
                            size_t bit = n >> 1;
                            for (; j & bit; bit >>= 1)
                                j ^= bit;
                            j ^= bit;
                            if (i < j)
                                std::swap(v[i], v[j]);
                        }
                        for (size_t len = 2; len <= n; len <<= 1)
                        {
                            const double ang = -2.0 * juce::MathConstants<double>::pi / (double)len;
                            const cd wl(std::cos(ang), std::sin(ang));
                            for (size_t i = 0; i < n; i += len)
                            {
                                cd w(1.0, 0.0);
                                for (size_t k = 0; k < len / 2; ++k)
                                {
                                    const cd u = v[i + k], t = w * v[i + k + len / 2];
                                    v[i + k] = u + t;
                                    v[i + k + len / 2] = u - t;
                                    w *= wl;
                                }
                            }
                        }
                    };
                    std::array<std::vector<cd>, 4> F;
                    for (int c = 0; c < 4; ++c)
                    {
                        F[(size_t)c].assign((size_t)M, cd());
                        for (int i = 0; i < M; ++i)
                        {
                            const double hann = 0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / M);
                            F[(size_t)c][(size_t)i] = a.getSample(c, i0 + i) * hann;
                        }
                        fft(F[(size_t)c]);
                    }
                    std::vector<double> azs, els, ws;
                    double top = 0.0;
                    for (int k = 1; k < M / 2; ++k)
                        top = juce::jmax(top, std::norm(F[0][(size_t)k]));
                    for (int k = (int)(150.0 * M / fsr); k < (int)(8000.0 * M / fsr); ++k)
                    {
                        // (the peaks - the pipe's partials - each counted once: every partial is a
                        // frequency of its own, however loud)
                        const double e = std::norm(F[0][(size_t)k]);
                        if (e < 1.0e-4 * top || e < std::norm(F[0][(size_t)k - 1]) || e < std::norm(F[0][(size_t)k + 1]))
                            continue;
                        const auto W = std::conj(F[0][(size_t)k]);
                        const double iy = (W * F[1][(size_t)k]).real(), iz = (W * F[2][(size_t)k]).real(),
                                     ix = (W * F[3][(size_t)k]).real();
                        azs.push_back(std::atan2(iy, ix));
                        els.push_back(std::atan2(iz, std::sqrt(ix * ix + iy * iy)));
                        ws.push_back(1.0);
                    }
                    double sw = 0.0, ca = 0.0, sa = 0.0, me = 0.0;
                    for (size_t i = 0; i < ws.size(); ++i)
                    {
                        sw += ws[i];
                        ca += ws[i] * std::cos(azs[i]);
                        sa += ws[i] * std::sin(azs[i]);
                        me += ws[i] * els[i];
                    }
                    const double ma = std::atan2(sa, ca);
                    me /= juce::jmax(1.0e-30, sw);
                    double va = 0.0, ve = 0.0;
                    for (size_t i = 0; i < ws.size(); ++i)
                    {
                        const double da = std::remainder(azs[i] - ma, 2.0 * juce::MathConstants<double>::pi);
                        va += ws[i] * da * da;
                        ve += ws[i] * (els[i] - me) * (els[i] - me);
                    }
                    sAz = juce::radiansToDegrees(std::sqrt(va / juce::jmax(1.0e-30, sw)));
                    sEl = juce::radiansToDegrees(std::sqrt(ve / juce::jmax(1.0e-30, sw)));
                };
                const auto p0 = wideRun(0.0f, 1.0f), pRow = wideRun(0.5f, 1.0f), pCol = wideRun(0.5f, -1.0f),
                           pRound = wideRun(0.5f, 0.0f);
                float az = 0.0f, el = 0.0f;
                where(p0, az, el);
                const float el0 = juce::jlimit(-50.0f, 50.0f, el);
                auto across = [&](const juce::AudioBuffer<float> &a)
                { return coh(mic(a, az + 35.0f, el0), mic(a, az - 35.0f, el0)); };
                auto upDown = [&](const juce::AudioBuffer<float> &a)
                { return coh(mic(a, az, el0 + 35.0f), mic(a, az, el0 - 35.0f)); };
                const double wLvl = dB(en(pRow, 0, 0.3, 0.9), en(p0, 0, 0.3, 0.9));
                auto frontBack = [&](const juce::AudioBuffer<float> &a)
                {
                    const auto f = mic(a, az, el0), b = mic(a, az + 180.0f, -el0);
                    double ef = 0.0, eb = 0.0;
                    for (int i = (int)(0.3 * fsr); i < (int)(0.9 * fsr); ++i)
                    {
                        ef += (double)f[(size_t)i] * f[(size_t)i];
                        eb += (double)b[(size_t)i] * b[(size_t)i];
                    }
                    return dB(ef, eb);
                };
                double az0s, el0s, azR, elR, azC, elC, azO, elO;
                spreadOf(p0, az0s, el0s);
                spreadOf(pRow, azR, elR);
                spreadOf(pCol, azC, elC);
                spreadOf(pRound, azO, elO);
                std::cout << "Ausdehnung wide (pipe at " << az << " / " << el << " deg): coherence across / up-down "
                          << "point " << across(p0) << " / " << upDown(p0) << ", row " << across(pRow) << " / "
                          << upDown(pRow) << ", column " << across(pCol) << " / " << upDown(pCol) << ", round "
                          << across(pRound) << " / " << upDown(pRound) << std::endl
                          << "  directions of the frequencies spread across / up: point " << az0s << " / " << el0s
                          << " deg, row " << azR << " / " << elR << ", column " << azC << " / " << elC << ", round "
                          << azO << " / " << elO << "; W " << wLvl << " dB; front/back point " << frontBack(p0)
                          << " dB, row " << frontBack(pRow) << " dB" << std::endl;
                check(finite(pRow) && finite(pCol) && finite(pRound) && across(p0) > 0.97 && upDown(p0) > 0.97 &&
                          az0s < 2.0 && el0s < 2.0,
                      "Ausdehnung 0: a point - every frequency from one direction, the microphones beside and "
                      "above it hear the same");
                check(across(pRow) < 0.6 && upDown(pRow) > 0.9 && azR > 8.0 && elR < 0.5 * azR,
                      "Ausdehnung 50 % breit: the frequencies spread across, not up (a row)");
                check(upDown(pCol) < 0.6 && across(pCol) > 0.9 && elC > 8.0 && azC < 0.5 * elC,
                      "Ausdehnung 50 % hoch: the frequencies spread up and down, not across (a column)");
                check(across(pRound) < 0.8 && upDown(pRound) < 0.8 && azO > 5.0 && elO > 5.0,
                      "Ausdehnung 50 % rund: both");
                check(std::abs(wLvl) < 0.5, "Ausdehnung wide: W (the pressure) as loud as the point");
                check(frontBack(pRow) > 10.0,
                      "Ausdehnung 50 %: the diffuse part stays on the pipe's side (not all around)");
            }

            // 5) the room keyboard: a place pulls the pipe there (a note that starts while the key
            // is held sounds from there at once)
            auto pulled = run(
                [&](EngineParams &p)
                {
                    p.room.on = false;
                    p.roomKeys.numPlaces = 1;
                    p.roomKeys.placeAz[0] = -90.0f; // (C#4 .. : 3 o'clock, to the right)
                    p.roomKeys.placeEl[0] = 0.0f;
                    p.roomKeys.placeDepth[0] = 1.0f;
                    p.roomKeys.glide = 0.05f;
                },
                1.0, 0.0, {});
            double cx = 0.0, cy = 0.0;
            for (int i = (int)(0.3 * fsr); i < (int)(0.9 * fsr); ++i)
            {
                cy += (double)pulled.getSample(0, i) * pulled.getSample(1, i);
                cx += (double)pulled.getSample(0, i) * pulled.getSample(3, i);
            }
            const double azHeard = juce::radiansToDegrees(std::atan2(cy, cx));
            std::cout << "room keyboard: pulled to the right, heard from " << azHeard << " deg"
                      << std::endl;
            check(std::abs(azHeard + 90.0) < 5.0, "room keyboard: a held place pulls the pipe there");
            // ... and walls taken out: the room rings much shorter
            auto walls = [&](bool out)
            {
                return run(
                    [&](EngineParams &p)
                    {
                        p.room.on = true;
                        p.room.tailModel = 1;
                        p.room.absWalls = 0.03f;
                        if (out)
                        {
                            p.roomKeys.numWalls = 4;
                            for (int k = 0; k < 4; ++k)
                            {
                                p.roomKeys.wallAz[(size_t)k] = 90.0f * (float)k;
                                p.roomKeys.wallDepth[(size_t)k] = 1.0f;
                            }
                            p.roomKeys.ceilingDepth = 1.0f;
                            p.roomKeys.glide = 0.05f;
                        }
                    },
                    3.0, 1.0, out ? "roomkeys_walls" : "");
            };
            const auto wIn = walls(false), wOut = walls(true);
            const double late = dB(en(wOut, 0, 1.6, 2.6), en(wIn, 0, 1.6, 2.6));
            std::cout << "room keyboard: walls and ceiling out, the late tail " << late << " dB"
                      << std::endl;
            check(finite(wOut) && late < -10.0, "room keyboard: without walls the room rings shorter");
            {
                // the same with the convolution tail (its response is built for the closed room:
                // the level follows the shorter decay)
                auto wallsConv = [&](bool out)
                {
                    // (as the processor does: the response is built again with the surfaces the
                    // engine reports gone, here once, 0.4 s in)
                    OrganEngine e;
                    e.prepare(fsr, B);
                    e.setLibrary(lib);
                    EngineParams p;
                    p.stopOn = {};
                    p.stopOn[0] = true;
                    p.clickLevel = 0;
                    p.releaseClick = 0;
                    p.wind = 0;
                    p.stopPull = 0;
                    p.outputMode = 1;
                    p.room.on = true;
                    p.room.tailModel = 0;
                    p.room.absWalls = 0.03f;
                    if (out)
                    {
                        p.roomKeys.numWalls = 4;
                        for (int k = 0; k < 4; ++k)
                        {
                            p.roomKeys.wallAz[(size_t)k] = 90.0f * (float)k;
                            p.roomKeys.wallDepth[(size_t)k] = 1.0f;
                        }
                        p.roomKeys.ceilingDepth = 1.0f;
                        p.roomKeys.glide = 0.05f;
                    }
                    // (the engine's copies are never the last ones: the old response may still be
                    // fading out)
                    std::vector<std::shared_ptr<const TailIR>> keepIr{
                        TailIR::build(p.room, p.air, p.outputMode, fsr, 1)};
                    e.setTailIR(keepIr.back());
                    juce::AudioBuffer<float> b(4, B), all(4, (int)(fsr * 3.0));
                    for (int pos = 0; pos < all.getNumSamples(); pos += B)
                    {
                        juce::MidiBuffer mb;
                        if (pos == 0)
                            mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)110), 0);
                        if (pos == ((int)(1.0 * fsr) / B) * B)
                            mb.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
                        if (out && pos == ((int)(0.4 * fsr) / B) * B)
                        {
                            RoomParams r = p.room;
                            for (int sfc = 0; sfc < kMaxSurf; ++sfc)
                                r.gone[(size_t)sfc] = e.wallGoneNow[0][(size_t)sfc].load();
                            keepIr.push_back(TailIR::build(r, p.air, p.outputMode, fsr, 2));
                            e.setTailIR(keepIr.back());
                        }
                        e.process(b, mb, p);
                        for (int c = 0; c < 4; ++c)
                            all.copyFrom(c, pos, b, c, 0, juce::jmin(B, all.getNumSamples() - pos));
                    }
                    return all;
                };
                const double lateC = dB(en(wallsConv(true), 0, 1.6, 2.6), en(wallsConv(false), 0, 1.6, 2.6));
                std::cout << "room keyboard, convolution tail: walls and ceiling out, the late tail "
                          << lateC << " dB" << std::endl;
                check(lateC < -10.0, "room keyboard: without walls the convolution tail rings shorter (its response built anew)");
            }

            // 6) a door: a small wooden room with its door open into a large stone hall rings twice
            auto door = [&](int to, float open, const juce::String &name)
            {
                return run(
                    [&](EngineParams &p)
                    {
                        p.room.on = true;
                        p.room.tailModel = 1;
                        p.room.width = 5.0f;
                        p.room.length = 6.0f;
                        p.room.height = 3.0f;
                        p.room.absWalls = 0.3f;
                        p.room.absFloor = 0.3f;
                        auto &h = p.moreRooms[0];
                        h = p.room;
                        h.width = 30.0f;
                        h.length = 50.0f;
                        h.height = 20.0f;
                        h.absWalls = 0.02f;
                        h.absFloor = 0.03f;
                        p.stopRoom[0] = 0;
                        p.doors[0].to = to;
                        p.doors[0].open = open;
                        p.doors[0].wall = 2;
                    },
                    5.0, 1.0, name);
            };
            const auto dNone = door(-1, 1.0f, {}), dShut = door(1, 0.0f, {}),
                       dOpen = door(1, 1.0f, "door_open");
            double diff = 0.0, ref = 0.0;
            for (int c = 0; c < 4; ++c)
                for (int i = 0; i < dNone.getNumSamples(); ++i)
                {
                    const double d = (double)dShut.getSample(c, i) - dNone.getSample(c, i);
                    diff += d * d;
                    ref += (double)dNone.getSample(c, i) * dNone.getSample(c, i);
                }
            const double lateDoor = dB(en(dOpen, 0, 2.5, 4.5), en(dNone, 0, 2.5, 4.5)),
                         early = dB(en(dOpen, 0, 0.3, 0.9), en(dNone, 0, 0.3, 0.9));
            std::cout << "door: shut = no door (rel. difference " << diff / juce::jmax(1.0e-30, ref)
                      << "), open: while it sounds " << early << " dB, late (1.5 .. 3.5 s after) "
                      << lateDoor << " dB" << std::endl;
            check(diff < 1.0e-12 * ref, "door: a shut door is no door");
            check(finite(dOpen) && lateDoor > 10.0 && early < 3.0,
                  "door: open into the big hall, the small room rings out twice (the hall's long "
                  "tail through the door)");
            // the hall's tail comes from the door (the front wall): the first-order direction
            double fx = 0.0, fy = 0.0;
            for (int i = (int)(2.5 * fsr); i < (int)(4.5 * fsr); ++i)
            {
                fy += (double)dOpen.getSample(0, i) * dOpen.getSample(1, i);
                fx += (double)dOpen.getSample(0, i) * dOpen.getSample(3, i);
            }
            const double doorAz = juce::radiansToDegrees(std::atan2(fy, fx));
            std::cout << "door: the hall heard from " << doorAz << " deg (the door is in front)"
                      << std::endl;
            check(std::abs(doorAz) < 20.0, "door: the hall behind it is heard from the door");
            {
                // the default convolution tail: the hall behind the door has no stop of its own,
                // so the engine must count it as used (the processor builds the responses of the
                // rooms in use)
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.outputMode = 1;
                p.room.on = true;
                p.room.tailModel = 0;
                p.room.width = 5.0f;
                p.room.length = 6.0f;
                p.room.height = 3.0f;
                p.room.absWalls = 0.3f;
                p.room.absFloor = 0.3f;
                auto &h = p.moreRooms[0];
                h = p.room;
                h.width = 30.0f;
                h.length = 50.0f;
                h.height = 20.0f;
                h.absWalls = 0.02f;
                h.absFloor = 0.03f;
                p.doors[0].to = 1;
                p.doors[0].open = 1.0f;
                std::vector<std::shared_ptr<const TailIR>> doorIr;
                juce::AudioBuffer<float> b(4, B), all(4, (int)(fsr * 5.0));
                for (int pos = 0; pos < all.getNumSamples(); pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)110), 0);
                    if (pos == ((int)(1.0 * fsr) / B) * B)
                        mb.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
                    e.process(b, mb, p);
                    if (pos == 0)
                    {
                        // as the processor does: the responses of the rooms in use
                        const int used = e.roomsUsed.load();
                        check(((used >> 1) & 1) != 0,
                              "door: the Saal behind the door counts as in use (its response is built)");
                        for (int ri = 0; ri < 2; ++ri)
                            if ((used >> ri) & 1)
                            {
                                doorIr.push_back(TailIR::build(p.roomAt(ri), p.air, p.outputMode, fsr, (uint32_t)(10 + ri)));
                                e.setTailIR(doorIr.back(), ri);
                            }
                    }
                    for (int c = 0; c < 4; ++c)
                        all.copyFrom(c, pos, b, c, 0, juce::jmin(B, all.getNumSamples() - pos));
                }
                auto noDoor = door(-1, 1.0f, {});
                const double lateConv = dB(en(all, 0, 2.5, 4.5), en(noDoor, 0, 2.5, 4.5));
                std::cout << "door, convolution tail: late " << lateConv << " dB" << std::endl;
                check(finite(all) && lateConv > 10.0,
                      "door: also with the convolution tail the hall rings on through the door");
            }
        }
        {
            // the source "Schwebung" routed to the pipes' place: moving pipes are heard with a
            // Doppler shift, but the beats belong to the tuning - over a held chord the source rises
            // once and stays (it used to settle a second time as the moving pipes' Doppler shift
            // changed the beats it was moving them by)
            float settled[2]{};
            for (int tgt : {(int)tgtAz, (int)tgtDist})
            {
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[1] = true;
                p.stopOn[2] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.outputMode = 1;
                p.doppler = 1.0f;
                p.mod.routes[0].src = srcBeat;
                p.mod.routes[0].target = tgt;
                p.mod.routes[0].amount = 1.0f;
                juce::AudioBuffer<float> b(4, B);
                std::vector<float> src;
                for (int pos = 0; pos < (int)(6.0 * fsr); pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        for (int nt : {60, 64, 67})
                            mb.addEvent(juce::MidiMessage::noteOn(1, nt, (juce::uint8)100), 0);
                    e.process(b, mb, p);
                    src.push_back(e.sourceOut[srcBeat].load());
                }
                // after its first peak the source may only settle, never swing back
                float peak = 0.0f, back = 0.0f, late0 = src[(size_t)(3.0 * fsr / B)], late1 = src.back();
                for (float v : src)
                {
                    peak = juce::jmax(peak, v);
                    back = juce::jmax(back, peak - v);
                }
                std::cout << "Schwebung -> " << (tgt == tgtDist ? "distance" : "direction") << ": peak " << peak
                          << ", falls back by " << back << ", 3 s .. 6 s " << late0 << " .. " << late1 << std::endl;
                settled[tgt == tgtDist ? 1 : 0] = late1;
                check(back < 0.002f && std::abs(late1 - late0) < 0.001f,
                      juce::String("Schwebung routed to the pipes' ") + (tgt == tgtDist ? "distance" : "direction") +
                          ": over a held chord it rises once and stays (no Doppler feedback)");
            }
            check(std::abs(settled[1] - settled[0]) < 0.002f,
                  "Schwebung: moving the pipes does not change it (the beats of the tuning)");
            {
                // "Schwebung folgt: sofort": the chord's beat value from its first slices on, and
                // gone at once when the chord is let go
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[1] = true;
                p.stopOn[2] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.outputMode = 1;
                p.beatInstant = true;
                p.mod.routes[0].src = srcBeat;
                p.mod.routes[0].target = tgtBright;
                p.mod.routes[0].amount = 1.0f;
                juce::AudioBuffer<float> b(4, B);
                std::vector<float> src;
                for (int pos = 0; pos < (int)(3.0 * fsr); pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        for (int nt : {60, 64, 67})
                            mb.addEvent(juce::MidiMessage::noteOn(1, nt, (juce::uint8)100), 0);
                    if (pos == ((int)(2.0 * fsr) / B) * B)
                        for (int nt : {60, 64, 67})
                            mb.addEvent(juce::MidiMessage::noteOff(1, nt), 0);
                    e.process(b, mb, p);
                    src.push_back(e.sourceOut[srcBeat].load());
                }
                const float first = src[1], held = src[(size_t)(1.5 * fsr / B)];
                std::cout << "Schwebung at once: after one block " << first << ", held " << held
                          << " (gliding: " << settled[0] << ")" << std::endl;
                check(std::abs(first - held) < 0.002f && std::abs(held - settled[0]) < 0.002f,
                      "Schwebung at once: the chord's value from the first block on");
            }
            {
                // "Schwebung misst: Verhaeltnis": cents from pure, the same in every register. A
                // meantone C major chord: pure third, fifth and minor third 5.4 ct narrow ->
                // log2(1 + 5.38) / log2(51) = 0.471; a pure triad alone (c, e) is 0
                auto ratioSrc = [&](std::initializer_list<int> notes, bool ratio)
                {
                    OrganEngine e;
                    e.prepare(fsr, B);
                    e.setLibrary(lib);
                    EngineParams p;
                    p.stopOn = {};
                    p.stopOn[0] = true;
                    p.clickLevel = 0;
                    p.releaseClick = 0;
                    p.wind = 0;
                    p.stopPull = 0;
                    p.outputMode = 1;
                    p.beatInstant = true;
                    p.beatRatio = ratio;
                    p.mod.routes[0].src = srcBeat;
                    p.mod.routes[0].target = tgtBright;
                    p.mod.routes[0].amount = 1.0f;
                    juce::AudioBuffer<float> b(4, B);
                    for (int pos = 0; pos < (int)(0.5 * fsr); pos += B)
                    {
                        juce::MidiBuffer mb;
                        if (pos == 0)
                            for (int nt : notes)
                                mb.addEvent(juce::MidiMessage::noteOn(1, nt, (juce::uint8)100), 0);
                        e.process(b, mb, p);
                    }
                    return e.sourceOut[srcBeat].load();
                };
                const float r48 = ratioSrc({48, 52, 55}, true), r60 = ratioSrc({60, 64, 67}, true),
                            r72 = ratioSrc({72, 76, 79}, true), third = ratioSrc({60, 64}, true),
                            h48 = ratioSrc({48, 52, 55}, false), h72 = ratioSrc({72, 76, 79}, false);
                std::cout << "Schwebung as ratio: C major " << r48 << " / " << r60 << " / " << r72
                          << " (Hz: " << h48 << " .. " << h72 << "), pure third " << third << std::endl;
                check(std::abs(r48 - r60) < 0.01f && std::abs(r72 - r60) < 0.01f &&
                          std::abs(r60 - 0.471f) < 0.02f && third < 0.05f,
                      "Schwebung as ratio: the same in every octave (cents from pure), 0 for a pure third");
            }
            {
                // the 3D Saal turns the pipes as they radiate: a silent pipe turns at its stop's
                // speed from its Ausrichtung, a note goes on from where the pipe stands
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.outputMode = 1;
                p.stopFace[0] = 30.0f;
                p.stopSpin[0] = 0.5f; // half a turn a second
                juce::AudioBuffer<float> b(4, B);
                const int key = rysum::keyIndexForMidi(60);
                auto runFor = [&](double secs, bool noteAtStart)
                {
                    for (int pos = 0; pos < (int)(secs * fsr); pos += B)
                    {
                        juce::MidiBuffer mb;
                        if (noteAtStart && pos == 0)
                            mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                        e.process(b, mb, p);
                    }
                };
                runFor(0.5, false);
                const float silent = e.facingShown(0, key); // 30 + 90
                runFor(0.5, true);
                const float playing = e.facingShown(0, key); // 30 + 180, on from where it stood
                p.stopSpin[0] = 0.0f;
                runFor(0.2, false);
                const float still = e.facingShown(0, key);
                auto near = [](float a, float b) { return std::abs(std::remainder(a - b, 360.0f)) < 6.0f; };
                std::cout << "3D Saal: a pipe faces " << silent << " deg silent, " << playing
                          << " deg sounding, " << still << " deg stopped (30 + 90, 30 + 180)" << std::endl;
                check(near(silent, 120.0f) && near(playing, 210.0f) && near(still, playing),
                      "3D Saal: the pipes turn with Ausrichtung and Drehung, a note goes on from where the pipe stands");
            }
            {
                // the wind chests rush under the drawn stops (no key needed), as strongly as the wind
                auto chest = [&](float level, float stopWind)
                {
                    OrganEngine e;
                    e.prepare(fsr, B);
                    e.setLibrary(lib);
                    EngineParams p;
                    p.stopOn = {};
                    p.stopOn[0] = true;
                    p.outputMode = 1;
                    p.wind = 0.0f;
                    p.fx.chestLevel = level;
                    p.stopWind[0] = stopWind;
                    juce::AudioBuffer<float> b(4, B);
                    double en = 0.0;
                    long cnt = 0;
                    for (int pos = 0; pos < (int)(1.0 * fsr); pos += B)
                    {
                        juce::MidiBuffer mb;
                        e.process(b, mb, p);
                        if (pos > (int)(0.3 * fsr))
                            for (int i = 0; i < B; ++i, ++cnt)
                                en += (double)b.getSample(0, i) * b.getSample(0, i);
                    }
                    return 10.0 * std::log10(en / juce::jmax(1L, cnt) + 1.0e-20);
                };
                const double off = chest(0.0f, 1.0f), full = chest(1.0f, 1.0f), weak = chest(1.0f, 0.3f);
                std::cout << "wind chests: off " << off << " dB, on " << full << " dB, stop wind 30 % " << weak << " dB" << std::endl;
                check(off < -100.0 && full > -60.0 && full - weak > 6.0,
                      "Windladen-Rauschen: a rush under the drawn stop, following its wind");
            }
            {
                // an open Saal reflects less: a field (only the ground) rings out far sooner than the closed Saal
                auto tailAfter = [&](int shape)
                {
                    OrganEngine e;
                    e.prepare(fsr, B);
                    e.setLibrary(lib);
                    EngineParams p;
                    p.stopOn = {};
                    p.stopOn[0] = true;
                    p.outputMode = 1;
                    p.room.on = true;
                    p.room.tailModel = 1;
                    p.opens[0].shape = shape;
                    p.opens[0].amount = 1.0f;
                    juce::AudioBuffer<float> b(4, B);
                    double en = 0.0;
                    for (int pos = 0; pos < (int)(3.0 * fsr); pos += B)
                    {
                        juce::MidiBuffer mb;
                        if (pos == (int)(0.5 * fsr) / B * B)
                            mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                        if (pos == (int)(1.5 * fsr) / B * B)
                            mb.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
                        e.process(b, mb, p);
                        if (pos > (int)(1.9 * fsr))
                            for (int i = 0; i < B; ++i)
                                en += (double)b.getSample(0, i) * b.getSample(0, i);
                    }
                    return 10.0 * std::log10(en + 1.0e-20);
                };
                const double closed = tailAfter(0), field = tailAfter(4), yard = tailAfter(1);
                std::cout << "open Saal: the tail 0.4 .. 1.5 s after the note, closed " << closed << " dB, courtyard " << yard
                          << " dB, field " << field << " dB" << std::endl;
                check(field < closed - 10.0 && yard < closed && yard > field,
                      "Saal offen: a courtyard rings out sooner than the closed Saal, a field sooner still");
            }
            {
                // the choreography: the switch sets the figure off, the pipes whirl round and come back
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.outputMode = 1;
                p.choreoPattern = 3;     // Wirbel
                p.choreoTime = 1.0f;
                juce::AudioBuffer<float> b(4, B);
                const int key = rysum::keyIndexForMidi(60);
                auto runFor = [&](double secs)
                {
                    for (int pos = 0; pos < (int)(secs * fsr); pos += B)
                    {
                        juce::MidiBuffer mb;
                        e.process(b, mb, p);
                    }
                };
                runFor(0.2);
                const float az0 = e.currentPosition(0, key, p).az;
                p.choreoGo = true;
                runFor(0.5);
                const float azMid = e.currentPosition(0, key, p).az;
                const bool running = e.choreoRunning();
                runFor(0.8);
                const float azEnd = e.currentPosition(0, key, p).az;
                auto turn = [](float a, float b) { return std::abs(std::remainder(a - b, 360.0f)); };
                std::cout << "choreography (Wirbel, 1 s): a pipe at " << az0 << " deg, mid-figure " << azMid << ", after it " << azEnd
                          << (running ? " (it ran)" : " (it did not run)") << std::endl;
                check(running && turn(azMid, az0) > 30.0f && turn(azEnd, az0) < 1.0f && !e.choreoRunning(),
                      "Choreografie: the switch sets the figure off, the pipes move and come back");
            }
        }
        if (std::getenv("RYSUM_ONLY_RADIATE") != nullptr) // (quick run, with RYSUM_ONLY_ROOM)
        {
            std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures))
                      << std::endl;
            return failures;
        }

        // ---------------- polygon rooms (floor plans) ----------------
        {
            // 1) a rectangle given as a polygon must give exactly the shoebox's mirror images
            RoomParams bx;
            bx.on = true;
            bx.width = 14;
            bx.length = 26;
            bx.height = 9;
            RoomParams pr = bx;
            pr.shape = shapeFan;
            pr.shapeAmt = 0.0f;
            finishPlan(pr, defaultDrawnPlan());
            std::vector<PlanPath> paths(2048);
            std::vector<PlanImage> cand(1024);
            const Vec3f S{5.0f, 19.0f, 3.0f}, Lp = listenerPos(bx);
            bool same = true;
            for (int ord = 1; ord <= 3; ++ord)
            {
                std::array<ImageSource, 62> ims;
                const int nb = imageSources(bx, S, ord, ims.data(), 62);
                const auto g = planGeo(pr);
                const int np = planImageSources(pr, g, S, Lp, ord, paths.data(), 2048, cand.data(),
                                                1024, 1024);
                int matched = 0;
                for (int i = 0; i < nb; ++i)
                    for (int j = 0; j < np; ++j)
                    {
                        const auto &a = ims[(size_t)i].pos;
                        const auto &b = cand[(size_t)j].pos;
                        if (std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z) <
                            1.0e-3f)
                        {
                            ++matched;
                            break;
                        }
                    }
                std::cout << "plan: rectangle as polygon, order " << ord << ": " << np
                          << " images, shoebox " << nb << ", matched " << matched << std::endl;
                same = same && np == nb && matched == nb;
            }
            check(same, "plan: a rectangular polygon gives the shoebox's mirror images");
            check(!planSelfIntersects(makeFloorPlan(shapeCross, 0.5f, defaultDrawnPlan())) &&
                      !planSelfIntersects(defaultDrawnPlan()),
                  "plan: presets are simple polygons");
            {
                FloorPlan bow;
                bow.n = 4;
                bow.x = {0, 1, 0, 1};
                bow.y = {0, 1, 1, 0};
                check(planSelfIntersects(bow), "plan: a crossed polygon is detected");
            }

            // 2) L-shaped room: no reflection path passes through the inner corner; every path is
            // geometrically right
            RoomParams lr = bx;
            lr.shape = shapeL;
            lr.shapeAmt = 1.0f;
            finishPlan(lr, defaultDrawnPlan());
            {
                const auto g = planGeo(lr);
                check(!g.convex && g.n == 6, "plan: the L is non-convex with 6 walls");
                const Vec3f Ls = listenerPos(lr);
                const Vec3f Ss = roomPoint(lr, {-20.0f, 0.0f, 12.0f});
                const int n3 =
                    planImageSources(lr, g, Ss, Ls, 3, paths.data(), 2048, cand.data(), 1024, 1024);
                int bad = 0;
                for (int i = 0; i < n3; ++i)
                {
                    const auto &c = cand[(size_t)i];
                    // walk the path again: it must stay inside the room at every step
                    PlanPath pp;
                    pp.k = c.k;
                    pp.w = c.w;
                    float qx[3], qy[3];
                    if (!planPathPoints(g, pp, Ss.x, Ss.y, Ls.x, Ls.y, qx, qy))
                    {
                        ++bad;
                        continue;
                    }
                    float px = Ls.x, py = Ls.y;
                    for (int j = c.k - 1; j >= -1; --j)
                    {
                        const float tx = j >= 0 ? qx[j] : Ss.x, ty = j >= 0 ? qy[j] : Ss.y;
                        for (int m = 1; m < 10; ++m)
                        {
                            const float f = (float)m / 10.0f;
                            if (!insidePlan(g, px + f * (tx - px), py + f * (ty - py)))
                            {
                                ++bad;
                                j = -2;
                                break;
                            }
                        }
                        px = tx;
                        py = ty;
                    }
                    // and the path length equals the distance to the image
                    float len = 0, ax = Ls.x, ay = Ls.y;
                    for (int j = c.k - 1; j >= 0; --j)
                    {
                        len += std::hypot(qx[j] - ax, qy[j] - ay);
                        ax = qx[j];
                        ay = qy[j];
                    }
                    len += std::hypot(Ss.x - ax, Ss.y - ay);
                    if (std::abs(len - std::hypot(c.pos.x - Ls.x, c.pos.y - Ls.y)) > 1.0e-2f)
                        ++bad;
                }
                const auto inSrc = insidePlan(g, Ss.x, Ss.y);
                std::cout << "plan: L-shape, 3rd order: " << n3 << " visible images, " << bad
                          << " wrong" << std::endl;
                check(inSrc && bad == 0 && n3 > 10,
                      "plan: L-shape reflection paths are valid and stay inside");
            }
            // 3) listener / sources always inside, also where the shoebox position would be outside
            {
                RoomParams q = lr;
                q.listenerX = 0.95f;
                q.listenerY = 0.95f; // in the cut-out corner
                const auto g = planGeo(q);
                const auto l = listenerPos(q);
                bool ok = insidePlan(g, l.x, l.y) && planEdgeDist(g, l.x, l.y) > 0.25f;
                for (int a = -180; a < 180; a += 7)
                    for (float d : {1.0f, 8.0f, 60.0f})
                    {
                        const auto pnt = roomPoint(q, {(float)a, 10.0f, d});
                        ok = ok && insidePlan(g, pnt.x, pnt.y);
                    }
                check(ok, "plan: listener and sources are kept inside the plan");
            }
            // 4) ray tracer: a rectangle as polygon agrees with the shoebox tracer; a hexagon
            // agrees with Eyring
            {
                RoomParams c;
                c.width = 12;
                c.length = 12;
                c.height = 12;
                c.absWalls = c.absFloor = 0.2f;
                c.scatter = 0.5f;
                c.highDamp = 0.0f;
                RoomParams cp = c;
                cp.shape = shapeFan;
                cp.shapeAmt = 0.0f;
                finishPlan(cp, defaultDrawnPlan());
                RoomParams hx = c;
                hx.shape = shapeOct;
                hx.shapeAmt = 0.5f;
                finishPlan(hx, defaultDrawnPlan());
                const auto a = traceRoom(c, 0.5f), b = traceRoom(cp, 0.5f), h = traceRoom(hx, 0.5f);
                std::cout << "plan: ray tracer cube " << a.rtLow << " s, cube as polygon "
                          << b.rtLow << " s; octagon " << h.rtLow << " s (Eyring "
                          << eyringRt(hx, false, 0.5f) << " s, V " << roomVolume(hx) << " m3)"
                          << std::endl;
                check(std::abs(b.rtLow / a.rtLow - 1.0f) < 0.05f,
                      "plan: polygon ray tracer = shoebox ray tracer for a rectangle");
                check(std::abs(h.rtLow / eyringRt(hx, false, 0.5f) - 1.0f) < 0.15f,
                      "plan: octagon ray tracing agrees with Eyring");
                RoomParams lr2 = lr;
                lr2.absWalls = 0.1f;
                lr2.scatter = 0.3f;
                const auto rl = traceRoom(lr2, 0.5f);
                check(rl.valid && rl.rtLow > 0.1f && rl.rtLow < 30.0f,
                      "plan: L-shape ray tracing gives a decay");
            }
        }
        { // 5) the engine: a rectangle-as-polygon sounds like the shoebox; moving sources in an
          // L-shape stay smooth
            auto setupRect = [](int shape)
            {
                return [shape](EngineParams &p)
                {
                    p.room.on = true;
                    p.room.width = 14;
                    p.room.length = 24;
                    p.room.height = 9;
                    p.room.order = 2;
                    p.room.tailGain = 0.0f;
                    p.room.shape = shape;
                    p.room.shapeAmt = 0.0f;
                };
            };
            auto a = run(setupRect(shapeBox), 1.5, -1, "", 4);
            auto b = run(setupRect(shapeFan), 1.5, -1, "42_plan_rect_as_polygon", 4);
            double e = 0, d = 0;
            for (int i = 0; i < a.getNumSamples(); ++i)
            {
                const double x = a.getSample(0, i), y = b.getSample(0, i);
                e += x * x;
                d += (x - y) * (x - y);
            }
            const double db = 10.0 * std::log10(d / juce::jmax(1e-30, e) + 1e-30);
            std::cout << "plan: shoebox vs the same rectangle as polygon (engine): difference "
                      << db << " dB" << std::endl;
            check(db < -60.0, "plan: the polygon engine matches the shoebox for a rectangle");

            // a fast rotating stop in an L-shaped room, 3rd order: no clicks when paths appear /
            // disappear
            OrganEngine e1, e2;
            auto setupL = [](bool erOn)
            {
                return [erOn](EngineParams &p)
                {
                    p.room.on = true;
                    p.room.width = 16;
                    p.room.length = 22;
                    p.room.height = 8;
                    p.room.order = 3;
                    p.room.tailGain = 0.0f;
                    p.room.shape = shapeL;
                    p.room.shapeAmt = 1.0f;
                    p.room.absWalls = 0.02f;
                    p.room.erGain = erOn ? 1.0f : 0.0f;
                    p.motionMode[0] = (int)Motion::Rotation;
                    p.motionRate[0] = 0.15f;
                };
            };
            for (auto *engine : {&e1, &e2})
            {
                engine->baseAz[0][(size_t)keyA] = 0.0f;
                engine->baseEl[0][(size_t)keyA] = 0.0f;
                engine->baseDist[0][(size_t)keyA] = 7.0f;
            }
            auto t0 = std::chrono::high_resolution_clock::now();
            auto on = run(setupL(true), 4.0, -1, "43_plan_L_rotating", 4, &e1);
            const double rtf =
                4.0 / std::chrono::duration<double>(std::chrono::high_resolution_clock::now() - t0)
                          .count();
            auto off = run(setupL(false), 4.0, -1, "", 4, &e2);
            // the reflections alone (W): the largest sample-to-sample jump relative to their level
            bool finite = true;
            double maxStep = 0, rms = 0;
            int ns = on.getNumSamples();
            for (int i = 1; i < ns; ++i)
            {
                const double x = on.getSample(0, i) - off.getSample(0, i),
                             xp = on.getSample(0, i - 1) - off.getSample(0, i - 1);
                finite = finite && std::isfinite(x);
                // second difference: a click shows up as a spike far above the smooth signal
                if (i > 1)
                {
                    const double xpp = on.getSample(0, i - 2) - off.getSample(0, i - 2);
                    maxStep = juce::jmax(maxStep, std::abs(x - 2 * xp + xpp));
                }
                rms += x * x;
            }
            rms = std::sqrt(rms / ns);
            std::cout << "plan: L-shape rotating source, 3rd order: reflections rms " << rms
                      << ", max 2nd difference " << maxStep << " ("
                      << maxStep / juce::jmax(1e-12, rms) << " x rms), " << rtf << " x real time"
                      << std::endl;
            check(finite && rms > 1.0e-4, "plan: L-shape reflections are there and finite");
            check(maxStep < 2.0 * rms, "plan: no clicks when reflection paths come and go");
        }

        // ---------------- the sound of the pipe: Ansprache, Abriss, upper partials, air, resonated
        // clicks, glitches ----------------
        {
            // one Praestant 8' note (key a', MIDI 69), stereo, clicks off unless asked; released at
            // 'relAt' seconds
            auto note = [&](std::function<void(EngineParams &)> setup, double secs, double relAt,
                            const juce::String &file, bool clicks = false, float dist = 0.0f,
                            std::shared_ptr<const SampleLibrary> clickLibrary = nullptr)
            {
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(clickLibrary != nullptr ? clickLibrary : lib);
                if (dist > 0.0f)
                    e.baseDist[0][(size_t)keyA] = dist;
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.outputMode = 0;
                p.wind = 0;
                p.stopPull = 0;
                if (!clicks)
                {
                    p.clickLevel = 0;
                    p.releaseClick = 0;
                }
                setup(p);
                const int total = (int)(secs * fsr);
                juce::AudioBuffer<float> outB(2, total), b(2, B);
                outB.clear();
                for (int pos = 0; pos < total; pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)110), 0);
                    if (relAt > 0 && pos <= (int)(relAt * fsr) && pos + B > (int)(relAt * fsr))
                        mb.addEvent(juce::MidiMessage::noteOff(1, 69), (int)(relAt * fsr) - pos);
                    e.process(b, mb, p);
                    for (int c = 0; c < 2; ++c)
                        outB.copyFrom(c, pos, b, c, 0, juce::jmin(B, total - pos));
                }
                if (file.isNotEmpty())
                    writeWav(outDir.getChildFile(file + ".wav"), outB, fsr);
                return outB;
            };
            auto energy = [](const juce::AudioBuffer<float> &b, double t0, double t1, double sr0)
            {
                double e = 0;
                for (int i = (int)(t0 * sr0); i < juce::jmin(b.getNumSamples(), (int)(t1 * sr0));
                     ++i)
                    e += (double)b.getSample(0, i) * b.getSample(0, i);
                return e;
            };
            auto db = [](double a, double b)
            { return 10.0 * std::log10(juce::jmax(1e-30, a) / juce::jmax(1e-30, b)); };
            // energy above (high) or below a frequency, 6th order (three cascaded biquads), channel
            // 0, t0..t1
            auto bandE =
                [&](const juce::AudioBuffer<float> &b, double f, bool high, double t0, double t1)
            {
                juce::IIRFilter fl[3];
                for (auto &x : fl)
                    x.setCoefficients(high ? juce::IIRCoefficients::makeHighPass(fsr, f)
                                           : juce::IIRCoefficients::makeLowPass(fsr, f));
                double e = 0;
                for (int i = 0; i < juce::jmin(b.getNumSamples(), (int)(t1 * fsr)); ++i)
                {
                    float y = b.getSample(0, i);
                    for (auto &x : fl)
                        y = x.processSingleSampleRaw(y);
                    if (i >= (int)(t0 * fsr))
                        e += (double)y * y;
                }
                return e;
            };
            auto finite = [](const juce::AudioBuffer<float> &b)
            {
                for (int c = 0; c < b.getNumChannels(); ++c)
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        if (!std::isfinite(b.getSample(c, i)))
                            return false;
                return true;
            };
            const auto &pa = lib->pipes[0][(size_t)keyA];
            const double tOn = pa.onset / 48000.0, tAttFull = pa.attackEnd / 48000.0;
            const double tAtt =
                tOn + 0.4 * (tAttFull - tOn); // the chiff: the first part of the measured attack
            std::cout << "pipe sound: Praestant a' attack " << (tAttFull - tOn) * 1000.0 << " ms"
                      << std::endl;
            auto dry = note([](EngineParams &) {}, 2.0, -1, "");
            auto dryLong = note([](EngineParams &) {}, 1.5, -1, "");
            const double dA = energy(dry, tOn, tAtt, fsr), dS = energy(dry, 1.0, 1.8, fsr);
            // Ansprache: louder / softer chiff, the sustain the same
            auto up = note([](EngineParams &p) { p.pipeSnd[0].attGain = 1.0f; }, 2.0, -1,
                           "60_ansprache_plus");
            auto down = note([](EngineParams &p) { p.pipeSnd[0].attGain = -1.0f; }, 2.0, -1, "");
            std::cout << "Ansprache +1: attack " << db(energy(up, tOn, tAtt, fsr), dA)
                      << " dB, sustain " << db(energy(up, 1.0, 1.8, fsr), dS) << " dB; -1: attack "
                      << db(energy(down, tOn, tAtt, fsr), dA) << " dB" << std::endl;
            check(db(energy(up, tOn, tAtt, fsr), dA) > 4.0 &&
                      std::abs(db(energy(up, 1.0, 1.8, fsr), dS)) < 0.05 &&
                      db(energy(down, tOn, tAtt, fsr), dA) < -4.0,
                  "Ansprache: the attack louder / softer, the sustain unchanged");
            // sharpness: more highs in the attack
            {
                auto sh = note([](EngineParams &p) { p.pipeSnd[0].attSharp = 1.0f; }, 1.0, -1, "");
                auto hp = [&](const juce::AudioBuffer<float> &b)
                { return bandE(b, 4000.0, true, tOn, tAtt); };
                std::cout << "Ansprache Schaerfe: highs in the attack " << db(hp(sh), hp(dry))
                          << " dB" << std::endl;
                check(db(hp(sh), hp(dry)) > 3.0,
                      "Ansprache: sharpness lifts the highs of the chiff");
            }
            // isolation: only the chiff
            {
                auto iso = note([](EngineParams &p) { p.pipeSnd[0].attIso = 1.0f; }, 2.0, -1,
                                "61_nur_ansprache");
                std::cout << "nur Ansprache: attack "
                          << db(energy(iso, tOn, tOn + 0.3 * (tAtt - tOn), fsr),
                                energy(dry, tOn, tOn + 0.3 * (tAtt - tOn), fsr))
                          << " dB, sustain " << db(energy(iso, 1.0, 1.8, fsr), dS) << " dB"
                          << std::endl;
                check(db(energy(iso, 1.0, 1.8, fsr), dS) < -60.0 &&
                          db(energy(iso, tOn, tOn + 0.3 * (tAtt - tOn), fsr),
                             energy(dry, tOn, tOn + 0.3 * (tAtt - tOn), fsr)) > -3.0,
                      "Ansprache: isolated, only the chiff remains");
            }
            // repeated chiffs: a burst (count the energy peaks of the isolated attack)
            {
                auto rep = note(
                    [](EngineParams &p)
                    {
                        p.pipeSnd[0].attRep = 1.0f;
                        p.pipeSnd[0].attIso = 1.0f;
                    },
                    1.5, -1, "62_ansprache_wiederholt");
                auto one = note([](EngineParams &p) { p.pipeSnd[0].attIso = 1.0f; }, 1.5, -1, "");
                std::cout << "Ansprache wiederholt: energy after the attack "
                          << db(energy(rep, tAtt, 1.2, fsr), energy(one, tAtt, 1.2, fsr))
                          << " dB more" << std::endl;
                // (0 dB without repeats; 6.2 dB in rysum-samples, 5.0 dB in the declicked library -
                // the repeats replay the onset, and there the key click is gone)
                check(finite(rep) &&
                          db(energy(rep, tAtt, 1.2, fsr), energy(one, tAtt, 1.2, fsr)) > 3.0,
                      "Ansprache: the chiff repeats as a burst");
            }
            // Abriss: a puff at the release, stronger with a harder key
            {
                auto pf =
                    note([](EngineParams &p) { p.pipeSnd[0].puff = 1.0f; }, 2.0, 1.0, "63_abriss");
                auto np = note([](EngineParams &) {}, 2.0, 1.0, "");
                double d = 0, ref = 0;
                for (int i = (int)(1.0 * fsr); i < (int)(1.15 * fsr); ++i)
                {
                    const double x = pf.getSample(0, i) - np.getSample(0, i);
                    d += x * x;
                }
                ref = energy(np, 1.0, 1.15, fsr);
                double before = 0;
                for (int i = 0; i < (int)(0.99 * fsr); ++i)
                {
                    const double x = pf.getSample(0, i) - np.getSample(0, i);
                    before += x * x;
                }
                std::cout << "Abriss: puff " << db(d, ref) << " dB against the release, before it "
                          << before << std::endl;
                check(before == 0.0 && db(d, ref) > -30.0 && db(d, ref) < 6.0,
                      "Abriss: a puff when the key is let go (and nothing before)");
            }
            // Hauch: noise between the partials, more at low wind; off (or on a stop that does not
            // sound) changes nothing at all
            {
                const double f0 = pa.measuredHz > 0.0 ? pa.measuredHz : 440.0;
                // the power at the partials (k f0 +- 6 %) and between them ((k + 1/2) f0 +- 15 %),
                // k = 1..8, from 1.0 s on (the steady tone)
                auto spec = [&](const juce::AudioBuffer<float> &b, double &tone, double &gap)
                {
                    constexpr int order = 15, N = 1 << order;
                    juce::dsp::FFT fft(order);
                    std::vector<float> w((size_t)(2 * N), 0.0f);
                    const int i0 = (int)(1.0 * fsr);
                    for (int i = 0; i < N && i0 + i < b.getNumSamples(); ++i)
                        w[(size_t)i] = b.getSample(0, i0 + i) *
                                       (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float)i / (float)N));
                    fft.performFrequencyOnlyForwardTransform(w.data());
                    tone = gap = 0.0;
                    const double hzPerBin = fsr / N;
                    for (int k = 1; k <= 8; ++k)
                        for (int bin = 1; bin < N / 2; ++bin)
                        {
                            const double hz = bin * hzPerBin, pw = (double)w[(size_t)bin] * w[(size_t)bin];
                            if (std::abs(hz - k * f0) < 0.06 * f0)
                                tone += pw;
                            if (std::abs(hz - (k + 0.5) * f0) < 0.15 * f0)
                                gap += pw;
                        }
                };
                auto withWind = [](float wind, float hauch)
                {
                    return [wind, hauch](EngineParams &p)
                    {
                        p.stopWind[0] = wind;
                        p.pipeSnd[0].hauch = hauch;
                    };
                };
                auto d0 = note(withWind(1.0f, 0.0f), 2.0, -1, "");
                auto h1 = note(withWind(1.0f, 1.0f), 2.0, -1, "64_hauch");
                auto dL = note(withWind(0.45f, 0.0f), 2.0, -1, "");
                auto hL = note(withWind(0.45f, 1.0f), 2.0, -1, "65_hauch_wenig_wind");
                // off on the sounding stop, on at a stop that does not sound: bit for bit as today
                auto other = note([](EngineParams &p) { p.pipeSnd[3].hauch = 1.0f; }, 2.0, -1, "");
                bool same = true;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < dry.getNumSamples(); ++i)
                        same = same && dry.getSample(c, i) == other.getSample(c, i) &&
                               dry.getSample(c, i) == d0.getSample(c, i);
                double tD, gD, tH, gH, tDL, gDL, tHL, gHL;
                spec(d0, tD, gD);
                spec(h1, tH, gH);
                spec(dL, tDL, gDL);
                spec(hL, tHL, gHL);
                const double rise = db(gH, gD), riseL = db(gHL, gDL);
                std::cout << "Hauch 100 %: between the partials " << rise << " dB, at the partials "
                          << db(tH, tD) << " dB; at 45 % wind between " << riseL
                          << " dB (the tone itself " << db(tDL, tD) << " dB); off: "
                          << (same ? "bit for bit as without" : "DIFFERENT") << std::endl;
                check(same, "Hauch: off, or on a stop that does not sound, changes nothing (bit for bit)");
                check(rise > 3.0 && std::abs(db(tH, tD)) < 0.5,
                      "Hauch: noise between the partials, the partials themselves as they were");
                check(riseL > rise + 3.0, "Hauch: more air when the wind is short");
                // the pallet closes: the air goes with it (nothing left 0.2 s after the release)
                auto rel = note(withWind(1.0f, 1.0f), 2.0, 1.0, "");
                auto relD = note(withWind(1.0f, 0.0f), 2.0, 1.0, "");
                double after = 0, held = 0;
                for (int i = (int)(1.2 * fsr); i < (int)(1.8 * fsr); ++i)
                {
                    const double x = rel.getSample(0, i) - relD.getSample(0, i);
                    after += x * x;
                }
                for (int i = (int)(0.5 * fsr); i < (int)(0.9 * fsr); ++i)
                {
                    const double x = rel.getSample(0, i) - relD.getSample(0, i);
                    held += x * x;
                }
                std::cout << "Hauch after the release: " << db(after, held) << " dB against while held" << std::endl;
                check(db(after, held) < -60.0, "Hauch: it ends when the key is let go");
            }
            // Hybrid (rysum_model.json, the physical modelling, phase 3): the attack from the
            // analysis' tone with a modelled chiff, the breath and the puff with the fitted spectra
            if (pa.model != nullptr)
            {
                const auto &pm = *pa.model;
                std::cout << "Hybrid: " << lib->modelPipes << " pipes with a model, "
                          << lib->modelClicksDown.size() << "/" << lib->modelClicksUp.size()
                          << " modal clicks down/up; a' hands over at "
                          << pm.toneEnd / 48000.0 * 1000.0 << " ms" << std::endl;
                check(lib->modelPipes >= 280 && !lib->modelClicksDown.empty() && !lib->modelClicksUp.empty(),
                      "Hybrid: the model of the pipes and the modal clicks are loaded");
                auto hybrid = [](float att, float hauch, float puff)
                {
                    return [att, hauch, puff](EngineParams &p)
                    {
                        p.pipeSource[0] = 1;
                        p.pipeSnd[0].attGain = att;
                        p.pipeSnd[0].hauch = hauch;
                        p.pipeSnd[0].puff = puff;
                    };
                };
                auto h0 = note(hybrid(0.0f, 0.0f, 0.0f), 2.0, -1, "66_hybrid");
                auto hM = note(hybrid(-1.0f, 0.0f, 0.0f), 2.0, -1, "67_hybrid_ohne_chiff");
                auto hP = note(hybrid(1.0f, 0.0f, 0.0f), 2.0, -1, "68_hybrid_chiff_plus");
                // tone and noise in the attack: at the partials (k f0 +- 4 %) and between them
                // ((k + 1/2) f0 +- 25 %), k = 1..16, from the onset over 4096 samples
                const double f0 = pa.measuredHz > 0.0 ? pa.measuredHz : 440.0;
                auto attack = [&](const juce::AudioBuffer<float> &b, double t0, double &tone, double &gap)
                {
                    constexpr int order = 12, N = 1 << order;
                    juce::dsp::FFT fft(order);
                    std::vector<float> w((size_t)(2 * N), 0.0f);
                    const int i0 = (int)(t0 * fsr);
                    for (int i = 0; i < N && i0 + i < b.getNumSamples(); ++i)
                        w[(size_t)i] = b.getSample(0, i0 + i) *
                                       (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float)i / (float)N));
                    fft.performFrequencyOnlyForwardTransform(w.data());
                    tone = gap = 0.0;
                    for (int bin = 1; bin < N / 2; ++bin)
                    {
                        const double hz = bin * fsr / N, pw = (double)w[(size_t)bin] * w[(size_t)bin];
                        const double k = hz / f0;
                        if (k < 0.5 || k > 16.5)
                            continue;
                        const double fr = k - std::floor(k);
                        if (fr < 0.04 || fr > 0.96)
                            tone += pw;
                        else if (std::abs(fr - 0.5) < 0.25)
                            gap += pw;
                    }
                };
                double tR, gR, t0_, g0, tM, gM, tP, gP;
                attack(dry, tOn, tR, gR);
                attack(h0, tOn, t0_, g0);
                attack(hM, tOn, tM, gM);
                attack(hP, tOn, tP, gP);
                std::cout << "Hybrid attack: noise between the partials " << db(g0, gR)
                          << " dB against the recording (tone " << db(t0_, tR) << " dB); Ansprache -1 "
                          << db(gM, gR) << " dB, +1 " << db(gP, gR) << " dB (tone " << db(tP, tR) << " dB)"
                          << std::endl;
                check(std::abs(db(g0, gR)) < 4.0 && std::abs(db(t0_, tR)) < 1.0,
                      "Hybrid: the attack's tone as recorded, its chiff about as loud");
                // (the tone file is the same; at +1 the louder chiff also fills the bins at the partials)
                check(db(gM, gR) < -4.0 && db(gP, gR) > 6.0 && std::abs(db(tP, tR)) < 2.5,
                      "Hybrid: Ansprache drives the modelled chiff (none .. four times), not the tone");
                // after the hand-over: the recording again (only the filters' memory differs)
                double diff = 0;
                const double tHand = pm.toneEnd / 48000.0 + 0.05;
                for (int i = (int)(tHand * fsr); i < (int)(1.8 * fsr); ++i)
                {
                    const double x = h0.getSample(0, i) - dry.getSample(0, i);
                    diff += x * x;
                }
                std::cout << "Hybrid after the hand-over: " << db(diff, energy(dry, tHand, 1.8, fsr))
                          << " dB from the recording" << std::endl;
                check(db(diff, energy(dry, tHand, 1.8, fsr)) < -60.0,
                      "Hybrid: after the attack the recording, as it is");
                // the breath: the fitted spectrum (the added noise against the model's loop, in
                // Bark bands)
                auto hz1 = note(hybrid(0.0f, 1.0f, 0.0f), 2.0, -1, "69_hybrid_hauch");
                auto bark = [&](const float *x, int n, std::array<double, 24> &out)
                {
                    static const double edges[25]{0,    100,  200,  300,  400,  510,  630,  770,  920,
                                                  1080, 1270, 1480, 1720, 2000, 2320, 2700, 3150, 3700,
                                                  4400, 5300, 6400, 7700, 9500, 12000, 15500};
                    constexpr int order = 14, N = 1 << order;
                    juce::dsp::FFT fft(order);
                    std::vector<float> w((size_t)(2 * N), 0.0f);
                    for (int i = 0; i < N && i < n; ++i)
                        w[(size_t)i] = x[i] * (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float)i / (float)N));
                    fft.performFrequencyOnlyForwardTransform(w.data());
                    out.fill(0.0);
                    for (int bin = 1; bin < N / 2; ++bin)
                    {
                        const double hz = bin * fsr / N;
                        for (int k = 0; k < 24; ++k)
                            if (hz >= edges[k] && hz < edges[k + 1])
                                out[(size_t)k] += (double)w[(size_t)bin] * w[(size_t)bin];
                    }
                };
                std::vector<float> added((size_t)16384);
                const int a0 = (int)(1.0 * fsr);
                for (int i = 0; i < 16384; ++i)
                    added[(size_t)i] = hz1.getSample(0, a0 + i) - h0.getSample(0, a0 + i);
                std::array<double, 24> bA{}, bM{};
                bark(added.data(), 16384, bA);
                bark(pm.air.data(), (int)pm.air.size(), bM);
                double sA = 0, sM = 0;
                for (int k = 0; k < 24; ++k)
                    sA += bA[(size_t)k], sM += bM[(size_t)k];
                double lsd = 0;
                int nb = 0;
                for (int k = 2; k < 22; ++k)
                    if (bM[(size_t)k] > sM * 1e-5)
                    {
                        const double d = db(bA[(size_t)k] / sA, bM[(size_t)k] / sM);
                        lsd += d * d;
                        ++nb;
                    }
                lsd = std::sqrt(lsd / juce::jmax(1, nb));
                double eAdd = 0;
                for (float x : added)
                    eAdd += (double)x * x;
                std::cout << "Hybrid Hauch: the added air " << db(eAdd, energy(h0, 1.0, 1.0 + 16384 / fsr, fsr))
                          << " dB against the tone, its spectrum " << lsd << " dB from the fitted one (" << nb << " bands)"
                          << std::endl;
                check(lsd < 3.0, "Hybrid: Hauch has the breath's fitted spectrum");
                // the puff: there after the release, nothing before
                auto pf = note(hybrid(0.0f, 0.0f, 1.0f), 2.0, 1.0, "70_hybrid_abriss");
                auto np = note(hybrid(0.0f, 0.0f, 0.0f), 2.0, 1.0, "");
                double dP = 0, before = 0;
                for (int i = 0; i < (int)(1.15 * fsr); ++i)
                {
                    const double x = pf.getSample(0, i) - np.getSample(0, i);
                    (i < (int)(0.99 * fsr) ? before : dP) += x * x;
                }
                std::cout << "Hybrid Abriss: puff " << db(dP, energy(np, 1.0, 1.15, fsr))
                          << " dB against the release, before it " << before << std::endl;
                check(before == 0.0 && db(dP, energy(np, 1.0, 1.15, fsr)) > -30.0 &&
                          db(dP, energy(np, 1.0, 1.15, fsr)) < 6.0,
                      "Hybrid: the puff with the release's spectrum, when the key is let go");
                // modal clicks: heard, finite, and not the recordings
                auto clickOnly = [](int src)
                {
                    return [src](EngineParams &p)
                    {
                        p.stopOn = {};
                        p.clickSource = src;
                    };
                };
                auto cR = note(clickOnly(0), 1.0, 0.5, "", true);
                auto cM = note(clickOnly(1), 1.0, 0.5, "71_modale_klicks", true);
                const double eR = energy(cR, 0.0, 0.45, fsr), eM = energy(cM, 0.0, 0.45, fsr);
                const double uR = energy(cR, 0.5, 0.95, fsr), uM = energy(cM, 0.5, 0.95, fsr);
                std::cout << "modal clicks: key-down " << db(eM, eR) << " dB, key-up " << db(uM, uR)
                          << " dB against the recorded ones" << std::endl;
                check(finite(cM) && db(eM, eR) > -20.0 && db(eM, eR) < 20.0 && db(uM, uR) > -20.0 &&
                          db(uM, uR) < 20.0,
                      "Hybrid: the key clicks struck from their modes are heard, as loud as recorded (+-20 dB)");
            }
            else
                std::cout << "Hybrid: no rysum_model.json in the library, not tested" << std::endl;
            // Modell (phase 4): a' of the Gedackt (stopped) and the Praestant (open) built as a waveguide -
            // its pitch, level and partials against the recording, and it ends with the key
            for (const int ms : {1, 0})
            if (const auto &pg = lib->pipes[(size_t)ms][(size_t)keyA]; pg.model != nullptr && pg.model->wg.valid)
            {
                const std::string nm = ms == 1 ? "Gedackt" : "Praestant";
                auto ged = [ms](int src)
                {
                    return [src, ms](EngineParams &p)
                    {
                        p.stopOn = {};
                        p.stopOn[(size_t)ms] = true;
                        p.pipeSource[(size_t)ms] = src;
                    };
                };
                auto rec = note(ged(0), 2.5, 2.0, "");
                auto wg = note(ged(2), 2.5, 2.0, ms == 1 ? "72_modell_gedackt" : "73_modell_praestant");
                const double f0 = pg.measuredHz > 0.0 ? pg.measuredHz : 444.0;
                auto parts = [&](const juce::AudioBuffer<float> &b, std::array<double, 6> &amp, double &f1)
                {
                    constexpr int order = 15, N = 1 << order;
                    juce::dsp::FFT fft(order);
                    std::vector<float> w((size_t)(2 * N), 0.0f);
                    const int i0 = (int)(1.0 * fsr);
                    for (int i = 0; i < N && i0 + i < b.getNumSamples(); ++i)
                        w[(size_t)i] = b.getSample(0, i0 + i) *
                                       (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float)i / (float)N));
                    fft.performFrequencyOnlyForwardTransform(w.data());
                    f1 = 0;
                    for (int k = 1; k <= 6; ++k)
                    {
                        double best = 0;
                        int bi = 1;
                        for (int bin = 1; bin < N / 2; ++bin)
                        {
                            const double hz = bin * fsr / N;
                            if (std::abs(hz - k * f0) < 0.3 * f0 && w[(size_t)bin] > best)
                                best = w[(size_t)bin], bi = bin;
                        }
                        amp[(size_t)k - 1] = best * best;
                        if (k == 1)
                        {
                            const double a = std::log(w[(size_t)bi - 1] + 1e-20), bb = std::log(w[(size_t)bi] + 1e-20),
                                         c = std::log(w[(size_t)bi + 1] + 1e-20);
                            const double den = a - 2 * bb + c;
                            f1 = (bi + (den != 0 ? juce::jlimit(-0.5, 0.5, 0.5 * (a - c) / den) : 0.0)) * fsr / N;
                        }
                    }
                };
                std::array<double, 6> aR{}, aW{};
                double fR, fW;
                parts(rec, aR, fR);
                parts(wg, aW, fW);
                double dist = 0;
                for (int k = 1; k < 6; ++k)
                {
                    const double d = juce::jmax(-60.0, db(aW[(size_t)k], aW[0])) - juce::jmax(-60.0, db(aR[(size_t)k], aR[0]));
                    dist += d * d;
                }
                dist = std::sqrt(dist / 5.0);
                const double lvl = db(energy(wg, 1.0, 1.8, fsr), energy(rec, 1.0, 1.8, fsr));
                const double cents = 1200.0 * std::log2(fW / juce::jmax(1.0, fR));
                double tail = 0, held = 0;
                for (int i = (int)(2.3 * fsr); i < (int)(2.5 * fsr); ++i)
                    tail += (double)wg.getSample(0, i) * wg.getSample(0, i);
                held = energy(wg, 1.6, 1.8, fsr);
                std::cout << "Modell " << nm << " a': pitch " << cents << " ct from the recording, level " << lvl
                          << " dB, partials 2-6 " << dist << " dB rms from the recording's; 0.3 s after the release "
                          << db(tail, held) << " dB" << std::endl;
                check(finite(wg) && std::abs(cents) < 10.0 && std::abs(lvl) < 4.0,
                      "Modell: the built " + nm + " speaks at the recording's pitch and level");
                check(dist < 12.0, "Modell: the " + nm + "'s partials near the recording's");
                check(db(tail, held) < -30.0, "Modell: the " + nm + " stops when the key is let go");
            }
            // upper partials: +12 dB above 3 kHz, the lows the same
            {
                auto hi = note(
                    [](EngineParams &p)
                    {
                        p.pipeSnd[0].hiFreq = 3000.0f;
                        p.pipeSnd[0].hiGain = 12.0f;
                    },
                    1.5, -1, "64_obertoene_laut");
                auto band = [&](const juce::AudioBuffer<float> &b, bool high)
                { return bandE(b, high ? 6000.0 : 1200.0, high, 0.8, 1.4); };
                std::cout << "Obertoene +12 dB: highs " << db(band(hi, true), band(dry, true))
                          << " dB, lows " << db(band(hi, false), band(dry, false)) << " dB"
                          << std::endl;
                check(db(band(hi, true), band(dry, true)) > 5.0 &&
                          std::abs(db(band(hi, false), band(dry, false))) < 1.5,
                      "Obertoene: the upper partials alone get louder");
                auto sp = note(
                    [](EngineParams &p)
                    {
                        p.pipeSnd[0].hiFreq = 2000.0f;
                        p.pipeSnd[0].hiShape = 1.0f;
                    },
                    1.5, -1, "");
                check(finite(sp), "Obertoene: transient shaper finite");
            }
            // air inversion: a far pipe gets its highs back
            {
                auto far = [&](float inv)
                {
                    return note(
                        [inv](EngineParams &p)
                        {
                            p.air = 1.0f;
                            p.airInvert = inv;
                            p.distAmount = 1.0f;
                        },
                        1.2, -1, "", false, 40.0f);
                };
                auto f0 = far(0.0f), fH = far(0.5f), f1 = far(1.0f);
                auto hiE = [&](const juce::AudioBuffer<float> &b)
                {
                    return bandE(b, 5000.0, true, 0.6, 1.1) /
                           juce::jmax(1e-30, bandE(b, 1500.0, false, 0.6, 1.1));
                };
                auto noAir = note(
                    [](EngineParams &p)
                    {
                        p.air = 0.0f;
                        p.distAmount = 1.0f;
                    },
                    1.2, -1, "", false, 40.0f);
                std::cout << "(air off vs on at 40 m: highs " << db(hiE(noAir), hiE(f0)) << " dB)"
                          << std::endl;
                std::cout << "Luft umkehren (pipe at 40 m): highs 50 % " << db(hiE(fH), hiE(f0))
                          << " dB, 100 % " << db(hiE(f1), hiE(f0)) << " dB" << std::endl;
                check(db(hiE(fH), hiE(f0)) > 2.0 && db(hiE(f1), hiE(fH)) > 2.0,
                      "Luft umkehren: distant highs restored and exaggerated");
            }
            // resonated clicks: the key click rings at the pitch of the key
            {
                // A recorded click can still contain broadband sound in the tail window.
                // Use a short impulse so this test measures the resonator's own ringing.
                auto clickLibrary = std::make_shared<SampleLibrary>(*lib);
                auto impulse = std::make_shared<Sample>();
                impulse->sampleRate = fsr;
                impulse->data.assign(128, 0.0f);
                impulse->data.front() = 1.0f;
                NoiseSample click;
                click.sample = impulse;
                click.kind = "down";
                clickLibrary->clicksDown = {click};
                clickLibrary->clicksUp.clear();
                auto plain = note([](EngineParams &p) { p.stopOn = {}; }, 1.0, 0.5, "", true, 0.0f,
                                  clickLibrary);
                auto res = note(
                    [](EngineParams &p)
                    {
                        p.stopOn = {};
                        p.resClick = 1.0f;
                        p.resDecay = 0.6f;
                    },
                    1.0, 0.5, "65_klick_resonanz", true, 0.0f, clickLibrary);
                // where is the energy of the ringing? a resonator test at the key's pitch vs. half
                // a tone away
                const double hz = (pa.measuredHz > 0 ? pa.measuredHz : pa.nominalHz);
                auto atF = [&](const juce::AudioBuffer<float> &b, double f)
                {
                    double c = 0, s2 = 0;
                    for (int i = (int)(0.05 * fsr); i < (int)(0.45 * fsr); ++i)
                    {
                        const double ph = juce::MathConstants<double>::twoPi * f * i / fsr;
                        c += b.getSample(0, i) * std::cos(ph);
                        s2 += b.getSample(0, i) * std::sin(ph);
                    }
                    return c * c + s2 * s2;
                };
                const double tail = energy(res, 0.15, 0.45, fsr),
                             tailPlain = energy(plain, 0.15, 0.45, fsr);
                std::cout << "Klick-Resonanz: tail " << db(tail, tailPlain)
                          << " dB over the plain click, at the key's pitch "
                          << db(atF(res, hz), atF(res, hz * 1.06)) << " dB over a semitone up"
                          << std::endl;
                check(finite(res) && tail > 1.0e-12 && db(tail, tailPlain) > 6.0 &&
                          db(atF(res, hz), atF(res, hz * 1.06)) > 10.0,
                      "Klick-Resonanz: the click rings at the key's pitch");
            }
            // glitches: all four, each changes the sound, everything finite
            {
                const char *names[]{"stutter", "splice", "zero", "clip"};
                for (int k = 0; k < 4; ++k)
                {
                    auto g = note(
                        [k](EngineParams &p)
                        {
                            float *f[]{&p.glitch.stutter, &p.glitch.splice, &p.glitch.zero,
                                       &p.glitch.clip};
                            *f[k] = 1.0f;
                        },
                        7.0, 6.5, "66_glitch_" + juce::String(names[k]));
                    auto ref = note([](EngineParams &) {}, 7.0, 6.5, "");
                    double d = 0;
                    for (int i = 0; i < g.getNumSamples(); ++i)
                    {
                        const double x = g.getSample(0, i) - ref.getSample(0, i);
                        d += x * x;
                    }
                    float pk = 0;
                    for (int i = 0; i < g.getNumSamples(); ++i)
                        pk = juce::jmax(pk, std::abs(g.getSample(0, i)));
                    std::cout << "glitch " << names[k] << ": difference "
                              << db(d, energy(ref, 0, 7.0, fsr)) << " dB, peak "
                              << juce::Decibels::gainToDecibels(pk) << " dB" << std::endl;
                    check(finite(g) && db(d, energy(ref, 0, 7.0, fsr)) > -40.0 && pk < 1.0f,
                          juce::String("glitch ") + names[k] + " changes the sound, finite");
                }
            }
            // per-pipe modulation of the new targets: a route from a constant source (LFO 1,
            // square, almost still: +1) must sound exactly like setting the stop's parameter by
            // hand
            {
                auto lfoOne = [](EngineParams &p, int tgt, float amt)
                {
                    p.mod.lfo[0].shape = shSquare;
                    p.mod.lfo[0].rate = 1.0e-4f;
                    p.mod.lfo[0].spread = 0.0f;
                    p.mod.routes[0] = {srcLfo1, tgt, amt, false};
                };
                auto maxDiff =
                    [](const juce::AudioBuffer<float> &a, const juce::AudioBuffer<float> &b)
                {
                    float m = 0.0f;
                    for (int c = 0; c < 2; ++c)
                        for (int i = 0; i < a.getNumSamples(); ++i)
                            m = juce::jmax(m, std::abs(a.getSample(c, i) - b.getSample(c, i)));
                    return m;
                };
                struct Case
                {
                    const char *name;
                    int tgt;
                    float amt;
                    std::function<void(EngineParams &)> direct;
                    bool degMode;
                };
                const std::vector<Case> cases{
                    {"Ansprache", tgtAttack, 0.5f,
                     [](EngineParams &p) { p.pipeSnd[0].attGain = 0.5f; }, false},
                    {"Ansprache Schaerfe", tgtAttSharp, 0.75f,
                     [](EngineParams &p) { p.pipeSnd[0].attSharp = 0.75f; }, false},
                    {"Nur Ansprache", tgtAttIso, 1.0f,
                     [](EngineParams &p) { p.pipeSnd[0].attIso = 1.0f; }, false},
                    {"Ansprache wiederholen", tgtAttRep, 0.6f,
                     [](EngineParams &p) { p.pipeSnd[0].attRep = 0.6f; }, false},
                    {"Abriss", tgtPuff, 1.0f, [](EngineParams &p) { p.pipeSnd[0].puff = 1.0f; },
                     false},
                    {"Obertoene ab", tgtHiFreq, 0.25f,
                     [](EngineParams &p)
                     {
                         p.pipeSnd[0].hiFreq = 8000.0f;
                         p.pipeSnd[0].hiGain = 9.0f;
                     },
                     false},
                    {"Obertoene Pegel", tgtHiGain, 0.25f,
                     [](EngineParams &p) { p.pipeSnd[0].hiGain = 6.0f; }, false},
                    {"Obertoene Anschlag", tgtHiShape, 1.0f,
                     [](EngineParams &p) { p.pipeSnd[0].hiShape = 1.0f; }, false},
                    {"Luft umkehren", tgtAirInvert, 1.0f,
                     [](EngineParams &p) { p.airInvert = 1.0f; }, false},
                    {"Wolke Menge", tgtCloudMix, 0.7f,
                     [](EngineParams &p) { p.cloud[0].mix = 0.7f; }, false},
                    {"Koernung", tgtDegGrain, 0.5f, [](EngineParams &p) { p.deg.grain = 1.0f; },
                     true},
                    {"Bittiefe", tgtDegBits, -1.0f, [](EngineParams &p) { p.deg.bits = 3.0f; },
                     true},
                    {"Abtastrate", tgtDegRate, -0.5f,
                     [](EngineParams &p) { p.deg.rateHz = 2756.25f; }, true},
                };
                for (const auto &cs : cases)
                {
                    const bool hiFreqCase = cs.tgt == tgtHiFreq;
                    auto base = [&](EngineParams &p)
                    {
                        p.airInvert = 0.0f;
                        if (cs.degMode)
                        {
                            p.deg.perPipe = true;
                            p.deg.amount = 1.0f;
                            p.deg.grain = 0.5f;
                            p.deg.bits = 16.0f;
                            p.deg.rateHz = 22050.0f;
                            p.deg.dropouts = 0.0f;
                            p.deg.wobble = 0.0f;
                        }
                        if (hiFreqCase)
                            p.pipeSnd[0].hiGain = 9.0f; // the frequency only matters with a level
                    };
                    const float dist = cs.tgt == tgtAirInvert ? 30.0f : 0.0f;
                    auto viaMod = note(
                        [&](EngineParams &p)
                        {
                            base(p);
                            lfoOne(p, cs.tgt, cs.amt);
                        },
                        1.6, 1.0, "", false, dist);
                    auto byHand = note(
                        [&](EngineParams &p)
                        {
                            base(p);
                            cs.direct(p);
                        },
                        1.6, 1.0, "", false, dist);
                    auto plain = note([&](EngineParams &p) { base(p); }, 1.6, 1.0, "", false, dist);
                    const float d = maxDiff(viaMod, byHand), changed = maxDiff(byHand, plain);
                    std::cout << "per-pipe target " << cs.name << ": route vs by hand max diff "
                              << d << " (the setting itself changes up to " << changed << ")"
                              << std::endl;
                    check(finite(viaMod) && d < 1.0e-6f && changed > 1.0e-4f,
                          juce::String("per-pipe target ") + cs.name + " = the parameter by hand");
                }
                // glitches (random draws differ): the route turns them on, the result changes and
                // stays finite
                const int gt[]{tgtStutter, tgtSplice, tgtZero, tgtClip};
                const char *gn[]{"stutter", "splice", "zero", "clip"};
                auto ref = note([](EngineParams &) {}, 7.0, 6.5, "");
                for (int k = 0; k < 4; ++k)
                {
                    auto g = note([&](EngineParams &p) { lfoOne(p, gt[k], 1.0f); }, 7.0, 6.5,
                                  k == 0 ? "67_glitch_per_pipe_mod" : "");
                    double d2 = 0;
                    for (int i = 0; i < g.getNumSamples(); ++i)
                    {
                        const double x = g.getSample(0, i) - ref.getSample(0, i);
                        d2 += x * x;
                    }
                    std::cout << "per-pipe target glitch " << gn[k] << ": difference "
                              << db(d2, energy(ref, 0, 7.0, fsr)) << " dB" << std::endl;
                    check(finite(g) && db(d2, energy(ref, 0, 7.0, fsr)) > -40.0,
                          juce::String("per-pipe target glitch ") + gn[k] + " works");
                }
                // a different value for every pipe: Ansprache from the key position, low key vs.
                // high key are not the same
                {
                    auto keyed =
                        note([&](EngineParams &p)
                             { p.mod.routes[0] = {srcKey, tgtAttack, 1.0f, false}; }, 1.0, -1, "");
                    auto flat = note([](EngineParams &) {}, 1.0, -1, "");
                    const double kr =
                        db(energy(keyed, tOn, tAtt, fsr), energy(flat, tOn, tAtt, fsr));
                    std::cout << "per-pipe Ansprache from the key position (a' sits a bit above "
                                 "the middle): attack "
                              << kr << " dB" << std::endl;
                    check(std::abs(kr) > 0.3,
                          "per-pipe target: Ansprache follows the key position");
                }
            }
        }

        // ---------------- the tuning in space: beats, Tonnetz, difference tones; ice walls; double
        // / long exposure ----------------
        {
            // two (or more) Praestant notes held together; returns the engine so its state can be
            // read
            auto chord = [&](OrganEngine &e, std::function<void(EngineParams &)> setup,
                             std::vector<int> midis, double secs, int outMode,
                             juce::AudioBuffer<float> *keepOut)
            {
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.outputMode = outMode;
                setup(p);
                const int ch = outMode == 0 ? 2 : (outMode + 1) * (outMode + 1);
                const int total = (int)(secs * fsr);
                juce::AudioBuffer<float> b(ch, B);
                if (keepOut != nullptr)
                {
                    keepOut->setSize(ch, total);
                    keepOut->clear();
                }
                for (int pos = 0; pos < total; pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        for (int m : midis)
                            mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)100), 0);
                    b.clear();
                    e.process(b, mb, p);
                    if (keepOut != nullptr)
                        for (int c = 0; c < ch; ++c)
                            keepOut->copyFrom(c, pos, b, c, 0, juce::jmin(B, total - pos));
                }
            };
            auto finiteB = [](const juce::AudioBuffer<float> &b)
            {
                for (int c = 0; c < b.getNumChannels(); ++c)
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        if (!std::isfinite(b.getSample(c, i)))
                            return false;
                return true;
            };
            // beats in 1/4-comma meantone (ideal): pure third c'-e' still, fifth c'-g' slow, wolf
            // g#-eb' fast
            {
                struct Iv
                {
                    const char *name;
                    int a, b;
                    float lo, hi;
                };
                const Iv ivs[]{{"major third c'-e' (pure)", 60, 64, -0.01f, 0.05f},
                               {"fifth c'-g'", 60, 67, 1.8f, 3.2f},
                               {"minor third e'-g'", 64, 67, 2.0f, 6.5f},
                               {"wolf fifth g#-eb'", 56, 63, 6.0f, 16.0f}};
                float rates[4]{};
                for (int k = 0; k < 4; ++k)
                {
                    OrganEngine e;
                    chord(
                        e, [](EngineParams &p) { p.motionMode[0] = (int)Motion::Beat; },
                        {ivs[k].a, ivs[k].b}, 2.0, 1, nullptr);
                    rates[k] = e.beatMaxNow.load();
                    std::cout << "beats " << ivs[k].name << ": " << rates[k] << " Hz" << std::endl;
                    check(rates[k] >= ivs[k].lo && rates[k] <= ivs[k].hi,
                          juce::String("beats: ") + ivs[k].name);
                }
                // as recorded: the pure third beats a little (the pipes are not exactly in tune)
                OrganEngine er;
                chord(
                    er,
                    [](EngineParams &p)
                    {
                        p.beatIdeal = false;
                        p.motionMode[0] = (int)Motion::Beat;
                    },
                    {60, 64}, 2.0, 1, nullptr);
                std::cout << "beats major third as recorded: " << er.beatMaxNow.load() << " Hz"
                          << std::endl;
                check(er.beatMaxNow.load() > rates[0],
                      "beats: the recorded pipes beat where the tuning is pure");
                // motion "Schwebung": the wolf pipes have turned far, the pure third has not moved
                OrganEngine ew, et;
                auto beatMotion = [](EngineParams &p)
                {
                    p.motionMode[0] = (int)Motion::Beat;
                    p.motionRate[0] = 0.08f;
                };
                chord(ew, beatMotion, {56, 63}, 3.0, 1, nullptr);
                chord(et, beatMotion, {60, 64}, 3.0, 1, nullptr);
                const float turnWolf = ew.beatTurn[0][(size_t)keyIndexForMidi(56)].load(),
                            turnThird = et.beatTurn[0][(size_t)keyIndexForMidi(60)].load();
                std::cout << "Schwebung motion after 3 s: wolf pipe turned to " << turnWolf
                          << " deg, pure third " << turnThird << " deg" << std::endl;
                check(std::abs(std::remainder(turnThird, 360.0f)) < 2.0f && turnWolf > 20.0f,
                      "Schwebung: the wolf spins, the pure third stands still");
            }
            // Tonnetz: meantone keeps c-e-g together and puts g# and eb at opposite edges;
            // Pythagorean lines the fifths up
            {
                auto placeOf = [&](int t, int midi)
                {
                    float sf, st;
                    const auto kt = makeKeyTuning(t);
                    return tonnetzPlaces(kt, tuningStepCents(t), sf,
                                         st)[(size_t)keyIndexForMidi(midi)];
                };
                auto show = [&](int t, const char *name)
                {
                    std::cout << "Tonnetz " << name << ":";
                    for (int m : {60, 62, 64, 65, 67, 69, 71, 63, 68})
                    {
                        auto q = placeOf(t, m);
                        std::cout << " " << helmholtzName(m) << "(" << q.a << "," << q.b << ")";
                    }
                    std::cout << std::endl;
                };
                show(0, "1/4-comma");
                show(5, "Pythagorean");
                show(6, "equal");
                const auto c = placeOf(0, 60), e = placeOf(0, 64), g = placeOf(0, 67),
                           gs = placeOf(0, 68), eb = placeOf(0, 63);
                auto dist = [](TonnetzPlace x, TonnetzPlace y)
                { return std::abs(x.a - y.a) + std::abs(x.b - y.b); };
                bool pythLine = true;
                for (int m = 60; m < 72; ++m)
                    if (keyIndexForMidi(m) >= 0)
                        pythLine = pythLine && placeOf(5, m).b == 0;
                check(dist(c, e) <= 1 && dist(c, g) <= 1 && dist(gs, eb) >= 4 && pythLine,
                      "Tonnetz: meantone triad compact, the wolf a seam, Pythagorean a chain of "
                      "fifths");
                std::array<Pos, kNumKeys> pos{};
                LayoutSettings ls;
                ls.type = (int)Layout::Tonnetz;
                const auto kt = makeKeyTuning(0);
                generateLayout(ls, 0, pos, &kt, 0.0);
                bool ok = true;
                for (auto &q : pos)
                    ok = ok && std::isfinite(q.az) && std::abs(q.el) <= 85.0f;
                check(ok, "Tonnetz: a layout on the sphere");
            }
            // "Gehaeuse": each side evenly by its pipes' widths - no squeezed bass where the short octave
            // lacks notes, the two sides alike in the middle, the treble closer than the bass
            {
                std::array<Pos, kNumKeys> pos{};
                LayoutSettings ls;
                ls.type = (int)Layout::Case;
                ls.width = 120.0f;
                generateLayout(ls, 0, pos);
                bool even = true;
                std::array<float, 2> first{}, last{};
                float worstJump = 0.0f;
                for (int side = 0; side < 2; ++side)
                {
                    std::vector<float> az;
                    for (int k : keysByPitch())
                        if ((kPhysKeys[(size_t)k] % 2 == 0) == (side == 0))
                            az.push_back(std::abs(pos[(size_t)k].az));
                    std::vector<float> step;
                    for (size_t i = 1; i < az.size(); ++i)
                        step.push_back(az[i] - az[i - 1]);
                    for (size_t i = 0; i < step.size(); ++i)
                    {
                        even = even && step[i] > 0.0f;
                        if (i > 0)
                            worstJump = juce::jmax(worstJump, step[i] / juce::jmax(1.0e-6f, step[i - 1]));
                    }
                    first[(size_t)side] = step.front();
                    last[(size_t)side] = step.back();
                }
                std::cout << "Gehaeuse: first steps " << first[0] << " / " << first[1] << " deg, last " << last[0] << " / "
                          << last[1] << " deg, the largest jump between neighbouring steps x" << worstJump << std::endl;
                check(even && worstJump < 1.15f && std::abs(first[0] / first[1] - 1.0f) < 0.15f && last[0] < first[0] &&
                          last[1] < first[1],
                      "Gehaeuse: both sides evenly spaced by the pipes' widths, alike in the middle, closer in the treble");
            }
            // difference tones: a held fifth c'-g' sounds c (an octave below c') between / below
            // the pipes
            {
                const double fC = meantoneHz(60), fG = meantoneHz(67), fd = fG - fC;
                juce::AudioBuffer<float> with, without;
                OrganEngine e1, e0;
                chord(
                    e1,
                    [](EngineParams &p)
                    {
                        p.ghostLevel = 1.0f;
                        p.ghostPlace = 1.0f;
                    },
                    {60, 67}, 2.5, 1, &with);
                chord(e0, [](EngineParams &) {}, {60, 67}, 2.5, 1, &without);
                auto atF = [&](const juce::AudioBuffer<float> &b, int c, double f)
                {
                    double re = 0, im = 0;
                    for (int i = (int)(1.2 * fsr); i < (int)(2.4 * fsr); ++i)
                    {
                        const double ph = juce::MathConstants<double>::twoPi * f * i / fsr;
                        re += b.getSample(c, i) * std::cos(ph);
                        im += b.getSample(c, i) * std::sin(ph);
                    }
                    return re * re + im * im;
                };
                const double gain =
                    10.0 * std::log10(atF(with, 0, fd) / juce::jmax(1e-30, atF(without, 0, fd)));
                // the ghost sits below: Z (ACN 2) negative relative to W at the difference
                // frequency
                double zw = 0;
                for (int i = (int)(1.2 * fsr); i < (int)(2.4 * fsr); ++i)
                    zw += (double)(with.getSample(2, i) - without.getSample(2, i)) *
                          (with.getSample(0, i) - without.getSample(0, i));
                std::cout << "difference tone of c'-g': " << fd << " Hz, " << gain
                          << " dB over the plain fifth at that frequency, ghosts "
                          << e1.ghostsNow.load()
                          << ", below the listener: " << (zw < 0 ? "yes" : "no") << std::endl;
                writeWav(outDir.getChildFile("70_differenzton_quinte.wav"), with, fsr);
                check(e1.ghostsNow.load() >= 1 && gain > 10.0 && zw < 0 && finiteB(with),
                      "difference tones: the fifth's ghost an octave below c', under the floor");
            }
            // ice: the reflections chirp - low frequencies of the early reflections arrive later
            {
                DispersionBank bank;
                const int N = 8192;
                std::vector<float> x((size_t)N, 0.0f);
                x[0] = 1.0f;
                float *px = x.data();
                bank.process(&px, 1, N, 64, -0.9f);
                auto peakAt = [&](bool low)
                {
                    juce::IIRFilter fl;
                    fl.setCoefficients(low ? juce::IIRCoefficients::makeLowPass(fsr, 300.0)
                                           : juce::IIRCoefficients::makeHighPass(fsr, 4000.0));
                    double best = 0;
                    int at = 0, i0 = 0;
                    double acc = 0, tot = 0;
                    for (int i = 0; i < N; ++i)
                    {
                        const double y = fl.processSingleSampleRaw(x[(size_t)i]);
                        acc += y * y * i;
                        tot += y * y;
                        if (std::abs(y) > best)
                        {
                            best = std::abs(y);
                            i0 = i;
                        }
                    }
                    at = (int)(acc / juce::jmax(1e-30, tot));
                    (void)i0;
                    return at;
                };
                const int tl = peakAt(true), th = peakAt(false);
                std::cout << "ice: all-pass chain, energy arrives at " << tl / 48.0
                          << " ms (below 300 Hz) and " << th / 48.0 << " ms (above 4 kHz)"
                          << std::endl;
                juce::AudioBuffer<float> iceB, plainB;
                OrganEngine e1, e0;
                auto room = [](EngineParams &p)
                {
                    p.room.on = true;
                    p.room.width = 12;
                    p.room.length = 18;
                    p.room.height = 8;
                    p.clickLevel = 0.8f;
                };
                chord(
                    e1,
                    [&](EngineParams &p)
                    {
                        room(p);
                        p.ice = 1.0f;
                        p.iceLen = 0.8f;
                    },
                    {69}, 1.5, 3, &iceB);
                chord(e0, room, {69}, 1.5, 3, &plainB);
                double d = 0, e = 0;
                for (int i = 0; i < iceB.getNumSamples(); ++i)
                {
                    const double t = iceB.getSample(0, i) - plainB.getSample(0, i);
                    d += t * t;
                    e += (double)plainB.getSample(0, i) * plainB.getSample(0, i);
                }
                std::cout << "ice in the Saal: difference "
                          << 10.0 * std::log10(d / juce::jmax(1e-30, e)) << " dB" << std::endl;
                writeWav(outDir.getChildFile("71_eis_saal.wav"), iceB, fsr);
                check(tl > th + 48 && finiteB(iceB) && d > 1e-4 * e,
                      "ice: the lows come later (a falling chirp), the Saal changes");
            }
            // double exposure (class): an impulse from the left comes back 0.5 s later, mirrored to
            // the right / turned to the front
            {
                const int N = (int)(1.0 * fsr);
                auto runDex = [&](int mirror, float turn, double &azBack, double &level)
                {
                    DoubleExposure dx;
                    dx.prepare(fsr, 2);
                    std::vector<std::vector<float>> ch(16, std::vector<float>((size_t)N, 0.0f));
                    float enc[kMaxAmbiChannels]{};
                    encodeAmbiX(90.0f, 0.0f, 3, enc); // from the left
                    for (int c = 0; c < 16; ++c)
                        ch[(size_t)c][100] = enc[c];
                    std::vector<float *> pp;
                    for (auto &v : ch)
                        pp.push_back(v.data());
                    DoubleExposureParams dp;
                    dp.mix = 1.0f;
                    dp.time = 0.5f;
                    dp.mirror = mirror;
                    dp.turn = turn;
                    dp.fade = 0.0f;
                    for (int pos = 0; pos < N; pos += 256)
                    {
                        std::vector<float *> q;
                        for (auto *x : pp)
                            q.push_back(x + pos);
                        dx.process(q.data(), 16, false, juce::jmin(256, N - pos), dp);
                    }
                    double w = 0, y = 0, x = 0, e2 = 0;
                    for (int i = (int)(0.45 * fsr); i < N; ++i)
                    {
                        w += ch[0][(size_t)i];
                        y += ch[1][(size_t)i];
                        x += ch[3][(size_t)i];
                        e2 += ch[0][(size_t)i] * ch[0][(size_t)i];
                    }
                    azBack = juce::radiansToDegrees(std::atan2(y, x));
                    level = e2;
                };
                double a0, l0, a1, l1, a2, l2;
                runDex(0, 0.0f, a0, l0);
                runDex(1, 0.0f, a1, l1);
                runDex(0, -90.0f, a2, l2);
                std::cout << "double exposure: the copy comes from " << a0 << " deg (plain), " << a1
                          << " deg (mirrored), " << a2 << " deg (turned -90)" << std::endl;
                check(std::abs(a0 - 90.0) < 3.0 && std::abs(a1 + 90.0) < 3.0 &&
                          std::abs(a2) < 3.0 && l0 > 0.0,
                      "double exposure: delayed, mirrored, turned");
                // in the engine: the field of 1 s ago laid over the present, everything finite
                juce::AudioBuffer<float> dexB;
                OrganEngine ed;
                chord(
                    ed,
                    [](EngineParams &p)
                    {
                        p.dex.mix = 0.8f;
                        p.dex.time = 0.7f;
                        p.dex.turn = 120.0f;
                        p.dex.again = 0.5f;
                    },
                    {60, 64, 67}, 2.0, 3, &dexB);
                std::vector<float *> chp;
                for (int c = 0; c < dexB.getNumChannels(); ++c)
                    chp.push_back(dexB.getWritePointer(c));
                EngineParams pp;
                pp.dex.mix = 0.8f;
                pp.dex.time = 0.7f;
                pp.dex.turn = 120.0f;
                pp.dex.again = 0.5f;
                pp.outputMode = 3;
                for (int pos = 0; pos < dexB.getNumSamples(); pos += 512)
                {
                    std::vector<float *> q;
                    for (auto *x : chp)
                        q.push_back(x + pos);
                    ed.applyPhotoFx(q.data(), 3, juce::jmin(512, dexB.getNumSamples() - pos), pp);
                }
                writeWav(outDir.getChildFile("72_doppelbelichtung.wav"), dexB, fsr);
                check(finiteB(dexB), "double exposure in the engine: finite");
            }
            // long exposure (class): a burst from the front leaves a trail there that fades over
            // the exposure time
            {
                const int N = (int)(3.0 * fsr);
                LongExposure lx;
                lx.prepare(fsr);
                std::vector<std::vector<float>> ch(16, std::vector<float>((size_t)N, 0.0f));
                float enc[kMaxAmbiChannels]{};
                encodeAmbiX(0.0f, 0.0f, 3, enc);
                juce::Random rnd(3);
                for (int i = 0; i < (int)(0.1 * fsr); ++i)
                {
                    const float v = 0.3f * (rnd.nextFloat() * 2.0f - 1.0f);
                    for (int c = 0; c < 16; ++c)
                        ch[(size_t)c][(size_t)i] = v * enc[c];
                }
                std::vector<float *> pp;
                for (auto &v : ch)
                    pp.push_back(v.data());
                LongExposureParams lp;
                lp.mix = 1.0f;
                lp.time = 2.0f;
                lp.bright = 0.6f;
                for (int pos = 0; pos < N; pos += 256)
                {
                    std::vector<float *> q;
                    for (auto *x : pp)
                        q.push_back(x + pos);
                    lx.process(q.data(), 16, false, juce::jmin(256, N - pos), lp);
                }
                auto win = [&](double t0, double t1, double &w2, double &az)
                {
                    double y = 0, x = 0;
                    w2 = 0;
                    for (int i = (int)(t0 * fsr); i < (int)(t1 * fsr); ++i)
                    {
                        const double w = ch[0][(size_t)i];
                        w2 += w * w;
                        y += w * ch[1][(size_t)i];
                        x += w * ch[3][(size_t)i];
                    }
                    az = juce::radiansToDegrees(std::atan2(y, x));
                };
                double eBurst, azB, e05, az05, e15, az15;
                win(0.0, 0.1, eBurst, azB);
                win(0.4, 0.6, e05, az05);
                win(1.4, 1.6, e15, az15);
                const double d05 = 10.0 * std::log10(e05 / eBurst * 0.5),
                             d15 = 10.0 * std::log10(e15 / eBurst * 0.5);
                std::cout << "long exposure (2 s): trail at 0.5 s " << d05 << " dB, at 1.5 s "
                          << d15 << " dB (burst = 0 dB), from " << az05 << " deg" << std::endl;
                check(d05 > -30.0 && d15 < d05 - 10.0 && std::abs(az05) < 15.0,
                      "long exposure: a trail where the sound was, fading");
                // in the engine: a rotating pipe paints a ring
                juce::AudioBuffer<float> exB;
                OrganEngine ex;
                chord(
                    ex,
                    [](EngineParams &p)
                    {
                        p.motionMode[0] = (int)Motion::Rotation;
                        p.motionRate[0] = 0.5f;
                    },
                    {69}, 2.0, 3, &exB);
                std::vector<float *> chp;
                for (int c = 0; c < exB.getNumChannels(); ++c)
                    chp.push_back(exB.getWritePointer(c));
                EngineParams pp2;
                pp2.expo.mix = 0.8f;
                pp2.expo.time = 6.0f;
                pp2.outputMode = 3;
                for (int pos = 0; pos < exB.getNumSamples(); pos += 512)
                {
                    std::vector<float *> q;
                    for (auto *x : chp)
                        q.push_back(x + pos);
                    ex.applyPhotoFx(q.data(), 3, juce::jmin(512, exB.getNumSamples() - pos), pp2);
                }
                writeWav(outDir.getChildFile("73_belichtung_ring.wav"), exB, fsr);
                check(finiteB(exB), "long exposure in the engine: finite");
            }
        }

        // ---------------- "Raumverfall" and "Körnerwolke" ----------------
        {
            // energy per Ambisonics degree (0..3) of a rendered buffer, and the direction of the
            // first-order vector
            auto degreeEnergy =
                [](const juce::AudioBuffer<float> &b, int from, std::array<double, 4> &e)
            {
                e.fill(0.0);
                for (int c = 0; c < juce::jmin(16, b.getNumChannels()); ++c)
                {
                    const int l = (int)std::floor(std::sqrt((double)c) + 1e-9);
                    for (int i = from; i < b.getNumSamples(); ++i)
                        e[(size_t)l] += (double)b.getSample(c, i) * b.getSample(c, i);
                }
            };
            auto direction = [](const juce::AudioBuffer<float> &b, int from, double &az, double &rE)
            {
                double wy = 0, wx = 0, wz = 0, ww = 0, yy = 0, xx = 0, zz = 0;
                for (int i = from; i < b.getNumSamples(); ++i)
                {
                    const double w = b.getSample(0, i), y = b.getSample(1, i),
                                 z = b.getSample(2, i), x = b.getSample(3, i);
                    wy += w * y;
                    wx += w * x;
                    wz += w * z;
                    ww += w * w;
                    yy += y * y;
                    xx += x * x;
                    zz += z * z;
                }
                az = juce::radiansToDegrees(std::atan2(wy, wx));
                rE = std::sqrt(wx * wx + wy * wy + wz * wz) /
                     juce::jmax(1e-30, ww); // 1 = one direction, 0 = all around
            };
            auto place = [&](OrganEngine &e, float az, float el)
            {
                e.baseAz[0][(size_t)keyA] = az;
                e.baseEl[0][(size_t)keyA] = el;
                e.baseDist[0][(size_t)keyA] = 4.0f;
            };
            const int from = (int)(0.3 * fsr);
            std::array<double, 4> e0{}, e1{}, e2{};
            OrganEngine a0, a1, a2, a3;
            for (auto *e : {&a0, &a1, &a2, &a3})
                place(*e, -50.0f, 10.0f);
            auto dry = run([](EngineParams &) {}, 1.5, -1, "", 16, &a0);
            auto half = run([](EngineParams &p) { p.space.erode = 0.5f; }, 1.5, -1,
                            "50_space_erode_half", 16, &a1);
            auto full = run([](EngineParams &p) { p.space.erode = 1.0f; }, 1.5, -1, "", 16, &a2);
            degreeEnergy(dry, from, e0);
            degreeEnergy(half, from, e1);
            degreeEnergy(full, from, e2);
            auto rel = [](double a, double b)
            { return 10.0 * std::log10(juce::jmax(1e-30, a) / juce::jmax(1e-30, b)); };
            std::cout << "space erode 50 %: degree 0 " << rel(e1[0], e0[0]) << " dB, 1 "
                      << rel(e1[1], e0[1]) << " dB, 2 " << rel(e1[2], e0[2]) << " dB, 3 "
                      << rel(e1[3], e0[3]) << " dB; 100 %: degree 1 " << rel(e2[1], e0[1]) << " dB"
                      << std::endl;
            check(std::abs(rel(e1[0], e0[0])) < 0.01 && std::abs(rel(e1[1], e0[1])) < 0.01 &&
                      std::abs(rel(e1[2], e0[2]) + 6.0) < 1.0 && rel(e1[3], e0[3]) < -60.0 &&
                      rel(e2[1], e0[1]) < -60.0,
                  "space: erosion takes the orders away from the top (1.5 of 3 left)");

            // the direction grid: four directions - the pipe is heard from the nearest one
            {
                OrganEngine g;
                place(g, -50.0f, 10.0f);
                auto b = run([](EngineParams &p) { p.space.grid = 1.0f; }, 1.0, -1, "", 16, &g);
                double az, rE;
                direction(b, from, az, rE);
                float gaz[4], gel[4];
                fibonacciDirs(4, gaz, gel);
                double best = 1e9;
                for (int i = 0; i < 4; ++i)
                    best = juce::jmin(best, std::abs(std::remainder(az - (double)gaz[i], 360.0)));
                double azDry, rEDry;
                direction(dry, from, azDry, rEDry);
                std::cout << "space grid (4 directions): heard from az " << az << " (pipe at "
                          << azDry << "), " << best << " deg from a grid direction" << std::endl;
                check(gridCount(1.0f) == 4 && gridCount(0.0f) == 0 && best < 3.0,
                      "space: directions snap to the grid");
            }
            // bit depth / sample-and-hold of the directional channels: W untouched, the higher
            // orders hit hardest
            {
                OrganEngine g;
                place(g, -50.0f, 10.0f);
                auto b = run(
                    [](EngineParams &p)
                    {
                        p.space.bits = 4.0f;
                        p.space.rateHz = 2000.0f;
                    },
                    1.0, -1, "51_space_crush", 16, &g);
                std::array<double, 4> err{}, ref{};
                for (int c = 0; c < 16; ++c)
                {
                    const int l = (int)std::floor(std::sqrt((double)c) + 1e-9);
                    for (int i = from; i < b.getNumSamples(); ++i)
                    {
                        const double d = b.getSample(c, i) - dry.getSample(c, i);
                        err[(size_t)l] += d * d;
                        ref[(size_t)l] += (double)dry.getSample(c, i) * dry.getSample(c, i);
                    }
                }
                std::cout << "space crush: error per degree " << rel(err[0] + 1e-30, ref[0])
                          << " / " << rel(err[1], ref[1]) << " / " << rel(err[2], ref[2]) << " / "
                          << rel(err[3], ref[3]) << " dB" << std::endl;
                check(err[0] < 1e-20 && rel(err[1], ref[1]) < rel(err[3], ref[3]) &&
                          rel(err[3], ref[3]) > -20.0,
                      "space: crushing grows with the order, W stays clean");
            }
            // dropouts: directional channels fall silent now and then, W never
            {
                OrganEngine g;
                place(g, -50.0f, 10.0f);
                auto b = run([](EngineParams &p) { p.space.drops = 1.0f; }, 6.0, -1,
                             "52_space_dropouts", 16, &g);
                int silentFrames = 0, wSilent = 0, frames = 0;
                for (int pos = from; pos + 480 < b.getNumSamples(); pos += 480)
                {
                    ++frames;
                    for (int c = 1; c < 16; ++c)
                        if (b.getRMSLevel(c, pos, 480) <
                            1e-3f *
                                juce::jmax(1e-9f,
                                           dry.getRMSLevel(
                                               c, juce::jmin(pos, dry.getNumSamples() - 480), 480)))
                        {
                            ++silentFrames;
                            break;
                        }
                    if (b.getRMSLevel(0, pos, 480) < 1e-6f)
                        ++wSilent;
                }
                std::cout << "space dropouts: " << silentFrames << " of " << frames
                          << " frames with a silent channel, W silent " << wSilent << std::endl;
                check(silentFrames > 5 && wSilent == 0,
                      "space: dropouts silence directional channels, never W");
            }
            // aliasing: the field sampled at too few points - the level stays, the direction smears
            {
                OrganEngine g;
                place(g, -50.0f, 10.0f);
                auto b = run([](EngineParams &p) { p.space.alias = 1.0f; }, 1.5, -1,
                             "53_space_alias", 16, &g);
                degreeEnergy(b, from, e1);
                double d = 0;
                for (int c = 0; c < 16; ++c)
                    for (int i = from; i < b.getNumSamples(); ++i)
                    {
                        const double x = b.getSample(c, i) - dry.getSample(c, i);
                        d += x * x;
                    }
                const double tot0 = e0[0] + e0[1] + e0[2] + e0[3];
                std::cout << "space alias: W " << rel(e1[0], e0[0]) << " dB, change "
                          << rel(d, tot0) << " dB, degree 3 " << rel(e1[3], e0[3]) << " dB"
                          << std::endl;
                bool fin = true;
                for (int c = 0; c < 16; ++c)
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        fin = fin && std::isfinite(b.getSample(c, i));
                check(fin && std::abs(rel(e1[0], e0[0])) < 4.0 && rel(d, tot0) > -12.0,
                      "space: aliasing changes the field, not the level");
            }
            // weathering: the sphere wears away while it plays (2 s), and grows back in silence
            {
                OrganEngine g;
                place(g, -50.0f, 10.0f);
                auto b = run([](EngineParams &p) { p.space.weather = 2.0f; }, 3.0, -1,
                             "54_space_weather", 16, &g);
                const float worn = g.spaceErosionNow.load();
                std::array<double, 4> early{}, late{};
                juce::AudioBuffer<float> eb(16, (int)(0.3 * fsr)), lb(16, (int)(0.3 * fsr));
                for (int c = 0; c < 16; ++c)
                {
                    eb.copyFrom(c, 0, b, c, (int)(0.2 * fsr), eb.getNumSamples());
                    lb.copyFrom(c, 0, b, c, (int)(2.6 * fsr), lb.getNumSamples());
                }
                degreeEnergy(eb, 0, early);
                degreeEnergy(lb, 0, late);
                std::cout << "space weather 2 s: erosion after 3 s " << worn
                          << ", degree 1 share early " << early[1] / early[0] << ", late "
                          << late[1] / juce::jmax(1e-30, late[0]) << std::endl;
                check(worn > 0.99f &&
                          late[1] / juce::jmax(1e-30, late[0]) < 1e-4 * early[1] / early[0],
                      "space: weathering erodes the sphere over time");
            }
            // default: nothing changes (the shoebox reference files stay bit-identical, see the
            // null test)

            // grain cloud: the pipe dissolves into grains around it
            {
                OrganEngine c1, c2, c3;
                for (auto *e : {&c1, &c2, &c3})
                    place(*e, -50.0f, 0.0f);
                auto wide = run(
                    [](EngineParams &p)
                    {
                        auto &c = p.cloud[0];
                        c.mix = 1.0f;
                        c.spread = 180.0f;
                        c.density = 60.0f;
                        c.sizeMs = 80.0f;
                    },
                    3.0, -1, "55_cloud_sphere", 16, &c1);
                auto narrow = run(
                    [](EngineParams &p)
                    {
                        auto &c = p.cloud[0];
                        c.mix = 1.0f;
                        c.spread = 15.0f;
                        c.density = 60.0f;
                        c.sizeMs = 80.0f;
                    },
                    3.0, -1, "", 16, &c2);
                auto halfMix = run(
                    [](EngineParams &p)
                    {
                        auto &c = p.cloud[0];
                        c.mix = 0.5f;
                        c.spread = 90.0f;
                    },
                    3.0, -1, "55_cloud_half", 16, &c3);
                double azD, rD, azW, rW, azN, rN, azH, rH;
                direction(dry, from, azD, rD);
                direction(wide, from, azW, rW);
                direction(narrow, from, azN, rN);
                direction(halfMix, from, azH, rH);
                std::array<double, 4> ew{}, eh{};
                degreeEnergy(wide, from, ew);
                degreeEnergy(halfMix, from, eh);
                const double dryLen = (double)dry.getNumSamples() - from,
                             wideLen = (double)wide.getNumSamples() - from;
                const double lvlW = rel(ew[0] / wideLen, e0[0] / dryLen),
                             lvlH = rel(eh[0] / wideLen, e0[0] / dryLen);
                std::cout << "cloud: dry az " << azD << " rE " << rD << "; whole sphere rE " << rW
                          << ", level " << lvlW << " dB; 15 deg: az " << azN << " rE " << rN
                          << "; half mix level " << lvlH << " dB, rE " << rH << "; grains "
                          << c1.cloudGrainsNow.load() << std::endl;
                bool fin = true;
                for (auto *b : {&wide, &narrow, &halfMix})
                    for (int c = 0; c < 16; ++c)
                        for (int i = 0; i < b->getNumSamples(); ++i)
                            fin = fin && std::isfinite(b->getSample(c, i));
                check(fin && rW < 0.35 * rD && std::abs(lvlW) < 4.0,
                      "cloud: on the whole sphere the pipe has no direction any more, at about its "
                      "level");
                check(std::abs(std::remainder(azN - azD, 360.0)) < 10.0 && rN > 0.7 * rD,
                      "cloud: a narrow cloud stays at the pipe");
                check(std::abs(lvlH) < 3.0 && rH < rD && rH > rW, "cloud: half dry, half grains");
            }
            { // "Im Raum": a narrow cloud whose grains all fly into the room - no direction of the pipe
              // left, every grain from a place of its own; at 0 % nothing changes (the same grains)
                auto roomCloud = [&](float room, const juce::String &name)
                {
                    OrganEngine e;
                    place(e, -50.0f, 0.0f);
                    return run(
                        [&](EngineParams &p)
                        {
                            auto &c = p.cloud[0];
                            c.mix = 1.0f;
                            c.spread = 15.0f;
                            c.density = 60.0f;
                            c.sizeMs = 80.0f;
                            c.room = room;
                        },
                        3.0, -1, name, 16, &e);
                };
                const auto r0 = roomCloud(0.0f, ""), r1 = roomCloud(1.0f, "55_cloud_in_the_room");
                double az0, rE0, az1, rE1;
                direction(r0, from, az0, rE0);
                direction(r1, from, az1, rE1);
                std::array<double, 4> e0r{}, e1r{};
                degreeEnergy(r0, from, e0r);
                degreeEnergy(r1, from, e1r);
                const double lvl = 10.0 * std::log10((e1r[0] + 1e-30) / (e0r[0] + 1e-30));
                bool fin = true;
                for (int c = 0; c < 16; ++c)
                    for (int i = 0; i < r1.getNumSamples(); ++i)
                        fin = fin && std::isfinite(r1.getSample(c, i));
                std::cout << "cloud im Raum: around the pipe rE " << rE0 << " (az " << az0 << "), in the room rE "
                          << rE1 << " (az " << az1 << "), level " << lvl << " dB" << std::endl;
                check(fin && rE0 > 0.8 && rE1 < 0.5 && std::abs(std::remainder(az1 - az0, 360.0)) > 30.0 && std::abs(lvl) < 8.0,
                      "cloud im Raum: the grains fly anywhere into the room, the pipe's direction is gone");
            }
            { // per grain (as the IEM GranularEncoder): pitch, 2D, the spread's shape, the window
                auto grains = [&](const std::function<void(CloudParams &)> &set)
                {
                    OrganEngine e;
                    place(e, -50.0f, 0.0f);
                    return run(
                        [&](EngineParams &p)
                        {
                            auto &c = p.cloud[0];
                            c.mix = 1.0f;
                            c.spread = 90.0f;
                            c.density = 60.0f;
                            c.sizeMs = 80.0f;
                            set(c);
                        },
                        3.0, -1, "", 16, &e);
                };
                auto energy = [&](const juce::AudioBuffer<float> &b, int ch, bool diff)
                {
                    double s = 0.0;
                    for (int i = from + 1; i < b.getNumSamples(); ++i)
                    {
                        const double x = diff ? (double)b.getSample(ch, i) - b.getSample(ch, i - 1) : b.getSample(ch, i);
                        s += x * x;
                    }
                    return s;
                };
                // (brightness: the energy of the slope against the energy; an octave up is about 4x)
                auto bright = [&](const juce::AudioBuffer<float> &b) { return energy(b, 0, true) / (energy(b, 0, false) + 1e-30); };
                auto zShare = [&](const juce::AudioBuffer<float> &b)
                { return energy(b, 2, false) / (energy(b, 1, false) + energy(b, 3, false) + 1e-30); };
                const auto base = grains([](CloudParams &) {});
                const auto up = grains([](CloudParams &c) { c.pitch = 12.0f; });
                const auto shimmer = grains([](CloudParams &c) { c.pitchRnd = 12.0f; c.rateRnd = 1.0f; c.sizeRnd = 1.0f; });
                const auto rect = grains([](CloudParams &c) { c.attack = 0.0f; c.decay = 0.0f; });
                const auto sphere = grains([](CloudParams &c) { c.spread = 180.0f; });
                const auto flat = grains([](CloudParams &c) { c.spread = 180.0f; c.flat = true; });
                const auto inner = grains([](CloudParams &c) { c.shape = 1.0f; });
                const auto outer = grains([](CloudParams &c) { c.shape = -1.0f; });
                double azB, rB, azI, rI, azO, rO;
                direction(base, from, azB, rB);
                direction(inner, from, azI, rI);
                direction(outer, from, azO, rO);
                const double br = bright(up) / bright(base);
                const double lvlUp = 10.0 * std::log10(energy(up, 0, false) / energy(base, 0, false)),
                             lvlRect = 10.0 * std::log10(energy(rect, 0, false) / energy(base, 0, false)),
                             lvlSh = 10.0 * std::log10(energy(shimmer, 0, false) / energy(base, 0, false));
                bool fin = true;
                for (auto *b : {&up, &shimmer, &rect, &flat, &inner, &outer})
                    for (int c = 0; c < 16; ++c)
                        for (int i = 0; i < b->getNumSamples(); ++i)
                            fin = fin && std::isfinite(b->getSample(c, i));
                std::cout << "cloud per grain: +12 st brightness x" << br << ", level " << lvlUp
                          << " dB; random pitch/rate/size level " << lvlSh << " dB; hard window level " << lvlRect
                          << " dB; height share sphere " << zShare(sphere) << ", 2D " << zShare(flat)
                          << "; rE towards the pipe " << rI << ", even " << rB << ", towards the edge " << rO << std::endl;
                check(fin && br > 2.5 && std::abs(lvlUp) < 4.0 && std::abs(lvlSh) < 4.0 && std::abs(lvlRect) < 3.0,
                      "cloud per grain: pitched an octave up it sounds an octave higher, at about the same level");
                check(zShare(flat) < 0.25 * zShare(sphere), "cloud per grain: 2D keeps the grains at the pipe's height");
                check(rI > rB + 0.05 && rB > rO + 0.05, "cloud per grain: the spread's shape gathers the grains at the pipe or its edge");
            }
            { // Doppelbelichtung / Belichtung with fewer channels than the order needs (a track narrower
              // than the chosen AmbiX order): they stay inside the buffer (they used to write past it)
                OrganEngine e;
                place(e, -50.0f, 0.0f);
                (void)run([](EngineParams &p) { p.outputMode = 3; }, 0.2, -1, "", 2, &e);
                EngineParams p;
                p.outputMode = 3;
                p.dex.mix = 0.5f;
                p.expo.mix = 1.0f;
                p.expo.time = 12.0f;
                juce::AudioBuffer<float> b(2, 512);
                bool fin = true;
                double en = 0.0;
                for (int k = 0; k < 200; ++k)
                {
                    juce::MidiBuffer mb;
                    if (k == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                    if (k == 60)
                        mb.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
                    e.process(b, mb, p);
                    e.applyPhotoFx(b.getArrayOfWritePointers(), p.outputMode, b.getNumSamples(), p);
                    for (int c = 0; c < 2; ++c)
                        for (int i = 0; i < 512; ++i)
                            fin = fin && std::isfinite(b.getSample(c, i));
                    if (k > 100)
                        en += b.getRMSLevel(0, 0, 512);
                }
                check(fin && en > 0.0, "photo effects with fewer channels than the order: no crash, the trail rings on");
            }
            { // the cloud in the room: the reverb gets the grains, not the whole pipe (room on minus
              // room off = what the room adds; the grains are drawn the same in both)
                auto wetOf = [&](bool cloud, int harm, double cents = 0.0)
                {
                    auto one = [&](bool room)
                    {
                        OrganEngine e;
                        place(e, -50.0f, 0.0f);
                        return run(
                            [&](EngineParams &p)
                            {
                                p.room.on = room;
                                p.roomHarmonics = harm;
                                p.pitchCents = cents;
                                if (cloud)
                                {
                                    auto &c = p.cloud[0];
                                    c.mix = 1.0f;
                                    c.spread = 180.0f;
                                    c.density = 60.0f;
                                    c.sizeMs = 80.0f;
                                }
                            },
                            2.5, 1.0, "", 16, &e);
                    };
                    auto w = one(true);
                    const auto d = one(false);
                    for (int c = 0; c < w.getNumChannels(); ++c)
                        w.addFrom(c, 0, d, c, 0, w.getNumSamples(), -1.0f);
                    return w;
                };
                const auto wDry = wetOf(false, 1), wCloud = wetOf(true, 1);
                const int f0 = (int)(0.3 * fsr);
                double xy = 0, xx = 0, yy = 0;
                for (int i = f0; i < wDry.getNumSamples(); ++i)
                {
                    const double x = wDry.getSample(0, i), y = wCloud.getSample(0, i);
                    xy += x * y;
                    xx += x * x;
                    yy += y * y;
                }
                const double corr = xy / std::sqrt(juce::jmax(1e-30, xx * yy)), lvl = 10.0 * std::log10((yy + 1e-30) / (xx + 1e-30));
                auto bandLvl = [&](double t0, double t1)
                {
                    double ex = 0, ey = 0;
                    for (int i = (int)(t0 * fsr); i < (int)(t1 * fsr); ++i)
                    {
                        ex += (double)wDry.getSample(0, i) * wDry.getSample(0, i);
                        ey += (double)wCloud.getSample(0, i) * wCloud.getSample(0, i);
                    }
                    return 10.0 * std::log10((ey + 1e-30) / (ex + 1e-30));
                };
                // (the A4 pipe is nearly one sine: the room's answer to one frequency swings by many dB
                // between its peaks and dips, the grains' spread spectrum averages them - so the levels
                // are compared over a few pitches)
                double eD = 0, eC = 0;
                for (double cents : {0.0, 17.0, 34.0, 51.0, 68.0})
                {
                    const auto a = wetOf(false, 1, cents), b = wetOf(true, 1, cents);
                    double ea = 0, eb = 0;
                    for (int i = f0; i < (int)(1.0 * fsr); ++i)
                    {
                        ea += (double)a.getSample(0, i) * a.getSample(0, i);
                        eb += (double)b.getSample(0, i) * b.getSample(0, i);
                    }
                    std::cout << "cloud in the room: at +" << cents << " ct the plain pipe's room part "
                              << 10.0 * std::log10(ea + 1e-30) << " dB, the cloud's " << 10.0 * std::log10(eb + 1e-30)
                              << " dB" << std::endl;
                    eD += ea;
                    eC += eb;
                }
                const double lvlAvg = 10.0 * std::log10((eC + 1e-30) / (eD + 1e-30));
                std::cout << "cloud in the room: level held " << bandLvl(0.3, 1.0) << " dB, after the release "
                          << bandLvl(1.1, 2.5) << " dB; held, over five pitches " << lvlAvg << " dB" << std::endl;
                double azWd, rWd, azWc, rWc;
                direction(wDry, f0, azWd, rWd);
                direction(wCloud, f0, azWc, rWc);
                std::cout << "cloud in the room: the room's part with the cloud against the plain pipe: correlation "
                          << corr << ", level " << lvl << " dB; direction rE " << rWc << " (plain " << rWd << ")"
                          << std::endl;
                check(corr < 0.6 && std::abs(lvlAvg) < 3.0,
                      "cloud in the room: the reverb rings with the grains, not with the whole pipe");
            }
            { // stereo, and many pipes: finite, cheap enough
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = p.stopOn[1] = true;
                p.outputMode = 3;
                for (auto &c : p.cloud)
                {
                    c.mix = 0.7f;
                    c.density = 80.0f;
                    c.sizeMs = 120.0f;
                    c.spread = 120.0f;
                }
                p.space.erode = 0.3f;
                p.space.bits = 8.0f;
                p.space.drops = 0.3f;
                p.space.alias = 0.4f;
                p.space.grid = 0.3f;
                juce::AudioBuffer<float> b(16, B);
                const int blocks = (int)(6.0 * fsr / B);
                bool fin = true;
                auto t0 = std::chrono::high_resolution_clock::now();
                for (int i = 0; i < blocks; ++i)
                {
                    juce::MidiBuffer mb;
                    if (i == 0)
                        for (int m = 48; m < 72; ++m)
                            mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)90), 0);
                    if (i == blocks / 2)
                        for (int m = 48; m < 72; ++m)
                            mb.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                    e.process(b, mb, p);
                    for (int c = 0; c < 16; ++c)
                        fin = fin && std::isfinite(b.getMagnitude(c, 0, B));
                }
                const double rt = 6.0 / std::chrono::duration<double>(
                                            std::chrono::high_resolution_clock::now() - t0)
                                            .count();
                std::cout << "cloud + Raumverfall, 48 pipes, 3rd order: " << rt
                          << " x real time, grains at the end " << e.cloudGrainsNow.load()
                          << std::endl;
                check(fin && rt > 3.0,
                      "cloud + Raumverfall: finite and cheap enough with 48 pipes");
                OrganEngine st;
                st.prepare(fsr, B);
                st.setLibrary(lib);
                EngineParams q = p;
                q.outputMode = 0;
                juce::AudioBuffer<float> b2(2, B);
                bool fin2 = true;
                double en = 0;
                for (int i = 0; i < 200; ++i)
                {
                    juce::MidiBuffer mb;
                    if (i == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)90), 0);
                    st.process(b2, mb, q);
                    fin2 = fin2 && std::isfinite(b2.getMagnitude(0, 0, B));
                    en += b2.getRMSLevel(0, 0, B);
                }
                check(fin2 && en > 0.0, "cloud in stereo works");
            }
        }

        { // long sessions: the reflections must sound the same after the plugin has run for a long
          // time
            // (the read position of the delay lines once lost its fraction after ~6 minutes ->
            // aliasing, high ringing)
            auto setup = [](EngineParams &p)
            {
                p.room.on = true;
                p.room.tailGain = 0.0f;
                p.room.order = 2;
            };
            OrganEngine fresh, aged;
            {
                aged.prepare(fsr, 4096);
                aged.setLibrary(lib);
                EngineParams q;
                q.stopOn = {};
                q.clickLevel = 0;
                q.releaseClick = 0;
                q.wind = 0;
                q.stopPull = 0;
                q.outputMode = 1;
                juce::AudioBuffer<float> b(4, 4096);
                juce::MidiBuffer none;
                const int blocks = (int)(40.0 * 60.0 * fsr / 4096.0); // 40 minutes of silence
                for (int i = 0; i < blocks; ++i)
                    aged.process(b, none, q);
            }
            auto a = run(setup, 2.0, -1, "", 4, &fresh);
            auto b = run(setup, 2.0, -1, "41b_room_after_40_minutes", 4, &aged);
            double e = 0, d = 0;
            for (int i = (int)(0.5 * fsr); i < a.getNumSamples(); ++i)
            {
                const double x = a.getSample(0, i), y = b.getSample(0, i);
                e += x * x;
                d += (x - y) * (x - y);
            }
            const double db = 10.0 * std::log10(d / juce::jmax(1e-30, e) + 1e-30);
            std::cout
                << "room: reflections after 40 minutes of running differ from a fresh start by "
                << db << " dB" << std::endl;
            check(db < -80.0, "room: early reflections unchanged after a long session");
        }

        { // one strong reflection from the left wall: delay and direction
            auto setup = [&](bool on)
            {
                return [on](EngineParams &p)
                {
                    p.stopGain[0] = 0.0f; // the pipe silent: only its key click at the pipe
                    p.fx.custLevel = 1.0f;
                    p.fx.custPlace = 0;
                    p.room.on = on;
                    p.room.width = 20;
                    p.room.length = 20;
                    p.room.height = 20;
                    p.room.listenerX = 0.1f;
                    p.room.listenerY = 0.5f;
                    p.room.absWalls = 0.0f;
                    p.room.absFloor = 0.99f;
                    p.room.scatter = 0.0f;
                    p.room.order = 1;
                    p.room.tailGain = 0.0f;
                };
            };
            OrganEngine probe;
            probe.prepare(fsr, B);
            // put the pipe straight ahead, 5 m
            OrganEngine eOn, eOff;
            for (auto *e : {&eOn, &eOff})
            {
                e->baseAz[0][(size_t)keyA] = 0.0f;
                e->baseEl[0][(size_t)keyA] = 0.0f;
                e->baseDist[0][(size_t)keyA] = 5.0f;
            }
            auto on = run(setup(true), 0.5, -1, "40_room_left_wall", 4, &eOn);
            auto off = run(setup(false), 0.5, -1, "", 4, &eOff);
            juce::AudioBuffer<float> diff(on);
            for (int c = 0; c < 4; ++c)
                diff.addFrom(c, 0, off, c, 0, off.getNumSamples(), -1.0f);
            // lag of the reflection: cross-correlation of the reflections with the dry sound (W)
            const float *a = off.getReadPointer(0);
            const float *d = diff.getReadPointer(0);
            int best = 0;
            double bv = -1e30;
            for (int lag = 0; lag < 960; ++lag)
            {
                double sum = 0;
                for (int i = 0; i < 20000; ++i)
                    sum += (double)a[i] * d[i + lag];
                if (sum > bv)
                {
                    bv = sum;
                    best = lag;
                }
            }
            const double expectMs = (std::sqrt(4.0 * 4.0 + 5.0 * 5.0) - 5.0) / 343.0 * 1000.0;
            // direction: only the first 20 ms after the reflection arrives (the front wall comes
            // after 29 ms)
            int onset = 0;
            {
                float pk = off.getMagnitude(0, 0, off.getNumSamples());
                while (onset < off.getNumSamples() && std::abs(a[onset]) < 0.05f * pk)
                    ++onset;
            }
            double wy = 0, wx = 0;
            for (int i = onset + best - 24; i < onset + best + 960; ++i)
            {
                wy += (double)diff.getSample(0, i) * diff.getSample(1, i);
                wx += (double)diff.getSample(0, i) * diff.getSample(3, i);
            }
            const double az = juce::radiansToDegrees(std::atan2(wy, wx));
            const double expectAz = juce::radiansToDegrees(std::atan2(4.0, 5.0));
            std::cout << "room: left-wall reflection after " << best / 48.0 << " ms (expect "
                      << expectMs << "), from az " << az << " (expect " << expectAz << "), level "
                      << juce::Decibels::gainToDecibels(
                             (float)std::sqrt(diff.getRMSLevel(0, 0, diff.getNumSamples())))
                      << std::endl;
            check(std::abs(best / 48.0 - expectMs) < 0.15 && std::abs(az - expectAz) < 8.0,
                  "early reflection: right delay and direction");
        }
        { // late reverb decays with the computed decay time - both models (convolution, FDN), at
          // the same level
            double energy[2]{};
            for (int model = 0; model < 2; ++model)
            {
                OrganEngine e;
                auto b = run(
                    [model](EngineParams &p)
                    {
                        p.room.on = true;
                        p.room.width = 12;
                        p.room.length = 24;
                        p.room.height = 10;
                        p.room.absWalls = 0.08f;
                        p.room.absFloor = 0.15f;
                        p.room.highDamp = 0.3f;
                        p.room.erGain = 0.0f;
                        p.room.tailModel = model;
                    },
                    5.0, 0.6, model == 0 ? "41_room_tail" : "41_room_tail_fdn", 4, &e);
                const float rt = e.roomRtLow.load();
                // decay of the W energy after the note (10 ms frames), fit -5 .. -25 dB
                const int start = (int)(0.75 * fsr), fr = 480;
                std::vector<double> en;
                for (int pos = start; pos + fr < b.getNumSamples(); pos += fr)
                {
                    double s2 = 0;
                    for (int i = 0; i < fr; ++i)
                        s2 += (double)b.getSample(0, pos + i) * b.getSample(0, pos + i);
                    en.push_back(s2);
                }
                std::vector<double> sch(en.size());
                double acc = 0;
                for (int i = (int)en.size() - 1; i >= 0; --i)
                {
                    acc += en[(size_t)i];
                    sch[(size_t)i] = acc;
                }
                energy[model] = acc;
                double sx = 0, sy = 0, sxx = 0, sxy = 0;
                int nn = 0;
                for (size_t i = 0; i < sch.size(); ++i)
                {
                    const double db = 10 * std::log10(sch[i] / acc);
                    if (db > -5)
                        continue;
                    if (db < -25)
                        break;
                    const double x = static_cast<double>(i) * 0.01;
                    sx += x;
                    sy += db;
                    sxx += x * x;
                    sxy += x * db;
                    ++nn;
                }
                const double slope = (nn * sxy - sx * sy) / (nn * sxx - sx * sx);
                const double measured = -60.0 / slope;
                std::cout << "room: tail (" << (model == 0 ? "convolution" : "FDN")
                          << ") decay measured " << measured << " s, ray-traced " << rt
                          << " s, critical distance " << e.roomCritDist.load() << " m" << std::endl;
                check(nn > 3 && std::abs(measured / rt - 1.0) < 0.25,
                      juce::String("late reverb decays with the room's decay time (") +
                          (model == 0 ? "convolution)" : "FDN)"));
            }
            const double diffDb = 10.0 * std::log10(energy[1] / energy[0]);
            std::cout << "room: FDN tail level against the convolution tail: " << diffDb << " dB"
                      << std::endl;
            check(std::abs(diffDb) < 2.0, "room: both late reverb models equally loud");
        }
        { // FDN: unchanged after a long session as well; switching models while playing rings out
          // without a gap
            auto setup = [](EngineParams &p)
            {
                p.room.on = true;
                p.room.erGain = 0.0f;
                p.room.tailModel = 1;
            };
            OrganEngine fresh, aged;
            {
                aged.prepare(fsr, 4096);
                aged.setLibrary(lib);
                EngineParams q;
                q.stopOn = {};
                q.clickLevel = 0;
                q.releaseClick = 0;
                q.wind = 0;
                q.stopPull = 0;
                q.outputMode = 1;
                q.room.on = true;
                q.room.tailModel = 1; // the FDN runs (silently) all the time
                juce::AudioBuffer<float> b(4, 4096);
                juce::MidiBuffer none;
                const int blocks = (int)(12.0 * 60.0 * fsr / 4096.0);
                for (int i = 0; i < blocks; ++i)
                    aged.process(b, none, q);
            }
            auto a = run(setup, 2.0, -1, "", 4, &fresh);
            auto b = run(setup, 2.0, -1, "", 4, &aged);
            double e2 = 0, d2 = 0;
            for (int i = (int)(0.5 * fsr); i < a.getNumSamples(); ++i)
            {
                const double x = a.getSample(0, i), y = b.getSample(0, i);
                e2 += x * x;
                d2 += (x - y) * (x - y);
            }
            const double db = 10.0 * std::log10(d2 / juce::jmax(1e-30, e2) + 1e-30);
            std::cout << "room: FDN after 12 minutes of running differs from a fresh start by "
                      << db << " dB" << std::endl;
            check(db < -60.0, "room: FDN unchanged after a long session");

            auto sw = run(
                [](EngineParams &p)
                {
                    p.room.on = true;
                    p.room.erGain = 0.0f;
                },
                4.0, 0.5, "41_room_tail_switch", 4);
            (void)sw;
            // switch while the tail rings (note off at 0.5 s, switch at 1.0 s), both ways: no gap,
            // and it keeps decaying (the old one rings out underneath with a silent input - it must
            // not build up)
            for (int from = 0; from < 2; ++from)
            {
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.outputMode = 1;
                p.room.on = true;
                p.room.erGain = 0.0f;
                e.setTailIR(TailIR::build(p.room, p.air, p.outputMode, fsr, 1));
                juce::AudioBuffer<float> blk(4, B), all(4, (int)(fsr * 6.0));
                for (int pos = 0; pos < all.getNumSamples(); pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)110), 0);
                    if (pos == ((int)(0.5 * fsr) / B) * B)
                        mb.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
                    p.room.tailModel = pos >= (int)(1.0 * fsr) ? 1 - from : from;
                    e.process(blk, mb, p);
                    for (int c = 0; c < 4; ++c)
                        all.copyFrom(c, pos, blk, c, 0, juce::jmin(B, all.getNumSamples() - pos));
                }
                writeWav(outDir.getChildFile(from == 0 ? "41_room_tail_switch_to_fdn.wav"
                                                       : "41_room_tail_switch_to_conv.wav"),
                         all, fsr);
                auto rmsAt = [&](double t)
                { return all.getRMSLevel(0, (int)(t * fsr), (int)(0.1 * fsr)); };
                const double jump =
                    juce::Decibels::gainToDecibels(rmsAt(1.0) / juce::jmax(1e-9f, rmsAt(0.9)));
                const double later =
                    juce::Decibels::gainToDecibels(rmsAt(3.0) / juce::jmax(1e-9f, rmsAt(1.0)));
                const double end =
                    juce::Decibels::gainToDecibels(rmsAt(5.8) / juce::jmax(1e-9f, rmsAt(1.0)));
                std::cout << "room: switching "
                          << (from == 0 ? "convolution -> FDN" : "FDN -> convolution")
                          << " while the tail rings: level change " << jump << " dB, 2 s later "
                          << later << " dB, at 5.8 s " << end << " dB" << std::endl;
                check(std::isfinite(jump) && jump > -3.0 && jump < 6.0,
                      "room: switching the late reverb model while playing has no gap");
                check(later < -10.0 && end < later,
                      "room: after switching the late reverb keeps decaying (no build-up)");
            }
        }
        { // listening scenes: default room, note on / off, early reflections only / tail only /
          // both (stereo)
            for (int mode = 0; mode < 4; ++mode)
                run(
                    [mode](EngineParams &p)
                    {
                        p.outputMode = 0;
                        p.clickLevel = 0.2f;
                        p.releaseClick = 0.2f;
                        p.room.on = mode < 3;
                        p.room.width = 14;
                        p.room.length = 28;
                        p.room.height = 11;
                        p.room.absWalls = 0.06f;
                        p.room.absFloor = 0.2f;
                        p.room.highDamp = 0.15f;
                        p.room.scatter = 0.3f;
                        p.room.order = 2;
                        if (mode == 0)
                            p.room.tailGain = 0.0f;
                        if (mode == 1)
                            p.room.erGain = 0.0f;
                    },
                    4.0, 1.0,
                    mode == 0 ? "42_room_er_only"
                              : (mode == 1 ? "42_room_tail_only"
                                           : (mode == 2 ? "42_room_both" : "42_room_dry")),
                    2);
        }
        { // impulse responses of the default room (a key click at the pipe), tail only /
          // reflections only
            for (int mode = 0; mode < 3; ++mode)
                run(
                    [mode](EngineParams &p)
                    {
                        p.outputMode = 0;
                        p.stopGain[0] = 0.0f;
                        p.fx.custLevel = 1.0f;
                        p.fx.custPlace = 0;
                        p.room.on = mode < 2;
                        p.room.width = 14;
                        p.room.length = 28;
                        p.room.height = 11;
                        p.room.absWalls = 0.06f;
                        p.room.absFloor = 0.2f;
                        p.room.highDamp = 0.15f;
                        p.room.scatter = 0.3f;
                        p.room.order = 2;
                        if (mode == 0)
                            p.room.erGain = 0.0f;
                        else
                            p.room.tailGain = 0.0f;
                    },
                    4.0, -1,
                    mode == 0 ? "43_room_click_tail"
                              : (mode == 1 ? "43_room_click_er" : "43_room_click_dry"),
                    2);
        }
        { // the tail's response to a pure impulse (an "own sound" that is one sample): dense, no
          // ringing modes
            auto lib2 = std::make_shared<SampleLibrary>(*lib);
            auto imp = std::make_shared<Sample>();
            imp->sampleRate = 48000.0;
            imp->data.assign(64, 0.0f);
            imp->data[2] = 1.0f;
            NoiseSample ns;
            ns.sample = imp;
            ns.norm = 1.0f;
            lib2->custom = {ns};
            std::shared_ptr<const SampleLibrary> lib2c(lib2);
            OrganEngine e;
            e.prepare(fsr, B);
            e.setLibrary(lib2c);
            EngineParams p;
            p.stopOn = {};
            p.stopOn[0] = true;
            p.stopGain[0] = 0.0f;
            p.clickLevel = 0;
            p.releaseClick = 0;
            p.wind = 0;
            p.stopPull = 0;
            p.outputMode = 0;
            p.fx.custLevel = 1.0f;
            p.fx.custPlace = 0;
            p.room.on = true;
            p.room.width = 14;
            p.room.length = 28;
            p.room.height = 11;
            p.room.absWalls = 0.06f;
            p.room.absFloor = 0.2f;
            p.room.highDamp = 0.15f;
            p.room.scatter = 0.3f;
            p.room.order = 2;
            p.room.erGain = 0.0f;
            e.setTailIR(TailIR::build(p.room, p.air, 0, fsr, 1));
            juce::AudioBuffer<float> b(2, B), all(2, (int)(fsr * 2.0));
            for (int pos = 0; pos < all.getNumSamples(); pos += B)
            {
                juce::MidiBuffer mb;
                if (pos == 0)
                    mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)127), 0);
                e.process(b, mb, p);
                for (int c = 0; c < 2; ++c)
                    all.copyFrom(c, pos, b, c, 0, juce::jmin(B, all.getNumSamples() - pos));
            }
            writeWav(outDir.getChildFile("44_room_impulse_tail.wav"), all, fsr);
            // ringing = narrow spectral peaks far above their neighbourhood. Dense decaying noise:
            // the top 0.1 % of the bins lie ~10-12 dB above the local median; the earlier Hadamard
            // network without modulation: ~22 dB
            const int a0 = (int)(0.3 * fsr), len = 65536;
            juce::dsp::FFT fft(16);
            std::vector<float> w((size_t)(2 * len), 0.0f);
            for (int i = 0; i < len && a0 + i < all.getNumSamples(); ++i)
                w[(size_t)i] = 0.5f * (all.getSample(0, a0 + i) + all.getSample(1, a0 + i)) *
                               (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi *
                                                       (float)i / (float)len));
            fft.performFrequencyOnlyForwardTransform(w.data(), true);
            std::vector<double> db((size_t)(len / 2));
            for (int k = 0; k < len / 2; ++k)
                db[(size_t)k] = 20.0 * std::log10(w[(size_t)k] + 1e-12);
            std::vector<double> ex;
            const int k0 = (int)(500.0 * len / fsr), k1 = (int)(8000.0 * len / fsr);
            for (int k = k0; k < k1; ++k)
            {
                std::vector<double> nb(db.begin() + (k - 200), db.begin() + (k + 201));
                std::nth_element(nb.begin(), nb.begin() + 200, nb.end());
                ex.push_back(db[(size_t)k] - nb[200]);
            }
            std::sort(ex.begin(), ex.end());
            const double p999 = ex[(size_t)(0.999 * (double)(ex.size() - 1))];
            std::cout << "room: tail impulse response, peaks over local median (99.9 %): " << p999
                      << " dB" << std::endl;
            check(p999 < 14.0, "late reverb is dense (no ringing modes)");
        }
        { // no dispersion in the Saal: a one-sample click through the direct sound and the early
          // reflections - every band arrives at the same time (envelopes of octave bands,
          // cross-correlated). "Eis" (dispersive walls on purpose) shows that the measure sees it.
            auto lib2 = std::make_shared<SampleLibrary>(*lib);
            auto imp = std::make_shared<Sample>();
            imp->sampleRate = fsr;
            imp->data.assign(64, 0.0f);
            imp->data[2] = 1.0f;
            NoiseSample ns;
            ns.sample = imp;
            ns.norm = 1.0f;
            lib2->custom = {ns};
            std::shared_ptr<const SampleLibrary> lib2c(lib2);
            auto renderClick = [&](bool roomOn, float ice)
            {
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib2c);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.stopGain[0] = 0.0f;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.outputMode = 0;
                p.fx.custLevel = 1.0f;
                p.fx.custPlace = 0;
                p.room.on = roomOn;
                p.room.width = 14;
                p.room.length = 28;
                p.room.height = 11;
                p.room.absWalls = 0.06f;
                p.room.absFloor = 0.2f;
                p.room.highDamp = 0.15f;
                p.room.scatter = 0.3f;
                p.room.order = 2;
                p.room.tailGain = 0.0f;
                p.ice = ice;
                p.iceLen = 0.7f;
                const int total = (int)(fsr * 0.4);
                juce::AudioBuffer<float> b(2, B);
                std::vector<float> mid((size_t)total, 0.0f);
                for (int pos = 0; pos < total; pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 69, (juce::uint8)127), 0);
                    e.process(b, mb, p);
                    for (int i = 0; i < B && pos + i < total; ++i)
                        mid[(size_t)(pos + i)] = 0.5f * (b.getSample(0, i) + b.getSample(1, i));
                }
                return mid;
            };
            // the envelope of one octave band (zero-phase band filter in the spectrum, analytic
            // signal): a band delayed against another shows as a shift of its envelope
            auto bandEnv = [&](const std::vector<float> &x, double f0)
            {
                const int ord = 15, N = 1 << ord;
                juce::dsp::FFT f(ord);
                std::vector<juce::dsp::Complex<float>> a((size_t)N), s((size_t)N);
                for (int i = 0; i < N && i < (int)x.size(); ++i)
                    a[(size_t)i] = x[(size_t)i];
                f.perform(a.data(), s.data(), false);
                for (int k = 0; k < N; ++k)
                {
                    double w = 0.0;
                    if (k > 0 && k < N / 2)
                    {
                        // a raised cosine over the octave f0 .. 2 f0 (on a log axis), and the
                        // negative frequencies left out
                        const double fr = (double)k * fsr / (double)N;
                        const double u = std::log2(fr / f0);
                        if (u > -0.5 && u < 1.5)
                            w = 2.0 * (0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * (u + 0.5)));
                    }
                    s[(size_t)k] *= (float)w;
                }
                f.perform(s.data(), a.data(), true);
                std::vector<float> env(x.size());
                for (size_t i = 0; i < x.size(); ++i)
                    env[i] = std::abs(a[i]);
                return env;
            };
            // how much later band b arrives than band a (ms): the lag of the best match of the
            // two envelopes within +-15 ms
            auto lagMs = [&](const std::vector<float> &ea, const std::vector<float> &eb)
            {
                const int maxLag = (int)(0.015 * fsr), n = (int)ea.size();
                double best = -1.0;
                int bestLag = 0;
                for (int L = -maxLag; L <= maxLag; ++L)
                {
                    double c = 0.0;
                    for (int i = juce::jmax(0, -L); i < n && i + L < n; ++i)
                        c += (double)ea[(size_t)i] * eb[(size_t)(i + L)];
                    if (c > best)
                    {
                        best = c;
                        bestLag = L;
                    }
                }
                return 1000.0 * (double)bestLag / fsr;
            };
            auto lags = [&](const std::vector<float> &x, double &lowMs, double &midMs)
            {
                const auto lo = bandEnv(x, 250.0), md = bandEnv(x, 1000.0), hi = bandEnv(x, 4000.0);
                lowMs = lagMs(hi, lo);
                midMs = lagMs(hi, md);
            };
            double dryLo, dryMd, roomLo, roomMd, iceLo, iceMd;
            lags(renderClick(false, 0.0f), dryLo, dryMd);
            lags(renderClick(true, 0.0f), roomLo, roomMd);
            lags(renderClick(true, 1.0f), iceLo, iceMd);
            std::cout << "saal dispersion: 250 Hz / 1 kHz arrive after 4 kHz by (ms): dry " << dryLo
                      << " / " << dryMd << ", direct + reflections " << roomLo << " / " << roomMd
                      << ", with Eis " << iceLo << " / " << iceMd << std::endl;
            check(std::abs(roomLo) < 0.5 && std::abs(roomMd) < 0.5 && std::abs(dryLo) < 0.5,
                  "saal: no dispersion - low, mid and high bands of a click arrive together");
            // (at 250 Hz the direct sound, which Eis leaves alone, dominates the envelope)
            check(juce::jmax(iceLo, iceMd) > 1.0,
                  "saal: the dispersion measure sees Eis (lower bands held back)");
        }
        { // the room changes while a note sounds: the new response is crossfaded from the same
          // history - no gap
            auto render = [&](bool swap)
            {
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.outputMode = 0;
                p.room.on = true;
                p.room.erGain = 0.0f;
                e.setTailIR(TailIR::build(p.room, p.air, 0, fsr, 1));
                auto changed = p.room;
                changed.absWalls *= 1.02f; // a small change: the level must stay
                auto nextIr = TailIR::build(changed, p.air, 0, fsr, 2);
                juce::AudioBuffer<float> b(2, B), all(2, (int)(fsr * 2.5));
                for (int pos = 0; pos < all.getNumSamples(); pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        mb.addEvent(juce::MidiMessage::noteOn(1, 57, (juce::uint8)100), 0);
                    if (swap && pos == B * 94)
                        e.setTailIR(nextIr); // ~1 s
                    e.process(b, mb, p);
                    for (int c = 0; c < 2; ++c)
                        all.copyFrom(c, pos, b, c, 0, juce::jmin(B, all.getNumSamples() - pos));
                }
                return std::make_pair(all, e.tailSerialInUse.load());
            };
            auto [a1, s1] = render(false);
            auto [a2, s2] = render(true);
            writeWav(outDir.getChildFile("45_room_tail_swap.wav"), a2, fsr);
            double worst = 0;
            for (double t = 0.8; t < 2.3; t += 0.02)
            {
                const double l1 = juce::Decibels::gainToDecibels(
                    a1.getRMSLevel(0, (int)(t * fsr), (int)(0.02 * fsr)));
                const double l2 = juce::Decibels::gainToDecibels(
                    a2.getRMSLevel(0, (int)(t * fsr), (int)(0.02 * fsr)));
                worst = juce::jmax(worst, std::abs(l1 - l2));
            }
            std::cout
                << "room: response swapped while playing: largest level difference to no swap "
                << worst << " dB (in use: " << s2 << ")" << std::endl;
            check(worst < 1.0 && s2 == 2 && s1 == 1,
                  "room change: the reverb turns into the new room without a gap");
        }
        { // CPU, worst case for floor plans: 48 moving pipes with their own reflections, 3rd order,
          // shoebox vs polygons
            double rts[3]{};
            const int shapesB[]{shapeBox, shapeCross, shapeRound};
            for (int si = 0; si < 3; ++si)
            {
                OrganEngine e;
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = p.stopOn[1] = true;
                p.motionMode.fill((int)Motion::Rotation);
                p.motionRate.fill(0.3f);
                p.outputMode = 3;
                p.room.on = true;
                p.room.order = 3;
                p.room.shape = shapesB[si];
                p.room.shapeAmt = 0.5f;
                e.setTailIR(TailIR::build(p.room, p.air, 3, fsr, 1));
                juce::AudioBuffer<float> b(16, B);
                const int blocks = (int)(6.0 * fsr / B);
                auto t0 = std::chrono::high_resolution_clock::now();
                for (int i = 0; i < blocks; ++i)
                {
                    juce::MidiBuffer mb;
                    if (i == 0)
                        for (int m = 48; m < 72; ++m)
                            mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)90), 0);
                    e.process(b, mb, p);
                }
                rts[si] = 6.0 / std::chrono::duration<double>(
                                    std::chrono::high_resolution_clock::now() - t0)
                                    .count();
                std::cout << "plan CPU: "
                          << (si == 0   ? "shoebox"
                              : si == 1 ? "cross"
                                        : "round")
                          << ", 48 rotating pipes (" << e.erActive.load()
                          << " with own reflections), 3rd order: " << rts[si] << " x real time"
                          << std::endl;
            }
            check(rts[1] > 0.6 * rts[0] && rts[2] > 0.6 * rts[0],
                  "plan: polygon rooms cost about as much as the shoebox");
        }
        { // CPU: a chord on 3 stops (18 pipes) and on all 8 stops (48 pipes), reflections up to 2nd
          // / 3rd order, 3rd-order output
            for (int stops : {3, 8})
                for (int ord : {2, 3})
                {
                    OrganEngine e;
                    e.prepare(fsr, B);
                    e.setLibrary(lib);
                    EngineParams p;
                    p.stopOn = {};
                    for (int st = 0; st < stops; ++st)
                        p.stopOn[(size_t)st] = true;
                    p.outputMode = 3;
                    p.room.on = true;
                    p.room.order = ord;
                    e.setTailIR(TailIR::build(p.room, p.air, 3, fsr, 1));
                    juce::AudioBuffer<float> b(16, B);
                    const int blocks = (int)(6.0 * fsr / B);
                    auto t0 = std::chrono::high_resolution_clock::now();
                    for (int i = 0; i < blocks; ++i)
                    {
                        juce::MidiBuffer mb;
                        if (i == 0)
                            for (int m : {48, 55, 60, 64, 67, 72})
                                mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)90), 0);
                        e.process(b, mb, p);
                    }
                    const double rt = 6.0 / std::chrono::duration<double>(
                                                std::chrono::high_resolution_clock::now() - t0)
                                                .count();
                    std::cout << "room on, reflections up to order " << ord << ", " << stops * 6
                              << " pipes (" << e.erActive.load()
                              << " with own reflections), 3rd-order out: " << rt << " x real time"
                              << std::endl;
                    if (stops == 3 && ord == 2)
                        check(rt > 2.0, "room simulation runs in real time (18 pipes)");
                }
        }

        // ---------------- the living organ: bellows, pallets, the walking listener, wear,
        // sympathetic pipes, pure tuning, the Tonnetz walker ----------------
        {
            // notes held on the Praestant (or what 'setup' pulls); 'each' is called after every
            // block
            auto play = [&](OrganEngine &e, std::function<void(EngineParams &)> setup,
                            std::vector<int> midis, double secs, int outMode, int vel = 100,
                            double offAt = -1.0, std::function<void(int)> each = {})
            {
                e.prepare(fsr, B);
                e.setLibrary(lib);
                EngineParams p;
                p.stopOn = {};
                p.stopOn[0] = true;
                p.clickLevel = 0;
                p.releaseClick = 0;
                p.wind = 0;
                p.stopPull = 0;
                p.outputMode = outMode;
                setup(p);
                const int ch = outMode == 0 ? 2 : (outMode + 1) * (outMode + 1);
                const int total = (int)(secs * fsr);
                juce::AudioBuffer<float> keep(ch, total), b(ch, B);
                keep.clear();
                bool off = false;
                for (int pos = 0; pos < total; pos += B)
                {
                    juce::MidiBuffer mb;
                    if (pos == 0)
                        for (int m : midis)
                            mb.addEvent(juce::MidiMessage::noteOn(1, m, (juce::uint8)vel), 0);
                    if (offAt >= 0.0 && !off && pos >= (int)(offAt * fsr))
                    {
                        off = true;
                        for (int m : midis)
                            mb.addEvent(juce::MidiMessage::noteOff(1, m), 0);
                    }
                    b.clear();
                    e.process(b, mb, p);
                    for (int c = 0; c < ch; ++c)
                        keep.copyFrom(c, pos, b, c, 0, juce::jmin(B, total - pos));
                    if (each)
                        each(pos);
                }
                return keep;
            };
            auto rmsDb = [&](const juce::AudioBuffer<float> &b, double t0, double t1)
            {
                double s = 0;
                int n = 0;
                for (int i = (int)(t0 * fsr); i < juce::jmin(b.getNumSamples(), (int)(t1 * fsr));
                     ++i)
                {
                    s += (double)b.getSample(0, i) * b.getSample(0, i);
                    ++n;
                }
                return 10.0 * std::log10(juce::jmax(1.0e-30, s / juce::jmax(1, n)));
            };
            auto finiteB = [](const juce::AudioBuffer<float> &b)
            {
                for (int c = 0; c < b.getNumChannels(); ++c)
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        if (!std::isfinite(b.getSample(c, i)))
                            return false;
                return true;
            };
            auto allStops = [](EngineParams &p)
            {
                for (int s = 0; s < 4; ++s)
                    p.stopOn[(size_t)s] = true;
            };

            // Balg, blower: one pipe hardly moves the pressure, a big chord on four stops pulls it
            // down (quieter, flatter)
            {
                OrganEngine e1, e2, e0;
                auto bel = [&](EngineParams &p)
                {
                    allStops(p);
                    p.live.bellows = 1.0f;
                    p.live.bellowsSize = 2.0f;
                };
                play(
                    e1,
                    [](EngineParams &p)
                    {
                        p.live.bellows = 1.0f;
                        p.live.bellowsSize = 2.0f;
                    },
                    {72}, 2.0, 0);
                const auto starved = play(e2, bel, {41, 48, 55, 60, 64, 67}, 3.0, 0);
                const auto full = play(e0, allStops, {41, 48, 55, 60, 64, 67}, 3.0, 0);
                const double drop = rmsDb(starved, 2.0, 3.0) - rmsDb(full, 2.0, 3.0);
                std::cout << "bellows (blower): pressure with one high pipe "
                          << e1.bellowsNow.load() << ", with 24 pipes " << e2.bellowsNow.load()
                          << ", level " << drop << " dB; without the bellows "
                          << e0.bellowsNow.load() << std::endl;
                check(e1.bellowsNow.load() > 0.85f && e2.bellowsNow.load() < 0.6f &&
                          e0.bellowsNow.load() == 1.0f,
                      "bellows: big chords pull the shared wind down");
                check(drop < -3.0 && finiteB(starved), "bellows: the starved organ is quieter");
                writeWav(outDir.getChildFile("80_balg_geblaese.wav"), starved, fsr);
            }
            // Balg, Kalkant: the bellows sinks while the chord sounds and is lifted again by the
            // tread
            {
                OrganEngine e;
                float lo = 2.0f, hiAfter = 0.0f;
                int firstTread = -1;
                const auto b = play(
                    e,
                    [&](EngineParams &p)
                    {
                        allStops(p);
                        p.live.bellows = 1.0f;
                        p.live.bellowsSize = 1.5f;
                        p.live.blower = 1;
                        p.live.treadRate = 20.0f;
                    },
                    {41, 48, 55, 60, 64, 67}, 7.0, 0, 100, -1.0,
                    [&](int pos)
                    {
                        const float f = e.bellowsFillNow.load();
                        if (e.treadCount.load() == 0)
                            lo = juce::jmin(lo, f);
                        else
                        {
                            if (firstTread < 0)
                                firstTread = pos;
                            hiAfter = juce::jmax(hiAfter, f);
                        }
                    });
                const double tTread = firstTread / fsr;
                const double before = rmsDb(b, tTread - 0.4, tTread - 0.05),
                             after = rmsDb(b, tTread + 0.5, tTread + 0.9);
                std::cout << "bellows (Kalkant): fill down to " << lo
                          << " before the first tread at " << tTread << " s, up to " << hiAfter
                          << " after it; level before " << before << " dB, after " << after << " dB"
                          << std::endl;
                check(lo < 0.15f && hiAfter > 0.9f && firstTread > 0,
                      "Kalkant: the bellows empties and is lifted by the tread");
                check(after > before + 6.0 && finiteB(b),
                      "Kalkant: the organ comes back with the tread");
                writeWav(outDir.getChildFile("81_balg_kalkant.wav"), b, fsr);
            }
            // Ventil: a slowly pressed key lets the wind in hesitantly, a fast one speaks at once;
            // both arrive at the same tone
            {
                OrganEngine es, ef;
                auto pal = [](EngineParams &p) { p.live.pallet = 1.0f; };
                const auto slow = play(es, pal, {60}, 3.5, 0, 8),
                           fast = play(ef, pal, {60}, 3.5, 0, 127);
                const double early = rmsDb(slow, 0.1, 0.4) - rmsDb(fast, 0.1, 0.4),
                             late = rmsDb(slow, 2.8, 3.4) - rmsDb(fast, 2.8, 3.4);
                std::cout << "pallet: slow key against fast key, level at 0.1-0.4 s " << early
                          << " dB, at 2.8-3.4 s " << late << " dB" << std::endl;
                check(early < -6.0 && std::abs(late) < 1.5 && finiteB(slow),
                      "pallet: a slow key speaks hesitantly and arrives at the full tone");
                writeWav(outDir.getChildFile("82_ventil_langsam.wav"), slow, fsr);
            }
            // the listener walks to the right: the pipe is heard further to the left; walking in a
            // circle changes the direction all the time
            {
                auto azOf = [&](const juce::AudioBuffer<float> &b, double t0, double t1)
                {
                    double y = 0, x = 0;
                    for (int i = (int)(t0 * fsr); i < (int)(t1 * fsr); ++i)
                    {
                        y += (double)b.getSample(0, i) * b.getSample(1, i);
                        x += (double)b.getSample(0, i) * b.getSample(3, i);
                    }
                    return juce::radiansToDegrees(std::atan2(y, x));
                };
                OrganEngine e0, e1, e2;
                const auto here = play(e0, [](EngineParams &) {}, {69}, 1.5, 1);
                const auto right =
                    play(e1, [](EngineParams &p) { p.live.listenX = 6.0f; }, {69}, 1.5, 1);
                const auto round = play(
                    e2,
                    [](EngineParams &p)
                    {
                        p.live.walkShape = 1;
                        p.live.walkSize = 5.0f;
                        p.live.walkRate = 0.5f;
                    },
                    {69}, 2.0, 1);
                const double a0 = azOf(here, 0.5, 1.4), a1 = azOf(right, 0.8, 1.4),
                             r0 = azOf(round, 0.4, 0.6), r1 = azOf(round, 1.4, 1.6);
                std::cout << "listener: the pipe from " << a0
                          << " deg, after 6 m to the right from " << a1
                          << " deg; walking a circle: " << r0 << " -> " << r1 << " deg"
                          << std::endl;
                check(std::remainder(a1 - a0, 360.0) > 15.0 &&
                          std::abs(std::remainder(r1 - r0, 360.0)) > 20.0 && finiteB(round),
                      "listener: walking changes where the pipes are heard");
                check(std::abs(e1.listenerXNow.load() - 6.0f) < 0.05f,
                      "listener: arrives where the slider says");
            }
            // out of sight: in an L-shaped room the listener walks round the corner; the pipe is
            // heard around it
            {
                auto roomL = [](EngineParams &p, int shape)
                {
                    p.room.on = true;
                    p.room.width = 16;
                    p.room.length = 22;
                    p.room.height = 8;
                    p.room.order = 1;
                    p.room.shape = shape;
                    p.room.shapeAmt = 1.0f;
                    p.room.erGain = 0.0f;
                    p.room.tailGain = 0.0f; // the direct sound alone
                };
                // the geometry first: find a place in the plan from where the pipe (straight ahead,
                // 7 m) is hidden
                RoomParams r;
                r.width = 16;
                r.length = 22;
                r.height = 8;
                r.shape = shapeL;
                r.shapeAmt = 1.0f;
                finishPlan(r, defaultDrawnPlan());
                const auto g = planGeo(r);
                const auto corners = planCorners(g);
                Pos pipe;
                pipe.az = 0.0f;
                pipe.el = 0.0f;
                pipe.dist = 7.0f;
                const Vec3f S = roomPoint(r, pipe), home = listenerPos(r);
                float wx = 0.0f, wy = 0.0f;
                bool found = false;
                Pos heard;
                float lossDb = 0.0f, fc = 20000.0f;
                for (int iy = 0; iy < 44 && !found; ++iy)
                    for (int ix = 0; ix < 32 && !found; ++ix)
                    {
                        Vec3f L{0.25f + 0.5f * (float)ix, 0.25f + 0.5f * (float)iy, home.z};
                        if (!insidePlan(g, L.x, L.y) || planEdgeDist(g, L.x, L.y) < 1.0f)
                            continue;
                        float ld, lf;
                        Pos h;
                        if (diffractedPath(g, corners, L, S, h, ld, lf) && ld > 4.0f)
                        {
                            found = true;
                            wx = L.x - home.x;
                            wy = L.y - home.y;
                            heard = h;
                            lossDb = ld;
                            fc = lf;
                        }
                    }
                std::cout << "out of sight: " << corners.n << " corners to bend around; from " << wx
                          << " / " << wy << " m off the usual place the pipe is hidden, heard from "
                          << heard.az << " deg over " << heard.dist << " m, " << lossDb
                          << " dB quieter, cut above " << fc << " Hz" << std::endl;
                check(found && corners.n > 0 &&
                          heard.dist > std::sqrt((S.x - home.x - wx) * (S.x - home.x - wx) +
                                                 (S.y - home.y - wy) * (S.y - home.y - wy)) -
                                           0.01f,
                      "out of sight: an L-shaped plan hides the pipe from somewhere, and the way "
                      "around is longer");
                // the engine: the same walk, in the L and in a plain rectangle of the same size
                OrganEngine eh, eb;
                for (auto *en : {&eh, &eb})
                    for (int k = 0; k < kNumKeys; ++k)
                    {
                        en->baseAz[0][(size_t)k] = 0.0f;
                        en->baseEl[0][(size_t)k] = 0.0f;
                        en->baseDist[0][(size_t)k] = 7.0f;
                    }
                const auto hidden = play(
                    eh,
                    [&](EngineParams &p)
                    {
                        roomL(p, shapeL);
                        p.live.listenX = wx;
                        p.live.listenY = wy;
                    },
                    {69}, 2.0, 1);
                const int hidCount = eh.hiddenNow.load();
                const auto open = play(
                    eb,
                    [&](EngineParams &p)
                    {
                        roomL(p, shapeBox);
                        p.live.listenX = wx;
                        p.live.listenY = wy;
                    },
                    {69}, 2.0, 1);
                const double dh = rmsDb(hidden, 1.0, 1.8), db = rmsDb(open, 1.0, 1.8);
                std::cout << "out of sight: " << hidCount
                          << " pipe(s) heard around the corner; level " << dh << " dB against "
                          << db << " dB in plain sight" << std::endl;
                check(hidCount > 0 && dh < db - 4.0 && finiteB(hidden),
                      "out of sight: a pipe behind the corner is heard around it, quieter");
                writeWav(outDir.getChildFile("85_um_die_ecke.wav"), hidden, fsr);
                // walking to and fro across the shadow's edge: no jump in level (against the same
                // walk in plain sight)
                {
                    OrganEngine ew, eo;
                    for (auto *en : {&ew, &eo})
                        for (int k = 0; k < kNumKeys; ++k)
                        {
                            en->baseAz[0][(size_t)k] = 0.0f;
                            en->baseEl[0][(size_t)k] = 0.0f;
                            en->baseDist[0][(size_t)k] = 7.0f;
                        }
                    auto walk = [&](int shape)
                    {
                        return [&, shape](EngineParams &p)
                        {
                            roomL(p, shape);
                            p.live.listenX = wx - 2.5f;
                            p.live.listenY = wy;
                            p.live.walkShape = 2;
                            p.live.walkSize = 3.5f;
                            p.live.walkRate = 0.15f;
                        };
                    }; // (running: up to 3.3 m/s)
                    int changes = 0, last = -1;
                    juce::String when;
                    const auto across = play(ew, walk(shapeL), {69}, 8.0, 1, 100, -1.0,
                                             [&](int pos)
                                             {
                                                 const int now = ew.hiddenNow.load() > 0 ? 1 : 0;
                                                 if (last >= 0 && now != last)
                                                 {
                                                     ++changes;
                                                     when << juce::String(pos / fsr, 2)
                                                          << (now ? " in " : " out ");
                                                 }
                                                 last = now;
                                             });
                    const auto plain = play(eo, walk(shapeBox), {69}, 8.0, 1);
                    auto maxJumpDb = [&](const juce::AudioBuffer<float> &b)
                    {
                        // the largest change of level from one 5 ms window to the next (W channel),
                        // after the attack
                        const int win = (int)(0.02 * fsr);
                        double prev = -1000.0, worst = 0.0;
                        double at = 0.0;
                        for (int i = (int)(0.6 * fsr); i + win < b.getNumSamples(); i += win)
                        {
                            double s = 0;
                            for (int j = 0; j < win; ++j)
                                s += (double)b.getSample(0, i + j) * b.getSample(0, i + j);
                            const double db = 10.0 * std::log10(s / win + 1e-12);
                            if (prev > -900.0 && std::abs(db - prev) > worst)
                            {
                                worst = std::abs(db - prev);
                                at = i / fsr;
                            }
                            prev = db;
                        }
                        std::cout << "  (largest step at " << at << " s)" << std::endl;
                        return worst;
                    };
                    const double jA = maxJumpDb(across), jP = maxJumpDb(plain);
                    std::cout << "out of sight: walking across the shadow's edge (" << changes
                              << " times in or out of sight): largest step " << jA
                              << " dB per 20 ms, the same walk in plain sight " << jP
                              << " dB; shadow: " << when << std::endl;
                    check(changes >= 2 && jA < jP + 1.5 && finiteB(across),
                          "out of sight: stepping in and out of the shadow does not jump");
                    // ... and does not click: the sharpest sample-to-sample bend (2nd difference,
                    // all four channels) against the same walk in plain sight
                    auto sharpest = [&](const juce::AudioBuffer<float> &b, double &at)
                    {
                        double worst = 0.0;
                        for (int c = 0; c < juce::jmin(4, b.getNumChannels()); ++c)
                            for (int i = (int)(0.6 * fsr); i < b.getNumSamples(); ++i)
                            {
                                const double d2 =
                                    std::abs((double)b.getSample(c, i) -
                                             2.0 * b.getSample(c, i - 1) + b.getSample(c, i - 2));
                                if (d2 > worst)
                                {
                                    worst = d2;
                                    at = i / fsr;
                                }
                            }
                        return worst;
                    };
                    double atA = 0, atP = 0;
                    const double sA = sharpest(across, atA), sP = sharpest(plain, atP);
                    std::cout << "out of sight: sharpest 2nd difference " << sA << " at " << atA
                              << " s, in plain sight " << sP << " at " << atP << " s" << std::endl;
                    check(sA < 1.3 * sP,
                          "out of sight: stepping in and out of the shadow does not click");
                    // the hard case: a cross-shaped church with its reflections, all stops, a
                    // chord, walking a circle through the arms (pipes vanish behind one corner,
                    // then two) - against the very same run with no hiding
                    OrganEngine ec, en;
                    en.occlusionEnabled = false;
                    auto cross = [](EngineParams &p)
                    {
                        p.room.on = true;
                        p.room.width = 14;
                        p.room.length = 28;
                        p.room.height = 11;
                        p.room.order = 2;
                        p.room.tailGain = 0.0f;
                        p.room.shape = shapeCross;
                        p.room.shapeAmt = 0.8f;
                        p.room.erGain = 1.0f;
                        for (int s = 0; s < kNumStops; ++s)
                            p.stopOn[(size_t)s] = true;
                        p.live.walkShape = 1;
                        p.live.walkSize = 6.0f;
                        p.live.walkRate = 0.08f;
                    };
                    int crossChanges = 0, lastHid = -1, maxHid = 0;
                    const auto withWalls = play(ec, cross, {48, 55, 60, 64, 67}, 12.0, 1, 100, -1.0,
                                                [&](int)
                                                {
                                                    const int h = ec.hiddenNow.load();
                                                    if (lastHid >= 0 && h != lastHid)
                                                        ++crossChanges;
                                                    lastHid = h;
                                                    maxHid = juce::jmax(maxHid, h);
                                                });
                    const auto noWalls = play(en, cross, {48, 55, 60, 64, 67}, 12.0, 1);
                    double atC = 0, atN = 0;
                    const double sC = sharpest(withWalls, atC), sN = sharpest(noWalls, atN);
                    std::cout << "out of sight: cross, walking a circle: up to " << maxHid
                              << " pipes hidden, " << crossChanges
                              << " changes; sharpest 2nd difference " << sC << " at " << atC
                              << " s, without hiding " << sN << " at " << atN << " s" << std::endl;
                    check(maxHid > 0 && crossChanges > 4 && sC < 1.3 * sN && finiteB(withWalls),
                          "out of sight: walking through a cross-shaped church does not click");
                    writeWav(outDir.getChildFile("87_kreuz_rundgang.wav"), withWalls, fsr);
                    // the same chord standing still in the cross: walking must not be sharper than
                    // that (it clicked before: the listener jumped at the inner corners, the pipe
                    // was placed by a ray from where it walked to)
                    {
                        OrganEngine es;
                        const auto standing = play(
                            es,
                            [&](EngineParams &p)
                            {
                                cross(p);
                                p.live.walkShape = 0;
                            },
                            {48, 55, 60, 64, 67}, 12.0, 1);
                        double atS = 0;
                        const double sS = sharpest(standing, atS);
                        std::cout << "out of sight: cross, sharpest 2nd difference walking " << sC
                                  << ", standing still " << sS << std::endl;
                        check(sC < 1.5 * sS, "out of sight: walking through the cross is as smooth "
                                             "as standing in it");
                    }
                    writeWav(outDir.getChildFile("86_schattenkante.wav"), across, fsr);
                }
            }
            // ---- room motion: pipes as bodies in the Saal (Flug, Fall, Schwarm, Stroemung),
            // knocking on its walls
            {
                auto saal = [](EngineParams &p, int shape)
                {
                    p.room.on = true;
                    p.room.width = 14;
                    p.room.length = 28;
                    p.room.height = 11;
                    p.room.order = 2;
                    p.room.tailGain = 0.0f;
                    p.room.shape = shape;
                    p.room.shapeAmt = 0.8f;
                };
                // every mode keeps every pipe inside the walls, between floor and ceiling, and
                // moves it
                for (int mode : {(int)Motion::Flight, (int)Motion::Fall, (int)Motion::Swarm,
                                 (int)Motion::Flow})
                {
                    OrganEngine e;
                    float minZ = 1e9f, maxZ = -1e9f;
                    bool inside = true;
                    int moved = 0;
                    std::array<float, kNumKeys> x0{};
                    RoomParams rp;
                    rp.width = 14;
                    rp.length = 28;
                    rp.height = 11;
                    rp.shape = shapeCross;
                    rp.shapeAmt = 0.8f;
                    finishPlan(rp, defaultDrawnPlan());
                    const auto geo = planGeo(rp);
                    const auto b = play(
                        e,
                        [&](EngineParams &p)
                        {
                            saal(p, shapeCross);
                            p.motionMode[0] = mode;
                            p.motionRate[0] = 0.4f;
                            p.motionDepth[0] = 90.0f;
                            p.live.impLevel = 1.0f;
                            p.live.impAll = true;
                        },
                        {48, 60, 67}, 6.0, 1, 100, -1.0,
                        [&](int pos)
                        {
                            for (int k = 0; k < kNumKeys; ++k)
                            {
                                Vec3f q;
                                if (!e.bodyAt(0, k, q))
                                    continue;
                                if (pos == 0)
                                    x0[(size_t)k] = q.x;
                                if (pos > (int)fsr && !insidePlan(geo, q.x, q.y))
                                    inside = false;
                                minZ = juce::jmin(minZ, q.z);
                                maxZ = juce::jmax(maxZ, q.z);
                            }
                        });
                    for (int k = 0; k < kNumKeys; ++k)
                    {
                        Vec3f q;
                        if (e.bodyAt(0, k, q) && std::abs(q.x - x0[(size_t)k]) > 0.5f)
                            ++moved;
                    }
                    const char *names[]{"Flug", "Fall", "Schwarm", "Stroemung"};
                    std::cout << "room motion " << names[mode - (int)Motion::Flight]
                              << " (cross plan): " << moved << " of " << kNumKeys
                              << " pipes moved, height " << minZ << " .. " << maxZ << " m, "
                              << e.impactCount.load()
                              << " impacts, inside the walls: " << (inside ? "yes" : "no")
                              << std::endl;
                    check(inside && moved > kNumKeys / 2 && minZ >= 0.1f && maxZ <= 11.0f &&
                              finiteB(b),
                          "room motion: the pipes move freely and stay in the Saal");
                    if (mode == (int)Motion::Flight || mode == (int)Motion::Fall)
                        check(e.impactCount.load() > 5,
                              "room motion: flying pipes hit the walls / the floor");
                    if (mode == (int)Motion::Flight)
                        writeWav(outDir.getChildFile("88_flug_im_saal.wav"), b, fsr);
                    if (mode == (int)Motion::Fall)
                        writeWav(outDir.getChildFile("89_fall_im_saal.wav"), b, fsr);
                }
                // "Schwerkraft": the pipes fall and stay down - never thrown up again (Fall throws them up)
                {
                    auto rise = [&](int mode)
                    {
                        OrganEngine e;
                        std::array<float, kNumKeys> zAt{};
                        float most = 0.0f, highest = 0.0f;
                        const auto b = play(
                            e,
                            [&](EngineParams &p)
                            {
                                saal(p, shapeCross);
                                p.motionMode[0] = mode;
                                p.motionRate[0] = 0.4f;
                                p.motionDepth[0] = 60.0f;
                            },
                            {48}, 9.0, 1, 100, -1.0,
                            [&](int pos)
                            {
                                for (int k = 0; k < kNumKeys; ++k)
                                {
                                    Vec3f q;
                                    if (!e.bodyAt(0, k, q))
                                        continue;
                                    if (pos < (int)(5.0 * fsr))
                                        zAt[(size_t)k] = q.z;
                                    else
                                    {
                                        most = juce::jmax(most, q.z - zAt[(size_t)k]);
                                        highest = juce::jmax(highest, q.z);
                                    }
                                }
                            });
                        juce::ignoreUnused(b);
                        return std::make_pair(most, highest);
                    };
                    const auto g = rise((int)Motion::Gravity), f = rise((int)Motion::Fall);
                    std::cout << "room motion Schwerkraft: after 5 s the pipes rise at most " << g.first
                              << " m (highest " << g.second << " m); Fall at the same speed: " << f.first << " m"
                              << std::endl;
                    check(g.first < 0.05f && g.second < 1.5f && f.first > 0.5f,
                          "room motion Schwerkraft: the pipes fall and stay down (Fall throws them up)");
                    check(isRoomMotion((int)Motion::Gravity) && motionNames().size() == (int)Motion::Gravity + 1,
                          "room motion Schwerkraft: a mode in the Saal, at the end of the list");
                }
                // the pipes' sizes from the pitch they sound (the short octave's keys, meantone)
                {
                    float l0, r0, l1, r1, l2, r2, l8, r8, lg, rg, l16, r16, lt, rt;
                    pipeSizeOf(0, 0, l0, r0);   // C
                    pipeSizeOf(0, 1, l1, r1);   // the key E sounds F
                    pipeSizeOf(0, 2, l2, r2);   // the key F# sounds D
                    pipeSizeOf(0, 8, l8, r8);   // c
                    pipeSizeOf(1, 0, lg, rg);   // Gedackt C
                    pipeSizeOf(kPraestant16, 0, l16, r16);
                    pipeSizeOf(0, kNumKeys - 1, lt, rt); // a''
                    const float fRatio = (float)(meantoneHz(36) / meantoneHz(41));
                    std::cout << "pipe sizes: C " << l0 << " m (r " << r0 << "), F " << l1 << ", D " << l2 << ", c " << l8
                              << " (r " << r8 << "), a'' " << lt << " (r " << rt << "), Gedackt C " << lg << ", 16' C " << l16
                              << std::endl;
                    check(std::abs(l0 - 2.44f) < 0.01f && std::abs(l8 - 1.22f) < 0.01f && std::abs(l1 / l0 - fRatio) < 0.002f &&
                              l1 < l2 && l2 < l0 && std::abs(lg - 0.5f * l0) < 0.01f && std::abs(l16 - 2.0f * l0) < 0.02f &&
                              std::abs(lt - (float)(2.44 * meantoneHz(36) / meantoneHz(81))) < 0.01f,
                          "pipe sizes: from the pitch each key sounds (short octave, meantone), the Gedackt half, 16' double");
                    check(r8 / r0 > 0.5f && r8 / r0 < 0.65f, "pipe sizes: the width halves every 17 semitones (normal scale)");
                }
                // an impact: faster = louder and brighter; a soft wall = quieter and duller
                {
                    auto knock = [&](float speed, float absorb, int stop = 0)
                    {
                        OrganEngine e;
                        bool sent = false;
                        return play(
                            e,
                            [](EngineParams &p)
                            {
                                p.live.impLevel = 1.0f;
                                p.live.impRing = 0.6f;
                            },
                            {}, 1.2, 1, 100, -1.0,
                            [&](int)
                            {
                                if (!sent)
                                {
                                    e.testImpact(7.0f, 15.2f, 1.6f, speed, absorb, stop, 12);
                                    sent = true;
                                } // 4 m in front of the listener
                            });
                    };
                    auto bright = [&](const juce::AudioBuffer<float> &b)
                    {
                        // the share of highs: first difference against the signal itself (W, the
                        // first 50 ms)
                        double s = 0, d = 0;
                        for (int i = 1; i < (int)(0.02 * fsr); ++i)
                        {
                            const double x = b.getSample(0, i), xp = b.getSample(0, i - 1);
                            s += x * x;
                            d += (x - xp) * (x - xp);
                        }
                        return 10.0 * std::log10(juce::jmax(1e-30, d) / juce::jmax(1e-30, s));
                    };
                    auto peakDb = [&](const juce::AudioBuffer<float> &b)
                    {
                        return juce::Decibels::gainToDecibels(
                            b.getMagnitude(0, 0, b.getNumSamples()));
                    };
                    const auto slow = knock(1.0f, 0.05f), fast = knock(6.0f, 0.05f),
                               soft = knock(6.0f, 0.6f);
                    std::cout << "impact: slow (1 m/s) peak " << peakDb(slow) << " dB, highs "
                              << bright(slow) << " dB; fast (6 m/s) " << peakDb(fast)
                              << " dB, highs " << bright(fast) << " dB; fast on a curtain "
                              << peakDb(soft) << " dB, highs " << bright(soft) << " dB"
                              << std::endl;
                    check(peakDb(fast) > peakDb(slow) + 8.0 && bright(fast) > bright(slow) + 3.0,
                          "impact: a faster hit is louder and brighter");
                    check(peakDb(soft) < peakDb(fast) - 4.0 && bright(soft) < bright(fast),
                          "impact: an absorbing wall dulls the knock");
                    check(finiteB(fast) && rmsDb(fast, 0.9, 1.2) < rmsDb(fast, 0.0, 0.2) - 20.0,
                          "impact: the struck pipe rings out");
                    // against a sounding pipe (the same place, 0 dB each): a hard knock should be
                    // clearly there, not overwhelming
                    OrganEngine ep;
                    for (int k = 0; k < kNumKeys; ++k)
                    {
                        ep.baseAz[0][(size_t)k] = 0.0f;
                        ep.baseEl[0][(size_t)k] = 0.0f;
                        ep.baseDist[0][(size_t)k] = 4.0f;
                    }
                    const auto pipe = play(ep, [](EngineParams &) {}, {60}, 1.5, 1);
                    const double pipePeak = juce::Decibels::gainToDecibels(
                        pipe.getMagnitude(0, (int)(0.8 * fsr), (int)(0.5 * fsr)));
                    std::cout
                        << "impact: a 3 m/s knock against a pipe at the same distance: knock peak "
                        << peakDb(knock(3.0f, 0.05f)) << " dB, pipe peak " << pipePeak << " dB"
                        << std::endl;
                    writeWav(outDir.getChildFile("90_aufprall_schnell.wav"), fast, fsr);
                    {
                        // the Gedackt is of wood: its knock duller and over sooner than the tin Praestant's
                        // (duller: less energy in the highs - the first difference of the signal - at the same
                        //  speed; its own woody "tock" lies in the middle)
                        auto highs = [&](const juce::AudioBuffer<float> &b)
                        {
                            double d = 0;
                            for (int i = 1; i < (int)(0.05 * fsr); ++i)
                            {
                                const double x = b.getSample(0, i) - b.getSample(0, i - 1);
                                d += x * x;
                            }
                            return 10.0 * std::log10(juce::jmax(1e-30, d));
                        };
                        const auto tin = knock(4.0f, 0.05f, 0), wood = knock(4.0f, 0.05f, 1);
                        const double tinTail = rmsDb(tin, 0.25, 0.6) - rmsDb(tin, 0.0, 0.05),
                                     woodTail = rmsDb(wood, 0.25, 0.6) - rmsDb(wood, 0.0, 0.05);
                        std::cout << "impact: tin highs " << highs(tin) << " dB, tail " << tinTail
                                  << " dB; wood highs " << highs(wood) << " dB, tail " << woodTail << " dB"
                                  << std::endl;
                        check(finiteB(wood) && highs(wood) < highs(tin) - 3.0 && woodTail < tinTail - 6.0,
                              "impact: a wooden pipe knocks dull and short");
                        writeWav(outDir.getChildFile("90_aufprall_holz.wav"), wood, fsr);
                        writeWav(outDir.getChildFile("90_aufprall_zinn.wav"), tin, fsr);
                    }
                }
                // the same paths at any block size (a fixed inner step)
                {
                    auto runBlocks = [&](int block)
                    {
                        OrganEngine e;
                        e.prepare(fsr, block);
                        e.setLibrary(lib);
                        EngineParams p;
                        p.stopOn = {};
                        p.stopOn[0] = true;
                        p.motionMode[0] = (int)Motion::Flight;
                        p.motionRate[0] = 0.5f;
                        p.motionDepth[0] = 60.0f;
                        p.live.impLevel = 1.0f;
                        p.live.impAll = true;
                        saal(p, shapeBox);
                        juce::AudioBuffer<float> b(16, block);
                        for (int pos = 0; pos < 153600; pos += block)
                        {
                            juce::MidiBuffer mb;
                            b.clear();
                            e.process(b, mb, p);
                        } // (3.2 s: whole blocks of both sizes)
                        Vec3f q;
                        e.bodyAt(0, 20, q);
                        return std::make_pair(q, e.impactCount.load());
                    };
                    const auto a = runBlocks(64), c = runBlocks(512);
                    std::cout << "room motion: block 64: pipe at " << a.first.x << " / "
                              << a.first.y << ", " << a.second
                              << " impacts; block 512: " << c.first.x << " / " << c.first.y << ", "
                              << c.second << std::endl;
                    check(std::abs(a.first.x - c.first.x) < 1e-3f &&
                              std::abs(a.first.y - c.first.y) < 1e-3f && a.second == c.second,
                          "room motion: the same paths at any block size");
                }
                // flying pipes in the cross with reflections (no knocks): no clicks - against them
                // standing still
                {
                    OrganEngine ef, es;
                    auto fly = [&](bool moving)
                    {
                        return [&, moving](EngineParams &p)
                        {
                            saal(p, shapeCross);
                            p.room.erGain = 1.0f;
                            for (int s = 0; s < 4; ++s)
                            {
                                p.stopOn[(size_t)s] = true;
                                p.motionMode[(size_t)s] =
                                    moving ? (int)Motion::Flight : (int)Motion::Static;
                                p.motionRate[(size_t)s] = 0.3f;
                            }
                        };
                    };
                    const auto flying = play(ef, fly(true), {48, 55, 60, 64, 67}, 8.0, 1);
                    const auto still = play(es, fly(false), {48, 55, 60, 64, 67}, 8.0, 1);
                    double s1 = 0, s2 = 0;
                    for (int c = 0; c < 4; ++c)
                        for (int i = (int)(0.6 * fsr); i < flying.getNumSamples(); ++i)
                        {
                            s1 = juce::jmax(s1, (double)std::abs(flying.getSample(c, i) -
                                                                 2.0f * flying.getSample(c, i - 1) +
                                                                 flying.getSample(c, i - 2)));
                            s2 = juce::jmax(s2, (double)std::abs(still.getSample(c, i) -
                                                                 2.0f * still.getSample(c, i - 1) +
                                                                 still.getSample(c, i - 2)));
                        }
                    std::cout << "room motion: flying pipes in the cross, sharpest 2nd difference "
                              << s1 << ", standing pipes " << s2 << ", " << ef.hiddenNow.load()
                              << " out of sight" << std::endl;
                    check(s1 < 1.6 * s2 && finiteB(flying),
                          "room motion: flying pipes (reflections, out of sight) do not click");
                }
                // the key clicks at the pipes: with "Klick ins Anschlagen" at 100 % the click (down and up) is
                // encoded where the pipe sound is - its first-order channels in the same ratio to W - and as
                // loud as the pipe's distance makes it; at 0 % it stays at the console
                {
                    const int key = 64;
                    auto dirOf = [&](const juce::AudioBuffer<float> &b, double t0, double t1)
                    {
                        double w = 0, c[3]{};
                        for (int i = (int)(t0 * fsr); i < juce::jmin(b.getNumSamples(), (int)(t1 * fsr)); ++i)
                        {
                            const double W = b.getSample(0, i);
                            w += W * W;
                            for (int k = 0; k < 3; ++k)
                                c[k] += W * b.getSample(k + 1, i);
                        }
                        return std::array<double, 4>{c[0] / juce::jmax(1e-30, w), c[1] / juce::jmax(1e-30, w),
                                                     c[2] / juce::jmax(1e-30, w), w};
                    };
                    auto setup = [&](float level, float release, float blend, float gain, float dist)
                    {
                        return [=](EngineParams &p)
                        {
                            p.stopOn = {};
                            p.stopOn[2] = true; // the Octave 4'
                            p.stopGain[2] = gain;
                            p.clickLevel = level;
                            p.releaseClick = release;
                            p.clickBlend = blend;
                            p.distAmount = dist;
                            p.consoleAz = 180.0f; // the console behind, the pipes in front
                        };
                    };
                    OrganEngine ep, ed, eu, ec, en;
                    const auto pipe = play(ep, setup(0.0f, 0.0f, 1.0f, 1.0f, 0.7f), {key}, 1.2, 1);
                    const auto down = play(ed, setup(1.0f, 0.0f, 1.0f, 0.0f, 0.7f), {key}, 0.4, 1);
                    const auto up = play(eu, setup(0.0f, 1.0f, 1.0f, 0.0f, 0.7f), {key}, 0.9, 1, 100, 0.4);
                    const auto atConsole = play(ec, setup(1.0f, 0.0f, 0.0f, 0.0f, 0.7f), {key}, 0.4, 1);
                    const auto near = play(en, setup(1.0f, 0.0f, 1.0f, 0.0f, 0.0f), {key}, 0.4, 1);
                    const auto dp = dirOf(pipe, 0.3, 1.2), dd = dirOf(down, 0.0, 0.4), du = dirOf(up, 0.4, 0.9),
                               dc = dirOf(atConsole, 0.0, 0.4), dn = dirOf(near, 0.0, 0.4);
                    auto off = [](const std::array<double, 4> &a, const std::array<double, 4> &b)
                    { return std::sqrt(juce::square(a[0] - b[0]) + juce::square(a[1] - b[1]) + juce::square(a[2] - b[2])); };
                    EngineParams q;
                    setup(0, 0, 1, 1, 0.7f)(q);
                    const float dist = juce::jlimit(kMinDist, kMaxDist, ep.currentPosition(2, key - 36, q).dist);
                    const double wantDb = 20.0 * std::log10(distanceGain(dist, 0.7f)),
                                 gotDb = 10.0 * std::log10(juce::jmax(1e-30, dd[3]) / juce::jmax(1e-30, dn[3]));
                    std::cout << "key clicks at the pipes: pipe (" << dp[0] << ", " << dp[1] << ", " << dp[2] << "), click down ("
                              << dd[0] << ", " << dd[1] << ", " << dd[2] << "), up (" << du[0] << ", " << du[1] << ", " << du[2]
                              << "), at the console (" << dc[0] << ", " << dc[1] << ", " << dc[2] << "); the pipe " << dist
                              << " m away: " << gotDb << " dB (distance gain " << wantDb << " dB)" << std::endl;
                    check(off(dd, dp) < 0.05 && dd[3] > 0.0, "key clicks: the key-down click at 100 % is where the pipe sounds");
                    check(off(du, dp) < 0.05 && du[3] > 0.0, "key clicks: the key-up click at 100 % is where the pipe sounds");
                    check(off(dc, dp) > 0.3, "key clicks: at 0 % the click stays at the console");
                    check(std::abs(gotDb - wantDb) < 1.0, "key clicks: the click at the pipe is as loud as its distance makes it");
                }
                // what it costs: all eight stops flocking, a chord
                {
                    OrganEngine e;
                    const auto t0 = std::chrono::high_resolution_clock::now();
                    play(
                        e,
                        [&](EngineParams &p)
                        {
                            saal(p, shapeCross);
                            for (int s = 0; s < kNumStops; ++s)
                            {
                                p.stopOn[(size_t)s] = true;
                                p.motionMode[(size_t)s] = (int)Motion::Swarm;
                                p.motionRate[(size_t)s] = 0.3f;
                            }
                            p.live.impLevel = 1.0f;
                        },
                        {48, 55, 60, 64, 67}, 4.0, 1);
                    const double rtf = 4.0 / std::chrono::duration<double>(
                                                 std::chrono::high_resolution_clock::now() - t0)
                                                 .count();
                    OrganEngine e2;
                    const auto t1 = std::chrono::high_resolution_clock::now();
                    play(
                        e2,
                        [&](EngineParams &p)
                        {
                            saal(p, shapeCross);
                            for (int s = 0; s < kNumStops; ++s)
                            {
                                p.stopOn[(size_t)s] = true;
                                p.motionMode[(size_t)s] = (int)Motion::Rotation;
                                p.motionRate[(size_t)s] = 0.3f;
                            }
                        },
                        {48, 55, 60, 64, 67}, 4.0, 1);
                    const double rtf2 = 4.0 / std::chrono::duration<double>(
                                                  std::chrono::high_resolution_clock::now() - t1)
                                                  .count();
                    std::cout << "room motion: 8 stops flocking " << rtf
                              << " x real time, rotating (moving too, the old way) " << rtf2 << " x"
                              << std::endl;
                    check(rtf > 0.8 * rtf2,
                          "room motion: flocking costs little more than the old motion");
                }
            }
            // ---- the 3D Saal's illusions: Selbstspiel, Wachsen & Brechen, Fluestern, Unmoeglicher
            // Raum, Zeit als Entfernung
            {
                auto hall = [](EngineParams &p)
                {
                    p.room.on = true;
                    p.room.width = 14;
                    p.room.length = 28;
                    p.room.height = 11;
                    p.room.order = 1;
                    p.room.tailGain = 0.0f;
                    p.motionMode[0] = (int)Motion::Flight;
                    p.motionRate[0] = 0.6f;
                    p.motionDepth[0] = 60.0f;
                };
                {
                    // Selbstspiel: nobody plays, the pipes fly - with it they sound by themselves
                    OrganEngine eOff, eOn;
                    int maxVoices = 0;
                    const auto off = play(eOff, [&](EngineParams &p) { hall(p); }, {}, 6.0, 1);
                    const auto on = play(
                        eOn,
                        [&](EngineParams &p)
                        {
                            hall(p);
                            p.live.selfPlay = 0.7f;
                        },
                        {}, 6.0, 1, 100, -1.0,
                        [&](int) { maxVoices = juce::jmax(maxVoices, eOn.activeVoices.load()); });
                    std::cout << "Selbstspiel: off " << rmsDb(off, 0.5, 6.0) << " dB, on "
                              << rmsDb(on, 0.5, 6.0) << " dB, at most " << maxVoices << " voices"
                              << std::endl;
                    check(rmsDb(off, 0.5, 6.0) < -100.0 && rmsDb(on, 0.5, 6.0) > -60.0 &&
                              maxVoices > 0 && maxVoices <= 48 && finiteB(on),
                          "Selbstspiel: knocks become notes (and stay few)");
                }
                {
                    // Wachsen & Brechen: half the length sounds an octave higher; pipes left alone
                    // grow; a hard knock breaks them; switched off they find back
                    auto crossings = [&](const juce::AudioBuffer<float> &b)
                    {
                        int n = 0;
                        for (int i = (int)(0.6 * fsr); i < (int)(1.6 * fsr); ++i)
                            n += (b.getSample(0, i - 1) < 0.0f) != (b.getSample(0, i) < 0.0f) ? 1 : 0;
                        return n;
                    };
                    OrganEngine eWhole, eHalf;
                    for (int k = 0; k < kNumKeys; ++k)
                        eHalf.pipeLen[0][(size_t)k] = 0.5f;
                    auto still = [](EngineParams &p) { p.live.grow = 0.01f; };
                    const int zw = crossings(play(eWhole, still, {60}, 2.0, 0)),
                              zh = crossings(play(eHalf, still, {60}, 2.0, 0));
                    std::cout << "Wachsen & Brechen: zero crossings whole " << zw << ", half as long "
                              << zh << std::endl;
                    check(zw > 50 && std::abs((double)zh / zw - 2.0) < 0.2,
                          "Wachsen & Brechen: half the length sounds an octave higher");
                    OrganEngine e;
                    play(e, [&](EngineParams &p) { p.live.grow = 1.0f; }, {}, 4.0, 0);
                    const float grown = e.pipeLen[0][20].load();
                    play(
                        e,
                        [&](EngineParams &p)
                        {
                            hall(p);
                            p.motionRate[0] = 1.0f;
                            p.motionDepth[0] = 90.0f;
                            p.live.grow = 1.0f;
                        },
                        {}, 8.0, 1);
                    float shortest = 9.0f;
                    for (int k = 0; k < kNumKeys; ++k)
                        shortest = juce::jmin(shortest, e.pipeLen[0][(size_t)k].load());
                    const auto broken = e.breakCount.load();
                    play(e, [&](EngineParams &) {}, {}, 12.0, 0);
                    float worst = 0.0f;
                    for (int k = 0; k < kNumKeys; ++k)
                        worst = juce::jmax(worst, std::abs(e.pipeLen[0][(size_t)k].load() - 1.0f));
                    std::cout << "Wachsen & Brechen: after 4 s alone " << grown << " times as long; "
                              << broken << " breaks, shortest " << shortest
                              << "; switched off, furthest from 1: " << worst << std::endl;
                    check(grown > 1.05f && grown < 1.2f, "Wachsen & Brechen: pipes left alone grow");
                    check(broken > 0 && shortest >= 0.25f && shortest < 1.0f,
                          "Wachsen & Brechen: a hard knock breaks a pipe");
                    check(worst == 0.0f, "Wachsen & Brechen: switched off, every pipe finds back");
                }
                {
                    // Fluestern: a pipe half a metre to the left is much louder in the left ear,
                    // to the right in the right; looked at, in both alike; off: nothing
                    auto ears = [&](float az, float yaw, float whisper, float walk = 0.0f)
                    {
                        OrganEngine e;
                        for (int k = 0; k < kNumKeys; ++k)
                        {
                            e.baseAz[0][(size_t)k] = az;
                            e.baseEl[0][(size_t)k] = 0.0f;
                            e.baseDist[0][(size_t)k] = 0.5f;
                        }
                        e.headYaw = yaw;
                        double l = 0, r = 0;
                        bool any = false;
                        play(
                            e, [&](EngineParams &p) { p.live.whisper = whisper; p.live.listenX = walk; }, {60}, 1.5, 3,
                            100, -1.0,
                            [&](int)
                            {
                                if (e.nearBus(0) == nullptr)
                                    return;
                                any = true;
                                for (int i = 0; i < B; ++i)
                                {
                                    l += (double)e.nearBus(0)[i] * e.nearBus(0)[i];
                                    r += (double)e.nearBus(1)[i] * e.nearBus(1)[i];
                                }
                            });
                        return std::make_tuple(10.0 * std::log10(juce::jmax(1e-30, l)),
                                               10.0 * std::log10(juce::jmax(1e-30, r)), any);
                    };
                    const auto left = ears(90.0f, 0.0f, 1.0f), right = ears(-90.0f, 0.0f, 1.0f),
                               faced = ears(90.0f, 90.0f, 1.0f), none = ears(90.0f, 0.0f, 0.0f),
                               atEar = ears(90.0f, 0.0f, 1.0f, -0.35f);
                    std::cout << "Fluestern: pipe on the left: left - right "
                              << std::get<0>(left) - std::get<1>(left) << " dB; on the right "
                              << std::get<0>(right) - std::get<1>(right) << " dB; looked at "
                              << std::get<0>(faced) - std::get<1>(faced) << " dB; 15 cm from the left ear "
                              << std::get<0>(atEar) - std::get<1>(atEar) << " dB" << std::endl;

                    check(std::get<0>(left) - std::get<1>(left) > 4.0 &&
                              std::get<1>(right) - std::get<0>(right) > 4.0 &&
                              std::get<0>(atEar) - std::get<1>(atEar) > 12.0,
                          "Fluestern: the near ear is much louder");
                    check(std::abs(std::get<0>(faced) - std::get<1>(faced)) < 1.0,
                          "Fluestern: a pipe looked at is in both ears alike");
                    check(std::get<2>(left) && !std::get<2>(none), "Fluestern: off = nothing added");
                    {
                        // a pipe carried in the Saal, held 20 cm to the left of the head
                        OrganEngine e;
                        RoomParams rp;
                        rp.width = 14;
                        rp.length = 28;
                        rp.height = 11;
                        const Vec3f L = listenerPos(rp);
                        int key = 0;
                        for (int k = 0; k < kNumKeys; ++k)
                            if (kPhysKeys[(size_t)k] == 60)
                                key = k;
                        auto hold = [&]
                        {
                            e.grabStop = 0;
                            e.grabKey = key;
                            e.grabX = L.x - 0.2f;
                            e.grabY = L.y;
                            e.grabZ = L.z;
                        };
                        double l = 0, r = 0;
                        Vec3f at{};
                        play(
                            e,
                            [&](EngineParams &p)
                            {
                                hall(p);
                                p.motionMode[0] = (int)Motion::Hover;
                                p.live.whisper = 1.0f;
                            },
                            {60}, 2.5, 3, 100, -1.0,
                            [&](int pos)
                            {
                                hold();
                                e.bodyAt(0, key, at);
                                if (pos < (int)fsr || e.nearBus(0) == nullptr)
                                    return;
                                for (int i = 0; i < B; ++i)
                                {
                                    l += (double)e.nearBus(0)[i] * e.nearBus(0)[i];
                                    r += (double)e.nearBus(1)[i] * e.nearBus(1)[i];
                                }
                            });
                        const double diff = 10.0 * std::log10(juce::jmax(1e-30, l)) - 10.0 * std::log10(juce::jmax(1e-30, r));
                        std::cout << "Fluestern: a carried pipe, " << std::sqrt((at.x - L.x) * (at.x - L.x) + (at.y - L.y) * (at.y - L.y) + (at.z - L.z) * (at.z - L.z))
                                  << " m from the head, to the left: left - right " << diff << " dB" << std::endl;
                        check(diff > 10.0, "Fluestern: a carried pipe at the ear");
                    }
                }
                {
                    // Unmoeglicher Raum: the late reverb of a four times larger room rings longer;
                    // near a wall it grows
                    auto ring = [&](float hear, float pull, float listenX, float &scale)
                    {
                        OrganEngine e;
                        const auto b = play(
                            e,
                            [&](EngineParams &p)
                            {
                                hall(p);
                                p.motionMode[0] = 0;
                                p.room.tailGain = 1.0f;
                                p.room.tailModel = 1;
                                p.live.roomHear = hear;
                                p.live.wallPull = pull;
                                p.live.listenX = listenX;
                            },
                            {60}, 5.0, 1, 100, 2.0);
                        scale = e.heard[0].tailScale.load();
                        return rmsDb(b, 3.5, 5.0);
                    };
                    float s1 = 0, s4 = 0, sWall = 0;
                    const double small = ring(1.0f, 0.0f, 0.0f, s1), large = ring(4.0f, 0.0f, 0.0f, s4);
                    ring(1.0f, 1.0f, 6.5f, sWall);
                    std::cout << "Unmoeglicher Raum: 1.5 - 3 s after the note: as seen " << small
                              << " dB, four times the size " << large << " dB (scale " << s1 << " / "
                              << s4 << "); half a metre from a wall: scale " << sWall << std::endl;
                    check(s1 == 1.0f && std::abs(s4 - 4.0f) < 0.01f && large > small + 6.0,
                          "Unmoeglicher Raum: a larger room is heard than the one seen");
                    check(sWall > 2.5f, "Unmoeglicher Raum: the reverb grows near a wall");
                }
                {
                    // Zeit als Entfernung: the memory. In the present nothing changes; a second
                    // back is a second back; getting there does not click
                    TimeDistance td(2, fsr);
                    const int total = (int)(6.0 * fsr), blk = 256;
                    std::vector<float> a((size_t)total), b((size_t)total), in((size_t)total);
                    for (int i = 0; i < total; ++i)
                        in[(size_t)i] = a[(size_t)i] = b[(size_t)i] =
                            (float)std::sin(juce::MathConstants<double>::twoPi * 220.0 * i / fsr);
                    bool same = true;
                    double worst = 0.0, err = 0.0;
                    for (int pos = 0; pos + blk <= total; pos += blk)
                    {
                        float *io[2]{a.data() + pos, b.data() + pos};
                        const double t = pos / fsr;
                        td.process(io, 2, blk, true, t < 1.0 ? 0.0f : (t < 4.0 ? 1.0f : 0.0f));
                        if (t < 0.9)
                            for (int i = 0; i < blk; ++i)
                                same = same && a[(size_t)(pos + i)] == in[(size_t)(pos + i)];
                        if (t > 3.0 && t < 3.9)
                            for (int i = 0; i < blk; ++i)
                                err = juce::jmax(err, (double)std::abs(a[(size_t)(pos + i)] -
                                                                       in[(size_t)(pos + i) - (size_t)fsr]));
                    }
                    for (int i = 2; i < total; ++i)
                        worst = juce::jmax(worst, (double)std::abs(a[(size_t)i] - 2.0f * a[(size_t)i - 1] +
                                                                   a[(size_t)i - 2]));
                    bool back = true;
                    for (int i = total - 2000; i < total - 300; ++i)
                        back = back && a[(size_t)i] == in[(size_t)i];
                    std::cout << "Zeit als Entfernung: a second back, error " << err
                              << "; sharpest second difference on the way " << worst
                              << " (a 220 Hz sine has 0.0008)" << std::endl;
                    check(same, "Zeit als Entfernung: in the present nothing changes");
                    check(err < 0.01, "Zeit als Entfernung: a second back is a second back");
                    check(worst < 0.06, "Zeit als Entfernung: walking through time does not click");
                    check(back, "Zeit als Entfernung: back in the present, exactly");
                }
            }
            // Verschleiss: a pipe held for half its life is half worn, and sounds different; reset
            // makes it new
            {
                OrganEngine e, en;
                auto wearOn = [](EngineParams &p)
                {
                    p.live.wear = 1.0f;
                    p.live.wearMinutes = 0.1f;
                };
                play(e, wearOn, {60}, 3.0, 0);
                const float w = e.wear[0][(size_t)keyIndexForMidi(60)].load(),
                            other = e.wear[0][(size_t)keyIndexForMidi(62)].load();
                // the same engine again (prepare keeps the wear): the worn pipe against a new one
                const auto worn = play(e, wearOn, {60}, 2.0, 0);
                const auto fresh = play(en, [](EngineParams &) {}, {60}, 2.0, 0);
                double d = 0, r = 0;
                for (int i = (int)(0.5 * fsr); i < worn.getNumSamples(); ++i)
                {
                    const double t = worn.getSample(0, i) - fresh.getSample(0, i);
                    d += t * t;
                    r += (double)fresh.getSample(0, i) * fresh.getSample(0, i);
                }
                std::cout << "wear: after 3 s of a 6 s life " << w
                          << " (a pipe not played: " << other << "); worn against new "
                          << 10.0 * std::log10(d / r) << " dB" << std::endl;
                check(w > 0.45f && w < 0.55f && other == 0.0f, "wear: a pipe ages while it sounds");
                check(10.0 * std::log10(d / r) > -20.0 && finiteB(worn),
                      "wear: the worn pipe sounds different");
                e.wearReset = true;
                play(e, [](EngineParams &) {}, {}, 0.1, 0);
                check(e.wear[0][(size_t)keyIndexForMidi(60)].load() == 0.0f,
                      "wear: reset makes all pipes new");
                writeWav(outDir.getChildFile("83_verschleiss.wav"), worn, fsr);
            }
            // sympathetic pipes: silent pipes ring along (more with them than without), and stop
            // some time after the note
            {
                OrganEngine e, e0;
                int ringing = 0;
                const auto with = play(
                    e,
                    [](EngineParams &p)
                    {
                        p.live.sympLevel = 2.0f;
                        p.live.sympDecay = 0.8f;
                    },
                    {60}, 4.0, 1, 100, 1.5,
                    [&](int pos)
                    {
                        if (pos < (int)(1.4 * fsr))
                            ringing = juce::jmax(ringing, e.sympNow.load());
                    });
                const auto without = play(e0, [](EngineParams &) {}, {60}, 4.0, 1, 100, 1.5);
                double d = 0, r = 0;
                for (int i = (int)(0.5 * fsr); i < (int)(1.4 * fsr); ++i)
                {
                    const double t = with.getSample(0, i) - without.getSample(0, i);
                    d += t * t;
                    r += (double)without.getSample(0, i) * without.getSample(0, i);
                }
                const double rel = 10.0 * std::log10(juce::jmax(1.0e-30, d) / r);
                std::cout << "sympathetic pipes: " << ringing << " ring along, " << rel
                          << " dB against the pipe; still ringing at the end: " << e.sympNow.load()
                          << std::endl;
                check(ringing >= 3 && rel > -50.0 && rel < 0.0 && finiteB(with),
                      "sympathetic pipes ring along");
                check(e.sympNow.load() == 0, "sympathetic pipes fall silent after the note");
                writeWav(outDir.getChildFile("84_mitklingen.wav"), with, fsr);
            }
            // Reinheit: the meantone fifth c'-g' (beating at about 2.5 Hz) pulls itself pure; the
            // wolf is tamed too
            {
                auto beatOf = [&](std::vector<int> notes, float pure, float &cents)
                {
                    OrganEngine e;
                    play(
                        e,
                        [&](EngineParams &p)
                        {
                            p.motionMode[0] = (int)Motion::Beat;
                            p.live.pure = pure;
                            p.live.pureTime = 0.4f;
                        },
                        notes, 3.0, 1);
                    cents = e.pureNow.load();
                    return e.beatMaxNow.load();
                };
                float c0, c1, cw;
                const float b0 = beatOf({60, 67}, 0.0f, c0), b1 = beatOf({60, 67}, 1.0f, c1),
                            w0 = beatOf({56, 63}, 0.0f, c0), w1 = beatOf({56, 63}, 1.0f, cw);
                std::cout << "pure tuning: fifth c'-g' beats " << b0 << " -> " << b1
                          << " Hz (moved " << c1 << " ct), wolf " << w0 << " -> " << w1
                          << " Hz (moved " << cw << " ct)" << std::endl;
                check(b0 > 1.5f && b1 < 0.3f && c1 > 1.0f && c1 < 5.0f,
                      "pure tuning: the fifth stops beating");
                check(w1 < 0.25f * w0 && cw > 10.0f, "pure tuning: the wolf is tamed");
            }
            // Tonnetz walker: one key held, the walker goes along the fifths and sounds other keys;
            // all ends after the key is let go
            {
                OrganEngine e;
                uint64_t seen = 0;
                const auto b = play(
                    e,
                    [](EngineParams &p)
                    {
                        p.live.netOn = true;
                        p.live.netPath = 0;
                        p.live.netRate = 8.0f;
                        p.live.netGate = 0.6f;
                    },
                    {60}, 4.0, 0, 100, 2.0, [&](int) { seen |= e.soundingMask[0].load(); });
                int keys = 0;
                for (int k = 0; k < kNumKeys; ++k)
                    keys += (seen >> k) & 1 ? 1 : 0;
                const bool g = (seen >> keyIndexForMidi(67)) & 1,
                           d = ((seen >> keyIndexForMidi(62)) & 1) ||
                               ((seen >> keyIndexForMidi(74)) & 1);
                std::cout << "Tonnetz walker (fifths from c'): " << keys << " keys sounded, g' "
                          << g << ", d " << d << "; voices left at the end "
                          << e.activeVoices.load() << std::endl;
                check(keys >= 8 && g && d && finiteB(b), "Tonnetz walker: walks along the fifths");
                check(e.activeVoices.load() == 0, "Tonnetz walker: stops when the keys are let go");
                writeWav(outDir.getChildFile("85_tonnetz_wanderer.wav"), b, fsr);
            }
            // the same in free tuning (every tuning but the original one plays note by note): the
            // walker must walk there too
            {
                OrganEngine e;
                uint64_t seen = 0;
                const auto b = play(
                    e,
                    [](EngineParams &p)
                    {
                        p.correctSamplePitch = true;
                        p.live.netOn = true;
                        p.live.netPath = 0;
                        p.live.netRate = 8.0f;
                        p.live.netGate = 0.6f;
                    },
                    {60}, 4.0, 0, 100, 2.0, [&](int) { seen |= e.soundingMask[0].load(); });
                int keys = 0;
                for (int k = 0; k < kNumKeys; ++k)
                    keys += (seen >> k) & 1 ? 1 : 0;
                const bool g = (seen >> keyIndexForMidi(67)) & 1;
                std::cout << "Tonnetz walker in free tuning: " << keys << " keys sounded, g' " << g
                          << "; voices left at the end " << e.activeVoices.load() << std::endl;
                check(keys >= 8 && g && finiteB(b), "Tonnetz walker: walks in free tuning too");
                check(e.activeVoices.load() == 0,
                      "Tonnetz walker: stops in free tuning when the keys are let go");
            }
        }
    }

    std::cout << (failures == 0 ? "ALL OK" : "FAILURES: " + std::to_string(failures)) << std::endl;
    return failures;
}
