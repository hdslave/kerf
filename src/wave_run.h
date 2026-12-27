// SPDX-License-Identifier: MIT
// One oscillator from one control tick to the next, four samples at a time. A run has three passes: the phase that
// each sample reads, the waveform at those phases, and the edges. Almost all samples lie away from an edge, and there
// the band-limited waveform is the plain one. The few that don't take the scalar functions, so every sample has the
// bits that warpedOsc gives.
//
// Phases never get small enough for NEON's flush to zero to matter: the least step of a phase is 2^-32.
// Every pass fills up its last group of four. The buffers hold kControlFrames samples.
#pragma once
#include "wave_core.h"

#if KERF_WAVE_RUNS
namespace kerf
{
namespace
{
static_assert(kControlFrames % 4 == 0);

// These saturate, just as unitPhase does below 0 and from 1 on.
KERF_INLINE uint32x4_t unitPhase4(float32x4_t t) { return vcvtq_n_u32_f32(t, 32); }
KERF_INLINE uint32x4_t warpStep4(float32x4_t cycles)
{
    return unitPhase4(vminq_f32(vmaxq_f32(cycles, vdupq_n_f32(kMinInc)), vdupq_n_f32(kMaxInc)));
}

// 1 / x. AArch32 has no vector division.
KERF_INLINE float32x4_t reciprocal4(float32x4_t x)
{
#if defined(__arm__) && ! defined(__aarch64__)
    register float32x4_t v asm("q0") = x;
    register float32x4_t one asm("q1") = vdupq_n_f32(1.f);
    asm("vdiv.f32 s0, s4, s0\n\t"
        "vdiv.f32 s1, s4, s1\n\t"
        "vdiv.f32 s2, s4, s2\n\t"
        "vdiv.f32 s3, s4, s3"
        : "+w"(v)
        : "w"(one));
    return v;
#else
    return vdivq_f32(vdupq_n_f32(1.f), x);
#endif
}

KERF_INLINE uint32x4_t ramp4(uint32_t phase, uint32_t step)
{
    const uint32_t from[4] = {phase, phase + step, phase + 2 * step, phase + 3 * step};
    return vld1q_u32(from);
}

// 4 |t - 1/2| - 1: a triangle, and the sine before its polynomial.
KERF_INLINE float32x4_t triangle4(float32x4_t t)
{
    const float32x4_t half = vabsq_f32(vsubq_f32(t, vdupq_n_f32(.5f)));
    return vsubq_f32(vmulq_f32(half, vdupq_n_f32(4.f)), vdupq_n_f32(1.f));
}
KERF_INLINE float32x4_t saw4(float32x4_t t) { return vsubq_f32(vaddq_f32(t, t), vdupq_n_f32(1.f)); }
KERF_INLINE float32x4_t square4(uint32x4_t phase, uint32x4_t pw)
{
    const uint32x4_t low = vshlq_n_u32(vcgeq_u32(phase, pw), 31); // the sign
    return vreinterpretq_f32_u32(vorrq_u32(low, vdupq_n_u32(0x3f800000u)));
}
KERF_INLINE float32x4_t sine4(float32x4_t triangle)
{
    const float32x4_t x = vmulq_f32(triangle, vdupq_n_f32(1.570796327f)), x2 = vmulq_f32(x, x);
    float32x4_t y = vsubq_f32(vdupq_n_f32(.000002755732f), vmulq_f32(x2, vdupq_n_f32(.0000000250521f)));
    y = mla4(vdupq_n_f32(-.0001984127f), x2, y);
    y = mla4(vdupq_n_f32(.0083333333f), x2, y);
    y = mla4(vdupq_n_f32(-.166666667f), x2, y);
    y = mla4(vdupq_n_f32(1.f), x2, y);
    return vmulq_f32(x, y);
}

// The pulse width, the same for a whole run or from an array.
struct Width
{
    uint32_t one;
    const uint32_t* each;
    uint32_t at(uint32_t j) const { return each ? each[j] : one; }
    KERF_INLINE uint32x4_t four(uint32_t j) const { return each ? vld1q_u32(each + j) : vdupq_n_u32(one); }
};

// Non-sine morph waveforms in their own frame so they never save d8-d15.
KERF_NOINLINE void plainMorphNoSine(const WarpOsc& w, const uint32_t* phase, Width pw, float* out, uint32_t n)
{
    const unsigned mask = (w.tri != 0.f ? 2u : 0u) | (w.saw != 0.f ? 4u : 0u) | (w.square != 0.f ? 8u : 0u);
    const float32x2_t wAB = vld1_f32(&w.sine); // {sine, tri}
    const float32x2_t wCD = vld1_f32(&w.saw);  // {saw, square}
    const float32x4_t zero = vdupq_n_f32(0.f);
    for (uint32_t j = 0; j < n; j += 4)
    {
        const uint32x4_t at = vld1q_u32(phase + j);
        const float32x4_t t = phaseUnit4(at);
        float32x4_t y = zero;
        if (mask & 2u)
            y = mla4Lane<1>(y, triangle4(t), wAB);
        if (mask & 4u)
            y = mla4Lane<0>(y, saw4(t), wCD);
        if (mask & 8u)
            y = mla4Lane<1>(y, square4(at, pw.four(j)), wCD);
        vst1q_f32(out + j, y);
    }
}

// Morph waveforms that include sine.
KERF_NOINLINE void plainMorphSine(const WarpOsc& w, const uint32_t* phase, Width pw, float* out, uint32_t n)
{
    const unsigned mask = (w.tri != 0.f ? 2u : 0u) | (w.saw != 0.f ? 4u : 0u) | (w.square != 0.f ? 8u : 0u);
    const float32x2_t wAB = vld1_f32(&w.sine); // {sine, tri}
    if (!mask)
    {
        for (uint32_t j = 0; j < n; j += 4)
            vst1q_f32(out + j, vmulq_lane_f32(sine4(triangle4(phaseUnit4(vld1q_u32(phase + j)))), wAB, 0));
        return;
    }
    const float32x2_t wCD = vld1_f32(&w.saw); // {saw, square}
    for (uint32_t j = 0; j < n; j += 4)
    {
        const uint32x4_t at = vld1q_u32(phase + j);
        const float32x4_t t = phaseUnit4(at);
        const float32x4_t triangle = triangle4(t);
        float32x4_t y = vmulq_lane_f32(sine4(triangle), wAB, 0);
        if (mask & 2u)
            y = mla4Lane<1>(y, triangle, wAB);
        if (mask & 4u)
            y = mla4Lane<0>(y, saw4(t), wCD);
        if (mask & 8u)
            y = mla4Lane<1>(y, square4(at, pw.four(j)), wCD);
        vst1q_f32(out + j, y);
    }
}

// The morph waveform with no band limit. Dispatch before entering either callee's register frame.
KERF_INLINE void plainMorph(const WarpOsc& w, const uint32_t* phase, Width pw, float* out, uint32_t n)
{
    if (w.sine == 0.f)
        plainMorphNoSine(w, phase, pw, out, n);
    else
        plainMorphSine(w, phase, pw, out, n);
}

// The waveform with no band limit.
KERF_NOINLINE void plainWaves(const WarpOsc& w, int wave, const uint32_t* phase, Width pw, float* out, uint32_t n)
{
    if (wave == 1)
    {
        if (pw.each)
        {
            const uint32_t* pws = pw.each;
            for (uint32_t j = 0; j < n; j += 4)
                vst1q_f32(out + j, square4(vld1q_u32(phase + j), vld1q_u32(pws + j)));
        }
        else
        {
            const uint32x4_t one = vdupq_n_u32(pw.one);
            for (uint32_t j = 0; j < n; j += 4)
                vst1q_f32(out + j, square4(vld1q_u32(phase + j), one));
        }
    }
    else if (wave == 2)
    {
        for (uint32_t j = 0; j < n; j += 4)
            vst1q_f32(out + j, triangle4(phaseUnit4(vld1q_u32(phase + j))));
    }
    else if (wave != kMorphWave)
    {
        for (uint32_t j = 0; j < n; j += 4)
            vst1q_f32(out + j, saw4(phaseUnit4(vld1q_u32(phase + j))));
    }
    else
        plainMorph(w, phase, pw, out, n);
}

// The edges of a waveform: where its cycle starts, at half of it, and at the pulse width.
enum { edgeStart = 1, edgeHalf = 2, edgeWidth = 4 };
KERF_INLINE int edgesOf(const WarpOsc& w, int wave)
{
    if (wave == kMorphWave)
        return (w.tri != 0.f ? edgeStart | edgeHalf : 0) | (w.saw != 0.f ? edgeStart : 0) |
               (w.square != 0.f ? edgeStart | edgeWidth : 0);
    return wave == 1 ? edgeStart | edgeWidth : wave == 2 ? edgeStart | edgeHalf : edgeStart;
}

// Whether one of n samples, `step` apart, is within a step of the edge. It may say yes for a step that is too long.
KERF_INLINE bool crosses(uint32_t phase, uint32_t step, uint32_t edge, uint32_t n)
{
    return step >= 0x0f000000u || phase - edge + step * n < step * (n + 1);
}
static_assert(uint64_t(0x0f000000u) * (kControlFrames + 1) < 1ull << 32);

// Four flags of 8 bits packed into one word.
KERF_INLINE uint32_t flags4(uint32x4_t mask)
{
    const uint16x4_t narrow = vmovn_u32(mask);
    return vget_lane_u32(vreinterpret_u32_u8(vmovn_u16(vcombine_u16(narrow, narrow))), 0);
}

// One sample near an edge. y is the plain waveform there.
template <Edge E>
KERF_INLINE float nearEdge(const WarpOsc& w, int wave, float y, uint32_t phase, uint32_t step, uint32_t pw)
{
    if (wave == kMorphWave)
        return shaped<E>(w, phase, step, pw);
    if constexpr (E == Normal)
    {
        if (wave == 1)
            return y + blepPhase(phase, step) - blepPhase(phase - pw, step);
        if (wave == 2)
            return (y - blampPhase(phase, step)) + blampPhase(phase + 0x80000000u, step);
        return y - blepPhase(phase, step);
    }
    return wave == 1 ? y - blepPhase(phase - pw, step) : wave == 2 ? y + blampPhase(phase + 0x80000000u, step) : y;
}

// The edges of a steady-step run. The samples in `skip` (a mask for each, or null) stay as they are.
template <Edge E>
KERF_NOINLINE void waveEdgesSteady(const WarpOsc& w, int wave, int edges, const uint32_t* phase, uint32_t step,
                                   Width pw, float* out, uint32_t n, const uint32_t* skip)
{
    const uint32x4_t s = vdupq_n_u32(step);
    const uint32x4_t twoS = vshlq_n_u32(s, 1);
    if (edges == edgeStart && !skip)
    {
        for (uint32_t j = 0; j < n; j += 4)
        {
            const uint32x4_t atS = vaddq_u32(vld1q_u32(phase + j), s);
            uint32_t flags = flags4(vcltq_u32(atS, twoS));
            while (flags)
            {
                const uint32_t lane = static_cast<uint32_t>(__builtin_ctz(flags)) >> 3;
                flags &= ~(0xffu << (lane << 3));
                const uint32_t i = j + lane;
                if (i < n)
                    out[i] = nearEdge<E>(w, wave, out[i], phase[i], step, pw.at(i));
            }
        }
        return;
    }
    const uint32x4_t half = vdupq_n_u32(0x80000000u);
    const uint32x4_t pwOne = vdupq_n_u32(pw.one);
    for (uint32_t j = 0; j < n; j += 4)
    {
        const uint32x4_t atS = vaddq_u32(vld1q_u32(phase + j), s);
        uint32x4_t any = vdupq_n_u32(0);
        if (edges & edgeStart)
            any = vcltq_u32(atS, twoS);
        if (edges & edgeHalf)
            any = vorrq_u32(any, vcltq_u32(vaddq_u32(atS, half), twoS));
        if (edges & edgeWidth)
            any = vorrq_u32(any, vcltq_u32(vsubq_u32(atS, pw.each ? vld1q_u32(pw.each + j) : pwOne), twoS));
        if (skip)
            any = vbicq_u32(any, vld1q_u32(skip + j));
        uint32_t flags = flags4(any);
        while (flags)
        {
            const uint32_t lane = static_cast<uint32_t>(__builtin_ctz(flags)) >> 3;
            flags &= ~(0xffu << (lane << 3));
            const uint32_t i = j + lane;
            if (i < n)
                out[i] = nearEdge<E>(w, wave, out[i], phase[i], step, pw.at(i));
        }
    }
}

// The edges of a variable-step run (Bend, Asym, FM).
KERF_NOINLINE void waveEdgesVar(const WarpOsc& w, int wave, int edges, const uint32_t* phase, const uint32_t* steps,
                                Width pw, float* out, uint32_t n)
{
    if (edges == edgeStart)
    {
        for (uint32_t j = 0; j < n; j += 4)
        {
            const uint32x4_t s = vld1q_u32(steps + j);
            const uint32x4_t atS = vaddq_u32(vld1q_u32(phase + j), s);
            uint32_t flags = flags4(vcltq_u32(atS, vshlq_n_u32(s, 1)));
            while (flags)
            {
                const uint32_t lane = static_cast<uint32_t>(__builtin_ctz(flags)) >> 3;
                flags &= ~(0xffu << (lane << 3));
                const uint32_t i = j + lane;
                if (i < n)
                    out[i] = nearEdge<Normal>(w, wave, out[i], phase[i], steps[i], pw.at(i));
            }
        }
        return;
    }
    const uint32x4_t half = vdupq_n_u32(0x80000000u);
    const uint32x4_t pwOne = vdupq_n_u32(pw.one);
    for (uint32_t j = 0; j < n; j += 4)
    {
        const uint32x4_t s = vld1q_u32(steps + j);
        const uint32x4_t twoS = vshlq_n_u32(s, 1);
        const uint32x4_t atS = vaddq_u32(vld1q_u32(phase + j), s);
        uint32x4_t any = vdupq_n_u32(0);
        if (edges & edgeStart)
            any = vcltq_u32(atS, twoS);
        if (edges & edgeHalf)
            any = vorrq_u32(any, vcltq_u32(vaddq_u32(atS, half), twoS));
        if (edges & edgeWidth)
            any = vorrq_u32(any, vcltq_u32(vsubq_u32(atS, pw.each ? vld1q_u32(pw.each + j) : pwOne), twoS));
        uint32_t flags = flags4(any);
        while (flags)
        {
            const uint32_t lane = static_cast<uint32_t>(__builtin_ctz(flags)) >> 3;
            flags &= ~(0xffu << (lane << 3));
            const uint32_t i = j + lane;
            if (i < n)
                out[i] = nearEdge<Normal>(w, wave, out[i], phase[i], steps[i], pw.at(i));
        }
    }
}

// The oscillator's own cycle: `amount` times the correction of a jump, at the samples beside `edge`.
KERF_INLINE void addJump(uint32_t phase, uint32_t step, uint32_t edge, float amount, float* out, uint32_t n)
{
    if (! crosses(phase, step, edge, n))
        return;
    for (uint32_t j = 0; j < n; ++j, phase += step)
        if (nearWrap(phase - edge, step))
            out[j] = out[j] + amount * blepPhase(phase - edge, step);
}

// A waveform at a steady pitch.
KERF_NOINLINE void steadyWave(const WarpOsc& w, int wave, uint32_t phase, uint32_t step, uint32_t width, float* out,
                              uint32_t n, const uint32_t* widths)
{
    alignas(8) uint32_t at[kControlFrames];
    const Width pw{width, widths};
    const uint32x4_t next = vdupq_n_u32(4 * step);
    uint32x4_t cycle = ramp4(phase, step);
    for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
        vst1q_u32(at + j, cycle);
    plainWaves(w, wave, at, pw, out, n);
    const int edges = edgesOf(w, wave);
    if (((edges & edgeStart) && crosses(phase, step, 0, n)) || ((edges & edgeHalf) && crosses(phase, step, 0x80000000u, n)) ||
        ((edges & edgeWidth) && (widths || crosses(phase, step, width, n))))
        waveEdgesSteady<Normal>(w, wave, edges, at, step, pw, out, n, nullptr);
}

KERF_NOINLINE void waveRun(WarpOsc& w, int wave, uint32_t phase, uint32_t step, uint32_t width, const float* other,
                           float* out, uint32_t n, const uint32_t* widths)
{
    if (w.mode == kWarpOff)
    {
        steadyWave(w, wave, phase, step, width, out, n, widths);
        return;
    }
    if (w.mode == kWarpQuantize)
    {
        steadyWave(w, wave, phase, step, width, out, n, widths);
        const float levels = w.levels, invLevels = w.invLevels;
        for (uint32_t j = 0; j < n; j += 4)
        {
            const float32x4_t y = vaddq_f32(vmulq_n_f32(vld1q_f32(out + j), levels), vdupq_n_f32(1024.5f));
            const int32x4_t level = vsubq_s32(vcvtq_s32_f32(y), vdupq_n_s32(1024));
            vst1q_f32(out + j, vmulq_n_f32(vcvtq_f32_s32(level), invLevels));
        }
        return;
    }
    alignas(8) uint32_t at[kControlFrames], steps[kControlFrames];
    const Width pw{width, widths};
    const uint32x4_t next = vdupq_n_u32(4 * step);
    uint32x4_t cycle = ramp4(phase, step);
    int edges = edgesOf(w, wave);
    switch (w.mode)
    {
    case kWarpSync:
    case kWarpWindow:
    {
        // The copy's phase is the oscillator's phase times the ratio, so it restarts when the oscillator wraps.
        const uint32x2_t ratio = vdup_n_u32(w.ratioQ16);
        const auto scaled = [&](uint32x2_t v) { return vshrn_n_u64(vmull_u32(v, ratio), 16); };
        for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
            vst1q_u32(at + j, vcombine_u32(scaled(vget_low_u32(cycle)), scaled(vget_high_u32(cycle))));
        const uint32_t copyStep = static_cast<uint32_t>((static_cast<uint64_t>(step) * w.ratioQ16) >> 16);
        plainWaves(w, wave, at, pw, out, n);
        // Beside the reset the copy jumps by w.jump, corrected at the oscillator's own step.
        const bool wraps = crosses(phase, step, 0, n), reset = wraps && w.mode == kWarpSync;
        if (reset)
        {
            cycle = ramp4(phase, step);
            const uint32x4_t s = vdupq_n_u32(step);
            const uint32x4_t twoS = vshlq_n_u32(s, 1);
            for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
                vst1q_u32(steps + j, vcltq_u32(vaddq_u32(cycle, s), twoS));
        }
        // The copy's steps differ by one, so look a little further for its edges. A run that wraps has a gap.
        if (wraps || ((edges & edgeStart) && crosses(at[0], copyStep + 1, 0, n)) ||
            ((edges & edgeHalf) && crosses(at[0], copyStep + 1, 0x80000000u, n)) ||
            ((edges & edgeWidth) && (widths || crosses(at[0], copyStep + 1, width, n))))
            waveEdgesSteady<Normal>(w, wave, edges, at, copyStep, pw, out, n, reset ? steps : nullptr);
        if (reset)
            addJump(phase, step, 0, 0.5f * w.jump, out, n);
        if (w.mode == kWarpWindow)
        {
            cycle = ramp4(phase, step);
            for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
            {
                const float32x4_t t = phaseUnit4(cycle), u = vmulq_f32(t, vsubq_f32(vdupq_n_f32(1.f), t));
                const float32x4_t fade = vmulq_f32(vmulq_f32(u, vdupq_n_f32(16.f)), u);
                vst1q_f32(out + j, vmulq_f32(vld1q_f32(out + j), fade));
            }
        }
        return;
    }
    case kWarpBendUp:
    case kWarpBendDown:
    {
        // t / (k + t (1 - k)) runs from 0 to 1 with slope 1/k at the start and k at the end.
        const float32x4_t k = vdupq_n_f32(w.k), rest = vdupq_n_f32(1.f - w.k), cycles = vdupq_n_f32(phaseUnit(step));
        for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
        {
            const float32x4_t t = phaseUnit4(cycle), q = reciprocal4(mla4(k, t, rest));
            vst1q_u32(at + j, unitPhase4(vmulq_f32(t, q)));
            vst1q_u32(steps + j, warpStep4(vmulq_f32(cycles, vmulq_f32(vmulq_f32(k, q), q))));
        }
        break;
    }
    case kWarpAsymUp:
    case kWarpAsymDown:
    {
        // Positive floats compare like their bits.
        const float32x4_t split = vdupq_n_f32(w.split), half = vdupq_n_f32(.5f);
        const float32x4_t slopeA = vdupq_n_f32(w.slopeA), slopeB = vdupq_n_f32(w.slopeB);
        const uint32x4_t stepA = vdupq_n_u32(w.stepA), stepB = vdupq_n_u32(w.stepB);
        for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
        {
            const float32x4_t t = phaseUnit4(cycle);
            const uint32x4_t first = vcltq_u32(vreinterpretq_u32_f32(t), vreinterpretq_u32_f32(split));
            const uint32x4_t a = unitPhase4(vmulq_f32(t, slopeA));
            const uint32x4_t b = unitPhase4(mla4(half, vsubq_f32(t, split), slopeB));
            vst1q_u32(at + j, vbslq_u32(first, a, b));
            vst1q_u32(steps + j, vbslq_u32(first, stepA, stepB));
        }
        break;
    }
    case kWarpSqueeze:
    {
        // The cycle plays between phase 0 and w.edge, then the output rests at zero. The jumps into and out of the
        // rest are corrected at the oscillator's step, the waveform's own inner edges at the squeezed step.
        const float32x4_t scale = vdupq_n_f32(w.scale);
        const uint32x4_t edge = vdupq_n_u32(w.edge);
        for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
        {
            vst1q_u32(at + j, unitPhase4(vmulq_f32(phaseUnit4(cycle), scale)));
            vst1q_u32(steps + j, vcgeq_u32(cycle, edge));
        }
        plainWaves(w, wave, at, pw, out, n);
        edges &= ~edgeStart;
        if (edges)
            waveEdgesSteady<Inner>(w, wave, edges, at, w.stepA, pw, out, n, nullptr);
        for (uint32_t j = 0; j < n; j += 4)
            vst1q_f32(out + j, vreinterpretq_f32_u32(vbicq_u32(vld1q_u32(reinterpret_cast<uint32_t*>(out) + j),
                                                              vld1q_u32(steps + j))));
        addJump(phase, step, w.edge, 0.5f * w.jump, out, n);
        addJump(phase, step, 0, 0.5f * w.startJump, out, n);
        return;
    }
    case kWarpFm:
    {
        // Phase modulation by up to w.depth cycles. The edges use the step the phase took since the last sample.
        const float32x4_t depth = vdupq_n_f32(w.depth * 268435456.f);
        uint32x4_t last = vdupq_n_u32(w.lastPhase);
        for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
        {
            const int32x4_t offset = vcvtq_s32_f32(vmulq_f32(vld1q_f32(other + j), depth));
            const uint32x4_t warped = vaddq_u32(cycle, vshlq_n_u32(vreinterpretq_u32_s32(offset), 4));
            const uint32x4_t moved = vsubq_u32(warped, vextq_u32(last, warped, 3));
            last = warped;
            vst1q_u32(at + j, warped);
            vst1q_u32(steps + j, warpStep4(vcvtq_n_f32_s32(vreinterpretq_s32_u32(moved), 32)));
        }
        w.lastPhase = at[n - 1];
        break;
    }
    default:
        steadyWave(w, wave, phase, step, width, out, n, widths);
        return;
    }
    plainWaves(w, wave, at, pw, out, n);
    if (edges)
        waveEdgesVar(w, wave, edges, at, steps, pw, out, n);
}
} // namespace
} // namespace kerf
#endif
