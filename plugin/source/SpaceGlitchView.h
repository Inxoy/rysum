#pragma once

#include "PluginProcessor.h"
#include "Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>
#include <vector>

namespace rysum::ui
{
/** "Raumglitch": its own window for the Raum-Aussetzer - when they come (at random, on the beat, on note attacks),
    how long and how hard, what they do (erase, turn, degrade) and to which Ambisonics channels and orders.
    Left the channels as a pyramid (one row per order, 2l+1 channels, ACN from left to right): a click
    picks a channel, a click on the row's number the whole order; what happens to each channel lights up live. */
class SpaceGlitchPanel : public juce::Component, public juce::TooltipClient, private juce::Timer
{
public:
    explicit SpaceGlitchPanel(RysumProcessor &p);
    ~SpaceGlitchPanel() override;

    void paint(juce::Graphics &g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &e) override;
    void mouseDrag(const juce::MouseEvent &e) override;
    void mouseMove(const juce::MouseEvent &e) override;
    juce::String getTooltip() override;

    /** tests: where a channel's cell is, and a row's number */
    juce::Rectangle<float> cellBounds(int acn) const;
    juce::Rectangle<float> orderLabelBounds(int order) const;

private:
    void timerCallback() override;
    int cellAt(juce::Point<float> p) const;
    int orderLabelAt(juce::Point<float> p) const;
    bool orderOn(int order) const;
    void setOrder(int order, bool on);
    void setMask(uint64_t m);

    RysumProcessor &proc;
    juce::Rectangle<int> pyramid, header, legend, dropHead, stillHead;
    std::vector<std::unique_ptr<ParamRow>> rows, stillRows;
    juce::ComboBox trigger, step;
    juce::Label triggerLabel, stepLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> triggerAtt, stepAtt;
    juce::TextButton allBtn, noneBtn, noWBtn, invertBtn;
    std::array<uint8_t, kMaxAmbiChannels> shown{};
    std::array<float, kMaxOrder + 1> shownAngle{};
    int shownOrder = -1;
    int dragPaint = -1; // a drag over the cells sets them all like the first one (1 on, 0 off)
    int hoverCell = -1, hoverOrder = -1;
    uint32_t frame = 0;
};

class SpaceGlitchWindow : public juce::DocumentWindow
{
public:
    explicit SpaceGlitchWindow(RysumProcessor &p);
    void closeButtonPressed() override
    {
        setVisible(false);
    }
};
} // namespace rysum::ui
