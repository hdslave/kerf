// SPDX-License-Identifier: MIT
#include "wave_core.h"
#include "wave_run.h"

namespace kerf
{
namespace
{
// sampleVoice with the two warps. With both Off it gives the same bits: x * 1 is exact.
KERF_INLINE void sampleVoiceWarped(Voice& v, const SampleCoeffs& c, WarpVoice& warp, float& outL)
{
    stepEnvelope(v.stage, v.amp, c.attack, c.decay, c.sustain, v.fall);

    const uint32_t s1 = v.step1;
    const uint32_t s2 = v.step2;
    const uint32_t ss = v.stepSub;
    const uint32_t pw = c.pwPhase;
    const float u1 = warpedOsc(warp.osc[0], c.wave1, v.phase1, s1, pw, warp.osc[1].last);
    const float u2 = warpedOsc(warp.osc[1], c.wave2, v.phase2, s2, pw, u1);
    warp.osc[0].last = u1;
    warp.osc[1].last = u2;
    const float o1 = u1 * c.gain1;
    const float o2 = u2 * c.gain2;
    const float sub = subSample(warp, v.phaseSub, ss, c.gainSub);

    v.phase1 += s1;
    v.phase2 += s2;
    v.phaseSub += ss;

    const uint32_t rng = stepRng(v.rng);
    v.rng = rng;
    const float nTerm = coloured(warp, static_cast<float>(rng >> 8) * (2.f / 16777216.f)) * c.noiseDrive;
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

// A run is the samples from one control tick to the next. Each oscillator renders the whole run in a loop made for its
// mode and wave, with the same arithmetic as warpedOsc, before the voice loop mixes them.
template <int Wave>
KERF_INLINE float naiveAt(uint32_t phase, uint32_t pw)
{
    if constexpr (Wave == 1)
        return phase < pw ? 1.f : -1.f;
    const float t = phaseUnit(phase);
    if constexpr (Wave == 2)
        return (4.f * __builtin_fabsf(t - 0.5f)) - 1.f;
    return (t + t) - 1.f;
}

#if ! KERF_WAVE_RUNS
// Squares read the pulse width; while it ramps, the Moving instances take each sample's from pws.
using WarpKernel = void (*)(WarpOsc&, uint32_t, uint32_t, uint32_t, const float*, float*, uint32_t, const uint32_t*);

template <int Wave, bool Moving = false>
KERF_NOINLINE void runOff(WarpOsc&, uint32_t phase, uint32_t step, uint32_t pw, const float*, float* out, uint32_t n,
                         const uint32_t* pws)
{
    for (uint32_t j = 0; j < n; ++j, phase += step)
    {
        if constexpr (Moving)
            pw = pws[j];
        out[j] = oscAt<Wave>(phase, step, pw, 1.f);
    }
}

template <int Wave, bool Window, bool Moving = false>
KERF_NOINLINE void runSync(WarpOsc& w, uint32_t phase, uint32_t step, uint32_t pw, const float*, float* out, uint32_t n,
                          const uint32_t* pws)
{
    const uint32_t ratio = w.ratioQ16;
    const uint32_t copyStep = static_cast<uint32_t>((static_cast<uint64_t>(step) * ratio) >> 16);
    const float halfJump = 0.5f * w.jump;
    for (uint32_t j = 0; j < n; ++j, phase += step)
    {
        if constexpr (Moving)
            pw = pws[j];
        const uint32_t copy = static_cast<uint32_t>((static_cast<uint64_t>(phase) * ratio) >> 16);
        if constexpr (Window)
        {
            const float t = phaseUnit(phase);
            const float u = t * (1.f - t);
            out[j] = oscAt<Wave>(copy, copyStep, pw, 1.f) * ((16.f * u) * u);
        }
        else if (__builtin_expect(nearWrap(phase, step), 0))
            out[j] = naiveAt<Wave>(copy, pw) + halfJump * blepPhase(phase, step);
        else
            out[j] = oscAt<Wave>(copy, copyStep, pw, 1.f);
    }
}

template <int Wave, bool Moving = false>
KERF_NOINLINE void runBend(WarpOsc& w, uint32_t phase, uint32_t step, uint32_t pw, const float*, float* out, uint32_t n,
                          const uint32_t* pws)
{
    const float k = w.k;
    const float rest = 1.f - k;
    const float cycles = phaseUnit(step);
    for (uint32_t j = 0; j < n; ++j, phase += step)
    {
        if constexpr (Moving)
            pw = pws[j];
        const float t = phaseUnit(phase);
        const float q = 1.f / (k + t * rest);
        const float slope = (k * q) * q;
        out[j] = oscAt<Wave>(unitPhase(t * q), warpStep(cycles * slope), pw, 1.f);
    }
}

template <int Wave, bool Moving = false>
KERF_NOINLINE void runAsym(WarpOsc& w, uint32_t phase, uint32_t step, uint32_t pw, const float*, float* out, uint32_t n,
                          const uint32_t* pws)
{
    const float split = w.split, slopeA = w.slopeA, slopeB = w.slopeB;
    const uint32_t stepA = w.stepA, stepB = w.stepB;
    for (uint32_t j = 0; j < n; ++j, phase += step)
    {
        if constexpr (Moving)
            pw = pws[j];
        const float t = phaseUnit(phase);
        if (t < split)
            out[j] = oscAt<Wave>(unitPhase(t * slopeA), stepA, pw, 1.f);
        else
            out[j] = oscAt<Wave>(unitPhase(0.5f + (t - split) * slopeB), stepB, pw, 1.f);
    }
}

template <int Wave, bool Moving = false>
KERF_NOINLINE void runSqueeze(WarpOsc& w, uint32_t phase, uint32_t step, uint32_t pw, const float*, float* out,
                              uint32_t n, const uint32_t* pws)
{
    const uint32_t edge = w.edge, stepA = w.stepA;
    const float scale = w.scale;
    const float halfJump = 0.5f * w.jump;
    const float halfStart = 0.5f * w.startJump;
    for (uint32_t j = 0; j < n; ++j, phase += step)
    {
        if constexpr (Moving)
            pw = pws[j];
        float y = 0.f;
        if (phase < edge)
        {
            const uint32_t inner = unitPhase(phaseUnit(phase) * scale);
            y = naiveAt<Wave>(inner, pw);
            if constexpr (Wave == 1)
                y -= blepPhase(inner - pw, stepA);
            else if constexpr (Wave == 2)
                y += blampPhase(inner + 0x80000000u, stepA);
        }
        out[j] = (y + halfJump * blepPhase(phase - edge, step)) + halfStart * blepPhase(phase, step);
    }
}

template <int Wave, bool Moving = false>
KERF_NOINLINE void runFm(WarpOsc& w, uint32_t phase, uint32_t step, uint32_t pw, const float* other, float* out,
                         uint32_t n, const uint32_t* pws)
{
    const float depth = w.depth * 268435456.f;
    uint32_t last = w.lastPhase;
    for (uint32_t j = 0; j < n; ++j, phase += step)
    {
        if constexpr (Moving)
            pw = pws[j];
        const int32_t offset = static_cast<int32_t>(other[j] * depth);
        const uint32_t warped = phase + (static_cast<uint32_t>(offset) << 4);
        const int32_t moved = static_cast<int32_t>(warped - last);
        last = warped;
        out[j] = oscAt<Wave>(warped, warpStep(static_cast<float>(moved) * (1.f / 4294967296.f)), pw, 1.f);
    }
    w.lastPhase = last;
}

template <int Wave, bool Moving = false>
KERF_NOINLINE void runQuantize(WarpOsc& w, uint32_t phase, uint32_t step, uint32_t pw, const float*, float* out,
                               uint32_t n, const uint32_t* pws)
{
    const float levels = w.levels, invLevels = w.invLevels;
    for (uint32_t j = 0; j < n; ++j, phase += step)
    {
        if constexpr (Moving)
            pw = pws[j];
        const float y = oscAt<Wave>(phase, step, pw, 1.f);
        out[j] = static_cast<float>(static_cast<int>(y * levels + 1024.5f) - 1024) * invLevels;
    }
}

#endif

// Both oscillators on FM, each modulating the other: Osc 1 reads Osc 2's previous sample (b2[j], with b2[0] its last
// sample before the run) and Osc 2 reads Osc 1's sample. One loop steps both, as runFm does each.
using FmPairKernel = void (*)(WarpOsc&, WarpOsc&, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, float*, float*,
                              uint32_t, const uint32_t*);

template <int W1, int W2, bool Moving = false>
KERF_NOINLINE void runFmPair(WarpOsc& w1, WarpOsc& w2, uint32_t phase1, uint32_t step1, uint32_t phase2, uint32_t step2,
                             uint32_t pw, float* b1, float* b2, uint32_t n, const uint32_t* pws)
{
    const float depth1 = w1.depth * 268435456.f, depth2 = w2.depth * 268435456.f;
    uint32_t last1 = w1.lastPhase, last2 = w2.lastPhase;
    for (uint32_t j = 0; j < n; ++j, phase1 += step1, phase2 += step2)
    {
        if constexpr (Moving)
            pw = pws[j];
        const int32_t offset1 = static_cast<int32_t>(b2[j] * depth1);
        const uint32_t warped1 = phase1 + (static_cast<uint32_t>(offset1) << 4);
        const int32_t moved1 = static_cast<int32_t>(warped1 - last1);
        last1 = warped1;
        const float u1 = oscAt<W1>(warped1, warpStep(static_cast<float>(moved1) * (1.f / 4294967296.f)), pw, 1.f);
        b1[j] = u1;
        const int32_t offset2 = static_cast<int32_t>(u1 * depth2);
        const uint32_t warped2 = phase2 + (static_cast<uint32_t>(offset2) << 4);
        const int32_t moved2 = static_cast<int32_t>(warped2 - last2);
        last2 = warped2;
        b2[j + 1] = oscAt<W2>(warped2, warpStep(static_cast<float>(moved2) * (1.f / 4294967296.f)), pw, 1.f);
    }
    w1.lastPhase = last1;
    w2.lastPhase = last2;
}

constexpr FmPairKernel kFmPairKernels[3][3] = {
    {runFmPair<0, 0>, runFmPair<0, 1>, runFmPair<0, 2>},
    {runFmPair<1, 0>, runFmPair<1, 1>, runFmPair<1, 2>},
    {runFmPair<2, 0>, runFmPair<2, 1>, runFmPair<2, 2>},
};
constexpr FmPairKernel kFmPairPwKernels[3][3] = {
    {runFmPair<0, 0>, runFmPair<0, 1, true>, runFmPair<0, 2>},
    {runFmPair<1, 0, true>, runFmPair<1, 1, true>, runFmPair<1, 2, true>},
    {runFmPair<2, 0>, runFmPair<2, 1, true>, runFmPair<2, 2>},
};

KERF_INLINE int waveIndex(int wave)
{
    return wave == 1 ? 1 : (wave == 2 ? 2 : 0);
}

#if ! KERF_WAVE_RUNS
#define KERF_WARP_KERNELS(K) {K<0>, K<1>, K<2>}
constexpr WarpKernel kWarpKernels[kWarpModes][3] = {
    KERF_WARP_KERNELS(runOff),
    {runSync<0, false>, runSync<1, false>, runSync<2, false>},
    {runSync<0, true>, runSync<1, true>, runSync<2, true>},
    KERF_WARP_KERNELS(runBend),
    KERF_WARP_KERNELS(runBend),
    KERF_WARP_KERNELS(runAsym),
    KERF_WARP_KERNELS(runAsym),
    KERF_WARP_KERNELS(runSqueeze),
    KERF_WARP_KERNELS(runFm),
    KERF_WARP_KERNELS(runQuantize),
};
#undef KERF_WARP_KERNELS
constexpr WarpKernel kSquarePwKernels[kWarpModes] = {
    runOff<1, true>,  runSync<1, false, true>, runSync<1, true, true>, runBend<1, true>,     runBend<1, true>,
    runAsym<1, true>, runAsym<1, true>,        runSqueeze<1, true>,    runFm<1, true>,       runQuantize<1, true>,
};

// One shared kernel for morphing. Adding the four basis waves to every mode and
// to both dimensions of the FM pair table would duplicate the hot code.
template <bool Moving>
KERF_NOINLINE void runShape(WarpOsc& w, uint32_t phase, uint32_t step, uint32_t pw, const float* other, float* out,
                            uint32_t n, const uint32_t* pws)
{
    if (w.mode == kWarpOff)
    {
        if (w.morph == 1.f && w.shape == 0.f)
        {
            for (uint32_t j = 0; j < n; ++j, phase += step)
                out[j] = w.sine * sinePhase(phase);
            return;
        }
        for (uint32_t j = 0; j < n; ++j, phase += step)
            out[j] = shaped<Normal>(w, phase, step, Moving ? pws[j] : pw);
        return;
    }
    for (uint32_t j = 0; j < n; ++j, phase += step)
        out[j] = warpedOsc(w, kMorphWave, phase, step, Moving ? pws[j] : pw, other ? other[j] : 0.f);
}
#endif

KERF_NOINLINE void runShapePair(WarpOsc& w1, WarpOsc& w2, uint32_t phase1, uint32_t step1, uint32_t phase2,
                                uint32_t step2, uint32_t pw, float* b1, float* b2, uint32_t n, const uint32_t* pws,
                                int wave1, int wave2)
{
    for (uint32_t j = 0; j < n; ++j, phase1 += step1, phase2 += step2)
    {
        const uint32_t width = pws ? pws[j] : pw;
        b1[j] = warpedOsc(w1, wave1, phase1, step1, width, b2[j]);
        b2[j + 1] = warpedOsc(w2, wave2, phase2, step2, width, b1[j]);
    }
}

#if ! KERF_WAVE_RUNS
KERF_INLINE WarpKernel warpKernel(const WarpOsc& w, int wave, bool pwMoves)
{
    const uint32_t mode = w.mode < kWarpModes ? w.mode : kWarpOff;
    if (wave == kMorphWave)
        return pwMoves ? runShape<true> : runShape<false>;
    if (pwMoves && wave == 1)
        return kSquarePwKernels[mode];
    return kWarpKernels[mode][waveIndex(wave)];
}

KERF_INLINE void waveRun(WarpOsc& w, int wave, uint32_t phase, uint32_t step, uint32_t pw, const float* other, float* out,
                         uint32_t n, const uint32_t* pws)
{
    warpKernel(w, wave, pws != nullptr)(w, phase, step, pw, other, out, n, pws);
}
#endif

// One sample's step of every ramp that is still moving, as renderSources does it.
KERF_INLINE void stepSources(Frame& f, Sources& sources)
{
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
}

// sampleVoiceWarped's voice for a run, with the oscillators already rendered (unscaled) into u1 and u2. The voice
// cannot end inside a run, so the end-of-note reset is not needed here. Moving: from sample `first` on, each sample
// steps the ramps and takes its mix coefficients first, as the sample loop does; a moving pulse width reached the
// squares through warpRun's copy of its ramp.
template <bool Moving, bool Extra>
KERF_NOINLINE void voiceRun(Voice& v, const SampleCoeffs& c, const float* u1, const float* u2, float* out, uint32_t n,
                            Frame* __restrict f, Sources* __restrict sources, uint32_t first, WarpVoice& warp)
{
    uint32_t stage = v.stage;
    float amp = v.amp;
    const float fall = v.fall;
    uint32_t phaseSub = v.phaseSub;
    const uint32_t ss = v.stepSub;
    uint32_t rng = v.rng;
    float s1 = v.s1, s2 = v.s2;
    float boost = v.boost;
    const float boostT = v.boostT, gain = v.gain;
    const float attack = c.attack, decay = c.decay, sustain = c.sustain;
    float g1 = c.gain1, g2 = c.gain2, gSub = c.gainSub, biasPre = c.biasPre, noiseDrive = c.noiseDrive;
    float curve = c.curve, limit = c.limit;
    const float mLp = c.mLp, mBp = c.mBp, mHp = c.mHp, mNotch = c.mNotch;
#if defined(__ARM_NEON)
    float32x4_t coef = vld1q_f32(&v.a1);
    const float32x4_t target = vld1q_f32(&v.a1t);
#else
    float a1 = v.a1, a2 = v.a2, a3 = v.a3, k = v.k;
    const float a1t = v.a1t, a2t = v.a2t, a3t = v.a3t, kt = v.kt;
#endif
    for (uint32_t j = 0; j < n; ++j)
    {
        if constexpr (Moving)
        {
            if (j >= first)
            {
                // Ramps reach only these seven of mixFrom's fields and the pulse width: the envelope steps, filter
                // mix and waves come from frame fields no ramp writes. The local lets the compiler drop the rest.
                stepSources(*f, *sources);
                SampleCoeffs m;
                if constexpr (Extra)
                    featureMix(m, *f, warp);
                else
                    mixFrom(m, *f);
                g1 = m.gain1;
                g2 = m.gain2;
                gSub = m.gainSub;
                biasPre = m.biasPre;
                noiseDrive = m.noiseDrive;
                curve = m.curve;
                limit = m.limit;
            }
        }
        stepEnvelope(stage, amp, attack, decay, sustain, fall);
        const float o1 = u1[j] * g1;
        const float o2 = u2[j] * g2;
        const float sub = Extra ? subSample(warp, phaseSub, ss, gSub) : squarePhase(phaseSub, ss, 0x80000000u, gSub);
        phaseSub += ss;
        rng = stepRng(rng);
        const float white = static_cast<float>(rng >> 8) * (2.f / 16777216.f);
        const float nTerm = (Extra ? coloured(warp, white) : white) * noiseDrive;
        const float x = ((o1 + o2) + (sub + biasPre)) + nTerm;
        const float driven = warmDriven(x, curve, limit);
#if defined(__ARM_NEON)
        coef = glideQ(coef, target);
        const float a1 = vgetq_lane_f32(coef, 0), a2 = vgetq_lane_f32(coef, 1);
        const float a3 = vgetq_lane_f32(coef, 2), k = vgetq_lane_f32(coef, 3);
#else
        a1 = (a1 * kCoeffKeep) + (a1t * kCoeffStep);
        a2 = (a2 * kCoeffKeep) + (a2t * kCoeffStep);
        a3 = (a3 * kCoeffKeep) + (a3t * kCoeffStep);
        k = (k * kCoeffKeep) + (kt * kCoeffStep);
#endif
        glideBoost(boost, boostT);
        const float filtered = mLp == 1.f ? filterLow(driven, s1, s2, a1, a2, a3)
                                          : filterOut(driven, s1, s2, a1, a2, a3, k, mLp, mBp, mHp, mNotch);
        const float y = filtered * amp;
        out[j] = 0.f + (y * (boost * gain));
    }
    v.stage = stage;
    v.amp = amp;
    v.phaseSub = phaseSub;
    v.rng = rng;
    v.s1 = s1;
    v.s2 = s2;
    v.boost = boost;
#if defined(__ARM_NEON)
    vst1q_f32(&v.a1, coef);
#else
    v.a1 = a1;
    v.a2 = a2;
    v.a3 = a3;
    v.k = k;
#endif
}

// One run of n <= kControlFrames samples. Osc 2 FM reads Osc 1's sample, so Osc 1 renders first; Osc 1 FM reads
// Osc 2's previous sample, so then Osc 2 renders first, one place along, after its last sample of the previous run.
// With both on FM the two kernels take turns, one sample each.
template <bool Moving>
KERF_INLINE void warpRun(Voice& v, SampleCoeffs& c, WarpVoice& warp, float* out, uint32_t n, Frame& f, Sources& sources,
                         uint32_t first)
{
    alignas(8) float b1[kControlFrames];
    alignas(8) float b2[kControlFrames + 1];
    WarpOsc& w1 = warp.osc[0];
    WarpOsc& w2 = warp.osc[1];
    const uint32_t s1 = v.step1, s2 = v.step2, pw = c.pwPhase;
    const float* u2;
    // A square under a moving pulse width takes each sample's from a copy of the ramp, as mixFrom will.
    alignas(8) uint32_t pws[kControlFrames];
    const bool pwMoves = Moving && ! sources.pulse.settled() && (c.wave1 == 1 || c.wave2 == 1 ||
                                                     c.wave1 == kMorphWave || c.wave2 == kMorphWave);
    if (pwMoves)
    {
        auto pulse = sources.pulse;
        for (uint32_t j = 0; j < n; ++j)
            pws[j] = j >= first ? pulsePhase(pulse.next()) : pw;
    }
    if (__builtin_expect(w1.mode == kWarpFm && w2.mode == kWarpFm, 0))
    {
        b2[0] = w2.last;
        if (c.wave1 == kMorphWave || c.wave2 == kMorphWave)
        {
            runShapePair(w1, w2, v.phase1, s1, v.phase2, s2, pw, b1, b2, n, pwMoves ? pws : nullptr,
                         c.wave1, c.wave2);
        }
        else
        {
            const auto pair = (pwMoves ? kFmPairPwKernels : kFmPairKernels)[waveIndex(c.wave1)][waveIndex(c.wave2)];
            pair(w1, w2, v.phase1, s1, v.phase2, s2, pw, b1, b2, n, pwMoves ? pws : nullptr);
        }
        u2 = b2 + 1;
    }
    else
    {
        const uint32_t* const moving = pwMoves ? pws : nullptr;
        if (w1.mode != kWarpFm)
        {
            waveRun(w1, c.wave1, v.phase1, s1, pw, nullptr, b1, n, moving);
            waveRun(w2, c.wave2, v.phase2, s2, pw, b1, b2, n, moving);
            u2 = b2;
        }
        else
        {
            b2[0] = w2.last;
            waveRun(w2, c.wave2, v.phase2, s2, pw, nullptr, b2 + 1, n, moving);
            waveRun(w1, c.wave1, v.phase1, s1, pw, b2, b1, n, moving);
            u2 = b2 + 1;
        }
    }
    w1.last = b1[n - 1];
    w2.last = u2[n - 1];
    v.phase1 += s1 * n;
    v.phase2 += s2 * n;
    if (warp.extraSources() || c.wave1 == kMorphWave || c.wave2 == kMorphWave)
        voiceRun<Moving, true>(v, c, b1, u2, out, n, &f, &sources, first, warp);
    else
        voiceRun<Moving, false>(v, c, b1, u2, out, n, &f, &sources, first, warp);
}
} // namespace

// Adds a layer to both sides, or starts them with it. Without `wide` both sides are the same, and only the left is made.
template <bool first>
KERF_INLINE void addStackLayer(const float* in, float left, float right, bool wide, float* l, float* r, uint32_t n)
{
#if KERF_WAVE_RUNS
    const float32x4_t toLeft = vdupq_n_f32(left), toRight = vdupq_n_f32(right);
    const auto add = [](float* y, float32x4_t x, float32x4_t weight) {
        vst1q_f32(y, first ? vmulq_f32(x, weight) : mla4(vld1q_f32(y), x, weight));
    };
    const float* const end = in + n;
    if (wide)
        for (; in < end; in += 4, l += 4, r += 4)
        {
            const float32x4_t x = vld1q_f32(in);
            add(l, x, toLeft);
            add(r, x, toRight);
        }
    else
        for (; in < end; in += 4, l += 4)
            add(l, vld1q_f32(in), toLeft);
#else
    for (uint32_t j = 0; j < n; ++j)
    {
        l[j] = first ? in[j] * left : l[j] + in[j] * left;
        if (wide)
            r[j] = first ? in[j] * right : r[j] + in[j] * right;
    }
#endif
}

// The oscillator of a stereo layer, for at most kControlFrames samples. The buffers hold that many.
void renderLayer(WarpOsc& w, uint32_t phase, uint32_t step, uint32_t pw, const float* mod, float* out,
                 uint32_t count, const uint32_t* widths)
{
    waveRun(w, w.wave, phase, step, pw, mod, out, count, widths);
}

#if KERF_WAVE_RUNS
// Fused plain wave generation + accumulation for an unwarped non-morph layer with no edge inside the run.
template <int Wave>
KERF_INLINE void addPlainLayer(uint32_t phase, uint32_t step, uint32_t pw, float left, float right, bool wide,
                               float* l, float* r, uint32_t n)
{
    const uint32x4_t next = vdupq_n_u32(4 * step);
    const uint32x4_t pw4 = vdupq_n_u32(pw);
    const float32x4_t toLeft = vdupq_n_f32(left), toRight = vdupq_n_f32(right);
    uint32x4_t cycle = ramp4(phase, step);
    for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
    {
        float32x4_t x;
        if constexpr (Wave == 1)
            x = square4(cycle, pw4);
        else if constexpr (Wave == 2)
            x = triangle4(phaseUnit4(cycle));
        else
            x = saw4(phaseUnit4(cycle));
        vst1q_f32(l + j, mla4(vld1q_f32(l + j), x, toLeft));
        if (wide)
            vst1q_f32(r + j, mla4(vld1q_f32(r + j), x, toRight));
    }
}
#endif

void renderStack(const StackView& s, const float* center, const float* other, bool wide, float* outL, float* outR,
                 uint32_t n, uint32_t pw, const uint32_t* widths)
{
    WarpOsc* const waves = s.waves;
    uint32_t* const phases = s.phases;
    const uint32_t* const steps = s.steps;
    const float* const leftG = s.left;
    const float* const rightG = s.right;
    const int count = s.count;
    alignas(8) float extra[kControlFrames];
    addStackLayer<true>(center, leftG[0], rightG[0], wide, outL, outR, n);
    const int mode = waves[0].mode;
    if (mode == kWarpOff)
    {
#if KERF_WAVE_RUNS
        const int wave = waves[0].wave;
        if (wave == 0)
        {
            for (int i = 1; i < count; ++i)
            {
                const uint32_t phase = phases[i], step = steps[i];
                if (!crosses(phase, step, 0, n))
                    addPlainLayer<0>(phase, step, pw, leftG[i], rightG[i], wide, outL, outR, n);
                else
                {
                    steadyWave(waves[0], 0, phase, step, pw, extra, n, widths);
                    addStackLayer<false>(extra, leftG[i], rightG[i], wide, outL, outR, n);
                }
            }
        }
        else if (wave == 2)
        {
            for (int i = 1; i < count; ++i)
            {
                const uint32_t phase = phases[i], step = steps[i];
                if (!crosses(phase, step, 0, n) && !crosses(phase, step, 0x80000000u, n))
                    addPlainLayer<2>(phase, step, pw, leftG[i], rightG[i], wide, outL, outR, n);
                else
                {
                    steadyWave(waves[0], 2, phase, step, pw, extra, n, widths);
                    addStackLayer<false>(extra, leftG[i], rightG[i], wide, outL, outR, n);
                }
            }
        }
        else if (wave == 1 && !widths)
        {
            for (int i = 1; i < count; ++i)
            {
                const uint32_t phase = phases[i], step = steps[i];
                if (!crosses(phase, step, 0, n) && !crosses(phase, step, pw, n))
                    addPlainLayer<1>(phase, step, pw, leftG[i], rightG[i], wide, outL, outR, n);
                else
                {
                    steadyWave(waves[0], 1, phase, step, pw, extra, n, nullptr);
                    addStackLayer<false>(extra, leftG[i], rightG[i], wide, outL, outR, n);
                }
            }
        }
        else if (wave == kMorphWave)
        {
            const int edges = edgesOf(waves[0], kMorphWave);
            const Width pwInfo{pw, widths};
            alignas(8) uint32_t at[kControlFrames];
            for (int i = 1; i < count; ++i)
            {
                const uint32_t phase = phases[i], step = steps[i];
                const bool hasEdge = ((edges & edgeStart) && crosses(phase, step, 0, n)) ||
                                     ((edges & edgeHalf) && crosses(phase, step, 0x80000000u, n)) ||
                                     ((edges & edgeWidth) && (widths || crosses(phase, step, pw, n)));
                if (!hasEdge)
                {
                    const uint32x4_t next = vdupq_n_u32(4 * step);
                    uint32x4_t cycle = ramp4(phase, step);
                    for (uint32_t j = 0; j < n; j += 4, cycle = vaddq_u32(cycle, next))
                        vst1q_u32(at + j, cycle);
                    plainMorph(waves[0], at, pwInfo, extra, n);
                }
                else
                    steadyWave(waves[0], kMorphWave, phase, step, pw, extra, n, widths);
                addStackLayer<false>(extra, leftG[i], rightG[i], wide, outL, outR, n);
            }
        }
        else
        {
            for (int i = 1; i < count; ++i)
            {
                steadyWave(waves[0], wave, phases[i], steps[i], pw, extra, n, widths);
                addStackLayer<false>(extra, leftG[i], rightG[i], wide, outL, outR, n);
            }
        }
#else
        for (int i = 1; i < count; ++i)
        {
            waveRun(waves[0], waves[0].wave, phases[i], steps[i], pw, other, extra, n, widths);
            addStackLayer<false>(extra, leftG[i], rightG[i], wide, outL, outR, n);
        }
#endif
    }
    else
    {
        const bool own = mode != kWarpBendUp && mode != kWarpBendDown && mode != kWarpQuantize;
        for (int i = 1; i < count; ++i)
        {
            WarpOsc& osc = waves[own ? i : 0];
            waveRun(osc, osc.wave, phases[i], steps[i], pw, other, extra, n, widths);
            addStackLayer<false>(extra, leftG[i], rightG[i], wide, outL, outR, n);
        }
    }
#if KERF_WAVE_RUNS
    // Stack::phase and Stack::step are alignas(16) arrays of 8 uint32_t.
    if (count > 4)
    {
        vst1q_u32(phases, vmlaq_n_u32(vld1q_u32(phases), vld1q_u32(steps), n));
        vst1q_u32(phases + 4, vmlaq_n_u32(vld1q_u32(phases + 4), vld1q_u32(steps + 4), n));
    }
    else if (count > 1)
    {
        vst1q_u32(phases, vmlaq_n_u32(vld1q_u32(phases), vld1q_u32(steps), n));
    }
    else
        phases[0] += steps[0] * n;
#else
    for (int i = 0; i < count; ++i)
        phases[i] += steps[i] * n;
#endif
}

#if KERF_WAVE_RUNS
float renderSub(const WarpVoice& w, uint32_t phase, uint32_t step, float* out, uint32_t count)
{
    const int shape = w.subShape;
    const bool sine = shape == kSubSine, pulse = shape == kSubPulse;
    static const WarpOsc kSine = [] {
        WarpOsc osc;
        osc.sine = 1.f;
        return osc;
    }();
    steadyWave(kSine, sine ? kMorphWave : shape == kSubTriangle ? 2 : shape == kSubSaw ? 0 : 1, phase, step,
               pulse ? w.subPw : 0x80000000u, out, count, nullptr);
    if (pulse)
    {
        const float32x4_t offset = vdupq_n_f32(2.f * phaseUnit(w.subPw) - 1.f);
        for (uint32_t j = 0; j < count; j += 4)
            vst1q_f32(out + j, vsubq_f32(vld1q_f32(out + j), offset));
    }
    return sine ? 1.41421356f : shape == kSubTriangle || shape == kSubSaw ? 1.73205081f : 1.f;
}
#endif

void traceLayer(WarpOsc& w, uint32_t step, uint32_t pw, float* out, uint32_t count)
{
    float run[kControlFrames];
    for (uint32_t phase = 0; count;)
    {
        const uint32_t n = count < kControlFrames ? count : kControlFrames;
        waveRun(w, w.wave, phase, step, pw, nullptr, run, n, nullptr);
        std::memcpy(out, run, n * sizeof(float));
        out += n;
        count -= n;
        phase += step * n;
    }
}

int prepareShape(WarpOsc& osc, int base)
{
    osc.base = base;
    if (!osc.morph) {
        osc.wave = base;
        return base;
    }
    // Keep the unit-amplitude waveform through FM and quantization. A gain
    // change before either operation would change the timbre at zero morph.
    const float p = osc.shape * 3.f;
    const float b = 1.f - osc.morph;
    osc.sine = osc.morph * std::max(0.f, 1.f - p);
    osc.tri = osc.morph * std::max(0.f, 1.f - __builtin_fabsf(p - 1.f)) + (base == 2 ? b : 0.f);
    osc.saw = osc.morph * std::max(0.f, 1.f - __builtin_fabsf(p - 2.f)) + (base == 0 ? b : 0.f);
    osc.square = osc.morph * std::max(0.f, p - 2.f) + (base == 1 ? b : 0.f);
    osc.gain = osc.sine * .60f + osc.tri * kTriGain + osc.saw * kSawGain + osc.square * kSquareGain;
    // At the anchors use the original kernels, including their exact order of
    // pulse corrections. Even a one-bit difference can grow in a feedback pair.
    osc.wave = osc.square == 1.f ? 1 : osc.tri == 1.f ? 2 : osc.saw == 1.f ? 0 : kMorphWave;
    return osc.wave;
}

void previewOscillators(WarpOsc* pair, int wave1, int wave2, float pulse, int which, float* out, int count)
{
    if (count < 8)
        return;
    const uint32_t pw = pulsePhase(pulse);
    const uint32_t step = static_cast<uint32_t>((1ull << 33) / count);
    const int a = prepareShape(pair[0], wave1), b = prepareShape(pair[1], wave2);
    tuneWarp(pair[0], a, step, pw);
    tuneWarp(pair[1], b, step, pw);
    uint32_t phase = 0;
    float last = 0;
    for (int j = 0; j < count; ++j, phase += step)
    {
        const float first = warpedOsc(pair[0], a, phase, step, pw, last);
        last = warpedOsc(pair[1], b, phase, step, pw, first);
        out[j] = which == 0 ? first : last;
    }
}

void tuneWarp(WarpOsc& w, int wave, uint32_t step, uint32_t pw)
{
    const float a = w.amount < 0.f ? 0.f : (w.amount > 1.f ? 1.f : w.amount);
    const float cycles = phaseUnit(step);
    switch (w.mode)
    {
    case kWarpSync:
    case kWarpWindow:
    {
        float ratio = warpExp2(4.f * a);
        if (cycles * ratio > kMaxInc)
            ratio = kMaxInc / cycles;
        if (ratio < 1.f)
            ratio = 1.f;
        w.ratioQ16 = static_cast<uint32_t>(ratio * 65536.f);
        // Where the copy is when the oscillator wraps: the fraction of the ratio, or the end of a whole cycle.
        const uint32_t end = w.ratioQ16 << 16;
        w.jump = naiveWave(w, wave, 0, pw) - naiveWave(w, wave, end ? end : 0xffffffffu, pw);
        break;
    }
    case kWarpBendUp:
        w.k = warpExp2(-3.f * a);
        break;
    case kWarpBendDown:
        w.k = warpExp2(3.f * a);
        break;
    case kWarpAsymUp:
    case kWarpAsymDown:
    {
        const float split = w.mode == kWarpAsymUp ? 0.5f - 0.45f * a : 0.5f + 0.45f * a;
        w.split = split;
        w.slopeA = 0.5f / split;
        w.slopeB = 0.5f / (1.f - split);
        w.stepA = warpStep(cycles * w.slopeA);
        w.stepB = warpStep(cycles * w.slopeB);
        break;
    }
    case kWarpSqueeze:
    {
        const float width = 1.f - 0.9f * a;
        w.scale = 1.f / width;
        w.edge = unitPhase(width);
        w.stepA = warpStep(cycles * w.scale);
        w.jump = -naiveWave(w, wave, 0xffffffffu, pw);
        w.startJump = naiveWave(w, wave, 0, pw);
        break;
    }
    case kWarpFm:
        w.depth = 2.f * (a * a);
        break;
    case kWarpQuantize:
        w.levels = static_cast<float>(static_cast<int>(warpExp2(7.f - 6.f * a) + 0.5f));
        w.invLevels = 1.f / w.levels;
        break;
    default:
        break;
    }
}

// Keep the scalar fallback loop (and its warpedOsc calls) off renderWarped's hot stack frame.
KERF_INLINE bool renderWarpedScalar(Voice& voice, const VoiceId& id, Frame& f, Sources& sources, WarpVoice& warp,
                                      SampleCoeffs& c, bool& tuned, uint32_t& i, uint32_t run, uint32_t count,
                                      float sampleRate, float* out)
{
    auto tune = [&] {
        if (!tuned)
        {
            const float drive = featureMix(c, f, warp);
            tuneFrom(f, id, sampleRate, drive, c);
            tuned = sources.settled();
        }
        controlVoice(voice, f, c);
        auto retune = [&](WarpOsc& w, int wave, uint32_t step) {
            constexpr unsigned dynamic = (1u << kWarpSync) | (1u << kWarpWindow) |
                                         (1u << kWarpAsymUp) | (1u << kWarpAsymDown) | (1u << kWarpSqueeze);
            if (dynamic & (1u << w.mode))
                tuneWarp(w, wave, step, c.pwPhase);
        };
        retune(warp.osc[0], c.wave1, voice.step1);
        retune(warp.osc[1], c.wave2, voice.step2);
    };
    for (const uint32_t end = i + run; i < end; ++i)
    {
        stepSources(f, sources);
        if (voice.until == kSnap || voice.until == 0)
            tune();
        else
        {
            --voice.until;
            featureMix(c, f, warp);
        }
        float l;
        sampleVoiceWarped(voice, c, warp, l);
        out[i] = 0.f + l;
        if (voice.stage == kEnvOff)
        {
            sources.advance(count - i - 1);
            std::memset(out + i + 1, 0, (count - i - 1) * sizeof(float));
            return true;
        }
    }
    return false;
}

// The shortest span worth a run: below it the checks cost more than the run saves (measured, 2 to 4).
constexpr uint32_t kMinWarpRun = 3;

// The feature loop starts on a cache line of its own, as the audio functions that are not placed do.
KERF_AUDIO_LINE uint32_t renderWarped(Voice& voice, const VoiceId& id, Frame& f, Sources& sources, WarpVoice& warp, uint32_t count,
                      float sampleRate, float* out)
{
    if (voice.until == kSnap && warp.noiseColour != kWhite)
        warp.low = warp.mid = warp.high = 0.f;
    SampleCoeffs c;
    // While the controls are still, only the voice changes at subsequent ticks.
    // Keep coefficients local to this event-free span. None of the prepared
    // square-vector fields are consumed by this kernel.
    bool tuned = false;
    auto tune = [&] {
        if (!tuned)
        {
            const float drive = featureMix(c, f, warp);
            tuneFrom(f, id, sampleRate, drive, c);
            tuned = sources.settled();
        }
        controlVoice(voice, f, c);
        // Bend, FM and quantization only depend on the amount. Their
        // coefficients are initialized on activation and every mode edit.
        auto retune = [&](WarpOsc& w, int wave, uint32_t step) {
            constexpr unsigned dynamic = (1u << kWarpSync) | (1u << kWarpWindow) |
                                         (1u << kWarpAsymUp) | (1u << kWarpAsymDown) | (1u << kWarpSqueeze);
            if (dynamic & (1u << w.mode))
                tuneWarp(w, wave, step, c.pwPhase);
        };
        retune(warp.osc[0], c.wave1, voice.step1);
        retune(warp.osc[1], c.wave2, voice.step2);
    };
    uint32_t i = 0;
    while (i < count)
    {
        // A run needs a voice that cannot end inside it (as in renderSources: (1 - fall)^n >= 1 - n * fall, with room
        // for rounding). Moving ramps step inside the run, sample by sample. A span too short for a run skips the
        // checks.
        uint32_t run = 1;
        if (count - i >= kMinWarpRun)
        {
            const bool tick = voice.until == kSnap || voice.until == 0;
            run = tick ? kControlFrames : voice.until;
            if (run > count - i)
                run = count - i;
            if (voice.stage > kEnvSustain && voice.amp * (1.f - run * voice.fall) <= 1.01e-6f)
            {
                // The conservative bound can fail many ticks before a short
                // release ends. Check just this run in the same float order as
                // stepEnvelope. Leave the terminal sample to the scalar path.
                const float keep = 1.f - voice.fall;
                float amp = voice.amp;
                for (uint32_t j = 0; j < run; ++j)
                {
                    amp *= keep;
                    if (amp <= 1.e-6f)
                    {
                        run = j ? j : 1;
                        break;
                    }
                }
            }
            if (run >= kMinWarpRun && voice.stage != kEnvOff)
            {
                const bool settled = sources.settled();
                if (tick)
                {
                    if (! settled)
                        stepSources(f, sources);
                    tune();
                    voice.until -= run - 1;
                }
                else
                {
                    // While ramps move, only the waves and a settled pulse width are taken from this: each sample
                    // takes its own.
                    featureMix(c, f, warp);
                    voice.until -= run;
                }
                if (settled)
                    warpRun<false>(voice, c, warp, out + i, run, f, sources, 0);
                else
                    warpRun<true>(voice, c, warp, out + i, run, f, sources, tick ? 1 : 0);
                i += run;
                continue;
            }
        }

        // Otherwise the sample loop, up to the next tick.
        if (renderWarpedScalar(voice, id, f, sources, warp, c, tuned, i, run, count, sampleRate, out))
            return i + 1;
    }
    return count;
}

} // namespace kerf
