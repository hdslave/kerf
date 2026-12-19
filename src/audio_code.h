// SPDX-License-Identifier: MIT
#pragma once
// The audio thread's functions sit together at the start of the SP-16 clap's code, in the order of these
// numbers: its link sorts .text.sorted.* sections by name. The order was chosen by replaying each bench run's
// cache-line trace through a model of the A9's L1 caches; guessing which lines collide placed code badly.
// Before each function goes a line-aligned run of KERF_SHIFT_<function> bytes that sets where in a 32-byte
// cache line the function starts. Each shift was measured for this code: the fewest lines a callback touches, a
// literal-pool line counted twice (the A9 does not prefetch data into L1), without adding pool lines that a
// voice first reads late in a run. A function that grows or shrinks moves the ones after it by whole lines, but
// an edit inside one can move its literal pools, so measure its shift again after changing it. GCC 11 does not
// place a template's instances: the hot ones are wrapped in placed functions, and the rest start on a line of
// their own (KERF_AUDIO_LINE). Every link must also stay free of the linker's Cortex-A8 branch veneers, which a
// 4 KiB page crossing can add.
#if defined(__arm__) && ! defined(__aarch64__)
#define KERF_AUDIO_NAME2(place, part) ".text.sorted.kerf." #place "." #part
#define KERF_AUDIO_NAME(place, part) KERF_AUDIO_NAME2(place, part)
#define KERF_AUDIO_CODE(function) __attribute__((section(KERF_AUDIO_NAME(KERF_PLACE_##function, 1))))
#define KERF_AUDIO_SHIFT2(name, bytes) \
    asm(".pushsection " name ",\"ax\",%progbits\n\t.balign 32\n\t.if " #bytes "\n\t.space " #bytes "\n\t.endif\n\t.popsection");
#define KERF_AUDIO_SHIFT1(name, bytes) KERF_AUDIO_SHIFT2(name, bytes)
#define KERF_AUDIO_SHIFT(function) KERF_AUDIO_SHIFT1(KERF_AUDIO_NAME(KERF_PLACE_##function, 0), KERF_SHIFT_##function)
#define KERF_AUDIO_LINE __attribute__((aligned(32)))
#define KERF_PLACE_expression 10
#define KERF_PLACE_cutoffHz 11
#define KERF_PLACE_updateRate 12
#define KERF_PLACE_onProcess 13
#define KERF_PLACE_onParamChanged 14
#define KERF_PLACE_squareEdgeSum 15
#define KERF_PLACE_noteOn 16
#define KERF_PLACE_noteOff 17
#define KERF_PLACE_movingGroups 18
#define KERF_PLACE_generalBlockLowpassStatic 19
#define KERF_PLACE_subEdge4 20
#define KERF_PLACE_handle 21
#define KERF_PLACE_movingEdge4 22
#define KERF_PLACE_decayMultiplier 23
#define KERF_PLACE_retuneActive 24
#define KERF_PLACE_squareEdge4 25
#define KERF_PLACE_boostGains 26
#define KERF_PLACE_advanceControls 27
#define KERF_PLACE_render 28
#define KERF_PLACE_squareBlockDecay 29
#define KERF_PLACE_renderPrepared 30
#define KERF_PLACE_voiceRampsSettled 31
#define KERF_PLACE_renderSources 32
#define KERF_PLACE_blampPoly 33
#define KERF_PLACE_generalBlockLowpass 34
#define KERF_PLACE_blendNotes 35
#define KERF_PLACE_blepPoly 36
#define KERF_PLACE_generalBlockMulti 37
#define KERF_PLACE_coeffsFrom 38
#define KERF_PLACE_adopt 39
#define KERF_PLACE_squareBlockAttack 40
#define KERF_PLACE_setSourceLevels 41
#define KERF_PLACE_movingNonPulse4 42
#define KERF_PLACE_squareBlockRelease 43
#define KERF_PLACE_controlVoice 44
#define KERF_PLACE_squareBlockSustain 45
#define KERF_PLACE_generalBlockMultiStatic 46
#define KERF_SHIFT_blepPoly 0
#define KERF_SHIFT_blampPoly 4
#define KERF_SHIFT_coeffsFrom 8
#define KERF_SHIFT_retuneActive 0
#define KERF_SHIFT_controlVoice 0
#define KERF_SHIFT_squareEdgeSum 16
#define KERF_SHIFT_squareEdge4 24
#define KERF_SHIFT_subEdge4 20
#define KERF_SHIFT_boostGains 4
#define KERF_SHIFT_movingEdge4 0
#define KERF_SHIFT_movingNonPulse4 0
#define KERF_SHIFT_movingGroups 0
#define KERF_SHIFT_renderSources 8
#define KERF_SHIFT_renderPrepared 8
#define KERF_SHIFT_setSourceLevels 4
#define KERF_SHIFT_onParamChanged 0
#define KERF_SHIFT_updateRate 24
#define KERF_SHIFT_decayMultiplier 0
#define KERF_SHIFT_advanceControls 4
#define KERF_SHIFT_voiceRampsSettled 0
#define KERF_SHIFT_cutoffHz 0
#define KERF_SHIFT_onProcess 16
#define KERF_SHIFT_handle 0
#define KERF_SHIFT_adopt 0
#define KERF_SHIFT_noteOn 0
#define KERF_SHIFT_noteOff 12
#define KERF_SHIFT_expression 8
#define KERF_SHIFT_blendNotes 0
#define KERF_SHIFT_render 16
#define KERF_SHIFT_generalBlockLowpass 16
#define KERF_SHIFT_generalBlockLowpassStatic 0
#define KERF_SHIFT_generalBlockMulti 0
#define KERF_SHIFT_generalBlockMultiStatic 0
#define KERF_SHIFT_squareBlockAttack 0
#define KERF_SHIFT_squareBlockDecay 24
#define KERF_SHIFT_squareBlockSustain 8
#define KERF_SHIFT_squareBlockRelease 8
#else
#define KERF_AUDIO_CODE(function)
#define KERF_AUDIO_SHIFT(function)
#define KERF_AUDIO_LINE
#endif
