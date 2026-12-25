// SPDX-License-Identifier: MIT
#include "synth.h"

#include "plugins.h"
#include "units.h"
#include "audio_code.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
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

const char* const kWarpNames[] = {"Off", "Sync", "Window sync", "Bend +", "Bend -", "Asym +", "Asym -", "Squeeze",
                                  "FM", "Quantize"};
static_assert(sizeof kWarpNames / sizeof *kWarpNames == kWarpModes, "one name for each warp");

void warpText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%s", kWarpNames[choice(v, kWarpModes)]);
}
bool warpFromText(const char* text, double* out)
{
    for (int i = 0; i < kWarpModes; ++i)
    {
        const char* a = text;
        const char* b = kWarpNames[i];
        while (*a && *b && (*a | 0x20) == (*b | 0x20))
            ++a, ++b;
        if (! *a && ! *b)
        {
            *out = i;
            return true;
        }
    }
    char* end = nullptr;
    *out = std::strtod(text, &end);
    return end != text;
}

constexpr const char* subNames[] = {"Square", "Sine", "Triangle", "Saw", "Pulse"};
constexpr const char* colourNames[] = {"White", "Pink", "Band"};

template <auto& Names>
void namedText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%s", Names[choice(v, sizeof Names / sizeof *Names)]);
}

template <auto& Names>
bool namedFromText(const char* text, double* out)
{
    int i = 0;
    for (const auto* name : Names)
    {
        const char* a = text;
        while (*a && *name && (*a | 32) == (*name | 32))
            ++a, ++name;
        if (!*a && !*name)
        {
            *out = i;
            return true;
        }
        ++i;
    }
    char* end = nullptr;
    *out = std::strtod(text, &end);
    return end != text;
}

constexpr const char* targets[] = {"Sine", "Tri", "Saw", "Square"};
void targetText(double v, char* out, uint32_t size)
{
    const int i = std::min(2, int(v * 3));
    const int n = int((v * 3 - i) * 100 + .5);
    if (n == 0 || n == 100)
        std::snprintf(out, size, "%s", targets[i + (n == 100)]);
    else
        std::snprintf(out, size, "%d%% %s/%s", int(v * 100 + .5), targets[i], i == 2 ? "Sq" : targets[i + 1]);
}

bool targetFromText(const char* text, double* out)
{
    if (units::percentFromText(text, out))
        return true;
    if (!namedFromText<targets>(text, out))
        return false;
    *out /= 3.;
    return true;
}

void subWidthText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%.1f %%", 12.5 + 37.5 * v);
}
bool subWidthFromText(const char* text, double* out)
{
    char* end = nullptr;
    *out = (std::strtod(text, &end) - 12.5) / 37.5;
    return end != text;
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

constexpr const char* voices[] = {
    "", "Off", "2 voices", "3 voices", "4 voices", "5 voices", "6 voices", "7 voices", "8 voices",
};
constexpr const char* types[] = {
    "Classic", "Ladder 12", "Ladder 24", "Diode", "Comb +", "Comb -", "Formant", "Phaser",
};
constexpr const char* shapes[] = {
    "Sine", "Triangle", "Saw", "Square", "Ramp", "S + H",
};
constexpr const char* routing[] = {
    "Serial", "Parallel",
};
constexpr const char* sources[] = {
    "Off", "Velocity", "Key", "Pressure", "Wheel", "Random", "Amp env", "Filter env",
    "Env 2", "Env 3", "LFO 1", "LFO 2", "LFO 3", "LFO 4", "Macro 1", "Macro 2",
    "Macro 3", "Macro 4",
};
constexpr const char* destinations[] = {
    "Off", "Cutoff", "Resonance", "Pitch", "Detune", "O1 mix", "O2 mix", "Sub mix",
    "Noise mix", "Pulse", "Drive", "Level", "O1 target", "O2 target", "O1 morph", "O2 morph",
    "O1 warp", "O2 warp", "Sub width", "U1 detune", "U2 detune", "U1 blend", "U2 blend", "U1 width",
    "U2 width", "U1 pan", "U2 pan", "A drive", "A FM", "A mix", "B cutoff", "B res",
    "B drive", "B mix", "Env depth", "Key track", "LFO pitch", "LFO filter", "LFO rate", "LFO 2 rate",
    "LFO 3 rate", "LFO 4 rate", "Input trim", "Pan",
};
constexpr const char* typesB[] = {
    "Off", "Low pass", "Band pass", "High pass", "Notch", "Ladder 12", "Ladder 24", "Diode",
    "Comb +", "Comb -", "Formant", "Phaser",
};
static_assert(std::size(sources) == srcCount && std::size(destinations) == dstCount);
void waitText(double v, char* out, uint32_t size)
{
    if (v == 0.)
        std::snprintf(out, size, "Off");
    else
        units::timeText(v, out, size);
}
bool waitFromText(const char* text, double* v)
{
    if (!std::strcmp(text, "Off"))
    {
        *v = 0;
        return true;
    }
    if (!units::timeFromText(text, v))
        return false;
    *v = std::max(.001, *v);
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
    {kOsc1Warp, "Osc 1 warp", 0, kWarpModes - 1, 0, kEnum, warpText, warpFromText},
    {kOsc1WarpAmount, "Osc 1 warp amount", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kOsc2Warp, "Osc 2 warp", 0, kWarpModes - 1, 0, kEnum, warpText, warpFromText},
    {kOsc2WarpAmount, "Osc 2 warp amount", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kOsc1Shape, "Osc 1 target", 0, 1, 0, kAuto, targetText, targetFromText},
    {kOsc1Morph, "Osc 1 morph", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kOsc2Shape, "Osc 2 target", 0, 1, 0, kAuto, targetText, targetFromText},
    {kOsc2Morph, "Osc 2 morph", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kSubShape, "Sub shape", 0, 4, 0, kEnum, namedText<subNames>, namedFromText<subNames>},
    {kSubWidth, "Sub width", 0, 1, 0, kAuto, subWidthText, subWidthFromText},
    {kNoiseColour, "Noise colour", 0, 2, 0, kEnum, namedText<colourNames>, namedFromText<colourNames>},
    {kUni1Count, "U1 voices", 1, 8, 1, kEnum, namedText<voices>, namedFromText<voices>},
    {kUni1Detune, "U1 detune", 0, 1, 0.18, kAuto, units::percentText, units::percentFromText},
    {kUni1Blend, "U1 blend", 0, 1, 0.55, kAuto, units::percentText, units::percentFromText},
    {kUni1Width, "U1 width", 0, 1, 0.8, kAuto, units::percentText, units::percentFromText},
    {kUni1Phase, "U1 phase", 0, 1, 0.45, kAuto, units::percentText, units::percentFromText},
    {kUni1Pan, "U1 pan", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
    {kUni2Count, "U2 voices", 1, 8, 1, kEnum, namedText<voices>, namedFromText<voices>},
    {kUni2Detune, "U2 detune", 0, 1, 0.18, kAuto, units::percentText, units::percentFromText},
    {kUni2Blend, "U2 blend", 0, 1, 0.55, kAuto, units::percentText, units::percentFromText},
    {kUni2Width, "U2 width", 0, 1, 0.8, kAuto, units::percentText, units::percentFromText},
    {kUni2Phase, "U2 phase", 0, 1, 0.45, kAuto, units::percentText, units::percentFromText},
    {kUni2Pan, "U2 pan", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
    {kFilterA, "A type", 0, 7, 0, kEnum, namedText<types>, namedFromText<types>},
    {kADrive, "A drive", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kAFm, "A FM", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kAWet, "A mix", 0, 1, 1, kAuto, units::percentText, units::percentFromText},
    {kFilterB, "B type", 0, 11, 0, kEnum, namedText<typesB>, namedFromText<typesB>},
    {kBCutoff, "B cutoff", 0, 1, 0.65, kAuto, units::hzText, units::hzFromText},
    {kBRes, "B res", 0, 1, 0.2, kAuto, units::percentText, units::percentFromText},
    {kBDrive, "B drive", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kRouting, "Routing", 0, 1, 0, kEnum, namedText<routing>, namedFromText<routing>},
    {kBWet, "B mix", 0, 1, 0.5, kAuto, units::percentText, units::percentFromText},
    {kEnv2Delay, "E2 delay", 0, 1, 0, kAuto, waitText, waitFromText},
    {kEnv2Attack, "E2 attack", 0, 1, 0.12, kAuto, units::timeText, units::timeFromText},
    {kEnv2Hold, "E2 hold", 0, 1, 0, kAuto, waitText, waitFromText},
    {kEnv2Decay, "E2 decay", 0, 1, 0.34, kAuto, units::timeText, units::timeFromText},
    {kEnv2Sustain, "E2 sustain", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kEnv2Release, "E2 release", 0, 1, 0.32, kAuto, units::timeText, units::timeFromText},
    {kEnv3Delay, "E3 delay", 0, 1, 0, kAuto, waitText, waitFromText},
    {kEnv3Attack, "E3 attack", 0, 1, 0.12, kAuto, units::timeText, units::timeFromText},
    {kEnv3Hold, "E3 hold", 0, 1, 0, kAuto, waitText, waitFromText},
    {kEnv3Decay, "E3 decay", 0, 1, 0.34, kAuto, units::timeText, units::timeFromText},
    {kEnv3Sustain, "E3 sustain", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kEnv3Release, "E3 release", 0, 1, 0.32, kAuto, units::timeText, units::timeFromText},
    {kLfo2Shape, "LFO 2 wave", 0, 5, 0, kEnum, namedText<shapes>, namedFromText<shapes>},
    {kLfo2Rate, "LFO 2 rate", 0, 1, 0.33, kAuto, lfoText, lfoFromText},
    {kLfo3Shape, "LFO 3 wave", 0, 5, 0, kEnum, namedText<shapes>, namedFromText<shapes>},
    {kLfo3Rate, "LFO 3 rate", 0, 1, 0.43, kAuto, lfoText, lfoFromText},
    {kLfo4Shape, "LFO 4 wave", 0, 5, 0, kEnum, namedText<shapes>, namedFromText<shapes>},
    {kLfo4Rate, "LFO 4 rate", 0, 1, 0.53, kAuto, lfoText, lfoFromText},
    {kMacro1, "Macro 1", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kMacro2, "Macro 2", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kMacro3, "Macro 3", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kMacro4, "Macro 4", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kWheel, "Wheel", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kModScale, "Mod depth", 0, 1, 1, kAuto, units::percentText, units::percentFromText},
    {kRoute1Source, "1 Source", 0, 17, 0, kEnum, namedText<sources>, namedFromText<sources>},
    {kRoute1Dest, "1 Target", 0, 43, 0, kEnum, namedText<destinations>, namedFromText<destinations>},
    {kRoute1Depth, "1 Depth", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
    {kRoute2Source, "2 Source", 0, 17, 0, kEnum, namedText<sources>, namedFromText<sources>},
    {kRoute2Dest, "2 Target", 0, 43, 0, kEnum, namedText<destinations>, namedFromText<destinations>},
    {kRoute2Depth, "2 Depth", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
    {kRoute3Source, "3 Source", 0, 17, 0, kEnum, namedText<sources>, namedFromText<sources>},
    {kRoute3Dest, "3 Target", 0, 43, 0, kEnum, namedText<destinations>, namedFromText<destinations>},
    {kRoute3Depth, "3 Depth", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
    {kRoute4Source, "4 Source", 0, 17, 0, kEnum, namedText<sources>, namedFromText<sources>},
    {kRoute4Dest, "4 Target", 0, 43, 0, kEnum, namedText<destinations>, namedFromText<destinations>},
    {kRoute4Depth, "4 Depth", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
    {kRoute5Source, "5 Source", 0, 17, 0, kEnum, namedText<sources>, namedFromText<sources>},
    {kRoute5Dest, "5 Target", 0, 43, 0, kEnum, namedText<destinations>, namedFromText<destinations>},
    {kRoute5Depth, "5 Depth", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
    {kRoute6Source, "6 Source", 0, 17, 0, kEnum, namedText<sources>, namedFromText<sources>},
    {kRoute6Dest, "6 Target", 0, 43, 0, kEnum, namedText<destinations>, namedFromText<destinations>},
    {kRoute6Depth, "6 Depth", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
    {kRoute7Source, "7 Source", 0, 17, 0, kEnum, namedText<sources>, namedFromText<sources>},
    {kRoute7Dest, "7 Target", 0, 43, 0, kEnum, namedText<destinations>, namedFromText<destinations>},
    {kRoute7Depth, "7 Depth", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
    {kRoute8Source, "8 Source", 0, 17, 0, kEnum, namedText<sources>, namedFromText<sources>},
    {kRoute8Dest, "8 Target", 0, 43, 0, kEnum, namedText<destinations>, namedFromText<destinations>},
    {kRoute8Depth, "8 Depth", -1, 1, 0, kAuto, bipolarText, bipolarFromText},
};

// Where a reset puts a setting: at nothing or in the middle where it has that, and else at a round number. What is not
// here goes back to where the synth starts, which is such a value.
constexpr double kOneKilohertz = 0.56632333478, k5ms = 0.0928379662827, k100ms = 0.2705519609,
                 k200ms = 0.34144700937, k300ms = 0.391077368172, kOneHertz = 0.5;
double resetValue(clap_id id, double start)
{
    switch (id)
    {
    case kDetune: case kResonance: case kFilterEnv: case kKeyTrack: case kLfoPitch: case kOsc2Phase: case kBRes:
    case kUni1Detune: case kUni1Phase: case kUni2Detune: case kUni2Phase:
        return 0.;
    case kMix1: case kSustain: case kUni1Width: case kUni2Width:
        return 1.;
    case kMix2: case kUni1Blend: case kUni2Blend:
        return .5;
    case kCutoff: case kBCutoff:
        return kOneKilohertz;
    case kLfoRate: case kLfo2Rate: case kLfo3Rate: case kLfo4Rate:
        return kOneHertz;
    case kAttack:
        return k5ms;
    case kPitchDecay:
        return k100ms;
    case kEnv2Decay: case kEnv2Release: case kEnv3Decay: case kEnv3Release:
        return k200ms;
    case kDecay: case kRelease:
        return k300ms;
    default:
        return start;
    }
}

// The six encoders of a page, from left to right. The panel stands over them in the same order, so settings that share
// a picture are neighbours. Keep the CLAP parameter IDs and the page IDs independent of this order.
const RemotePage kSynthPages[] = {
    {"Sound", {kOsc1, kOsc2, kDetune, kCutoff, kResonance, kLevel, kNone, kNone}},
    {"Mix", {kMix1, kMix2, kSub, kNoise, kDrive, kMode, kNone, kNone}},
    {"Amp Env", {kAttack, kDecay, kSustain, kRelease, kFilterEnv, kKeyTrack, kNone, kNone}},
    {"LFO", {kLfoRate, kLfoSync, kLfoPitch, kLfoFilter, kGlide, kPulse, kNone, kNone}},
    {"Drive", {kDriveCurve, kDrive, kCutoff, kResonance, kSub, kLevel, kNone, kNone}},
    {"Dynamics", {kInputTrim, kVelocityFilter, kCutoff, kFilterEnv, kDrive, kLevel, kNone, kNone}},
    {"Trigger", {kPitchStart, kPitchDecay, kOsc2Phase, kTrigger, kGlide, kAttack, kNone, kNone}},
    {"Filter Env", {kFilterDecay, kFilterEnv, kCutoff, kResonance, kLfoPhase, kNoteBlend, kNone, kNone}},
    {"Tuning", {kOsc2Interval, kSubInterval, kMix2, kSub, kDetune, kTuning, kNone, kNone}},
    {"Osc 1", {kOsc1, kOsc1Shape, kOsc1Morph, kMix1, kOsc1Warp, kOsc1WarpAmount, kNone, kNone}},
    {"Osc 2", {kOsc2, kOsc2Shape, kOsc2Morph, kMix2, kOsc2Warp, kOsc2WarpAmount, kNone, kNone}},
    {"Sub + Noise", {kSubShape, kSubWidth, kSubInterval, kSub, kNoiseColour, kNoise, kNone, kNone}},
    {"Unison 1", {kUni1Count, kUni1Detune, kUni1Blend, kUni1Width, kUni1Phase, kUni1Pan, kNone, kNone}},
    {"Unison 2", {kUni2Count, kUni2Detune, kUni2Blend, kUni2Width, kUni2Phase, kUni2Pan, kNone, kNone}},
    {"Filter A", {kFilterA, kADrive, kCutoff, kResonance, kAFm, kAWet, kNone, kNone}},
    {"Filter B", {kFilterB, kBDrive, kBCutoff, kBRes, kRouting, kBWet, kNone, kNone}},
    {"Env 2", {kEnv2Delay, kEnv2Attack, kEnv2Hold, kEnv2Decay, kEnv2Sustain, kEnv2Release, kNone, kNone}},
    {"Env 3", {kEnv3Delay, kEnv3Attack, kEnv3Hold, kEnv3Decay, kEnv3Sustain, kEnv3Release, kNone, kNone}},
    {"LFO 2-4", {kLfo2Shape, kLfo2Rate, kLfo3Shape, kLfo3Rate, kLfo4Shape, kLfo4Rate, kNone, kNone}},
    {"Macros", {kMacro1, kMacro2, kMacro3, kMacro4, kWheel, kModScale, kNone, kNone}},
    {"Routes 1 + 2", {kRoute1Source, kRoute1Dest, kRoute1Depth, kRoute2Source, kRoute2Dest, kRoute2Depth, kNone, kNone}},
    {"Routes 3 + 4", {kRoute3Source, kRoute3Dest, kRoute3Depth, kRoute4Source, kRoute4Dest, kRoute4Depth, kNone, kNone}},
    {"Routes 5 + 6", {kRoute5Source, kRoute5Dest, kRoute5Depth, kRoute6Source, kRoute6Dest, kRoute6Depth, kNone, kNone}},
    {"Routes 7 + 8", {kRoute7Source, kRoute7Dest, kRoute7Depth, kRoute8Source, kRoute8Dest, kRoute8Depth, kNone, kNone}},
};
static_assert(sizeof kSynthPages / sizeof *kSynthPages == kSynthBanks);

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
    "0.7.0",
    "Monophonic subtractive synthesizer laid out for ARM NEON",
    kSynthFeatures};

namespace
{
const PluginDef kSynthDef = {&kSynthDescriptor, kSynthParams, paramCountOf(kSynthParams), kSynthPages, kSynthBanks, false, 1,
                              resetValue};
}

Synth::Synth(const clap_host_t* host) : PluginBase(host, kSynthDef) {}

// The filter in the window of Sound, Drive and Filter env is the one that the panel shows there.
clap_id Synth::encoder(uint32_t page, uint32_t slot) const
{
    const clap_id id = PluginBase::encoder(page, slot);
    if (!screen_.showsFilterB() || (page != 0 && page != 4 && page != 7))
        return id;
    return id == kCutoff ? kBCutoff : id == kResonance ? kBRes : id;
}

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
    inputTrim_ = units::gain(appliedValue(synthIndex(kInputTrim)));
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
    for (int i = 0; i < 2; ++i)
    {
        warp_.osc[i] = {};
        warp_.osc[i].shape = valueOf(i ? kOsc2Shape : kOsc1Shape);
        warp_.osc[i].morph = valueOf(i ? kOsc2Morph : kOsc1Morph);
        warp_.osc[i].mode = choice(valueOf(i ? kOsc2Warp : kOsc1Warp), kWarpModes);
        warp_.osc[i].amount = valueOf(i ? kOsc2WarpAmount : kOsc1WarpAmount);
    }
    for (int i = 0; i < 2; ++i)
    {
        auto& w = warp_.osc[i];
        const int wave = prepareShape(w, i ? wave2_ : wave1_);
        tuneWarp(w, wave, 0, phaseOf(Sources::pulseWidth(sources_.pulse.value())));
    }
    warp_.subShape = static_cast<int>(valueOf(kSubShape));
    warp_.subPw = phaseOf(subWidth(valueOf(kSubWidth)));
    warp_.noiseColour = static_cast<int>(valueOf(kNoiseColour));
    warp_.low = warp_.mid = warp_.high = 0.f;
    for (uint32_t i = kUni1Count; i <= kSynthParamCount; ++i)
        stereo_.param[i] = valueOf(static_cast<SynthParam>(i));
    stereo_.running = false;
    stereo_.refresh();
    featured_ = warp_.active() || stereo_.enabled;
    clearVoices();
}

// Fold trim into the four existing 10 ms ramps. A trim change leaves the stored
// mix and the filter opening alone. The output Level remains independent.
KERF_AUDIO_SHIFT(setSourceLevels)
KERF_AUDIO_CODE(setSourceLevels) void Synth::setSourceLevels(bool snap)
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

KERF_AUDIO_SHIFT(onParamChanged)
KERF_AUDIO_CODE(onParamChanged) void Synth::onParamChanged(uint32_t index, double v)
{
    // PluginBase already rounded and clamped every stepped value.
    // The event slicer verifies the contiguous id layout at compile time.
    // Edit also shows parameters that take effect on the next note.
    if (hostScreen_)
        screenChanged();
    const clap_id id = index + 1;
    // A range test, not switch cases: features added later leave this function's code as it is.
    if (id >= kFirstFeatureParam)
    {
        featureParamChanged(id, v);
        return;
    }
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
KERF_AUDIO_SHIFT(updateRate)
KERF_AUDIO_CODE(updateRate) void Synth::updateRate(clap_id id, float value)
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

KERF_AUDIO_SHIFT(decayMultiplier)
KERF_AUDIO_CODE(decayMultiplier) float Synth::decayMultiplier(float amount) const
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

KERF_AUDIO_SHIFT(advanceControls)
KERF_AUDIO_CODE(advanceControls) void Synth::advanceControls(uint32_t n)
{
    cutoff_.advance(n);
    resonance_.advance(n);
    detune_.advance(n);
    filtEnv_.advance(n);
    keyTrack_.advance(n);
    lfoPitch_.advance(n);
    lfoFilter_.advance(n);
}

KERF_AUDIO_SHIFT(voiceRampsSettled)
KERF_AUDIO_CODE(voiceRampsSettled) bool Synth::voiceRampsSettled() const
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

KERF_AUDIO_SHIFT(cutoffHz)
#if defined(__arm__) && ! defined(__aarch64__)
// Align the sweep conversion and its double-precision literal pool
// to the unit's 32-byte instruction and data cache lines.
__attribute__((aligned(32)))
#endif
KERF_AUDIO_CODE(cutoffHz) float Synth::cutoffHz(float v) const
{
    if (v != lastCutoff_)
    {
        lastCutoff_ = v;
        cutoffHz_ = units::cutoffHz(v);
    }
    return cutoffHz_;
}

KERF_AUDIO_SHIFT(onProcess)
KERF_AUDIO_CODE(onProcess) clap_process_status Synth::onProcess(const clap_process_t* p)
{
    if (p->transport && (p->transport->flags & CLAP_TRANSPORT_HAS_TEMPO) && p->transport->tempo != tempo_
        && std::isfinite(p->transport->tempo) && p->transport->tempo > 0.0)
    {
        const double clamped = std::clamp(p->transport->tempo, 1.0, 1000.0);
        if (clamped != tempo_)
        {
            tempo_ = clamped;
            if (sync_ != 0)
                updateLfoInc();
        }
    }

    if (p->audio_outputs_count < 1 || p->audio_outputs == nullptr || !p->audio_outputs[0].channel_count
        || p->audio_outputs[0].data32 == nullptr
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

KERF_AUDIO_SHIFT(handle)
KERF_AUDIO_CODE(handle) void Synth::handle(const clap_event_header_t* e, const clap_output_events_t* out)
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

KERF_AUDIO_SHIFT(adopt)
KERF_AUDIO_CODE(adopt) void Synth::adopt(const VoiceId& note, bool retriggerNote)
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

KERF_AUDIO_SHIFT(noteOn)
KERF_AUDIO_CODE(noteOn) void Synth::noteOn(const clap_event_note_t& n, const clap_output_events_t* out)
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

KERF_AUDIO_SHIFT(noteOff)
KERF_AUDIO_CODE(noteOff) void Synth::noteOff(const clap_event_note_t& n, bool choke, const clap_output_events_t* out)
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

KERF_AUDIO_SHIFT(expression)
KERF_AUDIO_CODE(expression) void Synth::expression(const clap_event_note_expression_t& n)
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
#include "synth_output.h"
} // namespace

// A short smoothstep from the last output to the incoming note. The blend
// ends at the dry signal with zero slope and never needs a second voice.
KERF_AUDIO_SHIFT(blendNotes)
KERF_AUDIO_CODE(blendNotes) void Synth::blendNotes(float* left, float* right, uint32_t n)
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

KERF_AUDIO_SHIFT(render)
KERF_AUDIO_CODE(render) void Synth::render(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out)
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
            // A feature keeps the prepared block invalid from the edit that turns it on, so this is the first span.
            if (featured_)
            {
                renderFeatures(left, right, frames, time, out);
                return;
            }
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
    double patch[kSynthParamCount];
    if (factoryPatch(key, kSynthParams, patch))
    {
        setAllFromMain(patch);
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
