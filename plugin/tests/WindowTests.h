// The windows beside the main one (RYSUM_ONLY_FENSTER=1; with RYSUM_FENSTER_ECHT=1 also real ones on this computer's screens
// for some seconds).
#pragma once

#include "../source/PluginEditor.h"
#include <iostream>

static void pageWindowTests(RysumProcessor &proc, RysumEditor &editor, RysumContent &main, const juce::File &outDir)
{
    using rysum::ui::PageWindows;
    auto check = [](bool ok, const juce::String &what) { std::cout << (ok ? "ok   " : "FAIL ") << "windows: " << what << std::endl; };
    auto wait = [](int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); };
    auto shot = [&](juce::Component &c, const juce::String &name)
    {
        const auto img = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
        juce::FileOutputStream f(outDir.getChildFile(name));
        f.setPosition(0);
        f.truncate();
        juce::PNGImageFormat().writeImageToStream(img, f);
    };
    using R = juce::Rectangle<int>;
    // ---- how the pages are spread over the screens
    for (const auto &areas : std::vector<std::vector<R>>{{R(0, 0, 1536, 816)}, {R(0, 0, 1920, 1040)}, {R(1920, 0, 1920, 1040)}, {R(-2560, 0, 2560, 1400), R(1920, 0, 1080, 1880)}, {R(0, 0, 3840, 2100), R(3840, 0, 1920, 1040), R(-1920, 0, 1920, 1040)}})
        for (const int n : {1, 5, 8, 9})
        {
            const auto at = PageWindows::cells(areas, n);
            bool ok = (int)at.size() == n;
            for (size_t i = 0; i < at.size(); ++i)
            {
                bool in = false;
                for (const auto &a : areas)
                    in = in || a.contains(at[i]);
                ok = ok && in && at[i].getWidth() >= 360 && at[i].getHeight() >= 200;
                for (size_t k = 0; k < i; ++k)
                    ok = ok && !at[i].intersects(at[k]);
            }
            if (!ok || n == 8)
                check(ok, juce::String(n) + " pages on " + juce::String((int)areas.size()) + " screens: inside, none over another, the first " + (at.empty() ? juce::String("-") : at[0].toString()));
        }
    // ---- the pages, without real windows
    auto &w = editor.pageWindows();
    w.offDesktop = true;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    PageWindows::Place p;
    p.page = 4;
    p.bounds = {100, 100, 960, 560};
    auto *fx = w.open(p);
    std::cout << "one more window: " << juce::String(juce::Time::getMillisecondCounterHiRes() - t0, 0) << " ms" << std::endl;
    check(fx != nullptr && w.count() == 1 && fx->currentView() == 4 && main.currentView() == 0, "a page opens in a window of its own, the main one keeps its page");
    check(w.open(p) == fx && w.count() == 1, "asked for again it is the same window");
    main.showView(4);
    check(main.currentView() == 4, "an ordinary page may be shown twice");
    // both show the one parameter
    if (auto *m = proc.apvts.getParameter("master"))
    {
        const float was = m->getValue();
        m->setValueNotifyingHost(0.4f);
        main.showView(0);
        fx->showView(0);
        for (int i = 0; i < 4; ++i)
        {
            main.tick();
            w.tick();
        }
        wait(60);
        const auto a = main.createComponentSnapshot(R(0, 60, 1280, 600)), b = fx->createComponentSnapshot(R(0, 60, 1280, 600));
        int differ = 0;
        for (int y = 0; y < a.getHeight(); y += 3)
            for (int x = 0; x < a.getWidth(); x += 3)
                differ += a.getPixelAt(x, y) != b.getPixelAt(x, y) ? 1 : 0;
        check(differ < 1000, "the same page looks the same in both (" + juce::String(differ) + " of " + juce::String(a.getWidth() * a.getHeight() / 9) + " points differ)");
        m->setValueNotifyingHost(was);
        fx->showView(4);
    }
    // the 3D view: one at a time
    main.showView(8);
    check(proc.engine.viewWalkOn.load(), "the 3D view is on in the main window");
    p.page = 8;
    auto *walk = w.open(p);
    check(walk != nullptr && walk->currentView() == 8 && main.currentView() == 2 && proc.engine.viewWalkOn.load(), "opened in a window of its own it leaves the main one, and stays on");
    main.showView(8);
    check(main.currentView() == 2 && w.count() == 2, "asked for in the main window: the other one comes to the front, no second 3D view");
    fx->showView(9);
    main.showView(9);
    check(fx->currentView() == 9 && main.currentView() == 2, "the Verlauf is open once, too");
    fx->showView(4);
    // MIDI buttons reach the page wherever it is
    const juce::String immersive = [&]
    {
        std::function<juce::Button *(juce::Component &)> find = [&](juce::Component &c) -> juce::Button *
        {
            for (auto *ch : c.getChildren())
            {
                if (auto *b = dynamic_cast<juce::Button *>(ch); b != nullptr && b->isVisible() && b->getButtonText().isNotEmpty())
                    return b;
                if (ch->isVisible())
                    if (auto *b = find(*ch))
                        return b;
            }
            return nullptr;
        };
        for (auto *ch : walk->getChildren())
            if (ch->getComponentID() == "begehen")
                if (auto *b = find(*ch))
                    return rysum::ui::buttonPath(*walk, *b);
        return juce::String();
    }();
    check(immersive.isNotEmpty() && w.shownButton(immersive) == rysum::ui::findButton(*walk, immersive), "a MIDI button for the 3D view finds it in its window (" + immersive + ")");
    // another window closes: the 3D view goes on
    {
        const auto keep = w.layout();
        p.page = 3;
        w.open(p);
        check(w.count() == 3, "three windows");
        w.rebuild();
        check(w.content(0)->currentView() == 4 && w.content(1)->currentView() == 8 && w.content(2)->currentView() == 3 && proc.engine.viewWalkOn.load(),
              "made anew (another language), every window on its page");
        const auto three = w.layout();
        w.closeAll();
        check(w.count() == 0 && !proc.engine.viewWalkOn.load(), "all closed, the 3D view is off");
        w.restore(three);
        check(w.layout().isEquivalentTo(three), "opened again as they were");
        w.closeAll();
        w.restore(keep);
        main.showView(3);
        check(w.count() == 2 && proc.engine.viewWalkOn.load(), "the layout with two");
    }
    {
        PageWindows other(proc, [&main] { return &main; }, [] { return (juce::Component *)nullptr; });
        other.offDesktop = true;
        p.page = 5;
        other.open(p);
    }
    check(proc.engine.viewWalkOn.load(), "a window without the 3D view closes: the 3D view elsewhere goes on");
    w.closeAll();
    // ---- all of them
    main.showView(0);
    const double t1 = juce::Time::getMillisecondCounterHiRes();
    w.showAllPages();
    const double t2 = juce::Time::getMillisecondCounterHiRes();
    std::set<int> seen{main.currentView()};
    for (int i = 0; i < w.count(); ++i)
        seen.insert(w.content(i)->currentView());
    check(w.count() == 8 && seen == std::set<int>({0, 1, 2, 3, 4, 5, 8, 9, 13}), "every page is shown, each once (" + juce::String(t2 - t1, 0) + " ms)");
    for (int i = 0; i < 60; ++i)
        w.tick();
    check(true, "ticks");
    for (int i = 0; i < w.count(); ++i)
        if (w.content(i)->currentView() == 4)
            shot(*w.content(i), "windows_effects.png");
    w.closeAll();
    shot(main, "windows_header.png");
    w.offDesktop = false;

    // ---- real windows
    if (std::getenv("RYSUM_FENSTER_ECHT") == nullptr)
        return;
    editor.addToDesktop(juce::ComponentPeer::windowHasTitleBar | juce::ComponentPeer::windowAppearsOnTaskbar);
    editor.setTopLeftPosition(60, 60);
    editor.setVisible(true);
    editor.toFront(true);
    wait(400);
    const auto &ds = juce::Desktop::getInstance().getDisplays().displays;
    for (const auto &d : ds)
        std::cout << "screen " << d.totalArea.toString() << " usable " << d.userArea.toString() << " x" << d.scale << std::endl;
    // pictures a second in the main window: alone, and beside others
    auto rate = [&](const juce::String &what)
    {
        const int a = main.paintsDone;
        std::vector<int> each;
        for (int i = 0; i < w.count(); ++i)
            each.push_back(w.content(i)->paintsDone);
        const double s = juce::Time::getMillisecondCounterHiRes();
        wait(2500);
        const double secs = (juce::Time::getMillisecondCounterHiRes() - s) * 0.001;
        std::cout << "real: " << what << ": main " << juce::String((main.paintsDone - a) / secs, 1) << " pictures/s";
        for (int i = 0; i < w.count(); ++i)
            std::cout << ", " << PageWindows::pageName(w.content(i)->currentView()) << " " << juce::String((w.content(i)->paintsDone - each[(size_t)i]) / secs, 1);
        std::cout << std::endl;
        return (main.paintsDone - a) / secs;
    };
    wait(1200);
    const double alone = rate("alone");
    p.page = 4;
    p.bounds = {};
    w.open(p);
    wait(800);
    const double one = rate("one more");
    w.showAllPages();
    wait(2500);
    const auto lay = w.layout();
    bool inside = true;
    for (const auto &c : lay)
    {
        const auto b = R::fromString(c["bounds"].toString());
        bool in = false;
        for (const auto &d : ds)
            in = in || d.userArea.expanded(12).contains(b);
        inside = inside && in;
        if (!in)
            std::cout << "  outside: " << PageWindows::pageName((int)c["page"]) << " " << b.toString() << std::endl;
    }
    check(w.count() == 8 && inside, "real: eight windows with their title bars on the screens");
    const double all = rate("all pages");
    for (int i = 0; i < w.count(); ++i)
        if (w.content(i)->currentView() == 8)
            w.content(i)->showView(7); // (the loudspeakers instead of the 3D view)
    wait(500);
    const double flat = rate("without the 3D view");
    check(one > 0.6 * alone && flat > 0.5 * alone && all > 20.0, "real: the main window stays fluent beside others");
    w.closeAll();
    // the immersive view stays while another window is worked in
    p.page = 4;
    p.bounds = {200, 200, 960, 560};
    auto *work = w.open(p);
    w.immersiveOn(ds.size() - 1);
    wait(1500);
    RysumContent *im = nullptr;
    for (int i = 0; i < w.count(); ++i)
        if (w.content(i)->currentView() == 8)
            im = w.content(i);
    check(im != nullptr && im->isImmersive(), "real: the 3D view is immersive on the last screen");
    if (auto *top = work->getTopLevelComponent())
        top->toFront(true);
    work->grabKeyboardFocus();
    wait(900);
    std::cout << "  the keyboard is in the other window: " << (int)work->hasKeyboardFocus(true) << std::endl;
    check(im != nullptr && im->isImmersive(), "real: it stays immersive while the other window has the keyboard");
    w.closeAll();
    wait(300);
    check(!proc.engine.viewWalkOn.load(), "real: closed, the 3D view is off");
    editor.removeFromDesktop();
}
