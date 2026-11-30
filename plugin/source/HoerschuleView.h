#pragma once

#include "Hoerschule.h"
#include "PluginProcessor.h"
#include "Theme.h"

namespace rysum::ui
{
/** "Hoerschule": the page that trains and tests hearing the directions (Vorfuehren, Ueben, Test,
    Vergleich), see Hoerschule.h. Opened from the Klang page; the answer is clicked on the top view (the
    direction around) and the strip beside it (the height). Space = answer, R = hear again. */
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
        reloadStats();
    }
    bool isRunning() const
    {
        return running;
    }
    void stop();

private:
    void timerCallback() override;
    void setMode(int m);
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
    void mouseDoubleClick(const juce::MouseEvent &) override;
    void pick(juce::Point<float> p);
    juce::Point<float> onPad(hoer::Dir d) const;
    float stripY(float el) const;

    RysumProcessor &proc;
    juce::TextButton back{juce::String::fromUTF8("\xe2\x86\x90 Klang")};
    std::array<juce::TextButton, hoer::kNumModes> modeButtons;
    juce::ComboBox stimulus;
    juce::Label positionLabel;
    juce::TextEditor position;
    juce::TextButton startButton{"Start"}, replayButton{"Nochmal (R)"}, answerButton{"Antworten (Leertaste)"};
    juce::Rectangle<int> padArea, stripArea, infoArea, chartArea, sideArea, titleArea;

    enum Phase
    {
        Idle,
        Waiting, // (Vergleich: the output is switched, its decoder being made)
        Asking,  // a sound played, the answer awaited
        Feedback,
        Pause
    };
    int mode = hoer::Practice, level = 0, phase = Idle;
    bool running = false, haveAz = false, haveEl = false;
    hoer::Dir truth, answer;
    float gainDb = 0.0f;
    int stimKind = 0, stimKey = 60, trialNo = 0, blockTrials = 0, logged = 0;
    double soundAt = 0.0, phaseUntil = 0.0;
    std::vector<bool> recent; // Ueben: right / wrong at the level now
    juce::String session, message, lastResult;
    // Vergleich: the outputs in their order, the block now, the output before
    std::vector<int> compareOrder;
    int compareBlock = 0, outputBefore = -1;
    int showStep = 0;
    juce::Random rng;
    juce::File logDir = hoer::logFolder();
    std::vector<hoer::SessionStat> stats;
};
} // namespace rysum::ui
