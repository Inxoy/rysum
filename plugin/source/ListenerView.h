// The listener's window (the 3D Saal and a line to join a player), shared by the app
// "Rysum Konzert" (ListenerApp.cpp) and the plugin "Rysum Konzert" (KonzertPlugin.cpp).
#pragma once
#include "PluginProcessor.h"
#include "Theme.h"
#include "WalkView.h"
#include <juce_audio_utils/juce_audio_utils.h>

namespace rysum::ui::konzert
{
inline juce::String u(const char *s)
{
    return juce::String::fromUTF8(s);
}

inline juce::PropertiesFile::Options settingsOptions()
{
    juce::PropertiesFile::Options o;
    o.applicationName = "Rysum Konzert";
    o.filenameSuffix = ".settings";
    o.folderName = "Rysum";
    o.osxLibrarySubFolder = "Application Support";
    return o;
}

class ListenerMain : public juce::Component, private juce::Timer
{
public:
    ListenerMain(RysumProcessor &p, juce::AudioDeviceManager *dm, juce::PropertiesFile &s)
        : proc(p), devices(dm), settings(s), walk(p)
    {
        walk.setAlwaysSpectator(true);
        walk.onImmersive = [this](bool on)
        {
            immersive = on;
            if (auto *w = findParentComponentOfClass<juce::DocumentWindow>())
                w->setFullScreen(on);
            for (auto *c : bar)
                c->setVisible(!on && c != &nameField && c != &address && c != &password);
            resized();
        };
        nameField.setText(settings.getValue("name", rysum::tr("Gast")), false);
        nameField.setTextToShowWhenEmpty(rysum::tr("Dein Name"), col::faint);
        nameField.setFont(Assets::get().monoFont(13.0f));
        nameField.setTooltip(rysum::tr("So sehen dich die anderen im Saal"));
        proc.concert.setName(nameField.getText());
        nameField.onTextChange = [this]
        {
            proc.concert.setName(nameField.getText());
            settings.setValue("name", nameField.getText().trim());
        };
        nameField.onReturnKey = [this] { walk.grabKeyboardFocus(); };
        address.onTextChange = [this]
        {
            // (a whole invitation pasted here)
            juce::String a, w;
            if (ConcertLink::findInvite(address.getText(), a, w))
                takeInvite(a, w);
            else
                invited = false;
        };
        address.setText(settings.getValue("host"), false);
        address.setTextToShowWhenEmpty(rysum::tr("Adresse: 192.168.1.20 oder server/raum"), col::faint);
        address.setTooltip(rysum::tr("Die Adresse aus dem Konzert-Fenster des Spielers: im Heimnetz seine IP, "
                             "\xc3\xbc" "ber das Internet server[:port]/raum (ein Relay)"));
        password.setPasswordCharacter((juce::juce_wchar)0x2022);
        password.setTextToShowWhenEmpty(rysum::tr("Passwort"), col::faint);
        password.setFont(Assets::get().monoFont(13.0f));
        password.setTooltip(rysum::tr("Das Passwort des Konzerts (leer, wenn der Spieler keins hat)"));
        password.onReturnKey = [this] { join.triggerClick(); };
        voice.setSliderStyle(juce::Slider::LinearBar);
        voice.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
        voice.setRange(0.0, 2.0);
        voice.setValue(settings.getDoubleValue("voice", 1.0), juce::dontSendNotification);
        proc.concert.setVoiceGain((float)voice.getValue());
        voice.setTooltip(rysum::tr("Wie laut du die Stimmen der anderen h\xc3\xb6rst (Spieler und Zuh\xc3\xb6rer)"));
        voice.setWantsKeyboardFocus(false);
        voice.onValueChange = [this]
        {
            proc.concert.setVoiceGain((float)voice.getValue());
            settings.setValue("voice", voice.getValue());
        };
        mic.setClickingTogglesState(true);
        mic.setTooltip(rysum::tr("Mikrofon: der Spieler und alle Zuh\xc3\xb6rer h\xc3\xb6ren dich. Bei jedem Start aus. Nimm Kopfh\xc3\xb6rer, sonst h\xc3\xb6ren die anderen sich selbst."));
        mic.setWantsKeyboardFocus(false);
        mic.onClick = [this] { setMic(mic.getToggleState()); };
        address.setFont(Assets::get().monoFont(13.0f));
        address.onReturnKey = [this] { join.triggerClick(); };
        join.setTooltip(rysum::tr("Beim Spieler zuh\xc3\xb6ren (die Adresse steht in seinem Konzert-Fenster)"));
        join.onClick = [this]
        {
            trouble = {};
            if (proc.concert.role() == ConcertLink::Role::listener)
                proc.concert.stop();
            else if (lookAround)
                lookAround = false;
            else if (address.getText().trim().isNotEmpty())
            {
                settings.setValue("host", address.getText().trim());
                proc.concert.setPassword(password.getText());
                proc.concert.startListener(address.getText().trim(), ConcertLink::kDefaultPort, invited);
                proc.concert.setTalking(mic.getToggleState());
            }
            else
                trouble = rysum::tr("Es fehlt noch die Einladung (oder die Adresse des Spielers).");
            refresh();
        };
        {
            const int saved = settings.getIntValue("delay", 250);
            int pick = 2;
            for (int i = 0; i < (int)std::size(kDelays); ++i)
            {
                delay.addItem(juce::String(kDelays[i]) + rysum::tr(" ms Verz\xc3\xb6gerung"), i + 1);
                if (kDelays[i] == saved)
                    pick = i + 1;
            }
            delay.setSelectedId(pick, juce::dontSendNotification);
            proc.concert.setDelayMs(kDelays[pick - 1]);
        }
        delay.onChange = [this]
        {
            const int ms = kDelays[juce::jlimit(0, (int)std::size(kDelays) - 1, delay.getSelectedId() - 1)];
            proc.concert.setDelayMs(ms);
            settings.setValue("delay", ms);
        };
        delay.setTooltip(rysum::tr("Wie weit du hinter dem Spieler liegst: Platz f\xc3\xbcr ein ungleichm\xc3\xa4\xc3\x9figes Netz. "
                           "Mehr = sicherer (keine Aussetzer), weniger = n\xc3\xa4her dran. Gilt beim n\xc3\xa4" "chsten Verbinden."));
        delay.setWantsKeyboardFocus(false);
        if (auto *prm = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("output")))
            output.addItemList(prm->choices, 1);
        output.setTooltip(rysum::tr("Wie du h\xc3\xb6rst: Kopfh\xc3\xb6rer (binaural), Stereo, Lautsprecher \xe2\x80\xa6"));
        output.setWantsKeyboardFocus(false);
        outputAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, "output", output);
        volume.setSliderStyle(juce::Slider::LinearBar);
        volume.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
        volume.setTooltip(rysum::tr("Lautst\xc3\xa4rke"));
        volume.setWantsKeyboardFocus(false);
        volumeAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(proc.apvts, "master", volume);
        audio.setTooltip(rysum::tr("Ausgabeger\xc3\xa4t, Abtastrate, Puffergr\xc3\xb6\xc3\x9f" "e"));
        audio.setWantsKeyboardFocus(false);
        audio.onClick = [this] { showAudioSettings(); };
        join.setWantsKeyboardFocus(false);
        if (devices == nullptr)
            bar.erase(std::find(bar.begin(), bar.end(), &audio));
        if (proc.getTotalNumInputChannels() == 0 && devices == nullptr)
            bar.erase(std::find(bar.begin(), bar.end(), &mic)); // (the plugin for a venue has no inputs)
        for (auto *c : bar)
            addAndMakeVisible(c);
        alone.setTooltip(rysum::tr("Den Saal ohne Konzert ansehen"));
        alone.onClick = [this]
        {
            lookAround = true;
            refresh();
        };
        update.setTooltip(ConcertLink::kDownloadPage);
        update.onClick = [] { juce::URL(ConcertLink::kDownloadPage).launchInDefaultBrowser(); };
        addChildComponent(alone);
        addChildComponent(update);
        addAndMakeVisible(walk);
        refresh();
        startTimerHz(4);
    }

    void paint(juce::Graphics &g) override
    {
        g.fillAll(col::bg);
        if (immersive)
            return;
        auto &A = Assets::get();
        auto r = getLocalBounds().removeFromTop(kBar).reduced(14, 0);
        {
            // "Rysum" in blackletter, the R rubricated (as the organ's own window)
            const auto f = A.frakturFont(28.0f);
            const int rw = juce::roundToInt(juce::GlyphArrangement::getStringWidth(f, "R"));
            const int yw = juce::roundToInt(juce::GlyphArrangement::getStringWidth(f, "ysum"));
            g.setFont(f);
            g.setColour(col::rubric.brighter(0.2f));
            g.drawText("R", r.removeFromLeft(rw + 1).translated(0, 2), juce::Justification::centredLeft, false);
            g.setColour(col::ink);
            g.drawText("ysum", r.removeFromLeft(yw + 8).translated(0, 2), juce::Justification::centredLeft, false);
            g.setFont(A.sansFont(15.0f));
            g.setColour(col::dim);
            g.drawText("Konzert", r.removeFromLeft(80).translated(0, 3), juce::Justification::centredLeft, false);
        }
        if (lobby)
            paintLobby(g);
        // what is going on, under the line
        auto line = getLocalBounds().removeFromTop(kBar).withTrimmedTop(kBar - 1);
        g.setColour(col::line);
        g.fillRect(line);
        g.setFont(A.monoFont(11.0f));
        g.setColour(col::dim);
        if (!lobby)
            g.drawText(statusNow, statusArea, juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        if (immersive)
        {
            walk.setBounds(r);
            return;
        }
        auto top = r.removeFromTop(kBar).reduced(14, 9);
        top.removeFromLeft(170);
        walk.setBounds(r);
        if (lobby)
        {
            // before the concert: everything in one column, in the order one needs it
            auto c = r.withSizeKeepingCentre(juce::jmin(560, r.getWidth() - 40), juce::jmin(560, r.getHeight()));
            card = c;
            c.removeFromTop(56);                       // (the title)
            inviteArea = c.removeFromTop(46);
            auto row = c.removeFromTop(30);
            nameField.setBounds(row.withTrimmedLeft(kLabel));
            c.removeFromTop(8);
            row = c.removeFromTop(30).withTrimmedLeft(kLabel);
            password.setBounds(row.removeFromRight(130));
            row.removeFromRight(8);
            address.setBounds(row);
            c.removeFromTop(16);
            join.setBounds(c.removeFromTop(46).withTrimmedLeft(kLabel));
            c.removeFromTop(6);
            statusArea = c.removeFromTop(42).withTrimmedLeft(kLabel);
            update.setBounds(statusArea.withTrimmedTop(20).withSizeKeepingCentre(statusArea.getWidth(), 24).withY(statusArea.getBottom() - 22).withWidth(200));
            c.removeFromTop(10);
            row = c.removeFromTop(28).withTrimmedLeft(kLabel);
            if (devices != nullptr)
            {
                audio.setBounds(row.removeFromRight(90));
                row.removeFromRight(8);
            }
            output.setBounds(row);
            c.removeFromTop(8);
            row = c.removeFromTop(24).withTrimmedLeft(kLabel);
            if (mic.isVisible())
            {
                mic.setBounds(row.removeFromRight(130));
                row.removeFromRight(8);
            }
            volume.setBounds(row);
            c.removeFromTop(16);
            keysArea = c.removeFromTop(66);
            c.removeFromTop(8);
            alone.setBounds(c.removeFromTop(24).withTrimmedLeft(kLabel).withWidth(200));
            return;
        }
        join.setBounds(top.removeFromLeft(110));
        top.removeFromLeft(10);
        if (devices != nullptr)
        {
            audio.setBounds(top.removeFromRight(78));
            top.removeFromRight(6);
        }
        volume.setBounds(top.removeFromRight(90).reduced(0, 4));
        top.removeFromRight(6);
        voice.setBounds(top.removeFromRight(60).reduced(0, 4));
        top.removeFromRight(6);
        if (mic.isVisible())
        {
            mic.setBounds(top.removeFromRight(116));
            top.removeFromRight(6);
        }
        output.setBounds(top.removeFromRight(150));
        top.removeFromRight(10);
        delay.setBounds(top.removeFromRight(170));
        top.removeFromRight(10);
        statusArea = top;
    }

    void visibilityChanged() override
    {
        if (isShowing())
            walk.grabKeyboardFocus();
    }

    /** an invitation found (in the clipboard, on the command line, pasted): its fields filled in */
    bool takeInvite(const juce::String &text)
    {
        juce::String a, w;
        if (!ConcertLink::findInvite(text, a, w))
            return false;
        takeInvite(a, w);
        return true;
    }
    /** (tests) */
    juce::String addressForTest() const { return address.getText(); }
    juce::String troubleForTest() const { return trouble; }
    bool inLobby() const noexcept { return lobby; }
    bool isInvited() const noexcept { return invited; }
    void joinForTest() { join.onClick(); }
    void refreshForTest() { refresh(); }
    void micForTest(bool on) { mic.setToggleState(on, juce::dontSendNotification); setMic(on); }

    /** the microphone off and its device closed (leaving, quitting: the app never starts with it open) */
    void closeMic()
    {
        mic.setToggleState(false, juce::dontSendNotification);
        proc.concert.setTalking(false);
        auto *type = devices != nullptr ? devices->getCurrentDeviceTypeObject() : nullptr;
        if (type == nullptr)
            return;
        auto setup = devices->getAudioDeviceSetup();
        if (setup.inputDeviceName.isEmpty() || (!type->hasSeparateInputsAndOutputs() && setup.inputChannels.isZero()))
            return;
        settings.setValue("mic", setup.inputDeviceName);
        if (type->hasSeparateInputsAndOutputs())
            setup.inputDeviceName = {};
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        devices->setAudioDeviceSetup(setup, true);
    }

private:
    static constexpr int kBar = 46, kLabel = 120;
    static constexpr int kDelays[]{120, 180, 250, 400, 600, 1000};
    RysumProcessor &proc;
    juce::AudioDeviceManager *devices; // (none in the plugin: the host has the audio)
    juce::PropertiesFile &settings;
    WalkView walk;
    juce::TextEditor address, nameField, password;
    juce::TextButton join{rysum::tr("Zuh\xc3\xb6ren")}, audio{rysum::tr("Audio \xe2\x80\xa6")};
    juce::Slider volume, voice;
    juce::TextButton mic;
    juce::ComboBox delay;
    juce::ComboBox output;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> outputAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> volumeAtt;
    std::vector<juce::Component *> bar{&nameField, &address, &password, &join, &delay, &output, &mic, &voice, &volume, &audio};
    juce::Rectangle<int> statusArea;
    juce::String statusNow;
    bool immersive = false;
    bool lobby = false;        // before the concert: the fields in the middle instead of the Saal
    bool lookAround = false;   // the Saal without a concert
    bool invited = false;      // the address came with an invitation
    bool wasFront = false;
    bool entered = false;      // in the concert (also while a lost line is tried again)
    juce::String trouble;      // why it did not work
    juce::TextButton alone{rysum::tr("Erst allein umsehen")}, update{rysum::tr("Neueste Version laden")};
    juce::Rectangle<int> card, inviteArea, keysArea;

    void takeInvite(const juce::String &a, const juce::String &w)
    {
        address.setText(a, false);
        password.setText(w, false);
        invited = true;
        trouble = {};
        refresh();
        repaint();
    }

    void setMic(bool on)
    {
        trouble = {};
        if (on && !openMic())
        {
            on = false;
            mic.setToggleState(false, juce::dontSendNotification);
        }
        proc.concert.setTalking(on);
        refresh();
        repaint();
    }

    /** the app opens the sound card for listening only; the microphone comes with the first click on its button */
    bool openMic()
    {
        if (devices == nullptr)
            return true; // (the host's input)
        const auto before = devices->getAudioDeviceSetup();
        if (auto *d = devices->getCurrentAudioDevice(); d != nullptr && !d->getActiveInputChannels().isZero())
            return true;
        auto *type = devices->getCurrentDeviceTypeObject();
        if (type == nullptr)
            return false;
        type->scanForDevices();
        const auto names = type->getDeviceNames(true);
        auto setup = before;
        const auto last = settings.getValue("mic");
        setup.inputDeviceName = names.contains(last) ? last : names[juce::jmax(0, type->getDefaultDeviceIndex(true))];
        if (!type->hasSeparateInputsAndOutputs())
            setup.inputDeviceName = setup.outputDeviceName; // (ASIO: one device for both)
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        setup.inputChannels.setBit(0);
        juce::String why = setup.inputDeviceName.isEmpty() ? rysum::tr("kein Ger\xc3\xa4t") : devices->setAudioDeviceSetup(setup, true);
        auto *d = devices->getCurrentAudioDevice();
        if (why.isEmpty() && d != nullptr && !d->getActiveInputChannels().isZero())
            return true;
        if (setup.inputDeviceName.isNotEmpty())
            devices->setAudioDeviceSetup(before, true); // (listening goes on as it was)
        trouble = rysum::tr("Das Mikrofon l\xc3\xa4sst sich nicht \xc3\xb6" "ffnen: ") + (why.isEmpty() ? juce::String("?") : why);
        return false;
    }

    void timerCallback() override
    {
        // the app looks into the clipboard when it comes to the front (never while it is behind, never in a host)
        const bool front = devices != nullptr && juce::Process::isForegroundProcess();
        if (front && !wasFront && lobby && proc.concert.role() == ConcertLink::Role::off)
        {
            juce::String a, w;
            if (ConcertLink::findInvite(juce::SystemClipboard::getTextFromClipboard(), a, w) &&
                (a != address.getText() || w != password.getText() || !invited))
                takeInvite(a, w);
        }
        wasFront = front;
        refresh();
    }

    void paintLobby(juce::Graphics &g)
    {
        auto &A = Assets::get();
        auto c = card;
        g.setColour(col::ink);
        g.setFont(A.frakturFont(34.0f));
        g.drawText(rysum::tr("Zum Konzert"), c.removeFromTop(50), juce::Justification::centredLeft, false);
        g.setFont(A.sansFont(16.0f));
        g.setColour(invited ? col::ink : col::dim);
        g.drawFittedText(invited ? rysum::tr("Deine Einladung ist da. Sag, wie du hei\xc3\x9ft, und tritt ein.")
                                 : rysum::tr("Kopiere die Einladung, die du bekommen hast (die ganze Nachricht): sie wird hier von selbst erkannt."),
                         inviteArea, juce::Justification::topLeft, 2);
        g.setFont(A.sansFont(15.0f));
        g.setColour(col::dim);
        auto label = [&](const juce::Component &at, const char *text)
        { g.drawText(rysum::tr(text), juce::Rectangle<int>(card.getX(), at.getY(), kLabel - 10, at.getHeight()), juce::Justification::centredLeft, false); };
        label(nameField, "Dein Name");
        label(address, "Einladung");
        label(output, "Du h\xc3\xb6rst mit");
        label(volume, "Lautst\xc3\xa4rke");
        g.setFont(A.monoFont(12.0f));
        g.setColour(trouble.isNotEmpty() ? col::rubric.brighter(0.3f) : col::dim);
        g.drawFittedText(trouble.isNotEmpty() ? rysum::trText(trouble) : statusNow, statusArea.withHeight(update.isVisible() ? 18 : 40), juce::Justification::topLeft, 2);
        g.setColour(col::dim);
        g.setFont(A.sansFont(15.0f));
        g.drawFittedText(rysum::tr("Im Saal: gehen mit W A S D, umsehen mit gezogener Maus, springen mit der Leertaste, klatschen mit C. "
                           "Pfeifen: Q greift und tr\xc3\xa4gt, E st\xc3\xb6\xc3\x9ft sie weg, R ruft sie zur\xc3\xbc" "ck (wenn der Spieler es erlaubt)."),
                         keysArea.withTrimmedLeft(kLabel), juce::Justification::topLeft, 4);
    }

    void refresh()
    {
        const bool listening = proc.concert.role() == ConcertLink::Role::listener;
        if (listening && proc.concert.gaveUp())
        {
            // (a wrong password, another version, nobody there: back to the fields, saying why)
            trouble = proc.concert.status().upToFirstOccurrenceOf(u(" \xe2\x80\x93 Beenden"), false, false);
            proc.concert.stop();
            refresh();
            return;
        }
        if (listening && proc.concert.joined())
            entered = true;
        if (!listening)
        {
            if (entered)
                closeMic();
            entered = false;
        }
        mic.setButtonText(mic.getToggleState() ? rysum::tr("Mikrofon an") : rysum::tr("Mikrofon aus"));
        const bool lobbyNow = !entered && !lookAround && !immersive;
        if (lobbyNow != lobby)
        {
            lobby = lobbyNow;
            walk.setVisible(!lobby);
            for (auto *c : bar)
                c->setVisible(!immersive);
            nameField.setVisible(lobby);
            address.setVisible(lobby);
            password.setVisible(lobby);
            alone.setVisible(lobby);
            delay.setVisible(!lobby && !immersive);
            voice.setVisible(!lobby && !immersive);
            resized();
            repaint();
            if (!lobby)
                walk.grabKeyboardFocus();
        }
        update.setVisible(lobby && trouble.contains("Version"));
        join.setButtonText(listening ? (lobby ? rysum::tr("Abbrechen") : rysum::tr("Verlassen")) : (lobby ? rysum::tr("Eintreten") : rysum::tr("Zum Konzert")));
        const bool noSounds = proc.getLibrary() == nullptr && devices != nullptr && proc.getLoadStatus().startsWith("Samples-Ordner nicht gefunden");
        join.setEnabled(listening || !noSounds);
        address.setEnabled(!listening);
        password.setEnabled(!listening);
        juce::String s;
        if (proc.getLibrary() == nullptr)
        {
            // (the program started inside the zip: Windows unpacks only the program itself)
            const bool lost = devices != nullptr && proc.getLoadStatus().startsWith("Samples-Ordner nicht gefunden");
            s = lost ? rysum::tr("Die Kl\xc3\xa4nge fehlen: erst die ganze Zip-Datei entpacken, dann Rysum Konzert.exe aus dem entpackten Ordner starten.")
                     : rysum::trText(proc.getLoadStatus());
        }
        else if (listening)
        {
            s = rysum::trText(proc.concert.status());
            const auto who = proc.concert.talkingNames();
            const int hands = proc.concert.allowedHands();
            // (the line is short: who speaks, and whether one is heard oneself, goes before what the hands may do)
            if (hands > 0 && who.isEmpty() && !mic.getToggleState() && !proc.concert.voiceHeard())
                s << (hands == 1 ? rysum::tr("  \xc2\xb7  du darfst anklopfen") : rysum::tr("  \xc2\xb7  du darfst die Pfeifen bewegen (Q, E, R)"));
            if (proc.concert.voiceHeard())
                s << rysum::tr("  \xc2\xb7  der Spieler spricht");
            if (!who.isEmpty())
                s << u("  \xc2\xb7  ") << who.joinIntoString(", ") << rysum::tr(" spricht");
            if (mic.getToggleState())
                s << (!proc.concert.mayTalk() ? rysum::tr("  \xc2\xb7  der Spieler hat dein Mikrofon stumm gestellt")
                      : proc.concert.voiceGoesOut() ? rysum::tr("  \xc2\xb7  man h\xc3\xb6rt dich")
                                                    : rysum::tr("  \xc2\xb7  dein Mikrofon ist still"));
            if (trouble.isNotEmpty())
                s = trouble;
        }
        else
            s = lobby ? juce::String() : rysum::tr("Allein im Saal: WASD, Maus ziehen, Leertaste, I immersiv");
        if (s != statusNow)
        {
            statusNow = s;
            repaint(statusArea.expanded(2));
        }
    }

    void showAudioSettings()
    {
        if (devices == nullptr)
            return;
        auto sel = std::make_unique<juce::AudioDeviceSelectorComponent>(*devices, 0, 2, 2, 64, false, false, true, false);
        sel->setSize(520, 380);
        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned(sel.release());
        o.dialogTitle = rysum::tr("Audio");
        o.dialogBackgroundColour = col::panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = false;
        o.launchAsync();
    }
};

} // namespace rysum::ui::konzert
