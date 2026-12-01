#pragma once

#include <juce_core/juce_core.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace rysum::hoer
{
/** "Hoerschule": training and testing the directions of an output (the logic; the page is
    HoerschuleView). Each trial plays a sound from a direction; the listener answers where it came from.

    Difficulty (adaptive in "Ueben"): level 0 = four directions (front, back, up, down), 1 = eight (six
    around, up, down), 2 = any direction. Level roving: every sound +-6 dB, so loudness is no cue.
    Everything is logged to Documents/Rysum/Hoerschule/<date>.csv, with the code (id and version) and the
    output, so learning can be followed over the days. */
enum Mode
{
    Show = 0, // Vorfuehren: the direction is shown while it plays, a slow tour
    Practice, // Ueben: feedback after each answer, adaptive
    Test,     // no feedback, any direction (before / after)
    Compare,  // the same test in Stereo, Transaural and Gelernter Raum, in random order
    Explore,  // Erkunden: a pipe sounds on and on, the listener moves it around (nothing is logged)
    kNumModes
};
inline const char *modeKey(int m) noexcept
{
    static const char *k[]{"vorfuehren", "ueben", "test", "vergleich", "erkunden"};
    return k[juce::jlimit(0, kNumModes - 1, m)];
}

struct Dir
{
    float az = 0.0f, el = 0.0f; // degrees, AmbiX (+az = left)
};
inline double angleBetween(Dir a, Dir b) noexcept
{
    auto v = [](Dir d)
    {
        const double A = juce::degreesToRadians((double)d.az), E = juce::degreesToRadians((double)d.el);
        return std::array<double, 3>{std::cos(E) * std::cos(A), std::cos(E) * std::sin(A), std::sin(E)};
    };
    const auto x = v(a), y = v(b);
    const double c = juce::jlimit(-1.0, 1.0, x[0] * y[0] + x[1] * y[1] + x[2] * y[2]);
    return juce::radiansToDegrees(std::acos(c));
}
/** a front / back confusion: the answer mirrored front to back (about the axis through the ears) is
    nearer the truth than the answer itself, and the answer is more than 45 degrees off; directions
    near the sides (within 20 degrees) or above / below (beyond 60 degrees) do not count */
inline bool frontBackConfusion(Dir truth, Dir answer) noexcept
{
    auto front = [](Dir d)
    { return std::cos(juce::degreesToRadians((double)d.el)) * std::cos(juce::degreesToRadians((double)d.az)); };
    if (std::abs(front(truth)) < std::sin(juce::degreesToRadians(20.0)) || std::abs(truth.el) > 60.0f)
        return false;
    const Dir mirrored{std::remainder(180.0f - answer.az, 360.0f), answer.el};
    return angleBetween(truth, answer) > 45.0 && angleBetween(truth, mirrored) < angleBetween(truth, answer);
}

/** the directions of a level (empty = any direction) */
inline std::vector<Dir> candidates(int level)
{
    if (level <= 0)
        return {{0, 0}, {180, 0}, {0, 70}, {0, -45}};
    if (level == 1)
        return {{0, 0}, {60, 0}, {120, 0}, {180, 0}, {-120, 0}, {-60, 0}, {0, 70}, {0, -45}};
    return {};
}
/** the answer snapped to the level's nearest direction (any direction: as it is) */
inline Dir snap(int level, Dir answer)
{
    const auto c = candidates(level);
    if (c.empty())
        return answer;
    Dir best = c.front();
    for (const auto &d : c)
        if (angleBetween(d, answer) < angleBetween(best, answer))
            best = d;
    return best;
}
/** a direction for a trial: one of the level's, or any (azimuth even, elevation -45 .. 70 by area) */
inline Dir drawDirection(int level, juce::Random &rng)
{
    const auto c = candidates(level);
    if (!c.empty())
        return c[(size_t)rng.nextInt((int)c.size())];
    const double s0 = std::sin(juce::degreesToRadians(-45.0)), s1 = std::sin(juce::degreesToRadians(70.0));
    const double s = s0 + rng.nextDouble() * (s1 - s0);
    return {(float)(rng.nextDouble() * 360.0 - 180.0), (float)juce::radiansToDegrees(std::asin(s))};
}
/** a moving trial: from a start it travels an arc to its end (the answer); the way between is eased
    (slow - fast - slow). Azimuth 60..150 degrees either way, the height to another one in range. */
struct Path
{
    Dir from, to;
    double seconds = 2.4;
    Dir at(double t) const noexcept
    {
        const double u = juce::jlimit(0.0, 1.0, t / juce::jmax(1.0e-6, seconds));
        const double e = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * u);
        const float daz = std::remainder(to.az - from.az, 360.0f);
        return {std::remainder(from.az + (float)e * daz, 360.0f), from.el + (float)e * (to.el - from.el)};
    }
};
inline Path drawPath(int level, juce::Random &rng)
{
    Path p;
    p.to = drawDirection(level, rng);
    const float span = (float)(60.0 + rng.nextDouble() * 90.0) * (rng.nextBool() ? 1.0f : -1.0f);
    const double s0 = std::sin(juce::degreesToRadians(-30.0)), s1 = std::sin(juce::degreesToRadians(60.0));
    p.from = {std::remainder(p.to.az - span, 360.0f),
              (float)juce::radiansToDegrees(std::asin(s0 + rng.nextDouble() * (s1 - s0)))};
    return p;
}

/** the level roving: +-6 dB, even */
inline float drawRoving(juce::Random &rng)
{
    return (float)(rng.nextDouble() * 12.0 - 6.0);
}
/** right: the same direction of the level; any direction: within 30 degrees */
inline bool isRight(int level, Dir truth, Dir answer)
{
    if (level < 2)
        return angleBetween(truth, snap(level, answer)) < 1.0;
    return angleBetween(truth, answer) < 30.0;
}

/** one line of the log */
struct Trial
{
    juce::String time;      // ISO, local
    juce::String session;   // the session's start (yyyymmdd-hhmmss)
    int mode = Practice;
    juce::String design;    // the code's id with its version, e.g. "blauert-v1" (other outputs: "-")
    juce::String output;    // the output's name
    Dir truth, answer;
    double error = 0.0;     // degrees
    bool confusion = false; // front / back
    double reaction = 0.0;  // s from the start of the sound to the answer
    juce::String position;  // where the listener sat (typed in: "mitte", "1 m links", "Ecke")
    int level = 0;
    int stimulus = 0;       // 0 noise, 1 tone, 2 a real pipe
    float gainDb = 0.0f;    // the roving
    juce::String participant; // who listened (and whose own code it may be)
    bool moving = false;    // the sound travelled (truth = where it ended)
    Dir start;              // ... and where it started
};
inline juce::String csvHeader()
{
    return "time,session,mode,design,output,true_az,true_el,answer_az,answer_el,error_deg,front_back_confusion,"
           "reaction_s,position,level,stimulus,gain_db,participant,moving,start_az,start_el";
}
inline juce::String csvQuote(const juce::String &s)
{
    if (!s.containsAnyOf(",\"\n\r"))
        return s;
    return "\"" + s.replace("\"", "\"\"").removeCharacters("\r\n") + "\"";
}
inline juce::String toCsv(const Trial &t)
{
    auto f = [](double v, int d) { return juce::String(v, d); };
    return csvQuote(t.time) + "," + csvQuote(t.session) + "," + modeKey(t.mode) + "," + csvQuote(t.design) + "," +
           csvQuote(t.output) + "," + f(t.truth.az, 1) + "," + f(t.truth.el, 1) + "," + f(t.answer.az, 1) + "," +
           f(t.answer.el, 1) + "," + f(t.error, 1) + "," + (t.confusion ? "1" : "0") + "," + f(t.reaction, 2) +
           "," + csvQuote(t.position) + "," + juce::String(t.level) + "," + juce::String(t.stimulus) + "," +
           f(t.gainDb, 1) + "," + csvQuote(t.participant) + "," + (t.moving ? "1" : "0") + "," + f(t.start.az, 1) + "," +
           f(t.start.el, 1);
}
inline juce::StringArray splitCsv(const juce::String &line)
{
    juce::StringArray out;
    juce::String cur;
    bool q = false;
    for (int i = 0; i < line.length(); ++i)
    {
        const auto c = line[i];
        if (q)
        {
            if (c == '"' && i + 1 < line.length() && line[i + 1] == '"')
            {
                cur << '"';
                ++i;
            }
            else if (c == '"')
                q = false;
            else
                cur << juce::String::charToString(c);
        }
        else if (c == '"')
            q = true;
        else if (c == ',')
        {
            out.add(cur);
            cur.clear();
        }
        else
            cur << juce::String::charToString(c);
    }
    out.add(cur);
    return out;
}
inline bool fromCsv(const juce::String &line, Trial &t)
{
    const auto f = splitCsv(line.trimEnd());
    if (f.size() < 16 || f[0] == "time")
        return false;
    t.time = f[0];
    t.session = f[1];
    t.mode = Practice;
    for (int m = 0; m < kNumModes; ++m)
        if (f[2] == modeKey(m))
            t.mode = m;
    t.design = f[3];
    t.output = f[4];
    t.truth = {f[5].getFloatValue(), f[6].getFloatValue()};
    t.answer = {f[7].getFloatValue(), f[8].getFloatValue()};
    t.error = f[9].getDoubleValue();
    t.confusion = f[10].getIntValue() != 0;
    t.reaction = f[11].getDoubleValue();
    t.position = f[12];
    t.level = f[13].getIntValue();
    t.stimulus = f[14].getIntValue();
    t.gainDb = f[15].getFloatValue();
    if (f.size() >= 20) // (written since December 2026)
    {
        t.participant = f[16];
        t.moving = f[17].getIntValue() != 0;
        t.start = {f[18].getFloatValue(), f[19].getFloatValue()};
    }
    return true;
}
/** Documents/Rysum/Hoerschule */
inline juce::File logFolder()
{
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("Rysum")
        .getChildFile(juce::String::fromUTF8("H\xc3\xb6rschule"));
}
/** appends a trial to the day's file (with the header if the file is new) */
inline bool append(const juce::File &folder, const Trial &t)
{
    if (!folder.createDirectory())
        return false;
    const auto file = folder.getChildFile(t.time.substring(0, 10) + ".csv");
    juce::String text;
    if (!file.existsAsFile())
        text << csvHeader() << "\n";
    text << toCsv(t) << "\n";
    return file.appendText(text, false, false, "\n");
}
/** every logged trial in the folder, oldest first */
inline std::vector<Trial> readAll(const juce::File &folder)
{
    std::vector<Trial> out;
    auto files = folder.findChildFiles(juce::File::findFiles, false, "*.csv");
    std::sort(files.begin(), files.end(), [](const juce::File &a, const juce::File &b) { return a.getFileName() < b.getFileName(); });
    for (const auto &f : files)
    {
        juce::StringArray lines;
        lines.addLines(f.loadFileAsString());
        for (const auto &l : lines)
        {
            Trial t;
            if (fromCsv(l, t))
                out.push_back(t);
        }
    }
    return out;
}
/** per session (in order): the mean error, how many front / back confusions, the output */
struct SessionStat
{
    juce::String session, output, design;
    int mode = 0, n = 0, confusions = 0;
    double meanError = 0.0;
};
inline std::vector<SessionStat> sessions(const std::vector<Trial> &all, const juce::String &participant = {})
{
    std::vector<SessionStat> out;
    for (const auto &t : all)
    {
        if (t.mode == Show || t.mode == Explore)
            continue;
        if (participant.isNotEmpty() && !t.participant.equalsIgnoreCase(participant))
            continue;
        // (a comparison's outputs apart)
        SessionStat *s = nullptr;
        for (auto &x : out)
            if (x.session == t.session && x.output == t.output)
                s = &x;
        if (s == nullptr)
        {
            out.push_back({t.session, t.output, t.design, t.mode, 0, 0, 0.0});
            s = &out.back();
        }
        s->meanError += t.error;
        s->confusions += t.confusion ? 1 : 0;
        ++s->n;
    }
    for (auto &s : out)
        s.meanError /= juce::jmax(1, s.n);
    return out;
}
/** the results by participant, code and output (practice apart from tests): how many answers, the mean
    error, the share of front / back confusions, the last day */
struct Summary
{
    juce::String participant, design, output;
    bool practice = false;
    int n = 0, confusions = 0;
    double meanError = 0.0;
    juce::String last;
};
inline std::vector<Summary> summarise(const std::vector<Trial> &all)
{
    std::vector<Summary> out;
    for (const auto &t : all)
    {
        if (t.mode == Show || t.mode == Explore)
            continue;
        const bool pr = t.mode == Practice;
        Summary *s = nullptr;
        for (auto &x : out)
            if (x.participant == t.participant && x.design == t.design && x.output == t.output && x.practice == pr)
                s = &x;
        if (s == nullptr)
        {
            out.push_back({t.participant, t.design, t.output, pr, 0, 0, 0.0, {}});
            s = &out.back();
        }
        s->meanError += t.error;
        s->confusions += t.confusion ? 1 : 0;
        ++s->n;
        s->last = t.time.substring(0, 10);
    }
    for (auto &s : out)
        s.meanError /= juce::jmax(1, s.n);
    return out;
}
/** Documents/Rysum/Hoerschule/Codes: each participant's own code (<name>.json) */
inline juce::File codeFolder()
{
    return logFolder().getChildFile("Codes");
}
inline juce::String safeName(const juce::String &n)
{
    auto s = n.trim().retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-");
    return s.isEmpty() ? juce::String("ohne Namen") : s;
}
} // namespace rysum::hoer
