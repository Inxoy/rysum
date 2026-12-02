#include "HexView.h"
#include "HoerschuleView.h" // (the value bars' look)

namespace rysum::ui
{
namespace
{
void bar(juce::Slider &s, double lo, double hi, double step)
{
    s.setLookAndFeel(&CueCodeEditor::barLook());
    s.setSliderStyle(juce::Slider::LinearBar);
    s.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 0, 0);
    s.setRange(lo, hi, step);
    s.setColour(juce::Slider::trackColourId, col::track);
    s.setColour(juce::Slider::textBoxTextColourId, col::ink);
    s.setColour(juce::Slider::textBoxOutlineColourId, col::border);
}

bool sameNotes(const RysumProcessor::HexNotes &a, const RysumProcessor::HexNotes &b)
{
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].hz != b[i].hz || a[i].degree != b[i].degree || a[i].colour != b[i].colour)
            return false;
    return true;
}

juce::Colour toColour(hex::Rgb c)
{
    return juce::Colour(c.argb());
}

const char *const kRowNames[]{"rechts", "rechts unten", "Mitte", "Gr\xc3\xb6\xc3\x9f" "e",
                              "Drehung"};
} // namespace

HexView::HexView(RysumProcessor &p) : proc(p)
{
    back.onClick = [this]
    {
        releaseAll();
        if (onBack)
            onBack();
    };
    addAndMakeVisible(back);

    // the tuning (the same list as on the Klang page)
    auto &tuningParam = *static_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("temperament"));
    auto addTuning = [&](int index) { temperament.addItem(tuningParam.choices[index], index + 1); };
    for (const int index : {0, 5, 7, 8, 9, kQuarterCommaMeantone, kThirdCommaMeantone, kTwoSeventhsCommaMeantone,
                            kFifthCommaMeantone, 1, 2, 3, 4, 6})
        addTuning(index);
    for (int index = 10; index < kQuarterCommaMeantone; ++index)
    {
        if (index == 17)
            addTuning(kJustBohlenPierce);
        addTuning(index);
    }
    temperamentAtt = std::make_unique<juce::ParameterAttachment>(
        tuningParam,
        [this](float value) { temperament.setSelectedId(juce::roundToInt(value) + 1, juce::dontSendNotification); });
    temperament.onChange = [this]
    {
        if (const int id = temperament.getSelectedId(); id > 0)
            temperamentAtt->setValueAsCompleteGesture(static_cast<float>(id - 1));
    };
    temperamentAtt->sendInitialUpdate();
    temperament.setTooltip(rysum::tr("Die Stimmung der Orgel (wie auf der Seite Klang). Jedes Sechseck spielt "
                                     "eine MIDI-Note und klingt genau so, wie die Stimmung diese Note stimmt."));
    addAndMakeVisible(temperament);
    presets.setTooltip(rysum::tr("Stimmungen aus Marc Sabats Hexatone (PLAINSOUND), die Rysum nicht schon hat: "
                                 "geladen als Scala-Skala, mit Hexatones Anordnung, Farben und Notennamen (HEJI)"));
    presets.onClick = [this] { showPresetMenu(); };
    addAndMakeVisible(presets);
    colourBase.addItem(rysum::tr("Farbgrundton: Stufe 0"), 1);
    {
        const char *pcs[]{"C", "C#", "D", "Eb", "E", "F", "F#", "G", "G#", "A", "Bb", "B"};
        for (int i = 0; i < 12; ++i)
            colourBase.addItem(rysum::tr("Farbgrundton: ") + pcs[i], i + 2);
    }
    colourBase.setTooltip(rysum::tr("Von welchem Ton aus die Farben gezeichnet werden: wie die wei\xc3\x9f" "en und "
                                    "schwarzen Tasten ab diesem Ton, der Ton selbst rosa. Stufe 0: von C aus, "
                                    "Stufe 0 der Stimmung rosa. (Eigene Farben je Stufe gehen vor.)"));
    colourBase.onChange = [this]
    {
        if (updating)
            return;
        proc.hexSettings.colourBase = colourBase.getSelectedId() - 2;
        settingsChanged();
    };
    addAndMakeVisible(colourBase);

    bar(rSlider, -60, 60, 1);
    bar(drSlider, -60, 60, 1);
    bar(rootSlider, 0, 127, 1);
    bar(sizeSlider, 14, 64, 1);
    bar(rotSlider, -180, 180, 0.1);
    rootSlider.textFromValueFunction = [](double v)
    { return rysum::helmholtzName(juce::roundToInt(v)) + "  (MIDI " + juce::String(juce::roundToInt(v)) + ")"; };
    rootSlider.valueFromTextFunction = [](const juce::String &t) { return (double)t.retainCharacters("0123456789").getIntValue(); };
    rSlider.textFromValueFunction = [](double v) { return juce::String(juce::roundToInt(v)) + rysum::tr(" Stufen"); };
    drSlider.textFromValueFunction = rSlider.textFromValueFunction;
    sizeSlider.textFromValueFunction = [](double v) { return juce::String(juce::roundToInt(v)) + " px"; };
    rotSlider.textFromValueFunction = [](double v) { return juce::String(v, 1) + juce::String::fromUTF8("\xc2\xb0"); };
    rSlider.setTooltip(rysum::tr("Wie viele Stufen der Stimmung ein Schritt nach rechts weiter ist (Hexatone: "
                                 "Right-Facing Steps)."));
    drSlider.setTooltip(rysum::tr("Wie viele Stufen ein Schritt nach rechts unten weiter ist (Hexatone: "
                                  "Right-Downward Steps). Nach rechts oben: rechts minus rechts unten."));
    rootSlider.setTooltip(rysum::tr("Die MIDI-Note des Sechsecks in der Mitte (auf der Lumatone: Taste 26 von "
                                    "Block 3; auf dem LinnStrument: Spalte 9, vierte Reihe von unten)."));
    sizeSlider.setTooltip(rysum::tr("Gr\xc3\xb6\xc3\x9f" "e der Sechsecke auf dem Bildschirm"));
    rotSlider.setTooltip(rysum::tr("Drehung des Gitters auf dem Bildschirm (-16,1\xc2\xb0 = wie die Reihen der Lumatone)"));
    auto onSlider = [this](juce::Slider &s, std::function<void(double)> apply)
    {
        s.onValueChange = [this, &s, apply]
        {
            if (updating)
                return;
            apply(s.getValue());
            settingsChanged();
        };
        addAndMakeVisible(s);
    };
    onSlider(rSlider, [this](double v) { proc.hexSettings.rSteps = juce::roundToInt(v) == 0 ? 1 : juce::roundToInt(v); });
    onSlider(drSlider, [this](double v) { proc.hexSettings.drSteps = juce::roundToInt(v) == 0 ? 1 : juce::roundToInt(v); });
    onSlider(rootSlider, [this](double v) { proc.hexSettings.root = juce::roundToInt(v); });
    onSlider(sizeSlider, [this](double v) { proc.hexSettings.size = v; });
    onSlider(rotSlider, [this](double v) { proc.hexSettings.rotation = v; });
    standard.setTooltip(rysum::tr("Die Anordnung, die zur Stimmung passt: ein Ganzton (9:8) nach rechts, ein "
                                  "diatonischer Halbton (16:15) nach rechts unten, die Mitte auf ihrem Grundton"));
    standard.onClick = [this]
    {
        auto &s = proc.hexSettings;
        s.rSteps = s.drSteps = 0;
        s.root = -1;
        s.size = 30.0;
        s.rotation = hex::kLumatoneTilt;
        settingsChanged();
    };
    addAndMakeVisible(standard);

    labels.addItem(rysum::tr("Beschriftung: Notenname"), 1);
    labels.addItem(rysum::tr("Beschriftung: Stufe"), 2);
    labels.addItem(rysum::tr("Beschriftung: Cent"), 3);
    labels.addItem(rysum::tr("Beschriftung: Hz"), 4);
    labels.addItem(rysum::tr("Beschriftung: keine"), 5);
    labels.onChange = [this]
    {
        if (updating)
            return;
        proc.hexSettings.labels = labels.getSelectedId() - 1;
        repaint();
    };
    addAndMakeVisible(labels);

    autoColours.setTooltip(rysum::tr("Die Farben wieder aus der Tonh\xc3\xb6he: helle Tasten, dunkle Tasten, "
                                     "gr\xc3\xbcnlich \xc3\xbc" "ber und violett unter dem Ton der zw\xc3\xb6"
                                     "lfstufigen Skala, die Stufe 0 rosa"));
    autoColours.onClick = [this]
    {
        proc.hexSettings.colourPeriod = 0;
        proc.hexSettings.colours.clear();
        settingsChanged();
    };
    addAndMakeVisible(autoColours);

    device.addItem(rysum::tr("Controller: am Namen erkennen"), 1);
    device.addItem(rysum::tr("Controller: keiner"), 2);
    device.addItem("Lumatone", 3);
    device.addItem("LinnStrument 128", 4);
    device.addItem("LinnStrument 200", 5);
    device.onChange = [this]
    {
        if (updating)
            return;
        proc.hexSettings.device = device.getSelectedId() - 1;
        proc.hexLink().settingsChanged();
        repaint();
    };
    addAndMakeVisible(device);
    port.setTooltip(rysum::tr("Der MIDI-Ausgang, an dem der Controller h\xc3\xa4ngt (Automatisch: der erste, "
                              "dessen Name Lumatone oder LinnStrument enth\xc3\xa4lt)"));
    port.onChange = [this]
    {
        if (updating)
            return;
        const int id = port.getSelectedId();
        proc.hexSettings.port = id > 1 ? port.getItemText(port.getSelectedItemIndex()) : juce::String();
        proc.hexLink().settingsChanged();
        repaint();
    };
    addAndMakeVisible(port);
    sendButton.setTooltip(rysum::tr("Belegung und Farben jetzt an den Controller senden (Lumatone: 280 Tasten, "
                                    "etwa 10 bis 40 Sekunden)"));
    sendButton.onClick = [this]
    {
        proc.hexLink().sendNow();
        repaint();
    };
    addAndMakeVisible(sendButton);
    autoSend.setClickingTogglesState(true);
    autoSend.setTooltip(rysum::tr("\xc3\x84ndert sich die Anordnung oder die Stimmung, bekommt der Controller "
                                  "die ge\xc3\xa4nderten Tasten von selbst"));
    autoSend.onClick = [this] { proc.hexSettings.autoSend = autoSend.getToggleState(); };
    addAndMakeVisible(autoSend);
    linnGlide.setClickingTogglesState(true);
    linnGlide.setTooltip(rysum::tr("LinnStrument: an = ein Ton gleitet mit dem Finger (zwischen zwei Sechsecken dazwischen) "
                                   "und l\xc3\xa4uft ohne neuen Anschlag in die n\xc3\xa4" "chste Zelle; aus = jede Zelle "
                                   "ein neuer Ton, die Fingerbewegung bleibt unbeachtet."));
    linnGlide.onClick = [this]
    {
        proc.hexSettings.linnGlide = linnGlide.getToggleState();
        proc.hexLinnGlide.store(proc.hexSettings.linnGlide);
    };
    addAndMakeVisible(linnGlide);
    linnSnap.setClickingTogglesState(true);
    linnSnap.setTooltip(rysum::tr("LinnStrument: das Gleiten in den Stufen der Stimmung \xe2\x80\x93 ein Glissando, das "
                                  "jeden Ton der Stimmung genau trifft (31-EDO: 38,7 ct je Stufe, Scala- und "
                                  "Hexatone-Stimmungen in ihren eigenen Stufen), als ein gehaltener Ton ohne neuen "
                                  "Anschlag. Aus: stufenlos."));
    linnSnap.onClick = [this]
    {
        proc.hexSettings.linnSnap = linnSnap.getToggleState();
        proc.hexLinnSnap.store(proc.hexSettings.linnSnap);
    };
    addAndMakeVisible(linnSnap);

    fillPorts();
    refresh(true);
    startTimerHz(30);
}

HexView::~HexView()
{
    stopTimer();
    releaseAll();
    for (auto *s : {&rSlider, &drSlider, &rootSlider, &sizeSlider, &rotSlider})
        s->setLookAndFeel(nullptr);
}

void HexView::visibilityChanged()
{
    if (!isShowing())
    {
        releaseAll();
        return;
    }
    proc.hexLink(); // (the controller link starts with the page's first showing)
    fillPorts();
    refresh(true);
}

void HexView::fillPorts()
{
    const auto names = HexLink::outputNames();
    if (names == portsShown && port.getNumItems() > 0)
        return;
    portsShown = names;
    const juce::ScopedValueSetter<bool> u(updating, true);
    port.clear(juce::dontSendNotification);
    port.addItem(rysum::tr("MIDI-Ausgang: automatisch"), 1);
    int id = 2, sel = 1;
    for (const auto &n : names)
    {
        if (n == proc.hexSettings.port)
            sel = id;
        port.addItem(n, id++);
    }
    if (proc.hexSettings.port.isNotEmpty() && sel == 1)
    {
        port.addItem(proc.hexSettings.port, id); // (chosen before, not there now)
        sel = id;
    }
    port.setSelectedId(sel, juce::dontSendNotification);
}

void HexView::settingsChanged()
{
    refresh(true);
    // (the controller follows by itself with "nachsenden": HexLink compares every 250 ms)
}

void HexView::refresh(bool force)
{
    const auto sc = proc.hexScale();
    const auto ns = proc.hexNotes();
    const auto l = proc.hexLayout();
    const bool changed = force || !sameNotes(ns, notes) || sc.period != scale.period || l.rSteps != layout.rSteps ||
                         l.drSteps != layout.drSteps || l.root != layout.root;
    notes = ns;
    scale = sc;
    layout = l;
    if (!changed)
        return;
    const juce::ScopedValueSetter<bool> u(updating, true);
    const auto &s = proc.hexSettings;
    rSlider.setValue(layout.rSteps, juce::dontSendNotification);
    drSlider.setValue(layout.drSteps, juce::dontSendNotification);
    rootSlider.setValue(layout.root, juce::dontSendNotification);
    sizeSlider.setValue(s.size, juce::dontSendNotification);
    rotSlider.setValue(s.rotation, juce::dontSendNotification);
    labels.setSelectedId(s.labels + 1, juce::dontSendNotification);
    device.setSelectedId(s.device + 1, juce::dontSendNotification);
    autoSend.setToggleState(s.autoSend, juce::dontSendNotification);
    linnGlide.setToggleState(s.linnGlide, juce::dontSendNotification);
    linnSnap.setToggleState(s.linnSnap, juce::dontSendNotification);
    colourBase.setSelectedId(s.colourBase + 2, juce::dontSendNotification);
    {
        // the Hexatone tuning in use: its description on the button
        juce::String tip = rysum::tr("Stimmungen aus Marc Sabats Hexatone (PLAINSOUND), die Rysum nicht schon hat: "
                                     "geladen als Scala-Skala, mit Hexatones Anordnung, Farben und Notennamen (HEJI)");
        if (proc.hexPresetActive())
            for (const auto &pr : hex::allPresets())
                if (pr.name == s.presetName)
                    tip = pr.name + "\n" + pr.description;
        presets.setTooltip(tip);
    }
    resized(); // (the swatches depend on the period)
    repaint();
}

void HexView::timerCallback()
{
    if (!isShowing())
        return;
    ++ticks;
    // notes held (from here, from MIDI, from the computer keyboard) light up
    bool any = false;
    for (int n = 0; n < 128; ++n)
    {
        const bool on = proc.keyboardState.isNoteOnForChannels(0xffff, n);
        any = any || on != lit[(size_t)n];
        lit[(size_t)n] = on;
    }
    if (any)
        repaint(canvas);
    if (ticks % 8 == 0)
        refresh(false);
    if (ticks % 15 == 0)
    {
        const auto st = proc.hexLink().status();
        if (st != statusShown)
        {
            statusShown = st;
            repaint(statusArea);
        }
    }
    if (ticks % 60 == 0)
        fillPorts();
}

juce::Point<float> HexView::hexCentre(int x, int y) const
{
    const auto p = hex::rotate(hex::hexToPlane(x, y, proc.hexSettings.size), proc.hexSettings.rotation);
    const auto c = canvas.toFloat().getCentre();
    return {c.x + (float)p.x, c.y + (float)p.y};
}

std::array<int, 2> HexView::hexAt(juce::Point<float> p) const
{
    const auto c = canvas.toFloat().getCentre();
    const auto q = hex::rotate({(double)(p.x - c.x), (double)(p.y - c.y)}, -proc.hexSettings.rotation);
    return hex::planeToHex(q, proc.hexSettings.size);
}

void HexView::press(int source, juce::Point<float> p)
{
    if (!canvas.contains(p.toInt()))
        return;
    const auto h = hexAt(p);
    auto it = touches.find(source);
    if (it != touches.end() && it->second.x == h[0] && it->second.y == h[1])
        return; // (still on the same hex)
    release(source);
    const int note = hex::noteAt(layout, h[0], h[1]);
    Touch t;
    t.x = h[0];
    t.y = h[1];
    if (note >= 0 && note < 128 && notes[(size_t)note].hz > 0.0)
    {
        // a second finger on the same note: its own channel, so letting one go does not stop the other
        int ch = 1;
        for (bool clash = true; clash && ch < 16;)
        {
            clash = false;
            for (const auto &o : touches)
                if (o.second.note == note && o.second.channel == ch)
                {
                    clash = true;
                    ++ch;
                    break;
                }
        }
        t.note = note;
        t.channel = ch;
        proc.keyboardState.noteOn(ch, note, 100.0f / 127.0f);
    }
    touches[source] = t;
    repaint(canvas);
}

void HexView::release(int source)
{
    auto it = touches.find(source);
    if (it == touches.end())
        return;
    if (it->second.note >= 0)
        proc.keyboardState.noteOff(it->second.channel, it->second.note, 0.0f);
    touches.erase(it);
}

void HexView::releaseAll()
{
    while (!touches.empty())
        release(touches.begin()->first);
}

void HexView::mouseDown(const juce::MouseEvent &e)
{
    for (const auto &sw : swatches)
        if (sw.second.contains(e.getPosition()))
        {
            editColour(sw.first, sw.second);
            return;
        }
    press(e.source.getIndex(), e.position);
}

void HexView::mouseDrag(const juce::MouseEvent &e)
{
    if (touches.count(e.source.getIndex()) == 0)
        return;
    if (canvas.contains(e.getPosition()))
        press(e.source.getIndex(), e.position); // (a glissando over the hexes)
    else
    {
        release(e.source.getIndex());
        repaint(canvas);
    }
}

void HexView::mouseUp(const juce::MouseEvent &e)
{
    release(e.source.getIndex());
    repaint(canvas);
}

void HexView::editColour(int degree, juce::Rectangle<int> where)
{
    auto &s = proc.hexSettings;
    if (scale.period <= 0)
        return;
    if (s.colourPeriod != scale.period || (int)s.colours.size() != scale.period)
    {
        // start from the colours shown now (each degree's note nearest degree 0)
        s.colours.assign((size_t)scale.period, hex::kWhiteKey);
        for (int d = 0; d < scale.period; ++d)
        {
            int best = -1;
            for (int n = 0; n < 128; ++n)
                if (notes[(size_t)n].degree == d && (best < 0 || std::abs(n - scale.degreeRef) < std::abs(best - scale.degreeRef)))
                    best = n;
            if (best >= 0)
                s.colours[(size_t)d] = notes[(size_t)best].colour.argb() & 0xffffffu;
        }
        s.colourPeriod = scale.period;
    }
    struct Picker : juce::ColourSelector, juce::ChangeListener
    {
        std::function<void(juce::Colour)> onPick;
        Picker()
            : juce::ColourSelector(juce::ColourSelector::showColourAtTop | juce::ColourSelector::showSliders |
                                   juce::ColourSelector::showColourspace)
        {
            addChangeListener(this);
            setSize(280, 300);
        }
        void changeListenerCallback(juce::ChangeBroadcaster *) override
        {
            if (onPick)
                onPick(getCurrentColour());
        }
    };
    auto picker = std::make_unique<Picker>();
    picker->setCurrentColour(juce::Colour(0xff000000u | s.colours[(size_t)degree]), juce::dontSendNotification);
    juce::Component::SafePointer<HexView> safe(this);
    const int period = scale.period;
    picker->onPick = [safe, degree, period](juce::Colour c)
    {
        if (safe == nullptr)
            return;
        auto &st = safe->proc.hexSettings;
        if (st.colourPeriod != period || degree >= (int)st.colours.size())
            return;
        st.colours[(size_t)degree] = c.getARGB() & 0xffffffu;
        safe->settingsChanged();
    };
    juce::CallOutBox::launchAsynchronously(std::move(picker), localAreaToGlobal(where), nullptr);
}

bool HexView::linnLook() const
{
    const int d = proc.hexSettings.device;
    const auto *link = proc.hexLinkIfAny();
    const auto dev = link != nullptr ? link->device() : hex::Device::none;
    return d == 3 || d == 4 || (d == 0 && (dev == hex::Device::linn128 || dev == hex::Device::linn200));
}

hex::Rgb HexView::shown(const RysumProcessor::HexNote &n) const
{
    // with a LinnStrument: the colour its LED takes (the tonic red), so the screen shows what the device can
    if (!linnLook())
        return n.colour;
    return hex::linnLedRgb(n.hz <= 0.0 ? (int)hex::linnOff : n.tonic ? (int)hex::linnRed : hex::linnPalette(n.colour));
}

void HexView::drawLabel(juce::Graphics &g, const juce::String &text, juce::Rectangle<float> r, float h)
{
    auto &A = Assets::get();
    auto music = [](juce::juce_wchar c) { return (c >= 0xE000 && c <= 0xF8FF) || (c >= 0x266D && c <= 0x266F); };
    // runs of text and of music symbols, measured, then set side by side around the centre
    struct Run
    {
        juce::String s;
        bool m;
        float w;
    };
    std::vector<Run> runs;
    for (auto p = text.getCharPointer(); !p.isEmpty();)
    {
        const bool m = music(*p);
        juce::String run;
        while (!p.isEmpty() && music(*p) == m)
            run += juce::String::charToString(p.getAndAdvance());
        runs.push_back({run, m, 0.0f});
    }
    const auto textFont = A.monoFont(h), musicFont = A.hejiFont(h * 1.7f);
    float total = 0.0f;
    for (auto &run : runs)
    {
        run.w = juce::GlyphArrangement::getStringWidth(run.m ? musicFont : textFont, run.s);
        total += run.w;
    }
    // (too wide: everything smaller)
    const float k = total > r.getWidth() * 0.86f ? r.getWidth() * 0.86f / total : 1.0f;
    float x = r.getCentreX() - 0.5f * total * k;
    for (const auto &run : runs)
    {
        g.setFont(run.m ? A.hejiFont(h * 1.7f * k) : A.monoFont(h * k));
        g.drawText(run.s, juce::Rectangle<float>(x, r.getY(), run.w * k + 2.0f, r.getHeight()),
                   juce::Justification::centredLeft, false);
        x += run.w * k;
    }
}

void HexView::showPresetMenu()
{
    // Hexatone's categories, each a submenu
    juce::PopupMenu menu;
    juce::StringArray cats;
    const auto &lib = hex::libraryPresets();
    for (const auto *p : lib)
        cats.addIfNotAlreadyThere(p->category);
    menu.addSectionHeader(rysum::tr("Stimmungen aus Hexatone (Marc Sabat, PLAINSOUND)"));
    for (const auto &c : cats)
    {
        juce::PopupMenu sub;
        for (size_t i = 0; i < lib.size(); ++i)
            if (lib[i]->category == c)
                sub.addItem((int)i + 1, lib[i]->name, true, proc.hexPresetActive() && proc.hexSettings.presetName == lib[i]->name);
        menu.addSubMenu(c, sub);
    }
    juce::Component::SafePointer<HexView> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presets),
                       [safe](int r)
                       {
                           if (safe == nullptr || r <= 0)
                               return;
                           const auto &l = hex::libraryPresets();
                           if (r - 1 < (int)l.size() && safe->proc.loadHexPreset(*l[(size_t)(r - 1)]))
                               safe->settingsChanged();
                       });
}

void HexView::resized()
{
    auto r = getLocalBounds().reduced(28, 18);
    auto side = r.removeFromRight(360);
    r.removeFromRight(28);
    auto top = r.removeFromTop(30);
    back.setBounds(top.removeFromLeft(96));
    titleArea = top.withTrimmedLeft(14);
    r.removeFromTop(10);
    infoArea = r.removeFromBottom(20);
    canvas = r;

    auto s = side;
    layoutArea = s.removeFromTop(30);
    {
        auto row = s.removeFromTop(28).withTrimmedTop(2);
        presets.setBounds(row.removeFromRight(96));
        row.removeFromRight(6);
        temperament.setBounds(row);
    }
    s.removeFromTop(12);
    auto layoutTitle = s.removeFromTop(30);
    juce::ignoreUnused(layoutTitle);
    juce::Slider *rows[]{&rSlider, &drSlider, &rootSlider, &sizeSlider, &rotSlider};
    for (int i = 0; i < 5; ++i)
    {
        auto row = s.removeFromTop(26);
        rowLabels[(size_t)i] = row.removeFromLeft(96);
        rows[i]->setBounds(row);
        s.removeFromTop(3);
    }
    auto row = s.removeFromTop(26);
    standard.setBounds(row.removeFromLeft(96));
    row.removeFromLeft(6);
    labels.setBounds(row);
    s.removeFromTop(12);
    colourTitle = s.removeFromTop(30);
    swatchArea = s.removeFromTop(52);
    swatches.clear();
    if (scale.period > 0)
    {
        const int perRow = scale.period <= 16 ? scale.period : (scale.period + 1) / 2;
        const int rowsN = scale.period <= 16 ? 1 : 2;
        const int w = juce::jmax(5, juce::jmin(24, swatchArea.getWidth() / juce::jmax(1, perRow)));
        const int h = rowsN == 1 ? 26 : 22;
        for (int d = 0; d < scale.period; ++d)
            swatches.push_back({d, juce::Rectangle<int>(swatchArea.getX() + (d % perRow) * w,
                                                        swatchArea.getY() + (d / perRow) * (h + 4), w - 2, h)});
    }
    {
        auto row = s.removeFromTop(26);
        autoColours.setBounds(row.removeFromLeft(150));
        row.removeFromLeft(6);
        colourBase.setBounds(row);
    }
    s.removeFromTop(12);
    ctlTitle = s.removeFromTop(30);
    row = s.removeFromTop(26);
    device.setBounds(row.removeFromLeft(176));
    row.removeFromLeft(6);
    port.setBounds(row);
    s.removeFromTop(6);
    row = s.removeFromTop(26);
    sendButton.setBounds(row.removeFromLeft(78));
    row.removeFromLeft(5);
    autoSend.setBounds(row.removeFromLeft(98));
    row.removeFromLeft(5);
    linnGlide.setBounds(row.removeFromLeft(84));
    row.removeFromLeft(5);
    linnSnap.setBounds(row);
    s.removeFromTop(6);
    statusArea = s;
}

void HexView::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.fillAll(col::bg);
    g.setColour(col::ink);
    g.setFont(A.frakturFont(30.0f));
    g.drawText(rysum::tr("Hex-Tastatur"), titleArea.translated(0, -2), juce::Justification::centredLeft);
    if (proc.hexPresetActive())
    {
        g.setFont(A.monoFont(12.0f));
        g.setColour(col::dim);
        g.drawText("Hexatone: " + proc.hexSettings.presetName, titleArea.withTrimmedLeft(200),
                   juce::Justification::centredLeft, true);
    }

    // ---- the grid
    {
        juce::Graphics::ScopedSaveState ss(g);
        g.reduceClipRegion(canvas);
        g.setColour(col::panel);
        g.fillRect(canvas);
        const double size = proc.hexSettings.size;
        const double rot = proc.hexSettings.rotation;
        const float rad = (float)size - 1.2f;
        juce::Path shape; // a pointy-top hexagon around (0, 0), turned with the grid
        for (int i = 0; i < 6; ++i)
        {
            const double a = (60.0 * i + 30.0 + rot) * juce::MathConstants<double>::pi / 180.0;
            const juce::Point<float> v{rad * (float)std::cos(a), rad * (float)std::sin(a)};
            if (i == 0)
                shape.startNewSubPath(v);
            else
                shape.lineTo(v);
        }
        shape.closeSubPath();
        const int reach = (int)std::ceil(std::hypot((double)canvas.getWidth(), (double)canvas.getHeight()) / size) + 2;
        const int mode = proc.hexSettings.labels;
        const float fontH = juce::jlimit(8.0f, 15.0f, (float)size * 0.42f);
        g.setFont(A.monoFont(fontH));
        for (int y = -reach; y <= reach; ++y)
            for (int x = -reach - reach; x <= reach + reach; ++x)
            {
                const auto c = hexCentre(x, y);
                if (c.x < (float)canvas.getX() - (float)size || c.x > (float)canvas.getRight() + (float)size ||
                    c.y < (float)canvas.getY() - (float)size || c.y > (float)canvas.getBottom() + (float)size)
                    continue;
                const int note = hex::noteAt(layout, x, y);
                const bool inRange = note >= 0 && note < 128;
                const auto at = juce::AffineTransform::translation(c.x, c.y);
                if (!inRange)
                {
                    g.setColour(col::line);
                    g.strokePath(shape, juce::PathStrokeType(1.0f), at);
                    continue;
                }
                const auto &n = notes[(size_t)note];
                auto fill = toColour(shown(n));
                if (n.hz <= 0.0)
                    fill = fill.interpolatedWith(col::panel, 0.82f); // silent in this tuning
                if (lit[(size_t)note])
                    fill = col::rubric.brighter(0.35f);
                g.setColour(fill);
                g.fillPath(shape, at);
                if (x == 0 && y == 0)
                {
                    g.setColour(col::rubric);
                    g.strokePath(shape, juce::PathStrokeType(2.2f), at);
                }
                if (mode < 4 && n.hz > 0.0 && size >= 16.0)
                {
                    const auto text = proc.hexLabel(notes, scale, note, mode);
                    g.setColour(lit[(size_t)note] || fill.getPerceivedBrightness() < 0.45f ? col::white
                                                                                             : juce::Colour(0xff1d1c1a));
                    drawLabel(g, text,
                              juce::Rectangle<float>(c.x - (float)size, c.y - fontH * 0.6f, 2.0f * (float)size, fontH * 1.2f),
                              fontH);
                }
            }
    }
    {
        // the layout in words
        g.setFont(A.monoFont(11.0f));
        g.setColour(col::dim);
        juce::String t;
        t << rysum::tr("rechts ") << (layout.rSteps >= 0 ? "+" : "") << layout.rSteps << juce::String::fromUTF8("  \xc2\xb7  ")
          << rysum::tr("rechts unten ") << (layout.drSteps >= 0 ? "+" : "") << layout.drSteps
          << juce::String::fromUTF8("  \xc2\xb7  ") << rysum::tr("rechts oben ")
          << (hex::upRightSteps(layout) >= 0 ? "+" : "") << hex::upRightSteps(layout) << juce::String::fromUTF8("  \xc2\xb7  ")
          << rysum::tr("Mitte ") << rysum::helmholtzName(layout.root) << " (MIDI " << layout.root << ")"
          << juce::String::fromUTF8("  \xc2\xb7  ");
        if (scale.period > 0)
            t << scale.period
              << (std::abs(scale.periodCents - 1200.0) < 0.01
                      ? rysum::tr(" Stufen je Oktave")
                      : rysum::tr(" Stufen je ") + juce::String(scale.periodCents, 1) + " ct");
        else
            t << rysum::tr("ohne Periode");
        g.drawText(t, infoArea, juce::Justification::centredLeft);
    }

    // ---- the side
    drawSectionTitle(g, layoutArea, "Stimmung");
    drawSectionTitle(g, rSlider.getBounds().withY(rSlider.getY() - 33).withHeight(30).withX(layoutArea.getX())
                            .withWidth(layoutArea.getWidth()),
                     "Anordnung", "nach Hexatone");
    g.setFont(A.sansFont(13.0f));
    g.setColour(col::ink);
    for (int i = 0; i < 5; ++i)
        g.drawText(rysum::tr(kRowNames[i]), rowLabels[(size_t)i], juce::Justification::centredLeft);

    drawSectionTitle(g, colourTitle, "Farben je Stufe",
                     linnLook() ? "LinnStrument-Palette"
                     : proc.hexSettings.colourPeriod == scale.period && scale.period > 0 ? "eigene"
                                                                                         : "automatisch");
    if (scale.period > 0)
    {
        for (const auto &sw : swatches)
        {
            // the degree's colour: its note nearest degree 0
            hex::Rgb c = hex::Rgb::fromHex(hex::kWhiteKey);
            int best = -1;
            for (int n = 0; n < 128; ++n)
                if (notes[(size_t)n].degree == sw.first &&
                    (best < 0 || std::abs(n - scale.degreeRef) < std::abs(best - scale.degreeRef)))
                    best = n;
            if (best >= 0)
                c = shown(notes[(size_t)best]);
            g.setColour(toColour(c));
            g.fillRect(sw.second);
            g.setColour(col::border);
            g.drawRect(sw.second, 1);
        }
    }
    else
    {
        g.setFont(A.sansFont(11.5f));
        g.setColour(col::mute);
        g.drawFittedText(rysum::tr("Diese Stimmung hat keine Periode: die Farben kommen aus dem n\xc3\xa4"
                                   "chsten Ton der zw\xc3\xb6lfstufigen Skala."),
                         swatchArea, juce::Justification::topLeft, 3);
    }

    drawSectionTitle(g, ctlTitle, "Controller", juce::String::fromUTF8("Lumatone \xc2\xb7 LinnStrument"));
    {
        auto st = statusArea;
        g.setFont(A.monoFont(10.5f));
        g.setColour(col::dim);
        g.drawFittedText(proc.hexLink().status(), st.removeFromTop(44), juce::Justification::topLeft, 3);
        g.setFont(A.sansFont(11.0f));
        g.setColour(col::faint);
        g.drawFittedText(
            rysum::tr("Rysum \xc3\xb6"
                      "ffnet den MIDI-Ausgang des Controllers selbst (das Plugin hat keinen MIDI-Ausgang zum Host). "
                      "In einer DAW unter Windows ist er oft schon belegt \xe2\x80\x93 dann im Standalone einrichten. "
                      "Gespielt wird \xc3\xbc"
                      "ber den MIDI-Eingang wie sonst. Die Lumatone beh\xc3\xa4lt Belegung und Farben, bis an ihr ein "
                      "Preset gew\xc3\xa4hlt wird. Das LinnStrument bleibt im User-Firmware-Modus, bis Rysum "
                      "geschlossen oder Controller: keiner gew\xc3\xa4hlt wird."),
            st, juce::Justification::topLeft, 8);
    }
}
} // namespace rysum::ui
