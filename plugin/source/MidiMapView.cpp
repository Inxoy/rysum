#include "LaunchLink.h"
#include "MidiMapView.h"

namespace rysum::ui
{
namespace
{
juce::String paramGroup(const juce::String &id)
{
    if (id.startsWith("lane") || id.startsWith("stopLane") || id.startsWith("stopArp") ||
        id.startsWith("noteArp") || id == "tempo" || id == "tempoHost")
        return "Arpeggio";
    if (id.startsWith("stop") || id.startsWith("vol") || id.startsWith("lay") || id.startsWith("swind") ||
        id.startsWith("rate") || id.startsWith("depth") || id.startsWith("ellipse") ||
        id.startsWith("motion"))
        return id == "motionSync" ? juce::String::fromUTF8("Klang") : juce::String::fromUTF8("Register");
    if (id.startsWith("deg") || id.startsWith("spc"))
        return juce::String::fromUTF8("Verfall");
    if (id.startsWith("cloud") || id.startsWith("pipe"))
        return juce::String::fromUTF8("Register");
    if (id.startsWith("clickRes"))
        return juce::String::fromUTF8("Traktur \xc2\xb7 Ausgang");
    if (id == "click" || id == "clickBlend" || id == "releaseClick" || id == "stopPull" ||
        id == "wind" || id == "master")
        return juce::String::fromUTF8("Traktur \xc2\xb7 Ausgang");
    if (id.startsWith("ir"))
        return juce::String::fromUTF8("Hall");
    if (id.startsWith("fx"))
        return juce::String::fromUTF8("Effekte");
    if (id.startsWith("vrs"))
        return "VR";
    if (id.startsWith("sim"))
        return "Saal";
    if (id.startsWith("bin"))
        return juce::String::fromUTF8("Kopfh\xc3\xb6rer");
    if (id.startsWith("lfo") || id.startsWith("env") || id.startsWith("mod"))
        return "Modulation";
    return juce::String::fromUTF8("Klang");
}
} // namespace

// ---------------------------------------------------------------------------
void RangeBar::paint(juce::Graphics &g)
{
    const float cy = (float)getHeight() * 0.5f;
    g.setColour(col::track);
    g.fillRect(6.0f, cy - 0.5f, (float)getWidth() - 12.0f, 1.0f);
    g.setColour(col::faint);
    g.fillRect(6.0f, cy - 3.0f, 1.0f, 6.0f);
    g.fillRect((float)getWidth() - 7.0f, cy - 3.0f, 1.0f, 6.0f);
    const float a = xOf(lo), b = xOf(hi);
    g.setColour(isEnabled() ? col::ink.withAlpha(0.85f) : col::faint);
    g.fillRect(juce::jmin(a, b), cy - 1.0f, juce::jmax(1.0f, std::abs(b - a)), 2.0f);
    for (int i = 0; i < 2; ++i)
    {
        const float x = i == 0 ? a : b;
        g.setColour(!isEnabled() ? col::faint
                                 : (dragging == i || isMouseOver() ? col::white : col::ink));
        drawLozenge(g, {x, cy}, 4.0f, 6.0f);
    }
    // an inverted range (top -> bottom) is marked with a small arrow
    if (hi < lo)
    {
        g.setColour(col::rubric.brighter(0.3f));
        drawLozenge(g, {(a + b) * 0.5f, cy}, 2.0f, 2.0f);
    }
}

void RangeBar::mouseDown(const juce::MouseEvent &e)
{
    if (!isEnabled())
        return;
    dragging = std::abs(e.position.x - xOf(lo)) <= std::abs(e.position.x - xOf(hi)) ? 0 : 1;
    mouseDrag(e);
}

void RangeBar::mouseDrag(const juce::MouseEvent &e)
{
    if (dragging < 0)
        return;
    float v = valueAt(e.position.x);
    if (e.mods.isShiftDown())
        v = std::round(v * 20.0f) / 20.0f;
    (dragging == 0 ? lo : hi) = v;
    if (onChange)
        onChange(lo, hi);
    repaint();
}

// ---------------------------------------------------------------------------
void MidiMapPanel::fillParamMenu(juce::PopupMenu &menu, RysumProcessor &proc)
{
    const juce::StringArray groups{"Register",
                                   juce::String::fromUTF8("Traktur \xc2\xb7 Ausgang"),
                                   juce::String::fromUTF8("Klang"),
                                   juce::String::fromUTF8("Verfall"),
                                   juce::String::fromUTF8("Hall"),
                                   "Saal",
                                   juce::String::fromUTF8("Effekte"),
                                   "Modulation",
                                   "Arpeggio",
                                   "VR",
                                   juce::String::fromUTF8("Kopfh\xc3\xb6rer")};
    for (auto &grp : groups)
    {
        juce::PopupMenu sub;
        for (int i = 0; i < proc.getNumParams(); ++i)
        {
            const auto id = proc.getParamAt(i)->getParameterID();
            if (id == "output" || id == "midiCC")
                continue; // the output format belongs to the track; the switch for the fixed CCs
                          // stays manual
            if (paramGroup(id) == grp)
                sub.addItem(1 + i, rysum::trText(proc.getParamAt(i)->getName(64)));
        }
        if (sub.getNumItems() > 0)
            menu.addSubMenu(rysum::tr(grp), sub);
    }
}

MidiMapPanel::MidiMapPanel(RysumProcessor &p) : proc(p)
{
    for (int k = 0; k < kPool; ++k)
    {
        auto &R = rows[(size_t)k];
        R.learn.setTooltip(rysum::tr("Klicken, dann den Regler am Keyboard bewegen (nochmal klicken: abbrechen)"));
        R.learn.onClick = [this, k]
        {
            const int i = rows[(size_t)k].slot;
            proc.learnMidi(proc.getLearningSlot() == i ? -1 : i);
            sync();
        };
        R.target.fill = [this](juce::PopupMenu &m) { fillParamMenu(m, proc); };
        R.target.setTextWhenNothingSelected(rysum::tr("Ziel"));
        R.target.onChange = [this, k]
        {
            const int i = rows[(size_t)k].slot;
            if (updating || rows[(size_t)k].target.getSelectedId() <= 0)
                return;
            auto m = proc.getMidiMap(i);
            const bool fresh = m.param < 0;
            m.param = rows[(size_t)k].target.getSelectedId() - 1;
            if (fresh)
            {
                // buttons for switches; a new row starts listening right away
                m.toggle =
                    dynamic_cast<juce::AudioParameterBool *>(proc.getParamAt(m.param)) != nullptr;
                m.lo = 0.0f;
                m.hi = 1.0f;
            }
            proc.setMidiMap(i, m);
            if (fresh && m.cc < 0)
                proc.learnMidi(i);
            sync();
        };
        R.range.onChange = [this, k](float lo, float hi)
        {
            const int i = rows[(size_t)k].slot;
            auto m = proc.getMidiMap(i);
            m.lo = lo;
            m.hi = hi;
            proc.setMidiMap(i, m);
            list.repaint(rows[(size_t)k].area);
        };
        R.range.setTooltip(
            rysum::tr("Bereich, den der Regler \xc3\xbc"
                                   "berstreicht. Linke Raute = Regler unten, rechte = Regler oben "
                                   "(vertauschen kehrt die Richtung um). Doppelklick: ganzer "
                                   "Bereich, Shift: 5-%-Schritte."));
        R.toggle.setClickingTogglesState(false);
        R.toggle.setTooltip(
            rysum::tr("Taster: jeder Druck schaltet zwischen den beiden Enden des "
                                   "Bereichs um (f\xc3\xbcr Kn\xc3\xb6pfe / Pads). "
                                   "Aus: der Regler stellt den Wert direkt ein."));
        R.toggle.onClick = [this, k]
        {
            const int i = rows[(size_t)k].slot;
            auto m = proc.getMidiMap(i);
            m.toggle = !m.toggle;
            proc.setMidiMap(i, m);
            sync();
        };
        R.clear.setTooltip(rysum::tr("Zuordnung entfernen"));
        R.clear.onClick = [this, k]
        {
            const int i = rows[(size_t)k].slot;
            proc.clearMidiMap(i);
            sync();
        };
        for (juce::Component *c : {(juce::Component *)&R.learn, (juce::Component *)&R.target,
                                   (juce::Component *)&R.range, (juce::Component *)&R.toggle,
                                   (juce::Component *)&R.clear})
            list.addAndMakeVisible(c);
    }
    view.setViewedComponent(&list, false);
    view.onScroll = [this] { layRows(); };
    view.setScrollBarsShown(true, false);
    view.setScrollBarThickness(6);
    view.setSingleStepSizes(kRowH, kRowH);
    addAndMakeVisible(view);
    buttonsLearn.setTooltip(rysum::tr("Jeden Knopf der Oberfl\xc3\xa4"
        "che auf eine MIDI-Taste legen (Pad, Taster, Klaviertaste): Knopf anklicken, MIDI-Taste "
        "dr\xc3\xbc"
        "cken. Auch mit Strg+M. Schalter mit Parameter stehen danach in dieser Liste; alle "
        "anderen Kn\xc3\xb6pfe reagieren, solange das Fenster offen ist."));
    buttonsLearn.onClick = [this]
    {
        if (auto *a = findParentComponentOfClass<ModUiAccess>())
            a->startButtonLearn();
    };
    addAndMakeVisible(buttonsLearn);

    presetPrev.setTooltip(rysum::tr("Voriges Mapping-Preset"));
    presetNext.setTooltip(rysum::tr("N\xc3\xa4" "chstes Mapping-Preset"));
    presetName.setTooltip(rysum::tr("Fertige Zuordnungen und deine eigenen: w\xc3\xa4hlen ersetzt die ganze Liste. "
                                    "Was in keinem Preset steht, bleibt als \xe2\x80\x9eVorige Zuordnung\xe2\x80\x9c erhalten."));
    presetSave.setTooltip(rysum::tr("Die Liste und die Tasten f\xc3\xbcr Kn\xc3\xb6pfe unter einem Namen speichern"));
    launch.setTooltip(rysum::tr("Verbindung zum Novation Launch Control XL 3: sein Bildschirm zeigt Namen und Werte, seine Lichter den Stand; "
                                "die Page-Tasten bl\xc3\xa4ttern durch 16 Seiten, Shift und eine Taste springt zu einer, Shift dreht zehnmal feiner. "
                                "Ein Fader greift, sobald er den Wert erreicht."));
    presetPrev.onClick = [this] { changePreset(-1); };
    presetNext.onClick = [this] { changePreset(1); };
    presetName.onClick = [this] { showPresetMenu(); };
    presetSave.onClick = [this] { askSavePreset(); };
    launch.setClickingTogglesState(false);
    launch.onClick = [this]
    {
        proc.setLaunchOn(!proc.isLaunchOn());
        refresh();
    };
    for (auto *b : {&presetPrev, &presetName, &presetNext, &presetSave, &launch})
        addAndMakeVisible(b);
    sync();
}

void MidiMapPanel::resized()
{
    auto r = getLocalBounds();
    {
        auto bar = r.removeFromTop(24).withTrimmedBottom(1);
        presetPrev.setBounds(bar.removeFromLeft(22));
        presetName.setBounds(bar.removeFromLeft(236).reduced(3, 0));
        presetNext.setBounds(bar.removeFromLeft(22));
        bar.removeFromLeft(6);
        presetSave.setBounds(bar.removeFromLeft(84));
        launch.setBounds(bar.removeFromRight(150));
        r.removeFromTop(3);
        launchNote = r.removeFromTop(15);
    }
    header = r.removeFromTop(16);
    {
        auto foot = r.removeFromBottom(30).withTrimmedTop(6);
        buttonsLearn.setBounds(foot.removeFromLeft(250));
        footNote = foot.withTrimmedLeft(10);
    }
    view.setBounds(r);
    listRows = rowsWanted();
    list.setSize(r.getWidth() - 10, kRowH * listRows);
    layRows();
}

int MidiMapPanel::rowsWanted() const
{
    int last = proc.getLearningSlot();
    for (int i = 0; i < RysumProcessor::kNumMidiMaps; ++i)
        if (proc.getMidiMap(i).used())
            last = juce::jmax(last, i);
    // (always some free ones at the end)
    return juce::jlimit(32, RysumProcessor::kNumMidiMaps, last + 9);
}

void MidiMapPanel::layRows()
{
    const int first = view.getViewPositionY() / kRowH;
    for (int k = 0; k < kPool; ++k)
    {
        auto &R = rows[(size_t)k];
        // (a slot keeps its row of controls for as long as it is seen)
        const int i = first + ((k - first) % kPool + kPool) % kPool;
        const bool there = i < listRows;
        for (juce::Component *c : {(juce::Component *)&R.learn, (juce::Component *)&R.target, (juce::Component *)&R.range,
                                   (juce::Component *)&R.toggle, (juce::Component *)&R.clear})
            c->setVisible(there);
        const bool moved = R.slot != i;
        R.slot = i;
        R.area = {0, i * kRowH, list.getWidth(), kRowH};
        auto top = R.area.withHeight(24).reduced(0, 1);
        top.removeFromLeft(26);
        R.learn.setBounds(top.removeFromLeft(92));
        top.removeFromLeft(8);
        R.clear.setBounds(top.removeFromRight(22));
        top.removeFromRight(6);
        R.toggle.setBounds(top.removeFromRight(58));
        top.removeFromRight(8);
        R.target.setBounds(top);
        auto bottom = R.area.withTrimmedTop(25).withHeight(16);
        bottom.removeFromLeft(26);
        R.loText = bottom.removeFromLeft(92);
        bottom.removeFromLeft(8);
        bottom.removeFromRight(28);
        R.hiText = bottom.removeFromRight(90);
        bottom.removeFromRight(6);
        R.range.setBounds(bottom);
        if (moved && there)
            syncRow(k);
    }
}

juce::String MidiMapPanel::rangeText(int slot, float norm) const
{
    const auto m = proc.getMidiMap(slot);
    if (auto *prm = proc.getParamAt(m.param))
        return rysum::trText(prm->getText(norm, 24));
    return {};
}

void MidiMapPanel::syncRow(int k)
{
    const juce::ScopedValueSetter<bool> quiet(updating, true);
    auto &R = rows[(size_t)k];
    const int i = R.slot, learning = proc.getLearningSlot();
    const auto m = proc.getMidiMap(i);
    juce::String l;
    if (learning == i)
        l = rysum::tr("bewegen \xe2\x80\xa6");
    else if (m.cc >= 0)
        l = RysumProcessor::triggerName(m.cc, m.channel);
    else
        l = rysum::tr("lernen");
    R.learn.setButtonText(l);
    R.learn.setToggleState(learning == i, juce::dontSendNotification);
    auto *prm = proc.getParamAt(m.param);
    R.target.setText(prm != nullptr ? rysum::trText(prm->getName(64)) : juce::String(), juce::dontSendNotification);
    R.toggle.setToggleState(m.toggle, juce::dontSendNotification);
    if (!R.range.isDragging())
        R.range.setRange(m.lo, m.hi);
    R.range.setEnabled(m.param >= 0);
    R.toggle.setEnabled(m.param >= 0);
    R.clear.setEnabled(m.used() || learning == i);
}

void MidiMapPanel::sync()
{
    lastVersion = proc.midiMapVersion.load();
    if (const int n = rowsWanted(); n != listRows && getWidth() > 0)
    {
        listRows = n;
        list.setSize(list.getWidth(), kRowH * n);
        layRows();
    }
    for (int k = 0; k < kPool; ++k)
        syncRow(k);
    const auto name = proc.getMidiPresetName();
    presetName.setButtonText(name.isEmpty() ? rysum::tr("Mapping-Preset w\xc3\xa4hlen \xe2\x80\xa6")
                                            : rysum::tr(name) + (proc.midiPresetChanged() ? " *" : ""));
    launch.setToggleState(proc.isLaunchOn(), juce::dontSendNotification);
    list.repaint();
}

// ---- presets
void MidiMapPanel::changePreset(int delta)
{
    const auto a = RysumProcessor::midiPresetNames(false), b = RysumProcessor::midiPresetNames(true);
    const int n = a.size() + b.size();
    const auto cur = proc.getMidiPresetName();
    int i = cur.isEmpty() ? -1 : (proc.isMidiPresetOwn() ? b.indexOf(cur) + (b.contains(cur) ? a.size() : 0) : a.indexOf(cur));
    i = i < 0 ? (delta > 0 ? 0 : n - 1) : (i + delta + n) % n;
    proc.loadMidiPreset(i < a.size() ? a[i] : b[i - a.size()], i >= a.size());
    sync();
}

void MidiMapPanel::showPresetMenu()
{
    const auto a = RysumProcessor::midiPresetNames(false), b = RysumProcessor::midiPresetNames(true);
    const auto cur = proc.getMidiPresetName();
    const bool own = proc.isMidiPresetOwn();
    juce::PopupMenu m;
    m.addSectionHeader(rysum::tr("Fertige Zuordnungen"));
    for (int i = 0; i < a.size(); ++i)
        m.addItem(100 + i, rysum::tr(a[i]), true, !own && a[i] == cur);
    if (!b.isEmpty())
    {
        m.addSectionHeader(rysum::tr("Eigene"));
        for (int i = 0; i < b.size(); ++i)
            m.addItem(1000 + i, b[i], true, own && b[i] == cur);
    }
    m.addSeparator();
    m.addItem(1, rysum::tr("Speichern unter \xe2\x80\xa6"));
    if (own && b.contains(cur))
        m.addItem(2, rysum::tr("In den Papierkorb: ") + cur);
    juce::Component::SafePointer<MidiMapPanel> safe(this);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetName),
                    [safe, a, b, cur](int res)
                    {
                        if (safe == nullptr || res <= 0)
                            return;
                        if (res == 1)
                            safe->askSavePreset();
                        else if (res == 2)
                            safe->proc.deleteMidiPreset(cur);
                        else if (res >= 1000)
                            safe->proc.loadMidiPreset(b[res - 1000], true);
                        else
                            safe->proc.loadMidiPreset(a[res - 100], false);
                        safe->sync();
                    });
}

void MidiMapPanel::askSavePreset()
{
    auto *w = new juce::AlertWindow(rysum::tr("Mapping-Preset speichern"),
                                    rysum::tr("Name des Presets. Ein vorhandenes mit diesem Namen wird ersetzt."),
                                    juce::MessageBoxIconType::NoIcon, this);
    w->setLookAndFeel(&getLookAndFeel());
    w->addTextEditor("name", proc.isMidiPresetOwn() && proc.getMidiPresetName().isNotEmpty() ? proc.getMidiPresetName()
                                                                                             : rysum::tr("Mein Mapping"));
    w->addButton(rysum::tr("Speichern"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton(rysum::tr("Abbrechen"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<MidiMapPanel> safe(this);
    w->enterModalState(true,
                       juce::ModalCallbackFunction::create(
                           [safe, w](int result)
                           {
                               if (safe == nullptr || result != 1)
                                   return;
                               if (!safe->proc.saveMidiPreset(w->getTextEditorContents("name")))
                                   juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                          rysum::tr("Mapping-Preset speichern"),
                                                                          rysum::tr("Konnte nicht gespeichert werden:\n") +
                                                                              RysumProcessor::midiPresetFolder().getFullPathName());
                               safe->sync();
                           }),
                       true);
}

void MidiMapPanel::reveal(int slot)
{
    if (slot < 0)
        return;
    sync();
    const int y = slot * kRowH;
    if (y < view.getViewPositionY() || y + kRowH > view.getViewPositionY() + view.getViewHeight())
        view.setViewPosition(0, juce::jmax(0, y - kRowH));
}

void MidiMapPanel::refresh()
{
    if (proc.midiMapVersion.load() != lastVersion)
        sync();
    if (const auto *l = proc.launchLink(); launchShown != (l != nullptr ? l->status() : juce::String()))
    {
        launchShown = l != nullptr ? l->status() : juce::String();
        repaint(launchNote);
    }
    const int last = proc.getLastController();
    if (last != lastCcShown)
    {
        lastCcShown = last;
        repaint(header);
    }
}

void MidiMapPanel::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.setFont(A.monoFont(10.0f));
    if (launchShown.isNotEmpty())
    {
        g.setColour(proc.launchLink() != nullptr && proc.launchLink()->state() == rysum::LaunchLink::State::connected ? col::dim
                                                                                                    : col::rubric.brighter(0.3f));
        g.drawText("Launch Control XL 3: " + launchShown, launchNote, juce::Justification::centredRight);
    }
    g.setColour(col::faint);
    g.drawText(rysum::tr("Regler"), header.withTrimmedLeft(26).withWidth(92),
               juce::Justification::centredLeft);
    g.drawText(rysum::tr("Ziel"), header.withTrimmedLeft(126).withWidth(120),
               juce::Justification::centredLeft);
    const int last = proc.getLastController();
    juce::String t;
    if (last < 0)
        t = rysum::tr("noch kein Regler empfangen");
    else
        t = rysum::tr("zuletzt: CC ") + juce::String(last & 0xff) +
            rysum::tr(" \xc2\xb7 Kanal ") + juce::String((last >> 8) & 0xff) +
            rysum::tr(" \xc2\xb7 Wert ") + juce::String((last >> 16) & 0xff);
    g.setColour(last < 0 ? col::faint : col::dim);
    g.drawText(t, header.withTrimmedRight(14), juce::Justification::centredRight);
    g.setColour(col::faint);
    g.drawText(rysum::tr("Strg+M  \xc2\xb7  Pads und Tasten, die zugeordnet sind, "
                                      "spielen keine Pfeife mehr"),
               footNote, juce::Justification::centredLeft);
}

void MidiMapList::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    auto &proc = owner.proc;
    for (const auto &R : owner.rows)
    {
        const int i = R.slot;
        if (i >= owner.listRows)
            continue;
        const auto m = proc.getMidiMap(i);
        g.setColour(i % 2 == 0 ? col::panel.withAlpha(0.0f) : col::panel.withAlpha(0.5f));
        g.fillRect(R.area);
        g.setFont(A.monoFont(10.0f));
        g.setColour(m.used() ? col::mute : col::faint.withAlpha(0.6f));
        g.drawText(juce::String(i + 1), R.area.withHeight(24).withWidth(22),
                   juce::Justification::centredRight);
        if (m.param < 0)
            continue;
        g.setFont(A.monoFont(10.5f));
        g.setColour(col::dim);
        g.drawText(owner.rangeText(i, m.lo), R.loText, juce::Justification::centredRight);
        g.drawText(owner.rangeText(i, m.hi), R.hiText, juce::Justification::centredLeft);
    }
}
} // namespace rysum::ui
