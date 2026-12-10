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
};

constexpr uint32_t kMaxParams = 32;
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
    int indexOf(clap_id id) const;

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
    virtual clap_process_status onProcess(const clap_process_t* p) = 0; // [audio]
    virtual const void* onExtension(const char* id) { return nullptr; }
    // A parameter's value changed (from the host or the main thread). [audio], or [main] while not active.
    virtual void onParamChanged(uint32_t index, double value) {}
    // Called after a state of an older version was read, to convert its values. [main]
    virtual void upgradeState(uint8_t fromVersion, double* values) {}

    // ---- Helpers for onProcess ----
    // Handles a CLAP_EVENT_PARAM_VALUE (returns true); any other event returns false. [audio]
    bool paramEvent(const clap_event_header_t* e);
    // Runs render(from, to) for each stretch of frames between events and handle(event) for each event at its frame,
    // in time order. This is how a plug-in times everything by frames rather than by blocks. [audio]
    template <class Render, class Handle> static void slices(const clap_process_t* p, Render&& render, Handle&& handle);

    // Sets every parameter at once, e.g. from a bundled preset [main]. Values are clamped to their ranges.
    void setAllFromMain(const double* values);

    const clap_host_t* host_;
    const clap_host_params_t* hostParams_ = nullptr;
    const clap_host_preset_load_t* hostPresetLoad_ = nullptr;
    const sixteen_host_screen_t* hostScreen_ = nullptr;
    double sampleRate_ = 44100;
    bool active_ = false; // between activate and deactivate [main]

  private:
    void syncParams();                                    // [audio] picks up values the main thread set
    void sendScreenEdits(const clap_output_events_t* out); // [audio] reports the screen's edits to the host
    void setFromHost(uint32_t index, double value);
    double clamp(uint32_t index, double value) const;
    bool saveState(const clap_ostream_t* stream) const;
    bool loadState(const clap_istream_t* stream);

    // The screen's edits on their way to the host: a single-producer (main), single-consumer (audio) ring.
    struct ScreenEdit
    {
        clap_id id;
        double value;
        Gesture gesture;
    };
    static constexpr uint32_t kQueueSize = 256;
    ScreenEdit queue_[kQueueSize];
    std::atomic<uint32_t> queueWrite_{0}, queueRead_{0};

    const PluginDef& def_;
    std::atomic<double> values_[kMaxParams];
    double applied_[kMaxParams]; // what the audio side has seen; [audio] (or [main] while not active)
    std::atomic<bool> redrawAsked_{false};
    clap_plugin_t plugin_;

    friend struct Glue;
};

template <class Render, class Handle> void PluginBase::slices(const clap_process_t* p, Render&& render, Handle&& handle)
{
    const uint32_t frames = p->frames_count;
    const uint32_t count = p->in_events ? p->in_events->size(p->in_events) : 0;
    uint32_t frame = 0, next = 0;
    for (;;)
    {
        // Every event due at this frame (or, at the end of the block, any left over).
        while (next < count)
        {
            const clap_event_header_t* e = p->in_events->get(p->in_events, next);
            if (e->time > frame && frame < frames)
                break;
            handle(e);
            ++next;
        }
        if (frame >= frames)
            return;
        uint32_t end = frames;
        if (next < count)
            end = std::min(end, p->in_events->get(p->in_events, next)->time);
        render(frame, end);
        frame = end;
    }
}

} // namespace kerf
