#pragma once

#include "PluginProcessor.h"
#include "Theme.h"
#include "Walk3D.h"
#include "WalkGpu.h"
#include "VrMath.h"
#include "Glitch.h"
#include <deque>

namespace rysum::ui
{
class FieldView;
/** "Begehen": the Saal in 3D, walked with WASD and the mouse (and a jump). The camera is the listener: where you
    stand and where you look is what you hear (the pipes float where Ambisonics places them). A room model (OBJ)
    can be loaded: it is seen, its walls stop you and its floors carry you, and - unless switched off - it is heard
    (pipes behind its walls come around them, the late reverb is ray-traced through it). The Saal's shoebox stays
    underneath: its floor and ceiling close an open model, it gives the early reflections and the size.
    Every surface of the Saal can be of its own material: point at it and press M.
    The player's hands: E a shockwave, Q (held) carries the pipe under the cross and throws it, F (held) holds
    everything still, R calls the pipes home, C claps, a click knocks on a pipe. */
class WalkView : public juce::Component, private juce::Timer
{
public:
    explicit WalkView (RysumProcessor&);
    ~WalkView() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool) override;
    void focusLost (FocusChangeType) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    std::function<void()> onBack;
    /** set by the editor: the abstract view of the Saal and its sound field ("Klangfeld") */
    /** "Klangfeld" (the parameter fieldOn): the picture is the abstract one of the sound field (FieldView) instead
        of the Saal's; walking, looking, the cross, the hands and the map stay as they are */
    bool fieldOn() const;
    /** "Fotoreal" (the parameter lookPhoto): the 3D Saal as a photograph, drawn by the graphics card (PhotoGpu) */
    bool photoOn() const;
    /** tests: one frame of the Klangfeld from the processor (the scene's bookkeeping as well); its picture */
    void fieldFrameForTest (double dt);
    const juce::Image& fieldPictureForTest() const;
    float fieldMsForTest() const;
    /** Konzert: listening to someone, one only walks and looks - the hands, the room model and the
        Saal's settings are the player's (on while listening; always in the listener app) */
    bool isSpectator() const noexcept;
    void setAlwaysSpectator (bool on) { alwaysSpectator = on; refreshSpectator(); }
    /** "Immersiv": only the picture - no buttons, no writing, no map - over the whole window, and the mouse looks
        around without a button held (the pointer is hidden and kept in the view). Esc, I or losing the keyboard
        leaves it. */
    void setImmersive (bool on);
    bool isImmersive() const noexcept { return immersive; }
    void toggleImmersive();
    /** set by the editor: makes room before the immersive view starts (the full screen); true = the window
        changed, the view starts a moment later */
    std::function<bool()> prepareImmersive;
    /** set by the editor: true = other windows are open, the immersive view stays when the keyboard goes to one of
        them. Esc then first gives the pointer back (a click takes it again), a second Esc leaves the view. */
    std::function<bool()> staysWhenAway;
    bool pointerFree() const noexcept { return mouseFree; }
    void freePointer (bool on);
    /** set by the editor: the immersive view went on / off (it fills the whole window while on) */
    std::function<void (bool)> onImmersive;
    /** for the tests: one step of the walk without a timer (dt in seconds, keys as if held) */
    void stepForTest (double dt, bool fwd, bool back, bool left, bool right, float turnDeg);
    /** tests: stand at an offset from the listener's place (held inside the walls like walking), looking along yaw */
    void setPoseForTest (float x, float y, float yawDeg) { px = x; py = y; yaw = yawT = yawDeg; pitch = pitchT = 0.0f; vx = vy = vz = 0.0f; keepInside(); pushPose(); }
    void setPitchForTest (float pitchDeg) { pitch = pitchT = pitchDeg; pushPose(); }
    /** tests: the smooth walk of the timer for dt seconds with these keys held */
    void advanceForTest (double dt, bool fwd, bool bwd, bool left, bool right, bool jump, bool fast = false) { advance (dt, fwd, bwd, left, right, 0.0f, fast, jump); }
    /** tests: flying and through the walls; X held (down while flying); the feet's height */
    void setFlyingForTest (bool on) { setFlying (on); }
    void setNoclipForTest (bool on) { setNoclip (on); }
    void setDownForTest (bool on) { downHeld = on; }
    /** tests: VR without a headset - these views stand for it (valid = false: off again); what the eyes got */
    void setVrViewForTest (const vr::Located& v) { if (! vrTestView.valid || ! v.valid) vrAnchored = false; vrTestView = v; if (! v.valid) { vrNow = false; pushPose(); } }
    const VrFrame& vrFrameForTest() const noexcept { return vrFrame; }
    /** tests: VR through a real runtime (tests/FakeHeadset.cpp): the button, and whether the headset takes pictures */
    void setVrForTest (bool on) { setVr (on); }
    bool vrLiveForTest() const { return vrNow; }
    juce::String vrCostForTest() const { return gpu != nullptr ? juce::String (gpu->framesPerSecond(), 0) + " pictures/s, photograph " + juce::String (gpu->photoMs(), 1) + " ms at " + juce::String (juce::roundToInt (100.0f * gpu->photoScale())) + " %" : juce::String(); }
    juce::String vrSaidForTest() const { return vrShownMsg; }
    float vrEyesMsForTest() const noexcept { return vrEyesMs; }
    /** tests: one frame of the controllers (as the timer reads them); a hand's pipe; what the hand holds */
    void vrPadForTest (double dt) { const auto p = readVrPad(); advance (dt, p.f, p.b, p.l, p.r, 0.0f, p.fast, p.up); vrHandsStep (dt); updateActions (false, false); }
    int vrHandStopForTest (int h) const noexcept { return vrHands[h].stop; }
    int vrHandKeyForTest (int h) const noexcept { return vrHands[h].key; }
    int vrHeldKeyForTest (int h) const noexcept { return vrGrabHand == h ? heldKey : vrHands[h].key2; }
    int vrHeldForTest (int h) const noexcept { return vrGrabHand == h ? heldStop : vrHands[h].stop2; }
    int vrWheelForTest() const noexcept { return (int) vrWheel; }
    int vrWheelPickForTest() const noexcept { return vrWheelPick; }
    int vrBuzzesForTest() const noexcept { return vrBuzzes; }
    bool vrMagnetForTest() const noexcept { return vrMagHand >= 0; }
    bool vrOrganForTest() const noexcept { return vrOrgan.on && ! vrOrgan.from.empty(); }
    int vrBowForTest() const noexcept { return bowStop_; }
    juce::String saidForTest() const { return status; }
    /** tests (pictures): a wheel held open with this choice, the list of the controls */
    void vrShowForTest (int wheel, int pick, bool help) { if (wheel > 0) { vrOpenWheel ((VrWheel) wheel, 0); vrWheelPick = pick; vrWheelPickAt = vrClock + 1.0e6; } else vrWheel = VrWheel::none; vrHelp = help; }
    int heldStopForTest() const noexcept { return heldStop; }
    float yawForTest() const noexcept { return yaw; }
    vr::Anchor vrAnchorForTest() const noexcept { return vrAnchor; }
    /** tests: the unsettling effects on a clock of their own (ms; < 0 = the real one); each eye's camera and view
        (tangent of half its width) as last drawn; the calm switch; the panel */
    void setSickClockForTest (double ms) { sickClock = ms; }
    vr::Cam vrEyeCamForTest (int e) const noexcept { return vrEyeCam[e]; }
    float vrEyeTanForTest (int e) const noexcept { return vrEyeTan[e]; }
    void vrCalmForTest() { sickCalm(); }
    /** the pipe drawn in the last frame nearest to a point (its middle; the stop, -1 = none) */
    int anyPipeForTest (V3& c, V3 near) const
    {
        int found = -1;
        float best = 1.0e30f;
        for (int s = 0; s < kNumStops; ++s)
            for (int k = 0; k < kNumKeys; ++k)
            {
                const auto& sh = shown[(size_t) s][(size_t) k];
                const float d = dot (sh.c - near, sh.c - near);
                if (sh.on && d < best) { best = d; c = sh.c; found = s; }
            }
        return found;
    }
    float heightForTest() const noexcept { return fz; }
    float lookYawForTest() const noexcept { return yawT; }
    /** tests: the surface the cross points at (-1 = none), and M */
    int aimForTest() const noexcept { return aimSurf; }
    void cycleMaterialForTest() { cycleMaterial(); }
    void loadModelForTest (const juce::File& f) { loadModel (f); }
    void loadBuiltInRoomForTest (int index) { loadBuiltInRoom (index); }
    void setDarkForTest (bool on) { setDark (on); }
    // ---- the player's actions (the keys; also for the tests)
    /** E: a burst that pushes every pipe away from you (strength 1 = the usual one) */
    void shock (float strength = 1.0f);
    /** R: every pipe flies back to its place in the organ */
    void callHome();
    /** "Alles zuruecksetzen": nothing chosen, pinned, paused or left behind; every pipe flies home, whole again */
    void resetView();
    /** C: a hand clap where you stand */
    void clap();
    /** a click: the pipe at this point of the view is knocked and rings; false = no pipe there */
    bool strikeAt (juce::Point<float> at, float strength = 1.0f);
    /** Q down: take the pipe under the cross; Q up: throw it (fast = harder) */
    void setGrab (bool on, bool fast = false);
    /** F: while on, everything that moves stands still */
    void setFreeze (bool on);
    // ---- arranging the pipes: choosing some, formations, layouts (F1 to F8), undo, the magnet, the sweep
    /** Ctrl+click: one pipe into the choice or out of it (toggle) / only into it */
    void selectPipe (int stop, int key, bool toggle = true);
    /** Ctrl+double-click: all pipes of a stop */
    void selectRegister (int stop);
    void clearSelection();
    int selectedCount() const noexcept;
    bool isSelected (int stop, int key) const noexcept { return stop >= 0 && stop < kNumStops && key >= 0 && key < kNumKeys && ((sel[(size_t) stop] >> key) & 1u) != 0u; }
    /** 1 row, 2 circle around you, 3 spiral, 4 grid, 5 scattered: the chosen pipes (none chosen: all of the
        pulled stops) fly there and stay; false = no pipe to move */
    bool formation (int kind);
    /** the pipes a formation arranges: the chosen ones, else all of the pulled stops; low to high */
    struct ArrangeItem { int s, k; float pitch; };
    std::vector<ArrangeItem> arrangeItems() const;
    /** Ctrl+F1..F8 / F1..F8: where the pipes stand now, kept (with the project) / brought back */
    bool storeLayout (int slot);
    bool recallLayout (int slot);
    /** Ctrl+Z: the pipes back to where they stood before the last shock, throw, call, formation, layout or magnet */
    bool undo();
    int undoDepth() const noexcept { return (int) undoStack.size(); }
    /** the right mouse button held: +1 draws the pipes to a point ahead of you, -1 (Shift) drives them away, 0 off */
    void setMagnet (int mode);
    /** Alt+drag: every pipe the pointer passes from 'from' to 'to' is knocked (once); how many */
    int sweepTo (juce::Point<float> from, juce::Point<float> to, float strength);
    // ---- more hands: setting a pipe down, pinning, sounding a pipe, the whirlwind, time
    /** the right mouse button while a pipe is in the hand: it is set down where the cross points (on the floor,
        against a wall, or in the air at the hand's distance) and stays */
    bool setDown();
    /** the middle mouse button: the pipe stays where it is, whatever pushes it (again: free) */
    bool togglePin (int stop, int key);
    /** the mouse held on a pipe: it sounds as long as it is held */
    bool bowStart (int stop, int key);
    void bowStop();
    /** T: a whirlwind where the cross points, for a few seconds */
    void whirl (float strength = 1.0f, const V3* there = nullptr);      // (there: where, else at the cross)
    /** P: everything that moves stands still until P again; Z held: slow motion */
    void setPause (bool on);
    void setSlow (bool on);
    // ---- the room
    /** Ctrl+wheel: the Saal larger or smaller (its "Groesse"); false with a room model loaded */
    bool scaleRoom (float factor);
    /** Alt+M: every surface of the Saal gets the next material of the one under the cross */
    bool materialAll();
    /** K: a lantern where the cross points (the light off: it lights the room); Shift+K: the nearest one
        taken away; Ctrl+K: all of them */
    bool placeLantern();
    bool removeLantern();
    void clearLanterns();
    /** H: the ears stay where you stand now while you walk on and watch; H again: back */
    void leaveEars (bool on);
    // ---- the controls of this computer (Documents/Rysum/Steuerung.xml): mouse speed, upside-down mouse, walking pace
    struct Controls { float mouse = 1.0f, walk = 1.0f; bool invertY = false; };
    static Controls controls();
    static void setControls (const Controls&);
    /** tests: hold Tab (all the keys shown) */
    void setHelpForTest (bool on) { helpHeld = on; repaint(); }
    /** tests: what the timer does for the actions (the hand's place, a pipe taken once its stop hovers) */
    void updateActionsForTest() { updateActions (heldStop >= 0, frozen); }
    /** tests: the pipe under the cross (-1 = none), from the last frame drawn */
    int aimStopForTest() const noexcept { return aimStop; }
    int aimKeyForTest() const noexcept { return aimKey; }
    /** tests: a fixed resolution (no adapting to the frame time); how long the last frame took */
    void setTestMode (bool on) { testMode = on; if (on) { resScale = 1.0f; resLevel = 0; } }
    /** filming (RysumVideo): the picture alone - no controls, no cross, no text -, no timer of its own, and
        what moves by itself (light, air, lanterns) on the film's clock, so every take looks the same */
    void setFilmMode (bool on);
    /** the film's clock: milliseconds since the film began (< 0 = the computer's clock) */
    void setFilmClock (double ms) { filmMs = ms; }
    /** the film's camera anywhere in the Saal: x across, y along (metres from the Saal's corner), z the eyes'
        height above the floor, looking along yaw (0 = along the Saal, +90 = to the left) and pitch (up), fov
        the view's width in degrees. The ears go with it (the listener is the camera). */
    void setFilmCamera (float x, float y, float z, float yawDeg, float pitchDeg, float fovDeg);
    /** (RysumVideo, takes) the camera as offsets from the listener's place, as a take records it */
    void setFilmPose (float px, float py, float pz, float yawDeg, float pitchDeg, float fovDeg);
    /** a take (F9): starts or stops recording the performance (for RysumVideo --take) */
    void toggleTake();
    /** (RysumVideo, takes) the performer seen from outside: its figure where it stood (offsets as above) */
    void setFilmFigure (bool on, float px = 0.0f, float py = 0.0f, float pz = 0.0f, float yawDeg = 0.0f);
    /** filming (RysumVideo --score): the frame as "Fotoreal" gives it to the graphics card, with its rays and trails
        (air); focus > 0: the sharp distance in metres, else what the middle of the view shows */
    const PhotoFrame& filmPhoto (LightFrame& air, float focus);
    /** filming: one frame of the Klangfeld, its light gathered 'width' pixels wide, 'gain' times as bright */
    const juce::Image& filmField (double dt, int width, float gain = 1.0f);
    /** filming: where a pipe was in the last frame (false: not drawn) */
    bool filmPipe (int stop, int key, V3& at) const
    {
        const auto& sh = shown[(size_t) stop][(size_t) key];
        at = sh.c;
        return sh.on;
    }
    /** filming: the Saal now, and where the pipes drawn in the last frame are (false: none drawn) */
    RoomParams filmRoom() const { return roomNow(); }
    bool filmPipeBounds (V3& lo, V3& hi) const
    {
        bool any = false;
        for (int s = 0; s < kNumStops; ++s)
            for (int k = 0; k < kNumKeys; ++k)
            {
                const auto& sh = shown[(size_t) s][(size_t) k];
                if (! sh.on) continue;
                if (! any) { lo = hi = sh.c; any = true; }
                lo = { juce::jmin (lo.x, sh.c.x), juce::jmin (lo.y, sh.c.y), juce::jmin (lo.z, sh.c.z) };
                hi = { juce::jmax (hi.x, sh.c.x), juce::jmax (hi.y, sh.c.y), juce::jmax (hi.z, sh.c.z) };
            }
        return any;
    }
    float frameMs() const noexcept { return lastFrameMs; }
    float geometryMs() const noexcept { return geoMs; }
    juce::String renderSize() const { return juce::String (rast.width()) + " x " + juce::String (rast.height()) + rysum::tr(" (Stufe ") + juce::String (resLevel) + ")"; }
    int renderWidth() const noexcept { return rast.width(); }
    // ---- who draws the picture: the graphics card (OpenGL) or the processor
    /** the choice of this machine (Documents/Rysum/Grafik.xml; the environment variable RYSUM_GPU = 0 / 1
        overrides it). G in the view switches. */
    static bool gpuWanted();
    static void setGpuWanted (bool);
    /** the card is drawing right now */
    bool gpuOn() const noexcept { return gpu != nullptr && gpu->isReady() && ! gpu->hasFailed(); }
    /** while something of the window lies over the view (the card's picture is a window of its own and would
        cover it): the processor draws */
    void setGpuBlocked (bool b) { gpuBlocked = b; }
    /** "Grafikkarte (name), 0.4 ms" / "Prozessor ..." */
    juce::String pictureInfo() const;
    /** writing the window wants shown over the view while the card draws (the readout) */
    juce::String overText;
    juce::String renderStats() const { return "raster + shade " + juce::String (rast.rasterMs, 1) + " ms, " + juce::String (rast.workerCount()) + " workers, " + juce::String (rast.trianglesDrawn) + " triangles"; }

private:
    enum Slot { kSlotWall = 0, kSlotFloor, kSlotCeiling, kSlotModel, kSlotMetal, kSlotDark, kSlotWood, kSlotGlass, kSlotWall0 = 8,
                kSlotVelvet = kSlotWall0 + 12, kSlotMarble, kSlotLeather, kSlotShade,      // (a model's surfaces that say what they are: MeshLook)
                kSlotPaint0 = 24, kSlotShell = 30 };      // (kSlotPaint0 + m: the brush's material m, m < kNumSurfMaterials)   // (kSlotWall0 + i: wall i, each with its own material; glass: the Vox humana)
    /** the Vox humana: a glass pipe as long as the note it sings, wrapped in rings - its harmonics */
    void addVoxPipe (V3 bottom, float len, float rad, float faceAngle, float glowAmt, const float* rings);
    /** its eight voices at its place in the Saal (and their glows, as lamps) */
    void addVoxHumana (const RoomParams& r, V3 homeP, bool dark);
    struct VoxShown { float len = 0.6f, glow = 0.0f; std::array<float, 8> rings {}; };
    std::array<VoxShown, 8> voxShown {};
    float voxLevelMax = 1.0e-3f;
    struct RTri { Raster::Vert a, b, c; int slot; float tone; };
    void addPipe (V3 bottom, float len, float rad, float faceAngle, float tone, float glowAmt, int stop);
    void addFigure (V3 feet, float height, float yawDeg, bool player = false);      // Konzert: someone else in the Saal (the player: its own figure)
    void addWoodPipe (V3 bottom, float len, float rad, float faceAngle, float glowAmt);
    void addReedPipe (V3 bottom, float len, float rad, float faceAngle, float tone, float glowAmt, float px);
    V3 pipeAt (const RoomParams& r, V3 homeP, Pos pos, int stop, int key) const;
    uint32_t flashSeen = 0;                                  // impacts already flashed
    struct Flash { V3 at; float life = 0.0f, strength = 0.0f; };
    std::array<Flash, 16> flashes {};
    bool pipesInRoom = false;           // this frame: walking in a shaped Saal (see pipeAt)
    const RoomMesh* slotMesh = nullptr; // the model whose surfaces are sorted into floor / ceiling / walls
    std::vector<uint8_t> meshSlots;
    float resScale = 1.0f, lastFrameMs = 0.0f, geoMs = 0.0f;
    int resLevel = 0, slowFrames = 0, quickFrames = 0;
    uint32_t frame = 0;
    bool testMode = false;
    bool filmMode = false;          // (RysumVideo: the picture alone, on the film's clock)
    double filmMs = -1.0;
    bool filmFigOn = false;
    float filmFig[4] {};
    double clockMs() const { return filmMs >= 0.0 ? filmMs : juce::Time::getMillisecondCounterHiRes(); }
    Material::Kind wallLook = Material::plain;
    bool wallsMixed = false; // (the walls are of several materials)
    void timerCallback() override;
    void step (double dt, bool fwd, bool back, bool left, bool right, float turn, bool fast);            // (at once: the tests)
    void advance (double dt, bool fwd, bool back, bool left, bool right, float turnKeys, bool fast, bool jump);   // (smooth: the timer)
    void moveBy (float dx, float dy);
    float groundAt (float x, float y) const;
    int surfaceAhead (const RoomParams& r, V3 eye) const;
    void cycleMaterial();
    juce::String surfaceName (const RoomParams& r, int surf) const;
    void pushPose();
    void keepInside();
    RoomParams roomNow() const;
    /** a door to show: an opening in this wall (its middle, as the engine hears the door), so wide and high */
    struct DoorCut { int wall = -1; float halfW = 0.7f, height = 2.2f; };
    void buildRoomTris (const RoomParams& r, std::vector<RTri>& out, const DoorCut& door = {}) const;
    /** the door's leaf (open as far as the door is) and the Saal behind it, dimmer */
    void addDoorView (const RoomParams& r, const DoorCut& door, float open, const RoomParams& next, float dim);
    void loadModel (const juce::File& f);
    void chooseModel();
    void loadBuiltInRoom (int index);
    void updateButtons();
    void drawHelp (juce::Graphics& g, juce::Rectangle<int> area);
    void drawArranging (juce::Graphics& g, juce::Rectangle<int> area);
    void drawMoreHands (juce::Graphics& g, juce::Rectangle<int> area);
    void drawMap (juce::Graphics& g, juce::Rectangle<float> area, const RoomParams& r, const EngineParams& params, V3 home);

    RysumProcessor& proc;
    Raster rast;
    std::vector<RTri> roomTris;
    float px = 0.0f, py = 0.0f, yaw = 0.0f, pitch = 0.0f, fov = 80.0f;    // pose (offset from the listener's place)
    // moving: speeds that build up and die away instead of starting and stopping at once; the mouse sets where to
    // look and the view follows within a few hundredths of a second; a jump (Space)
    float vx = 0.0f, vy = 0.0f, vz = 0.0f, fz = 0.0f;         // m/s; the feet above the Saal's floor (m)
    float yawT = 0.0f, pitchT = 0.0f, turnV = 0.0f;            // where to look; turning speed from the keys (degrees/s)
    float bobPhase = 0.0f, bobAmt = 0.0f, landDip = 0.0f;      // the steps, and giving in the knees after a jump
    bool onGround = true;
    // "Fliegen" (V): no weight, the view's direction is the way forward, Space up and X down; "Durch Waende" (N):
    // the Saal's walls, its floor and ceiling and the model stop nothing (the engine still hears from inside the room)
    bool flying = false, noclip = false, downHeld = false;
    // ---- VR (the standalone app, OpenXR): the headset is the eyes and the ears; the body (yaw, the walk) stays
    //      the keys' and the mouse's. Each frame is built once more for each eye (the frame's triangles kept)
    bool vrOn = false, vrNow = false, vrAnchored = false, vrWasLive = false;
    float vrYaw = 0.0f, vrPitch = 0.0f;          // where the head looks (Saal's degrees)
    V3 vrHeadOff;                                // the head's place beside the feet (for the ears)
    vr::Anchor vrAnchor;
    std::unique_ptr<Raster> vrRast[2];
    std::vector<Raster::Call> vrCalls;
    VrFrame vrFrame;
    enum class VrLook { print, photo, field };
    bool vrFieldDue = false;                     // (the eyes are set: the Klangfeld's light is still to be gathered for them)
    double vrFieldDt = 0.0;
    juce::String vrShownMsg;
    vr::Located vrTestView;
    float vrEyesMs = 0.0f;
    int timerHz = 60;
    juce::TextButton actVr { "VR" };
    void setVr (bool on);
    // ---- VR, unsettling on purpose (WalkSick.cpp): the "vrs" controls (MIDI, modulation, the Verlauf), eased, bend
    //      each eye's camera; the window's view stays calm. The right stick pressed, U or "Alles ruhig": all off
    struct SickNow
    {
        float warp = 0.0f, oneEye = 0.0f, stutter = 0.0f, latency = 0.0f, eyeLag = 0.0f, stereo = 1.0f, gain = 1.0f;
        float sway = 0.0f, spin = 0.0f, zoom = 0.0f, dark = 0.0f, speed = 1.0f;
    };
    SickNow sick;                                // (as the eyes get it now: scaled by "gesamt", eased)
    double sickT = 0.0, sickLastMs = -1.0, sickClock = -1.0;
    float sickSpin = 0.0f;                       // how far the world has turned (degrees)
    int sickHold = 0;                            // frames the stuttering picture still stands
    uint32_t vrCalmSeen = 0;
    juce::Random sickRand { 7 };
    std::deque<std::pair<double, vr::Located>> vrPast;   // the headset's views of the last moments (late pictures)
    // ... the ears' own (the "vra" controls): the head's yaw and pitch of the last moments, how far the ears have
    //     drifted, and the turn the sound is rendered for
    std::deque<std::array<double, 3>> earPast;
    double earLastMs = -1.0;
    float earDrift = 0.0f;
    void earsNow (float& earYaw, float& earPitch);
    vr::Cam vrEyeCam[2];
    float vrEyeTan[2] {};
    bool sickOpen = false;
    juce::TextButton actSick { "VR-Taumel" }, actCalm { "Alles ruhig" };
    static constexpr int kSickRows = 17;
    std::array<std::unique_ptr<ParamRow>, kSickRows> sickRows;
    double sickNowMs() const;
    float paramNow (const char* id, float def) const;
    void sickStep (const vr::Located& v);
    bool sickBuildNow();
    void sickEye (int e, const vr::Located& v, vr::Cam& c, float& th, float& tv, float& dim) const;
    bool sickLate() const noexcept;
    void sickCalm();
    void showSick (bool on);
    void makeSickPanel();
    int roomOutline (float* wall) const;
    void reliefFor (GpuFrame& g, const Raster& R) const;
    void buildVrEyes (const vr::Located& v, const Look& look, bool dark, float fogTone, float fogDist, float grain, float areaW, VrLook what);
    /** where walking, the cross and the map look: the head's direction in VR, else the view's */
    // the controllers (WalkVr.cpp)
    vr::Located vrLoc;                           // the headset's latest, as this frame used it
    struct VrHandNow
    {
        bool ok = false;
        vr::Cam ray;                             // where the hand is and points, in the Saal
        V3 prev, vel;                            // (its swing, for throwing)
        bool trigWas = false, gripWas = false;
        float sx = 0.0f, sy = 0.0f, sz = 0.0f;   // (where it was in the headset's own space)
        double trigAt = 0.0, gripAt = 0.0;       // (since when: vrClock)
        int strumStop = -1, strumKey = -1;       // the pipe the trigger touched last
        bool gripAir = false, pushed = false;    // the grip closed on nothing: the magnet; and it has pushed already
        int stop2 = -1, key2 = -1;               // the pipe in this hand when the other already holds one
        float hold2 = 1.5f;
        int stop = -1, key = -1;                 // the pipe pointed at
        float len = 12.0f;                       // the ray's length (to that pipe)
    };
    VrHandNow vrHands[2];
    int vrGrabHand = -1;                         // the hand holding a pipe
    // the buttons, tapped or held (VrXr.h: Pad), on a clock that runs with the hands
    struct VrButton { uint32_t downs = 0, ups = 0; double since = 0.0; bool down = false, used = false; };
    VrButton vrBtn[vr::Pad::numButtons];
    double vrClock = 0.0, vrBuzzAt = 0.0;
    bool vrHandsOn = false;
    /** a wheel of choices at the hand while a button is held: the stick chooses, letting go does it */
    enum class VrWheel { none = 0, choreo, arrange, view };
    VrWheel vrWheel = VrWheel::none;
    int vrWheelHand = 0, vrWheelPick = -1;
    double vrWheelPickAt = 0.0;
    std::vector<juce::String> vrWheelNames (VrWheel) const;
    void vrOpenWheel (VrWheel, int hand);
    void vrChoose (VrWheel, int pick);
    void vrButtonTapped (int button, double heldFor);
    int vrMagHand = -1, vrBowHand = -1, vrDrawHand = -1;
    bool vrDrawArmed = false, vrSlow = false, vrHelp = false, vrApart = false;
    std::vector<V3> vrLine;                      // the line being drawn in the air
    double vrPushAt = -1.0;                      // (a push waiting for stops that only now start to hover)
    int vrPushHand = 0;
    struct VrOrgan { bool on = false; double ready = 0.0, last = 0.0; RysumProcessor::WalkLayout from; V3 feet, mid, centre; float angle = 0.0f, dist = 1.0f; };
    VrOrgan vrOrgan;                             // the whole organ between both hands
    bool vrHolds (int hand) const noexcept { return (vrGrabHand == hand && heldStop >= 0) || vrHands[hand].stop2 >= 0; }
    void vrTake (int hand);
    void vrOpen (int hand, bool throwIt);
    void vrPinHere (int hand);
    void vrPush (int hand);
    void vrOrganStep();
    void vrFinishLine();
    void vrDropAll();
    int wakeStops();
    void vrBuzz (int hand, float strength, float seconds);
    int vrBuzzes = 0;
    // what can be read in the headset: the wheel, the messages, the list of the controls
    struct VrBoard { juce::Image image; uint32_t serial = 0; bool on = false; V3 at, right, up; float halfW = 0.2f, halfH = 0.2f; };
    VrBoard vrBoards[VrPanel::kNum];
    juce::String vrBoardText;
    int vrBoardWheel = -100;
    void vrDrawBoards();
    void vrPlaceBoards (int eye, const vr::Cam& c, float tanH, float tanV);
    bool vrPadSeen = false, vrTurnArmed = true;
    struct VrPadNow { bool f = false, b = false, l = false, r = false, fast = false, up = false, down = false; };
    VrPadNow readVrPad();
    void vrHandsStep (double dt);
    void vrLetGo (bool throwIt);
    bool pickPipeRay (V3 from, V3 dir, float maxDist, int& stop, int& key, float& along) const;
    void addVrPointers (std::vector<Raster::Call>& calls) const;
    float viewYawNow() const noexcept { return vrNow ? vrYaw : yaw; }
    float viewPitchNow() const noexcept { return vrNow ? vrPitch : pitch; }
    juce::TextButton actFly { "Fliegen" }, actNoclip { juce::String::fromUTF8 ("Durch W\xc3\xa4nde") };
    void setFlying (bool on);
    void fly (float dt, bool fwd, bool bwd, bool left, bool right, bool fast, bool up);
    void setNoclip (bool on);    int aimSurf = -1;                                          // the Saal's surface under the cross (kSurfFloor ...)
    // the player's actions
    struct Shown { V3 c; float len = 0.0f, rad = 0.0f; bool on = false; };
    std::array<std::array<Shown, kNumKeys>, kNumStops> shown {};   // the pipes as the last frame drew them
    float viewScale = 1.0f;                                    // component pixels per pixel of the picture
    int aimStop = -1, aimKey = -1;                             // the pipe under the cross
    int heldStop = -1, heldKey = -1;                           // the pipe in the hand (or about to be)
    float holdDist = 1.8f;
    bool qWas = false, frozen = false;
    double shockAt = 0.0, lastShock = 0.0, lastClap = 0.0, shockFx = 0.0;
    float shockAmt = 1.0f, dragged = 0.0f;
    juce::Point<float> downPos;
    bool pickPipe (juce::Point<float> at, float maxDist, int& stop, int& key) const;
    // arranging (see formation, storeLayout, undo, setMagnet, sweepTo)
    std::array<uint64_t, kNumStops> sel {};                      // the chosen pipes (bit = key)
    std::vector<RysumProcessor::WalkLayout> undoStack;
    RysumProcessor::WalkLayout capture() const;
    int applyLayout (const RysumProcessor::WalkLayout& lay);     // how many pipes are sent on their way
    void pushUndo();
    double arrangeUntil = 0.0, arrangeLast = 0.0;                // (Arrange is sent again until stops just woken take it)
    int magnet = 0;
    float magnetDist = 3.0f;
    bool boxing = false, sweeping = false, helpHeld = false;
    juce::Point<float> boxFrom, boxTo, sweepLast;
    double sweepLastMs = 0.0;
    std::array<std::array<double, kNumKeys>, kNumStops> sweptAt {};
    uint32_t scatterSeed = 1;
    // more hands, the room
    V3 crossPoint (float fallback) const;           // where the cross meets a surface (or 'fallback' m ahead)
    int bowStop_ = -1, bowKey_ = -1;
    bool bowArmed = false;
    juce::Point<float> bowFrom;
    double bowDownMs = 0.0;
    double whirlFx = 0.0, whirlAgain = 0.0;
    V3 whirlPoint;
    float whirlStrength = 1.0f;
    bool paused = false, slow = false, earsAway = false;
    V3 earEye;
    float earPose[4] {};
    juce::TextButton controlsButton { juce::String::fromUTF8 ("Steuerung \xe2\x80\xa6") };
    void showControlsMenu();
    bool alwaysSpectator = false, spectatorShown = false;
    int handsShown = 0;
    int handLevel() const noexcept;                               // what the hands may do (2 = all; listening: the player's leave)
    bool handsMay (int need) const noexcept { return handLevel() >= need; }
    bool shownWhileListening (juce::Component*) const;
    std::map<int, std::array<float, 4>> figSmooth;   // Konzert: the others' places as drawn (eased)
    double figSmoothMs = 0.0;
    void refreshSpectator();
    bool anyPinned() const noexcept { for (const auto& m : proc.engine.pinMask) if (m.load() != 0) return true; return false; }
    bool overlayBusy() const noexcept { return ! proc.walkLanterns.empty() || anyPinned() || whirlFx > 0.0 || earsAway || helpHeld || magnet != 0 || boxing || selectedCount() > 0; }
    // a frame in two parts: the picture (the room and the pipes as triangles), and what is drawn over it
    struct Glow { V3 at; float amount, size; int stop = -1; float px = 0.0f; };   // (stop: a sounding pipe's - its colour of light; px > 0: a mote of dust, so small)
    // a ray of light from a to b (the sun's: longer than the room at both ends; it ends where something stands in it)
    struct Beam { V3 a, b; float width, strength; juce::Colour colour; bool sun; int no; };
    std::vector<Beam> beams;
    std::map<int, float> beamEase;             // (a pipe's own ray comes and goes softly)
    LightFrame airNow;
    struct Mote { V3 p, v; float seed; };
    std::vector<Mote> motes;
    int treadSeen = 0;
    float meterPrev = 0.0f;
    // where a flying pipe was, when, and how bright it shone there
    struct Trail
    {
        static constexpr int kN = 64;
        std::array<V3, kN> p {}; std::array<double, kN> t {}; std::array<float, kN> g {};
        int n = 0, head = 0; double last = -1.0;
    };
    std::vector<Trail> trails;
    std::vector<V3> knocksNow;                 // (this frame's knocks: they stir the dust)
    /** the rays, the dust and the trails of this frame (after the lamps) */
    void updateAir (const RoomParams& r, const EngineParams& params, std::vector<Glow>& glows);
    /** seen by this renderer's camera, in a picture this many pixels wide */
    void buildLight (LightFrame&, const Raster& seenBy, float wide, bool photoRays);
    // ---- "Stimmung": the look of the Saal (the look* parameters, as the modulation and the Verlauf set them)
    struct LookNow
    {
        float day = 0, hour = 12, rays = 0, rayWidth = 1.2f, dust = 0, dustStir = 0.5f, pipeLight = 0, pipeHue = 0.6f,
              pipeReach = 3, trails = 0, trailLen = 2, fog = 0, fogFollow = 1, doors = 0, doorDim = 0.6f, walls = 0,
              wallGrain = 0.5f, wear = 0, shine = 0, ripple = 0, sway = 0, shake = 0, focus = 0, shadows = 1, relief = 0.5f;
    };
    LookNow readLook() const;
    LookNow lookNow;
    double lookLastMs = 0.0;
    float lookDt = 1.0f / 60.0f;              // (seconds since the last frame)
    std::array<Look::Ripple, Look::kMaxRipples> ripples {};
    int rippleNext = 0;
    float shakeEnv = 0.0f, fogDensNow = 0.0f, shadowAmt = 0.0f, focusNow = 6.0f, skyOpen = 0.0f;
    double lookClock = 0.0;                   // (seconds, for the idle sway)
    struct Scene
    {
        EngineParams params;
        RoomParams r;
        V3 homeP, eye;
        std::shared_ptr<const RoomMesh> mesh;
        std::vector<Glow> glows;
        struct FigureLabel { V3 head; juce::String name; bool talking = false; };
        std::vector<FigureLabel> figureLabels;   // Konzert: the others in the Saal
    } scene;
    void buildScene (float physicalScale);
    std::unique_ptr<GpuPicture> gpu;
    GpuFrame gpuFrame;
    bool gpuBlocked = false, gpuGaveUp = false;
    int gpuWaiting = 0, gpuFrames = 0;
    int overTick = 0, overCross = 0;     // what is painted over the card's picture: when it was last painted
    bool overWasCard = false, overShock = false, overTextWasEmpty = true;
    juce::String gpuNote;                // why the card does not draw (shown once)
    void updateGpu();
    void drawOver (juce::Graphics&);
    bool makeHover (int stop, bool tell);
    void updateActions (bool qDown, bool fDown);
    void say (const juce::String& text, double ms = 2500.0);
    V3 eyeNow() const;
    V3 lookDir() const;
    juce::Point<float> lastMouse;
    bool looking = false;
    double lastTime = 0.0;
    std::array<std::array<float, kNumKeys>, kNumStops> glow {};
    juce::TextButton back { juce::String::fromUTF8 ("\xe2\x86\x90 Saal") }, load { juce::String::fromUTF8 ("Raummodell laden \xe2\x80\xa6") },
                     clear { "Modell entfernen" }, fit { juce::String::fromUTF8 ("Ma\xc3\x9f" "e \xc3\xbc" "bernehmen") },
                     zUp { "Z oben" }, home { "Zum Platz" };
    // the player's hands as buttons (what the keys do; a MIDI button can be mapped to each)
    juce::TextButton immerse { "Immersiv" }, actShock { "E Druckwelle" }, actHome { juce::String::fromUTF8 ("R Zur\xc3\xbc" "ckrufen") },
                     actClap { "C Klatschen" }, actMat { "M Material" };
    HoldButton actGrab { "Q Greifen" }, actFreeze { "F Anhalten" }, actJump { "Springen" };
    // (no buttons on screen: what the mouse and the keys do, for a MIDI button - "@begehen/Wirbelwind", "@begehen/Magnet")
    juce::TextButton actWhirl { "Wirbelwind" };
    HoldButton actMagnet { "Magnet" };
    bool magnetByMidi = false;
    juce::TextButton actLight { "L Licht aus" };
    juce::TextButton toField { "Klangfeld" }, fieldOutside { juce::String::fromUTF8 ("Von au\xc3\x9f" "en") };
    std::unique_ptr<FieldView> fieldR;                  // (draws the Klangfeld; not a child: this view shows its picture)
    std::array<std::unique_ptr<ParamRow>, 9> fieldRows; // (its controls, in the Atmosphaere panel while it is on)
    bool fieldShown = false;
    juce::TextButton toPhoto { "Fotoreal" };
    bool photoShown = false, photoTold = false, photoTest = false;
    std::vector<Raster::Call> photoCalls;               // (this frame's triangles, as they stand in the room)
    std::shared_ptr<const std::vector<float>> photoFixed;
    std::vector<float> photoScratch;
    const void* photoMesh = nullptr;                    // (the model photoFixed was made from, and how many triangles)
    size_t photoMeshCount = 0;
    void syncPhoto();
    void setPhoto (bool on);
    /** "Sonne": the light on, the sun up and its rays in the room, all at once; off: the usual light */
    void setSun (bool on);
    bool sunShines() const;
    juce::TextButton toSun { "Sonne" };
    /** what the photograph needs of this frame, from the first 'count' of 'calls' (up to 'fixedCount' the room) */
    void buildPhoto (PhotoFrame& out, const std::vector<Raster::Call>& calls, size_t fixedCount, size_t count, bool dark, int doorWall);
    struct { V3 eye; float yaw = 0.0f, pitch = 0.0f; } fieldCam;    // (the camera of the last scene, sway and shake included)
    void renderField (double dt);
    void syncField();
    // "Publikum": the audience's phones as hands (a QR code in the corner leads them to the page)
    juce::TextButton actAudience { "Publikum" };
    // the 360° recording (Pano360.h): the frame's triangles, recorded while the view builds them
    juce::TextButton actPano { juce::String::fromUTF8 ("360\xc2\xb0 Aufnahme") };
    std::vector<Raster::Call> panoCalls;
    size_t panoStatic = 0;               // (this frame: how many of panoCalls are the room / the model)
    bool panoCapturing = false, panoWarned = false, panoForce = false;
    PanoJob panoTestJob;                 // (tests: the frame captured by panoramaForTest)
    double panoLabelMs = 0.0;
    int panoFinishedSeen = 0;
    void panoClicked();
    void startPano (int width, int fps);
    void choosePanoFolder();
    void markVideo();
    void run360Test (int step);
    bool testStarted = false;
    juce::File testFolder;
    juce::String testNote;
    std::thread markThread;                 // (marking a video as 360 degrees: a copy of the whole file)
    std::atomic<bool> markStop { false }, markBusy { false };
    void stopPano();
    void updatePanoLabel();
public:
    /** tests: a 360° picture of the scene as it is now (equirectangular, 'width' wide) */
    juce::Image panoramaForTest (int width);
    /** tests: start / stop a recording into 'folder' */
    bool startPanoForTest (const juce::File& folder, int width, int fps);
    void stopPanoForTest() { stopPano(); }
    /** tests: a frame of the view (the scene kept when the recording wants one) */
    void frameForTest() { buildScene (1.0f); }
    V3 eyeForTest() const { return eyeNow(); }
    /** tests: the frame as "Fotoreal" gives it to the graphics card (drawn there in a hidden context) */
    const PhotoFrame& photoFrameForTest() { photoTest = true; buildScene (1.0f); photoTest = false; return gpuFrame.photo; }
    const LightFrame& lightFrameForTest() { rast.depthsFor (airNow); return airNow; }
    void setSunForTest (bool on) { setSun (on); }
    bool sunShinesForTest() const { return sunShines(); }
    size_t panoTrianglesForTest() const noexcept { return panoTestJob.calls.size(); }
    /** the scene panoramaForTest last drew (to draw it again, e.g. on the graphics card) */
    const PanoJob& panoJobForTest() const noexcept { return panoTestJob; }
private:
    void setAudience (bool on);
    void drawAudience (juce::Graphics& g, juce::Rectangle<int> area);
    double audienceShockSeen = 0.0;
    double audienceAlone = 0.0; // since when no phone has come (for the firewall hint)
    bool audienceLoopback = false;   // (tests: only this computer can reach it - no firewall question)
public:
    /** tests: switch the audience on (only reachable from this computer) / off */
    bool setAudienceForTest (bool on) { audienceLoopback = true; setAudience (on); return proc.getAudience() != nullptr; }
private:
    int seenWalkSerial = 0;          // (proc.walkSerial when the view last took over the room, light and pose)
    std::vector<Raster::Lamp> lamps;
    void setDark (bool on);
    juce::Rectangle<int> handsArea;
    bool immersive = false, lockFresh = false, mouseFree = false, swallowUp = false;
    int unfocused = 0;
    juce::Point<float> lockRef;
    void pollLockedMouse();
    juce::TextButton hear {
 juce::String::fromUTF8 ("Modell h\xc3\xb6rbar") };
    juce::ComboBox units, playerMode;
    juce::Slider playerForce;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> playerModeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> playerForceAtt;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::TextButton actVideoDir { "Videoordner" };
    void chooseVideoRoot();
    // the illusions: the room plays itself, pipes grow and break, a pipe at the ear, the far end plays the past,
    // a room heard larger than it is seen
    std::array<std::unique_ptr<ParamRow>, 6> illusions;
    // "Stimmung": the look of the Saal - light, air, the room, the camera (a panel under the illusions)
    static constexpr int kLookRows = 28;
    juce::TextButton actChoreo { "Los (J)" };
    juce::ComboBox lookPreset;
public:
    /** a named look ("Stimmung"): all of the panel's controls at once (what it does not name: as at first), whether the
        Saal is open, the light (index into lookPresetNames) */
    static juce::StringArray lookPresetNames();
    void applyLookPreset (int index);
private:
    std::array<std::unique_ptr<ParamRow>, kLookRows> lookRows;
    juce::TextButton actLook { juce::String::fromUTF8 ("Atmosph\xc3\xa4re") };
    juce::Rectangle<int> lookArea;
    void showLook (bool on);
    // painting (B): the material under the cross, a cell of 1 m at a time
    int brush = 4;                              // (an index for surfMaterial: the curtain)
    bool surfaceHit (const RoomParams& r, V3 eye, int& surf, float& u, float& v) const;
    void paintHere (bool wipe);
    void addPaint (const RoomParams& r);
    // shadows: every pipe of this frame (its axis), cast by the sun and the strongest lamps onto the floor and the walls
    struct Caster { V3 bottom; float len, rad; };
    std::vector<Caster> casters;
    DoorCut cutNow;
    int shadowQuads = 0;
    void castShadows (const RoomParams& r, bool dark);
public:
    void paintForTest (bool wipe) { paintHere (wipe); }
    void setBrushForTest (int m) { brush = m; }
    int shadowQuadsForTest() const { return shadowQuads; }
private:
public:
    void setLookOpenForTest (bool on) { showLook (on); }
    void setGlitchOpenForTest (bool on) { showGlitch (on); }
    /** (tests) the last frame's glitch: what it did, how long the processor's pass took */
    const glitch::Frame& glitchFrameForTest() const noexcept { return glitchNow; }
    double glitchMsForTest() const noexcept { return glitchPass.lastMs; }
private:
    // "Glitch": the picture broken on purpose (Glitch.h; WalkGlitch.cpp), its panel like the VR-Taumel's
    static constexpr int kGlitchRows = 11;
    std::array<std::unique_ptr<ParamRow>, kGlitchRows> glitchRows;
    juce::TextButton actGlitch { "Glitch" };
    bool glitchOpen = false;
    glitch::Driver glitchDrv;
    glitch::Pass glitchPass;
    glitch::Frame glitchNow;
    V3 glitchAim;                  // (a point far ahead of last frame's camera: how far the picture moved)
    bool glitchAimOk = false;
    void showGlitch (bool on);
    void makeGlitchPanel();
    glitch::Settings readGlitch() const;
    /** the frame's decisions, from the controls, the note attacks and how the camera moved (once a frame) */
    void stepGlitch (bool headset);
    /** the processor's picture as shown: broken when the glitch is on */
    const juce::Image& glitched (const juce::Image& src);
    juce::Image glowSprite;
    juce::String status;
    double statusUntil = 0.0;
};
} // namespace rysum::ui
