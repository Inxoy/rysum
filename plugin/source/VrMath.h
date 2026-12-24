#pragma once

// VR in the Saal's terms: the headset's poses (OpenXR: x right, y up, -z forward) turned into the Saal's
// (x right, y forward, z up, yaw positive to the left), and the symmetric view drawn around each eye.

#include "Walk3D.h"
#include "VrXr.h"
#include <algorithm>
#include <cmath>

namespace rysum::vr
{
/** a vector of the headset's space in the Saal's axes: x stays, -z is forward (y), y is up (z) */
inline V3 xrToSaal (float x, float y, float z) noexcept { return { x, -z, y }; }

/** a vector turned by the pose's quaternion (in the headset's axes) */
inline void rotate (const Pose& p, float vx, float vy, float vz, float& ox, float& oy, float& oz) noexcept
{
    // v + 2 w (q x v) + 2 q x (q x v)
    const float tx = 2.0f * (p.qy * vz - p.qz * vy), ty = 2.0f * (p.qz * vx - p.qx * vz), tz = 2.0f * (p.qx * vy - p.qy * vx);
    ox = vx + p.qw * tx + (p.qy * tz - p.qz * ty);
    oy = vy + p.qw * ty + (p.qz * tx - p.qx * tz);
    oz = vz + p.qw * tz + (p.qx * ty - p.qy * tx);
}

/** turned about the Saal's vertical by yaw (degrees, positive = to the left, as the walk's yaw) */
inline V3 turnZ (V3 v, float yawDeg) noexcept
{
    const float a = yawDeg * 0.017453292519943295f, c = std::cos (a), s = std::sin (a);
    return { v.x * c - v.y * s, v.x * s + v.y * c, v.z };
}

/** the yaw (degrees, positive to the left; 0 = looking along +y) and pitch (up) of a direction in the Saal */
inline float yawOf (V3 f) noexcept { return std::atan2 (-f.x, f.y) * 57.29577951308232f; }
inline float pitchOf (V3 f) noexcept { return std::asin (std::clamp (normalised (f).z, -1.0f, 1.0f)) * 57.29577951308232f; }

/** a camera in the Saal */
struct Cam
{
    V3 eye, right, up, fwd;
};

/** where the headset is anchored in the Saal: the walking body's feet (x, y; z = the feet's height), the body's
    turn, and the headset's place and yaw when VR began (so that the view starts where the walk looked) */
struct Anchor
{
    V3 feet;
    float yaw = 0.0f;            // the body's yaw (the walk's: mouse and keys turn it)
    float refX = 0.0f, refZ = 0.0f, refYaw = 0.0f;
    float lift = 0.0f;           // added to the headset's height (a space without a floor: the ears' height)
};

inline Cam toSaal (const Pose& p, const Anchor& a) noexcept
{
    const float turn = a.yaw - a.refYaw;
    auto dir = [&] (float x, float y, float z)
    {
        float ox, oy, oz;
        rotate (p, x, y, z, ox, oy, oz);
        return turnZ (xrToSaal (ox, oy, oz), turn);
    };
    Cam c;
    c.right = dir (1.0f, 0.0f, 0.0f);
    c.up = dir (0.0f, 1.0f, 0.0f);
    c.fwd = dir (0.0f, 0.0f, -1.0f);
    const V3 rel = turnZ (xrToSaal (p.px - a.refX, p.py + a.lift, p.pz - a.refZ), turn);
    c.eye = a.feet + rel;
    return c;
}

/** the headset's yaw as the Saal counts it (for the anchor's refYaw) */
inline float headYaw (const Pose& p) noexcept
{
    float ox, oy, oz;
    rotate (p, 0.0f, 0.0f, -1.0f, ox, oy, oz);
    return yawOf (xrToSaal (ox, oy, oz));
}

/** the symmetric view around an eye's own that holds the runtime's (tangents of the half angles) */
inline void enclosing (const Fov& f, float& tanH, float& tanV) noexcept
{
    tanH = std::max (-f.l, f.r);
    tanV = std::max (-f.d, f.u);
}

/** the even view that holds both eyes' own: one size for both */
inline void enclosing (const View (&eyes)[2], float& tanH, float& tanV) noexcept
{
    float h, v;
    enclosing (eyes[0].fov, tanH, tanV);
    enclosing (eyes[1].fov, h, v);
    tanH = std::max (tanH, h);
    tanV = std::max (tanV, v);
}

/** where an eye's own view lies in the even one (w x h pixels, rows from the bottom as OpenGL counts them) */
inline void cutOut (const Fov& f, float tanH, float tanV, int w, int h, int& x0, int& y0, int& x1, int& y1) noexcept
{
    auto at = [] (float t, float half, int n) { return std::clamp ((int) std::lround ((t / half * 0.5f + 0.5f) * (float) n), 0, n); };
    x0 = at (f.l, tanH, w); x1 = at (f.r, tanH, w);
    y0 = at (f.d, tanV, h); y1 = at (f.u, tanV, h);
}

/** a point of the Saal as the eye sees it: x, y in -1 .. 1 of the symmetric view; false behind the eye */
inline bool project (const Cam& c, float tanH, float tanV, V3 p, float& x, float& y) noexcept
{
    const V3 d = p - c.eye;
    const float z = dot (d, c.fwd);
    if (z <= 1.0e-4f) return false;
    x = dot (d, c.right) / (z * tanH);
    y = dot (d, c.up) / (z * tanV);
    return true;
}
} // namespace rysum::vr
