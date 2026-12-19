// SPDX-License-Identifier: MIT
// The sound features added after 0.6.7 (parameter ids from kFirstFeatureParam): their parameter changes and the
// render loop of a patch that has any of them on. They live apart from synth.cpp so that the stock path's placed
// code compiles exactly as before; the stock render and onParamChanged hand over here with one branch each.
#include "synth.h"
#include "units.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace kerf
{
namespace
{
#include "synth_output.h"
} // namespace

void Synth::featureParamChanged(clap_id id, double v)
{
    if (id >= kUni1Count)
    {
        stereo_.param[id] = static_cast<float>(v);
        stereo_.refresh();
        featured_ = stereo_.enabled || warp_.active();
        prepared_.valid = false;
        return;
    }
    switch (id)
    {
    case kSubShape:
        warp_.subShape = static_cast<int>(v);
        break;
    case kSubWidth:
        warp_.subPw = phaseOf(subWidth(static_cast<float>(v)));
        break;
    case kNoiseColour:
        warp_.noiseColour = static_cast<int>(v);
        warp_.low = warp_.mid = warp_.high = 0.f;
        break;
    case kOsc1Shape:
    case kOsc1Morph:
    case kOsc2Shape:
    case kOsc2Morph:
    case kOsc1Warp:
    case kOsc1WarpAmount:
    case kOsc2Warp:
    case kOsc2WarpAmount:
    {
        // Derive the new shape at once, so a warp switched on between voice ticks never plays unset coefficients.
        // An Off warp keeps its amount for later and costs nothing, a preset load included.
        const int i = id == kOsc2Warp || id == kOsc2WarpAmount || id == kOsc2Shape || id == kOsc2Morph;
        WarpOsc& w = warp_.osc[i];
        if (id == kOsc1Warp || id == kOsc2Warp)
            w.mode = static_cast<int>(v);
        else if (id == kOsc1Shape || id == kOsc2Shape)
        {
            w.shape = static_cast<float>(v);
            if (!w.morph)
                return; // A dormant target must not retune Sync during a pulse ramp.
        }
        else if (id == kOsc1Morph || id == kOsc2Morph)
            w.morph = static_cast<float>(v);
        else
            w.amount = static_cast<float>(v);
        const int wave = prepareShape(w, i ? wave2_ : wave1_);
        if (w.mode != kWarpOff)
            tuneWarp(w, wave, i ? voice_.step2 : voice_.step1,
                     phaseOf(Sources::pulseWidth(sources_.pulse.value())));
        break;
    }
    default:
        return;
    }
    featured_ = warp_.active() || stereo_.enabled;
    // The stock path rebuilds its prepared block when the last feature goes off.
    prepared_.valid = false;
}

// The stock render's span loop without its prepared fast path, through the warped voice loop. Events, ticks, note
// ends, the level and the note blend run as in the stock render, so a feature changes only the voice's samples.
void Synth::renderFeatures(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out)
{
    if (stereo_.enabled)
        return renderStereo(left, right, frames, time, out);
    const int waves[] = {wave1_, wave2_};
    for (int i = 0; i < 2; ++i)
    {
        WarpOsc& w = warp_.osc[i];
        if (w.morph && w.base != waves[i] && (w.base < 0 || w.morph != 1.f))
        {
            const int wave = prepareShape(w, waves[i]);
            tuneWarp(w, wave, i ? voice_.step2 : voice_.step1, phaseOf(Sources::pulseWidth(sources_.pulse.value())));
        }
    }
    auto fill = [&](Frame& f, bool tunes) {
        const float knob = cutoff_.value();
        f.cutoffHz = tunes ? cutoffHz(knob) : cutoffHz_;
        f.resonance = resonance_.value();
        f.detune = detune_.value();
        f.filtEnv = filtEnv_.value();
        f.keyTrack = keyTrack_.value();
        f.lfoInc = lfoInc_;
        f.lfoPitch = lfoPitch_.value();
        f.lfoFilter = lfoFilter_.value();
        f.attackStep = attackStep_;
        f.decayStep = decayStep_;
        f.sustain = sustain_;
        f.glideCoeff = glideCoeff_;
        f.mLp = mode_ == 0 ? 1.f : 0.f;
        f.mBp = mode_ == 1 ? 1.f : 0.f;
        f.mHp = mode_ == 2 ? 1.f : 0.f;
        f.mNotch = mode_ == 3 ? 1.f : 0.f;
        f.wave1 = warp_.osc[0].morph ? warp_.osc[0].wave : wave1_;
        f.wave2 = warp_.osc[1].morph ? warp_.osc[1].wave : wave2_;
    };
    // Synth::render has already handled zero frames and an idle voice.
    float* const start = left;
    uint32_t offset = 0, soundingFrames = frames;
    while (offset < frames)
    {
        uint32_t n = std::min(frames - offset, kMaxFrames);
        const bool settled = ! rampsMoving_ || voiceRampsSettled();
        const bool tick = voice_.until == kSnap || voice_.until == 0;
        if (! settled)
        {
            n = std::min(n, tick ? kControlFrames : voice_.until);
            if (tick)
                advanceControls(1);
        }
        Frame& in = prepared_.frame;
        fill(in, settled || tick);
        sources_.read(in);
        if (! settled)
            advanceControls(n - (tick ? 1u : 0u));
        const uint32_t rendered =
            renderWarped(voice_, sounding_, in, sources_, warp_, n, static_cast<float>(sampleRate_), left);
        if (voice_.stage == kEnvOff)
        {
            soundingFrames = offset + rendered;
            endVoice(sounding_, time + rendered - 1, out);
        }
        offset += n;
        if (offset == frames)
            break;
        time += n;
        left += n;
        if (voice_.stage == kEnvOff)
        {
            advanceControls(frames - offset);
            sources_.advance(frames - offset);
            clearAudio(left, frames - offset);
            break;
        }
    }
    if (level_.settled())
        applyLevel<false>(start, right, frames, level_);
    else
        applyLevel<true>(start, right, frames, level_);
    if (blendLeft_)
    {
        blendNotes(start, right, soundingFrames);
        if (voice_.stage == kEnvOff)
            blendLeft_ = 0;
    }
    previous_ = start[frames - 1];
}
} // namespace kerf
