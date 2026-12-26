#include "RecordFilm.h"
#include "Lang.h"
#include "PluginProcessor.h"
#include "RecordExport.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace rysum
{
namespace
{
int freeMegabytes()
{
#if JUCE_WINDOWS
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (GlobalMemoryStatusEx(&m))
        return (int)(m.ullAvailPhys >> 20);
#endif
    return 1 << 20;
}
int ownProcess()
{
#if JUCE_WINDOWS
    return (int)GetCurrentProcessId();
#else
    return (int)getpid();
#endif
}
} // namespace

struct RecordFilm::Job : private juce::Thread
{
    juce::File folder, out, tool, samples;
    juce::StringArray command;
    ConvertJob sound; // (first, when the recorded sound is wanted)
    std::atomic<float> progress{0.0f}, soundProgress{0.0f};
    std::atomic<bool> cancelled{false}, finished{false};
    std::atomic<double> beganMs{0.0}, beganAt{0.0};
    bool ok = false;
    juce::String error; // (read when finished)

    Job() : juce::Thread("Rysum Film") {}
    ~Job() override
    {
        cancelled = true;
        stopThread(-1);
        folder.deleteRecursively();
    }
    void go() { startThread(juce::Thread::Priority::low); }

  private:
    void run() override
    {
        work();
        finished = true;
    }
    void work()
    {
        juce::String note;
        if (sound.in != juce::File() && !convertSound(sound, soundProgress, cancelled, error, note))
            return;
        juce::ChildProcess child;
        if (cancelled.load())
            return;
        if (!child.start(command, juce::ChildProcess::wantStdOut))
        {
            error = tr("Das Filmprogramm startet nicht: ") + tool.getFullPathName();
            return;
        }
        // (killed when this one is cancelled: reading waits for its next word, so another watches)
        struct Watch : juce::Thread
        {
            juce::ChildProcess &c;
            std::atomic<bool> &stop;
            Watch(juce::ChildProcess &p, std::atomic<bool> &s) : juce::Thread("Rysum Film Ende"), c(p), stop(s) { startThread(); }
            ~Watch() override { stopThread(-1); }
            void run() override
            {
                while (!threadShouldExit())
                {
                    if (stop.load())
                    {
                        c.kill();
                        return;
                    }
                    wait(100);
                }
            }
        } watch(child, cancelled);
        std::string line;
        juce::String lastWords;
        char buf[1]; // (JUCE waits until the buffer is full: a larger one would hold the progress back)
        for (;;)
        {
            const int n = child.readProcessOutput(buf, (int)sizeof(buf));
            if (n <= 0)
                break;
            for (int i = 0; i < n; ++i)
            {
                if (buf[i] != '\n')
                {
                    if (buf[i] != '\r')
                        line += buf[i];
                    continue;
                }
                const auto said = juce::String::fromUTF8(line.data(), (int)line.size());
                if (said.startsWith("progress "))
                {
                    const float p = said.fromFirstOccurrenceOf(" ", false, false).getFloatValue();
                    if (p > 0.0f && beganMs.load() == 0.0)
                    {
                        beganAt = p;
                        beganMs = juce::Time::getMillisecondCounterHiRes();
                    }
                    progress = p;
                }
                else if (said.startsWith("error "))
                    error = said.substring(6);
                else if (said.trim().isNotEmpty())
                    lastWords = said.trim();
                line.clear();
            }
        }
        child.waitForProcessToFinish(5000);
        ok = !cancelled.load() && progress.load() >= 1.0f && out.existsAsFile();
        if (!ok && error.isEmpty())
            error = tr("Das Filmprogramm ist vorzeitig zu Ende gegangen.") + (lastWords.isNotEmpty() ? " (" + lastWords + ")" : juce::String());
    }
};

RecordFilm::RecordFilm(RysumProcessor &p) : proc(p) {}
RecordFilm::~RecordFilm() { stopTimer(); }

juce::File RecordFilm::tool()
{
    const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const juce::String name = "RysumVideo.exe";
    if (const auto env = juce::SystemStats::getEnvironmentVariable("RYSUM_VIDEO_EXE", {}); juce::File::isAbsolutePath(env) && juce::File(env).existsAsFile())
        return juce::File(env);
    // beside the program (the release), or in the build folder's other half
    if (const auto f = exe.getSiblingFile(name); f.existsAsFile())
        return f;
    auto up = exe.getParentDirectory();
    for (int i = 0; i < 6; ++i, up = up.getParentDirectory())
        if (const auto f = up.getChildFile("RysumVideo_artefacts/Release/" + name); f.existsAsFile())
            return f;
    return {};
}

bool RecordFilm::start(const Recording &r, const FilmSpec &spec, const juce::File &out, juce::String &error)
{
    if (busy())
    {
        error = tr("Es wird schon ein Film gemacht.");
        return false;
    }
    const auto exe = tool();
    if (exe == juce::File())
    {
        error = tr("Das Filmprogramm RysumVideo.exe fehlt: es geh\xc3\xb6rt neben Rysum.exe (in einem Host: den Film im Programm Rysum machen).");
        return false;
    }
    if (r.notes() == 0)
    {
        error = tr("Diese Aufnahme hat keine Noten: f\xc3\xbcr einen Film braucht es sie.");
        return false;
    }
    if (spec.sound == FilmSpec::recorded && r.samples <= 0)
    {
        error = tr("Diese Aufnahme hat keinen Ton: die Noten neu spielen lassen.");
        return false;
    }
    if (const int mb = freeMegabytes(); mb < 2500)
    {
        error = tr("Zu wenig freier Arbeitsspeicher f\xc3\xbcr einen Film: ") + juce::String(mb / 1000.0, 1) + tr(" GB, n\xc3\xb6tig sind 2,5. Andere Programme schlie\xc3\x9f" "en.");
        return false;
    }
    if (!out.getParentDirectory().createDirectory())
    {
        error = tr("In diesen Ordner l\xc3\xa4sst sich nichts schreiben: ") + out.getParentDirectory().getFullPathName();
        return false;
    }
    auto j = std::make_unique<Job>();
    j->tool = exe;
    j->out = out;
    j->folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("rysum-film-" + juce::String(ownProcess()), "", false);
    j->folder.createDirectory();
    juce::MemoryBlock state;
    if (!spec.then)
        proc.getStateInformation(state);
    else if (!r.stateFile().loadFileAsData(state))
    {
        error = tr("Zu dieser Aufnahme gibt es keine Einstellungen.");
        return false;
    }
    const auto stateFile = j->folder.getChildFile("zustand.bin");
    // (the notes as they are now: the recording may be changed or thrown away meanwhile)
    Recording copy = r;
    copy.folder = j->folder.getChildFile("aufnahme");
    copy.folder.createDirectory();
    if (!stateFile.replaceWithData(state.getData(), state.getSize()) || !copy.saveNotes() || !copy.saveMeta())
    {
        error = tr("In diesen Ordner l\xc3\xa4sst sich nichts schreiben: ") + j->folder.getFullPathName();
        return false;
    }
    const bool part = spec.part && r.partChosen();
    auto *o = new juce::DynamicObject();
    const juce::var v(o);
    o->setProperty("recording", copy.folder.getFullPathName());
    o->setProperty("state", stateFile.getFullPathName());
    o->setProperty("part", part);
    o->setProperty("controls", spec.then || proc.recorder.playControls);
    o->setProperty("output", spec.sound == FilmSpec::speakers ? "stereo" : "binaural");
    o->setProperty("camera", spec.camera);
    o->setProperty("look", spec.look);
    o->setProperty("room", spec.room);
    o->setProperty("size", juce::String(spec.width) + "x" + juce::String(spec.height));
    o->setProperty("fps", spec.fps);
    o->setProperty("title", spec.title);
    o->setProperty("samples", proc.getSamplesFolder().getFullPathName());
    o->setProperty("parent", ownProcess());
    o->setProperty("out", out.getFullPathName());
    if (spec.sound == FilmSpec::recorded)
    {
        auto &c = j->sound;
        c.in = r.audioFile();
        c.out = j->folder.getChildFile("ton.wav");
        c.format = r.format;
        c.speakers = r.speakers;
        c.spec.kind = ExportSpec::wav;
        c.spec.bits = 32;
        c.spec.rate = 48000.0;
        if (part)
        {
            c.from = r.from;
            c.to = r.end();
            c.fadeIn = r.from > 0;
            c.fadeOut = r.end() < r.samples;
        }
        c.twoChannels = true;
        o->setProperty("wav", c.out.getFullPathName());
    }
    const auto jobFile = j->folder.getChildFile("film.json");
    if (!jobFile.replaceWithText(juce::JSON::toString(v)))
    {
        error = tr("In diesen Ordner l\xc3\xa4sst sich nichts schreiben: ") + j->folder.getFullPathName();
        return false;
    }
    j->command = {exe.getFullPathName(), "--film", jobFile.getFullPathName()};
    last = juce::File();
    job = std::move(j);
    job->go();
    startTimer(100);
    return true;
}

void RecordFilm::cancel()
{
    if (job == nullptr)
        return;
    stopTimer();
    job.reset(); // (ends the other program, clears up)
    if (done)
        done(false, tr("Film abgebrochen."));
}

float RecordFilm::progress() const { return job != nullptr ? job->progress.load() : 0.0f; }

double RecordFilm::secondsLeft() const
{
    if (job == nullptr || job->beganMs.load() <= 0.0)
        return -1.0;
    const double s = 0.001 * (juce::Time::getMillisecondCounterHiRes() - job->beganMs.load()), p = job->progress.load(), p0 = job->beganAt.load();
    return s < 5.0 || p - p0 < 0.004 ? -1.0 : s * (1.0 - p) / (p - p0);
}

void RecordFilm::timerCallback()
{
    if (job == nullptr)
        return stopTimer();
    if (!job->finished.load())
        return;
    stopTimer();
    const bool ok = job->ok;
    const auto message = ok ? tr("Film fertig: ") + job->out.getFullPathName() : job->error;
    if (ok)
        last = job->out;
    job.reset();
    if (done)
        done(ok, message);
}
} // namespace rysum
