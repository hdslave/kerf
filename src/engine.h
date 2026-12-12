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

#include "dsp.h"

#include <cstdint>

namespace kerf
{

constexpr int kVoices = 1;
constexpr uint32_t kControlFrames = 16;
constexpr float kSourceScale = 1.f;
constexpr float kVoiceTrim = 1.15f;
constexpr uint32_t kSnap = 0xFFFFFFFFu;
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
// Line 2: filter state, boost, envelope and centered gain (8-byte aligned pairs).
// Line 3: pitch and filter envelopes, noise state, control-rate pitch/LFO and lifecycle counters.
struct alignas(32) Voice
{
    uint32_t phase1 = 0, phase2 = 0, phaseSub = 0, phasePad = 0;
    uint32_t step1 = 0, step2 = 0, stepSub = 0, stepPad = 0;
    float a1 = 1, a2 = 0, a3 = 0, k = 1.7f;
    float a1t = 0, a2t = 0, a3t = 0, kt = 0;
    float s1 = 0, s2 = 0;
    float boost = 1, boostT = 1;
    float amp = 0, fall = 0;
    float gain = 0, filterKeep = 0;
    float pitchOffset = 0, pitchKeep = 0, filterDecay = 0;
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
    float smooth = 0.f; // 0 = original drive, 1 = smooth, ramped between modes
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
    // Interval ratios stay fixed for the duration of a connected phrase.
    float osc2Ratio = 1.f, subRatio = .5f;
};

// Only these ramps change the input to the filter between voice control ticks.
struct Sources
{
    Ramp mix1, mix2, sub, noise, drive, smooth, pulse;

    bool settled() const
    {
        return mix1.settled() && mix2.settled() && sub.settled() && noise.settled() && drive.settled() &&
               smooth.settled() && pulse.settled();
    }
    void advance(uint32_t n)
    {
        mix1.advance(n);
        mix2.advance(n);
        sub.advance(n);
        noise.advance(n);
        drive.advance(n);
        smooth.advance(n);
        pulse.advance(n);
    }
    static float pulseWidth(float value)
    {
        // Match the original control mapping on AArch64 even when called
        // from engine.cpp, where the filter requires FP contraction off.
#if defined(__aarch64__) && defined(__FP_FAST_FMAF)
        return std::fma(0.9f, value, 0.05f);
#else
        return 0.05f + 0.9f * value;
#endif
    }
    void read(Frame& f) const
    {
        f.mix1 = mix1.value() * kSourceScale;
        f.mix2 = mix2.value() * kSourceScale;
        f.mixSub = sub.value() * kSourceScale;
        f.mixNoise = noise.value() * kSourceScale;
        f.driveGain = drive.value();
        f.smooth = smooth.value();
        f.pw = pulseWidth(pulse.value());
    }
};

// Call Sources::read first. Render one span up to the next control tick. Returns the number of frames rendered
// through the end of the note and advances the source ramps over the whole span.
uint32_t renderSources(Voice& voice, const VoiceId& id, Frame& frame, Sources& sources,
                       uint32_t count, float sampleRate, float* out);

struct EndEvent
{
    uint32_t frame;
    uint32_t voice;
    int16_t port, channel, key;
    int32_t noteId;
};

// Values the sample and control loops read across a settled block, built once so invariant divisions/exp2 stay cold.
// coeffsFrom writes every field, so there is no need to copy a default object before each call.
struct alignas(32) SampleCoeffs
{
    alignas(16) float sqMix[4];
    alignas(16) uint32_t pwVec[4];
    alignas(8) float drivePair[2];
    alignas(8) float capGain[2];
    alignas(8) float mul2S[2];
    uint32_t pwPhase;
    float attack, decay, sustain;
    float gain1, gain2, gainSub, biasPre;
    float noiseDrive, curve, limit;
#if defined(__arm__) && ! defined(__aarch64__)
    const uint32_t* loop;
    float subPlus, subMinus;
    bool skipSub;
    // A per-voice cache, valid only after an actual static retune with
    // these coefficients. Rebuilding the block always resets this flag.
    mutable bool parked;
#endif
    alignas(8) float hzBase;
    float k, boost;
    float lfoStep, freqToInc, hzToRad;
    float targetSemi, baseOct, filtEnvOct, voiceGain, gainB;
    float mLp, mBp, mHp, mNotch;
    int wave1, wave2;
};
// A snapshot of block-invariant inputs, never of oscillator, envelope or filter state.
struct Prepared
{
    Frame frame;
    SampleCoeffs coeffs;
    bool valid = false;
};

void renderPrepared(Voice& voice, const VoiceId& id, Prepared& block, uint32_t nframes, float sampleRate,
                    float* mono, EndEvent* ends, uint32_t* endCount);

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

// Renders a centered voice into two cleared buffers for the reference tests. An end is reported when the envelope
// reaches silence. ends may be null when reportEnds is false.
// frameStride 0 reads frames[0] for the whole block (settled knobs). Any other value reads frames[frame].
void renderVoice(Kernel kernel, Voice& voice, const VoiceId& id, bool reportEnds, const Frame* frames, uint32_t nframes,
                 float sampleRate, float* left, float* right, EndEvent* ends, uint32_t* endCount,
                 uint32_t frameStride = 1);

} // namespace kerf
