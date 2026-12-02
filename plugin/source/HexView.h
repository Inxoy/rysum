#pragma once

#include "HexLink.h"
#include "PluginProcessor.h"
#include "Theme.h"

#include <map>

namespace rysum::ui
{
/** "Hex-Tastatur" (view 11, opened from the Klang page's Stimmung box): the tuning on a hexagonal grid in
    the manner of Marc Sabat's Hexatone (PLAINSOUND). A hex x steps to the right and y down-right of the
    centre plays MIDI note root + x * rechts + y * rechts unten, so it sounds exactly what that note sounds
    in the tuning now (temperament, step tuning, Scala file, MTS-ESP); its colour is its scale degree's.
    Clicked or touched (several fingers at once) it plays like the computer keyboard; held notes from MIDI
    light up. A Lumatone or LinnStrument found at a MIDI output gets the same layout and colours (HexLink). */
class HexView : public juce::Component, private juce::Timer
{
public:
    explicit HexView(RysumProcessor &);
    ~HexView() override;
    void paint(juce::Graphics &) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void visibilityChanged() override;
    std::function<void()> onBack;

    // (the snapshot tool)
    juce::Point<float> hexCentreForTest(int x, int y) const
    {
        return hexCentre(x, y);
    }
    int noteAtPointForTest(juce::Point<float> p) const
    {
        const auto h = hexAt(p);
        return hex::noteAt(layout, h[0], h[1]);
    }
    void refreshForTest()
    {
        refresh(true);
    }
    void pressForTest(juce::Point<float> p)
    {
        press(99, p);
    }
    void releaseForTest()
    {
        release(99);
    }

private:
    void timerCallback() override;
    void refresh(bool force);
    juce::Point<float> hexCentre(int x, int y) const;
    std::array<int, 2> hexAt(juce::Point<float>) const;
    void press(int source, juce::Point<float> p);
    void release(int source);
    void releaseAll();
    void settingsChanged(); // the layout / colours changed: repaint, the controller follows
    void editColour(int degree, juce::Rectangle<int> where);
    void fillPorts();

    RysumProcessor &proc;
    juce::TextButton back{juce::String::fromUTF8("\xe2\x86\x90 Klang")};
    juce::ComboBox temperament;
    std::unique_ptr<juce::ParameterAttachment> temperamentAtt;
    juce::Slider rSlider, drSlider, rootSlider, sizeSlider, rotSlider;
    juce::TextButton standard{"Standard"}, autoColours{"Farben automatisch"};
    juce::ComboBox labels, device, port, colourBase;
    juce::TextButton presets{juce::String::fromUTF8("Hexatone \xe2\x80\xa6")};
    void showPresetMenu();
    /** a LinnStrument is the controller: the colours are drawn as its LEDs show them */
    bool linnLook() const;
    hex::Rgb shown(const RysumProcessor::HexNote &) const;
    /** a label: the HEJI accidentals (private use area, sharp / flat / natural) in the music font */
    static void drawLabel(juce::Graphics &, const juce::String &, juce::Rectangle<float>, float height);
    juce::TextButton sendButton{"Senden"}, autoSend{"nachsenden"}, linnGlide{"Gleiten"}, linnSnap{"Stufen"};
    juce::Rectangle<int> canvas, titleArea, layoutArea, colourTitle, swatchArea, ctlTitle, statusArea, infoArea;
    std::vector<std::pair<int, juce::Rectangle<int>>> swatches; // degree, place
    std::array<juce::Rectangle<int>, 5> rowLabels;

    RysumProcessor::HexNotes notes{};
    RysumProcessor::HexScale scale;
    hex::Layout layout;
    struct Touch
    {
        int note = -1, channel = 1, x = 0, y = 0;
    };
    std::map<int, Touch> touches;
    std::array<bool, 128> lit{};
    juce::StringArray portsShown;
    juce::String statusShown;
    int ticks = 0;
    bool updating = false;
};
} // namespace rysum::ui
