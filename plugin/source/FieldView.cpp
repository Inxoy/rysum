#include "FieldView.h"
#include "WalkView.h"
#include "WalkGpu.h"

namespace rysum::ui
{
namespace
{
/** sin(2 pi x) for x in turns, a parabola (within a few per cent: enough for a picture, and fast) */
inline float sinTurn (float x) noexcept
{
    const float y = x - std::floor (x + 0.5f);          // -0.5 .. 0.5
    return 8.0f * y * (1.0f - 2.0f * std::abs (y));
}
/** the colour of each stop's light (as the 3D Saal's "Pfeifenlicht") */
void stopRgb (int s, float* c)
{
    static const float t[8][3] { { 1.00f, 0.77f, 0.42f },    // Praestant 8': gold
                                 { 1.00f, 0.54f, 0.24f },    // Gedackt: amber
                                 { 0.66f, 1.00f, 0.69f },    // Octave 4': pale green
                                 { 0.56f, 0.85f, 1.00f },    // Octave 2': sky blue
                                 { 0.82f, 0.61f, 1.00f },    // Sesquialtera: violet
                                 { 0.75f, 0.91f, 1.00f },    // Mixtur: ice
                                 { 1.00f, 0.35f, 0.29f },    // Trompete: red
                                 { 1.00f, 0.88f, 0.63f } };  // Praestant 16': warm white
    const int i = juce::jlimit (0, 7, s);
    c[0] = t[i][0]; c[1] = t[i][1]; c[2] = t[i][2];
}
constexpr int kShellPoints = 420;
} // namespace

FieldView::FieldView (RysumProcessor& p) : proc (p)
{
    setOpaque (false);           // (the graphics card's picture lies under what JUCE paints; without it paint() fills black)
    setWantsKeyboardFocus (true);
    back.setWantsKeyboardFocus (false);
    controlsBtn.setWantsKeyboardFocus (false);
    insideBtn.setWantsKeyboardFocus (false);
    insideBtn.setClickingTogglesState (true);
    insideBtn.setTooltip (rysum::tr ("In das Klangfeld hineingehen: W, A, S, D oder die Pfeiltasten gehen, Ziehen schaut umher, Umschalt l\xc3\xa4uft, "
                                     "Leertaste springt. Die Ohren gehen mit \xe2\x80\x93 man h\xc3\xb6rt, wo man steht, wie im begehbaren Saal. "
                                     "Escape oder Doppelklick: wieder von au\xc3\x9f" "en."));
    insideBtn.onClick = [this] { setInside (insideBtn.getToggleState()); };
    addAndMakeVisible (insideBtn);
    immerseBtn.setWantsKeyboardFocus (false);
    immerseBtn.setTooltip (rysum::tr ("Nur das Bild, \xc3\xbc" "ber das ganze Fenster: keine Kn\xc3\xb6pfe, keine Schrift. Die Maus schaut sich um "
                                      "(au\xc3\x9f" "en: dreht den Raum). I oder Escape: zur\xc3\xbc" "ck."));
    immerseBtn.onClick = [this] { toggleImmersive(); };
    addAndMakeVisible (immerseBtn);
    back.setTooltip (rysum::tr ("Zur\xc3\xbc" "ck in den begehbaren Saal"));
    back.onClick = [this] { if (onBack) onBack(); };
    addAndMakeVisible (back);
    controlsBtn.setClickingTogglesState (true);
    controlsBtn.setTooltip (rysum::tr ("Die Regler des Klangfelds: Nachleuchten, Korn, Wellen, Wellenfronten, Spiegelquellen, Farbrausch, Zeitlupe, Kamerafahrt. "
                                       "Alle lassen sich modulieren (Rechtsklick) und im Verlauf zeichnen."));
    controlsBtn.onClick = [this] { showControls (controlsBtn.getToggleState()); };
    addAndMakeVisible (controlsBtn);
    struct Row { const char* id; const char* name; const char* tip; };
    static const Row r[kRows] {
        { "fieldTrails", "Nachleuchten", "Wie lange alles nachleuchtet: das Bild f\xc3\xa4llt in sich selbst zur\xc3\xbc" "ck, ein wenig gedreht und vergr\xc3\xb6\xc3\x9f" "ert, und zieht Schlieren." },
        { "fieldGrain", "Korn", "Filmkorn, Farbs\xc3\xa4ume an den R\xc3\xa4ndern, ein weicher, unruhiger Druck." },
        { "fieldWaves", "Wellen", "Die Ebene in Ohrh\xc3\xb6he: das Feld der klingenden Pfeifen als Wellen, die sich \xc3\xbc" "berlagern, ausgel\xc3\xb6scht und verst\xc3\xa4rkt." },
        { "fieldShells", "Wellenfronten", "Jeder Anschlag schickt eine Wellenfront in den Raum, die W\xc3\xa4nde werfen sie zur\xc3\xbc" "ck (die Fronten der Spiegelquellen)." },
        { "fieldEcho", "Spiegelquellen", "Die Spiegelbilder der Pfeifen in W\xc3\xa4nden, Boden und Decke: sie klingen im Feld mit (die ersten Reflexionen) und leuchten blass jenseits der W\xc3\xa4nde." },
        { "fieldColour", "Farbrausch", "Das Licht wandert durch die Farben, Lichtflecken ziehen durch das Bild." },
        { "fieldSlow", "Zeitlupe", "Wie langsam der Schall sich ausbreitet: 0 = schnell, 100 % = ganz langsam, jede Front einzeln zu sehen." },
        { "fieldDrift", "Kamerafahrt", "Wie schnell der Blick um den Raum kreist, und wie sehr das Nachleuchten treibt." } };
    for (int i = 0; i < kRows; ++i)
    {
        auto row = std::make_unique<ParamRow> (proc.apvts, r[i].id, rysum::tr (r[i].name), true);
        row->setTooltip (rysum::tr (r[i].tip));
        row->setWantsKeyboardFocus (false);
        addChildComponent (*row);
        rows[(size_t) i] = std::move (row);
    }
    motes.resize (1400);
    for (auto& m : motes) m = { { rnd(), rnd(), rnd() }, rnd() * 100.0f };
    setSize (800, 500);
}

FieldView::~FieldView() { stopTimer(); }

void FieldView::showControls (bool on)
{
    controlsBtn.setToggleState (on, juce::dontSendNotification);
    for (auto& r : rows) if (r != nullptr) r->setVisible (on);
    resized();
    repaint();
}

void FieldView::resized()
{
    auto r = getLocalBounds().reduced (12, 8).removeFromTop (30);
    back.setBounds (r.removeFromLeft (100));
    controlsBtn.setBounds (r.removeFromRight (90));
    r.removeFromRight (8);
    insideBtn.setBounds (r.removeFromRight (120));
    r.removeFromRight (8);
    immerseBtn.setBounds (r.removeFromRight (90));
    const int pw = juce::jmin (560, getWidth() - 24), ph = 4 * 34 + 16;
    panelArea = { 12, getHeight() - ph - 12, pw, ph };
    auto a = panelArea.reduced (10, 8);
    const int cw = (a.getWidth() - 20) / 2;
    for (int i = 0; i < kRows; ++i)
        if (rows[(size_t) i] != nullptr)
            rows[(size_t) i]->setBounds (a.getX() + (i / 4) * (cw + 20), a.getY() + (i % 4) * 34, cw, 32);
}

void FieldView::visibilityChanged()
{
    if (isVisible() && ! testMode)
    {
        lastStamp = 0.0;
        startTimerHz (60);
        if (isShowing()) grabKeyboardFocus();
        if (inside && walker != nullptr) walker->walkFromField (true);      // (stand where the last walk stopped)
        if (inside && isShowing()) grabKeyboardFocus();
    }
    else
    {
        stopTimer();
        gpu.reset();
        setImmersive (false);
        if (inside && walker != nullptr) walker->walkFromField (false);
    }
}

void FieldView::updateGpu()
{
    if (gpu != nullptr && gpu->hasFailed())
    {
        // the card or its driver cannot do it: the processor draws from now on
        gpuNote = gpu->failure().upToFirstOccurrenceOf ("\n", false, false).substring (0, 70).trim();
        gpuGaveUp = true;
        gpu.reset();
        repaint();
        return;
    }
    const bool want = WalkView::gpuWanted() && ! testMode && ! gpuGaveUp && isShowing() && getPeer() != nullptr;
    if (! want) { if (gpu != nullptr) { gpu.reset(); repaint(); } gpuWaiting = 0; return; }
    if (gpu == nullptr) { gpu = std::make_unique<rysum::FieldGpu>(); gpuWaiting = 0; repaint(); }
    gpu->attachTo (*this);
    rysum::GpuPicture::letInputThrough (*this);
    if (! gpu->isReady() && ++gpuWaiting > 240)
    {
        gpuNote = rysum::tr ("kein OpenGL 3.2");
        gpuGaveUp = true;
        gpu.reset();
        repaint();
    }
}

juce::String FieldView::pictureInfo() const
{
    if (gpuOn()) return rysum::tr ("Grafikkarte (") + gpu->cardName() + "), " + juce::String (gpu->framesPerSecond(), 0) + rysum::tr (" Bilder/s");
    return rysum::tr ("Prozessor") + (gpuNote.isNotEmpty() ? rysum::tr (" (Grafikkarte: ") + gpuNote + ")" : juce::String());
}

void FieldView::toggleImmersive()
{
    if (immersive) { setImmersive (false); return; }
    if (! isShowing() && ! testMode) return;
    if (prepareImmersive && prepareImmersive())
        juce::Timer::callAfterDelay (160, [safe = juce::Component::SafePointer<FieldView> (this)] {
            if (safe == nullptr) return;
            if (safe->isShowing()) safe->setImmersive (true);
            else if (safe->onImmersive) safe->onImmersive (false);
        });
    else
        setImmersive (true);
}

void FieldView::setImmersive (bool on)
{
    if (on == immersive) return;
    if (on && ! isShowing() && ! testMode) return;
    immersive = on;
    if (on) for (auto* c : getChildren()) c->setVisible (false);
    else
    {
        back.setVisible (true); controlsBtn.setVisible (true); insideBtn.setVisible (true); immerseBtn.setVisible (true);
        showControls (controlsBtn.getToggleState());
    }
    setMouseCursor (on && ! testMode ? juce::MouseCursor::NoCursor : juce::MouseCursor::NormalCursor);
    lockFresh = true;
    unfocused = 0;
    if (onImmersive) onImmersive (on);
    if (on && isShowing()) grabKeyboardFocus();
    repaint();
}

void FieldView::pollLockedMouse()
{
    if (! immersive || testMode || ! hasKeyboardFocus (false)) return;
    // the pointer's way since the last look (on the screen); hidden, and put back to the middle before it leaves
    auto mouse = juce::Desktop::getInstance().getMainMouseSource();
    const auto now = mouse.getScreenPosition();
    if (! lockFresh)
    {
        const auto d = now - lockRef;
        if (std::abs (d.x) + std::abs (d.y) > 0.01f)
        {
            if (inside && walker != nullptr) walker->fieldLook (d.x * 0.68f, d.y * 0.68f);
            else
            {
                orbitYaw -= d.x * 0.004f;
                orbitPitch = juce::jlimit (-0.2f, 1.45f, orbitPitch + d.y * 0.003f);
            }
        }
    }
    lockFresh = false;
    lockRef = now;
    const auto centre = getScreenBounds().getCentre().toFloat();
    if (now.getDistanceFrom (centre) > 60.0f)
    {
        mouse.setScreenPosition (centre);
        lockRef = mouse.getScreenPosition();
    }
}

void FieldView::mouseMove (const juce::MouseEvent&) { pollLockedMouse(); }

void FieldView::setInside (bool on)
{
    if (walker == nullptr) on = false;
    insideBtn.setToggleState (on, juce::dontSendNotification);
    insideBtn.setButtonText (rysum::tr (on ? "Von au\xc3\x9f" "en" : "Hineingehen"));
    if (on == inside) return;
    inside = on;
    if (walker != nullptr) walker->walkFromField (on);
    if (on && isShowing()) grabKeyboardFocus();
    repaint();
}

void FieldView::walkForTest (double dt, bool fwd, bool bwd, bool left, bool right, float turnKeys)
{
    walkKeys[0] = fwd; walkKeys[1] = bwd; walkKeys[2] = left; walkKeys[3] = right;
    testTurn = turnKeys;
    testWalk = true;
    const int n = juce::jmax (1, juce::roundToInt (dt * 60.0));
    for (int i = 0; i < n; ++i) frame (dt / n);
    testWalk = false;
}

bool FieldView::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::escapeKey && immersive) { setImmersive (false); return true; }
    if (k == juce::KeyPress::escapeKey && inside) { setInside (false); return true; }
    if ((k.getKeyCode() == 'I' || k.getKeyCode() == 'i') && ! k.getModifiers().isCtrlDown() && ! k.getModifiers().isCommandDown())
    {
        toggleImmersive();
        return true;
    }
    const int c = k.getKeyCode();
    const bool walkKey = c == 'W' || c == 'A' || c == 'S' || c == 'D' || c == 'w' || c == 'a' || c == 's' || c == 'd'
                         || c == juce::KeyPress::upKey || c == juce::KeyPress::downKey || c == juce::KeyPress::leftKey
                         || c == juce::KeyPress::rightKey || c == juce::KeyPress::spaceKey;
    if (walkKey && ! inside && walker != nullptr && ! k.getModifiers().isCommandDown()) setInside (true);
    return walkKey && inside;
}

void FieldView::timerCallback()
{
    if (! isShowing()) { lastStamp = 0.0; return; }        // (visible, but its window is not on the screen yet)
    const double now = juce::Time::getMillisecondCounterHiRes();
    const double dt = lastStamp > 0.0 ? juce::jlimit (0.0, 0.1, (now - lastStamp) / 1000.0) : 1.0 / 50.0;
    lastStamp = now;
    if (immersive)
    {
        // without the keyboard the mouse is let go: the view goes back a moment later
        if (hasKeyboardFocus (false)) { unfocused = 0; pollLockedMouse(); }
        else if (++unfocused > 3) setImmersive (false);
    }
    updateGpu();
    frame (dt);
    if (! gpuOn()) repaint();
    else if ((int) (now / 1000.0) != (int) ((now - dt * 1000.0) / 1000.0) && ! immersive)
        repaint (getLocalBounds().removeFromBottom (32));          // (once a second: the line that says who draws)
}

void FieldView::stepForTest (int frames, double dt)
{
    for (int i = 0; i < frames; ++i) frame (dt);
}

FieldView::Look FieldView::readLook() const
{
    auto v = [this] (const char* id, float def)
    {
        auto* prm = proc.apvts.getParameter (id);
        if (prm == nullptr) return def;
        const int i = proc.getParamIndex (id);
        const float mn = proc.getModulatedNorm (i);
        if (! std::isnan (mn)) return prm->convertFrom0to1 (juce::jlimit (0.0f, 1.0f, mn));
        if (auto* raw = proc.apvts.getRawParameterValue (id)) return raw->load();
        return def;
    };
    Look l;
    l.trails = v ("fieldTrails", 0.6f); l.grain = v ("fieldGrain", 0.5f); l.waves = v ("fieldWaves", 0.7f);
    l.shells = v ("fieldShells", 0.6f); l.colour = v ("fieldColour", 0.5f); l.slow = v ("fieldSlow", 0.5f);
    l.drift = v ("fieldDrift", 0.3f); l.echo = v ("fieldEcho", 0.5f);
    return l;
}

// ------------------------------------------------------------------------------------------------ the room

void FieldView::readRoom()
{
    RoomParams now = proc.readParams().roomAt (0);
    const auto& h = proc.engine.heard[0];
    now.width = h.W.load(); now.length = h.L.load(); now.height = h.H.load(); now.size = 1.0f;
    now.listenerX = h.Lx.load(); now.listenerY = h.Ly.load();
    now.shape = h.shape.load(); now.shapeAmt = h.shapeAmt.load();
    finishPlan (now, proc.getDrawnPlan (0));
    W = now.W(); L = now.L(); H = now.H();
    const auto lp = listenerPos (now);
    home = { lp.x, lp.y, lp.z };
    listener = home;
    plan.clear();
    const int n = now.box() || now.plan.n < 3 ? 4 : now.plan.n;
    for (int i = 0; i < n; ++i)
    {
        if (now.box() || now.plan.n < 3)
        {
            const float c[4][2] { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
            plan.push_back ({ c[i][0] * W, c[i][1] * L });
        }
        else plan.push_back ({ now.plan.x[(size_t) i] * W, now.plan.y[(size_t) i] * L });
    }
    // (inwards: towards the middle of the plan)
    float cx = 0, cy = 0;
    for (auto& q : plan) { cx += q.x; cy += q.y; }
    cx /= (float) plan.size(); cy /= (float) plan.size();
    walls.clear();
    for (size_t i = 0; i < plan.size(); ++i)
    {
        const auto a = plan[i], b = plan[(i + 1) % plan.size()];
        const float len = a.getDistanceFrom (b);
        if (len < 1.0e-3f) continue;
        V3 nrm { -(b.y - a.y) / len, (b.x - a.x) / len, 0.0f };
        if ((cx - a.x) * nrm.x + (cy - a.y) * nrm.y < 0.0f) nrm = nrm * -1.0f;
        walls.push_back ({ { a.x, a.y, 0.0f }, { b.x, b.y, 0.0f }, nrm, len });
    }
}

bool FieldView::insideRoom (V3 p, float m) const
{
    if (p.z < -m || p.z > H + m || plan.size() < 3) return false;
    // (the plan need not be convex: the crossings decide)
    bool in = false;
    for (size_t i = 0, j = plan.size() - 1; i < plan.size(); j = i++)
        if (((plan[i].y > p.y) != (plan[j].y > p.y))
            && (p.x < (plan[j].x - plan[i].x) * (p.y - plan[i].y) / (plan[j].y - plan[i].y + 1.0e-9f) + plan[i].x))
            in = ! in;
    return in;
}

// ------------------------------------------------------------------------------------------------ the sources

void FieldView::gather (const EngineParams& params, double now, const Look& lk)
{
    sources.clear();
    const auto& r0 = params.roomAt (0);
    const bool pipesInRoom = params.room.on && ((! r0.box() && (proc.engine.listenerXNow.load() != 0.0f || proc.engine.listenerYNow.load() != 0.0f))
                                                || proc.engine.meshActive.load());
    RoomParams rr = r0;
    rr.width = W; rr.length = L; rr.height = H; rr.size = 1.0f;
    for (int s = 0; s < kNumStops; ++s)
    {
        if (! params.stopOn[(size_t) s]) { for (auto& v : glow[(size_t) s]) v = 0.0f; continue; }
        const uint64_t sounding = proc.engine.soundingMask[(size_t) s].load();
        for (int k = 0; k < kNumKeys; ++k)
        {
            auto& gl = glow[(size_t) s][(size_t) k];
            const float before = gl;
            if (proc.engine.muted[(size_t) s][(size_t) k].load()) { gl = 0.0f; continue; }
            if ((sounding >> k) & 1)
            {
                const float tgt = proc.engine.windShown (s, k);
                gl = gl < tgt ? juce::jmin (tgt, gl + 0.35f) : juce::jmax (tgt, gl * 0.92f);
            }
            else gl *= 0.9f;
            if (gl < 0.02f) continue;
            // where the pipe is: as the 3D Saal shows it
            V3 p;
            Vec3f b;
            if (proc.engine.bodyAt (s, k, b)) p = { b.x, b.y, b.z };
            else
            {
                const Pos pos = proc.engine.displayPosition (s, k, params);
                if (pipesInRoom)
                {
                    const auto q = roomPoint (rr, pos);
                    p = { q.x, q.y, q.z };
                }
                else
                {
                    const float a = juce::degreesToRadians (pos.az), e = juce::degreesToRadians (pos.el);
                    p = { home.x - std::sin (a) * std::cos (e) * pos.dist, home.y + std::cos (a) * std::cos (e) * pos.dist,
                          home.z + std::sin (e) * pos.dist };
                }
            }
            float len, rad;
            pipeSizeOf (s, k, len, rad);
            Source src;
            src.p = p; src.amp = gl; src.stop = s;
            src.lambda = juce::jmax (0.9f, 2.0f * len * (s == 1 ? 2.0f : 1.0f));
            float c[3];
            stopRgb (s, c);
            tint (c, src.rgb);
            sources.push_back (src);
            // an attack: a wavefront, and its mirror images in the walls, the floor and the ceiling (the reflections)
            if (before < 0.1f && gl >= 0.25f && lk.shells > 0.0f)
            {
                Shell sh;
                sh.c = p; sh.t0 = waveClock; sh.amp = gl; sh.image = false;
                std::copy (src.rgb, src.rgb + 3, sh.rgb);
                shells.push_back (sh);
                if (lk.echo > 0.0f)
                {
                    for (const auto& w : walls)
                    {
                        const float d = (p.x - w.a.x) * w.n.x + (p.y - w.a.y) * w.n.y;
                        Shell im = sh;
                        im.c = p - w.n * (2.0f * d);
                        im.amp = gl * 0.65f * lk.echo; im.image = true;
                        shells.push_back (im);
                    }
                    Shell fl = sh; fl.c.z = -p.z; fl.amp = gl * 0.65f * lk.echo; fl.image = true; shells.push_back (fl);
                    Shell ce = sh; ce.c.z = 2.0f * H - p.z; ce.amp = gl * 0.65f * lk.echo; ce.image = true; shells.push_back (ce);
                }
            }
        }
    }
    juce::ignoreUnused (now);
    // the strongest pipes count for the field (and their mirror images)
    std::sort (sources.begin(), sources.end(), [] (const Source& a, const Source& b) { return a.amp > b.amp; });
    if (sources.size() > 40) sources.resize (40);
    images.clear();
    if (lk.echo > 0.0f)
    {
        const size_t nImg = juce::jmin<size_t> (sources.size(), 10);
        for (size_t i = 0; i < nImg; ++i)
        {
            const auto& s = sources[i];
            auto add = [&] (V3 at)
            {
                Source im = s;
                im.p = at; im.amp = s.amp * 0.55f * lk.echo;
                images.push_back (im);
            };
            for (const auto& w : walls)
            {
                const float d = (s.p.x - w.a.x) * w.n.x + (s.p.y - w.a.y) * w.n.y;
                add (s.p - w.n * (2.0f * d));
            }
            add ({ s.p.x, s.p.y, -s.p.z });
            add ({ s.p.x, s.p.y, 2.0f * H - s.p.z });
        }
    }
    imagesNow = (int) images.size();
    // (old fronts go: beyond the room, or too many)
    const float far = 2.2f * std::sqrt (W * W + L * L + H * H);
    const float cvis = 1.5f + 30.0f * (1.0f - lk.slow) * (1.0f - lk.slow);
    shells.erase (std::remove_if (shells.begin(), shells.end(), [&] (const Shell& s) { return (float) (waveClock - s.t0) * cvis > far; }), shells.end());
    if (shells.size() > 220) shells.erase (shells.begin(), shells.begin() + (long) (shells.size() - 220));
}

// ------------------------------------------------------------------------------------------------ drawing

void FieldView::ensureBuffers()
{
    const int w = testMode ? 640 : 560;
    const int h = juce::jmax (120, juce::roundToInt ((float) w * (float) juce::jmax (1, getHeight()) / (float) juce::jmax (1, getWidth())));
    if (w == bw && h == bh) return;
    bw = w; bh = h;
    acc.assign ((size_t) (bw * bh * 3), 0.0f);
    prev.assign ((size_t) (bw * bh * 3), 0.0f);
    picture = juce::Image (juce::Image::RGB, bw, bh, true);
}

bool FieldView::project (V3 p, float& x, float& y, float& depth) const
{
    const V3 d = p - V3 { cam[9], cam[10], cam[11] };
    depth = d.x * cam[6] + d.y * cam[7] + d.z * cam[8];
    if (depth < 0.15f) return false;
    x = 0.5f * (float) bw + focal * (d.x * cam[0] + d.y * cam[1] + d.z * cam[2]) / depth;
    y = 0.5f * (float) bh - focal * (d.x * cam[3] + d.y * cam[4] + d.z * cam[5]) / depth;
    return x > -40.0f && y > -40.0f && x < (float) bw + 40.0f && y < (float) bh + 40.0f;
}

void FieldView::splat (float x, float y, float r, float g, float b)
{
    if (toCard)
    {
        if (x < 0.0f || y < 0.0f || x >= (float) (bw - 1) || y >= (float) (bh - 1)) return;
        cardFrame.points.insert (cardFrame.points.end(), { x, y, r, g, b });
        return;
    }
    const int ix = (int) std::floor (x), iy = (int) std::floor (y);
    if (ix < 0 || iy < 0 || ix >= bw - 1 || iy >= bh - 1) return;
    const float fx = x - (float) ix, fy = y - (float) iy;
    const float w[4] { (1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy };
    const int at[4] { (iy * bw + ix) * 3, (iy * bw + ix + 1) * 3, ((iy + 1) * bw + ix) * 3, ((iy + 1) * bw + ix + 1) * 3 };
    for (int i = 0; i < 4; ++i)
    {
        acc[(size_t) at[i]] += w[i] * r; acc[(size_t) at[i] + 1] += w[i] * g; acc[(size_t) at[i] + 2] += w[i] * b;
    }
}

void FieldView::blob (float x, float y, float rad, float r, float g, float b)
{
    rad = juce::jlimit (1.0f, 60.0f, rad);
    if (toCard)
    {
        if (x + rad < 0.0f || y + rad < 0.0f || x - rad > (float) bw || y - rad > (float) bh) return;
        cardFrame.addDisc (x, y, rad, r, g, b);
        return;
    }
    const int x0 = juce::jmax (0, (int) (x - rad)), x1 = juce::jmin (bw - 1, (int) (x + rad) + 1);
    const int y0 = juce::jmax (0, (int) (y - rad)), y1 = juce::jmin (bh - 1, (int) (y + rad) + 1);
    const float inv = 1.0f / (rad * rad);
    for (int yy = y0; yy <= y1; ++yy)
        for (int xx = x0; xx <= x1; ++xx)
        {
            const float d2 = ((float) xx - x) * ((float) xx - x) + ((float) yy - y) * ((float) yy - y);
            float w = 1.0f - d2 * inv;
            if (w <= 0.0f) continue;
            w *= w;
            float* px = &acc[(size_t) ((yy * bw + xx) * 3)];
            px[0] += w * r; px[1] += w * g; px[2] += w * b;
        }
}

void FieldView::point (V3 p, float r, float g, float b, float size)
{
    float x, y, d;
    if (! project (p, x, y, d)) return;
    // (fog far away; close to the eye a point fades out instead of standing in front of everything)
    const float near = juce::jlimit (0.0f, 1.0f, (d - 0.15f) / 0.7f);
    const float fog = near * near / (1.0f + 0.025f * d);
    if (fog <= 0.0f) return;
    if (size <= 1.0f) splat (x, y, r * fog, g * fog, b * fog);
    else blob (x, y, size, r * fog, g * fog, b * fog);
}

void FieldView::tint (const float* in, float* out) const
{
    for (int i = 0; i < 3; ++i)
        out[i] = juce::jmax (0.0f, hueMat[i * 3] * in[0] + hueMat[i * 3 + 1] * in[1] + hueMat[i * 3 + 2] * in[2]);
}

void FieldView::frame (double dt)
{
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    ensureBuffers();
    const Look lk = readLook();
    const auto params = proc.readParams();
    readRoom();
    clock += dt;
    const float cvis = 1.5f + 30.0f * (1.0f - lk.slow) * (1.0f - lk.slow);       // the speed of sound shown (m/s)
    waveClock += dt;
    // the colours wander: a turn of the hue around the grey axis (Rodrigues), faster with "Farbrausch"
    hueTurn += (float) dt * (0.04f + 0.5f * lk.colour * lk.colour);
    {
        const float a = hueTurn * lk.colour, c = std::cos (a), s = std::sin (a), k = (1.0f - c) / 3.0f, q = std::sqrt (1.0f / 3.0f) * s;
        const float m[9] { c + k, k - q, k + q, k + q, c + k, k - q, k - q, k + q, c + k };
        std::copy (m, m + 9, hueMat);
    }
    gather (params, clock, lk);
    {
        const float db = proc.engine.tailLevelNow.load();
        const float tgt = juce::jlimit (0.0f, 1.0f, (db + 70.0f) / 55.0f);
        tailLin += (tgt - tailLin) * (1.0f - std::exp (-(float) dt * 4.0f));
    }

    // the camera: around the middle of the room, turning by itself ("Kamerafahrt") - or inside, with the walking body
    const float diag = std::sqrt (W * W + L * L + H * H);
    V3 eye, fwd;
    if (inside && walker != nullptr)
    {
        bool f = false, b = false, l = false, r = false, fast = false, jump = false;
        float turn = 0.0f;
        if (testWalk) { f = walkKeys[0]; b = walkKeys[1]; l = walkKeys[2]; r = walkKeys[3]; turn = testTurn; }
        else if (hasKeyboardFocus (false))
        {
            auto down = [] (int code) { return juce::KeyPress::isKeyCurrentlyDown (code); };
            f = down ('W') || down ('w') || down (juce::KeyPress::upKey);
            b = down ('S') || down ('s') || down (juce::KeyPress::downKey);
            l = down ('A') || down ('a');
            r = down ('D') || down ('d');
            if (down (juce::KeyPress::leftKey)) turn += 1.0f;
            if (down (juce::KeyPress::rightKey)) turn -= 1.0f;
            fast = juce::ModifierKeys::getCurrentModifiersRealtime().isShiftDown();
            jump = down (juce::KeyPress::spaceKey);
        }
        walker->fieldAdvance (dt, f, b, l, r, turn, fast, jump);
        eye = walker->fieldEye();
        listener = eye;                                     // (the ears go along: the engine hears from here)
        const float ya = juce::degreesToRadians (walker->yawNow()), pa = juce::degreesToRadians (juce::jlimit (-85.0f, 85.0f, walker->pitchNow()));
        fwd = { -std::sin (ya) * std::cos (pa), std::cos (ya) * std::cos (pa), std::sin (pa) };
        focal = 0.5f * (float) bw;                          // (wider than outside: about 90 degrees across)
    }
    else
    {
        if (! testMode) orbitYaw += (float) dt * (0.02f + 0.35f * lk.drift * lk.drift);
        const V3 centre { W * 0.5f, L * 0.5f, H * 0.42f };
        const float dist = 0.95f * diag / juce::jlimit (0.3f, 4.0f, zoom);
        eye = centre + V3 { std::cos (orbitPitch) * std::sin (orbitYaw), -std::cos (orbitPitch) * std::cos (orbitYaw), std::sin (orbitPitch) } * dist;
        fwd = normalised (centre - eye);
        focal = 0.78f * (float) bw;
    }
    const V3 right = normalised (cross (fwd, { 0, 0, 1 }));
    const V3 up = cross (right, fwd);
    const float cm[12] { right.x, right.y, right.z, up.x, up.y, up.z, fwd.x, fwd.y, fwd.z, eye.x, eye.y, eye.z };
    std::copy (cm, cm + 12, cam);

    // ---- the picture falls back into itself: a little zoomed and turned, drifting up like smoke, fading
    toCard = gpuOn() || cardFramesTest;
    {
        const float decay = std::pow (0.45f + 0.52f * lk.trails, (float) dt * 60.0f);
        const float zoomFb = 1.0f + (0.002f + 0.01f * lk.drift) * (float) dt * 60.0f;
        const float rot = (0.0015f + 0.004f * lk.drift) * std::sin ((float) clock * 0.23f) * (float) dt * 60.0f;
        const float rise = (0.2f + 0.8f * lk.drift) * (float) dt * 60.0f;
        if (toCard)
        {
            cardFrame.clear();
            cardFrame.w = bw; cardFrame.h = bh;
            cardFrame.decay = decay; cardFrame.zoom = zoomFb; cardFrame.rot = rot; cardFrame.rise = rise;
        }
        else
        {
        const float cx = 0.5f * (float) bw, cy = 0.5f * (float) bh, cr = std::cos (rot), sr = std::sin (rot);
        std::swap (acc, prev);
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x)
            {
                const float dx = ((float) x - cx) / zoomFb, dy = ((float) y - cy) / zoomFb;
                const float sx = cx + cr * dx + sr * dy, sy = cy - sr * dx + cr * dy + rise;
                float* o = &acc[(size_t) ((y * bw + x) * 3)];
                const int ix = (int) std::floor (sx), iy = (int) std::floor (sy);
                if (ix < 0 || iy < 0 || ix >= bw - 1 || iy >= bh - 1) { o[0] = o[1] = o[2] = 0.0f; continue; }
                const float fx = sx - (float) ix, fy = sy - (float) iy;
                const float* a = &prev[(size_t) ((iy * bw + ix) * 3)];
                const float* b = a + 3;
                const float* c = a + bw * 3;
                const float* d = c + 3;
                for (int ch = 0; ch < 3; ++ch)
                    o[ch] = decay * ((a[ch] * (1 - fx) + b[ch] * fx) * (1 - fy) + (c[ch] * (1 - fx) + d[ch] * fx) * fy);
            }
        }
    }
    // (new light: as much as fades, so the picture keeps its level however long it glows on)
    const float fresh = (1.0f - std::pow (0.45f + 0.52f * lk.trails, (float) dt * 60.0f)) / (1.0f - std::pow (0.73f, (float) dt * 60.0f));

    // ---- wandering patches of coloured light ("Farbrausch")
    if (lk.colour > 0.0f)
    {
        for (int i = 0; i < 3; ++i)
        {
            const float ph = (float) clock * (0.07f + 0.03f * (float) i) + (float) i * 2.1f;
            const float x = (0.5f + 0.42f * std::sin (ph * 1.3f + (float) i)) * (float) bw;
            const float y = (0.5f + 0.38f * std::cos (ph * 0.9f + 2.0f * (float) i)) * (float) bh;
            float c[3] { i == 0 ? 1.0f : 0.3f, i == 1 ? 0.9f : 0.25f, i == 2 ? 1.0f : 0.35f }, t[3];
            tint (c, t);
            const float a = 0.05f * lk.colour * fresh * (0.6f + 0.4f * std::sin (ph * 3.0f));
            blob (x, y, 0.55f * (float) bw, t[0] * a, t[1] * a, t[2] * a);
        }
    }

    // the field at a point: the pipes and their mirror images, each a spreading wave (amplitude, then the sign of now)
    const float waveScale = 1.0f;
    auto field = [&] (V3 p, bool withImages)
    {
        float sum = 0.0f;
        auto one = [&] (const Source& s)
        {
            const V3 d = p - s.p;
            const float r = std::sqrt (dot (d, d));
            const float f = juce::jlimit (0.15f, 2.4f, cvis / s.lambda);
            sum += s.amp / (1.0f + 0.35f * r) * sinTurn (r / s.lambda - (float) waveClock * f);
        };
        for (const auto& s : sources) one (s);
        if (withImages) for (const auto& s : images) one (s);
        return sum * waveScale;
    };
    float mix[3] { 0.55f, 0.65f, 0.85f };
    {
        float tot = 0.0f, m[3] {};
        for (const auto& s : sources) { for (int c = 0; c < 3; ++c) m[c] += s.amp * s.rgb[c]; tot += s.amp; }
        if (tot > 1.0e-3f) for (int c = 0; c < 3; ++c) mix[c] = m[c] / tot;
    }
    float cool[3], coolIn[3] { 0.35f, 0.55f, 1.0f };
    tint (coolIn, cool);

    // ---- the room: points on its surfaces, drawn anew every frame (so they shimmer), lit where the sound reaches them
    {
        float area = 2.0f * W * L;
        for (const auto& w : walls) area += w.len * H;
        const int n = inside ? 6000 : 3600;
        for (int i = 0; i < n; ++i)
        {
            float pick = rnd() * area;
            V3 p;
            if (pick < 2.0f * W * L)
            {
                int guard = 0;
                do p = { rnd() * W, rnd() * L, pick < W * L ? 0.0f : H }; while (! insideRoom (p) && ++guard < 6);
            }
            else
            {
                pick -= 2.0f * W * L;
                const Wall* w = &walls.back();
                for (const auto& ww : walls) { if (pick < ww.len * H) { w = &ww; break; } pick -= ww.len * H; }
                const float t = rnd();
                p = { w->a.x + (w->b.x - w->a.x) * t, w->a.y + (w->b.y - w->a.y) * t, rnd() * H };
            }
            const float f = sources.empty() ? 0.0f : field (p, false);
            const float lit = 0.11f + 0.75f * std::abs (f);
            const float* c = f >= 0.0f ? mix : cool;
            const float a = lit * fresh * (inside ? 1.9f : 1.4f);
            point (p, c[0] * a + 0.03f * fresh, c[1] * a + 0.03f * fresh, c[2] * a + 0.04f * fresh);
        }
        // the edges, dotted
        auto edge = [&] (V3 a, V3 b)
        {
            const float len = std::sqrt (dot (b - a, b - a));
            const int steps = juce::jmax (2, (int) (len / 0.12f));
            for (int i = 0; i <= steps; ++i)
            {
                const V3 p = a + (b - a) * ((float) i / (float) steps) + V3 { (rnd() - 0.5f) * 0.05f, (rnd() - 0.5f) * 0.05f, (rnd() - 0.5f) * 0.05f };
                point (p, 0.22f * fresh, 0.24f * fresh, 0.28f * fresh);
            }
        };
        for (const auto& w : walls)
        {
            edge (w.a, w.b);
            edge (w.a + V3 { 0, 0, H }, w.b + V3 { 0, 0, H });
            edge (w.a, w.a + V3 { 0, 0, H });
        }
    }

    // ---- the plane at ear height: the field as waves that cross, cancel and add up
    if (lk.waves > 0.0f && ! sources.empty())
    {
        const int g = 104;
        const float step = juce::jmax (W, L) / (float) g;
        // (inside, a plane at the height of the eyes would be seen edge on: it lies a little lower, under the gaze)
        const float planeZ = inside ? juce::jmax (0.2f, listener.z - 0.9f) : listener.z;
        for (float y = step * 0.5f; y < L; y += step)
            for (float x = step * 0.5f; x < W; x += step)
            {
                V3 p { x + (rnd() - 0.5f) * step * 0.6f, y + (rnd() - 0.5f) * step * 0.6f, planeZ };
                if (! insideRoom (p)) continue;
                const float f = field (p, true);
                p.z += 0.45f * lk.waves * f;
                const float* c = f >= 0.0f ? mix : cool;
                const float a = (0.07f + 1.6f * std::abs (f)) * lk.waves * fresh * (inside ? 1.5f : 1.0f);
                point (p, c[0] * a, c[1] * a, c[2] * a);
            }
    }

    // ---- the wavefronts of the attacks; a mirror image's front is shown where it is inside the room: the reflection
    if (lk.shells > 0.0f)
    {
        static std::array<V3, kShellPoints> dirs = []
        {
            std::array<V3, kShellPoints> d;
            const float ga = juce::MathConstants<float>::pi * (3.0f - std::sqrt (5.0f));
            for (int i = 0; i < kShellPoints; ++i)
            {
                const float z = 1.0f - 2.0f * ((float) i + 0.5f) / (float) kShellPoints, r = std::sqrt (1.0f - z * z);
                d[(size_t) i] = { r * std::cos (ga * (float) i), r * std::sin (ga * (float) i), z };
            }
            return d;
        }();
        for (const auto& s : shells)
        {
            const float R = (float) (waveClock - s.t0) * cvis;
            if (R <= 0.05f) continue;
            const float a = s.amp * lk.shells * std::exp (-R / (0.45f * diag)) / (1.0f + 0.15f * R) * fresh * 1.6f;
            if (a < 0.003f) continue;
            const float jitter = 0.04f + 0.02f * R;
            for (const auto& d : dirs)
            {
                const V3 p = s.c + d * (R + (rnd() - 0.5f) * jitter);
                if (! insideRoom (p)) continue;
                point (p, s.rgb[0] * a, s.rgb[1] * a, s.rgb[2] * a);
            }
        }
    }

    // ---- the reverb: a haze drifting through the room, as dense as the tail is loud
    if (tailLin > 0.01f)
    {
        const float tt = (float) clock;
        for (auto& m : motes)
        {
            V3 p { m.p.x * W, m.p.y * L, m.p.z * H };
            const V3 v { std::sin (p.y * 0.35f + tt * 0.3f + m.seed), std::cos (p.x * 0.3f - tt * 0.25f + m.seed * 0.5f), 0.4f * std::sin (tt * 0.5f + m.seed * 7.0f) };
            p = p + v * (0.6f * (float) dt);
            m.p = { std::fmod (p.x / W + 1.0f, 1.0f), std::fmod (p.y / L + 1.0f, 1.0f), std::fmod (p.z / H + 1.0f, 1.0f) };
            if (! insideRoom (p)) continue;
            const float tw = 0.5f + 0.5f * std::sin (tt * 2.0f + m.seed * 13.0f);
            const float a = tailLin * 0.35f * tw * fresh;
            point (p, mix[0] * a, mix[1] * a, mix[2] * a);
        }
    }

    // ---- the pipes (blooms of their colour) and their mirror images beyond the walls (pale)
    for (const auto& s : sources)
    {
        float x, y, d;
        if (! project (s.p, x, y, d)) continue;
        const float size = (0.25f + 0.5f * s.amp) * focal / d;
        const float a = s.amp * fresh * juce::jlimit (0.0f, 1.0f, (d - 0.15f) / 0.9f);
        const float halo = inside ? juce::jmin (size * 2.5f, 0.05f * (float) bw) : size * 2.5f;
        const float core = inside ? juce::jmin (size * 0.5f, 0.012f * (float) bw) : size * 0.5f;
        const float h = inside ? 0.12f : 0.25f;
        blob (x, y, halo, s.rgb[0] * a * h, s.rgb[1] * a * h, s.rgb[2] * a * h);
        blob (x, y, juce::jmax (1.5f, core), s.rgb[0] * a * 0.9f, s.rgb[1] * a * 0.9f, s.rgb[2] * a * 0.9f);
    }
    for (const auto& s : images)
    {
        float x, y, d;
        if (! project (s.p, x, y, d)) continue;
        const float size = (0.2f + 0.4f * s.amp) * focal / d;
        const float a = s.amp * fresh * 0.5f;
        blob (x, y, size * 1.6f, s.rgb[0] * a * 0.3f, s.rgb[1] * a * 0.3f, s.rgb[2] * a * 0.3f);
    }

    // ---- the listener: a small ring at the ears, and dotted lines to the loudest pipes
    {
        for (int i = 0; i < 40 && ! inside; ++i)       // (inside the ears are where the eyes are)
        {
            const float a = juce::MathConstants<float>::twoPi * (float) i / 40.0f;
            point (listener + V3 { 0.35f * std::cos (a), 0.35f * std::sin (a), 0.0f }, 0.5f * fresh, 0.5f * fresh, 0.55f * fresh);
        }
        for (size_t i = 0; i < sources.size() && i < 5; ++i)
        {
            const auto& s = sources[i];
            for (int j = inside ? 3 : 1; j < 24; ++j)
            {
                const V3 p = listener + (s.p - listener) * ((float) j / 24.0f);
                const float a = 0.18f * s.amp * fresh;
                point (p, s.rgb[0] * a, s.rgb[1] * a, s.rgb[2] * a);
            }
        }
    }

    // ---- into the picture: tone, colour fringes, grain, the dark edges (on the card: its last pass)
    if (toCard)
    {
        cardFrame.fringe = (0.8f + 3.5f * lk.grain) * (0.5f + 0.5f * lk.colour);
        cardFrame.grain = 0.03f + 0.16f * lk.grain;
        cardFrame.seed = (float) ((uint32_t) (clock * 997.0) & 0xffffffu);
        lastCardPoints = (int) (cardFrame.points.size() / 5 + cardFrame.discs.size() / 42);
        if (gpuOn()) gpu->submit (cardFrame);
        toCard = false;
    }
    else
    {
        juce::Image::BitmapData bd (picture, juce::Image::BitmapData::writeOnly);
        const float cx = 0.5f * (float) bw, cy = 0.5f * (float) bh;
        const float fringe = (0.8f + 3.5f * lk.grain) * (0.5f + 0.5f * lk.colour);
        const float grainAmt = 0.03f + 0.16f * lk.grain;
        const uint32_t seed = (uint32_t) (clock * 997.0) * 2654435761u;
        auto at = [&] (int x, int y, int ch)
        {
            x = juce::jlimit (0, bw - 1, x); y = juce::jlimit (0, bh - 1, y);
            return acc[(size_t) ((y * bw + x) * 3 + ch)];
        };
        for (int y = 0; y < bh; ++y)
        {
            auto* line = bd.getLinePointer (y);
            for (int x = 0; x < bw; ++x)
            {
                const float nx = ((float) x - cx) / cx, ny = ((float) y - cy) / cy;
                const int off = (int) std::round (fringe * nx * (0.4f + 0.6f * (nx * nx + ny * ny)));
                float v[3] { at (x + off, y, 0), at (x, y, 1), at (x - off, y, 2) };
                uint32_t hsh = (uint32_t) (x * 73856093) ^ (uint32_t) (y * 19349663) ^ seed;
                hsh ^= hsh >> 13; hsh *= 0x5bd1e995u; hsh ^= hsh >> 15;
                const float n = ((float) (hsh & 0xffff) / 65535.0f - 0.5f) * 2.0f;
                const float vig = 1.0f - 0.6f * (nx * nx * 0.7f + ny * ny);
                for (int c = 0; c < 3; ++c)
                {
                    float o = 1.0f - std::exp (-1.5f * v[c]);
                    o = o * vig + grainAmt * n * (0.35f + 0.65f * o) + 0.012f;
                    v[c] = juce::jlimit (0.0f, 1.0f, o);
                }
                auto* px = reinterpret_cast<juce::PixelRGB*> (line + x * bd.pixelStride);
                px->setARGB (255, (juce::uint8) (v[0] * 255.0f), (juce::uint8) (v[1] * 255.0f), (juce::uint8) (v[2] * 255.0f));
            }
        }
    }
    lastMs = (float) (juce::Time::getMillisecondCounterHiRes() - t0);
}

void FieldView::paint (juce::Graphics& g)
{
    if (immersive && gpuOn()) return;
    if (! gpuOn()) g.fillAll (juce::Colours::black);
    if (! gpuOn() && picture.isValid())
    {
        g.setImageResamplingQuality (juce::Graphics::mediumResamplingQuality);
        g.drawImage (picture, getLocalBounds().toFloat());
    }
    if (immersive) return;
    g.setColour (col::ink.withAlpha (0.35f));
    g.setFont (Assets::get().sansFont (11.5f));
    g.drawText (pictureInfo(), getLocalBounds().reduced (14, 10).removeFromBottom (20), juce::Justification::centredLeft);
    g.setColour (col::ink.withAlpha (0.75f));
    g.setFont (Assets::get().romanFont (22.0f));
    g.drawText (rysum::tr ("Klangfeld"), getLocalBounds().reduced (124, 8).removeFromTop (30), juce::Justification::centredLeft);
    g.setFont (Assets::get().sansFont (12.5f));
    g.setColour (col::ink.withAlpha (0.45f));
    g.drawText (inside ? rysum::tr ("W A S D: gehen \xc2\xb7 Ziehen: umherschauen \xc2\xb7 Umschalt: laufen \xc2\xb7 Escape: von au\xc3\x9f" "en")
                       : rysum::tr ("Ziehen: um den Raum drehen \xc2\xb7 Rad: n\xc3\xa4her, ferner \xc2\xb7 W A S D: hineingehen"),
                getLocalBounds().reduced (14, 10).removeFromBottom (20), juce::Justification::centredRight);
    if (controlsBtn.getToggleState())
    {
        g.setColour (juce::Colours::black.withAlpha (0.62f));
        g.fillRoundedRectangle (panelArea.toFloat(), 6.0f);
    }
}

void FieldView::mouseDown (const juce::MouseEvent& e)
{
    if (inside) grabKeyboardFocus();
    dragFrom = lastDrag = e.position;
    yawFrom = orbitYaw; pitchFrom = orbitPitch;
}

void FieldView::mouseDrag (const juce::MouseEvent& e)
{
    if (inside && walker != nullptr)
    {
        const auto step = e.position - lastDrag;
        lastDrag = e.position;
        walker->fieldLook (step.x, step.y);
        return;
    }
    const auto d = e.position - dragFrom;
    orbitYaw = yawFrom - d.x * 0.008f;
    orbitPitch = juce::jlimit (-0.2f, 1.45f, pitchFrom + d.y * 0.006f);
}

void FieldView::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w)
{
    if (inside) return;
    zoom = juce::jlimit (0.35f, 3.5f, zoom * std::exp (0.6f * w.deltaY));
}

void FieldView::mouseDoubleClick (const juce::MouseEvent&)
{
    if (inside) { setInside (false); return; }
    orbitYaw = 0.6f; orbitPitch = 0.42f; zoom = 1.0f;
}
} // namespace rysum::ui
