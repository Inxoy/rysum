#pragma once

// "Hex-Tastatur": the layout maths of a hexagonal keyboard and the messages that set up isomorphic
// controllers (Lumatone, LinnStrument). Pure functions only (no graphics, no MIDI ports), so the tests
// can check every byte.
//
// Sources:
// - Layout: Hexatone by Marc Sabat / PLAINSOUND (GPL-3.0, https://github.com/PLAINSOUND/hexatone).
//   A hex at axial coordinates (x, y), x to the right and y down-right, is x * rSteps + y * drSteps scale
//   steps from the centre (Hexatone's keys.js, _deriveHexPitch); pointy-top hexes, screen position and
//   hit test as in its keys-renderer.js; the default tilt of -16.1 degrees is Hexatone's.
// - Lumatone key positions (kLumatoneKeyXY, the board stride (5, 2), board 3 key 26 as the centre key):
//   ported from Hexatone's controllers/lumatone.js and registry.js.
// - Lumatone SysEx: Lumatone Editor (github.com/hsstraub/TerpstraSysEx.2014): LumatoneFirmwareDefinitions.h
//   (CHANGE_KEY_NOTE 0x00, SET_KEY_COLOUR 0x01, answer codes, key types) and TerpstraMidiDriver.cpp
//   (sendKeyFunctionParameters, createExtendedKeyColourSysEx).
// - LinnStrument: its firmware (github.com/rogerlinndesign/linnstrument-firmware): ls_midi.ino (CC 20 column
//   with 0 = the switch column, CC 21 row with 0 = the bottom row, CC 22 colour, NRPN 245 = User Firmware
//   Mode), ls_handleTouches.ino (in User Firmware Mode a cell plays note = column on channel = row + 1),
//   linnstrument-firmware.ino (the colour numbers).
// - LED colours for three screen colours (white key, black key, the 1/1): measured pairs from Hexatone's
//   tuning/color-transfer.js.

#include <juce_core/juce_core.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

namespace rysum::hex
{
using Bytes = std::vector<uint8_t>;

struct Rgb
{
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Rgb &o) const noexcept
    {
        return r == o.r && g == o.g && b == o.b;
    }
    bool operator!=(const Rgb &o) const noexcept
    {
        return !(*this == o);
    }
    uint32_t argb() const noexcept
    {
        return 0xff000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }
    static Rgb fromHex(uint32_t rrggbb) noexcept
    {
        return {(uint8_t)(rrggbb >> 16), (uint8_t)(rrggbb >> 8), (uint8_t)rrggbb};
    }
    juce::String toHex() const
    {
        return juce::String::toHexString((int)(argb() & 0xffffffu)).paddedLeft('0', 6);
    }
};

// ---------------------------------------------------------------------------------------------
// layout
// ---------------------------------------------------------------------------------------------
struct Layout
{
    int rSteps = 2, drSteps = 1; // steps to the right, steps down-right
    int root = 60;               // the MIDI note of the centre hex (0, 0)
};

inline int stepsAt(const Layout &l, int x, int y) noexcept
{
    return x * l.rSteps + y * l.drSteps;
}
/** the MIDI note a hex plays (may be outside 0..127: such a hex is silent) */
inline int noteAt(const Layout &l, int x, int y) noexcept
{
    return l.root + stepsAt(l, x, y);
}
/** the up-right neighbour is (x + 1, y - 1) */
inline int upRightSteps(const Layout &l) noexcept
{
    return l.rSteps - l.drSteps;
}

/** A layout for a tuning whose steps are about stepCents wide: a whole tone (9:8) to the right, a
    diatonic semitone (16:15) down-right, as Hexatone's presets for 12, 19, 31 equal steps; the two step
    counts have no common divisor, so every note of the tuning is on the grid. */
inline std::array<int, 2> defaultSteps(double stepCents) noexcept
{
    if (!(stepCents > 0.5))
        return {2, 1};
    int r = juce::jmax(1, (int)std::lround(203.91 / stepCents));
    int d = juce::jmax(1, (int)std::lround(111.73 / stepCents));
    if (d >= r)
        r = d + 1;
    while (std::gcd(r, d) != 1)
    {
        if (d < r - 1)
            ++d;
        else
            ++r;
    }
    return {r, d};
}

/** Hexatone's default rotation, the tilt of the Lumatone's rows: -atan(1 / (2 sqrt 3)) in degrees */
constexpr double kLumatoneTilt = -16.102113751;

struct Pt
{
    double x = 0.0, y = 0.0;
};

/** the centre of hex (x, y) for pointy-top hexes of circumradius size, before rotation (y grows downwards) */
inline Pt hexToPlane(int x, int y, double size) noexcept
{
    return {size * std::sqrt(3.0) * ((double)x + 0.5 * (double)y), size * 1.5 * (double)y};
}

inline Pt rotate(Pt p, double degrees) noexcept
{
    const double a = degrees * juce::MathConstants<double>::pi / 180.0;
    const double c = std::cos(a), s = std::sin(a);
    return {c * p.x - s * p.y, s * p.x + c * p.y};
}

/** the hex a point (before rotation) lies in: axial rounding, then the nearest centre among the
    neighbours (Hexatone's getHexCoordsAt) */
inline std::array<int, 2> planeToHex(Pt p, double size) noexcept
{
    const double q = (p.x * std::sqrt(3.0) / 3.0 - p.y / 3.0) / size;
    const double r = (p.y * 2.0 / 3.0) / size;
    const int q0 = (int)std::lround(q), r0 = (int)std::lround(r);
    std::array<int, 2> best{q0, r0};
    double bestD = 1e300;
    for (int dq = -1; dq <= 1; ++dq)
        for (int dr = -1; dr <= 1; ++dr)
        {
            const auto c = hexToPlane(q0 + dq, r0 + dr, size);
            const double d = (c.x - p.x) * (c.x - p.x) + (c.y - p.y) * (c.y - p.y);
            if (d < bestD)
            {
                bestD = d;
                best = {q0 + dq, r0 + dr};
            }
        }
    return best;
}

/** for every key of a controller the MIDI channel (1..16) that keeps keys with the same note apart:
    the first key with a note gets channel 1, the next with the same note channel 2, ... (16 at most).
    Notes outside 0..127 get -1. */
inline std::vector<int> duplicateChannels(const std::vector<int> &notes)
{
    std::array<int, 128> seen{};
    std::vector<int> ch(notes.size(), -1);
    for (size_t i = 0; i < notes.size(); ++i)
        if (notes[i] >= 0 && notes[i] < 128)
            ch[i] = juce::jmin(16, ++seen[(size_t)notes[i]]);
    return ch;
}

/** what the page remembers (saved with the project, not with patches) */
struct Settings
{
    int rSteps = 0, drSteps = 0; // 0 = the tuning's standard layout (defaultSteps)
    int root = -1;               // the centre hex's MIDI note, -1 = the tuning's standard
    double size = 30.0;          // hex radius in pixels
    double rotation = -16.102113751;
    int labels = 0;              // 0 name, 1 degree, 2 cents, 3 Hz, 4 none
    int colourPeriod = 0;        // own colours per degree, for a scale of this many degrees
    std::vector<uint32_t> colours; // (rrggbb)
    juce::StringArray names;     // own note names per degree (a Hexatone tuning's), for colourPeriod degrees
    juce::String presetName;     // the Hexatone tuning loaded last ("" = none)
    int colourBase = -1;         // automatic colours drawn from this pitch class (0 = C .. 11 = B), -1 = degree 0
    int device = 0;              // 0 automatic (by port name), 1 none, 2 Lumatone, 3 LinnStrument 128, 4 ... 200
    juce::String port;           // the MIDI output's name ("" = automatic)
    bool autoSend = true;        // send again when the layout or tuning changes
    bool linnGlide = true;       // LinnStrument: a slide bends the note (off: each cell a new note)
    bool linnSnap = false;       // ... and the bend moves in the tuning's own steps (a glissando, not a portamento)
};

// ---------------------------------------------------------------------------------------------
// colours
// ---------------------------------------------------------------------------------------------
constexpr uint32_t kWhiteKey = 0xededf7, kBlackKey = 0xc3c3d5, kTonic = 0xffdfdb; // Hexatone's 12-edo set

/** The screen colour of a note whose pitch is centsAboveC above a C (any octave): the white- and
    black-key colours of the nearest twelve-tone note, tinted green when it lies above that note and
    violet when below (as Hexatone's meantone sets: "diesis up" / "diesis down"). The scale's 1/1 is
    pink. */
inline Rgb autoColour(double centsAboveC, bool tonic) noexcept
{
    if (tonic)
        return Rgb::fromHex(kTonic);
    const double semis = centsAboveC / 100.0;
    const long n = std::lround(semis);
    const double dev = (semis - (double)n) * 100.0; // -50..50 cents
    const int pc = (int)(((n % 12) + 12) % 12);
    const bool black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    auto base = Rgb::fromHex(black ? kBlackKey : kWhiteKey);
    const double a = juce::jlimit(0.0, 1.0, (std::abs(dev) - 8.0) / 30.0) * 0.55;
    if (a <= 0.0)
        return base;
    const Rgb tint = dev > 0.0 ? Rgb{0x9c, 0xd8, 0x8c} : Rgb{0xa8, 0x94, 0xd8};
    auto mix = [a](uint8_t x, uint8_t y) { return (uint8_t)std::lround((1.0 - a) * x + a * y); };
    return {mix(base.r, tint.r), mix(base.g, tint.g), mix(base.b, tint.b)};
}

struct Hsv
{
    double h = 0.0, s = 0.0, v = 0.0; // degrees, 0..1, 0..1
};
inline Hsv toHsv(Rgb c) noexcept
{
    const double r = c.r / 255.0, g = c.g / 255.0, b = c.b / 255.0;
    const double mx = juce::jmax(r, g, b), mn = juce::jmin(r, g, b), d = mx - mn;
    Hsv o;
    o.v = mx;
    o.s = mx > 0.0 ? d / mx : 0.0;
    if (d > 0.0)
    {
        double h = mx == r ? (g - b) / d : mx == g ? 2.0 + (b - r) / d : 4.0 + (r - g) / d;
        o.h = std::fmod(h * 60.0 + 360.0, 360.0);
    }
    return o;
}
inline Rgb fromHsv(Hsv h) noexcept
{
    const double c = h.v * h.s, hh = std::fmod(h.h, 360.0) / 60.0;
    const double x = c * (1.0 - std::abs(std::fmod(hh, 2.0) - 1.0)), m = h.v - c;
    double r = 0, g = 0, b = 0;
    if (hh < 1)
        r = c, g = x;
    else if (hh < 2)
        r = x, g = c;
    else if (hh < 3)
        g = c, b = x;
    else if (hh < 4)
        g = x, b = c;
    else if (hh < 5)
        r = x, b = c;
    else
        r = c, b = x;
    auto q = [m](double v) { return (uint8_t)juce::jlimit(0L, 255L, std::lround((v + m) * 255.0)); };
    return {q(r), q(g), q(b)};
}

/** The colour to light an LED with for a screen colour: LEDs wash pastels out, so the colour is made
    more saturated and the darker keys darker. The three default colours use the pairs Hexatone measured
    on a Lumatone. */
inline Rgb ledColour(Rgb screen) noexcept
{
    if (screen == Rgb::fromHex(kWhiteKey))
        return Rgb::fromHex(0xe1e1f8);
    if (screen == Rgb::fromHex(kBlackKey))
        return Rgb::fromHex(0x6378a8);
    if (screen == Rgb::fromHex(kTonic))
        return Rgb::fromHex(0xde8e84);
    auto h = toHsv(screen);
    h.s = juce::jmin(1.0, h.s * 4.0);
    h.v = h.v * h.v * h.v;
    return fromHsv(h);
}

// ---------------------------------------------------------------------------------------------
// controllers
// ---------------------------------------------------------------------------------------------
enum class Device
{
    none = 0,
    lumatone,
    linn128,
    linn200
};

/** which controller a MIDI port is, by its name (as Hexatone: "lumatone"; the Lumatone's USB port is
    also called "MIDI Function" on some systems; "linnstrument"). A LinnStrument 200 cannot be told from a
    128 by the name: it is chosen by hand. */
inline Device detectDevice(const juce::String &portName)
{
    const auto n = portName.toLowerCase();
    if (n.contains("lumatone") || n.contains("midi function"))
        return Device::lumatone;
    if (n.contains("linnstrument"))
        return Device::linn128;
    return Device::none;
}

// ---- Lumatone: 5 boards of 56 keys
constexpr int kLumaBoards = 5, kLumaKeys = 56, kLumaAnchorBoard = 3, kLumaAnchorKey = 26;

/** (x, y) of key 0..55 within a board, in the axial coordinates above (Hexatone's NOTE_XY) */
inline std::array<int, 2> lumatoneKeyXY(int key) noexcept
{
    static constexpr int8_t xy[kLumaKeys][2]{
        {0, 0},  {1, 0},                                                   // row 0
        {0, 1},  {1, 1},  {2, 1},  {3, 1},  {4, 1},                        // row 1
        {-1, 2}, {0, 2},  {1, 2},  {2, 2},  {3, 2},  {4, 2},               // row 2
        {-1, 3}, {0, 3},  {1, 3},  {2, 3},  {3, 3},  {4, 3},               // row 3
        {-2, 4}, {-1, 4}, {0, 4},  {1, 4},  {2, 4},  {3, 4},               // row 4
        {-2, 5}, {-1, 5}, {0, 5},  {1, 5},  {2, 5},  {3, 5},               // row 5 (26: the centre)
        {-3, 6}, {-2, 6}, {-1, 6}, {0, 6},  {1, 6},  {2, 6},               // row 6
        {-3, 7}, {-2, 7}, {-1, 7}, {0, 7},  {1, 7},  {2, 7},               // row 7
        {-4, 8}, {-3, 8}, {-2, 8}, {-1, 8}, {0, 8},  {1, 8},               // row 8
        {-3, 9}, {-2, 9}, {-1, 9}, {0, 9},  {1, 9},                        // row 9
        {-1, 10}, {0, 10}};                                                // row 10
    const int k = juce::jlimit(0, kLumaKeys - 1, key);
    return {xy[k][0], xy[k][1]};
}

/** the hex of a Lumatone key (board 1..5, key 0..55), with board 3 key 26 on the centre hex; each
    board lies (5, 2) further than the one before */
inline std::array<int, 2> lumatoneCoords(int board, int key) noexcept
{
    const auto k = lumatoneKeyXY(key), a = lumatoneKeyXY(kLumaAnchorKey);
    return {k[0] + 5 * (board - kLumaAnchorBoard) - a[0], k[1] + 2 * (board - kLumaAnchorBoard) - a[1]};
}

enum LumaKeyType : uint8_t
{
    lumaDisabledDefault = 0,
    lumaNoteOnOff = 1,
    lumaContinuousController = 2,
    lumaLumaTouch = 3,
    lumaDisabled = 4
};
constexpr uint8_t kLumaChangeKeyNote = 0x00, kLumaSetKeyColour = 0x01;
constexpr int kLumaNack = 0, kLumaAck = 1, kLumaBusy = 2, kLumaError = 3, kLumaState = 4;

/** CMD 00h: what a key sends: F0 00 21 50 board 00 key note channel-1 type F7 (board 1..5, key 0..55,
    channel 1..16) */
inline Bytes lumatoneKeyFunction(int board, int key, int note, int channel, int keyType = lumaNoteOnOff)
{
    return {0xF0,
            0x00,
            0x21,
            0x50,
            (uint8_t)(board & 0x7F),
            kLumaChangeKeyNote,
            (uint8_t)(key & 0x7F),
            (uint8_t)(note & 0x7F),
            (uint8_t)((channel - 1) & 0x0F),
            (uint8_t)(keyType & 0x7F),
            0xF7};
}

/** CMD 01h: a key's LED, 8 bits per colour sent as two 4-bit halves (firmware 1.0.11 and later):
    F0 00 21 50 board 01 key rHi rLo gHi gLo bHi bLo F7 */
inline Bytes lumatoneKeyColour(int board, int key, Rgb c)
{
    return {0xF0,
            0x00,
            0x21,
            0x50,
            (uint8_t)(board & 0x7F),
            kLumaSetKeyColour,
            (uint8_t)(key & 0x7F),
            (uint8_t)(c.r >> 4),
            (uint8_t)(c.r & 0x0F),
            (uint8_t)(c.g >> 4),
            (uint8_t)(c.g & 0x0F),
            (uint8_t)(c.b >> 4),
            (uint8_t)(c.b & 0x0F),
            0xF7};
}

struct LumaAnswer
{
    int board = -1, cmd = -1, status = -1;
};
/** a Lumatone's answer, given the SysEx bytes without F0 / F7 (as juce::MidiMessage::getSysExData()):
    00 21 50 board cmd status ... */
inline bool parseLumatoneAnswer(const uint8_t *d, int n, LumaAnswer &a) noexcept
{
    if (d == nullptr || n < 6 || d[0] != 0x00 || d[1] != 0x21 || d[2] != 0x50)
        return false;
    a.board = d[3];
    a.cmd = d[4];
    a.status = d[5];
    return true;
}

// ---- LinnStrument: 8 rows of 16 (LinnStrument 128) or 25 (LinnStrument 200) note cells
constexpr int kLinnRows = 8;
inline int linnColumns(Device d) noexcept
{
    return d == Device::linn200 ? 25 : 16;
}
enum LinnColour : uint8_t
{
    linnAsSet = 0,
    linnRed = 1,
    linnYellow = 2,
    linnGreen = 3,
    linnCyan = 4,
    linnBlue = 5,
    linnMagenta = 6,
    linnOff = 7, // (the firmware's COLOR_BLACK)
    linnWhite = 8,
    linnOrange = 9,
    linnLime = 10,
    linnPink = 11
};

/** the hex of a LinnStrument cell (column 1..cols, row 0 = bottom .. 7): a column to the right is a hex
    to the right, a row up is the hex up-right (Hexatone's User Firmware map); the cell in column 9
    (13 on the 200) of the fourth row from the bottom is the centre hex */
inline std::array<int, 2> linnCoords(int col, int row, int cols) noexcept
{
    const int anchorCol = cols >= 25 ? 13 : 9, anchorRow = 3;
    const int dr = row - anchorRow;
    return {col - anchorCol + dr, -dr};
}

using Msg3 = std::array<uint8_t, 3>;
/** an NRPN on channel 1: CC 99 / 98 (parameter), CC 6 / 38 (value), then CC 101 / 100 = 127 (null) */
inline std::vector<Msg3> linnNrpn(int param, int value)
{
    return {{0xB0, 99, (uint8_t)((param >> 7) & 0x7F)}, {0xB0, 98, (uint8_t)(param & 0x7F)},
            {0xB0, 6, (uint8_t)((value >> 7) & 0x7F)},  {0xB0, 38, (uint8_t)(value & 0x7F)},
            {0xB0, 101, 127},                            {0xB0, 100, 127}};
}
/** NRPN 245: User Firmware Mode on / off (on: the cells send column / row, the LEDs are ours) */
inline std::vector<Msg3> linnUserFirmware(bool on)
{
    return linnNrpn(245, on ? 1 : 0);
}
/** in User Firmware Mode, per row (channel = row + 1): CC 9 = 1 slide mode (a touch moving into the next
    cell is carried over: CC 119, the new note-on, the old note-off), CC 10 = 1 the finger's X position
    (ls_midi.ino) - what the Hex-Tastatur glides with -, CC 11 = 1 its Y position (CC 64 + column) and
    CC 12 = 1 its pressure (polyphonic aftertouch, note = column): MPE slide and pressure (all four are
    off when the mode is entered) */
inline std::vector<Msg3> linnSlideAndX()
{
    std::vector<Msg3> m;
    for (int row = 0; row < kLinnRows; ++row)
        for (int cc : {9, 10, 11, 12})
            m.push_back({(uint8_t)(0xB0 | row), (uint8_t)cc, 1});
    return m;
}
/** a cell's LED: CC 20 = column (1..25; 0 is the switch column), CC 21 = row (0 = bottom), CC 22 = colour */
inline std::vector<Msg3> linnCellColour(int col, int row, int colour)
{
    return {{0xB0, 20, (uint8_t)(col & 0x7F)}, {0xB0, 21, (uint8_t)(row & 0x7F)}, {0xB0, 22, (uint8_t)(colour & 0x7F)}};
}

/** okLab (Bjoern Ottosson) of an sRGB colour: distances in it follow what the eye sees */
inline std::array<double, 3> oklab(Rgb c) noexcept
{
    auto lin = [](double v)
    {
        v /= 255.0;
        return v > 0.04045 ? std::pow((v + 0.055) / 1.055, 2.4) : v / 12.92;
    };
    const double r = lin(c.r), g = lin(c.g), b = lin(c.b);
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
}

/** Hexatone's table of screen colours and the LinnStrument colour each is shown as (linnstrument-config.js,
    LINNS_COLOR_PAIRS, Marc Sabat / PLAINSOUND, GPL-3.0): chosen by hand for its tunings' colours. Red is in none
    of them - it is the tonic's. */
inline const std::vector<std::pair<uint32_t, int>> &linnColourPairs()
{
    static const std::vector<std::pair<uint32_t, int>> pairs{
        {0xffffff, 8},
        {0xededed, 8},
        {0xcfcfcf, 7},
        {0xadadad, 7},
        {0xededf7, 8},
        {0xc3c3d5, 7},
        {0xffdfdb, 11},
        {0xf9f7eb, 8},
        {0xeee9d3, 2},
        {0xe2dfcf, 10},
        {0xeff4e7, 3},
        {0xdddae2, 9},
        {0xd0d0d7, 7},
        {0xfffae5, 2},
        {0xfef5be, 2},
        {0xffef8a, 9},
        {0xfceec5, 8},
        {0xffe070, 9},
        {0xfafa82, 2},
        {0xfbf6e0, 2},
        {0xdee2da, 10},
        {0xd3dab9, 3},
        {0xffe5e5, 11},
        {0xffcba8, 9},
        {0xffd270, 9},
        {0xf8c9c9, 6},
        {0xffa8a8, 6},
        {0xe2caca, 6},
        {0xece6df, 9},
        {0xecc9a2, 9},
        {0xd0d6e1, 11},
        {0xffb8da, 6},
        {0xf79cc5, 6},
        {0xdfffd6, 3},
        {0xddfe95, 10},
        {0xe9ecc1, 10},
        {0xc3ffad, 3},
        {0xcee3e2, 4},
        {0xbae5f7, 4},
        {0xe4fbe6, 3},
        {0xe1d0e1, 10},
        {0xe2eecd, 10},
        {0xf5ffe0, 10},
        {0xddfde3, 3},
        {0xe6d7fe, 5},
        {0xe9d7d3, 6},
        {0xebd0e0, 4},
        {0x90f9cd, 4},
        {0xdbb3ff, 5},
        {0xcba9fe, 5},
        {0xe4f6fb, 4},
        {0xe4fbf1, 3},
        {0xe5adff, 5},
        {0xeceae4, 7},
        {0xded4d5, 7},
        {0xccdbce, 7},
        {0xc3b4d5, 7},
        {0xbab4c0, 7},
        {0xb5a5ca, 7},
        {0xada5c0, 7},
        {0xd6f7ff, 4},
        {0xd8f7fd, 4},
        {0xbedce4, 4},
        {0xe5fff9, 4},
        {0xf4e6f2, 4},
        {0xcaf7e3, 4},
        {0xdbe6ff, 4},
        {0x95c69b, 3},
        {0x90d597, 3},
        {0x91b195, 3},
        {0x69ec79, 3},
        {0xb6ecd0, 5},
        {0x8aafff, 5},
        {0xb4cbfe, 5},
        {0xb0a9fe, 5},
        {0xd1c2c2, 4},
        {0x68f3ec, 4},
        {0x0afff3, 4},
        {0x0fd2c8, 4}};
    return pairs;
}

/** The LinnStrument has eleven LED colours. A screen colour found in Hexatone's table takes its colour there;
    any other the colour of the nearest table entry (in okLab), a dark one (okLab L < 0.4) none (as Hexatone). */
inline int linnPalette(Rgb screen)
{
    const uint32_t hex = screen.argb() & 0xffffffu;
    for (const auto &p : linnColourPairs())
        if (p.first == hex)
            return p.second;
    const auto q = oklab(screen);
    if (q[0] < 0.4)
        return linnOff;
    int best = linnOff;
    double bd = 1e9;
    for (const auto &p : linnColourPairs())
    {
        const auto o = oklab(Rgb::fromHex(p.first));
        const double d = (q[0] - o[0]) * (q[0] - o[0]) + (q[1] - o[1]) * (q[1] - o[1]) + (q[2] - o[2]) * (q[2] - o[2]);
        if (d < bd)
        {
            bd = d;
            best = p.second;
        }
    }
    return best;
}

/** roughly how a LinnStrument LED colour looks (the Hex page draws its hexes so when a LinnStrument is the
    controller: the screen shows what the device can show) */
inline Rgb linnLedRgb(int colour) noexcept
{
    switch (colour)
    {
    case linnRed: return {0xf0, 0x30, 0x2a};
    case linnYellow: return {0xf2, 0xe0, 0x3a};
    case linnGreen: return {0x3c, 0xc8, 0x4a};
    case linnCyan: return {0x3c, 0xd2, 0xe0};
    case linnBlue: return {0x40, 0x62, 0xf0};
    case linnMagenta: return {0xd0, 0x40, 0xd8};
    case linnWhite: return {0xee, 0xee, 0xe8};
    case linnOrange: return {0xf5, 0x8c, 0x28};
    case linnLime: return {0xae, 0xe8, 0x3c};
    case linnPink: return {0xf5, 0x82, 0xb4};
    default: return {0x2c, 0x2c, 0x2a}; // (unlit)
    }
}
} // namespace rysum::hex
