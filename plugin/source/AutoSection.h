#pragma once

#include "Automation.h"

// ===========================================================================
// Verlauf: a section of the clock taken out of all lanes at once - copied, cut (the gap closes), pasted (the rest
// moves back, or what is there gives way), doubled, emptied. Pure functions of the set of lanes, without the page.
//
// A curve is cut where the section begins and ends without changing it: a line by a point on it, a wave and a
// jitter with their phase, a step by itself, a staircase by its own steps; a bend keeps its head exactly and gets
// its rest in up to four pieces. Points that were only needed for a cut go again when nothing has changed there.
// Lanes that repeat, run backwards or start with every key have no single place on the clock: they stay as they are.
// ===========================================================================
namespace rysum
{
/** what a section holds: per lane its curve, times in beats of the clock from the section's start */
struct AutoClip
{
    struct Item
    {
        AutoLane lane; // the lane it came from; its pts are the curve (never empty, the first at 0)
        float end = 0.0f; // the value the curve has reached at the section's end
    };
    double length = 0.0;
    std::vector<Item> items;
    std::vector<AutoMarker> markers;
    bool valid() const noexcept { return length > 0.0; }
};

struct AutoSectionResult
{
    int lanes = 0;   // changed (or copied)
    int fixed = 0;   // left alone: they repeat, run backwards or start with every key
    int noRoom = 0;  // lanes of the clip there was no room for
};

/** a lane without one place on the clock for each of its times */
inline bool autoLaneFloats(const AutoLane &l) noexcept { return l.loop || l.reverse || l.perNote; }

namespace autosection
{
constexpr double kSame = 1.0e-6;   // beats: the same time
constexpr double kBeside = 1.0e-3; // a jump: the old value holds until so shortly before
struct P
{
    AutoPoint p;
    bool helper = false; // made by a cut
};
using Pts = std::vector<P>;
struct Piece
{
    Pts pts;          // times from the piece's start, the first at 0
    float end = 0.0f; // the value at its end, coming from the left
};

inline Pts wrap(const std::vector<AutoPoint> &v)
{
    Pts o;
    for (const auto &p : v)
    {
        o.push_back({p, false});
        // (what its place in the lane has diced stays with it)
        if (p.salt < 0 && (p.shape == asJitter || p.chance < 1.0f || p.vary > 0.0f))
            o.back().p.salt = (int)o.size() - 1;
    }
    return o;
}
inline int find(const Pts &v, double t)
{
    int f = -1;
    for (int i = 0; i < (int)v.size(); ++i)
        if (v[(size_t)i].p.t <= t + kSame)
            f = i;
    return f;
}
inline float line(const AutoPoint &a, const AutoPoint &b, double t)
{
    const float u = (float)juce::jlimit(0.0, 1.0, (t - a.t) / juce::jmax(1.0e-9, b.t - a.t));
    return a.v + (b.v - a.v) * autoBend(u, a.bend);
}

/** a point at t, the curve stays as it is */
inline void split(Pts &v, double t)
{
    if (v.empty())
        return;
    const int i = find(v, t);
    AutoPoint q;
    q.t = t;
    if (i < 0)
    {
        q.v = v.front().p.v;
        v.insert(v.begin(), {q, true});
        return;
    }
    auto &a = v[(size_t)i].p;
    if (std::abs(a.t - t) <= kSame)
        return;
    if (i + 1 == (int)v.size())
    {
        q.v = a.v;
        a.shape = asStep; // (the last point holds; with one after it only a step does)
        a.bend = 0.0f;
        v.push_back({q, true});
        return;
    }
    const AutoPoint b = v[(size_t)i + 1].p, a0 = a;
    if (a0.shape == asStairs)
    {
        // its own steps, one point each
        const double span = b.t - a0.t;
        const int n = juce::jlimit(1, 512, juce::roundToInt(a0.rate * (float)span));
        Pts steps;
        for (int k = 0; k < n; ++k)
        {
            AutoPoint s = a0;
            s.t = a0.t + span * k / n;
            s.v = autoSegment(a0, &b, a0.t + span * (k + 0.5) / n, i);
            s.shape = asStep;
            s.bend = 0.0f;
            if (k > 0)
                s.vary = 0.0f;
            steps.push_back({s, k > 0});
        }
        steps.front().helper = v[(size_t)i].helper;
        v.erase(v.begin() + i);
        v.insert(v.begin() + i, steps.begin(), steps.end());
        split(v, t);
        return;
    }
    q = a0;
    q.vary = 0.0f;
    q.t = t;
    if (a0.shape == asStep)
    {
        v.insert(v.begin() + i + 1, {q, true});
        return;
    }
    q.phase = a0.phase + (t - a0.t);
    q.v = line(a0, b, t);
    if (std::abs(a0.bend) < 1.0e-3f || std::abs(b.v - q.v) < 1.0e-4f)
    {
        q.bend = 0.0f;
        v.insert(v.begin() + i + 1, {q, true});
        return;
    }
    // the rest of a bent line is no bent line itself: a bend through its middle, in as many pieces as it takes
    for (int n = 1; n <= 4; n *= 2)
    {
        Pts rest;
        float worst = 0.0f;
        for (int k = 0; k < n; ++k)
        {
            AutoPoint s = q;
            s.t = t + (b.t - t) * k / n;
            const double e = t + (b.t - t) * (k + 1) / n;
            s.v = line(a0, b, s.t);
            s.phase = a0.phase + (s.t - a0.t);
            AutoPoint to = b;
            to.t = e;
            to.v = line(a0, b, e);
            const float d = to.v - s.v, mid = std::abs(d) > 1.0e-6f ? (line(a0, b, 0.5 * (s.t + e)) - s.v) / d : 0.5f;
            s.bend = mid > 1.0e-6f && mid < 1.0f - 1.0e-6f
                         ? juce::jlimit(-1.0f, 1.0f, -std::log2(std::log(mid) / std::log(0.5f)) / 3.0f)
                         : 0.0f;
            for (int j = 1; j < 8; ++j)
                worst = juce::jmax(worst, std::abs(line(s, to, s.t + (e - s.t) * j / 8) - line(a0, b, s.t + (e - s.t) * j / 8)));
            rest.push_back({s, true});
        }
        if (worst < 0.004f || n == 4)
        {
            v.insert(v.begin() + i + 1, rest.begin(), rest.end());
            return;
        }
    }
}

/** the curve between a and b (v not empty) */
inline Piece between(Pts v, double a, double b)
{
    Piece out;
    if (v.empty() || b - a <= kSame)
        return out;
    split(v, a);
    split(v, b);
    for (const auto &x : v)
        if (x.p.t >= a - kSame && x.p.t < b - kSame)
        {
            auto y = x;
            y.p.t = juce::jmax(0.0, y.p.t - a);
            out.pts.push_back(y);
        }
    for (const auto &x : v)
        if (x.p.t >= b - kSame)
        {
            out.end = x.p.v;
            break;
        }
    if (out.pts.back().p.shape == asStep)
        out.end = out.pts.back().p.v;
    return out;
}
/** the curve from a on, to its last point */
inline Pts after(Pts v, double a)
{
    if (v.empty())
        return v;
    if (a >= v.back().p.t - kSame)
    {
        auto last = v.back();
        last.helper = last.helper || a > last.p.t + kSame;
        last.p.t = 0.0;
        return {last};
    }
    split(v, a);
    Pts out;
    for (auto x : v)
        if (x.p.t >= a - kSame)
        {
            x.p.t = juce::jmax(0.0, x.p.t - a);
            out.push_back(x);
        }
    return out;
}

struct Builder
{
    Pts out;
    float end = 0.0f;
    void join(const Pts &p, double at)
    {
        if (p.empty())
            return;
        if (!out.empty() && out.back().p.shape != asStep && std::abs(end - p.front().p.v) > 1.0e-4f)
        {
            // the curve arrives, then it jumps
            AutoPoint q;
            q.t = juce::jmax(at - kBeside, 0.5 * (out.back().p.t + at));
            q.v = end;
            q.shape = asStep;
            out.push_back({q, true});
        }
        for (auto x : p)
        {
            x.p.t += at;
            out.push_back(x);
        }
        out[out.size() - p.size()].helper = true; // (the joint's own point goes again when the curve runs straight through it)
    }
    void add(const Piece &p, double at)
    {
        join(p.pts, at);
        if (!p.pts.empty())
            end = p.end;
    }
    /** the lane's points; what a cut left behind goes where it changes nothing */
    std::vector<AutoPoint> finish()
    {
        auto plain = [](const AutoPoint &p) { return p.chance >= 1.0f && p.every <= 1 && p.vary <= 0.0f; };
        auto near = [](double a, double b, double by) { return std::abs(a - b) < by; };
        // (the point beside a jump that is none any more)
        for (int i = (int)out.size() - 2; i >= 0; --i)
        {
            const auto &x = out[(size_t)i].p, &n = out[(size_t)i + 1].p;
            if (x.shape == asStep && plain(x) && n.t > x.t && n.t - x.t < 1.01 * kBeside && near(x.v, n.v, 1.0e-4))
                out.erase(out.begin() + i);
        }
        for (int i = (int)out.size() - 1; i >= 0 && out.size() > 1; --i)
        {
            const auto &x = out[(size_t)i];
            if (!x.helper || !plain(x.p))
                continue;
            const auto *n = i + 1 < (int)out.size() ? &out[(size_t)i + 1].p : nullptr;
            const auto *q = i > 0 ? &out[(size_t)i - 1].p : nullptr;
            const bool flat = x.p.shape == asCurve || x.p.shape == asStep;
            bool go = false;
            if (q == nullptr)
                go = flat && near(x.p.v, n->v, 1.0e-5);
            else if (n == nullptr)
                go = near(x.p.v, q->v, 1.0e-5) && plain(*q);
            else if (plain(*q) && q->shape == x.p.shape)
            {
                if (x.p.shape == asStep)
                    go = near(x.p.v, q->v, 1.0e-5);
                else if (x.p.shape != asStairs && std::abs(q->bend) < 1.0e-3f && std::abs(x.p.bend) < 1.0e-3f)
                    go = near(q->v + (n->v - q->v) * (x.p.t - q->t) / juce::jmax(1.0e-9, n->t - q->t), x.p.v, 2.0e-5) &&
                         (x.p.shape == asCurve || (near(x.p.phase, q->phase + (x.p.t - q->t), 1.0e-4) && near(x.p.rate, q->rate, 1.0e-4) &&
                                                   near(x.p.depth, q->depth, 1.0e-4)));
            }
            if (go)
                out.erase(out.begin() + i);
        }
        std::vector<AutoPoint> r;
        for (const auto &x : out)
            r.push_back(x.p);
        return r;
    }
};
/** times stretched by k, what counts per beat with them */
inline void stretch(std::vector<AutoPoint> &v, double k)
{
    for (auto &p : v)
    {
        p.t *= k;
        p.phase *= k;
        p.rate = (float)((double)p.rate / k);
    }
}
inline double local(const AutoLane &l, double beat) { return (beat - l.offset) * (double)l.speed; }
/** the lane's curve up to 'at' (its own time) */
inline Builder upTo(const AutoLane &l, double at)
{
    Builder b;
    const double lo = juce::jmin(l.pts.front().t, local(l, 0.0));
    if (at - lo > kSame)
    {
        b.add(between(wrap(l.pts), lo, at), lo);
    }
    return b;
}
inline float valueAt(const AutoLane &l, double at)
{
    return after(wrap(l.pts), juce::jmax(at, l.pts.front().t)).front().p.v;
}
} // namespace autosection

inline AutoClip autoSectionCopy(const AutoSet &s, double a, double b, AutoSectionResult *r = nullptr)
{
    AutoClip c;
    if (b - a <= 1.0e-4)
        return c;
    c.length = b - a;
    for (const auto &l : s.lanes)
    {
        if (l.pts.empty())
            continue;
        if (autoLaneFloats(l))
        {
            if (r != nullptr)
                ++r->fixed;
            continue;
        }
        using namespace autosection;
        const auto p = between(wrap(l.pts), local(l, a), local(l, b));
        AutoClip::Item it;
        it.lane = l;
        it.lane.pts.clear();
        for (const auto &x : p.pts)
            it.lane.pts.push_back(x.p);
        stretch(it.lane.pts, 1.0 / (double)l.speed);
        it.end = p.end;
        c.items.push_back(std::move(it));
        if (r != nullptr)
            ++r->lanes;
    }
    for (const auto &m : s.markers)
        if (m.beat >= a - 1.0e-6 && m.beat < b - 1.0e-6)
            c.markers.push_back({m.beat - a, m.name});
    return c;
}

/** the section goes, what follows moves up to its start */
inline AutoSectionResult autoSectionRemove(AutoSet &s, double a, double b)
{
    AutoSectionResult r;
    if (b - a <= 1.0e-4)
        return r;
    for (auto &l : s.lanes)
    {
        if (l.pts.empty())
            continue;
        if (autoLaneFloats(l))
        {
            ++r.fixed;
            continue;
        }
        using namespace autosection;
        const double la = local(l, a), lb = local(l, b);
        auto u = upTo(l, la);
        u.join(after(wrap(l.pts), lb), la);
        l.pts = u.finish();
        ++r.lanes;
    }
    std::vector<AutoMarker> m;
    for (auto &x : s.markers)
        if (x.beat < a - 1.0e-6)
            m.push_back(x);
        else if (x.beat >= b - 1.0e-6)
            m.push_back({x.beat - (b - a), x.name});
    s.markers = std::move(m);
    return r;
}

/** the points in the section go: a straight line across it (where the lane jumps in steps, its value holds) */
inline AutoSectionResult autoSectionClear(AutoSet &s, double a, double b)
{
    AutoSectionResult r;
    if (b - a <= 1.0e-4)
        return r;
    for (auto &l : s.lanes)
    {
        if (l.pts.empty())
            continue;
        if (autoLaneFloats(l))
        {
            ++r.fixed;
            continue;
        }
        using namespace autosection;
        const double la = local(l, a), lb = local(l, b);
        const auto inside = between(wrap(l.pts), la, lb);
        const auto rest = after(wrap(l.pts), lb);
        auto u = upTo(l, la);
        Piece p;
        AutoPoint q;
        q.v = inside.pts.front().p.v;
        q.shape = inside.pts.front().p.shape == asStep ? asStep : asCurve;
        p.pts.push_back({q, true});
        p.end = q.shape == asStep ? q.v : inside.end;
        u.add(p, la);
        u.join(rest, lb);
        l.pts = u.finish();
        ++r.lanes;
    }
    return r;
}

/** a clip at a place: 'insert' = what is there moves back by its length, else it gives way. A clip without lanes is
    empty time: every lane holds its value. Lanes the set does not have yet come into being. */
inline AutoSectionResult autoSectionPaste(AutoSet &s, const AutoClip &c, double at, bool insert)
{
    AutoSectionResult r;
    if (!c.valid())
        return r;
    using namespace autosection;
    std::vector<char> used(c.items.size(), 0);
    for (auto &l : s.lanes)
    {
        int found = -1;
        for (int i = 0; i < (int)c.items.size() && found < 0; ++i)
            if (!used[(size_t)i] && c.items[(size_t)i].lane.paramId == l.paramId && c.items[(size_t)i].lane.stop == l.stop)
                found = i;
        if (found >= 0)
            used[(size_t)found] = 1;
        if (autoLaneFloats(l))
        {
            r.fixed += found >= 0 || !l.pts.empty() ? 1 : 0;
            continue;
        }
        if (found < 0 && (!insert || l.pts.empty()))
            continue;
        const double la = local(l, at), len = c.length * (double)l.speed;
        Piece p;
        if (found >= 0)
        {
            auto pts = c.items[(size_t)found].lane.pts;
            stretch(pts, (double)l.speed);
            p.pts = wrap(pts);
            p.end = c.items[(size_t)found].end;
        }
        else
        {
            AutoPoint hold;
            hold.v = valueAt(l, la);
            hold.shape = asStep;
            p.pts.push_back({hold, true});
            p.end = hold.v;
        }
        Builder u;
        if (!l.pts.empty())
            u = upTo(l, la);
        u.add(p, la);
        if (!l.pts.empty())
            u.join(after(wrap(l.pts), insert ? la : la + len), la + len);
        else
        {
            AutoPoint e;
            e.v = p.end;
            u.join({{e, true}}, la + len);
        }
        l.pts = u.finish();
        ++r.lanes;
    }
    for (size_t i = 0; i < c.items.size(); ++i)
    {
        if (used[i])
            continue;
        if ((int)s.lanes.size() >= kMaxAutoLanes)
        {
            ++r.noRoom;
            continue;
        }
        AutoLane l = c.items[i].lane;
        l.speed = 1.0f;
        l.offset = 0.0;
        l.armed = l.solo = false;
        Builder u;
        Piece p;
        p.pts = wrap(l.pts);
        p.end = c.items[i].end;
        u.add(p, at);
        AutoPoint e;
        e.v = p.end;
        u.join({{e, true}}, at + c.length);
        l.pts = u.finish();
        s.lanes.push_back(std::move(l));
        ++r.lanes;
    }
    if (insert)
    {
        for (auto &m : s.markers)
            if (m.beat >= at - 1.0e-6)
                m.beat += c.length;
        for (const auto &m : c.markers)
            s.markers.push_back({m.beat + at, m.name});
        std::stable_sort(s.markers.begin(), s.markers.end(), [](const AutoMarker &x, const AutoMarker &y) { return x.beat < y.beat; });
    }
    return r;
}
} // namespace rysum
