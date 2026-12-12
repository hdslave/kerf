// SPDX-License-Identifier: MIT
//
// Small sound building blocks. Each one advances one frame at a time, so the output is the same however the host
// splits the audio into blocks (SPEC 3, Audio): never step anything once per process() call.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace kerf
{

constexpr float kPi = 3.14159265358979f;

// A value that moves to a new target in a straight line over a fixed number of frames and then holds it exactly.
// Give one to every parameter that changes the sound continuously, so turning an encoder does not click. Because it
// arrives exactly, settled() tells when nothing is moving any more (a plug-in may then sleep, SPEC 11, Sleep).
class Ramp
{
  public:
    void setLength(uint32_t frames) { length_ = std::max<uint32_t>(frames, 1); }
    void snap(float v)
    {
        value_ = target_ = v;
        left_ = 0;
    }
    void setTarget(float v)
    {
        if (v == target_)
            return;
        target_ = v;
        left_ = length_;
        step_ = (target_ - value_) / static_cast<float>(left_);
    }
    float next()
    {
        if (left_ && --left_)
            value_ += step_;
        else
            value_ = target_;
        return value_;
    }
    // Four consecutive additions, in order. A group containing the end of a
    // ramp must reach the exact target on the same sample as next().
    void next4(float* out)
    {
        if (left_ <= 4)
        {
            for (unsigned i = 0; i < 4; ++i)
                out[i] = next();
            return;
        }
        left_ -= 4;
        for (unsigned i = 0; i < 4; ++i)
            out[i] = (value_ += step_);
    }
    // Preserve the rounding of next() even when only the last value is read.
    void advance(uint32_t frames)
    {
        if (! left_)
            return;
        if (frames >= left_)
        {
            snap(target_);
            return;
        }
        left_ -= frames;
        // Most tuning ramps advance one frame, then the other fifteen.
        // Keep the exact sequence of additions without a branch per sample.
        while (frames >= 4)
        {
            value_ += step_;
            value_ += step_;
            value_ += step_;
            value_ += step_;
            frames -= 4;
        }
        while (frames--)
            value_ += step_;
    }
    bool settled() const { return left_ == 0; }
    float value() const { return value_; }

  private:
    float value_ = 0, target_ = 0, step_ = 0;
    uint32_t length_ = 1, left_ = 0;
};

// A state-variable filter in the "topology-preserving" form: stable at any cutoff and cheap to retune, with
// low-pass, band-pass and high-pass outputs at once. The coefficients are separate from the state so that two
// channels (or one voice per note) can share one tuning.
struct SvfTuning
{
    float k = 2, a1 = 1, a2 = 0, a3 = 0;
    void set(float cutoffHz, float resonance, float sampleRate)
    {
        const float g = std::tan(kPi * std::min(cutoffHz, 0.45f * sampleRate) / sampleRate);
        k = 2.0f - 1.9f * resonance; // resonance 0..1: from no peak to a strong one, never self-oscillating
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
};

struct SvfState
{
    float s1 = 0, s2 = 0;
    void run(const SvfTuning& t, float in, float& low, float& band, float& high)
    {
        const float v3 = in - s2;
        const float v1 = t.a1 * s1 + t.a2 * v3;
        const float v2 = s2 + t.a2 * s1 + t.a3 * v3;
        s1 = 2 * v1 - s1;
        s2 = 2 * v2 - s2;
        low = v2;
        band = v1;
        high = in - t.k * v1 - v2;
    }
    // Tiny, decaying values left in a filter become denormal numbers, which are slow on many CPUs. When the input is
    // silent and quiet() is true, clear() the state: the decay ends at zero instead of crawling through them.
    bool quiet() const { return std::fabs(s1) < 1e-9f && std::fabs(s2) < 1e-9f; }
    void clear() { s1 = s2 = 0; }
};

// PolyBLEP: rounds off the jump in a sawtooth or square wave so it aliases far less than the bare shape.
inline float polyBlep(float t, float dt)
{
    if (t < dt)
    {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt)
    {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

} // namespace kerf
