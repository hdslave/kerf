// SPDX-License-Identifier: MIT
// Exercise the actual CLAP module, including its event slicer, state and control ramps.
#include "synth.h"
#include "units.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <utility>
#include <vector>

namespace
{
using namespace kerf;

void check(bool ok, const char* what)
{
    if (! ok)
    {
        std::fprintf(stderr, "FAIL: %s\n", what);
        std::exit(1);
    }
}

const clap_plugin_factory_t* factory;
void noop(const clap_host_t*) {}
const void* noExtension(const clap_host_t*, const char*) { return nullptr; }
const clap_host_t host{CLAP_VERSION_INIT, nullptr, "kerf-test", "test", "", "1", noExtension, noop, noop, noop};

struct Instance
{
    const clap_plugin_t* p;
    explicit Instance(const clap_host_t* owner = &host) : p(factory->create_plugin(factory, owner, "com.hdslave.kerf"))
    {
        check(p && p->init(p), "initialize Kerf");
    }
    ~Instance() { p->destroy(p); }
    void preset(const char* key)
    {
        auto* load = static_cast<const clap_plugin_preset_load_t*>(p->get_extension(p, CLAP_EXT_PRESET_LOAD));
        check(load && load->from_location(p, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key), key);
    }
    const clap_plugin_params_t* params() const
    {
        return static_cast<const clap_plugin_params_t*>(p->get_extension(p, CLAP_EXT_PARAMS));
    }
    double value(clap_id param) const
    {
        double v;
        check(params()->get_value(p, param, &v), "read parameter");
        return v;
    }
};

struct State
{
    std::vector<uint8_t> bytes;
    size_t at = 0;
    void save(const clap_plugin_t* p)
    {
        bytes.clear();
        const clap_ostream_t out{this, [](const clap_ostream_t* s, const void* data, uint64_t n) -> int64_t {
            auto& buffer = static_cast<State*>(s->ctx)->bytes;
            auto* b = static_cast<const uint8_t*>(data);
            buffer.insert(buffer.end(), b, b + n);
            return n;
        }};
        auto* state = static_cast<const clap_plugin_state_t*>(p->get_extension(p, CLAP_EXT_STATE));
        check(state && state->save(p, &out), "save state");
    }
    void load(const clap_plugin_t* p)
    {
        at = 0;
        const clap_istream_t in{this, [](const clap_istream_t* s, void* data, uint64_t n) -> int64_t {
            auto& b = *static_cast<State*>(s->ctx);
            size_t count = std::min<size_t>(n, b.bytes.size() - b.at);
            std::memcpy(data, b.bytes.data() + b.at, count);
            b.at += count;
            return count;
        }};
        auto* state = static_cast<const clap_plugin_state_t*>(p->get_extension(p, CLAP_EXT_STATE));
        check(state && state->load(p, &in), "load state");
    }
};

void checkState()
{
    Instance s;
    auto* p = s.p;
    auto* pages = static_cast<const clap_plugin_remote_controls_t*>(p->get_extension(p, CLAP_EXT_REMOTE_CONTROLS));
    clap_remote_controls_page_t page{};
    check(pages && pages->count(p) == kSynthBanks && pages->get(p, 4, &page) && page.param_ids[0] == 25, "Drive page");
    const clap_id sound[] = {kOsc1, kOsc2, kDetune, kCutoff, kResonance, kLevel};
    check(pages->get(p, 0, &page) && std::equal(sound, sound + 6, page.param_ids), "Sound encoders");
    check(pages->get(p, 5, &page) && page.param_ids[0] == 26 && page.param_ids[1] == 27, "Dynamics page");
    check(pages->get(p, 6, &page) && page.param_ids[0] == 28 && page.param_ids[1] == 29 &&
          page.param_ids[2] == 30 && page.param_ids[3] == 31 && page.param_ids[4] == kGlide &&
          page.param_ids[5] == kAttack, "Articulation page");
    check(pages->get(p, 7, &page) && page.param_ids[0] == 32 && page.param_ids[1] == kFilterEnv &&
          page.param_ids[2] == kCutoff && page.param_ids[3] == kResonance && page.param_ids[4] == 33 &&
          page.param_ids[5] == 34, "Contour page");
    check(pages->get(p, 8, &page) && page.param_ids[0] == 35 && page.param_ids[1] == 36 &&
          page.param_ids[2] == kMix2 && page.param_ids[3] == kSub && page.param_ids[4] == kDetune &&
          page.param_ids[5] == 37, "Harmony page");
    check(pages->get(p, 9, &page) && page.param_ids[0] == kOsc1 && page.param_ids[1] == 42 &&
          page.param_ids[2] == 43 && page.param_ids[3] == kMix1 && page.param_ids[4] == 38 &&
          page.param_ids[5] == 39, "Osc 1 page");
    check(pages->get(p, 10, &page) && page.param_ids[0] == kOsc2 && page.param_ids[1] == 44 &&
          page.param_ids[2] == 45 && page.param_ids[3] == kMix2 && page.param_ids[4] == 40 &&
          page.param_ids[5] == 41, "Osc 2 page");
    check(pages->get(p, 11, &page) && page.param_ids[0] == 46 && page.param_ids[1] == 47 &&
          page.param_ids[4] == 48, "Sub and noise page");
    check(s.params()->count(p) == kSynthParamCount && s.value(kDriveCurve) == 0, "Classic default");
    for (auto id : {kOsc1Warp, kOsc2Warp, kSubShape, kNoiseColour})
        for (int v = 0; v < (id == kSubShape ? 5 : id == kNoiseColour ? 3 : kWarpModes); ++v)
        {
            char text[32];
            double back = -1;
            check(s.params()->value_to_text(p, id, v, text, sizeof text) &&
                      s.params()->text_to_value(p, id, text, &back) && back == v,
                  "source text round trip");
        }
    for (double v : {0., 1./3., .52, 2./3., 1.})
    {
        char text[32];
        double back = -1;
        check(s.params()->value_to_text(p, kOsc1Shape, v, text, sizeof text) &&
              s.params()->text_to_value(p, kOsc1Shape, text, &back) && back == v, "target text round trip");
    }
    for (unsigned i = 0; i < kSynthParamCount; ++i)
    {
        clap_param_info_t info{};
        check(s.params()->get_info(p, i, &info) && info.id == i + 1, "permanent parameter id");
    }
    for (auto id : {kDrive, kDriveCurve})
        for (double v : {0., 1.})
        {
            char text[32];
            double back = -1;
            check(s.params()->value_to_text(p, id, v, text, sizeof text) &&
                  s.params()->text_to_value(p, id, text, &back) && back == v, "drive text round trip");
        }
    for (auto id : {kPitchStart, kPitchDecay, kOsc2Phase, kTrigger})
        for (double v : {0., 1., 2.})
        {
            char text[48];
            double back = -1;
            if (v == 2 && (id == kPitchDecay || id == kOsc2Phase))
                continue;
            check(s.params()->value_to_text(p, id, v, text, sizeof text) &&
                  s.params()->text_to_value(p, id, text, &back) && std::abs(back - v) < 1.e-6,
                  "articulation text round trip");
        }
    for (auto id : {kFilterDecay, kLfoPhase, kNoteBlend})
        for (double v : {0., 1., 2., 3.})
        {
            if (v > 1 && id != kNoteBlend)
                continue;
            char text[48];
            double back = -1;
            check(s.params()->value_to_text(p, id, v, text, sizeof text) &&
                  s.params()->text_to_value(p, id, text, &back) && std::abs(back - v) < 1.e-6,
                  "contour text round trip");
        }
    for (auto id : {kEnv2Delay, kEnv2Hold, kEnv3Delay, kEnv3Hold})
    {
        double parsed = -1;
        check(s.params()->text_to_value(p, id, "Off", &parsed) && parsed == 0 &&
              s.params()->text_to_value(p, id, "1 ms", &parsed) && parsed > 0,
              "shortest envelope delay and hold stay enabled");
    }
    double shortDecay = 0;
    check(s.params()->text_to_value(p, kFilterDecay, "1 ms", &shortDecay) && shortDecay > 0,
          "shortest independent decay stays unlinked");
    for (auto id : {kOsc2Interval, kSubInterval, kTuning})
        for (int v = id == kTuning ? 0 : -24; v <= (id == kTuning ? 1 : 24); ++v)
        {
            char text[32];
            double back = -100;
            check(s.params()->value_to_text(p, id, v, text, sizeof text) &&
                  s.params()->text_to_value(p, id, text, &back) && back == v, "harmony text round trip");
        }
    State old, modern, expressive, articulated, contour, harmony;
    s.preset("square-bass");
    old.save(p);
    check(old.bytes.size() == 3 + 12 * kSynthParamCount && old.bytes[0] == 1 && old.bytes[1] == kSynthParamCount, "state layout");
    {
        // A project saved before the warps (37 records) opens with both warps Off.
        State warped = old;
        auto put = [&](SynthParam id, double v) { std::memcpy(warped.bytes.data() + 3 + synthIndex(id) * 12 + 4, &v, 8); };
        put(kOsc1Warp, 3);
        put(kOsc2WarpAmount, .5);
        put(kSubShape, kSubPulse);
        put(kOsc2Morph, .625);
        put(kNoiseColour, kPink);
        warped.load(p);
        check(s.value(kSubShape) == kSubPulse && s.value(kOsc2Morph) == .625 && s.value(kNoiseColour) == kPink,
              "new source settings recall");
        put(kUni2Count, 7);
        put(kFilterA, 4);
        put(kFilterB, 8);
        put(kRoute8Source, srcEnv3);
        put(kRoute8Dest, dstCut);
        put(kRoute8Depth, -.72);
        warped.load(p);
        State expanded;
        expanded.save(p);
        check(warped.bytes == expanded.bytes && s.value(kRoute8Depth) == -.72, "full matrix recall");
        warped.bytes.resize(579);
        warped.bytes[1] = 48;
        warped.load(p);
        check(s.value(kUni2Count) == 1 && s.value(kFilterA) == 0 && s.value(kAWet) == 1 &&
              s.value(kFilterB) == 0 && s.value(kRoute8Depth) == 0, "prior shape state bypasses stereo and matrix");
        warped.bytes.resize(495);
        warped.bytes[1] = 41;
        warped.load(p);
        for (clap_id i = kOsc1Shape; i <= kNoiseColour; ++i)
            check(s.value(i) == 0, "pre-morph projects reset new sources");
        check(s.value(kOsc1Warp) == 3 && s.value(kOsc2WarpAmount) == .5, "warps load");
        State before = old;
        before.bytes.resize(447);
        before.bytes[1] = 37;
        before.load(p);
        check(s.value(kOsc1Warp) == 0 && s.value(kOsc2WarpAmount) == 0 && s.value(kOsc1) == 1, "warps absent load Off");
    }
    old.bytes.resize(291); // v1, before the new parameter
    old.bytes[1] = 24;
    s.preset("smooth-lead");
    check(s.value(kDriveCurve) == 1, "Smooth preset");
    modern.save(p);
    modern.bytes.resize(303); // 0.2.0 added Drive curve
    modern.bytes[1] = 25;
    s.preset("touch-bass");
    expressive.save(p);
    expressive.bytes.resize(327);
    expressive.bytes[1] = 27;
    s.preset("scoop-lead");
    articulated.save(p);
    articulated.bytes.resize(375);
    articulated.bytes[1] = 31;
    s.preset("bloom-keys");
    contour.save(p);
    contour.bytes.resize(411);
    contour.bytes[1] = 34;
    s.preset("velvet-major");
    harmony.save(p);
    contour.load(p);
    check(s.value(kOsc2Interval) == 0 && s.value(kSubInterval) == -12 && s.value(kTuning) == 0,
          "old projects keep unison and octave-down sub");
    harmony.load(p);
    check(s.value(kOsc2Interval) == 4 && s.value(kSubInterval) == 7 && s.value(kTuning) == 1,
          "harmony recall");
    articulated.load(p);
    check(s.value(kFilterDecay) == 0 && s.value(kLfoPhase) == 0 && s.value(kNoteBlend) == 0,
          "existing patches keep linked filter, zero LFO phase and no blend");
    contour.load(p);
    check(s.value(kFilterDecay) == .58 && s.value(kLfoPhase) == .25 && s.value(kNoteBlend) == 2,
          "contour recall");
    old.load(p);
    check(s.value(kDriveCurve) == 0 && s.value(kDrive) == .35, "old patch defaults to Classic");
    check(s.value(kInputTrim) == 0 && s.value(kVelocityFilter) == 0, "original state defaults");
    articulated.load(p);
    check(s.value(kPitchStart) == -7 && s.value(kPitchDecay) == .32 && s.value(kOsc2Phase) == .16 &&
          s.value(kTrigger) == 1, "articulation recall");
    expressive.load(p);
    check(s.value(kPitchStart) == 0 && s.value(kPitchDecay) == .25 && s.value(kOsc2Phase) == .37 &&
          s.value(kTrigger) == 0, "0.3.0 state defaults");
    check(s.value(kInputTrim) == -4 && s.value(kVelocityFilter) == 3, "dynamics state recall");
    modern.load(p);
    check(s.value(kInputTrim) == 0 && s.value(kVelocityFilter) == 0, "0.2.0 state defaults");
    check(s.value(kDriveCurve) == 1 && s.value(kDrive) == .85, "Smooth state recall");
    s.preset("square-punch");
    check(s.value(kDriveCurve) == 0 && s.value(kDrive) == .15 && s.value(kLevel) == -10.6 &&
          std::abs(units::hz(s.value(kCutoff)) - 207.) < .001, "Square Punch");
}

struct Events
{
    std::vector<const clap_event_header_t*> queue;
    clap_input_events_t input{
        this,
        [](const clap_input_events_t* e) { return static_cast<uint32_t>(static_cast<Events*>(e->ctx)->queue.size()); },
        [](const clap_input_events_t* e, uint32_t i) { return static_cast<Events*>(e->ctx)->queue[i]; }};
};

struct Event
{
    uint32_t at;
    clap_id id;
    double value;
    clap_event_param_value_t v{};
    clap_event_note_expression_t expr{{}, 0, -1, 0, 0, -1, 0.};
    clap_event_note_t note{};
    const clap_event_header_t* make(uint32_t offset)
    {
        const auto t = at - offset;
        if (id == 0 || id == 302)
        {
            const uint16_t type = id == 302 ? CLAP_EVENT_NOTE_CHOKE
                                            : value > 0 ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
            note.header = {sizeof note, t, CLAP_CORE_EVENT_SPACE_ID, type, 0};
            note.key = static_cast<int16_t>(std::abs(value));
            note.note_id = note.key;
            note.velocity = .9;
            return &note.header;
        }
        if (id == 300 || id == 301)
        {
            expr.header = {sizeof expr, t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0};
            expr.expression_id = id == 300 ? CLAP_NOTE_EXPRESSION_TUNING : CLAP_NOTE_EXPRESSION_PRESSURE;
            expr.value = value;
            return &expr.header;
        }
        v.header = {sizeof v, t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
        v.param_id = id;
        v.value = value;
        v.note_id = v.key = v.channel = v.port_index = -1;
        return &v.header;
    }
};

struct PanelHost
{
    int dirties = 0, redraws = 0;
    int flushes = 0, rescans = 0, callbacks = 0, changes = 0;
    clap_id page = CLAP_INVALID_ID;
    clap_host_t api = host;
    PanelHost()
    {
        api.host_data = this;
        api.request_callback = [](const clap_host_t* h) { ++static_cast<PanelHost*>(h->host_data)->callbacks; };
        api.get_extension = [](const clap_host_t*, const char* id) -> const void* {
            static const clap_host_params_t params{
                [](const clap_host_t* h, clap_param_rescan_flags flags) {
                    check(flags == CLAP_PARAM_RESCAN_VALUES, "only values changed");
                    ++static_cast<PanelHost*>(h->host_data)->rescans;
                },
                nullptr,
                [](const clap_host_t* h) { ++static_cast<PanelHost*>(h->host_data)->flushes; }};
            static const clap_host_state_t state{
                [](const clap_host_t* h) { ++static_cast<PanelHost*>(h->host_data)->dirties; }};
            static const clap_host_remote_controls_t pages{
                [](const clap_host_t* h) { ++static_cast<PanelHost*>(h->host_data)->changes; },
                [](const clap_host_t* h, clap_id page) { static_cast<PanelHost*>(h->host_data)->page = page; }};
            static const sixteen_host_screen_t screen{
                sizeof(screen), SIXTEEN_SCREEN_VERSION, [](const void* h) {
                    ++static_cast<PanelHost*>(static_cast<const clap_host_t*>(h)->host_data)->redraws;
                }};
            if (!std::strcmp(id, CLAP_EXT_STATE))
                return &state;
            if (!std::strcmp(id, CLAP_EXT_PARAMS))
                return &params;
            if (!std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS))
                return &pages;
            if (!std::strcmp(id, SIXTEEN_EXT_SCREEN_HOST))
                return &screen;
            return nullptr;
        };
    }
};

// The middles of the host's six readouts, across a 780-pixel canvas, and the pages in the order of the views.
constexpr int encoders[] = {48, 184, 321, 458, 595, 732};
constexpr int cellFrom[] = {0, 119, 256, 393, 530, 666}, cellTo[] = {113, 250, 387, 524, 660, 780};
constexpr int pages[] = {9, 12, 10, 13, 11, 8, 14, 15, 4, 5, 1, 0, 2, 7, 16, 17, 3, 6, 20, 21, 22, 23, 19, 18};
constexpr int viewsY = 18, tabsY = 50, cellsY = 200;
constexpr int rowY[] = {94, 149, 204, 259}; // of the routes
constexpr int tabB = 620, filterTabs = 54; // the second tab over the filter's window on Play

// The settings that share a pad, across and up.
constexpr clap_id pads[][2] = {{kCutoff, kResonance}, {kBCutoff, kBRes}, {kUni1Detune, kUni1Blend},
                               {kUni2Detune, kUni2Blend}, {kFilterDecay, kFilterEnv}};
bool sharePad(clap_id a, clap_id b)
{
    return std::any_of(std::begin(pads), std::end(pads),
                       [&](auto& pad) { return (a == pad[0] && b == pad[1]) || (a == pad[1] && b == pad[0]); });
}

// A panel on a sound in which every setting can show.
struct Panel
{
    static constexpr int w = 780, h = 285;
    int width = w;
    Instance ins;
    const clap_plugin_t* p = ins.p;
    const sixteen_plugin_screen_t* screen =
        static_cast<const sixteen_plugin_screen_t*>(p->get_extension(p, SIXTEEN_EXT_SCREEN));
    std::vector<uint32_t> pixels = std::vector<uint32_t>(w * h, 0xdeadbeef);
    sixteen_screen_surface_t surface{sizeof surface, SIXTEEN_SCREEN_VERSION, pixels.data(), w, h, w, 0, 0};
    sixteen_screen_rect_t dirty[16]{};

    Panel()
    {
        screen->on_open(p, w, h);
        for (auto [id, value] : {std::pair<clap_id, double>{kOsc1Warp, 2}, {kOsc2Warp, 2}, {kUni1Count, 5},
                                 {kUni2Count, 5}, {kOsc1Shape, 1. / 3}, {kOsc2Shape, 1. / 3}, {kOsc1Morph, .4},
                                 {kOsc2Morph, .4}, {kFilterA, 3}, {kFilterB, 4}, {kDrive, .5}, {kMix1, .6},
                                 {kMix2, .6}, {kSub, .6}, {kNoise, .6}, {kSubShape, 4}, {kFilterEnv, .6},
                                 {kPitchStart, 12}, {kGlide, .5}, {kLfoPitch, .4}, {kLfoFilter, .4}})
            set(id, value);
        render(true);
    }
    ~Panel() { screen->on_close(p); }
    void reopen(int to)
    {
        screen->on_close(p);
        width = to;
        pixels.assign(size_t(to) * h, 0xdeadbeef);
        surface.pixels = pixels.data();
        surface.width = surface.stride = uint16_t(to);
        screen->on_open(p, uint32_t(to), h);
    }
    uint32_t render(bool full) { return screen->render(p, &surface, full, dirty, 16); }
    void touch(int phase, int x, int y) { screen->touch(p, phase, x, y); }
    // Filter B in the window of the pages that show either one.
    void showFilterB()
    {
        show(-1);
        touch(SIXTEEN_TOUCH_DOWN, tabB, filterTabs);
        render(false);
    }
    static bool showsEither(int bank) { return bank < 0 || pages[bank] == 0 || pages[bank] == 4 || pages[bank] == 7; }
    uint32_t set(clap_id id, double value)
    {
        const clap_output_events_t out{nullptr,
                                       [](const clap_output_events_t*, const clap_event_header_t*) { return true; }};
        Event e{0, id, value};
        Events events;
        events.queue.push_back(e.make(0));
        ins.params()->flush(p, &events.input, &out);
        return render(false);
    }
    // Play, or a page by its place in the views.
    void show(int bank)
    {
        const auto column = [&](int i) { return encoders[i] * width / w; };
        for (auto at : {std::pair{column(1 + (bank + 6) / 6), viewsY}, {column((bank + 6) % 6), tabsY}})
            for (int phase : {SIXTEEN_TOUCH_DOWN, SIXTEEN_TOUCH_UP})
                if (bank >= 0 || at.second == viewsY)
                    screen->touch(p, phase, at.first, at.second);
        render(false);
    }
};

// On every page a setting is drawn over its own encoder, and the host's page shows between the cells.
void checkColumns(bool filterB)
{
    Panel c;
    if (filterB)
        c.showFilterB();
    constexpr int w = Panel::w, h = Panel::h;
    auto* remote = static_cast<const clap_plugin_remote_controls_t*>(c.p->get_extension(c.p, CLAP_EXT_REMOTE_CONTROLS));
    for (int bank = -1; bank < 24; ++bank)
    {
        if (filterB && ! Panel::showsEither(bank))
            continue;
        c.show(bank);
        clap_remote_controls_page_t mapping{};
        check(remote->get(c.p, bank < 0 ? 0 : pages[bank], &mapping), "column page");
        const int top = bank < 0 ? 36 : 70;
        bool covered[w]{};
        for (int k = 0; k < 6; ++k)
        {
            const clap_id id = mapping.param_ids[k];
            clap_param_info_t param{};
            check(c.ins.params()->get_info(c.p, id - 1, &param), "column id");
            const double old = c.ins.value(id);
            c.set(id, param.min_value);
            const auto before = c.pixels;
            const auto count = c.set(id, param.max_value);
            bool moved = false;
            for (uint32_t i = 0; i < count; ++i)
            {
                const auto& r = c.dirty[i];
                if (r.x > encoders[k] || encoders[k] >= r.x + r.width || r.y < top)
                    continue;
                for (int x = r.x; x < r.x + r.width; ++x)
                    covered[x] = true;
                for (int y = r.y; y < r.y + r.height; ++y)
                    for (int x = r.x; x < r.x + r.width; ++x)
                        moved |= before[y * w + x] != c.pixels[y * w + x];
            }
            if (! moved)
                std::fprintf(stderr, "page %d, column %d, %s\n", bank < 0 ? 0 : pages[bank], k, param.name);
            check(moved, "a setting shows over its encoder");
            c.set(id, old);
        }
        // The cells fill the width but for the gaps, and a gap stands half way between two readouts.
        for (int x = 0; x < w; ++x)
        {
            bool clear = true;
            for (int y = top; y < h; ++y)
            {
                const uint32_t alpha = c.pixels[y * w + x] >> 24;
                check(covered[x] || ! alpha, "nothing is painted between the cells");
                clear &= ! alpha;
            }
            bool gap = false;
            for (int k = 0; k < 5; ++k)
                gap |= std::abs(2 * x + 1 - encoders[k] - encoders[k + 1]) <= 8;
            check(! clear || gap, "a gap stands between two readouts");
        }
        for (int y = 4; y < 27; ++y)
            for (int x = 4; x < 109; ++x)
                check(c.pixels[y * w + x] >> 24 == 255, "the name and its light stand on a plate");
        for (int k = 1; k < 6; ++k)
            check(c.pixels[(viewsY - 12) * w + encoders[k]] >> 24 == 255, "a view stands over its encoder");
    }
}

// A title stands in the middle of its key.
void checkTitles()
{
    Panel c;
    for (int bank = -1; bank < 24; ++bank)
    {
        c.show(bank);
        for (int row = bank < 0 ? 1 : 0; row < 2; ++row)
            for (int k = row; k < 6; ++k)
            {
                int from = Panel::w, to = 0;
                for (int y = row ? 9 : 45; y < (row ? 22 : 58); ++y)
                {
                    const uint32_t* line = &c.pixels[y * Panel::w];
                    const int ground = line[cellFrom[k] + 6] >> 8 & 255;
                    for (int x = cellFrom[k] + 6; x < cellTo[k] - 6; ++x)
                        if (std::abs(int(line[x] >> 8 & 255) - ground) > 60)
                            from = std::min(from, x), to = std::max(to, x + 1);
                }
                if (to <= from || std::abs(from + to - cellFrom[k] - cellTo[k]) > 2)
                    std::fprintf(stderr, "page %d, %s %d: %d to %d\n", bank, row ? "view" : "name", k, from, to);
                check(to > from && std::abs(from + to - cellFrom[k] - cellTo[k]) <= 2, "a title in the middle of its key");
            }
    }
}

// Every setting moves its picture, whatever holds it back: a stack of one voice, a warp that is off, no amount.
void checkHeldBack()
{
    const Instance fresh;
    for (int patch = 0; patch < 5; ++patch)
    {
        Panel c;
        for (clap_id id = 1; id <= kSynthParamCount; ++id)
        {
            clap_param_info_t param{};
            check(c.ins.params()->get_info(c.p, id - 1, &param), "setting");
            c.set(id, patch < 3 ? fresh.value(id) : param.default_value);
        }
        if (patch == 4)
        {
            c.set(kFilterB, 3);
            c.showFilterB();
        }
        if (patch == 1)
            for (auto [id, value] : {std::pair<clap_id, double>{kUni1Count, 4}, {kUni2Count, 3}, {kUni1Blend, 0},
                                     {kUni2Blend, 0}, {kLfoSync, 2}, {kOsc1Warp, 3}, {kOsc2Warp, 3}, {kDrive, 0}})
                c.set(id, value);
        if (patch == 2)
            for (auto [id, value] : {std::pair<clap_id, double>{kOsc1WarpAmount, .4}, {kOsc2WarpAmount, .4},
                                     {kFilterEnv, .04}, {kGlide, .5}, {kSubShape, 1}, {kPitchStart, -1}})
                c.set(id, value);
        auto* remote = static_cast<const clap_plugin_remote_controls_t*>(c.p->get_extension(c.p, CLAP_EXT_REMOTE_CONTROLS));
        for (int bank = 0; bank < 24; ++bank)
        {
            c.show(bank);
            clap_remote_controls_page_t mapping{};
            check(remote->get(c.p, pages[bank], &mapping), "page");
            for (int k = 0; k < 6; ++k)
            {
                const clap_id id = mapping.param_ids[k];
                clap_param_info_t param{};
                check(c.ins.params()->get_info(c.p, id - 1, &param), "setting");
                const bool stepped = param.flags & CLAP_PARAM_IS_STEPPED;
                const int steps = stepped ? int(param.max_value - param.min_value) : 8;
                const double old = c.ins.value(id);
                c.set(id, param.min_value);
                for (int i = 1; i <= steps; ++i)
                {
                    const auto before = c.pixels;
                    c.set(id, param.min_value + i * (param.max_value - param.min_value) / steps);
                    int moved = 0;
                    for (size_t j = 0; j < before.size(); ++j)
                        moved += before[j] != c.pixels[j];
                    if (moved < 8)
                        std::fprintf(stderr, "patch %d, page %d, %s, step %d: %d pixels\n", patch, pages[bank], param.name, i, moved);
                    check(moved >= 8, "a setting that is held back still moves its picture");
                }
                c.set(id, old);
            }
        }
    }
}

// A cell lights up under a finger, and a tap that slides is a tap.
void checkFinger()
{
    Panel c;
    int taps = 0;
    auto touch = [&](int phase, int x, int y) { c.screen->touch(c.p, phase, x, y); };
    for (int bank = -1; bank < 24; ++bank)
    {
        c.show(bank);
        const bool routes = bank >= 18 && bank < 22;
        for (int k = 0; k < 6; ++k)
        {
            const int x = encoders[k], y = routes ? rowY[bank - 18] : cellsY;
            double all[kSynthParamCount];
            auto keep = [&] { for (uint32_t i = 0; i < kSynthParamCount; ++i) all[i] = c.ins.value(i + 1); };
            auto restore = [&] {
                for (uint32_t i = 0; i < kSynthParamCount; ++i)
                    if (c.ins.value(i + 1) != all[i])
                        c.set(i + 1, all[i]);
            };
            keep();
            c.render(true);
            const auto before = c.pixels;
            touch(SIXTEEN_TOUCH_DOWN, x, y);
            c.render(false);
            const auto pressed = c.pixels;
            c.render(true);
            check(pressed == c.pixels, "a press repaints all that shows it");
            // The edge above and below the finger, for the whole width of its column.
            const int top = routes ? y - 24 : bank < 0 ? 36 : 70;
            int lit = 0;
            for (int row = top; row < (routes ? y + 26 : Panel::h); ++row)
                lit += before[row * Panel::w + x] != pressed[row * Panel::w + x];
            check(lit >= 2, "a cell lights up under a finger");
            c.screen->on_close(c.p); // lets go of it without a tap
            c.screen->on_open(c.p, Panel::w, Panel::h);
            restore();
            c.render(true);
            check(before == c.pixels || (bank < 0 && k == 1), "and goes out"); // but oscillator 2 stays selected
            if (routes && k % 3 == 1)
                continue; // opens the picker
            double still[kSynthParamCount];
            touch(SIXTEEN_TOUCH_DOWN, x, y);
            touch(SIXTEEN_TOUCH_UP, x, y);
            for (uint32_t i = 0; i < kSynthParamCount; ++i)
                still[i] = c.ins.value(i + 1);
            const bool tapped = std::memcmp(still, all, sizeof all) != 0;
            restore();
            const bool pad = std::any_of(std::begin(pads), std::end(pads), [&](auto& ids) {
                return still[synthIndex(SynthParam(ids[0]))] != all[synthIndex(SynthParam(ids[0]))];
            });
            if (! tapped || pad)
                continue;
            ++taps;
            for (auto slide : {std::pair{0, -20}, {17, 9}, {-22, 5}})
            {
                touch(SIXTEEN_TOUCH_DOWN, x, y);
                touch(SIXTEEN_TOUCH_MOVE, x + slide.first / 2, y + slide.second / 2);
                touch(SIXTEEN_TOUCH_UP, x + slide.first, y + slide.second);
                for (uint32_t i = 0; i < kSynthParamCount; ++i)
                    check(c.ins.value(i + 1) == still[i], "a tap that slides is a tap");
                restore();
            }
        }
    }
    check(taps == 34, "and every list has been tapped");
    // A finger goes from the pad to its edge between two renders.
    c.show(-1);
    for (int x : {520, 391})
    {
        touch(SIXTEEN_TOUCH_DOWN, x, 138);
        c.render(false);
    }
    const auto held = c.pixels;
    c.render(true);
    check(held == c.pixels, "the edge of a pad repaints under a finger");
    touch(SIXTEEN_TOUCH_UP, 391, 138);
    // A fader and a handle stay under the finger.
    auto drag = [&](int bank, int k, int dx, int up) {
        c.show(bank);
        touch(SIXTEEN_TOUCH_DOWN, encoders[k], cellsY);
        touch(SIXTEEN_TOUCH_UP, encoders[k] + dx, cellsY - up);
    };
    auto near = [&](clap_id id, double value) { return std::abs(c.ins.value(id) - value) < 1.e-6; };
    c.set(kLevel, -20);
    drag(-1, 5, 0, 31);
    check(near(kLevel, -20 + 54. * 31 / (249 - 32)), "the level stays under the finger");
    c.set(kMacro1, .2);
    drag(22, 0, 0, 61);
    check(near(kMacro1, .2 + 61. / (215 - 32)), "a macro stays under the finger");
    c.set(kMacro1, .2);
    c.show(22);
    touch(SIXTEEN_TOUCH_DOWN, encoders[0], cellsY);
    touch(SIXTEEN_TOUCH_MOVE, encoders[0], cellsY - 30);
    touch(SIXTEEN_TOUCH_UP, encoders[0] + 40, cellsY - 46);
    check(near(kMacro1, .2 + (30. + 16. / 8) / (215 - 32)), "and goes an eighth of the way beside its line");
    for (int i : {0, 1, 3})
    {
        c.set(kAttack + i, .3);
        drag(12, i, 30, 0);
        check(near(kAttack + i, .3 + 30. / ((i ? 137 : 116) - 18)), "a stage stays under the finger");
    }
    c.set(kSustain, .3);
    drag(12, 2, 0, 50);
    check(near(kSustain, .3 + 50. / (215 - 42)), "the sustain stays under the finger");
    drag(12, 2, 16, 0);
    check(near(kSustain, .4 + 50. / (215 - 42)), "and sideways, 160 pixels are the whole range");
    // Where a tap does something, a drag begins after 24 pixels: from the value that was there, or with one step.
    c.set(kOsc1Shape, .5);
    drag(0, 1, 40, 0);
    check(near(kOsc1Shape, .6), "a shape does not jump");
    drag(0, 1, 0, -40);
    check(near(kOsc1Shape, .5), "nor on the way down");
    c.set(kRoute1Source, 5);
    c.show(18);
    for (auto [way, steps] : {std::pair{24, 1}, {39, 2}, {-24, -1}, {-41, -3}})
    {
        c.set(kRoute1Source, 5);
        touch(SIXTEEN_TOUCH_DOWN, encoders[0], rowY[0]);
        touch(SIXTEEN_TOUCH_UP, encoders[0] + way, rowY[0]);
        check(near(kRoute1Source, 5 + steps), "a long list begins with one step");
    }
}

// What is drawn in white is there to hold. It goes as far as the finger does, waits for one that runs past an end, and
// never shows less than a full repaint would.
void checkHandles()
{
    Panel c;
    auto* remote = static_cast<const clap_plugin_remote_controls_t*>(c.p->get_extension(c.p, CLAP_EXT_REMOTE_CONTROLS));
    int across = 0, upward = 0;
    for (int bank = -1; bank < 22; ++bank)
    {
        c.show(bank);
        clap_remote_controls_page_t mapping{};
        check(remote->get(c.p, bank < 0 ? 0 : pages[bank], &mapping), "handles of a page");
        const bool routes = bank >= 18;
        const int y = routes ? rowY[bank - 18] : cellsY;
        for (int k = 0; k < 6; ++k)
        {
            const clap_id id = mapping.param_ids[k];
            clap_param_info_t param{};
            check(c.ins.params()->get_info(c.p, id - 1, &param), "a handle's setting");
            const double old = c.ins.value(id), start = param.min_value + .6 * (param.max_value - param.min_value);
            const bool stepped = param.flags & CLAP_PARAM_IS_STEPPED;
            for (const bool up : {false, true})
            {
                // The middle of the white in the finger's column, or the end of a depth.
                double side = 0;
                auto white = [&] {
                    const int from = routes ? y + 7 : bank < 0 ? 40 : 74, to = routes ? y + 13 : Panel::h - 8;
                    double sum = 0, n = 0, end = 0;
                    side = 0;
                    for (int row = from; row < to; ++row)
                        for (int col = encoders[k] - 44; col < std::min(encoders[k] + 64, int(Panel::w)); ++col)
                            if ((c.pixels[row * Panel::w + col] & 0xf0f0f0) == 0xf0f0f0)
                                sum += up ? -row : col, side += col, ++n, end = std::max(end, double(col));
                    side /= std::max(1., n);
                    return n == 0 ? 0. : routes ? end : sum / n;
                };
                auto to = [&](int way) {
                    c.touch(SIXTEEN_TOUCH_MOVE, encoders[k] + (up ? 0 : way), y - (up ? way : 0));
                    c.render(false);
                    const auto part = c.pixels;
                    c.render(true);
                    check(part == c.pixels, "a drag repaints all that it changes");
                    return white();
                };
                c.set(id, stepped ? std::round(start) : start);
                c.touch(SIXTEEN_TOUCH_DOWN, encoders[k], y);
                const double first = to(6), beside = side, then = to(26), aside = std::abs(side - beside);
                to(900);
                const double back = to(26);
                to(-900);
                const double again = to(26);
                c.touch(SIXTEEN_TOUCH_UP, encoders[k] + (up ? 0 : 26), y - (up ? 26 : 0));
                c.set(id, old);
                if (first == 0. || then == 0. || std::abs(then - first) < 1. || (up && aside > 2.))
                    continue; // nothing to hold, or it goes sideways
                ++(up ? upward : across);
                const double close = stepped ? 4. : 1.1;
                if (std::abs(then - first - 20.) > close || std::abs(back - then) > .1 || std::abs(again - then) > .1)
                    std::fprintf(stderr, "page %d, %s, %s: %g for 20, then %g and %g\n", bank < 0 ? 0 : pages[bank],
                                 param.name, up ? "up" : "across", then - first, back - then, again - then);
                check(std::abs(then - first - 20.) <= close, "a handle goes as far as the finger");
                check(std::abs(back - then) < .1 && std::abs(again - then) < .1, "and waits for it past either end");
            }
        }
    }
    check(across == 43 && upward == 33, "every handle is held");
}

// A finger on a pad sets two things, each over its whole range, and stays on the cursor. The voices are a ladder.
void checkPads()
{
    Panel c;
    auto* remote = static_cast<const clap_plugin_remote_controls_t*>(c.p->get_extension(c.p, CLAP_EXT_REMOTE_CONTROLS));
    struct Place { int bank, k; const clap_id (&ids)[2]; };
    auto run = [&](const Place& at) {
        c.show(at.bank);
        clap_remote_controls_page_t mapping{};
        check(remote->get(c.p, at.bank < 0 ? 0 : pages[at.bank], &mapping) && mapping.param_ids[at.k] == at.ids[0] &&
              mapping.param_ids[at.k + 1] == at.ids[1], "a pad stands over its two encoders");
        clap_param_info_t across{}, upward{};
        c.ins.params()->get_info(c.p, at.ids[0] - 1, &across);
        c.ins.params()->get_info(c.p, at.ids[1] - 1, &upward);
        double all[kSynthParamCount];
        for (uint32_t i = 0; i < kSynthParamCount; ++i)
            all[i] = c.ins.value(i + 1);
        auto is = [&](double u, double v) {
            const double x = across.min_value + u * (across.max_value - across.min_value);
            const double y = upward.min_value + v * (upward.max_value - upward.min_value);
            return std::abs(c.ins.value(at.ids[0]) - x) < 1.e-9 && std::abs(c.ins.value(at.ids[1]) - y) < 1.e-9;
        };
        const bool tabs = at.ids[0] == kCutoff || at.ids[0] == kBCutoff;
        const int left = cellFrom[at.k] + 11, right = cellTo[at.k + 1] - 12, bottom = Panel::h - 12;
        const int top = (at.bank < 0 ? 36 : 70) + (tabs ? 36 + 10 : 11);
        c.touch(SIXTEEN_TOUCH_DOWN, left, bottom);
        check(is(0, 0), "a pad begins in its lower left corner");
        c.touch(SIXTEEN_TOUCH_MOVE, right, top);
        check(is(1, 1), "and ends in the upper right one");
        c.touch(SIXTEEN_TOUCH_MOVE, -50, 600);
        check(is(0, 0), "a finger that leaves it keeps to its edge");
        c.touch(SIXTEEN_TOUCH_MOVE, left + 60, bottom - 45);
        check(is(60. / (right - left), 45. / (bottom - top)), "the cursor stays under the finger");
        c.render(false);
        check(c.pixels[(bottom - 45) * Panel::w + left + 60] == 0xffffffff, "and shows there");
        c.touch(SIXTEEN_TOUCH_UP, left + 60, bottom - 45);
        if (upward.min_value < 0)
        {
            const int middle = (top + bottom) / 2;
            for (int off : {-1, 0})
            {
                c.touch(SIXTEEN_TOUCH_DOWN, left, middle + off);
                check(c.ins.value(at.ids[1]) == 0, "zero in the middle is easy to find");
            }
            for (int off : {-3, 3})
            {
                c.touch(SIXTEEN_TOUCH_MOVE, left, middle + off);
                check(off * c.ins.value(at.ids[1]) < 0, "for a pixel");
            }
            c.touch(SIXTEEN_TOUCH_UP, left, middle + 3);
        }
        for (uint32_t i = 0; i < kSynthParamCount; ++i)
            check(i + 1 == at.ids[0] || i + 1 == at.ids[1] || c.ins.value(i + 1) == all[i], "a pad sets no other");
    };
    run({-1, 3, pads[0]});
    run({11, 3, pads[0]});
    run({6, 2, pads[0]});
    run({8, 2, pads[0]});
    run({13, 2, pads[0]});
    run({7, 2, pads[1]});
    run({1, 1, pads[2]});
    run({3, 1, pads[3]});
    run({13, 0, pads[4]});
    c.showFilterB();
    run({-1, 3, pads[1]});
    run({8, 2, pads[1]});
    run({13, 2, pads[1]});
    run({6, 2, pads[0]});

    // The voices open as evenly as the finger goes: from the middle, and to the side of the pad at the full detune.
    c.set(kUni1Count, 3);
    c.set(kUni1Blend, .5);
    c.show(1);
    int outer[3]{};
    for (int i = 0; i < 3; ++i)
    {
        c.set(kUni1Detune, .25 + .25 * i);
        for (int x = cellTo[2] - 12; x > (cellFrom[1] + cellTo[2]) / 2 && ! outer[i]; --x)
            if ((c.pixels[260 * Panel::w + x] >> 8 & 255) > 130)
                outer[i] = x;
    }
    check(outer[0] && outer[1] - outer[0] >= 25 && std::abs(outer[2] - 2 * outer[1] + outer[0]) <= 1,
          "the voices open evenly");

    for (auto [bank, count] : {std::pair<int, clap_id>{1, kUni1Count}, {3, kUni2Count}})
    {
        c.show(bank);
        for (int voices = 8; voices >= 1; --voices)
        {
            const int y = 273 - 24 * voices + 12;
            c.touch(SIXTEEN_TOUCH_DOWN, encoders[0], y);
            c.touch(SIXTEEN_TOUCH_UP, encoders[0] + 14, y + 15); // slides
            check(c.ins.value(count) == voices, "a tap on a rung");
            c.render(false);
            for (int rung = 1; rung <= 8; ++rung)
                check((c.pixels[(273 - 24 * rung + 12) * Panel::w + encoders[0]] >> 8 & 255) > 90 == (rung <= voices),
                      "the rungs up to it are lit");
        }
        c.touch(SIXTEEN_TOUCH_DOWN, encoders[0], 250);
        c.touch(SIXTEEN_TOUCH_UP, encoders[0], 250 - 3 * 24);
        check(c.ins.value(count) == 4, "a drag climbs with the finger");
    }
}

// A host's reset leads to a plain number, and a new instance still starts with its own sound.
void checkResets()
{
    Instance ins;
    constexpr std::pair<clap_id, const char*> plain[] = {
        {kDetune, "+0.00 st"}, {kCutoff, "1.00 kHz"}, {kResonance, "0 %"}, {kLevel, "-12.0 dB"}, {kMix1, "100 %"},
        {kMix2, "50 %"}, {kAttack, "5 ms"}, {kDecay, "300 ms"}, {kSustain, "100 %"}, {kRelease, "300 ms"},
        {kFilterEnv, "+0 %"}, {kKeyTrack, "0 %"}, {kLfoRate, "1.00 Hz"}, {kLfoPitch, "+0.00 st"}, {kPulse, "50 %"},
        {kPitchDecay, "100 ms"}, {kOsc2Phase, "0 %"}, {kUni1Detune, "0 %"}, {kUni1Blend, "50 %"}, {kUni1Width, "100 %"},
        {kUni1Phase, "0 %"}, {kUni2Detune, "0 %"}, {kUni2Blend, "50 %"}, {kUni2Width, "100 %"}, {kUni2Phase, "0 %"},
        {kBCutoff, "1.00 kHz"}, {kBRes, "0 %"}, {kEnv2Attack, "10 ms"}, {kEnv2Decay, "200 ms"}, {kEnv2Release, "200 ms"},
        {kEnv3Attack, "10 ms"}, {kEnv3Decay, "200 ms"}, {kEnv3Release, "200 ms"}, {kLfo2Rate, "1.00 Hz"},
        {kLfo3Rate, "1.00 Hz"}, {kLfo4Rate, "1.00 Hz"}, {kSubInterval, "-12 st"}};
    for (clap_id id = 1; id <= kSynthParamCount; ++id)
    {
        clap_param_info_t param{};
        check(ins.params()->get_info(ins.p, id - 1, &param), "setting");
        check(param.default_value >= param.min_value && param.default_value <= param.max_value, "a reset stays in range");
        const auto* at = std::find_if(std::begin(plain), std::end(plain), [&](auto& p) { return p.first == id; });
        char text[64];
        check(ins.params()->value_to_text(ins.p, id, param.default_value, text, sizeof text), "reset text");
        if (at != std::end(plain) && std::strcmp(text, at->second))
            std::fprintf(stderr, "%s resets to %s\n", param.name, text);
        check(at == std::end(plain) ? param.default_value == ins.value(id) : ! std::strcmp(text, at->second), "a reset is a plain number");
    }
    for (auto [id, value] : {std::pair<clap_id, double>{kDetune, .07}, {kCutoff, .58}, {kMix2, .45}, {kUni1Detune, .18}})
        check(ins.value(id) == value, "the first sound stays");
    // What an old project does not name keeps the value that it had there.
    State empty;
    empty.bytes = {1, 0, 0};
    empty.load(ins.p);
    for (auto [id, value] : {std::pair<clap_id, double>{kDetune, .07}, {kUni1Blend, .55}, {kEnv2Decay, .34}, {kBRes, .2}})
        check(ins.value(id) == value, "and so does an old project's");
}

// A change of any setting, on the page or not, repaints all that shows it. A plain sound shows less of the others.
void checkDependencies(bool filterB, bool plain = false, int fm = 0)
{
    Panel c;
    if (filterB)
        c.showFilterB();
    if (fm)
        c.set(fm == 1 ? kOsc1Warp : kOsc2Warp, kWarpFm);
    if (plain)
        for (auto [id, value] : {std::pair<clap_id, double>{kOsc1Shape, 1}, {kOsc2Shape, 1}, {kOsc1Morph, 0}, {kOsc2Morph, 0},
                                 {kOsc1Warp, 0}, {kOsc2Warp, 0}, {kFilterA, 0}, {kFilterB, 0}, {kUni1Count, 1}, {kUni2Count, 1},
                                 {kSubShape, 0}, {kFilterEnv, 0}, {kPitchStart, 0}, {kLfoPitch, 0}, {kLfoFilter, 0}})
            c.set(id, value);
    for (int bank = -1; bank < 24; ++bank)
    {
        if (filterB && ! Panel::showsEither(bank))
            continue;
        c.show(bank);
        for (clap_id id = 1; id <= kSynthParamCount; ++id)
        {
            clap_param_info_t param{};
            check(c.ins.params()->get_info(c.p, id - 1, &param), "setting");
            const double old = c.ins.value(id);
            for (double value : {param.min_value, param.max_value})
            {
                c.set(id, value);
                const auto partial = c.pixels;
                c.render(true);
                if (partial != c.pixels)
                    std::fprintf(stderr, "page %d, %s\n", bank < 0 ? 0 : pages[bank], param.name);
                check(partial == c.pixels, "a changed setting repaints all that shows it");
            }
            c.set(id, old);
        }
    }
}

// The selector may turn the wave that a finger holds. The host sees one gesture after the other.
void checkHeldWave()
{
    Panel c;
    c.touch(SIXTEEN_TOUCH_DOWN, encoders[0], cellsY);
    c.touch(SIXTEEN_TOUCH_MOVE, encoders[0], cellsY - 30);
    check(c.ins.value(kOsc1) == 1, "a finger turns the wave");
    check(c.screen->selector_turn(c.p, 1) && c.ins.value(kOsc1) == 2, "and the selector turns it on");
    c.touch(SIXTEEN_TOUCH_MOVE, encoders[0], cellsY + 30);
    c.touch(SIXTEEN_TOUCH_UP, encoders[0], cellsY + 30);
    check(c.ins.value(kOsc1) == 2, "which lets go of the finger");
    std::vector<int> seen;
    const clap_output_events_t out{&seen, [](const clap_output_events_t* list, const clap_event_header_t* e) {
        static_cast<std::vector<int>*>(list->ctx)->push_back(e->type);
        return true;
    }};
    c.ins.params()->flush(c.p, nullptr, &out);
    const std::vector<int> once{CLAP_EVENT_PARAM_GESTURE_BEGIN, CLAP_EVENT_PARAM_VALUE, CLAP_EVENT_PARAM_GESTURE_END};
    std::vector<int> twice = once;
    twice.insert(twice.end(), once.begin(), once.end());
    check(seen == twice, "one gesture after the other");
}

// Exercise both host screen versions through the module, including host-visible edit gestures.
// The host keeps a finger on the canvas, so a drag that starts close to the edge has little way to go.
void checkEdges()
{
    auto slide = [](Panel& c, int x, int y, int toX, int toY) {
        c.touch(SIXTEEN_TOUCH_DOWN, x, y);
        for (int i = 1; i <= 12; ++i)
            c.touch(SIXTEEN_TOUCH_MOVE, x + (toX - x) * i / 12, y + (toY - y) * i / 12);
        c.touch(SIXTEEN_TOUCH_UP, toX, toY);
    };
    auto wave = [&](int x, int y, int toX, int toY) {
        Panel c;
        c.set(kOsc1, 1);
        slide(c, x, y, toX, toY);
        return c.ins.value(kOsc1);
    };
    for (int y : {262, 266, 272})
        check(wave(encoders[0], y, encoders[0], 284) == 0, "down to the edge is one wave back");
    for (int x : {22, 18, 12})
        check(wave(x, cellsY, 0, cellsY) == 0, "and so is the way to the side");
    check(wave(encoders[0], 262, encoders[0], 277) == 2, "a tap that slides is still one there");
    check(wave(encoders[0], 280, encoders[0], 284) == 2, "and at the edge itself");

    Panel c;
    c.set(kRoute8Source, 5);
    c.set(kRoute8Source + 1, 5);
    c.touch(SIXTEEN_TOUCH_DOWN, encoders[5], viewsY);
    c.touch(SIXTEEN_TOUCH_UP, encoders[5], viewsY);
    c.touch(SIXTEEN_TOUCH_DOWN, encoders[3], tabsY);
    c.touch(SIXTEEN_TOUCH_UP, encoders[3], tabsY);
    slide(c, encoders[3], rowY[3] + 7, encoders[3], 284);
    check(c.ins.value(kRoute8Source) == 4, "the source of the last route");
    slide(c, encoders[4], rowY[3] + 7, encoders[4], 284);
    check(c.ins.value(kRoute8Source + 1) == 4, "and its target, which opens no list");

    // A depth shows that it goes slowly, as every other setting does.
    c.touch(SIXTEEN_TOUCH_DOWN, encoders[5], rowY[2]);
    c.touch(SIXTEEN_TOUCH_MOVE, encoders[5] + 10, rowY[2]);
    c.render(false);
    const auto coarse = c.pixels;
    c.touch(SIXTEEN_TOUCH_MOVE, encoders[5] + 10, rowY[2] - 40);
    c.render(false);
    check(c.pixels != coarse, "a fine depth says so");
    c.touch(SIXTEEN_TOUCH_UP, encoders[5] + 10, rowY[2] - 40);
}

// A curve has room for 800 columns, whatever the canvas has. The tests with memory checks see any more.
void checkWide()
{
    for (int width : {960, 1610, 2400, 4800})
    {
        Panel c;
        c.reopen(width);
        for (double sweep : {.6, 0.}) // without one, its page shows what it would do
        {
            c.set(kFilterEnv, sweep);
            for (int bank = -1; bank < 24; ++bank)
            {
                c.show(bank);
                check(c.render(true) == 1 && c.dirty[0].width == uint32_t(width), "a wide canvas");
            }
        }
    }
}

// What the host changes while nobody looks, or before the plug-in runs, has to reach the panel too.
void checkUnseen()
{
    PanelHost h;
    Instance ins(&h.api);
    const clap_plugin_t* p = ins.p;
    const auto* screen = static_cast<const sixteen_plugin_screen_t*>(p->get_extension(p, SIXTEEN_EXT_SCREEN));
    const auto* remote =
        static_cast<const clap_plugin_remote_controls_t*>(p->get_extension(p, CLAP_EXT_REMOTE_CONTROLS));
    std::vector<uint32_t> pixels(780 * 285);
    sixteen_screen_surface_t surface{sizeof surface, SIXTEEN_SCREEN_VERSION, pixels.data(), 780, 285, 780, 0, 0};
    sixteen_screen_rect_t dirty[16]{};
    auto set = [&](clap_id id, double value) {
        const clap_output_events_t out{nullptr,
                                       [](const clap_output_events_t*, const clap_event_header_t*) { return true; }};
        Event e{0, id, value};
        Events events;
        events.queue.push_back(e.make(0));
        ins.params()->flush(p, &events.input, &out);
    };
    auto tap = [&](int x, int y) {
        screen->touch(p, SIXTEEN_TOUCH_DOWN, x, y);
        screen->touch(p, SIXTEEN_TOUCH_UP, x, y);
        screen->render(p, &surface, false, dirty, 16);
    };
    auto fourth = [&] {
        clap_remote_controls_page_t page{};
        check(remote->get(p, 0, &page), "the page of Play");
        return page.param_ids[3];
    };
    screen->on_open(p, 780, 285);
    screen->render(p, &surface, true, dirty, 16);

    const double mode = ins.value(kMode);
    tap(encoders[4] - 40, filterTabs);
    check(ins.value(kMode) != mode, "a mode from the panel");
    set(kLevel, -3);
    screen->render(p, &surface, false, dirty, 16);
    const int before = h.redraws;
    set(kMode, mode);
    check(ins.value(kMode) == mode && h.redraws > before, "the host's way back asks for a picture");

    set(kFilterB, 3);
    screen->render(p, &surface, false, dirty, 16);
    tap(tabB, filterTabs);
    check(fourth() == kBCutoff, "the encoders of filter B");
    screen->on_close(p);
    set(kFilterB, 0);
    const int changes = h.changes;
    screen->on_open(p, 780, 285);
    check(fourth() == kCutoff && h.changes > changes, "are gone with it when the panel opens");
    screen->on_close(p);
}

void checkScreen()
{
    PanelHost panelHost;
    Instance ins(&panelHost.api);
    auto* p = ins.p;
    auto* screen = static_cast<const sixteen_plugin_screen_t*>(p->get_extension(p, SIXTEEN_EXT_SCREEN));
    auto* legacy = static_cast<const sixteen_plugin_screen_v1_t*>(p->get_extension(p, SIXTEEN_EXT_SCREEN_V1));
    uint16_t w, h;
    check(screen && legacy && screen->preferred_size(p, &w, &h) && w == 780 && h == 285, "panel size");
    constexpr uint32_t guard = 0xdeadbeef;
    constexpr uint16_t stride = 787;
    std::vector<uint32_t> pixels(stride * (h + 1), guard);
    sixteen_screen_surface_t s{sizeof s, SIXTEEN_SCREEN_VERSION, pixels.data(), w, h, stride, 0, 0};
    sixteen_screen_rect_t dirty[16]{};
    // The host's encoder page may move while the screen is closed. Each open suggests the page shown, Play's included.
    auto open = [&](uint32_t page) {
        panelHost.page = 5;
        screen->on_open(p, s.width, s.height);
        check(panelHost.page == page, "opening the screen suggests its encoder page");
    };
    open(0);
    auto render = [&](bool full, uint32_t capacity = 16) { return screen->render(p, &s, full, dirty, capacity); };
    constexpr uint32_t some = ~0u; // the few cells that show the same setting
    auto verify = [&](uint32_t capacity, uint32_t expected) {
        auto prior = pixels;
        const uint32_t count = render(false, capacity);
        if (expected != some && count != expected)
            std::fprintf(stderr, "%u rectangles, not %u\n", count, expected);
        check(expected == some ? count > 0 && count <= 5 : count == expected, "dirty count");
        expected = count;
        for (int y = 0; y <= h; ++y)
            for (int x = 0; x < stride; ++x)
            {
                const int i = y * stride + x;
                if (y >= s.height || x >= s.width)
                    check(pixels[i] == guard, "panel padding");
                if (prior[i] == pixels[i])
                    continue;
                bool covered = false;
                for (uint32_t j = 0; j < expected; ++j)
                {
                    const auto& r = dirty[j];
                    covered |= x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
                }
                check(covered, "pixel outside dirty list");
            }
        auto result = pixels;
        std::fill(pixels.begin(), pixels.end(), guard);
        check(render(true) == 1 && result == pixels, "partial render matches fresh surface");
        check(render(false) == 0 && result == pixels, "idle render");
    };
    verify(16, 1);
    check(p->activate(p, 44100, 1, 64) && p->start_processing(p), "activate panel voice");
    Event note{0, 0, 60};
    Events notes;
    notes.queue.push_back(note.make(0));
    float left[64]{}, right[64]{};
    float* channels[]{left, right};
    clap_audio_buffer_t audio{};
    audio.channel_count = 2;
    audio.data32 = channels;
    clap_process_t block{};
    block.audio_outputs = &audio;
    block.audio_outputs_count = 1;
    block.frames_count = 64;
    block.in_events = &notes.input;
    check(p->process(p, &block) == CLAP_PROCESS_CONTINUE, "note lights the panel");
    check(render(false) == 1 && dirty[0].width <= 26 && dirty[0].height <= 36, "voice indicator only");
    p->reset(p);
    verify(16, 1);
    p->stop_processing(p);
    p->deactivate(p);
    check(screen->selector_push(p), "select oscillator 2");
    verify(1, 1); // two cells, but room for one rectangle
    check(screen->selector_turn(p, 1) && ins.value(kOsc2) == 1 && ins.value(kOsc1) == 0, "turn selected wave");
    verify(16, 1);
    auto down = [&](int x, int y) { check(screen->touch(p, SIXTEEN_TOUCH_DOWN, x, y), "panel touch"); };
    auto up = [&](int x, int y) { check(screen->touch(p, SIXTEEN_TOUCH_UP, x, y), "panel release"); };
    down(encoders[0], cellsY);
    up(encoders[0], cellsY);
    check(ins.value(kOsc1) == 1, "tap a wave");
    verify(16, 2); // it, and the one that is no longer selected
    Event pulse{0, kPulse, .8};
    Events events;
    events.queue.push_back(pulse.make(0));
    struct Gestures
    {
        int room = 10000, values = 0;
        double last[kSynthParamCount]{};
        int open[kSynthParamCount]{}, ended[kSynthParamCount]{};
        clap_output_events_t out{this, [](const clap_output_events_t* list, const clap_event_header_t* e) {
            auto& g = *static_cast<Gestures*>(list->ctx);
            if (! g.room)
                return false;
            --g.room;
            if (e->type == CLAP_EVENT_PARAM_VALUE)
            {
                auto* v = reinterpret_cast<const clap_event_param_value_t*>(e);
                check(v->param_id > 0 && v->param_id <= kSynthParamCount, "edit id");
                check(g.open[v->param_id - 1] == 1, "value outside touch gesture");
                ++g.values;
                g.last[v->param_id - 1] = v->value;
            }
            if (e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || e->type == CLAP_EVENT_PARAM_GESTURE_END)
            {
                const uint32_t i = reinterpret_cast<const clap_event_param_gesture_t*>(e)->param_id - 1;
                check(i < kSynthParamCount, "gesture id");
                if (e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN)
                    check(++g.open[i] == 1, "duplicate begin");
                else
                {
                    check(--g.open[i] == 0, "unmatched end");
                    ++g.ended[i];
                }
            }
            return true;
        }};
    } gestures;
    ins.params()->flush(p, &events.input, &gestures.out);
    verify(16, 2); // both squares
    down(640, 55);
    check(ins.value(kMode) == 3, "notch button");
    verify(16, 2);
    down(520, 138);
    verify(16, 2);
    up(520, 138);
    verify(16, 2); // let go
    down(520, 138);
    check(screen->touch(p, SIXTEEN_TOUCH_MOVE, -12, 390) && ins.value(kCutoff) == 0 &&
          ins.value(kResonance) == 0, "captured pad clamps beyond canvas");
    up(1000, -100);
    check(ins.value(kCutoff) == 1 && ins.value(kResonance) == 1, "pad endpoints");
    verify(16, 1);
    down(690, cellsY);
    check(ins.value(kLevel) == -12, "level down has no jump");
    up(730, cellsY);
    check(ins.value(kLevel) == 1.5, "level scrub");
    verify(16, 1);
    down(encoders[4], viewsY); // Env opens on the amp envelope
    check(panelHost.page == 2, "a view suggests its first page");
    panelHost.page = 5;
    down(encoders[4], viewsY);
    check(panelHost.page == 2, "and again when it is tapped again");
    verify(16, 1);
    Event halves[4]{{0, kAttack, .5}, {0, kDecay, .5}, {0, kSustain, .5}, {0, kRelease, .5}};
    events.queue.clear();
    for (auto& e : halves)
        events.queue.push_back(e.make(0));
    ins.params()->flush(p, &events.input, &gestures.out);
    verify(16, 2); // and the filter envelope, which follows this one
    for (int i = 0; i < 4; ++i)
    {
        // Anywhere over an encoder, up is more.
        down(encoders[i] + 40 - 20 * i, 120 + 40 * i);
        verify(16, 2);
        up(encoders[i] + 40 - 20 * i, 104 + 40 * i);
        // A sustain follows the finger over the height of the envelope, and a time has 160 pixels.
        check(std::abs(ins.value(kAttack + i) - (i == 2 ? .5 + 16. / 173 : .6)) < 1.e-6, "envelope drag");
        verify(16, 2);
    }
    const double sweep = ins.value(kFilterEnv);
    down(encoders[4], cellsY);
    up(encoders[4], cellsY - 16);
    verify(16, 1);
    check(std::abs(ins.value(kFilterEnv) - (sweep + .2)) < 1.e-6, "filter envelope drag");
    auto before = pixels;
    check(render(true, 0) == 0 && pixels == before, "defer paint without rectangle capacity");
    verify(16, 1);
    down(encoders[1], viewsY); // Play
    verify(16, 1);
    down(520, 140);
    screen->on_close(p);
    check(!screen->touch(p, SIXTEEN_TOUCH_MOVE, 10, 10), "close cancels drag");
    for (auto size : {std::pair{710, 250}, {380, 190}, {128, 84}, {32, 32}})
    {
        s.width = size.first;
        s.height = size.second;
        std::fill(pixels.begin(), pixels.end(), guard);
        open(0);
        verify(16, 1);
        if (s.width == 710)
        {
            // The columns narrow with the canvas.
            down(417, viewsY); // Filter
            verify(16, 1);
            down(168, tabsY); // Filter B
            verify(16, 1);
            check(panelHost.page == 15, "a page of a narrower canvas");
            down(542, viewsY); // Env
            verify(16, 1);
            down(168, viewsY); // Play
            verify(16, 1);
        }
        down(s.width == 710 ? 480 : s.width - 20, s.height / 2);
        verify(16, s.width == 710 ? 2 : 1); // the pad, and the bar over it
    }
    screen->on_close(p);
    ins.params()->flush(p, nullptr, &gestures.out);
    for (int n : gestures.open)
        check(n == 0, "gesture left open on close or resize");
    check(gestures.ended[synthIndex(kCutoff)] == 7 && gestures.ended[synthIndex(kResonance)] == 7,
          "matched gestures for both pad axes");
    panelHost.page = 5;
    legacy->on_open(p);
    check(panelHost.page == 0, "a version 1 screen suggests its encoder page");
    sixteen_screen_surface_v1_t surface{pixels.data(), w, h, stride, 0};
    check(legacy->render(p, &surface, true) && !legacy->render(p, &surface, false) &&
          legacy->selector_push(p) && legacy->render(p, &surface, false), "legacy panel");
    legacy->on_close(p);

    s.width = w;
    s.height = h;
    open(0);
    verify(16, 1);
    auto move = [&](int x, int y) { check(screen->touch(p, SIXTEEN_TOUCH_MOVE, x, y), "move control"); };
    const int dirtyBefore = panelHost.dirties;
    const double originalMix = ins.value(kMix1);
    down(76, 112);
    move(78, 109);
    screen->on_close(p);
    check(ins.value(kOsc1) == 1 && panelHost.dirties == dirtyBefore, "interrupted tap has no side effects");
    open(0);
    down(76, 112);
    up(76, 139); // a step takes 24 pixels, and down is less
    check(ins.value(kOsc1) == 0, "a choice follows a drag");
    down(76, 112);
    up(76, 85);
    check(ins.value(kOsc1) == 1, "a choice follows a drag back");
    down(encoders[2], viewsY); // Osc 1
    down(encoders[3], 110);
    move(encoders[3] - 32, 112);
    render(false);
    move(encoders[3] - 32, 160);
    verify(16, 1); // says that it is fine now
    up(encoders[3] - 16, 160);
    check(std::abs(ins.value(kMix1) - (originalMix - .2 + .0125)) < 1.e-6, "axis lock and fine mix drag");
    check(panelHost.dirties > dirtyBefore, "screen edit marks state dirty");
    State saved;
    saved.save(p);
    Instance recalled;
    saved.load(recalled.p);
    check(recalled.value(kMix1) == ins.value(kMix1), "touch edit survives project recall");

    down(encoders[1], viewsY);
    down(520, 150);
    up(775, 60);
    down(encoders[3], viewsY);
    down(encoders[3], tabsY); // Dynamics has the cutoff alone
    down(encoders[2], cellsY);
    move(encoders[2] + 27, cellsY); // already at maximum
    up(encoders[2] + 11, cellsY);
    check(std::abs(ins.value(kCutoff) - .9) < 1.e-6 && ins.value(kResonance) == 1,
          "single-axis cutoff reverses from the limit without dead travel");
    down(encoders[1], viewsY);
    ins.params()->flush(p, nullptr, &gestures.out);

    // Delay a flush longer than the reporting queue. The final values and both ENDs still arrive.
    const int priorEnds[] = {gestures.ended[synthIndex(kCutoff)], gestures.ended[synthIndex(kResonance)]};
    down(520, 150);
    for (int i = 0; i < 350; ++i)
        move(410 + i % 220, 110 + i % 96);
    up(640, 126);
    gestures.room = 256;
    ins.params()->flush(p, nullptr, &gestures.out);
    check(gestures.room == 250, "one begin, final value and end per axis");
    for (auto id : {kCutoff, kResonance})
        check(gestures.ended[synthIndex(id)] == priorEnds[id == kResonance] + 1 &&
              gestures.last[synthIndex(id)] == ins.value(id), "delayed XY flush");

    // Refuse every event boundary in turn, including the middle of a tap.
    const int previous = gestures.values;
    down(510, 150);
    up(582, 178);
    down(encoders[0], cellsY);
    up(encoders[0], cellsY);
    const int flushes = panelHost.flushes;
    for (int i = 0; i < 9; ++i)
    {
        gestures.room = 1;
        ins.params()->flush(p, nullptr, &gestures.out);
        check(! gestures.room, "partial flush resumed");
        if (i < 8)
            p->on_main_thread(p);
    }
    check(panelHost.callbacks == 8 && panelHost.flushes == flushes + 8, "retry from main thread after rejection");
    check(gestures.values == previous + 3, "no repeated values after a refused event");
    for (auto id : {kCutoff, kResonance, kOsc1})
        check(! gestures.open[synthIndex(id)] && gestures.last[synthIndex(id)] == ins.value(id), "flush retry");

    saved.save(p);
    const double savedCutoff = ins.value(kCutoff);
    const int beforeRestore = gestures.values;
    for (int room : {0, 1})
    {
        down(520, 150);
        if (! room)
            up(640, 126);
        gestures.room = room;
        ins.params()->flush(p, nullptr, &gestures.out);
        saved.load(p);
        gestures.room = 10000;
        ins.params()->flush(p, nullptr, &gestures.out);
        check(gestures.values == beforeRestore && ins.value(kCutoff) == savedCutoff, "ignore superseded touches");
        check(! screen->touch(p, SIXTEEN_TOUCH_UP, 636, 142), "restore cancels capture");
        for (int n : gestures.open)
            check(! n, "restore closes reported gestures");
    }

    auto* remote = static_cast<const clap_plugin_remote_controls_t*>(p->get_extension(p, CLAP_EXT_REMOTE_CONTROLS));
    check(remote && remote->count(p) == kSynthBanks, "encoder banks");
    bool visited[kSynthParamCount]{};
    for (uint32_t bank = 0; bank < remote->count(p); ++bank)
    {
        clap_remote_controls_page_t mapping{};
        check(remote->get(p, pages[bank], &mapping), "remote page");
        if (bank % 6 == 0)
        {
            down(encoders[2 + bank / 6], viewsY);
            check(panelHost.page == mapping.page_id, "a view opens on its first page");
        }
        down(encoders[bank % 6], tabsY);
        check(panelHost.page == mapping.page_id, "touch suggests matching bank");
        // A page has cells of its own. The routes stay, and light the two of the page.
        const bool routes = pages[bank] >= 20;
        verify(16, pages[bank] > 20 ? 5 : 1);
        for (uint32_t k = 0; k < 6; ++k)
        {
            const clap_id id = mapping.param_ids[k];
            clap_param_info_t param{};
            check(id > 0 && id <= kSynthParamCount && ins.params()->get_info(p, id - 1, &param), "column id");
            double all[kSynthParamCount];
            for (uint32_t i = 0; i < kSynthParamCount; ++i)
                all[i] = ins.value(i + 1);
            const double old = ins.value(id);
            const int x = encoders[k], y = routes ? rowY[pages[bank] - 20] : cellsY + 5 * k;
            down(x, y);
            up(x + (old == param.max_value ? -32 : 32), y);
            check(ins.value(id) != old, "a finger over an encoder turns it");
            for (uint32_t i = 0; i < kSynthParamCount; ++i)
            {
                const clap_id other = i + 1;
                const bool pad = sharePad(id, other) && ((k > 0 && mapping.param_ids[k - 1] == other) ||
                                                         (k < 5 && mapping.param_ids[k + 1] == other));
                check(other == id || pad || all[i] == ins.value(other), "and no other");
            }
            visited[id - 1] = true;
            ins.params()->flush(p, nullptr, &gestures.out);
            verify(16, some);
        }
    }
    for (bool touched : visited)
        check(touched, "every parameter has a touch control");
    screen->on_close(p);
    open(18); // the page comes back with the track
    check(screen->selector_turn(p, -5) && panelHost.page == 20, "multiple backward detents");
    check(screen->selector_turn(p, 24) && panelHost.page == 20, "multiple forward detents wrap");
    auto page = [&](int view, int tab) {
        down(encoders[1 + view], viewsY);
        down(encoders[tab], tabsY);
        check(render(true) == 1, "open a page");
    };
    auto apply = [&](clap_id id, double value) {
        Event e{0, id, value};
        events.queue = {e.make(0)};
        ins.params()->flush(p, &events.input, &gestures.out);
    };
    page(2, 1); // Filter B
    apply(kFilterB, 6);
    verify(16, some);
    const double aCutoff = ins.value(kCutoff), aResonance = ins.value(kResonance);
    down(390, 180);
    verify(16, some);
    up(900, 60);
    check(ins.value(kBCutoff) == 1 && ins.value(kBRes) == 1 && ins.value(kCutoff) == aCutoff &&
          ins.value(kResonance) == aResonance, "the pad edits the filter of its page");
    verify(16, some);
    apply(kFilterEnv, 0);
    verify(16, 0); // not on this page
    page(3, 2); // Env 2
    for (int i = 0; i < 6; ++i)
        apply(kEnv2Delay + i, .5);
    verify(16, 1);
    for (int i = 0; i < 6; ++i)
    {
        down(encoders[i], cellsY);
        verify(16, 1);
        up(encoders[i], cellsY - 16);
        check(std::abs(ins.value(kEnv2Delay + i) - (i == 4 ? .5 + 16. / 173 : .6)) < 1.e-6, "a stage over every encoder");
        verify(16, 1);
    }
    page(3, 1); // a linked filter envelope follows the amp envelope
    apply(kFilterDecay, 0);
    apply(kAttack, .2);
    render(false);
    apply(kAttack, .8);
    verify(16, 1);
    page(4, 0);
    const double depth = ins.value(kRoute6Depth);
    down(encoders[5], rowY[2]);
    check(panelHost.page == 22, "the encoders come to a route under a finger");
    verify(16, 5);
    up(encoders[5] + 11, rowY[2]);
    check(std::abs(ins.value(kRoute6Depth) - (depth + .25)) < 1.e-6, "drag a route's depth");
    verify(16, some);
    const double source = ins.value(kRoute8Source);
    down(encoders[3], rowY[3]);
    up(encoders[3], rowY[3]);
    check(panelHost.page == 23 && ins.value(kRoute8Source) == source, "a tap brings the encoders and no more");
    down(encoders[3], rowY[3]);
    up(encoders[3], rowY[3]);
    check(ins.value(kRoute8Source) != source, "the next one takes another source");
    apply(kRoute8Source, source);
    down(encoders[4], rowY[2]);
    screen->on_close(p);
    open(22);
    verify(16, 1);
    check(screen->selector_turn(p, -2) && panelHost.page == 20, "back to the first routes");
    verify(16, 5);
    ins.params()->flush(p, nullptr, &gestures.out);
    const auto cutoff = ins.value(kCutoff);
    const auto width = ins.value(kUni2Width);
    for (int route = 0; route < 8; ++route)
    {
        // A target is a button on every page of the routes.
        const int x = encoders[1 + route % 2 * 3], y = rowY[route / 2];
        const auto dest = kRoute1Dest + 3 * route;
        const double was = ins.value(dest);
        down(x, y);
        up(x + 3 * route, y); // a finger slides
        check(panelHost.page == 0 && ins.value(dest) == was, "pick opens Sound");
        verify(16, 1);
        down(encoders[0], cellsY); // wave type is not a route target
        check(panelHost.page == 0, "unsupported control leaves picker active");
        if (route % 2)
        {
            down(encoders[2], viewsY);
            down(encoders[3], tabsY + 6);
            up(encoders[3] + 2, tabsY + 22);
            check(ins.value(dest) == was, "a tap on a page may slide into its cells");
            down(encoders[3], tabsY);
            move(encoders[3] + 2, cellsY);
            up(encoders[3] + 2, cellsY);
            check(ins.value(dest) == dstWidth2 && ins.value(kUni2Width) == width, "slide to width target");
        }
        else
        {
            down(encoders[3], cellsY);
            check(ins.value(dest) == dstCut && ins.value(kCutoff) == cutoff, "tap cutoff without editing it");
        }
        check(panelHost.page == 20u + route / 2, "return to matching route");
        verify(16, 1);
        ins.params()->flush(p, nullptr, &gestures.out);
    }
    down(encoders[1], rowY[3]);
    up(encoders[1], rowY[3]);
    check(panelHost.page == 0, "pick again");
    verify(16, 1);
    auto bright = [&](int view) { return (pixels[(viewsY - 12) * stride + encoders[1 + view]] >> 8 & 255) > 128; };
    check(bright(0) && ! bright(2) && ! bright(4), "the row of the views says that a target is wanted");
    down(encoders[0], viewsY);
    check(panelHost.page == 23 && ins.value(kRoute7Dest) == dstCut, "cancel preserves route");
    verify(16, 1);
    check(! bright(0) && bright(4), "and then no more");
    down(encoders[1], rowY[3]);
    up(encoders[1], rowY[3]);
    check(screen->selector_push(p) && panelHost.page == 0, "the selector goes to Play");
    verify(16, 1);
    check(bright(0) && ! bright(4), "Play itself");
    down(encoders[3], cellsY);
    up(encoders[3], cellsY);
    check(ins.value(kRoute7Dest) == dstCut && ins.value(kCutoff) != cutoff, "and ends the picking");
    apply(kCutoff, cutoff);
    down(encoders[5], viewsY);
    check(panelHost.page == 23, "a page on the way to a target does not count as the last one");
    verify(16, 1);
    down(encoders[1], rowY[3]);
    up(encoders[1], rowY[3]);
    verify(16, 1);
    down(encoders[1], viewsY); // says what to do, where Play was
    verify(16, 0);
    down(encoders[0], viewsY);
    check(panelHost.page == 23 && ins.value(kRoute7Dest) == dstCut, "the words are not a target");
    down(encoders[1], viewsY);
    verify(16, 1);
    down(encoders[3], cellsY);
    up(encoders[3], cellsY);
    check(ins.value(kRoute7Dest) == dstCut && panelHost.page == 0 && ins.value(kCutoff) != cutoff, "and Play turns the cutoff again");
    down(encoders[5], viewsY);
    check(panelHost.page == 23, "a view comes back on its last page");
    check(screen->selector_turn(p, -3) && panelHost.page == 20, "back to matrix start");
    check(screen->selector_turn(p, INT32_MIN) && panelHost.page == 1, "large backward turn");
    check(screen->selector_turn(p, -5) && panelHost.page == 8, "return to tune");
    verify(16, 1);
    const int redraws = panelHost.redraws;
    Event interval{0, kOsc2Interval, -11};
    events.queue = {interval.make(0)};
    ins.params()->flush(p, &events.input, &gestures.out);
    check(panelHost.redraws > redraws, "automation on next-note controls requests a panel update");
    verify(16, 1);
    down(encoders[0], cellsY);
    move(encoders[0] - 10, cellsY);
    check(screen->selector_turn(p, 30) && panelHost.page == 0, "bank wrap ends captured drag");
    check(!screen->touch(p, SIXTEEN_TOUCH_UP, 38, cellsY), "no edit after bank switch");
    verify(1, 1);
    down(encoders[0], cellsY);
    const double wave = ins.value(kOsc1);
    up(encoders[0] + 1, cellsY);
    check(ins.value(kOsc1) == (int(wave) + 1) % 3, "tap a stepped choice");
    check(screen->selector_push(p) && panelHost.page == 0, "back to Play");
    verify(16, 1);
    screen->selector_turn(p, INT32_MIN);
    check(ins.value(kOsc1) == 0 && screen->selector_turn(p, 2) && ins.value(kOsc1) == 2, "two waveform steps");
    check(! screen->selector_turn(p, INT32_MAX) && ins.value(kOsc1) == 2, "waveform clamp");
    // A stalled host can also miss more independent button presses than fit.
    // A final rescan reconciles its cache only after the older gestures drain.
    for (int i = 0; i < 101; ++i)
        check(screen->selector_turn(p, i % 2 ? 1 : -1), "backlogged selector step");
    p->on_main_thread(p);
    check(! panelHost.rescans, "do not rescan ahead of queued changes");
    screen->on_close(p);
    ins.params()->flush(p, nullptr, &gestures.out);
    p->on_main_thread(p);
    check(panelHost.rescans == 1, "rescan after a backlog of taps");
    for (int n : gestures.open)
        check(n == 0, "panel gestures balance");

    // At full morph, Play edits the audible target instead of the hidden base.
    open(0);
    Event fm{0, kOsc1Warp, kWarpFm}, morph{0, kOsc2Morph, 1}, target{0, kOsc2Shape, 0};
    events.queue = {fm.make(0), morph.make(0), target.make(0)};
    ins.params()->flush(p, &events.input, &gestures.out);
    verify(16, 1);
    const auto base = ins.value(kOsc2);
    down(encoders[1], cellsY);
    up(encoders[1], cellsY);
    check(ins.value(kOsc2Shape) == 1. / 3. && ins.value(kOsc2) == base, "Play cycles the full-morph target");
    verify(16, 2);
    check(screen->selector_turn(p, 2) && ins.value(kOsc2Shape) == 1 && ins.value(kOsc2) == base,
          "selector skips two target anchors");
    verify(16, 2);
    // With a filter engine on, the mode buttons give way to tabs of the two filters. The page stays, and its encoders
    // turn the filter in the window.
    Event ladder{0, kFilterA, 3};
    events.queue = {ladder.make(0)};
    ins.params()->flush(p, &events.input, &gestures.out);
    verify(16, 2);
    auto turns = [&](uint32_t bank, int k) {
        clap_remote_controls_page_t mapping{};
        check(remote->get(p, bank, &mapping), "page of a filter");
        return mapping.param_ids[k];
    };
    auto shows = [&](clap_id cutoff, clap_id resonance) {
        return turns(0, 3) == cutoff && turns(0, 4) == resonance && turns(4, 2) == cutoff && turns(4, 3) == resonance &&
               turns(7, 2) == cutoff && turns(7, 3) == resonance && turns(5, 2) == kCutoff && turns(14, 2) == kCutoff &&
               turns(14, 3) == kResonance && turns(15, 2) == kBCutoff && turns(15, 3) == kBRes;
    };
    apply(kBCutoff, .3);
    apply(kBRes, .3);
    render(false);
    int changes = panelHost.changes;
    const double kept[] = {ins.value(kCutoff), ins.value(kResonance)};
    check(shows(kCutoff, kResonance), "filter A at first");
    panelHost.page = 5;
    down(430, filterTabs);
    check(panelHost.changes == changes && panelHost.page == 0, "its tab brings the encoders and no more");
    verify(16, 0);
    panelHost.page = 5;
    down(tabB, filterTabs);
    check(panelHost.page == 0 && panelHost.changes == ++changes && shows(kBCutoff, kBRes), "filter B without leaving Play");
    verify(16, 2);
    down(520, 138);
    verify(16, 2);
    up(900, 60);
    check(ins.value(kBCutoff) == 1 && ins.value(kBRes) == 1 && ins.value(kCutoff) == kept[0] && ins.value(kResonance) == kept[1],
          "the pad on Play edits filter B");
    verify(16, 2);
    apply(kCutoff, .2);
    verify(16, 0); // not in the window
    down(encoders[4], viewsY); // Env
    down(encoders[1], tabsY);  // Filter env shows the same one
    verify(16, 1);
    down(encoders[2], cellsY);
    check(ins.value(kBCutoff) < 1 && ins.value(kCutoff) == .2, "and so does the one on another page");
    down(330, 88); // the tab of filter A, while the finger is down
    check(panelHost.page == 7 && panelHost.changes == ++changes && shows(kCutoff, kResonance), "back to filter A");
    verify(16, 2);
    down(encoders[2], cellsY);
    check(ins.value(kCutoff) != .2, "its pad edits filter A");
    up(encoders[2], cellsY);
    // The tabs of the filters' own pages lead from one to the other.
    page(2, 0);
    down(460, 88);
    check(panelHost.page == 15 && panelHost.changes == changes, "from filter A's page to filter B's");
    verify(16, 1);
    down(330, 88);
    check(panelHost.page == 14 && panelHost.changes == changes && shows(kCutoff, kResonance), "and back");
    down(encoders[1], viewsY);
    down(tabB, filterTabs);
    check(shows(kBCutoff, kBRes) && panelHost.changes == ++changes, "filter B again");
    down(520, 138);
    apply(kFilterA, 0);
    render(false);
    check(shows(kBCutoff, kBRes), "it stays while it has a type");
    panelHost.page = 5;
    apply(kFilterB, 0); // the classic filter alone
    render(false);
    check(shows(kCutoff, kResonance) && panelHost.changes == ++changes, "the window goes back to the only filter");
    check(panelHost.page == 5, "and leaves the host on its page");
    check(! screen->touch(p, SIXTEEN_TOUCH_UP, 520, 138), "and lets go of the finger");
    render(false);
    verify(16, 0);
    apply(kFilterB, 6);
    render(false);
    down(tabB, filterTabs);
    check(shows(kBCutoff, kBRes) && panelHost.changes == ++changes, "filter B once more");
    screen->on_close(p);
    check(shows(kBCutoff, kBRes), "a closed screen keeps it");
    open(0);
    check(shows(kBCutoff, kBRes) && panelHost.changes == changes, "and opens with it");
    screen->on_close(p);
    panelHost.page = 5;
    ins.preset("square-bass"); // the classic filter alone
    check(shows(kCutoff, kResonance) && panelHost.changes == ++changes && panelHost.page == 5,
          "the encoders of a closed screen turn the filter that sounds");
    open(0);
    render(false);
    check(shows(kCutoff, kResonance) && panelHost.changes == changes, "and so does its window");
    apply(kFilterB, 6);
    render(false);
    down(tabB, filterTabs);
    check(shows(kBCutoff, kBRes) && panelHost.changes == ++changes, "filter B before the panel shrinks");
    screen->on_close(p);
    panelHost.page = 5;
    screen->on_open(p, 380, 190);
    check(panelHost.page == 0 && shows(kCutoff, kResonance) && panelHost.changes == ++changes, "a small one has no tabs");
    screen->on_close(p);
    ins.params()->flush(p, nullptr, &gestures.out);
    for (int n : gestures.open)
        check(n == 0, "gestures of the pads balance");

    // A silent callback must stay awake to finish a rejected edit, even
    // after the audio thread has picked up the new parameter value.
    Instance retry;
    const auto* quiet = retry.p;
    auto* panel = static_cast<const sixteen_plugin_screen_t*>(quiet->get_extension(quiet, SIXTEEN_EXT_SCREEN));
    check(panel && quiet->activate(quiet, 44100, 1, 64) && quiet->start_processing(quiet), "activate quiet panel");
    panel->on_open(quiet, w, h);
    Gestures pending;
    block.in_events = nullptr;
    block.out_events = &pending.out;
    check(quiet->process(quiet, &block) == CLAP_PROCESS_SLEEP, "idle before edit");
    check(panel->selector_turn(quiet, 1), "queue waveform edit");
    pending.room = 1;
    check(quiet->process(quiet, &block) == CLAP_PROCESS_CONTINUE && pending.open[synthIndex(kOsc1)] == 1,
          "retry after gesture begin");
    pending.room = 2;
    check(quiet->process(quiet, &block) == CLAP_PROCESS_SLEEP && pending.values == 1 &&
              pending.last[synthIndex(kOsc1)] == retry.value(kOsc1) && pending.ended[synthIndex(kOsc1)] == 1,
          "deliver value and end before sleep");
    // After BEGIN is delivered a host edit can supersede the touch before
    // VALUE fits. The retry still owes the matching END.
    check(panel->selector_turn(quiet, 1), "second waveform edit");
    pending.room = 1;
    Event newer{0, kOsc1, 0};
    events.queue = {newer.make(0)};
    retry.params()->flush(quiet, &events.input, &pending.out);
    pending.room = 8;
    retry.params()->flush(quiet, nullptr, &pending.out);
    check(retry.value(kOsc1) == 0 && pending.values == 1 && pending.ended[0] == 2, "superseded flush value");
    panel->on_close(quiet);
    quiet->stop_processing(quiet);
    quiet->deactivate(quiet);
}

struct Render
{
    std::vector<float> audio, right;
    std::vector<uint32_t> ends;
    std::vector<int32_t> endedIds;
    uint32_t at = 0;
    uint32_t hash() const
    {
        uint32_t h = 2166136261u;
        for (float x : audio)
        {
            uint32_t bits;
            std::memcpy(&bits, &x, 4);
            h = (h ^ bits) * 16777619u;
        }
        return h;
    }
};

Render play(const char* key, uint32_t block, bool repeated = false, bool livePreset = false, double rate = 44100,
            std::vector<Event> edits = {}, bool mono = false, bool wide = false)
{
    Instance instance;
    const auto* p = instance.p;
    instance.preset(key);
    check(p->activate(p, rate, 1, 64) && p->start_processing(p), "activate");
    std::vector<Event> changes{
        {0, 0, 48}, {1024, kResonance, .85}, {1811, kCutoff, .81}, {2103, kDetune, 4.1},
        {2597, 300, 2.}, {2673, 301, .37}, {2767, kLevel, -6.5}, {3331, kDriveCurve, 1},
        {3397, kDrive, .72}, {3577, kPulse, .18}, {3761, kMix2, .52}, {3888, 0, 61},
        {4371, 0, -61}, {4893, kDriveCurve, 0}, {4912, kDriveCurve, 1}, {5048, kDriveCurve, 0},
        {5624, kLfoSync, 1}, {5624, kLfoFilter, .45}, {6271, kMode, 1}, {6913, 0, -48},
        {7003, kRelease, 0}, {8121, 0, 52}, {8701, kNoise, .2}, {8799, 0, -52}};
    if (instance.value(kVelocityFilter) > 0)
    {
        changes.insert(changes.end(), {{297, kInputTrim, -10}, {451, kVelocityFilter, 4}, {552, kInputTrim, 0},
                                       {3400, kInputTrim, -3}, {3724, kVelocityFilter, 0}, {4141, kVelocityFilter, 3},
                                       {7050, kInputTrim, -5}, {8850, kInputTrim, -2}});
    }
    changes.insert(changes.end(), edits.begin(), edits.end());
    if (repeated)
    {
        for (uint32_t i = 1025; i < 1685; i += 3)
            changes.push_back({i, kResonance, .85});
    }
    std::stable_sort(changes.begin(), changes.end(), [](auto& a, auto& b) { return a.at < b.at; });
    Render r;
    clap_output_events_t output{&r, [](const clap_output_events_t* o, const clap_event_header_t* e) {
        auto& render = *static_cast<Render*>(o->ctx);
        if (e->type == CLAP_EVENT_NOTE_END)
        {
            render.ends.push_back(render.at + e->time);
            render.endedIds.push_back(reinterpret_cast<const clap_event_note_t*>(e)->note_id);
        }
        return true;
    }};
    // A host can supply only float alignment. Guard both sides of every span.
    alignas(32) float l[66], rbuf[68];
    float* left = l + 1;
    float* right = rbuf + 3;
    float* data[] = {left, right};
    clap_audio_buffer_t buffer{};
    buffer.data32 = data;
    buffer.channel_count = mono ? 1 : 2;
    clap_event_transport_t tempo{};
    tempo.flags = CLAP_TRANSPORT_HAS_TEMPO;
    clap_process_t req{};
    req.audio_outputs_count = 1;
    req.audio_outputs = &buffer;
    req.out_events = &output;
    req.transport = &tempo;
    Events events;
    req.in_events = &events.input;
    size_t index = 0;
    while (r.at < 9600)
    {
        if (r.at == 6144 && livePreset)
            instance.preset("smooth-lead");
        tempo.tempo = r.at < 6144 ? 120 : 85;
        req.steady_time = r.at;
        req.frames_count = std::min(block, (r.at < 6144 ? 6144u : 9600u) - r.at);
        events.queue.clear();
        while (index < changes.size() && changes[index].at < r.at + req.frames_count)
            events.queue.push_back(changes[index++].make(r.at));
        const auto n = req.frames_count;
        left[-1] = right[-1] = left[n] = right[n] = 123.f;
        std::fill_n(left, n, 7.f);
        std::fill_n(right, n, -7.f);
        check(p->process(p, &req) != CLAP_PROCESS_ERROR, "process");
        check(left[-1] == 123.f && right[-1] == 123.f && left[n] == 123.f && right[n] == 123.f, "buffer bounds");
        if (mono)
            check(std::all_of(right, right + n, [](float x) { return x == -7.f; }), "mono write bounds");
        else if (!wide)
            check(std::memcmp(left, right, n * sizeof(float)) == 0, "centered stereo");
        for (uint32_t i = 0; i < req.frames_count; ++i)
        {
            check(std::isfinite(left[i]), "finite output");
            if (!mono)
            {
                check(std::isfinite(right[i]) && std::abs(right[i]) <= 1.167f, "right channel bounded");
                r.right.push_back(right[i]);
            }
            r.audio.push_back(left[i]);
        }
        r.at += req.frames_count;
    }
    p->stop_processing(p);
    p->deactivate(p);
    return r;
}

// Discover through the same entry point as a host, then switch between
// banks on a single instance. A fresh instance must get the same patch.
void checkFactory(const clap_plugin_entry_t* entry)
{
    const auto* discovery = static_cast<const clap_preset_discovery_factory_t*>(
        entry->get_factory(CLAP_PRESET_DISCOVERY_FACTORY_ID));
    check(discovery && discovery->count(discovery) == 1, "preset discovery");
    using Indexer = clap_preset_discovery_indexer_t;
    using Receiver = clap_preset_discovery_metadata_receiver_t;
    struct Record { std::string name, key, pack, description; };
    std::vector<std::string> packs;
    std::vector<Record> records;
    Indexer indexer{};
    indexer.clap_version = CLAP_VERSION;
    indexer.indexer_data = &packs;
    indexer.declare_location = [](const Indexer*, const clap_preset_discovery_location_t* l) {
        return l->kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN && !l->location;
    };
    indexer.declare_soundpack = [](const Indexer* i, const clap_preset_discovery_soundpack_t* pack) {
        static_cast<decltype(packs)*>(i->indexer_data)->emplace_back(pack->id);
        return true;
    };
    const auto* d = discovery->get_descriptor(discovery, 0);
    const auto* provider = discovery->create(discovery, &indexer, d->id);
    check(provider && provider->init(provider) && packs.size() == 2 && packs[0] != packs[1], "sound packs");
    Receiver receiver{};
    receiver.receiver_data = &records;
    receiver.begin_preset = [](const Receiver* r, const char* name, const char* key) {
        check(name && *name && key && *key, "named factory preset");
        static_cast<decltype(records)*>(r->receiver_data)->push_back({name, key, {}, {}});
        return true;
    };
    receiver.add_plugin_id = [](const Receiver*, const clap_universal_plugin_id_t* id) {
        check(!std::strcmp(id->id, "com.hdslave.kerf"), "factory plugin id");
    };
    receiver.set_flags = [](const Receiver*, uint32_t flags) {
        check(flags & CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "factory flags");
    };
    receiver.set_soundpack_id = [](const Receiver* r, const char* id) {
        static_cast<decltype(records)*>(r->receiver_data)->back().pack = id;
    };
    receiver.set_description = [](const Receiver* r, const char* text) {
        static_cast<decltype(records)*>(r->receiver_data)->back().description = text;
    };
    check(provider->get_metadata(provider, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, &receiver) &&
          records.size() == 50, "full factory catalog");
    provider->destroy(provider);

    Instance live;
    live.preset("prism-night");
    std::vector<std::vector<uint8_t>> states;
    for (std::size_t i = 0; i < records.size(); ++i)
    {
        const auto& record = records[i];
        for (std::size_t j = 0; j < i; ++j)
            check(record.key != records[j].key && record.name != records[j].name, "unique preset identity");
        const auto* key = record.key.c_str();
        live.preset(key);
        Instance fresh;
        fresh.preset(key);
        State state, reference;
        state.save(live.p);
        reference.save(fresh.p);
        check(state.bytes == reference.bytes, "preset leaked prior parameters");
        check(std::find(states.begin(), states.end(), state.bytes) == states.end(), "duplicate factory sounds");
        states.push_back(state.bytes);
        if (i < 19)
        {
            check(record.pack.empty() && live.value(kUni1Count) == 1 && live.value(kFilterB) == 0 &&
                  live.value(kRoute1Source) == srcOff && live.value(kRoute8Depth) == 0, "original preset reset");
            continue;
        }
        const bool prism = i < 31;
        check(record.pack == packs[prism ? 0 : 1] && !record.description.empty(), "factory bank metadata");
        if (prism)
            check(live.value(kRoute1Source) == srcMacro1 && live.value(kRoute1Dest) == dstCut &&
                  live.value(kRoute2Source) == srcMacro2 && live.value(kRoute2Dest) == dstWidth1, "Prism macros");
        else
            check(record.key == "plus-" + records[i - 31].key, "Plus companion");
        check((live.value(kUni1Count) > 1 || live.value(kUni2Count) > 1) &&
              (live.value(kFilterA) || live.value(kFilterB)) && live.value(kRoute2Depth), "stereo patch features");
        live.preset("square-bass");
        state.load(live.p);
        reference.save(live.p);
        check(state.bytes == reference.bytes, "stereo state recall");
        const auto a = play(key, 64, false, false, 44100, {}, false, true);
        const auto b = play(key, 37, false, false, 44100, {}, false, true);
        check(a.audio != a.right && a.audio == b.audio && a.right == b.right && a.ends == b.ends, key);
    }
    auto* load = static_cast<const clap_plugin_preset_load_t*>(live.p->get_extension(live.p, CLAP_EXT_PRESET_LOAD));
    check(!load->from_location(live.p, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "prism-missing"), "bad key");
    State held;
    held.save(live.p);
    check(held.bytes == states.back(), "failed recall left patch intact");
}

// The fast parameter lookup must ignore unknown ids, including the wrapped
// bounds of the unsigned id space. Level edits between tuning ticks must
// leave the oscillator clock and note-end events independent of block size.
void checkControlSpans()
{
    const std::vector<Event> level{{181, kLevel, -3}, {383, kLevel, -21}, {390, kLevel, -8},
                                   {912, kLevel, -11}, {913, kLevel, -10}, {1769, kLevel, -17}};
    for (auto key : {"square-bass", "velvet-major"})
    {
        const auto reference = play(key, 64, false, false, 44100, level);
        auto edits = level;
        edits.insert(edits.end(), {{11, kSynthParamCount + 1, .2}, {383, CLAP_INVALID_ID, .8},
                                  {912, 0x80000000u, .4}});
        for (uint32_t n : {1, 2, 3, 4, 7, 15, 37, 64})
        {
            const auto split = play(key, n, false, false, 44100, edits);
            check(split.ends == reference.ends && split.endedIds == reference.endedIds &&
                      !std::memcmp(split.audio.data(), reference.audio.data(), reference.audio.size() * sizeof(float)),
                  "level automation and unknown ids");
        }
    }

    Instance instance;
    const auto* p = instance.p;
    check(p->activate(p, 44100, 1, 64) && p->start_processing(p), "activate silent voice");
    Events events;
    Event levelEdit{0, kLevel, -7};
    events.queue.push_back(levelEdit.make(0));
    alignas(32) float storage[66];
    float* channels[] = {storage + 1};
    clap_audio_buffer_t buffer{};
    buffer.channel_count = 1;
    buffer.data32 = channels;
    clap_process_t req{};
    req.audio_outputs = &buffer;
    req.audio_outputs_count = 1;
    req.in_events = &events.input;
    // Six full blocks and 56 frames take the 441-frame ramp to its final sample.
    for (uint32_t n : {64, 64, 64, 64, 64, 64, 56, 1, 64})
    {
        std::fill_n(storage, 66, 3.f);
        req.frames_count = n;
        const auto status = p->process(p, &req);
        req.steady_time += n;
        events.queue.clear();
        check(status == (req.steady_time < 441 ? CLAP_PROCESS_CONTINUE : CLAP_PROCESS_SLEEP),
              "sleep only after the last control ramp");
        check(storage[0] == 3.f && storage[n + 1] == 3.f &&
                  std::all_of(storage + 1, storage + n + 1, [](float x) { return x == 0.f && !std::signbit(x); }),
              "unaligned silent mono output");
    }
    p->stop_processing(p);
    p->deactivate(p);
}

void checkArticulation()
{
    const auto compare = [](const Render& a, const Render& b, size_t first, size_t end) {
        return ! std::memcmp(a.audio.data() + first, b.audio.data() + first, (end - first) * sizeof(float));
    };
    // The second note overlaps at 3888. With no glide Auto retriggers.
    const auto run = [](double mode, double glide) {
        return play("phase-pluck", 37, false, false, 44100, {{0, kTrigger, mode}, {0, kGlide, glide}});
    };
    for (double glide : {0., .18})
    {
        const auto automatic = run(0, glide), legato = run(1, glide), retrigger = run(2, glide);
        check(compare(legato, retrigger, 0, 3888) && ! compare(legato, retrigger, 3888, 4371),
              "trigger mode affects only overlapping attacks");
        check(compare(automatic, glide == 0 ? retrigger : legato, 0, automatic.audio.size()),
              "Auto follows glide");
        check(legato.ends == retrigger.ends && automatic.ends == legato.ends, "overlapping note ends");
    }
    const auto ref = play("phase-pluck", 64);
    // The key released at 6913 is still in its tail at the attack on 8121.
    check(ref.ends.size() == 3 && ref.ends[0] == 4371 && ref.ends[1] == 8121 && ref.ends[2] >= 8799 &&
          ref.endedIds == std::vector<int32_t>{61, 48, 52}, "interrupted release reports the previous id once");
    const auto unrelated = play("phase-pluck", 37, false, false, 44100, {{7138, 302, 61}});
    check(compare(unrelated, ref, 0, ref.audio.size()) && unrelated.ends == ref.ends,
          "choking a former key leaves the current tail alone");
    const auto choke = play("phase-pluck", 37, false, false, 44100, {{8115, 302, 48}});
    check(choke.ends == ref.ends && choke.endedIds == ref.endedIds && ! compare(choke, ref, 8115, 8121),
          "attack interrupts a matching choke exactly once");
    for (const auto& e : {Event{93, kPitchStart, -12}, Event{129, kPitchDecay, .7}, Event{167, kOsc2Phase, .5}})
    {
        const auto edited = play("phase-pluck", 37, false, false, 44100, {e});
        check(compare(ref, edited, 0, 3888) && ! compare(ref, edited, 3888, 4371),
              "a lock waits for the next attack");
    }
    const auto aligned = play("phase-pluck", 64, false, false, 44100, {{0, kOsc2Phase, 0}});
    const auto wrapped = play("phase-pluck", 7, false, false, 44100, {{0, kOsc2Phase, 1}});
    check(compare(aligned, wrapped, 0, aligned.audio.size()), "oscillator phase wraps at one cycle");
}

void checkContour()
{
    const auto run = [](double blend) {
        return play("rubber-bass", 37, false, false, 44100, {{0, kNoteBlend, blend}});
    };
    const auto dry = run(0);
    for (unsigned setting : {1u, 2u, 3u})
    {
        const auto wet = run(setting);
        check(wet.ends == dry.ends && wet.endedIds == dry.endedIds, "blend preserves note lifecycle");
        size_t start = 0;
        for (size_t at : {3888, 4371, 8121})
        {
            check(std::equal(dry.audio.begin() + start, dry.audio.begin() + at, wet.audio.begin() + start),
                  "blend leaves first attack and sustained samples alone");
            check(std::abs(wet.audio[at] - wet.audio[at - 1]) <=
                      .05f * std::abs(dry.audio[at] - dry.audio[at - 1]) + 1.e-7f,
                  "blend softens key changes and interrupted tails");
            start = at + (4u << setting) - 1;
        }
        check(std::equal(dry.audio.begin() + start, dry.audio.end(), wet.audio.begin() + start),
              "blend returns to dry");
    }
    for (auto id : {kFilterDecay, kLfoPhase})
    {
        const char* patch = id == kFilterDecay ? "rubber-bass" : "offbeat";
        const auto a = play(patch, 64, false, false, 44100, {{0, kTrigger, 2}});
        const auto b = play(patch, 7, false, false, 44100, {{0, kTrigger, 2}, {93, id, 0}});
        check(std::equal(a.audio.begin(), a.audio.begin() + 3888, b.audio.begin()) &&
              ! std::equal(a.audio.begin() + 3888, a.audio.begin() + 4371, b.audio.begin() + 3888),
              "filter decay and LFO phase latch at the next attack");
    }
    const auto connected = play("offbeat", 64);
    const auto edited = play("offbeat", 7, false, false, 44100, {{93, kLfoPhase, 0}});
    check(std::equal(connected.audio.begin(), connected.audio.begin() + 8121, edited.audio.begin()) &&
          connected.audio != edited.audio, "legato and key returns keep LFO phase until a fresh attack");
    const auto pending = play("rubber-bass", 7, false, false, 44100, {{3891, kNoteBlend, 0}});
    const auto blended = run(3);
    check(std::equal(blended.audio.begin(), blended.audio.begin() + 4371, pending.audio.begin()) &&
          std::equal(dry.audio.begin() + 4371, dry.audio.end(), pending.audio.begin() + 4371),
          "changing blend time leaves a running transition intact");
    const auto zero = play("offbeat", 64, false, false, 44100, {{0, kLfoPhase, 0}});
    const auto wrap = play("offbeat", 7, false, false, 44100, {{0, kLfoPhase, 1}});
    check(zero.audio == wrap.audio, "LFO phase wraps at one cycle");
    const std::vector<Event> hot{{0, kLevel, 6}, {0, kResonance, .9}};
    const auto mono = play("rubber-bass", 64, false, false, 44100, hot, true);
    check(mono.audio == play("rubber-bass", 37, false, false, 44100, hot).audio, "mono matches stereo");
}

void checkExpression()
{
    const auto run = [](std::vector<Event> edits) {
        return play("square-bass", 64, false, false, 44100, edits).audio;
    };
    const auto dry = run({});
    for (clap_id type : {300u, 301u})
    {
        Event e{128, type, .55};
        const auto active = run({e});
        check(active != dry, "audible channel expression");
        e.expr.channel = -1;
        check(run({e}) == active, "wildcard channel expression");
        e.expr.port_index = 1;
        check(run({e}) == dry, "ignore a different port");
        e.expr.port_index = 0;
        e.expr.channel = 15;
        check(run({e}) == dry, "channel expression isolation");
        Event start{181, 0, 52}, stop{712, 0, -52};
        start.note.channel = stop.note.channel = 15;
        const auto pending = run({e, start, stop});
        e.at = start.at;
        check(pending != run({start, stop}) && pending == run({start, e, stop}), "expression before note on");

        // The phrase in play() covers 48 with 61 at 3888 and releases 61 at 4371.
        e.expr.channel = 0;
        e.expr.key = 48;
        e.at = 4000;
        Event resend = e;
        resend.at = 4371;
        check(run({e}) != dry && run({e}) == run({resend}), "expression updated while covered");
        e.at = 3500;
        check(run({e}) == run({e, resend}), "expression retained on return");
        e.expr.note_id = 61;
        check(run({e}) == dry, "note id and key must both match");
    }
}

void checkSustain()
{
    for (auto patch : {"phase-pluck", "square-bass", "keys"})
    {
        const std::vector<Event> change{{0, kAttack, 0}, {0, kDecay, 0}, {512, kSustain, .692}};
        const auto single = play(patch, 1, false, false, 44100, change);
        for (uint32_t n : {4, 7, 37, 64})
            check(single.audio == play(patch, n, false, false, 44100, change).audio, "sustain target rounding");
    }
}

// Every warp changes the sound, stays finite and under the output ceiling, and gives the same samples for any host
// block size, including a mode and an amount changed partway through a note. An amount alone, with the warp Off,
// changes nothing.
void checkShapes()
{
    const auto dry = play("square-bass", 64).audio;
    const auto inactive = play("square-bass", 7, false, false, 44100,
                               {{0, kOsc1Shape, .54}, {0, kOsc2Shape, 1}, {0, kSubWidth, 1}});
    check(dry == inactive.audio, "inactive targets and sub width are transparent");
    std::vector<Event> sync{{0, kOsc1, 1}, {0, kMix1, 1}, {0, kMix2, 0}, {0, kCutoff, .9},
                            {0, kPulse, .5}, {0, kOsc1Warp, kWarpSync}, {0, kOsc1WarpAmount, .558},
                            {0, kGlide, 0}, {0, kTrigger, 2}, {0, 0, 103}, {512, kPulse, 1}};
    const auto pulse = play("square-bass", 64, false, false, 44100, sync);
    sync.push_back({706, kOsc1Shape, .5});
    check(pulse.audio == play("square-bass", 64, false, false, 44100, sync).audio,
          "inactive target does not retune sync during a pulse ramp");
    sync.pop_back();
    sync.push_back({0, kOsc1Morph, 1});
    sync.push_back({0, kOsc1Shape, 1});
    const auto full = play("square-bass", 64, false, false, 44100, sync);
    sync.push_back({706, kOsc1, 2});
    check(full.audio == play("square-bass", 64, false, false, 44100, sync).audio,
          "inactive base does not retune sync during a pulse ramp");
    // The modulator is inaudible except through FM. A same-wave morph must not
    // scale it or move the DC offset across the nonlinear warp.
    for (int mode : {int(kWarpOff), int(kWarpQuantize), int(kWarpSync), int(kWarpFm)})
    {
        std::vector<Event> path{{0, kMix1, 0}, {0, kOsc1Shape, 1}, {0, kOsc1Warp, double(mode)},
                                {0, kOsc1WarpAmount, .4}, {0, kOsc2Warp, kWarpFm}, {0, kOsc2WarpAmount, .9}};
        const auto plain = play("square-bass", 64, false, false, 44100, path);
        path.push_back({0, kOsc1Morph, .000001});
        path.push_back({989, kOsc1Morph, .5});
        path.push_back({1881, kOsc1Morph, 1});
        check(plain.audio == play("square-bass", 64, false, false, 44100, path).audio,
              "same-wave morph preserves FM depth");
    }
    std::vector<std::vector<float>> voices;
    for (int i = 0; i < 12; ++i)
    {
        std::vector<Event> settings;
        if (i < 5)
            settings = {{0, kMix1, 0}, {0, kMix2, 0}, {0, kSubShape, double(i)}, {0, kSubWidth, .5}};
        else if (i < 8)
            settings = {{0, kMix1, 0}, {0, kMix2, 0}, {0, kSub, 0}, {0, kNoise, .5}, {0, kNoiseColour, double(i - 5)}};
        else
            settings = {{0, kMix2, 0}, {0, kSub, 0}, {0, kOsc1Morph, 1}, {0, kOsc1Shape, (i - 8) / 3.}};
        auto sound = play("square-bass", 64, false, false, 44100, settings).audio;
        for (const auto& prior : voices)
            check(sound != prior, "distinct source settings");
        voices.push_back(sound);
    }
    for (int mode = 0; mode < kWarpModes; ++mode)
    {
        const std::vector<Event> edits{
            {0, kOsc1Shape, .91}, {0, kOsc1Morph, .8}, {0, kOsc2Morph, 1}, {0, kSubShape, double(mode % 5)},
            {0, kNoiseColour, double(mode % 3)}, {0, kNoise, .48}, {0, kOsc1Warp, double(mode)},
            {0, kOsc2Warp, double(mode)}, {0, kOsc1WarpAmount, .67}, {0, kOsc2WarpAmount, .71},
            {117, kPulse, .02}, {197, kOsc2Shape, .23}, {207, kOsc1, 2}, {371, kSubShape, kSubPulse},
            {383, kSubWidth, .7}, {407, kOsc1Morph, 0}, {412, kOsc2, 1}, {451, kNoiseColour, kBand},
            {589, kOsc1Morph, .8}, {617, kOsc2Morph, 0}, {1025, kOsc1WarpAmount, .95},
            {1113, kOsc2WarpAmount, 1}, {2777, kOsc1Morph, 0}, {3109, kOsc2Morph, 1},
            {3881, kSubShape, 0}, {4931, kNoiseColour, 0}, {4999, kOsc2Morph, 0}};
        const auto ref = play("square-bass", 64, false, true, 44100, edits);
        check(ref.audio != dry, "shape changes sound");
        for (uint32_t n : {1u, 2u, 3u, 7u, 16u, 37u})
        {
            const auto split = play("square-bass", n, false, true, 44100, edits);
            check(split.audio == ref.audio && split.ends == ref.ends, "source edits independent of block size");
        }
    }
}

Render checkStereoSplits(const std::vector<Event>& edits, double rate = 44100, bool live = false)
{
    const auto ref = play("square-bass", 64, false, live, rate, edits, false, true);
    for (uint32_t n : {1, 3, 7, 16, 37})
    {
        const auto split = play("square-bass", n, false, live, rate, edits, false, true);
        check(ref.endedIds == split.endedIds && ref.ends == split.ends, "stereo note ends");
        if (ref.audio != split.audio || ref.right != split.right)
        {
            for (size_t i = 0; i < ref.audio.size(); ++i)
                if (ref.audio[i] != split.audio[i] || ref.right[i] != split.right[i])
                {
                    std::fprintf(stderr, "id %u = %g (%zu edits, %g Hz, live %d), block %u at %zu, "
                                         "L %.9g %.9g, R %.9g %.9g\n",
                                 edits.front().id, edits.front().value, edits.size(), rate, live, n, i,
                                 ref.audio[i], split.audio[i], ref.right[i], split.right[i]);
                    break;
                }
            check(false, "stereo block split");
        }
    }
    return ref;
}

void checkResetAndPan()
{
    Instance ins;
    const auto* p = ins.p;
    ins.preset("square-bass");
    check(p->activate(p, 44100, 1, 64) && p->start_processing(p), "activate stereo reset");
    State original;
    original.save(p);
    State wide = original;
    auto put = [&](SynthParam id, double v) { std::memcpy(wide.bytes.data() + 3 + 12 * (id - 1) + 4, &v, 8); };
    put(kUni1Count, 5);
    put(kUni1Pan, 1);
    put(kMix2, 0);
    put(kSub, 0);
    put(kNoise, 0);
    put(kPulse, .01);
    float left[64]{}, right[64]{};
    float* channels[] = {left, right};
    clap_audio_buffer_t buffer{};
    buffer.channel_count = 2;
    buffer.data32 = channels;
    clap_process_t block{};
    block.audio_outputs = &buffer;
    block.audio_outputs_count = 1;
    block.frames_count = 64;
    Events ev;
    Event note{0, 0, 48};
    ev.queue.push_back(note.make(0));
    block.in_events = &ev.input;
    wide.load(p);
    p->reset(p);
    check(p->process(p, &block) != CLAP_PROCESS_ERROR, "hard pan");
    check(std::all_of(left, left + 64, [](float x) { return x == 0; }) &&
          std::any_of(right, right + 64, [](float x) { return x != 0; }), "pulse DC follows pan");
    p->reset(p);
    original.load(p);
    check(p->process(p, &block) != CLAP_PROCESS_ERROR && !std::memcmp(left, right, sizeof left),
          "reset then restore before process");
    p->stop_processing(p);
    p->deactivate(p);
}

void checkStereo()
{
    const auto dry = play("square-bass", 64);
    check(play("square-bass", 64, false, false, 44100, {{0, kUni1Width, .2}, {0, kUni2Detune, 1},
          {0, kUni1Blend, 0}, {0, kUni1Count, 8}, {0, kBCutoff, .82}, {0, kRoute1Source, srcEnv3}}).audio ==
          dry.audio, "unison off and incomplete routes bypass all new processing");
    std::vector<Event> u{{0, kUni1Count, 5}, {0, kUni2Count, 4}, {0, kNoteBlend, 2}, {199, kUni1Phase, .37},
                          {937, kUni2Blend, .64}, {1111, kUni1Detune, .23}, {3300, kUni2Pan, -.32}};
    // Panning a muted modulator brings up the stereo renderer mid-note.
    // Keep the audible FM oscillator's feedback phase through the switch.
    std::vector<Event> fm{{0, kOsc1, 0}, {0, kOsc2, 0}, {0, kMix1, 1}, {0, kMix2, 0}, {0, kSub, 0},
        {0, kNoise, 0}, {0, kOsc1Warp, kWarpFm}, {0, kOsc1WarpAmount, .8},
        {0, kOsc2Warp, kWarpFm}, {0, kOsc2WarpAmount, .72}};
    const auto original = play("square-bass", 64, false, false, 44100, fm);
    fm.push_back({1002, kUni2Pan, .2});
    const auto switched = play("square-bass", 64, false, false, 44100, fm, false, true);
    for (size_t i = 1002; i < 3761; ++i)
        check(std::abs(original.audio[i] - switched.audio[i]) < 1.e-5f, "central FM history");
    const auto ref = checkStereoSplits(u);
    check(ref.audio != ref.right && ref.audio != dry.audio, "audible stereo stacks");
    const auto mono = play("square-bass", 64, false, false, 44100, u, true);
    for (size_t i = 0; i < ref.audio.size(); ++i)
        check(mono.audio[i] == .5f * (ref.audio[i] + ref.right[i]), "mono fold");
    u.insert(u.end(), {{0, kOsc1Warp, kWarpSync}, {0, kOsc1WarpAmount, .64}, {0, kOsc2Warp, kWarpFm},
            {0, kOsc2WarpAmount, .25}, {0, kOsc1Morph, .51}, {0, kOsc2Morph, 1}, {3011, kUni1Count, 8},
            {4211, kOsc1Warp, kWarpFm}, {4901, kSubShape, kSubPulse}, {5119, kNoiseColour, kBand}});
    checkStereoSplits(u, 48000, true);
    checkStereoSplits({{0, kUni1Count, 5}, {0, kOsc1Warp, kWarpFm}, {0, kOsc1WarpAmount, .2},
                       {0, kOsc2Warp, kWarpFm}, {0, kOsc2WarpAmount, .7}, {0, kRelease, 0},
                       {0, kTrigger, 2}, {0, kOsc2, 0}, {6909, 0, -48}});
    checkStereoSplits({{0, kUni1Count, 8}, {0, kUni1Width, 0}, {1901, kUni1Count, 1},
                       {2701, kUni2Count, 2}, {2701, kUni2Width, 0}}, 96000);
    const auto centered = play("square-bass", 64, false, false, 44100, {{0, kUni1Count, 4}, {0, kUni1Width, 0}});
    check(centered.audio == centered.right, "zero width is centred");
}

void checkFiltersAndRoutes()
{
    const auto dry = play("square-bass", 64);
    for (auto bypass : {kFilterA, kBWet})
    {
        const bool b = bypass == kBWet;
        const auto mute = play("square-bass", 64, false, false, 44100,
                               {{0, kUni1Count, b ? 2. : 1.}, {0, kFilterB, double(b)}, {0, kBWet, 1},
                                {1250, bypass, double(!b)}, {1350, kMix1, 0}, {1350, kMix2, 0},
                                {1350, kSub, 0}, {1350, kNoise, 0}, {3207, bypass, double(b)}}, false, true);
        for (int i = 3207; i < 3239; ++i)
            check(std::abs(mute.audio[i]) < .0001f && std::abs(mute.right[i]) < .0001f, "no stale filter burst");
    }
    for (int a = 0; a <= 7; ++a)
    {
        std::vector<Event> filters{{0, kFilterA, double(a)}, {0, kADrive, .55}, {0, kAFm, .45},
                                   {0, kUni2Count, 3}, {841, kResonance, 1}, {1923, kCutoff, .03},
                                   {4601, kCutoff, 1}, {7007, kAFm, .84}};
        const auto single = checkStereoSplits(filters);
        if (a)
            check(play("square-bass", 64, false, false, 44100, {{0, kFilterA, double(a)}}).audio != dry.audio,
                  "filter A changes the sound");
        filters.insert(filters.end(), {{0, kFilterB, double(a + 4)}, {0, kBWet, .71}, {0, kBRes, .94},
                                      {1409, kRouting, 1}, {2601, kBCutoff, .72}, {3950, kBDrive, .4},
                                      {5927, kFilterB, 2}, {6153, kFilterA, 0}, {6333, kFilterB, 0}});
        check(checkStereoSplits(filters).audio != single.audio, "second filter is audible");
    }
    for (int model = 1; model <= 11; ++model)
    {
        std::vector<Event> b{{0, kFilterB, double(model)}, {0, kBWet, .8}, {0, kBCutoff, .4}};
        const auto serial = play("square-bass", 64, false, false, 44100, b);
        b.push_back({0, kRouting, 1});
        const auto parallel = play("square-bass", 64, false, false, 44100, b);
        check(serial.audio != dry.audio && parallel.audio != serial.audio, "serial and parallel signal paths");
    }
    std::vector<Event> matrix{{0, kUni1Count, 4}, {0, kUni2Count, 7}, {0, kFilterA, 2},
                              {0, kFilterB, 10}, {0, kOsc1Warp, kWarpSync}, {0, kMacro1, .6}, {0, kWheel, .45},
                              {0, kLfo3Shape, 5}, {0, kLfo3Rate, 1}, {0, kEnv2Delay, .12}, {0, kEnv2Hold, .17}};
    const int sources[] = {srcEnv2, srcEnv3, srcLfo2, srcLfo3, srcLfo4, srcWheel, srcMacro1, srcRandom};
    const int dests[] = {dstCut, dstMorph1, dstSpread1, dstRate4, dstPan2, dstBRes, dstWarp1, dstCut};
    for (int i = 0; i < 8; ++i)
    {
        const clap_id id = kRoute1Source + i * 3;
        matrix.insert(matrix.end(), {{0, id, double(sources[i])}, {0, id + 1, double(dests[i])},
                                    {0, id + 2, i % 2 ? -.27 : .38}});
    }
    matrix.insert(matrix.end(), {{143, kRoute5Dest, dstLevel}, {413, kRoute1Source, srcPressure},
                                 {913, kRoute2Source, srcKey}, {3093, kModScale, 0}, {3174, kModScale, 1},
                                 {3912, kRoute3Source, 0}, {7113, kRoute8Depth, .74}});
    checkStereoSplits(matrix);
    checkStereoSplits(matrix, 48000, true);
    for (int source = 1; source < srcCount; ++source)
    {
        std::vector<Event> route{{0, kRoute8Source, double(source)}, {0, kRoute8Dest, dstPan}, {0, kRoute8Depth, .76},
                                 {0, kMacro1, .45}, {0, kMacro2, .33}, {0, kMacro3, .66}, {0, kMacro4, .8},
                                 {0, kWheel, .54}};
        const auto mod = play("square-bass", 64, false, false, 44100, route, false, true);
        check(mod.audio != mod.right, "each matrix source can move stereo pan");
        route.push_back({0, kModScale, 0});
        check(play("square-bass", 64, false, false, 44100, route).audio == dry.audio, "zero modulation bypass");
    }
}

void checkWarps()
{
    const auto plain = play("square-bass", 64);
    const auto offAmount =
        play("square-bass", 64, false, false, 44100, {{0, kOsc1WarpAmount, .7}, {0, kOsc2WarpAmount, .3}});
    check(offAmount.audio == plain.audio, "an amount with the warp Off changes nothing");
    for (int mode = 1; mode < kWarpModes; ++mode)
        for (auto key : {"square-bass", "saw-pad", "keys"})
        {
            const std::vector<Event> warp{{0, kOsc1Warp, double(mode)},      {0, kOsc1WarpAmount, .6},
                                          {0, kOsc2Warp, double(mode)},      {0, kOsc2WarpAmount, .35},
                                          {2219, kOsc1WarpAmount, .9},       {4500, kOsc2Warp, double(mode % 9 + 1)},
                                          {5313, kOsc1Warp, double(kWarpOff)}, {7777, kOsc1Warp, double(mode)}};
            const auto ref = play(key, 64, false, false, 44100, warp);
            check(ref.audio != play(key, 64).audio, "a warp changes the sound");
            float peak = 0.f;
            for (float x : ref.audio)
                peak = std::max(peak, std::fabs(x));
            check(peak > 0.f && peak <= 1.f, "a warp stays under the output ceiling");
            for (uint32_t n : {1, 7, 37})
            {
                const auto split = play(key, n, false, false, 44100, warp);
                check(split.audio == ref.audio && split.ends == ref.ends, "warp block splits");
            }
        }
}

void checkHarmony()
{
    // The sub can cross the four-lane edge limit before either main oscillator.
    // Exercise source ramps at high pitch as well as the two interval extremes.
    const std::vector<Event> high{{0, kOsc2Interval, -24}, {0, kSubInterval, 24}, {502, 0, 108},
                                  {511, kMix1, .6}, {524, kDrive, .52}, {531, kPulse, .23}, {568, kSub, .75},
                                  {585, 0, 112}, {628, kOsc2Interval, 24}, {659, 0, 113}, {809, 0, 67},
                                  {863, kSubInterval, -24}, {1011, kTuning, 0}, {1335, 302, -1}};
    const auto one = play("minor-stab", 1, false, false, 44100, high);
    for (uint32_t block : {2, 3, 4, 7, 15, 16, 37, 64})
    {
        const auto split = play("minor-stab", block, false, false, 44100, high);
        check(one.audio == split.audio && one.ends == split.ends, "high sub during source ramps");
    }
    for (const auto& lock : {Event{93, kOsc2Interval, 3}, Event{93, kSubInterval, -12}, Event{93, kTuning, 0}})
        for (double trigger : {1., 2.})
        {
            const auto a = play("velvet-major", 64, false, false, 44100, {{0, kTrigger, trigger}});
            const auto b = play("velvet-major", 7, false, false, 44100, {{0, kTrigger, trigger}, lock});
            const size_t attack = trigger == 1 ? 8121 : 3888;
            check(std::equal(a.audio.begin(), a.audio.begin() + attack, b.audio.begin()) &&
                  ! std::equal(a.audio.begin() + attack, a.audio.begin() + attack + 320, b.audio.begin() + attack),
                  "interval and tuning locks wait for a fresh attack");
        }
}
} // namespace

int main(int argc, char** argv)
{
    check(argc == 2, "pass the CLAP binary path");
    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    check(lib != nullptr, "load CLAP");
    auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(lib, "clap_entry"));
    check(entry && entry->init(argv[1]), "clap_entry");
    factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    check(factory != nullptr, "factory");
    checkFactory(entry);
    checkState();
    checkColumns(false);
    checkColumns(true);
    checkTitles();
    checkHeldBack();
    checkFinger();
    checkPads();
    checkHandles();
    checkResets();
    checkDependencies(false);
    checkDependencies(true);
    checkDependencies(false, true);
    checkDependencies(false, false, 1);
    checkDependencies(false, false, 2);
    checkHeldWave();
    checkEdges();
    checkUnseen();
    checkWide();
    checkScreen();
    checkControlSpans();
    checkArticulation();
    checkExpression();
    checkSustain();
    checkContour();
    checkHarmony();
    checkWarps();
    checkShapes();
    checkResetAndPan();
    checkStereo();
    checkFiltersAndRoutes();
    // Recorded through the CLAP process entry point after the sound changes and before tuning for speed.
    struct Golden
    {
        const char* key;
        uint32_t armHash;
    };
    constexpr Golden presets[] = {
        {"square-bass", 0xbb20141bu}, {"saw-pad", 0xf3c59695u}, {"keys", 0x00ebeb61u},
        {"fifth", 0x3a77a1deu}, {"square-punch", 0x5d419108u}, {"smooth-lead", 0x7bc2eb59u},
        {"glass-keys", 0xa2ab07c6u}, {"touch-bass", 0x666361eeu},
        {"drop-kick", 0xda763e36u}, {"scoop-lead", 0xc5871f43u}, {"phase-pluck", 0x8a14a350u},
        {"rubber-bass", 0x5239bb82u}, {"bloom-keys", 0x5bed78e4u}, {"offbeat", 0x887a66eau},
        {"velvet-major", 0x1d6054a6u}, {"minor-stab", 0x5145a2dcu}, {"deep-fifth", 0x598d6b8au},
        {"umber-saw", 0xf628e949u}, {"flare-saw", 0x6fcd8a86u}};
    for (const auto& preset : presets)
    {
        const auto* key = preset.key;
        const auto reference = play(key, 64);
        std::printf("%s %08x\n", key, reference.hash());
#if defined(SP16PLUGINS_UNIT)
        check(reference.hash() == preset.armHash, "ARM preset audio changed");
#endif
        check(! reference.ends.empty(), "note ends");
        for (uint32_t n : {1, 7, 16, 37, 64})
        {
            const auto split = play(key, n, n == 64);
            check(split.ends == reference.ends && split.endedIds == reference.endedIds, "note ends and ids");
            check(std::memcmp(split.audio.data(), reference.audio.data(), reference.audio.size() * sizeof(float)) == 0,
                  "event splits and repeated step locks");
        }
        const auto live = play(key, 64, false, true);
        check(live.hash() != reference.hash() && live.hash() == play(key, 37, false, true).hash(), "live preset");
    }
    // The ramp length and its alignment with the voice tick depend on the sample rate.
    for (double rate : {48000., 96000.})
        for (auto key : {"square-punch", "smooth-lead", "touch-bass", "glass-keys",
                         "drop-kick", "scoop-lead", "phase-pluck", "rubber-bass", "bloom-keys", "offbeat",
                         "velvet-major", "minor-stab", "deep-fifth", "umber-saw", "flare-saw"})
        {
            const auto ref = play(key, 64, false, false, rate);
            const auto split = play(key, 1, true, false, rate);
            check(ref.ends == split.ends && ref.hash() == split.hash(), "sample-rate-dependent split");
        }
    entry->deinit();
    dlclose(lib);
}
