#include "SpaceView.h"
#include "VerlaufView.h"

namespace rysum::ui
{
// ---------------------------------------------------------------------------
juce::Point<float> SpaceCircle::toScreen(Pos p) const
{
    const float R = radius();
    const float r = R * juce::jlimit(0.0f, 1.18f, (90.0f - p.el) / 90.0f);
    const float a = juce::degreesToRadians(p.az);
    const auto c = centre();
    return {c.x - r * std::sin(a), c.y - r * std::cos(a)};
}

Pos SpaceCircle::fromScreen(juce::Point<float> s) const
{
    const auto c = centre();
    const float dx = s.x - c.x, dy = s.y - c.y;
    const float r = std::sqrt(dx * dx + dy * dy) / radius();
    Pos p;
    p.az = juce::radiansToDegrees(std::atan2(-dx, -dy));
    p.el = juce::jlimit(-16.0f, 90.0f, 90.0f - 90.0f * r);
    return p;
}

int SpaceCircle::inputPositions(std::array<Pos, 2> &out) const
{
    const int n = proc.engine.inShowCount.load();
    if (n > 0)
    {
        for (int c = 0; c < n; ++c)
            out[(size_t)c] = {proc.engine.inShowAz[(size_t)c].load(),
                              proc.engine.inShowEl[(size_t)c].load(),
                              proc.engine.inShowDist[(size_t)c].load()};
        return n;
    }
    // switched off (or not running yet): where it would be, from the settings
    auto raw = [this](const char *id) { return proc.apvts.getRawParameterValue(id)->load(); };
    const bool stereo = raw("inpMode") > 0.5f;
    const int follow = juce::roundToInt(raw("inpFollow")) - 1;
    const float az = raw("inpAz"), w = raw("inpWidth");
    const auto params = proc.readParams();
    const int cnt = stereo ? 2 : 1;
    for (int c = 0; c < cnt; ++c)
    {
        if (follow >= 0 && follow < kNumStops)
        {
            const int mid = kNumKeys / 2;
            const int dk =
                stereo ? juce::jlimit(0, mid, juce::roundToInt(w / 180.0f * (float)mid)) : 0;
            auto pos = proc.engine.currentPosition(
                follow, juce::jlimit(0, kNumKeys - 1, c == 0 ? mid - dk : mid + dk), params);
            pos.az = wrapAz(pos.az + az);
            out[(size_t)c] = pos;
        }
        else
            out[(size_t)c] = {wrapAz(az + (stereo ? (c == 0 ? 0.5f : -0.5f) * w : 0.0f)),
                              raw("inpEl"), raw("inpDist")};
    }
    return cnt;
}

void SpaceCircle::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    const auto c = centre();
    const float R = radius();

    g.setColour(col::border);
    g.drawEllipse(juce::Rectangle<float>(2 * R, 2 * R).withCentre(c), 1.0f);
    g.setColour(col::line);
    for (float el : {30.0f, 60.0f})
    {
        const float r = R * (90.0f - el) / 90.0f;
        g.drawEllipse(juce::Rectangle<float>(2 * r, 2 * r).withCentre(c), 1.0f);
    }
    g.setColour(juce::Colour(0xff23231f));
    g.drawLine(c.x, c.y - R, c.x, c.y + R);
    g.drawLine(c.x - R, c.y, c.x + R, c.y);

    g.setFont(A.monoFont(10.0f));
    g.setColour(col::mute);
    g.drawText(((rysum::tr("vorn \xc2\xb7 0\xc2\xb0"))),
               juce::Rectangle<float>(120, 14).withCentre({c.x, c.y - R - 12}),
               juce::Justification::centred);
    g.setColour(col::faint);
    g.drawText(juce::String(juce::CharPointer_UTF8("+90\xc2\xb0")),
               juce::Rectangle<float>(40, 14).withCentre({c.x - R - 22, c.y}),
               juce::Justification::centred);
    g.drawText(juce::String(juce::CharPointer_UTF8("\xe2\x88\x92"
                                                   "90\xc2\xb0")),
               juce::Rectangle<float>(40, 14).withCentre({c.x + R + 22, c.y}),
               juce::Justification::centred);
    g.drawText(((rysum::tr("hinten"))),
               juce::Rectangle<float>(60, 14).withCentre({c.x, c.y + R + 12}),
               juce::Justification::centred);
    g.setColour(juce::Colour(0xff55534f));
    g.drawText(juce::String(juce::CharPointer_UTF8("30\xc2\xb0")),
               juce::Rectangle<float>(30, 12).withPosition(c.x + 4, c.y - R * 0.667f - 13),
               juce::Justification::centredLeft);
    g.drawText(juce::String(juce::CharPointer_UTF8("60\xc2\xb0")),
               juce::Rectangle<float>(30, 12).withPosition(c.x + 4, c.y - R * 0.333f - 13),
               juce::Justification::centredLeft);

    const auto params = proc.readParams();

    // the drawn trajectory of the selected stop (bright while it is used, faint otherwise) and the
    // stroke being drawn
    {
        const auto &dp = proc.getDrawnPath(selected);
        const bool used = params.motionMode[(size_t)selected] == (int)Motion::Drawn;
        if (dp.points.size() >= 2 && (used || drawMode))
        {
            juce::Path pth;
            for (size_t i = 0; i < dp.points.size(); ++i)
            {
                const auto q = toScreen({dp.points[i].az, dp.points[i].el, 6.0f});
                if (i == 0)
                    pth.startNewSubPath(q);
                else
                    pth.lineTo(q);
            }
            if (!dp.pingPong)
                pth.closeSubPath();
            g.setColour(col::rubric.withAlpha(used ? 0.75f : 0.35f));
            g.strokePath(pth, juce::PathStrokeType(1.3f));
            const auto s0 = toScreen({dp.points.front().az, dp.points.front().el, 6.0f});
            g.fillEllipse(juce::Rectangle<float>(5.0f, 5.0f).withCentre(s0));
            // Verlauf: the timetable - every point of the stop's path lane is a mark on the path
            // (where the stop is, and when)
            if (const auto *tl = timetable(); tl != nullptr && used && !drawMode)
            {
                const auto &mp = proc.engine.getPath(selected);
                g.setFont(A.monoFont(9.5f));
                for (int i = 0; i < (int)tl->pts.size(); ++i)
                {
                    float az = 0.0f, el = 0.0f;
                    mp.at(tl->pts[(size_t)i].v, az, el);
                    const auto q = toScreen({az, el, 6.0f});
                    const bool hot = i == dragMark;
                    g.setColour(hot ? col::white : col::ink);
                    drawLozenge(g, q, hot ? 5.0f : 4.0f, hot ? 7.0f : 5.5f);
                    // marks at the same place (the stop waits there): one label "from - to"
                    auto same = [&](int a, int b)
                    { return std::abs(tl->pts[(size_t)a].v - tl->pts[(size_t)b].v) < 0.002f; };
                    if (i > 0 && same(i, i - 1) && !hot)
                        continue;
                    int last = i;
                    while (last + 1 < (int)tl->pts.size() && same(last + 1, i))
                        ++last;
                    auto when = [&](int k)
                    { return VerlaufView::clockText(proc, VerlaufView::beatOfLocal(*tl, tl->pts[(size_t)k].t)); };
                    g.setColour(hot ? col::white : col::dim);
                    g.drawText(last > i ? when(i) + juce::String::fromUTF8(" \xe2\x80\x93 ") + when(last) : when(i),
                               juce::Rectangle<float>(q.x + 7.0f, q.y - 15.0f, 110.0f, 12.0f),
                               juce::Justification::centredLeft);
                }
                // where the timetable has the stop now
                const float un = autoValue(*tl, proc.getAutoNow());
                if (!std::isnan(un))
                {
                    float az = 0.0f, el = 0.0f;
                    mp.at(un, az, el);
                    g.setColour(col::rubric.brighter(0.5f));
                    g.drawEllipse(juce::Rectangle<float>(11.0f, 11.0f).withCentre(toScreen({az, el, 6.0f})), 1.5f);
                }
                g.setColour(col::faint);
                g.drawText(rysum::tr("Fahrplan: Marken entlang der Bahn ziehen \xc2\xb7 Alt + Klick: "
                                                  "eine Marke zur jetzigen Zeit"),
                           juce::Rectangle<float>(c.x - R, c.y + R + 22.0f, 2.0f * R, 14.0f),
                           juce::Justification::centred);
            }
        }
        if (stroke.size() >= 2)
        {
            juce::Path pth;
            for (size_t i = 0; i < stroke.size(); ++i)
            {
                const auto q = toScreen({stroke[i].az, stroke[i].el, 6.0f});
                if (i == 0)
                    pth.startNewSubPath(q);
                else
                    pth.lineTo(q);
            }
            g.setColour(col::rubric.brighter(0.4f));
            g.strokePath(pth, juce::PathStrokeType(2.0f));
        }
        if (drawMode)
        {
            g.setFont(A.monoFont(11.0f));
            g.setColour(col::rubric.brighter(0.4f));
            g.drawText(rysum::tr("Bahn zeichnen: mit gedr\xc3\xbc"
                           "ckter Maustaste eine Linie ziehen (Mitte = oben, Rand = Horizont)"),
                       juce::Rectangle<float>(c.x - R, c.y + R + 22.0f, 2.0f * R, 14.0f),
                       juce::Justification::centred);
        }
    }

    // draw the selected stop last (on top)
    for (int pass = 0; pass < 2; ++pass)
        for (int s = 0; s < kNumStops; ++s)
        {
            const bool isSel = s == selected;
            if ((pass == 1) != isSel)
                continue;
            const bool on = params.stopOn[(size_t)s];
            const uint64_t sounding = proc.engine.soundingMask[(size_t)s].load();
            juce::Graphics::ScopedSaveState ss(g);
            g.setOpacity(isSel ? 1.0f : (on ? 0.75f : 0.3f));
            for (int k = 0; k < kNumKeys; ++k)
            {
                const auto pos = proc.engine.displayPosition(s, k, params);
                const auto p = toScreen(pos);
                const bool snd = (sounding >> k) & 1;
                if (snd)
                {
                    // (as bright as the wind it gets)
                    g.setColour(col::white.withAlpha(0.1f + 0.7f * proc.engine.windShown(s, k)));
                    g.drawEllipse(juce::Rectangle<float>(11.0f, 11.0f).withCentre(p), 1.0f);
                }
                if (proc.isPipeMuted(s, k))
                {
                    // muted: only a faint ring
                    g.setColour(col::faint);
                    g.drawEllipse(juce::Rectangle<float>(4.0f, 4.0f).withCentre(p), 0.8f);
                    continue;
                }
                // nearer pipes are drawn bigger
                const float near = juce::jlimit(0.55f, 1.6f, std::sqrt(6.0f / pos.dist));
                drawStopDot(g, s, p, (isSel ? 5.0f : 3.6f) * near, isSel && snd);
            }
        }

    // the audio input
    {
        const bool on = proc.apvts.getRawParameterValue("inpOn")->load() > 0.5f;
        if (on || inputSel)
        {
            std::array<Pos, 2> ip{};
            const int n = inputPositions(ip);
            for (int channel = 0; channel < n; ++channel)
            {
                const float near = juce::jlimit(
                    0.6f, 1.7f, std::sqrt(6.0f / juce::jmax(0.5f, ip[(size_t)channel].dist)));
                drawInputGlyph(g, toScreen(ip[(size_t)channel]), (inputSel ? 15.0f : 11.0f) * near,
                               on,
                               n == 2 ? juce::String(channel == 0 ? "L" : "R") : juce::String());
            }
            if (inputSel)
            {
                g.setFont(A.monoFont(11.0f));
                g.setColour(col::rubric.brighter(0.4f));
                g.drawText(on ? rysum::tr("Eingang: ziehen = Richtung und H\xc3\xb6he")
                              : rysum::tr("Eingang ist aus \xe2\x80\x93 links in der Liste einschalten"),
                           juce::Rectangle<float>(c.x - R, c.y + R + 22.0f, 2.0f * R, 14.0f),
                           juce::Justification::centred);
            }
        }
    }

    // the Vox humana
    {
        auto raw = [this](const char *id) { return proc.apvts.getRawParameterValue(id)->load(); };
        const bool on = raw("voxOn") > 0.5f;
        if (on || voxSel)
        {
            const Pos vp{raw("voxAz"), raw("voxEl"), raw("voxDist")};
            const float near = juce::jlimit(0.6f, 1.7f, std::sqrt(6.0f / juce::jmax(0.5f, vp.dist)));
            const float lvl = juce::jlimit(0.0f, 1.0f, proc.engine.voxPeak.load() * 6.0f);
            // its eight pipes, each a source of its own: where they are now (moving), or where they stand
            const bool live = on && proc.engine.voxShowDist[0].load() > 0.0f;
            const float width = raw("voxWidth");
            for (int j = 0; j < 8; ++j)
            {
                const Pos pp = live ? Pos{proc.engine.voxShowAz[(size_t)j].load(), proc.engine.voxShowEl[(size_t)j].load(),
                                          proc.engine.voxShowDist[(size_t)j].load()}
                                    : Pos{wrapAz(vp.az + width * ((float)j - 3.5f) / 7.0f), vp.el, vp.dist};
                const auto sp = toScreen(pp);
                const float lv = juce::jlimit(0.0f, 1.0f, std::sqrt(proc.voxVoice(j).level.load() +
                                                                    proc.voxVoice(j + 8).level.load()) * 2.0f);
                if (lv > 0.02f)
                {
                    g.setColour(col::ink.withAlpha(0.3f * lv));
                    g.fillEllipse(juce::Rectangle<float>(14.0f * near, 14.0f * near).withCentre(sp));
                }
                g.setColour(on ? col::ink : col::faint);
                g.drawEllipse(juce::Rectangle<float>(6.5f * near, 6.5f * near).withCentre(sp), 1.2f);
            }
            if (lvl > 0.01f && !live)
            {
                g.setColour(col::ink.withAlpha(0.25f * lvl));
                const float s = (voxSel ? 30.0f : 22.0f) * near * (1.0f + 0.4f * lvl);
                g.fillEllipse(juce::Rectangle<float>(s, s).withCentre(toScreen(vp)));
            }
            // the centre (drag it): the stop's place
            drawVoxGlyph(g, toScreen(vp), (voxSel ? 16.0f : 11.0f) * near, on);
            if (voxSel)
            {
                g.setFont(A.monoFont(11.0f));
                g.setColour(col::ink);
                g.drawText(on ? rysum::tr("Vox humana: ziehen = Richtung und H\xc3\xb6he")
                              : rysum::tr("Vox humana ist abgesto\xc3\x9f" "en \xe2\x80\x93 links in der Liste ziehen"),
                           juce::Rectangle<float>(c.x - R, c.y + R + 22.0f, 2.0f * R, 14.0f),
                           juce::Justification::centred);
            }
        }
    }

    // listener in the centre
    g.setColour(col::ink);
    g.drawEllipse(juce::Rectangle<float>(16.0f, 16.0f).withCentre(c), 1.0f);
}

rysum::AutoLane *SpaceCircle::timetable() const
{
    auto &S = proc.getAuto();
    const auto id = autoPathLaneId(selected);
    for (auto &l : S.lanes)
        if (l.paramId == id && l.on)
            return &l;
    return nullptr;
}

float SpaceCircle::nearestU(juce::Point<float> s, float &distPx) const
{
    const auto &mp = proc.engine.getPath(selected);
    float best = 0.0f;
    distPx = 1.0e9f;
    for (int i = 0; i <= 600; ++i)
    {
        const float u = (float)i / 600.0f;
        float az = 0.0f, el = 0.0f;
        mp.at(u, az, el);
        const float d = toScreen({az, el, 6.0f}).getDistanceFrom(s);
        if (d < distPx)
        {
            distPx = d;
            best = u;
        }
    }
    return best;
}

void SpaceCircle::mouseDown(const juce::MouseEvent &e)
{
    dragMark = -1;
    if (auto *tl = timetable(); tl != nullptr && !drawMode && !inputSel && !voxSel &&
                                proc.readParams().motionMode[(size_t)selected] == (int)Motion::Drawn)
    {
        // a timetable mark: drag it along the path
        const auto &mp = proc.engine.getPath(selected);
        float best = 9.0f;
        for (int i = 0; i < (int)tl->pts.size(); ++i)
        {
            float az = 0.0f, el = 0.0f;
            mp.at(tl->pts[(size_t)i].v, az, el);
            const float d = toScreen({az, el, 6.0f}).getDistanceFrom(e.position);
            if (d < best)
            {
                best = d;
                dragMark = i;
            }
        }
        if (dragMark >= 0)
        {
            if (onTimetableEdit)
                onTimetableEdit();
            repaint();
            return;
        }
        if (e.mods.isAltDown())
        {
            // a new mark: here on the path, at the clock's time now
            float dist = 0.0f;
            const float u = nearestU(e.position, dist);
            if (dist < 14.0f)
            {
                if (onTimetableEdit)
                    onTimetableEdit();
                AutoPoint pt;
                pt.t = juce::jmax(0.0, VerlaufView::localOf(*tl, proc.getAutoNow()));
                pt.v = u;
                tl->pts.erase(std::remove_if(tl->pts.begin(), tl->pts.end(),
                                             [&](const AutoPoint &q) { return std::abs(q.t - pt.t) < 1.0e-6; }),
                              tl->pts.end());
                tl->pts.push_back(pt);
                autoSort(*tl);
                for (int i = 0; i < (int)tl->pts.size(); ++i)
                    if (tl->pts[(size_t)i].t == pt.t)
                        dragMark = i;
                proc.autoChanged();
                repaint();
                return;
            }
        }
    }
    if (drawMode)
    {
        stroke.clear();
        strokeStart = juce::Time::getMillisecondCounterHiRes();
        const auto q = fromScreen(e.position);
        stroke.push_back({q.az, q.el, 0.0f});
        lastStrokePos = e.position;
        repaint();
        return;
    }
    if (voxSel)
    {
        draggingVox = true;
        for (auto *id : {"voxAz", "voxEl"})
            if (auto *pr = proc.apvts.getParameter(id))
                pr->beginChangeGesture();
        mouseDrag(e);
        return;
    }
    if (inputSel)
    {
        // the input: drag its sources (own place: direction and height; on a stop: an extra turn)
        std::array<Pos, 2> ip{};
        const int n = inputPositions(ip);
        int grab = 0;
        float best = 1.0e9f;
        for (int c = 0; c < n; ++c)
        {
            const float d = toScreen(ip[(size_t)c]).getDistanceFrom(e.position);
            if (d < best)
            {
                best = d;
                grab = c;
            }
        }
        const float w = proc.apvts.getRawParameterValue("inpWidth")->load();
        inGrabOffset = n == 2 ? (grab == 0 ? 0.5f : -0.5f) * w : 0.0f;
        const auto cc = centre();
        inDragAngle =
            juce::radiansToDegrees(std::atan2(-(e.position.x - cc.x), -(e.position.y - cc.y)));
        inDragAz = proc.apvts.getRawParameterValue("inpAz")->load();
        draggingInput = true;
        for (auto *id : {"inpAz", "inpEl"})
            if (auto *pr = proc.apvts.getParameter(id))
                pr->beginChangeGesture();
        mouseDrag(e);
        return;
    }
    const auto params = proc.readParams();
    dragKey = -1;
    float best = 10.0f;
    for (int k = 0; k < kNumKeys; ++k)
    {
        const float d =
            toScreen(proc.engine.displayPosition(selected, k, params)).getDistanceFrom(e.position);
        if (d < best)
        {
            best = d;
            dragKey = k;
        }
    }
    rotating = dragKey < 0;
    if (rotating)
    {
        const auto c = centre();
        rotateStartAngle =
            juce::radiansToDegrees(std::atan2(-(e.position.x - c.x), -(e.position.y - c.y)));
        for (int k = 0; k < kNumKeys; ++k)
            rotateStart[(size_t)k] = {proc.engine.baseAz[(size_t)selected][(size_t)k].load(),
                                      proc.engine.baseEl[(size_t)selected][(size_t)k].load(),
                                      proc.engine.baseDist[(size_t)selected][(size_t)k].load()};
    }
}

void SpaceCircle::mouseDrag(const juce::MouseEvent &e)
{
    if (dragMark >= 0)
    {
        if (auto *tl = timetable(); tl != nullptr && dragMark < (int)tl->pts.size())
        {
            float dist = 0.0f;
            tl->pts[(size_t)dragMark].v = nearestU(e.position, dist);
            proc.autoChanged();
            repaint();
        }
        return;
    }
    if (drawMode)
    {
        if (e.position.getDistanceFrom(lastStrokePos) >= 2.0f && stroke.size() < 4000)
        {
            const auto q = fromScreen(e.position);
            stroke.push_back(
                {q.az, q.el,
                 (float)((juce::Time::getMillisecondCounterHiRes() - strokeStart) * 0.001)});
            lastStrokePos = e.position;
            repaint();
        }
        return;
    }
    if (draggingVox)
    {
        const auto np = fromScreen(e.position);
        for (auto [id, v] : {std::pair<const char *, float>{"voxAz", wrapAz(np.az)}, {"voxEl", np.el}})
            if (auto *pr = proc.apvts.getParameter(id))
                pr->setValueNotifyingHost(pr->convertTo0to1(
                    juce::jlimit(pr->getNormalisableRange().start, pr->getNormalisableRange().end, v)));
        repaint();
        return;
    }
    if (draggingInput)
    {
        const bool follows = proc.apvts.getRawParameterValue("inpFollow")->load() > 0.5f;
        auto set = [this](const char *id, float v)
        {
            if (auto *pr = proc.apvts.getParameter(id))
                pr->setValueNotifyingHost(pr->convertTo0to1(juce::jlimit(
                    pr->getNormalisableRange().start, pr->getNormalisableRange().end, v)));
        };
        if (follows)
        {
            const auto cc = centre();
            const float a =
                juce::radiansToDegrees(std::atan2(-(e.position.x - cc.x), -(e.position.y - cc.y)));
            set("inpAz", wrapAz(inDragAz + a - inDragAngle));
        }
        else
        {
            const auto np = fromScreen(e.position);
            set("inpAz", wrapAz(np.az - inGrabOffset));
            set("inpEl", np.el);
        }
        repaint();
        return;
    }
    if (dragKey >= 0)
    {
        auto np = fromScreen(e.position);
        np.dist = proc.engine.baseDist[(size_t)selected][(size_t)dragKey]
                      .load(); // dragging keeps the distance
        proc.setPipePosition(selected, dragKey, np);
    }
    else if (rotating)
    {
        // drag on empty space: turn all pipes of the selected stop around the listener
        const auto c = centre();
        const float a =
            juce::radiansToDegrees(std::atan2(-(e.position.x - c.x), -(e.position.y - c.y)));
        const float delta = a - rotateStartAngle;
        for (int k = 0; k < kNumKeys; ++k)
        {
            auto p = rotateStart[(size_t)k];
            p.az += delta;
            proc.setPipePosition(selected, k, p);
        }
    }
    if (onUserMovedPipes)
        onUserMovedPipes();
    repaint();
}

void SpaceCircle::mouseUp(const juce::MouseEvent &)
{
    if (dragMark >= 0)
    {
        dragMark = -1;
        repaint();
        return;
    }
    if (draggingInput)
    {
        for (auto *id : {"inpAz", "inpEl"})
            if (auto *pr = proc.apvts.getParameter(id))
                pr->endChangeGesture();
        draggingInput = false;
    }
    if (draggingVox)
    {
        for (auto *id : {"voxAz", "voxEl"})
            if (auto *pr = proc.apvts.getParameter(id))
                pr->endChangeGesture();
        draggingVox = false;
    }
    dragKey = -1;
    rotating = false;
    if (drawMode)
    {
        auto pts = std::move(stroke);
        stroke.clear();
        if (pts.size() >= 3 && onPathDrawn)
            onPathDrawn(std::move(pts));
        repaint();
    }
}

// ---------------------------------------------------------------------------
int PipeStrip::keyAt(float x) const
{
    return juce::jlimit(0, kNumKeys - 1, (int)(x / (float)getWidth() * (float)kNumKeys));
}

void PipeStrip::paint(juce::Graphics &g)
{
    const float w = (float)getWidth() / (float)kNumKeys, h = (float)getHeight();
    const uint64_t sounding = proc.engine.soundingMask[(size_t)stop].load();
    for (int k = 0; k < kNumKeys; ++k)
    {
        auto cell = juce::Rectangle<float>((float)k * w + 1.0f, 2.0f, w - 2.0f, h - 4.0f);
        const bool muted = proc.isPipeMuted(stop, k);
        const bool snd = (sounding >> k) & 1;
        if (muted)
        {
            g.setColour(col::faint);
            g.drawRect(cell, 1.0f);
        }
        else
        {
            g.setColour(snd ? col::white : col::ink);
            g.fillRect(cell);
        }
        // octave marks (C)
        if (kPhysKeys[(size_t)k] % 12 == 0)
        {
            g.setColour(col::rubric.withAlpha(0.8f));
            g.fillRect(cell.getX(), h - 1.5f, cell.getWidth(), 1.5f);
        }
    }
}

void PipeStrip::mouseDown(const juce::MouseEvent &e)
{
    if (e.mods.isPopupMenu())
    {
        juce::PopupMenu m;
        m.addItem(1, rysum::tr("alle an"));
        m.addItem(2, rysum::tr("alle stumm"));
        m.addItem(3, rysum::tr("jede zweite"));
        m.addItem(4, rysum::tr("nur die untere H\xc3\xa4lfte"));
        m.addItem(5, rysum::tr("nur die obere H\xc3\xa4lfte"));
        m.addItem(6, rysum::tr("zuf\xc3\xa4llig die H\xc3\xa4lfte"));
        m.addItem(7, "umkehren");
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                        [this](int r)
                        {
                            if (r <= 0)
                                return;
                            juce::Random rnd;
                            for (int k = 0; k < kNumKeys; ++k)
                            {
                                bool mu = proc.isPipeMuted(stop, k);
                                switch (r)
                                {
                                case 1:
                                    mu = false;
                                    break;
                                case 2:
                                    mu = true;
                                    break;
                                case 3:
                                    mu = (k % 2) == 1;
                                    break;
                                case 4:
                                    mu = k >= kNumKeys / 2;
                                    break;
                                case 5:
                                    mu = k < kNumKeys / 2;
                                    break;
                                case 6:
                                    mu = rnd.nextBool();
                                    break;
                                default:
                                    mu = !mu;
                                    break;
                                }
                                proc.setPipeMuted(stop, k, mu);
                            }
                            repaint();
                        });
        return;
    }
    const int k = keyAt(e.position.x);
    paintMuted = !proc.isPipeMuted(stop, k);
    proc.setPipeMuted(stop, k, paintMuted);
    lastKey = k;
    repaint();
}

void PipeStrip::mouseDrag(const juce::MouseEvent &e)
{
    if (e.mods.isPopupMenu())
        return;
    const int k = keyAt(e.position.x);
    if (k == lastKey)
        return;
    for (int q = juce::jmin(k, lastKey); q <= juce::jmax(k, lastKey); ++q)
        proc.setPipeMuted(stop, q, paintMuted);
    lastKey = k;
    repaint();
}

// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
/** the plugins on the live input (the standalone app): four slots in a row, the input runs through
    them from the top down before it sounds in the room */
class InputPluginsPanel : public juce::Component, private juce::ChangeListener
{
public:
    explicit InputPluginsPanel(RysumProcessor &p) : proc(p)
    {
        for (int i = 0; i < kN; ++i)
        {
            auto &r = rows[(size_t)i];
            r.load.setButtonText(rysum::tr("Laden") + juce::String::fromUTF8(" \xe2\x96\xbe"));
            r.load.setTooltip(rysum::tr("Ein VST3-Plugin in diesen Platz laden: aus den \xc3\xbc"
                                        "blichen Ordnern oder als Datei"));
            r.load.onClick = [this, i] { loadMenu(i); };
            r.edit.setButtonText(rysum::tr("Fenster"));
            r.edit.setTooltip(rysum::tr("Das Fenster des Plugins \xc3\xb6"
                                        "ffnen"));
            r.edit.onClick = [this, i] { proc.inputPlugins.showEditor(i); };
            r.on.setButtonText(rysum::tr("an"));
            r.on.setClickingTogglesState(true);
            r.on.setTooltip(rysum::tr("Das Plugin an / aus (aus: der Eingang geht an ihm vorbei)"));
            r.on.onClick = [this, i] { proc.inputPlugins.setBypassed(i, !rows[(size_t)i].on.getToggleState()); };
            r.remove.setButtonText(juce::String::fromUTF8("\xc3\x97"));
            r.remove.setTooltip(rysum::tr("Das Plugin aus diesem Platz nehmen"));
            r.remove.onClick = [this, i] { proc.inputPlugins.unload(i); };
            for (auto *b : {&r.load, &r.edit, &r.on, &r.remove})
                addAndMakeVisible(b);
        }
        proc.inputPlugins.addChangeListener(this);
        update();
        setSize(560, kHead + kN * kRow + kFoot);
    }

    ~InputPluginsPanel() override { proc.inputPlugins.removeChangeListener(this); }

    void resized() override
    {
        for (int i = 0; i < kN; ++i)
        {
            auto r = rowArea(i).reduced(0, 5);
            auto &w = rows[(size_t)i];
            w.remove.setBounds(r.removeFromRight(28));
            r.removeFromRight(6);
            w.on.setBounds(r.removeFromRight(44));
            r.removeFromRight(6);
            w.edit.setBounds(r.removeFromRight(76));
            r.removeFromRight(6);
            w.load.setBounds(r.removeFromRight(86));
        }
    }

    void paint(juce::Graphics &g) override
    {
        auto &A = Assets::get();
        g.fillAll(col::panel);
        g.setColour(col::ink);
        g.setFont(A.sansFont(16.0f));
        g.drawText(rysum::tr("Plugins am Eingang"), getLocalBounds().reduced(kPad, 0).removeFromTop(kHead),
                   juce::Justification::centredLeft);
        auto &chain = proc.inputPlugins;
        for (int i = 0; i < kN; ++i)
        {
            auto r = rowArea(i);
            g.setColour(col::line);
            g.drawHorizontalLine(r.getY(), (float)r.getX(), (float)r.getRight());
            g.setFont(A.monoFont(12.0f));
            g.setColour(col::dim);
            g.drawText(juce::String(i + 1), r.removeFromLeft(22), juce::Justification::centredLeft);
            r.setWidth(r.getWidth() - (28 + 44 + 76 + 86 + 3 * 6 + 8));
            g.setFont(A.sansFont(14.0f));
            if (chain.isLoaded(i))
            {
                g.setColour(chain.isBypassed(i) ? col::faint : col::ink);
                g.drawText(chain.nameOf(i), r, juce::Justification::centredLeft, true);
            }
            else if (chain.isMissing(i))
            {
                g.setColour(col::rubric.brighter(0.3f));
                g.drawText(chain.nameOf(i) + " (" + rysum::tr("fehlt") + ")", r, juce::Justification::centredLeft, true);
            }
            else
            {
                g.setColour(col::faint);
                g.drawText(rysum::tr("leer"), r, juce::Justification::centredLeft);
            }
        }
        auto foot = getLocalBounds().reduced(kPad, 0).removeFromBottom(kFoot);
        g.setColour(col::line);
        g.drawHorizontalLine(foot.getY(), (float)foot.getX(), (float)foot.getRight());
        foot.removeFromTop(8);
        const int lat = chain.latencySamples();
        g.setFont(A.monoFont(12.0f));
        g.setColour(col::dim);
        g.drawText(rysum::tr("Latenz") + ": " +
                       juce::String(1000.0 * lat / juce::jmax(1.0, chain.sampleRate()), 1) + " ms",
                   foot.removeFromTop(16), juce::Justification::centredLeft);
        g.setFont(A.sansFont(13.0f));
        g.setColour(col::mute);
        g.drawFittedText(rysum::tr("Der Eingang (Gitarre, Mikrofon) l\xc3\xa4uft von oben nach unten durch diese "
                                   "Plugins, bevor er im Raum klingt \xe2\x80\x93 etwa ein Verst\xc3\xa4rker, "
                                   "dann eine R\xc3\xbc"
                                   "ckkopplungsunterdr\xc3\xbc"
                                   "ckung. Sie werden mit dem Projekt gespeichert."),
                         foot.withTrimmedTop(4), juce::Justification::topLeft, 3);
    }

private:
    static constexpr int kN = rysum::PluginChain::kSlots, kPad = 14, kHead = 40, kRow = 36, kFoot = 84;

    juce::Rectangle<int> rowArea(int i) const
    {
        return getLocalBounds().reduced(kPad, 0).withTrimmedTop(kHead + i * kRow).withHeight(kRow);
    }

    void changeListenerCallback(juce::ChangeBroadcaster *) override { update(); }

    void update()
    {
        auto &chain = proc.inputPlugins;
        for (int i = 0; i < kN; ++i)
        {
            auto &r = rows[(size_t)i];
            const bool loaded = chain.isLoaded(i);
            r.edit.setEnabled(loaded);
            r.on.setEnabled(loaded);
            r.on.setToggleState(loaded && !chain.isBypassed(i), juce::dontSendNotification);
            r.remove.setEnabled(loaded || chain.isMissing(i));
        }
        repaint();
    }

    void loadMenu(int slot)
    {
        const auto installed = rysum::PluginChain::findInstalled();
        juce::PopupMenu m;
        for (int j = 0; j < installed.size(); ++j)
            m.addItem(j + 1, juce::File(installed[j]).getFileNameWithoutExtension());
        if (installed.isEmpty())
            m.addItem(-1, rysum::tr("Keine VST3-Plugins in den \xc3\xbc"
                                    "blichen Ordnern"),
                      false);
        m.addSeparator();
        m.addItem(100000, rysum::tr("Datei w\xc3\xa4hlen") + juce::String::fromUTF8(" \xe2\x80\xa6"));
        juce::Component::SafePointer<InputPluginsPanel> safe(this);
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&rows[(size_t)slot].load),
                        [safe, slot, installed](int r)
                        {
                            if (safe == nullptr || r <= 0)
                                return;
                            if (r == 100000)
                                safe->chooseFile(slot);
                            else if (r - 1 < installed.size())
                                safe->loadFile(slot, installed[r - 1]);
                        });
    }

    void chooseFile(int slot)
    {
        chooser = std::make_unique<juce::FileChooser>(rysum::tr("VST3-Plugin laden"),
                                                      juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory)
                                                          .getChildFile("Common Files/VST3"),
                                                      "*.vst3");
        juce::Component::SafePointer<InputPluginsPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safe, slot](const juce::FileChooser &fc)
                             {
                                 if (safe != nullptr && fc.getResult() != juce::File())
                                     safe->loadFile(slot, fc.getResult().getFullPathName());
                             });
    }

    void loadFile(int slot, const juce::String &file)
    {
        juce::String error;
        if (proc.inputPlugins.load(slot, file, error))
            proc.inputPlugins.showEditor(slot);
        else
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                   rysum::tr("Das Plugin lie\xc3\x9f sich nicht laden"),
                                                   juce::File(file).getFileName() + "\n" + error);
    }

    struct Row
    {
        juce::TextButton load, edit, on, remove;
    };
    RysumProcessor &proc;
    std::array<Row, kN> rows;
    std::unique_ptr<juce::FileChooser> chooser;
};

// the panel's own window: it stays open while the input is played (closing it only hides it)
class InputPluginsWindow : public juce::DocumentWindow
{
public:
    explicit InputPluginsWindow(RysumProcessor &p)
        : DocumentWindow(rysum::tr("Plugins am Eingang"), col::panel, DocumentWindow::closeButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new InputPluginsPanel(p), true);
        centreWithSize(getWidth(), getHeight());
    }

    void closeButtonPressed() override { setVisible(false); }
};

SpaceView::SpaceView(RysumProcessor &p) : proc(p), circle(p, selected, inputSel, voxSel)
{
    addAndMakeVisible(circle);
    addAndMakeVisible(pipeStrip);

    // the Vox humana: a row under the input, its own panel (place, level, room)
    voxRow.onClick = [this] { selectVox(); };
    addAndMakeVisible(voxRow);
    voxPull.setTooltip(rysum::tr("Vox humana ziehen / absto\xc3\x9f" "en"));
    addAndMakeVisible(voxPull);
    voxPullAttachment = rysum::ui::attachButton(proc.apvts, "voxOn", voxPull);
    voxVolRow = std::make_unique<ParamRow>(proc.apvts, "voxVol", rysum::tr("Lautst\xc3\xa4rke"), true);
    voxSendRow = std::make_unique<ParamRow>(proc.apvts, "voxSend", "Hall-Anteil", true);
    voxAzRow = std::make_unique<ParamRow>(proc.apvts, "voxAz", rysum::tr("Richtung"), true);
    voxElRow = std::make_unique<ParamRow>(proc.apvts, "voxEl", rysum::tr("H\xc3\xb6he"), true);
    voxDistRow = std::make_unique<ParamRow>(proc.apvts, "voxDist", rysum::tr("Abstand"), true);
    voxRoomRow = std::make_unique<ParamRow>(proc.apvts, "voxRoom", rysum::tr("eigener Raum"), true);
    voxAzRow->setTooltip(rysum::tr("0\xc2\xb0 = vorn, +90\xc2\xb0 = links"));
    voxDistRow->setTooltip(rysum::tr("Leiser und dumpfer mit der Entfernung, wie eine Pfeife"));
    voxSendRow->setTooltip(rysum::tr("Wie viel in den Hall / Saal geht, verglichen mit einer Pfeife"));
    voxRoomRow->setTooltip(rysum::tr("Der Raum, den das Netz mitgelernt hat (die Kirche in Rysum). 0 = trocken: die Pfeifen behalten "
        "ihren Klang, ohne Nachhall \xe2\x80\x93 dann klingt nur der Saal des Plugins (Seite Saal, \xe2\x80\x9eVox\xe2\x80\x9c)."));
    voxRateRow = std::make_unique<ParamRow>(proc.apvts, "voxRate", rysum::tr("Geschwindigkeit"));
    voxDepthRow = std::make_unique<ParamRow>(proc.apvts, "voxDepth", rysum::tr("Tiefe"), true);
    voxWidthRow = std::make_unique<ParamRow>(proc.apvts, "voxWidth", rysum::tr("Breite (Pfeifen)"), true);
    voxWidthRow->setTooltip(rysum::tr("Wie weit die acht Pfeifen auseinander stehen (eine Reihe quer, um die Richtung herum). Jede ist "
        "eine eigene Quelle im Raum."));
    voxDepthRow->setTooltip(rysum::tr("Pendel, Drift, Spr\xc3\xbcnge: wie weit (Grad)"));
    for (auto *r : {voxVolRow.get(), voxSendRow.get(), voxAzRow.get(), voxElRow.get(), voxDistRow.get(),
                    voxRoomRow.get(), voxRateRow.get(), voxDepthRow.get(), voxWidthRow.get()})
        addChildComponent(*r);
    if (auto *mc = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("voxMotion")))
        voxMotionBox.addItemList(mc->choices, 1);
    voxMotionAttachment =
        std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, "voxMotion", voxMotionBox);
    voxMotionBox.setTooltip(rysum::tr("Wie sich die acht Pfeifen der Vox humana bewegen, wie bei den Registern: Rotation dreht die Reihe "
        "als Ganzes, Drift und Spr\xc3\xbcnge nehmen jede Pfeife ihren eigenen Weg."));
    addChildComponent(voxMotionBox);

    // the audio input: a row under the stops, its own panel
    inputRow.onClick = [this] { selectInput(); };
    addAndMakeVisible(inputRow);
    inputPull.setTooltip(rysum::tr("Eingang an / aus: das Audio, das in Rysum hineingeht, klingt im Raum"));
    addAndMakeVisible(inputPull);
    inputPullAttachment = rysum::ui::attachButton(
        proc.apvts, "inpOn", inputPull);
    for (auto *b : {&inMono, &inStereo})
    {
        b->setRadioGroupId(0);
        addChildComponent(*b);
    }
    if (auto *m = proc.apvts.getParameter("inpMode"))
    {
        inModeAttachment = std::make_unique<juce::ParameterAttachment>(
            *m,
            [this](float v)
            {
                inMono.setToggleState(v < 0.5f, juce::dontSendNotification);
                inStereo.setToggleState(v >= 0.5f, juce::dontSendNotification);
                if (inWidth)
                    inWidth->setAlpha(v >= 0.5f ? 1.0f : 0.45f);
            });
        inModeAttachment->sendInitialUpdate();
    }
    inMono.onClick = [this]
    {
        if (inModeAttachment)
            inModeAttachment->setValueAsCompleteGesture(0.0f);
    };
    inStereo.onClick = [this]
    {
        if (inModeAttachment)
            inModeAttachment->setValueAsCompleteGesture(1.0f);
    };
    inMono.setTooltip(rysum::tr("Eine Quelle: links und rechts zusammen"));
    inStereo.setTooltip(rysum::tr("Zwei Quellen: links und rechts, \xe2\x80\x9e"
                                               "Breite\xe2\x80\x9c auseinander"));
    inGate.setClickingTogglesState(true);
    inGate.setTooltip(rysum::tr("Der Eingang klingt nur, solange Tasten gehalten werden (\xe2\x80\x9e"
        "Ausklang\xe2\x80\x9c: wie schnell er sich schlie\xc3\x9ft)"));
    inGateAttachment = rysum::ui::attachButton(
        proc.apvts, "inpGate", inGate);
    addChildComponent(inGate);
    if (auto *f = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("inpFollow")))
        inFollow.addItemList(f->choices, 1);
    inFollowAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        proc.apvts, "inpFollow", inFollow);
    inFollow.setTooltip(rysum::tr("Eigener Ort, oder auf den Pfeifen eines Registers: der Eingang macht dessen Bewegung mit "
        "(links auf der tiefen, rechts auf der hohen Seite)"));
    addChildComponent(inFollow);
    // the plugins on the input: only in the standalone app (in a DAW the track has its own)
    pluginsHere = juce::JUCEApplicationBase::isStandaloneApp() && rysum::PluginChain::available();
    inPlugins.setTooltip(rysum::tr("VST3-Plugins auf dem Eingang, der Reihe nach: etwa ein Gitarrenverst\xc3\xa4rker "
                                   "und eine R\xc3\xbc"
                                   "ckkopplungsunterdr\xc3\xbc"
                                   "ckung"));
    inPlugins.onClick = [this]
    {
        if (pluginWindow == nullptr)
            pluginWindow = std::make_unique<InputPluginsWindow>(proc);
        pluginWindow->setVisible(true);
        pluginWindow->toFront(true);
    };
    addChildComponent(inPlugins);
    inLevel = std::make_unique<ParamRow>(proc.apvts, "inpLevel", rysum::tr("Pegel"), true);
    inSend = std::make_unique<ParamRow>(proc.apvts, "inpSend", "Hall-Anteil", true);
    inAz = std::make_unique<ParamRow>(proc.apvts, "inpAz", rysum::tr("Richtung"), true);
    inEl = std::make_unique<ParamRow>(proc.apvts, "inpEl", rysum::tr("H\xc3\xb6he"),
                                      true);
    inDist = std::make_unique<ParamRow>(proc.apvts, "inpDist", rysum::tr("Abstand"), true);
    inWidth = std::make_unique<ParamRow>(proc.apvts, "inpWidth", rysum::tr("Breite (L / R)"), true);
    inSpin = std::make_unique<ParamRow>(proc.apvts, "inpSpin", rysum::tr("Kreisen"), true);
    inRelease = std::make_unique<ParamRow>(proc.apvts, "inpRelease", rysum::tr("Ausklang (Tasten)"), true);
    inAz->setTooltip(rysum::tr("0\xc2\xb0 = vorn, +90\xc2\xb0 = links. Auf einem Register: zus\xc3\xa4tzliche Drehung"));
    inDist->setTooltip(
        rysum::tr("Leiser, dumpfer und sp\xc3\xa4ter mit der Entfernung (Doppler, "
                               "Luft, Abstand: Seite Raum \xc2\xb7 Klang)"));
    inSpin->setTooltip(
        rysum::tr("Kreist um dich, Grad pro Sekunde (negativ = andersherum)"));
    inSend->setTooltip(rysum::tr("Wie viel vom Eingang in den Hall / Saal geht, verglichen mit einer Pfeife"));
    for (auto *r : {inLevel.get(), inSend.get(), inAz.get(), inEl.get(), inDist.get(),
                    inWidth.get(), inSpin.get(), inRelease.get()})
        addChildComponent(*r);

    for (int s = 0; s < kNumStops; ++s)
    {
        stopButtons.push_back(std::make_unique<StopRow>(s));
        stopButtons.back()->onClick = [this, s] { selectStop(s); };
        addAndMakeVisible(*stopButtons.back());
        pullButtons.push_back(std::make_unique<PullToggle>());
        addAndMakeVisible(*pullButtons.back());
        pullAttachments.push_back(
            rysum::ui::attachButton(
                proc.apvts, RysumProcessor::stopParamId(s), *pullButtons.back()));
    }
    const auto lnames = layoutNames();
    for (int i = 0; i < (int)layoutButtons.size(); ++i)
    {
        auto &b = layoutButtons[(size_t)i];
        b.setButtonText(rysum::tr(lnames[i]));
        b.onClick = [this, i]
        {
            proc.layouts[(size_t)selected].type = i;
            layoutChanged();
        };
        // right-click: the menu of the selected stop's form (MIDI learn, Verlauf)
        b.onRightClick = [this, &b]
        {
            if (auto *a = findParentComponentOfClass<ModUiAccess>())
                a->showModMenu(b, "layType" + juce::String(selected));
        };
        addAndMakeVisible(b);
    }
    layoutAll.setButtonText(rysum::tr("f\xc3\xbcr alle Register"));
    layoutAll.setTooltip(rysum::tr("Anordnung und Bewegung dieses Registers f\xc3\xbcr alle Register \xc3\xbc"
                                   "bernehmen (Form, Breite, Mitte, H\xc3\xb6he, Streuung, Entfernung, die Bewegung "
                                   "mit Tempo, Tiefe, Ellipse und gezeichnetem Weg)"));
    layoutAll.onClick = [this]
    {
        proc.layoutForAll(selected);
        syncLayoutControls();
        repaint();
    };
    addAndMakeVisible(layoutAll);
    const auto mnames = motionNames();
    for (int i = 0; i < (int)motionButtons.size(); ++i)
    {
        auto &b = motionButtons[(size_t)i];
        b.setButtonText(rysum::tr(mnames[i]).upToFirstOccurrenceOf(
            " (", false, false)); // ("Flug (im Saal)" -> "Flug": the row says where)
        b.onClick = [this, i]
        {
            if (auto *pr = proc.apvts.getParameter(RysumProcessor::motionParamId(selected)))
                pr->setValueNotifyingHost(pr->convertTo0to1((float)i));
        };
        // right-click: the menu of the selected stop's motion (MIDI learn, Verlauf)
        b.onRightClick = [this, &b]
        {
            if (auto *a = findParentComponentOfClass<ModUiAccess>())
                a->showModMenu(b, RysumProcessor::motionParamId(selected));
        };
        addAndMakeVisible(b);
    }
    layoutButtons[6].setTooltip(
        rysum::tr("Jede Taste an ihrem Platz im Tonnetz der Stimmung: Quinten nach rechts, gro\xc3\x9f"
           "e Terzen nach oben. "
           "Reine Intervalle liegen eng, unreine weit; der Wolf ist die Naht. Folgt einem Wechsel "
           "der Stimmung."));
    layoutButtons[7].setTooltip(
        rysum::tr("Jede Pfeife nach ihrer Tonh\xc3\xb6he in der Stimmung: einmal rundherum pro Oktave (bei "
                  "Bohlen-Pierce pro Duodezime, bei einer Scala-Datei pro Periode), c in der Mitte, die "
                  "Oktaven steigen um die Streuung. Eine ungleiche Stimmung zeigt sich als ungleiche Schritte. "
                  "Breite 120\xc2\xb0 = einmal ganz herum. Folgt einem Wechsel der Stimmung."));
    layoutButtons[8].setTooltip(
        rysum::tr("Das Gitter aus Erzeuger und Periode, f\xc3\xbcr jede Stimmung: die Pfeifen als Kette des "
                  "Intervalls, das alle T\xc3\xb6ne der Stimmung am k\xc3\xbcrzesten erreicht (meist die Quinte), "
                  "quer; die Oktaven (Perioden) \xc3\xbc" "bereinander. In mittelt\xc3\xb6nig eine gerade Kette Es bis Gis, "
                  "bei Bohlen-Pierce und Scala-Dateien ihr eigener "
                  "Erzeuger. Folgt einem Wechsel der Stimmung."));
    motionButtons[7].setTooltip(
        rysum::tr("Jede Pfeife dreht sich so schnell, wie sie mit den anderen klingenden Pfeifen schwebt: "
           "reine Terzen stehen still, "
           "der Wolf kreist. \xe2\x80\x9eGeschwindigkeit\xe2\x80\x9c = Umdrehungen je Schwebung."));
    {
        const char *tips[]{
            "Jede Pfeife fliegt geradeaus durch den Saal und prallt an den W\xc3\xa4nden ab. "
            "\xe2\x80\x9eTiefe\xe2\x80\x9c = wie rau die W\xc3\xa4nde sie ablenken; 1 Hz = 10 m/s.",
            "Die Pfeifen fallen, springen auf dem Boden und werden nach einer Weile wieder "
            "hochgeworfen. \xe2\x80\x9eTiefe\xe2\x80\x9c = wie sehr sie springen; "
            "\xe2\x80\x9eGeschwindigkeit\xe2\x80\x9c = wie hoch.",
            "Die Pfeifen des Registers fliegen als Schwarm durch den Saal. "
            "\xe2\x80\x9eTiefe\xe2\x80\x9c = wie eigenwillig jede einzelne.",
            "Eine langsame Str\xc3\xb6mung tr\xc3\xa4gt die Pfeifen durch den Saal. "
            "\xe2\x80\x9eTiefe\xe2\x80\x9c = Wirbel.",
            "Die Pfeifen ruhen an ihrem Platz, bis etwas sie bewegt: du selbst im 3D-Saal "
            "(\xe2\x80\x9ePfeifen: ich ziehe an / sto\xc3\x9f" "e ab / umkreisen mich / Sog\xe2\x80\x9c) oder der "
            "H\xc3\xb6rer auf seinem Weg. \xe2\x80\x9eTiefe\xe2\x80\x9c = wie frei sie sind (klein: sie "
            "kehren an ihren Platz zur\xc3\xbc" "ck); \xe2\x80\x9eGeschwindigkeit\xe2\x80\x9c = eigene Unruhe."};
        for (int i = 0; i < 5; ++i)
            motionButtons[(size_t)(8 + i)].setTooltip(
                u8(tips[i]) + rysum::tr(" Die Pfeifen sind dann K\xc3\xb6rper im Saal (Grundriss, Boden, "
                                 "Decke) \xe2\x80\x93 "
                                 "Aufprall auf der Seite Effekte \xc2\xb7 Lebendige Orgel."));
    }
    motionButtons[6].setTooltip(
        rysum::tr("Die Pfeifen laufen die gezeichnete Bahn entlang (Bahn zeichnen \xe2\x86\x92)"));
    motionButtons[5].setTooltip(
        rysum::tr("Spr\xc3\xbcnge an zuf\xc3\xa4llige Orte \xe2\x80\x93 mit \xe2\x80\x9eharte "
           "Spr\xc3\xbcnge\xe2\x80\x9c ohne jede Gl\xc3\xa4ttung: bei hohem Tempo klickt es"));
    drawButton.setClickingTogglesState(true);
    drawButton.setTooltip(rysum::tr("Eine Bahn f\xc3\xbcr das gew\xc3\xa4hlte Register in die Draufsicht "
                             "zeichnen. Die Pfeifen folgen ihr wie ein Zug; "
                             "\xe2\x80\x9eGeschwindigkeit\xe2\x80\x9c = Runden pro Sekunde."));
    drawButton.onClick = [this]
    {
        circle.drawMode = drawButton.getToggleState();
        circle.repaint();
    };
    addAndMakeVisible(drawButton);
    timetableButton.setTooltip(rysum::tr("Fahrplan: wann das Register wo auf seiner Bahn ist, nach der Uhr des Verlaufs. Legt eine Spur "
        "\xe2\x80\x9e" "Bahn\xe2\x80\x9c auf der Seite Verlauf an; ihre Punkte sind Marken auf der Bahn "
        "(entlang ziehen, Alt + Klick: eine neue zur jetzigen Zeit). Nochmals: an / aus."));
    timetableButton.onClick = [this]
    {
        const auto id = autoPathLaneId(selected);
        for (auto &l : proc.getAuto().lanes)
            if (l.paramId == id)
            {
                if (onTimetable)
                    onTimetable(selected, true);
                l.on = !l.on;
                proc.autoChanged();
                refresh();
                circle.repaint();
                return;
            }
        if (onTimetable)
            onTimetable(selected, false);
        refresh();
        circle.repaint();
    };
    addAndMakeVisible(timetableButton);
    circle.onPathDrawn =[this](std::vector<RysumProcessor::DrawnPath::Pt> pts)
    {
        proc.setDrawnPath(selected, std::move(pts));
        if (auto *pr = proc.apvts.getParameter(RysumProcessor::motionParamId(selected)))
        {
            pr->beginChangeGesture();
            pr->setValueNotifyingHost(pr->convertTo0to1((float)Motion::Drawn));
            pr->endChangeGesture();
        }
        drawButton.setToggleState(false, juce::dontSendNotification);
        circle.drawMode = false;
    };
    auto pathOpt = [this](juce::TextButton &b, std::function<void(RysumProcessor::DrawnPath &)> f,
                          const juce::String &tip)
    {
        b.setTooltip(tip);
        b.onClick = [this, f]
        {
            auto d = proc.getDrawnPath(selected);
            f(d);
            proc.setPathOptions(selected, d.pingPong, d.drawnTiming);
            circle.repaint();
        };
        addAndMakeVisible(b);
    };
    pathOpt(
        pathLoop, [](RysumProcessor::DrawnPath &d) { d.pingPong = false; },
        rysum::tr("Am Ende zur\xc3\xbc"
           "ck zum Anfang (die Bahn schlie\xc3\x9ft sich)"));
    pathOpt(
        pathPing, [](RysumProcessor::DrawnPath &d) { d.pingPong = true; },
        rysum::tr("Die Bahn hin und wieder zur\xc3\xbc"
           "ck"));
    pathOpt(
        pathEven, [](RysumProcessor::DrawnPath &d) { d.drawnTiming = false; },
        rysum::tr("Gleichm\xc3\xa4\xc3\x9fige Geschwindigkeit entlang der Bahn"));
    pathOpt(
        pathDrawnT, [](RysumProcessor::DrawnPath &d) { d.drawnTiming = true; },
        rysum::tr("Schnell, wo schnell gezeichnet wurde, langsam, wo langsam gezeichnet wurde"));
    jumpHard.setClickingTogglesState(true);
    jumpHard.setTooltip(
        rysum::tr("Spr\xc3\xbcnge ohne die kurze Gl\xc3\xa4ttung: der Ort wechselt auf das Sample genau "
           "\xe2\x80\x93 bei hohem Tempo h\xc3\xb6rbare Klicks, ab ~50 Hz ein Schnarren"));
    addAndMakeVisible(jumpHard);
    const auto fnames = ellipseFormNames();
    for (int i = 0; i < 4; ++i)
    {
        ellForm[(size_t)i].setButtonText(juce::String(i + 1));
        ellForm[(size_t)i].setTooltip(
            rysum::tr("Ellipse: ") + rysum::tr(fnames[i]) +
            (i == 0   ? rysum::tr(" \xe2\x80\x93 eine nahe Seite (du im Brennpunkt)")
             : i == 1 ? rysum::tr(" \xe2\x80\x93 zwei nahe Seiten (du in der Mitte)")
                      : u8(" \xe2\x80\x93 ") + juce::String(i + 1) + rysum::tr(" nahe Seiten")));
        ellForm[(size_t)i].onClick = [this, i]
        {
            if (ellFormAttachment)
                ellFormAttachment->setValueAsCompleteGesture((float)i);
        };
        addAndMakeVisible(ellForm[(size_t)i]);
    }
    tabMotion.onClick = [this] { showTab(0); };
    tabHall.onClick = [this] { showTab(1); };
    tabCloud.onClick = [this] { showTab(2); };
    tabPipe.onClick = [this] { showTab(3); };
    tabPipe.setTooltip(rysum::tr("Der Klang der Pfeifen dieses Registers: Ansprache (Chiff), Abriss beim "
                          "Loslassen, Hauch, Obert\xc3\xb6ne als eigene Schicht, wie die Pfeifen abstrahlen"));
    addAndMakeVisible(tabPipe);
    pipeAll.setTooltip(rysum::tr("Diese Werte f\xc3\xbcr alle Register setzen"));
    pipeAll.onClick = [this]
    {
        std::vector<const char *> keys(std::begin(RysumProcessor::kPipeSndKeys), std::end(RysumProcessor::kPipeSndKeys));
        keys.insert(keys.end(), std::begin(RysumProcessor::kStopFxKeys), std::end(RysumProcessor::kStopFxKeys));
        keys.insert(keys.end(), std::begin(RysumProcessor::kRadiateKeys), std::end(RysumProcessor::kRadiateKeys));
        keys.push_back("Hauch");
        keys.push_back("Src");
        for (const char *k : keys)
        {
            auto *src = proc.apvts.getParameter(RysumProcessor::pipeSndParamId(k, selected));
            if (src == nullptr)
                continue;
            for (int s2 = 0; s2 < kNumStops; ++s2)
                if (s2 != selected)
                    if (auto *d = proc.apvts.getParameter(RysumProcessor::pipeSndParamId(k, s2)))
                    {
                        d->beginChangeGesture();
                        d->setValueNotifyingHost(src->getValue());
                        d->endChangeGesture();
                    }
        }
    };
    addAndMakeVisible(pipeAll);
    tabCloud.setTooltip(
        rysum::tr("K\xc3\xb6rnerwolke: der Klang jeder Pfeife zerstreut sich in K\xc3\xb6rnern \xc3\xbc"
           "ber die Kugel um die Pfeife"));
    addAndMakeVisible(tabMotion);
    addAndMakeVisible(tabHall);
    addAndMakeVisible(tabCloud);
    cloudAll.setTooltip(rysum::tr("Alle Werte der Wolke f\xc3\xbcr alle Register setzen"));
    cloudAll.onClick = [this]
    {
        for (const char *k : {"Mix", "Dens", "Spread", "Size", "Scatter", "Room", "RateRnd", "SizeRnd",
                              "Pitch", "PitchRnd", "Att", "Dec", "Shape", "Flat"})
        {
            auto *src = proc.apvts.getParameter(RysumProcessor::cloudParamId(k, selected));
            if (src == nullptr)
                continue;
            for (int s2 = 0; s2 < kNumStops; ++s2)
                if (s2 != selected)
                    if (auto *d = proc.apvts.getParameter(RysumProcessor::cloudParamId(k, s2)))
                    {
                        d->beginChangeGesture();
                        d->setValueNotifyingHost(src->getValue());
                        d->endChangeGesture();
                    }
        }
    };
    addAndMakeVisible(cloudAll);
    cloudFlat.setButtonText(rysum::tr("Waagerecht"));
    cloudFlat.setClickingTogglesState(true);
    cloudFlat.setTooltip(rysum::tr("Die K\xc3\xb6rner fliegen nur waagerecht um die Pfeife, auf ihrer "
                                   "H\xc3\xb6he (2D): Streuung dann bis zu so viel nach links und rechts."));
    addAndMakeVisible(cloudFlat);

    // room / impulse response
    addAndMakeVisible(irLoad);
    addAndMakeVisible(irClear);
    addAndMakeVisible(irFuma);
    irLoad.onClick = [this]
    {
        // the impulse responses measured in the room (from the sample library), then any file
        juce::PopupMenu m;
        std::vector<juce::File> builtIn;
        if (auto lib = proc.getLibrary())
            for (auto &ir : lib->irs)
            {
                builtIn.push_back(ir.file);
                m.addItem((int)builtIn.size(), ir.name, true, ir.file == proc.getIrFile());
            }
        if (!builtIn.empty())
            m.addSeparator();
        m.addItem(1000, rysum::tr("Datei laden \xe2\x80\xa6"));
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&irLoad),
                        [this, builtIn](int r)
                        {
                            if (r >= 1 && r <= (int)builtIn.size())
                                proc.loadIr(builtIn[(size_t)(r - 1)]);
                            else if (r == 1000)
                                chooseIrFile();
                        });
    };
    chooseIrFile = [this]
    {
        chooser =
            std::make_unique<juce::FileChooser>(rysum::tr("Impulsantwort (WAV, AmbiX / Stereo / Mono)"),
                                                proc.getIrFile(), "*.wav;*.aif;*.aiff;*.flac");
        chooser->launchAsync(juce::FileBrowserComponent::openMode |
                                 juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser &fc)
                             {
                                 if (fc.getResult().existsAsFile())
                                     proc.loadIr(fc.getResult());
                             });
    };
    irClear.onClick = [this] { proc.clearIr(); };
    irClear.setTooltip(rysum::tr("Impulsantwort entfernen"));
    irFumaAttachment = rysum::ui::attachButton(
        proc.apvts, "irFuma", irFuma);
    irFuma.setClickingTogglesState(true);
    irFuma.setTooltip(rysum::tr("Nur f\xc3\xbcr 4-Kanal-IRs: B-Format in FuMa-Reihenfolge (W X Y Z) statt AmbiX"));
    irDry = std::make_unique<ParamRow>(proc.apvts, "irDry", rysum::tr("Direkt"), true);
    irWet = std::make_unique<ParamRow>(proc.apvts, "irWet", rysum::tr("Hall"), true);
    irEnvelop = std::make_unique<ParamRow>(proc.apvts, "irEnvelop",
                                           rysum::tr("Umh\xc3\xbcllung"), true);
    irDirect = std::make_unique<ParamRow>(proc.apvts, "irDirect", rysum::tr("Direktschall der IR"), true);
    for (auto *r : {irDry.get(), irWet.get(), irEnvelop.get(), irDirect.get()})
        addAndMakeVisible(*r);
    irEnvelop->slider.setTooltip(
        rysum::tr("Nachhall als gleichm\xc3\xa4\xc3\x9figes Feld von allen Seiten "
                               "(auch f\xc3\xbcr Mono-/Stereo-IRs und bis zur 5. Ordnung)"));
    irDirect->slider.setTooltip(
        rysum::tr("Direktschall in der Impulsantwort \xe2\x80\x93 die Pfeifen selbst "
                               "sind schon der Direktschall"));
    for (auto *b : {&irN3D, &irFollow})
    {
        b->setClickingTogglesState(true);
        addAndMakeVisible(*b);
    }
    irOrder.addItemList({"Ord. 1", "Ord. 2", "Ord. 3", "Ord. 4", "Ord. 5"}, 1);
    irOrderAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        proc.apvts, "irOrder", irOrder);
    irOrder.setTooltip(rysum::tr("H\xc3\xb6"
        "chste Ambisonics-Ordnung des Halls (die Pfeifen selbst bleiben in voller Ordnung). "
        "H\xc3\xb6"
        "her = genauer, aber mehr Rechenlast."));
    addAndMakeVisible(irOrder);
    irLoad.setTooltip(rysum::tr("Impulsantwort: die im Raum gemessenen (Klatschen) oder eine Datei laden "
        "(WAV/AIFF/FLAC, Mono, Stereo oder AmbiX 1.\xe2\x80\x93"
        "5. Ordnung)"));
    irN3DAttachment = rysum::ui::attachButton(
        proc.apvts, "irN3D", irN3D);
    irFollowAttachment = rysum::ui::attachButton(
        proc.apvts, "irFollow", irFollow);
    irN3D.setTooltip(rysum::tr("Ambisonics-IR in N3D-Normierung (statt SN3D)"));
    irFollow.setTooltip(rysum::tr("Die fr\xc3\xbchen Reflexionen kommen f\xc3\xbcr jede Pfeife aus deren Richtung"));

    auto setup = [this](RowSlider &s, double lo, double hi, const juce::String &suffix, const juce::String &paramStem)
    {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        s.setRange(lo, hi, 0.0); // (continuous: no steps)
        s.setTextValueSuffix(suffix);
        s.onValueChange = [this]
        {
            if (!updating)
                layoutChanged();
        };
        // right-click: modulate the selected stop's parameter (as on every other slider), MIDI, Verlauf
        s.onRightClick = [this, &s, paramStem]
        {
            if (auto *a = findParentComponentOfClass<ModUiAccess>())
                a->showModMenu(s, paramStem + juce::String(selected));
        };
        addAndMakeVisible(s);
    };
    const auto deg = juce::String(juce::CharPointer_UTF8("\xc2\xb0"));
    setup(width, 5.0, 360.0, deg, "layWidth");
    setup(centre, -180.0, 180.0, deg, "layCentre");
    setup(elevation, -15.0, 90.0, deg, "layElev");
    setup(spread, 0.0, 45.0, deg, "laySpread");
    setup(distance, 1.0, 40.0, " m", "layDist");
    distance.setSkewFactorFromMidPoint(8.0);

    selectStop(selected);
    showTab(0);
}

void SpaceView::showTab(int tab)
{
    hallTab = tab == 1;
    cloudTab = tab == 2;
    pipeTab = tab == 3;
    tabPipe.setToggleState(tab == 3, juce::dontSendNotification);
    tabMotion.setToggleState(tab == 0, juce::dontSendNotification);
    tabHall.setToggleState(tab == 1, juce::dontSendNotification);
    tabCloud.setToggleState(tab == 2, juce::dontSendNotification);
    updateVisibility();
}

void SpaceView::updateVisibility()
{
    const bool stopPanel = !inputSel && !voxSel;
    for (auto *r : {voxVolRow.get(), voxSendRow.get(), voxAzRow.get(), voxElRow.get(), voxDistRow.get(),
                    voxRoomRow.get(), voxRateRow.get(), voxDepthRow.get(), voxWidthRow.get()})
        if (r)
            r->setVisible(voxSel);
    voxMotionBox.setVisible(voxSel);
    voxRow.setToggleState(voxSel, juce::dontSendNotification);
    const bool motion = stopPanel && !hallTab && !cloudTab && !pipeTab, hall = stopPanel && hallTab,
               cloud = stopPanel && cloudTab;
    for (auto &r : pipeRows)
        if (r)
            r->setVisible(stopPanel && pipeTab);
    pipeAll.setVisible(stopPanel && pipeTab);
    timetableButton.setVisible(motion); // (it belongs to the motion; it lay over the other tabs)
    for (auto &r : cloudRows)
        if (r)
            r->setVisible(cloud);
    cloudAll.setVisible(cloud);
    cloudFlat.setVisible(cloud);
    juce::Component *motionComps[]{&drawButton, &pathLoop,   &pathPing,   &pathEven,   &pathDrawnT,
                                   &jumpHard,   &ellForm[0], &ellForm[1], &ellForm[2], &ellForm[3]};
    for (auto *c : motionComps)
        c->setVisible(motion);
    for (auto &b : motionButtons)
        b.setVisible(motion);
    for (auto *r : {rateRow.get(), depthRow.get(), ellipseRow.get(), spreadRow.get(),
                    ellDirRow.get(), ellTiltRow.get()})
        if (r)
            r->setVisible(motion);
    juce::Component *hallComps[]{&irLoad,         &irClear,      &irFuma,     &irN3D,
                                 &irFollow,       &irOrder,      irDry.get(), irWet.get(),
                                 irEnvelop.get(), irDirect.get()};
    for (auto *c : hallComps)
        c->setVisible(hall);
    for (auto &b : layoutButtons)
        b.setVisible(stopPanel);
    for (auto *c : {&width, &centre, &elevation, &spread, &distance})
        c->setVisible(stopPanel);
    tabMotion.setVisible(stopPanel);
    pipeStrip.setVisible(stopPanel);
    tabHall.setVisible(stopPanel);
    tabCloud.setVisible(stopPanel);
    tabPipe.setVisible(stopPanel);
    juce::Component *inputComps[]{&inMono,       &inStereo,     &inGate,      &inFollow,
                                  inLevel.get(), inSend.get(),  inAz.get(),   inEl.get(),
                                  inDist.get(),  inWidth.get(), inSpin.get(), inRelease.get()};
    for (auto *c : inputComps)
        if (c)
            c->setVisible(inputSel);
    inPlugins.setVisible(inputSel && pluginsHere);
    inputRow.setToggleState(inputSel, juce::dontSendNotification);
    if (inputSel || voxSel)
        for (auto &b : stopButtons)
            b->setToggleState(false, juce::dontSendNotification);
    drawButton.setToggleState(false, juce::dontSendNotification);
    circle.drawMode = false;
    circle.repaint();
    repaint();
}

void SpaceView::selectInput()
{
    inputSel = true;
    voxSel = false;
    updateVisibility();
}

void SpaceView::selectVox()
{
    voxSel = true;
    inputSel = false;
    updateVisibility();
}

void SpaceView::selectStop(int s)
{
    selected = s;
    inputSel = false;
    voxSel = false;
    for (int i = 0; i < kNumStops; ++i)
        stopButtons[(size_t)i]->setToggleState(i == s, juce::dontSendNotification);
    rateRow =
        std::make_unique<ParamRow>(proc.apvts, RysumProcessor::rateParamId(s), rysum::tr("Geschwindigkeit"));
    depthRow =
        std::make_unique<ParamRow>(proc.apvts, RysumProcessor::depthParamId(s), rysum::tr("Tiefe"), true);
    ellipseRow =
        std::make_unique<ParamRow>(proc.apvts, RysumProcessor::ellipseParamId(s), "Ellipse", true);
    spreadRow = std::make_unique<ParamRow>(proc.apvts, RysumProcessor::pathSpreadParamId(s),
                                           rysum::tr("Verteilung auf der Bahn"), true);
    ellDirRow = std::make_unique<ParamRow>(proc.apvts, RysumProcessor::ellDirParamId(s),
                                           rysum::tr("Richtung (nahe Seite)"), true);
    ellTiltRow =
        std::make_unique<ParamRow>(proc.apvts, RysumProcessor::ellTiltParamId(s), rysum::tr("Neigung"), true);
    ellipseRow->slider.setTooltip(
        rysum::tr("Wie viel n\xc3\xa4her die Pfeifen auf der nahen Seite der Bahn kommen"));
    spreadRow->slider.setTooltip(
        rysum::tr("Gezeichnete Bahn: 0 % = alle Pfeifen des Registers an einem Punkt, 100 % = \xc3\xbc"
           "ber die ganze Bahn verteilt"));
    ellDirRow->slider.setTooltip(rysum::tr("Wo die nahe Seite der Ellipse liegt (0\xc2\xb0 = vorn) "
                                    "\xe2\x80\x93 modulierbar: die Ellipse dreht sich"));
    ellTiltRow->slider.setTooltip(rysum::tr("Die Bahn neigt sich: zur nahen Seite hin h\xc3\xb6her, auf "
                                     "der anderen Seite tiefer (negativ: umgekehrt)"));
    for (auto *r : {rateRow.get(), depthRow.get(), ellipseRow.get(), spreadRow.get(),
                    ellDirRow.get(), ellTiltRow.get()})
        addAndMakeVisible(*r);
    {
        const char *names[]{"Menge", "Dichte", "Streuung", "Korngr\xc3\xb6\xc3\x9f" "e", "Zeitstreuung"};
        const char *tips[]{"Wie weit sich die Pfeife in K\xc3\xb6rner aufl\xc3\xb6st (gleiche "
                           "Lautheit): bei 100 % ist nur noch die Wolke da.",
                           "Wie viele K\xc3\xb6rner jede klingende Pfeife pro Sekunde aussendet.",
                           "Wie weit die K\xc3\xb6rner um die Pfeife verstreut sind: wenige Grad = "
                           "ein flirrender Fleck, 180\xc2\xb0 = die ganze Kugel.",
                           "L\xc3\xa4nge eines Korns: kurz = Rauschen und Flirren, lang = ein Chor "
                           "aus vielen Richtungen.",
                           "Jedes Korn nimmt den Klang der Pfeife von bis zu so viel fr\xc3\xbch"
                           "er: verschmiert Einschwingen und Bewegung."};
        for (int k = 0; k < 5; ++k)
        {
            cloudRows[(size_t)k] = std::make_unique<ParamRow>(
                proc.apvts, RysumProcessor::cloudParamId(RysumProcessor::kCloudKeys[k], s),
                rysum::tr(names[k]), true);
            cloudRows[(size_t)k]->setTooltip(rysum::tr(tips[k]));
            addAndMakeVisible(*cloudRows[(size_t)k]);
        }
        cloudRows[5] = std::make_unique<ParamRow>(proc.apvts, RysumProcessor::cloudParamId("Room", s),
                                                  rysum::tr("Im Raum"), true);
        cloudRows[5]->setTooltip(rysum::tr("So viele der K\xc3\xb6rner fliegen nicht um die Pfeife, sondern "
                                           "irgendwohin in den Raum: jedes an seinen eigenen Ort, nah lauter, "
                                           "fern leiser und sp\xc3\xa4ter."));
        addAndMakeVisible(*cloudRows[5]);
        // drawn anew for every grain (as the IEM GranularEncoder)
        const char *moreNames[]{"Dichte zuf\xc3\xa4llig", "Gr\xc3\xb6\xc3\x9f" "e zuf\xc3\xa4llig",
                                "Tonh\xc3\xb6he",          "Tonh\xc3\xb6he zuf\xc3\xa4llig",
                                "Anstieg",                 "Abklingen",
                                "Verteilung"};
        const char *moreTips[]{
            "Wie unregelm\xc3\xa4\xc3\x9fig die K\xc3\xb6rner kommen: 0 % = in gleichem Abstand, "
            "100 % = ganz zuf\xc3\xa4llig.",
            "Wie verschieden lang die K\xc3\xb6rner sind: jedes bis zu so viel k\xc3\xbcrzer oder "
            "l\xc3\xa4nger als die Korngr\xc3\xb6\xc3\x9f" "e.",
            "Alle K\xc3\xb6rner h\xc3\xb6her oder tiefer, bis zu einer Oktave: sie lesen den Klang "
            "der Pfeife schneller oder langsamer.",
            "Jedes Korn bis zu so viel h\xc3\xb6her oder tiefer als die anderen: ein schimmernder Chor.",
            "Wie weich ein Korn einsetzt, als Anteil seiner L\xc3\xa4nge: 0 % = hart, 50 % = ganz weich.",
            "Wie weich ein Korn ausklingt, als Anteil seiner L\xc3\xa4nge: 0 % = abgerissen, 50 % = "
            "ganz weich.",
            "Wo in der Streuung die K\xc3\xb6rner liegen: + dicht um die Pfeife, \xe2\x88\x92 zum Rand "
            "hin, 0 = gleichm\xc3\xa4\xc3\x9fig."};
        for (int k = 0; k < 7; ++k)
        {
            auto &row = cloudRows[(size_t)(6 + k)];
            row = std::make_unique<ParamRow>(
                proc.apvts, RysumProcessor::cloudParamId(RysumProcessor::kCloudMoreKeys[k], s),
                rysum::tr(moreNames[k]), true);
            row->setTooltip(rysum::tr(moreTips[k]));
            addAndMakeVisible(*row);
        }
        cloudFlatAttachment = rysum::ui::attachButton(proc.apvts, RysumProcessor::cloudParamId("Flat", s),
                                                      cloudFlat);
    }
    {
        const char *names[]{"Ansprache (Chiff)",     "Ansprache Sch\xc3\xa4rfe",
                            "Nur Ansprache",         "Ansprache wiederholen",
                            "Abriss (Loslassen)",    "Obert\xc3\xb6ne ab",
                            "Obert\xc3\xb6ne Pegel", "Obert\xc3\xb6ne Anschlag"};
        const char *tips[]{
            "Der gemessene Einschwingvorgang jeder Pfeife: \xe2\x88\x92 = die Pfeife schwillt "
            "weich an, + = der Chiff bis +12 dB lauter. Der gehaltene Ton bleibt gleich.",
            "Hebt die H\xc3\xb6hen des Einschwingens an: ein sch\xc3\xa4rferer, zischenderer "
            "Chiff.",
            "Der gehaltene Ton f\xc3\xa4llt nach dem Einschwingen weg \xe2\x80\x93 bei 100 % "
            "bleibt nur der Chiff.",
            "Der Chiff wiederholt sich als kurzer Schwall (bis zu sechsmal, jedesmal etwas "
            "leiser).",
            "Ein Luftsto\xc3\x9f, wenn das Ventil schlie\xc3\x9ft: geformt nach Register und "
            "Tonh\xc3\xb6he, so stark wie die Taste angeschlagen wurde.",
            "Ab dieser Frequenz sind die Obert\xc3\xb6ne eine eigene Schicht.",
            "Pegel der Obert\xc3\xb6ne-Schicht: Mixtur und Sesquialtera glitzern f\xc3\xbcr sich, "
            "ohne den ganzen Klang heller zu machen.",
            "Transientenformer der Obert\xc3\xb6ne: + = spitzer, knackiger Anschlag, \xe2\x88\x92 "
            "= weicher, nur Fl\xc3\xa4"
            "che."};
        for (int k = 0; k < 8; ++k)
        {
            pipeRows[(size_t)k] = std::make_unique<ParamRow>(
                proc.apvts, RysumProcessor::pipeSndParamId(RysumProcessor::kPipeSndKeys[k], s),
                rysum::tr(names[k]), true);
            pipeRows[(size_t)k]->setTooltip(rysum::tr(tips[k]));
            addAndMakeVisible(*pipeRows[(size_t)k]);
        }
        // the stop's own effects, on top of the global ones
        const char *fxNames[]{"Tremulant", "Knistern", "Windleck", "Tempo-Streuung"};
        const char *fxTips[]{
            "Ein Tremulant nur f\xc3\xbcr dieses Register (mit Tempo des Tremulanten auf der "
            "Klang-Seite) \xe2\x80\x93 zus\xc3\xa4tzlich zum allgemeinen.",
            "Knistern nur an den klingenden Pfeifen dieses Registers \xe2\x80\x93 zus\xc3\xa4tzlich zum "
            "allgemeinen (Effekte-Seite: Tempo und L\xc3\xa4nge).",
            "Zwei undichte Stellen an Pfeifen dieses Registers: sie zischen, solange das Register "
            "gezogen ist und Wind hat, und wandern mit den Pfeifen mit.",
            "Jede Pfeife bewegt sich etwas schneller oder langsamer als das Register (Drehung, "
            "Kippen, Pendel, Treiben): aus einem Kreis wird ein Schwarm, der auseinanderzieht."};
        for (int k = 0; k < 4; ++k)
        {
            auto &row = pipeRows[(size_t)(8 + k)];
            row = std::make_unique<ParamRow>(proc.apvts,
                                             RysumProcessor::pipeSndParamId(RysumProcessor::kStopFxKeys[k], s),
                                             rysum::tr(fxNames[k]), true);
            row->setTooltip(rysum::tr(fxTips[k]));
            addAndMakeVisible(*row);
        }
        // how the stop's pipes radiate
        const char *radNames[]{"Ausdehnung", "Abstrahlung", "Ausrichtung", "Drehung", "Form"};
        const char *radTips[]{
            "Vom scharfen Punkt bis rundherum: die Pfeife wird zu einem Fleck, der w\xc3\xa4"
            "chst, und zuletzt zu einem Klang, der den H\xc3\xb6rer umgibt. Mit einer H\xc3\xbc"
            "llkurve auf \xe2\x80\x9ePfeife: Ausdehnung\xe2\x80\x9c beginnt ein gehaltener Ton "
            "als Punkt und umh\xc3\xbcllt langsam.",
            "Wie die Pfeife abstrahlt: Kugel (in alle Richtungen gleich), Niere (nach vorn), Acht "
            "(nach vorn und hinten, zur Seite nichts). Jede Reflexion bekommt den Klang der "
            "Richtung, in der sie die Pfeife verl\xc3\xa4sst.",
            "Wohin die Pfeife schaut: 0\xc2\xb0 = zum H\xc3\xb6rer, 180\xc2\xb0 = von ihm weg "
            "(dann h\xc3\xb6rt man sie vor allem \xc3\xbc"
            "ber den Raum), + = nach links gedreht.",
            "Die Pfeife dreht sich auf der Stelle (Umdrehungen pro Sekunde): sie bleibt, wo sie "
            "ist, aber ihre Reflexionen wandern durch den Raum. Schnell gedreht ein Rotorklang.",
            "Die Form der Ausdehnung: breit (eine Reihe, nur quer), rund, oder hoch (eine S\xc3\xa4ule, nur auf "
            "und ab). Jede Frequenz kommt aus einer etwas anderen Ecke des Flecks, so h\xc3\xb6ren die Ohren eine "
            "Quelle mit Breite statt eines verwaschenen Punkts."};
        for (int k = 0; k < 5; ++k)
        {
            auto &row = pipeRows[(size_t)(12 + k)];
            row = std::make_unique<ParamRow>(proc.apvts,
                                             RysumProcessor::pipeSndParamId(RysumProcessor::kRadiateKeys[k], s),
                                             rysum::tr(radNames[k]), true);
            row->setTooltip(rysum::tr(radTips[k]));
            addAndMakeVisible(*row);
        }
        {
            auto &row = pipeRows[17];
            row = std::make_unique<ParamRow>(proc.apvts, RysumProcessor::pipeSndParamId("Hauch", s),
                                             rysum::tr("Hauch"), true);
            row->setTooltip(rysum::tr("Die Luft der klingenden Pfeife: Rauschen an ihren ersten Teilt\xc3\xb6nen, das mit dem Ton pulsiert. Lauter mit weniger Wind, bei leisem Anschlag und im Einschwingen. Die Aufnahmen haben schon ihre eigene Luft: wenig reicht."));
            addAndMakeVisible(*row);
        }
        {
            auto &row = pipeRows[18];
            row = std::make_unique<ParamRow>(proc.apvts, RysumProcessor::pipeSndParamId("Src", s),
                                             rysum::tr("Quelle"), true);
            row->setTooltip(rysum::tr("Woher der Klang kommt. Aufnahme: die Samples, wie sie sind. Hybrid: das Einschwingen aus den Teilt\xc3\xb6nen der Analyse mit einem nachgebildeten Chiff (Ansprache steuert ihn), Hauch und Abriss mit den gemessenen Spektren \xe2\x80\x93 braucht rysum_model.json. Modell: die gebaute Pfeife, wo es sie gibt, sonst Hybrid."));
            addAndMakeVisible(*row);
        }
    }
    jumpHardAttachment = rysum::ui::attachButton(
        proc.apvts, RysumProcessor::jumpHardParamId(s), jumpHard);
    if (auto *f = proc.apvts.getParameter(RysumProcessor::ellFormParamId(s)))
    {
        ellFormAttachment = std::make_unique<juce::ParameterAttachment>(
            *f,
            [this](float v)
            {
                for (int i = 0; i < 4; ++i)
                    ellForm[(size_t)i].setToggleState(juce::roundToInt(v) == i,
                                                      juce::dontSendNotification);
                repaint(ellPreview);
            });
        ellFormAttachment->sendInitialUpdate();
    }
    updateVisibility();
    syncLayoutControls();
    resized();
    repaint();
}

void SpaceView::syncLayoutControls()
{
    updating = true;
    const auto &L = proc.layouts[(size_t)selected];
    width.setValue(L.width, juce::dontSendNotification);
    centre.setValue(L.center, juce::dontSendNotification);
    elevation.setValue(L.elevation, juce::dontSendNotification);
    spread.setValue(L.spread, juce::dontSendNotification);
    distance.setValue(L.distance, juce::dontSendNotification);
    for (int i = 0; i < (int)layoutButtons.size(); ++i)
        layoutButtons[(size_t)i].setToggleState(i == L.type, juce::dontSendNotification);
    updating = false;
}

void SpaceView::layoutChanged()
{
    auto &L = proc.layouts[(size_t)selected];
    L.width = (float)width.getValue();
    L.center = (float)centre.getValue();
    L.elevation = (float)elevation.getValue();
    L.spread = (float)spread.getValue();
    L.distance = (float)distance.getValue();
    proc.applyLayout(selected);
    syncLayoutControls();
    repaint();
}

void SpaceView::resized()
{
    auto r = getLocalBounds();
    left = r.removeFromLeft(660);
    // (the right column is full to the last pixel: the stops, the arrangement and the motion with its ellipse
    //  need about 640 of the 664 the page has - so narrow margins above and below)
    right = r.reduced(28, 0).withTrimmedTop(12).withTrimmedBottom(6);
    circle.setBounds(left.reduced(20, 34).withTrimmedTop(10));

    auto rr = right;
    constexpr int stopRowH = 17;
    stopsBox = rr.removeFromTop(20 + (kNumStops + 2) * stopRowH + 8);
    auto sb = stopsBox.withTrimmedTop(20);
    for (int slot = 0; slot < kNumStops; ++slot)
    {
        const int s = kDisplayOrder[(size_t)slot];
        auto row = sb.removeFromTop(stopRowH);
        pullButtons[(size_t)s]->setBounds(row.removeFromLeft(16));
        row.removeFromLeft(4);
        stopButtons[(size_t)s]->setBounds(row.reduced(0, 1));
    }
    {
        sb.removeFromTop(4);
        auto row = sb.removeFromTop(stopRowH);
        inputPull.setBounds(row.removeFromLeft(16));
        row.removeFromLeft(4);
        inputRow.setBounds(row.reduced(0, 1));
        auto vrow = sb.removeFromTop(stopRowH);
        voxPull.setBounds(vrow.removeFromLeft(16));
        vrow.removeFromLeft(4);
        voxRow.setBounds(vrow.reduced(0, 1));
    }
    rr.removeFromTop(4);
    // the Vox humana's panel: the same place as the input's
    {
        auto vb = rr.withTrimmedTop(34);
        const int half = (vb.getWidth() - 16) / 2;
        ParamRow *rows[][2]{{voxVolRow.get(), voxSendRow.get()},
                            {voxAzRow.get(), voxElRow.get()},
                            {voxDistRow.get(), voxRoomRow.get()},
                            {voxWidthRow.get(), voxDepthRow.get()}};
        for (auto &pr : rows)
        {
            auto line = vb.removeFromTop(26);
            pr[0]->setBounds(line.getX(), line.getY(), half, 26);
            pr[1]->setBounds(line.getX() + half + 16, line.getY(), half, 26);
            vb.removeFromTop(6);
        }
        {
            auto line = vb.removeFromTop(24);
            voxMotionLabel = line.removeFromLeft(84);
            voxMotionBox.setBounds(line.removeFromLeft(half - 84).withHeight(22));
            vb.removeFromTop(6);
            voxRateRow->setBounds(vb.removeFromTop(34));
        }
        vb.removeFromTop(8);
        voxHelp = vb.withHeight(juce::jmin(vb.getHeight(), 140));
    }

    // the input's panel takes the place of "Anordnung" and "Bewegung"
    {
        inputBox = rr;
        auto ib = inputBox.withTrimmedTop(34);
        auto row = ib.removeFromTop(22);
        inMono.setBounds(row.removeFromLeft(64).withHeight(20));
        row.removeFromLeft(4);
        inStereo.setBounds(row.removeFromLeft(64).withHeight(20));
        row.removeFromLeft(12);
        inGate.setBounds(row.removeFromLeft(118).withHeight(20));
        row.removeFromLeft(12);
        inFollow.setBounds(row.withHeight(20));
        ib.removeFromTop(8);
        inMeter = ib.removeFromTop(18);
        ib.removeFromTop(6);
        const int half = (ib.getWidth() - 16) / 2;
        ParamRow *rows[][2]{{inLevel.get(), inSend.get()},
                            {inAz.get(), inEl.get()},
                            {inDist.get(), inWidth.get()},
                            {inSpin.get(), inRelease.get()}};
        for (auto &pr : rows)
        {
            auto line = ib.removeFromTop(26);
            pr[0]->setBounds(line.getX(), line.getY(), half, 26);
            pr[1]->setBounds(line.getX() + half + 16, line.getY(), half, 26);
            ib.removeFromTop(6);
        }
        if (pluginsHere)
        {
            inPlugins.setBounds(ib.removeFromTop(24).removeFromLeft(juce::jmin(ib.getWidth(), 360)));
            ib.removeFromTop(8);
        }
        ib.removeFromTop(6);
        inHelp = ib;
    }

    layoutBox = rr.removeFromTop(30 + 44 + 5 * 18 + 24);
    auto lb = layoutBox.withTrimmedTop(30);
    auto row1 = lb.removeFromTop(22), row2 = lb.removeFromTop(22);
    const int bw1 = (row1.getWidth() - 16) / 5;
    for (int i = 0; i < 5; ++i)
        layoutButtons[(size_t)i].setBounds(row1.getX() + i * (bw1 + 4), row1.getY(), bw1, 20);
    for (int i = 0; i < 4; ++i)
        layoutButtons[(size_t)i + 5].setBounds(row2.getX() + i * (bw1 + 4), row2.getY(), bw1, 20);
    layoutAll.setBounds(row2.getX() + 4 * (bw1 + 4), row2.getY(), bw1, 20);
    for (auto *s : {&width, &centre, &elevation, &spread, &distance})
        s->setBounds(lb.removeFromTop(18).withTrimmedLeft(100).withTrimmedRight(52));
    lb.removeFromTop(3);
    pipeStripLabel = lb.removeFromTop(20);
    pipeStrip.setBounds(pipeStripLabel.withTrimmedLeft(100).withTrimmedRight(52));
    rr.removeFromTop(4);

    // lower part: "Bewegung" or "Hall" (tabs in the title line)
    tabBox = rr;
    tabPipe.setBounds(tabBox.getRight() - 58, tabBox.getY() + 9, 58, 20);
    tabCloud.setBounds(tabPipe.getX() - 4 - 60, tabBox.getY() + 9, 60, 20);
    tabHall.setBounds(tabCloud.getX() - 4 - 56, tabBox.getY() + 9, 56, 20);
    {
        auto pb = tabBox.withTrimmedTop(36);
        // three columns of compact rows (two did not leave a row its height: each slider lay over
        // the name below it): the attack with tremulant and crackle | release puff and upper
        // partials with leak and speed spread | extent, radiation, facing, rotation
        const int rh = juce::jlimit(26, 34, (pb.getHeight() - 30) / 7);
        auto cols = pb.removeFromTop(rh * 7);
        const int cw = (cols.getWidth() - 2 * 14) / 3;
        juce::Rectangle<int> col[3];
        for (int c = 0; c < 3; ++c)
        {
            col[c] = cols.removeFromLeft(cw);
            cols.removeFromLeft(14);
        }
        // (the Hauch under the Abriss; the speed spread moved to the motion, the Form right under
        // the Ausdehnung)
        static const int column[19]{0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 1, 2, 2, 2, 2, 2, 2, 1, 0};
        static const int rowOrder[19]{18, 0, 1, 2, 3, 8, 9, 4, 17, 5, 6, 7, 10, 12, 16, 13, 14, 15, 11};
        for (int k : rowOrder)
            if (pipeRows[(size_t)k])
                pipeRows[(size_t)k]->setBounds(col[column[k]].removeFromTop(rh));
        pb.removeFromTop(6);
        pipeAll.setBounds(pb.removeFromTop(22).withWidth(220));
    }
    tabMotion.setBounds(tabHall.getX() - 4 - 86, tabBox.getY() + 9, 86, 20);
    {
        auto cb = tabBox.withTrimmedTop(36);
        // three columns as on the pipe tab: amount and time | the grain | pitch and place
        // (five rows: they give up a little height before the button below loses its own)
        const int rh = juce::jlimit(28, 34, (cb.getHeight() - 30) / 5);
        auto cols = cb.removeFromTop(rh * 5);
        const int cw = (cols.getWidth() - 2 * 14) / 3;
        juce::Rectangle<int> col[3];
        for (int c = 0; c < 3; ++c)
        {
            col[c] = cols.removeFromLeft(cw);
            cols.removeFromLeft(14);
        }
        // amount, density and its randomness, time scatter, into the room | size and its randomness,
        // attack, decay | pitch and its randomness, spread, its shape, 2D
        static const int order[3][5]{{0, 1, 6, 4, 5}, {3, 7, 10, 11, -1}, {8, 9, 2, 12, -1}};
        for (int c = 0; c < 3; ++c)
            for (int k : order[c])
                if (k >= 0 && cloudRows[(size_t)k])
                    cloudRows[(size_t)k]->setBounds(col[c].removeFromTop(rh));
        cloudFlat.setBounds(col[2].removeFromTop(rh).reduced(0, 4).withWidth(juce::jmin(130, col[2].getWidth())));
        cb.removeFromTop(4);
        cloudAll.setBounds(cb.removeFromTop(22).withWidth(220));
        cb.removeFromTop(6);
        cloudNote = cb;
    }
    motionBox = hallBox = tabBox;
    auto mb = tabBox.withTrimmedTop(34);
    {
        auto m1 = mb.removeFromTop(22), m2 = mb.removeFromTop(22);
        // five columns: Statisch Rotation Pendel Drift Vertikal / Spruenge Schwebung Gezeichnet
        // [Bahn zeichnen]
        const int bw2 = (m1.getWidth() - 16) / 5;
        auto at = [&](juce::Rectangle<int> line, int col)
        { return juce::Rectangle<int>(line.getX() + col * (bw2 + 4), line.getY(), bw2, 20); };
        for (int i = 0; i < 5; ++i)
            motionButtons[(size_t)i].setBounds(at(m1, i));
        motionButtons[5].setBounds(at(m2, 0));
        motionButtons[7].setBounds(at(m2, 1));
        motionButtons[6].setBounds(at(m2, 2));
        // the motions in the Saal: a row of their own, after a label
        auto m3 = mb.removeFromTop(22);
        // (six narrower fields: the label and the five motions in the Saal)
        const int bw3 = (m3.getWidth() - 20) / 6;
        auto at3 = [&](int col)
        { return juce::Rectangle<int>(m3.getX() + col * (bw3 + 4), m3.getY(), bw3, 20); };
        motionSaalLabel = at3(0);
        for (int i = 8; i < 13; ++i)
            motionButtons[(size_t)i].setBounds(at3(i - 7));
        drawButton.setBounds(at(m2, 3));
        timetableButton.setBounds(at(m2, 4));
        mb.removeFromTop(2);
        if (rateRow)
            rateRow->setBounds(mb.removeFromTop(34));
        auto half = mb.removeFromTop(26);
        const int hw = (half.getWidth() - 16) / 2;
        if (depthRow)
            depthRow->setBounds(half.getX(), half.getY(), hw, 26);
        if (spreadRow)
            spreadRow->setBounds(half.getX() + hw + 16, half.getY(), hw, 26);
        mb.removeFromTop(2);
        auto prow = mb.removeFromTop(20);
        const int pw = (prow.getWidth() - 16) / 5;
        juce::TextButton *pb[]{&pathLoop, &pathPing, &pathEven, &pathDrawnT, &jumpHard};
        for (int i = 0; i < 5; ++i)
            pb[i]->setBounds(prow.getX() + i * (pw + 4), prow.getY(), pw, 20);
        mb.removeFromTop(5);
        // ellipse: two rows of sliders, the form buttons, a small picture of the orbit (from above;
        // its "vorn" written just above it stays clear of the buttons over it)
        auto eb = mb.removeFromTop(2 * 26 + 2);
        ellPreview = eb.removeFromRight(64).withSizeKeepingCentre(46, 46);
        eb.removeFromRight(10);
        auto e1 = eb.removeFromTop(26);
        eb.removeFromTop(2);
        auto e2 = eb.removeFromTop(26);
        const int ew = (e1.getWidth() - 12) / 2;
        if (ellipseRow)
            ellipseRow->setBounds(e1.getX(), e1.getY(), ew, 26);
        if (ellDirRow)
            ellDirRow->setBounds(e1.getX() + ew + 12, e1.getY(), ew, 26);
        if (ellTiltRow)
            ellTiltRow->setBounds(e2.getX(), e2.getY(), ew, 26);
        const int fx = e2.getX() + ew + 12, fw = (ew - 9) / 4;
        for (int i = 0; i < 4; ++i)
            ellForm[(size_t)i].setBounds(fx + i * (fw + 3), e2.getY() + 6, fw, 20);
    }
    auto hb = tabBox.withTrimmedTop(34);
    auto brow = hb.removeFromTop(22);
    irClear.setBounds(brow.removeFromRight(22));
    brow.removeFromRight(4);
    irN3D.setBounds(brow.removeFromRight(40));
    brow.removeFromRight(4);
    irFuma.setBounds(brow.removeFromRight(46));
    brow.removeFromRight(4);
    irFollow.setBounds(brow.removeFromRight(92));
    brow.removeFromRight(4);
    irOrder.setBounds(brow.removeFromRight(78));
    brow.removeFromRight(4);
    irLoad.setBounds(brow);
    hb.removeFromTop(8);
    const int half = (hb.getWidth() - 16) / 2;
    irDry->setBounds(hb.getX(), hb.getY(), half, 26);
    irWet->setBounds(hb.getX() + half + 16, hb.getY(), half, 26);
    hb.removeFromTop(32);
    irEnvelop->setBounds(hb.getX(), hb.getY(), half, 26);
    irDirect->setBounds(hb.getX() + half + 16, hb.getY(), half, 26);
}

void SpaceView::refresh()
{
    if (pluginsHere)
    {
        const auto chainText = proc.inputPlugins.summary();
        const auto text = rysum::tr("Plugins") + (chainText.isEmpty() ? juce::String::fromUTF8(" \xe2\x80\xa6") : ": " + chainText);
        if (inPlugins.getButtonText() != text)
            inPlugins.setButtonText(text);
    }
    {
        // the arrangement moved from outside (MIDI, the Verlauf, the dice): the sliders follow
        const auto &L = proc.layouts[(size_t)selected];
        if (!width.isMouseButtonDown() && !centre.isMouseButtonDown() && !elevation.isMouseButtonDown() &&
            !spread.isMouseButtonDown() && !distance.isMouseButtonDown() &&
            (std::abs(width.getValue() - L.width) > 0.01 || std::abs(centre.getValue() - L.center) > 0.01 ||
             std::abs(elevation.getValue() - L.elevation) > 0.01 || std::abs(spread.getValue() - L.spread) > 0.01 ||
             std::abs(distance.getValue() - L.distance) > 0.001 || !layoutButtons[(size_t)juce::jlimit(0, (int)layoutButtons.size() - 1, L.type)].getToggleState()))
        {
            syncLayoutControls();
            circle.repaint();
        }
    }
    const int mode =
        (int)proc.apvts.getRawParameterValue(RysumProcessor::motionParamId(selected))->load();
    for (int i = 0; i < (int)motionButtons.size(); ++i)
        motionButtons[(size_t)i].setToggleState(i == mode, juce::dontSendNotification);
    {
        const auto &dp = proc.getDrawnPath(selected);
        pathLoop.setToggleState(!dp.pingPong, juce::dontSendNotification);
        pathPing.setToggleState(dp.pingPong, juce::dontSendNotification);
        pathEven.setToggleState(!dp.drawnTiming, juce::dontSendNotification);
        pathDrawnT.setToggleState(dp.drawnTiming, juce::dontSendNotification);
        bool timed = false;
        for (const auto &l : proc.getAuto().lanes)
            timed = timed || (l.on && l.paramId == autoPathLaneId(selected));
        timetableButton.setToggleState(timed, juce::dontSendNotification);
        timetableButton.setAlpha(mode == (int)Motion::Drawn ? 1.0f : 0.45f);
        const float pathAlpha = mode == (int)Motion::Drawn ? 1.0f : 0.45f;
        for (auto *b : {&pathLoop, &pathPing, &pathEven, &pathDrawnT})
            b->setAlpha(pathAlpha);
        if (spreadRow)
            spreadRow->setAlpha(pathAlpha);
        jumpHard.setAlpha(mode == (int)Motion::Jumps ? 1.0f : 0.45f);
        if (depthRow)
            depthRow->setAlpha(mode == (int)Motion::Drawn || mode == (int)Motion::Rotation ||
                                       mode == (int)Motion::Vertical || mode == (int)Motion::Beat
                                   ? 0.45f
                                   : 1.0f);
    }
    if (cloudTab)
    {
        const int n = proc.engine.cloudGrainsNow.load();
        if (n != shownGrains)
        {
            shownGrains = n;
            repaint(tabBox.withHeight(36));
        }
    }
    const auto mnames = motionNames();
    for (int s = 0; s < kNumStops; ++s)
    {
        const auto txt =
            rysum::tr(mnames[(int)proc.apvts.getRawParameterValue(RysumProcessor::motionParamId(s))->load()]);
        const bool pulled =
            proc.apvts.getRawParameterValue(RysumProcessor::stopParamId(s))->load() > 0.5f;
        if (stopButtons[(size_t)s]->motion != txt || stopButtons[(size_t)s]->pulled != pulled)
        {
            stopButtons[(size_t)s]->motion = txt;
            stopButtons[(size_t)s]->pulled = pulled;
            stopButtons[(size_t)s]->repaint();
        }
    }
    {
        auto raw = [this](const char *id) { return proc.apvts.getRawParameterValue(id)->load(); };
        const bool on = raw("inpOn") > 0.5f;
        juce::String st =
            on ? juce::String(raw("inpMode") > 0.5f ? "Stereo" : "Mono") : rysum::tr("aus");
        if (on)
        {
            const int f = juce::roundToInt(raw("inpFollow"));
            if (f == kNumStops + 1)
                st << rysum::tr(" \xc2\xb7 beim Spieler");
            else if (f > 0)
                st << rysum::tr(" \xc2\xb7 auf ")
                   << prettyLabel(kStops[(size_t)juce::jlimit(0, kNumStops - 1, f - 1)].label);
            if (std::abs(raw("inpSpin")) > 0.05f)
                st << rysum::tr(" \xc2\xb7 kreist");
            if (raw("inpGate") > 0.5f)
                st << rysum::tr(" \xc2\xb7 Tasten");
        }
        if (inputRow.status != st || inputRow.on != on)
        {
            inputRow.status = st;
            inputRow.on = on;
            inputRow.repaint();
        }
        const float pk = proc.engine.inPeak.load();
        inMeterShown = juce::jmax(pk, inMeterShown * 0.85f);
        // the Vox humana
        const bool von = raw("voxOn") > 0.5f;
        juce::String vs = von ? rysum::tr("gezogen") : rysum::tr("ab");
        if (raw("inPlays") > 0.5f)
            vs << rysum::tr(" \xc2\xb7 Eingang spielt");
        if (voxRow.status != vs || voxRow.on != von)
        {
            voxRow.status = vs;
            voxRow.on = von;
            voxRow.repaint();
        }
    }
    circle.repaint();
    pipeStrip.repaint();
    repaint(right);
}

void SpaceView::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.setColour(col::line);
    g.fillRect(left.getRight() - 1, left.getY(), 1, left.getHeight());

    if (motionButtons[8].isVisible() && !motionSaalLabel.isEmpty())
    {
        // the row of the motions in the Saal
        g.setFont(A.romanFont(12.5f));
        g.setColour(col::dim);
        g.drawText(rysum::tr("im Saal:"), motionSaalLabel.withTrimmedRight(6),
                   juce::Justification::centredRight);
    }
    g.setFont(A.monoFont(11.0f));
    g.setColour(col::mute);
    auto top = left.reduced(28, 0).withTrimmedTop(16).withHeight(16);
    g.drawText(((rysum::tr("Draufsicht \xc2\xb7 Mitte = Zenit \xc2\xb7 "
                                                   "Rand = Horizont \xc2\xb7 gro\xc3\x9f = nah"))),
               top, juce::Justification::centredLeft);
    g.drawText(((rysum::tr("Punkt ziehen = Pfeife \xc2\xb7 Fl\xc3\xa4"
                                                   "che ziehen = Register drehen"))),
               top, juce::Justification::centredRight);

    // stop list header + dot legend + motion
    g.setColour(col::mute);
    g.setFont(A.sansFont(11.0f).withExtraKerningFactor(0.18f));
    g.drawText(rysum::tr("Register").toUpperCase(), stopsBox.withHeight(18), juce::Justification::centredLeft);
    g.setFont(A.monoFont(11.0f));
    g.drawText(rysum::tr("Bewegung"), stopsBox.withHeight(18), juce::Justification::centredRight);
    if (inputSel)
    {
        paintInput(g);
        return;
    }
    if (voxSel)
    {
        paintVox(g);
        return;
    }
    drawSectionTitle(g, layoutBox,
                     rysum::tr("Anordnung ") + juce::String(juce::CharPointer_UTF8("\xc2\xb7 ")) +
                         prettyLabel(kStops[(size_t)selected].label));
    const char *names[]{"Breite", "Mitte", "H\xc3\xb6he", "Streuung", "Abstand"};
    juce::Slider *sl[]{&width, &centre, &elevation, &spread, &distance};
    for (int i = 0; i < 5; ++i)
    {
        auto b = sl[i]->getBounds();
        g.setFont(A.sansFont(13.0f));
        g.setColour(col::ink);
        g.drawText(rysum::tr(names[i]),
                   b.withX(right.getX()).withWidth(96), juce::Justification::centredLeft);
        g.setFont(A.monoFont(11.0f));
        g.setColour(col::dim);
        g.drawText(i == 4 ? juce::String(sl[i]->getValue(), sl[i]->getValue() < 10.0 ? 2 : 1) + " m"
                          : juce::String(juce::roundToInt(sl[i]->getValue())) +
                                juce::String(juce::CharPointer_UTF8("\xc2\xb0")),
                   b.withX(b.getRight()).withWidth(52), juce::Justification::centredRight);
    }

    {
        g.setFont(A.sansFont(13.0f));
        g.setColour(col::ink);
        g.drawText(rysum::tr("Pfeifen"), pipeStripLabel.withWidth(96), juce::Justification::centredLeft);
        int on = 0;
        for (int k = 0; k < kNumKeys; ++k)
            on += proc.isPipeMuted(selected, k) ? 0 : 1;
        g.setFont(A.monoFont(11.0f));
        g.setColour(col::dim);
        g.drawText(juce::String(on) + "/" + juce::String(kNumKeys),
                   pipeStripLabel.withX(pipeStripLabel.getRight() - 50).withWidth(50),
                   juce::Justification::centredRight);
    }
    if (pipeTab)
    {
        drawSectionTitle(g, tabBox, rysum::tr("Pfeife"));
    }
    else if (cloudTab)
    {
        drawSectionTitle(g, tabBox, rysum::tr("Wolke"));
        g.setFont(A.monoFont(10.0f));
        g.setColour(col::faint);
        const int n = proc.engine.cloudGrainsNow.load();
        g.drawText(n > 0 ? juce::String(n) + rysum::tr(" K\xc3\xb6rner") : rysum::tr("K\xc3\xb6rnerwolke"),
                   juce::Rectangle<int>(tabBox.getX() + 120, tabBox.getY() + 9,
                                        tabMotion.getX() - 8 - tabBox.getX() - 120, 20),
                   juce::Justification::centredRight);
        g.setFont(A.sansFont(12.0f));
        g.setColour(col::mute);
        if (cloudNote.getHeight() > 14)
            g.drawFittedText(rysum::tr("Jede klingende Pfeife dieses Registers sendet K\xc3\xb6rner ihres "
                                "eigenen Klangs aus, jedes aus einer anderen Richtung "
                                "um sie herum. Mit der Bewegung zieht die Wolke mit."),
                             cloudNote, juce::Justification::topLeft,
                             juce::jmax(1, cloudNote.getHeight() / 15));
    }
    else if (!hallTab)
    {
        drawSectionTitle(g, tabBox, rysum::tr("Bewegung"));
        g.setFont(A.monoFont(10.0f));
        g.setColour(col::faint);
        g.drawText(rysum::tr("Tempo negativ = Gegenrichtung"),
                   juce::Rectangle<int>(tabBox.getX() + 120, tabBox.getY() + 9,
                                        tabMotion.getX() - 8 - tabBox.getX() - 120, 20),
                   juce::Justification::centredRight);
        // the orbit from above (front up): distance as radius, with the current ellipse settings
        const auto prm = proc.readParams();
        const float e = prm.ellipse[(size_t)selected], dir = prm.ellipseDir[(size_t)selected];
        const int lobes = prm.ellipseLobes[(size_t)selected];
        auto pr = ellPreview.toFloat();
        const auto c = pr.getCentre();
        const float R = juce::jmin(pr.getWidth(), pr.getHeight()) * 0.5f - 2.0f;
        g.setColour(col::line);
        g.drawEllipse(juce::Rectangle<float>(2 * R, 2 * R).withCentre(c), 0.8f);
        juce::Path orbit;
        for (int i = 0; i <= 96; ++i)
        {
            const float az = 360.0f * (float)i / 96.0f;
            const float d = 1.0f - e * std::cos((float)lobes * juce::degreesToRadians(az - dir));
            const float rr2 = R * juce::jlimit(0.05f, 1.9f, d) / (1.0f + e);
            const float a = juce::degreesToRadians(az);
            const juce::Point<float> q{c.x - rr2 * std::sin(a), c.y - rr2 * std::cos(a)};
            if (i == 0)
                orbit.startNewSubPath(q);
            else
                orbit.lineTo(q);
        }
        g.setColour(col::ink.withAlpha(0.85f));
        g.strokePath(orbit, juce::PathStrokeType(1.2f));
        g.setColour(col::ink);
        g.fillEllipse(juce::Rectangle<float>(4.0f, 4.0f).withCentre(c));
        g.setFont(A.monoFont(9.0f));
        g.setColour(col::faint);
        g.drawText(rysum::tr("vorn"), pr.withHeight(9.0f).translated(0.0f, -9.0f),
                   juce::Justification::centred);
    }
    else
        drawSectionTitle(g, tabBox, rysum::tr("Hall"), {});
    if (hallTab)
    {
        g.setFont(A.monoFont(10.0f));
        g.setColour(col::mute);
        g.drawText(proc.readParams().room.on
                       ? rysum::tr("pausiert \xe2\x80\x93 der Saal ist an")
                       : rysum::trText(proc.getIrStatus()),
                   juce::Rectangle<int>(tabBox.getX() + 70, tabBox.getY() + 9,
                                        tabMotion.getX() - 8 - tabBox.getX() - 70, 20),
                   juce::Justification::centredRight);
    }
}
} // namespace rysum::ui

namespace rysum::ui
{
void SpaceView::paintVox(juce::Graphics &g)
{
    auto &A = Assets::get();
    const bool on = proc.apvts.getRawParameterValue("voxOn")->load() > 0.5f;
    drawSectionTitle(g, inputBox, rysum::tr("Vox humana 8\xe2\x80\xb2 \xc2\xb7 neuronal"),
                     on ? juce::String() : rysum::tr("ab"));
    g.setFont(A.sansFont(13.0f));
    g.setColour(col::ink);
    g.drawText(rysum::tr("Bewegung"), voxMotionLabel, juce::Justification::centredLeft);
    g.setFont(A.romanFont(13.0f));
    g.setColour(col::dim);
    g.drawFittedText(
        rysum::tr("Ein Register ohne Pfeifen: ein Netz (NeuralRysum), das die Rysumer Orgel spielen gelernt hat, "
            "erzeugt jeden Ton. Seine acht Pfeifen sind acht eigene Quellen im Raum (Stimme 1 auf Pfeife 1 "
            "\xe2\x80\xa6), in einer Reihe um seinen Ort \xe2\x80\x93 in der Draufsicht ziehen = Richtung und "
            "H\xc3\xb6he \xe2\x80\x93, und sie bewegen sich wie die Register (Rotation, Pendel, Drift, "
            "Vertikal, Spr\xc3\xbcnge). Der Nachhall des eigenen Raums bleibt in der Mitte. Im Saal (3D) "
            "sind sie gl\xc3\xa4serne Pfeifen, so lang wie der Ton, den sie gerade singen.\n"
            "Klangfarbe und \xe2\x80\x9e" "Eingang spielt die Orgel\xe2\x80\x9c: auf dem Spieltisch "
            "(Vox \xe2\x80\xa6). Alle Regler sind auch Modulationsziele (Gruppe Vox humana)."),
        voxHelp, juce::Justification::topLeft, 9);
}

void SpaceView::paintInput(juce::Graphics &g)
{
    auto &A = Assets::get();
    const bool on = proc.apvts.getRawParameterValue("inpOn")->load() > 0.5f;
    drawSectionTitle(g, inputBox, rysum::tr("Eingang \xc2\xb7 Audio"),
                     on ? juce::String() : rysum::tr("aus"));

    // input meter (raw, before the level): -60 .. 0 dBFS
    {
        auto m = inMeter;
        g.setFont(A.romanFont(11.5f));
        g.setColour(col::dim);
        g.drawText(rysum::tr("Am Eingang"), m.removeFromLeft(84),
                   juce::Justification::centredLeft);
        const float dB = inMeterShown > 1.0e-6f ? 20.0f * std::log10(inMeterShown) : -100.0f;
        auto txt = m.removeFromRight(64);
        g.setFont(A.monoFont(10.0f));
        g.setColour(dB > -0.5f ? col::rubric.brighter(0.5f) : col::dim);
        g.drawText(dB < -59.0f ? juce::String::fromUTF8("\xe2\x80\x93")
                               : juce::String(dB, 1) + " dB",
                   txt, juce::Justification::centredRight);
        auto bar = m.withSizeKeepingCentre(m.getWidth(), 6).toFloat();
        g.setColour(col::line);
        g.fillRect(bar);
        const float f = juce::jlimit(0.0f, 1.0f, (dB + 60.0f) / 60.0f);
        g.setColour(on ? col::ink.withAlpha(0.85f) : col::faint);
        g.fillRect(bar.withWidth(bar.getWidth() * f));
        g.setColour(col::bg);
        for (float t : {-48.0f, -36.0f, -24.0f, -12.0f, -6.0f})
            g.fillRect(bar.getX() + bar.getWidth() * (t + 60.0f) / 60.0f, bar.getY(), 1.0f,
                       bar.getHeight());
    }

    // what it does and how audio gets in
    juce::AttributedString as;
    as.setJustification(juce::Justification::topLeft);
    as.setLineSpacing(2.0f);
    auto body = [&](const juce::String &t)
    { as.append(t, A.sansFont(12.5f), col::dim); };
    auto head = [&](const juce::String &t)
    { as.append(t, A.sansFont(12.5f), col::ink); };
    body(rysum::tr("Live-Audio im selben Raum wie die Pfeifen: Ort, Abstand (mit Laufzeit, Luft und "
         "Doppler), Saal oder Impulsantwort, "
         "Effekte, Verfall und Lucier wirken auch auf den Eingang. Sein Pegel ist au\xc3\x9f"
         "erdem die Modulationsquelle "
         "\xe2\x80\x9e"
         "Eingang (Pegel)\xe2\x80\x9c \xe2\x80\x93 auch wenn er aus ist.\n\n"));
#if RYSUM_FX
    head("Rysum FX ");
    body(rysum::tr("liegt auf einer Audiospur: ihr Audio ist der Eingang. Die Orgel spielt, wenn eine "
         "MIDI-Spur hierher geschickt wird "
         "(Ableton: \xe2\x80\x9eMIDI To\xe2\x80\x9c \xe2\x86\x92 diese Spur \xc2\xb7 Reaper: Send "
         "mit MIDI).\n"));
#else
    head("Reaper: ");
    body(rysum::tr("Audio auf der Rysum-Spur geht direkt hinein; andere Spuren per Send auf die "
         "Kan\xc3\xa4le 3/4 (Sidechain).\n"));
    head("Ableton Live: ");
    body(rysum::tr("\xe2\x80\x9eRysum FX\xe2\x80\x9c auf die Audiospur legen (Mikrofon: Monitor "
         "\xe2\x80\x9eIn\xe2\x80\x9c) und eine MIDI-Spur "
         "mit \xe2\x80\x9eMIDI To\xe2\x80\x9c dorthin schicken. Das Instrument hat au\xc3\x9f"
         "erdem einen Sidechain-Eingang.\n"));
    head("Standalone: ");
    body(rysum::tr("Audio-Einstellungen \xe2\x86\x92 Eingang w\xc3\xa4hlen und \xe2\x80\x9eMute audio "
         "input\xe2\x80\x9c ausschalten (Kopfh\xc3\xb6rer: R\xc3\xbc"
         "ckkopplung).\n"));
#endif
    juce::TextLayout tl;
    tl.createLayout(as, (float)inHelp.getWidth());
    tl.draw(g, inHelp.toFloat());
}
} // namespace rysum::ui
