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
// Attack Decay Sustain Release FilterEnv KeyTrack Glide LfoRate LfoPitch LfoFilter Pulse Sync
const SynthPreset kSynthPresets[] = {
    {"saw-pad",
     "Saw Pad",
     {0, 0, 0.12, 0.48, 0.18, -14, 0.75, 0.55, 0, 0, 0, 0, 0.45, 0.55, 0.75, 0.55, 0.25, 0.4, 0, 0.25, 0.15, 0.4,
      0.5, 1}},
    {"square-bass",
     "Square Bass",
     {1, 1, 0.05, 0.32, 0.55, -8, 1, 0.35, 0.7, 0, 0.35, 0, 0.02, 0.28, 0.15, 0.25, 0.65, 0.55, 0.15, 0.4, 0, 0.2,
      0.35, 0}},
    {"keys",
     "Keys",
     {2, 0, 0.08, 0.62, 0.12, -12, 0.7, 0.4, 0, 0, 0.1, 0, 0.02, 0.45, 0.4, 0.35, 0.4, 0.5, 0, 0.3, 0.05, 0.15, 0.5,
      0}},
    {"fifth",
     "Fifth",
     {0, 0, 7, 0.5, 0.3, -12, 0.8, 0.8, 0.2, 0, 0.15, 0, 0.08, 0.4, 0.6, 0.4, 0.45, 0.35, 0, 0.2, 0, 0.3, 0.5, 0}},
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
