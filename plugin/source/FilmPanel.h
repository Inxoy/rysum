#pragma once

#include "PluginProcessor.h"
#include "RecordFilm.h"
#include "Theme.h"

namespace rysum::ui
{
/** over the page "Aufnahme": what a film of the chosen recording shows and how it sounds, and how far it is */
class FilmPanel : public juce::Component, private juce::Timer
{
  public:
    explicit FilmPanel(RysumProcessor &);
    void paint(juce::Graphics &) override;
    void resized() override;
    void visibilityChanged() override;
    bool keyPressed(const juce::KeyPress &) override;
    void mouseDown(const juce::MouseEvent &) override;

    FilmSpec spec() const;
    std::function<void()> onClose;
    /** what the last film came to, in one line (also for the page) */
    juce::String message;
    bool bad = false;
    /** "Film 42 %, noch etwa 12 min" while one is made */
    static juce::String progressText(const RysumProcessor &);
    /** where the panel itself is; the rest is shade */
    juce::Rectangle<int> box() const;

  private:
    void timerCallback() override;
    void sync();
    void ask();
    juce::String about() const;

    RysumProcessor &proc;
    juce::ComboBox cameraBox, lookBox, roomBox, stateBox, soundBox, sizeBox, fpsBox;
    juce::TextEditor titleEdit;
    juce::TextButton partButton, startButton, closeButton, showButton;
    juce::Array<std::pair<juce::Rectangle<int>, juce::String>> labels;
    juce::Rectangle<int> aboutBox, stateLine;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File folder;
    bool wasBusy = false;
};
} // namespace rysum::ui
