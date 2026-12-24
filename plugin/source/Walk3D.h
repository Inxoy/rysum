#pragma once

#include <juce_graphics/juce_graphics.h>
#include <vector>
#include <memory>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>

namespace rysum
{
/** a point in the room: x across (right), y along (front = +y, "vorn"), z up; metres */
struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+ (V3 a, V3 b) noexcept { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V3 operator- (V3 a, V3 b) noexcept { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V3 operator* (V3 a, float s) noexcept { return { a.x * s, a.y * s, a.z * s }; }
inline float dot (V3 a, V3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross (V3 a, V3 b) noexcept { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline V3 normalised (V3 a) noexcept { const float l = std::sqrt (dot (a, a)); return l > 1.0e-12f ? a * (1.0f / l) : V3 { 0, 0, 1 }; }

/** one triangle with its own colour (a loaded model) */
/** what a model's surface is, if its material's name says so ("samt...", "marmor...", "lack...", "leder...", "schirm...", "schale...") */
enum class MeshLook : uint8_t { none = 0, velvet, marble, lacquer, leather, shade, shell };
struct Tri { V3 a, b, c; juce::Colour colour; MeshLook look = MeshLook::none; bool hasUv = false; float uv[6] {}; }; // uv: the file's own surface coordinates (vt; a shell uses them, in metres)

/** a loaded room model (an OBJ file), already in room coordinates: its floor at z = 0, its corner at x = y = 0 */
struct RoomMesh
{
    std::vector<Tri> tris;
    V3 size;                          // bounding box (m)
    juce::String name, message;       // file name; what happened while loading (too big, ...)
    int dropped = 0;                  // triangles left out (over the limit)
    std::vector<V3> normals;          // smoothed, three per triangle: only if a material has a look (else empty)
    std::vector<float> hollow;        // beside them: how far a corner lies in a fold (> 0; < 0 on a ridge), seen from where the faces run counter-clockwise
    std::vector<V3> lampsAt;          // the middles of its lamp shades: a room with its own light (no sun)
    bool lacquered = false;           // its floor is lacquered
    bool shells = false;              // it is a building of shells (concrete: no boards on its floor)
};

/** OBJ import: v, f (v, v/vt, v//vn, v/vt/vn, negative indices, n-gons), mtllib / usemtl (Kd colours).
    zUp = the file has z up (Blender export without "Y up", SketchUp, ...); otherwise y up, -z forward.
    scale: file units -> metres. Returns null if nothing could be read (error in 'error'). */
std::shared_ptr<RoomMesh> loadObjRoom (const juce::File& file, bool zUp, float scale, juce::String& error);

/** a small chapel as OBJ text (z up), for the tests */
juce::String makeTestObj();

/** how a surface looks: drawn procedurally, in greys (like an old print) */
struct Material
{
    enum Kind : uint8_t { plain = 0, stone, plaster, wood, glass, curtain, mirror, slabs, boards, carpet, metal, dark, kNumKinds };
    Kind kind = plain;
    float tone = 0.7f;        // brightness 0..1
    float rough = 0.1f;       // how much the surface varies (scatter)
    float gloss = 0.1f;       // highlights (hard, smooth surfaces)
    float gone = 0.0f;        // "Waende vergehen": how much of the surface has dissolved (0 = whole, 1 = gone)
};

/** the look of a frame beyond the light ("Stimmung", the 3D Saal's page): what the renderer itself does with it */
/** the light in the air, drawn over a finished picture (Raster::addLight, or LightGpu on the graphics card) */
struct LightFrame
{
    static constexpr int kMaxBeams = 12;
    // the rays, 12 numbers each, as the eye sees the room (right, up, ahead): where from (3), how long; which way (3), how
    // wide; the colour (3), its own number (negative: it starts softly and fades on its way, a pipe's; else the sun's)
    std::vector<float> beams;
    // the trails: triangles, per vertex x, y (-1 .. 1, y up), 1 / depth, across (-1 .. 1), r, g, b, a
    std::vector<float> strip;
    std::vector<float> depth;                // 1 / depth of the picture, w x h, from the top (only for the graphics card)
    int w = 0, h = 0;
    float tanX = 1.0f, tanY = 1.0f, clock = 0.0f;       // (half the view's width and height at one metre)
    bool empty() const noexcept { return beams.empty() && strip.empty(); }
    void clear() { beams.clear(); strip.clear(); depth.clear(); w = h = 0; }
};

struct Look
{
    float tint[3] { 1.0f, 1.0f, 1.0f };    // the light's colour and strength (time of day): the final picture times this
    float wear = 0.0f;                      // traces of use: water stains on stone and plaster, stronger grain in wood, tarnish
    float cell = 0.0f;                      // how a dissolving surface breaks up: 0 = pixel by pixel (it fades), else pieces of this size (m)
    float rippleAmt = 0.0f;                 // knocks leave a ripple on the surfaces near them
    float sky = 0.0f;                       // an open Saal: the vault becomes a sky this bright (0 = the dark vault)
    struct Ripple { V3 at; float age = 1.0f, strength = 0.0f; };   // age 0 .. 1 (gone)
    static constexpr int kMaxRipples = 4;
    std::array<Ripple, kMaxRipples> ripples {};
};

/** the surfaces of the Saal from its acoustic parameters: what the walls are made of (the nearest of the
    Saal page's materials) and how bright, rough and glossy they look. Floor and ceiling from their absorption. */
/** the look of a wall from its acoustics; chosen = a material picked for it (Saal page, M, paint) - only then
    glass and mirror, which the sliders alone never mean (their defaults lie nearest to glass) */
Material wallMaterial (float absWalls, float highDamp, float scatter, bool chosen = false);
Material floorMaterial (float absFloor, float highDamp, float scatter, bool ceiling);
/** the name of what the walls look like (for the display) */
juce::String materialName (Material::Kind k);
/** the brightness of a material's pattern at a place on it (m; about 1, its joints dark) */
float surfacePattern (const Material& m, float u, float v) noexcept;

/** the renderer: triangles are collected (transformed, clipped, binned into bands of rows), then finish()
    rasterises the bands on several threads (depth first, then every visible pixel shaded once), textures,
    fog, film grain and a vignette; the result in greys. */
class Raster
{
public:
    Raster();
    ~Raster();

    void setSize (int w, int h);
    int width() const noexcept { return w; }
    int height() const noexcept { return h; }

    /** eye position, yaw (degrees, positive = turned to the left, like the azimuth), pitch (degrees, up),
        horizontal field of view (degrees) */
    void setCamera (V3 eye, float yawDeg, float pitchDeg, float fovDeg);
    /** starts a frame: fog tone (0..1) and how far until it is half fog (m); grain amount (0..1), frame number */
    void begin (float fogTone, float fogDistance, float grain, uint32_t frame);

    /** "Licht aus": the room lit only by these lamps (the sounding pipes, the flashes of knocks) and a faint
        'ambient' rest of the usual light. Per pixel, by the surface's facing and the lamp's distance (no
        shadows). Call after setCamera; no lamps and ambient 1 = the usual light. */
    struct Lamp { V3 at; float power = 1.0f, reach = 3.0f; float r = 1.0f, g = 1.0f, b = 1.0f; };   // (r, g, b: its colour)
    static constexpr int kMaxLamps = 24;
    void setLamps (const std::vector<Lamp>& lamps, float ambient);
    bool darkNow() const noexcept { return dark; }
    float ambientNow() const noexcept { return ambient; }
    /** the lamps in view space, kMaxLamps at most: x, y, z, power, 1 / reach^2, and the colour as the change
        from white of the same brightness (r - 1, g - 1, b - 1: 0 = white) each */
    const std::vector<float>& lampsInView() const noexcept { return lampsV; }
    /** the focal length in pixels, per pixel of width (the graphics card works out its own pixels from it) */
    float focalPerWidth() const noexcept { return focal / (float) juce::jmax (1, w); }

    /** the look beyond the light (after setCamera: the ripples are turned into view space) */
    void setLook (const Look& l);
    /** where the light of the room comes from (the sun of the time of day); kept for every later camera */
    void setLightDir (V3 towardsLight) noexcept { sunDir = normalised (towardsLight); lightDir = sunDir; }
    V3 lightDirNow() const noexcept { return sunDir; }
    /** for the graphics card: the tint as the change from 1 (3), wear, piece size, ripple amount, number of ripples,
        and per ripple x, y, z (view space), age, strength */
    void lookForGpu (float* tint3, float* look4, float* ripples20) const noexcept;
    float skyNow() const noexcept { return look.sky; }
    /** a material slot (0..31) used by the triangles below */
    void setMaterial (int slot, const Material& m);

    struct Vert { V3 p; V3 n; float u = 0, v = 0; };
    /** a triangle; n = vertex normals (smooth) or all the face normal. tone multiplies the material's;
        emissive brightens (a sounding pipe). */
    void triangle (const Vert& a, const Vert& b, const Vert& c, int slot, float tone = 1.0f, float emissive = 0.0f);
    /** a flat triangle with texture coordinates taken from the world (by its facing): loaded models */
    void flatTriangle (V3 a, V3 b, V3 c, int slot, float tone, float emissive = 0.0f);

    // ---- the 360° picture (Pano360): one frame's triangles recorded as they are given (in the room), drawn
    //      again later from six cameras around the eye
    struct Call { Vert a, b, c; int slot; float tone, emissive; };
    /** while set, every triangle given is also appended here (before any culling); null = off */
    void setRecording (std::vector<Call>* to) noexcept { recording = to; }
    /** all around: viewDepth gives the distance from the eye (nothing is left out for lying behind the view) */
    void setAllAround (bool on) noexcept { allAround = on; }
    /** a camera by its axes (any direction, straight up and down too); fov over the width */
    void setCameraBasis (V3 eye, V3 right, V3 fwd, float fovDeg);
    /** the same by the tangent of half the view's width, without the usual limits (a headset's eye, which may be
        wider than 120 degrees); the view's height follows from the picture's size */
    void setCameraTan (V3 eye, V3 right, V3 fwd, float tanHalfWidth);
    /** one face of a panorama: no vignette, fog by the true distance, the dark vault by the ray's elevation
        (so the six faces meet without a seam) */
    void setPanoFace (bool on) noexcept { panoFace = on; }
    const std::array<Material, 32>& materials() const noexcept { return mats; }
    void setMaterials (const std::array<Material, 32>& m) noexcept { mats = m; }
    float grainNow() const noexcept { return grain; }

    /** "Schaerfentiefe": sharp at this distance (m), the rest blurred the more the further from it (0 = off) */
    void setFocus (float distance, float amount) noexcept { focusInv = 1.0f / juce::jmax (0.2f, distance); focusAmt = amount; }
    /** "Bild unscharf": every pixel at least this far out of focus (0..1), and the widest blur 2.5 times wider */
    void setUnsharp (float amount) noexcept { unsharp = amount; }
    float unsharpNow() const noexcept { return unsharp; }
    static float dofMaxR (int width, float unsharpAmt) noexcept { return kDofMaxR * (float) width * (1.0f + 1.5f * unsharpAmt); }
    /** the blur's widest radius, pixels per pixel of width */
    static constexpr float kDofMaxR = 0.012f;
    /** rasterises and shades everything, writes the image */
    void finish();
    /** the rays and trails added to the finished picture (as LightGpu does) */
    void addLight (const LightFrame&);
    /** 1 / depth of every pixel, for LightGpu */
    void depthsFor (LightFrame& f) const { f.depth = zbuf; f.w = w; f.h = h; }
    /** half the view's width and height at one metre */
    void viewTan (float& x, float& y) const noexcept { x = 0.5f * (float) w / focal; y = 0.5f * (float) h / focal; }
    /** a room point (or a direction) as the eye sees it: right, up, ahead */
    V3 inView (V3 p) const noexcept { return dirInView (p - eye); }
    V3 dirInView (V3 d) const noexcept { return { dot (d, right), dot (d, up), dot (d, fwd) }; }
    /** only the depths (for depthAt): when the graphics card draws the picture */
    void finishDepth();
    /** the frame's triangles for the graphics card - per vertex 12 numbers: x, y (-1 .. 1, y up), 1 / depth,
        brightness, u, v, emission, tone, material slot, the face normal (view space) - and per slot 4: kind, tone, roughness,
        how much of it has dissolved */
    void exportGpu (std::vector<float>& verts, std::array<float, 32 * 4>& materials) const;
    float fogToneNow() const noexcept { return fogTone; }
    float fogInvNow() const noexcept { return fogInv; }

    /** screen point of a room point (false if behind the near plane) */
    bool project (V3 p, float& sx, float& sy, float& depth) const noexcept;
    /** the camera as last set: where it is, where it looks */
    V3 cameraEye() const noexcept { return eye; }
    V3 cameraFwd() const noexcept { return fwd; }
    V3 cameraRight() const noexcept { return right; }
    V3 cameraUp() const noexcept { return up; }
    /** depth stored at a pixel after finish() (0 = nothing there) */
    float depthAt (int x, int y) const noexcept;
    /** distance from the eye to a point, along the view (negative = behind) */
    float viewDepth (V3 p) const noexcept;
    V3 eyePos() const noexcept { return eye; }

    const juce::Image& image() const noexcept { return img; }
    int trianglesDrawn = 0;
    float rasterMs = 0.0f, shadeMs = 0.0f;       // the last frame, for tuning
    int workerCount() const noexcept { return (int) workers.size(); }

private:
    struct VV { float x, y, z; float b, u, v, e; };       // view space + attributes (brightness, texture, emission)
    struct ST                                              // a screen triangle, ready to rasterise
    {
        float x[3], y[3], iz[3], b[3], uz[3], vz[3], e[3];
        float n[3];                                        // the face's normal in view space (towards the eye)
        int minY, maxY;
        uint8_t slot;
        float tone;
    };
    VV toView (V3 p) const noexcept;
    float light (V3 p, V3 n, const Material& m) const noexcept;
    void emitClipped (const VV* v, int n, int slot, float tone, const float* nrm);
    void rasterBand (int band);
    void shadeBand (int band);
    void dofBand (int band);
    float focusInv = 0.0f, focusAmt = 0.0f, unsharp = 0.0f;
    std::vector<uint32_t> pixDof;
    void runParallel (int jobs, const std::function<void (int)>& fn);

    int w = 0, h = 0;
    juce::Image img;
    std::vector<uint32_t> pix;
    std::vector<float> zbuf, gu, gv, gb, ge, gt;           // per pixel: 1/depth, texture u/v, brightness, emission, tone
    std::vector<uint8_t> gm;                               // material slot
    std::vector<int> gi;                                   // the triangle (its normal, for the lamps)
    bool dark = false;
    float ambient = 1.0f;
    std::vector<float> lampsV;
    Look look;
    float ripV[Look::kMaxRipples * 5] {};      // the ripples in view space: x, y, z, age, strength
    int ripN = 0;
    V3 sunDir = normalised ({ 0.35f, -0.25f, 0.9f });      // (as before)
    std::vector<ST> tris;
    static constexpr int kBandRows = 8;             // (a band and its buffers stay in the cache while it is drawn and shaded)
    std::vector<std::vector<int>> bins;
    std::array<Material, 32> mats {};
    V3 eye, right, up, fwd;
    float focal = 1.0f, fogTone = 0.1f, fogInv = 0.02f, grain = 0.1f;
    uint32_t frameNo = 0;
    bool depthOnly = false;
    V3 lightDir;
    std::vector<Call>* recording = nullptr;
    bool allAround = false, panoFace = false;

    // a few worker threads (the message thread works too)
    std::vector<std::thread> workers;
    std::mutex mx;
    std::condition_variable cvWork, cvDone;
    const std::function<void (int)>* job = nullptr;
    int jobCount = 0, generation = 0, busy = 0;
    std::atomic<int> nextJob { 0 };
    bool quit = false;
    void workerLoop();
};
} // namespace rysum
