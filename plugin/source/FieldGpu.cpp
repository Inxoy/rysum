#include "FieldGpu.h"

namespace rysum
{
using namespace juce::gl;

namespace
{
// the new light: points and soft discs, in pixels of the picture (y downwards)
const char* const kLightVertex = R"(#version 150
in vec2 aPos;
in vec2 aUv;
in vec3 aCol;
uniform vec2 uSize;
out vec2 vUv;
out vec3 vCol;
void main()
{
    gl_Position = vec4 ((aPos.x + 0.5) / uSize.x * 2.0 - 1.0, 1.0 - (aPos.y + 0.5) / uSize.y * 2.0, 0.0, 1.0);
    vUv = aUv; vCol = aCol;
}
)";
const char* const kLightFragment = R"(#version 150
in vec2 vUv;
in vec3 vCol;
uniform int uDisc;
out vec4 colour;
void main()
{
    if (uDisc == 0) { colour = vec4 (vCol, 1.0); return; }
    float d2 = dot (vUv, vUv);
    if (d2 >= 1.0) discard;
    float w = (1.0 - d2) * (1.0 - d2);
    colour = vec4 (vCol * w, 1.0);
}
)";
// a pass over the whole picture
const char* const kQuadVertex = R"(#version 150
in vec2 aPos;
out vec2 vUv;
void main() { gl_Position = vec4 (aPos, 0.0, 1.0); vUv = aPos * 0.5 + 0.5; }
)";
// the last picture falls back into this one: a little zoomed and turned, drifting up, fading (as FieldView::frame)
const char* const kFallFragment = R"(#version 150
uniform sampler2D uPrev;
uniform vec2 uSize;
uniform vec4 uFall;      // decay, zoom, turn, rise
out vec4 colour;
void main()
{
    float x = gl_FragCoord.x - 0.5, y = uSize.y - 0.5 - gl_FragCoord.y;
    vec2 c = 0.5 * uSize;
    float dx = (x - c.x) / uFall.y, dy = (y - c.y) / uFall.y;
    float cr = cos (uFall.z), sr = sin (uFall.z);
    float sx = c.x + cr * dx + sr * dy, sy = c.y - sr * dx + cr * dy + uFall.w;
    if (sx < 0.0 || sy < 0.0 || sx >= uSize.x - 1.0 || sy >= uSize.y - 1.0) { colour = vec4 (0.0); return; }
    vec2 uv = vec2 ((sx + 0.5) / uSize.x, (uSize.y - 0.5 - sy) / uSize.y);
    colour = vec4 (uFall.x * texture (uPrev, uv).rgb, 1.0);
}
)";
// onto the screen: tone, colour fringes towards the edges, grain (per pixel of the small picture), dark edges
const char* const kShowFragment = R"(#version 150
in vec2 vUv;
uniform sampler2D uImg;
uniform vec2 uSize;
uniform vec3 uFinish;    // fringe, grain, seed
out vec4 colour;
// (the processor's hash: integers, so it is the same on every card)
float hash (vec2 p)
{
    uvec2 q = uvec2 (ivec2 (p) + ivec2 (4096));
    uint h = (q.x * 73856093u) ^ (q.y * 19349663u) ^ (uint (uFinish.z) * 2654435761u);
    h ^= h >> 13u; h *= 0x5bd1e995u; h ^= h >> 15u;
    return float (h & 0xffffu) / 65535.0 * 2.0 - 1.0;
}
void main()
{
    float px = vUv.x * uSize.x - 0.5, py = (1.0 - vUv.y) * uSize.y - 0.5;
    vec2 c = 0.5 * uSize;
    float nx = (px - c.x) / c.x, ny = (py - c.y) / c.y;
    float off = floor (uFinish.x * nx * (0.4 + 0.6 * (nx * nx + ny * ny)) + 0.5);
    vec2 at = vec2 (px + 0.5, uSize.y - 0.5 - py);
    vec3 v = vec3 (texture (uImg, vec2 (at.x + off, at.y) / uSize).r,
                   texture (uImg, at / uSize).g,
                   texture (uImg, vec2 (at.x - off, at.y) / uSize).b);
    // (the grain belongs to the small picture's pixels, softened between them as the processor's picture is when scaled up)
    vec2 g = vec2 (px, py), gi = floor (g), gf = g - gi;
    float n = mix (mix (hash (gi), hash (gi + vec2 (1.0, 0.0)), gf.x), mix (hash (gi + vec2 (0.0, 1.0)), hash (gi + vec2 (1.0, 1.0)), gf.x), gf.y);
    float vig = 1.0 - 0.6 * (nx * nx * 0.7 + ny * ny);
    vec3 o = 1.0 - exp (-1.5 * v);
    o = o * vig + uFinish.y * n * (0.35 + 0.65 * o) + 0.012;
    colour = vec4 (clamp (o, 0.0, 1.0), 1.0);
}
)";

std::unique_ptr<juce::OpenGLShaderProgram> makeProgram (juce::OpenGLContext& ctx, const char* vs, const char* fs,
                                                        std::initializer_list<const char*> attribs, juce::String& error)
{
    auto p = std::make_unique<juce::OpenGLShaderProgram> (ctx);
    if (! (p->addVertexShader (vs) && p->addFragmentShader (fs))) { error = p->getLastError(); return nullptr; }
    GLuint i = 0;
    for (auto* a : attribs) glBindAttribLocation (p->getProgramID(), i++, a);
    if (! p->link()) { error = p->getLastError(); return nullptr; }
    return p;
}
} // namespace

void FieldGpuFrame::addDisc (float x, float y, float rad, float r, float g, float b)
{
    const float q[6][2] { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { -1, 1 } };
    for (auto& k : q)
        discs.insert (discs.end(), { x + k[0] * rad, y + k[1] * rad, k[0], k[1], r, g, b });
}

FieldGpu::FieldGpu()
{
    context.setOpenGLVersionRequired (juce::OpenGLContext::openGL3_2);
    context.setRenderer (this);
    context.setComponentPaintingEnabled (true);
    context.setContinuousRepainting (false);
}

FieldGpu::~FieldGpu() { detach(); }

void FieldGpu::attachTo (juce::Component& c)
{
    if (! context.isAttached()) context.attachTo (c);
}

void FieldGpu::detach()
{
    if (context.isAttached()) context.detach();
    ready = false;
}

juce::String FieldGpu::failure() const { const juce::ScopedLock l (lock); return failText; }
juce::String FieldGpu::cardName() const { const juce::ScopedLock l (lock); return card; }

void FieldGpu::submit (FieldGpuFrame& f)
{
    {
        const juce::ScopedLock l (lock);
        std::swap (pending, f);
        havePending = true;
    }
    context.triggerRepaint();
}

void FieldGpu::newOpenGLContextCreated()
{
    juce::String err;
    light = makeProgram (context, kLightVertex, kLightFragment, { "aPos", "aUv", "aCol" }, err);
    if (light != nullptr) fall = makeProgram (context, kQuadVertex, kFallFragment, { "aPos" }, err);
    if (fall != nullptr) show = makeProgram (context, kQuadVertex, kShowFragment, { "aPos" }, err);
    if (light == nullptr || fall == nullptr || show == nullptr)
    {
        light.reset(); fall.reset(); show.reset();
        const juce::ScopedLock l (lock);
        failText = "Shader: " + err;
        failed = true;
        return;
    }
    glGenVertexArrays (1, &vao);
    glGenBuffers (1, &vbo);
    {
        const juce::ScopedLock l (lock);
        const auto* name = (const char*) glGetString (GL_RENDERER);
        card = name != nullptr ? juce::String::fromUTF8 (name) : juce::String();
    }
    ready = true;
}

void FieldGpu::openGLContextClosing()
{
    ready = false;
    if (vbo != 0) glDeleteBuffers (1, &vbo);
    if (vao != 0) glDeleteVertexArrays (1, &vao);
    vbo = vao = 0;
    for (int i = 0; i < 2; ++i)
    {
        if (tex[i] != 0) glDeleteTextures (1, &tex[i]);
        if (fbo[i] != 0) glDeleteFramebuffers (1, &fbo[i]);
        tex[i] = fbo[i] = 0;
    }
    picW = picH = 0;
    haveFrame = false;
    light.reset(); fall.reset(); show.reset();
}

bool FieldGpu::ensurePictures (int w, int h)
{
    if (fbo[0] != 0 && picW == w && picH == h) return true;
    GLint prev = 0;
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &prev);
    bool ok = true;
    for (int i = 0; i < 2; ++i)
    {
        if (fbo[i] == 0) glGenFramebuffers (1, &fbo[i]);
        if (tex[i] == 0) glGenTextures (1, &tex[i]);
        glBindTexture (GL_TEXTURE_2D, tex[i]);
        glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer (GL_FRAMEBUFFER, fbo[i]);
        glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[i], 0);
        ok = ok && glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glViewport (0, 0, w, h);
        glClearColor (0.0f, 0.0f, 0.0f, 1.0f);
        glClear (GL_COLOR_BUFFER_BIT);
    }
    glBindTexture (GL_TEXTURE_2D, 0);
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) prev);
    picW = ok ? w : 0; picH = ok ? h : 0;
    return ok;
}

void FieldGpu::renderOpenGL()
{
    if (light == nullptr || vao == 0) return;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    bool fresh = false;
    {
        const juce::ScopedLock l (lock);
        if (havePending) { std::swap (drawing, pending); havePending = false; fresh = true; }
    }
    GLint vp[4] { 0, 0, 1, 1 }, screen = 0;
    glGetIntegerv (GL_VIEWPORT, vp);
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &screen);
    glDisable (GL_DEPTH_TEST);
    glDisable (GL_CULL_FACE);
    glDisable (GL_SCISSOR_TEST);
    glBindVertexArray (vao);
    glBindBuffer (GL_ARRAY_BUFFER, vbo);
    const float quad[8] { -1, -1, 1, -1, -1, 1, 1, 1 };
    auto drawQuad = [&]
    {
        glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) sizeof (quad), quad, GL_STREAM_DRAW);
        glEnableVertexAttribArray (0);
        glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, (GLsizei) (2 * sizeof (float)), (const void*) 0);
        glDrawArrays (GL_TRIANGLE_STRIP, 0, 4);
    };

    if (fresh && drawing.w > 0 && drawing.h > 0)
    {
        if (! ensurePictures (drawing.w, drawing.h))
        {
            const juce::ScopedLock l (lock);
            failText = "kein Gleitkomma-Bild";
            failed = true;
            return;
        }
        const int dst = 1 - cur;
        glBindFramebuffer (GL_FRAMEBUFFER, fbo[dst]);
        glViewport (0, 0, picW, picH);
        glDisable (GL_BLEND);
        // the last picture, fallen back
        fall->use();
        glActiveTexture (GL_TEXTURE0);
        glBindTexture (GL_TEXTURE_2D, tex[cur]);
        fall->setUniform ("uPrev", 0);
        fall->setUniform ("uSize", (float) picW, (float) picH);
        fall->setUniform ("uFall", drawing.decay, drawing.zoom, drawing.rot, drawing.rise);
        drawQuad();
        glBindTexture (GL_TEXTURE_2D, 0);
        // the new light, added
        glEnable (GL_BLEND);
        glBlendFunc (GL_ONE, GL_ONE);
        light->use();
        light->setUniform ("uSize", (float) picW, (float) picH);
        const auto stride7 = (GLsizei) (7 * sizeof (float)), stride5 = (GLsizei) (5 * sizeof (float));
        if (! drawing.discs.empty())
        {
            light->setUniform ("uDisc", 1);
            glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (drawing.discs.size() * sizeof (float)), drawing.discs.data(), GL_STREAM_DRAW);
            glEnableVertexAttribArray (0); glEnableVertexAttribArray (1); glEnableVertexAttribArray (2);
            glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, stride7, (const void*) 0);
            glVertexAttribPointer (1, 2, GL_FLOAT, GL_FALSE, stride7, (const void*) (2 * sizeof (float)));
            glVertexAttribPointer (2, 3, GL_FLOAT, GL_FALSE, stride7, (const void*) (4 * sizeof (float)));
            glDrawArrays (GL_TRIANGLES, 0, (GLsizei) (drawing.discs.size() / 7));
        }
        if (! drawing.points.empty())
        {
            light->setUniform ("uDisc", 0);
            glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (drawing.points.size() * sizeof (float)), drawing.points.data(), GL_STREAM_DRAW);
            glEnableVertexAttribArray (0); glDisableVertexAttribArray (1); glEnableVertexAttribArray (2);
            glVertexAttrib2f (1, 0.0f, 0.0f);
            glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, stride5, (const void*) 0);
            glVertexAttribPointer (2, 3, GL_FLOAT, GL_FALSE, stride5, (const void*) (2 * sizeof (float)));
            glDrawArrays (GL_POINTS, 0, (GLsizei) (drawing.points.size() / 5));
        }
        glDisableVertexAttribArray (1);
        glDisableVertexAttribArray (2);
        glDisable (GL_BLEND);
        cur = dst;
        haveFrame = true;
    }

    // onto the screen (also without a new frame: the window was painted again)
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) screen);
    glViewport (vp[0], vp[1], vp[2], vp[3]);
    glDisable (GL_BLEND);
    if (! haveFrame)
    {
        glClearColor (0.0f, 0.0f, 0.0f, 1.0f);
        glClear (GL_COLOR_BUFFER_BIT);
    }
    else
    {
        show->use();
        glActiveTexture (GL_TEXTURE0);
        glBindTexture (GL_TEXTURE_2D, tex[cur]);
        show->setUniform ("uImg", 0);
        show->setUniform ("uSize", (float) picW, (float) picH);
        show->setUniform ("uFinish", drawing.fringe, drawing.grain, drawing.seed);
        drawQuad();
        glBindTexture (GL_TEXTURE_2D, 0);
    }
    glDisableVertexAttribArray (0);
    glBindBuffer (GL_ARRAY_BUFFER, 0);
    glBindVertexArray (0);
    glUseProgram (0);
    lastMs = (float) (juce::Time::getMillisecondCounterHiRes() - t0);
    if (fresh)
    {
        ++fpsCount;
        if (t0 - fpsSince > 1000.0)
        {
            fps = (float) (fpsCount * 1000.0 / juce::jmax (1.0, t0 - fpsSince));
            fpsCount = 0;
            fpsSince = t0;
        }
    }
}
} // namespace rysum
