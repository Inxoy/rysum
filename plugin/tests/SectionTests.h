#pragma once
// The section A-B of all lanes (AutoSection.h): curves cut, moved and put together again against the curves they come
// from, and the page's own way there. RYSUM_ONLY_VERLAUF.
#include "../source/AutoSection.h"
#include "../source/VerlaufView.h"
#include <iostream>

inline void sectionTests(RysumProcessor &proc, juce::Component *page)
{
    using namespace rysum;
    int bad = 0;
    auto say = [&](const juce::String &what, bool ok)
    {
        std::cout << "section: " << what << (ok ? "  ok" : "  FAIL") << std::endl;
        bad += ok ? 0 : 1;
    };
    juce::Random rnd(4711);
    auto lane = [&](const juce::String &id, bool textures)
    {
        AutoLane l;
        l.paramId = id;
        l.speed = rnd.nextBool() ? 1.0f : 0.5f + 2.0f * rnd.nextFloat();
        l.offset = rnd.nextBool() ? 0.0 : 6.0 * rnd.nextDouble();
        const int n = 1 + rnd.nextInt(9);
        double t = rnd.nextBool() ? 0.0 : 5.0 * rnd.nextDouble();
        for (int i = 0; i < n; ++i)
        {
            AutoPoint p;
            p.t = t;
            p.v = 0.3f + 0.4f * rnd.nextFloat(); // (away from the ends: a wave is not clipped)
            p.shape = textures ? rnd.nextInt(kNumAutoShapes) : rnd.nextInt(2);
            p.bend = rnd.nextBool() ? 0.0f : 1.6f * rnd.nextFloat() - 0.8f;
            p.rate = 0.5f + 3.0f * rnd.nextFloat();
            p.depth = 0.3f * rnd.nextFloat();
            l.pts.push_back(p);
            t += rnd.nextInt(8) == 0 ? 0.0 : 0.3 + 6.0 * rnd.nextDouble();
        }
        return l;
    };
    // the largest difference between lane a at t and lane b at f(t), apart from the instants of a jump
    auto worst = [](const AutoLane &x, const AutoLane &y, double from, double to, double shift)
    {
        double w = 0.0;
        for (double t = from + 0.0137; t < to - 0.004; t += 0.0171)
        {
            const float a = autoValue(x, t), lo = autoValue(y, t + shift - 0.003), mi = autoValue(y, t + shift), hi = autoValue(y, t + shift + 0.003);
            w = juce::jmax(w, (double)juce::jmin(std::abs(a - lo), std::abs(a - mi), std::abs(a - hi)));
        }
        return w;
    };
    double wCopy = 0, wRemove = 0, wInsert = 0, wOver = 0, wClear = 0, wBack = 0;
    bool sorted = true, counts = true;
    int most = 0;
    for (int run = 0; run < 400; ++run)
    {
        AutoSet s;
        for (int i = 0; i < 4; ++i)
            s.lanes.push_back(lane("p" + juce::String(i), i > 0));
        s.markers = {{2.0, "a"}, {9.0, "b"}, {30.0, "c"}};
        const double a = rnd.nextInt(3) == 0 ? 0.0 : 12.0 * rnd.nextDouble(), b = a + 0.5 + 14.0 * rnd.nextDouble(), len = b - a, end = 60.0;
        const auto clip = autoSectionCopy(s, a, b);
        auto cut = s, ins = s, over = s, clear = s, both = s;
        autoSectionRemove(cut, a, b);
        const double at = 20.0 * rnd.nextDouble();
        autoSectionPaste(ins, clip, at, true);
        autoSectionPaste(over, clip, at, false);
        autoSectionClear(clear, a, b);
        // cut and put back where it was: the same as before
        autoSectionRemove(both, a, b);
        autoSectionPaste(both, clip, a, true);
        for (size_t i = 0; i < s.lanes.size(); ++i)
        {
            const auto &o = s.lanes[i];
            wRemove = juce::jmax(wRemove, worst(o, cut.lanes[i], 0.0, a, 0.0), worst(o, cut.lanes[i], b, end, -len));
            wInsert = juce::jmax(wInsert, worst(o, ins.lanes[i], 0.0, at, 0.0), worst(o, ins.lanes[i], at, end, len));
            wCopy = juce::jmax(wCopy, worst(o, ins.lanes[i], a, b, at - a));
            wOver = juce::jmax(wOver, worst(o, over.lanes[i], 0.0, at, 0.0), worst(o, over.lanes[i], at + len, end, 0.0), worst(o, over.lanes[i], a, b, at - a));
            wClear = juce::jmax(wClear, worst(o, clear.lanes[i], 0.0, a, 0.0), worst(o, clear.lanes[i], b, end, 0.0));
            wBack = juce::jmax(wBack, worst(o, both.lanes[i], 0.0, end, 0.0));
            for (const auto *l : {&cut.lanes[i], &ins.lanes[i], &over.lanes[i], &clear.lanes[i], &both.lanes[i]})
                for (size_t k = 1; k < l->pts.size(); ++k)
                    sorted = sorted && l->pts[k].t >= l->pts[k - 1].t;
            most = juce::jmax(most, (int)both.lanes[i].pts.size() - (int)o.pts.size());
        }
        int inside = 0;
        for (const auto &m : s.markers)
            inside += m.beat >= a && m.beat < b ? 1 : 0;
        counts = counts && (int)cut.markers.size() == 3 - inside && (int)both.markers.size() == 3 && (int)ins.markers.size() == 3 + inside;
    }
    auto n4 = [](double v) { return juce::String(v, 5); };
    say("400 random sets, the largest difference: copied " + n4(wCopy) + ", around a cut " + n4(wRemove) + ", around an insertion " + n4(wInsert) + ", pasted over " + n4(wOver) +
            ", around a cleared one " + n4(wClear) + ", cut and put back " + n4(wBack),
        juce::jmax(juce::jmax(wCopy, wRemove, wInsert), juce::jmax(wOver, wClear, wBack)) < 0.012);
    say("the points stay in order, the markers go along; cut and put back leaves at most " + juce::String(most) + " points more", sorted && counts);

    // nothing cut, nothing left behind
    {
        AutoSet s;
        AutoLane l;
        l.paramId = "x";
        l.pts = {{0.0, 0.2f}, {16.0, 0.8f}};
        AutoLane w = l;
        w.paramId = "w";
        w.pts[0].shape = asWave;
        w.pts[0].rate = 0.7f;
        s.lanes = {l, w};
        const auto c = autoSectionCopy(s, 4.0, 8.0);
        autoSectionRemove(s, 4.0, 8.0);
        autoSectionPaste(s, c, 4.0, true);
        say("a line and a wave cut and put back are two points again (" + juce::String((int)s.lanes[0].pts.size()) + ", " + juce::String((int)s.lanes[1].pts.size()) + ")",
            s.lanes[0].pts.size() == 2 && s.lanes[1].pts.size() == 2);
        autoSectionClear(s, 4.0, 8.0);
        say("a line cleared stays the line (" + juce::String((int)s.lanes[0].pts.size()) + ")", s.lanes[0].pts.size() == 2);
        // saved and read again: a wave cut in its middle, and a jitter
        s.lanes[1].pts[0].shape = asJitter;
        autoSectionPaste(s, autoSectionCopy(s, 3.3, 9.1), 9.1, true);
        const auto back = autoFromTree(autoToTree(s));
        double d = 0.0;
        for (double t = 0.0; t < 30.0; t += 0.05)
            d = juce::jmax(d, (double)std::abs(autoValue(s.lanes[1], t) - autoValue(back.lanes[1], t)));
        say("saved and read again: " + n4(d), d < 0.002);
    }
    // lanes without one place on the clock, a lane that is not there yet, the limit
    {
        AutoSet s;
        for (int i = 0; i < 3; ++i)
        {
            AutoLane l;
            l.paramId = "f" + juce::String(i);
            l.pts = {{0.0, 0.1f}, {4.0, 0.9f}};
            l.loop = i == 0;
            l.reverse = i == 1;
            l.perNote = i == 2;
            s.lanes.push_back(l);
        }
        AutoLane l;
        l.paramId = "free";
        l.pts = {{0.0, 0.1f}, {8.0, 0.9f}};
        s.lanes.push_back(l);
        AutoSectionResult r;
        const auto c = autoSectionCopy(s, 2.0, 4.0, &r);
        const auto q = autoSectionRemove(s, 2.0, 4.0);
        bool still = true;
        for (int i = 0; i < 3; ++i)
            still = still && s.lanes[(size_t)i].pts.size() == 2 && s.lanes[(size_t)i].pts[1].t == 4.0;
        AutoSet other;
        const auto p = autoSectionPaste(other, c, 5.0, true);
        say("loops, reversed lanes and those started by a key stay (" + juce::String(q.fixed) + "), a missing lane comes into being",
            still && r.fixed == 3 && q.fixed == 3 && r.lanes == 1 && p.lanes == 1 && other.lanes.size() == 1 && std::abs(autoValue(other.lanes[0], 6.0) - 0.4f) < 0.002f);
        while ((int)other.lanes.size() < kMaxAutoLanes)
        {
            AutoLane e;
            e.paramId = "e" + juce::String((int)other.lanes.size());
            other.lanes.push_back(e);
        }
        other.lanes[0].paramId = "another";
        say("no room beyond the most lanes, and it says so", autoSectionPaste(other, c, 5.0, true).noRoom == 1 && (int)other.lanes.size() == kMaxAutoLanes);
    }

    // ---- on the page
    auto *v = dynamic_cast<ui::VerlaufView *>(page);
    if (v == nullptr)
    {
        say("the page is there", false);
        return;
    }
    auto &S = proc.getAuto();
    S = AutoSet();
    S.clock = 1;
    AutoLane air, wind;
    air.paramId = "air";
    air.pts = {{0.0, 0.2f}, {4.0, 0.8f}, {8.0, 0.4f}, {16.0, 0.4f}};
    wind.paramId = "wind";
    wind.pts = {{0.0, 0.0f}, {16.0, 1.0f}};
    S.lanes = {air, wind};
    S.cycleStart = 4.0;
    S.cycleEnd = 8.0;
    proc.autoSel = {0, -1};
    proc.autoForgetUndo();
    proc.autoChanged();
    const auto ctrlShift = juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier;
    v->keyPressed(juce::KeyPress('D', ctrlShift, 0));
    const bool doubled = std::abs(autoValue(S.lanes[0], 10.0) - autoValue(air, 6.0)) < 0.002f && std::abs(autoValue(S.lanes[1], 10.0) - 0.375f) < 0.002f &&
                         std::abs(autoValue(S.lanes[1], 16.0) - 0.75f) < 0.002f && S.cycleStart == 8.0 && S.cycleEnd == 12.0;
    v->keyPressed(juce::KeyPress('X', ctrlShift, 0));
    const bool cut = std::abs(autoValue(S.lanes[1], 10.0) - 0.625f) < 0.002f && std::abs(autoValue(S.lanes[0], 10.0) - 0.4f) < 0.002f;
    proc.autoSeek(20.0);
    proc.autoPublish();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
    v->sectionDo(ui::VerlaufView::secInsert, 20.0);
    const bool pasted = std::abs(autoValue(S.lanes[1], 22.0) - 0.375f) < 0.002f && S.cycleStart == 20.0 && S.cycleEnd == 24.0;
    v->sectionDo(ui::VerlaufView::secClear);
    const bool cleared = S.lanes[0].pts.size() < 14;
    say("keys and menu: doubled " + juce::String((int)doubled) + ", cut " + juce::String((int)cut) + ", pasted " + juce::String((int)pasted) + ", cleared " + juce::String((int)cleared),
        doubled && cut && pasted && cleared);
    int steps = 0;
    while (proc.canAutoUndo() && steps < 20)
    {
        proc.autoUndo();
        ++steps;
    }
    say("each is one step back (" + juce::String(steps) + "), all of them lead to the start", steps == 4 && S.lanes[0].pts.size() == 4 && S.lanes[1].pts.size() == 2 && S.cycleStart == 4.0);
}
