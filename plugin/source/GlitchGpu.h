#pragma once

#include "Glitch.h"
#include <juce_opengl/juce_opengl.h>

namespace rysum::glitch
{
/** "Glitch" on the graphics card (OpenGL 3.2): the scene is drawn into a picture of its own (begin), then
    pass A (stages 1-3: blocks, pixel sort, datamosh) writes into one of two pictures in turn - the other is the last
    frame's, which the mosh drags along and the stuttering keeps - and pass B (stages 4-6: tears, colour split,
    scan lines) draws that onto the framebuffer that was bound before. All calls on the GL thread; when a shader
    does not build, begin() says no and the picture stays whole. */
class Gpu
{
public:
    bool create (juce::OpenGLContext& context);
    void release();
    /** the scene goes into this picture now (w x h, with a depth buffer); false: draw as without the glitch */
    bool begin (const Frame& f, int w, int h);
    /** the passes, onto the framebuffer and viewport that were bound at begin() */
    void finish (const Frame& f);
    /** (nothing broken this frame: the next one starts without a last picture) */
    void idle() noexcept { prevOk = false; }
    /** "ready", or why the shaders did not build */
    juce::String status() const { return passA != nullptr && passB != nullptr ? juce::String ("ready") : (error.isNotEmpty() ? error : juce::String ("not built")); }
private:
    std::unique_ptr<juce::OpenGLShaderProgram> passA, passB;
    struct U { int size = -1, frame = -1, a0 = -1, a1 = -1, cur = -1, prev = -1, prevOk = -1, img = -1; } ua, ub;
    unsigned int vao = 0, vbo = 0;
    unsigned int sceneFbo = 0, sceneTex = 0, sceneDepth = 0;
    unsigned int stageFbo[2] {}, stageTex[2] {};
    int w = 0, h = 0, cur = 0;
    bool prevOk = false;
    juce::String error;
    int outerFbo = 0;
    int outerVp[4] {};
    bool ensure (int width, int height);
    void quad();
    void setCommon (const U& u, const Frame& f);
};
} // namespace rysum::glitch
