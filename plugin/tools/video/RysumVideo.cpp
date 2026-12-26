// RysumVideo: short films of the plugin, rendered offline and frame by frame (no screen capture). The sound
// goes through the whole plugin as in a host, the pictures are the 3D Saal (and the plugin's pages) drawn off
// screen in step with it: every frame lasts exactly 48000 / fps samples. The frames are piped into ffmpeg
// (H.264); the sound is written beside them as a WAV - scripts/make-video.ps1 puts them together.
//
//   RysumVideo --samples <folder> --out <folder> [options]
//     --midi <file.mid>        the piece (a standard MIDI file); without it a few bars to show the room
//     --besetzung <file.json>  which track plays which stops (see plugin/README.md, "Filme");
//                              "raw": true on a voice: its notes as written (the room keyboard, e.g. dance figures)
//     --list                   only list the MIDI file's tracks (number, name, notes, range) and stop
//     --patch <name|file>      a patch (.rysum file, or a part of a name in the patch folder)
//     --room <name>            one of the built-in rooms (Kapelle, Hallenkirche, ..., Kathedrale)
//     --camera <preset>        front | orbit | nave | dolly | rise | still     (default orbit)
//     --view <what>            saal | page:<name> | split:<name>   (pages: spieltisch raum saal klang effekte
//                              mod orgel lautsprecher verlauf hoerschule hex; default saal)
//     --formats <list>         vertical,square,landscape (1080x1920, 1080x1080, 1920x1080; default vertical)
//     --seconds <s>            length (default: the piece plus its tail, at most 90 s)
//     --start <s>              where in the piece to begin
//     --tail <s>               after the last note (default 4)
//     --tempo <factor>         faster (> 1) or slower
//     --fps <n>                frames per second (48000 must divide by it; default 30)
//     --output <mode>          binaural | stereo (default binaural)
//     --ears <where>           camera | fixed (the listener moves with the camera, or stays at its place)
//     --caption <text>         a line of text near the bottom, in the Rysum style (default none)
//     --subtitles <file.srt>   timed captions (SubRip; times from the film's start), in the Rysum style
//     --style <file.json>      the look (scripts/video/rysum-style.json, or a changed copy; default: built in)
//     --grain <0..1>           the paper grain over the picture (default: the style's filmGrain, 0.45; 0 = none)
//     --fade <in,out>          s of fade from and to the background colour (default 0.4,0.6; 0,0 for clips cut later)
//     --name <base>            the files' names (default the MIDI file's)
//     --ffmpeg <exe>           default "ffmpeg" (on the PATH)
//     --crf <n>                H.264 quality (default 18; at most 16 Mbit/s, as the apps take it)
//     --save-patch <name>      also save the patch as the film plays it (stops, Kanalregister) in the patch folder
//     --peak <dB>              the loudest moment of the sound (default -1 dBFS; 0 = as played)
//     --take <file.rysumtake>  a performance recorded in the plugin (F9 in the 3D view): replayed block by block,
//                              the pipes flying exactly as they flew; --patch, --midi and --besetzung do not apply.
//                              With a take: --camera performed (default: what the player saw) | follow (behind the
//                              player, its figure in the picture) | any preset above (the figure seen from there);
//                              --room another room (the throws then fly anew in it); --fps defaults to 60
//     --info                   with --take: print its header (length, acts with their times) as JSON and stop
//     --set id=v[,id=v...]     parameters by their ids, in their own units (glitchSort=0.5,glitchAttack=1: the
//                              "Glitch" effects, as the 3D view shows them; with a take: from its start on)
//     --notes <f.csv>          with --take: write its note attacks (seconds from the take's start, note, velocity,
//                              channel) and stop - for effects that follow the attacks
//   RysumVideo --score <film.json> --midi <f.mid> --samples <folder> --out <folder>: a film from its score - camera
//     paths, light and any parameter over time, room changes under held notes, the photographic picture ("Fotoreal")
//     or the Klangfeld (FilmScore.h describes the file; it holds the Besetzung's fields as well). One picture,
//     <name>_film.video.mp4, and the sound. With it:
//     --size <WxH>             the picture (default 1920x1080; small ones for drafts)
//     --over <f>               draw the photograph f times larger and make it smaller (default 1)
//     --field-width <px>       how fine the Klangfeld's light is gathered (default 1280, at most the picture's width)
//     --part <a-b>             only the pictures from a to b seconds (what comes before is played, not drawn), no
//                              sound: long films in pieces, put together afterwards
//     --sound-only             no pictures, only the sound
//     --stills <s,s,...>       only these moments, as PNG files (to try a camera or a light)
//   RysumVideo --film <job.json>: a film from a recording of the page Aufnahme, finished (one .mp4 with its sound, by
//     Windows' own encoders, no ffmpeg) - what the program itself starts for its button "Film" (source/RecordFilm.h
//     describes the job). The camera is composed from the notes and the room (AutoFilm.h). "progress 0.42" lines tell
//     how far it is; it ends by itself when the program that started it is gone.
//   RysumVideo --params <text> --samples <folder>: the parameters whose id or name contains the text (all = every one), with
//     their ranges and defaults, and stop
//   RysumVideo --overlay <spec.json> --out <folder> [--formats ...] [--name base] [--style f] [--png <s>]:
//     the Rysum style alone, for an edit: title cards, lower thirds, captions/subtitles, dips and the grain, as a
//     transparent video (<name>_<format>.overlay.mov, PNG frames with alpha) to lay over the cut film;
//     --png <s> instead writes the frame at s seconds as <name>_<format>_<s>.png (to check a look)
//   RysumVideo --test-take <folder> --samples <folder>: records a synthetic take (irregular blocks at 44.1 kHz,
//     a grab, a throw, a knock, an arrangement, a parameter change, notes) and replays it in a fresh plugin;
//     every keyframe of the bodies must agree bit for bit, and a take with one act moved a block must not.
//   RYSUM_VIDEO_HASH=1 prints a hash of every frame as drawn (before the encoder): two takes must agree.
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "RoomModels.h"
#include "RoomSim.h"
#include "Take.h"
#include "FilmStyle.h"
#include "FilmScore.h"
#include "AutoFilm.h"
#include "Mp4Writer.h"
#include "RecordExport.h"
#include "WalkView.h"

#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>

using rysum::V3;

namespace
{
// ---------------------------------------------------------------------------------------------------------
// arguments
struct Args
{
    std::map<juce::String, juce::String> kv;
    bool has(const juce::String &k) const { return kv.count(k) > 0; }
    juce::String get(const juce::String &k, const juce::String &def = {}) const
    {
        auto it = kv.find(k);
        return it == kv.end() ? def : it->second;
    }
    double num(const juce::String &k, double def) const { return has(k) ? get(k).getDoubleValue() : def; }
};

#if JUCE_WINDOWS
extern "C" __declspec(dllimport) wchar_t *__stdcall GetCommandLineW();
#endif

/** the arguments as typed (on Windows from the wide command line: argv is in the ANSI code page, which loses
    umlauts and dashes in captions and patch names) */
juce::StringArray commandLine(int argc, char **argv)
{
    juce::StringArray out;
#if JUCE_WINDOWS
    juce::ignoreUnused(argc, argv);
    out.addTokens(juce::String(GetCommandLineW()), " \t", "\"");
    out.removeEmptyStrings();
    for (auto &s : out)
        s = s.unquoted();
    out.remove(0); // (the program)
#else
    for (int i = 1; i < argc; ++i)
        out.add(juce::String::fromUTF8(argv[i]));
#endif
    return out;
}

Args parseArgs(const juce::StringArray &argv)
{
    Args a;
    for (int i = 0; i < argv.size(); ++i)
    {
        juce::String k = argv[i];
        if (!k.startsWith("--"))
            continue;
        k = k.substring(2);
        if (i + 1 < argv.size() && !argv[i + 1].startsWith("--"))
            a.kv[k] = argv[++i];
        else
            a.kv[k] = "1";
    }
    return a;
}

void pump(int ms)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil(ms);
}

// ---------------------------------------------------------------------------------------------------------
// the piece: a MIDI file's tracks, each given to a voice of the Besetzung (its own MIDI channel, so
// "Kanalregister" gives it its own stops), folded into the organ's 41 keys
struct Voice
{
    juce::StringArray tracks; // numbers (1 = the file's first track) or parts of the tracks' names
    int stopMask = 0;         // 0: the patch's stops as they are
    int transpose = 0;
    float velocity = -1.0f;   // < 0: as played
    bool raw = false;         // the notes as written, not moved into the compass (the room keyboard: dance figures)
    juce::String label;
};

struct Besetzung
{
    juce::String title, patch, room;
    double tempo = 1.0;
    bool fold = true;
    bool controllers = false; // pitch bend, controllers and pressure too, not only notes
    std::vector<Voice> voices;
};

int stopsFromVar(const juce::var &v, juce::String &err)
{
    int m = 0;
    juce::StringArray ids;
    if (v.isArray())
        for (const auto &x : *v.getArray())
            ids.add(x.toString());
    else
        ids.addTokens(v.toString(), " ,", {});
    for (auto id : ids)
    {
        id = id.trim().toLowerCase();
        if (id.isEmpty())
            continue;
        const int s = rysum::stopIndexForId(id);
        if (s < 0)
        {
            err << "unknown stop '" << id << "' (known: praestant gedackt oktave4 oktave2 sesquialtera mixtur trompete praestant16)\n";
            continue;
        }
        m |= 1 << s;
    }
    return m;
}

bool readBesetzung(const juce::File &f, Besetzung &b, juce::String &err)
{
    const auto v = juce::JSON::parse(f.loadFileAsString());
    if (!v.isObject())
    {
        err = "cannot read " + f.getFullPathName() + " as JSON";
        return false;
    }
    b.title = v["title"].toString();
    b.patch = v["patch"].toString();
    b.room = v["room"].toString();
    if (v.hasProperty("tempo"))
        b.tempo = juce::jlimit(0.1, 4.0, (double)v["tempo"]);
    if (v.hasProperty("fold"))
        b.fold = (bool)v["fold"];
    b.controllers = (bool)v.getProperty("controllers", false);
    if (auto *arr = v["voices"].getArray())
        for (const auto &x : *arr)
        {
            Voice vc;
            const auto t = x["track"];
            if (t.isArray())
                for (const auto &y : *t.getArray())
                    vc.tracks.add(y.toString());
            else
                vc.tracks.add(t.toString());
            vc.stopMask = stopsFromVar(x["stops"], err);
            vc.transpose = (int)x.getProperty("transpose", 0);
            vc.raw = (bool)x.getProperty("raw", false);
            if (x.hasProperty("velocity"))
                vc.velocity = juce::jlimit(1.0f, 127.0f, (float)(double)x["velocity"]) / 127.0f;
            vc.label = x.getProperty("label", vc.tracks.joinIntoString("+")).toString();
            b.voices.push_back(vc);
        }
    if (b.voices.size() > 16)
    {
        err << "at most 16 voices (one MIDI channel each)\n";
        b.voices.resize(16);
    }
    return true;
}

juce::String trackName(const juce::MidiMessageSequence &seq)
{
    for (const auto *e : seq)
        if (e->message.isTrackNameEvent())
            return e->message.getTextFromTextMetaEvent();
    return {};
}

/** the key a note sounds on: by octaves into the organ's compass (C..a'', short octave), -1 = none */
int foldNote(int n)
{
    using rysum::keyIndexForMidi;
    if (keyIndexForMidi(n) >= 0)
        return n;
    int m = n;
    while (m < 36)
        m += 12;
    while (m > 81)
        m -= 12;
    if (keyIndexForMidi(m) >= 0)
        return m;
    // (the short octave has no C#, D#, F#, G#; the top no g#'')
    if (keyIndexForMidi(m + 12) >= 0)
        return m + 12;
    if (keyIndexForMidi(m - 12) >= 0)
        return m - 12;
    return -1;
}

struct TimedMidi
{
    double t;
    juce::MidiMessage m;
};

/** the piece as one list of messages in seconds, every voice on its own channel */
std::vector<TimedMidi> loadPiece(const juce::File &f, const Besetzung &b, bool listOnly, double &endTime)
{
    std::vector<TimedMidi> out;
    endTime = 0.0;
    juce::FileInputStream in(f);
    juce::MidiFile mf;
    if (!in.openedOk() || !mf.readFrom(in))
    {
        std::cout << "cannot read MIDI file " << f.getFullPathName() << std::endl;
        return out;
    }
    mf.convertTimestampTicksToSeconds();
    std::cout << "MIDI file: " << f.getFileName() << ", " << mf.getNumTracks() << " tracks, "
              << juce::String(mf.getLastTimestamp(), 1) << " s" << std::endl;
    std::vector<int> trackVoice((size_t)mf.getNumTracks(), -1);
    for (int ti = 0; ti < mf.getNumTracks(); ++ti)
    {
        const auto &seq = *mf.getTrack(ti);
        int notes = 0, lo = 128, hi = -1;
        juce::String chans;
        std::array<bool, 17> ch{};
        for (const auto *e : seq)
            if (e->message.isNoteOn())
            {
                ++notes;
                lo = juce::jmin(lo, e->message.getNoteNumber());
                hi = juce::jmax(hi, e->message.getNoteNumber());
                ch[(size_t)e->message.getChannel()] = true;
            }
        for (int c = 1; c <= 16; ++c)
            if (ch[(size_t)c])
                chans << (chans.isEmpty() ? "" : ",") << c;
        const auto name = trackName(seq);
        // which voice plays it
        if (b.voices.empty())
            trackVoice[(size_t)ti] = notes > 0 ? 0 : -1;
        else
            for (size_t v = 0; v < b.voices.size() && trackVoice[(size_t)ti] < 0; ++v)
                for (const auto &t : b.voices[v].tracks)
                    if ((t.containsOnly("0123456789") && t.getIntValue() == ti + 1) ||
                        (!t.containsOnly("0123456789") && t.isNotEmpty() && name.containsIgnoreCase(t)))
                        trackVoice[(size_t)ti] = (int)v;
        std::cout << "  track " << ti + 1 << "  \"" << name << "\"  " << notes << " notes";
        if (notes > 0)
            std::cout << ", " << juce::MidiMessage::getMidiNoteName(lo, true, true, 4) << " .. "
                      << juce::MidiMessage::getMidiNoteName(hi, true, true, 4) << ", channel " << chans;
        if (!listOnly)
            std::cout << (trackVoice[(size_t)ti] >= 0 ? "  -> voice " + juce::String(trackVoice[(size_t)ti] + 1)
                                                       : juce::String(notes > 0 ? "  (not played)" : ""));
        std::cout << std::endl;
    }
    if (listOnly)
        return out;
    // every voice its own channel; notes folded into the compass (reported)
    std::vector<int> folded(juce::jmax<size_t>(1, b.voices.size())), dropped(folded.size()), played(folded.size());
    for (int ti = 0; ti < mf.getNumTracks(); ++ti)
    {
        const int v = trackVoice[(size_t)ti];
        if (v < 0)
            continue;
        const int ch = v + 1;
        const Voice *vc = b.voices.empty() ? nullptr : &b.voices[(size_t)v];
        // (a note-on and its note-off must fold the same way: remembered per source note)
        std::map<int, int> sounding;
        for (const auto *e : *mf.getTrack(ti))
        {
            const auto &m = e->message;
            const double t = m.getTimeStamp() / b.tempo;
            if (m.isNoteOn() || m.isNoteOff())
            {
                const int src = m.getChannel() * 128 + m.getNoteNumber();
                int n = m.getNoteNumber() + (vc != nullptr ? vc->transpose : 0);
                if (m.isNoteOn())
                {
                    int k = n;
                    if (vc != nullptr && vc->raw)
                    {
                        // (for the room keyboard: the key as written)
                    }
                    else if (b.fold)
                    {
                        k = foldNote(n);
                        if (k < 0)
                        {
                            ++dropped[(size_t)v];
                            continue;
                        }
                        if (k != n)
                            ++folded[(size_t)v];
                    }
                    else if (rysum::keyIndexForMidi(n) < 0)
                        ++dropped[(size_t)v];
                    if (k < 0 || k > 127)
                        continue;
                    ++played[(size_t)v];
                    sounding[src] = k;
                    float vel = m.getFloatVelocity();
                    if (vc != nullptr && vc->velocity > 0.0f)
                        vel = vc->velocity;
                    out.push_back({t, juce::MidiMessage::noteOn(ch, k, juce::jlimit(0.01f, 1.0f, vel))});
                }
                else
                {
                    auto it = sounding.find(src);
                    if (it == sounding.end())
                        continue;
                    out.push_back({t, juce::MidiMessage::noteOff(ch, it->second)});
                    sounding.erase(it);
                    endTime = juce::jmax(endTime, t);
                }
            }
            else if (b.controllers && (m.isPitchWheel() || m.isController() || m.isChannelPressure()))
            {
                auto c = m;
                c.setChannel(ch);
                out.push_back({t, c});
            }
            else if (m.isSustainPedalOn() || m.isSustainPedalOff())
                out.push_back({t, juce::MidiMessage::controllerEvent(ch, 64, m.getControllerValue())});
        }
    }
    for (size_t v = 0; v < played.size(); ++v)
        std::cout << "  voice " << v + 1 << (b.voices.empty() ? juce::String() : " (" + b.voices[v].label + ")") << ": "
                  << played[v] << " notes, " << folded[v] << " moved by octaves into the organ's compass, "
                  << dropped[v] << " without a key"
                  << (!b.voices.empty() && b.voices[v].raw ? juce::String(" (raw: as written, on channel ") + juce::String((int)v + 1) + ")" : juce::String())
                  << std::endl;
    std::stable_sort(out.begin(), out.end(),
                     [](const TimedMidi &a, const TimedMidi &c)
                     {
                         if (a.t != c.t)
                             return a.t < c.t;
                         return a.m.isNoteOff() && !c.m.isNoteOff(); // (a note let go before one struck)
                     });
    return out;
}

/** without a MIDI file: a few bars that show the room (an own little cadence, one voice) */
std::vector<TimedMidi> demoPiece(double &endTime)
{
    std::vector<TimedMidi> out;
    const int chords[][4]{{48, 55, 64, 72}, {53, 57, 65, 72}, {55, 59, 67, 74}, {48, 55, 64, 72},
                          {45, 57, 64, 72}, {50, 57, 65, 69}, {43, 55, 62, 71}, {48, 55, 64, 72}};
    double t = 0.5;
    for (int i = 0; i < 8; ++i)
    {
        const double len = i == 7 ? 3.0 : 1.4;
        for (int n : chords[i])
        {
            out.push_back({t, juce::MidiMessage::noteOn(1, n, (juce::uint8)96)});
            out.push_back({t + len - 0.06, juce::MidiMessage::noteOff(1, n)});
        }
        t += len;
    }
    endTime = t;
    std::stable_sort(out.begin(), out.end(), [](const TimedMidi &a, const TimedMidi &c) { return a.t < c.t; });
    return out;
}

// ---------------------------------------------------------------------------------------------------------
// the camera: a few moves, each a function of the film's time, made from the Saal and where the pipes are
struct Shot
{
    float x, y, z, yaw, pitch;
};

struct Stage
{
    float W = 10, L = 20, H = 8;
    V3 organ{5, 18, 3}; // the pipes' middle
    float extent = 4;   // half their width
    float dx = 0, dy = -1; // from the organ towards the listener's place (level)
    float homeDist = 8;
    V3 home{5, 8, 1.6f};
    V3 base{5, 8, 1.6f}; // the listener's place itself (what a take's offsets count from)
    float homeYaw = 0, homePitch = 0;
    // (with a room model: the farthest place along the axis and the widest orbit that still see the pipes -
    //  not inside a wall or behind a pillar; < 0 = from the Saal's box alone)
    float farSeen = -1, orbitSeen = -1;
};

float smooth(float u)
{
    u = juce::jlimit(0.0f, 1.0f, u);
    return u * u * (3.0f - 2.0f * u);
}

Shot lookAt(V3 eye, V3 at)
{
    const float ddx = at.x - eye.x, ddy = at.y - eye.y, ddz = at.z - eye.z;
    const float yaw = juce::radiansToDegrees(std::atan2(-ddx, ddy));
    const float pitch = juce::radiansToDegrees(std::atan2(ddz, std::sqrt(ddx * ddx + ddy * ddy)));
    return {eye.x, eye.y, eye.z, yaw, pitch};
}

V3 inside(const Stage &s, V3 p)
{
    return {juce::jlimit(0.6f, s.W - 0.6f, p.x), juce::jlimit(0.6f, s.L - 0.6f, p.y), juce::jlimit(0.4f, s.H - 0.5f, p.z)};
}

/** how far from the organ along its axis before a wall (1 m kept) */
float roomAlong(const Stage &s, float dx, float dy)
{
    float t = 1.0e9f;
    if (dx > 1.0e-4f)
        t = juce::jmin(t, (s.W - 1.0f - s.organ.x) / dx);
    if (dx < -1.0e-4f)
        t = juce::jmin(t, (1.0f - s.organ.x) / dx);
    if (dy > 1.0e-4f)
        t = juce::jmin(t, (s.L - 1.0f - s.organ.y) / dy);
    if (dy < -1.0e-4f)
        t = juce::jmin(t, (1.0f - s.organ.y) / dy);
    return juce::jmax(2.0f, t);
}

Shot cameraAt(const juce::String &preset, const Stage &s, float u)
{
    const float e = smooth(u);
    const float far = s.farSeen > 0 ? s.farSeen : roomAlong(s, s.dx, s.dy);
    const float mid = juce::jlimit(3.0f, juce::jmax(3.0f, far), juce::jmax(4.5f, 1.6f * s.extent + 3.0f));
    const float nearD = juce::jlimit(2.0f, mid, 0.8f * s.extent + 2.0f);
    const V3 target{s.organ.x, s.organ.y, juce::jmax(1.6f, s.organ.z)};
    auto along = [&](float d, float z) { return inside(s, {s.organ.x + s.dx * d, s.organ.y + s.dy * d, z}); };
    if (preset == "still")
        return {s.home.x, s.home.y, s.home.z, s.homeYaw, s.homePitch};
    if (preset == "front")
        return lookAt(along(mid, 1.7f), target);
    if (preset == "nave")
    {
        // walking up the middle towards the organ, at eye height, a little sway of the steps
        const float d = far + (nearD - far) * e;
        auto eye = along(d, 1.7f + 0.02f * std::sin(u * 40.0f));
        return lookAt(eye, target);
    }
    if (preset == "dolly")
    {
        // a slow, smooth ride from the middle of the room to the pipes, rising a little
        const float d = mid + (nearD * 0.8f - mid) * e;
        return lookAt(along(d, 1.6f + 0.8f * e), target);
    }
    if (preset == "rise")
    {
        // standing in front of the organ, rising from the floor to above the pipes
        const float top = juce::jmin(s.H - 0.8f, s.organ.z + 2.0f * s.extent + 1.0f);
        return lookAt(along(mid, 0.8f + (top - 0.8f) * e), target);
    }
    // orbit: around the organ, from one side of its front to the other, slowly up and down
    const float base = std::atan2(s.dy, s.dx);
    const float a = base + juce::degreesToRadians(-60.0f + 120.0f * e);
    const float r = s.orbitSeen > 0 ? s.orbitSeen : mid;
    V3 eye{s.organ.x + r * std::cos(a), s.organ.y + r * std::sin(a), 2.0f + 0.9f * std::sin(juce::MathConstants<float>::pi * u)};
    return lookAt(inside(s, eye), target);
}

// ---------------------------------------------------------------------------------------------------------
struct Format
{
    juce::String name;
    int w, h;
    float fov; // the 3D view's width in degrees (narrower in a tall picture, so the room is not stretched)
};

Format formatFor(const juce::String &n)
{
    if (n == "square")
        return {"square", 1080, 1080, 62.0f};
    if (n == "landscape")
        return {"landscape", 1920, 1080, 78.0f};
    return {"vertical", 1080, 1920, 50.0f};
}

int pageIndex(const juce::String &n)
{
    static const std::map<juce::String, int> pages{{"spieltisch", 0}, {"raum", 1}, {"saal", 2}, {"klang", 3}, {"effekte", 4}, {"mod", 5}, {"midi", 5}, {"orgel", 6}, {"lautsprecher", 7}, {"verlauf", 9}, {"hoerschule", 10}, {"hex", 11}};
    auto it = pages.find(n.toLowerCase());
    return it == pages.end() ? -1 : it->second;
}

struct Film
{
    Format fmt;
    std::unique_ptr<rysum::ui::WalkView> walk;
    juce::Rectangle<int> walkArea, pageArea;
    FILE *pipe = nullptr;
    juce::File file;
    juce::Image frame;
};

void writeWav(const juce::File &f, const juce::AudioBuffer<float> &buf, int len, double rate)
{
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os(f.createOutputStream());
    if (auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24)))
        w->writeFromAudioSampleBuffer(buf, 0, len);
}

juce::File findPatch(const juce::String &what)
{
    const juce::File direct = juce::File::getCurrentWorkingDirectory().getChildFile(what);
    if (direct.existsAsFile())
        return direct;
    for (const auto &f : RysumProcessor::getPatchFolder().findChildFiles(juce::File::findFiles, false, "*.rysum"))
        if (f.getFileNameWithoutExtension().startsWithIgnoreCase(what))
            return f;
    for (const auto &f : RysumProcessor::getPatchFolder().findChildFiles(juce::File::findFiles, false, "*.rysum"))
        if (f.getFileNameWithoutExtension().containsIgnoreCase(what))
            return f;
    return {};
}

/** the room's tails and the headphone decoder built and taken over by the audio thread (the same number of blocks
    every time, however long the building takes) */
bool settle(RysumProcessor &p, int kBlock)
{
    juce::AudioBuffer<float> buf(juce::jmax(p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), kBlock);
    juce::MidiBuffer none;
    auto *proc = &p;
    auto silence = [&](int blocks)
    {
        for (int i = 0; i < blocks; ++i)
        {
            buf.clear();
            proc->processBlock(buf, none);
        }
    };
    {
        // (the same number of blocks every time, however long the building takes: the engine's state - its
        //  dice, its slow movements - is then the same in every take. While it builds, only messages run.)
        // (first two seconds: the room as heard glides to its new size; then, round by round, wait for what is
        //  built from it and let the audio thread take it over)
        silence(120);
        int waited = 0, rounds = 0;
        bool ok = false;
        for (; rounds < 6 && !ok; ++rounds)
        {
            for (int w = 0; w < 2400; ++w, ++waited)
            {
                pump(25);
                if (w > 24 && proc->settledForRender(false))
                    break;
            }
            silence(60); // (a second of nothing: the new responses taken over and faded in)
            ok = proc->settledForRender();
        }
        std::cout << "settled in " << rounds << " round(s)" << std::endl;
        std::cout << "ready after " << juce::String(waited * 0.025, 1) << " s" << (ok ? "" : " (NOT SETTLED)") << ", "
                  << proc->getRoomStatus() << " / " << proc->getBinauralStatus() << std::endl;
        if (!ok)
            std::cout << "  output ready " << (int)proc->outputReady() << ", binaural " << (int)proc->isBinaural() << std::endl;
    }
    return proc->settledForRender();
}

int testTake(const Args &args);
int testScore(const Args &args);

// ---------------------------------------------------------------------------------------------------------
// captions and the overlay (FilmStyle.h)
struct Cue
{
    double start = 0, end = 0;
    juce::String text;
};

double srtTime(const juce::String &t)
{
    // 00:01:02,500
    juce::StringArray p;
    p.addTokens(t.trim().replace(",", "."), ":", {});
    if (p.size() != 3)
        return -1.0;
    return p[0].getIntValue() * 3600.0 + p[1].getIntValue() * 60.0 + p[2].getDoubleValue();
}

std::vector<Cue> readSrt(const juce::File &f)
{
    std::vector<Cue> out;
    juce::StringArray lines;
    lines.addLines(f.loadFileAsString());
    for (int i = 0; i < lines.size(); ++i)
    {
        if (!lines[i].contains("-->"))
            continue;
        Cue c;
        c.start = srtTime(lines[i].upToFirstOccurrenceOf("-->", false, false));
        c.end = srtTime(lines[i].fromFirstOccurrenceOf("-->", false, false));
        juce::StringArray text;
        for (++i; i < lines.size() && lines[i].trim().isNotEmpty(); ++i)
            text.add(lines[i].trim());
        c.text = text.joinIntoString("\n");
        if (c.start >= 0 && c.end > c.start)
            out.push_back(c);
    }
    return out;
}

/** the captions due at t, faded in and out */
void drawCues(juce::Graphics &g, const rysum::film::Style &st, int w, int h, const std::vector<Cue> &cues, double t)
{
    for (const auto &c : cues)
    {
        const float a = rysum::film::presence(t, c.start, c.end, juce::jmin(0.15, (double)st.fadeIn), juce::jmin(0.15, (double)st.fadeOut));
        if (a > 0.0f)
            rysum::film::caption(g, st, w, h, c.text, a);
    }
}

/** frames into ffmpeg, as they are drawn (alpha: straight, as the PNG frames of the overlay want it) */
FILE *openEncoder(const juce::String &ffmpeg, int w, int h, int fps, const juce::String &codecArgs, const juce::File &file)
{
    const juce::String cmd = "\"" + ffmpeg + "\" -hide_banner -loglevel error -y -f rawvideo -pix_fmt bgra -s " + juce::String(w) + "x" +
                             juce::String(h) + " -r " + juce::String(fps) + " -i - -an " + codecArgs + " \"" + file.getFullPathName() + "\"";
#if JUCE_WINDOWS
    return _popen(("\"" + cmd + "\"").toRawUTF8(), "wb");
#else
    return popen(cmd.toRawUTF8(), "w");
#endif
}

void closeEncoder(FILE *&p)
{
    if (p == nullptr)
        return;
#if JUCE_WINDOWS
    _pclose(p);
#else
    pclose(p);
#endif
    p = nullptr;
}

/** --overlay: the style's elements alone, timed by a spec, on a transparent picture */
int renderOverlay(const Args &args)
{
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const auto specFile = cwd.getChildFile(args.get("overlay"));
    const auto spec = juce::JSON::parse(specFile);
    if (!spec.isObject())
    {
        std::cout << "the overlay spec " << specFile.getFullPathName() << " is not readable JSON" << std::endl;
        return 2;
    }
    juce::SharedResourcePointer<rysum::ui::Assets> assets;
    rysum::film::Style st;
    juce::String err;
    if (args.has("style") && !st.load(cwd.getChildFile(args.get("style")), err))
    {
        std::cout << err << std::endl;
        return 2;
    }
    const int fps = juce::jlimit(1, 120, (int)args.num("fps", spec.hasProperty("fps") ? (double)spec["fps"] : 30.0));
    const double seconds = juce::jmax(0.1, spec.hasProperty("seconds") ? (double)spec["seconds"] : 10.0);
    const float grainOver = spec.hasProperty("grain") ? (float)(double)spec["grain"] : 0.0f;
    std::vector<Cue> cues;
    if (spec["srt"].isString())
        cues = readSrt(specFile.getParentDirectory().getChildFile(spec["srt"].toString()));
    struct Item
    {
        juce::String type, title, sub, credit, text;
        double start = 0, end = 0;
    };
    std::vector<Item> items;
    if (auto *arr = spec["items"].getArray())
        for (const auto &v : *arr)
        {
            Item it;
            it.type = v["type"].toString();
            it.title = v["title"].toString();
            it.sub = v["subtitle"].toString();
            it.credit = v["credit"].toString();
            it.text = v["text"].toString();
            if (it.type == "dip")
            {
                const double d = v.hasProperty("seconds") ? (double)v["seconds"] : st.dip;
                it.start = (double)v["at"] - d * 0.5;
                it.end = (double)v["at"] + d * 0.5;
            }
            else
            {
                it.start = (double)v["start"];
                it.end = (double)v["end"];
            }
            if (it.type == "caption")
                cues.push_back({it.start, it.end, it.text});
            else
                items.push_back(it);
        }
    const auto outDir = cwd.getChildFile(args.get("out", "."));
    outDir.createDirectory();
    const juce::String base = args.get("name", specFile.getFileNameWithoutExtension());
    juce::StringArray fmts;
    fmts.addTokens(args.get("formats", spec["formats"].isString() ? spec["formats"].toString() : "vertical"), ",", {});
    const bool still = args.has("png");
    const double stillAt = args.num("png", 0.0);
    const int frames = still ? 1 : (int)std::ceil(seconds * fps);
    for (auto n : fmts)
    {
        const auto fmt = formatFor(n.trim());
        juce::Image img(juce::Image::ARGB, fmt.w, fmt.h, true);
        FILE *pipe = nullptr;
        juce::File file;
        if (!still)
        {
            file = outDir.getChildFile(base + "_" + fmt.name + ".overlay.mov");
            file.deleteFile();
            pipe = openEncoder(args.get("ffmpeg", "ffmpeg"), fmt.w, fmt.h, fps, "-c:v png -pix_fmt rgba", file);
            if (pipe == nullptr)
            {
                std::cout << "cannot start ffmpeg" << std::endl;
                return 2;
            }
        }
        std::vector<uint8_t> row((size_t)fmt.w * 4);
        for (int fr = 0; fr < frames; ++fr)
        {
            const double t = still ? stillAt : (double)fr / fps;
            img.clear(img.getBounds());
            {
                juce::Graphics g(img);
                if (grainOver > 0.0f)
                    rysum::film::grain(g, img.getBounds().toFloat(), grainOver, st.forFormat(fmt.w, fmt.h).grainScale);
                for (const auto &it : items)
                {
                    if (it.type == "lower")
                        rysum::film::lowerThird(g, st, fmt.w, fmt.h, it.title, it.sub, t, it.start, it.end);
                    else if (it.type == "title")
                        rysum::film::titleCard(g, st, fmt.w, fmt.h, it.title, it.sub, it.credit,
                                               rysum::film::presence(t, it.start, it.end, st.fadeIn * 1.5, st.fadeOut * 1.5));
                    else if (it.type == "dip" && t >= it.start && t <= it.end)
                        rysum::film::dip(g, st, fmt.w, fmt.h, (float)((t - it.start) / juce::jmax(0.01, it.end - it.start)));
                }
                drawCues(g, st, fmt.w, fmt.h, cues, t);
            }
            if (still)
            {
                const auto png = outDir.getChildFile(base + "_" + fmt.name + "_" + juce::String(stillAt, 1) + ".png");
                png.deleteFile();
                juce::FileOutputStream os(png);
                juce::PNGImageFormat().writeImageToStream(img, os);
                std::cout << "still: " << png.getFullPathName() << std::endl;
                continue;
            }
            juce::Image::BitmapData bd(img, juce::Image::BitmapData::readOnly);
            for (int y = 0; y < fmt.h; ++y)
            {
                // (JUCE keeps colours premultiplied; the file wants them straight)
                const uint8_t *src = bd.getLinePointer(y);
                for (int x = 0; x < fmt.w; ++x)
                {
                    const uint8_t a = src[x * 4 + 3];
                    for (int c = 0; c < 3; ++c)
                        row[(size_t)x * 4 + c] = a == 0 ? 0 : (uint8_t)juce::jmin(255, (src[x * 4 + c] * 255 + a / 2) / a);
                    row[(size_t)x * 4 + 3] = a;
                }
                std::fwrite(row.data(), 4, (size_t)fmt.w, pipe);
            }
        }
        if (!still)
        {
            closeEncoder(pipe);
            std::cout << "overlay: " << file.getFullPathName() << "  " << fmt.w << "x" << fmt.h << ", " << frames << " frames at " << fps << " fps" << std::endl;
        }
    }
    return 0;
}

/** a film from a recording: what the program asked for, and what is needed on the way */
struct FilmJob
{
    juce::var v;
    rysum::Recording rec;
    juce::MemoryBlock state;
    juce::File out, work, sound; // sound: the recorded one, ready made (none: as the organ plays it now)
    rysum::film::AutoFilm camera;
    rysum::mp4::Video video;
    double from = 0, length = 0, autoBeats = -1.0; // seconds of the recording; the Verlauf's own clock at the start
#if JUCE_WINDOWS
    HANDLE parent = nullptr;
#endif
    juce::File pictures() const { return work.getChildFile("bilder.mp4"); }

    bool load(const juce::File &f, juce::String &err)
    {
        v = juce::JSON::parse(f.loadFileAsString());
        work = f.getParentDirectory();
        out = juce::File(v["out"].toString());
        if (!v.isObject() || !rysum::Recording::load(juce::File(v["recording"].toString()), rec))
        {
            err = "the recording cannot be read";
            return false;
        }
        if (!juce::File(v["state"].toString()).loadFileAsData(state))
        {
            err = "the organ's settings cannot be read";
            return false;
        }
        if (v["wav"].toString().isNotEmpty())
            sound = juce::File(v["wav"].toString());
        const bool part = (bool)v["part"] && rec.partChosen();
        from = part ? (double)rec.from / rec.rate : 0.0;
        length = (double)(part ? rec.end() - rec.from : rec.length()) / rec.rate;
#if JUCE_WINDOWS
        SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS); // (what is played meanwhile comes first)
        if (const int pid = (int)v["parent"]; pid > 0)
            parent = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
#endif
        return true;
    }
    /** nobody waits for the film any more */
    bool orphaned() const
    {
#if JUCE_WINDOWS
        return parent != nullptr && WaitForSingleObject(parent, 0) == WAIT_OBJECT_0;
#else
        return false;
#endif
    }
    void tell(double p) const { std::cout << "progress " << juce::String(p, 4) << std::endl; }

    /** the recording's messages, from the film's start; what moved the registration then only when it is asked for */
    std::vector<TimedMidi> notes(const RysumProcessor &proc) const
    {
        const bool all = (bool)v["controls"];
        auto ev = rysum::mergedEvents(rec, [&](const juce::MidiMessage &m)
                                      {
                                          return !m.isController() || all || (rysum::isPlayingController(m.getControllerNumber()) &&
                                                                              !proc.isControllerMapped(m.getControllerNumber(), m.getChannel()));
                                      });
        ev = rysum::cutEvents(ev, std::llround(from * rec.rate), std::llround((from + length) * rec.rate));
        std::vector<TimedMidi> o;
        for (const auto &e : ev)
            o.push_back({(double)e.t / rec.rate, e.m});
        return o;
    }
    /** the notes as the camera wants them: each with a pipe that sounds for it */
    void readNotes(const std::vector<TimedMidi> &piece, RysumProcessor &proc)
    {
        int general = 0;
        for (int s = 0; s < rysum::kNumStops; ++s)
            if (auto *q = proc.apvts.getRawParameterValue(RysumProcessor::stopParamId(s)); q != nullptr && q->load() > 0.5f)
                general |= 1 << s;
        std::map<int, size_t> held;
        auto &n = camera.notes;
        for (const auto &e : piece)
        {
            const int id = e.m.getChannel() * 128 + e.m.getNoteNumber();
            if (e.m.isNoteOn())
            {
                const int own = proc.getChanStops(e.m.getChannel()), mask = own != 0 ? own : general;
                std::vector<int> stops;
                for (int s = 0; s < rysum::kNumStops; ++s)
                    if ((mask >> s) & 1)
                        stops.push_back(s);
                const int key = rysum::keyIndexForMidi(foldNote(e.m.getNoteNumber()));
                if (stops.empty() || key < 0)
                    continue;
                held[id] = n.size();
                n.push_back({e.t, length, e.m.getNoteNumber(), stops[n.size() % stops.size()], key});
            }
            else if (e.m.isNoteOff())
                if (const auto it = held.find(id); it != held.end())
                {
                    n[it->second].off = e.t;
                    held.erase(it);
                }
        }
    }
};

/** a film from its score: the plugin is ready (patch, room, stops, first values), the notes are read */
int renderScore(const Args &args, rysum::film::Score &score, RysumProcessor &proc, Film &film, const std::vector<TimedMidi> &piece,
                const juce::String &base, const juce::File &outDir, int fps, const Besetzung &bes, FilmJob *job)
{
    using namespace rysum::film;
    juce::ignoreUnused(bes);
    constexpr int kBlock = 800;
    auto &walk = *film.walk;
    const int spf = 48000 / fps, frames = (int)std::ceil(score.seconds * fps), total = frames * spf, latency = juce::jmax(0, proc.getLatencySamples());
    const bool soundOnly = args.has("sound-only");
    std::vector<int> stills;
    for (const auto &s : juce::StringArray::fromTokens(args.get("stills"), ",", ""))
        stills.push_back((int)std::llround(s.getDoubleValue() * fps));
    std::sort(stills.begin(), stills.end());
    int first = 0, last = frames;
    const bool part = args.has("part");
    if (part)
    {
        first = juce::jlimit(0, frames, (int)std::llround(args.get("part").upToFirstOccurrenceOf("-", false, false).getDoubleValue() * fps));
        last = juce::jlimit(first, frames, (int)std::llround(args.get("part").fromFirstOccurrenceOf("-", false, false).getDoubleValue() * fps));
    }
    if (!stills.empty())
        last = juce::jmin(frames, stills.back() + 1);
    auto setReal = [&](const juce::String &id, float v)
    {
        if (auto *q = proc.apvts.getParameter(id))
            if (const float n = q->convertTo0to1(v); std::abs(n - q->getValue()) > 1.0e-6f)
                q->setValueNotifyingHost(n);
    };

    // the middle of the pipes and the way to the listener's place ("space": "stage")
    V3 organ{5, 5, 2}, base0{5, 5, 1.6f}, away{0, -1, 0}, aside{1, 0, 0};
    auto findStage = [&]
    {
        walk.frameForTest();
        const auto r = walk.filmRoom();
        const auto hp = rysum::listenerPos(r);
        base0 = {hp.x, hp.y, hp.z};
        V3 lo, hi;
        if (walk.filmPipeBounds(lo, hi))
            organ = (lo + hi) * 0.5f;
        V3 d{base0.x - organ.x, base0.y - organ.y, 0.0f};
        away = rysum::dot(d, d) > 0.25f ? rysum::normalised(d) : V3{0, -1, 0};
        aside = {-away.y, away.x, 0.0f}; // (to the right of one who looks from there to the pipes)
        std::cout << "stage: Saal " << juce::String(r.W(), 1) << " x " << juce::String(r.L(), 1) << " x " << juce::String(r.H(), 1)
                  << " m, listener " << juce::String(base0.x, 1) << " / " << juce::String(base0.y, 1) << " / " << juce::String(base0.z, 1)
                  << ", pipes from " << juce::String(lo.x, 1) << " / " << juce::String(lo.y, 1) << " / " << juce::String(lo.z, 1) << " to "
                  << juce::String(hi.x, 1) << " / " << juce::String(hi.y, 1) << " / " << juce::String(hi.z, 1) << std::endl;
    };
    findStage();
    if (job != nullptr)
    {
        // the camera: from the notes, the pipes and what one can see here
        auto &c = job->camera;
        const auto r = walk.filmRoom();
        c.st.room = {r.W(), r.L(), r.H()};
        c.st.listener = base0;
        c.st.lo = organ - V3{2, 2, 1};
        c.st.hi = organ + V3{2, 2, 1};
        walk.filmPipeBounds(c.st.lo, c.st.hi);
        if (const auto ac = proc.getWalkAcoustics())
            c.st.sees = [ac](V3 a, V3 b) { return !ac->blocked({a.x, a.y, a.z}, {b.x, b.y, b.z}); };
        c.aspect = (float)film.fmt.w / (float)film.fmt.h;
        c.seconds = score.seconds;
        score.shots = c.compose();
        std::cout << "camera: " << c.manner << ", " << (int)score.shots.size() << " shots, " << (int)c.notes.size() << " notes" << std::endl;
        for (const auto &q : score.shots)
        {
            std::cout << "  " << juce::String(q.from, 2) << " s ";
            for (const auto &k : q.keys)
                if (k.eye.stop >= 0)
                    std::cout << " pipe " << k.eye.stop << "/" << k.eye.key;
                else
                    std::cout << " " << juce::String(k.eye.p.x, 1) << "/" << juce::String(k.eye.p.y, 1) << "/" << juce::String(k.eye.p.z, 1);
            std::cout << std::endl;
        }
    }

    // the score's events
    size_t nextEvent = 0;
    double roomUntil = -1.0e9; // (the room's tail is still being made anew: wait for it as it goes along)
    bool roomChanged = false;
    auto waitForRoom = [&]
    {
        for (int i = 0; i < 1200; ++i)
        {
            pump(25);
            if (i > 11 && proc.settledForRender(false))
                break;
        }
    };
    auto doEvent = [&](const Event &e)
    {
        if (e.v.hasProperty("room"))
        {
            const auto &rooms = rysum::builtInRooms();
            for (int i = 0; i < (int)rooms.size(); ++i)
                if (juce::String::fromUTF8(rooms[(size_t)i].name).startsWithIgnoreCase(e.v["room"].toString()))
                {
                    walk.loadBuiltInRoomForTest(i);
                    std::cout << "  " << juce::String(e.t, 2) << " s: " << juce::String::fromUTF8(rooms[(size_t)i].name) << std::endl;
                }
            setReal("simOn", 1.0f);
            waitForRoom();
            roomUntil = e.t + 4.0;
            roomChanged = true;
            findStage();
        }
        using Act = rysum::OrganEngine::Act;
        if (e.v.hasProperty("act"))
        {
            static const std::map<juce::String, Act> acts{{"shock", Act::Shock}, {"home", Act::Home}, {"throw", Act::Throw}, {"strike", Act::Strike}, {"clap", Act::Clap}, {"wind", Act::Wind}, {"whirl", Act::Whirl}};
            if (const auto it = acts.find(e.v["act"].toString()); it != acts.end())
            {
                const auto a = readV3(e.v["v"]);
                proc.engine.playerAct(it->second, (int)e.v.getProperty("stop", -1), (int)e.v.getProperty("key", -1), {a.x, a.y, a.z},
                                      (float)(double)e.v.getProperty("amount", 1.0));
            }
            else
                std::cout << "unknown act " << e.v["act"].toString() << std::endl;
        }
        if (e.v.hasProperty("dark")) // ("Licht aus": the sounding pipes are the only lamps)
            proc.walkDark = (bool)e.v["dark"];
        if (const auto &ar = e.v["arrange"]; ar.isObject())
        {
            const int s = juce::jlimit(0, rysum::kNumStops - 1, (int)ar["stop"]);
            auto *keys = ar["keys"].getArray();
            auto *at = ar["at"].getArray();
            if (keys != nullptr && at != nullptr)
            {
                for (int i = 0; i < juce::jmin(keys->size(), at->size()); ++i)
                {
                    const int k = juce::jlimit(0, rysum::kNumKeys - 1, (int)(*keys)[i]);
                    const auto p = readV3((*at)[i]);
                    proc.engine.goX[(size_t)s][(size_t)k] = p.x;
                    proc.engine.goY[(size_t)s][(size_t)k] = p.y;
                    proc.engine.goZ[(size_t)s][(size_t)k] = p.z;
                    proc.engine.goMask[(size_t)s].fetch_or((uint64_t)1 << k);
                }
                proc.engine.playerAct(Act::Arrange);
            }
        }
    };

    // the sound, block by block, with what the score moves
    const double pre = juce::jmax(0.0, score.preroll);
    juce::AudioBuffer<float> buf(juce::jmax(proc.getTotalNumInputChannels(), proc.getTotalNumOutputChannels()), kBlock);
    juce::AudioBuffer<float> audio(2, total + latency);
    audio.clear();
    size_t next = 0;
    int64_t done = -(int64_t)std::llround(pre * fps) * spf;
    double lastPump = -1.0e9;
    auto advance = [&](int64_t upto)
    {
        while (done < upto)
        {
            const int n = (int)juce::jmin((int64_t)kBlock, upto - done);
            const double t = (double)done / 48000.0, tEnd = (double)(done + n) / 48000.0;
            if (job != nullptr && done == 0 && job->autoBeats >= 0.0)
            {
                proc.autoSeek(job->autoBeats);
                proc.autoPlay(true);
            }
            while (nextEvent < score.events.size() && score.events[nextEvent].t < tEnd)
                doEvent(score.events[nextEvent++]);
            for (const auto &[id, l] : score.lines)
                setReal(id, l.at(t));
            if (t < roomUntil && t - lastPump > 0.25)
            {
                lastPump = t;
                waitForRoom();
            }
            juce::MidiBuffer mb;
            while (next < piece.size() && piece[next].t < tEnd)
            {
                mb.addEvent(piece[next].m, juce::jlimit(0, n - 1, (int)((int64_t)std::floor(piece[next].t * 48000.0) - done)));
                ++next;
            }
            juce::AudioBuffer<float> blk(buf.getArrayOfWritePointers(), buf.getNumChannels(), n);
            blk.clear();
            if (job != nullptr)
            {
                // (as the program plays a recording: not through its MIDI assignments again)
                juce::MidiBuffer none;
                proc.playedMidi = &mb;
                proc.processBlock(blk, none);
                proc.playedMidi = nullptr;
            }
            else
                proc.processBlock(blk, mb);
            const int64_t a = juce::jmax((int64_t)0, done), b = juce::jmin((int64_t)(total + latency), done + n);
            for (int c = 0; c < 2 && a < b; ++c)
                audio.copyFrom(c, (int)a, blk, c, (int)(a - done), (int)(b - a));
            done += n;
        }
    };

    // the camera
    int shotNow = -1;
    std::map<int, std::pair<int, V3>> eased; // (a pipe's place, followed softly: the frame it is of, where)
    auto poseAt = [&](int fr) -> Pose
    {
        const auto &sh = score.shots[(size_t)score.shotAt((double)fr / fps)];
        auto where = [&](const Place &pl) -> V3
        {
            auto turned = [&](V3 p) { return sh.stage ? aside * p.x + away * p.y + V3{0, 0, p.z} : p; };
            if (pl.stop < 0)
                return sh.stage ? V3{organ.x, organ.y, 0.0f} + turned(pl.p) : pl.p;
            const int id = pl.stop * 100 + pl.key;
            V3 at = organ;
            walk.filmPipe(pl.stop, pl.key, at);
            auto it = eased.find(id);
            if (it == eased.end())
                it = eased.emplace(id, std::make_pair(fr, at)).first;
            else if (it->second.first != fr)
            {
                it->second.second = it->second.second + (at - it->second.second) * (1.0f - std::exp(-1.0f / (0.3f * (float)fps)));
                it->second.first = fr;
            }
            return it->second.second + turned(pl.p);
        };
        return poseOf(sh, (double)fr / fps, where);
    };
    const bool earsFixed = score.v["ears"].toString() == "fixed";
    auto &en = proc.engine;
    const float fx = en.viewX, fy = en.viewY, fyaw = en.viewYaw, fpitch = en.viewPitch;
    auto camera = [&](int fr) -> Pose
    {
        const int s = score.shotAt((double)fr / fps);
        if (s != shotNow)
        {
            shotNow = s;
            eased.clear();
            const auto &look = score.shots[(size_t)s].look;
            setReal("fieldOn", look == "field" ? 1.0f : 0.0f);
            setReal("lookPhoto", look == "photo" ? 1.0f : 0.0f);
        }
        const auto p = poseAt(fr);
        const auto c = lookAt(p.eye, p.at);
        walk.setFilmClock(1000.0 * fr / fps);
        walk.setFilmCamera(c.x, c.y, c.z, c.yaw, c.pitch, p.fov);
        if (earsFixed)
        {
            en.viewX = fx; en.viewY = fy; en.viewYaw = fyaw; en.viewPitch = fpitch;
            en.viewZ = 0.0f;
        }
        return p;
    };
    bool follows = false;
    for (const auto &s : score.shots)
        for (const auto &k : s.keys)
            follows = follows || k.eye.stop >= 0 || k.at.stop >= 0;

    const int w = film.fmt.w, h = film.fmt.h;
    const int fieldW = juce::jmin(w, (int)args.num("field-width", 1280));
    PhotoStage photo;
    if (!soundOnly)
    {
        bool any = false;
        for (const auto &s : score.shots)
            any = any || s.look == "photo";
        juce::String why;
        if (any && !photo.open(w, h, (float)juce::jlimit(1.0, 3.0, args.num("over", 1.0)), why))
        {
            std::cout << "error the photograph cannot be drawn here: " << why << std::endl;
            return 2;
        }
        if (stills.empty() && job != nullptr)
        {
            // (what a photograph with grain and dark corners needs; more for larger and quicker pictures)
            const int kbps = juce::jlimit(3000, 60000, (int)(0.32 * w * h * fps / 1000.0));
            if (!job->video.open(job->pictures(), w, h, fps, kbps, why))
            {
                std::cout << "error " << why << std::endl;
                return 2;
            }
        }
        else if (stills.empty())
        {
            film.file = outDir.getChildFile(base + (part ? "_" + args.get("part") : juce::String()) + "_film.video.mp4");
            film.file.deleteFile();
            film.pipe = openEncoder(args.get("ffmpeg", "ffmpeg"), w, h, fps, "-c:v libx264 -preset medium -crf " + juce::String(juce::jlimit(0, 51, (int)args.num("crf", 16))) + " -pix_fmt yuv420p -movflags +faststart", film.file);
            if (film.pipe == nullptr)
            {
                std::cout << "cannot start ffmpeg" << std::endl;
                return 2;
            }
        }
    }
    camera(0);
    advance(0); // (the preroll)
    findStage();
    camera(0);
    const int warm = juce::jmax(0, first - 5 * fps);
    int drawnShot = -1;
    double picMs = 0.0;
    int drawn = 0;
    juce::Image img;
    rysum::LightFrame air;
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    for (int fr = 0; fr < last; ++fr)
    {
        const double t = (double)fr / fps;
        if (roomChanged)
            findStage(); // (the pipes stand in the new room only after its first sound)
        const auto pose = camera(fr);
        const bool atStill = std::binary_search(stills.begin(), stills.end(), fr);
        bool draw = !soundOnly && fr >= warm;
        if (draw && !stills.empty())
        {
            // (the moments before a still too: what glows, trails and drifts has a past)
            const auto it = std::lower_bound(stills.begin(), stills.end(), fr);
            draw = it != stills.end() && *it - fr <= (score.shots[(size_t)shotNow].look == "field" ? 2 * fps : fps);
        }
        if (!draw && follows)
            walk.filmPhoto(air, 0.0f);
        if (draw)
        {
            const double p0 = juce::Time::getMillisecondCounterHiRes();
            const auto &look = score.shots[(size_t)shotNow].look;
            const bool cut = shotNow != drawnShot || roomChanged;
            drawnShot = shotNow;
            roomChanged = false;
            if (look == "field")
                img = walk.filmField(1.0 / fps, fieldW, score.exposure.at(t) > 0.0f ? score.exposure.at(t) : 1.0f);
            else if (look == "photo")
            {
                const auto &f = walk.filmPhoto(air, pose.focus);
                if ((stills.empty() || atStill) && !photo.draw(f, air, img, cut || atStill ? 90 : 0, score, t))
                {
                    std::cout << "the graphics card gave up" << std::endl;
                    return 2;
                }
            }
            else
                img = walk.createComponentSnapshot(walk.getLocalBounds(), true, 1.0f);
            if (atStill || (stills.empty() && fr >= first))
            {
                {
                    juce::Graphics g(film.frame);
                    g.fillAll(juce::Colours::black);
                    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
                    g.drawImage(img, film.frame.getBounds().toFloat());
                    float lit = score.picture.pts.empty() ? 1.0f : juce::jlimit(0.0f, 1.0f, score.picture.at(t));
                    if (score.fadeIn > 0.0)
                        lit *= smoother((float)(t / score.fadeIn));
                    if (score.fadeOut > 0.0)
                        lit *= smoother((float)((score.seconds - t - 1.0 / fps) / score.fadeOut));
                    if (lit < 1.0f)
                        g.fillAll(juce::Colours::black.withAlpha(1.0f - lit));
                    drawTitles(g, score.titles, w, h, t);
                }
                if (atStill)
                {
                    const auto png = outDir.getChildFile(base + "_" + juce::String(t, 2).replaceCharacter('.', '_') + ".png");
                    png.deleteFile();
                    juce::FileOutputStream os(png);
                    juce::PNGImageFormat().writeImageToStream(film.frame, os);
                    std::cout << "still: " << png.getFullPathName() << std::endl;
                }
                else
                {
                    juce::Image::BitmapData bd(film.frame, juce::Image::BitmapData::readOnly);
                    if (job != nullptr)
                    {
                        if (!job->video.frame(bd))
                        {
                            std::cout << "error the pictures cannot be written (disk full?)" << std::endl;
                            return 2;
                        }
                    }
                    else
                        for (int y = 0; y < h; ++y)
                            std::fwrite(bd.getLinePointer(y), 4, (size_t)w, film.pipe);
                }
            }
            picMs += juce::Time::getMillisecondCounterHiRes() - p0;
            ++drawn;
        }
        advance((int64_t)(fr + 1) * spf);
        if (job != nullptr && fr % 6 == 0)
        {
            job->tell(0.98 * fr / last);
            if (job->orphaned())
                return 3;
        }
        if (fr % (fps * 5) == 0)
            std::cout << "  " << juce::String(t, 1) << " s of " << juce::String((double)last / fps, 1) << "  ("
                      << juce::String((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, 0) << " s so far, "
                      << juce::String(drawn > 0 ? picMs / drawn : 0.0, 0) << " ms a picture)" << std::endl;
    }
    if (film.pipe != nullptr)
    {
        closeEncoder(film.pipe);
        film.pipe = nullptr;
        std::cout << "video: " << film.file.getFullPathName() << "  " << w << "x" << h << ", " << last - first << " frames at " << fps << " fps" << std::endl;
    }
    if (job != nullptr && stills.empty() && !job->video.close())
    {
        std::cout << "error the pictures cannot be finished (disk full?)" << std::endl;
        return 2;
    }
    if (!part && stills.empty())
    {
        advance(total + latency);
        if (latency > 0)
            for (int c = 0; c < 2; ++c)
                std::memmove(audio.getWritePointer(c), audio.getReadPointer(c) + latency, sizeof(float) * (size_t)total);
        if (job != nullptr && job->sound != juce::File())
        {
            // the recorded sound, from its own start
            juce::WavAudioFormat wf;
            std::unique_ptr<juce::AudioFormatReader> rd(wf.createReaderFor(job->sound.createInputStream().release(), true));
            if (rd == nullptr || std::abs(rd->sampleRate - 48000.0) > 0.5)
            {
                std::cout << "error the recorded sound cannot be read" << std::endl;
                return 2;
            }
            audio.clear();
            rd->read(&audio, 0, (int)juce::jmin((juce::int64)total, rd->lengthInSamples), 0, true, true);
        }
        const int fi = juce::jmin(total, (int)(score.soundIn * 48000.0)), fo = juce::jmin(total, (int)(score.soundOut * 48000.0));
        for (int c = 0; c < 2; ++c)
        {
            if (fi > 0)
                audio.applyGainRamp(c, 0, fi, 0.0f, 1.0f);
            // (a half cosine: the tail of the room dies away under it, not at its end)
            auto *x = audio.getWritePointer(c);
            for (int i = 0; i < fo; ++i)
                x[total - fo + i] *= 0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * (float)i / (float)fo);
        }
        const float raw = audio.getMagnitude(0, total);
        const double want = args.num("peak", -1.0);
        if (want < 0.0 && raw > 1.0e-6f)
            audio.applyGain((float)juce::Decibels::decibelsToGain(want) / raw);
        const auto wavFile = outDir.getChildFile(base + ".wav");
        writeWav(wavFile, audio, total, 48000.0);
        if (job != nullptr)
        {
            juce::String why;
            const auto made = job->work.getChildFile("film.mp4");
            job->tell(0.985);
            if (!rysum::mp4::join(job->pictures(), wavFile, made, why) || !(job->out.getParentDirectory().createDirectory().wasOk() && made.moveFileTo(job->out)))
            {
                std::cout << "error " << (why.isNotEmpty() ? why : juce::String("the finished film cannot be put there")) << std::endl;
                return 2;
            }
            job->tell(1.0);
            std::cout << "film: " << job->out.getFullPathName() << std::endl;
        }
        std::cout << "sound: " << wavFile.getFullPathName() << "  (the plugin's peak " << juce::String(juce::Decibels::gainToDecibels(raw), 1) << " dBFS)" << std::endl;
    }
    std::cout << "took " << juce::String((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, 1) << " s" << std::endl;
    walk.setLookAndFeel(nullptr);
    return 0;
}

int run(Args args)
{
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    if (args.has("test-take"))
        return testTake(args);
    if (args.has("test-score"))
        return testScore(args);
    if (args.has("overlay"))
        return renderOverlay(args);
    // a take: a performance recorded in the plugin
    std::unique_ptr<rysum::Take> take;
    if (args.has("take"))
    {
        take = std::make_unique<rysum::Take>();
        juce::String err;
        if (!take->load(cwd.getChildFile(args.get("take")), err))
        {
            std::cout << err << std::endl;
            return 2;
        }
        if (args.has("info"))
        {
            auto h = take->header;
            if (auto *o = h.getDynamicObject())
                o->removeProperty("params");
            std::cout << juce::JSON::toString(h, false) << std::endl;
            return 0;
        }
        if (args.has("notes"))
        {
            // the take's note attacks, as the engine got them: seconds from the take's start, note, velocity, channel
            juce::String csv = "seconds,note,velocity,channel\n";
            int count = 0;
            for (const auto &b : take->blocks)
                for (const auto meta : b.midi)
                {
                    const auto m = meta.getMessage();
                    if (!m.isNoteOn())
                        continue;
                    const double t = (double)(b.start + meta.samplePosition) / take->sampleRate;
                    csv << juce::String(t, 4) << "," << m.getNoteNumber() << "," << (int)m.getVelocity() << ","
                        << m.getChannel() << "\n";
                    ++count;
                }
            const auto f = cwd.getChildFile(args.get("notes"));
            if (!f.replaceWithText(csv, false, false, "\n"))
            {
                std::cout << "cannot write " << f.getFullPathName() << std::endl;
                return 2;
            }
            std::cout << count << " note attacks: " << f.getFullPathName() << std::endl;
            return 0;
        }
    }
    std::unique_ptr<FilmJob> job;
    if (args.has("film"))
    {
        job = std::make_unique<FilmJob>();
        juce::String err;
        if (!job->load(cwd.getChildFile(args.get("film")), err))
        {
            std::cout << "error " << err << std::endl;
            return 2;
        }
        const auto &v = job->v;
        for (const auto *k : {"samples", "size", "room"})
            if (!args.has(k) && v[k].toString().isNotEmpty())
                args.kv[k] = v[k].toString();
        args.kv["output"] = v["output"].toString() == "stereo" ? "stereo" : "binaural";
        if (!args.has("out"))
            args.kv["out"] = job->work.getFullPathName();
        args.kv["name"] = "film";
    }
    if (!args.has("samples") || !args.has("out"))
    {
        std::cout << "usage: RysumVideo --samples <folder> --out <folder> [--midi f.mid] [--besetzung f.json] [--list]\n"
                     "       [--patch name] [--room name] [--camera front|orbit|nave|dolly|rise|still]\n"
                     "       [--view saal|page:<name>|split:<name>] [--formats vertical,square,landscape]\n"
                     "       [--seconds s] [--start s] [--tail s] [--tempo f] [--fps n] [--output binaural|stereo]\n"
                     "       [--ears camera|fixed] [--caption text] [--name base] [--ffmpeg exe] [--crf n]\n"
                     "       RysumVideo --take f.rysumtake [--info | --notes f.csv] [--camera performed|follow|<preset>] ...\n"
                     "       RysumVideo --score film.json --midi f.mid ... | --params <text> | --test-score <folder>\n"
                     "       RysumVideo --test-take <folder> --samples <folder>"
                  << std::endl;
        return 2;
    }
    // a film's score (FilmScore.h)
    std::unique_ptr<rysum::film::Score> score;
    if (args.has("score") && take == nullptr)
    {
        score = std::make_unique<rysum::film::Score>();
        juce::String err;
        if (!score->load(cwd.getChildFile(args.get("score")), err))
        {
            std::cout << err << std::endl;
            return 2;
        }
    }
    if (job != nullptr)
    {
        // (its shots are made when the stage is known)
        const auto &v = job->v;
        score = std::make_unique<rysum::film::Score>();
        auto *o = new juce::DynamicObject();
        score->v = juce::var(o);
        score->fps = juce::jlimit(1, 60, (int)v.getProperty("fps", 24));
        const double tail = job->sound != juce::File() ? 1.0 : 6.0; // (the room's own end; the sound file has its own)
        score->seconds = std::ceil((job->length + tail) * score->fps) / score->fps;
        score->preroll = 2.0;
        score->fadeIn = juce::jmin(1.5, 0.1 * score->seconds);
        score->fadeOut = score->soundOut = juce::jmin(tail > 2.0 ? 3.5 : 1.0, 0.2 * score->seconds);
        score->soundIn = 0.02;
        auto &c = job->camera;
        c.manner = v.getProperty("camera", "konzert").toString();
        c.look = v.getProperty("look", "photo").toString();
        // (ears that jump with every cut are no pleasure: they stay at the listener's place; one long way takes them along)
        const bool cuts = c.manner == "konzert" || c.manner == "nah";
        o->setProperty("ears", v.getProperty("ears", cuts ? "fixed" : "camera"));
        if (const auto text = v["title"].toString().trim(); text.isNotEmpty() && score->seconds > 6.0)
            score->titles.push_back({text, 0.8, juce::jmin(6.0, 0.5 * score->seconds), 0.05f, 0.5f, 0.86f, 1.2f, true});
    }
    // the piece and its Besetzung
    Besetzung bes;
    if (args.has("besetzung") || (score != nullptr && job == nullptr))
    {
        juce::String err;
        if (!readBesetzung(cwd.getChildFile(args.get("besetzung", args.get("score"))), bes, err))
        {
            std::cout << err << std::endl;
            return 2;
        }
        if (err.isNotEmpty())
            std::cout << err;
    }
    if (args.has("tempo"))
        bes.tempo = juce::jlimit(0.1, 4.0, args.num("tempo", 1.0));
    double pieceEnd = 0.0;
    std::vector<TimedMidi> piece;
    const juce::File midiFile = args.has("midi") ? cwd.getChildFile(args.get("midi")) : juce::File();
    if (take != nullptr)
        pieceEnd = take->seconds();
    else if (job != nullptr)
        pieceEnd = job->length; // (the notes when the organ stands: its assignments decide what is one)
    else if (args.has("midi"))
    {
        piece = loadPiece(midiFile, bes, args.has("list"), pieceEnd);
        if (args.has("list"))
            return 0;
        if (piece.empty())
            return 2;
    }
    else
        piece = demoPiece(pieceEnd);

    const int fps = juce::jlimit(1, 120, (int)args.num("fps", take != nullptr ? 60 : score != nullptr ? score->fps : 30));
    // (a take plays at the rate it was recorded at; its blocks fall where they fell, the frames between them)
    const double sr = take != nullptr ? take->sampleRate : 48000.0;
    if (take == nullptr && 48000 % fps != 0)
    {
        std::cout << "48000 must divide by the frame rate (24, 25, 30, 48, 50, 60 ...)" << std::endl;
        return 2;
    }
    const int spf = 48000 / fps;
    const double start = juce::jmax(0.0, args.num("start", 0.0));
    const double tail = juce::jmax(0.0, args.num("tail", take != nullptr ? 2.0 : 4.0));
    const double seconds = score != nullptr ? score->seconds : args.has("seconds") ? juce::jmax(1.0, args.num("seconds", 10.0))
                                               : juce::jmin(90.0, juce::jmax(2.0, pieceEnd - start + tail));
    const bool cut = start + seconds < pieceEnd + tail - 0.01;
    const int frames = (int)std::ceil(seconds * fps);
    const int total = take != nullptr ? (int)std::llround(frames * sr / fps) : frames * spf;
    const auto outDir = cwd.getChildFile(args.get("out"));
    outDir.createDirectory();
    const juce::String base = args.get("name", take != nullptr ? cwd.getChildFile(args.get("take")).getFileNameWithoutExtension()
                                                : midiFile.existsAsFile() ? midiFile.getFileNameWithoutExtension() : "rysum");

    // the plugin, as in a host
    auto proc = std::make_unique<RysumProcessor>();
    proc->loadSamples(cwd.getChildFile(args.get("samples")));
    for (int i = 0; i < 1200 && proc->getLibrary() == nullptr; ++i)
        pump(50);
    if (proc->getLibrary() == nullptr)
    {
        std::cout << "the samples did not load: " << proc->getLoadStatus() << std::endl;
        return 2;
    }
    std::cout << "samples: " << proc->getLoadStatus() << std::endl;
    if (args.has("params"))
    {
        const auto want = args.get("params");
        for (auto *q : proc->getParameters())
            if (auto *r = dynamic_cast<juce::RangedAudioParameter *>(q))
            {
                if (want != "all" && !r->paramID.containsIgnoreCase(want) && !r->getName(80).containsIgnoreCase(want))
                    continue;
                const auto &rg = r->getNormalisableRange();
                std::cout << r->paramID << "  [" << rg.start << " .. " << rg.end << "] default " << rg.convertFrom0to1(r->getDefaultValue())
                          << " (" << r->getText(r->getDefaultValue(), 40) << ")  " << r->getName(80) << std::endl;
            }
        return 0;
    }
    pump(400); // (the first timer ticks: factory patches written, defaults loaded)
    juce::AudioProcessor::BusesLayout lay;
    lay.inputBuses.add(juce::AudioChannelSet::stereo());
    lay.inputBuses.add(juce::AudioChannelSet::stereo());
    lay.outputBuses.add(juce::AudioChannelSet::stereo());
    proc->setBusesLayout(lay);
    proc->setNonRealtime(true);
    constexpr int kBlock = 800;
    const int maxBlock = juce::jmax(kBlock, take != nullptr ? take->maxBlock : 0);
    proc->setRateAndBufferSizeDetails(sr, maxBlock);
    proc->prepareToPlay(sr, maxBlock);
    auto setReal = [&](const juce::String &id, float v)
    {
        if (auto *q = proc->apvts.getParameter(id))
            q->setValueNotifyingHost(q->convertTo0to1(v));
    };
    const juce::String patchName = take != nullptr ? juce::String() : args.get("patch", bes.patch);
    std::unique_ptr<rysum::TakePlayer> player;
    if (take != nullptr)
    {
        // the plugin as it was when the take began (its patch, its room, its stops)
        proc->setStateInformation(take->state.getData(), (int)take->state.getSize());
        pump(400);
        player = std::make_unique<rysum::TakePlayer>(*take, *proc, [&](const juce::String &id) { return proc->apvts.getRawParameterValue(id); });
        std::cout << "take: " << juce::String(take->seconds(), 2) << " s at " << take->sampleRate << " Hz, " << take->blocks.size()
                  << " blocks, " << take->keys.size() << " keyframes, " << (int)take->header["notes"] << " notes" << std::endl;
    }
    if (job != nullptr)
    {
        proc->setStateInformation(job->state.getData(), (int)job->state.getSize());
        pump(400);
        piece = job->notes(*proc);
        job->readNotes(piece, *proc);
        if (job->rec.autoBeats >= 0.0)
            job->autoBeats = job->rec.autoBeats + job->from * proc->getAuto().tempo / 60.0;
        job->tell(0.0);
    }
    if (patchName.isNotEmpty())
    {
        const auto pf = findPatch(patchName);
        if (!pf.existsAsFile() || !proc->loadPatch(pf))
        {
            std::cout << "no patch '" << patchName << "' in " << RysumProcessor::getPatchFolder().getFullPathName() << std::endl;
            return 2;
        }
        std::cout << "patch: " << pf.getFileNameWithoutExtension() << std::endl;
    }
    if (take == nullptr || args.has("output"))
        setReal("output", args.get("output", "binaural") == "stereo" ? 0.0f : (float)RysumProcessor::kBinauralOutput);
    // the Besetzung: the stops of all voices pulled (the others pushed in), each channel its own
    if (!bes.voices.empty())
    {
        int all = 0;
        for (const auto &v : bes.voices)
            all |= v.stopMask;
        // (a Besetzung without any stops: the patch's own stops and Kanalregister, e.g. one saved by --save-patch)
        if (all != 0)
        {
            for (int s = 0; s < rysum::kNumStops; ++s)
                setReal(RysumProcessor::stopParamId(s), ((all >> s) & 1) ? 1.0f : 0.0f);
            for (int c = 1; c <= 16; ++c)
                proc->setChanStops(c, c <= (int)bes.voices.size() ? bes.voices[(size_t)c - 1].stopMask : 0);
        }
    }
    if (args.has("save-patch"))
    {
        // the patch as the film plays it (its stops, each voice's channel registration): for playing the piece
        // in the plugin itself, from a host's MIDI tracks on the same channels
        const bool saved = proc->savePatch(args.get("save-patch"));
        std::cout << (saved ? "saved the patch " : "could not save the patch ") << args.get("save-patch") << " in "
                  << RysumProcessor::getPatchFolder().getFullPathName() << std::endl;
    }

    // the pictures
    juce::SharedResourcePointer<rysum::ui::Assets> assets;
    juce::SharedResourcePointer<rysum::ui::LookAndFeel> lnf;
    const juce::String view = args.get("view", "saal");
    const int page = view.contains(":") ? pageIndex(view.fromFirstOccurrenceOf(":", false, false)) : -1;
    if (view.contains(":") && page < 0)
    {
        std::cout << "unknown page in --view " << view << std::endl;
        return 2;
    }
    const bool split = view.startsWith("split:"), pageOnly = view.startsWith("page:");
    std::unique_ptr<RysumEditor> editor;
    RysumContent *content = nullptr;
    if (page >= 0)
    {
        editor.reset(dynamic_cast<RysumEditor *>(proc->createEditor()));
        editor->setSize(1280, 720);
        content = dynamic_cast<RysumContent *>(editor->getChildComponent(0));
        if (content != nullptr)
            content->showView(page);
    }
    std::vector<Film> films;
    juce::StringArray fmts;
    fmts.addTokens(args.get("formats", "vertical"), ",", {});
    if (score != nullptr)
        fmts = {"film"};
    for (auto n : fmts)
    {
        Film f;
        f.fmt = formatFor(n.trim());
        if (score != nullptr)
        {
            const auto size = args.get("size", "1920x1080");
            f.fmt = {"film", juce::jlimit(64, 7680, size.upToFirstOccurrenceOf("x", false, true).getIntValue()) & ~1,
                     juce::jlimit(64, 4320, size.fromFirstOccurrenceOf("x", false, true).getIntValue()) & ~1, 50.0f};
        }
        const auto full = juce::Rectangle<int>(f.fmt.w, f.fmt.h);
        if (pageOnly)
            f.pageArea = full;
        else if (split)
        {
            if (f.fmt.w > f.fmt.h)
            {
                f.walkArea = full;
                f.pageArea = full.withSizeKeepingCentre(f.fmt.w * 4 / 10, f.fmt.w * 4 / 10 * 9 / 16)
                                 .withPosition(f.fmt.w - f.fmt.w * 4 / 10 - 32, f.fmt.h - f.fmt.w * 4 / 10 * 9 / 16 - 32);
            }
            else
            {
                const int ph = f.fmt.w * 9 / 16;
                f.walkArea = full.withTrimmedBottom(ph);
                f.pageArea = full.withTrimmedTop(f.fmt.h - ph);
            }
        }
        else
            f.walkArea = full;
        if (!f.walkArea.isEmpty())
        {
            f.walk = std::make_unique<rysum::ui::WalkView>(*proc);
            f.walk->setLookAndFeel(&lnf.get());
            f.walk->setSize(f.walkArea.getWidth(), f.walkArea.getHeight());
            f.walk->setTestMode(true);
            f.walk->setVisible(true);
            f.walk->setFilmMode(true);
        }
        f.frame = juce::Image(juce::Image::ARGB, f.fmt.w, f.fmt.h, true);
        films.push_back(std::move(f));
    }
    if (films.empty())
        return 2;
    // the room: one of the built-in ones (its model heard), as the 3D view's menu loads it
    const juce::String roomName = args.get("room", take != nullptr ? juce::String() : bes.room);
    if (roomName.isNotEmpty())
    {
        int idx = -1;
        const auto &rooms = rysum::builtInRooms();
        for (int i = 0; i < (int)rooms.size(); ++i)
            if (juce::String::fromUTF8(rooms[(size_t)i].name).startsWithIgnoreCase(roomName))
                idx = i;
        if (idx < 0)
        {
            std::cout << "unknown room " << roomName << " (";
            for (const auto &r : rooms)
                std::cout << juce::String::fromUTF8(r.name) << " ";
            std::cout << ")" << std::endl;
            return 2;
        }
        rysum::ui::WalkView *wv = nullptr;
        for (auto &f : films)
            if (f.walk != nullptr && wv == nullptr)
                wv = f.walk.get();
        std::unique_ptr<rysum::ui::WalkView> tmp;
        if (wv == nullptr)
        {
            tmp = std::make_unique<rysum::ui::WalkView>(*proc);
            wv = tmp.get();
        }
        wv->loadBuiltInRoomForTest(idx);
        setReal("simOn", 1.0f);
        if (player != nullptr)
        {
            // (another room than the take's: its walls are elsewhere - the pipes fly anew, not as recorded)
            player->checkKeys = false;
            std::cout << "the take in another room: the throws are simulated anew there" << std::endl;
        }
        std::cout << "room: " << juce::String::fromUTF8(rooms[(size_t)idx].name) << std::endl;
    }
    // --set id=value,id=value: any parameter by its id, in its own units (e.g. glitchSort=0.5); with a take after
    // its first values, so it holds until the take itself moves that control
    auto applySets = [&]() -> bool
    {
        if (!args.has("set"))
            return true;
        for (auto item : juce::StringArray::fromTokens(args.get("set"), ",", ""))
        {
            item = item.trim();
            const auto id = item.upToFirstOccurrenceOf("=", false, false).trim();
            if (proc->apvts.getParameter(id) == nullptr || !item.containsChar('='))
            {
                std::cout << "--set: no parameter '" << id << "' (id=value)" << std::endl;
                return false;
            }
            setReal(id, item.fromFirstOccurrenceOf("=", false, false).trim().getFloatValue());
            std::cout << "set " << id << " = " << item.fromFirstOccurrenceOf("=", false, false).trim() << std::endl;
        }
        return true;
    };
    // settle: the room's tails and the headphone decoder built and taken over by the audio thread
    if (score != nullptr)
    {
        proc->walkDark = (bool)score->v.getProperty("dark", false);
        for (const auto &[id, v] : score->set)
        {
            if (proc->apvts.getParameter(id) == nullptr)
            {
                std::cout << "the score sets no parameter of this plugin: " << id << std::endl;
                return 2;
            }
            setReal(id, v);
        }
        for (const auto &[id, l] : score->lines)
        {
            if (proc->apvts.getParameter(id) == nullptr)
            {
                std::cout << "the score moves no parameter of this plugin: " << id << std::endl;
                return 2;
            }
            setReal(id, l.at(0.0));
        }
    }
    if (take != nullptr)
        player->applyBaseline();
    else if (!applySets())
        return 2;
    settle(*proc, kBlock);
    if (take != nullptr)
    {
        // the take's world: where every pipe was, how fast it flew, the clocks - as when it was recorded
        player->applyBaseline();
        proc->engine.loadWorld(*take->world);
        if (!applySets())
            return 2;
    }
    juce::AudioBuffer<float> buf(juce::jmax(proc->getTotalNumInputChannels(), proc->getTotalNumOutputChannels()),
                                 juce::jmax(kBlock, take != nullptr ? take->maxBlock : 0));
    juce::MidiBuffer none;
    // the stage: the room and the pipes (from a first frame)
    Stage stage;
    rysum::ui::WalkView *first = nullptr;
    for (auto &f : films)
        if (f.walk != nullptr && first == nullptr)
            first = f.walk.get();
    const juce::String camera = args.get("camera", take != nullptr ? "performed" : "orbit");
    if (first != nullptr)
    {
        first->createComponentSnapshot(first->getLocalBounds(), true, 1.0f);
        const auto r = first->filmRoom();
        stage.W = r.W();
        stage.L = r.L();
        stage.H = r.H();
        const auto hp = rysum::listenerPos(r);
        stage.base = {hp.x, hp.y, hp.z};
        stage.home = {hp.x + proc->walkPose[0].load(), hp.y + proc->walkPose[1].load(), hp.z};
        stage.homeYaw = proc->walkPose[2].load();
        stage.homePitch = proc->walkPose[3].load();
        V3 lo, hi;
        if (first->filmPipeBounds(lo, hi))
        {
            stage.organ = {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
            stage.extent = juce::jmax(1.0f, 0.5f * std::sqrt((hi.x - lo.x) * (hi.x - lo.x) + (hi.y - lo.y) * (hi.y - lo.y)));
        }
        else
            stage.organ = {stage.W * 0.5f, stage.L * 0.85f, 3.0f};
        float ddx = stage.home.x - stage.organ.x, ddy = stage.home.y - stage.organ.y;
        float l = std::sqrt(ddx * ddx + ddy * ddy);
        if (l < 0.5f)
        {
            // (the listener stands in the pipes: look at them from the longer side of the room)
            ddx = 0.0f;
            ddy = stage.organ.y > stage.L * 0.5f ? -1.0f : 1.0f;
            l = 1.0f;
        }
        stage.dx = ddx / l;
        stage.dy = ddy / l;
        stage.homeDist = l;
        if (const auto ac = proc->getWalkAcoustics())
        {
            // a room model: walls, pillars and steps can stand between a place and the pipes
            const V3 target{stage.organ.x, stage.organ.y, juce::jmax(1.6f, stage.organ.z)};
            auto sees = [&](V3 eye)
            { return !ac->blocked({eye.x, eye.y, eye.z}, {target.x, target.y, target.z}); };
            auto along = [&](float d, float z) { return inside(stage, {stage.organ.x + stage.dx * d, stage.organ.y + stage.dy * d, z}); };
            float d = roomAlong(stage, stage.dx, stage.dy);
            while (d > 3.0f && !(sees(along(d, 1.7f)) && sees(along(d, 2.4f))))
                d -= 0.5f;
            stage.farSeen = d;
            const float base = std::atan2(stage.dy, stage.dx);
            float r = juce::jlimit(3.0f, juce::jmax(3.0f, d), juce::jmax(4.5f, 1.6f * stage.extent + 3.0f));
            for (; r > 2.5f; r -= 0.5f)
            {
                bool all = true;
                for (int k = -3; k <= 3 && all; ++k)
                {
                    const float a = base + juce::degreesToRadians(20.0f * (float)k);
                    for (float z : {2.0f, 2.9f})
                        all = all && sees(inside(stage, {stage.organ.x + r * std::cos(a), stage.organ.y + r * std::sin(a), z}));
                }
                if (all)
                    break;
            }
            stage.orbitSeen = r;
            std::cout << "the model: walks from " << juce::String(d, 1) << " m, circles at " << juce::String(r, 1)
                      << " m (the pipes in sight)" << std::endl;
        }
        std::cout << "stage: room " << juce::String(stage.W, 1) << " x " << juce::String(stage.L, 1) << " x " << juce::String(stage.H, 1)
                  << " m, pipes around " << juce::String(stage.organ.x, 1) << " / " << juce::String(stage.organ.y, 1) << " / "
                  << juce::String(stage.organ.z, 1) << " (half width " << juce::String(stage.extent, 1) << " m), camera " << camera << std::endl;
    }
    const bool earsFixed = args.get("ears", "camera") == "fixed";
    const float fixX = proc->engine.viewX, fixY = proc->engine.viewY, fixYaw = proc->engine.viewYaw,
                fixPitch = proc->engine.viewPitch;

    if (score != nullptr)
        return renderScore(args, *score, *proc, films.front(), piece, base, outDir, fps, bes, job.get());

    // the encoders
    const juce::String ffmpeg = args.get("ffmpeg", "ffmpeg");
    const int crf = juce::jlimit(0, 51, (int)args.num("crf", 18));
    for (auto &f : films)
    {
        f.file = outDir.getChildFile(base + "_" + f.fmt.name + ".video.mp4");
        f.file.deleteFile();
        const juce::String cmd = "\"" + ffmpeg + "\" -hide_banner -loglevel error -y -f rawvideo -pix_fmt bgra -s " +
                                 juce::String(f.fmt.w) + "x" + juce::String(f.fmt.h) + " -r " + juce::String(fps) +
                                 " -i - -an -c:v libx264 -preset medium -crf " + juce::String(crf) +
                                 " -maxrate 16M -bufsize 32M -pix_fmt yuv420p -movflags +faststart \"" + f.file.getFullPathName() + "\"";
#if JUCE_WINDOWS
        f.pipe = _popen(("\"" + cmd + "\"").toRawUTF8(), "wb");
#else
        f.pipe = popen(cmd.toRawUTF8(), "w");
#endif
        if (f.pipe == nullptr)
        {
            std::cout << "cannot start ffmpeg (" << ffmpeg << ")" << std::endl;
            return 2;
        }
    }

    // the film: every frame its picture, then its sound
    // (the plugin's latency - the binaural decoder's, for one - is taken off the front: sound and picture meet)
    const int latency = juce::jmax(0, proc->getLatencySamples());
    std::cout << "latency " << latency << " samples" << std::endl;
    juce::AudioBuffer<float> audio(2, total + latency);
    audio.clear();
    size_t next = 0;
    while (next < piece.size() && piece[next].t < start)
    {
        // (a piece begun in the middle: what was struck before still sounds - its notes on now)
        ++next;
    }
    {
        std::map<int, juce::MidiMessage> held;
        for (size_t i = 0; i < next; ++i)
        {
            const auto &m = piece[i].m;
            const int key = m.getChannel() * 128 + m.getNoteNumber();
            if (m.isNoteOn())
                held[key] = m;
            else if (m.isNoteOff())
                held.erase(key);
        }
        juce::MidiBuffer mb;
        for (auto &[k, m] : held)
            mb.addEvent(m, 0);
        if (!mb.isEmpty())
        {
            buf.clear();
            proc->processBlock(buf, mb);
        }
    }
    // the sound up to a sample of the film (from its start): the piece in blocks of 800, its notes at their samples;
    // a take in its own blocks, its inputs given back block by block
    int64_t done = 0;
    auto keep = [&](const juce::AudioBuffer<float> &blk, int64_t at, int n)
    {
        // (the part of a block inside the film)
        const int64_t a = juce::jmax((int64_t)0, at), b = juce::jmin((int64_t)(total + latency), at + n);
        for (int c = 0; c < 2 && a < b; ++c)
            audio.copyFrom(c, (int)a, blk, c, (int)(a - at), (int)(b - a));
    };
    int takeBlock = 0, badKeys = 0;
    const int64_t takeStart = take != nullptr ? (int64_t)std::llround(start * sr) : 0;
    auto takeStep = [&]
    {
        int n = 512;
        if (takeBlock < (int)take->blocks.size())
        {
            player->prepareBlock(takeBlock);
            n = take->blocks[(size_t)takeBlock].n;
        }
        else
            player->hold(); // (after the take: everything as it was left, nothing new)
        juce::AudioBuffer<float> blk(buf.getArrayOfWritePointers(), buf.getNumChannels(), n);
        blk.clear();
        proc->processBlock(blk, none);
        if (!player->blockEnd(proc->engine))
            ++badKeys;
        keep(blk, done - takeStart, n);
        done += n;
        ++takeBlock;
    };
    auto advance = [&](int64_t upto)
    {
        if (take != nullptr)
        {
            while (done - takeStart < upto)
            {
                // ('done' counts from the take's first sample, the film from 'start')
                takeStep();
            }
            return;
        }
        while (done < upto)
        {
            const int n = (int)juce::jmin((int64_t)kBlock, upto - done);
            const double tEnd = start + (double)(done + n) / 48000.0;
            juce::MidiBuffer mb;
            while (next < piece.size() && piece[next].t < tEnd)
            {
                const int at = juce::jlimit(0, n - 1, (int)std::floor((piece[next].t - start) * 48000.0) - (int)done);
                mb.addEvent(piece[next].m, at);
                ++next;
            }
            juce::AudioBuffer<float> blk(buf.getArrayOfWritePointers(), buf.getNumChannels(), n);
            blk.clear();
            proc->processBlock(blk, mb);
            keep(blk, done, n);
            done += n;
        }
    };
    if (take != nullptr)
        proc->takePlayer = player.get();
    // (a take begun later than its first sample: what came before is played - unheard, unseen - so the pipes are
    //  where they were then)
    if (take != nullptr)
        while (done < takeStart)
            takeStep();

    // a take's camera: the player's inputs at a sample (between two blocks: eased from one to the next)
    auto poseAt = [&](int64_t t) -> rysum::OrganEngine::PlayerIn
    {
        const int b = take->blockAt(t);
        auto a = take->blocks[(size_t)b].plin;
        if (b + 1 < (int)take->blocks.size())
        {
            const auto &nb = take->blocks[(size_t)b + 1];
            const float u = (float)juce::jlimit(0.0, 1.0, (double)(t - take->blocks[(size_t)b].start) / juce::jmax(1, take->blocks[(size_t)b].n));
            const auto &q = nb.plin;
            auto mix = [u](float x, float y) { return x + u * (y - x); };
            auto mixAz = [u](float x, float y) { return x + u * (std::fmod(y - x + 540.0f, 360.0f) - 180.0f); };
            a.camX = mix(a.camX, q.camX);
            a.camY = mix(a.camY, q.camY);
            a.camZ = mix(a.camZ, q.camZ);
            a.camYaw = mixAz(a.camYaw, q.camYaw);
            a.camPitch = mix(a.camPitch, q.camPitch);
            a.viewX = mix(a.viewX, q.viewX);
            a.viewY = mix(a.viewY, q.viewY);
            a.viewZ = mix(a.viewZ, q.viewZ);
            a.viewYaw = mixAz(a.viewYaw, q.viewYaw);
        }
        return a;
    };
    float followYaw = 0.0f;
    bool followHave = false;

    // the look: the Rysum style (captions, subtitles, the grain, fades through its background colour)
    rysum::film::Style style;
    {
        juce::String err;
        if (args.has("style") && !style.load(cwd.getChildFile(args.get("style")), err))
        {
            std::cout << err << std::endl;
            return 2;
        }
    }
    const juce::String caption = args.get("caption");
    std::vector<Cue> cues;
    if (args.has("subtitles"))
        cues = readSrt(cwd.getChildFile(args.get("subtitles")));
    const float filmGrain = (float)args.num("grain", style.filmGrain);
    double fadeIn = 0.4, fadeOut = cut ? 1.5 : 0.6;
    if (args.has("fade"))
    {
        fadeIn = juce::jmax(0.0, args.get("fade").upToFirstOccurrenceOf(",", false, false).getDoubleValue());
        fadeOut = juce::jmax(0.0, args.get("fade").fromFirstOccurrenceOf(",", false, false).getDoubleValue());
    }
    const bool hashFrames = std::getenv("RYSUM_VIDEO_HASH") != nullptr;
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    for (int fr = 0; fr < frames; ++fr)
    {
        const double tFilm = (double)fr / fps;
        const float u = (float)(tFilm / juce::jmax(0.001, seconds));
        // (a take: its blocks up to this frame first - the picture shows where the pipes are now)
        if (take != nullptr)
            advance((int64_t)std::llround(tFilm * sr));
        auto shot = cameraAt(camera == "performed" || camera == "follow" ? juce::String("front") : camera, stage, u);
        rysum::OrganEngine::PlayerIn pose;
        bool performed = false, figure = false;
        if (take != nullptr)
        {
            pose = poseAt(takeStart + (int64_t)std::llround(tFilm * sr));
            const bool inSaal = pose.walkOn != 0;
            performed = camera == "performed" && inSaal;
            figure = inSaal && !performed;
            if (camera == "follow" && inSaal)
            {
                // behind the player, a little above, its heading eased (a glance aside does not swing the camera)
                if (!followHave)
                    followYaw = pose.camYaw;
                followHave = true;
                followYaw += 0.08f * (std::fmod(pose.camYaw - followYaw + 540.0f, 360.0f) - 180.0f);
                const float a = juce::degreesToRadians(followYaw);
                const V3 fwd{-std::sin(a), std::cos(a), 0.0f};
                const V3 at{stage.base.x + pose.viewX, stage.base.y + pose.viewY, stage.base.z + pose.viewZ};
                const V3 eye = inside(stage, {at.x - fwd.x * 4.6f, at.y - fwd.y * 4.6f, at.z + 1.3f});
                shot = lookAt(eye, {at.x + fwd.x * 3.0f, at.y + fwd.y * 3.0f, at.z - 0.4f});
            }
        }
        for (auto &f : films)
        {
            juce::Graphics g(f.frame);
            g.fillAll(style.bg);
            if (f.walk != nullptr)
            {
                f.walk->setFilmClock(tFilm * 1000.0);
                if (performed)
                    f.walk->setFilmPose(pose.camX, pose.camY, pose.camZ, pose.camYaw, pose.camPitch, f.fmt.fov * juce::jlimit(0.5f, 1.6f, pose.camFov / 70.0f));
                else
                    f.walk->setFilmCamera(shot.x, shot.y, shot.z, shot.yaw, shot.pitch, f.fmt.fov);
                f.walk->setFilmFigure(figure, pose.viewX, pose.viewY, pose.viewZ, pose.camYaw);
                if (earsFixed && take == nullptr)
                {
                    proc->engine.viewX = fixX;
                    proc->engine.viewY = fixY;
                    proc->engine.viewYaw = fixYaw;
                    proc->engine.viewPitch = fixPitch;
                    proc->engine.viewZ = 0.0f;
                }
                auto img = f.walk->createComponentSnapshot(f.walk->getLocalBounds(), true, 1.0f);
                g.drawImageAt(img, f.walkArea.getX(), f.walkArea.getY());
            }
            if (content != nullptr && !f.pageArea.isEmpty())
            {
                content->tick();
                auto img = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
                const auto fit = juce::RectanglePlacement(juce::RectanglePlacement::centred).appliedTo(img.getBounds().toFloat(), f.pageArea.toFloat());
                g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
                g.drawImage(img, fit);
                if (split && f.fmt.w > f.fmt.h)
                {
                    g.setColour(juce::Colours::white.withAlpha(0.35f));
                    g.drawRect(fit, 2.0f);
                }
            }
            // the paper's grain over the picture, then the captions (above the apps' own buttons and text)
            if (filmGrain > 0.0f)
                rysum::film::grain(g, f.frame.getBounds().toFloat(), filmGrain, style.forFormat(f.fmt.w, f.fmt.h).grainScale);
            if (caption.isNotEmpty())
                rysum::film::caption(g, style, f.fmt.w, f.fmt.h, caption, 1.0f);
            drawCues(g, style, f.fmt.w, f.fmt.h, cues, tFilm);
            const double fade = juce::jmin(1.0, fadeIn > 0.0 ? tFilm / fadeIn : 1.0, fadeOut > 0.0 ? (seconds - tFilm) / fadeOut : 1.0);
            if (fade < 1.0)
                g.fillAll(style.bg.withAlpha((float)(1.0 - juce::jmax(0.0, fade))));
            juce::Image::BitmapData bd(f.frame, juce::Image::BitmapData::readOnly);
            for (int y = 0; y < f.fmt.h; ++y)
                std::fwrite(bd.getLinePointer(y), 4, (size_t)f.fmt.w, f.pipe);
            if (hashFrames)
            {
                // (RYSUM_VIDEO_HASH: every frame's pixels as drawn, before the encoder - for checking that two
                //  takes are the same)
                uint64_t hsh = 1469598103934665603ull; // (FNV-1a)
                for (int y = 0; y < f.fmt.h; ++y)
                {
                    const auto *px = bd.getLinePointer(y);
                    for (int i = 0; i < f.fmt.w * 4; ++i)
                        hsh = (hsh ^ px[i]) * 1099511628211ull;
                }
                std::cout << "frame " << fr << " " << f.fmt.name << " " << juce::String::toHexString((juce::int64)hsh) << std::endl;
            }
        }
        // its sound (the piece: this frame's samples, after its picture)
        if (take == nullptr)
            advance((int64_t)(fr + 1) * spf);
        if (fr % (fps * 2) == 0)
        {
            const double el = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
            std::cout << "  " << juce::String(tFilm, 1) << " s of " << juce::String(seconds, 1) << "  (" << juce::String(el, 0)
                      << " s so far)" << std::endl;
        }
    }
    for (auto &f : films)
    {
#if JUCE_WINDOWS
        _pclose(f.pipe);
#else
        pclose(f.pipe);
#endif
        f.pipe = nullptr;
    }
    advance(total + latency);
    proc->takePlayer = nullptr;
    if (take != nullptr)
    {
        if (player->checkKeys)
            std::cout << "take: " << player->compared << " keyframes compared, "
                      << (player->firstBad < 0 ? juce::String("all as recorded")
                                               : "the bodies differ from keyframe " + juce::String(player->firstBad) + " on (" + juce::String(badKeys) + " differ)")
                      << std::endl;
    }
    if (latency > 0)
        for (int c = 0; c < 2; ++c)
            std::memmove(audio.getWritePointer(c), audio.getReadPointer(c) + latency, sizeof(float) * (size_t)total);
    // the sound: faded in and out like the picture; its loudness reported
    for (int c = 0; c < 2; ++c)
    {
        if (fadeIn > 0.0)
            audio.applyGainRamp(c, 0, juce::jmin(total, (int)(0.05 * sr)), 0.0f, 1.0f);
        const int fo = juce::jmin(total, (int)(fadeOut * sr));
        if (fo > 0)
            audio.applyGainRamp(c, total - fo, fo, 1.0f, 0.0f);
    }
    const float rawPeak = audio.getMagnitude(0, total);
    // (the loudest moment to --peak dBFS, -1 by default: the apps turn films down to their own loudness, never up
    //  much - a quiet organ stays quiet. --peak 0 or above: as the plugin played it)
    const double want = args.num("peak", -1.0);
    if (want < 0.0 && rawPeak > 1.0e-6f)
        audio.applyGain((float)juce::Decibels::decibelsToGain(want) / rawPeak);
    std::cout << "the plugin's peak " << juce::String(juce::Decibels::gainToDecibels(rawPeak), 1) << " dBFS" << std::endl;
    const float peak = audio.getMagnitude(0, total);
    const auto wavFile = outDir.getChildFile(base + ".wav");
    writeWav(wavFile, audio, total, sr);
    std::cout << "sound: " << wavFile.getFullPathName() << "  peak " << juce::String(juce::Decibels::gainToDecibels(peak), 1)
              << " dBFS" << (peak > 0.999f ? "  (CLIPPED - turn the patch down)" : "") << std::endl;
    for (auto &f : films)
        std::cout << "video: " << f.file.getFullPathName() << "  " << f.fmt.w << "x" << f.fmt.h << ", " << frames << " frames at "
                  << fps << " fps" << std::endl;
    std::cout << "took " << juce::String((juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, 1) << " s" << std::endl;
    for (auto &f : films)
        if (f.walk != nullptr)
            f.walk->setLookAndFeel(nullptr);
    films.clear();
    editor.reset();
    proc.reset();
    return 0;
}
// ---------------------------------------------------------------------------------------------------------
// --test-take: a take recorded and replayed without a screen
std::unique_ptr<RysumProcessor> makeProc(const juce::File &samples, double rate, int maxBlock)
{
    auto p = std::make_unique<RysumProcessor>();
    p->loadSamples(samples);
    for (int i = 0; i < 1200 && p->getLibrary() == nullptr; ++i)
        pump(50);
    if (p->getLibrary() == nullptr)
        return nullptr;
    pump(400);
    juce::AudioProcessor::BusesLayout lay;
    lay.inputBuses.add(juce::AudioChannelSet::stereo());
    lay.inputBuses.add(juce::AudioChannelSet::stereo());
    lay.outputBuses.add(juce::AudioChannelSet::stereo());
    p->setBusesLayout(lay);
    p->setNonRealtime(true);
    p->setRateAndBufferSizeDetails(rate, maxBlock);
    p->prepareToPlay(rate, maxBlock);
    return p;
}

/** replays a take in a fresh plugin, as RysumVideo does; returns the keyframes compared and the first that differed */
std::pair<int, int> replayTake(const juce::File &samples, const rysum::Take &take)
{
    auto p = makeProc(samples, take.sampleRate, juce::jmax(800, take.maxBlock));
    if (p == nullptr)
        return {0, -2};
    p->setStateInformation(take.state.getData(), (int)take.state.getSize());
    pump(400);
    rysum::TakePlayer pl(take, *p, [&](const juce::String &id) { return p->apvts.getRawParameterValue(id); });
    pl.applyBaseline();
    settle(*p, 800);
    pl.applyBaseline();
    p->engine.loadWorld(*take.world);
    p->takePlayer = &pl;
    juce::AudioBuffer<float> buf(juce::jmax(p->getTotalNumInputChannels(), p->getTotalNumOutputChannels()), take.maxBlock);
    juce::MidiBuffer none;
    for (int b = 0; b < (int)take.blocks.size(); ++b)
    {
        pl.prepareBlock(b);
        juce::AudioBuffer<float> blk(buf.getArrayOfWritePointers(), buf.getNumChannels(), take.blocks[(size_t)b].n);
        blk.clear();
        p->processBlock(blk, none);
        pl.blockEnd(p->engine);
    }
    p->takePlayer = nullptr;
    return {pl.compared, pl.firstBad};
}

/** --test-score: a score read from a file, its lines and its camera's curve (no samples, no picture) */
int testScore(const Args &args)
{
    const auto dir = juce::File::getCurrentWorkingDirectory().getChildFile(args.get("test-score"));
    dir.createDirectory();
    int bad = 0;
    auto check = [&](const char *what, bool ok)
    {
        std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
        bad += ok ? 0 : 1;
    };
    const auto f = dir.getChildFile("test-score.json");
    f.replaceWithText(R"({ "seconds": 20, "fps": 24, "fade": [1, 2],
        "auto": { "picture": [[0, 1], [10, 0]], "exposure": [[2, 0.5], [6, 0.1, "linear"], [8, 2, "hold"]], "lookHour": [[0, 6], [10, 8]] },
        "shots": [ { "from": 0, "keys": [ { "t": 0, "eye": [0, 0, 1], "at": [0, 5, 1], "fov": 60 },
                                          { "t": 4, "eye": [2, 1, 1], "at": [0, 5, 1], "fov": 50 },
                                          { "t": 10, "eye": [2, 6, 1], "at": [0, 9, 1], "fov": 50 } ] },
                   { "from": 10, "look": "field", "ease": "linear", "keys": [ { "t": 10, "eye": [1, 1, 1], "at": [0, 5, 1] } ] } ] })");
    rysum::film::Score s;
    juce::String err;
    check("the score is read", s.load(f, err));
    check("two shots, the second the Klangfeld", s.shots.size() == 2 && s.shots[1].look == "field");
    check("a line starts and ends at its points", s.exposure.at(0) == 0.5f && s.exposure.at(99) == 2.0f);
    check("linear and hold", std::abs(s.exposure.at(4) - 0.3f) < 1.0e-4f && std::abs(s.exposure.at(7.9) - 0.1f) < 1.0e-4f);
    check("a missing line leaves things as they are", s.glow.pts.empty() && s.glow.at(3) == 0.0f);
    check("a parameter's line", s.lines.size() == 1 && s.lines[0].first == "lookHour" && std::abs(s.lines[0].second.at(5) - 7.0f) < 1.0e-3f);
    if (s.shots.empty())
        return 1;
    auto pose = [&](double t) { return rysum::film::poseOf(s.shots[0], t, [](const rysum::film::Place &p) { return p.p; }); };
    check("the camera passes its keys", std::abs(pose(4).eye.x - 2.0f) < 1.0e-3f && std::abs(pose(4).eye.y - 1.0f) < 1.0e-3f && std::abs(pose(10).eye.y - 6.0f) < 1.0e-3f);
    float over = 0.0f, jump = 0.0f;
    for (int i = 1; i <= 240; ++i)
    {
        const auto a = pose((i - 1) / 24.0), b = pose(i / 24.0);
        over = std::max({over, b.eye.x - 2.0f, a.eye.y - b.eye.y});
        jump = std::max({jump, std::abs(b.eye.x - a.eye.x), std::abs(b.eye.y - a.eye.y)});
    }
    check("it never swings past a key", over < 1.0e-4f);
    check("it does not jump", jump < 0.1f);
    check("it is at rest at its ends", std::abs(pose(0.04).eye.x) < 0.002f && std::abs(pose(9.96).eye.y - 6.0f) < 0.002f);
    std::cout << (bad == 0 ? "test-score: all ok" : "test-score: FAIL") << std::endl;
    return bad == 0 ? 0 : 1;
}

int testTake(const Args &args)
{
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const auto samples = cwd.getChildFile(args.get("samples"));
    const auto outDir = cwd.getChildFile(args.get("test-take"));
    outDir.createDirectory();
    const auto file = outDir.getChildFile("test.rysumtake");
    int fails = 0;
    auto check = [&](bool ok, const juce::String &what)
    {
        std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
        fails += ok ? 0 : 1;
    };

    // ---- the performance: at 44.1 kHz in blocks of every size, the pipes of two stops bodies in the Saal
    constexpr double rate = 44100.0;
    auto a = makeProc(samples, rate, 1024);
    if (a == nullptr)
    {
        std::cout << "the samples did not load" << std::endl;
        return 2;
    }
    auto setReal = [&](const juce::String &id, float v)
    {
        if (auto *q = a->apvts.getParameter(id))
            q->setValueNotifyingHost(q->convertTo0to1(v));
    };
    if (args.has("room"))
    {
        // (in a room model: the pipes bounce off its walls, pillars and floors - its mesh must come back too)
        const auto &rooms = rysum::builtInRooms();
        int idx = -1;
        for (int i = 0; i < (int)rooms.size(); ++i)
            if (juce::String::fromUTF8(rooms[(size_t)i].name).startsWithIgnoreCase(args.get("room")))
                idx = i;
        if (idx < 0)
        {
            std::cout << "unknown room" << std::endl;
            return 2;
        }
        rysum::ui::WalkView wv(*a);
        wv.loadBuiltInRoomForTest(idx);
        setReal("simOn", 1.0f);
        settle(*a, 512);
        std::cout << "room: " << juce::String::fromUTF8(rooms[(size_t)idx].name) << (a->getWalkAcoustics() != nullptr ? " (its model)" : "") << std::endl;
    }
    setReal(RysumProcessor::stopParamId(0), 1.0f);
    setReal(RysumProcessor::stopParamId(1), 1.0f);
    setReal(RysumProcessor::motionParamId(0), (float)rysum::Motion::Fall);
    setReal(RysumProcessor::motionParamId(1), (float)rysum::Motion::Hover);
    auto &en = a->engine;
    const int sizes[] = {256, 512, 333, 1024, 97, 480, 700, 128, 64, 1000};
    juce::AudioBuffer<float> buf(juce::jmax(a->getTotalNumInputChannels(), a->getTotalNumOutputChannels()), 1024);
    int si = 0;
    double t = 0.0; // s since the take began (< 0: before)
    auto block = [&](juce::MidiBuffer &mb)
    {
        const int n = sizes[si++ % (int)std::size(sizes)];
        juce::AudioBuffer<float> blk(buf.getArrayOfWritePointers(), buf.getNumChannels(), n);
        blk.clear();
        a->processBlock(blk, mb);
        t += n / rate;
    };
    juce::MidiBuffer none;
    // before the take: the pipes moving already, one thrown (the take must start from this world, not a fresh one)
    t = -2.0;
    bool thrownBefore = false;
    while (t < 0.0)
    {
        if (!thrownBefore && t > -1.4)
        {
            en.playerAct(rysum::OrganEngine::Act::Throw, 0, 3, {3.0f, 2.0f, 4.0f});
            thrownBefore = true;
        }
        block(none);
    }
    juce::String err;
    check(a->startTake(file, err), "the take starts " + err);
    en.viewWalkOn = true;
    bool thrown = false, knocked = false, arranged = false, changed = false, pinned = false, noteOn = false, noteOff = false;
    t = 0.0;
    while (t < 6.0)
    {
        // walking, looking around
        en.viewX = 0.6f * (float)std::sin(t);
        en.viewY = 0.35f * (float)t;
        en.viewYaw = 25.0f * (float)std::sin(t * 0.7);
        en.camX = en.viewX.load();
        en.camY = en.viewY.load();
        en.camYaw = en.viewYaw.load();
        // a pipe carried from 1 s, thrown at 2.5 s
        if (t >= 1.0 && t < 2.5)
        {
            en.grabStop = 0;
            en.grabKey = 5;
            en.grabX = 4.0f + (float)t;
            en.grabY = 6.0f + 0.5f * (float)std::sin(t * 3.0);
            en.grabZ = 1.4f;
        }
        else if (t >= 2.5 && !thrown)
        {
            en.playerAct(rysum::OrganEngine::Act::Throw, 0, 5, {5.0f, 3.0f, 2.0f});
            en.grabStop = -1;
            en.grabKey = -1;
            thrown = true;
        }
        if (t >= 3.0 && !changed)
        {
            setReal(RysumProcessor::rateParamId(0), 0.37f); // (a parameter turned while playing)
            changed = true;
        }
        if (t >= 3.5 && !pinned)
        {
            en.pinMask[0].fetch_or((uint64_t)1 << 7);
            pinned = true;
        }
        if (t >= 4.0 && !knocked)
        {
            en.playerAct(rysum::OrganEngine::Act::Shock);
            knocked = true;
        }
        if (t >= 4.5 && !arranged)
        {
            for (int k = 0; k < 4; ++k)
            {
                en.goX[1][(size_t)k] = 2.0f + (float)k;
                en.goY[1][(size_t)k] = 3.0f;
                en.goZ[1][(size_t)k] = 2.0f;
                en.goMask[1].fetch_or((uint64_t)1 << k);
            }
            en.playerAct(rysum::OrganEngine::Act::Arrange);
            arranged = true;
        }
        en.magnetMode = (t >= 5.0 && t < 5.5) ? 1 : 0;
        if (t >= 5.0)
        {
            en.magnetX = 5.0f;
            en.magnetY = 8.0f;
            en.magnetZ = 2.0f;
            for (auto &m : en.magnetMask)
                m = ~(uint64_t)0;
        }
        juce::MidiBuffer mb;
        if (t >= 0.5 && !noteOn)
        {
            mb.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 17);
            noteOn = true;
        }
        if (t >= 1.5 && !noteOff)
        {
            mb.addEvent(juce::MidiMessage::noteOff(1, 60), 3);
            noteOff = true;
        }
        block(mb);
    }
    juce::File written;
    check(a->stopTake(err, &written), "the take is written " + err);
    const auto ownHash = a->engine.bodyHash();
    juce::ignoreUnused(ownHash);
    a.reset();

    rysum::Take take;
    check(take.load(file, err), "the take reads back " + err);
    if (fails > 0)
        return 1;
    int throws = 0;
    for (const auto &b : take.blocks)
        for (const auto &ac : b.acts)
            throws += ac.act == (int)rysum::OrganEngine::Act::Throw ? 1 : 0;
    std::cout << "take: " << take.blocks.size() << " blocks, " << juce::String(take.seconds(), 2) << " s, " << take.keys.size()
              << " keyframes, " << (int)take.header["notes"] << " notes, " << throws << " throw(s), header acts "
              << (take.header["acts"].getArray() != nullptr ? take.header["acts"].getArray()->size() : 0) << std::endl;
    check(take.sampleRate == rate, "the sample rate kept");
    check(throws == 1, "the throw recorded (the one before the take is in its world)");
    check(take.keys.size() >= 10, "keyframes every half second");
    bool bodiesMove = false;
    for (const auto &k : take.keys)
        for (const auto &bd : k.bodies)
            bodiesMove = bodiesMove || std::abs(bd.vx) + std::abs(bd.vy) + std::abs(bd.vz) > 0.1f;
    check(bodiesMove, "the pipes fly in the take");

    // ---- replayed in a fresh plugin: every keyframe as recorded, bit for bit
    const auto [compared, bad] = replayTake(samples, take);
    std::cout << "replay: " << compared << " keyframes compared, first differing " << bad << std::endl;
    check(compared == (int)take.keys.size() && bad == -1, "the replay flies exactly as the take");

    // ---- the negative control: the throw a block later - the bodies must differ
    for (size_t b = 0; b + 1 < take.blocks.size(); ++b)
    {
        auto &acts = take.blocks[b].acts;
        auto it = std::find_if(acts.begin(), acts.end(), [](const rysum::Take::Act &x) { return x.act == (int)rysum::OrganEngine::Act::Throw; });
        if (it != acts.end())
        {
            take.blocks[b + 1].acts.push_back(*it);
            acts.erase(it);
            break;
        }
    }
    const auto [compared2, bad2] = replayTake(samples, take);
    std::cout << "moved throw: " << compared2 << " keyframes compared, first differing " << bad2 << std::endl;
    check(bad2 >= 0, "a throw one block late is noticed");

    std::cout << (fails == 0 ? "ALL OK" : juce::String(fails) + " FAILED") << std::endl;
    return fails == 0 ? 0 : 1;
}
} // namespace

int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const int rc = run(parseArgs(commandLine(argc, argv)));
    std::cout.flush();
    return rc;
}
