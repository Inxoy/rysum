#pragma once

#include "PluginProcessor.h"
#include "Theme.h"
#include "Walk3D.h"
#include "FieldGpu.h"

namespace rysum::ui
{
class WalkView;

/** "Klangfeld": the Saal and its sound field as an abstract picture, not a place to walk in. The room is a cloud of
    shimmering points on its surfaces, lit where the sound reaches them; a plane at ear height shows the field of the
    sounding pipes as interference (their mirror images in the walls take part: the reflections); every attack sends out
    a wavefront that the walls throw back (the image sources' fronts, as far as they lie inside the room); the late
    reverb is a drifting haze. Everything leaves trails (the picture feeds back into itself, a little turned and
    zoomed), the light wanders in colour, and the picture is grainy and soft at the edges.

    It is drawn by the processor into a small picture that is scaled up (the grain is part of the look). Drag to turn
    around the room, the wheel to come closer, a double click to start again. *Hineingehen* (or W, A, S, D) takes you into it:
    you walk with the body of the 3D Saal, and the ears go along - the engine hears from where you stand. Its controls are plug-in parameters
    (field*): they are kept with the project and can be modulated and drawn in the Verlauf. */
class FieldView : public juce::Component, private juce::Timer
{
public:
    explicit FieldView (RysumProcessor&);
    ~FieldView() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool) override { return inside; }

    /** set by the editor: the 3D Saal's walking body, which the Klangfeld moves when you go inside */
    WalkView* walker = nullptr;
    bool isInside() const noexcept { return inside; }
    void setInside (bool on);

    /** "Immersiv": only the picture, over the whole window; the mouse looks around (or turns the room) by itself */
    void toggleImmersive();
    void setImmersive (bool on);
    bool isImmersive() const noexcept { return immersive; }
    /** set by the editor: makes room first (the full screen; true = the window changes, the view starts a moment
        later), and is told when the view fills the window and when not */
    std::function<bool()> prepareImmersive;
    std::function<void (bool)> onImmersive;

    /** the graphics card draws the picture right now (else the processor) */
    bool gpuOn() const noexcept { return gpu != nullptr && gpu->isReady() && ! gpu->hasFailed(); }
    juce::String pictureInfo() const;

    std::function<void()> onBack;

    // ---- tests
    /** frames without the timer (dt seconds each); the picture is the last one */
    void stepForTest (int frames, double dt = 1.0 / 60.0);
    void setTestMode (bool on) { testMode = on; }
    const juce::Image& pictureForTest() const noexcept { return picture; }
    int sourcesForTest() const noexcept { return (int) sources.size(); }
    int imagesForTest() const noexcept { return imagesNow; }
    int shellsForTest() const noexcept { return (int) shells.size(); }
    float frameMs() const noexcept { return lastMs; }
    void setOrbitForTest (float yawDeg, float pitchDeg, float zoomIn) { orbitYaw = juce::degreesToRadians (yawDeg); orbitPitch = juce::degreesToRadians (pitchDeg); zoom = zoomIn; }
    void showControlsForTest (bool on) { showControls (on); }
    /** tests: walk inside for dt seconds with these keys held (the frame is drawn after it) */
    void walkForTest (double dt, bool fwd, bool bwd, bool left, bool right, float turnKeys = 0.0f);
    V3 eyeForTest() const noexcept { return { cam[9], cam[10], cam[11] }; }
    /** tests: build the frames for the graphics card (without a card: nothing is drawn), to measure what is left
        for the processor; the points and discs of the last frame */
    void setCardFramesForTest (bool on) { cardFramesTest = on; }
    int cardPointsForTest() const noexcept { return lastCardPoints; }

private:
    void timerCallback() override;
    void frame (double dt);
    void showControls (bool on);

    struct Look
    {
        float trails = 0.6f, grain = 0.5f, waves = 0.7f, shells = 0.6f, colour = 0.5f, slow = 0.5f, drift = 0.3f, echo = 0.5f;
    };
    Look readLook() const;

    // the room (its plan in metres, the height) and the camera
    struct Wall { V3 a, b, n; float len; };
    std::vector<Wall> walls;            // vertical walls (a, b: the ends at the floor; n: inwards)
    std::vector<juce::Point<float>> plan;
    float W = 14.0f, L = 28.0f, H = 11.0f;
    V3 home, listener;                  // the listener's place in the room; the ears now (inside: where you walk)
    bool inside = false;
    bool walkKeys[5] {};                // (tests: forward, back, left, right; turning)
    float testTurn = 0.0f;
    bool testWalk = false;
    bool insideRoom (V3 p, float margin = 0.0f) const;
    void readRoom();

    struct Source { V3 p; float amp, lambda; float rgb[3]; int stop; };
    std::vector<Source> sources, images;
    int imagesNow = 0;
    struct Shell { V3 c; double t0; float amp; float rgb[3]; bool image; };
    std::vector<Shell> shells;
    std::array<std::array<float, kNumKeys>, kNumStops> glow {};
    struct Mote { V3 p; float seed; };
    std::vector<Mote> motes;
    void gather (const EngineParams& params, double now, const Look& lk);

    // the picture: float light (r, g, b per pixel) that feeds back into itself, and the 8-bit picture shown
    int bw = 0, bh = 0;
    std::vector<float> acc, prev;
    juce::Image picture;
    void ensureBuffers();
    float cam[12] {};                   // right (3), up (3), forward (3), eye (3)
    float focal = 500.0f;
    bool project (V3 p, float& x, float& y, float& depth) const;
    void splat (float x, float y, float r, float g, float b);
    // ---- the graphics card: the new light goes into its frame instead of the picture above
    std::unique_ptr<rysum::FieldGpu> gpu;
    rysum::FieldGpuFrame cardFrame;
    bool toCard = false, cardFramesTest = false, gpuGaveUp = false;
    int gpuWaiting = 0, lastCardPoints = 0;
    juce::String gpuNote;
    void updateGpu();
    // ---- immersive
    bool immersive = false, lockFresh = false;
    int unfocused = 0;
    juce::Point<float> lockRef;
    void pollLockedMouse();
    void blob (float x, float y, float rad, float r, float g, float b);
    void point (V3 p, float r, float g, float b, float size = 1.0f);
    float hueMat[9] {};                 // the colour wandering: a turn around the grey axis
    void tint (const float* in, float* out) const;

    RysumProcessor& proc;
    double clock = 0.0, waveClock = 0.0, lastStamp = 0.0;
    float orbitYaw = 0.6f, orbitPitch = 0.42f, zoom = 1.0f, lastMs = 0.0f;
    juce::Point<float> dragFrom;
    float yawFrom = 0.0f, pitchFrom = 0.0f;
    juce::Point<float> lastDrag;
    uint32_t rng = 12345u;
    float rnd() noexcept { rng = rng * 1664525u + 1013904223u; return (float) (rng >> 8) * (1.0f / 16777216.0f); }
    bool testMode = false;
    float tailLin = 0.0f;
    float hueTurn = 0.0f;

    juce::TextButton back { juce::String::fromUTF8 ("\xe2\x86\x90 Begehen") }, controlsBtn { "Regler" }, insideBtn { "Hineingehen" }, immerseBtn { "Immersiv" };
    static constexpr int kRows = 8;
    std::array<std::unique_ptr<ParamRow>, kRows> rows;
    juce::Rectangle<int> panelArea;
};
} // namespace rysum::ui
