// SPDX-License-Identifier: MIT
//
// One voice. Block splits must not change the signal, and one shared control frame must match a frame repeated per sample.
#include "engine.h"
#include "units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace
{

void enableFlushToZero()
{
#if defined(__aarch64__)
    uint64_t fpcr;
    asm volatile("mrs %0, fpcr" : "=r"(fpcr));
    fpcr |= (1ull << 24) | (1ull << 25);
    asm volatile("msr fpcr, %0" :: "r"(fpcr));
#elif defined(__arm__)
    uint32_t fpscr;
    asm volatile("vmrs %0, fpscr" : "=r"(fpscr));
    fpscr |= (1u << 24) | (1u << 25);
    asm volatile("vmsr fpscr, %0" :: "r"(fpscr));
#else
    (void)0;
#endif
}

kerf::Frame musical(int wave1, int wave2)
{
    kerf::Frame f;
    f.cutoffHz = 1200.f;
    f.resonance = 0.35f;
    f.mix1 = 0.85f;
    f.mix2 = 0.45f;
    f.mixSub = 0.2f;
    f.mixNoise = 0.05f;
    f.driveGain = 0.4f;
    f.pw = 0.32f;
    f.detune = 0.15f;
    f.filtEnv = 0.4f;
    f.keyTrack = 0.5f;
    f.lfoInc = 0.0002f;
    f.lfoPitch = 0.25f;
    f.lfoFilter = 0.4f;
    f.attackStep = 0.02f;
    f.decayStep = 0.004f;
    f.sustain = 0.55f;
    f.glideCoeff = 0.08f;
    f.wave1 = wave1;
    f.wave2 = wave2;
    f.mLp = 1.f;
    return f;
}

void prime(kerf::Voice& v, kerf::VoiceId& id, int key, float velocity, uint32_t stage, float amp)
{
    v = {};
    v.stage = stage;
    v.amp = amp;
    v.until = 0;
    v.rng = 0x1234u + static_cast<uint32_t>(key);
    v.currentSemi = static_cast<float>(key - 69);
    v.a1 = 1.f;
    v.k = 1.7f;
    v.boost = v.boostT = 1.f;
    v.phase2 = kerf::phaseOf(0.37f);
    v.fall = stage == kerf::kEnvRelease || stage == kerf::kEnvChoke ? 0.03f : 0.f;
    id = {};
    id.key = static_cast<int16_t>(key);
    id.velocity = velocity;
    id.noteId = key;
}

struct Rendered
{
    std::vector<float> left, right;
    kerf::Voice voice{};
    uint32_t ends = 0;
};

Rendered run(kerf::Kernel kernel, const kerf::Voice& start, const kerf::VoiceId& id, const kerf::Frame* frames, uint32_t n,
             const uint32_t* cuts, uint32_t ncuts)
{
    Rendered out;
    out.left.assign(n, 0.f);
    out.right.assign(n, 0.f);
    out.voice = start;
    uint32_t at = 0;
    for (uint32_t c = 0; c < ncuts; ++c)
    {
        const uint32_t next = cuts[c];
        kerf::EndEvent ends[4];
        uint32_t count = 0;
        kerf::renderVoice(kernel, out.voice, id, true, frames + at, next - at, 44100.f, out.left.data() + at,
                          out.right.data() + at, ends, &count);
        out.ends += count;
        at = next;
    }
    return out;
}

bool sameVoice(const kerf::Voice& a, const kerf::Voice& b)
{
    // Compare every field through the last lifecycle counter.
    constexpr size_t used = offsetof(kerf::Voice, stage) + sizeof(kerf::Voice::stage);
    return std::memcmp(&a, &b, used) == 0;
}

bool sameBits(const std::vector<float>& a, const std::vector<float>& b, const char* what)
{
    if (a.size() != b.size())
    {
        std::fprintf(stderr, "%s: length %zu vs %zu\n", what, a.size(), b.size());
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i)
    {
        uint32_t ba, bb;
        std::memcpy(&ba, &a[i], 4);
        std::memcpy(&bb, &b[i], 4);
        if (ba != bb)
        {
            std::fprintf(stderr, "%s: sample %zu %a vs %a\n", what, i, a[i], b[i]);
            return false;
        }
    }
    return true;
}

bool scenario(const char* name, int wave1, int wave2, bool releasing)
{
    kerf::Voice voice{};
    kerf::VoiceId id{};
    prime(voice, id, 60, 0.8f, releasing ? kerf::kEnvRelease : kerf::kEnvAttack, releasing ? 0.4f : 0.f);
    constexpr uint32_t n = 128;
    kerf::Frame frames[n];
    for (uint32_t i = 0; i < n; ++i)
    {
        frames[i] = musical(wave1, wave2);
        frames[i].cutoffHz = 400.f + static_cast<float>(i);
        frames[i].bend = (i > 60) ? 0.5f : 0.f;
    }
    const uint32_t whole[] = {n};
    uint32_t each[n];
    for (uint32_t i = 0; i < n; ++i)
        each[i] = i + 1;
    const uint32_t mixed[] = {1, 2, 3, 7, 8, 16, 17, 37, 64, 65, 96, 127, 128};

    const kerf::Kernel kernels[] = {kerf::Kernel::Scalar, kerf::Kernel::Neon};
    const int kernelCount = kerf::neonCompiled() ? 2 : 1;
    bool ok = true;
    Rendered reference{};
    for (int k = 0; k < kernelCount; ++k)
    {
        const auto kernel = kernels[k];
        const char* tag = kernel == kerf::Kernel::Neon ? "neon" : "scalar";
        Rendered block = run(kernel, voice, id, frames, n, whole, 1);
        Rendered split = run(kernel, voice, id, frames, n, each, n);
        Rendered odd = run(kernel, voice, id, frames, n, mixed, sizeof mixed / sizeof mixed[0]);
        char buf[96];
        std::snprintf(buf, sizeof buf, "%s %s 1-frame", name, tag);
        ok = sameBits(block.left, split.left, buf) && ok;
        ok = sameBits(block.right, split.right, buf) && ok;
        if (! sameVoice(block.voice, split.voice))
        {
            std::fprintf(stderr, "%s: voice state diverged\n", buf);
            ok = false;
        }
        std::snprintf(buf, sizeof buf, "%s %s mixed cuts", name, tag);
        ok = sameBits(block.left, odd.left, buf) && ok;
        ok = sameBits(block.right, odd.right, buf) && ok;
        if (block.ends != split.ends || block.ends != odd.ends)
        {
            std::fprintf(stderr, "%s %s: end count %u vs %u vs %u\n", name, tag, block.ends, split.ends, odd.ends);
            ok = false;
        }
        if (k == 0)
            reference = std::move(block);
        else
        {
            std::snprintf(buf, sizeof buf, "%s neon vs scalar", name);
            ok = sameBits(reference.left, block.left, buf) && ok;
            ok = sameBits(reference.right, block.right, buf) && ok;
            if (! sameVoice(reference.voice, block.voice))
            {
                std::fprintf(stderr, "%s: voice state diverged\n", buf);
                ok = false;
            }
        }
    }
    return ok;
}

uint32_t checksum(const std::vector<float>& s)
{
    uint32_t h = 2166136261u;
    for (float v : s)
    {
        uint32_t b;
        std::memcpy(&b, &v, 4);
        h ^= b;
        h *= 16777619u;
    }
    return h;
}

extern "C" __attribute__((noinline)) void kerf_bench_begin()
{
    asm volatile("");
}
extern "C" __attribute__((noinline)) void kerf_bench_end()
{
    asm volatile("");
}

void bench(int blocks)
{
    kerf::Voice voice{};
    kerf::VoiceId id{};
    prime(voice, id, 48, 0.9f, kerf::kEnvAttack, 0.f);
    constexpr uint32_t n = 64;
    kerf::Frame frames[n];
    for (uint32_t i = 0; i < n; ++i)
    {
        frames[i] = musical(1, 1);
        frames[i].mixSub = 0.2f;
        frames[i].driveGain = 1.f;
    }
    std::vector<float> left(n), right(n);
    uint32_t hash = 0;
    for (int b = 0; b < blocks; ++b)
    {
        std::fill(left.begin(), left.end(), 0.f);
        std::fill(right.begin(), right.end(), 0.f);
        kerf_bench_begin();
        kerf::renderVoice(kerf::nativeKernel(), voice, id, false, frames, n, 44100.f, left.data(), right.data(), nullptr,
                          nullptr, 0);
        kerf_bench_end();
        hash ^= checksum(left) + checksum(right);
    }
    std::printf("bench blocks %d hash %08x\n", blocks, hash);
}

} // namespace

int main(int argc, char** argv)
{
    enableFlushToZero();
    if (argc > 1 && (std::strcmp(argv[1], "--bench") == 0 || std::strcmp(argv[1], "--lite") == 0 ||
                     std::strcmp(argv[1], "--once") == 0))
    {
        const int blocks = (argc > 2) ? std::atoi(argv[2]) : (std::strcmp(argv[1], "--bench") == 0 ? 200 : 1);
        bench(blocks);
        return 0;
    }
    bool ok = true;
    // Keep the fast logarithmic knob conversions identical at binary32 precision.
    for (int i = 0; i <= 8192; ++i)
    {
        const float v = static_cast<float>(i) / 8192.f;
        const double db = -48. + 54. * v;
        const double x = -6. + 13. * v;
        float expValue;
        const bool direct = kerf::units::controlExp(x, 1., expValue);
        if ((direct && expValue != static_cast<float>(std::exp(x))) ||
            kerf::units::cutoffHz(v) != static_cast<float>(kerf::units::hz(v)) ||
            kerf::units::gain(db) != static_cast<float>(std::pow(10., db / 20.)))
        {
            std::fprintf(stderr, "control conversion drift at step %d\n", i);
            ok = false;
            break;
        }
    }
    // A 10 ms resonance ramp at 44.1 kHz finishes between retunes. The uniform
    // square kernel must use the last latched boost until the next voice tick.
    {
        constexpr uint32_t ramp = 441, n = 512;
        kerf::Voice voice{};
        kerf::VoiceId id{};
        prime(voice, id, 48, .9f, kerf::kEnvSustain, .55f);
        kerf::Frame frames[n];
        for (uint32_t i = 0; i < n; ++i)
        {
            frames[i] = musical(1, 1);
            frames[i].resonance = .2f + .65f * (std::min(i + 1, ramp) / float(ramp));
        }
        const uint32_t cuts[] = {ramp, n};
        auto ref = run(kerf::Kernel::Scalar, voice, id, frames, n, cuts, 2);
        auto shared = run(kerf::nativeKernel(), voice, id, frames, ramp, cuts, 1);
        shared.left.resize(n);
        shared.right.resize(n);
        kerf::renderVoice(kerf::nativeKernel(), shared.voice, id, false, frames + ramp, n - ramp, 44100.f,
                          shared.left.data() + ramp, shared.right.data() + ramp, nullptr, nullptr, 0);
        ok = sameBits(ref.left, shared.left, "resonance ramp") && sameBits(ref.right, shared.right, "resonance ramp")
             && sameVoice(ref.voice, shared.voice) && ok;
    }
    auto checkUniform = [&](const char* label, int w1, int w2, int mode, uint32_t stage, float amp) {
        kerf::Voice voice{};
        kerf::VoiceId id{};
        prime(voice, id, 48, 0.9f, stage, amp);
        constexpr uint32_t n = 128;
        kerf::Frame frames[n];
        for (uint32_t i = 0; i < n; ++i)
        {
            frames[i] = musical(w1, w2);
            frames[i].mLp = mode == 0 ? 1.f : 0.f;
            frames[i].mBp = mode == 1 ? 1.f : 0.f;
            frames[i].mHp = mode == 2 ? 1.f : 0.f;
            frames[i].mNotch = mode == 3 ? 1.f : 0.f;
        }
        const uint32_t whole[] = {n};
        Rendered per = run(kerf::nativeKernel(), voice, id, frames, n, whole, 1);
        kerf::Voice again = voice;
        std::vector<float> left(n, 0.f), right(n, 0.f);
        kerf::EndEvent ends[4];
        uint32_t endCount = 0;
        kerf::renderVoice(kerf::nativeKernel(), again, id, true, frames, n, 44100.f, left.data(), right.data(), ends,
                          &endCount, 0);
        ok = sameBits(per.left, left, label) && ok;
        ok = sameBits(per.right, right, label) && ok;
        if (per.ends != endCount)
        {
            std::fprintf(stderr, "%s: end count %u vs %u\n", label, per.ends, endCount);
            ok = false;
        }
        if (! sameVoice(per.voice, again))
        {
            std::fprintf(stderr, "%s: voice state diverged\n", label);
            ok = false;
        }
    };
    checkUniform("uniform square lp attack", 1, 1, 0, kerf::kEnvAttack, 0.f);
    checkUniform("uniform square lp decay", 1, 1, 0, kerf::kEnvDecay, 0.95f);
    checkUniform("uniform square lp sustain", 1, 1, 0, kerf::kEnvSustain, 0.55f);
    checkUniform("uniform square lp release", 1, 1, 0, kerf::kEnvRelease, 0.0005f);
    checkUniform("uniform saw lp", 0, 0, 0, kerf::kEnvAttack, 0.f);
    checkUniform("uniform tri-saw lp", 2, 0, 0, kerf::kEnvSustain, 0.55f);
    checkUniform("uniform square bp", 1, 1, 1, kerf::kEnvSustain, 0.55f);
    checkUniform("uniform saw hp", 0, 1, 2, kerf::kEnvRelease, 0.0005f);
    checkUniform("uniform tri notch", 2, 2, 3, kerf::kEnvDecay, 0.95f);
    // Reuse the actual prepared block across callbacks. A partial first
    // span can expire before a tuning tick. Changes during that gap must
    // reach the next tick, and the LFO must stay in phase while inaudible.
    for (int wave : {0, 1, 2})
        for (auto [amount, changeMode] : {std::pair{0.f, false}, std::pair{.6f, false},
                                         std::pair{0.f, true}, std::pair{.6f, true}})
        {
            kerf::Voice held{};
            kerf::VoiceId id{};
            prime(held, id, 57, .9f, kerf::kEnvSustain, .55f);
            if (changeMode)
                held.lfoPhase = .994f; // wrap within the first block of parked sustain
            kerf::Voice reference = held;
            kerf::Prepared block{};
            auto& f = block.frame;
            f = musical(wave, wave);
            f.glideCoeff = f.lfoPitch = f.lfoFilter = f.detune = 0;
            f.filtEnv = amount;
            f.osc2Ratio = 1.25f;
            f.subRatio = 1.5f;
            for (unsigned part = 0; part < 18; ++part)
            {
                if (part == 5 || part == 6 || part == 13)
                {
                    f.bend = part == 5 ? 4.f : -3.f;
                    f.lfoFilter = part == 13 ? .28f : 0.f;
                    f.cutoffHz += 300.f;
                    block.valid = false;
                }
                // Exercise the other filter kernel across a partial final period.
                if (changeMode && part == 6)
                {
                    f.mLp = 0.f;
                    f.mBp = 1.f;
                }
                if (part == 10)
                {
                    held.stage = reference.stage = kerf::kEnvRelease;
                    held.fall = reference.fall = .001f;
                }
                const unsigned n = part == 4 ? 7 : part == 5 ? 2 : changeMode && part == 8 ? 37 : 64;
                std::vector<float> actual(n, 123.f), expected(n);
                std::vector<kerf::Frame> frames(n, f);
                kerf::renderPrepared(held, id, block, n, 44100.f, actual.data(), nullptr, nullptr);
                block.valid = true;
                kerf::renderVoice(kerf::Kernel::Scalar, reference, id, false, frames.data(), n, 44100.f,
                                  expected.data(), expected.data(), nullptr, nullptr, 1);
                if (! sameBits(actual, expected, "prepared tuning") || ! sameVoice(held, reference))
                {
                    std::fprintf(stderr, "prepared tuning diverged at wave %d, mode change %d, part %u\n",
                                 wave, changeMode, part);
                    ok = false;
                    break;
                }
            }
        }
    // A retune skip must re-sync on the first retune of a new-coefficients call: uniform-stride calls with a
    // pitch-bend step between them have to match per-sample frames bit for bit, at every block size. The
    // static scene (no glide, LFO amounts at zero) is the one that takes the skip on AArch32.
    auto checkBendStep = [&](const char* label, int w1, int w2, int mode, uint32_t span,
                             float pitch = 0.f, float filterKeep = 0.f) {
        kerf::Voice voice{};
        kerf::VoiceId id{};
        prime(voice, id, 48, 0.9f, kerf::kEnvSustain, 0.55f);
        voice.pitchOffset = pitch;
        voice.pitchKeep = 0.75f;
        voice.filterKeep = filterKeep;
        voice.filterDecay = filterKeep > 0.f ? 1.f : 0.f;
        kerf::Frame before = musical(w1, w2);
        before.glideCoeff = 0.f;
        before.lfoPitch = 0.f;
        before.lfoFilter = 0.f;
        before.bend = 0.f;
        before.mLp = mode == 0 ? 1.f : 0.f;
        before.mBp = mode == 1 ? 1.f : 0.f;
        before.mHp = mode == 2 ? 1.f : 0.f;
        before.mNotch = mode == 3 ? 1.f : 0.f;
        kerf::Frame after = before;
        after.bend = 2.f;
        // Enough blocks a side (boost snaps after ~55 frames) that boost and gains settle into the sustain
        // kernels well before the step, so the second half takes the retune skip (if any) with new coefficients
        // on every block size.
        const int kSide = 64 / static_cast<int>(span) + 2;
        std::vector<kerf::Frame> fb(span, before), fa(span, after);
        kerf::Voice vu = voice, vp = voice;
        std::vector<float> lu(2 * kSide * span, 0.f), ru(2 * kSide * span, 0.f);
        std::vector<float> lp(2 * kSide * span, 0.f), rp(2 * kSide * span, 0.f);
        for (int b = 0; b < 2 * kSide; ++b)
        {
            const kerf::Frame& f = b < kSide ? before : after;
            const std::vector<kerf::Frame>& fs = b < kSide ? fb : fa;
            kerf::renderVoice(kerf::nativeKernel(), vu, id, false, &f, span, 44100.f, lu.data() + b * span,
                              ru.data() + b * span, nullptr, nullptr, 0);
            kerf::renderVoice(kerf::nativeKernel(), vp, id, false, fs.data(), span, 44100.f, lp.data() + b * span,
                              rp.data() + b * span, nullptr, nullptr, 1);
        }
        ok = sameBits(lu, lp, label) && ok;
        ok = sameBits(ru, rp, label) && ok;
        if (! sameVoice(vu, vp))
        {
            std::fprintf(stderr, "%s: voice state diverged\n", label);
            ok = false;
        }
    };
    checkBendStep("bend square lp 64", 1, 1, 0, 64);
    checkBendStep("bend square lp 37", 1, 1, 0, 37);
    checkBendStep("bend square lp 16", 1, 1, 0, 16);
    checkBendStep("bend square lp 1", 1, 1, 0, 1);
    checkBendStep("bend saw lp 37", 0, 0, 0, 37);
    checkBendStep("bend square bp 37", 1, 1, 1, 37);
    // Even with a parked amp and disconnected LFO, the independent envelopes
    // must advance on every voice tick in both settled render kernels.
    checkBendStep("filter square", 1, 1, 0, 64, 0.f, .94f);
    checkBendStep("filter saw bp", 0, 0, 1, 37, 0.f, .96f);
    checkBendStep("descending square", 1, 1, 0, 64, 24.f);
    checkBendStep("ascending saw", 0, 0, 0, 37, -12.f);
    checkBendStep("descending triangle bp", 2, 0, 1, 64, 7.f);
    // A decay that settles into sustain under static tune must match per-sample frames bit for bit: a retune
    // skip is only valid once the envelope was already parked at the last real retune, never on the call whose
    // amp just arrived there.
    auto checkDecayStatic = [&](const char* label, int w1, int w2, int mode) {
        kerf::Voice voice{};
        kerf::VoiceId id{};
        prime(voice, id, 48, 0.9f, kerf::kEnvDecay, 0.9f);
        kerf::Frame fr = musical(w1, w2);
        fr.glideCoeff = 0.f;
        fr.lfoPitch = 0.f;
        fr.lfoFilter = 0.f;
        fr.mLp = mode == 0 ? 1.f : 0.f;
        fr.mBp = mode == 1 ? 1.f : 0.f;
        fr.mHp = mode == 2 ? 1.f : 0.f;
        fr.mNotch = mode == 3 ? 1.f : 0.f;
        constexpr uint32_t span = 64;
        constexpr int calls = 30; // decay 0.004 reaches sustain around block 22
        std::vector<kerf::Frame> fs(span, fr);
        kerf::Voice vu = voice, vp = voice;
        std::vector<float> lu(calls * span, 0.f), ru(calls * span, 0.f);
        std::vector<float> lp(calls * span, 0.f), rp(calls * span, 0.f);
        for (int b = 0; b < calls; ++b)
        {
            kerf::renderVoice(kerf::nativeKernel(), vu, id, false, &fr, span, 44100.f, lu.data() + b * span,
                              ru.data() + b * span, nullptr, nullptr, 0);
            kerf::renderVoice(kerf::nativeKernel(), vp, id, false, fs.data(), span, 44100.f, lp.data() + b * span,
                              rp.data() + b * span, nullptr, nullptr, 1);
        }
        ok = sameBits(lu, lp, label) && ok;
        ok = sameBits(ru, rp, label) && ok;
        if (! sameVoice(vu, vp))
        {
            std::fprintf(stderr, "%s: voice state diverged\n", label);
            ok = false;
        }
    };
    checkDecayStatic("decay static square lp", 1, 1, 0);
    checkDecayStatic("decay static saw lp", 0, 0, 0);
    checkDecayStatic("decay static square bp", 1, 1, 1);
    ok = scenario("saw", 0, 0, false) && ok;
    ok = scenario("square", 1, 1, false) && ok;
    ok = scenario("triangle", 2, 2, false) && ok;
    ok = scenario("release", 0, 2, true) && ok;

    // Verify sound improvements: PWM PolyBLEP placement, DC-centered narrow pulse, and Triangle PolyBLAMP.
    auto checkPwmAndBlamp = [&]() -> bool {
        bool good = true;
        auto makeCleanFrame = [](int wave, float pw) {
            kerf::Frame f{};
            f.cutoffHz = 20000.f;
            f.resonance = 0.f;
            f.mix1 = 1.f;
            f.mix2 = 0.f;
            f.mixSub = 0.f;
            f.mixNoise = 0.f;
            f.driveGain = 0.f;
            f.pw = pw;
            f.detune = 0.f;
            f.filtEnv = 0.f;
            f.keyTrack = 0.f;
            f.lfoInc = 0.f;
            f.lfoPitch = 0.f;
            f.lfoFilter = 0.f;
            f.attackStep = 1.f;
            f.decayStep = 1.f;
            f.sustain = 1.f;
            f.glideCoeff = 0.f;
            f.wave1 = wave;
            f.wave2 = wave;
            f.mLp = 1.f;
            return f;
        };

        // 1. PWM PolyBLEP placement at pw = 0.25 (A4 = 440 Hz @ 44100 Hz -> ~100.23 samples/cycle):
        //    No phantom glitch near phase = 1 - pw = 0.75 (samples ~70..80 of a steady cycle).
        {
            constexpr uint32_t n = 512;
            kerf::Voice v{};
            kerf::VoiceId id{};
            prime(v, id, 69, 1.f, kerf::kEnvSustain, 1.f);
            v.until = kerf::kSnap;
            kerf::Frame f = makeCleanFrame(1, 0.25f);
            std::vector<float> l(n, 0.f), r(n, 0.f);
            kerf::renderVoice(kerf::nativeKernel(), v, id, true, &f, n, 44100.f, l.data(), r.data(), nullptr, nullptr, 0);
            // Measure max sample-to-sample jump in the low plateau (phase ~0.50..0.90 of cycle 3: samples 350..390).
            float maxPlateauDiff = 0.f;
            for (uint32_t i = 351; i <= 390; ++i)
                maxPlateauDiff = std::max(maxPlateauDiff, std::fabs(l[i] - l[i - 1]));
            if (maxPlateauDiff > 0.01f)
            {
                std::fprintf(stderr, "pwm plateau glitch near 1-pw: max diff %.6f\n", maxPlateauDiff);
                good = false;
            }
        }

        // 2. DC-centered PWM at narrow (0.20) and wide (0.80) pulse widths: in the linear region of warmDriven,
        //    mean over settled cycles is ~0 (uncentered PWM would have ~±0.025 DC offset at mix1=0.1).
        for (float pw : {0.20f, 0.80f})
        {
            constexpr uint32_t n = 4410; // ~44 cycles at 440 Hz
            kerf::Voice v{};
            kerf::VoiceId id{};
            prime(v, id, 69, 1.f, kerf::kEnvSustain, 1.f);
            v.until = kerf::kSnap;
            kerf::Frame f = makeCleanFrame(1, pw);
            f.mix1 = 0.1f;
            std::vector<float> l(n, 0.f), r(n, 0.f);
            kerf::renderVoice(kerf::nativeKernel(), v, id, true, &f, n, 44100.f, l.data(), r.data(), nullptr, nullptr, 0);
            double sum = 0.0;
            constexpr uint32_t start = 400;
            constexpr uint32_t span = 4009;
            for (uint32_t i = start; i < start + span; ++i)
                sum += l[i];
            const double mean = sum / static_cast<double>(span);
            if (std::fabs(mean) > 0.0005)
            {
                std::fprintf(stderr, "pwm dc offset at pw=%.2f: mean=%.6f\n", pw, mean);
                good = false;
            }
        }

        // 3. Triangle PolyBLAMP: high note (C8, ~4186 Hz -> dt ~ 0.095) rounds corners vs low note (A4, dt ~ 0.010).
        {
            constexpr uint32_t n = 512;
            kerf::Frame f = makeCleanFrame(2, 0.5f);
            auto renderTri = [&](int key, kerf::Kernel kernel) {
                kerf::Voice v{};
                kerf::VoiceId id{};
                prime(v, id, key, 1.f, kerf::kEnvSustain, 1.f);
                v.until = kerf::kSnap;
                std::vector<float> l(n, 0.f), r(n, 0.f);
                kerf::renderVoice(kernel, v, id, true, &f, n, 44100.f, l.data(), r.data(), nullptr, nullptr, 0);
                return l;
            };
            std::vector<float> low = renderTri(69, kerf::nativeKernel());
            std::vector<float> high = renderTri(108, kerf::nativeKernel());
            if (kerf::neonCompiled())
            {
                std::vector<float> highScalar = renderTri(108, kerf::Kernel::Scalar);
                good = sameBits(highScalar, high, "high triangle blamp neon vs scalar") && good;
            }
            float lowPeak = 0.f, highPeak = 0.f;
            for (uint32_t i = 64; i < n; ++i)
            {
                lowPeak = std::max(lowPeak, std::fabs(low[i]));
                highPeak = std::max(highPeak, std::fabs(high[i]));
            }
            if (! (lowPeak > 0.50f && highPeak < lowPeak * 0.92f && highPeak > 0.35f))
            {
                std::fprintf(stderr, "triangle blamp peaks unexpected: low=%.6f high=%.6f\n", lowPeak, highPeak);
                good = false;
            }
        }
        return good;
    };
    ok = checkPwmAndBlamp() && ok;

    // With both warps Off, the warped loop is the plain loop: the same samples and the same voice state, for every
    // waveform pair and filter, with the source ramps settled or moving. Spans end on the voice ticks, as in Synth.
    for (int moving = 0; moving < 2; ++moving)
        for (int w1 = 0; w1 < 3; ++w1)
            for (int w2 = 0; w2 < 3; ++w2)
                for (int mode = 0; mode < 2; ++mode)
                {
                    kerf::Voice a{};
                    kerf::VoiceId id{};
                    prime(a, id, 45 + 7 * w1 + w2, .8f, kerf::kEnvAttack, 0.f);
                    kerf::Voice b = a;
                    kerf::Frame fa = musical(w1, w2);
                    fa.mLp = mode == 0 ? 1.f : 0.f;
                    fa.mBp = mode == 1 ? 1.f : 0.f;
                    kerf::Frame fb = fa;
                    kerf::Sources sa{};
                    for (kerf::Ramp* r : {&sa.mix1, &sa.mix2, &sa.sub, &sa.noise, &sa.drive, &sa.smooth, &sa.pulse})
                        r->setLength(441);
                    sa.mix1.snap(fa.mix1);
                    sa.mix2.snap(fa.mix2);
                    sa.sub.snap(.4f);
                    sa.noise.snap(.05f);
                    sa.drive.snap(.3f);
                    sa.smooth.snap(0.f);
                    sa.pulse.snap(.5f);
                    if (moving)
                    {
                        sa.mix1.setTarget(.2f);
                        sa.pulse.setTarget(.8f);
                        sa.drive.setTarget(.9f);
                        sa.sub.setTarget(0.f);
                    }
                    kerf::Sources sb = sa;
                    sa.read(fa);
                    sb.read(fb);
                    kerf::WarpVoice warp{};
                    constexpr uint32_t n = 1024;
                    std::vector<float> la(n), lb(n);
                    bool same = true;
                    for (uint32_t at = 0; at < n;)
                    {
                        const bool tick = a.until == kerf::kSnap || a.until == 0;
                        const uint32_t span = std::min<uint32_t>(n - at, tick ? kerf::kControlFrames : a.until);
                        const uint32_t ra = kerf::renderSources(a, id, fa, sa, span, 44100.f, la.data() + at);
                        const uint32_t rb = kerf::renderWarped(b, id, fb, sb, warp, span, 44100.f, lb.data() + at);
                        same = same && ra == rb;
                        at += span;
                    }
                    if (! same || std::memcmp(la.data(), lb.data(), n * sizeof(float)) != 0 ||
                        std::memcmp(&a, &b, sizeof a) != 0)
                    {
                        std::fprintf(stderr, "warp Off differs from the plain loop: waves %d %d mode %d moving %d\n", w1,
                                     w2, mode, moving);
                        ok = false;
                    }
                }

    if (! ok)
    {
        std::fprintf(stderr, "engine test failed\n");
        return 1;
    }
    std::printf("engine test passed (%s)\n", kerf::neonCompiled() ? "scalar and neon" : "scalar");
    return 0;
}
