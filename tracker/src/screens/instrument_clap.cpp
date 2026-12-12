#include "screen_instrument.h"
#include "clap_host.h"
#include "corelib_gfx.h"
#include "app.h"
#include "edit_history.h"
#include "field_style.h"
#include "selection_popup.h"
#include "clap_parameter_picker.h"
#include "clap_preset_picker.h"
#include "utils.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "external/clap/include/clap/ext/params.h"

static std::vector<chipnomad::clap_host::Descriptor> pluginDescriptors;
static std::vector<chipnomad::clap_host::Parameter> pluginParameters;
static std::unordered_map<uint32_t, size_t> parameterIndices;
static std::vector<SelectionItem> pluginItems;
static ClapParameterPicker parameterPicker;
static ClapPresetPicker presetPicker;
static chipnomad::clap_host::Descriptor presetDescriptor;
static std::unordered_map<std::string, int> lastParameterSelections;
static std::string cachedPluginId;
static std::string cachedPluginName;
static bool pluginAvailable;
static int popupSlot;
static int popupAdsrSlot;
static int pluginButtonDown;
static int parameterButtonDown;

static ClapPluginConfig& config() {
  return chipnomadState->project.instruments[cInstrument].chip.clap;
}

static const chipnomad::clap_host::Parameter* selectedParameter(int slot) {
  if (!clapParameterAssigned(config(), slot)) return nullptr;
  const auto found = parameterIndices.find(config().parameterIds[slot]);
  return found == parameterIndices.end() ? nullptr : &pluginParameters[found->second];
}

static const chipnomad::clap_host::Parameter* parameterById(uint32_t id) {
  const auto found = parameterIndices.find(id);
  return found == parameterIndices.end() ? nullptr : &pluginParameters[found->second];
}

static int parameterSlot(int col, int row) {
  return row - 4 + (col >= 2 ? CLAP_INSTRUMENT_PARAMETER_COUNT / 2 : 0);
}

static std::string normalizedParameterName(const std::string& name) {
  std::string normalized;
  for (unsigned char ch : name)
    if (std::isalnum(ch)) normalized.push_back((char)std::tolower(ch));
  return normalized;
}

static int commonParameterRole(const chipnomad::clap_host::Parameter& parameter) {
  const std::string name = normalizedParameterName(parameter.name);
  const std::string module = normalizedParameterName(parameter.module);
  if (name.find("cutoff") != std::string::npos ||
      (module.find("filter") != std::string::npos &&
       (name.find("frequency") != std::string::npos || name.find("freq") != std::string::npos)))
    return 0;
  if (name.find("resonance") != std::string::npos || name.find("reso") != std::string::npos ||
      (module.find("filter") != std::string::npos && name == "q"))
    return 1;
  if (name.find("attack") != std::string::npos) return 2;
  if (name.find("decay") != std::string::npos) return 3;
  if (name.find("sustain") != std::string::npos) return 4;
  if (name.find("release") != std::string::npos) return 5;
  return -1;
}

static double normalizedParameterValue(const chipnomad::clap_host::Parameter& parameter) {
  const double range = parameter.max_value - parameter.min_value;
  const double value = parameter.value_available ? parameter.value : parameter.default_value;
  return std::isfinite(value) && range > 0
    ? std::clamp((value - parameter.min_value) / range, 0.0, 1.0) : 0.0;
}

static void storeAdsrParameter(int role, const chipnomad::clap_host::Parameter& parameter,
                               double normalized) {
  const int slot = role - 2;
  config().adsrParameterMask |= (uint8_t)(1u << slot);
  config().adsrParameterIds[slot] = parameter.id;
  config().adsrParameterValues[slot] = std::clamp(normalized, 0.0, 1.0);
}

static bool isAdsrParameterId(uint32_t id) {
  for (int slot = 0; slot < CLAP_ADSR_PARAMETER_COUNT; ++slot)
    if ((config().adsrParameterMask & (1u << slot)) &&
        config().adsrParameterIds[slot] == id) return true;
  return false;
}

static bool migrateLegacyAdsrParameters() {
  if (config().adsrParameterMappingVersion) return false;
  int matches[CLAP_ADSR_PARAMETER_COUNT] = {-1, -1, -1, -1};
  bool remove[CLAP_INSTRUMENT_PARAMETER_COUNT] = {};
  for (int i = 0; i < config().parameterCount; ++i) {
    const auto* parameter = selectedParameter(i);
    if (!parameter) continue;
    const int role = commonParameterRole(*parameter);
    if (role >= 2 && matches[role - 2] < 0) matches[role - 2] = i;
  }
  for (int role = 0; role < CLAP_ADSR_PARAMETER_COUNT; ++role) {
    const int selected = matches[role];
    if (selected >= 0) {
      const auto* parameter = selectedParameter(selected);
      storeAdsrParameter(role + 2, *parameter, config().parameterValues[selected]);
      remove[selected] = true;
      continue;
    }
    for (const auto& parameter : pluginParameters) {
      if (commonParameterRole(parameter) != role + 2 ||
          (parameter.flags & (CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_READONLY)) ||
          parameter.max_value <= parameter.min_value) continue;
      storeAdsrParameter(role + 2, parameter, normalizedParameterValue(parameter));
      break;
    }
  }
  unsigned output = 0;
  for (unsigned i = 0; i < config().parameterCount; ++i) {
    if (remove[i]) continue;
    if (output != i) {
      config().parameterIds[output] = config().parameterIds[i];
      std::memcpy(config().parameterNames[output], config().parameterNames[i],
                  sizeof(config().parameterNames[output]));
      config().parameterValues[output] = config().parameterValues[i];
    }
    ++output;
  }
  config().parameterCount = (uint8_t)output;
  config().adsrParameterMappingVersion = 1;
  projectModified = 1;
  appPublishProjectEdit();
  return true;
}

static void autoSelectCommonParameters() {
  int matches[6] = {-1, -1, -1, -1, -1, -1};
  for (int i = 0; i < (int)pluginParameters.size(); ++i) {
    const auto& parameter = pluginParameters[i];
    if (parameter.flags & (CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_READONLY) ||
        parameter.max_value <= parameter.min_value) continue;
    const int role = commonParameterRole(parameter);
    if (role >= 0 && matches[role] < 0) matches[role] = i;
  }
  for (int role = 0; role < 2; ++role) {
    if (matches[role] < 0) continue;
    const auto& parameter = pluginParameters[matches[role]];
    const int slot = config().parameterCount++;
    config().parameterIds[slot] = parameter.id;
    std::snprintf(config().parameterNames[slot],
      sizeof(config().parameterNames[slot]), "%s", parameter.name.c_str());
    for (char& ch : config().parameterNames[slot])
      if ((unsigned char)ch < 32 || (unsigned char)ch == 127) ch = ' ';
    config().parameterValues[slot] = normalizedParameterValue(parameter);
  }
  for (int role = 2; role < 6; ++role) {
    if (matches[role] < 0) continue;
    const auto& parameter = pluginParameters[matches[role]];
    storeAdsrParameter(role, parameter, normalizedParameterValue(parameter));
  }
  config().adsrParameterMappingVersion = 1;
  clapUpdateModulatableParameters(config(), pluginParameters);
}

static void refreshParameters() {
  if (cachedPluginId != config().pluginId) {
    cachedPluginId = config().pluginId;
    pluginParameters.clear();
    parameterIndices.clear();
    pluginAvailable = false;
    if (!cachedPluginId.empty()) {
      bool found = false;
      for (const auto& descriptor : chipnomad::clap_host::scan()) {
        if (descriptor.id != cachedPluginId || !descriptor.instrument) continue;
        found = true;
        std::string error;
        auto plugin = chipnomad::clap_host::Plugin::open(descriptor.path, descriptor.id, &error);
        if (!plugin) {
          screenMessage(MESSAGE_TIME_ERROR, "CLAP: %s", error.c_str());
          continue;
        }
        if (config().stateSize > CLAP_STATE_CAPACITY) {
          screenMessage(MESSAGE_TIME_ERROR, "Invalid CLAP state size");
          break;
        }
        if (config().stateSize) {
          std::vector<uint8_t> state(config().stateSize);
          if (!clapStateCopy(config().stateHandle, state.data(), config().stateSize) ||
              !plugin->load_state(state))
            screenMessage(MESSAGE_TIME_ERROR, "CLAP state could not be restored");
        }
        pluginParameters = plugin->parameters();
        parameterIndices.reserve(pluginParameters.size());
        for (size_t i = 0; i < pluginParameters.size(); ++i)
          parameterIndices.emplace(pluginParameters[i].id, i);
        cachedPluginName = descriptor.name;
        pluginAvailable = true;
        break;
      }
      if (!found) screenMessage(MESSAGE_TIME_ERROR, "CLAP plugin not found");
    }
    if (!pluginAvailable) cachedPluginName.clear();
  }
  if (pluginAvailable) {
    migrateLegacyAdsrParameters();
    const auto previousParameters = config().modulatableParameterMask;
    const auto previousAdsr = config().modulatableAdsrMask;
    clapUpdateModulatableParameters(config(), pluginParameters);
    if (previousParameters != config().modulatableParameterMask ||
        previousAdsr != config().modulatableAdsrMask) {
      projectModified = 1;
      appPublishProjectEdit();
    }
  }
}

static int columns(int row) {
  if (row < 3) return instrumentCommonColumnCount(row);
  if (row == 10) return CLAP_ADSR_PARAMETER_COUNT * 2;
  return row == 3 ? 2 : 4;
}

static void drawStatic() {
  refreshParameters();
  instrumentCommonDrawStatic();
  gfxSetFgColor(appSettings.colorScheme.textTitles);
  gfxPrint(0, 6, "Plugin");
  gfxPrint(0, 14, "ADSR");
}

static void drawCursor(int col, int row) {
  if (row < 3) {
    instrumentCommonDrawCursor(col, row);
    return;
  }
  if (row == 3) {
    gfxCursor(col ? 26 : 8, 6, col ? 6 : 16);
    return;
  }
  if (row == 10) {
    gfxCursor(6 + (col / 2) * 5 + (col % 2), 14, col % 2 ? 2 : 1);
    return;
  }
  static const int x[] = {0, 12, 17, 29};
  static const int width[] = {11, 2, 11, 2};
  gfxCursor(x[col], row + 3, width[col]);
}

void instrumentClapDrawEnvelopePreview() {
  gfxClearRect(6, 15, 17, 1);
  if (!config().adsrParameterMask) return;
  const auto asByte = [](double value) {
    return (uint8_t)std::clamp((int)(value * 255.0 + 0.5), 0, 255);
  };
  instrumentCommonDrawEnvelopePreview(
    asByte(config().adsrParameterValues[0]), asByte(config().adsrParameterValues[1]),
    asByte(config().adsrParameterValues[2]), asByte(config().adsrParameterValues[3]), 128, 1);
}

static void drawField(int col, int row, CellState state) {
  if (row < 3) {
    instrumentCommonDrawField(col, row, state);
    return;
  }
  const int y = row == 3 ? 6 : row + 3;
  gfxSetFgColor(fieldValueColor(state));
  if (row == 3) {
    if (col) {
      fieldDrawText(26, y, "Preset", 6, state);
      return;
    }
    const char* text = config().pluginId[0]
      ? (pluginAvailable ? cachedPluginName.c_str() : "PLUGIN MISSING")
      : "Choose plugin";
    gfxClearRect(8, y, 16, 1);
    fieldDrawText(8, y, text, 16, state);
    return;
  }
  if (row == 10) {
    static const char* labels[] = {"A", "D", "S", "R"};
    const int slot = col / 2;
    const int labelX = 6 + slot * 5;
    if (!(col % 2)) {
      fieldDrawLabel(labelX, 14, labels[slot], state);
      return;
    }
    gfxSetFgColor(fieldValueColor(state));
    if (config().adsrParameterMask & (1u << slot)) {
      char value[3];
      std::snprintf(value, sizeof(value), "%02X",
        (int)std::clamp(config().adsrParameterValues[slot] * 255.0 + 0.5, 0.0, 255.0));
      gfxPrint(labelX + 1, 14, value);
    } else {
      gfxPrint(labelX + 1, 14, "--");
    }
    instrumentClapDrawEnvelopePreview();
    return;
  }
  const int slot = parameterSlot(col, row);
  const bool parameterNameColumn = col == 0 || col == 2;
  const int x = col >= 2 ? (parameterNameColumn ? 17 : 29) :
    (parameterNameColumn ? 0 : 12);
  const int width = parameterNameColumn ? 11 : 2;
  gfxClearRect(x, y, width, 1);
  if (parameterNameColumn) {
    const auto* parameter = selectedParameter(slot);
    const char* label = parameter ? parameter->name.c_str() :
      (clapParameterAssigned(config(), slot) ? config().parameterNames[slot] : "---");
    fieldDrawText(x, y, label, width, state);
  } else if (clapParameterAssigned(config(), slot)) {
    char value[4];
    std::snprintf(value, sizeof(value), "%02X",
      (int)std::clamp(config().parameterValues[slot] * 255.0 + 0.5, 0.0, 255.0));
    fieldDrawText(x, y, value, width, state);
  }
}

static void selectedPlugin(int index) {
  if (index < 0) {
    screenMessage(0, "%s", chipnomad::clap_host::installation_hint());
    return;
  }
  if (index < 0 || index >= (int)pluginDescriptors.size()) return;
  EditHistoryScope history("CLAP instrument");
  if (!editHistoryCaptureModel(cInstrument)) return;
  const auto& descriptor = pluginDescriptors[index];
  std::memset(&config(), 0, sizeof(config()));
  config().adsrParameterMappingVersion = 1;
  std::snprintf(config().pluginId, sizeof(config().pluginId), "%s", descriptor.id.c_str());
  cachedPluginId.clear();
  refreshParameters();
  if (pluginAvailable) autoSelectCommonParameters();
  projectModified = 1;
  appPublishProjectEdit();
  screenSetup(&screenInstrument, cInstrument);
}

static void cancelPluginSelection() {
  screenSetup(&screenInstrument, cInstrument);
}

static void selectedNativePreset(int index) {
  if (index < 0 || index >= (int)presetPicker.presets.size()) return;
  EditHistoryScope history("CLAP native preset");
  if (!editHistoryCaptureModel(cInstrument)) return;
  std::string error;
  if (!clapLoadNativePreset(presetDescriptor, presetPicker.presets[index], config(), error)) {
    screenSetup(&screenInstrument, cInstrument);
    screenMessage(MESSAGE_TIME_ERROR, "%s", error.c_str());
    return;
  }
  cachedPluginId.clear();
  projectModified = 1;
  appPublishProjectEdit();
  screenSetup(&screenInstrument, cInstrument);
}

static void openNativePresets() {
  for (const auto& descriptor : chipnomad::clap_host::scan()) {
    if (descriptor.id != config().pluginId || !descriptor.instrument) continue;
    std::string error;
    auto plugin = chipnomad::clap_host::Plugin::open(descriptor.path, descriptor.id, &error);
    if (!plugin || !presetPicker.build(*plugin, error)) {
      screenMessage(MESSAGE_TIME_ERROR, "%s", error.empty() ? "No CLAP presets found" : error.c_str());
      return;
    }
    presetDescriptor = descriptor;
    selectionPopupSetup("CLAP PRESETS", presetPicker.items.data(), (int)presetPicker.items.size(),
      -1, selectedNativePreset, cancelPluginSelection, false, nullptr, false, true);
    screenSetup(&screenSelectionPopup, 0);
    if (!error.empty()) screenMessage(MESSAGE_TIME_ERROR, "%s", error.c_str());
    return;
  }
  screenMessage(MESSAGE_TIME_ERROR, "Choose an available CLAP plugin first");
}

static void openPluginSelection() {
  pluginDescriptors.clear();
  pluginItems.clear();
  for (const auto& descriptor : chipnomad::clap_host::scan()) {
    if (!descriptor.instrument) continue;
    pluginDescriptors.push_back(descriptor);
  }
  for (int i = 0; i < (int)pluginDescriptors.size(); ++i)
    pluginItems.push_back({pluginDescriptors[i].name.c_str(), i, nullptr, 0, nullptr});
  if (pluginItems.empty()) {
    const char* hint = chipnomad::clap_host::installation_hint();
    pluginItems.push_back({hint, -1, nullptr, 0, hint});
  }
  selectionPopupSetup("CLAP INSTRUMENT", pluginItems.data(), (int)pluginItems.size(),
                     -1, selectedPlugin, cancelPluginSelection, true);
  screenSetup(&screenSelectionPopup, 0);
}

static void selectedParameterSlot(int index) {
  lastParameterSelections[config().pluginId] = index;
  refreshParameters();
  if (popupSlot < 0 || popupSlot >= CLAP_INSTRUMENT_PARAMETER_COUNT) return;
  EditHistoryScope history("CLAP parameter selection");
  if (!editHistoryCaptureModel(cInstrument)) return;
  if (index < 0) {
    if (!clapParameterAssigned(config(), popupSlot)) {
      screenSetup(&screenInstrument, cInstrument);
      return;
    }
    clapClearParameter(config(), popupSlot);
  } else {
    if (index >= (int)pluginParameters.size() || popupSlot == CLAP_INSTRUMENT_PARAMETER_COUNT) return;
    const auto& parameter = pluginParameters[index];
    if (isAdsrParameterId(parameter.id)) {
      screenMessage(MESSAGE_TIME_ERROR, "Parameter mapped to ADSR");
      screenSetup(&screenInstrument, cInstrument);
      return;
    }
    for (int i = 0; i < config().parameterCount; ++i) {
      if (i != popupSlot && config().parameterIds[i] == parameter.id) {
        screenMessage(MESSAGE_TIME_ERROR, "Parameter already selected");
        screenSetup(&screenInstrument, cInstrument);
        return;
      }
    }
    clapExtendParameters(config(), popupSlot);
    config().parameterIds[popupSlot] = parameter.id;
    std::snprintf(config().parameterNames[popupSlot],
                  sizeof(config().parameterNames[popupSlot]), "%s", parameter.name.c_str());
    for (char& ch : config().parameterNames[popupSlot])
      if ((unsigned char)ch < 32 || (unsigned char)ch == 127) ch = ' ';
    const double range = parameter.max_value - parameter.min_value;
    const double plainValue = parameter.value_available
      ? parameter.value : parameter.default_value;
    config().parameterValues[popupSlot] = range > 0
      ? std::clamp((plainValue - parameter.min_value) / range, 0.0, 1.0) : 0.0;
  }
  clapUpdateModulatableParameters(config(), pluginParameters);
  projectModified = 1;
  appPublishProjectEdit();
  screenSetup(&screenInstrument, cInstrument);
}

static void cancelParameterSelection() {
  lastParameterSelections[config().pluginId] = selectionPopupCurrentValue();
  screenSetup(&screenInstrument, cInstrument);
}

static void openParameterSelection(int slot) {
  refreshParameters();
  if (!pluginAvailable || slot < 0 ||
      slot >= CLAP_INSTRUMENT_PARAMETER_COUNT) return;
  popupSlot = slot;
  std::vector<uint32_t> excluded;
  for (int i = 0; i < CLAP_ADSR_PARAMETER_COUNT; ++i)
    if (config().adsrParameterMask & (1u << i))
      excluded.push_back(config().adsrParameterIds[i]);
  parameterPicker.build(pluginParameters, excluded);
  const auto previous = lastParameterSelections.find(config().pluginId);
  const auto selected = clapParameterAssigned(config(), slot)
    ? parameterIndices.find(config().parameterIds[slot]) : parameterIndices.end();
  const int initial = selected != parameterIndices.end() ? (int)selected->second :
    previous != lastParameterSelections.end() ? previous->second : -1;
  selectionPopupSetup("CLAP MODULE / PARAMETER", parameterPicker.items.data(),
                     (int)parameterPicker.items.size(), initial,
                     selectedParameterSlot, cancelParameterSelection, false, nullptr, false, true);
  screenSetup(&screenSelectionPopup, 0);
}

static void selectedAdsrParameter(int index) {
  refreshParameters();
  const int slot = popupAdsrSlot;
  if (slot < 0 || slot >= CLAP_ADSR_PARAMETER_COUNT ||
      index >= (int)pluginParameters.size()) return;
  if (index < 0 && !(config().adsrParameterMask & (1u << slot))) {
    screenSetup(&screenInstrument, cInstrument);
    return;
  }
  EditHistoryScope history("CLAP ADSR mapping");
  if (!editHistoryCaptureModel(cInstrument)) return;
  if (index < 0) {
    config().adsrParameterMask &= (uint8_t)~(1u << slot);
    config().adsrParameterIds[slot] = 0;
    config().adsrParameterValues[slot] = 0;
  } else {
    const auto& parameter = pluginParameters[index];
    double value = (config().adsrParameterMask & (1u << slot)) &&
                   config().adsrParameterIds[slot] == parameter.id
      ? config().adsrParameterValues[slot] : normalizedParameterValue(parameter);
    for (int i = 0; i < CLAP_ADSR_PARAMETER_COUNT; ++i) {
      if (i != slot && (config().adsrParameterMask & (1u << i)) &&
          config().adsrParameterIds[i] == parameter.id) {
        value = config().adsrParameterValues[i];
        config().adsrParameterMask &= (uint8_t)~(1u << i);
        config().adsrParameterIds[i] = 0;
        config().adsrParameterValues[i] = 0;
        break;
      }
    }
    for (int i = 0; i < config().parameterCount; ++i) {
      if (clapParameterAssigned(config(), i) && config().parameterIds[i] == parameter.id) {
        value = config().parameterValues[i];
        clapClearParameter(config(), i);
        break;
      }
    }
    storeAdsrParameter(slot + 2, parameter, value);
  }
  config().adsrParameterMappingVersion = 1;
  clapUpdateModulatableParameters(config(), pluginParameters);
  projectModified = 1;
  appPublishProjectEdit();
  screenSetup(&screenInstrument, cInstrument);
}

static void openAdsrSelection(int slot) {
  refreshParameters();
  if (!pluginAvailable || slot < 0 || slot >= CLAP_ADSR_PARAMETER_COUNT) {
    screenMessage(MESSAGE_TIME_ERROR, "Choose an available CLAP plugin first");
    return;
  }
  popupAdsrSlot = slot;
  std::vector<uint32_t> excluded;
  for (const auto& parameter : pluginParameters)
    if (!std::isfinite(parameter.min_value) || !std::isfinite(parameter.max_value) ||
        parameter.max_value <= parameter.min_value)
      excluded.push_back(parameter.id);
  parameterPicker.build(pluginParameters, excluded);
  const auto selected = (config().adsrParameterMask & (1u << slot))
    ? parameterIndices.find(config().adsrParameterIds[slot]) : parameterIndices.end();
  const int initial = selected != parameterIndices.end() ? (int)selected->second : -1;
  selectionPopupSetup("CLAP ADSR / PARAMETER", parameterPicker.items.data(),
                     (int)parameterPicker.items.size(), initial,
                     selectedAdsrParameter, cancelPluginSelection, false, nullptr, false, true);
  screenSetup(&screenSelectionPopup, 0);
}

static int editParameterValue(const chipnomad::clap_host::Parameter* parameter,
                             double current, CellEditAction action, double* updated) {
  if (!parameter || parameter->max_value <= parameter->min_value) return 0;
  uint8_t normalized = (uint8_t)std::clamp((int)(current * 255.0 + 0.5), 0, 255);
  if (!edit8noLast(action, &normalized, 16, 0, 255)) return 0;
  double value = normalized / 255.0;
  if (parameter->flags & CLAP_PARAM_IS_STEPPED) {
    const double plainValue = parameter->min_value +
      (parameter->max_value - parameter->min_value) * value;
    value = (std::floor(plainValue + 0.5) - parameter->min_value) /
      (parameter->max_value - parameter->min_value);
  }
  *updated = std::clamp(value, 0.0, 1.0);
  return 1;
}

static int onEdit(int col, int row, CellEditAction action) {
  if (row < 3) return instrumentCommonOnEdit(col, row, action);
  refreshParameters();
  if (row == 10) {
    if (col < 0 || col >= CLAP_ADSR_PARAMETER_COUNT * 2 || !(col % 2)) return 0;
    const int slot = col / 2;
    if (!(config().adsrParameterMask & (1u << slot))) return 0;
    const auto* parameter = parameterById(config().adsrParameterIds[slot]);
    double updated = config().adsrParameterValues[slot];
    if (!editParameterValue(parameter, updated, action, &updated)) return 0;
    EditHistoryScope history("CLAP ADSR parameter");
    if (!editHistoryCaptureModel(cInstrument)) return 0;
    config().adsrParameterValues[slot] = updated;
    projectModified = 1;
    appPublishProjectEdit();
    screenFullRedraw(&screenInstrumentClap);
    return 1;
  }
  if (row < 4 || (col != 1 && col != 3)) return 0;
  const int slot = parameterSlot(col, row);
  const auto* parameter = selectedParameter(slot);
  double updated = config().parameterValues[slot];
  if (!editParameterValue(parameter, updated, action, &updated)) return 0;
  EditHistoryScope history("CLAP parameter");
  if (!editHistoryCaptureModel(cInstrument)) return 0;
  config().parameterValues[slot] = updated;
  projectModified = 1;
  appPublishProjectEdit();
  screenFullRedraw(&screenInstrumentClap);
  return 1;
}

static int onInput(int down, int keys, int) {
  const int row = screenInstrumentClap.cursorRow;
  if (row == 10 && !(screenInstrumentClap.cursorCol % 2)) {
    PopupEditInput input = popupEditInput(down, keys, &parameterButtonDown);
    if (input == PopupEditInput::hold || input == PopupEditInput::cycle) return 1;
    if (input == PopupEditInput::open) {
      openAdsrSelection(screenInstrumentClap.cursorCol / 2);
      return 1;
    }
  } else if (row == 3) {
    PopupEditInput input = popupEditInput(down, keys, &pluginButtonDown);
    if (input == PopupEditInput::hold) return 1;
    if (input == PopupEditInput::open) {
      if (screenInstrumentClap.cursorCol) openNativePresets();
      else openPluginSelection();
      return 1;
    }
  } else if (row >= 4 && row < 10 &&
      (screenInstrumentClap.cursorCol == 0 || screenInstrumentClap.cursorCol == 2 ||
       !clapParameterAssigned(config(), parameterSlot(screenInstrumentClap.cursorCol, row)))) {
    PopupEditInput input = popupEditInput(down, keys, &parameterButtonDown);
    if (input == PopupEditInput::hold) return 1;
    if (input == PopupEditInput::cycle) {
      refreshParameters();
      const int slot = parameterSlot(screenInstrumentClap.cursorCol, row);
      if (!clapParameterAssigned(config(), slot) || !pluginAvailable) return 1;
      std::vector<uint32_t> excluded(config().parameterIds,
        config().parameterIds + config().parameterCount);
      for (int i = 0; i < CLAP_ADSR_PARAMETER_COUNT; ++i)
        if (config().adsrParameterMask & (1u << i))
          excluded.push_back(config().adsrParameterIds[i]);
      const int next = chipnomad::clap_host::adjacent_parameter_index(pluginParameters,
        config().parameterIds[slot], (keys & keyLeft) ? -1 : 1, excluded);
      if (next >= 0) {
        popupSlot = slot;
        selectedParameterSlot(next);
      }
      return 1;
    }
    if (input == PopupEditInput::open) {
      openParameterSelection(parameterSlot(screenInstrumentClap.cursorCol, row));
      return 1;
    }
  }
  return 0;
}

ScreenData screenInstrumentClap = {
  .rows = 11, .cursorRow = 0, .cursorCol = 0, .topRow = 0,
  .selectMode = -1, .selectStartRow = 0, .selectStartCol = 0,
  .selectAnchorRow = 0, .selectAnchorCol = 0,
  .playbackLevel = ScreenPlaybackLevel::none, .getColumnCount = columns,
  .drawStatic = drawStatic, .drawCursor = drawCursor, .drawSelection = nullptr,
  .drawRowHeader = nullptr, .drawColHeader = nullptr, .drawField = drawField,
  .onEdit = onEdit, .onInput = onInput, .onRawInput = nullptr,
  .isCellValid = nullptr, .getLoopRange = nullptr
};
