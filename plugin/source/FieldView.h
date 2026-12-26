#pragma once

#include "PluginProcessor.h"
#include "Theme.h"
#include "Walk3D.h"
#include "FieldGpu.h"

namespace rysum::ui
{
/** "Klangfeld": the picture of the 3D Saal when its switch is on - the Saal and its sound field as an abstract
    picture. The room is a cloud of shimmering points on its surfaces, lit where the sound reaches them; a plane
    shows the field of the sounding pipes as interference (their mirror images in the walls take part: the
    reflections); every attack sends out a wavefront that the walls throw back (the image sources' fronts, as far as
    they lie inside the room); the late reverb is a drifting haze. Everything leaves trails (the picture feeds back
    into itself, a little turned and zoomed), the light wanders in colour (or is grey: Schwarzweiss), and the picture
    is grainy and soft at the edges.

    It has no timer, controls or keyboard of its own: the 3D Saal (WalkView) walks, looks, aims and grabs as always,
    and asks for a frame from its camera (or from outside, circling the room). The light is gathered in a small
    picture; the graphics card does the rest where it can (FieldGpuFrame, drawn in the 3D Saal's own context), else
    the processor draws the whole picture here. Its controls are plug-in parameters (field*). */
class FieldView : public juce::Component
{
public:
    explicit FieldView (RysumProcessor&);
    void paint (juce::Graphics&) override;

    /** where the frame is seen from: the 3D Saal's camera (eye and basis exactly as its renderer has them, so the
        cross points at the pipe drawn there), the ears (they may be left behind), the size of the view */
    struct Drive
    {
        V3 eye, right, up, fwd, ears;
        float focalPerWidth = 0.5f;
        int viewW = 800, viewH = 500;
        bool outside = false;            // circling the room instead (looking around turns it)
        float lookYawDeg = 0.0f, lookPitchDeg = 0.0f;
        // a headset: the same light seen from each eye instead (tangents of the half view), into the eyes' own frames
        struct Eye { V3 at, right, up, fwd; float tanH = 1.0f, tanV = 1.0f; rysum::FieldGpuFrame* to = nullptr; };
        Eye eyes[2];
        bool headset = false;
        float evenH = 1.0f, evenV = 1.0f;                // (the pictures' shape: the views before anything bends them)
        struct Ray { V3 from, to; bool holds; };
        std::vector<Ray> rays;                           // where the hands point
        const std::array<Material, 32>* materials = nullptr;   // what the surfaces are made of (the scene's slots), for the points on them
        int floorSlot = 0, ceilingSlot = 0, wallSlot = 0;     // (wallSlot: the first wall's, the others follow)
    };
    /** one frame (dt seconds). toCard: the new light goes into cardFrame() for the graphics card; else the
        processor draws the whole picture (picture()). */
    void render (double dt, const Drive&, bool toCard);
    rysum::FieldGpuFrame& cardFrame() noexcept { return cardOut; }
    const juce::Image& picture() const noexcept { return pic; }
    /** films: the light gathered so many pixels wide (0 = as usual), with as many more points as the picture is larger */
    void setFilmWidth (int w) noexcept { filmW = w; }
    /** films: the light in the picture, more or less than usual */
    void setFilmGain (float g) noexcept { filmGain = g; }
    float frameMs() const noexcept { return lastMs; }

    /** the controls (id, German name, tooltip) - shown by the 3D Saal in its Atmosphaere panel */
    struct RowInfo { const char* id; const char* name; const char* tip; };
    static constexpr int kRows = 9;
    static const std::array<RowInfo, kRows>& rows();

    // ---- tests
    /** frames from outside (circling the room) without the 3D Saal, at the component's size */
    void stepForTest (int frames, double dt = 1.0 / 60.0);
    void setTestMode (bool on) { testMode = on; }
    const juce::Image& pictureForTest() const noexcept { return pic; }
    int sourcesForTest() const noexcept { return (int) sources.size(); }
    int imagesForTest() const noexcept { return imagesNow; }
    int shellsForTest() const noexcept { return (int) shells.size(); }
    void setOrbitForTest (float yawDeg, float pitchDeg, float zoomIn) { orbitYaw = juce::degreesToRadians (yawDeg); orbitPitch = juce::degreesToRadians (pitchDeg); zoom = zoomIn; }
    V3 eyeForTest() const noexcept { return { cam[9], cam[10], cam[11] }; }
    /** tests: build the card's frames instead of drawing (measures what is left for the processor) */
    void setCardFramesForTest (bool on) { cardFramesTest = on; }
    int cardPointsForTest() const noexcept { return lastCardPoints; }

private:
    void frame (double dt, const Drive*);

    struct Look
    {
        float trails = 0.6f, grain = 0.5f, waves = 0.7f, shells = 0.6f, colour = 0.5f, slow = 0.5f, drift = 0.3f, echo = 0.5f, mono = 0.0f;
    };
    Look readLook() const;

    // the room (its plan in metres, the height) and the camera
    struct Wall { V3 a, b, n; float len; int index = 0; };
    std::vector<Wall> walls;            // vertical walls (a, b: the ends at the floor; n: inwards)
    std::vector<juce::Point<float>> plan;
    float W = 14.0f, L = 28.0f, H = 11.0f;
    V3 home, listener;                  // the listener's place in the room; the ears now
    bool inside = false;                // seen from the eyes (else from outside, circling)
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
    struct SurfPoint { V3 p, run; float edge = 0.0f; float lit[3] {}; bool due = true; };   // a point on a surface (edge: at a joint of its material)
    std::vector<SurfPoint> surf;
    int surfTurn = 0;
    double surfSig = 0.0;
    void gather (const EngineParams& params, double now, const Look& lk);

    // the picture: float light (r, g, b per pixel) that feeds back into itself, and the 8-bit picture shown
    int filmW = 0;
    float filmGain = 1.0f;
    float fine() const noexcept { return filmW > 0 ? juce::jmax (1.0f, (float) filmW / 640.0f) : 1.0f; }    // (how much finer than the usual picture)
    int bw = 0, bh = 0, viewW = 800, viewH = 500;
    std::vector<float> acc, prev;
    juce::Image pic;
    void ensureBuffers();
    float cam[12] {};                   // right (3), up (3), forward (3), eye (3)
    float focal = 500.0f;
    bool project (V3 p, float& x, float& y, float& depth) const;
    void splat (float x, float y, float r, float g, float b);
    void blob (float x, float y, float rad, float r, float g, float b);
    void point (V3 p, float r, float g, float b, float size = 1.0f);
    void pointHere (V3 p, float r, float g, float b, float size);
    float hueMat[9] {};                 // the colour wandering: a turn around the grey axis
    void tint (const float* in, float* out) const;
    // ---- the graphics card: the new light goes into its frame instead of the picture above
    rysum::FieldGpuFrame cardOut;
    rysum::FieldGpuFrame* out = &cardOut;
    struct EyeCam { float cam[12]; float focal; rysum::FieldGpuFrame* to; };
    EyeCam eyeCams[2];
    bool twoEyes = false;
    void takeEye (int e) noexcept { std::copy (std::begin (eyeCams[e].cam), std::end (eyeCams[e].cam), cam); focal = eyeCams[e].focal; out = eyeCams[e].to; }
    /** what is drawn in the picture itself: once, or once for each of the headset's eyes */
    template <typename F> void eachEye (F&& f) { if (! twoEyes) { f(); return; } for (int e = 0; e < 2; ++e) { takeEye (e); f(); } }
    bool toCard = false, cardFramesTest = false;
    int lastCardPoints = 0;

    RysumProcessor& proc;
    double clock = 0.0, waveClock = 0.0;
    float orbitYaw = 0.6f, orbitPitch = 0.42f, zoom = 1.0f, lastMs = 0.0f;
    uint32_t rng = 12345u;
    float rnd() noexcept { rng = rng * 1664525u + 1013904223u; return (float) (rng >> 8) * (1.0f / 16777216.0f); }
    bool testMode = false;
    float tailLin = 0.0f;
    float hueTurn = 0.0f;
};
} // namespace rysum::ui
