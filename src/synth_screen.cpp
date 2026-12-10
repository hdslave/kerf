// SPDX-License-Identifier: MIT
//
// Template Synth's page. Four panels: a touch pad for the filter (left), the envelope's shape, the other sound
// settings, and one light per voice. render compares what each panel shows with the current values and repaints only
// the panels that changed, each clipped to its own rectangle, which it then reports as dirty (SPEC 9).
#include "synth.h"
#include "units.h"

#include <algorithm>
#include <cstdio>
#include <initializer_list>

namespace kerf
{

namespace
{
// Colours, 0xAARRGGBB. Light text on a dark ground, one warm accent: legible at arm's length.
constexpr uint32_t kGround = 0xFF11151A, kPanel = 0xFF1C232B, kGrid = 0xFF2D3843, kInk = 0xFFE9EEF2,
                   kDim = 0xFF8C9AA8, kAccent = 0xFFFFB04A, kLit = 0xFF6FE08F, kUnlit = 0xFF2B343D;
constexpr int kGap = 12;    // between panels and around the edge
constexpr int kLabel = 2;   // font scale of labels (14 px tall)
constexpr int kValue = 3;   // font scale of the main values (21 px tall)

void text(char* out, uint32_t size, const ParamInfo& p, double v)
{
    if (p.toText)
        p.toText(v, out, size);
    else
        std::snprintf(out, size, "%g", v); // a plain number, as the host shows it (plugin_base.cpp)
}
} // namespace

void SynthScreen::open(int width, int height)
{
    // The host chose the canvas within its limits (SPEC 9, The plug-in's screen); lay the panels out to fit it.
    width_ = width;
    height_ = height;
    const int padW = width * 2 / 5 - kGap;
    rect_[kPad] = {kGap, kGap, padW, height - 2 * kGap};
    const int x = kGap + padW + kGap, w = width - x - kGap;
    const int envH = height * 11 / 20 - kGap;
    rect_[kEnvelope] = {x, kGap, w, envH};
    const int infoY = kGap + envH + 8, infoH = height / 5;
    rect_[kInfo] = {x, infoY, w, infoH};
    const int voicesY = infoY + infoH + 8;
    rect_[kVoices] = {x, voicesY, w, height - voicesY - kGap};
    valid_ = false;
    endDrag(); // a new canvas: the pad is somewhere else now
    synth_.screenRendered(); // a request made while the page was closed must not block the next one
}

void SynthScreen::endDrag()
{
    // A drag ends with its gestures, also when the page closes or the canvas changes under the finger: after on_close
    // no touch UP arrives (SPEC 9.7).
    if (! dragging_)
        return;
    dragging_ = false;
    for (SynthParam id : {kCutoff, kResonance})
        synth_.editFromScreen(synthIndex(id), synth_.value(synthIndex(id)), PluginBase::Gesture::End);
}

bool SynthScreen::differs(Panel panel, const View& a, const View& b) const
{
    auto same = [&](SynthParam id) { return a.v[synthIndex(id)] == b.v[synthIndex(id)]; };
    switch (panel)
    {
    case kPad:
        return ! same(kCutoff) || ! same(kResonance) || a.dragging != b.dragging;
    case kEnvelope:
        return ! same(kAttack) || ! same(kDecay) || ! same(kSustain) || ! same(kRelease);
    case kInfo:
        return ! same(kOsc1) || ! same(kLevel) || ! same(kFilterEnv) || ! same(kLfoPitch);
    case kVoices:
        return a.voices != b.voices;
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
    for (uint32_t i = 0; i < kSynthParamCount; ++i)
        now.v[i] = synth_.value(i);
    now.voices = synth_.voiceMask();
    now.dragging = dragging_;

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
    char a[32], b[32], line[96];
    auto val = [&](SynthParam id) { return v.v[synthIndex(id)]; };
    auto info = [&](SynthParam id) -> const ParamInfo& { return synth_.param(synthIndex(id)); };
    c.fill(r, kPanel);
    switch (panel)
    {
    case kPad:
    {
        // The filter pad: cutoff left to right, resonance bottom to top. A large target, easy to hit by finger.
        c.text(r.x + 10, r.y + 10, "FILTER", kLabel, kDim);
        const Rect area = {r.x + 14, r.y + 34, r.w - 28, r.h - 74};
        for (int k = 1; k < 4; ++k)
        {
            c.fill({area.x + area.w * k / 4, area.y, 1, area.h}, kGrid);
            c.fill({area.x, area.y + area.h * k / 4, area.w, 1}, kGrid);
        }
        c.outline(area, kGrid, 1);
        const int px = area.x + static_cast<int>(val(kCutoff) * (area.w - 1));
        const int py = area.y + static_cast<int>((1 - val(kResonance)) * (area.h - 1));
        if (v.dragging)
            c.disc(px, py, 16, kInk);
        c.disc(px, py, 11, kAccent);
        text(a, sizeof a, info(kCutoff), val(kCutoff));
        text(b, sizeof b, info(kResonance), val(kResonance));
        std::snprintf(line, sizeof line, "%s  RES %s", a, b);
        c.text(r.x + 10, r.y + r.h - 28, line, kLabel, kInk);
        break;
    }
    case kEnvelope:
    {
        // The envelope's shape: each stage as wide as its knob is turned, the sustain level as a height.
        c.text(r.x + 10, r.y + 10, "ENVELOPE", kLabel, kDim);
        const Rect g = {r.x + 14, r.y + 34, r.w - 28, r.h - 90};
        const int quarter = g.w / 4, bottom = g.y + g.h, top = g.y;
        const int x1 = g.x + static_cast<int>(val(kAttack) * quarter);
        const int x2 = x1 + static_cast<int>(val(kDecay) * quarter);
        const int sustainY = bottom - static_cast<int>(val(kSustain) * g.h);
        const int x3 = g.x + 3 * quarter;
        const int x4 = x3 + static_cast<int>(val(kRelease) * quarter);
        c.fill({g.x, bottom, g.w, 1}, kGrid);
        c.line(g.x, bottom, x1, top, kAccent, 3);
        c.line(x1, top, x2, sustainY, kAccent, 3);
        c.line(x2, sustainY, x3, sustainY, kAccent, 3);
        c.line(x3, sustainY, x4, bottom, kAccent, 3);
        // The four values in four columns, each under the stage it shapes.
        const SynthParam stages[4] = {kAttack, kDecay, kSustain, kRelease};
        const char* const names[4] = {"ATTACK", "DECAY", "SUSTAIN", "RELEASE"};
        for (int k = 0; k < 4; ++k)
        {
            text(a, sizeof a, info(stages[k]), val(stages[k]));
            c.text(g.x + k * quarter, r.y + r.h - 44, names[k], kLabel, kDim);
            c.text(g.x + k * quarter, r.y + r.h - 24, a, kLabel, kInk);
        }
        break;
    }
    case kInfo:
    {
        text(a, sizeof a, info(kOsc1), val(kOsc1));
        text(b, sizeof b, info(kLevel), val(kLevel));
        std::snprintf(line, sizeof line, "%s  %s", a, b);
        c.text(r.x + 10, r.y + 8, line, kValue, kInk);
        char e[32];
        text(a, sizeof a, info(kFilterEnv), val(kFilterEnv));
        text(e, sizeof e, info(kLfoPitch), val(kLfoPitch));
        std::snprintf(line, sizeof line, "FILTER %s  LFO %s", a, e);
        c.text(r.x + 10, r.y + 8 + Canvas::textHeight(kValue) + 8, line, kLabel, kDim);
        break;
    }
    case kVoices:
    {
        const int x = c.text(r.x + 10, r.y + (r.h - Canvas::textHeight(kLabel)) / 2, "VOICE", kLabel, kDim) + 16;
        const int size = std::max(6, std::min(r.h - 16, (r.x + r.w - x - 10) / static_cast<int>(Synth::kVoiceCount) - 6));
        for (uint32_t i = 0; i < Synth::kVoiceCount; ++i)
            c.fill({x + static_cast<int>(i) * (size + 8), r.y + (r.h - size) / 2, size, size},
                   (v.voices >> i) & 1 ? kLit : kUnlit);
        break;
    }
    default:
        break;
    }
}

// ---- Input ----------------------------------------------------------------------------------------------------

void SynthScreen::padValues(int32_t x, int32_t y, double& cutoff, double& resonance) const
{
    const Rect r = rect_[kPad];
    const Rect area = {r.x + 14, r.y + 34, r.w - 28, r.h - 74};
    cutoff = std::min(1.0, std::max(0.0, double(x - area.x) / std::max(1, area.w - 1)));
    resonance = std::min(1.0, std::max(0.0, 1.0 - double(y - area.y) / std::max(1, area.h - 1)));
}

bool SynthScreen::touch(int32_t phase, int32_t x, int32_t y)
{
    // A drag that starts on the pad sets cutoff and resonance until the finger lifts, even if it leaves the pad.
    // It is one gesture for each parameter, so the host records it as one move (SPEC 6, Parameters and the encoders).
    using G = PluginBase::Gesture;
    if (phase == SIXTEEN_TOUCH_DOWN && ! rect_[kPad].contains(x, y))
        return false;
    if (phase != SIXTEEN_TOUCH_DOWN && ! dragging_)
        return false;
    double cutoff, resonance;
    padValues(x, y, cutoff, resonance);
    const G g = phase == SIXTEEN_TOUCH_DOWN ? G::Begin : phase == SIXTEEN_TOUCH_UP ? G::End : G::None;
    synth_.editFromScreen(synthIndex(kCutoff), cutoff, g);
    synth_.editFromScreen(synthIndex(kResonance), resonance, g);
    dragging_ = phase != SIXTEEN_TOUCH_UP;
    return true; // consumed: the host renders on its next frame
}

bool SynthScreen::selectorTurn(int32_t delta)
{
    // The big knob steps through the waveforms.
    const uint32_t i = synthIndex(kOsc1);
    const double now = synth_.value(i);
    const double next = std::min(2.0, std::max(0.0, now + (delta > 0 ? 1 : delta < 0 ? -1 : 0)));
    if (next == now)
        return false;
    synth_.editFromScreen(i, next, PluginBase::Gesture::Single);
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
                                                        nullptr}; // the selector's push does nothing here

// knobs is null: a version 1 host then pages through the parameters six at a time in their order, which this
// plug-in arranged to match its two remote-controls pages (SPEC 6, Parameters and the encoders).
const sixteen_plugin_screen_v1_t SynthScreen::kVersion1 = {open1, close2, render1, touch2, turn2, nullptr, nullptr};

} // namespace kerf
