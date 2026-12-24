#pragma once

// VR through OpenXR (Windows, OpenGL): the session, its two swapchains and the frame loop. Free of JUCE (it is a
// library of its own next to the plugin's code); everything here runs on the 3D Saal's OpenGL thread, with its
// context current, except latest(), which any thread may call.

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace rysum::vr
{
/** a pose in the headset's space: OpenXR's axes (x right, y up, -z forward), metres; the turn as a quaternion */
struct Pose
{
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;
};

/** a view's extent as tangents of its angles: left and down negative */
struct Fov
{
    float l = -1.0f, r = 1.0f, d = -1.0f, u = 1.0f;
};

struct View
{
    Pose pose;
    Fov fov;
};

/** where the eyes and the head are (at the time the next picture will be shown) */
/** a controller: where it points (its aim pose), the trigger and the grip (0 .. 1) */
struct Hand
{
    bool active = false;         // held and tracked
    Pose aim;
    float trigger = 0.0f, squeeze = 0.0f;
};

/** the controllers' sticks and buttons (0 = left hand, 1 = right). Presses that switch something are counted, so
    that none is lost between the headset's frames and the Saal's */
struct Pad
{
    float moveX = 0.0f, moveY = 0.0f;            // the left stick (or pad): walking
    float turnX = 0.0f, turnY = 0.0f;            // the right one: turning
    bool run = false;                            // left stick pressed
    /** A and B (right hand), X and Y (left): how often each went down and came up, so that a short tap is told from
        a button held, and neither is lost */
    enum Button { a = 0, b, x, y, numButtons };
    uint32_t downs[numButtons] {}, ups[numButtons] {};
    bool isDown (int i) const noexcept { return downs[i] != ups[i]; }
    uint32_t calmPresses = 0;                    // right stick pressed: every unsettling effect off at once
};

struct Located
{
    bool valid = false;
    bool floor = false;          // y is the height above the floor (else 0 is where the head was at the start)
    View eye[2];
    Pose head;
    Hand hand[2];
    Pad pad;
    uint64_t serial = 0;         // counts up with every new location
};

/** true when this build has OpenXR in it */
bool available();

class Session
{
public:
    Session();
    ~Session();

    /** the runtime and the headset (any thread: starting the runtime may take seconds). On failure, why says why
        (and the log file has the details). */
    bool prepare (std::string& why, const std::string& logPath);
    /** then the session, bound to the OpenGL context current on this thread, its space and picture format */
    bool open (std::string& why);
    void end();
    bool prepared() const noexcept { return instanceMade; }
    bool alive() const noexcept { return session != 0; }

    /** the runtime's events; false when the session is over (lost, or the runtime is leaving): end() it */
    bool poll();
    /** frames are wanted (the session has begun and is not stopping) */
    bool running() const noexcept { return began; }

    struct Frame
    {
        bool render = false;     // the runtime wants a picture (else end the frame without one)
        Located views;
    };
    /** waits for the headset's next frame, begins it and finds the views for it */
    bool wait (Frame& f);
    /** the picture of one eye: the OpenGL texture to draw into and its size (0 = none) */
    unsigned acquire (int eye, int& w, int& h);
    void release (int eye);
    /** ends the frame: the views the pictures were drawn from, each filling its whole texture (none: no layer) */
    void endFrame (const View* used);

    /** pixels per metre at one metre's distance: how finely the pictures are to be drawn */
    float density() const noexcept { return pxPerTan; }
    /** the headset's pictures per second (Meta: 72, 90, 120 ...; 0 = the runtime does not say) */
    float refreshRate() const noexcept { return hz; }
    /** a controller trembles (0 = left, 1 = right; strength 0 .. 1), any thread */
    void pulse (int hand, float strength, float seconds);
    std::string runtime() const { return runtimeName; }
    std::string state() const;

    /** the latest views found (any thread) */
    Located latest() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    uint64_t session = 0;
    bool began = false, isSrgb = false, instanceMade = false;
    int swW[2] {}, swH[2] {};    // (each eye's texture)
    float pxPerTan = 500.0f, hz = 0.0f;
    void readRefreshRate();
    std::string runtimeName;
    mutable std::mutex lock;
    Located last;
    float pulseAmp[2] {}, pulseSec[2] {};       // (asked for, under the lock)
    void log (const std::string&);
    void makeActions();
    void readActions (Located&);
};
} // namespace rysum::vr
