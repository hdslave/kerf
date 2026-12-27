// SPDX-License-Identifier: MIT
#pragma once
#include "engine.h"

namespace kerf
{
enum ModSource
{
    srcOff, srcVelocity, srcKey, srcPressure, srcWheel, srcRandom, srcAmp, srcFilter, srcEnv2, srcEnv3,
    srcLfo1, srcLfo2, srcLfo3, srcLfo4, srcMacro1, srcMacro2, srcMacro3, srcMacro4, srcCount
};
enum ModDestination
{
    dstOff, dstCut, dstRes, dstPitch, dstDetune, dstMix1, dstMix2, dstSub, dstNoise, dstPulse, dstDrive, dstLevel,
    dstTarget1, dstTarget2, dstMorph1, dstMorph2, dstWarp1, dstWarp2, dstSubWidth, dstSpread1, dstSpread2,
    dstBlend1, dstBlend2, dstWidth1, dstWidth2, dstPan1, dstPan2, dstADrive, dstAFm, dstAWet, dstBCut,
    dstBRes, dstBDrive, dstBWet, dstFilterEnv, dstTrack, dstLfoPitch, dstLfoFilter, dstRate1, dstRate2, dstRate3,
    dstRate4, dstTrim, dstPan, dstCount
};


// Only the expanded path reads these fields. All buffers are owned by the
// plug-in instance. A note reset invalidates delay history in constant time.
struct Stack
{
    static constexpr int most = 8;
    alignas(16) uint32_t phase[most]{}, step[most]{};
    float ratio[most]{}; // of each layer's step to the note's. Zero for a layer that plays the note itself
    float left[most]{}, right[most]{};
    // Without a warp all layers play the first one's. With a warp each has its own, tuned to its own step.
    WarpOsc wave[most];
    int count = 0;
    float phaseSpread = -1;
    uint32_t centerStep = 0, pulse = 0;
    float spread = -1, balance = 0, width = 0, pan = 0;
};

// Both sides, sample by sample.
struct FilterMemory
{
    static constexpr uint32_t size = 4096;
    float line[size][2]{};
    float z[6][2]{};
    uint32_t write = 0, valid = 0;
    void clear();
};

struct FilterPair
{
    FilterMemory memory;
    int model = -1;
    float g = 0, q = 0, drive = 0, mix = 1, fm = 0;
    float delay = 0, cutoff = -1;
    void select(int next);
};

struct ModEnvelope
{
    uint32_t stage = 0, ticks = 0;
    float value = 0;
};

struct StereoState
{
    float param[192]{};
    bool enabled = false, running = false;
    uint8_t movesDynamic = 0; // bit 0: controls, bit 1: oscillators, bit 2: mix (from dynamic sources only)
    Stack stack[2];
    FilterPair filter[2];
    float right[2]{}; // the classic filter's integrators on the right. The voice has the left ones
    float lastRight = 0, blendRight = 0;
    uint32_t lastNote = 0;
    float phase[3]{}, held[3]{}, random = 0;
    uint32_t seed = 1;
    ModEnvelope env[2];
    struct Route { int src, dst; float amount; } routes[8];
    int count = 0;
    uint32_t used = 0;
    float mod[dstCount]{};
    bool modDirty = false;
    void refresh();
};
} // namespace kerf
