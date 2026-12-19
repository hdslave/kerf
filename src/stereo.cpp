// SPDX-License-Identifier: MIT
// A single note, with optional stereo oscillator stacks and two filters.
// Keep stereo state and per-tick modulation off the mono render path.
#include "synth.h"
#include "units.h"
#include "wave_core.h"

namespace kerf
{
void StereoState::refresh()
{
    static_assert(kSynthParamCount < sizeof(param) / sizeof(float));
    count = 0;
    used = 0;
    for (uint32_t i = kRoute1Source; i <= kRoute8Source; i += 3)
    {
        const int src = int(param[i]), dst = int(param[i + 1]);
        const float amount = param[i + 2] * param[kModScale];
        if (src && dst && amount)
        {
            routes[count++] = {src, dst, amount};
            used |= 1u << src;
        }
    }
    enabled = count || (param[kUni1Count] > 1 && param[kUni1Blend]) ||
              (param[kUni2Count] > 1 && param[kUni2Blend]) || param[kUni1Pan] || param[kUni2Pan] ||
              param[kFilterA] || param[kADrive] || param[kAFm] || param[kAWet] != 1 ||
              (param[kFilterB] && param[kBWet]);
    if (!enabled)
        running = false;
    if (!count)
        std::fill_n(mod, dstCount, 0.f);
}

void FilterMemory::clear()
{
    std::fill_n(z, 6, 0.f);
    write = valid = 0; // old delay samples stay unread until overwritten
}

void FilterPair::select(int next)
{
    if (model == next)
        return;
    model = next;
    ch[0].clear();
    ch[1].clear();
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

struct Pair { float l, r; };

void startNote(StereoState& st, const Voice& v)
{
    for (auto& stack : st.stack)
        stack.count = 0;
    for (auto& filter : st.filter)
        filter.model = -1;
    st.s1 = v.s1;
    st.s2 = v.s2;
    st.seed = v.rng ^ 0x517cc1b7u;
    st.seed = stepRng(st.seed);
    st.random = phaseUnit(st.seed) * 2.f - 1.f;
    st.wide = false;
    for (int i = 0; i < 3; ++i)
    {
        st.phase[i] = 0;
        st.seed = stepRng(st.seed);
        st.held[i] = 2.f * phaseUnit(st.seed) - 1.f;
    }
    for (auto& e : st.env)
        e = {};
    std::fill_n(st.mod, dstCount, 0.f);
}

// Additional layers come in detuned pairs. With an even count the last
// layer completes the outer pair with the main oscillator.
void prepareStack(Stack& s, int which, const StereoState& st, WarpOsc& main, uint32_t basePhase,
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
    const bool tune = reset || step != s.centerStep || (n > 1 && spread != s.spread) ||
                      (n % 2 == 0 && blend != s.balance);
    const bool mix = reset || blend != s.balance || pan != s.pan || width != s.width;
    const WarpOsc& old = s.layer[0].wave;
    const bool waveChanged = main.wave != old.wave || main.morph != old.morph || main.mode != old.mode ||
                             (main.morph != 1.f && main.base != old.base) ||
                             (main.morph && main.shape != old.shape) || (main.mode && main.amount != old.amount);
    const bool retune = tune || waveChanged || (tick && main.mode == kWarpSync && pw != s.pulse);
    if (!retune && !mix)
        return;
    const float side = blend / n;
    const float center = 1.f - (n - 1) * side;
    const int half = std::max(1, n / 2);
    for (int i = 0; i < n; ++i)
    {
        auto& layer = s.layer[i];
        const float position = i == 0 ? (n % 2 ? 0.f : -1.f) :
            (i == n - 1 && n % 2 == 0 ? 1.f : (i % 2 ? -1.f : 1.f) * ((i + 1) / 2) / half);
        if (reset)
        {
            layer.phase = basePhase + phaseOf(p[4] * (float(i) / n));
            layer.wave.lastPhase = i ? 0 : main.lastPhase;
        }
        if (tune)
        {
            // Maximum detune is one semitone. For even counts the unmatched
            // side and the louder centre must balance at partial blend.
            const float pitch = i == 0 ? position * (side / center) : position;
            layer.step = pitch ? warpStep(phaseUnit(step) * warpExp2(pitch * spread / 12.f)) : step;
        }
        if (mix)
        {
            const float weight = i ? side : center;
            const float diff = side * position * width;
            layer.left = (weight - diff) * (1.f - std::max(0.f, pan));
            layer.right = (weight + diff) * (1.f + std::min(0.f, pan));
        }
        if (!retune)
            continue;
        const uint32_t last = layer.wave.lastPhase;
        layer.wave = main;
        layer.wave.lastPhase = last;
        if (main.mode)
            tuneWarp(layer.wave, main.wave, layer.step, pw);
    }
    if (retune)
        s.pulse = pw;
    s.count = n;
    s.phaseSpread = p[4];
    s.centerStep = step;
    s.spread = spread;
    s.balance = blend;
    s.width = width;
    s.pan = pan;
}

// All side layers follow the opposite central oscillator for FM. This
// keeps the feedback pair well-defined even with unequal stack sizes.
void stackRun(Stack& stack, float* center, const float* other, Pair* out, uint32_t n,
              uint32_t pw, const uint32_t* widths)
{
    float extra[kControlFrames];
    for (int i = 0; i < stack.count; ++i)
    {
        auto& layer = stack.layer[i];
        if (i)
            renderLayer(layer.wave, layer.phase, layer.step, pw, other, extra, n, widths);
        layer.phase += layer.step * n;
        uint32_t j = 0;
#if defined(__arm__) && defined(__ARM_NEON) && !defined(__aarch64__)
        // Two adjacent stereo frames per vector. Keep VMUL and VADD
        // separate to match the ordered scalar accumulation.
        const float32x4_t weights = {layer.left, layer.right, layer.left, layer.right};
        const float* signal = i ? extra : center;
        static_assert(sizeof(Pair) == sizeof(float) * 2);
        for (; j + 2 <= n; j += 2)
        {
            const float32x2_t pair = vld1_f32(signal + j);
            const float32x2x2_t dup = vzip_f32(pair, pair);
            float32x4_t v = vmulq_f32(vcombine_f32(dup.val[0], dup.val[1]), weights);
            if (i)
            {
                float32x4_t prior;
                std::memcpy(&prior, out + j, sizeof prior);
                v = vaddq_f32(prior, v);
            }
            std::memcpy(out + j, &v, sizeof v);
        }
#endif
        for (; j < n; ++j)
        {
            if (!i)
                out[j] = {center[j] * layer.left, center[j] * layer.right};
            else
            {
                out[j].l += extra[j] * layer.left;
                out[j].r += extra[j] * layer.right;
            }
        }
    }
}

void layers(StereoState& st, Voice& v, WarpVoice& w, Pair* one, Pair* two, float* a, uint32_t n,
            uint32_t pw, const uint32_t* widths)
{
    float b[kControlFrames + 1];
    b[0] = w.osc[1].last;
    auto& l = st.stack[0].layer[0];
    auto& r = st.stack[1].layer[0];
    l.phase = v.phase1;
    r.phase = v.phase2;
    if (l.wave.mode == kWarpFm && r.wave.mode == kWarpFm)
    {
        for (uint32_t j = 0; j < n; ++j)
        {
            const auto width = widths ? widths[j] : pw;
            a[j] = warpedOsc(l.wave, l.wave.wave, l.phase + j * l.step, l.step, width, b[j]);
            b[j + 1] = warpedOsc(r.wave, r.wave.wave, r.phase + j * r.step, r.step, width, a[j]);
        }
    }
    else if (l.wave.mode == kWarpFm)
    {
        renderLayer(r.wave, r.phase, r.step, pw, nullptr, b + 1, n, widths);
        renderLayer(l.wave, l.phase, l.step, pw, b, a, n, widths);
    }
    else
    {
        renderLayer(l.wave, l.phase, l.step, pw, nullptr, a, n, widths);
        renderLayer(r.wave, r.phase, r.step, pw, a, b + 1, n, widths);
    }
    stackRun(st.stack[0], a, b, one, n, pw, widths);
    stackRun(st.stack[1], b + 1, a, two, n, pw, widths);
    w.osc[0].last = a[n - 1];
    w.osc[1].last = b[n];
    v.phase1 = l.phase;
    v.phase2 = r.phase;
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

void modulate(StereoState& st, const Voice& v, const VoiceId& id, float pressure, float sr)
{
    float values[srcCount] = {0.f, id.velocity, (id.key - 60.f) / 60.f, unit(pressure + id.pressure),
                              st.param[kWheel], st.random, v.amp, v.filterKeep ? v.filterDecay : v.amp};
    values[srcLfo1] = 4.f * std::fabs(v.lfoPhase - .5f) - 1.f;
    for (int i = 0; i < 2; ++i)
        if (st.used & (1u << (srcEnv2 + i)))
            values[srcEnv2 + i] = envelopeTick(st.env[i], st.param + kEnv2Delay + 6 * i, v.stage >= kEnvRelease, sr);
    for (int i = 0; i < 3; ++i)
        if (st.used & (1u << (srcLfo2 + i)))
            values[srcLfo2 + i] = lfoTick(st, i, sr);
    for (int i = 0; i < 4; ++i)
        values[srcMacro1 + i] = st.param[kMacro1 + i];
    std::fill_n(st.mod, dstCount, 0.f);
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

enum Model { classic, ladder12, ladder24, diode, combPlus, combMinus, formant, phaser };

inline float saturate(float x)
{
    x = std::clamp(x, -3.f, 3.f);
    const float square = x * x;
    return x * (27.f + square) / (27.f + 9.f * square);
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

void tuneFilters(StereoState& st, Voice& v, float sr, bool tick)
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
            v.s1 = v.s2 = st.s1 = st.s2 = 0.f;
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

inline float comb(FilterMemory& h, float x, float delay, float feedback)
{
    constexpr unsigned mask = FilterMemory::size - 1;
    static_assert((mask & (mask + 1)) == 0);
    const float time = std::clamp(delay, 2.f, float(mask - 1));
    const auto d = uint32_t(time);
    const float t = time - d;
    const float a = d <= h.valid ? h.line[(h.write - d) & mask] : 0.f;
    const float b = d < h.valid ? h.line[(h.write - d - 1) & mask] : 0.f;
    const float echo = a + (b - a) * t;
    h.line[h.write] = std::clamp(x + echo * feedback, -3.f, 3.f);
    h.write = (h.write + 1) & mask;
    h.valid = std::min(h.valid + 1, mask);
    return .65f * (x + (feedback > 0 ? echo : -echo));
}

// Solve the instantaneous feedback of cascaded trapezoidal one-poles.
// The diode variant uses asymmetric saturation inside the four stages.
template<int N, bool nonlinear = false>
inline float ladder(float* z, float x, float g, float resonance)
{
    const float a = g / (1.f + g);
    const float feedback = (N == 2 ? 1.95f : 3.85f) * resonance;
    float history = z[0], direct = a;
    for (int i = 1; i < N; ++i)
    {
        history = a * history + z[i];
        direct *= a;
    }
    x = (x * (1.f + feedback * .4f) - feedback * (1.f - a) * history) / (1.f + feedback * direct);
    x = saturate(x);
    for (int i = 0; i < N; ++i)
    {
        if constexpr (nonlinear)
        {
            const float v = std::clamp(x, -1.5f, 1.5f);
            x = v * (1.f - v * (.085f + .13f * v));
        }
        const float delta = (x - z[i]) * a;
        x = z[i] + delta;
        z[i] = x + delta;
    }
    return x;
}

inline float svf(float x, float* z, float g, float k, int mode)
{
    const float a1 = 1.f / (1.f + g * (g + k));
    const float a2 = a1 * g;
    return filterOut(x, z[0], z[1], a1, a2, g * a2, k, mode == 0, mode == 1, mode == 2, mode == 3);
}

float modelSample(FilterMemory& h, const FilterPair& filter, int model, float x, float ratio)
{
    const float g = std::clamp(filter.g * ratio, .0001f, 6.31f);
    const float q = filter.q;
    auto* z = h.z;
    switch (model)
    {
    case ladder12: return ladder<2>(z, x, g, q);
    case ladder24: return ladder<4>(z, x, g, q);
    case diode: return ladder<4, true>(z, x, g, q);
    case combPlus:
    case combMinus:
        return comb(h, x, filter.delay / ratio, (model == combPlus ? 1.f : -1.f) * (.12f + .82f * q));
    case formant:
    {
        const float k = .42f - .31f * q;
        const float low = svf(x, z, g, k, 1);
        const float high = svf(x, z + 2, std::min(6.31f, 2.38f * g), k * 1.15f, 1);
        return (low + .66f * high) * (.24f + .58f * k);
    }
    case phaser:
    {
        const float a = (g - 1.f) / (g + 1.f);
        float y = x + .74f * q * std::clamp(z[4], -1.f, 1.f);
        for (int i = 0; i < 4; ++i)
        {
            const float v = a * y + z[i];
            z[i] = y - a * v;
            y = v;
        }
        z[4] = y;
        return .5f * (x + y);
    }
    default: // B's first four choices
        return svf(x, z, g, 1.7f / (1.f + 14.f * q), filter.model - 1);
    }
}

inline float filterDrive(float x, float drive)
{
    return drive ? saturate(x * (1.f + 8.f * drive)) : x;
}

Pair filterSample(StereoState& st, Voice& v, const Frame& f, Pair input, float osc)
{
    auto& a = st.filter[0];
    auto& b = st.filter[1];
    const float ratio = a.fm ? std::clamp(1.f + a.fm * osc * 1.8f, .08f, 3.f) : 1.f;
    auto channel = [&](float x, int i, float& s1, float& s2) {
        const float in = filterDrive(x, a.drive);
        float y;
        if (a.model)
            y = modelSample(a.ch[i], a, a.model, in, ratio);
        else if (a.fm)
        {
            const float g = std::clamp(a.g * ratio, .0001f, 6.31f);
            const float a1 = 1.f / (1.f + g * (g + v.k));
            y = filterOut(in, s1, s2, a1, a1 * g, a1 * g * g, v.k, f.mLp, f.mBp, f.mHp, f.mNotch);
        }
        else
            y = filterOut(in, s1, s2, v.a1, v.a2, v.a3, v.k, f.mLp, f.mBp, f.mHp, f.mNotch);
        if (a.mix != 1.f)
            y = x + a.mix * (y - x);
        if (b.model && b.mix)
        {
            const float feed = st.param[kRouting] ? x : y;
            const float second = modelSample(b.ch[i], b, b.model - 4, filterDrive(feed, b.drive), 1.f);
            y += b.mix * (second - y);
        }
        return y;
    };
    const float l = channel(input.l, 0, v.s1, v.s2);
    return {l, st.wide ? channel(input.r, 1, st.s1, st.s2) : l};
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
            advanceControls(1);
        if (st.count && (tick || (fresh && !pos)))
            modulate(st, v, sounding_, channels_[sounding_.channel].pressure, sr);
        const float* m = st.mod;
        Frame f = prepared_.frame;
        f.cutoffHz = cutoffHz(cutoff_.value());
        f.resonance = unit(resonance_.value() + m[dstRes]);
        f.detune = std::clamp(detune_.value() + 12.f * m[dstDetune], -12.f, 12.f);
        f.bend += 12.f * m[dstPitch];
        f.filtEnv = bipolar(filtEnv_.value() + m[dstFilterEnv]);
        f.keyTrack = unit(keyTrack_.value() + m[dstTrack]);
        f.lfoInc = lfoInc_ * scaleBy(4.f * m[dstRate1]);
        f.lfoPitch = std::clamp(lfoPitch_.value() + 2.f * m[dstLfoPitch], 0.f, 2.f);
        f.lfoFilter = std::clamp(lfoFilter_.value() + 4.f * m[dstLfoFilter], 0.f, 4.f);
        f.attackStep = attackStep_;
        f.decayStep = decayStep_;
        f.sustain = sustain_;
        f.glideCoeff = glideCoeff_;
        f.mLp = mode_ == 0;
        f.mBp = mode_ == 1;
        f.mHp = mode_ == 2;
        f.mNotch = mode_ == 3;
        if (rampsMoving_)
            advanceControls(n - (tick ? 1u : 0u));

        const float trim = scaleBy(2.f * m[dstTrim]);
        auto readSources = [&] {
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
        const bool moving = !sources_.settled();
        if (moving)
            sources_.advance(1);
        readSources();
        WarpVoice w = warp_;
        for (int i = 0; i < 2; ++i)
        {
            auto& o = w.osc[i];
            o.shape = unit(o.shape + m[dstTarget1 + i]);
            o.morph = unit(o.morph + m[dstMorph1 + i]);
            o.amount = unit(o.amount + m[dstWarp1 + i]);
            prepareShape(o, i ? wave2_ : wave1_);
        }
        f.wave1 = w.osc[0].wave;
        f.wave2 = w.osc[1].wave;
        w.subPw = phaseOf(std::clamp(phaseUnit(w.subPw) + m[dstSubWidth] * .375f, .125f, .5f));
        SampleCoeffs c;
        const float drive = featureMix(c, f, w);
        if (tick)
        {
            f.cutoffHz *= scaleBy(5.f * m[dstCut]);
            tuneFrom(f, sounding_, sr, drive, c);
            controlVoice(v, f, c);
            v.until -= n - 1;
        }
        else
            v.until -= n;

        prepareStack(st.stack[0], 0, st, w.osc[0], v.phase1, v.step1, c.pwPhase, tick);
        prepareStack(st.stack[1], 1, st, w.osc[1], v.phase2, v.step2, c.pwPhase, tick);
        // Mono filter histories need only one update. Once the stacks
        // diverge, both channels must continue even when width returns
        // to zero. Comb histories cannot be copied on the audio thread,
        // so keep both current whenever a delay is selected.
        const bool combs = st.param[kFilterA] == combPlus || st.param[kFilterA] == combMinus ||
                           st.param[kFilterB] == combPlus + 4 || st.param[kFilterB] == combMinus + 4;
        const auto spread = [](const Stack& stack) { return stack.pan || (stack.count > 1 && stack.width); };
        if (!st.wide && (combs || spread(st.stack[0]) || spread(st.stack[1])))
        {
            st.s1 = v.s1;
            st.s2 = v.s2;
            for (auto& filter : st.filter)
                std::copy_n(filter.ch[0].z, 6, filter.ch[1].z);
            st.wide = true;
        }
        tuneFilters(st, v, sr, tick);
        uint32_t widths[kControlFrames];
        const bool movingWidth = !sources_.pulse.settled();
        if (movingWidth)
        {
            auto pulse = sources_.pulse;
            widths[0] = c.pwPhase;
            for (uint32_t i = 1; i < n; ++i)
                widths[i] = phaseOf(std::clamp(Sources::pulseWidth(pulse.next()) + .9f * m[dstPulse], .05f, .95f));
        }
        Pair one[kControlFrames], two[kControlFrames];
        float osc[kControlFrames];
        layers(st, v, w, one, two, osc, n, c.pwPhase, movingWidth ? widths : nullptr);
        // Pulse DC is part of its oscillator. Attenuate it with that
        // channel instead of leaking an offset into the opposite side.
        const bool panned = st.stack[0].pan || st.stack[1].pan;
        const float gain = scaleBy(2.f * m[dstLevel]);
        const float pan = m[dstPan];
        const bool plain = !st.filter[0].model && !st.filter[1].model && !st.filter[0].drive &&
                           !st.filter[0].fm && st.filter[0].mix == 1.f;
        for (int i = 0; i < 2; ++i)
        {
            warp_.osc[i].last = w.osc[i].last;
            warp_.osc[i].lastPhase = st.stack[i].layer[0].wave.lastPhase;
        }
        for (uint32_t i = 0; i < n; ++i)
        {
            if (i && moving)
            {
                sources_.advance(1);
                readSources();
                featureMix(c, f, w);
            }
            stepEnvelope(v.stage, v.amp, c.attack, c.decay, c.sustain, v.fall);
            const float sub = subSample(w, v.phaseSub, v.stepSub, c.gainSub);
            v.phaseSub += v.stepSub;
            v.rng = stepRng(v.rng);
            const float noise = coloured(w, float(v.rng >> 8) * (2.f / 16777216.f)) * c.noiseDrive;
            Pair bias{c.biasPre, c.biasPre};
            if (panned)
            {
                const float dc = 2.f * phaseUnit(c.pwPhase) - 1.f;
                auto offset = [&](int i, float g) {
                    const auto& o = w.osc[i];
                    return g * dc * (o.wave == 1 ? 1.f : o.wave == kMorphWave ? o.square : 0.f);
                };
                const float a = offset(0, c.gain1), b = offset(1, c.gain2);
                const float p = st.stack[0].pan, q = st.stack[1].pan;
                bias.l = -c.noiseDrive - (1.f - std::max(0.f, p)) * a - (1.f - std::max(0.f, q)) * b;
                bias.r = -c.noiseDrive - (1.f + std::min(0.f, p)) * a - (1.f + std::min(0.f, q)) * b;
            }
            auto driveSample = [&](float a, float b, float correction) {
                return warmDriven(((a * c.gain1 + b * c.gain2) + (sub + correction)) + noise, c.curve, c.limit);
            };
            const float l = driveSample(one[i].l, two[i].l, bias.l);
            const Pair in{l, st.wide ? driveSample(one[i].r, two[i].r, bias.r) : l};
            glideVoice(v);
            glideBoost(v.boost, v.boostT);
            Pair y;
            if (plain)
            {
                auto original = [&](float input, float& s1, float& s2) {
                    return filterOut(input, s1, s2, v.a1, v.a2, v.a3, v.k, f.mLp, f.mBp, f.mHp, f.mNotch);
                };
                y.l = original(in.l, v.s1, v.s2);
                y.r = st.wide ? original(in.r, st.s1, st.s2) : y.l;
            }
            else
                y = filterSample(st, v, f, in, osc[i]);
            const float g = v.amp * (v.boost * v.gain) * level_.next() * gain;
            y.l = soft(y.l * g * (1.f - std::max(0.f, pan)));
            y.r = soft(y.r * g * (1.f + std::min(0.f, pan)));
            if (blendLeft_)
            {
                const float t = float(--blendLeft_) * blendStep_;
                const float weight = t * t * (3.f - 2.f * t);
                y.l += (blendFrom_ - y.l) * weight;
                y.r += (st.blendRight - y.r) * weight;
            }
            if (left == right)
                left[pos] = .5f * (y.l + y.r);
            else
            {
                left[pos] = y.l;
                right[pos] = y.r;
            }
            previous_ = y.l;
            st.lastRight = y.r;
            ++pos;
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
        }
        warp_.low = w.low;
        warp_.mid = w.mid;
        warp_.high = w.high;
    }
}
} // namespace kerf
