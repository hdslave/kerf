// SPDX-License-Identifier: MIT
//
// The CLAP plumbing both template plug-ins share: the clap_plugin_t itself, parameters (clap.params), the six encoders
// (clap.remote-controls), the audio ports (clap.audio-ports) and the saved state (clap.state). A plug-in derives from
// PluginBase, describes its parameters in a table and writes its sound in onProcess().
//
// Threads, as CLAP and SPEC 10 (Threads and lifecycle) have them: [main] is the host's main thread, [audio] its
// audio thread. Code marked [audio] never allocates, locks, waits or touches files.
//
// Parameter values live in one atomic per parameter, the single place everyone reads them:
//   - the host's edits arrive on the audio thread (PARAM_VALUE events, or flush) and are stored there;
//   - the plug-in's own edits (its screen, a state or preset load) are stored on the main thread, picked up by the
//     audio thread at the start of the next block, and, for the screen's edits, reported to the host as output
//     events so it can record them.
#pragma once

#include <clap/clap.h>
#include <sixteen/screen.h>

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace kerf
{

// One parameter, as the host sees it. Projects and presets store the id: never change or reuse one.
struct ParamInfo
{
    clap_id id;
    const char* name;
    double min, max, def;
    uint32_t flags;                                         // CLAP_PARAM_IS_AUTOMATABLE, CLAP_PARAM_IS_STEPPED, ...
    void (*toText)(double value, char* out, uint32_t size); // how the host shows a value; null: a plain number
    bool (*fromText)(const char* text, double* value);      // what the user typed; null: a plain number
};

// One remote-controls page: up to eight parameter ids (CLAP_INVALID_ID for an empty slot). Slots 1 to 6 are the six
// encoders of the unit; hosts MAY put 7 and 8 under SHIFT (SPEC 6, Parameters and the encoders).
struct RemotePage
{
    const char* name;
    clap_id params[CLAP_REMOTE_CONTROLS_COUNT];
};

struct PluginDef
{
    const clap_plugin_descriptor_t* descriptor;
    const ParamInfo* params;
    uint32_t paramCount;
    const RemotePage* pages;
    uint32_t pageCount;
    bool effect;          // true: a main stereo input as well as the main stereo output (SPEC 3, Audio)
    uint8_t stateVersion; // the first byte of the saved state; raise it when the meaning of a saved value changes
    // Where a host's reset puts a parameter. The value in the table is where a new instance starts, and what a saved
    // state without that parameter means.
    double (*resetValue)(clap_id id, double start);
};

constexpr uint32_t kMaxParams = 192;
constexpr uint32_t kMaxFrames = 64; // the largest block: hosts call activate(rate, 1, 64) (SPEC 3, Audio)

// The number of parameters in a table, for PluginDef::paramCount; a table larger than kMaxParams does not compile.
template <uint32_t N> constexpr uint32_t paramCountOf(const ParamInfo (&)[N])
{
    static_assert(N <= kMaxParams, "raise kMaxParams in plugin_base.h");
    return N;
}

// Lock-free on the unit (ARMv7-A has 64-bit exclusive loads and stores) and on desktop CPUs. If this ever fails,
// store floats instead: a lock here would make the audio thread wait for the main thread.
static_assert(std::atomic<double>::is_always_lock_free, "parameter values must be lock-free atomics");

static_assert(std::atomic<bool>::is_always_lock_free, "edit notification must be lock-free");

class PluginBase
{
  public:
    PluginBase(const clap_host_t* host, const PluginDef& def);
    virtual ~PluginBase() = default;
    const clap_plugin_t* clapPlugin() const { return &plugin_; }
    static PluginBase* from(const void* p)
    {
        return static_cast<PluginBase*>(static_cast<const clap_plugin_t*>(p)->plugin_data);
    }

    // Parameters by index into the table. Any thread.
    double value(uint32_t index) const { return values_[index].load(std::memory_order_relaxed); }
    const ParamInfo& param(uint32_t index) const { return def_.params[index]; }
    void suggestPage(uint32_t index) const; // [main] align the host encoders with a panel bank
    void pagesChanged() const;              // [main] encoder() answers otherwise from here on
    int indexOf(clap_id id) const
    {
        // Kerf's permanent ids start at one and follow the parameter table.
        const uint32_t index = id - 1;
        if (index < def_.paramCount && def_.params[index].id == id)
            return static_cast<int>(index);
        return findParam(id);
    }

    // An edit made on the plug-in's own screen [main]. Wrap a drag in begin ... end so the host records one gesture.
    enum class Gesture
    {
        None,
        Begin,
        End,
        Single // begin, value and end at once: a button press or a turn of the selector
    };
    void editFromScreen(uint32_t index, double value, Gesture gesture);

    // Ask the host to call the screen's render soon (any thread). Coalesced: one request until the next render.
    void screenChanged();
    // render calls this before it reads what it shows [main].
    void screenRendered();

  protected:
    // ---- What a plug-in fills in ----
    virtual bool onActivate(double sampleRate) { return true; }      // [main]
    virtual void onReset() {}                                        // [audio]
    virtual void endScreenGesture() {}                                // [main] before replacing a patch
    virtual void onPatch() {}                                        // [main] after it
    virtual clap_process_status onProcess(const clap_process_t* p) = 0; // [audio]
    virtual const void* onExtension(const char* id) { return nullptr; }
    // A parameter's value changed (from the host or the main thread). [audio], or [main] while not active.
    virtual void onParamChanged(uint32_t index, double value) {}
    // Called after a state of an older version was read, to convert its values. [main]
    virtual void upgradeState(uint8_t fromVersion, double* values) {}
    // The parameter of an encoder on a remote-controls page. [main]
    virtual clap_id encoder(uint32_t page, uint32_t slot) const { return def_.pages[page].params[slot]; }

    // ---- Helpers for onProcess ----
    // Handles a CLAP_EVENT_PARAM_VALUE (returns true); any other event returns false. [audio]
    bool paramEvent(const clap_event_header_t* e);
    // Render up to each event, apply host parameters directly and pass other
    // events to handle(event) at their exact frame in input order. [audio]
    template <const auto& Params, class Render, class Handle>
    void slices(const clap_process_t* p, Render&& render, Handle&& handle);

    // Sets every parameter at once, e.g. from a bundled preset [main]. Values are clamped to their ranges.
    void setAllFromMain(const double* values);

    // Read the same audio-thread snapshot for reset and change detection.
    double appliedValue(uint32_t i) const { return applied_[i]; }
    const clap_host_t* host_;
    const clap_host_params_t* hostParams_ = nullptr;
    const clap_host_preset_load_t* hostPresetLoad_ = nullptr;
    const sixteen_host_screen_t* hostScreen_ = nullptr;
    double sampleRate_ = 44100;
    bool active_ = false; // between activate and deactivate [main]

  private:
    int findParam(clap_id id) const;
    void syncParams();
    uint8_t queuedGestures_[2]{}; // [main] one-based parameter indices, at most both axes of a pad
    // One bit per six parameters. A preset only incurs audio-thread work
    // for groups that changed. Fast host events are already applied.
    static_assert(kMaxParams <= 32 * 6 && std::atomic<uint32_t>::is_always_lock_free);
    std::atomic<uint32_t> editsPending_{0};
    bool sendScreenEdits(const clap_output_events_t* out); // false if the host ran out of room
    void supersedePending(const clap_input_events_t* in, uint32_t stop);
    void setFromHost(uint32_t index, double value);
    double clamp(uint32_t index, double value) const;
    bool saveState(const clap_ostream_t* stream) const;
    bool loadState(const clap_istream_t* stream);

    // One slot per CLAP output. A partial flush resumes at the first unaccepted event.
    struct ScreenEdit
    {
        double value;
        uint32_t patch;
        uint16_t type;
        uint8_t index;
    };
    static constexpr uint32_t kQueueSize = 256;
    std::atomic<uint32_t> queueWrite_{0}, queueRead_{0};
    std::atomic<uint32_t> patch_{0};
    bool sentBegin_[kMaxParams]{}; // consumer only, including across partial flushes
    std::atomic<bool> rescanAfterDrain_{false};
    ScreenEdit queue_[kQueueSize];

    const PluginDef& def_;
    std::atomic<double> values_[kMaxParams];
    double applied_[kMaxParams]; // what the audio side has seen; [audio] (or [main] while not active)
    std::atomic<bool> redrawAsked_{false};
    clap_plugin_t plugin_;

    friend struct Glue;
};

template <const auto& Params, class Render, class Handle>
void PluginBase::slices(const clap_process_t* p, Render&& render, Handle&& handle)
{
    // Check the one-based id layout once at compile time. Repeated step
    // locks then need only a bounds check, even for an unknown host id.
    static_assert([] {
        for (uint32_t i = 0; i < paramCountOf(Params); ++i)
            if (Params[i].id != i + 1)
                return false;
        return true;
    }(), "Audio parameter ids must follow their table order");
    const uint32_t frames = p->frames_count;
    const auto* input = p->in_events;
    const uint32_t count = input ? input->size(input) : 0;
    // A sustained note usually arrives without events. Keep its two
    // output pointers and frame count out of the event loop.
    if (!count)
    {
        if (frames)
            render(0, frames);
        return;
    }
    uint32_t frame = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* e = input->get(input, i);
        // Repeated step locks do not restart a ramp. Keep the host write, but leave the
        // render span intact. Compare only after handling every preceding event in order.
        int index = -1;
        if (e->space_id == CLAP_CORE_EVENT_SPACE_ID && e->type == CLAP_EVENT_PARAM_VALUE)
        {
            const auto* v = reinterpret_cast<const clap_event_param_value_t*>(e);
            const uint32_t slot = v->param_id - 1;
            if (slot >= paramCountOf(Params))
                continue;
            index = static_cast<int>(slot);
            if (v->value == applied_[index])
            {
                values_[index].store(v->value, std::memory_order_relaxed);
                continue;
            }
        }
        const uint32_t end = std::min(e->time, frames);
        if (end > frame)
        {
            render(frame, end);
            frame = end;
        }
        // Use the resolved index only after rendering up to the event.
        if (index >= 0)
            setFromHost(static_cast<uint32_t>(index), reinterpret_cast<const clap_event_param_value_t*>(e)->value);
        else
            handle(e);
    }
    if (frame < frames)
        render(frame, frames);
}

} // namespace kerf
