// The arpeggiators: up to three, each playing only the stops given to it. The keys held are shared; each
// arpeggiator steps through them at its own step length and tempo, sounds on the steps its rhythm marks
// (hits spread over a length, as evenly as they go), and lets its notes go after its note length. A stop
// given to one is not struck by the keys themselves; the other stops play the keys as they are held.
#include "OrganEngine.h"

#include <algorithm>

namespace rysum
{
void OrganEngine::laneKeyDown(int key, int noteId, float vel) noexcept
{
    for (int i = 0; i < laneKeyCount; ++i)
        if (laneKeys[(size_t)i].key == key && laneKeys[(size_t)i].noteId == noteId)
        {
            laneKeys[(size_t)i].vel = vel; // (struck again: it keeps its place)
            return;
        }
    if (laneKeyCount < (int)laneKeys.size())
        laneKeys[(size_t)laneKeyCount++] = {key, noteId, vel};
}

void OrganEngine::laneKeyUp(int key, int noteId) noexcept
{
    for (int i = 0; i < laneKeyCount; ++i)
        if (laneKeys[(size_t)i].key == key && laneKeys[(size_t)i].noteId == noteId)
        {
            for (int j = i + 1; j < laneKeyCount; ++j)
                laneKeys[(size_t)j - 1] = laneKeys[(size_t)j];
            --laneKeyCount;
            return;
        }
}

void OrganEngine::releaseLane(int lane, int stop) noexcept
{
    for (auto &v : voices)
        if (v.active && v.held && v.lane == lane + 1 && v.previewRemain < 0 && (stop < 0 || v.stop == stop))
            releaseVoice(v);
}

void OrganEngine::laneStep(int lane, const EngineParams &p)
{
    auto &r = laneRun[(size_t)lane];
    const auto &ln = p.lanes[(size_t)lane];
    releaseLane(lane);
    const double stepBeats = arpStepBeats(ln.rate);
    r.off = -1.0;
    // the rhythm: of "length" steps, "hits" sound, spread as evenly as they go (3 of 8: x..x..x.)
    const int len = juce::jlimit(1, 16, ln.length), hits = juce::jlimit(1, len, ln.hits);
    const int pos = r.step++ % len;
    if ((pos * hits) % len >= hits)
        return;
    if (laneKeyCount <= 0)
        return;
    // the keys: low to high (as played: in the order they were struck), then the octaves above
    std::array<LaneKey, 128> keys{};
    const int nk = laneKeyCount;
    for (int i = 0; i < nk; ++i)
        keys[(size_t)i] = laneKeys[(size_t)i];
    if (ln.mode != 4)
        std::stable_sort(keys.begin(), keys.begin() + nk,
                         [](const LaneKey &a, const LaneKey &b)
                         {
                             const int pa = a.key * 128 + (a.noteId >= 0 ? (a.noteId & 127) : 0);
                             const int pb = b.key * 128 + (b.noteId >= 0 ? (b.noteId & 127) : 0);
                             return pa < pb;
                         });
    const int octaves = juce::jlimit(1, 4, ln.octaves);
    const int n = nk * octaves;
    auto strike = [&](const LaneKey &k, int octave)
    {
        int key = k.key, id = k.noteId;
        if (octave > 0)
        {
            if (id >= 0)
            {
                // free tuning: the note an octave up in the tuning, on its own pipe
                const int note = (id & 127) + 12 * octave;
                if (note > 127)
                    return;
                id = (id & ~127) | note;
                key = pipeForFreeNote(id, p);
                if (key < 0)
                    return;
            }
            else if ((key += 12 * octave) >= kNumKeys)
                return;
        }
        for (int s = 0; s < kNumStops; ++s)
            if (p.stopOn[(size_t)s] && p.stopLane[(size_t)s] == lane + 1 && stopPlays(s, k.key, k.noteId, p))
                if (auto *v = startVoice(s, key, -1, id))
                {
                    v->lane = (int8_t)(lane + 1);
                    v->velMod = k.vel;
                }
    };
    const int st = r.note++;
    auto at = [&](int j) { strike(keys[(size_t)(j % nk)], j / nk); };
    switch (ln.mode)
    {
    case 2: // down
        at(n - 1 - st % n);
        break;
    case 3: // up and down (the ends once)
    {
        const int period = juce::jmax(1, 2 * n - 2), j = st % period;
        at(j < n ? j : 2 * n - 2 - j);
        break;
    }
    case 5: // at random (not the same twice running, while there is a choice)
    {
        int j = laneRandom.nextInt(n);
        if (n > 1 && j == r.lastRandom)
            j = (j + 1) % n;
        r.lastRandom = j;
        at(j);
        break;
    }
    case 6: // the whole chord, octave after octave
    {
        const int o = st % octaves;
        for (int i = 0; i < nk; ++i)
            strike(keys[(size_t)i], o);
        break;
    }
    default: // up, as played
        at(st % n);
        break;
    }
    r.off = r.next + (double)juce::jlimit(0.05f, 1.0f, ln.gate) * stepBeats;
}

void OrganEngine::stepLanes(const EngineParams &p, double seconds)
{
    // a stop given to an arpeggiator (or taken from one): its notes so far let go; one back to the keys
    // starts on the keys held now
    for (int s = 0; s < kNumStops; ++s)
    {
        const int now = laneOwns(s, p) ? p.stopLane[(size_t)s] : 0;
        const int was = laneWas[(size_t)s];
        if (now == was)
            continue;
        laneWas[(size_t)s] = (int8_t)now;
        if (was > 0)
            releaseLane(was - 1, s);
        else
            for (auto &v : voices)
                if (v.active && v.held && v.lane == 0 && v.stop == s && v.previewRemain < 0)
                    releaseVoice(v);
        if (now == 0 && p.stopOn[(size_t)s] && p.noteSpread == 0 && p.stopArp == 0)
        {
            if (freeMode)
            {
                for (int id = 0; id < NoteTable::kSize; ++id)
                    if (freeNotes[(size_t)id].held && stopPlays(s, freeNotes[(size_t)id].key, id, p))
                        startVoice(s, freeNotes[(size_t)id].key, -1, id);
            }
            else
                for (int k = 0; k < kNumKeys; ++k)
                    if ((keyHeld[(size_t)k] || keySustained[(size_t)k]) && stopPlays(s, k, -1, p))
                        startVoice(s, k);
        }
    }

    for (int l = 0; l < 3; ++l)
    {
        auto &r = laneRun[(size_t)l];
        const auto &ln = p.lanes[(size_t)l];
        bool any = false;
        for (int s = 0; s < kNumStops; ++s)
            any = any || (p.stopOn[(size_t)s] && p.stopLane[(size_t)s] == l + 1);
        if (ln.mode <= 0 || !any || laneKeyCount == 0)
        {
            // nothing to play: its notes let go; the next key held starts it on its first step at once
            if (r.running)
                releaseLane(l);
            r = LaneRun{};
            continue;
        }
        if (!r.running)
        {
            r = LaneRun{};
            r.running = true;
        }
        const double stepBeats = arpStepBeats(ln.rate);
        if (r.off >= 0.0 && r.beats >= r.off - 1.0e-9)
        {
            releaseLane(l);
            r.off = -1.0;
        }
        for (int guard = 0; r.beats >= r.next - 1.0e-9 && guard < 64; ++guard)
        {
            laneStep(l, p);
            r.next += stepBeats;
        }
        r.beats += seconds * juce::jmax(1.0, ln.bpm) / 60.0;
    }
}
} // namespace rysum
