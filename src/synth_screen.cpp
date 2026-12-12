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
constexpr uint32_t kGround = 0xff070a14, kFace = 0xff171d31, kEdge = 0xff465275, kGlass = 0xff080f21,
                   kGrid = 0xff192847, kScale = 0xff51678c, kInk = 0xfff4f7ff, kSoft = 0xffb6c6df,
                   kBlue = 0xff68d9ff, kIce = 0xffc1f2ff, kOrange = 0xffffa144, kRail = 0xff34415e,
                   kPurple = 0xffb5a9ff, kWell = 0xff232d48;
constexpr auto label = Canvas::Label, value = Canvas::Value, display = Canvas::Display;
constexpr SynthParam stages[] = {kAttack, kDecay, kSustain, kRelease};
constexpr int header = 56, gap = 6, modeHeight = 42, footer = 46;
constexpr const char* bankLabels[] = {"SOUND", "MIX", "ENV", "MOTION", "DRIVE", "DYN", "ARTIC", "CONTOUR", "TUNE"};
constexpr int bankCount = sizeof bankLabels / sizeof *bankLabels;

void center(Canvas& c, int x, int y, const char* s, Canvas::Face f, uint32_t color)
{
    c.text(x - Canvas::textWidth(s, f) / 2, y, s, f, color);
}

// Rounded moulded key with a one-pixel lip. Draw long runs in the centre.
void key(Canvas& c, Rect r, uint32_t face, uint32_t rim)
{
    constexpr int cut[] = {5, 3, 2, 1, 1};
    c.fill({r.x, r.y + 5, r.w, r.h - 10}, face);
    c.fill({r.x, r.y + 5, 1, r.h - 10}, rim);
    c.fill({r.x + r.w - 1, r.y + 5, 1, r.h - 10}, rim);
    for (int i = 0; i < 5; ++i)
    {
        const int inset = cut[i];
        for (int y : {r.y + i, r.y + r.h - 1 - i})
        {
            c.fill({r.x + inset, y, r.w - 2 * inset, 1}, rim);
            if (i)
                c.fill({r.x + inset + 1, y, r.w - 2 * inset - 2, 1}, face);
        }
    }
}

void button(Canvas& c, Rect r, const char* text, bool active, Canvas::Face f = label)
{
    const uint32_t base = active ? 0xff3689bf : 0xff20283e;
    const uint32_t rim = active ? kBlue : kEdge;
    key(c, r, base, rim);
    // A short highlight suggests the cap profile even when the key is held.
    for (int i = 0; i < 7; ++i)
    {
        const int inset = std::max(1, 5 - i);
        c.fill({r.x + inset, r.y + 1 + i, r.w - 2 * inset, 1},
               base + (7 - i) * (active ? 0x00090a07 : 0x00040304));
    }
    c.fill({r.x + 5, r.y + r.h - 2, r.w - 10, 1}, active ? 0xff21537b : 0xff101424);
    center(c, r.x + r.w / 2, r.y + (r.h - (f == value ? 12 : 10)) / 2, text, f, active ? kInk : kSoft);
}

void plate(Canvas& c, Rect r)
{
    c.fill(r, kGround);
    key(c, r, kFace, 0xff303c59);
    c.fill({r.x + 5, r.y, r.w - 10, 1}, kEdge);
}

int modeWidth(Rect r) { return std::clamp((r.w - 84) / 4, 0, 48); }

Rect cursorRange(Rect g)
{
    const int inset = std::min(g.w, g.h) >= 24 ? 10 : 0;
    return {g.x + inset, g.y + inset, g.w - 2 * inset, g.h - 2 * inset};
}

void heading(Canvas& c, Rect r, const char* text)
{
    c.fill({r.x + 10, r.y + 14, 3, 14}, kBlue);
    c.text(r.x + 20, r.y + 16, text, label, kInk, 1);
}

void track(Canvas& c, int x, int y, int w, double norm, uint32_t color)
{
    const int end = int(norm * (w - 3) + .5);
    c.fill({x, y, w, 3}, kRail);
    c.fill({x, y, end, 3}, color);
    c.fill({x + end, y - 2, 3, 7}, color);
}

void grid(Canvas& c, Rect g, int divisions)
{
    c.fill(g, kGlass);
    c.outline(g, 0xff01040a, 1);
    c.fill({g.x, g.y + g.h, g.w, 1}, kEdge);
    for (int n = 1; n < divisions; ++n)
    {
        const int x = g.x + n * g.w / divisions;
        c.fill({x, g.y + 1, 1, g.h - 2}, kGrid);
        c.fill({x, g.y + 1, 1, 3}, kScale);
    }
    for (int n = 1; n < 4; ++n)
        c.fill({g.x + 1, g.y + n * g.h / 4, g.w - 2, 1}, kGrid);
}

void oscillator(Canvas& c, Rect r, bool first, bool selected, int wave, double pulse, double mix, bool held)
{
    plate(c, r);
    if (selected)
        c.fill({r.x + 1, r.y + 9, 3, 15}, kOrange);
    c.text(r.x + 11, r.y + 11, first ? "OSC 1" : "OSC 2", label, selected ? kOrange : kSoft, 1);
    const char* names[] = {"SAW", "SQUARE", "TRIANGLE"};
    const int end = r.x + r.w - 12;
    c.text(end - 13 - Canvas::textWidth(names[wave], label), r.y + 11, names[wave], label, kInk);
    c.line(end - 4, r.y + 12, end, r.y + 16, kSoft);
    c.line(end, r.y + 16, end - 4, r.y + 20, kSoft);
    const int y = r.y + r.h - 19;
    const uint32_t color = first ? kBlue : kPurple;
    c.text(r.x + 10, y, "MIX", label, kSoft);
    track(c, r.x + 46, y + 4, r.w - 98, mix, held ? kOrange : color);
    char text[12];
    std::snprintf(text, sizeof text, "%.0f%%", mix * 100);
    c.text(end + 2 - Canvas::textWidth(text, label), y, text, label, held ? kOrange : kInk);
    const Rect g{r.x + 8, r.y + 30, r.w - 16, r.h - 58};
    grid(c, g, 6);
    const int margin = std::min(8, g.h / 4);
    const int top = g.y + margin, bottom = g.y + g.h - margin + 1;
    const int left = g.x + 9, period = (g.w - 18) / 2;
    for (int i = 0; i < 2; ++i)
    {
        const int x = left + period * i, next = x + period;
        if (wave == 0)
        {
            c.line(x, bottom, next, top, color);
            c.line(next, top, next, bottom, color);
        }
        else if (wave == 1)
        {
            const int edge = x + int(period * (0.05 + 0.9 * pulse));
            c.line(x, bottom, x, top, color);
            c.line(x, top, edge, top, color);
            c.line(edge, top, edge, bottom, color);
            c.line(edge, bottom, next, bottom, color);
        }
        else
        {
            c.line(x, bottom, x + period / 2, top, color);
            c.line(x + period / 2, top, next, bottom, color);
        }
    }
}

// A schematic of the chosen response, sampled once per column of the display.
// No audio analysis or live DSP state is required.
void response(Canvas& c, Rect g, int mode, int x, int y, float resonance, bool held)
{
    if (g.w < 8 || g.h < 8)
        return;
    const int base = g.y + g.h - 5;
    const float scale = 10.f / g.w;
    const float q = 1.7f + 5.f * resonance;
    const float peakGain = mode == 3 ? 0.f : mode == 1 ? 0.32f : 0.55f;
    int last = 0;
    for (int i = g.x + 3; i < g.x + g.w - 2; i += 4)
    {
        const float d = (i - x) * scale;
        const float lp = 0.5f - 0.5f * d / std::sqrt(0.35f + d * d);
        const float bell = 1.f / (1.f + q * d * d);
        const float curve[] = {lp, bell, 1.f - lp, 1.f - bell};
        const float peak = peakGain * resonance * bell;
        const int top = base - int((g.h - 10) * (0.66f * curve[mode] + peak));
        const int h = base - top;
        const int a = h / 3, b = 2 * h / 3;
        c.fill({i, top, 2, a}, 0xff368ebf);
        c.fill({i, top + a, 2, b - a}, 0xff364e9b);
        c.fill({i, top + b, 2, h - b}, 0xff202c5b);
        if (last)
            c.line(i - 4, last, i, top, kBlue);
        last = top;
    }
    for (int i = g.x + 3; i < g.x + g.w - 2; i += 6)
        c.fill({i, y, 2, 1}, 0xffc18b67);
    for (int i = g.y + 3; i < base; i += 6)
        c.fill({x, i, 1, 3}, kOrange);
    const int radius = held ? 10 : 8;
    c.disc(x, y, radius + 1, kGround);
    c.disc(x, y, radius, kOrange);
    c.disc(x, y, radius - 3, kGround);
    c.disc(x, y, 2, kInk);
}

void readout(Canvas& c, int x, int y, const char* key, const char* number, const char* unit, bool small)
{
    x = c.text(x, y + 4, key, label, kSoft, small ? 0 : 1) + (small ? 5 : 9);
    x = c.text(x, y + (small ? 2 : 0), number, small ? value : display, kInk) + 4;
    c.text(x, y + (small ? 4 : 7), unit, label, kBlue);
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
        const uint32_t ink = drag == stages[n] ? kOrange : kBlue;
        // Straight attack and hold. Eight short segments are enough for each curved fall.
        const int parts = n % 2 ? std::min(8, width) : 1;
        int x0 = x[n], y0 = y[n];
        for (int i = 1; i <= parts; ++i)
        {
            const int x1 = x[n] + i * width / parts;
            const int t = parts - i;
            const int y1 = y[n + 1] - (y[n + 1] - y[n]) * t * t / (parts * parts);
            const int slope = (y1 - y0) * 256 / (x1 - x0);
            for (int j = x0 + 1; j <= x1; ++j)
            {
                const int top = y0 + ((j - x0) * slope >> 8);
                c.fill({j, top, 1, bottom - top}, 0xff24355d);
            }
            c.line(x0, y0, x1, y1, ink);
            x0 = x1;
            y0 = y1;
        }
    }
    for (int n = 1; n <= 4; ++n)
    {
        c.disc(x[n], y[n], 6, kGlass);
        c.disc(x[n], y[n], 4, drag == stages[n - 1] ? kOrange : kIce);
    }
}

void envelope(Canvas& c, Rect r, const double* adsr, SynthParam drag)
{
    plate(c, r);
    heading(c, r, "ENVELOPE");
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
        key(c, {x - w / 2 - 7, y - 7, w + 14, 53}, kWell, active ? kOrange : kWell);
        center(c, x, y, names[i], label, active ? kOrange : kIce);
        char out[16];
        const double t = units::seconds(adsr[i]);
        if (i == 2)
            std::snprintf(out, sizeof out, "%.0f%%", adsr[i] * 100);
        else if (t < 1.)
            std::snprintf(out, sizeof out, "%.0f MS", t * 1000);
        else
            std::snprintf(out, sizeof out, "%.2f S", t);
        center(c, x, y + 19, out, label, kInk);
        track(c, x - w / 2, y + 38, w, adsr[i], active ? kOrange : kPurple);
    }
}

// Use the same names and formatters as CLAP. Only the baked capitals are needed.
void capitals(char* out)
{
    for (; *out; ++out)
        if (*out >= 'a' && *out <= 'z')
            *out -= 'a' - 'A';
}

void control(Canvas& c, Rect r, const ParamInfo& param, int slot, double v, bool held)
{
    c.fill(r, kGround);
    key(c, r, held ? 0xff303553 : kFace, held ? kOrange : kEdge);
    const uint32_t accent = held ? kOrange : slot < 3 ? kBlue : kPurple;
    char name[40], amount[40];
    std::snprintf(name, sizeof name, "%s", param.name);
    capitals(name);
    param.toText(v, amount, sizeof amount);
    capitals(amount);
    const int right = r.x + r.w, top = r.y + 12;
    c.text(r.x + 13, top, name, label, kSoft, 1);
    const char keyName[] = {'K', char('1' + slot), 0};
    c.text(right - 32, top, keyName, label, accent);
    c.text(r.x + 13, r.y + r.h / 2 - 4, amount, value, kInk, 1);
    const double t = (v - param.min) / (param.max - param.min);
    const int cx = right - 32, cy = r.y + r.h / 2 + 8;
    // Fixed points along the dial, clockwise from seven o'clock.
    constexpr int arc[][2] = {{-10,10},{-13,6},{-14,0},{-13,-6},{-10,-10},{-6,-13},{0,-14},
                              {6,-13},{10,-10},{13,-6},{14,0},{13,6},{10,10}};
    const int pos = int(t * 12 + .5);
    for (int i = 1; i <= 12; ++i)
        c.line(cx + arc[i - 1][0], cy + arc[i - 1][1], cx + arc[i][0], cy + arc[i][1],
               i <= pos ? accent : kEdge);
    c.line(cx, cy, cx + arc[pos][0] * 2 / 3, cy + arc[pos][1] * 2 / 3, kInk);
    const int y = r.y + r.h - 14, x = r.x + 13, w = r.w - 70;
    if (param.flags & CLAP_PARAM_IS_ENUM)
    {
        const int steps = int(param.max - param.min) + 1;
        for (int i = 0; i < steps; ++i)
            c.fill({x + w * i / steps, y, w / steps - 3, 4}, int(v - param.min) == i ? accent : kRail);
    }
    else
        track(c, x, y, w, t, accent);
}
} // namespace

void SynthScreen::open(int width, int height)
{
    endDrag();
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
        rect_[kBanks] = {gap - 2, y - 3, width - 2 * gap + 4, 46};
        const int top = y + 45;
        const int cw = width - gap, ch = height - top;
        for (int i = 0; i < 6; ++i)
        {
            const int col = i % 3, row = i / 3;
            const int left = gap + col * cw / 3, start = top + row * ch / 2;
            rect_[kCard1 + i] = {left, start, (col + 1) * cw / 3 - left, top + (row + 1) * ch / 2 - start - gap};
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
    if (bank_ >= 0)
        synth_.suggestPage(bank_); // the host rebuilds its encoders on a track switch
    synth_.screenRendered();
}

Rect SynthScreen::padArea() const
{
    const Rect r = rect_[kPad];
    return fullLayout_ ? Rect{r.x + 10, r.y, r.w - 20, r.h - footer} : r;
}

SynthParam SynthScreen::card(int slot) const
{
    return static_cast<SynthParam>(synth_.remotePage(bank_).params[slot]);
}

bool SynthScreen::differs(Panel panel, const View& a, const View& b) const
{
    auto changed = [&](SynthParam id) { return a.get(id) != b.get(id) || (a.drag == id) != (b.drag == id); };
    if (panel >= kCard1)
        return a.bank != b.bank || changed(card(panel - kCard1));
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
        return a.selected != b.selected || changed(id) || changed(id == kOsc1 ? kMix1 : kMix2) ||
               (a.get(id) == 1 && changed(kPulse));
    }
    case kModes:
        return changed(kMode);
    case kPad:
        return changed(kMode) || changed(kCutoff) || changed(kResonance) || a.pad != b.pad;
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
    if (bank_ < 0)
    {
        for (SynthParam id : {kOsc1, kOsc2, kMix1, kMix2, kPulse, kMode, kCutoff, kResonance, kAttack,
                              kDecay, kSustain, kRelease, kFilterEnv, kLfoPitch})
            read(id);
    }
    else
        for (int i = 0; i < 6; ++i)
            read(card(i));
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
        control(c, r, synth_.param(synthIndex(id)), slot, v.get(id), v.drag == id);
        return;
    }
    char out[24];
    switch (panel)
    {
    case kBrand:
    {
        constexpr int wide = std::size(masthead[0]), logo = 222;
        constexpr int discW = std::size(compactDisc[0]), discH = std::size(compactDisc);
        static_assert(std::size(masthead) == header && discH <= header);
        const bool compact = r.w < wide;
        const int left = (r.w - (compact ? logo + discW : wide)) / 2;
        if (r.w != wide)
            c.fill(r, 0xff080810); // the artwork background after RGB565 conversion
        for (int y = 0; y < header; ++y)
            c.blit565(left, y, masthead[y], compact ? logo : wide);
        if (compact)
            for (int y = 0; y < discH; ++y)
                c.blit565(left + logo, (header - discH) / 2 + y, compactDisc[y], discW);
        break;
    }
    case kViews:
        c.fill(r, kGround);
        button(c, {r.x + 3, 7, 74, 42}, "PLAY", v.bank < 0, value);
        button(c, {r.x + 83, 7, 74, 42}, "EDIT", v.bank >= 0, value);
        break;
    case kVoice:
        c.fill(r, kGround);
        c.disc(r.x + 15, 28, 7, v.voices ? 0xff713719 : kRail);
        c.disc(r.x + 15, 28, 4, v.voices ? kOrange : kScale);
        if (v.fine)
            c.text(r.x + 28, 23, "FINE", label, kOrange, 1);
        else
            c.text(r.x + 28, 23, "VOICE", label, v.voices ? kInk : kSoft);
        break;
    case kVolume:
    {
        c.fill(r, kGround);
        key(c, {r.x + 4, 6, r.w - 10, 44}, kFace, v.drag == kLevel ? kOrange : kEdge);
        c.text(r.x + 16, 13, "LEVEL", label, kSoft, 1);
        const double db = v.get(kLevel);
        const int bars = int((db + 48.) * 28. / 54. + 0.5);
        for (int i = 0; i < 28; ++i)
            c.fill({r.x + 16 + i * 6, 31, 4, 10}, i >= bars ? kRail : v.drag == kLevel ? kOrange : kBlue);
        std::snprintf(out, sizeof out, "%.1f", db);
        c.text(width_ - 46 - Canvas::textWidth(out, value), 12, out, value, kInk);
        c.text(width_ - 39, 14, "DB", label, kSoft);
        break;
    }
    case kBanks:
        c.fill(r, kGround);
        for (int i = 0; i < bankCount; ++i)
        {
            const int left = r.x + i * r.w / bankCount;
            button(c, {left + 2, r.y + 1, r.x + (i + 1) * r.w / bankCount - left - 4, r.h - 5},
                   bankLabels[i], i == v.bank);
        }
        break;
    case kWave1:
    case kWave2:
    {
        const SynthParam id = panel == kWave1 ? kOsc1 : kOsc2;
        const auto mix = id == kOsc1 ? kMix1 : kMix2;
        oscillator(c, r, id == kOsc1, v.selected == id, int(v.get(id)), v.get(kPulse), v.get(mix), v.drag == mix);
        break;
    }
    case kModes:
    {
        plate(c, r);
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
        response(c, g, int(v.get(kMode)), x, y, float(res), v.drag == kCutoff || v.drag == kResonance);
        if (fullLayout_)
        {
            const double hz = units::cutoffHz(float(cut));
            if (hz >= 1000)
                std::snprintf(out, sizeof out, "%.2f", hz / 1000.);
            else
                std::snprintf(out, sizeof out, "%.0f", hz);
            const int top = r.y + r.h - 31;
            const int split = r.x + r.w * 55 / 100;
            key(c, {r.x + 4, top - 10, split - r.x - 6, 37}, kWell, v.drag == kCutoff ? kOrange : kWell);
            key(c, {split + 2, top - 10, r.x + r.w - split - 6, 37}, kWell,
                v.pad || v.drag == kResonance ? kOrange : kWell);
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
        key(c, {r.x + 3, r.y + 1, r.w / 2 - 5, r.h - 4}, kWell, v.drag == kFilterEnv ? kOrange : kWell);
        key(c, {r.x + r.w / 2 + 2, r.y + 1, r.w / 2 - 5, r.h - 4}, kWell, v.drag == kLfoPitch ? kOrange : kWell);
        const int x = r.x + 12, y = r.y + 15;
        c.text(x, y, "F ENV", label, kSoft);
        std::snprintf(out, sizeof out, "%+.0f%%", 100 * v.get(kFilterEnv));
        c.text(x + 49, y, out, label, v.drag == kFilterEnv ? kOrange : kIce);
        const int mid = r.x + r.w / 2;

        c.text(mid + 12, y, "LFO", label, kSoft);
        std::snprintf(out, sizeof out, "%.2f ST", v.get(kLfoPitch));
        c.text(mid + 53, y, out, label, v.drag == kLfoPitch ? kOrange : kIce);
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
    if (bank >= 0)
        lastBank_ = bank;
    synth_.suggestPage(bank < 0 ? 0 : bank);
}

void SynthScreen::edit(SynthParam id, double v, PluginBase::Gesture gesture)
{
    synth_.editFromScreen(synthIndex(id), v, gesture);
}

bool SynthScreen::begin(int x, int y)
{
    using G = PluginBase::Gesture;
    const Rect views = rect_[kViews];
    if (views.contains(x, y))
    {
        chooseBank(x < views.x + views.w / 2 ? -1 : lastBank_);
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
            chooseBank(((x - banks.x + 1) * bankCount - 1) / banks.w);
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
    const int step = param.flags & CLAP_PARAM_IS_ENUM ? 24 : 8;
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
        const auto id = bank_ < 0 && (drag_ == kMix1 || drag_ == kMix2)
                            ? (drag_ == kMix1 ? kOsc1 : kOsc2) : drag_;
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
        chooseBank((bank_ + delta % bankCount + bankCount) % bankCount);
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
