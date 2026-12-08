#include "GlitchGpu.h"

using namespace juce::gl;

namespace rysum::glitch
{
bool Gpu::create (juce::OpenGLContext& context)
{
    auto make = [&context] (const char* frag, std::unique_ptr<juce::OpenGLShaderProgram>& p)
    {
        p = std::make_unique<juce::OpenGLShaderProgram> (context);
        if (! (p->addVertexShader (shaderVertex()) && p->addFragmentShader (frag)))
        {
            DBG ("glitch shader: " << p->getLastError());
            p.reset();
            return false;
        }
        glBindAttribLocation (p->getProgramID(), 0, "aPos");
        if (! p->link())
        {
            DBG ("glitch shader: " << p->getLastError());
            p.reset();
            return false;
        }
        return true;
    };
    if (! make (shaderPassA(), passA) || ! make (shaderPassB(), passB))
    {
        passA.reset(); passB.reset();
        return false;
    }
    auto locate = [] (juce::OpenGLShaderProgram& p, U& u)
    {
        const auto id = p.getProgramID();
        u.size = glGetUniformLocation (id, "uSize");
        u.frame = glGetUniformLocation (id, "uFrame");
        u.a0 = glGetUniformLocation (id, "uA0");
        u.a1 = glGetUniformLocation (id, "uA1");
        u.cur = glGetUniformLocation (id, "uCur");
        u.prev = glGetUniformLocation (id, "uPrev");
        u.prevOk = glGetUniformLocation (id, "uPrevOk");
        u.img = glGetUniformLocation (id, "uImg");
    };
    locate (*passA, ua);
    locate (*passB, ub);
    glGenVertexArrays (1, &vao);
    glGenBuffers (1, &vbo);
    return true;
}

void Gpu::release()
{
    if (sceneTex != 0) glDeleteTextures (1, &sceneTex);
    if (sceneDepth != 0) glDeleteRenderbuffers (1, &sceneDepth);
    if (sceneFbo != 0) glDeleteFramebuffers (1, &sceneFbo);
    for (int i = 0; i < 2; ++i)
    {
        if (stageTex[i] != 0) glDeleteTextures (1, &stageTex[i]);
        if (stageFbo[i] != 0) glDeleteFramebuffers (1, &stageFbo[i]);
        stageTex[i] = stageFbo[i] = 0;
    }
    if (vbo != 0) glDeleteBuffers (1, &vbo);
    if (vao != 0) glDeleteVertexArrays (1, &vao);
    sceneFbo = sceneTex = sceneDepth = vao = vbo = 0;
    w = h = 0;
    prevOk = false;
    passA.reset(); passB.reset();
}

bool Gpu::ensure (int width, int height)
{
    if (sceneFbo != 0 && w == width && h == height) return true;
    auto tex = [width, height] (unsigned int& t)
    {
        if (t == 0) glGenTextures (1, &t);
        glBindTexture (GL_TEXTURE_2D, t);
        glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture (GL_TEXTURE_2D, 0);
    };
    GLint prev = 0;
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &prev);
    bool ok = true;
    tex (sceneTex);
    if (sceneDepth == 0) glGenRenderbuffers (1, &sceneDepth);
    glBindRenderbuffer (GL_RENDERBUFFER, sceneDepth);
    glRenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glBindRenderbuffer (GL_RENDERBUFFER, 0);
    if (sceneFbo == 0) glGenFramebuffers (1, &sceneFbo);
    glBindFramebuffer (GL_FRAMEBUFFER, sceneFbo);
    glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneTex, 0);
    glFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, sceneDepth);
    ok = ok && glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    for (int i = 0; i < 2; ++i)
    {
        tex (stageTex[i]);
        if (stageFbo[i] == 0) glGenFramebuffers (1, &stageFbo[i]);
        glBindFramebuffer (GL_FRAMEBUFFER, stageFbo[i]);
        glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, stageTex[i], 0);
        ok = ok && glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) prev);
    w = ok ? width : 0; h = ok ? height : 0;
    prevOk = false;
    return ok;
}

bool Gpu::begin (const Frame& f, int width, int height)
{
    if (! f.active() || passA == nullptr || passB == nullptr || width < 2 || height < 2)
    {
        prevOk = false;
        return false;
    }
    glGetIntegerv (GL_FRAMEBUFFER_BINDING, &outerFbo);
    glGetIntegerv (GL_VIEWPORT, outerVp);
    if (! ensure (width, height)) return false;
    glBindFramebuffer (GL_FRAMEBUFFER, sceneFbo);
    glViewport (0, 0, w, h);
    return true;
}

void Gpu::quad()
{
    static const float q[] { -1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1 };
    glBindVertexArray (vao);
    glBindBuffer (GL_ARRAY_BUFFER, vbo);
    glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) sizeof (q), q, GL_STREAM_DRAW);
    glEnableVertexAttribArray (0);
    glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, (GLsizei) (2 * sizeof (float)), (const void*) 0);
    glDrawArrays (GL_TRIANGLES, 0, 6);
}

void Gpu::setCommon (const U& u, const Frame& f)
{
    glUniform2i (u.size, w, h);
    glUniform4ui (u.frame, f.frame, f.seed, f.epoch, 0u);
    glUniform4f (u.a0, f.a.mosh, f.a.sort, f.a.split, f.a.crush);
    glUniform4f (u.a1, f.a.tear, f.a.scan, f.flowX, f.flowY);
}

void Gpu::finish (const Frame& f)
{
    glDisable (GL_DEPTH_TEST);
    glDisable (GL_BLEND);
    glDepthMask (GL_FALSE);
    glViewport (0, 0, w, h);
    // A: stages 1-3 into the other stage picture (Stottern: the last one stays)
    if (! (f.hold && prevOk))
    {
        const int dst = 1 - cur;
        glBindFramebuffer (GL_FRAMEBUFFER, stageFbo[dst]);
        passA->use();
        setCommon (ua, f);
        glActiveTexture (GL_TEXTURE0);
        glBindTexture (GL_TEXTURE_2D, sceneTex);
        glUniform1i (ua.cur, 0);
        glActiveTexture (GL_TEXTURE1);
        glBindTexture (GL_TEXTURE_2D, stageTex[cur]);
        glUniform1i (ua.prev, 1);
        glUniform1i (ua.prevOk, prevOk ? 1 : 0);
        quad();
        glActiveTexture (GL_TEXTURE1);
        glBindTexture (GL_TEXTURE_2D, 0);
        cur = dst;
        prevOk = true;
    }
    // B: stages 4-6 onto what was bound before
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) outerFbo);
    glViewport (outerVp[0], outerVp[1], outerVp[2], outerVp[3]);
    passB->use();
    setCommon (ub, f);
    glActiveTexture (GL_TEXTURE0);
    glBindTexture (GL_TEXTURE_2D, stageTex[cur]);
    glUniform1i (ub.img, 0);
    quad();
    glBindTexture (GL_TEXTURE_2D, 0);
    glDepthMask (GL_TRUE);
    glDisableVertexAttribArray (0);
    glBindBuffer (GL_ARRAY_BUFFER, 0);
    glBindVertexArray (0);
    glUseProgram (0);
}
} // namespace rysum::glitch
