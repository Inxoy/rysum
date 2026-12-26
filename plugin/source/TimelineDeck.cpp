#include "TimelineDeck.h"
#include "Lang.h"

namespace rysum
{
namespace
{
juce::uint32 now() { return juce::Time::getMillisecondCounter(); }
constexpr float kCatch = 3.0f / 127.0f;
constexpr int kTouchMs = 1000; // (renewed by keep(): with the device gone nothing stays held)
constexpr int kHoldMs = 400; // a fader that does not say when it is let go of
const double kGrids[]{0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0};
const char *const kGridNames[]{"Raster aus", "Raster 1/16", "Raster 1/8", "Raster 1/4", "Raster 1/2",
                               "Raster 1 Takt", "Raster 2 Takte", "Raster 4 Takte"};
enum Enc
{
    eClock, eZoom, eA, eB, eTempo, eGrid,
    ePoint = 8, eTime, eValue, eBend, eShape, eRate, eDepth,
    eLength = 16, eStretch, eOffset, eLoop
};
constexpr std::array<int, 3> kWhite{90, 90, 100}, kBlue{0, 70, 127}, kGreen{10, 127, 20}, kAmber{127, 60, 0},
    kRed{127, 6, 4}, kYellow{120, 110, 0}, kViolet{80, 20, 127};

int gridIndex(double g)
{
    for (int i = 0; i < 8; ++i)
        if (std::abs(kGrids[i] - g) < 1.0e-9)
            return i;
    return 0;
}
juce::String percent(double v) { return juce::String(juce::roundToInt(v * 100.0)) + " %"; }
juce::String beats(double b)
{
    return (std::abs(b - std::round(b)) < 1.0e-6 ? juce::String((int)std::round(b)) : juce::String(b, 2)) + rysum::tr(" Schl\xc3\xa4ge");
}
double beatOfLocal(const AutoLane &l, double t)
{
    return l.offset + (l.reverse ? l.length - t : t) / juce::jmax(1.0e-6, (double)l.speed);
}
} // namespace

// ---------------------------------------------------------------------------
int TimelineDeck::laneOf(int column) const
{
    const int l = bank() * kColumns + column;
    return l < (int)set().lanes.size() ? l : -1;
}

AutoLane *TimelineDeck::lane() const
{
    const int l = proc.autoSel.lane;
    return l >= 0 && l < (int)set().lanes.size() ? &set().lanes[(size_t)l] : nullptr;
}

AutoPoint *TimelineDeck::point() const
{
    auto *l = lane();
    const int p = proc.autoSel.point;
    return l != nullptr && p >= 0 && p < (int)l->pts.size() ? &l->pts[(size_t)p] : nullptr;
}

double TimelineDeck::laneTime(const AutoLane &l) const
{
    return autoLocalTime(l, l.perNote ? proc.getAutoSinceKey() : proc.getAutoNow());
}

double TimelineDeck::gridStep() const { return set().grid > 0.0 ? set().grid : 0.25; }

int TimelineDeck::steps(int encoder, int delta, int each)
{
    auto &t = turns[(size_t)encoder];
    if (now() - t.last > 1000 || t.sum * delta < 0.0)
        t.sum = 0.0;
    t.last = now();
    t.sum += delta;
    const int n = (int)(t.sum / each);
    t.sum -= n * each;
    return n;
}

void TimelineDeck::step(int encoder)
{
    if (stepping != encoder || now() - stepMs > 1200)
        proc.autoPushUndo();
    stepping = encoder;
    stepMs = now();
}

void TimelineDeck::choose(int l)
{
    if (l < 0 || l >= (int)set().lanes.size() || l == proc.autoSel.lane)
        return;
    const int was = bank();
    proc.autoSel = {l, -1};
    if (bank() != was)
        letGo(); // (the faders are other lanes now)
}

void TimelineDeck::keep()
{
    for (int c = 0; c < kColumns; ++c)
    {
        const auto &f = faders[(size_t)c];
        const int l = laneOf(c);
        if (!f.touched || !f.caught || l < 0)
            continue;
        if (const int p = proc.getParamIndex(set().lanes[(size_t)l].paramId); p >= 0)
            proc.autoHand(p, true, kTouchMs);
        else
            proc.autoHandLane(l, (float)f.pos, kTouchMs);
    }
}

void TimelineDeck::letGo()
{
    for (int c = 0; c < kColumns; ++c)
    {
        auto &f = faders[(size_t)c];
        if (f.caught)
            proc.autoHandLaneOff(laneOf(c));
        f.caught = f.touched = false;
    }
}

// ---------------------------------------------------------------------------
// the faders: the lanes themselves
// ---------------------------------------------------------------------------
TimelineDeck::Look TimelineDeck::fader(int c) const
{
    Look k;
    const int l = laneOf(c);
    k.title = rysum::tr("Spur ") + juce::String(bank() * kColumns + c + 1);
    k.used = l >= 0;
    k.name = k.used ? proc.autoLaneName(l) : juce::String("-");
    if (k.used)
    {
        const float at = proc.autoLaneNow(l);
        k.value = proc.autoValueText(l, at);
        // moved a moment ago and not there yet: up or down to it
        if (const auto &f = faders[(size_t)c]; !f.caught && f.pos >= 0.0 && std::abs(f.pos - at) > kCatch && now() - f.last < 1500)
            k.value = (f.pos < at ? "^ " : "v ") + k.value;
    }
    return k;
}

void TimelineDeck::faded(int c, int value)
{
    const int l = laneOf(c);
    if (l < 0)
        return;
    auto &f = faders[(size_t)c];
    const float x = (float)value / 127.0f, at = proc.autoLaneNow(l);
    const double was = f.pos;
    f.pos = x;
    // (still for a while: the curve has gone on, the fader has to meet it again)
    if (!f.touched && now() - f.last > (juce::uint32)kHoldMs)
        f.caught = false;
    f.last = now();
    if (!f.caught)
        f.caught = std::abs(x - at) <= kCatch || (was >= 0.0 && (was - at) * (x - at) <= 0.0);
    if (f.caught)
        proc.autoHandLane(l, x, f.touched ? kTouchMs : kHoldMs);
}

void TimelineDeck::fingers(int c, bool on)
{
    auto &f = faders[(size_t)c];
    f.touched = on;
    if (!on && f.caught)
    {
        f.caught = false;
        proc.autoHandLaneOff(laneOf(c));
    }
}

// ---------------------------------------------------------------------------
// the encoders: the clock, the chosen point, the chosen lane
// ---------------------------------------------------------------------------
TimelineDeck::Look TimelineDeck::encoder(int i) const
{
    Look k;
    const auto &s = set();
    const bool host = proc.isAutoHostClock();
    auto put = [&k](const char *title, const char *name, const juce::String &value, double level)
    {
        k.title = rysum::tr(title);
        k.name = rysum::tr(name);
        k.value = value;
        k.level = (float)juce::jlimit(0.0, 1.0, level);
        k.used = true;
    };
    const double inView = 1.0 / juce::jmax(1.0e-6, s.viewLen);
    const auto *l = lane();
    const auto *p = point();
    const int pi = proc.autoSel.point;
    const juce::String none("-");
    switch (i)
    {
    case eClock: put("Uhr", "Stelle", autoBarText(proc.getAutoNow()) + (host ? " Host" : ""), (proc.getAutoNow() - s.viewStart) * inView); break;
    case eZoom: put("Ansicht", "Zoom", beats(std::round(s.viewLen)), 1.0 - std::log2(s.viewLen) / 12.0); break;
    case eA: put("A\xe2\x80\x93" "B", "Anfang A", autoBarText(s.cycleStart), (s.cycleStart - s.viewStart) * inView); break;
    case eB: put("A\xe2\x80\x93" "B", "Ende B", autoBarText(s.cycleEnd), (s.cycleEnd - s.viewStart) * inView); break;
    case eTempo: put("Uhr", "Tempo", host ? juce::String("Host") : juce::String(s.tempo, 1) + " BPM", autoTempoNorm(s.tempo)); break;
    case eGrid: put("Ansicht", "Raster", rysum::tr(kGridNames[gridIndex(s.grid)]), gridIndex(s.grid) / 7.0); break;
    case ePoint:
        put("Punkt", "W\xc3\xa4hlen", l == nullptr ? none : (p != nullptr ? juce::String(pi + 1) : none) + " / " + juce::String((int)l->pts.size()),
            l != nullptr && p != nullptr ? (pi + 1.0) / (double)l->pts.size() : 0.0);
        break;
    case eTime: put("Punkt", "Zeit", p != nullptr ? autoBarText(beatOfLocal(*l, p->t)) : none, p != nullptr ? (beatOfLocal(*l, p->t) - s.viewStart) * inView : 0.0); break;
    case eValue: put("Punkt", "Wert", p != nullptr ? proc.autoValueText(proc.autoSel.lane, p->v) : none, p != nullptr ? p->v : 0.0f); break;
    case eBend: put("Punkt", "Biegung", p != nullptr ? percent(p->bend) : none, p != nullptr ? 0.5 + 0.5 * p->bend : 0.0); break;
    case eShape: put("Punkt", "Form", p != nullptr ? rysum::tr(autoShapeNames()[p->shape]) : none, p != nullptr ? p->shape / 4.0 : 0.0); break;
    case eRate: put("Form", "Tempo", p != nullptr ? juce::String(p->rate, 2) + rysum::tr(" / Schlag") : none, p != nullptr ? std::log2(p->rate / 0.05) / std::log2(640.0) : 0.0); break;
    case eDepth: put("Form", "Tiefe", p != nullptr ? percent(p->depth) : none, p != nullptr ? p->depth : 0.0f); break;
    case eLength: put("Spur", "L\xc3\xa4nge", l != nullptr ? beats(l->length) : none, l != nullptr ? std::log2(l->length * 4.0) / 10.0 : 0.0); break;
    case eStretch: put("Spur", "Dehnung", l != nullptr ? "x " + juce::String(l->speed, 2) : none, l != nullptr ? 0.5 + std::log2(l->speed) / 8.0 : 0.0); break;
    case eOffset: put("Spur", "Versatz", l != nullptr ? beats(l->offset) : none, l != nullptr ? l->offset / 64.0 : 0.0); break;
    case eLoop: put("Spur", "Schleife", l != nullptr ? rysum::tr(l->loop ? "an" : "aus") : none, l != nullptr && l->loop ? 1.0 : 0.0); break;
    default: k.name = none; break;
    }
    return k;
}

void TimelineDeck::turned(int i, int delta, bool fine)
{
    if (delta == 0 || i < 0 || i >= 24)
        return;
    auto &s = set();
    auto *l = lane();
    auto *p = point();
    const double grid = gridStep();
    // a time moved: from grid step to grid step, with Shift by 1/32 of a beat
    auto time = [&](double from, double &to)
    {
        if (fine)
        {
            to = from + delta / 32.0;
            return true;
        }
        const int n = steps(i, delta, 3);
        to = n == 0 ? from : (std::round(from / grid) + n) * grid;
        return n != 0;
    };
    double t = 0.0;
    const double one = (fine ? 0.1 : 1.0) / 127.0;
    switch (i)
    {
    case eClock:
    {
        if (proc.isAutoHostClock())
            return;
        // (the audio thread takes the last jump with its next block: count on from there meanwhile)
        const double from = now() - scrubMs < 500 ? scrubAt : proc.getAutoNow();
        double to = from;
        if (fine)
            to += delta / 32.0;
        else
        {
            // the wider the view, the bigger the steps
            double each = grid;
            while (each * 128.0 < s.viewLen)
                each *= 2.0;
            const int n = steps(i, delta, 2);
            if (n == 0)
                return;
            to = (std::round(from / each) + n) * each;
        }
        scrubAt = juce::jmax(0.0, to);
        scrubMs = now();
        proc.autoSeek(scrubAt);
        return;
    }
    case eZoom:
    {
        const double len = juce::jlimit(1.0, 4096.0, s.viewLen * std::pow(fine ? 0.995 : 0.97, delta));
        const double at = juce::jlimit(s.viewStart, s.viewStart + s.viewLen, proc.getAutoNow());
        s.viewStart = juce::jmax(0.0, at - (at - s.viewStart) * len / s.viewLen);
        s.viewLen = len;
        return;
    }
    case eA:
        if (!time(s.cycleStart, t))
            return;
        step(i);
        s.cycleStart = juce::jlimit(0.0, s.cycleEnd - 0.25, t);
        break;
    case eB:
        if (!time(s.cycleEnd, t))
            return;
        step(i);
        s.cycleEnd = juce::jmax(s.cycleStart + 0.25, t);
        break;
    case eTempo:
        if (proc.isAutoHostClock())
            return;
        step(i);
        s.tempo = juce::jlimit(10.0, 400.0, fine ? s.tempo + 0.1 * delta : std::round(s.tempo) + delta);
        break;
    case eGrid:
        s.grid = kGrids[juce::jlimit(0, 7, gridIndex(s.grid) + steps(i, delta, 5))];
        return;
    case ePoint:
        for (int n = steps(i, delta, 4); n != 0; n += n > 0 ? -1 : 1)
            choosePoint(n > 0 ? 1 : -1);
        return;
    case eTime:
    {
        if (p == nullptr)
            return;
        const double sign = l->reverse ? -1.0 : 1.0;
        const double from = beatOfLocal(*l, p->t);
        if (!time(from, t))
            return;
        step(i);
        const int at = proc.autoSel.point;
        const double lo = at > 0 ? l->pts[(size_t)at - 1].t + 1.0e-4 : -1.0e9;
        const double hi = at + 1 < (int)l->pts.size() ? l->pts[(size_t)at + 1].t - 1.0e-4 : 1.0e9;
        const double to = p->t + sign * (juce::jmax(0.0, t) - from) * (double)l->speed;
        p->t = juce::jlimit(lo, juce::jmax(lo, hi), to);
        break;
    }
    case eValue:
    {
        if (p == nullptr)
            return;
        const int n = proc.autoSteps(proc.getParamIndex(l->paramId));
        const int k = n >= 2 ? steps(i, delta, 5) : 0;
        if (n >= 2 && k == 0)
            return;
        step(i);
        p->v = juce::jlimit(0.0f, 1.0f, n >= 2 ? autoQuantise(p->v + (float)k / (float)(n - 1), n) : p->v + (float)(delta * one));
        break;
    }
    case eBend:
        if (p == nullptr)
            return;
        step(i);
        p->bend = juce::jlimit(-1.0f, 1.0f, p->bend + (float)(2.0 * delta * one));
        break;
    case eShape:
        if (const int n = p != nullptr ? steps(i, delta, 6) : 0; n != 0)
        {
            step(i);
            p->shape = juce::jlimit(0, kNumAutoShapes - 1, p->shape + n);
            break;
        }
        return;
    case eRate:
        if (p == nullptr)
            return;
        step(i);
        p->rate = juce::jlimit(0.05f, 32.0f, p->rate * std::pow(fine ? 1.005f : 1.05f, (float)delta));
        break;
    case eDepth:
        if (p == nullptr)
            return;
        step(i);
        p->depth = juce::jlimit(0.0f, 1.0f, p->depth + (float)(delta * one));
        break;
    case eLength:
        if (l == nullptr || !time(l->length, t))
            return;
        step(i);
        l->length = juce::jlimit(0.25, 256.0, t);
        break;
    case eStretch:
        if (l == nullptr)
            return;
        // (coarse: between the simple ratios)
        if (fine)
        {
            step(i);
            l->speed = juce::jlimit(0.0625f, 16.0f, l->speed * std::pow(1.005f, (float)delta));
            break;
        }
        if (const int n = steps(i, delta, 5); n != 0)
        {
            static const float ratios[]{0.0625f, 0.125f, 0.25f, 1.0f / 3.0f, 0.5f, 2.0f / 3.0f, 0.75f, 1.0f,
                                        1.25f,   1.5f,   2.0f,  3.0f,        4.0f, 6.0f,        8.0f,  16.0f};
            int at = 0;
            for (int r = 0; r < 16; ++r)
                if (std::abs(std::log(ratios[r] / l->speed)) < std::abs(std::log(ratios[at] / l->speed)))
                    at = r;
            step(i);
            l->speed = ratios[juce::jlimit(0, 15, at + n)];
            break;
        }
        return;
    case eOffset:
        if (l == nullptr || !time(l->offset, t))
            return;
        step(i);
        l->offset = juce::jlimit(0.0, 256.0, t);
        break;
    case eLoop:
        if (l == nullptr || l->loop == (delta > 0))
            return;
        step(i);
        l->loop = delta > 0;
        break;
    default:
        return;
    }
    proc.autoChanged();
}

// ---------------------------------------------------------------------------
// the buttons
// ---------------------------------------------------------------------------
TimelineDeck::Look TimelineDeck::button(int i) const
{
    Look k;
    const auto &s = set();
    if (i < kColumns)
    {
        const int l = laneOf(i);
        k.used = l >= 0;
        if (!k.used)
            return k;
        const auto &L = s.lanes[(size_t)l];
        switch (mode)
        {
        case Row::select: k.rgb = kBlue; k.level = l == proc.autoSel.lane ? 1.0f : 0.25f; break;
        case Row::mute: k.rgb = L.on ? kGreen : kAmber; k.level = L.on ? 0.8f : 0.3f; break;
        case Row::arm: k.rgb = kRed; k.level = L.armed ? 1.0f : 0.25f; break;
        case Row::solo: k.rgb = kYellow; k.level = L.solo ? 1.0f : 0.25f; break;
        }
        return k;
    }
    const auto *l = lane();
    k.used = true;
    const bool pts = l != nullptr && !l->pts.empty();
    switch (i - kColumns)
    {
    case 0: case 1: k.rgb = kWhite; k.level = pts ? 0.45f : 0.0f; break;
    case 2: k.rgb = kGreen; k.level = l != nullptr ? 0.6f : 0.0f; break;
    case 3: k.rgb = kRed; k.level = point() != nullptr ? 0.6f : 0.0f; break;
    case 4: case 5: k.rgb = kViolet; k.level = s.markers.empty() ? 0.0f : 0.5f; break;
    case 6: k.rgb = kAmber; k.level = s.cycle ? 1.0f : 0.25f; break;
    default: k.rgb = kWhite; k.level = proc.canAutoUndo() ? 0.45f : 0.0f; break;
    }
    return k;
}

TimelineDeck::Say TimelineDeck::sayPoint() const
{
    const auto *l = lane();
    const auto *p = point();
    if (l == nullptr)
        return {rysum::tr("Verlauf"), rysum::tr("keine Spur"), {}};
    if (p == nullptr)
        return {proc.autoLaneName(proc.autoSel.lane), rysum::tr("kein Punkt"), {}};
    return {proc.autoLaneName(proc.autoSel.lane), rysum::tr("Punkt ") + juce::String(proc.autoSel.point + 1) + "  " + autoBarText(beatOfLocal(*l, p->t)),
            proc.autoValueText(proc.autoSel.lane, p->v)};
}

void TimelineDeck::choosePoint(int direction)
{
    const auto *l = lane();
    if (l == nullptr || l->pts.empty())
        return;
    int p = proc.autoSel.point;
    const int n = (int)l->pts.size();
    if (p < 0 || p >= n)
    {
        // none chosen yet: the one before / after the clock
        const int at = autoFindSegment(l->pts, laneTime(*l));
        p = direction < 0 ? at : at + 1;
    }
    else
        p += direction;
    proc.autoSel.point = p = juce::jlimit(0, n - 1, p);
    // the clock goes along while it stands, so that one hears and sees what one changes
    if (!proc.isAutoHostClock() && !proc.isAutoMoving() && !l->perNote)
    {
        scrubAt = juce::jmax(0.0, beatOfLocal(*l, l->pts[(size_t)p].t));
        scrubMs = now();
        proc.autoSeek(scrubAt);
    }
}

TimelineDeck::Say TimelineDeck::setPoint()
{
    auto *l = lane();
    if (l == nullptr)
        return sayPoint();
    const double t = laneTime(*l);
    const int n = proc.autoSteps(proc.getParamIndex(l->paramId));
    const float v = autoQuantise(proc.autoLaneNow(proc.autoSel.lane), n);
    proc.autoPushUndo();
    stepping = -1;
    int at = -1;
    for (int i = 0; i < (int)l->pts.size(); ++i)
        if (std::abs(l->pts[(size_t)i].t - t) < 0.02)
            at = i; // (there is one here: it takes the value)
    if (at >= 0)
        l->pts[(size_t)at].v = v;
    else
    {
        AutoPoint p;
        const int seg = autoFindSegment(l->pts, t);
        if (seg >= 0)
            p = l->pts[(size_t)seg]; // (the shape of the section it lands in)
        else if (n >= 2)
            p.shape = asStep;
        p.t = t;
        p.v = v;
        at = seg + 1;
        l->pts.insert(l->pts.begin() + at, p);
    }
    proc.autoSel.point = at;
    proc.autoChanged();
    return sayPoint();
}

TimelineDeck::Say TimelineDeck::pressed(int i)
{
    auto &s = set();
    if (i < kColumns)
    {
        const int l = laneOf(i);
        if (l < 0)
            return {rysum::tr("Verlauf"), rysum::tr("keine Spur"), {}};
        auto &L = s.lanes[(size_t)l];
        const auto name = proc.autoLaneName(l);
        if (mode == Row::select)
        {
            choose(l);
            return {rysum::tr("Spur ") + juce::String(l + 1), name, proc.autoValueText(l, proc.autoLaneNow(l))};
        }
        if (mode != Row::arm) // (what is armed is no edit)
            proc.autoPushUndo();
        juce::String what;
        if (mode == Row::mute)
        {
            L.on = !L.on;
            what = L.on ? rysum::tr("an") : rysum::tr("stumm");
        }
        else if (mode == Row::arm)
        {
            L.armed = !L.armed;
            what = L.armed ? rysum::tr("aufnahmebereit") : rysum::tr("gesch\xc3\xbctzt");
        }
        else
        {
            L.solo = !L.solo;
            what = L.solo ? rysum::tr("Solo") : rysum::tr("Solo aus");
        }
        stepping = -1;
        proc.autoChanged();
        return {rysum::tr("Spur ") + juce::String(l + 1), name, what};
    }
    switch (i - kColumns)
    {
    case 0: choosePoint(-1); return sayPoint();
    case 1: choosePoint(1); return sayPoint();
    case 2: return setPoint();
    case 3:
        if (auto *l = lane(); l != nullptr && point() != nullptr)
        {
            proc.autoPushUndo();
            stepping = -1;
            l->pts.erase(l->pts.begin() + proc.autoSel.point);
            proc.autoSel.point = juce::jmin(proc.autoSel.point, (int)l->pts.size() - 1);
            proc.autoChanged();
            return {proc.autoLaneName(proc.autoSel.lane), rysum::tr("Punkt gel\xc3\xb6scht"), {}};
        }
        return sayPoint();
    case 4:
    case 5:
    {
        if (s.markers.empty())
            return {rysum::tr("Marke"), rysum::tr("keine"), {}};
        if (proc.isAutoHostClock())
            return {rysum::tr("Uhr"), rysum::tr("die des Hosts"), {}};
        const double at = now() - scrubMs < 500 ? scrubAt : proc.getAutoNow();
        const AutoMarker *m = nullptr;
        if (i - kColumns == 4)
        {
            // (one just passed counts as "here", like Bild auf on the page)
            for (const auto &x : s.markers)
                if (x.beat < at - 0.5)
                    m = &x;
            if (m == nullptr)
                m = &s.markers.front();
        }
        else
            for (const auto &x : s.markers)
                if (m == nullptr && x.beat > at + 1.0e-3)
                    m = &x;
        if (m == nullptr)
            return {rysum::tr("Marke"), rysum::tr("keine mehr"), {}};
        scrubAt = m->beat;
        scrubMs = now();
        proc.autoSeek(m->beat);
        return {rysum::tr("Marke"), rysum::tr(m->name), autoBarText(m->beat)};
    }
    case 6:
        proc.autoPushUndo();
        stepping = -1;
        s.cycle = !s.cycle;
        proc.autoChanged();
        return {rysum::tr("A\xe2\x80\x93" "B"), rysum::tr(s.cycle ? "wiederholt" : "aus"), autoBarText(s.cycleStart) + " - " + autoBarText(s.cycleEnd)};
    default:
        stepping = -1;
        return {rysum::tr("Verlauf"), proc.autoUndo() ? rysum::tr("Schritt zur\xc3\xbc" "ck") : rysum::tr("nichts zur\xc3\xbc" "ckzunehmen"), {}};
    }
}

TimelineDeck::Say TimelineDeck::rowMode(bool lower)
{
    if (lower)
        mode = mode == Row::select ? Row::mute : Row::select;
    else
        mode = mode == Row::arm ? Row::solo : Row::arm;
    const char *const names[]{"Spur w\xc3\xa4hlen", "Spur stumm", "Aufnahmebereit", "Solo"};
    return {rysum::tr("Obere Tasten"), rysum::tr(names[(int)mode]), {}};
}

TimelineDeck::Say TimelineDeck::track(int direction)
{
    const int n = (int)set().lanes.size();
    if (n > 0)
        choose(juce::jlimit(0, n - 1, juce::jmax(0, proc.autoSel.lane) + direction));
    if (lane() == nullptr)
        return {rysum::tr("Verlauf"), rysum::tr("keine Spur"), {}};
    return {rysum::tr("Spur ") + juce::String(proc.autoSel.lane + 1) + " / " + juce::String(n), proc.autoLaneName(proc.autoSel.lane), {}};
}

TimelineDeck::Say TimelineDeck::transport(bool record, bool shift)
{
    auto &s = set();
    const auto title = rysum::tr("Verlauf");
    if (record && shift)
    {
        s.latch = !s.latch;
        proc.autoChanged();
        return {rysum::tr("Aufnahme"), s.latch ? "Latch" : "Touch", rysum::tr(s.latch ? "schreibt bis zum Halt" : "schreibt, solange bewegt")};
    }
    if (record)
    {
        proc.setAutoRecord(!proc.isAutoRecord());
        return {title, rysum::tr(proc.isAutoRecord() ? "Aufnahme an" : "Aufnahme aus"),
                proc.isAutoRecord() && !proc.isAutoMoving() ? rysum::tr("wartet auf Play") : juce::String()};
    }
    if (proc.isAutoHostClock())
        return {title, rysum::tr("Uhr des Hosts"), rysum::tr("im Host starten")};
    if (shift)
    {
        scrubAt = s.cycle ? s.cycleStart : 0.0;
        scrubMs = now();
        proc.autoSeek(scrubAt);
        return {title, rysum::tr("an den Anfang"), autoBarText(scrubAt)};
    }
    proc.autoPlay(!proc.isAutoOwnRunning());
    return {title, rysum::tr(proc.isAutoOwnRunning() ? "Start" : "Halt"), autoBarText(proc.getAutoNow())};
}

// ---------------------------------------------------------------------------
juce::String TimelineDeck::laneLine() const
{
    return lane() != nullptr ? juce::String(proc.autoSel.lane + 1) + " " + proc.autoLaneName(proc.autoSel.lane) : rysum::tr("keine Spur");
}

juce::String TimelineDeck::clockLine() const
{
    const bool rec = proc.isAutoRecord(), moves = proc.isAutoMoving();
    // (whole beats: the screen is not told sixty times a second)
    return juce::String(rec ? (moves ? "REC " : "REC? ") : moves ? "> " : "") + autoBarText(std::floor(proc.getAutoNow() + 1.0e-6));
}
} // namespace rysum
