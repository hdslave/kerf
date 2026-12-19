// SPDX-License-Identifier: MIT
//
// One voice, one sample at a time. The four filter coefficients glide in one NEON register, and the lowpass reads
// those lanes in place. PolyBLEP and PolyBLAMP run only on phase edges. The products match a scalar multiply followed
// by an add, and the file is compiled with -ffp-contract=off so nothing fuses a multiply into an add.
#include "engine.h"
#include "audio_code.h"

#include <cstddef>
#include <cstring>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace kerf
{
namespace
{

constexpr float kMaxInc = 0.45f;
constexpr float kMinInc = 1.0e-5f;
constexpr float kSawGain = 0.72f;
constexpr float kSquareGain = 0.42f;
constexpr float kTriGain = 0.78f;
constexpr float kSubGain = 0.50f;
constexpr float kNoiseGain = 0.36f;
constexpr float kCoeffKeep = 0.8f;
constexpr float kCoeffStep = 0.2f;
constexpr float kCenter = 0.707106781f; // one voice, equal energy on both outputs

// Full-period 32-bit LCG (PCG32 multiplier) whose stride-4 jump vectorizes to two NEON ops while staying bit-identical
// to the single-sample step across every block split from 1 to 64 frames.
constexpr uint32_t kLcgA = 747796405u;
constexpr uint32_t kLcgC = 2891336453u;
#if defined(__arm__) && ! defined(__aarch64__) && defined(__ARM_NEON)
constexpr uint32_t kLcgA2 = kLcgA * kLcgA;
constexpr uint32_t kLcgA3 = kLcgA2 * kLcgA;
constexpr uint32_t kLcgA4 = kLcgA3 * kLcgA;
constexpr uint32_t kLcgC4 = (kLcgA3 + kLcgA2 + kLcgA + 1u) * kLcgC;

constexpr uint32_t modInv32(uint32_t a)
{
    uint32_t x = a;
    x *= 2u - a * x;
    x *= 2u - a * x;
    x *= 2u - a * x;
    x *= 2u - a * x;
    return x;
}

constexpr uint32_t kLcgAInv = modInv32(kLcgA);
static_assert(kLcgA * kLcgAInv == 1u, "kLcgAInv must be modular inverse of kLcgA mod 2^32");

// The first six words of each row hold dLcg, dWarm and dK for one `vld1.32 {d2-d4}`.
// Only the clamp pair changes with the curve. Each settled mode occupies one cache line.
alignas(32) constexpr uint32_t kLoopC[2][8] = {{
    kLcgA4, kLcgC4,
    0xbfd33333u, 0x3fd33333u, // -1.65f, +1.65f
    0x3f4ccccdu, 0x3e4ccccdu,
    0x3f3851ecu, 0x00000000u,
}, {
    kLcgA4, kLcgC4,
    0xbfae147bu, 0x3fae147bu, // -1.36f, +1.36f
    0x3f4ccccdu, 0x3e4ccccdu, // 0.8f, 0.2f
    0x3f3851ecu, 0x00000000u, // 0.72f, 0.f
}};
#endif

#if defined(__GNUC__)
#define KERF_INLINE __attribute__((always_inline)) inline
#define KERF_NOINLINE __attribute__((noinline))
#else
#define KERF_INLINE inline
#define KERF_NOINLINE
#endif

static_assert(sizeof(Voice) == 128, "Voice must occupy exactly four 32-byte L1 cache lines");
static_assert(offsetof(Voice, phase1) % 16 == 0, "phase1..phasePad must be one NEON register");
static_assert(offsetof(Voice, step1) % 16 == 0, "step1..stepPad must be one NEON register");
static_assert(offsetof(Voice, a1) % 16 == 0, "a1..k must be one NEON register");
static_assert(offsetof(Voice, a1t) % 16 == 0, "a1t..kt must be one NEON register");
static_assert(offsetof(Voice, s1) % 8 == 0, "s1..s2 must be one D register");
static_assert(offsetof(Voice, boost) % 8 == 0, "boost..boostT must be one D register");
static_assert(offsetof(Voice, amp) % 8 == 0, "amp..fall must be one D register");

KERF_INLINE uint32_t stepRng(uint32_t rng)
{
    return (rng * kLcgA) + kLcgC;
}

#if defined(__arm__) && ! defined(__aarch64__) && defined(__ARM_NEON)
KERF_INLINE uint32x4_t initRng4(uint32_t r0)
{
    const uint32_t rm1 = (r0 - kLcgC) * kLcgAInv;
    const uint32_t rm2 = (rm1 - kLcgC) * kLcgAInv;
    const uint32_t rm3 = (rm2 - kLcgC) * kLcgAInv;
    uint32x4_t q;
    asm("vmov %e0, %1, %2\n\t"
        "vmov %f0, %3, %4"
        : "=w"(q)
        : "r"(rm3), "r"(rm2), "r"(rm1), "r"(r0));
    return q;
}
#endif

// (a * 0.8) + (target * 0.2), four lanes. AArch32 vmla rounds the product, then adds, which is the scalar
// association. AArch64 vmla is a fused multiply-add, so that build uses a separate multiply and add.
#if defined(__ARM_NEON)
KERF_INLINE float32x4_t glideQ(float32x4_t cur, float32x4_t tgt)
{
    const float32x4_t keep = vdupq_n_f32(kCoeffKeep);
    const float32x4_t step = vdupq_n_f32(kCoeffStep);
#if defined(__arm__) && ! defined(__aarch64__)
    asm("vmul.f32 %q0, %q0, %q1\n\t"
        "vmla.f32 %q0, %q2, %q3"
        : "+w"(cur)
        : "w"(keep), "w"(tgt), "w"(step));
    return cur;
#else
    return vaddq_f32(vmulq_f32(cur, keep), vmulq_f32(tgt, step));
#endif
}

KERF_INLINE void glideVoice(Voice& v)
{
    vst1q_f32(&v.a1, glideQ(vld1q_f32(&v.a1), vld1q_f32(&v.a1t)));
}
#else
KERF_INLINE void glideVoice(Voice& v)
{
    v.a1 = (v.a1 * kCoeffKeep) + (v.a1t * kCoeffStep);
    v.a2 = (v.a2 * kCoeffKeep) + (v.a2t * kCoeffStep);
    v.a3 = (v.a3 * kCoeffKeep) + (v.a3t * kCoeffStep);
    v.k = (v.k * kCoeffKeep) + (v.kt * kCoeffStep);
}
#endif

KERF_INLINE void glideBoost(float& boost, float target)
{
    if (boost != target)
    {
        boost = (boost * kCoeffKeep) + (target * kCoeffStep);
        const float err = boost >= target ? boost - target : target - boost;
        if (err <= 1.0e-6f)
            boost = target;
    }
}

// Soft clipper on an already pre-scaled signal (pre-gain folded into oscillator/noise gains once per block).
KERF_INLINE float warmDriven(float x, float curve, float limit)
{
    if (x > limit)
        x = limit;
    else if (x < -limit)
        x = -limit;
    float cut = curve * (x * x);
    if (cut > 0.72f)
        cut = 0.72f;
    return x - (x * cut);
}

KERF_INLINE float filterOut(float in, float& s1, float& s2, float a1, float a2, float a3, float k, float mLp, float mBp,
                            float mHp, float mNotch)
{
    const float v3 = in - s2;
    const float v1 = (a1 * s1) + (a2 * v3);
    const float v2 = (s2 + (a2 * s1)) + (a3 * v3);
    s1 = (2.f * v1) - s1;
    s2 = (2.f * v2) - s2;
    const float lp = v2;
    const float bp = v1;
    const float hp = (in - (k * v1)) - v2;
    const float notch = in - (k * v1);
    return (((lp * mLp) + (bp * mBp)) + (hp * mHp)) + (notch * mNotch);
}

#if defined(__arm__) && ! defined(__aarch64__)
// A four-sample group must stop smoothing on the exact sample that reaches
// sustain. The rounded recurrence can otherwise move one ulp away again.
// With keep >= 0.8, three updates retain over half the original distance.
// Only inspect the last few ulps (or exceptionally fast decay rates).
KERF_INLINE bool reachesSustain(float a, float target, float keep, float add)
{
    if (keep >= .8f && __builtin_fabsf(a - target) > 0x1p-20f)
        return false;
    for (int i = 0; i < 3; ++i)
    {
        const float next = a * keep + add;
        if (next == a)
            return false;
        if (next == target)
            return true;
        a = next;
    }
    return false;
}
#endif

KERF_INLINE void stepEnvelope(uint32_t& stage, float& amp, float attack, float decay, float sustain, float fall)
{
    if (stage == kEnvAttack)
    {
        const float keep = 1.f - attack;
        amp = (amp * keep) + attack;
        if (amp >= 0.999f)
        {
            amp = 1.f;
            stage = kEnvDecay;
        }
    }
    else if (stage == kEnvDecay)
    {
        const float keep = 1.f - decay;
        const float mix = sustain * decay;
        amp = (amp * keep) + mix;
        const float err = amp >= sustain ? amp - sustain : sustain - amp;
        if (err <= 0.0015f)
        {
            amp = sustain;
            stage = kEnvSustain;
        }
    }
    else if (stage == kEnvSustain)
    {
        if (amp != sustain)
        {
            const float keep = 1.f - decay;
            amp = (amp * keep) + (sustain * decay);
        }
    }
    else if (stage == kEnvRelease || stage == kEnvChoke)
    {
        amp = amp * (1.f - fall);
        if (amp <= 1.0e-6f)
        {
            amp = 0.f;
            stage = kEnvOff;
        }
    }
}

// Cold-path PolyBLEP polynomial. Dividing directly by step avoids computing three 1/inc reciprocals on every
// control tick when 90%+ of chunks never touch an edge.
KERF_AUDIO_SHIFT(blepPoly)
KERF_AUDIO_CODE(blepPoly) KERF_NOINLINE float blepPoly(uint32_t phase, uint32_t step, bool leading)
{
    if (leading)
    {
        const float x = static_cast<float>(phase) / static_cast<float>(step);
        return (x + x) - (x * x) - 1.f;
    }
    const float x = -static_cast<float>(0u - phase) / static_cast<float>(step);
    return ((x * x + x) + x) + 1.f;
}

// Cold-path PolyBLAMP residual for the triangle slope corners (delta-slope = +/-8, integral of PolyBLEP).
KERF_AUDIO_SHIFT(blampPoly)
KERF_AUDIO_CODE(blampPoly) KERF_NOINLINE float blampPoly(uint32_t phase, uint32_t step, bool leading)
{
    const uint32_t dist = leading ? phase : (0u - phase);
    const float d = 1.f - (static_cast<float>(dist) / static_cast<float>(step));
    return ((4.f / 3.f) * phaseUnit(step)) * ((d * d) * d);
}

// Away from a wrap this is one add and one unsigned compare. Increments are clamped below half a cycle, so
// 2*step < 2^32 and the two edges do not overlap.
KERF_INLINE float blepPhase(uint32_t phase, uint32_t step)
{
    if (step == 0)
        return 0.f;
    if (__builtin_expect(phase < step, 0))
        return blepPoly(phase, step, true);
    if (__builtin_expect(phase >= (0u - step), 0))
        return blepPoly(phase, step, false);
    return 0.f;
}

KERF_INLINE float blampPhase(uint32_t phase, uint32_t step)
{
    if (step == 0)
        return 0.f;
    if (__builtin_expect(phase < step, 0))
        return blampPoly(phase, step, true);
    if (__builtin_expect(phase >= (0u - step), 0))
        return blampPoly(phase, step, false);
    return 0.f;
}

KERF_INLINE bool nearWrap(uint32_t phase, uint32_t step)
{
    return static_cast<uint32_t>(phase + step) < (step << 1);
}

// A quiet sample is the raw square. The polynomial is added only when the rising edge (phase == 0) or falling edge
// (phase == pw, i.e. phase - pw == 0) is within one step of a wrap.
KERF_INLINE float squarePhase(uint32_t phase, uint32_t step, uint32_t pw, float gain)
{
    const float unit = phase < pw ? 1.f : -1.f;
    if (__builtin_expect(! nearWrap(phase, step) && ! nearWrap(phase - pw, step), 1))
        return unit * gain;
    const float edge = blepPhase(phase, step);
    const float other = blepPhase(phase - pw, step);
    return (unit + edge - other) * gain;
}

// A quiet sample is the raw triangle. PolyBLAMP runs only within one step of the peak (0) or trough (0.5).
KERF_INLINE float trianglePhase(uint32_t phase, uint32_t step, float gain)
{
    const float t = phaseUnit(phase);
    const float tri = (4.f * __builtin_fabsf(t - 0.5f)) - 1.f;
    if (__builtin_expect(! nearWrap(phase, step) && ! nearWrap(phase + 0x80000000u, step), 1))
        return tri * gain;
    const float peak = blampPhase(phase, step);
    const float trough = blampPhase(phase + 0x80000000u, step);
    return ((tri - peak) + trough) * gain;
}

KERF_INLINE float sawPhase(uint32_t phase, uint32_t step, float gain)
{
    const float t = phaseUnit(phase);
    return (((t + t) - 1.f) - blepPhase(phase, step)) * gain;
}

// A saw uses PolyBLEP at 0, a square uses PolyBLEP at 0 and pw, a triangle uses PolyBLAMP at 0 and 0.5.
KERF_INLINE float oscScaled(int wave, uint32_t phase, uint32_t step, uint32_t pw, float gain)
{
    if (wave == 2)
        return trianglePhase(phase, step, gain);
    if (wave == 1)
        return squarePhase(phase, step, pw, gain);
    return sawPhase(phase, step, gain);
}

#if defined(__ARM_NEON)
KERF_INLINE float32x2_t mlaD(float32x2_t acc, float32x2_t a, float32x2_t b)
{
#if defined(__arm__) && ! defined(__aarch64__)
    asm("vmla.f32 %P0, %P1, %P2" : "+w"(acc) : "w"(a), "w"(b));
    return acc;
#else
    return vadd_f32(acc, vmul_f32(a, b));
#endif
}

// Two-lane 64-bit NEON audioExp2 (one Cortex-A9 NEON beat per op), bit-identical to two scalar audioExp2() calls.
template <bool Bounded = false>
KERF_INLINE float32x2_t audioExp2_2(float32x2_t x)
{
    alignas(32) static constexpr float kExpC[8] = {
        0.693147182f, 0.000198412701f, 0.00138888892f, 0.00833333377f,
        0.0416666679f, 0.166666672f, -150.f, 128.f,
    };
    const float32x4_t c03 = vld1q_f32(kExpC);
    const float32x4_t c47 = vld1q_f32(kExpC + 4);
    const float32x2_t c01 = vget_low_f32(c03);
    const float32x2_t c23 = vget_high_f32(c03);
    const float32x2_t c45 = vget_low_f32(c47);
    const float32x2_t c67 = vget_high_f32(c47);

    // Only the detune/drive pair is clamped at the parameter boundary.
    // Pitch and filter modulation still accept arbitrary note expressions.
    if constexpr (! Bounded)
    {
        uint32x2_t finiteMask;
#if defined(__arm__) && ! defined(__aarch64__)
        asm("vceq.f32 %P0, %P1, %P1" : "=w"(finiteMask) : "w"(x));
#else
        finiteMask = vceq_f32(x, x);
#endif
        x = vreinterpret_f32_u32(vand_u32(vreinterpret_u32_f32(x), finiteMask));
        x = vmin_f32(vmax_f32(x, vdup_lane_f32(c67, 0)), vdup_lane_f32(c67, 1));
    }

    const uint32x2_t sign = vand_u32(vreinterpret_u32_f32(x), vdup_n_u32(0x80000000u));
    const float32x2_t half = vreinterpret_f32_u32(vorr_u32(sign, vreinterpret_u32_f32(vdup_n_f32(0.5f))));
    const int32x2_t ni = vcvt_s32_f32(vadd_f32(x, half));
    const float32x2_t n = vcvt_f32_s32(ni);
    const float32x2_t y = vmul_lane_f32(vsub_f32(x, n), c01, 0);

    float32x2_t p = mlaD(vdup_lane_f32(c23, 0), y, vdup_lane_f32(c01, 1));
    p = mlaD(vdup_lane_f32(c23, 1), y, p);
    p = mlaD(vdup_lane_f32(c45, 0), y, p);
    p = mlaD(vdup_lane_f32(c45, 1), y, p);
    p = mlaD(vdup_n_f32(0.5f), y, p);
    p = mlaD(vdup_n_f32(1.f), y, p);
    p = mlaD(vdup_n_f32(1.f), y, p);

    // p is a normal positive number near one. For bounded inputs the
    // final product is normal too, so scaling adjusts only its exponent.
    if constexpr (Bounded)
        return vreinterpret_f32_s32(vadd_s32(vreinterpret_s32_f32(p), vshl_n_s32(ni, 23)));
    const int32x2_t exponent = vadd_s32(ni, vdup_n_s32(127));
    const uint32x2_t posMask = vcgt_s32(exponent, vdup_n_s32(0));
    const int32x2_t clampedExp = vmin_s32(exponent, vdup_n_s32(254));
    const uint32x2_t bits = vand_u32(posMask, vshl_n_u32(vreinterpret_u32_s32(clampedExp), 23));
    return vmul_f32(p, vreinterpret_f32_u32(bits));
}

#if defined(__arm__) && ! defined(__aarch64__)
KERF_INLINE float32x2_t modulationExp2(float32x2_t x)
{
    // The normal range covers every patch. Preserve the wide conversion
    // for extreme host expressions, infinities and NaNs.
    const auto mag = vabs_f32(x);
    const auto largest = vpmax_u32(vreinterpret_u32_f32(mag), vreinterpret_u32_f32(mag));
    if (__builtin_expect(vget_lane_u32(largest, 0) > 0x42f80000u, 0)) // 124
        return audioExp2_2(x);
    return audioExp2_2<true>(x);
}
#endif
#else
float audioExp2(float x)
{
    if (!(x == x))
        return 1.f;
    if (x > 128.f)
        x = 128.f;
    else if (x < -150.f)
        return 0.f;
    const float n = static_cast<float>(static_cast<int>(x + (x >= 0.f ? 0.5f : -0.5f)));
    const float y = (x - n) * 0.693147182f;
    const float p =
        1.f +
        y * (1.f + y * (0.5f + y * (0.166666672f + y * (0.0416666679f +
                                                       y * (0.00833333377f + y * (0.00138888892f + y * 0.000198412701f))))));
    const int exponent = static_cast<int>(n) + 127;
    if (exponent <= 0)
        return 0.f;
    const uint32_t bits = static_cast<uint32_t>(exponent >= 255 ? 254 : exponent) << 23;
    float scale;
    std::memcpy(&scale, &bits, sizeof scale);
    return p * scale;
}
#endif

float audioTan(float x)
{
    if (!(x > 0.f))
        return 0.f;
    if (x > 1.41371669f)
        x = 1.41371669f;
    const bool flip = x > 0.785398163f;
    const float z = flip ? (1.57079633f - x) : x;
    const float z2 = z * z;
    const float t =
        z * (1.f + z2 * (0.333333343f +
                         z2 * (0.133333340f +
                               z2 * (0.0539682545f +
                                     z2 * (0.0218694881f + z2 * (0.00886323566f + z2 * 0.00359212804f))))));
    if (! flip)
        return t;
    return t > 1.0e-8f ? 1.f / t : 1.0e8f;
}

#if ! defined(__ARM_NEON)
float clampInc(float inc)
{
    if (inc > kMaxInc)
        return kMaxInc;
    if (inc < kMinInc)
        return kMinInc;
    return inc;
}
#endif

static_assert(offsetof(SampleCoeffs, sqMix) == 0 && offsetof(SampleCoeffs, pwVec) == 16 &&
                  offsetof(SampleCoeffs, drivePair) == 32 && offsetof(SampleCoeffs, capGain) == 40,
              "SampleCoeffs NEON header layout must remain contiguous");

// These are the only fields sampleVoice reads between retunes. Keep this independent
// of the control math so a moving mix or pulse width doesn't run two exp2 curves per sample.
KERF_INLINE float mixFrom(SampleCoeffs& c, const Frame& f)
{
    float pw = f.pw;
    if (pw < 0.05f)
        pw = 0.05f;
    else if (pw > 0.95f)
        pw = 0.95f;
    c.pwPhase = phaseOf(pw);
    c.attack = f.attackStep;
    c.decay = f.decayStep;
    c.sustain = f.sustain;

    float drive = f.driveGain;
    if (drive < 0.f)
        drive = 0.f;
    else if (drive > 1.f)
        drive = 1.f;
    const float pre = 1.15f + drive * 2.4f;
    // The smooth cubic remains monotonic up to 1.36. Interpolate only during mode changes.
    c.curve = 0.18f + (drive * 0.55f) * (1.f - f.smooth);
    c.limit = 1.65f - 0.29f * f.smooth;
    c.noiseDrive = (kNoiseGain * f.mixNoise) * pre;

    // DC-center narrow pulse widths and fold the -1 noise offset into lane 3 of sqMix (0 extra inner-loop ops).
    const float dc = (2.f * phaseUnit(c.pwPhase)) - 1.f;
    const float sqGainSum = (f.wave1 == 1 ? kSquareGain * f.mix1 : 0.f) + (f.wave2 == 1 ? kSquareGain * f.mix2 : 0.f);
    const float dcBias = dc == 0.f ? 0.f : -(dc * sqGainSum);
    c.biasPre = (dcBias * pre) - c.noiseDrive;

    const float w1Gain = f.wave1 == 0 ? kSawGain : (f.wave1 == 1 ? kSquareGain : kTriGain);
    const float w2Gain = f.wave2 == 0 ? kSawGain : (f.wave2 == 1 ? kSquareGain : kTriGain);
    c.gain1 = (w1Gain * f.mix1) * pre;
    c.gain2 = (w2Gain * f.mix2) * pre;
    c.gainSub = (kSubGain * f.mixSub) * pre;
    c.mLp = f.mLp;
    c.mBp = f.mBp;
    c.mHp = f.mHp;
    c.mNotch = f.mNotch;
    c.wave1 = f.wave1;
    c.wave2 = f.wave2;
    return drive;
}

// A zero multiplier links the filter to the amplitude envelope as before.
// A one-shot stays at zero after its decay, even while the key is held.
KERF_INLINE float filterEnvelope(Voice& v, float amp)
{
    if (v.filterKeep == 0.f)
        return amp;
    const float value = v.filterDecay;
    const float next = value * v.filterKeep;
    v.filterDecay = next < 1.e-6f ? 0.f : next;
    return value;
}

// A trigger latches both values. Sample the starting offset on the first tick,
// then decay towards the played pitch independently of glide or pitch bend.
KERF_INLINE float applyPitchEnvelope(Voice& v, float semi)
{
    const float offset = v.pitchOffset;
    if (offset == 0.f)
        return semi;
    const float next = offset * v.pitchKeep;
    v.pitchOffset = std::fabs(next) < 0.0001f ? 0.f : next;
    return semi + offset;
}

// Source automation recomputes the waveform mix in four-sample groups.
// Build only the tuning inputs on that path, leaving the normal mix untouched.
KERF_INLINE void tuneFrom(const Frame& f, const VoiceId& id, float sampleRate, float drive, SampleCoeffs& c)
{
#if defined(__ARM_NEON)
    const float32x2_t blockIn = {f.detune * (1.f / 12.f), drive * 0.9f};
    const float32x2_t blockExp = audioExp2_2<true>(blockIn);
    c.mul2S[0] = vget_lane_f32(blockExp, 0) * f.osc2Ratio;
    c.hzBase = f.cutoffHz * vget_lane_f32(blockExp, 1);
#else
    c.mul2S[0] = audioExp2(f.detune * (1.f / 12.f)) * f.osc2Ratio;
    c.hzBase = f.cutoffHz * audioExp2(drive * 0.9f);
#endif
    c.mul2S[1] = f.subRatio;

    float resonance = f.resonance;
    if (resonance < 0.f)
        resonance = 0.f;
    else if (resonance > 1.f)
        resonance = 1.f;
    c.k = 1.7f / (1.f + 14.f * (resonance * resonance));
    c.boost = (c.k + 0.15f) / (c.k + 0.35f);

    float lfoStep = f.lfoInc * static_cast<float>(kControlFrames);
    if (!(lfoStep >= 0.f))
        lfoStep = 0.f;
    else if (lfoStep > 0.5f)
        lfoStep = 0.5f;
    c.lfoStep = lfoStep;
    const float invSr = 1.f / sampleRate;
    c.freqToInc = 440.f * invSr;
    c.hzToRad = 3.14159265f * invSr;

    const float keyF = static_cast<float>(id.key);
    c.targetSemi = (keyF - 69.f) + id.bend + f.bend;
    c.baseOct = (f.keyTrack * ((keyF - 60.f) * (1.f / 12.f))) + ((id.pressure + f.pressure) * kPressureOctaves);
    c.filtEnvOct = kFilterEnvOctaves * f.filtEnv;
    c.voiceGain = id.velocity * kVoiceTrim * kCenter;
}

KERF_AUDIO_SHIFT(coeffsFrom)
KERF_AUDIO_CODE(coeffsFrom) void coeffsFrom(const Frame& f, const VoiceId& id, float sampleRate, SampleCoeffs& c)
{
    const float drive = mixFrom(c, f);
    c.pwVec[0] = c.pwPhase;
    c.pwVec[1] = c.pwPhase;
    c.pwVec[2] = 0x80000000u;
    c.pwVec[3] = 0xFFFFFFFFu;
    c.drivePair[0] = c.noiseDrive;
    c.drivePair[1] = c.curve;
#if defined(__arm__) && ! defined(__aarch64__)
    c.parked = false;
    c.loop = kLoopC[f.smooth == 1.f];
    c.subPlus = c.gainSub + c.biasPre;
    c.subMinus = -c.gainSub + c.biasPre;
    // Keep signed-zero behavior identical even for silent source combinations.
    uint32_t gainBits, biasBits;
    std::memcpy(&gainBits, &c.gainSub, sizeof gainBits);
    std::memcpy(&biasBits, &c.biasPre, sizeof biasBits);
    c.skipSub = gainBits == 0 && biasBits != 0x80000000u;
#endif
    const float pre = 1.15f + drive * 2.4f;
    c.sqMix[0] = (kSquareGain * f.mix1) * pre;
    c.sqMix[1] = (kSquareGain * f.mix2) * pre;
    c.sqMix[2] = c.gainSub;
    c.sqMix[3] = c.biasPre;

    tuneFrom(f, id, sampleRate, drive, c);
    c.gainB = c.boost * c.voiceGain;
    c.capGain[0] = 0.72f;
    c.capGain[1] = c.gainB;

}

#if defined(__arm__) && ! defined(__aarch64__)
// Lean retune core for active voices when the caller has already checked (until == 0 || until == kSnap).
// Writes step1..stepPad and a1t..kt (and snaps a1..k when snap is true) and returns {a1t, a2t, a3t, kt} in q0.
KERF_AUDIO_SHIFT(retuneActive)
KERF_AUDIO_CODE(retuneActive) KERF_NOINLINE float32x4_t retuneActive(Voice& v, const Frame& f, const SampleCoeffs& c, float amp, bool snap)
{
    if (f.glideCoeff == 0.f)
        v.currentSemi = c.targetSemi;
    else
        v.currentSemi += (c.targetSemi - v.currentSemi) * f.glideCoeff;

    float lfo = v.lfoPhase + c.lfoStep;
    if (lfo >= 1.f)
        lfo -= 1.f;
    v.lfoPhase = lfo;
    const float lfoTri = (4.f * __builtin_fabsf(lfo - 0.5f)) - 1.f;

    float semi = v.currentSemi + lfoTri * f.lfoPitch;
    // The linked filter and an inactive pitch sweep share one cheap test.
    // A completed independent filter still contributes zero, not the amp.
    uint32_t pitchBits, filterBits;
    std::memcpy(&pitchBits, &v.pitchOffset, sizeof pitchBits);
    std::memcpy(&filterBits, &v.filterKeep, sizeof filterBits);
    if (pitchBits | filterBits)
    {
        semi = applyPitchEnvelope(v, semi);
        amp = filterEnvelope(v, amp);
    }
    const float oct = (c.filtEnvOct * amp) + c.baseOct + (lfoTri * f.lfoFilter);

    register float sIn0 asm("s0") = semi * (1.f / 12.f);
    register float sIn1 asm("s1") = oct;
    register float32x2_t dExpIn asm("d0");
    asm("" : "=w"(dExpIn) : "t"(sIn0), "t"(sIn1));
    register float32x2_t dExpOut asm("d0") = modulationExp2(dExpIn);
    register float exp0 asm("s0");
    register float exp1 asm("s1");
    asm("" : "=t"(exp0), "=t"(exp1) : "w"(dExpOut));

    const float32x2_t incLo = vdup_n_f32(kMinInc);
    const float32x2_t incHi = vdup_n_f32(kMaxInc);
    const float rawInc1 = c.freqToInc * exp0;
    const float32x2_t vInc1 = vmin_f32(vmax_f32(vdup_n_f32(rawInc1), incLo), incHi);
    const float32x2_t mul2S = vld1_f32(c.mul2S);
    const float32x2_t vInc2S = vmin_f32(vmax_f32(vmul_f32(vInc1, mul2S), incLo), incHi);
    const float32x4_t incV = vcombine_f32(vext_f32(vInc1, vInc2S, 1), vext_f32(vInc2S, vdup_n_f32(0.f), 1));
    vst1q_u32(&v.step1, vcvtq_n_u32_f32(incV, 32));

    float w = c.hzToRad * (c.hzBase * exp1);
    if (w > 1.41371669f)
        w = 1.41371669f;
    const float gTan = audioTan(w);
    const float k = c.k;
    const float a1 = 1.f / (1.f + gTan * (gTan + k));
    const float a2 = gTan * a1;
    const float a3 = gTan * a2;
    register float sA1 asm("s0") = a1;
    register float sA2 asm("s1") = a2;
    register float sA3 asm("s2") = a3;
    register float sK asm("s3") = k;
    register float32x4_t tgt asm("q0");
    asm("" : "=w"(tgt) : "t"(sA1), "t"(sA2), "t"(sA3), "t"(sK));
    vst1q_f32(&v.a1t, tgt);
    v.boostT = c.boost;
    if (snap)
    {
        vst1q_f32(&v.a1, tgt);
        v.boost = c.boost;
    }
    return tgt;
}
#endif

KERF_AUDIO_SHIFT(controlVoice)
KERF_AUDIO_CODE(controlVoice) KERF_NOINLINE void controlVoice(Voice& v, const Frame& f, const SampleCoeffs& c)
{
    if (v.stage == kEnvOff)
        return;
    const bool snap = v.until == kSnap;
    if (! snap && v.until > 0)
    {
        --v.until;
        return;
    }
    v.until = kControlFrames - 1;

#if defined(__arm__) && ! defined(__aarch64__)
    (void)retuneActive(v, f, c, v.amp, snap);
    v.gain = c.voiceGain;
#else
    if (f.glideCoeff == 0.f)
        v.currentSemi = c.targetSemi;
    else
        v.currentSemi += (c.targetSemi - v.currentSemi) * f.glideCoeff;

    float lfo = v.lfoPhase + c.lfoStep;
    if (lfo >= 1.f)
        lfo -= 1.f;
    v.lfoPhase = lfo;
    const float lfoTri = (4.f * __builtin_fabsf(lfo - 0.5f)) - 1.f;

    const float semi = applyPitchEnvelope(v, v.currentSemi + lfoTri * f.lfoPitch);
    const float oct = (c.filtEnvOct * filterEnvelope(v, v.amp)) + c.baseOct + (lfoTri * f.lfoFilter);

#if defined(__ARM_NEON)
    const float32x2_t expIn = vset_lane_f32(oct, vdup_n_f32(semi * (1.f / 12.f)), 1);
    const float32x2_t expOut = audioExp2_2(expIn);
    const float32x2_t incLo = vdup_n_f32(kMinInc);
    const float32x2_t incHi = vdup_n_f32(kMaxInc);
    const float rawInc1 = c.freqToInc * vget_lane_f32(expOut, 0);
    const float32x2_t vInc1 = vmin_f32(vmax_f32(vdup_n_f32(rawInc1), incLo), incHi);
    const float32x2_t mul2S = vld1_f32(c.mul2S);
    const float32x2_t vInc2S = vmin_f32(vmax_f32(vmul_f32(vInc1, mul2S), incLo), incHi);
    const float32x4_t incV = vcombine_f32(vext_f32(vInc1, vInc2S, 1), vext_f32(vInc2S, vdup_n_f32(0.f), 1));
    vst1q_u32(&v.step1, vcvtq_n_u32_f32(incV, 32));
    const float hz = c.hzBase * vget_lane_f32(expOut, 1);
#else
    const float inc1 = clampInc(c.freqToInc * audioExp2(semi * (1.f / 12.f)));
    const float inc2 = clampInc(inc1 * c.mul2S[0]);
    const float incS = clampInc(inc1 * c.mul2S[1]);
    v.step1 = phaseOf(inc1);
    v.step2 = phaseOf(inc2);
    v.stepSub = phaseOf(incS);
    v.stepPad = 0;
    const float hz = c.hzBase * audioExp2(oct);
#endif
    float w = c.hzToRad * hz;
    if (w > 1.41371669f)
        w = 1.41371669f;
    const float gTan = audioTan(w);
    const float k = c.k;
    const float a1 = 1.f / (1.f + gTan * (gTan + k));
    const float a2 = gTan * a1;
    const float a3 = gTan * a2;
    const float boost = c.boost;
    v.a1t = a1;
    v.a2t = a2;
    v.a3t = a3;
    v.kt = k;
    v.boostT = boost;
    if (snap)
    {
        v.a1 = a1;
        v.a2 = a2;
        v.a3 = a3;
        v.k = k;
        v.boost = boost;
    }

    v.gain = c.voiceGain;
#endif
}

// Low pass is the filter output v2. The other modes keep the full mix, which is bit-identical when only one
// mode is open and cheaper to omit entirely on the low-pass path.
KERF_INLINE float filterLow(float in, float& s1, float& s2, float a1, float a2, float a3)
{
    const float v3 = in - s2;
    const float v1 = (a1 * s1) + (a2 * v3);
    const float v2 = (s2 + (a2 * s1)) + (a3 * v3);
    s1 = (2.f * v1) - s1;
    s2 = (2.f * v2) - s2;
    return v2;
}

template <int Wave>
KERF_INLINE float oscAt(uint32_t phase, uint32_t step, uint32_t pw, float gain)
{
    if constexpr (Wave == 2)
        return trianglePhase(phase, step, gain);
    if constexpr (Wave == 1)
        return squarePhase(phase, step, pw, gain);
    return sawPhase(phase, step, gain);
}

template <int W1, int W2, bool Lowpass>
KERF_INLINE void emitSample(Voice& v, const SampleCoeffs& c, float& outL)
{
    stepEnvelope(v.stage, v.amp, c.attack, c.decay, c.sustain, v.fall);

    const uint32_t s1 = v.step1;
    const uint32_t s2 = v.step2;
    const uint32_t ss = v.stepSub;
    const uint32_t pw = c.pwPhase;
    const float o1 = oscAt<W1>(v.phase1, s1, pw, c.gain1);
    const float o2 = oscAt<W2>(v.phase2, s2, pw, c.gain2);
    const float sub = squarePhase(v.phaseSub, ss, 0x80000000u, c.gainSub);

    v.phase1 += s1;
    v.phase2 += s2;
    v.phaseSub += ss;

    const uint32_t rng = stepRng(v.rng);
    v.rng = rng;
    const float nTerm = (static_cast<float>(rng >> 8) * (2.f / 16777216.f)) * c.noiseDrive;
    const float x = ((o1 + o2) + (sub + c.biasPre)) + nTerm;
    const float driven = warmDriven(x, c.curve, c.limit);

    glideVoice(v);
    glideBoost(v.boost, v.boostT);
    float filtered;
    if constexpr (Lowpass)
        filtered = filterLow(driven, v.s1, v.s2, v.a1, v.a2, v.a3);
    else
        filtered = filterOut(driven, v.s1, v.s2, v.a1, v.a2, v.a3, v.k, c.mLp, c.mBp, c.mHp, c.mNotch);
    if (v.stage == kEnvOff)
    {
        v.s1 = 0.f;
        v.s2 = 0.f;
    }
    const float y = filtered * v.amp;
    outL = y * (v.boost * v.gain);
}

#if defined(__ARM_NEON)
KERF_AUDIO_SHIFT(squareEdgeSum)
KERF_AUDIO_CODE(squareEdgeSum) KERF_NOINLINE float squareEdgeSum(uint32x4_t phaseV, const Voice& v, const SampleCoeffs& c)
{
    const uint32_t p1 = vgetq_lane_u32(phaseV, 0);
    const uint32_t p2 = vgetq_lane_u32(phaseV, 1);
    const uint32_t ps = vgetq_lane_u32(phaseV, 2);
    const float o1 = squarePhase(p1, v.step1, c.pwPhase, c.sqMix[0]);
    const float o2 = squarePhase(p2, v.step2, c.pwPhase, c.sqMix[1]);
    const float sub = squarePhase(ps, v.stepSub, 0x80000000u, c.sqMix[2]);
    return (o1 + o2) + (sub + c.sqMix[3]);
}

#if defined(__arm__) && ! defined(__aarch64__)
KERF_AUDIO_SHIFT(squareEdge4)
KERF_AUDIO_CODE(squareEdge4) KERF_NOINLINE float32x4_t squareEdge4(uint32x4_t phaseV, const Voice& v, const SampleCoeffs& c)
{
    uint32_t p1 = vgetq_lane_u32(phaseV, 0);
    uint32_t p2 = vgetq_lane_u32(phaseV, 1);
    uint32_t ps = vgetq_lane_u32(phaseV, 2);
    const uint32_t t1 = v.step1, t2 = v.step2, ts = v.stepSub, pw = c.pwPhase;
    const float g1 = c.sqMix[0], g2 = c.sqMix[1], gs = c.sqMix[2], bias = c.sqMix[3];
    alignas(16) float out[4];
    for (int j = 0; j < 4; ++j)
    {
        const float o1 = squarePhase(p1, t1, pw, g1);
        const float o2 = squarePhase(p2, t2, pw, g2);
        const float sub = squarePhase(ps, ts, 0x80000000u, gs);
        out[j] = (o1 + o2) + (sub + bias);
        p1 += t1;
        p2 += t2;
        ps += ts;
    }
    return vld1q_f32(out);
}
#endif
#endif

#if defined(__arm__) && ! defined(__aarch64__)
// A settled-sustain block whose retune inputs cannot move: no glide or independent envelope, and an LFO that is either frozen
// (lfoStep == 0) or disconnected (both amounts exactly +0.0f, so its triangle always scales to signed zero and
// vanishes in the following add). +0.0f is the only zero with all bits clear; a -0.0f amount conservatively takes
// the dynamic path. The test is bitwise so the dispatch costs loads and integer ops, no floating compares.
KERF_INLINE bool staticTuneBlock(const Voice& v, const Frame& frame, const SampleCoeffs& c)
{
    uint32_t glide, step, pitch, filt, offset, decay;
    std::memcpy(&decay, &v.filterDecay, sizeof decay);
    std::memcpy(&offset, &v.pitchOffset, sizeof offset);
    std::memcpy(&glide, &frame.glideCoeff, sizeof glide);
    std::memcpy(&step, &c.lfoStep, sizeof step);
    std::memcpy(&pitch, &frame.lfoPitch, sizeof pitch);
    std::memcpy(&filt, &frame.lfoFilter, sizeof filt);
    return (glide | offset | decay) == 0 && (step == 0 || (pitch == 0 && filt == 0));
}

// With tuning parked, retain the LFO's exact rounded phase
// for later modulation, including a tick at the start of a partial period.
KERF_INLINE uint32_t advanceParkedLfo(Voice& v, float step, uint32_t frames)
{
    uint32_t until = 0;
    float lfo = v.lfoPhase;
    do
    {
        lfo += step;
        if (lfo >= 1.f)
            lfo -= 1.f;
        until += kControlFrames;
    } while (until < frames);
    v.lfoPhase = lfo;
    return until;
}

// Dedicated hot-path kernel for settled Sustain (amp == sustain, boost == c.boost): fused Stage A+B+C quiet loop
// keeps all constants and state register-resident with zero inner-loop spills, exiting to C++ only on rare BLEP edges.
template <bool StaticTune>
KERF_AUDIO_LINE KERF_NOINLINE uint32_t squareSustainSettledInner(Voice& v, const Frame& frame, const SampleCoeffs& c, float* left,
                                                 uint32_t index, uint32_t count)
{
    uint32x4_t phaseV = vld1q_u32(&v.phase1);
    register float32x4_t coeff asm("q4") = vld1q_f32(&v.a1);
    float32x4_t target = vld1q_f32(&v.a1t);
    register float32x2_t dState asm("d12") = vld1_f32(&v.s1);
    register float32x2_t dEnvBoost asm("d13") = {c.sustain, c.boost};
    uint32x4_t qRng = initRng4(v.rng);
    uint32_t until = v.until;
    uint32_t leftFrames = count;
    float* lp = left + index;

    while (leftFrames != 0)
    {
        if (until == 0 || until == kSnap)
        {
            if constexpr (StaticTune)
            {
                // Only the same prepared patch and a previously synchronized
                // sustain can reuse the targets. Keep advancing the LFO so
                // reconnecting modulation always sees the right phase.
                if (c.parked)
                {
                    until = advanceParkedLfo(v, c.lfoStep, leftFrames);
                }
                else
                {
                    const bool wasSnap = until == kSnap;
                    target = retuneActive(v, frame, c, c.sustain, wasSnap);
                    until = kControlFrames;
                    c.parked = true;
                    if (wasSnap)
                        coeff = target;
                }
            }
            else
            {
                const bool wasSnap = until == kSnap;
                target = retuneActive(v, frame, c, c.sustain, wasSnap);
                until = kControlFrames;
                if (wasSnap)
                    coeff = target;
            }
        }
        uint32_t remain = until < leftFrames ? until : leftFrames;

        if (remain >= 4 && v.step1 < 0x33333333u && v.step2 < 0x33333333u && v.stepSub < 0x33333333u)
        {
            const uint32_t vecCount = remain & ~3u;
            uint32_t rem = vecCount;
            const uint32_t* const kc = c.loop;

#define KERF_LP_SETTLED_Q(inS, outS)                     \
    "vmul.f32 q4, q4, d4[0]\n\t"                         \
    "vmla.f32 q4, %q[tgt], d4[1]\n\t"                    \
    "vsub.f32 s2, " inS ", s25\n\t"                      \
    "vmul.f32 d0, d8, d12[0]\n\t"                        \
    "vadd.f32 s1, s25, s1\n\t"                           \
    "vmla.f32 s0, s17, s2\n\t"                           \
    "vmla.f32 s1, s18, s2\n\t"                           \
    "vmul.f32 " outS ", s1, s26\n\t"                     \
    "vadd.f32 d0, d0, d0\n\t"                            \
    "vsub.f32 d12, d0, d12\n\t"

            while (rem != 0)
            {
                uint32_t t0, t1;
                asm volatile("vld1.32  {d2-d4}, [%[kc]]\n\t"
                             "mov      %[t0], %[cp]\n\t"
                             "vld1.32  {d26-d27}, [%[t0] :128]!\n\t"
                             "vld1.32  {d24-d25}, [%[t0] :128]!\n\t"
                             "vld1.32  {d5-d6}, [%[t0] :64]\n\t"
                             "add      %[t0], %[vp], #16\n\t"
                             "vld1.32  {d22-d23}, [%[t0]]\n\t"
                             "vshl.u32 q10, q11, #2\n\t"
                             "vadd.i32 q11, q10, q11\n\t"
                             "1:\n\t"
                             "vadd.i32 q0, %q[ph], q10\n\t"
                             "vsub.i32 q7, q0, q12\n\t"
                             "vmin.u32 q7, q0, q7\n\t"
                             "vcgt.u32 q15, q11, q7\n\t"
                             "vorr     d7, d30, d31\n\t"
                             "vmov     %[t0], %[t1], d7\n\t"
                             "orrs     %[t0], %[t0], %[t1]\n\t"
                             "bne      2f\n\t"
                             "vcge.u32 q15, q0, q12\n\t"
                             "vshl.u32 q15, q15, #31\n\t"
                             "veor     q5, q13, q15\n\t"
                             "vmov     %q[ph], q0\n\t"
                             "vpadd.f32 d10, d10, d11\n\t"
                             "vpadd.f32 d10, d10, d10\n\t"
                             "vmov     d11, d10\n\t"
                             "vmul.i32 %q[r], %q[r], d2[0]\n\t"
                             "vdup.32  q0, d2[1]\n\t"
                             "vadd.i32 %q[r], %q[r], q0\n\t"
                             "vshr.u32 q0, %q[r], #8\n\t"
                             "vcvt.f32.u32 q0, q0, #23\n\t"
                             "vmla.f32 q5, q0, d5[0]\n\t"
                             "vdup.32  q0, d3[0]\n\t"
                             "vmax.f32 q5, q5, q0\n\t"
                             "vdup.32  q0, d3[1]\n\t"
                             "vmin.f32 q5, q5, q0\n\t"
                             "vmul.f32 q0, q5, q5\n\t"
                             "vmul.f32 q0, q0, d5[1]\n\t"
                             "vdup.32  q7, d6[0]\n\t"
                             "vmin.f32 q0, q0, q7\n\t"
                             "vmls.f32 q5, q5, q0\n\t"
                             KERF_LP_SETTLED_Q("s20", "s28")
                             KERF_LP_SETTLED_Q("s21", "s29")
                             KERF_LP_SETTLED_Q("s22", "s30")
                             KERF_LP_SETTLED_Q("s23", "s31")
                             "veor q0, q0, q0\n\t"
                             "vmla.f32 q0, q7, d6[1]\n\t"
                             "vst1.32  {d0-d1}, [%[lp]]!\n\t"
                             "subs     %[rem], %[rem], #4\n\t"
                             "bne      1b\n\t"
                             "2:\n\t"
                             : [ph] "+w"(phaseV), [r] "+w"(qRng), [coeff] "+w"(coeff), [st] "+w"(dState),
                               [lp] "+r"(lp), [rem] "+r"(rem), [t0] "=&r"(t0), [t1] "=&r"(t1)
                             : [kc] "r"(kc), [cp] "r"(c.sqMix), [vp] "r"(&v), [tgt] "w"(target), [eb] "w"(dEnvBoost)
                             : "cc", "memory", "q0", "q1", "q2", "q3", "q5", "q7", "q10", "q11", "q12", "q13", "q15");
                if (rem == 0)
                    break;

                // Cold edge batch: phaseV still holds pre-step phase; run squareEdge4 + Stage B+C.
                register float32x4_t qDriven asm("q5") = squareEdge4(phaseV, v, c);
                phaseV = vaddq_u32(phaseV, vshlq_n_u32(vld1q_u32(&v.step1), 2));
                asm volatile("vld1.32  {d2-d4}, [%[kc]]\n\t"
                             "vld1.32  {d5-d6}, [%[cd] :64]\n\t"
                             "vmul.i32 %q[r], %q[r], d2[0]\n\t"
                             "vdup.32  q0, d2[1]\n\t"
                             "vadd.i32 %q[r], %q[r], q0\n\t"
                             "vshr.u32 q0, %q[r], #8\n\t"
                             "vcvt.f32.u32 q0, q0, #23\n\t"
                             "vmla.f32 q5, q0, d5[0]\n\t"
                             "vdup.32  q0, d3[0]\n\t"
                             "vmax.f32 q5, q5, q0\n\t"
                             "vdup.32  q0, d3[1]\n\t"
                             "vmin.f32 q5, q5, q0\n\t"
                             "vmul.f32 q0, q5, q5\n\t"
                             "vmul.f32 q0, q0, d5[1]\n\t"
                             "vdup.32  q7, d6[0]\n\t"
                             "vmin.f32 q0, q0, q7\n\t"
                             "vmls.f32 q5, q5, q0\n\t"
                             KERF_LP_SETTLED_Q("s20", "s28")
                             KERF_LP_SETTLED_Q("s21", "s29")
                             KERF_LP_SETTLED_Q("s22", "s30")
                             KERF_LP_SETTLED_Q("s23", "s31")
                             "veor q0, q0, q0\n\t"
                             "vmla.f32 q0, q7, d6[1]\n\t"
                             "vst1.32  {d0-d1}, [%[lp]]!\n\t"
                             : [r] "+w"(qRng), [x] "+w"(qDriven), [coeff] "+w"(coeff), [st] "+w"(dState),
                               [lp] "+r"(lp)
                             : [kc] "r"(kc), [cd] "r"(c.drivePair), [tgt] "w"(target), [eb] "w"(dEnvBoost)
                             : "memory", "q0", "q1", "q2", "q3", "q7");
                rem -= 4;
            }
#undef KERF_LP_SETTLED_Q
            leftFrames -= vecCount;
            until -= vecCount;
            remain &= 3u;
        }

        if (remain != 0)
        {
            uint32_t rng = vgetq_lane_u32(qRng, 3);
            const uint32x4_t pwV = vld1q_u32(c.pwVec);
            const float32x4_t sqMixV = vld1q_f32(c.sqMix);
            const float32x2_t dK = vld1_f32(reinterpret_cast<const float*>(c.loop + 4));
            const uint32x4_t stepV = vld1q_u32(&v.step1);
            const uint32x4_t twoStepV = vshlq_n_u32(stepV, 1);
            const float gB = c.gainB;
            leftFrames -= remain;
            until -= remain;
            do
            {
                rng = stepRng(rng);
                const uint32x4_t nextP = vaddq_u32(phaseV, stepV);
                const uint32x4_t nextAt = vsubq_u32(nextP, pwV);
                const uint32x4_t hitV = vcltq_u32(vminq_u32(nextP, nextAt), twoStepV);
                const uint32x2_t hit2 = vorr_u32(vget_low_u32(hitV), vget_high_u32(hitV));
                const uint32_t anyHit = vget_lane_u32(hit2, 0) | vget_lane_u32(hit2, 1);

                float oscSum;
                if (__builtin_expect(anyHit == 0, 1))
                {
                    const uint32x4_t negMask = vshlq_n_u32(vcgeq_u32(phaseV, pwV), 31);
                    const float32x4_t oscMix =
                        vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(sqMixV), negMask));
                    const float32x2_t pair = vpadd_f32(vget_low_f32(oscMix), vget_high_f32(oscMix));
                    oscSum = vget_lane_f32(vpadd_f32(pair, pair), 0);
                }
                else
                    oscSum = squareEdgeSum(phaseV, v, c);
                phaseV = nextP;

                const float nTerm = (static_cast<float>(rng >> 8) * (2.f / 16777216.f)) * c.noiseDrive;
                const float driven = warmDriven(oscSum + nTerm, c.curve, c.limit);

                float y;
                asm volatile("vmov s20, %[in]\n\t"
                             "vmul.f32 %q[coeff], %q[coeff], %P[dk][0]\n\t"
                             "vmla.f32 %q[coeff], %q[target], %P[dk][1]\n\t"
                             "vsub.f32 s20, s20, s25\n\t"
                             "vmul.f32 s21, s16, s24\n\t"
                             "vmla.f32 s21, s17, s20\n\t"
                             "vmul.f32 %[out], s17, s24\n\t"
                             "vadd.f32 %[out], s25, %[out]\n\t"
                             "vmla.f32 %[out], s18, s20\n\t"
                             "vadd.f32 s21, s21, s21\n\t"
                             "vsub.f32 s24, s21, s24\n\t"
                             "vadd.f32 s20, %[out], %[out]\n\t"
                             "vsub.f32 s25, s20, s25\n\t"
                             "vmul.f32 %[out], %[out], s26\n\t"
                             : [coeff] "+w"(coeff), [st] "+w"(dState), [out] "=&t"(y)
                             : [target] "w"(target), [dk] "t"(dK), [in] "t"(driven), [eb] "w"(dEnvBoost)
                             : "d10");
                *lp++ = 0.f + y * gB;
            } while (--remain != 0);
            if (leftFrames != 0)
                qRng = initRng4(rng);
            else
                qRng = vsetq_lane_u32(rng, qRng, 3);
        }
    }

    vst1q_u32(&v.phase1, phaseV);
    vst1q_f32(&v.a1, coeff);
    vst1_f32(&v.s1, dState);
    v.rng = vgetq_lane_u32(qRng, 3);
    v.until = until;
    return count;
}

KERF_INLINE uint32_t squareSustainSettled(Voice& v, const Frame& frame, const SampleCoeffs& c, float* left,
                                          uint32_t index, uint32_t count)
{
    if (staticTuneBlock(v, frame, c))
        return squareSustainSettledInner<true>(v, frame, c, left, index, count);
    return squareSustainSettledInner<false>(v, frame, c, left, index, count);
}
#endif

// One envelope stage across a whole settled block (spanning all 16-frame retunes in one call on AArch32 so the
// callee-saved NEON state q4/d12/d13 stays live across controlVoice calls).
template <uint32_t Expect>
KERF_INLINE uint32_t squareBlockKernel(Voice& v, const VoiceId& id, const Frame& frame, const SampleCoeffs& c,
                                       float* left, uint32_t index, uint32_t count,
                                       bool reportEnds, EndEvent* ends, uint32_t* endCount)
{
    float boost = v.boost;
    // A ramp may settle between control ticks. Keep the previous target until the voice retunes.
    float bt = v.boostT;
#if defined(__arm__) && ! defined(__aarch64__)
    // Callee-saved scalar-addressable NEON registers:
    //   q4  (s16..s19) = filter coeff {a1, a2, a3, k}
    //   d12 (s24..s25) = filter state {s1, s2}
    //   d13 (s26..s27) = {amp, boost}
    uint32x4_t phaseV = vld1q_u32(&v.phase1);
    register float32x4_t coeff asm("q4") = vld1q_f32(&v.a1);
    float32x4_t target = vld1q_f32(&v.a1t);
    register float32x2_t dState asm("d12") = vld1_f32(&v.s1);
    register float32x2_t dEnvBoost asm("d13") = {v.amp, boost};
    float gL = v.gain;
    const float envKeep = Expect == kEnvAttack ? (1.f - c.attack)
                          : Expect == kEnvRelease ? (1.f - v.fall)
                                                  : (1.f - c.decay);
    const float envAdd = Expect == kEnvAttack ? c.attack
                         : Expect == kEnvRelease ? 0.f
                                                 : (c.sustain * c.decay);
    uint32_t rng = v.rng, stage = v.stage, until = v.until;
    const float sustain = c.sustain;
    (void)sustain;
    const bool falling = Expect == kEnvRelease;
    const float atkFactor = 1.f - 4.f * c.attack;
    const float decFactor = 1.f - 4.f * c.decay;
    const float relFactor = 1.f - 4.f * v.fall;
    uint32_t n = 0;

    while (n < count && (falling ? (stage == kEnvRelease || stage == kEnvChoke) : stage == Expect))
    {
        if (until == 0 || until == kSnap)
        {
            const bool wasSnap = until == kSnap;
            // We already own the live envelope, stage and countdown in registers.
            target = retuneActive(v, frame, c, vget_lane_f32(dEnvBoost, 0), wasSnap);
            bt = v.boostT;
            until = kControlFrames;
            gL = v.gain = c.voiceGain;
            if (wasSnap)
            {
                coeff = target;
                boost = v.boost;
                dEnvBoost = vset_lane_f32(boost, dEnvBoost, 1);
            }
        }
        uint32_t remain = until;
        if (remain > count - n)
            remain = count - n;
        const uint32_t chunkEnd = n + remain;

        // 4-sample NEON batch: dedicated settled-Sustain loop avoids branch/register pressure from moving env/boost,
        // keeping every Q/D operand live in registers with zero stack spills inside the inner loop.
        if (remain >= 4 && v.step1 < 0x33333333u && v.step2 < 0x33333333u &&
            v.stepSub < 0x33333333u)
        {
            const uint32x4_t pwV = vld1q_u32(c.pwVec);
            const float32x4_t sqMixV = vld1q_f32(c.sqMix);
            const uint32x4_t stepV = vld1q_u32(&v.step1);
            const uint32x4_t step4V = vshlq_n_u32(stepV, 2);
            const uint32x4_t fiveStepV = vaddq_u32(step4V, stepV);
            const uint32x2_t dLcg = vld1_u32(c.loop);
            const float32x2_t dWarm = vld1_f32(reinterpret_cast<const float*>(c.loop + 2));
            const float32x2_t dK = vld1_f32(reinterpret_cast<const float*>(c.loop + 4));
            const float32x2_t dCap = vld1_f32(reinterpret_cast<const float*>(c.loop + 6));
            const float32x2_t dDrive = vld1_f32(c.drivePair);
            uint32x4_t qRng = initRng4(rng);
            float* lp = left + index;

#define KERF_STAGE_AB()                                                                                               \
    const uint32x4_t nextP4 = vaddq_u32(phaseV, step4V);                                                              \
    const uint32x4_t nextAt4 = vsubq_u32(nextP4, pwV);                                                                \
    const uint32x4_t hitV = vorrq_u32(vcltq_u32(nextP4, fiveStepV), vcltq_u32(nextAt4, fiveStepV));                   \
    const uint32x2_t hit2 = vorr_u32(vget_low_u32(hitV), vget_high_u32(hitV));                                        \
    uint32_t hitLo, hitHi;                                                                                            \
    asm("vmov %0, %1, %P2" : "=r"(hitLo), "=r"(hitHi) : "w"(hit2));                                                   \
    register float32x4_t qDriven asm("q5");                                                                           \
    if (__builtin_expect((hitLo | hitHi) == 0, 1))                                                                    \
    {                                                                                                                 \
        const uint32x4_t negMask = vshlq_n_u32(vcgeq_u32(nextP4, pwV), 31);                                           \
        const float32x4_t oscMix = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(sqMixV), negMask));          \
        const float32x2_t pair = vpadd_f32(vget_low_f32(oscMix), vget_high_f32(oscMix));                              \
        const float32x2_t osc2 = vpadd_f32(pair, pair);                                                               \
        qDriven = vcombine_f32(osc2, osc2);                                                                           \
    }                                                                                                                 \
    else                                                                                                              \
        qDriven = squareEdge4(phaseV, v, c);                                                                          \
    phaseV = nextP4;                                                                                                  \
    asm("vmul.i32 %q[r], %q[r], %P[lcg][0]\n\t"                                                                       \
        "vdup.32 q0, %P[lcg][1]\n\t"                                                                                  \
        "vadd.i32 %q[r], %q[r], q0\n\t"                                                                               \
        "vshr.u32 q0, %q[r], #8\n\t"                                                                                  \
        "vcvt.f32.u32 q0, q0, #23\n\t"                                                                                \
        "vmla.f32 %q[x], q0, %P[dr][0]\n\t"                                                                           \
        "vdup.32 q0, %P[w][0]\n\t"                                                                                    \
        "vmax.f32 %q[x], %q[x], q0\n\t"                                                                               \
        "vdup.32 q0, %P[w][1]\n\t"                                                                                    \
        "vmin.f32 %q[x], %q[x], q0\n\t"                                                                               \
        "vmul.f32 q0, %q[x], %q[x]\n\t"                                                                               \
        "vmul.f32 q0, q0, %P[dr][1]\n\t"                                                                              \
        "vdup.32 q7, %P[cap][0]\n\t"                                                                                  \
        "vmin.f32 q0, q0, q7\n\t"                                                                                     \
        "vmls.f32 %q[x], %q[x], q0"                                                                                   \
        : [r] "+w"(qRng), [x] "+w"(qDriven)                                                                           \
        : [lcg] "t"(dLcg), [dr] "t"(dDrive), [w] "t"(dWarm), [cap] "t"(dCap)                                          \
        : "q0", "q7");

            if (boost == bt)
            {
                const float32x2_t dGainB = vdup_n_f32(boost * gL);
                if (Expect == kEnvSustain && vget_lane_f32(dEnvBoost, 0) == sustain)
                {
                    while (n + 4 <= chunkEnd)
                    {
                        KERF_STAGE_AB()
#define KERF_LP_SETTLED(inS, outS)                       \
    "vmul.f32 q4, q4, %P[dk][0]\n\t"                     \
    "vmla.f32 q4, %q[tgt], %P[dk][1]\n\t"                \
    "vsub.f32 s2, " inS ", s25\n\t"                      \
    "vmul.f32 d0, d8, d12[0]\n\t"                        \
    "vadd.f32 s1, s25, s1\n\t"                           \
    "vmla.f32 s0, s17, s2\n\t"                           \
    "vmla.f32 s1, s18, s2\n\t"                           \
    "vmul.f32 " outS ", s1, s26\n\t"                     \
    "vadd.f32 d0, d0, d0\n\t"                            \
    "vsub.f32 d12, d0, d12\n\t"

                        asm volatile(KERF_LP_SETTLED("s20", "s28")
                                     KERF_LP_SETTLED("s21", "s29")
                                     KERF_LP_SETTLED("s22", "s30")
                                     KERF_LP_SETTLED("s23", "s31")
                                     "veor q0, q0, q0\n\t"
                                     "vmla.f32 q0, q7, %P[dg][0]\n\t"
                                     "vst1.32 {d0-d1}, [%[lp]]!\n\t"
                                     : [coeff] "+w"(coeff), [st] "+w"(dState), [lp] "+r"(lp)
                                     : [in] "w"(qDriven), [tgt] "w"(target), [dk] "t"(dK), [eb] "w"(dEnvBoost),
                                       [dg] "t"(dGainB)
                                     : "q0", "q7", "memory");
#undef KERF_LP_SETTLED
                        n += 4;
                        index += 4;
                        until -= 4;
                    }
                }
                else
                {
                    while (n + 4 <= chunkEnd)
                    {
                        if constexpr (Expect == kEnvAttack)
                        {
                            const float a = vget_lane_f32(dEnvBoost, 0);
                            if (c.attack >= 0.2f || (1.f - a) * atkFactor <= 0.00101f)
                                break;
                        }
                        else if constexpr (Expect == kEnvDecay)
                        {
                            const float a = vget_lane_f32(dEnvBoost, 0);
                            const float err = a >= sustain ? a - sustain : sustain - a;
                            if (c.decay >= 0.2f || err * decFactor <= 0.00151f)
                                break;
                        }
                        else if constexpr (Expect == kEnvSustain)
                        {
                            const float a = vget_lane_f32(dEnvBoost, 0);
                            if (a == sustain || reachesSustain(a, sustain, envKeep, envAdd))
                                break;
                        }
                        else if constexpr (Expect == kEnvRelease)
                        {
                            if (v.fall >= 0.2f || vget_lane_f32(dEnvBoost, 0) * relFactor <= 1.01e-6f)
                                break;
                        }

                        KERF_STAGE_AB()
                        if constexpr (Expect == kEnvRelease)
                        {
#define KERF_LP_REL(inS, outS)                           \
    "vmul.f32 s26, s26, %[ek]\n\t"                       \
    "vmul.f32 q4, q4, %P[dk][0]\n\t"                     \
    "vmla.f32 q4, %q[tgt], %P[dk][1]\n\t"                \
    "vsub.f32 s2, " inS ", s25\n\t"                      \
    "vmul.f32 d0, d8, d12[0]\n\t"                        \
    "vadd.f32 s1, s25, s1\n\t"                           \
    "vmla.f32 s0, s17, s2\n\t"                           \
    "vmla.f32 s1, s18, s2\n\t"                           \
    "vmul.f32 " outS ", s1, s26\n\t"                     \
    "vadd.f32 d0, d0, d0\n\t"                            \
    "vsub.f32 d12, d0, d12\n\t"

                            asm volatile(KERF_LP_REL("s20", "s28")
                                         KERF_LP_REL("s21", "s29")
                                         KERF_LP_REL("s22", "s30")
                                         KERF_LP_REL("s23", "s31")
                                         "veor q0, q0, q0\n\t"
                                         "vmla.f32 q0, q7, %P[dg][0]\n\t"
                                         "vst1.32 {d0-d1}, [%[lp]]!\n\t"
                                         : [coeff] "+w"(coeff), [st] "+w"(dState), [eb] "+w"(dEnvBoost), [lp] "+r"(lp)
                                         : [in] "w"(qDriven), [tgt] "w"(target), [dk] "t"(dK), [ek] "t"(envKeep),
                                           [dg] "t"(dGainB)
                                         : "q0", "q7", "memory");
#undef KERF_LP_REL
                        }
                        else
                        {
#define KERF_LP_ENV(inS, outS)                           \
    "vmul.f32 s26, s26, %[ek]\n\t"                       \
    "vadd.f32 s26, s26, %[ea]\n\t"                       \
    "vmul.f32 q4, q4, %P[dk][0]\n\t"                     \
    "vmla.f32 q4, %q[tgt], %P[dk][1]\n\t"                \
    "vsub.f32 s2, " inS ", s25\n\t"                      \
    "vmul.f32 d0, d8, d12[0]\n\t"                        \
    "vadd.f32 s1, s25, s1\n\t"                           \
    "vmla.f32 s0, s17, s2\n\t"                           \
    "vmla.f32 s1, s18, s2\n\t"                           \
    "vmul.f32 " outS ", s1, s26\n\t"                     \
    "vadd.f32 d0, d0, d0\n\t"                            \
    "vsub.f32 d12, d0, d12\n\t"

                            asm volatile(KERF_LP_ENV("s20", "s28")
                                         KERF_LP_ENV("s21", "s29")
                                         KERF_LP_ENV("s22", "s30")
                                         KERF_LP_ENV("s23", "s31")
                                         "veor q0, q0, q0\n\t"
                                         "vmla.f32 q0, q7, %P[dg][0]\n\t"
                                         "vst1.32 {d0-d1}, [%[lp]]!\n\t"
                                         : [coeff] "+w"(coeff), [st] "+w"(dState), [eb] "+w"(dEnvBoost), [lp] "+r"(lp)
                                         : [in] "w"(qDriven), [tgt] "w"(target), [dk] "t"(dK), [ek] "t"(envKeep),
                                           [ea] "t"(envAdd), [dg] "t"(dGainB)
                                         : "q0", "q7", "memory");
#undef KERF_LP_ENV
                        }
                        n += 4;
                        index += 4;
                        until -= 4;
                    }
                }
            }
            else
            {
                const float32x2_t dBoostKeep = {envKeep, kCoeffKeep};
                const float32x2_t dBoostAdd = {envAdd, bt * kCoeffStep};
                while (n + 4 <= chunkEnd)
                {
                    const float b = vget_lane_f32(dEnvBoost, 1);
                    const float bErr = b >= bt ? b - bt : bt - b;
                    if (bErr * 0.4096f <= 1.05e-6f)
                        break;
                    if constexpr (Expect == kEnvAttack)
                    {
                        const float a = vget_lane_f32(dEnvBoost, 0);
                        if (c.attack >= 0.2f || (1.f - a) * atkFactor <= 0.00101f)
                            break;
                    }
                    else if constexpr (Expect == kEnvDecay)
                    {
                        const float a = vget_lane_f32(dEnvBoost, 0);
                        const float err = a >= sustain ? a - sustain : sustain - a;
                        if (c.decay >= 0.2f || err * decFactor <= 0.00151f)
                            break;
                    }
                    else if constexpr (Expect == kEnvRelease)
                    {
                        if (v.fall >= 0.2f || vget_lane_f32(dEnvBoost, 0) * relFactor <= 1.01e-6f)
                            break;
                    }
                    else if constexpr (Expect == kEnvSustain)
                    {
                        const float a = vget_lane_f32(dEnvBoost, 0);
                        if (a == sustain || reachesSustain(a, sustain, envKeep, envAdd))
                            break;
                    }

                    KERF_STAGE_AB()
#define KERF_LP_BOOST(inS, outS)                         \
    "vmul.f32 d13, d13, %P[ebk]\n\t"                     \
    "vadd.f32 d13, d13, %P[eba]\n\t"                     \
    "vmul.f32 q4, q4, %P[dk][0]\n\t"                     \
    "vmla.f32 q4, %q[tgt], %P[dk][1]\n\t"                \
    "vsub.f32 s2, " inS ", s25\n\t"                      \
    "vmul.f32 " inS ", s27, %[gl]\n\t"                   \
    "vmul.f32 d0, d8, d12[0]\n\t"                        \
    "vadd.f32 s1, s25, s1\n\t"                           \
    "vmla.f32 s0, s17, s2\n\t"                           \
    "vmla.f32 s1, s18, s2\n\t"                           \
    "vmul.f32 " outS ", s1, s26\n\t"                     \
    "vadd.f32 d0, d0, d0\n\t"                            \
    "vsub.f32 d12, d0, d12\n\t"

                    asm volatile(KERF_LP_BOOST("s20", "s28")
                                 KERF_LP_BOOST("s21", "s29")
                                 KERF_LP_BOOST("s22", "s30")
                                 KERF_LP_BOOST("s23", "s31")
                                 "vmul.f32 q7, q7, q5\n\t"
                                 "veor q0, q0, q0\n\t"
                                 "vadd.f32 q0, q0, q7\n\t"
                                 "vst1.32 {d0-d1}, [%[lp]]!\n\t"
                                 : [coeff] "+w"(coeff), [st] "+w"(dState), [eb] "+w"(dEnvBoost), [in] "+w"(qDriven),
                                   [lp] "+r"(lp)
                                 : [tgt] "w"(target), [dk] "t"(dK), [ebk] "w"(dBoostKeep), [eba] "w"(dBoostAdd),
                                   [gl] "t"(gL)
                                 : "q0", "q7", "memory");
#undef KERF_LP_BOOST
                    n += 4;
                    index += 4;
                    until -= 4;
                }
            }
#undef KERF_STAGE_AB
            rng = vgetq_lane_u32(qRng, 3);
            boost = vget_lane_f32(dEnvBoost, 1);
        }

        if (n < chunkEnd)
        {
            const uint32x4_t pwV = {c.pwPhase, c.pwPhase, 0x80000000u, 0xFFFFFFFFu};
            const float32x4_t sqMixV = vld1q_f32(c.sqMix);
            const float32x2_t dK = {kCoeffKeep, kCoeffStep};
            const uint32x4_t stepV = vld1q_u32(&v.step1);
            const uint32x4_t twoStepV = vshlq_n_u32(stepV, 1);
            for (; n < chunkEnd && (falling ? (stage == kEnvRelease || stage == kEnvChoke) : stage == Expect); ++n)
            {
                --until;
                const uint32_t before = stage;
                float a = vget_lane_f32(dEnvBoost, 0);
                if constexpr (Expect == kEnvAttack)
                {
                    a = (a * envKeep) + envAdd;
                    if (a >= 0.999f)
                    {
                        a = 1.f;
                        stage = kEnvDecay;
                    }
                }
                else if constexpr (Expect == kEnvDecay)
                {
                    a = (a * envKeep) + envAdd;
                    const float err = a >= sustain ? a - sustain : sustain - a;
                    if (err <= 0.0015f)
                    {
                        a = sustain;
                        stage = kEnvSustain;
                    }
                }
                else if constexpr (Expect == kEnvSustain)
                {
                    if (a != sustain)
                        a = (a * envKeep) + envAdd;
                }
                else
                {
                    a = a * envKeep;
                    if (a <= 1.0e-6f)
                    {
                        a = 0.f;
                        stage = kEnvOff;
                    }
                }
                dEnvBoost = vset_lane_f32(a, dEnvBoost, 0);
                glideBoost(boost, bt);
                dEnvBoost = vset_lane_f32(boost, dEnvBoost, 1);

                rng = stepRng(rng);

                const uint32x4_t nextP = vaddq_u32(phaseV, stepV);
                const uint32x4_t nextAt = vsubq_u32(nextP, pwV);
                const uint32x4_t hitV = vcltq_u32(vminq_u32(nextP, nextAt), twoStepV);
                const uint32x2_t hit2 = vorr_u32(vget_low_u32(hitV), vget_high_u32(hitV));
                const uint32_t anyHit = vget_lane_u32(hit2, 0) | vget_lane_u32(hit2, 1);

                float oscSum;
                if (__builtin_expect(anyHit == 0, 1))
                {
                    const uint32x4_t negMask = vshlq_n_u32(vcgeq_u32(phaseV, pwV), 31);
                    const float32x4_t oscMix =
                        vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(sqMixV), negMask));
                    const float32x2_t pair = vpadd_f32(vget_low_f32(oscMix), vget_high_f32(oscMix));
                    oscSum = vget_lane_f32(vpadd_f32(pair, pair), 0);
                }
                else
                    oscSum = squareEdgeSum(phaseV, v, c);
                phaseV = nextP;

                const float nTerm = (static_cast<float>(rng >> 8) * (2.f / 16777216.f)) * c.noiseDrive;
                const float driven = warmDriven(oscSum + nTerm, c.curve, c.limit);

                float y;
                asm volatile("vmov s20, %[in]\n\t"
                             "vmul.f32 %q[coeff], %q[coeff], %P[dk][0]\n\t"
                             "vmla.f32 %q[coeff], %q[target], %P[dk][1]\n\t"
                             "vsub.f32 s20, s20, s25\n\t"
                             "vmul.f32 s21, s16, s24\n\t"
                             "vmla.f32 s21, s17, s20\n\t"
                             "vmul.f32 %[out], s17, s24\n\t"
                             "vadd.f32 %[out], s25, %[out]\n\t"
                             "vmla.f32 %[out], s18, s20\n\t"
                             "vadd.f32 s21, s21, s21\n\t"
                             "vsub.f32 s24, s21, s24\n\t"
                             "vadd.f32 s20, %[out], %[out]\n\t"
                             "vsub.f32 s25, s20, s25\n\t"
                             "vmul.f32 %[out], %[out], s26\n\t"
                             : [coeff] "+w"(coeff), [st] "+w"(dState), [out] "=&t"(y)
                             : [target] "w"(target), [dk] "t"(dK), [in] "t"(driven), [eb] "w"(dEnvBoost)
                             : "d10");
                if constexpr (Expect == kEnvRelease)
                {
                    if (stage == kEnvOff)
                        dState = vdup_n_f32(0.f);
                }
                left[index] = 0.f + y * (boost * gL);
                if constexpr (Expect == kEnvRelease)
                {
                    if (reportEnds && ends && endCount && before != kEnvOff && stage == kEnvOff)
                    {
                        EndEvent& e = ends[(*endCount)++];
                        e.frame = index;
                        e.voice = 0;
                        e.port = id.port;
                        e.channel = id.channel;
                        e.key = id.key;
                        e.noteId = id.noteId;
                    }
                }
                else
                    (void)before;
                ++index;
            }
        }
    }

    vst1q_u32(&v.phase1, phaseV);
    vst1q_f32(&v.a1, coeff);
    vst1_f32(&v.s1, dState);
    v.amp = vget_lane_f32(dEnvBoost, 0);
    v.boost = boost;
    v.rng = rng;
    v.until = until;
    v.stage = stage;
    return n;
#else
    (void)frame;
#if defined(__ARM_NEON)
    float s1 = v.s1, s2 = v.s2;
    uint32x4_t phaseV = vld1q_u32(&v.phase1);
    const uint32x4_t stepV = vld1q_u32(&v.step1);
    const uint32x4_t twoStepV = vshlq_n_u32(stepV, 1);
    const uint32x4_t pwV = {c.pwPhase, c.pwPhase, 0x80000000u, 0xFFFFFFFFu};
    const float32x4_t sqMixV = vld1q_f32(c.sqMix);
    float32x4_t coeff = vld1q_f32(&v.a1);
    const float32x4_t target = vld1q_f32(&v.a1t);
    const float atkKeep = 1.f - c.attack;
    const float decKeep = 1.f - c.decay;
    const float decMix = c.sustain * c.decay;
    const float relKeep = 1.f - v.fall;
    const float noiseDrive = c.noiseDrive, curve = c.curve;
#else
    float s1 = v.s1, s2 = v.s2;
    uint32_t p1 = v.phase1, p2 = v.phase2, ps = v.phaseSub;
    const uint32_t t1 = v.step1, t2 = v.step2, ts = v.stepSub, pw = c.pwPhase;
    float a1 = v.a1, a2 = v.a2, a3 = v.a3, k = v.k;
    const float a1t = v.a1t, a2t = v.a2t, a3t = v.a3t, kt = v.kt;
    const float g1 = c.sqMix[0], g2 = c.sqMix[1], gs = c.sqMix[2], bias = c.sqMix[3];
    const float atkKeep = 1.f - c.attack;
    const float decKeep = 1.f - c.decay;
    const float decMix = c.sustain * c.decay;
    const float relKeep = 1.f - v.fall;
    const float noiseDrive = c.noiseDrive, curve = c.curve;
#endif
    float amp = v.amp, gL = v.gain;
    uint32_t rng = v.rng, stage = v.stage, until = v.until;
    const float sustain = c.sustain;
    (void)sustain;
    const bool falling = Expect == kEnvRelease;
    uint32_t n = 0;

    for (; n < count && (falling ? (stage == kEnvRelease || stage == kEnvChoke) : stage == Expect); ++n)
    {
        --until;
        const uint32_t before = stage;
        if constexpr (Expect == kEnvAttack)
        {
            amp = (amp * atkKeep) + c.attack;
            if (amp >= 0.999f)
            {
                amp = 1.f;
                stage = kEnvDecay;
            }
        }
        else if constexpr (Expect == kEnvDecay)
        {
            amp = (amp * decKeep) + decMix;
            const float err = amp >= sustain ? amp - sustain : sustain - amp;
            if (err <= 0.0015f)
            {
                amp = sustain;
                stage = kEnvSustain;
            }
        }
        else if constexpr (Expect == kEnvSustain)
        {
            if (amp != sustain)
                amp = (amp * decKeep) + decMix;
        }
        else
        {
            amp = amp * relKeep;
            if (amp <= 1.0e-6f)
            {
                amp = 0.f;
                stage = kEnvOff;
            }
        }

        rng = stepRng(rng);

#if defined(__ARM_NEON)
        const uint32x4_t nextP = vaddq_u32(phaseV, stepV);
        const uint32x4_t nextAt = vsubq_u32(nextP, pwV);
        const uint32x4_t hitV = vcltq_u32(vminq_u32(nextP, nextAt), twoStepV);
        const uint32x2_t hit2 = vorr_u32(vget_low_u32(hitV), vget_high_u32(hitV));
        const uint32_t anyHit = vget_lane_u32(hit2, 0) | vget_lane_u32(hit2, 1);

        float32x2_t oscSumV;
        if (__builtin_expect(anyHit == 0, 1))
        {
            const uint32x4_t negMask = vshlq_n_u32(vcgeq_u32(phaseV, pwV), 31);
            const float32x4_t oscMix = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(sqMixV), negMask));
            const float32x2_t pair = vpadd_f32(vget_low_f32(oscMix), vget_high_f32(oscMix));
            oscSumV = vpadd_f32(pair, pair);
        }
        else
            oscSumV = vdup_n_f32(squareEdgeSum(phaseV, v, c));
        phaseV = nextP;

        glideBoost(boost, bt);
        const float nTerm = (static_cast<float>(rng >> 8) * (2.f / 16777216.f)) * noiseDrive;
        const float driven = warmDriven(vget_lane_f32(oscSumV, 0) + nTerm, curve, c.limit);
        coeff = glideQ(coeff, target);
        const float filtered =
            filterLow(driven, s1, s2, vgetq_lane_f32(coeff, 0), vgetq_lane_f32(coeff, 1), vgetq_lane_f32(coeff, 2));
        if constexpr (Expect == kEnvRelease)
        {
            if (stage == kEnvOff)
            {
                s1 = 0.f;
                s2 = 0.f;
            }
        }
        const float y = filtered * amp;
#else
        const float osc1 = squarePhase(p1, t1, pw, g1);
        const float osc2 = squarePhase(p2, t2, pw, g2);
        const float sub = squarePhase(ps, ts, 0x80000000u, gs);
        p1 += t1;
        p2 += t2;
        ps += ts;

        const float nTerm = (static_cast<float>(rng >> 8) * (2.f / 16777216.f)) * noiseDrive;
        const float x = ((osc1 + osc2) + (sub + bias)) + nTerm;
        const float driven = warmDriven(x, curve, c.limit);
        glideBoost(boost, bt);
        a1 = (a1 * kCoeffKeep) + (a1t * kCoeffStep);
        a2 = (a2 * kCoeffKeep) + (a2t * kCoeffStep);
        a3 = (a3 * kCoeffKeep) + (a3t * kCoeffStep);
        k = (k * kCoeffKeep) + (kt * kCoeffStep);
        const float filtered = filterLow(driven, s1, s2, a1, a2, a3);
        if constexpr (Expect == kEnvRelease)
        {
            if (stage == kEnvOff)
            {
                s1 = 0.f;
                s2 = 0.f;
            }
        }
        const float y = filtered * amp;
#endif
        left[index] = 0.f + y * (boost * gL);
        if constexpr (Expect == kEnvRelease)
        {
            if (reportEnds && ends && endCount && before != kEnvOff && stage == kEnvOff)
            {
                EndEvent& e = ends[(*endCount)++];
                e.frame = index;
                e.voice = 0;
                e.port = id.port;
                e.channel = id.channel;
                e.key = id.key;
                e.noteId = id.noteId;
            }
        }
        else
            (void)before;
        ++index;
    }
#if defined(__ARM_NEON)
    vst1q_u32(&v.phase1, phaseV);
    vst1q_f32(&v.a1, coeff);
    v.s1 = s1;
    v.s2 = s2;
#else
    v.phase1 = p1;
    v.phase2 = p2;
    v.phaseSub = ps;
    v.s1 = s1;
    v.s2 = s2;
    v.a1 = a1;
    v.a2 = a2;
    v.a3 = a3;
    v.k = k;
#endif
    v.boost = boost;
    v.amp = amp;
    v.rng = rng;
    v.until = until;
    v.stage = stage;
    return n;
#endif
}

// One out-of-line copy for each envelope stage, each placed with the audio code.
#define KERF_SQUARE_BLOCK(name, stage)                                                                              \
    KERF_AUDIO_SHIFT(name)                                                                                          \
    KERF_AUDIO_CODE(name) KERF_NOINLINE uint32_t name(Voice& v, const VoiceId& id, const Frame& frame,               \
                                                      const SampleCoeffs& c, float* left, uint32_t index,           \
                                                      uint32_t count, bool reportEnds, EndEvent* ends,              \
                                                      uint32_t* endCount)                                           \
    {                                                                                                               \
        return squareBlockKernel<stage>(v, id, frame, c, left, index, count, reportEnds, ends, endCount);           \
    }
KERF_SQUARE_BLOCK(squareBlockAttack, kEnvAttack)
KERF_SQUARE_BLOCK(squareBlockDecay, kEnvDecay)
KERF_SQUARE_BLOCK(squareBlockSustain, kEnvSustain)
KERF_SQUARE_BLOCK(squareBlockRelease, kEnvRelease)
#undef KERF_SQUARE_BLOCK

template <uint32_t Expect>
KERF_INLINE uint32_t squareBlock(Voice& v, const VoiceId& id, const Frame& frame, const SampleCoeffs& c, float* left,
                                 uint32_t index, uint32_t count, bool reportEnds, EndEvent* ends, uint32_t* endCount)
{
    static_assert(Expect == kEnvAttack || Expect == kEnvDecay || Expect == kEnvSustain || Expect == kEnvRelease);
    if constexpr (Expect == kEnvAttack)
        return squareBlockAttack(v, id, frame, c, left, index, count, reportEnds, ends, endCount);
    else if constexpr (Expect == kEnvDecay)
        return squareBlockDecay(v, id, frame, c, left, index, count, reportEnds, ends, endCount);
    else if constexpr (Expect == kEnvSustain)
        return squareBlockSustain(v, id, frame, c, left, index, count, reportEnds, ends, endCount);
    else
        return squareBlockRelease(v, id, frame, c, left, index, count, reportEnds, ends, endCount);
}

template <int W1, int W2, bool Lowpass>
void renderTuned(Voice& voice, const VoiceId& id, bool reportEnds, const Frame& frame, const SampleCoeffs& coeff,
                 uint32_t nframes, float* left, EndEvent* ends, uint32_t* endCount)
{
    uint32_t i = 0;
    if constexpr (W1 == 1 && W2 == 1 && Lowpass)
    {
#if defined(__arm__) && ! defined(__aarch64__)
        while (i < nframes && voice.stage != kEnvOff)
        {
            uint32_t got = 0;
            if (voice.stage == kEnvAttack)
                got = squareBlock<kEnvAttack>(voice, id, frame, coeff, left, i, nframes - i, reportEnds, ends,
                                              endCount);
            else if (voice.stage == kEnvDecay)
                got = squareBlock<kEnvDecay>(voice, id, frame, coeff, left, i, nframes - i, reportEnds, ends,
                                             endCount);
            else if (voice.stage == kEnvSustain)
            {
                if (voice.amp == coeff.sustain && voice.boost == coeff.boost && voice.boostT == coeff.boost &&
                    voice.gain == coeff.voiceGain)
                    got = squareSustainSettled(voice, frame, coeff, left, i, nframes - i);
                else
                    got = squareBlock<kEnvSustain>(voice, id, frame, coeff, left, i, nframes - i, reportEnds,
                                                   ends, endCount);
            }
            else
                got = squareBlock<kEnvRelease>(voice, id, frame, coeff, left, i, nframes - i, reportEnds, ends,
                                               endCount);
            if (got == 0)
                break;
            i += got;
        }
        return;
#endif
    }
    while (i < nframes && voice.stage != kEnvOff)
    {
        if (voice.until == 0 || voice.until == kSnap)
        {
            controlVoice(voice, frame, coeff);
            // controlVoice already decremented until for this retune sample (leaving kControlFrames - 1).
            // Put that count back so this chunk renders the retune sample and the remaining period together.
            ++voice.until;
        }
        uint32_t remain = voice.until;
        if (remain > nframes - i)
            remain = nframes - i;
        if constexpr (W1 == 1 && W2 == 1 && Lowpass)
        {
            uint32_t n = 0;
            while (n < remain && voice.stage != kEnvOff)
            {
                uint32_t got = 0;
                if (voice.stage == kEnvAttack)
                    got = squareBlock<kEnvAttack>(voice, id, frame, coeff, left, i, remain - n, reportEnds, ends,
                                                  endCount);
                else if (voice.stage == kEnvDecay)
                    got = squareBlock<kEnvDecay>(voice, id, frame, coeff, left, i, remain - n, reportEnds, ends,
                                                 endCount);
                else if (voice.stage == kEnvSustain)
                    got = squareBlock<kEnvSustain>(voice, id, frame, coeff, left, i, remain - n, reportEnds,
                                                   ends, endCount);
                else
                    got = squareBlock<kEnvRelease>(voice, id, frame, coeff, left, i, remain - n, reportEnds,
                                                   ends, endCount);
                if (got == 0)
                    break;
                n += got;
                i += got;
            }
        }
        else
        {
            for (uint32_t n = 0; n < remain && voice.stage != kEnvOff; ++n)
            {
                --voice.until;
                const uint32_t before = voice.stage;
                float l = 0.f;
                emitSample<W1, W2, Lowpass>(voice, coeff, l);
                left[i] = 0.f + l;
                if (reportEnds && ends && endCount && before != kEnvOff && voice.stage == kEnvOff)
                {
                    EndEvent& e = ends[(*endCount)++];
                    e.frame = i;
                    e.voice = 0;
                    e.port = id.port;
                    e.channel = id.channel;
                    e.key = id.key;
                    e.noteId = id.noteId;
                }
                ++i;
            }
        }
    }
}

KERF_INLINE void sampleVoice(Voice& v, const SampleCoeffs& c, float& outL)
{
    stepEnvelope(v.stage, v.amp, c.attack, c.decay, c.sustain, v.fall);

    const uint32_t s1 = v.step1;
    const uint32_t s2 = v.step2;
    const uint32_t ss = v.stepSub;
    const uint32_t pw = c.pwPhase;
    const float o1 = oscScaled(c.wave1, v.phase1, s1, pw, c.gain1);
    const float o2 = oscScaled(c.wave2, v.phase2, s2, pw, c.gain2);
    const float sub = squarePhase(v.phaseSub, ss, 0x80000000u, c.gainSub);

    v.phase1 += s1;
    v.phase2 += s2;
    v.phaseSub += ss;

    const uint32_t rng = stepRng(v.rng);
    v.rng = rng;
    const float nTerm = (static_cast<float>(rng >> 8) * (2.f / 16777216.f)) * c.noiseDrive;
    const float x = ((o1 + o2) + (sub + c.biasPre)) + nTerm;
    const float driven = warmDriven(x, c.curve, c.limit);

    glideVoice(v);
    glideBoost(v.boost, v.boostT);
    const float filtered = filterOut(driven, v.s1, v.s2, v.a1, v.a2, v.a3, v.k, c.mLp, c.mBp, c.mHp, c.mNotch);
    if (v.stage == kEnvOff)
    {
        v.s1 = 0.f;
        v.s2 = 0.f;
    }
    const float y = filtered * v.amp;
    outL = y * (v.boost * v.gain);
}

#if defined(__arm__) && ! defined(__aarch64__)
// Share the cold four-sample correction loop across all filter modes.
template <int Wave>
KERF_AUDIO_LINE KERF_NOINLINE float32x4_t waveEdge4(uint32_t phase, uint32_t step, uint32_t pw, float gain)
{
    alignas(16) float out[4];
    for (float& x : out)
    {
        x = oscAt<Wave>(phase, step, pw, gain);
        phase += step;
    }
    return vld1q_f32(out);
}

// Match the scalar phase accumulator modulo 2^32 in every lane.
KERF_INLINE uint32x4_t phases4(uint32_t phase, uint32_t step)
{
    return vmlaq_u32(vdupq_n_u32(phase), uint32x4_t{0, 1, 2, 3}, vdupq_n_u32(step));
}

KERF_INLINE float32x4_t oscWave4(int wave, uint32_t phase, uint32_t step, uint32_t pw, float gain)
{
    const uint32_t nextP4 = phase + (step << 2);
    const uint32_t fiveStep = step * 5u;
    if (wave == 2)
    {
        if (__builtin_expect((nextP4 & 0x7fffffffu) >= fiveStep, 1))
        {
            const uint32x4_t p4 = phases4(phase, step);
            const float32x4_t t = vcvtq_n_f32_u32(p4, 32);
            const float32x4_t tri =
                vsubq_f32(vmulq_n_f32(vabsq_f32(vsubq_f32(t, vdupq_n_f32(0.5f))), 4.f), vdupq_n_f32(1.f));
            return vmulq_n_f32(tri, gain);
        }
        return waveEdge4<2>(phase, step, pw, gain);
    }
    if (wave == 1)
    {
        if (__builtin_expect(nextP4 >= fiveStep && static_cast<uint32_t>(nextP4 - pw) >= fiveStep, 1))
            return vdupq_n_f32((nextP4 < pw ? 1.f : -1.f) * gain);
        return waveEdge4<1>(phase, step, pw, gain);
    }
    // Saw (wave == 0)
    if (__builtin_expect(nextP4 >= fiveStep, 1))
    {
        const uint32x4_t p4 = phases4(phase, step);
        const float32x4_t t = vcvtq_n_f32_u32(p4, 32);
        return vmulq_n_f32(vsubq_f32(vaddq_f32(t, t), vdupq_n_f32(1.f)), gain);
    }
    return waveEdge4<0>(phase, step, pw, gain);
}

// A 50% sub has two identical edge windows half a cycle apart. Folding the
// phase removes a compare and the steady plateaus already include the bias.
KERF_AUDIO_SHIFT(subEdge4)
KERF_AUDIO_CODE(subEdge4) KERF_NOINLINE float32x4_t subEdge4(uint32_t phase, uint32_t step, float gain, float bias)
{
    alignas(16) float out[4];
    for (float& x : out)
    {
        x = squarePhase(phase, step, 0x80000000u, gain) + bias;
        phase += step;
    }
    return vld1q_f32(out);
}

KERF_AUDIO_SHIFT(boostGains)
KERF_AUDIO_CODE(boostGains) KERF_NOINLINE float32x4_t boostGains(Voice& v)
{
    alignas(16) float gain[4];
    for (float& x : gain)
    {
        glideBoost(v.boost, v.boostT);
        x = v.boost * v.gain;
    }
    return vld1q_f32(gain);
}

// Unified 4-sample NEON voice kernel for all Saw, Triangle, Mixed and Multimode (BP/HP/Notch) settled blocks on
// AArch32, replacing 17 scalar template instantiations while staying bit-identical to sampleVoice.
template <bool Lowpass, bool StaticTune>
KERF_INLINE void generalBlockKernel(Voice& v, const VoiceId& id, const Frame& frame, const SampleCoeffs& c,
                                     float* left, uint32_t nframes, bool reportEnds, EndEvent* ends,
                                     uint32_t* endCount)
{
    uint32_t i = 0;
    // Keep all lanes of the random sequence live across the voice ticks.
    uint32x4_t qRng = initRng4(v.rng);
    // A muted oscillator still advances phase. The clipper maps either
    // sign of zero to +0, so the silent contribution can be omitted.
    uint32_t second;
    std::memcpy(&second, &c.gain2, sizeof second);
    const bool mute2 = second == 0;
    const float32x2_t dDrive = {c.noiseDrive, c.curve};
    const float32x4_t vBias = vdupq_n_f32(c.biasPre);
    const float atkFactor = 1.f - 4.f * c.attack;
    const float decFactor = 1.f - 4.f * c.decay;
    while (i < nframes && v.stage != kEnvOff)
    {
        if (v.until == 0 || v.until == kSnap)
        {
            if constexpr (StaticTune)
            {
                // A fresh coefficient build always retunes. After that, the
                // amp can only affect tuning through a linked filter envelope.
                if (c.parked && (c.filtEnvOct == 0.f || (v.stage == kEnvSustain && v.amp == c.sustain)))
                {
                    // Only an exact sustain can span ticks without a stage
                    // change. Otherwise advance just the current tick.
                    const bool settled = v.stage == kEnvSustain && v.amp == c.sustain;
                    v.until = advanceParkedLfo(v, c.lfoStep, settled ? nframes - i : 1);
                }
                else
                {
                    retuneActive(v, frame, c, v.amp, v.until == kSnap);
                    v.gain = c.voiceGain;
                    v.until = kControlFrames;
                    c.parked = c.filtEnvOct == 0.f || v.amp == c.sustain;
                }
            }
            else
            {
                retuneActive(v, frame, c, v.amp, v.until == kSnap);
                v.gain = c.voiceGain;
                v.until = kControlFrames;
            }
        }
        uint32_t remain = v.until;
        if (remain > nframes - i)
            remain = nframes - i;
        const uint32_t chunkEnd = i + remain;

        if (remain >= 4 && v.step1 < 0x33333333u && v.step2 < 0x33333333u &&
            v.stepSub < 0x33333333u)
        {
            const uint32x2_t dLcg = vld1_u32(c.loop);
            const float32x2_t dWarm = vld1_f32(reinterpret_cast<const float*>(c.loop + 2));
            register float32x2_t dK asm("d14") = vld1_f32(reinterpret_cast<const float*>(c.loop + 4));
            const float32x2_t dCap = vld1_f32(reinterpret_cast<const float*>(c.loop + 6));
            const float32x4_t capV = vld1q_dup_f32(reinterpret_cast<const float*>(c.loop + 6));
            register float32x4_t coeff asm("q4") = vld1q_f32(&v.a1);
            const float32x4_t target = vld1q_f32(&v.a1t);
            register float32x2_t dState asm("d12") = vld1_f32(&v.s1);
            register float32x2_t dEnvBoost asm("d13") = {v.amp, v.boost};
            const auto gain = vdupq_n_f32(v.boost * v.gain);
            const bool movingBoost = v.boost != v.boostT;
            const float relFactor = 1.f - 4.f * v.fall;
            float* lp = left + i;
            uint32_t p1 = v.phase1, p2 = v.phase2, ps = v.phaseSub;
            const uint32_t s1 = v.step1, s2 = v.step2, ss = v.stepSub;

            // Only the scalar tail can change the envelope stage.
            const uint32_t st = v.stage;
            const bool ampSettled = st == kEnvSustain && v.amp == c.sustain;
            const float envKeep = st == kEnvAttack ? 1.f - c.attack :
                                  (st == kEnvDecay || st == kEnvSustain) ? 1.f - c.decay : 1.f - v.fall;
            const float envAdd = st == kEnvAttack ? c.attack :
                                 (st == kEnvDecay || st == kEnvSustain) ? c.sustain * c.decay : 0.f;
            const uint32_t first = i;
            while (i + 4 <= chunkEnd)
            {
                const float a = vget_lane_f32(dEnvBoost, 0);
                if (st == kEnvSustain)
                {
                    if (! ampSettled && (a == c.sustain || reachesSustain(a, c.sustain, envKeep, envAdd)))
                        break;
                }
                else if (st == kEnvAttack)
                {
                    if (c.attack >= 0.2f || (1.f - a) * atkFactor <= 0.00101f)
                        break;
                }
                else if (st == kEnvDecay)
                {
                    const float err = a >= c.sustain ? a - c.sustain : c.sustain - a;
                    if (c.decay >= 0.2f || err * decFactor <= 0.00151f)
                        break;
                }
                else if (v.fall >= 0.2f || a * relFactor <= 1.01e-6f)
                    break;

                const float32x4_t o1 = oscWave4(c.wave1, p1, s1, c.pwPhase, c.gain1);
                const auto o2 = __builtin_expect(mute2, 0) ? vdupq_n_f32(0.f) : oscWave4(c.wave2, p2, s2, c.pwPhase, c.gain2);
                float32x4_t subMix = vBias;
                if (! c.skipSub)
                {
                    const uint32_t next = ps + (ss << 2);
                    if (__builtin_expect((next & 0x7fffffffu) >= 5u * ss, 1))
                        subMix = vdupq_n_f32((next >> 31) ? c.subMinus : c.subPlus);
                    else
                        subMix = subEdge4(ps, ss, c.gainSub, c.biasPre);
                }
                p1 += s1 << 2;
                p2 += s2 << 2;
                ps += ss << 2;

                register float32x4_t qDriven asm("q5") = vaddq_f32(vaddq_f32(o1, o2), subMix);

                // Noise, then the soft clip, four samples at a time. Only the lane multiplies need low D
                // registers; the clamp constants feed vdup and can use the entire register file. The low-pass
                // path reads the clip cap from a full Q register, which leaves q7 free for the filter.
#define KERF_NOISE_CLIP                          \
    "vmul.i32 %q[r], %q[r], %P[lcg][0]\n\t"      \
    "vdup.32 q0, %P[lcg][1]\n\t"                 \
    "vadd.i32 %q[r], %q[r], q0\n\t"              \
    "vshr.u32 q0, %q[r], #8\n\t"                 \
    "vcvt.f32.u32 q0, q0, #23\n\t"               \
    "vmla.f32 %q[x], q0, %P[dr][0]\n\t"          \
    "vdup.32 q0, %P[w][0]\n\t"                   \
    "vmax.f32 %q[x], %q[x], q0\n\t"              \
    "vdup.32 q0, %P[w][1]\n\t"                   \
    "vmin.f32 %q[x], %q[x], q0\n\t"              \
    "vmul.f32 q0, %q[x], %q[x]\n\t"              \
    "vmul.f32 q0, q0, %P[dr][1]\n\t"
                if constexpr (Lowpass)
                    asm(KERF_NOISE_CLIP
                        "vmin.f32 q0, q0, %q[cap]\n\t"
                        "vmls.f32 %q[x], %q[x], q0"
                        : [r] "+w"(qRng), [x] "+w"(qDriven)
                        : [lcg] "t"(dLcg), [dr] "t"(dDrive), [w] "w"(dWarm), [cap] "w"(capV)
                        : "q0");
                else
                    asm(KERF_NOISE_CLIP
                        "vdup.32 q7, %P[cap][0]\n\t"
                        "vmin.f32 q0, q0, q7\n\t"
                        "vmls.f32 %q[x], %q[x], q0"
                        : [r] "+w"(qRng), [x] "+w"(qDriven)
                        : [lcg] "t"(dLcg), [dr] "t"(dDrive), [w] "w"(dWarm), [cap] "w"(dCap)
                        : "q0", "q7");
#undef KERF_NOISE_CLIP

                // A moving resonance target changes only the post-filter gain.
                // Latch the four values in order instead of scalarizing the oscillators.
                const float32x4_t gains = __builtin_expect(movingBoost, 0) ? boostGains(v) : gain;
                if constexpr (Lowpass)
                {
                    if (ampSettled)
                    {
#define KERF_GLP_SETTLED(inS, outS)                      \
    "vmul.f32 q4, q4, %P[dk][0]\n\t"                     \
    "vmla.f32 q4, %q[tgt], %P[dk][1]\n\t"                \
    "vsub.f32 s2, " inS ", s25\n\t"                      \
    "vmul.f32 d0, d8, d12[0]\n\t"                        \
    "vadd.f32 s1, s25, s1\n\t"                           \
    "vmla.f32 s0, s17, s2\n\t"                           \
    "vmla.f32 s1, s18, s2\n\t"                           \
    "vmul.f32 " outS ", s1, s26\n\t"                     \
    "vadd.f32 d0, d0, d0\n\t"                            \
    "vsub.f32 d12, d0, d12\n\t"

                        asm volatile(KERF_GLP_SETTLED("s20", "s20")
                                     KERF_GLP_SETTLED("s21", "s21")
                                     KERF_GLP_SETTLED("s22", "s22")
                                     KERF_GLP_SETTLED("s23", "s23")
                                     "veor q0, q0, q0\n\t"
                                     "vmla.f32 q0, q5, %q[dg]\n\t"
                                     "vst1.32 {d0-d1}, [%[lp]]!\n\t"
                                     : [coeff] "+w"(coeff), [st] "+w"(dState), [lp] "+r"(lp), [in] "+w"(qDriven)
                                     : [tgt] "w"(target), [dk] "t"(dK), [eb] "w"(dEnvBoost), [dg] "w"(gains)
                                     : "q0", "memory");
#undef KERF_GLP_SETTLED
                    }
                    else
                    {
#define KERF_GLP_ENV(inS, outS)                          \
    "vmul.f32 s26, s26, %[ek]\n\t"                       \
    "vadd.f32 s26, s26, %[ea]\n\t"                       \
    "vmul.f32 q4, q4, %P[dk][0]\n\t"                     \
    "vmla.f32 q4, %q[tgt], %P[dk][1]\n\t"                \
    "vsub.f32 s2, " inS ", s25\n\t"                      \
    "vmul.f32 d0, d8, d12[0]\n\t"                        \
    "vadd.f32 s1, s25, s1\n\t"                           \
    "vmla.f32 s0, s17, s2\n\t"                           \
    "vmla.f32 s1, s18, s2\n\t"                           \
    "vmul.f32 " outS ", s1, s26\n\t"                     \
    "vadd.f32 d0, d0, d0\n\t"                            \
    "vsub.f32 d12, d0, d12\n\t"

                        asm volatile(KERF_GLP_ENV("s20", "s20")
                                     KERF_GLP_ENV("s21", "s21")
                                     KERF_GLP_ENV("s22", "s22")
                                     KERF_GLP_ENV("s23", "s23")
                                     "veor q0, q0, q0\n\t"
                                     "vmla.f32 q0, q5, %q[dg]\n\t"
                                     "vst1.32 {d0-d1}, [%[lp]]!\n\t"
                                     : [coeff] "+w"(coeff), [st] "+w"(dState), [eb] "+w"(dEnvBoost), [lp] "+r"(lp),
                                       [in] "+w"(qDriven)
                                     : [tgt] "w"(target), [dk] "t"(dK), [ek] "t"(envKeep), [ea] "t"(envAdd),
                                       [dg] "w"(gains)
                                     : "q0", "memory");
#undef KERF_GLP_ENV
                    }
                }
                else
                {
                    alignas(16) float drivenBuf[4];
                    vst1q_f32(drivenBuf, qDriven);
                    float s1f = vget_lane_f32(dState, 0);
                    float s2f = vget_lane_f32(dState, 1);
                    float af = vget_lane_f32(dEnvBoost, 0);
                    alignas(16) float yBuf[4];
                    for (int j = 0; j < 4; ++j)
                    {
                        if (! ampSettled)
                            af = (af * envKeep) + envAdd;
                        coeff = glideQ(coeff, target);
                        alignas(16) float cf[4];
                        vst1q_f32(cf, coeff);
                        const float flt = filterOut(drivenBuf[j], s1f, s2f, cf[0], cf[1], cf[2], cf[3], c.mLp, c.mBp,
                                                    c.mHp, c.mNotch);
                        yBuf[j] = flt * af;
                    }
                    dState = vset_lane_f32(s2f, vdup_n_f32(s1f), 1);
                    dEnvBoost = vset_lane_f32(af, dEnvBoost, 0);
                    const float32x4_t qY = vld1q_f32(yBuf);
                    float32x4_t qL = vmlaq_f32(vdupq_n_f32(0.f), qY, gains);
                    vst1q_f32(lp, qL);
                    lp += 4;
                }

                i += 4;
            }

            // Count only complete groups here. The scalar tail subtracts its own frames.
            v.until -= i - first;
            v.phase1 = p1;
            v.phase2 = p2;
            v.phaseSub = ps;
            vst1q_f32(&v.a1, coeff);
            vst1_f32(&v.s1, dState);
            v.amp = vget_lane_f32(dEnvBoost, 0);
        }

        if (i == chunkEnd)
            continue;
        v.rng = vgetq_lane_u32(qRng, 3);
        while (i < chunkEnd && v.stage != kEnvOff)
        {
            --v.until;
            const uint32_t before = v.stage;
            float l = 0.f;
            sampleVoice(v, c, l);
            left[i] = 0.f + l;
            if (reportEnds && ends && endCount && before != kEnvOff && v.stage == kEnvOff)
            {
                EndEvent& e = ends[(*endCount)++];
                e.frame = i;
                e.voice = 0;
                e.port = id.port;
                e.channel = id.channel;
                e.key = id.key;
                e.noteId = id.noteId;
            }
            ++i;
        }
        // A scalar remainder may be followed by a second vector span.
        if (i == nframes || v.stage == kEnvOff)
            return;
        qRng = initRng4(v.rng);
    }
    v.rng = vgetq_lane_u32(qRng, 3);
}

// One out-of-line copy of the kernel for each filter and tuning case, each placed with the audio code.
#define KERF_GENERAL_BLOCK(name, lowpass, staticTune)                                                               \
    KERF_AUDIO_SHIFT(name)                                                                                          \
    KERF_AUDIO_CODE(name) KERF_NOINLINE void name(Voice& v, const VoiceId& id, const Frame& frame,                   \
                                                  const SampleCoeffs& c, float* left, uint32_t nframes,             \
                                                  bool reportEnds, EndEvent* ends, uint32_t* endCount)              \
    {                                                                                                               \
        generalBlockKernel<lowpass, staticTune>(v, id, frame, c, left, nframes, reportEnds, ends, endCount);        \
    }
KERF_GENERAL_BLOCK(generalBlockLowpass, true, false)
KERF_GENERAL_BLOCK(generalBlockLowpassStatic, true, true)
KERF_GENERAL_BLOCK(generalBlockMulti, false, false)
KERF_GENERAL_BLOCK(generalBlockMultiStatic, false, true)
#undef KERF_GENERAL_BLOCK

template <bool Lowpass>
KERF_INLINE void generalBlock(Voice& v, const VoiceId& id, const Frame& frame, const SampleCoeffs& c, float* left,
                              uint32_t nframes, bool reportEnds, EndEvent* ends, uint32_t* endCount)
{
    if (staticTuneBlock(v, frame, c))
        return Lowpass ? generalBlockLowpassStatic(v, id, frame, c, left, nframes, reportEnds, ends, endCount)
                       : generalBlockMultiStatic(v, id, frame, c, left, nframes, reportEnds, ends, endCount);
    return Lowpass ? generalBlockLowpass(v, id, frame, c, left, nframes, reportEnds, ends, endCount)
                   : generalBlockMulti(v, id, frame, c, left, nframes, reportEnds, ends, endCount);
}
#endif

#if defined(__arm__) && ! defined(__aarch64__)
// Generate four successive values in sample order. Settled controls only need a broadcast.
KERF_INLINE float32x4_t ramp4(Ramp& r)
{
    if (r.settled())
        return vdupq_n_f32(r.value());
    alignas(16) float values[4];
    r.next4(values);
    return vld1q_f32(values);
}

// Only groups near an edge need the lane-specific widths and polynomial.
KERF_AUDIO_SHIFT(movingEdge4)
KERF_AUDIO_CODE(movingEdge4) KERF_NOINLINE float32x4_t movingEdge4(uint32_t phase, uint32_t step, uint32x4_t widths)
{
    const auto phases = phases4(phase, step);
    const uint32x4_t ahead = vaddq_u32(phases, vdupq_n_u32(step));
    const uint32x4_t edge = vcltq_u32(vminq_u32(ahead, vsubq_u32(ahead, widths)), vdupq_n_u32(2 * step));
    const auto either = vorr_u32(vget_high_u32(edge), vget_low_u32(edge));
    if (__builtin_expect((vget_lane_u32(either, 0) | vget_lane_u32(either, 1)) == 0, 1))
        return vbslq_f32(vcltq_u32(phases, widths), vdupq_n_f32(1.f), vdupq_n_f32(-1.f));
    alignas(16) float values[4];
    alignas(16) uint32_t pw[4];
    vst1q_u32(pw, widths);
    for (unsigned j = 0; j < 4; ++j)
    {
        values[j] = squarePhase(phase, step, pw[j], 1.f);
        phase += step;
    }
    return vld1q_f32(values);
}

KERF_AUDIO_SHIFT(movingNonPulse4)
KERF_AUDIO_CODE(movingNonPulse4) KERF_NOINLINE float32x4_t movingNonPulse4(int wave, uint32_t phase, uint32_t step)
{
    return oscWave4(wave, phase, step, 0, 1.f);
}

// Keep the common square plateau test inline for both oscillators.
KERF_INLINE float32x4_t movingWave4(int wave, uint32_t phase, uint32_t step, uint32x4_t widths)
{
    if (wave != 1)
        return movingNonPulse4(wave, phase, step);
    // Even a moving duty cycle is often far from every sample in the group.
    // The wrap test still applies to the fixed rising edge.
    const uint32_t next = phase + 4u * step;
    const uint32_t five = 5u * step;
    const auto lo = vmin_u32(vget_low_u32(widths), vget_high_u32(widths));
    const auto hi = vmax_u32(vget_low_u32(widths), vget_high_u32(widths));
    if (next >= five)
    {
        if (next < vget_lane_u32(vpmin_u32(lo, lo), 0))
            return vdupq_n_f32(1.f);
        if (next - five >= vget_lane_u32(vpmax_u32(hi, hi), 0))
            return vdupq_n_f32(-1.f);
    }
    return movingEdge4(phase, step, widths);
}

// A source ramp changes the oscillator gains or the clipper on every sample. The
// phase steps stay constant until the next tick, so the independent part runs four
// wide. Keep the TPT recurrence and envelope steps in the original sample order.
KERF_AUDIO_SHIFT(movingGroups)
KERF_AUDIO_CODE(movingGroups) KERF_NOINLINE void movingGroups(Voice& v, const Frame& f, Sources& src, uint32_t count, float* __restrict__ out)
{
    const auto gain = [](int w) { return w == 0 ? kSawGain : w == 1 ? kSquareGain : kTriGain; };
    const float g1 = gain(f.wave1) * kSourceScale, g2 = gain(f.wave2) * kSourceScale;
    // A fixed 50% duty cycle lets the sub reuse the regular plateau/edge test.
    const bool muteSub = src.sub.settled() && src.sub.value() == 0.f;
    uint32x4_t rng = initRng4(v.rng);
    auto coeff = vld1q_f32(&v.a1);
    const auto target = vld1q_f32(&v.a1t);
    float s1 = v.s1, s2 = v.s2, amp = v.amp, boost = v.boost;
    uint32_t stage = v.stage;
    for (uint32_t i = 0; i < count; i += 4)
    {
        const auto drive = vminq_f32(vdupq_n_f32(1.f), vmaxq_f32(vdupq_n_f32(0.f), ramp4(src.drive)));
        const auto pre = vmlaq_n_f32(vdupq_n_f32(1.15f), drive, 2.4f);
        const auto m1 = vmulq_n_f32(ramp4(src.mix1), g1);
        const auto m2 = vmulq_n_f32(ramp4(src.mix2), g2);
        const auto noise = vmulq_f32(vmulq_n_f32(ramp4(src.noise), kNoiseGain * kSourceScale), pre);
        const auto pw = vmlaq_n_f32(vdupq_n_f32(.05f), ramp4(src.pulse), .9f);
        const auto width = vcvtq_n_u32_f32(vminq_f32(vdupq_n_f32(.95f), vmaxq_f32(vdupq_n_f32(.05f), pw)), 32);
        const auto dc = vmlaq_n_f32(vdupq_n_f32(-1.f), vcvtq_n_f32_u32(width, 32), 2.f);
        const auto sum = vaddq_f32(f.wave1 == 1 ? m1 : vdupq_n_f32(0.f), f.wave2 == 1 ? m2 : vdupq_n_f32(0.f));
        const auto bias = vsubq_f32(vmulq_f32(vnegq_f32(vmulq_f32(dc, sum)), pre), noise);
        const auto a = vmulq_f32(movingWave4(f.wave1, v.phase1, v.step1, width), vmulq_f32(m1, pre));
        const auto b = vmulq_f32(movingWave4(f.wave2, v.phase2, v.step2, width), vmulq_f32(m2, pre));
        auto s = vdupq_n_f32(0.f);
        if (! muteSub)
        {
            const auto sub = vmulq_f32(vmulq_n_f32(ramp4(src.sub), kSubGain * kSourceScale), pre);
            s = vmulq_f32(oscWave4(1, v.phaseSub, v.stepSub, 0x80000000u, 1.f), sub);
        }
        v.phase1 += 4 * v.step1;
        v.phase2 += 4 * v.step2;
        v.phaseSub += 4 * v.stepSub;
        rng = vaddq_u32(vmulq_n_u32(rng, kLcgA4), vdupq_n_u32(kLcgC4));
        const auto n = vcvtq_n_f32_u32(vshrq_n_u32(rng, 8), 23);
        const auto mix = vmlaq_f32(vaddq_f32(vaddq_f32(a, b), vaddq_f32(s, bias)), n, noise);
        const auto smooth = ramp4(src.smooth);
        const auto curve = vmlaq_f32(vdupq_n_f32(.18f), vmulq_n_f32(drive, .55f),
                                      vsubq_f32(vdupq_n_f32(1.f), smooth));
        const auto limit = vmlsq_n_f32(vdupq_n_f32(1.65f), smooth, .29f);
        const auto x = vminq_f32(vmaxq_f32(mix, vnegq_f32(limit)), limit);
        const auto cut = vminq_f32(vdupq_n_f32(.72f), vmulq_f32(curve, vmulq_f32(x, x)));
        alignas(16) float driven[4];
        vst1q_f32(driven, vmlsq_f32(x, x, cut));
        for (unsigned j = 0; j < 4; ++j)
        {
            stepEnvelope(stage, amp, f.attackStep, f.decayStep, f.sustain, v.fall);
            coeff = glideQ(coeff, target);
            glideBoost(boost, v.boostT);
            const float a1 = vgetq_lane_f32(coeff, 0), a2 = vgetq_lane_f32(coeff, 1), a3 = vgetq_lane_f32(coeff, 2);
            const float y = f.mLp == 1.f
                                ? filterLow(driven[j], s1, s2, a1, a2, a3)
                                : filterOut(driven[j], s1, s2, a1, a2, a3, vgetq_lane_f32(coeff, 3),
                                            f.mLp, f.mBp, f.mHp, f.mNotch);
            out[i + j] = 0.f + (y * amp) * (boost * v.gain);
        }
    }
    v.s1 = s1;
    v.s2 = s2;
    v.amp = amp;
    v.boost = boost;
    v.stage = stage;
    v.rng = vgetq_lane_u32(rng, 3);
    vst1q_f32(&v.a1, coeff);
    v.until -= count;
}
#endif

} // namespace

// engine_warp.cpp includes this file for the helpers above, which it needs, and leaves out what follows.
#if ! defined(KERF_WARP_UNIT)
KERF_AUDIO_SHIFT(renderSources)
KERF_AUDIO_CODE(renderSources) uint32_t renderSources(Voice& voice, const VoiceId& id, Frame& f, Sources& sources, uint32_t count,
                       float sampleRate, float* out)
{
    SampleCoeffs c;
    uint32_t i = 0;
#if defined(__arm__) && ! defined(__aarch64__)
    // For a falling envelope, (1 - fall)^n >= 1 - n * fall. Leave room for
    // float rounding and use the sample loop whenever a note could end in this span.
    if (count >= 4 && (voice.stage <= kEnvSustain || voice.amp * (1.f - count * voice.fall) > 1.01e-6f))
    {
        if (voice.until == kSnap || voice.until == 0)
        {
            // Only drive affects tuning. Peek at the first value without advancing twice.
            auto drive = sources.drive;
            f.driveGain = drive.next();
            tuneFrom(f, id, sampleRate, std::clamp(f.driveGain, 0.f, 1.f), c);
            retuneActive(voice, f, c, voice.amp, voice.until == kSnap);
            voice.gain = c.voiceGain;
            voice.until = kControlFrames;
        }
        // A raised sub can now be the fastest oscillator. All five-step
        // edge tests must fit in one phase word, including the sub.
        if (voice.step1 < 0x33333333u && voice.step2 < 0x33333333u && voice.stepSub < 0x33333333u)
        {
            i = count & ~3u;
            movingGroups(voice, f, sources, i, out);
            if (i == count)
                return count;
            sources.read(f);
        }
    }
#endif
    for (; i < count; ++i)
    {
        // The caller initialized the frame at the start of the span. Leave
        // settled source values in it, including ramps that end mid-span.
        if (! sources.mix1.settled())
            f.mix1 = sources.mix1.next() * kSourceScale;
        if (! sources.mix2.settled())
            f.mix2 = sources.mix2.next() * kSourceScale;
        if (! sources.sub.settled())
            f.mixSub = sources.sub.next() * kSourceScale;
        if (! sources.noise.settled())
            f.mixNoise = sources.noise.next() * kSourceScale;
        if (! sources.drive.settled())
            f.driveGain = sources.drive.next();
        if (! sources.smooth.settled())
            f.smooth = sources.smooth.next();
        if (! sources.pulse.settled())
            f.pw = Sources::pulseWidth(sources.pulse.next());
        if (voice.until == kSnap || voice.until == 0)
        {
            coeffsFrom(f, id, sampleRate, c);
            controlVoice(voice, f, c);
        }
        else
        {
            --voice.until;
            mixFrom(c, f);
        }
        float l;
        sampleVoice(voice, c, l);
        out[i] = 0.f + l; // preserve the sign of zero from mixing into a cleared buffer
        if (voice.stage == kEnvOff)
        {
            sources.advance(count - i - 1);
            std::memset(out + i + 1, 0, (count - i - 1) * sizeof(float));
            return i + 1;
        }
    }
    return count;
}

template <bool kUniform>
void renderBlock(Voice& voice, const VoiceId& id, bool reportEnds, const Frame* frames, uint32_t nframes,
                 float sampleRate, float* left, EndEvent* ends, uint32_t* endCount,
                 SampleCoeffs& held, uint32_t stride = 0)
{
    if constexpr (kUniform)
    {
        const bool lp = held.mLp == 1.f && held.mBp == 0.f && held.mHp == 0.f && held.mNotch == 0.f;
        const int w1 = held.wave1;
        const int w2 = held.wave2;
        if (w1 == 1 && w2 == 1 && lp)
        {
            renderTuned<1, 1, true>(voice, id, reportEnds, frames[0], held, nframes, left, ends, endCount);
            return;
        }
        if (w1 >= 0 && w1 <= 2 && w2 >= 0 && w2 <= 2)
        {
#if defined(__arm__) && ! defined(__aarch64__)
            if (lp)
                generalBlock<true>(voice, id, frames[0], held, left, nframes, reportEnds, ends, endCount);
            else
                generalBlock<false>(voice, id, frames[0], held, left, nframes, reportEnds, ends, endCount);
            return;
#else
#define KERF_TUNE(A, B)                                                                                              \
    if (w1 == (A) && w2 == (B))                                                                                      \
    {                                                                                                                \
        if (lp)                                                                                                      \
            renderTuned<(A), (B), true>(voice, id, reportEnds, frames[0], held, nframes, left, ends,          \
                                        endCount);                                                                   \
        else                                                                                                         \
            renderTuned<(A), (B), false>(voice, id, reportEnds, frames[0], held, nframes, left, ends,         \
                                         endCount);                                                                  \
        return;                                                                                                      \
    }
            KERF_TUNE(0, 0)
            KERF_TUNE(0, 1)
            KERF_TUNE(0, 2)
            KERF_TUNE(1, 0)
            KERF_TUNE(1, 1)
            KERF_TUNE(1, 2)
            KERF_TUNE(2, 0)
            KERF_TUNE(2, 1)
            KERF_TUNE(2, 2)
#undef KERF_TUNE
#endif
        }
    }
    for (uint32_t frame = 0; frame < nframes; ++frame)
    {
        if (voice.stage == kEnvOff)
            continue;
        const uint32_t before = voice.stage;
        const bool tunes = voice.until == kSnap || voice.until == 0;
        const Frame& input = frames[kUniform ? 0 : frame * stride];
        if constexpr (! kUniform)
        {
            if (tunes)
                coeffsFrom(input, id, sampleRate, held);
            else
                mixFrom(held, input);
        }
        // The retune is a separate call so its Taylor series stays out of the sample loop's instruction lines.
        if (tunes)
            controlVoice(voice, input, held);
        else
            --voice.until;
        float l = 0.f;
        sampleVoice(voice, held, l);
        left[frame] = 0.f + l;
        if (! reportEnds || ! ends || ! endCount || before == kEnvOff || voice.stage != kEnvOff)
            continue;
        EndEvent& e = ends[(*endCount)++];
        e.frame = frame;
        e.voice = 0;
        e.port = id.port;
        e.channel = id.channel;
        e.key = id.key;
        e.noteId = id.noteId;
    }
}

// Each kernel owns its output. Add to positive zero in registers to retain
// the original signed-zero behavior without reading a cleared buffer.
KERF_AUDIO_SHIFT(renderPrepared)
KERF_AUDIO_CODE(renderPrepared) void renderPrepared(Voice& voice, const VoiceId& id, Prepared& block, uint32_t nframes, float sampleRate,
                    float* left, EndEvent* ends, uint32_t* endCount)
{
    if (! block.valid)
        coeffsFrom(block.frame, id, sampleRate, block.coeffs);
#if defined(__arm__) && ! defined(__aarch64__)
    // The plug-in supplies one of three waveforms and exactly one filter mode.
    // Skip the generic frame dispatch and its fallback for arbitrary mixes.
    const auto& c = block.coeffs;
    if (c.mLp != 1.f)
        generalBlock<false>(voice, id, block.frame, c, left, nframes, true, ends, endCount);
    else if (c.wave1 == 1 && c.wave2 == 1)
        renderTuned<1, 1, true>(voice, id, true, block.frame, c, nframes, left, ends, endCount);
    else
        generalBlock<true>(voice, id, block.frame, c, left, nframes, true, ends, endCount);
#else
    renderBlock<true>(voice, id, true, &block.frame, nframes, sampleRate, left, ends, endCount, block.coeffs);
#endif
}

void renderVoice(Kernel kernel, Voice& voice, const VoiceId& id, bool reportEnds, const Frame* frames, uint32_t nframes,
                 float sampleRate, float* left, float* right, EndEvent* ends, uint32_t* endCount, uint32_t frameStride)
{
    if (nframes == 0)
        return;
    SampleCoeffs held;
    if (frameStride == 0 && kernel == nativeKernel())
    {
        coeffsFrom(frames[0], id, sampleRate, held);
        renderBlock<true>(voice, id, reportEnds, frames, nframes, sampleRate, left, ends, endCount, held);
    }
    else
    {
        // A scalar reference on NEON hosts uses the per-sample oscillator/filter loop.
        renderBlock<false>(voice, id, reportEnds, frames, nframes, sampleRate, left, ends, endCount,
                           held, frameStride != 0 ? 1 : 0);
    }
    if (right != left)
        std::memcpy(right, left, nframes * sizeof(float));
}

#endif
} // namespace kerf
