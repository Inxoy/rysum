#include "RecordExport.h"
#include "Binaural.h"
#include "PluginProcessor.h"
#include "Speakers.h"
#include <thread>

#if JUCE_WINDOWS
// clang-format off
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
// clang-format on
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace rysum
{
juce::AudioFormatReader *openWav(const juce::File &f)
{
    juce::WavAudioFormat wav;
    auto in = f.createInputStream();
    return in != nullptr ? wav.createReaderFor(in.release(), true) : nullptr;
}

juce::AudioChannelSet wavLayout(int n)
{
    return n == 1 ? juce::AudioChannelSet::mono() : n == 2 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::discreteChannels(n);
}

// ---------------------------------------------------------------------------
// another sample rate
// ---------------------------------------------------------------------------
RateReader::RateReader(juce::AudioFormatReader &r, double k) : reader(r), ratio(std::abs(k - 1.0) < 1.0e-9 ? 1.0 : k)
{
    if (ratio == 1.0)
        return;
    // (a little below the lower of the two Nyquist frequencies: the slope of the filter needs room)
    cut = 0.95f * (float)juce::jmin(1.0, 1.0 / ratio);
    half = (int)std::ceil((double)kZeros / cut);
    table.resize((size_t)(kZeros * kSteps + 2), 0.0f);
    auto bessel = [](double x)
    {
        double s = 1.0, t = 1.0;
        for (int i = 1; i < 40; ++i)
        {
            t *= (x / (2.0 * i)) * (x / (2.0 * i));
            s += t;
        }
        return s;
    };
    const double beta = 9.0, norm = bessel(beta); // (Kaiser: about -90 dB)
    for (int i = 0; i <= kZeros * kSteps; ++i)
    {
        const double x = (double)i / kSteps, w = x / kZeros;
        const double sinc = i == 0 ? 1.0 : std::sin(juce::MathConstants<double>::pi * x) / (juce::MathConstants<double>::pi * x);
        table[(size_t)i] = (float)(sinc * bessel(beta * std::sqrt(juce::jmax(0.0, 1.0 - w * w))) / norm);
    }
}

void RateReader::read(int64_t pos, int n, juce::AudioBuffer<float> &out)
{
    const int nc = out.getNumChannels();
    if (ratio == 1.0)
    {
        reader.read(&out, 0, n, pos, true, true);
        for (int c = (int)reader.numChannels; c < nc; ++c)
            out.clear(c, 0, n);
        return;
    }
    const int64_t first = (int64_t)std::floor((double)pos * ratio) - half;
    const int need = (int)((int64_t)std::ceil((double)(pos + n) * ratio) + half + 1 - first);
    in.setSize(nc, need, false, false, true);
    reader.read(&in, 0, need, first, true, true); // (outside the file: silence)
    for (int i = 0; i < n; ++i)
    {
        const double x = (double)(pos + i) * ratio;
        const int64_t c0 = (int64_t)std::floor(x);
        const float frac = (float)(x - (double)c0);
        const int at = (int)(c0 - first);
        // the weights once, for all channels
        float w[2 * 640];
        const int m = juce::jmin(2 * half, 1280);
        for (int j = 0; j < m; ++j)
        {
            const float d = std::abs((float)(j - half + 1) - frac) * cut * (float)kSteps;
            const int k = (int)d;
            w[j] = k >= kZeros * kSteps ? 0.0f : cut * (table[(size_t)k] + (d - (float)k) * (table[(size_t)k + 1] - table[(size_t)k]));
        }
        for (int c = 0; c < nc; ++c)
        {
            const float *s = in.getReadPointer(c, at - half + 1);
            float y = 0.0f;
            for (int j = 0; j < m; ++j)
                y += w[j] * s[j];
            out.setSample(c, i, y);
        }
    }
}

std::vector<std::pair<float, float>> stereoMatrix(RecFormat f, int n, const juce::String &json)
{
    std::vector<std::pair<float, float>> m((size_t)juce::jmax(1, n), {0.0f, 0.0f});
    if (n == 1)
        m[0] = {1.0f, 1.0f};
    else if (f == RecFormat::ambix)
    {
        m[0] = {0.7071f, 0.7071f}; // W, and Y: left - right
        m[1] = {0.7071f, -0.7071f};
    }
    else if (f == RecFormat::speakers)
    {
        SpeakerLayout l;
        juce::String err;
        const bool known = speakerLayoutFromJson(json, l, err);
        if (known)
            for (const auto &s : l.speakers)
                if (!s.imaginary && s.channel >= 1 && s.channel <= n)
                {
                    const float left = std::sin(juce::degreesToRadians(s.az)) * std::cos(juce::degreesToRadians(s.el));
                    m[(size_t)s.channel - 1] = {std::sqrt(0.5f * (1.0f + left)), std::sqrt(0.5f * (1.0f - left))};
                }
        if (!known)
            for (int c = 0; c < n; ++c)
                m[(size_t)c] = c % 2 == 0 ? std::pair<float, float>{1.0f, 0.0f} : std::pair<float, float>{0.0f, 1.0f};
    }
    else
    {
        m[0] = {1.0f, 0.0f};
        m[1] = {0.0f, 1.0f};
    }
    return m;
}

// ---------------------------------------------------------------------------
// MP3 through Media Foundation. Its libraries are asked for by name when they are needed: on a Windows without them
// ("N" editions) the plugin still loads, and only this is missing.
// ---------------------------------------------------------------------------
#if JUCE_WINDOWS
namespace
{
template <typename T> struct Com
{
    T *p = nullptr;
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    ~Com()
    {
        if (p != nullptr)
            p->Release();
    }
    T *operator->() const { return p; }
    T **operator&() { return &p; }
};

struct MfApi
{
    decltype(&::MFStartup) startup = nullptr;
    decltype(&::MFShutdown) shutdown = nullptr;
    decltype(&::MFCreateMediaType) mediaType = nullptr;
    decltype(&::MFCreateSample) sample = nullptr;
    decltype(&::MFCreateMemoryBuffer) memory = nullptr;
    decltype(&::MFTranscodeGetAudioOutputAvailableTypes) types = nullptr;
    decltype(&::MFCreateSinkWriterFromURL) sink = nullptr;
    bool ok = false;
    MfApi()
    {
        auto get = [](const wchar_t *dll, const char *name) -> void *
        {
            const HMODULE h = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            return h != nullptr ? reinterpret_cast<void *>(GetProcAddress(h, name)) : nullptr;
        };
        auto bind = [&](auto &f, const wchar_t *dll, const char *name) { f = reinterpret_cast<std::decay_t<decltype(f)>>(get(dll, name)); };
        bind(startup, L"mfplat.dll", "MFStartup");
        bind(shutdown, L"mfplat.dll", "MFShutdown");
        bind(mediaType, L"mfplat.dll", "MFCreateMediaType");
        bind(sample, L"mfplat.dll", "MFCreateSample");
        bind(memory, L"mfplat.dll", "MFCreateMemoryBuffer");
        bind(types, L"mf.dll", "MFTranscodeGetAudioOutputAvailableTypes");
        bind(sink, L"mfreadwrite.dll", "MFCreateSinkWriterFromURL");
        ok = startup != nullptr && shutdown != nullptr && mediaType != nullptr && sample != nullptr && memory != nullptr &&
             types != nullptr && sink != nullptr;
    }
    static MfApi &get()
    {
        static MfApi a;
        return a;
    }
};

/** Media Foundation on this thread, as long as it lives */
struct MfScope
{
    bool com = false, mf = false;
    MfScope()
    {
        const auto h = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        com = SUCCEEDED(h); // (already there in the other kind: usable all the same)
        if (MfApi::get().ok)
            mf = SUCCEEDED(MfApi::get().startup(MF_VERSION, MFSTARTUP_LITE));
    }
    ~MfScope()
    {
        if (mf)
            MfApi::get().shutdown();
        if (com)
            CoUninitialize();
    }
};

/** the encoder's output type for a rate, a bit rate and two channels */
bool mp3Type(double rate, int kbps, IMFMediaType **out)
{
    Com<IMFCollection> all;
    if (FAILED(MfApi::get().types(MFAudioFormat_MP3, MFT_ENUM_FLAG_ALL, nullptr, &all)) || all.p == nullptr)
        return false;
    DWORD n = 0;
    all->GetElementCount(&n);
    for (DWORD i = 0; i < n; ++i)
    {
        Com<IUnknown> u;
        Com<IMFMediaType> t;
        if (FAILED(all->GetElement(i, &u)) || u.p == nullptr || FAILED(u->QueryInterface(IID_IMFMediaType, reinterpret_cast<void **>(&t))))
            continue;
        UINT32 r = 0, c = 0, b = 0;
        t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &r);
        t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c);
        t->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &b);
        if (c == 2 && r == (UINT32)juce::roundToInt(rate) && (int)(b * 8 / 1000) == kbps)
        {
            *out = t.p;
            t.p->AddRef();
            return true;
        }
    }
    return false;
}

class Mp3Writer
{
  public:
    bool open(const juce::File &f, double sampleRate, int kbps)
    {
        rate = juce::roundToInt(sampleRate);
        auto &m = MfApi::get();
        if (!scope.mf)
            return false;
        Com<IMFMediaType> out, in;
        if (!mp3Type(sampleRate, kbps, &out))
            return false;
        if (FAILED(m.sink(f.getFullPathName().toWideCharPointer(), nullptr, nullptr, &sink)) || FAILED(sink->AddStream(out.p, &stream)))
            return false;
        if (FAILED(m.mediaType(&in)))
            return false;
        in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)rate);
        in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32)rate * 4);
        in->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        return SUCCEEDED(sink->SetInputMediaType(stream, in.p, nullptr)) && SUCCEEDED(sink->BeginWriting());
    }
    bool write(const int16_t *lr, int frames)
    {
        auto &m = MfApi::get();
        Com<IMFMediaBuffer> b;
        Com<IMFSample> s;
        const DWORD bytes = (DWORD)frames * 4;
        BYTE *d = nullptr;
        if (FAILED(m.memory(bytes, &b)) || FAILED(b->Lock(&d, nullptr, nullptr)))
            return false;
        std::memcpy(d, lr, bytes);
        b->Unlock();
        b->SetCurrentLength(bytes);
        if (FAILED(m.sample(&s)) || FAILED(s->AddBuffer(b.p)))
            return false;
        s->SetSampleTime(at * 10000000 / rate);
        s->SetSampleDuration((LONGLONG)frames * 10000000 / rate);
        at += frames;
        return SUCCEEDED(sink->WriteSample(stream, s.p));
    }
    bool close() { return SUCCEEDED(sink->Finalize()); }

  private:
    MfScope scope; // (first in, last out)
    Com<IMFSinkWriter> sink;
    DWORD stream = 0;
    int rate = 48000;
    LONGLONG at = 0;
};
} // namespace

bool mp3Available()
{
    static const bool there = []
    {
        // (on a thread of its own: COM on the message thread is the interface's kind)
        bool ok = false;
        std::thread t(
            [&ok]
            {
                MfScope s;
                Com<IMFMediaType> x;
                ok = s.mf && mp3Type(44100.0, 128, &x);
            });
        t.join();
        return ok;
    }();
    return there;
}
#else
bool mp3Available() { return false; }
#endif

// ---------------------------------------------------------------------------
// sound file -> WAV / MP3
// ---------------------------------------------------------------------------
bool convertSound(const ConvertJob &j, std::atomic<float> &progress, const std::atomic<bool> &cancel, juce::String &error, juce::String &note)
{
    const bool mp3 = j.spec.kind == ExportSpec::mp3;
    std::unique_ptr<juce::AudioFormatReader> rd(openWav(j.in));
    if (rd == nullptr)
    {
        error = tr("Die Tondatei der Aufnahme fehlt oder ist nicht lesbar.");
        return false;
    }
    const double inRate = rd->sampleRate;
    double rate = j.spec.rate > 0.0 ? j.spec.rate : inRate;
    if (mp3 && std::abs(rate - 44100.0) > 0.5 && std::abs(rate - 48000.0) > 0.5)
        rate = std::fmod(rate, 11025.0) < 0.5 ? 44100.0 : 48000.0; // (all the encoder has)
    const double ratio = inRate / rate;
    RateReader rr(*rd, ratio);
    const int64_t a = std::llround((double)juce::jlimit((int64_t)0, (int64_t)rd->lengthInSamples, j.from) / ratio);
    const int64_t b = std::llround((double)(j.to > 0 ? juce::jmin(j.to, (int64_t)rd->lengthInSamples) : (int64_t)rd->lengthInSamples) / ratio);
    if (b <= a)
    {
        error = tr("In diesem Teil ist kein Ton.");
        return false;
    }
    const int inCh = (int)rd->numChannels;
    const int outCh = mp3 || j.twoChannels ? 2 : inCh;
    const bool mix = outCh != inCh;

    // the mixdown for an MP3: an AmbiX scene through the headphone decoder, everything else by a matrix
    std::unique_ptr<BinauralDecoder> ears;
    std::vector<std::pair<float, float>> matrix;
    if (mix)
    {
        if (j.format == RecFormat::ambix && inCh >= 4)
        {
            int order = 1;
            while (order < 5 && (order + 2) * (order + 2) <= inCh)
                ++order;
            juce::String e;
            if (auto set = HrirSet::fabian(e))
                if (auto f = BinauralFilters::design(*set, order, rate, true, [&cancel] { return cancel.load(); }))
                    ears = std::make_unique<BinauralDecoder>(*f);
        }
        if (ears != nullptr)
            note = tr("Ambisonics als Kopfh\xc3\xb6rer-Mischung (binaural)");
        else
        {
            matrix = stereoMatrix(j.format, inCh, j.speakers);
            if (inCh > 2)
                note = juce::String(inCh) + tr(" Kan\xc3\xa4le auf Stereo gemischt");
        }
    }

    constexpr int kBlock = 4096;
    juce::AudioBuffer<float> in(inCh, kBlock), out(outCh, kBlock);
    const int edge = (int)(0.005 * rate);
    auto render = [&](int64_t at, int n)
    {
        rr.read(at, n, in);
        if (ears != nullptr)
            ears->process(in.getArrayOfWritePointers(), n, out.getWritePointer(0), out.getWritePointer(1), 0.0f);
        else if (mix)
        {
            out.clear();
            for (int c = 0; c < inCh; ++c)
            {
                out.addFrom(0, 0, in, c, 0, n, matrix[(size_t)c].first);
                out.addFrom(1, 0, in, c, 0, n, matrix[(size_t)c].second);
            }
        }
        else
            for (int c = 0; c < outCh; ++c)
                out.copyFrom(c, 0, in, c, 0, n);
        if (j.fadeIn && at < a + edge)
            out.applyGainRamp(0, juce::jmin(n, edge), 0.0f, 1.0f);
        if (j.fadeOut && at + n > b - edge)
            for (int i = 0; i < n; ++i)
                if (const int64_t left = b - 1 - (at + i); left < edge)
                    for (int c = 0; c < outCh; ++c)
                        out.getWritePointer(c)[i] *= juce::jlimit(0.0f, 1.0f, (float)left / (float)edge);
    };

    // the loudest sample first: for -1 dB, and so that nothing clips in a format that cannot go over 0 dB
    const bool canClip = mp3 || j.spec.bits != 32;
    float gain = 1.0f;
    const bool twoPasses = j.spec.normalise || canClip;
    if (twoPasses)
    {
        float peak = 0.0f;
        for (int64_t at = a; at < b; at += kBlock)
        {
            if (cancel.load())
                return false;
            const int n = (int)juce::jmin((int64_t)kBlock, b - at);
            render(at, n);
            peak = juce::jmax(peak, out.getMagnitude(0, n));
            progress = 0.4f * (float)((double)(at - a) / (double)(b - a));
        }
        if (ears != nullptr)
            ears->reset();
        if (j.spec.normalise && peak > 1.0e-6f)
            gain = juce::Decibels::decibelsToGain(-1.0f) / peak;
        else if (canClip && peak > 0.99f)
        {
            gain = 0.98f / peak;
            note << (note.isEmpty() ? "" : ", ") << tr("\xc3\xbc" "bersteuert: um ") << juce::String(-juce::Decibels::gainToDecibels(gain), 1)
                 << tr(" dB leiser geschrieben");
        }
    }

    juce::TemporaryFile tmp(j.out);
    juce::Random dice(1);
    auto dither = [&](float v)
    {
        // (triangular, one step wide: quiet tails fade into a little noise instead of breaking up)
        const float x = v * gain * 32767.0f + dice.nextFloat() - dice.nextFloat();
        return juce::jlimit(-32768, 32767, juce::roundToInt(x));
    };
    auto failed = [&]
    {
        error = tr("Die Datei l\xc3\xa4sst sich nicht schreiben: ") + j.out.getFullPathName();
        const auto left = j.out.getParentDirectory().getBytesFreeOnVolume();
        if (left > 0 && left < 10 * 1024 * 1024)
            error = tr("Der Datentr\xc3\xa4ger ist voll.");
        return false;
    };
    const float p0 = twoPasses ? 0.4f : 0.0f;
    if (mp3)
    {
#if JUCE_WINDOWS
        Mp3Writer w;
        // (Media Foundation goes by the name's end)
        const auto file = tmp.getFile();
        if (!w.open(file, rate, j.spec.kbps))
        {
            if (!mp3Available())
                error = tr("Dieses Windows hat keinen MP3-Encoder (Media Feature Pack fehlt). WAV geht immer.");
            else
                failed();
            return false;
        }
        std::vector<int16_t> lr((size_t)kBlock * 2);
        for (int64_t at = a; at < b; at += kBlock)
        {
            if (cancel.load())
                return false;
            const int n = (int)juce::jmin((int64_t)kBlock, b - at);
            render(at, n);
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < 2; ++c)
                    lr[(size_t)(2 * i + c)] = (int16_t)dither(out.getSample(c, i));
            if (!w.write(lr.data(), n))
                return failed();
            progress = p0 + (1.0f - p0) * (float)((double)(at - a) / (double)(b - a));
        }
        if (!w.close())
            return failed();
#else
        error = tr("MP3 gibt es nur unter Windows. WAV geht immer.");
        return false;
#endif
    }
    else
    {
        std::unique_ptr<juce::OutputStream> s = std::make_unique<juce::FileOutputStream>(tmp.getFile(), 1 << 18);
        if (static_cast<juce::FileOutputStream *>(s.get())->failedToOpen())
            return failed();
        juce::WavAudioFormat f;
        auto w = f.createWriterFor(s, juce::AudioFormatWriterOptions{}
                                          .withSampleRate(rate)
                                          .withChannelLayout(wavLayout(outCh))
                                          .withBitsPerSample(j.spec.bits)
                                          .withSampleFormat(j.spec.bits == 32 ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                                                              : juce::AudioFormatWriterOptions::SampleFormat::integral));
        if (w == nullptr)
            return failed();
        std::vector<std::vector<int>> ints((size_t)outCh, std::vector<int>((size_t)kBlock));
        std::vector<const int *> ptr((size_t)outCh + 1, nullptr);
        for (int64_t at = a; at < b; at += kBlock)
        {
            if (cancel.load())
                return false;
            const int n = (int)juce::jmin((int64_t)kBlock, b - at);
            render(at, n);
            bool ok;
            if (j.spec.bits == 16)
            {
                for (int c = 0; c < outCh; ++c)
                {
                    for (int i = 0; i < n; ++i)
                        ints[(size_t)c][(size_t)i] = (int)((unsigned)dither(out.getSample(c, i)) << 16);
                    ptr[(size_t)c] = ints[(size_t)c].data();
                }
                ok = w->write(const_cast<const int **>(ptr.data()), n);
            }
            else
            {
                if (gain != 1.0f)
                    out.applyGain(0, n, gain);
                ok = w->writeFromAudioSampleBuffer(out, 0, n);
            }
            if (!ok)
                return failed();
            progress = p0 + (1.0f - p0) * (float)((double)(at - a) / (double)(b - a));
        }
    }
    if (!tmp.overwriteTargetFileWithTemporary())
        return failed();
    progress = 1.0f;
    return true;
}

// ---------------------------------------------------------------------------
// MIDI file
// ---------------------------------------------------------------------------
bool writeMidiFile(const Recording &r, bool part, const juce::File &out, juce::String &error)
{
    constexpr double kPpq = 960.0;
    const double perTick = r.samplesPerBeat() / kPpq;
    juce::MidiFile f;
    f.setTicksPerQuarterNote((int)kPpq);
    {
        juce::MidiMessageSequence head;
        head.addEvent(juce::MidiMessage::textMetaEvent(3, r.name()), 0.0);
        head.addEvent(juce::MidiMessage::timeSignatureMetaEvent(r.beatsPerBar, 4), 0.0);
        head.addEvent(juce::MidiMessage::tempoMetaEvent(juce::roundToInt(60.0e6 / r.bpm)), 0.0);
        f.addTrack(head);
    }
    int notes = 0;
    for (const auto &t : r.tracks)
    {
        if (!t.on)
            continue;
        const auto ev = part && r.partChosen() ? cutEvents(t.ev, r.from, r.end()) : t.ev;
        juce::MidiMessageSequence s;
        s.addEvent(juce::MidiMessage::textMetaEvent(3, t.name), 0.0);
        for (const auto &e : ev)
        {
            auto m = e.m;
            m.setTimeStamp(std::round((double)e.t / perTick));
            s.addEvent(m);
            notes += m.isNoteOn() ? 1 : 0;
        }
        f.addTrack(s);
    }
    if (notes == 0)
    {
        error = tr("In diesem Teil sind keine Noten.");
        return false;
    }
    juce::TemporaryFile tmp(out);
    bool ok = false;
    {
        juce::FileOutputStream o(tmp.getFile());
        ok = o.openedOk() && f.writeTo(o, 1);
        o.flush();
        ok = ok && o.getStatus().wasOk();
    }
    if (!ok || !tmp.overwriteTargetFileWithTemporary())
    {
        error = tr("Die Datei l\xc3\xa4sst sich nicht schreiben: ") + out.getFullPathName();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// an export: the second organ (if the notes are played again), then the file
// ---------------------------------------------------------------------------
struct RecordExporter::Job : juce::Thread
{
    Job() : juce::Thread("Rysum Export", 16 * 1024 * 1024) {}
    ~Job() override
    {
        cancelled = true;
        stopThread(30000);
        organ.reset();
        temp.deleteFile();
    }
    ConvertJob conv;
    juce::File temp;
    std::unique_ptr<RysumProcessor> organ;
    std::vector<RecEvent> ev;
    int64_t length = 0;
    double rate = 48000.0, autoBeats = -1.0;
    static constexpr int kBlock = 512;

    enum Phase
    {
        warm = 0, // the thread: two seconds of nothing, the rooms glide to their size
        build,    // the timer: until everything the sound needs is made
        take,     // the thread: a second of nothing, it is taken over
        check,    // the timer: settled? else build again
        playing,
        writing,
        finished
    };
    std::atomic<int> phase{warm};
    std::atomic<float> playProgress{0.0f}, writeProgress{0.0f};
    std::atomic<bool> cancelled{false};
    bool ok = false;
    juce::String error, note;
    int ticks = 0, rounds = 0;

    void blocks(int n)
    {
        juce::AudioBuffer<float> b(juce::jmax(organ->getTotalNumInputChannels(), organ->getTotalNumOutputChannels()), kBlock);
        juce::MidiBuffer none;
        for (int i = 0; i < n && !cancelled.load(); ++i)
        {
            b.clear();
            none.clear();
            organ->processBlock(b, none);
        }
    }
    void run() override
    {
        if (organ != nullptr)
        {
            blocks((int)(2.0 * rate / kBlock));
            phase = build;
            while (phase.load() != playing)
            {
                if (cancelled.load())
                    return;
                if (phase.load() == take)
                {
                    blocks((int)(1.0 * rate / kBlock));
                    phase = check;
                }
                wait(20);
            }
            if (!play())
            {
                phase = finished;
                return;
            }
        }
        phase = writing;
        ok = convertSound(conv, writeProgress, cancelled, error, note);
        phase = finished;
    }
    bool play()
    {
        const int nch = conv.format == RecFormat::stereo || conv.format == RecFormat::binaural ? 2 : organ->getMainBusNumOutputChannels();
        std::unique_ptr<juce::OutputStream> s = std::make_unique<juce::FileOutputStream>(temp, 1 << 18);
        juce::WavAudioFormat f;
        auto w = static_cast<juce::FileOutputStream *>(s.get())->failedToOpen()
                     ? nullptr
                     : f.createWriterFor(s, juce::AudioFormatWriterOptions{}
                                                .withSampleRate(rate)
                                                .withChannelLayout(wavLayout(nch))
                                                .withBitsPerSample(32)
                                                .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (w == nullptr)
        {
            error = tr("Die Datei l\xc3\xa4sst sich nicht schreiben: ") + temp.getFullPathName();
            return false;
        }
        // to the last note's end, then until it has faded away: a second below -70 dB; a sound that never ends
        // (Freeze, held keys) is faded out after half a minute
        juce::AudioBuffer<float> b(juce::jmax(organ->getTotalNumInputChannels(), organ->getTotalNumOutputChannels()), kBlock);
        juce::MidiBuffer m, none;
        if (autoBeats >= 0.0)
        {
            organ->autoSeek(autoBeats);
            organ->autoPlay(true);
        }
        size_t i = 0;
        const int64_t most = length + (int64_t)(30.0 * rate), fade = (int64_t)(3.0 * rate);
        int64_t quiet = 0;
        for (int64_t at = 0; at < most; at += kBlock)
        {
            if (cancelled.load())
                return false;
            m.clear();
            for (; i < ev.size() && ev[i].t < at + kBlock; ++i)
                m.addEvent(ev[i].m, (int)juce::jmax((int64_t)0, ev[i].t - at));
            b.clear();
            none.clear();
            organ->playedMidi = &m;
            organ->processBlock(b, none);
            organ->playedMidi = nullptr;
            if (at + kBlock > most - fade)
                b.applyGainRamp(0, kBlock, juce::jlimit(0.0f, 1.0f, (float)(most - at) / (float)fade),
                                juce::jlimit(0.0f, 1.0f, (float)(most - at - kBlock) / (float)fade));
            juce::AudioBuffer<float> o(b.getArrayOfWritePointers(), nch, kBlock);
            if (!w->writeFromAudioSampleBuffer(o, 0, kBlock))
            {
                error = tr("Der Datentr\xc3\xa4ger ist voll.");
                return false;
            }
            if (at >= length)
            {
                quiet = o.getMagnitude(0, kBlock) < 3.2e-4f ? quiet + kBlock : 0;
                if (quiet > (int64_t)rate)
                    break;
            }
            playProgress = (float)juce::jmin(1.0, (double)at / (double)juce::jmax((int64_t)1, length + (int64_t)(2.0 * rate)));
        }
        return true;
    }
};

RecordExporter::RecordExporter(RysumProcessor &p) : proc(p) {}
RecordExporter::~RecordExporter() { stopTimer(); }

bool RecordExporter::start(const Recording &r, const ExportSpec &spec, const juce::File &out, juce::String &error)
{
    if (busy())
    {
        error = tr("Es wird schon exportiert.");
        return false;
    }
    if (!out.getParentDirectory().createDirectory())
    {
        error = tr("In diesen Ordner l\xc3\xa4sst sich nichts schreiben: ") + out.getParentDirectory().getFullPathName();
        return false;
    }
    const bool part = spec.part && r.partChosen();
    if (spec.kind == ExportSpec::midi)
    {
        if (!writeMidiFile(r, part, out, error))
            return false;
        if (done)
            done(true, tr("Exportiert: ") + out.getFullPathName());
        return true;
    }
    auto j = std::make_unique<Job>();
    j->conv.out = out;
    j->conv.spec = spec;
    j->conv.format = r.format;
    j->conv.speakers = r.speakers;
    if (!spec.replay)
    {
        if (r.samples <= 0)
        {
            error = tr("Diese Aufnahme hat keinen Ton: die Noten neu spielen lassen.");
            return false;
        }
        j->conv.in = r.audioFile();
        if (part)
        {
            j->conv.from = r.from;
            j->conv.to = r.end();
            j->conv.fadeIn = r.from > 0;
            j->conv.fadeOut = r.end() < r.samples;
        }
    }
    else
    {
        // the second organ: the instrument of this one (its pipes shared, not loaded again), its settings
        juce::MemoryBlock state;
        if (!spec.then)
            proc.getStateInformation(state);
        else if (!r.stateFile().loadFileAsData(state))
        {
            error = tr("Zu dieser Aufnahme gibt es keine Einstellungen.");
            return false;
        }
        double rate = spec.rate > 0.0 ? spec.rate : r.rate;
        if (spec.kind == ExportSpec::mp3 && std::abs(rate - 44100.0) > 0.5)
            rate = 48000.0;
        j->rate = rate;
        j->ev = mergedEvents(r, [&](const juce::MidiMessage &m)
                             {
                                 return !m.isController() || spec.controls ||
                                        (isPlayingController(m.getControllerNumber()) &&
                                         !proc.isControllerMapped(m.getControllerNumber(), m.getChannel()));
                             });
        if (part)
            j->ev = cutEvents(j->ev, r.from, r.end());
        rescaleEvents(j->ev, rate / r.rate);
        if (j->ev.empty())
        {
            error = tr("In diesem Teil sind keine Noten.");
            return false;
        }
        j->length = std::llround((double)(part ? r.end() - r.from : r.length()) * rate / r.rate);
        j->organ = proc.makeSilentTwin(state, rate, Job::kBlock, spec.kind == ExportSpec::mp3, error);
        if (j->organ == nullptr)
            return false;
        // (the Verlauf's own clock ran while it was recorded: it runs again from there)
        if (r.autoBeats >= 0.0)
        {
            const double tempo = j->organ->getAuto().tempo;
            j->autoBeats = r.autoBeats + (part ? (double)r.from / r.rate * tempo / 60.0 : 0.0);
        }
        j->conv.format = j->organ->outputFormat();
        if (j->conv.format == RecFormat::speakers)
            j->conv.speakers = speakerLayoutToJson(j->organ->getSpeakerLayout());
        j->temp = juce::File::createTempFile(".wav");
        j->conv.in = j->temp;
        j->conv.spec.rate = rate;
    }
    job = std::move(j);
    job->startThread(juce::Thread::Priority::low); // (what is played meanwhile comes first)
    startTimer(40);
    return true;
}

void RecordExporter::cancel()
{
    if (job != nullptr)
        finish(false, tr("Export abgebrochen."));
}

float RecordExporter::progress() const
{
    if (job == nullptr)
        return 0.0f;
    if (job->organ == nullptr)
        return job->writeProgress.load();
    return job->phase.load() < Job::playing ? 0.0f : 0.8f * job->playProgress.load() + 0.2f * job->writeProgress.load();
}

juce::String RecordExporter::stage() const
{
    if (job == nullptr)
        return {};
    const int p = job->phase.load();
    return p < Job::playing && job->organ != nullptr ? tr("Orgel wird vorbereitet \xe2\x80\xa6")
           : p == Job::playing                       ? tr("Orgel spielt \xe2\x80\xa6")
                                                     : tr("Datei wird geschrieben \xe2\x80\xa6");
}

void RecordExporter::finish(bool ok, const juce::String &message)
{
    stopTimer();
    job.reset(); // (waits for its thread)
    if (done)
        done(ok, message);
}

void RecordExporter::timerCallback()
{
    if (job == nullptr)
        return stopTimer();
    auto &j = *job;
    const int p = j.phase.load();
    if (p == Job::build)
    {
        // (at least 0.6 s: the organ's own timer notices what has to be made four times a second)
        if (++j.ticks > 15 && (j.organ->settledForRender(false) || j.ticks > 1500))
        {
            j.ticks = 0;
            j.phase = Job::take;
        }
    }
    else if (p == Job::check)
        j.phase = j.organ->settledForRender() || ++j.rounds > 5 ? Job::playing : Job::build;
    else if (p == Job::finished)
    {
        const bool ok = j.ok;
        const auto out = j.conv.out;
        const auto msg = ok ? tr("Exportiert: ") + out.getFullPathName() + (j.note.isNotEmpty() ? " (" + j.note + ")" : juce::String()) : j.error;
        finish(ok, msg);
    }
}
} // namespace rysum
