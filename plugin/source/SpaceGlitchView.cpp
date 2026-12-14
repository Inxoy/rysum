#include "SpaceGlitchView.h"

namespace rysum::ui
{
namespace
{
constexpr int kW = 820, kH = 676;
constexpr float kCell = 22.0f, kGap = 3.0f, kRowH = 30.0f;

int degreeOfAcn(int acn)
{
    return (int)std::floor(std::sqrt((double)acn) + 1.0e-9);
}
} // namespace

SpaceGlitchPanel::SpaceGlitchPanel(RysumProcessor &p) : proc(p)
{
    // the controls, top to bottom: how much and when, how long, which and how, what it does
    const std::pair<const char *, const char *> ids[]{
        {"spcDrops", "Menge"},
        {"spcGlRate", "Tempo (Zufall, je Kanal)"},
        {"spcGlCount", "Ziele je Schlag"},
        {"spcGlLenMin", "L\xc3\xa4nge min"},
        {"spcGlLenMax", "L\xc3\xa4nge max"},
        {"spcGlEdge", "Kanten"},
        {"spcGlOrder", "ganze Ordnung"},
        {"spcGlErase", "Ausl\xc3\xb6schen"},
        {"spcGlRotate", "Drehen"},
        {"spcGlDegrade", "Zersetzen"},
        {"spcGlAngle", "Drehwinkel"},
        {"spcGlSpin", "Kreiseln"},
        {"spcGlBits", "Bittiefe"},
        {"spcGlHold", "Abtastrate"}};
    const char *tips[]{
        "Wie viel: bei Zufall, wie oft (mit dem Tempo); im Takt und auf Anschl\xc3\xa4ge die Wahrscheinlichkeit "
        "jedes Schlags. 0 = aus.",
        "Bei Zufall: wie viele Aussetzer je Kanal und Sekunde bei 100 % Menge (darunter mit dem Quadrat der Menge "
        "weniger). 3 /s = wie bisher.",
        "Im Takt und auf Anschl\xc3\xa4ge: wie viele Kan\xc3\xa4le jeder Schlag trifft.",
        "Wie lange ein Aussetzer mindestens dauert.",
        "Wie lange h\xc3\xb6"
        "chstens; jeder dauert zuf\xc3\xa4llig dazwischen.",
        "Wie weich ein Aussetzer ein- und ausblendet (und wie schnell eine Drehung kommt). Hart = 0: ein Knacken "
        "im Raum.",
        "Wie oft ein Aussetzer die ganze Ordnung des Kanals trifft statt nur ihn.",
        "Wie oft ein Aussetzer den Kanal l\xc3\xb6scht (verstummen).",
        "Wie oft er die Ordnung des Kanals um die senkrechte Achse dreht: diese Ordnung zeigt dann in eine andere "
        "Richtung als die anderen, das Bild zerrei\xc3\x9f" "t.",
        "Wie oft er den Kanal zersetzt: grob gerastert (Bittiefe) und gehalten (Abtastrate).",
        "Wie weit eine Drehung geht, in die eine oder andere Richtung.",
        "Die gew\xc3\xa4hlten Ordnungen drehen sich dauernd, jede so viel schneller, wie sie h\xc3\xb6her ist: sie "
        "laufen auseinander. Wirkt auch ohne Menge.",
        "Bittiefe beim Zersetzen.",
        "Abtastrate beim Zersetzen."};
    int i = 0;
    for (auto &n : ids)
    {
        rows.push_back(std::make_unique<ParamRow>(proc.apvts, n.first, rysum::tr(juce::String::fromUTF8(n.second))));
        rows.back()->setTooltip(rysum::tr(juce::String::fromUTF8(tips[i++])));
        addAndMakeVisible(*rows.back());
    }
    // ... and under the channels the Raumverfall that stays (the same sliders as on the Spieltisch)
    const std::pair<const char *, const char *> still[]{
        {"spcErode", "Ordnung abtragen"}, {"spcWeather", "Verwittern (bis ganz abgetragen)"},
        {"spcGrid", "Richtungsraster"},   {"spcBits", "Raum-Bittiefe"},
        {"spcRate", "Raum-Abtastrate"},   {"spcAlias", "Raum-Aliasing"}};
    for (auto &n : still)
    {
        stillRows.push_back(std::make_unique<ParamRow>(proc.apvts, n.first, rysum::tr(juce::String::fromUTF8(n.second)), true));
        addAndMakeVisible(*stillRows.back());
    }
    auto combo = [this](juce::ComboBox &c, juce::Label &l, const char *id, const char *label, const char *tip,
                        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> &att)
    {
        if (auto *choice = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter(id)))
            for (int k = 0; k < choice->choices.size(); ++k)
                c.addItem(rysum::tr(choice->choices[k]), k + 1);
        att = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc.apvts, id, c);
        l.setText(rysum::tr(juce::String::fromUTF8(label)), juce::dontSendNotification);
        l.setFont(Assets::get().sansFont(14.0f));
        l.setColour(juce::Label::textColourId, col::ink);
        c.setTooltip(rysum::tr(juce::String::fromUTF8(tip)));
        addAndMakeVisible(c);
        addAndMakeVisible(l);
    };
    combo(trigger, triggerLabel, "spcGlTrigger", "Ausl\xc3\xb6ser",
          "Wann die Aussetzer kommen: zuf\xc3\xa4llig (je Kanal, mit dem Tempo), im Takt (jeder Schritt im Tempo des "
          "Projekts) oder bei jedem Anschlag.",
          triggerAtt);
    combo(step, stepLabel, "spcGlDiv", "Schritt", "Im Takt: wie lang ein Schritt ist (T = Triole).", stepAtt);

    auto btn = [this](juce::TextButton &b, const char *text, const char *tip, std::function<void()> f)
    {
        b.setButtonText(rysum::tr(juce::String::fromUTF8(text)));
        b.setTooltip(rysum::tr(juce::String::fromUTF8(tip)));
        b.onClick = std::move(f);
        addAndMakeVisible(b);
    };
    btn(allBtn, "Alle", "Alle Kan\xc3\xa4le w\xc3\xa4hlen (welche Ordnungen, sagen die Zahlen links).",
        [this] { setMask(~(uint64_t)0); });
    btn(noneBtn, "Keine", "Keinen Kanal w\xc3\xa4hlen.", [this] { setMask(0); });
    btn(noWBtn, "Ohne W", "Alle Kan\xc3\xa4le au\xc3\x9f" "er W (dem Rundum-Kanal): der Klang bleibt da, nur seine Richtung "
        "zerf\xc3\xa4llt.",
        [this] { setMask(~(uint64_t)1); });
    btn(invertBtn, "Umkehren", "Gew\xc3\xa4hlte und nicht gew\xc3\xa4hlte Kan\xc3\xa4le tauschen.",
        [this] { setMask(~proc.spaceGlitchMask.load()); });

    setSize(kW, kH);
    startTimerHz(30);
}

SpaceGlitchPanel::~SpaceGlitchPanel() = default;

bool SpaceGlitchPanel::orderOn(int order) const
{
    if (auto *v = proc.apvts.getRawParameterValue("spcGlOrd" + juce::String(order)))
        return v->load() > 0.5f;
    return false;
}

void SpaceGlitchPanel::setOrder(int order, bool on)
{
    if (auto *prm = proc.apvts.getParameter("spcGlOrd" + juce::String(order)))
    {
        prm->beginChangeGesture();
        prm->setValueNotifyingHost(on ? 1.0f : 0.0f);
        prm->endChangeGesture();
    }
    repaint(pyramid);
}

void SpaceGlitchPanel::setMask(uint64_t m)
{
    proc.spaceGlitchMask.store(m);
    repaint(pyramid);
}

juce::Rectangle<float> SpaceGlitchPanel::cellBounds(int acn) const
{
    const int l = degreeOfAcn(acn), m = acn - l * l - l;
    const float cx = (float)pyramid.getCentreX() + 14.0f;
    return {cx + (float)m * (kCell + kGap) - kCell * 0.5f, (float)pyramid.getY() + 6.0f + (float)l * kRowH, kCell, kCell};
}

juce::Rectangle<float> SpaceGlitchPanel::orderLabelBounds(int order) const
{
    return {(float)pyramid.getX(), (float)pyramid.getY() + 6.0f + (float)order * kRowH, 26.0f, kCell};
}

int SpaceGlitchPanel::cellAt(juce::Point<float> p) const
{
    for (int c = 0; c < kMaxAmbiChannels; ++c)
        if (cellBounds(c).expanded(kGap * 0.5f).contains(p))
            return c;
    return -1;
}

int SpaceGlitchPanel::orderLabelAt(juce::Point<float> p) const
{
    for (int o = 0; o <= kMaxOrder; ++o)
        if (orderLabelBounds(o).contains(p))
            return o;
    return -1;
}

void SpaceGlitchPanel::mouseDown(const juce::MouseEvent &e)
{
    dragPaint = -1;
    if (const int o = orderLabelAt(e.position); o >= 0)
    {
        setOrder(o, !orderOn(o));
        return;
    }
    if (const int c = cellAt(e.position); c >= 0)
    {
        const uint64_t m = proc.spaceGlitchMask.load(), bit = (uint64_t)1 << c;
        dragPaint = (m & bit) != 0 ? 0 : 1;
        setMask(dragPaint == 1 ? (m | bit) : (m & ~bit));
    }
}

void SpaceGlitchPanel::mouseDrag(const juce::MouseEvent &e)
{
    if (dragPaint < 0)
        return;
    if (const int c = cellAt(e.position); c >= 0)
    {
        const uint64_t m = proc.spaceGlitchMask.load(), bit = (uint64_t)1 << c;
        const uint64_t n = dragPaint == 1 ? (m | bit) : (m & ~bit);
        if (n != m)
            setMask(n);
    }
}

void SpaceGlitchPanel::mouseMove(const juce::MouseEvent &e)
{
    hoverCell = cellAt(e.position);
    hoverOrder = orderLabelAt(e.position);
}

juce::String SpaceGlitchPanel::getTooltip()
{
    if (hoverOrder >= 0)
        return rysum::tr("Ordnung") + " " + juce::String(hoverOrder) + ": " +
               rysum::tr(juce::String::fromUTF8(orderOn(hoverOrder) ? "darf getroffen werden (Klick: nicht mehr)"
                                                                     : "wird nicht getroffen (Klick: darf getroffen werden)"));
    if (hoverCell >= 0)
    {
        const int l = degreeOfAcn(hoverCell), m = hoverCell - l * l - l;
        return "ACN " + juce::String(hoverCell) + juce::String::fromUTF8(" \xc2\xb7 ") + rysum::tr("Ordnung") + " " + juce::String(l) + ", m " +
               juce::String(m) + (hoverCell == 0 ? juce::String(" (W)") : juce::String()) + juce::String::fromUTF8(" \xe2\x80\x93 ") +
               rysum::tr(juce::String::fromUTF8("Klick: w\xc3\xa4hlen / abw\xc3\xa4hlen, Ziehen: mehrere"));
    }
    return {};
}

void SpaceGlitchPanel::timerCallback()
{
    ++frame;
    const auto &er = proc.engine.spaceEroder();
    bool dirty = false;
    for (int c = 0; c < kMaxAmbiChannels; ++c)
    {
        const uint8_t s = er.uiState[(size_t)c].load(std::memory_order_relaxed);
        dirty = dirty || s != shown[(size_t)c] || (s & 2) != 0; // (degrading flickers)
        shown[(size_t)c] = s;
    }
    for (int l = 0; l <= kMaxOrder; ++l)
    {
        const float a = er.uiAngle[(size_t)l].load(std::memory_order_relaxed);
        dirty = dirty || std::abs(a - shownAngle[(size_t)l]) > 0.2f;
        shownAngle[(size_t)l] = a;
    }
    const int o = er.uiOrder.load(std::memory_order_relaxed);
    dirty = dirty || o != shownOrder;
    shownOrder = o;
    // (the selection may change from outside: a patch, Konzert, MIDI on the order switches)
    repaint(dirty ? pyramid.getUnion(header) : pyramid);
}

void SpaceGlitchPanel::paint(juce::Graphics &g)
{
    const auto &A = Assets::get();
    g.fillAll(col::panel);
    drawGrain(g, getLocalBounds(), 0.5f);

    // the title and what the output allows
    g.setColour(col::ink);
    g.setFont(A.frakturFont(28.0f));
    g.drawText(rysum::tr("Raumglitch"), header.withHeight(34), juce::Justification::centredLeft);
    g.setFont(A.romanFont(13.5f));
    g.setColour(col::dim);
    const juce::String info =
        shownOrder <= 0
            ? rysum::tr(juce::String::fromUTF8("Stereo: hier gibt es keine Ambisonics-Kan\xc3\xa4le \xe2\x80\x93 "
                                               "AmbiX, Binaural oder Lautsprecher w\xc3\xa4hlen."))
            : rysum::tr("Ambisonics") + " " + rysum::tr("Ordnung") + " " + juce::String(shownOrder) + juce::String::fromUTF8(" \xc2\xb7 ") +
                  juce::String((shownOrder + 1) * (shownOrder + 1)) + " " +
                  rysum::tr(juce::String::fromUTF8("Kan\xc3\xa4le"));
    g.drawText(info, header.withTrimmedTop(36).withHeight(18), juce::Justification::centredLeft);

    // the pyramid
    const uint64_t mask = proc.spaceGlitchMask.load();
    juce::Random noise((juce::int64)frame * 7919);
    for (int l = 0; l <= kMaxOrder; ++l)
    {
        const bool on = orderOn(l), used = l <= shownOrder;
        auto lb = orderLabelBounds(l);
        g.setColour(on ? col::rubric : col::faint);
        g.setFont(A.romanFont(16.0f));
        g.drawText(juce::String(l), lb, juce::Justification::centred);
        if (on)
        {
            g.setColour(col::rubric.withAlpha(0.7f));
            g.drawRoundedRectangle(lb.reduced(2.0f), 3.0f, 1.0f);
        }
        for (int m = -l; m <= l; ++m)
        {
            const int c = l * l + l + m;
            auto r = cellBounds(c);
            const bool picked = (mask >> c) & 1u;
            const uint8_t s = shown[(size_t)c];
            float alpha = used ? 1.0f : 0.3f;
            if ((s & 1) != 0)
            {
                // erased: the cell is a hole
                g.setColour(col::bg);
                g.fillRoundedRectangle(r, 3.0f);
                g.setColour(col::border.withAlpha(alpha));
                g.drawRoundedRectangle(r.reduced(0.5f), 3.0f, 1.0f);
            }
            else
            {
                g.setColour((picked && on ? col::ink : (picked ? col::mute : col::line)).withAlpha(alpha * (picked && on ? 0.9f : 1.0f)));
                g.fillRoundedRectangle(r, 3.0f);
                if (picked && !on)
                {
                    g.setColour(col::faint.withAlpha(alpha));
                    g.drawRoundedRectangle(r.reduced(0.5f), 3.0f, 1.0f);
                }
            }
            if ((s & 2) != 0)
            {
                // degraded: crumbs
                g.setColour(col::rubric);
                for (int k = 0; k < 9; ++k)
                    g.fillRect(r.getX() + noise.nextFloat() * (kCell - 3.0f), r.getY() + noise.nextFloat() * (kCell - 3.0f), 3.0f, 3.0f);
            }
            if ((s & 4) != 0)
            {
                g.setColour(col::rubric);
                g.drawRoundedRectangle(r.reduced(1.0f), 3.0f, 2.0f);
            }
            if (c == hoverCell)
            {
                g.setColour(col::white.withAlpha(0.6f));
                g.drawRoundedRectangle(r.expanded(1.5f), 4.0f, 1.0f);
            }
        }
        // the order's angle: a small dial at the end of its row
        if (l > 0)
        {
            const auto last = cellBounds(l * l + 2 * l);
            const juce::Point<float> ctr(last.getRight() + 22.0f, last.getCentreY());
            g.setColour(col::border.withAlpha(used ? 1.0f : 0.3f));
            g.drawEllipse(juce::Rectangle<float>(18.0f, 18.0f).withCentre(ctr), 1.0f);
            const float a = juce::degreesToRadians(shownAngle[(size_t)l]);
            g.setColour((std::abs(std::remainder(shownAngle[(size_t)l], 360.0f)) > 0.5f ? col::rubric : col::faint).withAlpha(used ? 1.0f : 0.3f));
            g.drawLine(ctr.x, ctr.y, ctr.x - 8.0f * std::sin(a), ctr.y - 8.0f * std::cos(a), 1.6f);
        }
    }

    // the two groups' headings, small caps in the rubric's red like the Spieltisch's
    g.setFont(A.romanFont(15.0f));
    g.setColour(col::rubric);
    g.drawText(rysum::tr("Aussetzer: wann, wie lange, was"), dropHead, juce::Justification::centredLeft);
    g.drawText(rysum::tr("Dauernd (Raumverfall)"), stillHead, juce::Justification::centredLeft);
    g.setColour(col::line);
    g.fillRect(dropHead.getX(), dropHead.getBottom(), dropHead.getWidth(), 1);
    g.fillRect(stillHead.getX(), stillHead.getBottom(), stillHead.getWidth(), 1);

    // the legend
    auto lg = legend.toFloat();
    g.setFont(A.romanFont(13.0f));
    auto item = [&](juce::Colour fill, bool ring, bool crumbs, const juce::String &text)
    {
        auto r = lg.removeFromLeft(16.0f).withSizeKeepingCentre(14.0f, 14.0f);
        g.setColour(fill);
        g.fillRoundedRectangle(r, 2.0f);
        if (ring)
        {
            g.setColour(col::rubric);
            g.drawRoundedRectangle(r.reduced(1.0f), 2.0f, 2.0f);
        }
        if (crumbs)
        {
            g.setColour(col::rubric);
            g.fillRect(r.getX() + 3.0f, r.getY() + 3.0f, 3.0f, 3.0f);
            g.fillRect(r.getX() + 8.0f, r.getY() + 7.0f, 3.0f, 3.0f);
        }
        g.setColour(col::dim);
        const float w = juce::GlyphArrangement::getStringWidth(A.romanFont(13.0f), text) + 18.0f;
        g.drawText(text, lg.removeFromLeft(w).withTrimmedLeft(5.0f), juce::Justification::centredLeft);
    };
    item(col::ink.withAlpha(0.9f), false, false, rysum::tr(juce::String::fromUTF8("gew\xc3\xa4hlt")));
    item(col::bg, false, false, rysum::tr(juce::String::fromUTF8("gel\xc3\xb6scht")));
    item(col::ink.withAlpha(0.9f), true, false, rysum::tr("gedreht"));
    item(col::ink.withAlpha(0.9f), false, true, rysum::tr("zersetzt"));
}

void SpaceGlitchPanel::resized()
{
    auto r = getLocalBounds().reduced(18, 14);
    header = r.removeFromTop(58);
    auto left = r.removeFromLeft(440);
    r.removeFromLeft(20);
    pyramid = left.removeFromTop((int)(kRowH * (kMaxOrder + 1) + 12.0f));
    left.removeFromTop(10);
    legend = left.removeFromTop(22);
    left.removeFromTop(12);
    auto b = left.removeFromTop(26);
    for (auto *bt : {&allBtn, &noneBtn, &noWBtn, &invertBtn})
    {
        bt->setBounds(b.removeFromLeft(96));
        b.removeFromLeft(8);
    }
    left.removeFromTop(16);
    stillHead = left.removeFromTop(22);
    left.removeFromTop(4);
    const int sh = juce::jmin(34, left.getHeight() / (int)stillRows.size());
    for (auto &row : stillRows)
        row->setBounds(left.removeFromTop(sh));
    dropHead = r.removeFromTop(22);
    r.removeFromTop(6);

    auto line = [&](juce::Label &l, juce::ComboBox &c)
    {
        auto row = r.removeFromTop(26);
        l.setBounds(row.removeFromLeft(130));
        c.setBounds(row);
        r.removeFromTop(6);
    };
    line(triggerLabel, trigger);
    line(stepLabel, step);
    r.removeFromTop(2);
    const int rh = juce::jmin(36, r.getHeight() / (int)rows.size());
    for (auto &row : rows)
        row->setBounds(r.removeFromTop(rh));
}

SpaceGlitchWindow::SpaceGlitchWindow(RysumProcessor &p)
    : DocumentWindow(rysum::tr("Raumglitch"), col::panel, DocumentWindow::closeButton)
{
    setUsingNativeTitleBar(true);
    setContentOwned(new SpaceGlitchPanel(p), true);
    centreWithSize(getWidth(), getHeight());
}
} // namespace rysum::ui
