#include "CueDesign.h"

#include <cmath>

namespace rysum
{
namespace
{
/** a bump on the log-frequency axis: 1 at fc, a Gaussian with the given full width at half height
 * (octaves) */
inline double bump(double f, double fc, double fwhmOct) noexcept
{
    const double sigma = juce::jmax(0.05, fwhmOct) / 2.3548;
    const double d = std::log2(juce::jmax(1.0, f) / fc) / sigma;
    return std::exp(-0.5 * d * d);
}
inline double smoothstep(double a, double b, double x) noexcept
{
    const double t = juce::jlimit(0.0, 1.0, (x - a) / (b - a));
    return t * t * (3.0 - 2.0 * t);
}
/** a log-frequency interpolation between lo and hi for x from xLo to xHi (clamped), scaled about
 * the middle by 'range' */
inline double movingHz(double x, double xLo, double xHi, double lo, double hi, double range) noexcept
{
    const double t = juce::jlimit(0.0, 1.0, (x - xLo) / (xHi - xLo));
    const double mid = 0.5 * (std::log2(lo) + std::log2(hi));
    const double at = std::log2(lo) + t * (std::log2(hi) - std::log2(lo));
    return std::exp2(mid + range * (at - mid));
}
} // namespace

const char *CueDesign::designName(int design) noexcept
{
    switch (design)
    {
    case CueParams::Kerbe:
        return "kerbe";
    case CueParams::Formant:
        return "formant";
    case CueParams::Datei:
        return "datei";
    default:
        return "blauert";
    }
}

juce::String CueDesign::designId(const CueParams &p, const CueFileDesign *file)
{
    if (p.design == CueParams::Datei)
        return file != nullptr ? "datei:" + file->name + "-v" + juce::String(file->version)
                               : juce::String("datei:(keine)");
    return juce::String(designName(p.design)) + "-v" + juce::String(kVersion);
}

double CueDesign::dbAt(double f, float azDeg, float elDeg, int speaker, const CueParams &p,
                       const CueFileDesign *file) noexcept
{
    const double a = juce::degreesToRadians((double)azDeg), e = juce::degreesToRadians((double)elDeg);
    const double x = std::cos(e) * std::cos(a), y = std::cos(e) * std::sin(a), z = std::sin(e);
    const double el = elDeg;
    const double s = juce::jlimit(0.0, 2.0, (double)p.strength);
    const double fb = juce::jlimit(0.0, 2.0, (double)p.frontBack);
    const double er = juce::jlimit(0.0, 2.0, (double)p.elevRange);
    const bool fromFile = p.design == CueParams::Datei && file != nullptr;
    // left / right: a level difference only (half on each side)
    const double lr = fromFile && file->lrDb >= 0.0f ? (double)file->lrDb : (double)p.lrDb;
    double db = speaker < 0 ? 0.0 : (speaker == 0 ? 0.5 : -0.5) * juce::jlimit(0.0, 40.0, lr) * y;
    if (s <= 0.0)
        return db;
    // (the spectral cues: the same for both speakers)
    double sp = 0.0;
    auto notch = [&](double lo, double hi, double elLo, double elHi, double depth, double oct)
    { sp -= depth * bump(f, movingHz(el, elLo, elHi, lo, hi, er), oct); };
    switch (fromFile ? (int)CueParams::Datei : p.design)
    {
    case CueParams::Kerbe:
        notch(5000.0, 12000.0, -45.0, 60.0, 15.0, 0.5);
        sp += 6.0 * smoothstep(35.0, 55.0, el) * bump(f, 8000.0, 1.0);
        break;
    case CueParams::Formant:
    {
        // F1 by the elevation (300 .. 800 Hz), F2 by front / back (900 Hz behind .. 2.6 kHz in front)
        const double f1 = movingHz(el, -60.0, 60.0, 300.0, 800.0, er);
        const double f2 = movingHz(x, -1.0, 1.0, 900.0, 2600.0, fb);
        sp += 10.0 * bump(f, f1, 0.45) + 10.0 * bump(f, f2, 0.45);
        sp += 6.0 * smoothstep(35.0, 55.0, el) * bump(f, 8000.0, 1.0);
        break;
    }
    case CueParams::Datei:
        if (file != nullptr)
        {
            for (const auto &b : file->bands)
            {
                const double ba = juce::degreesToRadians((double)b.az),
                             be = juce::degreesToRadians((double)b.el);
                const double c = x * std::cos(be) * std::cos(ba) + y * std::cos(be) * std::sin(ba) +
                                 z * std::sin(be);
                const double wgt = b.cap ? std::pow(0.5 * (1.0 + c), juce::jmax(0.1, (double)b.focus)) : c;
                sp += (double)b.db * wgt * bump(f, (double)b.hz, (double)b.octaves);
            }
            if (file->notch)
                notch(file->notchLow, file->notchHigh, file->notchElLow, file->notchElHigh, file->notchDb,
                      file->notchOct);
        }
        break;
    default: // Blauert
    {
        // the directional bands: front ~350 Hz and ~3.8 kHz, back ~1 kHz and ~11 kHz (linear in the
        // front component: the sides get none), and the front a little brighter
        const double bands = bump(f, 350.0, 1.0) + bump(f, 3800.0, 0.8) - bump(f, 1000.0, 0.8) -
                             bump(f, 11000.0, 0.8);
        sp += fb * x * (6.0 * bands + 1.5 * juce::jlimit(-3.0, 4.0, std::log2(juce::jmax(1.0, f) / 1000.0)) / 4.0);
        notch(5000.0, 12000.0, -45.0, 60.0, 15.0, 0.5);
        sp += 6.0 * smoothstep(35.0, 55.0, el) * bump(f, 8000.0, 1.0);
        break;
    }
    }
    return db + s * sp;
}

CueDesign::Mag CueDesign::magnitudes(float az, float el, const CueParams &p,
                                     const CueFileDesign *file) noexcept
{
    Mag m;
    for (int i = 0; i < kGrid; ++i)
    {
        m.l[(size_t)i] = (float)dbAt(gridHz(i), az, el, 0, p, file);
        m.r[(size_t)i] = (float)dbAt(gridHz(i), az, el, 1, p, file);
    }
    return m;
}

std::unique_ptr<HrirSet> CueDesign::buildHrirSet(const CueParams &p, const CueFileDesign *file,
                                                 int numDirs, double rate, int length)
{
    numDirs = juce::jmax(16, numDirs);
    length = juce::jlimit(32, 2048, length);
    int fftOrder = 8;
    while ((1 << fftOrder) < 4 * length)
        ++fftOrder;
    const int nfft = 1 << fftOrder, bins = nfft / 2 + 1;
    juce::dsp::FFT fft(fftOrder);
    constexpr int kBulk = 4; // the same in both speakers (the decoder takes it out and puts it back)

    auto s = std::make_unique<HrirSet>();
    s->name = juce::String::fromUTF8("Gelernter Raum (") + designId(p, file) + ")";
    s->sampleRate = rate;
    s->length = length;
    s->az.resize((size_t)numDirs);
    s->el.resize((size_t)numDirs);
    s->ir.assign((size_t)numDirs * 2 * (size_t)length, 0.0f);
    const double golden = juce::MathConstants<double>::pi * (1.0 + std::sqrt(5.0));
    std::vector<float> c((size_t)(2 * nfft)), h((size_t)(2 * nfft));
    std::vector<double> lnMag((size_t)bins);
    const int fade = juce::jmax(4, length / 8);
    for (int d = 0; d < numDirs; ++d)
    {
        // (the same Fibonacci lattice as FABIAN's selection)
        const double phi = std::acos(1.0 - 2.0 * (d + 0.5) / numDirs), th = golden * (d + 0.5);
        const double vx = std::cos(th) * std::sin(phi), vy = std::sin(th) * std::sin(phi), vz = std::cos(phi);
        const float az = (float)juce::radiansToDegrees(std::atan2(vy, vx));
        const float el = (float)juce::radiansToDegrees(std::asin(juce::jlimit(-1.0, 1.0, vz)));
        s->az[(size_t)d] = az;
        s->el[(size_t)d] = el;
        {
            // the spectral cues (the same for both speakers), minimum phase from the magnitude: the
            // real cepstrum, folded. The speakers then differ by their level alone.
            for (int b = 0; b < bins; ++b)
            {
                const double f = juce::jmax(10.0, (double)b * rate / nfft);
                lnMag[(size_t)b] = dbAt(f, az, el, -1, p, file) / 20.0 * std::log(10.0);
            }
            std::fill(c.begin(), c.end(), 0.0f);
            for (int b = 0; b < bins; ++b)
                c[(size_t)(2 * b)] = (float)lnMag[(size_t)b];
            fft.performRealOnlyInverseTransform(c.data());
            std::fill(h.begin(), h.end(), 0.0f);
            h[0] = c[0];
            for (int n = 1; n < nfft / 2; ++n)
                h[(size_t)n] = 2.0f * c[(size_t)n];
            h[(size_t)(nfft / 2)] = c[(size_t)(nfft / 2)];
            fft.performRealOnlyForwardTransform(h.data(), true);
            for (int b = 0; b < bins; ++b)
            {
                const auto v = std::exp(std::complex<double>(h[(size_t)(2 * b)], h[(size_t)(2 * b + 1)]));
                c[(size_t)(2 * b)] = (float)v.real();
                c[(size_t)(2 * b + 1)] = (float)v.imag();
            }
            fft.performRealOnlyInverseTransform(c.data());
            for (int sp = 0; sp < 2; ++sp)
            {
                const float level = (float)std::pow(10.0, (dbAt(1000.0, az, el, sp, p, file) -
                                                           dbAt(1000.0, az, el, -1, p, file)) / 20.0);
                float *dst = s->ir.data() + ((size_t)d * 2 + (size_t)sp) * (size_t)length;
                for (int n = 0; n + kBulk < length; ++n)
                {
                    float g = level;
                    if (n + kBulk >= length - fade)
                        g *= 0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi *
                                                    (float)(n + kBulk - (length - fade)) / (float)fade);
                    dst[n + kBulk] = c[(size_t)n] * g;
                }
            }
        }
    }
    s->info = juce::String(numDirs) + " Richtungen, " + juce::String(rate / 1000.0, 1) + " kHz";
    return s;
}

// ---------------------------------------------------------------------------
// the design from a file
// ---------------------------------------------------------------------------
std::shared_ptr<const CueFileDesign> CueFileDesign::parse(const juce::String &json, juce::String &error)
{
    const auto v = juce::JSON::parse(json);
    if (!v.isObject())
    {
        error = "kein JSON-Objekt";
        return nullptr;
    }
    auto d = std::make_shared<CueFileDesign>();
    auto num = [](const juce::var &o, const char *key, float def)
    {
        const auto x = o.getProperty(key, juce::var());
        return x.isDouble() || x.isInt() || x.isInt64() ? (float)(double)x : def;
    };
    d->name = v.getProperty("name", "ohne Namen").toString().substring(0, 60);
    d->version = juce::jmax(1, (int)num(v, "version", 1.0f));
    d->lrDb = num(v, "lrDb", -1.0f);
    if (const auto *bands = v.getProperty("bands", juce::var()).getArray())
        for (const auto &b : *bands)
        {
            Band x;
            x.hz = juce::jlimit(20.0f, 20000.0f, num(b, "hz", 1000.0f));
            x.octaves = juce::jlimit(0.1f, 6.0f, num(b, "octaves", 1.0f));
            x.db = juce::jlimit(-30.0f, 30.0f, num(b, "db", 0.0f));
            const auto t = b.getProperty("toward", juce::var());
            x.az = num(t, "az", 0.0f);
            x.el = juce::jlimit(-90.0f, 90.0f, num(t, "el", 0.0f));
            x.cap = b.getProperty("shape", "linear").toString() == "cap";
            x.focus = juce::jlimit(0.1f, 16.0f, num(b, "focus", 1.0f));
            d->bands.push_back(x);
        }
    const auto n = v.getProperty("notch", juce::var());
    if (n.isObject())
    {
        d->notch = true;
        d->notchLow = juce::jlimit(200.0f, 20000.0f, num(n, "hzLow", 5000.0f));
        d->notchHigh = juce::jlimit(200.0f, 20000.0f, num(n, "hzHigh", 12000.0f));
        d->notchElLow = juce::jlimit(-90.0f, 90.0f, num(n, "elLow", -45.0f));
        d->notchElHigh = juce::jlimit(-90.0f, 90.0f, num(n, "elHigh", 60.0f));
        if (d->notchElHigh <= d->notchElLow + 1.0f)
            d->notchElHigh = d->notchElLow + 1.0f;
        d->notchDb = juce::jlimit(0.0f, 40.0f, num(n, "db", 15.0f));
        d->notchOct = juce::jlimit(0.1f, 4.0f, num(n, "octaves", 0.5f));
    }
    if (d->bands.empty() && !d->notch && d->lrDb < 0.0f)
    {
        error = juce::String::fromUTF8("keine B\xc3\xa4nder, keine Kerbe");
        return nullptr;
    }
    return d;
}

juce::String CueFileDesign::toJson() const
{
    auto *o = new juce::DynamicObject();
    o->setProperty("name", name);
    o->setProperty("version", version);
    if (lrDb >= 0.0f)
        o->setProperty("lrDb", lrDb);
    juce::Array<juce::var> bs;
    for (const auto &b : bands)
    {
        auto *x = new juce::DynamicObject();
        x->setProperty("hz", b.hz);
        x->setProperty("octaves", b.octaves);
        x->setProperty("db", b.db);
        auto *t = new juce::DynamicObject();
        t->setProperty("az", b.az);
        t->setProperty("el", b.el);
        x->setProperty("toward", juce::var(t));
        x->setProperty("shape", b.cap ? "cap" : "linear");
        x->setProperty("focus", b.focus);
        bs.add(juce::var(x));
    }
    o->setProperty("bands", bs);
    if (notch)
    {
        auto *x = new juce::DynamicObject();
        x->setProperty("hzLow", notchLow);
        x->setProperty("hzHigh", notchHigh);
        x->setProperty("elLow", notchElLow);
        x->setProperty("elHigh", notchElHigh);
        x->setProperty("db", notchDb);
        x->setProperty("octaves", notchOct);
        o->setProperty("notch", juce::var(x));
    }
    return juce::JSON::toString(juce::var(o));
}
} // namespace rysum
