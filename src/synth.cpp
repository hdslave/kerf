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
    *out = g > 1.0 || std::strchr(text, 'x') || std::strchr(text, 'X') ? (g - 1.0) / 5.0 : g;
    return true;
}

void curveText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%s", choice(v, 2) ? "Smooth" : "Classic");
}
bool curveFromText(const char* text, double* out)
{
    if (*text == 'C' || *text == 'c')
        *out = 0;
    else if (*text == 'S' || *text == 's')
        *out = 1;
    else
        return numberFromText(text, out);
    return true;
}

void intervalText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%+.0f st", v);
}

void tuningText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%s", choice(v, 2) ? "Pure" : "Equal");
}

bool tuningFromText(const char* text, double* out)
{
    if (*text == 'E' || *text == 'e')
        *out = 0;
    else if (*text == 'P' || *text == 'p')
        *out = 1;
    else
        return numberFromText(text, out);
    return true;
}

// Only control edits need this lookup. PluginBase clamps both intervals to
// two octaves either side of the root. Shifting by 24 keeps indices positive.
float intervalRatio(int steps, bool pure)
{
    static constexpr float equal[] = {
        1.f, 1.059463094f, 1.122462048f, 1.189207115f, 1.259921050f, 1.334839854f,
        1.414213562f, 1.498307077f, 1.587401052f, 1.681792831f, 1.781797436f, 1.887748625f};
    static constexpr float just[] = {
        1.f, 16.f / 15, 9.f / 8, 6.f / 5, 5.f / 4, 4.f / 3, 45.f / 32, 3.f / 2, 8.f / 5, 5.f / 3, 16.f / 9, 15.f / 8};
    static constexpr float octaves[] = {.25f, .5f, 1.f, 2.f, 4.f};
    const unsigned n = static_cast<unsigned>(steps + 24);
    return (pure ? just : equal)[n % 12] * octaves[n / 12];
}

void filterDecayText(double v, char* out, uint32_t size)
{
    if (v == 0.)
        std::snprintf(out, size, "Linked");
    else
        units::timeText(v, out, size);
}

bool filterDecayFromText(const char* text, double* out)
{
    if (*text == 'L' || *text == 'l')
    {
        *out = 0;
        return true;
    }
    if (! units::timeFromText(text, out))
        return false;
    // Even a displayed time of 1 ms means a separate envelope.
    *out = std::max(0.001, *out);
    return true;
}

constexpr uint32_t kBlendLengths[] = {0, 8, 16, 32};

void blendText(double v, char* out, uint32_t size)
{
    static const char* names[] = {"Off", "8 samples", "16 samples", "32 samples"};
    std::snprintf(out, size, "%s", names[choice(v, 4)]);
}

bool blendFromText(const char* text, double* out)
{
    if (*text == 'O' || *text == 'o')
    {
        *out = 0;
        return true;
    }
    if (! numberFromText(text, out))
        return false;
    for (unsigned i = 1; i < 4; ++i)
        if (*out == kBlendLengths[i])
            *out = i;
    return true;
}

void triggerText(double v, char* out, uint32_t size)
{
    static const char* names[] = {"Auto", "Legato", "Retrigger"};
    std::snprintf(out, size, "%s", names[choice(v, 3)]);
}
bool triggerFromText(const char* text, double* out)
{
    if (*text == 'A' || *text == 'a')
        *out = 0;
    else if (*text == 'L' || *text == 'l')
        *out = 1;
    else if (*text == 'R' || *text == 'r')
        *out = 2;
    else
        return numberFromText(text, out);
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

constexpr ParamInfo kSynthParams[kSynthParamCount] = {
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
    {kDriveCurve, "Drive curve", 0, 1, 0, kEnum, curveText, curveFromText},
    {kInputTrim, "Input trim", -12, 0, 0, kAuto, units::dbText, numberFromText},
    {kVelocityFilter, "Velocity to cutoff", 0, 4, 0, kAuto, octText, numberFromText},
    {kPitchStart, "Pitch start", -36, 36, 0, kAuto, semiText, numberFromText},
    {kPitchDecay, "Pitch decay", 0, 1, 0.25, kAuto, units::timeText, units::timeFromText},
    {kOsc2Phase, "Osc 2 phase", 0, 1, 0.37, kAuto, units::percentText, units::percentFromText},
    {kTrigger, "Trigger", 0, 2, 0, kEnum, triggerText, triggerFromText},
    {kFilterDecay, "Filter decay", 0, 1, 0, kAuto, filterDecayText, filterDecayFromText},
    {kLfoPhase, "LFO phase", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kNoteBlend, "Note blend", 0, 3, 0, kEnum, blendText, blendFromText},
    {kOsc2Interval, "Osc 2 interval", -24, 24, 0, kAuto | CLAP_PARAM_IS_STEPPED, intervalText, numberFromText},
    {kSubInterval, "Sub interval", -24, 24, -12, kAuto | CLAP_PARAM_IS_STEPPED, intervalText, numberFromText},
    {kTuning, "Tuning", 0, 1, 0, kEnum, tuningText, tuningFromText},
};

const RemotePage kSynthPages[] = {
    {"Sound", {kOsc1, kOsc2, kDetune, kCutoff, kResonance, kLevel, kNone, kNone}},
    {"Mix", {kMix1, kMix2, kSub, kNoise, kDrive, kMode, kNone, kNone}},
    {"Envelope", {kAttack, kDecay, kSustain, kRelease, kFilterEnv, kKeyTrack, kNone, kNone}},
    {"Motion", {kGlide, kLfoRate, kLfoPitch, kLfoFilter, kPulse, kLfoSync, kNone, kNone}},
    {"Drive", {kDriveCurve, kDrive, kCutoff, kResonance, kSub, kLevel, kNone, kNone}},
    {"Dynamics", {kInputTrim, kVelocityFilter, kCutoff, kFilterEnv, kDrive, kLevel, kNone, kNone}},
    {"Articulation", {kPitchStart, kPitchDecay, kOsc2Phase, kTrigger, kGlide, kAttack, kNone, kNone}},
    {"Contour", {kFilterDecay, kFilterEnv, kCutoff, kResonance, kLfoPhase, kNoteBlend, kNone, kNone}},
    {"Harmony", {kOsc2Interval, kDetune, kMix2, kSubInterval, kSub, kTuning, kNone, kNone}},
};

const char* const kSynthFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER,
                                      CLAP_PLUGIN_FEATURE_STEREO, nullptr};

bool held(uint32_t stage)
{
    return stage == kEnvAttack || stage == kEnvDecay || stage == kEnvSustain;
}

bool matches(const VoiceId& id, int port, int channel, int key, int noteId)
{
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
    "0.6.6",
    "Monophonic subtractive synthesizer laid out for ARM NEON",
    kSynthFeatures};

namespace
{
const PluginDef kSynthDef = {&kSynthDescriptor, kSynthParams, paramCountOf(kSynthParams), kSynthPages, 9, false, 1};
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
    sources_.mix1.setLength(rampFrames);
    sources_.mix2.setLength(rampFrames);
    sources_.sub.setLength(rampFrames);
    sources_.noise.setLength(rampFrames);
    sources_.drive.setLength(rampFrames);
    sources_.smooth.setLength(rampFrames);
    filtEnv_.setLength(rampFrames);
    keyTrack_.setLength(rampFrames);
    lfoPitch_.setLength(rampFrames);
    lfoFilter_.setLength(rampFrames);
    sources_.pulse.setLength(rampFrames);
    onReset();
    return true;
}

void Synth::onReset()
{
    detune_.snap(valueOf(kDetune));
    cutoff_.snap(valueOf(kCutoff));
    resonance_.snap(valueOf(kResonance));
    baseLevel_ = units::gain(valueOf(kLevel));
    driveMix_ = valueOf(kDrive);
    smoothDrive_ = valueOf(kDriveCurve) != 0.f;
    sources_.smooth.snap(smoothDrive_ ? 1.f : 0.f);
    level_.snap(outputGain());
    inputTrim_ = units::gain(value(synthIndex(kInputTrim)));
    velocityDepth_ = valueOf(kVelocityFilter) / kPressureOctaves;
    mix1_ = valueOf(kMix1);
    mix2_ = valueOf(kMix2);
    sub_ = valueOf(kSub);
    noise_ = valueOf(kNoise);
    setSourceLevels(true);
    sources_.drive.snap(valueOf(kDrive));
    filtEnv_.snap(valueOf(kFilterEnv));
    keyTrack_.snap(valueOf(kKeyTrack));
    lfoPitch_.snap(valueOf(kLfoPitch));
    lfoFilter_.snap(valueOf(kLfoFilter));
    sources_.pulse.snap(valueOf(kPulse));
    rampsMoving_ = false;
    lastCutoff_ = cutoff_.value();
    cutoffHz_ = units::cutoffHz(lastCutoff_);
    wave1_ = choice(valueOf(kOsc1), 3);
    wave2_ = choice(valueOf(kOsc2), 3);
    mode_ = choice(valueOf(kMode), 4);
    sync_ = choice(valueOf(kLfoSync), 4);
    rate01_ = valueOf(kLfoRate);
    for (auto& channel : channels_)
        channel = {};
    for (auto id : {kAttack, kDecay, kSustain, kRelease})
        updateRate(id, valueOf(id));
    updateGlide();
    pitchStart_ = valueOf(kPitchStart);
    pitchKeep_ = decayMultiplier(valueOf(kPitchDecay));
    filterKeep_ = valueOf(kFilterDecay) > 0.f ? decayMultiplier(valueOf(kFilterDecay)) : 0.f;
    lfoStart_ = phaseUnit(phaseOf(valueOf(kLfoPhase)));
    blendLength_ = kBlendLengths[choice(valueOf(kNoteBlend), 4)];
    blendLeft_ = 0;
    previous_ = 0.f;
    osc2Phase_ = phaseOf(valueOf(kOsc2Phase));
    trigger_ = static_cast<Trigger>(choice(valueOf(kTrigger), 3));
    osc2Interval_ = static_cast<int>(valueOf(kOsc2Interval));
    subInterval_ = static_cast<int>(valueOf(kSubInterval));
    pure_ = valueOf(kTuning) != 0.f;
    nextOsc2_ = intervalRatio(osc2Interval_, pure_);
    nextSub_ = intervalRatio(subInterval_, pure_);
    updateLfoInc();
    clearVoices();
}

// Fold trim into the four existing 10 ms ramps. A trim change leaves the stored
// mix and the filter opening alone. The output Level remains independent.
void Synth::setSourceLevels(bool snap)
{
    auto set = [&](Ramp& ramp, float amount) {
        if (snap)
            ramp.snap(amount * inputTrim_);
        else
            targetRamp(ramp, amount * inputTrim_);
    };
    set(sources_.mix1, mix1_);
    set(sources_.mix2, mix2_);
    set(sources_.sub, sub_);
    set(sources_.noise, noise_);
}

void Synth::onParamChanged(uint32_t index, double v)
{
    // PluginBase already rounded and clamped every stepped value.
    // The event slicer verifies the contiguous id layout at compile time.
    // Edit also shows parameters that take effect on the next note.
    if (hostScreen_)
        screenChanged();
    const clap_id id = index + 1;
    switch (id)
    {
    case kLevel:
        // Level is applied after the voice. Changing it cannot invalidate
        // the oscillator or filter coefficients, even partway into a tick.
        baseLevel_ = units::gain(v);
        targetRamp(level_, outputGain());
        return;
    case kOsc2Interval:
        osc2Interval_ = static_cast<int>(v);
        nextOsc2_ = intervalRatio(osc2Interval_, pure_);
        return;
    case kSubInterval:
        subInterval_ = static_cast<int>(v);
        nextSub_ = intervalRatio(subInterval_, pure_);
        return;
    case kTuning:
        pure_ = v != 0.;
        nextOsc2_ = intervalRatio(osc2Interval_, pure_);
        nextSub_ = intervalRatio(subInterval_, pure_);
        return;
    case kPitchStart:
        pitchStart_ = static_cast<float>(v);
        return;
    case kPitchDecay:
        pitchKeep_ = decayMultiplier(static_cast<float>(v));
        return;
    case kFilterDecay:
        filterKeep_ = v > 0. ? decayMultiplier(static_cast<float>(v)) : 0.f;
        return;
    case kLfoPhase:
        lfoStart_ = phaseUnit(phaseOf(static_cast<float>(v)));
        return;
    case kNoteBlend:
        blendLength_ = kBlendLengths[static_cast<int>(v)];
        return;
    case kOsc2Phase:
        osc2Phase_ = phaseOf(static_cast<float>(v));
        return;
    case kTrigger:
        trigger_ = static_cast<Trigger>(v);
        return;
    }
    prepared_.valid = false;
    switch (id)
    {
    case kOsc1:
        wave1_ = static_cast<int>(v);
        break;
    case kOsc2:
        wave2_ = static_cast<int>(v);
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
    case kMix1:
        mix1_ = static_cast<float>(v);
        targetRamp(sources_.mix1, mix1_ * inputTrim_);
        break;
    case kMix2:
        mix2_ = static_cast<float>(v);
        targetRamp(sources_.mix2, mix2_ * inputTrim_);
        break;
    case kSub:
        sub_ = static_cast<float>(v);
        targetRamp(sources_.sub, sub_ * inputTrim_);
        break;
    case kNoise:
        noise_ = static_cast<float>(v);
        targetRamp(sources_.noise, noise_ * inputTrim_);
        break;
    case kInputTrim:
        inputTrim_ = units::gain(v);
        setSourceLevels(false);
        break;
    case kVelocityFilter:
        velocityDepth_ = static_cast<float>(v) / kPressureOctaves;
        updateChannelExpression();
        break;
    case kDrive:
        driveMix_ = static_cast<float>(v);
        targetRamp(sources_.drive, driveMix_);
        if (smoothDrive_)
            targetRamp(level_, outputGain());
        break;
    case kDriveCurve:
        smoothDrive_ = v != 0;
        targetRamp(sources_.smooth, smoothDrive_ ? 1.f : 0.f);
        targetRamp(level_, outputGain());
        break;
    case kMode:
        mode_ = static_cast<int>(v);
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
        targetRamp(sources_.pulse, static_cast<float>(v));
        break;
    case kLfoSync:
        sync_ = static_cast<int>(v);
        updateLfoInc();
        break;
    case kAttack:
    case kDecay:
    case kSustain:
    case kRelease:
        updateRate(id, static_cast<float>(v));
        break;
    }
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

// Latch release into the voice only at note-off, even when it changes during a tail.
void Synth::updateRate(clap_id id, float value)
{
    if (id == kSustain)
    {
        sustain_ = value;
        return;
    }
    const double frames = units::seconds(value) * sampleRate_;
    if (id == kAttack)
        attackStep_ = settleCoeff(frames, 6.907755);
    else if (id == kDecay)
        decayStep_ = settleCoeff(frames, 4.5);
    else if (id == kRelease)
        releaseStep_ = settleCoeff(frames, 8.5);
}

float Synth::decayMultiplier(float amount) const
{
    // The indicated duration takes the initial value down to one percent.
    const double frames = units::seconds(amount) * sampleRate_;
    const double x = -4.605170185988092 * kControlFrames / frames;
    float result;
    return units::controlExp(x, 1., result) ? result : static_cast<float>(std::exp(x));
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
    prepared_.valid = false;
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

void Synth::advanceControls(uint32_t n)
{
    cutoff_.advance(n);
    resonance_.advance(n);
    detune_.advance(n);
    filtEnv_.advance(n);
    keyTrack_.advance(n);
    lfoPitch_.advance(n);
    lfoFilter_.advance(n);
}

bool Synth::voiceRampsSettled() const
{
    if (! rampsMoving_)
        return true;
    const bool done = detune_.settled() && cutoff_.settled() && resonance_.settled() &&
                      filtEnv_.settled() && keyTrack_.settled() && lfoPitch_.settled() &&
                      lfoFilter_.settled() && sources_.settled();
    if (done && level_.settled())
        rampsMoving_ = false;
    return done;
}

#if defined(__arm__) && ! defined(__aarch64__)
// Align the sweep conversion and its double-precision literal pool
// to the unit's 32-byte instruction and data cache lines.
__attribute__((aligned(32)))
#endif
float Synth::cutoffHz(float v) const
{
    if (v != lastCutoff_)
    {
        lastCutoff_ = v;
        cutoffHz_ = units::cutoffHz(v);
    }
    return cutoffHz_;
}

clap_process_status Synth::onProcess(const clap_process_t* p)
{
    if (p->transport && (p->transport->flags & CLAP_TRANSPORT_HAS_TEMPO) && std::isfinite(p->transport->tempo)
        && p->transport->tempo > 0.0)
    {
        const double clamped = std::clamp(p->transport->tempo, 1.0, 1000.0);
        if (clamped != tempo_)
        {
            tempo_ = clamped;
            if (sync_ != 0)
                updateLfoInc();
        }
    }

    if (p->audio_outputs_count < 1 || p->audio_outputs == nullptr || p->audio_outputs[0].data32 == nullptr
        || p->audio_outputs[0].data32[0] == nullptr
        || (p->audio_outputs[0].channel_count > 1 && p->audio_outputs[0].data32[1] == nullptr))
        return CLAP_PROCESS_ERROR;
    float* left = p->audio_outputs[0].data32[0];
    float* right = p->audio_outputs[0].channel_count > 1 ? p->audio_outputs[0].data32[1] : left;

    slices<kSynthParams>(
        p, [&](uint32_t from, uint32_t to) { render(left + from, right + from, to - from, from, p->out_events); },
        [&](const clap_event_header_t* e) { handle(e, p->out_events); });

    const uint32_t mask = voice_.stage == kEnvOff ? 0u : 1u;
    if (mask != voiceMask_.load(std::memory_order_relaxed))
    {
        voiceMask_.store(mask, std::memory_order_relaxed);
        screenChanged();
    }
    return mask == 0 && rampsSettled() ? CLAP_PROCESS_SLEEP : CLAP_PROCESS_CONTINUE;
}

void Synth::handle(const clap_event_header_t* e, const clap_output_events_t* out)
{
    if (e->space_id != CLAP_CORE_EVENT_SPACE_ID)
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
        if ((t->flags & CLAP_TRANSPORT_HAS_TEMPO) && std::isfinite(t->tempo) && t->tempo > 0.0)
        {
            const double clamped = std::clamp(t->tempo, 1.0, 1000.0);
            if (clamped != tempo_)
            {
                tempo_ = clamped;
                if (sync_ != 0)
                    updateLfoInc();
            }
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

void Synth::retrigger(float targetSemi, bool keepPitch)
{
    // A lock during a held note is for the next attack, even if some
    // other parameter invalidates the prepared coefficients in the meantime.
    prepared_.frame.osc2Ratio = nextOsc2_;
    prepared_.frame.subRatio = nextSub_;
    voice_.phase1 = 0;
    voice_.phase2 = osc2Phase_;
    voice_.phaseSub = 0;
    voice_.phasePad = 0;
    voice_.step1 = voice_.step2 = voice_.stepSub = voice_.stepPad = 0;
    voice_.pitchOffset = pitchStart_;
    voice_.pitchKeep = pitchKeep_;
    voice_.s1 = voice_.s2 = 0.f;
    voice_.a1 = 1.f;
    voice_.a2 = voice_.a3 = 0.f;
    voice_.k = 1.7f;
    voice_.boost = voice_.boostT = 1.f;
    voice_.amp = 0.f;
    voice_.fall = 0.f;
    voice_.gain = 0.f;
    voice_.lfoPhase = lfoStart_;
    voice_.filterKeep = filterKeep_;
    voice_.filterDecay = filterKeep_ == 0.f ? 0.f : 1.f;
    voice_.until = kSnap;
    voice_.stage = kEnvAttack;
    uint32_t seed = 0xA341316Cu ^ (static_cast<uint32_t>(sounding_.key) * 0x9E3779B9u) ^ (sounding_.order * 0x85EBCA6Bu);
    if (seed == 0)
        seed = 1;
    voice_.rng = seed;
    if (! keepPitch)
        voice_.currentSemi = targetSemi;
}

void Synth::adopt(const VoiceId& note, bool retriggerNote)
{
    // A fresh phrase has no previous signal. Connecting an occupied voice
    // uses the actual last output, including any partly finished blend.
    blendLeft_ = 0;
    if (blendLength_ && voice_.stage != kEnvOff)
    {
        blendFrom_ = previous_;
        blendLeft_ = blendLength_;
        blendStep_ = 1.f / static_cast<float>(blendLength_);
    }
    sounding_ = note;
    updateChannelExpression();
    if (retriggerNote)
        retrigger(static_cast<float>(note.key - 69), held(voice_.stage) && glideCoeff_ != 0.f);
    else
        voice_.until = 0;
}

void Synth::noteOn(const clap_event_note_t& n, const clap_output_events_t* out)
{
    if (n.port_index != 0 || n.channel < 0 || n.channel >= 16 || n.key < 0 || n.key > 127)
        return;
    // An interrupted release no longer owns a voice. Report its end before
    // adopting the new id, even if the new attack reuses the same key.
    if (voice_.stage == kEnvRelease || voice_.stage == kEnvChoke)
        endVoice(sounding_, n.header.time, out);
    if (heldCount_ == 8)
    {
        int oldest = 0;
        for (int i = 1; i < heldCount_; ++i)
            if (held_[i].order < held_[oldest].order)
                oldest = i;
        endVoice(held_[oldest], n.header.time, out);
        held_[oldest] = held_[heldCount_ - 1];
        --heldCount_;
    }
    VoiceId& h = held_[heldCount_++];
    h = {};
    h.port = n.port_index;
    h.channel = n.channel;
    h.key = n.key;
    h.noteId = n.note_id;
    h.order = nextOrder_++;
    h.velocity = static_cast<float>(std::min(1.0, std::max(0.0, n.velocity)));
    const bool sounding = held(voice_.stage);
    adopt(h, ! sounding || trigger_ == Retrigger || (trigger_ == Auto && glideCoeff_ == 0.f));
}

void Synth::noteOff(const clap_event_note_t& n, bool choke, const clap_output_events_t* out)
{
    const bool soundingDropped = voice_.stage != kEnvOff && matches(sounding_, n.port_index, n.channel, n.key, n.note_id);
    int kept = 0;
    for (int i = 0; i < heldCount_; ++i)
    {
        const VoiceId& h = held_[i];
        if (! matches(h, n.port_index, n.channel, n.key, n.note_id))
        {
            held_[kept++] = h;
            continue;
        }
        const bool ownsTail = soundingDropped && h.noteId == sounding_.noteId && h.key == sounding_.key &&
                              h.order == sounding_.order;
        if (! ownsTail)
            endVoice(h, n.header.time, out);
    }
    heldCount_ = kept;
    if (heldCount_ == 0)
    {
        if (choke && soundingDropped)
        {
            voice_.stage = kEnvChoke;
            voice_.fall = settleCoeff(kChokeFrames, 9.2);
        }
        else if (held(voice_.stage))
        {
            voice_.stage = kEnvRelease;
            voice_.fall = releaseStep_;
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
    if ((! tuning && n.expression_id != CLAP_NOTE_EXPRESSION_PRESSURE) || ! std::isfinite(n.value) ||
        n.port_index > 0 || n.channel >= 16 || n.channel < -1)
        return;
    const float v = static_cast<float>(n.value);
    const auto apply = [&](auto& target) {
        if (tuning)
            target.bend = v;
        else
            target.pressure = std::clamp(v, 0.f, 1.f);
    };
    if (n.note_id < 0 && n.key < 0)
    {
        // Channel expression persists across notes, even on an idle channel.
        if (n.channel < 0)
            for (auto& channel : channels_)
                apply(channel);
        else
            apply(channels_[n.channel]);
        if (n.channel < 0 || n.channel == sounding_.channel)
            updateChannelExpression();
        return;
    }
    // A covered key can still receive poly pressure or tuning. The sounding
    // copy also outlives the held stack during release.
    for (int i = 0; i < heldCount_; ++i)
        if (matches(held_[i], n.port_index, n.channel, n.key, n.note_id))
            apply(held_[i]);
    if (voice_.stage != kEnvOff && matches(sounding_, n.port_index, n.channel, n.key, n.note_id))
    {
        apply(sounding_);
        prepared_.valid = false;
    }
}

namespace
{
// Clear common host and control spans in place without calling the C library.
// No alignment beyond the host's float alignment is required.
inline void clearAudio(float* dst, uint32_t count)
{
#if defined(__ARM_NEON)
    const auto zero = vdupq_n_f32(0.f);
#if defined(__arm__) && ! defined(__aarch64__)
    // A pair of NEON stores clears one period without scalar pointer arithmetic.
    // No alignment hint: some hosts supply only float alignment.
    if (count >= 16)
    {
        uint32_t groups = count / 16;
        asm volatile("veor q0, q0, q0\n\t"
                     "veor q1, q1, q1\n\t"
                     "1: vst1.32 {d0-d3}, [%0]!\n\t"
                     "subs %1, %1, #1\n\t"
                     "vst1.32 {d0-d3}, [%0]!\n\t"
                     "bne 1b"
                     : "+r"(dst), "+r"(groups) : : "q0", "q1", "cc", "memory");
        count &= 15;
        if (! count)
            return;
    }
#else
    while (count >= 16)
    {
        vst1q_f32(dst, zero);
        vst1q_f32(dst + 4, zero);
        vst1q_f32(dst + 8, zero);
        vst1q_f32(dst + 12, zero);
        dst += 16;
        count -= 16;
    }
#endif
    if (count & 8)
    {
        vst1q_f32(dst, zero);
        vst1q_f32(dst + 4, zero);
        dst += 8;
    }
    if (count & 4)
    {
        vst1q_f32(dst, zero);
        dst += 4;
    }
    if (count & 2)
    {
        vst1_f32(dst, vget_low_f32(zero));
        dst += 2;
    }
    if (count & 1)
        *dst = 0.f;
#else
    std::memset(dst, 0, sizeof(float) * count);
#endif
}

template <bool Moving>
void applyLevel(float* dstL, float* dstR, uint32_t count, Ramp& level)
{
    // Linear through a normal note. A resonant peak eases into a ceiling near full scale.
    auto soften = [](float x) {
        const float ax = std::fabs(x);
        if (ax <= 0.5f)
            return x;
        const float over = ax - 0.5f;
        const float y = 0.5f + over / (1.f + over * 1.5f);
        return x < 0.f ? -y : y;
    };
    // The instrument is centered. Fan out the processed mono voice to both channels here.
    const bool mono = dstL == dstR;
    uint32_t i = 0;
#if defined(__ARM_NEON)
    // Test a full control period with a single transfer from NEON. Only
    // groups that cross the knee need any scalar divisions.
    auto underKnee = [](float32x4_t peak) {
        const float32x2_t pair = vmax_f32(vget_low_f32(peak), vget_high_f32(peak));
        // Positive float magnitudes have the same order as their unsigned bits.
        return vget_lane_u32(vreinterpret_u32_f32(vpmax_f32(pair, pair)), 0) <= 0x3f000000u;
    };
    auto write4 = [&](uint32_t at, float32x4_t x) {
        vst1q_f32(dstL + at, x);
        // The mono fallback aliases the same sample, as in the 16-frame loop.
        vst1q_f32(dstR + at, x);
    };
    auto shape4 = [&](uint32_t at, float32x4_t x) {
        if (__builtin_expect(underKnee(vabsq_f32(x)), 1))
            write4(at, x);
        else
        {
            // Limit magnitudes, then copy all four signs in one operation.
            // Quiet lanes keep their exact bits and avoid scalar division.
            alignas(16) float group[4];
            vst1q_f32(group, vabsq_f32(x));
            for (auto& value : group)
            {
                if (value > .5f)
                {
                    const float over = value - .5f;
                    value = .5f + over / (1.f + over * 1.5f);
                }
            }
            write4(at, vbslq_f32(vdupq_n_u32(0x80000000u), x, vld1q_f32(group)));
        }
    };
    if constexpr (Moving)
    {
        for (; i + 4 <= count; i += 4)
        {
            alignas(16) float gains[4];
            level.next4(gains);
            shape4(i, vmulq_f32(vld1q_f32(dstL + i), vld1q_f32(gains)));
        }
    }
    else
    {
        const auto vg = vdupq_n_f32(level.value());
#if defined(__arm__) && ! defined(__aarch64__)
        // Stream whole periods while the signal is in the linear region.
        // On a hot period stop before either store and shape the four
        // already scaled groups. Inputs can be only float aligned.
        while (i + 16 <= count)
        {
            float* left = dstL + i;
            float* right = dstR + i;
            uint32_t groups = (count - i) / 16;
            uint32_t peak;
            register float32x4_t a asm("q0"), b asm("q1"), c asm("q2"), d asm("q3");
            asm volatile("1: vldmia %[l], {d0-d7}\n\t"
                         "vmul.f32 q0, q0, %q[g]\n\t"
                         "vmul.f32 q1, q1, %q[g]\n\t"
                         "vmul.f32 q2, q2, %q[g]\n\t"
                         "vmul.f32 q3, q3, %q[g]\n\t"
                         "vabs.f32 q8, q0\n\t"
                         "vabs.f32 q9, q1\n\t"
                         "vabs.f32 q10, q2\n\t"
                         "vabs.f32 q11, q3\n\t"
                         "vmax.f32 q8, q8, q9\n\t"
                         "vmax.f32 q10, q10, q11\n\t"
                         "vmax.f32 q8, q8, q10\n\t"
                         "vmax.f32 d16, d16, d17\n\t"
                         "vpmax.f32 d16, d16, d16\n\t"
                         "vmov.32 %[peak], d16[0]\n\t"
                         "cmp %[peak], #0x3f000000\n\t"
                         "bhi 2f\n\t"
                         "vstmia %[l]!, {d0-d7}\n\t"
                         "subs %[groups], %[groups], #1\n\t"
                         "vstmia %[r]!, {d0-d7}\n\t"
                         "bne 1b\n\t"
                         "2:"
                         : [l] "+&r"(left), [r] "+&r"(right), [groups] "+&r"(groups), [peak] "=&r"(peak),
                           "=&w"(a), "=&w"(b), "=&w"(c), "=&w"(d)
                         : [g] "w"(vg)
                         : "q8", "q9", "q10", "q11", "cc", "memory");
            // Skip the tail when the linear loop wrote every frame.
            if (! groups && (count & 15u) == 0)
                return;
            i = static_cast<uint32_t>(left - dstL);
            if (! groups)
                break;
            shape4(i, a);
            shape4(i + 4, b);
            shape4(i + 8, c);
            shape4(i + 12, d);
            i += 16;
        }
#else
        for (; i + 16 <= count; i += 16)
        {
            const float32x4_t a = vmulq_f32(vld1q_f32(dstL + i), vg);
            const float32x4_t b = vmulq_f32(vld1q_f32(dstL + i + 4), vg);
            const float32x4_t c = vmulq_f32(vld1q_f32(dstL + i + 8), vg);
            const float32x4_t d = vmulq_f32(vld1q_f32(dstL + i + 12), vg);
            const auto ab = vmaxq_f32(vabsq_f32(a), vabsq_f32(b));
            const auto cd = vmaxq_f32(vabsq_f32(c), vabsq_f32(d));
            if (__builtin_expect(underKnee(vmaxq_f32(ab, cd)), 1))
            {
                write4(i, a);
                write4(i + 4, b);
                write4(i + 8, c);
                write4(i + 12, d);
            }
            else
            {
                shape4(i, a);
                shape4(i + 4, b);
                shape4(i + 8, c);
                shape4(i + 12, d);
            }
        }
#endif
        for (; i + 4 <= count; i += 4)
            shape4(i, vmulq_f32(vld1q_f32(dstL + i), vg));
    }
#endif
    for (; i < count; ++i)
    {
        dstL[i] = soften(dstL[i] * (Moving ? level.next() : level.value()));
        if (! mono)
            dstR[i] = dstL[i];
    }
}
} // namespace

// A short smoothstep from the last output to the incoming note. The blend
// ends at the dry signal with zero slope and never needs a second voice.
void Synth::blendNotes(float* left, float* right, uint32_t n)
{
    const uint32_t count = std::min(n, blendLeft_);
    uint32_t i = 0;
#if defined(__arm__) && ! defined(__aarch64__)
    const auto from = vdupq_n_f32(blendFrom_);
    const auto step = vdupq_n_f32(blendStep_);
    const uint32x4_t lane = {1, 2, 3, 4};
    auto remaining = vsubq_u32(vdupq_n_u32(blendLeft_), lane);
    for (; i + 4 <= count; i += 4)
    {
        const auto t = vmulq_f32(vcvtq_f32_u32(remaining), step);
        const auto weight = vmulq_f32(vmulq_f32(t, t), vmlsq_n_f32(vdupq_n_f32(3.f), t, 2.f));
        const auto x = vld1q_f32(left + i);
        const auto y = vmlaq_f32(x, vsubq_f32(from, x), weight);
        vst1q_f32(left + i, y);
        vst1q_f32(right + i, y);
        remaining = vsubq_u32(remaining, vdupq_n_u32(4));
    }
#endif
    for (; i < count; ++i)
    {
        const float t = static_cast<float>(blendLeft_ - i - 1) * blendStep_;
        const float weight = (t * t) * (3.f - 2.f * t);
        const float y = left[i] + (blendFrom_ - left[i]) * weight;
        left[i] = right[i] = y;
    }
    blendLeft_ -= count;
}

void Synth::render(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out)
{
    const bool mono = left == right;
    auto fill = [&](Frame& f, bool tunes) {
        const float knob = cutoff_.value();
        f.cutoffHz = tunes ? cutoffHz(knob) : cutoffHz_;
        f.resonance = resonance_.value();
        f.detune = detune_.value();
        f.filtEnv = filtEnv_.value();
        f.keyTrack = keyTrack_.value();
        f.lfoInc = lfoInc_;
        f.lfoPitch = lfoPitch_.value();
        f.lfoFilter = lfoFilter_.value();
        f.attackStep = attackStep_;
        f.decayStep = decayStep_;
        f.sustain = sustain_;
        f.glideCoeff = glideCoeff_;
        f.mLp = mode_ == 0 ? 1.f : 0.f;
        f.mBp = mode_ == 1 ? 1.f : 0.f;
        f.mHp = mode_ == 2 ? 1.f : 0.f;
        f.mNotch = mode_ == 3 ? 1.f : 0.f;
        f.wave1 = wave1_;
        f.wave2 = wave2_;
    };
    if (! frames)
        return;
    if (voice_.stage == kEnvOff)
    {
        // Silent notes must still walk any pending controls.
        if (! rampsSettled())
        {
            advanceControls(frames);
            sources_.advance(frames);
            level_.advance(frames);
        }
#if defined(__ARM_NEON) && defined(__arm__) && ! defined(__aarch64__)
        // A sleeping host can still send full silent blocks. Clear the two
        // outputs together in 16-frame groups using the same zero registers.
        if (frames == 64)
        {
            asm volatile("veor q0, q0, q0\n\t"
                         "veor q1, q1, q1\n\t"
                         "veor q2, q2, q2\n\t"
                         "veor q3, q3, q3\n\t"
                         ".rept 4\n\t"
                         "vstmia %0!, {d0-d7}\n\t"
                         "vstmia %1!, {d0-d7}\n\t"
                         ".endr"
                         : "+&r"(left), "+&r"(right) : : "q0", "q1", "q2", "q3", "memory");
        }
        else
#endif
        {
            clearAudio(left, frames);
            if (! mono)
                clearAudio(right, frames);
        }
        previous_ = 0.f;
        return;
    }

    // The voice may need several tuning spans between events. Level and
    // note blending run once across the entire span in sample order.
    float* const start = left;
    uint32_t offset = 0, soundingFrames = frames;
    while (offset < frames)
    {
        uint32_t n = std::min(frames - offset, kMaxFrames);
        EndEvent ends[1];
        uint32_t endCount = 0;
        // An unchanged patch with settled voice controls needs no ramp
        // scan or frame assembly. The output level can still be moving.
        if (prepared_.valid)
            renderPrepared(voice_, sounding_, prepared_, n, static_cast<float>(sampleRate_), left, ends, &endCount);
        else
        {
            const bool settled = ! rampsMoving_ || voiceRampsSettled();
            // Pitch and filter controls are sampled only on voice ticks. Render a partial
            // period up to the next tick or a full period starting at the current tick.
            const bool tick = voice_.until == kSnap || voice_.until == 0;
            if (! settled)
            {
                n = std::min(n, tick ? kControlFrames : voice_.until);
                if (tick)
                    advanceControls(1);
            }
            Frame& in = prepared_.frame;
            fill(in, settled || tick);
            sources_.read(in);
            if (! settled)
                advanceControls(n - (tick ? 1u : 0u));
            // Use the host's left buffer as mono scratch. Each output group is loaded before either write.
            if (settled || sources_.settled())
            {
                renderPrepared(voice_, sounding_, prepared_, n, static_cast<float>(sampleRate_), left, ends, &endCount);
                prepared_.valid = settled;
            }
            else
            {
                const uint32_t rendered = renderSources(voice_, sounding_, in, sources_, n,
                                                        static_cast<float>(sampleRate_), left);
                if (voice_.stage == kEnvOff)
                {
                    soundingFrames = offset + rendered;
                    endVoice(sounding_, time + rendered - 1, out);
                }
            }
        }
        if (endCount)
        {
            endVoice(sounding_, time + ends[0].frame, out);
            const uint32_t written = ends[0].frame + 1;
            soundingFrames = offset + written;
            clearAudio(left + written, n - written);
        }
        offset += n;
        // Only another span needs updated pointers and event time.
        if (offset == frames)
            break;
        time += n;
        left += n;
        if (voice_.stage == kEnvOff)
        {
            advanceControls(frames - offset);
            sources_.advance(frames - offset);
            clearAudio(left, frames - offset);
            break;
        }
    }
    if (level_.settled())
        applyLevel<false>(start, right, frames, level_);
    else
        applyLevel<true>(start, right, frames, level_);
    if (blendLeft_)
    {
        blendNotes(start, right, soundingFrames);
        if (voice_.stage == kEnvOff)
            blendLeft_ = 0;
    }
    previous_ = start[frames - 1];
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
