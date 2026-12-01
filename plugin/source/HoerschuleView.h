#pragma once

#include "Hoerschule.h"
#include "PluginProcessor.h"
#include "Theme.h"

namespace rysum::ui
{
/** "Eigener Code": a participant builds their own code for the Gelernter Raum - bands with a direction
    where they are strongest, a moving notch for the height, the level difference. Every change is heard at
    once (output "Gelernter Raum", code "Datei"); Speichern writes Documents/Rysum/Hoerschule/Codes/<name>.json
    with the next version, so the logs tell the versions apart (an unsaved change logs as "-entwurf"). */
class CueCodeEditor : public juce::Component
{
public:
    explicit CueCodeEditor(RysumProcessor &);
    void resized() override;
    void paint(juce::Graphics &) override;
    /** the participant: their saved code is loaded when there is one */
    void setParticipant(const juce::String &name);
    /** the code in use, as the logs write it */
    juce::String logId() const;
    bool isDirty() const
    {
        return dirty;
    }
    bool save();
    void setFolderForTest(const juce::File &f)
    {
        folder = f;
    }
    void addBandForTest(float hz, float db, float az, float el)
    {
        rysum::CueFileDesign::Band b;
        b.hz = hz;
        b.db = db;
        b.az = az;
        b.el = el;
        design.bands.push_back(b);
        rebuildRows();
        changed();
    }
    int savedVersionForTest() const
    {
        return savedVersion;
    }

    /** the value bars: a plain filled bar with the value in it */
    struct BarLook : juce::LookAndFeel_V4
    {
        void drawLinearSlider(juce::Graphics &, int x, int y, int w, int h, float pos, float, float,
                              juce::Slider::SliderStyle, juce::Slider &) override;
        juce::Font getLabelFont(juce::Label &) override;
        juce::Label *createSliderTextBox(juce::Slider &) override;
    };
    static BarLook &barLook();

private:
    struct Row : juce::Component
    {
        juce::Slider hz, oct, db, az, el;
        juce::TextButton shape{"lin"}, del{"x"};
        std::function<void()> onChange, onDelete;
        Row();
        void resized() override;
    };
    void useTemplate(int t);
    void rebuildRows();
    void fromRows();
    void changed();
    void apply();
    void loadFile(const juce::File &f);

    RysumProcessor &proc;
    rysum::CueFileDesign design;
    juce::String participant;
    int savedVersion = 0;
    bool dirty = false, updating = false, constructing = true;
    juce::File folder = hoer::codeFolder();
    juce::ComboBox templ;
    juce::TextButton fresh{"Neu"}, load{juce::String::fromUTF8("Laden \xe2\x80\xa6")}, addBand{"+ Band"},
        saveButton{"Speichern"}, listen{juce::String::fromUTF8("Mit diesem Code h\xc3\xb6ren")},
        notchOn{juce::String::fromUTF8("Kerbe (H\xc3\xb6he)")};
    juce::Slider lr, nLow, nHigh, nDb, nOct, nElLow, nElHigh;
    std::vector<std::unique_ptr<Row>> rows;
    juce::Rectangle<int> idArea, headArea;
    std::unique_ptr<juce::FileChooser> chooser;
};

/** "Hoerschule": the page that trains and tests hearing the directions (Vorfuehren, Erkunden, Ueben, Test,
    Vergleich), see Hoerschule.h. Opened from the Klang page; the answer is clicked on the top view (the
    direction around) and the strip beside it (the height). Space = answer, R = hear again. The sounds are the
    organ's own pipes (or noise, or a tone), standing or travelling; participants can build their own code
    (tab "Eigener Code") and see the results by person and code (tab "Ergebnisse"). */
class HoerschuleView : public juce::Component, private juce::Timer
{
public:
    explicit HoerschuleView(RysumProcessor &);
    ~HoerschuleView() override;
    void paint(juce::Graphics &) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress &) override;
    void visibilityChanged() override;
    std::function<void()> onBack;

    // (the snapshot tool)
    void startForTest(int mode)
    {
        setMode(mode);
        start();
    }
    void answerForTest(hoer::Dir d)
    {
        answer = d;
        haveAz = haveEl = true;
        submit();
    }
    hoer::Dir truthForTest() const
    {
        return truth;
    }
    int trialsLogged() const
    {
        return logged;
    }
    int levelNow() const
    {
        return level;
    }
    void setLogFolderForTest(const juce::File &f)
    {
        logDir = f;
        code.setFolderForTest(f.getChildFile("Codes"));
        reloadStats();
    }
    void setParticipantForTest(const juce::String &n)
    {
        participant.setText(n, juce::sendNotificationSync);
        code.setParticipant(n);
    }
    void setStimulusForTest(int id)
    {
        stimulus.setSelectedId(id, juce::sendNotificationSync);
    }
    void setMovingForTest(bool on)
    {
        moving.setToggleState(on, juce::sendNotificationSync);
    }
    void showTabForTest(int t)
    {
        showTab(t);
    }
    CueCodeEditor &codeEditor()
    {
        return code;
    }
    bool isRunning() const
    {
        return running;
    }
    void stop();

private:
    void timerCallback() override;
    void setMode(int m);
    void showTab(int t);
    void start();
    void nextTrial();
    void play();
    void submit();
    void finishBlock();
    void reloadStats();
    juce::String outputName() const;
    void setOutput(int choice);
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseDoubleClick(const juce::MouseEvent &) override;
    void pick(juce::Point<float> p);
    juce::Point<float> onPad(hoer::Dir d) const;
    float stripY(float el) const;
    void paintResults(juce::Graphics &, juce::Rectangle<int>);
    /** the kind of sound for the next one: 0 noise, 1 tone, 2 a pipe (stimKey set) */
    int chooseStimulus();

    RysumProcessor &proc;
    juce::TextButton back{juce::String::fromUTF8("\xe2\x86\x90 Klang")};
    juce::Label participantLabel, positionLabel;
    juce::TextEditor participant, position;
    std::array<juce::TextButton, 3> tabs;
    int tab = 0;
    std::array<juce::TextButton, hoer::kNumModes> modeButtons;
    juce::ComboBox stimulus;
    juce::TextButton moving{"bewegt"};
    juce::TextButton startButton{"Start"}, replayButton{"Nochmal (R)"}, answerButton{"Antworten (Leertaste)"};
    juce::TextButton onlyMe{"nur diese Person"};
    CueCodeEditor code;
    juce::Rectangle<int> padArea, stripArea, infoArea, sideArea, titleArea, tabArea, textArea;

    enum Phase
    {
        Idle,
        Waiting, // (Vergleich: the output is switched, its decoder being made)
        Asking,  // a sound played, the answer awaited
        Feedback,
        Pause
    };
    int mode = hoer::Practice, level = 0, phase = Idle;
    bool running = false, haveAz = false, haveEl = false, dragging = false;
    hoer::Dir truth, answer, now; // (now: where the sound is while it travels)
    hoer::Path path;
    bool pathOn = false;
    float gainDb = 0.0f;
    int stimKind = 0, stimKey = 60, trialNo = 0, blockTrials = 0, logged = 0;
    double soundAt = 0.0, phaseUntil = 0.0, lastDrag = 0.0, exploreT = 0.0;
    std::vector<bool> recent; // Ueben: right / wrong at the level now
    juce::String session, message, lastResult;
    std::vector<int> compareOrder;
    int compareBlock = 0, outputBefore = -1;
    int showStep = 0;
    juce::Random rng;
    juce::File logDir = hoer::logFolder();
    std::vector<hoer::Trial> trials;
    std::vector<hoer::SessionStat> stats;
};
} // namespace rysum::ui
