#include "doctest.h"
#include "app_ui_mock.h"
#include <string>

#define screenMixer testMasterMixer
#define screenMixerGetPage testMasterMixerGetPage
#include "../src/screens/screen_mixer.cpp"
#undef screenMixerGetPage
#undef screenMixer

TEST_CASE("Mixer master row has separate EQ and FX actions beside its meter") {
  auto* previous = chipnomadState;
  const auto* previousScreen = currentScreen;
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
}
