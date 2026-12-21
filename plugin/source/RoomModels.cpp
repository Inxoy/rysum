#include "RoomModels.h"
#include "RysumBinaryData.h"
#include <array>
#include <cmath>
#include <vector>

namespace rysum
{
namespace
{
constexpr float kPi = 3.14159265f;

/** OBJ text from boxes, prisms and a few free shapes (z up, metres) */
struct Obj
{
    juce::MemoryOutputStream s;
    int n = 0; // vertices so far

    explicit Obj(const char *title)
    {
        s << "# Rysum: " << title << "\n# z up, metres\nmtllib " << builtInRoomMaterialFile() << "\n";
    }
    juce::String text()
    {
        return s.toString();
    }
    void mat(const char *name)
    {
        s << "usemtl " << name << "\n";
    }
    int v(float x, float y, float z)
    {
        s << "v " << juce::String(x, 4) << " " << juce::String(y, 4) << " " << juce::String(z, 4) << "\n";
        return ++n;
    }
    void quad(int a, int b, int c, int d)
    {
        s << "f " << a << " " << b << " " << c << " " << d << "\n";
    }
    void tri(int a, int b, int c)
    {
        s << "f " << a << " " << b << " " << c << "\n";
    }
    /** a solid with a bottom and a top of four corners each (bottom 0 .. 3 around, top 4 .. 7
     *  above them) */
    void hexa(const float p[8][3])
    {
        int i[8];
        for (int k = 0; k < 8; ++k)
            i[k] = v(p[k][0], p[k][1], p[k][2]);
        quad(i[0], i[1], i[2], i[3]);
        quad(i[4], i[5], i[6], i[7]);
        for (int k = 0; k < 4; ++k)
            quad(i[k], i[(k + 1) % 4], i[4 + (k + 1) % 4], i[4 + k]);
    }
    void box(float x0, float y0, float z0, float x1, float y1, float z1)
    {
        const float p[8][3]{{x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
                            {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}};
        hexa(p);
    }
    /** a level floor or lid */
    void slab(float x0, float y0, float x1, float y1, float z)
    {
        quad(v(x0, y0, z), v(x1, y0, z), v(x1, y1, z), v(x0, y1, z));
    }
    /** an upright prism with 'sides' sides (a round column, a well) */
    void prism(float cx, float cy, float r, float z0, float z1, int sides, float turn = 0.0f)
    {
        std::vector<int> lo, hi;
        for (int k = 0; k < sides; ++k)
        {
            const float a = turn + 2.0f * kPi * (float)k / (float)sides;
            lo.push_back(v(cx + r * std::cos(a), cy + r * std::sin(a), z0));
            hi.push_back(v(cx + r * std::cos(a), cy + r * std::sin(a), z1));
        }
        for (int k = 0; k < sides; ++k)
            quad(lo[(size_t)k], lo[(size_t)((k + 1) % sides)], hi[(size_t)((k + 1) % sides)], hi[(size_t)k]);
        const int cl = v(cx, cy, z0), ch = v(cx, cy, z1);
        for (int k = 0; k < sides; ++k)
        {
            tri(cl, lo[(size_t)k], lo[(size_t)((k + 1) % sides)]);
            tri(ch, hi[(size_t)k], hi[(size_t)((k + 1) % sides)]);
        }
    }
    /** a band between two rings (a dome's course): radius r0 at z0, r1 at z1 */
    void ring(float cx, float cy, float r0, float z0, float r1, float z1, int sides, float turn = 0.0f)
    {
        std::vector<int> lo, hi;
        for (int k = 0; k < sides; ++k)
        {
            const float a = turn + 2.0f * kPi * (float)k / (float)sides;
            lo.push_back(v(cx + r0 * std::cos(a), cy + r0 * std::sin(a), z0));
            hi.push_back(v(cx + r1 * std::cos(a), cy + r1 * std::sin(a), z1));
        }
        for (int k = 0; k < sides; ++k)
            quad(lo[(size_t)k], lo[(size_t)((k + 1) % sides)], hi[(size_t)((k + 1) % sides)], hi[(size_t)k]);
    }
    /** a level disc */
    void disc(float cx, float cy, float r, float z, int sides, float turn = 0.0f)
    {
        const int c = v(cx, cy, z);
        std::vector<int> e;
        for (int k = 0; k < sides; ++k)
        {
            const float a = turn + 2.0f * kPi * (float)k / (float)sides;
            e.push_back(v(cx + r * std::cos(a), cy + r * std::sin(a), z));
        }
        for (int k = 0; k < sides; ++k)
            tri(c, e[(size_t)k], e[(size_t)((k + 1) % sides)]);
    }
    /** a round column on a square base, with a square capital under 'top' */
    void column(float cx, float cy, float r, float top, int sides = 12)
    {
        const float b = 1.35f * r, c = 1.45f * r;
        box(cx - b, cy - b, 0.0f, cx + b, cy + b, 0.3f);
        prism(cx, cy, r, 0.3f, top - 0.4f, sides);
        box(cx - c, cy - c, top - 0.4f, cx + c, cy + c, top);
    }
    /** floor, four walls of thickness t (to height wallTop) and, if asked for, a roof over the
     *  inner room 0 .. W, 0 .. L, 0 .. H */
    void shell(float W, float L, float H, float t, bool roof, float wallTop = -1.0f)
    {
        const float top = wallTop > 0.0f ? wallTop : H;
        mat("boden");
        slab(-t, -t, W + t, L + t, 0.0f);
        mat("stein");
        box(-t, -t, 0.0f, 0.0f, L + t, top);
        box(W, -t, 0.0f, W + t, L + t, top);
        box(0.0f, -t, 0.0f, W, 0.0f, top);
        box(0.0f, L, 0.0f, W, L + t, top);
        if (roof)
        {
            mat("hell");
            box(-t, -t, H, W + t, L + t, H + 0.3f);
        }
    }
};

// ---------------------------------------------------------------------------
juce::String makeKapelle()
{
    // a small chapel: two rows of round columns carrying beams, pews left and right of the aisle,
    // steps up to the altar
    const float W = 12.0f, L = 24.0f, H = 9.0f, t = 0.4f;
    Obj o("Kapelle");
    o.mat("boden");
    o.slab(-t, -t, W + t, L + t, 0.0f);
    o.mat("stein");
    o.box(-t, -t, 0.0f, 0.0f, L + t, H);
    o.box(W, -t, 0.0f, W + t, L + t, H);
    o.box(0.0f, L, 0.0f, W, L + t, H);
    o.box(0.0f, -t, 0.0f, 5.0f, 0.0f, H); // the back wall with its doorway
    o.box(7.0f, -t, 0.0f, W, 0.0f, H);
    o.box(5.0f, -t, 3.0f, 7.0f, 0.0f, H);
    o.mat("dunkel");
    o.box(5.0f, -t, 0.0f, 7.0f, -t + 0.08f, 3.0f); // the door
    o.mat("hell");
    o.box(-t, -t, H, W + t, L + t, H + 0.3f);
    for (int i = 0; i < 4; ++i)
    {
        const float y = 4.5f + 4.5f * (float)i;
        o.mat("stein");
        o.column(2.9f, y, 0.32f, 7.0f);
        o.column(9.1f, y, 0.32f, 7.0f);
        o.box(0.0f, y - 0.3f, 0.0f, 0.25f, y + 0.3f, 8.4f); // pilasters on the walls
        o.box(W - 0.25f, y - 0.3f, 0.0f, W, y + 0.3f, 8.4f);
        o.mat("holz");
        o.box(0.0f, y - 0.2f, 8.4f, W, y + 0.2f, H); // ceiling beams
    }
    o.mat("stein");
    o.box(2.55f, 4.1f, 7.0f, 3.25f, 18.4f, 7.6f); // the beams the columns carry
    o.box(8.75f, 4.1f, 7.0f, 9.45f, 18.4f, 7.6f);
    o.mat("holz");
    for (int i = 0; i < 8; ++i)
    {
        const float y = 5.6f + 1.45f * (float)i;
        for (float x0 : {3.6f, 7.0f})
        {
            o.box(x0, y, 0.0f, x0 + 1.4f, y + 0.45f, 0.45f);        // the seat
            o.box(x0, y + 0.45f, 0.0f, x0 + 1.4f, y + 0.55f, 0.95f); // its back
        }
    }
    o.mat("hell");
    o.box(1.5f, 19.5f, 0.0f, 10.5f, L, 0.18f);
    o.box(3.0f, 20.5f, 0.18f, 9.0f, L, 0.36f);
    o.mat("stein");
    o.box(4.6f, 21.8f, 0.36f, 7.4f, 22.9f, 1.4f); // altar
    return o.text();
}

juce::String makeHallenkirche()
{
    // a hall church: a high nave between two rows of columns, lower aisles, a west gallery reached
    // by a stair along the left wall, steps up to the choir
    const float W = 21.0f, L = 40.0f, H = 15.0f, t = 0.6f;
    Obj o("Hallenkirche");
    o.shell(W, L, H, t, true);
    for (int i = 0; i < 5; ++i)
    {
        const float y = 7.5f + 6.0f * (float)i;
        o.mat("stein");
        o.column(6.5f, y, 0.55f, 10.6f, 14);
        o.column(14.5f, y, 0.55f, 10.6f, 14);
        o.mat("hell");
        o.box(7.0f, y - 0.3f, 13.8f, 14.0f, y + 0.3f, H); // arches across the nave (as beams)
    }
    o.mat("stein");
    o.box(6.0f, 0.0f, 10.6f, 7.0f, L, 12.0f); // the arcades the columns carry
    o.box(14.0f, 0.0f, 10.6f, 15.0f, L, 12.0f);
    o.mat("hell");
    o.box(0.0f, 0.0f, 12.0f, 6.0f, L, H); // above the aisles: they are lower than the nave
    o.box(15.0f, 0.0f, 12.0f, W, L, H);
    // the choir
    o.mat("hell");
    o.box(3.0f, 33.0f, 0.0f, 18.0f, L, 0.18f);
    o.box(4.5f, 34.2f, 0.18f, 16.5f, L, 0.36f);
    o.box(6.0f, 35.4f, 0.36f, 15.0f, L, 0.54f);
    o.mat("stein");
    o.box(8.5f, 37.0f, 0.54f, 12.5f, 38.2f, 1.6f);
    // the west gallery
    const float gz = 4.3f;
    o.mat("holz");
    o.box(0.0f, 0.0f, gz - 0.3f, W, 5.0f, gz);
    o.box(1.5f, 4.85f, gz, W, 5.0f, gz + 1.0f); // its balustrade (open where the stair arrives)
    o.mat("stein");
    for (float x : {3.5f, 8.5f, 12.5f, 17.5f})
        o.prism(x, 4.6f, 0.25f, 0.0f, gz - 0.3f, 10);
    // the stair: 21 steps along the left wall, up towards the back
    o.mat("holz");
    const int steps = 21;
    const float rise = gz / (float)steps, run = 0.3f;
    for (int i = 0; i < steps; ++i)
    {
        const float y1 = 5.0f + run * (float)(steps - i);
        o.box(0.0f, y1 - run, 0.0f, 1.4f, y1, rise * (float)(i + 1));
    }
    {
        // its rail (a wall that rises with the steps)
        const float ya = 5.0f, yb = 5.0f + run * (float)steps;
        const float p[8][3]{{1.4f, ya, 0.0f}, {1.5f, ya, 0.0f}, {1.5f, yb, 0.0f}, {1.4f, yb, 0.0f},
                            {1.4f, ya, gz + 1.0f}, {1.5f, ya, gz + 1.0f}, {1.5f, yb, 1.0f}, {1.4f, yb, 1.0f}};
        o.hexa(p);
    }
    return o.text();
}

juce::String makeKrypta()
{
    // a crypt: low, four by four short columns, ribs under the ceiling in both directions
    const float W = 13.0f, L = 17.0f, H = 4.2f, t = 0.7f;
    Obj o("Krypta");
    o.shell(W, L, H, t, true);
    for (int i = 0; i < 4; ++i)
    {
        const float x = 2.6f + 2.6f * (float)i, y = 3.4f + 3.4f * (float)i;
        o.mat("dunkel");
        o.box(x - 0.3f, 0.0f, 3.5f, x + 0.3f, L, H);
        o.box(0.0f, y - 0.3f, 3.5f, W, y + 0.3f, H);
        o.mat("stein");
        for (int j = 0; j < 4; ++j)
            o.column(x, 3.4f + 3.4f * (float)j, 0.38f, 3.5f, 10);
    }
    o.mat("hell");
    o.box(5.6f, 15.0f, 0.0f, 7.4f, 16.2f, 0.95f); // a tomb
    o.box(5.5f, 14.9f, 0.95f, 7.5f, 16.3f, 1.1f);
    return o.text();
}

juce::String makeRotunde()
{
    // a round hall: a ring of eight columns carrying a ring of beams, a dome above
    const float R = 9.0f, t = 0.7f, wallTop = 9.5f;
    const int sides = 20;
    const float cx = R, cy = R;
    Obj o("Rotunde");
    o.mat("boden");
    o.disc(cx, cy, R + t, 0.0f, sides);
    o.mat("stein");
    auto segment = [&](float r0, float r1, float a0, float a1, float z0, float z1)
    {
        const float p[8][3]{{cx + r0 * std::cos(a0), cy + r0 * std::sin(a0), z0},
                            {cx + r1 * std::cos(a0), cy + r1 * std::sin(a0), z0},
                            {cx + r1 * std::cos(a1), cy + r1 * std::sin(a1), z0},
                            {cx + r0 * std::cos(a1), cy + r0 * std::sin(a1), z0},
                            {cx + r0 * std::cos(a0), cy + r0 * std::sin(a0), z1},
                            {cx + r1 * std::cos(a0), cy + r1 * std::sin(a0), z1},
                            {cx + r1 * std::cos(a1), cy + r1 * std::sin(a1), z1},
                            {cx + r0 * std::cos(a1), cy + r0 * std::sin(a1), z1}};
        o.hexa(p);
    };
    for (int k = 0; k < sides; ++k)
        segment(R, R + t, 2.0f * kPi * (float)k / (float)sides, 2.0f * kPi * (float)(k + 1) / (float)sides,
                0.0f, wallTop);
    for (int k = 0; k < 8; ++k)
    {
        const float a = 2.0f * kPi * ((float)k + 0.5f) / 8.0f, b = 2.0f * kPi * ((float)k + 1.5f) / 8.0f;
        o.mat("stein");
        o.column(cx + 5.6f * std::cos(a), cy + 5.6f * std::sin(a), 0.45f, 7.6f);
        o.mat("hell");
        segment(5.25f, 5.95f, a, b, 7.6f, 8.4f);
    }
    o.mat("hell");
    o.ring(cx, cy, R, wallTop, 7.6f, 12.2f, sides);
    o.ring(cx, cy, 7.6f, 12.2f, 4.8f, 14.2f, sides);
    o.ring(cx, cy, 4.8f, 14.2f, 1.6f, 15.2f, sides);
    o.disc(cx, cy, 1.6f, 15.2f, sides);
    return o.text();
}

juce::String makeKreuzgang()
{
    // a cloister: a covered walk around a court, pillars and a low wall between walk and court
    // (one bay open on every side), the court's walls rising above the walk, a well
    const float S = 24.0f, t = 0.5f, w = 3.6f, walkH = 5.0f, top = 9.0f;
    Obj o("Kreuzgang");
    o.shell(S, S, top, t, false);
    o.mat("holz");
    o.box(0.0f, 0.0f, walkH, S, w, walkH + 0.3f); // the ceiling of the walk
    o.box(0.0f, S - w, walkH, S, S, walkH + 0.3f);
    o.box(0.0f, w, walkH, w, S - w, walkH + 0.3f);
    o.box(S - w, w, walkH, S, S - w, walkH + 0.3f);
    const float a = w, b = S - w, bay = (b - a) / 6.0f;
    o.mat("stein");
    // the court's walls above the arcades
    o.box(a, a, 4.2f, b, a + 0.5f, top);
    o.box(a, b - 0.5f, 4.2f, b, b, top);
    o.box(a, a + 0.5f, 4.2f, a + 0.5f, b - 0.5f, top);
    o.box(b - 0.5f, a + 0.5f, 4.2f, b, b - 0.5f, top);
    for (int i = 0; i <= 6; ++i)
    {
        const float q = a + bay * (float)i;
        const float lo = juce::jlimit(a, b - 0.5f, q - 0.25f);
        o.mat("stein");
        o.box(lo, a, 0.0f, lo + 0.5f, a + 0.5f, 4.2f); // pillars: south, north, west, east
        o.box(lo, b - 0.5f, 0.0f, lo + 0.5f, b, 4.2f);
        if (i > 0 && i < 6)
        {
            o.box(a, lo, 0.0f, a + 0.5f, lo + 0.5f, 4.2f);
            o.box(b - 0.5f, lo, 0.0f, b, lo + 0.5f, 4.2f);
        }
        if (i < 6 && i != 2)
        {
            // the low wall of this bay (bay 2 is the way into the court)
            o.mat("hell");
            const float q0 = q + 0.25f, q1 = q + bay - 0.25f;
            o.box(q0, a + 0.1f, 0.0f, q1, a + 0.4f, 0.6f);
            o.box(q0, b - 0.4f, 0.0f, q1, b - 0.1f, 0.6f);
            o.box(a + 0.1f, q0, 0.0f, a + 0.4f, q1, 0.6f);
            o.box(b - 0.4f, q0, 0.0f, b - 0.1f, q1, 0.6f);
        }
    }
    o.mat("hell");
    o.prism(12.0f, 16.5f, 1.1f, 0.0f, 0.9f, 10); // the well
    o.mat("dunkel");
    o.disc(12.0f, 16.5f, 0.85f, 0.905f, 10);
    return o.text();
}

juce::String makeTreppenturm()
{
    // a stair tower: five flights along the walls, one above the other, up to a landing 20 m
    // above the floor - the listener climbs, and hears the room from up there
    const float S = 9.0f, H = 23.0f, t = 0.8f, w = 1.5f, rise = 0.2f, run = 0.3f;
    const int steps = 20;
    Obj o("Treppenturm");
    o.shell(S, S, H, t, true);
    // flight k: where it starts (the inner corner of its first step), which way it goes, and
    // which way its wall lies
    struct Flight
    {
        float x, y;
        int dx, dy, wx, wy;
    };
    const Flight fl[4]{{w, w, 0, 1, -1, 0}, {w, S - w, 1, 0, 0, 1}, {S - w, S - w, 0, -1, 1, 0}, {S - w, w, -1, 0, 0, -1}};
    for (int k = 0; k < 5; ++k)
    {
        const auto &f = fl[k % 4];
        const float z0 = 4.0f * (float)k;
        o.mat("holz");
        for (int i = 0; i < steps; ++i)
        {
            const float a0 = run * (float)i, a1 = run * (float)(i + 1), z = z0 + rise * (float)(i + 1);
            const float xa = f.x + (float)f.dx * a0, xb = f.x + (float)f.dx * a1 + (float)f.wx * w,
                        ya = f.y + (float)f.dy * a0, yb = f.y + (float)f.dy * a1 + (float)f.wy * w;
            o.box(juce::jmin(xa, xb), juce::jmin(ya, yb), k == 0 ? 0.0f : z - rise, juce::jmax(xa, xb),
                  juce::jmax(ya, yb), z);
        }
        {
            // the rail on the open side, rising with the steps
            const float len = run * (float)steps, th = 0.08f;
            const float ax = f.x, ay = f.y, bx = f.x + (float)f.dx * len, by = f.y + (float)f.dy * len;
            const float ox = -(float)f.wx * th, oy = -(float)f.wy * th;
            const float za = z0, zb = z0 + rise * (float)steps;
            const float p[8][3]{{ax, ay, za - 0.2f}, {ax + ox, ay + oy, za - 0.2f}, {bx + ox, by + oy, zb - 0.2f}, {bx, by, zb - 0.2f},
                                {ax, ay, za + 1.0f}, {ax + ox, ay + oy, za + 1.0f}, {bx + ox, by + oy, zb + 1.0f}, {bx, by, zb + 1.0f}};
            o.mat("dunkel");
            o.hexa(p);
        }
        {
            // the landing in the corner the flight arrives at
            const auto &g = fl[(k + 1) % 4];
            const float zl = z0 + rise * (float)steps;
            const float x0 = g.x + (float)g.wx * w, y0 = g.y + (float)g.wy * w;
            const float x1 = g.x - (float)g.dx * w, y1 = g.y - (float)g.dy * w;
            o.mat("holz");
            o.box(juce::jmin(x0, x1), juce::jmin(y0, y1), zl - 0.2f, juce::jmax(x0, x1), juce::jmax(y0, y1), zl);
        }
    }
    // the top landing's rail (towards the well of the stair)
    o.mat("dunkel");
    o.box(w, S - w, 20.0f, w + 0.08f, S, 21.0f);
    return o.text();
}

// ---------------------------------------------------------------------------
// the cathedral: helpers for pointed arches, vaults, ribs and windows
struct P3
{
    float x, y, z;
};

/** a pointed arch of half-span w rising R above its springing (R >= w; R == w: round), at |u| from its middle */
float pointed(float u, float w, float R)
{
    R = juce::jmax(R, w);
    const float x0 = (w * w - R * R) / (2.0f * w), rho = w - x0, a = std::abs(u) - x0;
    return std::sqrt(juce::jmax(0.0f, rho * rho - a * a));
}

struct Cathedral
{
    Obj &o;

    void face(std::initializer_list<P3> ps)
    {
        std::vector<int> id;
        for (const auto &p : ps)
            id.push_back(o.v(p.x, p.y, p.z));
        if (id.size() == 3)
            o.tri(id[0], id[1], id[2]);
        else
            o.quad(id[0], id[1], id[2], id[3]);
    }

    /** an upright prism (only the caps asked for) */
    void prism(float cx, float cy, float r, float z0, float z1, int sides, bool bottom, bool top, float turn = 0.0f)
    {
        std::vector<int> lo, hi;
        for (int k = 0; k < sides; ++k)
        {
            const float a = turn + 2.0f * kPi * (float)k / (float)sides;
            lo.push_back(o.v(cx + r * std::cos(a), cy + r * std::sin(a), z0));
            hi.push_back(o.v(cx + r * std::cos(a), cy + r * std::sin(a), z1));
        }
        for (int k = 0; k < sides; ++k)
            o.quad(lo[(size_t)k], lo[(size_t)((k + 1) % sides)], hi[(size_t)((k + 1) % sides)], hi[(size_t)k]);
        if (bottom)
        {
            const int c = o.v(cx, cy, z0);
            for (int k = 0; k < sides; ++k)
                o.tri(c, lo[(size_t)k], lo[(size_t)((k + 1) % sides)]);
        }
        if (top)
        {
            const int c = o.v(cx, cy, z1);
            for (int k = 0; k < sides; ++k)
                o.tri(c, hi[(size_t)k], hi[(size_t)((k + 1) % sides)]);
        }
    }

    /** a clustered pier: plinth, a core with four shafts, a capital at 'cap'; 'up' (a direction, or 0/0)
     *  carries one shaft on up to 'vault' where the ribs spring */
    void pier(float cx, float cy, float r, float cap, float vault, float upx, float upy, float upx2 = 0.0f,
              float upy2 = 0.0f)
    {
        o.mat("stein");
        prism(cx, cy, r * 1.5f, 0.0f, 0.55f, 8, false, true, kPi / 8.0f);
        prism(cx, cy, r, 0.55f, cap - 0.5f, 8, false, false, kPi / 8.0f);
        for (int k = 0; k < 4; ++k)
        {
            const float a = kPi * 0.5f * (float)k;
            prism(cx + r * std::cos(a), cy + r * std::sin(a), 0.3f * r, 0.55f, cap - 0.5f, 4, false, false, kPi / 4.0f);
        }
        o.mat("rippe");
        prism(cx, cy, r * 1.45f, cap - 0.5f, cap, 8, true, true, kPi / 8.0f);
        o.mat("stein");
        for (auto [ux, uy] : {std::pair<float, float>{upx, upy}, {upx2, upy2}})
            if (ux != 0.0f || uy != 0.0f)
            {
                const float sx = cx + ux * r * 1.05f, sy = cy + uy * r * 1.05f;
                prism(sx, sy, 0.3f * r, cap, vault - 0.35f, 4, false, false, kPi / 4.0f);
                o.mat("rippe");
                prism(sx, sy, 0.55f * r, vault - 0.35f, vault, 6, true, true);
                o.mat("stein");
            }
    }

    /** a vault cell: the triangle centre - a - b, meshed k along a..b and m from the centre, its height
     *  from 'z' (shared edges get the same points, so no cracks) */
    template <typename Z>
    void cell(float cx, float cy, float ax, float ay, float bx, float by, int k, int m, Z z)
    {
        std::vector<int> prev{o.v(cx, cy, z(cx, cy))};
        for (int j = 1; j <= m; ++j)
        {
            std::vector<int> row;
            const float f = (float)j / (float)m;
            for (int i = 0; i <= k; ++i)
            {
                const float g = (float)i / (float)k;
                const float x = cx + f * (ax + g * (bx - ax) - cx), y = cy + f * (ay + g * (by - ay) - cy);
                row.push_back(o.v(x, y, z(x, y)));
            }
            for (int i = 0; i < k; ++i)
            {
                if (j == 1)
                    o.tri(prev[0], row[(size_t)i], row[(size_t)i + 1]);
                else
                    o.quad(prev[(size_t)i], prev[(size_t)i + 1], row[(size_t)i + 1], row[(size_t)i]);
            }
            prev = row;
        }
    }

    /** a rib under a vault: a band along points on the vault's surface, 'w' wide, hanging 'd' below it */
    void rib(const std::vector<P3> &pts, float w, float d)
    {
        for (size_t i = 0; i + 1 < pts.size(); ++i)
        {
            const auto &a = pts[i], &b = pts[i + 1];
            float dx = b.x - a.x, dy = b.y - a.y;
            const float l = std::sqrt(dx * dx + dy * dy);
            if (l < 1.0e-5f)
                continue;
            dx /= l;
            dy /= l;
            const float px = -dy * 0.5f * w, py = dx * 0.5f * w;
            const P3 a0{a.x + px, a.y + py, a.z + 0.05f}, a1{a.x - px, a.y - py, a.z + 0.05f},
                b0{b.x + px, b.y + py, b.z + 0.05f}, b1{b.x - px, b.y - py, b.z + 0.05f};
            // (a chamfered rib: two faces meeting in an edge below the middle)
            const P3 ac{a.x, a.y, a.z - d}, bc{b.x, b.y, b.z - d};
            face({a0, b0, bc, ac});
            face({a1, b1, bc, ac});
        }
    }
    template <typename Z>
    std::vector<P3> line(float ax, float ay, float bx, float by, int n, Z z)
    {
        std::vector<P3> p;
        for (int i = 0; i <= n; ++i)
        {
            const float f = (float)i / (float)n, x = ax + f * (bx - ax), y = ay + f * (by - ay);
            p.push_back({x, y, z(x, y)});
        }
        return p;
    }

    /** a quadripartite bay over the rectangle x0..x1, y0..y1: two pointed barrels crossing (their groins
     *  along the diagonals), springing at s, its crown r higher; diagonal and transverse ribs */
    void bay(float x0, float y0, float x1, float y1, float s, float r, int k, int m, float ribW, bool ribX0,
             bool ribX1, bool ribY0, bool ribY1)
    {
        const float cx = 0.5f * (x0 + x1), cy = 0.5f * (y0 + y1), wx = 0.5f * (x1 - x0), wy = 0.5f * (y1 - y0);
        auto z = [=](float x, float y) { return s + juce::jmax(pointed(x - cx, wx, r), pointed(y - cy, wy, r)); };
        o.mat("gewoelbe");
        cell(cx, cy, x0, y0, x1, y0, k, m, z);
        cell(cx, cy, x1, y0, x1, y1, k, m, z);
        cell(cx, cy, x1, y1, x0, y1, k, m, z);
        cell(cx, cy, x0, y1, x0, y0, k, m, z);
        o.mat("rippe");
        for (auto [ax, ay] : {std::pair<float, float>{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}})
            rib(line(ax, ay, cx, cy, m, z), ribW, 1.6f * ribW);
        // (transverse ribs across x at y0 / y1, wall ribs along y at x0 / x1, where asked)
        if (ribY0)
            rib(line(x0, y0, x1, y0, k, z), ribW * 1.3f, 2.0f * ribW);
        if (ribY1)
            rib(line(x0, y1, x1, y1, k, z), ribW * 1.3f, 2.0f * ribW);
        if (ribX0)
            rib(line(x0, y0, x0, y1, k, z), ribW, 1.4f * ribW);
        if (ribX1)
            rib(line(x1, y0, x1, y1, k, z), ribW, 1.4f * ribW);
    }

    /** an upright wall from a to b (plan), 't' thick about that line, from a lower edge bottom(s) (s = 0 .. 1
     *  along it) up to 'top', in 'n' slices */
    template <typename B>
    void wall(float ax, float ay, float bx, float by, float t, float top, int n, B bottom)
    {
        const float l = std::sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
        const float nx = -(by - ay) / l * 0.5f * t, ny = (bx - ax) / l * 0.5f * t;
        for (int i = 0; i < n; ++i)
        {
            const float s0 = (float)i / (float)n, s1 = (float)(i + 1) / (float)n;
            const float x0 = ax + s0 * (bx - ax), y0 = ay + s0 * (by - ay), x1 = ax + s1 * (bx - ax), y1 = ay + s1 * (by - ay);
            const float z0 = bottom(s0), z1 = bottom(s1);
            const float p[8][3]{{x0 + nx, y0 + ny, z0}, {x1 + nx, y1 + ny, z1}, {x1 - nx, y1 - ny, z1}, {x0 - nx, y0 - ny, z0},
                                {x0 + nx, y0 + ny, top},  {x1 + nx, y1 + ny, top},  {x1 - nx, y1 - ny, top},  {x0 - nx, y0 - ny, top}};
            o.hexa(p);
        }
    }
    void solidWall(float ax, float ay, float bx, float by, float t, float z0, float top)
    {
        wall(ax, ay, bx, by, t, top, 1, [z0](float) { return z0; });
    }
    /** a wall carried on a pointed arch: the opening from a to b, springing at 's', its crown 'r' higher */
    void arcadeWall(float ax, float ay, float bx, float by, float t, float top, float s, float r, int n = 6)
    {
        const float l = std::sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
        wall(ax, ay, bx, by, t, top, n, [=](float f) { return s + pointed((f - 0.5f) * l, 0.5f * l, r); });
    }

    /** a frame in a wall's face: 'o' the point at the face, 'u' along it, 'in' into the room */
    struct Frame
    {
        float ox, oy, ux, uy, nx, ny;
        P3 at(float u, float z, float n) const
        {
            return {ox + ux * u + nx * n, oy + uy * u + ny * n, z};
        }
    };
    /** a lancet window (glass, a mullion and a dark frame) in the face, its middle at u, sill z0, springing zs */
    void lancet(const Frame &f, float u, float w, float z0, float zs, const char *glass, bool mullion = true)
    {
        const int k = 4;
        auto topAt = [&](float du) { return zs + pointed(du, w, 1.7320508f * w); };
        o.mat("dunkel");
        {
            const float b = 0.16f; // the frame: a little bigger, behind the glass
            for (int i = 0; i < k; ++i)
            {
                const float a0 = -w - b + (2.0f * (w + b)) * (float)i / (float)k, a1 = -w - b + (2.0f * (w + b)) * (float)(i + 1) / (float)k;
                auto t = [&](float du) { return zs + pointed(du, w + b, 1.7320508f * (w + b)); };
                face({f.at(u + a0, z0 - b, 0.02f), f.at(u + a1, z0 - b, 0.02f), f.at(u + a1, t(a1), 0.02f), f.at(u + a0, t(a0), 0.02f)});
            }
        }
        o.mat(glass);
        for (int i = 0; i < k; ++i)
        {
            const float a0 = -w + 2.0f * w * (float)i / (float)k, a1 = -w + 2.0f * w * (float)(i + 1) / (float)k;
            face({f.at(u + a0, z0, 0.04f), f.at(u + a1, z0, 0.04f), f.at(u + a1, topAt(a1), 0.04f), f.at(u + a0, topAt(a0), 0.04f)});
        }
        if (mullion)
        {
            o.mat("stein");
            const float m = juce::jmax(0.06f, 0.07f * w);
            face({f.at(u - m, z0, 0.07f), f.at(u + m, z0, 0.07f), f.at(u + m, topAt(0.0f), 0.07f), f.at(u - m, topAt(0.0f), 0.07f)});
            // a transom
            const float zt = z0 + 0.55f * (zs - z0);
            face({f.at(u - w, zt - m, 0.07f), f.at(u + w, zt - m, 0.07f), f.at(u + w, zt + m, 0.07f), f.at(u - w, zt + m, 0.07f)});
        }
    }
    /** a rose window: rings of glass, petals, tracery, a stone frame */
    void rose(const Frame &f, float zc, float R)
    {
        const int n = 16;
        const float rr[5]{0.0f, 0.22f * R, 0.5f * R, 0.82f * R, R};
        const char *ringGlass[4]{"glas_gold", "glas_blau", "glas_rot", "glas_blau"};
        auto pt = [&](float r, float a, float d) { return f.at(r * std::cos(a), zc + r * std::sin(a), d); };
        o.mat("dunkel");
        for (int k = 0; k < n; ++k)
        {
            const float a0 = 2.0f * kPi * (float)k / (float)n, a1 = 2.0f * kPi * (float)(k + 1) / (float)n;
            face({pt(R, a0, 0.02f), pt(R + 0.45f, a0, 0.02f), pt(R + 0.45f, a1, 0.02f), pt(R, a1, 0.02f)});
        }
        for (int b = 0; b < 4; ++b)
            for (int k = 0; k < n; ++k)
            {
                const float a0 = 2.0f * kPi * (float)k / (float)n, a1 = 2.0f * kPi * (float)(k + 1) / (float)n;
                o.mat(b == 2 ? (k % 2 == 0 ? "glas_rot" : "glas_gold") : ringGlass[b]);
                if (b == 0)
                    face({pt(0.0f, 0.0f, 0.04f), pt(rr[1], a0, 0.04f), pt(rr[1], a1, 0.04f)});
                else
                    face({pt(rr[b], a0, 0.04f), pt(rr[b + 1], a0, 0.04f), pt(rr[b + 1], a1, 0.04f), pt(rr[b], a1, 0.04f)});
            }
        o.mat("stein");
        for (int k = 0; k < n; ++k)
        {
            // the spokes, and a ring of stone between the rings of glass
            const float a = 2.0f * kPi * (float)k / (float)n, da = 0.018f * kPi;
            face({pt(rr[1], a - da * 2.0f, 0.07f), pt(R, a - da, 0.07f), pt(R, a + da, 0.07f), pt(rr[1], a + da * 2.0f, 0.07f)});
            const float a1 = 2.0f * kPi * (float)(k + 1) / (float)n;
            for (int b : {1, 3})
                face({pt(rr[b] - 0.07f, a, 0.07f), pt(rr[b] + 0.07f, a, 0.07f), pt(rr[b] + 0.07f, a1, 0.07f), pt(rr[b] - 0.07f, a1, 0.07f)});
        }
    }
};

juce::String makeKathedrale()
{
    // A Gothic cathedral, cruciform: a nave of seven bays between aisles, a transept with a rose window at
    // each end and one over the west door, a choir of three bays and an apse with an ambulatory round it.
    // Clustered piers carry pointed arcades; above them a triforium (blind arches) and a clerestory of
    // paired lancets; quadripartite rib vaults, 31 m high in the nave and 14 m over the aisles. A west
    // gallery with an organ, pews, a pulpit, choir stalls and the high altar up three steps.
    const float cx = 19.8f;                         // the middle of the nave
    const float nw = 7.0f, aw = 6.0f, wt = 0.8f;    // half the nave's width, an aisle's width, the walls
    const float xa0 = cx - nw - aw, xn0 = cx - nw, xn1 = cx + nw, xa1 = cx + nw + aw; // 6.8, 12.8, 26.8, 32.8
    const float yW = 1.6f, yT0 = 46.0f, yT1 = 58.0f, yA = 76.0f; // west face, transept, the apse's centre
    const float bayN = (yT0 - yW) / 7.0f, bayC = (yA - yT1) / 3.0f;
    const float sA = 10.0f, rA = 4.0f;   // aisle vaults: springing, rise
    const float sN = 24.0f, rN = 7.0f;   // high vaults
    const float arc = 3.5f;              // the arcades' rise above the capitals (at sA)
    const float topN = 31.9f, topA = 14.7f, lid = 0.3f;
    const float Ri = 7.0f, Ro = 13.0f;   // the apse's piers, the ambulatory's outer wall
    const int apseSeg = 5;

    Obj o("Kathedrale");
    Cathedral c{o};
    using Frame = Cathedral::Frame;

    // ---- floors: tiles in the nave, plain stone elsewhere
    o.mat("boden");
    o.slab(xa0 - wt, 0.0f, xn0, yT0 - wt, 0.0f);
    o.slab(xn1, 0.0f, xa1 + wt, yT0 - wt, 0.0f);
    o.slab(xn0, 0.0f, xn1, yW, 0.0f);
    o.slab(0.0f, yT0 - wt, 2.0f * cx, yT1 + wt, 0.0f);
    o.slab(xa0 - wt, yT1 + wt, xa1 + wt, yA, 0.0f);
    {
        const int nx = 8, ny = 24;
        const float tx = (xn1 - xn0) / (float)nx, ty = (yT0 - wt - yW) / (float)ny;
        for (int i = 0; i < nx; ++i)
            for (int j = 0; j < ny; ++j)
            {
                o.mat((i + j) % 2 == 0 ? "boden" : "boden_hell");
                o.slab(xn0 + tx * (float)i, yW + ty * (float)j, xn0 + tx * (float)(i + 1), yW + ty * (float)(j + 1), 0.0f);
            }
    }
    {
        // the apse and the ambulatory: half a polygon
        o.mat("boden");
        const int cen = o.v(cx, yA, 0.0f);
        std::vector<int> e;
        for (int k = 0; k <= apseSeg * 2; ++k)
        {
            const float a = kPi * (float)k / (float)(apseSeg * 2);
            e.push_back(o.v(cx + (Ro + wt) * std::cos(a) / std::cos(kPi / (float)(apseSeg * 2)) , yA + (Ro + wt) * std::sin(a) / std::cos(kPi / (float)(apseSeg * 2)), 0.0f));
        }
        for (size_t k = 0; k + 1 < e.size(); ++k)
            o.tri(cen, e[k], e[k + 1]);
    }

    // ---- the outer walls
    o.mat("stein");
    // west front: the aisles' ends low, the nave's high
    c.solidWall(xa0 - wt, 0.5f * yW, xn0 - 0.4f, 0.5f * yW, yW, 0.0f, topA + lid);
    c.solidWall(xn1 + 0.4f, 0.5f * yW, xa1 + wt, 0.5f * yW, yW, 0.0f, topA + lid);
    c.solidWall(xn0 - 0.4f, 0.5f * yW, xn1 + 0.4f, 0.5f * yW, yW, 0.0f, topN + lid);
    // the aisles' outer walls (nave and choir)
    for (float x : {xa0 - 0.5f * wt, xa1 + 0.5f * wt})
    {
        c.solidWall(x, yW, x, yT0 - wt, wt, 0.0f, topA + lid);
        c.solidWall(x, yT1 + wt, x, yA, wt, 0.0f, topA + lid);
    }
    // the transept: its ends, and its west and east walls (over the aisles carried on the aisles' arches)
    c.solidWall(0.5f * wt, yT0 - wt, 0.5f * wt, yT1 + wt, wt, 0.0f, topN + lid);
    c.solidWall(2.0f * cx - 0.5f * wt, yT0 - wt, 2.0f * cx - 0.5f * wt, yT1 + wt, wt, 0.0f, topN + lid);
    for (float y : {yT0 - 0.5f * wt, yT1 + 0.5f * wt})
    {
        c.solidWall(0.0f, y, xa0, y, wt, 0.0f, topN + lid);
        c.solidWall(2.0f * cx, y, xa1, y, wt, 0.0f, topN + lid);
        c.arcadeWall(xa0, y, xn0, y, wt, topN + lid, sA, rA);
        c.arcadeWall(xn1, y, xa1, y, wt, topN + lid, sA, rA);
    }
    // the nave's and the choir's walls: arcades, then triforium and clerestory
    for (float x : {xn0, xn1})
    {
        for (int b = 0; b < 7; ++b)
            c.arcadeWall(x, yW + bayN * (float)b, x, yW + bayN * (float)(b + 1), wt, topN + lid, sA, arc);
        for (int b = 0; b < 3; ++b)
            c.arcadeWall(x, yT1 + bayC * (float)b, x, yT1 + bayC * (float)(b + 1), wt, topN + lid, sA, arc);
    }
    // the apse: arcades between its piers, the ambulatory's wall round it
    auto apseP = [&](float r, int k)
    {
        const float a = kPi * (float)k / (float)apseSeg;
        return std::pair<float, float>{cx + r * std::cos(a), yA + r * std::sin(a)};
    };
    for (int k = 0; k < apseSeg; ++k)
    {
        const auto a = apseP(Ri, k), b = apseP(Ri, k + 1);
        c.arcadeWall(b.first, b.second, a.first, a.second, wt, topN + lid, sA, arc, 5);
        const auto p0 = apseP(Ro, k), p1 = apseP(Ro, k + 1), q0 = apseP(Ro + wt, k), q1 = apseP(Ro + wt, k + 1);
        const float p[8][3]{{p0.first, p0.second, 0.0f}, {p1.first, p1.second, 0.0f}, {q1.first, q1.second, 0.0f}, {q0.first, q0.second, 0.0f},
                            {p0.first, p0.second, topA + lid}, {p1.first, p1.second, topA + lid}, {q1.first, q1.second, topA + lid}, {q0.first, q0.second, topA + lid}};
        o.hexa(p);
    }

    // ---- the lids over the vaults (closing the room above)
    o.mat("hell");
    o.box(xn0 - 0.4f, 0.0f, topN, xn1 + 0.4f, yT0 - wt, topN + lid);
    o.box(0.0f, yT0 - wt, topN, 2.0f * cx, yT1 + wt, topN + lid);
    o.box(xn0 - 0.4f, yT1 + wt, topN, xn1 + 0.4f, yA, topN + lid);
    o.box(xa0 - wt, 0.0f, topA, xn0 - 0.4f, yT0 - wt, topA + lid);
    o.box(xn1 + 0.4f, 0.0f, topA, xa1 + wt, yT0 - wt, topA + lid);
    o.box(xa0 - wt, yT1 + wt, topA, xn0 - 0.4f, yA, topA + lid);
    o.box(xn1 + 0.4f, yT1 + wt, topA, xa1 + wt, yA, topA + lid);
    {
        const int hiC = o.v(cx, yA, topN + lid);
        for (int k = 0; k < apseSeg; ++k)
        {
            const auto a = apseP(Ri + 0.8f, k), b = apseP(Ri + 0.8f, k + 1);
            o.tri(hiC, o.v(a.first, a.second, topN + lid), o.v(b.first, b.second, topN + lid));
            const auto ai = apseP(Ri, k), bi = apseP(Ri, k + 1), ao = apseP(Ro + wt, k), bo = apseP(Ro + wt, k + 1);
            o.quad(o.v(ai.first, ai.second, topA + lid), o.v(bi.first, bi.second, topA + lid), o.v(bo.first, bo.second, topA + lid),
                   o.v(ao.first, ao.second, topA + lid));
        }
    }

    // ---- the vaults
    for (int b = 0; b < 7; ++b)
    {
        const float y0 = yW + bayN * (float)b, y1 = y0 + bayN;
        c.bay(xn0, y0, xn1, y1, sN, rN, 6, 4, 0.32f, false, false, b == 0, true);
        c.bay(xa0, y0, xn0, y1, sA, rA, 4, 3, 0.22f, false, false, b == 0, true);
        c.bay(xn1, y0, xa1, y1, sA, rA, 4, 3, 0.22f, false, false, b == 0, true);
    }
    c.bay(xn0, yT0, xn1, yT1, sN, rN, 6, 4, 0.36f, true, true, false, true); // the crossing
    c.bay(wt, yT0, xn0, yT1, sN, rN, 6, 4, 0.32f, true, false, false, false); // the transept's arms
    c.bay(xn1, yT0, 2.0f * cx - wt, yT1, sN, rN, 6, 4, 0.32f, false, true, false, false);
    for (int b = 0; b < 3; ++b)
    {
        const float y0 = yT1 + bayC * (float)b, y1 = y0 + bayC;
        c.bay(xn0, y0, xn1, y1, sN, rN, 6, 4, 0.32f, false, false, false, true);
        c.bay(xa0, y0, xn0, y1, sA, rA, 4, 3, 0.22f, false, false, b == 0, true);
        c.bay(xn1, y0, xa1, y1, sA, rA, 4, 3, 0.22f, false, false, b == 0, true);
    }
    {
        // the apse: a ribbed half dome, its ribs from the keystone down to the piers
        auto dome = [=](float x, float y)
        {
            const float r = std::sqrt((x - cx) * (x - cx) + (y - yA) * (y - yA));
            return sN + pointed(juce::jmin(r, Ri), Ri, rN);
        };
        o.mat("gewoelbe");
        for (int k = 0; k < apseSeg; ++k)
        {
            const auto a = apseP(Ri, k), b = apseP(Ri, k + 1);
            c.cell(cx, yA, a.first, a.second, b.first, b.second, 4, 4, dome);
        }
        o.mat("rippe");
        for (int k = 1; k < apseSeg; ++k)
        {
            const auto a = apseP(Ri, k);
            c.rib(c.line(cx, yA, a.first, a.second, 6, dome), 0.32f, 0.5f);
        }
        // the ambulatory: a groined vault in each segment (a quadrilateral, mapped)
        for (int k = 0; k < apseSeg; ++k)
        {
            const auto i0 = apseP(Ri, k), i1 = apseP(Ri, k + 1), o0 = apseP(Ro, k), o1 = apseP(Ro, k + 1);
            const float mx = 0.25f * (i0.first + i1.first + o0.first + o1.first), my = 0.25f * (i0.second + i1.second + o0.second + o1.second);
            // in the segment: s across (from one radial edge to the next), t outwards; height from both
            auto st = [=](float x, float y, float &s, float &t)
            {
                const float r = std::sqrt((x - cx) * (x - cx) + (y - yA) * (y - yA));
                const float a = std::atan2(y - yA, x - cx), a0 = kPi * (float)k / (float)apseSeg, a1 = kPi * (float)(k + 1) / (float)apseSeg;
                s = juce::jlimit(-1.0f, 1.0f, 2.0f * (a - a0) / (a1 - a0) - 1.0f);
                // (r measured as the segment's edges have it: a straight line between the corners)
                const float rc = r * std::cos(a - 0.5f * (a0 + a1)) / std::cos(0.5f * (a1 - a0));
                t = juce::jlimit(-1.0f, 1.0f, 2.0f * (juce::jlimit(Ri, Ro, rc) - Ri) / (Ro - Ri) - 1.0f);
            };
            auto z = [=](float x, float y)
            {
                float s, t;
                st(x, y, s, t);
                return sA + juce::jmax(pointed(s * 0.5f * (Ro - Ri), 0.5f * (Ro - Ri), rA), pointed(t * 0.5f * (Ro - Ri), 0.5f * (Ro - Ri), rA));
            };
            o.mat("gewoelbe");
            c.cell(mx, my, i0.first, i0.second, i1.first, i1.second, 3, 3, z);
            c.cell(mx, my, i1.first, i1.second, o1.first, o1.second, 3, 3, z);
            c.cell(mx, my, o1.first, o1.second, o0.first, o0.second, 3, 3, z);
            c.cell(mx, my, o0.first, o0.second, i0.first, i0.second, 3, 3, z);
            o.mat("rippe");
            for (auto p : {i0, i1, o0, o1})
                c.rib(c.line(p.first, p.second, mx, my, 3, z), 0.22f, 0.35f);
            if (k > 0)
                c.rib(c.line(i0.first, i0.second, o0.first, o0.second, 6, z), 0.28f, 0.44f);
        }
    }

    // ---- the piers
    for (int b = 1; b < 7; ++b)
        for (float x : {xn0, xn1})
            c.pier(x, yW + bayN * (float)b, 0.62f, sA, sN, x < cx ? 1.0f : -1.0f, 0.0f);
    for (float y : {yT0, yT1})
        for (float x : {xn0, xn1})
            c.pier(x, y, 0.85f, sA, sN, x < cx ? 1.0f : -1.0f, 0.0f, 0.0f, y < 50.0f ? 1.0f : -1.0f);
    for (int b = 1; b <= 3; ++b)
        for (float x : {xn0, xn1})
            c.pier(x, yT1 + bayC * (float)b, 0.62f, sA, sN, x < cx ? 1.0f : -1.0f, 0.0f);
    for (int k = 1; k < apseSeg; ++k)
    {
        const auto p = apseP(Ri, k);
        const float a = kPi * (float)k / (float)apseSeg;
        c.pier(p.first, p.second, 0.55f, sA, sN, -std::cos(a), -std::sin(a));
    }

    // ---- windows
    const char *glass[3]{"glas_blau", "glas_rot", "glas_gold"};
    // aisles: one lancet a bay; clerestory: two a bay; triforium: four blind arches a bay
    for (int side = 0; side < 2; ++side)
    {
        const float sx = side == 0 ? 1.0f : -1.0f;
        const Frame outer{side == 0 ? xa0 : xa1, 0.0f, 0.0f, 1.0f, sx, 0.0f};
        const Frame clere{side == 0 ? xn0 + 0.4f : xn1 - 0.4f, 0.0f, 0.0f, 1.0f, sx, 0.0f};
        std::vector<std::pair<float, float>> bays;
        for (int b = 0; b < 7; ++b)
            bays.push_back({yW + bayN * ((float)b + 0.5f), bayN});
        for (int b = 0; b < 3; ++b)
            bays.push_back({yT1 + bayC * ((float)b + 0.5f), bayC});
        int g = side;
        for (auto [y, len] : bays)
        {
            c.lancet(outer, y, 1.0f, 3.2f, 8.0f, glass[g++ % 3]);
            c.lancet(clere, y - 0.27f * len, 0.75f, 17.6f, 23.2f, glass[g % 3], false);
            c.lancet(clere, y + 0.27f * len, 0.75f, 17.6f, 23.2f, glass[(g + 1) % 3], false);
            o.mat("dunkel");
            for (int i = 0; i < 4; ++i)
            {
                const float u = y + len * (-0.375f + 0.25f * (float)i), w = 0.12f * len;
                for (int j = 0; j < 3; ++j)
                {
                    const float a0 = -w + 2.0f * w * (float)j / 3.0f, a1 = -w + 2.0f * w * (float)(j + 1) / 3.0f;
                    c.face({clere.at(u + a0, 14.8f, 0.03f), clere.at(u + a1, 14.8f, 0.03f),
                            clere.at(u + a1, 16.0f + pointed(a1, w, 1.7f * w), 0.03f), clere.at(u + a0, 16.0f + pointed(a0, w, 1.7f * w), 0.03f)});
                }
            }
            o.mat("rippe");
            c.face({clere.at(y - 0.5f * len, 14.4f, 0.05f), clere.at(y + 0.5f * len, 14.4f, 0.05f), clere.at(y + 0.5f * len, 14.65f, 0.05f),
                    clere.at(y - 0.5f * len, 14.65f, 0.05f)});
            c.face({clere.at(y - 0.5f * len, 17.0f, 0.05f), clere.at(y + 0.5f * len, 17.0f, 0.05f), clere.at(y + 0.5f * len, 17.25f, 0.05f),
                    clere.at(y - 0.5f * len, 17.25f, 0.05f)});
        }
    }
    // the transept: a rose over three lancets at each end, a tall lancet in each side wall
    for (int side = 0; side < 2; ++side)
    {
        const float sx = side == 0 ? 1.0f : -1.0f;
        const Frame end{side == 0 ? wt : 2.0f * cx - wt, 0.5f * (yT0 + yT1), 0.0f, -sx, sx, 0.0f};
        c.rose(end, 20.0f, 4.2f);
        for (int i = -1; i <= 1; ++i)
            c.lancet(end, 3.0f * (float)i, 1.0f, 3.0f, 10.5f, glass[(i + 3 + side) % 3]);
        const float xm = side == 0 ? 0.5f * (wt + xa0) : 2.0f * cx - 0.5f * (wt + xa0);
        c.lancet(Frame{0.0f, yT0, 1.0f, 0.0f, 0.0f, 1.0f}, xm, 1.1f, 12.0f, 23.0f, glass[side]);
        c.lancet(Frame{0.0f, yT1, 1.0f, 0.0f, 0.0f, -1.0f}, xm, 1.1f, 12.0f, 23.0f, glass[side + 1]);
    }
    // the west front: the rose, and a lancet at the end of each aisle
    {
        const Frame west{cx, yW, -1.0f, 0.0f, 0.0f, 1.0f};
        c.rose(west, 22.0f, 4.6f);
        c.lancet(Frame{0.0f, yW, 1.0f, 0.0f, 0.0f, 1.0f}, 0.5f * (xa0 + xn0), 1.0f, 3.2f, 8.0f, "glas_blau");
        c.lancet(Frame{0.0f, yW, 1.0f, 0.0f, 0.0f, 1.0f}, 0.5f * (xa1 + xn1), 1.0f, 3.2f, 8.0f, "glas_rot");
        // the west door
        o.mat("holz");
        for (int i = 0; i < 4; ++i)
        {
            const float w = 1.6f, a0 = -w + 2.0f * w * (float)i / 4.0f, a1 = -w + 2.0f * w * (float)(i + 1) / 4.0f;
            c.face({west.at(a0, 0.0f, 0.05f), west.at(a1, 0.0f, 0.05f), west.at(a1, 3.4f + pointed(a1, w, 1.7f * w), 0.05f),
                    west.at(a0, 3.4f + pointed(a0, w, 1.7f * w), 0.05f)}); // (under the gallery)
        }
    }
    // the apse: a tall lancet in each segment of the clerestory and of the ambulatory
    for (int k = 0; k < apseSeg; ++k)
    {
        const float am = kPi * ((float)k + 0.5f) / (float)apseSeg;
        const float ux = -std::sin(am), uy = std::cos(am), nx = -std::cos(am), ny = -std::sin(am);
        const float ri = Ri * std::cos(0.5f * kPi / (float)apseSeg) - 0.4f, ro = Ro * std::cos(0.5f * kPi / (float)apseSeg);
        c.lancet(Frame{cx + ri * std::cos(am), yA + ri * std::sin(am), ux, uy, nx, ny}, 0.0f, 0.8f, 15.2f, 22.6f, glass[k % 3]);
        c.lancet(Frame{cx + ro * std::cos(am), yA + ro * std::sin(am), ux, uy, nx, ny}, 0.0f, 1.3f, 3.2f, 8.6f, glass[(k + 1) % 3]);
    }

    // ---- the furnishings
    // the west gallery and the organ on it
    {
        const float gz = 7.0f, gy = yW + 3.8f;
        o.mat("holz");
        o.box(xn0 + 0.7f, yW, gz - 0.4f, xn1 - 0.7f, gy, gz);
        o.box(xn0 + 0.7f, gy - 0.2f, gz, xn1 - 0.7f, gy, gz + 1.0f);
        o.mat("stein");
        for (float x : {xn0 + 2.4f, xn1 - 2.4f})
            c.prism(x, gy - 0.5f, 0.3f, 0.0f, gz - 0.4f, 8, false, false);
        // the case: three towers of pipes, two flats between them
        o.mat("holz");
        o.box(cx - 5.2f, yW, gz, cx + 5.2f, yW + 1.3f, gz + 7.6f);
        o.box(cx - 5.4f, yW, gz + 7.6f, cx + 5.4f, yW + 1.5f, gz + 8.0f);
        o.box(cx - 1.4f, yW, gz + 8.0f, cx + 1.4f, yW + 1.7f, gz + 9.4f); // the middle tower's crown
        o.mat("metall");
        const float py = yW + 1.55f;
        auto pipes = [&](float x0, float x1, int n, float zLow, float hiLen, float loLen, float r)
        {
            for (int i = 0; i < n; ++i)
            {
                const float f = n > 1 ? (float)i / (float)(n - 1) : 0.5f;
                const float x = x0 + f * (x1 - x0), len = hiLen + (loLen - hiLen) * (1.0f - std::abs(2.0f * f - 1.0f));
                c.prism(x, py, r, zLow, zLow + len, 6, false, true);
                c.prism(x, py, r * 0.95f, zLow - 0.6f, zLow, 6, false, false); // the foot
            }
        };
        pipes(cx - 1.1f, cx + 1.1f, 5, gz + 1.6f, 5.4f, 6.4f, 0.2f);   // the middle tower (longest in its middle)
        pipes(cx - 4.8f, cx - 3.4f, 4, gz + 1.6f, 5.2f, 5.4f, 0.17f);  // the side towers
        pipes(cx + 3.4f, cx + 4.8f, 4, gz + 1.6f, 5.2f, 5.4f, 0.17f);
        pipes(cx - 3.0f, cx - 1.5f, 5, gz + 1.8f, 2.4f, 3.4f, 0.11f);  // the flats
        pipes(cx + 1.5f, cx + 3.0f, 5, gz + 1.8f, 2.4f, 3.4f, 0.11f);
    }
    // pews in the nave, left and right of the middle aisle
    o.mat("holz");
    for (int i = 0; i < 14; ++i)
    {
        const float y = 11.5f + 1.8f * (float)i;
        for (auto [x0, x1] : {std::pair<float, float>{xn0 + 1.3f, cx - 1.3f}, {cx + 1.3f, xn1 - 1.3f}})
        {
            o.box(x0, y, 0.0f, x1, y + 0.5f, 0.45f);
            o.box(x0, y + 0.5f, 0.0f, x1, y + 0.6f, 0.95f);
        }
    }
    // the pulpit at a pier on the north side, its sounding board above
    {
        const float px = xn0 + 1.45f, py = yW + bayN * 4.0f;
        o.mat("stein");
        c.prism(px, py, 0.25f, 0.0f, 2.4f, 6, false, false);
        o.mat("holz");
        c.prism(px, py, 0.75f, 2.4f, 3.5f, 6, true, true);
        c.prism(px, py, 0.95f, 5.6f, 5.8f, 6, true, true);
    }
    // the choir: three steps up, stalls along the sides, the high altar, and three steps down to the apse
    {
        o.mat("hell");
        const float x0 = xn0 + 0.9f, x1 = xn1 - 0.9f;
        for (int s = 0; s < 3; ++s)
            o.box(x0, yT1 + 0.4f * (float)s, 0.18f * (float)s, x1, yA - 0.4f * (float)s, 0.18f * (float)(s + 1));
        const float zf = 0.54f;
        o.mat("holz");
        for (float sx : {x0, x1 - 1.1f})
        {
            o.box(sx, yT1 + 2.5f, zf, sx + 1.1f, yA - 6.0f, zf + 0.5f);
            o.box(sx < cx ? sx : sx + 0.9f, yT1 + 2.5f, zf, sx < cx ? sx + 0.2f : sx + 1.1f, yA - 6.0f, zf + 2.2f);
        }
        o.mat("hell");
        o.box(cx - 2.0f, yA - 4.4f, zf, cx + 2.0f, yA - 2.6f, zf + 0.3f);
        o.mat("stein");
        o.box(cx - 1.6f, yA - 4.1f, zf + 0.3f, cx + 1.6f, yA - 2.9f, zf + 1.3f);
        o.mat("hell");
        o.box(cx - 1.75f, yA - 4.25f, zf + 1.3f, cx + 1.75f, yA - 2.75f, zf + 1.42f);
        o.mat("metall");
        o.box(cx - 0.06f, yA - 3.55f, zf + 1.42f, cx + 0.06f, yA - 3.45f, zf + 2.6f); // a cross
        o.box(cx - 0.4f, yA - 3.55f, zf + 2.1f, cx + 0.4f, yA - 3.45f, zf + 2.22f);
    }
    return o.text();
}

juce::String makePhilipsPavillon()
{
    // The Philips Pavilion (Le Corbusier / Iannis Xenakis, Expo 58, Brussels; pulled down in 1959): a
    // model found online (author and licence not known), cleaned for Rysum by
    // plugin/tools/pavilion/clean_pavilion.py - millimetres to metres, the foundations below the
    // ground and the small joint spheres taken out, the shell (a thin solid: two sheets 1.4 cm apart)
    // simplified from 64,000 to 16,000 triangles, a floor under it, the lowest corner at 0 / 0 / 0.
    // About 37.9 x 29.3 m, its three spikes 19.9, 17.7 and 13.1 m high.
    return juce::String::fromUTF8(RysumData::rysum_philips_pavillon_obj, RysumData::rysum_philips_pavillon_objSize);
}

/** a tapered round limb from a to b, closed at both ends */
void limb(Obj &o, std::array<float, 3> a, std::array<float, 3> b, float ra, float rb, int sides = 14)
{
    float d[3]{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (auto &q : d)
        q /= len;
    // two directions across it
    float s[3]{d[1], -d[0], 0.0f};
    const float sl = std::sqrt(s[0] * s[0] + s[1] * s[1]);
    if (sl < 1.0e-3f)
        s[0] = 1.0f, s[1] = 0.0f;
    else
        s[0] /= sl, s[1] /= sl;
    const float t[3]{d[1] * s[2] - d[2] * s[1], d[2] * s[0] - d[0] * s[2], d[0] * s[1] - d[1] * s[0]};
    // (rounded ends: the ring before the end is full, the end itself a third)
    const float at[4]{0.0f, 0.06f, 0.94f, 1.0f}, r[4]{0.45f * ra, ra, rb, 0.45f * rb};
    std::vector<int> ring[4];
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i < sides; ++i)
        {
            const float w = 2.0f * kPi * (float)i / (float)sides, c = r[k] * std::cos(w), e = r[k] * std::sin(w);
            ring[k].push_back(o.v(a[0] + d[0] * len * at[k] + c * s[0] + e * t[0],
                                  a[1] + d[1] * len * at[k] + c * s[1] + e * t[1],
                                  a[2] + d[2] * len * at[k] + c * s[2] + e * t[2]));
        }
    for (int k = 0; k < 3; ++k)
        for (size_t i = 0; i < (size_t)sides; ++i)
        {
            const size_t j = (i + 1) % (size_t)sides;
            o.quad(ring[k][i], ring[k][j], ring[k + 1][j], ring[k + 1][i]);
        }
    const int c0 = o.v(a[0], a[1], a[2]), c1 = o.v(b[0], b[1], b[2]);
    for (size_t i = 0; i < (size_t)sides; ++i)
    {
        const size_t j = (i + 1) % (size_t)sides;
        o.tri(c0, ring[0][j], ring[0][i]);
        o.tri(c1, ring[3][i], ring[3][j]);
    }
}

/** a standing figure in a long gown, after the antique, on its plinth: 'h' high, turned by 'turn', its front
 *  towards -y. kind 0: the arms broken off, 1: one hand holding the gown at the waist */
void statue(Obj &o, float cx, float cy, float h, float turn, int kind, bool mirrored)
{
    const float plinth = kind == 0 ? 0.75f : 0.55f, mx = mirrored ? -1.0f : 1.0f;
    o.mat("marmor_sockel");
    o.box(cx - 0.36f, cy - 0.36f, 0.0f, cx + 0.36f, cy + 0.36f, 0.10f);
    o.box(cx - 0.29f, cy - 0.29f, 0.10f, cx + 0.29f, cy + 0.29f, plinth - 0.08f);
    o.box(cx - 0.34f, cy - 0.34f, plinth - 0.08f, cx + 0.34f, cy + 0.34f, plinth);
    o.mat("marmor");
    const float ct = std::cos(turn), st = std::sin(turn);
    auto at = [&](float x, float y, float z) -> std::array<float, 3>
    { return {cx + h * mx * x * ct - h * y * st, cy + h * mx * x * st + h * y * ct, plinth + h * z}; };
    // (corners counter-clockwise seen from outside, also mirrored)
    auto skin = [&](int a, int b, int c, int d) { mirrored ? o.quad(b, a, d, c) : o.quad(a, b, c, d); };
    // the body as rings: height, half width, half depth, where its middle is (the weight on one leg), folds
    struct Ring
    {
        float z, rx, ry, ox, oy, fold;
    };
    static const Ring rings[]{{0.000f, 0.150f, 0.125f, 0.000f, 0.000f, 0.110f}, {0.030f, 0.146f, 0.122f, 0.000f, 0.000f, 0.105f},
                              {0.150f, 0.124f, 0.108f, 0.006f, -0.004f, 0.090f}, {0.280f, 0.112f, 0.100f, 0.014f, -0.010f, 0.080f},
                              {0.400f, 0.110f, 0.096f, 0.022f, -0.006f, 0.065f}, {0.500f, 0.108f, 0.092f, 0.026f, 0.000f, 0.050f},
                              {0.560f, 0.096f, 0.082f, 0.020f, 0.000f, 0.035f}, {0.620f, 0.077f, 0.066f, 0.010f, 0.000f, 0.030f},
                              {0.680f, 0.083f, 0.073f, 0.002f, -0.004f, 0.030f}, {0.730f, 0.092f, 0.080f, -0.004f, -0.006f, 0.025f},
                              {0.775f, 0.100f, 0.068f, -0.006f, 0.000f, 0.018f}, {0.810f, 0.098f, 0.054f, -0.006f, 0.004f, 0.010f},
                              {0.832f, 0.066f, 0.042f, -0.005f, 0.004f, 0.000f}, {0.846f, 0.036f, 0.034f, -0.003f, 0.003f, 0.000f},
                              {0.870f, 0.030f, 0.032f, 0.000f, 0.000f, 0.000f}, {0.900f, 0.030f, 0.032f, 0.002f, -0.002f, 0.000f}};
    constexpr int kCount = (int)(sizeof(rings) / sizeof(rings[0])), kUp = 40, kRound = 44;
    std::vector<int> before, now;
    for (int j = 0; j <= kUp; ++j)
    {
        const float z = 0.9f * (float)j / (float)kUp;
        int k = 0;
        while (k < kCount - 2 && rings[k + 1].z < z)
            ++k;
        const auto &a = rings[k], &b = rings[k + 1];
        float f = juce::jlimit(0.0f, 1.0f, (z - a.z) / (b.z - a.z));
        f = f * f * (3.0f - 2.0f * f) * 0.5f + f * 0.5f;
        auto mix = [f](float p, float q) { return p + (q - p) * f; };
        now.clear();
        for (int i = 0; i < kRound; ++i)
        {
            const float w = 2.0f * kPi * (float)i / (float)kRound;
            // the gown's folds fall from the hip to the floor, not all as deep; a thick roll of cloth runs
            // slanting round the hips
            const float slant = w + 0.55f * z;
            const float folds = 0.6f * std::sin(11.0f * slant) + 0.4f * std::sin(6.0f * slant + 1.7f);
            const float roll = (z - (0.53f + 0.055f * std::sin(w + 0.6f))) / 0.020f;
            const float hem = (z - (0.33f + 0.10f * std::sin(w + 0.9f))) / 0.012f;
            const float r = 1.0f + 1.5f * mix(a.fold, b.fold) * folds + 0.13f * std::exp(-roll * roll) + 0.045f * std::exp(-hem * hem) +
                            (z < 0.53f ? 0.03f : 0.0f) * (1.0f + std::sin(5.0f * w - 9.0f * z));
            // the bent knee pushes the cloth forward
            const float knee = std::exp(-(z - 0.27f) * (z - 0.27f) / 0.006f) * juce::jmax(0.0f, -std::sin(w - 0.45f));
            const auto q = at(mix(a.ox, b.ox) + mix(a.rx, b.rx) * r * std::cos(w),
                              mix(a.oy, b.oy) + (mix(a.ry, b.ry) * r + 0.022f * knee) * std::sin(w), z);
            now.push_back(o.v(q[0], q[1], q[2]));
        }
        if (!before.empty())
            for (size_t i = 0; i < (size_t)kRound; ++i)
            {
                const size_t n = (i + 1) % (size_t)kRound;
                skin(before[i], before[n], now[n], now[i]);
            }
        before = now;
    }
    // the head: an egg, a little turned and bent; the hair waved and tied behind
    auto egg = [&](float x, float y, float z, float rx, float ry, float rz, bool hair, int up, int round)
    {
        std::vector<int> lo, hi;
        for (int j = 0; j <= up; ++j)
        {
            const float p = kPi * ((float)j / (float)up - 0.5f);
            hi.clear();
            for (int i = 0; i < round; ++i)
            {
                const float w = 2.0f * kPi * (float)i / (float)round;
                float dx = std::cos(p) * std::cos(w), dy = std::cos(p) * std::sin(w);
                const float dz = std::sin(p);
                float r = 1.0f;
                if (hair)
                    r += 0.035f * std::sin(26.0f * std::atan2(dz + 0.2f, std::abs(dx) + 0.05f) + 3.0f * dy);
                else
                {
                    // the face (front = -y): the chin narrower, the eyes set in, the nose, the lips
                    if (dz < 0.0f)
                        dx *= 1.0f + 0.35f * dz;
                    if (dy < 0.0f)
                    {
                        const float ax = std::abs(dx);
                        auto bump = [&](float px, float pz, float sx, float sz)
                        { return std::exp(-(ax - px) * (ax - px) / (sx * sx) - (dz - pz) * (dz - pz) / (sz * sz)); };
                        r += -0.10f * bump(0.36f, 0.12f, 0.17f, 0.10f) + 0.22f * bump(0.0f, -0.12f, 0.13f, 0.15f) +
                             0.10f * bump(0.0f, 0.10f, 0.09f, 0.18f) + 0.08f * bump(0.0f, -0.46f, 0.22f, 0.07f) +
                             0.09f * bump(0.0f, -0.80f, 0.25f, 0.14f);
                    }
                }
                const auto q = at(x + rx * r * dx, y + ry * r * dy, z + rz * dz * (hair ? r : 1.0f));
                hi.push_back(o.v(q[0], q[1], q[2]));
            }
            if (!lo.empty())
                for (size_t i = 0; i < (size_t)round; ++i)
                {
                    const size_t n = (i + 1) % (size_t)round;
                    skin(lo[i], lo[n], hi[n], hi[i]);
                }
            lo = hi;
        }
    };
    egg(0.003f, -0.006f, 0.936f, 0.040f, 0.050f, 0.062f, false, 20, 28);
    egg(0.003f, 0.007f, 0.950f, 0.046f, 0.050f, 0.055f, true, 10, 28);
    egg(0.003f, 0.062f, 0.935f, 0.024f, 0.024f, 0.024f, true, 6, 12);
    // the arms
    if (kind == 0)
    {
        limb(o, at(-0.070f, 0.004f, 0.797f), at(-0.112f, 0.000f, 0.690f), 0.035f * h, 0.027f * h);
        limb(o, at(0.056f, 0.004f, 0.798f), at(0.106f, -0.006f, 0.738f), 0.035f * h, 0.030f * h);
    }
    else
    {
        limb(o, at(-0.070f, 0.004f, 0.797f), at(-0.122f, 0.012f, 0.640f), 0.035f * h, 0.025f * h);
        limb(o, at(-0.121f, 0.014f, 0.648f), at(-0.030f, -0.088f, 0.625f), 0.025f * h, 0.018f * h);
        limb(o, at(-0.040f, -0.082f, 0.626f), at(0.012f, -0.092f, 0.612f), 0.017f * h, 0.012f * h, 10);
        limb(o, at(0.058f, 0.004f, 0.797f), at(0.116f, 0.010f, 0.630f), 0.035f * h, 0.025f * h);
        limb(o, at(0.115f, 0.010f, 0.640f), at(0.142f, -0.030f, 0.490f), 0.025f * h, 0.018f * h);
        limb(o, at(0.142f, -0.030f, 0.495f), at(0.136f, -0.044f, 0.445f), 0.018f * h, 0.012f * h, 10);
    }
}

juce::String makeRoterRaum()
{
    // a waiting room of red velvet: curtains all round, a floor in zigzag, black armchairs, standard lamps, and
    // statues - two beside the opening straight ahead, one at the end of the passage behind it
    const float W = 11.0f, L = 13.0f, H = 5.2f, t = 0.5f;
    const float px0 = 4.1f, px1 = 6.9f, L2 = 18.0f; // the passage
    Obj o("Roter Raum");
    // the floor: bands in zigzag, dark and light in turn
    const float half = 0.55f, amp = 0.42f, band = 0.42f;
    for (int tone = 0; tone < 2; ++tone)
    {
        o.mat(tone ? "lack_hell" : "lack_dunkel");
        const int nx = (int)std::ceil((W + 2.0f * t) / half), ny = (int)std::ceil((L2 + 2.0f * t + amp) / band) + 1;
        for (int j = -2; j < ny; ++j)
        {
            if (((j & 1) != 0) != (tone != 0))
                continue;
            for (int i = 0; i < nx; ++i)
            {
                const float xa = -t + half * (float)i, xb = juce::jmin(W + t, xa + half);
                const float ya = -t + band * (float)j + ((i & 1) ? amp : 0.0f);
                const float yb = -t + band * (float)j + ((i & 1) ? 0.0f : amp);
                auto y = [&](float q) { return juce::jlimit(-t, L2 + t, q); };
                if (y(ya) >= L2 + t && y(yb) >= L2 + t)
                    continue;
                if (y(ya + band) <= -t && y(yb + band) <= -t)
                    continue;
                if (juce::jmin(ya, yb) > L + 0.4f && (xb < px0 - 0.3f || xa > px1 + 0.3f))
                    continue; // (behind the back wall: only the passage has a floor)
                o.quad(o.v(xa, y(ya), 0.0f), o.v(xb, y(yb), 0.0f), o.v(xb, y(yb + band), 0.0f), o.v(xa, y(ya + band), 0.0f));
            }
        }
    }
    // what is behind the curtains, and the ceiling
    o.mat("samt_schwarz");
    o.box(-t, -t, 0.0f, 0.0f, L + t, H);
    o.box(W, -t, 0.0f, W + t, L + t, H);
    o.box(0.0f, -t, 0.0f, W, 0.0f, H);
    o.box(0.0f, L, 0.0f, px0, L + t, H);
    o.box(px1, L, 0.0f, W, L + t, H);
    o.box(px0 - t, L + t, 0.0f, px0, L2 + t, H);
    o.box(px1, L + t, 0.0f, px1 + t, L2 + t, H);
    o.box(px0, L2, 0.0f, px1, L2 + t, H);
    o.box(-t, -t, H, W + t, L + t, H + 0.3f);
    o.box(px0 - t, L + t, H, px1 + t, L2 + t, H + 0.3f);
    // the curtains: real folds, deeper towards the floor, 'in' metres before the wall (to the left of a -> b)
    o.mat("samt_rot");
    auto curtain = [&](float ax, float ay, float bx, float by, float in)
    {
        const float len = std::hypot(bx - ax, by - ay), dx = (bx - ax) / len, dy = (by - ay) / len;
        const int folds = juce::jmax(2, juce::roundToInt(len / 0.40f)), steps = folds * 8;
        constexpr int kRows = 3;
        const float zs[kRows]{0.015f, 0.5f * H, H};
        std::vector<int> lo, hi;
        for (int k = 0; k < kRows; ++k)
        {
            hi.clear();
            const float deep = 0.135f - 0.055f * (float)k / (float)(kRows - 1);
            for (int i = 0; i <= steps; ++i)
            {
                const float s = len * (float)i / (float)steps, w = 2.0f * kPi * (float)i / 8.0f;
                const float own = 0.78f + 0.22f * std::sin(1.7f * s + 0.9f * ax + 0.5f * ay);
                const float off = in + deep * own * std::sin(w) + 0.02f * std::sin(2.3f * s + 0.8f * (float)k);
                const float along = juce::jlimit(0.0f, len, s + 0.035f * std::sin(2.0f * w));
                hi.push_back(o.v(ax + dx * along - dy * off, ay + dy * along + dx * off, zs[k]));
            }
            if (!lo.empty())
                for (size_t i = 0; i + 1 < hi.size(); ++i)
                    o.quad(lo[i + 1], lo[i], hi[i], hi[i + 1]);
            lo = hi;
        }
    };
    curtain(0.0f, 0.0f, W, 0.0f, 0.22f);
    curtain(W, 0.0f, W, L, 0.22f);
    curtain(W, L, px1 - 0.24f, L, 0.22f);
    curtain(px1, L - 0.2f, px1, L2, 0.18f);
    curtain(px1, L2, px0, L2, 0.18f);
    curtain(px0, L2, px0, L - 0.2f, 0.18f);
    curtain(px0 + 0.24f, L, 0.0f, L, 0.22f);
    curtain(0.0f, L, 0.0f, 0.0f, 0.22f);
    // the statues
    statue(o, 5.5f, 16.4f, 1.95f, 0.10f, 0, false);
    statue(o, 2.75f, 11.8f, 1.75f, 0.32f, 1, false);
    statue(o, 8.25f, 11.8f, 1.75f, -0.32f, 1, true);
    // armchairs, turned towards the middle
    auto chair = [&](float cx, float cy, float turn)
    {
        const float c = std::cos(turn), s = std::sin(turn);
        auto part = [&](float x0, float y0, float z0, float x1, float y1, float z1, float lean = 0.0f)
        {
            // (its edges taken off: a smaller lid and a smaller base)
            const float e = 0.035f;
            auto put = [&](float ex, float zl, float zh, float exh)
            {
                float p[8][3];
                const float xs[4]{x0, x1, x1, x0}, ys[4]{y0, y0, y1, y1}, sx[4]{1, -1, -1, 1}, sy[4]{1, 1, -1, -1};
                for (int k = 0; k < 8; ++k)
                {
                    const float in = k < 4 ? ex : exh, z = k < 4 ? zl : zh;
                    const float x = xs[k % 4] + sx[k % 4] * in, y = ys[k % 4] + sy[k % 4] * in + lean * (z - z0);
                    p[k][0] = cx + x * c - y * s;
                    p[k][1] = cy + x * s + y * c;
                    p[k][2] = z;
                }
                o.hexa(p);
            };
            put(e, z0, z0 + e, 0.0f);
            put(0.0f, z0 + e, z1 - e, 0.0f);
            put(0.0f, z1 - e, z1, e);
        };
        o.mat("leder");
        part(-0.44f, -0.42f, 0.08f, 0.44f, 0.42f, 0.30f);           // (front = -y)
        part(-0.29f, -0.44f, 0.30f, 0.29f, 0.24f, 0.47f);           // the cushion
        part(-0.44f, -0.42f, 0.30f, -0.29f, 0.36f, 0.64f);          // the arms
        part(0.29f, -0.42f, 0.30f, 0.44f, 0.36f, 0.64f);
        part(-0.44f, 0.24f, 0.30f, 0.44f, 0.42f, 0.92f, 0.12f);     // the back
        o.mat("leder");
        for (float x : {-0.36f, 0.36f})
            for (float y : {-0.34f, 0.34f})
                o.prism(cx + x * c - y * s, cy + x * s + y * c, 0.025f, 0.0f, 0.09f, 8);
    };
    chair(2.5f, 8.2f, 0.75f);
    chair(8.5f, 8.2f, -0.75f);
    chair(8.9f, 6.3f, -1.35f);
    // a small round table beside one of them
    o.mat("leder");
    o.prism(2.0f, 6.9f, 0.16f, 0.0f, 0.03f, 20);
    o.prism(2.0f, 6.9f, 0.025f, 0.03f, 0.50f, 10);
    o.prism(2.0f, 6.9f, 0.27f, 0.50f, 0.53f, 28);
    // the standard lamps: a slender foot, a bowl of light
    for (const auto &q : {std::array<float, 2>{0.95f, 10.4f}, {10.05f, 10.4f}, {0.95f, 1.1f}, {10.05f, 1.1f}, {6.35f, 14.3f}})
    {
        o.mat("leder");
        o.prism(q[0], q[1], 0.15f, 0.0f, 0.03f, 20);
        o.prism(q[0], q[1], 0.014f, 0.03f, 1.72f, 8);
        o.mat("schirm");
        o.ring(q[0], q[1], 0.05f, 1.70f, 0.16f, 1.78f, 24);
        o.ring(q[0], q[1], 0.16f, 1.78f, 0.21f, 1.90f, 24);
        o.disc(q[0], q[1], 0.05f, 1.70f, 24);
        o.disc(q[0], q[1], 0.205f, 1.885f, 24);
    }
    return o.text();
}
} // namespace

const std::vector<BuiltInRoom> &builtInRooms()
{
    static const std::vector<BuiltInRoom> rooms{
        {"rysum_kapelle.obj", "Kapelle", "12 x 24 x 9 m: S\xc3\xa4ulen, B\xc3\xa4nke, Altar", 0.5f, 0.11f, makeKapelle},
        {"rysum_hallenkirche.obj", "Hallenkirche", "21 x 40 x 15 m: drei Schiffe, Empore mit Treppe", 0.5f, 0.27f, makeHallenkirche},
        {"rysum_krypta.obj", "Krypta", "13 x 17 x 4 m: niedrig, sechzehn S\xc3\xa4ulen", 0.5f, 0.31f, makeKrypta},
        {"rysum_rotunde.obj", "Rotunde", "18 m rund, 15 m hoch: S\xc3\xa4ulenring und Kuppel", 0.5f, 0.5f, makeRotunde},
        {"rysum_kreuzgang.obj", "Kreuzgang", "24 x 24 m: Umgang um einen Hof mit Brunnen", 0.5f, 0.5f, makeKreuzgang},
        {"rysum_treppenturm.obj", "Treppenturm", "9 x 9 x 23 m: hundert Stufen nach oben", 0.5f, 0.5f, makeTreppenturm},
        // stone, high and long: the Saal page's own "Kathedrale" lining (the pews take a little)
        {"rysum_kathedrale.obj", "Kathedrale",
         "40 x 90 x 32 m: gotisch, Kreuzrippengew\xc3\xb6lbe, Chorumgang, drei Rosenfenster, Orgel", 0.5f, 0.354f,
         makeKathedrale, 0.04f, 0.10f, 0.35f, 0.5f},
        // the pavilion's shells were lined with asbestos: it swallowed most of the sound (a
        // reverberation time of about 0.7 s, as reconstructed; the floor bare concrete)
        {"rysum_philips_pavillon.obj", "Philips-Pavillon", "38 x 29 x 20 m: Schalen von Xenakis, Expo 58, trocken", 0.6f,
         0.52f, makePhilipsPavillon, 0.55f, 0.17f, 0.6f, 0.5f},
        // heavy velvet before the walls, a hard floor: short and dark
        {kRedRoomFile, "Roter Raum", "11 x 18 x 5 m: Samtvorh\xc3\xa4nge, Zickzackboden, drei Statuen", 0.5f, 0.263f,
         makeRoterRaum, 0.45f, 0.12f, 0.75f, 0.5f}};
    return rooms;
}

std::vector<std::array<float, 3>> pavilionRoute(int route, int count, float inset)
{
    std::vector<std::array<float, 3>> pts;
    const int idx = builtInRoomIndex("rysum_philips_pavillon.obj");
    if (route < 0 || route >= kPavilionRoutes || count < 1 || idx < 0)
        return pts;
    float size[3];
    const auto tris = builtInRoomTriangles(idx, size);
    const auto &room = builtInRooms()[(size_t)idx];
    const std::array<float, 3> L{room.listenX * size[0], room.listenY * size[1], 1.6f};
    // the nearest surface along a direction from the listening place (its distance, or < 0)
    auto cast = [&](const std::array<float, 3> &d)
    {
        float best = -1.0f;
        for (size_t i = 0; i + 8 < tris.size(); i += 9)
        {
            const float *t = tris.data() + i;
            const float e1[3]{t[3] - t[0], t[4] - t[1], t[5] - t[2]}, e2[3]{t[6] - t[0], t[7] - t[1], t[8] - t[2]};
            const float q[3]{d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
            const float det = e1[0] * q[0] + e1[1] * q[1] + e1[2] * q[2];
            if (std::abs(det) < 1.0e-12f)
                continue;
            const float inv = 1.0f / det, sx = L[0] - t[0], sy = L[1] - t[1], sz = L[2] - t[2];
            const float u = (sx * q[0] + sy * q[1] + sz * q[2]) * inv;
            if (u < 0.0f || u > 1.0f)
                continue;
            const float r[3]{sy * e1[2] - sz * e1[1], sz * e1[0] - sx * e1[2], sx * e1[1] - sy * e1[0]};
            const float v = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) * inv;
            if (v < 0.0f || u + v > 1.0f)
                continue;
            const float tt = (e2[0] * r[0] + e2[1] * r[1] + e2[2] * r[2]) * inv;
            if (tt > 1.0e-3f && (best < 0.0f || tt < best))
                best = tt;
        }
        return best;
    };
    // directions as the plug-in has them: azimuth counter-clockwise from straight ahead (+y), elevation up
    auto dirOf = [](float az, float el)
    {
        const float a = juce::degreesToRadians(az), e = juce::degreesToRadians(el);
        return std::array<float, 3>{-std::sin(a) * std::cos(e), std::cos(a) * std::cos(e), std::sin(e)};
    };
    auto towards = [&](float x, float y, float z, float &az, float &el)
    {
        const float dx = x - L[0], dy = y - L[1], dz = z - L[2];
        az = juce::radiansToDegrees(std::atan2(-dx, dy));
        el = juce::radiansToDegrees(std::atan2(dz, std::sqrt(dx * dx + dy * dy)));
    };
    // the three spike tips of the model (19.9, 17.7, 13.1 m)
    float azA, elA, azB, elB, azC, elC;
    towards(3.48f, 0.81f, 19.91f, azA, elA);
    towards(37.65f, 4.46f, 17.65f, azB, elB);
    towards(11.46f, 29.09f, 13.13f, azC, elC);
    auto near = [](float a, float from) { return from + std::remainder(a - from, 360.0f); };
    // the route as corners (azimuth, elevation), followed straight between them
    std::vector<std::array<float, 2>> c;
    if (route == 0)
    {
        // round the walls, 12 degrees up, starting below the highest spike
        for (int k = 0; k <= 8; ++k)
            c.push_back({azA + 45.0f * (float)k, 12.0f});
    }
    else if (route == 1)
    {
        // low on the wall half way round (on the side without a doorway), up to the highest spike
        c.push_back({azA - 160.0f, 3.0f});
        c.push_back({azA, elA});
    }
    else
    {
        // from the second spike over to the third, and down from it
        c.push_back({azB, elB});
        const float c1 = near(azC, azB);
        c.push_back({c1, elC});
        c.push_back({c1 + (c1 > azB ? 40.0f : -40.0f), 3.0f});
    }
    // densely along it: where the shell is, 'inset' in front of it; then 'count' points evenly by length
    std::vector<std::array<float, 3>> dense;
    float lastT = 8.0f;
    auto at = [&](float az, float el)
    {
        const auto d = dirOf(az, el);
        // (the nearest of five rays close together: one alone may slip through a seam between two shells)
        float t = -1.0f;
        for (auto [da, de] : {std::pair<float, float>{0.0f, 0.0f}, {0.5f, 0.0f}, {-0.5f, 0.0f}, {0.0f, 0.5f}, {0.0f, -0.5f}})
        {
            const float ti = cast(dirOf(az + da, el + de));
            if (ti > 0.0f && (t < 0.0f || ti < t))
                t = ti;
        }
        if (t < 0.0f)
            t = lastT; // (no shell that way: a doorway - the pipe hangs in it, as far as the shell beside)
        lastT = t;
        t = juce::jmax(0.5f, t - inset);
        dense.push_back({L[0] + d[0] * t, L[1] + d[1] * t, L[2] + d[2] * t});
    };
    for (size_t k = 0; k + 1 < c.size(); ++k)
        for (int j = 0; j < 60; ++j)
        {
            const float f = (float)j / 60.0f;
            at(c[k][0] + f * (c[k + 1][0] - c[k][0]), c[k][1] + f * (c[k + 1][1] - c[k][1]));
        }
    at(c.back()[0], c.back()[1]);
    std::vector<float> len(dense.size(), 0.0f);
    for (size_t k = 1; k < dense.size(); ++k)
    {
        const float dx = dense[k][0] - dense[k - 1][0], dy = dense[k][1] - dense[k - 1][1],
                    dz = dense[k][2] - dense[k - 1][2];
        len[k] = len[k - 1] + std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    size_t j = 0;
    for (int k = 0; k < count; ++k)
    {
        // (round the walls: the last point does not land on the first again)
        const float want = len.back() * (float)k / (float)(route == 0 ? count : juce::jmax(1, count - 1));
        while (j + 1 < len.size() && len[j + 1] < want)
            ++j;
        const size_t j1 = juce::jmin(j + 1, len.size() - 1);
        const float f = len[j1] > len[j] ? juce::jlimit(0.0f, 1.0f, (want - len[j]) / (len[j1] - len[j])) : 0.0f;
        pts.push_back({dense[j][0] + f * (dense[j1][0] - dense[j][0]), dense[j][1] + f * (dense[j1][1] - dense[j][1]),
                       dense[j][2] + f * (dense[j1][2] - dense[j][2])});
    }
    return pts;
}

std::vector<float> builtInRoomTriangles(int index, float size[3])
{
    size[0] = size[1] = size[2] = 0.0f;
    const auto &rooms = builtInRooms();
    if (index < 0 || index >= (int)rooms.size())
        return {};
    std::vector<std::array<float, 3>> pts;
    std::vector<float> tris;
    juce::StringArray lines;
    lines.addLines(rooms[(size_t)index].make());
    for (const auto &line : lines)
    {
        juce::StringArray w;
        w.addTokens(line, " ", {});
        w.removeEmptyStrings();
        if (w.size() >= 4 && w[0] == "v")
            pts.push_back({w[1].getFloatValue(), w[2].getFloatValue(), w[3].getFloatValue()});
        else if (w.size() >= 4 && w[0] == "f")
        {
            // a polygon as a fan
            auto corner = [&](int k) -> const std::array<float, 3> & { return pts[(size_t)(w[k].getIntValue() - 1)]; };
            for (int k = 2; k + 1 < w.size(); ++k)
                for (const auto *p : {&corner(1), &corner(k), &corner(k + 1)})
                    tris.insert(tris.end(), p->begin(), p->end());
        }
    }
    float lo[3]{1.0e30f, 1.0e30f, 1.0e30f}, hi[3]{-1.0e30f, -1.0e30f, -1.0e30f};
    for (size_t i = 0; i < tris.size(); ++i)
    {
        lo[i % 3] = juce::jmin(lo[i % 3], tris[i]);
        hi[i % 3] = juce::jmax(hi[i % 3], tris[i]);
    }
    for (size_t i = 0; i < tris.size(); ++i)
        tris[i] -= lo[i % 3];
    for (int k = 0; k < 3 && !tris.empty(); ++k)
        size[k] = hi[k] - lo[k];
    return tris;
}

juce::String builtInRoomMaterials()
{
    return "# Rysum: the colours of the built-in room models (seen as greys)\n"
           "newmtl stein\nKd 0.62 0.60 0.56\n"
           "newmtl hell\nKd 0.80 0.78 0.74\n"
           "newmtl dunkel\nKd 0.34 0.33 0.31\n"
           "newmtl holz\nKd 0.42 0.36 0.28\n"
           "newmtl boden\nKd 0.50 0.49 0.46\n"
           // (the cathedral: light vaults, darker ribs, tiles in two tones, organ metal, stained glass)
           "newmtl gewoelbe\nKd 0.86 0.83 0.77\n"
           "newmtl rippe\nKd 0.50 0.47 0.43\n"
           "newmtl boden_hell\nKd 0.72 0.70 0.65\n"
           "newmtl metall\nKd 0.74 0.75 0.77\n"
           "newmtl glas_blau\nKd 0.16 0.24 0.55\n"
           "newmtl glas_rot\nKd 0.58 0.14 0.12\n"
           "newmtl glas_gold\nKd 0.80 0.62 0.22\n"
           // (the red room: names starting with samt, marmor, lack, leder, schirm are drawn as what they are)
           "newmtl samt_rot\nKd 0.55 0.03 0.04\n"
           "newmtl marmor\nKd 0.90 0.88 0.84\n"
           "newmtl marmor_sockel\nKd 0.62 0.60 0.57\n"
           "newmtl lack_hell\nKd 0.86 0.80 0.68\n"
           "newmtl lack_dunkel\nKd 0.05 0.03 0.03\n"
           "newmtl leder\nKd 0.06 0.06 0.06\n"
           "newmtl schirm\nKd 1.00 0.93 0.78\n"
           "newmtl samt_schwarz\nKd 0.05 0.05 0.05\n"
           // a shell (the Philips Pavilion): the 3D view draws it as a wall however it lies
           "newmtl schale\nKd 0.80 0.78 0.74\n";
}

int builtInRoomIndex(const juce::String &fileName)
{
    const auto &rooms = builtInRooms();
    for (int i = 0; i < (int)rooms.size(); ++i)
        if (fileName.equalsIgnoreCase(rooms[(size_t)i].file))
            return i;
    return -1;
}

juce::File writeBuiltInRoom(int index, const juce::File &folder)
{
    const auto &rooms = builtInRooms();
    if (index < 0 || index >= (int)rooms.size())
        return {};
    folder.createDirectory();
    auto put = [&](const juce::String &name, const juce::String &text)
    {
        const auto f = folder.getChildFile(name);
        if (!f.existsAsFile() || f.loadFileAsString() != text)
            f.replaceWithText(text, false, false, "\n");
        return f;
    };
    put(builtInRoomMaterialFile(), builtInRoomMaterials());
    return put(rooms[(size_t)index].file, rooms[(size_t)index].make());
}
} // namespace rysum
