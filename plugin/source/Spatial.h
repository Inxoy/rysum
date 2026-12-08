#pragma once

#include "Common.h"
#include <algorithm>
#include <mutex>
#include <vector>

namespace rysum
{
/** Position in degrees + distance in metres. Azimuth: 0 = front, +90 = left (AmbiX convention).
    Elevation: 0 = horizon, +90 = zenith. */
struct Pos
{
    float az = 0.0f, el = 0.0f, dist = 6.0f;
};

constexpr float kMinDist = 0.5f, kMaxDist = 60.0f, kRefDist = 4.0f; // gain 1 at kRefDist

inline float wrapAz(float a) noexcept
{
    a = std::fmod(a + 180.0f, 360.0f);
    if (a < 0.0f)
        a += 360.0f;
    return a - 180.0f;
}

// --------------------------------------------------------------------------
// Encoder: real spherical harmonics, ACN channel order, SN3D normalisation,
// no Condon-Shortley phase  (= AmbiX, as used by the IEM suite / Reaper).
// --------------------------------------------------------------------------
namespace detail
{
/** SN3D normalisation sqrt ((2 - delta_m) (l - m)! / (l + m)!), [l][m], m >= 0 */
struct Sn3dTable
{
    double n[kMaxOrder + 1][kMaxOrder + 1]{};
    Sn3dTable() noexcept
    {
        double fact[2 * kMaxOrder + 2]{};
        fact[0] = 1.0;
        for (int i = 1; i < 2 * kMaxOrder + 2; ++i)
            fact[i] = fact[i - 1] * i;
        for (int l = 0; l <= kMaxOrder; ++l)
            for (int m = 0; m <= l; ++m)
                n[l][m] = std::sqrt((m == 0 ? 1.0 : 2.0) * fact[l - m] / fact[l + m]);
    }
};
inline const Sn3dTable &sn3d() noexcept
{
    static const Sn3dTable t;
    return t;
}
} // namespace detail

/** the same encoder for a direction given by its cos / sin of azimuth and elevation (no
 * trigonometry at all) */
inline void encodeAmbiXDir(double cosAz, double sinAz, double sinEl, double cosEl, int order,
                           float *out) noexcept
{
    const double x = sinEl, c = cosEl;
    double P[kMaxOrder + 1][kMaxOrder + 1];
    P[0][0] = 1.0;
    for (int m = 1; m <= order; ++m)
        P[m][m] = (2 * m - 1) * c * P[m - 1][m - 1];
    for (int m = 0; m < order; ++m)
        P[m + 1][m] = x * (2 * m + 1) * P[m][m];
    for (int m = 0; m <= order; ++m)
        for (int l = m + 2; l <= order; ++l)
            P[l][m] = ((2 * l - 1) * x * P[l - 1][m] - (l + m - 1) * P[l - 2][m]) / (double)(l - m);
    double cm[kMaxOrder + 1], sm[kMaxOrder + 1];
    cm[0] = 1.0;
    sm[0] = 0.0;
    if (order >= 1)
    {
        cm[1] = cosAz;
        sm[1] = sinAz;
    }
    for (int m = 2; m <= order; ++m)
    {
        cm[m] = cm[m - 1] * cm[1] - sm[m - 1] * sm[1];
        sm[m] = sm[m - 1] * cm[1] + cm[m - 1] * sm[1];
    }
    const auto &N = detail::sn3d().n;
    for (int l = 0; l <= order; ++l)
    {
        float *o = out + l * l + l;
        o[0] = (float)(N[l][0] * P[l][0]);
        for (int m = 1; m <= l; ++m)
        {
            const double a = N[l][m] * P[l][m];
            o[m] = (float)(a * cm[m]);
            o[-m] = (float)(a * sm[m]);
        }
    }
}

inline void encodeAmbiX(float azDeg, float elDeg, int order, float *out) noexcept
{
    // (called for every pipe every 64 samples and for every image source of the simulated room: two
    // sincos, the rest are recurrences and a table)
    const double az = azDeg * juce::MathConstants<double>::pi / 180.0;
    const double el = elDeg * juce::MathConstants<double>::pi / 180.0;
    const double x = std::sin(el); // argument of the Legendre functions
    const double c = std::cos(el); // sqrt(1 - x^2)

    // associated Legendre P[l][m] without CS phase
    double P[kMaxOrder + 1][kMaxOrder + 1];
    P[0][0] = 1.0;
    for (int m = 1; m <= order; ++m)
        P[m][m] = (2 * m - 1) * c * P[m - 1][m - 1];
    for (int m = 0; m < order; ++m)
        P[m + 1][m] = x * (2 * m + 1) * P[m][m];
    for (int m = 0; m <= order; ++m)
        for (int l = m + 2; l <= order; ++l)
            P[l][m] = ((2 * l - 1) * x * P[l - 1][m] - (l + m - 1) * P[l - 2][m]) / (double)(l - m);

    // cos (m az), sin (m az) by the angle-addition recurrence
    double cm[kMaxOrder + 1], sm[kMaxOrder + 1];
    cm[0] = 1.0;
    sm[0] = 0.0;
    if (order >= 1)
    {
        cm[1] = std::cos(az);
        sm[1] = std::sin(az);
    }
    for (int m = 2; m <= order; ++m)
    {
        cm[m] = cm[m - 1] * cm[1] - sm[m - 1] * sm[1];
        sm[m] = sm[m - 1] * cm[1] + cm[m - 1] * sm[1];
    }

    const auto &N = detail::sn3d().n;
    for (int l = 0; l <= order; ++l)
    {
        float *o = out + l * l + l; // channel of m = 0
        o[0] = (float)(N[l][0] * P[l][0]);
        for (int m = 1; m <= l; ++m)
        {
            const double a = N[l][m] * P[l][m];
            o[m] = (float)(a * cm[m]);
            o[-m] = (float)(a * sm[m]);
        }
    }
}

/** equal-power stereo panning from azimuth (front and back fold onto the same pan) */
inline void encodeStereo(float azDeg, float *out) noexcept
{
    const float p = std::sin(azDeg * juce::MathConstants<float>::pi / 180.0f); // +1 = left
    const float ang = (1.0f - p) * juce::MathConstants<float>::pi * 0.25f; // 0 = left, pi/2 = right
    out[0] = std::cos(ang);
    out[1] = std::sin(ang);
}

// --------------------------------------------------------------------------
// Motion
// --------------------------------------------------------------------------
enum class Motion
{
    Static = 0,
    Rotation,
    Pendulum,
    Drift,
    Vertical,
    Jumps,
    Drawn,
    Beat, // "Schwebung": every pipe turns as fast as it beats with the others (OrganEngine)
    // free in the Saal (OrganBodies.cpp): every pipe a body with a place and a speed in the room,
    // not a direction
    Flight, // "Flug": straight lines, bouncing off the walls
    Fall,   // "Fall": gravity, bouncing on the floor, thrown up again
    Swarm,  // "Schwarm": flocking
    Flow,   // "Strömung": carried by a slow current through the room
    Hover,  // "Schweben": at rest where it is, until something moves it (the player: "Spieler")
    Gravity // "Schwerkraft": only gravity - it falls, bounces as much as Tiefe says, and stays down
};

inline juce::StringArray motionNames()
{
    // new entries only at the end: projects and patches store the index
    return {
        "Statisch",       "Rotation",          "Pendel",
        "Drift",          "Vertikal",          juce::String::fromUTF8("Spr\xc3\xbcnge"),
        "Gezeichnet",     "Schwebung",         "Flug (im Saal)",
        "Fall (im Saal)", "Schwarm (im Saal)", juce::String::fromUTF8("Str\xc3\xb6mung (im Saal)"),
        "Schweben (im Saal)", "Schwerkraft (im Saal)"};
}

/** the modes where a pipe is a body in the room (a place and a speed in the Saal, not a direction
 * around the listener) */
inline bool isRoomMotion(int mode) noexcept
{
    return mode >= (int)Motion::Flight && mode <= (int)Motion::Gravity;
}

/** how long / wide a pipe is (m), from the pitch it sounds: an open 8' pipe on C is 2.44 m (the nominal
   speaking length), a pipe's length goes with its wavelength - in the organ's own meantone, so every
   interval has its true ratio - and a stopped one (the Gedackt) is half as long. The width halves only
   every 17 semitones (the organ builders' "normal scale"), so the high pipes are relatively wider than
   the low ones. semis = semitones of the pitch above C of the stop's footage. */
inline void pipeSize(float footage, bool stopped, float semis, float &len, float &rad) noexcept
{
    const double ratio = meantoneHz(36) / meantoneHz(36 + juce::jlimit(0, 60, juce::roundToInt(semis)));
    len = (float)(2.44 * footage / 8.0 * ratio);
    if (stopped)
        len *= 0.5f; // stopped (Gedackt): half as long
    len = juce::jlimit(0.12f, 6.0f, len);
    const float r8 = stopped ? 0.085f : 0.078f; // (an 8' C: about 16 cm across, the Gedackt a little wider)
    rad = juce::jlimit(0.012f, 0.13f, r8 * std::pow(footage / 8.0f, 12.0f / 17.0f) * std::exp2(-semis / 17.0f));
}
/** the size of a stop's pipe on a key (0..40, physical order: the short octave's keys sound C F D G E A Bb B) */
inline void pipeSizeOf(int stop, int key, float &len, float &rad) noexcept
{
    const int s = juce::jlimit(0, kNumStops - 1, stop);
    const int k = juce::jlimit(0, kNumKeys - 1, key);
    pipeSize(kStopFootage[(size_t)s], s == 1, (float)(kPhysKeys[(size_t)k] - 36), len, rad); // (stop 1: the Gedackt)
}

/** a drawn trajectory (Raum page): points on the sphere in the order (and timing) they were drawn
 */
struct MotionPath
{
    static constexpr int kMax = 256;
    int n = 0;                             // points (0 = no path)
    std::array<float, kMax> x{}, y{}, z{}; // unit vectors: x = front, y = left, z = up
    std::array<float, kMax> u{};           // 0..1: where along one pass the point is reached (time)
    bool pingPong = false; // false: a loop (closes back to the start), true: there and back

    /** direction at u (0..1) */
    void at(float uu, float &az, float &el) const noexcept
    {
        if (n <= 0)
        {
            az = 0.0f;
            el = 0.0f;
            return;
        }
        int lo = 0, hi = n - 1;
        if (uu <= u[0])
            hi = 0;
        else if (uu >= u[(size_t)(n - 1)])
            lo = n - 1;
        else
            while (hi - lo > 1)
            {
                const int m = (lo + hi) / 2;
                if (u[(size_t)m] <= uu)
                    lo = m;
                else
                    hi = m;
            }
        float vx = x[(size_t)lo], vy = y[(size_t)lo], vz = z[(size_t)lo];
        if (hi != lo)
        {
            const float t =
                (uu - u[(size_t)lo]) / juce::jmax(1.0e-6f, u[(size_t)hi] - u[(size_t)lo]);
            vx += t * (x[(size_t)hi] - vx);
            vy += t * (y[(size_t)hi] - vy);
            vz += t * (z[(size_t)hi] - vz);
        }
        az = juce::radiansToDegrees(std::atan2(vy, vx));
        el = juce::radiansToDegrees(std::atan2(vz, std::sqrt(vx * vx + vy * vy)));
    }
};

/** the shape of an orbit / path, per stop */
struct MotionShape
{
    float ellipse = 0.0f;    // 0..0.9: how much nearer the near side is
    float ellipseDir = 0.0f; // direction of the near side (deg, 0 = front)
    float ellipseTilt =
        0.0f; // orbit tilted: up to this much higher at the near side, lower at the far side (deg)
    int ellipseLobes = 1; // 1 = listener at a focus (near on one side), 2 = in the centre (near
                          // front and back), 3, 4
    const MotionPath *path = nullptr;
    float pathSpread =
        1.0f;             // drawn path: 0 = all pipes at one point, 1 = spread over the whole path
    float keyFrac = 0.0f; // 0..1: where this pipe is among the stop's pipes
};

inline juce::StringArray ellipseFormNames()
{
    return {"Brennpunkt", "Mitte", "Dreieck", "Viereck"};
}

/** smooth pseudo-random function of time, -1..1, different per seed */
inline float smoothNoise(double t, uint32_t seed) noexcept
{
    XorShift r(seed * 2654435761u + 12345u);
    const double f1 = 0.55 + 0.5 * r.uni(), f2 = 1.13 + 0.7 * r.uni(), f3 = 0.31 + 0.3 * r.uni();
    const double p1 = 6.283 * r.uni(), p2 = 6.283 * r.uni(), p3 = 6.283 * r.uni();
    const double two_pi = juce::MathConstants<double>::twoPi;
    return (float)((std::sin(two_pi * f1 * t + p1) + 0.6 * std::sin(two_pi * f2 * t + p2) +
                    0.8 * std::sin(two_pi * f3 * t + p3)) /
                   2.4);
}

/** jumps: every pipe jumps at its own moment within a cycle (0..1) */
inline double jumpOffset(uint32_t seed) noexcept
{
    XorShift off(seed * 31u + 7u);
    return off.uni();
}

/** Moves a pipe. 'phase' is the integrated motion phase in cycles (speed in Hz integrated
    over time by the engine), so changing the speed never makes the position jump;
    a negative speed simply runs the phase backwards (other direction). */
inline Pos applyMotion(Pos base, Motion mode, double phase, float depthDeg, uint32_t seed,
                       const MotionShape &shape = {}) noexcept
{
    switch (mode)
    {
    case Motion::Rotation:
        base.az = wrapAz(base.az + (float)(360.0 * (phase - std::floor(phase))));
        break;
    case Motion::Vertical:
    {
        // turn around the left-right axis: front -> up -> back -> down
        const double a = juce::MathConstants<double>::twoPi * (phase - std::floor(phase));
        const double az = juce::degreesToRadians((double)base.az),
                     el = juce::degreesToRadians((double)base.el);
        const double x = std::cos(el) * std::cos(az), y = std::cos(el) * std::sin(az),
                     z = std::sin(el);
        const double x2 = x * std::cos(a) - z * std::sin(a);
        const double z2 = x * std::sin(a) + z * std::cos(a);
        base.az = (float)juce::radiansToDegrees(std::atan2(y, x2));
        base.el = (float)juce::radiansToDegrees(std::asin(juce::jlimit(-1.0, 1.0, z2)));
        break;
    }
    case Motion::Pendulum:
        base.az = wrapAz(base.az +
                         depthDeg * (float)std::sin(juce::MathConstants<double>::twoPi * phase));
        break;
    case Motion::Drift:
        base.az = wrapAz(base.az + depthDeg * smoothNoise(phase, seed));
        base.el = juce::jlimit(-90.0f, 90.0f,
                               base.el + 0.4f * depthDeg * smoothNoise(phase, seed + 7777u));
        base.dist *= 1.0f + 0.4f * (depthDeg / 180.0f) * smoothNoise(phase * 0.7, seed + 999u);
        break;
    case Motion::Jumps:
    {
        // sudden jumps to random places around the base position; every pipe jumps at its own
        // moment
        const double idx = std::floor(phase + jumpOffset(seed));
        XorShift r((uint32_t)(seed * 7919u) ^ (uint32_t)(int64_t)idx * 104729u);
        r.next();
        r.next();
        base.az = wrapAz(base.az + depthDeg * r.bi());
        base.el = juce::jlimit(-90.0f, 90.0f, base.el + 0.5f * depthDeg * r.bi());
        base.dist *= 1.0f + 0.6f * (depthDeg / 180.0f) * r.bi();
        break;
    }
    case Motion::Drawn:
    {
        // along the drawn path; the pipes of the stop follow each other along it like a train
        if (shape.path != nullptr && shape.path->n > 0)
        {
            double t = phase + (double)(shape.pathSpread * shape.keyFrac);
            t -= std::floor(t);
            const float u =
                shape.path->pingPong ? 1.0f - std::abs(1.0f - 2.0f * (float)t) : (float)t;
            shape.path->at(u, base.az, base.el);
        }
        break;
    }
    case Motion::Static:
    default:
        break;
    }
    if (shape.ellipse > 0.0f || shape.ellipseTilt != 0.0f)
    {
        const float rel = juce::degreesToRadians(base.az - shape.ellipseDir),
                    e = juce::degreesToRadians(base.el);
        // the orbit leans: higher towards the near side, lower on the far side
        if (shape.ellipseTilt != 0.0f)
            base.el = juce::jlimit(-90.0f, 90.0f,
                                   base.el + shape.ellipseTilt * std::cos(rel) * std::cos(e));
        // elliptic orbit: nearer on the near side(s); 1 lobe = the listener at a focus, 2 = in the
        // centre, 3 / 4 = triangle / square
        if (shape.ellipse > 0.0f)
            base.dist *= 1.0f - shape.ellipse * std::cos(e) *
                                    std::cos((float)juce::jlimit(1, 4, shape.ellipseLobes) * rel);
    }
    base.dist = juce::jlimit(kMinDist, kMaxDist, base.dist);
    return base;
}

/** gain from distance (1 at kRefDist), 'amount' 0 = no distance effect, 1 = physical 1/r */
inline float distanceGain(float dist, float amount) noexcept
{
    return juce::jlimit(0.0f, 4.0f, std::pow(kRefDist / juce::jmax(kMinDist, dist), amount));
}

// --------------------------------------------------------------------------
// Layout generators (UI side, write the base position of every pipe of a stop)
// --------------------------------------------------------------------------
enum class Layout
{
    Case = 0,
    Pitch,
    Scatter,
    Ring,
    Spiral,
    Zone,
    Tonnetz,
    Helix,  // every pipe by its pitch in the tuning: once round per period, rising
    Lattice // "Erzeuger-Gitter": the chain of the tuning's generator across, the periods up
};

inline juce::StringArray layoutNames()
{
    return {juce::String(juce::CharPointer_UTF8("Geh\xc3\xa4use C/C\xe2\x99\xaf")),
            juce::String(juce::CharPointer_UTF8("Tonh\xc3\xb6he")),
            "Streuung",
            "Ring",
            "Spirale",
            "Zone",
            "Tonnetz",
            "Helix",
            "Erzeuger-Gitter"};
}

struct LayoutSettings
{
    int type = 0;
    float width = 120.0f; // degrees
    float center = 0.0f;  // azimuth of the centre
    float elevation = 0.0f;
    float spread = 10.0f;  // elevation spread
    float distance = 6.0f; // metres
};

/** "Tonnetz": every key's place in the lattice of fifths (a) and major thirds (b) of the tuning in
   use. The tuning's own fifth and third (the median of its twelve, or the nearest steps of a step
   tuning) decide which lattice point a key is - pure intervals are cheap, so in 1/4-comma meantone
   the notes take thirds, in Pythagorean tuning they line up as a chain of fifths; G# and Eb land on
   opposite edges (the wolf is the seam). stepF / stepT: how far one fifth / one third is on the
   sphere (impure intervals are drawn longer). */
struct TonnetzPlace
{
    int a = 0, b = 0, octave = 4;
};
inline std::array<TonnetzPlace, kNumKeys> tonnetzPlaces(const KeyTuning &kt, double step,
                                                        float &stepF, float &stepT)
{
    auto recorded = [](int midi) { return 1200.0 * std::log2(meantoneHz(midi) / meantoneHz(69)); };
    std::array<double, kNumKeys> pitch{}; // cents above c' (MIDI 60)
    for (int k = 0; k < kNumKeys; ++k)
    {
        const int src = juce::jlimit(0, kNumKeys - 1, kt.source[(size_t)k]);
        pitch[(size_t)k] = recorded(kPhysKeys[(size_t)src]) + (double)kt.cents[(size_t)k] + 900.0;
    }
    auto pcOf = [](double c)
    {
        double x = std::fmod(c, 1200.0);
        return x < 0.0 ? x + 1200.0 : x;
    };
    double F = 701.955, T = 386.314;
    if (step > 0.0)
    {
        F = step * std::round(701.955 / step);
        T = step * std::round(386.314 / step);
    }
    else
    {
        // the tuning's own twelve fifths and thirds (pitch classes from the keys that have them)
        std::array<double, 12> pc{};
        std::array<bool, 12> have{};
        for (int k = 0; k < kNumKeys; ++k)
        {
            const int c = ((kPhysKeys[(size_t)k] % 12) + 12) % 12;
            if (!have[(size_t)c])
            {
                pc[(size_t)c] = pcOf(pitch[(size_t)k]);
                have[(size_t)c] = true;
            }
        }
        std::vector<double> fs, ts;
        for (int c = 0; c < 12; ++c)
        {
            if (have[(size_t)c] && have[(size_t)((c + 7) % 12)])
                fs.push_back(pcOf(pc[(size_t)((c + 7) % 12)] - pc[(size_t)c] + 1200.0));
            if (have[(size_t)c] && have[(size_t)((c + 4) % 12)])
                ts.push_back(pcOf(pc[(size_t)((c + 4) % 12)] - pc[(size_t)c] + 1200.0));
        }
        auto median = [](std::vector<double> v, double dflt)
        {
            if (v.empty())
                return dflt;
            std::sort(v.begin(), v.end());
            return v[v.size() / 2];
        };
        F = median(fs, F);
        T = median(ts, T);
    }
    const double wF = 0.5 + std::abs(F - 701.955) / 4.0, wT = 0.5 + std::abs(T - 386.314) / 4.0;
    stepF = (float)(0.7 + std::abs(F - 701.955) / 10.0);
    stepT = (float)(0.7 + std::abs(T - 386.314) / 10.0);
    std::array<TonnetzPlace, kNumKeys> out{};
    for (int k = 0; k < kNumKeys; ++k)
    {
        const double p = pcOf(pitch[(size_t)k]);
        double bestCost = 1.0e9;
        TonnetzPlace best;
        for (int b = -2; b <= 2; ++b)
            for (int a = -8; a <= 8; ++a)
            {
                double e = std::abs(pcOf((double)a * F + (double)b * T) - p);
                e = std::min(e, 1200.0 - e);
                const double cost = std::abs(a) * wF + std::abs(b) * wT + e / 3.0;
                if (cost < bestCost - 1.0e-9)
                {
                    bestCost = cost;
                    best.a = a;
                    best.b = b;
                }
            }
        best.octave = (int)std::floor(pitch[(size_t)k] / 1200.0) + 4;
        out[(size_t)k] = best;
    }
    return out;
}

/** "Helix" and "Erzeuger-Gitter": the pitch every pipe plays in the tuning in use (cents from a'), and the
   tuning's period (the octave; the tritave of Bohlen-Pierce; a Scala file's last degree). A pipe that plays
   several notes (a step tuning, a Scala file) is placed by the one nearest its own pitch. */
struct PipePitches
{
    std::array<double, kNumKeys> cents{};
    double period = 1200.0;
};

/** the keys' own pitches (every pipe plays its own key: the temperaments) */
inline PipePitches pipePitchesOf(const KeyTuning &kt)
{
    PipePitches pp;
    pp.period = kt.temperament == 17 || kt.temperament == kJustBohlenPierce ? 1200.0 * std::log2(3.0) : 1200.0;
    for (int k = 0; k < kNumKeys; ++k)
        pp.cents[(size_t)k] = 1200.0 * std::log2(keyboardTuningHz(kt, kPhysKeys[(size_t)k]) / kA4);
    return pp;
}

/** "Erzeuger-Gitter": the period-generator lattice of any scale. The generator is the interval of the
   scale that reaches all of its pitch classes in the shortest chain (n generators, folded into the period);
   when several do equally well (in an equal tuning the fifth and the semitone both reach all twelve), the
   one nearest a simple just interval wins (3/2, 5/4, 7/4, 6/5; for a tritave 9/7, 5/3, 7/5, 7/3). In
   1/4-comma meantone the twelve keys become one chain of fifths, Eb ... G#; in Pythagorean tuning too; a
   well-temperament (Werckmeister III) gets the chain of its mean fifth, 700 ct. n = the place in the chain (C = 0 when there is a C),
   reg = the period the pipe sits in (from c'). */
struct LatticePlace
{
    int n = 0, reg = 0;
};
/** what the chain search found (for the places of notes between the pipes) */
struct LatticeInfo
{
    double gen = 701.955, base = 0.0, tol = 5.0;
    int n = 12;
};
inline double foldCents(double c, double P) noexcept
{
    const double x = std::fmod(c, P);
    return x < 0.0 ? x + P : x;
}
inline double centsApart(double a, double b, double P) noexcept
{
    const double d = foldCents(a - b, P);
    return std::min(d, P - d);
}
/** the place of pitch class pc (cents above c', folded) in the chain of generator g from base: the shortest
   chain that reaches it within tol, or (none does) the nearest; cost = |n|, plus 1000 when it misses */
inline int latticeChain(double g, double base, double tol, int N, double P, double pc, double &cost) noexcept
{
    int bestN = 0;
    double bc = 1.0e18;
    for (int n = -N; n <= N; ++n)
    {
        const double e = centsApart(base + (double)n * g, pc, P);
        const double c = (e <= tol ? 0.0 : 1000.0 + e) + std::abs(n);
        if (c < bc)
        {
            bc = c;
            bestN = n;
        }
    }
    cost = bc;
    return bestN;
}
inline std::array<LatticePlace, kNumKeys> latticePlaces(const PipePitches &pp, double *generatorOut = nullptr,
                                                        LatticeInfo *infoOut = nullptr)
{
    static std::mutex m;
    static PipePitches lastIn;
    static std::array<LatticePlace, kNumKeys> lastOut{};
    static LatticeInfo lastInfo;
    static bool have = false;
    std::lock_guard<std::mutex> lock(m);
    if (have && lastIn.cents == pp.cents && lastIn.period == pp.period)
    {
        if (generatorOut != nullptr)
            *generatorOut = lastInfo.gen;
        if (infoOut != nullptr)
            *infoOut = lastInfo;
        return lastOut;
    }
    const double P = pp.period > 1.0 ? pp.period : 1200.0;
    const double origin = pp.cents[(size_t)keyIndexForMidi(60)]; // c' as tuned
    std::vector<double> pcs;
    for (int k = 0; k < kNumKeys; ++k)
    {
        const double c = foldCents(pp.cents[(size_t)k] - origin, P);
        bool dup = false;
        for (double q : pcs)
            dup = dup || centsApart(q, c, P) < 1.0;
        if (!dup)
            pcs.push_back(c);
    }
    std::sort(pcs.begin(), pcs.end());
    double minGap = P;
    for (size_t i = 0; i < pcs.size(); ++i)
        minGap = std::min(minGap, centsApart(pcs[i], pcs[(i + 1) % pcs.size()], P) + (pcs.size() == 1 ? P : 0.0));
    const double tol = juce::jlimit(0.5, 15.0, minGap / 4.0);
    const int N = (int)pcs.size();
    double base = pcs.front(); // the pitch class nearest C: n = 0
    for (double q : pcs)
        if (centsApart(q, 0.0, P) < centsApart(base, 0.0, P))
            base = q;
    std::vector<double> cands;
    for (double a : pcs)
        for (double b : pcs)
        {
            const double g = foldCents(b - a, P);
            if (g < tol || g > P - tol)
                continue;
            bool dup = false;
            for (double c : cands)
                dup = dup || std::abs(c - g) < 0.5;
            if (!dup)
                cands.push_back(g);
        }
    // (and the steps of the equal division with as many notes: a closed well-temperament's mean fifth, 700 ct,
    // reaches all twelve, though none of its own fifths does)
    for (int k = 1; k < N; ++k)
        cands.push_back(P * (double)k / (double)N);
    const bool tritave = std::abs(P - 1200.0 * std::log2(3.0)) < 5.0;
    const std::vector<double> prefs = tritave ? std::vector<double>{435.084, 884.359, 582.512, 1466.871}
                                              : std::vector<double>{701.955, 386.314, 968.826, 315.641};
    double gen = cands.empty() ? 701.955 : cands.front(), bestCost = 1.0e18;
    for (double g : cands)
    {
        double cost = 0.0, c = 0.0;
        for (double pc : pcs)
        {
            latticeChain(g, base, tol, N, P, pc, c);
            cost += c;
        }
        double pref = 1.0e9;
        for (size_t i = 0; i < prefs.size(); ++i)
            pref = std::min(pref, centsApart(g, prefs[i], P) + 40.0 * (double)i);
        cost += 0.001 * pref;
        if (cost < bestCost)
        {
            bestCost = cost;
            gen = g;
        }
    }
    std::array<LatticePlace, kNumKeys> out{};
    for (int k = 0; k < kNumKeys; ++k)
    {
        double c = 0.0;
        out[(size_t)k].n = cands.empty() ? 0 : latticeChain(gen, base, tol, N, P, foldCents(pp.cents[(size_t)k] - origin, P), c);
        out[(size_t)k].reg = (int)std::floor((pp.cents[(size_t)k] - origin + 1.0) / P);
    }
    lastIn = pp;
    lastOut = out;
    lastInfo = {gen, base, tol, cands.empty() ? 0 : N};
    have = true;
    if (generatorOut != nullptr)
        *generatorOut = gen;
    if (infoOut != nullptr)
        *infoOut = lastInfo;
    return out;
}

/** "Helix" and "Erzeuger-Gitter" as a rule: the place of any pitch, for the pipes (generateLayout) and for every
   note that sounds on a borrowed pipe (the engine: a step tuning, a Scala file, the extended range). Plain data,
   no allocation: notePlace runs on the audio thread. type -1: no rule (the other forms - a note keeps the place of
   the pipe it borrows). */
/** a note's place relative to the pipe it borrows: added to the pipe's own place (before shaping and motion) */
struct PlaceOffset
{
    float az = 0.0f, el = 0.0f, dist = 1.0f;
};
inline Pos withOffset(Pos p, const PlaceOffset *o) noexcept
{
    if (o == nullptr)
        return p;
    p.az = wrapAz(p.az + o->az);
    p.el = juce::jlimit(-90.0f, 90.0f, p.el + o->el);
    p.dist = juce::jlimit(kMinDist, kMaxDist, p.dist * o->dist);
    return p;
}
struct NotePlaceRule
{
    int type = -1;
    int tag = -1; // (the processor: which tuning it was made for; the engine uses it only for that one)
    float center = 0.0f, elevation = 0.0f, distance = 6.0f, w = 1.0f, spread = 10.0f;
    double origin = 0.0, period = 1200.0, mid = 0.0; // c' as tuned, the period, the middle of the compass
    LatticeInfo chain;                               // Erzeuger-Gitter: the chain
    float step = 26.0f, nMid = 0.0f, rMid = 0.0f;
    std::array<float, kNumKeys> pipeCents{}; // the pitch each pipe's place stands for
};
inline Pos notePlace(const NotePlaceRule &r, double c) noexcept
{
    const double P = r.period;
    Pos p{r.center, r.elevation, r.distance};
    if (r.type == (int)Layout::Helix)
    {
        // once round per period, c' at the centre and the pitches to the right, rising by the spread per period
        double f = std::fmod((c - r.origin) / P + 0.5, 1.0);
        f = (f < 0.0 ? f + 1.0 : f) - 0.5;
        p.az = wrapAz(r.center - 360.0f * r.w * (float)f);
        p.el = juce::jlimit(-85.0f, 85.0f, r.elevation + r.spread * (float)((c - r.mid) / P));
        return p;
    }
    // the chain across, the periods one spread apart upwards
    double cost = 0.0;
    const int n = r.chain.n > 0 ? latticeChain(r.chain.gen, r.chain.base, r.chain.tol, r.chain.n, P,
                                               foldCents(c - r.origin, P), cost)
                                : 0;
    const int reg = (int)std::floor((c - r.origin + 1.0) / P);
    p.az = wrapAz(r.center - r.step * ((float)n - r.nMid));
    p.el = juce::jlimit(-85.0f, 85.0f, r.elevation + r.spread * ((float)reg - r.rMid));
    return p;
}
inline NotePlaceRule notePlaceRule(const LayoutSettings &s, const PipePitches &pp)
{
    NotePlaceRule r;
    if ((Layout)s.type != Layout::Helix && (Layout)s.type != Layout::Lattice)
        return r;
    r.type = s.type;
    r.center = s.center;
    r.elevation = s.elevation;
    r.distance = s.distance;
    r.spread = s.spread;
    r.w = s.width / 120.0f; // (120 = once round: width and spread scale the shape about the centre, so the
                            // arrangement's modulation moves it exactly)
    r.period = pp.period > 1.0 ? pp.period : 1200.0;
    r.origin = pp.cents[(size_t)keyIndexForMidi(60)]; // c' as tuned
    double lo = 1.0e9, hi = -1.0e9;
    for (int k = 0; k < kNumKeys; ++k)
    {
        lo = std::min(lo, pp.cents[(size_t)k]);
        hi = std::max(hi, pp.cents[(size_t)k]);
        r.pipeCents[(size_t)k] = (float)pp.cents[(size_t)k];
    }
    r.mid = 0.5 * (lo + hi);
    if ((Layout)s.type == Layout::Lattice)
    {
        const auto places = latticePlaces(pp, nullptr, &r.chain);
        int nLo = 1 << 20, nHi = -(1 << 20), rLo = 1 << 20, rHi = -(1 << 20);
        for (const auto &lp : places)
        {
            nLo = std::min(nLo, lp.n);
            nHi = std::max(nHi, lp.n);
            rLo = std::min(rLo, lp.reg);
            rHi = std::max(rHi, lp.reg);
        }
        // (26 degrees a step, as the Tonnetz' fifths; closer when the chain is long)
        r.step = juce::jmin(26.0f, 300.0f / (float)juce::jmax(1, nHi - nLo)) * r.w;
        r.nMid = 0.5f * (float)(nLo + nHi);
        r.rMid = 0.5f * (float)(rLo + rHi);
    }
    return r;
}

inline void generateLayout(const LayoutSettings &s, int stopIndex, std::array<Pos, kNumKeys> &out,
                           const KeyTuning *tuning = nullptr, double tuningStep = 0.0,
                           const PipePitches *pitches = nullptr)
{
    if ((Layout)s.type == Layout::Helix || (Layout)s.type == Layout::Lattice)
    {
        static const KeyTuning plain = makeKeyTuning(0);
        const PipePitches pp = pitches != nullptr ? *pitches : pipePitchesOf(tuning != nullptr ? *tuning : plain);
        const auto rule = notePlaceRule(s, pp);
        for (int k = 0; k < kNumKeys; ++k)
            out[(size_t)k] = notePlace(rule, pp.cents[(size_t)k]);
        return;
    }
    if ((Layout)s.type == Layout::Tonnetz)
    {
        // fifths to the right, thirds upwards (and a little to the right: the triangles of the
        // Tonnetz)
        static const KeyTuning plain = makeKeyTuning(0);
        float sf = 1.0f, st = 1.0f;
        const auto places = tonnetzPlaces(tuning != nullptr ? *tuning : plain, tuningStep, sf, st);
        const float scale = 26.0f * s.width / 120.0f;
        for (int k = 0; k < kNumKeys; ++k)
        {
            const auto &tp = places[(size_t)k];
            Pos p{s.center, s.elevation, s.distance};
            p.az = wrapAz(s.center - scale * sf * ((float)tp.a + 0.5f * (float)tp.b));
            p.el = juce::jlimit(-85.0f, 85.0f,
                                s.elevation + scale * st * (float)tp.b +
                                    3.0f * (float)(tp.octave - 4));
            p.dist = juce::jlimit(kMinDist, kMaxDist,
                                  s.distance * (1.25f - 0.12f * (float)(tp.octave - 3)));
            out[(size_t)k] = p;
        }
        return;
    }
    const auto byPitch = keysByPitch();
    XorShift rnd((uint32_t)(1234 + stopIndex * 977 + s.type * 31));
    const float half = s.width * 0.5f;

    // rank 0..1 by pitch for each key index
    std::array<float, kNumKeys> rank{};
    for (int i = 0; i < kNumKeys; ++i)
        rank[(size_t)byPitch[(size_t)i]] = (float)i / (float)(kNumKeys - 1);

    // "Gehaeuse": each side (C and C#) on its own, its pipes one after another by pitch, as far apart as
    // they are wide plus a gap - the wide bass pipes get room, the treble closes up, as in a case's front.
    // (Not the rank among all keys: the short octave lacks C# D# F# G#, which squeezed one side of the
    // bass and opened gaps on the other.) caseU: 0 = the middle, 1 = the outside.
    std::array<float, kNumKeys> caseU{};
    if ((Layout)s.type == Layout::Case)
        for (int side = 0; side < 2; ++side)
        {
            std::vector<int> keys;
            for (int i = 0; i < kNumKeys; ++i)
            {
                const int k = byPitch[(size_t)i];
                if ((kPhysKeys[(size_t)k] % 2 == 0) == (side == 0))
                    keys.push_back(k);
            }
            std::vector<float> d(keys.size());
            float meanD = 0.0f;
            for (size_t i = 0; i < keys.size(); ++i)
            {
                float len = 0.0f, rad = 0.0f;
                pipeSizeOf(stopIndex, keys[i], len, rad);
                d[i] = 2.0f * rad;
                meanD += d[i] / (float)keys.size();
            }
            std::vector<float> at(keys.size(), 0.0f);
            for (size_t i = 1; i < keys.size(); ++i)
                at[i] = at[i - 1] + 0.5f * (d[i - 1] + d[i]) + meanD;
            const float total = at.empty() ? 1.0f : juce::jmax(1.0e-6f, at.back());
            for (size_t i = 0; i < keys.size(); ++i)
                caseU[(size_t)keys[i]] = at[i] / total;
        }

    for (int k = 0; k < kNumKeys; ++k)
    {
        const float r = rank[(size_t)k];
        Pos p{s.center, s.elevation, s.distance};
        switch ((Layout)s.type)
        {
        case Layout::Case:
        {
            // C side / C# side as in an organ case: alternate semitones left/right,
            // bass in the middle, treble towards the outside
            const bool cSide = (kPhysKeys[(size_t)k] % 2) == 0;
            const float u = caseU[(size_t)k];
            p.az = s.center + (cSide ? 1.0f : -1.0f) * half * (0.06f + 0.94f * u);
            p.el = s.elevation + s.spread * (0.5f - u) * 0.5f;
            break;
        }
        case Layout::Pitch:
            p.az = s.center + half - r * s.width;
            p.el = s.elevation;
            break;
        case Layout::Scatter:
            p.az = s.center + rnd.bi() * half;
            p.el = s.elevation + rnd.bi() * s.spread;
            p.dist *= 1.0f + 0.45f * rnd.bi();
            break;
        case Layout::Ring:
            p.az = s.center + 360.0f * r;
            p.el = s.elevation;
            break;
        case Layout::Spiral:
            p.az = s.center + 720.0f * r;
            p.el = s.elevation - s.spread + 2.0f * s.spread * r;
            p.dist *= 1.5f - r;
            break;
        case Layout::Zone:
            p.az = s.center + rnd.bi() * half * 0.15f;
            p.el = s.elevation + rnd.bi() * s.spread * 0.3f;
            break;
        default:
            break;
        }
        p.az = wrapAz(p.az);
        p.el = juce::jlimit(-90.0f, 90.0f, p.el);
        p.dist = juce::jlimit(kMinDist, kMaxDist, p.dist);
        out[(size_t)k] = p;
    }
}

/** the layout every stop starts with */
inline LayoutSettings defaultLayout(int stopIndex)
{
    LayoutSettings s;
    s.type = 0;
    s.width = 110.0f + 8.0f * (float)stopIndex;
    s.center = 0.0f;
    s.elevation = 4.0f + 7.0f * (float)stopIndex;
    s.spread = 10.0f;
    s.distance = 5.0f + 0.5f * (float)stopIndex;
    if (stopIndex == kPraestant16)
    {
        s.width = 150.0f;
        s.elevation = 0.0f;
        s.distance = 7.0f;
    } // big pipes: low and wide
    return s;
}
} // namespace rysum
