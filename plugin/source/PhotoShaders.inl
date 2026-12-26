// The shaders of the photographic picture (PhotoGpu.cpp includes this file once, inside its namespace).

// ---------------------------------------------------------------------------
// the scene's triangles: seen from the eye, a face of the probe, the floor's mirror, or the sun
// ---------------------------------------------------------------------------
static const char* const kSceneVertex = R"(#version 150
in vec3 aPos;
in vec3 aNrm;
in vec2 aUv;
in vec3 aMat;
uniform vec3 uEye, uR, uU, uF;
uniform vec2 uProj;
uniform float uMirror;      // 1 = mirrored in the floor
uniform float uSunView;     // 1 = the shadow map
uniform mat4 uShadowM;
out vec3 vP;
out vec3 vNrm;
out vec2 vUV;
flat out vec3 vMat;
void main()
{
    vP = aPos; vNrm = aNrm; vUV = aUv; vMat = aMat;
    if (uSunView > 0.5) { gl_Position = uShadowM * vec4 (aPos, 1.0); return; }
    vec3 q = uMirror > 0.5 ? vec3 (aPos.xy, -aPos.z) : aPos;
    vec3 d = q - uEye;
    float z = dot (d, uF);
    gl_Position = vec4 (dot (d, uR) * uProj.x, dot (d, uU) * uProj.y, z - 0.12, z);
}
)";
static const char* const kEmptyFragment = R"(#version 150
void main() {}
)";

// what the scene and the shafts of light both ask: the outline of the Saal, its windows, the sun
static const char* const kRoomCommon = R"(#version 150
uniform vec4 uWall[12];
uniform vec4 uWallLook[12];
uniform int uWalls;
uniform vec4 uRoom;         // height, window sill, where the arch springs, how much of the ceiling is gone
uniform vec3 uSun, uSunCol, uSkyCol;
uniform float uMesh;
uniform sampler2DShadow uShadow;
uniform mat4 uShadowM;
uniform float uShadowAmt;

float hash21 (vec2 p)
{
    vec3 q = fract (vec3 (p.xyx) * 0.1031);
    q += dot (q, q.yzx + 33.33);
    return fract ((q.x + q.y) * q.z);
}
float vnoise (vec2 p)
{
    vec2 i = floor (p), f = p - i;
    f = f * f * (3.0 - 2.0 * f);
    return mix (mix (hash21 (i), hash21 (i + vec2 (1, 0)), f.x), mix (hash21 (i + vec2 (0, 1)), hash21 (i + vec2 (1, 1)), f.x), f.y);
}
// how far outside a window's edge a point of the wall is (m; negative = in it): a lancet, an equilateral arch
float windowEdge (vec4 look, float len, float u, float z, out float x)
{
    float bay = len / max (1.0, look.y), hw = look.z;
    x = mod (u, bay) - 0.5 * bay;
    float ax = abs (x);
    float side = z < uRoom.z ? ax - hw : length (vec2 (ax + hw, z - uRoom.z)) - 2.0 * hw;
    return max (side, uRoom.y - z);
}
// the first surface of the Saal a ray meets: -1 the floor, -2 the ceiling, else the wall; u along that wall
float traceRoom (vec3 p, vec3 d, out int which, out float u)
{
    float best = 1.0e5;
    which = -2; u = 0.0;
    if (d.z > 1.0e-5) best = (uRoom.x - p.z) / d.z;
    else if (d.z < -1.0e-5) { best = -p.z / d.z; which = -1; }
    for (int i = 0; i < uWalls; ++i)
    {
        vec2 a = uWall[i].xy, e = uWall[i].zw - a;
        float den = d.x * e.y - d.y * e.x;
        if (den < 1.0e-6) continue;                     // (only from inside)
        vec2 w = a - p.xy;
        float t = (w.x * e.y - w.y * e.x) / den, s = (w.x * d.y - w.y * d.x) / den;
        if (t > 1.0e-3 && t < best && s >= 0.0 && s <= 1.0) { best = t; which = i; u = s * length (e); }
    }
    return max (best, 0.0);
}
float shadowAt (vec3 p, float wide)
{
    vec4 q = uShadowM * vec4 (p, 1.0);
    vec3 s = q.xyz * 0.5 + 0.5;
    if (any (lessThan (s, vec3 (0.0))) || any (greaterThan (s, vec3 (1.0)))) return 1.0;
    s.z -= 0.0012;
    if (wide <= 0.0) return texture (uShadow, s);
    float r = wide / 1536.0, sum = 0.0;
    sum += texture (uShadow, s + vec3 (-0.9, -0.4, 0.0) * r) + texture (uShadow, s + vec3 (0.4, -0.9, 0.0) * r);
    sum += texture (uShadow, s + vec3 (0.9, 0.4, 0.0) * r) + texture (uShadow, s + vec3 (-0.4, 0.9, 0.0) * r);
    sum += texture (uShadow, s) + texture (uShadow, s + vec3 (1.6, -1.4, 0.0) * r) + texture (uShadow, s + vec3 (-1.6, 1.4, 0.0) * r);
    return sum / 7.0;
}
// the colours of a window (q: across from its middle, up; e: how far inside its edge): a border of ruby and blue
// that follows the arch, roundels up the middle, pale quarries between them; soft: how far it has blurred
vec3 stained (vec2 q, float e, float hw, float soft)
{
    const vec3 ruby = vec3 (1.35, 0.10, 0.07), blue = vec3 (0.10, 0.26, 1.45), gold = vec3 (1.35, 0.80, 0.16), green = vec3 (0.18, 0.95, 0.34);
    float s = 0.004 + soft;
    vec3 c = vec3 (1.04, 0.99, 0.87);
    float k = fract (q.y / 0.52), alt = smoothstep (0.5 - s, 0.5 + s, k) - smoothstep (1.0 - s, 1.0, k);
    c = mix (c, mix (ruby, blue, alt), 1.0 - smoothstep (0.13 - s, 0.13 + s, e));
    c = mix (c, gold, smoothstep (0.115 - s, 0.115 + s, e) * (1.0 - smoothstep (0.15 - s, 0.15 + s, e)));
    float step1 = 1.25, id = floor ((q.y - uRoom.y - 0.10) / step1), z = q.y - uRoom.y - 0.10 - (id + 0.5) * step1;
    float R = min (0.36, hw - 0.19), d = length (vec2 (q.x, z)), a = atan (z, q.x);
    if (R > 0.12 && q.y < uRoom.z + 0.9 * hw)
    {
        float pet = 0.5 + 0.5 * cos (a * (mod (id, 2.0) < 0.5 ? 6.0 : 8.0)), r = d / R, t = s / R;
        bool odd = mod (id, 2.0) > 0.5;
        vec3 m = odd ? ruby : blue;
        m = mix (m, gold, smoothstep (0.80 - t, 0.80 + t, r));
        m = mix (m, odd ? blue : ruby, 1.0 - smoothstep (0.42 + 0.30 * pet - t, 0.42 + 0.30 * pet + t, r));
        m = mix (m, green, (1.0 - smoothstep (0.34 - t, 0.34 + t, r)) * 0.9);
        m = mix (m, gold, 1.0 - smoothstep (0.18 - t, 0.18 + t, r));
        c = mix (c, m, 1.0 - smoothstep (1.0 - t, 1.0 + t, r));
    }
    return c;
}
// how much of the sun reaches a point, and in what colour: through the windows, an open roof, what has dissolved
vec3 sunAt (vec3 p, float wide)
{
    if (uSunCol.x + uSunCol.y + uSunCol.z < 1.0e-3 || uSun.z < 0.02) return vec3 (0.0);
    float v = 1.0;
    vec3 tint = vec3 (1.0);
    if (uMesh < 0.5)
    {
        int w; float u;
        float t = traceRoom (p, uSun, w, u);
        if (w == -2) v = uRoom.w;
        else if (w < 0) return vec3 (0.0);
        else
        {
            vec4 k = uWallLook[w];
            float open = k.w;
            if (k.x > 1.5) open = max (open, 0.75);
            else if (k.x > 0.5)
            {
                float x, len = distance (uWall[w].xy, uWall[w].zw), z = p.z + uSun.z * t;
                float e = windowEdge (k, len, u, z, x), soft = 0.012 + 0.006 * t;
                float bars = smoothstep (0.02, 0.02 + soft * 2.0, abs (x)) * smoothstep (0.02, 0.02 + soft * 2.0, abs (z - uRoom.z));
                float through = (1.0 - smoothstep (-soft, soft, e)) * (0.35 + 0.65 * bars) * 0.85;
                tint = mix (stained (vec2 (x, z), -e, k.z, soft), vec3 (1.0), clamp (open / max (1.0e-3, max (open, through)), 0.0, 1.0));
                open = max (open, through);
            }
            v = open;
        }
    }
    if (v <= 0.002) return vec3 (0.0);
    return tint * (v * mix (1.0, shadowAt (p, wide), uShadowAmt));
}
)";

// ---------------------------------------------------------------------------
// a surface and its light
// ---------------------------------------------------------------------------
static const char* const kSceneFragment = R"(
in vec3 vP;
in vec3 vNrm;
in vec2 vUV;
flat in vec3 vMat;
uniform vec3 uEye;
uniform float uMirror;
uniform vec4 uMat[32];
uniform float uGloss[32];
uniform vec2 uView;
uniform float uProbing;     // 1 = a face of the probe is drawn: no fine detail, no mirroring
uniform vec3 uProbeAt;
uniform float uProbeMix, uProbeLod;
uniform samplerCube uProbeA, uProbeB;
uniform sampler2DArray uAlbedo, uRelief;
uniform sampler2D uFloor;
uniform float uFloorOn;
uniform vec4 uLamp[24];
uniform vec4 uLampC[24];    // colour, 1 / reach^2
uniform int uLampN;
uniform float uGlow;        // a film: how bright a sounding pipe is (1 = as it is)
uniform vec4 uAir;          // wear, the size of a dissolving surface's pieces, ripples, the light is off
uniform vec4 uRip[4];
uniform float uRipS[4];
uniform float uReliefAmt;   // how deep the relief goes (1 = as the material has it)
out vec4 colour;

const float PI = 3.14159265;

// the relief of the surface looked at: how its coordinates change along the room's axes, its tile, its depth (m)
vec3 gU, gV, gN;
vec2 gTile, gDx, gDy, gAt;
float gLayer = -1.0, gDepth = 0.0, gHigh = 1.0;
float heightAt (vec2 uv) { return textureGrad (uAlbedo, vec3 (uv / gTile, gLayer), gDx, gDy).a; }
// how much light from L gets down to the point: the stones and folds round it stand in its way
float reliefShade (vec3 L)
{
    float nl = dot (L, gN);
    if (gDepth <= 0.0 || nl <= 0.01) return 1.0;
    vec2 way = vec2 (dot (L, gU), dot (L, gV)) * (gDepth / max (nl, 0.12));
    float up = 1.0 - gHigh, occ = 0.0;
    for (int i = 1; i <= 7; ++i)
    {
        float t = up * (float (i) - 0.5) / 7.0;
        occ = max (occ, (heightAt (gAt + way * t) - gHigh - t) * (1.0 - 0.6 * float (i) / 7.0));
    }
    return 1.0 - clamp (occ * 6.0, 0.0, 0.92);
}

vec3 probe (vec3 d, float lod) { return mix (textureLod (uProbeA, d, lod).rgb, textureLod (uProbeB, d, lod).rgb, uProbeMix); }

// what a ray from p meets, looked up in the probe where it really is (not as if the room were infinitely far)
vec3 mirrored (vec3 p, vec3 r, float rough)
{
    float lod = uProbeLod * sqrt (clamp (rough, 0.0, 1.0)) * 0.94;
    if (uMesh > 0.5) return probe (r, lod);
    int w; float u;
    float t = traceRoom (p, r, w, u);
    vec3 q = p + r * min (t, 200.0) - uProbeAt;
    return probe (mix (normalize (q), r, rough * rough), lod);
}
float ggx (float nh, float a) { float a2 = a * a, k = nh * nh * (a2 - 1.0) + 1.0; return a2 / (PI * k * k); }
float smithV (float nv, float nl, float a) { float k = 0.5 * a; return 0.25 / ((nv * (1.0 - k) + k) * (nl * (1.0 - k) + k)); }
vec3 fres (vec3 f0, float c) { return f0 + (1.0 - f0) * pow (1.0 - c, 5.0); }
vec3 envBrdf (vec3 f0, float rough, float nv)
{
    vec4 r = rough * vec4 (-1.0, -0.0275, -0.572, 0.022) + vec4 (1.0, 0.0425, 1.04, -0.04);
    float a = min (r.x * r.x, exp2 (-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2 (-1.04, 1.04) * a + r.zw;
    return f0 * ab.x + ab.y;
}
vec3 skyAt (vec3 d)
{
    float h = clamp (d.z, 0.0, 1.0);
    vec3 c = uSkyCol * mix (vec3 (1.25, 1.2, 1.12), vec3 (0.62, 0.8, 1.15), pow (h, 0.55));
    if (d.z < 0.0) c = mix (c, uSkyCol * vec3 (0.32, 0.33, 0.28), smoothstep (0.0, 0.12, -d.z));
    float s = max (0.0, dot (d, uSun));
    return c + uSunCol * (0.35 * pow (s, 24.0) + 6.0 * smoothstep (0.9993, 0.9997, s));
}
// a leaded window seen from inside: quarries of slightly uneven old glass
vec3 glassLight (vec2 q, vec3 d, float px, vec3 stain)
{
    vec2 g = vec2 (q.x + q.y * 0.62, q.x - q.y * 0.62) / 0.17;
    vec2 id = floor (g), f = abs (fract (g) - 0.5);
    float w = 0.045 + px / 0.17;
    float lead = smoothstep (0.5 - w, 0.5 - w * 0.4, max (f.x, f.y));
    float h = hash21 (id + 7.0);
    vec3 tint = mix (vec3 (1.0, 0.95, 0.84), vec3 (0.86, 0.98, 0.94), h);
    if (h > 0.93) tint = vec3 (1.0, 0.74, 0.36);
    vec3 bent = normalize (d + 0.09 * vec3 (hash21 (id) - 0.5, hash21 (id + 3.0) - 0.5, hash21 (id + 5.0) - 0.5));
    vec3 c = max (skyAt (bent), uSkyCol * 0.75) * tint * (0.75 + 0.35 * h) * stain;
    return c * (1.0 - 0.96 * lead * exp (-px * 4.0));
}

void main()
{
    int slot = int (vMat.x + 0.5);
    vec4 m = uMat[slot];
    int kind = int (m.x + 0.5);
    vec3 P = vP;
    if (m.w > 0.0)
    {
        // (broken out like masonry: torn edges, large holes with crumbs round them; or point by point)
        float h = hash21 (floor (gl_FragCoord.xy));
        if (uAir.y > 1.0e-3)
        {
            vec2 q = vUV / (uAir.y * 2.6) + float (slot) * 17.0;
            float n = 0.60 * vnoise (q) + 0.26 * vnoise (q * 2.3 + 5.0) + 0.14 * vnoise (q * 6.1 + 9.0);
            h = smoothstep (0.18, 0.82, n) * 0.998 + 0.001;
        }
        if (h < m.w) discard;
    }
    if (uMirror > 0.5 && P.z < 0.004) discard;                  // (the floor is not in its own way)
    vec3 eye = uMirror > 0.5 ? vec3 (uEye.xy, -uEye.z) : uEye;
    vec3 V = eye - P;
    float dist = length (V);
    V /= dist;
    vec3 dpx = dFdx (P), dpy = dFdy (P);
    vec2 dux = dFdx (vUV), duy = dFdy (vUV);
    float px = max (length (dpx), length (dpy));                // (a pixel's size on the surface, m)
    vec3 Ng = normalize (cross (dpx, dpy));
    if (dot (Ng, V) < 0.0) Ng = -Ng;
    vec3 N = dot (vNrm, vNrm) > 0.01 ? normalize (vNrm) : Ng;
    if (dot (N, Ng) < 0.0) N = -N;

    // ---- the material
    vec3 alb = vec3 (0.6), F0 = vec3 (0.04), emit = vec3 (0.0);
    float rough = 0.7, cav = 1.0, relief = 0.0;
    bool metal = false;
    float tone = m.y * (slot >= 8 && slot < 20 ? (kind == 5 ? 1.0 : mix (1.0, vMat.y, 0.55)) : vMat.y);      // (the print's plinth is darker)
    vec3 tn = vec3 (0.0, 0.0, 1.0);
    int layer = -1;
    vec2 tile = vec2 (1.0);
    float ref = 0.75;                                           // (the tone at which the colour is as baked)
    if (kind == 1) { layer = 0; tile = vec2 (4.96, 5.12); ref = 0.78; relief = 1.0; }
    else if (kind == 2) { layer = 1; tile = vec2 (4.0); ref = 0.75; relief = 0.7; }
    else if (kind == 3) { layer = 2; tile = vec2 (3.2); ref = 0.52; relief = 0.8; }
    else if (kind == 5) { layer = 3; tile = vec2 (2.56); ref = 0.3; relief = 1.0; }
    else if (kind == 7) { layer = 4; tile = vec2 (6.4); ref = 0.62; relief = 0.8; }
    else if (kind == 8) { layer = 5; tile = vec2 (4.8, 2.56); ref = 0.5; relief = 0.8; }
    else if (kind == 9 && slot == 2) { layer = 1; tile = vec2 (4.0); ref = 0.5; relief = 0.7; }     // (no carpet under a ceiling)
    else if (kind == 9) { layer = 6; tile = vec2 (1.92); ref = 0.4; relief = 1.0; }
    vec2 uv = vUV;
    if (layer >= 0 && uProbing < 0.5 && uMirror < 0.5 && uReliefAmt > 0.0 && slot != 6)
    {
        // into the relief: the ray of sight goes on below the surface until it meets the stone, the fold, the pile
        // (each eye of a headset its own way: so the joints lie deeper than the blocks)
        float det = dot (dpx, cross (dpy, Ng));
        if (abs (det) > 1.0e-14)
        {
            vec3 a = cross (dpy, Ng) / det, b = cross (Ng, dpx) / det;
            gU = a * dux.x + b * duy.x; gV = a * dux.y + b * duy.y; gN = Ng;
            gTile = tile; gLayer = float (layer); gDx = dux / tile; gDy = duy / tile;
            float deep = matTile (layer).z * uReliefAmt, nvg = max (dot (V, Ng), 0.16);
            deep *= smoothstep (0.6, 3.0, deep / px);            // (from afar, nothing of it is seen)
            if (deep > 0.0)
            {
                gDepth = deep;
                int steps = int (mix (22.0, 9.0, nvg)) + (layer == 3 ? 8 : 0);
                vec2 way = -vec2 (dot (V, gU), dot (V, gV)) * (deep / nvg) / float (steps);
                float dh = 1.0 / float (steps), ray = 1.0, h = heightAt (uv), before = 0.0;
                for (int i = 0; i < steps && h < ray; ++i)
                {
                    before = ray - h;
                    uv += way; ray -= dh;
                    h = heightAt (uv);
                }
                float over = max (0.0, h - ray), back = over / max (1.0e-5, over + before);
                uv -= way * back; ray += dh * back;
                gHigh = clamp (ray, 0.0, 1.0);
                P -= V * ((1.0 - gHigh) * deep / nvg);
            }
            gAt = uv;
        }
    }
    if (layer >= 0)
    {
        vec3 tc = vec3 (uv / tile, float (layer));
        vec4 a = textureGrad (uAlbedo, tc, dux / tile, duy / tile), r = textureGrad (uRelief, tc, dux / tile, duy / tile);
        alb = a.rgb * a.rgb;
        vec2 rn = r.xy * 2.0 - 1.0;
        tn = vec3 (rn * relief * min (1.6, uReliefAmt), max (0.25, sqrt (max (0.0, 1.0 - dot (rn, rn)))));
        rough = r.z; cav = r.w;
        if (uProbing < 0.5)
        {
            // close by: a finer grain than the texture holds; from afar: broad stains, so nothing repeats
            float nearBy = clamp (1.0 - px * 160.0, 0.0, 1.0);
            if (nearBy > 0.0)
            {
                vec4 d = texture (uRelief, vec3 (uv / 0.41, 7.0));
                tn.xy += (d.xy * 2.0 - 1.0) * nearBy * (kind == 9 ? 0.9 : 0.35);
                alb *= 1.0 + (d.w - 0.5) * 0.35 * nearBy;
            }
            float broad = vnoise (uv * 0.37 + 3.7) * 0.6 + vnoise (uv * 1.13) * 0.4;
            alb *= 0.86 + 0.28 * broad;
            rough = clamp (rough + (broad - 0.5) * 0.22, 0.05, 1.0);
            if (uAir.x > 0.0 && kind < 9)
            {
                // traces of use: water has run down the walls, the floor is worn dull
                float st = smoothstep (0.5, 0.85, vnoise (vec2 (vUV.x * 0.9, vUV.y * 0.16 + 3.1))) * (0.6 + 0.4 * vnoise (vUV * vec2 (6.0, 2.0)));
                alb *= mix (vec3 (1.0), vec3 (0.42, 0.38, 0.30), uAir.x * st);
                rough = mix (rough, 0.9, 0.5 * uAir.x * st);
            }
        }
        alb *= clamp (tone / ref, 0.25, 1.35);
        // (how polished a floor or a board is: the Saal's own highs and scatter say)
        rough = clamp (rough - 0.35 * uGloss[slot], 0.06, 1.0);
    }
    else if (kind == 10)
    {
        // a pipe of tin and lead: u round it (0 = its mouth), v along it
        metal = true;
        float uw = abs (fract (vUV.x + 0.5) - 0.5), v = vUV.y;
        F0 = mix (vec3 (0.46, 0.46, 0.47), vec3 (0.86, 0.83, 0.77), smoothstep (0.45, 0.95, vMat.y));
        float cloud = vnoise (vec2 (uw * 16.0, v * 9.0) + vMat.y * 40.0), fine = vnoise (vec2 (uw * 90.0, v * 60.0));
        rough = 0.28 + 0.10 * cloud + 0.02 * fine;
        F0 *= 0.9 + 0.1 * cloud;
        // (the metal as it was cast and planed: spots of tin, scratches along the pipe)
        vec3 tt = vec3 (vUV.x, v * 2.6 + vMat.y * 7.3, 8.0);
        vec4 tc = texture (uAlbedo, tt), tr = texture (uRelief, tt);
        F0 *= mix (vec3 (1.0), tc.rgb * tc.rgb * 1.45, 0.85);
        rough = clamp (rough + (tr.z - 0.34) * 0.9, 0.08, 0.9);
        F0 = mix (F0, F0 * vec3 (0.62, 0.55, 0.42), uAir.x * smoothstep (0.35, 0.8, vnoise (vec2 (uw * 11.0, v * 5.0))));
        rough += 0.25 * uAir.x * cloud;
        tn.xy = vec2 (0.006 * (fine - 0.5), 0.02 * (cloud - 0.5)) + (tr.xy * 2.0 - 1.0) * 1.4 * uReliefAmt;
        if (uw < 0.082)
        {
            // the mouth: the cut, the upper lip bevelled inwards, the ears at its sides
            if (uw < 0.075 && v > 0.175 && v < 0.213) { F0 *= 0.05; rough = 0.8; cav = 0.12; }
            else if (v >= 0.213 && v < 0.262) { tn.y -= 0.55 * (1.0 - (v - 0.213) / 0.049); rough *= 0.8; }
            else if (v > 0.15 && v <= 0.175) tn.y += 0.35;
        }
        if (abs (v - 0.16) < 0.004) { cav = 0.45; tn.y += 0.6; }        // (where foot and body are soldered)
        if (v > 0.985) { rough *= 0.7; tn.y += 0.4; }
        alb = vec3 (0.0);
        rough = clamp (rough / (0.6 + 0.4 * uGloss[slot]), 0.07, 0.9);
    }
    else if (kind == 12)
    {
        // velvet in real folds: dark where one looks into the pile, light along its edges
        float nap = vnoise (P.xy * 130.0 + P.z * 61.0), worn = vnoise (vec2 (P.x + P.y, P.z * 0.4) * 2.3);
        alb = (vMat.y < 0.4 ? vec3 (0.010, 0.008, 0.008) : vec3 (0.36, 0.008, 0.012)) * (0.75 + 0.3 * nap + 0.25 * worn);
        alb *= 0.6 + 1.5 * pow (1.0 - max (0.0, dot (N, V)), 2.0);
        cav = clamp (0.72 - 2.4 * vUV.x, 0.10, 1.0);              // (u: how deep in a fold)
        F0 = vec3 (0.02); rough = 0.95;
    }
    else if (kind == 13)
    {
        float w = vnoise (P.xy * 3.1 + P.z * 2.3) + 0.5 * vnoise (P.yz * 7.7 + P.x * 3.0);
        float vein = 1.0 - smoothstep (0.0, 0.055, abs (fract (w * 1.5 + P.z * 0.5) - 0.5));
        cav = clamp (0.88 - 3.4 * vUV.x, 0.16, 1.0);
        alb = vec3 (0.30, 0.29, 0.27) * clamp (tone, 0.3, 1.0) * (1.0 - 0.16 * vein * vnoise (P.xz * 5.0)) * (0.92 + 0.1 * vnoise (P.xz * 23.0 + P.y * 11.0));
        rough = 0.34 + 0.12 * vnoise (P.xz * 9.0 + P.y);
    }
    else if (kind == 14)
    {
        // a floor in two tones under one coat of lacquer
        alb = vMat.y < 0.6 ? vec3 (0.016, 0.009, 0.008) : vec3 (0.66, 0.58, 0.45) * (0.9 + 0.12 * vnoise (P.xy * 5.0));
        rough = 0.10 + 0.10 * vnoise (P.xy * 1.7) + 0.05 * vnoise (P.xy * 14.0);
        F0 = vec3 (0.05);
    }
    else if (kind == 15)
    {
        alb = vec3 (0.016, 0.014, 0.013);
        rough = 0.36 + 0.14 * vnoise (P.xy * 60.0 + P.z * 41.0);
        if (px < 0.004) N = normalize (N + 0.10 * (vec3 (vnoise (P.xy * 170.0 + P.z * 90.0), vnoise (P.yz * 170.0 + P.x * 90.0), vnoise (P.zx * 170.0 + P.y * 90.0)) - 0.5));
    }
    else if (kind == 16) { alb = vec3 (0.8, 0.75, 0.65); emit = vec3 (1.0, 0.80, 0.52) * mix (3.6, 0.25, uAir.w); }
    else if (kind == 11) { alb = vec3 (0.012); rough = 0.95; cav = 0.35; }
    else if (kind == 6)
    {
        // old mirrors, one beside the other: bevelled edges, the silver gone in spots, most towards the edges
        metal = true; alb = vec3 (0.0); F0 = vec3 (0.92, 0.93, 0.92);
        vec2 g = fract (vUV / vec2 (1.2, 1.8)) * vec2 (1.2, 1.8), e = min (g, vec2 (1.2, 1.8) - g);
        float d = min (e.x, e.y), foxed = smoothstep (0.80, 1.05, vnoise (vUV * 9.0) * 0.5 + vnoise (vUV * 31.0) * 0.35 + 0.55 * exp (-d * 16.0)) + 0.06 * vnoise (vUV * 3.0);
        rough = 0.02 + 0.25 * foxed;
        F0 *= mix (vec3 (1.0), vec3 (0.42, 0.36, 0.28), foxed);
        tn.xy = 0.004 * (vec2 (vnoise (vUV * 2.1), vnoise (vUV * 2.1 + 9.0)) - 0.5);
        if (d < 0.035) { if (e.x < e.y) tn.x += g.x < 0.6 ? -0.13 : 0.13; else tn.y += g.y < 0.9 ? -0.13 : 0.13; }
        if (d < 0.006) { F0 = vec3 (0.05, 0.045, 0.04); rough = 0.6; }
    }
    else if (kind == 4) { alb = vec3 (0.05, 0.06, 0.055); rough = 0.05; }
    else { alb = vec3 (0.62, 0.60, 0.55) * clamp (tone, 0.2, 1.2); rough = clamp (0.6 - 0.4 * uGloss[slot], 0.08, 1.0); }

)"
// (in pieces: the compiler takes 16 KB at most in one)
R"(    // ---- the windows: cut into the wall, half a metre deep
    int own = slot >= 8 && slot < 8 + uWalls && uMesh < 0.5 ? slot - 8 : -1;
    vec3 wn = vec3 (0.0), wt = vec3 (1.0, 0.0, 0.0);
    bool isGlass = false, isReveal = false;
    if (own >= 0)
    {
        vec2 e = uWall[own].zw - uWall[own].xy;
        float len = length (e);
        wt = vec3 (e / len, 0.0);
        wn = vec3 (-wt.y, wt.x, 0.0);
        float u = dot (P.xy - uWall[own].xy, wt.xy);
        vec4 k = uWallLook[own];
        if (k.x > 1.5)
        {
            vec2 c = abs (fract (vec2 (u / 1.2, P.z / 1.5)) - 0.5) * vec2 (1.2, 1.5);
            float bar = max (smoothstep (0.6 - 0.035 - px, 0.6 - 0.03, c.x), smoothstep (0.75 - 0.035 - px, 0.75 - 0.03, c.y));
            if (bar < 0.5) { isGlass = true; emit = skyAt (-V) * 0.8; }
            else { alb = vec3 (0.05); rough = 0.4; }
        }
        else if (k.x > 0.5)
        {
            float x, edge = windowEdge (k, len, u, P.z, x);
            if (edge < 0.0)
            {
                // the ray goes on into the opening: it meets the glass at the back, or the splayed side
                vec3 dir = -V;
                float into = max (1.0e-3, -dot (dir, wn)), depth = 0.5;
                vec2 slide = vec2 (dot (dir, wt), dir.z) / into;
                float x2, lo = 0.0, hi = depth;
                float back = windowEdge (k, len, u + slide.x * depth, P.z + slide.y * depth, x2);
                float splay = 0.2;                              // (the opening narrows towards the glass)
                if (back < -splay * depth || uProbing > 0.5)
                {
                    isGlass = true;
                    vec2 q = vec2 (x2, P.z + slide.y * depth);
                    emit = glassLight (q, dir, px * (1.0 + depth / dist), stained (q, -back - splay * depth, k.z - splay * depth, 0.0));
                    float bar = min (abs (x2), abs (q.y - uRoom.z));
                    if (uProbing < 0.5) emit *= smoothstep (0.018, 0.03 + px, bar);
                    float rim = -back - splay * depth;
                    emit *= mix (0.25, 1.0, smoothstep (0.0, 0.05 + px, rim));
                }
                else
                {
                    for (int i = 0; i < 6; ++i)
                    {
                        float md = 0.5 * (lo + hi), xm;
                        if (windowEdge (k, len, u + slide.x * md, P.z + slide.y * md, xm) < -splay * md) lo = md; else hi = md;
                    }
                    isReveal = true;
                    float xr; float zr = P.z + slide.y * lo;
                    windowEdge (k, len, u + slide.x * lo, zr, xr);
                    vec3 out2 = zr < uRoom.y + 0.03 + splay * lo ? vec3 (0.0, 0.0, 1.0) : (zr > uRoom.z ? normalize (vec3 (-sign (xr) * wt.xy, -0.8)) : vec3 (-sign (xr) * wt.xy, 0.0));
                    N = normalize (out2 + 0.25 * wn);
                    P += dir * (lo / into);
                    // the daylight grazing it, brighter towards the glass
                    emit = alb * uSkyCol * (0.22 + 0.75 * lo / depth) + alb * uSunCol * 0.10 * max (0.0, dot (N, uSun));
                    alb *= 0.8;
                }
            }
            else cav *= 0.72 + 0.28 * smoothstep (0.0, 0.05, abs (edge - 0.09));      // (a moulding round it)
        }
    }

    // ---- the relief bends the normal
    if (! isReveal && ! isGlass && uProbing < 0.5)
    {
        vec3 a = cross (dpy, N), b = cross (N, dpx);
        vec3 T = a * dux.x + b * duy.x, B = a * dux.y + b * duy.y;
        float inv = inversesqrt (max (1.0e-20, max (dot (T, T), dot (B, B))));
        N = normalize (T * (tn.x * inv) + B * (tn.y * inv) + N * tn.z);
    }
    float nv = clamp (dot (N, V), 0.02, 1.0);
    if (uProbing < 0.5 && kind != 6)
    {
        // (a bent surface smaller than a pixel glitters: as rough as its normals differ)
        vec3 nx = dFdx (N), ny = dFdy (N);
        rough = sqrt (clamp (rough * rough + min (0.25, 0.5 * (dot (nx, nx) + dot (ny, ny))), 0.0, 1.0));
    }

    // ---- the light
    vec3 diff = vec3 (0.0), spec = vec3 (0.0);
    float a = max (0.004, rough * rough);
    vec3 sun = vec3 (0.0);
    float nls = dot (N, uSun);
    if (nls > 0.0 && ! isReveal)
    {
        sun = sunAt (P + Ng * 0.015, uProbing > 0.5 ? 0.0 : 1.6);
        if (sun.r + sun.g + sun.b > 0.0)
        {
            sun *= reliefShade (uSun);
            vec3 H = normalize (V + uSun), F = fres (F0, max (0.0, dot (V, H)));
            diff += uSunCol * (sun * nls / PI);
            spec += uSunCol * F * min (30.0, ggx (max (0.0, dot (N, H)), a) * smithV (nv, nls, a)) * (sun * nls);
        }
    }
    for (int i = 0; i < uLampN; ++i)
    {
        vec3 L = uLamp[i].xyz - P;
        float d2 = dot (L, L);
        L *= inversesqrt (d2 + 1.0e-5);
        float nl = dot (N, L);
        if (nl <= 0.0) continue;
        vec3 e = uLampC[i].rgb * (uLamp[i].w * 5.0 / (0.12 + d2 * (0.35 + uLampC[i].w)));
        if (i < 3 && uProbing < 0.5) e *= reliefShade (L);
        vec3 H = normalize (V + L);
        diff += e * (nl / PI);
        spec += e * fres (F0, max (0.0, dot (V, H))) * min (20.0, ggx (max (0.0, dot (N, H)), max (a, 0.02)) * smithV (nv, nl, a)) * nl;
    }
    // the sky's light through the windows, as each wall's row of them would give it as one area
    float corner = 1.0;
    if (uMesh < 0.5)
    {
        float zm = 0.5 * (uRoom.y + uRoom.z) + 0.4;
        for (int i = 0; i < uWalls; ++i)
        {
            vec2 wa = uWall[i].xy, e = uWall[i].zw - wa;
            float len = length (e);
            vec2 t = e / len, n = vec2 (-t.y, t.x);
            float along = dot (P.xy - wa, t), off = dot (P.xy - wa, n);
            float seg = length (vec2 (off, max (0.0, max (-along, along - len))));
            if (i != own) corner *= 0.62 + 0.38 * smoothstep (-0.1, 1.3, seg);
            vec4 k = uWallLook[i];
            float open = max (k.w, k.x > 1.5 ? 0.85 : (k.x > 0.5 ? 1.7 * k.z * k.y / len : 0.0));
            if (open <= 0.0 || i == own || off <= 0.02) continue;
            vec3 c = vec3 (wa + t * clamp (along, min (0.5 * len, 1.0), max (0.5 * len, len - 1.0)), zm);
            vec3 L = c - P;
            float d2 = dot (L, L), area = open * min (len, 2.0 * off + 3.0) * max (1.0, uRoom.z + 0.8 - uRoom.y);
            L *= inversesqrt (d2);
            float nl = clamp (dot (N, L) * 0.8 + 0.2, 0.0, 1.0);
            if (uProbing < 0.5) nl *= mix (1.0, reliefShade (L), 0.8);
            diff += uSkyCol * (nl * max (0.05, -dot (L.xy, n)) * area / (PI * d2 + area)) * 0.55;
        }
        if (abs (N.z) < 0.7 || own >= 0) corner *= (0.66 + 0.34 * smoothstep (-0.05, 1.1, P.z)) * (0.72 + 0.28 * smoothstep (-0.05, 1.4, uRoom.x - P.z));
        diff += uSkyCol * uRoom.w * (0.5 + 0.5 * N.z) * 0.9;
    }
    else diff += uSkyCol * (0.10 + 0.08 * N.z);
    float occ = cav * corner;
    // what the room gives back: every other surface's light, from the probe
    vec3 around = probe (N, uProbeLod - 1.2);
    diff += around * corner;
    diff += mix (vec3 (0.03, 0.028, 0.025), vec3 (0.0009, 0.0010, 0.0013), uAir.w);
    vec3 R = reflect (-V, N);
    vec3 env = uProbing > 0.5 ? around : mirrored (P, R, rough);
    if (uFloorOn > 0.5 && slot == 1 && uProbing < 0.5 && uMirror < 0.5)
    {
        // the pipes' mirror image in the floor, the rougher the more it spreads
        vec2 at = gl_FragCoord.xy / uView + (N.xy - Ng.xy) * 0.06;
        vec4 f = textureLod (uFloor, at, clamp (rough * 7.0 - 0.6, 0.0, 5.0));
        env = mix (env, f.rgb / max (f.a, 1.0e-3), clamp (f.a, 0.0, 1.0));
    }
    spec += env * envBrdf (F0, rough, nv) * mix (1.0, occ, 0.6);
    vec3 c = alb * diff * occ + spec * (isReveal ? 0.0 : 1.0) + emit;
    if (isGlass) c = emit + env * envBrdf (vec3 (0.04), 0.05, nv) * (uProbing > 0.5 ? 0.0 : 0.6);
    // a sounding pipe glows, as metal does that is lit from within: strongest at its mouth
    if (vMat.z > 0.0 && kind != 16)
    {
        float at = kind == 10 ? 0.35 + 1.6 * exp (-pow ((vUV.y - 0.2) * 7.0, 2.0)) : 0.7;
        c += vec3 (1.0, 0.66, 0.34) * (vMat.z * at * mix (0.9, 0.35, uAir.w) * (uProbing > 0.5 ? 1.0 : uGlow));
    }
    for (int i = 0; i < 4; ++i)
        if (uRipS[i] > 0.0)
        {
            float rr = distance (P, uRip[i].xyz), front = 0.2 + 3.0 * uRip[i].w, wd = 0.12 + 0.25 * uRip[i].w;
            float q = (rr - front) / wd, fade = (1.0 - uRip[i].w) * (1.0 - uRip[i].w);
            c *= 1.0 + 0.5 * uAir.z * uRipS[i] * fade * exp (-q * q) * cos ((rr - front) * 18.0);
        }
    if (any (isnan (c)) || any (isinf (c))) c = vec3 (0.0);
    colour = vec4 (min (c, vec3 (60.0)), 1.0);
}
)";

// the sky behind an open Saal
static const char* const kSkyFragment = R"(#version 150
in vec2 vQ;
uniform vec3 uR, uU, uF, uSun, uSunCol, uSkyCol;
uniform vec2 uProj;
out vec4 colour;
void main()
{
    vec3 d = normalize (uF + uR * (vQ.x / uProj.x) + uU * (vQ.y / uProj.y));
    float h = clamp (d.z, 0.0, 1.0);
    vec3 c = uSkyCol * mix (vec3 (1.25, 1.2, 1.12), vec3 (0.62, 0.8, 1.15), pow (h, 0.55));
    if (d.z < 0.0) c = mix (c, uSkyCol * vec3 (0.32, 0.33, 0.28), smoothstep (0.0, 0.12, -d.z));
    float s = max (0.0, dot (d, uSun));
    colour = vec4 (min (c + uSunCol * (0.35 * pow (s, 24.0) + 6.0 * smoothstep (0.9993, 0.9997, s)), vec3 (60.0)), 1.0);
}
)";

// ---------------------------------------------------------------------------
// a pass over the whole picture (the materials themselves: MaterialMaps.cpp)
// ---------------------------------------------------------------------------
static const char* const kFullVertex = R"(#version 150
out vec2 vQ;
void main()
{
    vec2 p = vec2 (float ((gl_VertexID & 1) * 4 - 1), float ((gl_VertexID & 2) * 2 - 1));
    vQ = p;
    gl_Position = vec4 (p, 0.0, 1.0);
}
)";
// ---------------------------------------------------------------------------
// after the scene, at half its size: how hidden each point is (alpha) and the light the air scatters (rgb)
// ---------------------------------------------------------------------------
static const char* const kAirFragment = R"(
in vec2 vQ;
uniform sampler2D uDepth;
uniform vec3 uEye, uR, uU, uF;
uniform vec2 uProj, uSize;
uniform vec4 uHaze;         // density, how strong the shafts are, frame, the light is off
uniform vec4 uLamp[24];
uniform vec4 uLampC[24];
uniform int uLampN;
out vec4 colour;
float viewZ (vec2 uv) { float d = textureLod (uDepth, uv, 0.0).r; return 0.06 / max (1.0e-5, 1.0 - d); }
vec3 viewAt (vec2 uv) { float z = viewZ (uv); return vec3 ((uv * 2.0 - 1.0) / uProj * z, z); }
void main()
{
    vec2 uv = vQ * 0.5 + 0.5;
    vec3 p = viewAt (uv);
    float dith = fract (52.9829189 * fract (dot (floor (gl_FragCoord.xy), vec2 (0.06711056, 0.00583715))));
    float ao = 1.0;
    if (p.z < 120.0)
    {
        vec2 e = 1.0 / uSize;
        vec3 l = viewAt (uv - vec2 (e.x, 0.0)), r = viewAt (uv + vec2 (e.x, 0.0)), b = viewAt (uv - vec2 (0.0, e.y)), t = viewAt (uv + vec2 (0.0, e.y));
        vec3 dx = abs (l.z - p.z) < abs (r.z - p.z) ? p - l : r - p, dy = abs (b.z - p.z) < abs (t.z - p.z) ? p - b : t - p;
        vec3 n = normalize (cross (dy, dx));
        if (n.z > 0.0) n = -n;
        const float R = 0.55;
        vec2 rad = min (vec2 (0.12), 0.5 * uProj * R / p.z);
        float sum = 0.0;
        for (int i = 0; i < 10; ++i)
        {
            float a = (float (i) + dith) * 2.39996323, q = sqrt ((float (i) + 0.5) / 10.0);
            vec3 s = viewAt (uv + vec2 (cos (a), sin (a)) * rad * q) - p;
            float d2 = dot (s, s);
            sum += max (0.0, dot (s, n) * inversesqrt (d2 + 1.0e-4) - 0.12) * smoothstep (R * R * 1.4, 0.0, d2);
        }
        ao = clamp (1.0 - sum * 0.26, 0.0, 1.0);
    }
    // the air: every step along the ray, is it in the sun?
    vec3 d = uF + uR * ((uv.x * 2.0 - 1.0) / uProj.x) + uU * ((uv.y * 2.0 - 1.0) / uProj.y);
    float dl = length (d), far = min (p.z * dl, 40.0);
    d /= dl;
    vec3 air = vec3 (0.0);
    const int N = 24;
    float mu = max (0.0, dot (d, uSun)), phase = 0.35 + 1.4 * pow (mu, 6.0);
    float dt = far / float (N);
    for (int i = 0; i < N; ++i)
    {
        float s = (float (i) + dith) * dt;
        float T = exp (-uHaze.x * s);
        vec3 q = uEye + d * s;
        if (uHaze.y > 0.0) air += uSunCol * (sunAt (q, 0.0) * phase * T * uHaze.y);
        for (int k = 0; k < min (uLampN, 6); ++k)
        {
            vec3 L = uLamp[k].xyz - q;
            air += uLampC[k].rgb * (uLamp[k].w * 0.6 * T / (0.5 + dot (L, L) * (1.0 + uLampC[k].w)));
        }
    }
    air *= uHaze.x * dt;
    colour = vec4 (min (air, vec3 (30.0)), ao);
}
)";
// evened out over the dither's 4 x 4 pixels, not across edges
static const char* const kSmoothFragment = R"(#version 150
in vec2 vQ;
uniform sampler2D uImg, uDepth;
uniform vec2 uSize;
uniform float uStep;        // the second time over: twice as far apart
out vec4 colour;
float viewZ (vec2 uv) { float d = textureLod (uDepth, uv, 0.0).r; return 0.06 / max (1.0e-5, 1.0 - d); }
void main()
{
    vec2 uv = vQ * 0.5 + 0.5, e = uStep / uSize;
    float z = viewZ (uv), ws = 0.0;
    vec4 s = vec4 (0.0);
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
        {
            // (whole pixels: between two of them would lie a bit of pipe and a bit of wall)
            vec2 q = uv + vec2 (float (x), float (y)) * e;
            float w = (exp (-abs (viewZ (q) - z) * 18.0 / z) + 1.0e-4) * (abs (x) == 2 ? 0.5 : 1.0) * (abs (y) == 2 ? 0.5 : 1.0);
            s += w * textureLod (uImg, q, 0.0); ws += w;
        }
    colour = s / ws;
}
)";
static const char* const kDownFragment = R"(#version 150
in vec2 vQ;
uniform sampler2D uImg;
uniform vec2 uSize;         // of the picture read
uniform float uMode;        // 1 = the first step (single bright pixels held back), 2 = the brightness for the exposure
out vec4 colour;
void main()
{
    vec2 uv = vQ * 0.5 + 0.5, e = 1.0 / uSize;
    vec3 s = vec3 (0.0); float ws = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        vec3 c = textureLod (uImg, uv + vec2 (float (i & 1) * 2.0 - 1.0, float (i >> 1) * 2.0 - 1.0) * e, 0.0).rgb;
        float w = uMode > 0.5 ? 1.0 / (1.0 + max (c.r, max (c.g, c.b))) : 1.0;
        s += c * w; ws += w;
    }
    s /= ws;
    if (uMode > 1.5) s = vec3 (log2 (max (1.0e-4, dot (s, vec3 (0.2126, 0.7152, 0.0722)))));
    colour = vec4 (s, 1.0);
}
)";
static const char* const kUpFragment = R"(#version 150
in vec2 vQ;
uniform sampler2D uImg;
uniform vec2 uSize;
out vec4 colour;
void main()
{
    vec2 uv = vQ * 0.5 + 0.5, e = 1.0 / uSize;
    vec3 s = 4.0 * textureLod (uImg, uv, 0.0).rgb;
    s += 2.0 * (textureLod (uImg, uv + vec2 (e.x, 0), 0.0).rgb + textureLod (uImg, uv - vec2 (e.x, 0), 0.0).rgb + textureLod (uImg, uv + vec2 (0, e.y), 0.0).rgb + textureLod (uImg, uv - vec2 (0, e.y), 0.0).rgb);
    s += textureLod (uImg, uv + e, 0.0).rgb + textureLod (uImg, uv - e, 0.0).rgb + textureLod (uImg, uv + vec2 (e.x, -e.y), 0.0).rgb + textureLod (uImg, uv + vec2 (-e.x, e.y), 0.0).rgb;
    colour = vec4 (s / 16.0, 1.0);
}
)";
// the light becomes a picture: exposure, the film's curve, vignette, a little grain; how far out of focus in alpha
static const char* const kFilmFragment = R"(#version 150
in vec2 vQ;
uniform sampler2D uImg, uAirT, uBloom, uLum, uDepth;
uniform vec4 uHaze;
uniform vec4 uFocus;        // 1 / the sharp distance, amount, the widest blur (pixels), "Bild unscharf"
uniform vec2 uProj, uSize;
uniform float uEv;          // a fixed exposure (0 = as the eye adapts)
out vec4 colour;
float hash21 (vec2 p) { vec3 q = fract (vec3 (p.xyx) * 0.1031); q += dot (q, q.yzx + 33.33); return fract ((q.x + q.y) * q.z); }
vec3 film (vec3 c)
{
    // (ACES as Stephen Hill fitted it)
    c = mat3 (0.59719, 0.07600, 0.02840, 0.35458, 0.90834, 0.13383, 0.04823, 0.01566, 0.83777) * c;
    vec3 a = c * (c + 0.0245786) - 0.000090537, b = c * (0.983729 * c + 0.4329510) + 0.238081;
    c = a / b;
    return clamp (mat3 (1.60475, -0.10208, -0.00327, -0.53108, 1.10813, -0.07276, -0.07367, -0.00605, 1.07602) * c, 0.0, 1.0);
}
void main()
{
    vec2 uv = vQ * 0.5 + 0.5;
    vec3 c = textureLod (uImg, uv, 0.0).rgb;
    float z = 0.06 / max (1.0e-5, 1.0 - textureLod (uDepth, uv, 0.0).r);
    // the air is worked out at half the size: of its four nearest points those count that lie as far away as this pixel
    vec4 air = vec4 (0.0);
    {
        ivec2 n = textureSize (uAirT, 0);
        vec2 q = uv * vec2 (n) - 0.5, b = floor (q), t = q - b;
        float ws = 0.0;
        for (int i = 0; i < 4; ++i)
        {
            vec2 o = vec2 (float (i & 1), float (i >> 1));
            ivec2 k = clamp (ivec2 (b + o), ivec2 (0), n - 1);
            float zi = 0.06 / max (1.0e-5, 1.0 - textureLod (uDepth, (vec2 (k) + 0.5) / vec2 (n), 0.0).r);
            float w = (mix (1.0 - t.x, t.x, o.x) * mix (1.0 - t.y, t.y, o.y) + 1.0e-3) * (exp (-abs (zi - z) * 18.0 / z) + 1.0e-4);
            air += w * texelFetch (uAirT, k, 0); ws += w;
        }
        air /= ws;
    }
    float dist = min (z * length (vec3 (vQ / uProj, 1.0)), 60.0);
    float bright = dot (c, vec3 (0.3333));
    c *= mix (air.a, 1.0, smoothstep (2.0, 8.0, bright));       // (light itself lies in no shadow)
    c = c * exp (-uHaze.x * dist) + air.rgb;
    c = mix (c, textureLod (uBloom, uv, 0.0).rgb, 0.055);
    // the exposure: towards a middle grey, but a dark Saal stays dark and a bright one bright
    float lum = textureLod (uLum, vec2 (0.5), 12.0).r;
    float key = mix (0.17, 0.085, uHaze.w);
    float ev = key / max (0.02, exp2 (lum * 0.8 - 0.35));
    c *= uEv > 0.0 ? uEv : clamp (ev, 0.12, mix (2.2, 4.0, uHaze.w));
    c *= 1.0 - 0.30 * dot (vQ, vQ) * 0.5;
    c = film (c * 1.75);
    c = mix (c * 12.92, 1.055 * pow (max (c, vec3 (1.0e-5)), vec3 (1.0 / 2.4)) - 0.055, step (0.0031308, c));
    float g = hash21 (gl_FragCoord.xy + uHaze.z * vec2 (17.0, 31.0)) - 0.5;
    c += g * (0.012 + 0.018 * (1.0 - dot (c, vec3 (0.3333))));
    float coc = uFocus.y > 0.0 ? clamp (uFocus.y * 0.03 * uProj.x * uSize.x * abs (1.0 / z - uFocus.x) / uFocus.z, 0.0, 1.0) : 0.0;
    colour = vec4 (clamp (c, 0.0, 1.0), max (coc, uFocus.w));
}
)";
static const char* const kLensFragment = R"(#version 150
in vec2 vQ;
uniform sampler2D uImg;
uniform vec2 uSize;
uniform float uMaxR;
out vec4 colour;
void main()
{
    vec2 uv = vQ * 0.5 + 0.5, e = 1.0 / uSize;
    vec4 c0 = textureLod (uImg, uv, 0.0);
    float r = c0.a * uMaxR;
    if (r < 0.5) { colour = vec4 (c0.rgb, 1.0); return; }
    vec3 s = c0.rgb * c0.rgb; float ws = 1.0;
    for (int i = 0; i < 28; ++i)
    {
        float a = float (i) * 2.39996323, q = sqrt ((float (i) + 0.5) / 28.0) * r;
        vec4 t = textureLod (uImg, uv + vec2 (cos (a), sin (a)) * q * e, 0.0);
        float w = t.a * uMaxR >= q * 0.6 ? 1.0 : 0.15;
        s += w * t.rgb * t.rgb; ws += w;
    }
    colour = vec4 (sqrt (s / ws), 1.0);
}
)";
