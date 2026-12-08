#pragma once
// The Rysum look for films: captions, subtitles, title cards, lower thirds, transitions and the grain, drawn with
// the plugin's own means (Theme.h: its palette, Rysum Fell and Unifraktur, the thick-thin rule with the lozenge,
// the red initial, the grain tile) - the same as on its panels and in the paper.
//
// The definition is scripts/video/rysum-style.json: the values here are its defaults, and --style <file> reads
// it (or a copy with changes) over them. Sizes are in pixels of the 1080-wide frame; "safe" is the margin the
// apps' own buttons and text leave free (Reels/TikTok/Shorts lay theirs over the bottom and the right edge).
#include "Theme.h"

namespace rysum::film
{
namespace col = rysum::ui::col;

struct Safe
{
    int top = 0, bottom = 0, left = 0, right = 0;
};

struct FormatStyle
{
    Safe safe;
    float caption = 46;      // subtitle / caption text height
    float lowerTitle = 54;   // lower third: the name (spaced capitals, red initial)
    float lowerSub = 36;     // lower third: the line under it (italic)
    float cardTitle = 120;   // title card: Fraktur
    float cardSub = 44;      // title card: the line under the rule (italic)
    float cardCredit = 28;   // title card: credits at the foot (italic)
    float rule = 3;          // the thick rule (the thin one: a third of it)
    float grainScale = 1.5f; // the grain tile's size (1 = 256 px)
};

struct Style
{
    juce::Colour bg = col::bg, ink = col::ink, ink2 = col::dim, muted = col::faint, rule = col::border, rubric = col::rubric,
                 rubricLight{0xffcf6a4e};
    float plateAlpha = 0.80f;      // the plate under a caption (the background colour, with grain)
    float filmGrain = 0.45f;       // the grain over a whole film (0 = none)
    float cardGrain = 1.0f;        // the grain on title cards and dips (as on the plugin's panels)
    float fadeIn = 0.35f, fadeOut = 0.35f; // captions and lower thirds come and go
    float ruleDraw = 0.45f;        // s: the lower third's rule drawn from left to right
    float dip = 0.6f;              // s: a transition, through the background colour
    FormatStyle vertical, square, landscape;

    Style()
    {
        vertical.safe = {250, 480, 72, 160};
        vertical.caption = 50; vertical.lowerTitle = 56; vertical.lowerSub = 38;
        vertical.cardTitle = 132; vertical.cardSub = 46; vertical.cardCredit = 30;
        square.safe = {64, 110, 64, 64};
        square.caption = 44; square.lowerTitle = 50; square.lowerSub = 34;
        square.cardTitle = 120; square.cardSub = 42; square.cardCredit = 28;
        landscape.safe = {64, 96, 112, 112};
        landscape.caption = 46; landscape.lowerTitle = 52; landscape.lowerSub = 34;
        landscape.cardTitle = 140; landscape.cardSub = 44; landscape.cardCredit = 28;
    }

    const FormatStyle &forFormat(int w, int h) const { return h > w ? vertical : (w > h ? landscape : square); }

    /** reads a style file (rysum-style.json) over the defaults; false and why if it cannot */
    bool load(const juce::File &f, juce::String &error)
    {
        const auto v = juce::JSON::parse(f);
        if (!v.isObject())
        {
            error = "the style " + f.getFullPathName() + " is not readable JSON";
            return false;
        }
        auto colour = [](const juce::var &c, juce::Colour &out)
        {
            if (c.isString())
                out = juce::Colour::fromString("ff" + c.toString().trimCharactersAtStart("#"));
        };
        // (the palette under the names of Theme.h's col::, shared with assemble-video.ps1)
        const auto &cs = v["colors"];
        colour(cs["bg"], bg);
        colour(cs["ink"], ink);
        colour(cs["dim"], ink2);
        colour(cs["faint"], muted);
        colour(cs["border"], rule);
        colour(cs["rubric"], rubric);
        colour(cs["rubricLight"], rubricLight);
        auto num = [](const juce::var &x, float &out)
        {
            if (x.isDouble() || x.isInt() || x.isInt64())
                out = (float)(double)x;
        };
        const auto &fx = v["look"];
        num(fx["plateAlpha"], plateAlpha);
        num(fx["filmGrain"], filmGrain);
        num(fx["cardGrain"], cardGrain);
        num(fx["fadeIn"], fadeIn);
        num(fx["fadeOut"], fadeOut);
        num(fx["ruleDraw"], ruleDraw);
        num(fx["dip"], dip);
        auto fmt = [&](const juce::var &x, FormatStyle &o)
        {
            if (!x.isObject())
                return;
            const auto &s = x["safe"];
            if (s.isObject())
                o.safe = {(int)s["top"], (int)s["bottom"], (int)s["left"], (int)s["right"]};
            const auto &z = x["sizes"];
            num(z["caption"], o.caption);
            num(z["lowerTitle"], o.lowerTitle);
            num(z["lowerSub"], o.lowerSub);
            num(z["cardTitle"], o.cardTitle);
            num(z["cardSub"], o.cardSub);
            num(z["cardCredit"], o.cardCredit);
            num(z["rule"], o.rule);
            num(x["grainScale"], o.grainScale);
        };
        const auto &fm = v["formats"];
        fmt(fm["vertical"], vertical);
        fmt(fm["square"], square);
        fmt(fm["landscape"], landscape);
        return true;
    }
};

// ---------------------------------------------------------------------------------------------------------
// fonts (the plugin's own, from its binary data)
inline juce::Font fell(float h) { return juce::Font(juce::FontOptions(ui::Assets::get().fell).withHeight(h)); }
inline juce::Font fellItalic(float h) { return juce::Font(juce::FontOptions(ui::Assets::get().fellItalic).withHeight(h)); }
inline juce::Font fraktur(float h) { return juce::Font(juce::FontOptions(ui::Assets::get().fraktur).withHeight(h)); }

inline juce::String upper(const juce::String &s)
{
    // (umlauts by hand: toUpperCase follows the C locale for them)
    return s.toUpperCase()
        .replace(juce::String::fromUTF8("\xc3\xa4"), juce::String::fromUTF8("\xc3\x84"))
        .replace(juce::String::fromUTF8("\xc3\xb6"), juce::String::fromUTF8("\xc3\x96"))
        .replace(juce::String::fromUTF8("\xc3\xbc"), juce::String::fromUTF8("\xc3\x9c"));
}

inline float ease(float u)
{
    u = juce::jlimit(0.0f, 1.0f, u);
    return u * u * (3.0f - 2.0f * u);
}

/** how present an element is at t (0..1): faded in from start, out towards end */
inline float presence(double t, double start, double end, double in, double out)
{
    if (t < start || t > end)
        return 0.0f;
    return ease((float)juce::jmin(1.0, (t - start) / juce::jmax(0.001, in), (end - t) / juce::jmax(0.001, out)));
}

// ---------------------------------------------------------------------------------------------------------
// the pieces
/** the grain tile over an area (the plugin's panels: 1.0; over a film: lighter) */
inline void grain(juce::Graphics &g, juce::Rectangle<float> r, float opacity, float scale)
{
    const auto &t = ui::Assets::get().grainTile;
    if (!t.isValid() || opacity <= 0.0f)
        return;
    juce::Graphics::ScopedSaveState ss(g);
    g.reduceClipRegion(r.toNearestInt());
    g.setTiledImageFill(t, 0, 0, opacity);
    if (std::abs(scale - 1.0f) > 0.01f)
        g.addTransform(juce::AffineTransform::scale(scale));
    const auto rr = std::abs(scale - 1.0f) > 0.01f ? r.transformedBy(juce::AffineTransform::scale(1.0f / scale)) : r;
    g.fillRect(rr);
}

/** the thick-thin double rule with the red lozenge at its end, drawn up to `upTo` (0..1) of its length */
inline void doubleRule(juce::Graphics &g, const Style &st, float x0, float x1, float y, float thick, float upTo, float alpha)
{
    const float x = x0 + (x1 - x0) * juce::jlimit(0.0f, 1.0f, upTo);
    g.setColour(st.ink.withMultipliedAlpha(0.9f * alpha));
    g.fillRect(x0, y, x - x0, thick);
    g.setColour(st.ink.withMultipliedAlpha(0.45f * alpha));
    g.fillRect(x0, y + thick * 2.3f, x - x0, juce::jmax(1.0f, thick * 0.4f));
    if (upTo > 0.02f)
    {
        g.setColour(st.rubric.withMultipliedAlpha(alpha));
        ui::drawLozenge(g, {x - thick * 0.6f, y + thick * 1.3f}, thick * 2.0f, thick * 3.0f);
    }
}

/** spaced capitals with a red initial (as the plugin's section heads); returns the width used */
inline float initialCaps(juce::Graphics &g, const Style &st, const juce::String &text, float x, float baselineTop, float h,
                         float alpha, juce::Justification just = juce::Justification::centredLeft, float width = 0)
{
    const auto up = upper(text);
    if (up.isEmpty())
        return 0;
    const auto initial = up.substring(0, 1), rest = up.substring(1);
    const auto big = fell(h * 1.3f), small = fell(h).withExtraKerningFactor(0.14f);
    const float iw = juce::GlyphArrangement::getStringWidth(big, initial) + h * 0.06f;
    const float rw = juce::GlyphArrangement::getStringWidth(small, rest);
    float x0 = x;
    if (just.testFlags(juce::Justification::horizontallyCentred) && width > 0)
        x0 = x + (width - iw - rw) * 0.5f;
    g.setColour(st.rubric.brighter(0.25f).withMultipliedAlpha(alpha));
    g.setFont(big);
    g.drawText(initial, juce::Rectangle<float>(x0, baselineTop - h * 0.2f, iw + h, h * 1.5f), juce::Justification::centredLeft);
    g.setColour(st.ink.withMultipliedAlpha(alpha));
    g.setFont(small);
    g.drawText(rest, juce::Rectangle<float>(x0 + iw, baselineTop, rw + h, h * 1.3f), juce::Justification::centredLeft);
    return iw + rw;
}

/** a caption or subtitle: Rysum Fell on a plate of the background colour with grain, a hairline round it, above
    the bottom safe margin (at most two lines) */
inline void caption(juce::Graphics &g, const Style &st, int w, int h, const juce::String &text, float alpha)
{
    if (text.isEmpty() || alpha <= 0.0f)
        return;
    const auto &fs = st.forFormat(w, h);
    const float size = fs.caption;
    const auto font = fell(size);
    const float maxW = (float)(w - fs.safe.left - fs.safe.right) - size * 1.2f;
    juce::GlyphArrangement ga;
    ga.addJustifiedText(font, text, 0, 0, maxW, juce::Justification::centred);
    const int lines = juce::jlimit(1, 3, (int)std::ceil(ga.getBoundingBox(0, -1, true).getHeight() / (font.getHeight() * 1.02f)));
    float tw = 0;
    for (int i = 0; i < ga.getNumGlyphs(); ++i)
        tw = juce::jmax(tw, ga.getGlyph(i).getRight());
    const float padX = size * 0.6f, padY = size * 0.32f;
    const float bw = juce::jmin(maxW, tw) + 2 * padX, bh = lines * font.getHeight() * 1.08f + 2 * padY;
    const float cx = fs.safe.left + (w - fs.safe.left - fs.safe.right) * 0.5f;
    const auto plate = juce::Rectangle<float>(cx - bw * 0.5f, (float)(h - fs.safe.bottom) - bh, bw, bh);
    g.setColour(st.bg.withAlpha(st.plateAlpha * alpha));
    g.fillRect(plate);
    grain(g, plate, st.cardGrain * 0.6f * alpha, fs.grainScale);
    g.setColour(st.rule.withMultipliedAlpha(alpha));
    g.drawRect(plate, juce::jmax(1.0f, fs.rule * 0.5f));
    g.setColour(st.ink.withMultipliedAlpha(alpha));
    g.setFont(font);
    g.drawFittedText(text, plate.reduced(padX, padY).toNearestInt(), juce::Justification::centred, 3, 0.9f);
}

/** a lower third: the name in spaced capitals with a red initial, the thick-thin rule drawn in under it, a line
    in italic below; at the left safe margin, above where captions sit */
inline void lowerThird(juce::Graphics &g, const Style &st, int w, int h, const juce::String &title, const juce::String &sub,
                       double t, double start, double end)
{
    const float a = presence(t, start, end, st.fadeIn, st.fadeOut);
    if (a <= 0.0f)
        return;
    const auto &fs = st.forFormat(w, h);
    const float x0 = (float)fs.safe.left, x1 = (float)(w - fs.safe.right);
    const float ruleY = (float)(h - fs.safe.bottom) - fs.caption * 3.2f - fs.lowerSub * 1.6f;
    const float titleTop = ruleY - fs.lowerTitle * 1.45f;
    const float width = juce::jmin(x1 - x0, (float)w * 0.62f);
    // (a soft shade behind, so it reads on any picture)
    const auto shade = juce::Rectangle<float>(0, titleTop - fs.lowerTitle * 0.5f, x0 + width + fs.lowerTitle, ruleY + fs.lowerSub * 2.2f - (titleTop - fs.lowerTitle * 0.5f));
    g.setGradientFill(juce::ColourGradient(st.bg.withAlpha(0.62f * a), shade.getX(), 0, st.bg.withAlpha(0.0f), shade.getRight(), 0, false));
    g.fillRect(shade);
    initialCaps(g, st, title, x0, titleTop, fs.lowerTitle, a);
    const float drawn = ease((float)((t - start) / juce::jmax(0.05, (double)st.ruleDraw)));
    doubleRule(g, st, x0, x0 + width, ruleY, fs.rule, drawn, a);
    if (sub.isNotEmpty())
    {
        g.setColour(st.ink2.withMultipliedAlpha(a));
        g.setFont(fellItalic(fs.lowerSub));
        g.drawText(sub, juce::Rectangle<float>(x0, ruleY + fs.rule * 4.0f, width, fs.lowerSub * 1.4f), juce::Justification::centredLeft);
    }
}

/** a title card: the whole frame the background with its grain, the title in Fraktur with a red initial, the
    double rule, a line in italic, credits at the foot */
inline void titleCard(juce::Graphics &g, const Style &st, int w, int h, const juce::String &title, const juce::String &sub,
                      const juce::String &credit, float alpha)
{
    if (alpha <= 0.0f)
        return;
    const auto &fs = st.forFormat(w, h);
    const auto full = juce::Rectangle<float>(0, 0, (float)w, (float)h);
    g.setColour(st.bg.withAlpha(alpha));
    g.fillRect(full);
    grain(g, full, st.cardGrain * alpha, fs.grainScale);
    const float x0 = (float)fs.safe.left, x1 = (float)(w - fs.safe.right), cw = x1 - x0;
    const float cy = fs.safe.top + (h - fs.safe.top - fs.safe.bottom) * 0.45f;
    // the title: Fraktur, its first letter in the rubric red (smaller when long, two lines at most)
    auto font = fraktur(fs.cardTitle);
    while (juce::GlyphArrangement::getStringWidth(font, title) > cw * 1.9f && font.getHeight() > fs.cardTitle * 0.45f)
        font = fraktur(font.getHeight() * 0.92f);
    juce::GlyphArrangement ga;
    ga.addJustifiedText(font, title, x0, 0, cw, juce::Justification::centred);
    const auto bb = ga.getBoundingBox(0, -1, true);
    const float dy = cy - bb.getBottom();
    ga.moveRangeOfGlyphs(0, -1, 0, dy);
    for (int i = 0; i < ga.getNumGlyphs(); ++i)
    {
        const bool initial = i == 0;
        g.setColour((initial ? st.rubric.brighter(0.2f) : st.ink).withMultipliedAlpha(alpha));
        ga.getGlyph(i).draw(g);
    }
    // the rule, centred, a third of the width
    const float rw = cw * 0.55f;
    doubleRule(g, st, x0 + cw * 0.5f - rw * 0.5f, x0 + cw * 0.5f + rw * 0.5f, cy + fs.cardTitle * 0.28f, fs.rule, 1.0f, alpha);
    if (sub.isNotEmpty())
    {
        g.setColour(st.ink2.withMultipliedAlpha(alpha));
        g.setFont(fellItalic(fs.cardSub));
        g.drawFittedText(sub, juce::Rectangle<float>(x0, cy + fs.cardTitle * 0.28f + fs.rule * 6.0f, cw, fs.cardSub * 2.6f).toNearestInt(),
                         juce::Justification::centredTop, 2, 0.9f);
    }
    if (credit.isNotEmpty())
    {
        g.setColour(st.muted.withMultipliedAlpha(alpha));
        g.setFont(fellItalic(fs.cardCredit));
        g.drawFittedText(credit, juce::Rectangle<float>(x0, (float)(h - fs.safe.bottom) - fs.cardCredit * 3.0f, cw, fs.cardCredit * 2.8f).toNearestInt(),
                         juce::Justification::centredBottom, 2, 0.9f);
    }
}

/** a transition: through the background colour and its grain (u: 0..1 over the dip; opaque in the middle), the
    lozenge glinting at the turn */
inline void dip(juce::Graphics &g, const Style &st, int w, int h, float u)
{
    const float a = 1.0f - std::abs(2.0f * juce::jlimit(0.0f, 1.0f, u) - 1.0f);
    if (a <= 0.0f)
        return;
    const auto &fs = st.forFormat(w, h);
    const float e = ease(a);
    const auto full = juce::Rectangle<float>(0, 0, (float)w, (float)h);
    g.setColour(st.bg.withAlpha(e));
    g.fillRect(full);
    grain(g, full, st.cardGrain * e, fs.grainScale);
    g.setColour(st.rubric.withMultipliedAlpha(e * e));
    ui::drawLozenge(g, {w * 0.5f, h * 0.5f}, fs.rule * 3.0f, fs.rule * 4.5f);
}
} // namespace rysum::film
