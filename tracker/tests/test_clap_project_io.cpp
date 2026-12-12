#include "doctest.h"

#include "project.h"
#include "clap_host.h"
#include "clap_preset_picker.h"
#include "chipnomad_lib.h"
#include "screen_instrument.h"
#include "app_ui_mock.h"
#include "external/clap/include/clap/ext/params.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <filesystem>

TEST_CASE("CLAP instrument preset selection and ADSR remapping work in the editor") {
  const char* previousPath = std::getenv("CLAP_PATH");
  const std::string savedPath = previousPath ? previousPath : "";
  const bool hadPath = previousPath != nullptr;
  auto setPath = [](const char* value) {
#ifdef _WIN32
    _putenv_s("CLAP_PATH", value ? value : "");
#else
    if (value) setenv("CLAP_PATH", value, 1); else unsetenv("CLAP_PATH");
#endif
  };
  struct Restore {
    decltype(setPath)& set;
    std::string path;
    bool hadPath;
    ChipNomadState* state;
    const AppScreen* screen;
    int instrument;
    int modified;
    ~Restore() {
      chipnomadDestroy(chipnomadState);
      chipnomadState = state;
      currentScreen = screen;
      cInstrument = instrument;
      projectModified = modified;
      set(hadPath ? path.c_str() : nullptr);
    }
  } restore{setPath, savedPath, hadPath, chipnomadState, currentScreen, cInstrument, projectModified};
  const auto fixtureDirectory = std::filesystem::absolute(CLAP_TEST_PLUGIN_PATH).parent_path().u8string();
  setPath(fixtureDirectory.c_str());
  chipnomadState = chipnomadCreate();
  screensInitAll();
  cInstrument = 0;
  auto& instrument = chipnomadState->project.instruments[0];
  REQUIRE(getInstrumentFunctions(InstrumentType::Clap).init(&instrument) == 0);
  auto& config = instrument.chip.clap;
  std::strcpy(config.pluginId, "org.choochootracker.preset-test");
  config.parameterCount = 1;
  config.parameterIds[0] = 10;
  std::strcpy(config.parameterNames[0], "Cutoff");
  config.adsrParameterMappingVersion = 1;
  config.adsrParameterMask = 1;
  config.adsrParameterIds[0] = 20;
  screenInstrumentClap.drawStatic();
  auto press = [](int key) {
    screenSelectionPopup.onInput(1, key, 1);
    screenSelectionPopup.onInput(0, key, 1);
  };
  auto open = [](int row, int col) {
    screenInstrumentClap.cursorRow = row;
    screenInstrumentClap.cursorCol = col;
    screenInstrumentClap.onInput(1, keyEdit, 1);
    screenInstrumentClap.onInput(0, 0, 1);
  };
  open(3, 1);
  REQUIRE(currentScreen == &screenSelectionPopup);
  CHECK(selectionPopupCurrentValue() == 0);
  press(keyEdit);
  REQUIRE(currentScreen == &screenInstrument);
  CHECK(config.stateSize > 0);
  CHECK(config.parameterValues[0] == doctest::Approx(0.75));
  CHECK(config.adsrParameterValues[0] == doctest::Approx(0.25));

  open(10, 0);
  REQUIRE(currentScreen == &screenSelectionPopup);
  press(keyLeft);
  press(keyDown);
  press(keyRight);
  press(keyEdit);
  REQUIRE(currentScreen == &screenInstrument);
  CHECK(config.adsrParameterIds[0] == 10);
  CHECK(config.adsrParameterValues[0] == doctest::Approx(0.75));
  CHECK(config.parameterCount == 0);
  CHECK(config.modulatableAdsrMask == 1);

  open(10, 2);
  REQUIRE(currentScreen == &screenSelectionPopup);
  press(keyDown);
  press(keyRight);
  press(keyEdit);
  CHECK(config.adsrParameterIds[1] == 20);
  CHECK(config.adsrParameterMask == 3);
  CHECK(screenInstrumentClap.onEdit(3, 10, CellEditAction::increase) == 1);
  const double attackValue = config.adsrParameterValues[1];
  open(10, 4);
  REQUIRE(currentScreen == &screenSelectionPopup);
  press(keyDown);
  press(keyRight);
  press(keyEdit);
  CHECK(config.adsrParameterMask == 5);
  CHECK(config.adsrParameterIds[2] == 20);
  CHECK(config.adsrParameterValues[2] == doctest::Approx(attackValue));

  open(10, 0);
  REQUIRE(currentScreen == &screenSelectionPopup);
  press(keyLeft);
  press(keyUp);
  press(keyUp);
  press(keyEdit);
  CHECK(config.adsrParameterMask == 4);
  CHECK(config.modulatableAdsrMask == 4);
  auto loaded = std::make_unique<Project>();
  projectInit(loaded.get());
  const char* path = "build/tests/clap-remapped-adsr.cni";
  REQUIRE(instrumentSave(&chipnomadState->project, path, 0) == 0);
  REQUIRE(instrumentLoad(loaded.get(), path, 0) == 0);
  CHECK(loaded->instruments[0].chip.clap.adsrParameterMask == 4);
  CHECK(loaded->instruments[0].chip.clap.adsrParameterIds[2] == 20);
  projectFree(loaded.get());
  std::remove(path);
}

TEST_CASE("CLAP instrument and insert configuration survives project save/load") {
  fillFXNames();
  auto saved = std::make_unique<Project>();
  auto loaded = std::make_unique<Project>();
  projectInit(saved.get());
  projectInit(loaded.get());
  saved->chipsCount = saved->tracksCount = 1;
  saved->chipType = ChipType::AY;
  std::strcpy(saved->pitchTable.name, "CLAP test");

  REQUIRE(getInstrumentFunctions(InstrumentType::Clap).init(&saved->instruments[0]) == 0);
  auto& instrument = saved->instruments[0].chip.clap;
  std::strcpy(instrument.pluginId, "org.example.clap-instrument");
  instrument.parameterCount = 1;
  instrument.parameterIds[0] = 1234;
  std::strcpy(instrument.parameterNames[0], "Cutoff");
  instrument.parameterValues[0] = 0.375;
  for (int slot = 1; slot < CLAP_INSTRUMENT_PARAMETER_COUNT; ++slot) {
    instrument.parameterIds[slot] = 1234 + slot;
    std::snprintf(instrument.parameterNames[slot], sizeof(instrument.parameterNames[slot]),
      "Parameter %d", slot + 1);
    instrument.parameterValues[slot] = slot / 12.0;
  }
  instrument.parameterCount = CLAP_INSTRUMENT_PARAMETER_COUNT;
  instrument.modulatableParameterMask = (1u << CLAP_INSTRUMENT_PARAMETER_COUNT) - 1;
  saved->phrases[0].rows[0].fx[0].command = fxCLP16;
  saved->phrases[0].rows[0].fx[0].value = 203;
  const int extraDestination = getInstrumentFunctions(InstrumentType::Clap).modDestinationsCount +
    1 + clapParameterModDestination(11);
  saved->instruments[0].modulation[0].destination = extraDestination;
  FXId extraFX = fxCLP1;
  int extraBase = 0, extraRange = 0;
  InstrumentMotionValue extraValue;
  REQUIRE(instrumentMotionDestination(&saved->instruments[0], extraDestination,
    &extraFX, &extraBase, &extraRange, &extraValue));
  CHECK(extraFX == fxCLP16);
  CHECK(extraBase == 234);
  CHECK(extraRange == 255);
  CHECK(instrumentFXAvailableForInstrument(&saved->instruments[0], fxCLP16));
  instrument.adsrParameterMask = 0x05;
  instrument.modulatableAdsrMask = 0x05;
  instrument.adsrParameterMappingVersion = 1;
  instrument.adsrParameterIds[0] = 5678;
  instrument.adsrParameterValues[0] = 0.5;
  instrument.adsrParameterIds[2] = 8765;
  instrument.adsrParameterValues[2] = 0.75;
  const int clapParameterDestination =
    getInstrumentFunctions(InstrumentType::Clap).modDestinationsCount + 1 +
    genericModFirstClapParameter;
  CHECK(instrumentModDestinationMax(InstrumentType::Clap) >= clapParameterDestination);
  CHECK(instrumentModDestinationAvailable(&saved->instruments[0], clapParameterDestination));
  CHECK(std::strcmp(instrumentModDestinationNameForInstrument(
    &saved->instruments[0], clapParameterDestination), "Cutoff") == 0);
  FXId clapParameterFX = fxCLP1;
  int clapParameterBase = 0, clapParameterRange = 0;
  InstrumentMotionValue clapParameterValue;
  REQUIRE(instrumentMotionDestination(&saved->instruments[0],
    clapParameterDestination, &clapParameterFX, &clapParameterBase,
    &clapParameterRange, &clapParameterValue));
  CHECK(clapParameterFX == fxCLP1);
  CHECK(clapParameterBase == 96);
  CHECK(clapParameterRange == 255);
  CHECK(clapParameterValue == InstrumentMotionValue::raw);
  const int clapAttackDestination =
    getInstrumentFunctions(InstrumentType::Clap).modDestinationsCount + 1 +
    genericModFirstClapADSR;
  CHECK(instrumentModDestinationMax(InstrumentType::Clap) >= clapAttackDestination);
  CHECK(instrumentModDestinationAvailable(&saved->instruments[0], clapAttackDestination));
  CHECK(std::strcmp(instrumentModDestinationNameForInstrument(
    &saved->instruments[0], clapAttackDestination), "Attack") == 0);
  FXId clapAttackFX = fxCLP9;
  int clapAttackBase = 0, clapAttackRange = 0;
  InstrumentMotionValue clapAttackValue;
  REQUIRE(instrumentMotionDestination(&saved->instruments[0], clapAttackDestination,
    &clapAttackFX, &clapAttackBase, &clapAttackRange, &clapAttackValue));
  CHECK(clapAttackFX == fxCLP9);
  CHECK(clapAttackBase == 128);
  CHECK(clapAttackRange == 255);
  CHECK(instrumentFXAvailableForInstrument(&saved->instruments[0], fxCLP9));
  CHECK_FALSE(instrumentFXAvailableForInstrument(&saved->instruments[0], fxCLP10));
  instrument.stateSize = 4;
  const uint8_t instrumentState[] = {0, 0x7f, 0x80, 0xff};
  REQUIRE(clapStateStore(instrumentState, sizeof(instrumentState), &instrument.stateHandle));

  auto& insert = saved->trackInserts[0][0];
  insertSelect(&insert, insertClap);
  std::strcpy(insert.clap.pluginId, "org.example.clap-effect");
  insert.clap.parameterCount = 1;
  insert.clap.parameterIds[0] = 4321;
  std::strcpy(insert.clap.parameterNames[0], "Wet");
  insert.clap.parameterValues[0] = 0.625;
  insert.clap.stateSize = 2;
  const uint8_t insertState[] = {0xa5, 0x5a};
  REQUIRE(clapStateStore(insertState, sizeof(insertState), &insert.clap.stateHandle));

  const char* path = "build/tests/clap-project-roundtrip.cct";
  REQUIRE(projectSave(saved.get(), path) == 0);
  const int loadResult = projectLoad(loaded.get(), path);
  INFO("projectFileError: " << projectFileError);
  REQUIRE(loadResult == 0);

  const auto& restoredInstrument = loaded->instruments[0].chip.clap;
  CHECK(std::strcmp(restoredInstrument.pluginId, "org.example.clap-instrument") == 0);
  REQUIRE(restoredInstrument.parameterCount == CLAP_INSTRUMENT_PARAMETER_COUNT);
  CHECK(restoredInstrument.parameterIds[0] == 1234);
  CHECK(std::strcmp(restoredInstrument.parameterNames[0], "Cutoff") == 0);
  CHECK(restoredInstrument.parameterValues[0] == doctest::Approx(0.375));
  for (int slot = 1; slot < CLAP_INSTRUMENT_PARAMETER_COUNT; ++slot) {
    CHECK(restoredInstrument.parameterIds[slot] == instrument.parameterIds[slot]);
    CHECK(std::strcmp(restoredInstrument.parameterNames[slot], instrument.parameterNames[slot]) == 0);
    CHECK(restoredInstrument.parameterValues[slot] == doctest::Approx(instrument.parameterValues[slot]));
  }
  CHECK(loaded->phrases[0].rows[0].fx[0].command == fxCLP16);
  CHECK(loaded->phrases[0].rows[0].fx[0].value == 203);
  CHECK(loaded->instruments[0].modulation[0].destination == extraDestination);
  CHECK(restoredInstrument.adsrParameterMask == 0x05);
  CHECK(restoredInstrument.modulatableParameterMask == instrument.modulatableParameterMask);
  CHECK(restoredInstrument.modulatableAdsrMask == 0x05);
  CHECK(restoredInstrument.adsrParameterMappingVersion == 1);
  CHECK(restoredInstrument.adsrParameterIds[0] == 5678);
  CHECK(restoredInstrument.adsrParameterValues[0] == doctest::Approx(0.5));
  CHECK(restoredInstrument.adsrParameterIds[2] == 8765);
  CHECK(restoredInstrument.adsrParameterValues[2] == doctest::Approx(0.75));
  CHECK(restoredInstrument.stateSize == 4);
  uint8_t restoredInstrumentState[4] = {};
  REQUIRE(clapStateCopy(restoredInstrument.stateHandle, restoredInstrumentState,
                        restoredInstrument.stateSize));
  CHECK(std::memcmp(restoredInstrumentState, instrumentState, 4) == 0);

  const auto& restoredInsert = loaded->trackInserts[0][0];
  CHECK(restoredInsert.module == insertClap);
  CHECK(std::strcmp(restoredInsert.clap.pluginId, "org.example.clap-effect") == 0);
  REQUIRE(restoredInsert.clap.parameterCount == 1);
  CHECK(restoredInsert.clap.parameterIds[0] == 4321);
  CHECK(std::strcmp(restoredInsert.clap.parameterNames[0], "Wet") == 0);
  CHECK(restoredInsert.clap.parameterValues[0] == doctest::Approx(0.625));
  CHECK(restoredInsert.clap.stateSize == 2);
  uint8_t restoredInsertState[2] = {};
  REQUIRE(clapStateCopy(restoredInsert.clap.stateHandle, restoredInsertState,
                        restoredInsert.clap.stateSize));
  CHECK(std::memcmp(restoredInsertState, insertState, 2) == 0);

  const char* presetPath = "build/tests/clap-selected-parameters.cni";
  REQUIRE(instrumentSave(saved.get(), presetPath, 0) == 0);
  REQUIRE(instrumentLoad(loaded.get(), presetPath, 1) == 0);
  const auto& preset = loaded->instruments[1].chip.clap;
  CHECK(std::strcmp(preset.pluginId, instrument.pluginId) == 0);
  REQUIRE(preset.parameterCount == CLAP_INSTRUMENT_PARAMETER_COUNT);
  for (int slot = 0; slot < preset.parameterCount; ++slot) {
    CHECK(preset.parameterIds[slot] == instrument.parameterIds[slot]);
    CHECK(std::strcmp(preset.parameterNames[slot], instrument.parameterNames[slot]) == 0);
    CHECK(preset.parameterValues[slot] == doctest::Approx(instrument.parameterValues[slot]));
  }
  CHECK(preset.adsrParameterMask == instrument.adsrParameterMask);
  CHECK(preset.adsrParameterIds[0] == instrument.adsrParameterIds[0]);
  CHECK(preset.adsrParameterValues[0] == doctest::Approx(instrument.adsrParameterValues[0]));
  CHECK(preset.modulatableParameterMask == instrument.modulatableParameterMask);
  CHECK(preset.modulatableAdsrMask == instrument.modulatableAdsrMask);
  uint8_t presetState[4]{};
  REQUIRE(clapStateCopy(preset.stateHandle, presetState, preset.stateSize));
  CHECK(std::memcmp(presetState, instrumentState, 4) == 0);
  std::remove(presetPath);
  std::remove(path);
  projectFree(saved.get());
  projectFree(loaded.get());
}

TEST_CASE("Sparse CLAP instrument and insert layouts retain their slots on save and load") {
  fillFXNames();
  auto saved = std::make_unique<Project>();
  auto loaded = std::make_unique<Project>();
  projectInit(saved.get());
  projectInit(loaded.get());
  saved->chipsCount = saved->tracksCount = 1;
  saved->chipType = ChipType::AY;
  std::strcpy(saved->pitchTable.name, "CLAP sparse test");
  REQUIRE(getInstrumentFunctions(InstrumentType::Clap).init(&saved->instruments[0]) == 0);
  auto& instrument = saved->instruments[0].chip.clap;
  std::strcpy(instrument.pluginId, "org.example.instrument");
  instrument.adsrParameterMappingVersion = 1;
  clapExtendParameters(instrument, 5);
  instrument.parameterIds[0] = 0;
  std::strcpy(instrument.parameterNames[0], "Zero");
  instrument.parameterIds[5] = 42;
  std::strcpy(instrument.parameterNames[5], "Last");
  instrument.parameterValues[5] = 0.75;
  instrument.modulatableParameterMask = (1u << 0) | (1u << 5);

  auto& insert = saved->trackInserts[0][0];
  insertSelect(&insert, insertClap);
  std::strcpy(insert.clap.pluginId, "org.example.effect");
  clapExtendParameters(insert.clap, 7);
  insert.clap.parameterIds[7] = 0;
  std::strcpy(insert.clap.parameterNames[7], "Zero");
  insert.clap.parameterValues[7] = 0.5;
  insert.values[7] = 128;

  const char* path = "build/tests/clap-sparse-roundtrip.cct";
  REQUIRE(projectSave(saved.get(), path) == 0);
  REQUIRE(projectLoad(loaded.get(), path) == 0);
  const auto& restored = loaded->instruments[0].chip.clap;
  CHECK(restored.parameterCount == 6);
  CHECK(clapParameterAssigned(restored, 0));
  CHECK(restored.parameterIds[0] == 0);
  for (int slot = 1; slot < 5; ++slot) CHECK_FALSE(clapParameterAssigned(restored, slot));
  CHECK(restored.parameterIds[5] == 42);
  CHECK(restored.parameterValues[5] == doctest::Approx(0.75));
  CHECK(restored.modulatableParameterMask == instrument.modulatableParameterMask);
  const auto& restoredInsert = loaded->trackInserts[0][0];
  CHECK(restoredInsert.clap.parameterCount == 8);
  for (int slot = 0; slot < 7; ++slot) CHECK_FALSE(clapParameterAssigned(restoredInsert.clap, slot));
  CHECK(clapParameterAssigned(restoredInsert.clap, 7));
  CHECK(restoredInsert.clap.parameterIds[7] == 0);
  CHECK(restoredInsert.values[7] == 128);

  const char* presetPath = "build/tests/clap-sparse-instrument.cni";
  REQUIRE(instrumentSave(saved.get(), presetPath, 0) == 0);
  REQUIRE(instrumentLoad(loaded.get(), presetPath, 1) == 0);
  CHECK_FALSE(clapParameterAssigned(loaded->instruments[1].chip.clap, 1));
  CHECK(loaded->instruments[1].chip.clap.parameterIds[5] == 42);
  clapClearParameter(instrument, 0);
  CHECK_FALSE(clapParameterAssigned(instrument, 0));
  CHECK(instrument.parameterIds[5] == 42);
  std::remove(presetPath);
  std::remove(path);
  projectFree(saved.get());
  projectFree(loaded.get());
}

TEST_CASE("CLAP parameter cycling skips unavailable and assigned parameters in both directions") {
  using chipnomad::clap_host::Parameter;
  using chipnomad::clap_host::adjacent_parameter_index;
  std::vector<Parameter> parameters(6);
  for (int i = 0; i < (int)parameters.size(); ++i) {
    parameters[i].id = 100 + i;
    parameters[i].max_value = 1;
  }
  parameters[1].flags = CLAP_PARAM_IS_HIDDEN;
  parameters[2].flags = CLAP_PARAM_IS_READONLY;
  const std::vector<uint32_t> assigned = {100, 104};
  CHECK(adjacent_parameter_index(parameters, 100, 1, assigned) == 3);
  CHECK(adjacent_parameter_index(parameters, 100, -1, assigned) == 5);
  CHECK(adjacent_parameter_index(parameters, 105, 1, {105, 104}) == 0);
  parameters[3].max_value = parameters[3].min_value;
  CHECK(adjacent_parameter_index(parameters, 100, 1, assigned) == 5);
  CHECK(adjacent_parameter_index(parameters, 100, 1, {100, 104, 105}) == -1);
  CHECK(adjacent_parameter_index(parameters, 999, 1, assigned) == -1);
}

TEST_CASE("CLAP native presets discover containers and files, filter plugin IDs and preserve mapped controls") {
  namespace fs = std::filesystem;
  const auto fixturePath = fs::u8path(CLAP_TEST_PLUGIN_PATH);
  const auto directory = fixturePath.parent_path() / "clap-presets";
  fs::create_directories(directory);
  const auto bankPath = directory / "bank.CcTp";
  const auto ignoredPath = directory / "ignored.txt";
  for (const auto& path : {bankPath, ignoredPath}) {
    FILE* file = std::fopen(path.string().c_str(), "wb");
    REQUIRE(file != nullptr);
    std::fputs("fixture", file);
    std::fclose(file);
  }
  chipnomad::clap_host::Descriptor descriptor;
  descriptor.path = fixturePath.u8string();
  descriptor.id = "org.choochootracker.preset-test";
  std::string error;
  auto plugin = chipnomad::clap_host::Plugin::open(descriptor.path, descriptor.id, &error);
  INFO(error);
  REQUIRE(plugin != nullptr);
  ClapPresetPicker picker;
  REQUIRE(picker.build(*plugin, error));
  CHECK(error.empty());
  REQUIRE(picker.presets.size() == 2);
  CHECK(picker.items.size() == 2);
  CHECK(picker.presets[0].name == "Internal pad");
  CHECK(picker.presets[0].location.empty());
  CHECK(picker.presets[0].load_key == "internal");
  CHECK(picker.presets[1].name == "Bank bass");
  CHECK(fs::u8path(picker.presets[1].location).filename() == bankPath.filename());
  CHECK(picker.presets[1].load_key == "bank-key");

  ClapPluginConfig config{};
  std::strcpy(config.pluginId, descriptor.id.c_str());
  config.parameterCount = 1;
  config.parameterIds[0] = 10;
  std::strcpy(config.parameterNames[0], "Chosen cutoff");
  config.adsrParameterMask = config.adsrParameterMappingVersion = 1;
  config.adsrParameterIds[0] = 20;
  REQUIRE(clapLoadNativePreset(descriptor, picker.presets[0], config, error));
  CHECK(error.empty());
  CHECK(config.parameterCount == 1);
  CHECK(config.parameterIds[0] == 10);
  CHECK(std::strcmp(config.parameterNames[0], "Chosen cutoff") == 0);
  CHECK(config.parameterValues[0] == doctest::Approx(0.75));
  CHECK(config.adsrParameterValues[0] == doctest::Approx(0.25));
  CHECK(config.modulatableParameterMask == 1);
  CHECK(config.modulatableAdsrMask == 1);
  std::vector<uint8_t> bytes(config.stateSize);
  REQUIRE(clapStateCopy(config.stateHandle, bytes.data(), config.stateSize));
  REQUIRE(plugin->load_state(bytes));
  CHECK(plugin->parameters()[0].value == doctest::Approx(0.75));

  REQUIRE(clapLoadNativePreset(descriptor, picker.presets[1], config, error));
  CHECK(config.parameterValues[0] == doctest::Approx(0.25));
  CHECK(config.adsrParameterValues[0] == doctest::Approx(0.75));
  const auto before = config;
  auto invalid = picker.presets[0];
  invalid.load_key = "bad";
  CHECK_FALSE(clapLoadNativePreset(descriptor, invalid, config, error));
  CHECK(error == "Fixture preset rejected");
  CHECK(std::memcmp(&before, &config, sizeof(config)) == 0);
  invalid.load_key = "unreadable";
  CHECK_FALSE(clapLoadNativePreset(descriptor, invalid, config, error));
  CHECK(error == "Cannot read selected CLAP preset parameters");
  CHECK(std::memcmp(&before, &config, sizeof(config)) == 0);
  invalid.load_key = "constant";
  REQUIRE(clapLoadNativePreset(descriptor, invalid, config, error));
  CHECK(error.empty());
  CHECK(config.parameterValues[0] == 0.0);
  CHECK(config.adsrParameterValues[0] == 0.0);
  clapExtendParameters(config, 2);
  config.parameterIds[2] = config.parameterIds[0];
  std::strcpy(config.parameterNames[2], config.parameterNames[0]);
  clapClearParameter(config, 0);
  REQUIRE(clapLoadNativePreset(descriptor, picker.presets[0], config, error));
  CHECK_FALSE(clapParameterAssigned(config, 0));
  CHECK_FALSE(clapParameterAssigned(config, 1));
  CHECK(config.parameterIds[2] == 10);
  CHECK(config.parameterValues[2] == doctest::Approx(0.75));
  CHECK(config.modulatableParameterMask == (1u << 2));
  REQUIRE(plugin->activate(48000, 64));
  CHECK_FALSE(plugin->load_preset(picker.presets[0], error));
  CHECK(error.find("Deactivate") != std::string::npos);
  plugin->deactivate();
  fs::remove(bankPath);
  fs::remove(ignoredPath);
}

TEST_CASE("CLAP preset states larger than 64 KiB survive project and instrument files") {
  auto saved = std::make_unique<Project>();
  auto loaded = std::make_unique<Project>();
  projectInit(saved.get());
  projectInit(loaded.get());
  getInstrumentFunctions(InstrumentType::Clap).init(&saved->instruments[0]);
  saved->chipsCount = saved->tracksCount = 1;
  saved->chipType = ChipType::AY;
  std::strcpy(saved->pitchTable.name, "CLAP state test");
  auto& config = saved->instruments[0].chip.clap;
  std::strcpy(config.pluginId, "org.example.large-clap-state");
  config.adsrParameterMappingVersion = 1;
  std::vector<uint8_t> bytes(205660);
  for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = (uint8_t)(i * 17 + 3);
  config.stateSize = (uint32_t)bytes.size();
  REQUIRE(clapStateStore(bytes.data(), config.stateSize, &config.stateHandle));
  auto& insert = saved->trackInserts[0][0];
  insertSelect(&insert, insertClap);
  insert.clap = config;
  const char* projectPath = "build/tests/clap-large-state.cct";
  const char* instrumentPath = "build/tests/clap-large-state.cni";
  REQUIRE(projectSave(saved.get(), projectPath) == 0);
  REQUIRE(instrumentSave(saved.get(), instrumentPath, 0) == 0);
  REQUIRE(projectLoad(loaded.get(), projectPath) == 0);
  REQUIRE(instrumentLoad(loaded.get(), instrumentPath, 1) == 0);
  for (const auto* restored : {&loaded->instruments[0].chip.clap,
       &loaded->instruments[1].chip.clap, &loaded->trackInserts[0][0].clap}) {
    REQUIRE(restored->stateSize == bytes.size());
    std::vector<uint8_t> actual(restored->stateSize);
    REQUIRE(clapStateCopy(restored->stateHandle, actual.data(), restored->stateSize));
    CHECK(actual == bytes);
  }
  uint32_t unchanged = config.stateHandle;
  CHECK_FALSE(clapStateStore(bytes.data(), CLAP_STATE_CAPACITY + 1, &unchanged));
  CHECK(unchanged == config.stateHandle);
  std::remove(projectPath);
  std::remove(instrumentPath);
  projectFree(saved.get());
  projectFree(loaded.get());
}
