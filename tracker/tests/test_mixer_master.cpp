#include "doctest.h"
#include "app_ui_mock.h"
#include <string>

#define screenMixer testMasterMixer
#define screenMixerGetPage testMasterMixerGetPage
#define screenMixerCancelDoubleOpt testMasterMixerCancelDoubleOpt
#include "../src/screens/screen_mixer.cpp"
#undef screenMixerCancelDoubleOpt
#undef screenMixerGetPage
#undef screenMixer

TEST_CASE("Mixer explicit track focus respects both orientations and legacy inputs") {
  auto* previous = chipnomadState;
  const int previousView = appSettings.verticalMixer;
  chipnomadState = chipnomadCreate();
  screensInitAll();
  for (int vertical : {0, 1}) {
    appSettings.verticalMixer = vertical;
    testMasterMixer.setup(0);
    testMasterMixer.fullRedraw();
    auto* data = mockScreenData;
    REQUIRE(data);
    for (int track : {0, PROJECT_MAX_TRACKS - 1}) {
      data->cursorRow = vertical ? 7 : PROJECT_MAX_TRACKS;
      data->cursorCol = 1;
      testMasterMixer.setup(screenMixerTrackInput(track));
      CHECK((vertical ? data->cursorCol : data->cursorRow) == track);
      CHECK(data->cursorRow < data->rows);
      CHECK(data->cursorCol < data->getColumnCount(data->cursorRow));
      CHECK(data->topRow == 0);
    }
    data->cursorRow = vertical ? 3 : 4;
    data->cursorCol = vertical ? 5 : 2;
    for (int legacy : {-1, 0, 1, PROJECT_MAX_TRACKS - 1}) {
      testMasterMixer.setup(legacy);
      CHECK(data->cursorRow == (vertical ? 3 : 4));
      CHECK(data->cursorCol == (vertical ? 5 : 2));
    }
  }
  chipnomadDestroy(chipnomadState);
  chipnomadState = previous;
  appSettings.verticalMixer = previousView;
}

TEST_CASE("Mixer master row has separate EQ and FX actions beside its meter") {
  auto* previous = chipnomadState;
  const auto* previousScreen = currentScreen;
  const int previousView = appSettings.verticalMixer;
  appSettings.verticalMixer = 0;
  chipnomadState = chipnomadCreate();
  screensInitAll();
  testMasterMixer.setup(0);
  testMasterMixer.fullRedraw();
  auto* data = mockScreenData;
  REQUIRE(data);
  data->drawStatic();
  for (int col = 0; col < 3; ++col)
    data->drawField(col, PROJECT_MAX_TRACKS, CellState::normal);
  CHECK(std::string(mockGfxCells[12], 6) == "MASTER");
  CHECK(std::string(&mockGfxCells[12][10], 2) == "EQ");
  CHECK(std::string(&mockGfxCells[12][14], 2) == "FX");
  data->drawCursor(0, PROJECT_MAX_TRACKS);
  CHECK(mockCursorX == 10);
  CHECK(mockCursorWidth == 2);
  data->drawCursor(1, PROJECT_MAX_TRACKS);
  CHECK(mockCursorX == 14);
  CHECK(mockCursorWidth == 2);
  CHECK(data->onEdit(0, PROJECT_MAX_TRACKS, CellEditAction::tap) == 1);
  CHECK(currentScreen == &screenInstrumentEQ);
  CHECK(data->onEdit(1, PROJECT_MAX_TRACKS, CellEditAction::tap) == 1);
  CHECK(currentScreen == &screenInsertFX);
  CHECK(data->onEdit(0, PROJECT_MAX_TRACKS, CellEditAction::increase) == 0);
  CHECK(data->onEdit(1, PROJECT_MAX_TRACKS, CellEditAction::increase) == 0);
  chipnomadDestroy(chipnomadState);
  chipnomadState = previous;
  currentScreen = previousScreen;
  appSettings.verticalMixer = previousView;
}

TEST_CASE("Vertical mixer preserves track controls, master actions and view mapping") {
  auto* previous = chipnomadState;
  const auto* previousScreen = currentScreen;
  const int previousView = appSettings.verticalMixer;
  chipnomadState = chipnomadCreate();
  screensInitAll();
  appSettings.verticalMixer = false;
  testMasterMixer.setup(0);
  testMasterMixer.fullRedraw();
  auto* data = mockScreenData;
  REQUIRE(data);
  auto doubleOpt = []() {
    testMasterMixer.onInput(1, keyOpt, 1);
    testMasterMixer.onInput(0, 0, 0);
    testMasterMixer.onInput(1, keyOpt, 2);
    testMasterMixer.onInput(0, 0, 0);
  };
  data->cursorRow = 5;
  data->cursorCol = 4;
  doubleOpt();
  CHECK(appSettings.verticalMixer);
  CHECK(data->rows == 8);
  CHECK(data->cursorRow == 1);
  CHECK(data->cursorCol == 5);
  testMasterMixer.setup(0);
  CHECK(data->rows == 8);
  CHECK(appSettings.verticalMixer);
  data->drawStatic();
  data->drawField(5, 6, CellState::normal);
  CHECK(std::string(&mockGfxCells[9][24], 2) == "  ");
  mockVerticalMeterColumns.clear();
  testMasterMixer.draw();
  for (int track = 0; track < PROJECT_MAX_TRACKS; ++track) {
    CHECK(std::count(mockVerticalMeterColumns.begin(), mockVerticalMeterColumns.end(),
                     4 + track * 4) == 4);
  }
  CHECK(mockVerticalMeterColumns.size() == PROJECT_MAX_TRACKS * 4);
  CHECK(std::string(&mockGfxCells[2][24], 2) == "T6");
  CHECK(std::string(&mockGfxCells[17][0], 6) == "MASTER");
  auto& project = chipnomadState->project;
  project.trackPan[5] = 0;
  REQUIRE(data->onEdit(5, 1, CellEditAction::clear));
  CHECK(project.trackPan[5] == 0x80);
  project.trackReverbSend[5] = 50;
  REQUIRE(data->onEdit(5, 2, CellEditAction::increase));
  CHECK(project.trackReverbSend[5] == 51);
  project.trackDelaySend[5] = 50;
  REQUIRE(data->onEdit(5, 3, CellEditAction::increase));
  CHECK(project.trackDelaySend[5] == 51);
  project.trackTilt[5] = 128;
  REQUIRE(data->onEdit(5, 0, CellEditAction::increase));
  CHECK(project.trackTilt[5] == 129);
  project.trackVolume[5] = 50;
  REQUIRE(data->onEdit(5, 6, CellEditAction::increase));
  CHECK(project.trackVolume[5] == 51);
  CHECK(data->onEdit(0, 7, CellEditAction::tap) == 1);
  CHECK(currentScreen == &screenInstrumentEQ);
  CHECK(data->onEdit(1, 7, CellEditAction::tap) == 1);
  CHECK(currentScreen == &screenInsertFX);
  const float previousVolume = appSettings.mixVolume;
  appSettings.mixVolume = .5f;
  REQUIRE(data->onEdit(2, 7, CellEditAction::increase));
  CHECK(appSettings.mixVolume == doctest::Approx(.51f));
  appSettings.mixVolume = previousVolume;
  chipnomadState->mixVolume = previousVolume;
  data->cursorRow = 7;
  data->cursorCol = 1;
  doubleOpt();
  CHECK_FALSE(appSettings.verticalMixer);
  CHECK(data->cursorRow == PROJECT_MAX_TRACKS);
  CHECK(data->cursorCol == 1);
  data->cursorRow = 5;
  data->cursorCol = 4;
  doubleOpt();
  doubleOpt();
  CHECK(data->cursorRow == 5);
  CHECK(data->cursorCol == 4);
  testMasterMixer.onInput(1, keyShift, 1);
  testMasterMixer.onInput(1, keyShift | keyOpt, 1);
  testMasterMixer.onInput(0, keyShift, 0);
  testMasterMixer.onInput(0, 0, 0);
  testMasterMixer.onInput(1, keyOpt, 2);
  CHECK_FALSE(appSettings.verticalMixer);
  chipnomadDestroy(chipnomadState);
  chipnomadState = previous;
  currentScreen = previousScreen;
  appSettings.verticalMixer = previousView;
}
