// The 3D Saal in VR, unsettling on purpose ("VR-Taumel"): what the eyes are shown no longer agrees with what the
// head and the body feel. Each eye bent its own way (its own size, tilt and height), one eye wandering on its own,
// the pictures stuttering (held for a few frames, and shown as if seen now) or late (the head's view of up to 0.4 s
// ago; one eye later than the other), the eyes further apart, closer, or swapped, the head's turn made larger or
// turned round, the world rocking like a ship or turning about you, the view breathing wider and narrower, one eye
// darker. Every effect is a control of its own ("vrs..."): MIDI, modulation and the Verlauf move it; "gesamt"
// scales them all. The headset only - the window's view stays calm. The right stick pressed, U, or "Alles ruhig":
// all off at once.
// The same for the ears ("vra..."): the head's turn reaches the sound late (up to 0.5 s), larger, smaller or turned
// round, drifting slowly, or not at all - the sound held to the head. So one lag can be shown once to the eyes and
// once to the ears: hearing places a sound well even half a second late (Wenzel), while a late picture makes one
// sick; and a sound that turns with the head falls into it (Brimijoin: 23 % instead of 63 % heard outside).

#include "WalkView.h"

namespace rysum::ui
{
namespace
{
constexpr float kTwoPi = 6.283185307179586f;

/** v turned about the unit axis a by deg degrees */
V3 turnAbout (V3 v, V3 a, float deg) noexcept
{
    const float r = juce::degreesToRadians (deg), c = std::cos (r), s = std::sin (r);
    return v * c + cross (a, v) * s + a * (dot (a, v) * (1.0f - c));
}

/** the camera turned about the axis a through the point p */
void turnCam (vr::Cam& c, V3 p, V3 a, float deg) noexcept
{
    if (std::abs (deg) < 1.0e-6f) return;
    a = normalised (a);
    c.eye = p + turnAbout (c.eye - p, a, deg);
    c.right = turnAbout (c.right, a, deg);
    c.up = turnAbout (c.up, a, deg);
    c.fwd = turnAbout (c.fwd, a, deg);
}

float wrap180 (float d) noexcept
{
    d = std::fmod (d + 180.0f, 360.0f);
    if (d < 0.0f) d += 360.0f;
    return d - 180.0f;
}
} // namespace

double WalkView::sickNowMs() const
{
    return sickClock >= 0.0 ? sickClock : juce::Time::getMillisecondCounterHiRes();
}

/** a control as the modulation and the Verlauf have it right now, else as it stands */
float WalkView::paramNow (const char* id, float def) const
{
    auto* prm = proc.apvts.getParameter (id);
    if (prm == nullptr) return def;
    const float mn = proc.getModulatedNorm (proc.getParamIndex (id));
    if (! std::isnan (mn)) return prm->convertFrom0to1 (juce::jlimit (0.0f, 1.0f, mn));
    if (auto* raw = proc.apvts.getRawParameterValue (id)) return raw->load();
    return def;
}

/** once a frame in VR: the controls read, scaled by "gesamt" and eased (a controller's jump is a quick glide, not
    a jolt); the effects' own time advanced; the headset's view kept for the late pictures */
void WalkView::sickStep (const vr::Located& v)
{
    const double now = sickNowMs();
    const float dt = sickLastMs < 0.0 ? 0.0f : (float) juce::jlimit (0.0, 0.25, (now - sickLastMs) * 0.001);
    sickLastMs = now;

    const float all = juce::jlimit (0.0f, 1.0f, paramNow ("vrsAll", 1.0f));
    SickNow t;
    t.warp = all * paramNow ("vrsWarp", 0.0f);
    t.oneEye = all * paramNow ("vrsOneEye", 0.0f);
    t.stutter = all * paramNow ("vrsStutter", 0.0f);
    t.latency = all * paramNow ("vrsLatency", 0.0f);
    t.eyeLag = all * paramNow ("vrsEyeLag", 0.0f);
    t.stereo = 1.0f + all * (paramNow ("vrsStereo", 1.0f) - 1.0f);
    t.gain = 1.0f + all * (paramNow ("vrsGain", 1.0f) - 1.0f);
    t.sway = all * paramNow ("vrsSway", 0.0f);
    t.spin = all * paramNow ("vrsSpin", 0.0f);
    t.zoom = all * paramNow ("vrsZoom", 0.0f);
    t.dark = all * paramNow ("vrsDark", 0.0f);
    t.speed = paramNow ("vrsSpeed", 1.0f);

    const float k = dt <= 0.0f ? 1.0f : 1.0f - std::exp (-dt / 0.2f);
    auto ease = [k] (float& s, float target)
    {
        s += (target - s) * k;
        if (std::abs (target - s) < 1.0e-4f) s = target;      // (arrives: calm is exactly calm)
    };
    ease (sick.warp, t.warp); ease (sick.oneEye, t.oneEye); ease (sick.stutter, t.stutter);
    ease (sick.latency, t.latency); ease (sick.eyeLag, t.eyeLag); ease (sick.stereo, t.stereo);
    ease (sick.gain, t.gain); ease (sick.sway, t.sway); ease (sick.spin, t.spin); ease (sick.zoom, t.zoom);
    ease (sick.dark, t.dark); ease (sick.speed, t.speed);

    sickT = std::fmod (sickT + (double) (dt * sick.speed), 3600.0);
    sickSpin = wrap180 (sickSpin + sick.spin * 30.0f * dt);

    if (! vrPast.empty() && now < vrPast.back().first) vrPast.clear();      // (a clock that went back: the past is gone)
    vrPast.push_back ({ now, v });
    while (vrPast.size() > 2 && vrPast.front().first < now - 700.0) vrPast.pop_front();
}

/** stuttering: a new picture, or the old one stands for a few frames more (1 .. 7, at random) */
bool WalkView::sickBuildNow()
{
    if (sick.stutter < 0.01f || ! vrFrame.valid) { sickHold = 0; return true; }
    if (sickHold > 0) { --sickHold; return false; }
    sickHold = juce::roundToInt (sick.stutter * (1.0f + 6.0f * sickRand.nextFloat()));
    return true;
}

/** the pictures are old or late: the headset must show them as if seen now (else it turns them right again) */
bool WalkView::sickLate() const noexcept
{
    return sick.stutter >= 0.01f || sick.latency * 400.0f >= 1.0f || sick.eyeLag * 150.0f >= 1.0f;
}

/** an eye's camera in the Saal, bent by the effects (calm: as the headset has it); th, tv (the tangents of the half
    view) widened or narrowed; dim: how bright the eye's picture is */
void WalkView::sickEye (int e, const vr::Located& v, vr::Cam& c, float& th, float& tv, float& dim) const
{
    // late: the view of so long ago (the right eye later still)
    const double lateMs = (double) sick.latency * 400.0 + (e == 1 ? (double) sick.eyeLag * 150.0 : 0.0);
    const vr::Located* src = &v;
    if (lateMs >= 1.0 && ! vrPast.empty())
    {
        const double want = vrPast.back().first - lateMs;
        src = &vrPast.front().second;
        for (const auto& p : vrPast)
        {
            if (p.first > want) break;
            src = &p.second;
        }
    }
    c = vr::toSaal (src->eye[e].pose, vrAnchor);
    dim = 1.0f;
    const auto h = vr::toSaal (src->head, vrAnchor);
    const V3 upS { 0.0f, 0.0f, 1.0f };
    const float t = (float) sickT;
    auto wave = [t] (float period, float phase) { return std::sin (kTwoPi * t / period + phase); };

    // the eyes further apart (the Saal small), closer (flat) or swapped (near and far turned round)
    if (std::abs (sick.stereo - 1.0f) > 1.0e-5f) c.eye = h.eye + (c.eye - h.eye) * sick.stereo;
    // the head's turn larger than it is, or the other way
    if (std::abs (sick.gain - 1.0f) > 1.0e-5f)
        turnCam (c, h.eye, upS, (sick.gain - 1.0f) * wrap180 (vr::yawOf (h.fwd) - vrAnchor.yaw));
    // the world turns about you
    turnCam (c, h.eye, upS, -sickSpin);
    // the world rocks like a ship: rolls, pitches, heaves
    if (sick.sway > 1.0e-5f)
    {
        const V3 fwdB = vr::turnZ ({ 0.0f, 1.0f, 0.0f }, vrAnchor.yaw), rightB = vr::turnZ ({ 1.0f, 0.0f, 0.0f }, vrAnchor.yaw);
        turnCam (c, h.eye, fwdB, 12.0f * sick.sway * wave (7.0f, 0.0f));
        turnCam (c, h.eye, rightB, 4.0f * sick.sway * wave (5.3f, 1.0f));
        c.eye.z += 0.12f * sick.sway * wave (9.1f, 2.0f);
    }
    float zoom = 1.0f;
    // the view breathes: wider, narrower (both eyes)
    if (sick.zoom > 1.0e-5f) zoom *= 1.0f + 0.35f * sick.zoom * wave (3.7f, 0.5f);
    // each eye bent its own way: its own size, its own tilt, its own height
    if (sick.warp > 1.0e-5f)
    {
        const float ph = e == 0 ? 0.0f : 2.3f;
        zoom *= 1.0f + 0.15f * sick.warp * wave (4.1f, ph);
        turnCam (c, c.eye, c.fwd, 8.0f * sick.warp * wave (6.3f, 1.0f + 1.7f * ph));
        turnCam (c, c.eye, c.right, 3.0f * sick.warp * wave (5.2f, 1.3f * ph));
    }
    // the left eye wanders on its own: looks aside, up and down, and moves
    if (e == 0 && sick.oneEye > 1.0e-5f)
    {
        const float a = sick.oneEye;
        const V3 r = c.right, u = c.up;
        turnCam (c, c.eye, u, 6.0f * a * wave (3.1f, 0.0f));
        turnCam (c, c.eye, r, 4.0f * a * wave (4.3f, 1.1f));
        c.eye = c.eye + r * (0.05f * a * wave (2.7f, 0.4f)) + u * (0.03f * a * wave (3.9f, 2.2f));
    }
    th *= zoom; tv *= zoom;
    // the right eye darker: what moves sideways seems nearer or further than it is (the Pulfrich effect)
    if (e == 1) dim = 1.0f - 0.85f * sick.dark;
}

/** the turn the sound is rendered for in VR: the head's yaw and pitch, late (vraLatency), turned more, less or the
    other way about where VR began (vraGain), drifting (vraDrift) and held to the head (vraLock, 1 = the sound turns
    with the head); all scaled by "gesamt". Calm: exactly the head's. */
void WalkView::earsNow (float& earYaw, float& earPitch)
{
    const double now = sickNowMs();
    const float dt = earLastMs < 0.0 ? 0.0f : (float) juce::jlimit (0.0, 0.25, (now - earLastMs) * 0.001);
    earLastMs = now;
    if (! earPast.empty() && now < earPast.back()[0]) earPast.clear();
    earPast.push_back ({ now, (double) earYaw, (double) earPitch });
    while (earPast.size() > 2 && earPast.front()[0] < now - 800.0) earPast.pop_front();

    const float all = juce::jlimit (0.0f, 1.0f, paramNow ("vrsAll", 1.0f));
    const float lateMs = all * 500.0f * paramNow ("vraLatency", 0.0f);
    const float gain = 1.0f + all * (paramNow ("vraGain", 1.0f) - 1.0f);
    const float lock = juce::jlimit (0.0f, 1.0f, all * paramNow ("vraLock", 0.0f));
    earDrift = wrap180 (earDrift + all * paramNow ("vraDrift", 0.0f) * 10.0f * dt);
    if (lateMs < 1.0f && std::abs (gain - 1.0f) < 1.0e-5f && lock < 1.0e-5f && std::abs (earDrift) < 1.0e-4f)
        return; // (calm)

    // late: the head as it was so long ago
    if (lateMs >= 1.0f)
    {
        const double want = now - lateMs;
        const auto* p = &earPast.front();
        for (const auto& e : earPast)
        {
            if (e[0] > want) break;
            p = &e;
        }
        earYaw = (float) (*p)[1];
        earPitch = (float) (*p)[2];
    }
    // the turn (about where VR began) larger, smaller, turned round, or held (the sound stays in front of the face)
    const float rel = wrap180 (earYaw - vrAnchor.yaw) * gain * (1.0f - lock);
    earYaw = wrap180 (vrAnchor.yaw + rel + earDrift);
    earPitch *= 1.0f - lock;
}

/** every unsettling effect off at once ("gesamt" to 0: brought back with that control), and at once, not eased */
void WalkView::sickCalm()
{
    if (auto* prm = proc.apvts.getParameter ("vrsAll"))
    {
        prm->beginChangeGesture();
        prm->setValueNotifyingHost (0.0f);
        prm->endChangeGesture();
    }
    sick = {};
    sickSpin = 0.0f;
    earDrift = 0.0f;
    sickHold = 0;
    if (vrOn || vrNow) say (rysum::tr ("VR-Taumel: alles ruhig"), 2500);
}

void WalkView::showSick (bool on)
{
    sickOpen = on;
    actSick.setToggleState (on, juce::dontSendNotification);
    if (on && actLook.getToggleState()) showLook (false);
    if (on && glitchOpen) showGlitch (false);
    for (auto& r : sickRows) if (r != nullptr) r->setVisible (on && ! immersive);
    actCalm.setVisible (on && ! immersive);
    resized();
    repaint();
}

void WalkView::makeSickPanel()
{
    struct Row { const char* id; const char* name; const char* tip; };
    static const Row rows[kSickRows] {
        { "vrsAll", "Gesamt", "Wie stark alle Effekte zusammen wirken. 0 = alles ruhig (der rechte Stick gedr\xc3\xbc" "ckt, U oder \xe2\x80\x9e" "Alles ruhig\xe2\x80\x9c setzen ihn auf 0)." },
        { "vrsWarp", "Augen verzerrt", "Jedes Auge f\xc3\xbcr sich verzerrt: das eine gr\xc3\xb6\xc3\x9f" "er, das andere gekippt, eines h\xc3\xb6her \xe2\x80\x93 langsam wechselnd. Die Augen finden kein gemeinsames Bild." },
        { "vrsOneEye", "Ein Auge wandert", "Nur das linke Auge schaut und bewegt sich f\xc3\xbcr sich: zur Seite, hinauf, hinab." },
        { "vrsStutter", "Ruckeln", "Die Bilder ruckeln: jedes bleibt ein paar Bilder lang stehen (unregelm\xc3\xa4\xc3\x9fig) und wandert mit dem Kopf mit." },
        { "vrsLatency", "Verz\xc3\xb6gerung", "Das Bild kommt zu sp\xc3\xa4t (bis 0,4 s): der Saal schwimmt dem Kopf hinterher." },
        { "vrsEyeLag", "Ein Auge versp\xc3\xa4tet", "Das rechte Auge sieht, was das linke vor einem Moment sah (bis 150 ms): bei jeder Kopfbewegung l\xc3\xa4uft der Saal auseinander." },
        { "vrsStereo", "Augenabstand", "1 = wie es ist. Mehr: die Augen weiter auseinander, der Saal ein Modell. 0: flach. Unter 0: die Augen vertauscht \xe2\x80\x93 nah und fern verkehrt." },
        { "vrsGain", "Kopfdrehung", "1 = wie es ist. Mehr: der Blick dreht sich weiter als der Kopf. Unter 0: andersherum." },
        { "vrsSway", "Welt schaukelt", "Der Saal rollt, nickt und hebt sich wie ein Schiff." },
        { "vrsSpin", "Welt dreht sich", "Der Saal dreht sich langsam um dich (links oder rechts, bis 30\xc2\xb0 in der Sekunde)." },
        { "vrsZoom", "Blick atmet", "Der Blick wird weiter und enger, als atme er." },
        { "vrsDark", "Ein Auge dunkel", "Das rechte Auge sieht dunkler: was sich seitlich bewegt, scheint n\xc3\xa4her oder ferner (Pulfrich)." },
        { "vrsSpeed", "Tempo", "Wie schnell das Verzerren, Wandern, Schaukeln und Atmen geht." },
        { "vraLatency", "Ohren versp\xc3\xa4tet", "Der Klang folgt dem Kopf zu sp\xc3\xa4t (bis 0,5 s) \xe2\x80\x93 wie \xe2\x80\x9eVerz\xc3\xb6gerung\xe2\x80\x9c, nur f\xc3\xbcr die Ohren. Das H\xc3\xb6ren verzeiht es (Wenzel), das Auge nicht." },
        { "vraGain", "Ohren Kopfdrehung", "1 = wie es ist. Mehr: der Klang dreht sich weiter als der Kopf. Unter 0: andersherum." },
        { "vraDrift", "Ohren treiben", "Das Klangbild dreht sich langsam weg, w\xc3\xa4hrend das Bild stehen bleibt (bis 10\xc2\xb0 in der Sekunde)." },
        { "vraLock", "Klang am Kopf", "Der Klang dreht sich mit dem Kopf, statt im Saal zu bleiben: er f\xc3\xa4llt in den Kopf (Brimijoin). 100 % = ganz am Kopf." } };
    for (int i = 0; i < kSickRows; ++i)
    {
        auto row = std::make_unique<ParamRow> (proc.apvts, rows[i].id, rysum::tr (rows[i].name), true);
        row->setTooltip (rysum::tr (rows[i].tip));
        row->setWantsKeyboardFocus (false);
        addChildComponent (*row);
        sickRows[(size_t) i] = std::move (row);
    }
    actSick.setWantsKeyboardFocus (false);
    actSick.setClickingTogglesState (true);
    actSick.setTooltip (rysum::tr ("VR-Taumel: Effekte in der Brille, die absichtlich schwindlig machen und \xc3\xbc" "bel werden lassen "
                                   "(jeder auch \xc3\xbc" "ber MIDI, Modulation und den Verlauf). Nur in der Brille, das Fenster bleibt ruhig. "
                                   "Alles aus: rechten Stick dr\xc3\xbc" "cken, U oder \xe2\x80\x9e" "Alles ruhig\xe2\x80\x9c. Im Sitzen benutzen."));
    actSick.onClick = [this] { showSick (actSick.getToggleState()); grabKeyboardFocus(); };
    addChildComponent (actSick);
    actSick.setVisible (juce::JUCEApplicationBase::isStandaloneApp() && vr::available());
    actCalm.setWantsKeyboardFocus (false);
    actCalm.setTooltip (rysum::tr ("Alle VR-Effekte sofort aus (\xe2\x80\x9eGesamt\xe2\x80\x9c auf 0). Auch: rechten Stick dr\xc3\xbc" "cken oder U."));
    actCalm.onClick = [this] { sickCalm(); grabKeyboardFocus(); };
    addChildComponent (actCalm);
}
} // namespace rysum::ui
