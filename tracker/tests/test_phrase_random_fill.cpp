#include "doctest.h"
#include "mocks/app_ui_mock.h"
#include <cstring>

extern const AppScreen randomFillScreenPhrase;
#define screenPhrase randomFillScreenPhrase
#define phraseScreenRecordMidi randomFillRecordMidi
#define phraseScreenMidiInstrument randomFillMidiInstrument
#define compactPhraseAt randomFillCompactPhraseAt
#include "../src/screens/screen_phrase.cpp"
#undef compactPhraseAt
#undef phraseScreenMidiInstrument
#undef phraseScreenRecordMidi
#undef screenPhrase

int randomFillCompactPhraseAt(const Project* p, int songRow, int track, int row) {
  if (row < 0 || row >= 256) return -1;
  int chain = p->song[songRow][track];
  if (chain >= PROJECT_MAX_CHAINS) return -1;
  int phrase = p->chains[chain].rows[row / 16].phrase;
  return phrase < PROJECT_MAX_PHRASES ? phrase : -1;
}

static int optClearCount = 0;
void screenClearOptPressed(void) { ++optClearCount; }

namespace {
struct RandomFillFixture {
  ChipNomadState* previous = chipnomadState;
  const AppScreen* previousScreen = currentScreen;
  RandomFillFixture() {
    chipnomadState = chipnomadCreate();
    projectFree(&chipnomadState->project);
    projectInitAY(&chipnomadState->project);
    screensInitAll();
    *pSongRow = *pSongTrack = *pChainRow = 0;
    auto& p = chipnomadState->project;
    p.song[0][0] = 0;
    p.chains[0].rows[0].phrase = 0;
    init();
    setup(0);
    editHistoryClear();
    projectModified = 0;
  }
  ~RandomFillFixture() {
    editHistoryClear();
    chipnomadDestroy(chipnomadState);
    chipnomadState = previous;
    currentScreen = previousScreen;
  }
  void select(int col, int first, int last) {
    screen.selectMode = 1;
    screen.selectStartCol = screen.cursorCol = col;
    screen.selectStartRow = first;
    screen.cursorRow = last;
  }
};
}

TEST_CASE_FIXTURE(RandomFillFixture, "Phrase navigation follows the previous bar instead of instrument zero") {
  auto& p = chipnomadState->project;
  *pSongTrack = 3;
  *pChainRow = 1;
  p.song[0][3] = 3;
  p.chains[3].rows[0].phrase = 3;
  p.chains[3].rows[1].phrase = 4;
  p.phrases[3].rows[12].instrument = 27;
  setup(0);
  screen.cursorRow = 2;
  screen.cursorCol = 0;
  REQUIRE(inputScreenNavigation(keyShift | keyRight, 1));
  CHECK(currentScreen == &screenInstrument);
  CHECK(mockScreenSetupInput == 27);
}

TEST_CASE_FIXTURE(RandomFillFixture, "Double OPT opens compact view from every phrase grid column") {
  phraseRows[0].instrument = 7;
  for (int col = 0; col < 9; ++col) {
    CAPTURE(col);
    screen.cursorCol = col;
    trackNoteEntry[0] = {};
    noteZoomTap.cancel();
    onInput(1, keyOpt, 1);
    onInput(0, 0, 1);
    CHECK(onInput(1, keyOpt, 2));
    CHECK(trackNoteEntry[0].initialized);
    CHECK(trackNoteEntry[0].instrument == 7);
  }
  patternHeaderField = 1;
  trackNoteEntry[0] = {};
  noteZoomTap.cancel();
  onInput(1, keyOpt, 1);
  onInput(0, 0, 1);
  CHECK(onInput(1, keyOpt, 2));
  CHECK(trackNoteEntry[0].initialized);
}

TEST_CASE_FIXTURE(RandomFillFixture, "Compact note insertion follows the instrument at each track position") {
  auto& p = chipnomadState->project;
  p.song[0][1] = 1;
  p.chains[0].rows[1].phrase = 1;
  p.chains[1].rows[0].phrase = 2;
  p.phrases[0].rows[0].instrument = 3;
  p.phrases[0].rows[5].instrument = 7;
  p.phrases[2].rows[0].instrument = 2;

  REQUIRE(phraseScreenEditNotes({{0, 6, CellEditAction::tap}, {1, 1, CellEditAction::tap}}));
  CHECK(p.phrases[0].rows[6].instrument == 7);
  CHECK(p.phrases[2].rows[1].instrument == 2);
  REQUIRE(phraseScreenEditNotes({{0, 2, CellEditAction::tap}}));
  CHECK(p.phrases[0].rows[2].instrument == 3);

  p.phrases[0].rows[5].instrument = 9;
  p.phrases[0].rows[6].instrument = EMPTY_VALUE_8;
  REQUIRE(phraseScreenEditNotes({{0, 7, CellEditAction::tap}, {0, 8, CellEditAction::tap, 54},
    {0, 17, CellEditAction::tap}}));
  CHECK(p.phrases[0].rows[7].instrument == 9);
  CHECK(p.phrases[0].rows[8].instrument == 9);
  CHECK(p.phrases[1].rows[1].instrument == 9);

  p.phrases[0].rows[7].instrument = 4;
  p.phrases[0].rows[7].volume = 80;
  REQUIRE(phraseScreenEditNotes({{0, 7, CellEditAction::increase}}));
  CHECK(p.phrases[0].rows[7].instrument == 4);
  CHECK(p.phrases[0].rows[7].volume == 80);
}

TEST_CASE_FIXTURE(RandomFillFixture, "Compact entry keeps fallback instruments per track") {
  auto& p = chipnomadState->project;
  p.song[0][1] = 1;
  p.chains[1].rows[0].phrase = 1;
  lastInstrument = 12;
  screen.cursorRow = 0;
  onInput(1, keyOpt, 1);
  onInput(0, 0, 1);
  REQUIRE(onInput(1, keyOpt, 2));
  REQUIRE(phraseScreenEditNotes({{0, 0, CellEditAction::tap}}));
  CHECK(p.phrases[0].rows[0].instrument == 0);

  trackNoteEntry[1].instrument = 6;
  trackNoteEntry[1].initialized = true;
  REQUIRE(phraseScreenEditNotes({{1, 0, CellEditAction::tap}}));
  CHECK(p.phrases[1].rows[0].instrument == 6);
  p.phrases[1].rows[1].instrument = 8;
  REQUIRE(phraseScreenEditNotes({{1, 1, CellEditAction::tap}}));
  CHECK(p.phrases[1].rows[1].instrument == 8);
}

TEST_CASE_FIXTURE(RandomFillFixture, "FX random fill changes only selected existing values and supports undo") {
  getInstrumentFunctions(InstrumentType::GBPulse).init(&chipnomadState->project.instruments[0]);
  for (int col : {4, 6, 8}) {
    for (int length : {1, 16}) {
      CAPTURE(col); CAPTURE(length);
      phraseClear(&chipnomadState->project.phrases[0]);
      for (int r = 0; r < 16; ++r) {
        phraseRows[r].note = 48;
        phraseRows[r].instrument = 0;
        phraseRows[r].volume = 80;
        for (auto& fx : phraseRows[r].fx) fx = {fxCMD, 0xff};
      }
      if (length == 16) phraseRows[7].fx[(col - 3) / 2] = {FX_ID_EMPTY, 0x34};
      Phrase before = chipnomadState->project.phrases[0];
      select(col, length - 1, 0); // Reverse selections use the same bounds.
      int previousOptClearCount = optClearCount;
      REQUIRE(onInput(1, keyOpt | keyRight, 1));
      CHECK(optClearCount == previousOptClearCount + 1);
      Phrase after = chipnomadState->project.phrases[0];
      for (int r = 0; r < 16; ++r) {
        auto& fx = phraseRows[r].fx[(col - 3) / 2];
        if (r < length && fx.command != FX_ID_EMPTY) {
          CHECK(fx.value <= 3);
          before.rows[r].fx[(col - 3) / 2].value = fx.value;
        }
      }
      CHECK(std::memcmp(&before, &after, sizeof(Phrase)) == 0);
      CHECK(projectModified == 1);
      CHECK(std::strcmp(screenGetActiveMessage(), "FX RANDOM FILL") == 0);
      REQUIRE(editHistoryUndo());
      CHECK(phraseRows[0].fx[(col - 3) / 2].value == 0xff);
      REQUIRE(editHistoryRedo());
      CHECK(std::memcmp(&chipnomadState->project.phrases[0], &after, sizeof(Phrase)) == 0);
      editHistoryClear();
    }
  }
}

TEST_CASE_FIXTURE(RandomFillFixture, "FX random fill leaves empty slots intact and can be repeated") {
  phraseRows[8].instrument = 0;
  phraseRows[8].fx[1] = {fxPAN, 0};
  select(6, 8, 8);
  for (int press = 0; press < 4; ++press) {
    REQUIRE(onInput(1, keyOpt | keyRight, 1));
    CHECK(phraseRows[8].fx[1].command == fxPAN);
    CHECK(phraseRows[7].fx[1].command == FX_ID_EMPTY);
    CHECK(phraseRows[9].fx[1].command == FX_ID_EMPTY);
  }
  phraseClear(&chipnomadState->project.phrases[0]);
  Phrase before = chipnomadState->project.phrases[0];
  select(8, 0, 15);
  REQUIRE(onInput(1, keyOpt | keyRight, 1));
  CHECK(std::memcmp(&before, &chipnomadState->project.phrases[0], sizeof(Phrase)) == 0);
}

TEST_CASE_FIXTURE(RandomFillFixture, "Note random fill keeps its existing behavior") {
  select(0, 0, 15);
  phraseRows[0].fx[0] = {fxPAN, 42};
  REQUIRE(onInput(1, keyOpt | keyRight, 1));
  int notes = 0;
  for (int r = 0; r < 16; ++r) {
    if (phraseRows[r].note != EMPTY_VALUE_8) {
      ++notes;
      CHECK(phraseRows[r].instrument == 0);
      CHECK(phraseRows[r].volume == PHRASE_VOLUME_MAX);
    }
  }
  CHECK(notes >= 3);
  CHECK(notes <= 8);
  CHECK(phraseRows[0].fx[0].command == fxPAN);
  CHECK(phraseRows[0].fx[0].value == 42);
}

TEST_CASE_FIXTURE(RandomFillFixture, "FX random fill does not consume other selections or shortcuts") {
  phraseRows[0].fx[0] = {fxPAN, 0xff};
  select(4, 0, 0);
  screen.selectMode = 0;
  CHECK(fillInput(1, keyOpt | keyRight) == 0);
  select(4, 0, 0);
  CHECK(fillInput(1, keyOpt | keyLeft) == 0);
  CHECK(fillInput(1, keyOpt | keyUp) == 0);
  CHECK(fillInput(1, keyOpt | keyDown) == 0);
  CHECK(fillInput(0, keyOpt | keyRight) == 0);
  select(3, 0, 0);
  CHECK(fillInput(1, keyOpt | keyRight) == 0);
  screen.cursorCol = 4;
  CHECK(fillInput(1, keyOpt | keyRight) == 0);
  CHECK(phraseRows[0].fx[0].value == 0xff);
}

TEST_CASE_FIXTURE(RandomFillFixture, "FX random values respect native and special command ranges") {
  chipnomadState->project.signedTrackSpeed = 0;
  auto& instrument = chipnomadState->project.instruments[0];
  getInstrumentFunctions(InstrumentType::GBPulse).init(&instrument);
  bool highByteValue = false;
  for (int draw = 0; draw < 512; ++draw) {
    for (auto command : {fxCMD, fxSPD, fxRNS, fxRNN, fxPAN}) {
      FXCell fx{FXId(command), 0xff};
      randomizeFXValue(&fx, 0);
      CHECK(fx.command == command);
      if (command == fxCMD) CHECK(fx.value <= 3);
      else if (command == fxSPD) CHECK(fx.value <= 0x10);
      else if (command == fxRNS) {
        CHECK((fx.value >> 4) <= 2);
        CHECK((fx.value & 15) == 0);
      } else if (command == fxRNN) {
        CHECK((fx.value >> 4) <= 2);
        CHECK((fx.value & 15) <= 9);
      } else if (fx.value > 127) highByteValue = true;
    }
  }
  CHECK(highByteValue);
  getInstrumentFunctions(InstrumentType::Sample).init(&instrument);
  instrument.chip.sample.slice = sampleEncodeSlice(sliceModeEqual, 4);
  for (int draw = 0; draw < 64; ++draw) {
    FXCell fx{fxSLI, 0xff};
    randomizeFXValue(&fx, 0);
    CHECK(fx.value <= 4);
  }
  chipnomadState->project.signedTrackSpeed = 1;
  bool signedSpeed = false;
  for (int draw = 0; draw < 64; ++draw) {
    FXCell fx{fxSPD, 0};
    randomizeFXValue(&fx, EMPTY_VALUE_8);
    if (fx.value > 127) signedSpeed = true;
  }
  CHECK(signedSpeed);
  getInstrumentFunctions(InstrumentType::SID).init(&instrument);
  NativeFXInfo info{};
  REQUIRE(instrumentNativeFXInfo(&instrument, fxSPR, &info));
  for (int draw = 0; draw < 64; ++draw) {
    FXCell fx{fxSPR, 0};
    randomizeFXValue(&fx, 0);
    CHECK(fx.value >= info.minimum);
    CHECK(fx.value <= info.maximum);
  }
}

TEST_CASE_FIXTURE(RandomFillFixture, "FX random fill resolves the instrument inherited by each row") {
  getInstrumentFunctions(InstrumentType::GBPulse).init(&chipnomadState->project.instruments[0]);
  phraseRows[0].instrument = 0;
  for (int r = 0; r < 16; ++r) phraseRows[r].fx[0] = {fxCMD, 0xff};
  select(4, 0, 15);
  REQUIRE(onInput(1, keyOpt | keyRight, 1));
  for (int r = 0; r < 16; ++r) CHECK(phraseRows[r].fx[0].value <= 3);
}

TEST_CASE_FIXTURE(RandomFillFixture, "FX random fill respects all supporting Layer children") {
  auto& instruments = chipnomadState->project.instruments;
  getInstrumentFunctions(InstrumentType::Layer).init(&instruments[0]);
  getInstrumentFunctions(InstrumentType::GBPulse).init(&instruments[1]);
  getInstrumentFunctions(InstrumentType::GBNoise).init(&instruments[2]);
  instruments[0].chip.layer.entries[0].instrument = 1;
  instruments[0].chip.layer.entries[1].instrument = 2;
  for (int draw = 0; draw < 64; ++draw) {
    FXCell fx{fxCMD, 0xff};
    randomizeFXValue(&fx, 0);
    CHECK(fx.value <= 1);
  }
  getInstrumentFunctions(InstrumentType::Sample).init(&instruments[1]);
  getInstrumentFunctions(InstrumentType::Sample).init(&instruments[2]);
  instruments[1].chip.sample.slice = sampleEncodeSlice(sliceModeEqual, 4);
  instruments[2].chip.sample.slice = sampleEncodeSlice(sliceModeEqual, 2);
  for (int draw = 0; draw < 64; ++draw) {
    FXCell fx{fxSLI, 0xff};
    randomizeFXValue(&fx, 0);
    CHECK(fx.value <= 2);
  }
}

TEST_CASE_FIXTURE(RandomFillFixture, "Empty FX random fill does not allocate a canonical pattern") {
  bool previousCanonical = canonicalSimplifiedActive;
  canonicalSimplifiedActive = true;
  chipnomadState->project.song[0][0] = EMPTY_VALUE_16;
  setup(0);
  select(4, 0, 15);
  REQUIRE(onInput(1, keyOpt | keyRight, 1));
  CHECK(chipnomadState->project.song[0][0] == EMPTY_VALUE_16);
  CHECK(projectModified == 0);
  CHECK_FALSE(editHistoryCanUndo());
  CHECK(std::strcmp(screenGetActiveMessage(), "NO FX VALUES") == 0);
  canonicalSimplifiedActive = previousCanonical;
}
