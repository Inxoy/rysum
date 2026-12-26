#pragma once
// A film's score (RysumVideo --score film.json): what the camera, the light and the plugin's controls do over the
// whole length of a film, written down beside the music like another voice. It is a superset of a Besetzung (title,
// patch, room, tempo, voices), so one file says everything but the notes:
//
//   "seconds": 90, "fps": 24                 the length; 48000 must divide by fps
//   "fade": [2, 6], "soundFade": [0.05, 5]   the picture from and to black, the sound's own (seconds)
//   "dark": true                             "Licht aus": the sounding pipes are the room's only lamps (also an event)
//   "preroll": 8                             seconds played unseen and unheard before the film (pipes find their places)
//   "set": { "lookPhoto": 1, ... }           parameters by their ids, in their own units, from the start
//   "auto": { "lookHour": [[0, 6.5], [80, 9, "smooth"]], "picture": [[0, 1], [40, 0]] }
//                                            parameters over time: [second, value, how it gets there: smooth (default),
//                                            linear, hold]; "picture" is the picture's own light (1 = as it is, 0 = black);
//                                            "exposure" the photograph's: 0 = it adapts like an eye, else fixed (about 0.1
//                                            in the sun, 1 .. 4 in the dark) - then a room grows dark when its lights go;
//                                            (the Klangfeld: how many times as bright as usual, 0 = as usual);
//                                            "glow" how bright a sounding pipe itself is in the picture (0 = as it is, about
//                                            1 = a flame); "air" the air's thickness (1 = as it is: a long room is pale)
//   "shots": [ { "from": 0, "look": "photo|field|print", "space": "saal|stage", "ease": "smooth|glide|linear",
//                "keys": [ { "t": 0, "eye": [x, y, z], "at": [x, y, z], "fov": 40, "focus": 6 }, ... ] } ]
//                                            a shot lasts until the next one begins (a cut). Its keys are places the
//                                            camera passes at those seconds (of the film), on one smooth curve. "saal":
//                                            metres from the Saal's corner; "stage": [aside, away, height] from the
//                                            middle of the pipes, away = towards the listener's place. "eye" / "at" can
//                                            be { "pipe": [stop, key], "off": [x, y, z] }: the camera goes with a body.
//                                            "focus": the sharp distance in metres (with lookFocus > 0)
//   "events": [ { "t": 12, "room": "Krypta" }, { "t": 30, "act": "home" }, { "t": 0, "arrange": { "stop": 1,
//               "keys": [0, 1], "at": [[x, y, z], ...] } } ]
//                                            the room changes under the held notes; acts: home, shock, clap, throw,
//                                            strike, whirl (stop, key, v, amount); arrange: pipes fly to places and stay
//                                            (their stop's movement: Schweben)
//   "titles": [ { "text": "...", "from": 2, "to": 7, "size": 0.04, "x": 0.5, "y": 0.5, "italic": true } ]
//
// PhotoStage draws the frames of "look": "photo" on the graphics card, in a context without a window.
#include "PhotoGpu.h"
#include "LightGpu.h"
#include "WalkView.h"

namespace rysum
{
bool openPanoContext(void *&handle, juce::String &why);
void closePanoContext(void *&handle);
} // namespace rysum

namespace rysum::film
{
inline float smoother(float u)
{
    u = juce::jlimit(0.0f, 1.0f, u);
    return u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f);
}

/** a value over time */
struct Line
{
    enum How { smooth, linear, hold };
    struct Point { double t; float v; How how; };
    std::vector<Point> pts;

    float at(double t) const
    {
        if (pts.empty())
            return 0.0f;
        if (t <= pts.front().t)
            return pts.front().v;
        for (size_t i = 1; i < pts.size(); ++i)
            if (t < pts[i].t)
            {
                const auto &a = pts[i - 1], &b = pts[i];
                const float u = (float)((t - a.t) / juce::jmax(1.0e-6, b.t - a.t));
                return b.how == hold ? a.v : a.v + (b.v - a.v) * (b.how == linear ? u : smoother(u));
            }
        return pts.back().v;
    }

    static Line read(const juce::var &v)
    {
        Line l;
        if (auto *arr = v.getArray())
            for (const auto &p : *arr)
                if (auto *q = p.getArray(); q != nullptr && q->size() >= 2)
                {
                    const auto how = q->size() > 2 ? (*q)[2].toString() : juce::String();
                    l.pts.push_back({(double)(*q)[0], (float)(double)(*q)[1], how == "linear" ? linear : how == "hold" ? hold : smooth});
                }
        std::stable_sort(l.pts.begin(), l.pts.end(), [](const Point &a, const Point &b) { return a.t < b.t; });
        return l;
    }
};

inline V3 readV3(const juce::var &v)
{
    V3 o{0, 0, 0};
    if (auto *a = v.getArray(); a != nullptr && a->size() >= 3)
        o = {(float)(double)(*a)[0], (float)(double)(*a)[1], (float)(double)(*a)[2]};
    return o;
}

/** a place: fixed, or a pipe's (with an offset) */
struct Place
{
    V3 p{0, 0, 0};
    int stop = -1, key = -1;
    static Place read(const juce::var &v)
    {
        Place o;
        if (v.isArray())
            o.p = readV3(v);
        else if (auto *a = v["pipe"].getArray(); a != nullptr && a->size() >= 2)
        {
            o.stop = juce::jlimit(0, kNumStops - 1, (int)(*a)[0]);
            o.key = juce::jlimit(0, kNumKeys - 1, (int)(*a)[1]);
            o.p = readV3(v["off"]);
        }
        return o;
    }
};

struct CamKey
{
    double t = 0;
    Place eye, at;
    float fov = 50, focus = 0;
};

struct Shot
{
    double from = 0;
    juce::String look = "photo";
    bool stage = false;
    enum Ease { smooth, glide, linear } ease = smooth;
    std::vector<CamKey> keys;
};

struct Event
{
    double t = 0;
    juce::var v;
};

struct Title
{
    juce::String text;
    double from = 0, to = 0;
    float size = 0.04f, x = 0.5f, y = 0.5f, fade = 1.2f;
    bool italic = false;
};

struct Score
{
    juce::var v;
    double seconds = 0, preroll = 0, fadeIn = 1, fadeOut = 2, soundIn = 0.05, soundOut = 2;
    int fps = 24;
    std::vector<std::pair<juce::String, float>> set;
    std::vector<std::pair<juce::String, Line>> lines;
    Line picture, exposure, glow, air;
    std::vector<Shot> shots;
    std::vector<Event> events;
    std::vector<Title> titles;

    bool load(const juce::File &f, juce::String &err)
    {
        v = juce::JSON::parse(f.loadFileAsString());
        if (!v.isObject())
        {
            err = "cannot read the score " + f.getFullPathName() + " as JSON";
            return false;
        }
        seconds = (double)v["seconds"];
        preroll = (double)v.getProperty("preroll", 0.0);
        fps = (int)v.getProperty("fps", 24);
        if (auto *a = v["fade"].getArray(); a != nullptr && a->size() > 1)
            fadeIn = (*a)[0], fadeOut = (*a)[1];
        soundOut = fadeOut;
        if (auto *a = v["soundFade"].getArray(); a != nullptr && a->size() > 1)
            soundIn = (*a)[0], soundOut = (*a)[1];
        if (auto *o = v["set"].getDynamicObject())
            for (const auto &p : o->getProperties())
                set.emplace_back(p.name.toString(), (float)(double)p.value);
        if (auto *o = v["auto"].getDynamicObject())
            for (const auto &p : o->getProperties())
            {
                if (p.name.toString() == "picture")
                    picture = Line::read(p.value);
                else if (p.name.toString() == "exposure")
                    exposure = Line::read(p.value);
                else if (p.name.toString() == "glow")
                    glow = Line::read(p.value);
                else if (p.name.toString() == "air")
                    air = Line::read(p.value);
                else
                    lines.emplace_back(p.name.toString(), Line::read(p.value));
            }
        if (auto *arr = v["shots"].getArray())
            for (const auto &x : *arr)
            {
                Shot s;
                s.from = (double)x["from"];
                s.look = x.getProperty("look", "photo").toString();
                s.stage = x["space"].toString() == "stage";
                const auto e = x["ease"].toString();
                s.ease = e == "linear" ? Shot::linear : e == "glide" ? Shot::glide : Shot::smooth;
                if (auto *ks = x["keys"].getArray())
                    for (const auto &k : *ks)
                    {
                        CamKey c;
                        c.t = k.hasProperty("t") ? (double)k["t"] : s.from;
                        c.eye = Place::read(k["eye"]);
                        c.at = Place::read(k["at"]);
                        c.fov = (float)(double)k.getProperty("fov", s.keys.empty() ? 50.0 : (double)s.keys.back().fov);
                        c.focus = (float)(double)k.getProperty("focus", s.keys.empty() ? 0.0 : (double)s.keys.back().focus);
                        s.keys.push_back(c);
                    }
                if (s.keys.empty())
                {
                    err = "a shot without keys (from " + juce::String(s.from) + ")";
                    return false;
                }
                shots.push_back(s);
            }
        if (auto *arr = v["events"].getArray())
            for (const auto &x : *arr)
                events.push_back({(double)x["t"], x});
        std::stable_sort(events.begin(), events.end(), [](const Event &a, const Event &b) { return a.t < b.t; });
        if (auto *arr = v["titles"].getArray())
            for (const auto &x : *arr)
            {
                Title t;
                t.text = x["text"].toString();
                t.from = x["from"];
                t.to = x["to"];
                t.size = (float)(double)x.getProperty("size", 0.04);
                t.x = (float)(double)x.getProperty("x", 0.5);
                t.y = (float)(double)x.getProperty("y", 0.5);
                t.fade = (float)(double)x.getProperty("fade", 1.2);
                t.italic = (bool)x["italic"];
                titles.push_back(t);
            }
        if (seconds <= 0 || shots.empty())
        {
            err = "a score needs \"seconds\" and at least one shot";
            return false;
        }
        return true;
    }

    int shotAt(double t) const
    {
        int s = 0;
        for (int i = 0; i < (int)shots.size(); ++i)
            if (t >= shots[(size_t)i].from - 1.0e-6)
                s = i;
        return s;
    }
};

struct Pose
{
    V3 eye, at;
    float fov, focus;
};

/** where a shot's camera is at a time: one curve through its keys (cubic, its speed at a key from the keys beside
    it; at the ends: at rest (smooth) or in passing (glide)). 'where' turns a place into metres in the Saal. */
template <typename Where> Pose poseOf(const Shot &s, double t, Where &&where)
{
    const auto &k = s.keys;
    std::vector<Pose> p;
    for (const auto &c : k)
        p.push_back({where(c.eye), where(c.at), c.fov, c.focus});
    if (t <= k.front().t || k.size() == 1)
        return p.front();
    if (t >= k.back().t)
        return p.back();
    size_t i = 1;
    while (i + 1 < k.size() && t >= k[i].t)
        ++i;
    const float h = (float)(k[i].t - k[i - 1].t), u = (float)((t - k[i - 1].t) / juce::jmax(1.0e-6f, h));
    if (s.ease == Shot::linear || (s.ease == Shot::smooth && k.size() == 2))
    {
        const float e = s.ease == Shot::linear ? u : smoother(u);
        auto mix = [e](float a, float b) { return a + (b - a) * e; };
        const auto &a = p[i - 1], &b = p[i];
        return {a.eye + (b.eye - a.eye) * e, a.at + (b.at - a.at) * e, mix(a.fov, b.fov), mix(a.focus, b.focus)};
    }
    auto curve = [&](auto get)
    {
        auto slope = [&](size_t j) -> float
        {
            if (j == 0 || j + 1 == p.size())
            {
                if (s.ease == Shot::smooth)
                    return 0.0f;
                const size_t a = j == 0 ? 0 : j - 1;
                return (get(p[a + 1]) - get(p[a])) / (float)(k[a + 1].t - k[a].t);
            }
            const float h0 = (float)(k[j].t - k[j - 1].t), h1 = (float)(k[j + 1].t - k[j].t);
            const float d0 = (get(p[j]) - get(p[j - 1])) / h0, d1 = (get(p[j + 1]) - get(p[j])) / h1;
            // (never past a key: where the direction turns, at rest; else the harmonic mean)
            return d0 * d1 <= 0.0f ? 0.0f : 3.0f * (h0 + h1) / ((2.0f * h1 + h0) / d0 + (h1 + 2.0f * h0) / d1);
        };
        const float a = get(p[i - 1]), b = get(p[i]), m0 = slope(i - 1) * h, m1 = slope(i) * h, u2 = u * u, u3 = u2 * u;
        return (2 * u3 - 3 * u2 + 1) * a + (u3 - 2 * u2 + u) * m0 + (3 * u2 - 2 * u3) * b + (u3 - u2) * m1;
    };
    Pose o;
    o.eye = {curve([](const Pose &q) { return q.eye.x; }), curve([](const Pose &q) { return q.eye.y; }), curve([](const Pose &q) { return q.eye.z; })};
    o.at = {curve([](const Pose &q) { return q.at.x; }), curve([](const Pose &q) { return q.at.y; }), curve([](const Pose &q) { return q.at.z; })};
    o.fov = curve([](const Pose &q) { return q.fov; });
    o.focus = curve([](const Pose &q) { return q.focus; });
    return o;
}

/** a line of text in the plugin's Fell type, white on the picture, coming and going softly */
inline void drawTitles(juce::Graphics &g, const std::vector<Title> &titles, int w, int h, double t)
{
    for (const auto &c : titles)
    {
        if (t < c.from || t > c.to)
            continue;
        const float a = smoother((float)juce::jmin(1.0, (t - c.from) / c.fade, (c.to - t) / c.fade));
        auto &A = rysum::ui::Assets::get();
        const float size = c.size * (float)h;
        g.setFont(juce::Font(juce::FontOptions(c.italic ? A.fellItalic : A.fell).withHeight(size)));
        g.setColour(juce::Colour(0xffe9e7e2).withAlpha(0.92f * a));
        const auto area = juce::Rectangle<float>((float)w * 0.86f, size * 1.4f * (float)juce::StringArray::fromLines(c.text).size()).withCentre({c.x * (float)w, c.y * (float)h});
        g.drawFittedText(c.text, area.toNearestInt(), juce::Justification::centred, 6, 1.0f);
    }
}

/** the photographic frames, drawn in a hidden context and read back */
class PhotoStage
{
public:
    ~PhotoStage()
    {
        if (ctx == nullptr)
            return;
        light.release();
        gpu.release();
        closePanoContext(ctx);
    }

    /** the picture is drawn 'over' times as wide and high and made smaller (finer edges) */
    bool open(int width, int height, float over, juce::String &why)
    {
        using namespace juce::gl;
        w = width;
        h = height;
        W = juce::roundToInt((float)w * over);
        H = juce::roundToInt((float)h * over);
        if (!openPanoContext(ctx, why))
            return false;
        juce::gl::loadFunctions();
        std::cout << "photograph: " << (const char *)glGetString(GL_RENDERER) << ", " << W << " x " << H << std::endl;
        if (!gpu.create(why))
            return false;
        gpu.fixScaleForTest(0);
        lightOk = light.create();
        glGenFramebuffers(2, fbo);
        glGenTextures(2, tex);
        const int ws[2]{W, w}, hs[2]{H, h};
        for (int i = 0; i < 2; ++i)
        {
            glBindTexture(GL_TEXTURE_2D, tex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, ws[i], hs[i], 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[i], 0);
        }
        return glGetError() == GL_NO_ERROR;
    }

    /** settle: how many times more this frame is drawn first (after a cut: the light probe, a face a picture, and the
        exposure need some pictures) */
    bool draw(PhotoFrame f, const LightFrame &air, juce::Image &out, int settle, const Score &s, double t)
    {
        f.exposure = s.exposure.at(t);
        f.glow = s.glow.at(t);
        f.air = s.air.pts.empty() ? 1.0f : s.air.at(t);
        using namespace juce::gl;
        for (int i = settle; i >= 0; --i)
        {
            f.frameNo = ++count;
            glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
            glViewport(0, 0, W, H);
            gpu.render(f, W, H);
        }
        if (!air.empty() && lightOk)
        {
            glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
            glViewport(0, 0, W, H);
            light.draw(air);
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo[0]);
        if (W != w || H != h)
        {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo[1]);
            glBlitFramebuffer(0, 0, W, H, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo[1]);
        }
        px.resize((size_t)(w * h * 4));
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, px.data());
        if (!out.isValid() || out.getWidth() != w || out.getHeight() != h)
            out = juce::Image(juce::Image::ARGB, w, h, true);
        juce::Image::BitmapData bd(out, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < h; ++y)
        {
            auto *to = bd.getLinePointer(y);
            std::memcpy(to, px.data() + (size_t)(h - 1 - y) * (size_t)w * 4, (size_t)w * 4);
            for (int x = 0; x < w; ++x)
                to[4 * x + 3] = 255;
        }
        return gpu.isOk();
    }
    float gpuMs() const { return gpu.gpuMs(); }

private:
    void *ctx = nullptr;
    PhotoGpu gpu;
    LightGpu light;
    bool lightOk = false;
    int w = 0, h = 0, W = 0, H = 0;
    uint32_t count = 0;
    unsigned int fbo[2]{}, tex[2]{};
    std::vector<uint8_t> px;
};
} // namespace rysum::film
