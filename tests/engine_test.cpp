// SPDX-License-Identifier: MIT
//
// One voice. Block splits must not change the signal, and one shared control frame must match a frame repeated per sample.
#include "engine.h"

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
    v.inv1 = v.inv2 = v.invSub = 1.f;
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
    // The tail of Voice is alignment padding. A copy may leave it untouched, so it is not part of the signal.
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
    {
        kerf::Voice voice{};
        kerf::VoiceId id{};
        prime(voice, id, 48, 0.9f, kerf::kEnvAttack, 0.f);
        constexpr uint32_t n = 64;
        kerf::Frame frames[n];
        for (uint32_t i = 0; i < n; ++i)
            frames[i] = musical(1, 1);
        const uint32_t whole[] = {n};
        Rendered per = run(kerf::nativeKernel(), voice, id, frames, n, whole, 1);
        kerf::Voice again = voice;
        std::vector<float> left(n), right(n);
        kerf::renderVoice(kerf::nativeKernel(), again, id, false, frames, n, 44100.f, left.data(), right.data(), nullptr,
                          nullptr, 0);
        ok = sameBits(per.left, left, "uniform frame") && ok;
        ok = sameBits(per.right, right, "uniform frame") && ok;
        if (! sameVoice(per.voice, again))
        {
            std::fprintf(stderr, "uniform frame: voice state diverged\n");
            ok = false;
        }
    }
    ok = scenario("saw", 0, 0, false) && ok;
    ok = scenario("square", 1, 1, false) && ok;
    ok = scenario("release", 0, 2, true) && ok;
    if (! ok)
    {
        std::fprintf(stderr, "engine test failed\n");
        return 1;
    }
    std::printf("engine test passed (%s)\n", kerf::neonCompiled() ? "scalar and neon" : "scalar");
    return 0;
}
