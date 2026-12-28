#include "doctest.h"

#include "project.h"
#include "project_io_common.h"
#include "project_utils.h"
#include "import/import_vt2.h"
#include "synth/multimode_filter.h"
#include "synth/emx_voice.h"
#include "screen_project.h"

#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <cstdio>
#include <memory>

TEST_SUITE("project") {

TEST_CASE("Tap tempo averages recent beats and restarts after invalid gaps") {
  ProjectTapTempo tap;
  CHECK(tap.tap(0) == 0);
  CHECK(tap.tap(500) == 120);
  CHECK(tap.tap(1000) == 120);
  CHECK(tap.tap(1600) == 113);
  CHECK(tap.tap(2200) == 109);
  CHECK(tap.tap(2800) == 104);
  CHECK(tap.tap(7000) == 0);
  CHECK(tap.tap(7120) == 500);
  CHECK(tap.tap(7200) == 0);
  CHECK(tap.tap(11200) == 15);
  CHECK(tap.tap(11100) == 0);
  tap.reset();
  CHECK(tap.tap(12000) == 0);
}

TEST_CASE("MIDI CC maps continuous engine destinations to native values") {
  Project p;
  projectInit(&p);
  Instrument* plaits = &p.instruments[0];
  plaits->type = InstrumentType::Plaits;
  CHECK(instrumentCCDestinationAvailable(plaits, 1));
  CHECK(instrumentSetCCDestination(plaits, 1, 0));
  CHECK(plaits->volume == 0);
  CHECK(instrumentSetCCDestination(plaits, 1, 127));
  CHECK(plaits->volume == 255);
  CHECK(instrumentCCDestinationAvailable(plaits, 4));
  CHECK(instrumentSetCCDestination(plaits, 4, 0));
  CHECK(plaits->chip.plaits.timbre == 0);
  CHECK(instrumentSetCCDestination(plaits, 4, 127));
  CHECK(plaits->chip.plaits.timbre == 32767);
  CHECK(instrumentSetCCDestination(plaits, 7, 0));
  CHECK(plaits->chip.plaits.filterCutoffHz == FILTER_CUTOFF_MIN_HZ);
  CHECK(instrumentSetCCDestination(plaits, 7, 127));
  CHECK(plaits->chip.plaits.filterCutoffHz == FILTER_CUTOFF_MAX_HZ);
  projectFree(&p);
}

// Test fixture
struct ProjectFixture {
  Project p;

  ProjectFixture() {
    projectInit(&p);
  }
  ~ProjectFixture() = default;
};

// projectInit tests

TEST_CASE_FIXTURE(ProjectFixture, "projectInit song is empty") {
  for (int r = 0; r < PROJECT_MAX_LENGTH; r++)
    for (int c = 0; c < PROJECT_MAX_TRACKS; c++)
      CHECK(p.song[r][c] == EMPTY_VALUE_16);
}

TEST_CASE_FIXTURE(ProjectFixture, "projectInit default groove") {
  CHECK(p.grooves[0].speed[0] == 6);
  CHECK(p.grooves[0].speed[1] == 6);
  CHECK(p.grooves[0].speed[2] == EMPTY_VALUE_8);
  CHECK(p.delayTicks == 12);
  CHECK(p.tapeDivision == 2);
}

TEST_CASE_FIXTURE(ProjectFixture, "projectInit default track tilt") {
  CHECK(p.tiltPivotHz == 1000);
  for (int i = 0; i < PROJECT_MAX_TRACKS; ++i) CHECK(p.trackTilt[i] == 0x80);
}

TEST_CASE_FIXTURE(ProjectFixture, "projectInit defaults to Clouds with usable Beads settings") {
  CHECK(p.reverbAlgorithm == 0);
  CHECK(p.beadsReverbTime == 180);
  CHECK(p.beadsReverbTone == 153);
  CHECK(p.beadsReverbHighpassCutoffHz == 150);
}

TEST_CASE_FIXTURE(ProjectFixture, "projectInit has a usable Tape Echo preset") {
  CHECK(p.delayAlgorithm == 0);
  CHECK(p.tapeDivision == 2);
  CHECK(p.tapeHeads == 6);
  CHECK(p.tapeTone == 160);
  CHECK(p.tapeFlutter == 25);
  CHECK(p.tapeSpring == 25);
}

TEST_CASE("Beads reverb settings survive save and load") {
  Project saved, loaded;
  projectInit(&saved); projectInit(&loaded);
  // Match the valid project setup used by the other save/load fixtures.
  saved.chipsCount = 1;
  saved.tracksCount = 1;
  saved.chipType = ChipType::AY;
  std::strcpy(saved.pitchTable.name, "Beads test");
  saved.reverbAlgorithm = 1;
  saved.beadsReverbTime = 77;
  saved.beadsReverbTone = 201;
  saved.beadsReverbHighpassCutoffHz = 900;
  const char* path = "build/tests/beads_reverb_io.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  INFO(projectFileError);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.reverbAlgorithm == 1);
  CHECK(loaded.beadsReverbTime == 77);
  CHECK(loaded.beadsReverbTone == 201);
  CHECK(loaded.beadsReverbHighpassCutoffHz == 900);
}

TEST_CASE("EMX instrument settings and lane FX survive save and load") {
  Project saved, loaded;
  projectInit(&saved);
  projectInit(&loaded);
  fillFXNames();
  saved.chipsCount = saved.tracksCount = 1;
  saved.chipType = ChipType::AY;
  std::strcpy(saved.pitchTable.name, "EMX test");
  Instrument* emx = &saved.instruments[0];
  REQUIRE(getInstrumentFunctions(InstrumentType::EMX).init(emx) == 0);
  CHECK(std::strcmp(getInstrumentDefinition(InstrumentType::EMX)->uiName, "Bluetribe") == 0);
  CHECK(std::strcmp(instrumentTypeName(InstrumentType::EMX), "Bluetribe") == 0);
  saved.phrases[0].rows[0].note = 48;
  saved.phrases[0].rows[0].instrument = 0;
  emx->chip.emx.model = static_cast<uint8_t>(EMXModel::dualOsc);
  emx->chip.emx.wave = 17;
  emx->chip.emx.edit1 = 12345;
  emx->chip.emx.edit2 = 23456;
  emx->chip.emx.filterCutoffHz = 4321;
  emx->chip.emx.release = 77;
  saved.phrases[0].rows[0].fx[0] = {fxEMW, 0x7f};
  const char* path = "build/tests/emx_instrument_io.cct";
  INFO(projectFileError);
  REQUIRE(projectSave(&saved, path) == 0);
  REQUIRE(projectLoad(&loaded, path) == 0);
  const InstrumentEMX& result = loaded.instruments[0].chip.emx;
  CHECK(loaded.instruments[0].type == InstrumentType::EMX);
  CHECK(result.model == static_cast<uint8_t>(EMXModel::dualOsc));
  CHECK(result.wave == 17);
  CHECK(result.edit1 == 12345);
  CHECK(result.edit2 == 23456);
  CHECK(result.filterCutoffHz == 4321);
  CHECK(result.release == 77);
  CHECK(loaded.phrases[0].rows[0].fx[0].command == fxEMW);
  CHECK(loaded.phrases[0].rows[0].fx[0].value == 0x7f);
  emx->chip.emx.model = static_cast<uint8_t>(EMXModel::tripleVco);
  emx->chip.emx.wave = 7;
  REQUIRE(projectSave(&saved, path) == 0);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.instruments[0].chip.emx.model == static_cast<uint8_t>(EMXModel::tripleVco));
  CHECK(loaded.instruments[0].chip.emx.wave == 7);
  CHECK(loaded.instruments[0].chip.emx.edit1 == 12345);
  CHECK(loaded.instruments[0].chip.emx.edit2 == 23456);
  std::remove(path);
}

TEST_CASE("EMX WAVE motion uses the model's discrete selector range") {
  Instrument instrument{};
  REQUIRE(getInstrumentFunctions(InstrumentType::EMX).init(&instrument) == 0);
  instrument.chip.emx.model = static_cast<uint8_t>(EMXModel::dualOsc);
  FXId fx;
  int base;
  int range;
  InstrumentMotionValue value;

  instrument.chip.emx.wave = 0;
  REQUIRE(instrumentMotionDestination(&instrument, 7, &fx, &base, &range, &value));
  CHECK(fx == fxEMW);
  CHECK(base == 0);
  CHECK(range == 19);
  CHECK(value == InstrumentMotionValue::raw);

  instrument.chip.emx.wave = 19;
  REQUIRE(instrumentMotionDestination(&instrument, 7, &fx, &base, &range, &value));
  CHECK(base == 255);
  CHECK(range == 19);
}

TEST_CASE("MIDI legato and length FX survive save and load") {
  Project saved, loaded;
  projectInit(&saved);
  projectInit(&loaded);
  fillFXNames();
  saved.chipsCount = saved.tracksCount = 1;
  saved.chipType = ChipType::AY;
  std::strcpy(saved.pitchTable.name, "MIDI FX test");
  saved.phrases[0].rows[0].note = 48;
  saved.phrases[0].rows[0].fx[0] = {fxMLG, 0};
  saved.phrases[0].rows[0].fx[1] = {fxMLN, 0xff};
  const char* path = "build/tests/midi_fx_io.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  INFO(projectFileError);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.phrases[0].rows[0].fx[0].command == fxMLG);
  CHECK(loaded.phrases[0].rows[0].fx[1].command == fxMLN);
  CHECK(loaded.phrases[0].rows[0].fx[1].value == 0xff);
  std::remove(path);
}

TEST_CASE("MIDI default note length survives project and preset save and old files") {
  auto saved = std::make_unique<Project>();
  auto loaded = std::make_unique<Project>();
  projectInit(saved.get());
  projectInit(loaded.get());
  saved->chipsCount = saved->tracksCount = 1;
  saved->chipType = ChipType::AY;
  std::strcpy(saved->pitchTable.name, "MIDI length");
  getInstrumentFunctions(InstrumentType::Midi).init(&saved->instruments[0]);
  const char* preset = "build/tests/midi_length.cni";
  const char* song = "build/tests/midi_length.cct";
  for (int length : {0, 1, 255}) {
    saved->instruments[0].chip.midi.noteLength = length;
    REQUIRE(instrumentSave(saved.get(), preset, 0) == 0);
    REQUIRE(instrumentLoad(loaded.get(), preset, 1) == 0);
    CHECK(loaded->instruments[1].chip.midi.noteLength == length);
    REQUIRE(projectSave(saved.get(), song) == 0);
    REQUIRE(projectLoad(loaded.get(), song) == 0);
    CHECK(loaded->instruments[0].chip.midi.noteLength == length);
  }
  std::ifstream input(preset);
  std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  input.close();
  const auto pos = contents.find("- Note length: ");
  REQUIRE(pos != std::string::npos);
  contents.erase(pos, contents.find('\n', pos) - pos + 1);
  std::ofstream output(preset, std::ios::trunc);
  output << contents;
  output.close();
  REQUIRE(instrumentLoad(loaded.get(), preset, 1) == 0);
  CHECK(loaded->instruments[1].chip.midi.noteLength == EMPTY_VALUE_16);
  contents.insert(pos, "- Note length: 256\n");
  std::ofstream invalid(preset, std::ios::trunc);
  invalid << contents;
  invalid.close();
  CHECK(instrumentLoad(loaded.get(), preset, 1) != 0);
  std::remove(preset);
  std::remove(song);
  projectFree(saved.get());
  projectFree(loaded.get());
}

TEST_CASE("table volumes retain their level when loading old projects") {
  Project saved, loaded;
  projectInit(&saved); projectInit(&loaded);
  saved.chipsCount = 1;
  saved.tracksCount = 1;
  saved.chipType = ChipType::AY;
  std::strcpy(saved.pitchTable.name, "Table volume test");
  const char* path = "build/tests/table_volume_io.cct";

  saved.tables[0].rows[0].volume = 64;
  REQUIRE(projectSave(&saved, path) == 0);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.tables[0].rows[0].volume == 64);

  saved.tables[0].rows[0].volume = 15;
  REQUIRE(projectSave(&saved, path) == 0);
  std::ifstream input(path, std::ios::binary);
  std::string data((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  input.close();
  const size_t header = data.find("# ChooChooTracker Module 13.0");
  REQUIRE(header != std::string::npos);
  data.replace(header, std::strlen("# ChooChooTracker Module 13.0"), "# ChooChooTracker Module 7.0");
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(data.data(), data.size());
  output.close();
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.tables[0].rows[0].volume == PHRASE_VOLUME_MAX);
}

TEST_CASE("Tape Echo settings survive save and load") {
  Project saved, loaded;
  projectInit(&saved); projectInit(&loaded);
  saved.chipsCount = loaded.chipsCount = 1;
  saved.tracksCount = loaded.tracksCount = 1;
  saved.chipType = loaded.chipType = ChipType::AY;
  std::strcpy(saved.pitchTable.name, "Tape Echo test");
  saved.delayAlgorithm = 1;
  saved.tapeDivision = 5;
  saved.tapeHeads = 4;
  saved.tapeTone = 77;
  saved.tapeFlutter = 61;
  saved.tapeSpring = 43;
  const char* path = "build/tests/tape_echo_io.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.delayAlgorithm == 1);
  CHECK(loaded.tapeDivision == 5);
  CHECK(loaded.tapeHeads == 4);
  CHECK(loaded.tapeTone == 77);
  CHECK(loaded.tapeFlutter == 61);
  CHECK(loaded.tapeSpring == 43);
}

TEST_CASE_FIXTURE(ProjectFixture, "projectInit enables MIDI CC mapping rows") {
  CHECK(PROJECT_MAX_MIDI_CC_MAPPINGS == 64);
  for (int i = 0; i < PROJECT_MAX_MIDI_CC_MAPPINGS; ++i)
    CHECK(p.midiCCMappings[i].enabled == 1);
}

TEST_CASE("track tilt project settings survive save and load") {
  Project saved, loaded;
  projectInit(&saved);
  projectInit(&loaded);
  saved.chipsCount = 1;
  saved.tracksCount = 1;
  saved.chipType = ChipType::AY;
  std::strcpy(saved.pitchTable.name, "Test");
  saved.pitchTable.length = 1;
  std::strcpy(saved.pitchTable.noteNames[0], "C-4");
  saved.pitchTable.values[0] = 1000;
  saved.trackTilt[0] = 0x00;
  saved.trackTilt[7] = 0xff;
  saved.tiltPivotHz = 2500;
  const char* path = "build/tests/track_tilt_io.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  INFO(projectFileError);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.trackTilt[0] == 0x00);
  CHECK(loaded.trackTilt[7] == 0xff);
  CHECK(loaded.tiltPivotHz == 2500);
}

TEST_CASE("MIDI CC mappings survive save and load") {
  Project saved, loaded;
  projectInit(&saved); projectInit(&loaded);
  saved.chipsCount = loaded.chipsCount = 1;
  saved.tracksCount = loaded.tracksCount = 1;
  saved.chipType = loaded.chipType = ChipType::AY;
  std::strcpy(saved.title, "MIDI CC");
  std::strcpy(saved.pitchTable.name, "MIDI CC");
  saved.midiCCMappings[0] = {1, 2, 74, 3, 4};
  getInstrumentFunctions(InstrumentType::Sintered).init(&saved.instruments[10]);
  saved.instruments[10].chip.sintered.gate = 1;
  for (int i = 1; i < 64; ++i)
    saved.midiCCMappings[i] = {uint8_t(i % 2), uint8_t(i % 16), uint8_t(i), uint8_t(i + 1), 3};
  const char* path = "build/tests/midi_cc_io.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.midiCCMappings[0].enabled == 1);
  CHECK(loaded.midiCCMappings[0].channel == 2);
  CHECK(loaded.midiCCMappings[0].cc == 74);
  CHECK(loaded.midiCCMappings[0].instrument == 3);
  CHECK(loaded.midiCCMappings[0].destination == 4);
  CHECK(loaded.instruments[10].chip.sintered.gate == 1);
  for (int i = 1; i < 64; ++i) {
    CAPTURE(i);
    CHECK(loaded.midiCCMappings[i].enabled == i % 2);
    CHECK(loaded.midiCCMappings[i].channel == i % 16);
    CHECK(loaded.midiCCMappings[i].cc == i);
    CHECK(loaded.midiCCMappings[i].instrument == i + 1);
    CHECK(loaded.midiCCMappings[i].destination == 3);
  }
  const char* legacyPath = "build/tests/midi_cc_legacy_io.cct";
  {
    std::ifstream input(path);
    std::ofstream output(legacyPath);
    REQUIRE(input.good()); REQUIRE(output.good());
    std::string line;
    while (std::getline(input, line)) {
      if (line.rfind("- MIDI CC mappings: ", 0) == 0)
        output << "- MIDI CC mappings: 32\n";
      else {
        unsigned slot = 0;
        if (std::sscanf(line.c_str(), "- MIDI CC: %u", &slot) == 1 && slot >= 32) continue;
        output << line << '\n';
      }
    }
  }
  REQUIRE(projectLoad(&loaded, legacyPath) == 0);
  for (int i = 0; i < 32; ++i)
    CHECK(loaded.midiCCMappings[i].cc == saved.midiCCMappings[i].cc);
  for (int i = 32; i < 64; ++i) {
    CHECK(loaded.midiCCMappings[i].enabled == 1);
    CHECK(loaded.midiCCMappings[i].destination == midiCCDestinationNone);
  }
  std::remove(legacyPath);
  std::remove(path);
}

TEST_CASE("scale project settings survive save and load") {
  Project saved, loaded;
  projectInit(&saved);
  projectInit(&loaded);
  saved.chipsCount = 1;
  saved.tracksCount = 1;
  saved.chipType = ChipType::AY;
  saved.tickRate = 50;
  saved.pitchTable.length = 1;
  saved.pitchTable.octaveSize = 12;
  std::strcpy(saved.pitchTable.name, "Test");
  std::strcpy(saved.pitchTable.noteNames[0], "C-4");
  saved.pitchTable.values[0] = 1000;
  saved.scaleApply = 0;
  saved.scaleMode = 1;
  saved.scaleTracksMask = 0xa5;
  saved.scaleRoot = 9;
  saved.scalePreset = scaleCustom;
  saved.scaleCustomMask = 0x0491;
  const char* path = "build/tests/scale_io.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.scaleApply == 0);
  CHECK(loaded.scaleMode == 1);
  CHECK(loaded.scaleTracksMask == 0xa5);
  CHECK(loaded.scaleRoot == 9);
  CHECK(loaded.scalePreset == scaleCustom);
  CHECK(loaded.scaleCustomMask == 0x0491);
}

TEST_CASE("legacy scale line without mode field loads as Quantizer") {
  Project saved, loaded;
  projectInit(&saved);
  projectInit(&loaded);
  saved.chipsCount = 1;
  saved.tracksCount = 1;
  saved.chipType = ChipType::AY;
  saved.tickRate = 50;
  saved.pitchTable.length = 1;
  saved.pitchTable.octaveSize = 12;
  std::strcpy(saved.pitchTable.name, "Test");
  std::strcpy(saved.pitchTable.noteNames[0], "C-4");
  saved.pitchTable.values[0] = 1000;
  const char* path = "build/tests/scale_io_legacy.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  // Rewrite the current 6-field Scale line into the pre-Note-Lock layout:
  // apply,root,preset,customMask,tracksMask (no mode field).
  {
    std::ifstream in(path);
    REQUIRE(in.is_open());
    std::string text, lineBuf;
    while (std::getline(in, lineBuf)) {
      if (lineBuf.rfind("- Scale: ", 0) == 0) lineBuf = "- Scale: 1,5,3,2741,165";
      text += lineBuf;
      text += '\n';
    }
    in.close();
    std::ofstream out(path);
    REQUIRE(out.is_open());
    out << text;
  }
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.scaleApply == 1);
  CHECK(loaded.scaleMode == 0);
  CHECK(loaded.scaleRoot == 5);
  CHECK(loaded.scalePreset == scaleDorian);
  CHECK(loaded.scaleCustomMask == 0x0ab5);
  CHECK(loaded.scaleTracksMask == 0xa5);
}

TEST_CASE("a project with fewer than 8 tracks survives save and load") {
  // Regression test: projectLoadInternal used to force chipsCount back to
  // PROJECT_MAX_TRACKS after reading it from the file, so any project saved
  // with fewer tracks (e.g. a VT2 import, which is 3 tracks) would then be
  // read back expecting a wider Song section than what was actually written,
  // and fail to load at all.
  Project saved, loaded;
  projectInitAY(&saved);
  projectInitAY(&loaded);
  saved.tracksCount = saved.chipsCount = 3;

  saved.song[0][2] = 0;
  saved.chains[0].rows[0].phrase = 0;
  saved.phrases[0].rows[0].note = 40;
  saved.phrases[0].rows[0].instrument = 0;
  saved.phrases[0].rows[0].volume = PHRASE_VOLUME_MAX;

  const char* path = "build/tests/reduced_tracks_io.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  INFO(projectFileError);
  REQUIRE(projectLoad(&loaded, path) == 0);
  INFO(projectFileError);
  CHECK(loaded.tracksCount == 3);
  CHECK(loaded.chipsCount == 3);
  CHECK(loaded.song[0][2] == 0);
  CHECK(loaded.phrases[0].rows[0].note == 40);
}

TEST_CASE("sample slice survives save and load; missing field is Off") {
  Project saved, loaded;
  projectInit(&saved);
  projectInit(&loaded);
  saved.chipsCount = 1;
  saved.tracksCount = 1;
  saved.chipType = ChipType::AY;
  std::strcpy(saved.pitchTable.name, "Test");
  saved.pitchTable.length = 1;
  std::strcpy(saved.pitchTable.noteNames[0], "C-4");
  saved.pitchTable.values[0] = 1000;
  getInstrumentFunctions(InstrumentType::Sample).init(&saved.instruments[0]);
  saved.instruments[0].chip.sample.slice = 16;
  const char* path = "build/tests/sample_slice_io.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  INFO(projectFileError);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(loaded.instruments[0].type == InstrumentType::Sample);
  CHECK(loaded.instruments[0].chip.sample.slice == 16);

  FILE* in = std::fopen(path, "r");
  REQUIRE(in != nullptr);
  const char* stripped = "build/tests/sample_slice_missing.cct";
  FILE* out = std::fopen(stripped, "w");
  REQUIRE(out != nullptr);
  char line[512];
  while (std::fgets(line, sizeof(line), in)) {
    if (std::strncmp(line, "- Sample slice:", 15) == 0) continue;
    std::fputs(line, out);
  }
  std::fclose(in);
  std::fclose(out);

  Project missing;
  projectInit(&missing);
  REQUIRE(projectLoad(&missing, stripped) == 0);
  CHECK(missing.instruments[0].type == InstrumentType::Sample);
  CHECK(missing.instruments[0].chip.sample.slice == 0);
}

TEST_CASE("projects embed loaded samples in a ZIP container") {
  Project saved, loaded;
  projectInitAY(&saved);
  projectInitAY(&loaded);
  getInstrumentFunctions(InstrumentType::Sample).init(&saved.instruments[0]);
  InstrumentSample& sample = saved.instruments[0].chip.sample;
  std::strcpy(sample.path, "samples/original.wav");
  sample.sampleRate = 8000;
  sample.frameCount = 4;
  sample.channels = 1;
  sample.data = static_cast<int16_t*>(std::malloc(4 * sizeof(int16_t)));
  REQUIRE(sample.data != nullptr);
  sample.data[0] = -1000; sample.data[1] = 2000; sample.data[2] = -3000; sample.data[3] = 4000;

  const char* path = "build/tests/sample_archive.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  FILE* archive = std::fopen(path, "rb");
  REQUIRE(archive != nullptr);
  CHECK(std::fgetc(archive) == 'P');
  CHECK(std::fgetc(archive) == 'K');
  std::fclose(archive);

  REQUIRE(projectLoad(&loaded, path) == 0);
  const InstrumentSample& result = loaded.instruments[0].chip.sample;
  REQUIRE(result.data != nullptr);
  CHECK(result.frameCount == 4);
  CHECK(result.sampleRate == 8000);
  CHECK(result.data[0] == -1000);
  CHECK(result.data[3] == 4000);
  CHECK(std::strcmp(result.path, "samples/original.wav") == 0);
}

TEST_CASE("archives preserve BYOWTBL frame layout") {
  Project saved, loaded;
  projectInitAY(&saved);
  projectInitAY(&loaded);
  getInstrumentFunctions(InstrumentType::BYOWTBL).init(&saved.instruments[0]);
  InstrumentBYOWTBL& table = saved.instruments[0].chip.byowtbl;
  std::strcpy(table.oscillator[0].path, "samples/wavetable.wav");
  table.oscillator[0].sampleRate = 8000;
  table.oscillator[0].frameCount = 8;
  table.oscillator[0].channels = 1;
  table.oscillator[0].data = static_cast<int16_t*>(std::malloc(8 * sizeof(int16_t)));
  REQUIRE(table.oscillator[0].data != nullptr);
  table.frameSize[0] = 4;
  table.tableFrames[0] = 2;

  const char* path = "build/tests/byowtbl_archive.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  REQUIRE(projectLoad(&loaded, path) == 0);

  const InstrumentBYOWTBL& result = loaded.instruments[0].chip.byowtbl;
  CHECK(result.frameSize[0] == 4);
  CHECK(result.tableFrames[0] == 2);
}

TEST_CASE("new projects initialize the validated period pitch table") {
  Project project;
  projectInitAY(&project);
  CHECK(project.linearPitch == 1);
  CHECK(project.pitchTable.values[0] < project.pitchTable.values[12]);
  CHECK(project.pitchTable.values[12] < project.pitchTable.values[24]);
}

TEST_CASE_FIXTURE(ProjectFixture, "projectInit leaves every pool empty") {
  for (int g = 1; g < PROJECT_MAX_GROOVES; g++) CHECK(grooveIsEmpty(&p, g));
  for (int i = 0; i < PROJECT_MAX_INSTRUMENTS; i++) CHECK(instrumentIsEmpty(&p, i));
  for (int i = 0; i < PROJECT_MAX_PHRASES; i++) CHECK(phraseIsEmpty(&p, i));
  for (int i = 0; i < PROJECT_MAX_CHAINS; i++) CHECK(chainIsEmpty(&p, i));
  for (int i = 0; i < PROJECT_MAX_TABLES; i++) CHECK(tableIsEmpty(&p, i));
}

TEST_CASE_FIXTURE(ProjectFixture, "projectFree releases instrument sample data") {
  Instrument* instrument = &p.instruments[0];
  getInstrumentFunctions(InstrumentType::Sample).init(instrument);
  instrument->chip.sample.data = static_cast<int16_t*>(std::malloc(sizeof(int16_t)));
  REQUIRE(instrument->chip.sample.data != nullptr);
  projectFree(&p);
  CHECK(instrument->type == InstrumentType::none);
  CHECK(instrument->chip.sample.data == nullptr);
}

TEST_CASE("modulation destination limits match every engine's routing") {
  CHECK(instrumentModDestinationMax(InstrumentType::AY1) == 49);
  CHECK(instrumentModDestinationMax(InstrumentType::AY2) == 55);
  CHECK(instrumentModDestinationMax(InstrumentType::AYSample) == 51);
  CHECK(instrumentModDestinationMax(InstrumentType::Braids) == 51);
  CHECK(instrumentModDestinationMax(InstrumentType::Sample) == 53);
  CHECK(instrumentModDestinationMax(InstrumentType::SCWF) == 51);
  CHECK(instrumentModDestinationMax(InstrumentType::BYOWTBL) == 53);
  CHECK(instrumentModDestinationMax(InstrumentType::Plaits) == 53);
  CHECK(instrumentModDestinationMax(InstrumentType::PlaitsAlt) == 53);
  CHECK(instrumentModDestinationMax(InstrumentType::AChChid) == 54);
  CHECK(instrumentModDestinationMax(InstrumentType::DrumSynth) == 55);
}

TEST_CASE("voice-post modulation destinations keep their labels") {
  static const char* labels[] = {"ADSR A", "ADSR D", "ADSR S", "ADSR R", "ADSR Shape", "Trig D", "Trig C",
                                 "M1 P5", "M2 P5", "M3 P5", "M4 P5"};
  int firstGeneric = getInstrumentFunctions(InstrumentType::Plaits).modDestinationsCount + 1;
  for (int i = 0; i < genericModFirstInsert - genericModEnvelopeAttack; ++i)
    CHECK(std::strcmp(instrumentModDestinationName(InstrumentType::Plaits,
      firstGeneric + genericModEnvelopeAttack + i), labels[i]) == 0);
}

TEST_CASE("modulation destinations 11-14 and pan keep their own names") {
  // MIDI CC mappings reserve 11-14 for the envelope; modulation does not.
  Instrument instrument;
  getInstrumentFunctions(InstrumentType::OPL2).init(&instrument);
  static const char* modulators[] = {"M2 P3", "M2 P4", "M3 P1", "M3 P2"};
  for (int i = 0; i < 4; ++i) {
    CHECK(std::strcmp(instrumentModDestinationName(InstrumentType::OPL2, 11 + i), modulators[i]) == 0);
    CHECK(std::strcmp(instrumentCCDestinationName(&instrument, 11 + i),
                      i == 0 ? "Attack" : i == 1 ? "Decay" : i == 2 ? "Sustain" : "Release") == 0);
  }
  for (InstrumentType type : {InstrumentType::OPL2, InstrumentType::GenesisFM, InstrumentType::DX7}) {
    int firstGeneric = getInstrumentFunctions(type).modDestinationsCount + 1;
    CHECK(std::strcmp(instrumentModDestinationName(type, firstGeneric + genericModInstrumentPan), "PAN") == 0);
    CHECK(std::strcmp(instrumentModDestinationName(type, firstGeneric + genericModTrackPan), "Track Pan") == 0);
  }
}

TEST_CASE("instrument catalogue covers every family and its routable motion FX") {
  for (int rawType = 0; rawType < (int)InstrumentType::totalCount; ++rawType) {
    InstrumentType type = (InstrumentType)rawType;
    const InstrumentDefinition* definition = getInstrumentDefinition(type);
    REQUIRE(definition->uiName[0] != 0);
    // AYSample retains one legacy reserved destination in its serialized
    // numeric range; only declared destinations are exposed by the UI.
    REQUIRE(definition->destinationCount <= getInstrumentFunctions(type).modDestinationsCount + 1);
    for (int destination = 0; destination < definition->destinationCount; ++destination) {
      const InstrumentModDestination* metadata = instrumentModDestination(type, destination);
      REQUIRE(metadata != nullptr);
      const char* expectedName = destination == midiCCDestinationNone ? "-" : instrumentModDestinationName(type, destination);
      CHECK(std::strcmp(metadata->name, expectedName) == 0);
      if (metadata->fx != instrumentNoFX) CHECK(instrumentFXAvailable(type, metadata->fx));
    }
    for (int fx = 0; fx < definition->fxCount; ++fx)
      CHECK(instrumentFXAvailable(type, definition->fxList[fx].fx));
  }

  Instrument instrument;
  FXId fx; int base, range; InstrumentMotionValue value;
  getInstrumentFunctions(InstrumentType::Sample).init(&instrument);
  CHECK(instrumentMotionDestination(&instrument, 3, &fx, &base, &range, &value));
  CHECK(fx == fxSST); CHECK(base == 0); CHECK(range == 255);
  CHECK(instrumentMotionDestination(&instrument, 5, &fx, &base, &range, &value));
  CHECK(fx == fxSSP); CHECK(base == 100); CHECK(range == 500);
  CHECK(instrumentMotionDestination(&instrument, 7, &fx, &base, &range, &value));
  CHECK(fx == fxSCF); CHECK(value == InstrumentMotionValue::cutoff);
  getInstrumentFunctions(InstrumentType::SCWF).init(&instrument);
  CHECK(instrumentMotionDestination(&instrument, 3, &fx, &base, &range, &value));
  CHECK(fx == fxSDT);
  getInstrumentFunctions(InstrumentType::BYOWTBL).init(&instrument);
  CHECK(instrumentMotionDestination(&instrument, 5, &fx, &base, &range, &value));
  CHECK(fx == fxBIA);

  static const char* aChChidDestinations[] = {
    "-", "Volume", "Pitch", "Cutoff", "Reso", "EnvMod", "Decay", "Accent", "Timbre", "Color"
  };
  const InstrumentDefinition* aChChid = getInstrumentDefinition(InstrumentType::AChChid);
  REQUIRE(aChChid->destinationCount == 10);
  for (int destination = 0; destination < aChChid->destinationCount; ++destination)
    CHECK(std::strcmp(aChChid->destinations[destination].name, aChChidDestinations[destination]) == 0);
  Instrument achchid;
  getInstrumentFunctions(InstrumentType::AChChid).init(&achchid);
  CHECK(instrumentMotionDestination(&achchid, 8, &fx, &base, &range, &value));
  CHECK(fx == fxATM); CHECK(range == 16384);
  CHECK(instrumentMotionDestination(&achchid, 9, &fx, &base, &range, &value));
  CHECK(fx == fxACL); CHECK(range == 16384);

  static const char* drumSynthDestinations[] = {
    "-", "Volume", "Pitch", "Decay", "Tone", "Sweep", "Noise", "FM", "Drive", "Cutoff", "Reso"
  };
  const InstrumentDefinition* drumSynth = getInstrumentDefinition(InstrumentType::DrumSynth);
  CHECK(std::strcmp(drumSynth->uiName, "Bogie") == 0);
  CHECK(drumSynth->category == InstrumentCategory::drums);
  REQUIRE(drumSynth->destinationCount == 11);
  for (int destination = 0; destination < drumSynth->destinationCount; ++destination)
    CHECK(std::strcmp(drumSynth->destinations[destination].name, drumSynthDestinations[destination]) == 0);
  getInstrumentFunctions(InstrumentType::DrumSynth).init(&instrument);
  uint8_t expectedFX[] = {fxDDC, fxDTO, fxDSW, fxDNO, fxDFM, fxDDR, fxDCF, fxDRS};
  int expectedBase[] = {72, 128, 150, 24, 32, 28, 20000, 0};
  int expectedRange[] = {255, 255, 255, 255, 255, 255, 20000, 255};
  for (int destination = 3; destination <= 10; ++destination) {
    CHECK(instrumentMotionDestination(&instrument, destination, &fx, &base, &range, &value));
    CHECK(fx == expectedFX[destination - 3]);
    CHECK(base == expectedBase[destination - 3]);
    CHECK(range == expectedRange[destination - 3]);
  }
  CHECK(instrumentMotionDestination(&instrument, 9, &fx, &base, &range, &value));
  CHECK(base == 20000); CHECK(range == 20000); CHECK(value == InstrumentMotionValue::cutoff);
  CHECK(instrumentMotionDestination(&instrument, 10, &fx, &base, &range, &value));
  CHECK(base == 0); CHECK(range == 255); CHECK(value == InstrumentMotionValue::raw);
  instrument.chip.drumSynth.engine = DrumSynthEngine::clap;
  CHECK(instrumentFXAvailableForInstrument(&instrument, fxDSW));
  CHECK(instrumentFXAvailableForInstrument(&instrument, fxDFM));
  CHECK(instrumentModDestinationAvailable(&instrument, 5));
  CHECK(instrumentModDestinationAvailable(&instrument, 7));
  CHECK(instrumentFXAvailableForInstrument(&instrument, fxDNO));
  CHECK(instrumentFXAvailableForInstrument(&instrument, fxDCF));
  CHECK(instrumentModDestinationAvailable(&instrument, 6));
  CHECK(instrumentModDestinationAvailable(&instrument, 9));
}

TEST_CASE("projects preserve syncLFO and slowLFO settings") {
  Project saved, loaded;
  projectInitAY(&saved);
  projectInitAY(&loaded);
  getInstrumentFunctions(InstrumentType::AY2).init(&saved.instruments[0]);
  Modulation& mod = saved.instruments[0].modulation[2];
  SUBCASE("legacy syncLFO") { mod.type = ModulationType::SLFO; }
  SUBCASE("slowLFO") { mod.type = ModulationType::SlowLFO; }
  mod.p1 = static_cast<uint8_t>(LFOShape::wavetable);
  mod.p2 = static_cast<uint8_t>(LFOTrigger::chain);
  mod.p3 = mod.type == ModulationType::SlowLFO ? SLOW_LFO_MAX_STEP : 12;
  mod.p4 = 8;
  mod.p5 = 42;
  const char* path = "build/tests/lfo_wavetable_v4.cct";
  REQUIRE(projectSave(&saved, path) == 0);
  INFO(projectFileError);
  REQUIRE(projectLoad(&loaded, path) == 0);
  CHECK(projectFileVersion == 13);
  const Modulation& reloaded = loaded.instruments[0].modulation[2];
  CHECK(reloaded.type == mod.type);
  CHECK(reloaded.p3 == mod.p3);
  CHECK(reloaded.p4 == mod.p4);
  CHECK(reloaded.p1 == static_cast<uint8_t>(LFOShape::wavetable));
  CHECK(reloaded.p2 == static_cast<uint8_t>(LFOTrigger::chain));
  CHECK(reloaded.p5 == 42);
}

TEST_CASE("v3 projects default the LFO wavetable index to zero") {
  Project project;
  projectInit(&project);
  INFO(projectFileError);
  REQUIRE(projectLoad(&project, "packaging/common/projects/alf dance.cct") == 0);
  CHECK(projectFileVersion == 3);
  for (int instrument = 0; instrument < PROJECT_MAX_INSTRUMENTS; ++instrument)
    for (int mod = 0; mod < 4; ++mod)
      CHECK(project.instruments[instrument].modulation[mod].p5 == 0);
}

TEST_CASE("phrase FX groups put the active engine after Track FX") {
  CHECK(std::strcmp(fxGroups[0].name, "Sequencer FX") == 0);
  CHECK(std::strcmp(fxGroups[1].name, "Track FX") == 0);
  CHECK(fxGroups[1].columns == 8);
  CHECK(fxGroups[1].fxList[3].fx == fxCRD);
  // Merged sample FX order keeps SPL/SLI first (our fork's saved-project
  // numeric values); SST is the sample-start control, STA a legacy alias.
  CHECK(getInstrumentDefinition(InstrumentType::Sample)->fxList[3].fx == fxSST);
  CHECK(getInstrumentDefinition(InstrumentType::Sample)->fxList[4].fx == fxSTA);
  CHECK(fxGroups[2].instType == InstrumentType::AY1);
  CHECK(fxGroups[11].instType == InstrumentType::AChChid);
  CHECK(fxGroups[12].instType == InstrumentType::DrumSynth);
  CHECK(fxGroups[13].instType == InstrumentType::MME);
  CHECK(fxGroups[14].instType == InstrumentType::OPLL);
  CHECK(fxGroups[24].instType == InstrumentType::SID);
  CHECK(std::strcmp(fxGroups[26].name, "ADSR / Trigger FX") == 0);
  CHECK(std::strcmp(fxGroups[27].name, "Modulation FX") == 0);
}

TEST_CASE_FIXTURE(ProjectFixture, "failed VT2 import leaves its destination unchanged") {
  std::strcpy(p.title, "Keep this project");
  CHECK(projectLoadVT2(&p, "tests/test_empty_title.cnm") != 0);
  CHECK(std::strcmp(p.title, "Keep this project") == 0);
}

TEST_CASE("new instruments use audible synth defaults") {
  Instrument instrument;
  getInstrumentFunctions(InstrumentType::Braids).init(&instrument);
  CHECK(instrument.volume == 255);
  CHECK(instrument.chip.braids.attack == 8);
  CHECK(instrument.chip.braids.decay == 0);
  CHECK(instrument.chip.braids.sustain == 255);
  CHECK(instrument.chip.braids.release == 20);
  CHECK(instrument.chip.braids.filterCharacter == 2);
  CHECK(instrument.chip.braids.filterColor == 128);
  CHECK(instrument.chip.braids.filterCutoffHz == 20000);
  CHECK(instrument.chip.braids.timbre == 16384);
  CHECK(instrument.chip.braids.color == 16384);

  getInstrumentFunctions(InstrumentType::Plaits).init(&instrument);
  CHECK(instrument.chip.plaits.harmonics == 16384);
  CHECK(instrument.chip.plaits.timbre == 16384);
  CHECK(instrument.chip.plaits.morph == 16384);
  CHECK(instrument.chip.plaits.decay == 0);
  CHECK(instrument.chip.plaits.auxMix == 0);

  getInstrumentFunctions(InstrumentType::Sample).init(&instrument);
  CHECK(instrument.chip.sample.start == 0);
  CHECK(instrument.chip.sample.end == 255);
  CHECK(instrument.chip.sample.loopMode == 0);
  CHECK(instrument.chip.sample.speedPercent == 100);
  CHECK(instrument.chip.sample.slice == 0);

  const InstrumentType voiceTypes[] = {InstrumentType::Braids, InstrumentType::Sample,
    InstrumentType::SCWF, InstrumentType::BYOWTBL, InstrumentType::Plaits, InstrumentType::PlaitsAlt};
  for (InstrumentType type : voiceTypes) {
    getInstrumentFunctions(type).init(&instrument);
    const InstrumentVoicePostSettings* post = type == InstrumentType::Braids ?
      static_cast<const InstrumentVoicePostSettings*>(&instrument.chip.braids) :
      type == InstrumentType::Sample ? static_cast<const InstrumentVoicePostSettings*>(&instrument.chip.sample) :
      type == InstrumentType::SCWF ? static_cast<const InstrumentVoicePostSettings*>(&instrument.chip.scwf) :
      type == InstrumentType::BYOWTBL ? static_cast<const InstrumentVoicePostSettings*>(&instrument.chip.byowtbl) :
      static_cast<const InstrumentVoicePostSettings*>(&instrument.chip.plaits);
    CHECK(post->sustain == 255);
    CHECK(post->filterEnabled == 1);
    CHECK(post->filterCharacter == 2);
    CHECK(post->filterColor == 128);
    CHECK(post->filterCutoffHz == 20000);
  }
}

TEST_CASE("new instrument ADSR defaults use short attack and release times") {
  const InstrumentType quadratic[] = {
    InstrumentType::Braids, InstrumentType::Sample, InstrumentType::SCWF,
    InstrumentType::BYOWTBL, InstrumentType::Plaits, InstrumentType::PlaitsAlt,
    InstrumentType::MME, InstrumentType::AudioIn, InstrumentType::DigiSophie,
    InstrumentType::SegaPSG, InstrumentType::GBPulse, InstrumentType::GBNoise
  };
  for (InstrumentType type : quadratic) {
    CAPTURE((int)type);
    Instrument instrument{};
    getInstrumentFunctions(type).init(&instrument);
    auto* post = instrumentVoicePostSettings(&instrument);
    REQUIRE(post);
    const float attackMs = post->attack * post->attack * 1000.0f / 13005.0f;
    const float releaseMs = post->release * post->release * 1000.0f / 13005.0f;
    CHECK(attackMs >= 2.0f);
    CHECK(attackMs <= 10.0f);
    CHECK(releaseMs >= 10.0f);
    CHECK(releaseMs <= 50.0f);
  }
}

TEST_CASE("filter Color round-trips and older instruments default to 128") {
  auto saved = std::make_unique<Project>();
  auto loaded = std::make_unique<Project>();
  projectInit(saved.get()); projectInit(loaded.get());
  Instrument* instrument = &saved->instruments[0];
  getInstrumentFunctions(InstrumentType::Braids).init(instrument);
  instrument->chip.braids.filterCharacter = 7;
  instrument->chip.braids.filterColor = 201;
  const char* path = "test_filter_color.cni";
  const char* oldPath = "test_filter_color_old.cni";
  REQUIRE(instrumentSave(saved.get(), path, 0) == 0);
  REQUIRE(instrumentLoad(loaded.get(), path, 0) == 0);
  CHECK(loaded->instruments[0].chip.braids.filterCharacter == 7);
  CHECK(loaded->instruments[0].chip.braids.filterColor == 201);

  FILE* input = fopen(path, "rb");
  FILE* old = fopen(oldPath, "wb");
  REQUIRE(input != nullptr);
  REQUIRE(old != nullptr);
  char line[512];
  while (fgets(line, sizeof(line), input))
    if (strncmp(line, "- Filter color: ", 16) != 0) fputs(line, old);
  fclose(input); fclose(old);
  projectInit(loaded.get());
  REQUIRE(instrumentLoad(loaded.get(), oldPath, 0) == 0);
  CHECK(loaded->instruments[0].chip.braids.filterColor == 128);
  std::remove(path); std::remove(oldPath);
}

TEST_CASE_FIXTURE(ProjectFixture, "instrument, chain and phrase emptiness follow their contents") {
  CHECK(instrumentIsEmpty(&p, 0));
  p.instruments[0].type = InstrumentType::AY1;
  CHECK_FALSE(instrumentIsEmpty(&p, 0));

  CHECK(chainIsEmpty(&p, 0));
  p.chains[0].rows[5].phrase = 1;
  CHECK_FALSE(chainIsEmpty(&p, 0));

  CHECK(phraseIsEmpty(&p, 0));
  p.phrases[0].rows[0].note = 42;
  CHECK_FALSE(phraseIsEmpty(&p, 0));
  phraseClear(&p.phrases[0]);
  p.phrases[0].rows[3].instrument = 1;
  CHECK_FALSE(phraseIsEmpty(&p, 0));
  phraseClear(&p.phrases[0]);
  p.phrases[0].rows[7].volume = 10;
  CHECK_FALSE(phraseIsEmpty(&p, 0));
  phraseClear(&p.phrases[0]);
  p.phrases[0].rows[0].fx[1][0] = fxARP;
  CHECK_FALSE(phraseIsEmpty(&p, 0));
  phraseClear(&p.phrases[0]);
  p.phrases[0].rows[0].fx[2][1] = 0x50;
  CHECK_FALSE(phraseIsEmpty(&p, 0));
}

TEST_CASE_FIXTURE(ProjectFixture, "table and groove emptiness follow their contents") {
  CHECK(tableIsEmpty(&p, 0));
  CHECK(p.tables[0].retriggerMode == TableRetriggerMode::instrument);
  p.tables[0].rows[0].pitchFlag = 1;
  CHECK_FALSE(tableIsEmpty(&p, 0));
  tableClear(&p.tables[0]);
  p.tables[0].rows[0].pitchOffset = 5;
  CHECK_FALSE(tableIsEmpty(&p, 0));
  tableClear(&p.tables[0]);
  p.tables[0].rows[0].volume = 10;
  CHECK_FALSE(tableIsEmpty(&p, 0));
  tableClear(&p.tables[0]);
  p.tables[0].rows[0].fx[3][0] = fxVOL;
  CHECK_FALSE(tableIsEmpty(&p, 0));

  CHECK(grooveIsEmpty(&p, 1));
  p.grooves[1].speed[0] = 8;
  CHECK_FALSE(grooveIsEmpty(&p, 1));
}

TEST_CASE_FIXTURE(ProjectFixture, "an empty structural table is saved") {
  p.tables[0].retriggerMode = TableRetriggerMode::free;
  CHECK_FALSE(tableIsEmpty(&p, 0));
  FILE* file = tmpfile();
  REQUIRE(file != nullptr);
  CHECK(saveTable(file, 0, &p.tables[0]) == 0);
  rewind(file);
  char header[64];
  fgets(header, sizeof(header), file);
  fgets(header, sizeof(header), file);
  CHECK(std::strstr(header, "Retrig: Free") != nullptr);
  fclose(file);
  tableClear(&p.tables[0]);
  CHECK(p.tables[0].retriggerMode == TableRetriggerMode::instrument);
}

TEST_CASE_FIXTURE(ProjectFixture, "clear functions restore empty state and defaults") {
  p.phrases[0].rows[0].note = 42;
  p.phrases[0].rows[10].fx[0][0] = fxARP;
  phraseClear(&p.phrases[0]);
  CHECK(phraseIsEmpty(&p, 0));

  p.chains[0].rows[0].phrase = 5;
  p.chains[0].rows[0].transpose = 3;
  chainClear(&p.chains[0]);
  CHECK(chainIsEmpty(&p, 0));
  CHECK(p.chains[0].rows[0].transpose == 0);

  p.instruments[0].type = InstrumentType::AY1;
  std::strcpy(p.instruments[0].name, "Test");
  instrumentClear(&p.instruments[0]);
  CHECK(instrumentIsEmpty(&p, 0));
  CHECK(std::strcmp(p.instruments[0].name, "") == 0);
  CHECK(p.instruments[0].volume == 255);

  p.tables[0].rows[0].pitchFlag = 1;
  p.tables[0].rows[0].fx[0][0] = fxVOL;
  tableClear(&p.tables[0]);
  CHECK(tableIsEmpty(&p, 0));
}

TEST_CASE_FIXTURE(ProjectFixture, "noteName and track counts") {
  CHECK(std::strcmp(noteName(&p, NOTE_OFF), "OFF") == 0);
  CHECK(std::strcmp(noteName(&p, EMPTY_VALUE_8), "---") == 0);
  p.pitchTable.length = 12;
  CHECK(std::strcmp(noteName(&p, 13), "---") == 0);
  std::strcpy(p.pitchTable.noteNames[0], "C-4");
  CHECK(std::strcmp(noteName(&p, 0), "C-4") == 0);

  CHECK(projectGetChipTracks(&p, 0) == 1);
  p.chipsCount = 1;
  CHECK(projectGetTotalTracks(&p) == 1);
  p.chipsCount = 3;
  CHECK(projectGetTotalTracks(&p) == 3);
}

TEST_CASE("fillFXNames names common, AY and unknown effects") {
  fillFXNames();
  CHECK(std::strcmp(fxNames[fxARP].name, "ARP") == 0);
  CHECK(std::strcmp(fxNames[fxHOP].name, "HOP") == 0);
  CHECK(std::strcmp(fxNames[fxVOL].name, "VOL") == 0);
  CHECK(std::strcmp(fxNames[fxVSL].name, "VSL") == 0);
  CHECK(std::strcmp(fxNames[fxAYM].name, "AYM") == 0);
  CHECK(std::strcmp(fxNames[fxEPH].name, "EPH") == 0);
  CHECK(std::strcmp(fxNames[fxFBK + 1].name, "---") == 0);
}

TEST_CASE("project load keeps its working project off the caller stack") {
  auto loaded = std::make_unique<Project>();
  projectInit(loaded.get());
  REQUIRE(projectLoad(loaded.get(), "packaging/common/projects/gm-midi-demo.cct") == 0);
  CHECK(loaded->tracksCount == PROJECT_MAX_TRACKS);
  projectFree(loaded.get());
}

} // TEST_SUITE("project")
