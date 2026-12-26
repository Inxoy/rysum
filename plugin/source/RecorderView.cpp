#include "RecorderView.h"
#include "DeviceDelay.h"

namespace rysum::ui
{
namespace
{
constexpr double kGrids[]{1.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125};
const char *const kGridNames[]{"1/4", "1/8", "1/8 T", "1/16", "1/16 T", "1/32"};
constexpr double kRates[]{0.0, 44100.0, 48000.0, 88200.0, 96000.0};

juce::String u8(const char *s) { return juce::String::fromUTF8(s); }
} // namespace

// ---------------------------------------------------------------------------
// the timeline
// ---------------------------------------------------------------------------
float RecTimeline::xOf(double s) const
{
    return (float)kHeadW + (float)((s - viewStart) / viewLen * (double)(getWidth() - kHeadW));
}

double RecTimeline::secondsOf(float x) const
{
    return viewStart + (double)(x - (float)kHeadW) / juce::jmax(1.0, (double)(getWidth() - kHeadW)) * viewLen;
}

double RecTimeline::lengthSeconds() const
{
    const auto r = owner.rec().shown();
    if (r == nullptr)
        return 0.0;
    return juce::jmax((double)r->length() / r->rate, owner.rec().recordedSeconds());
}

int RecTimeline::numTracks() const
{
    const auto r = owner.rec().shown();
    return r != nullptr ? (int)r->tracks.size() : 0;
}

juce::Rectangle<int> RecTimeline::laneRect(int lane) const
{
    auto r = getLocalBounds().withTrimmedTop(kRulerH);
    const int n = numTracks();
    const int sound = n == 0 ? r.getHeight() : juce::jlimit(60, 130, r.getHeight() * 2 / (3 + 2 * n));
    if (lane == 0)
        return r.removeFromTop(sound);
    r.removeFromTop(sound);
    const int h = r.getHeight() / juce::jmax(1, n);
    return r.withTrimmedTop((lane - 1) * h).withHeight(lane == n ? r.getHeight() - (n - 1) * h : h);
}

juce::Rectangle<int> RecTimeline::trackButton(int track, int which) const
{
    const auto r = laneRect(track + 1);
    return {10 + which * 32, juce::jmin(r.getY() + 26, r.getBottom() - 18), 28, 16};
}

void RecTimeline::showAll()
{
    viewStart = 0.0;
    viewLen = juce::jmax(2.0, lengthSeconds() * 1.02);
    dirty();
}

void RecTimeline::zoom(double f, double around)
{
    const double most = juce::jmax(4.0, lengthSeconds() * 1.1);
    const double len = juce::jlimit(0.5, most, viewLen * f);
    viewStart = juce::jlimit(0.0, juce::jmax(0.0, most - len), around - (around - viewStart) * len / viewLen);
    viewLen = len;
    dirty();
}

void RecTimeline::positionMoved()
{
    const auto r = owner.rec().shown();
    const double s = r != nullptr ? (double)owner.rec().position() / r->rate : 0.0;
    // what runs stays in sight
    if (owner.rec().busy() && drag == Drag::none)
    {
        if (owner.rec().isRecording() && viewStart <= 0.0 && s > viewLen * 0.96 && viewLen < 60.0)
        {
            viewLen = juce::jmin(60.0, viewLen * 1.5);
            dirty();
        }
        else if (s > viewStart + viewLen * 0.98 || s < viewStart)
        {
            viewStart = juce::jmax(0.0, s - viewLen * 0.05);
            dirty();
        }
    }
    const float x = xOf(s);
    if (std::abs(x - lastX) < 0.3f)
        return;
    for (const float at : {lastX, x})
        repaint(juce::Rectangle<float>(at - 6.0f, 0.0f, 12.0f, (float)getHeight()).toNearestInt());
    lastX = x;
}

void RecTimeline::paint(juce::Graphics &g)
{
    const float scale = juce::jlimit(1.0f, 3.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const int w = juce::roundToInt((float)getWidth() * scale), h = juce::roundToInt((float)getHeight() * scale);
    if (w < 1 || h < 1)
        return;
    if (layerDirty || layer.getWidth() != w || layer.getHeight() != h || layerScale != scale)
    {
        layer = juce::Image(juce::Image::RGB, w, h, true);
        layerScale = scale;
        layerDirty = false;
        juce::Graphics lg(layer);
        lg.addTransform(juce::AffineTransform::scale(scale));
        draw(lg);
    }
    g.drawImage(layer, getLocalBounds().toFloat());
    const auto r = owner.rec().shown();
    if (r == nullptr)
        return;
    const float x = xOf((double)owner.rec().position() / r->rate);
    lastX = x;
    if (x >= (float)kHeadW)
    {
        g.setColour(owner.rec().isRecording() ? col::rubric.brighter(0.4f) : col::white);
        g.fillRect(x - 0.5f, (float)kBandH, 1.5f, (float)(getHeight() - kBandH));
        juce::Path p;
        p.addTriangle(x - 5.0f, (float)kBandH, x + 5.0f, (float)kBandH, x, (float)kBandH + 7.0f);
        g.fillPath(p);
    }
}

void RecTimeline::draw(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.fillAll(col::bg);
    const auto r = owner.rec().shown();
    if (r == nullptr)
    {
        g.setColour(col::dim);
        g.setFont(A.romanFont(15.0f));
        g.drawFittedText(tr("Noch keine Aufnahme. \xe2\x97\x8f Aufnahme dr\xc3\xbc" "cken und spielen: Noten und Ton werden zugleich "
                            "festgehalten."),
                         getLocalBounds().reduced(60, 40), juce::Justification::centred, 3);
        return;
    }
    // the lanes
    for (int l = 0; l <= numTracks(); ++l)
    {
        const auto lane = laneRect(l);
        const auto body = lane.withTrimmedLeft(kHeadW);
        g.setColour(l == 0 ? col::panel : l % 2 == 1 ? col::bg : col::panel.withAlpha(0.6f));
        g.fillRect(lane);
        {
            // bars (beats when there is room)
            juce::Graphics::ScopedSaveState ss(g);
            g.reduceClipRegion(body);
            const double beat = 60.0 / r->bpm;
            const double px = beat / viewLen * body.getWidth();
            const bool beats = px >= 9.0;
            double step = beats ? beat : beat * r->beatsPerBar;
            while (step / viewLen * body.getWidth() < 9.0)
                step *= 2.0;
            for (double i = std::ceil(viewStart / step); i * step < viewStart + viewLen; i += 1.0)
            {
                const bool bar = !beats || (int64_t)i % r->beatsPerBar == 0;
                g.setColour(col::line.withMultipliedAlpha(bar ? 1.0f : 0.5f));
                g.fillRect(xOf(i * step), (float)body.getY(), 1.0f, (float)body.getHeight());
            }
            if (l == 0)
                drawSound(g, body);
            else if (owner.rec().isRecording() && l == numTracks())
                owner.rec().withLiveNotes([&](const std::vector<RecEvent> &ev) { drawNotes(g, body, ev, true); });
            else
                drawNotes(g, body, r->tracks[(size_t)l - 1].ev, r->tracks[(size_t)l - 1].on);
        }
        // its head
        g.setColour(col::panel.brighter(0.03f));
        g.fillRect(lane.withWidth(kHeadW));
        g.setColour(col::ink);
        g.setFont(A.romanFont(12.5f));
        const auto head = lane.withWidth(kHeadW).reduced(10, 0);
        g.drawText(l == 0 ? tr("Ton", "Aufnahme") : r->tracks[(size_t)l - 1].name, head.withTrimmedTop(6).withHeight(18), juce::Justification::centredLeft);
        g.setFont(A.monoFont(9.5f));
        g.setColour(col::mute);
        if (l == 0)
        {
            const float peak = [&]
            {
                const juce::ScopedLock sl(r->envelope->lock);
                return r->envelope->peak;
            }();
            const auto line = head.withTrimmedTop(25).withHeight(14);
            if (r->samples > 0 || owner.rec().isRecording())
            {
                g.drawText(owner.formatText(*r), line, juce::Justification::centredLeft);
                if (peak > 1.0f)
                    g.setColour(col::rubric.brighter(0.4f));
                g.drawText(peak > 1.0e-5f ? tr("Spitze ") + juce::String(juce::Decibels::gainToDecibels(peak), 1) + " dB" : tr("still"),
                           line.translated(0, 15), juce::Justification::centredLeft);
            }
        }
        else if (!owner.rec().isRecording())
        {
            const auto &t = r->tracks[(size_t)l - 1];
            for (int b = 0; b < 2; ++b)
            {
                const auto q = trackButton(l - 1, b).toFloat();
                const bool lit = b == 0 && t.on;
                if (lit)
                {
                    g.setColour(col::ink);
                    g.fillRect(q);
                }
                g.setColour(col::border);
                g.drawRect(q, 1.0f);
                g.setColour(lit ? col::bg : col::dim);
                g.drawText(b == 0 ? tr("an") : u8("\xe2\x80\xa6"), q, juce::Justification::centred);
            }
        }
        g.setColour(col::border);
        g.fillRect(lane.getX(), lane.getBottom() - 1, lane.getWidth(), 1);
    }
    // what is not in the chosen part steps back
    const bool dragging = drag == Drag::partA || drag == Drag::partB || drag == Drag::partNew;
    const auto from = dragging ? partFrom : r->from, to = dragging ? partTo : r->to;
    if (!owner.rec().isRecording() && (from > 0 || to > 0))
    {
        const auto body = getLocalBounds().withTrimmedLeft(kHeadW).withTrimmedTop(kRulerH).toFloat();
        const float xa = juce::jlimit(body.getX(), body.getRight(), xOf((double)from / r->rate)),
                    xb = juce::jlimit(body.getX(), body.getRight(), to > 0 ? xOf((double)to / r->rate) : body.getRight());
        g.setColour(col::bg.withAlpha(0.62f));
        g.fillRect(body.withRight(xa));
        g.fillRect(body.withLeft(xb));
    }
    drawRuler(g, getLocalBounds().withHeight(kRulerH));
    g.setColour(col::border);
    g.fillRect(kHeadW, 0, 1, getHeight());
}

void RecTimeline::drawRuler(juce::Graphics &g, juce::Rectangle<int> r)
{
    auto &A = Assets::get();
    const auto rec = owner.rec().shown();
    g.setColour(col::bg);
    g.fillRect(r);
    auto body = r.withTrimmedLeft(kHeadW);
    {
        juce::Graphics::ScopedSaveState ss(g);
        g.reduceClipRegion(body);
        const auto band = body.withHeight(kBandH).toFloat();
        g.setColour(col::panel);
        g.fillRect(band);
        // the part chosen (all of it, when none is)
        const bool dragging = drag == Drag::partA || drag == Drag::partB || drag == Drag::partNew;
        const auto from = dragging ? partFrom : rec->from;
        const auto to = dragging ? partTo : rec->end();
        const bool part = dragging || rec->partChosen();
        if (!owner.rec().isRecording())
        {
            const float xa = xOf((double)from / rec->rate), xb = xOf((double)to / rec->rate);
            g.setColour(part ? col::rubric.withAlpha(0.55f) : col::faint.withAlpha(0.22f));
            g.fillRect(xa, band.getY() + 2.0f, juce::jmax(2.0f, xb - xa), band.getHeight() - 4.0f);
            g.setColour(part ? col::rubric.brighter(0.4f) : col::faint);
            g.fillRect(xa, band.getY() + 1.0f, 2.5f, band.getHeight() - 2.0f);
            g.fillRect(xb - 2.5f, band.getY() + 1.0f, 2.5f, band.getHeight() - 2.0f);
        }
        // minutes and seconds, and the bars under them
        static constexpr double steps[]{0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600};
        double step = 7200.0;
        for (const double s : steps)
            if (s / viewLen * body.getWidth() >= 74.0)
            {
                step = s;
                break;
            }
        const double beat = 60.0 / rec->bpm;
        for (double i = std::floor(viewStart / step); i * step < viewStart + viewLen; i += 1.0)
        {
            const double s = i * step;
            const float x = xOf(s);
            g.setColour(col::faint);
            g.fillRect(x, (float)r.getBottom() - 8.0f, 1.0f, 7.0f);
            g.setColour(col::ink.withAlpha(0.85f));
            g.setFont(A.monoFont(10.0f));
            g.drawText(RecorderView::timeText(s, step < 1.0), juce::Rectangle<float>(x + 4.0f, (float)kBandH, 70.0f, 13.0f),
                       juce::Justification::centredLeft);
            const double b = std::floor(s / beat + 1.0e-6);
            g.setColour(col::mute);
            g.setFont(A.monoFont(8.5f));
            g.drawText(juce::String((int)(b / rec->beatsPerBar) + 1) + "." + juce::String((int)b % rec->beatsPerBar + 1),
                       juce::Rectangle<float>(x + 4.0f, (float)kBandH + 12.0f, 70.0f, 11.0f), juce::Justification::centredLeft);
        }
    }
    auto head = r.withWidth(kHeadW).reduced(10, 0);
    g.setColour(col::mute);
    g.setFont(A.monoFont(9.5f));
    g.drawText(tr("Auswahl", "Aufnahme"), head.removeFromTop(kBandH), juce::Justification::centredLeft);
    g.drawText(tr("Takt.Schlag \xc2\xb7 ") + juce::String(rec->bpm, rec->bpm == std::floor(rec->bpm) ? 0 : 1) + " BPM", head,
               juce::Justification::centredLeft);
    g.setColour(col::border);
    g.fillRect(r.getX(), r.getBottom() - 1, r.getWidth(), 1);
}

void RecTimeline::drawSound(juce::Graphics &g, juce::Rectangle<int> r)
{
    const auto rec = owner.rec().shown();
    const auto b = r.toFloat().reduced(0.0f, 5.0f);
    const float mid = b.getCentreY(), half = b.getHeight() * 0.5f;
    g.setColour(col::border);
    g.fillRect(b.getX(), mid - 0.5f, b.getWidth(), 1.0f);
    const juce::ScopedLock sl(rec->envelope->lock);
    const auto &lo = rec->envelope->lo, &hi = rec->envelope->hi;
    const int count = (int)juce::jmin(lo.size(), hi.size());
    if (count == 0)
        return;
    const double perPx = viewLen / b.getWidth() * rec->rate / RecEnvelope::kFrames;
    const double first = viewStart * rec->rate / RecEnvelope::kFrames;
    juce::RectangleList<float> list;
    for (int x = 0; x < (int)b.getWidth(); ++x)
    {
        const int i0 = (int)(first + x * perPx), i1 = juce::jmax(i0 + 1, (int)(first + (x + 1) * perPx));
        if (i0 >= count)
            break;
        int l = 0, h = 0;
        for (int i = juce::jmax(0, i0); i < juce::jmin(count, i1); ++i)
        {
            l = juce::jmin(l, (int)lo[(size_t)i]);
            h = juce::jmax(h, (int)hi[(size_t)i]);
        }
        // (a little lifted, so quiet playing is seen too: the square root of the level)
        const float up = std::sqrt((float)h / 127.0f) * half, down = std::sqrt((float)-l / 127.0f) * half;
        list.addWithoutMerging({b.getX() + (float)x, mid - up, 1.0f, juce::jmax(1.0f, up + down)});
    }
    g.setColour(owner.rec().isRecording() ? col::rubric.brighter(0.35f) : col::ink.withAlpha(0.8f));
    g.fillRectList(list);
}

void RecTimeline::drawNotes(juce::Graphics &g, juce::Rectangle<int> r, const std::vector<RecEvent> &ev, bool on)
{
    const auto rec = owner.rec().shown();
    int lo = 127, hi = 0;
    for (const auto &e : ev)
        if (e.m.isNoteOn())
        {
            lo = juce::jmin(lo, e.m.getNoteNumber());
            hi = juce::jmax(hi, e.m.getNoteNumber());
        }
    if (hi < lo)
        return;
    // (at least two octaves, so a few notes do not become beams)
    while (hi - lo < 24)
    {
        lo = juce::jmax(0, lo - 1);
        hi = juce::jmin(127, hi + 1);
    }
    const auto b = r.toFloat().reduced(0.0f, 5.0f);
    const float row = b.getHeight() / (float)(hi - lo + 1);
    // every C a fine line
    for (int k = lo; k <= hi; ++k)
        if (k % 12 == 0)
        {
            g.setColour(col::line);
            g.fillRect(b.getX(), b.getBottom() - (float)(k - lo) * row, b.getWidth(), 1.0f);
        }
    std::map<int, std::pair<int64_t, int>> open;
    const double end = (double)owner.rec().position();
    auto note = [&](int key, int64_t a, double z, int vel)
    {
        const float x0 = xOf((double)a / rec->rate), x1 = xOf(z / rec->rate);
        if (x1 < b.getX() || x0 > b.getRight())
            return;
        const float h = juce::jlimit(2.0f, 9.0f, row - 0.6f);
        const float y = b.getBottom() - ((float)(key - lo) + 0.5f) * row - 0.5f * h;
        const auto q = juce::Rectangle<float>(x0, y, juce::jmax(2.0f, x1 - x0 - 0.5f), h);
        g.setColour(on ? col::ink.withAlpha(0.45f + 0.5f * (float)vel / 127.0f) : col::faint.withAlpha(0.35f));
        g.fillRect(q);
        if (on)
        {
            g.setColour(col::rubric.brighter(0.3f));
            g.fillRect(q.withWidth(juce::jmin(2.0f, q.getWidth()))); // (where it was struck)
        }
    };
    for (const auto &e : ev)
    {
        if (!e.m.isNoteOnOrOff())
            continue;
        const int k = e.m.getChannel() * 128 + e.m.getNoteNumber();
        if (const auto it = open.find(k); it != open.end())
        {
            note(k % 128, it->second.first, (double)e.t, it->second.second);
            open.erase(it);
        }
        if (e.m.isNoteOn())
            open[k] = {e.t, e.m.getVelocity()};
    }
    for (const auto &o : open)
        note(o.first % 128, o.second.first, juce::jmax(end, (double)o.second.first), o.second.second);
}

RecTimeline::Drag RecTimeline::edgeAt(juce::Point<float> p) const
{
    const auto r = owner.rec().current();
    if (r == nullptr || p.y >= (float)kBandH || p.x < (float)kHeadW - 4.0f)
        return Drag::none;
    if (std::abs(p.x - xOf((double)r->from / r->rate)) < 6.0f)
        return Drag::partA;
    if (std::abs(p.x - xOf((double)r->end() / r->rate)) < 6.0f)
        return Drag::partB;
    return Drag::partNew;
}

void RecTimeline::mouseDown(const juce::MouseEvent &e)
{
    owner.grabKeyboardFocus();
    drag = Drag::none;
    const auto r = owner.rec().current();
    if (r == nullptr || owner.rec().isRecording())
        return;
    for (int t = 0; t < (int)r->tracks.size(); ++t)
    {
        if (trackButton(t, 0).contains(e.getPosition()))
            return owner.rec().setTrackOn(t, !r->tracks[(size_t)t].on);
        if (trackButton(t, 1).contains(e.getPosition()) || (e.mods.isPopupMenu() && laneRect(t + 1).contains(e.getPosition())))
            return owner.showTrackMenu(t);
    }
    if (e.x < kHeadW - 4)
        return;
    drag = edgeAt(e.position);
    partFrom = r->from;
    partTo = r->end();
    if (drag == Drag::none)
    {
        drag = Drag::seek;
        owner.rec().seek((int64_t)(juce::jmax(0.0, secondsOf(e.position.x)) * r->rate));
        repaint();
    }
    else if (drag == Drag::partNew)
        dragFrom = juce::jmax(0.0, secondsOf(e.position.x));
}

void RecTimeline::mouseDrag(const juce::MouseEvent &e)
{
    const auto r = owner.rec().current();
    if (r == nullptr || drag == Drag::none)
        return;
    double s = juce::jlimit(0.0, (double)r->length() / r->rate, secondsOf(e.position.x));
    if (drag == Drag::seek)
        return; // (one click, one place: the notes would stutter along)
    if (e.mods.isShiftDown())
    {
        const double beat = 60.0 / r->bpm; // (to the beat)
        s = std::round(s / beat) * beat;
    }
    const auto t = (int64_t)(s * r->rate);
    if (drag == Drag::partA)
        partFrom = juce::jmin(t, partTo - (int64_t)(0.1 * r->rate));
    else if (drag == Drag::partB)
        partTo = juce::jmax(t, partFrom + (int64_t)(0.1 * r->rate));
    else if (e.mouseWasDraggedSinceMouseDown())
    {
        const auto a = (int64_t)(dragFrom * r->rate);
        partFrom = juce::jmin(a, t);
        partTo = juce::jmax(a, t);
    }
    dirty();
}

void RecTimeline::mouseUp(const juce::MouseEvent &e)
{
    const auto d = std::exchange(drag, Drag::none);
    const auto r = owner.rec().current();
    if (r != nullptr && (d == Drag::partA || d == Drag::partB || (d == Drag::partNew && e.mouseWasDraggedSinceMouseDown())))
    {
        owner.rec().setPart(partFrom, partTo);
        if (owner.rec().busy() || owner.rec().position() < r->from || owner.rec().position() > r->end())
        {
            if (owner.rec().busy())
                owner.rec().settingsChanged();
            else
                owner.rec().seek(r->from);
        }
    }
    dirty();
}

void RecTimeline::mouseMove(const juce::MouseEvent &e)
{
    const auto d = edgeAt(e.position);
    setMouseCursor(d == Drag::partA || d == Drag::partB ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
}

void RecTimeline::mouseDoubleClick(const juce::MouseEvent &e)
{
    const auto r = owner.rec().current();
    if (r == nullptr || owner.rec().isRecording())
        return;
    if (e.x >= kHeadW && e.y < kBandH)
        owner.rec().setPart(0, 0);
    else if (e.x < kHeadW)
        for (int t = 0; t < (int)r->tracks.size(); ++t)
            if (laneRect(t + 1).withHeight(24).contains(e.getPosition()))
                owner.askTrackName(t);
}

void RecTimeline::mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w)
{
    if (e.mods.isShiftDown() || std::abs(w.deltaX) > std::abs(w.deltaY))
    {
        const double most = juce::jmax(0.0, lengthSeconds() * 1.1 - viewLen);
        viewStart = juce::jlimit(0.0, most, viewStart - (double)(w.deltaX != 0.0f ? w.deltaX : w.deltaY) * viewLen);
        dirty();
    }
    else
        zoom(std::pow(0.5, (double)w.deltaY * 2.0), juce::jmax(0.0, secondsOf(e.position.x)));
}

juce::String RecTimeline::getTooltip()
{
    const auto p = getMouseXYRelative();
    if (p.y < kBandH && p.x >= kHeadW)
        return tr("Der Teil, der abgespielt, wiederholt und exportiert wird: die Enden ziehen oder einen neuen Rahmen ziehen (Umschalt: auf "
                  "den Schlag). Doppelklick: alles. Die Aufnahme selbst wird nicht beschnitten.");
    const auto r = owner.rec().current();
    if (r != nullptr && p.x < kHeadW && !owner.rec().isRecording())
        for (int t = 0; t < (int)r->tracks.size(); ++t)
        {
            if (trackButton(t, 0).contains(p))
                return tr("Spielt diese Spur mit?");
            if (trackButton(t, 1).contains(p))
                return tr("Spur umbenennen oder l\xc3\xb6schen");
        }
    return {};
}

// ---------------------------------------------------------------------------
// the page
// ---------------------------------------------------------------------------
RecorderView::RecorderView(RysumProcessor &p) : proc(p), tempoRow(p.apvts, "tempo", "Tempo", true)
{
    setWantsKeyboardFocus(true);
    recButton.setButtonText(u8("\xe2\x97\x8f Aufnahme"));
    auto add = [this](juce::Component &c, const juce::String &tip = {})
    {
        if (auto *t = dynamic_cast<juce::SettableTooltipClient *>(&c); t != nullptr && tip.isNotEmpty())
            t->setTooltip(tip);
        addAndMakeVisible(c);
    };
    add(recButton, tr("Nimmt auf, was gespielt wird: die Noten (alle MIDI-Kan\xc3\xa4le, Anschlag, Bends, Regler) und den Ton, der hinausgeht, auf die "
                      "Probe genau zusammen. Nochmal dr\xc3\xbc" "cken: Ende. Taste R."));
    add(overButton, tr("Die gew\xc3\xa4hlte Aufnahme spielt durch die Orgel, dazu wird gespielt: es entsteht eine neue Aufnahme mit einer Spur mehr, die alte "
                       "bleibt."));
    add(delayButton, tr("Verz\xc3\xb6gerung beim Dazuspielen: man h\xc3\xb6rt die Aufnahme etwas sp\xc3\xa4ter, als sie berechnet wird, und spielt danach. Die neuen "
                        "Noten werden um so viel fr\xc3\xbcher geschrieben."));
    delayButton.onClick = [this] { showDelayMenu(); };
    add(homeButton, tr("Zur\xc3\xbc" "ck an den Anfang"));
    add(playButton, tr("Abspielen / anhalten (Leertaste)"));
    add(stopButton, tr("Anhalten"));
    add(loopButton, tr("Die Auswahl (oder alles) immer wieder"));
    add(startBox, tr("Wann die Aufnahme beginnt: sofort, nach einem oder zwei Takten Vorz\xc3\xa4hlen, mit der ersten Taste, oder mit der Wiedergabe des "
                     "Hosts (und sie endet mit ihr)"));
    add(metroButton, tr("Ein Klick auf jedem Schlag, h\xc3\xb6her auf der Eins. Nur zu h\xc3\xb6ren, nie in der Aufnahme."));
    add(beatsBox, tr("Schl\xc3\xa4ge im Takt"));
    tempoRow.setTooltip(tr("Das Tempo f\xc3\xbcr Metronom und Raster (das des Hosts, wenn die Orgel ihm folgt). Eine Aufnahme beh\xc3\xa4lt ihres."));
    addAndMakeVisible(tempoRow);
    add(undoButton, tr("Letzte \xc3\x84nderung an dieser Aufnahme zur\xc3\xbc" "cknehmen (Strg+Z)"));
    add(zoomIn, tr("N\xc3\xa4her (Mausrad)"));
    add(zoomOut, tr("Weiter (Mausrad)"));
    add(zoomAll, tr("Die ganze Aufnahme zeigen"));

    recButton.onClick = [this] { startRecording(false); };
    overButton.onClick = [this] { startRecording(true); };
    homeButton.onClick = [this]
    {
        if (auto r = rec().current())
            rec().seek(r->from);
    };
    playButton.onClick = [this] { rec().toggle(); };
    stopButton.onClick = [this] { rec().stop(); };
    loopButton.onClick = [this]
    {
        rec().loop = !rec().loop;
        rec().settingsChanged();
    };
    metroButton.onClick = [this]
    {
        rec().metronome = !rec().metronome;
        rec().settingsChanged();
    };
    for (const auto *t : {"Start: sofort", "Start: 1 Takt vor", "Start: 2 Takte vor", "Start: erste Taste", "Start: mit dem Host"})
        startBox.addItem(tr(t), startBox.getNumItems() + 1);
    startBox.onChange = [this] { rec().startMode = (Recorder::Start)juce::jmax(0, startBox.getSelectedItemIndex()); };
    for (int b = 2; b <= 7; ++b)
        beatsBox.addItem(juce::String(b) + "/4", b);
    beatsBox.onChange = [this] { rec().beatsPerBar = juce::jmax(2, beatsBox.getSelectedId()); };
    undoButton.onClick = [this] { rec().undo(); };
    zoomIn.onClick = [this] { timeline.zoom(0.5, timeline.viewStart + 0.5 * timeline.viewLen); };
    zoomOut.onClick = [this] { timeline.zoom(2.0, timeline.viewStart + 0.5 * timeline.viewLen); };
    zoomAll.onClick = [this] { timeline.showAll(); };

    listBox.setModel(this);
    listBox.setRowHeight(38);
    listBox.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    addAndMakeVisible(listBox);
    add(renameButton, tr("Aufnahme umbenennen (Doppelklick)"));
    add(deleteButton, tr("Aufnahme in den Papierkorb legen (Entf)"));
    add(folderButton, tr("Den Ordner mit den Aufnahmen zeigen"));
    renameButton.onClick = [this] { askRename(); };
    deleteButton.onClick = [this] { removeCurrent(); };
    folderButton.onClick = [this]
    {
        const auto r = rec().current();
        (r != nullptr ? r->folder : Recorder::folder()).revealToUser();
    };
    addAndMakeVisible(timeline);

    add(notesButton, tr("Die Noten spielen die Orgel, wie sie jetzt eingestellt ist: andere Register, ein anderer Raum, alles l\xc3\xa4sst sich dabei "
                        "\xc3\xa4ndern."));
    add(soundButton, tr("Der Ton, wie er aufgenommen wurde"));
    add(controlsButton, tr("Auch die Regler spielen lassen, die beim Aufnehmen Register, Wind und Zugeordnetes bewegt haben (Pedal, Bends und MPE spielen "
                           "immer mit). Aus: die Registrierung bleibt, wie sie jetzt ist."));
    add(stateButton, tr("Stellt die Orgel so ein, wie sie zu Beginn dieser Aufnahme war (Strg+Z oben links nimmt es zur\xc3\xbc" "ck)."));
    notesButton.onClick = [this]
    {
        rec().playSound = false;
        rec().settingsChanged();
    };
    soundButton.onClick = [this]
    {
        rec().playSound = true;
        rec().settingsChanged();
    };
    controlsButton.onClick = [this]
    {
        rec().playControls = !rec().playControls;
        rec().settingsChanged();
    };
    stateButton.onClick = [this]
    {
        juce::String err;
        if (!rec().restoreState(err))
            rec().say(err, true);
    };
    for (const auto *n : kGridNames)
        gridBox.addItem(tr("Raster ") + n, gridBox.getNumItems() + 1);
    gridBox.setSelectedItemIndex(3, juce::dontSendNotification);
    add(gridBox, tr("Das Raster, auf das die Noten r\xc3\xbc" "cken (T: Triolen)"));
    for (const auto *n : {"100 %", "75 %", "50 %", "25 %"})
        strengthBox.addItem(n, strengthBox.getNumItems() + 1);
    strengthBox.setSelectedItemIndex(0, juce::dontSendNotification);
    add(strengthBox, tr("Wie weit die Noten zum Raster r\xc3\xbc" "cken: 100 % ganz, 50 % den halben Weg"));
    add(quantButton, tr("R\xc3\xbc" "ckt die Noten der Auswahl auf das Raster (Spuren, die an sind). Der aufgenommene Ton bleibt, wie er war."));
    quantButton.onClick = [this]
    {
        const float s = 1.0f - 0.25f * (float)strengthBox.getSelectedItemIndex();
        const int n = rec().quantise(kGrids[juce::jlimit(0, 5, gridBox.getSelectedItemIndex())], s);
        rec().say(n > 0 ? juce::String(n) + tr(" Noten verschoben") : tr("Alle Noten liegen schon auf dem Raster."));
    };

    for (const auto *n : {"Aufgenommener Ton", "Noten neu gespielt, Klang von jetzt", "Noten neu gespielt, Klang von damals"})
        sourceBox.addItem(tr(n), sourceBox.getNumItems() + 1);
    sourceBox.setSelectedItemIndex(0, juce::dontSendNotification);
    add(sourceBox, tr("Was hinausgeht: der aufgenommene Ton, oder die Noten, von einer zweiten, stillen Orgel neu gespielt \xe2\x80\x93 schneller als in "
                      "Echtzeit, wenn der Rechner es schafft, mit Nachhall bis zum Ende, und ohne Aussetzer."));
    const bool mp3 = mp3Available();
    int id = 1;
    for (const auto *n : {"WAV 16 Bit", "WAV 24 Bit", "WAV 32 Bit (Float)"})
        formatBox.addItem(tr(n), id++);
    formatBox.addSeparator();
    for (const int k : {128, 192, 256, 320})
    {
        formatBox.addItem("MP3 " + juce::String(k) + " kbit/s", id);
        formatBox.setItemEnabled(id++, mp3);
    }
    formatBox.addSeparator();
    formatBox.addItem(tr("MIDI-Datei (.mid)"), id);
    formatBox.setSelectedId(2, juce::dontSendNotification);
    add(formatBox, mp3 ? tr("Dateiformat. MP3 schreibt der Encoder von Windows, immer in Stereo.")
#if JUCE_WINDOWS
                       : tr("Dateiformat. MP3 fehlt: dieses Windows hat keinen Encoder (Media Feature Pack nachinstallieren)."));
#else
                       : tr("Dateiformat. MP3 gibt es nur unter Windows."));
#endif
    for (const auto *n : {"Rate wie Aufnahme", "44,1 kHz", "48 kHz", "88,2 kHz", "96 kHz"})
        rateBox.addItem(tr(n), rateBox.getNumItems() + 1);
    rateBox.setSelectedItemIndex(0, juce::dontSendNotification);
    add(rateBox, tr("Abtastrate der Datei (MP3: 44,1 oder 48 kHz)"));
    for (const auto *n : {"Pegel wie er ist", "Pegel auf \xe2\x88\x92" "1 dB"})
        levelBox.addItem(tr(n), levelBox.getNumItems() + 1);
    levelBox.setSelectedItemIndex(0, juce::dontSendNotification);
    add(levelBox, tr("Wie er ist (nur was \xc3\xbc" "bersteuert, wird leiser geschrieben), oder die lauteste Stelle auf \xe2\x88\x92" "1 dB"));
    partButton.setClickingTogglesState(true);
    partButton.setToggleState(true, juce::dontSendNotification);
    add(partButton, tr("Nur der Teil im Band \xc3\xbc" "ber dem Lineal, sonst die ganze Aufnahme"));
    add(exportButton);
    exportButton.onClick = [this]
    {
        if (proc.exporter.busy())
            proc.exporter.cancel();
        else
            askExport();
    };
    add(filmButton, tr("Aus der Aufnahme einen Film machen: die Kamera geht durch den 3D-Saal, die Pfeifen spielen. Fertig als MP4 mit Ton."));
    filmButton.onClick = [this] { openFilm(true); };
    filmBox.onClose = [this] { openFilm(false); };
    addChildComponent(filmBox);
    for (auto *b : {&sourceBox, &formatBox, &rateBox})
        b->onChange = [this] { sync(); };
    sync();
}

RecorderView::~RecorderView()
{
    if (isVisible())
        proc.exporter.done = nullptr; // (an export goes on without the page; a window that does not show it leaves it alone)
    listBox.setModel(nullptr);
}

void RecorderView::showDelayMenu()
{
    const double dev = deviceDelaySeconds(), own = rec().overdubMs;
    juce::PopupMenu m;
    m.addSectionHeader(tr("Beim Dazuspielen gespielte Noten vorziehen um"));
    m.addItem(1, dev >= 0.0 ? tr("die Verz\xc3\xb6gerung des Audioger\xc3\xa4ts: ") + juce::String(juce::roundToInt(1000.0 * dev)) + " ms"
                            : tr("die Verz\xc3\xb6gerung des Audioger\xc3\xa4ts (hier nicht bekannt: 0 ms)"),
              true, own < 0.0);
    m.addItem(2, tr("nichts"), true, own == 0.0);
    m.addSeparator();
    static constexpr int steps[]{10, 20, 30, 40, 60, 80, 100, 150, 200, 250, 300};
    for (const int s : steps)
        m.addItem(100 + s, juce::String(s) + " ms" + (s == 200 ? tr("  (etwa Bluetooth)") : juce::String()), true, std::abs(own - s) < 0.5);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&delayButton),
                    [safe = juce::Component::SafePointer<RecorderView>(this)](int r)
                    {
                        if (safe != nullptr && r > 0)
                            safe->rec().overdubMs = r == 1 ? -1.0 : r == 2 ? 0.0 : (double)(r - 100);
                    });
}

void RecorderView::openFilm(bool open)
{
    filmBox.setVisible(open);
    if (open)
        filmBox.toFront(true);
    else if (isShowing())
        grabKeyboardFocus();
    repaint(infoBox);
}

juce::String RecorderView::timeText(double s, bool tenths)
{
    const bool neg = s < 0.0;
    s = std::abs(s) + 1.0e-6;
    const int whole = (int)s, h = whole / 3600, m = (whole / 60) % 60;
    juce::String t = neg ? u8("\xe2\x88\x92") : juce::String();
    if (h > 0)
        t << h << ":" << juce::String(m).paddedLeft('0', 2);
    else
        t << m;
    t << ":" << juce::String(whole % 60).paddedLeft('0', 2);
    if (tenths)
        t << "." << (int)(s * 10.0) % 10;
    return t;
}

juce::String RecorderView::formatText(const Recording &r) const
{
    switch (r.format)
    {
    case RecFormat::binaural: return tr("Kopfh\xc3\xb6rer/2 LS");
    case RecFormat::ambix: return "AmbiX " + juce::String(r.channels) + tr(" Kan.");
    case RecFormat::speakers: return juce::String(r.channels) + tr(" Lautspr.");
    default: return r.channels == 1 ? "Mono" : "Stereo";
    }
}

ExportSpec RecorderView::spec() const
{
    ExportSpec s;
    const int f = formatBox.getSelectedId();
    s.kind = f <= 3 ? ExportSpec::wav : f <= 7 ? ExportSpec::mp3 : ExportSpec::midi;
    s.bits = f == 1 ? 16 : f == 2 ? 24 : 32;
    s.kbps = f == 4 ? 128 : f == 5 ? 192 : f == 6 ? 256 : 320;
    s.rate = kRates[juce::jlimit(0, 4, rateBox.getSelectedItemIndex())];
    s.replay = sourceBox.getSelectedItemIndex() > 0;
    s.then = sourceBox.getSelectedItemIndex() == 2;
    s.controls = rec().playControls;
    s.normalise = levelBox.getSelectedItemIndex() == 1;
    s.part = partButton.getToggleState();
    return s;
}

/** in one line what the file will be: channels are where one is easily surprised */
juce::String RecorderView::describeExport() const
{
    const auto r = rec().current();
    if (r == nullptr || rec().isRecording())
        return {};
    const auto s = spec();
    if (s.kind == ExportSpec::midi)
        return tr("Noten, Spur f\xc3\xbcr Spur, ") + juce::String(r->bpm, 1) + " BPM";
    if (!s.replay && r->samples <= 0)
        return tr("Diese Aufnahme hat keinen Ton: die Noten neu spielen lassen.");
    const auto f = s.replay && !s.then ? proc.outputFormat() : r->format;
    const bool many = f == RecFormat::ambix || f == RecFormat::speakers;
    if (s.kind == ExportSpec::mp3)
        return many ? (f == RecFormat::ambix || s.replay ? tr("MP3 hat zwei Kan\xc3\xa4le: Kopfh\xc3\xb6rer-Mischung (binaural)")
                                                         : tr("MP3 hat zwei Kan\xc3\xa4le: Stereo-Mischung der Lautsprecher"))
                    : tr("MP3, Stereo");
    if (!many)
        return tr("WAV, Stereo");
    return s.replay && !s.then ? tr("WAV mit allen Kan\xc3\xa4len der Ausgabe")
                               : tr("WAV mit allen Kan\xc3\xa4len: ") + juce::String(r->channels) + (f == RecFormat::ambix ? " (AmbiX, ACN/SN3D)" : tr(" (Lautsprecher)"));
}

juce::String RecorderView::hint() const
{
    if (rec().state() == Recorder::State::waiting)
        return rec().startMode == Recorder::Start::host ? tr("Wartet auf die Wiedergabe des Hosts \xe2\x80\xa6") : tr("Wartet auf die erste Taste \xe2\x80\xa6");
    if (rec().state() == Recorder::State::counting)
        return tr("Vorz\xc3\xa4hlen \xe2\x80\xa6");
    if (proc.concert.role() != ConcertLink::Role::off && (rec().isRecording() || rec().message.isEmpty()))
        return tr("Konzert l\xc3\xa4uft: aufgenommen wird die Orgel, die Stimmen der Zuh\xc3\xb6rer nicht.");
    if (rec().isRecording())
        return tr("Nimmt auf: ") + rec().shown()->name();
    if (rec().message.isNotEmpty())
        return rec().message;
    return tr("Leertaste: abspielen / anhalten  \xc2\xb7  R: Aufnahme  \xc2\xb7  Mausrad: n\xc3\xa4her / weiter  \xc2\xb7  Klick: Stelle  \xc2\xb7  im Band oben "
              "ziehen: Auswahl");
}

void RecorderView::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    {
        juce::Graphics::ScopedSaveState ss(g);
        g.setOpacity(0.07f);
        drawCover(g, A.wall, getLocalBounds().toFloat(), 0.6f);
    }
    const auto r = rec().shown();
    juce::String right = tr("keine Aufnahme");
    if (r != nullptr)
    {
        right = r->name() + u8("  \xc2\xb7  ") + timeText(rec().isRecording() ? rec().recordedSeconds() : (double)r->length() / r->rate, true);
        if (r->rescued)
            right << tr("  \xc2\xb7  gerettet nach einem Absturz");
        if (r->concert)
            right << tr("  \xc2\xb7  aus einem Konzert, ohne die Stimmen");
    }
    drawSectionTitle(g, titleBox, tr("Aufnahme", "Seite"), right);
    drawSectionTitle(g, listTitle, tr("Aufnahmen"), juce::String((int)proc.recorder.list().size()));
    drawSectionTitle(g, playBox, tr("Abspielen"));
    drawSectionTitle(g, notesBox, tr("Noten"));
    drawSectionTitle(g, exportBox, tr("Export"));

    // where it is: time, and bar.beat
    {
        const auto state = rec().state();
        const bool on = rec().isRecording();
        const double s = r != nullptr ? (double)rec().position() / r->rate : 0.0;
        g.setColour(col::bg);
        g.fillRect(clockBox);
        g.setColour(on ? col::rubric : col::border);
        g.drawRect(clockBox, 1);
        auto c = clockBox.reduced(8, 0);
        g.setColour(on ? col::rubric.brighter(0.45f) : col::ink);
        g.setFont(A.monoFont(15.0f));
        g.drawText(state == Recorder::State::waiting ? tr("wartet") : timeText(s, true), c, juce::Justification::centredLeft);
        if (r != nullptr && state != Recorder::State::waiting)
        {
            const auto b = (int64_t)std::floor(s * r->bpm / 60.0 + 1.0e-6);
            const int n = r->beatsPerBar;
            const auto text = b < 0 ? juce::String((int)(((b % n) + n) % n) + 1) // (counting in: the beat alone)
                                    : juce::String(b / n + 1) + "." + juce::String((int)(b % n) + 1);
            g.setColour(col::mute);
            g.setFont(A.monoFont(11.0f));
            g.drawText(text, c, juce::Justification::centredRight);
        }
    }
    g.setColour(col::dim.withAlpha(0.55f));
    for (const int x : barSeps)
        g.fillRect((float)x, (float)recButton.getY() + 3.0f, 1.0f, (float)recButton.getHeight() - 6.0f);
    g.setColour(col::border);
    g.drawRect(timeline.getBounds().expanded(1), 1);
    g.drawRect(listBox.getBounds().expanded(1), 1);

    g.setFont(A.monoFont(10.5f));
    const bool bad = rec().messageBad && !rec().busy();
    g.setColour(bad ? col::rubric.brighter(0.5f) : col::mute);
    g.drawText(hint(), hintBox, juce::Justification::centredLeft, true);

    // the export's line: how far it is, how it went, or what the file will be
    const auto &x = proc.exporter;
    auto line = infoBox;
    if (x.busy())
    {
        const auto bar = line.removeFromLeft(200).withSizeKeepingCentre(200, 8).toFloat();
        g.setColour(col::track);
        g.fillRect(bar);
        g.setColour(col::ink);
        g.fillRect(bar.withWidth(bar.getWidth() * juce::jlimit(0.0f, 1.0f, x.progress())));
        line.removeFromLeft(12);
        g.setColour(col::dim);
        g.drawText(x.stage() + "  " + juce::String(juce::roundToInt(100.0f * x.progress())) + " %", line, juce::Justification::centredLeft, true);
    }
    else
    {
        g.setColour(exportBad ? col::rubric.brighter(0.5f) : exportMessage.isNotEmpty() ? col::ink : col::mute);
        // (a film that is being made behind the closed panel says how far it is)
        const bool film = proc.film.busy();
        if (film)
            g.setColour(col::ink);
        g.drawFittedText(film ? FilmPanel::progressText(proc) : exportMessage.isNotEmpty() ? exportMessage : describeExport(), line,
                         juce::Justification::centredLeft, 2, 0.85f);
    }
}

void RecorderView::resized()
{
    auto r = getLocalBounds().reduced(28, 0).withTrimmedTop(18).withTrimmedBottom(12);
    titleBox = r.removeFromTop(36);
    auto bar = r.removeFromTop(26);
    barSeps.clear();
    auto place = [&bar](juce::Component &c, int w, int gap = 4)
    {
        c.setBounds(bar.removeFromLeft(w));
        bar.removeFromLeft(gap);
    };
    auto sep = [&]
    {
        barSeps.add(bar.getX() + 6);
        bar.removeFromLeft(13);
    };
    place(recButton, 98);
    place(overButton, 104, 1);
    place(delayButton, 19, 0);
    sep();
    place(homeButton, 28, 2);
    place(playButton, 34, 2);
    place(stopButton, 28, 4);
    place(loopButton, 66, 6);
    clockBox = bar.removeFromLeft(138);
    sep();
    place(startBox, 146);
    place(metroButton, 80);
    place(beatsBox, 58, 6);
    tempoRow.setBounds(bar.removeFromLeft(136).withTrimmedTop(-2));
    undoButton.setBounds(bar.removeFromRight(82));
    barSeps.add(bar.getRight() - 7);
    bar.removeFromRight(13);
    zoomAll.setBounds(bar.removeFromRight(44));
    bar.removeFromRight(2);
    zoomIn.setBounds(bar.removeFromRight(26));
    bar.removeFromRight(2);
    zoomOut.setBounds(bar.removeFromRight(26));

    r.removeFromTop(12);
    auto bottom = r.removeFromBottom(126);
    r.removeFromBottom(8);
    // the list on the left
    auto left = r.removeFromLeft(258);
    r.removeFromLeft(22);
    listTitle = left.removeFromTop(34);
    auto buttons = left.removeFromBottom(24);
    left.removeFromBottom(6);
    listBox.setBounds(left.reduced(1));
    renameButton.setBounds(buttons.removeFromLeft(100));
    buttons.removeFromLeft(4);
    deleteButton.setBounds(buttons.removeFromLeft(78));
    buttons.removeFromLeft(4);
    folderButton.setBounds(buttons);
    hintBox = r.removeFromBottom(18).withTrimmedLeft(2);
    r.removeFromBottom(4);
    timeline.setBounds(r.reduced(1));

    // below: hear, change, take out
    playBox = bottom.removeFromLeft(322);
    bottom.removeFromLeft(24);
    notesBox = bottom.removeFromLeft(226);
    bottom.removeFromLeft(24);
    exportBox = bottom;
    {
        auto b = playBox.withTrimmedTop(36);
        auto row = b.removeFromTop(26);
        notesButton.setBounds(row.removeFromLeft(164));
        row.removeFromLeft(4);
        soundButton.setBounds(row);
        b.removeFromTop(8);
        row = b.removeFromTop(26);
        controlsButton.setBounds(row.removeFromLeft(164));
        row.removeFromLeft(4);
        stateButton.setBounds(row);
    }
    {
        auto b = notesBox.withTrimmedTop(36);
        auto row = b.removeFromTop(26);
        gridBox.setBounds(row.removeFromLeft(138));
        row.removeFromLeft(4);
        strengthBox.setBounds(row);
        b.removeFromTop(8);
        quantButton.setBounds(b.removeFromTop(26));
    }
    {
        auto b = exportBox.withTrimmedTop(36);
        auto row = b.removeFromTop(26);
        sourceBox.setBounds(row.removeFromLeft(272));
        row.removeFromLeft(4);
        formatBox.setBounds(row.removeFromLeft(168));
        row.removeFromLeft(4);
        rateBox.setBounds(row);
        b.removeFromTop(8);
        row = b.removeFromTop(26);
        levelBox.setBounds(row.removeFromLeft(128));
        row.removeFromLeft(4);
        partButton.setBounds(row.removeFromLeft(92));
        exportButton.setBounds(row.removeFromRight(116));
        row.removeFromRight(4);
        filmButton.setBounds(row.removeFromRight(64));
        infoBox = row.reduced(10, -3);
    }
    filmBox.setBounds(getLocalBounds());
}

void RecorderView::visibilityChanged()
{
    if (isVisible())
    {
        rec().refresh(); // (recordings made by another instance, or put there by hand)
        timerCallback();
        startTimerHz(25);
    }
    else
        stopTimer();
}

void RecorderView::sync()
{
    const auto cur = rec().current();
    const bool on = rec().isRecording(), have = cur != nullptr, playing = rec().busy() && !on;
    recButton.setButtonText(on ? u8("\xe2\x96\xa0 Beenden") : u8("\xe2\x97\x8f Aufnahme"));
    recButton.setToggleState(on, juce::dontSendNotification);
    recButton.setColour(juce::TextButton::buttonOnColourId, col::rubric);
    overButton.setEnabled(!on && have && cur->notes() > 0);
    delayButton.setEnabled(!on);
    playButton.setToggleState(playing, juce::dontSendNotification);
    playButton.setEnabled(!on && have);
    homeButton.setEnabled(!on && have);
    loopButton.setToggleState(rec().loop, juce::dontSendNotification);
    metroButton.setToggleState(rec().metronome, juce::dontSendNotification);
    startBox.setSelectedItemIndex((int)rec().startMode, juce::dontSendNotification);
    startBox.setEnabled(!on);
    beatsBox.setSelectedId(rec().beatsPerBar, juce::dontSendNotification);
    beatsBox.setEnabled(!on);
    const bool sound = rec().playSound;
    notesButton.setToggleState(!sound, juce::dontSendNotification);
    soundButton.setToggleState(sound, juce::dontSendNotification);
    controlsButton.setToggleState(rec().playControls, juce::dontSendNotification);
    for (auto *b : {&renameButton, &deleteButton, &stateButton, &quantButton})
        b->setEnabled(!on && have);
    undoButton.setEnabled(!on && rec().canUndo());
    const bool midi = spec().kind == ExportSpec::midi, busy = proc.exporter.busy();
    sourceBox.setEnabled(!midi);
    rateBox.setEnabled(!midi);
    levelBox.setEnabled(!midi);
    exportButton.setButtonText(busy ? "Abbrechen" : u8("Exportieren \xe2\x80\xa6"));
    exportButton.setEnabled(busy || (!on && have));
    filmButton.setEnabled((!on && have) || proc.film.busy());
    for (auto *b : {&overButton, &playButton, &homeButton, &renameButton, &deleteButton, &stateButton, &quantButton, &undoButton, &exportButton, &filmButton})
        b->setAlpha(b->isEnabled() ? 1.0f : 0.45f);
    repaint(infoBox);
}

void RecorderView::timerCallback()
{
    auto &q = rec();
    if (const bool film = proc.film.busy(); film || film != filmWas)
    {
        if (filmWas && !film)
        {
            exportMessage = filmBox.message;
            exportBad = filmBox.bad;
        }
        filmWas = film;
        repaint(infoBox);
    }
    const auto r = q.shown();
    if (shownRecording.lock() != r)
    {
        shownRecording = r;
        exportMessage = {};
        timeline.viewStart = 0.0;
        timeline.viewLen = q.isRecording() ? 10.0 : juce::jmax(2.0, timeline.lengthSeconds() * 1.02);
        shownVersion = -1;
    }
    if (shownVersion != q.version)
    {
        shownVersion = q.version;
        listBox.updateContent();
        const auto &l = q.list();
        const auto it = std::find(l.begin(), l.end(), q.current());
        if (it != l.end())
            listBox.selectRow((int)(it - l.begin()), false, true);
        else
            listBox.deselectAllRows();
        listBox.repaint();
        sync();
        timeline.dirty();
        repaint();
    }
    ++blink;
    if (r != nullptr && (q.isRecording() ? blink % 3 == 0 : !r->envelope->complete.load() && blink % 8 == 0))
        timeline.dirty(); // (it grows)
    if (q.busy())
    {
        repaint(clockBox);
        repaint(hintBox);
        if (q.isRecording())
            repaint(titleBox);
    }
    if (proc.exporter.busy())
        repaint(infoBox);
    timeline.positionMoved();
}

bool RecorderView::keyPressed(const juce::KeyPress &k)
{
    if (k == juce::KeyPress::spaceKey)
    {
        rec().toggle();
        return true;
    }
    if (k == juce::KeyPress('r') || k == juce::KeyPress('R'))
    {
        startRecording(false);
        return true;
    }
    if (k == juce::KeyPress::homeKey)
    {
        homeButton.triggerClick();
        return true;
    }
    if (k == juce::KeyPress::deleteKey)
    {
        removeCurrent();
        return true;
    }
    if (k.getModifiers().isCommandDown() && !k.getModifiers().isShiftDown() && k.getKeyCode() == 'Z' && rec().canUndo())
    {
        rec().undo();
        return true;
    }
    return false; // (nothing to take back here: the interface's own undo)
}

// ---- the list
int RecorderView::getNumRows() { return (int)rec().list().size(); }

std::shared_ptr<Recording> RecorderView::rowRecording(int row)
{
    const auto &l = rec().list();
    return row >= 0 && row < (int)l.size() ? l[(size_t)row] : nullptr;
}

void RecorderView::paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected)
{
    const auto r = rowRecording(row);
    if (r == nullptr)
        return;
    auto &A = Assets::get();
    if (selected)
    {
        g.setColour(col::ink.withAlpha(0.13f));
        g.fillRect(0, 0, w, h);
        g.setColour(col::rubric.brighter(0.2f));
        g.fillRect(0, 0, 3, h);
    }
    g.setColour(col::line);
    g.fillRect(8, h - 1, w - 16, 1);
    g.setColour(selected ? col::white : col::ink);
    g.setFont(A.romanFont(12.5f));
    g.drawFittedText(r->name(), 10, 3, w - 18, 18, juce::Justification::centredLeft, 1, 0.8f);
    g.setColour(col::mute);
    g.setFont(A.monoFont(9.5f));
    juce::String s = timeText((double)r->length() / r->rate, false);
    if (const int n = r->notes(); n > 0)
        s << u8(" \xc2\xb7 ") << n << tr(" Noten");
    if (r->tracks.size() > 1)
        s << u8(" \xc2\xb7 ") << (int)r->tracks.size() << tr(" Spuren");
    s << u8(" \xc2\xb7 ") << (r->samples > 0 ? formatText(*r) : tr("ohne Ton"));
    g.drawText(s, 10, 20, w - 18, 14, juce::Justification::centredLeft, true);
}

void RecorderView::listBoxItemClicked(int row, const juce::MouseEvent &e)
{
    if (!e.mods.isPopupMenu() || rowRecording(row) == nullptr || rec().isRecording())
        return;
    juce::PopupMenu m;
    m.addItem(tr("Umbenennen"), [this] { askRename(); });
    m.addItem(tr("Im Ordner zeigen"), [this] { folderButton.triggerClick(); });
    m.addItem(tr("In den Papierkorb legen"), [this] { removeCurrent(); });
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(listBox).withMousePosition());
}

void RecorderView::listBoxItemDoubleClicked(int row, const juce::MouseEvent &)
{
    if (rowRecording(row) != nullptr)
        askRename();
}

void RecorderView::selectedRowsChanged(int row)
{
    if (auto r = rowRecording(row); r != nullptr && r != rec().current() && !rec().isRecording())
    {
        rec().select(r);
        rec().say({});
    }
}

void RecorderView::deleteKeyPressed(int) { removeCurrent(); }

juce::String RecorderView::getTooltipForRow(int row)
{
    const auto r = rowRecording(row);
    return r != nullptr ? r->created.formatted("%d.%m.%Y %H:%M") : juce::String();
}

// ---- what the buttons do
void RecorderView::startRecording(bool overdub)
{
    if (rec().isRecording())
        return rec().stop();
    juce::String err;
    if (!rec().record(overdub, err))
        rec().say(err, true);
    timerCallback();
}

void RecorderView::showError(const juce::String &title, const juce::String &message)
{
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, message, "OK", this);
}

void RecorderView::askRename()
{
    const auto r = rec().current();
    if (r == nullptr || rec().isRecording())
        return;
    auto *w = new juce::AlertWindow(tr("Aufnahme umbenennen"), {}, juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor("name", r->name());
    w->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton(tr("Abbrechen"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<RecorderView> safe(this);
    w->enterModalState(true, juce::ModalCallbackFunction::create(
                                 [safe, w, r](int ok)
                                 {
                                     if (safe == nullptr || ok != 1)
                                         return;
                                     juce::String err;
                                     if (!safe->rec().rename(r, w->getTextEditorContents("name"), err) && err.isNotEmpty())
                                         safe->showError(tr("Aufnahme umbenennen"), err);
                                 }),
                       true);
}

void RecorderView::askTrackName(int track)
{
    const auto r = rec().current();
    if (r == nullptr || track >= (int)r->tracks.size())
        return;
    auto *w = new juce::AlertWindow(tr("Spur umbenennen"), {}, juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor("name", r->tracks[(size_t)track].name);
    w->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton(tr("Abbrechen"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<RecorderView> safe(this);
    w->enterModalState(true, juce::ModalCallbackFunction::create(
                                 [safe, w, r, track](int ok)
                                 {
                                     if (safe != nullptr && ok == 1 && safe->rec().current() == r)
                                         safe->rec().renameTrack(track, w->getTextEditorContents("name"));
                                 }),
                       true);
}

void RecorderView::showTrackMenu(int track)
{
    juce::PopupMenu m;
    m.addItem(tr("Umbenennen"), [this, track] { askTrackName(track); });
    m.addItem(tr("L\xc3\xb6schen (Strg+Z holt sie zur\xc3\xbc" "ck)"), [this, track] { rec().removeTrack(track); });
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(timeline).withTargetScreenArea(
        timeline.localAreaToGlobal(timeline.trackButton(track, 1))));
}

void RecorderView::removeCurrent()
{
    const auto r = rec().current();
    if (r == nullptr || rec().isRecording())
        return;
    const auto name = r->name();
    juce::String err;
    if (rec().remove(r, err))
        rec().say(tr("Im Papierkorb: ") + name);
    else
        rec().say(err, true);
}

void RecorderView::askExport()
{
    const auto r = rec().current();
    if (r == nullptr || rec().isRecording())
        return;
    const auto s = spec();
    const auto ext = RecordExporter::extension(s);
    if (!lastExportFolder.isDirectory())
    {
        lastExportFolder = Recorder::folder().getParentDirectory();
        if (!lastExportFolder.isDirectory())
            lastExportFolder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    }
    chooser = std::make_unique<juce::FileChooser>(tr("Exportieren"), lastExportFolder.getChildFile(r->name() + ext), "*" + ext);
    juce::Component::SafePointer<RecorderView> safe(this);
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                             juce::FileBrowserComponent::warnAboutOverwriting,
                         [safe, s, ext, r](const juce::FileChooser &c)
                         {
                             auto f = c.getResult();
                             if (safe == nullptr || f == juce::File())
                                 return;
                             if (!f.hasFileExtension(ext))
                                 f = f.getSiblingFile(f.getFileName() + ext);
                             safe->lastExportFolder = f.getParentDirectory();
                             safe->exportMessage = {};
                             safe->proc.exporter.done = [safe](bool ok, const juce::String &m)
                             {
                                 if (safe == nullptr)
                                     return;
                                 safe->exportMessage = m;
                                 safe->exportBad = !ok;
                                 safe->sync();
                             };
                             juce::String err;
                             if (!safe->proc.exporter.start(*r, s, f, err))
                             {
                                 safe->exportMessage = err;
                                 safe->exportBad = true;
                             }
                             safe->sync();
                         });
}
} // namespace rysum::ui
