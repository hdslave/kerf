// SPDX-License-Identifier: MIT
#pragma once

#include <clap/clap.h>

namespace kerf
{

extern const clap_plugin_descriptor_t kSynthDescriptor;
const clap_plugin_t* createSynth(const clap_host_t* host);
extern const clap_preset_discovery_factory_t kPresetDiscoveryFactory;

} // namespace kerf
