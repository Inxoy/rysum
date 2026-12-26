#pragma once

#include "Common.h"
#include "Degrade.h"
#include "MeshAcoustics.h"
#include "Modulation.h"
#include "RoomSim.h"
#include "RoomTail.h"
#include "SampleLibrary.h"
#include "SpaceFx.h"
#include "Spatial.h"
#include "SpatialDegrade.h"
#include "WindChaos.h"
#include "AudioWorkers.h"
#include <atomic>
#include <juce_audio_basics/juce_audio_basics.h>
#include <memory>
#include <vector>

namespace rysum
{
/** the "Effekte" page: sounds and effects that are easy to locate in space */
/** the sound of the pipe itself, per stop (Raum page, tab "Pfeife"); all neutral by default */
struct PipeSoundParams
{
    // Ansprache: the measured attack of every pipe (onset .. attack end from the preprocessing)
    float attGain =
        0.0f; // -1 = the attack swells in softly .. 0 = as recorded .. +1 = +12 dB chiff
    float attSharp = 0.0f; // 0..1: the highs of the attack lifted (a sharper chiff)
    float attIso = 0.0f;   // 0..1: the sustain falls away after the attack (1 = only the chiff)
    float attRep = 0.0f;   // 0..1: the chiff repeats as a short burst (up to 6 times)
    // Abriss: a puff of air when the pallet closes
    float puff = 0.0f;
    // Hauch: the air of the sounding pipe - noise at its first partials, pulsing with its tone;
    // 0 = off (and costs nothing), 1 = -29 dB against the tone
    float hauch = 0.0f;
    // upper partials above hiFreq as their own layer: gain and transient shaping
    float hiFreq = 4000.0f, hiGain = 0.0f /* dB */, hiShape = 0.0f /* -1 soft .. +1 spiky */;
    bool attOn() const noexcept
    {
        return attGain != 0.0f || attSharp > 0.0f || attIso > 0.0f;
    }
    bool hiOn() const noexcept
    {
        return hiGain != 0.0f || hiShape != 0.0f;
    }
};

/** "Verfall · Glitch": transients of a failing playback (per pipe); all off by default */
struct GlitchParams
{
    float stutter = 0.0f; // a short slice of the pipe repeats 2..6 times
    float splice = 0.0f;  // loop points become hard tape splices (with a tick)
    float zero = 0.0f;    // no care for zero crossings: hard note starts and releases
    float clip = 0.0f;    // short bursts of hard digital clipping
    bool on() const noexcept
    {
        return stutter > 0.0f || splice > 0.0f || zero > 0.0f || clip > 0.0f;
    }
};

struct FxParams
{
    // own sounds (samples/noise/eigene), triggered by the keys
    float custLevel = 0.0f, custDown = 1.0f, custUp = 0.0f, custPitch = 0.0f, custScatter = 0.0f,
          custWander = 0.0f;
    int custPlace = 0; // 0 at the pipe, 1 random, 2 console, 3 circling
    // tracker path: ticks running from the console to the pipe
    float pathLevel = 0.0f, pathTime = 0.12f, pathSpread = 12.0f;
    int pathTicks = 6;
    bool pathWait = false; // pipes speak when the path arrives
    // crackle at every sounding pipe
    float crackLevel = 0.0f, crackRate = 6.0f, crackLen = 1.2f; // Hz per pipe, ms
    // wind leaks: hissing spots
    float leakLevel = 0.0f, leakFreq = 4000.0f, leakWander = 0.0f;
    int leakCount = 3;
    float leakFollow = 0.0f; // how much the leaks follow the bellows' pressure (0 = not at all)
    // the wind chests: a rush of air under every drawn stop's pipes, as strong as the wind (and the open pallets)
    float chestLevel = 0.0f, chestTone = 0.4f; // tone 0 = a low rumble .. 1 = an airy hiss
    bool windRound = false; // blower noise from all sides (instead of one omni signal)
    // upper partials placed away from the pipe
    float partSpread = 0.0f, partSplit = 3.0f, partTurn = 0.0f; // deg, x fundamental, Hz
    // echoes, every repeat from another direction
    float echoLevel = 0.0f, echoTime = 0.35f, echoFeedback = 0.6f, echoTurn = 90.0f,
          echoTilt = 0.0f, echoDamp = 0.3f;
    bool echoSync = false;
    int echoDiv = 4, echoRepeats = 4;
};

/** the audio input ("Eingang"): live sound placed and moved in the same space as the pipes */
struct InputParams
{
    bool on = false;
    float level = 1.0f; // linear
    bool stereo = true; // two sources (left / right) or one (the sum)
    float az = 0.0f, el = 10.0f,
          dist = 4.0f;    // deg, deg, m (own place; following a stop: a turn on top of it)
    float width = 60.0f;  // deg between left and right
    float spin = 0.0f;    // deg per second, turning around the listener
    int follow = -1;      // -1 = own place, 0..7: rides on the pipes of this stop (and its motion),
                          // kNumStops: where the player stands (Konzert: a listener hears it from the player's figure)
    bool gate = false;    // only sounds while keys are held
    float release = 0.3f; // s, gate closing
    float send = 1.0f;    // room send, linear (1 = like a pipe)
};

/** Vox humana: the neural stop (NeuralRysum v2). The processor renders it (source/vox) and hands
    the mono signal to the engine, which places it like the audio input: one source at its own place,
    into the room, the early reflections and everything after the pipes. */
struct VoxParams
{
    bool on = false;
    float level = 1.0f;                        // linear
    float az = 0.0f, el = 12.0f, dist = 6.0f;  // deg, deg, m: the centre of its eight pipes
    float width = 40.0f;                       // deg: how far apart its pipes stand (a row across)
    float send = 1.0f;                         // room send, linear (1 = like a pipe)
    int motion = 0;                            // Motion: Static .. Jumps (the ones on the sphere)
    float rate = 0.08f, depth = 40.0f;         // Hz, deg: as for the stops
    int room = 0;                              // which Saal (page Saal) it sounds in
};

/** "Glocken": a struck register made by synthesis (OrganModal.cpp). Every note is a body that rings
    in its own modes (a bell, a bar, wood, a plate, a bowl), struck by a mallet: a short pulse whose
    length (hardness, velocity) decides how bright it is. Each note is its own source in the room,
    standing where a chosen stop's pipe for that key stands - with its reflections and its reverb.
    Played by MIDI like the pipes (every tuning, MPE bend, the note arpeggio), but on every MIDI note,
    not only the organ's 41 keys. */
struct ModalParams
{
    bool on = false;
    float level = 1.0f;     // linear
    int material = 0;       // Glocke, Stab, Holz, Platte, Schale
    float hard = 0.6f;      // 0..1: mallet hardness (shorter contact = brighter)
    float decay = 3.0f;     // s: how long it rings (scaled per material)
    float damp = 0.5f;      // 0..1: how much sooner the upper modes die
    float strike = 0.3f;    // 0..1: where it is struck (edge .. centre)
    float shimmer = 0.2f;   // 0..1: split modes that beat, a little detuning
    float release = 0.0f;   // 0..1: a damper at key-up (0 = rings on)
    float spread = 0.0f;    // 0..1: the upper modes come from beside the note's place
    float send = 0.7f;      // room send, linear (1 = like a pipe)
    float noise = 0.3f;     // 0..1: the mallet's knock
    int place = 5;          // the stop whose pipes it stands at
    float octave = 1.0f;    // frequency factor (16' .. 2')
};

/** free tuning (Scala file, MTS-ESP / MIDI Tuning Standard): the frequency of every MIDI note on
 * every channel */
struct NoteTable
{
    static constexpr int kSize = 16 * 128; // [channel 0..15][note 0..127]
    std::array<float, kSize> hz{};         // Hz
    std::array<uint8_t, kSize>
        mapped{}; // 0 = this note does not sound (unmapped in the .kbm / by the master)
};

/** "Lebendige Orgel": the organ as one physical thing - a wind supply shared by all pipes, pallets
   that open as the key is played, a listener who walks, pipes that wear out, silent pipes that ring
   along, a tuning that pulls itself pure, and a walker in the Tonnetz. Everything off by default.
 */
struct LiveParams
{
    // Balg: one finite wind supply for all stops
    float bellows = 0.0f;     // 0 = endless wind (as before) .. 1 = big chords drain it quickly
    float bellowsSize = 4.0f; // s: how long the bellows lasts / how slowly the blower answers
    int blower = 0; // 0 = blower (steady feed), 1 = Kalkant (treads, free), 2 = Kalkant in tempo
    // Wind: the organ's wind supply switched on / off. Off, the blower runs down, the reservoir sinks
    // and the pipes starve - each at its own moment (its own pressure, its own way through the
    // trunks), the big ones first; on, it fills again
    bool windSupply = true;
    // ... and how long it takes, off: about the seconds a held chord lasts (the blower coasting
    // down, the reservoir sinking; 60 = the reference)
    float windFadeS = 60.0f;
    float treadRate = 20.0f; // treads per minute (Kalkant, free)
    int treadDiv = 3;        // Kalkant in tempo: a tread every 8 / 4 / 2 / 1 bars, 1/2, 1/4
    float treadNoise = 0.3f; // the thump of the tread at the console
    // Ventil: how far the pallet opens
    float pallet = 0.0f; // 0 = always fully open
    int palletSrc = 0;   // 0 = velocity (a slow key opens slowly), 1 = pressure, 2 = slide (CC 74)
    // the listener walks (metres from the usual place; x = to the right, y = forward)
    float listenX = 0.0f, listenY = 0.0f;
    int walkShape =
        0; // 0 = stands, 1 = circle, 2 = left / right, 3 = forward / back, 4 = figure eight
    float walkRate = 0.05f, walkSize = 3.0f; // rounds per second, metres
    // Verschleiss: pipes wear out by being played (the engine keeps the wear per pipe)
    float wear = 0.0f;        // how strongly the wear is heard
    float wearMinutes = 5.0f; // minutes of sounding until a pipe is fully worn
    // sympathetic pipes: silent pipes ring when a partial of a sounding one meets their pitch
    float sympLevel = 0.0f, sympDecay = 0.6f; // linear, s
    // Reinheit: held chords pull themselves towards pure intervals
    float pure = 0.0f, pureTime = 1.5f; // 0..1, s
    // Tonnetz-Wanderer: while keys are held, a walker steps through the lattice of fifths and
    // thirds and plays what it passes
    bool netOn = false;
    int netPath = 0; // 0 fifths, 1 chain of thirds, 2 random, 3 random that comes home, 4 spiral
    int netDiv = 0;  // 0 = free (netRate), else a note value
    float netRate = 3.0f, netGate = 0.9f; // steps per second, note length in steps
    // Aufprall: pipes flying through the Saal (the room motion modes) knock against walls, floor
    // and ceiling
    float impLevel = 0.0f; // linear (0 = silent)
    bool impAll = false;   // false: only sounding pipes knock, true: every pipe of a pulled stop
    float impRing = 0.6f;  // s: how long the struck pipe rings
    // Spieler: the listener (walking in the 3D view, or on its automatic way) moves the pipes that
    // are bodies in the Saal (the room motion modes; "Schweben" is made for it)
    int playerMode = 0; // 0 = nothing, 1 = pulls them, 2 = pushes them away, 3 = they circle,
                        // 4 = drags them along in its wake
    float playerForce = 0.5f; // 0..1
    float playerRange = 4.0f; // m: within this the force is strong
    // Selbstspiel: a pipe that knocks against a wall sounds its own note - the room plays itself
    float selfPlay = 0.0f; // 0 = off .. 1 = long notes
    // Wachsen & Brechen: pipes left alone grow longer and sink in pitch; a hard knock breaks one
    // in two (an octave up)
    float grow = 0.0f; // 0 = off (every pipe finds back to its length) .. 1 = fast, brittle
    // Fluestern: a pipe right at the head is heard in the ear itself (headphones / stereo)
    float whisper = 0.0f; // 0..1
    // Unmoeglicher Raum: the late reverb is that of a room of another size than the one seen and
    // walked; near a wall it grows further
    float roomHear = 1.0f; // times the size
    float wallPull = 0.0f; // 0..1
    // Zeit als Entfernung: the far end of the room plays the past (done by the plugin, after the
    // room): seconds heard back at the front wall
    float timeDepth = 0.0f;
};

struct EngineParams
{
    /** threads the audio may use for the Saal's reflections: 0 = as many as suit the processor
     *  (AudioWorkers::wantedThreads), 1 = only the audio thread, 2 ... = so many */
    int audioThreads = 0;
    std::array<bool, kNumStops> stopOn{};
    std::array<float, kNumStops> stopGain = ones(); // linear
    std::array<float, kNumStops> stopWind = ones(); // 0 = stop closed (silent) .. 1 = fully pulled
    int windModel = 0; // 0 = classic, 1 = unstable (whistles, intermittent speech at low stop wind)
    static std::array<float, kNumStops> ones()
    {
        std::array<float, kNumStops> a{};
        a.fill(1.0f);
        return a;
    }
    float masterGain = 1.0f;
    int outputMode = 0;       // 0 = stereo, 1..5 = AmbiX order
    float clickLevel = 0.65f; // key-down click
    float clickBlend =
        0.45f; // 0 = clicks at the console, 1 = clicks at the pipes (into the attack)
    float releaseClick = 0.4f; // key-up click
    float stopPull = 0.7f;     // stop pull / push sound
    float wind = 0.15f; // "Motor": how loud the blower is heard (motorGainFor) - nothing else
    float windUnrest = 0.0f; // "Windunruhe": gusts in the wind of all pipes (0 = a steady wind)
    float consoleAz = 0.0f, consoleEl = -10.0f;
    DegradeParams deg;
    SpaceDegParams space;                       // "Raumverfall": degradation of the spatial image
    std::array<CloudParams, kNumStops> cloud{}; // "Körnerwolke" per stop

    // movement
    std::array<int, kNumStops> motionMode{};
    std::array<float, kNumStops> motionRate{};
    std::array<float, kNumStops> motionDepth{};
    std::array<float, kNumStops> ellipse{};     // 0..0.9: elliptic orbit, closer on the near side
    std::array<float, kNumStops> ellipseDir{};  // deg: direction of the near side
    std::array<float, kNumStops> ellipseTilt{}; // deg: the orbit leans up towards the near side
    std::array<int, kNumStops> ellipseLobes = onesInt(); // 1..4 near sides
    std::array<float, kNumStops> pathSpread =
        ones();                             // drawn path: how far the pipes are spread along it
    std::array<bool, kNumStops> jumpHard{}; // jumps without any glide (they click)
    static std::array<int, kNumStops> onesInt()
    {
        std::array<int, kNumStops> a{};
        a.fill(1);
        return a;
    }
    bool sync = false; // speeds relative to 120 BPM, locked to the host position
    double bpm = 120.0, ppq = 0.0;
    bool playing = false;
    // the Verlauf (automation) clock: beats at the start of the block / slice, beats per second
    double autoBeats = 0.0, autoBeatRate = 0.0;
    // ... and the clock of the lanes "mit jedem Anschlag neu": beats that always run at the tempo
    // (noteBeatRate per second, set by the processor; noteClock and lastKeyClock filled in by the
    // engine per slice: the clock now, and when the last key was pressed)
    double noteBeatRate = 1.0, noteClock = 0.0, lastKeyClock = -1.0e9;
    // ... and what it plays besides the parameters: per-pipe lanes, timed paths (nullptr = none)
    const struct AutoEngineView *autoView = nullptr;
    // the values now of the controls whose lanes act per note (AutoEngineView::note, same order; kMaxAutoLanes)
    std::array<float, 32> autoNoteBase{};

    // distance
    float doppler = 1.0f; // 0 = off, 1 = physical, up to 4 = exaggerated
    // the Doppler shift as an instrument: at most so many cents (softly; 1200 = as physics has it), towards
    // the listener (up) and away (down) each by its own amount, and pulled onto a grid of intervals or the
    // tuning's own notes (0 = gliding freely, 1 = from step to step)
    float dopLimit = 1200.0f, dopUp = 1.0f, dopDown = 1.0f, dopSnap = 0.0f;
    int dopGrid = 0; // 0 semitone, 1 whole tone, 2 minor third, 3 major third, 4 fourth, 5 fifth, 6 octave, 7 the tuning's notes
    float air = 0.5f;     // air absorption amount
    float airInvert =
        0.0f; // 0 = natural, 0.5 = the highs of distant pipes restored, 1 = exaggerated
    // resonated clicks: key clicks ring a bank of resonators tuned to the harmonics of the pressed
    // key
    float resClick = 0.0f, resDecay = 0.4f /* s */, resBright = 0.5f;
    std::array<PipeSoundParams, kNumStops> pipeSnd{};
    // where a stop's sound comes from: 0 = Aufnahme (the recording), 1 = Hybrid (the attack's tone
    // from the analysis with a modelled chiff, the breath and the puff with the fitted spectra),
    // 2 = Modell (phase 4; until then as Hybrid). Without rysum_model.json all are Aufnahme.
    std::array<int, kNumStops> pipeSource{};
    int clickSource = 0; // key clicks: 0 = the recordings, 1 = struck anew from their modal fits
    // each stop's own effects ("Pfeife" tab), on top of the global ones: tremulant depth,
    // crackle, its own wind leaks, and how differently fast its pipes move (0 = all alike)
    std::array<float, kNumStops> stopTrem{}, stopCrack{}, stopLeak{}, rateSpread{};
    // how each stop's pipes radiate (Raum page, tab "Pfeife"): Ausdehnung 0 = a point .. 1 = all
    // around; Abstrahlung 0 = Kugel, 0.5 = Niere, 1 = Acht; Ausrichtung in degrees (0 = towards
    // the listener, + = turned to the left); Drehung in turns per second
    std::array<float, kNumStops> stopWidth{}, stopDirPat{}, stopFace{}, stopSpin{};
    // the shape of the Ausdehnung: -1 = a column (only up and down) .. 0 = round .. +1 = a row (only across)
    std::array<float, kNumStops> stopWidForm{};
    GlitchParams glitch;
    // tuning made audible in space: beats ("Schwebung", motion mode and modulation source) and
    // difference tones
    bool beatIdeal =
        true; // beats from the tuning as it should be (true) or from the pipes as recorded
    bool beatInstant = false; // the beat rates follow at once (true) or glide over 1/4 s
    /** what the source "Schwebung" measures: the beats in Hz (false), or the ratio - how far each
        pair's interval (folded into an octave) is from the nearest pure interval, in cents: the
        same in every register and for any tuning */
    bool beatRatio = false;
    // the harmony moves the pipes: every sounding pipe sways at the beat it makes (slow beats a slow sway,
    // fast ones a tremble, pure intervals stand still; 0..1), and flying pipes that sound together are drawn
    // together when their interval is pure and simple and pushed apart when it is rough (0..1)
    float beatSway = 0.0f, consForce = 0.0f;
    float ghostLevel = 0.0f; // difference tones of sounding pairs (linear, 0 = off)
    float ghostPlace = 0.3f; // 0 = between the two pipes .. 1 = deep below the listener
    float ghostCons =
        0.5f; // 0 = every pair .. 1 = only pairs with simple ratios (fifths, octaves, thirds)
    // "Eis": dispersive walls - every early reflection becomes a falling chirp
    float ice = 0.0f, iceLen = 0.5f;
    // photographic operations on the whole field (applied by the processor after the room, see
    // applyPhotoFx)
    DoubleExposureParams dex;
    LongExposureParams expo;
    float distAmount = 0.7f; // 0 = distance does not change the level, 1 = 1/r
    // "Tiefe": the distance cues made stronger, in every output (all 0 = exactly as before)
    float depthEmph = 0.0f; // 0..1: the distance laws exaggerated - level, air, direct against room
    float nearBass = 0.0f;  // 0..1: pipes nearer than ~1.5 m get the bass boost of a near source
    float nearDry = 0.0f;   // 0..1: pipes very near get almost no room and spread (less correlated: "at the head")

    // tuning
    bool correctSamplePitch = false;
    bool extendedRange = false;
    int placeTag = -1; // which tuning is played (the per-note places apply only to rules made for it)
    KeyTuning tuning = makeKeyTuning(
        0); // per key: shift (cents) from the recorded pipe that is played, and which pipe
    /** not null: free tuning - every MIDI note (and channel) has its own pitch; the recorded pipe
       nearest to it plays (several notes may share one pipe, each with its own voice) */
    const NoteTable *notes = nullptr;
    bool notesContinuous = true; // held notes follow tuning changes (MTS-ESP)
    // Lucier mode: the whole output passes through the room n times (the response is built by the
    // processor)
    bool lucierOn = false;
    float lucierMix = 0.5f; // 0 = only the organ .. 1 = only the room's resonances
    // MPE: every note on its own MIDI channel (2..16; channel 1 = the whole instrument), bent,
    // pressed and slid on its own
    bool mpe = false;
    float mpeBendRange = 48.0f; // semitones for a full bend on a note channel
    // "Gleiten ueber Pfeifen": a bent note (MPE) blends from pipe to pipe as its pitch moves - it sounds
    // on the two pipes around its pitch, faded by where it lies between them, so it travels between their
    // places; a pipe joining in starts inside its loop (no new attack)
    bool mpeGlide = false;
    // the source "Gleiten X": from the LinnStrument's own X per note channel (glideXExt, -1..1), else from
    // the note channel's bend
    bool glideXExt = false;
    std::array<float, 16> glideX{};
    // the expression as modulation sources (pressure, Gleiten X / Y) glides towards each new value over this
    // time (ms; 0 = at once): the steps of 7-bit controllers and a jumpy finger do not step the targets.
    // The pitch itself follows the bend at once.
    float mpeSmoothMs = 20.0f;
    double pitchCents = 0.0;    // whole organ
    float detune = 0.0f;        // max random detune per pipe (cents)

    // tremulant
    bool tremOn = false;
    float tremRate = 5.5f, tremDepth = 0.5f;

    // freeze
    bool freeze = false;
    float freezeSmear = 0.5f, freezeRelease = 2.0f;

    // modulation (LFOs, envelopes, routings)
    ModParams mod;

    FxParams fx;
    LiveParams live;

    InputParams input;
    VoxParams vox;
    ModalParams modal;

    // simulated room ("Saal"): early reflections per pipe + late reverb. Up to four rooms: every
    // stop and the input sound in one of them (room 0 = "Saal 1", everything else - clicks, effects
    // - is in it too)
    RoomParams room;
    std::array<RoomParams, kNumRooms - 1> moreRooms{};
    std::array<int, kNumStops> stopRoom{};
    int inputRoom = 0;
    /** doors (Saal page): each Saal can have a door in one of its walls into another Saal. What
        sounds in the Saal goes through it into the room behind, and that room's late reverb comes
        back through the door (from the door's direction). A Saal with no sound of its own is then
        heard only through its door. */
    // the choreography: a figure every pipe dances once (0 spiral up, 1 collapse, 2 bloom, 3 whirl, 4 wave, 5 scatter)
    int choreoPattern = 0;
    float choreoTime = 4.0f, choreoAmt = 1.0f;
    bool choreoGo = false; // on: the figure starts (a lane, a MIDI button)
    // an open Saal: no ceiling, broken walls, ... (openGone, RoomSim.h)
    struct Open
    {
        int shape = 0;
        float amount = 1.0f;
    };
    std::array<Open, 4> opens{};
    struct Door
    {
        int to = -1;       // the Saal behind the door, -1 = no door
        int wall = 2;      // the wall it is in (shoebox: 0 back, 1 right, 2 front, 3 left)
        float open = 1.0f; // 0 = shut .. 1 = wide open
    };
    std::array<Door, kNumRooms> doors{};
    /** the room keyboard (Saal page): the keys held on its MIDI channel, as the processor read
        them. Places pull the sounding pipes to a direction, walls take a surface out of the
        rooms. */
    struct RoomKeys
    {
        static constexpr int kMax = 16;
        int numPlaces = 0;
        std::array<float, kMax> placeAz{}, placeEl{}, placeDepth{};
        // a wall by its direction from the listener (deg), and how far it is taken out
        int numWalls = 0;
        std::array<float, kMax> wallAz{}, wallDepth{};
        float floorDepth = 0.0f, ceilingDepth = 0.0f;
        float glide = 0.8f; // s
    } roomKeys;
    const RoomParams &roomAt(int i) const noexcept
    {
        return i <= 0 ? room : moreRooms[(size_t)juce::jmin(kNumRooms - 2, i - 1)];
    }
    /** "Kanalregister": the pulled stops each MIDI channel (1..16) plays, as bits of the stop index
        (0 = all of them, as an organ). A piece's voices on channels of their own each get their own
        registration - a MIDI file orchestrated on the one manual */
    std::array<uint8_t, 16> chanStops{};
    bool chanStopsOn = false; // (any channel restricted)
    /** notes to single pipes: 0 = every pulled stop sounds (as an organ), 1 = one stop per note in
       turn, 2 = by position among the held notes (lowest -> first stop), 3 = random */
    int noteSpread = 0;
    // the stop arpeggio: while a chord is held, the pulled stops come in one after another in time
    // (0 off, 1 building up, 2 up and down, 3 round again, 4 one stop at a time), every step a note value
    // (0 1/1, 1 1/2, 2 1/4, 3 1/8, 4 1/16, 5 1/2 T, 6 1/4 T, 7 1/8 T, 8 1/16 T, 9 1/32, 10 1/64, 11 1/32 T,
    // 12 1/64 T) at the tempo, in an order (0 the console's, 1 low to high, 2 high to low, 3 at random)
    int stopArp = 0, stopArpRate = 2, stopArpOrder = 0;
    // how long the chord may be let go without the arpeggio starting again (s): the note arpeggio lets
    // its keys go between its steps
    double stopArpHold = 0.0;
    // the stop arpeggio's grid (mode 5 "Raster"): for every step the stops it sounds (bit = stop index),
    // over stopArpLen steps
    static constexpr int kArpGridSteps = 16;
    std::array<uint32_t, kArpGridSteps> stopArpGrid{};
    int stopArpLen = 8;
    // how the stops come and go: 0 switched (a stop that comes in strikes, one that leaves lets go), 1 by
    // their wind (every pulled stop sounds with the chord, and the arpeggio gives each its wind or takes it,
    // over stopArpWindTime seconds)
    int stopArpStyle = 0;
    float stopArpWindTime = 0.25f;
    // the arpeggiators (OrganLanes.cpp): which one each stop belongs to (0 = none: it plays the keys held),
    // and how each runs - its own step, octaves, note length, rhythm (hits of length) and tempo
    std::array<int8_t, kNumStops> stopLane{};
    // the arrangement's values as the modulation and the Verlauf move them, against those its places were
    // made from (centre, height): turned by the centre's change, widened about the centre, its height
    // moved, its spread scaled about it, its distance scaled. off: the places as they are
    struct LayMod
    {
        bool on = false;
        float centre = 0.0f, elev = 0.0f;                           // what the places were made from
        float dCentre = 0.0f, wScale = 1.0f, dElev = 0.0f, sScale = 1.0f, dScale = 1.0f;
    };
    std::array<LayMod, kNumStops> layMod{};
    struct Lane
    {
        int mode = 0; // 0 off, 1 up, 2 down, 3 up and down, 4 as played, 5 at random, 6 chord
        int rate = 4, octaves = 1, hits = 4, length = 4;
        float gate = 0.8f;
        double bpm = 120.0;
    };
    std::array<Lane, 3> lanes{};

    // room sends: circular harmonics of every pipe's direction (see Convolver)
    int roomHarmonics = 0;   // 0 = only the plain sum
    bool roomFollow = true;  // the room's early reflections turn with each pipe
    float roomBaseAz = 0.0f; // direction used for all pipes when not following
};

/** called by the engine before every 64-sample slice: lets the processor modulate any parameter.
    'globalSources' holds kNumSources values (LFOs without spread, global envelopes, last key, mod
   wheel, last random). */
struct ModHook
{
    virtual ~ModHook() = default;
    virtual void modulate(EngineParams &p, const float *globalSources) = 0;
};

class OrganEngine
{
public:
    OrganEngine();

    void prepare(double sampleRate, int maxBlockSize);

    /** call from the audio thread only (the processor swaps the library in at block start) */
    void setLibrary(std::shared_ptr<const SampleLibrary> lib);

    std::array<double, kNumKeys> recordedPipeFrequencies(int stop) const
    {
        std::array<double, kNumKeys> frequencies{};
        if (library != nullptr && stop >= 0 && stop < kNumStops)
        {
            const auto &pipes = library->pipes[static_cast<std::size_t>(stop)];
            for (std::size_t key = 0; key < frequencies.size(); ++key)
                if (pipes[key].valid)
                    frequencies[key] = pipes[key].rawReferenceHz * pipes[key].nativePitchRatio;
        }
        return frequencies;
    }
    const SampleLibrary *getLibrary() const noexcept
    {
        return library.get();
    }

    /** renders one block. 'out' is cleared first. MIDI events are handled sample-accurately. */
    void process(juce::AudioBuffer<float> &out, const juce::MidiBuffer &midi,
                 const EngineParams &p);

    /** sends to the room of the last block: [0] all pipes (weighted by distance), [2m-1] / [2m] the
       same weighted by cos / sin (m * pipe azimuth) */
    static constexpr int kMaxRoomSends = 2 * kMaxOrder + 1;
    const float *getRoomSend(int k = 0) const noexcept
    {
        return roomSend[(size_t)k].data();
    }

    // ---------------- shared with the UI (any thread) ----------------
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> baseAz, baseEl, baseDist;
    std::array<std::array<std::atomic<bool>, kNumKeys>, kNumStops> muted;
    std::atomic<double> timeSeconds{0.0};
    std::atomic<uint64_t> heldMask{0}; // bit k = physical key k held
    std::atomic<int> activeVoices{0}, frozenVoices{0};
    std::atomic<float> meterL{0.0f}, meterR{0.0f};
    /** where the time goes (the benchmark switches it on): milliseconds per stage since it was
     *  cleared - 0 before the pipes, 1 the pipes, 2 live / impacts / leaks / input / echoes,
     *  3 early reflections (all of it), 4 late reverb, 5 the reflections' geometry (part of 3),
     *  6 the pipes as bodies in the Saal (part of 0), 7 the pipes' places and gains (part of 0) */
    bool profOn = false;
    /** how many threads the audio can use at most on this machine */
    int audioThreadsAvailable() const noexcept
    {
        return audioWorkers->threads();
    }
    std::array<double, 16> prof{}; // (8 .. 11: the parts of 7 - where, around the corner, pitch, gains)
    // simulated room as heard right now (with modulation), for the Saal page
    std::atomic<float> roomW{14.0f}, roomL{28.0f}, roomH{11.0f}, roomLx{0.5f}, roomLy{0.4f},
        roomRtLow{0.0f}, roomRtHigh{0.0f}, roomCritDist{0.0f};
    /** how long the late reverb of the rooms in use rings after the last note (s; for the host) */
    std::atomic<float> roomTailSeconds{0.0f};
    /** the late reverb's level now, dB (the loudest Saal): what goes into the tail, decaying at the
        Saal's reverberation time as a diffuse field does (Sabine) - in a steady state the level of
        what is fed in, after a chord it falls 60 dB in RT60. The 3D Saal's fog follows it. */
    std::atomic<float> tailLevelNow{-120.0f};
    /** the surfaces the room keyboard has taken (more than half) out now: bit s = surface s */
    std::array<std::atomic<uint32_t>, kNumRooms> wallsGone{};
    /** how much of each surface is gone now (0 .. 1), for the processor's responses */
    std::array<std::array<std::atomic<float>, kMaxSurf>, kNumRooms> wallGoneNow{};
    std::atomic<int> lastStruckStop{-1}, lastStruckKey{-1}, erActive{0};
    // ...and the rest of it, for building the late reverb (processor, message thread)
    std::atomic<float> roomAbsW{0.0f}, roomAbsF{0.0f}, roomHighD{0.0f}, roomScat{0.0f},
        roomAir{0.5f};
    std::atomic<int> roomOutOrder{0};
    std::atomic<bool> roomOn{false};
    std::atomic<uint32_t> tailSerialInUse{0xffffffffu};
    /** audio thread: the late reverb for a room (built in the background) */
    void setTailIR(std::shared_ptr<const TailIR> ir, int roomIndex = 0) noexcept
    {
        rt[(size_t)juce::jlimit(0, kNumRooms - 1, roomIndex)].tail.setIR(std::move(ir));
    }
    // the other rooms as heard (rooms 1..3; room 0 = the atomics above), for building their tails
    // and the display
    struct HeardRoom
    {
        std::atomic<float> W{14}, L{28}, H{11}, Lx{0.5f}, Ly{0.4f}, absW{0}, absF{0}, highD{0},
            scat{0}, rtLow{0}, rtHigh{0}, shapeAmt{0.5f};
        std::atomic<int> shape{0};
        // "Unmoeglicher Raum": the late reverb is built for the room this many times as large
        std::atomic<float> tailScale{1.0f};
    };
    /** the drawn floor plan of a room (message thread writes, the audio thread reads; double
     * buffered) */
    void setDrawnPlan(int room, const FloorPlan &f) noexcept
    {
        const int r = juce::jlimit(0, kNumRooms - 1, room);
        const int next = 1 - drawnPlanActive[(size_t)r].load();
        drawnPlans[(size_t)r][(size_t)next] = f;
        drawnPlanActive[(size_t)r].store(next);
    }
    const FloorPlan &getDrawnPlan(int room) const noexcept
    {
        const int r = juce::jlimit(0, kNumRooms - 1, room);
        return drawnPlans[(size_t)r][(size_t)drawnPlanActive[(size_t)r].load()];
    }
    std::array<HeardRoom, kNumRooms> heard;
    std::atomic<int> roomsUsed{1}; // bit r = room r has sources
    std::array<std::atomic<uint32_t>, kNumRooms> tailSerialInUseR{};
    /** audio thread: the response of the Lucier passes (built in the background) */
    void setLucierIR(std::shared_ptr<const TailIR> ir) noexcept
    {
        lucier.setIR(std::move(ir));
    }
    std::atomic<uint32_t> lucierSerialInUse{0xffffffffu};
    std::atomic<float> lucierLevel{0.0f}; // wet peak, for the display
    std::array<std::atomic<uint64_t>, kNumStops>
        soundingMask{}; // bit k = pipe k of that stop sounds
    /** the wind a sounding pipe gets right now (0..1: its stop's draw, the bellows, its pallet;
        only valid while its bit in soundingMask is set) - the displays light a pipe by it */
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> windNow{};
    float windShown(int stop, int key) const noexcept
    {
        return juce::jlimit(0.0f, 1.0f, windNow[(size_t)stop][(size_t)key].load(std::memory_order_relaxed));
    }
    /** where a pipe's mouth faces right now, degrees counter-clockwise (seen from above) from the
        direction towards the listener: its stop's Ausrichtung, its modulation and its own turning
        (Drehung) - the 3D Saal turns the pipe by it */
    float facingShown(int stop, int key) const noexcept
    {
        return faceNow[(size_t)stop][(size_t)key].load(std::memory_order_relaxed);
    }
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> faceNow{};

    // ---- "Lebendige Orgel", for the display and the project state
    std::atomic<float> bellowsNow{1.0f},
        bellowsFillNow{1.0f};       // wind pressure, how full the bellows is (0..1)
    std::atomic<int> treadCount{0}; // counts the Kalkant's treads
    // the note attacks so far and the last one's velocity (0..1): the views' "Glitch auf Anschlaege"
    std::atomic<int> noteOnCount{0};
    std::atomic<float> noteOnVel{0.0f};
    std::atomic<float> listenerXNow{0.0f},
        listenerYNow{0.0f}; // where the listener is right now (m)
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops>
        wear;                                   // 0 = new .. 1 = worn out (saved with the project)
    std::atomic<bool> wearReset{false};         // UI: all pipes new again
    /** Wachsen & Brechen: the length of every pipe, 1 = as built (0.25 .. 2; the pitch follows:
        half the length sounds an octave higher) */
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> pipeLen;
    std::atomic<bool> pipeLenReset{false}; // UI: every pipe whole again
    std::atomic<uint32_t> breakCount{0};   // pipes broken so far
    /** Fluestern: where the head looks (degrees, to the left), set before process(); and the two
        ear signals of this block, to be added after the binaural decoding (nullptr = nothing) */
    std::atomic<float> headYaw{0.0f};
    /** Fluestern: the ear signals are used (binaural or stereo output); false = nothing is done */
    std::atomic<bool> nearHeard{true};
    const float *nearBus(int ear) const noexcept
    {
        return nearUsed ? (ear == 0 ? nearL.data() : nearR.data()) : nullptr;
    }
    float *nearBusWritable(int ear) noexcept
    {
        return ear == 0 ? nearL.data() : nearR.data();
    }
    /** the late reverb (the rooms' convolution / FDN tails) into its own buffer instead of the
        output (as many channels as the output, cleared by the caller): "Gelernter Raum" decodes it
        apart and keeps it decorrelated between the speakers. nullptr = into the output (default). */
    void setTailBus(float *const *channels) noexcept
    {
        tailBus = channels;
    }
    std::atomic<int> sympNow{0}, netKeyNow{-1}; // pipes ringing along; the key the walker sounds
    std::atomic<float> pureNow{0.0f};           // largest correction right now (cents)
    // ---- "Begehen" (the 3D view): while it is open the camera is the listener. Offset from the
    // listener's place
    //      in the room (m, like listenX / listenY) and where the head points (degrees, + = left,
    //      like binYaw)
    std::atomic<bool> viewWalkOn{false};
    std::atomic<float> viewX{0.0f}, viewY{0.0f}, viewYaw{0.0f};
    std::atomic<float> viewPitch{0.0f}; // degrees, up = + (the AmbiX out tilts with it)
    std::atomic<float> viewZ{0.0f}; // m above standing on the Saal's floor (a jump, a step)
    // what the 3D view shows (its camera, offset from the listener's place like viewX; may differ from
    // the ears: ears left behind, VR). Only recorded into takes, never heard.
    std::atomic<float> camX{0.0f}, camY{0.0f}, camZ{0.0f}, camYaw{0.0f}, camPitch{0.0f}, camFov{70.0f};

    /** Everything the player's hands and walk give the engine, read once at the start of each block (the
        audio thread uses only this copy, never the atomics in between): a take records it per block and
        a replay puts it back, so the pipes fly exactly as they flew. */
    struct PlayerIn
    {
        uint8_t walkOn = 0, freeze = 0, pause = 0, lenReset = 0;
        int32_t grabStop = -1, grabKey = -1, magnetMode = 0;
        int32_t choreoUi = 0, spare = 0; // (the view's choreography presses since the last block)
        float viewX = 0, viewY = 0, viewZ = 0, viewYaw = 0, viewPitch = 0;
        float grabX = 0, grabY = 0, grabZ = 0, pace = 1, magX = 0, magY = 0, magZ = 0;
        float camX = 0, camY = 0, camZ = 0, camYaw = 0, camPitch = 0, camFov = 70;
        std::array<uint64_t, kNumStops> pin{}, magMask{};
    };
    PlayerIn plin;
    int choreoUiLatched = 0;
    bool plinLatched = false; // (the processor latched it this block; process() does it otherwise)
    int chunkStartNow = 0;    // (where in the block the slice being rendered starts)
    void latchPlayer() noexcept;

    /** The pipes as bodies, their clocks and the walked listener: what a replay needs to start where a
        take started (plain data, copied as it is). */
    struct World;
    void saveWorld(World &w) const noexcept;
    void loadWorld(const World &w) noexcept;
    /** a fingerprint of every body (place, speed, state, random generator): equal = the same flight */
    uint64_t bodyHash() const noexcept;
    /** takes: the acts handleActs took from the queue this block (and the places an Arrange took) */
    struct TapGo
    {
        int16_t s = 0, k = 0;
        float x = 0, y = 0, z = 0;
    };
    static constexpr int kTapActs = 64, kTapGos = kNumStops * kNumKeys;
    /** a loaded room model (Saal 1): pipes behind its walls are heard around them. Message thread;
        the caller keeps the model alive for as long as the engine may use it. */
    void setMesh(std::shared_ptr<const MeshAcoustics> m) noexcept
    {
        std::atomic_store(&meshShared, std::move(m));
    }
    std::atomic<bool> meshActive{false}; // the model hides pipes right now (for the display)
    /** the model as the flying pipes see it (Saal 1): they bounce off it whether it is heard or
        not. Message thread; the caller keeps it alive as for setMesh. */
    void setBodyMesh(std::shared_ptr<const MeshAcoustics> m) noexcept
    {
        std::atomic_store(&bodyMeshShared, std::move(m));
    }

    // ---- the player's actions (the keys of the 3D view). Message thread -> audio thread.
    enum class Act
    {
        Shock,  // a burst at the player's place: every pipe that is a body in the Saal is pushed away (stop, key given: only that one)
        Home,   // every pipe flies back to its place in the organ
        Throw,  // the pipe (stop, key) let go with the speed v (m/s) added
        Strike, // the pipe (stop, key), at the place v, knocked: it rings without its key
        Clap,   // a hand clap where the player stands: the room answers
        Wind,   // every pipe that is a body in the Saal gets the speed v (m/s) added (stop, key given: only that one - the audience)
        Arrange, // the pipes marked in goMask fly to goX/goY/goZ and stay there (formations, layouts, undo)
        Whirl,   // a whirlwind at the place v for a few seconds: the pipes near it are spun around it (amount: strength)
        BowOn,   // the pipe (stop, key) sounds like a held key, for as long as the hand holds it
        BowOff,  // ... and is let go
        ShockAt, // a shockwave from the place v (a listener's hands, Konzert)
        ClapAt,  // a clap of someone else, at the place v (Konzert: key = who clapped, 0 = the player)
        Probe,   // Hoerschule: a test sound, dry, from where probeAz / probeEl say (they may move while it
                 // sounds): v = (azimuth, elevation, seconds); stop = 0 a noise burst, 1 an organ-like tone (key =
                 // its MIDI note), 2 a real pipe (key = stop * kNumKeys + key); amount = linear gain
        Carry, // the player's second hand holds the pipe (stop, key) at the place v (VR: sent again every frame,
               // else the hand opens by itself); amount 0 = it opens
        Fling, // the pipes within amount metres of the magnet's point get the speed v (thrown with the hand)
        Push   // the pipes ahead of the magnet's point, towards v, are pushed that way (|v| = how hard, m/s)
    };
    void playerAct(Act a, int stop = -1, int key = -1, Vec3f v = {}, float amount = 1.0f) noexcept;
    /** the same, always here (also while a listener's acts go to the player): the listener's own clap */
    void localAct(Act a, int stop = -1, int key = -1, Vec3f v = {}, float amount = 1.0f) noexcept;
    /** Konzert, the listener: the hands' acts go to the player instead (message thread; set while
        listening) */
    std::function<void(Act, int, int, Vec3f, float)> actRedirect;
    /** Konzert: the others in the Saal (message thread writes, audio thread reads), in room 0's coordinates,
        at the height of their ears. pulls: the player chose them - the pipes are drawn to them (or flee
        them) as to the player itself. The player's figure (a listener: where the player stands) apart. */
    static constexpr int kMaxPeople = 32;
    struct Person
    {
        std::atomic<float> x{0.0f}, y{0.0f}, z{0.0f};
        std::atomic<bool> pulls{false};
    };
    std::array<Person, kMaxPeople> people{};
    std::atomic<int> numPeople{0};
    std::atomic<bool> playerFigOn{false};
    std::atomic<float> playerFigX{0.0f}, playerFigY{0.0f}, playerFigZ{0.0f};
    /** tests: the claps heard here (own and others'), and where the last one of someone else came from */
    std::atomic<int> clapsHeard{0}, clapsPlaced{0};
    /** Hoerschule: where the test sound is now (azimuth to the left, elevation; the message thread moves
        it, each block glides there); raising probeStop fades out the sounds started before */
    std::atomic<float> probeAz{0.0f}, probeEl{0.0f};
    std::atomic<int> probeStop{0};
    std::atomic<float> lastClapAz{0.0f}, lastClapDist{0.0f};
    /** Konzert, the player: pipes carried by listeners' hands (stop -1 = none) */
    static constexpr int kGuestHands = 8;
    struct GuestHand
    {
        std::atomic<int> stop{-1}, key{-1};
        std::atomic<float> x{0.0f}, y{0.0f}, z{0.0f};
    };
    std::array<GuestHand, kGuestHands> guestHands;
    /** tests: the acts Fling and Push reached this many pipes */
    std::atomic<int> flungLast{0};
    std::atomic<bool> actFreeze{false};      // held: everything that moves stands still
    std::atomic<int> grabStop{-1}, grabKey{-1}; // the pipe carried by the player (-1: none)
    std::atomic<float> grabX{0.0f}, grabY{0.0f}, grabZ{0.0f}; // where the hand holds it (m, in its room)
    std::atomic<int> hiddenNow{0}; // sounding pipes heard around a corner (out of sight)
    // arranging: where each pipe is to fly (m, in its room), and which pipes take part; the message thread
    // writes them, then sends Act::Arrange
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> goX, goY, goZ;
    std::array<std::atomic<uint64_t>, kNumStops> goMask{};
    // the magnet (the right mouse button held): +1 draws the pipes to the point, -1 drives them away, 0 off;
    // only the pipes in magnetMask (all of them while it is all ones)
    std::atomic<int> magnetMode{0};
    std::atomic<float> magnetX{0.0f}, magnetY{0.0f}, magnetZ{0.0f};
    std::array<std::atomic<uint64_t>, kNumStops> magnetMask{};
    // pinned pipes stay where they are, whatever pushes them (bit = key); held: everything stands still
    // (P); the pipes' time runs at this pace (Z held: slow motion)
    std::array<std::atomic<uint64_t>, kNumStops> pinMask{};
    std::atomic<bool> actPause{false};
    std::atomic<float> bodyPace{1.0f};

    // ---- room motion (Flug, Fall, Schwarm, Strömung): every pipe a body in the Saal, for the
    // display
    /** where the pipe is in its room (m) - true while its stop moves in the room */
    bool bodyAt(int stop, int key, Vec3f &out) const noexcept
    {
        if (stop < 0 || stop >= kNumStops || key < 0 || key >= kNumKeys ||
            !bodyOn[(size_t)stop].load())
            return false;
        out = {bodyX[(size_t)stop][(size_t)key].load(), bodyY[(size_t)stop][(size_t)key].load(),
               bodyZ[(size_t)stop][(size_t)key].load()};
        return true;
    }
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> bodyX, bodyY, bodyZ;
    std::array<std::atomic<bool>, kNumStops> bodyOn{};

    // ---- Konzert. The listener: the pipes that are bodies go where the player's are (no physics
    // of their own, no knocks of their own: those come from the player too). Audio thread, set
    // before process(): followOn[s] = this stop has places from the player, followPos the place
    // of every pipe (m, in its room).
    bool followPlayer = false;
    std::array<bool, kNumStops> followOn{};
    std::array<std::array<Vec3f, kNumKeys>, kNumStops> followPos{};
    std::array<std::array<float, kNumKeys>, kNumStops> followLen{}; // Wachsen & Brechen: the lengths
    bool followLenHave = false;                                     // (once they came)
    /** the listener: a knock / a clap, a pipe sounded by the hand, as the player had it (audio
        thread, before process()) */
    struct RemoteSound
    {
        int kind = 0; // 0 knock, 1 clap, 2 shockwave burst, 3 bow on, 4 bow off
        float x = 0, y = 0, z = 0, speed = 0, absorb = 0, high = 0, level = -1.0f, amount = 1.0f;
        int stop = 0, key = 0, room = 0;
        bool floor = false, struck = false;
    };
    void remoteSound(const RemoteSound &) noexcept;
    /** the player: the sounds of this block that are not notes (knocks, claps, bows), for the
        listeners; tapSounds on = collected, read and cleared after process() (audio thread) */
    bool tapSounds = false;
    std::array<RemoteSound, 64> tapped{};
    int numTapped = 0;
    /** the listener: every pipe sounded by a hand stops (the link went) */
    void releaseBowed() noexcept;
    std::array<std::atomic<float>, kNumRooms> homeX{}, homeY{},
        homeZ{}; // the usual listening place per room
    /** the last impacts (a ring of 16; impactCount counts them all) */
    struct ImpactShow
    {
        std::atomic<float> x{0}, y{0}, z{0}, strength{0};
        std::atomic<int> stop{0};
    };
    std::array<ImpactShow, 16> impactShow;
    std::atomic<uint32_t> impactCount{0};
    /** tests: an impact as if a pipe had hit there (audio thread / before process) */
    void testImpact(float x, float y, float z, float speed, float absorb, int stop, int key,
                    bool floor = false) noexcept
    {
        ImpactEvent e;
        e.x = x;
        e.y = y;
        e.z = z;
        e.speed = speed;
        e.absorb = absorb;
        e.stop = stop;
        e.key = key;
        e.floor = floor;
        queueImpact(e);
    }
    bool occlusionEnabled = true; // (tests: the same walk with and without the walls hiding pipes)

    void setModHook(ModHook *h) noexcept
    {
        modHook = h;
    }
    /** "Raumverfall" on the Ambisonics channels. The processor calls it itself after the impulse
       response (then set spaceDegInProcess = false); otherwise process() does it at the end. */
    bool spaceDegInProcess = true;
    void applySpaceDegradation(float *const *ch, int order, int n, const EngineParams &p) noexcept
    {
        SpaceGlitchClock clk;
        clk.bpm = p.bpm;
        clk.ppq = p.ppq;
        clk.playing = p.playing;
        clk.attacks = spaceAttacks;
        spaceAttacks = 0;
        eroder.process(ch, order, n, p.space, activeVoices.load() > 0, clk);
    }
    /** the Raumglitch window: what happens to each Ambisonics channel now, each order's angle */
    const SpaceEroder &spaceEroder() const noexcept
    {
        return eroder;
    }
    int spaceAttacks = 0; // audio thread: note attacks since the Raumglitch last ran
    std::atomic<float> spaceErosionNow{0.0f}; // for the display
    std::atomic<int> cloudGrainsNow{0};

    /** audio thread, before process(): the input of this block (left / right; right may be null =
       mono, both null = silence). The pointers must stay valid until process() returns. */
    void setInput(const float *l, const float *r, int numSamples) noexcept
    {
        inPtr[0] = l;
        inPtr[1] = r;
        inLen = numSamples;
    }
    /** audio thread, before process(): the Vox humana of this block - its eight pipes and the tail
       of its learned room (kVoxSources channels, host rate; null = silence). The pointers must stay
       valid until process() returns. */
    static constexpr int kVoxSources = 9;
    void setVox(const float *const *chans, int numChannels, int numSamples) noexcept
    {
        voxChannels = chans == nullptr ? 0 : juce::jmin(numChannels, kVoxSources);
        for (int c = 0; c < kVoxSources; ++c)
            voxPtr[(size_t)c] = c < voxChannels ? chans[c] : nullptr;
        voxLen = numSamples;
    }
    std::atomic<float> voxPeak{0.0f}; // for the console
    /** where its pipes (0..7) and its room's tail (8) are right now, for the UI */
    std::array<std::atomic<float>, kVoxSources> voxShowAz{}, voxShowEl{}, voxShowDist{};
    // the input as placed right now, for the UI
    std::array<std::atomic<float>, 2> inShowAz{}, inShowEl{}, inShowDist{};
    std::atomic<int> inShowCount{0};
    std::atomic<float> inPeak{0.0f}; // raw input peak (before the level)

    // modulation state for the UI
    std::array<std::atomic<double>, kNumLfos> lfoPhaseOut{};
    std::array<std::atomic<float>, kNumSources> sourceOut{};
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> modAz, modEl,
        modDistMul; // per pipe, while sounding

    /** ask the engine to play one pipe for ~1.5 s. Lock-free, UI thread. */
    void requestPreview(int stop, int key);
    /** the Doppler shift in cents of a pipe whose distance changes at vr m/s, as the controls shape it (and,
        einrasten, the step it rests on: kept until the shift has gone clearly nearer another) */
    static float dopplerCents(float vr, int key, float &step, const EngineParams &p) noexcept;

    /** position of a pipe right now (base + motion), for the UI */
    Pos currentPosition(int stop, int key, const EngineParams &p, const PlaceOffset *off = nullptr) const noexcept;
    Pos currentPositionBase(int stop, int key, const EngineParams &p, const PlaceOffset *off = nullptr) const noexcept;

    /** position as heard: motion + per-pipe modulation (direction, height, distance). UI thread.
        Sounding pipes use the engine's own values (incl. per-pipe envelopes / random per note),
        silent pipes the LFOs, key position, mod wheel and global envelopes. */
    Pos displayPosition(int stop, int key, const EngineParams &p) const noexcept;

    /** Konzert, audio thread: pull the motion and LFO phases towards a player's (set outright when
        more than a quarter cycle off) */
    void syncPhases(const double *motion, const double *lfo) noexcept;
    /** integrated motion phase per stop (cycles); speed changes only change its slope */
    std::array<std::atomic<double>, kNumStops> motionPhase{};
    // "Tempo-Streuung" (Pfeife tab): every pipe of a stop moves a little faster or slower than
    // the stop - its phase is the stop's times (1 + spread * factor), plus an offset that keeps it
    // where it is when the spread is changed
    std::array<std::atomic<float>, kNumStops> spreadNow{};
    std::array<std::array<std::atomic<double>, kNumKeys>, kNumStops> pipePhaseOff{};
    static float pipeRateFactor(int stop, int key) noexcept
    {
        return 2.0f * hash01((uint32_t)stop * 977u + (uint32_t)key * 131u + 7u) - 1.0f;
    }
    double pipePhase(int stop, int key) const noexcept
    {
        const double ph = motionPhase[(size_t)stop].load();
        const float sp = spreadNow[(size_t)stop].load(std::memory_order_relaxed);
        return ph * (1.0 + (double)(sp * pipeRateFactor(stop, key))) +
               pipePhaseOff[(size_t)stop][(size_t)key].load(std::memory_order_relaxed);
    }

    /** drawn trajectory of a stop (message thread; the engine and the UI read it without locking)
     */
    void setPath(int stop, const MotionPath &path) noexcept;
    const MotionPath &getPath(int stop) const noexcept
    {
        return paths[(size_t)stop][(size_t)pathActive[(size_t)stop].load()];
    }
    MotionShape shapeFor(int stop, int key, const EngineParams &p) const noexcept;
    /** a pipe's place with the arrangement's modulation (EngineParams::layMod) */
    static Pos layShaped(Pos b, const EngineParams::LayMod &m) noexcept
    {
        if (!m.on)
            return b;
        b.az = wrapAz(m.centre + m.dCentre + wrapAz(b.az - m.centre) * m.wScale);
        b.el = juce::jlimit(-90.0f, 90.0f, m.elev + m.dElev + (b.el - m.elev) * m.sScale);
        b.dist = juce::jlimit(kMinDist, kMaxDist, b.dist * m.dScale);
        return b;
    }

    static constexpr int kMaxVoices = 384;
    static constexpr int kMaxNoiseVoices = 48;
    static constexpr int kGrains = 4;

private:
    struct Grain
    {
        double pos = 0;
        int len = 0, age = 0;
        float rateMul = 1.0f;
        bool on = false;
    };

    struct Voice
    {
        bool active = false;
        int stop = 0, key = 0, sourceKey = 0;
        const Pipe *pipe = nullptr;
        const float *data = nullptr;
        int length = 0;
        double pos = 0.0, baseRate = 1.0;
        bool looping = false, held = true;
        int loopXf = 0;
        bool relXfade = false;
        double relPos = 0.0;
        int relCount = 0, relLen = 1;
        bool killing = false;
        float killGain = 1.0f, killStep = 0.0f;
        int previewRemain = -1; // samples until an automatic note-off (preview)
        int8_t lane = 0;        // the arpeggiator that struck it (1..3; 0 = a key)
        uint32_t age = 0;
        std::array<float, kMaxAmbiChannels> g0{}, g1{};
        float send0 = 0.0f, send1 = 0.0f;
        float sendAz0 = 0.0f, sendAz1 = 0.0f; // direction used for the room sends
        bool fresh = true;
        // degradation
        DegradeState deg;
        float held1 = 0.0f, env = 0.0f;
        Wobble wobble, breath;
        float windSm = -1.0f;            // smoothed stop wind (-1 = take target directly)
        float supplyW = -1.0f;           // the wind supply as this pipe gets it (-1 = new note)
        float lp = 0.0f, lpA = 1.0f;     // tone filter for under-winded pipes
        float lpAir = 0.0f, airA = 1.0f; // air absorption by distance
        float nbLp = 0.0f, nbA = 0.0f, nbG = 0.0f, nbGs = 0.0f, nbGlide = 0.0f; // Tiefe: the bass of a near pipe
        float hidLp = 0.0f, hidA = 1.0f,
              hidAc = 1.0f; // out of sight: the direct sound comes around a corner, duller (1 =
                            // open; target, now)
        bool hasBody = false;
        // Fluestern: this pipe at the two ears (gains, delays in samples, the far ear's shadow),
        // start and end of the block; a short history for the delays
        struct NearQ
        {
            float gL = 0.0f, gR = 0.0f, dL = 0.0f, dR = 0.0f, aL = 1.0f, aR = 1.0f, bass = 0.0f;
        };
        struct Near
        {
            NearQ q0, q1;
            std::array<float, 128> hist{};
            int w = 0;
            float sL = 0.0f, sR = 0.0f, lp = 0.0f;
        } near;
        float lenCents = 0.0f; // Wachsen & Brechen: the pitch of the pipe's length now
        // a loaded model: what was found the last time (searched again when listener or pipe moved)
        struct MeshOcc
        {
            Vec3f L{}, S{};
            Pos heard{};
            float loss = 0.0f, fc = 20000.0f;
            bool valid = false, blocked = false;
        } mocc;
        Vec3f bodyPos{};    // room motion: where the pipe is in the Saal (this block)
        WindChaos chaos;    // wind model 2: resonances, intermittent jet, hiss
        float chAir = 0.0f; // its own air filter
        float prevDist = -1.0f, dop = 1.0f, dopTarget = 1.0f;
        float dopStep = 0.0f; // cents: the grid step the shift rests on (Doppler einrasten)
        float detuneRnd = 0.0f; // -1..1, fixed per pipe
        // modulation
        std::array<EnvState, kNumEnvs> menv{};
        float keyPos = 0.0f, randMod = 0.0f, velMod = 0.0f;
        // where in its arpeggio the pipe came in, -1..1 over the cycle (taken when it starts): the note
        // arpeggio's step that struck its key, the stop arpeggio's step at which its stop came in
        float arpNoteMod = 0.0f, arpStopMod = 0.0f;
        int noteId = -1;     // free tuning: channel * 128 + MIDI note (-1 = key mode)
        // its own place: a note on a borrowed pipe (Helix, Erzeuger-Gitter) stands this far from the pipe
        bool placeOn = false;
        PlaceOffset place{};
        float bendSm = 0.0f; // MPE: this note's own pitch bend in cents (smoothed)
        // Gleiten ueber Pfeifen: this voice is one of the pipes a bent note blends over (gain now, target)
        bool glideOn = false;
        float glideGain = 1.0f, glideTarget = 1.0f;
        // hard jumps: gains switched sample-accurately at every jump (no ramp)
        bool hard = false;
        float pmAz = 0.0f, pmEl = 0.0f, pmDist = 1.0f, gainLin = 1.0f;
        float pmWind = 0.0f, pmDeg = 0.0f, pmWob = 0.0f,
              pmCrk = 0.0f; // per-pipe modulation of stop wind, Verfall, Windschwankung, crackle
        // per-pipe modulation of the pipe sound, cloud, Verfall details and glitches (pmx: all
        // per-pipe targets of this block)
        std::array<float, kNumPipeTargets> pmx{};
        bool pmNew = false; // anything routed to the targets from tgtAttack on
        float hiGSm = -1.0f,
              airInvSm = -1.0f; // (smoothed while modulated: no steps from block to block)
        // beats: the pipe's frequency now, how fast it beats with the others (Hz, smoothed) and as
        // a modulation source
        float hzNow = 0.0f, beatT = 0.0f, beatHz = 0.0f, beatNorm = 0.0f;
        float devT = 0.0f, devC = 0.0f; // ratio mode: the largest deviation from a pure interval (cents)
        // grain cloud: the pipe's sound history (a ring of the pool), when the next grain is due,
        // where the pipe is
        int cloudRing = -1;
        double cloudAcc = 0.0;
        Pos spPos;
        float spK = 0.0f, cloudDry = 1.0f;
        float sendRaw = 0.0f; // the room send before the cloud takes its share (the grains' send)
        float noteCents = 0.0f; // free tuning: shift from the pipe's own pitch
        // living organ: the pallet (how far open, the wind it lets through), the wear of this pipe,
        // the pull towards pure intervals (cents: target and now)
        float palOpen = 1.0f, palWind = 1.0f, wearNow = 0.0f, wearSign = 1.0f, pureT = 0.0f,
              pureC = 0.0f;
        float modCents0 = 0.0f, modCents1 = 0.0f;
        // Ansprache: the attack (gain, sharpness, isolation) and the repeated chiff (a second
        // reader)
        float attLp = 0.0f;
        int chLeft = 0, chWait = 0, chLen = 0, chAge = 0, chCount = 0;
        double chPos = 0.0;
        // Abriss: the release puff (band-passed noise)
        bool puffPending = false;
        float puffEnv = 0.0f, puffDec = 0.0f, puffAmp = 0.0f, pb1 = 0.0f, pb2 = 0.0f, py1 = 0.0f,
              py2 = 0.0f, pLp = 0.0f, pLpA = 1.0f;
        // Hauch: noise through resonators at f0, 2 f0, 3 f0 and a hiss band, pulsing at f0 (its
        // own noise: the other random effects stay as they are whether it is on or not)
        XorShift hzRng{7};
        float hzEnv = 0.0f, hzG = 0.0f, hzF = 0.0f, hzX1 = 0.0f, hzX2 = 0.0f, hzHpA = 0.0f,
              hzHpY = 0.0f, hzHpX = 0.0f, hzLpA = 0.0f, hzLpY = 0.0f, hzHN = 0.0f, hzC = 1.0f,
              hzS = 0.0f, hzRc = 1.0f, hzRs = 0.0f;
        std::array<float, 3> hzA1{}, hzA2{}, hzB0{}, hzN{}, hzY1{}, hzY2{};
        // Hybrid (PipeModel): the chiff's gain and sign for this note, its sharpening, where the
        // breath and the puff loops are read (an own generator: the recording's path is untouched)
        XorShift mRng{11};
        double mAirPos = 0.0, mPuffPos = 0.0;
        float mChG = 1.0f, mChLp = 0.0f;
        bool mPuff = false;
        // Modell: this voice's slot in the waveguide bank (-1 = none) and the speed it last played at
        int wgSlot = -1;
        double wgRate = 1.0;
        // upper partials as their own layer
        float hiS1 = 0.0f, hiS2 = 0.0f, hiEf = 0.0f,
              hiEs = 0.0f; // (2nd-order high-pass state, envelopes)
        // glitch: stutter (a slice repeated), clipping bursts
        double stStart = 0.0;
        int stLen = 0, stAcc = 0, stCount = 0, glTimer = 0, clipLeft = 0, clipTimer = 0,
            splLeft = 0;
        float clipDrive = 1.0f;
        // crackle
        int crkCount = 0;
        float crkAmp = 0.0f, crkEnv = 1.0f;
        // upper partials elsewhere
        float partLp = 0.0f, partSide = 1.0f;
        std::array<float, kMaxAmbiChannels> gh0{}, gh1{};
        // simulated room
        int erSlot = -1;
        float erBase = 0.0f;
        Pos erPos;
        // how it radiates: facing (deg from the direction to the listener) and pattern, for the
        // reflections; how far it has turned (Drehung); the part of its direct sound that goes to
        // the diffuse field (Ausdehnung), start / end of the block
        float erFace = 0.0f, erPat = 0.0f;
        double facePhase = 0.0; // (taken from the pipe's own turn when the note starts)
        float dif0 = 0.0f, dif1 = 0.0f;
        // Ausdehnung made wide: the direct sound split by two comb filters (delays d1, d2) into four
        // parts that sum to it, each at a corner of the spot; kept as the gains of the delayed taps
        // x(d1), x(d2), x(d1 + d2) (the difference of the corners: no W). wide: those are not zero
        std::array<std::array<float, kMaxAmbiChannels>, 3> wg0{}, wg1{};
        bool wide0 = false, wide1 = false;
        std::array<float, 1024> wideHist{};
        int wideW = 0, wideD1 = 64, wideD2 = 160;
        float wideSH = 1.0f, wideSV = 1.0f; // which corner is which (per pipe)
        // the diffuse part with a direction: its amplitude into each of the directional fields
        std::array<float, 12> dd0{}, dd1{};
        // (kept from the last block, per unit gain: a pipe that stands still - most do - needs no new
        // corners, blur and fields; worked out anew when it moves, widens or the encoding changes)
        std::array<float, kMaxAmbiChannels> wMean{};
        std::array<std::array<float, kMaxAmbiChannels>, 3> wDiff{};
        std::array<float, 12> ddUnit{};
        float wKeyAz = 1.0e9f, wKeyEl = 0.0f, wKeySh = 0.0f, wKeySv = 0.0f, wKeyW = -1.0f;
        int wKeyOrder = -1, wKeyGrid = -1;
        float ddKeyAz = 1.0e9f, ddKeyEl = 0.0f;
        float widNow = 0.0f, dirNow = 1.0f; // Ausdehnung now, the direct sound's share of the pattern
        // the modulation as it glides (~5 ms): a stepped source - the mod wheel's 128 steps, a MIDI
        // controller, a stepped LFO - moves the pipe without a click
        std::array<float, kNumPipeTargets> pmGlide{};
        float widGlide = 0.0f, patGlide = 0.0f;
        // the room keyboard: the direction it is pulled to (unit vector, smoothed) and how far
        float pullX = 0.0f, pullY = 1.0f, pullZ = 0.0f, pullAmt = 0.0f;
        // freeze
        bool frozen = false;
        float freezeMix = 0.0f;
        std::array<Grain, kGrains> grains{};
        int grainTimer = 0;
        XorShift grainRng{1};
    };

    struct NoiseVoice
    {
        bool active = false;
        const float *data = nullptr;
        int length = 0;
        double pos = 0.0, rate = 1.0;
        float gain = 0.0f, send = 0.0f;
        float lp = 0.0f, lpA = 1.0f; // tone (soft clicks are duller)
        std::array<float, kMaxAmbiChannels> g{};
        // placed / moving sounds (own sounds, tracker path)
        Pos where;                                // direction / distance
        float azVel = 0.0f;                       // deg per second, 0 = still
        std::array<float, kMaxRoomSends> sendW{}; // room-send weights (direction harmonics)
        int erSlot = -1;                          // simulated room: early reflections
        // resonated clicks: up to 6 two-pole resonators on the harmonics of the key
        int resN = 0, resTail = 0;
        float resMix = 0.0f;
        std::array<float, 6> rb1{}, rb2{}, rg{}, ry1{}, ry2{};
    };

    // ---- simulated room ----
    static constexpr int kErSlots = 48; // sounds with their own early reflections at once
    static constexpr int kErRingBits = 16, kErRing = 1 << kErRingBits;
    static constexpr int kMaxTapsRt = 62; // image sources up to 3rd order (the real-time modes)
    static constexpr int kMaxTaps = 376;  // ... up to 6th order (offline, highest quality)
    static constexpr int kErCh = 16;    // reflections are encoded up to 3rd order
    struct ErTap
    {
        float d0 = 0, d1 = 0, g0 = 0, g1 = 0, r0 = 1, r1 = 1, lp = 0;
        int ch = 4;
        std::array<float, kErCh> enc{};
        // polygon rooms: which reflection path this tap plays (-1 = free), fading in / out as it
        // becomes (in)visible
        int code = -1, k = 0, mz = 0, hw = 0, hf = 0;
        std::array<uint8_t, 3> w{};
        float vis = 0.0f, visT = 0.0f, gFull = 0.0f;
        bool hold = false, born = false;
        // what changes from slice to slice without new geometry: the direction the sound leaves
        // the source (unit vector, room coordinates), the surfaces it meets on the way (for the
        // room keyboard), and the gain before those two were applied
        float ex = 0.0f, ey = 1.0f, ez = 0.0f, gb = 0.0f;
        std::array<uint8_t, 6> sf{};
        int nsf = 0;
    };
    struct ErSlot
    {
        bool active = false, fresh = true;
        int voice = -1,
            noiseVoice = -1; // owner (or both -1: the owner is gone, the reflections ring out)
        int input = -1;      // ... or one of the input sources
        int drain = 0;
        int numTaps = 0;
        int tapsUsed = 0; // the taps that were touched since the slot was taken (what allocSlot sets back)
        // the ring is not cleared as a whole when the slot is taken (256 KB a sound: a full chord wrote
        // megabytes in one block), only as far back as its reflections really read: from this clock on it
        // holds this sound and nothing older
        uint32_t cleanFrom = 0;
        bool ringClean = false; // (the whole ring has been gone round: nothing old is left)
        std::array<ErTap, kMaxTaps> taps{};
        // what the taps were computed from: unchanged (a pipe that does not move) = nothing to
        // recompute
        static constexpr int kKey = 23;
        std::array<float, kKey> key{};
        bool keyValid = false;
        // polygon rooms: where the visible paths were last found, and from which plan
        Vec3f visSrc{};
        bool visValid = false, fading = false;
        int visShape = -1, visN = -1;
        // source and listener of the last geometry (room coordinates): where the pipe faces from
        Vec3f lastS{}, lastL{};
    };
    // polygon rooms: scratch for the path search (audio thread), and how many searches a block may
    // do
    static constexpr int kPlanPaths = 2048, kPlanCand = 1024, kPlanCandHq = 8192;
    // The reflections are rendered in groups of slots, every group into its own bus with its own
    // scratch memory, and the buses added in a fixed order: the groups can be done on several
    // threads (AudioWorkers), and the result is the same whoever did which.
    static constexpr int kErGroups = 12, kErGroupSlots = kErSlots / kErGroups;
    struct ErWork
    {
        std::vector<float> y;         // 16 x slice: eight delayed signals, eight filtered ones
        std::vector<float> bus;       // 20 x slice: the group's reflections (16 + 4 for "Eis")
        std::vector<PlanPath> paths;  // polygon rooms: the path search
        std::vector<PlanImage> cands;
        int slotIndex = 0, active = 0;
        bool used = false;
        double geoMs = 0.0; // (measuring)
    };
    std::array<ErWork, kErGroups> erWork;
    struct ErJob
    {
        const EngineParams *p = nullptr;
        int n = 0, K = 0;
        float inv = 1.0f, shelfA = 0.0f;
        bool ice = false;
    } erJob;
    void renderErGroup(int group) noexcept;
    juce::SharedResourcePointer<AudioWorkers> audioWorkers;
    static constexpr int kPlanEvery = 6; // 48 slots / 6 = at most 8 path searches per block
    int erBlockN = 64;
    uint32_t erBlockCount = 0;
    // the rooms of this block with their plans filled in
    std::array<RoomParams, kNumRooms> roomsNow{};

    struct Scheduled
    {
        int delay = 0;      // samples
        bool voice = false; // true: start a pipe (stop, key), false: a sound
        int stop = 0, key = 0, noteId = -1;
        const Sample *sample = nullptr;
        float gain = 0.0f, tone = 1.0f, azVel = 0.0f, send = 0.0f;
        double rate = 1.0;
        Pos pos;
    };

    struct Leak
    {
        Pos pos;
        float freqMul = 1.0f, dir = 1.0f;
        float s1 = 0.0f, s2 = 0.0f, amp = 0.0f, ampTarget = 0.5f;
        int ampCount = 0;
        XorShift rng{1};
        std::array<float, kMaxAmbiChannels> g0{}, g1{};
    };

    void handleMidi(const juce::MidiMessage &m, const EngineParams &p);
    void keyDown(int key, float velocity, const EngineParams &p, int noteId = -1, uint8_t stopMask = 0xFF);
    void keyUp(int key, const EngineParams &p, int noteId = -1);
    // "Kanalregister": the channels holding each key (bits), the stops none of them plays (bits)
    std::array<uint16_t, kNumKeys> keyChans{};
    std::array<uint8_t, kNumKeys> keyBlocked{};
    static uint8_t chanStopMask(int ch, const EngineParams &p) noexcept
    {
        const uint8_t m = p.chanStops[(size_t)juce::jlimit(0, 15, ch - 1)];
        return m != 0 ? m : (uint8_t)0xFF;
    }
    uint8_t keyChansMask(int key, const EngineParams &p) const noexcept
    {
        uint8_t m = 0;
        for (int c = 0; c < 16; ++c)
            if ((keyChans[(size_t)key] >> c) & 1)
                m |= chanStopMask(c + 1, p);
        return m;
    }
    /** the stop sounds on this key / free note (its channel's registration) */
    bool stopPlays(int stop, int key, int noteId, const EngineParams &p) const noexcept
    {
        if (!p.chanStopsOn)
            return true;
        if (noteId >= 0)
            return (chanStopMask(noteId / 128 + 1, p) >> stop) & 1;
        return key < 0 || !((keyBlocked[(size_t)key] >> stop) & 1);
    }
    Voice *startVoice(int stop, int key, int previewSamples = -1, int noteId = -1);
    // free tuning
    void noteOnFree(const juce::MidiMessage &m, const EngineParams &p);
    void noteOffFree(const juce::MidiMessage &m, const EngineParams &p);
    void releaseAllKeys(const EngineParams &p);
    /** free tuning: the pipe that sounds note id (channel * 128 + MIDI note), -1 = none */
    int pipeForFreeNote(int id, const EngineParams &p) const noexcept;
    float centsFor(int noteId, int key) const noexcept;
    struct FreeNote
    {
        bool held = false, sustained = false;
        int key = -1;
    };
    std::array<FreeNote, NoteTable::kSize> freeNotes{};
    std::array<int, kNumKeys> keyNoteCount{}; // free notes held on each pipe
    std::array<float, kNumKeys> slotHz{};     // the pitch every key's own pipe sounds at
    const NoteTable *notesNow = nullptr;
    bool notesContinuous = true, freeMode = false;
    // MPE / expression: per MIDI channel (pitch bend -1..1, pressure, slide) and per note
    // (polyphonic aftertouch)
    bool mpeNow = false;
    float mpeBendCents = 4800.0f;
    NoteTable keyboardTable; // built-in tuning, shared across MIDI channels
    std::array<float, 16> chBend{}, chPress{}, chSlide{};
    std::array<float, 16> chSlideStart{}; // where the finger was on the key when the note struck (CC 74)
    float lastSlideStart = 0.0f;
    std::array<float, NoteTable::kSize> notePress{};
    std::array<float, kNumKeys> keyPress{};
    float lastPress = 0.0f, lastSlide = 0.0f, lastChanPress = 0.0f;
    // the same, smoothed (MPE-Glaettung): what the modulation sources read (advanceModulation; a note's
    // channel starts from its own values when it strikes)
    std::array<float, 16> sBend{}, sPress{}, sSlide{}, sGlideX{};
    float sLastPress = 0.0f, sLastSlide = 0.0f, sLastChanPress = 0.0f;
    void smoothExpression(const EngineParams &p, double dt) noexcept;
    int tableIndex(int noteId) const noexcept
    {
        return mpeNow || notesNow == &keyboardTable ? (noteId & 127) : noteId;
    } // MPE: one tuning for all channels
    float voicePressure(const Voice &v) const noexcept;
    float voiceSlide(const Voice &v) const noexcept;
    /** Gleiten ueber Pfeifen: the pipes a bent note sounds on, and their weights (per block) */
    void updateGlides(const EngineParams &p);
    /** where a pipe joining a glide starts reading: in phase with the pipe sounding now */
    double alignedStart(const Voice &ref, const Voice &v, double from) const noexcept;
    double alignedRelease(const Voice &v, double target) const noexcept;
    std::array<int, kNumKeys> pitchOrder{}; // the pipe slots from low to high
    std::array<int, kNumKeys> pitchRank{};  // ... and each slot's place in that order

public:
    /** (message thread) the rule a stop's notes take their places by (Helix, Erzeuger-Gitter; type -1: none) */
    void setNotePlaceRule(int stop, const NotePlaceRule &r)
    {
        const juce::SpinLock::ScopedLockType sl(placeLock);
        placeRules[(size_t)juce::jlimit(0, kNumStops - 1, stop)] = r;
    }
    /** (tests) where the held voice of a free note on a stop is (false: none) */
    bool notePlaceForTest(int noteId, int stop, const EngineParams &p, Pos &out) const noexcept
    {
        for (const auto &v : voices)
            if (v.active && v.held && v.noteId == noteId && v.stop == stop)
            {
                out = currentPosition(v.stop, v.key, p, v.placeOn ? &v.place : nullptr);
                return true;
            }
        return false;
    }
    int notePlacesOnForTest() const noexcept
    {
        int n = 0;
        for (const auto &v : voices)
            n += v.active && v.held && v.placeOn ? 1 : 0;
        return n;
    }

private:
    std::array<NotePlaceRule, kNumStops> placeRules{};
    juce::SpinLock placeLock;
    int placeTagNow = -1;
    /** a note's offset from the pipe it borrows (startVoice) */
    void setVoicePlace(Voice &v, int stop, int key, int noteId) noexcept;

public:
    /** (tests) the held voices of a free note: how many, on which pipes */
    double posOfVoiceForTest(int noteId, int key) const noexcept
    {
        for (const auto &v : voices)
            if (v.active && v.held && v.noteId == noteId && v.key == key)
                return v.pos;
        return -1.0;
    }
    int heldVoicesOfNote(int noteId, int *keys = nullptr, int maxKeys = 0) const noexcept
    {
        int n = 0;
        for (const auto &v : voices)
            if (v.active && v.held && !v.killing && v.noteId == noteId && (!v.glideOn || v.glideTarget > 0.0f))
            {
                if (keys != nullptr && n < maxKeys)
                    keys[n] = v.key;
                ++n;
            }
        return n;
    }

private:
    /** "Gleiten X" of a note channel (0-based): the LinnStrument's own, else its bend, 5 semitones = 1 */
    /** the finger's way sideways since it struck, -1..1 over 'cells' cells (semitones) */
    float glideXOf(int chIdx, const EngineParams &p, float cells = 5.0f) const noexcept
    {
        if (chIdx < 1 || chIdx > 15)
            return 0.0f;
        // (the LinnStrument's own X comes as -1..1 over 5 cells)
        const float inCells = p.glideXExt ? 5.0f * sGlideX[(size_t)chIdx] : sBend[(size_t)chIdx] * mpeBendCents / 100.0f;
        return juce::jlimit(-1.0f, 1.0f, inCells / cells);
    }
    /** the glide sources of a note (or, without MPE, of the last one) */
    float glideSource(int src, int noteId, const EngineParams &p) const noexcept
    {
        const int ch = mpeNow && noteId >= 128 ? (noteId >> 7) : (lastDownNote >= 128 ? (lastDownNote >> 7) : -1);
        switch (src)
        {
        case srcGlideX:
            return ch >= 0 ? glideXOf(ch, p) : 0.0f;
        case srcGlideX1:
            return ch >= 0 ? glideXOf(ch, p, 1.0f) : 0.0f;
        case srcSlideMid:
            return juce::jlimit(-1.0f, 1.0f, 2.0f * (ch >= 0 ? sSlide[(size_t)ch] : sLastSlide) - 1.0f);
        case srcSlideMoved:
            return juce::jlimit(-1.0f, 1.0f, 2.0f * (ch >= 0 ? sSlide[(size_t)ch] - chSlideStart[(size_t)ch]
                                                             : sLastSlide - lastSlideStart));
        default:
            return 0.0f;
        }
    }
    float voiceBendTarget(const Voice &v) const noexcept
    {
        return mpeNow && v.noteId >= 128 ? chBend[(size_t)(v.noteId >> 7)] * mpeBendCents
                                         : 0.0f; // (channel 1 is the master channel)
    }
    void releaseVoice(Voice &v);
    void freezeVoice(Voice &v);
    void releaseStopKey(int stop, int key, int noteId = -1);
    NoiseVoice *playNoise(const std::vector<NoiseSample> &pool, float gain, const float *gains,
                          int &lastIndex, float send, float tone = 1.0f);
    /** a noise voice for one sample, its gains and the place its reflections and room send come from */
    NoiseVoice *startNoise(const Sample &s, float gain, double rate, const float *gains, Pos where,
                           const float *sendW, float send, float tone);
    /** the key's click (down or up): one sample, part at the console and part at the pipes of the pulled
        stops (Klick ins Anschlagen) - there each pipe's direction and distance, the reflections from them */
    void keyClick(const std::vector<NoiseSample> &pool, float gain, int key, float velocity,
                  const EngineParams &p, int &lastIndex);
    void roomWeights(float az, float *w) const noexcept;
    void spawnSound(const Sample &s, float gain, float tone, double rate, Pos pos, float azVel,
                    float send);
    void schedule(const Scheduled &e);
    void customSounds(int key, float velocity, const EngineParams &p);
    void trackerPath(int key, float velocity, const EngineParams &p);
    void placedGains(NoiseVoice &nv) noexcept;
    void renderLeaks(juce::AudioBuffer<float> &out, int n, const EngineParams &p);
    void renderRoom(juce::AudioBuffer<float> &out, int n, const EngineParams &p);
    struct RoomTail;
    void renderFdn(RoomTail &R, float *const *out, int K, const float *in, int n, float rtL,
                   float rtH, float gainTarget, const RoomParams &r);
    void resetFdn(RoomTail &R) noexcept;
    int allocSlot(int voice, int noiseVoice) noexcept;
    void releaseSlot(int &slot) noexcept;
    /** placeFrom: the room as seen from the listener's usual place, where srcPos is measured from
     * (null = room itself) */
    void updateSlotTaps(ErSlot &s, ErWork &w, Pos srcPos, float base, const EngineParams &p,
                        const RoomParams &room, const RoomParams *placeFrom = nullptr,
                        const Vec3f *fixedSrc = nullptr) noexcept;
    void updateSlotTapsPlan(ErSlot &s, ErWork &w, Pos srcPos, float base, const EngineParams &p,
                            const RoomParams &room, const RoomParams *placeFrom,
                            const Vec3f *fixedSrc) noexcept;
    void renderEchoes(juce::AudioBuffer<float> &out, int n, const EngineParams &p);
    void renderInput(juce::AudioBuffer<float> &out, int n, const EngineParams &p) noexcept;
    void renderVox(juce::AudioBuffer<float> &out, int n, const EngineParams &p) noexcept;
    void followInput(int start, int len, const EngineParams &p) noexcept;
    const std::vector<NoiseSample> &customPool() const noexcept;
    static float clickCurve(float v) noexcept
    {
        return 0.04f + 0.96f * v * std::sqrt(v);
    } // velocity -> level
    float clickTone(float v) const noexcept // velocity -> one-pole coefficient
    {
        const float fc = 900.0f * std::pow(20000.0f / 900.0f, juce::jlimit(0.0f, 1.0f, v * 1.25f));
        return fc >= 19999.0f
                   ? 1.0f
                   : 1.0f - std::exp(-juce::MathConstants<float>::twoPi * fc / (float)sr);
    }
    std::array<float, kNumKeys> keyVelocity{};
    // Verlauf "mit jedem Anschlag neu": the note clock (beats at the tempo, always running), and
    // where it stood when each key and the last key were pressed
    double noteClock = 0.0, lastKeyClock = -1.0e9;
    std::array<double, kNumKeys> keyClock{};
    // a timed path "mit jedem Anschlag neu": every pipe at its own place on it (from its own key press), as the
    // audio thread works it out - the views read it too (pathPerNote: the stop has such a lane now)
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> pathPhase{};
    std::array<std::atomic<bool>, kNumStops> pathPerNote{};
    // the choreography running now (-1 = none): its figure, start (timeSeconds), length, extent
    std::atomic<int> choreoPat{-1};
    std::atomic<double> choreoT0{0.0};
    std::atomic<float> choreoDur{4.0f}, choreoExt{1.0f};
    bool choreoGoWas = false;
    Pos choreoApply(Pos q, int stop, int key) const noexcept;
    Pos choreoAt(Pos q, int stop, int key, float t, int pat) const noexcept;
    // the pipes that are bodies in the Saal dance it too: they fly through the figure around where they were
    // when it started (and come back there)
    std::array<std::array<Vec3f, kNumKeys>, kNumStops> choreoAnchor{};
    std::array<double, kNumStops> choreoAnchorT0{};
public:
    /** a figure for all the pipes, starting now (audio thread: the room keyboard) */
    void triggerChoreo(int pattern, float extent) noexcept;
    /** the view's button: the figure the parameters say (message thread) */
    std::atomic<int> choreoUiCount{0};
    bool choreoRunning() const noexcept { return choreoPat.load(std::memory_order_relaxed) >= 0; }
private:
    int choreoNextPattern = 0;
    float choreoNextTime = 4.0f, choreoNextAmt = 1.0f;
public:
    float pathPhaseShown(int stop, int key) const noexcept { return pathPhase[(size_t)stop][(size_t)key].load(std::memory_order_relaxed); }
private:
    // every pipe's own turn (Drehung), degrees: it goes on between its notes, so a pipe starts
    // where it stood (and the 3D Saal shows it turning); a sounding voice carries it on, else it
    // turns at its stop's speed. faceVoice: a voice carried it in the last slice
    std::array<std::array<double, kNumKeys>, kNumStops> pipeTurn{};
    std::array<std::array<uint8_t, kNumKeys>, kNumStops> faceVoice{};
    double noteBeatsOf(int key, const EngineParams &p) const noexcept
    {
        return p.noteClock - keyClock[(size_t)juce::jlimit(0, kNumKeys - 1, key)];
    }
    std::array<int, kNumKeys>
        keySource{}; // which recorded pipe a key plays (step tunings), from the last params
    void gainsFor(Pos pos, float *out) const noexcept;
    void renderRange(juce::AudioBuffer<float> &out, int start, int end, int blockLen,
                     const EngineParams &p);
    void updateVoiceSpatial(Voice &v, const EngineParams &p, double blockSeconds) noexcept;
    /** beats between the sounding pipes (motion "Schwebung", source "Schwebung") and the difference
     * tones that go with them */
    void updateBeats(const EngineParams &p, double blockSeconds) noexcept;
    void renderGhosts(float *const *outs, int start, int n, float inv) noexcept;
    // a stop's settings with this pipe's own modulation on top (exact copies when nothing is routed
    // there)
    static PipeSoundParams pipeSndFor(const PipeSoundParams &b, const Voice &v) noexcept;
    static GlitchParams glitchFor(const GlitchParams &b, const Voice &v) noexcept;
    static CloudParams cloudFor(const CloudParams &b, const Voice &v) noexcept;
    /** 4-point cubic Hermite (inline: it runs for every pipe at every sample) */
#if defined(_MSC_VER)
    static __forceinline float readSample(const float *d, int len, double pos) noexcept
#else
    static inline __attribute__((always_inline)) float readSample(const float *d, int len, double pos) noexcept
#endif
    {
        const int i = (int)pos;
        const float f = (float)(pos - i);
        float xm1, x0, x1, x2;
        if (i >= 1 && i + 2 < len)
        {
            xm1 = d[i - 1];
            x0 = d[i];
            x1 = d[i + 1];
            x2 = d[i + 2];
        } // (almost always)
        else
        {
            auto at = [d, len](int j) { return (j >= 0 && j < len) ? d[j] : 0.0f; };
            xm1 = at(i - 1);
            x0 = at(i);
            x1 = at(i + 1);
            x2 = at(i + 2);
        }
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * f + c2) * f + c1) * f + x0;
    }
    void advanceModulation(const EngineParams &p, double dt) noexcept;
    float voiceSource(const Voice &v, int src, const EngineParams &p) const noexcept;
    float grainSample(Voice &v, double rate, float smear) noexcept;

    std::shared_ptr<const SampleLibrary> library;
    std::vector<Voice> voices;
    std::vector<NoiseVoice> noise;
    std::array<bool, kNumKeys> keyHeld{}, keySustained{};
    bool sustainPedal = false;
    std::array<bool, kNumStops> lastStopOn{};
    bool firstBlock = true;
    /** positions/gains are updated every kSubBlock samples so fast motion (up to 10 Hz) stays
     * smooth */
    static constexpr int kSubBlock = 64;
    void processChunk(juce::AudioBuffer<float> &out, const juce::MidiBuffer &midi,
                      const EngineParams &p);
    juce::MidiBuffer chunkMidi;
    ModHook *modHook = nullptr;
    std::array<double, kNumLfos> lfoPhase{};
    std::array<EnvState, kNumEnvs> globalEnv{};
    std::array<float, kNumSources> globalSrc{};
    bool globalTrig = false;
    // audio input
    const float *inPtr[2]{};
    int inLen = 0;
    static constexpr int kInRingBits = 17,
                         kInRing = 1 << kInRingBits; // delay by distance (Doppler), up to ~1.4 s
    std::vector<float> inRing;                       // [2][kInRing]
    uint32_t inClock = 0;
    struct InSrc
    {
        std::array<float, kMaxAmbiChannels> g0{}, g1{};
        float send0 = 0.0f, send1 = 0.0f, sendAz0 = 0.0f, sendAz1 = 0.0f;
        float d0 = 0.0f, d1 = 0.0f, lp = 0.0f, airA = 1.0f;
        Pos pos;
        int erSlot = -1;
        bool fresh = true;
    };
    std::array<InSrc, 2> inSrc{};
    // Vox humana: one more source like the input (early-reflection slots mark it as input kVoxInput)
    static constexpr int kVoxInput = 2; // (its sources are inputs kVoxInput .. kVoxInput + 8)
    std::array<const float *, kVoxSources> voxPtr{};
    int voxChannels = 0, voxLen = 0;
    std::array<InSrc, kVoxSources> voxSrc{};
    bool voxRunning = false;
    float voxLevelSm = 0.0f;
    double voxPhase = 0.0;
    // Glocken (OrganModal.cpp): struck notes made of modes, every one its own source like the input
    static constexpr int kModalVoices = 48, kModalModes = 24; // (modes: split pairs counted twice)
    static constexpr int kModalInput = kVoxInput + kVoxSources; // early-reflection slots: inputs from here
    struct ModalVoice
    {
        bool on = false, held = false, pedal = false, damped = false;
        int noteId = 0, ch = 1, key = 0, stop = 0, room = 0;
        int startAt = -1;   // the sample of this sub-block it is struck at (-1 = struck already)
        int numModes = 0, fullModes = 0;
        // complex one-pole resonators (z = z * p + x): retuned while ringing without a jump
        std::array<float, kModalModes> zr{}, zi{}, pr{}, pi{}, rad{}, amp{}, w{}, env{};
        std::array<uint8_t, kModalModes> grp{};
        int exN = 0, exPos = 0;
        float exGain = 0.0f, noiseGain = 0.0f, noiseLp = 0.0f, noiseA = 1.0f;
        double hz = 0.0;     // the note's pitch (without bend)
        float bendNow = 0.0f; // cents the modes are tuned to now
        float peak = 0.0f;
        int age = 0, posTick = 0;
        InSrc src;           // the note's place (and the main group's sends, reflections)
        std::array<std::array<float, kMaxAmbiChannels>, 2> sg0{}, sg1{}; // spread: the side groups
        std::array<float, 3> air{};
    };
    std::array<ModalVoice, kModalVoices> modalVoices{};
    XorShift modalRng{90210u}; // (its own: the pipes' random sequence stays as it was)
    int midiAtNow = 0;         // the sample of the sub-block the MIDI event being handled is at
    bool modalRunning = false;
    void modalNoteOn(const juce::MidiMessage &m, const EngineParams &p) noexcept;
    void modalNoteOff(int noteId, const EngineParams &p) noexcept;
    void modalDamp(ModalVoice &v, const EngineParams &p) noexcept;
    void modalTune(ModalVoice &v, float cents) noexcept;
    Pos modalPlace(const ModalVoice &v, const EngineParams &p) const noexcept;
    void renderModal(juce::AudioBuffer<float> &out, int n, const EngineParams &p) noexcept;

public:
    /** (tests, display) how many Glocken notes ring now */
    int modalVoicesActive() const noexcept
    {
        int c = 0;
        for (const auto &v : modalVoices)
            c += v.on ? 1 : 0;
        return c;
    }
    /** (tests) the wind supply's pressure (0..1), and as the held pipe of (stop, key) gets it (-1:
        none) */
    float windSupplyNow() const noexcept { return supplyP; }
    /** the last MPE / aftertouch pressure and slide (CC 74) that came in (tests) */
    float lastPressNow() const noexcept { return lastPress; }
    float lastSlideNow() const noexcept { return lastSlide; }
    float pipeSupplyNow(int stop, int key) const noexcept
    {
        for (const auto &v : voices)
            if (v.active && v.held && v.stop == stop && v.key == key)
                return v.supplyW;
        return -1.0f;
    }

private:
    float inGate = 0.0f, inLevelSm = 0.0f, inEnv = 0.0f, inFollowVal = 0.0f;
    double inSpin = 0.0;
    bool inRunning = false;
    int inDrain = -1;
    // Lucier mode
    TailConvolver lucier;
    std::vector<float> lucIn, lucWet;
    float lucDry = 1.0f, lucWetGain = 0.0f;
    float lucInEnv = 0.0f, lucOutEnv = 0.0f,
          lucAgc = 1.0f; // the resonances follow the organ's loudness
    int lucRing = 0;
    bool lucRunning = false;
    void renderLucier(juce::AudioBuffer<float> &out, int n, const EngineParams &p) noexcept;
    float lastKeyPos = 0.0f, lastRandom = 0.0f, modWheel = 0.0f, lastVelocity = 0.0f,
          pitchWheel = 0.0f;
    ModParams lastMod;
    bool haveLastMod = false;
    int roomOffset = 0;
    double sr = 48000.0;
    int maxBlock = 512;
    int usedChannels = 2;
    int order = 0; // 0 = stereo
    uint32_t ageCounter = 0;
    XorShift rng{4711};
    int lastDown = -1, lastUp = -1, lastPull = -1;
    int lastDownKey = -1; // the key struck last (the Tonnetz walker starts there)
    int lastDownNote = -1; // free tuning: the note (channel * 128 + MIDI note) struck last
    std::vector<float> scratch, scratchRamp,
        hidBuf; // hidBuf: the direct sound of a pipe heard around a corner (and its ramp)
    std::array<std::vector<float>, kMaxRoomSends> roomSend;
    int roomSends = 1;                             // used this block: 2 * roomHarmonics + 1
    std::array<float, kMaxRoomSends> noiseRoomW{}; // room weights of the click / pull sounds

    // effects
    std::array<Scheduled, 512> scheduled{};
    int numScheduled = 0;
    std::array<Leak, 8> leaks{};
    std::array<Leak, kNumStops * 2> stopLeaks{}; // each stop's own two, at its pipes
    std::array<Leak, kNumStops> chests{};          // the wind chest under each stop's pipes
    std::vector<float> echoBuf, fxScratch;
    int echoWrite = 0;
    double echoDelay = -1.0; // smoothed delay (samples)
    std::array<float, 8> echoLp{};
    double partRot = 0.0; // rotation of the upper partials (deg)
    float distAmountNow = 0.7f, chunkSeconds = 0.0f;
    float *const *tailBus = nullptr; // see setTailBus
    bool roomFollowNow = true;
    float roomBaseAzNow = 0.0f;
    const std::vector<NoiseSample> noSounds;
    int lastCustom = -1;

    // simulated rooms: the late reverb of every room (convolution with a ray-traced response, or a
    // feedback delay network)
    static constexpr int kFdnLines = 16, kFdnBits = 16, kFdnLen = 1 << kFdnBits;
    struct RoomTail
    {
        TailConvolver tail; // late reverb (ray-traced, synthesised, convolved)
        float tailGain = 0.0f;
        bool tailWasOn = false;
        // the other late reverb: a 16-line feedback delay network (decay from the ray tracer)
        std::vector<float> fdnBuf, fdnPre; // [line][kFdnLen], input pre-delay
        uint32_t fdnPos = 0;
        std::array<float, kFdnLines> fdnDelay{}, fdnLp{}, fdnGL{}, fdnGH{};
        std::array<std::array<float, kMaxAmbiChannels>, kFdnLines> fdnEnc{};
        float fdnPreDelay = -1.0f, fdnGain = 0.0f, fdnLevelLast = 0.0f;
        double tailEnergy = 0.0; // (the 3D Saal's fog: the late energy, see tailLevelNow)
        std::array<float, kFdnLines> fdnModC{}, fdnModS{};
        int fdnEncOrder = -1;
        // switching between the two: the one switched off rings out on its own (input silent)
        int convRingOut = 0, fdnRingOut = 0, lastTailModel = 0;
        std::vector<float> send; // rooms 1..3: the sources in this room (room 0 = all others)
        bool running = false;
        bool wasUsed = false; // a source played into it in the last block
        int idleLeft = 0;     // unused: samples until what it holds has rung out
    };
    std::array<RoomTail, kNumRooms> rt;
    std::array<std::array<float, kFdnLines>, kFdnLines>
        fdnMatrix{}; // random orthogonal mixing matrix
    std::array<float, kFdnLines> fdnModStepC{},
        fdnModStepS{}; // slow delay modulation (phasor steps)
    std::vector<float> zeroIn, room0In;

    // ---- how the pipes radiate, and the room keyboard's walls and the doors
    // Ausdehnung: the part of a pipe's direct sound that surrounds the listener goes into one
    // shared mono field, decorrelated into every channel by sparse noise filters (velvet noise, a
    // few hundredths of a second), at the levels of an even, diffuse field
    static constexpr int kDifRing = 8192, kDifTaps = 24;
    std::vector<float> difBus, difRing;
    std::array<std::array<int, kDifTaps>, kMaxAmbiChannels> difPos{};
    std::array<std::array<float, kDifTaps>, kMaxAmbiChannels> difGain{};
    int difW = 0, difLeft = 0, difLen = 0;
    bool difUsed = false;
    void renderDiffuse(float *const *outs, int start, int n) noexcept;
    // ... and twelve fields with a direction (the corners of an icosahedron): a wide pipe's diffuse
    // part stays where the pipe is. Each is heard through four decorrelating filters at four
    // directions around its corner. All around (the field above) only as the Ausdehnung nears 100 %.
    static constexpr int kDirDif = 12, kDirDifParts = 4;
    // the corners' differences are carried up to the 3rd order (16 channels): below that the width
    // suffers (at 2nd order the correlation beside a row rose from 0.22 to 0.54); above it the
    // sharp orders keep the corners' mean (at 5th order the taps cost 16 channels each, not 36)
    static constexpr int kWideChannels = 16;
    static constexpr int kDirDifTaps = kDifTaps; // (fewer taps correlate with the direct sound: W rose 2 dB at 16)
    std::array<std::vector<float>, kDirDif> ddBus, ddRing;
    std::array<std::array<std::array<int, kDirDifTaps>, kDirDifParts>, kDirDif> ddPos{};
    std::array<std::array<std::array<float, kDirDifTaps>, kDirDifParts>, kDirDif> ddGain{};
    std::array<std::array<Pos, kDirDifParts>, kDirDif> ddPart{};
    std::array<std::array<float, 3>, kDirDif> ddVec{};
    std::array<int, kDirDif> ddLeft{};
    std::array<bool, kDirDif> ddUsed{};
    int ddW = 0;
    std::vector<float> wideBuf, ddTmp;
    void renderDirDiffuse(float *const *outs, int start, int n) noexcept;
    /** the wide taps of a voice into the output (and its history kept, always) */
    /** Hauch: adds the pipe's air (noise at its partials, pulsing at f0) to its block */
    void addHauch(Voice &v, const Pipe &pipe, const PipeSoundParams &ps, const PipeModel *pm,
                  float *buf, int n, double rate) noexcept;
    void mixWide(Voice &v, float *const *outs, int start, int n, float inv, const float *x) noexcept;
    /** a pipe's gains (as gainsFor made them) blurred to its Ausdehnung: the higher orders fade
        (a spot growing on the sphere), and the part that becomes diffuse leaves */
    void spreadGains(float width, float *g) const noexcept;
    /** the room keyboard: how much of every surface is still there (1 = all), per room, smoothed */
    std::array<std::array<float, kMaxSurf>, kNumRooms> wallKeep{};
    std::array<bool, kNumRooms> wallsOpen{};
    float roomKeyLevel = 0.0f;
    /** the wall a horizontal ray from the listener meets in this direction (deg, + = left) */
    int wallToward(int room, float azDeg) const noexcept;
    /** the middle of a door in a wall, a little above the floor (room coordinates) */
    Vec3f doorPoint(int room, int wall) const noexcept;
    /** the late reverb with surfaces taken out: how much shorter it rings (low / high band) */
    void openedRt(const RoomParams &rm, const std::array<float, kMaxSurf> &keep, float &fLow,
                  float &fHigh) const noexcept;
    /** a slot's taps for this slice: the pattern turned to the facing, and the surfaces taken out
        (both on top of the taps' own gains, without new geometry) */
    void applyTapLive(ErSlot &s, int room, float face, float pat, bool wasFresh) noexcept;
    // doors: the Saal each door leads into now (it changes only once the door is shut), how far
    // open, and scratch for what goes through: [room][sample], [room][channel][sample]
    std::array<int, kNumRooms> doorToNow{-1, -1, -1, -1};
    std::array<float, kNumRooms> doorOpenSm{};
    static constexpr int kDoorCap = kSubBlock + 16;
    std::vector<float> doorIn, doorOut;
    // notes to single pipes
    uint32_t spreadCounter = 0;
    int lastSpreadStop = -1;
    int spreadStopFor(int key, const EngineParams &p) noexcept;
    // the stop arpeggio (key mode): which stops the held chord sounds on now
    bool arpChord = false;
    double arpBeats = 0.0;
    double arpIdle = 0.0; // how long no key has been held (s)
    int arpStepNow = -1;
    std::array<bool, kNumStops> arpIn{};
    std::array<float, kNumStops> arpRank{};
    std::array<int, kNumKeys> keySpreadStop{};
    // the modulation sources "Arpeggio Ton" / "Arpeggio Register": the note arpeggio's step of each key
    // (from the processor's table, see setArpNotePos), the step at which each stop came in
    std::array<float, 16 * 128> arpNoteTable{};
    float pendingArpNote = 0.0f, lastArpNote = 0.0f;
    std::array<float, kNumKeys> keyArpNote{};
    std::array<float, kNumStops> arpEnter{};
    // the stop arpeggio by wind: each stop's share of its wind now (1 = as set), and whether its pipes are
    // already sounding on the held keys
    std::array<float, kNumStops> arpWindStop = [] {
        std::array<float, kNumStops> a{};
        a.fill(1.0f);
        return a;
    }();
    std::array<bool, kNumStops> arpVoiced{};
    float arpCyclePos(int step, const EngineParams &p) const noexcept;
    void arpShuffle() noexcept;
    std::array<bool, kNumStops> arpSetFor(int step, const EngineParams &p) const noexcept;
    void stepStopArp(const EngineParams &p, double seconds) noexcept;
    // the arpeggiators (OrganLanes.cpp): the keys held in the order they were struck, where each one is
    struct LaneKey
    {
        int key = 0, noteId = -1;
        float vel = 0.8f;
    };
    std::array<LaneKey, 128> laneKeys{};
    int laneKeyCount = 0;
    struct LaneRun
    {
        bool running = false;
        double beats = 0.0, next = 0.0, off = -1.0; // beats since its first step, the next step, the notes letting go
        int step = 0, note = 0, lastRandom = -1;
    };
    std::array<LaneRun, 3> laneRun{};
    std::array<int8_t, kNumStops> laneWas{}; // the arpeggiator each stop was in (0: it played the keys)
    juce::Random laneRandom;
    /** the stop belongs to an arpeggiator that is on: the keys do not strike it themselves */
    static bool laneOwns(int stop, const EngineParams &p) noexcept
    {
        const int l = p.stopLane[(size_t)stop];
        return l >= 1 && l <= 3 && p.lanes[(size_t)(l - 1)].mode > 0;
    }
    void laneKeyDown(int key, int noteId, float vel) noexcept;
    void laneKeyUp(int key, int noteId) noexcept;
    void releaseLane(int lane, int stop = -1) noexcept;
    void laneStep(int lane, const EngineParams &p);
    void stepLanes(const EngineParams &p, double seconds);

public:
    /** (the tests) held voices of a stop struck by an arpeggiator (1..3) or by the keys (0) */
    int laneVoicesForTest(int lane, int stop) const noexcept
    {
        int n = 0;
        for (const auto &v : voices)
            n += v.active && v.held && v.previewRemain < 0 && v.lane == lane && v.stop == stop ? 1 : 0;
        return n;
    }
    std::atomic<int> arpShownStep{-1}; // the step it is on (-1: no chord held), for the console
    /** the note arpeggio (processor, audio thread, before process): where in its cycle the note it strikes
        is, -1..1; arpNoteOn says whether the table counts this block */
    void setArpNotePos(int channel, int note, float pos) noexcept
    {
        arpNoteTable[(size_t)((juce::jlimit(1, 16, channel) - 1) * 128 + (note & 127))] = pos;
    }
    bool arpNoteOn = false;
    static double arpStepBeats(int rate) noexcept;
    /** the stops that have a voice held as a key now (not dying away), as bits: the tests */
    uint32_t stopsHeldNow() const noexcept;

private:
    std::vector<ErSlot> erSlots;
    std::array<std::array<FloorPlan, 2>, kNumRooms> drawnPlans{};
    std::array<std::atomic<int>, kNumRooms> drawnPlanActive{};
    std::vector<float> erRing; // [slot][kErRing]
    uint32_t erClock = 0;
    // drawn paths, double-buffered (the writer fills the inactive one, then flips)
    std::array<std::array<MotionPath, 2>, kNumStops> paths{};
    std::array<std::atomic<int>, kNumStops> pathActive{};
    std::array<double, kNumStops> phasePrev{},
        phaseNow{}; // motion phase at the start / end of this block
    void hardJumpGains(const Voice &v, const EngineParams &p, double phase, float *g,
                       float *gh) const noexcept;
    bool roomOnNow = false;
    float consoleAzNow = 0.0f, consoleElNow = -10.0f;

    // wind + tremulant (shared by all pipes: one wind chest)
    // the blower's recording is a loop of a few seconds: heard on its own it would repeat audibly, so the
    // playhead wanders - every second or so it fades over to another place of the loop
    double windPos = 0.0, windNext = 0.0;
    int windHold = 0, windFadeLeft = 0; // samples until the next change of place / of the crossfade left
    XorShift windRng{0x6d6f746fu};      // (its own: the pipes' random numbers do not depend on the motor)
    float windGain = 0.0f;
    double gustPhase = 0.0, tremPhase = 0.0;
    std::vector<float> gust, trem; // one value per 16 samples

    // ---- living organ (OrganLive.cpp)
    void updateLive(const EngineParams &p, double blockSeconds) noexcept;
    void renderLive(float *const *outs, int n, const EngineParams &p) noexcept;

    // ---- room motion: the bodies (OrganBodies.cpp)
    struct Body
    {
        float x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0, rest = 0;
        float hx = 0, hy = 0, hz = 0; // where it rests ("Schweben" comes back to it)
        float ox = 0, oy = 0, oz = 0; // its place in the organ (where it started: "call home")
        float pushed = 0;             // s: the player has just moved it - it knocks whatever "Aufprall" says
        // shaped rooms: how far the nearest wall is at least (measured when it was last looked for,
        // less the way gone since): while that is more than the margin, no wall needs to be asked
        float clear = 0;
        // a loaded model: how far it may go before the model's triangles must be asked (the same
        // idea), whether it stands on one of the model's floors, whether it started inside a solid
        // (then it passes through until it is out)
        float meshClear = 0;
        bool meshGround = false, meshInside = false;
        bool loose = false;           // thrown ("Schweben"): it stays where it comes to rest
        float tx = 0, ty = 0, tz = 0, going = 0; // arranged: flying to (tx, ty, tz) for at most 'going' s more
        XorShift rng{1};
    };
    std::array<std::array<Body, kNumKeys>, kNumStops> bodies{};
    std::array<int, kNumStops> bodyMode{}; // the mode the bodies move in (-1 = none yet)
    std::array<PlanGeo, kNumStops> bodyGeoWas{}; // the walls the bodies' 'clear' was measured in
    std::array<int, kNumStops> bodyRoomWas{};
    int64_t bodySamples = 0; // samples since the room modes started: the steps are counted from it
                             // (the same paths at every block size)
    uint32_t bodyStepCount = 0;
    void stepBodies(const EngineParams &p, double blockSeconds) noexcept;
    // Selbstspiel: knocks that become notes
    struct SelfNote
    {
        int stop = 0, key = 0;
        float speed = 0.0f;
    };
    static constexpr int kMaxSelf = 24;
    std::array<SelfNote, kMaxSelf> selfQueue{};
    int numSelf = 0;
    std::array<std::array<float, kNumKeys>, kNumStops> selfWait{}; // s until a pipe may play again
    bool selfWaiting = false;
    void startSelfVoices(const EngineParams &p, double blockSeconds) noexcept;
    // Wachsen & Brechen
    bool lenOff = false; // some pipe is not of its own length
    void stepGrowth(const EngineParams &p, double blockSeconds) noexcept;
    // Fluestern
    std::vector<float> nearL, nearR;
    bool nearUsed = false;
    // Unmoeglicher Raum
    std::array<float, kNumRooms> tailScaleSm = {1.0f, 1.0f, 1.0f, 1.0f}, wallGainNow = {1.0f, 1.0f, 1.0f, 1.0f};
    // impacts: queued by the bodies, played by a few voices (a knock, the struck pipe ringing)
    struct ImpactEvent
    {
        float x = 0, y = 0, z = 0, speed = 0, absorb = 0, high = 0;
        int stop = 0, key = 0, room = 0;
        bool floor = false;
        float level = -1.0f; // < 0: as loud as "Aufprall" says
        bool struck = false; // knocked by the player's hand: no wall thumps
    };
    // the player's actions
    // the player's second hand (Act::Carry; the first is grabStop ... in PlayerIn): audio thread
    struct { int stop = -1, key = -1; Vec3f at; float left = 0.0f; } hand2;
    struct ActCmd
    {
        Act act = Act::Clap;
        int stop = -1, key = -1;
        Vec3f v;
        float amount = 1.0f;
    };
    juce::AbstractFifo actFifo{128};
    std::array<ActCmd, 128> actQueue{};
  public:
    // takes: the acts drained this block (actTapOn: record them), the go-places of each Arrange
    bool actTapOn = false;
    int actTapN = 0, goTapN = 0;
    std::array<ActCmd, kTapActs> actTap{};
    std::array<int, kTapActs> actTapGos{}; // how many of goTap belong to each act
    std::array<TapGo, kTapGos> goTap{};
  private:
    float homing = 0.0f; // s left of the flight home
    float whirlLeft = 0.0f, whirlAmt = 1.0f; // s left of a whirlwind, and how strong
    Vec3f whirlAt;
    /** the sounds the player makes itself: the clap, the burst of the shockwave */
    struct Burst
    {
        bool on = false;
        int type = 0, pos = 0, len = 0; // 0 = clap, 1 = shockwave, 2 = probe noise, 3 = probe tone, 4 = probe pipe
        float gain = 0, low = 0, band = 0, lp = 0;
        double phase = 0;
        bool placed = false;                       // someone else's clap: at its place, not at the ears
        float hz = 0.0f;                           // (the probe tone)
        // the probe: it follows probeAz / probeEl (gains glide from gPrev), a real pipe's sample, the fade
        // when it is stopped
        bool follow = false;
        std::array<float, kMaxAmbiChannels> gPrev{};
        const float *pd = nullptr;
        const SampleLibrary *plib = nullptr;
        int plen = 0, loopS = -1, loopE = -1, stopSerial = 0, fadeLeft = -1;
        double ppos = 0.0, prate = 1.0;
        std::array<float, kMaxAmbiChannels> g{};   // (placed: the direction's gains, with the distance)
        float send = 0;
    };
    std::array<Burst, 4> bursts{};
    void handleActs(const EngineParams &p) noexcept;
    void renderBursts(float *const *outs, int n) noexcept;
    static constexpr int kMaxImpactEvents = 24, kNumImpactVoices = 32, kImpactModes = 5;
    std::array<ImpactEvent, kMaxImpactEvents> impactQueue{};
    std::array<uint64_t, kNumStops> bowedMask{}; // Konzert, the listener: pipes sounded by the player's hand
    std::array<ActCmd, 16> remoteActs{};          // Konzert, the listener: claps / bursts (audio thread)
    int numRemoteActs = 0;
    int numImpacts = 0;
    struct ImpactVoice
    {
        bool on = false;
        int exN = 0, exPos = 0; // the contact: a raised-cosine pulse of exN samples
        float exGain = 0, noiseGain = 0, noiseLp = 0, noiseA = 0;
        float thud = 0, thudLp = 0, thudA = 0, thudDec = 0;
        std::array<float, kImpactModes> b1{}, b2{}, y1{}, y2{}, gm{};
        float level = 0, levelDec = 0; // a rough envelope (for stealing and for ending)
        int age = 0, life = 0;
        std::array<float, kMaxAmbiChannels> g{};
        float send = 0;
    };
    std::array<ImpactVoice, kNumImpactVoices> impactVoices{};
    XorShift impactRng{4711u};
    void queueImpact(const ImpactEvent &e) noexcept;
    void startImpact(const ImpactEvent &e, const EngineParams &p) noexcept;
    void renderImpacts(float *const *outs, int n, const EngineParams &p) noexcept;
    void updateSympathy(const EngineParams &p) noexcept;
    void updatePure(const EngineParams &p, double blockSeconds) noexcept;
    void stepWalker(const EngineParams &p, int numSamples);
    Pos heardFrom(Pos pos) const noexcept;
    float pipeHzIdeal(int stop, int key, const EngineParams &p) const noexcept;
    float bellowsP = 1.0f, bellowsV = 1.0f;
    // the wind supply (on / off): the reservoir behind the blower, its pressure, the blower's speed,
    // and the pressure the pipes get (bellows x supply)
    float supplyV = 1.0f, supplyP = 1.0f, motorRun = 1.0f, windP = 1.0f;
    bool bellowsRising = false;
    double treadPhase = 0.0, treadTone = 0.0, treadLast = -1.0e18;
    float treadEnv = 0.0f, treadLp = 0.0f, treadLp2 = 0.0f;
    float treadAtk1 = 0.0f, treadAtk2 = 0.0f; // the thump's level, rising over a few ms (no click)
    float walkX = 0.0f, walkY = 0.0f;
    float walkZ = 0.0f; // the listener's height above standing (3D view)
    // the room model of Saal 1 (line of sight), and how many searches a block may still do
    std::shared_ptr<const MeshAcoustics> meshShared, meshNow;
    std::shared_ptr<const MeshAcoustics> bodyMeshShared, bodyMeshNow;
    uint32_t bodyMeshSerial = 0; // the model the bodies' meshClear / meshInside were found in
    bool meshOn = false;
    mutable int meshBudget = 0;
    // the player (the walked listener) as the flying pipes feel it: place and speed per room
    std::array<Vec3f, kNumRooms> playerPos{}, playerVel{};
    std::array<bool, kNumRooms> playerOk{};
    std::array<Vec3f, kMaxPeople> personPrev{}, personVel{}; // (audio thread: the chosen people's speed)
    std::array<bool, kMaxPeople> personOk{};
    double walkPhase = 0.0;
    bool liveWalk = false;
    std::array<RoomParams, kNumRooms> roomsEr{}; // the rooms as the walking listener stands in them
    // ... and what every pipe needs of them, worked out once when they are set (not again for every
    // pipe in every slice): where the listener is, and the walls of a shaped room
    std::array<Vec3f, kNumRooms> erListener{};
    // (the same for every pipe of a slice: worked out when the slice's length changes)
    double spatialDt = -1.0;
    float spatialLenK = 0.0f, spatialCrk = 1.0f;
    std::array<PlanGeo, kNumRooms> erGeo{};
    std::array<Vec3f, kNumRooms>
        walkSlid{}; // where the listener stands in a shaped room (slid along its walls)
    std::array<bool, kNumRooms> walkSlidOk{};
    // line of sight: in a plan that is not convex a walking listener can lose sight of a pipe
    // (heard around the corner)
    std::array<PlanGeo, kNumRooms> occGeo{};
    std::array<PlanCorners, kNumRooms> occCorners{};
    std::array<bool, kNumRooms> occOn{}, planOn{};
    std::array<RoomParams, kNumRooms> occUsual{}; // the room with the listener at the usual place
                                                  // (where the pipes are placed from)
    std::array<Vec3f, kNumRooms> occL{};          // the walked listener in it
    int occCount = 0;
    /** the pipe at 'home' (as placed from the listener's usual place) heard from where the listener
       stands: false if nothing is in the way; else where it is heard from and how much is lost */
    /** body: the pipe's own place in the room (room motion), else it is placed from "home" */
    int aroundCorner(int room, Pos home, Pos &heard, float &lossDb, float &cutoffHz,
                     const Vec3f *body = nullptr, Voice::MeshOcc *cache = nullptr)
        const noexcept; // 0 = not walking in a shaped room, 1 = in sight, 2 = around a corner
    // sympathetic pipes
    static constexpr int kSymp = 16;
    struct Symp
    {
        bool on = false, seen = false;
        int stop = 0, key = 0;
        float b1 = 0.0f, b2 = 0.0f, gain = 0.0f, gainT = 0.0f, y1 = 0.0f, y2 = 0.0f, hz = 0.0f,
              send = 0.0f;
        std::array<float, kMaxAmbiChannels> g0{}, g1{};
    };
    std::array<Symp, kSymp> symps{};
    std::vector<float> sympBus; // what the silent pipes hear: all sounding pipes (mono)
    int sympTick = 0;
    bool sympBusOn = false;
    // adaptive tuning
    uint64_t pureHash = 0;
    // Tonnetz walker
    struct NetNote
    {
        int key = -1, left = 0;
        int note = -1; // free tuning: the note it plays on that pipe (-1: the key itself)
    };
    std::array<NetNote, 8> netNotes{};
    // (in free tuning the walk goes through MIDI notes: netSeed / netPrev are then note ids)
    double netPhase = 0.0, netLastStep = -1.0e18;
    int netA = 0, netB = 0, netStep = 0, netSeed = -1, netPrev = -1, netLastDir = -1;
    uint64_t netHeld = 0; // the keys the player holds (not the walker's own)
    bool netRunning = false;
    XorShift netRng{0x7e77};

    // sum-mode degradation
    DegradeState sumDeg{99};
    // ---- the sound of the pipe (Ansprache, Abriss, upper partials) and glitches: this block's
    // settings,
    //      for the places that have no params at hand (voice start, release)
    std::array<PipeSoundParams, kNumStops> pipeSndNow{};
    std::array<int, kNumStops> pipeSourceNow{};
    // Modell: the built pipes, all voices of a block at once (192 slots, made in prepare: ~15 MB)
    std::unique_ptr<WaveguideBank> wgBank;
    void renderWaveguides(int n) noexcept;
    GlitchParams glitchNow;
    void setupResonators(NoiseVoice &nv, int key, float velocity, const EngineParams &p) noexcept;
    // ---- spatial degradation
    SpaceEroder eroder;
    int gridN = 0; // direction grid (0 = off)
    std::array<float, 64> gridX{}, gridY{}, gridZ{}, gridAz{}, gridEl{};
    void updateGrid(float amount) noexcept;
    // ---- grain cloud: a pool of sound histories (rings) and of grains
    static constexpr int kCloudRings = 64, kCloudGrains = 256;
    struct CloudGrain
    {
        bool on = false, dying = false;
        int ring = -1, len = 0, age = 0;
        uint32_t rp = 0, owner = 0;
        float fade = 1.0f;
        float ratio = 1.0f, frac = 0.0f; // pitch: source samples per output sample, and where between two
        float att = 0.5f, dec = 0.5f;    // the window's rise and fall (0.5 / 0.5 = Hann)
        std::array<float, kMaxAmbiChannels> g{};
        // into the room as the pipe goes there: the late reverb (send, its direction, the stop's
        // room) and the pipe's early reflections (its slot, the grain's level against the pipe)
        float send = 0.0f, sendAz = 0.0f, erAmp = 0.0f;
        int room = 0, erSlot = -1;
    };
    std::vector<float> cloudData;
    int ringSize = 0;
    uint32_t ringMask = 0;
    std::array<uint32_t, kCloudRings> ringPos{},
        ringOwner{}; // owner = the voice's age stamp (0 = free)
    std::array<int, kCloudRings> ringRefs{};
    std::array<CloudGrain, kCloudGrains> grains{};
    XorShift cloudRng{0xc10d};
    int cloudGrainsActive = 0;
    void cloudWrite(Voice &v, const float *buf, const float *bufH, int n,
                    const EngineParams &p) noexcept;
    void renderCloud(float *const *outs, int start, int n) noexcept;

public:
    /** Doppelbelichtung and Belichtung on the finished field (the processor calls it after the
     * room, before Raumverfall) */
    void applyPhotoFx(float *const *ch, int outputMode, int n, const EngineParams &p) noexcept;
    /** "Schwebung" motion: how far every pipe has turned so far (degrees) */
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> beatTurn;
    // Zittern: every sounding pipe's sway now (degrees: azimuth, elevation; the flying ones as metres from it)
    std::array<std::array<std::atomic<float>, kNumKeys>, kNumStops> swayAz, swayEl;
    std::array<std::array<float, kNumKeys>, kNumStops> swayPhase{};
    // Harmonie: the pull of the others on every flying pipe (m/s^2), from the last block's pairs
    std::array<std::array<Vec3f, kNumKeys>, kNumStops> consAcc{};
    bool consAny = false;
    std::array<std::array<Vec3f, kNumKeys>, kNumStops> swayDone{}; // (the sway already given to each body)
    /** consonance of two pipes from their frequencies: +1 a pure simple interval .. -1 a rough one */
    static float consonance(float f1, float f2) noexcept;
    std::atomic<int> ghostsNow{0};       // difference tones sounding (for tests / display)
    std::atomic<float> beatMaxNow{0.0f}; // fastest beat right now (Hz)
    std::atomic<float> devMaxNow{0.0f};  // ratio mode: the largest deviation right now (cents)
private:
    struct Ghost
    {
        bool on = false;
        uint32_t ageA = 0, ageB = 0; // the pair (voice age stamps)
        float hz = 0.0f, hzT = 0.0f, amp = 0.0f, ampT = 0.0f;
        double ph = 0.0;
        bool seen = false;
        std::array<float, kMaxAmbiChannels> g0{}, g1{};
    };
    static constexpr int kGhosts = 12;
    std::array<Ghost, kGhosts> ghosts{};
    DoubleExposure dexFx;
    LongExposure expoFx;
    DispersionBank iceHi, iceLo;
    bool iceWasOn = false;
    std::vector<float> iceBus; // early reflections collected for the dispersion (16 + 4 channels)
    std::array<float, kMaxOutChannels> sumHeld{}, sumEnv{};
    float masterSmoothed = 1.0f;

    // preview FIFO (UI -> audio)
    juce::AbstractFifo previewFifo{32};
    std::array<std::pair<int, int>, 32> previewQueue{};

  public:
    struct World
    {
        std::array<std::array<Body, kNumKeys>, kNumStops> bodies{};
        std::array<int, kNumStops> bodyMode{};
        std::array<uint8_t, kNumStops> bodyOn{};
        std::array<PlanGeo, kNumStops> bodyGeoWas{};
        std::array<int, kNumStops> bodyRoomWas{};
        int64_t bodySamples = 0;
        uint32_t bodyStepCount = 0;
        std::array<Vec3f, kNumRooms> playerPos{}, playerVel{}, erListener{};
        std::array<uint8_t, kNumRooms> playerOk{};
        float homing = 0, whirlLeft = 0, whirlAmt = 1;
        Vec3f whirlAt{};
        float walkX = 0, walkY = 0, walkZ = 0;
        double walkPhase = 0;
        std::array<double, kNumStops> motionPhase{};
        std::array<double, kNumLfos> lfoPhase{};
    };
};
} // namespace rysum
