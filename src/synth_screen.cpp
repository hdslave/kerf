// SPDX-License-Identifier: MIT
// Kerf's Play and Edit panels, in place on the host's page: cells over its six columns of encoder readouts, with the
// page itself between them. A cell stands over the encoders that change what it shows. It owns its ground, so an
// incremental render needs no framebuffer copy, timer or history from the audio thread.
#include "synth.h"
#include "units.h"
#include "panel_art.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <iterator>

namespace kerf
{
namespace
{
constexpr uint32_t kInk = 0xfff1f5f7, kSoft = 0xffa9b8c2, kFaint = 0xff6b7a84, kRail = 0xff303a40, kGrid = 0xff20292e,
                   kLime = 0xffc5ec5c, kSilver = 0xffa9b7d0, kNight = 0xff11160a, kGlint = 0xffffffff, kGhost = 0xff4a565e,
                   kEdge = 0xff343e45, kKeyEdge = 0xff3c474e, kKey = 0xff1c2226,
                   kPage = 0xff080b0d;
constexpr auto small = Canvas::Small, label = Canvas::Label;
constexpr int radius = 4, gutter = 6, header = 36, bankHeight = 30, keyHeight = 31, modeHeight = 36;

// Navigation follows the signal path. CLAP page IDs keep the original order.
struct Bank { int page; const char* name; };
constexpr Bank banks[] = {
    {9, "Osc 1"}, {12, "Unison 1"}, {10, "Osc 2"}, {13, "Unison 2"}, {11, "Sub + Noise"}, {8, "Tuning"},
    {14, "Filter A"}, {15, "Filter B"}, {4, "Drive"}, {5, "Dynamics"}, {1, "Mix"}, {0, "Sound"},
    {2, "Amp env"}, {7, "Filter env"}, {16, "Env 2"}, {17, "Env 3"}, {3, "LFO 1"}, {6, "Trigger"},
    {20, "Mod 1+2"}, {21, "Mod 3+4"}, {22, "Mod 5+6"}, {23, "Mod 7+8"}, {19, "Macros"}, {18, "LFO 2-4"}
};
static_assert(std::size(banks) == kSynthBanks);
constexpr int columns = 6;
constexpr int slide = 24; // the way of a tap on the unit's panel, which is 5 to 15 pixels and at times more
constexpr const char* views[] = {"Play", "Osc", "Filter", "Env", "Matrix"};
constexpr int viewCount = std::size(views);
static_assert((viewCount - 1) * columns == kSynthBanks && viewCount + 1 == columns);

constexpr int bankOf(int page)
{
    for (int i = 0; i < kSynthBanks; ++i)
        if (banks[i].page == page)
            return i;
    return 0;
}
constexpr int viewOf(int bank) { return bank < 0 ? 0 : 1 + bank / columns; }
constexpr int pageOf(int bank) { return bank < 0 ? 0 : banks[bank].page; }
constexpr int firstRoutes = 20; // the page of the first two routes
constexpr bool showsRoutes(int bank) { return pageOf(bank) >= firstRoutes; }

// What stands over the encoders of a page. A cell is as wide as the settings that it shows together.
enum Kind : uint8_t
{
    More, // the cell on the left goes on
    Slices, Base, Target, Warped, Drift, Level, SubWave, Colour,
    Pad, Cutoff, Type, Drive, Fm, Routing,
    Stages, Sweep, Lfo, Depth, Phase, Glide, Pulse, Slope, Notes, Rise, Blend, Pure,
    Voices, Places, Starts, Pan, Fader, Route,
    Fall, Spread
};
// Where one finger sets two things: the first setting across, and the second one up. A Pad is the filter's window.
constexpr bool isPad(Kind kind) { return kind == Pad || kind == Fall || kind == Spread; }
constexpr Kind layouts[kSynthBanks][columns] = {
    {Slices, Slices, Drift, Pad, More, Fader},      // Sound
    {Level, Level, Level, Level, Drive, Type},    // Mix
    {Stages, More, More, More, Sweep, Slope},     // Amp env
    {Lfo, More, Depth, Depth, Glide, Pulse},      // LFO
    {Drive, More, Pad, More, Level, Fader},       // Drive
    {Fader, Slope, Cutoff, Sweep, Drive, Fader},  // Dynamics
    {Sweep, More, Phase, Notes, Glide, Rise},     // Trigger
    {Fall, More, Pad, More, Phase, Blend},        // Filter env
    {Fader, Fader, Level, Level, Drift, Pure},    // Tuning
    {Base, Target, Slices, Level, Warped, More},   // Osc 1
    {Base, Target, Slices, Level, Warped, More},   // Osc 2
    {SubWave, More, Fader, Level, Colour, Level}, // Sub + Noise
    {Voices, Spread, More, Places, Starts, Pan},  // Unison 1
    {Voices, Spread, More, Places, Starts, Pan},  // Unison 2
    {Type, Drive, Pad, More, Fm, Fader},          // Filter A
    {Type, Drive, Pad, More, Routing, Fader},     // Filter B
    {Stages, More, More, More, More, More},       // Env 2
    {Stages, More, More, More, More, More},       // Env 3
    {Lfo, More, Lfo, More, Lfo, More},            // LFO 2-4
    {Fader, Fader, Fader, Fader, Fader, Fader},   // Macros
    {Route, More, More, Route, More, More},
    {Route, More, More, Route, More, More},
    {Route, More, More, Route, More, More},
    {Route, More, More, Route, More, More},
};

// How many columns a cell covers.
int spanOf(int page, int slot)
{
    int n = 1;
    while (slot + n < columns && layouts[page][slot + n] == More)
        ++n;
    return n;
}

// The lines between the host's readouts under the screen, which stand 136.9 pixels of a 780-pixel canvas apart.
int columnEdge(int width, int slot)
{
    return slot <= 0 ? 0 : slot >= columns ? width : (width * (2190 * slot - 335) + 6240) / 12480;
}
int columnAt(int width, int x)
{
    int slot = 0;
    while (slot < columns - 1 && x >= columnEdge(width, slot + 1))
        ++slot;
    return slot;
}
Rect over(int width, int slot, int span, int y, int h)
{
    const int left = slot ? columnEdge(width, slot) + gutter / 2 : 0;
    const int right = slot + span < columns ? columnEdge(width, slot + span) - gutter / 2 : width;
    return {left, y, right - left, h};
}
// The middle of a column's cell. The inner ones have their readout there. The outer cells end with the canvas, 8 or 9
// pixels nearer the middle of the screen, and what they show keeps to the cell.
int columnMiddle(int width, int slot)
{
    const Rect r = over(width, slot, 1, 0, 0);
    return r.x + r.w / 2;
}

// The filters have a page each. The windows of the other pages show either one.
constexpr bool isFilterPage(int page) { return page == 14 || page == 15; }

// Where the cursor of a pad may stand, and where it does for settings of 0 to 1.
Rect cursorRange(Rect g)
{
    const int inset = std::min(g.w, g.h) >= 24 ? 10 : 0;
    return {g.x + inset, g.y + inset, g.w - 2 * inset, g.h - 2 * inset};
}
struct Point { int x, y; };
Point cursorAt(const Rect& range, float across, float up)
{
    return {range.x + int(across * (range.w - 1) + .5f), range.y + int((1.f - up) * (range.h - 1) + .5f)};
}

uint32_t shade(uint32_t a, uint32_t b, unsigned t) // t of 256 towards b
{
    auto mix = [&](unsigned mask) { return (((a & mask) * (256 - t) + (b & mask) * t) >> 8) & mask; };
    return 0xff000000 | mix(0xff00ff) | mix(0x00ff00);
}

// The letters themselves stand in the middle, whatever room the first and the last one keep beside them.
void center(Canvas& c, float x, int y, const char* s, Canvas::Face f, uint32_t color)
{
    const auto ink = Canvas::ink(s, f);
    c.text(int(x - .5f * (ink.from + ink.to) + .5f), y, s, f, color);
}
void center(Canvas& c, int x, int y, const char* s, Canvas::Face f, uint32_t color) { center(c, x + .5f, y, s, f, color); }
void center(Canvas& c, const Rect& r, int y, const char* s, Canvas::Face f, uint32_t color)
{
    center(c, r.x + .5f * r.w, y, s, f, color);
}

// A cell, or a key of the host's kind.
void ground(Canvas& c, Rect r, uint32_t edge = kEdge)
{
    c.cell(r, radius, 0xff12171a, 0xff0a0d0f, true);
    c.rim(r, radius, edge);
}
void key(Canvas& c, Rect r, const char* text, bool lit)
{
    c.cell(r, radius, lit ? 0xffd3f27c : kKey, lit ? 0xffb9e04c : kKey);
    c.rim(r, radius, lit ? kLime : kKeyEdge);
    center(c, r, r.y + (r.h - 11) / 2, text, label, lit ? kNight : kInk);
}

// A voice sounds.
void lamp(Canvas& c, float x, float y, bool lit)
{
    c.dot(x, y, 7.5f, kKey);
    if (lit)
        c.dot(x, y, 6.f, kLime, 70);
    c.dot(x, y, 3.2f, lit ? kLime : 0xff414c53);
}

// The column that a finger turns.
void underFinger(Canvas& c, const Rect& cell, int x, uint32_t ink) { c.fill({x - 20, cell.y + cell.h - 4, 41, 2}, ink); }

// The part of a bar for one of `count` choices.
Rect segment(Rect bar, int i, int count)
{
    const int from = i * bar.w / count, to = (i + 1) * bar.w / count;
    return {bar.x + from, bar.y, to - from, bar.h};
}
Rect modeBar(Rect r) { return {r.x + 5, r.y + 5, r.w - 10, r.h - 8}; }

// Over the filter's window: the four answers of the classic filter, or the two filters once either has a type.
void modes(Canvas& c, Rect r, const ParamInfo* params, const double* values, bool two, bool second)
{
    const Rect bar = modeBar(r);
    const int count = two ? 2 : 4, lit = two ? second : int(values[synthIndex(kMode)]);
    c.round(bar, radius, 0xff0a0e10, 0xff0a0e10);
    for (int i = 0; i < count; ++i)
    {
        const Rect tab = segment(bar, i, count);
        constexpr const char* names[] = {"LP", "BP", "HP", "NT"};
        char text[24];
        if (two)
        {
            const uint32_t type = synthIndex(i ? kFilterB : kFilterA);
            text[0] = char('A' + i);
            text[1] = ' ';
            params[type].toText(values[type], text + 2, sizeof text - 2);
        }
        if (i == lit)
            c.round(tab.inset(2), 3, 0xffd3f27c, 0xffb9e04c);
        center(c, tab, tab.y + (tab.h - 11) / 2, two ? text : names[i], label, i == lit ? kNight : kSoft);
    }
}

void readPair(WarpOsc* w, const double* values)
{
    for (int i = 0; i < 2; ++i)
    {
        w[i].mode = int(values[synthIndex(i ? kOsc2Warp : kOsc1Warp)]);
        w[i].amount = float(values[synthIndex(i ? kOsc2WarpAmount : kOsc1WarpAmount)]);
        w[i].shape = float(values[synthIndex(i ? kOsc2Shape : kOsc1Shape)]);
        w[i].morph = float(values[synthIndex(i ? kOsc2Morph : kOsc1Morph)]);
    }
}

// The far slices of a stack cool from the near colour to grey.
uint32_t distant(uint32_t ink, int layer, int layers)
{
    return shade(shade(ink, 0xff66718a, 256 * layer / layers), 0xff07080d, 90 + 110 * layer / layers);
}

// Two cycles of one oscillator. Only FM hears the other one.
void preview(WarpOsc* pair, int a, int b, float pulse, int which, float* out, int count)
{
    WarpOsc& osc = pair[which];
    if (osc.mode == kWarpFm || count < 8)
    {
        previewOscillators(pair, a, b, pulse, which, out, count);
        return;
    }
    const uint32_t width = pulsePhase(pulse), step = uint32_t((1ull << 33) / count);
    tuneWarp(osc, prepareShape(osc, which ? b : a), step, width);
    renderLayer(osc, 0, step, width, nullptr, out, count, nullptr);
}

// One oscillator through its whole morph, from the base wave in front to the target at the back. The slice that
// sounds is lit, over the others. Nearer slices hide farther ones.
void waveStack(Canvas& c, Rect g, WarpOsc* pair, int a, int b, float pulse, int which, uint32_t ink)
{
    if (g.w < 24 || g.h < 20)
        return;
    constexpr int slices = 9, back = slices - 1, margin = 12;
    const float dx = g.w < 180 ? 2.5f : 5.f, room = float(g.h - 2 * margin);
    // A wave keeps its proportions, and the height that is left goes to the depth of the stack.
    const float height = std::min(room * .62f, g.w < 180 ? 84.f : 104.f), dy = std::min((room - height) / back, 13.f);
    const int width = std::min(int(g.w - 14 - back * dx), 200), left = g.x + (g.w - width - int(back * dx)) / 2;
    const float bottom = g.y + (g.h + height + back * dy) * .5f;
    float points[200], y[200], sounding[200];
    int16_t horizon[280];
    std::fill(std::begin(horizon), std::end(horizon), int16_t(g.y + g.h));
    const float morph = pair[which].morph;
    const int lit = int(morph * back + .5f);
    for (int layer = 0; layer < slices; ++layer)
    {
        pair[which].morph = layer == lit ? morph : float(layer) / back;
        preview(pair, a, b, pulse, which, points, width);
        const float middle = bottom - height * .5f - layer * dy;
        auto* line = layer == lit ? sounding : y;
        for (int i = 0; i < width; ++i)
            line[i] = middle - std::clamp(points[i], -1.f, 1.f) * (height * .5f - 1.f);
        c.curve(left + int(layer * dx), line, width, .5f, distant(ink, layer, slices), 256, horizon + int(layer * dx));
    }
    const int x = left + int(lit * dx), low = int(bottom - lit * dy);
    c.under(x, sounding, width, low - int(height), low + 4, ink, ink, 72);
    c.curve(x, sounding, width, 3.2f, ink, 44);
    c.curve(x, sounding, width, 1.05f, ink);
    pair[which].morph = morph;
}

// The answer of a filter around its cutoff, one height a column. Below zero, `mode` is off. No audio analysis or live
// DSP state is required.
void respond(float* points, int n, int mode, float cutoff, float scale, float resonance, float low, float span)
{
    const float q = 1.7f + 5.f * resonance;
    const float peakGain = mode == 3 || mode < 0 ? 0.f : mode == 1 ? 0.32f : 0.55f;
    for (int i = 0; i < n; ++i)
    {
        const float d = (i - cutoff) * scale;
        const float lp = 0.5f - 0.5f * d / std::sqrt(0.35f + d * d);
        const float bell = 1.f / (1.f + q * d * d);
        const float curve[] = {lp, bell, 1.f - lp, 1.f - bell};
        float shape = mode < 0 ? 1.f : curve[mode < 4 ? mode : 0];
        if (mode == 5 || mode == 6)
            shape = lp * lp;
        else if (mode == 7 || mode == 8)
            shape = .5f + (mode == 7 ? .42f : -.42f) * std::cos(6.28f * d);
        else if (mode == 9)
            shape = bell + .6f / (1.f + q * (d - 1.25f) * (d - 1.25f));
        else if (mode == 10)
            shape = 1.f - bell;
        points[i] = low - span * std::min(1.f, 0.66f * shape + peakGain * resonance * bell);
    }
}

void glow(Canvas& c, int x, const float* points, int n, uint32_t ink)
{
    c.curve(x, points, n, 3.2f, ink, 44);
    c.curve(x, points, n, 1.1f, ink);
}

// An envelope with one column to a stage. A stage starts at the left of its column and ends at its handle.
constexpr int kMostStages = 6;
struct Contour
{
    int from[kMostStages], to[kMostStages], x[kMostStages + 1], y[kMostStages + 1]; // the last ones are where it all ends
};

// The room of a stage in its column, and the height of the envelope in its cell.
constexpr int stageInset = 9, stageFoot = 18;
constexpr int contourHeight(int cell) { return cell - 42; }

Contour nodes(int width, Rect r, int slot, const double* stage, int count)
{
    const int floor = r.y + r.h - stageFoot, height = contourHeight(r.h), sustain = floor - int(height * stage[count - 2]);
    const bool waits = count == 6;
    Contour p{};
    for (int i = 0; i < count; ++i)
    {
        const int from = columnEdge(width, slot + i) + stageInset, to = columnEdge(width, slot + i + 1) - stageInset;
        const int role = waits ? i : i ? i + 2 : 1; // delay, attack, hold, decay, sustain, release
        p.from[i] = from;
        p.x[i] = role == 4 ? columnMiddle(width, slot + i) : from + int((to - from) * stage[i] + .5);
        p.to[i] = role == 4 ? to : p.x[i];
        p.y[i] = role == 0 || role == 5 ? floor : role < 3 ? floor - height : sustain;
    }
    p.x[count] = r.x + r.w - 6;
    p.y[count] = floor;
    return p;
}

// ---- What the cells show --------------------------------------------------------------------------------------

constexpr float kTurn = 6.2831853f;

struct Cell
{
    Canvas& c;
    Rect r;     // the cell
    int x;      // the middle of its first readout
    uint32_t ink;
    const double* values;
    float get(SynthParam id) const { return float(values[synthIndex(id)]); }
    // Where a line may run. The ends keep off the border.
    Rect graph() const { return {r.x + 9, r.y + 12, std::min(r.w - 18, kMaxTrace), r.h - 24}; }
    float middle() const { return r.y + r.h * .5f; }
};

// A curve through `n` heights with light below it.
void lit(const Cell& p, Rect g, const float* points, uint32_t ink, unsigned light = 84)
{
    p.c.under(g.x, points, g.w, g.y, g.y + g.h + 6, ink, shade(ink, 0xff20282d, 150), light);
    glow(p.c, g.x, points, g.w, ink);
}

// One height a column of the graph from f(0..1), which answers -1 to 1.
template <class F>
void plot(const Cell& p, Rect g, float reach, uint32_t ink, F f, unsigned light = 0)
{
    float points[kMaxTrace];
    const float middle = g.y + g.h * .5f;
    g.w = std::min(g.w, kMaxTrace);
    for (int i = 0; i < g.w; ++i)
        points[i] = middle - reach * f(i / float(g.w));
    if (light)
        lit(p, g, points, ink, light);
    else
        glow(p.c, g.x, points, g.w, ink);
}

void axis(const Cell& p, Rect g) { p.c.fill({g.x, g.y + g.h / 2, g.w, 1}, kGrid); }

// The unit's C library makes a call of floor.
float whole(float v)
{
    const float near = float(int(v));
    return near > v ? near - 1.f : near;
}
float triangle(float phase) { return 4.f * std::abs(phase - whole(phase) - .5f) - 1.f; }

float lfoWave(int shape, float phase)
{
    // The sample-and-hold example is fixed so opening a page never advances the synth RNG.
    constexpr float example[] = {-.4f, .9f, .2f, -.8f, .65f, -.2f, .4f};
    const float cycle = whole(phase), t = phase - cycle;
    switch (shape)
    {
    case 0: return std::sin(kTurn * t);
    case 1: return triangle(t);
    case 2: return 2.f * t - 1.f;
    case 3: return t < .5f ? 1.f : -1.f;
    case 4: return 1.f - 2.f * t;
    default: return example[int(cycle) % 7];
    }
}

// The wave of a source: the two oscillators as they sound, the sub and the noise.
void sourceWave(const Cell& p, SynthParam level, float* out, int n)
{
    if (level == kMix1 || level == kMix2)
    {
        WarpOsc pair[2]{};
        readPair(pair, p.values);
        preview(pair, int(p.get(kOsc1)), int(p.get(kOsc2)), p.get(kPulse), level == kMix2, out, n);
        return;
    }
    const int shape = int(p.get(kSubShape));
    const float width = shape == kSubPulse ? subWidth(p.get(kSubWidth)) : .5f;
    uint32_t noise = 0x2f6b1d35;
    for (int i = 0; i < n; ++i)
    {
        const float cycles = 2.f * i / n, t = cycles - whole(cycles);
        if (level == kNoise)
        {
            if (i % 3 == 0)
                noise = noise * 1664525u + 1013904223u;
            out[i] = int32_t(noise) / 2147483648.f;
        }
        else
            out[i] = shape == kSubSine ? std::sin(kTurn * t) : shape == kSubTriangle ? -triangle(t + .25f) :
                shape == kSubSaw ? 2.f * t - 1.f : t < width ? 1.f : -1.f;
    }
}

uint32_t inkOf(SynthParam id)
{
    switch (id)
    {
    case kOsc2: case kOsc2Shape: case kOsc2Morph: case kMix2: case kOsc2Warp: case kOsc2Interval: case kUni2Count:
    case kUni2Width: case kUni2Phase: case kUni2Pan: case kOsc2Phase: case kAttack: case kEnv2Delay: case kEnv3Delay:
    case kPitchStart: case kFilterEnv: case kFilterDecay: case kUni2Detune:
        return kSilver;
    default:
        return kLime;
    }
}

// How far a wave may go at its level, and one that has none.
void limits(const Cell& p, Rect g, float reach)
{
    for (float side : {-reach, reach})
        p.c.fill({g.x, int(p.middle() + side), g.w, 1}, shade(kRail, p.ink, 110));
}
void silent(const Cell& p, Rect g) { p.c.stroke(float(g.x), p.middle(), float(g.x + g.w), p.middle(), 1.f, kFaint); }

// A pulse, as the mean over each column, so that its edges move by less than one.
float pulseMean(float t, float step, float width)
{
    auto high = [&](float at) { const float cycles = whole(at); return cycles * width + std::min(at - cycles, width); };
    return 2.f * (high(t + step) - high(t)) / step - 1.f;
}

// What a setting would do if another one did not hold it back.
template <class F>
void ghost(const Cell& p, Rect g, float reach, F f)
{
    float points[kMaxTrace];
    g.w = std::min(g.w, kMaxTrace);
    for (int i = 0; i < g.w; ++i)
        points[i] = p.middle() - reach * f(i / float(g.w));
    p.c.curve(g.x, points, g.w, .8f, kGhost);
}

// A source at its level.
void level(const Cell& p, SynthParam id)
{
    const Rect g = p.graph();
    const float now = p.get(id), reach = (g.h * .5f - 4.f) * now, middle = g.y + g.h * .5f;
    axis(p, g);
    if (now == 0.f)
    {
        silent(p, g);
        return;
    }
    float points[kMaxTrace];
    sourceWave(p, id, points, g.w);
    for (int i = 0; i < g.w; ++i)
        points[i] = middle - std::clamp(points[i], -1.f, 1.f) * reach * .92f;
    limits(p, g, reach);
    glow(p.c, g.x, points, g.w, p.ink);
}

// One plain wave of an oscillator, as bright as its part in the sound.
void single(const Cell& p, SynthParam id, bool target)
{
    const bool second = id == kOsc2 || id == kOsc2Shape;
    WarpOsc pair[2]{};
    const float morph = p.get(second ? kOsc2Morph : kOsc1Morph);
    pair[second].shape = p.get(second ? kOsc2Shape : kOsc1Shape);
    pair[second].morph = target;
    const Rect g = p.graph();
    float points[kMaxTrace];
    preview(pair, int(p.get(kOsc1)), int(p.get(kOsc2)), p.get(kPulse), second, points, g.w);
    for (int i = 0; i < g.w; ++i)
        points[i] = p.middle() - std::clamp(points[i], -1.f, 1.f) * std::min(46.f, g.h * .5f - 4.f);
    axis(p, g);
    glow(p.c, g.x, points, g.w, shade(kFaint, p.ink, unsigned(256 * (target ? morph : 1.f - morph))));
}

// The wave that sounds in the end, over the one that went into the warp.
void warped(const Cell& p, bool second)
{
    const Rect g = p.graph();
    WarpOsc pair[2]{};
    readPair(pair, p.values);
    float plain[kMaxTrace], points[kMaxTrace];
    const float reach = std::min(62.f, g.h * .5f - 4.f);
    auto run = [&](float* out) {
        preview(pair, int(p.get(kOsc1)), int(p.get(kOsc2)), p.get(kPulse), second, out, g.w);
        for (int i = 0; i < g.w; ++i)
            out[i] = p.middle() - std::clamp(out[i], -1.f, 1.f) * reach;
    };
    run(points);
    axis(p, g);
    // Behind it, the plain wave. While the warp does nothing, what its type or its amount would lead to.
    WarpOsc& w = pair[second];
    const bool works = w.mode && w.amount > 0.f;
    if (works)
        w.mode = kWarpOff;
    else if (w.mode)
        w.amount = .5f;
    else
        w.mode = kWarpSync;
    run(plain);
    p.c.curve(g.x, plain, g.w, works ? 1.f : .8f, works ? kRail : kGhost);
    lit(p, g, points, p.ink);
}

// Two oscillators drifting apart, wider than life.
void drift(const Cell& p)
{
    const Rect g = p.graph();
    const float detune = p.get(kDetune);
    const float pull = 1.f + (detune < 0 ? -.55f : .55f) * std::sqrt(std::abs(detune) / 12.f);
    const float reach = std::min(46.f, g.h * .5f - 4.f);
    axis(p, g);
    plot(p, g, reach, kSilver, [&](float t) { return std::sin(kTurn * 2.5f * t * pull); });
    plot(p, g, reach, kLime, [&](float t) { return std::sin(kTurn * 2.5f * t); });
}

void colour(const Cell& p, int kind)
{
    const Rect g = p.graph();
    constexpr int bars = 9;
    const float high = std::min(130.f, g.h - 8.f), low = p.middle() + high * .5f;
    for (int i = 0; i < bars; ++i)
    {
        const float t = i / float(bars - 1), away = (t - .5f) * 3.4f;
        const float loud = kind == 0 ? .72f : kind == 1 ? 1.f - .82f * t : .1f + .9f / (1.f + away * away * away * away);
        const float x = p.x + (i - bars / 2) * 9.f;
        p.c.stroke(x, low, x, low - loud * high, 2.f, p.ink, 130 + unsigned(120 * loud));
    }
}

// A drop of clear glass marks the setting of a pad.
void drop(Canvas& c, Rect g, Point at, bool held)
{
    c.fill({g.x + 1, at.y, g.w - 2, 1}, kGlint, held ? 96 : 46);
    c.fill({at.x, g.y + 1, 1, g.h - 2}, kGlint, held ? 96 : 46);
    const float cx = at.x + .5f, cy = at.y + .5f, size = held ? 13.f : 11.f;
    c.dot(cx, cy + 1.5f, size + 2.f, 0xff000000, 90);
    c.dot(cx, cy, size, kGlint, held ? 120 : 76);
    c.dot(cx, cy, size - 1.6f, 0xff1a2030, 110);
    c.dot(cx, cy, 3.f, kGlint);
}

// The filter's window, with the cutoff across and the resonance up.
void filterWindow(const Cell& p, Rect g, bool second, bool held)
{
    Canvas& c = p.c;
    const Rect range = cursorRange(g);
    // Octave marks. The cursor's range runs ten octaves from 20 Hz.
    for (int i = 1; i < 10; ++i)
        c.fill({range.x + i * range.w / 10, g.y + 1, 1, g.h - 2}, kGrid);
    const float res = p.get(second ? kBRes : kResonance);
    const Point at = cursorAt(range, p.get(second ? kBCutoff : kCutoff), res);
    const int type = int(p.get(second ? kFilterB : kFilterA));
    const int mode = second ? type - 1 : type ? 3 + type : int(p.get(kMode));
    const int left = g.x + 2, n = std::min(g.w - 4, kMaxTrace);
    float points[kMaxTrace];
    respond(points, n, mode, float(at.x - left), 10.f / g.w, res, g.y + g.h - 8.f, g.h - 22.f);
    // Echoes of the front curve behind it, as on the oscillators.
    int16_t horizon[kMaxTrace];
    float echo[kMaxTrace];
    for (int i = 0; i < n; ++i)
        horizon[i] = int16_t(points[i]);
    for (int layer = 1; layer <= 6; ++layer)
    {
        const int shift = layer * 6;
        for (int i = 0; i < n - shift; ++i)
            echo[i] = points[i] - layer * 3.6f;
        if (n > shift)
            c.curve(left + shift, echo, n - shift, .5f, distant(kLime, layer + 1, 9), 256, horizon + shift);
    }
    c.under(left, points, n, g.y + 4, g.y + g.h, kLime, 0xff6f8048, 84);
    glow(c, left, points, n, kLime);
    drop(c, g, at, held);
}

// The answer of a filter in a cell of one column.
void answer(const Cell& p, int mode, float cutoff, float resonance)
{
    const Rect g = p.graph();
    float points[kMaxTrace];
    const float high = std::min(130.f, float(g.h - 6)), low = p.middle() + high * .5f;
    respond(points, g.w, mode, cutoff * g.w, 7.f / g.w, resonance, low, high);
    p.c.fill({g.x, int(low) + 4, g.w, 1}, kGrid);
    if (mode < 0)
        glow(p.c, g.x, points, g.w, kFaint);
    else
        lit(p, {g.x, int(low - high), g.w, int(high)}, points, p.ink);
}

// Out over in, against a straight line: the synth's own drive with its two curves, or that of a filter.
void bend(const Cell& p, SynthParam id)
{
    const Rect g = p.graph();
    const float amount = p.get(id), reach = std::min(62.f, g.h * .5f - 4.f);
    const bool own = id == kDrive, smooth = p.get(kDriveCurve) != 0.f;
    auto through = [&](float in, float amount) {
        if (!own)
        {
            const float x = std::clamp(in * (1.f + 8.f * amount), -3.f, 3.f), square = x * x;
            return amount ? x * (27.f + square) / (27.f + 9.f * square) : in;
        }
        const float limit = smooth ? 1.36f : 1.65f, curve = .18f + (smooth ? 0.f : .55f * amount);
        const float x = std::clamp(in * (1.f + 2.1f * amount) * .8f, -limit, limit);
        return (x - x * std::min(.72f, curve * x * x)) * 1.12f;
    };
    const float half = std::min(g.w * .5f, 92.f), middle = g.x + g.w * .5f;
    p.c.fill({g.x, int(p.middle()), g.w, 1}, kGrid);
    p.c.fill({int(middle), int(p.middle() - reach), 1, int(2 * reach)}, kGrid);
    p.c.stroke(middle - half, p.middle() + reach, middle + half, p.middle() - reach, .8f, kRail);
    float points[kMaxTrace];
    const int n = int(2 * half), left = int(middle - half);
    auto run = [&](float at) {
        for (int i = 0; i < n; ++i)
            points[i] = p.middle() - reach * through(2.f * i / n - 1.f, at);
    };
    if (own && amount == 0.f) // the two curves differ once there is some
    {
        run(.6f);
        p.c.curve(left, points, n, .8f, kGhost);
    }
    run(amount);
    glow(p.c, left, points, n, p.ink);
}

// A cutoff that shakes: the farther the copies, the deeper the FM.
void shaken(const Cell& p)
{
    const Rect g = p.graph();
    const float high = std::min(130.f, float(g.h - 6)), low = p.middle() + high * .5f, depth = p.get(kAFm);
    float points[kMaxTrace];
    p.c.fill({g.x, int(low) + 4, g.w, 1}, kGrid);
    for (int copy = 4; copy >= -4; --copy)
    {
        if (copy == 0 || depth == 0.f)
            continue;
        respond(points, g.w, 0, g.w * (.5f + copy * .085f * depth), 7.f / g.w, .5f, low, high);
        p.c.curve(g.x, points, g.w, .7f, shade(p.ink, kRail, 80 + 40 * std::abs(copy)));
    }
    respond(points, g.w, 0, g.w * .5f, 7.f / g.w, .5f, low, high);
    glow(p.c, g.x, points, g.w, depth ? p.ink : kFaint);
}

void routing(const Cell& p, bool parallel)
{
    const float y = p.middle(), x = float(p.x);
    auto line = [&](float x0, float y0, float x1, float y1) { p.c.stroke(x0, y0, x1, y1, 1.f, kSoft); };
    auto box = [&](float cx, float cy, const char* name) {
        const Rect b{int(cx) - 13, int(cy) - 13, 26, 26};
        p.c.round(b, 4, kKey, kKey);
        p.c.rim(b, 4, p.ink);
        center(p.c, int(cx), int(cy) - 5, name, label, kInk);
    };
    if (parallel)
    {
        for (float side : {-22.f, 22.f})
        {
            line(x - 34, y, x - 34, y + side);
            line(x - 34, y + side, x + 34, y + side);
            line(x + 34, y + side, x + 34, y);
        }
        line(x - 42, y, x - 34, y);
        line(x + 34, y, x + 42, y);
        box(x, y - 22, "A");
        box(x, y + 22, "B");
        return;
    }
    line(x - 42, y, x + 42, y);
    box(x - 18, y, "A");
    box(x + 18, y, "B");
}

// A stage stands in its own column. Faint lines lead from the end of one to the start of the next.
void stages(const Cell& p, int width, int slot, SynthParam first, int count, int held)
{
    Canvas& c = p.c;
    const Contour at = nodes(width, p.r, slot, p.values + synthIndex(first), count);
    const int left = at.from[0], n = std::min(at.x[count] - left + 1, kMaxTrace), floor = at.y[count];
    for (int i = 1; i < count; ++i)
        c.fill({columnEdge(width, slot + i), p.r.y + 1, 1, p.r.h - 2}, kGrid);
    c.fill({left, floor, p.r.x + p.r.w - 8 - left, 1}, kGrid);
    float points[kMaxTrace];
    int stage = 0, y = floor;
    for (int i = 0; i < n; ++i)
    {
        const int x = left + i;
        // Rises and rests are straight, and falls ease out.
        if (stage < count && x >= at.x[stage] && (stage + 1 == count || x >= at.from[stage + 1]))
            y = at.y[stage++];
        float now = y;
        if (stage < count && x >= at.from[stage])
        {
            const float rest = std::max(0.f, float(at.x[stage] - x) / std::max(1, at.x[stage] - at.from[stage]));
            now = at.y[stage] + (y - at.y[stage]) * (at.y[stage] > y ? rest * rest : rest);
        }
        points[i] = now + .5f;
    }
    c.under(left, points, n, p.r.y + 8, floor + 14, p.ink, 0xff5d687e, 96);
    c.curve(left, points, n, .8f, kFaint);
    for (int i = 0; i < count && at.from[i] < left + n; ++i)
        glow(c, at.from[i], points + at.from[i] - left, std::min(at.to[i] + 1, left + n) - at.from[i], p.ink);
    for (int i = 0; i < count; ++i)
    {
        const bool on = i == held;
        const float cx = at.x[i] + .5f, cy = at.y[i] + .5f;
        c.dot(cx, cy, on ? 9.f : 6.f, 0xff000000, 110);
        c.dot(cx, cy, on ? 7.5f : 5.f, kGlint);
        c.dot(cx, cy, on ? 4.f : 2.4f, on ? p.ink : 0xff1a2030);
    }
}

// The level of the amp envelope for a key held through the first three quarters.
float envelopeAt(const Cell& p, float t)
{
    const float attack = .04f + .2f * p.get(kAttack), decay = .06f + .3f * p.get(kDecay), hold = p.get(kSustain);
    const float release = .05f + .2f * p.get(kRelease);
    auto ease = [](float x) { const float rest = std::max(0.f, 1.f - x); return rest * rest; };
    const float up = t < attack ? t / attack : hold + (1.f - hold) * ease((t - attack) / decay);
    return t < .75f ? up : up * ease((t - .75f) / release);
}

// What an amount and a time do around the middle: the filter's envelope, or the pitch at the start of a note.
void sweep(const Cell& p, bool pitch)
{
    const Rect g = p.graph();
    const float amount = pitch ? p.get(kPitchStart) / 36.f : p.get(kFilterEnv);
    const float time = p.get(pitch ? kPitchDecay : kFilterDecay);
    const bool linked = !pitch && time == 0.f; // it follows the amp envelope
    const float reach = g.h * .5f - 6.f;
    auto shape = [&](float t) {
        const float rest = std::max(0.f, 1.f - t / (.12f + .8f * time));
        return linked ? envelopeAt(p, t) : rest * rest;
    };
    axis(p, g);
    if (std::abs(amount) < .15f) // too little to see the time
        ghost(p, g, (amount < 0.f ? -.6f : .6f) * reach, shape);
    plot(p, g, reach, amount ? p.ink : kFaint, [&](float t) { return amount * shape(t); });
}

// The filter's envelope as a pad: how long it falls across, and up or down where it starts from. It meets the axis
// under the cursor.
void fall(const Cell& p, Rect g, bool held)
{
    const Rect range = cursorRange(g);
    const float amount = p.get(kFilterEnv), time = p.get(kFilterDecay), reach = (range.h - 1) * .5f;
    const Point at = cursorAt(range, time, .5f + .5f * amount);
    const float end = std::max(1, at.x - range.x) / float(range.w);
    auto shape = [&](float t) {
        const float rest = std::max(0.f, 1.f - t / end);
        return time == 0.f ? envelopeAt(p, t) : rest * rest; // without a time it follows the amp envelope
    };
    axis(p, {g.x + 1, range.y, g.w - 2, range.h});
    if (std::abs(amount) < .15f) // too little to see the time
        ghost(p, range, (amount < 0.f ? -.6f : .6f) * reach, shape);
    plot(p, range, reach, amount ? p.ink : kFaint, [&](float t) { return amount * shape(t); });
    drop(p.c, g, at, held);
}

// A rate against the beats when it follows them.
void lfo(const Cell& p, SynthParam id)
{
    const Rect g = p.graph();
    const bool first = id == kLfoRate;
    const int sync = first ? int(p.get(kLfoSync)) : 0, shape = first ? 1 : int(p.get(id));
    const float rate = p.get(first ? kLfoRate : SynthParam(id + 1)), phase = first ? p.get(kLfoPhase) : 0.f;
    const float free = 1.f + 7.f * rate, cycles = sync ? float(2 << sync) : free;
    const float reach = std::min(54.f, g.h * .5f - 6.f);
    if (sync)
        for (int beat = 0; beat <= 4; ++beat)
            p.c.fill({g.x + beat * (g.w - 1) / 4, g.y, 1, g.h}, kRail);
    axis(p, g);
    if (sync)
        ghost(p, g, reach, [&](float t) { return lfoWave(shape, phase + free * t); });
    plot(p, g, reach, p.ink, [&](float t) { return lfoWave(shape, phase + cycles * t); });
}

void depth(const Cell& p, SynthParam id)
{
    const Rect g = p.graph();
    const float amount = p.get(id) / (id == kLfoPitch ? 2.f : 4.f), reach = (g.h * .5f - 6.f) * amount;
    axis(p, g);
    if (amount == 0.f)
    {
        silent(p, g);
        return;
    }
    limits(p, g, reach);
    plot(p, g, reach, p.ink, [](float t) { return triangle(2.f * t + .25f); });
}

// Where in its cycle a wave begins.
void begins(const Cell& p, SynthParam id)
{
    const Rect g = p.graph();
    const float reach = std::min(46.f, g.h * .5f - 8.f), at = p.get(id);
    auto wave = [&](float t) { return id == kLfoPhase ? triangle(t) : std::sin(kTurn * t); };
    float points[kMaxTrace];
    for (int i = 0; i < g.w; ++i)
        points[i] = p.middle() - reach * wave(i / float(g.w));
    axis(p, g);
    p.c.curve(g.x, points, g.w, 1.f, kRail);
    const int from = std::min(int(at * g.w), g.w - 1);
    glow(p.c, g.x + from, points + from, g.w - from, p.ink);
    p.c.dot(g.x + from + .5f, points[from], 5.f, kGlint);
}

void glide(const Cell& p)
{
    const Rect g = p.graph();
    const float time = p.get(kGlide);
    p.c.fill({g.x, int(p.middle()) - 40, g.w, 1}, kGrid);
    p.c.fill({g.x, int(p.middle()) + 40, g.w, 1}, kGrid);
    plot(p, g, 40.f, p.ink, [&](float t) {
        if (t < .22f)
            return -1.f;
        return 1.f - (time ? 2.f * std::exp(-(t - .22f) / (.02f + .28f * time)) : 0.f);
    });
}

void pulse(const Cell& p)
{
    const Rect g = p.graph();
    const float width = .05f + .9f * p.get(kPulse);
    axis(p, g);
    plot(p, g, std::min(46.f, g.h * .5f - 4.f), p.ink, [&](float t) { return pulseMean(2.f * t, 2.f / g.w, width); });
}

constexpr int slopeHeight(int cell) { return std::min(96, cell - 36); }
// How far the cutoff follows the key or how hard it is played.
void slope(const Cell& p, SynthParam id)
{
    const Rect g = p.graph();
    const float amount = p.get(id) / (id == kKeyTrack ? 1.f : 4.f), size = float(slopeHeight(p.r.h));
    const float left = g.x + g.w * .5f - 48.f, right = left + 96.f, low = p.middle() + size * .5f;
    p.c.fill({g.x, int(low), g.w, 1}, kGrid);
    p.c.stroke(left, low, right, low - size, .8f, kRail);
    p.c.stroke(left, low, right, low - size * amount, 1.3f, amount ? p.ink : kFaint);
    p.c.dot(right, low - size * amount, 4.5f, kGlint);
}

// Two notes that overlap, and whether the envelope starts again with the second.
void notes(const Cell& p)
{
    const Rect g = p.graph();
    const int trigger = int(p.get(kTrigger));
    const bool again = trigger == 2 || (trigger == 0 && p.get(kGlide) == 0.f);
    const float low = p.middle() + 14.f, high = 58.f;
    const int second = g.x + g.w * 45 / 100;
    p.c.round({g.x, int(low) + 18, g.w * 60 / 100, 8}, 4, kRail, kRail);
    p.c.round({second, int(low) + 32, g.x + g.w - second, 8}, 4, kRail, kRail);
    p.c.fill({second, int(low - high), 1, int(high) + 14}, kGrid);
    float points[kMaxTrace];
    auto run = [&](bool again) {
        for (int i = 0; i < g.w; ++i)
        {
            const float t = i / float(g.w), from = again && t >= .45f ? t - .45f : t;
            points[i] = low - high * (from < .07f ? from / .07f : .4f + .6f * std::exp(-(from - .07f) * 9.f));
        }
    };
    if (trigger == 0) // it goes by the glide, and could do the other
    {
        run(!again);
        p.c.curve(g.x, points, g.w, .8f, kGhost);
    }
    run(again);
    glow(p.c, g.x, points, g.w, p.ink);
}

void rise(const Cell& p)
{
    const Rect g = p.graph();
    const float time = .04f + .8f * p.get(kAttack), reach = std::min(46.f, g.h * .5f - 4.f);
    p.c.fill({g.x, int(p.middle() + reach) + 3, g.w, 1}, kGrid);
    plot(p, g, reach, kSilver, [&](float t) { return t < time ? 2.f * t / time - 1.f : 1.f; }, 84);
}

// The old note fades while the new one starts.
void crossing(const Cell& p)
{
    const Rect g = p.graph();
    const float width = .24f * int(p.get(kNoteBlend)), reach = std::min(46.f, g.h * .5f - 4.f);
    auto fade = [&](float t) { return width ? std::clamp((t - .5f) / width + .5f, 0.f, 1.f) : t < .5f ? 0.f : 1.f; };
    plot(p, g, reach, kSilver, [&](float t) { return 1.f - 2.f * fade(t); });
    plot(p, g, reach, kLime, [&](float t) { return 2.f * fade(t) - 1.f; });
}

// A fifth: pure, it repeats; tempered, it beats. The beat is quicker than life.
void fifth(const Cell& p)
{
    const Rect g = p.graph();
    const float off = p.get(kTuning) ? 0.f : .55f;
    axis(p, g);
    plot(p, g, std::min(46.f, g.h * .5f - 4.f), p.ink, [&](float t) {
        return .5f * (std::sin(kTurn * 6.f * t) + std::sin(kTurn * (9.f + off) * t + 2.f * off));
    });
}

// The voices of a stack, by the rule of the sound (stereo.cpp). Of one that is off, the first voice sounds alone in the
// middle, and the others stand where they would come in.
struct Stacked
{
    bool on;
    int n;
    float side, middle, spread, width, pan;
    explicit Stacked(const double* p)
        : on(p[0] > 1. && p[2] != 0.), n(p[0] > 1. ? int(p[0]) : 3), side(float(p[2]) / n), middle(1.f - (n - 1) * side),
          spread(float(p[1])), width(float(p[3])), pan(float(p[5]))
    {
    }
    bool sounds(int i) const { return on || i == 0; }
    uint32_t tone(int i, uint32_t ink) const
    {
        return sounds(i) ? shade(kRail, ink, 110 + unsigned(146 * loud(i))) : kGhost;
    }
    float at(int i) const
    {
        return i == 0 ? (n % 2 || !on ? 0.f : -1.f) :
            (i == n - 1 && n % 2 == 0 ? 1.f : (i % 2 ? -1.f : 1.f) * float((i + 1) / 2) / std::max(1, n / 2));
    }
    float pitch(int i) const { return (i ? at(i) : at(i) * side / middle) * spread; }
    float loud(int i) const { return i || on ? (i ? side : middle) / std::max(side, middle) : 1.f; }
};

// How many voices, as a ladder. The way of a finger from one rung to the next is that of a step of its list.
constexpr int mostVoices = 8;
Rect rung(const Rect& cell, int x, int i)
{
    const int pitch = std::min(24, (cell.h - 23) / mostVoices), low = cell.y + (cell.h + mostVoices * pitch) / 2;
    return {x - 21, low - (i + 1) * pitch + 3, 43, pitch - 6};
}
void ladder(const Cell& p, int count)
{
    for (int i = 0; i < mostVoices; ++i)
    {
        const Rect step = rung(p.r, p.x, i);
        if (i < count)
            p.c.round(step, 3, shade(p.ink, 0xff12171a, 40), shade(p.ink, 0xff12171a, 110));
        else
            p.c.rim(step, 3, kKeyEdge);
    }
}

// A stack as a pad: how far the voices spread in pitch across, and up how much there is of the others against the one
// in the middle. They end at the cursor's height.
void stack(const Cell& p, Rect g, const double* values, bool held)
{
    const Rect range = cursorRange(g);
    const Stacked s(values);
    const Point at = cursorAt(range, float(values[1]), float(values[2]));
    const float middle = range.x + range.w * .5f, low = range.y + range.h - 1.f;
    p.c.fill({g.x + 1, int(low) + 5, g.w - 2, 1}, kGrid);
    p.c.fill({int(middle), g.y + 1, 1, g.h - 2}, kGrid);
    for (int i = s.n - 1; i >= 0; --i)
    {
        const float x = middle + s.pitch(i) * (range.w * .5f - 8.f), top = i ? float(at.y) : float(range.y);
        const uint32_t tone = s.tone(i, p.ink);
        if (s.sounds(i))
            p.c.stroke(x, low, x, top, 5.f, tone, 40);
        p.c.stroke(x, low, x, top, 1.6f, tone);
        p.c.dot(x, top, 4.5f, tone);
    }
    drop(p.c, g, at, held);
}

// The voices between the speakers.
void places(const Cell& p, const double* values)
{
    const Stacked s(values);
    const float low = p.middle() + 46.f, x = float(p.x);
    for (float side : {-40.f, 40.f})
        p.c.dot(x + side, low - 92.f, 2.5f, kRail);
    for (int i = s.n - 1; i >= 0; --i)
    {
        const float place = std::clamp(s.at(i) * s.width * (1.f - std::abs(s.pan)) + s.pan, -1.f, 1.f);
        const float dx = 40.f * place, dy = 100.f - 8.f * place * place;
        const uint32_t tone = s.tone(i, p.ink);
        p.c.stroke(x, low, x + dx, low - dy, 1.f, tone);
        p.c.dot(x + dx, low - dy, 4.f, tone);
    }
    p.c.dot(x, low, 3.f, kSoft);
}

// Where the voices begin in the cycle.
void starts(const Cell& p, const double* values)
{
    const Rect g = p.graph();
    const Stacked s(values);
    const float reach = std::min(46.f, g.h * .5f - 8.f);
    float points[kMaxTrace];
    for (int i = 0; i < g.w; ++i)
        points[i] = p.middle() - reach * std::sin(kTurn * i / g.w);
    axis(p, g);
    p.c.curve(g.x, points, g.w, 1.f, kRail);
    for (int i = s.n - 1; i >= 0; --i)
    {
        const float at = float(values[4]) * i / s.n;
        p.c.dot(g.x + .5f + at * (g.w - 1), p.middle() - reach * std::sin(kTurn * at), 4.f, s.tone(i, p.ink));
    }
}

constexpr int panWidth = 88;
void balance(const Cell& p, float pan)
{
    constexpr int reach = panWidth / 2;
    const float y = p.middle(), x = p.x + reach * pan;
    p.c.stroke(float(p.x - reach), y, float(p.x + reach), y, 3.f, kRail);
    p.c.fill({p.x, int(y) - 12, 1, 24}, kFaint);
    if (pan)
        p.c.stroke(float(p.x), y, x, y, 3.f, p.ink);
    p.c.dot(x, y, 8.f, kGlint);
    center(p.c, p.x - reach, int(y) + 22, "L", small, kSoft);
    center(p.c, p.x + reach, int(y) + 22, "R", small, kSoft);
}

constexpr int faderHeight(int cell) { return cell - 32; }
// An amount as a column of light, from its lowest value or from zero in the middle.
void fader(const Cell& p, const ParamInfo& param, bool held)
{
    constexpr int half = 21;
    const Rect bar{p.x - half, p.r.y + 16, 2 * half + 1, faderHeight(p.r.h)};
    const bool signedRange = param.min < 0. && param.max == -param.min;
    const double now = (p.values[synthIndex(SynthParam(param.id))] - param.min) / (param.max - param.min);
    const int low = bar.y + bar.h, zero = signedRange ? bar.y + bar.h / 2 : low, at = low - int(now * bar.h + .5);
    p.c.round(bar, 4, 0xff161c20, 0xff12171a);
    if (at < zero)
        p.c.round({bar.x, at, bar.w, zero - at}, 2, shade(p.ink, 0xff12171a, 110), shade(p.ink, 0xff12171a, 215));
    else if (at > zero)
        p.c.round({bar.x, zero, bar.w, at - zero}, 2, shade(p.ink, 0xff12171a, 215), shade(p.ink, 0xff12171a, 110));
    if (signedRange)
        p.c.fill({bar.x - 6, zero, bar.w + 12, 1}, kFaint);
    if (param.id == kLevel) // full level
        p.c.fill({bar.x - 6, low - int(48. / 54. * bar.h), bar.w + 12, 1}, kFaint);
    const float y = std::clamp(at, bar.y + 1, low - 1) + .5f;
    p.c.stroke(bar.x + 1.f, y, bar.x + bar.w - 1.f, y, held ? 5.f : 4.f, p.ink, 44);
    p.c.stroke(bar.x + 1.f, y, bar.x + bar.w - 1.f, y, held ? 2.4f : 1.6f, held ? kGlint : p.ink);
}

// Pitch and master pan have no patch setting of their own. They remain on the encoder of a target, as do all others.
int destinationFor(SynthParam id)
{
    constexpr SynthParam knobs[] = {
        {}, kCutoff, kResonance, {}, kDetune, kMix1, kMix2, kSub, kNoise, kPulse, kDrive, kLevel,
        kOsc1Shape, kOsc2Shape, kOsc1Morph, kOsc2Morph, kOsc1WarpAmount, kOsc2WarpAmount, kSubWidth,
        kUni1Detune, kUni2Detune, kUni1Blend, kUni2Blend, kUni1Width, kUni2Width, kUni1Pan, kUni2Pan,
        kADrive, kAFm, kAWet, kBCutoff, kBRes, kBDrive, kBWet, kFilterEnv, kKeyTrack, kLfoPitch,
        kLfoFilter, kLfoRate, kLfo2Rate, kLfo3Rate, kLfo4Rate, kInputTrim, {}
    };
    static_assert(std::size(knobs) == dstCount);
    for (int i = 1; i < dstCount; ++i)
        if (id && knobs[i] == id)
            return i;
    return dstOff;
}

// The eight routes, two to a page and a page to a row. A target is a button too: it picks from the pages.
constexpr int depthWidth = 88;
Rect routeKey(Rect r, int x) { return {x - 57, r.y + 7, 114, r.h - 14}; }

void routeCell(const Cell& p, int width, int route, const ParamInfo* params, bool shown, int pressed, bool fine)
{
    Canvas& c = p.c;
    const uint32_t first = synthIndex(kRoute1Source) + 3 * route;
    const double *value = p.values + first, amount = value[2];
    const bool on = value[0] != 0. && value[1] != 0., held = pressed == 2;
    const int slot = route % 2 * 3, y = p.r.y + p.r.h / 2;
    const int source = columnMiddle(width, slot), target = columnMiddle(width, slot + 1), depth = columnMiddle(width, slot + 2);
    char text[24] = {char('1' + route), 0};
    c.text(p.r.x + 7, p.r.y + 7, text, small, shown ? kLime : kFaint);
    if (fine)
        c.text(p.r.x + p.r.w - 7 - Canvas::ink("Fine", small).to, p.r.y + 7, "Fine", small, kInk);
    params[first].toText(value[0], text, sizeof text);
    center(c, source, y - 5, text, label, value[0] ? kInk : kFaint);
    const Rect button = routeKey(p.r, target);
    const uint32_t face = pressed == 1 ? 0xff303b41 : kKey;
    c.round(button, radius, face, face);
    c.rim(button, radius, pressed == 1 ? kLime : on ? 0xff7d9440 : kKeyEdge);
    params[first + 1].toText(value[1], text, sizeof text);
    center(c, target, y - 5, value[1] ? text : "Pick", label, value[1] ? kInk : kSoft);
    // The depth runs from the middle, either way.
    params[first + 2].toText(amount, text, sizeof text);
    center(c, depth, y - 12, text, small, held ? kGlint : on ? kInk : kFaint);
    constexpr int reach = depthWidth / 2;
    const float to = depth + reach * float(amount), line = y + 9.f;
    c.stroke(float(depth - reach), line, float(depth + reach), line, 2.5f, kRail);
    if (amount)
        c.stroke(std::min(to, float(depth)), line, std::max(to, float(depth)), line, 2.5f, held ? kGlint : on ? kLime : kFaint);
    c.fill({depth, int(line) - 5, 1, 10}, kSoft);
}

// The settings that a cell shows, besides the values under it.
struct Inputs
{
    SynthParam id[16];
    int n = 0;
    void add(SynthParam p)
    {
        if (p)
            id[n++] = p;
    }
    void add(std::initializer_list<SynthParam> list)
    {
        for (const auto p : list)
            add(p);
    }
    // One oscillator, with what it hears of the other. A cell may show its target before any of it sounds.
    void addOsc(bool second, const double* values, bool target = false)
    {
        auto get = [&](SynthParam p) { return values[synthIndex(p)]; };
        const bool fm = get(second ? kOsc2Warp : kOsc1Warp) == kWarpFm;
        add({kOsc1Shape, kOsc1Morph, kOsc1Warp, kOsc1WarpAmount}, second && !fm);
        add({kOsc2Shape, kOsc2Morph, kOsc2Warp, kOsc2WarpAmount}, !second && !fm);
        add(second ? kOsc2 : kOsc1);
        if (fm)
            add(second ? kOsc1 : kOsc2);
        if (fm || target || get(second ? kOsc2 : kOsc1) == 1. || get(second ? kOsc2Morph : kOsc1Morph))
            add(kPulse);
    }

  private:
    void add(std::initializer_list<SynthParam> list, bool skip)
    {
        if (!skip)
            add(list);
    }
};
} // namespace

void SynthScreen::open(int width, int height)
{
    close();
    width_ = width;
    height_ = height;
    fullLayout_ = width >= 710 && height >= 250;
    if (!fullLayout_)
    {
        bank_ = -1;
        showFilter(false); // there is no room for the tabs
    }
    checkFilters();
    place();
    // The host's encoder page may have moved while the screen was closed, and a track switch rebuilds its encoders.
    synth_.suggestPage(pageOf(bank_));
    synth_.screenRendered();
}

// Everything below the views, and below the names of the pages that a view has.
Rect SynthScreen::content() const
{
    const int top = header + (bank_ < 0 ? 0 : bankHeight + 4);
    return {0, top, width_, height_ - top};
}

// What a page does not show has no rectangle.
void SynthScreen::place()
{
    valid_ = false;
    for (auto& r : rect_)
        r = {};
    if (!fullLayout_)
    {
        // Two oscillators over each other and the filter, or the filter alone.
        const bool roomy = width_ >= 370 && height_ >= 170;
        if (roomy)
        {
            rect_[kCell1] = {0, 0, 168, height_ / 2 - 2};
            rect_[kCell1 + 1] = {0, height_ / 2 + 2, 168, height_ - height_ / 2 - 2};
        }
        const int left = roomy ? 172 : 0;
        rect_[kCell1 + 3] = {left, 0, width_ - left, height_};
        return;
    }
    const int brand = columnEdge(width_, 1);
    rect_[kBrand] = {0, 0, brand - 26, header};
    rect_[kVoice] = {brand - 26, 0, 26, header};
    rect_[kViews] = {brand, 0, width_ - brand, header};
    if (bank_ >= 0)
        rect_[kBanks] = {0, header, width_, bankHeight};
    const Rect all = content();
    if (showsRoutes(bank_))
    {
        const int h = (all.h - 3 * gutter) / 4;
        for (int route = 0; route < 8; ++route)
        {
            const int row = route / 2;
            rect_[kCell1 + route] = over(width_, route % 2 * 3, 3, all.y + row * (h + gutter), row < 3 ? h : all.h - 3 * (h + gutter));
        }
        return;
    }
    const int page = pageOf(bank_);
    for (int slot = 0; slot < columns; ++slot)
    {
        if (layouts[page][slot] == More)
            continue;
        Rect& r = rect_[kCell1 + slot];
        r = over(width_, slot, spanOf(page, slot), all.y, all.h);
        if (layouts[page][slot] == Pad)
        {
            rect_[kModes] = {r.x, r.y, r.w, modeHeight};
            r.y += modeHeight;
            r.h -= modeHeight;
        }
    }
}

// The window of a pad inside its cell.
Rect SynthScreen::padArea(int slot) const
{
    const Rect r = rect_[kCell1 + slot];
    if (!fullLayout_ || layouts[pageOf(bank_)][slot] != Pad)
        return r.inset(1);
    return {r.x + 1, r.y, r.w - 2, r.h - 1}; // below the tabs
}

// The pad of a setting that stands across it.
int SynthScreen::padOf(SynthParam across) const
{
    for (int slot = 0; slot < columns; ++slot)
        if (!showsRoutes(bank_) && isPad(layouts[pageOf(bank_)][slot]) && card(slot) == across)
            return slot;
    return -1;
}

SynthParam SynthScreen::card(int slot) const
{
    return static_cast<SynthParam>(synth_.encoder(pageOf(bank_), slot));
}

// The filters have tabs once either one has a type.
bool SynthScreen::twoFilters() const
{
    return synth_.value(synthIndex(kFilterA)) || synth_.value(synthIndex(kFilterB));
}

// The filter in the windows of the pages that show either one. Their encoders turn that one.
void SynthScreen::showFilter(bool second)
{
    if (second == filterB_)
        return;
    endDrag();
    filterB_ = second;
    synth_.pagesChanged();
}
void SynthScreen::checkFilters()
{
    if (! twoFilters())
        showFilter(false);
}

// The encoder under a point of the cells.
int SynthScreen::slotAt(int x, int y) const
{
    if (fullLayout_)
        return content().contains(x, y) ? columnAt(width_, x) : -1;
    for (int slot = 0; slot < columns; ++slot)
        if (rect_[kCell1 + slot].contains(x, y))
            return slot;
    return -1;
}

bool SynthScreen::differs(Panel panel, const View& a, const View& b) const
{
    auto changed = [&](SynthParam id) {
        return a.get(id) != b.get(id) || (a.drag == id) != (b.drag == id) ||
               (a.drag == id && (a.fine != b.fine || a.pad != b.pad));
    };
    const int page = pageOf(a.bank);
    if (panel == kVoice)
        return a.voices != b.voices;
    if (panel == kBanks)
        return a.bank != b.bank; // of the pages, only those of the routes keep their cells
    if (panel == kModes)
    {
        // The edge around it and the window is one.
        auto held = [](const View& v) {
            return v.drag == kCutoff || v.drag == kResonance || v.drag == kBCutoff || v.drag == kBRes;
        };
        return changed(kMode) || changed(kFilterA) || changed(kFilterB) || a.filterB != b.filterB || held(a) != held(b);
    }
    if (panel < kCell1)
        return false;
    int slot = panel - kCell1;
    if (showsRoutes(a.bank))
    {
        const auto first = SynthParam(kRoute1Source + 3 * slot);
        auto shown = [&](const View& v) { return v.bank == bankOf(firstRoutes + slot / 2); };
        return changed(first) || changed(SynthParam(first + 1)) || changed(SynthParam(first + 2)) || shown(a) != shown(b);
    }
    Inputs in;
    const Kind kind = layouts[page][slot];
    for (int i = 0; i < spanOf(page, slot); ++i)
        in.add(card(slot + i));
    const SynthParam id = card(slot);
    switch (kind)
    {
    case Slices: case Base: case Target: case Warped:
        in.addOsc(id == kOsc2 || (id >= kOsc2Warp && id <= kOsc2WarpAmount) || id == kOsc2Shape || id == kOsc2Morph, a.v,
                  kind == Slices || kind == Target);
        break;
    case Level:
        if (id == kMix1 || id == kMix2)
            in.addOsc(id == kMix2, a.v);
        else if (id == kSub)
            in.add({kSubShape, kSubWidth});
        break;
    case Pad:
        if (a.filterB != b.filterB)
            return true;
        in.add({id == kBCutoff ? kFilterB : kFilterA, id == kBCutoff ? SynthParam{} : kMode});
        break;
    case Cutoff: in.add({kFilterA, kMode, kResonance}); break;
    case Type: in.add(id == kFilterA ? kMode : SynthParam{}); break;
    case Drive: in.add({kDriveCurve, kDrive}); break;
    case Sweep: case Fall:
        if (id == kPitchStart)
            break;
        in.add({kFilterEnv, kFilterDecay});
        if (a.get(kFilterDecay) == 0.)
            in.add({kAttack, kDecay, kSustain, kRelease});
        break;
    case Lfo: in.add(id == kLfoRate ? kLfoPhase : SynthParam{}); break;
    case Notes: in.add(kGlide); break;
    case Spread: case Places: case Starts:
        for (int i = 0; i < columns; ++i) // the voices, their levels and pan
            in.add(card(i));
        break;
    default: break;
    }
    if (kind == Slices && bank_ < 0 && a.selected != b.selected)
        return true;
    return std::any_of(in.id, in.id + in.n, changed);
}

void SynthScreen::draw(Canvas& c, Panel panel, const View& v)
{
    const Rect r = rect_[panel];
    switch (panel)
    {
    case kBrand:
    case kVoice:
    {
        // The name and its light share the first column. Their plate has the colour of the host's dark pages, and
        // shows on a light one.
        const Rect plate = over(width_, 0, 1, 0, keyHeight);
        c.clear(r);
        if (pick_)
        {
            key(c, plate, "Cancel", false);
            return;
        }
        constexpr int lampSize = 15, lampGap = 6;
        const int left = plate.x + (plate.w - panel_art::logoWidth - lampGap - lampSize) / 2;
        c.cell(plate, radius, kPage, kPage);
        if (panel == kBrand)
            c.image(left, (plate.h - panel_art::logoHeight) / 2, panel_art::logo, panel_art::logoCover,
                    panel_art::logoWidth, panel_art::logoHeight);
        else
            lamp(c, left + panel_art::logoWidth + lampGap + .5f * lampSize, .5f * plate.h, v.voices != 0);
        return;
    }
    case kViews:
        c.clear(r);
        for (int i = 0; i < viewCount; ++i)
        {
            const Rect at = over(width_, i + 1, 1, 0, keyHeight);
            const bool here = i == viewOf(v.bank);
            if (!pick_)
                key(c, at, views[i], here);
            else if (i == 0) // what to do now stands in the light, beside the way out
                key(c, at, "Pick a target", true);
            else
            {
                key(c, at, views[i], false);
                if (here)
                    c.rim(at, radius, kLime);
            }
        }
        return;
    case kBanks:
        // Plain names over their encoders, as the host names its own pages.
        for (int i = 0; i < columns; ++i)
        {
            const Rect tab = over(width_, i, 1, r.y, r.h);
            const bool active = i == v.bank % columns;
            c.cell(tab, radius, 0xff101517, 0xff101517);
            center(c, tab, r.y + 10, banks[v.bank / columns * columns + i].name, label, active ? kLime : kSoft);
            if (active)
                c.fill({tab.x + 6, r.y + r.h - 3, tab.w - 12, 2}, kLime);
        }
        return;
    default:
        break;
    }

    const int page = pageOf(v.bank);
    if (showsRoutes(v.bank))
    {
        const int route = panel - kCell1;
        const bool shown = v.bank == bankOf(firstRoutes + route / 2);
        const int pressed = v.drag ? int(v.drag) - int(kRoute1Source) - 3 * route : -1;
        const bool here = pressed >= 0 && pressed < 3;
        ground(c, r, here ? kLime : shown ? 0xff7d9440 : kEdge);
        routeCell({c, r, 0, kLime, v.v}, width_, route, &synth_.param(0), shown, here ? pressed : -1,
                  here && v.fine);
        if (here && pressed != 1) // the target is a button, and lights up itself
            underFinger(c, r, columnMiddle(width_, route % 2 * 3 + pressed), kLime);
        shadeForPick(c, r, route % 2 * 3, 3);
        return;
    }
    int slot = panel - kCell1;
    Rect whole = r;
    if (panel == kModes || layouts[page][slot] == Pad)
    {
        for (slot = 0; layouts[page][slot] != Pad; ++slot)
            ;
        whole = rect_[kModes].unite(rect_[kCell1 + slot]);
    }
    const int span = spanOf(page, slot);
    const SynthParam id = card(slot);
    int held = -1;
    for (int i = 0; i < span; ++i)
        if (v.drag && v.drag == card(slot + i))
            held = i;
    // A cell lights up under a finger.
    ground(c, whole, held >= 0 ? inkOf(id) : bank_ < 0 && v.selected == id ? (id == kOsc1 ? 0xff7d9440 : 0xff66718a) : kEdge);
    if (panel == kModes)
    {
        if (!pick_)
            modes(c, r, &synth_.param(0), v.v, isFilterPage(page) || v.get(kFilterA) || v.get(kFilterB),
                  id == kBCutoff);
        shadeForPick(c, whole, slot, span);
        return;
    }
    const auto& param = synth_.param(synthIndex(id));
    const Cell p{c, whole, columnMiddle(width_, slot), inkOf(id), v.v};
    const double* voices = v.v + synthIndex(page == 13 ? kUni2Count : kUni1Count);
    switch (layouts[page][slot])
    {
    case Slices:
    {
        WarpOsc pair[2]{};
        readPair(pair, v.v);
        waveStack(c, whole.inset(3), pair, int(v.get(kOsc1)), int(v.get(kOsc2)), float(v.get(kPulse)), p.ink == kSilver, p.ink);
        break;
    }
    case Base: single(p, id, false); break;
    case Target: single(p, id, true); break;
    case Warped: warped(p, id == kOsc2Warp); break;
    case Drift: drift(p); break;
    case Level: level(p, id); break;
    case SubWave:
    {
        const Rect g = p.graph();
        float points[kMaxTrace];
        sourceWave(p, kSub, points, g.w);
        for (int i = 0; i < g.w; ++i)
            points[i] = p.middle() - points[i] * 54.f;
        axis(p, g);
        if (v.get(kSubShape) != kSubPulse) // the width waits for the pulse
            ghost(p, g, 54.f, [&](float t) { return pulseMean(2.f * t, 2.f / g.w, subWidth(p.get(kSubWidth))); });
        lit(p, g, points, p.ink);
        break;
    }
    case Colour: colour(p, int(v.get(id))); break;
    case Pad: case Fall: case Spread:
    {
        const Rect outer = c.clip(), g = padArea(slot);
        c.setClip(outer.intersect(g)); // the cursor stays inside its window
        if (id == kFilterDecay)
            fall(p, g, held >= 0);
        else if (id == kUni1Detune || id == kUni2Detune)
            stack(p, g, voices, held >= 0);
        else
            filterWindow(p, g, id == kBCutoff, held >= 0);
        c.setClip(outer);
        break;
    }
    case Cutoff:
        answer(p, v.get(kFilterA) ? 3 + int(v.get(kFilterA)) : int(v.get(kMode)), float(v.get(kCutoff)), float(v.get(kResonance)));
        break;
    case Type:
    {
        const int type = int(v.get(id));
        answer(p, id == kFilterB ? type - 1 : id == kFilterA && type ? 3 + type : int(v.get(kMode)), .5f, .5f);
        break;
    }
    case Drive: bend(p, id == kDriveCurve ? kDrive : id); break;
    case Fm: shaken(p); break;
    case Routing: routing(p, v.get(kRouting) != 0.); break;
    case Stages: stages(p, width_, slot, id, span, held); break;
    case Sweep: sweep(p, id == kPitchStart); break;
    case Lfo: lfo(p, id); break;
    case Depth: depth(p, id); break;
    case Phase: begins(p, id); break;
    case Glide: glide(p); break;
    case Pulse: pulse(p); break;
    case Slope: slope(p, id); break;
    case Notes: notes(p); break;
    case Rise: rise(p); break;
    case Blend: crossing(p); break;
    case Pure: fifth(p); break;
    case Voices: ladder(p, int(v.get(id))); break;
    case Places: places(p, voices); break;
    case Starts: starts(p, voices); break;
    case Pan: balance(p, float(v.get(id))); break;
    case Fader: fader(p, param, held >= 0); break;
    default: break;
    }
    if (held >= 0 && !v.pad)
        underFinger(c, whole, columnMiddle(width_, slot + held), p.ink);
    if (v.fine && held >= 0)
        center(c, columnMiddle(width_, slot + held), whole.y + whole.h - 15, "Fine", small, kInk);
    shadeForPick(c, whole, slot, span);
}

// While a target is being picked, what can be one has a frame and some light, and the rest steps back.
void SynthScreen::shadeForPick(Canvas& c, const Rect& cell, int slot, int span) const
{
    if (!pick_)
        return;
    for (int i = slot; i < slot + span; ++i)
    {
        const Rect column = over(width_, i, 1, cell.y, cell.h), frame = column.inset(4);
        if (!destinationFor(card(i)))
        {
            c.fill(column, kPage, 190);
            continue;
        }
        c.round(frame, radius, kLime, kLime, 26);
        c.rim(frame, radius, kLime);
        c.rim(frame.inset(1), radius - 1, kLime);
    }
}

void SynthScreen::chooseBank(int bank)
{
    endDrag();
    const bool stays = bank == bank_ || (showsRoutes(bank) && showsRoutes(bank_));
    bank_ = bank;
    if (!stays)
        place();
    if (bank < 0)
        pick_ = 0;
    else if (!pick_) // a page passed on the way to a target does not count
        lastBank_ = bank;
    synth_.suggestPage(pageOf(bank));
}

void SynthScreen::edit(SynthParam id, double v, PluginBase::Gesture gesture)
{
    synth_.editFromScreen(synthIndex(id), v, gesture);
}

void SynthScreen::pickTarget(int x, int y)
{
    const int slot = showsRoutes(bank_) ? -1 : slotAt(x, y);
    const int dest = slot < 0 ? dstOff : destinationFor(card(slot));
    if (dest || (y < header && x < columnEdge(width_, 1)))
        finishPick(dest);
}

void SynthScreen::finishPick(int dest)
{
    if (dest)
        edit(SynthParam(kRoute1Dest + 3 * (pick_ - 1)), dest, PluginBase::Gesture::Single);
    const int home = bankOf(firstRoutes + (pick_ - 1) / 2);
    pick_ = 0;
    valid_ = false;
    chooseBank(home);
}
// The host's page shows between the cells. Each of the others paints the whole of its own rectangle.
void SynthScreen::clearGaps(Canvas& c) const
{
    for (int y = 0, next = 0; y < c.height(); y = next)
    {
        next = c.height();
        for (int x = 0; x < c.width();)
        {
            Rect right{c.width(), y, 0, 0}; // the next one in this row
            for (int p = 0; p < kPanels; ++p)
            {
                const Rect& r = rect_[p];
                if (r.empty() || p == kBanks || r.y + r.h <= y)
                    continue;
                next = std::min(next, r.y > y ? r.y : r.y + r.h);
                if (r.y <= y && r.x + r.w > x && r.x < right.x)
                    right = r;
            }
            c.clear({x, y, right.x - x, next - y});
            x = right.x + right.w;
        }
    }
}
uint32_t SynthScreen::paint(Canvas& c, bool full, sixteen_screen_rect_t* dirty, uint32_t maxDirty)
{
    synth_.screenRendered(); // from here on, a change asks for a new render
    if (maxDirty == 0)
    {
        // No room to report a rectangle: paint nothing, so that no pixel changes unreported. What changed is painted
        // at the next render.
        if (full)
            valid_ = false;
        return 0;
    }
    if (c.width() != width_ || c.height() != height_)
        open(c.width(), c.height());
    checkFilters();
    View now{};
    now.bank = bank_;
    now.filterB = filterB_;
    now.fine = fine_;
    now.pad = drag_ && axis_ == Axis::Pad;
    for (uint32_t i = 0; i < kSynthParamCount; ++i)
        now.v[i] = synth_.value(i);
    now.voices = synth_.voiceMask();
    // A page of one oscillator lights that one.
    const int page = pageOf(bank_);
    now.selected = page == 9 || page == 12 ? kOsc1 : page == 10 || page == 13 ? kOsc2 : selected_;
    now.drag = drag_;

    full = full || ! valid_;
    Rect painted[kPanels];
    uint32_t count = 0;
    const Rect whole{0, 0, c.width(), c.height()};
    if (full)
    {
        c.setClip(whole);
        clearGaps(c);
    }
    for (int p = 0; p < kPanels; ++p)
    {
        const auto panel = static_cast<Panel>(p);
        if (rect_[p].empty() || (! full && ! differs(panel, now, shown_)))
            continue;
        const Rect r = rect_[p].intersect(whole);
        if (r.empty())
            continue;
        c.setClip(r); // this panel cannot paint outside its own rectangle
        draw(c, panel, now);
        painted[count++] = r;
    }
    shown_ = now;
    valid_ = true;

    // Report what was painted: one rectangle for a full paint (screen.h), else one per panel, or their union when the
    // host has room for fewer.
    auto out = [&](const Rect& r) {
        return sixteen_screen_rect_t{static_cast<int16_t>(r.x), static_cast<int16_t>(r.y),
                                     static_cast<uint16_t>(r.w), static_cast<uint16_t>(r.h)};
    };
    if (full)
    {
        dirty[0] = out({0, 0, c.width(), c.height()});
        return 1;
    }
    if (count > maxDirty)
    {
        Rect all;
        for (uint32_t i = 0; i < count; ++i)
            all = all.unite(painted[i]);
        dirty[0] = out(all);
        return 1;
    }
    for (uint32_t i = 0; i < count; ++i)
        dirty[i] = out(painted[i]);
    return count;
}

bool SynthScreen::begin(int x, int y)
{
    using G = PluginBase::Gesture;
    opened_ = false;
    lastX_ = x;
    lastY_ = y;
    if (rect_[kViews].contains(x, y))
    {
        // A view opens on the page it was last left on when that is the latest one, else on its first.
        const int view = columnAt(width_, x) - 1;
        if (view == 0 && pick_) // it says so there
            return true;
        if (view != viewOf(bank_))
            chooseBank(view == 0 ? -1 : view == viewOf(lastBank_) ? lastBank_ : (view - 1) * columns);
        else // the host may have gone to another
            synth_.suggestPage(pageOf(bank_));
        opened_ = pick_ != 0;
        return true;
    }
    if (rect_[kBanks].contains(x, y))
    {
        chooseBank(bank_ / columns * columns + columnAt(width_, x));
        opened_ = pick_ != 0;
        return true;
    }
    if (pick_)
    {
        pickTarget(x, y);
        return true;
    }
    axis_ = Axis::Pending;
    started_ = false;
    if (const Rect bar = rect_[kModes]; bar.contains(x, y))
    {
        const bool page = isFilterPage(pageOf(bank_)), two = page || twoFilters();
        const Rect tabs = modeBar(bar);
        const int count = two ? 2 : 4, tab = std::clamp((x - tabs.x) * count / tabs.w, 0, count - 1);
        if (page)
            chooseBank(bankOf(14 + tab));
        else if (two)
        {
            showFilter(tab);
            synth_.suggestPage(pageOf(bank_));
        }
        else if (tab != synth_.value(synthIndex(kMode)))
            edit(kMode, tab, G::Single);
        return true;
    }
    const int slot = slotAt(x, y);
    if (slot < 0)
        return false;
    for (int first = 0; first < columns && !showsRoutes(bank_); ++first)
        if (isPad(layouts[pageOf(bank_)][first]) && rect_[kCell1 + first].contains(x, y))
        {
            drag_ = card(first);
            axis_ = Axis::Pad;
            move(x, y);
            return true;
        }
    // A finger over an encoder turns it.
    drag_ = card(slot);
    if (showsRoutes(bank_))
    {
        int row = 0;
        while (row < 3 && y >= rect_[kCell1 + 2 * row + 2].y)
            ++row;
        if (const int bank = bankOf(firstRoutes + row); bank != bank_)
        {
            chooseBank(bank); // the encoders come to the route
            opened_ = true;
        }
        drag_ = SynthParam(kRoute1Source + 6 * row + slot);
    }
    else if (drag_ == kOsc1 || drag_ == kOsc2)
        selected_ = drag_;
    return true;
}

// Whether a tap changes something here.
bool SynthScreen::taps(SynthParam id) const
{
    return id == kOsc1Shape || id == kOsc2Shape || synth_.param(synthIndex(id)).flags & CLAP_PARAM_IS_ENUM;
}

// Where a setting is drawn as something to hold, how many pixels that goes for the whole range. It stays under the
// finger. Other settings answer 0, and a finger goes 160 pixels for theirs.
int SynthScreen::handle(bool horizontal) const
{
    if (!fullLayout_)
        return 0;
    if (showsRoutes(bank_))
        return horizontal && (drag_ - kRoute1Source) % 3 == 2 ? depthWidth : 0;
    const int page = pageOf(bank_);
    for (int slot = 0; slot < columns; ++slot)
    {
        if (card(slot) != drag_)
            continue;
        int first = slot;
        while (layouts[page][first] == More)
            --first;
        const Rect cell = rect_[kCell1 + first];
        const bool sustain = slot - first == spanOf(page, first) - 2;
        switch (layouts[page][first])
        {
        case Fader: return horizontal ? 0 : faderHeight(cell.h);
        case Slope: return horizontal ? 0 : slopeHeight(cell.h);
        case Pan: return horizontal ? panWidth : 0;
        case Phase: return horizontal ? cell.w - 18 : 0;
        case Stages:
            if (sustain)
                return horizontal ? 0 : contourHeight(cell.h);
            return horizontal ? columnEdge(width_, slot + 1) - columnEdge(width_, slot) - 2 * stageInset : 0;
        default: return 0;
        }
    }
    return 0;
}

void SynthScreen::move(int x, int y)
{
    using G = PluginBase::Gesture;
    if (axis_ == Axis::Pad)
    {
        const int slot = padOf(drag_);
        const Rect r = cursorRange(padArea(slot));
        auto update = [&](SynthParam id, int way, int whole) {
            const auto& param = synth_.param(synthIndex(id));
            // Zero in the middle takes the pixel on either side too. More would let the finger slip off the cursor.
            const bool rests = param.min < 0. && std::abs(2 * way - whole) <= 2;
            const double at = rests ? .5 : std::clamp(double(way) / std::max(1, whole), 0., 1.);
            const double next = param.min + at * (param.max - param.min);
            if (!started_ || next != synth_.value(synthIndex(id)))
                edit(id, next, started_ ? G::None : G::Begin);
        };
        update(drag_, x - r.x, r.w - 1);
        update(card(slot + 1), r.y + r.h - 1 - y, r.h - 1);
        started_ = true;
        return;
    }
    // Allow a little finger wobble, then lock the dominant direction. The other
    // axis becomes a precision modifier. Preserve partial steps and discard overshoot.
    x = std::clamp(x, 0, width_ - 1);
    y = std::clamp(y, 0, height_ - 1);
    const auto& param = synth_.param(synthIndex(drag_));
    const bool stepped = param.flags & CLAP_PARAM_IS_STEPPED;
    const int step = (param.flags & CLAP_PARAM_IS_ENUM) && param.max < 16 ? 24 : 8;
    if (axis_ == Axis::Pending)
    {
        // Where a tap does something, only a longer way is a drag: the first step of a list, or the start of a range.
        constexpr int wobble = 4;
        const int dx = x - lastX_, up = lastY_ - y, far = std::max(std::abs(dx), std::abs(up));
        const bool waits = taps(drag_);
        // The finger can't leave the canvas. Close to an edge, all the way to it is a drag as well.
        const bool across = std::abs(dx) > std::abs(up);
        const int room = across ? (dx < 0 ? lastX_ : width_ - 1 - lastX_) : (up > 0 ? lastY_ : height_ - 1 - lastY_);
        const int start = waits ? std::clamp(room, slide / 2, slide) : wobble;
        if (far < start)
            return;
        axis_ = across ? Axis::Horizontal : Axis::Vertical;
        const int spent = waits ? start - (stepped ? step : 0) : 0;
        if (axis_ == Axis::Horizontal)
            lastX_ += dx < 0 ? -spent : spent;
        else
            lastY_ -= up < 0 ? -spent : spent;
        grip_ = synth_.value(synthIndex(drag_));
    }
    const int dx = x - lastX_, up = lastY_ - y;
    const bool horizontal = axis_ == Axis::Horizontal;
    const int travel = horizontal ? dx : up, way = handle(horizontal);
    fine_ = (way || !stepped) && std::abs(horizontal ? up : dx) >= 36;
    const double now = synth_.value(synthIndex(drag_)), whole = param.max - param.min;
    double next = 0;
    int used = travel;
    if (way)
    {
        // Past an end the handle waits for the finger to come back to it.
        grip_ += travel * whole / (way * (fine_ ? 8. : 1.));
        next = std::clamp(stepped ? std::round(grip_) : grip_, param.min, param.max);
    }
    else
    {
        const double amount = stepped ? travel / step : travel * whole / (fine_ ? 1280. : 160.);
        next = std::clamp(now + amount, param.min, param.max);
        const bool limit = (travel < 0 && next == param.min) || (travel > 0 && next == param.max);
        if (stepped && !limit)
            used = travel / step * step;
    }
    if (horizontal)
        lastX_ += used;
    else
        lastY_ -= used;
    if (now != next)
    {
        edit(drag_, next, started_ ? G::None : G::Begin);
        started_ = true;
    }
}

void SynthScreen::endDrag(bool release)
{
    if (!drag_)
        return;
    using G = PluginBase::Gesture;
    const SynthParam id = drag_;
    if (started_)
    {
        edit(id, synth_.value(synthIndex(id)), G::End);
        if (axis_ == Axis::Pad)
        {
            const SynthParam other = card(padOf(id) + 1);
            edit(other, synth_.value(synthIndex(other)), G::End);
        }
    }
    drag_ = {};
    fine_ = false;
    if (!started_ && release && axis_ == Axis::Pending)
        tap(id);
}

// A finger that came and went without a move.
void SynthScreen::tap(SynthParam id)
{
    using G = PluginBase::Gesture;
    if (id >= kRoute1Source)
    {
        const int route = (id - kRoute1Source) / 3;
        if ((id - kRoute1Source) % 3 == 1)
        {
            pick_ = route + 1;
            valid_ = false;
            chooseBank(bankOf(0));
            return;
        }
        if (opened_) // it has brought the encoders
            return;
    }
    // A finished morph sounds as its target.
    if (bank_ < 0 && (id == kOsc1 || id == kOsc2) && synth_.value(synthIndex(id == kOsc1 ? kOsc1Morph : kOsc2Morph)) == 1.)
        id = id == kOsc1 ? kOsc1Shape : kOsc2Shape;
    const auto& param = synth_.param(synthIndex(id));
    const double now = synth_.value(synthIndex(id));
    if (id == kUni1Count || id == kUni2Count)
    {
        const Rect cell = rect_[kCell1];
        int count = 1; // the rung under the finger
        while (count < mostVoices && lastY_ < rung(cell, 0, count - 1).y - 3)
            ++count;
        if (count != now)
            edit(id, count, G::Single);
    }
    else if (id == kOsc1Shape || id == kOsc2Shape)
        edit(id, (int(now * 3 + 1.e-6) + 1) % 4 / 3., G::Single);
    else if (param.flags & CLAP_PARAM_IS_ENUM)
        edit(id, now >= param.max ? param.min : now + 1., G::Single);
}

bool SynthScreen::touch(int32_t phase, int32_t x, int32_t y)
{
    if (phase == SIXTEEN_TOUCH_DOWN)
    {
        const bool interrupted = drag_ != 0;
        endDrag();
        return begin(x, y) || interrupted;
    }
    if (opened_ && pick_)
    {
        // A finger may open a page and slide on to the target.
        if (phase == SIXTEEN_TOUCH_UP)
        {
            opened_ = false;
            if (content().contains(x, y) && std::max(std::abs(x - lastX_), std::abs(y - lastY_)) >= slide)
                pickTarget(x, y);
        }
        return true;
    }
    if (!drag_ || (phase != SIXTEEN_TOUCH_MOVE && phase != SIXTEEN_TOUCH_UP))
        return false;
    move(x, y);
    if (phase == SIXTEEN_TOUCH_UP)
        endDrag(true);
    return true;
}

bool SynthScreen::selectorTurn(int32_t delta)
{
    if (delta == 0)
        return false;
    if (bank_ >= 0)
    {
        chooseBank((bank_ + delta % kSynthBanks + kSynthBanks) % kSynthBanks);
        return true;
    }
    const bool first = selected_ == kOsc1;
    const auto turn = [&](SynthParam id, double next) {
        if (drag_ == id) // one gesture at a time
            endDrag();
        edit(id, next, PluginBase::Gesture::Single);
    };
    if (synth_.value(synthIndex(first ? kOsc1Morph : kOsc2Morph)) == 1.)
    {
        const auto id = first ? kOsc1Shape : kOsc2Shape;
        const double now = synth_.value(synthIndex(id));
        const double anchor = delta > 0 ? std::floor(3 * now + 1.e-6) : std::ceil(3 * now - 1.e-6);
        const double next = std::clamp(anchor + delta, 0., 3.) / 3.;
        if (next == now)
            return false;
        turn(id, next);
        return true;
    }
    const double now = synth_.value(synthIndex(selected_));
    const double next = std::clamp(now + delta, 0., 2.);
    if (next == now)
        return false;
    turn(selected_, next);
    return true;
}

bool SynthScreen::selectorPush()
{
    if (bank_ >= 0)
        chooseBank(-1);
    else
        selected_ = selected_ == kOsc1 ? kOsc2 : kOsc1;
    return true;
}

// ---- The two versions of the extension ------------------------------------------------------------------------

namespace
{
SynthScreen& screenOf(const void* plugin)
{
    return static_cast<Synth*>(PluginBase::from(plugin))->screen();
}

// Version 2 (sixteen/screen.h).
bool preferredSize(const void*, uint16_t* w, uint16_t* h)
{
    *w = SIXTEEN_SCREEN_DEFAULT_WIDTH;
    *h = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    return true;
}
void open2(const void* p, uint16_t w, uint16_t h)
{
    screenOf(p).open(w, h);
}
void close2(const void* p)
{
    screenOf(p).close();
}
uint32_t render2(const void* p, const sixteen_screen_surface_t* s, bool full, sixteen_screen_rect_t* dirty,
                 uint32_t max)
{
    Canvas c(s->pixels, s->width, s->height, s->stride);
    return screenOf(p).paint(c, full, dirty, max);
}
bool touch2(const void* p, int32_t phase, int32_t x, int32_t y)
{
    return screenOf(p).touch(phase, x, y);
}
bool push2(const void* p)
{
    return screenOf(p).selectorPush();
}
bool turn2(const void* p, int32_t delta)
{
    return screenOf(p).selectorTurn(delta);
}

// Version 1 (sixteen/screen-v1.h): a fixed 780 x 285 canvas, rendered at the host's frame rate; render says whether
// anything changed. The same painting, with the dirty list thrown away.
void open1(const void* p)
{
    screenOf(p).open(SIXTEEN_SCREEN_V1_WIDTH, SIXTEEN_SCREEN_V1_HEIGHT);
}
bool render1(const void* p, const sixteen_screen_surface_v1_t* s, bool full)
{
    Canvas c(s->pixels, s->width, s->height, s->stride);
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    return screenOf(p).paint(c, full, dirty, SIXTEEN_SCREEN_MAX_DIRTY) > 0;
}
} // namespace

const sixteen_plugin_screen_t SynthScreen::kVersion2 = {sizeof(sixteen_plugin_screen_t),
                                                        SIXTEEN_SCREEN_VERSION,
                                                        preferredSize,
                                                        open2,
                                                        close2,
                                                        render2,
                                                        touch2,
                                                        turn2,
                                                        push2};

// A null knobs callback lets version 1 hosts page through the parameters six at a time.
const sixteen_plugin_screen_v1_t SynthScreen::kVersion1 = {open1, close2, render1, touch2, turn2, push2, nullptr};

} // namespace kerf
