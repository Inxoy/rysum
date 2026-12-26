#pragma once
// A finished film without ffmpeg: H.264 and AAC through Media Foundation, the encoders Windows brings along (nothing
// is brought along or downloaded; the libraries are looked up when they are needed, so the program also starts on an
// edition of Windows that has none). Two steps: the pictures as they are drawn into one file, then - when the sound is
// known to its end and has its level - both into another, the pictures taken over as they are.
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#undef near
#undef far
#undef small
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "propsys.lib")

namespace rysum::mp4
{
template <typename T> struct Com
{
    T *p = nullptr;
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    ~Com() { reset(); }
    void reset()
    {
        if (p != nullptr)
            p->Release();
        p = nullptr;
    }
    T *operator->() const { return p; }
    T **operator&() { return &p; }
};

struct Api
{
    decltype(&::MFStartup) startup = nullptr;
    decltype(&::MFShutdown) shutdown = nullptr;
    decltype(&::MFCreateMediaType) mediaType = nullptr;
    decltype(&::MFCreateSample) sample = nullptr;
    decltype(&::MFCreateMemoryBuffer) memory = nullptr;
    decltype(&::MFCreateAttributes) attributes = nullptr;
    decltype(&::MFCreateSinkWriterFromURL) sink = nullptr;
    decltype(&::MFCreateSourceReaderFromURL) source = nullptr;
    bool ok = false;
    Api()
    {
        auto bind = [](auto &f, const wchar_t *dll, const char *name)
        {
            const HMODULE h = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            f = h != nullptr ? reinterpret_cast<std::decay_t<decltype(f)>>(reinterpret_cast<void *>(GetProcAddress(h, name))) : nullptr;
            return f != nullptr;
        };
        ok = bind(startup, L"mfplat.dll", "MFStartup") && bind(shutdown, L"mfplat.dll", "MFShutdown") &&
             bind(mediaType, L"mfplat.dll", "MFCreateMediaType") && bind(sample, L"mfplat.dll", "MFCreateSample") &&
             bind(memory, L"mfplat.dll", "MFCreateMemoryBuffer") && bind(attributes, L"mfplat.dll", "MFCreateAttributes") &&
             bind(sink, L"mfreadwrite.dll", "MFCreateSinkWriterFromURL") && bind(source, L"mfreadwrite.dll", "MFCreateSourceReaderFromURL");
    }
    static Api &get()
    {
        static Api a;
        return a;
    }
};

struct Scope
{
    bool com = false, mf = false;
    Scope()
    {
        com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); // (there already in the other kind: usable all the same)
        mf = Api::get().ok && SUCCEEDED(Api::get().startup(MF_VERSION, MFSTARTUP_LITE));
    }
    ~Scope()
    {
        if (mf)
            Api::get().shutdown();
        if (com)
            CoUninitialize();
    }
};

inline bool makeSample(const void *data, DWORD bytes, LONGLONG time, LONGLONG length, IMFSample **out)
{
    Com<IMFMediaBuffer> b;
    BYTE *d = nullptr;
    if (FAILED(Api::get().memory(bytes, &b)) || FAILED(b->Lock(&d, nullptr, nullptr)))
        return false;
    std::memcpy(d, data, bytes);
    b->Unlock();
    b->SetCurrentLength(bytes);
    if (FAILED(Api::get().sample(out)) || FAILED((*out)->AddBuffer(b.p)))
        return false;
    (*out)->SetSampleTime(time);
    (*out)->SetSampleDuration(length);
    return true;
}

/** the pictures alone */
class Video
{
  public:
    bool open(const juce::File &f, int width, int height, int framesPerSecond, int kbps, juce::String &why)
    {
        w = width;
        h = height;
        fps = framesPerSecond;
        const auto fail = [&](const char *what, HRESULT r)
        {
            why = juce::String("the film's encoder: ") + what + " (0x" + juce::String::toHexString((int)r) + ")";
            return false;
        };
        if (!scope.mf)
            return fail("Media Foundation is missing (Windows' Media Feature Pack)", 0);
        auto &m = Api::get();
        Com<IMFAttributes> how;
        if (SUCCEEDED(m.attributes(&how, 1)))
            how->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, FALSE);
        HRESULT r = m.sink(f.getFullPathName().toWideCharPointer(), nullptr, how.p, &sink);
        if (FAILED(r))
            return fail("the file cannot be written", r);
        const auto type = [&](const GUID &sub, IMFMediaType **t)
        {
            m.mediaType(t);
            (*t)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            (*t)->SetGUID(MF_MT_SUBTYPE, sub);
            (*t)->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            MFSetAttributeSize(*t, MF_MT_FRAME_SIZE, (UINT32)w, (UINT32)h);
            MFSetAttributeRatio(*t, MF_MT_FRAME_RATE, (UINT32)fps, 1);
            MFSetAttributeRatio(*t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            (*t)->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
            (*t)->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
            (*t)->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
            (*t)->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        };
        Com<IMFMediaType> out, in;
        type(MFVideoFormat_H264, &out);
        out->SetUINT32(MF_MT_AVG_BITRATE, (UINT32)kbps * 1000u);
        out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        type(MFVideoFormat_NV12, &in);
        in->SetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32)w);
        if (FAILED(r = sink->AddStream(out.p, &stream)))
            return fail("no H.264 for this size", r);
        if (FAILED(r = sink->SetInputMediaType(stream, in.p, nullptr)))
            return fail("no H.264 encoder for this size", r);
        if (FAILED(r = sink->BeginWriting()))
            return fail("it does not start", r);
        yuv.resize((size_t)w * (size_t)h * 3 / 2);
        return true;
    }
    /** one picture (32 bit, as JUCE keeps it in memory) */
    bool frame(const juce::Image::BitmapData &bd)
    {
        // BT.709, 16 .. 235; the colour of four pixels together
        uint8_t *Y = yuv.data(), *C = Y + (size_t)w * (size_t)h;
        for (int y = 0; y < h; y += 2)
        {
            const uint8_t *a = bd.getLinePointer(y), *b = bd.getLinePointer(y + 1);
            uint8_t *ya = Y + (size_t)y * (size_t)w, *yb = ya + w, *c = C + (size_t)(y / 2) * (size_t)w;
            for (int x = 0; x < w; x += 2)
            {
                int R = 0, G = 0, B = 0;
                const auto one = [&](const uint8_t *p, uint8_t &to)
                {
                    B += p[0];
                    G += p[1];
                    R += p[2];
                    to = (uint8_t)((11966 * p[2] + 40254 * p[1] + 4064 * p[0] + (16 << 16) + 32768) >> 16);
                };
                one(a + 4 * x, ya[x]);
                one(a + 4 * x + 4, ya[x + 1]);
                one(b + 4 * x, yb[x]);
                one(b + 4 * x + 4, yb[x + 1]);
                c[x] = (uint8_t)((-6596 * R - 22189 * G + 28784 * B + (128 << 18) + 131072) >> 18);
                c[x + 1] = (uint8_t)((28784 * R - 26145 * G - 2639 * B + (128 << 18) + 131072) >> 18);
            }
        }
        Com<IMFSample> s;
        const LONGLONG t0 = count * 10000000 / fps, t1 = (count + 1) * 10000000 / fps;
        ++count;
        return makeSample(yuv.data(), (DWORD)yuv.size(), t0, t1 - t0, &s) && SUCCEEDED(sink->WriteSample(stream, s.p));
    }
    bool close()
    {
        const bool ok = sink.p != nullptr && SUCCEEDED(sink->Finalize());
        sink.reset();
        return ok;
    }

  private:
    Scope scope; // (first in, last out)
    Com<IMFSinkWriter> sink;
    DWORD stream = 0;
    int w = 0, h = 0, fps = 24;
    LONGLONG count = 0;
    std::vector<uint8_t> yuv;
};

/** the pictures of one file, untouched, and a sound (two channels, 44.1 or 48 kHz) as AAC at 192 kbit/s */
inline bool join(const juce::File &video, const juce::File &wav, const juce::File &out, juce::String &why)
{
    Scope scope;
    const auto fail = [&](const char *what, HRESULT r)
    {
        why = juce::String("the film's file: ") + what + " (0x" + juce::String::toHexString((int)r) + ")";
        return false;
    };
    if (!scope.mf)
        return fail("Media Foundation is missing (Windows' Media Feature Pack)", 0);
    auto &m = Api::get();
    juce::WavAudioFormat wf;
    std::unique_ptr<juce::AudioFormatReader> rd(wf.createReaderFor(wav.createInputStream().release(), true));
    if (rd == nullptr || rd->numChannels < 1)
        return fail("the sound cannot be read", 0);
    const auto rate = (UINT32)juce::roundToInt(rd->sampleRate);
    Com<IMFSourceReader> src;
    HRESULT r = m.source(video.getFullPathName().toWideCharPointer(), nullptr, &src);
    if (FAILED(r))
        return fail("the pictures cannot be read", r);
    Com<IMFMediaType> pic;
    if (FAILED(r = src->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &pic)) ||
        FAILED(r = src->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, pic.p)))
        return fail("the pictures cannot be taken over", r);
    Com<IMFSinkWriter> sink;
    if (FAILED(r = m.sink(out.getFullPathName().toWideCharPointer(), nullptr, nullptr, &sink)))
        return fail("it cannot be written", r);
    DWORD vs = 0, as = 0;
    if (FAILED(r = sink->AddStream(pic.p, &vs)) || FAILED(r = sink->SetInputMediaType(vs, pic.p, nullptr)))
        return fail("the pictures cannot be written", r);
    Com<IMFMediaType> aac, pcm;
    m.mediaType(&aac);
    m.mediaType(&pcm);
    for (auto *t : {aac.p, pcm.p})
    {
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
        t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    }
    aac->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    aac->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
    pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    pcm->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, rate * 4);
    if (FAILED(r = sink->AddStream(aac.p, &as)) || FAILED(r = sink->SetInputMediaType(as, pcm.p, nullptr)))
        return fail("no AAC encoder", r);
    if (FAILED(r = sink->BeginWriting()))
        return fail("it does not start", r);
    juce::AudioBuffer<float> b((int)juce::jmax(2u, rd->numChannels), 4800);
    std::vector<int16_t> lr;
    juce::Random dither(1);
    int64_t at = 0;
    const auto soundUpTo = [&](LONGLONG time)
    {
        while (at < rd->lengthInSamples && at * 10000000 / (int64_t)rate < time)
        {
            const int n = (int)juce::jmin((int64_t)4800, rd->lengthInSamples - at);
            rd->read(&b, 0, n, at, true, true);
            lr.resize((size_t)n * 2);
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < 2; ++c)
                    lr[(size_t)(2 * i + c)] = (int16_t)juce::jlimit(-32768, 32767, juce::roundToInt(b.getSample(rd->numChannels > 1 ? c : 0, i) * 32767.0f + dither.nextFloat() - dither.nextFloat()));
            Com<IMFSample> s;
            const LONGLONG t0 = at * 10000000 / (int64_t)rate, t1 = (at + n) * 10000000 / (int64_t)rate;
            if (!makeSample(lr.data(), (DWORD)n * 4, t0, t1 - t0, &s) || FAILED(r = sink->WriteSample(as, s.p)))
                return false;
            at += n;
        }
        return true;
    };
    for (;;)
    {
        DWORD flags = 0;
        LONGLONG time = 0;
        Com<IMFSample> s;
        if (FAILED(r = src->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &time, &s)))
            return fail("the pictures end too soon", r);
        if (s.p != nullptr)
            if (!soundUpTo(time + 5000000) || FAILED(r = sink->WriteSample(vs, s.p)))
                return fail("it cannot be written on (disk full?)", r);
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
            break;
    }
    if (!soundUpTo(std::numeric_limits<LONGLONG>::max()) || FAILED(r = sink->Finalize()))
        return fail("it cannot be finished (disk full?)", r);
    return true;
}
} // namespace rysum::mp4
#else
namespace rysum::mp4
{
class Video
{
  public:
    bool open(const juce::File &, int, int, int, int, juce::String &why)
    {
        why = "films from a recording need Windows";
        return false;
    }
    bool frame(const juce::Image::BitmapData &) { return false; }
    bool close() { return false; }
};
inline bool join(const juce::File &, const juce::File &, const juce::File &, juce::String &) { return false; }
} // namespace rysum::mp4
#endif
