#include "WalkGpu.h"
#include "VrMath.h"

namespace rysum
{
using namespace juce::gl;

namespace
{
// the triangles arrive projected: x, y on the screen and 1 / depth. Put back into a position with the depth as
// w, so that the card interpolates the texture coordinates in perspective (and brightness, emission and 1 / depth
// along the screen, as Raster does).
const char* const kVertex = R"(#version 150
in vec3 aPos;
in vec4 aAttr;
in vec2 aMat;
in vec3 aNrm;
noperspective out float vB;
noperspective out float vE;
noperspective out float vIz;
smooth out vec2 vUV;
flat out float vTone;
flat out float vSlot;
flat out vec3 vN;
void main()
{
    float zv = 1.0 / aPos.z;
    float zn = 1.0 - 2.0 * aPos.z * 0.06;      // (0.06: the near plane; nearer = smaller)
    gl_Position = vec4 (aPos.x * zv, aPos.y * zv, zn * zv, zv);
    vB = aAttr.x; vUV = aAttr.yz; vE = aAttr.w; vIz = aPos.z;
    vTone = aMat.x; vSlot = aMat.y; vN = aNrm;
}
)";

// Raster::texture and Raster::shadeBand, line for line
const char* const kFragment = R"(#version 150
noperspective in float vB;
noperspective in float vE;
noperspective in float vIz;
smooth in vec2 vUV;
flat in float vTone;
flat in float vSlot;
flat in vec3 vN;
uniform vec4 uMat[32];      // kind, tone, roughness
uniform vec3 uDark;         // light off (0 / 1), what is left of the usual light, focal length per pixel of width
uniform vec4 uLamp[24];     // view space x, y, z, power
uniform float uLampR[24];   // 1 / reach^2
uniform vec3 uLampC[24];    // its colour: the change from white (0 = white)
uniform int uLampN;
uniform vec3 uTint;         // the light's colour (time of day): the change from 1
uniform vec4 uLook;         // wear, piece size of a dissolving surface, ripple amount, number of ripples
uniform vec4 uRip[4];       // the ripples: view space x, y, z, age
uniform float uRipS[4];     // their strength
uniform vec4 uFog;          // fog tone, 1 / fog distance, grain
uniform vec2 uView;         // the picture's size in pixels
uniform ivec2 uFrame;       // the grain's offset of this frame
uniform vec4 uPano;         // a face of the 360 degree picture (1 / 0), the z of its right, up and forward
uniform vec4 uFocus;        // depth of field: 1 / the sharp distance, amount, the widest blur (pixels), "Bild unscharf"; amount 0 = off
uniform float uSky;         // an open Saal: the sky's brightness (0 = the dark vault)
// the surfaces as they are to the touch (MaterialMaps): only where asked for - 0 = the patterns alone, as Raster has them
uniform float uRelief;      // how deep (1 = as the material has it)
uniform vec3 uKey, uUp;     // view space: towards the light, and up
uniform vec3 uEyeR, uRightR, uUpR, uFwdR;       // the eye in the room
uniform vec4 uWall[12];     // the room's outline
uniform int uWalls;
uniform float uHigh;        // its height
uniform sampler2DArray uAlbedo, uReliefT;
out vec4 colour;

float hash2 (int x, int y)
{
    uint h = uint (x) * 374761393u + uint (y) * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return float ((h ^ (h >> 16u)) & 0xffffffu) / 16777216.0;
}
float vnoise (float u, float v)
{
    float fu = floor (u), fv = floor (v);
    int iu = int (fu) & 255, iv = int (fv) & 255, iu1 = (iu + 1) & 255, iv1 = (iv + 1) & 255;
    float a = u - fu, b = v - fv;
    a = a * a * (3.0 - 2.0 * a); b = b * b * (3.0 - 2.0 * b);
    float h00 = hash2 (iu, iv), h10 = hash2 (iu1, iv), h01 = hash2 (iu, iv1), h11 = hash2 (iu1, iv1);
    float top = h00 + (h10 - h00) * a;
    return top + ((h01 + (h11 - h01) * a) - top) * b;
}
float smooth01 (float a, float b, float x)
{
    float t = clamp ((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
float stains (float u, float v)
{
    return smooth01 (0.5, 0.85, vnoise (u * 0.9, v * 0.16 + 3.1)) * (0.6 + 0.4 * vnoise (u * 6.0, v * 2.0));
}
float pattern (int kind, float r, float u, float v, float wear)
{
    if (kind == 1)          // stone
    {
        float row = floor (v / 0.32);
        float uu = u + float (int (row) & 1) * 0.31;
        float col = floor (uu / 0.62);
        float fu = uu - col * 0.62, fv = v - row * 0.32;
        float st = 1.0 - 0.45 * wear * stains (u, v);
        if (fu < 0.018 || fv < 0.018) return 0.5 * st;
        return (0.84 + 0.32 * hash2 (int (col), int (row))) * (1.0 + r * 1.4 * (vnoise (u * 7.0, v * 7.0) - 0.5)) * st;
    }
    if (kind == 2)          // plaster
        return (1.0 + r * 1.3 * (vnoise (u * 0.7, v * 0.7) - 0.5) + 0.35 * r * (vnoise (u * 11.0, v * 11.0) - 0.5))
               * (1.0 - 0.35 * wear * stains (u, v));
    if (kind == 3)          // wood
    {
        float col = floor (u / 0.2);
        float fu = u - col * 0.2;
        if (fu < 0.008) return 0.42;
        float grain = 0.9 + (0.1 + 0.12 * wear) * sin (u * 95.0 + 7.0 * vnoise (col * 3.1 + 0.3, v * 1.4));
        return (0.8 + 0.3 * hash2 (int (col), 17)) * grain * (1.0 + r * (vnoise (u * 20.0, v * 3.0) - 0.5))
               * (1.0 - 0.3 * wear * vnoise (u * 0.6 + 5.0, v * 0.6));
    }
    if (kind == 4)          // glass
    {
        float fu = fract (u / 0.45) * 0.45, fv = fract (v / 0.7) * 0.7;
        if (fu < 0.022 || fv < 0.022) return 0.25;
        return 1.12 + 0.16 * sin (v * 1.3 + u * 0.7) + 0.1 * r * (vnoise (u * 4.0, v * 4.0) - 0.5);
    }
    if (kind == 5)          // curtain
    {
        float f = 0.5 + 0.5 * cos (u * 6.2831853 / 0.32 + 0.6 * sin (v * 0.7));
        return (0.5 + 0.55 * (f * sqrt (f))) * (1.0 + 0.5 * r * (vnoise (u * 30.0, v * 30.0) - 0.5));
    }
    if (kind == 6)          // mirror
    {
        float fu = fract (u / 1.2) * 1.2;
        if (fu < 0.03) return 0.55;
        return 1.22 + 0.22 * sin (v * 0.55 + 0.4);
    }
    if (kind == 7)          // slabs
    {
        float cu = floor (u / 0.8), cv = floor (v / 0.8);
        float fu = u - cu * 0.8, fv = v - cv * 0.8;
        if (fu < 0.012 || fv < 0.012) return 0.55;
        return (0.78 + 0.4 * hash2 (int (cu), int (cv))) * (1.0 + r * 1.2 * (vnoise (u * 5.0, v * 5.0) - 0.5))
               * (1.0 - 0.3 * wear * stains (u, v));
    }
    if (kind == 8)          // boards
    {
        float row = floor (v / 0.16);
        float fv = v - row * 0.16;
        float uu = u + hash2 (int (row), 5) * 2.4;
        float fu = fract (uu / 2.4) * 2.4;
        if (fv < 0.006 || fu < 0.008) return 0.45;
        float grain = 0.9 + (0.1 + 0.12 * wear) * sin (v * 120.0 + 6.0 * vnoise (uu * 1.2, row * 2.7));
        return (0.82 + 0.3 * hash2 (int (row), int (floor (uu / 2.4)))) * grain * (1.0 - 0.3 * wear * vnoise (u * 0.6 + 5.0, v * 0.6));
    }
    if (kind == 9)          // carpet
        return 0.9 + 0.2 * (vnoise (u * 40.0, v * 40.0) - 0.5) + 0.12 * (vnoise (u * 2.0, v * 2.0) - 0.5);
    if (kind == 10)         // metal: a pipe
    {
        float uw = abs (fract (u + 0.5) - 0.5);
        if (uw < 0.075 && v > 0.175 && v < 0.215) return 0.1;
        if (uw < 0.085 && v >= 0.215 && v < 0.228) return 0.6;
        float foot = v < 0.16 ? 0.88 : 1.0;
        return foot * (1.0 + 0.07 * (vnoise (u * 40.0, v * 70.0) - 0.5)) * (1.0 - 0.25 * wear * vnoise (u * 6.0, v * 3.0));
    }
    if (kind == 11) return 0.12;        // dark
    return 1.0 + 0.1 * r * (vnoise (u * 3.0, v * 3.0) - 0.5);
}
)" 
// (the relief: MaterialMaps::tileFunction stands between these pieces)
;
const char* const kFragmentMain = R"(
vec3 gU, gV;
vec2 gTile, gDx, gDy;
float gLayer = -1.0;
float heightAt (vec2 uv) { return textureGrad (uAlbedo, vec3 (uv / gTile, gLayer), gDx, gDy).a; }
// a surface by its texture. n: its normal here (view space); returns its tone (about 1); shade: what of the light
// from the side gets to it; shine: its highlight
float touched (int kind, vec3 p, float tone, inout vec3 n, out float shade, out float shine)
{
    shade = 1.0; shine = 0.0;
    vec3 dx = dFdx (p), dy = dFdy (p), V = -normalize (p);
    vec2 uv = vUV;
    gDx = dFdx (uv); gDy = dFdy (uv);
    int layer = kind == 1 ? 0 : kind == 2 ? 1 : kind == 3 ? 2 : kind == 5 ? 3 : kind == 7 ? 4 : kind == 8 ? 5 : kind == 9 ? 6 : 8;
    vec3 tile = matTile (layer);
    if (layer == 8)
    {
        // (a pipe: u once round it, v once along it)
        uv = vec2 (uv.x, uv.y * 2.6 + tone * 7.3);
        gDy.y *= 2.6; gDx.y *= 2.6;
        tile = vec3 (1.0, 1.0, 0.0);
    }
    gTile = tile.xy; gLayer = float (layer); gDx /= tile.xy; gDy /= tile.xy;
    float det = dot (dx, cross (dy, n));
    if (abs (det) < 1.0e-14) return 1.0;
    vec3 a = cross (dy, n) / det, b = cross (n, dx) / det;
    vec2 dux = gDx * tile.xy, duy = gDy * tile.xy;
    gU = a * dux.x + b * duy.x; gV = a * dux.y + b * duy.y;
    float px = max (length (dx), length (dy)), deep = tile.z * uRelief, high = 1.0;
    deep *= smoothstep (0.6, 3.0, deep / px);
    // the light rakes over every surface, from the side the lamp or the sun is on
    vec3 L = uKey - n * dot (uKey, n) + uUp * 0.25;
    L -= n * dot (L, n);
    L = normalize (L) * 0.80 + n * 0.60;
    if (deep > 0.0)
    {
        float nv = max (dot (V, n), 0.16);
        int steps = int (mix (22.0, 9.0, nv)) + (layer == 3 ? 8 : 0);
        vec2 way = -vec2 (dot (V, gU), dot (V, gV)) * (deep / nv) / float (steps);
        float dh = 1.0 / float (steps), ray = 1.0, h = heightAt (uv), before = 0.0;
        for (int i = 0; i < steps && h < ray; ++i) { before = ray - h; uv += way; ray -= dh; h = heightAt (uv); }
        float over = max (0.0, h - ray), back = over / max (1.0e-5, over + before);
        uv -= way * back; high = clamp (ray + dh * back, 0.0, 1.0);
        vec2 to = vec2 (dot (L, gU), dot (L, gV)) * (deep / 0.60);
        float up = 1.0 - high, occ = 0.0;
        for (int i = 1; i <= 7; ++i)
        {
            float t = up * (float (i) - 0.5) / 7.0;
            occ = max (occ, (heightAt (uv + to * t) - high - t) * (1.0 - 0.6 * float (i) / 7.0));
        }
        shade = 1.0 - clamp (occ * 5.0, 0.0, 0.85);
    }
    vec4 c = textureGrad (uAlbedo, vec3 (uv / tile.xy, gLayer), gDx, gDy), r = textureGrad (uReliefT, vec3 (uv / tile.xy, gLayer), gDx, gDy);
    vec3 mean = textureLod (uAlbedo, vec3 (0.5, 0.5, gLayer), 10.0).rgb;
    const vec3 grey = vec3 (0.30, 0.59, 0.11);
    float t = dot (c.rgb * c.rgb, grey) / max (0.01, dot (mean * mean, grey));
    vec2 k = (r.xy * 2.0 - 1.0) * uRelief;
    if (px < 0.004 && layer != 8)
    {
        vec4 d = texture (uReliefT, vec3 (uv / 0.41, 7.0));
        k += (d.xy * 2.0 - 1.0) * 0.5 * (1.0 - px * 250.0);
        t *= 1.0 + (d.w - 0.5) * 0.4 * (1.0 - px * 250.0);
    }
    float li = inversesqrt (max (1.0e-20, max (dot (gU, gU), dot (gV, gV))));
    n = normalize (gU * (k.x * li) + gV * (k.y * li) + n * max (0.3, sqrt (max (0.0, 1.0 - dot (k, k)))));
    shade *= mix (1.0, max (0.0, dot (n, L)) / 0.60, 0.85) * mix (0.55, 1.0, r.w);
    vec3 H = normalize (L + V);
    float polish = clamp (1.0 - r.z, 0.0, 1.0), e = exp2 (2.0 + 7.0 * polish);
    shine = pow (max (0.0, dot (n, H)), e) * polish * polish * 1.1 * shade;
    t = mix (t, sqrt (t), 0.35);
    return t < 1.15 ? t : 1.15 + 0.30 * (1.0 - exp ((1.15 - t) / 0.30));
}
// how much of the room's light finds its way into its corners
float roomAt (vec3 q, vec3 n)
{
    float c = 1.0;
    vec2 mid = vec2 (0.0);
    for (int i = 0; i < uWalls; ++i)
    {
        vec2 a = uWall[i].xy, e = uWall[i].zw - a;
        float len = length (e);
        vec2 t = e / len;
        float along = dot (q.xy - a, t), off = dot (q.xy - a, vec2 (-t.y, t.x));
        float seg = length (vec2 (off, max (0.0, max (-along, along - len))));
        // (the wall the point is on does not shade it)
        if (abs (off) > 0.03 || along < -0.03 || along > len + 0.03) c *= 0.60 + 0.40 * smoothstep (-0.1, 1.5, seg);
        mid += (a + 0.5 * e) / float (uWalls);
    }
    if (abs (n.z) < 0.7) c *= (0.62 + 0.38 * smoothstep (-0.05, 1.3, q.z)) * (0.66 + 0.34 * smoothstep (-0.05, 1.6, uHigh - q.z));
    // (and a pool of it in the middle)
    vec2 g = (q.xy - mid) / max (3.0, uHigh);
    return c * (0.86 + 0.30 * exp (-0.55 * dot (g, g)));
}
void main()
{
    float x = gl_FragCoord.x, y = uView.y - gl_FragCoord.y;      // (rows from the top, as Raster counts them)
    float l;
    vec3 cl = vec3 (0.0);       // the coloured lamps' share (the change from grey)
    // a face of the 360 degree picture (PanoGpu): the ray's own direction, for the vault and the true distance
    bool pano = uPano.x > 0.5;
    float focalPx = uDark.z * uView.x;
    float rx = (x - 0.5 * uView.x) / focalPx, ry = (0.5 * uView.y - y) / focalPx;
    float rayLen = pano ? sqrt (1.0 + rx * rx + ry * ry) : 1.0;
    if (vSlot < -0.5)
    {
        if (pano)
        {
            float dz = (uPano.y * rx + uPano.z * ry + uPano.w) / rayLen;
            float el = abs (asin (clamp (dz, -1.0, 1.0)));
            l = uFog.x * (0.55 + 0.45 * max (0.0, 1.0 - el / 0.56));
            if (uSky > 0.0) l = max (l, uSky * (0.72 + 0.28 * max (0.0, dz)));
        }
        else
        {
            l = uFog.x * (0.55 + 0.45 * (1.0 - abs (floor (y) / uView.y - 0.5) * 2.0));     // the dark vault
            if (uSky > 0.0) l = max (l, uSky * (0.72 + 0.28 * (1.0 - floor (y) / uView.y)));
        }
    }
    else
    {
        vec4 m = uMat[int (vSlot + 0.5)];
        // a dissolving surface lets through what lies behind it - pixel by pixel, or in pieces
        if (m.w > 0.0)
        {
            float h = uLook.y > 1.0e-3 ? hash2 (int (floor (vUV.x / uLook.y)), int (floor (vUV.y / uLook.y)) * 7 + int (vSlot + 0.5))
                                       : hash2 (int (x), int (y) * 5 + 1);
            if (h < m.w) discard;
        }
        float d = 1.0 / vIz;
        float lit = vB;
        float focal = uDark.z * uView.x;
        vec3 p = vec3 ((gl_FragCoord.x - 0.5 * uView.x) / focal * d, (gl_FragCoord.y - 0.5 * uView.y) / focal * d, d);
        float lampSum = 0.0;
        vec3 lc = vec3 (0.0), n = vN;
        int kind = int (m.x + 0.5);
        float tex = 0.0, shine = 0.0;
        bool felt = uRelief > 0.0 && kind > 0 && kind != 4 && kind != 6 && kind != 11;
        if (felt)
        {
            float shade;
            tex = touched (kind == 9 && int (vSlot + 0.5) == 2 ? 2 : kind, p, vTone, n, shade, shine);
            lit *= shade;
            shine *= uDark.x > 0.5 ? uDark.y : 1.0;
        }
        if (uRelief > 0.0 && uWalls > 0 && kind != 10 && vSlot != 6.0)
        {
            float at = roomAt (uEyeR + uRightR * p.x + uUpR * p.y + uFwdR * p.z, uRightR * vN.x + uUpR * vN.y + uFwdR * vN.z);
            lit *= mix (1.0, at, min (1.0, uRelief));
        }
        if (uDark.x > 0.5)
        {
            lit *= uDark.y;
            for (int i = 0; i < uLampN; ++i)
            {
                vec3 L = uLamp[i].xyz - p;
                float d2 = dot (L, L);
                float ndl = dot (n, L) / sqrt (d2 + 1.0e-6);
                if (ndl > 0.0)
                {
                    float c = uLamp[i].w * ndl / (1.0 + d2 * uLampR[i]);
                    lit += c; lampSum += c; lc += c * uLampC[i];
                }
            }
        }
        float base = m.y * vTone * (felt && kind != 10 ? 1.06 * tex * (1.0 - 0.45 * uLook.x * stains (vUV.x, vUV.y)) : pattern (kind, m.z, vUV.x, vUV.y, uLook.x) * (felt ? tex : 1.0));
        l = base * lit + shine * m.y + vE;
        float share = lampSum > 0.0 ? clamp (base * lampSum / max (1.0e-4, l), 0.0, 1.0) / lampSum : 0.0;
        cl = share * lc;
        for (int i = 0; i < int (uLook.w + 0.5); ++i)
        {
            vec3 e = p - uRip[i].xyz;
            float rr = length (e), front = 0.2 + 3.0 * uRip[i].w, wd = 0.12 + 0.25 * uRip[i].w;
            float a = (rr - front) / wd, fade = (1.0 - uRip[i].w) * (1.0 - uRip[i].w);
            l *= 1.0 + 0.4 * uLook.z * uRipS[i] * fade * exp (-a * a) * cos ((rr - front) * 18.0);
        }
        float dr = d * rayLen;
        float f = dr * uFog.y / (1.0 + dr * uFog.y);
        l += (uFog.x - l) * f;
        cl *= 1.0 - f;
    }
    float cx = 0.5 * uView.x, cy = 0.5 * uView.y;
    float dx = floor (x) - cx, dy = floor (y) - cy;
    if (! pano) l *= 1.0 - 0.38 * (dx * dx + dy * dy) / (cx * cx + cy * cy);
    float gr = hash2 (int (x) + uFrame.x, int (y) * 3 + uFrame.y) - 0.5;
    l += uFog.z * gr * (0.3 + 0.6 * min (1.0, l * 2.0)) * (1.0 - 0.55 * min (1.0, l));
    l = clamp (l, 0.0, 1.0);
    float g2 = l * l * (3.0 - 2.0 * l) * 0.35 + l * 0.65;
    vec3 c = vec3 (13.0 + 222.0 * g2 + 6.0 * l * (1.0 - l), 13.0 + 219.0 * g2 + 2.0 * l * (1.0 - l), 12.0 + 214.0 * g2 - 5.0 * l * (1.0 - l))
             * (vec3 (1.0) + cl) * (vec3 (1.0) + uTint);
    // (depth of field: how far out of focus, kept in the alpha for the pass after)
    float coc = 1.0;
    if (uFocus.y > 0.0 || uFocus.w > 0.0)
    {
        float iz = vSlot < -0.5 ? 0.0 : max (0.0, vIz);
        coc = uFocus.y > 0.0 ? clamp (uFocus.y * 0.06 * uDark.z * uView.x * abs (iz - uFocus.x) / uFocus.z, 0.0, 1.0) : 0.0;
        coc = max (coc, uFocus.w);
    }
    colour = vec4 (floor (clamp (c, 0.0, 255.0)) / 255.0, coc);
}
)";
// depth of field: every pixel gathers from a disc as wide as it is out of focus (Raster::dofBand, the same)
const char* const kDofVertex = R"(#version 150
in vec2 aPos;
void main() { gl_Position = vec4 (aPos, 0.0, 1.0); }
)";
const char* const kDofFragment = R"(#version 150
uniform sampler2D uImg;
uniform vec2 uSize;
uniform float uMaxR;
out vec4 colour;
float cocAt (vec4 s) { return floor (s.a * 255.0 + 0.5) / 255.0 * uMaxR; }
void main()
{
    ivec2 p = ivec2 (gl_FragCoord.xy);
    vec4 c0 = texelFetch (uImg, p, 0);
    float r = cocAt (c0);
    if (r < 0.5) { colour = vec4 (c0.rgb, 1.0); return; }
    vec3 sum = c0.rgb * 255.0;
    float ws = 1.0;
    ivec2 hi = ivec2 (uSize) - 1;
    for (int i = 0; i < 16; ++i)
    {
        float ang = float (i) * 2.39996323, rr = sqrt ((float (i) + 0.5) / 16.0) * r;
        ivec2 q = clamp (p + ivec2 (int (floor (cos (ang) * rr + 0.5)), int (floor (sin (ang) * rr + 0.5))), ivec2 (0), hi);
        vec4 s = texelFetch (uImg, q, 0);
        float wt = cocAt (s) >= rr * 0.5 ? 1.0 : 0.25;
        sum += wt * floor (s.rgb * 255.0 + 0.5);
        ws += wt;
    }
    colour = vec4 (floor (sum / ws + 0.5) / 255.0, 1.0);
}
)";
// what lies over the picture: a glow (the same soft light as the sprite the processor's picture uses), or a line
const char* const kOverVertex = R"(#version 150
in vec2 aPos;
in vec3 aUv;
out vec3 vUv;
void main() { gl_Position = vec4 (aPos, 0.0, 1.0); vUv = aUv; }
)";
const char* const kOverFragment = R"(#version 150
in vec3 vUv;
uniform int uMode;
out vec4 colour;
void main()
{
    if (uMode == 1) { colour = vec4 (0.659, 0.267, 0.180, 0.55); return; }      // the rubric red
    float d = length (vUv.xy);
    if (d >= 1.0) discard;
    vec4 c0 = vec4 (0.965, 0.957, 0.941, 0.5), c1 = vec4 (0.863, 0.855, 0.831, 0.2), c2 = vec4 (0.725, 0.718, 0.698, 0.06), c3 = vec4 (0.914, 0.906, 0.886, 0.0);
    vec4 c = d < 0.3 ? mix (c0, c1, d / 0.3) : (d < 0.65 ? mix (c1, c2, (d - 0.3) / 0.35) : mix (c2, c3, (d - 0.65) / 0.35));
    colour = vec4 (c.rgb, c.a * vUv.z);
}
)";
} // namespace

// the boards in the headset (VrPanel)
static const char* const kPanelVertex = R"(#version 150
in vec4 aPos;
in vec2 aUv;
out vec2 vUv;
void main() { gl_Position = aPos; vUv = aUv; }
)";
static const char* const kPanelFragment = R"(#version 150
in vec2 vUv;
uniform sampler2D uTex;
out vec4 colour;
void main() { colour = texture (uTex, vUv); }
)";

const char* walkVertexShader() { return kVertex; }
const char* walkFragmentShader()
{
    static const std::string whole = std::string (kFragment) + MaterialMaps::tileFunction() + kFragmentMain;
    return whole.c_str();
}

void GpuFrame::addGlow (float x, float y, float rx, float ry, float strength)
{
    const float q[6][2] { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { -1, 1 } };
    for (auto& k : q)
        glows.insert (glows.end(), { x + k[0] * rx, y + k[1] * ry, k[0], k[1], strength });
}

GpuPicture::GpuPicture()
{
    juce::OpenGLPixelFormat pf;
    pf.depthBufferBits = 24;
    context.setPixelFormat (pf);
    context.setOpenGLVersionRequired (juce::OpenGLContext::openGL3_2);
    context.setRenderer (this);
    context.setComponentPaintingEnabled (true);
    context.setContinuousRepainting (false);
}

GpuPicture::~GpuPicture() { detach(); }

void GpuPicture::attachTo (juce::Component& c)
{
    if (! context.isAttached()) context.attachTo (c);
}

void GpuPicture::detach()
{
    if (context.isAttached()) context.detach();
    ready = false;
}

juce::String GpuPicture::failure() const { const juce::ScopedLock l (lock); return failText; }
juce::String GpuPicture::cardName() const { const juce::ScopedLock l (lock); return card; }

void GpuPicture::submit (GpuFrame& frame)
{
    {
        const juce::ScopedLock l (lock);
        std::swap (pending, frame);
        havePending = true;
        fieldMode = false;
    }
    context.triggerRepaint();
}

void GpuPicture::submitField (FieldGpuFrame& frame)
{
    {
        const juce::ScopedLock l (lock);
        std::swap (fieldPending, frame);
        fieldHavePending = true;
        fieldMode = true;
    }
    context.triggerRepaint();
}

void GpuPicture::renderField (double t0)
{
    bool fresh = false;
    {
        const juce::ScopedLock l (lock);
        if (fieldHavePending) { std::swap (fieldDrawing, fieldPending); fieldHavePending = false; fresh = true; }
    }
    GLint vp[4] { 0, 0, 1, 1 }, screen = 0;
    glGetIntegerv (GL_VIEWPORT, vp);
    const bool gl = glitchGpu.begin (fieldDrawing.glitch, vp[2], vp[3]);
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &screen);
    if (gl)
    {
        const int inner[4] { 0, 0, vp[2], vp[3] };
        field.render (fieldDrawing, fresh, (int) screen, inner);
        glitchGpu.finish (fieldDrawing.glitch);
    }
    else
        field.render (fieldDrawing, fresh, (int) screen, vp);
    lastMs = (float) (juce::Time::getMillisecondCounterHiRes() - t0);
    ++fpsCount;
    if (t0 - fpsSince >= 1000.0)
    {
        fps = fpsSince > 0.0 ? (float) (1000.0 * fpsCount / (t0 - fpsSince)) : 0.0f;
        fpsSince = t0; fpsCount = 0;
    }
}

void GpuPicture::newOpenGLContextCreated()
{
    auto fail = [this] (const juce::String& why)
    {
        const juce::ScopedLock l (lock);
        failText = why;
        failed = true;
    };
    program = std::make_unique<juce::OpenGLShaderProgram> (context);
    // (test, RYSUM_GPU_BREAK: a shader that does not compile - the view must go back to the processor's picture)
    const bool broken = juce::SystemStats::getEnvironmentVariable ("RYSUM_GPU_BREAK", {}).isNotEmpty();
    if (! (program->addVertexShader (kVertex) && program->addFragmentShader (juce::String (walkFragmentShader()) + (broken ? "\nthis is not a shader\n" : ""))))
    {
        fail ("Shader: " + program->getLastError());
        program.reset();
        return;
    }
    const auto id = program->getProgramID();
    glBindAttribLocation (id, 0, "aPos");
    glBindAttribLocation (id, 1, "aAttr");
    glBindAttribLocation (id, 2, "aMat");
    glBindAttribLocation (id, 3, "aNrm");
    if (! program->link())
    {
        fail ("Shader: " + program->getLastError());
        program.reset();
        return;
    }
    uMat = glGetUniformLocation (id, "uMat");
    uFog = glGetUniformLocation (id, "uFog");
    uView = glGetUniformLocation (id, "uView");
    uFrame = glGetUniformLocation (id, "uFrame");
    uDark = glGetUniformLocation (id, "uDark");
    uLamp = glGetUniformLocation (id, "uLamp");
    uLampR = glGetUniformLocation (id, "uLampR");
    uLampN = glGetUniformLocation (id, "uLampN");
    uLampC = glGetUniformLocation (id, "uLampC");
    uTint = glGetUniformLocation (id, "uTint");
    uLook = glGetUniformLocation (id, "uLook");
    uRip = glGetUniformLocation (id, "uRip");
    uRipS = glGetUniformLocation (id, "uRipS");
    uFocus = glGetUniformLocation (id, "uFocus");
    uSky = glGetUniformLocation (id, "uSky");
    uRelief = glGetUniformLocation (id, "uRelief");
    // (the materials: without them the print has its patterns)
    program->use();
    glUniform1i (glGetUniformLocation (id, "uAlbedo"), 1);
    glUniform1i (glGetUniformLocation (id, "uReliefT"), 2);
    glUseProgram (0);
    {
        juce::String why;
        if (! materials.create (why)) juce::Logger::writeToLog ("3D Saal: " + why);
        photo.shareMaterials (materials.isMade() ? &materials : nullptr);
    }
    // (depth of field: without it the picture is still whole)
    dofProgram = std::make_unique<juce::OpenGLShaderProgram> (context);
    if (dofProgram->addVertexShader (kDofVertex) && dofProgram->addFragmentShader (kDofFragment))
        glBindAttribLocation (dofProgram->getProgramID(), 0, "aPos");
    if (dofProgram->link())
    {
        uDofImg = glGetUniformLocation (dofProgram->getProgramID(), "uImg");
        uDofSize = glGetUniformLocation (dofProgram->getProgramID(), "uSize");
        uDofMaxR = glGetUniformLocation (dofProgram->getProgramID(), "uMaxR");
    }
    else dofProgram.reset();
    glGenVertexArrays (1, &vao);
    glGenBuffers (1, &vbo);
    // (the glows and lines: without them the picture is still whole, so a failure here is no reason to give up)
    overProgram = std::make_unique<juce::OpenGLShaderProgram> (context);
    if (overProgram->addVertexShader (kOverVertex) && overProgram->addFragmentShader (kOverFragment))
    {
        glBindAttribLocation (overProgram->getProgramID(), 0, "aPos");
        glBindAttribLocation (overProgram->getProgramID(), 1, "aUv");
    }
    light.create();
    if (overProgram->link())
    {
        uOverMode = glGetUniformLocation (overProgram->getProgramID(), "uMode");
        glGenVertexArrays (1, &overVao);
        glGenBuffers (1, &overVbo);
    }
    else
        overProgram.reset();
    {
        const juce::ScopedLock l (lock);
        const auto* name = (const char*) glGetString (GL_RENDERER);
        card = name != nullptr ? juce::String::fromUTF8 (name) : juce::String();
    }
    {
        // (the Klangfeld's passes: without them the processor draws it)
        juce::String e;
        fieldOk = field.create (context, e);
    }
    // ("Glitch": without its shaders the picture stays whole)
    glitchGpu.create (context);
    for (auto& g : glitchVr) g.create (context);
    ready = true;
}

void GpuPicture::openGLContextClosing()
{
    // (VR: the session is bound to this context; the next context starts it anew)
    vrJoinPrep();
    vrPrepState = 0;
    xr.end();
    vrRunning = false;
    vrGaveUp = false;
    vrSwapOff = false;
    vrMirror = false; vrMirrorNow = false;
    for (auto& f : fieldEye) f.release();
    dropVrPictures();
    ready = false;
    fieldOk = false;
    field.release();
    photo.release();
    materials.release();
    light.release();
    photoMade = false; photoOk = false; photoBad = false;
    glitchGpu.release();
    for (auto& g : glitchVr) g.release();
    if (vbo != 0) glDeleteBuffers (1, &vbo);
    if (vao != 0) glDeleteVertexArrays (1, &vao);
    if (overVbo != 0) glDeleteBuffers (1, &overVbo);
    if (overVao != 0) glDeleteVertexArrays (1, &overVao);
    vbo = vao = overVbo = overVao = 0;
    if (fboTex != 0) glDeleteTextures (1, &fboTex);
    if (fboDepth != 0) glDeleteRenderbuffers (1, &fboDepth);
    if (fbo != 0) glDeleteFramebuffers (1, &fbo);
    fbo = fboTex = fboDepth = 0; fboW = fboH = 0;
    program.reset();
    overProgram.reset();
    dofProgram.reset();
    dropPanels();
}

juce::String GpuPicture::photoWhy() const { const juce::ScopedLock l (lock); return photoText; }

bool GpuPicture::drawPhoto (const GpuFrame& f, int w, int h, int eye)
{
    if (! f.photo.on)
    {
        // (switched off: its textures and pictures - some hundred megabytes - are given back, but not while the picture
        // only moves between the window and the headset)
        if (photoMade && ++photoIdle > 240) { photo.release(); photoMade = false; photoOk = false; }
        return false;
    }
    photoIdle = 0;
    if (photoBad.load()) return false;
    if (! photoMade)
    {
        juce::String why;
        if (! photo.create (why))
        {
            const juce::ScopedLock l (lock);
            photoText = why;
            photoBad = true;
            return false;
        }
        photoMade = true;
    }
    if (eye < 0) { photo.setBudget (13.0f); photo.render (f.photo, w, h); }
    else
    {
        // (both eyes in well under the time between two of the headset's pictures)
        const float hz = vrHz.load();
        photo.setBudget (650.0f / juce::jlimit (60.0f, 144.0f, hz > 0.0f ? hz : 90.0f));
        photo.renderEye (f.photo, w, h, eye);
    }
    if (! photo.isOk())
    {
        const juce::ScopedLock l (lock);
        photoText = "OpenGL";
        photoBad = true; photoOk = false; photoMade = false;
        photo.release();
        return false;
    }
    photoTime = photo.gpuMs(); photoRes = photo.scale();
    photoOk = true;
    return true;
}

void GpuPicture::renderOpenGL()
{
    if (program == nullptr || vao == 0) return;
    vrStep();
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    if (vrMirror && vrRunning.load() && vrPicW > 0)
    {
        GLint at[4] { 0, 0, 1, 1 };
        glGetIntegerv (GL_VIEWPORT, at);
        mirrorVr (juce::jmax (1, at[2]), juce::jmax (1, at[3]));
        lastMs = (float) (juce::Time::getMillisecondCounterHiRes() - t0);
        ++fpsCount;
        if (t0 - fpsSince >= 1000.0)
        {
            fps = fpsSince > 0.0 ? (float) (1000.0 * fpsCount / (t0 - fpsSince)) : 0.0f;
            fpsSince = t0; fpsCount = 0;
        }
        return;
    }
    if (fieldMode.load() && fieldOk.load()) { renderField (t0); return; }
    {
        const juce::ScopedLock l (lock);
        if (havePending)
        {
            std::swap (drawing, pending);
            havePending = false;
        }
    }
    GLint vp[4] { 0, 0, 1, 1 };
    glGetIntegerv (GL_VIEWPORT, vp);
    const int w = juce::jmax (1, vp[2]), h = juce::jmax (1, vp[3]);
    // "Glitch": the scene and what lies over it into a picture of its own, then broken onto the screen
    const bool gl = glitchGpu.begin (drawing.glitch, w, h);
    if (! drawPhoto (drawing, w, h)) drawScene (drawing, w, h, true);
    drawOver (drawing);
    if (gl) glitchGpu.finish (drawing.glitch);
    // (test: what the screen got, the glitch included - a comparison frame has nothing over the picture)
    if (drawing.compareWith.isValid())
    {
        compare (drawing, w, h);
        drawing.compareWith = {};
    }

    // (as JUCE's own drawing expects it)
    glDisable (GL_DEPTH_TEST);
    glDisableVertexAttribArray (0);
    glDisableVertexAttribArray (1);
    glDisableVertexAttribArray (2);
    glDisableVertexAttribArray (3);
    glBindBuffer (GL_ARRAY_BUFFER, 0);
    glBindVertexArray (0);
    glUseProgram (0);
    lastMs = (float) (juce::Time::getMillisecondCounterHiRes() - t0);
    ++fpsCount;
    if (t0 - fpsSince >= 1000.0)
    {
        fps = fpsSince > 0.0 ? (float) (1000.0 * fpsCount / (t0 - fpsSince)) : 0.0f;
        fpsSince = t0; fpsCount = 0;
    }
}

void GpuPicture::drawScene (const GpuFrame& f, int w, int h, bool allowDof)
{
    // depth of field: the scene into a picture of its own first, then blurred onto the screen
    GLint screenFbo = 0;
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &screenFbo);
    const float maxR = Raster::dofMaxR (w, f.focus[2]);
    const bool dof = allowDof && (f.focus[1] > 0.0f || f.focus[2] > 0.0f) && dofProgram != nullptr && overVao != 0 && ensureFbo (w, h);
    if (dof) glBindFramebuffer (GL_FRAMEBUFFER, fbo);
    glDisable (GL_BLEND);
    glDisable (GL_CULL_FACE);
    glDisable (GL_SCISSOR_TEST);
    glDepthMask (GL_TRUE);
    glClearColor (0.0f, 0.0f, 0.0f, 1.0f);
    glClearDepth (1.0);
    glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    program->use();
    glUniform4fv (uMat, 32, f.mats.data());
    glUniform4f (uFog, f.fogTone, f.fogInv, f.grain, 0.0f);
    glUniform2f (uView, (float) w, (float) h);
    glUniform2i (uFrame, (GLint) (f.frameNo * 7919u), (GLint) (f.frameNo * 104729u));
    {
        // the lamps (light off)
        const int nl = juce::jmin (24, (int) f.lamps.size() / 8);
        float lp[24 * 4] {}, lr[24] {}, lc[24 * 3] {};
        for (int i = 0; i < nl; ++i)
        {
            for (int c = 0; c < 4; ++c) lp[4 * i + c] = f.lamps[(size_t) (8 * i + c)];
            lr[i] = f.lamps[(size_t) (8 * i + 4)];
            for (int c = 0; c < 3; ++c) lc[3 * i + c] = f.lamps[(size_t) (8 * i + 5 + c)];
        }
        glUniform3f (uDark, f.dark ? 1.0f : 0.0f, f.ambient, f.focalPerWidth);
        glUniform4fv (uLamp, 24, lp);
        glUniform1fv (uLampR, 24, lr);
        glUniform3fv (uLampC, 24, lc);
        glUniform1i (uLampN, nl);
        // the look: the light's colour, wear, dissolving, ripples
        glUniform3f (uTint, f.tint[0], f.tint[1], f.tint[2]);
        glUniform4f (uLook, f.look[0], f.look[1], f.look[2], f.look[3]);
        float rp[16] {}, rs[4] {};
        for (int i = 0; i < 4; ++i)
        {
            for (int c = 0; c < 4; ++c) rp[4 * i + c] = f.ripples[(size_t) (5 * i + c)];
            rs[i] = f.ripples[(size_t) (5 * i + 4)];
        }
        glUniform4fv (uRip, 4, rp);
        glUniform1fv (uRipS, 4, rs);
        glUniform4f (uFocus, f.focus[0], dof ? f.focus[1] : 0.0f, maxR, dof ? f.focus[2] : 0.0f);
        glUniform1f (uSky, f.sky);
        const bool felt = f.relief > 0.0f && materials.isMade();
        glUniform1f (uRelief, felt ? f.relief : 0.0f);
        // (the two samplers always have a texture of their kind: a unit without one is an error on some cards)
        glActiveTexture (GL_TEXTURE1); glBindTexture (GL_TEXTURE_2D_ARRAY, materials.colourTex());
        glActiveTexture (GL_TEXTURE2); glBindTexture (GL_TEXTURE_2D_ARRAY, materials.reliefTex());
        glActiveTexture (GL_TEXTURE0);
        if (felt)
        {
            const auto id = program->getProgramID();
            auto v3 = [id] (const char* n, V3 v) { glUniform3f (glGetUniformLocation (id, n), v.x, v.y, v.z); };
            v3 ("uKey", f.key); v3 ("uUp", { f.right.z, f.up.z, f.fwd.z });
            v3 ("uEyeR", f.eye); v3 ("uRightR", f.right); v3 ("uUpR", f.up); v3 ("uFwdR", f.fwd);
            glUniform4fv (glGetUniformLocation (id, "uWall"), 12, f.walls.data());
            glUniform1i (glGetUniformLocation (id, "uWalls"), f.numWalls);
            glUniform1f (glGetUniformLocation (id, "uHigh"), f.height);
        }
    }

    glBindVertexArray (vao);
    glBindBuffer (GL_ARRAY_BUFFER, vbo);
    // the vault behind everything (two triangles, slot -1), then the scene
    static const float sky[] { -1, -1, 1, 0, 0, 0, 0, 1, -1, 0, 0, 1,   1, -1, 1, 0, 0, 0, 0, 1, -1, 0, 0, 1,   1, 1, 1, 0, 0, 0, 0, 1, -1, 0, 0, 1,
                               -1, -1, 1, 0, 0, 0, 0, 1, -1, 0, 0, 1,   1, 1, 1, 0, 0, 0, 0, 1, -1, 0, 0, 1,   -1, 1, 1, 0, 0, 0, 0, 1, -1, 0, 0, 1 };
    const GLsizei stride = (GLsizei) (kFloats * sizeof (float));
    auto layout = [stride]
    {
        glEnableVertexAttribArray (0);
        glEnableVertexAttribArray (1);
        glEnableVertexAttribArray (2);
        glEnableVertexAttribArray (3);
        glVertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, stride, (const void*) 0);
        glVertexAttribPointer (1, 4, GL_FLOAT, GL_FALSE, stride, (const void*) (3 * sizeof (float)));
        glVertexAttribPointer (2, 2, GL_FLOAT, GL_FALSE, stride, (const void*) (7 * sizeof (float)));
        glVertexAttribPointer (3, 3, GL_FLOAT, GL_FALSE, stride, (const void*) (9 * sizeof (float)));
    };
    const size_t skyFloats = sizeof (sky) / sizeof (float);
    // (one buffer: the vault first, the scene after it)
    glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) ((skyFloats + f.verts.size()) * sizeof (float)), nullptr, GL_STREAM_DRAW);
    glBufferSubData (GL_ARRAY_BUFFER, 0, (GLsizeiptr) sizeof (sky), sky);
    if (! f.verts.empty())
        glBufferSubData (GL_ARRAY_BUFFER, (GLintptr) sizeof (sky), (GLsizeiptr) (f.verts.size() * sizeof (float)), f.verts.data());
    layout();
    glDisable (GL_DEPTH_TEST);
    glDepthMask (GL_FALSE);
    glDrawArrays (GL_TRIANGLES, 0, 6);
    glEnable (GL_DEPTH_TEST);
    glDepthFunc (GL_LESS);
    glDepthMask (GL_TRUE);
    if (! f.verts.empty())
        glDrawArrays (GL_TRIANGLES, 6, (GLsizei) (f.verts.size() / (size_t) kFloats));

    if (dof)
    {
        glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) screenFbo);
        glDisable (GL_DEPTH_TEST);
        glDepthMask (GL_FALSE);
        dofProgram->use();
        glActiveTexture (GL_TEXTURE0);
        glBindTexture (GL_TEXTURE_2D, fboTex);
        glUniform1i (uDofImg, 0);
        glUniform2f (uDofSize, (float) w, (float) h);
        glUniform1f (uDofMaxR, maxR);
        static const float quad[] { -1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1 };
        glBindVertexArray (overVao);
        glBindBuffer (GL_ARRAY_BUFFER, overVbo);
        glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) sizeof (quad), quad, GL_STREAM_DRAW);
        glEnableVertexAttribArray (0);
        glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, (GLsizei) (2 * sizeof (float)), (const void*) 0);
        glDrawArrays (GL_TRIANGLES, 0, 6);
        glBindTexture (GL_TEXTURE_2D, 0);
        glDepthMask (GL_TRUE);
    }
    glDisableVertexAttribArray (2);
    glDisableVertexAttribArray (3);
}

// ---------------------------------------------------------------------------
// VR: the session on this thread; each frame waits for the headset, draws both eyes into its pictures and
// hands them over with the views they were seen from (the runtime turns them to where the head is by then)
// ---------------------------------------------------------------------------
void GpuPicture::setVr (bool on)
{
    vrWant = on;
    context.setContinuousRepainting (on);
    context.triggerRepaint();
}

juce::String GpuPicture::vrStatus() const { const juce::ScopedLock l (lock); return vrMsg; }

void GpuPicture::vrJoinPrep()
{
    if (vrPrep.joinable()) vrPrep.join();
}

void GpuPicture::submitVr (VrFrame& frame)
{
    const juce::ScopedLock l (lock);
    std::swap (vrPending, frame);
    vrHave = true;
}

/** the left eye's picture onto the window, as much of it as the window's own view holds */
void GpuPicture::mirrorVr (int w, int h)
{
    GLint screen = 0, vp[4] {};
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &screen);
    glGetIntegerv (GL_VIEWPORT, vp);
    float tx = vrDrawing.windowTan, ty = tx * (float) h / (float) w;
    const float k = juce::jmin (1.0f, vrDrawing.tanH / tx, vrDrawing.tanV / ty);
    int x0, y0, x1, y1;
    vr::cutOut ({ -tx * k, tx * k, -ty * k, ty * k }, vrDrawing.tanH, vrDrawing.tanV, vrPicW, vrPicH, x0, y0, x1, y1);
    glDisable (GL_FRAMEBUFFER_SRGB);
    glDisable (GL_SCISSOR_TEST);
    glBindFramebuffer (GL_READ_FRAMEBUFFER, vrFbo[0]);
    glBindFramebuffer (GL_DRAW_FRAMEBUFFER, (GLuint) screen);
    glBlitFramebuffer (x0, y0, x1, y1, vp[0], vp[1], vp[0] + w, vp[1] + h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) screen);
}

/** what is drawn made darker: everything times this */
/** the boards of the headset over an eye's finished picture (what is written stays readable, whatever the picture does) */
void GpuPicture::drawPanels (int e)
{
    bool any = false;
    for (const auto& p : vrDrawing.panels) any = any || (p.on && p.image.isValid());
    if (! any) return;
    if (panelProgram == nullptr)
    {
        panelProgram = std::make_unique<juce::OpenGLShaderProgram> (context);
        if (panelProgram->addVertexShader (kPanelVertex) && panelProgram->addFragmentShader (kPanelFragment))
        {
            glBindAttribLocation (panelProgram->getProgramID(), 0, "aPos");
            glBindAttribLocation (panelProgram->getProgramID(), 1, "aUv");
        }
        if (! panelProgram->link()) return;
        glGenVertexArrays (1, &panelVao);
        glGenBuffers (1, &panelVbo);
        glGenTextures (VrPanel::kNum, panelTex);
    }
    if (panelVao == 0) return;
    glDisable (GL_DEPTH_TEST);
    glDisable (GL_CULL_FACE);
    glEnable (GL_BLEND);
    glBlendEquation (GL_FUNC_ADD);
    glBlendFunc (GL_ONE, GL_ONE_MINUS_SRC_ALPHA);          // (JUCE's pictures carry their alpha in their colours)
    panelProgram->use();
    glUniform1i (glGetUniformLocation (panelProgram->getProgramID(), "uTex"), 0);
    glActiveTexture (GL_TEXTURE0);
    glBindVertexArray (panelVao);
    glBindBuffer (GL_ARRAY_BUFFER, panelVbo);
    for (int i = 0; i < VrPanel::kNum; ++i)
    {
        const auto& p = vrDrawing.panels[i];
        if (! p.on || ! p.image.isValid()) continue;
        glBindTexture (GL_TEXTURE_2D, panelTex[i]);
        if (panelSerial[i] != p.serial)
        {
            const juce::Image::BitmapData bd (p.image, juce::Image::BitmapData::readOnly);
            glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
            glPixelStorei (GL_UNPACK_ROW_LENGTH, bd.lineStride / juce::jmax (1, bd.pixelStride));
            glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, bd.width, bd.height, 0, GL_BGRA, GL_UNSIGNED_BYTE, bd.data);
            glPixelStorei (GL_UNPACK_ROW_LENGTH, 0);
            glGenerateMipmap (GL_TEXTURE_2D);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            panelSerial[i] = p.serial;
        }
        float v[24];
        for (int k = 0; k < 4; ++k)
        {
            std::copy (p.clip[e] + 4 * k, p.clip[e] + 4 * k + 4, v + 6 * k);
            v[6 * k + 4] = (float) (k % 2);
            v[6 * k + 5] = (float) (k / 2);
        }
        glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) sizeof (v), v, GL_STREAM_DRAW);
        glEnableVertexAttribArray (0);
        glEnableVertexAttribArray (1);
        glVertexAttribPointer (0, 4, GL_FLOAT, GL_FALSE, (GLsizei) (6 * sizeof (float)), (const void*) 0);
        glVertexAttribPointer (1, 2, GL_FLOAT, GL_FALSE, (GLsizei) (6 * sizeof (float)), (const void*) (4 * sizeof (float)));
        glDrawArrays (GL_TRIANGLE_STRIP, 0, 4);
    }
    glBindTexture (GL_TEXTURE_2D, 0);
    glBindVertexArray (0);
    glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable (GL_BLEND);
}

void GpuPicture::dropPanels()
{
    panelProgram.reset();
    if (panelVao != 0) { glDeleteVertexArrays (1, &panelVao); glDeleteBuffers (1, &panelVbo); glDeleteTextures (VrPanel::kNum, panelTex); }
    panelVao = panelVbo = 0;
    for (auto& t : panelTex) t = 0;
    for (auto& s : panelSerial) s = 0;
}

void GpuPicture::dimAll (float to)
{
    if (overProgram == nullptr || overVao == 0) return;
    static const float quad[] { -1, -1, 3, -1, -1, 3 };
    glDisable (GL_DEPTH_TEST);
    glEnable (GL_BLEND);
    glBlendColor (to, to, to, 1.0f);
    glBlendFunc (GL_ZERO, GL_CONSTANT_COLOR);
    overProgram->use();
    glUniform1i (uOverMode, 1);
    glBindVertexArray (overVao);
    glBindBuffer (GL_ARRAY_BUFFER, overVbo);
    glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) sizeof (quad), quad, GL_STREAM_DRAW);
    glEnableVertexAttribArray (0);
    glDisableVertexAttribArray (1);
    glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, (GLsizei) (2 * sizeof (float)), (const void*) 0);
    glDrawArrays (GL_TRIANGLES, 0, 3);
    glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable (GL_BLEND);
}

bool GpuPicture::ensureVrPictures (int w, int h)
{
    if (vrFbo[0] != 0 && vrPicW == w && vrPicH == h) return true;
    dropVrPictures();
    glGenFramebuffers (2, vrFbo);
    glGenFramebuffers (1, &vrOut);
    glGenTextures (2, vrTex);
    glGenRenderbuffers (1, &vrDepth);
    glBindRenderbuffer (GL_RENDERBUFFER, vrDepth);
    glRenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glBindRenderbuffer (GL_RENDERBUFFER, 0);
    bool good = true;
    for (int e = 0; e < 2; ++e)
    {
        glBindTexture (GL_TEXTURE_2D, vrTex[e]);
        glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        for (auto p : { GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER }) glTexParameteri (GL_TEXTURE_2D, p, (GLint) GL_LINEAR);
        glBindFramebuffer (GL_FRAMEBUFFER, vrFbo[e]);
        glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, vrTex[e], 0);
        glFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, vrDepth);
        good = good && glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    glBindTexture (GL_TEXTURE_2D, 0);
    vrPicW = good ? w : 0; vrPicH = good ? h : 0;
    return good;
}

void GpuPicture::dropVrPictures()
{
    if (vrFbo[0] != 0) { glDeleteFramebuffers (2, vrFbo); glDeleteTextures (2, vrTex); }
    if (vrOut != 0) glDeleteFramebuffers (1, &vrOut);
    if (vrDepth != 0) glDeleteRenderbuffers (1, &vrDepth);
    vrFbo[0] = vrFbo[1] = vrTex[0] = vrTex[1] = vrOut = vrDepth = 0;
    vrPicW = vrPicH = 0;
}

void GpuPicture::vrStep()
{
    const bool want = vrWant.load();
    auto say = [this] (const juce::String& m) { const juce::ScopedLock l (lock); vrMsg = m; };
    auto stop = [this]
    {
        vrJoinPrep();
        vrPrepState = 0;
        xr.end();
        vrRunning = false;
        vrMirror = false; vrMirrorNow = false;
        vrDrawing.valid = false;
        for (auto& f : fieldEye) f.release();
        dropVrPictures();
        if (vrSwapOff) { context.setSwapInterval (1); vrSwapOff = false; }
    };
    if (! want)
    {
        if (xr.alive()) { stop(); say ({}); }
        vrGaveUp = false;
        vrFail = false;
        return;
    }
    if (! xr.alive())
    {
        if (vrGaveUp) return;
        const int ps = vrPrepState.load();
        if (ps == 0)
        {
            auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Rysum");
            dir.createDirectory();
            const auto logPath = dir.getChildFile ("vr-log.txt").getFullPathName().toStdString();
            vrPrepState = 1;
            vrPrep = std::thread ([this, logPath]
            {
                std::string why;
                const bool ok = xr.prepare (why, logPath);
                vrPrepWhy = why;
                vrPrepState = ok ? 2 : 3;
            });
            return;
        }
        if (ps == 1) { juce::Thread::sleep (12); return; }
        vrJoinPrep();
        std::string why = vrPrepWhy;
        vrPrepState = 0;
        if (ps == 3 || ! xr.open (why))
        {
            vrGaveUp = true;
            say (juce::String::fromUTF8 (why.c_str()));
            vrFail = true;
            return;
        }
        // (the headset sets the pace: the window's own wait for the screen would halve it)
        context.setSwapInterval (0);
        vrSwapOff = true;
        say ("VR: " + juce::String::fromUTF8 (xr.runtime().c_str()));
    }
    if (! xr.poll())
    {
        stop();
        vrGaveUp = true;
        vrFail = true;
        say (juce::String::fromUTF8 ("VR beendet (die Brille oder ihr Programm hat aufgeh\xc3\xb6rt)"));
        return;
    }
    if (! xr.running())
    {
        // (waiting for the headset: the window's frames without the screen's pace would race)
        vrRunning = false;
        juce::Thread::sleep (12);
        return;
    }
    vr::Session::Frame fr;
    if (! xr.wait (fr)) return;
    vrRunning = true;
    vrHz = xr.refreshRate();
    bool fresh = false;
    {
        const juce::ScopedLock l (lock);
        if (vrHave) { std::swap (vrDrawing, vrPending); vrHave = false; fresh = true; }
    }
    if (! fr.render || ! vrDrawing.valid) { xr.endFrame (nullptr); return; }

    GLint prevFbo = 0, vp[4] {};
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv (GL_VIEWPORT, vp);
    // the even view, as fine as the headset's own; both eyes the same size
    const float dens = xr.density();
    const int w = juce::jlimit (64, 4096, juce::roundToInt (2.0f * vrDrawing.tanH * dens)), h = juce::jlimit (64, 4096, juce::roundToInt (2.0f * vrDrawing.tanV * dens));
    bool ok = ensureVrPictures (w, h), mirror = vrDrawing.isField;
    for (int e = 0; e < 2; ++e)
    {
        if (ok)
        {
            glBindFramebuffer (GL_FRAMEBUFFER, vrFbo[e]);
            glViewport (0, 0, w, h);
            glDisable (GL_FRAMEBUFFER_SRGB);
            // ("Glitch": the same in both eyes, as limited for the headset)
            const auto& eye = vrDrawing.eye[e];
            const bool gl = glitchVr[e].begin (eye.glitch, w, h);
            if (vrDrawing.isField)
            {
                GLint into = 0;
                glGetIntegerv (GL_FRAMEBUFFER_BINDING, &into);
                const int all[4] { 0, 0, w, h };
                juce::String why;
                if (fieldEye[e].isReady() || fieldEye[e].create (context, why)) fieldEye[e].render (vrDrawing.field[e], fresh, (int) into, all);
                else fieldOk = false;
            }
            else
            {
                if (! drawPhoto (eye, w, h, e)) drawScene (eye, w, h, false);
                else mirror = true;
                drawOver (eye);
            }
            if (vrDrawing.dim[e] < 1.0f) dimAll (vrDrawing.dim[e]);
            if (gl) glitchVr[e].finish (vrDrawing.eye[e].glitch);
            glBindFramebuffer (GL_FRAMEBUFFER, vrFbo[e]);
            glViewport (0, 0, w, h);
            drawPanels (e);
        }
        int tw = 0, thh = 0;
        const unsigned tex = xr.acquire (e, tw, thh);
        if (tex == 0) { ok = false; continue; }
        if (ok)
        {
            // the eye's own view cut out of it
            int x0, y0, x1, y1;
            vr::cutOut (vrDrawing.used[e].fov, vrDrawing.tanH, vrDrawing.tanV, w, h, x0, y0, x1, y1);
            glBindFramebuffer (GL_READ_FRAMEBUFFER, vrFbo[e]);
            glBindFramebuffer (GL_DRAW_FRAMEBUFFER, vrOut);
            glFramebufferTexture2D (GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
            ok = glCheckFramebufferStatus (GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
            // (the picture's tones go in as they are: an sRGB picture is read as sRGB by the headset)
            glDisable (GL_FRAMEBUFFER_SRGB);
            glDisable (GL_SCISSOR_TEST);
            const bool same = std::abs (x1 - x0 - tw) <= 1 && std::abs (y1 - y0 - thh) <= 1;
            if (same) { x1 = x0 + tw; y1 = y0 + thh; }
            if (x1 > w) { x0 -= x1 - w; x1 = w; }
            if (y1 > h) { y0 -= y1 - h; y1 = h; }
            if (ok) glBlitFramebuffer (x0, y0, x1, y1, 0, 0, tw, thh, GL_COLOR_BUFFER_BIT, same ? GL_NEAREST : GL_LINEAR);
            glFramebufferTexture2D (GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        }
        xr.release (e);
    }
    vr::View used[2] { vrDrawing.used[0], vrDrawing.used[1] };
    if (vrDrawing.claimNow && fr.views.valid)
        for (int e = 0; e < 2; ++e) used[e].pose = fr.views.eye[e].pose;
    xr.endFrame (ok ? used : nullptr);
    vrMirror = ok && mirror;
    vrMirrorNow = vrMirror;
    // (after the runtime had its turn: it may change what is bound)
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) prevFbo);
    glViewport (vp[0], vp[1], vp[2], vp[3]);
}

void GpuPicture::drawOver (const GpuFrame& f)
{
    light.draw (f.air);
    if (overProgram == nullptr || overVao == 0 || (f.glows.empty() && f.lines.empty())) return;
    glDisable (GL_DEPTH_TEST);
    glDepthMask (GL_FALSE);
    glEnable (GL_BLEND);
    glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    overProgram->use();
    glBindVertexArray (overVao);
    glBindBuffer (GL_ARRAY_BUFFER, overVbo);
    glEnableVertexAttribArray (0);
    if (! f.lines.empty())
    {
        glUniform1i (uOverMode, 1);
        glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (f.lines.size() * sizeof (float)), f.lines.data(), GL_STREAM_DRAW);
        glDisableVertexAttribArray (1);
        glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, (GLsizei) (2 * sizeof (float)), (const void*) 0);
        glDrawArrays (GL_LINES, 0, (GLsizei) (f.lines.size() / 2));
    }
    if (! f.glows.empty())
    {
        glUniform1i (uOverMode, 0);
        glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (f.glows.size() * sizeof (float)), f.glows.data(), GL_STREAM_DRAW);
        glEnableVertexAttribArray (1);
        glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, (GLsizei) (5 * sizeof (float)), (const void*) 0);
        glVertexAttribPointer (1, 3, GL_FLOAT, GL_FALSE, (GLsizei) (5 * sizeof (float)), (const void*) (2 * sizeof (float)));
        glDrawArrays (GL_TRIANGLES, 0, (GLsizei) (f.glows.size() / 5));
    }
    glDisable (GL_BLEND);
    glDepthMask (GL_TRUE);
}

/** the picture of its own for the depth of field (made anew when the size changes) */
bool GpuPicture::ensureFbo (int w, int h)
{
    if (fbo != 0 && fboW == w && fboH == h) return true;
    if (fbo == 0) glGenFramebuffers (1, &fbo);
    if (fboTex == 0) glGenTextures (1, &fboTex);
    if (fboDepth == 0) glGenRenderbuffers (1, &fboDepth);
    glBindTexture (GL_TEXTURE_2D, fboTex);
    glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture (GL_TEXTURE_2D, 0);
    glBindRenderbuffer (GL_RENDERBUFFER, fboDepth);
    glRenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glBindRenderbuffer (GL_RENDERBUFFER, 0);
    GLint prev = 0;
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &prev);
    glBindFramebuffer (GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fboTex, 0);
    glFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, fboDepth);
    const bool ok = glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) prev);
    fboW = ok ? w : 0; fboH = ok ? h : 0;
    return ok;
}

/** test: the card's picture read back, saved beside the processor's picture of the same frame, and how far
    they are apart (grey steps of 255) */
void GpuPicture::compare (const GpuFrame& f, int w, int h)
{
    glFinish();
    std::vector<uint8_t> px ((size_t) w * (size_t) h * 4);
    glPixelStorei (GL_PACK_ALIGNMENT, 1);
    glReadPixels (0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    juce::Image got (juce::Image::ARGB, w, h, false);
    {
        juce::Image::BitmapData bd (got, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < h; ++y)
        {
            const uint8_t* src = px.data() + (size_t) (h - 1 - y) * (size_t) w * 4;
            auto* dst = (uint32_t*) bd.getLinePointer (y);
            for (int x = 0; x < w; ++x)
                dst[x] = 0xff000000u | ((uint32_t) src[4 * x] << 16) | ((uint32_t) src[4 * x + 1] << 8) | (uint32_t) src[4 * x + 2];
        }
    }
    f.compareDir.createDirectory();
    auto save = [&] (const juce::Image& im, const char* name)
    {
        auto file = f.compareDir.getChildFile (name);
        file.deleteFile();
        juce::FileOutputStream os (file);
        if (os.openedOk()) juce::PNGImageFormat().writeImageToStream (im, os);
    };
    save (got, "gpu.png");
    save (f.compareWith, "cpu.png");
    juce::String text;
    text << "card: " << cardName() << "\n" << "glitch shaders: " << glitchGpu.status() << "\n" << "picture " << w << " x " << h << ", the processor's " << f.compareWith.getWidth() << " x " << f.compareWith.getHeight() << "\n";
    if (f.compareWith.getWidth() == w && f.compareWith.getHeight() == h)
    {
        juce::Image::BitmapData a (got, juce::Image::BitmapData::readOnly), b (f.compareWith, juce::Image::BitmapData::readOnly);
        double sum = 0.0;
        int worst = 0;
        int64_t over4 = 0, over16 = 0;
        juce::Image diff (juce::Image::ARGB, w, h, false);
        juce::Image::BitmapData dd (diff, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < h; ++y)
        {
            const auto* pa = (const uint32_t*) a.getLinePointer (y);
            const auto* pb = (const uint32_t*) b.getLinePointer (y);
            auto* pd = (uint32_t*) dd.getLinePointer (y);
            for (int x = 0; x < w; ++x)
            {
                const int d = std::abs ((int) ((pa[x] >> 8) & 255u) - (int) ((pb[x] >> 8) & 255u));
                sum += d; worst = juce::jmax (worst, d);
                over4 += d > 4 ? 1 : 0; over16 += d > 16 ? 1 : 0;
                const uint32_t v = (uint32_t) juce::jmin (255, d * 8);
                pd[x] = 0xff000000u | (v << 16) | (v << 8) | v;
            }
        }
        const double n = (double) w * (double) h;
        text << "mean difference " << juce::String (sum / n, 3) << " of 255, worst " << worst << "\n"
             << "pixels more than 4 apart: " << juce::String (100.0 * (double) over4 / n, 3) << " %, more than 16: " << juce::String (100.0 * (double) over16 / n, 3) << " %\n";
        save (diff, "difference_x8.png");
    }
    else
        text << "sizes differ: not compared\n";
    f.compareDir.getChildFile ("result.txt").replaceWithText (text);
    ++compared;
}
} // namespace rysum

// ---------------------------------------------------------------------------
// the card's window lets the mouse and the keyboard through (Windows; at the end of the file: windows.h's
// macros stay away from the code above)
// ---------------------------------------------------------------------------
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>

void rysum::GpuPicture::letInputThrough (juce::Component& view)
{
    auto* peer = view.getPeer();
    if (peer == nullptr) return;
    const auto top = (HWND) peer->getNativeHandle();
    // (the plugin's own controls are not windows of their own: every JUCE window below the plugin's is the card's)
    EnumChildWindows (top, [] (HWND h, LPARAM) -> BOOL
    {
        char name[16] {};
        GetClassNameA (h, name, (int) sizeof (name));
        if (std::strncmp (name, "JUCE_", 5) == 0 && IsWindowEnabled (h)) EnableWindow (h, FALSE);
        return TRUE;
    }, 0);
}
#else
void rysum::GpuPicture::letInputThrough (juce::Component&) {}
#endif
