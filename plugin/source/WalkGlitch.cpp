// "Glitch" in the 3D views: the panel, and each frame's decisions (Glitch.h has the effects themselves)
#include "WalkView.h"

namespace rysum::ui
{
glitch::Settings WalkView::readGlitch() const
{
    glitch::Settings s;
    s.a.mosh = paramNow ("glitchMosh", 0.0f);
    s.a.sort = paramNow ("glitchSort", 0.0f);
    s.a.split = paramNow ("glitchSplit", 0.0f);
    s.a.crush = paramNow ("glitchCrush", 0.0f);
    s.a.tear = paramNow ("glitchTear", 0.0f);
    s.a.scan = paramNow ("glitchScan", 0.0f);
    s.a.stutter = paramNow ("glitchStutter", 0.0f);
    s.attack = paramNow ("glitchAttack", 0.0f);
    s.time = paramNow ("glitchTime", 0.35f);
    return s;
}

void WalkView::stepGlitch (bool headset)
{
    // how far the picture moved since the last frame: where a point far ahead of the last camera lies now
    float fx = 0.0f, fy = 0.0f;
    const int w = juce::jmax (1, rast.width()), h = juce::jmax (1, rast.height());
    if (glitchAimOk)
    {
        float sx, sy, d;
        if (rast.project (glitchAim, sx, sy, d))
        {
            fx = juce::jlimit (-0.25f, 0.25f, (sx - 0.5f * (float) w) / (float) w);
            fy = juce::jlimit (-0.25f, 0.25f, (sy - 0.5f * (float) h) / (float) h);
        }
    }
    glitchAim = rast.cameraEye() + rast.cameraFwd() * 60.0f;
    glitchAimOk = true;
    glitchNow = glitchDrv.step (readGlitch(), proc.engine.noteOnCount.load(), proc.engine.noteOnVel.load(), lookDt, fx, fy, headset);
}

const juce::Image& WalkView::glitched (const juce::Image& src)
{
    return glitchPass.run (src, glitchNow);
}

void WalkView::showGlitch (bool on)
{
    glitchOpen = on;
    actGlitch.setToggleState (on, juce::dontSendNotification);
    if (on && actLook.getToggleState()) showLook (false);
    if (on && sickOpen) showSick (false);
    for (auto& r : glitchRows) if (r != nullptr) r->setVisible (on && ! immersive);
    resized();
    repaint();
}

void WalkView::makeGlitchPanel()
{
    struct Row { const char* id; const char* name; const char* tip; };
    static const Row rows[kGlitchRows] {
        { "glitchMosh", "Datamosh", "Bl\xc3\xb6" "cke des Bildes behalten das letzte Bild und ziehen es mit der Bewegung der Kamera weiter \xe2\x80\x93 wie ein Video, dem das Schl\xc3\xbc" "sselbild fehlt. Bei jedem Anschlag andere Bl\xc3\xb6" "cke." },
        { "glitchSort", "Pixel sortieren", "In jeder Spalte werden L\xc3\xa4ufe von Pixeln zwischen zwei Helligkeiten von dunkel nach hell geordnet, ins Rubrikrot get\xc3\xb6nt. Mehr = mehr L\xc3\xa4ufe." },
        { "glitchSplit", "Farbversatz", "Rot und Blau des Bildes rutschen auseinander." },
        { "glitchCrush", "Bl\xc3\xb6" "cke", "Das Bild in Bl\xc3\xb6" "cken, jeder eine Farbe, die Farben in wenigen Stufen; manche Bl\xc3\xb6" "cke um einen Block verrutscht." },
        { "glitchTear", "Risse", "B\xc3\xa4nder von Zeilen werden zur Seite gerissen." },
        { "glitchScan", "Zeilen", "Jede vierte Zeile dunkler, in der Farbe des Hintergrunds." },
        { "glitchStutter", "Stottern", "Das Bild bleibt ein paar Bilder lang stehen (bei Anschl\xc3\xa4gen und zuf\xc3\xa4llig); Risse und Farbversatz laufen weiter." },
        { "glitchAttack", "Auf Anschl\xc3\xa4ge", "0 = die Effekte so stark wie eingestellt. Mehr: nur bei jedem Anschlag einer Note, so stark wie er, und danach abklingend." },
        { "glitchTime", "Abklingen", "Wie lange ein Anschlag die Effekte tr\xc3\xa4gt." },
        { "ventYaw", "Bild gegen Klang", "Bauchredner: das Bild des Saals um so viel Grad gegen das Klangfeld gedreht (der Klang bleibt, wo er ist). Ein scharfes Bild zieht den Klang zu sich (Alais & Burr)." },
        { "ventBlur", "Bild unscharf", "Das ganze Bild verschwimmt: je unsch\xc3\xa4rfer, desto weniger zieht es den Klang zu sich \xe2\x80\x93 er kehrt an seinen Ort zur\xc3\xbc" "ck." } };
    for (int i = 0; i < kGlitchRows; ++i)
    {
        auto row = std::make_unique<ParamRow> (proc.apvts, rows[i].id, rysum::tr (rows[i].name), true);
        row->setTooltip (rysum::tr (rows[i].tip));
        row->setWantsKeyboardFocus (false);
        addChildComponent (*row);
        glitchRows[(size_t) i] = std::move (row);
    }
    actGlitch.setWantsKeyboardFocus (false);
    actGlitch.setClickingTogglesState (true);
    actGlitch.setTooltip (rysum::tr ("Glitch: das Bild absichtlich gest\xc3\xb6rt \xe2\x80\x93 Datamosh, Pixel sortieren, Farbversatz, Bl\xc3\xb6" "cke, Risse, Zeilen, "
                                     "Stottern, auf Wunsch nur bei Anschl\xc3\xa4gen. Jeder Regler l\xc3\xa4sst sich modulieren (Rechtsklick), "
                                     "\xc3\xbc" "ber MIDI steuern und im Verlauf zeichnen; die Filme zeigen dasselbe. In der Brille gemildert "
                                     "(kein Stottern, kein Datamosh, der Rest halb so stark)."));
    actGlitch.onClick = [this] { showGlitch (actGlitch.getToggleState()); grabKeyboardFocus(); };
    addAndMakeVisible (actGlitch);
}
} // namespace rysum::ui
