#include "FilmPanel.h"
#include "RoomModels.h"

namespace rysum::ui
{
namespace
{
const char *const kCameras[]{"konzert", "ruhig", "rundgang", "nah", "platz"};
const char *const kLooks[]{"photo", "print", "field"};
struct Size
{
    int w, h;
    const char *name;
};
const Size kSizes[]{{1920, 1080, "Quer, 1920 \xc3\x97 1080"}, {1280, 720, "Quer, 1280 \xc3\x97 720"}, {1080, 1920, "Hoch, 1080 \xc3\x97 1920 (Handy)"},
                    {1080, 1080, "Quadrat, 1080 \xc3\x97 1080"}, {640, 360, "Entwurf, 640 \xc3\x97 360 (zum Ansehen)"}};
constexpr int kRatesOf[]{24, 30, 60};
} // namespace

FilmPanel::FilmPanel(RysumProcessor &p) : proc(p)
{
    setWantsKeyboardFocus(true);
    auto fill = [this](juce::ComboBox &b, std::initializer_list<const char *> names, const juce::String &tip)
    {
        for (const auto *n : names)
            b.addItem(tr(juce::String::fromUTF8(n)), b.getNumItems() + 1);
        b.setSelectedItemIndex(0, juce::dontSendNotification);
        b.setTooltip(tip);
        b.onChange = [this] { sync(); };
        addAndMakeVisible(b);
    };
    fill(cameraBox, {"Konzertfilm, mit Schnitten", "Ein langer Weg, ohne Schnitt", "Um die Pfeifen herum", "Nah an den Pfeifen", "Vom H\xc3\xb6rplatz"},
         tr("Wie die Kamera sich bewegt. Sie wird aus den Noten und dem Raum gemacht: geschnitten wird, wo die Musik atmet, und nah zu sehen ist, was klingt."));
    fill(lookBox, {"Fotoreal", "Kupferstich", "Klangfeld"}, tr("Wie der 3D-Saal gezeichnet wird"));
    roomBox.addItem(tr("Wie eingestellt"), 1);
    roomBox.addSeparator();
    for (const auto &r : builtInRooms())
        roomBox.addItem(tr(juce::String::fromUTF8(r.name)), roomBox.getNumItems() + 1);
    roomBox.setSelectedId(1, juce::dontSendNotification);
    roomBox.setTooltip(tr("Der Raum, in dem gefilmt wird. Ein anderer klingt auch anders (nicht beim aufgenommenen Ton)."));
    roomBox.onChange = [this] { sync(); };
    addAndMakeVisible(roomBox);
    fill(stateBox, {"wie sie jetzt eingestellt ist", "wie bei der Aufnahme"}, tr("Register, Wind, Effekte, Bewegung der Pfeifen"));
    fill(soundBox, {"Neu gespielt, f\xc3\xbcr Kopfh\xc3\xb6rer", "Neu gespielt, Stereo", "Aufgenommener Ton"},
         tr("Neu gespielt: die Noten im gew\xc3\xa4hlten Raum, mit Nachhall bis zum Ende. F\xc3\xbcr Kopfh\xc3\xb6rer: r\xc3\xa4umlich (binaural)."));
    for (const auto &s : kSizes)
        sizeBox.addItem(tr(juce::String::fromUTF8(s.name)), sizeBox.getNumItems() + 1);
    sizeBox.setSelectedItemIndex(0, juce::dontSendNotification);
    sizeBox.onChange = [this] { sync(); };
    sizeBox.setTooltip(tr("Gr\xc3\xb6\xc3\x9f" "e des Bildes. Gro\xc3\x9f" "e Bilder dauern l\xc3\xa4nger: erst den Entwurf ansehen."));
    addAndMakeVisible(sizeBox);
    for (const int f : kRatesOf)
        fpsBox.addItem(juce::String(f) + tr(" Bilder je Sekunde"), fpsBox.getNumItems() + 1);
    fpsBox.setSelectedItemIndex(0, juce::dontSendNotification);
    fpsBox.setTooltip(tr("24 wie im Kino. Mehr sieht glatter aus und dauert entsprechend l\xc3\xa4nger."));
    fpsBox.onChange = [this] { sync(); };
    addAndMakeVisible(fpsBox);
    titleEdit.setTextToShowWhenEmpty(tr("ohne Titel"), col::mute);
    titleEdit.setTooltip(tr("Steht in den ersten Sekunden unten im Bild"));
    titleEdit.onEscapeKey = [this]
    {
        if (onClose)
            onClose();
    };
    titleEdit.setInputRestrictions(120);
    addAndMakeVisible(titleEdit);
    partButton.setButtonText(tr("Nur Auswahl"));
    partButton.setClickingTogglesState(true);
    partButton.setToggleState(true, juce::dontSendNotification);
    partButton.setTooltip(tr("Nur der Teil im Band \xc3\xbc" "ber dem Lineal, sonst die ganze Aufnahme"));
    partButton.onClick = [this] { sync(); };
    addAndMakeVisible(partButton);
    addAndMakeVisible(startButton);
    startButton.onClick = [this]
    {
        if (proc.film.busy())
            proc.film.cancel();
        else
            ask();
        sync();
    };
    closeButton.setButtonText(tr("Schlie\xc3\x9f" "en"));
    closeButton.onClick = [this]
    {
        if (onClose)
            onClose();
    };
    addAndMakeVisible(closeButton);
    showButton.setButtonText(tr("Film ansehen"));
    showButton.onClick = [this]
    {
        if (proc.film.last.existsAsFile())
            proc.film.last.startAsProcess();
    };
    addAndMakeVisible(showButton);
}

FilmSpec FilmPanel::spec() const
{
    FilmSpec s;
    s.camera = kCameras[juce::jlimit(0, 4, cameraBox.getSelectedItemIndex())];
    s.look = kLooks[juce::jlimit(0, 2, lookBox.getSelectedItemIndex())];
    if (const int r = roomBox.getSelectedId() - 2; r >= 0 && r < (int)builtInRooms().size())
        s.room = juce::String::fromUTF8(builtInRooms()[(size_t)r].name);
    s.then = stateBox.getSelectedItemIndex() == 1;
    s.sound = soundBox.getSelectedItemIndex();
    const auto &z = kSizes[juce::jlimit(0, 4, sizeBox.getSelectedItemIndex())];
    s.width = z.w;
    s.height = z.h;
    s.fps = kRatesOf[juce::jlimit(0, 2, fpsBox.getSelectedItemIndex())];
    s.title = titleEdit.getText().trim();
    s.part = partButton.getToggleState();
    return s;
}

juce::Rectangle<int> FilmPanel::box() const
{
    return getLocalBounds().withSizeKeepingCentre(juce::jmin(getWidth() - 20, 660), juce::jmin(getHeight() - 10, 392));
}

juce::String FilmPanel::progressText(const RysumProcessor &p)
{
    const double left = p.film.secondsLeft();
    juce::String t = tr("Film: ") + juce::String(juce::roundToInt(100.0f * p.film.progress())) + " %";
    if (p.film.progress() <= 0.0f)
        t = tr("Film: die Orgel und der Raum werden aufgebaut \xe2\x80\xa6");
    else if (left >= 90.0)
        t << tr(", noch etwa ") << juce::roundToInt(left / 60.0) << " min";
    else if (left >= 0.0)
        t << tr(", noch etwa ") << juce::roundToInt(left / 5.0) * 5 + 5 << " s";
    return t;
}

juce::String FilmPanel::about() const
{
    const auto r = proc.recorder.current();
    if (r == nullptr)
        return tr("Es gibt noch keine Aufnahme.");
    const auto s = spec();
    const double secs = (double)(s.part ? r->end() - r->from : r->length()) / r->rate;
    const int frames = (int)(secs * s.fps);
    return r->name() + juce::String::fromUTF8("  \xc2\xb7  ") + juce::String((int)secs / 60) + ":" + juce::String((int)secs % 60).paddedLeft('0', 2) + tr(" min, ") +
           juce::String(frames) + tr(" Bilder. Jedes wird einzeln gezeichnet: das dauert ein Vielfaches der Spielzeit. Man kann dabei weiterspielen; Rysum muss offen bleiben.");
}

void FilmPanel::sync()
{
    const bool busy = proc.film.busy();
    const auto r = proc.recorder.current();
    startButton.setButtonText(busy ? tr("Film abbrechen") : tr("Film machen \xe2\x80\xa6"));
    startButton.setEnabled(busy || (r != nullptr && !proc.recorder.isRecording()));
    showButton.setVisible(!busy && proc.film.last.existsAsFile());
    for (auto *c : std::initializer_list<juce::Component *>{&cameraBox, &lookBox, &roomBox, &stateBox, &soundBox, &sizeBox, &fpsBox, &titleEdit, &partButton})
        c->setEnabled(!busy);
    repaint();
}

void FilmPanel::ask()
{
    const auto r = proc.recorder.current();
    if (r == nullptr)
        return;
    if (!folder.isDirectory())
    {
        folder = juce::File::getSpecialLocation(juce::File::userMoviesDirectory);
        if (!folder.isDirectory())
            folder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    }
    chooser = std::make_unique<juce::FileChooser>(tr("Film speichern"), folder.getChildFile(r->name() + ".mp4"), "*.mp4");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                         [safe = juce::Component::SafePointer<FilmPanel>(this), r, s = spec()](const juce::FileChooser &c)
                         {
                             auto f = c.getResult();
                             if (safe == nullptr || f == juce::File())
                                 return;
                             if (!f.hasFileExtension(".mp4"))
                                 f = f.getSiblingFile(f.getFileName() + ".mp4");
                             safe->folder = f.getParentDirectory();
                             safe->proc.film.done = [safe](bool ok, const juce::String &m)
                             {
                                 if (safe == nullptr)
                                     return;
                                 safe->message = m;
                                 safe->bad = !ok;
                                 safe->sync();
                             };
                             juce::String err;
                             safe->message = {};
                             if (!safe->proc.film.start(*r, s, f, err))
                             {
                                 safe->message = err;
                                 safe->bad = true;
                             }
                             safe->sync();
                         });
}

void FilmPanel::timerCallback()
{
    if (const bool busy = proc.film.busy(); busy || busy != wasBusy)
    {
        wasBusy = busy;
        sync();
    }
}

void FilmPanel::visibilityChanged()
{
    if (isVisible())
    {
        sync();
        startTimerHz(5);
        if (isShowing())
            grabKeyboardFocus();
    }
    else
        stopTimer();
}

bool FilmPanel::keyPressed(const juce::KeyPress &k)
{
    if (k != juce::KeyPress::escapeKey)
        return false;
    if (onClose)
        onClose();
    return true;
}

void FilmPanel::mouseDown(const juce::MouseEvent &e)
{
    if (!box().contains(e.getPosition()) && onClose)
        onClose();
}

void FilmPanel::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.fillAll(col::bg.withAlpha(0.72f));
    const auto b = box();
    g.setColour(col::bg);
    g.fillRect(b);
    g.setColour(col::border.brighter(0.25f));
    g.drawRect(b, 1);
    drawSectionTitle(g, b.reduced(22, 0).withTrimmedTop(10).withHeight(36), tr("Film aus der Aufnahme"));
    g.setFont(A.monoFont(10.5f));
    for (const auto &[area, text] : labels)
    {
        g.setColour(col::mute);
        g.drawText(text, area, juce::Justification::centredLeft);
    }
    g.setColour(col::dim);
    g.drawFittedText(about(), aboutBox, juce::Justification::topLeft, 3, 0.9f);
    auto line = stateLine;
    if (proc.film.busy())
    {
        const auto bar = line.removeFromLeft(180).withSizeKeepingCentre(180, 8).toFloat();
        g.setColour(col::track);
        g.fillRect(bar);
        g.setColour(col::ink);
        g.fillRect(bar.withWidth(bar.getWidth() * juce::jlimit(0.0f, 1.0f, proc.film.progress())));
        line.removeFromLeft(12);
        g.setColour(col::ink);
        g.drawText(progressText(proc), line, juce::Justification::centredLeft, true);
    }
    else if (message.isNotEmpty())
    {
        g.setColour(bad ? col::rubric.brighter(0.5f) : col::ink);
        g.drawFittedText(message, line, juce::Justification::centredLeft, 2, 0.85f);
    }
}

void FilmPanel::resized()
{
    auto b = box().reduced(22, 0).withTrimmedTop(52).withTrimmedBottom(16);
    labels.clear();
    auto row = [&](const juce::String &l1, juce::Component &c1, const juce::String &l2, juce::Component &c2)
    {
        auto r = b.removeFromTop(26);
        b.removeFromTop(8);
        auto left = r.removeFromLeft((r.getWidth() - 18) / 2);
        r.removeFromLeft(18);
        labels.add({left.removeFromLeft(58), l1});
        c1.setBounds(left);
        labels.add({r.removeFromLeft(58), l2});
        c2.setBounds(r);
    };
    row(tr("Kamera"), cameraBox, tr("Raum"), roomBox);
    row(tr("Bild"), lookBox, tr("Orgel"), stateBox);
    row(tr("Format"), sizeBox, tr("Ton", "Film"), soundBox);
    row(tr("Rate"), fpsBox, tr("Titel"), titleEdit);
    {
        auto r = b.removeFromTop(26);
        r.removeFromLeft(58);
        partButton.setBounds(r.removeFromLeft(110));
        b.removeFromTop(12);
    }
    auto buttons = b.removeFromBottom(28);
    startButton.setBounds(buttons.removeFromLeft(150));
    buttons.removeFromLeft(8);
    showButton.setBounds(buttons.removeFromLeft(120));
    closeButton.setBounds(buttons.removeFromRight(100));
    b.removeFromBottom(8);
    stateLine = b.removeFromBottom(32);
    aboutBox = b;
}
} // namespace rysum::ui
