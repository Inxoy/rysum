#include "PatchBrowser.h"
#include "PatchTexts.h"
#include "RoomModels.h"

namespace rysum::ui
{
namespace
{
constexpr int kStarW = 34, kRow = 27;

void drawStar(juce::Graphics &g, juce::Rectangle<float> r, bool on, juce::Colour c)
{
    juce::Path p;
    p.addStar(r.getCentre(), 5, 3.0f, 6.6f);
    g.setColour(c);
    if (on)
        g.fillPath(p);
    else
        g.strokePath(p, juce::PathStrokeType(1.0f));
}
} // namespace

PatchBrowser::PatchBrowser(RysumProcessor &p) : proc(p)
{
    search.setFont(Assets::get().monoFont(13.0f));
    search.setTextToShowWhenEmpty(rysum::tr("Suchen: Name, Thema, Beschreibung"), col::faint);
    search.setIndents(8, 6);
    search.onTextChange = [this] { filter(); };
    search.addKeyListener(this);
    addAndMakeVisible(search);
    for (auto *l : {&themeList, &patchList})
    {
        l->setRowHeight(kRow);
        l->setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        l->setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        l->addKeyListener(this);
        addAndMakeVisible(l);
    }
    const std::pair<juce::TextButton *, juce::String> buttons[]{
        {&saveButton, rysum::tr("Speichern unter ...")},
        {&folderButton, rysum::tr("Patch-Ordner \xc3\xb6" "ffnen")},
        {&resetButton, rysum::tr("Alles zur\xc3\xbc" "cksetzen \xe2\x80\xa6")},
        {&concertButton, rysum::tr("Konzert \xe2\x80\xa6")},
        {&closeButton, rysum::tr("Schlie\xc3\x9f" "en")}};
    for (auto &[b, text] : buttons)
    {
        b->setButtonText(text);
        addAndMakeVisible(b);
    }
    auto leave = [this](std::function<void()> &then)
    {
        close();
        if (then)
            then();
    };
    saveButton.onClick = [this, leave] { leave(onSave); };
    resetButton.onClick = [this, leave] { leave(onReset); };
    concertButton.onClick = [this, leave] { leave(onConcert); };
    closeButton.onClick = [this] { close(); };
    folderButton.onClick = []
    {
        auto folder = RysumProcessor::getPatchFolder();
        folder.createDirectory();
        folder.startAsProcess();
    };
}

PatchBrowser::~PatchBrowser()
{
    search.removeKeyListener(this);
    themeList.removeKeyListener(this);
    patchList.removeKeyListener(this);
}

juce::File PatchBrowser::favouritesFile()
{
    return RysumProcessor::getPatchFolder().getParentDirectory().getChildFile("Favoriten.txt");
}

bool PatchBrowser::isFavourite(const juce::String &name)
{
    juce::StringArray l;
    favouritesFile().readLines(l);
    return l.contains(name);
}

void PatchBrowser::readFavourites()
{
    favourites.clear();
    favouritesFile().readLines(favourites);
    favourites.trim();
    favourites.removeEmptyStrings();
}

void PatchBrowser::toggleStar(const juce::String &name)
{
    readFavourites(); // (another window may have changed them)
    if (favourites.contains(name))
        favourites.removeString(name);
    else
        favourites.add(name);
    favouritesFile().replaceWithText(favourites.joinIntoString("\n") + "\n", false, false, "\n");
    filter();
}

void PatchBrowser::readAll()
{
    all.clear();
    for (const auto &g : RysumProcessor::getPatchGroups())
        for (const auto &f : g.files)
        {
            Entry e;
            e.file = f;
            e.name = f.getFileNameWithoutExtension();
            e.theme = rysum::tr(g.title);
            e.archive = juce::String(g.title) == "Archiv";
            if (RysumProcessor::isFactoryPatch(e.name))
                if (const auto *t = patchText(e.name.getIntValue()))
                {
                    e.text = juce::String::fromUTF8(rysum::german() ? t->de : t->en);
                    e.needle = juce::String::fromUTF8(t->de) + " " + juce::String::fromUTF8(t->en);
                }
            e.needle = (e.name + " " + e.theme + " " + g.title + " " + e.needle).toLowerCase();
            all.push_back(std::move(e));
        }
    facts.clear();
}

void PatchBrowser::filter()
{
    // the themes: all (without the archive), the favourites, then as the patches lie
    themes = {{rysum::tr("Alle"), 0}, {rysum::tr("Favoriten"), 0}};
    for (const auto &e : all)
    {
        themes[0].second += e.archive ? 0 : 1;
        themes[1].second += favourites.contains(e.name) ? 1 : 0;
        if (themes.back().first != e.theme || themes.size() == 2)
            themes.push_back({e.theme, 0});
        ++themes.back().second;
    }
    theme = juce::jlimit(0, (int)themes.size() - 1, theme);
    // while something is searched for it is looked for everywhere (the archive last: it lies last)
    const auto words = juce::StringArray::fromTokens(search.getText().toLowerCase(), " ", "");
    const bool searching = search.getText().trim().isNotEmpty();
    shown.clear();
    for (int i = 0; i < (int)all.size(); ++i)
    {
        const auto &e = all[(size_t)i];
        bool in = searching || (theme == 0 ? !e.archive : theme == 1 ? favourites.contains(e.name) : e.theme == themes[(size_t)theme].first);
        for (const auto &w : words)
            in = in && e.needle.contains(w);
        if (in)
            shown.push_back(i);
    }
    quiet = true;
    themeList.updateContent();
    patchList.updateContent();
    themeList.selectRow(theme, true);
    int row = -1;
    for (int i = 0; i < (int)shown.size(); ++i)
        if (all[(size_t)shown[(size_t)i]].name == proc.getPatchName())
            row = i;
    if (row >= 0)
        patchList.selectRow(row);
    else
        patchList.deselectAllRows();
    quiet = false;
    repaint();
}

void PatchBrowser::chooseTheme(int t)
{
    theme = t;
    if (search.getText().isNotEmpty())
        search.setText({}, false);
    filter();
}

void PatchBrowser::choose(int row, bool load)
{
    if (row < 0 || row >= (int)shown.size())
        return;
    const auto &e = all[(size_t)shown[(size_t)row]];
    if (load && e.name != proc.getPatchName())
        proc.loadPatch(e.file);
    seenVersion = proc.patchVersion;
    repaint();
}

void PatchBrowser::starForTest(int row)
{
    if (row >= 0 && row < (int)shown.size())
        toggleStar(all[(size_t)shown[(size_t)row]].name);
}

juce::StringArray PatchBrowser::shownForTest() const
{
    juce::StringArray l;
    for (int i : shown)
        l.add(all[(size_t)i].name);
    return l;
}

void PatchBrowser::open()
{
    readFavourites();
    readAll();
    seenVersion = proc.patchVersion;
    search.setText({}, false);
    concertButton.setButtonText(proc.concert.role() == rysum::ConcertLink::Role::off
                                    ? rysum::tr("Konzert \xe2\x80\xa6")
                                    : rysum::tr("Konzert \xe2\x80\x93 ") + proc.concert.status());
    // (where the patch played now is)
    theme = 0;
    for (const auto &e : all)
        if (e.name == proc.getPatchName() && e.archive)
            theme = 99;
    filter();
    setVisible(true);
    toFront(false);
    search.grabKeyboardFocus();
}

void PatchBrowser::close()
{
    setVisible(false);
    if (onClose)
        onClose();
}

void PatchBrowser::visibilityChanged()
{
    if (!isVisible())
        all.clear(), shown.clear(), facts.clear();
}

void PatchBrowser::refresh()
{
    if (proc.patchVersion == seenVersion)
        return;
    seenVersion = proc.patchVersion;
    readAll();
    filter();
}

const PatchBrowser::Facts &PatchBrowser::factsOf(const Entry &e)
{
    const auto key = e.file.getFullPathName();
    if (auto it = facts.find(key); it != facts.end())
        return it->second;
    Facts f;
    if (const auto xml = juce::XmlDocument::parse(e.file))
    {
        const auto st = juce::ValueTree::fromXml(*xml);
        juce::StringArray stops, hands;
        for (int s : kDisplayOrder)
            if ((float)st.getChildWithProperty("id", RysumProcessor::stopParamId(s)).getProperty("value", 0.0f) > 0.5f)
                stops.add(kStops[(size_t)s].label);
        const auto extra = st.getChildWithName("EXTRA");
        const auto mod = extra.getChildWithName("MOD");
        const auto names = modSourceNames();
        for (int src : {(int)srcModWheel, (int)srcPitchWheel, (int)srcVelocity, (int)srcPressure, (int)srcSlide})
            for (int r = 0; r < kNumRoutes; ++r)
                if ((int)mod.getProperty("src" + juce::String(r), -1) == src && mod["tgt" + juce::String(r)].toString().isNotEmpty())
                {
                    hands.addIfNotAlreadyThere(names[src]);
                    break;
                }
        if (const int room = builtInRoomIndex(extra.getChildWithName("SAAL3D")["room"].toString()); room >= 0)
            f.room = rysum::tr(builtInRooms()[(size_t)room].name);
        f.stops = stops.joinIntoString(", ");
        f.hands = hands.joinIntoString(", ");
    }
    return facts[key] = f;
}

void PatchBrowser::resized()
{
    panel = getLocalBounds().reduced(28, 18);
    auto r = panel.reduced(22, 18);
    auto top = r.removeFromTop(32);
    closeButton.setBounds(top.removeFromRight(100));
    top.removeFromRight(12);
    top.removeFromLeft(222);
    search.setBounds(top.removeFromLeft(480));
    r.removeFromTop(16);
    auto bottom = r.removeFromBottom(30);
    for (auto *b : {&saveButton, &folderButton, &concertButton, &resetButton})
    {
        b->setBounds(bottom.removeFromLeft(b == &concertButton ? 190 : 170));
        bottom.removeFromLeft(8);
    }
    r.removeFromBottom(14);
    themeList.setBounds(r.removeFromLeft(206));
    r.removeFromLeft(16);
    patchList.setBounds(r.removeFromLeft(480));
    r.removeFromLeft(28);
    about = r;
}

void PatchBrowser::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.fillAll(col::bg.withAlpha(0.78f));
    g.setColour(col::panel);
    g.fillRect(panel);
    g.setColour(col::border);
    g.drawRect(panel);
    g.setColour(col::line);
    g.fillRect(patchList.getX() - 9, patchList.getY(), 1, patchList.getHeight());
    g.fillRect(patchList.getRight() + 14, patchList.getY(), 1, patchList.getHeight());
    g.setColour(col::ink);
    g.setFont(A.romanFont(20.0f));
    g.drawText("Patches", panel.getX() + 26, panel.getY() + 18, 180, 32, juce::Justification::centredLeft);

    if (shown.empty())
    {
        g.setColour(col::mute);
        g.setFont(A.monoFont(13.0f));
        const bool noStars = theme == 1 && search.getText().isEmpty();
        g.drawFittedText(noStars ? rysum::tr("Noch keine Favoriten: ein Klick auf den Stern vor einem Patch merkt ihn.") : rysum::tr("Nichts gefunden."),
                         patchList.getBounds().reduced(20).removeFromTop(60), juce::Justification::topLeft, 3);
    }
    // about the patch chosen
    const int row = patchList.getSelectedRow();
    if (row < 0 || row >= (int)shown.size())
        return;
    const auto &e = all[(size_t)shown[(size_t)row]];
    const auto &f = factsOf(e);
    auto r = about;
    auto block = [&](const juce::String &t, const juce::Font &font, juce::Colour c, int gap)
    {
        if (t.isEmpty())
            return;
        juce::AttributedString s;
        s.setText(t);
        s.setFont(font);
        s.setColour(c);
        s.setLineSpacing(2.0f);
        juce::TextLayout l;
        l.createLayout(s, (float)r.getWidth());
        l.draw(g, r.toFloat());
        r.removeFromTop((int)std::ceil(l.getHeight()) + gap);
    };
    block(e.name, A.romanFont(19.0f), col::ink, 6);
    block(e.theme, A.monoFont(12.0f), col::rubric.brighter(0.35f), 16);
    block(e.text, A.romanFont(14.5f), col::dim, 20);
    auto fact = [&](const juce::String &head, const juce::String &t)
    {
        if (t.isEmpty())
            return;
        block(head, A.monoFont(11.0f), col::faint, 1);
        block(t, A.romanFont(13.0f), col::dim, 11);
    };
    fact(rysum::tr("Register"), f.stops);
    fact(rysum::tr("Es reagiert auf"), f.hands);
    fact(rysum::tr("3D Saal"), f.room);
}

void PatchBrowser::mouseDown(const juce::MouseEvent &e)
{
    if (!panel.contains(e.getPosition()))
        close();
}

bool PatchBrowser::keyPressed(const juce::KeyPress &k)
{
    if (k == juce::KeyPress::escapeKey)
    {
        close();
        return true;
    }
    return false;
}

bool PatchBrowser::keyPressed(const juce::KeyPress &k, juce::Component *from)
{
    if (k == juce::KeyPress::escapeKey)
    {
        if (search.getText().isNotEmpty())
            search.setText({}, juce::sendNotificationSync);
        else
            close();
        return true;
    }
    if (from != &search)
        return false;
    // from the search field on: up and down go through the patches, Return is done
    if (k == juce::KeyPress::downKey || k == juce::KeyPress::upKey)
    {
        const int now = patchList.getSelectedRow(), n = (int)shown.size();
        if (n > 0)
            patchList.selectRow(now < 0 ? 0 : juce::jlimit(0, n - 1, now + (k == juce::KeyPress::downKey ? 1 : -1)));
        return true;
    }
    if (k == juce::KeyPress::returnKey)
    {
        if (patchList.getSelectedRow() < 0 && !shown.empty())
            patchList.selectRow(0);
        close();
        return true;
    }
    return false;
}

int PatchBrowser::Rows::getNumRows() { return (int)(themes ? owner.themes.size() : owner.shown.size()); }

void PatchBrowser::Rows::paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected)
{
    if (row < 0 || row >= getNumRows())
        return;
    auto &A = Assets::get();
    if (selected)
    {
        g.setColour(themes ? col::border : col::ink);
        g.fillRect(0, 1, w - 4, h - 2);
    }
    if (themes)
    {
        const auto &[name, count] = owner.themes[(size_t)row];
        g.setColour(selected ? col::ink : col::dim);
        g.setFont(A.romanFont(14.0f));
        g.drawText(name, 10, 0, w - 54, h, juce::Justification::centredLeft);
        g.setColour(selected ? col::dim : col::faint);
        g.setFont(A.monoFont(12.0f));
        g.drawText(juce::String(count), w - 48, 0, 34, h, juce::Justification::centredRight);
        return;
    }
    const auto &e = owner.all[(size_t)owner.shown[(size_t)row]];
    const bool star = owner.favourites.contains(e.name);
    drawStar(g, {4.0f, 0.0f, (float)kStarW - 8.0f, (float)h}, star,
             selected ? (star ? col::rubric : col::faint) : (star ? col::rubric.brighter(0.4f) : col::border.brighter(0.2f)));
    g.setColour(selected ? col::bg : e.archive ? col::mute : col::ink);
    g.setFont(A.romanFont(14.0f));
    g.drawText(e.name, kStarW, 0, w - kStarW - 14, h, juce::Justification::centredLeft, true);
}

void PatchBrowser::Rows::listBoxItemClicked(int row, const juce::MouseEvent &e)
{
    if (themes)
    {
        owner.chooseTheme(row);
        return;
    }
    if (row >= 0 && row < getNumRows() && e.x < kStarW)
        owner.toggleStar(owner.all[(size_t)owner.shown[(size_t)row]].name);
}

void PatchBrowser::Rows::listBoxItemDoubleClicked(int, const juce::MouseEvent &e)
{
    if (!themes && e.x >= kStarW)
        owner.close();
}

void PatchBrowser::Rows::selectedRowsChanged(int row)
{
    if (owner.quiet)
        return;
    if (!themes)
    {
        // (a click on the star marks the patch, it does not load it)
        const bool star = juce::ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown() && owner.patchList.isMouseOver(true) &&
                          owner.patchList.getMouseXYRelative().x < kStarW;
        owner.choose(row, !star);
    }
    else if (row >= 0 && row != owner.theme)
        owner.chooseTheme(row);
}
} // namespace rysum::ui
