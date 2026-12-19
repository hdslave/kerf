// SPDX-License-Identifier: MIT
// The voice's output stage: clearing spans and applying the level, shared by synth.cpp and synth_features.cpp.
// Included inside each file's anonymous namespace, after <arm_neon.h> and dsp.h. Its text is the block synth.cpp
// held up to 0.6.7, so that file compiles to the same code.
// Clear common host and control spans in place without calling the C library.
// No alignment beyond the host's float alignment is required.
inline void clearAudio(float* dst, uint32_t count)
{
#if defined(__ARM_NEON)
    const auto zero = vdupq_n_f32(0.f);
#if defined(__arm__) && ! defined(__aarch64__)
    // A pair of NEON stores clears one period without scalar pointer arithmetic.
    // No alignment hint: some hosts supply only float alignment.
    if (count >= 16)
    {
        uint32_t groups = count / 16;
        asm volatile("veor q0, q0, q0\n\t"
                     "veor q1, q1, q1\n\t"
                     "1: vst1.32 {d0-d3}, [%0]!\n\t"
                     "subs %1, %1, #1\n\t"
                     "vst1.32 {d0-d3}, [%0]!\n\t"
                     "bne 1b"
                     : "+r"(dst), "+r"(groups) : : "q0", "q1", "cc", "memory");
        count &= 15;
        if (! count)
            return;
    }
#else
    while (count >= 16)
    {
        vst1q_f32(dst, zero);
        vst1q_f32(dst + 4, zero);
        vst1q_f32(dst + 8, zero);
        vst1q_f32(dst + 12, zero);
        dst += 16;
        count -= 16;
    }
#endif
    if (count & 8)
    {
        vst1q_f32(dst, zero);
        vst1q_f32(dst + 4, zero);
        dst += 8;
    }
    if (count & 4)
    {
        vst1q_f32(dst, zero);
        dst += 4;
    }
    if (count & 2)
    {
        vst1_f32(dst, vget_low_f32(zero));
        dst += 2;
    }
    if (count & 1)
        *dst = 0.f;
#else
    std::memset(dst, 0, sizeof(float) * count);
#endif
}

template <bool Moving>
void applyLevel(float* dstL, float* dstR, uint32_t count, Ramp& level)
{
    // Linear through a normal note. A resonant peak eases into a ceiling near full scale.
    auto soften = [](float x) {
        const float ax = std::fabs(x);
        if (ax <= 0.5f)
            return x;
        const float over = ax - 0.5f;
        const float y = 0.5f + over / (1.f + over * 1.5f);
        return x < 0.f ? -y : y;
    };
    // The instrument is centered. Fan out the processed mono voice to both channels here.
    uint32_t i = 0;
#if defined(__ARM_NEON)
    // Test a full control period with a single transfer from NEON. Only
    // groups that cross the knee need any scalar divisions.
    auto underKnee = [](float32x4_t peak) {
        const float32x2_t pair = vmax_f32(vget_low_f32(peak), vget_high_f32(peak));
        // Positive float magnitudes have the same order as their unsigned bits.
        return vget_lane_u32(vreinterpret_u32_f32(vpmax_f32(pair, pair)), 0) <= 0x3f000000u;
    };
    auto write4 = [&](uint32_t at, float32x4_t x) {
        vst1q_f32(dstL + at, x);
        // The mono fallback aliases the same sample, as in the 16-frame loop.
        vst1q_f32(dstR + at, x);
    };
    auto shape4 = [&](uint32_t at, float32x4_t x) {
        if (__builtin_expect(underKnee(vabsq_f32(x)), 1))
            write4(at, x);
        else
        {
            // Limit magnitudes, then copy all four signs in one operation.
            // Quiet lanes keep their exact bits and avoid scalar division.
            alignas(16) float group[4];
            vst1q_f32(group, vabsq_f32(x));
            for (auto& value : group)
            {
                if (value > .5f)
                {
                    const float over = value - .5f;
                    value = .5f + over / (1.f + over * 1.5f);
                }
            }
            write4(at, vbslq_f32(vdupq_n_u32(0x80000000u), x, vld1q_f32(group)));
        }
    };
    if constexpr (Moving)
    {
        for (; i + 4 <= count; i += 4)
        {
            alignas(16) float gains[4];
            level.next4(gains);
            shape4(i, vmulq_f32(vld1q_f32(dstL + i), vld1q_f32(gains)));
        }
    }
    else
    {
        const auto vg = vdupq_n_f32(level.value());
#if defined(__arm__) && ! defined(__aarch64__)
        // Stream whole periods while the signal is in the linear region.
        // On a hot period stop before either store and shape the four
        // already scaled groups. Inputs can be only float aligned.
        while (i + 16 <= count)
        {
            float* left = dstL + i;
            float* right = dstR + i;
            uint32_t groups = (count - i) / 16;
            uint32_t peak;
            register float32x4_t a asm("q0"), b asm("q1"), c asm("q2"), d asm("q3");
            asm volatile("1: vldmia %[l], {d0-d7}\n\t"
                         "vmul.f32 q0, q0, %q[g]\n\t"
                         "vmul.f32 q1, q1, %q[g]\n\t"
                         "vmul.f32 q2, q2, %q[g]\n\t"
                         "vmul.f32 q3, q3, %q[g]\n\t"
                         "vabs.f32 q8, q0\n\t"
                         "vabs.f32 q9, q1\n\t"
                         "vabs.f32 q10, q2\n\t"
                         "vabs.f32 q11, q3\n\t"
                         "vmax.f32 q8, q8, q9\n\t"
                         "vmax.f32 q10, q10, q11\n\t"
                         "vmax.f32 q8, q8, q10\n\t"
                         "vmax.f32 d16, d16, d17\n\t"
                         "vpmax.f32 d16, d16, d16\n\t"
                         "vmov.32 %[peak], d16[0]\n\t"
                         "cmp %[peak], #0x3f000000\n\t"
                         "bhi 2f\n\t"
                         "vstmia %[l]!, {d0-d7}\n\t"
                         "subs %[groups], %[groups], #1\n\t"
                         "vstmia %[r]!, {d0-d7}\n\t"
                         "bne 1b\n\t"
                         "2:"
                         : [l] "+&r"(left), [r] "+&r"(right), [groups] "+&r"(groups), [peak] "=&r"(peak),
                           "=&w"(a), "=&w"(b), "=&w"(c), "=&w"(d)
                         : [g] "w"(vg)
                         : "q8", "q9", "q10", "q11", "cc", "memory");
            // Skip the tail when the linear loop wrote every frame.
            if (! groups && (count & 15u) == 0)
                return;
            i = static_cast<uint32_t>(left - dstL);
            if (! groups)
                break;
            shape4(i, a);
            shape4(i + 4, b);
            shape4(i + 8, c);
            shape4(i + 12, d);
            i += 16;
        }
#else
        for (; i + 16 <= count; i += 16)
        {
            const float32x4_t a = vmulq_f32(vld1q_f32(dstL + i), vg);
            const float32x4_t b = vmulq_f32(vld1q_f32(dstL + i + 4), vg);
            const float32x4_t c = vmulq_f32(vld1q_f32(dstL + i + 8), vg);
            const float32x4_t d = vmulq_f32(vld1q_f32(dstL + i + 12), vg);
            const auto ab = vmaxq_f32(vabsq_f32(a), vabsq_f32(b));
            const auto cd = vmaxq_f32(vabsq_f32(c), vabsq_f32(d));
            if (__builtin_expect(underKnee(vmaxq_f32(ab, cd)), 1))
            {
                write4(i, a);
                write4(i + 4, b);
                write4(i + 8, c);
                write4(i + 12, d);
            }
            else
            {
                shape4(i, a);
                shape4(i + 4, b);
                shape4(i + 8, c);
                shape4(i + 12, d);
            }
        }
#endif
        for (; i + 4 <= count; i += 4)
            shape4(i, vmulq_f32(vld1q_f32(dstL + i), vg));
    }
#endif
    for (; i < count; ++i)
    {
        const float gain = Moving ? level.next() : level.value();
#if defined(__arm__) && defined(__ARM_NEON)
        // Match the vector loop's flush-to-zero behaviour on ARMv7, even
        // for a one-frame callback in the tail of a resonant filter.
        const auto scaled = vmul_n_f32(vld1_dup_f32(dstL + i), gain);
        if (__builtin_expect(vget_lane_u32(vreinterpret_u32_f32(vabs_f32(scaled)), 0) <= 0x3f000000u, 1))
        {
            vst1_lane_f32(dstL + i, scaled, 0);
            vst1_lane_f32(dstR + i, scaled, 0);
            continue;
        }
        dstL[i] = soften(vget_lane_f32(scaled, 0));
#else
        dstL[i] = soften(dstL[i] * gain);
#endif
        dstR[i] = dstL[i];
    }
}
