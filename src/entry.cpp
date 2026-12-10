// SPDX-License-Identifier: MIT
//
// The .clap file's one exported symbol, clap_entry (SPEC 1, Format and binary).
#include "plugins.h"

#include <cstring>

namespace
{
const clap_plugin_descriptor_t* const kPlugins[] = {&kerf::kSynthDescriptor};
constexpr uint32_t kPluginCount = sizeof kPlugins / sizeof kPlugins[0];

uint32_t pluginCount(const clap_plugin_factory_t*)
{
    return kPluginCount;
}

const clap_plugin_descriptor_t* pluginDescriptor(const clap_plugin_factory_t*, uint32_t index)
{
    return index < kPluginCount ? kPlugins[index] : nullptr;
}

const clap_plugin_t* createPlugin(const clap_plugin_factory_t*, const clap_host_t* host, const char* id)
{
    if (! host || ! id || ! clap_version_is_compatible(host->clap_version))
        return nullptr;
    if (! std::strcmp(id, kerf::kSynthDescriptor.id))
        return kerf::createSynth(host);
    return nullptr;
}

const clap_plugin_factory_t kPluginFactory = {pluginCount, pluginDescriptor, createPlugin};

bool entryInit(const char*)
{
    return true;
}
void entryDeinit() {}

const void* entryFactory(const char* id)
{
    if (! std::strcmp(id, CLAP_PLUGIN_FACTORY_ID))
        return &kPluginFactory;
    if (! std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID) ||
        ! std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT))
        return &kerf::kPresetDiscoveryFactory;
    return nullptr;
}
} // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, entryInit, entryDeinit, entryFactory};
