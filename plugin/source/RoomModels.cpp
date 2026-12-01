#include "RoomModels.h"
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

using P2 = std::array<float, 2>;
using P3 = std::array<float, 3>;

/** the Philips Pavilion's shape: the ground line, the rulings, the two skins (see below) */
struct PavGeom
{
    static constexpr int kRows = 6; // steps up every ruling
    int n = 0;                      // rulings
    P2 O{};                         // the middle (under the roof between the ridges)
    std::vector<P2> g;              // the ground line, one point per ruling
    std::vector<P3> in, out;        // the inner and outer skin: ruling i, step k at [i * (kRows + 1) + k]
    P3 mid{}, midOut{};             // the middle of the roof, inside and out
    P3 peak[3]{};                   // the three peaks
};

PavGeom pavilionGeom()
{
    // The Philips Pavilion (Le Corbusier / Iannis Xenakis, Expo 58, Brussels; pulled down in 1959):
    // a tent of thin concrete shells over a "stomach" - a floor plan of about 25 x 40 m that narrows
    // to the way in (front left) and the way out (back right). The shells are ruled surfaces: every
    // one of them is made of straight lines. Here each straight line (a ruling) runs from the ground
    // line up to one of three straight ridges between the three peaks (22, 18 and 13 m high); where
    // the ground line runs straight, the strip between two rulings is a hyperbolic paraboloid, where it
    // curves, it is close to a conoid. The roof between the ridges is flat. Two skins 12 cm apart (the
    // 5 cm shell and the sprayed lining, a little thicker than it was, so the solid is easy to hit),
    // closed at the ground. The real shells met in sharp ridges and their exact lines are only known
    // from drawings and photos: this is the shape in its main lines, not a survey.
    // the ground line through these points (counter-clockwise, x across, y along)
    static const P2 ctl[]{{4.0f, 0.0f},   {8.5f, 2.0f},   {14.0f, 6.0f},  {21.0f, 8.0f},
                          {25.0f, 13.0f}, {24.5f, 21.0f}, {22.0f, 29.0f}, {23.5f, 35.0f},
                          {21.0f, 40.0f}, {17.0f, 36.5f}, {11.0f, 33.0f}, {4.5f, 31.0f},
                          {1.0f, 24.0f},  {0.0f, 15.0f},  {1.5f, 7.0f},   {1.2f, 2.5f}};
    constexpr int nc = (int)(sizeof(ctl) / sizeof(ctl[0]));
    // the three peaks
    static const P3 peak[3]{{6.5f, 24.0f, 22.0f}, {19.0f, 12.0f, 18.0f}, {19.5f, 32.0f, 13.0f}};
    const P2 O{(peak[0][0] + peak[1][0] + peak[2][0]) / 3.0f, (peak[0][1] + peak[1][1] + peak[2][1]) / 3.0f};
    // the ground line, smooth (Catmull-Rom through the points, three steps between two)
    std::vector<P2> g;
    for (int i = 0; i < nc; ++i)
        for (int s = 0; s < 3; ++s)
        {
            const P2 &p0 = ctl[(i + nc - 1) % nc], &p1 = ctl[i], &p2 = ctl[(i + 1) % nc], &p3 = ctl[(i + 2) % nc];
            const float t = (float)s / 3.0f, t2 = t * t, t3 = t2 * t;
            P2 q;
            for (int k = 0; k < 2; ++k)
                q[(size_t)k] = 0.5f * (2.0f * p1[(size_t)k] + (p2[(size_t)k] - p0[(size_t)k]) * t +
                                       (2.0f * p0[(size_t)k] - 5.0f * p1[(size_t)k] + 4.0f * p2[(size_t)k] - p3[(size_t)k]) * t2 +
                                       (3.0f * p1[(size_t)k] - p0[(size_t)k] - 3.0f * p2[(size_t)k] + p3[(size_t)k]) * t3);
            g.push_back(q);
        }
    auto angleOf = [&](float x, float y) { return std::atan2(y - O[1], x - O[0]); };
    // a ruling through every peak: the ground point straight out from the middle through the peak
    for (const auto &pk : peak)
    {
        const float a = angleOf(pk[0], pk[1]);
        for (size_t i = 0; i < g.size(); ++i)
        {
            const P2 &p = g[i], &q = g[(i + 1) % g.size()];
            const float da = std::remainder(angleOf(q[0], q[1]) - angleOf(p[0], p[1]), 2.0f * kPi),
                        dp = std::remainder(a - angleOf(p[0], p[1]), 2.0f * kPi);
            if (da > 0.0f && dp >= 0.0f && dp < da)
            {
                // where the ray from the middle meets the ground line between p and q
                const float dx = std::cos(a), dy = std::sin(a), ex = q[0] - p[0], ey = q[1] - p[1];
                const float den = dx * ey - dy * ex;
                const float t = ((p[0] - O[0]) * ey - (p[1] - O[1]) * ex) / den;
                g.insert(g.begin() + (std::ptrdiff_t)(i + 1), P2{O[0] + t * dx, O[1] + t * dy});
                break;
            }
        }
    }
    const int n = (int)g.size();
    // the top end of each ruling: where the line from the middle towards its ground point meets the
    // ridges (the edges of the triangle of peaks)
    std::vector<P3> top((size_t)n);
    for (int i = 0; i < n; ++i)
    {
        const float dx = g[(size_t)i][0] - O[0], dy = g[(size_t)i][1] - O[1];
        float best = 1.0e30f;
        for (int e = 0; e < 3; ++e)
        {
            const P3 &a = peak[e], &b = peak[(e + 1) % 3];
            const float ex = b[0] - a[0], ey = b[1] - a[1], den = dx * ey - dy * ex;
            if (std::abs(den) < 1.0e-9f)
                continue;
            const float t = ((a[0] - O[0]) * ey - (a[1] - O[1]) * ex) / den,
                        u = ((a[0] - O[0]) * dy - (a[1] - O[1]) * dx) / den;
            if (t > 0.0f && t < best && u > -1.0e-4f && u < 1.0f + 1.0e-4f)
            {
                const float uu = juce::jlimit(0.0f, 1.0f, u);
                best = t;
                top[(size_t)i] = {a[0] + uu * ex, a[1] + uu * ey, a[2] + uu * (b[2] - a[2])};
            }
        }
        for (const auto &pk : peak) // (the peaks themselves exactly)
            if (std::abs(top[(size_t)i][0] - pk[0]) + std::abs(top[(size_t)i][1] - pk[1]) < 1.0e-2f)
                top[(size_t)i] = pk;
    }
    // the flat roof between the ridges: its height above the middle
    float zMid;
    {
        const P3 &a = peak[0], &b = peak[1], &c = peak[2];
        const float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2], vx = c[0] - a[0], vy = c[1] - a[1],
                    vz = c[2] - a[2];
        const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        zMid = a[2] - (nx * (O[0] - a[0]) + ny * (O[1] - a[1])) / nz;
    }
    // the inner skin as a grid: ruling i, step k up it (0 = ground, kRows = the ridge)
    constexpr int kRows = 6;
    std::vector<P3> in((size_t)(n * (kRows + 1)));
    auto at = [&](int i, int k) -> P3 & { return in[(size_t)(((i % n + n) % n) * (kRows + 1) + k)]; };
    for (int i = 0; i < n; ++i)
        for (int k = 0; k <= kRows; ++k)
        {
            const float v = (float)k / (float)kRows;
            const P3 &t = top[(size_t)i];
            at(i, k) = {g[(size_t)i][0] + v * (t[0] - g[(size_t)i][0]), g[(size_t)i][1] + v * (t[1] - g[(size_t)i][1]), v * t[2]};
        }
    const P3 mid{O[0], O[1], zMid};
    // outwards at every point of the grid: the mean of the faces around it, away from the inside
    auto sub = [](const P3 &a, const P3 &b) { return P3{a[0] - b[0], a[1] - b[1], a[2] - b[2]}; };
    auto cross = [](const P3 &a, const P3 &b)
    { return P3{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; };
    const P3 inside{O[0], O[1], 3.0f};
    std::vector<P3> nrm(in.size(), P3{0.0f, 0.0f, 0.0f});
    auto addFace = [&](int i0, int k0, const P3 &fn)
    {
        auto &q = nrm[(size_t)(((i0 % n + n) % n) * (kRows + 1) + k0)];
        q = {q[0] + fn[0], q[1] + fn[1], q[2] + fn[2]};
    };
    auto outward = [&](P3 fn, const P3 &p)
    {
        const P3 d = sub(p, inside);
        if (fn[0] * d[0] + fn[1] * d[1] + fn[2] * d[2] < 0.0f)
            fn = {-fn[0], -fn[1], -fn[2]};
        const float l = std::sqrt(fn[0] * fn[0] + fn[1] * fn[1] + fn[2] * fn[2]);
        return l > 1.0e-9f ? P3{fn[0] / l, fn[1] / l, fn[2] / l} : P3{0.0f, 0.0f, 0.0f};
    };
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < kRows; ++k)
        {
            const P3 fn = outward(cross(sub(at(i + 1, k), at(i, k)), sub(at(i, k + 1), at(i, k))), at(i, k));
            for (auto [a, b] : {std::pair<int, int>{i, k}, {i + 1, k}, {i, k + 1}, {i + 1, k + 1}})
                addFace(a, b, fn);
        }
    const P3 roofUp = outward(P3{0.0f, 0.0f, 1.0f}, mid);
    for (int i = 0; i < n; ++i)
    {
        const P3 fn = outward(cross(sub(at(i + 1, kRows), at(i, kRows)), sub(mid, at(i, kRows))), mid);
        addFace(i, kRows, fn);
        addFace(i + 1, kRows, fn);
    }
    constexpr float kSkin = 0.12f;
    std::vector<P3> out(in.size());
    for (size_t j = 0; j < in.size(); ++j)
    {
        P3 d = outward(nrm[j], in[j]);
        if (j % (size_t)(kRows + 1) == 0)
        {
            // on the ground: straight out, level
            const float l = std::sqrt(d[0] * d[0] + d[1] * d[1]);
            d = l > 1.0e-6f ? P3{d[0] / l, d[1] / l, 0.0f} : P3{0.0f, 0.0f, 0.0f};
        }
        out[j] = {in[j][0] + kSkin * d[0], in[j][1] + kSkin * d[1], in[j][2] + kSkin * d[2]};
    }
    const P3 midOut{mid[0] + kSkin * roofUp[0], mid[1] + kSkin * roofUp[1], mid[2] + kSkin * roofUp[2]};

    PavGeom geo;
    for (int k = 0; k < 3; ++k)
        geo.peak[k] = peak[k];
    geo.n = n;
    geo.O = O;
    geo.g = g;
    geo.in = in;
    geo.out = out;
    geo.mid = mid;
    geo.midOut = midOut;
    return geo;
}

juce::String makePhilipsPavillon()
{
    const auto geo = pavilionGeom();
    const int n = geo.n;
    constexpr int kRows = PavGeom::kRows;
    const auto &in = geo.in, &out = geo.out;
    const P2 O = geo.O;
    const P3 mid = geo.mid, midOut = geo.midOut;
    auto at = [&](int i, int k) -> const P3 & { return in[(size_t)(((i % n + n) % n) * (kRows + 1) + k)]; };
    auto outAt = [&](int i, int k) -> const P3 & { return out[(size_t)(((i % n + n) % n) * (kRows + 1) + k)]; };
    Obj o("Philips-Pavillon (Expo 58)");
    auto v = [&o](const P3 &p) { return o.v(p[0], p[1], p[2]); };
    // the floor
    o.mat("boden");
    {
        const int c = o.v(O[0], O[1], 0.0f);
        std::vector<int> e;
        for (int i = 0; i < n; ++i)
            e.push_back(v(at(i, 0)));
        for (int i = 0; i < n; ++i)
            o.tri(c, e[(size_t)i], e[(size_t)((i + 1) % n)]);
    }
    // the two skins and the roof between the ridges
    for (int skin = 0; skin < 2; ++skin)
    {
        o.mat(skin == 0 ? "hell" : "stein");
        auto &grid = skin == 0 ? in : out;
        std::vector<int> id(grid.size());
        for (size_t j = 0; j < grid.size(); ++j)
            id[j] = v(grid[j]);
        auto idAt = [&](int i, int k) { return id[(size_t)(((i % n + n) % n) * (kRows + 1) + k)]; };
        for (int i = 0; i < n; ++i)
            for (int k = 0; k < kRows; ++k)
            {
                // (two triangles: the four corners of a strip of a ruled surface do not lie in a plane)
                o.tri(idAt(i, k), idAt(i + 1, k), idAt(i + 1, k + 1));
                o.tri(idAt(i, k), idAt(i + 1, k + 1), idAt(i, k + 1));
            }
        const int c = v(skin == 0 ? mid : midOut);
        for (int i = 0; i < n; ++i)
            o.tri(idAt(i, kRows), idAt(i + 1, kRows), c);
    }
    // the foot of the shell, where the two skins meet the ground
    o.mat("stein");
    for (int i = 0; i < n; ++i)
        o.quad(v(at(i, 0)), v(at(i + 1, 0)), v(outAt(i + 1, 0)), v(outAt(i, 0)));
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
        // the pavilion's shells were lined with sprayed asbestos: it swallowed most of the sound (a
        // reverberation time of about 0.7 s, as reconstructed; the floor bare concrete)
        {"rysum_philips_pavillon.obj", "Philips-Pavillon", "25 x 40 x 22 m: Schalen von Xenakis, Expo 58, trocken", 0.53f,
         0.5f, makePhilipsPavillon, 0.65f, 0.14f, 0.6f, 0.5f}};
    return rooms;
}

std::vector<std::array<float, 3>> pavilionRoute(int route, int count, float inset)
{
    std::vector<std::array<float, 3>> pts;
    if (route < 0 || route >= kPavilionRoutes || count < 1)
        return pts;
    const auto geo = pavilionGeom();
    const int n = geo.n;
    constexpr int kRows = PavGeom::kRows;
    auto at = [&](int i, int k) -> const P3 & { return geo.in[(size_t)(((i % n + n) % n) * (kRows + 1) + k)]; };
    // where the loaded model has its corner (it is moved there by its lowest point)
    float lo[3]{1.0e30f, 1.0e30f, 1.0e30f};
    for (const auto *grid : {&geo.in, &geo.out})
        for (const auto &q : *grid)
            for (int c = 0; c < 3; ++c)
                lo[c] = juce::jmin(lo[c], q[(size_t)c]);
    // a point on the inner skin: 'a' = the direction from the middle (radians), 'v' = how far up the
    // rulings there (0 ground .. 1 ridge)
    std::vector<float> ang((size_t)n);
    for (int i = 0; i < n; ++i)
        ang[(size_t)i] = std::atan2(geo.g[(size_t)i][1] - geo.O[1], geo.g[(size_t)i][0] - geo.O[0]);
    auto surf = [&](float a, float v) -> P3
    {
        for (int i = 0; i < n; ++i)
        {
            const float span = std::remainder(ang[(size_t)((i + 1) % n)] - ang[(size_t)i], 2.0f * kPi),
                        off = std::remainder(a - ang[(size_t)i], 2.0f * kPi);
            if (span > 0.0f && off >= 0.0f && off <= span)
            {
                const float f = off / span;
                P3 r;
                for (int c = 0; c < 3; ++c)
                {
                    const float p0 = at(i, 0)[(size_t)c] + v * (at(i, kRows)[(size_t)c] - at(i, 0)[(size_t)c]),
                                p1 = at(i + 1, 0)[(size_t)c] + v * (at(i + 1, kRows)[(size_t)c] - at(i + 1, 0)[(size_t)c]);
                    r[(size_t)c] = p0 + f * (p1 - p0);
                }
                return r;
            }
        }
        return at(0, 0);
    };
    // ... moved 'inset' inwards (across the skin, towards the inside). Its direction is the mean of the
    // surfaces on either side: on a peak's ruling two shells meet in a crease, and the one side's
    // direction alone may lead behind the other
    auto inside = [&](float a, float v) -> P3
    {
        const P3 p = surf(a, v), pv = surf(a, juce::jmin(1.0f, v + 0.01f));
        const P3 dv{pv[0] - p[0], pv[1] - p[1], pv[2] - p[2]};
        const P3 toIn{geo.O[0] - p[0], geo.O[1] - p[1], 3.0f - p[2]};
        P3 sum{0.0f, 0.0f, 0.0f};
        for (float side : {0.01f, -0.01f})
        {
            const P3 pa = surf(a + side, v);
            const P3 da{pa[0] - p[0], pa[1] - p[1], pa[2] - p[2]};
            const P3 nn{da[1] * dv[2] - da[2] * dv[1], da[2] * dv[0] - da[0] * dv[2], da[0] * dv[1] - da[1] * dv[0]};
            const float l = std::sqrt(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
            if (l < 1.0e-9f)
                continue;
            const float sgn = (nn[0] * toIn[0] + nn[1] * toIn[1] + nn[2] * toIn[2] < 0.0f ? -1.0f : 1.0f) / l;
            sum = {sum[0] + sgn * nn[0], sum[1] + sgn * nn[1], sum[2] + sgn * nn[2]};
        }
        const float l = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
        if (l < 1.0e-9f)
            return p;
        return {p[0] + inset * sum[0] / l, p[1] + inset * sum[1] / l, p[2] + inset * sum[2] / l};
    };
    auto angleOf = [&](float x, float y) { return std::atan2(y - geo.O[1], x - geo.O[0]); };
    const float in0 = angleOf(4.0f, 0.0f), out0 = angleOf(21.0f, 40.0f); // the way in, the way out
    const float pA = angleOf(geo.peak[0][0], geo.peak[0][1]), pB = angleOf(geo.peak[1][0], geo.peak[1][1]),
                pC = angleOf(geo.peak[2][0], geo.peak[2][1]);
    auto unwrapAfter = [](float a, float from, bool up) // 'a' as the next angle going up (ccw) or down
    {
        while (up && a < from)
            a += 2.0f * kPi;
        while (!up && a > from)
            a -= 2.0f * kPi;
        return a;
    };
    // the route as corners (direction, height up the rulings), followed straight between them
    std::vector<std::array<float, 2>> c;
    constexpr float top = 0.9f; // (below the ridges and peaks: the spikes are narrow up there)
    if (route == 0)
    {
        // round the walls at about a quarter of their height, from the way in, counter-clockwise
        for (int k = 0; k <= 8; ++k)
            c.push_back({in0 + 2.0f * kPi * (float)k / 8.0f, 0.22f});
    }
    else if (route == 1)
    {
        // from the way in, low, up the left wall to the highest peak
        c.push_back({in0, 0.06f});
        c.push_back({unwrapAfter(pA, in0, false), top});
    }
    else
    {
        // from the second peak along the ridge to the third, down to the way out
        c.push_back({pB, top});
        const float b = unwrapAfter(pC, pB, true);
        c.push_back({b, top});
        c.push_back({unwrapAfter(out0, b, true), 0.1f});
    }
    // densely along it, then 'count' points evenly by length
    std::vector<P3> dense;
    for (size_t k = 0; k + 1 < c.size(); ++k)
        for (int j = 0; j < 200; ++j)
        {
            const float f = (float)j / 200.0f;
            dense.push_back(inside(c[k][0] + f * (c[k + 1][0] - c[k][0]), c[k][1] + f * (c[k + 1][1] - c[k][1])));
        }
    dense.push_back(inside(c.back()[0], c.back()[1]));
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
        pts.push_back({dense[j][0] + f * (dense[j1][0] - dense[j][0]) - lo[0],
                       dense[j][1] + f * (dense[j1][1] - dense[j][1]) - lo[1],
                       dense[j][2] + f * (dense[j1][2] - dense[j][2]) - lo[2]});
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
           "newmtl boden\nKd 0.50 0.49 0.46\n";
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
