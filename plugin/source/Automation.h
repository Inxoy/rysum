#pragma once

#include "Modulation.h"
#include <cmath>
#include <algorithm>
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <array>
#include <limits>
#include <vector>

namespace rysum
{
// ---------------------------------------------------------------------------
// Verlauf: automation over time. Every lane drives one plugin parameter along a curve of points.
// Time is counted in beats (quarter notes) everywhere: on the host's song position, or on the
// plugin's own clock (its own tempo, 60 = one beat per second).
// A lane takes the parameter over (like DAW automation); the modulation routings add on top.
// ---------------------------------------------------------------------------
constexpr int kMaxAutoLanes = 32; // (EngineParams::autoNoteBase has as many)

/** what a segment (from its point to the next) does */
enum AutoShape
{
    asCurve = 0, // straight or bent line to the next point
    asStep,      // holds the value until the next point
    asWave,      // the line plus a sine wave (rate: cycles per beat, depth: share of the range)
    asJitter,    // the line plus smooth random wandering (rate: changes per beat)
    asStairs,    // the line in stairs (rate: steps per beat)
    kNumAutoShapes
};

inline juce::StringArray autoShapeNames()
{
    return {"Kurve", "Stufe", "Welle", "Zittern", "Treppe"};
}

struct AutoPoint
{
    double t = 0.0;     // beats, lane time
    float v = 0.0f;     // normalised value 0..1
    float bend = 0.0f;  // -1..1: the curve sags (<0) or bulges (>0) towards the next point
    int shape = asCurve;
    float rate = 4.0f;  // waves / changes / steps per beat
    float depth = 0.2f; // share of the range (wave, jitter)
    // variation from pass to pass of a looping lane (each pass decides anew, the same every time
    // the same pass comes round: seeking and bouncing give the same result)
    float chance = 1.0f; // how likely the segment moves in a pass; else it holds its start value
    int every = 1;       // the segment moves only in every n-th pass (1 = every pass)
    float vary = 0.0f;   // the point's value wanders by up to this much (0..0.5) from pass to pass
    // a segment cut out of a longer one (AutoSection.h) goes on where that one was: beats of its wave or jitter that
    // lie before the point, and the dice it was drawn with (-1 = by its place in the lane)
    double phase = 0.0;
    int salt = -1;
};

/** a named place on the clock (beats) */
struct AutoMarker
{
    double beat = 0.0;
    juce::String name;
};

/** the lane that drives the own clock's tempo */
inline const char *const kAutoTempoId = "tempo";
constexpr double kAutoTempoMin = 20.0, kAutoTempoMax = 300.0;
inline double autoTempoBpm(float v) noexcept
{
    return kAutoTempoMin * std::pow(kAutoTempoMax / kAutoTempoMin, (double)juce::jlimit(0.0f, 1.0f, v));
}
inline float autoTempoNorm(double bpm) noexcept
{
    return (float)juce::jlimit(0.0, 1.0,
                               std::log(juce::jlimit(kAutoTempoMin, kAutoTempoMax, bpm) / kAutoTempoMin) /
                                   std::log(kAutoTempoMax / kAutoTempoMin));
}

struct AutoLane
{
    juce::String paramId;
    bool on = true;
    bool armed = false;    // record: moving the control while the clock runs writes points
    double length = 16.0;  // beats: the loop (and reverse) region [0, length)
    bool loop = false;     // the lane repeats its region
    float speed = 1.0f;    // time stretch: 2 = twice as fast, 0.5 = half
    bool reverse = false;  // the region read backwards
    double offset = 0.0;   // beats: where the lane starts on the clock
    std::vector<AutoPoint> pts; // sorted by t
    // a lane on a per-pipe target ("pipe:<t>"): the gesture spreads through the room from an
    // origin - every pipe hears it when the front reaches it (distance / speed later)
    bool spread = false;
    float ox = 0.0f, oy = 4.0f, oz = 0.0f; // origin, metres: x = right, y = front, z = up
    float waveSpeed = 4.0f;                // metres per beat
    bool inward = false;                   // the front runs from far away towards the origin
    int height = 0; // the editor: the lane's height in pixels, 0 = automatic (taller when chosen)
    bool solo = false;  // while any lane is solo, only solo lanes act
    uint32_t seed = 1;  // the dice of its variations ("neu würfeln" changes it)
    // "mit jedem Anschlag neu": the lane runs on a clock that starts at a key press instead of the
    // song position - a per-pipe lane for every key on its own (each note its own course: dynamic
    // crossfades per voice, vector synthesis), any other lane from the last key pressed. That clock
    // runs at the tempo whether the host plays or not.
    bool perNote = false;
    int stop = -1; // a per-pipe lane: only the pipes of this stop (-1 = all)
};

/** the whole automation of a project (message thread) */
struct AutoSet
{
    bool on = true;
    int clock = 0;         // 0 = host song position (own clock without a host), 1 = own clock
    double tempo = 60.0;   // own clock: beats per minute
    bool startOnKey = false; // own clock starts with the first key
    double viewStart = 0.0, viewLen = 32.0; // the editor's window (beats)
    double grid = 1.0;     // beats per grid step, 0 = off
    std::vector<AutoLane> lanes;
    std::vector<AutoMarker> markers; // sorted by beat
    // the own clock repeats a section: from cycleStart it runs to cycleEnd and back
    bool cycle = false;
    double cycleStart = 0.0, cycleEnd = 16.0;
    // recording: false = "touch", a lane is written while its control is held; true = "latch", from
    // the first touch on until the clock or the recording stops
    bool latch = false;
};

// ---------------------------------------------------------------------------
// evaluation: a pure function of the time (seeking, host loops and bounces give the same result)
// ---------------------------------------------------------------------------

/** clock time (beats) -> the lane's own time: offset, stretch, loop, reverse; 'pass' = which
    repeat of a looping lane it is (0 without a loop) */
inline double autoLocalTime(const AutoLane &l, double beats, int &pass) noexcept
{
    double tau = (beats - l.offset) * (double)l.speed;
    const double len = juce::jmax(1.0e-6, l.length);
    pass = 0;
    if (l.loop)
    {
        const double n = std::floor(tau / len);
        pass = (int)juce::jlimit(-1.0e6, 1.0e6, n);
        tau -= n * len;
        if (tau < 0.0)
            tau += len;
        if (tau >= len)
            tau -= len;
    }
    if (l.reverse)
        tau = len - juce::jlimit(0.0, len, tau);
    return tau;
}
inline double autoLocalTime(const AutoLane &l, double beats) noexcept
{
    int pass = 0;
    return autoLocalTime(l, beats, pass);
}

/** a number 0..1 that stays the same for the same lane, pass and point */
inline float autoDice(const AutoLane &l, int pass, int point, uint32_t salt) noexcept
{
    return hash01((uint32_t)pass * 2654435761u ^ (uint32_t)point * 40503u ^ l.seed * 97u ^ salt);
}

/** smooth value noise -1..1 (cosine between hashed steps) */
inline float autoNoise(double x, uint32_t seed) noexcept
{
    const double fl = std::floor(x);
    const auto i = (uint32_t)(int64_t)fl;
    const float a = hash01(i * 2654435761u + seed) * 2.0f - 1.0f,
                b = hash01((i + 1u) * 2654435761u + seed) * 2.0f - 1.0f;
    const float f = (float)(x - fl);
    const float s = 0.5f - 0.5f * std::cos(f * juce::MathConstants<float>::pi);
    return a + (b - a) * s;
}

/** the bent progress 0..1 of a curve segment */
inline float autoBend(float u, float bend) noexcept
{
    if (std::abs(bend) < 1.0e-4f)
        return u;
    const float e = std::pow(2.0f, -bend * 3.0f); // bend +1: x^(1/8) (fast first) .. -1: x^8
    return std::pow(juce::jlimit(0.0f, 1.0f, u), e);
}

/** value of a segment from point a to point b at lane time tau (a.t <= tau) */
inline float autoSegment(const AutoPoint &a, const AutoPoint *b, double tau, int segIndex) noexcept
{
    if (b == nullptr)
        return a.v;
    const double span = juce::jmax(1.0e-9, b->t - a.t);
    float u = (float)juce::jlimit(0.0, 1.0, (tau - a.t) / span);
    const double local = tau - a.t;
    switch (a.shape)
    {
    case asStep:
        return a.v;
    case asStairs:
    {
        const float n = juce::jmax(1.0f, std::round(a.rate * (float)span));
        u = std::floor(u * n) / juce::jmax(1.0f, n - 1.0f);
        u = juce::jmin(1.0f, u);
        return a.v + (b->v - a.v) * autoBend(u, a.bend);
    }
    case asWave:
    {
        const float line = a.v + (b->v - a.v) * autoBend(u, a.bend);
        return line + a.depth * 0.5f *
                          std::sin((float)(juce::MathConstants<double>::twoPi * a.rate * (local + a.phase)));
    }
    case asJitter:
    {
        const float line = a.v + (b->v - a.v) * autoBend(u, a.bend);
        return line + a.depth * 0.5f * autoNoise((local + a.phase) * a.rate, (uint32_t)(a.salt >= 0 ? a.salt : segIndex) * 977u + 13u);
    }
    default:
        return a.v + (b->v - a.v) * autoBend(u, a.bend);
    }
}

/** index of the last point at or before tau, -1 = before the first */
inline int autoFindSegment(const std::vector<AutoPoint> &pts, double tau) noexcept
{
    int lo = 0, hi = (int)pts.size() - 1, found = -1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (pts[(size_t)mid].t <= tau)
        {
            found = mid;
            lo = mid + 1;
        }
        else
            hi = mid - 1;
    }
    return found;
}

/** a point's value in a pass (its "Streuung" wanders it), pass < 0: as drawn */
inline float autoPointValue(const AutoLane &l, int i, int pass) noexcept
{
    const auto &p = l.pts[(size_t)i];
    if (pass < -999999 || p.vary <= 0.0f)
        return p.v;
    return juce::jlimit(0.0f, 1.0f, p.v + p.vary * (2.0f * autoDice(l, pass, p.salt >= 0 ? p.salt : i, 0x51a7u) - 1.0f));
}

/** does the segment from point i move in this pass (its chance, every n-th pass)? */
inline bool autoSegmentMoves(const AutoLane &l, int i, int pass) noexcept
{
    const auto &p = l.pts[(size_t)i];
    if (p.every > 1)
    {
        const int m = ((pass % p.every) + p.every) % p.every;
        if (m != p.every - 1)
            return false;
    }
    return p.chance >= 1.0f || autoDice(l, pass, p.salt >= 0 ? p.salt : i, 0xc4a2u) < p.chance;
}

constexpr int kAutoNoPass = -1000000; // "as drawn": no variation

/** the lane's value 0..1 at its own time tau in a pass (kAutoNoPass: as drawn, without
    variation); NaN if it has no points */
inline float autoValueAtLocal(const AutoLane &l, double tau, int pass = kAutoNoPass) noexcept
{
    if (l.pts.empty())
        return std::numeric_limits<float>::quiet_NaN();
    const int i = autoFindSegment(l.pts, tau);
    if (i < 0)
        return pass == kAutoNoPass ? l.pts.front().v : autoPointValue(l, 0, pass);
    const auto *next = i + 1 < (int)l.pts.size() ? &l.pts[(size_t)i + 1] : nullptr;
    if (pass == kAutoNoPass)
        return juce::jlimit(0.0f, 1.0f, autoSegment(l.pts[(size_t)i], next, tau, i));
    // the variations of this pass
    AutoPoint a = l.pts[(size_t)i];
    a.v = autoPointValue(l, i, pass);
    if (next == nullptr)
        return a.v;
    if (!autoSegmentMoves(l, i, pass))
        return a.v; // this time it holds
    AutoPoint b = *next;
    b.v = autoPointValue(l, i + 1, pass);
    return juce::jlimit(0.0f, 1.0f, autoSegment(a, &b, tau, i));
}

/** quantise to a parameter with steps (switches, choices); steps < 2 = continuous */
inline float autoQuantise(float v, int steps) noexcept
{
    if (steps < 2)
        return v;
    const float n = (float)(steps - 1);
    return std::round(v * n) / n;
}

/** the lane's value at the clock time (beats) */
inline float autoValue(const AutoLane &l, double beats, int steps = 0) noexcept
{
    int pass = 0;
    const double tau = autoLocalTime(l, beats, pass);
    const float v = autoValueAtLocal(l, tau, pass);
    return std::isnan(v) ? v : autoQuantise(v, steps);
}

// ---------------------------------------------------------------------------
// lanes that are not parameters: per-pipe targets ("pipe:<t>", spreading through the room) and
// timed paths ("path:<stop>", the position along a stop's drawn path, 0..1)
// ---------------------------------------------------------------------------
inline juce::String autoPathLaneId(int stop)
{
    return "path:" + juce::String(stop);
}
/** the per-pipe target of a lane, -1 = not a per-pipe lane */
inline int autoPipeTarget(const juce::String &id)
{
    if (!id.startsWith("pipe:"))
        return -1;
    const int t = id.fromFirstOccurrenceOf(":", false, false).getIntValue();
    return t >= 0 && t < kNumPipeTargets ? t : -1;
}
/** the stop of a timed path lane, -1 = not a path lane */
inline int autoPathStop(const juce::String &id)
{
    if (!id.startsWith("path:"))
        return -1;
    const int s = id.fromFirstOccurrenceOf(":", false, false).getIntValue();
    return s >= 0 && s < kNumStops ? s : -1;
}
/** a per-pipe lane's value 0..1 as the offset it gives its target (0.5 = none, at full range
    like a routing at 100 %) */
inline float autoPipeOffset(float v) noexcept
{
    return 2.0f * v - 1.0f;
}

/** where a direction + distance is in metres (x = right, y = front, z = up), as the engine
    counts it */
inline void autoPosToXyz(float azDeg, float elDeg, float dist, float &x, float &y, float &z) noexcept
{
    const float a = juce::degreesToRadians(azDeg), e = juce::degreesToRadians(elDeg);
    x = -std::sin(a) * std::cos(e) * dist;
    y = std::cos(a) * std::cos(e) * dist;
    z = std::sin(e) * dist;
}

/** the radius an inward front starts from (metres) */
constexpr float kAutoInwardRadius = 25.0f;

/** the clock time (beats) a pipe at x, y, z hears of a spreading lane at clock time 'beats' */
inline double autoPipeTime(const AutoLane &l, double beats, float x, float y, float z) noexcept
{
    if (!l.spread)
        return beats;
    const float dx = x - l.ox, dy = y - l.oy, dz = z - l.oz;
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    const float run = l.inward ? juce::jmax(0.0f, kAutoInwardRadius - d) : d;
    return beats - (double)(run / juce::jmax(0.05f, l.waveSpeed));
}

/** "mit jedem Anschlag neu" on an ordinary control: the controls of a stop that have a per-pipe target (its level,
    wind, the pipe's sound, its grain cloud, how it radiates). The lane then acts on every pipe from its own key press
    instead of on the whole instrument: the pipe gets the difference between the curve and the control's value now,
    in the target's units (logRatio: octaves etc. of the ratio). Returns false for any other control. */
inline bool autoNoteMapping (const juce::String& id, int& target, int& stop, bool& logRatio, float& scale)
{
    int digits = 0;
    while (digits < id.length() && juce::CharacterFunctions::isDigit (id[id.length() - 1 - digits])) ++digits;
    if (digits == 0 || digits > 2) return false;
    stop = id.getLastCharacters (digits).getIntValue();
    if (stop < 0 || stop >= kNumStops) return false;
    const auto key = id.dropLastCharacters (digits);
    struct M { const char* key; int target; bool log; float scale; };
    static const M map[] {
        { "vol", tgtLevel, false, 36.0f },  { "swind", tgtWind, false, 1.0f },
        { "pipeAtt", tgtAttack, false, 1.0f }, { "pipeSharp", tgtAttSharp, false, 1.0f }, { "pipeIso", tgtAttIso, false, 1.0f },
        { "pipeRep", tgtAttRep, false, 1.0f }, { "pipePuff", tgtPuff, false, 1.0f }, { "pipeHiFreq", tgtHiFreq, true, 4.0f },
        { "pipeHiGain", tgtHiGain, false, 24.0f }, { "pipeHiShape", tgtHiShape, false, 1.0f },
        { "pipeWidth", tgtWidth, false, 1.0f }, { "pipeDirPat", tgtDirPat, false, 1.0f }, { "pipeFace", tgtFacing, false, 180.0f },
        { "pipeSpin", tgtSpin, false, 4.0f }, { "pipeCrack", tgtCrackle, false, 1.0f },
        { "cloudMix", tgtCloudMix, false, 1.0f }, { "cloudDens", tgtCloudDens, true, 3.0f }, { "cloudSpread", tgtCloudSpread, false, 180.0f },
        { "cloudSize", tgtCloudSize, true, 3.0f }, { "cloudScatter", tgtCloudScatter, false, 150.0f } };
    for (const auto& m : map)
        if (key == m.key) { target = m.target; logRatio = m.log; scale = m.scale; return true; }
    return false;
}

/** what the engine reads of the Verlauf (built on the message thread, immutable while the audio
    thread holds it) */
struct AutoEngineView
{
    struct PipeLane
    {
        const AutoLane *lane = nullptr;
        int target = 0;
    };
    std::array<PipeLane, kMaxAutoLanes> pipe{};
    int numPipe = 0;
    // lanes "mit jedem Anschlag neu" on ordinary controls (autoNoteMapping): per pipe, the curve at the pipe's own
    // time against the control's value now (the processor fills that in EngineParams::autoNoteBase, same order)
    struct NoteLane
    {
        const AutoLane *lane = nullptr;
        int target = 0, stop = 0, param = -1;
        bool logRatio = false;
        float scale = 1.0f;
        juce::NormalisableRange<float> range;
    };
    std::array<NoteLane, kMaxAutoLanes> note{};
    int numNote = 0;
    std::array<const AutoLane *, kNumStops> path{}; // timed path per stop, nullptr = none

    /** adds the per-pipe lanes to a pipe's modulation offsets; true if any acted. beats = the
        Verlauf's clock, noteBeats = the beats since this pipe's key was pressed (the clock of the
        lanes "mit jedem Anschlag neu") */
    bool addPipe(float *pm, double beats, float azDeg, float elDeg, float dist, int stop,
                 double noteBeats, const float *noteBase = nullptr) const noexcept
    {
        bool anyNote = false;
        if (noteBase != nullptr)
            for (int i = 0; i < numNote; ++i)
            {
                const auto &nl = note[(size_t)i];
                if (nl.stop != stop)
                    continue;
                const float v = autoValue(*nl.lane, noteBeats);
                if (std::isnan(v))
                    continue;
                const float real = nl.range.convertFrom0to1(juce::jlimit(0.0f, 1.0f, v)), base = noteBase[i];
                const float d = nl.logRatio ? std::log2(juce::jmax(1.0e-6f, real) / juce::jmax(1.0e-6f, base)) : real - base;
                pm[nl.target] += d / nl.scale;
                anyNote = true;
            }
        if (numPipe <= 0)
            return anyNote;
        float x = 0.0f, y = 0.0f, z = 0.0f;
        autoPosToXyz(azDeg, elDeg, dist, x, y, z);
        bool any = false;
        for (int i = 0; i < numPipe; ++i)
        {
            const auto &pl = pipe[(size_t)i];
            if (pl.lane->stop >= 0 && pl.lane->stop != stop)
                continue;
            const double t = pl.lane->perNote ? noteBeats : beats;
            const float v = autoValue(*pl.lane, autoPipeTime(*pl.lane, t, x, y, z));
            if (std::isnan(v))
                continue;
            pm[pl.target] += autoPipeOffset(v);
            any = true;
        }
        return any || anyNote;
    }
};

// ---------------------------------------------------------------------------
// editing helpers (message thread)
// ---------------------------------------------------------------------------
inline void autoSort(AutoLane &l)
{
    std::stable_sort(l.pts.begin(), l.pts.end(),
                     [](const AutoPoint &a, const AutoPoint &b) { return a.t < b.t; });
}

/** Ramer-Douglas-Peucker: keeps the points that matter for a drawn / recorded line.
    tolV = value tolerance (0..1), timeScale = how many value units one beat counts as */
inline std::vector<AutoPoint> autoThin(const std::vector<AutoPoint> &in, float tolV,
                                       double timeScale)
{
    if (in.size() <= 2)
        return in;
    std::vector<char> keep(in.size(), 0);
    keep.front() = keep.back() = 1;
    std::vector<std::pair<int, int>> stack{{0, (int)in.size() - 1}};
    while (!stack.empty())
    {
        auto [a, b] = stack.back();
        stack.pop_back();
        const double ax = in[(size_t)a].t * timeScale, ay = in[(size_t)a].v;
        const double bx = in[(size_t)b].t * timeScale, by = in[(size_t)b].v;
        const double dx = bx - ax, dy = by - ay, len = std::sqrt(dx * dx + dy * dy);
        double worst = -1.0;
        int wi = -1;
        for (int i = a + 1; i < b; ++i)
        {
            const double px = in[(size_t)i].t * timeScale - ax, py = in[(size_t)i].v - ay;
            const double d = len > 1.0e-12 ? std::abs(px * dy - py * dx) / len
                                            : std::sqrt(px * px + py * py);
            if (d > worst)
            {
                worst = d;
                wi = i;
            }
        }
        if (wi >= 0 && worst > tolV)
        {
            keep[(size_t)wi] = 1;
            stack.push_back({a, wi});
            stack.push_back({wi, b});
        }
    }
    std::vector<AutoPoint> out;
    for (size_t i = 0; i < in.size(); ++i)
        if (keep[i])
            out.push_back(in[i]);
    return out;
}

/** replaces the points of a lane in [t0, t1] by others (drawn or recorded); the value just
    outside the range stays where it was */
inline void autoReplaceRange(AutoLane &l, double t0, double t1, const std::vector<AutoPoint> &with)
{
    if (t1 < t0)
        std::swap(t0, t1);
    l.pts.erase(std::remove_if(l.pts.begin(), l.pts.end(),
                               [&](const AutoPoint &p) { return p.t >= t0 && p.t <= t1; }),
                l.pts.end());
    for (auto &p : with)
        l.pts.push_back(p);
    autoSort(l);
}

/** like autoReplaceRange, but the curve before t0 and after t1 stays as it was (what a hand did
    changes only what was under it): where the new points do not meet the old curve, a point holds
    the old one right beside them. After the last old point there is nothing to go back to: the new
    value stays. */
inline void autoReplaceKeeping(AutoLane &l, double t0, double t1, std::vector<AutoPoint> with)
{
    if (t1 < t0)
        std::swap(t0, t1);
    if (with.empty())
        return;
    constexpr double beside = 1.0e-3;
    constexpr float same = 0.01f;
    const auto old = l.pts;
    // the old curve at a time, without the texture (wave, jitter) on top of it
    auto lineAt = [&old](int i, double t)
    {
        auto a = old[(size_t)i];
        if (a.shape == asWave || a.shape == asJitter)
            a.shape = asCurve;
        return autoSegment(a, i + 1 < (int)old.size() ? &old[(size_t)i + 1] : nullptr, t, i);
    };
    std::vector<AutoPoint> extra;
    if (!old.empty())
    {
        const int i = autoFindSegment(old, t0 - 2.0 * beside);
        const float was = i < 0 ? old.front().v : lineAt(i, t0);
        // (a step holds by itself; a bent line cut short keeps its bend exactly)
        const bool holds = i >= 0 && old[(size_t)i].shape == asStep;
        if (!holds && std::abs(was - with.front().v) > same)
        {
            AutoPoint p;
            p.t = t0 - beside;
            p.v = was;
            p.shape = asStep;
            extra.push_back(p);
        }
        if (old.back().t > t1 + 2.0 * beside)
        {
            const int j = autoFindSegment(old, t1);
            AutoPoint p;
            float now = old.front().v;
            if (j >= 0)
            {
                p = old[(size_t)j];
                now = lineAt(j, t1);
                const auto &b = old[(size_t)j + 1];
                if (p.shape != asStep && std::abs(p.bend) > 1.0e-3f && std::abs(b.v - now) > 1.0e-4f)
                {
                    // the rest of a bent line: the bend that meets the old one half way
                    const float mid = (lineAt(j, 0.5 * (t1 + b.t)) - now) / (b.v - now);
                    if (mid > 1.0e-6f && mid < 1.0f - 1.0e-6f)
                        p.bend = juce::jlimit(-1.0f, 1.0f, -std::log2(std::log(mid) / std::log(0.5f)) / 3.0f);
                }
                p.vary = 0.0f;
            }
            if (std::abs(now - with.back().v) <= same)
            {
                // it meets the old curve: its last point goes on in the old one's shape
                const float v = with.back().v;
                const double t = with.back().t;
                with.back() = p;
                with.back().v = v;
                with.back().t = t;
            }
            else
            {
                p.t = t1 + beside;
                p.v = now;
                extra.push_back(p);
            }
        }
    }
    autoReplaceRange(l, t0 - beside, t1 + beside, with);
    l.pts.insert(l.pts.end(), extra.begin(), extra.end());
    autoSort(l);
}

/** a clock time as bar.beat (4/4, both from 1): "5" for a whole bar, "5.3", "5.3.50" between */
inline juce::String autoBarText(double beats)
{
    const double b = juce::jmax(0.0, beats);
    const int bar = (int)std::floor(b / 4.0 + 1.0e-9) + 1;
    const double inBar = juce::jmax(0.0, b - (bar - 1) * 4.0);
    const double beat = std::floor(inBar + 1.0e-9);
    const double frac = juce::jmax(0.0, inBar - beat);
    if (beat < 0.5 && frac < 1.0e-6)
        return juce::String(bar);
    juce::String t = juce::String(bar) + "." + juce::String((int)beat + 1);
    if (frac > 1.0e-6)
        t << "." << juce::String(juce::jmin(99, juce::roundToInt(frac * 100.0))).paddedLeft('0', 2);
    return t;
}
/** the other way: "5", "5.3", "5.3.50" (also "5 3 50") -> beats; negative: not a time */
inline double autoBarBeats(const juce::String &text)
{
    juce::StringArray f;
    f.addTokens(text.trim().replaceCharacter(',', '.'), ". ", "");
    f.removeEmptyStrings();
    if (f.isEmpty() || f.size() > 3 || !text.containsOnly("0123456789., ") || f[0].getIntValue() < 1)
        return -1.0;
    double b = (f[0].getIntValue() - 1) * 4.0;
    if (f.size() > 1)
        b += juce::jlimit(0, 3, f[1].getIntValue() - 1);
    if (f.size() > 2)
        b += juce::jlimit(0.0, 0.999, ("0." + f[2]).getDoubleValue());
    return b;
}

// ---------------------------------------------------------------------------
// saving (project state)
// ---------------------------------------------------------------------------
inline juce::ValueTree autoToTree(const AutoSet &s)
{
    juce::ValueTree t("VERLAUF");
    t.setProperty("motor", true, nullptr); // (its "wind" lanes are the motor's loudness, see autoFromTree)
    t.setProperty("on", s.on, nullptr);
    t.setProperty("clock", s.clock, nullptr);
    t.setProperty("tempo", s.tempo, nullptr);
    t.setProperty("startOnKey", s.startOnKey, nullptr);
    t.setProperty("viewStart", s.viewStart, nullptr);
    t.setProperty("viewLen", s.viewLen, nullptr);
    t.setProperty("grid", s.grid, nullptr);
    t.setProperty("cycle", s.cycle, nullptr);
    t.setProperty("cycleStart", s.cycleStart, nullptr);
    t.setProperty("cycleEnd", s.cycleEnd, nullptr);
    if (s.latch)
        t.setProperty("latch", true, nullptr);
    for (auto &m : s.markers)
    {
        juce::ValueTree mt("MARKER");
        mt.setProperty("beat", m.beat, nullptr);
        mt.setProperty("name", m.name, nullptr);
        t.appendChild(mt, nullptr);
    }
    for (auto &l : s.lanes)
    {
        juce::ValueTree lt("LANE");
        lt.setProperty("param", l.paramId, nullptr);
        lt.setProperty("on", l.on, nullptr);
        lt.setProperty("length", l.length, nullptr);
        lt.setProperty("loop", l.loop, nullptr);
        lt.setProperty("speed", l.speed, nullptr);
        lt.setProperty("reverse", l.reverse, nullptr);
        lt.setProperty("offset", l.offset, nullptr);
        lt.setProperty("spread", l.spread, nullptr);
        lt.setProperty("ox", l.ox, nullptr);
        lt.setProperty("oy", l.oy, nullptr);
        lt.setProperty("oz", l.oz, nullptr);
        lt.setProperty("waveSpeed", l.waveSpeed, nullptr);
        lt.setProperty("inward", l.inward, nullptr);
        if (l.height > 0)
            lt.setProperty("height", l.height, nullptr);
        if (l.solo)
            lt.setProperty("solo", true, nullptr);
        if (l.seed != 1u)
            lt.setProperty("seed", (int)l.seed, nullptr);
        if (l.perNote)
            lt.setProperty("perNote", true, nullptr);
        if (l.stop >= 0)
            lt.setProperty("stop", l.stop, nullptr);
        // points as text: t v bend shape rate depth [chance every vary [phase salt]]; ...
        juce::String pts;
        for (auto &p : l.pts)
        {
            pts << juce::String(p.t, 5) << ' ' << juce::String(p.v, 5) << ' '
                << juce::String(p.bend, 3) << ' ' << p.shape << ' ' << juce::String(p.rate, 3)
                << ' ' << juce::String(p.depth, 3);
            const bool cut = p.phase != 0.0 || p.salt >= 0;
            if (p.chance < 1.0f || p.every > 1 || p.vary > 0.0f || cut)
                pts << ' ' << juce::String(p.chance, 3) << ' ' << p.every << ' ' << juce::String(p.vary, 3);
            if (cut)
                pts << ' ' << juce::String(p.phase, 5) << ' ' << p.salt;
            pts << ';';
        }
        lt.setProperty("pts", pts, nullptr);
        t.appendChild(lt, nullptr);
    }
    return t;
}

inline AutoSet autoFromTree(const juce::ValueTree &t)
{
    AutoSet s;
    if (!t.isValid())
        return s;
    s.on = (bool)t.getProperty("on", true);
    s.clock = juce::jlimit(0, 1, (int)t.getProperty("clock", 0));
    s.tempo = juce::jlimit(10.0, 400.0, (double)t.getProperty("tempo", 60.0));
    s.startOnKey = (bool)t.getProperty("startOnKey", false);
    s.viewStart = juce::jmax(0.0, (double)t.getProperty("viewStart", 0.0));
    s.viewLen = juce::jlimit(1.0, 4096.0, (double)t.getProperty("viewLen", 32.0));
    s.grid = juce::jmax(0.0, (double)t.getProperty("grid", 1.0));
    s.cycle = (bool)t.getProperty("cycle", false);
    s.cycleStart = juce::jmax(0.0, (double)t.getProperty("cycleStart", 0.0));
    s.cycleEnd = juce::jmax(s.cycleStart + 0.25, (double)t.getProperty("cycleEnd", 16.0));
    s.latch = (bool)t.getProperty("latch", false);
    for (const auto &mt : t)
        if (mt.hasType("MARKER"))
            s.markers.push_back({juce::jmax(0.0, (double)mt.getProperty("beat", 0.0)), mt["name"].toString()});
    std::sort(s.markers.begin(), s.markers.end(),
              [](const AutoMarker &a, const AutoMarker &b) { return a.beat < b.beat; });
    for (const auto &lt : t)
    {
        if (!lt.hasType("LANE") || (int)s.lanes.size() >= kMaxAutoLanes)
            continue;
        AutoLane l;
        l.paramId = lt.getProperty("param").toString();
        l.on = (bool)lt.getProperty("on", true);
        l.length = juce::jlimit(0.25, 4096.0, (double)lt.getProperty("length", 16.0));
        l.loop = (bool)lt.getProperty("loop", false);
        l.speed = juce::jlimit(0.0625f, 16.0f, (float)(double)lt.getProperty("speed", 1.0));
        l.reverse = (bool)lt.getProperty("reverse", false);
        l.offset = (double)lt.getProperty("offset", 0.0);
        l.spread = (bool)lt.getProperty("spread", false);
        l.ox = (float)(double)lt.getProperty("ox", 0.0);
        l.oy = (float)(double)lt.getProperty("oy", 4.0);
        l.oz = (float)(double)lt.getProperty("oz", 0.0);
        l.waveSpeed = juce::jlimit(0.1f, 400.0f, (float)(double)lt.getProperty("waveSpeed", 4.0));
        l.inward = (bool)lt.getProperty("inward", false);
        l.height = juce::jlimit(0, 400, (int)lt.getProperty("height", 0));
        l.solo = (bool)lt.getProperty("solo", false);
        l.seed = (uint32_t)(int)lt.getProperty("seed", 1);
        l.perNote = (bool)lt.getProperty("perNote", false);
        l.stop = juce::jlimit(-1, kNumStops - 1, (int)lt.getProperty("stop", -1));
        juce::StringArray items;
        items.addTokens(lt.getProperty("pts").toString(), ";", "");
        for (auto &it : items)
        {
            juce::StringArray f;
            f.addTokens(it, " ", "");
            f.removeEmptyStrings();
            if (f.size() < 2)
                continue;
            AutoPoint p;
            p.t = f[0].getDoubleValue();
            p.v = juce::jlimit(0.0f, 1.0f, f[1].getFloatValue());
            if (f.size() >= 6)
            {
                p.bend = juce::jlimit(-1.0f, 1.0f, f[2].getFloatValue());
                p.shape = juce::jlimit(0, kNumAutoShapes - 1, f[3].getIntValue());
                p.rate = juce::jlimit(0.01f, 64.0f, f[4].getFloatValue());
                p.depth = juce::jlimit(0.0f, 1.0f, f[5].getFloatValue());
            }
            if (f.size() >= 9)
            {
                p.chance = juce::jlimit(0.0f, 1.0f, f[6].getFloatValue());
                p.every = juce::jlimit(1, 64, f[7].getIntValue());
                p.vary = juce::jlimit(0.0f, 0.5f, f[8].getFloatValue());
            }
            if (f.size() >= 11)
            {
                p.phase = f[9].getDoubleValue();
                p.salt = juce::jmax(-1, f[10].getIntValue());
            }
            l.pts.push_back(p);
        }
        autoSort(l);
        if (l.paramId == "wind" && !t.hasProperty("motor"))
        {
            // drawn when the knob was blower and gusts in one: the motor as loud as it was, and where the
            // curve went into the gusts, those as a lane of their own
            AutoLane gusts = l;
            gusts.paramId = "windUnruhe";
            bool any = false;
            for (size_t i = 0; i < l.pts.size(); ++i)
            {
                const float v = l.pts[i].v, top = juce::jmin(1.0f, v + l.pts[i].depth);
                l.pts[i].v = motorKnobFromOld(v);
                l.pts[i].depth = motorKnobFromOld(top) - l.pts[i].v;
                gusts.pts[i].v = windUnrestFromOld(v);
                gusts.pts[i].depth = windUnrestFromOld(top) - gusts.pts[i].v;
                any = any || v > 0.35f;
            }
            if (any && (int)s.lanes.size() + 1 < kMaxAutoLanes)
                s.lanes.push_back(std::move(gusts));
        }
        if (l.paramId.isNotEmpty())
            s.lanes.push_back(std::move(l));
    }
    return s;
}
} // namespace rysum
