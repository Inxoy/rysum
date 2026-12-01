#include "HoerschuleView.h"

namespace rysum::ui
{
namespace
{
constexpr int kTestTrials = 24, kCompareTrials = 12, kWindow = 10, kMaxBands = 6;
constexpr float kBaseDb = -6.0f;
// the buttons in their order on the page (the modes' numbers are those of the logs)
constexpr int kModeOrder[]{hoer::Show, hoer::Explore, hoer::Practice, hoer::Test, hoer::Compare};
const char *modeName(int m)
{
    switch (m)
    {
    case hoer::Show:
        return "Vorf\xc3\xbchren";
    case hoer::Explore:
        return "Erkunden";
    case hoer::Practice:
        return "\xc3\x9c" "ben";
    case hoer::Test:
        return "Test";
    default:
        return "Vergleich";
    }
}
double nowS()
{
    return juce::Time::getMillisecondCounterHiRes() * 0.001;
}
} // namespace

CueCodeEditor::BarLook &CueCodeEditor::barLook()
{
    static BarLook look; // (outlives every page: sliders let go of it when they go)
    return look;
}

void CueCodeEditor::BarLook::drawLinearSlider(juce::Graphics &g, int x, int y, int w, int h, float pos, float, float,
                                              juce::Slider::SliderStyle, juce::Slider &s)
{
    const auto r = juce::Rectangle<float>((float)x, (float)y, (float)w, (float)h);
    g.setColour(col::panel);
    g.fillRect(r);
    // (signed ranges fill from the middle)
    const double lo = s.getMinimum(), hi = s.getMaximum();
    const float zero = lo < 0.0 && hi > 0.0 ? (float)s.valueToProportionOfLength(0.0) * (float)w + (float)x : (float)x;
    g.setColour(col::track.brighter(0.25f));
    g.fillRect(juce::Rectangle<float>(juce::jmin(zero, pos), (float)y, std::abs(pos - zero), (float)h));
    g.setColour(s.isMouseOverOrDragging() ? col::mute : col::border);
    g.drawRect(r, 1.0f);
}

juce::Font CueCodeEditor::BarLook::getLabelFont(juce::Label &)
{
    return Assets::get().monoFont(10.0f);
}

juce::Label *CueCodeEditor::BarLook::createSliderTextBox(juce::Slider &s)
{
    auto *l = juce::LookAndFeel_V4::createSliderTextBox(s);
    l->setColour(juce::Label::textColourId, col::ink);
    l->setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    l->setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setJustificationType(juce::Justification::centred);
    return l;
}

namespace
{
void bar(juce::Slider &s, double lo, double hi, double step, const juce::String &suffix, double mid = 0.0)
{
    s.setLookAndFeel(&CueCodeEditor::barLook());
    s.setSliderStyle(juce::Slider::LinearBar);
    s.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 0, 0);
    s.setRange(lo, hi, step);
    if (mid > 0.0)
        s.setSkewFactorFromMidPoint(mid);
    s.setTextValueSuffix(rysum::tr(suffix));
    s.setColour(juce::Slider::trackColourId, col::track);
    s.setColour(juce::Slider::textBoxTextColourId, col::ink);
    s.setColour(juce::Slider::textBoxOutlineColourId, col::border);
}
} // namespace

// ===========================================================================
// the own code
// ===========================================================================
CueCodeEditor::Row::Row()
{
    bar(hz, 100.0, 16000.0, 10.0, " Hz", 1500.0);
    bar(oct, 0.2, 3.0, 0.05, " Okt");
    bar(db, -20.0, 20.0, 0.5, " dB");
    bar(az, -180.0, 180.0, 5.0, juce::String::fromUTF8("\xc2\xb0"));
    bar(el, -90.0, 90.0, 5.0, juce::String::fromUTF8("\xc2\xb0"));
    hz.setTooltip(rysum::tr("Mitte des Bandes"));
    oct.setTooltip(rysum::tr("Breite (halbe H\xc3\xb6he, in Oktaven)"));
    db.setTooltip(rysum::tr("St\xc3\xa4rke in der Richtung, in die das Band zeigt"));
    az.setTooltip(rysum::tr("Richtung, in der das Band am st\xc3\xa4rksten ist: Azimut (0 = vorn, 90 = links)"));
    el.setTooltip(rysum::tr("... und H\xc3\xb6he (90 = oben)"));
    shape.setTooltip(rysum::tr("lin: stark in der Richtung, umgekehrt auf der Gegenseite \xc2\xb7 "
                               "Kappe: nur rund um die Richtung"));
    del.setTooltip(rysum::tr("Band entfernen"));
    for (auto *s : {&hz, &oct, &db, &az, &el})
    {
        s->onValueChange = [this]
        {
            if (onChange)
                onChange();
        };
        addAndMakeVisible(*s);
    }
    shape.setClickingTogglesState(true);
    shape.onClick = [this]
    {
        shape.setButtonText(shape.getToggleState() ? "Kappe" : "lin");
        if (onChange)
            onChange();
    };
    del.onClick = [this]
    {
        if (onDelete)
            onDelete();
    };
    addAndMakeVisible(shape);
    addAndMakeVisible(del);
}

void CueCodeEditor::Row::resized()
{
    auto r = getLocalBounds();
    del.setBounds(r.removeFromRight(22));
    r.removeFromRight(3);
    shape.setBounds(r.removeFromRight(44));
    r.removeFromRight(3);
    const int w = (r.getWidth() - 4 * 3) / 5;
    for (auto *s : {&hz, &oct, &db, &az, &el})
    {
        s->setBounds(r.removeFromLeft(w));
        r.removeFromLeft(3);
    }
}

CueCodeEditor::CueCodeEditor(RysumProcessor &p) : proc(p)
{
    templ.addItem(rysum::tr("Vorlage: Blauert-\xc3\xa4hnlich"), 1);
    templ.addItem(rysum::tr("Vorlage: nur Kerbe"), 2);
    templ.addItem(rysum::tr("Vorlage: leer"), 3);
    templ.setSelectedId(1, juce::dontSendNotification);
    addAndMakeVisible(templ);
    fresh.setTooltip(rysum::tr("Einen neuen Code aus der Vorlage beginnen"));
    fresh.onClick = [this] { useTemplate(templ.getSelectedId()); };
    addAndMakeVisible(fresh);
    load.setTooltip(rysum::tr("Einen gespeicherten Code laden (JSON)"));
    load.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser>(rysum::tr("Code laden"), folder, "*.json");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser &fc)
                             {
                                 if (fc.getResult().existsAsFile())
                                     loadFile(fc.getResult());
                             });
    };
    addAndMakeVisible(load);
    bar(lr, 0.0, 24.0, 0.5, " dB links/rechts");
    lr.setTooltip(rysum::tr("Pegelunterschied der Lautsprecher f\xc3\xbcr einen Klang ganz von der Seite"));
    lr.onValueChange = [this] { changed(); };
    addAndMakeVisible(lr);
    addBand.onClick = [this]
    {
        fromRows();
        if ((int)design.bands.size() >= kMaxBands)
            return;
        design.bands.push_back({});
        rebuildRows();
        changed();
    };
    addAndMakeVisible(addBand);
    notchOn.setClickingTogglesState(true);
    notchOn.setTooltip(rysum::tr("Eine Kerbe, die mit der H\xc3\xb6he wandert: von bei der unteren H\xc3\xb6he bis "
                                 "bei der oberen"));
    notchOn.onClick = [this] { changed(); };
    addAndMakeVisible(notchOn);
    bar(nLow, 1000.0, 18000.0, 50.0, " Hz unten", 6000.0);
    bar(nHigh, 1000.0, 18000.0, 50.0, " Hz oben", 6000.0);
    bar(nDb, 0.0, 30.0, 0.5, " dB tief");
    bar(nOct, 0.1, 2.0, 0.05, " Okt breit");
    bar(nElLow, -90.0, 90.0, 5.0, juce::String::fromUTF8("\xc2\xb0 unten"));
    bar(nElHigh, -90.0, 90.0, 5.0, juce::String::fromUTF8("\xc2\xb0 oben"));
    for (auto *s : {&nLow, &nHigh, &nDb, &nOct, &nElLow, &nElHigh})
    {
        s->onValueChange = [this] { changed(); };
        addAndMakeVisible(*s);
    }
    saveButton.setTooltip(rysum::tr("Speichert den Code unter dem Namen der Person, als n\xc3\xa4" "chste Version "
                                    "(Dokumente/Rysum/H\xc3\xb6rschule/Codes)"));
    saveButton.onClick = [this] { save(); };
    addAndMakeVisible(saveButton);
    listen.setTooltip(rysum::tr("Stellt die Ausgabe auf Gelernter Raum mit diesem Code"));
    listen.onClick = [this]
    {
        apply();
        if (auto *o = proc.apvts.getParameter("output"))
            o->setValueNotifyingHost(o->convertTo0to1((float)RysumProcessor::kLearnedOutput));
    };
    addAndMakeVisible(listen);
    useTemplate(1);
    dirty = false;
    constructing = false; // (from now on a change is heard at once)
}

void CueCodeEditor::useTemplate(int t)
{
    rysum::CueFileDesign d;
    d.lrDb = 12.0f;
    if (t == 1)
    {
        // like the built-in code: the bands linear in the front (behind they turn round), a notch, overhead
        auto band = [&](float hz, float oct, float db, float az, float el, bool cap)
        {
            rysum::CueFileDesign::Band b;
            b.hz = hz;
            b.octaves = oct;
            b.db = db;
            b.az = az;
            b.el = el;
            b.cap = cap;
            b.focus = cap ? 3.0f : 1.0f;
            d.bands.push_back(b);
        };
        band(350.0f, 1.0f, 6.0f, 0.0f, 0.0f, false);
        band(3800.0f, 0.8f, 6.0f, 0.0f, 0.0f, false);
        band(1000.0f, 0.8f, -6.0f, 0.0f, 0.0f, false);
        band(11000.0f, 0.8f, -6.0f, 0.0f, 0.0f, false);
        band(8000.0f, 1.0f, 6.0f, 0.0f, 90.0f, true);
    }
    d.notch = t != 3;
    design.bands = d.bands;
    design.lrDb = d.lrDb;
    design.notch = d.notch;
    design.notchLow = 5000.0f;
    design.notchHigh = 12000.0f;
    design.notchElLow = -45.0f;
    design.notchElHigh = 60.0f;
    design.notchDb = 15.0f;
    design.notchOct = 0.5f;
    rebuildRows();
    changed();
}

void CueCodeEditor::rebuildRows()
{
    updating = true;
    rows.clear();
    for (size_t i = 0; i < design.bands.size() && (int)i < kMaxBands; ++i)
    {
        auto r = std::make_unique<Row>();
        const auto &b = design.bands[i];
        r->hz.setValue(b.hz, juce::dontSendNotification);
        r->oct.setValue(b.octaves, juce::dontSendNotification);
        r->db.setValue(b.db, juce::dontSendNotification);
        r->az.setValue(b.az, juce::dontSendNotification);
        r->el.setValue(b.el, juce::dontSendNotification);
        r->shape.setToggleState(b.cap, juce::dontSendNotification);
        r->shape.setButtonText(b.cap ? "Kappe" : "lin");
        r->onChange = [this] { changed(); };
        auto *raw = r.get();
        CueCodeEditor *self = this;
        r->onDelete = [self, raw]
        {
            self->fromRows();
            for (size_t k = 0; k < self->rows.size(); ++k)
                if (self->rows[k].get() == raw && k < self->design.bands.size())
                    self->design.bands.erase(self->design.bands.begin() + (std::ptrdiff_t)k);
            juce::Component::SafePointer<CueCodeEditor> safe(self);
            juce::MessageManager::callAsync(
                [safe]
                {
                    if (safe != nullptr)
                    {
                        safe->rebuildRows();
                        safe->changed();
                    }
                });
        };
        addAndMakeVisible(*r);
        rows.push_back(std::move(r));
    }
    lr.setValue(design.lrDb >= 0.0f ? design.lrDb : 12.0f, juce::dontSendNotification);
    notchOn.setToggleState(design.notch, juce::dontSendNotification);
    nLow.setValue(design.notchLow, juce::dontSendNotification);
    nHigh.setValue(design.notchHigh, juce::dontSendNotification);
    nDb.setValue(design.notchDb, juce::dontSendNotification);
    nOct.setValue(design.notchOct, juce::dontSendNotification);
    nElLow.setValue(design.notchElLow, juce::dontSendNotification);
    nElHigh.setValue(design.notchElHigh, juce::dontSendNotification);
    addBand.setEnabled((int)rows.size() < kMaxBands);
    updating = false;
    resized();
    repaint();
}

void CueCodeEditor::fromRows()
{
    for (size_t i = 0; i < rows.size() && i < design.bands.size(); ++i)
    {
        auto &b = design.bands[i];
        const auto &r = *rows[i];
        b.hz = (float)r.hz.getValue();
        b.octaves = (float)r.oct.getValue();
        b.db = (float)r.db.getValue();
        b.az = (float)r.az.getValue();
        b.el = (float)r.el.getValue();
        b.cap = r.shape.getToggleState();
        b.focus = b.cap ? 3.0f : 1.0f;
    }
    design.lrDb = (float)lr.getValue();
    design.notch = notchOn.getToggleState();
    design.notchLow = (float)nLow.getValue();
    design.notchHigh = (float)nHigh.getValue();
    design.notchDb = (float)nDb.getValue();
    design.notchOct = (float)nOct.getValue();
    design.notchElLow = (float)nElLow.getValue();
    design.notchElHigh = juce::jmax((float)nElHigh.getValue(), design.notchElLow + 1.0f);
}

void CueCodeEditor::changed()
{
    if (updating)
        return;
    fromRows();
    dirty = true;
    if (!constructing)
        apply();
    repaint();
}

void CueCodeEditor::apply()
{
    auto d = std::make_shared<rysum::CueFileDesign>(design);
    d->name = hoer::safeName(participant);
    d->version = dirty ? savedVersion + 1 : juce::jmax(1, savedVersion);
    proc.setCueDesign(d);
    if (auto *c = proc.apvts.getParameter("cueDesign"))
        if (juce::roundToInt(c->convertFrom0to1(c->getValue())) != rysum::CueParams::Datei)
            c->setValueNotifyingHost(c->convertTo0to1((float)rysum::CueParams::Datei));
}

juce::String CueCodeEditor::logId() const
{
    return "datei:" + hoer::safeName(participant) + "-v" + juce::String(dirty ? savedVersion + 1 : juce::jmax(1, savedVersion)) +
           (dirty ? "-entwurf" : "");
}

bool CueCodeEditor::save()
{
    fromRows();
    if (!folder.createDirectory())
        return false;
    const int v = dirty || savedVersion == 0 ? savedVersion + 1 : savedVersion;
    design.name = hoer::safeName(participant);
    design.version = v;
    const auto f = folder.getChildFile(design.name + ".json");
    if (!f.replaceWithText(design.toJson()))
        return false;
    savedVersion = v;
    dirty = false;
    proc.setCueDesign(std::make_shared<rysum::CueFileDesign>(design), f);
    apply();
    repaint();
    return true;
}

void CueCodeEditor::loadFile(const juce::File &f)
{
    juce::String err;
    auto d = rysum::CueFileDesign::parse(f.loadFileAsString(), err);
    if (d == nullptr)
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, rysum::tr("Code-Datei"), err);
        return;
    }
    design = *d;
    savedVersion = design.version;
    dirty = false;
    rebuildRows();
    proc.setCueDesign(std::make_shared<rysum::CueFileDesign>(design), f);
    apply();
}

void CueCodeEditor::setParticipant(const juce::String &name)
{
    if (name.trim() == participant.trim())
        return;
    participant = name.trim();
    const auto f = folder.getChildFile(hoer::safeName(participant) + ".json");
    if (f.existsAsFile())
        loadFile(f);
    else
    {
        savedVersion = 0;
        dirty = true;
    }
    repaint();
}

void CueCodeEditor::resized()
{
    auto r = getLocalBounds();
    auto row = r.removeFromTop(26);
    templ.setBounds(row.removeFromLeft(178));
    row.removeFromLeft(4);
    fresh.setBounds(row.removeFromLeft(52));
    row.removeFromLeft(4);
    load.setBounds(row);
    r.removeFromTop(4);
    idArea = r.removeFromTop(20);
    lr.setBounds(r.removeFromTop(22));
    r.removeFromTop(6);
    headArea = r.removeFromTop(16);
    for (auto &rw : rows)
    {
        rw->setBounds(r.removeFromTop(24));
        r.removeFromTop(2);
    }
    for (int i = (int)rows.size(); i < kMaxBands; ++i)
        r.removeFromTop(26);
    addBand.setBounds(r.removeFromTop(24).withWidth(90));
    r.removeFromTop(8);
    notchOn.setBounds(r.removeFromTop(24).withWidth(140));
    r.removeFromTop(3);
    for (auto trio : {std::array<juce::Slider *, 3>{&nLow, &nHigh, &nDb}, std::array<juce::Slider *, 3>{&nElLow, &nElHigh, &nOct}})
    {
        auto line = r.removeFromTop(22);
        const int w = (line.getWidth() - 6) / 3;
        for (auto *s : trio)
        {
            s->setBounds(line.removeFromLeft(w));
            line.removeFromLeft(3);
        }
        r.removeFromTop(3);
    }
    r.removeFromTop(8);
    row = r.removeFromTop(28);
    saveButton.setBounds(row.removeFromLeft(110));
    row.removeFromLeft(6);
    listen.setBounds(row);
}

void CueCodeEditor::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.setFont(A.monoFont(10.5f));
    g.setColour(dirty ? col::rubric.brighter(0.3f) : col::dim);
    g.drawText(logId() + (dirty ? rysum::tr("  (nicht gespeichert)") : juce::String()), idArea,
               juce::Justification::centredLeft);
    g.setColour(col::faint);
    g.drawText(rysum::tr("Band: Mitte \xc2\xb7 Breite \xc2\xb7 St\xc3\xa4rke \xc2\xb7 Richtung (Azimut, H\xc3\xb6he) \xc2\xb7 Form"),
               headArea, juce::Justification::centredLeft);
}

// ===========================================================================
// the page
// ===========================================================================
HoerschuleView::HoerschuleView(RysumProcessor &p) : proc(p), code(p)
{
    setWantsKeyboardFocus(true);
    back.onClick = [this]
    {
        stop();
        if (onBack)
            onBack();
    };
    addAndMakeVisible(back);
    for (auto *l : {&participantLabel, &positionLabel})
    {
        l->setFont(Assets::get().monoFont(11.0f));
        l->setColour(juce::Label::textColourId, col::mute);
        addAndMakeVisible(*l);
    }
    participantLabel.setText(rysum::tr("Person"), juce::dontSendNotification);
    positionLabel.setText(rysum::tr("Sitzplatz"), juce::dontSendNotification);
    participant.setTooltip(rysum::tr("Wer h\xc3\xb6rt (kommt ins Protokoll; der eigene Code wird unter diesem Namen "
                                     "gespeichert und geladen)"));
    participant.onTextChange = [this] { code.setParticipant(participant.getText()); };
    participant.onReturnKey = [this] { grabKeyboardFocus(); };
    addAndMakeVisible(participant);
    position.setText("mitte", juce::dontSendNotification);
    position.setTooltip(rysum::tr("Wo du sitzt (kommt ins Protokoll), z. B. \xe2\x80\x9emitte\xe2\x80\x9c, "
                                  "\xe2\x80\x9e" "1 m links\xe2\x80\x9c, \xe2\x80\x9e" "Ecke\xe2\x80\x9c"));
    position.onReturnKey = [this] { grabKeyboardFocus(); };
    addAndMakeVisible(position);
    const char *tabNames[]{"Training", "Eigener Code", "Ergebnisse"};
    for (int t = 0; t < 3; ++t)
    {
        tabs[(size_t)t].setButtonText(rysum::tr(tabNames[t]));
        tabs[(size_t)t].onClick = [this, t] { showTab(t); };
        addAndMakeVisible(tabs[(size_t)t]);
    }

    const char *tips[hoer::kNumModes]{};
    tips[hoer::Show] = "Spielt die Richtungen vor und zeigt sie dabei (mit \xe2\x80\x9e" "bewegt\xe2\x80\x9c: "
                       "ein Klang wandert langsam rundherum und \xc3\xbc" "ber den Kopf): zum Kennenlernen des Codes.";
    tips[hoer::Explore] = "Eine Pfeife klingt, solange du willst; ziehe sie auf dem Kreis und dem H\xc3\xb6hen-Streifen "
                          "herum und h\xc3\xb6re, wie jede Richtung klingt (mit \xe2\x80\x9e" "bewegt\xe2\x80\x9c "
                          "kreist sie von selbst, wenn du sie l\xc3\xa4sst). R = eine andere Pfeife.";
    tips[hoer::Practice] = "Ein Klang aus einer zuf\xc3\xa4lligen Richtung; du klickst, woher er kam (bewegt: wo er "
                           "ankam), danach siehst du die richtige Richtung. Erst vier Richtungen, dann acht, dann "
                           "jede \xe2\x80\x93 je nachdem, wie gut es geht.";
    tips[hoer::Test] = "24 Kl\xc3\xa4nge aus beliebigen Richtungen, ohne Auswertung dazwischen: f\xc3\xbcr vorher / nachher.";
    tips[hoer::Compare] = "Derselbe Test in Stereo, Transaural und Gelernter Raum, in zuf\xc3\xa4lliger Reihenfolge (je 12 "
                          "Kl\xc3\xa4nge). Die Ausgabe wird dazu umgeschaltet und danach zur\xc3\xbc" "ckgestellt.";
    for (int i = 0; i < hoer::kNumModes; ++i)
    {
        const int m = kModeOrder[i];
        auto &b = modeButtons[(size_t)i];
        b.setButtonText(rysum::tr(modeName(m)));
        b.setTooltip(rysum::tr(tips[m]));
        b.onClick = [this, m]
        {
            if (!running)
                setMode(m);
        };
        addAndMakeVisible(b);
    }
    stimulus.addItem(rysum::tr("Orgelpfeifen"), 1);
    stimulus.addItem(rysum::tr("Rauschen"), 2);
    stimulus.addItem(rysum::tr("Ton"), 3);
    stimulus.addItem(rysum::tr("abwechselnd"), 4);
    stimulus.setSelectedId(1, juce::dontSendNotification);
    stimulus.setTooltip(rysum::tr("Der Klang der Proben: die Pfeifen der Orgel (zuf\xc3\xa4llig Register und Taste), ein "
                                  "Rauschsto\xc3\x9f, ein Ton oder alles im Wechsel. Jede Probe ist \xc2\xb1" "6 dB lauter "
                                  "oder leiser (die Lautst\xc3\xa4rke verr\xc3\xa4t nichts)."));
    addAndMakeVisible(stimulus);
    moving.setClickingTogglesState(true);
    moving.setTooltip(rysum::tr("Die Kl\xc3\xa4nge wandern: von einem Ort einen Bogen zu einem anderen (2,4 s). "
                                "Geantwortet wird, wo der Klang ankam. Bewegung macht es leichter, dem Code zu folgen."));
    addAndMakeVisible(moving);
    startButton.onClick = [this]
    {
        if (running)
            stop();
        else
            start();
    };
    addAndMakeVisible(startButton);
    replayButton.onClick = [this]
    {
        if (!running)
            return;
        if (mode == hoer::Explore)
        {
            // another pipe
            proc.hoerStop();
            chooseStimulus();
            proc.hoerProbe(now.az, now.el, stimKind, stimKey, kBaseDb, 3600.0f);
        }
        else if (phase == Asking && mode != hoer::Test && mode != hoer::Compare)
            play();
    };
    replayButton.setTooltip(rysum::tr("Dieselbe Probe noch einmal (nur beim \xc3\x9c" "ben); beim Erkunden: eine andere Pfeife"));
    addAndMakeVisible(replayButton);
    answerButton.onClick = [this] { submit(); };
    addAndMakeVisible(answerButton);
    onlyMe.setClickingTogglesState(true);
    onlyMe.setToggleState(true, juce::dontSendNotification);
    onlyMe.setTooltip(rysum::tr("Der Verlauf nur f\xc3\xbcr die Person oben (aus: alle)"));
    onlyMe.onClick = [this] { reloadStats(); };
    addChildComponent(onlyMe);
    addChildComponent(code);
    setMode(hoer::Practice);
    showTab(0);
    reloadStats();
}

HoerschuleView::~HoerschuleView()
{
    stop();
}

void HoerschuleView::visibilityChanged()
{
    if (!isVisible())
        stop();
    else
    {
        reloadStats();
        grabKeyboardFocus();
    }
}

void HoerschuleView::setMode(int m)
{
    mode = juce::jlimit(0, hoer::kNumModes - 1, m);
    for (int i = 0; i < hoer::kNumModes; ++i)
        modeButtons[(size_t)i].setToggleState(kModeOrder[i] == mode, juce::dontSendNotification);
    answerButton.setEnabled(mode != hoer::Show && mode != hoer::Explore);
    replayButton.setButtonText(mode == hoer::Explore ? rysum::tr("Andere Pfeife (R)") : rysum::tr("Nochmal (R)"));
    repaint();
}

void HoerschuleView::showTab(int t)
{
    tab = juce::jlimit(0, 2, t);
    for (int i = 0; i < 3; ++i)
        tabs[(size_t)i].setToggleState(i == tab, juce::dontSendNotification);
    for (auto &b : modeButtons)
        b.setVisible(tab == 0);
    for (juce::Component *c : std::initializer_list<juce::Component *>{&stimulus, &moving, &startButton, &replayButton, &answerButton})
        c->setVisible(tab == 0);
    code.setVisible(tab == 1);
    onlyMe.setVisible(tab == 2);
    if (tab == 2)
        reloadStats();
    repaint();
}

juce::String HoerschuleView::outputName() const
{
    if (auto *c = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("output")))
        return c->getCurrentChoiceName();
    return {};
}

void HoerschuleView::setOutput(int choice)
{
    if (auto *o = proc.apvts.getParameter("output"))
        o->setValueNotifyingHost(o->convertTo0to1((float)choice));
}

int HoerschuleView::chooseStimulus()
{
    const int sel = stimulus.getSelectedId();
    int kind = sel == 2 ? 0 : sel == 3 ? 1 : sel == 4 ? (trialNo % 3 == 0 ? 2 : trialNo % 3 == 1 ? 0 : 1) : 2;
    if (kind == 2)
    {
        stimKey = proc.randomPlayablePipe(rng);
        if (stimKey < 0)
            kind = 0; // (no samples loaded: noise)
    }
    else if (kind == 1)
        stimKey = 48 + rng.nextInt(25);
    stimKind = kind;
    return kind;
}

void HoerschuleView::start()
{
    running = true;
    session = juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S");
    trialNo = blockTrials = 0;
    recent.clear();
    showStep = 0;
    lastResult.clear();
    message.clear();
    level = mode == hoer::Practice ? 0 : 2;
    startButton.setButtonText("Stop");
    if (mode == hoer::Compare)
    {
        outputBefore = juce::roundToInt(proc.apvts.getRawParameterValue("output")->load());
        compareOrder = {0, RysumProcessor::kTransauralOutput, RysumProcessor::kLearnedOutput};
        for (int i = (int)compareOrder.size() - 1; i > 0; --i)
            std::swap(compareOrder[(size_t)i], compareOrder[(size_t)rng.nextInt(i + 1)]);
        compareBlock = 0;
        setOutput(compareOrder[0]);
        phase = Waiting;
        phaseUntil = nowS() + 1.0;
    }
    else if (mode == hoer::Explore || (mode == hoer::Show && moving.getToggleState()))
    {
        // one sound that goes on: dragged around (Erkunden) or travelling all round (Vorfuehren, bewegt)
        now = mode == hoer::Explore && haveAz ? answer : hoer::Dir{0.0f, 0.0f};
        chooseStimulus();
        proc.hoerProbe(now.az, now.el, stimKind, stimKey, kBaseDb, 3600.0f);
        exploreT = 0.0;
        lastDrag = 0.0;
        phase = Asking;
    }
    else
        nextTrial();
    startTimerHz(60);
    grabKeyboardFocus();
    repaint();
}

void HoerschuleView::stop()
{
    if (!running)
        return;
    running = false;
    phase = Idle;
    pathOn = false;
    stopTimer();
    proc.hoerStop();
    if (outputBefore >= 0)
    {
        setOutput(outputBefore); // (Vergleich: back to the output from before)
        outputBefore = -1;
    }
    startButton.setButtonText("Start");
    reloadStats();
    repaint();
}

void HoerschuleView::nextTrial()
{
    haveAz = haveEl = false;
    answer = {};
    pathOn = moving.getToggleState() && mode != hoer::Show;
    if (mode == hoer::Show)
    {
        static const hoer::Dir tour[]{{0, 0},    {45, 0}, {90, 0},  {135, 0}, {180, 0}, {-135, 0}, {-90, 0},
                                      {-45, 0},  {0, 70}, {0, -45}, {0, 35},  {180, 35}, {90, 35}, {-90, 35}};
        truth = tour[(size_t)(showStep++ % (int)std::size(tour))];
        gainDb = 0.0f;
    }
    else if (pathOn)
    {
        path = hoer::drawPath(level, rng);
        truth = path.to;
        gainDb = hoer::drawRoving(rng);
    }
    else
    {
        truth = hoer::drawDirection(level, rng);
        gainDb = hoer::drawRoving(rng);
    }
    chooseStimulus();
    ++trialNo;
    ++blockTrials;
    play();
    phase = mode == hoer::Show ? Feedback : Asking;
    phaseUntil = nowS() + (stimKind == 2 ? 2.2 : 1.8);
    repaint();
}

void HoerschuleView::play()
{
    proc.hoerStop(); // (the one before, if it still sounds)
    const float secs = pathOn ? (float)path.seconds + 0.15f : (stimKind == 2 ? 1.2f : 0.0f);
    now = pathOn ? path.from : truth;
    proc.hoerProbe(now.az, now.el, stimKind, stimKey, kBaseDb + gainDb, secs);
    soundAt = nowS();
}

void HoerschuleView::submit()
{
    if (!running || phase != Asking || !haveAz || mode == hoer::Explore || mode == hoer::Show)
        return;
    if (!haveEl)
        answer.el = 0.0f;
    hoer::Trial t;
    t.time = juce::Time::getCurrentTime().toISO8601(false).substring(0, 19);
    t.session = session;
    t.mode = mode;
    t.output = outputName();
    t.design = !proc.isLearned() ? juce::String("-")
               : proc.cueParamsNow().design == rysum::CueParams::Datei && proc.getCueDesign() != nullptr &&
                       proc.getCueDesign()->name == hoer::safeName(participant.getText())
                   ? code.logId()
                   : proc.learnedDesignId();
    t.truth = truth;
    t.answer = mode == hoer::Practice ? hoer::snap(level, answer) : answer;
    t.error = hoer::angleBetween(truth, t.answer);
    t.confusion = hoer::frontBackConfusion(truth, t.answer);
    t.reaction = nowS() - soundAt;
    t.position = position.getText().trim();
    t.level = level;
    t.stimulus = stimKind;
    t.gainDb = gainDb;
    t.participant = participant.getText().trim();
    t.moving = pathOn;
    t.start = pathOn ? path.from : truth;
    if (hoer::append(logDir, t))
        ++logged;
    trials.push_back(t);
    answer = t.answer;
    if (mode == hoer::Practice)
    {
        const bool right = hoer::isRight(level, truth, answer);
        recent.push_back(right);
        if ((int)recent.size() > kWindow)
            recent.erase(recent.begin());
        int n = 0;
        for (bool b : recent)
            n += b ? 1 : 0;
        lastResult = (right ? rysum::tr("richtig") : rysum::tr("daneben")) + juce::String::fromUTF8(" \xc2\xb7 ") +
                     juce::String(juce::roundToInt(t.error)) + juce::String::fromUTF8("\xc2\xb0") +
                     (t.confusion ? juce::String::fromUTF8(" \xc2\xb7 ") + rysum::tr("vorn / hinten vertauscht")
                                  : juce::String());
        if ((int)recent.size() >= kWindow)
        {
            const double rate = n / (double)recent.size();
            if (rate >= 0.8 && level < 2)
            {
                ++level;
                recent.clear();
                lastResult << juce::String::fromUTF8(" \xc2\xb7 ") << rysum::tr("n\xc3\xa4" "chste Stufe");
            }
            else if (rate < 0.4 && level > 0)
            {
                --level;
                recent.clear();
                lastResult << juce::String::fromUTF8(" \xc2\xb7 ") << rysum::tr("eine Stufe zur\xc3\xbc" "ck");
            }
        }
        phase = Feedback;
        phaseUntil = nowS() + (pathOn ? 2.2 : 1.6);
    }
    else
    {
        lastResult.clear();
        phase = Pause;
        phaseUntil = nowS() + 0.7;
    }
    repaint();
}

void HoerschuleView::finishBlock()
{
    if (mode == hoer::Compare && compareBlock + 1 < (int)compareOrder.size())
    {
        ++compareBlock;
        blockTrials = 0;
        setOutput(compareOrder[(size_t)compareBlock]);
        phase = Waiting;
        phaseUntil = nowS() + 1.0;
        return;
    }
    message = rysum::tr("fertig");
    stop();
}

void HoerschuleView::timerCallback()
{
    if (!running)
        return;
    const double t = nowS();
    // a travelling sound: where it is now
    if (pathOn && (phase == Asking || phase == Feedback || phase == Pause))
    {
        now = path.at(t - soundAt);
        proc.hoerMove(now.az, now.el);
        repaint(padArea.getUnion(stripArea).expanded(12));
    }
    if (mode == hoer::Explore)
    {
        exploreT += 1.0 / 60.0;
        if (moving.getToggleState() && !dragging && t - lastDrag > 1.5)
        {
            // left alone: it circles slowly, rising and falling
            now.az = std::remainder(now.az + 0.5f, 360.0f);
            now.el = 35.0f * (float)std::sin(exploreT * 0.35);
            proc.hoerMove(now.az, now.el);
            repaint(padArea.getUnion(stripArea).expanded(12));
        }
        return;
    }
    if (mode == hoer::Show && moving.getToggleState())
    {
        // the tour: all round every 12 s, from below to above and back every 24 s
        exploreT += 1.0 / 60.0;
        now.az = std::remainder((float)(exploreT * 30.0), 360.0f);
        now.el = (float)(-30.0 + 90.0 * (0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * exploreT / 24.0)));
        proc.hoerMove(now.az, now.el);
        repaint(padArea.getUnion(stripArea).expanded(12));
        return;
    }
    switch (phase)
    {
    case Waiting:
        // (Vergleich: the new output's decoder must be made first)
        message = rysum::tr("Ausgabe: ") + outputName() + juce::String::fromUTF8(" \xe2\x80\xa6");
        if (t >= phaseUntil && proc.outputReady())
        {
            message = rysum::tr("Block ") + juce::String(compareBlock + 1) + "/" +
                      juce::String((int)compareOrder.size()) + ": " + outputName();
            nextTrial();
        }
        repaint();
        break;
    case Feedback:
    case Pause:
        if (t >= phaseUntil)
        {
            const int limit = mode == hoer::Test ? kTestTrials : mode == hoer::Compare ? kCompareTrials : 0;
            if (limit > 0 && blockTrials >= limit)
                finishBlock();
            else
                nextTrial();
        }
        break;
    default:
        break;
    }
}

void HoerschuleView::reloadStats()
{
    trials = hoer::readAll(logDir);
    stats = hoer::sessions(trials, onlyMe.getToggleState() ? participant.getText().trim() : juce::String());
    repaint();
}

bool HoerschuleView::keyPressed(const juce::KeyPress &k)
{
    if (k == juce::KeyPress::spaceKey || k == juce::KeyPress::returnKey)
    {
        submit();
        return true;
    }
    if (k.getTextCharacter() == 'r' || k.getTextCharacter() == 'R')
    {
        replayButton.triggerClick();
        return true;
    }
    if (k == juce::KeyPress::escapeKey)
    {
        stop();
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// answering, dragging
// ---------------------------------------------------------------------------
juce::Point<float> HoerschuleView::onPad(hoer::Dir d) const
{
    // the top view: the listener in the middle looking up the screen; the horizon on the circle
    const auto c = padArea.toFloat().getCentre();
    const float r = 0.42f * (float)juce::jmin(padArea.getWidth(), padArea.getHeight());
    const float a = juce::degreesToRadians(d.az);
    return {c.x - r * std::sin(a), c.y - r * std::cos(a)};
}

float HoerschuleView::stripY(float el) const
{
    const auto s = stripArea.toFloat().reduced(0.0f, 10.0f);
    return s.getY() + (90.0f - el) / 180.0f * s.getHeight();
}

void HoerschuleView::pick(juce::Point<float> p)
{
    const bool explore = running && mode == hoer::Explore;
    if (!explore && (!running || phase != Asking || mode == hoer::Show))
        return;
    if (padArea.contains(p.toInt()))
    {
        const auto c = padArea.toFloat().getCentre();
        if (p.getDistanceFrom(c) < 6.0f)
            return;
        answer.az = juce::radiansToDegrees(std::atan2(-(p.x - c.x), -(p.y - c.y)));
        haveAz = true;
    }
    else if (stripArea.contains(p.toInt()))
    {
        const auto s = stripArea.toFloat().reduced(0.0f, 10.0f);
        answer.el = juce::jlimit(-90.0f, 90.0f, 90.0f - (p.y - s.getY()) / s.getHeight() * 180.0f);
        haveEl = true;
        if (!haveAz && std::abs(answer.el) > 60.0f)
        {
            answer.az = 0.0f; // (straight up or down: the direction around does not matter)
            haveAz = true;
        }
    }
    else
        return;
    if (explore)
    {
        // Erkunden: the sound goes where it is dragged
        now = {answer.az, haveEl ? answer.el : now.el};
        proc.hoerMove(now.az, now.el);
        dragging = true;
        lastDrag = nowS();
    }
    repaint();
}

void HoerschuleView::mouseDown(const juce::MouseEvent &e)
{
    grabKeyboardFocus();
    pick(e.position);
}

void HoerschuleView::mouseDrag(const juce::MouseEvent &e)
{
    pick(e.position);
}

void HoerschuleView::mouseUp(const juce::MouseEvent &)
{
    dragging = false;
    lastDrag = nowS();
}

void HoerschuleView::mouseDoubleClick(const juce::MouseEvent &e)
{
    pick(e.position);
    submit();
}

// ---------------------------------------------------------------------------
// layout and drawing
// ---------------------------------------------------------------------------
void HoerschuleView::resized()
{
    auto r = getLocalBounds().reduced(28, 18);
    auto top = r.removeFromTop(30);
    back.setBounds(top.removeFromLeft(96));
    r.removeFromTop(16);
    sideArea = r.removeFromRight(380);
    r.removeFromRight(32);
    titleArea = r.removeFromTop(30);
    r.removeFromTop(26); // (the strip's "oben")
    auto left = r;
    stripArea = left.removeFromRight(70).withTrimmedBottom(60);
    left.removeFromRight(16);
    padArea = left.withTrimmedBottom(60);
    infoArea = r.withTop(padArea.getBottom() + 26);

    auto s = sideArea;
    auto row = s.removeFromTop(26);
    participantLabel.setBounds(row.removeFromLeft(52));
    participant.setBounds(row.removeFromLeft(130));
    row.removeFromLeft(10);
    positionLabel.setBounds(row.removeFromLeft(64));
    position.setBounds(row);
    s.removeFromTop(10);
    row = s.removeFromTop(26);
    const int tw = (row.getWidth() - 2 * 4) / 3;
    for (auto &b : tabs)
    {
        b.setBounds(row.removeFromLeft(tw));
        row.removeFromLeft(4);
    }
    s.removeFromTop(14);
    tabArea = s;
    // Training
    auto t = s;
    row = t.removeFromTop(28);
    const int bw = (row.getWidth() - 4 * 3) / 5;
    for (auto &b : modeButtons)
    {
        b.setBounds(row.removeFromLeft(bw));
        row.removeFromLeft(3);
    }
    t.removeFromTop(10);
    row = t.removeFromTop(26);
    stimulus.setBounds(row.removeFromLeft(170));
    row.removeFromLeft(10);
    moving.setBounds(row.removeFromLeft(100));
    t.removeFromTop(10);
    row = t.removeFromTop(30);
    startButton.setBounds(row.removeFromLeft(80));
    row.removeFromLeft(6);
    replayButton.setBounds(row.removeFromLeft(130));
    row.removeFromLeft(6);
    answerButton.setBounds(row);
    t.removeFromTop(16);
    textArea = t;
    // Eigener Code
    code.setBounds(s);
    // Ergebnisse
    onlyMe.setBounds(s.getRight() - 150, s.getBottom() - 24, 150, 24);
}

void HoerschuleView::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.fillAll(col::bg);
    {
        juce::Graphics::ScopedSaveState ss(g);
        g.setOpacity(0.06f);
        drawCover(g, A.wall, getLocalBounds().toFloat(), 0.6f);
    }
    g.setColour(col::ink);
    g.setFont(A.frakturFont(30.0f));
    g.drawText(juce::String::fromUTF8("H\xc3\xb6rschule"), back.getBounds().translated(110, -2).withWidth(400),
               juce::Justification::centredLeft);
    const juce::String designNow = !proc.isLearned() ? juce::String()
                                   : proc.cueParamsNow().design == rysum::CueParams::Datei && proc.getCueDesign() != nullptr &&
                                             proc.getCueDesign()->name == hoer::safeName(participant.getText())
                                       ? code.logId()
                                       : proc.learnedDesignId();
    drawSectionTitle(g, titleArea, "Woher kam der Klang?",
                     outputName() + (designNow.isNotEmpty() ? juce::String::fromUTF8(" \xc2\xb7 ") + designNow
                                                            : juce::String()));

    // ---- the top view
    const auto c = padArea.toFloat().getCentre();
    const float r = 0.42f * (float)juce::jmin(padArea.getWidth(), padArea.getHeight());
    g.setColour(col::panel);
    g.fillEllipse(c.x - r, c.y - r, 2 * r, 2 * r);
    g.setColour(col::border);
    g.drawEllipse(c.x - r, c.y - r, 2 * r, 2 * r, 1.2f);
    for (int a = 0; a < 360; a += 30)
    {
        const auto p = onPad({(float)a, 0.0f});
        g.drawLine(c.x + (p.x - c.x) * 0.94f, c.y + (p.y - c.y) * 0.94f, p.x, p.y, 1.0f);
    }
    g.setFont(A.monoFont(11.0f));
    g.setColour(col::mute);
    auto label = [&](float az, const juce::String &s)
    {
        const auto p = onPad({az, 0.0f});
        const auto q = c + (p - c) * 1.13f;
        g.drawText(s, juce::Rectangle<float>(80, 18).withCentre(q), juce::Justification::centred);
    };
    label(0, rysum::tr("vorn"));
    label(180, rysum::tr("hinten"));
    label(90, rysum::tr("links"));
    label(-90, rysum::tr("rechts"));
    g.setColour(col::dim);
    juce::Path head;
    head.addEllipse(c.x - 9, c.y - 9, 18, 18);
    head.addTriangle(c.x - 5, c.y - 8, c.x + 5, c.y - 8, c.x, c.y - 16);
    g.fillPath(head);
    // ---- the height strip
    const auto sa = stripArea.toFloat();
    g.setColour(col::panel);
    g.fillRoundedRectangle(sa, 4.0f);
    g.setColour(col::border);
    g.drawRoundedRectangle(sa, 4.0f, 1.2f);
    for (int e = -90; e <= 90; e += 30)
    {
        const float y = stripY((float)e);
        g.setColour(e == 0 ? col::mute : col::border);
        g.drawLine(sa.getX() + 4, y, sa.getRight() - 4, y, e == 0 ? 1.4f : 1.0f);
    }
    g.setColour(col::mute);
    g.drawText(rysum::tr("oben"), sa.withHeight(20).translated(0, -22), juce::Justification::centred);
    g.drawText(rysum::tr("unten"), sa.withY(sa.getBottom() + 2).withHeight(20), juce::Justification::centred);
    // ---- the level's directions
    if (mode != hoer::Explore)
        for (const auto &d : hoer::candidates(level))
        {
            g.setColour(col::faint);
            if (std::abs(d.el) < 1.0f)
                g.drawEllipse(juce::Rectangle<float>(14, 14).withCentre(onPad(d)), 1.2f);
            else
                g.drawLine(sa.getX() + 10, stripY(d.el), sa.getRight() - 10, stripY(d.el), 2.0f);
        }
    // ---- the way a travelling sound took (shown with the answer)
    auto mark = [&](hoer::Dir d, juce::Colour colr, bool filled, bool az, bool el)
    {
        g.setColour(colr);
        if (az)
        {
            const auto p = onPad(d);
            const auto rr = juce::Rectangle<float>(16, 16).withCentre(p);
            filled ? g.fillEllipse(rr) : g.drawEllipse(rr, 2.0f);
            g.drawLine(c.x, c.y, p.x, p.y, 0.8f);
        }
        if (el)
        {
            const float y = stripY(d.el);
            const auto rr = juce::Rectangle<float>(sa.getWidth() - 14, 8).withCentre({sa.getCentreX(), y});
            filled ? g.fillRect(rr) : g.drawRect(rr, 2.0f);
        }
    };
    const bool showTruth = running && (phase == Feedback || mode == hoer::Show || mode == hoer::Explore);
    if (pathOn && running && phase == Feedback)
    {
        juce::Path way;
        for (int i = 0; i <= 40; ++i)
        {
            const auto d = path.at(path.seconds * i / 40.0);
            const auto p = onPad(d);
            const float k = (float)juce::jlimit(0.3, 1.0, std::cos(juce::degreesToRadians((double)d.el)));
            const auto q = c + (p - c) * k; // (higher = nearer the middle, as seen from above)
            i == 0 ? way.startNewSubPath(q) : way.lineTo(q);
        }
        g.setColour(col::rubric.withAlpha(0.7f));
        g.strokePath(way, juce::PathStrokeType(1.6f));
        mark(path.from, col::rubric.withAlpha(0.6f), false, true, true);
    }
    if (showTruth)
        mark(mode == hoer::Show || mode == hoer::Explore ? (moving.getToggleState() || mode == hoer::Explore ? now : truth)
                                                         : truth,
             col::rubric, true, true, true);
    if (running && mode != hoer::Show && mode != hoer::Explore)
        mark(answer, col::ink, false, haveAz, haveEl);

    // ---- what is going on
    g.setFont(A.sansFont(14.0f));
    g.setColour(col::ink);
    juce::String line;
    if (!running)
        line = message.isNotEmpty() ? message
                                    : rysum::tr("Start dr\xc3\xbc" "cken, h\xc3\xb6ren, klicken: oben wohin, rechts wie hoch, dann Leertaste.");
    else if (mode == hoer::Show)
        line = rysum::tr("Vorf\xc3\xbchren: die rote Marke zeigt, woher es klingt");
    else if (mode == hoer::Explore)
        line = rysum::tr("Erkunden: ziehe den Klang auf dem Kreis und dem Streifen herum");
    else if (phase == Waiting)
        line = message;
    else
    {
        line = juce::String(rysum::tr(modeName(mode))) + juce::String::fromUTF8(" \xc2\xb7 ") + rysum::tr("Probe ") +
               juce::String(blockTrials);
        if (mode == hoer::Practice)
            line << juce::String::fromUTF8(" \xc2\xb7 ") << rysum::tr("Stufe ") << (level + 1) << "/3";
        if (pathOn)
            line << juce::String::fromUTF8(" \xc2\xb7 ") << rysum::tr("wo kam er an?");
        if (mode == hoer::Compare)
            line << juce::String::fromUTF8(" \xc2\xb7 ") << message;
        if (lastResult.isNotEmpty() && phase == Feedback)
            line << "\n" << lastResult;
    }
    g.drawFittedText(line, infoArea.withRight(stripArea.getRight()), juce::Justification::topLeft, 3);

    // ---- the side
    if (tab == 0)
    {
        g.setFont(A.sansFont(11.5f));
        g.setColour(col::mute);
        g.drawFittedText(
            rysum::tr("Die Richtungen des Gelernten Raums stecken in Klangfarbe und Pegel, nicht in Laufzeiten \xe2\x80\x93 "
                      "man kann sie lernen wie ein ver\xc3\xa4ndertes Ohr (Hofman et al. 1998). Am leichtesten mit den "
                      "Pfeifen der Orgel und wandernden Kl\xc3\xa4ngen: erst Erkunden, dann \xc3\x9c" "ben. Ein paar "
                      "Minuten am Tag \xc3\xbc" "ber einige Tage. Protokoll: Dokumente/Rysum/H\xc3\xb6rschule."),
            textArea.withHeight(110), juce::Justification::topLeft, 7);
    }
    else if (tab == 2)
        paintResults(g, tabArea);
}

void HoerschuleView::paintResults(juce::Graphics &g, juce::Rectangle<int> area)
{
    auto &A = Assets::get();
    const juce::String who = participant.getText().trim();
    drawSectionTitle(g, area.removeFromTop(30), "Fortschritt",
                     onlyMe.getToggleState() && who.isNotEmpty() ? who : rysum::tr("alle"));
    auto ch = area.removeFromTop(200).toFloat();
    auto plot = ch.withTrimmedLeft(34).withTrimmedBottom(20).withTrimmedTop(6);
    g.setColour(col::border);
    g.drawRect(plot, 1.0f);
    g.setFont(A.monoFont(10.0f));
    for (int deg : {0, 30, 60, 90})
    {
        const float y = plot.getBottom() - deg / 100.0f * plot.getHeight();
        g.setColour(col::line);
        g.drawHorizontalLine((int)y, plot.getX(), plot.getRight());
        g.setColour(col::faint);
        g.drawText(juce::String(deg) + juce::String::fromUTF8("\xc2\xb0"),
                   juce::Rectangle<float>(plot.getX() - 34, y - 8, 30, 16), juce::Justification::centredRight);
    }
    auto colourOf = [](const juce::String &o)
    {
        return o.startsWith("Gelernter") ? col::rubric : o.startsWith("Transaural") ? col::ink
                                                     : o.startsWith("Stereo")       ? col::faint
                                                                                    : col::mute;
    };
    const int shown = juce::jmin(30, (int)stats.size());
    if (shown == 0)
    {
        g.setColour(col::faint);
        g.drawText(rysum::tr("noch keine Sitzung"), plot, juce::Justification::centred);
    }
    else
    {
        const int first = (int)stats.size() - shown;
        for (int i = 0; i < shown; ++i)
        {
            const auto &st = stats[(size_t)(first + i)];
            const float x = plot.getX() + (i + 0.5f) / (float)shown * plot.getWidth();
            const float y = plot.getBottom() - (float)juce::jmin(100.0, st.meanError) / 100.0f * plot.getHeight();
            g.setColour(colourOf(st.output));
            g.fillEllipse(juce::Rectangle<float>(7, 7).withCentre({x, y}));
            for (int j = i - 1; j >= 0; --j)
                if (stats[(size_t)(first + j)].output == st.output)
                {
                    const auto &pv = stats[(size_t)(first + j)];
                    g.drawLine(plot.getX() + (j + 0.5f) / (float)shown * plot.getWidth(),
                               plot.getBottom() - (float)juce::jmin(100.0, pv.meanError) / 100.0f * plot.getHeight(), x,
                               y, 1.0f);
                    break;
                }
        }
    }
    auto legend = ch.withTop(plot.getBottom() + 4);
    for (auto [name, colr] : {std::pair<const char *, juce::Colour>{"Gelernter Raum", col::rubric},
                              {"Transaural", col::ink},
                              {"Stereo", col::faint}})
    {
        g.setColour(colr);
        g.fillEllipse(juce::Rectangle<float>(7, 7).withCentre({legend.getX() + 40, legend.getCentreY()}));
        g.drawText(rysum::tr(name), legend.withTrimmedLeft(48).withWidth(100), juce::Justification::centredLeft);
        legend.removeFromLeft(110);
    }
    // ---- the table: by person, code and output (tests apart from practice), the newest first
    area.removeFromTop(10);
    drawSectionTitle(g, area.removeFromTop(30), "Nach Person und Code", rysum::tr("Fehler \xc2\xb7 vorn/hinten \xc2\xb7 Anzahl"));
    auto sum = hoer::summarise(trials);
    if (onlyMe.getToggleState() && who.isNotEmpty())
        sum.erase(std::remove_if(sum.begin(), sum.end(), [&](const hoer::Summary &s) { return !s.participant.equalsIgnoreCase(who); }),
                  sum.end());
    std::reverse(sum.begin(), sum.end());
    g.setFont(A.monoFont(10.0f));
    for (const auto &s : sum)
    {
        if (area.getHeight() < 16)
            break;
        auto line = area.removeFromTop(16);
        g.setColour(colourOf(s.output));
        const juce::String out = s.output.startsWith("Gelernter") ? juce::String("GR") : s.output.startsWith("Transaural") ? juce::String("TR") : s.output.substring(0, 6);
        g.drawText((s.participant.isEmpty() ? juce::String("?") : s.participant).substring(0, 10), line.removeFromLeft(70),
                   juce::Justification::centredLeft);
        g.drawText(out + (s.practice ? juce::String::fromUTF8(" \xc3\xbc") : juce::String(" t")), line.removeFromLeft(36),
                   juce::Justification::centredLeft);
        g.drawText(s.design.substring(0, 30), line.removeFromLeft(160), juce::Justification::centredLeft);
        g.drawText(juce::String(juce::roundToInt(s.meanError)) + juce::String::fromUTF8("\xc2\xb0"), line.removeFromLeft(32),
                   juce::Justification::centredRight);
        g.drawText(juce::String(juce::roundToInt(100.0 * s.confusions / juce::jmax(1, s.n))) + " %", line.removeFromLeft(44),
                   juce::Justification::centredRight);
        g.drawText(juce::String(s.n), line, juce::Justification::centredRight);
    }
}
} // namespace rysum::ui
