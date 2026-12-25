// SPDX-License-Identifier: MIT
//
// hdslave Kerf. One monophonic voice: two band-limited oscillators, a sub, noise and a resonant multimode filter.
// Oscillator phases, edge detection, drive clamping, envelope/boost and filter coefficients run in NEON registers
// (see engine.h). Parameter ids are permanent.
#pragma once

#include "canvas.h"
#include "dsp.h"
#include "engine.h"
#include "plugin_base.h"
#include "stereo.h"

#include <sixteen/screen-v1.h>

namespace kerf
{

// The order is the order a host without remote-controls pages through, six encoders at a time (SPEC 6).
enum SynthParam : clap_id
{
    kOsc1 = 1,
    kOsc2,
    kDetune,
    kCutoff,
    kResonance,
    kLevel,
    kMix1,
    kMix2,
    kSub,
    kNoise,
    kDrive,
    kMode,
    kAttack,
    kDecay,
    kSustain,
    kRelease,
    kFilterEnv,
    kKeyTrack,
    kGlide,
    kLfoRate,
    kLfoPitch,
    kLfoFilter,
    kPulse,
    kLfoSync,
    kDriveCurve,
    kInputTrim,
    kVelocityFilter,
    kPitchStart,
    kPitchDecay,
    kOsc2Phase,
    kTrigger,
    kFilterDecay,
    kLfoPhase,
    kNoteBlend,
    kOsc2Interval,
    kSubInterval,
    kTuning,
    kOsc1Warp,
    kOsc1WarpAmount,
    kOsc2Warp,
    kOsc2WarpAmount,
    kOsc1Shape,
    kOsc1Morph,
    kOsc2Shape,
    kOsc2Morph,
    kSubShape,
    kSubWidth,
    kNoiseColour,
    kUni1Count,
    kUni1Detune,
    kUni1Blend,
    kUni1Width,
    kUni1Phase,
    kUni1Pan,
    kUni2Count,
    kUni2Detune,
    kUni2Blend,
    kUni2Width,
    kUni2Phase,
    kUni2Pan,
    kFilterA,
    kADrive,
    kAFm,
    kAWet,
    kFilterB,
    kBCutoff,
    kBRes,
    kBDrive,
    kRouting,
    kBWet,
    kEnv2Delay,
    kEnv2Attack,
    kEnv2Hold,
    kEnv2Decay,
    kEnv2Sustain,
    kEnv2Release,
    kEnv3Delay,
    kEnv3Attack,
    kEnv3Hold,
    kEnv3Decay,
    kEnv3Sustain,
    kEnv3Release,
    kLfo2Shape,
    kLfo2Rate,
    kLfo3Shape,
    kLfo3Rate,
    kLfo4Shape,
    kLfo4Rate,
    kMacro1,
    kMacro2,
    kMacro3,
    kMacro4,
    kWheel,
    kModScale,
    kRoute1Source,
    kRoute1Dest,
    kRoute1Depth,
    kRoute2Source,
    kRoute2Dest,
    kRoute2Depth,
    kRoute3Source,
    kRoute3Dest,
    kRoute3Depth,
    kRoute4Source,
    kRoute4Dest,
    kRoute4Depth,
    kRoute5Source,
    kRoute5Dest,
    kRoute5Depth,
    kRoute6Source,
    kRoute6Dest,
    kRoute6Depth,
    kRoute7Source,
    kRoute7Dest,
    kRoute7Depth,
    kRoute8Source,
    kRoute8Dest,
    kRoute8Depth,
};
constexpr uint32_t kSynthParamCount = kRoute8Depth;
constexpr int kSynthBanks = 24;
// The ids from here on are the sound features added after 0.6.7. They take their own render and control paths.
constexpr uint32_t kFirstFeatureParam = kOsc1Warp;
inline uint32_t synthIndex(SynthParam id)
{
    return id - 1;
}

bool factoryPatch(const char* key, const ParamInfo* params, double (&patch)[kSynthParamCount]);

class Synth;

class SynthScreen
{
  public:
    explicit SynthScreen(Synth& synth) : synth_(synth) {}
    void open(int width, int height);
    void close() { endDrag(); pick_ = 0; opened_ = false; valid_ = false; }
    uint32_t paint(Canvas& c, bool full, sixteen_screen_rect_t* dirty, uint32_t maxDirty);
    bool touch(int32_t phase, int32_t x, int32_t y);
    bool selectorTurn(int32_t delta);
    bool selectorPush();
    bool showsFilterB() const { return filterB_; }
    void checkFilters(); // after another sound, which may have only the classic filter, and no tabs

    static const sixteen_plugin_screen_t kVersion2;
    static const sixteen_plugin_screen_v1_t kVersion1;

  private:
    // A page has up to six cells, one or more encoders wide, and a page of routes has eight.
    enum Panel { kBrand, kVoice, kViews, kBanks, kModes, kCell1, kPanels = kCell1 + 8 };
    struct View
    {
        double v[kSynthParamCount];
        uint32_t voices;
        SynthParam selected, drag;
        int bank;
        bool fine, pad, filterB;
        double get(SynthParam id) const { return v[synthIndex(id)]; }
    };
    enum class Axis { Pending, Horizontal, Vertical, Pad };
    bool differs(Panel panel, const View& a, const View& b) const;
    void draw(Canvas& c, Panel panel, const View& v);
    void clearGaps(Canvas& c) const;
    void shadeForPick(Canvas& c, const Rect& cell, int slot, int span) const;
    Rect content() const;
    Rect padArea(int slot) const;
    int padOf(SynthParam across) const;
    SynthParam card(int slot) const;
    bool twoFilters() const;
    void showFilter(bool second);
    int slotAt(int x, int y) const;
    void place();
    void chooseBank(int bank);
    void edit(SynthParam id, double v, PluginBase::Gesture gesture);
    bool begin(int x, int y);
    void pickTarget(int x, int y);
    void finishPick(int dest);
    void move(int x, int y);
    void endDrag(bool release = false);
    void tap(SynthParam id);
    bool taps(SynthParam id) const;
    int handle(bool horizontal) const;

    Synth& synth_;
    int width_ = 0, height_ = 0;
    Rect rect_[16]; // with room to spare: the size of this class places the voice state behind it
    double grip_ = 0; // the value under a finger that holds a handle, also past either end
    [[maybe_unused]] double spare_ = 0;
    View shown_{};
    bool valid_ = false, fullLayout_ = false;
    bool filterB_ = false; // which filter stands in the windows of the pages that show either one
    int bank_ = -1, lastBank_ = 0; // -1 is the Play view
    SynthParam selected_ = kOsc1, drag_{};
    Axis axis_ = Axis::Pending;
    bool started_ = false, fine_ = false;
    uint8_t pick_ = 0; // one-based route, only while choosing its destination
    bool opened_ = false; // this touch opened a page, or brought the encoders to a route
    int lastX_ = 0, lastY_ = 0;
};

class Synth final : public PluginBase
{
  public:
    explicit Synth(const clap_host_t* host);
    uint32_t voiceMask() const { return voiceMask_.load(std::memory_order_relaxed); }
    SynthScreen& screen() { return screen_; }
    bool loadPreset(const char* key);
    clap_id encoder(uint32_t page, uint32_t slot) const override;

    static constexpr uint32_t kVoiceCount = kVoices;

  protected:
    bool onActivate(double sampleRate) override;
    void onReset() override;
    void endScreenGesture() override { screen_.close(); }
    void onPatch() override { screen_.checkFilters(); }
    clap_process_status onProcess(const clap_process_t* p) override;
    const void* onExtension(const char* id) override;
    void onParamChanged(uint32_t index, double value) override;

  private:
    static constexpr uint32_t kChokeFrames = 64;

    void handle(const clap_event_header_t* e, const clap_output_events_t* out);
    void noteOn(const clap_event_note_t& n, const clap_output_events_t* out);
    void noteOff(const clap_event_note_t& n, bool choke, const clap_output_events_t* out);
    void expression(const clap_event_note_expression_t& n);
    void render(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out);
    // Patches with any feature on (synth_features.cpp).
    void renderFeatures(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out);
    void renderStereo(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out);
    void featureParamChanged(clap_id id, double value);
    void endVoice(const VoiceId& id, uint32_t time, const clap_output_events_t* out);
    void updateRate(clap_id id, float value);
    void updateGlide();
    float decayMultiplier(float amount) const;
    void blendNotes(float* left, float* right, uint32_t n);
    void setSourceLevels(bool snap);
    void updateChannelExpression()
    {
        // These values change only on a channel event, a depth edit or note adoption.
        const auto& channel = channels_[sounding_.channel];
        prepared_.frame.bend = channel.bend;
        prepared_.frame.pressure = channel.pressure + (sounding_.velocity - 1.f) * velocityDepth_;
        prepared_.valid = false;
    }
    void updateLfoInc();
    void clearVoices();
    bool voiceRampsSettled() const;
    void advanceControls(uint32_t n);
    bool rampsSettled() const { return ! rampsMoving_ || (voiceRampsSettled() && level_.settled()); }
    float outputGain() const { return smoothDrive_ ? baseLevel_ / (1.f + driveMix_) : baseLevel_; }
    float cutoffHz(float v) const;
    void targetRamp(Ramp& r, float v)
    {
        r.setTarget(v);
        if (! r.settled())
            rampsMoving_ = true;
    }
    float valueOf(SynthParam id) const { return static_cast<float>(appliedValue(synthIndex(id))); }
    void retrigger(float targetSemi, bool keepPitch);
    void adopt(const VoiceId& note, bool fresh);
    int newestHeld() const;

    Voice voice_{};
    // Invalidated on patch changes, note adoption, expression and LFO timing changes.
    Prepared prepared_;
    VoiceId sounding_{};
    VoiceId held_[8]{};
    int heldCount_ = 0;
    uint32_t nextOrder_ = 1;
    Ramp detune_, cutoff_, resonance_, level_;
    Ramp filtEnv_, keyTrack_, lfoPitch_, lfoFilter_;
    Sources sources_;
    float inputTrim_ = 1.f, velocityDepth_ = 0.f;
    float mix1_ = 0.f, mix2_ = 0.f, sub_ = 0.f, noise_ = 0.f;
    bool smoothDrive_ = false;
    float baseLevel_ = 1.f, driveMix_ = 0.f;
    float attackStep_ = 0, decayStep_ = 0, sustain_ = 0, releaseStep_ = 0;
    float glideCoeff_ = 0, lfoInc_ = 0, rate01_ = 0;
    struct Channel
    {
        float bend = 0, pressure = 0;
    };
    Channel channels_[16]{};
    mutable float lastCutoff_ = -1.f;
    mutable float cutoffHz_ = 1000.f;
    // Read on every render, including when the controls are at rest.
    mutable bool rampsMoving_ = false;
    // Any feature on. It sits in the padding after rampsMoving_, on a line every render call reads, so the stock
    // fields keep their offsets and the check adds no data line.
    bool featured_ = false;
    std::atomic<uint32_t> voiceMask_{0};
    uint32_t blendLeft_ = 0;
    float previous_ = 0;
    int wave1_ = 0, wave2_ = 0, mode_ = 0, sync_ = 0;
    double tempo_ = 120;
    // Sampled only on attack. A step lock cannot reset phase mid-note.
    float pitchStart_ = 0, pitchKeep_ = 0;
    uint32_t osc2Phase_ = 0;
    enum Trigger { Auto, Legato, Retrigger } trigger_ = Auto;
    float filterKeep_ = 0, lfoStart_ = 0;
    uint32_t blendLength_ = 0;
    float blendFrom_ = 0, blendStep_ = 0;
    int osc2Interval_ = 0, subInterval_ = -12;
    bool pure_ = false;
    float nextOsc2_ = 1.f, nextSub_ = .5f;
    SynthScreen screen_{*this};
    // Read only while a feature is on. Kept after everything the stock path reads.
    WarpVoice warp_{};
    StereoState stereo_{};
};

} // namespace kerf
