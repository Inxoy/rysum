#include "Glitch.h"
#include <cmath>
#include <vector>
#include <algorithm>
#include <thread>

namespace rysum::glitch
{
namespace
{
inline uint32_t h3 (uint32_t a, uint32_t b, uint32_t c) noexcept { return hash (a ^ hash (b ^ hash (c))); }
inline int roundi (float v) noexcept { return (int) std::floor (v + 0.5f); }
inline int clampi (int v, int lo, int hi) noexcept { return v < lo ? lo : (v > hi ? hi : v); }
struct C3 { float r, g, b; };
inline C3 unpack (uint32_t p) noexcept { return { (float) ((p >> 16) & 255u), (float) ((p >> 8) & 255u), (float) (p & 255u) }; }
inline uint32_t pack (C3 c) noexcept
{
    auto q = [] (float v) { return (uint32_t) clampi (roundi (v), 0, 255); };
    return 0xff000000u | (q (c.r) << 16) | (q (c.g) << 8) | q (c.b);
}
inline float lum (C3 c) noexcept { return (3.0f * c.r + 6.0f * c.g + c.b) / 2550.0f; }

/** fn (begin, end) over 0 .. n in bands, on all cores (the stages are independent per row, the sort per column) */
template <typename F> void par (int n, F&& fn)
{
    const int t = juce::jlimit (1, 8, (int) std::thread::hardware_concurrency());
    if (t == 1 || n < 64) { fn (0, n); return; }
    std::vector<std::thread> th;
    for (int i = 1; i < t; ++i)
        th.emplace_back ([&fn, n, t, i] { fn (n * i / t, n * (i + 1) / t); });
    fn (0, n / t);
    for (auto& x : th) x.join();
}

/** the picture as plain pixels (0xAARRGGBB), rows top to bottom */
void readPixels (const juce::Image& im, std::vector<uint32_t>& px)
{
    const int w = im.getWidth(), h = im.getHeight();
    px.resize ((size_t) w * (size_t) h);
    const juce::Image::BitmapData bd (im, juce::Image::BitmapData::readOnly);
    if (im.getFormat() == juce::Image::ARGB && bd.pixelStride == 4)
    {
        // (the pictures here are opaque: the premultiplied colour is the colour)
        for (int y = 0; y < h; ++y)
        {
            const auto* row = (const uint32_t*) bd.getLinePointer (y);
            auto* dst = px.data() + (size_t) y * (size_t) w;
            for (int x = 0; x < w; ++x) dst[x] = row[x] | 0xff000000u;
        }
        return;
    }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const auto c = bd.getPixelColour (x, y);
            px[(size_t) y * (size_t) w + (size_t) x] = 0xff000000u | ((uint32_t) c.getRed() << 16) | ((uint32_t) c.getGreen() << 8) | (uint32_t) c.getBlue();
        }
}
} // namespace

// ---------------------------------------------------------------------------------------------------------------
Frame Driver::step (const Settings& s, int attacks, float vel, float dt, float flowX, float flowY, bool headset)
{
    Frame f;
    ++frame;
    f.frame = frame;
    bool fresh = false;
    if (attacksSeen < 0) attacksSeen = attacks;
    if (attacks != attacksSeen)
    {
        fresh = true;
        attacksSeen = attacks;
        env = std::max (env, 0.5f + 0.5f * juce::jlimit (0.0f, 1.0f, vel));
        ++attackEpoch;
    }
    env *= std::exp (-juce::jmax (0.0f, dt) / juce::jmax (0.02f, s.time));
    const float att = juce::jlimit (0.0f, 1.0f, s.attack);
    const float gain = (1.0f - att) + att * env;
    auto g = [gain] (float v) { return juce::jlimit (0.0f, 1.0f, v * gain); };
    f.a = { g (s.a.mosh), g (s.a.sort), g (s.a.split), g (s.a.crush), g (s.a.tear), g (s.a.scan), g (s.a.stutter) };
    if (headset)
    {
        // (in the headset: nothing that stops or drags the world, the rest at half)
        f.a.mosh = f.a.stutter = 0.0f;
        f.a.sort *= 0.5f; f.a.split *= 0.5f; f.a.crush *= 0.5f; f.a.tear *= 0.5f; f.a.scan *= 0.5f;
    }
    // Stottern: a few frames stand still, started by an attack or by chance
    if (holdLeft > 0)
    {
        --holdLeft;
        f.hold = true;
    }
    else if (f.a.stutter > 0.02f && (fresh || hash01 (h3 (frame, f.seed, 31u)) < f.a.stutter * 0.08f))
        holdLeft = 1 + roundi (f.a.stutter * 6.0f);
    if (f.a.stutter <= 0.0f) { holdLeft = 0; f.hold = false; }
    f.epoch = attackEpoch * 7919u + frame / 45u;
    f.flowX = flowX; f.flowY = flowY;
    return f;
}

// ---------------------------------------------------------------------------------------------------------------
const juce::Image& Pass::run (const juce::Image& src, const Frame& f)
{
    if (! f.active() || ! src.isValid())
    {
        prev = {};
        return src;
    }
    const int W = src.getWidth(), H = src.getHeight();
    // (painted twice for one frame: the same picture again, the mosh not dragged twice)
    if (f.frame == lastFrame && out.isValid() && out.getWidth() == W && out.getHeight() == H) return out;
    lastFrame = f.frame;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    const float u = (float) std::min (W, H) / 1080.0f;
    const auto& a = f.a;
    std::vector<uint32_t> s0, s1;
    readPixels (src, s0);
    const size_t n = s0.size();
    auto at = [W] (const std::vector<uint32_t>& v, int x, int y) { return v[(size_t) y * (size_t) W + (size_t) x]; };

    // 1. Bloecke
    s1 = s0;
    if (a.crush > 0.0f)
    {
        const int B = std::max (1, roundi (u * (2.0f + 14.0f * a.crush)));
        const int L = std::max (2, roundi (40.0f - 30.0f * a.crush));
        auto q = [L] (float c) { return std::floor (std::floor (c * (float) L / 256.0f) * 255.0f / (float) (L - 1) + 0.5f); };
        par (H, [&] (int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < W; ++x)
            {
                const int bx = x / B, by = y / B;
                const bool off = hash01 (h3 ((uint32_t) bx * 73856093u ^ (uint32_t) by * 19349663u, f.frame / 3u, f.seed)) < a.crush * 0.2f;
                const int sx = std::min (bx * B + B / 2 + (off ? B : 0), W - 1), sy = std::min (by * B + B / 2, H - 1);
                const C3 c = unpack (at (s0, sx, sy));
                s1[(size_t) y * (size_t) W + (size_t) x] = pack ({ q (c.r), q (c.g), q (c.b) });
            }
        });
    }
    // 2. Pixel sortieren: per cell (k x k pixels), in the cells' columns
    std::vector<uint32_t> s2 = s1;
    if (a.sort > 0.0f)
    {
        const int k = std::max (1, roundi (2.0f * u));
        const int cw = (W + k - 1) / k, ch = (H + k - 1) / k;
        const float lo = 0.6f - 0.55f * a.sort + (hash01 (h3 (f.frame, f.seed, 77u)) - 0.5f) * 0.06f, hi = 0.95f;
        std::vector<C3> cell ((size_t) cw * (size_t) ch);
        std::vector<float> lm (cell.size());
        std::vector<uint8_t> in (cell.size());
        par (ch, [&] (int r0, int r1) {
        for (int cy = r0; cy < r1; ++cy)
            for (int cx = 0; cx < cw; ++cx)
            {
                const size_t i = (size_t) cy * (size_t) cw + (size_t) cx;
                cell[i] = unpack (at (s1, std::min (cx * k + k / 2, W - 1), std::min (cy * k + k / 2, H - 1)));
                lm[i] = lum (cell[i]);
                in[i] = lm[i] >= lo && lm[i] <= hi ? 1 : 0;
            }
        });
        constexpr int kWin = 48;                    // (the card looks this many cells up and down)
        const C3 rb { kRubric[0], kRubric[1], kRubric[2] };
        const float tint = 0.2f * a.sort;
        std::vector<C3> res (cell.size());
        std::vector<uint8_t> done (cell.size(), 0);
        auto paint = [&] (int cx, int cy, int start, int end, size_t dk, size_t br)
        {
            const size_t i0 = (size_t) cy * (size_t) cw + (size_t) cx;
            const float t = (float) (cy - start) / (float) std::max (1, end - start);
            C3 c { cell[dk].r + (cell[br].r - cell[dk].r) * t, cell[dk].g + (cell[br].g - cell[dk].g) * t, cell[dk].b + (cell[br].b - cell[dk].b) * t };
            res[i0] = { c.r + (rb.r - c.r) * tint, c.g + (rb.g - c.g) * tint, c.b + (rb.b - c.b) * tint };
            done[i0] = 1;
        };
        par (cw, [&] (int c0, int c1) {
        for (int cx = c0; cx < c1; ++cx)
            for (int cy = 0; cy < ch; ++cy)
            {
                const size_t i0 = (size_t) cy * (size_t) cw + (size_t) cx;
                if (! in[i0]) continue;
                int e = cy;
                while (e + 1 < ch && in[(size_t) (e + 1) * (size_t) cw + (size_t) cx]) ++e;
                if (e - cy <= kWin)
                {
                    // a run short enough that every cell's window holds all of it: its darkest and brightest once
                    // (the first of equals, from the top - as the card finds them)
                    size_t dk = i0, br = i0;
                    for (int yy = cy; yy <= e; ++yy)
                    {
                        const size_t j = (size_t) yy * (size_t) cw + (size_t) cx;
                        if (lm[j] < lm[dk]) dk = j;
                        if (lm[j] > lm[br]) br = j;
                    }
                    for (int yy = cy; yy <= e; ++yy) paint (cx, yy, cy, e, dk, br);
                }
                else
                    for (int y0 = cy; y0 <= e; ++y0)
                    {
                        // a long run: each cell sees as far as the card's window reaches
                        const int a0 = std::max (cy, y0 - kWin), a1 = std::min (e, y0 + kWin);
                        size_t dk = (size_t) a0 * (size_t) cw + (size_t) cx, br = dk;
                        for (int yy = a0; yy <= a1; ++yy)
                        {
                            const size_t j = (size_t) yy * (size_t) cw + (size_t) cx;
                            if (lm[j] < lm[dk]) dk = j;
                            if (lm[j] > lm[br]) br = j;
                        }
                        paint (cx, y0, a0, a1, dk, br);
                    }
                cy = e;
            }
        });
        par (H, [&] (int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < W; ++x)
            {
                const size_t i = (size_t) (y / k) * (size_t) cw + (size_t) (x / k);
                if (done[i]) s2[(size_t) y * (size_t) W + (size_t) x] = pack (res[i]);
            }
        });
    }
    // 3. Datamosh, and Stottern
    const bool prevOk = prev.isValid() && prev.getWidth() == W && prev.getHeight() == H;
    std::vector<uint32_t> s3;
    if (prevOk && (f.hold || a.mosh > 0.0f)) readPixels (prev, s3);
    if (f.hold && prevOk)
    {
        // (stands: s3 is the last frame's)
    }
    else if (a.mosh > 0.0f && prevOk)
    {
        const std::vector<uint32_t> last = s3;
        s3 = s2;
        const int M = std::max (4, roundi (16.0f * u));
        par (H, [&] (int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < W; ++x)
            {
                const uint32_t blk = (uint32_t) (x / M) * 65536u + (uint32_t) (y / M);
                if (hash01 (h3 (blk, f.epoch, f.seed)) >= a.mosh) continue;
                const float jx = (hash01 (h3 (blk, f.epoch, f.seed ^ 0x9e37u)) - 0.5f) * 4.0f * u;
                const float jy = (hash01 (h3 (blk, f.epoch, f.seed ^ 0x7f4au)) - 0.5f) * 4.0f * u;
                const int px = clampi (roundi ((float) x - f.flowX * (float) W - jx), 0, W - 1);
                const int py = clampi (roundi ((float) y - f.flowY * (float) H - jy), 0, H - 1);
                s3[(size_t) y * (size_t) W + (size_t) x] = at (last, px, py);
            }
        });
    }
    else
        s3 = s2;
    // (stage 3 is what the next frame drags along, or stands on)
    if (! prev.isValid() || prev.getWidth() != W || prev.getHeight() != H) prev = juce::Image (juce::Image::ARGB, W, H, false);
    if (! (f.hold && prevOk))
    {
        juce::Image::BitmapData bd (prev, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < H; ++y)
        {
            auto* row = (uint32_t*) bd.getLinePointer (y);
            std::copy (s3.begin() + (ptrdiff_t) y * W, s3.begin() + (ptrdiff_t) (y + 1) * W, row);
        }
    }
    // 4.-6. Risse, Farbversatz, Zeilen
    if (! out.isValid() || out.getWidth() != W || out.getHeight() != H) out = juce::Image (juce::Image::ARGB, W, H, false);
    {
        juce::Image::BitmapData bd (out, juce::Image::BitmapData::writeOnly);
        const int bh = std::max (1, H / 24);
        const float s = a.split * 20.0f * u;
        const int p = std::max (2, roundi (4.0f * u));
        par (H, [&] (int y0, int y1) {
        for (int y = y0; y < y1; ++y)
        {
            float off = 0.0f;
            if (a.tear > 0.0f)
            {
                const uint32_t b = (uint32_t) (y / bh);
                if (hash (b * 7u + f.frame * 13u + f.seed) % 11u < 3u)
                    off = a.tear * 0.06f * (float) W * std::sin ((float) f.frame * 0.7f + (float) b + (float) (f.seed % 100u));
            }
            auto* row = (uint32_t*) bd.getLinePointer (y);
            const bool line = a.scan > 0.0f && y % p == 0;
            for (int x = 0; x < W; ++x)
            {
                auto fetch = [&] (float fx, float fy) { return unpack (at (s3, clampi (roundi (fx), 0, W - 1), clampi (roundi (fy), 0, H - 1))); };
                const float xb = (float) x + off;
                C3 c;
                if (s > 0.0f)
                    c = { fetch (xb - s, (float) y - s / 3.0f).r, fetch (xb, (float) y).g, fetch (xb + s, (float) y).b };
                else
                    c = fetch (xb, (float) y);
                if (line)
                {
                    const float m = 0.6f * a.scan;
                    c = { c.r + (kBg[0] - c.r) * m, c.g + (kBg[1] - c.g) * m, c.b + (kBg[2] - c.b) * m };
                }
                row[x] = pack (c);
            }
        }
        });
    }
    juce::ignoreUnused (n);
    lastMs = juce::Time::getMillisecondCounterHiRes() - t0;
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// the card's passes: the same formulas (image rows top to bottom: y = height - 1 - the GL row)
namespace
{
const char* const kVertex = R"(#version 150
in vec2 aPos;
void main() { gl_Position = vec4 (aPos, 0.0, 1.0); }
)";

#define RYSUM_GLITCH_COMMON R"(#version 150
uniform ivec2 uSize;
uniform uvec4 uFrame;      // frame, seed, epoch, 0
uniform vec4 uA0;          // mosh, sort, split, crush
uniform vec4 uA1;          // tear, scan, flowX, flowY
out vec4 colour;
uint hsh (uint x) { x ^= x >> 16u; x *= 0x7feb352du; x ^= x >> 15u; x *= 0x846ca68bu; x ^= x >> 16u; return x; }
uint h3 (uint a, uint b, uint c) { return hsh (a ^ hsh (b ^ hsh (c))); }
float h01 (uint x) { return float (hsh (x) >> 8u) * (1.0 / 16777216.0); }
int roundi (float v) { return int (floor (v + 0.5)); }
vec3 at (sampler2D t, int x, int y) { return floor (texelFetch (t, ivec2 (clamp (x, 0, uSize.x - 1), uSize.y - 1 - clamp (y, 0, uSize.y - 1)), 0).rgb * 255.0 + 0.5); }
float unitU() { return float (min (uSize.x, uSize.y)) / 1080.0; }
)"

const char* const kPassA = RYSUM_GLITCH_COMMON R"(
uniform sampler2D uCur;
uniform sampler2D uPrev;
uniform int uPrevOk;
const vec3 kRubric = vec3 (168.0, 68.0, 46.0);
// 1. Bloecke: the colour the scene has at (x, y) after it
vec3 crushAt (int x, int y)
{
    float a = uA0.w;
    if (a <= 0.0) return at (uCur, x, y);
    float u = unitU();
    int B = max (1, roundi (u * (2.0 + 14.0 * a)));
    int L = max (2, roundi (40.0 - 30.0 * a));
    int bx = x / B, by = y / B;
    bool off = h01 (h3 (uint (bx) * 73856093u ^ uint (by) * 19349663u, uFrame.x / 3u, uFrame.y)) < a * 0.2;
    vec3 c = at (uCur, min (bx * B + B / 2 + (off ? B : 0), uSize.x - 1), min (by * B + B / 2, uSize.y - 1));
    return floor (floor (c * float (L) / 256.0) * 255.0 / float (L - 1) + 0.5);
}
float lumOf (vec3 c) { return (3.0 * c.r + 6.0 * c.g + c.b) / 2550.0; }
void main()
{
    int x = int (gl_FragCoord.x), y = uSize.y - 1 - int (gl_FragCoord.y);
    float u = unitU();
    vec3 c = crushAt (x, y);
    // 2. Pixel sortieren
    float as = uA0.y;
    if (as > 0.0)
    {
        int k = max (1, roundi (2.0 * u));
        int cx = x / k, cy = y / k, ch = (uSize.y + k - 1) / k;
        int px = min (cx * k + k / 2, uSize.x - 1);
        float lo = 0.6 - 0.55 * as + (h01 (h3 (uFrame.x, uFrame.y, 77u)) - 0.5) * 0.06, hi = 0.95;
        vec3 c0 = crushAt (px, min (cy * k + k / 2, uSize.y - 1));
        float l0 = lumOf (c0);
        if (l0 >= lo && l0 <= hi)
        {
            int start = cy, end = cy;
            vec3 dk = c0, br = c0; float dl = l0, bl = l0;
            // (up first: the darkest and brightest of equals is the topmost, as the processor finds it)
            vec3 dkU = c0, brU = c0; float dlU = l0, blU = l0;
            for (int d = 1; d <= 48; ++d)
            {
                if (cy - d < 0) break;
                vec3 s = crushAt (px, min ((cy - d) * k + k / 2, uSize.y - 1));
                float l = lumOf (s);
                if (l < lo || l > hi) break;
                start = cy - d;
                if (l <= dlU) { dlU = l; dkU = s; }
                if (l >= blU) { blU = l; brU = s; }
            }
            dk = dkU; br = brU; dl = dlU; bl = blU;
            for (int d = 1; d <= 48; ++d)
            {
                if (cy + d >= ch) break;
                vec3 s = crushAt (px, min ((cy + d) * k + k / 2, uSize.y - 1));
                float l = lumOf (s);
                if (l < lo || l > hi) break;
                end = cy + d;
                if (l < dl) { dl = l; dk = s; }
                if (l > bl) { bl = l; br = s; }
            }
            float t = float (cy - start) / float (max (1, end - start));
            c = mix (dk, br, t);
            c = c + (kRubric - c) * (0.2 * as);
        }
    }
    // 3. Datamosh
    float am = uA0.x;
    if (am > 0.0 && uPrevOk != 0)
    {
        int M = max (4, roundi (16.0 * u));
        uint blk = uint (x / M) * 65536u + uint (y / M);
        if (h01 (h3 (blk, uFrame.z, uFrame.y)) < am)
        {
            float jx = (h01 (h3 (blk, uFrame.z, uFrame.y ^ 0x9e37u)) - 0.5) * 4.0 * u;
            float jy = (h01 (h3 (blk, uFrame.z, uFrame.y ^ 0x7f4au)) - 0.5) * 4.0 * u;
            c = at (uPrev, roundi (float (x) - uA1.z * float (uSize.x) - jx), roundi (float (y) - uA1.w * float (uSize.y) - jy));
        }
    }
    colour = vec4 (floor (clamp (c, 0.0, 255.0) + 0.5) / 255.0, 1.0);
}
)";

const char* const kPassB = RYSUM_GLITCH_COMMON R"(
uniform sampler2D uImg;
const vec3 kBg = vec3 (13.0, 13.0, 12.0);
void main()
{
    int x = int (gl_FragCoord.x), y = uSize.y - 1 - int (gl_FragCoord.y);
    float u = unitU();
    float off = 0.0;
    if (uA1.x > 0.0)
    {
        uint b = uint (y / max (1, uSize.y / 24));
        if ((hsh (b * 7u + uFrame.x * 13u + uFrame.y) % 11u) < 3u)
            off = uA1.x * 0.06 * float (uSize.x) * sin (float (uFrame.x) * 0.7 + float (b) + float (uFrame.y % 100u));
    }
    float s = uA0.z * 20.0 * u;
    float xb = float (x) + off;
    vec3 c;
    if (s > 0.0)
        c = vec3 (at (uImg, roundi (xb - s), roundi (float (y) - s / 3.0)).r, at (uImg, roundi (xb), y).g, at (uImg, roundi (xb + s), y).b);
    else
        c = at (uImg, roundi (xb), y);
    int p = max (2, roundi (4.0 * u));
    if (uA1.y > 0.0 && y % p == 0)
        c = c + (kBg - c) * (0.6 * uA1.y);
    colour = vec4 (floor (clamp (c, 0.0, 255.0) + 0.5) / 255.0, 1.0);
}
)";
#undef RYSUM_GLITCH_COMMON
} // namespace

const char* shaderVertex() { return kVertex; }
const char* shaderPassA() { return kPassA; }
const char* shaderPassB() { return kPassB; }
} // namespace rysum::glitch
