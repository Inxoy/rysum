#pragma once

// Hexatone's tuning library in Rysum: the tunings of Marc Sabat's Hexatone (PLAINSOUND, GPL-3.0,
// https://github.com/PLAINSOUND/hexatone), converted by plugin/tools/hexatone/convert_presets.py into
// resources/hexatone_tunings.json. A tuning loads as a Scala scale with a linear keyboard mapping (degree
// 0 on MIDI 60, the reference degree at Hexatone's fundamental), together with its layout, colours and
// note names for the Hex-Tastatur. Tunings Rysum already has built in are left out of the menu.

#include "Common.h"
#include "RysumBinaryData.h"
#include "Scala.h"

#include <vector>

namespace rysum::hex
{
struct Preset
{
    juce::String category, name, description, file;
    juce::StringArray scale; // degrees 1..N as Scala lines (the last one is the period)
    double fundamental = 440.0;
    int ref = 0, center = 0, rSteps = 2, drSteps = 1;
    juce::StringArray names;       // degrees 0..N-1
    std::vector<uint32_t> colours; // degrees 0..N-1 (rrggbb)

    int size() const
    {
        return scale.size();
    }
    /** the scale as a .scl file */
    juce::String scl() const
    {
        juce::String t;
        t << "! " << file.fromLastOccurrenceOf("/", false, false).upToLastOccurrenceOf(".", false, false)
          << ".scl\n! from Hexatone (Marc Sabat / PLAINSOUND, GPL-3.0)\n"
          << name.replaceCharacters("\r\n", "  ") << "\n " << size() << "\n!\n";
        for (const auto &s : scale)
            t << " " << s << "\n";
        return t;
    }
    ScalaTuning tuning() const
    {
        ScalaTuning tu;
        juce::String err;
        if (!ScalaTuning::parseScl(scl(), tu, err))
            tu.cents.clear();
        return tu;
    }
    /** the frequency of degree 0: Hexatone's fundamental is the frequency of the reference degree */
    double degreeZeroHz() const
    {
        const auto tu = tuning();
        return tu.size() > 0 ? fundamental * std::exp2(-tu.degreeCents(ref) / 1200.0) : fundamental;
    }
    /** a linear keyboard mapping: degree 0 on MIDI 60 at degreeZeroHz */
    juce::String kbm() const
    {
        juce::String t;
        t << "! Hexatone: " << name.replaceCharacters("\r\n", "  ") << "\n"
          << "0\n0\n127\n60\n60\n"
          << juce::String(degreeZeroHz(), 9) << "\n" << size() << "\n";
        return t;
    }
};

inline std::vector<Preset> parsePresets(const juce::String &json)
{
    std::vector<Preset> out;
    const auto doc = juce::JSON::parse(json);
    if (const auto *arr = doc.getProperty("presets", {}).getArray())
        for (const auto &v : *arr)
        {
            Preset p;
            p.category = v.getProperty("category", {}).toString();
            p.name = v.getProperty("name", {}).toString();
            p.description = v.getProperty("description", {}).toString();
            p.file = v.getProperty("file", {}).toString();
            p.fundamental = (double)v.getProperty("fundamental", 440.0);
            p.ref = (int)v.getProperty("ref", 0);
            p.center = (int)v.getProperty("center", 0);
            p.rSteps = (int)v.getProperty("r", 2);
            p.drSteps = (int)v.getProperty("dr", 1);
            if (const auto *s = v.getProperty("scale", {}).getArray())
                for (const auto &x : *s)
                    p.scale.add(x.toString());
            if (const auto *s = v.getProperty("names", {}).getArray())
                for (const auto &x : *s)
                    p.names.add(x.toString());
            if (const auto *s = v.getProperty("colours", {}).getArray())
                for (const auto &x : *s)
                    p.colours.push_back((uint32_t)x.toString().getHexValue32() & 0xffffffu);
            if (p.size() > 0)
                out.push_back(std::move(p));
        }
    return out;
}

/** every tuning of the bundled library */
inline const std::vector<Preset> &allPresets()
{
    static const std::vector<Preset> all =
        parsePresets(juce::String::fromUTF8(RysumData::hexatone_tunings_json, RysumData::hexatone_tunings_jsonSize));
    return all;
}

/** the entry of Rysum's tuning list that sounds the same as a preset (every degree within 0.1 cent,
    degree 0 on C for the twelve-note temperaments), -1 = none */
inline int sameAsBuiltIn(const Preset &p)
{
    const auto tu = p.tuning();
    const int n = tu.size();
    if (n == 0)
        return -1;
    auto close = [](double a, double b) { return std::abs(a - b) < 0.1; };
    const double period = tu.cents.back();
    if (n == 12 && close(period, 1200.0))
    {
        for (const int t : {kQuarterCommaMeantone, kFifthCommaMeantone, kThirdCommaMeantone, kTwoSeventhsCommaMeantone,
                            1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13})
        {
            const auto c = temperamentCents(t);
            bool same = true;
            for (int d = 1; d < 12 && same; ++d)
                same = close(tu.degreeCents(d), c[(size_t)d]);
            if (same)
                return t;
        }
        return -1;
    }
    // the step tunings (every MIDI note a step): equal steps, and the just Bohlen-Pierce scale
    bool equal = true;
    for (int d = 1; d <= n && equal; ++d)
        equal = close(tu.degreeCents(d), period * d / n);
    const double tritave = 1200.0 * std::log2(3.0);
    if (equal && close(period, 1200.0) && (n == 31 || n == 19 || n == 24))
        return n == 31 ? 14 : (n == 19 ? 15 : 16);
    if (equal && n == 13 && close(period, tritave))
        return 17;
    if (n == 13 && close(period, tritave))
    {
        bool same = true;
        for (int d = 1; d <= 13 && same; ++d)
            same = close(tu.degreeCents(d), *steppedTuningCents(kJustBohlenPierce, 69 + d));
        if (same)
            return kJustBohlenPierce;
    }
    return -1;
}

/** the tunings the menu offers: those Rysum does not have built in */
inline const std::vector<const Preset *> &libraryPresets()
{
    static const std::vector<const Preset *> lib = []
    {
        std::vector<const Preset *> l;
        // (left out too: Hexatone's scordatura templates without a period - a whole instrument retuned key
        // by key - which a Scala scale cannot hold)
        for (const auto &p : allPresets())
            if (p.tuning().size() == p.size() && sameAsBuiltIn(p) < 0)
                l.push_back(&p);
        return l;
    }();
    return lib;
}
} // namespace rysum::hex
