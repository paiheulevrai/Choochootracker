#include "doctest.h"

#include "project.h"

#include <cstdio>
#include <cstring>
#include <memory>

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
  REQUIRE(restoredInstrument.parameterCount == 1);
  CHECK(restoredInstrument.parameterIds[0] == 1234);
  CHECK(std::strcmp(restoredInstrument.parameterNames[0], "Cutoff") == 0);
  CHECK(restoredInstrument.parameterValues[0] == doctest::Approx(0.375));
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

  std::remove(path);
  projectFree(saved.get());
  projectFree(loaded.get());
}
