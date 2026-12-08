#include "KlangView.h"

namespace rysum::ui
{
ParamRow &KlangView::row(const char *id, const juce::String &name)
{
    rows.push_back(std::make_unique<ParamRow>(proc.apvts, id, name));
    addAndMakeVisible(*rows.back());
    return *rows.back();
}

juce::TextButton &KlangView::toggle(const char *id, const juce::String &text)
{
    toggles.push_back(std::make_unique<juce::TextButton>(text));
    auto &b = *toggles.back();
    b.setClickingTogglesState(true);
    addAndMakeVisible(b);
    toggleAtts.push_back(rysum::ui::attachButton(proc.apvts, id, b));
    return b;
}

KlangView::KlangView(RysumProcessor &p) : proc(p)
{
    auto &tuningParam =
        *static_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("temperament"));
    auto addTuning = [&](int index) { temperament.addItem(tuningParam.choices[index], index + 1); };
    for (const int index : {0, 5, 7, 8, 9, kQuarterCommaMeantone, kThirdCommaMeantone,
                            kTwoSeventhsCommaMeantone, kFifthCommaMeantone, 1, 2, 3, 4, 6})
        addTuning(index);
    for (int index = 10; index < kQuarterCommaMeantone; ++index)
    {
        if (index == 17) // tempered Bohlen-Pierce
            addTuning(kJustBohlenPierce);
        addTuning(index);
    }
    temperamentAtt = std::make_unique<juce::ParameterAttachment>(
        tuningParam, [this](float value)
        { temperament.setSelectedId(juce::roundToInt(value) + 1, juce::dontSendNotification); });
    temperament.onChange = [this]
    {
        if (const int id = temperament.getSelectedId(); id > 0)
            temperamentAtt->setValueAsCompleteGesture(static_cast<float>(id - 1));
    };
    temperamentAtt->sendInitialUpdate();
    temperament.setTooltip(rysum::tr("Originalstimmung spielt die Aufnahmen in ihrer Tonh\xc3\xb6he. "
                              "Bei den Stufen-Stimmungen spielt jede Taste die n\xc3\xa4"
                              "chstgelegene aufgenommene Pfeife."));
    addAndMakeVisible(temperament);
    scalaLoad.setTooltip(rysum::tr("Eine Skala im Scala-Format (.scl) laden \xe2\x80\x93 danach optional "
                            "eine Tastenzuordnung (.kbm). "
                            "Jede MIDI-Note bekommt ihre eigene Tonh\xc3\xb6he; es spielt die "
                            "aufgenommene Pfeife, die ihr am n\xc3\xa4"
                            "chsten liegt. "
                            "Die Dateien werden im Projekt und im Patch mitgespeichert."));
    scalaLoad.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser>(
            rysum::tr("Scala-Skala (.scl) oder Tastenzuordnung (.kbm)"),
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.scl;*.kbm");
        chooser->launchAsync(juce::FileBrowserComponent::openMode |
                                 juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser &fc)
                             {
                                 if (fc.getResult().existsAsFile())
                                     proc.loadTuningFile(fc.getResult());
                                 repaint(tuneBox);
                             });
    };
    kbmClear.setTooltip(
        rysum::tr("Tastenzuordnung entfernen: Stufe 0 auf C4 (MIDI 60), 261,625565 Hz bei A4 = 440 Hz"));
    kbmClear.onClick = [this]
    {
        proc.clearKbm();
        repaint(tuneBox);
    };
    addAndMakeVisible(scalaLoad);
    addAndMakeVisible(kbmClear);
    mtsFollow = &toggle("mtsContinuous", rysum::tr("T\xc3\xb6ne folgen"));
    mtsFollow->setTooltip(
        rysum::tr("MTS-ESP: gehaltene T\xc3\xb6ne folgen einer ge\xc3\xa4nderten Stimmung sofort. Aus: "
           "jeder Ton beh\xc3\xa4lt die Tonh\xc3\xb6he seines Anschlags."));

    loadPresetTuning.setClickingTogglesState(true);
    loadPresetTuning.onClick = [this]
    { proc.loadPresetTuning.store(loadPresetTuning.getToggleState()); };
    addAndMakeVisible(loadPresetTuning);
    extendedRange.setClickingTogglesState(true);
    extendedRange.setTooltip(rysum::tr("MIDI 24 bis 108 in umgestimmten Modi."));
    extendedRange.onClick = [this] { proc.extendedRange.store(extendedRange.getToggleState()); };
    addAndMakeVisible(extendedRange);
    hexButton.setTooltip(rysum::tr("Die Stimmung auf einer sechseckigen Tastatur (nach Marc Sabats Hexatone): "
                                   "spielen mit Maus oder Fingern, Lumatone und LinnStrument mit derselben "
                                   "Belegung und denselben Farben"));
    hexButton.onClick = [this]
    {
        if (onOpenHex)
            onOpenHex();
    };
    addAndMakeVisible(hexButton);

    pitch = &row("pitch", rysum::tr("Stimmton"));
    pitch->slider.setDoubleClickReturnValue(true, kStimmton440Detent);
    scalaReference.setFont(Assets::get().sansFont(14.0f));
    scalaReference.setBorderSize(juce::BorderSize<int>(0));
    scalaReference.setColour(juce::Label::textColourId, col::ink);
    scalaReference.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(scalaReference);
    scalaReferenceValue.setFont(Assets::get().monoFont(12.0f));
    scalaReferenceValue.setBorderSize(juce::BorderSize<int>(0));
    scalaReferenceValue.setColour(juce::Label::textColourId, col::dim);
    scalaReferenceValue.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(scalaReferenceValue);
    detune = &row("detune", rysum::tr("Verstimmung (zuf\xc3\xa4llig je Pfeife)"));
    detune->setDisabledValueText("Original", rysum::tr("Verstimmung"));

    tremOn = &toggle("tremOn", "Tremulant");
    tremRate = &row("tremRate", "Tempo");
    tremDepth = &row("tremDepth", rysum::tr("Tiefe"));

    freezeOn = &toggle("freeze", "Freeze");
    freezeOn->setTooltip(rysum::tr("An: losgelassene T\xc3\xb6ne frieren als Kornwolke ein. Aus: sie klingen aus. (CC 66)"));
    smear = &row("freezeSmear", rysum::tr("Verwischen"));
    release = &row("freezeRelease", rysum::tr("Ausklang"));
    release->setTooltip(rysum::tr("Wie lange die eingefrorenen T\xc3\xb6ne ausklingen, wenn Freeze ausgeschaltet wird."));

    dsfOn = &toggle("dsfOn", rysum::tr("Testton an"));
    dsfOn->setTooltip(rysum::tr("Referenzton: folgt MIDI und globaler Stimmung, oder kontinuierlich mit "
                      "eigener Hz-Frequenz."));
    dsfMidi = &toggle("dsfMidi", "MIDI");
    dsfMidi->setTooltip(rysum::tr("An: letzte gehaltene MIDI-Note, globale Stimmung und eigene Feinstimmung. "
                        "Aus: kontinuierliche Frequenz in Hz. Originalstimmung verwendet das "
                        "ausgewaehlte Register oder die nominale Referenz."));
    const auto &registerParam =
        *static_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("dsfRegister"));
    dsfRegister.addItemList(registerParam.choices, 1);
    dsfRegister.setTooltip(
        rysum::tr("Referenz in Originalstimmung: gemessenes Register oder 1/4-Komma MT bei A = 444,5 Hz."));
    addAndMakeVisible(dsfRegister);
    dsfRegisterAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        proc.apvts, "dsfRegister", dsfRegister);
    dsfOffset = &row("dsfOffset", rysum::tr("Feinstimmung"));
    dsfFrequency = &row("dsfFrequency", rysum::tr("Frequenz"));
    dsfOffset->slider.fineDragIncrement = 0.01;
    dsfOffset->slider.setDoubleClickReturnValue(true, 0.0);
    dsfFrequency->slider.fineDragIncrement = 0.1;
    dsfOffset->setTooltip(rysum::tr("0.01 Cent je Pixel oder Mausradschritt. Alt-Ziehen: grob; Doppelklick: "
                          "0 Cent; Wert anklicken: Eingabe."));
    dsfFrequency->setTooltip(rysum::tr("0.1 Hz je Pixel oder Mausradschritt. Alt-Ziehen: grob; Wert "
                             "anklicken: genaue Hz-Eingabe."));
    dsfSpectrum = &row("dsfSpectrum", rysum::tr("Spektrum"));
    dsfSpectrum->setTooltip(rysum::tr("0 = Sinus; 100 % = volles integriertes DSF-Spektrum mit bis zu 1024 "
                            "Teiltoenen. Gleichmaessigere Helligkeitsregelung."));
    dsfMixtur = &row("dsfMixtur", rysum::tr("Mixtur (x Grundton)"));
    dsfMixtur->setTooltip(rysum::tr("MIDI: 1 bis 9 mal Grundfrequenz nach Oktavlage. Mit Klangfarbe 0 einen "
                          "einzelnen harmonischen Teilton pruefen."));
    dsfFootage = &row("dsfFootage", rysum::tr("Oktavlage"));
    dsfFootage->setTooltip(rysum::tr("MIDI: 32 / 16 / 8 / 4 / 2 Fuss. 8 Fuss ist die globale Tonhoehe; "
                           "manuelle Hz bleiben absolut."));
    dsfPartials = &row("dsfPartials", rysum::tr("Teilt\xc3\xb6ne"));
    dsfLevel = &row("dsfLevel", rysum::tr("Pegel"));

    // two loudspeakers (transaural): the binaural signal with the crosstalk cancelled
    trOn.setClickingTogglesState(false);
    trOn.setTooltip(rysum::tr("Schaltet die Ausgabe auf Transaural: der Kopfh\xc3\xb6rer-Klang \xc3\xbc"
                       "ber zwei Lautsprecher, "
                       "das \xc3\x9c"
                       "bersprechen zum jeweils anderen Ohr wird ausgel\xc3\xb6scht. Ordnung, HRTF "
                       "und Kopfdrehung wie bei Binaural."));
    trOn.onClick = [this]
    {
        showTwoSpeakerTab(false);
        if (auto *o = proc.apvts.getParameter("output"))
            o->setValueNotifyingHost(o->convertTo0to1(
                proc.isTransaural() ? 0.0f : (float)RysumProcessor::kTransauralOutput));
    };
    addAndMakeVisible(trOn);
    trAngle = &row("trAngle", rysum::tr("Lautsprecher bei"));
    trAngle->setTooltip(rysum::tr("Wo die beiden Lautsprecher stehen, von vorn gemessen (symmetrisch). "
                           "90\xc2\xb0 = links und rechts, "
                           "einander gegen\xc3\xbc"
                           "ber, du in der Mitte zwischen ihnen."));
    trAmount = &row("trAmount", rysum::tr("\xc3\x9c"
                                   "bersprechen aus"));
    trAmount->setTooltip(
        rysum::tr("0 % = einfach der Kopfh\xc3\xb6rer-Klang auf die Lautsprecher, 100 % = das \xc3\x9c"
           "bersprechen ganz ausgel\xc3\xb6scht "
           "(das Bild wird r\xc3\xa4umlicher, aber empfindlicher f\xc3\xbcr die Sitzposition)"));
    trBoost = &row("trBoost", rysum::tr("max. Anhebung"));
    trBoost->setTooltip(rysum::tr("Die Ausl\xc3\xb6schung hebt die Tiefen im Seitensignal an (der Kopf "
                           "ist klein gegen\xc3\xbc"
                           "ber langen Wellen). "
                           "Mehr = genauer, aber mehr Bass-Hub und Schwanken bei Kopfbewegung."));
    trEq = &toggle("trSideEq", rysum::tr("Seitenklang ausgleichen"));

    // ... or "Gelernter Raum": the directions as a code of level and timbre, the same from every seat
    lrOn.setClickingTogglesState(false);
    lrOn.setTooltip(rysum::tr("Schaltet die Ausgabe auf \xe2\x80\x9eGelernter Raum (2 LS)\xe2\x80\x9c: links/rechts nur "
                              "als Pegel, vorn/hinten und oben/unten als Klangfarbe (keine Laufzeiten, kein "
                              "\xc3\x9c" "bersprechen-Ausl\xc3\xb6schen) \xe2\x80\x93 klingt von jedem Platz im Raum "
                              "gleich. Der Nachhall wird getrennt und entkoppelt wiedergegeben."));
    lrOn.onClick = [this]
    {
        if (auto *o = proc.apvts.getParameter("output"))
            o->setValueNotifyingHost(
                o->convertTo0to1(proc.isLearned() ? 0.0f : (float)RysumProcessor::kLearnedOutput));
        showTwoSpeakerTab(true);
    };
    addAndMakeVisible(lrOn);
    if (auto *choice = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("cueDesign")))
        for (int i = 0; i < choice->choices.size(); ++i)
            cueDesign.addItem(rysum::tr(choice->choices[i]), i + 1);
    cueDesignAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, "cueDesign",
                                                                                           cueDesign);
    cueDesign.setTooltip(rysum::tr("Der Code: Blauert = B\xc3\xa4nder f\xc3\xbcr vorn/hinten (nach Blauert) und eine "
                                   "wandernde Kerbe f\xc3\xbcr die H\xc3\xb6he; Kerbe = nur die H\xc3\xb6he; "
                                   "Formant = vokal\xc3\xa4hnliche Formanten je Richtung (st\xc3\xa4rker, gut "
                                   "lernbar); Datei = eigener Code (JSON). Beim Lernen den Code nicht wechseln."));
    addAndMakeVisible(cueDesign);
    if (auto *choice = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("cueOrder")))
        cueOrder.addItemList(choice->choices, 1);
    cueOrderAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, "cueOrder",
                                                                                          cueOrder);
    cueOrder.setTooltip(rysum::tr("Ambisonics-Ordnung vor dem Decoder: h\xc3\xb6her = sch\xc3\xa4rfer, "
                                  "3 tr\xc3\xa4gt den Code auf etwa 0,5 dB genau"));
    addAndMakeVisible(cueOrder);
    cueStrength = &row("cueStrength", rysum::tr("Deutlichkeit"));
    cueStrength->setTooltip(rysum::tr("Wie stark die Klangfarben-Hinweise sind: 0 % = schlichtes Stereo, "
                                      "100 % = der Code, 200 % = \xc3\xbc" "berzeichnet. Automatisierbar."));
    cueLR = &row("cueLR", rysum::tr("links/rechts"));
    cueLR->setTooltip(rysum::tr("Pegelunterschied der Lautsprecher f\xc3\xbcr einen Klang ganz von der Seite"));
    cueElev = &row("cueElevRange", rysum::tr("H\xc3\xb6hen-Spanne"));
    cueElev->setTooltip(rysum::tr("Wie weit die Kerbe mit der H\xc3\xb6he wandert (100 % = 5 kHz unten bis "
                                  "12 kHz oben)"));
    cueFB = &row("cueFrontBack", rysum::tr("vorn/hinten"));
    cueFB->setTooltip(rysum::tr("Wie stark sich vorn und hinten in der Klangfarbe unterscheiden"));
    cueFileButton.setTooltip(rysum::tr("Einen eigenen Code laden (JSON: B\xc3\xa4nder mit Richtung und "
                                       "Gewicht, eine wandernde Kerbe; siehe README) \xe2\x80\x93 f\xc3\xbcr den "
                                       "Code \xe2\x80\x9e" "Datei\xe2\x80\x9c"));
    cueFileButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser>(rysum::tr("Code f\xc3\xbcr den Gelernten Raum (JSON)"),
                                                      proc.getCueFile(), "*.json");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser &fc)
                             {
                                 if (!fc.getResult().existsAsFile())
                                     return;
                                 juce::String err;
                                 if (!proc.setCueFile(fc.getResult(), err))
                                     juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                            rysum::tr("Code-Datei"), err);
                                                          else if (auto *d = proc.apvts.getParameter("cueDesign"))
                                     d->setValueNotifyingHost(d->convertTo0to1((float)rysum::CueParams::Datei));
                             });
    };
    cueDesign.onChange = [this]
    {
        if (cueDesign.getSelectedId() - 1 == rysum::CueParams::Datei && proc.getCueFile() == juce::File())
            cueFileButton.triggerClick();
    };
    addAndMakeVisible(cueFileButton);
    hoerButton.setTooltip(rysum::tr("Die H\xc3\xb6rschule: Richtungen h\xc3\xb6ren lernen und testen (auch "
                                    "im Vergleich mit Stereo und Transaural)"));
    hoerButton.onClick = [this]
    {
        if (onOpenHoerschule)
            onOpenHoerschule();
    };
    addAndMakeVisible(hoerButton);
    showTwoSpeakerTab(proc.isLearned());
    trEq->setTooltip(rysum::tr("Nimmt auch die Klangf\xc3\xa4rbung der Lautsprecher-Richtung heraus (die "
                        "Ohrmuschel h\xc3\xb6rt sie von der Seite): "
                        "die Ohren bekommen den Kopfh\xc3\xb6rer-Klang, nicht "
                        "Kopfh\xc3\xb6rer-Klang mal Seite. Gegl\xc3\xa4ttet, h\xc3\xb6"
                        "chstens \xc2\xb1"
                        "10 dB."));

    doppler = &row("doppler", "Doppler");
    doppler->setTooltip(rysum::tr("Wie stark sich der Ton einer Pfeife hebt, die auf dich zukommt, und senkt, die sich entfernt "
                                  "(1 = wie in der Luft)."));
    dopLimit = &row("dopLimit", rysum::tr("h\xc3\xb6" "chstens"));
    dopLimit->setTooltip(rysum::tr("Weiter als so viele Cent hebt oder senkt der Doppler den Ton nicht \xe2\x80\x93 "
                                   "er n\xc3\xa4hert sich der Grenze sanft. Oktave = wie bisher."));
    dopUp = &row("dopUp", rysum::tr("hin (h\xc3\xb6her)"));
    dopUp->setTooltip(rysum::tr("Wie stark sich der Ton hebt, wenn die Pfeife auf dich zukommt (0 = gar nicht)."));
    dopDown = &row("dopDown", rysum::tr("weg (tiefer)"));
    dopDown->setTooltip(rysum::tr("Wie stark sich der Ton senkt, wenn die Pfeife sich entfernt (0 = gar nicht)."));
    if (auto *choice = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("dopGrid")))
        for (int i = 0; i < choice->choices.size(); ++i)
            dopGrid.addItem(rysum::tr(choice->choices[i]), i + 1);
    dopGridAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, "dopGrid", dopGrid);
    dopGrid.setTooltip(rysum::tr("Worauf der Doppler einrastet: ein Intervall (Halbton \xe2\x80\xa6 Oktave) oder die T\xc3\xb6ne "
                                 "der Stimmung selbst (Temperatur, Scala-Datei)."));
    addAndMakeVisible(dopGrid);
    dopSnap = &row("dopSnap", rysum::tr("einrasten"));
    dopSnap->setTooltip(rysum::tr("0 % = der Ton gleitet frei, 100 % = er springt von Stufe zu Stufe des Rasters "
                                  "(und gleitet kurz hin\xc3\xbc" "ber): eine Pfeife, die vorbeifliegt, spielt eine Tonleiter."));
    distAmount = &row("distAmount", rysum::tr("Abstand \xe2\x86\x92 Pegel"));
    depthEmph = &row("depthEmph", rysum::tr("Tiefe betonen"));
    depthEmph->setTooltip(rysum::tr("\xc3\x9c" "bertreibt, was Entfernung h\xc3\xb6rbar macht: ferne Pfeifen "
                                    "werden schneller leiser und dumpfer, und der Raum tritt gegen\xc3\xbc" "ber "
                                    "dem direkten Klang hervor. 0 % = wie bisher."));
    nearBass = &row("nearBass", rysum::tr("Nahbass"));
    nearBass->setTooltip(rysum::tr("Pfeifen n\xc3\xa4her als etwa 1,5 m bekommen mehr Bass (bis +9 dB unter "
                                   "250 Hz), wie eine Quelle dicht am Ohr"));
    nearDry = &row("nearDry", rysum::tr("Nah trocken"));
    nearDry->setTooltip(rysum::tr("Ganz nahe Pfeifen (unter 1,2 m) bekommen fast keinen Hall und werden "
                                  "breit und weniger gleich in den Kan\xc3\xa4len \xe2\x80\x93 der Klang sitzt am Kopf"));
    air = &row("air", rysum::tr("Luft"));
    air->setTooltip(rysum::tr("Luft (H\xc3\xb6hen in der Ferne)"));
    airInvert = &row("airInvert", rysum::tr("Luft umkehren"));
    airInvert->setTooltip(
        rysum::tr("Gibt fernen Pfeifen die H\xc3\xb6hen zur\xc3\xbc"
           "ck, die die Luft ihnen nimmt: 50 % = wie nah, 100 % = unnat\xc3\xbcrlich "
           "pr\xc3\xa4sent \xe2\x80\x93 je ferner, desto heller."));

    // headphones
    if (auto *choice =
            dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("binOrder")))
        binOrder.addItemList(choice->choices, 1);
    binOrderAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        proc.apvts, "binOrder", binOrder);
    binOrder.setTooltip(rysum::tr("Ambisonics-Ordnung vor dem Kopfh\xc3\xb6rer-Decoder: h\xc3\xb6her = "
                           "sch\xc3\xa4rfer geortet, braucht mehr Rechenzeit"));
    addAndMakeVisible(binOrder);
    binOn.setClickingTogglesState(false);
    binOn.setTooltip(rysum::tr("Schaltet die Ausgabe auf Binaural (Kopfh\xc3\xb6rer) bzw. zur\xc3\xbc"
                        "ck auf Stereo"));
    binOn.onClick = [this]
    {
        if (auto *o = proc.apvts.getParameter("output"))
            o->setValueNotifyingHost(o->convertTo0to1(
                proc.isHeadphones() ? 0.0f : (float)RysumProcessor::kBinauralOutput));
    };
    addAndMakeVisible(binOn);
    sofaLoad.setTooltip(
        rysum::tr("Eigene HRTF im SOFA-Format (SimpleFreeFieldHRIR), z. B. eine individuell gemessene"));
    sofaLoad.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser>(rysum::tr("HRTF im SOFA-Format"), proc.getSofaFile(),
                                                      "*.sofa");
        chooser->launchAsync(juce::FileBrowserComponent::openMode |
                                 juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser &fc)
                             {
                                 if (fc.getResult().existsAsFile())
                                     proc.setSofaFile(fc.getResult());
                             });
    };
    sofaReset.setTooltip(
        rysum::tr("Eingebaute HRTF: FABIAN-Kunstkopf der TU Berlin (Brinkmann et al. 2017, CC BY 4.0)"));
    sofaReset.onClick = [this] { proc.setSofaFile({}); };
    addAndMakeVisible(sofaLoad);
    speakersButton.setTooltip(rysum::tr("Ausgabe auf ein Lautsprecher-Layout (AllRAD wie im IEM "
                                 "AllRADecoder): Layout, Ordnung, Test"));
    speakersButton.onClick = [this]
    {
        if (onOpenSpeakers)
            onOpenSpeakers();
    };
    addAndMakeVisible(speakersButton);
    addAndMakeVisible(sofaReset);
    yaw = &row("binYaw", rysum::tr("Kopfdrehung"));
    yaw->slider.setTooltip(
        rysum::tr("Dreht die ganze Szene um den H\xc3\xb6rer, als ob du den Kopf drehst (modulierbar)"));
    dfEq = &toggle("binDfEq", "Diffusfeld-Entzerrung");
    dfEq->setTooltip(
        rysum::tr("Gleicht die mittlere Klangf\xc3\xa4rbung der HRTF aus (f\xc3\xbcr "
           "diffusfeld-abgestimmte Kopfh\xc3\xb6rer). Aus: Kunstkopf-Klang wie gemessen."));

    // wind model of the stops (what a half-drawn stop does)
    if (auto *wm = proc.apvts.getParameter("windModel"))
    {
        windAtt = std::make_unique<juce::ParameterAttachment>(
            *wm,
            [this](float v)
            {
                windClassic.setToggleState(v < 0.5f, juce::dontSendNotification);
                windUnstable.setToggleState(v >= 0.5f, juce::dontSendNotification);
                repaint(windBox);
            });
        windAtt->sendInitialUpdate();
    }
    windClassic.onClick = [this]
    {
        if (windAtt)
            windAtt->setValueAsCompleteGesture(0.0f);
    };
    windUnstable.onClick = [this]
    {
        if (windAtt)
            windAtt->setValueAsCompleteGesture(1.0f);
    };
    windClassic.setTooltip(rysum::tr("Ein halb gezogenes Register (Wind-Regler je Register) wird leiser, "
                              "tiefer, dumpfer und unruhig."));
    windUnstable.setTooltip(rysum::tr("Wie klassisch, und bei wenig Wind dazu ein Schneidenton: jede "
                               "Pfeife pfeift auf ihre eigene Art, ruhig bei ruhigem Wind, "
                               "tiefer und leiser, wenn der Wind sinkt. Die M\xc3\xbcndung zischt, "
                               "ganz wenig Wind l\xc3\xa4sst die Ansprache stocken. "
                               "Bei vollem Wind klingt alles wie gewohnt."));
    addAndMakeVisible(windClassic);
    addAndMakeVisible(windUnstable);

    midiOn = &toggle("midiCC", rysum::tr("MIDI-CC an"));
    midiOn->setTooltip(rysum::tr("Schaltet die feste CC-Belegung (Liste unten). Eigene Zuordnungen (MIDI "
                          "lernen) gelten immer."));
    midiMapButton.setTooltip(rysum::tr("Drehregler, Fader und Taster deines Keyboards auf beliebige "
                                "Regler legen (Seite Modulation)"));
    midiMapButton.onClick = [this]
    {
        if (auto *a = findParentComponentOfClass<ModUiAccess>())
            a->openMidiMap();
    };
    addAndMakeVisible(midiMapButton);
    mpeOn = &toggle("mpe", "MPE");
    mpeOn->setTooltip(rysum::tr("MPE (z. B. Lumatone, Linnstrument, Seaboard, Osmose): jede Note auf "
                         "ihrem eigenen MIDI-Kanal (2\xe2\x80\x93"
                         "16) "
                         "mit eigener Tonh\xc3\xb6henbeugung; Druck und Gleiten (CC 74) sind "
                         "Modulationsquellen je Ton. "
                         "Kanal 1 gilt f\xc3\xbcr alle (Tonh\xc3\xb6henrad als Modulationsquelle). "
                         "Bleibt beim Patch-Wechsel erhalten."));
    mpeBend = &row("mpeBend", rysum::tr("MPE-Beugung (ganzer Ausschlag)"));
    mpeSmooth = &row("mpeSmooth", rysum::tr("MPE-Gl\xc3\xa4ttung"));
    mpeSmooth->setTooltip(rysum::tr("Druck und Gleiten (X und Y) als Modulationsquellen gleiten so lange zu jedem neuen "
                                    "Wert: die Stufen der Controller und ein unruhiger Finger springen nicht. Die "
                                    "Tonh\xc3\xb6he folgt der Beugung sofort. 0 = ohne Gl\xc3\xa4ttung."));
    mpeGlide = &toggle("mpeGlide", juce::String::fromUTF8("Gleiten \xc3\xbc" "ber Pfeifen"));
    mpeGlide->setTooltip(rysum::tr("Ein gebeugter Ton (MPE, LinnStrument auf der Hex-Tastatur) gleitet von Pfeife zu "
                                   "Pfeife: er klingt auf den beiden Pfeifen um seine Tonh\xc3\xb6he, nach seiner Lage "
                                   "zwischen ihnen \xc3\xbc" "berblendet, und wandert so zu ihren Pl\xc3\xa4tzen; eine "
                                   "Pfeife, die dazukommt, setzt ohne neuen Anschlag ein. Aus: die Pfeife wird nur "
                                   "umgestimmt."));
    syncOn = &toggle("motionSync", rysum::tr("Bewegung im Tempo"));
    syncOn->setTooltip(rysum::tr("Geschwindigkeiten gelten bei 120 BPM, laufen mit dem Projekttempo und "
                          "rasten auf die Taktposition ein."));
    refresh();
}

void KlangView::resized()
{
    auto r = getLocalBounds().reduced(28, 0).withTrimmedTop(22).withTrimmedBottom(22);
    const int gap = 28;
    const int cw = (r.getWidth() - 3 * gap) / 4;
    const int rh = (r.getHeight() - gap) / 2;
    auto cell = [&](int c, int rr)
    { return juce::Rectangle<int>(r.getX() + c * (cw + gap), r.getY() + rr * (rh + gap), cw, rh); };
    tuneBox = cell(0, 0);
    dsfBox = cell(1, 0);
    midiBox = cell(2, 0);
    freezeBox = cell(3, 0);
    windBox = cell(0, 1);
    tremBox = cell(1, 1);
    distBox = cell(2, 1);
    binBox = cell(3, 1);

    auto body = [](juce::Rectangle<int> b) { return b.withTrimmedTop(40); };
    {
        auto b = body(tuneBox);
        temperament.setBounds(b.removeFromTop(28));
        b.removeFromTop(12);
        const auto pitchBounds = b.removeFromTop(38);
        pitch->setBounds(pitchBounds);
        auto referenceBounds = pitchBounds.withHeight(18);
        scalaReference.setBounds(referenceBounds.removeFromLeft(130));
        scalaReferenceValue.setBounds(referenceBounds);
        mtsFollow->setBounds(pitchBounds.withHeight(24));
        detune->setBounds(b.removeFromTop(38));
        b.removeFromTop(6);
        auto t = b.removeFromTop(24);
        scalaLoad.setBounds(t.removeFromLeft(118));
        t.removeFromLeft(6);
        kbmClear.setBounds(t.removeFromLeft(106));
        b.removeFromTop(6);
        loadPresetTuning.setBounds(b.removeFromTop(24));
        b.removeFromTop(6);
        {
            auto row = b.removeFromTop(24);
            extendedRange.setBounds(row.removeFromLeft(juce::jmin(168, row.getWidth() / 2 + 20)));
            row.removeFromLeft(6);
            hexButton.setBounds(row);
        }
        b.removeFromTop(6);
        tuningStatusArea = b;
    }
    {
        auto b = body(tremBox);
        tremOn->setBounds(b.removeFromTop(28).withWidth(140));
        b.removeFromTop(12);
        tremRate->setBounds(b.removeFromTop(38));
        tremDepth->setBounds(b.removeFromTop(38));

        auto w = body(windBox);
        auto t = w.removeFromTop(26);
        windClassic.setBounds(t.removeFromLeft(110));
        t.removeFromLeft(6);
        windUnstable.setBounds(t.removeFromLeft(110));
        w.removeFromTop(8);
        windText = w;
    }
    {
        auto b = body(freezeBox);
        freezeOn->setBounds(b.removeFromTop(28).withWidth(140));
        b.removeFromTop(8);
        auto line = b.removeFromTop(38);
        const int hw = (line.getWidth() - 14) / 2;
        smear->setBounds(line.removeFromLeft(hw));
        line.removeFromLeft(14);
        release->setBounds(line);
        // two loudspeakers (transaural) below
        trBox = freezeBox.withTrimmedTop(130);
        auto t = trBox.withTrimmedTop(34);
        auto top = t.removeFromTop(26);
        const int half = (top.getWidth() - 8) / 2;
        trOn.setBounds(top.removeFromLeft(half));
        top.removeFromLeft(8);
        lrOn.setBounds(top);
        t.removeFromTop(2);
        auto lr = t; // (the other panel: Gelernter Raum)
        trEq->setBounds(t.removeFromTop(26).withWidth(200));
        t.removeFromTop(2);
        auto l1 = t.removeFromTop(38);
        trAngle->setBounds(l1.removeFromLeft(hw));
        l1.removeFromLeft(14);
        trAmount->setBounds(l1);
        auto l2 = t.removeFromTop(38);
        trBoost->setBounds(l2.removeFromLeft(hw));
        l2.removeFromLeft(14);
        trStatusArea = l2.reduced(0, 2);
        auto r1 = lr.removeFromTop(26);
        cueDesign.setBounds(r1.removeFromLeft(88));
        r1.removeFromLeft(2);
        cueFileButton.setBounds(r1.removeFromLeft(24));
        r1.removeFromLeft(6);
        cueOrder.setBounds(r1.removeFromLeft(80));
        r1.removeFromLeft(6);
        hoerButton.setBounds(r1);
        lr.removeFromTop(2);
        auto r2 = lr.removeFromTop(38);
        cueStrength->setBounds(r2.removeFromLeft(hw));
        r2.removeFromLeft(14);
        cueLR->setBounds(r2);
        auto r3 = lr.removeFromTop(38);
        cueElev->setBounds(r3.removeFromLeft(hw));
        r3.removeFromLeft(14);
        cueFB->setBounds(r3);
        auto tone = body(dsfBox);
        auto controls = tone.removeFromTop(28);
        dsfOn->setBounds(controls.removeFromLeft(90));
        controls.removeFromLeft(4);
        dsfMidi->setBounds(controls.removeFromLeft(55));
        controls.removeFromLeft(6);
        dsfRegister.setBounds(controls);

        tone.removeFromTop(12);
        const auto frequencyBounds = tone.removeFromTop(36);
        dsfFrequency->setBounds(frequencyBounds);
        dsfOffset->setBounds(frequencyBounds);
        dsfSpectrum->setBounds(tone.removeFromTop(36));
        dsfLevel->setBounds(tone.removeFromTop(36));
        dsfPartials->setBounds(tone.removeFromTop(36));
        dsfFootage->setBounds(tone.removeFromTop(36));
        dsfMixtur->setBounds(tone.removeFromTop(36));
    }
    {
        auto b = body(distBox);
        auto pair = [&b](juce::Component &l, juce::Component &r)
        {
            auto line = b.removeFromTop(38);
            const int hw = (line.getWidth() - 14) / 2;
            l.setBounds(line.removeFromLeft(hw));
            line.removeFromLeft(14);
            r.setBounds(line);
        };
        pair(*doppler, *dopLimit);
        pair(*dopUp, *dopDown);
        pair(dopGrid, *dopSnap);
        dopGrid.setBounds(dopGrid.getBounds().withTrimmedTop(6).withHeight(26));
        pair(*distAmount, *depthEmph);
        pair(*air, *airInvert);
        pair(*nearBass, *nearDry);
        b.removeFromTop(4);
        speakersButton.setBounds(b.removeFromTop(24).withWidth(230));
    }
    {
        auto b = body(binBox);
        auto t = b.removeFromTop(28);
        binOn.setBounds(t.removeFromLeft(124));
        t.removeFromLeft(8);
        binOrder.setBounds(t);
        b.removeFromTop(8);
        t = b.removeFromTop(26);
        sofaLoad.setBounds(t.removeFromLeft(124));
        t.removeFromLeft(8);
        sofaReset.setBounds(t.removeFromLeft(80));
        b.removeFromTop(6);
        yaw->setBounds(b.removeFromTop(38));
        b.removeFromTop(2);
        dfEq->setBounds(b.removeFromTop(26).withWidth(190));
        b.removeFromTop(6);
        binStatusArea = b;
    }
    {
        auto b = body(midiBox);
        auto t = b.removeFromTop(28);
        midiOn->setBounds(t.removeFromLeft(130));
        t.removeFromLeft(8);
        mpeGlide->setBounds(t);
        b.removeFromTop(6);
        syncOn->setBounds(b.removeFromTop(26));
        b.removeFromTop(8);
        t = b.removeFromTop(26);
        midiMapButton.setBounds(t.removeFromLeft(200));
        t.removeFromLeft(8);
        mpeOn->setBounds(t.removeFromLeft(80));
        b.removeFromTop(6);
        {
            auto r2 = b.removeFromTop(38);
            mpeBend->setBounds(r2.removeFromLeft(r2.getWidth() / 2 - 6));
            r2.removeFromLeft(12);
            mpeSmooth->setBounds(r2);
        }
        midiTextTop = b.getY() + 4 - midiBox.getY();
    }
}

void KlangView::refresh()
{
    const int tuning = juce::roundToInt(proc.apvts.getRawParameterValue("temperament")->load());
    const bool original = tuning == 0;
    extendedRange.setEnabled(!original);
    extendedRange.setAlpha(original ? 0.5f : 1.0f);
    extendedRange.setToggleState(proc.usesExtendedRange(), juce::dontSendNotification);
    loadPresetTuning.setToggleState(proc.loadPresetTuning.load(), juce::dontSendNotification);
    dsfRegister.setVisible(original);
    scalaLoad.setVisible(tuning == RysumProcessor::kScalaTuning);
    kbmClear.setVisible(tuning == RysumProcessor::kScalaTuning);
    mtsFollow->setVisible(tuning == RysumProcessor::kMtsTuning);
    const bool mts = tuning == RysumProcessor::kMtsTuning;
    const bool scala = tuning == RysumProcessor::kScalaTuning;
    pitch->setVisible(!mts && !scala);
    scalaReference.setVisible(scala);
    scalaReferenceValue.setVisible(scala);
    if (scala)
    {
        const auto reference = proc.getScalaReferenceText();
        const auto note = reference.fromFirstOccurrenceOf("Stimmton ", false, false)
                              .upToFirstOccurrenceOf(" (MIDI", false, false);
        const auto midi = reference.fromFirstOccurrenceOf("(MIDI", true, false)
                              .upToFirstOccurrenceOf("\n", false, false);
        scalaReference.setText(rysum::tr("Stimmton ") + midi, juce::dontSendNotification);
        scalaReferenceValue.setText(note + " = " + reference.fromFirstOccurrenceOf("\n", false, false),
                                    juce::dontSendNotification);
    }
    pitch->setDisabledValueText(rysum::tr("Originalstimmung"));
    pitch->setEnabled(!original && !mts);
    pitch->setAlpha(original || mts ? 0.5f : 1.0f);
    detune->setEnabled(!original);
    detune->setAlpha(original ? 0.5f : 1.0f);
    const bool followsMidi = proc.apvts.getRawParameterValue("dsfMidi")->load() > 0.5f;
    dsfFrequency->setVisible(!followsMidi);
    dsfOffset->setVisible(followsMidi);
    repaint(dsfBox);
    {
        const auto st = proc.getTuningStatus() + (proc.hasKbm() ? "k" : "");
        if (st != shownTuningStatus)
        {
            shownTuningStatus = st;
            repaint(tuneBox);
        }
        kbmClear.setEnabled(proc.hasKbm());
    }
    repaint(freezeBox);
    const bool on = proc.isHeadphones();
    if (binOn.getToggleState() != on)
    {
        binOn.setToggleState(on, juce::dontSendNotification);
        repaint(binBox);
    }
    const bool trNow = proc.isTransaural();
    if (trOn.getToggleState() != trNow)
    {
        trOn.setToggleState(trNow, juce::dontSendNotification);
        repaint(trBox);
    }
    const bool lrNow = proc.isLearned();
    if (lrOn.getToggleState() != lrNow)
    {
        lrOn.setToggleState(lrNow, juce::dontSendNotification);
        if (lrNow && !showLearned)
            showTwoSpeakerTab(true);
        if (trNow && showLearned)
            showTwoSpeakerTab(false);
        repaint(trBox);
    }
    const auto ts = proc.getTransauralStatus();
    if (ts != shownTrStatus)
    {
        shownTrStatus = ts;
        repaint(trBox);
    }
    const auto st = proc.getBinauralStatus() + "|" + proc.getSofaFile().getFullPathName();
    if (st != shownBinStatus)
    {
        shownBinStatus = st;
        repaint(binBox);
    }
}

void KlangView::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    {
        juce::Graphics::ScopedSaveState ss(g);
        g.setOpacity(0.07f);
        drawCover(g, A.wall, getLocalBounds().toFloat(), 0.6f);
    }
    drawSectionTitle(g, tuneBox, rysum::tr("Stimmung"));
    {
        g.setFont(A.monoFont(10.5f));
        g.setColour(proc.getTuningStatus().startsWith("Fehler") ? col::rubric.brighter(0.4f)
                                                                : col::dim);
        g.drawFittedText(rysum::trText(proc.getTuningStatus()), tuningStatusArea, juce::Justification::topLeft, 4);
    }
    drawSectionTitle(g, tremBox, "Tremulant", rysum::tr("CC 1 = Tiefe"));
    const int fz = proc.engine.frozenVoices.load();
    drawSectionTitle(g, freezeBox, "Freeze",
                     fz > 0 ? juce::String(fz) + rysum::tr(" eingefroren") : juce::String("CC 66"));
    drawSectionTitle(g, dsfBox, rysum::tr("Testton"),
                     proc.getReferenceToneFrequency() > 0.0
                         ? juce::String(proc.getReferenceToneFrequency(), 6) + " Hz"
                         : rysum::tr("Referenz"));
    drawSectionTitle(g, distBox, rysum::tr("Entfernung \xc2\xb7 Doppler"));
    drawSectionTitle(g, midiBox, "MIDI");
    drawSectionTitle(g, binBox, rysum::tr("Kopfh\xc3\xb6rer (binaural)"),
                     proc.isHeadphones()   ? rysum::tr("aktiv")
                     : proc.isTransaural() ? juce::String(rysum::tr("f\xc3\xbcr Transaural"))
                                           : rysum::tr("aus"));
    drawSectionTitle(g, trBox, rysum::tr("Zwei Lautsprecher"),
                     proc.isTransaural() || proc.isLearned() ? juce::String(rysum::tr("aktiv")) : juce::String());
    {
        g.setFont(A.monoFont(10.0f));
        g.setColour(proc.isTransaural() ? col::dim : col::mute);
        const auto st = showLearned ? juce::String()
                        : proc.isTransaural()
                            ? rysum::trText(proc.getTransauralStatus())
                            : juce::String(rysum::tr("Lautsprecher links und rechts einander gegen\xc3\xbc"
                                              "ber, du dazwischen"));
        g.drawFittedText(st.replace(juce::String::fromUTF8(" \xc2\xb7 "), "\n"), trStatusArea,
                         juce::Justification::topLeft, 4);
    }

    g.setFont(A.monoFont(11.0f));
    g.setColour(col::dim);
    {
        drawSectionTitle(g, windBox, rysum::tr("Registerwind"), rysum::tr("Windmodell"));
        const bool unstable = windUnstable.getToggleState();
        g.setFont(A.sansFont(11.5f));
        g.setColour(col::mute);
        g.drawFittedText(
            unstable ? rysum::tr("Bei wenig Wind pfeift jede Pfeife ihren Schneidenton: ruhig bei ruhigem "
                          "Wind, "
                          "tiefer und leiser, wenn der Wind sinkt; die M\xc3\xbcndung zischt. "
                          "Voller Wind: unver\xc3\xa4ndert.")
                     : rysum::tr("Ein halb gezogenes Register wird leiser, tiefer, dumpfer und unruhig."),
            windText, juce::Justification::topLeft, 4);
    }
    g.setFont(A.monoFont(11.0f));
    g.setColour(col::dim);
    auto midiText = midiBox.withTrimmedTop(midiTextTop);
    const char *lines[]{
        "CC 11       Wind (global) / Schweller",
        "CC 20-26    Register an/aus (Praestant ... Trompete)",
        "CC 27-33    Register-Wind",
        "CC 66       Freeze (Sostenuto-Pedal)",
        "CC 1        Tremulant-Tiefe (Modrad)",
        "CC 64       Haltepedal",
    };
    for (auto *l : lines)
        g.drawText(rysum::tr(l), midiText.removeFromTop(18), juce::Justification::centredLeft);

    {
        auto r = binStatusArea;
        g.setFont(A.monoFont(11.0f));
        g.setColour(proc.isBinaural() ? col::dim : col::mute);
        const auto hrtf = proc.isLearned() ? rysum::tr("Gelernter Raum (2 LS)")
                          : proc.getSofaFile() == juce::File()
                              ? juce::String("HRTF: FABIAN (TU Berlin)")
                              : "HRTF: " + proc.getSofaFile().getFileName();
        g.drawFittedText(hrtf + "\n" + rysum::trText(proc.getBinauralStatus()), r.removeFromTop(34),
                         juce::Justification::topLeft, 3);
        g.setFont(A.sansFont(11.5f));
        g.setColour(col::faint);
        g.drawFittedText(rysum::tr("Wie der IEM BinauralDecoder: MagLS-Decoder aus der HRTF berechnet. "
                            "FABIAN: Brinkmann et al., TU Berlin, CC BY 4.0."),
                         r, juce::Justification::bottomLeft, 3);
    }
}
void KlangView::showTwoSpeakerTab(bool learned)
{
    showLearned = learned;
    for (juce::Component *c : std::initializer_list<juce::Component *>{trEq, trAngle, trAmount, trBoost})
        c->setVisible(!learned);
    for (juce::Component *c :
         std::initializer_list<juce::Component *>{&cueDesign, &cueFileButton, cueStrength, cueLR, cueElev, cueFB, &cueOrder,
                                                  &hoerButton})
        c->setVisible(learned);
    repaint(trBox);
}
} // namespace rysum::ui
