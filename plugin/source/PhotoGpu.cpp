#include "PhotoGpu.h"
#include <juce_opengl/juce_opengl.h>
#include <map>

namespace rysum
{
using namespace juce::gl;

namespace
{
#include "PhotoShaders.inl"

GLuint compileStage (GLenum type, const juce::String& src, juce::String& why)
{
    const GLuint s = glCreateShader (type);
    const char* p = src.toRawUTF8();
    glShaderSource (s, 1, &p, nullptr);
    glCompileShader (s);
    GLint okc = 0;
    glGetShaderiv (s, GL_COMPILE_STATUS, &okc);
    if (okc != 0) return s;
    char log[2048] {};
    glGetShaderInfoLog (s, (GLsizei) sizeof (log) - 1, nullptr, log);
    why = juce::String (log);
    glDeleteShader (s);
    return 0;
}

/** a texture without mip levels, its picture still empty */
GLuint makeTex (GLenum format, int w, int h, GLenum filter = GL_LINEAR)
{
    GLuint t = 0;
    glGenTextures (1, &t);
    glBindTexture (GL_TEXTURE_2D, t);
    const bool depth = format == GL_DEPTH_COMPONENT24;
    glTexImage2D (GL_TEXTURE_2D, 0, (GLint) format, w, h, 0, depth ? GL_DEPTH_COMPONENT : GL_RGBA, depth ? GL_UNSIGNED_INT : GL_FLOAT, nullptr);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint) filter);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint) filter);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}
void bindTex (int unit, GLenum target, GLuint t)
{
    glActiveTexture (GL_TEXTURE0 + (GLenum) unit);
    glBindTexture (target, t);
}
enum Unit { uAlbedoT = 0, uReliefT, uShadowT, uProbeAT, uProbeBT, uFloorT, uImgT, uDepthT, uAirTT, uBloomT, uLumT, kUnits };
} // namespace

struct PhotoGpu::Prog
{
    GLuint id = 0;
    std::map<std::string, GLint> at;
    GLint u (const char* n)
    {
        auto it = at.find (n);
        if (it == at.end()) it = at.emplace (n, glGetUniformLocation (id, n)).first;
        return it->second;
    }
    void f (const char* n, float a) { glUniform1f (u (n), a); }
    void f2 (const char* n, float a, float b) { glUniform2f (u (n), a, b); }
    void f4 (const char* n, float a, float b, float c, float d) { glUniform4f (u (n), a, b, c, d); }
    void v3 (const char* n, V3 v) { glUniform3f (u (n), v.x, v.y, v.z); }
    bool make (const juce::String& vs, const juce::String& fs, const char* name, juce::String& why)
    {
        const GLuint v = compileStage (GL_VERTEX_SHADER, vs, why);
        if (v == 0) { why = juce::String (name) + ": " + why; return false; }
        const GLuint fr = compileStage (GL_FRAGMENT_SHADER, fs, why);
        if (fr == 0) { glDeleteShader (v); why = juce::String (name) + ": " + why; return false; }
        id = glCreateProgram();
        glAttachShader (id, v); glAttachShader (id, fr);
        glBindAttribLocation (id, 0, "aPos"); glBindAttribLocation (id, 1, "aNrm");
        glBindAttribLocation (id, 2, "aUv"); glBindAttribLocation (id, 3, "aMat");
        glBindFragDataLocation (id, 0, juce::String (fs).contains ("oAlbedo") ? "oAlbedo" : "colour");
        if (fs.contains ("oRelief")) glBindFragDataLocation (id, 1, "oRelief");
        glLinkProgram (id);
        glDeleteShader (v); glDeleteShader (fr);
        GLint linked = 0;
        glGetProgramiv (id, GL_LINK_STATUS, &linked);
        if (linked == 0)
        {
            char log[2048] {};
            glGetProgramInfoLog (id, (GLsizei) sizeof (log) - 1, nullptr, log);
            why = juce::String (name) + ": " + juce::String (log);
            glDeleteProgram (id); id = 0;
            return false;
        }
        // (every sampler its own unit for good: two kinds of texture may never share one)
        glUseProgram (id);
        const std::pair<const char*, int> units[] { { "uAlbedo", uAlbedoT }, { "uRelief", uReliefT }, { "uShadow", uShadowT }, { "uProbeA", uProbeAT }, { "uProbeB", uProbeBT },
                                                    { "uFloor", uFloorT }, { "uImg", uImgT }, { "uDepth", uDepthT }, { "uAirT", uAirTT }, { "uBloom", uBloomT }, { "uLum", uLumT } };
        for (auto& k : units) if (const GLint l = glGetUniformLocation (id, k.first); l >= 0) glUniform1i (l, k.second);
        glUseProgram (0);
        return true;
    }
};

struct PhotoGpu::Impl
{
    Prog scene, shadow, sky, bake, air, smooth, down, up, film, lens;
    GLuint emptyVao = 0, vao[2] {}, vbo[2] {};
    std::shared_ptr<const std::vector<float>> have;       // (what vbo[0] holds)
    GLsizei count[2] {};
    GLuint albedo = 0, relief = 0, shadowTex = 0, probe[2] {}, probeDepth = 0;
    GLuint fboShadow = 0, fboProbe = 0, fboTmp = 0, fboMs = 0, fboOne = 0, fboFloor = 0;
    GLsync fence[2] {};
    int fenceAt = 0;
    GLuint msCol = 0, msDepth = 0, col = 0, depth = 0, floorTex = 0, floorDepth = 0, airTex[2] {}, bloom[kBloom] {}, lum = 0, ldr = 0;
    int W = 0, H = 0, outW = 0, outH = 0, samples = 4;
    float shadowM[16] {};
    bool sunOn = false, lumFresh = true;
    // the probe: one is lit by, the other is being drawn, a face a picture; then they change places, gliding over
    int probeNow = 0, probeFace = 0, probeSwaps = 0;
    float probeMix = 1.0f;
    std::shared_ptr<const std::vector<float>> probeOf;
    GLuint query[4] {};
    int qNext = 0, qOld = 0;
    bool haveQuery = false;
};

PhotoGpu::PhotoGpu() : im (std::make_unique<Impl>()) {}
PhotoGpu::~PhotoGpu() = default;            // (release() on the context's thread before)

bool PhotoGpu::create (juce::String& why)
{
    release();
    if (glGenFramebuffers == nullptr || glTexImage3D == nullptr || glFramebufferTextureLayer == nullptr || glRenderbufferStorageMultisample == nullptr)
    {
        why = "OpenGL 3.2 fehlt";
        return false;
    }
    while (glGetError() != GL_NO_ERROR) {}
    auto& I = *im;
    // (for working on them without a build: RYSUM_PHOTO_SHADERS = a folder with common.glsl, scene.glsl, bake.glsl ...,
    //  each instead of the one built in)
    const auto folder = juce::SystemStats::getEnvironmentVariable ("RYSUM_PHOTO_SHADERS", {});
    auto src = [&] (const char* name, const char* builtIn)
    {
        const auto f = folder.isNotEmpty() ? juce::File (folder).getChildFile (juce::String (name) + ".glsl") : juce::File();
        return f.existsAsFile() ? f.loadFileAsString() : juce::String (builtIn);
    };
    const auto common = src ("common", kRoomCommon);
    ok = I.scene.make (kSceneVertex, common + src ("scene", kSceneFragment), "scene", why)
         && I.shadow.make (kSceneVertex, kEmptyFragment, "shadow", why)
         && I.sky.make (kFullVertex, src ("sky", kSkyFragment), "sky", why)
         && I.bake.make (kFullVertex, src ("materials", kBakeFragment), "materials", why)
         && I.air.make (kFullVertex, common + src ("air", kAirFragment), "air", why)
         && I.smooth.make (kFullVertex, src ("smooth", kSmoothFragment), "smooth", why)
         && I.down.make (kFullVertex, src ("down", kDownFragment), "down", why)
         && I.up.make (kFullVertex, src ("up", kUpFragment), "up", why)
         && I.film.make (kFullVertex, src ("film", kFilmFragment), "film", why)
         && I.lens.make (kFullVertex, src ("lens", kLensFragment), "lens", why);
    if (! ok) { release(); return false; }
    glGenVertexArrays (1, &I.emptyVao);
    glGenVertexArrays (2, I.vao);
    glGenBuffers (2, I.vbo);
    for (int i = 0; i < 2; ++i)
    {
        glBindVertexArray (I.vao[i]);
        glBindBuffer (GL_ARRAY_BUFFER, I.vbo[i]);
        const GLsizei st = PhotoFrame::kFloats * (GLsizei) sizeof (float);
        const int n[] { 3, 3, 2, 3 };
        size_t off = 0;
        for (GLuint a = 0; a < 4; ++a)
        {
            glEnableVertexAttribArray (a);
            glVertexAttribPointer (a, n[a], GL_FLOAT, GL_FALSE, st, (const void*) (off * sizeof (float)));
            off += (size_t) n[a];
        }
    }
    glBindVertexArray (0);
    glBindBuffer (GL_ARRAY_BUFFER, 0);
    GLint prev = 0, vp[4] {};
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &prev);
    glGetIntegerv (GL_VIEWPORT, vp);
    for (auto* f : { &I.fboShadow, &I.fboProbe, &I.fboTmp, &I.fboMs, &I.fboOne, &I.fboFloor }) glGenFramebuffers (1, f);
    // the shadow map
    I.shadowTex = makeTex (GL_DEPTH_COMPONENT24, kShadow, kShadow);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glBindFramebuffer (GL_FRAMEBUFFER, I.fboShadow);
    glFramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, I.shadowTex, 0);
    glDrawBuffer (GL_NONE); glReadBuffer (GL_NONE);
    bool good = glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    // the probe
    glGenRenderbuffers (1, &I.probeDepth);
    glBindRenderbuffer (GL_RENDERBUFFER, I.probeDepth);
    glRenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kProbe, kProbe);
    glGenTextures (2, I.probe);
    glBindFramebuffer (GL_FRAMEBUFFER, I.fboProbe);
    glFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, I.probeDepth);
    for (int i = 0; i < 2; ++i)
    {
        glBindTexture (GL_TEXTURE_CUBE_MAP, I.probe[i]);
        for (GLenum f = 0; f < 6; ++f)
            glTexImage2D (GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_RGBA16F, kProbe, kProbe, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri (GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        for (const GLenum c : { (GLenum) GL_TEXTURE_WRAP_S, (GLenum) GL_TEXTURE_WRAP_T, (GLenum) GL_TEXTURE_WRAP_R }) glTexParameteri (GL_TEXTURE_CUBE_MAP, c, GL_CLAMP_TO_EDGE);
        glClearColor (0.0f, 0.0f, 0.0f, 1.0f);
        for (GLenum f = 0; f < 6; ++f)
        {
            glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, I.probe[i], 0);
            good = good && glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
            glClear (GL_COLOR_BUFFER_BIT);
        }
        glGenerateMipmap (GL_TEXTURE_CUBE_MAP);
    }
    // the brightness for the exposure
    I.lum = makeTex (GL_RGBA16F, 64, 64);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    glGenerateMipmap (GL_TEXTURE_2D);
    if (good) bake();
    I.haveQuery = glGenQueries != nullptr && glBeginQuery != nullptr && glGetQueryObjectui64v != nullptr;
    if (I.haveQuery) glGenQueries (4, I.query);
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) prev);
    glViewport (vp[0], vp[1], vp[2], vp[3]);
    glBindTexture (GL_TEXTURE_2D, 0);
    glBindTexture (GL_TEXTURE_CUBE_MAP, 0);
    const GLenum e = glGetError();
    if (! good || e != GL_NO_ERROR)
    {
        why = "OpenGL " + juce::String::toHexString ((int) e) + (good ? "" : ", frame buffer");
        release();
        return false;
    }
    ok = true;
    return true;
}

void PhotoGpu::bake()
{
    auto& I = *im;
    glGetError();
    for (auto* t : { &I.albedo, &I.relief })
    {
        glGenTextures (1, t);
        glBindTexture (GL_TEXTURE_2D_ARRAY, *t);
        glTexImage3D (GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kMatSize, kMatSize, kMatLayers, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri (GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
        // (seen at a flat angle a floor stays sharp; not every card has it, then the error is swallowed)
        glTexParameterf (GL_TEXTURE_2D_ARRAY, (GLenum) 0x84FE, 6.0f);
        glGetError();
    }
    glBindFramebuffer (GL_FRAMEBUFFER, I.fboTmp);
    glViewport (0, 0, kMatSize, kMatSize);
    glDisable (GL_DEPTH_TEST); glDisable (GL_BLEND); glDisable (GL_SCISSOR_TEST);
    glUseProgram (I.bake.id);
    glBindVertexArray (I.emptyVao);
    const GLenum both[] { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
    for (int l = 0; l < kMatLayers; ++l)
    {
        glFramebufferTextureLayer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, I.albedo, 0, l);
        glFramebufferTextureLayer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, I.relief, 0, l);
        glDrawBuffers (2, both);
        glUniform1i (I.bake.u ("uLayer"), l);
        glDrawArrays (GL_TRIANGLES, 0, 3);
    }
    glFramebufferTextureLayer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, 0, 0, 0);
    glDrawBuffers (1, both);
    for (auto t : { I.albedo, I.relief }) { glBindTexture (GL_TEXTURE_2D_ARRAY, t); glGenerateMipmap (GL_TEXTURE_2D_ARRAY); }
    glBindTexture (GL_TEXTURE_2D_ARRAY, 0);
    glBindVertexArray (0);
}

void PhotoGpu::dropTargets()
{
    auto& I = *im;
    for (auto* t : { &I.col, &I.depth, &I.floorTex, &I.airTex[0], &I.airTex[1], &I.ldr }) if (*t != 0) { glDeleteTextures (1, t); *t = 0; }
    for (auto& t : I.bloom) if (t != 0) { glDeleteTextures (1, &t); t = 0; }
    for (auto* r : { &I.msCol, &I.msDepth, &I.floorDepth }) if (*r != 0) { glDeleteRenderbuffers (1, r); *r = 0; }
    I.W = I.H = I.outW = I.outH = 0;
}

void PhotoGpu::release()
{
    auto& I = *im;
    if (glDeleteProgram != nullptr)
    {
        for (auto& f : I.fence) if (f != nullptr) { glDeleteSync (f); f = nullptr; }
        dropTargets();
        for (auto* p : { &I.scene, &I.shadow, &I.sky, &I.bake, &I.air, &I.smooth, &I.down, &I.up, &I.film, &I.lens })
            if (p->id != 0) glDeleteProgram (p->id);
        if (I.emptyVao != 0) glDeleteVertexArrays (1, &I.emptyVao);
        if (I.vao[0] != 0) { glDeleteVertexArrays (2, I.vao); glDeleteBuffers (2, I.vbo); }
        for (auto* t : { &I.albedo, &I.relief, &I.shadowTex, &I.probe[0], &I.probe[1], &I.lum }) if (*t != 0) glDeleteTextures (1, t);
        if (I.probeDepth != 0) glDeleteRenderbuffers (1, &I.probeDepth);
        for (auto* f : { &I.fboShadow, &I.fboProbe, &I.fboTmp, &I.fboMs, &I.fboOne, &I.fboFloor }) if (*f != 0) glDeleteFramebuffers (1, f);
        if (I.query[0] != 0) glDeleteQueries (4, I.query);
    }
    im = std::make_unique<Impl>();
    ok = false;
    ms = 0.0f;
}

bool PhotoGpu::targets (int w, int h)
{
    auto& I = *im;
    const int rw = juce::jmax (16, juce::roundToInt ((float) w * scale())), rh = juce::jmax (16, juce::roundToInt ((float) h * scale()));
    if (I.W == rw && I.H == rh && I.outW == w && I.outH == h) return true;
    dropTargets();
    I.W = rw; I.H = rh; I.outW = w; I.outH = h;
    GLint most = 1;
    glGetIntegerv (GL_MAX_SAMPLES, &most);
    I.samples = juce::jlimit (1, 4, (int) most);
    auto rb = [&] (GLuint& r, GLenum f, int ww, int hh, int s)
    {
        glGenRenderbuffers (1, &r);
        glBindRenderbuffer (GL_RENDERBUFFER, r);
        glRenderbufferStorageMultisample (GL_RENDERBUFFER, s, f, ww, hh);
    };
    // (three small floats a pixel instead of four halves: half the memory to fill four times over)
    rb (I.msCol, GL_R11F_G11F_B10F, rw, rh, I.samples);
    rb (I.msDepth, GL_DEPTH_COMPONENT24, rw, rh, I.samples);
    glBindFramebuffer (GL_FRAMEBUFFER, I.fboMs);
    glFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, I.msCol);
    glFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, I.msDepth);
    bool good = glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    I.col = makeTex (GL_R11F_G11F_B10F, rw, rh);
    I.depth = makeTex (GL_DEPTH_COMPONENT24, rw, rh, GL_NEAREST);
    glBindFramebuffer (GL_FRAMEBUFFER, I.fboOne);
    glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, I.col, 0);
    glFramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, I.depth, 0);
    good = good && glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    // the floor's mirror image, half as large, with mip levels: a dull floor reads a coarser one
    I.floorTex = makeTex (GL_RGBA16F, rw / 2, rh / 2);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    rb (I.floorDepth, GL_DEPTH_COMPONENT24, rw / 2, rh / 2, 0);
    glBindFramebuffer (GL_FRAMEBUFFER, I.fboFloor);
    glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, I.floorTex, 0);
    glFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, I.floorDepth);
    good = good && glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    for (auto& t : I.airTex) t = makeTex (GL_RGBA16F, rw / 2, rh / 2);
    for (int i = 0; i < kBloom; ++i) I.bloom[i] = makeTex (GL_R11F_G11F_B10F, juce::jmax (1, rw >> (i + 1)), juce::jmax (1, rh >> (i + 1)));
    I.ldr = makeTex (GL_RGBA8, w, h);
    return good;
}

void PhotoGpu::upload (const PhotoFrame& f)
{
    auto& I = *im;
    if (f.fixed != I.have)
    {
        glBindBuffer (GL_ARRAY_BUFFER, I.vbo[0]);
        const size_t n = f.fixed != nullptr ? f.fixed->size() : 0;
        glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (n * sizeof (float)), n > 0 ? f.fixed->data() : nullptr, GL_STATIC_DRAW);
        I.count[0] = (GLsizei) (n / PhotoFrame::kFloats);
        I.have = f.fixed;
    }
    glBindBuffer (GL_ARRAY_BUFFER, I.vbo[1]);
    glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (f.moving.size() * sizeof (float)), f.moving.empty() ? nullptr : f.moving.data(), GL_STREAM_DRAW);
    I.count[1] = (GLsizei) (f.moving.size() / PhotoFrame::kFloats);
    glBindBuffer (GL_ARRAY_BUFFER, 0);
}

void PhotoGpu::fullscreen()
{
    glBindVertexArray (im->emptyVao);
    glDrawArrays (GL_TRIANGLES, 0, 3);
}

/** what the scene's and the air's shaders ask of the frame */
void PhotoGpu::sceneUniforms (Prog& p, const PhotoFrame& f)
{
    auto& I = *im;
    glUseProgram (p.id);
    glUniform4fv (p.u ("uWall"), PhotoFrame::kMaxWalls, f.wall.data());
    glUniform4fv (p.u ("uWallLook"), PhotoFrame::kMaxWalls, f.wallLook.data());
    glUniform1i (p.u ("uWalls"), f.numWalls);
    p.f4 ("uRoom", f.height, f.sill, f.spring, f.ceilingGone);
    p.v3 ("uSun", f.sun);
    glUniform3fv (p.u ("uSunCol"), 1, f.sunCol);
    glUniform3fv (p.u ("uSkyCol"), 1, f.skyCol);
    p.f ("uMesh", f.mesh ? 1.0f : 0.0f);
    glUniformMatrix4fv (p.u ("uShadowM"), 1, GL_FALSE, I.shadowM);
    p.f ("uShadowAmt", I.sunOn ? f.shadows : 0.0f);
    float lp[24 * 4] {}, lc[24 * 4] {};
    const int nl = juce::jmin (24, (int) f.lamps.size() / 8);
    for (int i = 0; i < nl; ++i)
    {
        const float* l = f.lamps.data() + 8 * i;
        for (int c = 0; c < 4; ++c) lp[4 * i + c] = l[c];
        lc[4 * i] = l[5]; lc[4 * i + 1] = l[6]; lc[4 * i + 2] = l[7]; lc[4 * i + 3] = l[4];
    }
    glUniform4fv (p.u ("uLamp"), 24, lp);
    glUniform4fv (p.u ("uLampC"), 24, lc);
    glUniform1i (p.u ("uLampN"), nl);
    bindTex (uShadowT, GL_TEXTURE_2D, I.shadowTex);
}

void PhotoGpu::drawShadow (const PhotoFrame& f)
{
    auto& I = *im;
    I.sunOn = f.sunCol[0] + f.sunCol[1] + f.sunCol[2] > 1.0e-3f && f.sun.z > 0.02f && f.shadows > 0.0f;
    if (! I.sunOn) return;
    // the sun looks at a ball round the room (the pipes stand in it)
    const V3 c { 0.5f * f.extent[0], 0.5f * f.extent[1], 0.5f * f.height };
    const float rad = juce::jlimit (4.0f, 45.0f, 0.5f * std::sqrt (f.extent[0] * f.extent[0] + f.extent[1] * f.extent[1] + f.height * f.height));
    const V3 z = f.sun, x = normalised (std::abs (z.z) > 0.98f ? V3 { 1, 0, 0 } : cross (V3 { 0, 0, 1 }, z)), y = cross (z, x);
    const float s = 1.0f / rad;
    const V3 rows[3] { x * s, y * s, z * -s };
    for (int r = 0; r < 3; ++r)
    {
        I.shadowM[0 + r] = rows[r].x; I.shadowM[4 + r] = rows[r].y; I.shadowM[8 + r] = rows[r].z;
        I.shadowM[12 + r] = -dot (rows[r], c);
    }
    I.shadowM[3] = I.shadowM[7] = I.shadowM[11] = 0.0f; I.shadowM[15] = 1.0f;
    glBindFramebuffer (GL_FRAMEBUFFER, I.fboShadow);
    glViewport (0, 0, kShadow, kShadow);
    glEnable (GL_DEPTH_TEST); glDepthMask (GL_TRUE); glDepthFunc (GL_LESS);
    glClear (GL_DEPTH_BUFFER_BIT);
    glUseProgram (I.shadow.id);
    I.shadow.f ("uSunView", 1.0f);
    glUniformMatrix4fv (I.shadow.u ("uShadowM"), 1, GL_FALSE, I.shadowM);
    glEnable (GL_POLYGON_OFFSET_FILL);
    glPolygonOffset (1.5f, 3.0f);
    glBindVertexArray (I.vao[1]);
    glDrawArrays (GL_TRIANGLES, 0, I.count[1]);
    glDisable (GL_POLYGON_OFFSET_FILL);
}

/** a face of the probe a picture (all of them at first, and in another room, some times over: its own light comes back to it) */
void PhotoGpu::drawProbe (const PhotoFrame& f)
{
    auto& I = *im;
    static const V3 F[6] { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const V3 R[6] { { 0, 0, -1 }, { 0, 0, 1 }, { 1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 }, { -1, 0, 0 } };
    static const V3 U[6] { { 0, -1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, -1, 0 }, { 0, -1, 0 } };
    const bool fresh = I.probeSwaps == 0;
    const int faces = fresh ? 18 : 1;
    for (int n = 0; n < faces; ++n)
    {
        const int to = 1 - I.probeNow, k = I.probeFace;
        glBindFramebuffer (GL_FRAMEBUFFER, I.fboProbe);
        glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum) k, I.probe[to], 0);
        glViewport (0, 0, kProbe, kProbe);
        glDisable (GL_DEPTH_TEST);
        glDepthMask (GL_TRUE);
        glClear (GL_DEPTH_BUFFER_BIT);
        auto view = [&] (Prog& p) { p.v3 ("uR", R[k]); p.v3 ("uU", U[k]); p.v3 ("uF", F[k]); p.f2 ("uProj", 1.0f, 1.0f); };
        glUseProgram (I.sky.id);
        view (I.sky);
        I.sky.v3 ("uSun", f.sun);
        glUniform3fv (I.sky.u ("uSunCol"), 1, f.sunCol);
        glUniform3fv (I.sky.u ("uSkyCol"), 1, f.skyCol);
        fullscreen();
        glEnable (GL_DEPTH_TEST);
        glUseProgram (I.scene.id);
        view (I.scene);
        I.scene.v3 ("uEye", f.probeAt);
        I.scene.f ("uMirror", 0.0f);
        I.scene.f ("uProbing", 1.0f);
        I.scene.f ("uFloorOn", 0.0f);
        I.scene.f ("uProbeMix", 0.0f);
        bindTex (uProbeAT, GL_TEXTURE_CUBE_MAP, I.probe[I.probeNow]);
        bindTex (uProbeBT, GL_TEXTURE_CUBE_MAP, I.probe[I.probeNow]);
        // (the room alone: pipes standing close to the probe would be seen in every other one, as stripes)
        glBindVertexArray (I.vao[0]);
        glDrawArrays (GL_TRIANGLES, 0, I.count[0]);
        if (++I.probeFace == 6)
        {
            I.probeFace = 0;
            glActiveTexture (GL_TEXTURE0 + uProbeAT);
            glBindTexture (GL_TEXTURE_CUBE_MAP, I.probe[to]);
            glGenerateMipmap (GL_TEXTURE_CUBE_MAP);
            I.probeNow = to;
            ++I.probeSwaps;
        }
    }
    // (while the next one is drawn, the light glides from the last to this one - not possible while that one is being
    //  drawn over, so the picture takes the new one at once: six pictures of change are small steps)
    glEnable (GL_TEXTURE_CUBE_MAP_SEAMLESS);
    bindTex (uProbeAT, GL_TEXTURE_CUBE_MAP, I.probe[I.probeNow]);
    bindTex (uProbeBT, GL_TEXTURE_CUBE_MAP, I.probe[I.probeNow]);
}

void PhotoGpu::time (bool begin)
{
    auto& I = *im;
    if (! I.haveQuery) return;
    if (! begin) { if (I.qNext - I.qOld < 4) { glEndQuery (GL_TIME_ELAPSED); ++I.qNext; } return; }
    while (I.qOld < I.qNext)
    {
        const GLuint q = I.query[I.qOld & 3];
        GLint done = 0;
        glGetQueryObjectiv (q, GL_QUERY_RESULT_AVAILABLE, &done);
        if (done == 0) break;
        GLuint64 ns = 0;
        glGetQueryObjectui64v (q, GL_QUERY_RESULT, &ns);
        ++I.qOld;
        const float now = (float) ((double) ns * 1.0e-6);
        ms = ms <= 0.0f ? now : ms + 0.15f * (now - ms);
        if (fixedLevel) continue;
        // the resolution follows the card's own time: down soon, up when the next step would surely still be quick
        const float up = level > 0 ? kScales[level - 1] / kScales[level] : 1.0f;
        slow = now > budget ? slow + 1 : 0;
        quick = level > 0 && now * up * up < 0.73f * budget ? quick + 1 : 0;
        if (slow >= 12 && level < 4) { ++level; slow = quick = 0; ms = 0.0f; }
        else if (quick >= 150 && level > 0) { --level; slow = quick = 0; ms = 0.0f; }
    }
    if (I.qNext - I.qOld < 4) glBeginQuery (GL_TIME_ELAPSED, I.query[I.qNext & 3]);
}

void PhotoGpu::draw (const PhotoFrame& f, int w, int h, int eyeNo, int eyes)
{
    if (! ok || w < 8 || h < 8) return;
    auto& I = *im;
    const bool first = eyeNo == 0, last = eyeNo == eyes - 1;
    // never more than two pictures ahead of the card: a long queue of heavy pictures can hold it up for so long
    // that Windows restarts it, and every picture after that is black
    if (auto& old = I.fence[I.fenceAt]; first && old != nullptr)
    {
        glClientWaitSync (old, GL_SYNC_FLUSH_COMMANDS_BIT, 500000000);          // (half a second at most)
        glDeleteSync (old);
        old = nullptr;
    }
    GLint screen = 0, vp[4] {};
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &screen);
    glGetIntegerv (GL_VIEWPORT, vp);
    if (first) time (true);
    if (! targets (w, h)) { ok = false; dropTargets(); time (false); glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) screen); glViewport (vp[0], vp[1], vp[2], vp[3]); return; }
    glDisable (GL_BLEND); glDisable (GL_CULL_FACE); glDisable (GL_SCISSOR_TEST); glDisable (GL_FRAMEBUFFER_SRGB);
    glColorMask (GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearDepth (1.0);
    if (first)
    {
        upload (f);
        drawShadow (f);
    }

    const float aspect = (float) w / (float) h, px = 2.0f * f.focalPerWidth, py = px * aspect;
    auto& s = I.scene;
    sceneUniforms (s, f);
    glUniform4fv (s.u ("uMat"), 32, f.mats.data());
    glUniform1fv (s.u ("uGloss"), 32, f.gloss.data());
    s.f ("uSunView", 0.0f);
    s.v3 ("uProbeAt", f.probeAt);
    s.f ("uProbeLod", std::log2 ((float) kProbe));
    s.f4 ("uAir", f.wear, f.cell, f.rippleAmt, f.dark ? 1.0f : 0.0f);
    {
        float rp[16] {}, rs[4] {};
        for (int i = 0; i < 4; ++i)
        {
            for (int c = 0; c < 4; ++c) rp[4 * i + c] = f.ripples[(size_t) (5 * i + c)];
            rs[i] = f.ripples[(size_t) (5 * i + 4)];
        }
        glUniform4fv (s.u ("uRip"), 4, rp);
        glUniform1fv (s.u ("uRipS"), 4, rs);
    }
    bindTex (uAlbedoT, GL_TEXTURE_2D_ARRAY, I.albedo);
    bindTex (uReliefT, GL_TEXTURE_2D_ARRAY, I.relief);
    bindTex (uFloorT, GL_TEXTURE_2D, 0);
    if (first)
    {
        if (f.fixed != nullptr && I.probeOf == nullptr) { I.probeSwaps = 0; I.lumFresh = true; }
        I.probeOf = f.fixed;
        drawProbe (f);
    }
    else
    {
        bindTex (uProbeAT, GL_TEXTURE_CUBE_MAP, I.probe[I.probeNow]);
        bindTex (uProbeBT, GL_TEXTURE_CUBE_MAP, I.probe[I.probeNow]);
    }

    auto camera = [&] (Prog& p)
    {
        p.v3 ("uEye", f.eye); p.v3 ("uR", f.right); p.v3 ("uU", f.up); p.v3 ("uF", f.fwd);
        p.f2 ("uProj", px, py);
    };
    glUseProgram (s.id);
    camera (s);
    s.f ("uProbing", 0.0f);
    s.f ("uProbeMix", 0.0f);
    glEnable (GL_DEPTH_TEST); glDepthMask (GL_TRUE); glDepthFunc (GL_LESS);
    // the mirror image in the floor: the pipes alone (the room comes from the probe), upside down under it
    const int floorKind = (int) (f.mats[4] + 0.5f);
    const bool lacquer = floorKind == PhotoFrame::lacquer;          // (a lacquered floor mirrors the whole room)
    const bool mirror = lacquer ? f.eye.z > 0.05f : ! f.mesh && I.count[1] > 0 && f.eye.z > 0.05f && (floorKind == Material::slabs || floorKind == Material::boards || floorKind == Material::mirror || floorKind == Material::glass);
    if (mirror)
    {
        glBindFramebuffer (GL_FRAMEBUFFER, I.fboFloor);
        glViewport (0, 0, I.W / 2, I.H / 2);
        glClearColor (0.0f, 0.0f, 0.0f, 0.0f);
        glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        s.f ("uMirror", 1.0f); s.f ("uFloorOn", 0.0f);
        s.f2 ("uView", (float) (I.W / 2), (float) (I.H / 2));
        for (int b = 1; b >= (lacquer ? 0 : 1); --b) { glBindVertexArray (I.vao[b]); glDrawArrays (GL_TRIANGLES, 0, I.count[b]); }
        bindTex (uFloorT, GL_TEXTURE_2D, I.floorTex);
        glGenerateMipmap (GL_TEXTURE_2D);
    }
    // the scene
    glBindFramebuffer (GL_FRAMEBUFFER, I.fboMs);
    glViewport (0, 0, I.W, I.H);
    glEnable (GL_MULTISAMPLE);
    glClear (GL_DEPTH_BUFFER_BIT);
    glDisable (GL_DEPTH_TEST); glDepthMask (GL_FALSE);
    glUseProgram (I.sky.id);
    camera (I.sky);
    fullscreen();
    glEnable (GL_DEPTH_TEST); glDepthMask (GL_TRUE);
    glUseProgram (s.id);
    s.f ("uMirror", 0.0f); s.f ("uFloorOn", mirror ? 1.0f : 0.0f);
    s.f2 ("uView", (float) I.W, (float) I.H);
    // (the pipes first: what they hide of the walls is then not worked out)
    for (int b = 1; b >= 0; --b) { glBindVertexArray (I.vao[b]); glDrawArrays (GL_TRIANGLES, 0, I.count[b]); }
    glBindFramebuffer (GL_READ_FRAMEBUFFER, I.fboMs);
    glBindFramebuffer (GL_DRAW_FRAMEBUFFER, I.fboOne);
    glBlitFramebuffer (0, 0, I.W, I.H, 0, 0, I.W, I.H, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);

    // ---- what the lens and the film make of it
    glDisable (GL_DEPTH_TEST); glDepthMask (GL_FALSE);
    glBindFramebuffer (GL_FRAMEBUFFER, I.fboTmp);
    auto into = [&] (GLuint tex, int ww, int hh)
    {
        glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        glViewport (0, 0, ww, hh);
    };
    const float density = f.dark ? 0.02f + 0.16f * f.fog : 0.006f + 0.020f * f.shafts + 0.13f * f.fog;
    const auto haze = [&] (Prog& p) { p.f4 ("uHaze", density, I.sunOn || f.sunCol[0] > 0.0f ? 0.5f + f.shafts : 0.0f, (float) (f.frameNo % 97u), f.dark ? 1.0f : 0.0f); };
    bindTex (uDepthT, GL_TEXTURE_2D, I.depth);
    {
        sceneUniforms (I.air, f);
        camera (I.air);
        haze (I.air);
        I.air.f2 ("uSize", (float) (I.W / 2), (float) (I.H / 2));
        into (I.airTex[0], I.W / 2, I.H / 2);
        fullscreen();
        glUseProgram (I.smooth.id);
        I.smooth.f2 ("uSize", (float) (I.W / 2), (float) (I.H / 2));
        for (int pass = 0; pass < 2; ++pass)
        {
            I.smooth.f ("uStep", (float) (pass + 1));
            bindTex (uImgT, GL_TEXTURE_2D, I.airTex[pass]);
            into (I.airTex[1 - pass], I.W / 2, I.H / 2);
            fullscreen();
        }
    }
    {
        // the bloom: ever smaller, then back up, each step laid over the one before
        glUseProgram (I.down.id);
        GLuint from = I.col;
        int fw = I.W, fh = I.H;
        for (int i = 0; i < kBloom; ++i)
        {
            const int tw = juce::jmax (1, I.W >> (i + 1)), th = juce::jmax (1, I.H >> (i + 1));
            I.down.f2 ("uSize", (float) fw, (float) fh);
            I.down.f ("uMode", i == 0 ? 1.0f : 0.0f);
            bindTex (uImgT, GL_TEXTURE_2D, from);
            into (I.bloom[i], tw, th);
            fullscreen();
            from = I.bloom[i]; fw = tw; fh = th;
        }
        // the exposure follows within half a second (the new brightness laid over the old one; both eyes the same)
        if (first)
        {
        I.down.f ("uMode", 2.0f);
        bindTex (uImgT, GL_TEXTURE_2D, I.bloom[2]);
        I.down.f2 ("uSize", (float) (I.W >> 3), (float) (I.H >> 3));
        into (I.lum, 64, 64);
        if (! I.lumFresh)
        {
            glEnable (GL_BLEND);
            glBlendColor (0.0f, 0.0f, 0.0f, 0.06f);
            glBlendFunc (GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
        }
        fullscreen();
        glDisable (GL_BLEND);
        I.lumFresh = false;
        }
        bindTex (uLumT, GL_TEXTURE_2D, I.lum);
        if (first) glGenerateMipmap (GL_TEXTURE_2D);
        glUseProgram (I.up.id);
        glEnable (GL_BLEND);
        glBlendColor (0.0f, 0.0f, 0.0f, 0.55f);
        glBlendFunc (GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
        for (int i = kBloom - 1; i > 0; --i)
        {
            I.up.f2 ("uSize", (float) juce::jmax (1, I.W >> (i + 1)), (float) juce::jmax (1, I.H >> (i + 1)));
            bindTex (uImgT, GL_TEXTURE_2D, I.bloom[i]);
            into (I.bloom[i - 1], juce::jmax (1, I.W >> i), juce::jmax (1, I.H >> i));
            fullscreen();
        }
        glDisable (GL_BLEND);
    }
    const bool lens = f.focus > 0.0f || f.unsharp > 0.0f;
    const float maxR = Raster::dofMaxR (w, f.unsharp);
    glUseProgram (I.film.id);
    haze (I.film);
    I.film.f2 ("uProj", px, py);
    I.film.f2 ("uSize", (float) w, (float) h);
    I.film.f4 ("uFocus", f.focusInv, f.focus, juce::jmax (1.0f, maxR), f.unsharp);
    bindTex (uImgT, GL_TEXTURE_2D, I.col);
    bindTex (uAirTT, GL_TEXTURE_2D, I.airTex[0]);
    bindTex (uBloomT, GL_TEXTURE_2D, I.bloom[0]);
    if (lens) into (I.ldr, w, h);
    else { glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) screen); glViewport (vp[0], vp[1], w, h); }
    fullscreen();
    if (lens)
    {
        glUseProgram (I.lens.id);
        I.lens.f2 ("uSize", (float) w, (float) h);
        I.lens.f ("uMaxR", maxR);
        bindTex (uImgT, GL_TEXTURE_2D, I.ldr);
        glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) screen);
        glViewport (vp[0], vp[1], w, h);
        fullscreen();
    }
    // (as the rest of the drawing expects it)
    for (int u = 0; u < kUnits; ++u)
        bindTex (u, u <= uReliefT ? GL_TEXTURE_2D_ARRAY : (u == uProbeAT || u == uProbeBT ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D), 0);
    glActiveTexture (GL_TEXTURE0);
    glBindVertexArray (0);
    glUseProgram (0);
    glDepthMask (GL_TRUE);
    glViewport (vp[0], vp[1], vp[2], vp[3]);
    if (! last) return;
    time (false);
    I.fence[I.fenceAt] = glFenceSync (GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    I.fenceAt = 1 - I.fenceAt;
}
} // namespace rysum
