#include "doctest.h"
#include "chipnomad_lib.h"
#include "screen_instrument.h"
#include "app_ui_mock.h"
#include "corelib_gfx.h"
#include "clap_parameter_picker.h"
#include "model_catalog.h"
#include "synth/emx_voice.h"
#include "utils.h"
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
struct NativePreviewFixture {
  ChipNomadState* previousState = chipnomadState;
  AppSettings previousSettings = appSettings;
  int previousInstrument = cInstrument;

  NativePreviewFixture() {
    chipnomadState = chipnomadCreate();
    cInstrument = 0;
  }
  ~NativePreviewFixture() {
    chipnomadDestroy(chipnomadState);
    chipnomadState = previousState;
    appSettings = previousSettings;
    cInstrument = previousInstrument;
  }
};
}

TEST_CASE_FIXTURE(NativePreviewFixture, "Bluetribe parameter labels do not retain edit numbers or old labels") {
  auto& instrument = chipnomadState->project.instruments[0];
  getInstrumentFunctions(InstrumentType::EMX).init(&instrument);
  instrument.chip.emx.model = static_cast<uint8_t>(EMXModel::unisonOsc);
  gfxClear();
  screenInstrumentEMX.drawStatic();
  screenInstrumentEMX.drawField(0, 4, CellState::normal);
  screenInstrumentEMX.drawField(0, 5, CellState::normal);
  screenInstrumentEMX.drawField(0, 6, CellState::normal);
  CHECK(std::string(mockGfxCells[7], 6) == "SOURCE");
  CHECK(std::string(mockGfxCells[8], 4) == "WAVE");
  CHECK(std::string(mockGfxCells[9], 8) == "Detune  ");
  CHECK(std::string(mockGfxCells[10], 8) == "PitchOf ");

  instrument.chip.emx.model = static_cast<uint8_t>(EMXModel::waveForm);
  screenInstrumentEMX.drawField(0, 5, CellState::normal);
  CHECK(std::string(mockGfxCells[9], 8) == "Wave    ");
}

TEST_CASE_FIXTURE(NativePreviewFixture, "aChChid displays and edits its Bluetribe oscillator") {
  auto& instrument = chipnomadState->project.instruments[0];
  getInstrumentFunctions(InstrumentType::AChChid).init(&instrument);
  auto& acid = instrument.chip.achchid;
  acid.wave = AChChidWave::bluetribe;
  acid.bluetribeModel = static_cast<uint8_t>(EMXModel::unisonOsc);
  acid.bluetribeWave = 2;
  gfxClear();
  screenInstrumentAChChid.drawStatic();
  for (int row = 3; row < 8; ++row)
    screenInstrumentAChChid.drawField(0, row, CellState::normal);
  CHECK(std::string(mockGfxCells[7] + 8, 9) == "Bluetribe");
  CHECK(std::string(mockGfxCells[8] + 8, 9) == "03 UNISON");
  CHECK(std::string(mockGfxCells[9] + 8, 4) == "5Saw");
  CHECK(std::string(mockGfxCells[10], 6) == "Detune");
  CHECK(std::string(mockGfxCells[11], 7) == "PitchOf");
  CHECK(screenInstrumentAChChid.isCellValid(0, 7));
  const uint16_t oldEdit = acid.bluetribeEdit2;
  REQUIRE(screenInstrumentAChChid.onEdit(0, 7, CellEditAction::increase));
  CHECK(acid.bluetribeEdit2 > oldEdit);
}

TEST_CASE_FIXTURE(NativePreviewFixture, "Bluetribe wave cycling wraps for every model in both editors") {
  auto& instrument = chipnomadState->project.instruments[0];
  for (auto type : {InstrumentType::EMX, InstrumentType::AChChid}) {
    getInstrumentFunctions(type).init(&instrument);
    auto& screen = type == InstrumentType::EMX ? screenInstrumentEMX : screenInstrumentAChChid;
    const int previousRow = screen.cursorRow, previousCol = screen.cursorCol;
    screen.cursorRow = type == InstrumentType::EMX ? 4 : 5;
    screen.cursorCol = 0;
    if (type == InstrumentType::AChChid) instrument.chip.achchid.wave = AChChidWave::bluetribe;
    for (int model = 0; model < static_cast<int>(EMXModel::totalCount); ++model) {
      CAPTURE(int(type));
      CAPTURE(model);
      auto& selectedModel = type == InstrumentType::EMX
        ? instrument.chip.emx.model : instrument.chip.achchid.bluetribeModel;
      auto& wave = type == InstrumentType::EMX
        ? instrument.chip.emx.wave : instrument.chip.achchid.bluetribeWave;
      selectedModel = static_cast<uint8_t>(model);
      const int count = emxWaveCount(selectedModel);
      wave = count ? count - 1 : 0;
      if (model == static_cast<int>(EMXModel::formantOsc)) {
        CHECK_FALSE(screen.onInput(1, keyEdit | keyRight, 1));
        continue;
      }
      CHECK(screen.onInput(1, keyEdit | keyRight, 1));
      CHECK(wave == 0);
      CHECK(screen.onInput(1, keyEdit | keyLeft, 1));
      CHECK(wave == (count ? count - 1 : 0));
      CHECK(selectedModel == model);
    }
    screen.cursorRow = previousRow;
    screen.cursorCol = previousCol;
  }
}

TEST_CASE_FIXTURE(NativePreviewFixture, "Bluetribe Formant exposes its macros without a wave selector") {
  auto& instrument = chipnomadState->project.instruments[0];
  for (auto type : {InstrumentType::EMX, InstrumentType::AChChid}) {
    CAPTURE(int(type));
    getInstrumentFunctions(type).init(&instrument);
    auto& screen = type == InstrumentType::EMX ? screenInstrumentEMX : screenInstrumentAChChid;
    const int first = type == InstrumentType::EMX ? 4 : 5;
    auto& model = type == InstrumentType::EMX
      ? instrument.chip.emx.model : instrument.chip.achchid.bluetribeModel;
    auto& edit1 = type == InstrumentType::EMX
      ? instrument.chip.emx.edit1 : instrument.chip.achchid.bluetribeEdit1;
    auto& edit2 = type == InstrumentType::EMX
      ? instrument.chip.emx.edit2 : instrument.chip.achchid.bluetribeEdit2;
    if (type == InstrumentType::AChChid) instrument.chip.achchid.wave = AChChidWave::bluetribe;
    model = static_cast<uint8_t>(EMXModel::formantOsc);
    edit1 = edit2 = 16384;
    gfxClear();
    screen.drawStatic();
    screen.drawField(0, first, CellState::normal);
    screen.drawField(0, first + 1, CellState::normal);
    const int y = first + 4;
    CHECK(std::string(mockGfxCells[y], strlen(emxEdit1Name(model))) == emxEdit1Name(model));
    CHECK(std::string(mockGfxCells[y + 1], strlen(emxEdit2Name(model))) == emxEdit2Name(model));
    CHECK_FALSE(screen.isCellValid(0, first + 2));
    CHECK(screen.isCellValid(1, first + 2));
    int col, row;
    CHECK((type == InstrumentType::EMX ? instrumentEMXLiveCell : instrumentAChChidLiveCell)(liveSource1, &col, &row));
    CHECK(col == 0);
    CHECK(row == first);
    CHECK((type == InstrumentType::EMX ? instrumentEMXLiveCell : instrumentAChChidLiveCell)(liveSource2, &col, &row));
    CHECK(row == first + 1);
    REQUIRE(screen.onEdit(0, first, CellEditAction::increase));
    CHECK(edit1 > 16384);
    REQUIRE(screen.onEdit(0, first + 1, CellEditAction::increase));
    CHECK(edit2 > 16384);
  }
}

TEST_CASE_FIXTURE(NativePreviewFixture, "Bluetribe chord helper follows chord and voicing in both editors") {
  auto& instrument = chipnomadState->project.instruments[0];
  getInstrumentFunctions(InstrumentType::EMX).init(&instrument);
  auto& emx = instrument.chip.emx;
  emx.model = static_cast<uint8_t>(EMXModel::chordOsc);
  static const char* const names[] = {
    "Major", "6th", "7th", "Maj7", "Maj7b5", "minor", "m6", "m7",
    "mMaj7", "dim", "dim7", "m7b5", "aug", "aug7", "sus4", "sus7"
  };
  for (int i = 0; i < 16; ++i) {
    emx.edit1 = static_cast<uint16_t>((i * 32767 + 16384) / 16);
    emx.edit2 = 16384;
    screenInstrumentEMX.drawCursor(0, 5);
    CHECK(std::string(screenGetActiveMessage()) == std::string("Chord: ") + names[i] + " | Voicing: +0");
  }
  emx.edit2 = 0;
  screenInstrumentEMX.drawCursor(0, 6);
  CHECK(std::string(screenGetActiveMessage()) == "Chord: sus7 | Voicing: -3");
  screenInstrumentEMX.drawCursor(0, 4);
  CHECK(std::string(screenGetActiveMessage()).empty());

  getInstrumentFunctions(InstrumentType::AChChid).init(&instrument);
  auto& acid = instrument.chip.achchid;
  acid.wave = AChChidWave::bluetribe;
  acid.bluetribeModel = static_cast<uint8_t>(EMXModel::chordOsc);
  acid.bluetribeEdit1 = 0;
  acid.bluetribeEdit2 = 32767;
  screenInstrumentAChChid.drawCursor(0, 6);
  CHECK(std::string(screenGetActiveMessage()) == "Chord: Major | Voicing: +3");
  screenInstrumentAChChid.drawCursor(0, 7);
  CHECK(std::string(screenGetActiveMessage()) == "Chord: Major | Voicing: +3");
  screenInstrumentAChChid.drawCursor(1, 3);
  CHECK(std::string(screenGetActiveMessage()).find("Cutoff ") == 0);
}

TEST_CASE_FIXTURE(NativePreviewFixture, "Bluetribe pitch helpers show the actual base offsets") {
  auto& instrument = chipnomadState->project.instruments[0];
  getInstrumentFunctions(InstrumentType::EMX).init(&instrument);
  auto& emx = instrument.chip.emx;
  emx.model = static_cast<uint8_t>(EMXModel::unisonOsc);
  emx.edit1 = 32767;
  emx.edit2 = 0;
  screenInstrumentEMX.drawCursor(0, 5);
  CHECK(std::string(screenGetActiveMessage()) == "Base detune: max +/-50.2 cents");
  screenInstrumentEMX.drawCursor(0, 6);
  CHECK(std::string(screenGetActiveMessage()) == "Base: -24.00 st (-2400 cents)");
  emx.model = static_cast<uint8_t>(EMXModel::oscSync);
  emx.edit2 = 32767;
  screenInstrumentEMX.drawCursor(0, 6);
  CHECK(std::string(screenGetActiveMessage()) == "Base: +48.00 st (+4800 cents)");
  emx.model = static_cast<uint8_t>(EMXModel::formantOsc);
  emx.edit2 = 0;
  screenInstrumentEMX.drawCursor(0, 5);
  CHECK(std::string(screenGetActiveMessage()) == "Base: -18.00 st (-1800 cents)");
  emx.model = static_cast<uint8_t>(EMXModel::vpmOsc);
  screenInstrumentEMX.drawCursor(0, 6);
  CHECK(std::string(screenGetActiveMessage()).empty());

  getInstrumentFunctions(InstrumentType::AChChid).init(&instrument);
  auto& acid = instrument.chip.achchid;
  acid.wave = AChChidWave::bluetribe;
  acid.bluetribeModel = static_cast<uint8_t>(EMXModel::tripleVco);
  acid.bluetribeEdit1 = 32767;
  acid.bluetribeEdit2 = 0;
  screenInstrumentAChChid.drawCursor(0, 6);
  CHECK(std::string(screenGetActiveMessage()) == "Base: +24.00 st (+2400 cents)");
  screenInstrumentAChChid.drawCursor(0, 7);
  CHECK(std::string(screenGetActiveMessage()) == "Base: -24.00 st (-2400 cents)");
}

TEST_CASE_FIXTURE(NativePreviewFixture, "Bluetribe editors display snapped pitch") {
  auto& instrument = chipnomadState->project.instruments[0];
  getInstrumentFunctions(InstrumentType::EMX).init(&instrument);
  auto& emx = instrument.chip.emx;
  emx.model = static_cast<uint8_t>(EMXModel::dualOsc);
  emx.edit2 = static_cast<uint16_t>(controlToRange(0xbd, 32767));
  screenInstrumentEMX.drawCursor(0, 6);
  CHECK(std::string(screenGetActiveMessage()) == "Base: +5.00 st (+500 cents)");

  getInstrumentFunctions(InstrumentType::AChChid).init(&instrument);
  auto& acid = instrument.chip.achchid;
  acid.wave = AChChidWave::bluetribe;
  acid.bluetribeModel = static_cast<uint8_t>(EMXModel::dualOsc);
  acid.bluetribeEdit2 = static_cast<uint16_t>(controlToRange(0xbd, 32767));
  screenInstrumentAChChid.drawCursor(0, 7);
  CHECK(std::string(screenGetActiveMessage()) == "Base: +5.00 st (+500 cents)");
}

TEST_CASE_FIXTURE(NativePreviewFixture, "SID redraw renders without an FM amp and FM keeps its optional overlay") {
  auto& instrument = chipnomadState->project.instruments[0];
  for (bool persistent : {false, true}) {
    appSettings.persistentWaveform = persistent;
    CAPTURE(persistent);
    for (auto type : {InstrumentType::SID, InstrumentType::OPLL}) {
      CAPTURE(int(type));
      getInstrumentFunctions(type).init(&instrument);
      auto* envelope = instrumentFMAmpSettings(&instrument);
      if (type == InstrumentType::SID) REQUIRE(envelope == nullptr);
      else REQUIRE(envelope != nullptr);
      for (bool enabled : {false, true}) {
        if (envelope) envelope->enabled = enabled;
        Instrument before = instrument;
        mockEnvelopePreviewCount = 0;
        mockBitmapDrawCount = 0;
        instrumentFMRefreshStaticWaveform();
        CHECK(mockBitmapDrawCount == 1);
        CHECK(mockBitmapDrawRow == 16);
        CHECK(mockEnvelopePreviewCount == (envelope && enabled ? 1 : 0));
        CHECK(std::memcmp(&before, &instrument, sizeof(Instrument)) == 0);
      }
    }
  }
}

TEST_CASE_FIXTURE(NativePreviewFixture, "CLAP renders twelve controls inside the sidebar and its curve above the scope") {
  auto& instrument = chipnomadState->project.instruments[0];
  getInstrumentFunctions(InstrumentType::Clap).init(&instrument);
  auto& config = instrument.chip.clap;
  config.parameterCount = CLAP_INSTRUMENT_PARAMETER_COUNT;
  config.adsrParameterMask = 15;
  config.adsrParameterMappingVersion = 1;
  for (int slot = 0; slot < config.parameterCount; ++slot) {
    std::snprintf(config.parameterNames[slot], sizeof(config.parameterNames[slot]), "Parameter %d", slot + 1);
    config.parameterValues[slot] = (slot + 1) / 255.0;
  }
  gfxClear();
  screenInstrumentClap.drawStatic();
  mockEnvelopePreviewCount = 0;
  for (int row = 4; row < screenInstrumentClap.rows; ++row)
    for (int col = 0; col < screenInstrumentClap.getColumnCount(row); ++col)
      screenInstrumentClap.drawField(col, row, CellState::normal);
  for (int row = 0; row < 6; ++row) {
    CHECK(std::string(&mockGfxCells[7 + row][12], 2) == byteToHex(row + 1));
    CHECK(std::string(&mockGfxCells[7 + row][29], 2) == byteToHex(row + 7));
    CHECK(std::string(&mockGfxCells[7 + row][14], 3) == "   ");
  }
  CHECK(mockTextRight < 32);
  CHECK(mockEnvelopePreviewCount > 0);
  CHECK(mockEnvelopePreviewRows == 1);
  screenInstrumentClap.drawCursor(3, 9);
  CHECK(mockCursorX == 29);
  CHECK(mockCursorY == 12);
  CHECK(mockCursorWidth == 2);
  CHECK(screenInstrumentClap.getColumnCount(10) == 8);
  screenInstrumentClap.drawCursor(0, 10);
  CHECK(mockCursorX == 6);
  CHECK(mockCursorWidth == 1);
  screenInstrumentClap.drawCursor(1, 10);
  CHECK(mockCursorX == 7);
  CHECK(mockCursorWidth == 2);
  screenInstrumentClap.cursorRow = screenInstrumentClap.cursorCol = 0;
}

TEST_CASE_FIXTURE(NativePreviewFixture, "CLAP inserts focus parameter names separately from values in both columns") {
  int track = 0;
  int* previousTrack = pSongTrack;
  const auto* previousScreen = currentScreen;
  pSongTrack = &track;
  auto& insert = chipnomadState->project.trackInserts[0][0];
  insertSelect(&insert, insertClap);
  insert.clap.parameterCount = 8;
  for (int slot = 0; slot < 8; ++slot) {
    std::snprintf(insert.clap.parameterNames[slot], sizeof(insert.clap.parameterNames[slot]),
      "Parameter %d", slot + 1);
    insert.values[slot] = slot + 1;
  }
  screenInsertFXOpenTrack();
  screenInsertFX.fullRedraw();
  auto* data = mockScreenData;
  CHECK(data->getColumnCount(0) == 3);
  CHECK(data->getColumnCount(1) == 4);
  for (int col = 0; col < 4; ++col)
    data->drawField(col, 1, CellState::normal);
  CHECK(std::string(&mockGfxCells[4][12], 2) == "01");
  CHECK(std::string(&mockGfxCells[4][29], 2) == "05");
  data->drawCursor(2, 1);
  CHECK(mockCursorX == 19);
  data->drawCursor(3, 1);
  CHECK(mockCursorX == 29);
  CHECK(mockCursorWidth == 2);
  CHECK(data->onEdit(2, 1, CellEditAction::increase) == 0);
  CHECK(insert.values[4] == 5);
  CHECK(data->onEdit(1, 0, CellEditAction::increase) == 0);
  CHECK(insert.bypass == 0);
  CHECK(data->onEdit(2, 0, CellEditAction::increase) == 1);
  CHECK(insert.bypass == 1);
  pSongTrack = previousTrack;
  currentScreen = previousScreen;
}

TEST_CASE("CLAP module picker filters hidden and read-only controls and restores the parameter panel") {
  std::vector<chipnomad::clap_host::Parameter> parameters(6);
  for (int i = 0; i < (int)parameters.size(); ++i) {
    parameters[i].id = 100 + i;
    parameters[i].name = "Control " + std::to_string(i);
    parameters[i].module = i < 3 ? "Oscillator/1" : "Filter";
  }
  parameters[1].flags = CLAP_PARAM_IS_HIDDEN;
  parameters[2].flags = CLAP_PARAM_IS_READONLY;
  parameters[4].module.clear();
  ClapParameterPicker picker;
  picker.build(parameters, {105});
  REQUIRE(picker.items.size() == 4);
  CHECK(picker.items[0].value == -1);
  REQUIRE(picker.modules.count("Oscillator/1") == 1);
  REQUIRE(picker.modules.at("Oscillator/1").size() == 1);
  CHECK(picker.modules.at("Oscillator/1")[0].value == 0);
  REQUIRE(picker.modules.at("Filter").size() == 1);
  CHECK(picker.modules.at("Filter")[0].value == 3);
  CHECK(picker.modules.at("General")[0].value == 4);
  selectionPopupSetup("CLAP MODULE / PARAMETER", picker.items.data(),
    (int)picker.items.size(), 3, nullptr, nullptr, false, nullptr, false, true);
  CHECK_FALSE(selectionPopupIsFullWidth());
  CHECK(selectionPopupCurrentValue() == 3);
  screenSelectionPopup.fullRedraw();
  for (int row = 1; row < 18; ++row) CHECK(mockGfxCells[row][18] == '|');
  screenSelectionPopup.onInput(1, keyLeft, 1);
  CHECK(selectionPopupCurrentValue() < -1);
  screenSelectionPopup.onInput(1, keyRight, 1);
  CHECK(selectionPopupCurrentValue() == 3);
}

TEST_CASE("CLAP effect picker hides blank placeholders without hiding named controls") {
  std::vector<chipnomad::clap_host::Parameter> parameters(4);
  parameters[0].name = "Blank";
  parameters[1].name = "BLANK";
  parameters[2].name = "";
  parameters[3].name = "Blanket";
  ClapParameterPicker picker;
  picker.build(parameters, {}, true);
  REQUIRE(picker.modules.count("General") == 1);
  REQUIRE(picker.modules.at("General").size() == 1);
  CHECK(picker.modules.at("General")[0].value == 3);
  picker.build(parameters);
  CHECK(picker.modules.at("General").size() == 4);
}

TEST_CASE("Two-panel separator does not overwrite collection loading status") {
  const SelectionItem item{"Collection", 0, nullptr, 0, nullptr};
  auto status = []() -> const char* { return "Reading a long preset loading status"; };
  selectionPopupSetup("Presets", &item, 1, 0, nullptr, nullptr,
    false, nullptr, true, false, status);
  screenSelectionPopup.fullRedraw();
  CHECK(std::string(mockGfxCells[2], 36) == "Reading a long preset loading status");
  CHECK(mockGfxCells[1][18] == '|');
  CHECK(mockGfxCells[3][18] == '|');
}

TEST_CASE("CLAP lane FX and modulation expose selected automatable or modulatable controls") {
  Instrument instrument{};
  getInstrumentFunctions(InstrumentType::Clap).init(&instrument);
  auto& config = instrument.chip.clap;
  config.parameterCount = 12;
  config.adsrParameterMask = 1;
  config.adsrParameterIds[0] = 900;
  std::vector<chipnomad::clap_host::Parameter> parameters(13);
  for (int i = 0; i < 12; ++i) {
    config.parameterIds[i] = 100 + i;
    parameters[i].id = 100 + i;
    parameters[i].flags = i % 2 ? CLAP_PARAM_IS_MODULATABLE : CLAP_PARAM_IS_AUTOMATABLE;
  }
  parameters[3].flags |= CLAP_PARAM_IS_HIDDEN;
  parameters[5].flags |= CLAP_PARAM_IS_READONLY;
  parameters[12].id = 900;
  parameters[12].flags = CLAP_PARAM_IS_MODULATABLE;
  clapUpdateModulatableParameters(config, parameters);
  const int first = getInstrumentFunctions(InstrumentType::Clap).modDestinationsCount + 1;
  for (int i = 0; i < 12; ++i) {
    const bool expected = i != 3 && i != 5;
    CHECK(bool(instrumentFXAvailableForInstrument(&instrument, clapParameterFX(i))) == expected);
    CHECK(bool(instrumentModDestinationAvailable(&instrument,
      first + clapParameterModDestination(i))) == expected);
  }
  CHECK(instrumentFXAvailableForInstrument(&instrument, fxCLP9));
  parameters[12].flags = CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_MODULATABLE;
  clapUpdateModulatableParameters(config, parameters);
  CHECK_FALSE(instrumentFXAvailableForInstrument(&instrument, fxCLP9));
}

TEST_CASE("Empty CLAP categories show the entire OS installation hint in either picker layout") {
  const char* hint = chipnomad::clap_host::installation_hint();
  const SelectionItem empty{"CLAP", -77, nullptr, 0, hint};
  for (bool wide : {false, true}) {
    selectionPopupSetup("CLAP", &empty, 1, -77, nullptr, nullptr, wide);
    screenSelectionPopup.fullRedraw();
    std::string rendered;
    for (int row = 15; row <= 18; ++row) rendered.append(mockGfxCells[row], 40);
    std::string expected(hint);
    rendered.erase(std::remove(rendered.begin(), rendered.end(), ' '), rendered.end());
    expected.erase(std::remove(expected.begin(), expected.end(), ' '), expected.end());
    CHECK(rendered == expected);
    CHECK(selectionPopupCurrentValue() == -77);
    CHECK(screenSelectionPopup.onInput(1, keyEdit, 1) == 1);
  }
}
