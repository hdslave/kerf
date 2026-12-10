// SPDX-License-Identifier: MIT
//
// Kerf is one voice. The filter and the envelope are a chain, so each sample stays on the scalar VFP unit.
// A PolyBLEP edge is zero except for the samples that land inside one phase increment of a wrap. One voice
// predicts that miss, so the correction is a scalar early-out rather than a NEON call. A call would bounce the
// phases through the stack on every sample, and on softfp that move between VFP and the core registers costs
// more than the polynomial.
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
inline uint32_t phaseOf(float unit)
{
    if (!(unit > 0.f) || unit >= 1.f)
        return 0;
    return static_cast<uint32_t>(static_cast<double>(unit) * 4294967296.0);
}

inline float phaseUnit(uint32_t phase)
{
    return static_cast<float>(static_cast<double>(phase) * (1.0 / 4294967296.0));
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

// One monophonic voice. Aligned so the hot state occupies four data-cache lines and does not straddle a fifth.
struct alignas(32) Voice
{
    // 32-bit phase. A full cycle is 2^32, so the wrap is the add itself and the edge test is an integer compare.
    uint32_t phase1 = 0, phase2 = 0, phaseSub = 0;
    float inc1 = 0, inc2 = 0, incSub = 0;
    float inv1 = 1, inv2 = 1, invSub = 1;
    float s1 = 0, s2 = 0;
    float a1 = 1, a2 = 0, a3 = 0, k = 1.7f;
    float a1t = 0, a2t = 0, a3t = 0, kt = 0;
    float boost = 1, boostT = 1;
    float amp = 0, fall = 0;
    float gainL = 0, gainR = 0;
    float currentSemi = 0, lfoPhase = 0;
    uint32_t rng = 1, until = 0, stage = kEnvOff;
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
