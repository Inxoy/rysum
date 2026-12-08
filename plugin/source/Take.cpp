#include "Take.h"

namespace rysum
{
static_assert(std::is_trivially_copyable_v<OrganEngine::PlayerIn>, "a take copies the player's inputs as they are");
static_assert(sizeof(OrganEngine::PlayerIn) == 96 + 2 * 8 * kNumStops, "PlayerIn without padding (compared bytewise)");
static_assert(std::is_trivially_copyable_v<OrganEngine::World>, "a take copies the world as it is");

namespace
{
const char *const kMagic = "RYSUMTAKE1\n";
constexpr size_t kMagicLen = 11;
constexpr size_t kHead = 5; // (a chunk: u8 type, u32 length)

const char *actName(int a)
{
    static const char *const names[] = {"shock", "home", "throw", "strike", "clap", "wind", "arrange",
                                        "whirl", "bowOn", "bowOff", "shockAt", "clapAt", "probe"};
    return a >= 0 && a < (int)std::size(names) ? names[a] : "?";
}

template <typename T> bool get(const uint8_t *&p, const uint8_t *end, T &v)
{
    if ((size_t)(end - p) < sizeof(T))
        return false;
    std::memcpy(&v, p, sizeof(T));
    p += sizeof(T);
    return true;
}
} // namespace

// ---------------------------------------------------------------------------
// recording
// ---------------------------------------------------------------------------
TakeRecorder::TakeRecorder(const juce::File &t, const juce::MemoryBlock &st, double sampleRate,
                           std::vector<TakeParam> ps, const juce::String &roomName)
    : juce::Thread("Rysum take"), target(t), state(st), sr(sampleRate > 0 ? sampleRate : 48000.0),
      params(std::move(ps)), room(roomName), fifo(1)
{
    temp = target.getSiblingFile(target.getFileName() + ".part");
    temp.deleteFile();
    target.getParentDirectory().createDirectory();
    out = std::make_unique<juce::FileOutputStream>(temp);
    created = juce::Time::getCurrentTime().toISO8601(true);
    last.assign(params.size(), std::numeric_limits<float>::quiet_NaN());
    world = std::make_unique<OrganEngine::World>();
    chunk.resize(sizeof(OrganEngine::World) + params.size() * 8 + (size_t)(1 << 18));
    ring.resize((size_t)16 << 20);
    fifo.setTotalSize((int)ring.size());
    keyEvery = juce::jmax((int64_t)1, (int64_t)std::llround(sr * 0.5));
    startThread();
}

TakeRecorder::~TakeRecorder()
{
    stopThread(2000);
    if (out != nullptr)
    {
        out.reset();
        temp.deleteFile();
    }
}

void TakeRecorder::put(const void *d, size_t n) noexcept
{
    if (full || used + n > chunk.size())
    {
        full = true;
        return;
    }
    std::memcpy(chunk.data() + used, d, n);
    used += n;
}

void TakeRecorder::commit(uint8_t type) noexcept
{
    if (full || used < kHead)
    {
        overflow = true;
        full = false;
        used = kHead;
        return;
    }
    chunk[0] = type;
    const uint32_t len = (uint32_t)(used - kHead);
    std::memcpy(chunk.data() + 1, &len, 4);
    if (fifo.getFreeSpace() < (int)used)
        overflow = true; // (the disk did not keep up: the take is marked, not stopped)
    else
    {
        const auto w = fifo.write((int)used);
        if (w.blockSize1 > 0)
            std::memcpy(ring.data() + w.startIndex1, chunk.data(), (size_t)w.blockSize1);
        if (w.blockSize2 > 0)
            std::memcpy(ring.data() + w.startIndex2, chunk.data() + w.blockSize1, (size_t)w.blockSize2);
    }
    used = kHead;
}

void TakeRecorder::beginBlock(OrganEngine &engine, int numSamples) noexcept
{
    if (!started)
    {
        // the world the take starts in
        started = true;
        used = kHead;
        engine.saveWorld(*world);
        put((uint32_t)sizeof(OrganEngine::World));
        put(world.get(), sizeof(OrganEngine::World));
        commit('W');
    }
    used = kHead;
    blockN = numSamples;
    put((uint32_t)numSamples);
    // the player's inputs, when they changed
    if (!havePlin || std::memcmp(&lastPlin, &engine.plin, sizeof(lastPlin)) != 0)
    {
        put((uint8_t)1);
        put(engine.plin);
        lastPlin = engine.plin;
        havePlin = true;
    }
    // the parameters that changed (the first block: all of them)
    {
        uint32_t count = 0;
        size_t at = 0;
        for (size_t i = 0; i < params.size(); ++i)
        {
            const float v = params[i].read();
            if (std::memcmp(&v, &last[i], sizeof(float)) == 0)
                continue;
            if (count == 0)
            {
                put((uint8_t)2);
                at = used;
                put((uint32_t)0);
            }
            put((uint32_t)i);
            put(v);
            last[i] = v;
            ++count;
        }
        if (count > 0 && !full)
            std::memcpy(chunk.data() + at, &count, 4);
    }
    engine.actTapN = engine.goTapN = 0;
    engine.actTapOn = true;
}

void TakeRecorder::midi(const juce::MidiBuffer &m) noexcept
{
    if (m.isEmpty())
        return;
    put((uint8_t)3);
    const size_t at = used;
    put((uint32_t)0);
    uint32_t count = 0;
    for (const auto meta : m)
    {
        put((uint32_t)meta.samplePosition);
        put((uint16_t)meta.numBytes);
        put(meta.data, (size_t)meta.numBytes);
        ++count;
    }
    if (!full)
        std::memcpy(chunk.data() + at, &count, 4);
}

void TakeRecorder::endBlock(OrganEngine &engine) noexcept
{
    engine.actTapOn = false;
    if (engine.actTapN > 0)
    {
        put((uint8_t)4);
        put((uint32_t)engine.actTapN);
        int g = 0;
        for (int i = 0; i < engine.actTapN; ++i)
        {
            const auto &c = engine.actTap[(size_t)i];
            put((int32_t)c.act);
            put((int32_t)c.stop);
            put((int32_t)c.key);
            put(c.v.x);
            put(c.v.y);
            put(c.v.z);
            put(c.amount);
            const int ng = engine.actTapGos[(size_t)i];
            put((uint32_t)ng);
            for (int j = 0; j < ng && g < engine.goTapN; ++j, ++g)
                put(engine.goTap[(size_t)g]);
        }
    }
    put((uint8_t)0);
    commit('B');
    ++blocks;
    const int64_t now = samples.load() + blockN;
    samples = now;
    if (now >= nextKey)
    {
        // a keyframe: the fingerprint of all bodies, and the places and speeds of those in the room
        nextKey = now + keyEvery;
        used = kHead;
        engine.saveWorld(*world);
        put((int64_t)now);
        put(engine.bodyHash());
        const size_t at = used;
        put((uint32_t)0);
        uint32_t count = 0;
        for (int s = 0; s < kNumStops; ++s)
        {
            if (world->bodyOn[(size_t)s] == 0)
                continue;
            for (int k = 0; k < kNumKeys; ++k)
            {
                const auto &b = world->bodies[(size_t)s][(size_t)k];
                put((uint8_t)s);
                put((uint8_t)k);
                const float f[] = {b.x, b.y, b.z, b.vx, b.vy, b.vz};
                put(f, sizeof(f));
                ++count;
            }
        }
        if (!full)
            std::memcpy(chunk.data() + at, &count, 4);
        commit('K');
    }
}

void TakeRecorder::run()
{
    while (!threadShouldExit())
    {
        drain();
        wait(20);
    }
}

void TakeRecorder::drain()
{
    const int ready = fifo.getNumReady();
    if (ready <= 0 || out == nullptr)
        return;
    const auto r = fifo.read(ready);
    auto take = [this](const uint8_t *d, size_t n)
    {
        out->write(d, n);
        summarise(d, n);
    };
    if (r.blockSize1 > 0)
        take(ring.data() + r.startIndex1, (size_t)r.blockSize1);
    if (r.blockSize2 > 0)
        take(ring.data() + r.startIndex2, (size_t)r.blockSize2);
}

void TakeRecorder::summarise(const uint8_t *d, size_t n)
{
    // (the writer's own reading of the chunks: what the header lists)
    parseBuf.insert(parseBuf.end(), d, d + n);
    size_t pos = 0;
    while (parseBuf.size() - pos >= kHead)
    {
        uint32_t len = 0;
        std::memcpy(&len, parseBuf.data() + pos + 1, 4);
        if (parseBuf.size() - pos - kHead < len)
            break;
        const uint8_t type = parseBuf[pos];
        const uint8_t *p = parseBuf.data() + pos + kHead, *end = p + len;
        if (type == 'K')
            ++keyCount;
        if (type == 'B')
        {
            uint32_t bn = 0;
            get(p, end, bn);
            uint8_t tag = 0;
            while (get(p, end, tag) && tag != 0)
            {
                if (tag == 1)
                    p += sizeof(OrganEngine::PlayerIn);
                else if (tag == 2)
                {
                    uint32_t c = 0;
                    get(p, end, c);
                    p += (size_t)c * 8;
                }
                else if (tag == 3)
                {
                    uint32_t c = 0;
                    get(p, end, c);
                    for (uint32_t i = 0; i < c; ++i)
                    {
                        uint32_t at = 0;
                        uint16_t nb = 0;
                        get(p, end, at);
                        get(p, end, nb);
                        if (nb == 3 && p + 3 <= end && (p[0] & 0xf0) == 0x90 && p[2] > 0)
                            ++noteCount;
                        p += nb;
                    }
                }
                else if (tag == 4)
                {
                    uint32_t c = 0;
                    get(p, end, c);
                    for (uint32_t i = 0; i < c; ++i)
                    {
                        int32_t a = 0, s = 0, k = 0;
                        float f[4];
                        uint32_t ng = 0;
                        get(p, end, a);
                        get(p, end, s);
                        get(p, end, k);
                        for (auto &x : f)
                            get(p, end, x);
                        get(p, end, ng);
                        p += (size_t)ng * sizeof(OrganEngine::TapGo);
                        auto *o = new juce::DynamicObject();
                        o->setProperty("t", std::round((double)parsedSamples / sr * 1000.0) / 1000.0);
                        o->setProperty("act", actName(a));
                        if (s >= 0)
                            o->setProperty("stop", s);
                        if (k >= 0)
                            o->setProperty("key", k);
                        actList.add(juce::var(o));
                    }
                }
                else
                    break;
                if (p > end)
                    break;
            }
            parsedSamples += bn;
        }
        pos += kHead + len;
    }
    parseBuf.erase(parseBuf.begin(), parseBuf.begin() + (std::ptrdiff_t)pos);
}

bool TakeRecorder::finish(juce::String &error)
{
    stopThread(2000);
    drain();
    if (out == nullptr)
    {
        error = "already written";
        return false;
    }
    out->flush();
    const bool okTemp = out->getStatus().wasOk();
    out.reset();
    if (!okTemp)
    {
        error = "could not write " + temp.getFullPathName();
        return false;
    }
    auto *h = new juce::DynamicObject();
    h->setProperty("format", "rysum-take");
    h->setProperty("version", 1);
    h->setProperty("recorded", created);
    h->setProperty("sampleRate", sr);
    h->setProperty("samples", (juce::int64)samples.load());
    h->setProperty("seconds", std::round((double)samples.load() / sr * 1000.0) / 1000.0);
    h->setProperty("blocks", blocks);
    h->setProperty("room", room);
    h->setProperty("notes", noteCount);
    h->setProperty("keyframes", keyCount);
    h->setProperty("complete", !overflow.load());
    h->setProperty("worldBytes", (int)sizeof(OrganEngine::World));
    h->setProperty("playerBytes", (int)sizeof(OrganEngine::PlayerIn));
    h->setProperty("acts", actList);
    juce::Array<juce::var> ids;
    for (const auto &p : params)
        ids.add(p.id);
    h->setProperty("params", ids);
    const auto json = juce::JSON::toString(juce::var(h), true).toStdString();

    target.deleteFile();
    {
        juce::FileOutputStream fo(target);
        if (!fo.openedOk())
        {
            error = "could not write " + target.getFullPathName();
            return false;
        }
        fo.write(kMagic, kMagicLen);
        fo.writeInt((int)json.size());
        fo.write(json.data(), json.size());
        fo.writeInt((int)state.getSize());
        fo.write(state.getData(), state.getSize());
        juce::FileInputStream in(temp);
        fo.writeFromInputStream(in, -1);
        fo.flush();
        if (!fo.getStatus().wasOk())
        {
            error = "could not write " + target.getFullPathName();
            return false;
        }
    }
    temp.deleteFile();
    return true;
}

// ---------------------------------------------------------------------------
// reading
// ---------------------------------------------------------------------------
bool Take::load(const juce::File &f, juce::String &error)
{
    juce::MemoryBlock mb;
    if (!f.loadFileAsData(mb) || mb.getSize() < kMagicLen + 8 || std::memcmp(mb.getData(), kMagic, kMagicLen) != 0)
    {
        error = f.getFullPathName() + " is not a Rysum take";
        return false;
    }
    const auto *p = static_cast<const uint8_t *>(mb.getData()) + kMagicLen, *end = static_cast<const uint8_t *>(mb.getData()) + mb.getSize();
    uint32_t jl = 0;
    if (!get(p, end, jl) || (size_t)(end - p) < jl)
    {
        error = "the take's header is cut short";
        return false;
    }
    header = juce::JSON::parse(juce::String::fromUTF8((const char *)p, (int)jl));
    p += jl;
    if (!header.isObject() || header["format"].toString() != "rysum-take")
    {
        error = "the take's header is not readable";
        return false;
    }
    if ((int)header["worldBytes"] != (int)sizeof(OrganEngine::World) || (int)header["playerBytes"] != (int)sizeof(OrganEngine::PlayerIn))
    {
        error = "this take was recorded by another version of Rysum (its layout differs); replay it with that version";
        return false;
    }
    sampleRate = (double)header["sampleRate"];
    if (auto *a = header["params"].getArray())
        for (const auto &v : *a)
            ids.add(v.toString());
    uint32_t sl = 0;
    if (!get(p, end, sl) || (size_t)(end - p) < sl)
    {
        error = "the take's state is cut short";
        return false;
    }
    state.replaceAll(p, sl);
    p += sl;

    OrganEngine::PlayerIn plin;
    int64_t t = 0;
    while ((size_t)(end - p) >= kHead)
    {
        const uint8_t type = *p++;
        uint32_t len = 0;
        get(p, end, len);
        if ((size_t)(end - p) < len)
            break; // (a take cut off at the end: what is whole is played)
        const uint8_t *q = p, *qe = p + len;
        p += len;
        if (type == 'W')
        {
            uint32_t wl = 0;
            get(q, qe, wl);
            if (wl != sizeof(OrganEngine::World) || (size_t)(qe - q) < wl)
            {
                error = "the take's world does not fit this version";
                return false;
            }
            world = std::make_unique<OrganEngine::World>();
            std::memcpy(world.get(), q, wl);
        }
        else if (type == 'B')
        {
            Block b;
            uint32_t n = 0;
            get(q, qe, n);
            b.n = (int)n;
            b.start = t;
            uint8_t tag = 0;
            while (get(q, qe, tag) && tag != 0)
            {
                if (tag == 1)
                    get(q, qe, plin);
                else if (tag == 2)
                {
                    uint32_t c = 0;
                    get(q, qe, c);
                    for (uint32_t i = 0; i < c; ++i)
                    {
                        uint32_t ix = 0;
                        float v = 0;
                        get(q, qe, ix);
                        get(q, qe, v);
                        b.params.push_back({(int)ix, v});
                    }
                }
                else if (tag == 3)
                {
                    uint32_t c = 0;
                    get(q, qe, c);
                    for (uint32_t i = 0; i < c; ++i)
                    {
                        uint32_t at = 0;
                        uint16_t nb = 0;
                        get(q, qe, at);
                        get(q, qe, nb);
                        if ((size_t)(qe - q) < nb)
                            break;
                        b.midi.addEvent(q, nb, (int)at);
                        q += nb;
                    }
                }
                else if (tag == 4)
                {
                    uint32_t c = 0;
                    get(q, qe, c);
                    for (uint32_t i = 0; i < c; ++i)
                    {
                        Act a;
                        int32_t ai = 0, s = 0, k = 0;
                        uint32_t ng = 0;
                        get(q, qe, ai);
                        get(q, qe, s);
                        get(q, qe, k);
                        get(q, qe, a.vx);
                        get(q, qe, a.vy);
                        get(q, qe, a.vz);
                        get(q, qe, a.amount);
                        get(q, qe, ng);
                        a.act = ai;
                        a.stop = s;
                        a.key = k;
                        for (uint32_t j = 0; j < ng; ++j)
                        {
                            OrganEngine::TapGo g;
                            get(q, qe, g);
                            a.gos.push_back(g);
                        }
                        b.acts.push_back(std::move(a));
                    }
                }
                else
                    break;
            }
            b.plin = plin;
            t += b.n;
            maxBlock = juce::jmax(maxBlock, b.n);
            blocks.push_back(std::move(b));
        }
        else if (type == 'K')
        {
            Key k;
            uint32_t c = 0;
            get(q, qe, k.end);
            get(q, qe, k.hash);
            get(q, qe, c);
            for (uint32_t i = 0; i < c; ++i)
            {
                uint8_t s = 0, kk = 0;
                float fv[6]{};
                get(q, qe, s);
                get(q, qe, kk);
                for (auto &x : fv)
                    get(q, qe, x);
                k.bodies.push_back({(int)s, (int)kk, fv[0], fv[1], fv[2], fv[3], fv[4], fv[5]});
            }
            keys.push_back(std::move(k));
        }
    }
    samples = t;
    if (world == nullptr || blocks.empty())
    {
        error = "the take is empty";
        return false;
    }
    return true;
}

int Take::blockAt(int64_t t) const
{
    if (blocks.empty())
        return -1;
    auto it = std::upper_bound(blocks.begin(), blocks.end(), t, [](int64_t v, const Block &b) { return v < b.start; });
    return juce::jlimit(0, (int)blocks.size() - 1, (int)(it - blocks.begin()) - 1);
}

// ---------------------------------------------------------------------------
// replaying
// ---------------------------------------------------------------------------
TakePlayer::TakePlayer(const Take &t, juce::AudioProcessor &pr, std::function<std::atomic<float> *(const juce::String &)> rawFor)
    : take(t), proc(pr)
{
    std::map<juce::String, juce::RangedAudioParameter *> byId;
    for (auto *p : proc.getParameters())
        if (auto *r = dynamic_cast<juce::RangedAudioParameter *>(p))
            byId[r->getParameterID()] = r;
    map.resize((size_t)take.ids.size());
    for (int i = 0; i < take.ids.size(); ++i)
    {
        auto it = byId.find(take.ids[i]);
        if (it == byId.end())
            continue;
        map[(size_t)i].param = it->second;
        map[(size_t)i].raw = rawFor ? rawFor(take.ids[i]) : nullptr;
    }
}

void TakePlayer::set(int index, float v)
{
    if (index < 0 || index >= (int)map.size() || map[(size_t)index].param == nullptr)
        return;
    auto &m = map[(size_t)index];
    if (m.raw != nullptr)
    {
        if (m.raw->load() != v)
            m.param->setValueNotifyingHost(m.param->convertTo0to1(v));
        m.raw->store(v); // (exactly the value the audio thread read then)
    }
    else
        m.param->setValueNotifyingHost(v);
}

void TakePlayer::applyBaseline()
{
    if (!take.blocks.empty())
        for (const auto &[i, v] : take.blocks.front().params)
            set(i, v);
}

void TakePlayer::prepareBlock(int b)
{
    current = juce::jlimit(0, (int)take.blocks.size() - 1, b);
    if (holding)
        return;
    for (const auto &[i, v] : take.blocks[(size_t)current].params)
        set(i, v);
}

void TakePlayer::blockStart(OrganEngine &engine) noexcept
{
    if (current < 0)
        return;
    const auto &b = take.blocks[(size_t)current];
    engine.plin = b.plin;
    engine.plinLatched = true;
    engine.plin.lenReset = holding ? 0 : b.plin.lenReset;
    if (holding)
        return;
    for (const auto &a : b.acts)
    {
        for (const auto &g : a.gos)
            if (g.s >= 0 && g.s < kNumStops && g.k >= 0 && g.k < kNumKeys)
            {
                engine.goX[(size_t)g.s][(size_t)g.k] = g.x;
                engine.goY[(size_t)g.s][(size_t)g.k] = g.y;
                engine.goZ[(size_t)g.s][(size_t)g.k] = g.z;
                engine.goMask[(size_t)g.s].fetch_or((uint64_t)1 << g.k);
            }
        engine.localAct((OrganEngine::Act)a.act, a.stop, a.key, {a.vx, a.vy, a.vz}, a.amount);
    }
}

void TakePlayer::midi(juce::MidiBuffer &m) noexcept
{
    if (current < 0)
        return;
    m.clear();
    if (!holding)
        m.addEvents(take.blocks[(size_t)current].midi, 0, -1, 0);
}

bool TakePlayer::blockEnd(const OrganEngine &engine)
{
    if (current < 0 || holding)
        return true;
    const auto &b = take.blocks[(size_t)current];
    const int64_t end = b.start + b.n;
    bool ok = true;
    while (nextKey < take.keys.size() && take.keys[nextKey].end <= end)
    {
        if (checkKeys && take.keys[nextKey].end == end)
        {
            ++compared;
            if (engine.bodyHash() != take.keys[nextKey].hash)
            {
                ok = false;
                if (firstBad < 0)
                    firstBad = (int)nextKey;
            }
        }
        ++nextKey;
    }
    return ok;
}
} // namespace rysum
