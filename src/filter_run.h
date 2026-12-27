// SPDX-License-Identifier: MIT
// The two filters of a stereo voice, from one control tick to the next. Both sides go through together, one in each
// half of a register, and what depends on the knobs alone is worked out once a run. Every sample is still computed in
// the order written here. Runs hold at most kControlFrames samples, and samples are pairs of left and right.
#pragma once
#include "stereo.h"
#include "wave_core.h"

namespace kerf
{
namespace
{
// The left and the right value of something.
#if defined(__ARM_NEON)
struct Two
{
    float32x2_t v;
};
KERF_INLINE Two both(float x) { return {vdup_n_f32(x)}; }
KERF_INLINE Two load(const float* p) { return {vld1_f32(p)}; }
KERF_INLINE void store(float* p, Two x) { vst1_f32(p, x.v); }
KERF_INLINE Two operator+(Two a, Two b) { return {vadd_f32(a.v, b.v)}; }
KERF_INLINE Two operator-(Two a, Two b) { return {vsub_f32(a.v, b.v)}; }
KERF_INLINE Two operator*(Two a, Two b) { return {vmul_f32(a.v, b.v)}; }
KERF_INLINE Two limited(Two x, Two low, Two high) { return {vmin_f32(vmax_f32(x.v, low.v), high.v)}; }
// One number for both sides, from half of a register.
template <int lane>
struct Lane
{
    float32x2_t v;
};
template <int lane>
KERF_INLINE Two operator*(Lane<lane> a, Two b) { return {vmul_lane_f32(b.v, a.v, lane)}; }
#if defined(__arm__) && ! defined(__aarch64__)
// AArch32 rounds the product before it adds, like the two operators.
KERF_INLINE Two plus(Two x, Two a, Two b) { return {vmla_f32(x.v, a.v, b.v)}; }
KERF_INLINE Two minus(Two x, Two a, Two b) { return {vmls_f32(x.v, a.v, b.v)}; }
template <int lane>
KERF_INLINE Two plus(Two x, Lane<lane> a, Two b) { return {vmla_lane_f32(x.v, b.v, a.v, lane)}; }
template <int lane>
KERF_INLINE Two minus(Two x, Lane<lane> a, Two b) { return {vmls_lane_f32(x.v, b.v, a.v, lane)}; }
#else
template <class A>
KERF_INLINE Two plus(Two x, A a, Two b) { return x + a * b; }
template <class A>
KERF_INLINE Two minus(Two x, A a, Two b) { return x - a * b; }
#endif
KERF_INLINE Two operator/(Two a, Two b)
{
#if defined(__arm__) && ! defined(__aarch64__)
    register float32x2_t x asm("d0") = a.v;
    register float32x2_t y asm("d1") = b.v;
    asm("vdiv.f32 s0, s0, s2\n\t"
        "vdiv.f32 s1, s1, s3"
        : "+w"(x)
        : "w"(y));
    return {x};
#else
    return {vdiv_f32(a.v, b.v)};
#endif
}
#else
struct Two
{
    float l, r;
};
KERF_INLINE Two both(float x) { return {x, x}; }
KERF_INLINE Two load(const float* p) { return {p[0], p[1]}; }
KERF_INLINE void store(float* p, Two x) { p[0] = x.l, p[1] = x.r; }
KERF_INLINE Two operator+(Two a, Two b) { return {a.l + b.l, a.r + b.r}; }
KERF_INLINE Two operator-(Two a, Two b) { return {a.l - b.l, a.r - b.r}; }
KERF_INLINE Two operator*(Two a, Two b) { return {a.l * b.l, a.r * b.r}; }
KERF_INLINE Two operator/(Two a, Two b) { return {a.l / b.l, a.r / b.r}; }
KERF_INLINE Two plus(Two x, Two a, Two b) { return x + a * b; }
KERF_INLINE Two minus(Two x, Two a, Two b) { return x - a * b; }
KERF_INLINE Two limited(Two x, Two low, Two high)
{
    return {std::clamp(x.l, low.l, high.l), std::clamp(x.r, low.r, high.r)};
}
#endif

using Frames = float (*)[2];
using ConstFrames = const float (*)[2];

struct Saturator
{
    const Two low = both(-3.f), high = both(3.f), a = both(27.f), b = both(9.f);
    KERF_INLINE Two operator()(Two x) const
    {
        x = limited(x, low, high);
        const Two square = x * x;
        return x * (a + square) / plus(a, b, square);
    }
};

// The instantaneous feedback of cascaded trapezoidal one-poles, solved. The diode variant uses asymmetric saturation
// inside the four stages.
template <int N, bool diode>
struct Ladder
{
    static constexpr int states = N;
    const Saturator saturate{};
    const Two one = both(1.f), low = both(-1.5f), high = both(1.5f), even = both(.085f), odd = both(.13f);
    const float feedback;
    Two z0, z1, z2, z3, a, in, back, rest;

    KERF_INLINE explicit Ladder(float q) : feedback((N == 2 ? 1.95f : 3.85f) * q) {}
    KERF_INLINE void tune(float g)
    {
        const float s = g / (1.f + g);
        float direct = s * s;
        if (N == 4)
            direct = direct * s * s;
        a = both(s);
        in = both(1.f + feedback * .4f);
        back = both(feedback * (1.f - s));
        rest = both(1.f + feedback * direct);
    }
    KERF_INLINE void open(ConstFrames z)
    {
        z0 = load(z[0]), z1 = load(z[1]);
        if constexpr (N == 4)
            z2 = load(z[2]), z3 = load(z[3]);
    }
    KERF_INLINE void close(Frames z) const
    {
        store(z[0], z0), store(z[1], z1);
        if constexpr (N == 4)
            store(z[2], z2), store(z[3], z3);
    }
    KERF_INLINE Two stage(Two x, Two& z) const
    {
        if constexpr (diode)
        {
            const Two v = limited(x, low, high);
            x = v * minus(one, v, plus(even, odd, v));
        }
        const Two delta = (x - z) * a, y = z + delta;
        z = y + delta;
        return y;
    }
    KERF_INLINE Two step(Two x)
    {
        Two history = plus(z1, a, z0);
        if constexpr (N == 4)
        {
            history = plus(z2, a, history);
            history = plus(z3, a, history);
        }
        x = saturate(minus(x * in, back, history) / rest);
        x = stage(stage(x, z0), z1);
        if constexpr (N == 4)
            x = stage(stage(x, z2), z3);
        return x;
    }
};

// A zero-delay state variable filter. Adding zero to its output gives a negative zero the sign that adding the three
// silent outputs would.
enum Response { lowPass, bandPass, highPass, notch };
template <class A1, class A2, class A3, class K>
KERF_INLINE Two svfStep(Two x, Two& s1, Two& s2, A1 a1, A2 a2, A3 a3, K k, int response)
{
    const Two v3 = x - s2;
    const Two v1 = plus(a1 * s1, a2, v3);
    const Two v2 = plus(plus(s2, a2, s1), a3, v3);
    s1 = (v1 + v1) - s1;
    s2 = (v2 + v2) - s2;
    if (response == lowPass)
        return v2 + both(0.f);
    if (response == bandPass)
        return v1 + both(0.f);
    const Two rest = minus(x, k, v1);
    return (response == highPass ? rest - v2 : rest) + both(0.f);
}

template <int response>
struct StateVariable
{
    static constexpr int states = 2;
    const float damping;
    const Two k = both(damping);
    Two s1, s2, a1, a2, a3;

    KERF_INLINE explicit StateVariable(float q) : damping(1.7f / (1.f + 14.f * q)) {}
    KERF_INLINE void tune(float g)
    {
        const float a = 1.f / (1.f + g * (g + damping)), b = a * g;
        a1 = both(a), a2 = both(b), a3 = both(g * b);
    }
    KERF_INLINE void open(ConstFrames z) { s1 = load(z[0]), s2 = load(z[1]); }
    KERF_INLINE void close(Frames z) const { store(z[0], s1), store(z[1], s2); }
    KERF_INLINE Two step(Two x) { return svfStep(x, s1, s2, a1, a2, a3, k, response); }
};

// Two peaks, the second one higher and wider.
struct Formant
{
    static constexpr int states = 4;
    const float damping;
    const Two high = both(.66f), level = both(.24f + .58f * damping);
    Two s1, s2, t1, t2, a1, a2, a3, b1, b2, b3;

    KERF_INLINE explicit Formant(float q) : damping(.42f - .31f * q) {}
    KERF_INLINE static void peak(float g, float k, Two& a1, Two& a2, Two& a3)
    {
        const float a = 1.f / (1.f + g * (g + k)), b = a * g;
        a1 = both(a), a2 = both(b), a3 = both(g * b);
    }
    KERF_INLINE void tune(float g)
    {
        peak(g, damping, a1, a2, a3);
        peak(std::min(6.31f, 2.38f * g), damping * 1.15f, b1, b2, b3);
    }
    KERF_INLINE void open(ConstFrames z) { s1 = load(z[0]), s2 = load(z[1]), t1 = load(z[2]), t2 = load(z[3]); }
    KERF_INLINE void close(Frames z) const { store(z[0], s1), store(z[1], s2), store(z[2], t1), store(z[3], t2); }
    KERF_INLINE Two step(Two x)
    {
        const Two one = svfStep(x, s1, s2, a1, a2, a3, a1, bandPass), two = svfStep(x, t1, t2, b1, b2, b3, b1, bandPass);
        return plus(one, high, two) * level;
    }
};

// Four all-passes with feedback, against the input.
struct Phaser
{
    static constexpr int states = 5;
    const Two feedback, low = both(-1.f), high = both(1.f), half = both(.5f);
    Two z0, z1, z2, z3, last, a;

    KERF_INLINE explicit Phaser(float q) : feedback(both(.74f * q)) {}
    KERF_INLINE void tune(float g) { a = both((g - 1.f) / (g + 1.f)); }
    KERF_INLINE void open(ConstFrames z)
    {
        z0 = load(z[0]), z1 = load(z[1]), z2 = load(z[2]), z3 = load(z[3]), last = load(z[4]);
    }
    KERF_INLINE void close(Frames z) const
    {
        store(z[0], z0), store(z[1], z1), store(z[2], z2), store(z[3], z3), store(z[4], last);
    }
    KERF_INLINE Two stage(Two x, Two& z) const
    {
        const Two y = plus(z, a, x);
        z = minus(x, a, y);
        return y;
    }
    KERF_INLINE Two step(Two x)
    {
        const Two in = plus(x, feedback, limited(last, low, high));
        last = stage(stage(stage(stage(in, z0), z1), z2), z3);
        return half * (x + last);
    }
};

// A run through any of these. `ratios` moves the cutoff from sample to sample, and is null when nothing does.
KERF_INLINE float limitedCutoff(float g) { return std::clamp(g, .0001f, 6.31f); }
template <class Model>
KERF_NOINLINE void modelRun(FilterMemory& h, float g, float q, const float* ratios, ConstFrames in, Frames out, uint32_t n)
{
    static_assert(Model::states <= sizeof h.z / sizeof h.z[0]);
    Model m(q);
    m.open(h.z);
    if (ratios)
    {
#if defined(__ARM_NEON)
        alignas(16) float cuts[kControlFrames];
        const float32x4_t gv = vdupq_n_f32(g), lo = vdupq_n_f32(.0001f), hi = vdupq_n_f32(6.31f);
        for (uint32_t j = 0; j < n; j += 4)
            vst1q_f32(cuts + j, vminq_f32(vmaxq_f32(vmulq_f32(gv, vld1q_f32(ratios + j)), lo), hi));
        for (uint32_t j = 0; j < n; ++j)
        {
            m.tune(cuts[j]);
            store(out[j], m.step(load(in[j])));
        }
#else
        for (uint32_t j = 0; j < n; ++j)
        {
            m.tune(limitedCutoff(g * ratios[j]));
            store(out[j], m.step(load(in[j])));
        }
#endif
    }
    else
    {
        m.tune(limitedCutoff(g));
        for (uint32_t j = 0; j < n; ++j)
            store(out[j], m.step(load(in[j])));
    }
    m.close(h.z);
}

// A delay line with feedback, against the input. Samples that the line hasn't heard since it was cleared are silent.
KERF_NOINLINE void combRun(FilterMemory& h, float delay, float feedback, const float* ratios, ConstFrames in, Frames out,
                           uint32_t n)
{
    constexpr uint32_t mask = FilterMemory::size - 1;
    static_assert((mask & (mask + 1)) == 0);
    const Two back = both(feedback), low = both(-3.f), high = both(3.f), level = both(.65f);
    const Two sign = both(feedback > 0 ? 1.f : -1.f);
    uint32_t w = h.write, valid = h.valid, d = 0;
    Two t = both(0.f);
    const auto tune = [&](float samples) {
        const float time = std::clamp(samples, 2.f, float(mask - 1));
        d = static_cast<uint32_t>(time);
        t = both(time - static_cast<float>(d));
    };
    tune(delay);
    uint32_t j = 0;
#if defined(__ARM_NEON)
    // Two samples at a time: the delay is never shorter than that. Stop where a pointer reaches the end of the line.
    if (! ratios && d < valid)
    {
        const float32x4_t back2 = vdupq_n_f32(feedback), t2 = vcombine_f32(t.v, t.v), level2 = vdupq_n_f32(.65f);
        const float32x4_t low2 = vdupq_n_f32(-3.f), high2 = vdupq_n_f32(3.f), sign2 = vcombine_f32(sign.v, sign.v);
        while (j < n)
        {
            const uint32_t near = (w - d) & mask, far = (w - d - 1) & mask;
            const uint32_t room = FilterMemory::size - std::max(w, std::max(near, far)), m = std::min(n - j, room);
            const float *a = h.line[near], *b = h.line[far], *x = in[j];
            float *line = h.line[w], *y = out[j];
            uint32_t i = 0;
            for (; i + 2 <= m; i += 2, a += 4, b += 4, x += 4, line += 4, y += 4)
            {
                const float32x4_t now = vld1q_f32(a), dry = vld1q_f32(x);
                const float32x4_t echo = mla4(now, vsubq_f32(vld1q_f32(b), now), t2);
                vst1q_f32(line, vminq_f32(vmaxq_f32(mla4(dry, echo, back2), low2), high2));
                vst1q_f32(y, vmulq_f32(level2, mla4(dry, echo, sign2)));
            }
            if (i < m)
            {
                const Two now = load(a), dry = load(x), echo = plus(now, load(b) - now, t);
                store(line, limited(plus(dry, echo, back), low, high));
                store(y, level * plus(dry, echo, sign));
            }
            j += m;
            w = (w + m) & mask;
        }
        h.write = w;
        h.valid = std::min(valid + n, mask);
        return;
    }
#endif
    for (; j < n; ++j)
    {
        if (ratios)
            tune(delay / ratios[j]);
        const Two now = d <= valid ? load(h.line[(w - d) & mask]) : both(0.f);
        const Two before = d < valid ? load(h.line[(w - d - 1) & mask]) : both(0.f);
        const Two dry = load(in[j]), echo = plus(now, before - now, t);
        store(h.line[w], limited(plus(dry, echo, back), low, high));
        store(out[j], level * plus(dry, echo, sign));
        w = (w + 1) & mask;
        valid = std::min(valid + 1, mask);
    }
    h.write = w;
    h.valid = valid;
}

enum Model { classic, ladder12, ladder24, diode, combPlus, combMinus, formant, phaser };

// Filter A's models from 1 on, and filter B's from 1 - 4 on: its first four are the state variable filter's.
void filterModel(FilterPair& f, int model, const float* ratios, ConstFrames in, Frames out, uint32_t n)
{
    using Run = void (*)(FilterMemory&, float, float, const float*, ConstFrames, Frames, uint32_t);
    static constexpr Run runs[] = {modelRun<StateVariable<lowPass>>, modelRun<StateVariable<bandPass>>,
                                   modelRun<StateVariable<highPass>>, modelRun<StateVariable<notch>>,
                                   modelRun<Ladder<2, false>>, modelRun<Ladder<4, false>>, modelRun<Ladder<4, true>>,
                                   nullptr, nullptr, modelRun<Formant>, modelRun<Phaser>};
    if (model == combPlus || model == combMinus)
        combRun(f.memory, f.delay, (model == combPlus ? 1.f : -1.f) * (.12f + .82f * f.q), ratios, in, out, n);
    else
        runs[model + 3](f.memory, f.g, f.q, ratios, in, out, n);
}

// The voice's own coefficients on their way to their targets.
struct Glide
{
#if defined(__ARM_NEON)
    float32x4_t now;
    const float32x4_t target;
    KERF_INLINE explicit Glide(const Voice& v) : now(vld1q_f32(&v.a1)), target(vld1q_f32(&v.a1t)) {}
    KERF_INLINE void step() { now = glideQ(now, target); }
    KERF_INLINE void close(Voice& v) const { vst1q_f32(&v.a1, now); }
    KERF_INLINE Lane<0> a1() const { return {vget_low_f32(now)}; }
    KERF_INLINE Lane<1> a2() const { return {vget_low_f32(now)}; }
    KERF_INLINE Lane<0> a3() const { return {vget_high_f32(now)}; }
    KERF_INLINE Lane<1> k() const { return {vget_high_f32(now)}; }
#else
    Voice at;
    KERF_INLINE explicit Glide(const Voice& v) : at(v) {}
    KERF_INLINE void step() { glideVoice(at); }
    KERF_INLINE void close(Voice& v) const { v.a1 = at.a1, v.a2 = at.a2, v.a3 = at.a3, v.k = at.k; }
    KERF_INLINE Two a1() const { return both(at.a1); }
    KERF_INLINE Two a2() const { return both(at.a2); }
    KERF_INLINE Two a3() const { return both(at.a3); }
    KERF_INLINE Two k() const { return both(at.k); }
#endif
};

KERF_NOINLINE void glideRun(Voice& v, uint32_t n)
{
    Glide c(v);
    for (uint32_t j = 0; j < n; ++j)
        c.step();
    c.close(v);
}

// The classic filter. Its integrators are the voice's for the left side and `right` for the other.
struct ClassicMemory
{
    Voice& v;
    float (&right)[2];
    Two s1, s2;
    KERF_INLINE ClassicMemory(Voice& voice, float (&other)[2]) : v(voice), right(other)
    {
        const float first[2] = {v.s1, right[0]}, second[2] = {v.s2, right[1]};
        s1 = load(first), s2 = load(second);
    }
    KERF_INLINE void close()
    {
        float first[2], second[2];
        store(first, s1), store(second, s2);
        v.s1 = first[0], right[0] = first[1];
        v.s2 = second[0], right[1] = second[1];
    }
};

template <int response>
KERF_NOINLINE void classicRun(Voice& v, float (&right)[2], ConstFrames in, Frames out, uint32_t n)
{
    ClassicMemory m(v, right);
    Two s1 = m.s1, s2 = m.s2;
    Glide c(v);
    for (uint32_t j = 0; j < n; ++j)
    {
        c.step();
        store(out[j], svfStep(load(in[j]), s1, s2, c.a1(), c.a2(), c.a3(), c.k(), response));
    }
    c.close(v);
    m.s1 = s1, m.s2 = s2;
    m.close();
}

// The same with the cutoff moved by FM. Only its damping still comes from the glide.
template <int response>
KERF_NOINLINE void classicFmRun(Voice& v, float (&right)[2], float g, const float* ratios, ConstFrames in, Frames out,
                                uint32_t n)
{
    ClassicMemory m(v, right);
    Two s1 = m.s1, s2 = m.s2;
    float k = v.k;
    const float add = v.kt * kCoeffStep;
    for (uint32_t j = 0; j < n; ++j)
    {
        k = k * kCoeffKeep + add;
        const float cut = limitedCutoff(g * ratios[j]);
        const float a = 1.f / (1.f + cut * (cut + k)), b = a * cut;
        store(out[j], svfStep(load(in[j]), s1, s2, both(a), both(b), both(b * cut), both(k), response));
    }
    glideRun(v, n);
    m.s1 = s1, m.s2 = s2;
    m.close();
}

// Where no sample depends on the one before, two go at once. The buffers hold an even number.
#if defined(__ARM_NEON)
KERF_INLINE float32x4_t quotient4(float32x4_t a, float32x4_t b)
{
#if defined(__arm__) && ! defined(__aarch64__)
    register float32x4_t x asm("q0") = a;
    register float32x4_t y asm("q1") = b;
    asm("vdiv.f32 s0, s0, s4\n\t"
        "vdiv.f32 s1, s1, s5\n\t"
        "vdiv.f32 s2, s2, s6\n\t"
        "vdiv.f32 s3, s3, s7"
        : "+w"(x)
        : "w"(y));
    return x;
#else
    return vdivq_f32(a, b);
#endif
}
#endif

// y = saturate(x * gain)
KERF_NOINLINE void driveRun(ConstFrames in, Frames out, float drive, uint32_t n)
{
#if defined(__ARM_NEON)
    const float32x4_t gain = vdupq_n_f32(1.f + 8.f * drive), low = vdupq_n_f32(-3.f), high = vdupq_n_f32(3.f);
    const float32x4_t a = vdupq_n_f32(27.f), b = vdupq_n_f32(9.f);
    const float *x = in[0], *const end = x + 2 * n;
    for (float* y = out[0]; x < end; x += 4, y += 4)
    {
        const float32x4_t v = vminq_f32(vmaxq_f32(vmulq_f32(vld1q_f32(x), gain), low), high), square = vmulq_f32(v, v);
        vst1q_f32(y, quotient4(vmulq_f32(v, vaddq_f32(a, square)), mla4(a, b, square)));
    }
#else
    const Saturator saturate{};
    const Two gain = both(1.f + 8.f * drive);
    for (uint32_t j = 0; j < n; ++j)
        store(out[j], saturate(load(in[j]) * gain));
#endif
}

// y = dry + amount * (wet - dry)
KERF_NOINLINE void blendRun(ConstFrames dry, ConstFrames wet, float amount, Frames out, uint32_t n)
{
#if defined(__ARM_NEON)
    const float32x4_t mix = vdupq_n_f32(amount);
    const float *a = dry[0], *b = wet[0], *const end = a + 2 * n;
    for (float* y = out[0]; a < end; a += 4, b += 4, y += 4)
    {
        const float32x4_t x = vld1q_f32(a);
        vst1q_f32(y, mla4(x, mix, vsubq_f32(vld1q_f32(b), x)));
    }
#else
    const Two mix = both(amount);
    for (uint32_t j = 0; j < n; ++j)
    {
        const Two x = load(dry[j]);
        store(out[j], plus(x, mix, load(wet[j]) - x));
    }
#endif
}

// Both filters over a run. `osc` is the first oscillator, for the FM. The result is in `out`.
void filterRun(StereoState& st, Voice& v, int response, const float* osc, ConstFrames in, Frames out, uint32_t n)
{
    auto& a = st.filter[0];
    auto& b = st.filter[1];
    float driven[kControlFrames][2], wet[kControlFrames][2], ratios[kControlFrames];
    ConstFrames feed = in;
    if (a.drive)
    {
        driveRun(in, driven, a.drive, n);
        feed = driven;
    }
    if (a.fm)
    {
#if defined(__ARM_NEON)
        const float32x4_t one = vdupq_n_f32(1.f), fm = vdupq_n_f32(a.fm), k18 = vdupq_n_f32(1.8f);
        const float32x4_t lo = vdupq_n_f32(.08f), hi = vdupq_n_f32(3.f);
        for (uint32_t j = 0; j < n; j += 4)
        {
            const float32x4_t x = mla4(one, vmulq_f32(fm, vld1q_f32(osc + j)), k18);
            vst1q_f32(ratios + j, vminq_f32(vmaxq_f32(x, lo), hi));
        }
#else
        for (uint32_t j = 0; j < n; ++j)
            ratios[j] = std::clamp(1.f + a.fm * osc[j] * 1.8f, .08f, 3.f);
#endif
    }
    if (a.model)
    {
        filterModel(a, a.model, a.fm ? ratios : nullptr, feed, out, n);
        glideRun(v, n);
    }
    else if (a.fm)
    {
        constexpr decltype(&classicFmRun<0>) runs[] = {classicFmRun<0>, classicFmRun<1>, classicFmRun<2>, classicFmRun<3>};
        runs[response](v, st.right, a.g, ratios, feed, out, n);
    }
    else
    {
        constexpr decltype(&classicRun<0>) runs[] = {classicRun<0>, classicRun<1>, classicRun<2>, classicRun<3>};
        runs[response](v, st.right, feed, out, n);
    }
    if (a.mix != 1.f)
        blendRun(in, out, a.mix, out, n);
    if (b.model && b.mix)
    {
        feed = st.param[kRouting] ? in : out;
        if (b.drive)
        {
            driveRun(feed, driven, b.drive, n);
            feed = driven;
        }
        filterModel(b, b.model - 4, nullptr, feed, wet, n);
        blendRun(out, wet, b.mix, out, n);
    }
}
} // namespace
} // namespace kerf
