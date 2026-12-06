#pragma once

#include <juce_opengl/juce_opengl.h>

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
    void clear() { points.clear(); discs.clear(); }
    void addDisc (float x, float y, float rad, float r, float g, float b);
};

/** The Klangfeld drawn by the graphics card (OpenGL 3.2): the light is gathered in a floating-point picture that
    falls back into itself (two pictures in turn), and the last pass shows it - tone, colour fringes, grain, dark
    edges - over the whole view. The same formulas as FieldView's own picture; the view's writing and controls are
    drawn over it by JUCE. */
class FieldGpu : private juce::OpenGLRenderer
{
public:
    FieldGpu();
    ~FieldGpu() override;
    void attachTo (juce::Component&);
    void detach();
    bool isReady() const noexcept { return ready.load(); }
    bool hasFailed() const noexcept { return failed.load(); }
    juce::String failure() const;
    juce::String cardName() const;
    /** the next frame (message thread); its memory is swapped with the one drawn before */
    void submit (FieldGpuFrame&);
    float drawMs() const noexcept { return lastMs.load(); }
    float framesPerSecond() const noexcept { return fps.load(); }

private:
    void newOpenGLContextCreated() override;
    void renderOpenGL() override;
    void openGLContextClosing() override;
    bool ensurePictures (int w, int h);

    juce::OpenGLContext context;
    std::unique_ptr<juce::OpenGLShaderProgram> light, fall, show;
    unsigned int vao = 0, vbo = 0;
    unsigned int fbo[2] {}, tex[2] {};
    int picW = 0, picH = 0, cur = 0;
    bool haveFrame = false;
    juce::CriticalSection lock;
    FieldGpuFrame pending, drawing;      // (pending: under the lock)
    bool havePending = false;
    std::atomic<bool> ready { false }, failed { false };
    std::atomic<float> lastMs { 0.0f }, fps { 0.0f };
    int fpsCount = 0;
    double fpsSince = 0.0;
    juce::String failText, card;         // (under the lock)
};
} // namespace rysum
