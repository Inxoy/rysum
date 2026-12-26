    // (part of UiSnapshot.cpp's class: the page "Aufnahme", its recorder and the exports)

    /** RYSUM_ONLY_REC: a performance played into the organ is recorded, read back, played again, edited, exported and
        compared; then what can go wrong; then the page's pictures (RYSUM_LANG=de: in German) */
    void testRecorder()
    {
        using namespace rysum;
        int failed = 0;
        auto say = [&](const juce::String &what, bool ok)
        {
            std::cout << (ok ? "ok   " : "FAIL ") << what << std::endl;
            failed += ok ? 0 : 1;
        };
        constexpr int bs = 512;
        constexpr double sr = 48000.0;
        auto &P = *proc;
        auto &R = P.recorder;
        const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                              .getChildFile("rysum-rec-test-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt()));
        const auto folder = root.getChildFile("Aufnahmen"), files = root.getChildFile("Export");
        files.createDirectory();
        setRecordingFolder(folder);
        auto spin = [](int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); };
        auto setReal = [&](const juce::String &id, float v)
        {
            if (auto *q = P.apvts.getParameter(id))
                q->setValueNotifyingHost(q->convertTo0to1(v));
        };
        auto stops = [&](std::initializer_list<int> on)
        {
            for (int k = 0; k < kNumStops; ++k)
                setReal(RysumProcessor::stopParamId(k), std::find(on.begin(), on.end(), k) != on.end() ? 1.0f : 0.0f);
        };
        juce::AudioBuffer<float> buf;
        auto prepare = [&](int channels, double rate = 48000.0)
        {
            auto lay = P.getBusesLayout();
            lay.outputBuses.getReference(0) = channels == 2 ? juce::AudioChannelSet::stereo()
                                                            : juce::AudioChannelSet::ambisonic((int)std::lround(std::sqrt((double)channels)) - 1);
            const bool ok = P.setBusesLayout(lay);
            P.setRateAndBufferSizeDetails(rate, bs);
            P.prepareToPlay(rate, bs);
            buf.setSize(juce::jmax(P.getTotalNumInputChannels(), P.getTotalNumOutputChannels()), bs);
            return ok;
        };
        // the blocks an audio device would ask for, one after the other; what comes out is kept
        std::vector<std::vector<float>> heard(2);
        int64_t clock = 0;
        bool keep = false;
        auto pump = [&](int blocks, const std::vector<RecEvent> &ev = {}, int64_t evStart = 0, float input = 0.0f)
        {
            juce::ignoreUnused(input);
            for (int b = 0; b < blocks; ++b)
            {
                juce::MidiBuffer m;
                for (const auto &e : ev)
                    if (const auto t = evStart + e.t - clock; t >= 0 && t < bs)
                        m.addEvent(e.m, (int)t);
                buf.clear();
                P.processBlock(buf, m);
                if (keep)
                    for (int c = 0; c < 2; ++c)
                        heard[(size_t)c].insert(heard[(size_t)c].end(), buf.getReadPointer(c), buf.getReadPointer(c) + bs);
                clock += bs;
                if (b % 24 == 0)
                    spin(1);
            }
        };
        auto blocksOf = [&](double seconds) { return (int)std::ceil(seconds * sr / bs); };
        auto readAll = [](const juce::File &f, double *rate = nullptr, int *bits = nullptr)
        {
            juce::AudioBuffer<float> b;
            std::unique_ptr<juce::AudioFormatReader> r(openWav(f));
            if (r == nullptr)
                return b;
            if (rate != nullptr)
                *rate = r->sampleRate;
            if (bits != nullptr)
                *bits = r->usesFloatingPointData ? -(int)r->bitsPerSample : (int)r->bitsPerSample;
            b.setSize((int)r->numChannels, (int)r->lengthInSamples);
            r->read(b.getArrayOfWritePointers(), b.getNumChannels(), 0, b.getNumSamples());
            return b;
        };
        auto dB = [](float g) { return juce::Decibels::gainToDecibels(g, -200.0f); };
        // level curve in steps of 20 ms, and how alike two are (1: the same)
        auto curve = [](const juce::AudioBuffer<float> &b, double rate)
        {
            std::vector<float> c;
            const int step = (int)(0.02 * rate);
            for (int at = 0; at + step <= b.getNumSamples(); at += step)
                c.push_back(b.getRMSLevel(0, at, step) + (b.getNumChannels() > 1 ? b.getRMSLevel(1, at, step) : 0.0f));
            return c;
        };
        auto alike = [](const std::vector<float> &a, const std::vector<float> &b)
        {
            const size_t n = juce::jmin(a.size(), b.size());
            double ma = 0, mb = 0, ab = 0, aa = 0, bb = 0;
            for (size_t i = 0; i < n; ++i) { ma += a[i]; mb += b[i]; }
            ma /= (double)n; mb /= (double)n;
            for (size_t i = 0; i < n; ++i)
            {
                ab += (a[i] - ma) * (b[i] - mb);
                aa += (a[i] - ma) * (a[i] - ma);
                bb += (b[i] - mb) * (b[i] - mb);
            }
            return ab / std::sqrt(aa * bb + 1.0e-30);
        };
        auto same = [](const std::vector<RecEvent> &a, const std::vector<RecEvent> &b, int64_t tolerance = 0)
        {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
                if (std::abs(a[i].t - b[i].t) > tolerance || a[i].m.getRawDataSize() != b[i].m.getRawDataSize() ||
                    std::memcmp(a[i].m.getRawData(), b[i].m.getRawData(), (size_t)a[i].m.getRawDataSize()) != 0)
                    return false;
            return true;
        };

        auto notesOf = [](const std::vector<RecEvent> &ev)
        {
            std::vector<RecEvent> n;
            for (const auto &e : ev)
                if (e.m.isNoteOnOrOff())
                    n.push_back(e);
            return n;
        };

        // ---- the instrument: two stops, no motion, a short piece with bends, pedal and MPE channels
        P.setNonRealtime(true);
        prepare(2);
        setReal("tempo", 96.0f);
        stops({0, 1});
        pump(blocksOf(2.0));
        spin(1200);
        pump(blocksOf(1.0));
        std::vector<RecEvent> piece;
        auto on = [&](double beat, double len, int ch, int note, int vel)
        {
            const double q = 60.0 / 96.0 * sr;
            piece.push_back({(int64_t)(beat * q) + 37 * (note % 5), juce::MidiMessage::noteOn(ch, note, (juce::uint8)vel)});
            piece.push_back({(int64_t)((beat + len) * q) + 11 * (note % 7), juce::MidiMessage::noteOff(ch, note, (juce::uint8)30)});
        };
        static constexpr int upper[]{67, 69, 71, 72, 74, 72, 71, 69, 67, 71, 74, 79, 78, 74, 71, 67}, lower[]{43, 48, 50, 43};
        for (int i = 0; i < 16; ++i)
            on(0.5 * i, 0.45, 1, upper[i], 60 + 4 * i);
        for (int i = 0; i < 4; ++i)
        {
            on(2.0 * i, 1.9, 1, lower[i], 90);
            on(2.0 * i + 1.0, 0.9, 1, lower[i] + 12, 70);
        }
        on(8.0, 2.0, 2, 62, 100);
        on(8.0, 2.0, 3, 67, 100);
        for (int i = 0; i < 12; ++i)
            piece.push_back({(int64_t)((8.2 + 0.1 * i) * 30000.0), juce::MidiMessage::pitchWheel(2, 8192 + 150 * i)});
        piece.push_back({(int64_t)(8.1 * 30000.0), juce::MidiMessage::channelPressureChange(3, 77)});
        piece.push_back({(int64_t)(8.3 * 30000.0), juce::MidiMessage::controllerEvent(3, 74, 99)});
        piece.push_back({(int64_t)(9.9 * 30000.0), juce::MidiMessage::pitchWheel(2, 8192)});
        piece.push_back({(int64_t)(4.0 * 30000.0), juce::MidiMessage::controllerEvent(1, 64, 127)});
        piece.push_back({(int64_t)(4.4 * 30000.0), juce::MidiMessage::controllerEvent(1, 64, 0)});
        std::stable_sort(piece.begin(), piece.end(), [](const auto &a, const auto &b) { return a.t < b.t; });
        const int pieceNotes = 16 + 8 + 2;

        // ---- recorded
        juce::String err;
        pump(4);
        say("record: begins " + err, R.record(false, err));
        heard = {{}, {}};
        keep = true;
        const auto start = clock;
        pump(blocksOf(7.4), piece, start);
        const auto live = R.recordedSeconds();
        R.stop();
        keep = false;
        auto rec1 = R.current();
        if (rec1 == nullptr)
            return say("record: a recording is there (" + R.message + ")", false);
        const auto sound1 = readAll(rec1->audioFile());
        {
            // sample by sample what went out, and the notes where they were played: so both are the same moment
            float worst = 0.0f;
            const int n = juce::jmin(sound1.getNumSamples(), (int)heard[0].size());
            for (int c = 0; c < juce::jmin(2, sound1.getNumChannels()); ++c)
                for (int i = 0; i < n; ++i)
                    worst = juce::jmax(worst, std::abs(sound1.getSample(c, i) - heard[(size_t)c][(size_t)i]));
            say("record: the sound file is what was heard, " + juce::String(sound1.getNumSamples()) + " of " + juce::String((int)heard[0].size()) +
                    " samples, largest difference " + juce::String(worst, 9) + ", peak " + juce::String(dB(sound1.getMagnitude(0, n)), 1) + " dB, " +
                    juce::String(live, 2) + " s shown",
                n > 0 && sound1.getNumSamples() == (int)heard[0].size() && worst == 0.0f && sound1.getNumChannels() == 2 && sound1.getMagnitude(0, n) > 0.003f);
            say("record: the notes with their times (" + juce::String((int)rec1->tracks[0].ev.size()) + " of " + juce::String((int)piece.size()) +
                    " messages, velocities, bends, pressure, slide, pedal)",
                rec1->tracks.size() == 1 && same(rec1->tracks[0].ev, piece) && rec1->notes() == pieceNotes);
            Recording again;
            const bool read = Recording::load(rec1->folder, again);
            say("record: read back from its folder: the same", read && again.samples == rec1->samples && again.rate == sr && again.bpm == rec1->bpm &&
                                                                   again.tracks.size() == 1 && same(again.tracks[0].ev, piece) && !again.rescued);
            say("record: at the tempo of now, " + juce::String(rec1->bpm, 2), std::abs(rec1->bpm - 96.0) < 0.01);
        }

        // ---- played again through the organ
        auto anyKey = [&]
        {
            int k = 0;
            for (int ch = 1; ch <= 16; ++ch)
                for (int n = 0; n < 128; ++n)
                    k += P.keyboardState.isNoteOn(ch, n) ? 1 : 0;
            return k;
        };
        auto replay = [&](double seconds)
        {
            pump(blocksOf(3.0)); // (the last one fades)
            heard = {{}, {}};
            R.seek(0);
            if (!R.play(err))
                say("play: " + err, false);
            keep = true;
            pump(blocksOf(seconds));
            keep = false;
            juce::AudioBuffer<float> b(2, (int)heard[0].size());
            for (int c = 0; c < 2; ++c)
                b.copyFrom(c, 0, heard[(size_t)c].data(), b.getNumSamples());
            return b;
        };
        const auto c1 = curve(sound1, sr);
        {
            const auto b = replay(7.4);
            const auto c = curve(b, sr);
            const double match = alike(c1, c);
            // moved by one step it fits less well: it is in time
            const double early = alike(std::vector<float>(c1.begin() + 2, c1.end()), c), late = alike(c1, std::vector<float>(c.begin() + 2, c.end()));
            say("play: the notes give the piece again (level curve " + juce::String(match, 4) + " alike, 40 ms off " + juce::String(early, 4) + " / " +
                    juce::String(late, 4) + "), level " + juce::String(dB(b.getRMSLevel(0, 0, b.getNumSamples())), 1) + " against " +
                    juce::String(dB(sound1.getRMSLevel(0, 0, sound1.getNumSamples())), 1) + " dB",
                match > 0.97 && match > early && match > late);
            spin(80);
            say("play: at its end it stops by itself, no key stays down", !R.busy() && anyKey() == 0 && R.position() == 0);
        }
        {
            stops({3});
            pump(blocksOf(0.5));
            const auto b = replay(7.4);
            const auto c = curve(b, sr);
            const float apart = std::abs(dB(b.getRMSLevel(0, 0, b.getNumSamples())) - dB(sound1.getRMSLevel(0, 0, sound1.getNumSamples())));
            say("play: with another stop it sounds different (" + juce::String(apart, 1) + " dB apart, curve " + juce::String(alike(c1, c), 3) +
                    "), and it does sound",
                b.getMagnitude(0, b.getNumSamples()) > 0.001f && (apart > 0.5f || alike(c1, c) < 0.97));
            say("play: the settings of then come back", R.restoreState(err) && P.apvts.getRawParameterValue(RysumProcessor::stopParamId(0))->load() > 0.5f &&
                                                            P.apvts.getRawParameterValue(RysumProcessor::stopParamId(3))->load() < 0.5f);
            stops({0, 1});
        }
        {
            R.seek((int64_t)(1.0 * sr));
            R.play(err);
            pump(blocksOf(0.3));
            const int down = anyKey();
            R.stop();
            pump(2);
            say("play: from the middle, the held notes sound (" + juce::String(down) + "); stopped there, nothing hangs", down >= 2 && anyKey() == 0);
        }
        {
            R.setPart((int64_t)(0.5 * sr), (int64_t)(1.5 * sr));
            R.loop = true;
            R.seek(R.current()->from);
            R.play(err);
            int struck = 0, before = 0;
            bool inside = true;
            for (int i = 0; i < blocksOf(3.6); ++i)
            {
                pump(1);
                const int k = anyKey();
                struck += k > before ? 1 : 0;
                before = k;
                inside = inside && R.position() >= R.current()->from - bs && R.position() <= R.current()->to + bs;
            }
            const bool going = R.busy();
            R.stop();
            pump(2);
            R.loop = false;
            say("play: a part in a loop goes round and stays inside (" + juce::String(struck) + " times keys went down in 3.6 s)",
                going && inside && struck >= 6 && anyKey() == 0);
        }
        {
            // the recorded sound itself: with the organ silent, exactly the file
            R.setPart(0, 0);
            pump(blocksOf(4.0));
            P.setRateAndBufferSizeDetails(sr, bs);
                heard = {{}, {}};
            pump(1);
            const auto quiet = buf.getMagnitude(0, bs);
            R.playSound = true;
            const auto b = replay(5.0);
            R.stop();
            R.playSound = false;
            float worst = 0.0f;
            for (int i = 64; i < b.getNumSamples(); ++i)
                worst = juce::jmax(worst, std::abs(b.getSample(0, i) - sound1.getSample(0, i)));
            say("play: the recorded sound, " + juce::String(dB(worst), 1) + " dB off the file (the organ itself at " + juce::String(dB(quiet), 1) + " dB)",
                worst <= quiet * 4.0f + 1.0e-4f);
        }

        // ---- counting in, the first key, notes held when it begins
        {
            R.startMode = Recorder::Start::bar1;
            R.beatsPerBar = 3;
            R.record(false, err);
            const bool counting = R.state() == Recorder::State::counting;
            const auto bar = (int64_t)std::llround(3 * 60.0 / 96.0 * sr);
            const auto s0 = clock;
            std::vector<RecEvent> ev{{bar - 5000, juce::MidiMessage::noteOn(1, 60, (juce::uint8)80)}, // (a little early: held into it)
                                     {bar + 1234, juce::MidiMessage::noteOn(1, 64, (juce::uint8)81)},
                                     {bar + 20000, juce::MidiMessage::noteOff(1, 60)},
                                     {bar + 20001, juce::MidiMessage::noteOff(1, 64)}};
            float click = 0.0f;
            pump(1, ev, s0);
            click = buf.getMagnitude(0, bs);
            pump((int)((bar + 48000) / bs), ev, s0);
            R.stop();
            const auto r = R.current();
            const auto &t = r->tracks[0].ev;
            const auto at = [&](int k, bool down)
            {
                for (const auto &e : t)
                    if (e.m.getNoteNumber() == k && e.m.isNoteOnOrOff() && e.m.isNoteOn() == down)
                        return e.t;
                return (int64_t)-1;
            };
            const auto snd = readAll(r->audioFile());
            const auto full = clock - s0 - bar;
            say("count-in: one bar with a click (" + juce::String(dB(click), 1) + " dB), then the recording: a key just before the one begins with it (" +
                    juce::String(at(60, true)) + "), the next at " + juce::String(at(64, true)) + ", " + juce::String(snd.getNumSamples()) + " of " +
                    juce::String(full) + " samples",
                counting && click > 0.02f && at(60, true) == 0 && at(64, true) == 1234 && at(60, false) == 20000 && snd.getNumSamples() == (int)full &&
                    r->beatsPerBar == 3);
            R.beatsPerBar = 4;
            R.startMode = Recorder::Start::firstKey;
            R.record(false, err);
            pump(20);
            const bool didWait = R.state() == Recorder::State::waiting;
            const auto s1 = clock;
            pump(60, {{300, juce::MidiMessage::noteOn(1, 60, (juce::uint8)80)}, {9000, juce::MidiMessage::noteOff(1, 60)}}, s1);
            R.stop();
            const auto q = R.current();
            const auto k = notesOf(q->tracks[0].ev);
            say("first key: waits, then begins with the block of the key (its note at " + juce::String(k.empty() ? -1 : (int)k[0].t) +
                    ", " + juce::String(q->samples) + " samples)",
                didWait && q != r && k.size() == 2 && k[0].t == 300 && k[1].t == 9000 && q->samples == 60 * bs);
            R.startMode = Recorder::Start::now;
            // stopped while a note is held
            R.record(false, err);
            pump(40, {{100, juce::MidiMessage::noteOn(1, 60, (juce::uint8)80)}}, clock);
            R.stop();
            const auto h = R.current();
            pump(2, {{0, juce::MidiMessage::noteOff(1, 60)}}, clock);
            say("a key held when it ends is let go at the end", notesOf(h->tracks[0].ev).size() == 2 && h->tracks[0].ev.back().m.isNoteOff() &&
                                                                    std::abs(h->tracks[0].ev.back().t - h->samples) <= 1);
            R.metronome = true;
            pump(blocksOf(4.0));
            R.record(false, err);
            pump(1);
            const float clickOut = buf.getMagnitude(0, bs);
            pump(90);
            R.stop();
            R.metronome = false;
            const auto m = readAll(R.current()->audioFile());
            say("metronome: heard (" + juce::String(dB(clickOut), 1) + " dB), not recorded (" + juce::String(dB(m.getMagnitude(0, m.getNumSamples())), 1) + " dB)",
                clickOut > 0.02f && m.getMagnitude(0, m.getNumSamples()) < 0.1f * clickOut);
        }

        // ---- played along to
        std::shared_ptr<Recording> over;
        {
            R.select(rec1);
            pump(blocksOf(2.0));
            const bool began = R.record(true, err);
            const auto s0 = clock;
            const std::vector<RecEvent> ev{{30000, juce::MidiMessage::noteOn(5, 86, (juce::uint8)99)}, {90000, juce::MidiMessage::noteOff(5, 86)}};
            pump(blocksOf(7.6), ev, s0);
            const bool goesOn = R.isRecording(); // (past the end of the old one: one plays on)
            R.stop();
            over = R.current();
            const auto snd = readAll(over->audioFile());
            const auto added = notesOf(over->tracks.back().ev);
            say("overdub: a new recording \"" + over->name() + "\" with two tracks, the old one as it was; the new track has only what was played now; "
                    "both sound (curve against the first " + juce::String(alike(c1, curve(snd, sr)), 3) + ")",
                began && goesOn && over != rec1 && over->tracks.size() == 2 && same(over->tracks[0].ev, piece) && added.size() == 2 &&
                    added[0].t == 30000 && added[1].t == 90000 && rec1->tracks.size() == 1 && alike(c1, curve(snd, sr)) > 0.8);
            R.setTrackOn(0, false);
            const bool off = notesOf(mergedEvents(*over)).size() == 2;
            R.undo();
            R.removeTrack(1);
            const bool gone = over->tracks.size() == 1;
            R.undo();
            Recording again;
            Recording::load(over->folder, again);
            say("tracks: off, on again, deleted and back - and so it is on the disk", off && gone && again.tracks.size() == 2 && again.tracks[0].on &&
                                                                                          same(again.tracks[1].ev, over->tracks[1].ev));
        }

        // ---- the way through the audio device taken off
        {
            say("no audio device of its own here: nothing is shifted", R.overdubMs < 0.0 && R.overdubDelay() == 0.0);
            R.select(rec1);
            pump(blocksOf(2.0));
            R.overdubMs = 50.0;
            const int64_t d = std::llround(0.05 * sr);
            R.record(true, err);
            const auto s0 = clock;
            const std::vector<RecEvent> ev{{500, juce::MidiMessage::noteOn(5, 84, (juce::uint8)99)}, {20000, juce::MidiMessage::noteOff(5, 84)},
                                           {30000, juce::MidiMessage::noteOn(5, 86, (juce::uint8)99)}, {90000, juce::MidiMessage::noteOff(5, 86)}};
            pump(blocksOf(3.0), ev, s0);
            R.stop();
            const auto late = R.current();
            const auto n = notesOf(late->tracks.back().ev);
            juce::MemoryBlock st;
            proc->getStateInformation(st);
            R.overdubMs = -1.0;
            proc->setStateInformation(st.getData(), (int)st.getSize());
            const bool kept = R.overdubMs == 50.0;
            R.overdubMs = -1.0;
            say("overdub with 50 ms taken off: the new notes lie " + juce::String(n.size() == 4 ? (double)(30000 - n[2].t) / sr * 1000.0 : -1.0, 1) +
                    " ms earlier, none before the start, the old track where it was; kept in the project: " + juce::String((int)kept),
                n.size() == 4 && n[0].t == 0 && n[1].t == 20000 - d && n[2].t == 30000 - d && n[3].t == 90000 - d && same(late->tracks[0].ev, piece) && kept);
            R.select(rec1);
            pump(blocksOf(1.0));
        }

        // ---- a film of it (RYSUM_VIDEO_EXE: the program that draws; a small picture)
        {
            FilmSpec s;
            s.width = 320;
            s.height = 180;
            auto &F = P.film;
            juce::String said;
            bool ended = false, ok = false;
            F.done = [&](bool o, const juce::String &m) { ended = true; ok = o; said = m; };
            auto make = [&](const juce::File &f, double cancelAt)
            {
                ended = ok = false;
                juce::String e;
                if (!F.start(*rec1, s, f, e))
                {
                    said = e;
                    return -1.0;
                }
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                float before = 0.0f;
                bool rises = true;
                while (!ended && juce::Time::getMillisecondCounterHiRes() - t0 < 500000.0)
                {
                    spin(50);
                    rises = rises && (ended || F.progress() >= before);
                    before = ended ? 1.0f : F.progress();
                    if (cancelAt >= 0.0 && before > cancelAt)
                        F.cancel();
                }
                return rises ? 0.001 * (juce::Time::getMillisecondCounterHiRes() - t0) : -2.0;
            };
            const auto temps = []
            { return juce::File::getSpecialLocation(juce::File::tempDirectory).getNumberOfChildFiles(juce::File::findDirectories, "rysum-film-*"); };
            const int left = temps();
            const auto f1 = files.getChildFile(juce::String::fromUTF8("Film \xc3\xbc" "ber alles.mp4"));
            if (RecordFilm::tool() == juce::File())
                say("film: without its program it says so", make(f1, -1.0) == -1.0 && said.isNotEmpty() && !F.busy());
            else
            {
                const int from = (int)rec1->from, to = (int)rec1->to;
                rec1->from = (int64_t)(1.0 * sr);
                rec1->to = (int64_t)(4.0 * sr);
                s.title = juce::String::fromUTF8("Pr\xc3\xbc" "fung");
                const double t = make(f1, -1.0);
                say("film: made in " + juce::String(t, 1) + " s, " + juce::String(f1.getSize() / 1000) + " kB: " + said, t > 0.0 && ok && f1.getSize() > 20000);
                s.sound = FilmSpec::recorded;
                s.look = "field";
                s.camera = "ruhig";
                const auto f2 = files.getChildFile("Film 2.mp4");
                const double t2 = make(f2, -1.0);
                say("film: with the recorded sound, as the Klangfeld, in " + juce::String(t2, 1) + " s: " + said, t2 > 0.0 && ok && f2.getSize() > 10000);
                const auto f3 = files.getChildFile("Film 3.mp4");
                make(f3, 0.1);
                say("film: called off, nothing left behind: " + said, ended && !ok && !f3.exists() && !F.busy());
                rec1->from = from;
                rec1->to = to;
                if (const auto keep = juce::SystemStats::getEnvironmentVariable("RYSUM_KEEP_FILMS", {}); keep.isNotEmpty())
                {
                    f1.copyFileTo(juce::File(keep).getChildFile("test1.mp4"));
                    f2.copyFileTo(juce::File(keep).getChildFile("test2.mp4"));
                }
            }
            say("film: its working folders are gone", temps() == left);
            F.done = nullptr;
        }

        // ---- edited
        {
            R.select(rec1);
            const int moved = R.quantise(0.5, 1.0f);
            const double grid = 0.5 * rec1->samplesPerBeat();
            double off = 0.0;
            for (const auto &e : rec1->tracks[0].ev)
                if (e.m.isNoteOn())
                    off = juce::jmax(off, std::abs((double)e.t - std::round((double)e.t / grid) * grid));
            std::map<int, int64_t> len0, len1;
            const auto lengths = [](const std::vector<RecEvent> &ev, std::map<int, int64_t> &m)
            {
                for (const auto &e : ev)
                    if (e.m.isNoteOnOrOff())
                        m[e.m.getChannel() * 128 + e.m.getNoteNumber()] += e.m.isNoteOn() ? -e.t : e.t;
            };
            lengths(piece, len0);
            lengths(rec1->tracks[0].ev, len1);
            say("quantise: " + juce::String(moved) + " notes on eighths (at most " + juce::String(off, 2) + " samples off), their lengths kept", moved > 0 && off <= 0.51 && len0 == len1);
            R.undo();
            say("quantise: undone", same(rec1->tracks[0].ev, piece));
            R.setPart((int64_t)(1.0 * sr), (int64_t)(4.0 * sr));
            const auto name0 = rec1->name();
            const bool named = R.rename(rec1, juce::String::fromUTF8("Erstes: St\xc3\xbc" "ck?"), err);
            Recorder other(P);
            std::shared_ptr<Recording> found;
            for (const auto &r : other.list())
                if (r->name() == rec1->name())
                    found = r;
            say("list: read anew (" + juce::String((int)other.list().size()) + "), renamed \"" + name0 + "\" -> \"" + rec1->name() + "\", with its part and notes",
                named && found != nullptr && other.list().size() == R.list().size() && found->from == rec1->from && found->to == rec1->to &&
                    same(found->tracks[0].ev, piece));
            juce::MemoryBlock state;
            P.getStateInformation(state);
            R.select(over);
            P.setStateInformation(state.getData(), (int)state.getSize());
            say("project: it remembers which recording was chosen (" + R.currentName() + ")", R.current() == rec1);
            const auto count = R.list().size();
            const auto victim = R.list()[1];
            const auto vf = victim->folder;
            const bool removed = R.remove(victim, err);
            say("delete: out of the list, kept in the bin " + err, removed && R.list().size() == count - 1 && !vf.exists() &&
                                                                     root.getChildFile("Aufnahmen-geloescht").getNumberOfChildFiles(juce::File::findDirectories) == 1);
            R.select(rec1);
        }

        // ---- exported
        auto doExport = [&](const Recording &r, const ExportSpec &s, const juce::File &f, juce::String &message)
        {
            bool finished = false, ok = false;
            P.exporter.done = [&](bool o, const juce::String &m)
            {
                finished = true;
                ok = o;
                message = m;
            };
            juce::String e;
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            if (!P.exporter.start(r, s, f, e))
            {
                message = e;
                P.exporter.done = nullptr;
                return -1.0;
            }
            while (!finished && juce::Time::getMillisecondCounterHiRes() - t0 < 240000.0)
                spin(10);
            P.exporter.done = nullptr;
            return ok ? (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0 : -1.0;
        };
        juce::String msg;
        {
            // the part 1 s .. 4 s, in every depth
            const int from = (int)sr, n = 3 * (int)sr;
            for (const int bits : {16, 24, 32})
            {
                ExportSpec s;
                s.bits = bits;
                const auto f = files.getChildFile("teil" + juce::String(bits) + ".wav");
                const double took = doExport(*rec1, s, f, msg);
                double rate = 0;
                int got = 0;
                const auto b = readAll(f, &rate, &got);
                float worst = 0.0f;
                for (int i = 480; i < juce::jmin(n, b.getNumSamples()) - 480; ++i)
                    worst = juce::jmax(worst, std::abs(b.getSample(1, i) - sound1.getSample(1, from + i)));
                const float limit = bits == 32 ? 0.0f : 2.0f / (float)(1 << (bits - 1));
                say("wav " + juce::String(bits) + " bit: the part chosen, " + juce::String(b.getNumSamples()) + " samples at " + juce::String(rate, 0) + ", " +
                        juce::String(dB(worst), 1) + " dB off",
                    took >= 0.0 && b.getNumSamples() == n && rate == sr && got == (bits == 32 ? -32 : bits) && worst <= limit * 1.01f);
            }
            ExportSpec s;
            s.part = false;
            s.rate = 44100.0;
            s.normalise = true;
            const auto f = files.getChildFile("ganz44.wav");
            const double took = doExport(*rec1, s, f, msg);
            double rate = 0;
            const auto b = readAll(f, &rate);
            // back at the old rate it has to be the recording, only louder
            float gain = 0.0f, resid = 0.0f;
            if (b.getNumSamples() > 0)
            {
                std::unique_ptr<juce::AudioFormatReader> rd(openWav(f));
                RateReader rr(*rd, 44100.0 / sr);
                juce::AudioBuffer<float> back(2, sound1.getNumSamples());
                rr.read(0, back.getNumSamples(), back);
                double xy = 0, xx = 0, ee = 0;
                for (int i = 2000; i < back.getNumSamples() - 2000; ++i)
                {
                    xy += (double)back.getSample(0, i) * sound1.getSample(0, i);
                    xx += (double)sound1.getSample(0, i) * sound1.getSample(0, i);
                }
                gain = (float)(xy / xx);
                for (int i = 2000; i < back.getNumSamples() - 2000; ++i)
                    ee += std::pow((double)back.getSample(0, i) / gain - sound1.getSample(0, i), 2.0);
                resid = (float)(10.0 * std::log10(ee / xx + 1.0e-30));
            }
            say("wav at 44.1 kHz, level to -1 dB: " + juce::String(b.getNumSamples()) + " samples, peak " + juce::String(dB(b.getMagnitude(0, b.getNumSamples())), 2) +
                    " dB; turned back it is the recording to " + juce::String(resid, 1) + " dB (above 20 kHz it cannot be)",
                took >= 0.0 && rate == 44100.0 && std::abs(b.getNumSamples() - (int)(sound1.getNumSamples() * 44100.0 / sr)) <= 2 &&
                    std::abs(dB(b.getMagnitude(0, b.getNumSamples())) + 1.0f) < 0.1f && resid < -40.0f);
            const auto bad = root.getChildFile("datei");
            bad.replaceWithText("x");
            const double none = doExport(*rec1, s, bad.getChildFile("x").getChildFile("y.wav"), msg);
            say("export where nothing can be written says so: " + msg, none < 0.0 && msg.isNotEmpty());
        }
#if JUCE_WINDOWS
        auto readMp3 = [](const juce::File &f, double &rate)
        {
            juce::AudioBuffer<float> b;
            juce::WindowsMediaAudioFormat wm;
            auto in = f.createInputStream();
            std::unique_ptr<juce::AudioFormatReader> r(in != nullptr ? wm.createReaderFor(in.release(), true) : nullptr);
            if (r == nullptr)
                return b;
            rate = r->sampleRate;
            b.setSize((int)r->numChannels, (int)r->lengthInSamples);
            r->read(&b, 0, b.getNumSamples(), 0, true, true);
            return b;
        };
        if (!mp3Available())
            say("mp3: this Windows has no encoder - not checked", true);
        else
            for (const int kbps : {128, 320})
            {
                ExportSpec s;
                s.kind = ExportSpec::mp3;
                s.kbps = kbps;
                s.part = false;
                const auto f = files.getChildFile("ganz" + juce::String(kbps) + ".mp3");
                const double took = doExport(*rec1, s, f, msg);
                double rate = 0;
                const auto b = readMp3(f, rate);
                const double secs = (double)sound1.getNumSamples() / sr, bitrate = (double)f.getSize() * 8.0 / secs / 1000.0;
                // (an MP3 begins a frame or two later: the best place within 0.1 s)
                double best = -1.0;
                int lag = 0;
                for (int k = 0; k <= 5; ++k)
                {
                    auto c = curve(b, rate);
                    if ((int)c.size() > k)
                        c.erase(c.begin(), c.begin() + k);
                    if (const double m = c.empty() ? -1.0 : alike(c1, c); m > best)
                    {
                        best = m;
                        lag = k;
                    }
                }
                const float lv = b.getNumSamples() > 0 ? dB(b.getRMSLevel(0, 0, b.getNumSamples())) - dB(sound1.getRMSLevel(0, 0, sound1.getNumSamples())) : -99.0f;
                say("mp3 " + juce::String(kbps) + ": " + juce::String(f.getSize() / 1024) + " KB = " + juce::String(bitrate, 0) + " kbit/s, " +
                        juce::String((double)b.getNumSamples() / juce::jmax(1.0, rate), 2) + " s of " + juce::String(secs, 2) + ", curve " + juce::String(best, 4) + " (" +
                        juce::String(20 * lag) + " ms later), level " + juce::String(lv, 2) + " dB apart; " + msg,
                    took >= 0.0 && b.getNumChannels() == 2 && std::abs(bitrate / kbps - 1.0) < 0.12 && std::abs(b.getNumSamples() / rate - secs) < 0.15 &&
                        best > 0.99 && std::abs(lv) < 0.6f);
            }
#endif
        {
            ExportSpec s;
            s.kind = ExportSpec::midi;
            s.part = false;
            const auto f = files.getChildFile("ganz.mid");
            const double took = doExport(*over, s, f, msg);
            juce::MidiFile m;
            juce::FileInputStream in(f);
            const bool read = in.openedOk() && m.readFrom(in);
            juce::MidiMessageSequence tempo;
            m.findAllTempoEvents(tempo);
            const double bpm = tempo.getNumEvents() > 0 ? 60.0 / tempo.getEventPointer(0)->message.getTempoSecondsPerQuarterNote() : 0.0;
            m.convertTimestampTicksToSeconds();
            double worst = 0.0;
            int notes = 0, bends = 0;
            bool velocities = true;
            if (read && m.getNumTracks() == 3)
            {
                std::vector<RecEvent> want;
                for (const auto &e : piece)
                    if (e.m.isNoteOn())
                        want.push_back(e);
                std::vector<bool> used(want.size(), false);
                for (int i = 0; i < m.getTrack(1)->getNumEvents(); ++i)
                {
                    const auto &e = m.getTrack(1)->getEventPointer(i)->message;
                    bends += e.isPitchWheel() ? 1 : 0;
                    if (!e.isNoteOn())
                        continue;
                    ++notes;
                    double best = 1.0e9;
                    size_t at = 0;
                    for (size_t w = 0; w < want.size(); ++w)
                        if (!used[w] && want[w].m.getNoteNumber() == e.getNoteNumber() && want[w].m.getChannel() == e.getChannel())
                            if (const double d = std::abs((double)want[w].t / sr - e.getTimeStamp()); d < best)
                            {
                                best = d;
                                at = w;
                            }
                    worst = juce::jmax(worst, best);
                    if (best < 1.0)
                    {
                        used[at] = true;
                        velocities = velocities && want[at].m.getVelocity() == e.getVelocity();
                    }
                }
            }
            say("midi file: " + juce::String(m.getNumTracks()) + " tracks, " + juce::String(bpm, 2) + " BPM, " + juce::String(notes) + " notes within " +
                    juce::String(1000.0 * worst, 2) + " ms, " + juce::String(bends) + " bends",
                took >= 0.0 && read && notes == pieceNotes && worst < 0.0005 && velocities && bends == 13 && std::abs(bpm - 96.0) < 0.01);
        }
        {
            // the notes played again by the second organ, faster than time
            ExportSpec s;
            s.replay = true;
            s.part = false;
            s.bits = 32;
            stops({0, 1});
            const auto f = files.getChildFile("neu.wav");
            const auto mem0 = juce::SystemStats::getMemorySizeInMegabytes();
            juce::ignoreUnused(mem0);
            const double took = doExport(*rec1, s, f, msg);
            const auto b = readAll(f);
            const auto c = curve(b, sr);
            const double match = c.empty() ? 0.0 : alike(c1, c);
            const float lv = b.getNumSamples() > 0 ? dB(b.getRMSLevel(0, 0, juce::jmin(b.getNumSamples(), sound1.getNumSamples()))) - dB(sound1.getRMSLevel(0, 0, sound1.getNumSamples())) : -99.0f;
            say("played again offline: " + juce::String(b.getNumSamples() / sr, 1) + " s in " + juce::String(took, 1) + " s, curve against the recording " +
                    juce::String(match, 4) + ", level " + juce::String(lv, 2) + " dB apart, ends at " +
                    juce::String(b.getNumSamples() > 4800 ? dB(b.getMagnitude(b.getNumSamples() - 4800, 4800)) : 0.0f, 0) + " dB; " + msg,
                took >= 0.0 && match > 0.97 && std::abs(lv) < 1.0f && b.getNumSamples() >= (int)rec1->lastNote() &&
                    b.getMagnitude(b.getNumSamples() - 4800, 4800) < 0.001f);
            // with the settings of then: a stop drawn since does not matter
            stops({3});
            s.then = true;
            const auto g = files.getChildFile("damals.wav");
            const double tookThen = doExport(*rec1, s, g, msg);
            const auto cThen = curve(readAll(g), sr);
            s.then = false;
            const auto h = files.getChildFile("jetzt.wav");
            const double tookNow = doExport(*rec1, s, h, msg);
            const auto bNow = readAll(h), bThen = readAll(g);
            const float nowLv = dB(bNow.getRMSLevel(0, 0, juce::jmax(1, juce::jmin(bNow.getNumSamples(), sound1.getNumSamples())))),
                        thenLv = dB(bThen.getRMSLevel(0, 0, juce::jmax(1, juce::jmin(bThen.getNumSamples(), sound1.getNumSamples()))));
            say("played again with the settings of then (curve " + juce::String(cThen.empty() ? 0.0 : alike(c1, cThen), 4) + ", " + juce::String(thenLv, 1) +
                    " dB) and of now (" + juce::String(nowLv, 1) + " dB, curve " + juce::String(bNow.getNumSamples() > 0 ? alike(c1, curve(bNow, sr)) : 0.0, 4) + ")",
                tookThen >= 0.0 && tookNow >= 0.0 && !cThen.empty() && alike(c1, cThen) > 0.97 &&
                    (std::abs(nowLv - thenLv) > 0.5f || alike(c1, curve(bNow, sr)) < 0.97));
            say("the organ that is heard is untouched by it", P.apvts.getRawParameterValue(RysumProcessor::stopParamId(3))->load() > 0.5f && !P.exporter.busy());
            // called off in the middle
            bool called = false;
            P.exporter.done = [&](bool ok, const juce::String &m) { called = !ok && m.isNotEmpty(); };
            const auto k = files.getChildFile("abgebrochen.wav");
            P.exporter.start(*rec1, s, k, err);
            spin(700);
            P.exporter.cancel();
            say("export called off: no file left behind", called && !k.exists() && !P.exporter.busy());
            P.exporter.done = nullptr;
            stops({0, 1});
        }

        // ---- ambisonics: four channels in the file, a headphone mix as MP3
        {
            R.setPart(0, 0);
            setReal("output", 1.0f);
            const bool wide = prepare(4);
            pump(blocksOf(1.0));
            spin(700);
            pump(blocksOf(1.0));
            R.record(false, err);
            heard = {{}, {}};
            keep = true;
            const auto s0 = clock;
            pump(blocksOf(4.0), piece, s0);
            keep = false;
            R.stop();
            pump(4, {{0, juce::MidiMessage::allNotesOff(1)}}, clock);
            const auto r = R.current();
            const auto b = readAll(r->audioFile());
            float worst = 0.0f;
            for (int i = 0; i < juce::jmin(b.getNumSamples(), (int)heard[1].size()); ++i)
                worst = juce::jmax(worst, std::abs(b.getSample(1, i) - heard[1][(size_t)i]));
            ExportSpec s;
            s.bits = 24;
            const auto f = files.getChildFile("ambix.wav");
            const double took = doExport(*r, s, f, msg);
            const auto w = readAll(f);
            say("AmbiX: recorded and exported with " + juce::String(b.getNumChannels()) + " / " + juce::String(w.getNumChannels()) + " channels", wide && took >= 0.0 && r->format == RecFormat::ambix &&
                    b.getNumChannels() == 4 && w.getNumChannels() == 4 && w.getNumSamples() == b.getNumSamples() && worst == 0.0f);
#if JUCE_WINDOWS
            if (mp3Available())
            {
                s.kind = ExportSpec::mp3;
                s.kbps = 192;
                const auto g = files.getChildFile("ambix.mp3");
                const double t2 = doExport(*r, s, g, msg);
                double rate = 0;
                const auto m = readMp3(g, rate);
                const double match = m.getNumSamples() > 0 ? alike(curve(b, sr), curve(m, rate)) : 0.0;
                say("AmbiX as MP3: two channels, the headphone mix (curve " + juce::String(match, 3) + ", peak " +
                        juce::String(dB(m.getNumSamples() > 0 ? m.getMagnitude(0, m.getNumSamples()) : 0.0f), 1) + " dB); " + msg,
                    t2 >= 0.0 && m.getNumChannels() == 2 && match > 0.8 && m.getMagnitude(0, m.getNumSamples()) > 0.001f);
            }
#endif
            setReal("output", 0.0f);
            prepare(2);
            pump(blocksOf(1.0));
        }

        // ---- what can go wrong
        {
            // a crash: the folder as it is on the disk in the middle of a recording
            P.setNonRealtime(true);
            R.record(false, err);
            const auto s0 = clock;
            pump(blocksOf(4.0), piece, s0);
            juce::Thread::sleep(1300);
            pump(1, piece, s0);
            juce::Thread::sleep(300);
            const auto name = R.shown()->name();
            const auto crash = root.getChildFile("Absturz");
            crash.createDirectory();
            const bool copied = R.shown()->folder.copyDirectoryTo(crash.getChildFile(name));
            const auto was = R.recordedSeconds();
            R.stop();
            Recording r;
            const bool read = Recording::load(crash.getChildFile(name), r);
            const auto b = readAll(r.audioFile());
            say("a crash: of " + juce::String(was, 2) + " s, " + juce::String((double)r.samples / sr, 2) + " s of sound and " + juce::String(r.notes()) +
                    " notes are there, marked as rescued",
                copied && read && r.rescued && (double)r.samples / sr > was - 1.6 && b.getNumSamples() == (int)r.samples && r.notes() > 5 &&
                    b.getMagnitude(0, b.getNumSamples()) > 0.001f);
        }
        {
            const auto was = Recorder::minFreeBytes.load();
            Recorder::minFreeBytes = std::numeric_limits<int64_t>::max();
            const auto count = R.list().size();
            const bool began = R.record(false, err);
            say("a full disk: does not begin: " + err, !began && err.isNotEmpty() && R.list().size() == count);
            Recorder::minFreeBytes = was;
            R.record(false, err);
            pump(blocksOf(1.0), piece, clock);
            Recorder::minFreeBytes = std::numeric_limits<int64_t>::max();
            for (int i = 0; i < 40 && R.isRecording(); ++i)
            {
                pump(4);
                spin(100);
            }
            Recorder::minFreeBytes = was;
            say("a disk that fills: it ends itself and says so: " + R.message, !R.isRecording() && R.messageBad && R.list().size() == count + 1 &&
                                                                                  readAll(R.current()->audioFile()).getNumSamples() > (int)sr / 2);
            const auto file = root.getChildFile("keinOrdner");
            file.replaceWithText("x");
            setRecordingFolder(file.getChildFile("Aufnahmen"));
            const bool there = R.record(false, err);
            say("a folder that cannot be written: " + err, !there && err.isNotEmpty());
            setRecordingFolder(folder);
        }
        {
            // the program closed while it records
            juce::File f;
            {
                Recorder other(P);
                other.prepare(sr);
                juce::AudioBuffer<float> b(2, bs);
                juce::MidiKeyboardState keys;
                auto block = [&](int note)
                {
                    juce::MidiBuffer m;
                    if (note > 0)
                        m.addEvent(juce::MidiMessage::noteOn(1, note, (juce::uint8)90), 7);
                    other.blockBegin(bs, 120.0, false, true);
                    other.blockMidi(m, keys);
                    for (int i = 0; i < bs; ++i)
                        b.setSample(0, i, 0.25f), b.setSample(1, i, -0.25f);
                    other.blockCapture(b, RecFormat::stereo, 2);
                    other.blockEnd(b, RecFormat::stereo, 2);
                };
                block(0);
                say("closing: a recording begins " + err, other.record(false, err));
                for (int i = 0; i < 100; ++i)
                    block(i % 20 == 3 ? 60 + i / 20 : 0);
                f = other.shown()->folder;
            }
            Recording r;
            const bool read = Recording::load(f, r);
            const auto b = readAll(r.audioFile());
            say("closing in the middle of a recording finishes it (" + juce::String(r.samples) + " samples, " + juce::String(r.notes()) + " notes)",
                read && !r.rescued && r.samples == 100 * bs && r.notes() == 5 && b.getNumSamples() == 100 * bs && b.getSample(1, 40000) == -0.25f);
        }
        {
            // twenty minutes: what is kept in memory is the notes and the drawing, not the sound
            Recorder other(P);
            other.prepare(sr);
            juce::AudioBuffer<float> b(2, 4096);
            juce::MidiKeyboardState keys;
            juce::Random rnd(3);
            other.blockBegin(4096, 120.0, false, true);
            other.blockEnd(b, RecFormat::stereo, 2);
            const auto before = processMegabytes();
            other.record(false, err);
            const int n = (int)(1200.0 * sr / 4096);
            for (int i = 0; i < n; ++i)
            {
                juce::MidiBuffer m;
                other.blockBegin(4096, 120.0, false, true);
                other.blockMidi(m, keys);
                for (int k = 0; k < 4096; ++k)
                    b.setSample(0, k, 0.1f * (float)((k + i) % 100) / 100.0f);
                other.blockCapture(b, RecFormat::stereo, 2);
                other.blockEnd(b, RecFormat::stereo, 2);
            }
            const auto after = processMegabytes();
            const auto f = other.shown()->folder;
            other.stop();
            const auto size = f.getChildFile("Ton.wav").getSize();
            say("twenty minutes: " + juce::String(size / 1048576) + " MB on the disk, " + juce::String(after - before) + " MB more in memory",
                other.current()->samples == (int64_t)n * 4096 && after - before < 60);
            f.deleteRecursively();
        }

        recorderPictures(files, piece, clock, pump, say);
        std::cout << (failed == 0 ? "recorder: all ok" : "recorder: " + juce::String(failed) + " FAILED") << std::endl;
        std::cout << "files: " << root.getFullPathName() << std::endl;
        if (std::getenv("RYSUM_REC_KEEP") == nullptr)
        {
            editor.reset();
            root.deleteRecursively();
        }
    }

    static int processMegabytes()
    {
#if JUCE_WINDOWS
        PROCESS_MEMORY_COUNTERS_EX c{};
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&c, sizeof(c)))
            return (int)(c.PrivateUsage / 1048576);
#endif
        return 0;
    }

    template <typename Pump, typename Say>
    void recorderPictures(const juce::File &files, const std::vector<rysum::RecEvent> &piece, int64_t &clock, Pump &pump, Say &say)
    {
        using namespace rysum;
        auto &R = proc->recorder;
        juce::ignoreUnused(files);
        editor.reset(dynamic_cast<RysumEditor *>(proc->createEditor()));
        editor->setSize(1280, 720);
        auto *c = dynamic_cast<RysumContent *>(editor->getChildComponent(0));
        if (c == nullptr)
            return say("page: there", false);
        std::set<std::string> auditSeen;
        const juce::String lang = german() ? "_de" : "";
        auto shot = [&](const juce::String &name, float scale = 1.0f, juce::Component *only = nullptr)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(120);
            const auto img = c->createComponentSnapshot(c->getLocalBounds(), true, scale);
            juce::FileOutputStream f(outDir.getChildFile(name + lang + ".png"));
            f.setPosition(0);
            f.truncate();
            juce::PNGImageFormat().writeImageToStream(img, f);
            int found = 0;
            auditLayout(only != nullptr ? only : c, name, auditSeen, found);
            if (name != "rec_header") // (the bar as such: the same on every page)
                say("layout of " + name + ": " + juce::String(found) + " findings", found == 0);
        };
        auto spin = [](int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); };
        shot("rec_header");
        c->showView(13);
        for (const auto &r : R.list())
            if (r->tracks.size() == 2 && r->notes() > 20)
            {
                R.select(r);
                break;
            }
        spin(500);
        shot("rec_two_tracks");
        R.setPart((int64_t)(1.25 * 48000), (int64_t)(5.0 * 48000));
        R.seek((int64_t)(2.6 * 48000));
        shot("rec_part");
        c->recorderPage().openFilm(true);
        spin(50);
        shot("rec_film", 1.0f, &c->recorderPage().filmPanel()); // (it covers the page on purpose)
        c->recorderPage().openFilm(false);
        juce::String err;
        pump(2);
        say("page: records " + err, R.record(false, err));
        const auto s0 = clock;
        pump(330, piece, s0);
        spin(200);
        shot("rec_recording");
        R.stop();
        pump(4);
        // the space bar and Ctrl+Z on the page
        auto &page = c->recorderPage();
        page.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey));
        const bool plays = R.busy();
        pump(1);
        pump(8);
        page.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey));
        say("page: the space bar plays and stops", plays && !R.busy());
        pump(2);
        while (!R.list().empty())
        {
            juce::String e;
            if (!R.remove(R.list().front(), e))
                break;
        }
        spin(120);
        shot("rec_empty");
        say("page: everything deleted, the page stands empty", R.list().empty() && R.current() == nullptr);
    }
