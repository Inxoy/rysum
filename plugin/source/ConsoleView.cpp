#include "ConsoleView.h"
#include "SpaceGlitchView.h"

namespace rysum::ui
{
// ---------------------------------------------------------------------------
/** "Absturz": the staged crash's settings (right-click on its button) */
class CrashPanel : public juce::Component
{
public:
    explicit CrashPanel(RysumProcessor &p)
    {
        loop = std::make_unique<ParamRow>(p.apvts, "crashLoop", rysum::tr("Schleife"), true);
        loop->setTooltip(rysum::tr("Wie viel vom letzten Klang sich wiederholt (das Brummen einer h\xc3\xa4ngenden Maschine)"));
        hold = std::make_unique<ParamRow>(p.apvts, "crashHold", rysum::tr("H\xc3\xa4ngt"), true);
        hold->setTooltip(rysum::tr("Wie lange die Schleife l\xc3\xa4uft"));
        silence = std::make_unique<ParamRow>(p.apvts, "crashSilence", rysum::tr("Stille"), true);
        silence->setTooltip(rysum::tr("Wie lange danach nichts klingt, bevor alles zur\xc3\xbc" "ckkommt"));
        freeze.setButtonText(rysum::tr("Fenster friert ein"));
        freeze.setClickingTogglesState(true);
        freeze.setTooltip(rysum::tr("Das Fenster steht still, solange der Absturz dauert (nur die App; Windows graut es nach "
                                    "ein paar Sekunden aus). Esc beendet ihn, F9 beendet ihn und repariert den Klang. "
                                    "Das Fenster dabei nicht anklicken."));
        freezeAtt = rysum::ui::attachButton(p.apvts, "crashFreeze", freeze);
        if (auto *c = dynamic_cast<juce::AudioParameterChoice *>(p.apvts.getParameter("crashAfter")))
            after.addItemList(c->choices, 1);
        afterAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(p.apvts, "crashAfter", after);
        after.setTooltip(rysum::tr("Was danach kommt: alles wie vorher, oder eine Szene"));
        afterLabel.setText(rysum::tr("Danach"), juce::dontSendNotification);
        afterLabel.setFont(Assets::get().sansFont(14.0f));
        afterLabel.setColour(juce::Label::textColourId, col::ink);
        for (auto *c : {(juce::Component *)loop.get(), (juce::Component *)hold.get(), (juce::Component *)silence.get(),
                        (juce::Component *)&freeze, (juce::Component *)&after, (juce::Component *)&afterLabel})
            addAndMakeVisible(c);
        setSize(320, 4 * 34 + 40);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(12, 10);
        loop->setBounds(r.removeFromTop(30));
        r.removeFromTop(4);
        hold->setBounds(r.removeFromTop(30));
        r.removeFromTop(4);
        silence->setBounds(r.removeFromTop(30));
        r.removeFromTop(8);
        auto line = r.removeFromTop(24);
        freeze.setBounds(line.removeFromLeft(150));
        line.removeFromLeft(10);
        afterLabel.setBounds(line.removeFromLeft(56));
        after.setBounds(line);
    }

    void paint(juce::Graphics &g) override { g.fillAll(col::panel); }

private:
    std::unique_ptr<ParamRow> loop, hold, silence;
    juce::TextButton freeze;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> freezeAtt;
    juce::ComboBox after;
    juce::Label afterLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> afterAtt;
};

// ---------------------------------------------------------------------------
/** the stop arpeggio's grid ("Raster"): a row per stop (as on the console), a column per step; a click
    turns a cell on or off, dragging paints the same. The step it plays is marked while a chord is held. */
class StopArpGridPanel : public juce::Component, private juce::Timer
{
public:
    explicit StopArpGridPanel(RysumProcessor &p) : proc(p)
    {
        if (auto *c = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("stopArpLen")))
            len.addItemList(c->choices, 1);
        lenAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, "stopArpLen", len);
        len.onChange = [this] { repaint(); };
        len.setTooltip(rysum::tr("Wie viele Schritte das Raster hat, bevor es von vorn beginnt"));
        lenLabel.setText(rysum::tr("Schritte"), juce::dontSendNotification);
        lenLabel.setFont(Assets::get().sansFont(14.0f));
        lenLabel.setColour(juce::Label::textColourId, col::ink);
        clearButton.setButtonText(rysum::tr("Leeren"));
        clearButton.onClick = [this]
        {
            for (auto &c : proc.stopArpGrid)
                c.store(0u);
            repaint();
        };
        for (auto *c : {(juce::Component *)&len, (juce::Component *)&lenLabel, (juce::Component *)&clearButton})
            addAndMakeVisible(c);
        setSize(kNameW + EngineParams::kArpGridSteps * kCell + 2 * kPad, kHead + kNumStops * kCell + kPad);
        startTimerHz(25);
    }

    void resized() override
    {
        auto top = getLocalBounds().reduced(kPad, 0).removeFromTop(kHead).withTrimmedTop(8).withHeight(24);
        lenLabel.setBounds(top.removeFromLeft(70));
        len.setBounds(top.removeFromLeft(70));
        clearButton.setBounds(top.removeFromRight(80));
    }

    void paint(juce::Graphics &g) override
    {
        g.fillAll(col::panel);
        const int n = steps(), now = playingStep();
        g.setFont(Assets::get().sansFont(13.0f));
        for (int row = 0; row < kNumStops; ++row)
        {
            const int s = kDisplayOrder[(size_t)row];
            const bool pulled = proc.apvts.getRawParameterValue(RysumProcessor::stopParamId(s))->load() > 0.5f;
            auto r = rowArea(row);
            g.setColour(pulled ? col::ink : col::faint);
            g.drawText(juce::String::fromUTF8(kStops[(size_t)s].label), r.removeFromLeft(kNameW - 6),
                       juce::Justification::centredLeft);
            for (int i = 0; i < EngineParams::kArpGridSteps; ++i)
            {
                auto c = cellArea(row, i).toFloat().reduced(2.0f);
                const bool on = ((proc.stopArpGrid[(size_t)i].load() >> s) & 1u) != 0u;
                const bool inUse = i < n;
                if (i == now)
                {
                    g.setColour(col::rubric.withAlpha(0.35f));
                    g.fillRect(cellArea(row, i).toFloat());
                }
                g.setColour((on ? (pulled ? col::ink : col::dim) : col::track).withMultipliedAlpha(inUse ? 1.0f : 0.3f));
                if (on)
                    g.fillRect(c);
                else
                    g.drawRect(c, 1.0f);
            }
        }
        // the steps counted every four
        g.setColour(col::dim);
        g.setFont(Assets::get().monoFont(10.0f));
        for (int i = 0; i < EngineParams::kArpGridSteps; i += 4)
            g.drawText(juce::String(i + 1), cellArea(0, i).withY(kHead - 14).withHeight(12), juce::Justification::centredLeft);
    }

    void mouseDown(const juce::MouseEvent &e) override
    {
        int row = 0, step = 0;
        if (!cellAt(e.getPosition(), row, step))
            return;
        const int s = kDisplayOrder[(size_t)row];
        paintOn = ((proc.stopArpGrid[(size_t)step].load() >> s) & 1u) == 0u;
        set(row, step);
    }
    void mouseDrag(const juce::MouseEvent &e) override
    {
        int row = 0, step = 0;
        if (cellAt(e.getPosition(), row, step))
            set(row, step);
    }

private:
    static constexpr int kNameW = 120, kCell = 22, kPad = 12, kHead = 52;
    RysumProcessor &proc;
    juce::ComboBox len;
    juce::Label lenLabel;
    juce::TextButton clearButton;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> lenAtt;
    bool paintOn = true;
    int shownWas = -2;

    int steps() const { return 1 + juce::roundToInt(proc.apvts.getRawParameterValue("stopArpLen")->load()); }
    int playingStep() const
    {
        const bool grid = juce::roundToInt(proc.apvts.getRawParameterValue("stopArp")->load()) == 5;
        const int st = proc.engine.arpShownStep.load();
        return grid && st >= 0 ? st % juce::jmax(1, steps()) : -1;
    }
    juce::Rectangle<int> rowArea(int row) const { return {kPad, kHead + row * kCell, getWidth() - 2 * kPad, kCell}; }
    juce::Rectangle<int> cellArea(int row, int step) const
    {
        return {kPad + kNameW + step * kCell, kHead + row * kCell, kCell, kCell};
    }
    bool cellAt(juce::Point<int> p, int &row, int &step) const
    {
        row = (p.y - kHead) / kCell;
        step = (p.x - kPad - kNameW) / kCell;
        return p.y >= kHead && p.x >= kPad + kNameW && row >= 0 && row < kNumStops && step >= 0 &&
               step < EngineParams::kArpGridSteps;
    }
    void set(int row, int step)
    {
        const uint32_t bit = 1u << kDisplayOrder[(size_t)row];
        auto &c = proc.stopArpGrid[(size_t)step];
        c.store(paintOn ? (c.load() | bit) : (c.load() & ~bit));
        repaint(cellArea(row, step));
    }
    void timerCallback() override
    {
        const int now = playingStep();
        if (now != shownWas)
        {
            shownWas = now;
            repaint();
        }
    }
};

// ---------------------------------------------------------------------------
void StopTile::paintButton(juce::Graphics &g, bool over, bool)
{
    auto &A = Assets::get();
    const bool on = getToggleState();
    auto r = getLocalBounds().toFloat();
    auto tile = r.removeFromTop(r.getHeight() - 22.0f).reduced(3.0f);
    auto caption = r;

    g.setColour(juce::Colour(0xff5f5e5b));
    g.fillRect(tile);

    if (A.knobs[(size_t)stop].isValid())
    {
        drawCover(g, A.knobs[(size_t)stop], tile);
    }
    else
    {
        // Praestant: no photo of the label – typeset label + bare knob photo
        auto t = tile.reduced(8.0f, 10.0f);
        auto label = t.removeFromTop(34.0f);
        const auto txt = prettyLabel(kStops[(size_t)stop].label);
        auto f = A.frakturFont(25.0f);
        const float w = juce::GlyphArrangement::getStringWidth(f, txt) + 22.0f;
        auto lb = label.withSizeKeepingCentre(juce::jmin(w, label.getWidth()), 32.0f);
        g.setColour(juce::Colour(0xffe2e0da));
        g.fillRect(lb);
        g.setColour(juce::Colour(0xff151514));
        g.setFont(f);
        g.drawText(txt, lb, juce::Justification::centred);
        auto knob = t.withSizeKeepingCentre(58.0f, 58.0f).translated(0.0f, 4.0f);
        juce::Path clip;
        clip.addEllipse(knob.reduced(2.0f));
        juce::Graphics::ScopedSaveState ss(g);
        if (!(dbg::skip & dbg::skipClipPath))
            g.reduceClipRegion(clip);
        drawCover(g, A.knobBare, knob.expanded(12.0f).translated(0.0f, -3.0f));
    }
    drawGrain(g, tile.toNearestInt(), 0.35f);

    if (!on)
    {
        g.setColour(juce::Colours::black.withAlpha(over ? 0.5f : 0.64f));
        g.fillRect(tile);
    }
    else
    {
        g.setColour(col::ink);
        g.drawRect(tile.expanded(3.0f), 1.0f);
    }

    // caption
    auto cap = caption.withTrimmedTop(6.0f).reduced(3.0f, 0.0f);
    g.setFont(A.monoFont(11.0f));
    g.setColour(col::dim);
    // the Praestant is a lever without a label – name it in the caption
    const auto capText =
        (stop == 0 || stop == kPraestant16)
            ? prettyLabel(kStops[(size_t)stop].label)
            : juce::String(juce::CharPointer_UTF8(kStops[(size_t)stop].footage))
                  .replace("'", juce::String(juce::CharPointer_UTF8("\xe2\x80\xb2")));
    // the name on the left, the state on the right, the little square just before the state - the
    // square only where there is room for it (under the Praestants the whole name is the caption)
    const auto stateText = on ? rysum::tr("gezogen") : rysum::tr("ab");
    const float nameW = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), capText);
    const float stateW = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), stateText);
    const bool square = nameW + 6.0f + 7.0f + 5.0f + stateW <= cap.getWidth();
    const float nameRoom = cap.getWidth() - stateW - 6.0f;
    if (nameW <= nameRoom)
        g.drawText(capText, cap, juce::Justification::centredLeft);
    else
        g.drawFittedText(capText, cap.withWidth(juce::jmax(10.0f, nameRoom)).toNearestInt(),
                         juce::Justification::centredLeft, 1, 0.75f);
    g.setColour(on ? col::ink : col::faint);
    g.drawText(stateText, cap, juce::Justification::centredRight);
    if (square)
    {
        auto sq = juce::Rectangle<float>(7.0f, 7.0f)
                      .withCentre({cap.getRight() - stateW - 8.5f, cap.getCentreY()});
        g.setColour(col::ink);
        if (on)
            g.fillRect(sq);
        else
            g.drawRect(sq, 1.0f);
    }
}

// ---------------------------------------------------------------------------
void VoxTile::paintButton(juce::Graphics &g, bool over, bool)
{
    auto &A = Assets::get();
    const bool on = getToggleState();
    auto r = getLocalBounds().toFloat();
    auto tile = r.removeFromTop(r.getHeight() - 22.0f).reduced(3.0f);
    auto caption = r;
    g.setColour(juce::Colour(0xff5f5e5b));
    g.fillRect(tile);
    {
        // a typeset label above the bare knob, like the Praestant's
        auto t = tile.reduced(8.0f, 10.0f);
        auto labelArea = t.removeFromTop(34.0f);
        const auto txt = this->label;
        auto f = A.frakturFont(22.0f);
        const float w = juce::GlyphArrangement::getStringWidth(f, txt) + 16.0f;
        auto lb = labelArea.withSizeKeepingCentre(juce::jmin(w, labelArea.getWidth()), 32.0f);
        g.setColour(juce::Colour(0xffe2e0da));
        g.fillRect(lb);
        g.setColour(juce::Colour(0xff151514));
        g.setFont(f);
        g.drawFittedText(txt, lb.toNearestInt(), juce::Justification::centred, 1, 0.7f);
        auto knob = t.withSizeKeepingCentre(58.0f, 58.0f).translated(0.0f, 4.0f);
        juce::Path clip;
        clip.addEllipse(knob.reduced(2.0f));
        juce::Graphics::ScopedSaveState ss(g);
        if (!(dbg::skip & dbg::skipClipPath))
            g.reduceClipRegion(clip);
        drawCover(g, A.knobBare, knob.expanded(12.0f).translated(0.0f, -3.0f));
    }
    drawGrain(g, tile.toNearestInt(), 0.35f);
    if (!on)
    {
        g.setColour(juce::Colours::black.withAlpha(over ? 0.5f : 0.64f));
        g.fillRect(tile);
    }
    else
    {
        g.setColour(col::ink);
        g.drawRect(tile.expanded(3.0f), 1.0f);
    }
    auto cap = caption.withTrimmedTop(6.0f).reduced(3.0f, 0.0f);
    g.setFont(A.monoFont(11.0f));
    g.setColour(error.isEmpty() ? col::dim : col::faint);
    g.drawText(error.isEmpty() ? footage : rysum::tr("kein Modell"), cap,
               juce::Justification::centredLeft);
    auto stateR = cap.removeFromRight(80.0f);
    g.setColour(on ? col::ink : col::faint);
    g.drawText(on ? rysum::tr("gezogen") : rysum::tr("ab"), stateR, juce::Justification::centredRight);
    auto sq = juce::Rectangle<float>(7.0f, 7.0f).withCentre({stateR.getRight() - (on ? 58.0f : 22.0f), stateR.getCentreY()});
    g.setColour(col::ink);
    if (on)
        g.fillRect(sq);
    else
        g.drawRect(sq, 1.0f);
}

// ---------------------------------------------------------------------------
ModalPanel::ModalPanel(RysumProcessor &p) : proc(p)
{
    const std::pair<const char *, const char *> spec[]{
        {"glkMat", "Material"},          {"glkOct", "Lage"},
        {"glkHard", "Schlegelh\xc3\xa4rte"}, {"glkStrike", "Anschlagstelle"},
        {"glkNoise", "Schlag"},          {"glkDecay", "Nachklang"},
        {"glkDamp", "D\xc3\xa4mpfung der H\xc3\xb6hen"}, {"glkShimmer", "Schimmer"},
        {"glkRelease", "D\xc3\xa4mpfer beim Loslassen"}, {"glkPlace", "Ort"},
        {"glkSpread", "Teilt\xc3\xb6ne verteilen"}, {"glkSend", "Hall-Anteil"}};
    const char *tips[]{
        "Der K\xc3\xb6rper, der klingt: eine Glocke (Unterton, Terz, Quinte \xe2\x80\xa6), ein Metallstab (Glockenspiel), "
        "ein Holzstab (Marimba), eine Platte, eine Klangschale (lange, schwebende Paare).",
        "Die Oktavlage gegen die Taste: 8\xe2\x80\xb2 klingt wie gegriffen, 4\xe2\x80\xb2 eine Oktave h\xc3\xb6her.",
        "Weich (lange Ber\xc3\xbchrung: dunkel) bis hart (kurz: hell, ein klarer Einschwingvorgang). "
        "Ein kr\xc3\xa4" "ftiger Anschlag macht ihn zus\xc3\xa4tzlich heller.",
        "Wo der Schlegel trifft: am Rand klingen die oberen Teilt\xc3\xb6ne st\xc3\xa4rker, in der Mitte fallen einige weg (hohl).",
        "Das Ger\xc3\xa4usch des Schlegels selbst: ein kurzes Klopfen, so breitbandig wie der Anschlag hart ist.",
        "Wie lange der Ton nachklingt (je Material verschieden lang).",
        "Wie viel fr\xc3\xbcher die oberen Teilt\xc3\xb6ne verklingen als der Grundton.",
        "Teilt\xc3\xb6ne, die sich in schwebende Paare teilen, und ein wenig Verstimmung: der Ton lebt.",
        "0 = klingt nach dem Loslassen frei weiter (wie eine Glocke), 100 % = beim Loslassen gestoppt (wie ein Vibraphon mit Pedal).",
        "Jede Note steht dort, wo die Pfeife dieses Registers f\xc3\xbcr ihre Taste steht \xe2\x80\x93 mit dessen Bewegung "
        "und Saal. T\xc3\xb6ne ohne eigene Pfeife stehen bei der n\xc3\xa4" "chsten.",
        "Die oberen Teilt\xc3\xb6ne kommen von beiden Seiten der Note (bis \xc2\xb1" "70\xc2\xb0): ein Ton, der sich im Raum auff\xc3\xa4" "chert.",
        "Wie viel in den Hall geht (100 % = wie eine Pfeife)."};
    int i = 0;
    for (auto &sp : spec)
    {
        rows.push_back(std::make_unique<ParamRow>(proc.apvts, sp.first, juce::String::fromUTF8(sp.second)));
        rows.back()->setTooltip(rysum::tr(tips[i++]));
        addAndMakeVisible(*rows.back());
    }
    setSize(380, 40 + 3 * 22 + (int)rows.size() * 30 + 30);
}

void ModalPanel::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.fillAll(col::panel);
    g.setColour(col::ink);
    g.setFont(A.romanFont(19.0f));
    g.drawText("Glocken", getLocalBounds().removeFromTop(34).reduced(12, 0), juce::Justification::centredLeft);
    g.setFont(A.monoFont(10.0f));
    g.setColour(col::dim);
    static const char *names[]{"Schlegel", "Verklingen", "Raum"};
    for (size_t k = 0; k < heads.size(); ++k)
        g.drawText(rysum::tr(names[k]), heads[k], juce::Justification::bottomLeft);
    g.drawText(rysum::tr("Synthese: jeder Ton ein K\xc3\xb6rper mit eigenen Moden"),
               getLocalBounds().removeFromBottom(24).reduced(12, 0), juce::Justification::centredLeft);
}

void ModalPanel::resized()
{
    auto r = getLocalBounds().reduced(12, 0);
    r.removeFromTop(36);
    heads.clear();
    const int groups[]{5, 4, 3};
    size_t ri = 0;
    for (int gsize : groups)
    {
        heads.push_back(r.removeFromTop(22));
        for (int k = 0; k < gsize && ri < rows.size(); ++k)
            rows[ri++]->setBounds(r.removeFromTop(30));
    }
}

// ---------------------------------------------------------------------------
VoxPanel::VoxPanel(RysumProcessor &p) : proc(p)
{
    playsAtt = attachButton(proc.apvts, "inPlays", plays);
    followAtt = attachButton(proc.apvts, "voxFollow", follow);
    plays.setTooltip(rysum::tr("Was am Eingang erklingt (Stimme, Instrument, eine Aufnahme), wird erkannt und spielt die Orgel: "
        "alle gezogenen Register, die Vox humana gleitend mit der Tonh\xc3\xb6he, die anderen auf den "
        "n\xc3\xa4" "chsten Tasten. Der Eingang selbst muss daf\xc3\xbcr nicht an sein."));
    follow.setTooltip(rysum::tr("Die Klangfarbe der Vox humana folgt dem Eingang: ein heller Eingang zieht hellere Register. "
        "Die Regler unten verschieben sie dann von dort aus."));
    for (auto *b : {&plays, &follow})
        addAndMakeVisible(*b);
    const std::pair<const char *, const char *> spec[]{
        {"voxX", "Klangfarbe X"},  {"voxY", "Klangfarbe Y"},     {"voxBright", "Helligkeit"},
        {"voxNoise", "Hauch"},     {"voxSpread", "Breite"},      {"voxDyn", "Dynamik"},
        {"inThresh", "Erkennungsschwelle"}, {"inConfirm", "Best\xc3\xa4tigung"},
        {"inVoices", "Stimmen"},   {"inVelGain", "Anschlag: Empfindlichkeit"}, {"inVelRange", "Anschlag: Bereich"}};
    const char *tips[]{
        "Die Hauptrichtung, in der sich die Register der Rysumer Orgel unterscheiden (in "
        "Standardabweichungen): durch die Registrierungen gleiten.",
        "Die zweite Richtung.",
        "Spektraler Schwerpunkt: dunkler \xe2\x80\x93 heller.",
        "Rauschanteil: reiner Ton \xe2\x80\x93 Wind und Hauch.",
        "Wie breit das Spektrum ist.",
        "Wie stark jede Stimme ihrem Anschlag folgt: gespielte Tasten ihrer Anschlagst\xc3\xa4rke, erkannte T\xc3\xb6ne "
        "ihrem Pegel im Eingang (laufend). 0 = alle gleich laut, 100 % = \xc2\xb1" "15 dB.",
        "Wie sicher ein Ton erkannt sein muss, bevor er spielt: h\xc3\xb6her = weniger, sicherere T\xc3\xb6ne.",
        "Wie lange ein Ton zu h\xc3\xb6ren sein muss, bevor er spielt: l\xc3\xa4nger = ruhiger, sp\xc3\xa4ter.",
        "Wie viele T\xc3\xb6ne der Eingang h\xc3\xb6"
        "chstens zugleich spielt (1 = einstimmig).",
        "Jeder erkannte Ton bekommt einen Anschlag aus seinem Pegel im Eingang (die St\xc3\xa4rke seiner "
        "Obert\xc3\xb6ne) und, solange er klingt, seinen Pegel als Druck (polyphoner Aftertouch). Auf der Seite "
        "Modulation wirken \xe2\x80\x9e" "Anschlag\xe2\x80\x9c und \xe2\x80\x9e" "Druck\xe2\x80\x9c damit je Pfeife, "
        "z. B. auf Pfeife: Wind. Mehr = ein leiser Eingang spielt schon kr\xc3\xa4" "ftig.",
        "Wie viele dB vom leisesten bis zum st\xc3\xa4rksten Anschlag: kleiner = schon kleine Unterschiede "
        "im Eingang machen den ganzen Bereich aus."};
    int i = 0;
    for (auto &sp : spec)
    {
        rows.push_back(std::make_unique<ParamRow>(proc.apvts, sp.first, juce::String::fromUTF8(sp.second)));
        if (*tips[i] != 0)
            rows.back()->setTooltip(rysum::tr(tips[i]));
        ++i;
        addAndMakeVisible(*rows.back());
    }
    setSize(380, 40 + 2 * 26 + 2 * 22 + (int)rows.size() * 30 + 30);
}

void VoxPanel::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.fillAll(col::panel);
    g.setColour(col::ink);
    g.setFont(A.romanFont(19.0f));
    g.drawText("Vox humana", getLocalBounds().removeFromTop(34).reduced(12, 0), juce::Justification::centredLeft);
    g.setFont(A.monoFont(10.0f));
    g.setColour(col::dim);
    static const char *names[]{"Klang", "Eingang"};
    for (size_t k = 0; k < heads.size(); ++k)
        g.drawText(rysum::tr(names[k]), heads[k], juce::Justification::bottomLeft);
    g.drawText(rysum::tr("Ort, Lautst\xc3\xa4rke, Raum: Seite Raum \xc2\xb7 Vox humana"),
               getLocalBounds().removeFromBottom(24).reduced(12, 0), juce::Justification::centredLeft);
    if (proc.voxError.isNotEmpty())
    {
        g.setColour(col::ink);
        g.drawText(rysum::trText(proc.voxError), getLocalBounds().removeFromTop(34).reduced(12, 0), juce::Justification::centredRight);
    }
}

void VoxPanel::resized()
{
    auto r = getLocalBounds().reduced(12, 0);
    r.removeFromTop(36);
    plays.setBounds(r.removeFromTop(26));
    follow.setBounds(r.removeFromTop(26));
    heads.clear();
    const int groups[]{6, 5};
    size_t ri = 0;
    for (int gsize : groups)
    {
        heads.push_back(r.removeFromTop(22));
        for (int k = 0; k < gsize && ri < rows.size(); ++k)
            rows[ri++]->setBounds(r.removeFromTop(30));
    }
}

// ---------------------------------------------------------------------------
void SceneButton::paintButton(juce::Graphics &g, bool over, bool)
{
    auto &A = Assets::get();
    auto r = getLocalBounds().toFloat().reduced(0.5f);
    const bool stored = proc.isSceneStored(slot);
    if (current && stored)
    {
        g.setColour(col::ink);
        g.fillRect(r);
    }
    else
    {
        g.setColour(over ? col::line : col::panel);
        g.fillRect(r);
    }
    g.setColour(stored ? (current ? col::ink : col::dim) : col::border);
    g.drawRect(r, 1.0f);
    g.setColour(current && stored ? col::bg : (stored ? col::ink : col::faint));
    g.setFont(A.romanFont(16.0f));
    g.drawText(getButtonText(), getLocalBounds(), juce::Justification::centred);
    if (!stored)
    {
        g.setFont(A.monoFont(8.5f));
        g.setColour(col::faint);
        g.drawText(rysum::tr("leer"), getLocalBounds().removeFromBottom(12), juce::Justification::centred);
    }
}

void SceneButton::clicked(const juce::ModifierKeys &m)
{
    if (m.isPopupMenu())
        return;
    if (proc.isSceneStored(slot))
        proc.goToScene(slot);
    else
    {
        proc.storeScene(slot);
        proc.goToScene(slot);
    }
    if (auto *p = getParentComponent())
        p->repaint();
}

void SceneButton::mouseDown(const juce::MouseEvent &e)
{
    if (e.mods.isPopupMenu())
    {
        showMenu();
        return;
    }
    juce::Button::mouseDown(e);
}

void SceneButton::showMenu()
{
    juce::PopupMenu m;
    const auto name = getButtonText();
    m.addSectionHeader(rysum::tr("Szene ") + name);
    m.addItem(1, rysum::tr("Aktuellen Klang hier speichern"));
    m.addItem(2, rysum::tr("Hierhin wechseln"), proc.isSceneStored(slot));
    m.addItem(3, rysum::tr("Leeren"), proc.isSceneStored(slot));
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                    [safe = juce::Component::SafePointer<SceneButton>(this)](int r)
                    {
                        if (safe == nullptr)
                            return;
                        auto &pr = safe->proc;
                        if (r == 1)
                            pr.storeScene(safe->slot);
                        if (r == 2)
                            pr.goToScene(safe->slot);
                        if (r == 3)
                            pr.clearScene(safe->slot);
                        if (auto *p = safe->getParentComponent())
                            p->repaint();
                    });
}

// ---------------------------------------------------------------------------
int KeyStrip::midiAt(juce::Point<int> p) const
{
    const bool extended = proc.usesExtendedRange();
    const int first = extended ? kExtendedLowestMidiNote : kPhysKeys.front();
    const int last = extended ? kExtendedHighestMidiNote : kPhysKeys.back();
    const int n = last - first + 1;
    const float cellWidth = static_cast<float>(getWidth() + 2) / static_cast<float>(n);
    return first + juce::jlimit(0, n - 1, static_cast<int>(static_cast<float>(p.x) / cellWidth));
}

void KeyStrip::play(int midi)
{
    if (midi == playing)
        return;
    if (playing >= 0)
        proc.keyboardState.noteOff(1, playing, 0.0f);
    playing = -1;
    if (keyIndexForMidi(midi) >= 0 || proc.apvts.getRawParameterValue("temperament")->load() > 0.5f)
    {
        proc.keyboardState.noteOn(1, midi, 0.8f);
        playing = midi;
    }
}

void KeyStrip::mouseDown(const juce::MouseEvent &e)
{
    play(midiAt(e.getPosition()));
}
void KeyStrip::mouseDrag(const juce::MouseEvent &e)
{
    if (getLocalBounds().contains(e.getPosition()))
        play(midiAt(e.getPosition()));
}
void KeyStrip::mouseUp(const juce::MouseEvent &)
{
    if (playing >= 0)
        proc.keyboardState.noteOff(1, playing, 0.0f);
    playing = -1;
}

void KeyStrip::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    const bool extended = proc.usesExtendedRange();
    const int first = extended ? kExtendedLowestMidiNote : kPhysKeys.front();
    const int last = extended ? kExtendedHighestMidiNote : kPhysKeys.back();
    const int n = last - first + 1;
    const float gap = 2.0f;
    const float w =
        (static_cast<float>(getWidth()) - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
    const float keyH = (float)getHeight() - 16.0f;
    const bool chromatic = proc.apvts.getRawParameterValue("temperament")->load() > 0.5f;
    uint64_t held = proc.engine.heldMask.load();
    if (const int nk = proc.engine.netKeyNow.load(); nk >= 0)
        held |= (uint64_t)1 << nk; // the Tonnetz walker's key
    for (int i = 0; i < n; ++i)
    {
        const int midi = first + i;
        const int k = keyIndexForMidi(midi);
        const bool black = juce::Array<int>{1, 3, 6, 8, 10}.contains(midi % 12);
        juce::Rectangle<float> r((float)i * (w + gap), 0.0f, w, black ? keyH * 0.64f : keyH);
        if (k < 0 && !chromatic)
        {
            g.setColour(col::border);
            const float dash[]{3.0f, 3.0f};
            juce::Path p;
            p.addRectangle(r.reduced(0.5f));
            juce::PathStrokeType(1.0f).createDashedStroke(p, p, dash, 2);
            g.fillPath(p);
            continue;
        }
        const bool on =
            chromatic ? proc.keyboardState.isNoteOnForChannels(0xffff, midi) : (held >> k) & 1;
        g.setColour(on ? col::white
                       : (black ? juce::Colour(0xff2b2b28) : juce::Colour(0xffbdbbb5)));
        g.fillRect(r);
    }
    g.setFont(A.monoFont(10.0f));
    g.setColour(col::mute);
    if (extended)
    {
        for (int midi = first; midi <= last; midi += 12)
        {
            const float x = static_cast<float>(midi - first) * (w + gap);
            g.drawText("C" + juce::String(midi / 12 - 1),
                       juce::Rectangle<float>(std::min(x, static_cast<float>(getWidth()) - 24.0f),
                                              keyH + 2.0f, 24.0f, 14.0f),
                       juce::Justification::centredLeft);
        }
        return;
    }
    const std::pair<int, const char *> labels[]{
        {36, "C"}, {48, "c"}, {60, "c\xe2\x80\xb2"}, {72, "c\xe2\x80\xb3"}, {81, "a\xe2\x80\xb3"}};
    for (auto &l : labels)
        g.drawText(
            juce::String(juce::CharPointer_UTF8(l.second)),
            juce::Rectangle<float>((float)(l.first - 36) * (w + gap), keyH + 2.0f, 40.0f, 14.0f),
            juce::Justification::centredLeft);
}

// ---------------------------------------------------------------------------
ConsoleView::ConsoleView(RysumProcessor &p)
    : proc(p),
      glkTile("Glocken",
              rysum::tr("Glocken \xe2\x80\x93 ein Register aus Synthese: jeder Ton ein angeschlagener K\xc3\xb6rper "
                        "(Glocke, Metallstab, Holz, Platte, Schale), der in seinen eigenen Moden klingt. Jede Note steht "
                        "als eigene Quelle im Raum, dort wo die Pfeife eines Registers f\xc3\xbcr ihre Taste steht. "
                        "Spielt auf jeder MIDI-Note, in jeder Stimmung."),
              juce::String::fromUTF8("4\xe2\x80\xb2")),
      keys(p)
{
    for (int s = 0; s < kNumStops; ++s)
    {
        auto t = std::make_unique<StopTile>(s);
        addAndMakeVisible(*t);
        tileAttachments.push_back(
            rysum::ui::attachButton(
                proc.apvts, RysumProcessor::stopParamId(s), *t));
        tiles.push_back(std::move(t));

        // per stop: volume + wind (a half-drawn stop: quieter, flatter, unsteady; 0 = silent)
        stopVol.push_back(std::make_unique<ParamRow>(proc.apvts, RysumProcessor::volParamId(s),
                                                     u8("Lautst."), true));
        stopWind.push_back(
            std::make_unique<ParamRow>(proc.apvts, RysumProcessor::windParamId(s), "Wind", true));
        addAndMakeVisible(*stopVol.back());
        addAndMakeVisible(*stopWind.back());
    }

    // Vox humana: the neural stop
    voxTile.error = proc.voxError;
    addAndMakeVisible(voxTile);
    voxAtt = rysum::ui::attachButton(proc.apvts, "voxOn", voxTile);
    voxVol = std::make_unique<ParamRow>(proc.apvts, "voxVol", u8("Lautst."), true);
    voxWind = std::make_unique<ParamRow>(proc.apvts, "voxWind", "Wind", true);
    addAndMakeVisible(*voxVol);
    addAndMakeVisible(*voxWind);
    voxMore.setTooltip(rysum::tr("Einstellungen der Vox humana: Klangfarbe, Ort im Raum, und \xe2\x80\x9e" "Eingang spielt die Orgel\xe2\x80\x9c."));
    addAndMakeVisible(voxMore);
    voxMore.onClick = [this]
    {
        auto panel = std::make_unique<VoxPanel>(proc);
        // inside the editor (not on the desktop): so its rows find the modulation menu (right-click)
        auto *host = dynamic_cast<juce::Component *>(findParentComponentOfClass<ModUiAccess>());
        if (host != nullptr)
            juce::CallOutBox::launchAsynchronously(std::move(panel), host->getLocalArea(&voxMore, voxMore.getLocalBounds()),
                                                   host);
        else
            juce::CallOutBox::launchAsynchronously(std::move(panel), voxMore.getScreenBounds(), nullptr);
    };

    // Glocken: the struck register made by synthesis
    addAndMakeVisible(glkTile);
    glkAtt = rysum::ui::attachButton(proc.apvts, "glkOn", glkTile);
    glkVol = std::make_unique<ParamRow>(proc.apvts, "glkVol", u8("Lautst."), true);
    glkMat = std::make_unique<ParamRow>(proc.apvts, "glkMat", "Material", true);
    addAndMakeVisible(*glkVol);
    addAndMakeVisible(*glkMat);
    glkMore.setTooltip(rysum::tr("Einstellungen der Glocken: Material, Schlegel, Nachklang, Ort im Raum."));
    addAndMakeVisible(glkMore);
    glkMore.onClick = [this]
    {
        auto panel = std::make_unique<ModalPanel>(proc);
        auto *host = dynamic_cast<juce::Component *>(findParentComponentOfClass<ModUiAccess>());
        if (host != nullptr)
            juce::CallOutBox::launchAsynchronously(std::move(panel), host->getLocalArea(&glkMore, glkMore.getLocalBounds()),
                                                   host);
        else
            juce::CallOutBox::launchAsynchronously(std::move(panel), glkMore.getScreenBounds(), nullptr);
    };

    windButton.setClickingTogglesState(true);
    windButton.setTooltip(rysum::tr("Der Wind der Orgel. Aus: das Gebl\xc3\xa4se l\xc3\xa4uft aus, der Balg sinkt, "
                                    "und die Pfeifen verhungern, jede f\xc3\xbcr sich (die gro\xc3\x9f" "en zuerst). "
                                    "An: der Wind kommt wieder."));
    addAndMakeVisible(windButton);
    windAtt = rysum::ui::attachButton(proc.apvts, "windOn", windButton);
    windFade = std::make_unique<ParamRow>(proc.apvts, "windFade", rysum::tr("Auslauf"), true);
    windFade->setTooltip(rysum::tr("Wie lange die Orgel braucht, bis sie ohne Wind verstummt: etwa so lange "
                                   "h\xc3\xa4lt ein gehaltener Akkord durch (der Balg sinkt, die Pfeifen geben "
                                   "nacheinander auf)."));
    addAndMakeVisible(*windFade);

    testToneButton.setClickingTogglesState(true);
    testToneButton.setTooltip(rysum::tr("DSF-Referenzton. Stimmung und Frequenz auf der Seite Klang."));
    addAndMakeVisible(testToneButton);
    testToneAttachment = rysum::ui::attachButton(
        proc.apvts, "dsfOn", testToneButton);
    testToneLevel =
        std::make_unique<ParamRow>(proc.apvts, "dsfLevel", rysum::tr("Lautst\xc3\xa4rke"), true);
    testToneColour = std::make_unique<ParamRow>(proc.apvts, "dsfSpectrum", rysum::tr("Klangfarbe"), true);
    addAndMakeVisible(*testToneLevel);
    addAndMakeVisible(*testToneColour);

    const std::pair<const char *, const char *> noise[]{
        {"click", "Tastenklick"},
        {"clickBlend", "Klick \xe2\x86\x92 ins Anschlagen"},
        {"releaseClick", "Loslassklick"},
        {"clickSrc", "Klicks aus"},
        {"stopPull", "Registerzug"},
        {"wind", "Motor"}};
    for (auto &n : noise)
    {
        noiseRows.push_back(std::make_unique<ParamRow>(
            proc.apvts, n.first, juce::String(juce::CharPointer_UTF8(n.second))));
        addAndMakeVisible(*noiseRows.back());
    }
    noiseRows.back()->setTooltip(rysum::tr("Wie laut der Motor der Orgel zu h\xc3\xb6ren ist, das Gebl\xc3\xa4se hinter den "
                                           "Pfeifen: 0 % = gar nicht. Nur seine Lautst\xc3\xa4rke, die Pfeifen bleiben, wie sie sind."));
    if (auto *choice =
            dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("noteSpread")))
        spreadChoice.addItemList(choice->choices, 1);
    spreadAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        proc.apvts, "noteSpread", spreadChoice);
    spreadChoice.setTooltip(rysum::tr("Jeder Ton nur auf einer Pfeife eines gezogenen Registers statt auf allen: der Reihe nach "
        "(1. Ton Praestant, 2. Ton Gedackt \xe2\x80\xa6), nach Lage im Akkord (tiefster Ton aufs "
        "erste Register links) "
        "oder zuf\xc3\xa4llig. Stumm geschaltete Pfeifen (Seite Raum) werden \xc3\xbc"
        "bersprungen."));
    addAndMakeVisible(spreadChoice);
    if (auto *choice = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("engine")))
        for (int i = 0; i < choice->choices.size(); ++i)
            engineChoice.addItem(rysum::tr(choice->choices[i]), i + 1);
    engineAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, "engine",
                                                                                          engineChoice);
    engineChoice.setTooltip(rysum::tr(
        "Woher der Klang aller Register kommt. Je Register: wie bei jedem Register eingestellt (Seite Pfeife, "
        "Quelle). Aufnahme: die Samples. Hybrid: die Aufnahme mit modelliertem Anblasen, Hauch und "
        "Tastenger\xc3\xa4uschen. Modell: die Labialregister als physikalisches Modell gebaut, die \xc3\xbc"
        "brigen hybrid."));
    addAndMakeVisible(engineChoice);
    const std::pair<const char *, const char *> decay[]{
        {"degAmount", "Menge"},    {"degGrain", "K\xc3\xb6rnung"},  {"degBits", "Bittiefe"},
        {"degRate", "Abtastrate"}, {"degWobble", "Windschwankung"}, {"degDropouts", "Aussetzer"}};
    for (auto &n : decay)
    {
        decayRows.push_back(std::make_unique<ParamRow>(
            proc.apvts, n.first, juce::String(juce::CharPointer_UTF8(n.second))));
        addAndMakeVisible(*decayRows.back());
    }

    {
        // "Raumverfall": the spatial counterpart of Körnung, Bittiefe, Abtastrate
        const std::pair<const char *, const char *> space[]{
            {"spcErode", "Ordnung abtragen"}, {"spcWeather", "Verwittern (bis ganz abgetragen)"},
            {"spcGrid", "Richtungsraster"},   {"spcBits", "Raum-Bittiefe"},
            {"spcRate", "Raum-Abtastrate"},   {"spcDrops", "Raum-Aussetzer"},
            {"spcAlias", "Raum-Aliasing"}};
        const char *tips[]{
            "Die Kugel verliert Aufl\xc3\xb6sung: die h\xc3\xb6heren Ambisonics-Ordnungen "
            "verschwinden von oben her, stufenlos \xe2\x80\x93 bei 100 % klingt alles von \xc3\xbc"
            "berall (nur W).",
            "Die Kugel nutzt sich ab, solange etwas klingt: nach dieser Zeit ist sie ganz "
            "abgetragen. In der Stille w\xc3\xa4"
            "chst sie viermal so schnell nach. Aus = 0.",
            "Richtungen rasten auf wenige Punkte ein (bis zu 4 Richtungen): bewegte Pfeifen "
            "springen von Punkt zu Punkt. Wirkt auch in Stereo.",
            "Bittiefe der Richtungskan\xc3\xa4le: je h\xc3\xb6her die Ordnung, desto gr\xc3\xb6"
            "ber (W bleibt sauber) \xe2\x80\x93 die feinen Richtungen zerfallen zuerst.",
            "Abtastrate der Richtungskan\xc3\xa4le: je h\xc3\xb6her die Ordnung, desto tiefer.",
            "R\xc3\xa4umliche Aussetzer: einzelne Kan\xc3\xa4le oder ganze Ordnungen fallen "
            "f\xc3\xbcr 50\xe2\x80\x93"
            "400 ms aus \xe2\x80\x93 der Klang kippt kurz zur Seite oder wird flach.",
            "Das Schallfeld wird an zu wenigen Punkten abgetastet und neu kodiert: "
            "Geisterrichtungen, die langsam wandern."};
        int i = 0;
        for (auto &n : space)
        {
            spaceRows.push_back(std::make_unique<ParamRow>(
                proc.apvts, n.first, juce::String(juce::CharPointer_UTF8(n.second))));
            spaceRows.back()->setTooltip(rysum::tr(tips[i++]));
            addChildComponent(*spaceRows.back());
        }
        // "Glitch": transients of a failing playback, per pipe
        const std::pair<const char *, const char *> glitch[]{{"degStutter", "Stottern"},
                                                             {"degSplice", "Bandschnitt (Loop)"},
                                                             {"degZero", "Harte Kanten"},
                                                             {"degClip", "Clipping"}};
        const char *gtips[]{
            "Ein kurzes St\xc3\xbc"
            "ck der Pfeife (20\xe2\x80\x93"
            "150 ms) springt zwei- bis sechsmal zur\xc3\xbc"
            "ck \xe2\x80\x93 wie ein h\xc3\xa4ngender Puffer.",
            "Die Loop-Punkte werden zu harten Bandschnitten: kein \xc3\x9c"
            "berblenden mehr, dazu ein Ticken und ein kurzes Wegsacken bei jedem Durchlauf.",
            "Keine R\xc3\xbc"
            "cksicht auf Nulldurchg\xc3\xa4nge: T\xc3\xb6ne beginnen irgendwo in ihren ersten "
            "Momenten und enden mit einem harten Schnitt.",
            "Kurze St\xc3\xb6\xc3\x9f"
            "e harten digitalen Clippings (8\xe2\x80\x93"
            "80 ms), mal mehr, mal weniger \xc3\xbc"
            "bersteuert."};
        int gi = 0;
        for (auto &n : glitch)
        {
            glitchRows.push_back(std::make_unique<ParamRow>(
                proc.apvts, n.first, juce::String(juce::CharPointer_UTF8(n.second))));
            glitchRows.back()->setTooltip(rysum::tr(gtips[gi++]));
            addChildComponent(*glitchRows.back());
        }
        for (auto *b : {&tabSound, &tabSpace, &tabGlitch})
        {
            b->setClickingTogglesState(false);
            addAndMakeVisible(*b);
        }
        tabSound.onClick = [this] { showDecayTab(0); };
        tabSpace.onClick = [this] { showDecayTab(1); };
        tabGlitch.onClick = [this] { showDecayTab(2); };
        tabGlitch.setTooltip(
            rysum::tr("Glitches einer versagenden Wiedergabe: Stottern, Bandschnitte, "
                                   "harte Kanten, Clipping (pro Pfeife)"));
        // Traktur · Resonanz: the key clicks ring the harmonics of the pressed key
        const std::pair<const char *, const char *> res[]{{"clickRes", "Klick-Resonanz"},
                                                          {"clickResDecay", "Nachklang"},
                                                          {"clickResBright", "Helligkeit"}};
        const char *rtips[]{
            "Die Tastenklicks regen Resonatoren an, gestimmt auf die Teilt\xc3\xb6ne der "
            "gedr\xc3\xbc"
            "ckten Taste (in der gew\xc3\xa4hlten Stimmung): kurze, glockige T\xc3\xb6ne.",
            "Wie lange die Resonanz nachklingt (die oberen Teilt\xc3\xb6ne k\xc3\xbcrzer).",
            "Wie stark die oberen Teilt\xc3\xb6ne mitklingen."};
        int ri = 0;
        for (auto &n : res)
        {
            resRows.push_back(std::make_unique<ParamRow>(
                proc.apvts, n.first, juce::String(juce::CharPointer_UTF8(n.second))));
            resRows.back()->setTooltip(rysum::tr(rtips[ri++]));
            addChildComponent(*resRows.back());
        }
        // Traktur · Arpeggio: the pulled stops come in one after another while a chord is held
        {
            auto combo = [this](juce::ComboBox &c, juce::Label &l, const char *id, const char *label,
                                std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> &att)
            {
                if (auto *choice = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter(id)))
                    c.addItemList(choice->choices, 1);
                att = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, id, c);
                l.setText(rysum::tr(juce::String::fromUTF8(label)), juce::dontSendNotification);
                l.setFont(Assets::get().sansFont(14.0f));
                l.setColour(juce::Label::textColourId, col::ink);
                addChildComponent(c);
                addChildComponent(l);
            };
            combo(arpMode, arpModeLabel, "stopArp", "Register-Arpeggio", arpModeAtt);
            combo(arpRate, arpRateLabel, "stopArpRate", "Schritt", arpRateAtt);
            combo(arpOrder, arpOrderLabel, "stopArpOrder", "Reihenfolge", arpOrderAtt);
            combo(noteArpMode, noteArpModeLabel, "noteArp", "Noten-Arpeggio", noteArpModeAtt);
            combo(noteArpRate, noteArpRateLabel, "noteArpRate", "Schritt", noteArpRateAtt);
            combo(noteArpOct, noteArpOctLabel, "noteArpOct", "Oktaven", noteArpOctAtt);
            noteArpGate = std::make_unique<ParamRow>(proc.apvts, "noteArpGate",
                                                     juce::String::fromUTF8("Tonl\xc3\xa4nge"));
            addChildComponent(*noteArpGate);
            combo(arpStyle, arpStyleLabel, "stopArpStyle", "Art", arpStyleAtt);
            arpStyle.setTooltip(rysum::tr("Wie die Register kommen und gehen: schalten (ein Register, das dazukommt, "
                                          "setzt neu ein; eines, das geht, verstummt) oder Wind (alle gezogenen Register "
                                          "klingen mit dem Akkord, und das Arpeggio gibt jedem seinen Wind oder nimmt "
                                          "ihn: die Pfeifen atmen ein und aus, verstimmt und dunkel, solange der Wind fehlt)"));
            arpWindTime = std::make_unique<ParamRow>(proc.apvts, "stopArpWindTime", "Windzeit", true);
            arpWindTime->setTooltip(rysum::tr("Wie lange der Wind eines Registers braucht, um zu kommen oder zu gehen "
                                              "(Art \xe2\x80\x9eWind\xe2\x80\x9c)"));
            addChildComponent(*arpWindTime);
            arpGridButton.setButtonText(rysum::tr("Raster") + juce::String::fromUTF8(" \xe2\x80\xa6"));
            arpGridButton.setTooltip(rysum::tr("Das Raster des Register-Arpeggios: welche Register in welchem Schritt "
                                               "klingen (Modus \xe2\x80\x9eRaster\xe2\x80\x9c)"));
            arpGridButton.onClick = [this]
            {
                auto panel = std::make_unique<StopArpGridPanel>(proc);
                auto *host = dynamic_cast<juce::Component *>(findParentComponentOfClass<ModUiAccess>());
                if (host != nullptr)
                    juce::CallOutBox::launchAsynchronously(
                        std::move(panel), host->getLocalArea(&arpGridButton, arpGridButton.getLocalBounds()), host);
                else
                    juce::CallOutBox::launchAsynchronously(std::move(panel), arpGridButton.getScreenBounds(), nullptr);
            };
            addChildComponent(arpGridButton);
            noteArpMode.setTooltip(rysum::tr("Die gehaltenen Tasten klingen nacheinander im Tempo: aufw\xc3\xa4rts, "
                                             "abw\xc3\xa4rts, auf und ab, in der Reihenfolge, in der sie gespielt wurden, "
                                             "zuf\xc3\xa4llig, oder der ganze Akkord immer wieder. Mit dem "
                                             "Register-Arpeggio zusammen: die Register wandern weiter, w\xc3\xa4hrend die "
                                             "T\xc3\xb6ne laufen."));
            noteArpRate.setTooltip(rysum::tr("Wie lang ein Schritt ist, als Notenwert im Tempo des Projekts (T = Triole; "
                                             "ohne Host 120 BPM). Gez\xc3\xa4hlt ab der ersten Taste."));
            noteArpOct.setTooltip(rysum::tr("\xc3\x9c" "ber wie viele Oktaven das Arpeggio l\xc3\xa4uft: die "
                                            "gehaltenen T\xc3\xb6ne, dann eine Oktave h\xc3\xb6her \xe2\x80\xa6"));
            noteArpGate->setTooltip(rysum::tr("Wie lang jeder Ton des Arpeggios klingt, als Teil eines Schritts."));
            arpMode.setTooltip(rysum::tr("Solange ein Akkord gehalten wird, kommen die gezogenen Register im Tempo nacheinander "
                                         "hinzu: aufbauen (eins nach dem anderen, dann alle), auf und ab (wieder zur\xc3\xbc"
                                         "ck bis zum ersten), im Kreis (alle, dann von vorn), einzeln wandern (immer nur eins). "
                                         "Mit T\xc3\xb6ne verteilen klingt jeder Ton dazu auf seinem eigenen Register."));
            arpRate.setTooltip(rysum::tr("Wie lang ein Schritt ist, als Notenwert im Tempo des Projekts (T = Triole). "
                                         "Gez\xc3\xa4hlt ab dem ersten Ton des Akkords."));
            arpOrder.setTooltip(rysum::tr("In welcher Reihenfolge die Register kommen: wie am Spieltisch, die tiefen zuerst, "
                                          "die hohen zuerst, oder bei jedem Akkord neu gemischt."));
            arpNote.setText(rysum::tr("Ein gehaltener Akkord beginnt auf dem ersten Register; mit jedem Schritt kommt das "
                                      "n\xc3\xa4" "chste dazu."),
                            juce::dontSendNotification);
            arpNote.setFont(Assets::get().monoFont(13.0f));
            arpNote.setColour(juce::Label::textColourId, col::dim);
            arpNote.setJustificationType(juce::Justification::topLeft);
            addChildComponent(arpNote);
        }
        // Traktur · Arp 1-3: three arpeggiators, each playing only the stops given to it, at its own step,
        // tempo and rhythm; the tempo of everything
        {
            for (int l = 0; l < 3; ++l)
            {
                auto &u = laneUi[(size_t)l];
                const juce::String id = "lane" + juce::String(l + 1);
                auto combo = [this](juce::ComboBox &c, const juce::String &pid,
                                    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> &att)
                {
                    if (auto *choice = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter(pid)))
                        c.addItemList(choice->choices, 1);
                    att = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, pid, c);
                    addChildComponent(c);
                };
                combo(u.mode, id + "Arp", u.modeAtt);
                combo(u.rate, id + "Rate", u.rateAtt);
                combo(u.oct, id + "Oct", u.octAtt);
                u.bpm = std::make_unique<ParamRow>(proc.apvts, id + "Bpm", "Tempo", true);
                u.gate = std::make_unique<ParamRow>(proc.apvts, id + "Gate", juce::String::fromUTF8("Tonl\xc3\xa4nge"), true);
                u.hits = std::make_unique<ParamRow>(proc.apvts, id + "Hits", "Treffer", true);
                u.len = std::make_unique<ParamRow>(proc.apvts, id + "Len", juce::String::fromUTF8("L\xc3\xa4nge"), true);
                for (auto *r : {u.bpm.get(), u.gate.get(), u.hits.get(), u.len.get()})
                    addChildComponent(*r);
                u.mode.setTooltip(rysum::tr("Dieser Arpeggiator spielt die gehaltenen Tasten nacheinander, aber nur auf den "
                                            "Registern, die ihm gegeben sind: aufw\xc3\xa4rts, abw\xc3\xa4rts, auf und ab, wie "
                                            "gespielt, zuf\xc3\xa4llig oder der ganze Akkord. Die \xc3\xbc" "brigen Register "
                                            "spielen die Tasten, wie sie gehalten werden."));
                u.rate.setTooltip(rysum::tr("Wie lang ein Schritt ist, als Notenwert in seinem Tempo (T = Triole)."));
                u.oct.setTooltip(rysum::tr("\xc3\x9c" "ber wie viele Oktaven er l\xc3\xa4uft."));
                u.bpm->setTooltip(rysum::tr("Sein eigenes Tempo. Ganz links (unter 20 BPM) folgt er dem Tempo darunter. "
                                            "Verschiedene Tempi und Schritte gegeneinander: Polyrhythmen."));
                u.gate->setTooltip(rysum::tr("Wie lang jeder Ton klingt, als Teil eines Schritts."));
                u.hits->setTooltip(rysum::tr("Sein Rhythmus: so viele der Schritte klingen, so gleichm\xc3\xa4\xc3\x9fig "
                                             "verteilt, wie es geht (3 von 8: x..x..x.). Die anderen sind Pausen."));
                u.len->setTooltip(rysum::tr("Nach so vielen Schritten beginnt sein Rhythmus von vorn."));
                laneSel[(size_t)l].setButtonText(juce::String(l + 1));
                laneSel[(size_t)l].setClickingTogglesState(false);
                laneSel[(size_t)l].onClick = [this, l] { showLane(l); };
                laneSel[(size_t)l].setTooltip(rysum::tr("Arpeggiator ") + juce::String(l + 1));
                addChildComponent(laneSel[(size_t)l]);
            }
            for (auto *lb : {&laneRateLabel, &laneOctLabel})
            {
                lb->setFont(Assets::get().sansFont(14.0f));
                lb->setColour(juce::Label::textColourId, col::ink);
                addChildComponent(*lb);
            }
            laneRateLabel.setText(rysum::tr("Schritt"), juce::dontSendNotification);
            laneOctLabel.setText(rysum::tr("Oktaven"), juce::dontSendNotification);
            static const char *shortName[rysum::kNumStops]{"P 8", "G 8", "4", "2", "Sq", "Mx", "Tr", "P 16"};
            for (int slot = 0; slot < rysum::kNumStops; ++slot)
            {
                const int s = rysum::kDisplayOrder[(size_t)slot];
                auto &b = laneStops[(size_t)slot];
                b.setButtonText(shortName[s]);
                b.setClickingTogglesState(false);
                b.setTooltip(juce::String(rysum::kStops[(size_t)s].label) + " - " +
                             rysum::tr("Klick: dieses Register dem Arpeggiator geben oder es ihm wieder nehmen. Eine Zahl "
                                       "dahinter: es geh\xc3\xb6rt einem anderen."));
                b.onClick = [this, s]
                {
                    if (auto *par = proc.apvts.getParameter("stopLane" + juce::String(s)))
                    {
                        const int cur = juce::roundToInt(proc.apvts.getRawParameterValue("stopLane" + juce::String(s))->load());
                        const int to = cur == laneShown + 1 ? 0 : laneShown + 1;
                        par->beginChangeGesture();
                        par->setValueNotifyingHost(par->convertTo0to1((float)to));
                        par->endChangeGesture();
                    }
                    refreshLaneStops(true);
                };
                addChildComponent(b);
            }
            shownStopLane.fill(-1);
            tempoRow = std::make_unique<ParamRow>(proc.apvts, "tempo", "Tempo", true);
            tempoRow->setTooltip(rysum::tr("Das Tempo f\xc3\xbcr alles, was im Takt l\xc3\xa4uft: die Arpeggios, LFOs im "
                                           "Takt, das Echo. Mit \"Host\" gilt das Tempo des Projekts, wenn es eins gibt."));
            addChildComponent(*tempoRow);
            tempoHost.setClickingTogglesState(true);
            tempoHostAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc.apvts, "tempoHost",
                                                                                               tempoHost);
            tempoHost.setTooltip(rysum::tr("An: das Tempo des Hosts (der DAW) gilt, wenn er eins hat. Aus: immer das "
                                           "Tempo hier."));
            addChildComponent(tempoHost);
            tabLanes.onClick = [this] { showActionTab(3); };
            tabLanes.setTooltip(rysum::tr("Drei Arpeggiatoren, jeder auf den Registern, die ihm gegeben sind, in seinem "
                                          "eigenen Tempo und Rhythmus; dazu das Tempo"));
        }
        for (auto *b : {&tabNoise, &tabRes, &tabArp, &tabLanes})
        {
            b->setClickingTogglesState(false);
            addAndMakeVisible(*b);
        }
        spaceGlitchBtn.onClick = [this]
        {
            if (spaceGlitchWindow == nullptr)
                spaceGlitchWindow = std::make_unique<SpaceGlitchWindow>(proc);
            spaceGlitchWindow->setVisible(true);
            spaceGlitchWindow->toFront(true);
        };
        spaceGlitchBtn.setButtonText(rysum::tr("Raumglitch"));
        spaceGlitchBtn.setTooltip(rysum::tr("Die Raum-Aussetzer im Einzelnen: wann sie kommen, wie lange, was sie mit welchen "
                                            "Ambisonics-Kan\xc3\xa4len und Ordnungen tun (eigenes Fenster)"));
        addChildComponent(spaceGlitchBtn);
        tabNoise.onClick = [this] { showActionTab(0); };
        tabRes.onClick = [this] { showActionTab(1); };
        tabArp.onClick = [this] { showActionTab(2); };
        tabArp.setTooltip(rysum::tr("Register-Arpeggio: die gezogenen Register kommen im Tempo nacheinander zum gehaltenen Akkord hinzu"));
        tabSound.setTooltip(rysum::tr("Verfall des Klangs: K\xc3\xb6rnung, Bittiefe, Abtastrate, Windschwankung, Aussetzer"));
        tabSpace.setTooltip(rysum::tr("Verfall des Raumbilds: die Ambisonics-Kugel nutzt sich ab (Ambisonics, Binaural, "
            "Lautsprecher; in Stereo nur das Richtungsraster)"));
    }
    for (auto *b : {&perPipe, &onSum})
    {
        addAndMakeVisible(*b);
        b->setClickingTogglesState(false);
    }
    perPipe.onClick = [this]
    {
        if (auto *pr = proc.apvts.getParameter("degMode"))
            pr->setValueNotifyingHost(0.0f);
    };
    onSum.onClick = [this]
    {
        if (auto *pr = proc.apvts.getParameter("degMode"))
            pr->setValueNotifyingHost(1.0f);
    };
    showDecayTab(0);
    showNoiseTab(false);

    volume.setSliderStyle(juce::Slider::LinearVertical);
    volume.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    volume.setDoubleClickReturnValue(true, -12.0);
    addAndMakeVisible(volume);
    volumeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        proc.apvts, "master", volume);

    addAndMakeVisible(folderButton);
    folderButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser>(rysum::tr("Ordner mit rysum_samples.json"),
                                                      proc.getSamplesFolder());
        chooser->launchAsync(juce::FileBrowserComponent::openMode |
                                 juce::FileBrowserComponent::canSelectDirectories,
                             [this](const juce::FileChooser &fc)
                             {
                                 auto f = fc.getResult();
                                 if (f.isDirectory())
                                     proc.loadSamples(f);
                             });
    };

    addAndMakeVisible(keys);

    // scenes A..D and the control that blends between them
    for (int s = 0; s < RysumProcessor::kNumScenes; ++s)
    {
        sceneButtons.push_back(std::make_unique<SceneButton>(proc, s));
        sceneButtons.back()->setTooltip(
            rysum::tr("Szene ") + sceneButtons.back()->getButtonText() +
            rysum::tr(": Klicken = dorthin wechseln (eine leere Szene speichert den aktuellen Klang). "
                "Rechtsklick = speichern / leeren."));
        addAndMakeVisible(*sceneButtons.back());
    }
    sceneMorph = std::make_unique<ParamRow>(proc.apvts, "sceneMorph",
                                            rysum::tr("\xc3\x9c"
                                                                   "berblenden"),
                                            true);
    sceneMorph->setTooltip(rysum::tr("Blendet zwischen den gespeicherten Szenen (leere werden \xc3\xbc"
        "bersprungen): alle Regler gleiten, "
        "Schalter wechseln auf halbem Weg. Automatisierbar, MIDI-lernbar, modulierbar. "
        "Nicht dabei: Lautst\xc3\xa4rke, Ausgabe, Stimmung, MIDI."));
    addAndMakeVisible(*sceneMorph);
    // "Reparatur": all decay of the sound off at once (F9 too)
    repairButton.setButtonText(rysum::tr("Reparatur"));
    repairButton.setTooltip(rysum::tr("Alles heil (F9): Verfall, Verfall \xc2\xb7 Raum und Glitch des Klangs auf einen Schlag aus, "
                                      "auch die Modulationen, die auf sie zielen (ihre Menge auf 0)."));
    repairButton.onClick = [this] { proc.repairAudio(); };
    addAndMakeVisible(repairButton);
    // "Absturz": a staged crash (F8); right-click: how it goes
    crashButton.setButtonText(rysum::tr("Absturz"));
    crashButton.setTooltip(rysum::tr("Ein gespielter Absturz (F8): der letzte Klang h\xc3\xa4ngt in einer Schleife, dann Stille, dann "
                                      "kommt alles zur\xc3\xbc" "ck; das Fenster friert so lange ein. Esc beendet ihn, F9 beendet ihn und "
                                      "repariert den Klang. Rechtsklick: Schleife, Dauer, Stille, danach eine Szene. Auch \xc3\xbc" "ber "
                                      "MIDI und im Verlauf (\xe2\x80\x9e" "Absturz los\xe2\x80\x9c)."));
    crashButton.onClick = [this] { proc.startCrash(); };
    crashButton.onMenu = [this]
    {
        auto panel = std::make_unique<CrashPanel>(proc);
        auto *host = dynamic_cast<juce::Component *>(findParentComponentOfClass<ModUiAccess>());
        if (host != nullptr)
            juce::CallOutBox::launchAsynchronously(std::move(panel),
                                                   host->getLocalArea(&crashButton, crashButton.getLocalBounds()), host);
        else
            juce::CallOutBox::launchAsynchronously(std::move(panel), crashButton.getScreenBounds(), nullptr);
    };
    addAndMakeVisible(crashButton);
}

void ConsoleView::resized()
{
    auto r = getLocalBounds();
    keyboardArea = r.removeFromBottom(116);
    r.reduce(28, 0);
    r.removeFromTop(22);
    stopsArea = r.removeFromTop(228);
    {
        // Klangerzeugung in the header, between the title and the count
        auto h = stopsArea.withHeight(20).withSizeKeepingCentre(320, 20);
        engineLabel = h.removeFromLeft(118);
        engineChoice.setBounds(h);
    }
    {
        auto t = stopsArea.withTrimmedTop(26);
        const int gap = 12;
        const int columns = kNumStops + 3; // the stops, the Vox humana, the Glocken, the test tone
        const int w = (t.getWidth() - gap * (columns - 1)) / columns;
        for (int s = 0; s < kNumStops; ++s)
        {
            const int x = t.getX() + displaySlot(s) * (w + gap);
            tiles[(size_t)s]->setBounds(x - 3, t.getY() - 3, w + 6, 124 + 22 + 3);
            stopVol[(size_t)s]->setBounds(x, t.getY() + 150, w, 28);
            stopWind[(size_t)s]->setBounds(x, t.getY() + 177, w, 28);
        }
        {
            const int x = t.getX() + kNumStops * (w + gap);
            voxTile.setBounds(x - 3, t.getY() - 3, w + 6, 124 + 22 + 3);
            voxVol->setBounds(x, t.getY() + 150, w, 28);
            voxWind->setBounds(x, t.getY() + 177, w, 28);
            voxMore.setBounds(x + w - 72, t.getY() - 25, 72, 18);
        }
        {
            const int x = t.getX() + (kNumStops + 1) * (w + gap);
            glkTile.setBounds(x - 3, t.getY() - 3, w + 6, 124 + 22 + 3);
            glkVol->setBounds(x, t.getY() + 150, w, 28);
            glkMat->setBounds(x, t.getY() + 177, w, 28);
            glkMore.setBounds(x + w - 72, t.getY() - 25, 72, 18);
        }
        const int testX = t.getX() + (kNumStops + 2) * (w + gap);
        // the wind on top with its run-down time, the test tone above its own sliders
        windButton.setBounds(testX, t.getY(), w, 38);
        windFade->setBounds(testX, t.getY() + 44, w, 28);
        testToneButton.setBounds(testX, t.getY() + 92, w, 38);
        testToneLevel->setBounds(testX, t.getY() + 150, w, 28);
        testToneColour->setBounds(testX, t.getY() + 177, w, 28);
    }
    r.removeFromTop(12);
    auto panels = r.withTrimmedBottom(14);
    const int gap = 28;
    const int total = panels.getWidth() - 2 * gap;
    noiseArea = panels.removeFromLeft(total / 3);
    panels.removeFromLeft(gap);
    decayArea = panels.removeFromLeft(total / 3);
    panels.removeFromLeft(gap);
    outArea = panels;

    auto rows = noiseArea.withTrimmedTop(40);
    const int noiseRh = juce::jlimit(28, 36, (rows.getHeight() - 30) / juce::jmax(1, (int)noiseRows.size()));
    for (auto &row : noiseRows)
    {
        row->setBounds(rows.removeFromTop(noiseRh));
    }
    {
        rows.removeFromTop(6);
        auto sr = rows.removeFromTop(24);
        spreadLabel = sr.removeFromLeft(118);
        spreadChoice.setBounds(sr);
    }
    rows = decayArea.withTrimmedTop(40);
    {
        auto r2 = rows;
        for (auto &row : decayRows)
        {
            row->setBounds(rows.removeFromTop(36));
        }
        auto r3 = r2;
        // (the Raumglitch window's button under the sliders, at the right)
        spaceGlitchBtn.setBounds(r2.removeFromBottom(24).removeFromRight(130));
        r2.removeFromBottom(4);
        const int rh = juce::jmin(36, r2.getHeight() / (int)spaceRows.size());
        for (auto &row : spaceRows)
            row->setBounds(r2.removeFromTop(rh));
        for (auto &row : glitchRows)
            row->setBounds(r3.removeFromTop(36));
    }
    {
        auto r4 = noiseArea.withTrimmedTop(40);
        for (auto &row : resRows)
            row->setBounds(r4.removeFromTop(36));
    }
    tabNoise.setBounds(noiseArea.getX() + 104, noiseArea.getY() + 8, 72, 20);
    tabRes.setBounds(tabNoise.getRight() + 4, noiseArea.getY() + 8, 72, 20);
    tabArp.setBounds(tabRes.getRight() + 4, noiseArea.getY() + 8, 68, 20);
    tabLanes.setBounds(tabArp.getRight() + 4, noiseArea.getY() + 8, juce::jmax(40, juce::jmin(56, noiseArea.getRight() - tabArp.getRight() - 4)), 20);
    {
        // the arpeggiators: which one, its mode; step and octaves; its stops; tempo and note length; rhythm; the tempo
        auto a = noiseArea.withTrimmedTop(40);
        auto line = a.removeFromTop(24);
        for (auto &b : laneSel)
        {
            b.setBounds(line.removeFromLeft(26));
            line.removeFromLeft(3);
        }
        line.removeFromLeft(6);
        for (auto &u : laneUi)
            u.mode.setBounds(line);
        a.removeFromTop(5);
        line = a.removeFromTop(24);
        auto left = line.removeFromLeft(line.getWidth() / 2);
        laneRateLabel.setBounds(left.removeFromLeft(62));
        laneOctLabel.setBounds(line.removeFromLeft(juce::jmin(70, line.getWidth() / 2)));
        for (auto &u : laneUi)
        {
            u.rate.setBounds(left.withTrimmedRight(8));
            u.oct.setBounds(line);
        }
        a.removeFromTop(7);
        line = a.removeFromTop(22);
        const int bw = line.getWidth() / rysum::kNumStops;
        for (auto &b : laneStops)
            b.setBounds(line.removeFromLeft(bw).reduced(1, 0));
        a.removeFromTop(4);
        auto pair = [&a](juce::Component *l, juce::Component *r)
        {
            auto row = a.removeFromTop(32);
            auto lh = row.removeFromLeft(row.getWidth() / 2);
            l->setBounds(lh.withTrimmedRight(8));
            r->setBounds(row);
        };
        auto rowsAt = a;
        for (auto &u : laneUi)
        {
            a = rowsAt;
            pair(u.bpm.get(), u.gate.get());
            pair(u.hits.get(), u.len.get());
        }
        auto row = a.removeFromTop(32);
        tempoHost.setBounds(row.removeFromRight(52).withSizeKeepingCentre(52, 20));
        row.removeFromRight(8);
        tempoRow->setBounds(row);
    }
    {
        // two blocks: the stops above, the notes below; a mode on a line of its own, the two settings
        // beside each other under it
        auto a = noiseArea.withTrimmedTop(40);
        auto pairLine = [&a](juce::ComboBox &c1, juce::Label &l1, juce::ComboBox &c2, juce::Label &l2)
        {
            auto line = a.removeFromTop(24);
            auto left = line.removeFromLeft(line.getWidth() / 2);
            l1.setBounds(left.removeFromLeft(62));
            c1.setBounds(left.withTrimmedRight(8));
            l2.setBounds(line.removeFromLeft(juce::jmin(96, line.getWidth() / 2)));
            c2.setBounds(line);
        };
        auto modeLine = [&a](juce::ComboBox &c, juce::Label &l)
        {
            auto line = a.removeFromTop(24);
            l.setBounds(line.removeFromLeft(140));
            c.setBounds(line);
        };
        modeLine(arpMode, arpModeLabel);
        arpGridButton.setBounds(arpMode.getBounds().removeFromRight(74));
        arpMode.setBounds(arpMode.getBounds().withTrimmedRight(80));
        a.removeFromTop(5);
        pairLine(arpRate, arpRateLabel, arpOrder, arpOrderLabel);
        a.removeFromTop(5);
        {
            // Art and Windzeit side by side
            auto line = a.removeFromTop(26);
            auto left = line.removeFromLeft(line.getWidth() / 2);
            arpStyleLabel.setBounds(left.removeFromLeft(62));
            arpStyle.setBounds(left.withTrimmedRight(8).withSizeKeepingCentre(left.getWidth() - 8, 24));
            arpWindTime->setBounds(line);
        }
        a.removeFromTop(12);
        modeLine(noteArpMode, noteArpModeLabel);
        a.removeFromTop(5);
        pairLine(noteArpRate, noteArpRateLabel, noteArpOct, noteArpOctLabel);
        a.removeFromTop(3);
        noteArpGate->setBounds(a.removeFromTop(34));
        arpNote.setBounds(a.removeFromTop(juce::jlimit(0, 48, a.getHeight())));
    }
    // three tabs and the two mode buttons share one line: narrow enough that the mode buttons do
    // not lie over "Glitch"
    tabSound.setBounds(decayArea.getX() + 112, decayArea.getY() + 8, 50, 20);
    tabSpace.setBounds(tabSound.getRight() + 3, decayArea.getY() + 8, 46, 20);
    tabGlitch.setBounds(tabSpace.getRight() + 3, decayArea.getY() + 8, 52, 20);
    onSum.setBounds(decayArea.getRight() - 49, decayArea.getY() + 8, 49, 20);
    perPipe.setBounds(juce::jmax(tabGlitch.getRight() + 6, onSum.getX() - 66), decayArea.getY() + 8,
                      66, 20);

    auto o = outArea.withTrimmedTop(40);
    {
        auto top = o.removeFromTop(120);
        meterArea = top.removeFromLeft(110);
        top.removeFromLeft(16);
        outInfoArea = top;
    }
    volume.setBounds(meterArea.getRight() - 30, meterArea.getY(), 28, meterArea.getHeight());
    folderButton.setBounds(outInfoArea.getX(), outInfoArea.getBottom() - 22, outInfoArea.getWidth(),
                           22);
    o.removeFromTop(14);
    scenesArea = o.removeFromTop(18);
    {
        auto b = o.removeFromTop(30);
        const int bw = 44;
        for (auto &sb : sceneButtons)
        {
            sb->setBounds(b.removeFromLeft(bw));
            b.removeFromLeft(6);
        }
        repairButton.setBounds(b.removeFromRight(juce::jmin(96, b.getWidth())));
        b.removeFromRight(6);
        crashButton.setBounds(b.removeFromRight(juce::jmin(80, b.getWidth())));
        o.removeFromTop(4);
        sceneMorph->setBounds(o.removeFromTop(30));
    }

    auto kb = keyboardArea;
    photoArea = kb.removeFromLeft(250);
    keys.setBounds(kb.reduced(20, 0).withTrimmedTop(34).withTrimmedBottom(10).withTrimmedLeft(0));
}

void ConsoleView::showNoiseTab(bool res)
{
    showActionTab(res ? 1 : 0);
}

void ConsoleView::showActionTab(int tab)
{
    actionTab = tab;
    resTab = tab == 1;
    tabNoise.setToggleState(tab == 0, juce::dontSendNotification);
    tabRes.setToggleState(tab == 1, juce::dontSendNotification);
    tabArp.setToggleState(tab == 2, juce::dontSendNotification);
    tabLanes.setToggleState(tab == 3, juce::dontSendNotification);
    for (auto &r : noiseRows)
        r->setVisible(tab == 0);
    for (auto &r : resRows)
        r->setVisible(tab == 1);
    spreadChoice.setVisible(tab == 0);
    for (juce::Component *c : {(juce::Component *)&arpMode, (juce::Component *)&arpRate, (juce::Component *)&arpOrder,
                               (juce::Component *)&arpModeLabel, (juce::Component *)&arpRateLabel,
                               (juce::Component *)&arpOrderLabel, (juce::Component *)&arpNote,
                               (juce::Component *)&noteArpMode, (juce::Component *)&noteArpRate,
                               (juce::Component *)&noteArpOct, (juce::Component *)&noteArpModeLabel,
                               (juce::Component *)&noteArpRateLabel, (juce::Component *)&noteArpOctLabel,
                               (juce::Component *)noteArpGate.get(), (juce::Component *)&arpGridButton,
                               (juce::Component *)&arpStyle, (juce::Component *)&arpStyleLabel,
                               (juce::Component *)arpWindTime.get()})
        c->setVisible(tab == 2);
    for (int l = 0; l < 3; ++l)
    {
        auto &u = laneUi[(size_t)l];
        const bool on = tab == 3 && l == laneShown;
        for (juce::Component *c : {(juce::Component *)&u.mode, (juce::Component *)&u.rate, (juce::Component *)&u.oct,
                                   (juce::Component *)u.bpm.get(), (juce::Component *)u.gate.get(),
                                   (juce::Component *)u.hits.get(), (juce::Component *)u.len.get()})
            c->setVisible(on);
        laneSel[(size_t)l].setVisible(tab == 3);
        laneSel[(size_t)l].setToggleState(l == laneShown, juce::dontSendNotification);
    }
    for (auto &b : laneStops)
        b.setVisible(tab == 3);
    for (juce::Component *c : {(juce::Component *)&laneRateLabel, (juce::Component *)&laneOctLabel,
                               (juce::Component *)tempoRow.get(), (juce::Component *)&tempoHost})
        c->setVisible(tab == 3);
    if (tab == 3)
        refreshLaneStops(true);
    repaint(noiseArea);
}

void ConsoleView::showLane(int lane)
{
    laneShown = juce::jlimit(0, 2, lane);
    showActionTab(3);
}

/** the stop buttons: lit when the stop belongs to the arpeggiator shown, with the number of another's */
void ConsoleView::refreshLaneStops(bool force)
{
    static const char *shortName[rysum::kNumStops]{"P 8", "G 8", "4", "2", "Sq", "Mx", "Tr", "P 16"};
    for (int slot = 0; slot < rysum::kNumStops; ++slot)
    {
        const int s = rysum::kDisplayOrder[(size_t)slot];
        const int l = juce::roundToInt(proc.apvts.getRawParameterValue("stopLane" + juce::String(s))->load());
        const int key = l * 4 + laneShown;
        if (!force && shownStopLane[(size_t)slot] == key)
            continue;
        shownStopLane[(size_t)slot] = key;
        auto &b = laneStops[(size_t)slot];
        b.setToggleState(l == laneShown + 1, juce::dontSendNotification);
        b.setButtonText(l > 0 && l != laneShown + 1 ? juce::String(shortName[s]) + " " + juce::String(l)
                                                    : juce::String(shortName[s]));
    }
}

void ConsoleView::showDecayTab(int tab)
{
    decayTab = tab;
    const bool space = tab == 1;
    spaceTab = space;
    for (auto &r : glitchRows)
        r->setVisible(tab == 2);
    tabGlitch.setToggleState(tab == 2, juce::dontSendNotification);
    tabSound.setToggleState(tab == 0, juce::dontSendNotification);
    tabSpace.setToggleState(space, juce::dontSendNotification);
    for (auto &r : decayRows)
        r->setVisible(tab == 0);
    for (auto &r : spaceRows)
        r->setVisible(space);
    spaceGlitchBtn.setVisible(space);
    perPipe.setVisible(tab == 0);
    onSum.setVisible(tab == 0);
    repaint(decayArea);
}

juce::String ConsoleView::spaceInfo() const
{
    const int out = juce::roundToInt(proc.apvts.getRawParameterValue("output")->load());
    if (out == 0)
        return rysum::tr("Stereo: nur das Raster");
    const float e = proc.engine.spaceErosionNow.load();
    return e > 0.005f ? rysum::tr("abgetragen ") +
                            juce::String(juce::roundToInt(e * 100.0f)) + " %"
                      : juce::String();
}

void ConsoleView::refresh()
{
    const bool sum = proc.apvts.getRawParameterValue("degMode")->load() > 0.5f;
    perPipe.setToggleState(!sum, juce::dontSendNotification);
    onSum.setToggleState(sum, juce::dontSendNotification);
    meterL = proc.engine.meterL.load();
    meterR = proc.engine.meterR.load();
    if (spaceTab)
    {
        const auto si = spaceInfo();
        if (si != shownSpaceInfo)
        {
            shownSpaceInfo = si;
            repaint(decayArea.withHeight(36));
        }
    }
    testToneLevel->repaint();
    testToneColour->repaint();
    if (const int o = juce::roundToInt(proc.apvts.getRawParameterValue("glkOct")->load()); o != shownGlkOct)
    {
        shownGlkOct = o;
        static const char *feet[]{"16\xe2\x80\xb2", "8\xe2\x80\xb2", "4\xe2\x80\xb2", "2\xe2\x80\xb2", "1\xe2\x80\xb2"};
        glkTile.footage = juce::String::fromUTF8(feet[juce::jlimit(0, 4, o)]);
        glkTile.repaint();
    }
    keys.refresh();
    if (actionTab == 3)
        refreshLaneStops(false);
    {
        const float x = proc.apvts.getRawParameterValue("sceneMorph")->load();
        if (proc.getSceneVersion() != shownSceneVersion || std::abs(x - shownMorph) > 0.001f)
        {
            shownSceneVersion = proc.getSceneVersion();
            shownMorph = x;
            for (int s = 0; s < (int)sceneButtons.size(); ++s)
            {
                sceneButtons[(size_t)s]->current = std::abs(x - (float)s) < 0.02f;
                sceneButtons[(size_t)s]->repaint();
            }
        }
    }
    repaint(outArea);
}

void ConsoleView::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    if (!(dbg::skip & dbg::skipTranslucent))
    {
        juce::Graphics::ScopedSaveState ss(g);
        g.setOpacity(0.09f);
        drawCover(g, A.wall, getLocalBounds().toFloat(), 0.3f);
    }

    // stops header
    auto head = stopsArea.withHeight(20);
    g.setColour(col::mute);
    g.setFont(A.sansFont(11.0f).withExtraKerningFactor(0.18f));
    g.drawText(rysum::tr("Register").toUpperCase(), head, juce::Justification::centredLeft);
    int on = 0;
    for (int s = 0; s < kNumStops; ++s)
        on += proc.apvts.getRawParameterValue(RysumProcessor::stopParamId(s))->load() > 0.5f;
    on += proc.apvts.getRawParameterValue("voxOn")->load() > 0.5f; // the Vox humana
    on += proc.apvts.getRawParameterValue("glkOn")->load() > 0.5f; // the Glocken
    g.setFont(A.sansFont(11.0f).withExtraKerningFactor(0.18f));
    g.drawText(rysum::tr("Klangerzeugung").toUpperCase(), engineLabel, juce::Justification::centredLeft);
    g.setFont(A.monoFont(11.0f));
    g.drawText(juce::String(on) + rysum::tr(" von ") + juce::String(kNumStops + 2) + rysum::tr(" gezogen"), head,
               juce::Justification::centredRight);

    drawSectionTitle(g, noiseArea, rysum::tr("Traktur"));
    g.setFont(Assets::get().sansFont(14.0f));
    g.setColour(col::ink);
    if (actionTab == 0)
        g.drawText(rysum::tr("T\xc3\xb6ne verteilen"), spreadLabel,
                   juce::Justification::centredLeft);
    drawSectionTitle(g, decayArea, rysum::tr("Verfall"), spaceTab ? shownSpaceInfo : juce::String());
    drawSectionTitle(g, outArea, rysum::tr("Ausgang"));

    // meters + volume scale
    auto m = meterArea;
    auto scale = m.removeFromLeft(30);
    g.setFont(A.monoFont(10.0f));
    g.setColour(col::faint);
    const char *labels[]{"+12", "-6", "-24", "-42", "-60"};
    for (int i = 0; i < 5; ++i)
        g.drawText(rysum::tr(labels[i]),
                   scale.withHeight(12).withY(scale.getY() + (i * (scale.getHeight() - 12) / 4)),
                   juce::Justification::centredLeft);
    auto meterBar = [&](juce::Rectangle<int> b, float v)
    {
        g.setColour(juce::Colour(0xff23231f));
        g.fillRect(b);
        const float db = juce::Decibels::gainToDecibels(v, -60.0f);
        const float frac = juce::jlimit(0.0f, 1.0f, (db + 60.0f) / 72.0f);
        g.setColour(db > 0.0f ? col::white : col::ink);
        g.fillRect(b.withTrimmedTop((int)((1.0f - frac) * (float)b.getHeight())));
    };
    meterBar({m.getX() + 4, m.getY(), 10, m.getHeight()}, meterL);
    meterBar({m.getX() + 20, m.getY(), 10, m.getHeight()}, meterR);

    auto info = outInfoArea;
    g.setFont(A.sansFont(14.0f));
    g.setColour(col::ink);
    g.drawText(((rysum::tr("Lautst\xc3\xa4rke"))), info.removeFromTop(18),
               juce::Justification::centredLeft);
    g.setFont(A.monoFont(12.0f));
    g.setColour(col::dim);
    g.drawText(proc.apvts.getParameter("master")->getCurrentValueAsText() + " dB",
               info.withY(info.getY() - 18).withHeight(18), juce::Justification::centredRight);
    g.setFont(A.monoFont(11.0f));
    g.setColour(col::mute);
    g.drawText(juce::String(proc.engine.activeVoices.load()) + rysum::tr(" Stimmen aktiv"),
               info.removeFromTop(18), juce::Justification::centredLeft);
    g.drawFittedText(rysum::trText(proc.getLoadStatus()), info.removeFromTop(48), juce::Justification::topLeft, 3);
    {
        g.setColour(col::mute);
        g.setFont(A.sansFont(11.0f).withExtraKerningFactor(0.18f));
        g.drawText(rysum::tr("Szenen").toUpperCase(), scenesArea, juce::Justification::centredLeft);
        int n = 0;
        for (int s = 0; s < RysumProcessor::kNumScenes; ++s)
            n += proc.isSceneStored(s);
        g.setFont(A.monoFont(10.5f));
        g.drawText(n == 0 ? rysum::tr("Klick auf einen Buchstaben speichert")
                          : juce::String(n) + rysum::tr(" gespeichert"),
                   scenesArea, juce::Justification::centredRight);
    }

    // keyboard band
    g.setColour(col::line);
    g.fillRect(keyboardArea.getX(), keyboardArea.getY(), keyboardArea.getWidth(), 1);
    {
        juce::Graphics::ScopedSaveState ss(g);
        drawCover(g, A.keys, photoArea.toFloat().withTrimmedTop(1), 0.52f);
    }
    auto kh =
        keyboardArea.withTrimmedLeft(270).withTrimmedRight(20).withTrimmedTop(12).withHeight(16);
    g.setFont(A.monoFont(11.0f));
    g.setColour(col::mute);
    const bool extended = proc.usesExtendedRange();
    const bool chromatic = proc.apvts.getRawParameterValue("temperament")->load() > 0.5f;
    auto compass = rysum::tr("C \xe2\x80\x93 a\xe2\x80\xb3 \xc2\xb7 kurze Oktave \xc2\xb7 41 Tasten");
    if (extended)
        compass = rysum::tr("C1 \xe2\x80\x93 C8 \xc2\xb7 chromatisch");
    else if (chromatic)
        compass = rysum::tr("C \xe2\x80\x93 a\xe2\x80\xb3 \xc2\xb7 chromatisch");
    g.drawText(compass, kh, juce::Justification::centredLeft);
    g.drawText(extended ? "MIDI 24-108" : "MIDI 36-81", kh, juce::Justification::centredRight);
}
} // namespace rysum::ui
