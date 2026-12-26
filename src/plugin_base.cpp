// SPDX-License-Identifier: MIT
#include "plugin_base.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace kerf
{

void installGlue(clap_plugin_t& p); // the CLAP entry points, at the end of this file

PluginBase::PluginBase(const clap_host_t* host, const PluginDef& def) : host_(host), def_(def)
{
    for (uint32_t i = 0; i < def_.paramCount; ++i)
    {
        values_[i].store(def_.params[i].def);
        applied_[i] = def_.params[i].def;
    }
    plugin_ = {};
    plugin_.desc = def_.descriptor;
    plugin_.plugin_data = this;
    installGlue(plugin_);
}

int PluginBase::findParam(clap_id id) const
{
    for (uint32_t i = 0; i < def_.paramCount; ++i)
        if (def_.params[i].id == id)
            return static_cast<int>(i);
    return -1;
}

double PluginBase::clamp(uint32_t index, double v) const
{
    const ParamInfo& p = def_.params[index];
    // Ordered bounds also reject NaN and infinities. The usual host edit needs
    // no separate finiteness test, even for next-note changes from the panel.
    if (!(v >= p.min && v <= p.max))
    {
        if (!std::isfinite(v))
            return p.def;
        v = v < p.min ? p.min : p.max;
    }
    return (p.flags & CLAP_PARAM_IS_STEPPED) ? std::round(v) : v;
}

void PluginBase::setFromHost(uint32_t index, double v)
{
    v = clamp(index, v);
    const double shown = values_[index].exchange(v, std::memory_order_relaxed);
    if (applied_[index] != v)
    {
        applied_[index] = v;
        onParamChanged(index, v);
    }
    else if (shown != v)
        screenChanged(); // back from an edit that the sound never had
}

void PluginBase::syncParams()
{
    // An edit racing this exchange leaves its bit set for the next call.
    uint32_t pending = editsPending_.exchange(0, std::memory_order_acquire);
    while (pending)
    {
        const uint32_t start = 6u * __builtin_ctz(pending);
        pending &= pending - 1;
        const uint32_t stop = std::min(def_.paramCount, start + 6);
        for (uint32_t i = start; i < stop; ++i)
        {
            const double v = values_[i].load(std::memory_order_relaxed);
            if (v != applied_[i])
            {
                applied_[i] = v;
                onParamChanged(i, v);
            }
        }
    }
}

bool PluginBase::paramEvent(const clap_event_header_t* e)
{
    if (e->space_id != CLAP_CORE_EVENT_SPACE_ID || e->type != CLAP_EVENT_PARAM_VALUE)
        return false;
    const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(e);
    // A value with a note id, key or channel would be per-note automation; these parameters have none (no
    // CLAP_PARAM_IS_AUTOMATABLE_PER_* flag), so every value applies to the whole plug-in.
    const int i = indexOf(ev->param_id);
    if (i >= 0)
        setFromHost(static_cast<uint32_t>(i), ev->value);
    return true;
}

void PluginBase::setAllFromMain(const double* values)
{
    endScreenGesture();
    patch_.fetch_add(1, std::memory_order_release);
    uint32_t changed = 0;
    for (uint32_t i = 0; i < def_.paramCount; ++i)
    {
        const double next = clamp(i, values[i]);
        if (next != values_[i].exchange(next, std::memory_order_relaxed))
            changed |= 1u << (i / 6);
    }
    editsPending_.fetch_or(changed, std::memory_order_release);
    onPatch();
    screenChanged();
}

namespace
{
const clap_host_remote_controls_t* remoteControls(const clap_host_t* host)
{
    auto* ext = host->get_extension(host, CLAP_EXT_REMOTE_CONTROLS);
    if (!ext)
        ext = host->get_extension(host, CLAP_EXT_REMOTE_CONTROLS_COMPAT);
    return static_cast<const clap_host_remote_controls_t*>(ext);
}
} // namespace

void PluginBase::pagesChanged() const
{
    auto* pages = remoteControls(host_);
    if (pages && pages->changed)
        pages->changed(host_);
}

void PluginBase::suggestPage(uint32_t index) const
{
    auto* pages = remoteControls(host_);
    if (pages && pages->suggest_page && index < def_.pageCount)
        pages->suggest_page(host_, index); // page_id is the index in Glue::page
}

void PluginBase::editFromScreen(uint32_t index, double v, Gesture gesture)
{
    v = clamp(index, v);
    const bool changed = value(index) != v;
    values_[index].store(v, std::memory_order_relaxed); // heard from the next block on, shown at once
    editsPending_.fetch_or(1u << (index / 6), std::memory_order_release);
    uint32_t w = queueWrite_.load(std::memory_order_relaxed);
    // Each open axis needs room for its final value and END, even after a long drag.
    const uint32_t free = kQueueSize - (w - queueRead_.load(std::memory_order_acquire));
    const uint32_t reserved = 2 * ((queuedGestures_[0] != 0) + (queuedGestures_[1] != 0));
    const auto key = static_cast<uint8_t>(index + 1);
    bool report = free >= reserved + 3; // a single tap
    if (gesture == Gesture::Begin)
    {
        report = reserved < 4 && free >= reserved + 4;
        if (report)
            queuedGestures_[queuedGestures_[0] ? 1 : 0] = key;
    }
    else if (gesture == Gesture::End || gesture == Gesture::None)
    {
        auto& slot = queuedGestures_[queuedGestures_[0] == key ? 0 : 1];
        report = slot == key && (gesture == Gesture::End || free > reserved);
        if (report && gesture == Gesture::End)
            slot = 0;
    }
    if (report)
    {
        const auto patch = patch_.load(std::memory_order_relaxed);
        const auto enqueue = [&](uint16_t type) {
            queue_[w++ % kQueueSize] = {v, patch, type, static_cast<uint8_t>(index)};
        };
        if (gesture == Gesture::Begin || gesture == Gesture::Single)
            enqueue(CLAP_EVENT_PARAM_GESTURE_BEGIN);
        enqueue(CLAP_EVENT_PARAM_VALUE);
        if (gesture == Gesture::End || gesture == Gesture::Single)
            enqueue(CLAP_EVENT_PARAM_GESTURE_END);
        queueWrite_.store(w, std::memory_order_release);
    }
    else if (gesture != Gesture::None)
    {
        // A backlog of independent taps can exceed even the reserved space.
        // Refresh the host cache once it has processed the older reports.
        rescanAfterDrain_.store(true, std::memory_order_release);
        if (host_->request_callback)
            host_->request_callback(host_);
    }
    // DriftOS saves the plug-in state when it is marked dirty. A touch edit
    // can arrive entirely through the screen extension, bypassing host controls.
    if (changed)
    {
        auto* state = static_cast<const clap_host_state_t*>(host_->get_extension(host_, CLAP_EXT_STATE));
        if (state && state->mark_dirty)
            state->mark_dirty(host_);
    }
    if (hostParams_ && hostParams_->request_flush)
        hostParams_->request_flush(host_); // the host then calls process or flush, which sends the queue
    // flush does not apply the value to the sound: a sleeping plug-in would hear it only at its next wake, and glide
    // to it then. Ask to process now, so it sounds as if the plug-in had never slept (SPEC 11.6). Any thread (CLAP).
    if (active_ && host_->request_process)
        host_->request_process(host_);
}

bool PluginBase::sendScreenEdits(const clap_output_events_t* out)
{
    uint32_t r = queueRead_.load(std::memory_order_relaxed);
    const uint32_t w = queueWrite_.load(std::memory_order_acquire);
    if (r == w)
        return true;

    // All points in a flush have the same timestamp. Keep the latest value
    // per axis within each contact, without merging separate taps or drags.
    bool skip[kQueueSize];
    if (w - r > 2)
    {
        bool seen[kMaxParams]{};
        for (uint32_t i = w; i != r;)
        {
            const auto slot = --i % kQueueSize;
            const ScreenEdit& edit = queue_[slot];
            const bool value = edit.type == CLAP_EVENT_PARAM_VALUE;
            skip[slot] = value && seen[edit.index];
            seen[edit.index] = value;
        }
    }
    const bool compact = w - r > 2;
    for (; r != w; ++r)
    {
        const auto slot = r % kQueueSize;
        const ScreenEdit& edit = queue_[slot];
        if (edit.type == UINT16_MAX || (compact && skip[slot]))
            continue;
        // Once the patch changes, only complete gestures the host already saw.
        const bool end = edit.type == CLAP_EVENT_PARAM_GESTURE_END;
        if (end ? ! sentBegin_[edit.index] : edit.patch != patch_.load(std::memory_order_acquire))
            continue;
        const clap_id id = def_.params[edit.index].id;
        if (edit.type == CLAP_EVENT_PARAM_VALUE)
        {
            clap_event_param_value_t v{};
            v.header = {sizeof v, 0, CLAP_CORE_EVENT_SPACE_ID, edit.type, 0};
            v.param_id = id;
            v.note_id = v.port_index = v.channel = v.key = -1;
            v.value = edit.value;
            if (! out || ! out->try_push(out, &v.header))
                break;
        }
        else
        {
            clap_event_param_gesture_t g{};
            g.header = {sizeof g, 0, CLAP_CORE_EVENT_SPACE_ID, edit.type, 0};
            g.param_id = id;
            if (! out || ! out->try_push(out, &g.header))
                break;
            sentBegin_[edit.index] = ! end;
        }
    }
    queueRead_.store(r, std::memory_order_release);
    if (r == w && rescanAfterDrain_.load(std::memory_order_acquire) && host_->request_callback)
        host_->request_callback(host_);
    return r == w;
}

// If a flush or process output filled up, the host can still change a
// parameter before the retry. Keep gesture boundaries balanced, but never
// replay the older value after that edit. Only the consumer owns [read,stop).
void PluginBase::supersedePending(const clap_input_events_t* in, uint32_t stop)
{
    if (!in)
        return;
    const uint32_t count = in->size(in);
    if (!count)
        return;
    bool changed[kMaxParams]{};
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* h = in->get(in, i);
        if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE)
        {
            const int index = indexOf(reinterpret_cast<const clap_event_param_value_t*>(h)->param_id);
            if (index >= 0)
                changed[index] = true;
        }
    }
    for (uint32_t i = queueRead_.load(std::memory_order_relaxed); i != stop; ++i)
    {
        auto& edit = queue_[i % kQueueSize];
        if (edit.type == CLAP_EVENT_PARAM_VALUE && changed[edit.index])
            edit.type = UINT16_MAX;
    }
}

// The flag and the values it is about are different atomics. The two fences make sure that either render reads the
// new value, or the change finds the flag cleared and asks again; without them, an ARM processor may let both miss,
// and the page keeps showing the old value.
void PluginBase::screenChanged()
{
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (hostScreen_ && ! redrawAsked_.exchange(true, std::memory_order_relaxed))
        hostScreen_->request_redraw(host_);
}

void PluginBase::screenRendered()
{
    redrawAsked_.store(false, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

// ---- The saved state (clap.state) ------------------------------------------------------------------------------
//
// [version: 1 byte] [count: 2 bytes] then count records of [parameter id: 4 bytes] [value: 8 bytes, IEEE double],
// little-endian. Each value is stored with its id, so a later version that adds parameters still reads old states:
// the new parameters keep their defaults and unknown ids are skipped.

namespace
{
void put(uint8_t*& p, uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        *p++ = static_cast<uint8_t>(v >> (8 * i));
}
uint64_t get(const uint8_t*& p, int bytes)
{
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i)
        v |= static_cast<uint64_t>(*p++) << (8 * i);
    return v;
}
constexpr uint32_t kMaxRecords = 256;
} // namespace

bool PluginBase::saveState(const clap_ostream_t* stream) const
{
    uint8_t bytes[3 + kMaxParams * 12];
    uint8_t* p = bytes;
    put(p, def_.stateVersion, 1);
    put(p, def_.paramCount, 2);
    for (uint32_t i = 0; i < def_.paramCount; ++i)
    {
        const double v = value(i);
        uint64_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        put(p, def_.params[i].id, 4);
        put(p, bits, 8);
    }
    // A stream may take fewer bytes than offered (CLAP stream.h): write until everything is taken.
    const uint8_t* at = bytes;
    while (at < p)
    {
        const int64_t n = stream->write(stream, at, static_cast<uint64_t>(p - at));
        if (n <= 0)
            return false;
        at += n;
    }
    return true;
}

bool PluginBase::loadState(const clap_istream_t* stream)
{
    uint8_t bytes[3 + kMaxRecords * 12];
    uint64_t size = 0;
    for (;;) // a stream may also return fewer bytes than asked: read until it reports the end (0)
    {
        if (size == sizeof bytes)
            return false; // larger than any state this plug-in writes
        const int64_t n = stream->read(stream, bytes + size, sizeof bytes - size);
        if (n < 0)
            return false;
        if (n == 0)
            break;
        size += static_cast<uint64_t>(n);
    }
    const uint8_t* p = bytes;
    if (size < 3)
        return false;
    const auto version = static_cast<uint8_t>(get(p, 1));
    const auto count = static_cast<uint32_t>(get(p, 2));
    if (version == 0 || version > def_.stateVersion || size != 3 + count * 12ull)
        return false; // written by a newer version of the plug-in, or damaged: refuse it rather than guess
    double values[kMaxParams];
    for (uint32_t i = 0; i < def_.paramCount; ++i)
        values[i] = def_.params[i].def;
    for (uint32_t r = 0; r < count; ++r)
    {
        const auto id = static_cast<clap_id>(get(p, 4));
        const uint64_t bits = get(p, 8);
        double v;
        std::memcpy(&v, &bits, sizeof v);
        const int i = indexOf(id);
        if (i >= 0 && std::isfinite(v))
            values[i] = v;
    }
    if (version < def_.stateVersion)
        upgradeState(version, values);
    setAllFromMain(values); // all or nothing: nothing was applied before this point
    return true;
}

// ---- The CLAP entry points: static functions that forward to the object ----------------------------------------

struct Glue
{
    static PluginBase& self(const clap_plugin_t* p) { return *PluginBase::from(p); }

    // clap_plugin_t
    static bool init(const clap_plugin_t* p)
    {
        auto& s = self(p);
        // Host extensions are asked for here, on the main thread. A plug-in may rely on clap.log and clap.params at
        // most; this one also works when any of these is missing (SPEC 14.2).
        const clap_host_t* h = s.host_;
        s.hostParams_ = static_cast<const clap_host_params_t*>(h->get_extension(h, CLAP_EXT_PARAMS));
        s.hostPresetLoad_ = static_cast<const clap_host_preset_load_t*>(h->get_extension(h, CLAP_EXT_PRESET_LOAD));
        if (! s.hostPresetLoad_)
            s.hostPresetLoad_ =
                static_cast<const clap_host_preset_load_t*>(h->get_extension(h, CLAP_EXT_PRESET_LOAD_COMPAT));
        const auto* screen = static_cast<const sixteen_host_screen_t*>(h->get_extension(h, SIXTEEN_EXT_SCREEN_HOST));
        if (screen && screen->struct_size >= sizeof(sixteen_host_screen_t) && screen->request_redraw)
            s.hostScreen_ = screen;
        return true;
    }
    static void destroy(const clap_plugin_t* p) { delete &self(p); }
    static bool activate(const clap_plugin_t* p, double rate, uint32_t minFrames, uint32_t maxFrames)
    {
        auto& s = self(p);
        s.sampleRate_ = rate;
        s.editsPending_.store(0, std::memory_order_relaxed); // onReset reads the entire patch below
        for (uint32_t i = 0; i < s.def_.paramCount; ++i)
            s.applied_[i] = s.value(i);
        s.active_ = s.onActivate(rate);
        return s.active_;
    }
    static void deactivate(const clap_plugin_t* p) { self(p).active_ = false; }
    static bool startProcessing(const clap_plugin_t*) { return true; }
    static void stopProcessing(const clap_plugin_t*) {}
    static void reset(const clap_plugin_t* p)
    {
        auto& s = self(p);
        s.editsPending_.exchange(0, std::memory_order_acquire);
        for (uint32_t i = 0; i < s.def_.paramCount; ++i)
            s.applied_[i] = s.value(i);
        s.onReset();
    }
    static clap_process_status process(const clap_plugin_t* p, const clap_process_t* pr)
    {
        auto& s = self(p);
        // Most callbacks have no screen or preset edits pending. Keep the
        // queue drain and parameter scan off that path.
        if (s.queueRead_.load(std::memory_order_relaxed) != s.queueWrite_.load(std::memory_order_acquire))
            return processEdits(s, pr);
        if (s.editsPending_.load(std::memory_order_relaxed))
            return processPreset(s, pr);
        return s.onProcess(pr);
    }

#if defined(__GNUC__)
    __attribute__((noinline))
#endif
    static clap_process_status processPreset(PluginBase& s, const clap_process_t* pr)
    {
        s.syncParams();
        return s.onProcess(pr);
    }

#if defined(__GNUC__)
    __attribute__((noinline))
#endif
    static clap_process_status processEdits(PluginBase& s, const clap_process_t* pr)
    {
        const bool sent = s.sendScreenEdits(pr->out_events);
        if (!sent)
            s.supersedePending(pr->in_events, s.queueWrite_.load(std::memory_order_acquire));
        if (s.editsPending_.load(std::memory_order_relaxed))
            s.syncParams();
        const auto result = s.onProcess(pr);
        return ! sent && result == CLAP_PROCESS_SLEEP ? CLAP_PROCESS_CONTINUE : result;
    }
    static const void* getExtension(const clap_plugin_t* p, const char* id);
    static void onMainThread(const clap_plugin_t* p)
    {
        auto& s = self(p);
        if (! s.hostParams_)
            return;
        if (s.queueRead_.load(std::memory_order_acquire) != s.queueWrite_.load(std::memory_order_relaxed))
        {
            if (s.hostParams_->request_flush)
                s.hostParams_->request_flush(s.host_);
        }
        else if (s.rescanAfterDrain_.exchange(false, std::memory_order_acquire) && s.hostParams_->rescan)
            s.hostParams_->rescan(s.host_, CLAP_PARAM_RESCAN_VALUES);
    }

    // clap.params
    static uint32_t paramCount(const clap_plugin_t* p) { return self(p).def_.paramCount; }
    static bool paramInfo(const clap_plugin_t* p, uint32_t index, clap_param_info_t* info)
    {
        const auto& s = self(p);
        if (index >= s.def_.paramCount)
            return false;
        const ParamInfo& d = s.def_.params[index];
        *info = {};
        info->id = d.id;
        info->flags = d.flags;
        std::snprintf(info->name, sizeof info->name, "%s", d.name);
        info->min_value = d.min;
        info->max_value = d.max;
        info->default_value = s.def_.resetValue ? s.def_.resetValue(d.id, d.def) : d.def;
        return true;
    }
    static bool paramValue(const clap_plugin_t* p, clap_id id, double* out)
    {
        const int i = self(p).indexOf(id);
        if (i < 0)
            return false;
        *out = self(p).value(static_cast<uint32_t>(i));
        return true;
    }
    static bool valueToText(const clap_plugin_t* p, clap_id id, double v, char* out, uint32_t size)
    {
        const int i = self(p).indexOf(id);
        if (i < 0 || size == 0)
            return false;
        const ParamInfo& d = self(p).def_.params[i];
        if (d.toText)
            d.toText(v, out, size);
        else
            std::snprintf(out, size, "%g", v);
        return true;
    }
    static bool textToValue(const clap_plugin_t* p, clap_id id, const char* text, double* out)
    {
        const int i = self(p).indexOf(id);
        if (i < 0)
            return false;
        const ParamInfo& d = self(p).def_.params[i];
        double v = 0;
        if (d.fromText)
        {
            if (! d.fromText(text, &v))
                return false;
        }
        else
        {
            char* end = nullptr;
            v = std::strtod(text, &end);
            if (end == text)
                return false;
        }
        *out = self(p).clamp(static_cast<uint32_t>(i), v);
        return true;
    }
    // [audio] while active, [main] while not (SPEC 10, Threads and lifecycle): parameter edits outside process.
    static void flush(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t* out)
    {
        auto& s = self(p);
        // Queued panel reports go out BEFORE this flush's host values are applied, so a stale panel value can
        // never be told after (and win over) the host's newer same-flush value for that parameter. The engine
        // ends on the host's value either way; only the report order changes.
        const bool sent = s.sendScreenEdits(out);
        if (!sent)
            s.supersedePending(in, s.queueWrite_.load(std::memory_order_acquire));
        const uint32_t n = in ? in->size(in) : 0;
        for (uint32_t i = 0; i < n; ++i)
            s.paramEvent(in->get(in, i));
        // request_flush itself may not be called from the audio thread.
        if (! sent && s.host_->request_callback)
            s.host_->request_callback(s.host_);
    }

    // clap.state
    static bool stateSave(const clap_plugin_t* p, const clap_ostream_t* st) { return self(p).saveState(st); }
    static bool stateLoad(const clap_plugin_t* p, const clap_istream_t* st) { return self(p).loadState(st); }

    // clap.remote-controls
    static uint32_t pageCount(const clap_plugin_t* p) { return self(p).def_.pageCount; }
    static bool page(const clap_plugin_t* p, uint32_t index, clap_remote_controls_page_t* out)
    {
        const auto& s = self(p);
        if (index >= s.def_.pageCount)
            return false;
        *out = {};
        out->page_id = index;
        std::snprintf(out->page_name, sizeof out->page_name, "%s", s.def_.pages[index].name);
        for (uint32_t k = 0; k < CLAP_REMOTE_CONTROLS_COUNT; ++k)
            out->param_ids[k] = s.encoder(index, k);
        return true;
    }

    // clap.audio-ports: an instrument has one main stereo output; an effect also one main stereo input, which the
    // host may give as the same buffer as the output ("in place").
    static uint32_t portCount(const clap_plugin_t* p, bool input) { return input ? (self(p).def_.effect ? 1 : 0) : 1; }
    static bool port(const clap_plugin_t* p, uint32_t index, bool input, clap_audio_port_info_t* info)
    {
        if (index != 0 || (input && ! self(p).def_.effect))
            return false;
        *info = {};
        info->id = 0;
        std::snprintf(info->name, sizeof info->name, "%s", input ? "Input" : "Output");
        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
        info->channel_count = 2;
        info->port_type = CLAP_PORT_STEREO;
        info->in_place_pair = self(p).def_.effect ? 0 : CLAP_INVALID_ID;
        return true;
    }
};

namespace
{
const clap_plugin_params_t kParams = {Glue::paramCount, Glue::paramInfo, Glue::paramValue,
                                      Glue::valueToText, Glue::textToValue, Glue::flush};
const clap_plugin_state_t kState = {Glue::stateSave, Glue::stateLoad};
const clap_plugin_remote_controls_t kRemoteControls = {Glue::pageCount, Glue::page};
const clap_plugin_audio_ports_t kAudioPorts = {Glue::portCount, Glue::port};
} // namespace

const void* Glue::getExtension(const clap_plugin_t* p, const char* id)
{
    if (! std::strcmp(id, CLAP_EXT_PARAMS))
        return &kParams;
    if (! std::strcmp(id, CLAP_EXT_STATE))
        return &kState;
    if (! std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS) || ! std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS_COMPAT))
        return &kRemoteControls;
    if (! std::strcmp(id, CLAP_EXT_AUDIO_PORTS))
        return &kAudioPorts;
    return self(p).onExtension(id);
}

void installGlue(clap_plugin_t& p)
{
    p.init = Glue::init;
    p.destroy = Glue::destroy;
    p.activate = Glue::activate;
    p.deactivate = Glue::deactivate;
    p.start_processing = Glue::startProcessing;
    p.stop_processing = Glue::stopProcessing;
    p.reset = Glue::reset;
    p.process = Glue::process;
    p.get_extension = Glue::getExtension;
    p.on_main_thread = Glue::onMainThread;
}

} // namespace kerf
