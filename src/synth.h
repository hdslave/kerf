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
    kTuning
};
constexpr uint32_t kSynthParamCount = kTuning;
inline uint32_t synthIndex(SynthParam id)
{
    return id - 1;
}

struct SynthPreset
{
    const char* key;
    const char* name;
    double values[kSynthParamCount];
};
extern const SynthPreset kSynthPresets[];
extern const uint32_t kSynthPresetCount;

class Synth;

class SynthScreen
{
  public:
    explicit SynthScreen(Synth& synth) : synth_(synth) {}
    void open(int width, int height);
    void close() { endDrag(); }
    uint32_t paint(Canvas& c, bool full, sixteen_screen_rect_t* dirty, uint32_t maxDirty);
    bool touch(int32_t phase, int32_t x, int32_t y);
    bool selectorTurn(int32_t delta);
    bool selectorPush();

    static const sixteen_plugin_screen_t kVersion2;
    static const sixteen_plugin_screen_v1_t kVersion1;

  private:
    enum Panel
    {
        kBrand, kViews, kVoice, kVolume, kWave1, kWave2, kModes, kPad, kEnv, kMods,
        kBanks, kCard1, kCard2, kCard3, kCard4, kCard5, kCard6, kPanels
    };
    struct View
    {
        double v[kSynthParamCount];
        uint32_t voices;
        SynthParam selected, drag;
        int bank;
        bool fine, pad;
        double get(SynthParam id) const { return v[synthIndex(id)]; }
    };
    enum class Axis { Pending, Horizontal, Vertical, Pad };
    bool differs(Panel panel, const View& a, const View& b) const;
    void draw(Canvas& c, Panel panel, const View& v);
    Rect padArea() const;
    SynthParam card(int slot) const;
    void chooseBank(int bank);
    void edit(SynthParam id, double v, PluginBase::Gesture gesture);
    bool begin(int x, int y);
    void move(int x, int y);
    void endDrag(bool release = false);

    Synth& synth_;
    int width_ = 0, height_ = 0;
    Rect rect_[kPanels];
    View shown_{};
    bool valid_ = false, fullLayout_ = false;
    int bank_ = -1, lastBank_ = 0; // -1 is the Play view
    SynthParam selected_ = kOsc1, drag_{};
    Axis axis_ = Axis::Pending;
    bool started_ = false, fine_ = false;
    int lastX_ = 0, lastY_ = 0;
};

class Synth final : public PluginBase
{
  public:
    explicit Synth(const clap_host_t* host);
    uint32_t voiceMask() const { return voiceMask_.load(std::memory_order_relaxed); }
    SynthScreen& screen() { return screen_; }
    bool loadPreset(const char* key);

    static constexpr uint32_t kVoiceCount = kVoices;

  protected:
    bool onActivate(double sampleRate) override;
    void onReset() override;
    void endScreenGesture() override { screen_.close(); }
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
    float valueOf(SynthParam id) const { return static_cast<float>(value(synthIndex(id))); }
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
};

} // namespace kerf
