// The 3D Saal in VR: the controllers.
//
// Walking: the left stick walks (towards where the head looks), pressed it runs; the right one turns in steps of 30
// degrees, up jumps (or rises while flying), down sinks; pressed, every unsettling effect is off at once.
//
// The hands: the trigger knocks on the pipe the hand points at, held it sounds, swept over pipes it strums them. The
// grip takes a pipe (each hand its own) and throws it with the hand's swing; the trigger meanwhile pins it there.
// Closed on empty air, the grip is a magnet; a thrust ahead pushes what is in front of the hand away, a swing flings
// what the magnet gathered. Both grips in the air hold the whole organ: moved, turned, stretched between the hands.
// Clapping is clapping.
//
// The buttons: A the shockwave (held: stronger), B the choreography (held: a wheel of its figures), X the whirlwind
// where the left hand points (held: a wheel of formations; with the right trigger pipes are chosen), Y undo (held: a
// wheel for the view). A wheel is chosen from with the stick of its hand and does it when the button is let go.

#include "WalkView.h"
#include "Spatial.h"

namespace rysum::ui
{
namespace
{
constexpr float kRayLen = 12.0f;         // how far a hand reaches (m)
constexpr float kSnapDeg = 30.0f;
constexpr float kMagnetAhead = 1.6f;     // the magnet's point, ahead of the hand
constexpr float kPenAhead = 2.0f;        // the line drawn in the air, ahead of the hand
constexpr double kHoldFor = 0.35;        // from here on a button is held, not tapped (s)
constexpr float kDead = 0.35f;
float length (V3 v) noexcept { return std::sqrt (dot (v, v)); }
} // namespace

void WalkView::vrBuzz (int hand, float strength, float seconds)
{
    ++vrBuzzes;
    if (gpu != nullptr) gpu->vrPulse (hand, strength, seconds);
}

// ---------------------------------------------------------------------------
// the sticks and the buttons
// ---------------------------------------------------------------------------
WalkView::VrPadNow WalkView::readVrPad()
{
    VrPadNow p;
    if (! vrNow) { vrPadSeen = false; return p; }
    const auto& pd = vrLoc.pad;
    if (! vrPadSeen)
    {
        // (presses from before VR began, or before this session, switch nothing)
        for (int i = 0; i < vr::Pad::numButtons; ++i) { vrBtn[i] = {}; vrBtn[i].downs = vrBtn[i].ups = pd.downs[i]; }
        vrCalmSeen = pd.calmPresses;
        vrPadSeen = true;
    }
    for (int i = 0; i < vr::Pad::numButtons; ++i)
    {
        auto& b = vrBtn[i];
        if (pd.downs[i] != b.downs)
        {
            b.downs = pd.downs[i];
            b.down = true; b.used = false; b.since = vrClock;
        }
        if (! b.down) { b.ups = pd.ups[i]; continue; }
        const double held = vrClock - b.since;
        if (pd.ups[i] == b.downs)
        {
            b.ups = pd.ups[i];
            b.down = false;
            if (vrWheel != VrWheel::none && ((i == vr::Pad::b && vrWheel == VrWheel::choreo) || (i == vr::Pad::x && vrWheel == VrWheel::arrange) || (i == vr::Pad::y && vrWheel == VrWheel::view)))
            {
                const auto w = vrWheel;
                const int pick = vrWheelPick;
                vrWheel = VrWheel::none;
                if (pick >= 0) vrChoose (w, pick);
            }
            else if (! b.used) vrButtonTapped (i, held);
        }
        else if (! b.used && held > kHoldFor)
        {
            if (i == vr::Pad::a)
            {
                // (the shockwave gathers: the hand feels it)
                if (vrClock - vrBuzzAt > 0.09) { vrBuzzAt = vrClock; vrBuzz (1, 0.15f + 0.6f * (float) juce::jmin (1.0, held / 1.3), 0.05f); }
            }
            else if (vrWheel == VrWheel::none)
            {
                if (i == vr::Pad::b && ! isSpectator()) vrOpenWheel (VrWheel::choreo, 1);
                else if (i == vr::Pad::x && ! isSpectator()) vrOpenWheel (VrWheel::arrange, 0);
                else if (i == vr::Pad::y) vrOpenWheel (VrWheel::view, 0);
                b.used = true;
            }
        }
    }

    float moveX = pd.moveX, moveY = pd.moveY, turnX = pd.turnX, turnY = pd.turnY;
    if (vrWheel != VrWheel::none)
    {
        // the wheel has its hand's stick: the direction it is pushed in (the choice stays a moment after it is let go)
        float& x = vrWheelHand == 0 ? moveX : turnX;
        float& y = vrWheelHand == 0 ? moveY : turnY;
        const int n = (int) vrWheelNames (vrWheel).size();
        if (x * x + y * y > 0.3f)
        {
            const float turn = std::atan2 (x, y) / juce::MathConstants<float>::twoPi;
            const int pick = ((int) std::lround (turn * (float) n) + n) % n;
            if (pick != vrWheelPick) vrBuzz (vrWheelHand, 0.3f, 0.02f);
            vrWheelPick = pick; vrWheelPickAt = vrClock;
        }
        else if (vrClock - vrWheelPickAt > 0.5) vrWheelPick = -1;
        x = y = 0.0f;
    }
    p.f = moveY > kDead; p.b = moveY < -kDead;
    p.r = moveX > kDead; p.l = moveX < -kDead;
    p.fast = pd.run;
    const int holding = vrHolds (1) ? 1 : (vrHolds (0) ? 0 : -1);
    if (holding >= 0)
    {
        // a pipe in the hand: the right stick brings it nearer or further
        auto& len = vrHands[holding].stop2 >= 0 ? vrHands[holding].hold2 : holdDist;
        if (std::abs (turnY) > kDead) len = juce::jlimit (0.3f, 4.0f, len * std::exp (turnY * 1.5f * 0.016f));
    }
    else if (std::abs (turnY) > 0.7f && std::abs (turnY) > std::abs (turnX))
        (turnY > 0.0f ? p.up : p.down) = true;
    // turning in steps (smooth turning in a headset is hard on the stomach)
    if (vrTurnArmed && std::abs (turnX) > 0.7f && std::abs (turnX) >= std::abs (turnY))
    {
        yaw = yawT = wrapAz (yaw + (turnX > 0.0f ? -kSnapDeg : kSnapDeg));
        vrTurnArmed = false;
        pushPose();
    }
    else if (std::abs (turnX) < 0.3f) vrTurnArmed = true;
    if (pd.calmPresses != vrCalmSeen) { vrCalmSeen = pd.calmPresses; sickCalm(); }
    return p;
}

void WalkView::vrButtonTapped (int button, double heldFor)
{
    switch (button)
    {
        case vr::Pad::a:
            if (! handsMay (1)) break;
            shock (1.0f + 0.7f * (float) juce::jlimit (0.0, 1.0, (heldFor - 0.25) / 1.0));
            vrBuzz (0, 0.9f, 0.15f); vrBuzz (1, 0.9f, 0.15f);
            break;
        case vr::Pad::b:
            if (heldFor > kHoldFor || isSpectator()) break;
            ++proc.engine.choreoUiCount;
            vrBuzz (1, 0.5f, 0.08f);
            break;
        case vr::Pad::x:
        {
            if (heldFor > kHoldFor || ! handsMay (2)) break;
            const auto& h = vrHands[0].ok ? vrHands[0] : vrHands[1];
            if (h.ok)
            {
                const V3 at = h.ray.eye + h.ray.fwd * juce::jmin (h.len, 4.0f);
                whirl (1.0f, &at);
            }
            else whirl (1.0f);
            vrBuzz (0, 0.6f, 0.25f);
            break;
        }
        case vr::Pad::y:
            if (heldFor > kHoldFor || isSpectator()) break;
            undo();
            vrBuzz (0, 0.4f, 0.05f);
            break;
        default: break;
    }
}

// ---------------------------------------------------------------------------
// the wheels
// ---------------------------------------------------------------------------
std::vector<juce::String> WalkView::vrWheelNames (VrWheel w) const
{
    auto t = [] (const char* s) { return rysum::tr (s); };
    switch (w)
    {
        case VrWheel::choreo:
            return { t ("Spirale aufw\xc3\xa4rts"), t ("Einsturz"), t ("Erbl\xc3\xbchen"), t ("Wirbel"), t ("Welle"), t ("Zerstreuen") };
        case VrWheel::arrange:
            return { t ("Reihe"), t ("Kreis"), t ("Spirale"), t ("Raster"), t ("Verstreut"), t ("Linie zeichnen"), t ("Alle l\xc3\xb6sen"), t ("Alle heim") };
        case VrWheel::view:
            return { t ("Fotoreal"), t ("Klangfeld"), t ("Licht"), t ("Fliegen"), t ("Durch W\xc3\xa4nde"), t ("Laterne"), t ("Zeitlupe"), t ("Hilfe") };
        case VrWheel::none: break;
    }
    return {};
}

void WalkView::vrOpenWheel (VrWheel w, int hand)
{
    vrWheel = w;
    vrWheelHand = hand;
    vrWheelPick = -1;
    vrBuzz (hand, 0.4f, 0.03f);
    // (at the hand, turned towards the eyes; it stays there while it is open)
    auto& b = vrBoards[VrPanel::wheel];
    const auto head = vr::toSaal (vrLoc.head, vrAnchor);
    const bool there = vrHands[hand].ok;
    b.at = there ? vrHands[hand].ray.eye + vrHands[hand].ray.fwd * 0.22f + V3 { 0.0f, 0.0f, 0.12f } : head.eye + head.fwd * 0.7f;
    const V3 to = normalised (b.at - head.eye);
    b.right = normalised (cross (to, V3 { 0.0f, 0.0f, 1.0f }));
    b.up = cross (b.right, to);
    b.halfW = b.halfH = juce::jlimit (0.12f, 0.4f, 0.34f * length (b.at - head.eye));
}

void WalkView::vrChoose (VrWheel w, int pick)
{
    vrBuzz (vrWheelHand, 0.7f, 0.06f);
    auto toggle = [this] (const char* id)
    {
        if (auto* prm = proc.apvts.getParameter (id)) prm->setValueNotifyingHost (prm->getValue() > 0.5f ? 0.0f : 1.0f);
    };
    if (w == VrWheel::choreo)
    {
        if (auto* prm = proc.apvts.getParameter ("choreoPattern")) prm->setValueNotifyingHost (prm->convertTo0to1 ((float) pick));
        ++proc.engine.choreoUiCount;
        say (rysum::tr ("Choreografie: ") + vrWheelNames (w)[(size_t) pick]);
    }
    else if (w == VrWheel::arrange)
    {
        if (pick < 5) { formation (pick + 1); return; }
        if (pick == 5)
        {
            vrDrawArmed = true;
            say (rysum::tr ("Mit gehaltenem Abzug eine Linie in die Luft zeichnen: die Pfeifen stellen sich auf ihr auf"), 5000.0);
        }
        else if (pick == 6)
        {
            clearSelection();
            for (auto& m : proc.engine.pinMask) m = 0;
            say (rysum::tr ("Nichts mehr gew\xc3\xa4hlt oder festgesteckt"));
        }
        else callHome();
    }
    else if (w == VrWheel::view)
    {
        switch (pick)
        {
            case 0:
                if (fieldOn()) { toggle ("fieldOn"); if (! photoOn()) setPhoto (true); }
                else setPhoto (! photoOn());
                break;
            case 1: toggle ("fieldOn"); break;
            case 2: setDark (! proc.walkDark); break;
            case 3: setFlying (! flying); break;
            case 4: setNoclip (! noclip); break;
            case 5: if (! isSpectator()) placeLantern(); break;
            case 6: if (! isSpectator()) { vrSlow = ! vrSlow; say (vrSlow ? rysum::tr ("Zeitlupe") : rysum::tr ("Zeitlupe aus")); } break;
            default: vrHelp = ! vrHelp; break;
        }
    }
}

// ---------------------------------------------------------------------------
// the hands
// ---------------------------------------------------------------------------
/** the pipe a ray from the hand meets first (its axis passes within the pipe's width, or a hand's breadth of it) */
bool WalkView::pickPipeRay (V3 from, V3 dir, float maxDist, int& stop, int& key, float& along) const
{
    float best = maxDist;
    bool found = false;
    const V3 d = normalised (dir);
    for (int s = 0; s < kNumStops; ++s)
        for (int k = 0; k < kNumKeys; ++k)
        {
            const auto& sh = shown[(size_t) s][(size_t) k];
            if (! sh.on) continue;
            // the nearest points of the ray and the pipe's axis (a vertical segment)
            const V3 a = sh.c - V3 { 0.0f, 0.0f, 0.5f * sh.len }, u { 0.0f, 0.0f, 1.0f };
            const V3 w = from - a;
            const float b = dot (d, u), dd = dot (d, w), e = dot (u, w), den = 1.0f - b * b;
            float t = den > 1.0e-6f ? (b * e - dd) / den : -dd;
            float q = den > 1.0e-6f ? (e - b * dd) / den : e;
            q = juce::jlimit (0.0f, sh.len, q);
            t = juce::jmax (0.0f, dot (d, (a + u * q) - from));
            const V3 gap = (from + d * t) - (a + u * q);
            const float reach = juce::jmax (sh.rad * 1.5f, 0.08f);
            if (t > 0.0f && t < best && dot (gap, gap) < reach * reach)
            {
                best = t; stop = s; key = k; along = t; found = true;
            }
        }
    return found;
}

/** the pulled stops (or those of the chosen pipes) that stand still start to hover, so that the hands can move them,
    and the magnet's acts reach just them; how many started only now (their pipes are bodies a few blocks later) */
int WalkView::wakeStops()
{
    const auto params = proc.readParams();
    const bool chosen = selectedCount() > 0;
    int woken = 0;
    for (int s = 0; s < kNumStops; ++s)
    {
        proc.engine.magnetMask[(size_t) s] = chosen ? sel[(size_t) s] : ~(uint64_t) 0;
        if (chosen ? sel[(size_t) s] == 0 : ! params.stopOn[(size_t) s]) continue;
        if (! isRoomMotion (params.motionMode[(size_t) s]) && makeHover (s, false)) ++woken;
    }
    return woken;
}

void WalkView::vrTake (int i)
{
    auto& h = vrHands[i];
    const int s = h.stop, k = h.key;
    const int other = 1 - i;
    if (vrHolds (other) && ((vrGrabHand == other && heldStop == s && heldKey == k) || (vrHands[other].stop2 == s && vrHands[other].key2 == k))) return;
    if (vrGrabHand < 0 && heldStop < 0)
    {
        aimStop = s; aimKey = k;
        vrGrabHand = i;
        setGrab (true, false);
        qWas = false;                            // (the hand holds it, not the Q key: Q not held lets nothing go)
        if (heldStop < 0) { vrGrabHand = -1; return; }
        holdDist = juce::jlimit (0.3f, 3.0f, h.len);
    }
    else
    {
        if (isSpectator() || ! makeHover (s, true)) return;      // (a listener has one hand at the player's)
        h.stop2 = s; h.key2 = k;
        h.hold2 = juce::jlimit (0.3f, 3.0f, h.len);
    }
    if (! isSpectator()) proc.engine.pinMask[(size_t) s].fetch_and (~((uint64_t) 1 << k));       // (taken: no longer pinned)
    vrBuzz (i, 0.5f, 0.04f);
}

/** the hand opens: what it holds is thrown with its swing (and the body's speed), or just let go */
void WalkView::vrOpen (int i, bool throwIt)
{
    if (vrGrabHand == i) { vrLetGo (throwIt); return; }
    auto& h = vrHands[i];
    if (h.stop2 < 0) return;
    pushUndo();
    auto& en = proc.engine;
    en.playerAct (OrganEngine::Act::Carry, h.stop2, h.key2, {}, 0.0f);
    const V3 v = throwIt ? h.vel * 1.3f : V3 {};
    en.playerAct (OrganEngine::Act::Throw, h.stop2, h.key2, { v.x + vx, v.y + vy, v.z + juce::jmax (0.0f, vz) });
    h.stop2 = h.key2 = -1;
}

void WalkView::vrLetGo (bool throwIt)
{
    auto& en = proc.engine;
    const int h = vrGrabHand;
    vrGrabHand = -1;
    if (heldStop < 0) return;
    if (en.grabStop.load() >= 0)
    {
        pushUndo();
        const V3 v = throwIt && h >= 0 ? vrHands[h].vel * 1.3f : V3 {};
        en.playerAct (OrganEngine::Act::Throw, heldStop, heldKey, { v.x + vx, v.y + vy, v.z + juce::jmax (0.0f, vz) });
        en.grabStop = -1; en.grabKey = -1;
    }
    heldStop = heldKey = -1;
}

/** the pipe in the hand stays exactly here, whatever pushes it (until a hand takes it again) */
void WalkView::vrPinHere (int i)
{
    if (isSpectator()) return;
    auto& en = proc.engine;
    auto& h = vrHands[i];
    const bool second = h.stop2 >= 0;
    const int s = second ? h.stop2 : heldStop, k = second ? h.key2 : heldKey;
    if (s < 0) return;
    pushUndo();
    en.pinMask[(size_t) s].fetch_or ((uint64_t) 1 << k);
    if (second)
    {
        en.playerAct (OrganEngine::Act::Carry, s, k, {}, 0.0f);
        h.stop2 = h.key2 = -1;
    }
    else
    {
        en.grabStop = -1; en.grabKey = -1;
        heldStop = heldKey = -1;
        vrGrabHand = -1;
    }
    say (rysum::tr ("Festgesteckt: die Pfeife bleibt genau dort (wieder greifen l\xc3\xb6st sie)"));
    vrBuzz (i, 0.8f, 0.03f);
}

/** the pipes ahead of the hand are pushed the way it thrust, as hard as it was quick */
void WalkView::vrPush (int i)
{
    const auto& h = vrHands[i];
    auto& en = proc.engine;
    en.magnetX = h.ray.eye.x; en.magnetY = h.ray.eye.y; en.magnetZ = h.ray.eye.z;
    const float speed = juce::jlimit (7.0f, 18.0f, 4.5f * length (h.vel));
    const V3 v = h.ray.fwd * speed;
    en.playerAct (OrganEngine::Act::Push, -1, -1, { v.x, v.y, v.z }, 1.0f);
    vrBuzz (i, 1.0f, 0.18f);
}

/** both hands closed on the air: the organ (or the chosen pipes) moves, turns and stretches with them */
void WalkView::vrOrganStep()
{
    auto& o = vrOrgan;
    const V3 a = vrHands[0].ray.eye, b = vrHands[1].ray.eye, mid = (a + b) * 0.5f;
    const V3 d = b - a;
    if (! o.on)
    {
        if (vrMagHand >= 0) { setMagnet (0); vrMagHand = -1; }
        o = {};
        o.on = true;
        o.ready = vrClock + (wakeStops() > 0 ? 0.2 : 0.0);
        say (rysum::tr ("Die ganze Orgel in den H\xc3\xa4nden: tragen, drehen, auseinanderziehen"), 3500.0);
        vrBuzz (0, 0.6f, 0.08f); vrBuzz (1, 0.6f, 0.08f);
        return;
    }
    if (vrClock < o.ready) return;
    if (o.from.empty())
    {
        pushUndo();
        o.from = capture();
        const auto params = proc.readParams();
        const bool chosen = selectedCount() > 0;
        int n = 0;
        for (int s = 0; s < kNumStops; ++s)
        {
            auto& m = o.from.has[(size_t) s];
            if (chosen) m &= sel[(size_t) s]; else if (! params.stopOn[(size_t) s]) m = 0;
            for (int k = 0; k < kNumKeys; ++k)
                if (((m >> k) & 1u) != 0u) { const auto& q = o.from.at[(size_t) s][(size_t) k]; o.centre = o.centre + V3 { q.x, q.y, q.z }; ++n; }
        }
        if (n == 0) { o.from = {}; o.ready = vrClock + 0.3; return; }
        o.centre = o.centre * (1.0f / (float) n);
        o.feet = vrAnchor.feet; o.mid = mid;
        o.angle = std::atan2 (d.y, d.x);
        o.dist = juce::jmax (0.12f, length (d));
        return;
    }
    if (vrClock - o.last < 0.06) return;
    o.last = vrClock;
    // (the hands' way three times as far, the body's as it is; turned and stretched about the pipes' own middle)
    const V3 body = vrAnchor.feet - o.feet;
    const V3 shift = body + ((mid - o.mid) - body) * 3.0f;
    const float turn = std::atan2 (d.y, d.x) - o.angle, c = std::cos (turn), s1 = std::sin (turn);
    const float grow = juce::jlimit (0.25f, 4.0f, length (d) / o.dist);
    const auto r = roomNow();
    auto lay = o.from;
    for (int s = 0; s < kNumStops; ++s)
        for (int k = 0; k < kNumKeys; ++k)
        {
            if (((lay.has[(size_t) s] >> k) & 1u) == 0u) continue;
            auto& q = lay.at[(size_t) s][(size_t) k];
            const V3 p = V3 { q.x, q.y, q.z } - o.centre;
            q.x = juce::jlimit (0.2f, juce::jmax (0.2f, r.W() - 0.2f), o.centre.x + shift.x + grow * (p.x * c - p.y * s1));
            q.y = juce::jlimit (0.2f, juce::jmax (0.2f, r.L() - 0.2f), o.centre.y + shift.y + grow * (p.x * s1 + p.y * c));
            q.z = juce::jlimit (0.2f, juce::jmax (0.2f, r.H() - 0.2f), o.centre.z + shift.z + grow * p.z);
        }
    applyLayout (lay);
}

/** the line is drawn: the pipes (chosen, or of the pulled stops) stand along it, low to high */
void WalkView::vrFinishLine()
{
    const auto line = std::move (vrLine);
    vrLine.clear();
    vrDrawHand = -1;
    vrDrawArmed = false;
    float total = 0.0f;
    for (size_t i = 1; i < line.size(); ++i) total += length (line[i] - line[i - 1]);
    if (total < 0.5f) { say (rysum::tr ("Die Linie war zu kurz")); return; }
    const auto items = arrangeItems();
    if (items.empty()) { say (rysum::tr ("Kein Register gezogen \xe2\x80\x93 keine Pfeife aufzustellen")); return; }
    RysumProcessor::WalkLayout lay;
    size_t seg = 1;
    float before = 0.0f;
    for (size_t i = 0; i < items.size(); ++i)
    {
        const float want = total * (items.size() > 1 ? (float) i / (float) (items.size() - 1) : 0.5f);
        float len = length (line[seg] - line[seg - 1]);
        while (seg + 1 < line.size() && before + len < want) { before += len; ++seg; len = length (line[seg] - line[seg - 1]); }
        const V3 p = line[seg - 1] + (line[seg] - line[seg - 1]) * juce::jlimit (0.0f, 1.0f, (want - before) / juce::jmax (1.0e-4f, len));
        const auto s = (size_t) items[i].s, k = (size_t) items[i].k;
        lay.has[s] |= (uint64_t) 1 << k;
        lay.at[s][k] = { p.x, p.y, juce::jmax (0.3f, p.z) };
    }
    pushUndo();
    const int n = applyLayout (lay);
    say (juce::String (n) + rysum::tr (" Pfeifen stellen sich auf der Linie auf, tief bis hoch"));
    vrBuzz (0, 0.5f, 0.08f); vrBuzz (1, 0.5f, 0.08f);
}

/** VR ends: the hands open, nothing stays sounding, drawn or held */
void WalkView::vrDropAll()
{
    if (vrGrabHand >= 0) vrLetGo (false);
    for (int i = 0; i < 2; ++i) { vrOpen (i, false); vrHands[i] = {}; }
    if (vrBowHand >= 0) { bowStop(); vrBowHand = -1; }
    if (vrMagHand >= 0) { setMagnet (0); vrMagHand = -1; }
    vrOrgan = {};
    vrLine.clear();
    vrDrawHand = -1;
    vrDrawArmed = vrSlow = vrHelp = false;
    vrPushAt = -1.0;
    vrWheel = VrWheel::none;
    for (auto& b : vrBoards) b.on = false;
}

void WalkView::vrHandsStep (double dt)
{
    if (! vrNow)
    {
        if (vrHandsOn) vrDropAll();
        vrHandsOn = false;
        return;
    }
    vrHandsOn = true;
    vrClock += dt;
    auto& en = proc.engine;
    const float step = (float) juce::jmax (1.0e-3, dt);
    const double wall = juce::Time::getMillisecondCounterHiRes();
    for (int i = 0; i < 2; ++i)
    {
        auto& h = vrHands[i];
        const auto& src = vrLoc.hand[i];
        const bool was = h.ok;
        h.ok = src.active;
        if (! h.ok)
        {
            h.trigWas = h.gripWas = h.gripAir = false;
            vrOpen (i, false);
            if (vrBowHand == i) { bowStop(); vrBowHand = -1; }
            if (vrMagHand == i) { setMagnet (0); vrMagHand = -1; }
            if (vrDrawHand == i) { vrLine.clear(); vrDrawHand = -1; }
            h.vel = {};
            continue;
        }
        h.ray = vr::toSaal (src.aim, vrAnchor);
        // (the hand's own swing, in the headset's space: neither walking nor turning in steps throws anything)
        const V3 moved = vr::turnZ (vr::xrToSaal (src.aim.px - h.sx, src.aim.py - h.sy, src.aim.pz - h.sz), vrAnchor.yaw - vrAnchor.refYaw);
        if (was) h.vel = h.vel * 0.5f + (moved * (1.0f / step)) * 0.5f;
        else h.vel = {};
        h.sx = src.aim.px; h.sy = src.aim.py; h.sz = src.aim.pz;
        h.prev = h.ray.eye;
        h.stop = h.key = -1;
        h.len = kRayLen;
        float t = 0.0f;
        if (pickPipeRay (h.ray.eye, h.ray.fwd, kRayLen, h.stop, h.key, t)) h.len = t;

        // ---- the trigger
        const bool trig = src.trigger > (h.trigWas ? 0.45f : 0.75f);
        const bool pulled = trig && ! h.trigWas;
        if (pulled) { h.trigAt = vrClock; h.strumStop = h.strumKey = -1; }
        if (vrHolds (i)) { if (pulled) vrPinHere (i); }
        else if (vrDrawHand == i || (vrDrawArmed && pulled && ! isSpectator()))
        {
            const V3 pen = h.ray.eye + h.ray.fwd * kPenAhead;
            if (pulled) { vrDrawHand = i; vrLine.assign (1, pen); }
            else if (trig && ! vrLine.empty() && length (pen - vrLine.back()) > 0.06f && vrLine.size() < 600) { vrLine.push_back (pen); vrBuzz (i, 0.12f, 0.01f); }
            if (! trig) vrFinishLine();
        }
        else if (i == 1 && vrBtn[vr::Pad::x].down && ! isSpectator())
        {
            // X held: the right trigger chooses pipes (one by one, or all it passes over)
            if (trig && h.stop >= 0 && (h.stop != h.strumStop || h.key != h.strumKey))
            {
                selectPipe (h.stop, h.key, pulled);
                h.strumStop = h.stop; h.strumKey = h.key;
                vrBtn[vr::Pad::x].used = true;
                vrWheel = VrWheel::none;
                vrBuzz (i, 0.4f, 0.03f);
            }
        }
        else if (trig && h.stop >= 0 && handsMay (1))
        {
            if (h.stop != h.strumStop || h.key != h.strumKey)
            {
                // a knock (harder the further it is pulled when it catches; passing over pipes, each once)
                if (vrBowHand == i) { bowStop(); vrBowHand = -1; }
                auto& when = sweptAt[(size_t) h.stop][(size_t) h.key];
                if (pulled || wall - when > 250.0)
                {
                    when = wall;
                    const auto& sh = shown[(size_t) h.stop][(size_t) h.key];
                    en.playerAct (OrganEngine::Act::Strike, h.stop, h.key, { sh.c.x, sh.c.y, sh.c.z }, 0.6f + 0.6f * src.trigger);
                    glow[(size_t) h.stop][(size_t) h.key] = 1.0f;
                    vrBuzz (i, 0.55f, 0.03f);
                }
                h.strumStop = h.stop; h.strumKey = h.key;
                h.trigAt = vrClock;
            }
            else if (vrBowHand < 0 && vrClock - h.trigAt > 0.3 && handsMay (2) && bowStart (h.stop, h.key)) vrBowHand = i;
        }
        if (vrBowHand == i)
        {
            if (! trig || vrHolds (i)) { bowStop(); vrBowHand = -1; }
            else if (vrClock - vrBuzzAt > 0.1) { vrBuzzAt = vrClock; vrBuzz (i, 0.12f, 0.09f); }     // (the pipe's breath)
        }
        h.trigWas = trig;

        // ---- the grip
        const bool grip = src.squeeze > (h.gripWas ? 0.4f : 0.6f);
        if (grip && ! h.gripWas)
        {
            if (h.stop >= 0 && handsMay (2)) vrTake (i);
            else if (h.stop < 0 && ! isSpectator()) { h.gripAir = true; h.pushed = false; h.gripAt = vrClock; }
        }
        else if (! grip && h.gripWas)
        {
            vrOpen (i, true);
            if (vrMagHand == i)
            {
                // the magnet lets go: a swing throws all it had gathered
                setMagnet (0);
                vrMagHand = -1;
                if (length (h.vel) > 1.2f)
                {
                    const V3 v = h.vel * 2.2f;
                    en.playerAct (OrganEngine::Act::Fling, -1, -1, { v.x, v.y, v.z }, 3.0f);
                    vrBuzz (i, 0.8f, 0.1f);
                }
            }
            h.gripAir = false;
        }
        h.gripWas = grip;
        if (h.stop2 >= 0)
        {
            const V3 at = h.ray.eye + h.ray.fwd * h.hold2;
            en.playerAct (OrganEngine::Act::Carry, h.stop2, h.key2, { at.x, at.y, juce::jmax (0.3f, at.z) }, 1.0f);
        }
    }

    const bool both = vrHands[0].ok && vrHands[1].ok;
    if (both && vrHands[0].gripAir && vrHands[1].gripAir) vrOrganStep();
    else
    {
        if (vrOrgan.on)
        {
            // (one hand opens: the organ stays; the other holds nothing until it closes again)
            vrOrgan = {};
            for (auto& h : vrHands) h.gripAir = false;
        }
        for (int i = 0; i < 2; ++i)
        {
            auto& h = vrHands[i];
            if (! h.gripAir) continue;
            const V3 at = h.ray.eye + h.ray.fwd * kMagnetAhead;
            const bool thrust = dot (h.vel, h.ray.fwd) > 1.5f && vrClock - h.gripAt > 0.05;
            if (! h.pushed && thrust)
            {
                h.pushed = true;
                if (vrMagHand == i) { setMagnet (0); vrMagHand = -1; }
                pushUndo();
                if (wakeStops() > 0) { vrPushAt = vrClock + 0.09; vrPushHand = i; }
                else vrPush (i);
            }
            else if (! h.pushed && vrMagHand < 0 && vrClock - h.gripAt > 0.25)
            {
                vrMagHand = i;
                setMagnet (1);
                say (rysum::tr ("Magnet: die Pfeifen kommen zur Hand  \xc2\xb7  Schwung: fortschleudern  \xc2\xb7  Sto\xc3\x9f nach vorn: wegdr\xc3\xbc" "cken"), 3000.0);
                vrBuzz (i, 0.35f, 0.1f);
            }
            if (vrMagHand == i || (vrMagHand < 0 && magnet == 0)) { en.magnetX = at.x; en.magnetY = at.y; en.magnetZ = juce::jmax (0.3f, at.z); }
        }
    }
    if (vrPushAt >= 0.0 && vrClock >= vrPushAt)
    {
        vrPushAt = -1.0;
        if (vrHands[vrPushHand].ok) vrPush (vrPushHand);
    }

    // ---- clapping
    if (both)
    {
        const V3 d = vrHands[1].ray.eye - vrHands[0].ray.eye;
        const float gap = length (d);
        if (gap > 0.32f) vrApart = true;
        else if (vrApart && gap < 0.19f && ! vrHands[0].gripWas && ! vrHands[1].gripWas
                 && dot (vrHands[0].vel - vrHands[1].vel, d) > 0.8f * gap)
        {
            vrApart = false;
            clap();
            vrBuzz (0, 1.0f, 0.05f); vrBuzz (1, 1.0f, 0.05f);
        }
    }
    vrDrawBoards();
}

// ---------------------------------------------------------------------------
// what is seen of it
// ---------------------------------------------------------------------------
/** the hands in the headset: a small block where each is, and a thin ray as far as it reaches (brighter on a pipe);
    the magnet as a ring, the shockwave gathering around the hand, the line being drawn, the organ between the hands */
void WalkView::addVrPointers (std::vector<Raster::Call>& calls) const
{
    auto quad = [&] (V3 a, V3 b, V3 c, V3 d, float em)
    {
        const V3 n = normalised (cross (b - a, c - a));
        calls.push_back ({ { a, n }, { b, n }, { c, n }, kSlotDark, 0.0f, em });
        calls.push_back ({ { a, n }, { c, n }, { d, n }, kSlotDark, 0.0f, em });
    };
    auto prism = [&] (V3 from, V3 to, V3 side, V3 upv, float half, float em)
    {
        const V3 s = side * half, u = upv * half;
        const V3 p[4] { from - s - u, from + s - u, from + s + u, from - s + u };
        const V3 q[4] { to - s - u, to + s - u, to + s + u, to - s + u };
        for (int i = 0; i < 4; ++i) quad (p[i], p[(i + 1) % 4], q[(i + 1) % 4], q[i], em);
        quad (q[0], q[1], q[2], q[3], em);
        quad (p[3], p[2], p[1], p[0], em);
    };
    auto rod = [&] (V3 from, V3 to, float half, float em)
    {
        const V3 d = to - from;
        if (dot (d, d) < 1.0e-8f) return;
        const V3 f = normalised (d), side = normalised (cross (f, std::abs (f.z) > 0.9f ? V3 { 1, 0, 0 } : V3 { 0, 0, 1 }));
        prism (from, to, side, cross (side, f), half, em);
    };
    auto ring = [&] (V3 c, V3 r, V3 u, float rad, float half, float em)
    {
        constexpr int n = 20;
        V3 was = c + r * rad;
        for (int i = 1; i <= n; ++i)
        {
            const float a = juce::MathConstants<float>::twoPi * (float) i / (float) n;
            const V3 now = c + r * (rad * std::cos (a)) + u * (rad * std::sin (a));
            rod (was, now, half, em);
            was = now;
        }
    };
    for (int i = 0; i < 2; ++i)
    {
        const auto& h = vrHands[i];
        if (! h.ok) continue;
        const auto& c = h.ray;
        prism (c.eye - c.fwd * 0.06f, c.eye + c.fwd * 0.02f, c.right, c.up, 0.022f, 0.18f);
        const float reach = vrHolds (i) ? (h.stop2 >= 0 ? h.hold2 : holdDist) : (h.gripAir ? kMagnetAhead : (vrDrawArmed ? kPenAhead : h.len));
        prism (c.eye + c.fwd * 0.02f, c.eye + c.fwd * reach, c.right, c.up, 0.0025f, h.stop >= 0 || h.gripAir || vrDrawArmed ? 1.1f : 0.45f);
        if (vrMagHand == i)
            for (int k = 0; k < 3; ++k)
            {
                // (rings running in)
                const float f = 1.0f - (float) std::fmod (vrClock * 1.4 + (double) k / 3.0, 1.0);
                ring (c.eye + c.fwd * kMagnetAhead, c.right, c.up, 0.08f + 0.5f * f, 0.004f, 1.3f * (1.0f - f));
            }
        if (i == 1 && vrBtn[vr::Pad::a].down && handsMay (1))
        {
            const float f = (float) juce::jlimit (0.0, 1.0, (vrClock - vrBtn[vr::Pad::a].since) / 1.25);
            ring (c.eye, c.right, c.up, 0.06f + 0.10f * f, 0.003f, 0.5f + 1.2f * f);
            ring (c.eye, c.fwd, c.up, 0.06f + 0.10f * f, 0.003f, 0.5f + 1.2f * f);
        }
    }
    if (vrOrgan.on && vrHands[0].ok && vrHands[1].ok) rod (vrHands[0].ray.eye, vrHands[1].ray.eye, 0.004f, 1.4f);
    for (size_t i = 1; i < vrLine.size(); ++i) rod (vrLine[i - 1], vrLine[i], 0.008f, 1.5f);
}

/** the boards that can be read in the headset, painted anew only when what is on them changes */
void WalkView::vrDrawBoards()
{
    auto& A = Assets::get();
    const auto head = vr::toSaal (vrLoc.head, vrAnchor);
    auto facing = [&] (VrBoard& b, float ahead, float below, float halfW, float halfH)
    {
        const V3 f = normalised (V3 { head.fwd.x, head.fwd.y, 0.0f });
        // (kept as seen from the feet: it comes along when one walks)
        b.at = f * ahead + V3 { 0.0f, 0.0f, head.eye.z - vrAnchor.feet.z - below } + V3 { head.eye.x - vrAnchor.feet.x, head.eye.y - vrAnchor.feet.y, 0.0f };
        b.right = normalised (cross (f, V3 { 0.0f, 0.0f, 1.0f }));
        const V3 to = normalised (V3 { f.x * ahead, f.y * ahead, -below });
        b.up = cross (b.right, to);
        b.halfW = halfW; b.halfH = halfH;
    };
    // ---- the wheel
    {
        auto& b = vrBoards[VrPanel::wheel];
        b.on = vrWheel != VrWheel::none;
        const int now = b.on ? (int) vrWheel * 100 + vrWheelPick : -100;
        if (b.on && now != vrBoardWheel)
        {
            const auto names = vrWheelNames (vrWheel);
            const int n = (int) names.size();
            juce::Image img (juce::Image::ARGB, 640, 640, true);
            juce::Graphics g (img);
            const juce::Point<float> c (320.0f, 320.0f);
            const float R = 314.0f, r = 96.0f, part = juce::MathConstants<float>::twoPi / (float) n;
            g.setColour (col::bg.withAlpha (0.92f));
            g.fillEllipse (juce::Rectangle<float> (2.0f * R, 2.0f * R).withCentre (c));
            for (int i = 0; i < n; ++i)
            {
                const float a = part * (float) i;
                if (i == vrWheelPick)
                {
                    juce::Path p;
                    p.addPieSegment (juce::Rectangle<float> (2.0f * R - 12.0f, 2.0f * R - 12.0f).withCentre (c), a - 0.5f * part, a + 0.5f * part, r / R);
                    g.setColour (col::rubric);
                    g.fillPath (p);
                }
                g.setColour (col::border.withAlpha (0.7f));
                const float e = a - 0.5f * part;
                g.drawLine ({ c.getPointOnCircumference (r, e), c.getPointOnCircumference (R - 6.0f, e) }, 1.5f);
                g.setColour (i == vrWheelPick ? juce::Colours::white : col::ink);
                g.setFont (A.romanFont (30.0f));
                g.drawFittedText (names[(size_t) i], juce::Rectangle<float> (170.0f, 84.0f).withCentre (c.getPointOnCircumference (205.0f, a)).toNearestInt(), juce::Justification::centred, 2, 0.7f);
            }
            g.setColour (col::ink);
            g.drawEllipse (juce::Rectangle<float> (2.0f * R - 6.0f, 2.0f * R - 6.0f).withCentre (c), 3.0f);
            g.drawEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (c), 1.5f);
            g.setFont (A.romanFont (26.0f));
            g.drawFittedText (vrWheel == VrWheel::choreo ? rysum::tr ("Choreo") : (vrWheel == VrWheel::arrange ? rysum::tr ("Aufstellen") : rysum::tr ("Ansicht")),
                              juce::Rectangle<float> (2.0f * r - 24.0f, 60.0f).withCentre (c).toNearestInt(), juce::Justification::centred, 2, 0.6f);
            b.image = img;
            ++b.serial;
        }
        vrBoardWheel = now;
    }
    // ---- the messages: what the window says at the top
    {
        auto& b = vrBoards[VrPanel::message];
        const bool on = status.isNotEmpty() && juce::Time::getMillisecondCounterHiRes() < statusUntil;
        if (on && (status != vrBoardText || ! b.on))
        {
            juce::Image img (juce::Image::ARGB, 1024, 128, true);
            juce::Graphics g (img);
            auto area = img.getBounds().reduced (4);
            g.setColour (col::bg.withAlpha (0.85f));
            g.fillRoundedRectangle (area.toFloat(), 10.0f);
            g.setColour (col::border);
            g.drawRoundedRectangle (area.toFloat(), 10.0f, 2.0f);
            g.setColour (col::ink);
            g.setFont (A.romanFont (34.0f));
            g.drawFittedText (status, area.reduced (20, 8), juce::Justification::centred, 3, 0.6f);
            b.image = img;
            ++b.serial;
            vrBoardText = status;
            if (! b.on) facing (b, 1.6f, 0.62f, 0.56f, 0.07f);
        }
        b.on = on;
    }
    // ---- the list of the controls
    {
        auto& b = vrBoards[VrPanel::help];
        if (vrHelp && ! b.on)
        {
            struct Line { const char* key; const char* what; };
            const Line lines[] {
                { "Linker Stick", "gehen (gedr\xc3\xbc" "ckt: rennen)" },
                { "Rechter Stick", "drehen, hoch: springen / steigen, runter: sinken" },
                { "Abzug", "anklopfen \xc2\xb7 gehalten: die Pfeife klingt \xc2\xb7 dar\xc3\xbc" "berstreichen" },
                { "Griff an einer Pfeife", "nehmen (jede Hand eine), loslassen: werfen" },
                { "Griff + Abzug", "die Pfeife genau dort feststecken" },
                { "Griff in der Luft", "Magnet \xc2\xb7 Schwung: schleudern \xc2\xb7 Sto\xc3\x9f: wegdr\xc3\xbc" "cken" },
                { "Beide Griffe in der Luft", "die ganze Orgel tragen, drehen, dehnen" },
                { "A", "Druckwelle (halten: st\xc3\xa4rker)" },
                { "B", "Choreografie (halten: Figur w\xc3\xa4hlen)" },
                { "X", "Wirbelwind (halten: aufstellen)" },
                { "X + rechter Abzug", "Pfeifen w\xc3\xa4hlen" },
                { "Y", "r\xc3\xbc" "ckg\xc3\xa4ngig (halten: Ansicht)" },
                { "Rechter Stick gedr\xc3\xbc" "ckt", "VR-Taumel aus" },
                { "In die H\xc3\xa4nde klatschen", "klatschen" } };
            const int lineH = 52, n = (int) std::size (lines);
            juce::Image img (juce::Image::ARGB, 1100, n * lineH + 60, true);
            juce::Graphics g (img);
            g.setColour (col::bg.withAlpha (0.93f));
            g.fillAll();
            g.setColour (col::border);
            g.drawRect (img.getBounds().reduced (6), 2);
            for (int i = 0; i < n; ++i)
            {
                g.setColour (col::ink);
                g.setFont (A.romanFont (30.0f));
                g.drawFittedText (rysum::tr (lines[i].key), 34, 30 + i * lineH, 350, lineH, juce::Justification::centredLeft, 1, 0.6f);
                g.setColour (col::dim);
                g.setFont (A.romanFont (28.0f));
                g.drawFittedText (rysum::tr (lines[i].what), 396, 30 + i * lineH, 676, lineH, juce::Justification::centredLeft, 1, 0.6f);
            }
            b.image = img;
            ++b.serial;
            facing (b, 1.5f, 0.12f, 0.62f, 0.62f * (float) img.getHeight() / (float) img.getWidth());
        }
        b.on = vrHelp;
    }
}

/** the boards' corners as an eye sees them (for the card: with their depth, so that the writing keeps its shape) */
void WalkView::vrPlaceBoards (int e, const vr::Cam& c, float tanH, float tanV)
{
    for (int i = 0; i < VrPanel::kNum; ++i)
    {
        const auto& b = vrBoards[i];
        auto& p = vrFrame.panels[i];
        p.on = b.on;
        if (! b.on) continue;
        p.image = b.image;
        p.serial = b.serial;
        const V3 at = i == VrPanel::wheel ? b.at : b.at + vrAnchor.feet;
        for (int k = 0; k < 4; ++k)
        {
            // (top left, top right, bottom left, bottom right)
            const V3 q = at + b.right * (k % 2 == 0 ? -b.halfW : b.halfW) + b.up * (k < 2 ? b.halfH : -b.halfH) - c.eye;
            const float z = dot (q, c.fwd);
            auto* out = p.clip[e] + 4 * k;
            out[0] = dot (q, c.right) / tanH; out[1] = dot (q, c.up) / tanV; out[2] = 0.0f; out[3] = z;
        }
    }
}
} // namespace rysum::ui
