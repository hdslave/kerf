// SPDX-License-Identifier: MIT
//
// One voice, one sample at a time, on the scalar VFP unit. PolyBLEP returns immediately when the phase is away
// from a wrap. The products are written out in the same order as the scalar reference, and the file is compiled
// with -ffp-contract=off so nothing folds a multiply into an add.
#include "engine.h"

#include <cstring>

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

#if defined(__GNUC__)
#define KERF_INLINE __attribute__((always_inline)) inline
#define KERF_NOINLINE __attribute__((noinline))
#else
#define KERF_INLINE inline
#define KERF_NOINLINE
#endif


KERF_INLINE float warm(float s, float pre, float curve)
{
    float x = s * pre;
    if (x > 1.65f)
        x = 1.65f;
    else if (x < -1.65f)
        x = -1.65f;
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
        const float keep = 1.f - decay;
        amp = (amp * keep) + (sustain * decay);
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

// The polynomial, only when the 32-bit phase is within one step of a wrap. Away from a wrap this is two integer
// compares. The curve is the same PolyBLEP the float phase used.
KERF_INLINE float blepPhase(uint32_t phase, uint32_t step, float inc, float inv)
{
    if (step == 0)
        return 0.f;
    if (__builtin_expect(phase < step, 0))
    {
        const float x = phaseUnit(phase) * inv;
        return (x + x) - (x * x) - 1.f;
    }
    if (__builtin_expect(phase >= (0u - step), 0))
    {
        const float x = (phaseUnit(phase) - 1.f) * inv;
        return ((x * x + x) + x) + 1.f;
    }
    return 0.f;
}

KERF_INLINE float squarePhase(uint32_t phase, uint32_t step, uint32_t pw, float inc, float inv, float gain)
{
    const float edge = blepPhase(phase, step, inc, inv);
    const float other = blepPhase(phase + pw, step, inc, inv);
    const float level = phase < pw ? 1.f : -1.f;
    return (level + edge - other) * gain;
}

// A saw uses the wrap edge, a square uses the wrap and the pulse-width edge, a triangle uses none.
KERF_INLINE float oscillator(int wave, uint32_t phase, uint32_t step, uint32_t pw, float inc, float inv)
{
    if (wave == 2)
    {
        const float t = phaseUnit(phase);
        return ((4.f * __builtin_fabsf(t - 0.5f)) - 1.f) * kTriGain;
    }
    if (wave == 1)
        return squarePhase(phase, step, pw, inc, inv, kSquareGain);
    const float t = phaseUnit(phase);
    return (((t + t) - 1.f) - blepPhase(phase, step, inc, inv)) * kSawGain;
}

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

float clampInc(float inc)
{
    if (inc > kMaxInc)
        return kMaxInc;
    if (inc < kMinInc)
        return kMinInc;
    return inc;
}

KERF_NOINLINE void controlVoice(Voice& v, const VoiceId& id, const Frame& f, float sampleRate)
{
    if (v.stage == kEnvOff)
        return;
    const bool snap = v.until == kSnap;
    if (! snap && v.until > 0)
    {
        --v.until;
        return;
    }
    v.until = kControlFrames;

    const float target = (static_cast<float>(id.key) - 69.f) + id.bend + f.bend;
    if (f.glideCoeff == 0.f)
        v.currentSemi = target;
    else
        v.currentSemi += (target - v.currentSemi) * f.glideCoeff;

    float lfoStep = f.lfoInc * static_cast<float>(kControlFrames);
    if (!(lfoStep >= 0.f))
        lfoStep = 0.f;
    else if (lfoStep > 0.5f)
        lfoStep = 0.5f;
    float lfo = v.lfoPhase + lfoStep;
    if (lfo >= 1.f)
        lfo -= 1.f;
    v.lfoPhase = lfo;
    const float lfoTri = (4.f * __builtin_fabsf(lfo - 0.5f)) - 1.f;

    const float semi = v.currentSemi + lfoTri * f.lfoPitch;
    const float inc1 = clampInc((440.f * audioExp2(semi * (1.f / 12.f))) / sampleRate);
    const float inc2 = clampInc(inc1 * audioExp2(f.detune * (1.f / 12.f)));
    const float incS = clampInc(inc1 * 0.5f);
    v.inc1 = inc1;
    v.inc2 = inc2;
    v.incSub = incS;
    v.inv1 = 1.f / inc1;
    v.inv2 = 1.f / inc2;
    v.invSub = 1.f / incS;

    const float oct = (kFilterEnvOctaves * f.filtEnv * v.amp) +
                      (f.keyTrack * ((static_cast<float>(id.key) - 60.f) * (1.f / 12.f))) + (lfoTri * f.lfoFilter) +
                      ((id.pressure + f.pressure) * kPressureOctaves);
    float hz = f.cutoffHz * audioExp2(oct);
    float drive = f.driveGain;
    if (drive < 0.f)
        drive = 0.f;
    else if (drive > 1.f)
        drive = 1.f;
    hz *= audioExp2(drive * 0.9f);
    float w = 3.14159265f * hz / sampleRate;
    if (w > 1.41371669f)
        w = 1.41371669f;
    const float gTan = audioTan(w);
    float resonance = f.resonance;
    if (resonance < 0.f)
        resonance = 0.f;
    else if (resonance > 1.f)
        resonance = 1.f;
    const float k = 1.7f / (1.f + 14.f * (resonance * resonance));
    const float a1 = 1.f / (1.f + gTan * (gTan + k));
    const float a2 = gTan * a1;
    const float a3 = gTan * a2;
    const float boost = (k + 0.15f) / (k + 0.35f);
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

    const float gain = id.velocity * kVoiceTrim * kCenter;
    v.gainL = gain;
    v.gainR = gain;
    --v.until;
}

// Values the sample loop reads on every frame. Built once for a settled block, so those loads stay out of the loop.
struct SampleCoeffs
{
    float pw = 0.5f;
    float attack = 0, decay = 0, sustain = 0;
    float mix1 = 0, mix2 = 0, mixSub = 0, mixNoise = 0;
    float pre = 1.15f, curve = 0.18f;
    float mLp = 1, mBp = 0, mHp = 0, mNotch = 0;
    int wave1 = 0, wave2 = 0;
};

SampleCoeffs coeffsFrom(const Frame& f)
{
    SampleCoeffs c;
    float pw = f.pw;
    if (pw < 0.05f)
        pw = 0.05f;
    else if (pw > 0.95f)
        pw = 0.95f;
    c.pw = pw;
    c.attack = f.attackStep;
    c.decay = f.decayStep;
    c.sustain = f.sustain;
    c.mix1 = f.mix1;
    c.mix2 = f.mix2;
    c.mixSub = f.mixSub;
    c.mixNoise = f.mixNoise;
    float drive = f.driveGain;
    if (drive < 0.f)
        drive = 0.f;
    else if (drive > 1.f)
        drive = 1.f;
    c.pre = 1.15f + drive * 2.4f;
    c.curve = 0.18f + drive * 0.55f;
    c.mLp = f.mLp;
    c.mBp = f.mBp;
    c.mHp = f.mHp;
    c.mNotch = f.mNotch;
    c.wave1 = f.wave1;
    c.wave2 = f.wave2;
    return c;
}

// Fields the sample updates, copied into locals for the samples between retunes. controlVoice is a call, so a
// loop that contains it has to reload the voice every sample. A run with no call can keep these in registers.
struct Hot
{
    uint32_t p1, p2, ps;
    float i1, i2, is, n1, n2, ns;
    float s1, s2;
    float a1, a2, a3, k, boost;
    float a1t, a2t, a3t, kt, bt;
    float amp, gL, gR, fall;
    uint32_t rng, stage;
};

KERF_INLINE void pullHot(Hot& h, const Voice& v)
{
    h.p1 = v.phase1;
    h.p2 = v.phase2;
    h.ps = v.phaseSub;
    h.i1 = v.inc1;
    h.i2 = v.inc2;
    h.is = v.incSub;
    h.n1 = v.inv1;
    h.n2 = v.inv2;
    h.ns = v.invSub;
    h.s1 = v.s1;
    h.s2 = v.s2;
    h.a1 = v.a1;
    h.a2 = v.a2;
    h.a3 = v.a3;
    h.k = v.k;
    h.boost = v.boost;
    h.a1t = v.a1t;
    h.a2t = v.a2t;
    h.a3t = v.a3t;
    h.kt = v.kt;
    h.bt = v.boostT;
    h.amp = v.amp;
    h.gL = v.gainL;
    h.gR = v.gainR;
    h.fall = v.fall;
    h.rng = v.rng;
    h.stage = v.stage;
}

KERF_INLINE void pushHot(const Hot& h, Voice& v)
{
    v.phase1 = h.p1;
    v.phase2 = h.p2;
    v.phaseSub = h.ps;
    v.inc1 = h.i1;
    v.inc2 = h.i2;
    v.incSub = h.is;
    v.inv1 = h.n1;
    v.inv2 = h.n2;
    v.invSub = h.ns;
    v.s1 = h.s1;
    v.s2 = h.s2;
    v.a1 = h.a1;
    v.a2 = h.a2;
    v.a3 = h.a3;
    v.k = h.k;
    v.boost = h.boost;
    v.a1t = h.a1t;
    v.a2t = h.a2t;
    v.a3t = h.a3t;
    v.kt = h.kt;
    v.boostT = h.bt;
    v.amp = h.amp;
    v.gainL = h.gL;
    v.gainR = h.gR;
    v.fall = h.fall;
    v.rng = h.rng;
    v.stage = h.stage;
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
KERF_INLINE float oscAt(uint32_t phase, uint32_t step, uint32_t pw, float inc, float inv)
{
    if constexpr (Wave == 2)
    {
        const float t = phaseUnit(phase);
        return ((4.f * __builtin_fabsf(t - 0.5f)) - 1.f) * kTriGain;
    }
    if constexpr (Wave == 1)
        return squarePhase(phase, step, pw, inc, inv, kSquareGain);
    const float t = phaseUnit(phase);
    return (((t + t) - 1.f) - blepPhase(phase, step, inc, inv)) * kSawGain;
}

template <int W1, int W2, bool Lowpass>
KERF_INLINE void emitSample(Hot& h, const SampleCoeffs& c, float& outL, float& outR)
{
    stepEnvelope(h.stage, h.amp, c.attack, c.decay, c.sustain, h.fall);

    const uint32_t s1 = phaseOf(h.i1);
    const uint32_t s2 = phaseOf(h.i2);
    const uint32_t ss = phaseOf(h.is);
    const uint32_t pw = phaseOf(c.pw);
    const float o1 = oscAt<W1>(h.p1, s1, pw, h.i1, h.n1);
    const float o2 = oscAt<W2>(h.p2, s2, pw, h.i2, h.n2);
    const float sub = squarePhase(h.ps, ss, 0x80000000u, h.is, h.ns, kSubGain);

    h.p1 += s1;
    h.p2 += s2;
    h.ps += ss;

    uint32_t rng = h.rng;
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    h.rng = rng;
    const float noise = ((static_cast<float>(rng >> 8) * (2.f / 16777216.f)) - 1.f) * kNoiseGain;

    float s = o1 * c.mix1;
    s += o2 * c.mix2;
    s += sub * c.mixSub;
    s += noise * c.mixNoise;
    const float driven = warm(s, c.pre, c.curve);

    h.a1 = (h.a1 * kCoeffKeep) + (h.a1t * kCoeffStep);
    h.a2 = (h.a2 * kCoeffKeep) + (h.a2t * kCoeffStep);
    h.a3 = (h.a3 * kCoeffKeep) + (h.a3t * kCoeffStep);
    h.k = (h.k * kCoeffKeep) + (h.kt * kCoeffStep);
    h.boost = (h.boost * kCoeffKeep) + (h.bt * kCoeffStep);
    float filtered;
    if constexpr (Lowpass)
        filtered = filterLow(driven, h.s1, h.s2, h.a1, h.a2, h.a3);
    else
        filtered = filterOut(driven, h.s1, h.s2, h.a1, h.a2, h.a3, h.k, c.mLp, c.mBp, c.mHp, c.mNotch);
    if (h.stage == kEnvOff)
    {
        h.s1 = 0.f;
        h.s2 = 0.f;
    }
    const float y = (filtered * h.amp) * h.boost;
    outL = y * h.gL;
    outR = y * h.gR;
}

// One envelope stage, so the loop does not carry the other stages' branches. A quiet sample's edge test is an
// integer compare. State is local for the run.
template <uint32_t Expect>
KERF_NOINLINE uint32_t squareRun(Hot& h, const SampleCoeffs& c, float* left, float* right, uint32_t index,
                                 uint32_t count, uint32_t& until, bool reportEnds, const VoiceId& id, EndEvent* ends,
                                 uint32_t* endCount)
{
    uint32_t p1 = h.p1, p2 = h.p2, ps = h.ps;
    const float i1 = h.i1, i2 = h.i2, is = h.is;
    const float n1 = h.n1, n2 = h.n2, ns = h.ns;
    float s1 = h.s1, s2 = h.s2;
    float a1 = h.a1, a2 = h.a2, a3 = h.a3, k = h.k, boost = h.boost;
    float amp = h.amp, gL = h.gL, gR = h.gR;
    uint32_t rng = h.rng, stage = h.stage;
    const uint32_t t1 = phaseOf(i1), t2 = phaseOf(i2), ts = phaseOf(is), pw = phaseOf(c.pw);
    const float atkKeep = 1.f - c.attack;
    const float decKeep = 1.f - c.decay;
    const float decMix = c.sustain * c.decay;
    const float relKeep = 1.f - h.fall;
    const float mix1 = c.mix1, mix2 = c.mix2, mixSub = c.mixSub, mixNoise = c.mixNoise;
    const float pre = c.pre, curve = c.curve;
    const float sustain = c.sustain;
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
            amp = (amp * decKeep) + decMix;
        else
        {
            amp = amp * relKeep;
            if (amp <= 1.0e-6f)
            {
                amp = 0.f;
                stage = kEnvOff;
            }
        }

        const float osc1 = squarePhase(p1, t1, pw, i1, n1, kSquareGain);
        const float osc2 = squarePhase(p2, t2, pw, i2, n2, kSquareGain);
        const float sub = squarePhase(ps, ts, 0x80000000u, is, ns, kSubGain);
        p1 += t1;
        p2 += t2;
        ps += ts;

        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        const float noise = ((static_cast<float>(rng >> 8) * (2.f / 16777216.f)) - 1.f) * kNoiseGain;

        float s = osc1 * mix1;
        s += osc2 * mix2;
        s += sub * mixSub;
        s += noise * mixNoise;
        const float driven = warm(s, pre, curve);

        a1 = (a1 * kCoeffKeep) + (h.a1t * kCoeffStep);
        a2 = (a2 * kCoeffKeep) + (h.a2t * kCoeffStep);
        a3 = (a3 * kCoeffKeep) + (h.a3t * kCoeffStep);
        k = (k * kCoeffKeep) + (h.kt * kCoeffStep);
        boost = (boost * kCoeffKeep) + (h.bt * kCoeffStep);
        const float filtered = filterLow(driven, s1, s2, a1, a2, a3);
        if (stage == kEnvOff)
        {
            s1 = 0.f;
            s2 = 0.f;
        }
        const float y = (filtered * amp) * boost;
        left[index] += y * gL;
        right[index] += y * gR;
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
        ++index;
    }
    h.p1 = p1;
    h.p2 = p2;
    h.ps = ps;
    h.s1 = s1;
    h.s2 = s2;
    h.a1 = a1;
    h.a2 = a2;
    h.a3 = a3;
    h.k = k;
    h.boost = boost;
    h.amp = amp;
    h.rng = rng;
    h.stage = stage;
    return n;
}

KERF_NOINLINE uint32_t squareChunk(Hot& h, const SampleCoeffs& c, float* left, float* right, uint32_t index,
                                   uint32_t count, uint32_t& until, bool reportEnds, const VoiceId& id, EndEvent* ends,
                                   uint32_t* endCount)
{
    uint32_t n = 0;
    while (n < count && h.stage != kEnvOff)
    {
        uint32_t got = 0;
        if (h.stage == kEnvAttack)
            got = squareRun<kEnvAttack>(h, c, left, right, index, count - n, until, reportEnds, id, ends, endCount);
        else if (h.stage == kEnvDecay)
            got = squareRun<kEnvDecay>(h, c, left, right, index, count - n, until, reportEnds, id, ends, endCount);
        else if (h.stage == kEnvSustain)
            got = squareRun<kEnvSustain>(h, c, left, right, index, count - n, until, reportEnds, id, ends, endCount);
        else
            got = squareRun<kEnvRelease>(h, c, left, right, index, count - n, until, reportEnds, id, ends, endCount);
        if (got == 0)
            break;
        n += got;
        index += got;
    }
    return n;
}

template <int W1, int W2, bool Lowpass>
void renderTuned(Voice& voice, const VoiceId& id, bool reportEnds, const Frame& frame, const SampleCoeffs& coeff,
                 uint32_t nframes, float sampleRate, float* left, float* right, EndEvent* ends, uint32_t* endCount)
{
    Hot h;
    pullHot(h, voice);
    uint32_t until = voice.until;
    uint32_t i = 0;
    while (i < nframes && h.stage != kEnvOff)
    {
        if (until == 0 || until == kSnap)
        {
            pushHot(h, voice);
            voice.until = until;
            controlVoice(voice, id, frame, sampleRate);
            pullHot(h, voice);
            until = voice.until;
            const uint32_t before = h.stage;
            float l = 0.f, r = 0.f;
            emitSample<W1, W2, Lowpass>(h, coeff, l, r);
            left[i] += l;
            right[i] += r;
            if (reportEnds && ends && endCount && before != kEnvOff && h.stage == kEnvOff)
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
            continue;
        }
        // The samples until the next retune. The square low-pass run is its own function, so this loop is not
        // mixed with the retune call and the voice can stay in registers.
        uint32_t remain = until;
        if (remain > nframes - i)
            remain = nframes - i;
        if constexpr (W1 == 1 && W2 == 1 && Lowpass)
        {
            const uint32_t done =
                squareChunk(h, coeff, left, right, i, remain, until, reportEnds, id, ends, endCount);
            i += done;
        }
        else
        {
            for (uint32_t n = 0; n < remain && h.stage != kEnvOff; ++n)
            {
                --until;
                const uint32_t before = h.stage;
                float l = 0.f, r = 0.f;
                emitSample<W1, W2, Lowpass>(h, coeff, l, r);
                left[i] += l;
                right[i] += r;
                if (reportEnds && ends && endCount && before != kEnvOff && h.stage == kEnvOff)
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
    pushHot(h, voice);
    voice.until = until;
}

KERF_INLINE void sampleVoice(Voice& v, const SampleCoeffs& c, float& outL, float& outR)
{
    stepEnvelope(v.stage, v.amp, c.attack, c.decay, c.sustain, v.fall);

    const uint32_t s1 = phaseOf(v.inc1);
    const uint32_t s2 = phaseOf(v.inc2);
    const uint32_t ss = phaseOf(v.incSub);
    const uint32_t pw = phaseOf(c.pw);
    const float o1 = oscillator(c.wave1, v.phase1, s1, pw, v.inc1, v.inv1);
    const float o2 = oscillator(c.wave2, v.phase2, s2, pw, v.inc2, v.inv2);
    const float sub = squarePhase(v.phaseSub, ss, 0x80000000u, v.incSub, v.invSub, kSubGain);

    v.phase1 += s1;
    v.phase2 += s2;
    v.phaseSub += ss;

    uint32_t rng = v.rng;
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    v.rng = rng;
    const float noise = ((static_cast<float>(rng >> 8) * (2.f / 16777216.f)) - 1.f) * kNoiseGain;

    float s = o1 * c.mix1;
    s += o2 * c.mix2;
    s += sub * c.mixSub;
    s += noise * c.mixNoise;
    const float driven = warm(s, c.pre, c.curve);

    v.a1 = (v.a1 * kCoeffKeep) + (v.a1t * kCoeffStep);
    v.a2 = (v.a2 * kCoeffKeep) + (v.a2t * kCoeffStep);
    v.a3 = (v.a3 * kCoeffKeep) + (v.a3t * kCoeffStep);
    v.k = (v.k * kCoeffKeep) + (v.kt * kCoeffStep);
    v.boost = (v.boost * kCoeffKeep) + (v.boostT * kCoeffStep);
    const float filtered = filterOut(driven, v.s1, v.s2, v.a1, v.a2, v.a3, v.k, c.mLp, c.mBp, c.mHp, c.mNotch);
    if (v.stage == kEnvOff)
    {
        v.s1 = 0.f;
        v.s2 = 0.f;
    }
    const float y = (filtered * v.amp) * v.boost;
    outL = y * v.gainL;
    outR = y * v.gainR;
}

} // namespace

template <bool kUniform>
void renderBlock(Voice& voice, const VoiceId& id, bool reportEnds, const Frame* frames, uint32_t nframes,
                 float sampleRate, float* left, float* right, EndEvent* ends, uint32_t* endCount)
{
    const SampleCoeffs held = coeffsFrom(frames[0]);
    if constexpr (kUniform)
    {
        const bool lp = held.mLp == 1.f && held.mBp == 0.f && held.mHp == 0.f && held.mNotch == 0.f;
        const int w1 = held.wave1;
        const int w2 = held.wave2;
        if (w1 == 1 && w2 == 1 && lp)
        {
            renderTuned<1, 1, true>(voice, id, reportEnds, frames[0], held, nframes, sampleRate, left, right, ends,
                                    endCount);
            return;
        }
        if (w1 >= 0 && w1 <= 2 && w2 >= 0 && w2 <= 2)
        {
#define KERF_TUNE(A, B)                                                                                      \
    if (w1 == (A) && w2 == (B))                                                                              \
    {                                                                                                        \
        if (lp)                                                                                              \
            renderTuned<(A), (B), true>(voice, id, reportEnds, frames[0], held, nframes, sampleRate, left,   \
                                        right, ends, endCount);                                              \
        else                                                                                                 \
            renderTuned<(A), (B), false>(voice, id, reportEnds, frames[0], held, nframes, sampleRate, left,  \
                                         right, ends, endCount);                                             \
        return;                                                                                              \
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
        }
    }
    for (uint32_t frame = 0; frame < nframes; ++frame)
    {
        if (voice.stage == kEnvOff)
            continue;
        const uint32_t before = voice.stage;
        // The retune is a separate call so its Taylor series stays out of the sample loop's instruction lines.
        if (voice.until == kSnap || voice.until == 0)
        {
            if constexpr (kUniform)
                controlVoice(voice, id, frames[0], sampleRate);
            else
                controlVoice(voice, id, frames[frame], sampleRate);
        }
        else
            --voice.until;
        float l = 0.f, r = 0.f;
        if constexpr (kUniform)
            sampleVoice(voice, held, l, r);
        else
            sampleVoice(voice, coeffsFrom(frames[frame]), l, r);
        left[frame] += l;
        right[frame] += r;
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

void renderVoice(Kernel kernel, Voice& voice, const VoiceId& id, bool reportEnds, const Frame* frames, uint32_t nframes,
                 float sampleRate, float* left, float* right, EndEvent* ends, uint32_t* endCount, uint32_t frameStride)
{
    (void)kernel;
    if (nframes == 0)
        return;
    if (frameStride == 0)
        renderBlock<true>(voice, id, reportEnds, frames, nframes, sampleRate, left, right, ends, endCount);
    else
        renderBlock<false>(voice, id, reportEnds, frames, nframes, sampleRate, left, right, ends, endCount);
}

} // namespace kerf
