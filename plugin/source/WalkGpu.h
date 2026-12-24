#pragma once

#include "Walk3D.h"
#include "FieldGpu.h"
#include "VrXr.h"
#include "GlitchGpu.h"
#include "PhotoGpu.h"
#include "LightGpu.h"
#include <juce_opengl/juce_opengl.h>
#include <thread>

namespace rysum
{
/** the shaders of the 3D view's picture (the 360 degree faces use them too: uPano) */
const char* walkVertexShader();
const char* walkFragmentShader();

/** one frame of the 3D view for the graphics card: the triangles the Raster has prepared (projected, lit,
    clipped), the materials, fog and grain. Built on the message thread. */
struct GpuFrame
{
    std::vector<float> verts;                    // GpuPicture::kFloats per vertex
    std::array<float, 32 * 4> mats {};           // per slot: kind, tone, roughness, 0
    float fogTone = 0.07f, fogInv = 0.02f, grain = 0.12f;
    uint32_t frameNo = 0;
    // "Licht aus": the lamps (Raster::lampsInView: 5 numbers each), what is left of the usual light, and the
    // focal length per pixel of width (to find each pixel's place in the room)
    bool dark = false;
    float ambient = 1.0f, focalPerWidth = 1.0f;
    std::vector<float> lamps;
    // the look (Raster::lookForGpu): the tint as the change from 1, wear / piece size / ripple amount / count, ripples
    float tint[3] {}, look[4] {};
    float focus[3] {};                           // depth of field: 1 / the sharp distance, amount (0 = off); "Bild unscharf" 0..1
    // the surfaces' relief (0 = the patterns alone, as the processor draws them) and what its light needs: towards the
    // light as the eye sees it, the eye in the room, the room's outline (none with a model) and height
    float relief = 0.0f, height = 6.0f;
    V3 key { 0, 0, -1 }, eye, right { 1, 0, 0 }, up { 0, 0, 1 }, fwd { 0, 1, 0 };
    std::array<float, 48> walls {};
    int numWalls = 0;
    float sky = 0.0f;                            // an open Saal: the sky's brightness
    std::array<float, 20> ripples {};
    // over the picture: the glow of the sounding pipes (per vertex x, y, u, v, strength: six vertices a glow),
    // and lines (the outline of the room behind a model; per vertex x, y)
    std::vector<float> glows, lines;
    // the light in the air (rays, trails)
    LightFrame air;
    // "Glitch" (Glitch.h): over the finished picture, glows and bands of light included
    glitch::Frame glitch;
    // "Fotoreal": this frame as a photograph instead of the print (the triangles above are then only needed until
    // the card has shown that it can)
    PhotoFrame photo;
    void addGlow (float x, float y, float rx, float ry, float strength);
    // a test: the same frame as the processor drew it - the card's picture is read back and compared
    juce::Image compareWith;
    juce::File compareDir;
};

/** something to read in the headset (a wheel of choices, a message): a picture on a board in the Saal, over
    everything else; its corners as each eye sees them (x, y, z, w: top left, top right, bottom left, bottom right) */
struct VrPanel
{
    enum { wheel = 0, message, help, kNum };
    juce::Image image;                           // (never painted into again once it is handed over)
    uint32_t serial = 0;                         // another number = another picture
    float clip[2][16] {};
    bool on = false;
};

/** a frame for the headset: each eye's picture, prepared as the window's is (seen from that eye, in an even view
    around its own, tanH x tanV to either side), and the eyes' own views: that part of it is what the headset gets */
struct VrFrame
{
    GpuFrame eye[2];
    vr::View used[2];
    float tanH = 1.0f, tanV = 1.0f;
    // "Fotoreal": eye[].photo; the Klangfeld: field[] instead of the scene. The window then shows what the left eye
    // sees, as wide as its own view is (tangent of its half width)
    bool isField = false;
    FieldGpuFrame field[2];
    float windowTan = 1.0f;
    VrPanel panels[VrPanel::kNum];
    float dim[2] { 1.0f, 1.0f };                 // (an eye made darker on purpose; the print's is in its light already)
    bool valid = false;
    // (unsettling on purpose: the pictures are old or late, and are shown as if seen from where the head is now -
    // the runtime cannot set them right)
    bool claimNow = false;
};

/** The 3D view's picture drawn by the graphics card (OpenGL 3.2). The processor still prepares the triangles;
    the card fills the pixels - the patterns of the surfaces, fog, grain and the grey of the print are the same
    formulas as Raster's, as a shader. The view's writing, glows and controls are drawn over it by JUCE. */
class GpuPicture : private juce::OpenGLRenderer
{
public:
    static constexpr int kFloats = 12;           // x, y (-1 .. 1), 1 / depth, brightness, u, v, emission, tone, slot, normal (3)

    GpuPicture();
    ~GpuPicture() override;

    void attachTo (juce::Component&);
    void detach();
    /** Windows: the card draws into a window of its own laid over the view. It is meant to let the mouse through
        to the plugin's window, but on some computers it took every click (and with it the keyboard: only the
        walking keys, read directly, still worked). Disabled, Windows hands its mouse input to the window below
        and never gives it the keyboard. Called every frame (the window is made anew when the view moves to
        another window, e.g. full screen). */
    static void letInputThrough (juce::Component& view);
    bool isAttached() const { return context.isAttached(); }
    /** the context exists and the shader compiled: frames are being drawn */
    bool isReady() const noexcept { return ready.load(); }
    /** the card (or its driver) cannot do it: the view goes back to the processor's picture */
    bool hasFailed() const noexcept { return failed.load(); }
    juce::String failure() const;
    /** the card's name (once ready) */
    juce::String cardName() const;
    double renderingScale() const { return context.getRenderingScale(); }

    /** the next frame to draw (message thread); its memory is swapped with the one drawn before */
    void submit (GpuFrame& frame);
    /** the Klangfeld instead of the scene (its passes in this context: FieldGpu); a scene submitted afterwards
        takes the picture back */
    void submitField (FieldGpuFrame& frame);
    /** the Klangfeld's passes compiled (else the processor draws the Klangfeld) */
    bool fieldReady() const noexcept { return fieldOk.load(); }

    /** "Fotoreal": its shaders compiled and a picture drawn / the card cannot do it (photoWhy: the reason) */
    bool photoLive() const noexcept { return photoOk.load(); }
    bool photoFailed() const noexcept { return photoBad.load(); }
    juce::String photoWhy() const;
    /** the card's time for a photograph (ms, 0 = not measured) and the resolution it draws at (1 = the screen's) */
    float photoMs() const noexcept { return photoTime.load(); }
    float photoScale() const noexcept { return photoRes.load(); }

    // ---- VR (OpenXR): the session lives on this context's thread; while it runs, the headset sets the pace
    /** wanted on (the session is started by the next frame) or off */
    void setVr (bool on);
    bool vrWanted() const noexcept { return vrWant.load(); }
    /** the headset takes pictures */
    bool vrLive() const noexcept { return vrRunning.load(); }
    /** it could not start, or it ended (vrStatus says why) */
    bool vrFailed() const noexcept { return vrFail.load(); }
    /** what happened last (an error, or the runtime's name) */
    juce::String vrStatus() const;
    /** where the eyes and the head are (for the next picture) */
    vr::Located vrLatest() const { return xr.latest(); }
    /** the headset's pictures per second (0 = not known) */
    float vrRefresh() const noexcept { return vrHz.load(); }
    /** a controller trembles (0 = left, 1 = right) */
    void vrPulse (int hand, float strength, float seconds) { xr.pulse (hand, strength, seconds); }
    /** the next frame for the headset (message thread; swapped like submit) */
    void submitVr (VrFrame& frame);
    /** the headset gets something the window's own frame does not have: the window shows that */
    bool vrMirrors() const noexcept { return vrMirrorNow.load(); }
    /** pictures the card has drawn per second (measured over the last second) */
    float framesPerSecond() const noexcept { return fps.load(); }

private:
    void newOpenGLContextCreated() override;
    void renderOpenGL() override;
    void openGLContextClosing() override;
    void compare (const GpuFrame&, int w, int h);

    juce::OpenGLContext context;
    std::unique_ptr<juce::OpenGLShaderProgram> program, overProgram, panelProgram;
    unsigned panelVao = 0, panelVbo = 0, panelTex[VrPanel::kNum] {};
    uint32_t panelSerial[VrPanel::kNum] {};
    void drawPanels (int eye);
    void dropPanels();
    unsigned int vao = 0, vbo = 0, overVao = 0, overVbo = 0;
    int uMat = -1, uFog = -1, uView = -1, uFrame = -1, uOverMode = -1, uDark = -1, uLamp = -1, uLampR = -1, uLampN = -1;
    int uLampC = -1, uTint = -1, uLook = -1, uRip = -1, uRipS = -1, uFocus = -1, uSky = -1, uRelief = -1;
    std::unique_ptr<juce::OpenGLShaderProgram> dofProgram;
    int uDofImg = -1, uDofSize = -1, uDofMaxR = -1;
    unsigned int fbo = 0, fboTex = 0, fboDepth = 0;
    int fboW = 0, fboH = 0;
    bool ensureFbo (int w, int h);
    void drawOver (const GpuFrame&);
    /** one picture into the framebuffer bound now (w x h), without what goes over it (drawOver); depth of field
        only for the window's */
    void drawScene (const GpuFrame& f, int w, int h, bool allowDof);
    void vrStep();
    vr::Session xr;
    std::atomic<bool> vrWant { false }, vrRunning { false }, vrFail { false };
    std::atomic<float> vrHz { 0.0f };
    std::atomic<bool> vrMirrorNow { false };
    bool vrGaveUp = false, vrSwapOff = false;
    // (starting the runtime can take seconds, and this thread may hold the message thread's lock: on a thread of its own)
    std::thread vrPrep;
    std::atomic<int> vrPrepState { 0 };          // 0 = not begun, 1 = running, 2 = done well, 3 = failed
    std::string vrPrepWhy;
    void vrJoinPrep();
    VrFrame vrPending, vrDrawing;                // (vrPending: under the lock)
    bool vrHave = false;
    juce::String vrMsg;                          // (under the lock)
    unsigned int vrFbo[2] {}, vrTex[2] {}, vrDepth = 0, vrOut = 0;      // (each eye's even picture; the headset's texture)
    int vrPicW = 0, vrPicH = 0;
    bool ensureVrPictures (int w, int h);
    void dropVrPictures();
    juce::CriticalSection lock;
    GpuFrame pending, drawing;                   // (pending: under the lock)
    bool havePending = false;
    std::atomic<bool> ready { false }, failed { false };
    FieldGpu field;
    MaterialMaps materials;                      // (the print's and the photograph's)
    PhotoGpu photo;
    LightGpu light;
    bool photoMade = false;
    int photoIdle = 0;                           // (pictures since the photograph was last wanted)
    std::atomic<bool> photoOk { false }, photoBad { false };
    std::atomic<float> photoTime { 0.0f }, photoRes { 1.0f };
    juce::String photoText;                      // (under the lock)
    /** the frame as a photograph; false: not possible (or not wanted), the print is to be drawn */
    bool drawPhoto (const GpuFrame&, int w, int h, int eye = -1);
    /** in the headset something the window's own frame does not have (Fotoreal, the Klangfeld): the window shows it */
    bool vrMirror = false;
    void mirrorVr (int w, int h);
    void dimAll (float to);
    FieldGpu fieldEye[2];                        // (made when the headset first wants the Klangfeld)
    glitch::Gpu glitchGpu, glitchVr[2];         // (the window's and each eye's: every one its own last picture)
    FieldGpuFrame fieldPending, fieldDrawing;    // (fieldPending: under the lock)
    bool fieldHavePending = false;
    std::atomic<bool> fieldMode { false }, fieldOk { false };
    void renderField (double t0);
    std::atomic<float> lastMs { 0.0f }, fps { 0.0f };
    int fpsCount = 0;
    double fpsSince = 0.0;
    std::atomic<int> compared { 0 };
    juce::String failText, card;                 // (under the lock)
};
} // namespace rysum
