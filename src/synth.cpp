// SPDX-License-Identifier: MIT
#include "synth.h"

#include "plugins.h"
#include "units.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace kerf
{
namespace
{

constexpr uint32_t kAuto = CLAP_PARAM_IS_AUTOMATABLE;
constexpr uint32_t kEnum = kAuto | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM;
constexpr clap_id kNone = CLAP_INVALID_ID;

int choice(double v, int count)
{
    int i = static_cast<int>(std::lround(v));
    if (i < 0)
        i = 0;
    if (i >= count)
        i = count - 1;
    return i;
}

void waveText(double v, char* out, uint32_t size)
{
    static const char* names[] = {"Saw", "Square", "Triangle"};
    std::snprintf(out, size, "%s", names[choice(v, 3)]);
}
bool waveFromText(const char* text, double* out)
{
    if (text[0] == 's' || text[0] == 'S')
    {
        *out = (text[1] == 'q' || text[1] == 'Q') ? 1 : 0;
        return true;
    }
    if (text[0] == 't' || text[0] == 'T')
    {
        *out = 2;
        return true;
    }
    char* end = nullptr;
    *out = std::strtod(text, &end);
    return end != text;
}

void modeText(double v, char* out, uint32_t size)
{
    static const char* names[] = {"Low pass", "Band pass", "High pass", "Notch"};
    std::snprintf(out, size, "%s", names[choice(v, 4)]);
}
bool modeFromText(const char* text, double* out)
{
    switch (text[0])
    {
    case 'l':
    case 'L':
        *out = 0;
        return true;
    case 'b':
    case 'B':
        *out = 1;
        return true;
    case 'h':
    case 'H':
        *out = 2;
        return true;
    case 'n':
    case 'N':
        *out = 3;
        return true;
    default:
        break;
    }
    char* end = nullptr;
    *out = std::strtod(text, &end);
    return end != text;
}

void syncText(double v, char* out, uint32_t size)
{
    static const char* names[] = {"Free", "Beat", "1/8", "1/16"};
    std::snprintf(out, size, "%s", names[choice(v, 4)]);
}
bool syncFromText(const char* text, double* out)
{
    if (text[0] == 'f' || text[0] == 'F')
    {
        *out = 0;
        return true;
    }
    if (text[0] == 'b' || text[0] == 'B')
    {
        *out = 1;
        return true;
    }
    if (text[0] == '1' && text[1] == '/' && text[2] == '8')
    {
        *out = 2;
        return true;
    }
    if (text[0] == '1' && text[1] == '/' && text[2] == '1')
    {
        *out = 3;
        return true;
    }
    char* end = nullptr;
    *out = std::strtod(text, &end);
    return end != text;
}

void semiText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%+.2f st", v);
}
bool numberFromText(const char* text, double* out)
{
    char* end = nullptr;
    *out = std::strtod(text, &end);
    return end != text && std::isfinite(*out);
}

void bipolarText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%+.0f %%", v * 100);
}
bool bipolarFromText(const char* text, double* out)
{
    double p;
    if (! numberFromText(text, &p))
        return false;
    *out = p / 100;
    return true;
}

void octText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%.2f oct", v);
}

void driveText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%.2fx", 1.0 + 5.0 * v);
}
bool driveFromText(const char* text, double* out)
{
    double g;
    if (! numberFromText(text, &g))
        return false;
    *out = g > 1.0 ? (g - 1.0) / 5.0 : g;
    return true;
}

void pulseText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%.0f %%", (0.05 + 0.9 * v) * 100);
}
bool pulseFromText(const char* text, double* out)
{
    double shown;
    if (! numberFromText(text, &shown))
        return false;
    *out = (shown / 100.0 - 0.05) / 0.9;
    return true;
}

void glideText(double v, char* out, uint32_t size)
{
    if (v <= 0)
        std::snprintf(out, size, "Off");
    else
        units::timeText(v, out, size);
}
bool glideFromText(const char* text, double* out)
{
    if (text[0] == 'o' || text[0] == 'O')
    {
        *out = 0;
        return true;
    }
    return units::timeFromText(text, out);
}

void lfoText(double v, char* out, uint32_t size)
{
    const double hz = 0.05 * std::exp2(v * 8.64385618977);
    if (hz >= 10)
        std::snprintf(out, size, "%.1f Hz", hz);
    else
        std::snprintf(out, size, "%.2f Hz", hz);
}
bool lfoFromText(const char* text, double* out)
{
    double hz;
    if (! numberFromText(text, &hz) || hz <= 0)
        return false;
    *out = std::log(hz / 0.05) / std::log(400.0);
    return true;
}

const ParamInfo kSynthParams[kSynthParamCount] = {
    {kOsc1, "Osc 1", 0, 2, 0, kEnum, waveText, waveFromText},
    {kOsc2, "Osc 2", 0, 2, 0, kEnum, waveText, waveFromText},
    {kDetune, "Detune", -12, 12, 0.07, kAuto, semiText, numberFromText},
    {kCutoff, "Cutoff", 0, 1, 0.58, kAuto, units::hzText, units::hzFromText},
    {kResonance, "Resonance", 0, 1, 0.2, kAuto, units::percentText, units::percentFromText},
    {kLevel, "Level", -48, 6, -12, kAuto, units::dbText, nullptr},
    {kMix1, "Osc 1 mix", 0, 1, 0.85, kAuto, units::percentText, units::percentFromText},
    {kMix2, "Osc 2 mix", 0, 1, 0.45, kAuto, units::percentText, units::percentFromText},
    {kSub, "Sub", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kNoise, "Noise", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kDrive, "Drive", 0, 1, 0, kAuto, driveText, driveFromText},
    {kMode, "Filter", 0, 3, 0, kEnum, modeText, modeFromText},
    {kAttack, "Attack", 0, 1, 0.08, kAuto, units::timeText, units::timeFromText},
    {kDecay, "Decay", 0, 1, 0.4, kAuto, units::timeText, units::timeFromText},
    {kSustain, "Sustain", 0, 1, 0.65, kAuto, units::percentText, units::percentFromText},
    {kRelease, "Release", 0, 1, 0.38, kAuto, units::timeText, units::timeFromText},
    {kFilterEnv, "Filter env", -1, 1, 0.35, kAuto, bipolarText, bipolarFromText},
    {kKeyTrack, "Key track", 0, 1, 0.35, kAuto, units::percentText, units::percentFromText},
    {kGlide, "Glide", 0, 1, 0, kAuto, glideText, glideFromText},
    {kLfoRate, "LFO rate", 0, 1, 0.3, kAuto, lfoText, lfoFromText},
    {kLfoPitch, "LFO pitch", 0, 2, 0.08, kAuto, semiText, numberFromText},
    {kLfoFilter, "LFO filter", 0, 4, 0, kAuto, octText, numberFromText},
    {kPulse, "Pulse width", 0, 1, 0.5, kAuto, pulseText, pulseFromText},
    {kLfoSync, "LFO sync", 0, 3, 0, kEnum, syncText, syncFromText},
};

const RemotePage kSynthPages[] = {
    {"Sound", {kOsc1, kOsc2, kDetune, kCutoff, kResonance, kLevel, kNone, kNone}},
    {"Mix", {kMix1, kMix2, kSub, kNoise, kDrive, kMode, kNone, kNone}},
    {"Envelope", {kAttack, kDecay, kSustain, kRelease, kFilterEnv, kKeyTrack, kNone, kNone}},
    {"Motion", {kGlide, kLfoRate, kLfoPitch, kLfoFilter, kPulse, kLfoSync, kNone, kNone}},
};

const char* const kSynthFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER,
                                      CLAP_PLUGIN_FEATURE_STEREO, nullptr};

bool held(uint32_t stage)
{
    return stage == kEnvAttack || stage == kEnvDecay || stage == kEnvSustain;
}

bool matches(const VoiceId& id, uint32_t stage, int port, int channel, int key, int noteId)
{
    if (stage == kEnvOff)
        return false;
    if (port >= 0 && id.port != port)
        return false;
    if (channel >= 0 && id.channel != channel)
        return false;
    if (key >= 0 && id.key != key)
        return false;
    if (noteId >= 0 && id.noteId != noteId)
        return false;
    return true;
}

} // namespace

const clap_plugin_descriptor_t kSynthDescriptor = {
    CLAP_VERSION_INIT,
    "com.hdslave.kerf",
    "hdslave Kerf",
    "hdslave",
    "",
    "",
    "",
    "0.1.0",
    "Monophonic subtractive synthesizer laid out for ARM NEON",
    kSynthFeatures};

namespace
{
const PluginDef kSynthDef = {&kSynthDescriptor, kSynthParams, paramCountOf(kSynthParams), kSynthPages, 4, false, 1};
}

Synth::Synth(const clap_host_t* host) : PluginBase(host, kSynthDef) {}

const clap_plugin_t* createSynth(const clap_host_t* host)
{
    auto* s = new (std::nothrow) Synth(host);
    return s ? s->clapPlugin() : nullptr;
}

bool Synth::onActivate(double sampleRate)
{
    const auto rampFrames = static_cast<uint32_t>(sampleRate * 0.010);
    detune_.setLength(rampFrames);
    cutoff_.setLength(rampFrames);
    resonance_.setLength(rampFrames);
    level_.setLength(rampFrames);
    mix1_.setLength(rampFrames);
    mix2_.setLength(rampFrames);
    sub_.setLength(rampFrames);
    noise_.setLength(rampFrames);
    drive_.setLength(rampFrames);
    filtEnv_.setLength(rampFrames);
    keyTrack_.setLength(rampFrames);
    lfoPitch_.setLength(rampFrames);
    lfoFilter_.setLength(rampFrames);
    pulse_.setLength(rampFrames);
    onReset();
    return true;
}

void Synth::onReset()
{
    detune_.snap(valueOf(kDetune));
    cutoff_.snap(valueOf(kCutoff));
    resonance_.snap(valueOf(kResonance));
    level_.snap(units::gain(valueOf(kLevel)));
    mix1_.snap(valueOf(kMix1));
    mix2_.snap(valueOf(kMix2));
    sub_.snap(valueOf(kSub));
    noise_.snap(valueOf(kNoise));
    drive_.snap(valueOf(kDrive));
    filtEnv_.snap(valueOf(kFilterEnv));
    keyTrack_.snap(valueOf(kKeyTrack));
    lfoPitch_.snap(valueOf(kLfoPitch));
    lfoFilter_.snap(valueOf(kLfoFilter));
    pulse_.snap(valueOf(kPulse));
    rampsMoving_ = false;
    lastCutoff_ = cutoff_.value();
    cutoffHz_ = static_cast<float>(units::hz(lastCutoff_));
    wave1_ = choice(valueOf(kOsc1), 3);
    wave2_ = choice(valueOf(kOsc2), 3);
    mode_ = choice(valueOf(kMode), 4);
    sync_ = choice(valueOf(kLfoSync), 4);
    rate01_ = valueOf(kLfoRate);
    channelBend_ = 0;
    channelPressure_ = 0;
    updateRates();
    updateGlide();
    updateLfoInc();
    clearVoices();
}

void Synth::onParamChanged(uint32_t index, double v)
{
    switch (PluginBase::param(index).id)
    {
    case kOsc1:
        wave1_ = choice(v, 3);
        break;
    case kOsc2:
        wave2_ = choice(v, 3);
        break;
    case kDetune:
        targetRamp(detune_, static_cast<float>(v));
        break;
    case kCutoff:
        targetRamp(cutoff_, static_cast<float>(v));
        break;
    case kResonance:
        targetRamp(resonance_, static_cast<float>(v));
        break;
    case kLevel:
        targetRamp(level_, units::gain(v));
        break;
    case kMix1:
        targetRamp(mix1_, static_cast<float>(v));
        break;
    case kMix2:
        targetRamp(mix2_, static_cast<float>(v));
        break;
    case kSub:
        targetRamp(sub_, static_cast<float>(v));
        break;
    case kNoise:
        targetRamp(noise_, static_cast<float>(v));
        break;
    case kDrive:
        targetRamp(drive_, static_cast<float>(v));
        break;
    case kMode:
        mode_ = choice(v, 4);
        break;
    case kFilterEnv:
        targetRamp(filtEnv_, static_cast<float>(v));
        break;
    case kKeyTrack:
        targetRamp(keyTrack_, static_cast<float>(v));
        break;
    case kGlide:
        updateGlide();
        break;
    case kLfoRate:
        rate01_ = static_cast<float>(v);
        updateLfoInc();
        break;
    case kLfoPitch:
        targetRamp(lfoPitch_, static_cast<float>(v));
        break;
    case kLfoFilter:
        targetRamp(lfoFilter_, static_cast<float>(v));
        break;
    case kPulse:
        targetRamp(pulse_, static_cast<float>(v));
        break;
    case kLfoSync:
        sync_ = choice(v, 4);
        updateLfoInc();
        break;
    default:
        updateRates();
        break;
    }
    screenChanged();
}

namespace
{
// One-pole coefficient that covers `depth` nepers in `frames` samples, so the knob is the time to arrive
// rather than a time constant several times longer than the label.
float settleCoeff(double frames, double depth)
{
    float c = static_cast<float>(1.0 - std::exp(-depth / std::max(1.0, frames)));
    if (c < 0.f)
        c = 0.f;
    else if (c > 0.95f)
        c = 0.95f;
    return c;
}
} // namespace

void Synth::updateRates()
{
    const auto frames = [this](SynthParam id) {
        return std::max(1.0, units::seconds(valueOf(id)) * sampleRate_);
    };
    sustain_ = valueOf(kSustain);
    attackStep_ = settleCoeff(frames(kAttack), 6.907755);
    decayStep_ = settleCoeff(frames(kDecay), 4.5);
}

void Synth::updateGlide()
{
    const float v = valueOf(kGlide);
    if (v <= 0.f)
    {
        glideCoeff_ = 0.f;
        return;
    }
    const double frames = std::max(1.0, units::seconds(v) * sampleRate_);
    glideCoeff_ = static_cast<float>(1.0 - std::exp(-static_cast<double>(kControlFrames) / frames));
}

void Synth::updateLfoInc()
{
    float hz;
    if (sync_ == 0)
        hz = 0.05f * std::exp2(rate01_ * 8.643856f);
    else
    {
        const float perBeat = sync_ == 1 ? 1.f : sync_ == 2 ? 2.f : 4.f;
        hz = static_cast<float>(tempo_ / 60.0) * perBeat;
    }
    if (!(hz >= 0.f))
        hz = 0.f;
    lfoInc_ = hz / static_cast<float>(sampleRate_);
}

void Synth::clearVoices()
{
    voice_ = Voice{};
    sounding_ = VoiceId{};
    heldCount_ = 0;
    voiceMask_.store(0, std::memory_order_relaxed);
    screenChanged();
}

bool Synth::rampsSettled() const
{
    if (! rampsMoving_)
        return true;
    const bool done = detune_.settled() && cutoff_.settled() && resonance_.settled() && level_.settled() &&
                      mix1_.settled() && mix2_.settled() && sub_.settled() && noise_.settled() && drive_.settled() &&
                      filtEnv_.settled() && keyTrack_.settled() && lfoPitch_.settled() && lfoFilter_.settled() &&
                      pulse_.settled();
    if (done)
        rampsMoving_ = false;
    return done;
}

float Synth::cutoffHz(float v) const
{
    if (v != lastCutoff_)
    {
        lastCutoff_ = v;
        cutoffHz_ = static_cast<float>(units::hz(v));
    }
    return cutoffHz_;
}

bool Synth::idle() const
{
    return voice_.stage == kEnvOff;
}

clap_process_status Synth::onProcess(const clap_process_t* p)
{
    if (p->transport && (p->transport->flags & CLAP_TRANSPORT_HAS_TEMPO) && p->transport->tempo != tempo_)
    {
        tempo_ = p->transport->tempo;
        if (sync_ != 0)
            updateLfoInc();
    }

    if (p->audio_outputs_count < 1 || p->audio_outputs[0].channel_count < 1 || ! p->audio_outputs[0].data32)
        return CLAP_PROCESS_ERROR;
    float* left = p->audio_outputs[0].data32[0];
    float* right = p->audio_outputs[0].channel_count > 1 ? p->audio_outputs[0].data32[1] : left;

    slices(
        p, [&](uint32_t from, uint32_t to) { render(left + from, right + from, to - from, from, p->out_events); },
        [&](const clap_event_header_t* e) { handle(e, p->out_events); });

    const uint32_t mask = voice_.stage == kEnvOff ? 0u : 1u;
    if (mask != voiceMask_.load(std::memory_order_relaxed))
    {
        voiceMask_.store(mask, std::memory_order_relaxed);
        screenChanged();
    }
    return mask == 0 && idle() && rampsSettled() ? CLAP_PROCESS_SLEEP : CLAP_PROCESS_CONTINUE;
}

void Synth::handle(const clap_event_header_t* e, const clap_output_events_t* out)
{
    if (paramEvent(e) || e->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;
    switch (e->type)
    {
    case CLAP_EVENT_NOTE_ON:
        noteOn(*reinterpret_cast<const clap_event_note_t*>(e), out);
        break;
    case CLAP_EVENT_NOTE_OFF:
        noteOff(*reinterpret_cast<const clap_event_note_t*>(e), false, out);
        break;
    case CLAP_EVENT_NOTE_CHOKE:
        noteOff(*reinterpret_cast<const clap_event_note_t*>(e), true, out);
        break;
    case CLAP_EVENT_NOTE_EXPRESSION:
        expression(*reinterpret_cast<const clap_event_note_expression_t*>(e));
        break;
    case CLAP_EVENT_TRANSPORT:
    {
        const auto* t = reinterpret_cast<const clap_event_transport_t*>(e);
        if (t->flags & CLAP_TRANSPORT_HAS_TEMPO)
        {
            tempo_ = t->tempo;
            updateLfoInc();
        }
        break;
    }
    default:
        break;
    }
}

void Synth::endVoice(const VoiceId& id, uint32_t time, const clap_output_events_t* out)
{
    if (! out)
        return;
    clap_event_note_t end{};
    end.header = {sizeof end, time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_END, 0};
    end.port_index = id.port;
    end.channel = id.channel;
    end.key = id.key;
    end.note_id = id.noteId;
    out->try_push(out, &end.header);
}

int Synth::newestHeld() const
{
    int best = 0;
    for (int i = 1; i < heldCount_; ++i)
        if (held_[i].order >= held_[best].order)
            best = i;
    return best;
}

void Synth::retrigger(float targetSemi, bool)
{
    voice_.phase1 = 0;
    voice_.phase2 = phaseOf(0.37f);
    voice_.phaseSub = 0;
    voice_.phasePad = 0;
    voice_.step1 = voice_.step2 = voice_.stepSub = voice_.stepPad = 0;
    voice_.inv1 = voice_.inv2 = voice_.invSub = 1.f;
    voice_.s1 = voice_.s2 = 0.f;
    voice_.a1 = 1.f;
    voice_.a2 = voice_.a3 = 0.f;
    voice_.k = 1.7f;
    voice_.boost = voice_.boostT = 1.f;
    voice_.amp = 0.f;
    voice_.fall = 0.f;
    voice_.gainL = voice_.gainR = 0.f;
    voice_.lfoPhase = 0.f;
    voice_.until = kSnap;
    voice_.stage = kEnvAttack;
    uint32_t seed = 0xA341316Cu ^ (static_cast<uint32_t>(sounding_.key) * 0x9E3779B9u) ^ (sounding_.order * 0x85EBCA6Bu);
    if (seed == 0)
        seed = 1;
    voice_.rng = seed;
    voice_.currentSemi = targetSemi;
}

void Synth::adopt(const Held& note, bool retriggerNote)
{
    sounding_.port = note.port;
    sounding_.channel = note.channel;
    sounding_.key = note.key;
    sounding_.noteId = note.noteId;
    sounding_.order = note.order;
    sounding_.velocity = note.velocity;
    sounding_.bend = 0.f;
    sounding_.pressure = 0.f;
    if (retriggerNote)
        retrigger(static_cast<float>(note.key - 69), false);
    else
        voice_.until = 0;
}

void Synth::noteOn(const clap_event_note_t& n, const clap_output_events_t* out)
{
    if (n.key < 0 || n.key > 127)
        return;
    if (heldCount_ == 8)
    {
        int oldest = 0;
        for (int i = 1; i < heldCount_; ++i)
            if (held_[i].order < held_[oldest].order)
                oldest = i;
        VoiceId gone{};
        gone.port = held_[oldest].port;
        gone.channel = held_[oldest].channel;
        gone.key = held_[oldest].key;
        gone.noteId = held_[oldest].noteId;
        endVoice(gone, n.header.time, out);
        held_[oldest] = held_[heldCount_ - 1];
        --heldCount_;
    }
    Held& h = held_[heldCount_++];
    h.port = n.port_index;
    h.channel = n.channel;
    h.key = n.key;
    h.noteId = n.note_id;
    h.order = nextOrder_++;
    h.velocity = static_cast<float>(std::min(1.0, std::max(0.0, n.velocity)));
    const bool sounding = held(voice_.stage);
    adopt(h, ! sounding || glideCoeff_ == 0.f);
}

void Synth::noteOff(const clap_event_note_t& n, bool choke, const clap_output_events_t* out)
{
    const bool soundingDropped = matches(sounding_, voice_.stage, n.port_index, n.channel, n.key, n.note_id);
    int kept = 0;
    for (int i = 0; i < heldCount_; ++i)
    {
        const Held& h = held_[i];
        const bool drop = (n.port_index < 0 || h.port == n.port_index) && (n.channel < 0 || h.channel == n.channel) &&
                          (n.key < 0 || h.key == n.key) && (n.note_id < 0 || h.noteId == n.note_id);
        if (! drop)
        {
            held_[kept++] = h;
            continue;
        }
        const bool ownsTail = soundingDropped && h.noteId == sounding_.noteId && h.key == sounding_.key &&
                              h.order == sounding_.order;
        if (! ownsTail)
        {
            VoiceId gone{};
            gone.port = h.port;
            gone.channel = h.channel;
            gone.key = h.key;
            gone.noteId = h.noteId;
            endVoice(gone, n.header.time, out);
        }
    }
    heldCount_ = kept;
    if (heldCount_ == 0)
    {
        if (choke && voice_.stage != kEnvOff)
        {
            voice_.stage = kEnvChoke;
            voice_.fall = settleCoeff(kChokeFrames, 9.2);
        }
        else if (held(voice_.stage))
        {
            voice_.stage = kEnvRelease;
            voice_.fall = settleCoeff(std::max(1.0, units::seconds(valueOf(kRelease)) * sampleRate_), 8.5);
        }
    }
    else if (soundingDropped)
    {
        endVoice(sounding_, n.header.time, out);
        adopt(held_[newestHeld()], false);
    }
}

void Synth::expression(const clap_event_note_expression_t& n)
{
    const bool tuning = n.expression_id == CLAP_NOTE_EXPRESSION_TUNING;
    const bool pressure = n.expression_id == CLAP_NOTE_EXPRESSION_PRESSURE;
    if (! tuning && ! pressure)
        return;
    const float v = static_cast<float>(n.value);
    if (n.note_id < 0 && n.key < 0)
    {
        if (tuning)
            channelBend_ = v;
        else
            channelPressure_ = std::min(1.f, std::max(0.f, v));
        return;
    }
    if (! matches(sounding_, voice_.stage, n.port_index, n.channel, n.key, n.note_id))
        return;
    if (tuning)
        sounding_.bend = v;
    else
        sounding_.pressure = std::min(1.f, std::max(0.f, v));
}

void Synth::render(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out)
{
    const bool mono = left == right;
    // Linear through a normal note. A resonant peak eases into a ceiling near full scale.
    auto soften = [](float x) {
        const float ax = std::fabs(x);
        if (ax <= 0.5f)
            return x;
        const float over = ax - 0.5f;
        const float y = 0.5f + over / (1.f + over * 1.5f);
        return x < 0.f ? -y : y;
    };
    auto pull = [](Ramp& ramp, bool step) { return step ? ramp.next() : ramp.value(); };
    // Same ramp order as a per-sample step, so a moving knob advances once per frame either way.
    auto stepRamps = [&]() {
        cutoff_.next();
        resonance_.next();
        mix1_.next();
        mix2_.next();
        sub_.next();
        noise_.next();
        drive_.next();
        pulse_.next();
        detune_.next();
        filtEnv_.next();
        keyTrack_.next();
        lfoPitch_.next();
        lfoFilter_.next();
        level_.next();
    };
    auto applyLevel = [&](const float* srcL, const float* srcR, float* dstL, float* dstR, uint32_t count, float g) {
        uint32_t i = 0;
#if defined(__ARM_NEON)
        const float32x4_t vg = vdupq_n_f32(g);
        const float32x4_t vKnee = vdupq_n_f32(0.5f);
        for (; i + 4 <= count; i += 4)
        {
            const float32x4_t xL = vmulq_f32(vld1q_f32(srcL + i), vg);
            const float32x4_t xR = mono ? xL : vmulq_f32(vld1q_f32(srcR + i), vg);
            const float32x4_t peak = mono ? vabsq_f32(xL) : vmaxq_f32(vabsq_f32(xL), vabsq_f32(xR));
            uint32x4_t over;
#if defined(__arm__) && ! defined(__aarch64__)
            // Inline vcgt.f32 so GCC 11 softfp does not scalarize the compare through the stack.
            asm("vcgt.f32 %q0, %q1, %q2" : "=w"(over) : "w"(peak), "w"(vKnee));
#else
            over = vcgtq_f32(peak, vKnee);
#endif
            const uint32x2_t folded = vorr_u32(vget_low_u32(over), vget_high_u32(over));
            if (__builtin_expect((vget_lane_u32(folded, 0) | vget_lane_u32(folded, 1)) == 0, 1))
            {
                vst1q_f32(dstL + i, xL);
                if (! mono)
                    vst1q_f32(dstR + i, xR);
                continue;
            }
            for (uint32_t j = 0; j < 4; ++j)
            {
                dstL[i + j] = soften(srcL[i + j] * g);
                if (! mono)
                    dstR[i + j] = soften(srcR[i + j] * g);
            }
        }
#endif
        for (; i < count; ++i)
        {
            dstL[i] = soften(srcL[i] * g);
            if (! mono)
                dstR[i] = soften(srcR[i] * g);
        }
    };
    auto fill = [&](Frame& f, bool step) {
        f.cutoffHz = cutoffHz(pull(cutoff_, step));
        f.resonance = pull(resonance_, step);
        f.mix1 = pull(mix1_, step) * kSourceScale;
        f.mix2 = pull(mix2_, step) * kSourceScale;
        f.mixSub = pull(sub_, step) * kSourceScale;
        f.mixNoise = pull(noise_, step) * kSourceScale;
        f.driveGain = pull(drive_, step);
        f.pw = 0.05f + 0.9f * pull(pulse_, step);
        f.detune = pull(detune_, step);
        f.filtEnv = pull(filtEnv_, step);
        f.keyTrack = pull(keyTrack_, step);
        f.lfoInc = lfoInc_;
        f.lfoPitch = pull(lfoPitch_, step);
        f.lfoFilter = pull(lfoFilter_, step);
        f.attackStep = attackStep_;
        f.decayStep = decayStep_;
        f.sustain = sustain_;
        f.glideCoeff = glideCoeff_;
        f.bend = channelBend_;
        f.pressure = channelPressure_;
        f.mLp = mode_ == 0 ? 1.f : 0.f;
        f.mBp = mode_ == 1 ? 1.f : 0.f;
        f.mHp = mode_ == 2 ? 1.f : 0.f;
        f.mNotch = mode_ == 3 ? 1.f : 0.f;
        f.wave1 = wave1_;
        f.wave2 = wave2_;
    };
    while (frames > 0)
    {
        const uint32_t n = std::min(frames, kMaxFrames);
        EndEvent ends[4];
        uint32_t endCount = 0;
        if (voice_.stage == kEnvOff)
        {
            // A silent voice still has to walk a moving knob, or the next note hears the ramp half-finished.
            if (! rampsSettled())
            {
                for (uint32_t i = 0; i < n; ++i)
                    stepRamps();
            }
            std::memset(left, 0, sizeof(float) * n);
            if (! mono)
                std::memset(right, 0, sizeof(float) * n);
        }
        else if (rampsSettled())
        {
            Frame in;
            fill(in, false);
            const float g = level_.value();
            alignas(32) float L[kMaxFrames];
            alignas(32) float R[kMaxFrames];
            std::memset(L, 0, sizeof(float) * n);
            std::memset(R, 0, sizeof(float) * n);
            renderVoice(nativeKernel(), voice_, sounding_, true, &in, n, static_cast<float>(sampleRate_), L, R, ends,
                        &endCount, 0);
            applyLevel(L, R, left, right, n, g);
        }
        else
        {
            Frame in[kMaxFrames];
            float level[kMaxFrames];
            alignas(32) float L[kMaxFrames];
            alignas(32) float R[kMaxFrames];
            for (uint32_t i = 0; i < n; ++i)
            {
                fill(in[i], true);
                level[i] = level_.next();
                L[i] = 0.f;
                R[i] = 0.f;
            }
            renderVoice(nativeKernel(), voice_, sounding_, true, in, n, static_cast<float>(sampleRate_), L, R, ends,
                        &endCount, 1);
            for (uint32_t i = 0; i < n; ++i)
            {
                const float g = level[i];
                if (mono)
                    left[i] = soften(L[i] * g);
                else
                {
                    left[i] = soften(L[i] * g);
                    right[i] = soften(R[i] * g);
                }
            }
        }
        for (uint32_t e = 0; e < endCount; ++e)
            endVoice(sounding_, time + ends[e].frame, out);
        left += n;
        if (! mono)
            right += n;
        time += n;
        frames -= n;
    }
}

namespace
{
Synth& synthOf(const clap_plugin_t* p)
{
    return static_cast<Synth&>(*PluginBase::from(p));
}

uint32_t notePortCount(const clap_plugin_t*, bool input)
{
    return input ? 1 : 0;
}
bool notePort(const clap_plugin_t*, uint32_t index, bool input, clap_note_port_info_t* info)
{
    if (! input || index != 0)
        return false;
    *info = {};
    info->id = 0;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(info->name, sizeof info->name, "Notes");
    return true;
}
const clap_plugin_note_ports_t kNotePorts = {notePortCount, notePort};

bool presetFromLocation(const clap_plugin_t* p, uint32_t kind, const char* location, const char* key)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location || ! key)
        return false;
    return synthOf(p).loadPreset(key);
}
const clap_plugin_preset_load_t kPresetLoad = {presetFromLocation};
} // namespace

bool Synth::loadPreset(const char* key)
{
    for (uint32_t i = 0; i < kSynthPresetCount; ++i)
        if (! std::strcmp(kSynthPresets[i].key, key))
        {
            setAllFromMain(kSynthPresets[i].values);
            if (hostParams_)
                hostParams_->rescan(host_, CLAP_PARAM_RESCAN_VALUES);
            if (hostPresetLoad_)
                hostPresetLoad_->loaded(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key);
            return true;
        }
    if (hostPresetLoad_)
        hostPresetLoad_->on_error(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key, 0, "no such preset");
    return false;
}

const void* Synth::onExtension(const char* id)
{
    if (! std::strcmp(id, CLAP_EXT_NOTE_PORTS))
        return &kNotePorts;
    if (! std::strcmp(id, CLAP_EXT_PRESET_LOAD) || ! std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT))
        return &kPresetLoad;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN))
        return &SynthScreen::kVersion2;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN_V1))
        return &SynthScreen::kVersion1;
    return nullptr;
}

} // namespace kerf
