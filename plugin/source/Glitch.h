#pragma once

#include <juce_graphics/juce_graphics.h>
#include <cstdint>

namespace rysum::glitch
{
/** "Glitch": the picture broken on purpose, live in the 3D views and in the films (RysumVideo draws through the same
    processor path). The processor's pass here is the reference; the card runs the same formulas as a shader
    (shaderSource), so a film looks as the view did.

    The stages, in order:
      1. Bloecke (crush): the picture in blocks, each one colour, the colours in few steps; some blocks a block off
      2. Pixel sortieren (sort): in each column, runs of cells between two brightnesses ordered from dark to bright,
         tinted toward the rubric red
      3. Datamosh (mosh): chosen blocks keep the last picture and drag it along the camera's motion (as when a video
         loses its key frame); a new set of blocks on every note attack
      -  Stottern (stutter): stage 3 stands still for a few frames (the motion goes on in the stages after it)
      4. Risse (tear): bands of rows pushed sideways
      5. Farbversatz (split): red and blue apart
      6. Zeilen (scan): every few rows darker, in the background colour
    Sizes are shares of the picture's shorter side (unit u = that side / 1080), so the window, the headset and
    every film format break alike. Every chance is a hash of the frame number and a seed, never the clock. */
struct Amounts
{
    float mosh = 0, sort = 0, split = 0, crush = 0, tear = 0, scan = 0, stutter = 0;
    bool any() const noexcept { return mosh > 0 || sort > 0 || split > 0 || crush > 0 || tear > 0 || scan > 0 || stutter > 0; }
};

/** the controls as they stand (the glitch* parameters) */
struct Settings
{
    Amounts a;
    float attack = 0.0f;     // 0 = the amounts as set, 1 = only on note attacks (dying away over 'time')
    float time = 0.35f;      // seconds an attack takes to die away
};

/** what one frame does: decided once (Driver::step), the same for the processor's pass and the card */
struct Frame
{
    Amounts a;               // after the attacks and the headset's limits
    uint32_t frame = 0, seed = 0x5259u, epoch = 0;
    float flowX = 0, flowY = 0; // the camera's motion since the last frame, as shares of the width and height
    bool hold = false;       // Stottern: stage 3 stands (the card keeps its last picture of it)
    bool active() const noexcept { return a.any() || hold; }
};

/** the frame's decisions: the attack envelope, the stuttering, the mosh's epoch (one per view) */
class Driver
{
public:
    /** attacks: the engine's count of note attacks so far, vel: the last one's velocity (0..1); dt: seconds since
        the last frame; headset: limit for comfort (no stuttering, no mosh, the rest at half) */
    Frame step (const Settings& s, int attacks, float vel, float dt, float flowX, float flowY, bool headset);
    void reset() noexcept { *this = Driver(); }
private:
    float env = 0.0f;
    int attacksSeen = -1, holdLeft = 0;
    uint32_t frame = 0, attackEpoch = 0;
};

/** the processor's pass: src -> the broken picture (src itself while nothing is on). One per view: Datamosh and
    Stottern keep the last frame. */
class Pass
{
public:
    const juce::Image& run (const juce::Image& src, const Frame& f);
    void reset() { prev = {}; out = {}; lastFrame = 0; }
    double lastMs = 0.0;
private:
    juce::Image prev, out;
    uint32_t lastFrame = 0;
};

/** the hash both sides use (32 bits, the same in the shader) */
inline uint32_t hash (uint32_t x) noexcept
{
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
inline float hash01 (uint32_t x) noexcept { return (float) (hash (x) >> 8) * (1.0f / 16777216.0f); }

/** the card's two passes (GLSL 1.50): A = stages 1-3 (uCur: the scene, uPrev: last frame's stage 3),
    B = stages 4-6 (uImg: stage 3). Both draw a full-screen triangle pair with attribute aPos (-1..1). */
const char* shaderVertex();
const char* shaderPassA();
const char* shaderPassB();

/** the rubric red and the background, as the plugin's palette has them (Theme.h) */
constexpr float kRubric[3] { 168.0f, 68.0f, 46.0f };
constexpr float kBg[3] { 13.0f, 13.0f, 12.0f };
} // namespace rysum::glitch
