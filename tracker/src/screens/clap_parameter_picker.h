#pragma once

#include "clap_host.h"
#include "project_instruments.h"
#include "selection_popup.h"
#include "external/clap/include/clap/ext/params.h"
#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <vector>

inline bool clapBlankParameter(const chipnomad::clap_host::Parameter& parameter) {
  std::string name = parameter.name;
  std::transform(name.begin(), name.end(), name.begin(),
    [](unsigned char ch) { return (char)std::tolower(ch); });
  return name.empty() || name == "blank";
}

struct ClapParameterPicker {
  std::map<std::string, std::vector<SelectionItem>> modules;
  std::vector<SelectionItem> items;

  void build(const std::vector<chipnomad::clap_host::Parameter>& parameters,
             const std::vector<uint32_t>& excluded = {}, bool hideBlank = false) {
    items.clear();
    modules.clear();
    for (int i = 0; i < (int)parameters.size(); ++i) {
      const auto& parameter = parameters[i];
      if ((parameter.flags & (CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_READONLY)) ||
          (hideBlank && clapBlankParameter(parameter)) ||
          std::find(excluded.begin(), excluded.end(), parameter.id) != excluded.end())
        continue;
      modules[parameter.module.empty() ? "General" : parameter.module].push_back(
        {parameter.name.c_str(), i, nullptr, 0, parameter.module.c_str()});
    }
    items.push_back({"<None>", -1, nullptr, 0, nullptr});
    for (const auto& module : modules)
      items.push_back({module.first.c_str(), -1 - (int)items.size(),
        module.second.data(), (int)module.second.size(), module.first.c_str()});
  }
};

inline void clapUpdateModulatableParameters(ClapPluginConfig& config,
    const std::vector<chipnomad::clap_host::Parameter>& parameters) {
  config.modulatableParameterMask = 0;
  config.modulatableAdsrMask = 0;
  for (const auto& parameter : parameters) {
    if (!(parameter.flags & (CLAP_PARAM_IS_MODULATABLE | CLAP_PARAM_IS_AUTOMATABLE)) ||
        (parameter.flags & (CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_READONLY))) continue;
    for (int slot = 0; slot < config.parameterCount; ++slot)
      if (config.parameterIds[slot] == parameter.id)
        config.modulatableParameterMask |= (uint16_t)(1u << slot);
    for (int slot = 0; slot < CLAP_ADSR_PARAMETER_COUNT; ++slot)
      if ((config.adsrParameterMask & (1u << slot)) &&
          config.adsrParameterIds[slot] == parameter.id)
        config.modulatableAdsrMask |= (uint8_t)(1u << slot);
  }
}
