#include "MaterialMaps.h"

namespace rysum
{
using namespace juce::gl;

namespace
{
constexpr int kSize = 1024;

const char* const kVertex = R"(#version 150
out vec2 vQ;
void main()
{
    vec2 p = vec2 (float ((gl_VertexID & 1) * 4 - 1), float ((gl_VertexID & 2) * 2 - 1));
    vQ = p;
    gl_Position = vec4 (p, 0.0, 1.0);
}
)";

// width, height and depth (m) of each tile
const char* const kTiles = R"(
vec3 matTile (int l)
{
    if (l == 0) return vec3 (4.96, 5.12, 0.030);
    if (l == 1) return vec3 (4.0, 4.0, 0.010);
    if (l == 2) return vec3 (3.2, 3.2, 0.018);
    if (l == 3) return vec3 (2.56, 2.56, 0.110);
    if (l == 4) return vec3 (6.4, 6.4, 0.008);
    if (l == 5) return vec3 (4.8, 2.56, 0.007);
    if (l == 6) return vec3 (1.92, 1.92, 0.012);
    if (l == 7) return vec3 (0.41, 0.41, 0.0012);
    return vec3 (1.0, 1.0, 0.004);
}
)";

const char* const kHead = R"(#version 150
in vec2 vQ;
uniform int uLayer;
out vec4 oAlbedo;           // square root of the colour, height
out vec4 oRelief;           // (normal x, y: the second pass,) roughness, hollow
out vec4 oHeight;           // the height, finer than eight bits
)";

const char* const kSurfaces = R"(
float h2 (vec2 p) { vec3 q = fract (vec3 (p.xyx) * 0.1031); q += dot (q, q.yzx + 33.33); return fract ((q.x + q.y) * q.z); }
float pn (vec2 p, vec2 per)
{
    vec2 i = floor (p), f = p - i;
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float a = h2 (mod (i, per)), b = h2 (mod (i + vec2 (1, 0), per)), c = h2 (mod (i + vec2 (0, 1), per)), d = h2 (mod (i + vec2 (1, 1), per));
    return mix (mix (a, b, f.x), mix (c, d, f.x), f.y);
}
float fbm (vec2 t, vec2 per, int oct)
{
    float s = 0.0, a = 0.5, n = 0.0;
    for (int i = 0; i < oct; ++i) { s += a * pn (t * per, per); n += a; a *= 0.55; per *= 2.0; }
    return s / n;
}
// the nearest and the second nearest of scattered points (cells: crystals in tin, chips in stone)
vec3 cells (vec2 t, vec2 per)
{
    vec2 p = t * per, i = floor (p), f = p - i;
    float a = 9.0, b = 9.0, id = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            vec2 g = vec2 (float (x), float (y)), c = mod (i + g, per);
            vec2 r = g + vec2 (h2 (c + 1.7), h2 (c + 9.2)) - f;
            float d = dot (r, r);
            if (d < a) { b = a; a = d; id = h2 (c + 4.4); } else if (d < b) b = d;
        }
    return vec3 (sqrt (a), sqrt (b), id);
}
float edge (float d, float w) { return smoothstep (0.0, w, d); }
// a rounded edge: steep at the joint, level further in
float bevel (float d, float w) { float x = clamp (d / w, 0.0, 1.0); return sqrt (x * (2.0 - x)); }

// t: 0 .. 1 over the tile. Returns the height (0 .. 1 of the tile's depth); colour, roughness and hollow beside it
float surf (vec2 t, out vec3 c, out float r, out float cav)
{
    cav = 1.0;
    if (uLayer == 0)        // ashlar of limestone: 8 x 16 blocks of 62 x 32 cm, every other course offset
    {
        vec2 g = t * vec2 (8.0, 16.0);
        float row = floor (g.y);
        g.x += 0.5 * mod (row, 2.0);
        vec2 id = vec2 (mod (floor (g.x), 8.0), row), f = fract (g) * vec2 (0.62, 0.32);
        float k = h2 (id + 3.0), k2 = h2 (id + 11.0), k3 = h2 (id + 23.0);
        float wob = 0.016 * (fbm (t, vec2 (56.0), 4) - 0.5) + 0.010 * (fbm (t + 0.3, vec2 (18.0), 3) - 0.5);
        float d = min (min (f.x, 0.62 - f.x), min (f.y, 0.32 - f.y)) + wob - 0.006;
        // (corners knocked off here and there)
        vec2 q = min (f, vec2 (0.62, 0.32) - f);
        d -= 0.030 * smoothstep (0.62, 0.95, k3) * exp (-dot (q, q) * 500.0);
        float in1 = edge (d, 0.010), body = bevel (d, 0.030);
        float big = fbm (t + k, vec2 (12.0), 5), fine = fbm (t, vec2 (120.0), 3);
        // the mason's chisel: slanting strokes, each block its own way, worn off on some
        float sl = k2 < 0.5 ? 1.0 : -1.0, ph = (f.x * sl + f.y * (0.5 + 0.5 * k)) * 62.0 + 3.0 * big + k * 9.0;
        float stroke = (0.5 + 0.5 * sin (ph * 6.2831853 * 0.5)) * smoothstep (0.25, 0.7, k3) * (0.4 + 0.6 * smoothstep (0.35, 0.6, big));
        float pit = smoothstep (0.70, 0.84, fbm (t + 0.37, vec2 (90.0), 4)) * smoothstep (0.45, 0.75, fbm (t, vec2 (14.0), 3));
        c = mix (vec3 (0.47, 0.39, 0.29), vec3 (0.66, 0.60, 0.48), k) * (0.74 + 0.5 * big);
        c = mix (c, c * vec3 (1.12, 0.92, 0.72), k2 * 0.7);
        c = mix (c, c * vec3 (0.86, 0.92, 0.96), smoothstep (0.8, 1.0, k3));
        c *= 0.90 + 0.18 * fine + 0.10 * stroke;
        c *= 1.0 - 0.35 * pit;
        c *= mix (vec3 (0.80, 0.76, 0.70), vec3 (1.08), smoothstep (0.35, 0.65, fbm (t + 0.11, vec2 (4.0, 7.0), 4)));
        c = mix (vec3 (0.40, 0.36, 0.29) * (0.7 + 0.5 * fine), c, in1);
        r = mix (0.95, 0.74 + 0.16 * fine, in1);
        cav = mix (0.55, 1.0, body) * (1.0 - 0.3 * pit);
        return in1 * (0.42 * body + 0.22 * k2 + 0.20 * big + 0.05 * stroke + 0.05 * fine - 0.12 * pit) + 0.05 * fine + 0.04;
    }
    if (uLayer == 1)        // lime plaster: laid on with a trowel in sweeps, hair cracks, a few patches gone
    {
        float a = fbm (t, vec2 (5.0), 5), fine = fbm (t, vec2 (150.0), 3);
        vec2 w = vec2 (fbm (t + 0.13, vec2 (6.0), 3), fbm (t + 0.57, vec2 (6.0), 3)) * 0.10;
        float sweep = fbm (t + w, vec2 (7.0, 34.0), 4), sweep2 = fbm (t.yx + w, vec2 (9.0, 28.0), 4);
        float b = mix (sweep, sweep2, smoothstep (0.42, 0.58, fbm (t + 0.71, vec2 (4.0), 3)));
        vec3 ce = cells (t + w * 0.7, vec2 (5.0));
        float crack = (1.0 - smoothstep (0.0, 0.020, ce.y - ce.x)) * 0.8 * smoothstep (0.68, 0.80, fbm (t + 0.4, vec2 (6.0), 3));
        float chip = smoothstep (0.86, 0.88, fbm (t + 0.83, vec2 (7.0), 5));
        c = vec3 (0.76, 0.71, 0.62) * (0.80 + 0.32 * a) * (0.90 + 0.18 * b) * (0.96 + 0.08 * fine);
        c = mix (c, c * vec3 (1.03, 0.97, 0.87), smoothstep (0.4, 0.7, fbm (t + 0.29, vec2 (3.0), 4)));
        c = mix (c, vec3 (0.50, 0.42, 0.32) * (0.8 + 0.4 * fine), 0.75 * chip);
        c *= 1.0 - 0.45 * crack;
        r = 0.80 + 0.14 * fine;
        cav = 1.0 - 0.45 * crack - 0.12 * chip;
        return clamp (0.30 + 0.40 * b + 0.22 * a + 0.08 * fine - 0.28 * chip - 0.22 * crack, 0.0, 1.0);
    }
    if (uLayer == 2 || uLayer == 5)
    {
        // oak: upright panelling of 20 cm (2), floor boards of 16 cm with joints (5). q runs along the grain in y
        float n = 16.0;
        vec2 q = uLayer == 2 ? t : t.yx;
        float col = floor (q.x * n), fx = fract (q.x * n), w = uLayer == 2 ? 0.2 : 0.16, L = uLayer == 2 ? 3.2 : 4.8;
        float k = h2 (vec2 (col, 7.0)), along = q.y + (uLayer == 5 ? k : 0.0);
        float id = uLayer == 5 ? mod (floor (along * 2.0), 2.0) : 0.0;
        k = h2 (vec2 (col, 7.0 + id * 5.0));
        float k2 = h2 (vec2 (col, 31.0 + id * 3.0));
        float d = min (fx, 1.0 - fx) * w, nail = 0.0;
        if (uLayer == 5)
        {
            float j = fract (along * 2.0), dj = min (j, 1.0 - j) * 0.5 * L;
            d = min (d, dj);
            // (two nails at each end)
            vec2 e = vec2 (min (fx, 1.0 - fx) * w - 0.035, dj - 0.03);
            nail = 1.0 - smoothstep (0.0035, 0.005, length (e));
        }
        float bend = fbm (vec2 (q.x + k, q.y), vec2 (32.0, 4.0), 3);
        // a knot now and then: the rings run round it
        vec2 kn = vec2 ((fx - 0.3 - 0.4 * k2) * w, (fract (q.y * 2.0 + k) - 0.5) * 0.5 * L);
        float knot = exp (-dot (kn * vec2 (1.0, 0.45), kn * vec2 (1.0, 0.45)) * 1400.0) * step (0.74, k2);
        float ring = 0.5 + 0.5 * sin ((fx + 1.6 * bend + k * 3.0) * 34.0 + 9.0 * knot);
        float fibre = fbm (vec2 (q.x, q.y + k), vec2 (420.0, 9.0), 3);
        float pore = 0.6 * smoothstep (0.66, 0.84, fbm (vec2 (q.x + 0.3, q.y + k), vec2 (300.0, 14.0), 3));
        float g = 0.55 * ring + 0.45 * fibre;
        vec3 dark = uLayer == 2 ? vec3 (0.12, 0.060, 0.026) : vec3 (0.16, 0.084, 0.038);
        vec3 pale = uLayer == 2 ? vec3 (0.38, 0.22, 0.11) : vec3 (0.48, 0.30, 0.155);
        c = mix (dark, pale, 0.22 + 0.66 * g) * (0.66 + 0.62 * k);
        c = mix (c, c * vec3 (1.10, 0.90, 0.74), k2);
        c = mix (c, vec3 (0.050, 0.024, 0.012), 0.85 * knot);
        c *= 1.0 - 0.45 * pore;
        float in1 = edge (d, uLayer == 2 ? 0.006 : 0.0035), body = bevel (d, uLayer == 2 ? 0.020 : 0.010);
        c *= mix (0.15, 1.0, in1);
        c = mix (c, vec3 (0.06, 0.055, 0.05), nail);
        r = mix (0.9, 0.42 + 0.22 * (1.0 - g) + 0.15 * pore, in1);
        r = mix (r, 0.4, nail);
        cav = mix (0.30, 1.0, body) * (1.0 - 0.25 * pore);
        // (each board a little higher or lower, and hollowed by use)
        float hollow = 4.0 * fx * (1.0 - fx);
        return in1 * (0.55 * body + 0.16 * k + 0.08 * g + 0.08 * fibre - 0.10 * pore + (uLayer == 5 ? -0.08 : 0.08) * hollow - 0.10 * nail) + 0.10;
    }
    if (uLayer == 3)        // a heavy velvet curtain: folds of about 32 cm, no two alike
    {
        float drift = pn (t * vec2 (8.0, 1.0), vec2 (8.0, 1.0)) - 0.5, x = t.x * 8.0 + 0.42 * drift + 0.16 * (pn (t * vec2 (6.0, 2.0) + 0.5, vec2 (6.0, 2.0)) - 0.5);
        float f = 0.5 + 0.5 * cos (x * 6.2831853), which = h2 (vec2 (mod (floor (x + 0.5), 8.0), 3.0));
        float side = 0.5 + 0.5 * cos (x * 6.2831853 * 2.0 + 1.3 + 2.0 * drift);
        float weave = fbm (t, vec2 (256.0), 2), crush = fbm (t + 0.4, vec2 (22.0, 7.0), 4);
        float h = f * sqrt (f) * (0.72 + 0.2 * which) + 0.13 * side * (1.0 - f) + 0.05 * crush;
        c = vec3 (0.28, 0.016, 0.022) * (0.42 + 0.75 * h) * (0.75 + 0.5 * weave) * (0.82 + 0.36 * crush);
        r = 0.92; cav = 0.22 + 0.78 * smoothstep (0.0, 0.75, h);
        return clamp (h + 0.01 * weave, 0.0, 1.0);
    }
    if (uLayer == 4)        // slabs of 80 cm in two stones, worn smooth and hollow by feet
    {
        vec2 g = t * 8.0, id = floor (g), f = fract (g) * 0.8;
        float d = min (min (f.x, 0.8 - f.x), min (f.y, 0.8 - f.y)) - 0.003 + 0.004 * (fbm (t, vec2 (64.0), 3) - 0.5);
        float in1 = edge (d, 0.004), body = bevel (d, 0.014), k = h2 (id + 1.0), k2 = h2 (id + 17.0);
        vec2 turn = k2 < 0.5 ? t : t.yx;
        float cl = fbm (turn + k, vec2 (9.0), 5), fine = fbm (t, vec2 (140.0), 3);
        vec2 warp = vec2 (fbm (t + k, vec2 (5.0), 4), fbm (t + k2, vec2 (5.0), 4)) * 0.18;
        float v1 = 1.0 - smoothstep (0.0, 0.035, abs (fbm (turn + warp + k * 0.7, vec2 (7.0), 5) - 0.5));
        float v2 = 1.0 - smoothstep (0.0, 0.018, abs (fbm (turn - warp + k2, vec2 (16.0), 4) - 0.5));
        bool pale = mod (id.x + id.y, 2.0) < 0.5;
        vec3 base = pale ? vec3 (0.46, 0.42, 0.35) : vec3 (0.175, 0.155, 0.145);
        c = base * (0.80 + 0.28 * k) * (0.68 + 0.62 * cl);
        c += (pale ? vec3 (-0.10, -0.095, -0.085) : vec3 (0.20, 0.18, 0.155)) * (0.8 * v1 + 0.35 * v2) * (0.4 + 0.6 * cl);
        // (shells in the stone, as in Solnhofen or Belgian slabs)
        vec3 ce = cells (t, vec2 (110.0));
        float shell = smoothstep (0.95, 0.97, ce.z) * (1.0 - smoothstep (0.05, 0.13, abs (ce.x - 0.20)));
        c = mix (c, pale ? vec3 (0.36, 0.31, 0.25) : vec3 (0.38, 0.35, 0.31), 0.45 * shell);
        float chip = smoothstep (0.72, 0.80, fbm (t + 0.6, vec2 (60.0), 3)) * (1.0 - smoothstep (0.0, 0.05, d));
        c = mix (vec3 (0.10, 0.092, 0.08), c, in1) * (1.0 - 0.3 * chip);
        r = mix (0.9, 0.24 + 0.30 * cl + 0.06 * fine + 0.2 * chip, in1);
        cav = mix (0.45, 1.0, body);
        return clamp (in1 * (0.55 * body + 0.18 * k + 0.12 * cl + 0.04 * fine - 0.25 * chip) + 0.12, 0.0, 1.0);
    }
    if (uLayer == 6)        // a knotted carpet: a lattice of octagons with stars, in madder, indigo and ochre
    {
        float knots = 192.0;
        vec2 kq = (floor (t * knots) + 0.5) / knots, in2 = fract (t * knots) - 0.5;      // (the pattern goes knot by knot)
        vec2 g = fract (kq * 3.0) - 0.5, a = abs (g);
        float oct = max (max (a.x, a.y), (a.x + a.y) * 0.7071), ang = atan (g.y, g.x);
        vec2 dg = abs (fract (kq * 3.0 + 0.5) - 0.5);
        float dia = dg.x + dg.y, star = length (g) * (1.0 + 0.28 * cos (ang * 8.0));
        vec3 madder = vec3 (0.245, 0.030, 0.026), indigo = vec3 (0.026, 0.042, 0.105), ochre = vec3 (0.42, 0.235, 0.065), ivory = vec3 (0.50, 0.42, 0.30);
        c = madder;
        if (oct < 0.43) c = ochre;
        if (oct < 0.415) c = indigo;
        if (oct < 0.36 && oct > 0.335) c = ivory;
        if (oct < 0.335) c = madder * 0.72;
        if (star < 0.25) c = ochre;
        if (star < 0.215) c = indigo * 1.3;
        if (star < 0.12) c = ivory;
        if (star < 0.075) c = madder * 1.2;
        if (dia < 0.135) c = ivory;
        if (dia < 0.115) c = indigo;
        if (dia < 0.055) c = ochre;
        float abrash = fbm (vec2 (0.3, t.y), vec2 (1.0, 14.0), 3), tuft = h2 (mod (floor (t * knots), knots) + 5.0), big = fbm (t, vec2 (6.0), 4);
        float dome = 1.0 - smoothstep (0.15, 0.62, length (in2)), pile = fbm (t, vec2 (380.0), 2);
        c *= (0.74 + 0.36 * tuft) * (0.78 + 0.44 * abrash) * (0.80 + 0.36 * big) * (0.62 + 0.42 * dome);
        r = 0.97; cav = 0.55 + 0.45 * dome;
        return clamp (0.20 + 0.35 * dome + 0.2 * tuft + 0.15 * big + 0.1 * pile, 0.0, 1.0);
    }
    if (uLayer == 7)        // a fine grain laid over the others from close by
    {
        float f1 = fbm (t, vec2 (60.0), 4);
        c = vec3 (0.5); r = 0.5; cav = f1;
        return f1;
    }
    // 8: organ metal, planed by hand: the crystals of the tin ("spots"), long scratches, dents
    vec3 ce = cells (t + 0.03 * vec2 (fbm (t, vec2 (12.0), 3), fbm (t + 0.5, vec2 (12.0), 3)), vec2 (15.0));
    float rim = smoothstep (0.0, 0.22, ce.y - ce.x);
    float scratch = fbm (t, vec2 (240.0, 5.0), 3), dent = fbm (t + 0.2, vec2 (7.0), 3), fine = fbm (t, vec2 (200.0), 2);
    float spot = rim * (0.55 + 0.45 * ce.z);
    c = mix (vec3 (0.60, 0.60, 0.62), vec3 (0.90, 0.88, 0.83), spot) * (0.94 + 0.12 * scratch);
    r = 0.22 + 0.16 * (1.0 - spot) + 0.14 * scratch + 0.04 * fine;
    cav = 0.9 + 0.1 * rim;
    return clamp (0.35 * dent + 0.28 * rim * ce.z + 0.22 * scratch + 0.1 * fine, 0.0, 1.0);
}
)";
const char* const kMain = R"(
void main()
{
    vec2 t = vQ * 0.5 + 0.5;
    vec3 c; float r, cav, h = clamp (surf (t, c, r, cav), 0.0, 1.0);
    oAlbedo = vec4 (sqrt (clamp (c, 0.0, 1.0)), h);
    oRelief = vec4 (0.5, 0.5, r, cav);
    oHeight = vec4 (h);
}
)";
// the second pass: which way the surface faces, from the heights beside each point
const char* const kSlope = R"(#version 150
uniform int uLayer;
uniform sampler2D uHeight;
out vec4 oRelief;
)";
const char* const kSlopeMain = R"(
void main()
{
    ivec2 p = ivec2 (gl_FragCoord.xy), n = textureSize (uHeight, 0);
    vec3 size = matTile (uLayer);
    float l = texelFetch (uHeight, (p + ivec2 (n.x - 1, 0)) % n, 0).r, r = texelFetch (uHeight, (p + ivec2 (1, 0)) % n, 0).r;
    float b = texelFetch (uHeight, (p + ivec2 (0, n.y - 1)) % n, 0).r, t = texelFetch (uHeight, (p + ivec2 (0, 1)) % n, 0).r;
    vec3 k = normalize (vec3 (-vec2 (r - l, t - b) * 0.5 * size.z * vec2 (n) / size.xy, 1.0));
    oRelief = vec4 (k.xy * 0.5 + 0.5, 0.0, 0.0);
}
)";

GLuint compile (GLenum kind, const juce::String& text, juce::String& why)
{
    const GLuint s = glCreateShader (kind);
    const auto utf = text.toStdString();
    const char* p = utf.c_str();
    glShaderSource (s, 1, &p, nullptr);
    glCompileShader (s);
    GLint good = 0;
    glGetShaderiv (s, GL_COMPILE_STATUS, &good);
    if (good != 0) return s;
    char log[1024] {};
    glGetShaderInfoLog (s, 1023, nullptr, log);
    why = "materials: " + juce::String (log);
    glDeleteShader (s);
    return 0;
}
} // namespace

const char* MaterialMaps::tileFunction() { return kTiles; }

bool MaterialMaps::create (juce::String& why)
{
    if (isMade()) return true;
    if (glTexImage3D == nullptr || glFramebufferTextureLayer == nullptr || glGenVertexArrays == nullptr) { why = "OpenGL 3.2 fehlt"; return false; }
    while (glGetError() != GL_NO_ERROR) {}
    // (for working on them without a build, as PhotoGpu's shaders)
    juce::String surfaces (kSurfaces);
    if (const auto folder = juce::SystemStats::getEnvironmentVariable ("RYSUM_PHOTO_SHADERS", {}); folder.isNotEmpty())
        if (const auto f = juce::File (folder).getChildFile ("materials.glsl"); f.existsAsFile()) surfaces = f.loadFileAsString();
    const GLuint vs = compile (GL_VERTEX_SHADER, kVertex, why);
    if (vs == 0) return false;
    auto link = [&] (const juce::String& text, std::initializer_list<const char*> outs) -> GLuint
    {
        const GLuint fs = compile (GL_FRAGMENT_SHADER, text, why);
        if (fs == 0) return 0;
        const GLuint p = glCreateProgram();
        glAttachShader (p, vs); glAttachShader (p, fs);
        GLuint k = 0;
        for (auto* o : outs) glBindFragDataLocation (p, k++, o);
        glLinkProgram (p);
        glDeleteShader (fs);
        GLint good = 0;
        glGetProgramiv (p, GL_LINK_STATUS, &good);
        if (good != 0) return p;
        why = "materials: link";
        glDeleteProgram (p);
        return 0;
    };
    const GLuint prog = link (juce::String (kHead) + kTiles + surfaces + kMain, { "oAlbedo", "oRelief", "oHeight" });
    const GLuint slope = prog != 0 ? link (juce::String (kSlope) + kTiles + kSlopeMain, { "oRelief" }) : 0;
    glDeleteShader (vs);
    if (slope == 0) { if (prog != 0) glDeleteProgram (prog); return false; }

    GLint prevFbo = 0, vp[4] {};
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv (GL_VIEWPORT, vp);
    for (auto* t : { &colour, &relief })
    {
        GLuint id = 0;
        glGenTextures (1, &id);
        *t = id;
        glBindTexture (GL_TEXTURE_2D_ARRAY, id);
        glTexImage3D (GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kSize, kSize, numLayers, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glGetError();
        // (seen at a flat angle a floor stays sharp; not every card has it, then the error is swallowed)
        glTexParameterf (GL_TEXTURE_2D_ARRAY, (GLenum) 0x84FE, 6.0f);
        glGetError();
    }
    GLuint fbo = 0, vao = 0, high = 0;
    glGenTextures (1, &high);
    glBindTexture (GL_TEXTURE_2D, high);
    glTexImage2D (GL_TEXTURE_2D, 0, GL_R16F, kSize, kSize, 0, GL_RED, GL_FLOAT, nullptr);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers (1, &fbo);
    glGenVertexArrays (1, &vao);
    glBindFramebuffer (GL_FRAMEBUFFER, fbo);
    glViewport (0, 0, kSize, kSize);
    glDisable (GL_DEPTH_TEST); glDisable (GL_BLEND); glDisable (GL_SCISSOR_TEST); glDisable (GL_CULL_FACE);
    glActiveTexture (GL_TEXTURE0);
    glBindVertexArray (vao);
    const GLenum all[] { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2 };
    bool done = true;
    for (int l = 0; l < numLayers; ++l)
    {
        glFramebufferTextureLayer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, colour, 0, l);
        glFramebufferTextureLayer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, relief, 0, l);
        glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, high, 0);
        glDrawBuffers (3, all);
        done = done && glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindTexture (GL_TEXTURE_2D, 0);
        glUseProgram (prog);
        glUniform1i (glGetUniformLocation (prog, "uLayer"), l);
        glDrawArrays (GL_TRIANGLES, 0, 3);
        glFramebufferTextureLayer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, relief, 0, l);
        glFramebufferTextureLayer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, 0, 0, 0);
        glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, 0, 0);
        glDrawBuffers (1, all);
        glColorMask (GL_TRUE, GL_TRUE, GL_FALSE, GL_FALSE);
        glBindTexture (GL_TEXTURE_2D, high);
        glUseProgram (slope);
        glUniform1i (glGetUniformLocation (slope, "uHeight"), 0);
        glUniform1i (glGetUniformLocation (slope, "uLayer"), l);
        glDrawArrays (GL_TRIANGLES, 0, 3);
        glColorMask (GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    for (auto t : { colour, relief }) { glBindTexture (GL_TEXTURE_2D_ARRAY, t); glGenerateMipmap (GL_TEXTURE_2D_ARRAY); }
    glBindTexture (GL_TEXTURE_2D_ARRAY, 0);
    glBindVertexArray (0);
    glUseProgram (0);
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) prevFbo);
    glViewport (vp[0], vp[1], vp[2], vp[3]);
    glDeleteFramebuffers (1, &fbo);
    glDeleteVertexArrays (1, &vao);
    glDeleteProgram (prog);
    glDeleteProgram (slope);
    glBindTexture (GL_TEXTURE_2D, 0);
    glDeleteTextures (1, &high);
    const auto err = glGetError();
    if (! done || err != GL_NO_ERROR) { why = "materials: OpenGL " + juce::String::toHexString ((int) err); release(); return false; }
    return true;
}

void MaterialMaps::release()
{
    for (auto* t : { &colour, &relief })
    {
        const GLuint id = *t;
        if (id != 0) glDeleteTextures (1, &id);
        *t = 0;
    }
}
} // namespace rysum
