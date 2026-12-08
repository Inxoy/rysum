// RysumVideo: short films of the plugin, rendered offline and frame by frame (no screen capture). The sound
// goes through the whole plugin as in a host, the pictures are the 3D Saal (and the plugin's pages) drawn off
// screen in step with it: every frame lasts exactly 48000 / fps samples. The frames are piped into ffmpeg
// (H.264); the sound is written beside them as a WAV - scripts/make-video.ps1 puts them together.
//
//   RysumVideo --samples <folder> --out <folder> [options]
//     --midi <file.mid>        the piece (a standard MIDI file); without it a few bars to show the room
//     --besetzung <file.json>  which track plays which stops (see plugin/README.md, "Filme")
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
//     --caption <text>         a line of text near the bottom (default none)
//     --name <base>            the files' names (default the MIDI file's)
//     --ffmpeg <exe>           default "ffmpeg" (on the PATH)
//     --crf <n>                H.264 quality (default 18; at most 16 Mbit/s, as the apps take it)
//     --save-patch <name>      also save the patch as the film plays it (stops, Kanalregister) in the patch folder
//     --peak <dB>              the loudest moment of the sound (default -1 dBFS; 0 = as played)
//   RYSUM_VIDEO_HASH=1 prints a hash of every frame as drawn (before the encoder): two takes must agree.
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "RoomModels.h"
#include "RoomSim.h"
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
    juce::String label;
};

struct Besetzung
{
    juce::String title, patch, room;
    double tempo = 1.0;
    bool fold = true;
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
                    if (b.fold)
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
            else if (m.isSustainPedalOn() || m.isSustainPedalOff())
                out.push_back({t, juce::MidiMessage::controllerEvent(ch, 64, m.getControllerValue())});
        }
    }
    for (size_t v = 0; v < played.size(); ++v)
        std::cout << "  voice " << v + 1 << (b.voices.empty() ? juce::String() : " (" + b.voices[v].label + ")") << ": "
                  << played[v] << " notes, " << folded[v] << " moved by octaves into the organ's compass, "
                  << dropped[v] << " without a key" << std::endl;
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

void writeWav(const juce::File &f, const juce::AudioBuffer<float> &buf, int len)
{
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os(f.createOutputStream());
    if (auto w = wav.createWriterFor(os, juce::AudioFormatWriterOptions().withSampleRate(48000.0).withNumChannels(2).withBitsPerSample(24)))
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

int run(const Args &args)
{
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    if (!args.has("samples") || !args.has("out"))
    {
        std::cout << "usage: RysumVideo --samples <folder> --out <folder> [--midi f.mid] [--besetzung f.json] [--list]\n"
                     "       [--patch name] [--room name] [--camera front|orbit|nave|dolly|rise|still]\n"
                     "       [--view saal|page:<name>|split:<name>] [--formats vertical,square,landscape]\n"
                     "       [--seconds s] [--start s] [--tail s] [--tempo f] [--fps n] [--output binaural|stereo]\n"
                     "       [--ears camera|fixed] [--caption text] [--name base] [--ffmpeg exe] [--crf n]"
                  << std::endl;
        return 2;
    }
    // the piece and its Besetzung
    Besetzung bes;
    if (args.has("besetzung"))
    {
        juce::String err;
        if (!readBesetzung(cwd.getChildFile(args.get("besetzung")), bes, err))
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
    if (args.has("midi"))
    {
        piece = loadPiece(midiFile, bes, args.has("list"), pieceEnd);
        if (args.has("list"))
            return 0;
        if (piece.empty())
            return 2;
    }
    else
        piece = demoPiece(pieceEnd);

    const int fps = juce::jlimit(1, 120, (int)args.num("fps", 30));
    if (48000 % fps != 0)
    {
        std::cout << "48000 must divide by the frame rate (24, 25, 30, 48, 50, 60 ...)" << std::endl;
        return 2;
    }
    const int spf = 48000 / fps;
    const double start = juce::jmax(0.0, args.num("start", 0.0));
    const double tail = juce::jmax(0.0, args.num("tail", 4.0));
    const double seconds = args.has("seconds") ? juce::jmax(1.0, args.num("seconds", 10.0))
                                               : juce::jmin(90.0, juce::jmax(2.0, pieceEnd - start + tail));
    const bool cut = start + seconds < pieceEnd + tail - 0.01;
    const int frames = (int)std::ceil(seconds * fps);
    const int total = frames * spf;
    const auto outDir = cwd.getChildFile(args.get("out"));
    outDir.createDirectory();
    const juce::String base = args.get("name", midiFile.existsAsFile() ? midiFile.getFileNameWithoutExtension() : "rysum");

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
    pump(400); // (the first timer ticks: factory patches written, defaults loaded)
    juce::AudioProcessor::BusesLayout lay;
    lay.inputBuses.add(juce::AudioChannelSet::stereo());
    lay.inputBuses.add(juce::AudioChannelSet::stereo());
    lay.outputBuses.add(juce::AudioChannelSet::stereo());
    proc->setBusesLayout(lay);
    proc->setNonRealtime(true);
    constexpr int kBlock = 800;
    proc->setRateAndBufferSizeDetails(48000.0, kBlock);
    proc->prepareToPlay(48000.0, kBlock);
    auto setReal = [&](const juce::String &id, float v)
    {
        if (auto *q = proc->apvts.getParameter(id))
            q->setValueNotifyingHost(q->convertTo0to1(v));
    };
    const juce::String patchName = args.get("patch", bes.patch);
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
    for (auto n : fmts)
    {
        Film f;
        f.fmt = formatFor(n.trim());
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
    const juce::String roomName = args.get("room", bes.room);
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
        std::cout << "room: " << juce::String::fromUTF8(rooms[(size_t)idx].name) << std::endl;
    }
    // settle: the room's tails and the headphone decoder built and taken over by the audio thread
    juce::AudioBuffer<float> buf(juce::jmax(proc->getTotalNumInputChannels(), proc->getTotalNumOutputChannels()), kBlock);
    juce::MidiBuffer none;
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
    // the stage: the room and the pipes (from a first frame)
    Stage stage;
    rysum::ui::WalkView *first = nullptr;
    for (auto &f : films)
        if (f.walk != nullptr && first == nullptr)
            first = f.walk.get();
    const juce::String camera = args.get("camera", "orbit");
    if (first != nullptr)
    {
        first->createComponentSnapshot(first->getLocalBounds(), true, 1.0f);
        const auto r = first->filmRoom();
        stage.W = r.W();
        stage.L = r.L();
        stage.H = r.H();
        const auto hp = rysum::listenerPos(r);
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
    const juce::String caption = args.get("caption");
    const double fadeIn = 0.4, fadeOut = cut ? 1.5 : 0.6;
    const bool hashFrames = std::getenv("RYSUM_VIDEO_HASH") != nullptr;
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    for (int fr = 0; fr < frames; ++fr)
    {
        const double tFilm = (double)fr / fps;
        const float u = (float)(tFilm / juce::jmax(0.001, seconds));
        const auto shot = cameraAt(camera, stage, u);
        for (auto &f : films)
        {
            juce::Graphics g(f.frame);
            g.fillAll(juce::Colour(0xff0c0c0e));
            if (f.walk != nullptr)
            {
                f.walk->setFilmClock(tFilm * 1000.0);
                f.walk->setFilmCamera(shot.x, shot.y, shot.z, shot.yaw, shot.pitch, f.fmt.fov);
                if (earsFixed)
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
            if (caption.isNotEmpty())
            {
                // (above the bottom quarter: the apps lay their own buttons and text over the lowest part)
                const float fs = (float)f.fmt.w * 0.042f;
                auto band = juce::Rectangle<float>(0.0f, (float)f.fmt.h * (f.fmt.h > f.fmt.w ? 0.70f : 0.80f), (float)f.fmt.w, fs * 2.2f);
                g.setColour(juce::Colours::black.withAlpha(0.45f));
                g.fillRect(band);
                g.setColour(juce::Colours::white.withAlpha(0.92f));
                g.setFont(juce::FontOptions(fs));
                g.drawFittedText(caption, band.reduced(fs, 0.0f).toNearestInt(), juce::Justification::centred, 2);
            }
            const double fade = juce::jmin(1.0, tFilm / fadeIn, (seconds - tFilm) / fadeOut);
            if (fade < 1.0)
                g.fillAll(juce::Colours::black.withAlpha((float)(1.0 - juce::jmax(0.0, fade))));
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
        // its sound, in blocks; the notes at their samples
        const int s0 = fr * spf;
        for (int off = 0; off < spf; off += kBlock)
        {
            const int n = juce::jmin(kBlock, spf - off);
            const double tEnd = start + (double)(s0 + off + n) / 48000.0;
            juce::MidiBuffer mb;
            while (next < piece.size() && piece[next].t < tEnd)
            {
                const int at = juce::jlimit(0, n - 1, (int)std::floor((piece[next].t - start) * 48000.0) - (s0 + off));
                mb.addEvent(piece[next].m, at);
                ++next;
            }
            juce::AudioBuffer<float> blk(buf.getArrayOfWritePointers(), buf.getNumChannels(), n);
            blk.clear();
            proc->processBlock(blk, mb);
            for (int c = 0; c < 2; ++c)
                audio.copyFrom(c, s0 + off, blk, c, 0, n);
        }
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
    for (int off = total; off < total + latency; off += kBlock)
    {
        const int n = juce::jmin(kBlock, total + latency - off);
        juce::AudioBuffer<float> blk(buf.getArrayOfWritePointers(), buf.getNumChannels(), n);
        blk.clear();
        proc->processBlock(blk, none);
        for (int c = 0; c < 2; ++c)
            audio.copyFrom(c, off, blk, c, 0, n);
    }
    if (latency > 0)
        for (int c = 0; c < 2; ++c)
            std::memmove(audio.getWritePointer(c), audio.getReadPointer(c) + latency, sizeof(float) * (size_t)total);
    // the sound: faded in and out like the picture; its loudness reported
    for (int c = 0; c < 2; ++c)
    {
        audio.applyGainRamp(c, 0, juce::jmin(total, (int)(0.05 * 48000)), 0.0f, 1.0f);
        const int fo = juce::jmin(total, (int)(fadeOut * 48000));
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
    writeWav(wavFile, audio, total);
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
} // namespace

int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const int rc = run(parseArgs(commandLine(argc, argv)));
    std::cout.flush();
    return rc;
}
