// SPDX-License-Identifier: MIT
//
// Bundled presets (SPEC 8). Keys are permanent: a host stores them.
#include "plugins.h"
#include "synth.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <new>

namespace kerf
{

namespace
{
struct Classic
{
    const char *key, *name;
    double values[kTuning];
};

// Osc1 Osc2 Detune Cutoff Resonance Level Mix1 Mix2 Sub Noise Drive Mode
// Attack Decay Sustain Release FilterEnv KeyTrack Glide LfoRate LfoPitch LfoFilter Pulse Sync DriveCurve InputTrim VelocityFilter
// PitchStart PitchDecay Osc2Phase Trigger FilterDecay LfoPhase NoteBlend Osc2Interval SubInterval Tuning
constexpr Classic classics[] = {
    {"saw-pad",
     "Saw Pad",
     {0, 0, 0.12, 0.48, 0.18, -14, 0.75, 0.55, 0, 0, 0, 0, 0.45, 0.55, 0.75, 0.55, 0.25, 0.4, 0, 0.25, 0.15, 0.4,
      0.5, 1, 0, 0, 0, 0, 0.25, 0.37, 0, 0, 0, 0, 0, -12, 0}},
    {"square-bass",
     "Square Bass",
     {1, 1, 0.05, 0.32, 0.55, -8, 1, 0.35, 0.7, 0, 0.35, 0, 0.02, 0.28, 0.15, 0.25, 0.65, 0.55, 0.15, 0.4, 0, 0.2,
      0.35, 0, 0, 0, 0, 0, 0.25, 0.37, 0, 0, 0, 0, 0, -12, 0}},
    {"keys",
     "Keys",
     {2, 0, 0.08, 0.62, 0.12, -12, 0.7, 0.4, 0, 0, 0.1, 0, 0.02, 0.45, 0.4, 0.35, 0.4, 0.5, 0, 0.3, 0.05, 0.15, 0.5,
      0, 0, 0, 0, 0, 0.25, 0.37, 0, 0, 0, 0, 0, -12, 0}},
    {"fifth",
     "Fifth",
     {0, 0, 7, 0.5, 0.3, -12, 0.8, 0.8, 0.2, 0, 0.15, 0, 0.08, 0.4, 0.6, 0.4, 0.45, 0.35, 0, 0.2, 0, 0.3, 0.5, 0, 0, 0, 0, 0, 0.25, 0.37, 0, 0, 0, 0, 0, -12, 0}},
    {"square-punch",
     "Square Punch",
     {1, 1, 0.05, 0.33831344993097884, 0.55, -10.6, 1, 0.35, 0.7, 0, 0.15, 0, 0.02, 0.28, 0.15, 0.25, 0.65,
      0.55, 0.15, 0.4, 0, 0.2, 0.35, 0, 0, 0, 0, 0, 0.25, 0.37, 0, 0, 0, 0, 0, -12, 0}},
    {"smooth-lead",
     "Smooth Lead",
     {0, 0, 0.09, 0.76, 0.15, -12, 1, 0.48, 0, 0, 0.85, 0, 0.075, 0.34, 0.6, 0.19, 0.35, 0, 0, 0.3, 0.12, 0,
      0.5, 0, 1, 0, 0, 0, 0.25, 0.37, 0, 0, 0, 0, 0, -12, 0}},
    {"glass-keys",
     "Glass Keys",
     {2, 0, 12, 0.72, 0.16, -8, 0.95, 0.14, 0, 0, 0.65, 0, 0.095, 0.42, 0.28, 0.38, 0.24, 0.45, 0,
      0.33, 0.045, 0, 0.5, 0, 1, -4.25, 3.5, 0, 0.25, 0.37, 0, 0, 0, 0, 0, -12, 0}},
    {"touch-bass",
     "Touch Bass",
     {1, 0, 0.05, 0.47, 0.57, -8, 0.93, 0.32, 0.63, 0, 0.42, 0, 0.035, 0.28, 0.3, 0.21, 0.5, 0.5,
      0.11, 0.32, 0, 0.09, 0.36, 0, 1, -4, 3, 0, 0.25, 0.37, 0, 0, 0, 0, 0, -12, 0}},
    {"drop-kick",
     "Drop Kick",
     {2, 0, 0, 0.53, 0.14, -8, 1, 0.055, 0, 0.007, 0.64, 0, 0, 0.46, 0, 0.28, 0.21, 0.2, 0, 0.25, 0, 0,
      0.5, 0, 1, -2, 1.1, 30, 0.24, 0, 2, 0, 0, 0, 0, -12, 0}},
    {"scoop-lead",
     "Scoop Lead",
     {0, 0, 0.1, 0.68, 0.24, -10, 0.94, 0.6, 0, 0, 0.52, 0, 0.08, 0.4, 0.7, 0.26, 0.25, 0.37, 0, 0.72, 0.09, 0.12,
      0.5, 0, 1, -4, 1.7, -7, 0.32, 0.16, 1, 0, 0, 0, 0, -12, 0}},
    {"phase-pluck",
     "Phase Pluck",
     {1, 1, 0, 0.42, 0.36, -8, 1, 0.8, 0, 0, 0.42, 0, 0.02, 0.37, 0.03, 0.25, 0.64, 0.44, 0, 0.32, 0, 0,
      0.5, 0, 1, -3, 2.1, 4, 0.18, 0.25, 2, 0, 0, 0, 0, -12, 0}},
    {"rubber-bass",
     "Rubber Bass",
     {1, 0, 0.04, 0.33, 0.49, -8, 0.85, 0.4, 0.55, 0, 0.41, 0, 0.04, 0.38, 0.78, 0.24, 0.78, 0.44, 0, 0.29, 0,
      0, 0.46, 0, 1, -4, 1.15, 0, 0.25, 0.37, 2, 0.33, 0, 3, 0, -12, 0}},
    {"bloom-keys",
     "Bloom Keys",
     {0, 2, 7, 0.72, 0.18, -9, 0.74, 0.5, 0, 0, 0.4, 0, 0.12, 0.56, 0.62, 0.43, -0.93, 0.31, 0, 0.73, 0.045,
      0.09, 0.5, 0, 1, -4, 1.2, 0, 0.25, 0.32, 0, 0.58, 0.25, 2, 0, -12, 0}},
    {"offbeat",
     "Offbeat",
     {0, 0, 0.12, 0.49, 0.33, -9, 0.94, 0.45, 0, 0, 0.5, 0, 0.12, 0.38, 0.89, 0.25, 0, 0.28, 0, 0.3, 0,
      2.65, 0.5, 1, 1, -4, 0, 0, 0.25, 0.37, 1, 0, 0.5, 3, 0, -12, 0}},
    {"velvet-major",
     "Velvet Major",
     {0, 0, 0, 0.59, 0.21, -9, 0.72, 0.61, 0.59, 0, 0.26, 0, 0.09, 0.47, 0.65, 0.36, 0.34, 0.36, 0, 0.27,
      0, 0, 0.5, 0, 1, -4, 0.9, 0, 0.25, 0.19, 2, 0.44, 0, 2, 4, 7, 1}},
    {"minor-stab",
     "Minor Stab",
     {1, 0, 0, 0.43, 0.48, -8, 0.93, 0.72, 0.54, 0, 0.49, 0, 0.04, 0.36, 0.11, 0.23, 0.72, 0.43, 0, 0.31,
      0, 0, 0.37, 0, 1, -4, 1.8, 0, 0.25, 0.27, 2, 0.29, 0, 3, 3, 7, 1}},
    {"deep-fifth",
     "Deep Fifth",
     {0, 1, 0, 0.41, 0.28, -9, 0.75, 0.48, 0.84, 0, 0.39, 0, 0.06, 0.39, 0.61, 0.28, 0.48, 0.5, 0.15, 0.26,
      0, 0, 0.5, 0, 1, -3.5, 1, 0, 0.25, 0.11, 1, 0.38, 0, 3, 7, -24, 1}},
    {"umber-saw",
     "Umber Saw",
     {0, 0, 0, 0.4635, 0.9623, -9, 1, 0.7703, 0.7289, 0, 0.3129, 0, 0.06, 0.9493, 0.6245, 0.23, 0.2308, 0.32, 0,
      0.28, 0, 0, 0.5, 0, 1, -4, 0, 0, 0.25, 0.09, 2, 0.9922, 0, 2, 0, -12, 0}},
    {"flare-saw",
     "Flare Saw Alt",
     {0, 0, 0, 0.758, 0.9411, -9, 1, 0.4788, 0.6502, 0.5742, 0.5583, 0, 0.06, 0.8604, 0.48, 0.23, 0.2654, 0.32, 0,
      0.28, 0, 0, 0.5, 0, 1, -4, 0, 0, 0.25, 0.123, 2, 0.9418, 0, 2, 0, -12, 0}},
};

// A bank entry is an edit list, never a partial live update. Start at the
// declared defaults or a released sound and expand it once on the main thread.
struct Edit { SynthParam id; double value; };
struct Mod { ModSource source; ModDestination target; double depth; };
struct Sound
{
    const char *key, *name, *description;
    const char* base;
    std::initializer_list<Edit> edits;
    std::initializer_list<Mod> routes;
};

// A and B have different choice indices. Use the model names when voicing.
enum ModelA { aClassic, aLadder12, aLadder24, aDiode, aCombPlus, aCombMinus, aFormant, aPhaser };
enum ModelB { bOff, bLP, bBP, bHP, bNotch, bLadder12, bLadder24, bDiode, bCombPlus, bCombMinus, bFormant, bPhaser };

// Prism. Macro 1 opens the main filter, Macro 2 spreads the first stack.
// The remaining assignments follow the individual instrument.
constexpr Sound prism[] = {
    {"prism-tideglass", "Prism 01 Tideglass",
     "Pad. Hold one note for the second swell. Macro 3 adds the upper octave and Macro 4 deepens the phaser.", nullptr,
     {{kLevel, -8}, {kAttack, .42}, {kDecay, .62}, {kSustain, .76}, {kRelease, .57}, {kCutoff, .50},
      {kFilterEnv, .18}, {kResonance, .31}, {kMix1, .89}, {kMix2, .17}, {kOsc2, 2}, {kOsc2Interval, 12},
      {kOsc1Shape, .32}, {kOsc1Morph, .28}, {kUni1Count, 7}, {kUni1Detune, .24}, {kUni1Blend, .78},
      {kUni1Width, .62}, {kUni1Phase, .76}, {kUni2Count, 3}, {kUni2Detune, .12}, {kUni2Pan, -.13},
      {kFilterA, aLadder12}, {kADrive, .12}, {kFilterB, bPhaser}, {kBCutoff, .57}, {kBRes, .51}, {kBWet, .42},
      {kEnv2Delay, .26}, {kEnv2Attack, .62}, {kEnv2Decay, .68}, {kEnv2Sustain, .45}, {kLfo2Rate, .24}, {kLfo3Rate, .36}},
     {{srcMacro1, dstCut, .42}, {srcMacro2, dstWidth1, .38}, {srcEnv2, dstMorph1, .48}, {srcLfo2, dstBCut, .17},
      {srcLfo3, dstPan2, .57}, {srcPressure, dstADrive, .27}, {srcMacro3, dstMix2, .48}, {srcMacro4, dstBWet, .42}}},
    {"prism-rail", "Prism 02 Third Rail",
     "Bass. A narrow diode pulse over a centred sine sub. Play short low notes and push Wheel for grit.", nullptr,
     {{kLevel, -6}, {kOsc1, 1}, {kPulse, .28}, {kMix1, .76}, {kMix2, .36}, {kSub, .78}, {kSubShape, kSubSine},
      {kCutoff, .33}, {kResonance, .51}, {kFilterEnv, .33}, {kFilterDecay, .31}, {kAttack, .02}, {kDecay, .32},
      {kSustain, .55}, {kRelease, .20}, {kGlide, .12}, {kLfoPitch, 0}, {kDriveCurve, 1}, {kDrive, .28},
      {kUni1Count, 3}, {kUni1Width, .51}, {kUni1Detune, .12}, {kUni1Blend, .71}, {kFilterA, aDiode},
      {kADrive, .27}, {kAWet, .88}, {kEnv2Attack, .03}, {kEnv2Decay, .31}, {kLfo2Rate, .58}},
     {{srcMacro1, dstCut, .5}, {srcMacro2, dstWidth1, .49}, {srcEnv2, dstPulse, .33},
      {srcVelocity, dstADrive, .24}, {srcLfo2, dstBlend1, .17}, {srcWheel, dstDrive, .46}}},
    {"prism-copper", "Prism 03 Copper Bell",
     "Mallet. An FM strike rings through a positive comb. Play around C4. The upper partial shifts with velocity.", nullptr,
     {{kLevel, -3}, {kOsc1, 2}, {kOsc1Shape, 0}, {kOsc1Morph, .83}, {kOsc1Warp, kWarpFm}, {kOsc1WarpAmount, .035},
      {kOsc2, 2}, {kOsc2Interval, 19}, {kMix2, .17}, {kDetune, .08}, {kAttack, .015}, {kDecay, .58},
      {kSustain, .06}, {kRelease, .48}, {kCutoff, .47}, {kFilterEnv, 0}, {kKeyTrack, .86}, {kResonance, .70},
      {kUni1Count, 3}, {kUni1Detune, .09}, {kUni1Width, .64}, {kUni1Phase, .18}, {kUni2Pan, .21},
      {kFilterA, aCombPlus}, {kAWet, .52}, {kFilterB, bLadder12}, {kBCutoff, .77}, {kBWet, .63},
      {kEnv2Attack, .01}, {kEnv2Decay, .27}, {kLfoPitch, 0}},
     {{srcMacro1, dstCut, .2}, {srcMacro2, dstWidth1, .36}, {srcEnv2, dstWarp1, .49}, {srcVelocity, dstMix2, .14},
      {srcRandom, dstPan2, .37}, {srcAmp, dstBCut, .10}}},
    {"prism-vowels", "Prism 04 Vowel Choir",
     "Voice. Hold notes in the middle octave. An envelope and a slow triangle trade two vowel peaks.", nullptr,
     {{kLevel, -6}, {kOsc2, 1}, {kPulse, .43}, {kMix2, .62}, {kNoise, .03}, {kNoiseColour, 1}, {kCutoff, .50},
      {kResonance, .49}, {kKeyTrack, .16}, {kFilterEnv, -.12}, {kAttack, .32}, {kDecay, .56}, {kSustain, .74},
      {kRelease, .44}, {kGlide, .18}, {kUni1Count, 5}, {kUni1Width, .62}, {kUni1Detune, .17}, {kUni2Count, 3},
      {kUni2Detune, .26}, {kUni2Phase, .81}, {kFilterA, aFormant}, {kAWet, .83}, {kFilterB, bBP},
      {kBRes, .58}, {kBCutoff, .64}, {kBWet, .28}, {kRouting, 1}, {kEnv2Attack, .45}, {kEnv2Decay, .57},
      {kEnv2Sustain, .23}, {kLfo2Shape, 1}, {kLfo2Rate, .39}, {kLfo3Rate, .25}},
     {{srcMacro1, dstCut, .27}, {srcMacro2, dstWidth1, .38}, {srcEnv2, dstCut, .32}, {srcLfo2, dstBCut, -.13},
      {srcLfo3, dstBWet, .20}, {srcWheel, dstPulse, .37}, {srcPressure, dstLevel, .26}}},
    {"prism-laser", "Prism 05 Laser Wire",
     "Lead. Slide between notes for a hard sync sweep. Pressure brings out vibrato.", nullptr,
     {{kLevel, -10}, {kOsc1Warp, kWarpSync}, {kOsc1WarpAmount, .11}, {kOsc2, 1}, {kOsc2Interval, -12}, {kMix2, .32},
      {kAttack, .057}, {kDecay, .35}, {kSustain, .67}, {kRelease, .27}, {kGlide, .24}, {kCutoff, .55}, {kResonance, .42},
      {kFilterEnv, .29}, {kUni1Count, 3}, {kUni1Detune, .14}, {kUni1Width, .54}, {kFilterA, aLadder24},
      {kADrive, .23}, {kEnv2Attack, .16}, {kEnv2Decay, .47}, {kEnv2Sustain, .12}, {kLfoPitch, 0}, {kLfoRate, .77}},
     {{srcMacro1, dstCut, .4}, {srcMacro2, dstWidth1, .46}, {srcEnv2, dstWarp1, .59},
      {srcWheel, dstWarp1, .22}, {srcPressure, dstLfoPitch, .14}, {srcVelocity, dstADrive, .21}}},
    {"prism-switch", "Prism 06 Switchyard",
     "Sequence. Hold one note for stepped filter jumps against a square-wave gate. Macro 3 accelerates the steps.", nullptr,
     {{kLevel, -7}, {kOsc1, 1}, {kPulse, .34}, {kOsc2Interval, 7}, {kMix2, .51}, {kSub, .27}, {kTuning, 1},
      {kCutoff, .44}, {kFilterEnv, .08}, {kResonance, .49}, {kSustain, .88}, {kRelease, .23}, {kLfoPitch, 0},
      {kUni1Count, 3}, {kUni1Width, .55}, {kUni1Detune, .13}, {kFilterA, aLadder12}, {kFilterB, bFormant},
      {kBCutoff, .56}, {kBRes, .45}, {kRouting, 1}, {kBWet, .38}, {kLfo2Shape, 5}, {kLfo2Rate, .73},
      {kLfo3Shape, 3}, {kLfo3Rate, .73}, {kLfo4Shape, 1}, {kLfo4Rate, .50}},
     {{srcMacro1, dstCut, .39}, {srcMacro2, dstWidth1, .45}, {srcLfo2, dstCut, .31}, {srcLfo2, dstBCut, -.14},
      {srcLfo3, dstLevel, .32}, {srcLfo4, dstPan2, .70}, {srcMacro3, dstRate2, .20}, {srcWheel, dstBWet, .42}}},
    {"prism-lantern", "Prism 07 Paper Lantern",
     "Pluck. A short noise strike excites a negative comb. Random pan moves the upper octave between notes.", nullptr,
     {{kLevel, -4}, {kOsc1, 1}, {kPulse, .19}, {kOsc2, 2}, {kOsc2Interval, 12}, {kMix2, .34}, {kNoise, .018},
      {kNoiseColour, 2}, {kAttack, .01}, {kDecay, .49}, {kSustain, .025}, {kRelease, .39}, {kLfoPitch, 0},
      {kCutoff, .42}, {kFilterEnv, .04}, {kResonance, .68}, {kKeyTrack, .95}, {kUni1Count, 3}, {kUni1Width, .51},
      {kUni1Phase, .22}, {kUni1Detune, .08}, {kFilterA, aCombMinus}, {kAWet, .62}, {kFilterB, bLP},
      {kBCutoff, .64}, {kBRes, .19}, {kBWet, .91}, {kEnv2Attack, 0}, {kEnv2Decay, .19}},
     {{srcMacro1, dstCut, .16}, {srcMacro2, dstWidth1, .49}, {srcEnv2, dstNoise, .39}, {srcVelocity, dstBCut, .12},
      {srcRandom, dstPan2, .72}, {srcFilter, dstPulse, .20}}},
    {"prism-meridian", "Prism 08 Meridian",
     "Strings. Two saw stacks open in opposite directions above a pure fifth. Bring in the octave with Wheel.", nullptr,
     {{kLevel, -6}, {kMix1, .91}, {kMix2, .65}, {kOsc2Interval, 7}, {kTuning, 1}, {kSubInterval, 12}, {kSubShape, kSubTriangle},
      {kAttack, .39}, {kDecay, .62}, {kSustain, .81}, {kRelease, .55}, {kLfoPitch, .034}, {kLfoRate, .69},
      {kCutoff, .57}, {kFilterEnv, .13}, {kUni1Count, 8}, {kUni1Detune, .29}, {kUni1Width, .69}, {kUni1Blend, .87},
      {kUni1Phase, .54}, {kUni2Count, 5}, {kUni2Blend, .76}, {kUni2Detune, .18}, {kUni2Phase, .61},
      {kFilterA, aPhaser}, {kAWet, .63}, {kFilterB, bLadder24}, {kBCutoff, .72}, {kBWet, .81},
      {kEnv3Delay, .32}, {kEnv3Attack, .55}, {kEnv3Decay, .55}, {kEnv3Sustain, .65}, {kLfo2Rate, .34}},
     {{srcMacro1, dstCut, .32}, {srcMacro2, dstWidth1, .31}, {srcEnv3, dstPan1, -.34}, {srcEnv3, dstPan2, .40},
      {srcLfo2, dstCut, .35}, {srcWheel, dstSub, .46}, {srcPressure, dstBCut, .19}}},
    {"prism-vault", "Prism 09 Vault",
     "Dub stab. A low minor chord hits a driven ladder and a short comb in parallel. Macro 3 brings the comb forward.", nullptr,
     {{kLevel, -5}, {kOsc2, 1}, {kOsc2Interval, 3}, {kSubInterval, 7}, {kTuning, 1}, {kSubShape, kSubSaw},
      {kMix1, .83}, {kMix2, .70}, {kSub, .55}, {kPulse, .45}, {kAttack, .045}, {kDecay, .43}, {kSustain, .13},
      {kRelease, .35}, {kCutoff, .39}, {kResonance, .48}, {kFilterEnv, .55}, {kFilterDecay, .28}, {kLfoPitch, 0},
      {kUni1Count, 3}, {kUni1Width, .59}, {kUni1Detune, .23}, {kFilterA, aLadder24}, {kADrive, .37},
      {kFilterB, bCombPlus}, {kBRes, .71}, {kBCutoff, .37}, {kBWet, .20}, {kRouting, 1},
      {kEnv2Attack, .25}, {kEnv2Decay, .35}, {kLfo2Rate, .47}},
     {{srcMacro1, dstCut, .46}, {srcMacro2, dstWidth1, .41}, {srcEnv2, dstBWet, .20}, {srcLfo2, dstPulse, .11},
      {srcRandom, dstPan2, .38}, {srcMacro3, dstBWet, .49}, {srcVelocity, dstADrive, .19}}},
    {"prism-alloy", "Prism 10 Liquid Alloy",
     "Reese. Bend two detuned stacks against a steady sub. Macro 3 raises filter FM and Wheel widens the beating.", nullptr,
     {{kLevel, -9}, {kDetune, -.25}, {kMix1, .81}, {kMix2, .63}, {kSub, .63}, {kSubShape, kSubSine}, {kDriveCurve, 1},
      {kDrive, .37}, {kInputTrim, -2}, {kOsc2Warp, kWarpBendDown}, {kOsc2WarpAmount, .28}, {kSustain, .82},
      {kRelease, .23}, {kGlide, .17}, {kCutoff, .46}, {kFilterEnv, .07}, {kResonance, .44}, {kLfoPitch, 0},
      {kUni1Count, 5}, {kUni1Blend, .68}, {kUni1Width, .55}, {kUni1Detune, .34}, {kUni2Count, 3},
      {kUni2Width, .71}, {kUni2Detune, .24}, {kFilterA, aDiode}, {kADrive, .33}, {kAFm, .08}, {kFilterB, bNotch},
      {kBCutoff, .55}, {kBWet, .71}, {kLfo2Rate, .54}, {kLfo3Shape, 1}, {kLfo3Rate, .43}},
     {{srcMacro1, dstCut, .45}, {srcMacro2, dstWidth1, .45}, {srcLfo2, dstBCut, .19}, {srcLfo3, dstWarp2, .20},
      {srcMacro3, dstAFm, .39}, {srcWheel, dstSpread2, .21}, {srcLfo3, dstPan2, -.33}}},
    {"prism-embers", "Prism 11 Embers",
     "Electric keys. A bright windowed onset fades into a soft triangle. Velocity and pressure restore the high branch.", nullptr,
     {{kLevel, -4}, {kOsc1, 2}, {kOsc2Interval, 12}, {kOsc2Warp, kWarpWindow}, {kOsc2WarpAmount, .35}, {kMix2, .12},
      {kAttack, .035}, {kDecay, .53}, {kSustain, .28}, {kRelease, .43}, {kCutoff, .53}, {kFilterEnv, .22},
      {kUni1Count, 3}, {kUni1Detune, .085}, {kUni1Phase, .21}, {kUni1Width, .58}, {kFilterA, aLadder12},
      {kFilterB, bHP}, {kBCutoff, .62}, {kBWet, .18}, {kRouting, 1}, {kEnv2Attack, .01}, {kEnv2Decay, .35},
      {kLfo2Rate, .66}, {kLfo3Rate, .48}},
     {{srcMacro1, dstCut, .38}, {srcMacro2, dstWidth1, .42}, {srcEnv2, dstMix2, .48}, {srcVelocity, dstBWet, .14},
      {srcPressure, dstBWet, .36}, {srcLfo2, dstLevel, .065}, {srcLfo3, dstPan2, .45}}},
    {"prism-night", "Prism 12 Night Ferry",
     "Drone. Hold a low key. Two envelopes trade colour as a slow ramp moves the second filter. Macro 4 adds air.", nullptr,
     {{kLevel, -2}, {kMix1, .93}, {kMix2, .59}, {kOsc1Shape, .94}, {kOsc1Morph, .32}, {kOsc2, 1}, {kOsc2Interval, -12},
      {kPulse, .27}, {kNoise, .025}, {kNoiseColour, 1}, {kAttack, .51}, {kDecay, .69}, {kSustain, .89}, {kRelease, .61},
      {kCutoff, .44}, {kFilterEnv, .06}, {kResonance, .61}, {kUni1Count, 5}, {kUni1Detune, .23}, {kUni1Width, .69},
      {kUni2Count, 3}, {kUni2Width, .57}, {kUni2Detune, .15}, {kFilterA, aFormant}, {kAWet, .61},
      {kFilterB, bCombMinus}, {kBRes, .52}, {kBCutoff, .43}, {kBWet, .33}, {kRouting, 1},
      {kEnv2Attack, .63}, {kEnv2Decay, .76}, {kEnv3Delay, .50}, {kEnv3Attack, .68}, {kEnv3Sustain, .41},
      {kLfo2Rate, .22}, {kLfo3Shape, 4}, {kLfo3Rate, .19}, {kLfo4Rate, .33}},
     {{srcMacro1, dstCut, .38}, {srcMacro2, dstWidth1, .31}, {srcEnv2, dstMorph1, .55}, {srcEnv3, dstBWet, .38},
      {srcLfo2, dstPulse, .15}, {srcLfo3, dstBCut, .06}, {srcLfo4, dstPan1, .43}, {srcMacro4, dstNoise, .16}}},
};

// Plus keeps the articulation and tuning of each original. Spread only
// the part that needs it, especially on low sounds and the kick.
constexpr Sound plus[] = {
    {"plus-saw-pad", "Plus Saw Pad", "Slow phase drift behind the synced sweep.", "saw-pad",
     {{kLevel, -10}, {kUni1Count, 5}, {kUni1Width, .91}, {kUni1Blend, .74}, {kFilterB, bPhaser}, {kBWet, .38}, {kLfo2Rate, .26}},
     {{srcLfo2, dstBCut, .19}, {srcPressure, dstCut, .23}}},
    {"plus-square-bass", "Plus Square Bass", "Wide pulse over the original centred bottom. Wheel opens the ladder.", "square-bass",
     {{kLevel, -8}, {kUni1Count, 3}, {kUni1Width, .63}, {kUni1Detune, .12}, {kFilterA, aLadder24}, {kAWet, .66}, {kADrive, .21},
      {kEnv2Attack, .03}, {kEnv2Decay, .28}},
     {{srcEnv2, dstPulse, .18}, {srcWheel, dstCut, .52}}},
    {"plus-keys", "Plus Keys", "Velocity brings out a shivering octave on the saw.", "keys",
     {{kLevel, -14}, {kOsc2Interval, 12}, {kMix2, .18}, {kUni2Count, 3}, {kUni2Blend, .75}, {kFilterA, aLadder12}, {kADrive, .13}},
     {{srcVelocity, dstMix2, .26}, {srcRandom, dstPan2, .32}}},
    {"plus-fifth", "Plus Fifth", "The fifth starts close and spreads as the note sustains.", "fifth",
     {{kLevel, -11.5}, {kUni2Count, 3}, {kUni2Width, .32}, {kUni2Blend, .74}, {kFilterB, bNotch}, {kBWet, .48}, {kEnv2Attack, .42},
      {kEnv2Sustain, .78}},
     {{srcEnv2, dstWidth2, .68}, {srcLfo2, dstBCut, .16}}},
    {"plus-square-punch", "Plus Square Punch", "Diode snap on the attack with a narrow stereo accent.", "square-punch",
     {{kLevel, -6.6}, {kUni2Count, 2}, {kUni2Width, .73}, {kUni2Detune, .11}, {kFilterA, aDiode}, {kAWet, .55}, {kEnv2Attack, 0},
      {kEnv2Decay, .21}},
     {{srcEnv2, dstADrive, .62}, {srcVelocity, dstPulse, .13}}},
    {"plus-smooth-lead", "Plus Smooth Lead", "A soft saw stack with pressure vibrato and a wheel-controlled sweep.", "smooth-lead",
     {{kLevel, -10}, {kUni1Count, 3}, {kUni1Width, .73}, {kUni1Detune, .14}, {kFilterA, aLadder12}, {kAWet, .65}, {kCutoff, .63}},
     {{srcPressure, dstLfoPitch, .16}, {srcWheel, dstCut, .41}}},
    {"plus-glass-keys", "Plus Glass Keys", "An octave glint feeds a short positive comb.", "glass-keys",
     {{kLevel, -5}, {kUni2Count, 3}, {kUni2Blend, .79}, {kMix2, .26}, {kFilterB, bCombPlus}, {kBCutoff, .51}, {kBRes, .55}, {kBWet, .32}},
     {{srcVelocity, dstBWet, .18}, {srcRandom, dstPan2, .49}}},
    {"plus-touch-bass", "Plus Touch Bass", "The upper saw responds to pressure and velocity. The sub stays centred.", "touch-bass",
     {{kLevel, -5}, {kUni2Count, 3}, {kUni2Width, .78}, {kFilterA, aDiode}, {kAWet, .59}, {kADrive, .17}},
     {{srcVelocity, dstBlend2, .29}, {srcPressure, dstADrive, .52}}},
    {"plus-drop-kick", "Plus Drop Kick", "A tiny stereo slap around a centred pitch drop. Velocity hardens the attack.", "drop-kick",
     {{kLevel, -8}, {kUni2Count, 2}, {kUni2Width, .55}, {kUni2Phase, .71}, {kFilterA, aLadder12}, {kAWet, .42},
      {kEnv2Attack, 0}, {kEnv2Decay, .15}, {kNoiseColour, 2}},
     {{srcEnv2, dstNoise, .071}, {srcEnv2, dstMix2, .16}, {srcVelocity, dstADrive, .29}}},
    {"plus-scoop-lead", "Plus Scoop Lead", "A sync overtone follows the opening pitch scoop.", "scoop-lead",
     {{kLevel, -6.5}, {kUni1Count, 3}, {kUni1Detune, .16}, {kOsc2Warp, kWarpSync}, {kOsc2WarpAmount, .06},
      {kFilterA, aLadder24}, {kAWet, .67}, {kEnv2Attack, .13}, {kEnv2Decay, .36}},
     {{srcEnv2, dstWarp2, .43}, {srcWheel, dstWarp2, .27}}},
    {"plus-phase-pluck", "Plus Phase Pluck", "A short negative comb tail behind two offset pulses.", "phase-pluck",
     {{kLevel, -8}, {kUni2Count, 3}, {kUni2Phase, .27}, {kUni2Detune, .06}, {kFilterB, bCombMinus}, {kBRes, .57}, {kBCutoff, .47},
      {kBWet, .37}},
     {{srcVelocity, dstBWet, .15}, {srcRandom, dstPan2, .26}}},
    {"plus-rubber-bass", "Plus Rubber Bass", "The second oscillator spreads as the pulse snaps back.", "rubber-bass",
     {{kLevel, -1.5}, {kUni2Count, 3}, {kUni2Blend, .70}, {kUni2Width, .50}, {kFilterA, aDiode}, {kAWet, .46}, {kADrive, .24}, {kEnv2Decay, .36}},
     {{srcEnv2, dstPulse, -.24}, {srcAmp, dstWidth2, .49}}},
    {"plus-bloom-keys", "Plus Bloom Keys", "A delayed vowel rises behind the original inverted contour.", "bloom-keys",
     {{kLevel, -5}, {kUni1Count, 3}, {kFilterB, bFormant}, {kBCutoff, .57}, {kBWet, .12}, {kRouting, 1}, {kEnv2Attack, .43},
      {kEnv2Delay, .22}, {kEnv2Sustain, .4}},
     {{srcEnv2, dstBWet, .47}, {srcLfo2, dstBCut, .10}}},
    {"plus-offbeat", "Plus Offbeat", "The synced pulse moves the stereo image against a phaser.", "offbeat",
     {{kLevel, -7}, {kUni1Count, 3}, {kUni1Blend, .71}, {kFilterB, bPhaser}, {kBWet, .44}, {kBRes, .38}},
     {{srcLfo1, dstPan2, .47}, {srcLfo1, dstBCut, -.19}}},
    {"plus-velvet-major", "Plus Velvet Major", "A wider major third, with a ladder opening under pressure.", "velvet-major",
     {{kLevel, -9}, {kUni2Count, 3}, {kUni2Blend, .77}, {kUni2Detune, .095}, {kFilterA, aLadder12}, {kADrive, .14}},
     {{srcLfo2, dstPan2, .24}, {srcPressure, dstCut, .38}}},
    {"plus-minor-stab", "Plus Minor Stab", "The minor third fans out behind a clipped ladder transient.", "minor-stab",
     {{kLevel, -3.5}, {kUni2Count, 3}, {kUni2Blend, .76}, {kFilterA, aLadder24}, {kAWet, .72}, {kEnv2Attack, .025}, {kEnv2Decay, .26}},
     {{srcEnv2, dstADrive, .57}, {srcEnv2, dstWidth2, -.56}}},
    {"plus-deep-fifth", "Plus Deep Fifth", "A moving pulse above the two-octave sub.", "deep-fifth",
     {{kLevel, -8.5}, {kUni2Count, 3}, {kUni2Detune, .13}, {kFilterA, aLadder12}, {kAWet, .71}, {kLfo2Rate, .40}},
     {{srcLfo2, dstPulse, .18}, {srcVelocity, dstADrive, .31}}},
    {"plus-umber-saw", "Plus Umber Saw", "Slowly moving stereo beating under the resonant sweep.", "umber-saw",
     {{kLevel, -8.5}, {kUni2Count, 3}, {kUni2Detune, .08}, {kUni2Width, .71}, {kFilterB, bPhaser}, {kBWet, .29}, {kLfo2Rate, .29}},
     {{srcLfo2, dstBCut, .24}, {srcFilter, dstPan2, -.24}}},
    {"plus-flare-saw", "Plus Flare Saw Alt", "A wide saw against a softer pink burst. The attack sends air into a band pass.", "flare-saw",
     {{kLevel, -6.5}, {kUni1Count, 3}, {kUni1Blend, .69}, {kNoiseColour, 1}, {kNoise, .19}, {kFilterB, bBP}, {kBCutoff, .69},
      {kBRes, .37}, {kBWet, .12}, {kRouting, 1}, {kEnv2Decay, .31}},
     {{srcEnv2, dstBWet, .21}, {srcEnv2, dstNoise, .23}}},
};

template<std::size_t N> constexpr bool validBank(const Sound (&bank)[N])
{
    for (const auto& sound : bank)
    {
        bool used[kRoute1Source]{};
        for (const auto& edit : sound.edits)
        {
            if (!edit.id || edit.id >= kRoute1Source || used[edit.id])
                return false;
            used[edit.id] = true;
        }
        if (sound.routes.size() > 8)
            return false;
        for (const auto& r : sound.routes)
            if (!r.source || r.source >= srcCount || !r.target || r.target >= dstCount ||
                !r.depth || r.depth < -1 || r.depth > 1)
                return false;
    }
    return true;
}
static_assert(validBank(prism) && validBank(plus));
static_assert(std::size(plus) == std::size(classics));

const Sound* findSound(const char* key)
{
    if (std::strncmp(key, "prism-", 6) && std::strncmp(key, "plus-", 5))
        return nullptr;
    for (const auto& sound : prism)
        if (!std::strcmp(sound.key, key))
            return &sound;
    for (const auto& sound : plus)
        if (!std::strcmp(sound.key, key))
            return &sound;
    return nullptr;
}
} // namespace

bool factoryPatch(const char* key, const ParamInfo* params, double (&patch)[kSynthParamCount])
{
    const Sound* sound = findSound(key);
    const char* base = sound ? sound->base : key;
    uint32_t first = 0;
    if (base)
    {
        const auto* original = std::find_if(std::begin(classics), std::end(classics),
                                            [base](const auto& p) { return !std::strcmp(p.key, base); });
        if (original == std::end(classics))
            return false;
        first = std::size(original->values);
        std::copy_n(original->values, first, patch);
    }
    // Reset all unused slots, including the nonzero stereo defaults.
    for (uint32_t i = first; i < kSynthParamCount; ++i)
        patch[i] = params[i].def;
    if (sound)
    {
        for (const auto& edit : sound->edits)
            patch[synthIndex(edit.id)] = edit.value;
        auto slot = synthIndex(kRoute1Source);
        for (const auto& route : sound->routes)
        {
            patch[slot++] = route.source;
            patch[slot++] = route.target;
            patch[slot++] = route.depth;
        }
    }
    return true;
}

namespace
{
const clap_preset_discovery_provider_descriptor_t kProvider = {CLAP_VERSION_INIT, "com.hdslave.kerf.presets",
                                                               "hdslave Kerf", "hdslave"};

constexpr clap_preset_discovery_soundpack_t packs[] = {
    {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "com.hdslave.kerf.prism", "Prism",
     "Stereo stacks, dual filters and expressive modulation", nullptr, "hdslave", nullptr, CLAP_TIMESTAMP_UNKNOWN},
    {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "com.hdslave.kerf.plus", "Plus",
     "Stereo variations on the original Kerf sounds", nullptr, "hdslave", nullptr, CLAP_TIMESTAMP_UNKNOWN},
};

struct Provider
{
    clap_preset_discovery_provider_t clap;
    const clap_preset_discovery_indexer_t* indexer;
    const char* packId[std::size(packs)]{};
};

bool providerInit(const clap_preset_discovery_provider_t* p)
{
    auto& provider = *static_cast<Provider*>(p->provider_data);
    const auto* indexer = provider.indexer;
    // Flat browsers also see the bank prefix in each display name.
    if (indexer->declare_soundpack)
        for (std::size_t i = 0; i < std::size(packs); ++i)
            if (indexer->declare_soundpack(indexer, &packs[i]))
                provider.packId[i] = packs[i].id;
    const clap_preset_discovery_location_t location = {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "hdslave Kerf",
                                                       CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
    return indexer->declare_location(indexer, &location);
}

void providerDestroy(const clap_preset_discovery_provider_t* p)
{
    delete static_cast<Provider*>(p->provider_data);
}

bool providerMetadata(const clap_preset_discovery_provider_t* p, uint32_t kind, const char* location,
                      const clap_preset_discovery_metadata_receiver_t* receiver)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location)
        return false;
    const clap_universal_plugin_id_t synth = {"clap", kSynthDescriptor.id};
    const auto& provider = *static_cast<Provider*>(p->provider_data);
    auto emit = [&](const char* name, const char* key, const char* description, const char* pack) {
        if (!receiver->begin_preset(receiver, name, key))
            return false;
        receiver->add_plugin_id(receiver, &synth);
        receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
        if (pack && receiver->set_soundpack_id)
            receiver->set_soundpack_id(receiver, pack);
        if (description && receiver->set_description)
            receiver->set_description(receiver, description);
        return true;
    };
    // Preserve the order of all factory entries shipped in 0.6.8.
    for (const auto& original : classics)
        if (!emit(original.name, original.key, nullptr, nullptr))
            return true;
    for (const auto& sound : prism)
        if (!emit(sound.name, sound.key, sound.description, provider.packId[0]))
            return true;
    for (const auto& sound : plus)
        if (!emit(sound.name, sound.key, sound.description, provider.packId[1]))
            return true;
    return true;
}

const void* providerExtension(const clap_preset_discovery_provider_t*, const char*)
{
    return nullptr;
}

uint32_t factoryCount(const clap_preset_discovery_factory_t*)
{
    return 1;
}

const clap_preset_discovery_provider_descriptor_t* factoryDescriptor(const clap_preset_discovery_factory_t*,
                                                                     uint32_t index)
{
    return index == 0 ? &kProvider : nullptr;
}

const clap_preset_discovery_provider_t* factoryCreate(const clap_preset_discovery_factory_t*,
                                                      const clap_preset_discovery_indexer_t* indexer, const char* id)
{
    if (! indexer || std::strcmp(id, kProvider.id) != 0)
        return nullptr;
    auto* p = new (std::nothrow) Provider{};
    if (! p)
        return nullptr;
    p->indexer = indexer;
    p->clap = {&kProvider, p, providerInit, providerDestroy, providerMetadata, providerExtension};
    return &p->clap;
}
} // namespace

const clap_preset_discovery_factory_t kPresetDiscoveryFactory = {factoryCount, factoryDescriptor, factoryCreate};

} // namespace kerf
