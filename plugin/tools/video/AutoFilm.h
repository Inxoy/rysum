#pragma once
// The camera of a film made from a recording (RysumVideo --film): nobody writes a score for it, so it is composed here
// from the notes, from where the pipes stand and from what the room lets one see. Five manners:
//   ruhig    one long way through the room, no cut
//   rundgang around the pipes, to and fro, no cut
//   konzert  as a concert is filmed: the whole, a side, the pipes that sound, the depth of the room; it cuts where the
//            music breathes (a rest, a bass that enters, a chord), never at a fixed beat
//   nah      close to the pipes, each shot with one that sounds in it
//   platz    from the listener's place, hardly moving
#include "FilmScore.h"

namespace rysum::film
{
struct AutoNote
{
    double on = 0, off = 0;
    int note = 60, stop = 0, key = 0; // (the pipe that is shown for it)
};

/** the place a film is made in, in metres of the Saal */
struct AutoStage
{
    V3 room{10, 20, 8};  // its size
    V3 lo, hi;           // the pipes
    V3 listener{5, 5, 1.6f};
    std::function<bool(V3, V3)> sees; // nothing stands between the two
};

struct AutoFilm
{
    juce::String manner = "konzert", look = "photo";
    double seconds = 60;
    float aspect = 16.0f / 9.0f; // width by height
    std::vector<AutoNote> notes;
    AutoStage st;

    std::vector<Shot> compose() const
    {
        Cam c(*this);
        if (manner == "ruhig")
            return {c.calm()};
        if (manner == "rundgang")
            return {c.around()};
        if (manner == "platz")
            return {c.seat()};
        return c.cuts(manner == "nah");
    }

    /** where the music lets a cut fall: the onsets, with what speaks for each */
    std::vector<std::pair<double, float>> breaths() const
    {
        std::vector<std::pair<double, float>> out;
        double lastOff = 0.0, lastOn = -10.0;
        for (size_t i = 0; i < notes.size();)
        {
            size_t j = i;
            int low = 127, count = 0;
            double off = 0.0;
            for (; j < notes.size() && notes[j].on < notes[i].on + 0.06; ++j)
            {
                low = juce::jmin(low, notes[j].note);
                off = juce::jmax(off, notes[j].off);
                ++count;
            }
            const double t = notes[i].on;
            const float rest = (float)juce::jlimit(0.0, 2.0, t - lastOff), wait = (float)juce::jlimit(0.0, 2.0, t - lastOn);
            out.push_back({t, 2.0f * rest + 0.6f * wait + 0.25f * (float)juce::jmin(5, count - 1) + (low < 48 ? 0.5f : 0.0f)});
            lastOff = juce::jmax(lastOff, off);
            lastOn = t;
            i = j;
        }
        return out;
    }

    /** the cuts of a film with shots of about this length, from 0 */
    std::vector<double> cutTimes(double about) const
    {
        std::vector<double> cuts{0.0};
        const auto b = breaths();
        for (;;)
        {
            const double want = cuts.back() + about;
            if (want > seconds - 0.8 * about)
                return cuts;
            double best = want;
            float most = -1.0f;
            for (const auto &[t, w] : b)
                if (std::abs(t - want) < 0.4 * about)
                    if (const float s = w - 1.6f * (float)std::abs(t - want) / (float)about; s > most)
                    {
                        most = s;
                        best = t;
                    }
            // (just before the sound: the eye is there when it begins)
            cuts.push_back(juce::jmax(cuts.back() + 0.5 * about, best - 0.08));
        }
    }

    struct Cam
    {
        const AutoFilm &f;
        const AutoStage &s;
        V3 mid, away, aside;
        float half; // the pipes' width across the view
        explicit Cam(const AutoFilm &film) : f(film), s(film.st)
        {
            mid = (s.lo + s.hi) * 0.5f;
            V3 d{s.listener.x - mid.x, s.listener.y - mid.y, 0.0f};
            if (dot(d, d) < 2.0f)
                d = mid.y > 0.5f * s.room.y ? V3{0, -1, 0} : V3{0, 1, 0}; // (one stands among them: towards the longer side)
            away = normalised(d);
            aside = {-away.y, away.x, 0.0f};
            half = juce::jmax(0.6f, 0.5f * (std::abs(aside.x) * (s.hi.x - s.lo.x) + std::abs(aside.y) * (s.hi.y - s.lo.y)));
        }
        /** the angle is across the picture: a tall one needs a wider step back, not a wider lens */
        float wide(float fov) const { return f.aspect >= 1.0f ? fov : fov * (0.62f + 0.38f * f.aspect); }
        float distance(float fov, float fill) const
        {
            const float t = std::tan(juce::degreesToRadians(0.5f * wide(fov)));
            const float tall = 0.5f * (s.hi.z - s.lo.z + 0.6f) * f.aspect / t; // (and the height has to go in)
            return juce::jmax(1.8f, juce::jmax(half / t, tall) / fill);
        }
        V3 inside(V3 p) const
        {
            return {juce::jlimit(0.7f, juce::jmax(0.7f, s.room.x - 0.7f), p.x), juce::jlimit(0.7f, juce::jmax(0.7f, s.room.y - 0.7f), p.y),
                    juce::jlimit(0.5f, juce::jmax(0.5f, s.room.z - 0.6f), p.z)};
        }
        bool free(V3 eye, V3 at) const { return !s.sees || s.sees(eye, at); }
        /** nothing within half a metre of the camera: it stands in no column and brushes none */
        bool room(V3 p) const
        {
            for (int i = 0; s.sees && i < 8; ++i)
            {
                const float a = juce::MathConstants<float>::twoPi * (float)i / 8.0f;
                if (!s.sees(p, p + V3{0.5f * std::cos(a), 0.5f * std::sin(a), 0.0f}))
                    return false;
            }
            return true;
        }
        /** the camera can go straight from one to the other */
        bool way(V3 a, V3 b) const
        {
            const V3 d{b.x - a.x, b.y - a.y, 0.0f};
            const float l = std::sqrt(dot(d, d));
            if (l < 0.05f || !s.sees)
                return true;
            const V3 side{-d.y / l * 0.4f, d.x / l * 0.4f, 0.0f};
            return s.sees(a, b) && s.sees(a + side, b + side) && s.sees(a - side, b - side);
        }
        /** how much of the pipes' row one sees from there, 0 .. 1 (the middle counts double) */
        float seen(V3 eye) const
        {
            float n = 0.0f, all = 0.0f;
            for (int i = -4; i <= 4; ++i)
            {
                const float w = std::abs(i) < 2 ? 2.0f : 1.0f;
                all += w;
                n += free(eye, mid + aside * (half * 0.95f * (float)i / 4.0f)) ? w : 0.0f;
            }
            return n / all;
        }
        /** a place to look at the pipes from: about at this distance and angle from the listener's side, there where most of
            them can be seen; with 'from' one the camera can reach from there in a straight line */
        V3 place(float dist, float angle, float height, const V3 *from = nullptr) const
        {
            float most = -1.0e9f;
            V3 best = from != nullptr ? *from : inside({mid.x + away.x * dist * 0.6f, mid.y + away.y * dist * 0.6f, height});
            for (int i = -6; i <= 6; ++i)
                for (float u = 1.25f; u > 0.42f; u -= 0.09f)
                {
                    const float turn = angle + 7.0f * (float)i, a = juce::degreesToRadians(turn), d = dist * u;
                    const V3 dir = away * std::cos(a) + aside * std::sin(a);
                    const V3 want{mid.x + dir.x * d, mid.y + dir.y * d, height}, p = inside(want), off = p - want;
                    if (std::abs(turn) > 75.0f || dot(off, off) > 0.5f || !room(p) || (from != nullptr && !way(*from, p)))
                        continue;
                    const float worth = 2.0f * seen(p) - 0.9f * std::abs(u - 1.0f) - 0.012f * std::abs(7.0f * (float)i);
                    if (worth > most)
                    {
                        most = worth;
                        best = p;
                    }
                }
            return best;
        }
        static CamKey key(double t, V3 eye, V3 at, float fov)
        {
            CamKey k;
            k.t = t;
            k.eye.p = eye;
            k.at.p = at;
            k.fov = fov;
            return k;
        }
        Shot shot(double from, Shot::Ease e) const
        {
            Shot q;
            q.from = from;
            q.look = f.look;
            q.ease = e;
            return q;
        }
        float eyeHeight(float over = 0.0f) const { return juce::jlimit(1.2f, juce::jmax(1.3f, s.room.z - 0.8f), 1.7f + over); }

        Shot calm() const
        {
            // far, then nearer from one side and from the other, near at the end; a new place every half minute
            const float fov = wide(52.0f), D = distance(52.0f, 0.95f);
            const int n = juce::jmax(2, juce::roundToInt(f.seconds / 30.0) + 1);
            auto q = shot(0.0, n == 2 ? Shot::smooth : Shot::glide);
            V3 last{};
            for (int i = 0; i < n; ++i)
            {
                const float u = (float)i / (float)(n - 1);
                const float far = 2.0f - 1.25f * std::pow(u, 0.8f), side = i == 0 ? 0.0f : (i % 2 == 1 ? 24.0f : -20.0f);
                last = place(D * far, side, eyeHeight(0.9f * (1.0f - u)), i > 0 ? &last : nullptr);
                q.keys.push_back(key(f.seconds * u, last, mid, fov));
            }
            return q;
        }
        Shot around() const
        {
            // the widest arc that touches nothing; from it the one on which most of the pipes are seen
            const float fov = wide(60.0f), D = distance(60.0f, 0.95f);
            const auto at = [&](float R, float reach, float phase)
            {
                const float t = juce::degreesToRadians(reach) * std::sin(phase);
                const V3 dir = away * std::cos(t) + aside * std::sin(t);
                return V3{mid.x + dir.x * R, mid.y + dir.y * R, eyeHeight(0.4f - 0.4f * std::cos(phase))};
            };
            float bestR = 0.5f * D, bestReach = 6.0f, most = -1.0f;
            for (float reach = 66.0f; reach > 5.0f; reach -= 10.0f)
                for (float R = 1.3f * D; R > 0.4f * D; R -= 0.06f * D)
                {
                    float sum = 0.0f;
                    bool ok = true;
                    constexpr int n = 24;
                    for (int i = 0; i < n && ok; ++i)
                    {
                        const float x = juce::MathConstants<float>::pi * ((float)i / (float)(n - 1) - 0.5f);
                        const V3 p = at(R, reach, x), off = inside(p) - p;
                        ok = dot(off, off) < 1.0e-4f && room(p) && (i == 0 || way(at(R, reach, x - juce::MathConstants<float>::pi / (float)(n - 1)), p));
                        sum += seen(p) / (float)n;
                    }
                    const float worth = 2.0f * sum + 0.014f * reach - 0.8f * std::abs(R / D - 1.0f);
                    if (ok && worth > most)
                    {
                        most = worth;
                        bestR = R;
                        bestReach = reach;
                    }
                }
            auto q = shot(0.0, Shot::glide);
            const double turn = juce::jlimit(30.0, 110.0, juce::jmin(1.0, 0.25 + bestReach / 80.0) * juce::jmax(45.0, f.seconds)); // (once to and fro)
            const int n = juce::jmax(3, (int)std::ceil(f.seconds / 2.5) + 1);
            for (int i = 0; i < n; ++i)
            {
                const double t = f.seconds * i / (n - 1);
                q.keys.push_back(key(t, inside(at(bestR, bestReach, (float)(juce::MathConstants<double>::twoPi * t / turn))), mid, fov));
            }
            return q;
        }
        Shot seat() const
        {
            auto q = shot(0.0, Shot::smooth);
            V3 eye = inside({s.listener.x, s.listener.y, juce::jmax(1.3f, s.listener.z)});
            const V3 d{eye.x - mid.x, eye.y - mid.y, 0.0f};
            if (dot(d, d) < 4.0f || seen(eye) < 0.4f)
                eye = place(distance(60.0f, 0.95f), 0.0f, eyeHeight());
            q.keys.push_back(key(0.0, eye, mid, wide(60.0f)));
            q.keys.push_back(key(f.seconds, eye, mid, wide(50.0f)));
            return q;
        }

        /** the note one would look at between a and b: held long, and not what was shown last */
        const AutoNote *lead(double a, double b, int notNote) const
        {
            const AutoNote *best = nullptr;
            double most = 0.0;
            for (const auto &n : f.notes)
            {
                const double held = juce::jmin(n.off, b) - juce::jmax(n.on, a);
                if (held <= 0.0)
                    continue;
                const double w = held * (n.note == notNote ? 0.3 : 1.0) * (n.on < a + 1.0 ? 1.4 : 1.0);
                if (w > most)
                {
                    most = w;
                    best = &n;
                }
            }
            return best;
        }
        /** close to one pipe, going with it */
        Shot close(double a, double b, const AutoNote &n, int count) const
        {
            auto q = shot(a, Shot::linear);
            const float side = count % 2 == 0 ? 0.7f : -0.7f,
                        // (a long pipe wants a step back: about 2.4 m for the lowest key at 8')
                        length = 2.4f * std::pow(2.0f, (36.0f - (float)n.note) / 12.0f) * std::array<float, 8>{1, 0.5f, 0.5f, 0.25f, 0.4f, 0.25f, 1, 2}[(size_t)n.stop % 8],
                        d = juce::jmin(5.0f, juce::jmax(count % 3 == 1 ? 1.7f : 2.4f, 1.2f * length + 0.8f));
            for (int i = 0; i < 2; ++i)
            {
                CamKey k;
                k.t = i == 0 ? a : b;
                k.eye.stop = k.at.stop = n.stop;
                k.eye.key = k.at.key = n.key;
                const float drift = side * (i == 0 ? 1.0f : 0.55f);
                k.eye.p = away * (d - 0.25f * (float)i) + aside * drift + V3{0, 0, count % 3 == 2 ? -0.5f : 0.25f};
                k.at.p = {0, 0, 0.05f};
                k.fov = wide(46.0f);
                q.keys.push_back(k);
            }
            return q;
        }
        std::vector<Shot> cuts(bool near) const
        {
            std::vector<Shot> out;
            const auto t = f.cutTimes(near ? 7.0 : 10.0);
            int last = -1, closeUps = 0;
            for (size_t i = 0; i < t.size(); ++i)
            {
                const double a = t[i], b = i + 1 < t.size() ? t[i + 1] : f.seconds;
                const bool first = i == 0, end = i + 1 == t.size();
                // whole - side - close - depth - close ...; the first shows the room, the last lets go
                const int kind = first || end ? 0 : near ? (i % 5 == 4 ? 1 : 2) : std::array<int, 6>{3, 2, 1, 4, 2, 5}[(i - 1) % 6];
                const AutoNote *n = kind == 2 ? lead(a, b, last) : nullptr;
                if (n != nullptr)
                {
                    out.push_back(close(a, b, *n, closeUps++));
                    last = n->note;
                    continue;
                }
                auto q = shot(a, end && !first ? Shot::smooth : Shot::linear);
                const float s1 = i % 2 == 0 ? 1.0f : -1.0f;
                auto go = [&](float fov, float fill, float a0, float a1, float h0, float h1, float in)
                {
                    const float D = distance(fov, fill);
                    const V3 p0 = place(D, s1 * a0, eyeHeight(h0)), p1 = place(D * in, s1 * a1, eyeHeight(h1), &p0);
                    q.keys.push_back(key(a, p0, mid, wide(fov)));
                    q.keys.push_back(key(b, p1, mid, wide(fov)));
                };
                switch (kind)
                {
                case 0: go(60.0f, end && !first ? 1.0f : 0.68f, 0.0f, 6.0f, 0.3f, 0.6f, end && !first ? 1.5f : 0.75f); break;
                case 1: go(52.0f, 1.15f, 52.0f, 40.0f, -0.1f, 0.1f, 0.97f); break;      // from the side
                case 3: go(46.0f, 1.45f, 16.0f, 26.0f, 0.1f, 0.1f, 0.95f); break;         // the middle, slowly past
                case 4: go(66.0f, 0.6f, -30.0f, -22.0f, 1.4f, 0.9f, 0.94f); break;      // the depth of the room
                default: go(54.0f, 1.4f, -20.0f, -8.0f, -0.6f, -0.5f, 0.97f); break;    // from below
                }
                out.push_back(q);
            }
            return out;
        }
    };
};
} // namespace rysum::film
