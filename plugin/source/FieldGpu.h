#pragma once

#include <juce_opengl/juce_opengl.h>
#include "Glitch.h"

namespace rysum
{
/** one frame of the Klangfeld for the graphics card: the new light (points and soft discs, in pixels of the small
    picture, y downwards) and how the last picture falls back into this one. Built on the message thread. */
struct FieldGpuFrame
{
    int w = 0, h = 0;                    // the picture the light is gathered in (the processor's size: the same grain)
    std::vector<float> points;           // x, y, r, g, b
    std::vector<float> discs;            // six vertices a disc: x, y, u, v, r, g, b
    float decay = 0.9f, zoom = 1.0f, rot = 0.0f, rise = 0.0f;
    float fringe = 1.0f, grain = 0.1f, seed = 0.0f;   // (seed: a whole number below 2^24, new every frame)
    float mono = 0.0f;                   // Schwarzweiss: 1 = only the luminance
    // a headset's eye: how it looks (right, up, ahead) and how wide (tangents of the half view; 0 = not one). What still
    // glows then stays where it is in the Saal when the head turns, instead of turning along
    float basis[9] {}, tanX = 0.0f, tanY = 0.0f;
    glitch::Frame glitch;                // (the view's "Glitch", applied after the last pass)
    void clear() { points.clear(); discs.clear(); }
    void addDisc (float x, float y, float rad, float r, float g, float b);
};

/** The Klangfeld's passes on the graphics card (OpenGL 3.2), run inside the 3D Saal's own context (GpuPicture):
    the light is gathered in a floating-point picture that falls back into itself (two pictures in turn), and the
    last pass shows it - tone, colour fringes, grain, dark edges - over the whole view. The same formulas as
    FieldView's own picture. All calls on the GL thread. */
class FieldGpu
{
public:
    bool create (juce::OpenGLContext&, juce::String& error);
    void release();
    bool isReady() const noexcept { return light != nullptr; }
    /** fresh: a new frame (its light is added); else the last picture is only shown again */
    bool render (const FieldGpuFrame&, bool fresh, int screenFbo, const int* viewport);

private:
    bool ensurePictures (int w, int h);
    std::unique_ptr<juce::OpenGLShaderProgram> light, fall, show;
    unsigned int vao = 0, vbo = 0;
    unsigned int fbo[2] {}, tex[2] {};
    int picW = 0, picH = 0, cur = 0;
    bool haveFrame = false;
    float lastBasis[9] {};               // (how the eye looked in the last picture)
    bool haveBasis = false;
};
} // namespace rysum
