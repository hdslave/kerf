// SPDX-License-Identifier: MIT
// Oscillator warps. This unit includes engine.cpp for its helpers and compiles the warped voice loop apart from the
// plain loops: in one unit, the loop's inlined copies of the shared helpers changed how GCC compiled the plain
// kernels, and a patch with both warps Off must run exactly the code it ran before. The SP-16 code placement is
// switched off here, so this unit's copies of placed helpers go to ordinary .text and the placed audio code keeps
// its order and its cache lines.
#pragma once
#include "audio_code.h"
#undef KERF_AUDIO_CODE
#undef KERF_AUDIO_SHIFT
#define KERF_AUDIO_CODE(function)
#define KERF_AUDIO_SHIFT(function)
#define KERF_WARP_UNIT 1
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "engine.cpp"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

// Whole runs of samples in vectors. Without NEON the scalar loops do the same.
#if defined(__ARM_NEON)
#define KERF_WAVE_RUNS 1
#else
#define KERF_WAVE_RUNS 0
#endif

namespace kerf
{
namespace
{
#if KERF_WAVE_RUNS
// acc + a * b and acc - a * b, with the product rounded first as in the scalar code.
KERF_INLINE float32x4_t mla4(float32x4_t acc, float32x4_t a, float32x4_t b)
{
#if defined(__arm__) && ! defined(__aarch64__)
    return vmlaq_f32(acc, a, b);
#else
    return vaddq_f32(acc, vmulq_f32(a, b));
#endif
}

KERF_INLINE float32x4_t mls4(float32x4_t acc, float32x4_t a, float32x4_t b)
{
#if defined(__arm__) && ! defined(__aarch64__)
    return vmlsq_f32(acc, a, b);
#else
    return vsubq_f32(acc, vmulq_f32(a, b));
#endif
}

template <int lane>
KERF_INLINE float32x4_t mla4Lane(float32x4_t acc, float32x4_t a, float32x2_t b)
{
#if defined(__arm__) && ! defined(__aarch64__)
    return vmlaq_lane_f32(acc, a, b, lane);
#else
    return vaddq_f32(acc, vmulq_lane_f32(a, b, lane));
#endif
}

KERF_INLINE float32x4_t phaseUnit4(uint32x4_t phase) { return vcvtq_n_f32_u32(phase, 32); }
#endif

// Fold onto a quarter cycle, then evaluate sin(x) for |x| <= pi/2. Start at the crest
// so the sine and triangle reinforce one another across the first third of the morph.
KERF_INLINE float sinePhase(uint32_t phase)
{
    const float x = (4.f * __builtin_fabsf(phaseUnit(phase) - .5f) - 1.f) * 1.570796327f;
    const float x2 = x * x;
    return x * (1.f + x2 * (-.166666667f + x2 * (.0083333333f + x2 * (-.0001984127f +
                x2 * (.000002755732f - x2 * .0000000250521f)))));
}

// All partials use the same phase and step. The saw and pulse share the wrap residual.
// For Sync and Squeeze the caller corrects the outer edge instead.
enum Edge { Normal, Inner, Raw };
template <Edge E>
KERF_NOINLINE float shaped(const WarpOsc& w, uint32_t phase, uint32_t step, uint32_t pw)
{
    const float t = phaseUnit(phase);
    float y = w.sine != 0.f ? w.sine * sinePhase(phase) : 0.f;
    if (w.tri != 0.f)
    {
        float triangle = 4.f * __builtin_fabsf(t - .5f) - 1.f;
        if constexpr (E == Normal)
            triangle -= blampPhase(phase, step);
        if constexpr (E != Raw)
            triangle += blampPhase(phase + 0x80000000u, step);
        y += w.tri * triangle;
    }
    if (w.saw != 0.f || w.square != 0.f)
    {
        y += w.saw * ((t + t) - 1.f);
        if (w.square != 0.f)
        {
            float square = phase < pw ? 1.f : -1.f;
            if constexpr (E != Raw)
                square -= blepPhase(phase - pw, step);
            y += w.square * square;
        }
        if constexpr (E == Normal)
            y += (w.square - w.saw) * blepPhase(phase, step);
    }
    return y;
}

KERF_INLINE float source(const WarpOsc& w, int wave, uint32_t phase, uint32_t step, uint32_t pw)
{
    return wave == kMorphWave ? shaped<Normal>(w, phase, step, pw) : oscScaled(wave, phase, step, pw, 1.f);
}

KERF_INLINE float subSample(const WarpVoice& warp, uint32_t phase, uint32_t step, float gain)
{
    switch (warp.subShape)
    {
    case kSubSine: return sinePhase(phase) * (1.41421356f * gain);
    case kSubTriangle: return trianglePhase(phase, step, 1.73205081f * gain);
    case kSubSaw: return sawPhase(phase, step, 1.73205081f * gain);
    case kSubPulse:
        return (squarePhase(phase, step, warp.subPw, 1.f) - (2.f * phaseUnit(warp.subPw) - 1.f)) * gain;
    default: return squarePhase(phase, step, 0x80000000u, gain);
    }
}

// The mixer already subtracts one noise gain in biasPre. Filter zero-centred
// white noise and add that offset back. The RNG advances even when muted.
KERF_INLINE float coloured(WarpVoice& w, float unipolar)
{
    if (w.noiseColour == kWhite)
        return unipolar;
    const float x = unipolar - 1.f;
    if (w.noiseColour == kPink)
    {
        // Three decade-spaced smoothers with progressively lower weights.
        w.low += .002f * (x - w.low);
        w.mid += .02f * (x - w.mid);
        w.high += .2f * (x - w.high);
        return 1.f + ((w.low * 12.f + w.mid * 3.8f) + (w.high * 1.2f + x * .22f));
    }
    w.low += .055f * (x - w.low);
    w.high += .42f * (x - w.high);
    return 1.f + 2.25f * (w.high - w.low);
}

// The waveforms with no band limit, at unit gain, for samples where a warp adds its own correction.
KERF_INLINE float naiveWave(const WarpOsc& w, int wave, uint32_t phase, uint32_t pw)
{
    if (wave == kMorphWave)
        return shaped<Raw>(w, phase, 0, pw);
    if (wave == 1)
        return phase < pw ? 1.f : -1.f;
    const float t = phaseUnit(phase);
    if (wave == 2)
        return (4.f * __builtin_fabsf(t - 0.5f)) - 1.f;
    return (t + t) - 1.f;
}

// A warped step in cycles as a phase step, inside the oscillators' range so the two sides of an edge never overlap.
KERF_INLINE uint32_t warpStep(float cycles)
{
    if (!(cycles > kMinInc))
        cycles = kMinInc;
    else if (cycles > kMaxInc)
        cycles = kMaxInc;
    return static_cast<uint32_t>(cycles * 4294967296.f);
}

// A fraction of a cycle as a phase. A float below 1 times 2^32 stays below 2^32.
KERF_INLINE uint32_t unitPhase(float t)
{
    if (!(t > 0.f))
        return 0;
    if (t >= 1.f)
        return 0xffffffffu;
    return static_cast<uint32_t>(t * 4294967296.f);
}

// 2^x for the warp amounts (|x| <= 8), within about 0.02 %: plenty for a shape, and no library call.
KERF_INLINE float warpExp2(float x)
{
    const int n = static_cast<int>(x + 8.f) - 8;
    const float f = x - static_cast<float>(n);
    const float p =
        1.f + f * (0.693147182f + f * (0.240226507f + f * (0.0555041087f + f * (0.00961812911f + f * 0.00133335581f))));
    const uint32_t bits = static_cast<uint32_t>(n + 127) << 23;
    float scale;
    std::memcpy(&scale, &bits, sizeof scale);
    return p * scale;
}

// One oscillator's unscaled output through its warp. other is the other oscillator's unscaled output.
KERF_INLINE float warpedOsc(WarpOsc& w, int wave, uint32_t phase, uint32_t step, uint32_t pw, float other)
{
    switch (w.mode)
    {
    case kWarpSync:
    case kWarpWindow:
    {
        // The copy's phase is the oscillator's phase times the ratio, so it restarts exactly when the oscillator
        // wraps. Its own edges use its own step.
        const uint32_t copy = static_cast<uint32_t>((static_cast<uint64_t>(phase) * w.ratioQ16) >> 16);
        const uint32_t copyStep = static_cast<uint32_t>((static_cast<uint64_t>(step) * w.ratioQ16) >> 16);
        if (w.mode == kWarpWindow)
        {
            const float t = phaseUnit(phase);
            const float u = t * (1.f - t);
            return source(w, wave, copy, copyStep, pw) * ((16.f * u) * u);
        }
        // Beside the reset the copy jumps by w.jump, corrected at the oscillator's own step.
        if (__builtin_expect(nearWrap(phase, step), 0))
            return naiveWave(w, wave, copy, pw) + (0.5f * w.jump) * blepPhase(phase, step);
        return source(w, wave, copy, copyStep, pw);
    }
    case kWarpBendUp:
    case kWarpBendDown:
    {
        // t / (k + t (1 - k)) runs from 0 to 1 with slope 1/k at the start and k at the end.
        const float t = phaseUnit(phase);
        const float q = 1.f / (w.k + t * (1.f - w.k));
        const float slope = (w.k * q) * q;
        return source(w, wave, unitPhase(t * q), warpStep(phaseUnit(step) * slope), pw);
    }
    case kWarpAsymUp:
    case kWarpAsymDown:
    {
        const float t = phaseUnit(phase);
        if (t < w.split)
            return source(w, wave, unitPhase(t * w.slopeA), w.stepA, pw);
        return source(w, wave, unitPhase(0.5f + (t - w.split) * w.slopeB), w.stepB, pw);
    }
    case kWarpSqueeze:
    {
        // The cycle plays between phase 0 and w.edge, then the output rests at zero. The jumps into and out of the
        // rest are corrected at the oscillator's step, the waveform's own inner edges at the squeezed step.
        float y = 0.f;
        if (phase < w.edge)
        {
            const uint32_t inner = unitPhase(phaseUnit(phase) * w.scale);
            y = wave == kMorphWave ? shaped<Inner>(w, inner, w.stepA, pw) : naiveWave(w, wave, inner, pw);
            if (wave == 1)
                y -= blepPhase(inner - pw, w.stepA);
            else if (wave == 2)
                y += blampPhase(inner + 0x80000000u, w.stepA);
        }
        return (y + (0.5f * w.jump) * blepPhase(phase - w.edge, step)) + (0.5f * w.startJump) * blepPhase(phase, step);
    }
    case kWarpFm:
    {
        // Phase modulation by up to w.depth cycles. The edges use the step the phase took since the last sample.
        const int32_t offset = static_cast<int32_t>(other * (w.depth * 268435456.f));
        const uint32_t warped = phase + (static_cast<uint32_t>(offset) << 4);
        const int32_t moved = static_cast<int32_t>(warped - w.lastPhase);
        w.lastPhase = warped;
        return source(w, wave, warped, warpStep(static_cast<float>(moved) * (1.f / 4294967296.f)), pw);
    }
    case kWarpQuantize:
    {
        const float y = source(w, wave, phase, step, pw);
        return static_cast<float>(static_cast<int>(y * w.levels + 1024.5f) - 1024) * w.invLevels;
    }
    default:
        return source(w, wave, phase, step, pw);
    }
}

// Match the original wave gains and pulse centering at the mix point. The
// proportion of square in the morph determines how much pulse bias to remove.
KERF_INLINE float featureMix(SampleCoeffs& c, const Frame& f, const WarpVoice& warp)
{
    const float drive = mixFrom(c, f);
    if (f.wave1 != kMorphWave && f.wave2 != kMorphWave)
        return drive;
    const float pre = 1.15f + drive * 2.4f;
    auto adjust = [&](int i, int wave, float level, float& gain) {
        if (wave != kMorphWave)
            return wave == 1 ? kSquareGain * level : 0.f;
        const auto& w = warp.osc[i];
        const float scaled = w.gain * level;
        gain = scaled * pre;
        return w.square * scaled;
    };
    const float a = adjust(0, f.wave1, f.mix1, c.gain1);
    const float b = adjust(1, f.wave2, f.mix2, c.gain2);
    const float dc = 2.f * phaseUnit(c.pwPhase) - 1.f;
    c.biasPre = (dc == 0.f ? 0.f : -(dc * (a + b)) * pre) - c.noiseDrive;
    return drive;
}

} // namespace
} // namespace kerf
