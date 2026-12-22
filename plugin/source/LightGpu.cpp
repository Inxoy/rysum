#include "LightGpu.h"
#include <juce_opengl/juce_opengl.h>

namespace rysum
{
using namespace juce::gl;

namespace
{
const char* const kBeamVertex = R"(#version 150
in vec4 aA;
out vec2 vQ;
void main() { vQ = aA.xy; gl_Position = vec4 (aA.xy, 0.0, 1.0); }
)";
// (the same formulas as beamLight in Walk3D.cpp)
const char* const kBeamFragment = R"(#version 150
in vec2 vQ;
uniform sampler2D uDepth;        // 1 / depth (0 = nothing there)
uniform vec4 uBeam[36];          // from xyz, how long; along xyz, how wide; colour, its own number (negative: it starts softly)
uniform int uN;
uniform vec2 uTan;
uniform float uClock;
uniform int uPass;               // 0 = the light in the air, 1 = where it falls on something
out vec4 colour;
void main()
{
    float iz = texture (uDepth, vec2 (vQ.x * 0.5 + 0.5, 0.5 - vQ.y * 0.5)).r;
    float z = iz > 0.0 ? 1.0 / iz : 80.0;
    vec3 d = vec3 (vQ * uTan, 1.0), sum = vec3 (0.0);
    float dl = length (d);
    for (int i = 0; i < uN; ++i)
    {
        vec4 A = uBeam[3 * i], U = uBeam[3 * i + 1], C = uBeam[3 * i + 2];
        vec3 a = A.xyz, u = U.xyz;
        if (uPass == 1)
        {
            if (iz <= 0.0) continue;
            vec3 w = d * z - a;
            float s = dot (w, u);
            vec3 r = w - u * s;
            float sg = U.w * (0.75 + 0.5 * clamp (s / A.w, 0.0, 1.0));
            float on = smoothstep (0.0, 0.6, s) * smoothstep (A.w + 0.6, A.w, s);
            sum += C.rgb * (on * exp (-dot (r, r) / (sg * sg)));
            continue;
        }
        float du = dot (d, u), au = dot (a, u);
        vec3 dp = d - u * du, ap = a - u * au;
        float q = dot (dp, dp) + 1.0e-6, tc = dot (dp, ap) / q;
        float s0 = clamp (tc, 0.0, z) * du - au;
        float sg = U.w * (0.75 + 0.5 * clamp (s0 / A.w, 0.0, 1.0));
        vec3 m = dp * tc - ap;
        float near2 = dot (m, m) / (sg * sg);
        if (near2 > 7.0) continue;
        // only between the beam's two ends
        float t0 = 0.0, t1 = z;
        if (abs (du) > 1.0e-4)
        {
            float e0 = au / du, e1 = (au + A.w) / du;
            t0 = max (t0, min (e0, e1)); t1 = min (t1, max (e0, e1));
        }
        else if (-au < 0.0 || -au > A.w) continue;
        if (t1 <= t0) continue;
        float k = sqrt (q) / sg;
        float part = 0.5 * (tanh (1.2 * k * (t1 - tc)) - tanh (1.2 * k * (t0 - tc)));
        float amount = exp (-near2) * part * dl / sqrt (q);
        amount = amount / (1.0 + 0.45 * amount);
        amount *= C.w < 0.0 ? smoothstep (0.0, 0.7, s0) * (1.0 - 0.75 * clamp (s0 / A.w, 0.0, 1.0)) : 1.0;
        float side = dot (normalize (cross (d, u)), -a) / sg, n = abs (C.w);
        amount *= 0.84 + 0.10 * sin (side * 5.0 + n * 2.4 + 0.11 * uClock) + 0.06 * sin (side * 11.0 - n * 1.7 - 0.07 * uClock);
        amount *= 0.8 + 0.7 * pow (max (0.0, -du / dl), 4.0);
        sum += C.rgb * amount;
    }
    colour = uPass == 1 ? vec4 (min (1.4 * sum, vec3 (1.0)), 1.0) : vec4 (1.0 - exp (-0.42 * sum), 1.0);
}
)";
const char* const kStripVertex = R"(#version 150
in vec4 aA;                      // x, y, 1 / depth, across (-1 .. 1)
in vec4 aB;                      // colour
out vec2 vAt;
out vec2 vD;
out vec4 vCol;
void main() { vAt = aA.xy; vD = aA.zw; vCol = aB; gl_Position = vec4 (aA.xy, 0.0, 1.0); }
)";
const char* const kStripFragment = R"(#version 150
in vec2 vAt;
in vec2 vD;
in vec4 vCol;
uniform sampler2D uDepth;
out vec4 colour;
void main()
{
    float iz = texture (uDepth, vec2 (vAt.x * 0.5 + 0.5, 0.5 - vAt.y * 0.5)).r, d = 1.0 / max (1.0e-4, vD.x);
    float seen = iz > 0.0 ? smoothstep (-0.12, 0.10, 1.0 / iz - d) : 1.0;
    float e = max (0.0, 1.0 - vD.y * vD.y);
    float a = vCol.a * seen * (0.30 * e * e + 0.70 * exp (-14.0 * vD.y * vD.y) * e);
    colour = vec4 (vCol.rgb * a, 1.0);
}
)";

GLuint build (const char* v, const char* f)
{
    const GLuint id = glCreateProgram();
    bool good = true;
    for (int i = 0; i < 2; ++i)
    {
        const GLuint s = glCreateShader (i == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        const char* src = i == 0 ? v : f;
        glShaderSource (s, 1, &src, nullptr);
        glCompileShader (s);
        GLint okNow = 0;
        glGetShaderiv (s, GL_COMPILE_STATUS, &okNow);
        if (okNow == 0)
        {
            char log[512] {};
            glGetShaderInfoLog (s, 500, nullptr, log);
            DBG (log);
            good = false;
        }
        glAttachShader (id, s);
        glDeleteShader (s);
    }
    glBindAttribLocation (id, 0, "aA");
    glBindAttribLocation (id, 1, "aB");
    glLinkProgram (id);
    GLint okNow = 0;
    glGetProgramiv (id, GL_LINK_STATUS, &okNow);
    if (good && okNow != 0) return id;
    glDeleteProgram (id);
    return 0;
}
} // namespace

LightGpu::~LightGpu() = default;          // (release() belongs to the context's thread)

bool LightGpu::create()
{
    release();
    beamId = build (kBeamVertex, kBeamFragment);
    stripId = build (kStripVertex, kStripFragment);
    if (beamId == 0 || stripId == 0) { release(); return false; }
    uBeams = glGetUniformLocation (beamId, "uBeam"); uBeamN = glGetUniformLocation (beamId, "uN");
    uTan = glGetUniformLocation (beamId, "uTan"); uClock = glGetUniformLocation (beamId, "uClock");
    uPass = glGetUniformLocation (beamId, "uPass"); uDepthB = glGetUniformLocation (beamId, "uDepth");
    uDepthS = glGetUniformLocation (stripId, "uDepth");
    glGenVertexArrays (1, &vao);
    glGenBuffers (1, &vbo);
    glGenTextures (1, &depthTex);
    return true;
}

void LightGpu::release()
{
    if (beamId != 0) glDeleteProgram (beamId);
    if (stripId != 0) glDeleteProgram (stripId);
    if (vbo != 0) glDeleteBuffers (1, &vbo);
    if (vao != 0) glDeleteVertexArrays (1, &vao);
    if (depthTex != 0) glDeleteTextures (1, &depthTex);
    beamId = stripId = vao = vbo = depthTex = 0;
    depthW = depthH = 0;
}

void LightGpu::draw (const LightFrame& f)
{
    if (vao == 0 || f.empty() || f.depth.size() != (size_t) (f.w * f.h) || f.w < 2) return;
    glActiveTexture (GL_TEXTURE0);
    glBindTexture (GL_TEXTURE_2D, depthTex);
    glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
    if (depthW != f.w || depthH != f.h)
    {
        glTexImage2D (GL_TEXTURE_2D, 0, GL_R32F, f.w, f.h, 0, GL_RED, GL_FLOAT, f.depth.data());
        for (auto p : { GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER }) glTexParameteri (GL_TEXTURE_2D, p, (GLint) GL_LINEAR);
        for (auto p : { GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T }) glTexParameteri (GL_TEXTURE_2D, p, (GLint) GL_CLAMP_TO_EDGE);
        depthW = f.w; depthH = f.h;
    }
    else glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, f.w, f.h, GL_RED, GL_FLOAT, f.depth.data());
    glDisable (GL_DEPTH_TEST);
    glDepthMask (GL_FALSE);
    glEnable (GL_BLEND);
    glBindVertexArray (vao);
    glBindBuffer (GL_ARRAY_BUFFER, vbo);
    glEnableVertexAttribArray (0);
    if (! f.beams.empty())
    {
        glUseProgram (beamId);
        glUniform1i (uDepthB, 0);
        const int n = juce::jmin (LightFrame::kMaxBeams, (int) f.beams.size() / 12);
        glUniform4fv (uBeams, 3 * n, f.beams.data());
        glUniform1i (uBeamN, n);
        glUniform2f (uTan, f.tanX, f.tanY);
        glUniform1f (uClock, f.clock);
        static const float quad[] { -1, -1, 0, 0, 3, -1, 0, 0, -1, 3, 0, 0 };
        glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) sizeof (quad), quad, GL_STREAM_DRAW);
        glDisableVertexAttribArray (1);
        glVertexAttribPointer (0, 4, GL_FLOAT, GL_FALSE, (GLsizei) (4 * sizeof (float)), (const void*) 0);
        // what it falls on gets brighter (its own pattern stays), then the light in the air is added
        glBlendFunc (GL_DST_COLOR, GL_ONE);
        glUniform1i (uPass, 1);
        glDrawArrays (GL_TRIANGLES, 0, 3);
        glBlendFunc (GL_ONE, GL_ONE);
        glUniform1i (uPass, 0);
        glDrawArrays (GL_TRIANGLES, 0, 3);
    }
    if (! f.strip.empty())
    {
        glUseProgram (stripId);
        glUniform1i (uDepthS, 0);
        glBlendFunc (GL_ONE, GL_ONE);
        glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (f.strip.size() * sizeof (float)), f.strip.data(), GL_STREAM_DRAW);
        glEnableVertexAttribArray (1);
        glVertexAttribPointer (0, 4, GL_FLOAT, GL_FALSE, (GLsizei) (8 * sizeof (float)), (const void*) 0);
        glVertexAttribPointer (1, 4, GL_FLOAT, GL_FALSE, (GLsizei) (8 * sizeof (float)), (const void*) (4 * sizeof (float)));
        glDrawArrays (GL_TRIANGLES, 0, (GLsizei) (f.strip.size() / 8));
        glDisableVertexAttribArray (1);
    }
    glDisable (GL_BLEND);
    glDepthMask (GL_TRUE);
    glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindTexture (GL_TEXTURE_2D, 0);
    glBindVertexArray (0);
    glUseProgram (0);
}
} // namespace rysum
