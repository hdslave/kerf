// SPDX-License-Identifier: MIT
//
// Bundled presets (SPEC 8). Keys are permanent: a host stores them.
#include "plugins.h"
#include "synth.h"

#include <cstring>
#include <new>

namespace kerf
{

// Osc1 Osc2 Detune Cutoff Resonance Level Mix1 Mix2 Sub Noise Drive Mode
// Attack Decay Sustain Release FilterEnv KeyTrack Glide LfoRate LfoPitch LfoFilter Pulse Sync DriveCurve InputTrim VelocityFilter
// PitchStart PitchDecay Osc2Phase Trigger FilterDecay LfoPhase NoteBlend Osc2Interval SubInterval Tuning
const SynthPreset kSynthPresets[] = {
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
const uint32_t kSynthPresetCount = sizeof kSynthPresets / sizeof kSynthPresets[0];

namespace
{
const clap_preset_discovery_provider_descriptor_t kProvider = {CLAP_VERSION_INIT, "com.hdslave.kerf.presets",
                                                               "hdslave Kerf", "hdslave"};

struct Provider
{
    clap_preset_discovery_provider_t clap;
    const clap_preset_discovery_indexer_t* indexer;
};

bool providerInit(const clap_preset_discovery_provider_t* p)
{
    const auto* indexer = static_cast<Provider*>(p->provider_data)->indexer;
    const clap_preset_discovery_location_t location = {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "hdslave Kerf",
                                                       CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
    return indexer->declare_location(indexer, &location);
}

void providerDestroy(const clap_preset_discovery_provider_t* p)
{
    delete static_cast<Provider*>(p->provider_data);
}

bool providerMetadata(const clap_preset_discovery_provider_t*, uint32_t kind, const char* location,
                      const clap_preset_discovery_metadata_receiver_t* receiver)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location)
        return false;
    const clap_universal_plugin_id_t synth = {"clap", kSynthDescriptor.id};
    for (uint32_t i = 0; i < kSynthPresetCount; ++i)
    {
        if (! receiver->begin_preset(receiver, kSynthPresets[i].name, kSynthPresets[i].key))
            break;
        receiver->add_plugin_id(receiver, &synth);
        receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
    }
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
