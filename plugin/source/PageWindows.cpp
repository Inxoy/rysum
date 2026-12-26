#include "PageWindows.h"
#include "PluginEditor.h"

namespace rysum::ui
{
static constexpr int kDesignW = 1280, kDesignH = 720;

void fitContent(juce::Component &content, juce::Rectangle<int> area)
{
    const float s = juce::jmin((float)area.getWidth() / (float)kDesignW, (float)area.getHeight() / (float)kDesignH);
    if (s <= 0.0f)
        return;
    content.setTransform(juce::AffineTransform::scale(s).translated(
        (float)area.getX() + 0.5f * ((float)area.getWidth() - s * (float)kDesignW),
        (float)area.getY() + 0.5f * ((float)area.getHeight() - s * (float)kDesignH)));
    content.setBounds(0, 0, kDesignW, kDesignH);
}

const std::vector<int> &PageWindows::pages()
{
    static const std::vector<int> p{0, 3, 4, 5, 9, 2, 1, 8, 13, 11, 7};
    return p;
}

juce::String PageWindows::pageName(int page)
{
    switch (page)
    {
    case 0: return rysum::tr("Spieltisch");
    case 1: return rysum::tr("Raum");
    case 2: return rysum::tr("Saal");
    case 3: return rysum::tr("Klang");
    case 4: return rysum::tr("Effekte");
    case 5: return rysum::tr("Modulation");
    case 6: return "Orgel";
    case 7: return rysum::tr("Lautsprecher");
    case 8: return rysum::tr("3D-Saal");
    case 9: return rysum::tr("Verlauf");
    case 10: return rysum::tr("H\xc3\xb6rschule");
    case 11: return rysum::tr("Hex-Tastatur");
    case 13: return rysum::tr("Aufnahme");
    default: return "Rysum";
    }
}

bool PageWindows::runsOnce(int page) { return page == 8 || page == 9 || page == 10 || page == 11 || page == 13; }

std::vector<juce::Rectangle<int>> PageWindows::cells(const std::vector<juce::Rectangle<int>> &areas, int n)
{
    std::vector<juce::Rectangle<int>> out;
    const int m = (int)areas.size();
    for (int a = 0, left = n; a < m; ++a)
    {
        const int k = (left + (m - a) - 1) / (m - a); // (the first ones take what does not divide)
        left -= k;
        if (k <= 0)
            continue;
        const auto r = areas[(size_t)a];
        int cols = 1;
        float best = 0.0f;
        for (int c = 1; c <= k; ++c)
        {
            const int rows = (k + c - 1) / c;
            const float s = juce::jmin((float)r.getWidth() / (float)c / 16.0f, (float)r.getHeight() / (float)rows / 9.0f);
            if (s > best * 1.001f)
            {
                best = s;
                cols = c;
            }
        }
        const int rows = (k + cols - 1) / cols;
        for (int i = 0; i < k; ++i)
        {
            const int c = i % cols, w = i / cols;
            const int x0 = r.getWidth() * c / cols, x1 = r.getWidth() * (c + 1) / cols;
            const int y0 = r.getHeight() * w / rows, y1 = r.getHeight() * (w + 1) / rows;
            out.push_back({r.getX() + x0, r.getY() + y0, x1 - x0, y1 - y0});
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
class PageWindows::Window : public juce::DocumentWindow
{
public:
    Window(PageWindows &o, const Place &p)
        : juce::DocumentWindow("Rysum", col::bg, juce::DocumentWindow::allButtons, false), owner(o)
    {
        setLookAndFeel(&owner.lnf.get());
        setUsingNativeTitleBar(true);
        setResizable(true, false);
        setResizeLimits(360, 200, 16384, 16384);
        setContentNonOwned(&holder, false);
        make(p.page);
        setBounds(p.bounds);
        if (!owner.offDesktop)
        {
            addToDesktop();
            setVisible(true);
            place(p.bounds);
        }
    }
    ~Window() override
    {
        full.reset();
        holder.removeAllChildren();
        content->releaseComputerKeys();
        content->setLookAndFeel(nullptr);
        content.reset();
        clearContentComponent();
        setLookAndFeel(nullptr);
    }
    /** the window with its title bar and frame (JUCE's bounds are without them) */
    void place(juce::Rectangle<int> outer)
    {
        if (auto *p = getPeer())
            setBounds(p->getFrameSize().subtractedFrom(outer));
        else
            setBounds(outer);
    }
    juce::Rectangle<int> outer() const
    {
        auto *p = getPeer();
        return p != nullptr ? p->getFrameSize().addedTo(getBounds()) : getBounds();
    }
    void make(int page)
    {
        auto *parent = content != nullptr ? content->getParentComponent() : &holder;
        if (content != nullptr)
        {
            content->releaseComputerKeys();
            parent->removeChildComponent(content.get());
            content->setLookAndFeel(nullptr);
            content.reset();
        }
        content = std::make_unique<RysumContent>(owner.proc, true);
        content->setLookAndFeel(&owner.lnf.get());
        const juce::Component::SafePointer<Window> safe(this);
        content->onToggleFullscreen = [safe]
        {
            juce::MessageManager::callAsync([safe]
                                            {
                                                if (safe != nullptr)
                                                    safe->toggleFull();
                                            });
        };
        content->onLanguageChanged = [this] { owner.mainContent()->onLanguageChanged(); };
        content->pageWindows = &owner;
        parent->addAndMakeVisible(*content, 0);
        fitContent(*content, parent->getLocalBounds());
        content->setFullscreenShown(full != nullptr);
        content->showView(page);
        named = -1;
        nameIt();
    }
    void nameIt()
    {
        if (content->currentView() == named)
            return;
        named = content->currentView();
        setName(pageName(named) + juce::String::fromUTF8(" \xe2\x80\x93 Rysum"));
    }
    void toggleFull(int screen = -1)
    {
        content->releaseComputerKeys();
        if (full != nullptr)
        {
            auto old = std::move(full);
            holder.addAndMakeVisible(*content);
            fitContent(*content, holder.getLocalBounds());
            old.reset();
            content->setFullscreenShown(false);
            if (!owner.offDesktop)
            {
                setVisible(true);
                toFront(true);
            }
            content->grabKeyboardFocus();
            return;
        }
        const auto &ds = juce::Desktop::getInstance().getDisplays();
        const auto *d = juce::isPositiveAndBelow(screen, ds.displays.size()) ? &ds.displays.getReference(screen)
                                                                            : ds.getDisplayForRect(getBounds());
        if (d == nullptr)
            return;
        const juce::Component::SafePointer<Window> safe(this);
        full = std::make_unique<ScreenWindow>([safe]
                                              {
                                                  juce::MessageManager::callAsync([safe]
                                                                                  {
                                                                                      if (safe != nullptr && safe->full != nullptr)
                                                                                          safe->toggleFull();
                                                                                  });
                                              });
        full->setLookAndFeel(&owner.lnf.get());
        full->setName(getName());
        full->addAndMakeVisible(*content);
        if (!owner.offDesktop)
            full->addToDesktop(juce::ComponentPeer::windowAppearsOnTaskbar);
        full->setBounds(d->totalArea);
        full->setVisible(true);
        content->setFullscreenShown(true);
        if (!owner.offDesktop)
        {
            // (borderless over the whole screen; JUCE's kiosk mode knows only one window, the main one's)
            setVisible(false);
            full->toFront(true);
        }
        content->grabKeyboardFocus();
    }
    void raise()
    {
        if (owner.offDesktop)
            return;
        if (full != nullptr)
            full->toFront(true);
        else
        {
            if (isMinimised())
                setMinimised(false);
            toFront(true);
        }
        content->grabKeyboardFocus();
    }
    void closeButtonPressed() override
    {
        // (deferred: the window is still handling the click)
        juce::MessageManager::callAsync(
            [safe = juce::Component::SafePointer<Window>(this)]
            {
                if (safe != nullptr)
                    safe->owner.close(safe.getComponent());
            });
    }

    PageWindows &owner;
    struct Holder : juce::Component
    {
        void paint(juce::Graphics &g) override { g.fillAll(col::bg); }
        void resized() override
        {
            for (auto *c : getChildren())
                if (dynamic_cast<juce::TooltipWindow *>(c) == nullptr)
                    fitContent(*c, getLocalBounds());
        }
        juce::TooltipWindow tips{this, 600};
    } holder;
    std::unique_ptr<RysumContent> content;
    std::unique_ptr<ScreenWindow> full;
    int named = -1;
};

// ---------------------------------------------------------------------------
PageWindows::PageWindows(RysumProcessor &p, std::function<RysumContent *()> c, std::function<juce::Component *()> w)
    : proc(p), mainContent(std::move(c)), mainWindow(std::move(w))
{
}

PageWindows::~PageWindows() { windows.clear(); } // (what is open stays noted: it opens again at the next start)

RysumContent *PageWindows::content(int i) const { return windows[(size_t)i]->content.get(); }

PageWindows::Window *PageWindows::showing(int page) const
{
    for (auto &w : windows)
        if (w->content->currentView() == page)
            return w.get();
    return nullptr;
}

void PageWindows::takeFromMain(int page)
{
    auto *m = mainContent();
    if (m != nullptr && runsOnce(page) && m->currentView() == page)
        m->showView(page == 8 ? 2 : page == 10 || page == 11 ? 3 : 0);
}

juce::Rectangle<int> PageWindows::freePlace() const
{
    const auto &ds = juce::Desktop::getInstance().getDisplays();
    auto *top = mainWindow();
    const auto *mine = top != nullptr ? ds.getDisplayForRect(top->getScreenBounds()) : ds.getPrimaryDisplay();
    // a screen without a window of ours, else beside the others
    for (const auto &d : ds.displays)
    {
        bool taken = &d == mine;
        for (auto &w : windows)
            taken = taken || d.totalArea.contains((w->full != nullptr ? w->full->getBounds() : w->getBounds()).getCentre());
        if (!taken)
        {
            const auto a = d.userArea;
            const int w = juce::jmin(a.getWidth() * 9 / 10, a.getHeight() * 8 / 10 * 16 / 9);
            return a.withSizeKeepingCentre(w, w * 9 / 16 + 30);
        }
    }
    const auto *d = mine != nullptr ? mine : ds.getPrimaryDisplay();
    const auto a = d != nullptr ? d->userArea : juce::Rectangle<int>(0, 0, 1280, 720);
    const int w = juce::jmax(480, a.getWidth() / 2), n = (int)windows.size() % 8;
    return juce::Rectangle<int>(a.getX() + 40 + 36 * n, a.getY() + 40 + 36 * n, w, w * 9 / 16 + 30).constrainedWithin(a);
}

RysumContent *PageWindows::open(const Place &p)
{
    if (auto *w = showing(p.page))
    {
        w->raise();
        if (p.full && w->full == nullptr)
            w->toggleFull(p.screen);
        return w->content.get();
    }
    takeFromMain(p.page);
    auto q = p;
    // (never where no screen is any more)
    bool seen = false;
    for (const auto &d : juce::Desktop::getInstance().getDisplays().displays)
    {
        const auto in = d.userArea.getIntersection(q.bounds);
        seen = seen || (in.getWidth() > 120 && in.getHeight() > 60);
    }
    if (q.bounds.isEmpty() || !seen)
        q.bounds = freePlace();
    windows.push_back(std::make_unique<Window>(*this, q));
    auto *w = windows.back().get();
    if (q.full)
        w->toggleFull(q.screen);
    else
        w->raise();
    return w->content.get();
}

void PageWindows::showAllPages()
{
    const auto &ds = juce::Desktop::getInstance().getDisplays();
    auto *top = mainWindow();
    const auto *mine = top != nullptr ? ds.getDisplayForRect(top->getScreenBounds()) : ds.getPrimaryDisplay();
    std::vector<juce::Rectangle<int>> areas;
    for (const auto &d : ds.displays)
        if (&d != mine)
            areas.push_back(d.userArea);
    if (areas.empty() && mine != nullptr)
        areas.push_back(mine->userArea);
    std::vector<int> want;
    for (int p : {0, 3, 4, 5, 9, 2, 1, 8, 13})
        if (mainContent() == nullptr || mainContent()->currentView() != p)
            want.push_back(p);
    // the windows there are go to the pages first, so that none is closed and none doubled
    const auto at = cells(areas, (int)want.size());
    for (size_t i = 0; i < want.size() && i < at.size(); ++i)
    {
        if (auto *w = showing(want[i]))
        {
            if (w->full != nullptr)
                w->toggleFull();
            w->place(at[i]);
            w->raise();
        }
        else
        {
            Place p;
            p.page = want[i];
            p.bounds = at[i];
            open(p);
        }
    }
    if (top != nullptr && !offDesktop)
        top->toFront(true);
}

void PageWindows::immersiveOn(int screen)
{
    auto *old = showing(8);
    if (old != nullptr && old->full != nullptr)
        old->toggleFull(); // (it may be on another screen)
    Place p;
    p.page = 8;
    p.full = true;
    p.screen = screen;
    if (auto *c = open(p); c != nullptr && !offDesktop)
        juce::Timer::callAfterDelay(400, [safe = juce::Component::SafePointer<RysumContent>(c)]
                                    {
                                        if (safe != nullptr)
                                            safe->beImmersive();
                                    });
}

void PageWindows::close(Window *w)
{
    for (size_t i = 0; i < windows.size(); ++i)
        if (windows[i].get() == w)
        {
            windows.erase(windows.begin() + (long)i);
            break;
        }
    save();
}

void PageWindows::closeAll()
{
    windows.clear();
    save();
}

bool PageWindows::raiseOther(int page, RysumContent *asking)
{
    if (!runsOnce(page))
        return false;
    if (auto *w = showing(page); w != nullptr && w->content.get() != asking)
    {
        w->raise();
        return true;
    }
    if (auto *m = mainContent(); m != nullptr && m != asking && m->currentView() == page)
    {
        if (auto *top = m->getTopLevelComponent(); top != nullptr && !offDesktop)
            top->toFront(true);
        return true;
    }
    return false;
}

void PageWindows::tick()
{
    if (windows.empty() && savedText.isEmpty())
        return;
    // (the window in use 30 times a second; the others the more seldom the more there are, each in its turn, so that the
    //  main window and the one in use stay fluent. What changes a page - a control moved - is drawn at once anyway)
    ++ticks;
    const int n = (int)windows.size(), rest = juce::jlimit(2, 12, 2 * n);
    for (int i = 0; i < n; ++i)
    {
        auto &w = *windows[(size_t)i];
        const bool used = w.content->hasKeyboardFocus(true) || w.content->isMouseOverOrDragging(true);
        if ((ticks + i) % (used ? 2 : rest) != 0)
            continue;
        w.nameIt();
        if (w.content->isShowing() && !w.isMinimised())
            w.content->tick();
    }
    if (ticks % 120 == 0)
        save();
}

void PageWindows::rebuild()
{
    for (auto &w : windows)
    {
        w->make(w->content->currentView());
    }
}

juce::Button *PageWindows::shownButton(const juce::String &path) const
{
    for (auto &w : windows)
        if (auto *b = findButton(*w->content, path))
            if (b->isShowing() || (offDesktop && b->isVisible() && b->getParentComponent()->isVisible()))
                return b;
    return nullptr;
}

void PageWindows::showMenu(juce::Component &target, RysumContent *from)
{
    juce::PopupMenu m;
    const auto &ds = juce::Desktop::getInstance().getDisplays().displays;
    m.addSectionHeader(rysum::tr("Seite in eigenem Fenster"));
    for (int p : pages())
        m.addItem(100 + p, pageName(p), true, showing(p) != nullptr);
    m.addSeparator();
    m.addItem(1, rysum::tr("Alle Seiten zeigen, \xc3\xbc" "ber die Bildschirme verteilt"));
    if (ds.size() > 1)
        for (int i = 0; i < ds.size(); ++i)
            m.addItem(200 + i, rysum::tr("3D-Saal immersiv auf Bildschirm ") + juce::String(i + 1) + "  (" + juce::String(ds[i].totalArea.getWidth()) +
                                   juce::String::fromUTF8(" \xc3\x97 ") + juce::String(ds[i].totalArea.getHeight()) + ")");
    m.addSeparator();
    m.addItem(2, rysum::tr("Alle weiteren Fenster schlie\xc3\x9f" "en"), !windows.empty());
    if (juce::JUCEApplicationBase::isStandaloneApp())
        m.addItem(3, rysum::tr("Beim n\xc3\xa4" "chsten Start wieder \xc3\xb6" "ffnen"), true, reopen);
    juce::ignoreUnused(from);
    // (the editor may close while the menu is open: it owns this and the main interface together)
    juce::Component::SafePointer<RysumContent> safe(mainContent());
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target),
                    [this, safe](int r)
                    {
                        if (safe == nullptr || r <= 0)
                            return;
                        if (r == 1)
                            showAllPages();
                        else if (r == 2)
                            juce::MessageManager::callAsync([this, safe]
                                                            {
                                                                if (safe != nullptr)
                                                                    closeAll(); // (the menu may belong to one of them)
                                                            });
                        else if (r == 3)
                        {
                            reopen = !reopen;
                            save();
                        }
                        else if (r >= 200)
                            immersiveOn(r - 200);
                        else if (r >= 100)
                        {
                            Place p;
                            p.page = r - 100;
                            open(p);
                        }
                    });
}

// ---------------------------------------------------------------------------
juce::File PageWindows::file()
{
    return RysumProcessor::getPatchFolder().getParentDirectory().getChildFile("Fenster-Seiten.xml");
}

juce::ValueTree PageWindows::layout() const
{
    juce::ValueTree t("RysumSeiten");
    t.setProperty("reopen", reopen, nullptr);
    for (auto &w : windows)
    {
        juce::ValueTree c("FENSTER");
        c.setProperty("page", w->content->currentView(), nullptr);
        c.setProperty("bounds", w->outer().toString(), nullptr);
        if (w->full != nullptr)
        {
            c.setProperty("full", w->full->getBounds().toString(), nullptr);
            c.setProperty("immersive", w->content->isImmersive(), nullptr);
        }
        t.addChild(c, -1, nullptr);
    }
    return t;
}

void PageWindows::restore(const juce::ValueTree &t)
{
    for (const auto &c : t)
    {
        Place p;
        p.page = (int)c["page"];
        if (p.page != 10 && std::find(pages().begin(), pages().end(), p.page) == pages().end() && p.page != 6)
            continue;
        p.bounds = juce::Rectangle<int>::fromString(c["bounds"].toString());
        if (c.hasProperty("full"))
        {
            // (only on a screen that is still there)
            const auto f = juce::Rectangle<int>::fromString(c["full"].toString());
            const auto &ds = juce::Desktop::getInstance().getDisplays().displays;
            for (int i = 0; i < ds.size(); ++i)
                if (ds[i].totalArea == f)
                {
                    p.full = true;
                    p.screen = i;
                }
        }
        if (p.full && (bool)c["immersive"] && p.page == 8)
            immersiveOn(p.screen);
        else if (p.page != 9 || showing(9) == nullptr)
            open(p);
    }
}

void PageWindows::restoreAtStart()
{
    mayTouchFile = !offDesktop && juce::JUCEApplicationBase::isStandaloneApp();
    if (!mayTouchFile)
        return;
    if (auto xml = juce::parseXML(file()))
    {
        const auto t = juce::ValueTree::fromXml(*xml);
        reopen = (bool)t.getProperty("reopen", true);
        savedText = xml->toString();
        if (reopen && t.getNumChildren() > 0)
        {
            restore(t);
            // (the keyboard and the pointer belong to the main window at the start, also when a 3D view went immersive)
            juce::Timer::callAfterDelay(1200, [safe = juce::Component::SafePointer<juce::Component>(mainWindow())]
                                        {
                                            if (safe != nullptr)
                                                safe->toFront(true);
                                        });
        }
    }
}

void PageWindows::save()
{
    if (!mayTouchFile)
        return;
    const auto xml = layout().createXml();
    const auto text = xml->toString();
    if (text == savedText || (savedText.isEmpty() && windows.empty() && reopen))
        return;
    savedText = text;
    file().getParentDirectory().createDirectory();
    xml->writeTo(file());
}
} // namespace rysum::ui
