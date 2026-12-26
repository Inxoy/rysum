#pragma once

#include "Walk3D.h"
#include "MaterialMaps.h"
#include <array>
#include <memory>
#include <vector>

namespace rysum
{
/** What the photographic picture of the 3D Saal ("Fotoreal") needs of a frame: the triangles as they stand in the
    room (not projected: the card does it, for the shadow map, the mirror image in the floor and the light probe
    too), the outline of the Saal, its light. Built on the message thread. */
struct PhotoFrame
{
    static constexpr int kFloats = 11;           // position (3), normal (3), u, v, slot, tone, emission
    static constexpr int kMaxWalls = 12;
    enum Kind { velvet = 12, marble, lacquer, leather, shade };      // (after Material::Kind: surfaces only the photograph knows)

    bool on = false;
    // the room or the model: shared, and only made anew when it changes (the card keeps its copy of it)
    std::shared_ptr<const std::vector<float>> fixed;
    std::vector<float> moving;                   // the pipes, the figures
    std::array<float, 32 * 4> mats {};           // per slot: kind, tone, roughness, how much has dissolved
    std::array<float, 32> gloss {};

    V3 eye, right { 1, 0, 0 }, up { 0, 0, 1 }, fwd { 0, 1, 0 };
    float focalPerWidth = 0.6f;

    V3 sun { 0, 0, 1 };                          // towards it
    float sunCol[3] { 1, 1, 1 }, skyCol[3] { 1, 1, 1 };
    bool dark = false, mesh = false;
    int numWalls = 0;
    std::array<float, kMaxWalls * 4> wall {};    // ax, ay, bx, by
    std::array<float, kMaxWalls * 4> wallLook {};// windows (0 none, 1 lancets, 2 all glass), bays, half a window's width, gone
    float height = 6.0f, sill = 2.0f, spring = 4.0f, ceilingGone = 0.0f;
    V3 probeAt { 5, 5, 2 };
    float extent[2] { 10, 10 };                  // the room's size (for the shadow map)

    std::vector<float> lamps;                    // 8 each: x, y, z, power, 1 / reach^2, r, g, b
    float wear = 0.0f, cell = 0.0f;
    float fog = 0.0f, shafts = 0.0f;
    std::array<float, 20> ripples {};            // 5 each: x, y, z, age, strength (0 = none)
    float rippleAmt = 0.0f;
    float shadows = 1.0f;
    float relief = 1.0f;                         // how deep the surfaces' relief goes (1 = as their materials have it)
    float exposure = 0.0f;                       // 0 = it adapts like an eye; else fixed (films: a light that goes stays gone)
    float glow = 0.0f, air = 1.0f;               // films: a sounding pipe's own brightness in the picture (0 = as it is), the air's thickness
    float focusInv = 0.2f, focus = 0.0f, unsharp = 0.0f;
    uint32_t frameNo = 0;
};

/** The photographic picture, drawn by the graphics card (OpenGL 3.2): surfaces with their own colour, relief and
    polish (made once, as textures), the sun through windows, its light bounced round the room (a probe drawn a
    face at a time, which also is what metal and polish mirror), soft shadows, the pipes' mirror image in the
    floor, dark corners, shafts of light, bloom, and an exposure that adapts like an eye.
    All calls on the thread of the current context; needs no JUCE context, so it can be tested in a hidden one. */
class PhotoGpu
{
public:
    PhotoGpu();
    ~PhotoGpu();
    /** compiles everything; false (and why) if the card cannot - the usual picture is then drawn */
    bool create (juce::String& why);
    /** before create: the materials' textures of someone else (they stay theirs), instead of its own */
    void shareMaterials (MaterialMaps* m) noexcept { shared = m; }
    void release();
    bool isOk() const noexcept { return ok; }
    /** the picture, w x h pixels, into the framebuffer bound now */
    void render (const PhotoFrame& f, int w, int h) { draw (f, w, h, 0, 1); }
    /** a headset's eye (first 0, then 1, the same size): the triangles, the shadows, the probe and the exposure are the
        first one's - the second eye's frame needs only its camera */
    void renderEye (const PhotoFrame& f, int w, int h, int eye) { draw (f, w, h, eye, 2); }
    /** what the card may take for a picture, both eyes together, before the resolution goes down (ms) */
    void setBudget (float msEach) noexcept { budget = msEach; }
    /** the card's time for a picture (ms, smoothed; 0 = not measured) and the resolution it has settled on (1 = full) */
    float gpuMs() const noexcept { return ms; }
    float scale() const noexcept { return kScales[level]; }
    /** tests: this resolution always, whatever a picture takes */
    void fixScaleForTest (int lvl) noexcept { level = lvl; fixedLevel = true; }

private:
    static constexpr float kScales[] { 1.0f, 0.85f, 0.72f, 0.6f, 0.5f };
    static constexpr int kBloom = 5, kProbe = 128, kShadow = 1536;
    struct Prog;
    struct Impl;
    std::unique_ptr<Impl> im;
    MaterialMaps* shared = nullptr;
    bool ok = false, fixedLevel = false;
    float ms = 0.0f, budget = 13.0f;
    void draw (const PhotoFrame&, int w, int h, int eye, int eyes);
    int level = 1, slow = 0, quick = 0;
    bool targets (int w, int h);
    void dropTargets();
    void upload (const PhotoFrame&);
    void sceneUniforms (Prog&, const PhotoFrame&);
    void drawShadow (const PhotoFrame&);
    void drawProbe (const PhotoFrame&);
    void fullscreen();
    void time (bool begin);
};
} // namespace rysum
