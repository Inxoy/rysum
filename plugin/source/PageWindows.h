#pragma once

#include "PluginProcessor.h"
#include "Theme.h"

class RysumContent;

namespace rysum::ui
{
/** Further windows of the same organ, each with the whole interface on a page of its own: on other screens, side by
    side, full screen or as the immersive 3D view. All of them show and move the one processor. Pages that must not
    run twice (the 3D view: one listener; Verlauf, Aufnahme, Hoerschule, the hexagonal keyboard) are open in one
    window at a time: asking for one elsewhere brings that window to the front. */
class PageWindows
{
public:
    /** 'mainContent' and 'mainWindow': the editor's own interface and window (they may change or be none) */
    PageWindows(RysumProcessor &, std::function<RysumContent *()> mainContent, std::function<juce::Component *()> mainWindow);
    ~PageWindows();

    struct Place
    {
        int page = 0;
        juce::Rectangle<int> bounds; // of the window on the desktop; empty = a free place is found
        bool full = false, immersive = false;
        int screen = -1; // full: on this screen (index among the displays), -1 = where its window is
    };
    /** a window with this page; one that shows it already comes to the front instead (nullptr: none could be made) */
    RysumContent *open(const Place &);
    /** every page in a window of its own, over the screens the main window is not on (one screen: beside it) */
    void showAllPages();
    /** the 3D view alone on a screen, without buttons or pointer */
    void immersiveOn(int screen);
    void closeAll();
    int count() const noexcept { return (int)windows.size(); }
    RysumContent *content(int i) const;

    /** a content asks to show a page that runs only once: true = another window has it and came to the front */
    bool raiseOther(int page, RysumContent *asking);
    /** from the editor's timer */
    void tick();
    /** the language changed: every interface anew, on its page */
    void rebuild();
    /** a MIDI button's button on screen, if a further window shows it (nullptr: none) */
    juce::Button *shownButton(const juce::String &path) const;
    /** the menu of the header's window button; 'from' is the content it was asked in */
    void showMenu(juce::Component &target, RysumContent *from);

    /** the windows open now, and opening them again (the standalone program does at its start, unless switched off) */
    juce::ValueTree layout() const;
    void restore(const juce::ValueTree &);
    void restoreAtStart();

    /** the pages in the order of the menu, and their names */
    static const std::vector<int> &pages();
    static juce::String pageName(int page);
    static bool runsOnce(int page);
    /** n cells as large as they go at 16:9, over these areas (each gets its share, as evenly as they come) */
    static std::vector<juce::Rectangle<int>> cells(const std::vector<juce::Rectangle<int>> &areas, int n);
    /** (tests) windows are made but not put on the desktop, and nothing is written */
    bool offDesktop = false;

private:
    class Window;
    RysumProcessor &proc;
    std::function<RysumContent *()> mainContent;
    std::function<juce::Component *()> mainWindow;
    std::vector<std::unique_ptr<Window>> windows;
    juce::SharedResourcePointer<LookAndFeel> lnf;
    juce::String savedText;
    juce::uint32 lastSave = 0;
    int ticks = 0;
    bool reopen = true, mayTouchFile = false;
    Window *showing(int page) const;
    /** the page leaves the main window (it goes to one of its own) */
    void takeFromMain(int page);
    juce::Rectangle<int> freePlace() const;
    void close(Window *);
    void save();
    static juce::File file();
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PageWindows)
};

/** the interface (1280 x 720) as large as an area allows, in its middle */
void fitContent(juce::Component &content, juce::Rectangle<int> area);

/** a borderless window over a whole screen that an interface moves into */
class ScreenWindow : public juce::Component
{
public:
    explicit ScreenWindow(std::function<void()> leaveIt) : leave(std::move(leaveIt))
    {
        setOpaque(true);
        setWantsKeyboardFocus(true);
        setName("Rysum");
    }
    void paint(juce::Graphics &g) override { g.fillAll(juce::Colours::black); }
    void resized() override
    {
        for (auto *c : getChildren())
            if (dynamic_cast<juce::TooltipWindow *>(c) == nullptr)
                fitContent(*c, getLocalBounds());
    }
    bool keyPressed(const juce::KeyPress &k) override
    {
        if (k != juce::KeyPress::escapeKey && k.getKeyCode() != juce::KeyPress::F11Key)
            return false;
        leave();
        return true;
    }
    void userTriedToCloseWindow() override { leave(); }

private:
    std::function<void()> leave;
    juce::TooltipWindow tips{this, 600};
};
} // namespace rysum::ui
