// SPDX-License-Identifier: MIT
//
// Kerf is one voice. The envelope and the filter recurrence stay a chain, one sample depending on the last.
// The four filter coefficients are one NEON register: a1, a2, a3 and k glide together. On the Cortex-A9 that
// register op issues as two 64-bit beats, which is the width of the NEON pipe. The oscillator phase is a 32-bit
// counter, so a wrap is an integer add and the band-limit polynomial runs only on an edge.
//
// Pitch and the filter retune every kControlFrames of this voice's own life, so a host that cuts the block into
// any sizes from 1 to 64 hears the same signal (SPEC 3, Audio).
#pragma once

#include <cstdint>

namespace kerf
{

constexpr int kVoices = 1;
constexpr uint32_t kControlFrames = 16;
constexpr float kSourceScale = 1.f;
constexpr float kVoiceTrim = 1.15f;
constexpr uint32_t kSnap = 0xFFFFFFFFu;
constexpr float kStereoWidth = 0.35f;
constexpr float kFilterEnvOctaves = 5.f;
constexpr float kPressureOctaves = 2.f;

// Fraction of a cycle in [0, 1) as a 32-bit phase. 1 is the same point as 0.
// 2^32 is an exact power of two, so single-precision scaling only shifts the IEEE 754 exponent (bit-identical to double).
inline uint32_t phaseOf(float unit)
{
    if (!(unit > 0.f) || unit >= 1.f)
        return 0;
    return static_cast<uint32_t>(unit * 4294967296.0f);
}

inline float phaseUnit(uint32_t phase)
{
    return static_cast<float>(phase) * (1.f / 4294967296.0f);
}

enum Stage : uint32_t
{
    kEnvOff = 0,
    kEnvAttack,
    kEnvDecay,
    kEnvSustain,
    kEnvRelease,
    kEnvChoke
};

// One monophonic voice: exactly four 32-byte L1 data-cache lines (128 bytes, no tail padding).
// Line 0: oscillator phase and step vectors (16-byte aligned Q registers).
// Line 1: filter coefficients and targets (16-byte aligned Q registers).
// Line 2: filter state, boost, envelope and output gain (8-byte aligned D-register pairs).
// Line 3: PolyBLEP reciprocals, noise state, control-rate pitch/LFO and lifecycle counters.
struct alignas(32) Voice
{
    uint32_t phase1 = 0, phase2 = 0, phaseSub = 0, phasePad = 0;
    uint32_t step1 = 0, step2 = 0, stepSub = 0, stepPad = 0;
    float a1 = 1, a2 = 0, a3 = 0, k = 1.7f;
    float a1t = 0, a2t = 0, a3t = 0, kt = 0;
    float s1 = 0, s2 = 0;
    float boost = 1, boostT = 1;
    float amp = 0, fall = 0;
    float gainL = 0, gainR = 0;
    float inv1 = 1, inv2 = 1, invSub = 1;
    uint32_t rng = 1;
    float currentSemi = 0, lfoPhase = 0;
    uint32_t until = 0, stage = kEnvOff;
};

struct VoiceId
{
    int16_t port = 0, channel = 0, key = 0;
    int32_t noteId = -1;
    uint32_t order = 0;
    float velocity = 0, bend = 0, pressure = 0;
};

struct alignas(32) Frame
{
    float cutoffHz = 1000.f;
    float resonance = 0.f;
    float mix1 = 0.f, mix2 = 0.f, mixSub = 0.f, mixNoise = 0.f;
    float driveGain = 1.f;
    float pw = 0.5f;
    float detune = 0.f;
    float filtEnv = 0.f;
    float keyTrack = 0.f;
    float lfoInc = 0.f;
    float lfoPitch = 0.f;
    float lfoFilter = 0.f;
    float attackStep = 0.f;
    float decayStep = 0.f;
    float sustain = 0.f;
    float glideCoeff = 0.f;
    float bend = 0.f;
    float pressure = 0.f;
    float mLp = 1.f, mBp = 0.f, mHp = 0.f, mNotch = 0.f;
    int wave1 = 0;
    int wave2 = 0;
};

struct EndEvent
{
    uint32_t frame;
    uint32_t voice;
    int16_t port, channel, key;
    int32_t noteId;
};

enum class Kernel
{
    Scalar,
    Neon
};

inline bool neonCompiled()
{
#if defined(__ARM_NEON)
    return true;
#else
    return false;
#endif
}

inline Kernel nativeKernel()
{
    return neonCompiled() ? Kernel::Neon : Kernel::Scalar;
}

// Adds the voice onto left and right (the caller zeroes them). An end is reported on the frame the envelope
// reaches silence. ends may be null when reportEnds is false.
// frameStride 0 reads frames[0] for the whole block (settled knobs). Any other value reads frames[frame].
void renderVoice(Kernel kernel, Voice& voice, const VoiceId& id, bool reportEnds, const Frame* frames, uint32_t nframes,
                 float sampleRate, float* left, float* right, EndEvent* ends, uint32_t* endCount,
                 uint32_t frameStride = 1);

} // namespace kerf
