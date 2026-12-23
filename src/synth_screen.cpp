// SPDX-License-Identifier: MIT
// Kerf's Play and Edit panels. Every region owns its background so an incremental
// render needs no framebuffer copy, timer or history from the audio thread.
#include "synth.h"
#include "units.h"
#include "panel_art.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <iterator>

namespace kerf
{
namespace
{
constexpr uint32_t kGround = 0xff080c10, kGlass = 0xff090f14, kGrid = 0xff1a2b31, kEdge = 0xff37434d,
                   kFace = 0xff171e25, kWell = 0xff252f38, kScale = 0xff62727d, kRail = 0xff42505b,
                   kInk = 0xfff4fafb, kSoft = 0xffbbccd4, kMint = 0xff47f6c8, kIce = 0xffb4fff1,
                   kAmber = 0xffffad61, kFocus = 0xffffe776;
constexpr auto label = Canvas::Label, value = Canvas::Value, display = Canvas::Display;
constexpr SynthParam stages[] = {kAttack, kDecay, kSustain, kRelease};
constexpr int header = 56, gap = 6, modeHeight = 42, footer = 46;
// Navigation follows the signal path. CLAP page IDs keep the original order.
struct Bank { int page; const char* name; };
constexpr Bank banks[] = {
    {0, "SOUND"}, {9, "OSC 1"}, {10, "OSC 2"}, {11, "SUB + NOISE"}, {1, "MIX"}, {8, "TUNING"},
    {12, "UNISON 1"}, {13, "UNISON 2"}, {14, "FILTER A"}, {15, "FILTER B"}, {4, "DRIVE"}, {5, "DYNAMICS"},
    {6, "TRIGGER"}, {2, "AMP ENV"}, {7, "FILTER ENV"}, {3, "LFO 1"}, {16, "ENV 2"}, {17, "ENV 3"},
    {18, "LFO 2-4"}, {19, "MACROS"}, {20, "MOD 1+2"}, {21, "MOD 3+4"}, {22, "MOD 5+6"}, {23, "MOD 7+8"}
};
static_assert(std::size(banks) == kSynthBanks);
constexpr int columns = 6;
constexpr int bankRows = 2;
constexpr const char* sections[] = {"SOUND", "UNISON + FILTER", "ENVELOPES", "MOD MATRIX"};
static_assert(std::size(sections) * columns == kSynthBanks);
constexpr int tabHeight = 36;

void center(Canvas& c, int x, int y, const char* s, Canvas::Face f, uint32_t color)
{
    c.text(x - Canvas::textWidth(s, f) / 2, y, s, f, color);
}

// Fill whole spans between two edges. The same clipped primitive serves
// the small key chamfers and the larger folds under the graphs.
struct Point { int x, y; };

void facet(Canvas& c, Point a, Point b, Point d, uint32_t color)
{
    if (b.y < a.y) std::swap(a, b);
    if (d.y < b.y) std::swap(b, d);
    if (b.y < a.y) std::swap(a, b);
    if (a.y == d.y)
        return;
    const int slope = (d.x - a.x) * 256 / (d.y - a.y);
    int spine = a.x * 256 + 128;
    auto part = [&](Point from, Point to) {
        if (from.y == to.y)
            return;
        const int step = (to.x - from.x) * 256 / (to.y - from.y);
        int edge = from.x * 256 + 128;
        for (int y = from.y; y < to.y; ++y, edge += step, spine += slope)
        {
            const int x = std::min(edge, spine) >> 8;
            c.row(x, y, (std::max(edge, spine) >> 8) + 1, color);
        }
    };
    part(a, b);
    part(b, d);
}

void diamond(Canvas& c, int x, int y, int radius, uint32_t color)
{
    for (int i = -radius; i <= radius; ++i)
    {
        const int w = radius - std::abs(i);
        c.row(x - w, y + i, x + w + 1, color);
    }
}

// Only the two cut corners of a full-panel key expose the backplate.
void corners(Canvas& c, Rect r)
{
    c.fill({r.x + r.w - 6, r.y, 6, 6}, kGround);
    c.fill({r.x, r.y + r.h - 6, 6, 6}, kGround);
}

void key(Canvas& c, Rect r, uint32_t face, uint32_t rim)
{
    constexpr int cut = 6;
    const int right = r.x + r.w - 1, bottom = r.y + r.h - 1;
    c.fill({r.x, r.y + cut, r.w, r.h - cut * 2}, face);
    c.fill({r.x, r.y + cut, 1, r.h - cut * 2}, rim);
    c.fill({right, r.y + cut, 1, r.h - cut * 2}, rim);
    for (int i = 0; i < cut; ++i)
    {
        const int w = r.w - cut + i;
        const int x = right - w + 1;
        c.row(r.x, r.y + i, r.x + w, i ? face : rim);
        c.row(x, bottom - i, x + w, i ? face : rim);
        if (i)
        {
            c.row(r.x, r.y + i, r.x + 1, rim);
            c.row(r.x + w - 1, r.y + i, r.x + w, rim);
            c.row(x, bottom - i, x + 1, rim);
            c.row(right, bottom - i, right + 1, rim);
        }
    }
}

void button(Canvas& c, Rect r, const char* text, bool active, bool view = false)
{
    const int x = r.x + 1, y = r.y + 1, end = r.x + r.w - 2, bottom = r.y + r.h - 2;
    key(c, r, active ? kMint : kWell, active ? kIce : kEdge);
    facet(c, {end - 1, y + 6}, {end - r.w / 3, bottom}, {end - 1, bottom + 1},
          active ? 0xff22c3a3 : 0xff1e252c);
    facet(c, {x, y}, {x + r.w / 3, y}, {x, bottom - 6}, active ? 0xff80ffdc : 0xff313d46);
    const auto color = active ? kGround : kSoft;
    const int mid = r.y + r.h / 2;
    if (view)
    {
        if (text[0] == 'P')
            facet(c, {x + 8, mid - 7}, {x + 18, mid}, {x + 8, mid + 7}, color);
        else
            for (int i = 0; i < 3; ++i)
            {
                c.fill({x + 6, mid - 5 + 5 * i, 13, 1}, color);
                c.fill({x + (i == 1 ? 8 : 14), mid - 6 + 5 * i, 3, 3}, color);
            }
    }
    center(c, r.x + r.w / 2 + (view ? 8 : 0), mid - 5, text, label, color);
}

void sectionIcon(Canvas& c, int x, int y, int group, uint32_t ink)
{
    switch (group)
    {
    case 0:
        for (int i = -2; i <= 2; ++i)
        {
            const int h = i == 0 ? 8 : 8 - std::abs(i) * 3;
            c.fill({x + i * 4, y - h, 2, h * 2}, ink);
        }
        break;
    case 1:
        for (int i = -1; i <= 1; ++i)
        {
            c.line(x - 8, y + i * 5 - 2, x, y + i * 5 + 2, ink);
            c.line(x, y + i * 5 + 2, x + 8, y + i * 5 - 2, ink);
        }
        break;
    case 2:
        c.line(x - 9, y + 6, x - 4, y - 7, ink);
        c.line(x - 4, y - 7, x, y, ink);
        c.line(x, y, x + 5, y, ink);
        c.line(x + 5, y, x + 9, y + 6, ink);
        break;
    case 3:
        for (int i = -1; i <= 1; ++i)
            for (int j = -1; j <= 1; ++j)
                c.fill({x + i * 6 - 1, y + j * 6 - 1, 3, 3}, ink);
        break;
    }
}

void plate(Canvas& c, Rect r)
{
    corners(c, r);
    key(c, r, kFace, kEdge);
    facet(c, {r.x + 1, r.y + 1}, {r.x + 84, r.y + 1}, {r.x + 1, r.y + 37}, 0xff25313a);
}

int modeWidth(Rect r) { return std::clamp((r.w - 84) / 4, 0, 48); }

Rect cursorRange(Rect g)
{
    const int inset = std::min(g.w, g.h) >= 24 ? 10 : 0;
    return {g.x + inset, g.y + inset, g.w - 2 * inset, g.h - 2 * inset};
}

void heading(Canvas& c, Rect r, const char* text, uint32_t color = kMint)
{
    facet(c, {r.x + 8, r.y + 12}, {r.x + 16, r.y + 12}, {r.x + 8, r.y + 29}, color);
    c.text(r.x + 20, r.y + 16, text, label, kInk, 1);
}

void track(Canvas& c, int x, int y, int w, double norm, uint32_t color)
{
    const int end = int(norm * (w - 3) + .5);
    c.fill({x, y, w, 3}, kRail);
    c.fill({x, y, end, 3}, color);
    c.fill({x + end, y - 2, 3, 7}, color);
    if (w >= 96)
        for (int i = 1; i < 12; ++i)
            c.fill({x + w * i / 12, y + 4, 1, i % 3 == 0 ? 3 : 1}, kScale);
}

void grid(Canvas& c, Rect g, int divisions)
{
    c.fill(g, kGlass);
    c.outline(g, 0xff01040a, 1);
    c.fill({g.x, g.y + g.h, g.w, 1}, kEdge);
    for (int n = 1; n < divisions; ++n)
    {
        const int x = g.x + n * g.w / divisions;
        c.column(x, g.y + 1, g.y + g.h - 1, kGrid);
        c.column(x, g.y + 1, g.y + 4, kScale);
    }
    for (int n = 1; n < 4; ++n)
        c.row(g.x + 1, g.y + n * g.h / 4, g.x + g.w - 1, kGrid);
}

constexpr SynthParam waveInputs[] = {kOsc1, kOsc2, kPulse, kOsc1Shape, kOsc2Shape, kOsc1Morph, kOsc2Morph,
                                     kOsc1Warp, kOsc2Warp, kOsc1WarpAmount, kOsc2WarpAmount};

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

// Project a single preview into receding traces. Reuse the same points
// for all layers and keep high-frequency detail on the front edge.
void waveStack(Canvas& c, Rect g, const float* points, int n, uint32_t ink)
{
    const bool wide = g.w > 80;
    const int depth = wide ? std::min(3, (g.h - 10) / 4) : 2;
    const int left = g.x + (g.w - n) / 2 - depth * 2;
    const int mid = g.y + g.h / 2 + depth * 3 / 2;
    const int height = (g.h - depth * 3 - 6) / 2;
    constexpr uint32_t cool[] = {0xff229b89, 0xff14685e, 0xff12443f};
    constexpr uint32_t warm[] = {0xffaf6639, 0xff804926, 0xff543527};
    int y[160];
    for (int i = 0; i < n; ++i)
        y[i] = mid - int(std::clamp(points[i], -1.f, 1.f) * height);
    for (int layer = depth; layer >= 0; --layer)
    {
        const int x = left + layer * 4, dy = 3 * layer;
        const uint32_t color = layer ? (ink == kAmber ? warm : cool)[layer - 1] : ink;
        int prev = 0;
        for (int i = 1; i < n; ++i)
        {
            if (i + 1 < n && y[i + 1] - y[i] == y[i] - y[i - 1])
                continue;
            if (layer)
                c.wire(x + prev, y[prev] - dy, x + i, y[i] - dy, color);
            else
                c.line(x + prev, y[prev], x + i, y[i], color);
            prev = i;
        }
    }
}

void trace(Canvas& c, Rect g, WarpOsc* pair, int a, int b, float pulse, int which, uint32_t ink)
{
    float points[160];
    const int n = std::min(g.w - (g.w > 80 ? 22 : 16), int(std::size(points)));
    if (n < 8 || g.h < 12)
        return;
    previewOscillators(pair, a, b, pulse, which, points, n);
    waveStack(c, g, points, n, ink);
}

void lfoTrace(Canvas& c, Rect g, int shape, uint32_t ink)
{
    // The sample-and-hold example is fixed so opening a page never advances the synth RNG.
    constexpr float example[] = {-.4f, .9f, .2f, -.8f, .65f, -.2f};
    float points[48];
    for (int i = 0; i < 48; ++i)
    {
        const float ramp = (i % 24) / 12.f - 1.f;
        switch (shape)
        {
        case 0: points[i] = std::sin(3.14159265f * (ramp + 1.f)); break;
        case 1: points[i] = 2.f * std::abs(ramp) - 1.f; break;
        case 2: points[i] = ramp; break;
        case 3: points[i] = ramp < 0 ? 1.f : -1.f; break;
        case 4: points[i] = -ramp; break;
        default: points[i] = example[i / 8]; break;
        }
    }
    waveStack(c, g, points, 48, ink);
}

void oscillator(Canvas& c, Rect r, bool first, bool selected, int a, int b, double pulse, double mix, bool held,
                WarpOsc* pair)
{
    plate(c, r);
    if (selected)
        c.fill({r.x + 1, r.y + 1, 55, 3}, first ? kMint : kAmber);
    c.text(r.x + 11, r.y + 11, first ? "OSC 1" : "OSC 2", label, first ? kMint : kAmber, 1);
    const auto& w = pair[first ? 0 : 1];
    const int wave = first ? a : b;
    const char* names[] = {"SAW", "SQUARE", "TRIANGLE"};
    const char* title = w.morph ? "MORPH" : names[wave];
    if (w.morph == 1.f)
    {
        constexpr const char* anchors[] = {"SINE", "TRIANGLE", "SAW", "SQUARE"};
        const int i = int(3 * w.shape + .5f);
        if (std::abs(3 * w.shape - i) < .005f)
            title = anchors[i];
    }
    const int end = r.x + r.w - 12;
    c.text(end - 13 - Canvas::textWidth(title, label), r.y + 11, title, label, kInk);
    c.line(end - 4, r.y + 12, end, r.y + 16, kSoft);
    c.line(end, r.y + 16, end - 4, r.y + 20, kSoft);
    const int y = r.y + r.h - 19;
    const uint32_t color = first ? kMint : kAmber;
    c.text(r.x + 10, y, "MIX", label, kSoft);
    track(c, r.x + 46, y + 4, r.w - 98, mix, held ? kFocus : color);
    char text[12];
    std::snprintf(text, sizeof text, "%.0f%%", mix * 100);
    c.text(end + 2 - Canvas::textWidth(text, label), y, text, label, held ? kFocus : kInk);
    const Rect g{r.x + 8, r.y + 30, r.w - 16, r.h - 58};
    grid(c, g, 6);
    trace(c, g, pair, a, b, float(pulse), first ? 0 : 1, color);
}

// A schematic of the chosen response, sampled once per column of the display.
// No audio analysis or live DSP state is required.
void response(Canvas& c, Rect g, int mode, int x, int y, float resonance, bool held, uint32_t thumbnailInk = 0)
{
    if (g.w < 8 || g.h < 8)
        return;
    const int base = g.y + g.h - 5;
    const float scale = (thumbnailInk ? 5.f : 10.f) / g.w;
    const float q = 1.7f + 5.f * resonance;
    const float peakGain = mode == 3 ? 0.f : mode == 1 ? 0.32f : 0.55f;
    const int left = g.x + 3;
    const int step = g.w >= 200 ? 4 : 2;
    int last = 0, run = left;
    const int final = g.x + g.w - 2;
    for (int i = left; i < final; i += step)
    {
        const float d = (i - x) * scale;
        const float lp = 0.5f - 0.5f * d / std::sqrt(0.35f + d * d);
        const float bell = 1.f / (1.f + q * d * d);
        const float curve[] = {lp, bell, 1.f - lp, 1.f - bell};
        const float peak = peakGain * resonance * bell;
        float shape = curve[mode < 4 ? mode : 0];
        if (mode == 5 || mode == 6)
            shape = lp * lp;
        else if (mode == 7 || mode == 8)
            shape = .5f + (mode == 7 ? .42f : -.42f) * std::cos(6.28f * d);
        else if (mode == 9)
            shape = bell + .6f / (1.f + q * (d - 1.25f) * (d - 1.25f));
        else if (mode == 10)
            shape = 1.f - bell;
        const int top = base - int((g.h - 10) * std::min(1.f, 0.66f * shape + peak));
        // Each interval has a lit upper edge, two folded planes below
        // and three displaced ridges above. The front trace is unshifted.
        if (i > left)
        {
            const int u = i - step;
            // Skip fully attenuated spans. The sample interval is two or four pixels.
            const int delta = top - last;
            const int pixels = last == base && top == base ? 0 : step;
            for (int j = 0; j < pixels; ++j)
            {
                // Project alternating 32-pixel folds onto the available height.
                const int h = base - last - (step == 4 ? j * delta / 4 : j * delta / 2);
                const int pos = (u + j - left) & 63;
                const int fold = pos < 32 ? pos : 64 - pos;
                const int front = (h * fold) >> 5;
                const int back = (h * (32 + fold)) >> 6;
                c.bands(u + j, base - h, base - back, base - front, base,
                        pos < 32 ? 0xff127b70 : 0xff11605d, pos < 32 ? 0xff185459 : 0xff144349,
                        pos < 32 ? 0xff13323c : 0xff193e47);
            }
            // Merge horizontal runs across the passband and floor.
            if (!delta && i + step < final)
                continue;
            auto ridge = [&](int from, int to, int endHeight) {
                for (int j = thumbnailInk ? 0 : 3; j > 0; --j)
                {
                    constexpr uint32_t ridges[] = {0xff1dbfa5, 0xff167975, 0xff114746};
                    const int dx = j * 5, dy = j * 4;
                    const int limit = final - dx - left;
                    const int stop = std::min(to, left + (limit & -step));
                    if (stop > from && std::min(last, endHeight) - dy > g.y + 1)
                        c.wire(from + dx, last - dy, stop + dx, endHeight - dy, ridges[j - 1]);
                }
                c.line(from, last, to, endHeight, thumbnailInk ? thumbnailInk : kMint);
            };
            if (run < u)
                ridge(run, u, last);
            ridge(u, i, top);
            run = i;
        }
        last = top;
    }
    if (thumbnailInk)
        return;
    for (int i = g.x + 3; i < g.x + g.w - 2; i += 6)
        c.row(i, y, i + 2, 0xffdfae76);
    for (int i = g.y + 3; i < base; i += 6)
        c.column(x, i, i + 3, kAmber);
    const int radius = held ? 11 : 9;
    diamond(c, x, y, radius + 2, kGround);
    diamond(c, x, y, radius, held ? kFocus : kAmber);
    diamond(c, x, y, radius - 3, kGround);
    diamond(c, x, y, 2, kInk);
}

void readout(Canvas& c, int x, int y, const char* key, const char* number, const char* unit, bool small)
{
    x = c.text(x, y + 4, key, label, kSoft, small ? 0 : 1) + (small ? 5 : 9);
    x = c.text(x, y + (small ? 2 : 0), number, small ? value : display, kInk) + 4;
    c.text(x, y + (small ? 4 : 7), unit, label, kMint);
}

struct Contour
{
    int x[5], y[5];
};

Rect graph(Rect r) { return {r.x + 10, r.y + modeHeight, r.w - 20, r.h - modeHeight - 64}; }

Contour nodes(Rect g, const double* adsr)
{
    const int left = g.x + 10, right = g.x + g.w - 10, bottom = g.y + g.h - 8;
    const int height = g.h - 18;
    auto span = [&](double v) { return int((right - left) * (0.08 + 0.21 * v)); };
    const int peak = left + span(adsr[0]);
    const int sustain = bottom - int(height * adsr[2]);
    return {{left, peak, peak + span(adsr[1]), right - span(adsr[3]), right},
            {bottom, bottom - height, sustain, sustain, bottom}};
}

void contour(Canvas& c, Rect g, const double* adsr, SynthParam drag)
{
    grid(c, g, 8);
    const auto [x, y] = nodes(g, adsr);
    const int bottom = y[4];
    for (int n = 0; n < 4; ++n)
    {
        const int width = x[n + 1] - x[n];
        const uint32_t ink = drag == stages[n] ? kFocus : kAmber;
        // Straight attack and hold. Eight short segments are enough for each curved fall.
        const int parts = n % 2 ? std::min(8, width) : 1;
        int x0 = x[n], y0 = y[n];
        for (int i = 1; i <= parts; ++i)
        {
            const int x1 = x[n] + i * width / parts;
            const int t = parts - i;
            const int y1 = y[n + 1] - (y[n + 1] - y[n]) * t * t / (parts * parts);
            facet(c, {x0, y0}, {x1, y1}, {x0, bottom}, 0xff754529);
            facet(c, {x0, bottom}, {x1, y1}, {x1, bottom}, 0xff452f24);
            if (y0 < bottom - 2 || y1 < bottom - 2)
                c.line(x0 + 4, y0 - 4, x1 + 4, y1 - 4, 0xff94592e);
            c.line(x0, y0, x1, y1, ink);
            x0 = x1;
            y0 = y1;
        }
    }
    for (int n = 1; n <= 4; ++n)
    {
        diamond(c, x[n], y[n], 7, kGlass);
        diamond(c, x[n], y[n], 5, drag == stages[n - 1] ? kFocus : kAmber);
        diamond(c, x[n], y[n], 2, kGlass);
    }
}

void envelope(Canvas& c, Rect r, const double* adsr, SynthParam drag)
{
    plate(c, r);
    heading(c, r, "ENVELOPE", kAmber);
    const int right = r.x + r.w - 12;
    c.text(right - Canvas::textWidth("AMP", label, 1), r.y + 16, "AMP", label, kSoft, 1);
    contour(c, graph(r), adsr, drag);
    const int y = r.y + r.h - 52;
    for (int i = 0; i < 4; ++i)
    {
        const int x = r.x + r.w * (2 * i + 1) / 8;
        const bool active = stages[i] == drag;
        const char* names[] = {"A", "D", "S", "R"};
        const int w = r.w / 4 - 20;
        key(c, {x - w / 2 - 7, y - 7, w + 14, 53}, kWell, active ? kFocus : kWell);
        center(c, x, y, names[i], label, active ? kFocus : kAmber);
        char out[16];
        const double t = units::seconds(adsr[i]);
        if (i == 2)
            std::snprintf(out, sizeof out, "%.0f%%", adsr[i] * 100);
        else if (t < 1.)
            std::snprintf(out, sizeof out, "%.0f MS", t * 1000);
        else
            std::snprintf(out, sizeof out, "%.2f S", t);
        center(c, x, y + 19, out, label, kInk);
        track(c, x - w / 2, y + 38, w, adsr[i], active ? kFocus : kAmber);
    }
}

// Use the same names and formatters as CLAP. Only the baked capitals are needed.
void capitals(char* out)
{
    for (; *out; ++out)
        if (*out >= 'a' && *out <= 'z')
            *out -= 'a' - 'A';
}

// Keep the encoder labels readable even on the 710-pixel canvas.
const char* shortName(SynthParam id, bool oscPage)
{
    switch (id)
    {
    case kUni1Count: case kUni2Count: return "VOICES";
    case kUni1Detune: case kUni2Detune: return "DETUNE";
    case kUni1Blend: case kUni2Blend: return "BLEND";
    case kUni1Width: case kUni2Width: return "WIDTH";
    case kUni1Phase: case kUni2Phase: return "PHASE";
    case kUni1Pan: case kUni2Pan: return "PAN";
    case kOsc1: return oscPage ? "BASE" : "OSC 1";
    case kOsc2: return oscPage ? "BASE" : "OSC 2";
    case kOsc1Shape: case kOsc2Shape: return "TARGET";
    case kOsc1Morph: case kOsc2Morph: return "MORPH";
    case kOsc1Warp: case kOsc2Warp: return "WARP";
    case kOsc1WarpAmount: case kOsc2WarpAmount: return "AMOUNT";
    case kMix1: return oscPage ? "MIX" : "OSC 1 MIX";
    case kMix2: return oscPage ? "MIX" : "OSC 2 MIX";
    case kOsc2Interval: return "OSC 2 TUNE";
    case kSubInterval: return "SUB TUNE";
    case kSub: return "SUB MIX";
    case kNoise: return "NOISE MIX";
    case kNoiseColour: return "COLOUR";
    case kPulse: return "WIDTH";
    case kVelocityFilter: return "VEL TO CUT";
    case kFilterDecay: return "FLT DECAY";
    case kDriveCurve: return "CURVE";
    case kOsc2Phase: return "OSC 2 PHASE";
    default: return nullptr;
    }
}

void dial(Canvas& c, int x, int y, double t, uint32_t ink, bool compact)
{
    // One indicator and twenty intervals around a pre-lit cap.
    constexpr int arc[][2] = {{-12,21},{-17,17},{-21,12},{-23,6},{-24,0},{-23,-6},{-21,-12},{-17,-17},
        {-12,-21},{-6,-23},{0,-24},{6,-23},{12,-21},{17,-17},{21,-12},{23,-6},{24,0},{23,6},{21,12},{17,17},{12,21}};
    static_assert(std::size(dialCap) == 42 && std::size(dialCap[0]) == 42);
    for (int i = 0; i < 42; ++i)
    {
        const int inset = std::max(0, std::abs(i - 21) - 7);
        c.blit565(x - 21 + inset, y - 21 + i, dialCap[i] + inset, 42 - 2 * inset);
    }
    static_assert(std::size(arc) == 21);
    const int pos = int(t * 20 + .5);
    for (int i = 0; i <= 20; ++i)
    {
        const int dx = arc[i][0], dy = arc[i][1];
        const int length = compact ? 25 : i % 5 == 0 ? 29 : 26;
        c.line(x + dx * 23 / 24, y + dy * 23 / 24, x + dx * length / 24, y + dy * length / 24,
               i <= pos ? ink : kScale);
    }
    const int dx = arc[pos][0], dy = arc[pos][1];
    c.line(x + dx / 5, y + dy / 5, x + dx * 3 / 4, y + dy * 3 / 4, kInk);
    diamond(c, x + dx, y + dy, compact ? 2 : 3, ink);
}

// Pitch and master pan have no corresponding patch knobs. They remain
// available through the normal target selector, as do all other targets.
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

// Each panel spans two physical knobs. Put the top graphic over the
// left knob and the bottom graphic over the right one.
int knobX(Rect r, int slot)
{
    const int inset = r.w / 4 + 9;
    return r.x + (slot % 2 ? r.w - inset : inset);
}

Rect pickButton(Rect r, int slot)
{
    return {knobX(r, slot) - 35, r.y + r.h / 2 - 18, 70, 36};
}

void control(Canvas& c, Rect r, const ParamInfo& param, int slot, const double* values, bool held, bool oscPage)
{
    const auto id = static_cast<SynthParam>(param.id);
    const double v = values[synthIndex(id)];
    const double t = (v - param.min) / (param.max - param.min);
    const bool route = id >= kRoute1Source;
    const bool lower = slot % 2;
    const uint32_t ink = held ? kFocus : lower ? kAmber : kMint;
    corners(c, r);
    key(c, r, held ? 0xff302d20 : kFace, held ? kFocus : kEdge);
    // Mirror the folded endplates over each physical encoder pair.
    const int start = lower ? r.x + r.w - 2 : r.x + 1, sign = lower ? -1 : 1;
    const int top = lower ? r.y + r.h - 2 : r.y + 1;
    auto point = [&](int x, int y) { return Point{start + sign * x, top + sign * y}; };
    const int h = r.h - 3;
    const auto tinted = held ? 0xff584522 : lower ? 0xff493326 : 0xff17403e;
    facet(c, point(0, 0), point(115, 0), point(36, h), held ? tinted : 0xff202c35);
    facet(c, point(0, 0), point(36, h), point(0, h - 6), tinted);
    facet(c, point(0, 0), point(36, h / 2), point(0, h - 6), held ? 0xff89722c : lower ? 0xff72462b : 0xff176456);
    facet(c, point(0, 0), point(22, 0), point(0, 15), ink);
    char name[40], amount[40];
    const char* title = shortName(id, oscPage);
    std::snprintf(name, sizeof name, "%s", title ? title : param.name);
    capitals(name);
    param.toText(v, amount, sizeof amount);
    capitals(amount);
    const bool target = id == kOsc1Shape || id == kOsc2Shape;
    if ((id == kOsc1Warp || id == kOsc2Warp) && int(v) == kWarpWindow)
        std::snprintf(amount, sizeof amount, "WINDOW");
    const int cx = knobX(r, slot), cy = r.y + r.h / 2;
    const int badge = r.x + (lower ? r.w - 20 : 20);
    const char keyName[] = {'K', char('1' + slot), 0};
    key(c, {badge - 14, cy - 11, 28, 22}, ink, ink);
    center(c, badge, cy - 5, keyName, label, kGround);
    const int textX = lower ? r.x + 13 : cx + 47;
    const int width = r.w - r.w / 4 - 69;
    const auto face = Canvas::textWidth(amount, value) > width ? label : value;
    c.text(textX, cy - 22, name, label, ink);
    c.text(textX, cy - 3, amount, face, held ? kFocus : kInk);
    const int half = std::min(21, (r.h - 14) / 2);
    const int radius = std::min(34, r.w / 4 - 28); // Leave a gutter beside the K badge.
    const Rect g{cx - radius, cy - half, 2 * radius, 2 * half};
    if (id == kMode || ((id == kFilterA || id == kFilterB) && v))
    {
        const int mode = id == kMode ? int(v) : id == kFilterA ? int(v) + 3 : int(v) - 1;
        grid(c, g, 4);
        response(c, g, mode, cx, cy, .5f, held, ink);
    }
    else if (id == kUni1Count || id == kUni2Count)
    {
        const int count = int(v);
        for (int i = 0; i < count; ++i)
        {
            const int x = cx + (2 * i + 1 - count) * (radius < 32 ? 3 : 4);
            const int h = std::min(15, (r.h - 20) / 2) - std::abs(2 * i + 1 - count);
            const uint32_t shade = held ? kSoft : lower ? 0xffbf622f : 0xff149980;
            for (int j = 0; j < 8; ++j)
            {
                const int split = cy + h + 4 - j * (2 * h + 8) / 7;
                c.column(x - 4 + j, cy - h + 3 - j, split, ink);
                c.column(x - 4 + j, split, cy + h + 5 - j, shade);
            }
        }
    }
    else if (route && slot / 2 == 1)
    {
        const auto pick = pickButton(r, slot);
        key(c, {cx - radius, pick.y, radius * 2, pick.h}, kGlass, ink);
        center(c, cx, cy - 5, "PICK", label, ink);
    }
    else if (route && slot / 2 == 0)
    {
        const uint32_t routeInk = v == 0 ? kScale : ink;
        for (int i = -1; i <= 1; ++i)
        {
            const int y = cy + 13 * i;
            c.line(cx - 19, y, cx - 8, y, routeInk);
            c.line(cx - 8, y, cx + 5, cy, routeInk);
            diamond(c, cx - 21, y, 4, routeInk);
        }
        c.line(cx + 5, cy, cx + 23, cy, routeInk);
        facet(c, {cx + 17, cy - 7}, {cx + 26, cy}, {cx + 17, cy + 7}, routeInk);
    }
    else if (id == kLfo2Shape || id == kLfo3Shape || id == kLfo4Shape)
    {
        grid(c, g, 4);
        lfoTrace(c, g, int(v), ink);
    }
    else if (id == kOsc1 || id == kOsc2 || target || id == kSubShape ||
        id == kOsc1Warp || id == kOsc2Warp || id == kPulse || id == kSubWidth)
    {
        grid(c, g, 4);
        WarpOsc w[2]{};
        int wave = 0;
        int other = 2, which = 0;
        float pulse = float(values[synthIndex(kPulse)]);
        if (target || (id == kSubShape && v == kSubSine))
        {
            w[0].morph = 1.f;
            w[0].shape = target ? float(t) : 0.f;
        }
        else if (id == kOsc1Warp || id == kOsc2Warp)
        {
            which = id == kOsc2Warp;
            wave = int(values[synthIndex(kOsc1)]);
            other = int(values[synthIndex(kOsc2)]);
            readPair(w, values);
        }
        else if (id == kPulse || id == kSubWidth || id == kSubShape)
        {
            wave = id == kSubShape && v == kSubTriangle ? 2 : id == kSubShape && v == kSubSaw ? 0 : 1;
            pulse = id == kPulse ? float(t) : .5f;
            if (id == kSubWidth || (id == kSubShape && v == kSubPulse))
                pulse = (subWidth(float(values[synthIndex(kSubWidth)])) - .05f) / .9f;
        }
        else wave = int(v);
        trace(c, g, w, wave, other, pulse, which, ink);
    }
    else
        dial(c, cx, cy, t, ink, r.h < 62);
    if ((param.flags & CLAP_PARAM_IS_ENUM) && param.max - param.min < 15)
    {
        const int steps = int(param.max - param.min) + 1;
        for (int i = 0; i < steps; ++i)
            c.fill({textX + width * i / steps, cy + 18, std::max(1, width / steps - 2), 4},
                   int(v - param.min) == i ? ink : kRail);
    }
    else
        track(c, textX, cy + 18, width, t, ink);
}
} // namespace

void SynthScreen::open(int width, int height)
{
    close();
    width_ = width;
    height_ = height;
    valid_ = false;
    for (auto& r : rect_)
        r = {};
    fullLayout_ = width >= 710 && height >= 250;
    if (!fullLayout_)
        bank_ = -1;
    if (fullLayout_)
    {
        const int osc = 168, env = std::max(252, width * 35 / 100);
        const int x = osc + 2 * gap, right = width - gap - env, w = right - gap - x;
        const int y = header + gap, h = height - y - gap, half = (h - gap) / 2;
        rect_[kBrand] = {0, 0, width - 432, header};
        rect_[kViews] = {width - 432, 0, 160, header};
        rect_[kVoice] = {width - 272, 0, 74, header};
        rect_[kVolume] = {width - 198, 0, 198, header};
        rect_[kBanks] = {gap - 2, header + 1, width - 2 * gap + 4, tabHeight * bankRows};
        const int top = header + 4 + tabHeight * bankRows, cw = width - gap;
        const int halfHeight = (height - top - gap - 4) / 2;
        for (int i = 0; i < columns; ++i)
        {
            const int col = i / 2;
            const int left = gap + (2 * col) * cw / columns;
            const int y0 = top + (i % 2) * (halfHeight + 4);
            rect_[kCard1 + i] = {left, y0, (2 * col + 2) * cw / columns - left,
                                  i % 2 ? height - gap - y0 : halfHeight};
        }
        rect_[kWave1] = {gap, y, osc, half};
        rect_[kWave2] = {gap, y + half + gap, osc, h - half - gap};
        rect_[kModes] = {x, y, w, modeHeight};
        rect_[kPad] = {x, y + modeHeight, w, h - modeHeight};
        rect_[kEnv] = {right, y, env, h - 39};
        rect_[kMods] = {right, y + h - 39, env, 39};
    }
    else if (width >= 370 && height >= 170)
    {
        rect_[kWave1] = {0, 0, 168, height / 2 - 2};
        rect_[kWave2] = {0, height / 2 + 2, 168, height - height / 2 - 2};
        rect_[kPad] = {172, 0, width - 172, height};
    }
    else
        rect_[kPad] = {0, 0, width, height};
    // The host's encoder page may have moved while the screen was closed, and a track switch rebuilds its encoders.
    synth_.suggestPage(bank_ < 0 ? 0 : banks[bank_].page);
    synth_.screenRendered();
}

Rect SynthScreen::padArea() const
{
    const Rect r = rect_[kPad];
    return fullLayout_ ? Rect{r.x + 10, r.y, r.w - 20, r.h - footer} : r;
}

SynthParam SynthScreen::card(int slot) const
{
    return static_cast<SynthParam>(synth_.remotePage(banks[bank_].page).params[slot]);
}

bool SynthScreen::differs(Panel panel, const View& a, const View& b) const
{
    auto changed = [&](SynthParam id) { return a.get(id) != b.get(id) || (a.drag == id) != (b.drag == id); };
    if (panel >= kCard1)
    {
        const SynthParam id = card(panel - kCard1);
        if (a.bank != b.bank || changed(id))
            return true;
        if (id == kOsc1Warp || id == kOsc2Warp)
            for (auto input : waveInputs)
                if (a.get(input) != b.get(input))
                    return true;
        if (id == kSubShape && a.get(id) == kSubPulse)
            return a.get(kSubWidth) != b.get(kSubWidth);
        if (id == kOsc1 || id == kOsc2 || id == kOsc1Shape || id == kOsc2Shape)
            return a.get(kPulse) != b.get(kPulse);
        return false;
    }
    switch (panel)
    {
    case kBanks:
        return a.bank != b.bank;
    case kVoice:
        return a.voices != b.voices || a.fine != b.fine;
    case kVolume:
        return changed(kLevel);
    case kWave1:
    case kWave2:
    {
        const SynthParam id = panel == kWave1 ? kOsc1 : kOsc2;
        auto shapeChanged = [&](bool first) {
            return changed(first ? kOsc1 : kOsc2) || changed(first ? kOsc1Shape : kOsc2Shape) ||
                   changed(first ? kOsc1Morph : kOsc2Morph) || changed(first ? kOsc1Warp : kOsc2Warp) ||
                   changed(first ? kOsc1WarpAmount : kOsc2WarpAmount);
        };
        const bool first = id == kOsc1;
        const bool fm = a.get(first ? kOsc1Warp : kOsc2Warp) == kWarpFm;
        return a.selected != b.selected || changed(first ? kMix1 : kMix2) || shapeChanged(first) ||
               (fm && shapeChanged(!first)) ||
               ((fm || a.get(id) == 1 || a.get(first ? kOsc1Morph : kOsc2Morph)) && changed(kPulse));
    }
    case kModes:
        return changed(kMode) || changed(kFilterA) || changed(kFilterB) || changed(kRouting);
    case kPad:
        return changed(kMode) || changed(kFilterA) || changed(kCutoff) || changed(kResonance) || a.pad != b.pad;
    case kEnv:
        return changed(kAttack) || changed(kDecay) || changed(kSustain) || changed(kRelease);
    case kMods:
        return changed(kFilterEnv) || changed(kLfoPitch);
    default:
        return false;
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
    View now{};
    now.bank = bank_;
    now.fine = fine_;
    now.pad = drag_ && axis_ == Axis::Pad;
    auto read = [&](SynthParam id) { now.v[synthIndex(id)] = synth_.value(synthIndex(id)); };
    read(kLevel);
    const int page = bank_ < 0 ? -1 : banks[bank_].page;
    if (page < 0 || page == 9 || page == 10)
        for (auto id : waveInputs)
            read(id);
    if (page < 0)
    {
        for (auto id : {kMix1, kMix2, kMode, kFilterA, kFilterB, kRouting, kCutoff, kResonance, kAttack, kDecay, kSustain,
                        kRelease, kFilterEnv, kLfoPitch})
            read(id);
    }
    else
    {
        if (page == 0)
            read(kPulse);
        for (int i = 0; i < columns; ++i)
        {
            const auto id = card(i);
            if (id != kLevel && ((page != 9 && page != 10) || id == kMix1 || id == kMix2))
                read(id);
        }
    }
    now.voices = synth_.voiceMask();
    now.selected = selected_;
    now.drag = drag_;

    full = full || ! valid_;
    Rect painted[kPanels];
    uint32_t count = 0;
    if (full)
    {
        c.setClip({0, 0, c.width(), c.height()});
        c.fill({0, 0, c.width(), c.height()}, kGround);
    }
    for (int p = 0; p < kPanels; ++p)
    {
        const auto panel = static_cast<Panel>(p);
        if (panel >= kWave1 && ((panel >= kBanks) != (bank_ >= 0)))
            continue;
        if (! full && ! differs(panel, now, shown_))
            continue;
        const Rect r = rect_[p].intersect({0, 0, c.width(), c.height()});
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

void SynthScreen::draw(Canvas& c, Panel panel, const View& v)
{
    const Rect r = rect_[panel];
    if (panel >= kCard1)
    {
        const int slot = panel - kCard1;
        const SynthParam id = card(slot);
        const int page = banks[v.bank].page;
        if (pick_ && !destinationFor(id))
        {
            c.fill(r, kGround);
            key(c, r, kGlass, kGrid);
            center(c, r.x + r.w / 2, r.y + r.h / 2 - 5, "-", label, kScale);
            return;
        }
        control(c, r, synth_.param(synthIndex(id)), slot, v.v, pick_ || v.drag == id, page == 9 || page == 10);
        return;
    }
    char out[24];
    switch (panel)
    {
    case kBrand:
    {
        if (pick_)
        {
            c.fill(r, kGround);
            std::snprintf(out, sizeof out, "MOD %u", unsigned(pick_));
            c.text(12, 10, out, label, kFocus);
            c.text(12, 31, "TAP A TARGET", label, kInk);
            button(c, {r.w - 95, 7, 92, 42}, "CANCEL", false);
            break;
        }
        constexpr int wide = std::size(masthead[0]);
        static_assert(std::size(masthead) == header);
        const int left = std::max(0, (r.w - wide) / 2);
        if (r.w > wide)
            c.fill(r, kGround);
        for (int y = 0; y < header; ++y)
            c.blit565(left, y, masthead[y], std::min(wide, r.w));
        break;
    }
    case kViews:
        c.fill(r, kGround);
        button(c, {r.x + 3, 7, 74, 42}, "PLAY", v.bank < 0, true);
        button(c, {r.x + 83, 7, 74, 42}, "EDIT", v.bank >= 0, true);
        break;
    case kVoice:
        c.fill(r, kGround);
        diamond(c, r.x + 14, 28, 9, v.voices ? 0xff74502c : kRail);
        diamond(c, r.x + 14, 28, 6, v.voices ? kAmber : kGround);
        diamond(c, r.x + 14, 28, 2, v.voices ? kInk : kScale);
        if (v.fine)
            c.text(r.x + 28, 23, "FINE", label, kFocus, 1);
        else
            c.text(r.x + 28, 23, "VOICE", label, v.voices ? kInk : kSoft);
        break;
    case kVolume:
    {
        c.fill(r, kGround);
        key(c, {r.x + 4, 6, r.w - 10, 44}, kFace, v.drag == kLevel ? kFocus : kEdge);
        c.text(r.x + 16, 13, "LEVEL", label, kSoft, 1);
        const double db = v.get(kLevel);
        const int bars = int((db + 48.) * 28. / 54. + 0.5);
        for (int i = 0; i < 28; ++i)
            c.fill({r.x + 16 + i * 6, 31, 4, 10}, i >= bars ? kRail : v.drag == kLevel ? kFocus :
                   i >= 24 ? kAmber : i >= 19 ? kIce : kMint);
        std::snprintf(out, sizeof out, "%.1f", db);
        c.text(width_ - 46 - Canvas::textWidth(out, value), 12, out, value, kInk);
        c.text(width_ - 39, 14, "DB", label, kSoft);
        break;
    }
    case kBanks:
        c.fill(r, kGround);
        for (int row = 0; row < 2; ++row)
        {
            const int count = row ? columns : int(std::size(sections));
            const int group = v.bank / columns;
            for (int i = 0; i < count; ++i)
            {
                const int left = r.x + i * r.w / count;
                const int top = r.y + row * tabHeight;
                const int width = r.x + (i + 1) * r.w / count - left;
                const bool active = i == (row ? v.bank % columns : group);
                const char* text = row ? banks[group * columns + i].name : sections[i];
                const int mid = left + width / 2;
                if (!row)
                {
                    const uint32_t color = active ? kGround : kSoft;
                    key(c, {left + 2, top + 2, width - 4, tabHeight - 4},
                        active ? kMint : kWell, active ? kIce : kEdge);
                    const int start = mid - (Canvas::textWidth(text, label) + 28) / 2;
                    sectionIcon(c, start + 9, top + 18, i, color);
                    c.text(start + 28, top + 13, text, label, color);
                }
                else
                {
                    c.fill({left + 2, top + 1, width - 4, tabHeight - 3}, active ? 0xff163d3a : kFace);
                    c.fill({left + 2, top + 31, width - 4, 3}, active ? kMint : kWell);
                    center(c, mid, top + 12, text, label, active ? kIce : kSoft);
                }
            }
        }
        break;
    case kWave1:
    case kWave2:
    {
        const SynthParam id = panel == kWave1 ? kOsc1 : kOsc2;
        const auto mix = id == kOsc1 ? kMix1 : kMix2;
        WarpOsc w[2]{};
        readPair(w, v.v);
        oscillator(c, r, id == kOsc1, v.selected == id, int(v.get(kOsc1)), int(v.get(kOsc2)),
                   v.get(kPulse), v.get(mix), v.drag == mix, w);
        break;
    }
    case kModes:
    {
        plate(c, r);
        if (v.get(kFilterA) || v.get(kFilterB))
        {
            synth_.param(synthIndex(kFilterA)).toText(v.get(kFilterA), out, sizeof out);
            capitals(out);
            button(c, {r.x + 4, r.y + 4, r.w / 2 - 8, 34}, out, true);
            button(c, {r.x + r.w / 2 + 2, r.y + 4, r.w / 2 - 6, 34},
                   !v.get(kFilterB) ? "B OFF" : v.get(kRouting) ? "PARALLEL" : "SERIAL", false);
            break;
        }
        heading(c, r, "FILTER");
        const int step = modeWidth(r);
        const char* modes[] = {"LP", "BP", "HP", "NT"};
        for (int i = 0; i < 4; ++i)
        {
            const int x = r.x + r.w - 6 - (4 - i) * step;
            const bool active = int(v.get(kMode)) == i;
            button(c, {x + 2, r.y + 4, step - 4, 34}, modes[i], active);
        }
        break;
    }
    case kPad:
    {
        const Rect g = padArea();
        if (fullLayout_)
        {
            c.fill({r.x, r.y, 10, g.h}, kFace);
            c.fill({g.x + g.w, r.y, 10, g.h}, kFace);
            c.fill({r.x, r.y + g.h, r.w, footer}, kFace);
        }
        grid(c, g, 10);
        const double cut = v.get(kCutoff), res = v.get(kResonance);
        const Rect range = cursorRange(g);
        const int x = range.x + int(cut * (range.w - 1) + 0.5);
        const int y = range.y + int((1. - res) * (range.h - 1) + 0.5);
        response(c, g, v.get(kFilterA) ? 3 + int(v.get(kFilterA)) : int(v.get(kMode)), x, y, float(res), v.drag == kCutoff || v.drag == kResonance);
        if (fullLayout_)
        {
            const double hz = units::cutoffHz(float(cut));
            if (hz >= 1000)
                std::snprintf(out, sizeof out, "%.2f", hz / 1000.);
            else
                std::snprintf(out, sizeof out, "%.0f", hz);
            const int top = r.y + r.h - 31;
            const int split = r.x + r.w * 55 / 100;
            key(c, {r.x + 4, top - 10, split - r.x - 6, 37}, kWell, v.drag == kCutoff ? kFocus : kWell);
            key(c, {split + 2, top - 10, r.x + r.w - split - 6, 37}, kWell,
                v.pad || v.drag == kResonance ? kFocus : kWell);
            readout(c, r.x + 12, top, "CUT", out, hz >= 1000 ? "KHZ" : "HZ", r.w < 290);
            std::snprintf(out, sizeof out, "%.0f", res * 100);

            readout(c, split + (r.w < 290 ? 9 : 13), top, "RES", out, "%", r.w < 290);
        }
        break;
    }
    case kEnv:
        envelope(c, r, v.v + synthIndex(kAttack), v.drag);
        break;
    case kMods:
    {
        c.fill(r, kFace);
        key(c, {r.x + 3, r.y + 1, r.w / 2 - 5, r.h - 4}, kWell, v.drag == kFilterEnv ? kFocus : kWell);
        key(c, {r.x + r.w / 2 + 2, r.y + 1, r.w / 2 - 5, r.h - 4}, kWell, v.drag == kLfoPitch ? kFocus : kWell);
        const int x = r.x + 12, y = r.y + 15;
        c.text(x, y, "F ENV", label, kSoft);
        std::snprintf(out, sizeof out, "%+.0f%%", 100 * v.get(kFilterEnv));
        c.text(x + 49, y, out, label, v.drag == kFilterEnv ? kFocus : kIce);
        const int mid = r.x + r.w / 2;

        c.text(mid + 12, y, "LFO", label, kSoft);
        std::snprintf(out, sizeof out, "%.2f ST", v.get(kLfoPitch));
        c.text(mid + 53, y, out, label, v.drag == kLfoPitch ? kFocus : kIce);
        break;
    }
    default:
        break;
    }
}

void SynthScreen::chooseBank(int bank)
{
    endDrag();
    if ((bank_ < 0) != (bank < 0))
        valid_ = false; // the Play and Edit controls occupy different rectangles
    bank_ = bank;
    if (bank < 0)
        pick_ = 0;
    if (bank >= 0)
        lastBank_ = bank;
    synth_.suggestPage(bank < 0 ? 0 : banks[bank].page);
}

void SynthScreen::edit(SynthParam id, double v, PluginBase::Gesture gesture)
{
    synth_.editFromScreen(synthIndex(id), v, gesture);
}

void SynthScreen::pickTarget(int x, int y)
{
    int dest = rect_[kVolume].contains(x, y) ? dstLevel : dstOff;
    for (int i = 0; i < columns; ++i)
        if (rect_[kCard1 + i].contains(x, y))
            dest = destinationFor(card(i));
    if (dest || rect_[kBrand].contains(x, y))
        finishPick(dest);
}

void SynthScreen::finishPick(int dest)
{
    if (dest)
        edit(SynthParam(kRoute1Dest + 3 * (pick_ - 1)), dest, PluginBase::Gesture::Single);
    const int home = kSynthBanks - 4 + (pick_ - 1) / 2;
    pick_ = 0;
    valid_ = false;
    chooseBank(home);
}

bool SynthScreen::begin(int x, int y)
{
    using G = PluginBase::Gesture;
    slide_ = false;
    const Rect views = rect_[kViews];
    if (views.contains(x, y))
    {
        if (pick_ && x >= views.x + views.w / 2)
            finishPick(dstOff); // back to the route without changing it
        else
            chooseBank(x < views.x + views.w / 2 ? -1 : lastBank_);
        return true;
    }
    if (pick_ && !rect_[kBanks].contains(x, y))
    {
        pickTarget(x, y);
        return true;
    }
    lastX_ = x;
    lastY_ = y;
    axis_ = Axis::Pending;
    started_ = false;
    if (rect_[kVolume].contains(x, y))
        drag_ = kLevel;
    else if (bank_ >= 0)
    {
        const Rect banks = rect_[kBanks];
        if (banks.contains(x, y))
        {
            const bool group = y - banks.y < tabHeight;
            const int n = group ? int(std::size(sections)) : columns;
            const int index = ((x - banks.x + 1) * n - 1) / banks.w;
            chooseBank(group ? index * columns : bank_ / columns * columns + index);
            slide_ = pick_ != 0;
            return true;
        }
        for (int i = 0; i < 6; ++i)
            if (rect_[kCard1 + i].contains(x, y))
                drag_ = card(i);
    }
    else if (rect_[kWave1].contains(x, y) || rect_[kWave2].contains(x, y))
    {
        const bool first = rect_[kWave1].contains(x, y);
        selected_ = first ? kOsc1 : kOsc2;
        drag_ = first ? kMix1 : kMix2; // a tap changes the wave, a drag changes the mix
    }
    else if (rect_[kModes].contains(x, y))
    {
        const Rect m = rect_[kModes];
        if (synth_.value(synthIndex(kFilterA)) || synth_.value(synthIndex(kFilterB)))
        {
            chooseBank(x < m.x + m.w / 2 ? 8 : 9);
            return true;
        }
        const int step = modeWidth(m), first = m.x + m.w - 6 - 4 * step;
        if (x < first || x >= first + 4 * step)
            return false;
        const int mode = (x - first) / step;
        if (mode != synth_.value(synthIndex(kMode)))
            edit(kMode, mode, G::Single);
        return true;
    }
    else if (padArea().contains(x, y))
    {
        drag_ = kCutoff;
        axis_ = Axis::Pad;
        move(x, y);
    }
    else if (rect_[kPad].contains(x, y) && y >= padArea().y + padArea().h)
        drag_ = x < rect_[kPad].x + rect_[kPad].w * 55 / 100 ? kCutoff : kResonance;
    else if (graph(rect_[kEnv]).contains(x, y))
    {
        // Capture the nearest handle once, even if two points subsequently cross the finger.
        double adsr[4];
        for (int i = 0; i < 4; ++i)
            adsr[i] = synth_.value(synthIndex(stages[i]));
        const Contour points = nodes(graph(rect_[kEnv]), adsr);
        unsigned best = ~0u;
        for (int i = 1; i <= 4; ++i)
        {
            const unsigned dx = x - points.x[i], dy = y - points.y[i];
            const unsigned distance = dx * dx + dy * dy;
            if (distance < best)
            {
                best = distance;
                drag_ = stages[i - 1];
            }
        }
    }
    else if (rect_[kEnv].contains(x, y) && y >= rect_[kEnv].y + rect_[kEnv].h - 64)
        drag_ = stages[(x - rect_[kEnv].x) * 4 / rect_[kEnv].w];
    else if (rect_[kMods].contains(x, y))
        drag_ = x < rect_[kMods].x + rect_[kMods].w / 2 ? kFilterEnv : kLfoPitch;
    return drag_ != 0;
}

void SynthScreen::move(int x, int y)
{
    using G = PluginBase::Gesture;
    if (axis_ == Axis::Pad)
    {
        const Rect r = cursorRange(padArea());
        const double u = (double(x) - r.x) / std::max(1, r.w - 1);
        const double v = (double(y) - r.y) / std::max(1, r.h - 1);
        auto update = [&](SynthParam id, double next) {
            next = std::clamp(next, 0., 1.);
            if (!started_ || next != synth_.value(synthIndex(id)))
                edit(id, next, started_ ? G::None : G::Begin);
        };
        update(kCutoff, u);
        update(kResonance, 1. - v);
        started_ = true;
        return;
    }
    // Allow a little finger wobble, then lock the dominant direction. The other
    // axis becomes a precision modifier. Preserve partial steps and discard overshoot.
    x = std::clamp(x, 0, width_ - 1);
    y = std::clamp(y, 0, height_ - 1);
    const int dx = x - lastX_, up = lastY_ - y;
    if (axis_ == Axis::Pending)
    {
        if (std::max(std::abs(dx), std::abs(up)) < 4)
            return;
        axis_ = std::abs(dx) > std::abs(up) ? Axis::Horizontal : Axis::Vertical;
    }
    const bool horizontal = axis_ == Axis::Horizontal;
    const int travel = horizontal ? dx : up;
    const auto& param = synth_.param(synthIndex(drag_));
    const bool stepped = param.flags & CLAP_PARAM_IS_STEPPED;
    fine_ = !stepped && std::abs(horizontal ? up : dx) >= 36;
    const int step = (param.flags & CLAP_PARAM_IS_ENUM) && param.max < 16 ? 24 : 8;
    const double amount = stepped ? travel / step : travel * (param.max - param.min) / (fine_ ? 1280. : 160.);
    const double now = synth_.value(synthIndex(drag_));
    const double next = std::clamp(now + amount, param.min, param.max);
    const bool limit = (travel < 0 && next == param.min) || (travel > 0 && next == param.max);
    const int used = stepped && !limit ? (travel / step) * step : travel;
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
    if (started_)
    {
        edit(drag_, synth_.value(synthIndex(drag_)), G::End);
        if (axis_ == Axis::Pad)
            edit(kResonance, synth_.value(synthIndex(kResonance)), G::End);
    }
    else if (release && axis_ == Axis::Pending)
    {
        auto id = drag_;
        if (id >= kRoute1Dest && (id - kRoute1Dest) % 3 == 0)
        {
            const int route = (id - kRoute1Dest) / 3;
            const int slot = 2 + (route % 2);
            if (pickButton(rect_[kCard1 + slot], slot).contains(lastX_, lastY_))
            {
                drag_ = {};
                fine_ = false;
                pick_ = route + 1;
                valid_ = false;
                chooseBank(0);
                return;
            }
        }
        if (bank_ < 0 && (drag_ == kMix1 || drag_ == kMix2))
        {
            const bool first = drag_ == kMix1;
            const bool target = synth_.value(synthIndex(first ? kOsc1Morph : kOsc2Morph)) == 1.;
            id = target ? (first ? kOsc1Shape : kOsc2Shape) : (first ? kOsc1 : kOsc2);
        }
        if (id == kOsc1Shape || id == kOsc2Shape)
        {
            const double position = synth_.value(synthIndex(id));
            const int next = (int(position * 3 + 1.e-6) + 1) % 4;
            edit(id, next / 3., G::Single);
        }
        const auto& param = synth_.param(synthIndex(id));
        if (param.flags & CLAP_PARAM_IS_ENUM)
        {
            const double now = synth_.value(synthIndex(id));
            edit(id, now >= param.max ? param.min : now + 1., G::Single);
        }
    }
    drag_ = {};
    fine_ = false;
}

bool SynthScreen::touch(int32_t phase, int32_t x, int32_t y)
{
    if (phase == SIXTEEN_TOUCH_DOWN)
    {
        const bool interrupted = drag_ != 0;
        endDrag();
        return begin(x, y) || interrupted;
    }
    if (slide_ && pick_)
    {
        if (phase == SIXTEEN_TOUCH_UP)
        {
            slide_ = false;
            if (y >= rect_[kCard1].y)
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
    if (synth_.value(synthIndex(first ? kOsc1Morph : kOsc2Morph)) == 1.)
    {
        const auto id = first ? kOsc1Shape : kOsc2Shape;
        const double now = synth_.value(synthIndex(id));
        const double anchor = delta > 0 ? std::floor(3 * now + 1.e-6) : std::ceil(3 * now - 1.e-6);
        const double next = std::clamp(anchor + delta, 0., 3.) / 3.;
        if (next == now)
            return false;
        edit(id, next, PluginBase::Gesture::Single);
        return true;
    }
    const double now = synth_.value(synthIndex(selected_));
    const double next = std::clamp(now + delta, 0., 2.);
    if (next == now)
        return false;
    edit(selected_, next, PluginBase::Gesture::Single);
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
