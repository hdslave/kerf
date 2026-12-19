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
    check(pages && pages->count(p) == 9 && pages->get(p, 4, &page) && page.param_ids[0] == 25, "Drive page");
    check(pages->get(p, 5, &page) && page.param_ids[0] == 26 && page.param_ids[1] == 27, "Dynamics page");
    check(pages->get(p, 6, &page) && page.param_ids[0] == 28 && page.param_ids[1] == 29 &&
          page.param_ids[2] == 30 && page.param_ids[3] == 31 && page.param_ids[4] == kGlide &&
          page.param_ids[5] == kAttack, "Articulation page");
    check(pages->get(p, 7, &page) && page.param_ids[0] == 32 && page.param_ids[1] == kFilterEnv &&
          page.param_ids[2] == kCutoff && page.param_ids[3] == kResonance && page.param_ids[4] == 33 &&
          page.param_ids[5] == 34, "Contour page");
    check(pages->get(p, 8, &page) && page.param_ids[0] == 35 && page.param_ids[1] == kDetune &&
          page.param_ids[2] == kMix2 && page.param_ids[3] == 36 && page.param_ids[4] == kSub &&
          page.param_ids[5] == 37, "Harmony page");
    check(s.params()->count(p) == 37 && s.value(kDriveCurve) == 0, "Classic default");
    for (unsigned i = 0; i < 37; ++i)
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
    check(old.bytes.size() == 447 && old.bytes[0] == 1 && old.bytes[1] == 37, "state layout");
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
        if (id == 0 || id == 102)
        {
            const uint16_t type = id == 102 ? CLAP_EVENT_NOTE_CHOKE
                                            : value > 0 ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
            note.header = {sizeof note, t, CLAP_CORE_EVENT_SPACE_ID, type, 0};
            note.key = static_cast<int16_t>(std::abs(value));
            note.note_id = note.key;
            note.velocity = .9;
            return &note.header;
        }
        if (id == 100 || id == 101)
        {
            expr.header = {sizeof expr, t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0};
            expr.expression_id = id == 100 ? CLAP_NOTE_EXPRESSION_TUNING : CLAP_NOTE_EXPRESSION_PRESSURE;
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
    int flushes = 0, rescans = 0, callbacks = 0;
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
                noop, [](const clap_host_t* h, clap_id page) { static_cast<PanelHost*>(h->host_data)->page = page; }};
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

// Exercise both host screen versions through the module, including host-visible edit gestures.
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
    screen->on_open(p, w, h);
    auto render = [&](bool full, uint32_t capacity = 16) { return screen->render(p, &s, full, dirty, capacity); };
    auto verify = [&](uint32_t capacity, uint32_t expected) {
        auto prior = pixels;
        check(render(false, capacity) == expected, "dirty count");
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
    check(render(false) == 1 && dirty[0].width <= 90 && dirty[0].height <= 56, "voice indicator only");
    p->reset(p);
    verify(16, 1);
    p->stop_processing(p);
    p->deactivate(p);
    check(screen->selector_push(p), "select oscillator 2");
    verify(1, 1);
    check(screen->selector_turn(p, 1) && ins.value(kOsc2) == 1 && ins.value(kOsc1) == 0, "turn selected wave");
    verify(16, 1);
    auto down = [&](int x, int y) { check(screen->touch(p, SIXTEEN_TOUCH_DOWN, x, y), "panel touch"); };
    auto up = [&](int x, int y) { check(screen->touch(p, SIXTEEN_TOUCH_UP, x, y), "panel release"); };
    down(70, 92);
    up(70, 92);
    check(ins.value(kOsc1) == 1, "wave tile");
    verify(16, 2);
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
    verify(16, 2);
    down(456, 76);
    check(ins.value(kMode) == 3, "notch button");
    verify(16, 2);
    down(330, 138);
    verify(16, 1);
    check(screen->touch(p, SIXTEEN_TOUCH_MOVE, -12, 390) && ins.value(kCutoff) == 0 &&
          ins.value(kResonance) == 0, "captured pad clamps beyond canvas");
    up(1000, -100);
    check(ins.value(kCutoff) == 1 && ins.value(kResonance) == 1, "pad endpoints");
    verify(16, 1);
    down(611, 23);
    check(ins.value(kLevel) == -12, "level down has no jump");
    up(651, 23);
    check(ins.value(kLevel) == 1.5, "level scrub");
    for (int i = 0; i < 4; ++i)
    {
        const int x = 530 + 68 * i;
        const double old = ins.value(kAttack + i);
        down(x, 213);
        up(x, 197);
        check(std::abs(ins.value(kAttack + i) - old - .1) < 1.e-6, "ADSR drag");
    }
    down(537, 255);
    up(537, 215);
    down(680, 255);
    up(680, 215);
    check(std::abs(ins.value(kFilterEnv) - .85) < 1.e-6 &&
          std::abs(ins.value(kLfoPitch) - .58) < 1.e-6, "modulation drag");
    auto before = pixels;
    check(render(true, 0) == 0 && pixels == before, "defer paint without rectangle capacity");
    verify(16, 1);
    // The graph follows the parameters. Grab the displaced sustain node, then
    // keep control of the stage as its point moves.
    down(704, 122);
    up(714, 138);
    check(std::abs(ins.value(kSustain) - .65) < 1.e-6, "envelope handle capture");
    down(301, 165);
    screen->on_close(p);
    check(!screen->touch(p, SIXTEEN_TOUCH_MOVE, 10, 10), "close cancels drag");
    for (auto size : {std::pair{710, 250}, {380, 190}, {128, 84}, {32, 32}})
    {
        s.width = size.first;
        s.height = size.second;
        std::fill(pixels.begin(), pixels.end(), guard);
        screen->on_open(p, s.width, s.height);
        verify(16, 1);
        down(s.width == 710 ? 305 : s.width - 20, s.height / 2);
        verify(16, 1);
    }
    screen->on_close(p);
    ins.params()->flush(p, nullptr, &gestures.out);
    for (int n : gestures.open)
        check(n == 0, "gesture left open on close or resize");
    check(gestures.ended[synthIndex(kCutoff)] == 6 && gestures.ended[synthIndex(kResonance)] == 6,
          "matched gestures for both pad axes");
    legacy->on_open(p);
    sixteen_screen_surface_v1_t surface{pixels.data(), w, h, stride, 0};
    check(legacy->render(p, &surface, true) && !legacy->render(p, &surface, false) &&
          legacy->selector_push(p) && legacy->render(p, &surface, false), "legacy panel");
    legacy->on_close(p);

    s.width = w;
    s.height = h;
    screen->on_open(p, w, h);
    verify(16, 1);
    auto move = [&](int x, int y) { check(screen->touch(p, SIXTEEN_TOUCH_MOVE, x, y), "move control"); };
    const int dirtyBefore = panelHost.dirties;
    const double originalMix = ins.value(kMix1);
    down(76, 112);
    move(78, 109);
    screen->on_close(p);
    check(ins.value(kOsc1) == 1 && ins.value(kMix1) == originalMix && panelHost.dirties == dirtyBefore,
          "interrupted tap has no side effects");
    screen->on_open(p, w, h);
    down(80, 110);
    move(48, 112);
    move(48, 160);
    up(64, 160);
    check(std::abs(ins.value(kMix1) - (originalMix - .2 + .0125)) < 1.e-6 && ins.value(kOsc1) == 1,
          "axis lock and fine mix drag do not cycle the wave");
    check(panelHost.dirties > dirtyBefore, "screen edit marks state dirty");
    State saved;
    saved.save(p);
    Instance recalled;
    saved.load(recalled.p);
    check(recalled.value(kMix1) == ins.value(kMix1), "touch edit survives project recall");

    down(310, 157);
    up(490, 90);
    down(235, 255);
    move(262, 255); // already at maximum
    up(246, 255);
    check(std::abs(ins.value(kCutoff) - .9) < 1.e-6 && ins.value(kResonance) == 1,
          "single-axis cutoff reverses from the limit without dead travel");
    down(422, 255);
    up(406, 255);
    check(std::abs(ins.value(kResonance) - .9) < 1.e-6 && std::abs(ins.value(kCutoff) - .9) < 1.e-6,
          "single-axis resonance leaves cutoff alone");
    ins.params()->flush(p, nullptr, &gestures.out);

    // Delay a flush longer than the reporting queue. The final values and both ENDs still arrive.
    const int priorEnds = gestures.ended[synthIndex(kCutoff)];
    down(310, 159);
    for (int i = 0; i < 350; ++i)
        move(220 + i % 220, 120 + i % 96);
    up(465, 126);
    gestures.room = 256;
    ins.params()->flush(p, nullptr, &gestures.out);
    check(gestures.room == 250, "one begin, final value and end per axis");
    for (auto id : {kCutoff, kResonance})
        check(gestures.ended[synthIndex(id)] == priorEnds + 1 &&
              gestures.last[synthIndex(id)] == ins.value(id), "delayed XY flush");

    // Refuse every event boundary in turn, including the middle of a tap.
    const int previous = gestures.values;
    down(314, 161);
    up(386, 178);
    down(70, 92);
    up(70, 92);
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
        down(310, 159);
        if (! room)
            up(465, 126);
        gestures.room = room;
        ins.params()->flush(p, nullptr, &gestures.out);
        saved.load(p);
        gestures.room = 10000;
        ins.params()->flush(p, nullptr, &gestures.out);
        check(gestures.values == beforeRestore && ins.value(kCutoff) == savedCutoff, "ignore superseded touches");
        check(! screen->touch(p, SIXTEEN_TOUCH_UP, 461, 142), "restore cancels capture");
        for (int n : gestures.open)
            check(! n, "restore closes reported gestures");
    }

    auto* remote = static_cast<const clap_plugin_remote_controls_t*>(p->get_extension(p, CLAP_EXT_REMOTE_CONTROLS));
    check(remote && remote->count(p) == 9, "encoder banks");
    down(462, 25);
    verify(16, 1);
    bool visited[kSynthParamCount]{};
    for (uint32_t bank = 0; bank < remote->count(p); ++bank)
    {
        clap_remote_controls_page_t mapping{};
        check(remote->get(p, bank, &mapping), "remote page");
        down(45 + 85 * bank, 82);
        check(panelHost.page == mapping.page_id, "touch suggests matching bank");
        verify(16, bank == 0 ? 0 : 7);
        for (uint32_t k = 0; k < 6; ++k)
        {
            const clap_id id = mapping.param_ids[k];
            clap_param_info_t param{};
            check(id > 0 && id <= kSynthParamCount && ins.params()->get_info(p, id - 1, &param), "card id");
            const double old = ins.value(id);
            const int x = 120 + 254 * (k % 3), y = 148 + 90 * (k / 3);
            down(x, y);
            up(x + (old == param.max_value ? -32 : 32), y);
            check(ins.value(id) != old, "card updates the mapped control");
            visited[id - 1] = true;
            ins.params()->flush(p, nullptr, &gestures.out);
            verify(16, id == kLevel ? 2 : 1);
        }
    }
    for (bool touched : visited)
        check(touched, "every parameter has a touch control");
    screen->on_close(p);
    panelHost.page = CLAP_INVALID_ID;
    screen->on_open(p, w, h);
    check(panelHost.page == 8, "restore encoder bank when returning to a track");
    check(screen->selector_turn(p, -3) && panelHost.page == 5, "multiple backward detents");
    check(screen->selector_turn(p, 12) && panelHost.page == 8, "multiple forward detents wrap");
    check(screen->selector_turn(p, INT32_MIN) && panelHost.page == 6, "large backward turn");
    check(screen->selector_turn(p, 2) && panelHost.page == 8, "return to tune");
    verify(16, 1);
    const int redraws = panelHost.redraws;
    Event interval{0, kOsc2Interval, -11};
    events.queue = {interval.make(0)};
    ins.params()->flush(p, &events.input, &gestures.out);
    check(panelHost.redraws > redraws, "automation on next-note controls requests a panel update");
    verify(16, 1);
    down(120, 143);
    move(110, 143);
    check(screen->selector_turn(p, 1) && panelHost.page == 0, "bank wrap ends captured drag");
    check(!screen->touch(p, SIXTEEN_TOUCH_UP, 110, 143), "no edit after bank switch");
    verify(1, 1);
    down(120, 143);
    const double wave = ins.value(kOsc1);
    up(121, 143);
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
    panel->on_close(quiet);
    quiet->stop_processing(quiet);
    quiet->deactivate(quiet);
}

struct Render
{
    std::vector<float> audio;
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
            std::vector<Event> edits = {}, bool mono = false)
{
    Instance instance;
    const auto* p = instance.p;
    instance.preset(key);
    check(p->activate(p, rate, 1, 64) && p->start_processing(p), "activate");
    std::vector<Event> changes{
        {0, 0, 48}, {1024, kResonance, .85}, {1811, kCutoff, .81}, {2103, kDetune, 4.1},
        {2597, 100, 2.}, {2673, 101, .37}, {2767, kLevel, -6.5}, {3331, kDriveCurve, 1},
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
        else
            check(std::memcmp(left, right, n * sizeof(float)) == 0, "centered stereo");
        for (uint32_t i = 0; i < req.frames_count; ++i)
        {
            check(std::isfinite(left[i]), "finite output");
            r.audio.push_back(left[i]);
        }
        r.at += req.frames_count;
    }
    p->stop_processing(p);
    p->deactivate(p);
    return r;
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
    const auto unrelated = play("phase-pluck", 37, false, false, 44100, {{7138, 102, 61}});
    check(compare(unrelated, ref, 0, ref.audio.size()) && unrelated.ends == ref.ends,
          "choking a former key leaves the current tail alone");
    const auto choke = play("phase-pluck", 37, false, false, 44100, {{8115, 102, 48}});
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
    for (clap_id type : {100u, 101u})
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

void checkHarmony()
{
    // The sub can cross the four-lane edge limit before either main oscillator.
    // Exercise source ramps at high pitch as well as the two interval extremes.
    const std::vector<Event> high{{0, kOsc2Interval, -24}, {0, kSubInterval, 24}, {502, 0, 108},
                                  {511, kMix1, .6}, {524, kDrive, .52}, {531, kPulse, .23}, {568, kSub, .75},
                                  {585, 0, 112}, {628, kOsc2Interval, 24}, {659, 0, 113}, {809, 0, 67},
                                  {863, kSubInterval, -24}, {1011, kTuning, 0}, {1335, 102, -1}};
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
    checkState();
    checkScreen();
    checkControlSpans();
    checkArticulation();
    checkExpression();
    checkSustain();
    checkContour();
    checkHarmony();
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
