#pragma once

#include "clap_parameter_picker.h"
#include <cmath>

struct ClapPresetPicker {
  std::vector<chipnomad::clap_host::Preset> presets;
  std::map<std::string, std::vector<SelectionItem>> groups;
  std::vector<SelectionItem> items;

  bool build(const chipnomad::clap_host::Plugin& plugin, std::string& error) {
    items.clear();
    groups.clear();
    presets = plugin.presets(error);
    for (int i = 0; i < (int)presets.size(); ++i)
      groups[presets[i].group].push_back({presets[i].name.c_str(), i, nullptr, 0,
        presets[i].location.empty() ? nullptr : presets[i].location.c_str()});
    for (const auto& group : groups)
      items.push_back({group.first.c_str(), -1 - (int)items.size(),
        group.second.data(), (int)group.second.size(), nullptr});
    return !items.empty();
  }
};

inline bool clapLoadNativePreset(const chipnomad::clap_host::Descriptor& descriptor,
    const chipnomad::clap_host::Preset& preset, ClapPluginConfig& config, std::string& error) {
  auto plugin = chipnomad::clap_host::Plugin::open(descriptor.path, descriptor.id, &error);
  if (!plugin || !plugin->load_preset(preset, error)) return false;
  std::vector<uint8_t> state;
  if (!plugin->save_state(state)) {
    error = "Plugin cannot save the loaded CLAP preset state";
    return false;
  }
  if (state.empty() || state.size() > CLAP_STATE_CAPACITY) {
    error = "CLAP preset state exceeds the 4 MiB limit or is empty";
    return false;
  }
  auto updated = config;
  const auto parameters = plugin->parameters();
  uint16_t resolvedParameters = 0;
  uint8_t resolvedAdsr = 0;
  for (const auto& parameter : parameters) {
    if (!parameter.value_available) continue;
    const double range = parameter.max_value - parameter.min_value;
    if (!std::isfinite(parameter.value) || !std::isfinite(range) || range < 0) continue;
    const double value = range > 0
      ? std::clamp((parameter.value - parameter.min_value) / range, 0.0, 1.0) : 0.0;
    for (int slot = 0; slot < updated.parameterCount; ++slot)
      if (updated.parameterIds[slot] == parameter.id) {
        updated.parameterValues[slot] = value;
        resolvedParameters |= (uint16_t)(1u << slot);
      }
    for (int slot = 0; slot < CLAP_ADSR_PARAMETER_COUNT; ++slot)
      if ((updated.adsrParameterMask & (1u << slot)) &&
          updated.adsrParameterIds[slot] == parameter.id) {
        updated.adsrParameterValues[slot] = value;
        resolvedAdsr |= (uint8_t)(1u << slot);
      }
  }
  uint16_t expectedParameters = 0;
  for (int slot = 0; slot < updated.parameterCount; ++slot)
    if (clapParameterAssigned(updated, slot)) expectedParameters |= (uint16_t)(1u << slot);
  if (resolvedParameters != expectedParameters ||
      resolvedAdsr != updated.adsrParameterMask) {
    error = "Cannot read selected CLAP preset parameters";
    return false;
  }
  clapUpdateModulatableParameters(updated, parameters);
  if (!clapStateStore(state.data(), (uint32_t)state.size(), &updated.stateHandle)) {
    error = "CLAP state pool is full";
    return false;
  }
  updated.stateSize = (uint32_t)state.size();
  config = updated;
  return true;
}
