#include "chipnomad_lib.h"
#include "corelib_gfx.h"
#include "screens.h"
#include "selection_popup.h"
#include "utils.h"
#include "audio_manager.h"
#include "monitor_display.h"
#include "app.h"
#include "clap_host.h"
#include "clap_parameter_picker.h"
#include "clap_preset_picker.h"
#include "screen_track_navigation.h"
#include <stdio.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include "external/clap/include/clap/ext/params.h"

static void fullRedraw();
static int onInput(int, int, int);
static void openClapPluginPicker(int slot);
static int moduleButtonDown;
static int popupSlot;
static int displayedCpuLoad = -1;
static bool master;
static int parameterPopupSlot;
static int parameterButtonDown;
static int presetButtonDown;
static ClapPresetPicker clapPresetPicker;
static chipnomad::clap_host::Descriptor clapPresetDescriptor;
static std::vector<chipnomad::clap_host::Descriptor> clapDescriptors;
static std::vector<chipnomad::clap_host::Parameter> clapParameters[2];
static std::vector<SelectionItem> clapPluginItems;
static ClapParameterPicker clapParameterPicker;
static std::unordered_map<std::string, int> lastClapParameterSelections;
static std::string cachedPluginId[2];
static bool clapPluginAvailable[2];
static constexpr int kClapEffectPickerBase = 0x20000;
static int y(int row) { return 3 + row + (row >= 5 ? 2 : 0); }
static InsertConfig& config(int row) {
  return master ? chipnomadState->project.masterInserts[row / 5] :
                  chipnomadState->project.trackInserts[*pSongTrack][row / 5];
}
static int columns(int row) {
  if (row % 5 == 0 && config(row).module == insertClap) return 3;
  return row % 5 && config(row).module == insertClap ? 4 : 2;
}
static void refreshClapParameters(const InsertConfig& c, int slot) {
  if (c.module != insertClap) {
    cachedPluginId[slot].clear();
    clapParameters[slot].clear();
    clapPluginAvailable[slot] = false;
    return;
  }
  if (cachedPluginId[slot] == c.clap.pluginId) return;
  cachedPluginId[slot] = c.clap.pluginId;
  clapParameters[slot].clear();
  clapPluginAvailable[slot] = false;
  if (!cachedPluginId[slot].empty()) {
    bool found = false;
    for (const auto& descriptor : chipnomad::clap_host::scan()) {
      if (descriptor.id != cachedPluginId[slot] || !descriptor.audio_effect) continue;
      found = true;
      std::string error;
      auto plugin = chipnomad::clap_host::Plugin::open(descriptor.path, descriptor.id, &error);
      if (!plugin) {
        screenMessage(MESSAGE_TIME_ERROR, "CLAP: %s", error.c_str());
        break;
      }
      if (c.clap.stateSize > CLAP_STATE_CAPACITY) {
        screenMessage(MESSAGE_TIME_ERROR, "Invalid CLAP state size");
        break;
      }
      if (c.clap.stateSize) {
        std::vector<uint8_t> state(c.clap.stateSize);
        if (!clapStateCopy(c.clap.stateHandle, state.data(), c.clap.stateSize) ||
            !plugin->load_state(state))
          screenMessage(MESSAGE_TIME_ERROR, "CLAP state could not be restored");
      }
      clapParameters[slot] = plugin->parameters();
      clapPluginAvailable[slot] = true;
      break;
    }
    if (!found) screenMessage(MESSAGE_TIME_ERROR, "CLAP plugin not found");
  }
}
static const chipnomad::clap_host::Parameter* clapParameter(const InsertConfig& c, int chainSlot, int slot) {
  if (slot < 0 || slot >= c.clap.parameterCount) return nullptr;
  for (const auto& parameter : clapParameters[chainSlot])
    if (parameter.id == c.clap.parameterIds[slot]) return &parameter;
  return nullptr;
}
static int parameter(int col, int row) {
  if (row % 5 && config(row).module == insertClap) col /= 2;
  int index = col * 4 + row % 5 - 1;
  if (row % 5 && config(row).module == insertTransient) {
    static const int order[] = {0, 3, 4, 2, 1, 5, 6, 7};
    return order[index];
  }
  return index;
}
static int valid(int col, int row) {
  return row >= 0 && row < 10 && col >= 0 && col < columns(row) &&
         (row % 5 == 0 || insertParameterActive(config(row).module, parameter(col, row), config(row).values[0]));
}
static void drawCpuLoad(int cpuLoad) {
  gfxSetFgColor(appSettings.colorScheme.textTitles);
  gfxClearRect(31, 0, 9, 1);
  gfxPrintf(31, 0, "CPU %03d%%", cpuLoad);
}
static void drawStatic() {
  gfxSetFgColor(appSettings.colorScheme.textTitles);
  if (master) gfxPrint(0, 0, "MASTER FX");
  else gfxPrintf(0, 0, "TRACK %d - INSERT FX", *pSongTrack + 1);
  drawCpuLoad(audioManager.getCpuLoadPercent());
}
static void hint(int col, int row) {
  auto& c = config(row);
  if (row % 5 == 0 && c.module == insertClap && col == 1) {
    screenMessage(0, "EDIT: browse native CLAP presets");
    return;
  }
  int p = parameter(col, row);
  if (row % 5) {
    if (c.module == insertClap) {
      refreshClapParameters(c, row / 5);
      const auto* selected = clapParameter(c, row / 5, p);
      screenMessage(0, "F%d%d %s", row / 5 + 1, p + 1,
                    selected ? selected->name.c_str() : "Select parameter");
      return;
    }
    char decoded[32];
    insertDescribe(decoded, sizeof(decoded), c.module, p, c.values[p]);
    if (c.module == insertTranceGate && p == 0 && c.values[p] >= tranceGateUserFirst)
      screenMessage(0, "%s  EDIT x2: AY wave", decoded);
    else
      screenMessage(0, "F%d%d %s: %s", row / 5 + 1, p + 1,
                    insertDescriptor(c.module).parameters[p].name, decoded);
  } else
    screenMessage(0, "TF%d %s", row / 5 + 1,
                  col ? "Bypass retains settings" : "Select insert module");
}
static void cursor(int col, int row) {
  if (row % 5 == 0 && config(row).module == insertClap) {
    gfxCursor(col == 0 ? 4 : col == 1 ? 17 : 27, y(row), col == 0 ? 11 : col == 1 ? 6 : 3);
    hint(col, row);
    return;
  }
  if (row % 5 && config(row).module == insertClap) {
    gfxCursor(col / 2 * 17 + (col % 2 ? 12 : 2), y(row), col % 2 ? 2 : 10);
    hint(col, row);
    return;
  }
  gfxCursor(row % 5 == 0 ? (col ? 27 : 4) : col * 17 + 12, y(row),
            row % 5 == 0 ? (col ? 3 : 11) : 2);
  hint(col, row);
}
static void field(int col, int row, CellState) {
  auto& c = config(row);
  if (c.module == insertClap) refreshClapParameters(c, row / 5);
  if (row % 5 == 0 && c.module == insertClap && col) {
    gfxSetFgColor(appSettings.colorScheme.textDefault);
    if (col == 1) gfxPrint(17, y(row), "Preset");
    else gfxPrintf(24, y(row), "BP %s", c.bypass ? "ON " : "OFF");
    return;
  }
  if (row % 5 && c.module == insertClap) {
    const int p = parameter(col, row);
    const int x = col / 2 * 17;
    const auto* selected = clapParameter(c, row / 5, p);
    gfxSetFgColor(col % 2 ? appSettings.colorScheme.textValue : appSettings.colorScheme.textLabel);
    if (col % 2) {
      gfxClearRect(x + 12, y(row), 2, 1);
      if (clapParameterAssigned(c.clap, p)) gfxPrintf(x + 12, y(row), "%02X", c.values[p]);
    } else {
      gfxClearRect(x, y(row), 12, 1);
      const char* name = selected ? selected->name.c_str() :
        clapParameterAssigned(c.clap, p) ? c.clap.parameterNames[p] : "---";
      gfxPrintf(x, y(row), "%d %-10.10s", p + 1, name);
    }
    return;
  }
  gfxSetFgColor(appSettings.colorScheme.textDefault);
  int x = col * 17;
  gfxClearRect(x, y(row), 17, 1);
  if (row % 5 == 0) {
    if (!col)
      gfxPrintf(0, y(row), "TF%d %-11s", row / 5 + 1, insertDescriptor(c.module).name);
    else
      gfxPrintf(17, y(row), "Bypass    %s", c.bypass ? "ON " : "OFF");
  } else if (valid(col, row)) {
    int p = parameter(col, row);
    char label[16];
    snprintf(label, sizeof(label), "%s", insertDescriptor(c.module).parameters[p].label);
    if (c.module == insertFormant && p == 0)
      snprintf(label, sizeof(label), "%s", c.values[0] ? "CUSTOM" : "MODE VOW");
    if (c.module == insertFormant && p == 1) {
      char decoded[32];
      insertDescribe(decoded, sizeof(decoded), c.module, p, c.values[p]);
      snprintf(label, sizeof(label), "VOW %.3s", decoded);
    }
    gfxSetFgColor(appSettings.colorScheme.textLabel);
    gfxPrintf(x, y(row), "%d %-8s", p + 1, label);
    gfxSetFgColor(appSettings.colorScheme.textValue);
    gfxPrintf(x + 12, y(row), "%02X", c.values[p]);
  }
}
static int edit(int col, int row, CellEditAction action) {
  if (!valid(col, row)) return 0;
  auto& c = config(row);
  int handled = 0;
  if (row % 5 == 0) {
    if (c.module == insertClap && col == 1) return 0;
    uint8_t v = col ? c.bypass : c.module;
    handled = edit8noLast(action, &v, 1, 0, col ? 1 : insertModuleCount - 1);
    if (handled) {
      if (col)
        c.bypass = v;
      else if (c.module != v) {
        insertSelect(&c, v);
        if (c.module == insertClap) {
          projectModified = 1;
          openClapPluginPicker(row / 5);
          return 1;
        }
      }
    }
  } else {
    int p = parameter(col, row);
    uint8_t v = c.values[p];
    if (c.module == insertClap) {
      if (!(col % 2)) return 0;
      refreshClapParameters(c, row / 5);
      const auto* selected = clapParameter(c, row / 5, p);
      if (!selected || selected->max_value <= selected->min_value ||
          !edit8noLast(action, &v, 16, 0, 255)) return 0;
      insertEdit(&c, p, v);
      c.clap.parameterValues[p] = v / 255.0;
      handled = 1;
    } else {
    const auto& a = insertDescriptor(c.module).parameters[p];
    // Shape/Freeze is a packed byte, discrete for DSP slew rather than an enum.
    const bool packedShapeFreeze = c.module == insertBeads && p == 6;
    const int maximum = c.module == insertTranceGate && (p == 2 || p == 4)
      ? tranceGatePatternLengthLimit(c.values[0]) - 1 : insertParameterMaximum(c.module, p);
    handled = edit8noLast(action, &v,
                          a.mapping == InsertMapping::discrete && !packedShapeFreeze ? 1 : 16,
                          a.mapping == InsertMapping::discrete ? (int)a.minimum : 0, maximum);
    if (handled) insertEdit(&c, p, v);
    }
  }
  if (handled) {
    projectModified = 1;
    fullRedraw();
  }
  return handled;
}
static void noHeader(int, CellState) {}
static ScreenData data = {.rows = 10,
                          .cursorRow = 0,
                          .cursorCol = 0,
                          .topRow = 0,
                          .selectMode = -1,
                          .selectStartRow = 0,
                          .selectStartCol = 0,
                          .selectAnchorRow = 0,
                          .selectAnchorCol = 0,
                          .playbackLevel = ScreenPlaybackLevel::phrase,
                          .getColumnCount = columns,
                          .drawStatic = drawStatic,
                          .drawCursor = cursor,
                          .drawSelection = nullptr,
                          .drawRowHeader = noHeader,
                          .drawColHeader = noHeader,
                          .drawField = field,
                          .onEdit = edit,
                          .onInput = onInput,
                          .onRawInput = nullptr,
                          .isCellValid = valid,
                          .getLoopRange = nullptr};
static void fullRedraw() {
  if (!valid(data.cursorCol, data.cursorRow)) {
    data.cursorRow = (data.cursorRow / 5) * 5;
    data.cursorCol = 0;
  }
  screenFullRedraw(&data);
}
static void selectClapPlugin(int index) {
  if (index < 0) {
    screenMessage(0, "%s", chipnomad::clap_host::installation_hint());
    return;
  }
  index -= kClapEffectPickerBase;
  if (index < 0 || index >= (int)clapDescriptors.size()) return;
  auto& c = config(popupSlot * 5);
  const auto& descriptor = clapDescriptors[index];
  insertSelect(&c, insertClap);
  std::memset(&c.clap, 0, sizeof(c.clap));
  std::snprintf(c.clap.pluginId, sizeof(c.clap.pluginId), "%s", descriptor.id.c_str());
  cachedPluginId[popupSlot].clear();
  projectModified = 1;
  appPublishProjectEdit();
  screenSetup(&screenInsertFX, -1);
}
static void cancelClapPlugin() { screenSetup(&screenInsertFX, -1); }
static void selectClapNativePreset(int index) {
  if (index < 0 || index >= (int)clapPresetPicker.presets.size()) return;
  auto& c = config(popupSlot * 5);
  std::string error;
  if (!clapLoadNativePreset(clapPresetDescriptor, clapPresetPicker.presets[index], c.clap, error)) {
    screenSetup(&screenInsertFX, -1);
    screenMessage(MESSAGE_TIME_ERROR, "%s", error.c_str());
    return;
  }
  for (int slot = 0; slot < c.clap.parameterCount; ++slot)
    c.values[slot] = (uint8_t)std::clamp(c.clap.parameterValues[slot] * 255.0 + 0.5, 0.0, 255.0);
  cachedPluginId[popupSlot].clear();
  projectModified = 1;
  appPublishProjectEdit();
  screenSetup(&screenInsertFX, -1);
}
static void openClapNativePresets(int chainSlot) {
  auto& c = config(chainSlot * 5);
  for (const auto& descriptor : chipnomad::clap_host::scan()) {
    if (descriptor.id != c.clap.pluginId || !descriptor.audio_effect) continue;
    std::string error;
    auto plugin = chipnomad::clap_host::Plugin::open(descriptor.path, descriptor.id, &error);
    if (!plugin || !clapPresetPicker.build(*plugin, error)) {
      screenMessage(MESSAGE_TIME_ERROR, "%s", error.empty() ? "No CLAP presets found" : error.c_str());
      return;
    }
    popupSlot = chainSlot;
    clapPresetDescriptor = descriptor;
    selectionPopupSetup("CLAP PRESETS", clapPresetPicker.items.data(), (int)clapPresetPicker.items.size(),
      -1, selectClapNativePreset, cancelClapPlugin, false, nullptr, false, true);
    screenSetup(&screenSelectionPopup, 0);
    if (!error.empty()) screenMessage(MESSAGE_TIME_ERROR, "%s", error.c_str());
    return;
  }
  screenMessage(MESSAGE_TIME_ERROR, "Choose an available CLAP plugin first");
}
static void refreshClapEffectItems() {
  clapDescriptors.clear();
  clapPluginItems.clear();
  for (const auto& descriptor : chipnomad::clap_host::scan())
    if (descriptor.audio_effect) clapDescriptors.push_back(descriptor);
  for (int i = 0; i < (int)clapDescriptors.size(); ++i)
    clapPluginItems.push_back({clapDescriptors[i].name.c_str(),
      kClapEffectPickerBase + i, nullptr, 0, nullptr});
}
static void openClapPluginPicker(int slot) {
  popupSlot = slot;
  refreshClapEffectItems();
  if (clapPluginItems.empty()) {
    const char* hint = chipnomad::clap_host::installation_hint();
    clapPluginItems.push_back({hint, -1, nullptr, 0, hint});
  }
  selectionPopupSetup("CLAP EFFECT", clapPluginItems.data(), (int)clapPluginItems.size(),
                      -1, selectClapPlugin, cancelClapPlugin, true);
  screenSetup(&screenSelectionPopup, 0);
}
static int selectedClapParameterIndex(const InsertConfig& c, int slot) {
  if (slot < 0 || slot >= c.clap.parameterCount) return -1;
  for (int i = 0; i < (int)clapParameters[popupSlot].size(); ++i)
    if (clapParameters[popupSlot][i].id == c.clap.parameterIds[slot]) return i;
  return -1;
}
static void selectClapParameter(int index) {
  auto& c = config(popupSlot * 5);
  lastClapParameterSelections[c.clap.pluginId] = index;
  if (parameterPopupSlot < 0 || parameterPopupSlot >= CLAP_SELECTED_PARAMETER_COUNT) return;
  if (index < 0) {
    if (!clapParameterAssigned(c.clap, parameterPopupSlot)) {
      screenSetup(&screenInsertFX, -1);
      return;
    }
    clapClearParameter(c.clap, parameterPopupSlot);
    c.values[parameterPopupSlot] = 0;
    ++c.edits[parameterPopupSlot];
  } else {
    if (index >= (int)clapParameters[popupSlot].size() ||
        parameterPopupSlot >= CLAP_SELECTED_PARAMETER_COUNT) return;
    const auto& parameter = clapParameters[popupSlot][index];
    for (int i = 0; i < c.clap.parameterCount; ++i) {
      if (i != parameterPopupSlot && c.clap.parameterIds[i] == parameter.id) {
        screenMessage(MESSAGE_TIME_ERROR, "Parameter already selected");
        screenSetup(&screenInsertFX, -1);
        return;
      }
    }
    clapExtendParameters(c.clap, parameterPopupSlot);
    c.clap.parameterIds[parameterPopupSlot] = parameter.id;
    const double range = parameter.max_value - parameter.min_value;
    const double value = parameter.value_available ? parameter.value : parameter.default_value;
    const double normalizedValue = range > 0
      ? std::clamp((value - parameter.min_value) / range, 0.0, 1.0) : 0.0;
    c.clap.parameterValues[parameterPopupSlot] = normalizedValue;
    std::snprintf(c.clap.parameterNames[parameterPopupSlot],
                  sizeof(c.clap.parameterNames[parameterPopupSlot]), "%s", parameter.name.c_str());
    for (char& ch : c.clap.parameterNames[parameterPopupSlot])
      if ((unsigned char)ch < 32 || (unsigned char)ch == 127) ch = ' ';
    const int normalized = (int)(normalizedValue * 255.0 + 0.5);
    c.values[parameterPopupSlot] = (uint8_t)std::clamp(normalized, 0, 255);
    ++c.edits[parameterPopupSlot];
  }
  projectModified = 1;
  appPublishProjectEdit();
  screenSetup(&screenInsertFX, -1);
}
static void cancelClapParameter() {
  lastClapParameterSelections[config(popupSlot * 5).clap.pluginId] = selectionPopupCurrentValue();
  screenSetup(&screenInsertFX, -1);
}
static void openClapParameterPicker(int chainSlot, int slot) {
  const auto& c = config(chainSlot * 5);
  refreshClapParameters(c, chainSlot);
  if (!clapPluginAvailable[chainSlot] || slot < 0 ||
      slot >= CLAP_SELECTED_PARAMETER_COUNT) return;
  popupSlot = chainSlot;
  parameterPopupSlot = slot;
  clapParameterPicker.build(clapParameters[chainSlot], {}, true);
  int initial = selectedClapParameterIndex(c, slot);
  const auto previous = lastClapParameterSelections.find(c.clap.pluginId);
  if (!clapParameterAssigned(c.clap, slot) && previous != lastClapParameterSelections.end())
    initial = previous->second;
  selectionPopupSetup("CLAP MODULE / PARAMETER", clapParameterPicker.items.data(),
                      (int)clapParameterPicker.items.size(),
                      initial,
                      selectClapParameter, cancelClapParameter, false, nullptr, false, true);
  screenSetup(&screenSelectionPopup, 0);
}
static void selected(int module) {
  if (module < 0) {
    screenMessage(0, "%s", chipnomad::clap_host::installation_hint());
    return;
  }
  if (module >= kClapEffectPickerBase) {
    selectClapPlugin(module);
    return;
  }
  auto& c = config(popupSlot * 5);
  insertSelect(&c, module);
  projectModified = 1;
  if (module == insertClap) {
    openClapPluginPicker(popupSlot);
    return;
  }
  screenSetup(&screenInsertFX, -1);
}
static void cancelled() { screenSetup(&screenInsertFX, -1); }

static const SelectionItem mix[] = {
  {"Transient", insertTransient, nullptr, 0, nullptr},
  {"EQ", insertParametricEQ, nullptr, 0, nullptr},
  {"Compressor", insertCompressor, nullptr, 0, nullptr},
  {"OTT", insertOTT, nullptr, 0, nullptr},
  {"Fatclipper", insertFinisher, nullptr, 0, nullptr},
};
static const SelectionItem character[] = {
  {"Amp", insertAmp, nullptr, 0, nullptr},
  {"TAPESCAM", insertTape, nullptr, 0, nullptr},
  {"Saturation", insertSaturation, nullptr, 0, nullptr},
  {"Distortion", insertDistortion, nullptr, 0, nullptr},
  {"Destruction", insertDestruction, nullptr, 0, nullptr},
  {"Bitcrusher", insertBitcrusher, nullptr, 0, nullptr},
};
static const SelectionItem modulation[] = {
  {"Chorus", insertChorus, nullptr, 0, nullptr},
  {"Phaser", insertPhaser, nullptr, 0, nullptr},
  {"Flanger", insertFlanger, nullptr, 0, nullptr},
  {"Trance Gate", insertTranceGate, nullptr, 0, nullptr},
};
static const SelectionItem spatial[] = {
  {"Rotary", insertRotary, nullptr, 0, nullptr},
  {"Doubler", insertDoubler, nullptr, 0, nullptr},
  {"Stereo Width", insertStereoWidth, nullptr, 0, nullptr},
};
static const SelectionItem reverb[] = {
  {"Clouds Reverb", insertCloudsReverb, nullptr, 0, nullptr},
  {"Beads Reverb", insertBeadsReverb, nullptr, 0, nullptr},
};
static const SelectionItem delay[] = {
  {"Ping-Pong Delay", insertPingPongDelay, nullptr, 0, nullptr},
  {"Tape Echo", insertTapeEcho, nullptr, 0, nullptr},
  {"Diffusing Echoverb", insertDiffusingEchoverb, nullptr, 0, nullptr},
};
static const SelectionItem texture[] = {
  {"Beads", insertBeads, nullptr, 0, nullptr},
  {"Vowel Filter", insertFormant, nullptr, 0, nullptr},
};
static SelectionItem insertCategories[] = {
  {"OFF", insertOff, nullptr, 0, nullptr},
  {"Mix", -1, mix, (int)(sizeof(mix) / sizeof(mix[0])), nullptr},
  {"Character", -1, character, (int)(sizeof(character) / sizeof(character[0])), nullptr},
  {"Modulation", -1, modulation, (int)(sizeof(modulation) / sizeof(modulation[0])), nullptr},
  {"Spatial", -1, spatial, (int)(sizeof(spatial) / sizeof(spatial[0])), nullptr},
  {"Reverb", -1, reverb, (int)(sizeof(reverb) / sizeof(reverb[0])), nullptr},
  {"Delay", -1, delay, (int)(sizeof(delay) / sizeof(delay[0])), nullptr},
  {"Texture", -1, texture, (int)(sizeof(texture) / sizeof(texture[0])), nullptr},
  {"CLAP", -1, nullptr, 0, nullptr},
};

static void refreshInsertCategories() {
  refreshClapEffectItems();
  auto& category = insertCategories[sizeof(insertCategories) / sizeof(insertCategories[0]) - 1];
  category.children = clapPluginItems.data();
  category.childCount = (int)clapPluginItems.size();
  category.helper = clapPluginItems.empty() ? chipnomad::clap_host::installation_hint() : nullptr;
}

static int selectedInsertPickerValue(const InsertConfig& c) {
  if (c.module != insertClap) return c.module;
  for (int i = 0; i < (int)clapDescriptors.size(); ++i)
    if (!strcmp(c.clap.pluginId, clapDescriptors[i].id.c_str()))
      return kClapEffectPickerBase + i;
  return -1;
}

static int cycleInsertModule(int module, int direction) {
  int modules[insertModuleCount];
  int count = 0;
  for (const auto& category : insertCategories) {
    if (category.label && !strcmp(category.label, "CLAP")) {
      modules[count++] = insertClap;
      continue;
    }
    if (category.value >= 0)
      modules[count++] = category.value;
    for (int child = 0; child < category.childCount; ++child)
      modules[count++] = category.children[child].value;
  }

  for (int i = 0; i < count; ++i) {
    if (modules[i] == module)
      return modules[(i + direction + count) % count];
  }
  return modules[0];
}
static int onInput(int down, int keys, int taps) {
  if (data.cursorRow % 5 == 0 && data.cursorCol == 1 &&
      config(data.cursorRow).module == insertClap) {
    auto input = popupEditInput(down, keys, &presetButtonDown);
    if (input == PopupEditInput::hold) return 1;
    if (input == PopupEditInput::open) {
      openClapNativePresets(data.cursorRow / 5);
      return 1;
    }
  }
  if (down && keys == keyEdit && taps == 2 && data.cursorRow % 5 &&
      parameter(data.cursorCol, data.cursorRow) == 0) {
    const auto& c = config(data.cursorRow);
    if (c.module == insertTranceGate && c.values[0] >= tranceGateUserFirst &&
        c.values[0] < tranceGateUserFirst + tranceGateUserCount) {
      screenAYWavetableOpen(c.values[0] - tranceGateUserFirst, &screenInsertFX);
      return 1;
    }
  }
  if (data.cursorRow % 5 && config(data.cursorRow).module == insertClap &&
      (!(data.cursorCol % 2) || !clapParameterAssigned(config(data.cursorRow).clap,
                                                        parameter(data.cursorCol, data.cursorRow)))) {
    auto input = popupEditInput(down, keys, &parameterButtonDown);
    if (input == PopupEditInput::hold) return 1;
    if (input == PopupEditInput::cycle) {
      auto& c = config(data.cursorRow);
      const int chainSlot = data.cursorRow / 5;
      refreshClapParameters(c, chainSlot);
      const int slot = parameter(data.cursorCol, data.cursorRow);
      if (!clapParameterAssigned(c.clap, slot) || !clapPluginAvailable[chainSlot]) return 1;
      std::vector<uint32_t> excluded(c.clap.parameterIds,
        c.clap.parameterIds + c.clap.parameterCount);
      for (const auto& parameter : clapParameters[chainSlot])
        if (clapBlankParameter(parameter)) excluded.push_back(parameter.id);
      const int next = chipnomad::clap_host::adjacent_parameter_index(
        clapParameters[chainSlot], c.clap.parameterIds[slot],
        (keys & keyLeft) ? -1 : 1, excluded);
      if (next >= 0) {
        popupSlot = chainSlot;
        parameterPopupSlot = slot;
        selectClapParameter(next);
      }
      return 1;
    }
    if (input == PopupEditInput::open) {
      openClapParameterPicker(data.cursorRow / 5, parameter(data.cursorCol, data.cursorRow));
      return 1;
    }
  }
  if (data.cursorRow % 5 == 0 && data.cursorCol == 0) {
    auto input = popupEditInput(down, keys, &moduleButtonDown);
    if (input == PopupEditInput::hold) return 1;
    if (input == PopupEditInput::cycle) {
      auto& c = config(data.cursorRow);
      int next = cycleInsertModule(c.module, (keys & keyLeft) ? -1 : 1);
      insertSelect(&c, next);
      projectModified = 1;
      if (next == insertClap) {
        openClapPluginPicker(data.cursorRow / 5);
        return 1;
      }
      fullRedraw();
      return 1;
    }
    if (input == PopupEditInput::open) {
      popupSlot = data.cursorRow / 5;
      refreshInsertCategories();
      screenMessage(0, "");
      char popupTitle[32];
      snprintf(popupTitle, sizeof(popupTitle), "INSERT MODULE CPU %03d%%",
               audioManager.getCpuLoadPercent());
      selectionPopupSetup(popupTitle, insertCategories,
                          (int)(sizeof(insertCategories) / sizeof(insertCategories[0])),
                          selectedInsertPickerValue(config(data.cursorRow)),
                          selected, cancelled, true);
      screenSetup(&screenSelectionPopup, 0);
      return 1;
    }
  }
  if (down) {
    if (master && keys == keyOpt) {
      screenSetup(&screenMixer, 0);
      return 1;
    }
    if (!master && keys == (keyShift | keyDown)) {
      screenMessage(0, "");
      trackNavigationReturnFromInsert();
      return 1;
    }
    if (!master && (keys == (keyOpt | keyLeft) || keys == (keyOpt | keyRight))) {
      int t = *pSongTrack + (keys & keyRight ? 1 : -1);
      if (t >= 0 && t < chipnomadState->project.tracksCount) {
        *pSongTrack = t;
        fullRedraw();
      }
      return 1;
    }
  }
  return screenInput(&data, down, keys, taps);
}
static void init() {}
static void setup(int) {
  moduleButtonDown = parameterButtonDown = presetButtonDown = 0;
  displayedCpuLoad = -1;
  if (!master && *pSongTrack >= chipnomadState->project.tracksCount) *pSongTrack = 0;
}
static void meterBar(char* bar, int width, float db) {
  const float value = std::isfinite(db) ? std::max(0.0f, std::min(24.0f, db)) : 0.0f;
  const int filled = (int)ceilf(value * width / 24.0f);
  for (int i = 0; i < width; ++i) bar[i] = i < filled ? '#' : '.';
  bar[width] = 0;
}

static void drawInsertMeter(int slot) {
  const int row = slot ? 15 : 8;
  gfxClearRect(0, row, 34, 1);
  const auto& c = config(slot * 5);
  if (c.bypass || (c.module != insertCompressor && c.module != insertFinisher &&
                   c.module != insertOTT)) return;
  const InsertMeter* meter = monitorDisplayInsertMeter(master ? PROJECT_MAX_TRACKS : *pSongTrack, slot);
  const InsertMeter empty{};
  if (!meter || meter->module != c.module) meter = &empty;
  gfxSetFgColor(appSettings.colorScheme.textInfo);
  if (c.module == insertOTT) {
    char bars[3][6];
    for (int band = 0; band < 3; ++band) meterBar(bars[band], 5, fabsf(meter->bandsDb[band]));
    gfxPrintf(0, row, "L%c[%s] M%c[%s] H%c[%s]",
      meter->bandsDb[0] < -0.01f ? '+' : '-', bars[0],
      meter->bandsDb[1] < -0.01f ? '+' : '-', bars[1],
      meter->bandsDb[2] < -0.01f ? '+' : '-', bars[2]);
  } else {
    char reduction[9], clip[9];
    meterBar(reduction, 8, meter->reductionDb);
    meterBar(clip, 8, meter->clipDb);
    if (c.module == insertFinisher)
      gfxPrintf(0, row, "GR[%s] CL[%s]", reduction, clip);
    else
      gfxPrintf(0, row, "GR[%s]", reduction);
  }
}

static void draw() {
  if (master) monitorDisplayDrawMasterHorizontalMeter(0, 1, 34);
  else monitorDisplayDrawTrackHorizontalMeter(*pSongTrack, 0, 1, 34);
  drawInsertMeter(0);
  drawInsertMeter(1);
  // Releasing all buttons clears untimed app messages. Restore the selected
  // field's context here, leaving nonempty notices alone until they expire.
  if (!screenGetActiveMessage()[0]) hint(data.cursorCol, data.cursorRow);
  int cpuLoad = audioManager.getCpuLoadPercent();
  if (cpuLoad != displayedCpuLoad) {
    displayedCpuLoad = cpuLoad;
    drawCpuLoad(cpuLoad);
  }
}
static ScreenPlaybackLevel level() { return ScreenPlaybackLevel::phrase; }
const AppScreen screenInsertFX = {init, setup, fullRedraw, draw, onInput, level};
void screenInsertFXOpenMaster(void) { master = true; screenSetup(&screenInsertFX, -1); }
void screenInsertFXOpenTrack(void) { master = false; screenSetup(&screenInsertFX, -1); }
int screenInsertFXIsMaster(void) { return master; }
