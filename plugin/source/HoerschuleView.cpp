#include "HoerschuleView.h"

namespace rysum::ui
{
namespace
{
constexpr int kTestTrials = 24, kCompareTrials = 12, kWindow = 10;
constexpr float kBaseDb = -6.0f;
const char *const kModeNames[]{"Vorf\xc3\xbchren", "\xc3\x9c" "ben", "Test", "Vergleich"};
double nowS()
{
    return juce::Time::getMillisecondCounterHiRes() * 0.001;
}
} // namespace

HoerschuleView::HoerschuleView(RysumProcessor &p) : proc(p)
{
    setWantsKeyboardFocus(true);
    back.onClick = [this]
    {
        stop();
        if (onBack)
            onBack();
    };
    addAndMakeVisible(back);
    const char *tips[]{
        "Spielt die Richtungen der Reihe nach vor und zeigt sie dabei: zum Kennenlernen des Codes.",
        "Ein Klang aus einer zuf\xc3\xa4lligen Richtung; du klickst, woher er kam, danach siehst du die "
        "richtige Richtung. Erst vier Richtungen, dann acht, dann jede \xe2\x80\x93 je nachdem, wie gut es geht.",
        "24 Kl\xc3\xa4nge aus beliebigen Richtungen, ohne Auswertung dazwischen: f\xc3\xbcr vorher / nachher.",
        "Derselbe Test in Stereo, Transaural und Gelernter Raum, in zuf\xc3\xa4lliger Reihenfolge (je 12 "
        "Kl\xc3\xa4nge). Die Ausgabe wird dazu umgeschaltet und danach zur\xc3\xbc" "ckgestellt."};
    for (int m = 0; m < hoer::kNumModes; ++m)
    {
        auto &b = modeButtons[(size_t)m];
        b.setButtonText(rysum::tr(kModeNames[m]));
        b.setTooltip(rysum::tr(tips[m]));
        b.setClickingTogglesState(false);
        b.onClick = [this, m]
        {
            if (!running)
                setMode(m);
        };
        addAndMakeVisible(b);
    }
    stimulus.addItem(rysum::tr("Rauschen"), 1);
    stimulus.addItem(rysum::tr("Pfeifenton"), 2);
    stimulus.addItem(rysum::tr("abwechselnd"), 3);
    stimulus.setSelectedId(1, juce::dontSendNotification);
    stimulus.setTooltip(rysum::tr("Der Klang der Proben: ein Rauschsto\xc3\x9f, ein orgelartiger Ton "
                                  "(zuf\xc3\xa4llige H\xc3\xb6he) oder beides im Wechsel. Jede Probe ist "
                                  "\xc2\xb1" "6 dB lauter oder leiser (die Lautst\xc3\xa4rke verr\xc3\xa4t nichts)."));
    addAndMakeVisible(stimulus);
    positionLabel.setText(rysum::tr("Sitzplatz"), juce::dontSendNotification);
    positionLabel.setFont(Assets::get().monoFont(11.0f));
    positionLabel.setColour(juce::Label::textColourId, col::mute);
    addAndMakeVisible(positionLabel);
    position.setText("mitte", juce::dontSendNotification);
    position.setTooltip(rysum::tr("Wo du sitzt (kommt ins Protokoll), z. B. \xe2\x80\x9emitte\xe2\x80\x9c, "
                                  "\xe2\x80\x9e" "1 m links\xe2\x80\x9c, \xe2\x80\x9e" "Ecke\xe2\x80\x9c"));
    addAndMakeVisible(position);
    startButton.onClick = [this]
    {
        if (running)
            stop();
        else
            start();
    };
    addAndMakeVisible(startButton);
    replayButton.onClick = [this]
    {
        if (running && phase == Asking && mode != hoer::Test && mode != hoer::Compare)
            play();
    };
    replayButton.setTooltip(rysum::tr("Dieselbe Probe noch einmal (nur beim \xc3\x9c" "ben)"));
    addAndMakeVisible(replayButton);
    answerButton.onClick = [this] { submit(); };
    addAndMakeVisible(answerButton);
    setMode(hoer::Practice);
    reloadStats();
}

HoerschuleView::~HoerschuleView()
{
    stop();
}

void HoerschuleView::visibilityChanged()
{
    if (!isVisible())
        stop();
    else
    {
        reloadStats();
        grabKeyboardFocus();
    }
}

void HoerschuleView::setMode(int m)
{
    mode = juce::jlimit(0, hoer::kNumModes - 1, m);
    for (int i = 0; i < hoer::kNumModes; ++i)
        modeButtons[(size_t)i].setToggleState(i == mode, juce::dontSendNotification);
    repaint();
}

juce::String HoerschuleView::outputName() const
{
    if (auto *c = dynamic_cast<juce::AudioParameterChoice *>(proc.apvts.getParameter("output")))
        return c->getCurrentChoiceName();
    return {};
}

void HoerschuleView::setOutput(int choice)
{
    if (auto *o = proc.apvts.getParameter("output"))
        o->setValueNotifyingHost(o->convertTo0to1((float)choice));
}

void HoerschuleView::start()
{
    running = true;
    session = juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S");
    trialNo = blockTrials = 0;
    recent.clear();
    showStep = 0;
    lastResult.clear();
    level = mode == hoer::Practice ? 0 : 2;
    startButton.setButtonText("Stop");
    if (mode == hoer::Compare)
    {
        outputBefore = juce::roundToInt(proc.apvts.getRawParameterValue("output")->load());
        compareOrder = {0, RysumProcessor::kTransauralOutput, RysumProcessor::kLearnedOutput};
        for (int i = (int)compareOrder.size() - 1; i > 0; --i)
            std::swap(compareOrder[(size_t)i], compareOrder[(size_t)rng.nextInt(i + 1)]);
        compareBlock = 0;
        setOutput(compareOrder[0]);
        phase = Waiting;
        phaseUntil = nowS() + 1.0;
    }
    else
        nextTrial();
    startTimerHz(30);
    grabKeyboardFocus();
    repaint();
}

void HoerschuleView::stop()
{
    if (!running)
        return;
    running = false;
    phase = Idle;
    stopTimer();
    if (outputBefore >= 0)
    {
        setOutput(outputBefore); // (Vergleich: back to the output from before)
        outputBefore = -1;
    }
    startButton.setButtonText("Start");
    message.clear();
    reloadStats();
    repaint();
}

void HoerschuleView::nextTrial()
{
    haveAz = haveEl = false;
    answer = {};
    if (mode == hoer::Show)
    {
        static const hoer::Dir tour[]{{0, 0},    {45, 0}, {90, 0},  {135, 0}, {180, 0}, {-135, 0}, {-90, 0},
                                      {-45, 0},  {0, 70}, {0, -45}, {0, 35},  {180, 35}, {90, 35}, {-90, 35}};
        truth = tour[(size_t)(showStep++ % (int)std::size(tour))];
        gainDb = 0.0f;
    }
    else
    {
        truth = hoer::drawDirection(level, rng);
        gainDb = hoer::drawRoving(rng);
    }
    const int sel = stimulus.getSelectedId() - 1;
    stimKind = sel == 2 ? (trialNo % 2) : juce::jlimit(0, 1, sel);
    stimKey = 48 + rng.nextInt(25);
    ++trialNo;
    ++blockTrials;
    play();
    phase = mode == hoer::Show ? Feedback : Asking;
    phaseUntil = nowS() + 1.8;
    repaint();
}

void HoerschuleView::play()
{
    proc.hoerProbe(truth.az, truth.el, stimKind, stimKey, kBaseDb + gainDb);
    soundAt = nowS();
}

void HoerschuleView::submit()
{
    if (!running || phase != Asking || !haveAz)
        return;
    if (!haveEl)
        answer.el = 0.0f;
    hoer::Trial t;
    t.time = juce::Time::getCurrentTime().toISO8601(false).substring(0, 19);
    t.session = session;
    t.mode = mode;
    t.output = outputName();
    t.design = proc.isLearned() ? proc.learnedDesignId() : juce::String("-");
    t.truth = truth;
    t.answer = mode == hoer::Practice ? hoer::snap(level, answer) : answer;
    t.error = hoer::angleBetween(truth, t.answer);
    t.confusion = hoer::frontBackConfusion(truth, t.answer);
    t.reaction = nowS() - soundAt;
    t.position = position.getText().trim();
    t.level = level;
    t.stimulus = stimKind;
    t.gainDb = gainDb;
    if (hoer::append(logDir, t))
        ++logged;
    answer = t.answer;
    if (mode == hoer::Practice)
    {
        const bool right = hoer::isRight(level, truth, answer);
        recent.push_back(right);
        if ((int)recent.size() > kWindow)
            recent.erase(recent.begin());
        int n = 0;
        for (bool b : recent)
            n += b ? 1 : 0;
        lastResult = (right ? rysum::tr("richtig") : rysum::tr("daneben")) + juce::String::fromUTF8(" \xc2\xb7 ") +
                     juce::String(juce::roundToInt(t.error)) + juce::String::fromUTF8("\xc2\xb0") +
                     (t.confusion ? juce::String::fromUTF8(" \xc2\xb7 ") + rysum::tr("vorn / hinten vertauscht")
                                  : juce::String());
        if ((int)recent.size() >= kWindow)
        {
            const double rate = n / (double)recent.size();
            if (rate >= 0.8 && level < 2)
            {
                ++level;
                recent.clear();
                lastResult << juce::String::fromUTF8(" \xc2\xb7 ") << rysum::tr("n\xc3\xa4" "chste Stufe");
            }
            else if (rate < 0.4 && level > 0)
            {
                --level;
                recent.clear();
                lastResult << juce::String::fromUTF8(" \xc2\xb7 ") << rysum::tr("eine Stufe zur\xc3\xbc" "ck");
            }
        }
        phase = Feedback;
        phaseUntil = nowS() + 1.6;
    }
    else
    {
        lastResult.clear();
        phase = Pause;
        phaseUntil = nowS() + 0.7;
    }
    repaint();
}

void HoerschuleView::finishBlock()
{
    if (mode == hoer::Compare && compareBlock + 1 < (int)compareOrder.size())
    {
        ++compareBlock;
        blockTrials = 0;
        setOutput(compareOrder[(size_t)compareBlock]);
        phase = Waiting;
        phaseUntil = nowS() + 1.0;
        return;
    }
    message = rysum::tr("fertig");
    stop();
}

void HoerschuleView::timerCallback()
{
    if (!running)
        return;
    const double t = nowS();
    switch (phase)
    {
    case Waiting:
        // (Vergleich: the new output's decoder must be made first)
        message = rysum::tr("Ausgabe: ") + outputName() + juce::String::fromUTF8(" \xe2\x80\xa6");
        if (t >= phaseUntil && proc.outputReady())
        {
            message = rysum::tr("Block ") + juce::String(compareBlock + 1) + "/" +
                      juce::String((int)compareOrder.size()) + ": " + outputName();
            nextTrial();
        }
        repaint();
        break;
    case Feedback:
    case Pause:
        if (t >= phaseUntil)
        {
            const int limit = mode == hoer::Test ? kTestTrials : mode == hoer::Compare ? kCompareTrials : 0;
            if (limit > 0 && blockTrials >= limit)
                finishBlock();
            else
                nextTrial();
        }
        break;
    default:
        break;
    }
}

void HoerschuleView::reloadStats()
{
    stats = hoer::sessions(hoer::readAll(logDir));
    repaint();
}

bool HoerschuleView::keyPressed(const juce::KeyPress &k)
{
    if (k == juce::KeyPress::spaceKey || k == juce::KeyPress::returnKey)
    {
        submit();
        return true;
    }
    if (k.getTextCharacter() == 'r' || k.getTextCharacter() == 'R')
    {
        replayButton.triggerClick();
        return true;
    }
    if (k == juce::KeyPress::escapeKey)
    {
        stop();
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// answering
// ---------------------------------------------------------------------------
juce::Point<float> HoerschuleView::onPad(hoer::Dir d) const
{
    // the top view: the listener in the middle looking up the screen; the horizon on the circle
    const auto c = padArea.toFloat().getCentre();
    const float r = 0.42f * (float)juce::jmin(padArea.getWidth(), padArea.getHeight());
    const float a = juce::degreesToRadians(d.az);
    return {c.x - r * std::sin(a), c.y - r * std::cos(a)};
}

float HoerschuleView::stripY(float el) const
{
    const auto s = stripArea.toFloat().reduced(0.0f, 10.0f);
    return s.getY() + (90.0f - el) / 180.0f * s.getHeight();
}

void HoerschuleView::pick(juce::Point<float> p)
{
    if (!running || phase != Asking)
        return;
    if (padArea.contains(p.toInt()))
    {
        const auto c = padArea.toFloat().getCentre();
        if (p.getDistanceFrom(c) < 6.0f)
            return;
        answer.az = juce::radiansToDegrees(std::atan2(-(p.x - c.x), -(p.y - c.y)));
        haveAz = true;
    }
    else if (stripArea.contains(p.toInt()))
    {
        const auto s = stripArea.toFloat().reduced(0.0f, 10.0f);
        answer.el = juce::jlimit(-90.0f, 90.0f, 90.0f - (p.y - s.getY()) / s.getHeight() * 180.0f);
        haveEl = true;
        if (!haveAz && std::abs(answer.el) > 60.0f)
        {
            answer.az = 0.0f; // (straight up or down: the direction around does not matter)
            haveAz = true;
        }
    }
    repaint();
}

void HoerschuleView::mouseDown(const juce::MouseEvent &e)
{
    grabKeyboardFocus();
    pick(e.position);
}

void HoerschuleView::mouseDrag(const juce::MouseEvent &e)
{
    pick(e.position);
}

void HoerschuleView::mouseDoubleClick(const juce::MouseEvent &e)
{
    pick(e.position);
    submit();
}

// ---------------------------------------------------------------------------
// layout and drawing
// ---------------------------------------------------------------------------
void HoerschuleView::resized()
{
    auto r = getLocalBounds().reduced(28, 18);
    auto top = r.removeFromTop(30);
    back.setBounds(top.removeFromLeft(96));
    r.removeFromTop(16);
    sideArea = r.removeFromRight(360);
    r.removeFromRight(32);
    titleArea = r.removeFromTop(30);
    r.removeFromTop(26); // (the strip's "oben")
    auto left = r;
    stripArea = left.removeFromRight(70).withTrimmedBottom(60);
    left.removeFromRight(16);
    padArea = left.withTrimmedBottom(60);
    infoArea = r.withTop(padArea.getBottom() + 26);

    auto s = sideArea;
    s.removeFromTop(30);
    auto row = s.removeFromTop(28);
    const int bw = (row.getWidth() - 3 * 4) / 4;
    for (auto &b : modeButtons)
    {
        b.setBounds(row.removeFromLeft(bw));
        row.removeFromLeft(4);
    }
    s.removeFromTop(10);
    row = s.removeFromTop(26);
    stimulus.setBounds(row.removeFromLeft(150));
    row.removeFromLeft(10);
    positionLabel.setBounds(row.removeFromLeft(64));
    position.setBounds(row);
    s.removeFromTop(10);
    row = s.removeFromTop(30);
    startButton.setBounds(row.removeFromLeft(90));
    row.removeFromLeft(6);
    replayButton.setBounds(row.removeFromLeft(100));
    row.removeFromLeft(6);
    answerButton.setBounds(row);
    s.removeFromTop(14);
    chartArea = s.withTrimmedTop(70);
}

void HoerschuleView::paint(juce::Graphics &g)
{
    auto &A = Assets::get();
    g.fillAll(col::bg);
    {
        juce::Graphics::ScopedSaveState ss(g);
        g.setOpacity(0.06f);
        drawCover(g, A.wall, getLocalBounds().toFloat(), 0.6f);
    }
    g.setColour(col::ink);
    g.setFont(A.frakturFont(30.0f));
    g.drawText(juce::String::fromUTF8("H\xc3\xb6rschule"), back.getBounds().translated(110, -2).withWidth(400),
               juce::Justification::centredLeft);
    const juce::String designNow = proc.isLearned() ? proc.learnedDesignId() : juce::String();
    drawSectionTitle(g, titleArea, "Woher kam der Klang?",
                     outputName() + (designNow.isNotEmpty() ? juce::String::fromUTF8(" \xc2\xb7 ") + designNow
                                                            : juce::String()));

    // ---- the top view
    const auto c = padArea.toFloat().getCentre();
    const float r = 0.42f * (float)juce::jmin(padArea.getWidth(), padArea.getHeight());
    g.setColour(col::panel);
    g.fillEllipse(c.x - r, c.y - r, 2 * r, 2 * r);
    g.setColour(col::border);
    g.drawEllipse(c.x - r, c.y - r, 2 * r, 2 * r, 1.2f);
    for (int a = 0; a < 360; a += 30)
    {
        const auto p = onPad({(float)a, 0.0f});
        g.drawLine(c.x + (p.x - c.x) * 0.94f, c.y + (p.y - c.y) * 0.94f, p.x, p.y, 1.0f);
    }
    g.setFont(A.monoFont(11.0f));
    g.setColour(col::mute);
    auto label = [&](float az, const juce::String &s)
    {
        const auto p = onPad({az, 0.0f});
        const auto q = c + (p - c) * 1.13f;
        g.drawText(s, juce::Rectangle<float>(80, 18).withCentre(q), juce::Justification::centred);
    };
    label(0, rysum::tr("vorn"));
    label(180, rysum::tr("hinten"));
    label(90, rysum::tr("links"));
    label(-90, rysum::tr("rechts"));
    // (you, looking up the screen)
    g.setColour(col::dim);
    juce::Path head;
    head.addEllipse(c.x - 9, c.y - 9, 18, 18);
    head.addTriangle(c.x - 5, c.y - 8, c.x + 5, c.y - 8, c.x, c.y - 16);
    g.fillPath(head);
    // ---- the height strip
    const auto sa = stripArea.toFloat();
    g.setColour(col::panel);
    g.fillRoundedRectangle(sa, 4.0f);
    g.setColour(col::border);
    g.drawRoundedRectangle(sa, 4.0f, 1.2f);
    for (int e = -90; e <= 90; e += 30)
    {
        const float y = stripY((float)e);
        g.setColour(e == 0 ? col::mute : col::border);
        g.drawLine(sa.getX() + 4, y, sa.getRight() - 4, y, e == 0 ? 1.4f : 1.0f);
    }
    g.setColour(col::mute);
    g.drawText(rysum::tr("oben"), sa.withHeight(20).translated(0, -22), juce::Justification::centred);
    g.drawText(rysum::tr("unten"), sa.withY(sa.getBottom() + 2).withHeight(20), juce::Justification::centred);
    // ---- the level's directions
    for (const auto &d : hoer::candidates(level))
    {
        g.setColour(col::faint);
        if (std::abs(d.el) < 1.0f)
            g.drawEllipse(juce::Rectangle<float>(14, 14).withCentre(onPad(d)), 1.2f);
        else
            g.drawLine(sa.getX() + 10, stripY(d.el), sa.getRight() - 10, stripY(d.el), 2.0f);
    }
    // ---- the answer, the truth
    auto mark = [&](hoer::Dir d, juce::Colour colr, bool filled, bool az, bool el)
    {
        g.setColour(colr);
        if (az)
        {
            const auto p = onPad(d);
            const auto rr = juce::Rectangle<float>(16, 16).withCentre(p);
            filled ? g.fillEllipse(rr) : g.drawEllipse(rr, 2.0f);
            g.drawLine(c.x, c.y, p.x, p.y, 0.8f);
        }
        if (el)
        {
            const float y = stripY(d.el);
            const auto rr = juce::Rectangle<float>(sa.getWidth() - 14, 8).withCentre({sa.getCentreX(), y});
            filled ? g.fillRect(rr) : g.drawRect(rr, 2.0f);
        }
    };
    const bool showTruth = running && (phase == Feedback || mode == hoer::Show);
    if (showTruth)
        mark(truth, col::rubric, true, true, true);
    if (running && mode != hoer::Show)
        mark(answer, col::ink, false, haveAz, haveEl);

    // ---- what is going on
    g.setFont(A.sansFont(14.0f));
    g.setColour(col::ink);
    juce::String line;
    if (!running)
        line = message.isNotEmpty() ? message
                                    : rysum::tr("Start dr\xc3\xbc" "cken, h\xc3\xb6ren, klicken: oben wohin, rechts wie hoch, dann Leertaste.");
    else if (mode == hoer::Show)
        line = rysum::tr("Vorf\xc3\xbchren: die rote Marke zeigt, woher es klingt");
    else if (phase == Waiting)
        line = message;
    else
    {
        line = juce::String(rysum::tr(kModeNames[mode])) + juce::String::fromUTF8(" \xc2\xb7 ") + rysum::tr("Probe ") +
               juce::String(blockTrials);
        if (mode == hoer::Practice)
            line << juce::String::fromUTF8(" \xc2\xb7 ") << rysum::tr("Stufe ") << (level + 1) << "/3";
        if (mode == hoer::Compare)
            line << juce::String::fromUTF8(" \xc2\xb7 ") << message;
        if (lastResult.isNotEmpty() && phase == Feedback)
            line << "\n" << lastResult;
    }
    g.drawFittedText(line, infoArea.withRight(stripArea.getRight()), juce::Justification::topLeft, 3);

    // ---- the side: about, and the progress over the sessions
    auto s = sideArea;
    drawSectionTitle(g, s.removeFromTop(30), rysum::tr("H\xc3\xb6ren lernen"), rysum::tr("Protokoll: Dokumente/Rysum/H\xc3\xb6rschule"));
    g.setFont(A.sansFont(11.5f));
    g.setColour(col::mute);
    g.drawFittedText(rysum::tr("Die Richtungen des Gelernten Raums stecken in Klangfarbe und Pegel, nicht in Laufzeiten "
                               "\xe2\x80\x93 man kann sie lernen wie ein ver\xc3\xa4ndertes Ohr (Hofman et al. 1998). "
                               "Ein paar Minuten am Tag \xc3\xbc" "ber einige Tage."),
                     chartArea.withHeight(60).translated(0, -66), juce::Justification::topLeft, 4);
    auto ch = chartArea.toFloat();
    drawSectionTitle(g, chartArea.withHeight(30), "Fortschritt", rysum::tr("mittlerer Fehler je Sitzung"));
    ch.removeFromTop(36);
    auto plot = ch.withTrimmedLeft(34).withTrimmedBottom(20);
    g.setColour(col::border);
    g.drawRect(plot, 1.0f);
    g.setFont(A.monoFont(10.0f));
    for (int deg : {0, 30, 60, 90})
    {
        const float y = plot.getBottom() - deg / 100.0f * plot.getHeight();
        g.setColour(col::line);
        g.drawHorizontalLine((int)y, plot.getX(), plot.getRight());
        g.setColour(col::faint);
        g.drawText(juce::String(deg) + juce::String::fromUTF8("\xc2\xb0"), juce::Rectangle<float>(plot.getX() - 34, y - 8, 30, 16),
                   juce::Justification::centredRight);
    }
    const int shown = juce::jmin(30, (int)stats.size());
    if (shown == 0)
    {
        g.setColour(col::faint);
        g.drawText(rysum::tr("noch keine Sitzung"), plot, juce::Justification::centred);
    }
    else
    {
        auto colourOf = [](const juce::String &o)
        {
            return o.startsWith("Gelernter") ? col::rubric : o.startsWith("Transaural") ? col::ink
                                                         : o.startsWith("Stereo")       ? col::faint
                                                                                        : col::mute;
        };
        const int first = (int)stats.size() - shown;
        for (int i = 0; i < shown; ++i)
        {
            const auto &st = stats[(size_t)(first + i)];
            const float x = plot.getX() + (i + 0.5f) / (float)shown * plot.getWidth();
            const float y = plot.getBottom() - (float)juce::jmin(100.0, st.meanError) / 100.0f * plot.getHeight();
            g.setColour(colourOf(st.output));
            g.fillEllipse(juce::Rectangle<float>(7, 7).withCentre({x, y}));
            // (the same output's sessions joined)
            for (int j = i - 1; j >= 0; --j)
                if (stats[(size_t)(first + j)].output == st.output)
                {
                    const auto &pv = stats[(size_t)(first + j)];
                    g.drawLine(plot.getX() + (j + 0.5f) / (float)shown * plot.getWidth(),
                               plot.getBottom() - (float)juce::jmin(100.0, pv.meanError) / 100.0f * plot.getHeight(), x, y, 1.0f);
                    break;
                }
        }
        auto legend = ch.withTop(plot.getBottom() + 4);
        for (auto [name, colr] : {std::pair<const char *, juce::Colour>{"Gelernter Raum", col::rubric},
                                  {"Transaural", col::ink},
                                  {"Stereo", col::faint}})
        {
            g.setColour(colr);
            g.fillEllipse(juce::Rectangle<float>(7, 7).withCentre({legend.getX() + 40, legend.getCentreY()}));
            g.drawText(rysum::tr(name), legend.withTrimmedLeft(48).withWidth(100), juce::Justification::centredLeft);
            legend.removeFromLeft(110);
        }
    }
}
} // namespace rysum::ui
