// SPDX-License-Identifier: MIT
// A single note, with optional stereo oscillator stacks and two filters.
// Keep stereo state and per-tick modulation off the mono render path.
#include "synth.h"
#include "filter_run.h"
#include "units.h"
#include "wave_core.h"

namespace kerf
{
void StereoState::refresh()
{
    static_assert(kSynthParamCount < sizeof(param) / sizeof(float));
    static constexpr uint8_t kDstGroup[dstCount] = {
        0, // dstOff
        1, 1, 1, 1, // dstCut, dstRes, dstPitch, dstDetune
        4, 4, 4, 4, 4, 4, // dstMix1..dstDrive
        0, // dstLevel
        2, 2, 2, 2, 2, 2, 2, // dstTarget1..dstSubWidth
        0, 0, 0, 0, 0, 0, 0, 0, // dstSpread1..dstPan2
        0, 0, 0, 0, 0, 0, 0, // dstADrive..dstBWet
        1, 1, // dstFilterEnv, dstTrack
        1, 1, // dstLfoPitch, dstLfoFilter
        1, // dstRate1
        0, 0, 0, // dstRate2..dstRate4
        4, // dstTrim
        0  // dstPan
    };
    count = 0;
    used = 0;
    movesDynamic = 0;
    for (uint32_t i = kRoute1Source; i <= kRoute8Source; i += 3)
    {
        const int src = int(param[i]), dst = int(param[i + 1]);
        const float amount = param[i + 2] * param[kModScale];
        if (src && dst && amount)
        {
            routes[count++] = {src, dst, amount};
            used |= 1u << src;
            if (src >= srcAmp && src <= srcLfo4)
                movesDynamic |= kDstGroup[dst];
        }
    }
    enabled = count || (param[kUni1Count] > 1 && param[kUni1Blend]) ||
              (param[kUni2Count] > 1 && param[kUni2Blend]) || param[kUni1Pan] || param[kUni2Pan] ||
              param[kFilterA] || param[kADrive] || param[kAFm] || param[kAWet] != 1 ||
              (param[kFilterB] && param[kBWet]);
    if (!enabled)
        running = false;
    modDirty = count != 0;
    if (!count)
        std::fill_n(mod, dstCount, 0.f);
}

void FilterMemory::clear()
{
    std::fill_n(z[0], 12, 0.f);
    write = valid = 0; // old delay samples stay unread until overwritten
}

void FilterPair::select(int next)
{
    if (model == next)
        return;
    model = next;
    memory.clear();
    cutoff = -1.f;
    g = 0;
}

namespace
{
inline float scaleBy(float octaves) { return octaves == 0 ? 1.f : warpExp2(octaves); }
inline float unit(float x) { return std::clamp(x, 0.f, 1.f); }
inline float bipolar(float x) { return std::clamp(x, -1.f, 1.f); }
inline float soft(float x)
{
    const float excess = std::fabs(x) - .5f;
    return excess > 0 ? std::copysign(.5f + excess / (1.f + 1.5f * excess), x) : x;
}

KERF_NOINLINE void startNote(StereoState& st, const Voice& v)
{
    for (auto& stack : st.stack)
        stack.count = 0;
    for (auto& filter : st.filter)
        filter.model = -1;
    st.right[0] = v.s1;
    st.right[1] = v.s2;
    st.seed = v.rng ^ 0x517cc1b7u;
    st.seed = stepRng(st.seed);
    st.random = phaseUnit(st.seed) * 2.f - 1.f;
    for (int i = 0; i < 3; ++i)
    {
        st.phase[i] = 0;
        st.seed = stepRng(st.seed);
        st.held[i] = 2.f * phaseUnit(st.seed) - 1.f;
    }
    for (auto& e : st.env)
        e = {};
    std::fill_n(st.mod, dstCount, 0.f);
    st.modDirty = false;
}

// Additional layers come in detuned pairs. With an even count the last
// layer completes the outer pair with the main oscillator. The first one
// of an even stack leans as far as the unmatched side needs it to.
struct Positions
{
    float at[Stack::most + 1][Stack::most];
    constexpr Positions() : at()
    {
        for (int n = 1; n <= Stack::most; ++n)
        {
            const int half = n / 2 > 1 ? n / 2 : 1;
            for (int i = 0; i < n; ++i)
                at[n][i] = i == 0 ? (n % 2 ? 0.f : -1.f)
                                  : (i == n - 1 && n % 2 == 0 ? 1.f : (i % 2 ? -1.f : 1.f) * ((i + 1) / 2) / half);
        }
    }
};
constexpr Positions kPositions;

void prepareStack(Stack& s, int which, const StereoState& st, const WarpOsc& main, uint32_t basePhase,
                  uint32_t step, uint32_t pw, bool tick)
{
    const float* p = st.param + (which ? kUni2Count : kUni1Count);
    const float* m = st.mod;
    const float blend = unit(p[2] + m[dstBlend1 + which]);
    const int n = blend == 0 ? 1 : int(p[0]);
    const float spread = unit(p[1] + m[dstSpread1 + which]);
    const float width = unit(p[3] + m[dstWidth1 + which]);
    const float pan = bipolar(p[5] + m[dstPan1 + which]);
    const bool reset = n != s.count || (n > 1 && p[4] != s.phaseSpread);
    const bool detune = reset || (n > 1 && spread != s.spread) || (n % 2 == 0 && blend != s.balance);
    const bool tune = detune || step != s.centerStep;
    const bool mix = reset || blend != s.balance || pan != s.pan || width != s.width;
    const WarpOsc& old = s.wave[0];
    const bool waveChanged = main.wave != old.wave || main.morph != old.morph || main.mode != old.mode ||
                             (main.morph != 1.f && main.base != old.base) ||
                             (main.morph && main.shape != old.shape) || (main.mode && main.amount != old.amount);
    // Bend, FM and Quantize are the same at every step.
    const bool stepped = main.mode && main.mode != kWarpBendUp && main.mode != kWarpBendDown && main.mode != kWarpFm &&
                         main.mode != kWarpQuantize;
    const bool perLayer = stepped || main.mode == kWarpFm;
    const bool retune = reset || waveChanged || (stepped && tune) || (tick && main.mode == kWarpSync && pw != s.pulse);
    if (!tune && !mix && !retune)
        return;
    if (n == 1)
    {
        if (reset)
        {
            s.phase[0] = basePhase;
            s.wave[0].lastPhase = main.lastPhase;
        }
        if (detune)
            s.ratio[0] = 0.f;
        if (tune)
            s.step[0] = step;
        if (mix)
        {
            s.left[0] = 1.f - std::max(0.f, pan);
            s.right[0] = 1.f + std::min(0.f, pan);
        }
        if (retune)
        {
            const uint32_t last = s.wave[0].lastPhase;
            s.wave[0] = main;
            s.wave[0].lastPhase = last;
            if (main.mode)
                tuneWarp(s.wave[0], main.wave, step, pw);
            s.pulse = pw;
        }
        s.count = 1;
        s.phaseSpread = p[4];
        s.centerStep = step;
        s.spread = spread;
        s.balance = blend;
        s.width = width;
        s.pan = pan;
        return;
    }
    const float* at = kPositions.at[n];
    const float side = blend / n;
    const float center = 1.f - (n - 1) * side;
    if (reset)
        for (int i = 0; i < n; ++i)
        {
            s.phase[i] = basePhase + phaseOf(p[4] * (float(i) / n));
            s.wave[i].lastPhase = i ? 0 : main.lastPhase;
        }
    if (detune)
        for (int i = 0; i < n; ++i)
        {
            // Maximum detune is one semitone. For even counts the unmatched
            // side and the louder centre must balance at partial blend.
            const float pitch = i == 0 ? at[i] * (side / center) : at[i];
            s.ratio[i] = pitch ? warpExp2(pitch * spread / 12.f) : 0.f;
        }
    if (tune)
    {
#if KERF_WAVE_RUNS
        const float32x4_t cycles4 = vdupq_n_f32(phaseUnit(step));
        const uint32x4_t step4 = vdupq_n_u32(step);
        const float32x4_t lo = vdupq_n_f32(kMinInc), hi = vdupq_n_f32(kMaxInc);
        const int limit = n > 4 ? 8 : 4;
        for (int i = 0; i < limit; i += 4)
        {
            const float32x4_t r = vld1q_f32(s.ratio + i);
            const uint32x4_t nonzero = vmvnq_u32(vceqq_f32(r, vdupq_n_f32(0.f)));
            const uint32x4_t warped = vcvtq_n_u32_f32(vminq_f32(vmaxq_f32(vmulq_f32(cycles4, r), lo), hi), 32);
            vst1q_u32(s.step + i, vbslq_u32(nonzero, warped, step4));
        }
#else
        const float cycles = phaseUnit(step);
        for (int i = 0; i < n; ++i)
            s.step[i] = s.ratio[i] ? warpStep(cycles * s.ratio[i]) : step;
#endif
    }
    if (mix)
    {
        const float toLeft = 1.f - std::max(0.f, pan), toRight = 1.f + std::min(0.f, pan);
        for (int i = 0; i < n; ++i)
        {
            const float weight = i ? side : center;
            const float diff = side * at[i] * width;
            s.left[i] = (weight - diff) * toLeft;
            s.right[i] = (weight + diff) * toRight;
        }
    }
    if (retune)
    {
        const int waves = perLayer ? n : 1;
        for (int i = 0; i < waves; ++i)
        {
            const uint32_t last = s.wave[i].lastPhase;
            s.wave[i] = i && !stepped ? s.wave[0] : main;
            s.wave[i].lastPhase = last;
            if (main.mode && (!i || stepped))
                tuneWarp(s.wave[i], main.wave, s.step[i], pw);
        }
        s.pulse = pw;
    }
    s.count = n;
    s.phaseSpread = p[4];
    s.centerStep = step;
    s.spread = spread;
    s.balance = blend;
    s.width = width;
    s.pan = pan;
}

// The left and the right side of a run.
struct Sides
{
    alignas(8) float l[kControlFrames], r[kControlFrames];
};

// Adds a layer to both sides, or starts them with it. Without `wide` both sides are the same, and only the left is made.
template <bool first>
KERF_NOINLINE void addLayer(const float* in, float left, float right, bool wide, Sides& out, uint32_t n)
{
    float *l = out.l, *r = out.r;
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

// All side layers follow the opposite central oscillator for FM. This
// keeps the feedback pair well-defined even with unequal stack sizes.
void stackRun(Stack& stack, const float* center, const float* other, bool wide, Sides& out, uint32_t n,
              uint32_t pw, const uint32_t* widths)
{
    const StackView view{stack.wave, stack.phase, stack.step, stack.left, stack.right, stack.count};
    renderStack(view, center, other, wide, out.l, out.r, n, pw, widths);
}

KERF_NOINLINE void stereoFmPair(WarpOsc& l, WarpOsc& r, uint32_t phase1, uint32_t step1, uint32_t phase2,
                                 uint32_t step2, uint32_t pw, const uint32_t* widths, float* a, float* b, uint32_t n)
{
    for (uint32_t j = 0; j < n; ++j)
    {
        const auto width = widths ? widths[j] : pw;
        a[j] = warpedOsc(l, l.wave, phase1 + j * step1, step1, width, b[j]);
        b[j + 1] = warpedOsc(r, r.wave, phase2 + j * step2, step2, width, a[j]);
    }
}

void layers(StereoState& st, Voice& v, WarpVoice& w, bool wide, Sides& one, Sides& two, float* a, uint32_t n,
            uint32_t pw, const uint32_t* widths)
{
    float b[kControlFrames + 4];
    b[0] = w.osc[1].last;
    auto& l = st.stack[0].wave[0];
    auto& r = st.stack[1].wave[0];
    const uint32_t phase1 = st.stack[0].phase[0] = v.phase1, step1 = st.stack[0].step[0];
    const uint32_t phase2 = st.stack[1].phase[0] = v.phase2, step2 = st.stack[1].step[0];
    if (l.mode == kWarpFm && r.mode == kWarpFm)
        stereoFmPair(l, r, phase1, step1, phase2, step2, pw, widths, a, b, n);
    else if (l.mode == kWarpFm)
    {
        renderLayer(r, phase2, step2, pw, nullptr, b + 1, n, widths);
        renderLayer(l, phase1, step1, pw, b, a, n, widths);
    }
    else
    {
        renderLayer(l, phase1, step1, pw, nullptr, a, n, widths);
        renderLayer(r, phase2, step2, pw, a, b + 1, n, widths);
    }
    stackRun(st.stack[0], a, b, wide, one, n, pw, widths);
    stackRun(st.stack[1], b + 1, a, wide, two, n, pw, widths);
    w.osc[0].last = a[n - 1];
    w.osc[1].last = b[n];
    v.phase1 = st.stack[0].phase[0];
    v.phase2 = st.stack[1].phase[0];
}

// Each modulation source advances on the voice's own 16-frame clock.
// Delay and Hold have an explicit Off setting. Release follows note-off,
// including when the note ends before its attack has completed.
float envelopeTick(ModEnvelope& e, const float* p, bool released, float sr)
{
    if (released && e.stage < 4)
    {
        e.stage = 4;
        e.ticks = 0;
    }
    auto ticks = [sr](float v) {
        return (0.001f + 4.999f * v * v * v) * (sr / kControlFrames);
    };
    if (e.stage == 0)
    {
        if (p[0] && ++e.ticks <= ticks(p[0]))
            return 0;
        e.stage = 1;
        e.ticks = 0;
    }
    if (e.stage == 1)
    {
        e.value = std::min(1.f, e.value + 1.f / ticks(p[1]));
        if (e.value == 1.f)
            e.stage = 2;
        return e.value;
    }
    if (e.stage == 2)
    {
        if (p[2] && ++e.ticks <= ticks(p[2]))
            return 1;
        e.stage = 3;
    }
    const float target = released ? 0.f : p[4];
    const float t = ticks(released ? p[5] : p[3]);
    e.value += (target - e.value) * std::min(1.f, 6.91f / (t + 3.45f));
    if (std::fabs(e.value - target) < 1.e-6f)
        e.value = target;
    return e.value;
}

float lfoTick(StereoState& st, int i, float sr)
{
    const float* cfg = st.param + kLfo2Shape + 2 * i;
    // A rate can be its own destination. Use the preceding tick to break
    // dependency cycles and make the result independent of route order.
    const float rate = unit(cfg[1] + st.mod[dstRate2 + i]);
    float& t = st.phase[i];
    const float phase = t;
    const float held = st.held[i];
    t += .05f * warpExp2(rate * 8.64385619f) * (kControlFrames / sr);
    if (t >= 1.f)
    {
        t -= 1.f;
        st.seed = stepRng(st.seed);
        st.held[i] = 2.f * phaseUnit(st.seed) - 1.f;
    }
    switch (int(cfg[0]))
    {
    case 0: return sinePhase(phaseOf(phase));
    case 1: return 4.f * std::fabs(phase - .5f) - 1.f;
    case 2: return phase * 2.f - 1.f;
    case 3: return phase < .5f ? 1.f : -1.f;
    case 4: return 1.f - phase * 2.f;
    default: return held;
    }
}

KERF_NOINLINE void modulate(StereoState& st, const Voice& v, const VoiceId& id, float pressure, float sr)
{
    float values[srcCount];
    const uint32_t used = st.used;
    if (used & (1u << srcVelocity))
        values[srcVelocity] = id.velocity;
    if (used & (1u << srcKey))
        values[srcKey] = (id.key - 60.f) / 60.f;
    if (used & (1u << srcPressure))
        values[srcPressure] = unit(pressure + id.pressure);
    if (used & (1u << srcWheel))
        values[srcWheel] = st.param[kWheel];
    if (used & (1u << srcRandom))
        values[srcRandom] = st.random;
    if (used & (1u << srcAmp))
        values[srcAmp] = v.amp;
    if (used & (1u << srcFilter))
        values[srcFilter] = v.filterKeep ? v.filterDecay : v.amp;
    if (used & (1u << srcLfo1))
        values[srcLfo1] = 4.f * std::fabs(v.lfoPhase - .5f) - 1.f;
    for (int i = 0; i < 2; ++i)
        if (used & (1u << (srcEnv2 + i)))
            values[srcEnv2 + i] = envelopeTick(st.env[i], st.param + kEnv2Delay + 6 * i, v.stage >= kEnvRelease, sr);
    if (used & ((1u << srcLfo2) | (1u << srcLfo3) | (1u << srcLfo4)))
        for (int i = 0; i < 3; ++i)
            if (used & (1u << (srcLfo2 + i)))
                values[srcLfo2 + i] = lfoTick(st, i, sr);
    for (int i = 0; i < 4; ++i)
        if (used & (1u << (srcMacro1 + i)))
            values[srcMacro1 + i] = st.param[kMacro1 + i];
    if (st.modDirty)
    {
        std::fill_n(st.mod, dstCount, 0.f);
        st.modDirty = false;
    }
    else
        for (int i = 0; i < st.count; ++i)
            st.mod[st.routes[i].dst] = 0.f;
    for (int i = 0; i < st.count; ++i)
    {
        const auto& route = st.routes[i];
        st.mod[route.dst] += values[route.src] * route.amount;
    }
    for (int i = 0; i < st.count; ++i)
    {
        float& d = st.mod[st.routes[i].dst];
        d = bipolar(d);
    }
}

// Map tan(pi * f/sr) back to a fractional delay only for comb models.
// atan's reciprocal identity keeps the approximation in [0,1].
inline float combPeriod(float g)
{
    const float x = g > 1.f ? 1.f / g : g;
    const float x2 = x * x;
    const float a = x * (.999866f + x2 * (-.3302995f + x2 * (.180141f + x2 * (-.085133f + .0208351f * x2))));
    return kPi / (g > 1.f ? .5f * kPi - a : std::max(a, .00001f));
}

KERF_NOINLINE void tuneFilters(StereoState& st, Voice& v, float sr, bool tick)
{
    auto& a = st.filter[0];
    auto& b = st.filter[1];
    const float* p = st.param;
    const float* m = st.mod;
    if (a.model != int(p[kFilterA]))
    {
        // The classic integrators must already be empty if the next
        // edit bypasses all stereo processing and returns straight to mono.
        if (p[kFilterA] || a.model > 0)
            v.s1 = v.s2 = st.right[0] = st.right[1] = 0.f;
        a.select(int(p[kFilterA]));
    }
    a.drive = unit(p[kADrive] + m[dstADrive]);
    a.fm = unit(p[kAFm] + m[dstAFm]);
    a.mix = unit(p[kAWet] + m[dstAWet]);
    if ((a.model || a.fm) && (tick || a.g == 0))
    {
        // Reuse the voice's actual cutoff, including its envelope and LFO.
        a.g = std::clamp(v.a2t / std::max(v.a1t, .00001f), .0001f, 6.31f);
        a.q = unit((1.7f / v.kt - 1.f) / 14.f);
        if (a.model == combPlus || a.model == combMinus)
            a.delay = combPeriod(a.g);
    }
    const float wet = unit(p[kBWet] + m[dstBWet]);
    b.select(wet ? int(p[kFilterB]) : 0);
    if (b.model)
    {
        b.mix = wet;
        b.q = unit(p[kBRes] + m[dstBRes]);
        b.q *= b.q;
        b.drive = unit(p[kBDrive] + m[dstBDrive]);
        const float knob = unit(p[kBCutoff] + m[dstBCut]);
        if (knob != b.cutoff)
        {
            b.cutoff = knob;
            const float hz = std::min(.45f * sr, units::cutoffHz(knob));
            b.g = audioTan(kPi * hz / sr);
            b.delay = sr / hz;
        }
    }
}

#if KERF_WAVE_RUNS
// The amplitude of each sample. Returns how many samples there are until the note ends, or n.
uint32_t envelopeRun(Voice& v, const SampleCoeffs& c, float* out, uint32_t n)
{
    if (v.stage == kEnvSustain && v.amp == c.sustain)
    {
        const float32x4_t amp = vdupq_n_f32(v.amp);
        for (uint32_t j = 0; j < n; j += 4)
            vst1q_f32(out + j, amp);
        return n;
    }
    if (v.stage != kEnvSustain)
    {
        // A stage only ever gets nearer to its end, so if the last sample hasn't reached it, no sample has.
        const bool attack = v.stage == kEnvAttack, decay = v.stage == kEnvDecay;
        const float keep = 1.f - (attack ? c.attack : decay ? c.decay : v.fall);
        const float add = attack ? c.attack : decay ? c.sustain * c.decay : 0.f;
        float amp = v.amp;
        for (uint32_t j = 0; j < n; ++j)
            out[j] = amp = amp * keep + add;
        if ((attack && amp < .999f) || (decay && std::fabs(amp - c.sustain) > .0015f) ||
            (v.stage >= kEnvRelease && amp > 1.e-6f))
        {
            v.amp = amp;
            return n;
        }
    }
    for (uint32_t j = 0; j < n; ++j)
    {
        stepEnvelope(v.stage, v.amp, c.attack, c.decay, c.sustain, v.fall);
        out[j] = v.amp;
        if (v.stage == kEnvOff)
            return j + 1;
    }
    return n;
}

#endif

// Pulse DC is part of its oscillator. With a panned stack, take it out of each side with that stack's own weights
// instead of leaking an offset into the opposite side.
void sideBias(const StereoState& st, const WarpVoice& w, const SampleCoeffs& c, float (&bias)[2])
{
    const float dc = 2.f * phaseUnit(c.pwPhase) - 1.f;
    const auto offset = [&](int i, float g) {
        const auto& o = w.osc[i];
        return g * dc * (o.wave == 1 ? 1.f : o.wave == kMorphWave ? o.square : 0.f);
    };
    const float a = offset(0, c.gain1), b = offset(1, c.gain2);
    const float p = st.stack[0].pan, q = st.stack[1].pan;
    bias[0] = -c.noiseDrive - (1.f - std::max(0.f, p)) * a - (1.f - std::max(0.f, q)) * b;
    bias[1] = -c.noiseDrive - (1.f + std::min(0.f, p)) * a - (1.f + std::min(0.f, q)) * b;
}

#if KERF_WAVE_RUNS
// n steps of the random sequence at once.
struct Jumps
{
    uint32_t a[kControlFrames + 1], c[kControlFrames + 1];
    constexpr Jumps() : a(), c()
    {
        a[0] = 1;
        for (uint32_t i = 0; i < kControlFrames; ++i)
        {
            a[i + 1] = a[i] * kLcgA;
            c[i + 1] = c[i] * kLcgA + kLcgC;
        }
    }
};
constexpr Jumps kJumps;

// Coloured noise filtering out of line so white-noise runs keep a tiny frame.
KERF_NOINLINE void colourNoise(WarpVoice& w, float* out, uint32_t n)
{
    float low = w.low, mid = w.mid, high = w.high;
    if (w.noiseColour == kPink)
    {
        for (uint32_t j = 0; j < n; ++j)
        {
            const float y = out[j] - 1.f;
            low += .002f * (y - low);
            mid += .02f * (y - mid);
            high += .2f * (y - high);
            out[j] = 1.f + ((low * 12.f + mid * 3.8f) + (high * 1.2f + y * .22f));
        }
    }
    else
    {
        for (uint32_t j = 0; j < n; ++j)
        {
            const float y = out[j] - 1.f;
            low += .055f * (y - low);
            high += .42f * (y - high);
            out[j] = 1.f + 2.25f * (high - low);
        }
    }
    w.low = low, w.mid = mid, w.high = high;
}

// The noise of a run. The random sequence stays where it is.
KERF_NOINLINE void noiseRun(const Voice& v, WarpVoice& w, float* out, uint32_t n)
{
    const uint32_t r = v.rng;
    const auto jump = [r](uint32_t steps) { return r * kJumps.a[steps] + kJumps.c[steps]; };
    const uint32_t from[4] = {jump(1), jump(2), jump(3), jump(4)};
    const uint32x4_t a = vdupq_n_u32(kJumps.a[4]), c = vdupq_n_u32(kJumps.c[4]);
    const float32x4_t scale = vdupq_n_f32(2.f / 16777216.f);
    uint32x4_t x = vld1q_u32(from);
    for (uint32_t j = 0; j < n; j += 4, x = vmlaq_u32(c, x, a))
        vst1q_f32(out + j, vmulq_f32(vcvtq_f32_u32(vshrq_n_u32(x, 8)), scale));
    if (w.noiseColour != kWhite)
        colourNoise(w, out, n);
}

// What the mixer does to four samples. The offsets take the noise's and the pulses' DC out of each side.
struct Levels
{
    float32x4_t gain1, gain2, sub, noise, left, right, curve, limit;
};

// Levels that hold still for a run.
struct SteadyLevels
{
    static constexpr bool move = false;
    Levels all;
    SteadyLevels(const SampleCoeffs& c, const float* bias, float loudness)
        : all{vdupq_n_f32(c.gain1),   vdupq_n_f32(c.gain2), vdupq_n_f32(loudness * c.gainSub), vdupq_n_f32(c.noiseDrive),
              vdupq_n_f32(bias[0]),   vdupq_n_f32(bias[1]), vdupq_n_f32(c.curve),              vdupq_n_f32(c.limit)}
    {
    }
    KERF_INLINE Levels at(uint32_t) const { return all; }
};

// Every sample's levels while a knob turns: Sources::read, the modulation and featureMix, four samples at a time.
struct MovingLevels
{
    static constexpr bool move = true;
    enum { mix1, mix2, subMix, noiseMix, drive, smooth, count };
    alignas(8) float ramps[count][kControlFrames];
    float fixed[count] = {}, add[count] = {}, trim = 1.f, dc, loudness;
    uint8_t rampMask = 0;
    bool modulated = false, panned;
    const uint32_t* widths;
    float gain[2], square[2], toLeft[2], toRight[2];

    // The ramps have made their step to the first sample already.
    MovingLevels(Sources& s, const StereoState& st, const WarpVoice& w, const Frame& f, const SampleCoeffs& c, float trimming,
                 const uint32_t* pulse, float loud, uint32_t n)
        : dc(2.f * phaseUnit(c.pwPhase) - 1.f), loudness(loud), panned(st.stack[0].pan || st.stack[1].pan), widths(pulse)
    {
        const uint32_t pad = (n + 3u) & ~3u;
        Ramp* const moving[count] = {&s.mix1, &s.mix2, &s.sub, &s.noise, &s.drive, &s.smooth};
        for (int k = 0; k < count; ++k)
        {
            Ramp& r = *moving[k];
            if (r.settled())
                fixed[k] = r.value();
            else
            {
                rampMask |= uint8_t(1u << k);
                ramps[k][0] = r.value();
                for (uint32_t j = 1; j < pad; ++j)
                    ramps[k][j] = j < n ? r.next() : 0.f;
            }
        }
        s.pulse.advance(n - 1);
        if (st.count)
        {
            static constexpr int targets[count] = {dstMix1, dstMix2, dstSub, dstNoise, dstDrive, dstOff};
            for (int k = 0; k < smooth; ++k)
                add[k] = st.mod[targets[k]];
            modulated = true;
            trim = trimming;
        }
        for (int i = 0; i < 2; ++i)
        {
            const int wave = i ? f.wave2 : f.wave1;
            gain[i] = wave == kMorphWave ? w.osc[i].gain : wave == 0 ? kSawGain : wave == 1 ? kSquareGain : kTriGain;
            square[i] = wave == kMorphWave ? w.osc[i].square : wave == 1 ? 1.f : 0.f;
            toLeft[i] = 1.f - std::max(0.f, st.stack[i].pan);
            toRight[i] = 1.f + std::min(0.f, st.stack[i].pan);
        }
    }
    KERF_INLINE float32x4_t mix(int k, uint32_t j) const
    {
        const float32x4_t one = vdupq_n_f32(1.f);
        float32x4_t x = (rampMask & (1u << k)) ? vld1q_f32(ramps[k] + j) : vdupq_n_f32(fixed[k]);
        if (kSourceScale != 1.f && k != drive)
            x = vmulq_n_f32(x, kSourceScale);
        if (modulated)
        {
            x = vminq_f32(vmaxq_f32(vaddq_f32(x, vdupq_n_f32(add[k])), vdupq_n_f32(0.f)), one);
            if (k != drive)
                x = vmulq_n_f32(x, trim);
        }
        return x;
    }
    KERF_INLINE Levels at(uint32_t j) const
    {
        const float32x4_t one = vdupq_n_f32(1.f);
        const float32x4_t soften = (rampMask & (1u << smooth)) ? vld1q_f32(ramps[smooth] + j) : vdupq_n_f32(fixed[smooth]);
        const float32x4_t hard = vminq_f32(vmaxq_f32(mix(drive, j), vdupq_n_f32(0.f)), one);
        const float32x4_t pre = mla4(vdupq_n_f32(1.15f), hard, vdupq_n_f32(2.4f));
        const float32x4_t level1 = vmulq_n_f32(mix(mix1, j), gain[0]), level2 = vmulq_n_f32(mix(mix2, j), gain[1]);
        const float32x4_t offset = widths ? vsubq_f32(vmulq_n_f32(phaseUnit4(vld1q_u32(widths + j)), 2.f), one) : vdupq_n_f32(dc);
        Levels y;
        y.gain1 = vmulq_f32(level1, pre);
        y.gain2 = vmulq_f32(level2, pre);
        y.sub = vmulq_n_f32(vmulq_f32(vmulq_n_f32(mix(subMix, j), kSubGain), pre), loudness);
        y.noise = vmulq_f32(vmulq_n_f32(mix(noiseMix, j), kNoiseGain), pre);
        y.curve = mla4(vdupq_n_f32(.18f), vmulq_n_f32(hard, .55f), vsubq_f32(one, soften));
        y.limit = mls4(vdupq_n_f32(1.65f), soften, vdupq_n_f32(.29f));
        if (panned)
        {
            const float32x4_t a = vmulq_n_f32(vmulq_f32(y.gain1, offset), square[0]);
            const float32x4_t b = vmulq_n_f32(vmulq_f32(y.gain2, offset), square[1]), rest = vnegq_f32(y.noise);
            y.left = mls4(mls4(rest, a, vdupq_n_f32(toLeft[0])), b, vdupq_n_f32(toLeft[1]));
            y.right = mls4(mls4(rest, a, vdupq_n_f32(toRight[0])), b, vdupq_n_f32(toRight[1]));
        }
        else
        {
            const float32x4_t pulses = vaddq_f32(vmulq_n_f32(level1, square[0]), vmulq_n_f32(level2, square[1]));
            y.left = y.right = vsubq_f32(vmulq_f32(vnegq_f32(vmulq_f32(offset, pulses)), pre), y.noise);
        }
        return y;
    }
};

// The stacks, the sub and the noise into the drive.
template <class Mixer>
KERF_NOINLINE void driveInput(const Sides& one, const Sides& two, const float* sub, const float* noise, const Mixer& mixer,
                              bool wide, Frames out, uint32_t n)
{
    const float32x4_t most = vdupq_n_f32(.72f);
    Levels m = mixer.at(0);
    float32x4_t low = vnegq_f32(m.limit);
    for (uint32_t j = 0; j < n; j += 4)
    {
        if (Mixer::move && j)
        {
            m = mixer.at(j);
            low = vnegq_f32(m.limit);
        }
        const float32x4_t under = vmulq_f32(vld1q_f32(sub + j), m.sub), hiss = vmulq_f32(vld1q_f32(noise + j), m.noise);
        const auto side = [&](const float* a, const float* b, float32x4_t offset) {
            const float32x4_t stacks = mla4(vmulq_f32(vld1q_f32(a + j), m.gain1), vld1q_f32(b + j), m.gain2);
            float32x4_t x = vaddq_f32(vaddq_f32(stacks, vaddq_f32(under, offset)), hiss);
            x = vmaxq_f32(vminq_f32(x, m.limit), low);
            return mls4(x, x, vminq_f32(vmulq_f32(m.curve, vmulq_f32(x, x)), most));
        };
        float32x4x2_t y;
        y.val[0] = side(one.l, two.l, m.left);
        y.val[1] = wide ? side(one.r, two.r, m.right) : y.val[0];
        vst2q_f32(out[j], y);
    }
}

// Keep the 384-byte MovingLevels frame off renderStereo's stack.
KERF_NOINLINE void driveMoving(Sources& s, const StereoState& st, const WarpVoice& w, const Frame& f,
                               const SampleCoeffs& c, float trimming, const uint32_t* pulse, float loudness,
                               const Sides& one, const Sides& two, const float* sub, const float* noise, bool wide,
                               Frames out, uint32_t n)
{
    if (n <= 3)
    {
        // Avoid building MovingLevels on 1-3 frame splits (e.g. ramp splits and note ends).
        const bool panned = st.stack[0].pan || st.stack[1].pan;
        const float* const m = st.mod;
        Frame fl = f;
        SampleCoeffs cl = c;
        for (uint32_t i = 0; i < n; ++i)
        {
            if (i)
            {
                s.advance(1);
                s.read(fl);
                if (st.count)
                {
                    fl.mix1 = unit(fl.mix1 + m[dstMix1]) * trimming;
                    fl.mix2 = unit(fl.mix2 + m[dstMix2]) * trimming;
                    fl.mixSub = unit(fl.mixSub + m[dstSub]) * trimming;
                    fl.mixNoise = unit(fl.mixNoise + m[dstNoise]) * trimming;
                    fl.driveGain = unit(fl.driveGain + m[dstDrive]);
                    fl.pw = std::clamp(fl.pw + .9f * m[dstPulse], .05f, .95f);
                }
                featureMix(cl, fl, w);
            }
            float bias[2] = {cl.biasPre, cl.biasPre};
            if (panned)
                sideBias(st, w, cl, bias);
            const float under = sub[i] * (loudness * cl.gainSub);
            const float hiss = noise[i] * cl.noiseDrive;
            out[i][0] = warmDriven(((one.l[i] * cl.gain1 + two.l[i] * cl.gain2) + (under + bias[0])) + hiss,
                                   cl.curve, cl.limit);
            out[i][1] = wide ? warmDriven(((one.r[i] * cl.gain1 + two.r[i] * cl.gain2) + (under + bias[1])) + hiss,
                                          cl.curve, cl.limit)
                             : out[i][0];
        }
        return;
    }
    const MovingLevels levels(s, st, w, f, c, trimming, pulse, loudness, n);
    driveInput(one, two, sub, noise, levels, wide, out, n);
}
#endif

#if ! KERF_WAVE_RUNS
// What goes into one sample of the drive beside the two stacks. The sub and the noise move on.
struct Extras
{
    float sub, noise;
};
inline Extras extras(Voice& v, WarpVoice& w, const SampleCoeffs& c)
{
    const float sub = subSample(w, v.phaseSub, v.stepSub, c.gainSub);
    v.phaseSub += v.stepSub;
    v.rng = stepRng(v.rng);
    return {sub, coloured(w, float(v.rng >> 8) * (2.f / 16777216.f)) * c.noiseDrive};
}

inline void driveSample(const Sides& one, const Sides& two, uint32_t j, bool wide, const SampleCoeffs& c, Extras e,
                        const float* bias, float* out)
{
    const auto side = [&](float a, float b, float correction) {
        return warmDriven(((a * c.gain1 + b * c.gain2) + (e.sub + correction)) + e.noise, c.curve, c.limit);
    };
    out[0] = side(one.l[j], two.l[j], bias[0]);
    out[1] = wide ? side(one.r[j], two.r[j], bias[1]) : out[0];
}
#endif

// The voice's level and pan on what the filters gave. Returns whether anything is loud enough for the soft limit.
KERF_NOINLINE bool levelRun(ConstFrames in, const float* amps, const float (&factor)[3], float left, float right, float* l,
                            float* r, uint32_t n)
{
#if KERF_WAVE_RUNS
    const float32x4_t panL = vdupq_n_f32(left), panR = vdupq_n_f32(right);
    const float32x4_t f0 = vdupq_n_f32(factor[0]), f1 = vdupq_n_f32(factor[1]), f2 = vdupq_n_f32(factor[2]);
    float32x4_t most = vdupq_n_f32(0.f);
    for (uint32_t j = 0; j < n; j += 4)
    {
        const float32x4x2_t x = vld2q_f32(in[j]);
        const float32x4_t g = vmulq_f32(vmulq_f32(vmulq_f32(vld1q_f32(amps + j), f0), f1), f2);
        const float32x4_t a = vmulq_f32(vmulq_f32(x.val[0], g), panL), b = vmulq_f32(vmulq_f32(x.val[1], g), panR);
        most = vmaxq_f32(most, vmaxq_f32(vabsq_f32(a), vabsq_f32(b)));
        vst1q_f32(l + j, a);
        vst1q_f32(r + j, b);
    }
    const float32x2_t pair = vmax_f32(vget_low_f32(most), vget_high_f32(most));
    return vget_lane_u32(vreinterpret_u32_f32(vpmax_f32(pair, pair)), 0) > 0x3f000000u;
#else
    bool loud = false;
    for (uint32_t j = 0; j < n; ++j)
    {
        const float gain = amps[j] * factor[0] * factor[1] * factor[2];
        l[j] = in[j][0] * gain * left;
        r[j] = in[j][1] * gain * right;
        loud |= std::fabs(l[j]) > .5f || std::fabs(r[j]) > .5f;
    }
    return loud;
#endif
}
} // namespace

void Synth::renderStereo(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out)
{
    auto& st = stereo_;
    auto& v = voice_;
    const float sr = float(sampleRate_);
    const bool fresh = v.until == kSnap || !st.running;
    if (st.lastNote != sounding_.order || fresh)
    {
        st.blendRight = st.running ? st.lastRight : blendFrom_;
        st.lastNote = sounding_.order;
    }
    if (fresh)
    {
        if (v.until == kSnap)
            warp_.low = warp_.mid = warp_.high = 0.f;
        startNote(st, v);
    }
    st.running = true;
    uint32_t pos = 0;
    // What the controls come to. After the first run, only what has moved since the last one is worked out again.
    const float* const m = st.mod;
    Frame f = prepared_.frame;
    SampleCoeffs c;
    WarpVoice w = warp_;
    const float bend = f.bend;
    float trim = 1.f, drive = 0.f;
    bool controls = true, oscillators = true, mix = true, tuned = false, modulated = false;
    f.attackStep = attackStep_;
    f.decayStep = decayStep_;
    f.sustain = sustain_;
    f.glideCoeff = glideCoeff_;
    f.mLp = mode_ == 0;
    f.mBp = mode_ == 1;
    f.mHp = mode_ == 2;
    f.mNotch = mode_ == 3;
    const auto readSources = [&] {
        sources_.read(f);
        if (st.count)
        {
            f.mix1 = unit(f.mix1 + m[dstMix1]) * trim;
            f.mix2 = unit(f.mix2 + m[dstMix2]) * trim;
            f.mixSub = unit(f.mixSub + m[dstSub]) * trim;
            f.mixNoise = unit(f.mixNoise + m[dstNoise]) * trim;
            f.driveGain = unit(f.driveGain + m[dstDrive]);
            f.pw = std::clamp(f.pw + .9f * m[dstPulse], .05f, .95f);
        }
    };
    float baseCutoff = cutoffHz(cutoff_.value());
    bool refreshCutoff = false;
    while (pos < frames)
    {
        const bool tick = v.until == 0 || v.until == kSnap;
        uint32_t n = std::min(frames - pos, tick ? kControlFrames : v.until);
        // A feedback pair may seed the next attack. Never pre-render it
        // past the note end, even when the host hands us a longer block.
        if (v.stage >= kEnvRelease && v.amp * (1.f - n * v.fall) <= 1.01e-6f)
        {
            float amp = v.amp;
            for (uint32_t i = 1; i <= n; ++i)
            {
                amp *= 1.f - v.fall;
                if (amp <= 1.e-6f)
                {
                    n = i;
                    break;
                }
            }
        }
        if (tick && rampsMoving_ && !voiceRampsSettled())
        {
            advanceControls(1);
            refreshCutoff = true;
        }
        if (st.count && (tick || (fresh && !pos)))
        {
            modulate(st, v, sounding_, channels_[sounding_.channel].pressure, sr);
            // The first time, also what a route reached that is gone since the last call.
            controls |= !modulated || (st.movesDynamic & 1);
            oscillators |= !modulated || (st.movesDynamic & 2);
            mix |= !modulated || (st.movesDynamic & 4);
            modulated = true;
        }
        if (controls)
        {
            if (refreshCutoff)
            {
                baseCutoff = cutoffHz(cutoff_.value());
                refreshCutoff = false;
            }
            f.cutoffHz = baseCutoff * scaleBy(5.f * m[dstCut]);
            f.resonance = unit(resonance_.value() + m[dstRes]);
            f.detune = std::clamp(detune_.value() + 12.f * m[dstDetune], -12.f, 12.f);
            f.bend = bend + 12.f * m[dstPitch];
            f.filtEnv = bipolar(filtEnv_.value() + m[dstFilterEnv]);
            f.keyTrack = unit(keyTrack_.value() + m[dstTrack]);
            f.lfoInc = lfoInc_ * scaleBy(4.f * m[dstRate1]);
            f.lfoPitch = std::clamp(lfoPitch_.value() + 2.f * m[dstLfoPitch], 0.f, 2.f);
            f.lfoFilter = std::clamp(lfoFilter_.value() + 4.f * m[dstLfoFilter], 0.f, 4.f);
            tuned = controls = false;
        }
        if (rampsMoving_)
        {
            advanceControls(n - (tick ? 1u : 0u));
            controls = true; // for the next run. The first one works everything out anyway
            refreshCutoff = true;
        }
        if (oscillators)
        {
            for (int i = 0; i < 2; ++i)
            {
                auto& o = w.osc[i];
                const auto& knobs = warp_.osc[i];
                o.shape = unit(knobs.shape + m[dstTarget1 + i]);
                o.morph = unit(knobs.morph + m[dstMorph1 + i]);
                o.amount = unit(knobs.amount + m[dstWarp1 + i]);
                prepareShape(o, i ? wave2_ : wave1_);
            }
            f.wave1 = w.osc[0].wave;
            f.wave2 = w.osc[1].wave;
            w.subPw = phaseOf(std::clamp(phaseUnit(warp_.subPw) + m[dstSubWidth] * .375f, .125f, .5f));
            oscillators = false;
            mix = true;
        }
        const bool moving = !sources_.settled();
        if (moving)
            sources_.advance(1);
        if (mix || moving)
        {
            trim = scaleBy(2.f * m[dstTrim]);
            readSources();
            drive = featureMix(c, f, w);
            tuned = false;
            mix = moving; // The next run starts where this one leaves the ramps.
        }
        if (tick)
        {
            if (!tuned)
                tuneFrom(f, sounding_, sr, drive, c);
            tuned = true;
            controlVoice(v, f, c);
            v.until -= n - 1;
        }
        else
            v.until -= n;

        if (tick || !pos)
        {
            prepareStack(st.stack[0], 0, st, w.osc[0], v.phase1, v.step1, c.pwPhase, tick);
            prepareStack(st.stack[1], 1, st, w.osc[1], v.phase2, v.step2, c.pwPhase, tick);
            tuneFilters(st, v, sr, tick);
        }
        // Without a spread stack both sides are the same, and one of them is enough up to the filters.
        const auto spread = [](const Stack& stack) { return stack.pan || (stack.count > 1 && stack.width); };
        const bool wide = spread(st.stack[0]) || spread(st.stack[1]);
        uint32_t widths[kControlFrames];
        const bool movingWidth = !sources_.pulse.settled();
        if (movingWidth)
        {
            auto pulse = sources_.pulse;
            widths[0] = c.pwPhase;
            for (uint32_t i = 1; i < n; ++i)
                widths[i] = phaseOf(std::clamp(Sources::pulseWidth(pulse.next()) + .9f * m[dstPulse], .05f, .95f));
        }
        Sides one, two;
        alignas(8) float osc[kControlFrames], amps[kControlFrames], in[kControlFrames][2], y[kControlFrames][2];
        layers(st, v, w, wide, one, two, osc, n, c.pwPhase, movingWidth ? widths : nullptr);
        for (int i = 0; i < 2; ++i)
        {
            warp_.osc[i].last = w.osc[i].last;
            warp_.osc[i].lastPhase = w.osc[i].lastPhase = st.stack[i].wave[0].lastPhase;
        }
        // From here on the run goes through the voice one stage at a time. It ends early if the note does.
        const bool panned = st.stack[0].pan || st.stack[1].pan;
        float bias[2] = {c.biasPre, c.biasPre};
#if KERF_WAVE_RUNS
        static constexpr float silence[kControlFrames]{};
        alignas(8) float sub[kControlFrames], noise[kControlFrames];
        n = envelopeRun(v, c, amps, n);
        const bool under = moving || c.gainSub != 0.f, hiss = moving || c.noiseDrive != 0.f;
        const float loudness = under ? renderSub(w, v.phaseSub, v.stepSub, sub, n) : 1.f;
        v.phaseSub += v.stepSub * n;
        // A coloured noise keeps its filters going while nobody hears it.
        if (hiss || w.noiseColour != kWhite)
            noiseRun(v, w, noise, n);
        v.rng = v.rng * kJumps.a[n] + kJumps.c[n];
        if (moving)
            driveMoving(sources_, st, w, f, c, trim, movingWidth ? widths : nullptr, loudness, one, two, sub, noise,
                        wide, in, n);
        else
        {
            if (panned)
                sideBias(st, w, c, bias);
            driveInput(one, two, under ? sub : silence, hiss ? noise : silence, SteadyLevels(c, bias, loudness), wide, in, n);
        }
#else
        for (uint32_t i = 0; i < n; ++i)
        {
            if (i && moving)
            {
                sources_.advance(1);
                readSources();
                featureMix(c, f, w);
            }
            stepEnvelope(v.stage, v.amp, c.attack, c.decay, c.sustain, v.fall);
            amps[i] = v.amp;
            bias[0] = bias[1] = c.biasPre;
            if (panned)
                sideBias(st, w, c, bias);
            driveSample(one, two, i, wide, c, extras(v, w, c), bias, in[i]);
            if (v.stage == kEnvOff)
                n = i + 1;
        }
#endif
        filterRun(st, v, mode_, osc, in, y, n);

        // The amplitude times the resonance's make-up gain, the level and its modulation. What moves goes in first.
        float factor[3] = {1.f, 1.f, scaleBy(2.f * m[dstLevel])};
        const float pan = m[dstPan];
        const bool boosting = v.boost != v.boostT;
        if (boosting)
            for (uint32_t i = 0; i < n; ++i)
            {
                glideBoost(v.boost, v.boostT);
                amps[i] = amps[i] * (v.boost * v.gain);
            }
        else
            factor[0] = v.boost * v.gain;
        if (level_.settled())
            factor[1] = level_.value();
        else
        {
            for (uint32_t i = 0; i < n; ++i)
                amps[i] = amps[i] * (boosting ? 1.f : factor[0]) * level_.next();
            factor[0] = 1.f;
        }
        for (uint32_t i = n; i % 4; ++i)
            amps[i] = 0.f;
        // A run whose rounded vector length fits can go straight to the host's buffers.
        const bool direct = left != right && (pos + ((n + 3u) & ~3u) <= frames);
        float* const l = direct ? left + pos : one.l;
        float* const r = direct ? right + pos : one.r;
        if (levelRun(y, amps, factor, 1.f - std::max(0.f, pan), 1.f + std::min(0.f, pan), l, r, n))
        {
            for (uint32_t i = 0; i < n; ++i)
            {
                l[i] = soft(l[i]);
                r[i] = soft(r[i]);
            }
        }
        for (uint32_t i = 0; blendLeft_ && i < n; ++i)
        {
            const float t = float(--blendLeft_) * blendStep_;
            const float weight = t * t * (3.f - 2.f * t);
            l[i] += (blendFrom_ - l[i]) * weight;
            r[i] += (st.blendRight - r[i]) * weight;
        }
        previous_ = l[n - 1];
        st.lastRight = r[n - 1];
        if (left == right)
            for (uint32_t i = 0; i < n; ++i)
                left[pos + i] = .5f * (l[i] + r[i]);
        else if (! direct)
            for (uint32_t i = 0; i < n; ++i)
            {
                left[pos + i] = l[i];
                right[pos + i] = r[i];
            }
        pos += n;
        if (v.stage == kEnvOff)
        {
            endVoice(sounding_, time + pos - 1, out);
            std::fill(left + pos, left + frames, 0.f);
            if (left != right)
                std::fill(right + pos, right + frames, 0.f);
            sources_.advance(frames - pos);
            level_.advance(frames - pos);
            advanceControls(frames - pos);
            previous_ = st.lastRight = 0;
            blendLeft_ = 0;
            st.running = false;
            return;
        }
        warp_.low = w.low;
        warp_.mid = w.mid;
        warp_.high = w.high;
    }
}
} // namespace kerf
