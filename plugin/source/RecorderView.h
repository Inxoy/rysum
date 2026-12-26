#pragma once

#include "PluginProcessor.h"
#include "FilmPanel.h"
#include "Theme.h"

namespace rysum::ui
{
class RecorderView;

/** a recording over time: the ruler with the part chosen, the sound as a waveform, one lane of notes per track */
class RecTimeline : public juce::Component, public juce::TooltipClient
{
  public:
    explicit RecTimeline(RecorderView &o) : owner(o) {}
    void paint(juce::Graphics &) override;
    void mouseDown(const juce::MouseEvent &) override;
    void mouseDrag(const juce::MouseEvent &) override;
    void mouseUp(const juce::MouseEvent &) override;
    void mouseMove(const juce::MouseEvent &) override;
    void mouseDoubleClick(const juce::MouseEvent &) override;
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &) override;
    juce::String getTooltip() override;

    double viewStart = 0.0, viewLen = 10.0; // seconds
    void zoom(double factor, double aroundSeconds);
    void showAll();
    /** a new position: only the strips it left and entered are drawn */
    void positionMoved();
    void dirty()
    {
        layerDirty = true;
        repaint();
    }

  private:
    friend class RecorderView;
    static constexpr int kHeadW = 138, kBandH = 14, kRulerH = 40;
    RecorderView &owner;
    juce::Image layer; // all but the position line
    float layerScale = 0.0f;
    bool layerDirty = true;
    float lastX = -1.0f;
    enum class Drag
    {
        none,
        seek,
        partA,
        partB,
        partNew
    } drag = Drag::none;
    double dragFrom = 0.0;
    int64_t partFrom = 0, partTo = 0; // while it is dragged
    float xOf(double seconds) const;
    double secondsOf(float x) const;
    double lengthSeconds() const;
    juce::Rectangle<int> laneRect(int lane) const; // 0: the sound, then the tracks
    int numTracks() const;
    juce::Rectangle<int> trackButton(int track, int which) const; // 0: on, 1: menu
    void draw(juce::Graphics &);
    void drawRuler(juce::Graphics &, juce::Rectangle<int>);
    void drawSound(juce::Graphics &, juce::Rectangle<int>);
    void drawNotes(juce::Graphics &, juce::Rectangle<int>, const std::vector<RecEvent> &, bool on);
    Drag edgeAt(juce::Point<float>) const;
};

/** the page "Aufnahme": record what is played as notes and sound, hear and trim it, export it */
class RecorderView : public juce::Component, private juce::Timer, private juce::ListBoxModel
{
  public:
    explicit RecorderView(RysumProcessor &);
    ~RecorderView() override;
    void paint(juce::Graphics &) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress &) override;
    void visibilityChanged() override;
    /** (the snapshot tool) the page as it is right now */
    void refreshNow() { timerCallback(); }
    void openFilm(bool open);
    FilmPanel &filmPanel() { return filmBox; }
    ExportSpec spec() const;

  private:
    friend class RecTimeline;
    RysumProcessor &proc;
    Recorder &rec() { return proc.recorder; }
    const Recorder &rec() const { return proc.recorder; }

    void timerCallback() override;
    void sync();
    // the list
    int getNumRows() override;
    void paintListBoxItem(int row, juce::Graphics &, int w, int h, bool selected) override;
    void listBoxItemClicked(int row, const juce::MouseEvent &) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent &) override;
    void selectedRowsChanged(int row) override;
    void deleteKeyPressed(int row) override;
    juce::String getTooltipForRow(int row) override;
    std::shared_ptr<Recording> rowRecording(int row);

    void startRecording(bool overdub);
    void showDelayMenu();
    void askRename();
    void askTrackName(int track);
    void removeCurrent();
    void showTrackMenu(int track);
    void askExport();
    void showError(const juce::String &title, const juce::String &message);
    juce::String describeExport() const;
    juce::String hint() const;
    juce::String formatText(const Recording &) const;
    static juce::String timeText(double seconds, bool tenths);

    RecTimeline timeline{*this};
    juce::ListBox listBox;
    juce::Rectangle<int> titleBox, listTitle, clockBox, playBox, notesBox, exportBox, hintBox, infoBox;
    juce::Array<int> barSeps;
    juce::TextButton recButton, overButton{"+ Dazuspielen"}, delayButton{juce::String::fromUTF8("\xe2\x96\xbe")}, homeButton{juce::String::fromUTF8("|\xe2\x97\x80")},
        playButton{juce::String::fromUTF8("\xe2\x96\xb6")}, stopButton{juce::String::fromUTF8("\xe2\x96\xa0")}, loopButton{"Schleife"},
        metroButton{"Metronom"}, undoButton{juce::String::fromUTF8("R\xc3\xbc" "ckg\xc3\xa4ngig")}, zoomIn{"+"},
        zoomOut{juce::String::fromUTF8("\xe2\x88\x92")}, zoomAll{"Alles"};
    juce::TextButton renameButton{"Umbenennen"}, deleteButton{juce::String::fromUTF8("L\xc3\xb6schen")}, folderButton{"Ordner"};
    juce::TextButton notesButton{"Noten durch die Orgel"}, soundButton{"Aufgenommener Ton"}, controlsButton{"Regler mitspielen"},
        stateButton{"Klang von damals"};
    juce::ComboBox startBox, beatsBox, gridBox, strengthBox;
    juce::TextButton quantButton{"Quantisieren"};
    juce::ComboBox sourceBox, formatBox, rateBox, levelBox;
    juce::TextButton partButton{"Nur Auswahl"}, exportButton{juce::String::fromUTF8("Exportieren \xe2\x80\xa6")}, filmButton{juce::String::fromUTF8("Film \xe2\x80\xa6")};
    ParamRow tempoRow;
    FilmPanel filmBox{proc};
    bool filmWas = false;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File lastExportFolder;
    juce::String exportMessage;
    bool exportBad = false;
    int shownVersion = -1;
    int blink = 0;
    std::weak_ptr<Recording> shownRecording;
};
} // namespace rysum::ui
