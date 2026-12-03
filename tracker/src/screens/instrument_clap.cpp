#include "screen_instrument.h"
#include "clap_host.h"
#include "corelib_gfx.h"
#include "edit_history.h"
#include "field_style.h"
#include "selection_popup.h"
#include "utils.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "external/clap/include/clap/ext/params.h"

static std::vector<chipnomad::clap_host::Descriptor> pluginDescriptors;
static std::vector<chipnomad::clap_host::Parameter> pluginParameters;
static std::vector<SelectionItem> pluginItems;
static std::vector<SelectionItem> parameterItems;
static std::string cachedPluginId;
static std::string cachedPluginName;
static bool pluginAvailable;
static int popupSlot;
static int pluginButtonDown;
static int parameterButtonDown;

static ClapPluginConfig& config() {
  return chipnomadState->project.instruments[cInstrument].chip.clap;
}

static const chipnomad::clap_host::Parameter* selectedParameter(int slot) {
  if (slot < 0 || slot >= config().parameterCount) return nullptr;
  for (const auto& parameter : pluginParameters)
    if (parameter.id == config().parameterIds[slot]) return &parameter;
  return nullptr;
}

static void refreshParameters() {
  if (cachedPluginId == config().pluginId) return;
  cachedPluginId = config().pluginId;
  pluginParameters.clear();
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
      cachedPluginName = descriptor.name;
      pluginAvailable = true;
      break;
    }
    if (!found) screenMessage(MESSAGE_TIME_ERROR, "CLAP plugin not found");
  }
  if (!pluginAvailable) cachedPluginName.clear();
}

static int columns(int row) {
  if (row < 3) return instrumentCommonColumnCount(row);
  return row == 3 ? 1 : 2;
}

static void drawStatic() {
  refreshParameters();
  instrumentCommonDrawStatic();
  gfxSetFgColor(appSettings.colorScheme.textTitles);
  gfxPrint(0, 6, "Plugin");
  gfxPrint(0, 7, "CLAP");
  for (int slot = 0; slot < CLAP_SELECTED_PARAMETER_COUNT; ++slot)
    gfxPrintf(0, 8 + slot, "P%d", slot + 1);
}

static void drawCursor(int col, int row) {
  if (row < 3) {
    instrumentCommonDrawCursor(col, row);
    return;
  }
  const int y = row == 3 ? 6 : row + 4;
  gfxCursor(col ? kColumnValueX[0] : 0, y, col ? kFieldNumberWidth : 12);
}

static void drawField(int col, int row, CellState state) {
  if (row < 3) {
    instrumentCommonDrawField(col, row, state);
    return;
  }
  const int y = row == 3 ? 6 : row + 4;
  const int x = col ? kColumnValueX[0] : 0;
  gfxSetFgColor(fieldValueColor(state));
  gfxClearRect(x, y, col ? kFieldNumberWidth : kColumnValueX[0] - x, 1);
  if (row == 3) {
    const char* text = config().pluginId[0]
      ? (pluginAvailable ? cachedPluginName.c_str() : "PLUGIN MISSING")
      : "Choose plugin";
    fieldDrawText(x, y, text, col ? kFieldNumberWidth : kColumnValueX[0] - x, state);
    return;
  }
  const int slot = row - 4;
  if (!col) {
    const auto* parameter = selectedParameter(slot);
    const char* label = parameter ? parameter->name.c_str() :
      (slot < config().parameterCount ? "Missing parameter" :
       (pluginAvailable && slot == config().parameterCount ? "Add parameter" : "---"));
    fieldDrawText(x, y, label, kColumnValueX[0], state);
  } else if (const auto* parameter = selectedParameter(slot)) {
    char value[24];
    const double plainValue = parameter->min_value +
      (parameter->max_value - parameter->min_value) * config().parameterValues[slot];
    std::snprintf(value, sizeof(value), "%.5g", plainValue);
    fieldDrawText(x, y, value, kFieldNumberWidth, state);
  } else if (slot < config().parameterCount) {
    fieldDrawText(x, y, config().parameterNames[slot], kFieldNumberWidth, state);
  }
}

static void selectedPlugin(int index) {
  if (index < 0 || index >= (int)pluginDescriptors.size()) return;
  EditHistoryScope history("CLAP instrument");
  if (!editHistoryCaptureModel(cInstrument)) return;
  const auto& descriptor = pluginDescriptors[index];
  std::memset(&config(), 0, sizeof(config()));
  std::snprintf(config().pluginId, sizeof(config().pluginId), "%s", descriptor.id.c_str());
  cachedPluginId.clear();
  projectModified = 1;
  screenSetup(&screenInstrument, cInstrument);
}

static void cancelPluginSelection() {
  screenSetup(&screenInstrument, cInstrument);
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
    screenMessage(MESSAGE_TIME_ERROR, "No CLAP instruments found");
    return;
  }
  selectionPopupSetup("CLAP INSTRUMENT", pluginItems.data(), (int)pluginItems.size(),
                     -1, selectedPlugin, cancelPluginSelection, true);
  screenSetup(&screenSelectionPopup, 0);
}

static void selectedParameterSlot(int index) {
  refreshParameters();
  if (popupSlot < 0 || popupSlot > config().parameterCount) return;
  if (index < 0) {
    if (popupSlot >= config().parameterCount) return;
    for (int i = popupSlot; i + 1 < config().parameterCount; ++i) {
      config().parameterIds[i] = config().parameterIds[i + 1];
      std::memcpy(config().parameterNames[i], config().parameterNames[i + 1],
                  sizeof(config().parameterNames[i]));
      config().parameterValues[i] = config().parameterValues[i + 1];
    }
    --config().parameterCount;
  } else {
    if (index >= (int)pluginParameters.size() || popupSlot == CLAP_SELECTED_PARAMETER_COUNT) return;
    const auto& parameter = pluginParameters[index];
    for (int i = 0; i < config().parameterCount; ++i) {
      if (i != popupSlot && config().parameterIds[i] == parameter.id) {
        screenMessage(MESSAGE_TIME_ERROR, "Parameter already selected");
        screenSetup(&screenInstrument, cInstrument);
        return;
      }
    }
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
    if (popupSlot == config().parameterCount) ++config().parameterCount;
  }
  projectModified = 1;
  screenSetup(&screenInstrument, cInstrument);
}

static void cancelParameterSelection() {
  screenSetup(&screenInstrument, cInstrument);
}

static void openParameterSelection(int slot) {
  refreshParameters();
  if (!pluginAvailable || slot < 0 || slot > config().parameterCount ||
      slot >= CLAP_SELECTED_PARAMETER_COUNT) return;
  popupSlot = slot;
  parameterItems.clear();
  parameterItems.push_back({"<None>", -1, nullptr, 0, nullptr});
  for (int i = 0; i < (int)pluginParameters.size(); ++i) {
    const auto& parameter = pluginParameters[i];
    if (parameter.flags & (CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_READONLY)) continue;
    parameterItems.push_back({parameter.name.c_str(), i, nullptr, 0, nullptr});
  }
  selectionPopupSetup("CLAP PARAMETER", parameterItems.data(), (int)parameterItems.size(),
                     -1, selectedParameterSlot, cancelParameterSelection, true);
  screenSetup(&screenSelectionPopup, 0);
}

static int onEdit(int col, int row, CellEditAction action) {
  if (row < 3) return instrumentCommonOnEdit(col, row, action);
  refreshParameters();
  if (row < 4 || !col) return 0;
  const int slot = row - 4;
  const auto* parameter = selectedParameter(slot);
  if (!parameter || parameter->max_value <= parameter->min_value) return 0;
  uint8_t normalized = (uint8_t)std::clamp(
    (int)(config().parameterValues[slot] * 255.0 + 0.5), 0, 255);
  if (!edit8noLast(action, &normalized, 1, 0, 255)) return 0;
  double normalizedValue = normalized / 255.0;
  if (parameter->flags & CLAP_PARAM_IS_STEPPED) {
    double value = parameter->min_value +
      (parameter->max_value - parameter->min_value) * normalizedValue;
    normalizedValue = (std::floor(value + 0.5) - parameter->min_value) /
      (parameter->max_value - parameter->min_value);
  }
  EditHistoryScope history("CLAP parameter");
  if (!editHistoryCaptureModel(cInstrument)) return 0;
  config().parameterValues[slot] = std::clamp(normalizedValue, 0.0, 1.0);
  projectModified = 1;
  screenFullRedraw(&screenInstrumentClap);
  return 1;
}

static int onInput(int down, int keys, int) {
  if (!down) return 0;
  const int row = screenInstrumentClap.cursorRow;
  if (row == 3) {
    PopupEditInput input = popupEditInput(down, keys, &pluginButtonDown);
    if (input == PopupEditInput::hold) return 1;
    if (input == PopupEditInput::open) {
      openPluginSelection();
      return 1;
    }
  } else if (row >= 4 && screenInstrumentClap.cursorCol == 0) {
    PopupEditInput input = popupEditInput(down, keys, &parameterButtonDown);
    if (input == PopupEditInput::hold) return 1;
    if (input == PopupEditInput::open) {
      openParameterSelection(row - 4);
      return 1;
    }
  }
  return 0;
}

ScreenData screenInstrumentClap = {
  .rows = 12, .cursorRow = 0, .cursorCol = 0, .topRow = 0,
  .selectMode = -1, .selectStartRow = 0, .selectStartCol = 0,
  .selectAnchorRow = 0, .selectAnchorCol = 0,
  .playbackLevel = ScreenPlaybackLevel::none, .getColumnCount = columns,
  .drawStatic = drawStatic, .drawCursor = drawCursor, .drawSelection = nullptr,
  .drawRowHeader = nullptr, .drawColHeader = nullptr, .drawField = drawField,
  .onEdit = onEdit, .onInput = onInput, .onRawInput = nullptr,
  .isCellValid = nullptr, .getLoopRange = nullptr
};
