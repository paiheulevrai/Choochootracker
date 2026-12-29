#include "doctest.h"
#include "app_ui_mock.h"
#include "app.h"
#include "screen_instrument.h"
#include "screen_track_navigation.h"
#include <cstring>

namespace {
struct NavigationFixture {
  ChipNomadState* previous = chipnomadState;
  const AppScreen* previousScreen = currentScreen;
  int previousInstrument = cInstrument;
  bool previousMaster = screenInsertFXIsMaster();

  NavigationFixture() {
    chipnomadState = chipnomadCreate();
    screensInitAll();
    trackNavigationReset();
    *pSongRow = *pChainRow = *pSongTrack = 0;
    chipnomadState->project.tracksCount = PROJECT_MAX_TRACKS;
    cInstrument = 0;
    screenClearMessage();
  }
  ~NavigationFixture() {
    chipnomadDestroy(chipnomadState);
    chipnomadState = previous;
    if (previousMaster) screenInsertFXOpenMaster();
    else screenInsertFXOpenTrack();
    currentScreen = previousScreen;
    cInstrument = previousInstrument;
    trackNavigationReset();
  }
  void phrase(int track, int song, int bar, int chain, int phrase) {
    auto& p = chipnomadState->project;
    p.song[song][track] = chain;
    p.chains[chain].rows[bar].phrase = phrase;
  }
};
}

TEST_CASE_FIXTURE(NavigationFixture, "Track navigation resolves current and earlier phrase instruments") {
  phrase(3, 0, 0, 0, 0);
  phrase(3, 0, 1, 0, 1);
  auto& p = chipnomadState->project;
  p.phrases[0].rows[12].instrument = 11;
  p.phrases[1].rows[9].instrument = 12;
  REQUIRE(trackNavigationOpenInstrument(0, 1, 4, 3));
  CHECK(currentScreen == &screenInstrument);
  CHECK(mockScreenSetupInput == 11);
  CHECK(*pSongTrack == 3);
  REQUIRE(trackNavigationOpenInstrument(0, 1, 9, 3));
  CHECK(mockScreenSetupInput == 12);
}

TEST_CASE_FIXTURE(NavigationFixture, "Track navigation finds a unique later instrument or warns on ambiguity") {
  phrase(5, 2, 0, 0, 0);
  auto& p = chipnomadState->project;
  p.phrases[0].rows[8].instrument = 19;
  REQUIRE(trackNavigationOpenInstrument(2, 0, 1, 5));
  CHECK(mockScreenSetupInput == 19);
  p.phrases[0].rows[9].instrument = 20;
  cInstrument = 7;
  REQUIRE(trackNavigationOpenInstrument(2, 0, 1, 5));
  CHECK(mockScreenSetupInput == 7);
  CHECK(std::strstr(screenGetActiveMessage(), "No instrument found"));
}

TEST_CASE_FIXTURE(NavigationFixture, "Empty track prefers its free slot and avoids all reserved slots") {
  phrase(3, 0, 0, 0, 0);
  auto& p = chipnomadState->project;
  p.phrases[0].rows[0].note = 48;
  REQUIRE(trackNavigationOpenInstrument(0, 0, 0, 3));
  CHECK(mockScreenSetupInput == 3);
  CHECK(p.phrases[0].rows[0].instrument == EMPTY_VALUE_8);
  p.phrases[1].rows[0].instrument = 3;
  p.instruments[0].type = InstrumentType::Layer;
  p.instruments[0].chip.layer.entries[0].instrument = 1;
  p.midiCCMappings[0].enabled = 1;
  p.midiCCMappings[0].instrument = 2;
  p.midiCCMappings[0].destination = midiCCDestinationAttack;
  REQUIRE(trackNavigationOpenInstrument(0, 0, 0, 3));
  CHECK(mockScreenSetupInput == 4);
  for (auto& instrument : p.instruments) instrument.type = InstrumentType::AY1;
  currentScreen = &screenPhrase;
  CHECK_FALSE(trackNavigationOpenInstrument(0, 0, 0, 3));
  CHECK(currentScreen == &screenPhrase);
  CHECK(std::strstr(screenGetActiveMessage(), "No free instrument"));
  for (auto& instrument : p.instruments) instrument.type = InstrumentType::none;
}

TEST_CASE_FIXTURE(NavigationFixture, "INSERT returns to track instrument while preserving valid manual selection") {
  phrase(3, 0, 0, 0, 0);
  phrase(4, 0, 0, 1, 1);
  auto& p = chipnomadState->project;
  p.phrases[0].rows[0].instrument = 11;
  p.phrases[0].rows[10].instrument = 12;
  p.phrases[1].rows[0].instrument = 21;
  REQUIRE(trackNavigationOpenInstrument(0, 0, 5, 3));
  cInstrument = 12;
  *pSongTrack = 3;
  REQUIRE(trackNavigationReturnFromInsert());
  CHECK(currentScreen == &screenModulation);
  CHECK(mockScreenSetupInput == 12);
  *pSongTrack = 4;
  REQUIRE(trackNavigationReturnFromInsert());
  CHECK(mockScreenSetupInput == 21);
  cInstrument = 21;
  screenInsertFXOpenTrack();
  screenInsertFX.setup(-1);
  screenInsertFX.onInput(1, keyShift | keyDown, 0);
  CHECK(currentScreen == &screenModulation);
  CHECK(mockScreenSetupInput == 21);
}

TEST_CASE_FIXTURE(NavigationFixture, "New empty-track instrument survives an INSERT round trip") {
  REQUIRE(trackNavigationOpenInstrument(0, 0, 0, 6));
  CHECK(mockScreenSetupInput == 6);
  cInstrument = 6;
  chipnomadState->project.instruments[6].type = InstrumentType::AY1;
  REQUIRE(trackNavigationOpenInstrument(0, 0, 0, 6));
  CHECK(mockScreenSetupInput == 6);
  REQUIRE(trackNavigationReturnFromInsert());
  CHECK(mockScreenSetupInput == 6);
  chipnomadState->project.instruments[6].type = InstrumentType::none;
}

TEST_CASE_FIXTURE(NavigationFixture, "Track resolution respects simplified patterns") {
  auto& p = chipnomadState->project;
  p.viewMode = ViewMode::simplified;
  p.song[0][5] = 0;
  p.patterns[0].length = 2;
  p.patterns[0].bars[1].phrase = 1;
  p.phrases[1].rows[3].instrument = 42;
  REQUIRE(trackNavigationOpenInstrument(0, 0, 0, 5));
  CHECK(mockScreenSetupInput == 42);
  REQUIRE(trackNavigationOpenInstrument(0, 1, 4, 5));
  CHECK(mockScreenSetupInput == 42);
}
