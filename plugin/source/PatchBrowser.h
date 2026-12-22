// The patch browser: every patch by theme, with a search, favourites and a few words about each. It lies over the page
// under the top bar; a click loads, so one can play while looking.
#pragma once
#include "PluginProcessor.h"
#include "Theme.h"
#include <map>
#include <set>

namespace rysum::ui
{
class PatchBrowser : public juce::Component, private juce::KeyListener
{
public:
    explicit PatchBrowser(RysumProcessor &);
    ~PatchBrowser() override;
    void open();
    void close();
    void paint(juce::Graphics &) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent &) override;
    bool keyPressed(const juce::KeyPress &) override;
    void visibilityChanged() override;
    /** from the editor's timer: another patch was loaded or saved */
    void refresh();
    std::function<void()> onClose, onSave, onReset, onConcert;

    // (for the tests)
    void searchForTest(const juce::String &t)
    {
        search.setText(t, false);
        filter();
    }
    void themeForTest(int t) { chooseTheme(t); }
    juce::StringArray shownForTest() const;
    void clickForTest(int row) { choose(row, true); }
    void starForTest(int row);
    static bool isFavourite(const juce::String &name);

private:
    struct Entry
    {
        juce::File file;
        juce::String name, theme, text, needle; // (needle: what the search looks through, lower case)
        bool archive = false;
    };
    struct Facts
    {
        juce::String stops, hands, room;
    };
    struct Rows : juce::ListBoxModel
    {
        Rows(PatchBrowser &b, bool t) : owner(b), themes(t) {}
        int getNumRows() override;
        void paintListBoxItem(int row, juce::Graphics &, int w, int h, bool selected) override;
        void listBoxItemClicked(int row, const juce::MouseEvent &) override;
        void listBoxItemDoubleClicked(int row, const juce::MouseEvent &) override;
        void returnKeyPressed(int) override { owner.close(); }
        void selectedRowsChanged(int row) override;
        juce::String getTooltipForRow(int) override { return {}; }
        PatchBrowser &owner;
        const bool themes;
    };
    bool keyPressed(const juce::KeyPress &, juce::Component *) override;
    void readAll();
    void filter();
    void chooseTheme(int t);
    void choose(int row, bool load);
    void toggleStar(const juce::String &name);
    const Facts &factsOf(const Entry &);
    static juce::File favouritesFile();
    void readFavourites();

    RysumProcessor &proc;
    std::vector<Entry> all;
    std::vector<int> shown;                                    // -> all
    std::vector<std::pair<juce::String, int>> themes;          // name as shown, how many
    juce::StringArray favourites;
    std::map<juce::String, Facts> facts;
    int theme = 0, seenVersion = -1;
    bool quiet = false;                                        // (a selection made by the program loads nothing)
    juce::Rectangle<int> panel, about;
    juce::TextEditor search;
    Rows themeRows{*this, true}, patchRows{*this, false};
    juce::ListBox themeList{{}, &themeRows}, patchList{{}, &patchRows};
    juce::TextButton saveButton, folderButton, resetButton, concertButton, closeButton;
};
} // namespace rysum::ui
