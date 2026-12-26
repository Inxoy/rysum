#include "DeviceDelay.h"
#include "Recorder.h"
#include "PluginProcessor.h"
#include "RecordExport.h"

namespace rysum
{
std::atomic<int64_t> Recorder::minFreeBytes{200ll * 1024 * 1024};

namespace
{
constexpr char kNotesMagic[] = "RYSUMNOTEN1\n";
constexpr int kNotesMagicLen = 12;
constexpr int kMaxMessage = 8192;

juce::String u8(const char *s) { return juce::String::fromUTF8(s); }

void writeEvent(juce::OutputStream &o, int track, int64_t t, const void *d, int n)
{
    o.writeByte((char)track);
    o.writeInt64(t);
    o.writeShort((short)n);
    o.write(d, (size_t)n);
}

/** another instance (or a running recording) still writes into it */
bool beingWritten(const juce::File &notes)
{
#if JUCE_WINDOWS
    // (the writer opens it for itself alone: opening it a second time for writing fails)
    juce::FileOutputStream t(notes);
    return t.failedToOpen();
#else
    return (juce::Time::getCurrentTime() - notes.getLastModificationTime()).inSeconds() < 10.0;
#endif
}

/** a free folder name: "X", "X 2", "X 3" ... */
juce::File freeFolder(const juce::File &parent, const juce::String &wanted)
{
    auto base = juce::File::createLegalFileName(wanted).trim().trimCharactersAtEnd(".");
    if (base.isEmpty())
        base = "Aufnahme";
    auto f = parent.getChildFile(base);
    for (int i = 2; f.exists(); ++i)
        f = parent.getChildFile(base + " " + juce::String(i));
    return f;
}
} // namespace

// ---------------------------------------------------------------------------
// the waveform
// ---------------------------------------------------------------------------
void RecEnvelope::add(const juce::AudioBuffer<float> &b, int n)
{
    const juce::ScopedLock sl(lock);
    int at = 0;
    while (at < n)
    {
        const int m = juce::jmin(n - at, kFrames - filled);
        for (int c = 0; c < b.getNumChannels(); ++c)
        {
            const auto r = juce::FloatVectorOperations::findMinAndMax(b.getReadPointer(c, at), m);
            curLo = juce::jmin(curLo, r.getStart());
            curHi = juce::jmax(curHi, r.getEnd());
        }
        at += m;
        filled += m;
        if (filled >= kFrames)
            finish();
    }
}

void RecEnvelope::finish()
{
    const juce::ScopedLock sl(lock);
    if (filled == 0)
        return;
    peak = juce::jmax(peak, -curLo, curHi);
    lo.push_back((int8_t)juce::roundToInt(127.0f * juce::jlimit(-1.0f, 0.0f, curLo)));
    hi.push_back((int8_t)juce::roundToInt(127.0f * juce::jlimit(0.0f, 1.0f, curHi)));
    curLo = curHi = 0.0f;
    filled = 0;
}

bool RecEnvelope::save(const juce::File &f) const
{
    const juce::ScopedLock sl(lock);
    juce::MemoryOutputStream o;
    o.writeInt(0x31564548); // "HEV1"
    o.writeInt((int)lo.size());
    o.writeFloat(peak);
    if (!lo.empty())
    {
        o.write(lo.data(), lo.size());
        o.write(hi.data(), hi.size());
    }
    return f.replaceWithData(o.getData(), o.getDataSize());
}

bool RecEnvelope::load(const juce::File &f)
{
    juce::FileInputStream in(f);
    if (!in.openedOk() || in.readInt() != 0x31564548)
        return false;
    const int n = in.readInt();
    if (n < 0 || (int64_t)n * 2 + 12 != f.getSize())
        return false;
    const juce::ScopedLock sl(lock);
    peak = in.readFloat();
    lo.resize((size_t)n);
    hi.resize((size_t)n);
    if (n > 0 && (in.read(lo.data(), n) != n || in.read(hi.data(), n) != n))
        return false;
    complete = true;
    return true;
}

// ---------------------------------------------------------------------------
// notes
// ---------------------------------------------------------------------------
bool isPlayingController(int cc) noexcept
{
    // pedals, legato, the MPE slide, the parameters of a bend range, "all notes off" and its kin; not 1 and 11
    // (tremulant, wind), 19..34 (stops and their wind), 66 (Freeze)
    return cc == 6 || cc == 38 || cc == 64 || cc == 67 || cc == 68 || cc == 74 || (cc >= 98 && cc <= 101) || cc >= 120;
}

std::vector<RecEvent> mergedEvents(const Recording &r, const std::function<bool(const juce::MidiMessage &)> &keep)
{
    std::vector<RecEvent> out;
    for (const auto &t : r.tracks)
        if (t.on)
            for (const auto &e : t.ev)
                if (!keep || keep(e.m))
                    out.push_back(e);
    std::stable_sort(out.begin(), out.end(), [](const RecEvent &a, const RecEvent &b) { return a.t < b.t; });
    return out;
}

std::vector<juce::MidiMessage> chaseEvents(const std::vector<RecEvent> &ev, int64_t t)
{
    std::map<int, juce::MidiMessage> notes, others;
    for (const auto &e : ev)
    {
        if (e.t >= t)
            break;
        const auto &m = e.m;
        const int ch = m.getChannel();
        if (m.isNoteOn())
            notes[ch * 128 + m.getNoteNumber()] = m;
        else if (m.isNoteOff())
            notes.erase(ch * 128 + m.getNoteNumber());
        else if (m.isController() && m.getControllerNumber() < 120)
            others[ch * 1024 + m.getControllerNumber()] = m;
        else if (m.isPitchWheel())
            others[ch * 1024 + 200] = m;
        else if (m.isChannelPressure())
            others[ch * 1024 + 201] = m;
    }
    std::vector<juce::MidiMessage> out;
    // (a registered parameter: which one before its value)
    for (int pass = 0; pass < 2; ++pass)
        for (auto &o : others)
            if ((((o.first % 1024) >= 98 && (o.first % 1024) <= 101) ? 0 : 1) == pass)
                out.push_back(o.second);
    for (auto &n : notes)
        out.push_back(n.second);
    for (auto &m : out)
        m.setTimeStamp(0.0);
    return out;
}

void closeNotes(std::vector<RecEvent> &ev, int64_t t)
{
    std::array<int, 17 * 128> open{};
    for (const auto &e : ev)
        if (e.m.isNoteOn())
            ++open[(size_t)(e.m.getChannel() * 128 + e.m.getNoteNumber())];
        else if (e.m.isNoteOff())
            open[(size_t)(e.m.getChannel() * 128 + e.m.getNoteNumber())] = 0;
    for (int i = 128; i < (int)open.size(); ++i)
        if (open[(size_t)i] > 0)
            ev.push_back({juce::jmax(t, ev.empty() ? (int64_t)0 : ev.back().t), juce::MidiMessage::noteOff(i / 128, i % 128)});
}

std::vector<RecEvent> cutEvents(const std::vector<RecEvent> &ev, int64_t a, int64_t b)
{
    std::vector<RecEvent> out;
    if (a > 0)
        for (auto &m : chaseEvents(ev, a))
            out.push_back({0, m});
    for (const auto &e : ev)
        if (e.t >= a && e.t < b)
            out.push_back({e.t - a, e.m});
    closeNotes(out, juce::jmax((int64_t)0, b - a));
    return out;
}

int quantiseNotes(std::vector<RecEvent> &ev, double grid, float strength, int64_t a, int64_t b)
{
    if (grid < 1.0)
        return 0;
    std::map<int, int64_t> shift; // of the note sounding on a key
    int moved = 0;
    for (auto &e : ev)
    {
        if (!e.m.isNoteOnOrOff())
            continue;
        const int k = e.m.getChannel() * 128 + e.m.getNoteNumber();
        if (e.m.isNoteOn())
        {
            int64_t d = 0;
            if (e.t >= a && e.t < b)
                d = std::llround((std::round((double)e.t / grid) * grid - (double)e.t) * (double)strength);
            shift[k] = d;
            e.t += d;
            moved += d != 0 ? 1 : 0;
        }
        else if (auto it = shift.find(k); it != shift.end())
        {
            e.t += it->second;
            shift.erase(it);
        }
    }
    // (a key struck again at once: its release must stay before the new stroke, so at one time releases go first)
    std::stable_sort(ev.begin(), ev.end(),
                     [](const RecEvent &x, const RecEvent &y)
                     { return x.t != y.t ? x.t < y.t : (x.m.isNoteOff() && y.m.isNoteOn()); });
    return moved;
}

void rescaleEvents(std::vector<RecEvent> &ev, double f)
{
    if (std::abs(f - 1.0) > 1.0e-12)
        for (auto &e : ev)
            e.t = std::llround((double)e.t * f);
}

// ---------------------------------------------------------------------------
// a recording's folder
// ---------------------------------------------------------------------------
int64_t Recording::lastNote() const
{
    int64_t t = 0;
    for (const auto &k : tracks)
        if (!k.ev.empty())
            t = juce::jmax(t, k.ev.back().t);
    return t;
}

int Recording::notes() const
{
    int n = 0;
    for (const auto &k : tracks)
        for (const auto &e : k.ev)
            n += e.m.isNoteOn() ? 1 : 0;
    return n;
}

bool Recording::saveMeta(bool running) const
{
    auto *o = new juce::DynamicObject();
    const juce::var root(o);
    o->setProperty("version", 1);
    o->setProperty("rate", rate);
    o->setProperty("samples", (juce::int64)samples);
    o->setProperty("channels", channels);
    o->setProperty("format", (int)format);
    o->setProperty("speakers", speakers);
    o->setProperty("created", created.toISO8601(true));
    o->setProperty("bpm", bpm);
    o->setProperty("beats", beatsPerBar);
    o->setProperty("from", (juce::int64)from);
    o->setProperty("to", (juce::int64)to);
    o->setProperty("autoBeats", autoBeats);
    o->setProperty("concert", concert);
    o->setProperty("rescued", rescued);
    o->setProperty("running", running);
    juce::Array<juce::var> ts;
    for (const auto &t : tracks)
    {
        auto *q = new juce::DynamicObject();
        q->setProperty("name", t.name);
        q->setProperty("on", t.on);
        ts.add(juce::var(q));
    }
    o->setProperty("tracks", ts);
    return metaFile().replaceWithText(juce::JSON::toString(root));
}

bool Recording::saveNotes() const
{
    juce::TemporaryFile tmp(notesFile());
    {
        juce::FileOutputStream out(tmp.getFile());
        if (!out.openedOk())
            return false;
        out.write(kNotesMagic, (size_t)kNotesMagicLen);
        for (int k = 0; k < (int)tracks.size(); ++k)
            for (const auto &e : tracks[(size_t)k].ev)
                writeEvent(out, k, e.t, e.m.getRawData(), e.m.getRawDataSize());
        out.flush();
        if (out.getStatus().failed())
            return false;
    }
    return tmp.overwriteTargetFileWithTemporary();
}

bool Recording::load(const juce::File &f, Recording &r)
{
    r.folder = f;
    const auto o = juce::JSON::parse(r.metaFile());
    if (!o.isObject())
        return false;
    r.rate = juce::jlimit(8000.0, 768000.0, (double)o["rate"]);
    r.samples = juce::jmax((juce::int64)0, (juce::int64)o["samples"]);
    r.channels = juce::jlimit(1, 64, (int)o["channels"]);
    r.format = (RecFormat)juce::jlimit(0, 3, (int)o["format"]);
    r.speakers = o["speakers"].toString();
    r.created = juce::Time::fromISO8601(o["created"].toString());
    r.bpm = juce::jlimit(20.0, 999.0, (double)o["bpm"]);
    r.beatsPerBar = juce::jlimit(1, 16, (int)o["beats"]);
    r.from = juce::jmax((juce::int64)0, (juce::int64)o["from"]);
    r.to = juce::jmax((juce::int64)0, (juce::int64)o["to"]);
    r.autoBeats = o.hasProperty("autoBeats") ? (double)o["autoBeats"] : -1.0;
    r.concert = (bool)o["concert"];
    r.rescued = (bool)o["rescued"];
    r.tracks.clear();
    if (auto *ts = o["tracks"].getArray())
        for (const auto &t : *ts)
        {
            r.tracks.push_back({});
            r.tracks.back().name = t["name"].toString();
            r.tracks.back().on = !t.hasProperty("on") || (bool)t["on"];
        }
    const bool running = (bool)o["running"];
    if (running && beingWritten(r.notesFile()))
        return false; // (another instance is recording it right now)
    {
        juce::FileInputStream in(r.notesFile());
        char magic[kNotesMagicLen]{};
        if (in.openedOk() && in.read(magic, kNotesMagicLen) == kNotesMagicLen && std::memcmp(magic, kNotesMagic, (size_t)kNotesMagicLen) == 0)
        {
            juce::BufferedInputStream b(in, 1 << 16);
            std::vector<uint8_t> d((size_t)kMaxMessage);
            const auto total = in.getTotalLength();
            while (b.getPosition() + 11 <= total)
            {
                const int k = (uint8_t)b.readByte();
                const int64_t t = b.readInt64();
                const int n = (uint16_t)b.readShort();
                if (n < 1 || n > kMaxMessage || b.read(d.data(), n) != n)
                    break; // (cut off in the middle of a message: the ones before count)
                while ((int)r.tracks.size() <= k)
                    r.tracks.push_back({});
                r.tracks[(size_t)k].ev.push_back({t, juce::MidiMessage(d.data(), n)});
            }
        }
    }
    if (running)
    {
        // the program ended while this was being recorded: what is there is a recording
        std::unique_ptr<juce::AudioFormatReader> rd(openWav(r.audioFile()));
        r.samples = rd != nullptr ? rd->lengthInSamples : 0;
        for (auto &t : r.tracks)
            closeNotes(t.ev, r.samples);
        r.rescued = true;
        r.saveNotes();
        r.saveMeta();
    }
    return r.samples > 0 || r.lastNote() > 0;
}

// ---------------------------------------------------------------------------
// writing: the audio thread fills two rings, this thread empties them into the files
// ---------------------------------------------------------------------------
class RecWriter : private juce::Thread
{
  public:
    enum Error
    {
        none = 0,
        writeFailed,
        diskFull
    };
    RecWriter(const std::shared_ptr<Recording> &r, int trackIndex)
        : juce::Thread("Rysum Aufnahme"), rec(r), track(trackIndex), chans(r->channels),
          cap(juce::jmax(1 << 15, juce::nextPowerOfTwo((int)(r->rate * (r->channels > 8 ? 3.0 : 5.0))))), audio(cap),
          heads((size_t)kHeads), headFifo(kHeads), notes((size_t)kNoteBytes), noteFifo(kNoteBytes)
    {
        ring.assign((size_t)cap * (size_t)chans, 0.0f);
        buf.setSize(chans, kChunk);
    }
    ~RecWriter() override { finish(); }

    bool open()
    {
        std::unique_ptr<juce::OutputStream> s = std::make_unique<juce::FileOutputStream>(rec->audioFile(), 1 << 18);
        if (static_cast<juce::FileOutputStream *>(s.get())->failedToOpen())
            return false;
        juce::WavAudioFormat f;
        wav = f.createWriterFor(s, juce::AudioFormatWriterOptions{}
                                       .withSampleRate(rec->rate)
                                       .withChannelLayout(wavLayout(chans))
                                       .withBitsPerSample(32)
                                       .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (wav == nullptr || !rec->saveNotes())
            return false;
        noteOut = std::make_unique<juce::FileOutputStream>(rec->notesFile());
        if (noteOut->failedToOpen())
            return false;
        noteOut->setPosition(rec->notesFile().getSize());
        startThread(juce::Thread::Priority::high);
        return true;
    }

    // ---- audio thread
    void push(const juce::AudioBuffer<float> &b, int off, int n, int64_t pos, bool canWait) noexcept
    {
        for (int tries = 0; canWait && (audio.getFreeSpace() < n || headFifo.getFreeSpace() < 1) && tries < 10000; ++tries)
            juce::Thread::sleep(1); // (a host rendering faster than the disk: it waits)
        if (audio.getFreeSpace() < n || headFifo.getFreeSpace() < 1)
        {
            lost.fetch_add(n, std::memory_order_relaxed); // (silence takes its place: see drain)
            return;
        }
        int s1, n1, s2, n2;
        audio.prepareToWrite(n, s1, n1, s2, n2);
        const int have = juce::jmin(chans, b.getNumChannels());
        for (int c = 0; c < chans; ++c)
        {
            const float *src = c < have ? b.getReadPointer(c, off) : nullptr;
            float *d1 = ring.data() + (size_t)c * (size_t)cap;
            if (src != nullptr)
            {
                juce::FloatVectorOperations::copy(d1 + s1, src, n1);
                if (n2 > 0)
                    juce::FloatVectorOperations::copy(d1 + s2, src + n1, n2);
            }
            else
            {
                juce::FloatVectorOperations::clear(d1 + s1, n1);
                if (n2 > 0)
                    juce::FloatVectorOperations::clear(d1 + s2, n2);
            }
        }
        audio.finishedWrite(n1 + n2);
        headFifo.prepareToWrite(1, s1, n1, s2, n2);
        heads[(size_t)s1] = {pos, n};
        headFifo.finishedWrite(1);
    }
    void midi(int64_t t, const uint8_t *d, int n) noexcept
    {
        const int all = 10 + n;
        if (n < 1 || n > kMaxMessage || noteFifo.getFreeSpace() < all)
        {
            if (n > 0)
                lostNotes.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        uint8_t h[10];
        std::memcpy(h, &t, 8);
        const uint16_t len = (uint16_t)n;
        std::memcpy(h + 8, &len, 2);
        int s1, n1, s2, n2;
        noteFifo.prepareToWrite(all, s1, n1, s2, n2);
        auto put = [&](int at, const uint8_t *src, int m)
        {
            for (int i = 0; i < m; ++i, ++at)
                notes[(size_t)(at < n1 ? s1 + at : s2 + (at - n1))] = src[i];
        };
        put(0, h, 10);
        put(10, d, n);
        noteFifo.finishedWrite(n1 + n2);
    }

    // ---- message thread
    /** the rest to the files, the files closed; the recording's length and notes are then complete */
    void finish()
    {
        if (finished)
            return;
        finished = true;
        signalThreadShouldExit();
        notify();
        stopThread(-1);
        drain();
        rec->envelope->finish();
        rec->envelope->complete = true;
        wav.reset(); // (writes the header)
        if (noteOut != nullptr)
            noteOut->flush();
        noteOut.reset();
        rec->samples = written;
        const juce::ScopedLock sl(evLock);
        if (track < (int)rec->tracks.size())
        {
            auto &ev = rec->tracks[(size_t)track].ev;
            ev = fresh;
            closeNotes(ev, written);
        }
    }
    /** the new track so far (for the page) */
    template <typename F> void withNotes(F &&f)
    {
        const juce::ScopedLock sl(evLock);
        f(fresh);
    }
    std::atomic<int> error{none};
    std::atomic<int64_t> lost{0};
    std::atomic<int> lostNotes{0};

  private:
    void run() override
    {
        auto lastFlush = juce::Time::getMillisecondCounter(), lastSpace = lastFlush - 60000;
        while (!threadShouldExit())
        {
            drain();
            const auto now = juce::Time::getMillisecondCounter();
            if (now - lastFlush > 1000)
            {
                lastFlush = now;
                if (error.load() == none)
                {
                    wav->flush();
                    noteOut->flush();
                }
            }
            if (now - lastSpace > 2000)
            {
                lastSpace = now;
                const auto left = rec->folder.getBytesFreeOnVolume();
                if (left > 0 && left < Recorder::minFreeBytes.load())
                    error = diskFull; // (while there is still room to close the files; the timer ends it)
            }
            wait(15);
        }
    }
    void silence(int64_t n)
    {
        while (n > 0 && error.load() != writeFailed)
        {
            const int m = (int)juce::jmin((int64_t)kChunk, n);
            buf.clear();
            toFile(m);
            n -= m;
        }
    }
    void toFile(int m)
    {
        if (error.load() == writeFailed)
            return;
        if (!wav->writeFromAudioSampleBuffer(buf, 0, m))
        {
            error = writeFailed;
            return;
        }
        rec->envelope->add(buf, m);
        written += m;
    }
    void drain()
    {
        if (wav == nullptr || noteOut == nullptr)
            return;
        while (headFifo.getNumReady() > 0)
        {
            int s1, n1, s2, n2;
            headFifo.prepareToRead(1, s1, n1, s2, n2);
            const auto h = heads[(size_t)s1];
            headFifo.finishedRead(1);
            // (what the ring could not take: silence of the same length, so the sound stays with the notes)
            if (h.pos > written)
                silence(h.pos - written);
            for (int left = h.n; left > 0;)
            {
                const int m = juce::jmin(left, (int)kChunk);
                audio.prepareToRead(m, s1, n1, s2, n2);
                for (int c = 0; c < chans; ++c)
                {
                    const float *src = ring.data() + (size_t)c * (size_t)cap;
                    buf.copyFrom(c, 0, src + s1, n1);
                    if (n2 > 0)
                        buf.copyFrom(c, n1, src + s2, n2);
                }
                audio.finishedRead(n1 + n2);
                toFile(m);
                left -= m;
            }
        }
        while (noteFifo.getNumReady() >= 10)
        {
            uint8_t h[10];
            take(h, 10);
            int64_t t;
            uint16_t n;
            std::memcpy(&t, h, 8);
            std::memcpy(&n, h + 8, 2);
            scratch.resize(n);
            take(scratch.data(), n);
            writeEvent(*noteOut, track, t, scratch.data(), n);
            const juce::ScopedLock sl(evLock);
            fresh.push_back({t, juce::MidiMessage(scratch.data(), n)});
        }
    }
    void take(uint8_t *d, int n)
    {
        int s1, n1, s2, n2;
        noteFifo.prepareToRead(n, s1, n1, s2, n2);
        std::memcpy(d, notes.data() + s1, (size_t)n1);
        if (n2 > 0)
            std::memcpy(d + n1, notes.data() + s2, (size_t)n2);
        noteFifo.finishedRead(n1 + n2);
    }

    static constexpr int kHeads = 1 << 15, kNoteBytes = 1 << 18, kChunk = 4096;
    struct Head
    {
        int64_t pos;
        int n;
    };
    std::shared_ptr<Recording> rec;
    int track, chans, cap;
    std::vector<float> ring; // channel after channel
    juce::AbstractFifo audio;
    std::vector<Head> heads;
    juce::AbstractFifo headFifo;
    std::vector<uint8_t> notes;
    juce::AbstractFifo noteFifo;
    juce::AudioBuffer<float> buf;
    std::unique_ptr<juce::AudioFormatWriter> wav;
    std::unique_ptr<juce::FileOutputStream> noteOut;
    int64_t written = 0;
    bool finished = false;
    juce::CriticalSection evLock;
    std::vector<RecEvent> fresh;
    std::vector<uint8_t> scratch;
};

// ---------------------------------------------------------------------------
// the recorded sound played back: read ahead by a thread, at the device's rate and in the output's format
// ---------------------------------------------------------------------------
class RecFeed : private juce::Thread
{
  public:
    RecFeed(const Recording &r, double devRate, RecFormat fmt, int outCh, int64_t start, int64_t a, int64_t b)
        : juce::Thread("Rysum Wiedergabe"), chans(juce::jmax(1, outCh)), at(start), loopA(a), loopB(b), fifo(kCap)
    {
        reader.reset(openWav(r.audioFile()));
        if (reader == nullptr)
            return;
        rr = std::make_unique<RateReader>(*reader, reader->sampleRate / devRate);
        const int in = (int)reader->numChannels;
        same = fmt == r.format && in == chans;
        if (!same)
            mix = stereoMatrix(r.format, in, r.speakers);
        ambi = fmt == RecFormat::ambix;
        ring.assign((size_t)kCap * (size_t)chans, 0.0f);
        src.setSize(in, kChunk);
        out.setSize(chans, kChunk);
        fill();
        startThread(juce::Thread::Priority::high);
    }
    ~RecFeed() override { stopThread(4000); }
    bool ok() const { return reader != nullptr; }

    /** audio thread: adds the next n frames, with the gain going from g0 to g1 */
    void pull(juce::AudioBuffer<float> &b, int off, int n, float g0, float g1) noexcept
    {
        // (the disk was late: what should have sounded meanwhile is passed over, so it stays in time)
        if (debt > 0)
        {
            const int d = juce::jmin(debt, fifo.getNumReady());
            int s1, n1, s2, n2;
            fifo.prepareToRead(d, s1, n1, s2, n2);
            fifo.finishedRead(n1 + n2);
            debt -= n1 + n2;
        }
        const int m = debt > 0 ? 0 : juce::jmin(n, fifo.getNumReady());
        if (m > 0)
        {
            int s1, n1, s2, n2;
            fifo.prepareToRead(m, s1, n1, s2, n2);
            const float gm = g0 + (g1 - g0) * (float)n1 / (float)n, ge = g0 + (g1 - g0) * (float)m / (float)n;
            for (int c = 0; c < juce::jmin(chans, b.getNumChannels()); ++c)
            {
                const float *s = ring.data() + (size_t)c * (size_t)kCap;
                b.addFromWithRamp(c, off, s + s1, n1, g0, gm);
                if (n2 > 0)
                    b.addFromWithRamp(c, off + n1, s + s2, n2, gm, ge);
            }
            fifo.finishedRead(n1 + n2);
        }
        debt += n - m;
    }

  private:
    void run() override
    {
        while (!threadShouldExit())
        {
            fill();
            wait(20);
        }
    }
    void fill()
    {
        while (!threadShouldExit() && fifo.getFreeSpace() >= kChunk)
        {
            int m = kChunk;
            if (loopB > 0 && at < loopB)
                m = (int)juce::jmin((int64_t)m, loopB - at);
            rr->read(at, m, src);
            if (same)
                for (int c = 0; c < chans; ++c)
                    out.copyFrom(c, 0, src, c, 0, m);
            else
                mixdown(m);
            // (the seam of the loop: down and up again over 5 ms at most)
            if (loopB > 0)
                for (int i = 0; i < m; ++i)
                {
                    const int64_t t = at + i;
                    const int64_t d = juce::jmin(t - loopA, loopB - t);
                    if (t >= loopA - 1 && d >= 0 && d < 240)
                        for (int c = 0; c < chans; ++c)
                            out.getWritePointer(c)[i] *= (float)d / 240.0f;
                }
            int s1, n1, s2, n2;
            fifo.prepareToWrite(m, s1, n1, s2, n2);
            for (int c = 0; c < chans; ++c)
            {
                float *d = ring.data() + (size_t)c * (size_t)kCap;
                juce::FloatVectorOperations::copy(d + s1, out.getReadPointer(c), n1);
                if (n2 > 0)
                    juce::FloatVectorOperations::copy(d + s2, out.getReadPointer(c, n1), n2);
            }
            fifo.finishedWrite(n1 + n2);
            at += m;
            if (loopB > 0 && at == loopB)
                at = loopA;
        }
    }
    void mixdown(int m)
    {
        out.clear();
        for (int c = 0; c < src.getNumChannels(); ++c)
        {
            const float l = mix[(size_t)c].first, r = mix[(size_t)c].second;
            if (chans == 1)
                out.addFrom(0, 0, src, c, 0, m, 0.7071f * (l + r));
            else if (ambi && chans >= 4)
            {
                // two sources 30 degrees to the left and right in front (ACN: W Y Z X)
                out.addFrom(0, 0, src, c, 0, m, 0.7071f * (l + r));
                out.addFrom(1, 0, src, c, 0, m, 0.7071f * 0.5f * (l - r));
                out.addFrom(3, 0, src, c, 0, m, 0.7071f * 0.866f * (l + r));
            }
            else
            {
                out.addFrom(0, 0, src, c, 0, m, l);
                out.addFrom(1, 0, src, c, 0, m, r);
            }
        }
    }

    static constexpr int kCap = 1 << 17, kChunk = 4096; // (2.7 s at 48 kHz)
    std::unique_ptr<juce::AudioFormatReader> reader;
    std::unique_ptr<RateReader> rr;
    int chans;
    bool same = false, ambi = false;
    std::vector<std::pair<float, float>> mix;
    int64_t at, loopA, loopB;
    std::vector<float> ring;
    juce::AbstractFifo fifo;
    juce::AudioBuffer<float> src, out;
    int debt = 0;
};

// ---------------------------------------------------------------------------
// one pass
// ---------------------------------------------------------------------------
struct RecRun
{
    // set before it is handed over
    bool rec = false, play = false, overdub = false;
    Recorder::Start start = Recorder::Start::now;
    double rate = 48000.0, perBeat = 24000.0;
    int beatsPerBar = 4;
    bool metronome = false;
    std::shared_ptr<Recording> target; // recorded into
    std::unique_ptr<RecWriter> writer;
    RecFormat format = RecFormat::stereo;
    // played (times at the device's rate)
    std::vector<RecEvent> ev;
    std::vector<juce::MidiMessage> chase, loopChase;
    size_t idx = 0, loopIdx = 0;
    int64_t loopA = 0, loopB = 0, end = 0; // loopB = 0: no loop
    double recRate = 48000.0;              // the played recording's own
    std::unique_ptr<RecFeed> feed;
    // audio thread
    int64_t pos = 0; // of the block's first sample; negative while counting in
    int64_t shift = 0; // what is played now is written this much earlier (overdub)
    bool wait = false, begun = false, fedOnce = false, snapped = false, ending = false, chased = false;
    int click = -1;
    bool clickOne = false;
    // both
    std::atomic<bool> stopReq{false}, done{false}, waiting{false}, formatChanged{false};
    std::atomic<int64_t> now{0};
};

// ---------------------------------------------------------------------------
// audio thread
// ---------------------------------------------------------------------------
void Recorder::prepare(double rate)
{
    // (not while a block runs)
    const double was = devRate.exchange(rate);
    added.ensureSize(1 << 15);
    if (was > 0.0 && std::abs(was - rate) > 0.5)
    {
        const juce::SpinLock::ScopedLockType sl(runLock);
        if (live != nullptr && !live->done.load())
        {
            rateBroke = true; // (one file has one rate: it ends here)
            live->done = true;
        }
    }
}

void Recorder::track(const juce::MidiMessage &m) noexcept
{
    const int ch = m.getChannel() - 1;
    if (ch < 0)
        return;
    if (m.isNoteOn())
        held[(size_t)ch][(size_t)m.getNoteNumber()] = m.getVelocity();
    else if (m.isNoteOff())
        held[(size_t)ch][(size_t)m.getNoteNumber()] = 0;
    else if (m.isController())
    {
        const int cc = m.getControllerNumber();
        if (cc < 120)
            ccNow[(size_t)ch][(size_t)cc] = (uint8_t)m.getControllerValue();
        else if (cc == 120 || cc == 123)
            held[(size_t)ch].fill(0);
    }
    else if (m.isPitchWheel())
        bendNow[(size_t)ch] = m.getPitchWheelValue();
    else if (m.isChannelPressure())
        pressNow[(size_t)ch] = m.getChannelPressureValue();
}

void Recorder::blockBegin(int n, double bpm, bool hostPlaying, bool offline) noexcept
{
    lastBlockMs.store(juce::Time::getMillisecondCounter(), std::memory_order_relaxed);
    bpmNow.store(bpm, std::memory_order_relaxed);
    blockN = n;
    offlineNow = offline;
    locked = runLock.tryEnter(); // (taken only for the moment a run is given or taken away)
    if (!locked || live == nullptr || live->done.load())
        return;
    auto &r = *live;
    if (r.stopReq.load())
        r.ending = true;
    if (r.start == Start::host)
    {
        if (r.wait && hostPlaying)
            r.wait = false;
        else if (r.begun && !hostPlaying)
            r.ending = true;
    }
}

void Recorder::blockMidi(juce::MidiBuffer &midi, juce::MidiKeyboardState &keys) noexcept
{
    RecRun *r = locked && live != nullptr && !live->done.load() ? live.get() : nullptr;
    const int n = blockN;
    if (r != nullptr && r->wait && r->start == Start::firstKey && !r->ending)
        for (const auto meta : midi)
            if (meta.numBytes == 3 && (meta.data[0] & 0xf0) == 0x90 && meta.data[2] > 0)
                r->wait = false;
    if (r != nullptr)
    {
        r->waiting.store(r->wait, std::memory_order_relaxed);
        r->begun = r->begun || !r->wait;
    }
    const bool rec = r != nullptr && r->rec && !r->wait && !r->ending;

    // what is held when it begins belongs to it
    auto snapshot = [&]
    {
        r->snapped = true;
        for (int ch = 0; ch < 16; ++ch)
        {
            const auto c = (uint8_t)ch;
            static constexpr uint8_t order[]{101, 100, 6, 38, 1, 7, 11, 64, 66, 67, 74};
            for (const auto cc : order)
                if (const auto v = ccNow[(size_t)ch][cc]; v != 255 && (v > 0 || cc < 64 || cc > 67)) // (a pedal that is up needs no word)
                {
                    const uint8_t d[3]{(uint8_t)(0xb0 | c), cc, v};
                    r->writer->midi(0, d, 3);
                }
            if (const int b = bendNow[(size_t)ch]; b != 8192)
            {
                const uint8_t d[3]{(uint8_t)(0xe0 | c), (uint8_t)(b & 127), (uint8_t)(b >> 7)};
                r->writer->midi(0, d, 3);
            }
            if (pressNow[(size_t)ch] != 0)
            {
                const uint8_t d[2]{(uint8_t)(0xd0 | c), (uint8_t)pressNow[(size_t)ch]};
                r->writer->midi(0, d, 2);
            }
            for (int k = 0; k < 128; ++k)
                if (const auto v = held[(size_t)ch][(size_t)k]; v > 0)
                {
                    const uint8_t d[3]{(uint8_t)(0x90 | c), (uint8_t)k, v};
                    r->writer->midi(0, d, 3);
                }
        }
    };
    for (const auto meta : midi)
    {
        if (rec)
        {
            const int64_t t = r->pos + meta.samplePosition;
            if (t >= 0)
            {
                if (!r->snapped)
                    snapshot();
                r->writer->midi(juce::jmax((int64_t)0, t - r->shift), meta.data, meta.numBytes);
            }
        }
        if (meta.numBytes <= 3)
            track(meta.getMessage());
    }
    if (rec && !r->snapped && r->pos + n > 0)
        snapshot();

    // ---- what is played back
    added.clear();
    auto send = [&](const juce::MidiMessage &m, int at)
    {
        at = juce::jlimit(0, juce::jmax(0, n - 1), at);
        const int ch = m.getChannel() - 1;
        if (ch >= 0)
        {
            if (m.isNoteOn())
                sounding[(size_t)ch][(size_t)m.getNoteNumber()] = anySounding = true;
            else if (m.isNoteOff())
                sounding[(size_t)ch][(size_t)m.getNoteNumber()] = false;
            else if (m.isPitchWheel())
                bent[(size_t)ch] = anySounding = true;
            else if (m.isController() && m.getControllerNumber() == 64)
                pedalled[(size_t)ch] = anySounding = true;
            if (m.isNoteOnOrOff())
                keys.processNextMidiEvent(m);
        }
        added.addEvent(m, at);
    };
    auto release = [&](int at)
    {
        for (int ch = 0; ch < 16; ++ch)
        {
            for (int k = 0; k < 128; ++k)
                if (sounding[(size_t)ch][(size_t)k])
                    send(juce::MidiMessage::noteOff(ch + 1, k), at);
            if (pedalled[(size_t)ch])
                send(juce::MidiMessage::controllerEvent(ch + 1, 64, 0), at);
            if (bent[(size_t)ch])
                send(juce::MidiMessage::pitchWheel(ch + 1, 8192), at);
            pedalled[(size_t)ch] = bent[(size_t)ch] = false;
        }
        anySounding = false;
    };
    if (r != nullptr && r->play && !r->wait && !r->ending)
    {
        if (!r->chased && r->pos + n > 0)
        {
            r->chased = true;
            for (const auto &m : r->chase)
                send(m, (int)juce::jmax((int64_t)0, -r->pos));
        }
        for (;;)
        {
            const int64_t blockEndAt = r->pos + n;
            const int64_t upTo = r->loopB > 0 ? juce::jmin(blockEndAt, r->loopB) : juce::jmin(blockEndAt, r->end);
            while (r->idx < r->ev.size() && r->ev[r->idx].t < upTo)
            {
                const auto &e = r->ev[r->idx++];
                send(e.m, (int)(e.t - r->pos));
            }
            if (r->loopB <= 0 || blockEndAt < r->loopB)
                break;
            // the end of the loop: everything let go, and what sounds at its start begins again
            const int at = (int)(r->loopB - r->pos);
            release(at);
            r->pos -= r->loopB - r->loopA;
            r->idx = r->loopIdx;
            for (const auto &m : r->loopChase)
                send(m, at);
        }
        if (!r->rec && r->loopB <= 0 && r->pos + n >= r->end)
        {
            release((int)juce::jmax((int64_t)0, r->end - r->pos));
            r->ending = true;
        }
    }
    else if (anySounding && (r == nullptr || r->ending || !r->play))
        release(0); // (stopped, or taken away: nothing hangs)
    if (!added.isEmpty())
        midi.addEvents(added, 0, -1, 0);
}

void Recorder::blockCapture(const juce::AudioBuffer<float> &out, RecFormat format, int channels) noexcept
{
    RecRun *r = locked && live != nullptr && !live->done.load() ? live.get() : nullptr;
    if (r == nullptr || !r->rec || r->wait || r->ending)
        return;
    const int off = (int)juce::jlimit((int64_t)0, (int64_t)blockN, -r->pos);
    if (off >= blockN)
        return;
    if (format != r->format || channels != r->target->channels)
        r->formatChanged = true;
    r->writer->push(out, off, blockN - off, r->pos + off, offlineNow);
}

void Recorder::blockEnd(juce::AudioBuffer<float> &out, RecFormat format, int channels) noexcept
{
    fmtNow.store((int)format, std::memory_order_relaxed);
    chNow.store(channels, std::memory_order_relaxed);
    RecRun *r = locked && live != nullptr && !live->done.load() ? live.get() : nullptr;
    if (r != nullptr)
    {
        const int n = blockN;
        if (!r->wait && r->feed != nullptr)
        {
            r->feed->pull(out, 0, n, r->fedOnce || r->pos <= 0 ? 1.0f : 0.0f, // (from the very start: as it is)
                           r->ending ? 0.0f : 1.0f);
            r->fedOnce = true;
        }
        if (!r->wait && !r->ending && (r->metronome || r->pos < 0))
        {
            // a short tone on every beat, higher on the first of a bar: only heard, never recorded
            const int nch = juce::jmin(out.getNumChannels(), juce::jmax(1, channels));
            const bool ambix = format == RecFormat::ambix;
            const float g = 0.22f / (format == RecFormat::speakers ? std::sqrt((float)nch) : 1.0f);
            const int len = (int)(0.045 * r->rate);
            double beat = std::ceil((double)r->pos / r->perBeat - 1.0e-9);
            int next = (int)std::llround(beat * r->perBeat - (double)r->pos);
            for (int i = 0; i < n; ++i)
            {
                if (i == next)
                {
                    // (counting in, the click falls silent with the first beat unless the metronome is on)
                    if (r->metronome || r->pos + i < 0)
                    {
                        r->click = 0;
                        const auto k = (int64_t)beat;
                        r->clickOne = ((k % r->beatsPerBar) + r->beatsPerBar) % r->beatsPerBar == 0;
                    }
                    beat += 1.0;
                    next = (int)std::llround(beat * r->perBeat - (double)r->pos);
                }
                if (r->click < 0)
                    continue;
                const float t = (float)r->click / (float)r->rate;
                const float s = g * std::exp(-90.0f * t) * juce::jmin(1.0f, 2000.0f * t) *
                                std::sin(juce::MathConstants<float>::twoPi * (r->clickOne ? 1760.0f : 1174.7f) * t);
                for (int c = 0; c < (ambix ? 1 : nch); ++c)
                    out.getWritePointer(c)[i] += s;
                if (++r->click > len)
                    r->click = -1;
            }
        }
        if (r->ending)
            r->done = true; // (the message thread takes it from here)
        else if (!r->wait)
            r->pos += n;
        r->now.store(r->pos, std::memory_order_relaxed);
    }
    if (locked)
        runLock.exit();
    locked = false;
}

// ---------------------------------------------------------------------------
// message thread
// ---------------------------------------------------------------------------
Recorder::Recorder(RysumProcessor &p) : proc(p)
{
    for (auto &c : ccNow)
        c.fill(255);
    bendNow.fill(8192);
    added.ensureSize(1 << 15);
}

Recorder::~Recorder()
{
    stopTimer();
    // (the audio has stopped by now; a recording still running is finished, not lost)
    if (run != nullptr)
    {
        {
            const juce::SpinLock::ScopedLockType sl(runLock);
            live.reset();
        }
        finishRun();
    }
    pool.removeAllJobs(true, 10000);
}

juce::File Recorder::folder()
{
    const auto dir = juce::SystemStats::getEnvironmentVariable("RYSUM_REC_DIR", {}).trim();
    if (dir.isNotEmpty())
        return juce::File(dir);
    return RysumProcessor::getPatchFolder().getParentDirectory().getChildFile("Aufnahmen");
}

void Recorder::say(const juce::String &m, bool bad)
{
    message = m;
    messageBad = bad;
    ++version;
}

void Recorder::refresh()
{
    listRead = true;
    std::vector<std::shared_ptr<Recording>> now;
    for (const auto &d : folder().findChildFiles(juce::File::findDirectories, false))
    {
        // (one already known stays the same object: the page and a running pass hold on to it)
        const auto it = std::find_if(recs.begin(), recs.end(), [&](const auto &r) { return r->folder == d; });
        if (it != recs.end())
        {
            now.push_back(*it);
            continue;
        }
        if (run != nullptr && run->target != nullptr && run->target->folder == d)
            continue;
        auto r = std::make_shared<Recording>();
        if (Recording::load(d, *r))
            now.push_back(r);
    }
    std::sort(now.begin(), now.end(), [](const auto &a, const auto &b)
              { return a->created != b->created ? a->created > b->created : a->name() < b->name(); });
    recs = std::move(now);
    if (cur != nullptr && std::find(recs.begin(), recs.end(), cur) == recs.end())
        cur = nullptr;
    if (cur == nullptr && !recs.empty())
    {
        const auto it = std::find_if(recs.begin(), recs.end(), [&](const auto &r) { return r->name() == wantedName; });
        cur = it != recs.end() ? *it : recs.front();
        restPos = cur->from;
        undoStack.clear();
        readEnvelope(cur);
    }
    ++version;
}

void Recorder::select(std::shared_ptr<Recording> r)
{
    if (r == cur || r == nullptr || isRecording())
        return;
    stop();
    cur = r;
    wantedName = r->name();
    restPos = r->from;
    undoStack.clear();
    readEnvelope(r);
    ++version;
}

void Recorder::selectByName(const juce::String &name)
{
    wantedName = name;
    if (!listRead || isRecording())
        return; // (looked for when the list is read)
    for (const auto &r : recs)
        if (r->name() == name)
            select(r);
}

void Recorder::readEnvelope(const std::shared_ptr<Recording> &r)
{
    if (r == nullptr || r->envelope->complete.load() || r->samples <= 0 || r->envelope->load(r->envelopeFile()))
        return;
    pool.addJob(
        [r]
        {
            std::unique_ptr<juce::AudioFormatReader> rd(openWav(r->audioFile()));
            if (rd == nullptr || r->envelope->complete.load())
                return;
            {
                const juce::ScopedLock sl(r->envelope->lock);
                r->envelope->lo.clear();
                r->envelope->hi.clear();
            }
            juce::AudioBuffer<float> b((int)rd->numChannels, 1 << 15);
            for (int64_t at = 0; at < rd->lengthInSamples; at += b.getNumSamples())
            {
                if (auto *j = juce::ThreadPoolJob::getCurrentThreadPoolJob(); j != nullptr && j->shouldExit())
                    return;
                const int n = (int)juce::jmin((juce::int64)b.getNumSamples(), rd->lengthInSamples - at);
                rd->read(&b, 0, n, at, true, true);
                r->envelope->add(b, n);
            }
            r->envelope->finish();
            r->envelope->complete = true;
            r->envelope->save(r->envelopeFile());
        });
}

bool Recorder::rename(std::shared_ptr<Recording> r, const juce::String &name, juce::String &error)
{
    const auto clean = juce::File::createLegalFileName(name).trim().trimCharactersAtEnd(".");
    if (r == nullptr || clean.isEmpty() || clean == r->name())
        return r != nullptr && clean.isNotEmpty();
    if (isRecording())
    {
        error = tr("Erst die Aufnahme beenden.");
        return false;
    }
    if (run != nullptr)
        stop(); // (the file is open while it plays)
    auto to = r->folder.getSiblingFile(clean);
    // (only another case: Windows finds the folder itself)
    if (to.exists() && !clean.equalsIgnoreCase(r->name()))
    {
        error = tr("Den Namen gibt es schon: ") + clean;
        return false;
    }
    if (!r->folder.moveFileTo(to))
    {
        error = tr("Der Ordner l\xc3\xa4sst sich nicht umbenennen (ist eine Datei daraus noch offen?).");
        return false;
    }
    for (auto &u : undoStack)
        if (u.folder == r->folder)
            u.folder = to;
    r->folder = to;
    if (r == cur)
        wantedName = clean;
    ++version;
    return true;
}

bool Recorder::remove(std::shared_ptr<Recording> r, juce::String &error)
{
    if (r == nullptr || isRecording())
    {
        error = tr("Erst die Aufnahme beenden.");
        return false;
    }
    if (run != nullptr)
        stop();
    pool.removeAllJobs(true, 10000); // (its waveform may just be read)
    // (the tests' own folder: beside the others, not into this computer's recycle bin)
    const bool own = juce::SystemStats::getEnvironmentVariable("RYSUM_REC_DIR", {}).isNotEmpty();
    const auto bin = folder().getSiblingFile(folder().getFileName() + "-geloescht");
    if (own)
        bin.createDirectory();
    const bool ok = own ? r->folder.moveFileTo(freeFolder(bin, r->name()))
                        : r->folder.moveToTrash();
    if (!ok)
    {
        error = tr("Die Aufnahme l\xc3\xa4sst sich nicht in den Papierkorb legen.");
        return false;
    }
    recs.erase(std::remove(recs.begin(), recs.end(), r), recs.end());
    if (cur == r)
    {
        cur = nullptr;
        undoStack.clear();
        restPos = 0;
        if (!recs.empty())
            select(recs.front());
    }
    ++version;
    return true;
}

// ---- transport
Recorder::State Recorder::state() const
{
    if (run == nullptr || run->done.load())
        return State::idle;
    if (run->waiting.load() || (run->start != Start::now && run->start != Start::bar1 && run->start != Start::bar2 && !run->begun))
        return State::waiting;
    if (run->now.load() < 0)
        return State::counting;
    return run->rec ? State::recording : State::playing;
}

bool Recorder::isRecording() const { return run != nullptr && run->rec; }
bool Recorder::isOverdub() const { return run != nullptr && run->overdub; }

std::shared_ptr<Recording> Recorder::shown() const { return isRecording() ? run->target : cur; }

int64_t Recorder::position() const
{
    if (run == nullptr)
        return restPos;
    const auto p = (double)run->now.load();
    return run->rec ? (int64_t)p : (int64_t)std::llround(p * run->recRate / run->rate);
}

double Recorder::recordedSeconds() const
{
    return isRecording() ? juce::jmax(0.0, (double)run->now.load() / run->rate) : 0.0;
}

std::shared_ptr<RecRun> Recorder::makePlayback(const Recording &r, int64_t from, double rate, bool overdub)
{
    auto q = std::make_shared<RecRun>();
    const double f = rate / r.rate;
    q->play = true;
    q->overdub = overdub;
    q->rate = rate;
    q->recRate = r.rate;
    q->perBeat = rate * 60.0 / r.bpm;
    q->beatsPerBar = r.beatsPerBar;
    q->metronome = metronome;
    q->pos = std::llround((double)from * f);
    q->end = std::llround((double)(overdub ? r.length() : r.end()) * f);
    const bool sound = !overdub && playSound && r.samples > 0;
    if (!sound)
    {
        const bool all = playControls;
        q->ev = mergedEvents(r, [this, all](const juce::MidiMessage &m)
                             {
                                 if (!m.isController() || all)
                                     return true;
                                 // (the registration is the organ's now: what moved a control then does not move it)
                                 return isPlayingController(m.getControllerNumber()) &&
                                        !proc.isControllerMapped(m.getControllerNumber(), m.getChannel());
                             });
        rescaleEvents(q->ev, f);
        q->chase = q->pos > 0 ? chaseEvents(q->ev, q->pos) : std::vector<juce::MidiMessage>();
        auto indexAt = [&](int64_t t)
        {
            return (size_t)(std::lower_bound(q->ev.begin(), q->ev.end(), t, [](const RecEvent &e, int64_t x) { return e.t < x; }) -
                            q->ev.begin());
        };
        q->idx = indexAt(q->pos);
        if (!overdub && loop)
        {
            q->loopA = std::llround((double)r.from * f);
            q->loopIdx = indexAt(q->loopA);
            q->loopChase = q->loopA > 0 ? chaseEvents(q->ev, q->loopA) : std::vector<juce::MidiMessage>();
        }
    }
    if (!overdub && loop && q->end - std::llround((double)r.from * f) > (int64_t)(0.1 * rate))
    {
        q->loopA = std::llround((double)r.from * f);
        q->loopB = q->end;
    }
    if (sound)
        q->feed = std::make_unique<RecFeed>(r, rate, (RecFormat)fmtNow.load(), chNow.load(), q->pos, q->loopA, q->loopB);
    return q;
}

void Recorder::launch(const std::shared_ptr<RecRun> &q)
{
    run = q;
    q->now = q->pos;
    q->waiting = q->wait;
    rateBroke = false;
    {
        const juce::SpinLock::ScopedLockType sl(runLock);
        live = q;
    }
    startTimer(40);
    ++version;
}

bool Recorder::audioRuns() const
{
    return devRate.load() > 0.0 && juce::Time::getMillisecondCounter() - lastBlockMs.load() < 1500;
}

double Recorder::overdubDelay() const
{
    return juce::jlimit(0.0, 1.0, overdubMs >= 0.0 ? 0.001 * overdubMs : deviceDelaySeconds());
}

bool Recorder::record(bool overdub, juce::String &error)
{
    if (!listRead)
        refresh();
    if (isRecording())
        return true;
    stop();
    if (!audioRuns())
    {
        error = tr("Es l\xc3\xa4uft kein Ton: erst das Audioger\xc3\xa4t einschalten (im Host: die Wiedergabe oder das Vorh\xc3\xb6ren).");
        return false;
    }
    if (overdub && (cur == nullptr || cur->notes() == 0))
    {
        error = tr("Zum Dazuspielen braucht es eine Aufnahme mit Noten.");
        return false;
    }
    const double rate = devRate.load();
    auto r = std::make_shared<Recording>();
    r->rate = rate;
    r->format = (RecFormat)fmtNow.load();
    r->channels = juce::jmax(1, chNow.load());
    r->created = juce::Time::getCurrentTime();
    r->bpm = overdub ? cur->bpm : bpmNow.load();
    r->beatsPerBar = overdub ? cur->beatsPerBar : beatsPerBar;
    r->concert = proc.concert.role() != ConcertLink::Role::off;
    if (r->format == RecFormat::speakers)
        r->speakers = speakerLayoutToJson(proc.getSpeakerLayout());
    if (proc.isAutoOwnRunning())
        r->autoBeats = proc.getAutoNow();
    if (overdub)
    {
        r->tracks = cur->tracks;
        for (auto &t : r->tracks)
            rescaleEvents(t.ev, rate / cur->rate);
    }
    r->tracks.push_back({});
    r->tracks.back().name = tr("Spur ") + juce::String((int)r->tracks.size());

    const auto parent = folder();
    // ("X" played along to is "X +", then "X + 2", "X + 3" ...)
    const auto name = !overdub ? tr("Aufnahme", "Ordner") + r->created.formatted(" %Y-%m-%d %H-%M-%S")
                      : cur->name().containsChar('+') ? cur->name().upToLastOccurrenceOf("+", true, false)
                                                      : cur->name() + " +";
    r->folder = freeFolder(parent, name);
    const auto made = r->folder.createDirectory();
    if (made.failed())
    {
        error = tr("In diesen Ordner l\xc3\xa4sst sich nichts schreiben: ") + parent.getFullPathName();
        return false;
    }
    if (const auto left = r->folder.getBytesFreeOnVolume(); left > 0 && left < minFreeBytes.load())
    {
        r->folder.deleteRecursively();
        error = tr("Zu wenig Platz auf dem Datentr\xc3\xa4ger: ") + juce::File::descriptionOfSizeInBytes(left) + ".";
        return false;
    }
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    auto writer = std::make_unique<RecWriter>(r, (int)r->tracks.size() - 1);
    if (!r->stateFile().replaceWithData(state.getData(), state.getSize()) || !r->saveMeta(true) || !writer->open())
    {
        writer.reset();
        r->folder.deleteRecursively();
        error = tr("In diesen Ordner l\xc3\xa4sst sich nichts schreiben: ") + parent.getFullPathName();
        return false;
    }

    auto q = overdub ? makePlayback(*cur, 0, rate, true) : std::make_shared<RecRun>();
    q->rec = true;
    q->overdub = overdub;
    q->shift = overdub ? std::llround(overdubDelay() * rate) : 0;
    q->target = r;
    q->writer = std::move(writer);
    q->format = r->format;
    q->rate = q->recRate = rate;
    q->perBeat = rate * 60.0 / r->bpm;
    q->beatsPerBar = r->beatsPerBar;
    q->metronome = metronome;
    q->start = startMode;
    q->wait = startMode == Start::firstKey || startMode == Start::host;
    q->pos = 0;
    if (startMode == Start::bar1 || startMode == Start::bar2)
        q->pos = -std::llround((startMode == Start::bar1 ? 1 : 2) * r->beatsPerBar * q->perBeat);
    launch(q);
    say({});
    return true;
}

bool Recorder::play(juce::String &error)
{
    if (!listRead)
        refresh();
    if (isRecording())
        return false;
    stop();
    if (cur == nullptr)
    {
        error = tr("Es gibt noch keine Aufnahme.");
        return false;
    }
    if (!audioRuns())
    {
        error = tr("Es l\xc3\xa4uft kein Ton: erst das Audioger\xc3\xa4t einschalten (im Host: die Wiedergabe oder das Vorh\xc3\xb6ren).");
        return false;
    }
    if (restPos < cur->from || restPos >= cur->end() - 64)
        restPos = cur->from;
    auto q = makePlayback(*cur, restPos, devRate.load(), false);
    if (q->feed != nullptr && !q->feed->ok())
    {
        error = tr("Die Tondatei der Aufnahme fehlt oder ist nicht lesbar.");
        return false;
    }
    if (q->feed == nullptr && q->ev.empty())
    {
        error = tr("Diese Aufnahme hat keine Noten: den aufgenommenen Ton abspielen.");
        return false;
    }
    launch(q);
    return true;
}

void Recorder::endRun()
{
    if (run == nullptr)
        return;
    restPos = run->rec ? 0 : position();
    run->stopReq = true;
    // the audio thread ends it in its next block; without one it is taken away
    for (int i = 0; i < 250 && !run->done.load() && audioRuns(); ++i)
        juce::Thread::sleep(2);
    {
        const juce::SpinLock::ScopedLockType sl(runLock);
        live.reset();
    }
    finishRun();
}

void Recorder::stop()
{
    if (run != nullptr)
        endRun();
}

void Recorder::toggle()
{
    juce::String err;
    if (run != nullptr)
        stop();
    else if (!play(err))
        say(err, true);
}

void Recorder::finishRun()
{
    stopTimer();
    auto q = std::exchange(run, nullptr);
    if (q == nullptr)
        return;
    ++version;
    if (!q->rec)
        return;
    auto &r = q->target;
    const int why = q->writer->error.load();
    q->writer->finish();
    if (r->samples <= 0)
    {
        // (stopped while counting in or waiting)
        q->writer.reset();
        r->folder.deleteRecursively();
        say(why != RecWriter::none ? tr("Die Aufnahme konnte nicht geschrieben werden.") : juce::String(), why != RecWriter::none);
        return;
    }
    const bool saved = r->saveNotes() && r->saveMeta();
    r->envelope->save(r->envelopeFile());
    recs.insert(recs.begin(), r);
    cur = r;
    wantedName = r->name();
    restPos = 0;
    undoStack.clear();
    const auto secs = juce::String((double)r->samples / r->rate, 1) + " s";
    if (why == RecWriter::diskFull)
        say(tr("Der Datentr\xc3\xa4ger ist fast voll: Aufnahme beendet und gesichert (") + secs + ").", true);
    else if (why == RecWriter::writeFailed || !saved)
        say(tr("Schreiben fehlgeschlagen (Datentr\xc3\xa4ger voll?): gesichert ist, was bis dahin da war (") + secs + ").", true);
    else if (rateBroke.exchange(false))
        say(tr("Die Abtastrate des Audioger\xc3\xa4ts hat gewechselt: Aufnahme beendet und gesichert (") + secs + ").", true);
    else if (const auto lost = q->writer->lost.load(); lost > 0)
        say(tr("Der Datentr\xc3\xa4ger kam nicht mit: Stille an der Stelle von ") + juce::String(1000.0 * (double)lost / r->rate, 0) + " ms.", true);
    else if (q->formatChanged.load())
        say(tr("Das Ausgabeformat hat w\xc3\xa4hrend der Aufnahme gewechselt: der Ton passt nur bis dahin zum Format."), true);
    else
        say(tr("Gesichert: ") + r->name() + " (" + secs + ", " + juce::String(r->notes()) + tr(" Noten") + ")" +
            (q->shift > 0 ? tr(", die neuen Noten um ") + juce::String(juce::roundToInt(1000.0 * (double)q->shift / r->rate)) + tr(" ms vorgezogen") : juce::String()) +
            (r->concert ? tr(". Die Stimmen der Zuh\xc3\xb6rer sind nicht darin.") : juce::String()));
}

void Recorder::timerCallback()
{
    if (run == nullptr)
    {
        stopTimer();
        return;
    }
    const bool failed = run->writer != nullptr && run->writer->error.load() != RecWriter::none;
    if (run->done.load() || failed)
    {
        const bool played = !run->rec && !run->stopReq.load() && run->done.load();
        endRun();
        if (played && cur != nullptr)
            restPos = cur->from; // (played to the end: back to the start)
    }
}

void Recorder::seek(int64_t s)
{
    if (cur == nullptr || isRecording())
        return;
    const bool was = run != nullptr;
    stop();
    restPos = juce::jlimit((int64_t)0, juce::jmax((int64_t)0, cur->length()), s);
    if (was)
    {
        juce::String err;
        const auto want = restPos;
        if (want >= cur->from && want < cur->end())
            play(err);
    }
    ++version;
}

void Recorder::settingsChanged()
{
    ++version;
    if (run == nullptr || run->rec)
        return;
    const auto at = position();
    stop();
    restPos = at;
    juce::String err;
    if (!play(err))
        say(err, true);
}

// ---- edits
void Recorder::pushUndo()
{
    if (cur == nullptr)
        return;
    undoStack.push_back({cur->folder, cur->tracks, cur->from, cur->to});
    if (undoStack.size() > 40)
        undoStack.erase(undoStack.begin());
}

void Recorder::undo()
{
    if (undoStack.empty() || cur == nullptr || isRecording())
        return;
    auto u = std::move(undoStack.back());
    undoStack.pop_back();
    if (u.folder != cur->folder)
        return;
    cur->tracks = std::move(u.tracks);
    cur->from = u.from;
    cur->to = u.to;
    edited();
}

void Recorder::edited(bool notes)
{
    if ((notes && !cur->saveNotes()) || !cur->saveMeta())
        say(tr("Die \xc3\x84nderung lie\xc3\x9f sich nicht speichern."), true);
    settingsChanged();
}

void Recorder::setPart(int64_t from, int64_t to, bool undoStep)
{
    if (cur == nullptr || isRecording())
        return;
    const auto len = cur->length();
    from = juce::jlimit((int64_t)0, len, from);
    to = to <= 0 || to >= len ? 0 : to;
    if (to > 0 && to - from < (int64_t)(0.05 * cur->rate))
        return;
    if (from == cur->from && to == cur->to)
        return;
    if (undoStep)
        pushUndo();
    cur->from = from;
    cur->to = to;
    if (!cur->saveMeta())
        say(tr("Die \xc3\x84nderung lie\xc3\x9f sich nicht speichern."), true);
    ++version;
}

int Recorder::quantise(double beats, float strength)
{
    if (cur == nullptr || isRecording())
        return 0;
    pushUndo();
    int n = 0;
    for (auto &t : cur->tracks)
        if (t.on)
            n += quantiseNotes(t.ev, beats * cur->samplesPerBeat(), strength, cur->from, cur->end());
    if (n == 0)
        undoStack.pop_back();
    else
        edited();
    return n;
}

void Recorder::setTrackOn(int k, bool on)
{
    if (cur == nullptr || isRecording() || k < 0 || k >= (int)cur->tracks.size())
        return;
    pushUndo();
    cur->tracks[(size_t)k].on = on;
    edited(false);
}

void Recorder::renameTrack(int k, const juce::String &name)
{
    if (cur == nullptr || isRecording() || k < 0 || k >= (int)cur->tracks.size() || name.trim().isEmpty())
        return;
    pushUndo();
    cur->tracks[(size_t)k].name = name.trim();
    edited(false);
}

void Recorder::removeTrack(int k)
{
    if (cur == nullptr || isRecording() || k < 0 || k >= (int)cur->tracks.size())
        return;
    pushUndo();
    cur->tracks.erase(cur->tracks.begin() + k);
    edited();
}

bool Recorder::restoreState(juce::String &error)
{
    juce::MemoryBlock b;
    if (cur == nullptr || !cur->stateFile().loadFileAsData(b) || !proc.applySoundOf(b))
    {
        error = tr("Zu dieser Aufnahme gibt es keine Einstellungen.");
        return false;
    }
    return true;
}

void Recorder::withLiveNotes(const std::function<void(const std::vector<RecEvent> &)> &f)
{
    if (isRecording())
        run->writer->withNotes(f);
}
} // namespace rysum
