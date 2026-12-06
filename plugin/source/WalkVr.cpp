// The 3D Saal in VR: the controllers. The left stick walks (towards where the head looks), the right one turns
// in steps of 30 degrees (and, with a pipe in the hand, brings it nearer or further); the trigger knocks on the
// pipe the hand points at, the grip takes it and throws it with the hand's swing; A jumps (rises while flying),
// B sinks, X flies, Y goes through walls, pressing the left stick runs. In the headset a thin ray shows where each
// hand points.

#include "WalkView.h"
#include "Spatial.h"

namespace rysum::ui
{
namespace
{
constexpr float kRayLen = 12.0f;         // how far a hand reaches (m)
constexpr float kSnapDeg = 30.0f;
} // namespace

WalkView::VrPadNow WalkView::readVrPad()
{
    VrPadNow p;
    if (! vrNow) { vrPadSeen = false; return p; }
    const auto& pd = vrLoc.pad;
    if (! vrPadSeen)
    {
        // (presses from before VR began, or before this session, switch nothing)
        vrFlySeen = pd.flyPresses; vrNoclipSeen = pd.noclipPresses; vrCalmSeen = pd.calmPresses;
        vrPadSeen = true;
    }
    const float dead = 0.35f;
    p.f = pd.moveY > dead; p.b = pd.moveY < -dead;
    p.r = pd.moveX > dead; p.l = pd.moveX < -dead;
    p.fast = pd.run;
    p.up = pd.up; p.down = pd.down;
    if (heldStop >= 0 && vrGrabHand >= 0)
    {
        // a pipe in the hand: the right stick brings it nearer or further
        if (std::abs (pd.turnY) > dead) holdDist = juce::jlimit (0.3f, 4.0f, holdDist * std::exp (pd.turnY * 1.5f * 0.016f));
    }
    // turning in steps (smooth turning in a headset is hard on the stomach)
    if (vrTurnArmed && std::abs (pd.turnX) > 0.7f)
    {
        yaw = yawT = wrapAz (yaw + (pd.turnX > 0.0f ? -kSnapDeg : kSnapDeg));
        vrTurnArmed = false;
        pushPose();
    }
    else if (std::abs (pd.turnX) < 0.3f) vrTurnArmed = true;
    if (pd.flyPresses != vrFlySeen) { vrFlySeen = pd.flyPresses; setFlying (! flying); }
    if (pd.noclipPresses != vrNoclipSeen) { vrNoclipSeen = pd.noclipPresses; setNoclip (! noclip); }
    if (pd.calmPresses != vrCalmSeen) { vrCalmSeen = pd.calmPresses; sickCalm(); }
    return p;
}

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

void WalkView::vrHandsStep (double dt)
{
    if (! vrNow)
    {
        if (vrGrabHand >= 0) vrLetGo (false);
        for (auto& h : vrHands) h.ok = false;
        return;
    }
    const float step = (float) juce::jmax (1.0e-3, dt);
    for (int i = 0; i < 2; ++i)
    {
        auto& h = vrHands[i];
        const auto& src = vrLoc.hand[i];
        const bool was = h.ok;
        h.ok = src.active;
        if (! h.ok) { h.trigWas = h.gripWas = false; if (vrGrabHand == i) vrLetGo (false); continue; }
        h.ray = vr::toSaal (src.aim, vrAnchor);
        // (the hand's swing, for throwing)
        if (was) h.vel = h.vel * 0.5f + ((h.ray.eye - h.prev) * (1.0f / step)) * 0.5f;
        else h.vel = {};
        h.prev = h.ray.eye;
        h.stop = h.key = -1;
        h.len = kRayLen;
        float t = 0.0f;
        if (pickPipeRay (h.ray.eye, h.ray.fwd, kRayLen, h.stop, h.key, t)) h.len = t;

        // the trigger: a knock (harder the further it is pulled when it catches)
        const bool trig = src.trigger > (h.trigWas ? 0.45f : 0.75f);
        if (trig && ! h.trigWas && h.stop >= 0 && (! isSpectator() || handsMay (1)))
        {
            const auto& sh = shown[(size_t) h.stop][(size_t) h.key];
            proc.engine.playerAct (OrganEngine::Act::Strike, h.stop, h.key, { sh.c.x, sh.c.y, sh.c.z }, 0.6f + 0.6f * src.trigger);
            glow[(size_t) h.stop][(size_t) h.key] = 1.0f;
        }
        h.trigWas = trig;

        // the grip: take the pipe pointed at, let go to throw it
        const bool grip = src.squeeze > (h.gripWas ? 0.4f : 0.6f);
        if (grip && ! h.gripWas && vrGrabHand < 0 && heldStop < 0 && h.stop >= 0 && (! isSpectator() || handsMay (2)))
        {
            aimStop = h.stop; aimKey = h.key;
            vrGrabHand = i;
            setGrab (true, false);
            qWas = false;                        // (the hand holds it, not the Q key: Q not held lets nothing go)
            if (heldStop < 0) vrGrabHand = -1;
            else holdDist = juce::jlimit (0.3f, 3.0f, h.len);
        }
        else if (! grip && h.gripWas && vrGrabHand == i)
            vrLetGo (true);
        h.gripWas = grip;
    }
}

/** the pipe leaves the hand: thrown with the hand's swing (and the body's speed), or just let go */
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

/** the hands in the headset: a small block where each is, and a thin ray as far as it reaches (brighter on a pipe) */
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
    for (const auto& h : vrHands)
    {
        if (! h.ok) continue;
        const auto& c = h.ray;
        prism (c.eye - c.fwd * 0.06f, c.eye + c.fwd * 0.02f, c.right, c.up, 0.022f, 0.18f);
        prism (c.eye + c.fwd * 0.02f, c.eye + c.fwd * h.len, c.right, c.up, 0.0025f, h.stop >= 0 ? 1.1f : 0.45f);
    }
}
} // namespace rysum::ui
