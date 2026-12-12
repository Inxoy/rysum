#include "SampleLibrary.h"
#include "SampleArchive.h"

namespace rysum
{
static std::shared_ptr<const Sample> readMono(juce::AudioFormatManager &fm, const juce::File &f,
                                              int fadeAfter = -1)
{
    auto r = SampleArchive::openAudio(fm, f); // (on disk, or in the packed archive)
    if (r == nullptr || r->lengthInSamples <= 0 || r->lengthInSamples > (1 << 26))
        return nullptr;

    const int n = (int)r->lengthInSamples;
    const int ch = (int)juce::jmax(1u, r->numChannels);
    juce::AudioBuffer<float> buf(ch, n);
    r->read(&buf, 0, n, 0, true, ch > 1);

    auto s = std::make_shared<Sample>();
    s->sampleRate = r->sampleRate;
    s->data.resize((size_t)n);
    for (int i = 0; i < n; ++i)
    {
        float v = 0.0f;
        for (int c = 0; c < ch; ++c)
            v += buf.getSample(c, i);
        s->data[(size_t)i] = v / (float)ch;
    }
    // pipes: a soft fade over the last part of the tail (never before the recorded key release),
    // so the wind noise does not stop abruptly even with older samples
    if (fadeAfter >= 0 && fadeAfter < n - 32)
    {
        const int len = juce::jmin((int)(0.25 * r->sampleRate), (n - fadeAfter) / 2);
        for (int i = 0; i < len; ++i)
            s->data[(size_t)(n - len + i)] *=
                0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * (float)i / (float)len);
    }
    return s;
}

std::vector<NoiseSample> SampleLibrary::loadCustom(const juce::File &sampleFolder,
                                                   std::function<bool()> shouldExit)
{
    return loadCustomDir(customFolder(sampleFolder), std::move(shouldExit));
}

std::vector<NoiseSample> SampleLibrary::loadCustomDir(const juce::File &dir,
                                                      std::function<bool()> shouldExit)
{
    std::vector<NoiseSample> out;
    if (!dir.isDirectory())
        return out;
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    auto files = dir.findChildFiles(juce::File::findFiles, true, "*.wav;*.aif;*.aiff;*.flac;*.ogg");
    files.sort();
    for (auto &f : files)
    {
        if ((int)out.size() >= 64 || (shouldExit && shouldExit()))
            break;
        {
            std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(f));
            if (r == nullptr || r->sampleRate <= 0 ||
                (double)r->lengthInSamples / r->sampleRate > 20.0)
                continue;
        }
        auto src = readMono(fm, f);
        if (src == nullptr)
            continue;
        float peak = 0.0f;
        for (auto x : src->data)
            peak = juce::jmax(peak, std::abs(x));
        if (peak < 1.0e-5f)
            continue;
        // start at the first transient (so a sound lands exactly when the key is played), short
        // fade-in
        size_t first = 0;
        while (first < src->data.size() && std::abs(src->data[first]) < peak * 0.01f)
            ++first;
        first = first > 32 ? first - 32 : 0;
        auto s = std::make_shared<Sample>();
        s->sampleRate = src->sampleRate;
        s->data.assign(src->data.begin() + (std::ptrdiff_t)first, src->data.end());
        const float g = 0.5f / peak; // all own sounds at the same peak (-6 dBFS)
        for (size_t i = 0; i < s->data.size(); ++i)
            s->data[i] *= g * (i < 32 ? (float)i / 32.0f : 1.0f);
        const size_t fadeLen = juce::jmin((size_t)256, s->data.size() / 4);
        for (size_t i = 0; i < fadeLen; ++i)
            s->data[s->data.size() - 1 - i] *= (float)i / (float)fadeLen;
        NoiseSample ns;
        ns.sample = s;
        ns.kind = f.getFileNameWithoutExtension();
        ns.peakDb = -6.0f;
        out.push_back(ns);
    }
    return out;
}

/** The recorded clicks of one kind (key-down, key-up, other) vary by 50 dB: the cutting paired events by timing
    only, so some are the noise floor, some a late event. Those are dropped: a peak more than 18 dB under the kind's
    median, a crest (peak over RMS) under 15 dB (noise, no click), or the peak later than 150 ms (not the key's
    moment). The rest keep their own level within 6 dB of the median; louder or quieter ones are brought to that
    edge (NoiseSample::level). Returns how many were dropped. */
static int tidyClicks(std::vector<NoiseSample> &pool)
{
    struct Stat
    {
        float peakDb, crestDb, peakAt;
    };
    std::vector<Stat> st;
    std::vector<float> peaks;
    for (const auto &ns : pool)
    {
        const auto &d = ns.sample->data;
        float pk = 0.0f;
        size_t at = 0;
        double sum = 0.0;
        for (size_t i = 0; i < d.size(); ++i)
        {
            const float a = std::abs(d[i]);
            sum += (double)a * a;
            if (a > pk)
                pk = a, at = i;
        }
        const double rms = std::sqrt(sum / (double)juce::jmax<size_t>(1, d.size()));
        const float pkDb = 20.0f * std::log10(pk + 1.0e-9f);
        st.push_back({pkDb, pkDb - (float)(20.0 * std::log10(rms + 1.0e-12)),
                      (float)((double)at / juce::jmax(1.0, ns.sample->sampleRate))});
        peaks.push_back(pkDb);
    }
    if (pool.size() < 4)
        return 0;
    std::nth_element(peaks.begin(), peaks.begin() + (long)(peaks.size() / 2), peaks.end());
    const float med = peaks[peaks.size() / 2];
    std::vector<NoiseSample> kept;
    for (size_t i = 0; i < pool.size(); ++i)
    {
        const auto &s = st[i];
        if (s.peakDb < med - 18.0f || s.crestDb < 15.0f || s.peakAt > 0.15f)
            continue;
        auto ns = pool[i];
        ns.level = juce::Decibels::decibelsToGain(juce::jlimit(med - 6.0f, med + 6.0f, s.peakDb) - s.peakDb);
        kept.push_back(ns);
    }
    if (kept.size() < 4) // (too few left: keep them all as they were)
        return 0;
    const int dropped = (int)(pool.size() - kept.size());
    pool = std::move(kept);
    return dropped;
}

static bool isBadPipe(const Pipe &p)
{
    if (!p.valid)
        return true;
    for (auto &f : p.flags)
    {
        if (f.startsWith("short sustain"))
            return true;
        if (f.startsWith("unsteady"))
        {
            // "unsteady (5.0 dB)"
            const float db = f.fromFirstOccurrenceOf("(", false, false).getFloatValue();
            if (db > 4.0f)
                return true;
        }
    }
    return false;
}

juce::Array<juce::File> SampleLibrary::candidateFolders()
{
    juce::Array<juce::File> c;
    auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    // next to the plugin / app (VST3 bundles: <...>/Rysum.vst3/Contents/x86_64-win/Rysum.vst3)
    for (auto d = exe.getParentDirectory(); d.exists() && !d.isRoot(); d = d.getParentDirectory())
    {
        // (a working copy: the library as released, every pipe of a stop equally loud, before the recorded one)
        c.add(d.getChildFile("samples_declicked_loudnorm"));
        c.add(d.getChildFile("rysum-samples"));
        c.add(d.getChildFile("RysumSamples"));
        c.add(d.getChildFile("samples"));
        if (d.getFileName().endsWithIgnoreCase(".vst3"))
        {
            c.add(d.getParentDirectory().getChildFile("rysum-samples"));
            c.add(d.getParentDirectory().getChildFile("RysumSamples"));
            break;
        }
    }
    c.add(juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
              .getChildFile("Rysum")
              .getChildFile("rysum-samples"));
    c.add(juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
              .getChildFile("rysum-samples"));
    // Preserve existing installations using the earlier folder names.
    c.add(juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
              .getChildFile("Rysum")
              .getChildFile("samples"));
    c.add(juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
              .getChildFile("RysumSamples"));
#if JUCE_WINDOWS
    c.add(juce::File("D:\\RYSUM_plugin\\rysum_plugin\\samples_declicked_loudnorm"));
    c.add(juce::File("D:\\RYSUM_plugin\\rysum_plugin\\rysum-samples"));
    c.add(juce::File("D:\\RYSUM_plugin\\rysum_plugin\\samples"));
#endif
    return c;
}

/** the modal clicks as loud as the recorded ones of their kind (the medians of the peaks, after
    tidyClicks): switching the source changes the clicks, not their loudness */
static void matchLevel(std::vector<NoiseSample> &model, const std::vector<NoiseSample> &rec)
{
    auto median = [](const std::vector<NoiseSample> &pool)
    {
        std::vector<float> pk;
        for (const auto &ns : pool)
        {
            float m = 0.0f;
            for (auto v : ns.sample->data)
                m = juce::jmax(m, std::abs(v));
            pk.push_back(m * ns.level);
        }
        if (pk.empty())
            return 0.0f;
        std::nth_element(pk.begin(), pk.begin() + (long)(pk.size() / 2), pk.end());
        return pk[pk.size() / 2];
    };
    const float a = median(model), b = median(rec);
    if (a > 0.0f && b > 0.0f)
        for (auto &ns : model)
            ns.level *= b / a;
}

std::unique_ptr<SampleLibrary> SampleLibrary::load(const juce::File &folder, juce::String &error,
                                                   std::function<bool()> shouldExit)
{
    auto jsonFile = folder.getChildFile("rysum_samples.json");
    // (no folder, but the packed archive "<folder>.rysum": its files appear under the folder's name)
    if (!jsonFile.existsAsFile() && SampleArchive::archiveFor(folder).existsAsFile())
        SampleArchive::mount(folder, error);
    const auto packed = SampleArchive::find(jsonFile);
    if (!jsonFile.existsAsFile() && packed == nullptr)
    {
        error = "rysum_samples.json not found in " + folder.getFullPathName();
        return nullptr;
    }

    const juce::var root = packed != nullptr
                               ? juce::JSON::parse(juce::String::fromUTF8(static_cast<const char *>(packed->getData()),
                                                                          (int)packed->getSize()))
                               : juce::JSON::parse(jsonFile);
    if (!root.isObject())
    {
        error = "rysum_samples.json could not be read";
        return nullptr;
    }

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();

    auto lib = std::make_unique<SampleLibrary>();
    lib->folder = folder;

    for (int s = 0; s < kNumStops; ++s)
        for (int k = 0; k < kNumKeys; ++k)
            lib->pipes[(size_t)s][(size_t)k].midi = kPhysKeys[(size_t)k];

    if (auto *stops = root["stops"].getArray())
    {
        for (auto &st : *stops)
        {
            const int si = stopIndexForId(st["id"].toString());
            if (si < 0)
                continue;
            if (auto *pipes = st["pipes"].getArray())
            {
                for (auto &pv : *pipes)
                {
                    if (shouldExit && shouldExit())
                    {
                        error = "cancelled";
                        return nullptr;
                    }
                    const int ki = keyIndexForMidi((int)pv["key"]);
                    if (ki < 0)
                        continue;
                    auto &p = lib->pipes[(size_t)si][(size_t)ki];
                    p.file = pv["file"].toString();
                    p.sample = readMono(fm, folder.getChildFile(p.file),
                                        pv["release"].isVoid() ? 0 : (int)pv["release"]);
                    if (p.sample == nullptr)
                    {
                        lib->warnings.add("missing file " + p.file);
                        continue;
                    }

                    const int len = p.sample->size();
                    auto clampI = [len](const juce::var &v, int def)
                    {
                        return v.isVoid() || v.isUndefined() ? def
                                                             : juce::jlimit(0, len - 1, (int)v);
                    };
                    p.onset = clampI(pv["onset"], 0);
                    p.attackEnd = clampI(pv["attack_end"], p.onset);
                    p.release = clampI(pv["release"], len - 1);
                    p.loopStart = pv["loop_start"].isVoid() ? -1 : clampI(pv["loop_start"], -1);
                    p.loopEnd = pv["loop_end"].isVoid() ? -1 : clampI(pv["loop_end"], -1);
                    if (p.loopEnd > p.release)
                        p.loopEnd = p.release;
                    p.nativePitchRatio = 1.0;
                    const double calibratedHz = (double)pv["calibrated_hz"];
                    const double rankRatio = (double)st["footage_mult"];
                    if (std::isfinite(calibratedHz) && calibratedHz > 0.0 &&
                        std::isfinite(rankRatio) && rankRatio > 0.0)
                    {
                        const double ratio = meantoneHz(p.midi) * rankRatio / calibratedHz;
                        if (std::isfinite(ratio) && ratio > 0.0)
                            p.calibrationRatio = ratio;
                    }
                    p.levelDb = (float)(double)pv["level_db"];
                    p.loopNcc = pv["loop_ncc"].isVoid() ? 0.0f : (float)(double)pv["loop_ncc"];
                    p.nominalHz = (double)pv["nominal_hz"];
                    p.measuredHz = pv["measured_hz"].isVoid() ? 0.0 : (double)pv["measured_hz"];
                    if (std::isfinite(rankRatio) && rankRatio > 0.0)
                        p.rawReferenceHz = std::isfinite(calibratedHz) && calibratedHz > 0.0
                                               ? calibratedHz : p.measuredHz;
                    p.hasCents = !pv["cents_vs_nominal"].isVoid();
                    p.cents = p.hasCents ? (double)pv["cents_vs_nominal"] : 0.0;
                    p.source = pv["source"].toString();
                    p.sourceTime = (double)pv["source_time"];
                    if (auto *m = pv["mono"].getDynamicObject())
                        p.monoMethod = m->getProperty("method").toString();
                    if (auto *fl = pv["flags"].getArray())
                        for (auto &f : *fl)
                        {
                            p.flags.add(f.toString());
                            if (f.toString().endsWith("takes"))
                                p.takes = f.toString().getIntValue();
                        }
                    p.valid = true;
                    ++lib->loadedPipes;
                }
            }
        }
    }

    // the hybrid model of the pipes (before the substitutes and the 16': they copy it along)
    lib->loadModel([&fm](const juce::File &f) { return readMono(fm, f); }, shouldExit);

    // replace missing / unusable pipes by the nearest good neighbour, pitch-shifted to
    // the meantone pitch of the missing key
    for (int s = 0; s < kNumStops; ++s)
    {
        auto &row = lib->pipes[(size_t)s];
        std::array<bool, kNumKeys> bad{};
        for (int k = 0; k < kNumKeys; ++k)
            bad[(size_t)k] = isBadPipe(row[(size_t)k]);

        for (int k = 0; k < kNumKeys; ++k)
        {
            if (!bad[(size_t)k])
                continue;
            const int midi = kPhysKeys[(size_t)k];
            int best = -1, bestDist = 1000;
            for (int j = 0; j < kNumKeys; ++j)
            {
                if (bad[(size_t)j])
                    continue;
                const int d = std::abs(kPhysKeys[(size_t)j] - midi);
                // prefer the neighbour above (shifting down sounds more natural) on ties
                if (d < bestDist || (d == bestDist && kPhysKeys[(size_t)j] > midi))
                {
                    bestDist = d;
                    best = j;
                }
            }
            if (best < 0 || bestDist > 3)
                continue;
            auto src = row[(size_t)best]; // copy of the source pipe
            auto &dst = row[(size_t)k];
            const auto keepFlags = dst.flags;
            const auto keepFile = dst.file;
            const bool hadOwn = dst.valid;
            dst = src;
            dst.midi = midi;
            dst.nativePitchRatio =
                src.nativePitchRatio * meantoneHz(midi) / meantoneHz(kPhysKeys[(size_t)best]);
            dst.substituted = true;
            dst.substituteFrom = best;
            dst.flags = keepFlags;
            dst.flags.add("replaced by " + helmholtzName(kPhysKeys[(size_t)best]) +
                          (hadOwn ? " (own sample unusable)" : " (no sample)"));
            dst.file = keepFile.isNotEmpty() ? keepFile : src.file;
            dst.hasCents = false;
            ++lib->substitutedPipes;
        }
    }

    // Praestant 16': the Praestant 8' pipes an octave lower (played at half speed)
    for (int k = 0; k < kNumKeys; ++k)
    {
        auto &dst = lib->pipes[(size_t)kPraestant16][(size_t)k];
        const auto &src = lib->pipes[0][(size_t)k];
        if (!src.valid)
            continue;
        dst = src;
        dst.nativePitchRatio = src.nativePitchRatio * 0.5;
        dst.midi = src.midi - 12;
        dst.nominalHz = src.nominalHz * 0.5;
        dst.measuredHz = src.measuredHz * 0.5;
        dst.flags.add("Praestant 8' eine Oktave tiefer");
    }

    // noise layer
    if (auto *noise = root["noise"].getDynamicObject())
    {
        auto readList = [&](const juce::var &arr, bool isClicks)
        {
            if (auto *a = arr.getArray())
                for (auto &e : *a)
                {
                    if (shouldExit && shouldExit())
                        return;
                    NoiseSample ns;
                    ns.sample = readMono(fm, folder.getChildFile(e["file"].toString()));
                    if (ns.sample == nullptr)
                        continue;
                    ns.kind = e["kind"].toString();
                    ns.peakDb = (float)(double)e["peak_db"];
                    {
                        float pk = 0.0f;
                        for (auto v : ns.sample->data)
                            pk = juce::jmax(pk, std::abs(v));
                        ns.norm = juce::jlimit(0.25f, 16.0f, 0.5f / juce::jmax(1.0e-6f, pk));
                    }
                    if (!isClicks)
                        lib->stopPulls.push_back(ns);
                    else if (ns.kind == "down")
                        lib->clicksDown.push_back(ns);
                    else if (ns.kind == "up")
                        lib->clicksUp.push_back(ns);
                    else
                        lib->clicksOther.push_back(ns);
                }
        };
        readList(noise->getProperty("clicks"), true);
        readList(noise->getProperty("stop_pulls"), false);
        tidyClicks(lib->clicksDown);
        tidyClicks(lib->clicksUp);
        tidyClicks(lib->clicksOther);
        tidyClicks(lib->modelClicksDown);
        tidyClicks(lib->modelClicksUp);
        tidyClicks(lib->modelClicksOther);
        matchLevel(lib->modelClicksDown, lib->clicksDown.empty() ? lib->clicksOther : lib->clicksDown);
        matchLevel(lib->modelClicksUp, lib->clicksUp.empty() ? lib->clicksOther : lib->clicksUp);
        matchLevel(lib->modelClicksOther, lib->clicksOther);
        if (auto *w = noise->getProperty("wind").getArray())
            for (auto &e : *w)
                if (auto s = readMono(fm, folder.getChildFile(e["file"].toString())))
                    lib->wind.push_back(s);
    }

    if (auto *irs = root["irs"].getArray())
        for (auto &e : *irs)
        {
            const auto f = folder.getChildFile(e["file"].toString());
            if (e["file"].toString().isNotEmpty() && SampleArchive::exists(f))
                lib->irs.push_back({e.hasProperty("name") ? e["name"].toString()
                                                          : f.getFileNameWithoutExtension(),
                                    f});
        }

    lib->custom = loadCustom(folder, shouldExit);

    if (lib->loadedPipes == 0)
    {
        error = "no pipe samples could be loaded from " + folder.getFullPathName();
        return nullptr;
    }
    return lib;
}
} // namespace rysum
