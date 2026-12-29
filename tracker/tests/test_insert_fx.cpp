#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <utility>
#include <vector>
#include "chipnomad_lib.h"
#include "audio_monitor.h"
#include "monitor_display.h"
#include "app.h"
#include "selection_popup.h"
#include "doctest.h"
#include "mocks/app_ui_mock.h"
#include "pitch_table_utils.h"
#include "playback_internal.h"
#include "screen_instrument.h"
#include "screens.h"
#include "help.h"
#include "corelib_gfx.h"
#include "ay_wavetable_io.h"

namespace {
std::vector<float> signal(int frames) {
  std::vector<float> v(frames * 2);
  for (int i = 0; i < frames; ++i) {
    v[2 * i] = .3f * sinf(i * .047f);
    v[2 * i + 1] = .17f * cosf(i * .079f);
  }
  return v;
}
void values(const InsertConfig c[2], uint8_t v[2][8]) {
  for (int i = 0; i < 2; ++i) memcpy(v[i], c[i].values, 8);
}
struct Engine {
  ChipNomadState* s = chipnomadCreate();
  Engine() {
    auto& p = s->project;
    p.chipsCount = 1;
    p.tracksCount = 1;
    p.tickRate = 50;
    p.linearPitch = 1;
    calculateLinearPitchTable12TET(&p);
    getInstrumentFunctions(InstrumentType::Braids).init(&p.instruments[0]);
    p.instruments[0].volume = 180;
    p.trackVolume[0] = 65;
    p.trackTilt[0] = 67;
    p.reverbReturn = 0;
    p.delayReturn = 0;
    p.perceptualEffects = 0;
    p.trackReverbSend[0] = 25;
    p.trackDelaySend[0] = 50;
  }
  void start() {
    chipnomadInitChips(s, 48000, nullptr);
    chipnomadQueuePlaybackPreviewNote(s, 0, 45, 0);
  }
  ~Engine() { chipnomadDestroy(s); }
};
std::string read(const char* path) {
  std::ifstream f(path);
  return std::string(std::istreambuf_iterator<char>(f), {});
}
void write(const char* path, const std::string& text) {
  std::ofstream f(path);
  f << text;
}
}  // namespace
TEST_CASE("Track overload display holds post-insert peaks until monitoring resets") {
  auto* previous = chipnomadState;
  const bool previousMonitorActive = monitorDisplayActive();
  chipnomadState = chipnomadCreate();
  monitorDisplayInit();
  monitorDisplaySetActive(true);
  float silent[2]{};
  auto* monitor = chipnomadState->audioMonitor;
  monitor->beginRender(); monitor->beginChunk(1);
  monitor->add(1, 0, 1.1f);
  monitor->finishChunk(silent, 1, 48000); monitor->publish();
  monitorDisplayUpdate();
  CHECK(monitorDisplayTrackOverloaded(1));
  CHECK_FALSE(monitorDisplayTrackOverloaded(0));
  monitor->beginRender(); monitor->beginChunk(1);
  monitor->finishChunk(silent, 1, 48000); monitor->publish();
  monitorDisplayUpdate();
  CHECK(monitorDisplayTrackOverloaded(1));
  monitorDisplaySetActive(false);
  CHECK_FALSE(monitorDisplayTrackOverloaded(1));
  chipnomadDestroy(chipnomadState);
  chipnomadState = previous;
  monitorDisplaySetActive(previousMonitorActive);
}

TEST_CASE("Insert FX draws independent track and master dynamics meters") {
  auto* previous = chipnomadState;
  const auto* previousScreen = currentScreen;
  const bool previousMaster = screenInsertFXIsMaster();
  const bool previousMonitorActive = monitorDisplayActive();
  const int previousTrack = *pSongTrack;
  chipnomadState = chipnomadCreate();
  screensInitAll();
  *pSongTrack = 0;
  monitorDisplayInit();
  monitorDisplaySetActive(true);
  insertSelect(&chipnomadState->project.trackInserts[0][0], insertCompressor);
  insertSelect(&chipnomadState->project.trackInserts[0][1], insertFinisher);
  InsertMeter track[2]{};
  track[0].module = insertCompressor;
  track[0].reductionDb = 6;
  track[1].module = insertFinisher;
  track[1].reductionDb = 9;
  track[1].clipDb = 3;
  chipnomadState->audioMonitor->beginRender();
  chipnomadState->audioMonitor->addInsertMeters(0, track);
  chipnomadState->audioMonitor->publish();
  monitorDisplayUpdate();
  screenInsertFXOpenTrack();
  screenInsertFX.setup(-1);
  screenInsertFX.draw();
  CHECK(std::string(mockGfxCells[8], 12) == "GR[##......]");
  CHECK(std::string(mockGfxCells[15], 25) == "GR[###.....] CL[#.......]");
  chipnomadState->project.trackInserts[0][1].bypass = 1;
  screenInsertFX.draw();
  CHECK(std::string(mockGfxCells[15], 2) == "  ");
  insertSelect(&chipnomadState->project.masterInserts[0], insertOTT);
  InsertMeter master[2]{};
  master[0].module = insertOTT;
  master[0].bandsDb[0] = 3;
  master[0].bandsDb[1] = -6;
  chipnomadState->audioMonitor->beginRender();
  chipnomadState->audioMonitor->addInsertMeters(PROJECT_MAX_TRACKS, master);
  chipnomadState->audioMonitor->publish();
  monitorDisplayUpdate();
  screenInsertFXOpenMaster();
  screenInsertFX.setup(-1);
  screenInsertFX.draw();
  CHECK(std::string(mockGfxCells[8], 40).find("L-[#....] M+[##...] H-[.....]") == 0);
  monitorDisplaySetActive(false);
  chipnomadDestroy(chipnomadState);
  chipnomadState = previous;
  *pSongTrack = previousTrack;
  monitorDisplaySetActive(previousMonitorActive);
  if (previousMaster) screenInsertFXOpenMaster();
  else screenInsertFXOpenTrack();
  currentScreen = previousScreen;
}

TEST_SUITE("track inserts") {
  TEST_CASE("dynamics meters measure the processing stages without changing audio") {
    InsertConfig config[2]{};
    insertSelect(&config[0], insertCompressor);
    insertEdit(&config[0], 0, 0);
    insertEdit(&config[0], 1, 0);
    insertEdit(&config[0], 7, 0);
    insertSelect(&config[1], insertFinisher);
    insertEdit(&config[1], 3, 0);
    InsertAutomation a{}, b{};
    InsertChain measured(48000), reference(48000);
    measured.sync(config, &a);
    reference.sync(config, &b);
    uint8_t effective[2][8];
    values(config, effective);
    std::vector<float> audio(8192 * 2, 4.0f), expected = audio;
    InsertMeter meters[2]{};
    measured.process(audio.data(), 8192, effective, nullptr, nullptr, nullptr, nullptr, meters);
    reference.process(expected.data(), 8192, effective);
    CHECK(audio == expected);
    CHECK(meters[0].module == insertCompressor);
    CHECK(meters[0].reductionDb > 20);
    CHECK(meters[0].clipDb == 0);
    CHECK(meters[1].module == insertFinisher);
    CHECK(meters[1].reductionDb > 0);
    CHECK(meters[1].clipDb > 0);

    config[0].bypass = config[1].bypass = 1;
    measured.sync(config, &a);
    measured.process(audio.data(), 8192, effective, nullptr, nullptr, nullptr, nullptr, meters);
    measured.process(audio.data(), 8192, effective, nullptr, nullptr, nullptr, nullptr, meters);
    CHECK(meters[0].module == insertOff);
    CHECK(meters[1].module == insertOff);
  }

  TEST_CASE("OTT publishes the actual signed band gains") {
    InsertConfig config[2]{};
    insertSelect(&config[0], insertOTT);
    InsertAutomation automation{};
    InsertChain chain(48000);
    chain.sync(config, &automation);
    uint8_t effective[2][8];
    values(config, effective);
    auto audio = signal(8192);
    InsertMeter meters[2]{};
    chain.process(audio.data(), 8192, effective, nullptr, nullptr, nullptr, nullptr, meters);
    CHECK(meters[0].module == insertOTT);
    for (float db : meters[0].bandsDb) CHECK(std::isfinite(db));
    CHECK((fabsf(meters[0].bandsDb[0]) + fabsf(meters[0].bandsDb[1]) +
           fabsf(meters[0].bandsDb[2])) > 0.01f);
  }

  TEST_CASE("extended insert drives apply 24 dB and keep high-drive saturation audible") {
    auto render = [](int module, int gain, float input) {
      InsertConfig config[2]{};
      insertSelect(&config[0], module);
      insertEdit(&config[0], 0, gain);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> audio(4096 * 2, input);
      chain.process(audio.data(), 4096, effective);
      double energy = 0;
      for (size_t i = audio.size() / 2; i < audio.size(); ++i)
        energy += (double)audio[i] * audio[i];
      return sqrt(energy / (audio.size() / 2));
    };

    const double neutral = render(insertDistortion, 128, .00001f);
    CHECK(render(insertDistortion, 255, .00001f) / neutral ==
          doctest::Approx(pow(10.0, 24.0 / 20.0)).epsilon(.01));
    for (int value : {0, 60, 160, 191}) {
      const float drive = powf(10.0f, (24.0f * value / 255.0f) / 20.0f);
      CHECK(render(insertSaturation, value, .02f) ==
            doctest::Approx(tanhf(.02f * drive) / drive).epsilon(.003));
    }
    const double saturated = render(insertSaturation, 255, .02f);
    CHECK(saturated > render(insertSaturation, 191, .02f) * 1.8);
    CHECK(saturated == doctest::Approx(tanhf(.02f * powf(10.0f, 24.0f / 20.0f)) /
                                     powf(10.0f, 18.0f / 20.0f)).epsilon(.003));
    for (int module : {insertDistortion, insertSaturation}) {
      CHECK(insertMap(module, 0, 255) == doctest::Approx(24));
      char text[32];
      insertDescribe(text, sizeof(text), module, 0, 255);
      CHECK(std::string(text).find("24") != std::string::npos);
    }
  }

  TEST_CASE("outgoing Trance Gate keeps its parameters while browsing inserts backwards") {
    InsertConfig config[2]{}, referenceConfig[2]{};
    InsertAutomation automation{}, referenceAutomation{};
    InsertChain chain(48000), reference(48000);
    insertSelect(&config[0], insertTranceGate);
    config[0].values[3] = 255;
    config[0].values[6] = 0;
    referenceConfig[0] = config[0];
    chain.sync(config, &automation);
    reference.sync(referenceConfig, &referenceAutomation);
    uint8_t effective[2][8], referenceValues[2][8];
    values(config, effective);
    values(referenceConfig, referenceValues);
    std::vector<float> warm(1024 * 2, 0.25f), referenceWarm = warm;
    chain.process(warm.data(), 1024, effective);
    reference.process(referenceWarm.data(), 1024, referenceValues);

    insertSelect(&config[0], insertParametricEQ);
    referenceConfig[0] = config[0];
    memcpy(referenceConfig[0].values, referenceValues[0], 8);
    // Both paths fade the same old module, regardless of the incoming values.
    config[0].values[0] = 0;
    config[0].values[2] = 0;
    config[0].values[3] = 0;
    chain.sync(config, &automation);
    reference.sync(referenceConfig, &referenceAutomation);
    values(config, effective);
    values(referenceConfig, referenceValues);
    std::vector<float> output(64 * 2, 0.25f), expected = output;
    chain.process(output.data(), 64, effective);
    reference.process(expected.data(), 64, referenceValues);
    CHECK(output == expected);
  }

  TEST_CASE("insert transitions bound raw parameters for both slots and partial blocks") {
    InsertConfig config[2]{};
    InsertAutomation automation{};
    InsertChain chain(48000);
    uint8_t effective[2][8];
    for (int slot = 0; slot < 2; ++slot) {
      insertSelect(&config[slot], insertTranceGate);
      chain.sync(config, &automation);
      values(config, effective);
      auto audio = signal(1024);
      chain.process(audio.data(), 1024, effective);
      for (int module : {insertParametricEQ, insertTranceGate, insertDestruction,
                         insertTranceGate, insertOff}) {
        insertSelect(&config[slot], module);
        chain.sync(config, &automation);
        memset(effective, 255, sizeof(effective));
        for (int frames : {1, 63, 128, 257, 1024}) {
          audio = signal(frames);
          chain.process(audio.data(), frames, effective);
          CHECK(std::all_of(audio.begin(), audio.end(), [](float x) { return std::isfinite(x); }));
        }
      }
    }
  }

  TEST_CASE("Compressor Detect keeps legacy choices and names eight sidechain tracks") {
    CHECK(insertParameterMaximum(insertCompressor, 5) == 10);
    char label[32];
    const char* internal[] = {"Stereo", "Left", "Right"};
    for (int choice = 0; choice <= 10; ++choice) {
      insertDescribe(label, sizeof(label), insertCompressor, 5, choice);
      std::string expected = choice < 3 ? internal[choice] : "Track " + std::to_string(choice - 2);
      CHECK(std::string(label) == expected);
    }
    InsertConfig c[2]{};
    insertSelect(&c[0], insertCompressor);
    c[0].values[0] = 0;
    c[0].values[1] = 0;
    c[0].values[4] = 7;
    c[0].values[5] = 3;
    InsertAutomation automation{};
    InsertChain chain(48000);
    chain.sync(c, &automation);
    uint8_t effective[2][8];
    values(c, effective);
    std::vector<float> loud(4096 * 2, 0.25f), quiet = loud;
    std::vector<float> kick(4096, 0.9f);
    const float* source[2] = {kick.data(), nullptr};
    chain.process(loud.data(), 4096, effective, source);
    chain.reset();
    chain.process(quiet.data(), 4096, effective);
    CHECK(std::abs(loud.back()) < std::abs(quiet.back()) * 0.2f);
    CHECK(quiet.back() == doctest::Approx(0.25f).epsilon(1e-5));
  }

  TEST_CASE("Rotary speed spans slow LFO rates through the existing maximum") {
    float previous = 0;
    for (int value = 0; value <= 255; ++value) {
      float hz = insertMap(insertRotary, 0, value);
      CHECK(hz > previous);
      previous = hz;
    }
    CHECK(insertMap(insertRotary, 0, 0) == doctest::Approx(0.01f));
    CHECK(insertMap(insertRotary, 0, 255) == doctest::Approx(25.f));
    CHECK(insertMap(insertRotary, 0, insertDescriptor(insertRotary).parameters[0].initial)
          == doctest::Approx(0.8f).epsilon(0.02));
    // Count real left/right amplitude cycles on steady input, after the
    // initial delay fill and bypass fade. This exercises the DSP's rate too.
    for (int speed : {0, 143, 255}) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertRotary);
      insertEdit(&config[0], 0, speed);
      insertEdit(&config[0], 1, 255);
      insertEdit(&config[0], 3, 255);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      const int seconds = speed == 0 ? 105 : 4;
      std::vector<float> audio(seconds * 48000 * 2, 0.25f);
      chain.process(audio.data(), seconds * 48000, effective);
      int crossings = 0;
      int firstCrossing = 0;
      for (int frame = 48001; frame < seconds * 48000; ++frame) {
        float before = audio[2 * frame - 1] - audio[2 * frame - 2];
        float now = audio[2 * frame + 1] - audio[2 * frame];
        if (before <= 0 && now > 0) {
          if (!crossings) firstCrossing = frame;
          ++crossings;
        }
      }
      CHECK(std::abs(crossings - (seconds - 1) * insertMap(insertRotary, 0, speed)) <= 1);
      if (speed == 0) CHECK(firstCrossing / 48000.f == doctest::Approx(100.f).epsilon(0.001));
    }
  }

  TEST_CASE("tracker insert popup describes every module on the selected track and slot") {
    auto* previous = chipnomadState;
    auto* previousScreen = currentScreen;
    chipnomadState = chipnomadCreate();
    screensInitAll();
    currentScreen = &screenPhrase;
    // A deliberately different first track catches accidental track-zero lookup.
    insertSelect(&chipnomadState->project.trackInserts[0][0], insertDistortion);
    *pSongTrack = 3;
    for (int module = 0; module < insertModuleCount; ++module) {
      for (int slot = 0; slot < 2; ++slot) {
        insertSelect(&chipnomadState->project.trackInserts[3][slot], module);
        const auto& descriptor = insertDescriptor(module);
        for (int parameter = 0; parameter < 8; ++parameter) {
          CAPTURE(module);
          CAPTURE(slot);
          CAPTURE(parameter);
          auto fx = FX(fxF11 + slot * 8 + parameter);
          std::string description = helpFXDescription(fx, EMPTY_VALUE_8);
          size_t lineStart = 0;
          do {
            size_t lineEnd = description.find('\n', lineStart);
            if (lineEnd == std::string::npos) lineEnd = description.size();
            CHECK(lineEnd - lineStart <= 33); // keep clear of the track sidebar
            lineStart = lineEnd + 1;
          } while (lineStart < description.size());
          CHECK(description.find(descriptor.name) != std::string::npos);
          if (parameter < descriptor.count) {
            CHECK(description.find(descriptor.parameters[parameter].name) != std::string::npos);
            CHECK(description.find("absolute track control") != std::string::npos);
          } else {
            CHECK(description.find("no effect") != std::string::npos);
          }
          for (int table : {0, 1}) {
            gfxClear();
            fxEditFullDraw(fx, EMPTY_VALUE_8, table);
            if (parameter < descriptor.count) {
              CHECK(std::string(mockGfxCells[1], 40).find(descriptor.name) != std::string::npos);
            } else {
              std::string drawn;
              for (const auto& row : mockGfxCells) drawn.append(row, 35);
              CHECK(drawn.find("Unused") == std::string::npos);
              CHECK(drawn.find(fxNames[fx].name) == std::string::npos);
            }
          }
        }
      }
    }
    insertSelect(&chipnomadState->project.trackInserts[3][1], insertRotary);
    FXCell fx = {fxF21, 254}, last = {fxF21, 0};
    editFXValue(CellEditAction::increase, &fx, &last, 0, EMPTY_VALUE_8);
    CHECK(fx.value == 255);
    CHECK(std::string(screenGetActiveMessage()) == "Rotary Speed: 25 Hz");
    chipnomadDestroy(chipnomadState);
    chipnomadState = previous;
    currentScreen = previousScreen;
  }

  TEST_CASE("roll and popup offer only configured insert controls") {
    auto* previous = chipnomadState;
    auto* previousScreen = currentScreen;
    chipnomadState = chipnomadCreate();
    screensInitAll();
    currentScreen = &screenPhrase;
    *pSongTrack = 3;
    insertSelect(&chipnomadState->project.trackInserts[0][0], insertCompressor);
    for (int first = 0; first < insertModuleCount; ++first) {
      for (int second = 0; second < insertModuleCount; ++second) {
        CAPTURE(first); CAPTURE(second);
        auto* config = chipnomadState->project.trackInserts[3];
        insertSelect(&config[0], first);
        insertSelect(&config[1], second);
        config[0].bypass = config[1].bypass = 1; // Still editable while bypassed.
        std::vector<int> expected;
        for (int slot = 0; slot < 2; ++slot)
          for (int p = 0; p < insertDescriptor(config[slot].module).count; ++p)
            expected.push_back(fxF11 + slot * 8 + p);
        for (int table : {0, 1}) {
          for (int direction : {-1, 1}) {
            FXCell fx = {(FXId)(direction > 0 ? fxF11 - 1 : fxF28 + 1), 73};
            FXCell last = fx;
            std::vector<int> seen;
            for (int attempts = 0; attempts < fxTotalCount; ++attempts) {
              const int before = fx.command;
              editFX(direction > 0 ? CellEditAction::increase : CellEditAction::decrease,
                     &fx, &last, table, EMPTY_VALUE_8);
              if (fx.command == before || fx.command < fxF11 || fx.command > fxF28) break;
              seen.push_back(fx.command);
              CHECK(fx.value == 73);
            }
            if (direction < 0) std::reverse(seen.begin(), seen.end());
            CHECK(seen == expected);
          }
          // Traverse through both slot groups using real popup input.
          fxEditFullDraw(fxARP, EMPTY_VALUE_8, table);
          std::string popup;
          for (const auto& row : mockGfxCells) popup.append(row, 35);
          for (int slot = 0; slot < 2; ++slot) {
            std::string title = "TF" + std::to_string(slot + 1) + ": " + insertDescriptor(config[slot].module).name;
            CHECK((popup.find(title) != std::string::npos) == (config[slot].module != insertOff));
          }
          std::vector<int> seen;
          int before = -1;
          for (int attempts = 0; attempts < fxTotalCount; ++attempts) {
            FXCell selected = {FX_ID_EMPTY, 73}, last = {};
            fxEditInput(0, 1, &selected, &last);
            if (selected.command == before) break;
            before = selected.command;
            if (selected.command >= fxF11 && selected.command <= fxF28) seen.push_back(selected.command);
            fxEditInput(keyEdit | keyRight, 1, &selected, &last);
          }
          CHECK(seen == expected);
          // Cached FX from another track cannot insert an unused address.
          FXCell stale = {fxF28, 73}, cell = {FX_ID_EMPTY, 0};
          editFX(CellEditAction::tap, &cell, &stale, table, EMPTY_VALUE_8);
          CHECK(cell.value == 73);
          if (cell.command >= fxF11 && cell.command <= fxF28)
            CHECK(std::find(expected.begin(), expected.end(), cell.command) != expected.end());
          else CHECK(expected.empty());
        }
      }
    }
    chipnomadDestroy(chipnomadState);
    chipnomadState = previous;
    currentScreen = previousScreen;
  }

  TEST_CASE("metadata addresses all native controls with exact neutral and discrete values") {
    CHECK(fxF11 > fxATY);
    CHECK(fxF28 < 255);
    CHECK(genericModFirstInsert == 29);
    const int counts[] = {0, 8, 4, 2, 6, 6, 5, 4, 5, 4, 4, 4, 8, 6, 8, 8, 6, 8,
                         6, 5, 5, 8, 8, 6, 7, 8, 8};
    static_assert(sizeof(counts) / sizeof(counts[0]) == insertModuleCount, "Test covers every module");
    for (int m = 0; m < insertModuleCount; ++m) {
      CHECK(insertDescriptor(m).count == counts[m]);
      InsertConfig c{};
      insertSelect(&c, m);
      for (int p = 0; p < counts[m]; ++p) {
        const auto& d = insertDescriptor(m).parameters[p];
        CHECK(insertClamp(m, p, 0) == (d.mapping == InsertMapping::discrete ? (int)d.minimum : 0));
        CHECK(insertMap(m, p, 0) == doctest::Approx(d.minimum));
        CHECK(insertMap(m, p, 255) == doctest::Approx(d.maximum));
        if (d.mapping == InsertMapping::bipolar) CHECK(insertMap(m, p, 128) == 0);
        for (int v = -1; v <= 256; ++v) CHECK(std::isfinite(insertMap(m, p, v)));
      }
      CHECK(insertClamp(m, 8, 255) == 0);
    }
    CHECK(insertDescriptor(999).count == 0);
  }

  TEST_CASE("spatial inserts render independently and retain an exact dry Mix") {
    const int modules[] = {insertCloudsReverb, insertBeadsReverb, insertPingPongDelay,
                           insertTapeEcho, insertDiffusingEchoverb};
    const int mixParameters[] = {4, 3, 3, 6, 6};
    for (int i = 0; i < 5; ++i) {
      SpatialInsertPool pool;
      InsertChain first(48000), second(48000);
      InsertConfig a[2]{}, b[2]{};
      InsertAutomation aa{}, ab{};
      insertSelect(&a[0], modules[i]);
      insertSelect(&b[0], modules[i]);
      insertEdit(&a[0], mixParameters[i], 0);
      insertEdit(&b[0], mixParameters[i], 0);
      auto firstHandle = pool.prepare(0, modules[i], 48000);
      auto secondHandle = pool.prepare(1, modules[i], 48000);
      REQUIRE(firstHandle);
      REQUIRE(secondHandle);
      CHECK(firstHandle.get() != secondHandle.get());
      first.attachSpatial(0, firstHandle);
      second.attachSpatial(0, secondHandle);
      first.sync(a, &aa);
      second.sync(b, &ab);
      uint8_t av[2][8], bv[2][8];
      values(a, av);
      values(b, bv);
      auto dry = signal(2048);
      auto exactDry = dry;
      first.process(dry.data(), 2048, av);
      CHECK(dry == exactDry);

      insertEdit(&a[0], mixParameters[i], 255);
      insertEdit(&b[0], mixParameters[i], 255);
      first.sync(a, &aa);
      second.sync(b, &ab);
      values(a, av);
      values(b, bv);
      auto output = signal(16384);
      auto identical = output;
      const auto input = output;
      first.process(output.data(), 16384, av);
      second.process(identical.data(), 16384, bv);
      CHECK(std::all_of(output.begin(), output.end(), [](float x) { return std::isfinite(x); }));
      CHECK(std::all_of(identical.begin(), identical.end(), [](float x) { return std::isfinite(x); }));
      CHECK(output != input);
      CHECK(identical != input);
      std::vector<float> tail(8192 * 2, 0.0f);
      first.process(tail.data(), 8192, av);
      CHECK(std::any_of(tail.begin(), tail.end(), [](float x) { return std::abs(x) > 1.0e-7f; }));
      a[0].bypass = 1;
      first.sync(a, &aa);
      auto bypassed = signal(512);
      const auto bypassDry = bypassed;
      first.process(bypassed.data(), 512, av);
      CHECK(std::equal(bypassed.end() - 128 * 2, bypassed.end(), bypassDry.end() - 128 * 2,
        [](float a, float b) { return std::abs(a - b) < 1.0e-6f; }));
    }
  }

  TEST_CASE("spatial ducking affects only wet, follows its source and releases smoothly") {
    SpatialInsertPool pool;
    InsertChain plain(48000), ducked(48000), silent(48000), dry(48000);
    InsertConfig configs[4][2]{};
    InsertAutomation automation[4]{};
    SpatialInsertPool::Handle handles[4];
    InsertChain* chains[] = {&plain, &ducked, &silent, &dry};
    for (int i = 0; i < 4; ++i) {
      insertSelect(&configs[i][0], insertPingPongDelay);
      insertEdit(&configs[i][0], 0, 1);
      insertEdit(&configs[i][0], 1, 0);
      insertEdit(&configs[i][0], 3, i == 3 ? 0 : 255);
      insertEdit(&configs[i][0], 4, i == 0 ? 0 : 1);
      handles[i] = pool.prepare(i, insertPingPongDelay, 48000);
      REQUIRE(handles[i]);
      chains[i]->attachSpatial(0, handles[i]);
      chains[i]->sync(configs[i], &automation[i]);
    }

    constexpr int frames = 12000;
    std::vector<float> input(frames * 2, 0.5f);
    std::vector<float> detector(frames, 0.0f);
    std::vector<float> silentDetector(frames, 0.0f);
    std::fill(detector.begin(), detector.begin() + 6000, 0.8f);
    auto plainOutput = input;
    auto duckOutput = input;
    auto silentOutput = input;
    auto dryOutput = input;
    uint8_t effective[4][2][8];
    for (int i = 0; i < 4; ++i) values(configs[i], effective[i]);
    const float* activeSource[2] = {detector.data(), nullptr};
    const float* silentSource[2] = {silentDetector.data(), nullptr};
    plain.process(plainOutput.data(), frames, effective[0]);
    ducked.process(duckOutput.data(), frames, effective[1], activeSource);
    silent.process(silentOutput.data(), frames, effective[2], silentSource);
    dry.process(dryOutput.data(), frames, effective[3], activeSource);
    CHECK(std::abs(duckOutput[2000 * 2]) < std::abs(plainOutput[2000 * 2]) * 0.5f);
    CHECK(std::abs(duckOutput[11000 * 2]) > std::abs(duckOutput[2000 * 2]) * 1.5f);
    CHECK(silentOutput == plainOutput);
    CHECK(dryOutput == input);
  }

  TEST_CASE("spatial duck release follows live tempo") {
    auto measure = [](float tickRate) {
      SpatialInsertPool pool;
      InsertChain chain(48000);
      InsertConfig config[2]{};
      insertSelect(&config[0], insertPingPongDelay);
      insertEdit(&config[0], 0, 1);
      insertEdit(&config[0], 1, 0);
      insertEdit(&config[0], 3, 255);
      insertEdit(&config[0], 4, 1);
      auto handle = pool.prepare(0, insertPingPongDelay, 48000);
      REQUIRE(handle);
      chain.attachSpatial(0, handle);
      InsertAutomation automation{};
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> warm(48000 * 2, .5f), detector(48000, .5f);
      const float* source[2] = {detector.data(), nullptr};
      chain.process(warm.data(), 48000, effective, source);
      chain.setTempo(tickRate);
      std::vector<float> audio(4800 * 2, .5f), silence(4800, 0);
      source[0] = silence.data();
      chain.process(audio.data(), 4800, effective, source);
      return audio.back();
    };
    const float slow = measure(25), normal = measure(50), fast = measure(100);
    CHECK(slow < normal);
    CHECK(normal < fast);
    CHECK(normal == doctest::Approx(.5f / (1.0f + 16.0f * expf(-1.0f))).epsilon(.01));
    CHECK(slow == doctest::Approx(.5f / (1.0f + 16.0f * expf(-.5f))).epsilon(.01));
    CHECK(fast == doctest::Approx(.5f / (1.0f + 16.0f * expf(-2.0f))).epsilon(.01));
  }

  TEST_CASE("spatial histories are isolated across track and slot instances") {
    const int modules[] = {insertCloudsReverb, insertBeadsReverb, insertPingPongDelay,
                           insertTapeEcho, insertDiffusingEchoverb};
    for (int module : modules) {
      INFO("module ", module);
      SpatialInsertPool pool;
      InsertChain first(48000), second(48000);
      InsertConfig config[2]{};
      InsertAutomation a{}, b{};
      insertSelect(&config[0], module);
      insertEdit(&config[0], insertDescriptor(module).count - 2, 255);
      if (module == insertPingPongDelay || module == insertDiffusingEchoverb)
        insertEdit(&config[0], 0, 1);
      auto firstHandle = pool.prepare(0, module, 48000);
      auto secondHandle = pool.prepare(2, module, 48000);
      auto otherSlot = pool.prepare(1, module, 48000);
      REQUIRE(firstHandle);
      REQUIRE(secondHandle);
      REQUIRE(otherSlot);
      CHECK(firstHandle.get() != otherSlot.get());
      first.attachSpatial(0, firstHandle);
      second.attachSpatial(0, secondHandle);
      first.sync(config, &a);
      second.sync(config, &b);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> input(4096 * 2, 0.5f), silent(4096 * 2, 0.0f);
      first.process(input.data(), 4096, effective);
      second.process(silent.data(), 4096, effective);
      input.assign(24000 * 2, 0.0f);
      silent.assign(24000 * 2, 0.0f);
      first.process(input.data(), 24000, effective);
      second.process(silent.data(), 24000, effective);
      CHECK(std::any_of(input.begin(), input.end(), [](float x) { return std::abs(x) > 1e-7f; }));
      CHECK(std::all_of(silent.begin(), silent.end(), [](float x) { return x == 0.0f; }));
    }
  }

  TEST_CASE("spatial pools allocate only selected instances and reclaim released slots") {
    SpatialInsertPool pool;
    CHECK(pool.allocated() == 0);
    {
      auto first = pool.prepare(0, insertCloudsReverb, 48000);
      auto snapshot = pool.prepare(0, insertCloudsReverb, 48000);
      auto second = pool.prepare(1, insertCloudsReverb, 48000);
      REQUIRE(first);
      REQUIRE(snapshot);
      REQUIRE(second);
      CHECK(first.get() == snapshot.get());
      CHECK(first.get() != second.get());
      CHECK(pool.allocated() == 2);
      pool.collect();
      CHECK(pool.allocated() == 2);
    }
    pool.collect();
    CHECK(pool.allocated() == 0);
  }

  TEST_CASE("rapid spatial changes use the latest prepared effect") {
    SpatialInsertPool pool;
    InsertChain chain(48000);
    InsertConfig config[2]{};
    InsertAutomation automation{};
    uint8_t effective[2][8];
    auto apply = [&](int module) {
      insertSelect(&config[0], module);
      insertEdit(&config[0], insertDescriptor(module).count - 2, 255);
      auto handle = pool.prepare(0, module, 48000);
      REQUIRE(handle);
      chain.attachSpatial(0, handle);
      chain.sync(config, &automation);
      values(config, effective);
    };
    apply(insertPingPongDelay);
    auto samples = signal(2048);
    chain.process(samples.data(), 2048, effective);
    apply(insertCloudsReverb);
    apply(insertBeadsReverb);
    samples = signal(24000);
    const auto dry = samples;
    chain.process(samples.data(), 24000, effective);
    CHECK(samples != dry);
    CHECK(std::all_of(samples.begin(), samples.end(), [](float x) { return std::isfinite(x); }));
    chain.reset();
    samples.assign(24000 * 2, 0.0f);
    chain.process(samples.data(), 24000, effective);
    CHECK(std::all_of(samples.begin(), samples.end(), [](float x) { return x == 0.0f; }));
  }

  TEST_CASE("spatial insert remains attached after transport reset") {
    const int modules[] = {insertCloudsReverb, insertBeadsReverb, insertPingPongDelay,
                           insertTapeEcho, insertDiffusingEchoverb};
    for (int module : modules) {
      INFO("module ", module);
      SpatialInsertPool pool;
      InsertChain chain(48000);
      InsertConfig config[2]{};
      InsertAutomation automation{};
      insertSelect(&config[0], module);
      insertEdit(&config[0], insertDescriptor(module).count - 2, 255);
      if (module == insertPingPongDelay || module == insertDiffusingEchoverb)
        insertEdit(&config[0], 0, 1);
      auto handle = pool.prepare(0, module, 48000);
      REQUIRE(handle);
      chain.attachSpatial(0, handle);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> input(24000 * 2, 0.5f);
      chain.process(input.data(), 24000, effective);
      chain.reset();
      input.assign(24000 * 2, 0.0f);
      chain.process(input.data(), 24000, effective);
      CHECK(std::all_of(input.begin(), input.end(), [](float x) { return x == 0.0f; }));
      input.assign(24000 * 2, 0.5f);
      chain.process(input.data(), 24000, effective);
      CHECK(input.back() != doctest::Approx(0.5f));
    }
  }

  TEST_CASE("Stereo Width has exact endpoints, widens stereo and creates mono-compatible Side") {
    CHECK(insertMap(insertStereoWidth, 0, 0) == doctest::Approx(0.0f));
    CHECK(insertMap(insertStereoWidth, 0, 128) == doctest::Approx(1.0f));
    CHECK(insertMap(insertStereoWidth, 0, 255) == doctest::Approx(2.0f));
    CHECK(insertMap(insertStereoWidth, 2, 0) == 0.0f);
    CHECK(insertMap(insertStereoWidth, 2, 255) == doctest::Approx(400.0f));

    InsertConfig config[2]{};
    insertSelect(&config[0], insertStereoWidth);
    CHECK(config[0].values[0] == 255);
    CHECK(config[0].values[1] == 255);
    CHECK(config[0].values[7] == 255);
    insertEdit(&config[0], 0, 128);
    InsertAutomation automation{};
    InsertChain chain(48000);
    chain.sync(config, &automation);
    uint8_t effective[2][8];
    values(config, effective);

    auto dry = signal(1024), unity = dry;
    chain.process(unity.data(), 1024, effective);
    CHECK(unity == dry);

    insertEdit(&config[0], 0, 0);
    chain.sync(config, &automation);
    values(config, effective);
    auto folded = signal(1024);
    chain.process(folded.data(), 1024, effective); // Finish the parameter fade.
    folded = signal(1024);
    chain.process(folded.data(), 1024, effective);
    for (int frame = 0; frame < 1024; ++frame)
      CHECK(folded[frame * 2] == doctest::Approx(folded[frame * 2 + 1]).epsilon(1e-6));

    insertEdit(&config[0], 0, 255);
    chain.sync(config, &automation);
    values(config, effective);
    std::vector<float> mono(4096 * 2);
    for (int frame = 0; frame < 4096; ++frame)
      mono[frame * 2] = mono[frame * 2 + 1] = 0.3f * sinf(frame * 0.071f);
    auto widenedMono = mono;
    chain.process(widenedMono.data(), 4096, effective);
    bool hasSide = false;
    for (int frame = 512; frame < 4096; ++frame) {
      hasSide |= fabsf(widenedMono[frame * 2] - widenedMono[frame * 2 + 1]) > 1e-4f;
      CHECK((widenedMono[frame * 2] + widenedMono[frame * 2 + 1]) * 0.5f ==
            doctest::Approx(mono[frame * 2]).epsilon(1e-5));
    }
    CHECK(hasSide);

    insertEdit(&config[0], 7, 0);
    values(config, effective);
    auto mixedDry = mono;
    chain.process(mixedDry.data(), 4096, effective);
    CHECK(mixedDry == mono);

    insertEdit(&config[0], 7, 255);
    insertEdit(&config[0], 0, 128);
    insertEdit(&config[0], 3, 255);
    chain.sync(config, &automation);
    values(config, effective);
    auto sideEQ = signal(4096), unshaped = sideEQ;
    chain.process(sideEQ.data(), 4096, effective);
    bool eqChanged = false;
    for (size_t i = 1024; i < sideEQ.size(); ++i)
      eqChanged |= fabsf(sideEQ[i] - unshaped[i]) > 1e-5f;
    CHECK(eqChanged);

    insertEdit(&config[0], 3, 128);
    insertEdit(&config[0], 0, 255);
    chain.sync(config, &automation);
    values(config, effective);
    InsertChain stereoChain(48000);
    stereoChain.sync(config, &automation);
    std::vector<float> stereo(1024 * 2);
    for (int frame = 0; frame < 1024; ++frame) {
      stereo[frame * 2] = 0.25f;
      stereo[frame * 2 + 1] = -0.25f;
    }
    stereoChain.process(stereo.data(), 1024, effective);
    CHECK(stereo.back() == doctest::Approx(-0.5f).epsilon(1e-5));
  }
  TEST_CASE("trance gate has named patterns, deterministic cycles and smooth dry/wet control") {
    InsertConfig c[2]{};
    insertSelect(&c[0], insertTranceGate);
    CHECK(std::string(insertDescriptor(insertTranceGate).name) == "Trance Gate");
    char described[64];
    insertDescribe(described, sizeof(described), insertTranceGate, 0, 14);
    CHECK(std::string(described) == "0E Gate Sweep");
    insertDescribe(described, sizeof(described), insertTranceGate, 5, 3);
    CHECK(std::string(described) == "Chaos");
    c[0].values[0] = 1;   // Four Floor
    c[0].values[1] = 12;  // 1/32 = 3 ticks
    c[0].values[2] = 15;
    c[0].values[3] = 255;
    c[0].values[6] = 0;
    c[0].values[7] = 255;
    InsertAutomation a{};
    InsertChain whole(48000), split(48000);
    whole.setTempo(2400); split.setTempo(2400); // 60 frames per 1/32 step
    whole.sync(c, &a); split.sync(c, &a);
    uint8_t v[2][8]; values(c, v);
    std::vector<float> x(960 * 2, .25f), y = x;
    whole.process(x.data(), 960, v);
    for (int frame = 0; frame < 960; ++frame) split.process(y.data() + frame * 2, 1, v);
    for (size_t i = 0; i < x.size(); ++i) CHECK(x[i] == doctest::Approx(y[i]).epsilon(1e-6));
    CHECK(x[200] < .2f); // The 1st 1/32 is open; the following seven fade closed.
    whole.trigger();
    std::vector<float> retrigger(120 * 2, .25f);
    whole.process(retrigger.data(), 120, v);
    CHECK(retrigger[0] < retrigger[100]);
    c[0].values[7] = 0;
    values(c, v);
    std::vector<float> dry(240 * 2, .25f);
    split.process(dry.data(), 240, v);
    for (float sample : dry) CHECK(sample == doctest::Approx(.25f).epsilon(1e-6));
  }
  TEST_CASE("user trance gates follow shared AY waves in all playback modes") {
    uint8_t waves[8][32]{};
    for (int slot = 0; slot < 8; ++slot) {
      waves[slot][slot] = 1;
      waves[slot][15] = 15;
      waves[slot][16] = 15;
      CHECK(tranceGatePatternMask(64 + slot, waves) == ((0x80000000u >> slot) | 0x18000u));
    }
    CHECK(tranceGatePatternMask(72, waves) == 0);
    CHECK(tranceGatePatternMask(64, nullptr) == 0);
    char name[32];
    insertDescribe(name, sizeof(name), insertTranceGate, 0, 71);
    CHECK(std::string(name) == "47 AY 07");
    CHECK(insertClamp(insertTranceGate, 0, 255) == 71);

    // User 40 reproduces preset 02, including rotation.
    for (int i = 0; i < 16; ++i) waves[0][i] = i % 2 ? 0 : 7;
    for (int mode = 0; mode < 4; ++mode) {
      InsertConfig preset[2]{}, user[2]{};
      insertSelect(&preset[0], insertTranceGate);
      preset[0].values[0] = 2;
      preset[0].values[1] = 12;
      preset[0].values[3] = 255;
      preset[0].values[4] = 3;
      preset[0].values[5] = mode;
      preset[0].values[6] = 0;
      user[0] = preset[0];
      user[0].values[0] = 64;
      // Chaos uses the pattern number as its seed; use a fixed all-open wave
      // to test its identical no-shuffle case.
      if (mode == 3) {
        preset[0].values[0] = 0;
        std::fill_n(waves[0], 16, 7);
      }
      InsertAutomation a{}, b{};
      InsertChain reference(48000), custom(48000);
      reference.setTempo(2400); custom.setTempo(2400);
      reference.sync(preset, &a); custom.sync(user, &b);
      uint8_t pv[2][8], uv[2][8]; values(preset, pv); values(user, uv);
      std::vector<float> x(2048 * 2, .25f), y = x;
      reference.process(x.data(), 2048, pv);
      custom.process(y.data(), 2048, uv, nullptr, waves);
      for (size_t i = 0; i < x.size(); ++i) CHECK(x[i] == doctest::Approx(y[i]).epsilon(1e-6));
      std::fill_n(waves[0], 16, 0);
      custom.trigger();
      std::vector<float> closed(1024 * 2, .25f);
      custom.process(closed.data(), 1024, uv, nullptr, waves);
      CHECK(closed.back() == doctest::Approx(0).epsilon(1e-6));
      for (int i = 0; i < 16; ++i) waves[0][i] = i % 2 ? 0 : 7;
    }
  }
  TEST_CASE("user trance gate plays all 32 AY steps and supports rotation and direction") {
    uint8_t waves[8][32]{};
    for (int i = 0; i < 32; ++i) waves[0][i] = (i == 0 || i == 16 || i == 31 || i % 7 == 0) ? 15 : 0;
    for (int length : {17, 32}) for (int mode : {0, 1, 2}) for (int phase : {0, 5, 31}) {
      CAPTURE(length);
      CAPTURE(mode);
      CAPTURE(phase);
      InsertConfig config[2]{};
      insertSelect(&config[0], insertTranceGate);
      insertEdit(&config[0], 0, 64);
      insertEdit(&config[0], 1, 9);
      insertEdit(&config[0], 2, length - 1);
      insertEdit(&config[0], 3, 255);
      insertEdit(&config[0], 4, phase);
      insertEdit(&config[0], 5, mode);
      insertEdit(&config[0], 6, 0);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.setTempo(2400);
      chain.sync(config, &automation);
      uint8_t effective[2][8]; values(config, effective);
      std::vector<float> warm(240 * 2, .25f);
      chain.process(warm.data(), 240, effective, nullptr, waves);
      chain.trigger();
      const int span = mode == 2 ? 2 * length - 2 : length;
      for (int step = 0; step < span + 1; ++step) {
        std::vector<float> audio(120 * 2, .25f);
        chain.process(audio.data(), 120, effective, nullptr, waves);
        int position = step % span;
        if (mode == 1) position = length - 1 - position;
        if (mode == 2 && position >= length) position = span - position;
        bool open = waves[0][(position - phase + 32) & 31] != 0;
        CAPTURE(step);
        CAPTURE(position);
        if (open) CHECK(audio.back() > .2f);
        else CHECK(audio.back() < .05f);
      }
    }
    InsertConfig config{};
    insertSelect(&config, insertTranceGate);
    insertEdit(&config, 0, 64);
    insertEdit(&config, 2, 31);
    insertEdit(&config, 4, 31);
    insertEdit(&config, 0, 1);
    CHECK(config.values[2] == 15);
    CHECK(config.values[4] == 15);
    InsertConfig chaos[2]{};
    insertSelect(&chaos[0], insertTranceGate);
    insertEdit(&chaos[0], 0, 64);
    insertEdit(&chaos[0], 2, 31);
    insertEdit(&chaos[0], 5, 3);
    InsertAutomation a{}, b{};
    InsertChain whole(48000), split(48000);
    whole.setTempo(2400); split.setTempo(2400);
    whole.sync(chaos, &a); split.sync(chaos, &b);
    uint8_t effective[2][8]; values(chaos, effective);
    std::vector<float> x(4096 * 2, .25f), y = x;
    whole.process(x.data(), 4096, effective, nullptr, waves);
    for (int frame = 0; frame < 4096; frame += 64)
      split.process(y.data() + frame * 2, 64, effective, nullptr, waves);
    CHECK(x == y);
  }
  TEST_CASE("user trance gates survive project and AY wave export roundtrips") {
    auto project = std::make_unique<Project>();
    auto loaded = std::make_unique<Project>();
    projectInit(project.get());
    projectInit(loaded.get());
    project->chipsCount = 1;
    project->tickRate = 50;
    calculateLinearPitchTable12TET(project.get());
    fillFXNames();
    getInstrumentFunctions(InstrumentType::AY1).init(&project->instruments[0]);
    Modulation& mod = project->instruments[0].modulation[0];
    mod.type = ModulationType::Sequence;
    mod.p1 = static_cast<uint8_t>(SequenceSource::tranceGate);
    sequenceGateDefaults(&mod);
    sequenceGateSetPattern(&mod, 71);
    sequenceGateSetLength(&mod, 32);
    insertSelect(&project->trackInserts[0][0], insertTranceGate);
    insertEdit(&project->trackInserts[0][0], 0, 64);
    insertEdit(&project->trackInserts[0][0], 2, 31);
    insertEdit(&project->trackInserts[0][0], 4, 31);
    insertSelect(&project->masterInserts[0], insertTranceGate);
    insertEdit(&project->masterInserts[0], 0, 71);
    for (int w = 0; w < 8; ++w)
      for (int i = 0; i < 32; ++i) project->ayWavetables[w][i] = (w + i) % 16;
    REQUIRE(projectSave(project.get(), "build/tests/trance-user.cct") == 0);
    REQUIRE(projectLoad(loaded.get(), "build/tests/trance-user.cct") == 0);
    CHECK(loaded->trackInserts[0][0].values[0] == 64);
    CHECK(loaded->trackInserts[0][0].values[2] == 31);
    CHECK(loaded->trackInserts[0][0].values[4] == 31);
    CHECK(loaded->masterInserts[0].values[0] == 71);
    CHECK(sequenceGatePattern(&loaded->instruments[0].modulation[0]) == 71);
    CHECK(sequenceGateLength(&loaded->instruments[0].modulation[0]) == 32);
    CHECK(memcmp(project->ayWavetables, loaded->ayWavetables, 8 * 32) == 0);
    REQUIRE(instrumentSave(project.get(), "build/tests/trance-user.cni", 0) == 0);
    REQUIRE(instrumentLoad(loaded.get(), "build/tests/trance-user.cni", 0) == 0);
    CHECK(sequenceGatePattern(&loaded->instruments[0].modulation[0]) == 71);
    CHECK(sequenceGateLength(&loaded->instruments[0].modulation[0]) == 32);
    REQUIRE(ayWavetableSave("build/tests/trance-user.aywave", project->ayWavetables, 0, 8) == 1);
    for (int w = 0; w < 8; ++w) memset(loaded->ayWavetables[w], 0, sizeof(loaded->ayWavetables[w]));
    REQUIRE(ayWavetableLoad("build/tests/trance-user.aywave", loaded->ayWavetables, 0) == 8);
    CHECK(memcmp(project->ayWavetables, loaded->ayWavetables, 8 * 32) == 0);
    projectFree(project.get());
    projectFree(loaded.get());
    std::remove("build/tests/trance-user.cct");
    std::remove("build/tests/trance-user.cni");
    std::remove("build/tests/trance-user.aywave");
  }
  TEST_CASE("track and master user gates read the audio project snapshot") {
    for (bool master : {false, true}) {
      Engine engine;
      auto& project = engine.s->project;
      auto& gate = master ? project.masterInserts[0] : project.trackInserts[0][0];
      insertSelect(&gate, insertTranceGate);
      insertEdit(&gate, 0, 64);
      insertEdit(&gate, 1, 0);
      insertEdit(&gate, 3, 255);
      insertEdit(&gate, 6, 0);
      std::fill_n(project.ayWavetables[0], 16, 0);
      engine.start();
      float audio[512];
      auto renderLevel = [&] {
        float level = 0;
        for (int block = 0; block < 8; ++block) {
          REQUIRE(chipnomadRender(engine.s, audio, 256) == 256);
          if (block >= 4) for (float sample : audio) level += fabsf(sample);
        }
        return level;
      };
      CHECK(renderLevel() < 0.001f);
      std::fill_n(project.ayWavetables[0], 16, 15);
      CHECK(renderLevel() < 0.001f);
      REQUIRE(chipnomadQueueProjectRefresh(engine.s));
      CHECK(renderLevel() > 0.1f);
    }
  }
  TEST_CASE("user trance gate follows sixteen sequencer steps with a sustained note") {
    Engine engine;
    auto& p = engine.s->project;
    p.song[0][0] = 0;
    p.chains[0].rows[0].phrase = 0;
    phraseClear(&p.phrases[0]);
    const uint16_t pattern = 0xd634;
    for (int step = 0; step < 16; ++step) {
      p.ayWavetables[0][step] = pattern & (0x8000u >> step) ? 15 : 0;
    }
    p.phrases[0].rows[0].note = 45;
    p.phrases[0].rows[0].instrument = 0;
    p.phrases[0].rows[0].volume = 100;
    auto& gate = p.trackInserts[0][0];
    insertSelect(&gate, insertTranceGate);
    insertEdit(&gate, 0, 64);
    insertEdit(&gate, 1, 9);
    insertEdit(&gate, 3, 255);
    insertEdit(&gate, 6, 0);
    auto& mod = p.instruments[0].modulation[0];
    mod = {};
    mod.type = ModulationType::Sequence;
    mod.destination = 3;
    mod.amount = 127;
    mod.p1 = static_cast<uint8_t>(SequenceSource::tranceGate);
    sequenceGateDefaults(&mod);
    sequenceGateSetPattern(&mod, 64);
    chipnomadInitChips(engine.s, 48000, nullptr);
    chipnomadQueuePlaybackStartSong(engine.s, 0, 0, 1);
    float out[480];
    for (int step = 0; step < 16; ++step) {
      float level = 0;
      for (int block = 0; block < 24; ++block) {
        REQUIRE(chipnomadRender(engine.s, out, 240) == 240);
        if (block >= 20) for (float sample : out) level += fabsf(sample);
      }
      CAPTURE(step);
      CAPTURE(engine.s->playbackState.tracks[0].phraseRow);
      bool open = (pattern & (0x8000u >> step)) != 0;
      CHECK(engine.s->playbackState.tracks[0].phraseRow == step);
      CHECK(engine.s->playbackState.tracks[0].note.modulation[0].outValue == (open ? 16192 : 0));
      if (open) CHECK(level > 0.1f);
      else CHECK(level < 0.001f);
    }
  }
  TEST_CASE("user and preset gates have identical rates and retriggers") {
    uint8_t waves[8][32]{};
    for (int i = 0; i < 16; ++i) waves[0][i] = i % 4 == 0 ? 15 : 0;
    for (int rate : {6, 9, 12}) {
      InsertConfig preset[2]{}, user[2]{};
      insertSelect(&preset[0], insertTranceGate);
      preset[0].values[0] = 1;
      preset[0].values[1] = rate;
      preset[0].values[3] = 255;
      preset[0].values[6] = 0;
      user[0] = preset[0];
      user[0].values[0] = 64;
      InsertAutomation a{}, b{};
      InsertChain reference(48000), custom(48000);
      reference.setTempo(2400); custom.setTempo(2400);
      reference.sync(preset, &a); custom.sync(user, &b);
      uint8_t pv[2][8], uv[2][8]; values(preset, pv); values(user, uv);
      for (int pass = 0; pass < 3; ++pass) {
        std::vector<float> x(1024 * 2, .25f), y = x;
        reference.process(x.data(), 1024, pv);
        custom.process(y.data(), 1024, uv, nullptr, waves);
        for (size_t i = 0; i < x.size(); ++i) CHECK(x[i] == doctest::Approx(y[i]).epsilon(1e-6));
        if (pass == 1) { reference.trigger(); custom.trigger(); }
      }
    }
  }
  TEST_CASE("sequencer notes retrigger user gates like presets") {
    Engine engine;
    auto& p = engine.s->project;
    p.song[0][0] = 0;
    p.chains[0].rows[0].phrase = 0;
    phraseClear(&p.phrases[0]);
    for (int row = 0; row < 2; ++row) {
      p.phrases[0].rows[row].note = 45;
      p.phrases[0].rows[row].instrument = 0;
      p.phrases[0].rows[row].volume = 100;
    }
    std::fill_n(p.ayWavetables[0], 16, 0);
    p.ayWavetables[0][0] = 15;
    auto& gate = p.trackInserts[0][0];
    insertSelect(&gate, insertTranceGate);
    insertEdit(&gate, 0, 64);
    insertEdit(&gate, 1, 9);
    insertEdit(&gate, 3, 255);
    insertEdit(&gate, 6, 0);
    chipnomadInitChips(engine.s, 48000, nullptr);
    chipnomadQueuePlaybackStartSong(engine.s, 0, 0, 1);
    float out[480];
    for (int block = 0; block < 24; ++block)
      REQUIRE(chipnomadRender(engine.s, out, 240) == 240);
    float level = 0;
    for (int block = 0; block < 4; ++block) {
      REQUIRE(chipnomadRender(engine.s, out, 240) == 240);
      if (block == 3) for (float sample : out) level += fabsf(sample);
    }
    CHECK(engine.s->playbackState.tracks[0].phraseRow == 1);
    CHECK(level > 0.1f);
  }
  TEST_CASE("all DSP modules handle both slots, silence, stereo and variable blocks") {
    for (float rate : {32000.f, 44100.f, 48000.f, 96000.f})
      for (int m = 1; m < insertModuleCount; ++m)
        for (int slot = 0; slot < 2; ++slot) {
          CAPTURE(rate);
          CAPTURE(m);
          CAPTURE(slot);
          InsertConfig c[2]{};
          insertSelect(&c[slot], m);
          InsertAutomation a{};
          BeadsPool pool;
          InsertChain chain(rate);
          if (m == insertBeads) chain.attachBeads(slot, pool.prepare(slot, rate));
          REQUIRE(chain.ready());
          chain.sync(c, &a);
          uint8_t v[2][8];
          values(c, v);
          std::vector<float> input(8192 * 2, 0);
          input[0] = .8f;
          input[1] = -.6f;
          auto sine = signal(4096);
          std::copy(sine.begin(), sine.end(), input.begin() + 4096 * 2);
          int pos = 0;
          for (int block : {1, 3, 127, 511, 2048, 5502}) {
            chain.process(input.data() + 2 * pos, block, v);
            pos += block;
          }
          CHECK(pos == 8192);
          for (float x : input) {
            CHECK(std::isfinite(x));
            CHECK(fabsf(x) <= 32);
          }
          CHECK(std::any_of(input.begin(), input.end(), [](float x) { return fabsf(x) > .001f; }));
        }
  }
  TEST_CASE("new insert effects honor wet mix and expose decoded choice labels") {
        const int modules[] = {insertChorus,     insertFlanger, insertPhaser, insertRotary,
                               insertSaturation, insertBitcrusher, insertDestruction};
        for (int module : modules) {
          CAPTURE(module);
          InsertConfig c[2]{};
          insertSelect(&c[0], module);
          InsertAutomation automation{};
          InsertChain chain(48000);
          REQUIRE(chain.ready());
          int mixParameter = module == insertDestruction ? 6 : 3;
          insertEdit(&c[0], mixParameter, 0);
          chain.sync(c, &automation);
          uint8_t v[2][8];
          values(c, v);
          auto dry = signal(4096);
          auto out = dry;
          chain.process(out.data(), 4096, v);
          CHECK(out == dry);

          insertEdit(&c[0], mixParameter, 255);
          chain.sync(c, &automation);
          values(c, v);
          out = dry;
          chain.process(out.data(), 4096, v);
          CHECK(out != dry);
          for (float sample : out) CHECK(std::isfinite(sample));
        }
        char text[32];
        insertDescribe(text, sizeof(text), insertRotary, 0, 0);
        CHECK(std::string(text) == "0.01 Hz");
        insertDescribe(text, sizeof(text), insertRotary, 0, 1);
        CHECK(insertMap(insertRotary, 0, 1) > 0.01f);
        insertDescribe(text, sizeof(text), insertRotary, 0, 255);
        CHECK(std::string(text) == "25 Hz");
        insertDescribe(text, sizeof(text), insertBitcrusher, 0, 12);
        CHECK(std::string(text) == "16 bit");
        insertDescribe(text, sizeof(text), insertBitcrusher, 1, 31);
        CHECK(std::string(text) == "32x");
        insertDescribe(text, sizeof(text), insertDestruction, 1, 255);
        CHECK(std::string(text) == "128x");
  }
  TEST_CASE("Destruction chains four stages with a normal and experimental range") {
    CHECK(insertDescriptor(insertDestruction).count == 8);
    for (int parameter : {0, 2, 3, 4}) {
      CHECK(insertMap(insertDestruction, parameter, 0) == doctest::Approx(0));
      CHECK(insertMap(insertDestruction, parameter, 127) == doctest::Approx(1));
      CHECK(insertMap(insertDestruction, parameter, 128) > 1);
      CHECK(insertMap(insertDestruction, parameter, 255) == doctest::Approx(2));
    }
    CHECK(insertMap(insertDestruction, 1, 0) == doctest::Approx(1));
    CHECK(insertMap(insertDestruction, 1, 127) == doctest::Approx(16));
    CHECK(insertMap(insertDestruction, 1, 255) == doctest::Approx(128));
    CHECK(insertMap(insertDestruction, 7, 0) == doctest::Approx(0));
    CHECK(insertMap(insertDestruction, 7, 127) == doctest::Approx(12));
    CHECK(insertMap(insertDestruction, 7, 255) == doctest::Approx(36));

    const int neutral[8] = {0, 0, 0, 0, 0, 255, 255, 0};
    auto render = [&](int parameter, int value) {
      InsertConfig c[2]{};
      insertSelect(&c[0], insertDestruction);
      for (int p = 0; p < 8; ++p) insertEdit(&c[0], p, neutral[p]);
      if (parameter >= 0) insertEdit(&c[0], parameter, value);
      InsertAutomation automation{};
      InsertChain chain(48000);
      REQUIRE(chain.ready());
      chain.sync(c, &automation);
      uint8_t effective[2][8];
      values(c, effective);
      auto audio = signal(48000);
      chain.process(audio.data(), 48000, effective);
      return audio;
    };
    auto dry = signal(48000);
    CHECK(render(-1, 0) == dry);
    auto rms = [](const std::vector<float>& audio) {
      double power = 0;
      for (size_t i = audio.size() / 2; i < audio.size(); ++i)
        power += audio[i] * audio[i];
      return sqrt(power / (audio.size() / 2));
    };
    const double dryRms = rms(dry);
    for (int stage = 0; stage < 5; ++stage) {
      for (int value : {127, 255}) {
        CAPTURE(stage); CAPTURE(value);
        auto wet = render(stage, value);
        CHECK(wet != dry);
        CHECK(rms(wet) > dryRms * 0.70);
        CHECK(rms(wet) < dryRms * 1.42);
        for (float sample : wet) CHECK(std::isfinite(sample));
      }
    }
    auto extreme = render(7, 255);
    CHECK(rms(extreme) > dryRms * 0.70);
    CHECK(rms(extreme) < dryRms * 1.42);
  }
  TEST_CASE("Destruction auto level settles after a jump into the experimental range") {
    InsertConfig config[2]{};
    insertSelect(&config[0], insertDestruction);
    const int neutral[8] = {0, 0, 0, 0, 0, 255, 255, 0};
    for (int parameter = 0; parameter < 8; ++parameter)
      insertEdit(&config[0], parameter, neutral[parameter]);
    InsertAutomation automation{};
    InsertChain chain(48000);
    REQUIRE(chain.ready());
    chain.sync(config, &automation);
    uint8_t effective[2][8];
    values(config, effective);
    auto dry = signal(48000), before = dry, after = dry;
    chain.process(before.data(), 48000, effective);
    CHECK(before == dry);
    for (int parameter : {0, 1, 2, 3, 4, 7}) insertEdit(&config[0], parameter, 255);
    chain.sync(config, &automation);
    values(config, effective);
    chain.process(after.data(), 48000, effective);
    auto rms = [](const std::vector<float>& audio, size_t first, size_t count) {
      double power = 0;
      for (size_t i = first; i < first + count; ++i) power += audio[i] * audio[i];
      return sqrt(power / count);
    };
    CHECK(rms(after, 0, 960) < rms(dry, 0, 960) * 2.0);
    CHECK(rms(after, 48000, 48000) > rms(dry, 48000, 48000) * 0.70);
    CHECK(rms(after, 48000, 48000) < rms(dry, 48000, 48000) * 1.42);
    for (float sample : after) CHECK(std::isfinite(sample));
    std::vector<float> silence(9600 * 2, 0);
    chain.process(silence.data(), 9600, effective);
    for (size_t i = silence.size() / 2; i < silence.size(); ++i)
      CHECK(fabsf(silence[i]) < .001f);
  }
  TEST_CASE("Destruction auto level crosses its silence threshold without a gain step") {
    for (int rate : {22050, 44100, 48000, 96000}) {
      CAPTURE(rate);
      InsertConfig config[2]{};
      insertSelect(&config[0], insertDestruction);
      const int parameters[8] = {0, 0, 40, 84, 48, 255, 255, 0};
      for (int p = 0; p < 8; ++p) insertEdit(&config[0], p, parameters[p]);
      InsertAutomation automation{};
      InsertChain chain(rate);
      REQUIRE(chain.ready());
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> audio(rate * 2, 0);
      const int ramp = rate / 50;
      float previous = 0, maxStep = 0;
      for (int event = 0; event < 3; ++event) {
        std::fill(audio.begin(), audio.end(), 0);
        for (int n = 0; n < ramp * 2; ++n) {
          const float level = -0.02f * (n < ramp ? n : ramp * 2 - n) / ramp;
          audio[n * 2] = audio[n * 2 + 1] = level;
        }
        chain.process(audio.data(), rate, effective);
        for (int n = 0; n < rate; ++n) {
          REQUIRE(std::isfinite(audio[n * 2]));
          maxStep = std::max(maxStep, std::fabs(audio[n * 2] - previous));
          previous = audio[n * 2];
        }
      }
      CAPTURE(maxStep);
      CHECK(maxStep < 0.03f * 48000 / rate);
    }
  }
  TEST_CASE("chorus and phaser extend from subtle to extreme modulation") {
    for (int module : {insertChorus, insertPhaser}) {
      InsertConfig c[2]{};
      insertSelect(&c[0], module);
      InsertAutomation automation{};
      InsertChain chain(48000);
      REQUIRE(chain.ready());
      uint8_t v[2][8];
      values(c, v);
      auto dry = signal(12000), subtle = dry;
      chain.sync(c, &automation);
      chain.process(subtle.data(), 12000, v);
      float subtleDifference = 0;
      for (size_t i = 4096; i < dry.size(); ++i) subtleDifference += fabsf(subtle[i] - dry[i]);

      for (int parameter = 0; parameter < insertDescriptor(module).count; ++parameter)
        insertEdit(&c[0], parameter, 255);
      InsertChain extremeChain(48000);
      REQUIRE(extremeChain.ready());
      extremeChain.sync(c, &automation);
      values(c, v);
      auto extreme = dry;
      extremeChain.process(extreme.data(), 12000, v);
      float extremeDifference = 0;
      for (size_t i = 4096; i < dry.size(); ++i) extremeDifference += fabsf(extreme[i] - dry[i]);
      CHECK(subtleDifference > 1);
      CHECK(extremeDifference > subtleDifference * 2);
    }
  }
  TEST_CASE("OFF and fully bypassed slots are exactly transparent") {
    InsertConfig c[2]{};
    InsertAutomation a{};
    InsertChain chain(48000);
    chain.sync(c, &a);
    uint8_t v[2][8]{};
    auto dry = signal(1024), out = dry;
    chain.process(out.data(), 1024, v);
    CHECK(out == dry);
    CHECK_FALSE(chain.active());
    for (int m = 1; m < insertModuleCount; ++m) {
      insertSelect(&c[0], m);
      c[0].bypass = 1;
      chain.sync(c, &a);
      values(c, v);
      out = dry;
      chain.process(out.data(), 1024, v);
      CHECK(out == dry);
    }
  }
  TEST_CASE("finisher limits linked stereo peaks and recovers after overload") {
    for (int rate : {32000, 44100, 48000}) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertFinisher);
      insertEdit(&config[0], 5, 120);
      insertEdit(&config[0], 3, 128);
      InsertAutomation automation{};
      InsertChain chain((float)rate);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> warm(rate / 100 * 2, 0);
      chain.process(warm.data(), rate / 100, effective);
      const float ceiling = powf(10.0f, insertMap(insertFinisher, 3, 128) / 20.0f);
      std::vector<float> audio(rate * 2, 0);
      audio[0] = 4;
      audio[1] = 2;
      for (int i = 1; i < rate; ++i) {
        audio[2 * i] = 0.01f;
        audio[2 * i + 1] = 0.005f;
      }
      chain.process(audio.data(), rate, effective);
      CHECK(audio[0] == doctest::Approx(ceiling).epsilon(0.00001));
      for (float sample : audio) {
        CHECK(std::isfinite(sample));
        CHECK(fabsf(sample) <= ceiling + 0.000001f);
      }
      CHECK(audio[2 * (rate - 1)] > audio[2] * 1.5f);
      CHECK(audio[2 * (rate - 1) + 1] == doctest::Approx(audio[2 * (rate - 1)] * .5f).epsilon(.001));
    }
  }
  TEST_CASE("finisher low cut reduces sub bass") {
    auto energy = [](int cutoff) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertFinisher);
      insertEdit(&config[0], 0, cutoff);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> audio(48000 * 2);
      for (int i = 0; i < 48000; ++i)
        audio[2 * i] = audio[2 * i + 1] = .1f * sinf(6.28318530718f * 20 * i / 48000);
      chain.process(audio.data(), 48000, effective);
      float result = 0;
      for (int i = 24000; i < 48000; ++i) result += audio[2 * i] * audio[2 * i];
      return result;
    };
    CHECK(energy(255) < energy(0) * .02f);
  }
  TEST_CASE("finisher fatness compresses and adds color without needing input gain") {
    auto render = [](int fatness, int color) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertFinisher);
      insertEdit(&config[0], 1, fatness);
      insertEdit(&config[0], 2, color);
      insertEdit(&config[0], 3, 255);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> audio(48000 * 2);
      for (int i = 0; i < 48000; ++i)
        audio[2 * i] = audio[2 * i + 1] = .5f * sinf(6.28318530718f * 1000 * i / 48000);
      chain.process(audio.data(), 48000, effective);
      return audio;
    };
    auto harmonic = [](const std::vector<float>& audio, int frequency) {
      double real = 0, imaginary = 0;
      for (int i = 24000; i < 48000; ++i) {
        const double phase = 6.28318530718 * frequency * i / 48000;
        real += audio[2 * i] * cos(phase);
        imaginary += audio[2 * i] * sin(phase);
      }
      return std::sqrt(real * real + imaginary * imaginary) / 12000;
    };
    const auto dry = render(0, 0);
    const auto fat = render(255, 0);
    const auto mild = render(64, 0);
    const auto colored = render(64, 255);
    CHECK(harmonic(dry, 1000) == doctest::Approx(.5).epsilon(.001));
    CHECK(harmonic(fat, 1000) > .3);
    CHECK(harmonic(fat, 1000) < 1.3);
    CHECK(harmonic(fat, 3000) > harmonic(dry, 3000) + .005);
    CHECK(harmonic(colored, 3000) > harmonic(mild, 3000) * 1.15);
    CHECK(render(0, 255) == dry);

    InsertConfig config[2]{};
    insertSelect(&config[0], insertFinisher);
    insertEdit(&config[0], 1, 80);
    insertEdit(&config[0], 3, 255);
    InsertAutomation automation{};
    InsertChain chain(48000);
    chain.sync(config, &automation);
    uint8_t effective[2][8];
    values(config, effective);
    std::vector<float> audio(48000 * 2);
    for (int i = 0; i < 48000; ++i) {
      audio[2 * i] = .02f;
      audio[2 * i + 1] = i < 24000 ? .02f : .9f;
    }
    chain.process(audio.data(), 48000, effective);
    CHECK(audio[2 * 47999] < audio[2 * 23999] * .85f);
  }
  TEST_CASE("finisher input gain pushes the clipper and limiter") {
    auto render = [](int gain) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertFinisher);
      insertEdit(&config[0], 3, 128);
      insertEdit(&config[0], 5, gain);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> audio(4096 * 2, .02f);
      audio[2048 * 2] = audio[2048 * 2 + 1] = .9f;
      chain.process(audio.data(), 4096, effective);
      return audio;
    };
    const auto dry = render(0);
    const auto driven = render(255);
    CHECK(dry[1000] == doctest::Approx(.02f));
    CHECK(driven[1000] > dry[1000] * 5);
    CHECK(driven[4096] <= powf(10.0f, insertMap(insertFinisher, 3, 128) / 20.0f) + .000001f);
    CHECK(driven[4098] < driven[4094]);
  }
  TEST_CASE("finisher stays finite and block-independent during parameter changes") {
    for (int rate : {32000, 44100, 48000, 96000}) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertFinisher);
      InsertAutomation a{}, b{};
      InsertChain whole(rate), split(rate);
      whole.sync(config, &a);
      split.sync(config, &b);
      uint8_t effective[2][8];
      values(config, effective);
      auto audio = signal(8192), chunks = audio;
      whole.process(audio.data(), 4096, effective);
      split.process(chunks.data(), 4096, effective);
      for (int parameter : {1, 2, 5}) insertEdit(&config[0], parameter, 255);
      whole.sync(config, &a);
      split.sync(config, &b);
      values(config, effective);
      whole.process(audio.data() + 8192, 4096, effective);
      for (int offset = 4096; offset < 8192;) {
        const int frames = std::min(37, 8192 - offset);
        split.process(chunks.data() + 2 * offset, frames, effective);
        offset += frames;
      }
      const float ceiling = powf(10.0f, insertMap(insertFinisher, 3, config[0].values[3]) / 20.0f);
      for (size_t i = 0; i < audio.size(); ++i) {
        CHECK(std::isfinite(audio[i]));
        CHECK(std::abs(audio[i]) <= ceiling + .000001f);
        CHECK(chunks[i] == doctest::Approx(audio[i]).epsilon(1e-5));
      }
    }
  }
  TEST_CASE("finisher smooths live fatness color and gain edits") {
    InsertConfig config[2]{};
    insertSelect(&config[0], insertFinisher);
    InsertAutomation automation{};
    InsertChain chain(32000);
    chain.sync(config, &automation);
    uint8_t effective[2][8];
    values(config, effective);
    std::vector<float> audio(2048 * 2, .1f);
    chain.process(audio.data(), 1024, effective);
    for (int parameter : {1, 2, 5}) insertEdit(&config[0], parameter, 255);
    chain.sync(config, &automation);
    values(config, effective);
    chain.process(audio.data() + 2048, 1024, effective);
    CHECK(std::abs(audio[2048] - audio[2046]) < .025f);
  }
  TEST_CASE("transient shaper adjusts attack and release independently") {
    auto render = [](int attack, int release, int parameter = -1, int value = 0) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertTransient);
      insertEdit(&config[0], 0, attack);
      insertEdit(&config[0], 1, release);
      if (parameter >= 0) insertEdit(&config[0], parameter, value);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> audio(24000 * 2, 0);
      for (int i = 2400; i < 18000; ++i) {
        const float envelope = i < 9600 ? 1.0f : expf(-(i - 9600) / 2400.0f);
        audio[2 * i] = .2f * envelope;
        audio[2 * i + 1] = .1f * envelope;
      }
      chain.process(audio.data(), 24000, effective);
      return audio;
    };
    auto neutral = render(128, 128);
    auto attackUp = render(255, 128), attackDown = render(0, 128);
    auto releaseUp = render(128, 255), releaseDown = render(128, 0);
    const int onset = 2400 + 240, tail = 9600 + 2400;
    CHECK(neutral[2 * onset] == doctest::Approx(.2f));
    CHECK(attackUp[2 * onset] > neutral[2 * onset] * 1.2f);
    CHECK(attackDown[2 * onset] < neutral[2 * onset] * .8f);
    CHECK(releaseUp[2 * tail] > neutral[2 * tail] * 1.2f);
    CHECK(releaseDown[2 * tail] < neutral[2 * tail] * .8f);
    CHECK(attackUp[2 * onset + 1] == doctest::Approx(attackUp[2 * onset] * .5f));
    for (float sample : releaseUp) CHECK(std::isfinite(sample));
    for (int parameter : {3, 4, 5, 6}) {
      auto low = render(255, 255, parameter, 0);
      auto high = render(255, 255, parameter, 255);
      double difference = 0;
      for (size_t i = 0; i < low.size(); ++i) difference += fabsf(low[i] - high[i]);
      INFO("parameter ", parameter);
      CHECK(difference > 1.0);
    }
  }
  TEST_CASE("amp drive and cabinet alter sound and dry mix is transparent") {
    auto render = [](int drive, int cabinet, int mix) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertAmp);
      insertEdit(&config[0], 0, drive);
      insertEdit(&config[0], 2, cabinet);
      insertEdit(&config[0], 4, mix);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      auto audio = signal(4096);
      chain.process(audio.data(), 4096, effective);
      return audio;
    };
    const auto dry = signal(4096), noMix = render(255, 1, 0);
    const auto clean = render(0, 0, 255), driven = render(200, 0, 255);
    const auto cabinet = render(200, 1, 255);
    CHECK(noMix == dry);
    float driveDifference = 0, cabinetDifference = 0;
    for (size_t i = 2048; i < dry.size(); ++i) {
      driveDifference += fabsf(driven[i] - clean[i]);
      cabinetDifference += fabsf(cabinet[i] - driven[i]);
      CHECK(std::isfinite(cabinet[i]));
    }
    CHECK(driveDifference > 100);
    CHECK(cabinetDifference > 10);
    for (int cab = 2; cab <= 5; ++cab) {
      const auto variant = render(200, cab, 255);
      float difference = 0;
      for (size_t i = 2048; i < variant.size(); ++i) difference += fabsf(variant[i] - cabinet[i]);
      INFO("cabinet ", cab);
      CHECK(difference > 1);
    }
    for (int parameter : {5, 6, 7}) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertAmp);
      insertEdit(&config[0], parameter, 255);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      auto output = signal(4096);
      chain.process(output.data(), 4096, effective);
      auto reference = render(config[0].values[0], 1, 255);
      float difference = 0;
      for (size_t i = 2048; i < output.size(); ++i) difference += fabsf(output[i] - reference[i]);
      INFO("EQ parameter ", parameter);
      CHECK(difference > 1);
    }
  }
  TEST_CASE("amp cabinet voicings strongly change frequency balance") {
    auto energy = [](int cab, float frequency) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertAmp);
      insertEdit(&config[0], 0, 0);
      insertEdit(&config[0], 2, cab);
      InsertAutomation automation{};
      InsertChain chain(48000);
      chain.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> audio(48000 * 2);
      for (int i = 0; i < 48000; ++i)
        audio[i * 2] = audio[i * 2 + 1] = .05f * sinf(6.28318530718f * frequency * i / 48000);
      chain.process(audio.data(), 48000, effective);
      double sum = 0;
      for (int i = 24000; i < 48000; ++i) sum += audio[2 * i] * audio[2 * i];
      return sum;
    };
    const double bright = energy(2, 3000) / energy(2, 100);
    const double dark = energy(3, 3000) / energy(3, 100);
    const double bass = energy(4, 3000) / energy(4, 100);
    const double radio = energy(5, 3000) / energy(5, 100);
    CHECK(bright > dark * 8);
    CHECK(dark > bass * 2);
    CHECK(radio > dark * 8);
    CHECK(energy(1, 100) < energy(0, 100) * .5);
  }

  TEST_CASE("expanded amp and transient controls are stable across block sizes") {
    for (int module : {insertAmp, insertTransient}) {
      InsertConfig config[2]{};
      insertSelect(&config[0], module);
      for (int p = 0; p < insertDescriptor(module).count; ++p)
        insertEdit(&config[0], p, p == 2 && module == insertAmp ? 5 : 210);
      InsertAutomation a{}, b{};
      InsertChain whole(48000), split(48000);
      whole.sync(config, &a);
      split.sync(config, &b);
      uint8_t effective[2][8];
      values(config, effective);
      auto audio = signal(4096), chunks = audio;
      whole.process(audio.data(), 4096, effective);
      for (int offset = 0; offset < 4096;) {
        int frames = std::min(37, 4096 - offset);
        split.process(chunks.data() + offset * 2, frames, effective);
        offset += frames;
      }
      for (size_t i = 0; i < audio.size(); ++i) {
        CHECK(std::isfinite(audio[i]));
        CHECK(chunks[i] == doctest::Approx(audio[i]).epsilon(1e-5));
      }
    }
  }
  TEST_CASE("parametric EQ is neutral at zero gain, shapes bands and soft clips boosts") {
    InsertConfig c[2]{};
    insertSelect(&c[0], insertParametricEQ);
    CHECK(insertMap(insertParametricEQ, 1, 0) == doctest::Approx(60.f));
    CHECK(insertMap(insertParametricEQ, 1, 255) == doctest::Approx(500.f));
    CHECK(insertMap(insertParametricEQ, 3, 0) == doctest::Approx(250.f));
    CHECK(insertMap(insertParametricEQ, 5, 255) == doctest::Approx(14000.f));
    InsertAutomation a{};
    InsertChain chain(48000);
    chain.sync(c, &a);
    uint8_t v[2][8];
    values(c, v);
    auto dry = signal(4096), out = dry;
    chain.process(out.data(), 4096, v);
    CHECK(out == dry);

    auto shapedPeak = [](int gainParameter, int gain, float frequency) {
      InsertConfig config[2]{};
      insertSelect(&config[0], insertParametricEQ);
      insertEdit(&config[0], gainParameter, gain);
      InsertAutomation automation{};
      InsertChain eq(48000);
      eq.sync(config, &automation);
      uint8_t effective[2][8];
      values(config, effective);
      std::vector<float> signal(48000 * 2);
      for (int i = 0; i < 48000; ++i)
        signal[2 * i] = .001f * sinf(6.28318530718f * frequency * i / 48000.f);
      eq.process(signal.data(), 48000, effective);
      float peak = 0;
      for (int i = 24000; i < 48000; ++i) peak = std::max(peak, fabsf(signal[2 * i]));
      for (int i = 0; i < 48000; ++i) CHECK(signal[2 * i + 1] == 0);
      return peak;
    };
    for (const auto& band : {std::array<float, 2>{0, 60}, {2, 1000}, {4, 12000}}) {
      int gainParameter = (int)band[0];
      CHECK(shapedPeak(gainParameter, 255, band[1]) > .003f);
      CHECK(shapedPeak(gainParameter, 0, band[1]) < .0004f);
    }

    insertEdit(&c[0], 0, 255);
    insertEdit(&c[0], 2, 128);
    chain.sync(c, &a);
    values(c, v);
    std::vector<float> loud(4096 * 2, 4.f);
    chain.process(loud.data(), 4096, v);
    for (int i = 1024; i < 4096 * 2; ++i) {
      CHECK(std::isfinite(loud[i]));
      CHECK(fabsf(loud[i]) <= 1.5f);
    }
  }
  TEST_CASE("repeated effects are serial and each slot has independent state") {
    InsertConfig c[2]{};
    insertSelect(&c[0], insertDistortion);
    insertSelect(&c[1], insertDistortion);
    c[0].values[0] = 205;
    c[1].values[1] = 3;
    InsertAutomation a{};
    InsertChain pair(48000);
    pair.sync(c, &a);
    uint8_t v[2][8];
    values(c, v);
    auto actual = signal(4096), expected = actual;
    pair.process(actual.data(), 4096, v);
    for (int slot = 0; slot < 2; ++slot) {
      InsertConfig one[2]{};
      one[0] = c[slot];
      InsertAutomation x{};
      InsertChain chain(48000);
      chain.sync(one, &x);
      uint8_t q[2][8];
      values(one, q);
      chain.process(expected.data(), 4096, q);
    }
    CHECK(actual == expected);
    InsertChain independent(48000);
    InsertAutomation b{};
    independent.sync(c, &b);
    auto clean = signal(4096);
    independent.process(clean.data(), 4096, v);
    CHECK(clean == actual);
  }
  TEST_CASE(
      "edits clear only their own override; bypass keeps automation; module change clears slot") {
    InsertConfig c[2]{};
    insertSelect(&c[0], insertCompressor);
    insertSelect(&c[1], insertTape);
    InsertAutomation a{};
    InsertChain chain(48000);
    chain.sync(c, &a);
    a.valid[0] = 255;
    a.valid[1] = 63;
    insertEdit(&c[0], 1, c[0].values[1]);
    chain.sync(c, &a);
    CHECK(a.valid[0] == 253);
    CHECK(a.valid[1] == 63);
    c[0].bypass = 1;
    chain.sync(c, &a);
    CHECK(a.valid[0] == 253);
    insertSelect(&c[0], insertDoubler);
    chain.sync(c, &a);
    CHECK(a.valid[0] == 0);
    CHECK(a.valid[1] == 63);
  }
  TEST_CASE("Fxx Phrase and Table events accept zero and FF with last assignment winning") {
    auto p = std::make_unique<Project>();
    projectInit(p.get());
    insertSelect(&p->trackInserts[0][0], insertCompressor);
    auto s = std::make_unique<PlaybackState>();
    playbackInit(s.get(), p.get());
    FXCell fx = {fxF11, 255};
    initFX(s.get(), 0, &fx, nullptr, 0);
    CHECK(s->tracks[0].inserts.values[0][0] == 255);
    fx.value = 0;
    PlaybackTableState table{};
    initFX(s.get(), 0, &fx, &table, 3);
    CHECK(s->tracks[0].inserts.values[0][0] == 0);
    CHECK(s->tracks[0].inserts.valid[0] == 1);
    fx.command = fxF15;
    fx.value = 255;
    initFX(s.get(), 0, &fx, nullptr, 2);
    CHECK(s->tracks[0].inserts.values[0][4] == 7);
    fx.command = fxF21;
    initFX(s.get(), 0, &fx, nullptr, 0);
    CHECK(s->tracks[0].inserts.valid[1] == 0);
    p->trackInserts[0][0].bypass = 1;
    fx.command = fxF18;
    initFX(s.get(), 0, &fx, nullptr, 0);
    CHECK(s->tracks[0].inserts.values[0][7] == 255);
    playbackStop(s.get());
    CHECK(s->tracks[0].inserts.valid[0] == 0);
  }
  TEST_CASE("configuration roundtrips; old projects default OFF; malformed insert fields fail") {
    auto p = std::make_unique<Project>();
    projectInit(p.get());
    p->chipsCount = 1;
    p->tickRate = 50;
    calculateLinearPitchTable12TET(p.get());
    fillFXNames();
    for (int t = 0; t < 8; ++t)
      for (int slot = 0; slot < 2; ++slot) {
        auto& c = p->trackInserts[t][slot];
        insertSelect(&c, 1 + (t * 2 + slot) % (insertModuleCount - 1));
        c.bypass = t % 2;
        insertEdit(&c, 0, 255);
      }
    for (int slot = 0; slot < 2; ++slot) {
      auto& c = p->masterInserts[slot];
      insertSelect(&c, slot ? insertStereoWidth : insertCompressor);
      c.bypass = slot;
      insertEdit(&c, 0, 255);
    }
    const int spatialModules[] = {insertCloudsReverb, insertBeadsReverb, insertPingPongDelay,
                                  insertTapeEcho, insertDiffusingEchoverb};
    for (int i = 0; i < 5; ++i) {
      auto& c = p->trackInserts[i][0];
      insertSelect(&c, spatialModules[i]);
      insertEdit(&c, insertDuckSourceParameter(c.module), i + 1);
      insertEdit(&c, insertDescriptor(c.module).count - 2, 73 + i);
    }
    insertSelect(&p->masterInserts[1], insertTapeEcho);
    insertEdit(&p->masterInserts[1], insertDuckSourceParameter(insertTapeEcho), 8);
    insertSelect(&p->trackInserts[7][1], insertCompressor);
    insertEdit(&p->trackInserts[7][1], 5, 10);
    insertEdit(&p->masterInserts[0], 5, 3);
    const char* path = "build/tests/inserts.cct";
    REQUIRE(projectSave(p.get(), path) == 0);
    auto original = read(path);
    CHECK(original.find("edits") == std::string::npos);
    auto loaded = std::make_unique<Project>();
    projectInit(loaded.get());
    REQUIRE(projectLoad(loaded.get(), path) == 0);
    for (int t = 0; t < 8; ++t)
      for (int s = 0; s < 2; ++s) {
        auto& a = p->trackInserts[t][s];
        auto& b = loaded->trackInserts[t][s];
        CHECK(a.module == b.module);
        CHECK(a.bypass == b.bypass);
        CHECK(memcmp(a.values, b.values, 8) == 0);
        CHECK(b.selection == 0);
      }
    for (int slot = 0; slot < 2; ++slot) {
      auto& a = p->masterInserts[slot];
      auto& b = loaded->masterInserts[slot];
      CHECK(a.module == b.module);
      CHECK(a.bypass == b.bypass);
      CHECK(memcmp(a.values, b.values, 8) == 0);
    }
    for (int i = 0; i < 5; ++i) {
      const auto& c = loaded->trackInserts[i][0];
      CHECK(c.module == spatialModules[i]);
      CHECK(c.values[insertDuckSourceParameter(c.module)] == i + 1);
    }
    CHECK(loaded->masterInserts[1].module == insertTapeEcho);
    CHECK(loaded->masterInserts[1].values[insertDuckSourceParameter(insertTapeEcho)] == 8);
    for (int module : {insertFinisher, insertTransient, insertAmp,
                       insertDistortion, insertSaturation}) {
      insertSelect(&p->trackInserts[0][0], module);
      insertSelect(&p->masterInserts[0], module);
      insertEdit(&p->trackInserts[0][0], 0, 211);
      insertEdit(&p->masterInserts[0], 0, 77);
      if (module == insertFinisher) {
        insertEdit(&p->trackInserts[0][0], 5, 123);
        insertEdit(&p->masterInserts[0], 5, 234);
      }
      if (module == insertTransient || module == insertAmp) {
        insertEdit(&p->trackInserts[0][0], module == insertAmp ? 5 : 3, 0);
        insertEdit(&p->masterInserts[0], module == insertAmp ? 7 : 6, 255);
      }
      REQUIRE(projectSave(p.get(), path) == 0);
      REQUIRE(projectLoad(loaded.get(), path) == 0);
      CHECK(loaded->trackInserts[0][0].module == module);
      CHECK(loaded->trackInserts[0][0].values[0] == 211);
      CHECK(loaded->masterInserts[0].module == module);
      CHECK(loaded->masterInserts[0].values[0] == 77);
      CHECK(memcmp(loaded->trackInserts[0][0].values, p->trackInserts[0][0].values, 8) == 0);
      CHECK(memcmp(loaded->masterInserts[0].values, p->masterInserts[0].values, 8) == 0);
      if (module == insertTransient || module == insertAmp) {
        for (int i = module == insertAmp ? 5 : 3; i < insertDescriptor(module).count; ++i) {
          p->trackInserts[0][0].values[i] = 0;
          p->masterInserts[0].values[i] = 0;
        }
        REQUIRE(projectSave(p.get(), path) == 0);
        auto legacy = read(path);
        auto trackHeader = legacy.find("- Track inserts: 2,8,2");
        auto masterHeader = legacy.find("- Master inserts: 2,2");
        REQUIRE(trackHeader != std::string::npos);
        REQUIRE(masterHeader != std::string::npos);
        legacy[trackHeader + strlen("- Track inserts: ")] = '1';
        legacy[masterHeader + strlen("- Master inserts: ")] = '1';
        write(path, legacy);
        REQUIRE(projectLoad(loaded.get(), path) == 0);
        for (int i = module == insertAmp ? 5 : 3; i < insertDescriptor(module).count; ++i) {
          CHECK(loaded->trackInserts[0][0].values[i] == insertDescriptor(module).parameters[i].initial);
          CHECK(loaded->masterInserts[0].values[i] == insertDescriptor(module).parameters[i].initial);
        }
      }
    }
    auto start = original.find("- Track inserts:");
    auto end = original.find("- Track volumes:");
    REQUIRE(start != std::string::npos);
    REQUIRE(end > start);
    auto old = original;
    old.erase(start, end - start);
    write(path, old);
    REQUIRE(projectLoad(loaded.get(), path) == 0);
    for (auto& t : loaded->trackInserts)
      for (auto& c : t) CHECK(c.module == 0);
    for (auto& c : loaded->masterInserts) CHECK(c.module == 0);
    for (auto bad :
         {std::string("- Track inserts: 1,9,2\n"),
          std::string("- Track inserts: 1,8,2\n- Insert: 0,0,255,0,0,0,0,0,0,0,0,0\n"),
          std::string("- Track inserts: 1,8,2\n- Insert: 0,0,1,0,256,0,0,0,0,0,0,0\n")}) {
      auto corrupt = original;
      corrupt.replace(start, end - start, bad);
      write(path, corrupt);
      CHECK(projectLoad(loaded.get(), path) != 0);
    }
    auto masterStart = original.find("- Master inserts:");
    REQUIRE(masterStart != std::string::npos);
    auto masterEnd = original.find("- Track volumes:");
    auto corrupt = original;
    corrupt.replace(masterStart, masterEnd - masterStart,
                    "- Master inserts: 1,2\n- Master insert: 0,255,0,0,0,0,0,0,0,0,0\n");
    write(path, corrupt);
    CHECK(projectLoad(loaded.get(), path) != 0);
    write(path, original.substr(0, start) + "- Track inserts: 1,8,2\n");
    CHECK(projectLoad(loaded.get(), path) != 0);
    projectFree(p.get());
    projectFree(loaded.get());
  }
  TEST_CASE("one combined track feeds serial inserts then the original send gains") {
    Engine dry, wet;
    insertSelect(&wet.s->project.trackInserts[0][0], insertDistortion);
    dry.start();
    wet.start();
    float a[512], b[512];
    REQUIRE(chipnomadRender(dry.s, a, 256) == 256);
    REQUIRE(chipnomadRender(wet.s, b, 256) == 256);
    InsertChain expected(48000);
    InsertAutomation automation{};
    auto* config = wet.s->project.trackInserts[0];
    expected.sync(config, &automation);
    uint8_t v[2][8];
    values(config, v);
    expected.process(a, 256, v);
    for (int i = 0; i < 512; ++i) {
      CHECK(b[i] == doctest::Approx(a[i]).epsilon(1e-6));
      CHECK(wet.s->reverbBuffer[i] == doctest::Approx(b[i] * .25f).epsilon(1e-6));
      CHECK(wet.s->delayBuffer[i] == doctest::Approx(b[i] * .5f).epsilon(1e-6));
    }
  }
  TEST_CASE("master sidechain keeps its source track dry after that track's inserts") {
    Engine dry, wet;
    for (auto* s : {dry.s, wet.s})
      insertSelect(&s->project.trackInserts[0][0], insertDistortion);
    auto& compressor = wet.s->project.masterInserts[0];
    insertSelect(&compressor, insertCompressor);
    compressor.values[0] = 0;
    compressor.values[1] = 0;
    compressor.values[4] = 7;
    compressor.values[5] = 3; // Track 1 supplies detection but stays outside master inserts.
    insertSelect(&wet.s->project.masterInserts[1], insertDistortion);
    dry.start();
    wet.start();
    for (int block = 0; block < 8; ++block) {
      float a[512], b[512];
      REQUIRE(chipnomadRender(dry.s, a, 256) == 256);
      REQUIRE(chipnomadRender(wet.s, b, 256) == 256);
      for (int i = 0; i < 512; ++i)
        CHECK(b[i] == doctest::Approx(a[i]).epsilon(1e-5));
    }
    CHECK(wet.s->masterSidechainExcludeMask == 1);
    compressor.bypass = 1;
    REQUIRE(chipnomadQueueProjectRefresh(wet.s));
    float b[512];
    for (int i = 0; i < 5; ++i) REQUIRE(chipnomadRender(wet.s, b, 256) == 256);
    CHECK(wet.s->masterSidechainExcludeMask == 0);
  }
  TEST_CASE("a sidechain source without inserts is captured before its target track") {
    Engine dry, duck;
    for (auto* s : {dry.s, duck.s}) {
      s->project.chipsCount = 2;
      s->project.tracksCount = 2;
    }
    auto& target = duck.s->project.trackInserts[1][0];
    insertSelect(&target, insertCompressor);
    target.values[5] = 3; // Track 1 drives Track 2.
    dry.start();
    duck.start();
    float a[512], b[512];
    REQUIRE(chipnomadRender(dry.s, a, 256) == 256);
    REQUIRE(chipnomadRender(duck.s, b, 256) == 256);
    bool heardSource = false;
    for (int i = 0; i < 256; ++i) {
      float expected = (duck.s->insertBuffer[i * 2] + duck.s->insertBuffer[i * 2 + 1]) * 0.5f;
      CHECK(duck.s->sidechainBuffer[i] == doctest::Approx(expected).epsilon(1e-6));
      heardSource |= std::abs(expected) > 1e-5f;
    }
    CHECK(heardSource);
    CHECK(duck.s->sidechainSourceMask == 1);
    for (int i = 0; i < 512; ++i)
      CHECK(b[i] == doctest::Approx(a[i]).epsilon(1e-5));

    uint8_t enabled[PROJECT_MAX_TRACKS]{};
    enabled[1] = 1;
    REQUIRE(chipnomadQueueTrackEnabled(duck.s, enabled));
    for (int block = 0; block < 4; ++block)
      REQUIRE(chipnomadRender(duck.s, b, 256) == 256);
    CHECK_FALSE(duck.s->playbackState.trackEnabled[0]);
    for (int i = 0; i < 256; ++i)
      CHECK(duck.s->sidechainBuffer[i] == 0);
  }
  TEST_CASE("spatial ducking captures another track without excluding it from the master") {
    for (bool master : {false, true}) {
      INFO("master ", master);
      Engine plain, duck;
      for (auto* s : {plain.s, duck.s}) {
        s->project.chipsCount = s->project.tracksCount = 2;
        InsertConfig& insert = master ? s->project.masterInserts[0] : s->project.trackInserts[1][0];
        insertSelect(&insert, insertPingPongDelay);
        insertEdit(&insert, 0, 1);
        insertEdit(&insert, 3, 255);
      }
      InsertConfig& detector = master ? duck.s->project.masterInserts[0] : duck.s->project.trackInserts[1][0];
      insertEdit(&detector, 4, 1);
      plain.start();
      duck.start();
      REQUIRE(chipnomadQueuePlaybackPreviewNote(plain.s, 1, 52, 0));
      REQUIRE(chipnomadQueuePlaybackPreviewNote(duck.s, 1, 52, 0));
      double plainEnergy = 0.0, duckEnergy = 0.0;
      for (int block = 0; block < 20; ++block) {
        float a[512], b[512];
        REQUIRE(chipnomadRender(plain.s, a, 256) == 256);
        REQUIRE(chipnomadRender(duck.s, b, 256) == 256);
        if (block < 5) continue;
        const float* original = master ? a : plain.s->insertBuffer + plain.s->mixBufferSize;
        const float* reduced = master ? b : duck.s->insertBuffer + duck.s->mixBufferSize;
        for (int i = 0; i < 512; ++i) {
          plainEnergy += original[i] * original[i];
          duckEnergy += reduced[i] * reduced[i];
        }
      }
      CHECK(duck.s->sidechainSourceMask == 1);
      CHECK(duck.s->masterSidechainExcludeMask == 0);
      CHECK(plainEnergy > 0.001);
      CHECK(duckEnergy < plainEnergy * 0.95);
    }
  }
  TEST_CASE("default Bogie kick ducks a long MME reverb on track and master") {
    for (bool master : {false, true}) {
      INFO("master ", master);
      Engine plain, duck;
      for (auto* s : {plain.s, duck.s}) {
        auto& p = s->project;
        p.chipsCount = p.tracksCount = 2;
        getInstrumentFunctions(InstrumentType::DrumSynth).init(&p.instruments[0]);
        getInstrumentFunctions(InstrumentType::MME).init(&p.instruments[1]);
        p.trackVolume[0] = p.trackVolume[1] = 100;
        p.song[0][1] = 1;
        p.chains[1].rows[0].phrase = 1;
        p.chains[1].rows[0].transpose = 0;
        phraseClear(&p.phrases[1]);
        auto& row = p.phrases[1].rows[0];
        row.note = 48;
        row.instrument = 1;
        row.volume = PHRASE_VOLUME_MAX;
        row.fx[0][0] = fxCRD;
        row.fx[0][1] = 0;
        auto& reverb = master ? p.masterInserts[0] : p.trackInserts[1][0];
        insertSelect(&reverb, insertCloudsReverb);
        insertEdit(&reverb, 0, 245);
        insertEdit(&reverb, 4, 255);
        chipnomadInitChips(s, 48000, nullptr);
        REQUIRE(chipnomadQueuePlaybackStartSong(s, 0, 0, 1));
      }
      insertEdit(&(master ? duck.s->project.masterInserts[0] : duck.s->project.trackInserts[1][0]), 5, 1);
      REQUIRE(chipnomadQueueProjectRefresh(duck.s));
      float a[512], b[512];
      for (int block = 0; block < 200; ++block) {
        REQUIRE(chipnomadRender(plain.s, a, 256) == 256);
        REQUIRE(chipnomadRender(duck.s, b, 256) == 256);
        if (block == 1) CHECK(duck.s->playbackState.tracks[1].chordVoiceCount == 3);
      }
      REQUIRE(chipnomadQueuePlaybackPreviewNote(plain.s, 0, 24, 0));
      REQUIRE(chipnomadQueuePlaybackPreviewNote(duck.s, 0, 24, 0));
      double plainEnergy = 0, duckEnergy = 0, legacyEnergy = 0;
      float detectorPeak = 0, legacyEnvelope = 0;
      const float attack = 1.0f - expf(-1.0f / (0.005f * 48000));
      const float release = 1.0f - expf(-1.0f / (0.100f * 48000));
      for (int block = 0; block < 20; ++block) {
        REQUIRE(chipnomadRender(plain.s, a, 256) == 256);
        REQUIRE(chipnomadRender(duck.s, b, 256) == 256);
        const float* original = master ? a : plain.s->insertBuffer + plain.s->mixBufferSize;
        const float* reduced = master ? b : duck.s->insertBuffer + duck.s->mixBufferSize;
        const float* detector = duck.s->sidechainBuffer +
          (size_t)PROJECT_MAX_TRACKS * (duck.s->mixBufferSize / 2);
        for (int i = 0; i < 256; ++i) {
          detectorPeak = std::max(detectorPeak, detector[i]);
          legacyEnvelope += (detector[i] > legacyEnvelope ? attack : release) *
            (detector[i] - legacyEnvelope);
          const float legacyGain = 1.0f / (1.0f + 4.0f * legacyEnvelope);
          for (int ch = 0; ch < 2; ++ch) {
            plainEnergy += original[2 * i + ch] * original[2 * i + ch];
            duckEnergy += reduced[2 * i + ch] * reduced[2 * i + ch];
            legacyEnergy += original[2 * i + ch] * original[2 * i + ch] * legacyGain * legacyGain;
          }
        }
      }
      INFO("detector peak ", detectorPeak, ", wet energy ratio ", duckEnergy / plainEnergy);
      INFO("previous curve energy ratio ", legacyEnergy / plainEnergy);
      CHECK(detectorPeak > .001f);
      CHECK(plainEnergy > .000001);
      CHECK(duckEnergy < plainEnergy * .6);
      if (!master) CHECK(duckEnergy < legacyEnergy * .75);
      CHECK(duck.s->masterSidechainExcludeMask == 0);
    }
  }
  TEST_CASE("spatial ducking detects an antiphase stereo input track") {
    Engine plain, duck;
    for (auto* s : {plain.s, duck.s}) {
      s->project.tracksCount = 2;
      getInstrumentFunctions(InstrumentType::AudioIn).init(&s->project.instruments[1]);
      s->project.instruments[1].chip.audioIn.filterEnabled = 0;
      s->project.instruments[1].chip.audioIn.attack = 0;
      auto& insert = s->project.trackInserts[1][0];
      insertSelect(&insert, insertPingPongDelay);
      insertEdit(&insert, 0, 1);
      insertEdit(&insert, 3, 255);
      chipnomadInitChips(s, 48000, nullptr);
      REQUIRE(chipnomadQueuePlaybackPreviewNote(s, 0, 45, 1));
      REQUIRE(chipnomadQueuePlaybackPreviewNote(s, 1, 52, 0));
    }
    insertEdit(&duck.s->project.trackInserts[1][0], 4, 1);
    REQUIRE(chipnomadQueueProjectRefresh(duck.s));
    float input[512];
    for (int i = 0; i < 256; ++i) {
      input[i * 2] = 0.75f;
      input[i * 2 + 1] = -0.75f;
    }
    double plainEnergy = 0.0, duckEnergy = 0.0;
    float detectorPeak = 0.0f;
    for (int block = 0; block < 20; ++block) {
      float a[512], b[512];
      REQUIRE(chipnomadRender(plain.s, a, 256, input) == 256);
      REQUIRE(chipnomadRender(duck.s, b, 256, input) == 256);
      if (block < 5) continue;
      const float* original = plain.s->insertBuffer + plain.s->mixBufferSize;
      const float* reduced = duck.s->insertBuffer + duck.s->mixBufferSize;
      const float* detector = duck.s->sidechainBuffer +
        (size_t)PROJECT_MAX_TRACKS * (duck.s->mixBufferSize / 2);
      for (int i = 0; i < 256; ++i) {
        detectorPeak = std::max(detectorPeak, detector[i]);
        for (int channel = 0; channel < 2; ++channel) {
          plainEnergy += original[i * 2 + channel] * original[i * 2 + channel];
          duckEnergy += reduced[i * 2 + channel] * reduced[i * 2 + channel];
        }
      }
    }
    CHECK(detectorPeak > 0.01f);
    CHECK(plainEnergy > 0.001);
    CHECK(duckEnergy < plainEnergy * 0.95);
  }
  TEST_CASE("master inserts process the completed mix") {
    Engine dry, wet;
    insertSelect(&wet.s->project.masterInserts[0], insertDistortion);
    dry.start();
    wet.start();
    float a[512], b[512];
    REQUIRE(chipnomadRender(dry.s, a, 256) == 256);
    REQUIRE(chipnomadRender(wet.s, b, 256) == 256);
    InsertChain expected(48000);
    InsertAutomation automation{};
    expected.sync(wet.s->project.masterInserts, &automation);
    uint8_t v[2][8];
    values(wet.s->project.masterInserts, v);
    expected.process(a, 256, v);
    for (int i = 0; i < 512; ++i) CHECK(b[i] == doctest::Approx(a[i]).epsilon(1e-6));
  }
  TEST_CASE("insert MOD recomputes from bases and does not drift or change saved configuration") {
    Engine e;
    auto& p = e.s->project;
    insertSelect(&p.trackInserts[0][0], insertDistortion);
    auto& mod = p.instruments[0].modulation[0];
    mod = {};
    mod.type = ModulationType::StickLinear;
    mod.destination = getInstrumentFunctions(InstrumentType::Braids).modDestinationsCount + 1 +
                      genericModFirstInsert;
    mod.amount = 32;
    mod.p1 = 0;
    chipnomadSetLiveStickEnabled(1);
    chipnomadSetLiveStickAxes(1, 0, 0, 0);
    e.start();
    float out[1920];
    REQUIRE(chipnomadRender(e.s, out, 960) == 960);
    int v = e.s->insertValues[0][0][0];
    CHECK(v > 128);
    for (int i = 0; i < 10; ++i) {
      chipnomadRender(e.s, out, 960);
      CHECK(e.s->insertValues[0][0][0] == v);
    }
    CHECK(p.trackInserts[0][0].values[0] == 128);
    chipnomadSetLiveStickEnabled(0);
    chipnomadSetLiveStickAxes(0, 0, 0, 0);
  }
  TEST_CASE("trance gate pattern modulation keeps its original depth") {
    Engine e;
    auto& p = e.s->project;
    insertSelect(&p.trackInserts[0][0], insertTranceGate);
    auto& mod = p.instruments[0].modulation[0];
    mod = {};
    mod.type = ModulationType::StickLinear;
    mod.destination = getInstrumentFunctions(InstrumentType::Braids).modDestinationsCount + 1 +
                      genericModFirstInsert;
    mod.amount = 127;
    chipnomadSetLiveStickEnabled(1);
    chipnomadSetLiveStickAxes(1, 0, 0, 0);
    e.start();
    float out[1920];
    REQUIRE(chipnomadRender(e.s, out, 960) == 960);
    CHECK(e.s->insertValues[0][0][0] == 63);
    chipnomadSetLiveStickEnabled(0);
    chipnomadSetLiveStickAxes(0, 0, 0, 0);
  }
  TEST_CASE("muted tracks cannot leak insert output or sends") {
    Engine e;
    insertSelect(&e.s->project.trackInserts[0][0], insertDoubler);
    e.start();
    float out[1920];
    chipnomadRender(e.s, out, 960);
    const float last[2] = {out[1918], out[1919]};
    uint8_t enabled[8]{};
    chipnomadQueueTrackEnabled(e.s, enabled);
    chipnomadRender(e.s, out, 960);
    const int fadeFrames = e.s->sampleRate * 3 / 1000;
    for (int i = 0; i < 1920; ++i) {
      // Only the shared output correction survives mute; inserts and sends
      // cannot feed new audio into it or leak beyond its three milliseconds.
      const float weight = i / 2 < fadeFrames ? float(fadeFrames - 1 - i / 2) / (fadeFrames - 1) : 0;
      CHECK(out[i] == doctest::Approx(last[i % 2] * weight));
      CHECK(e.s->reverbBuffer[i] == 0);
      CHECK(e.s->delayBuffer[i] == 0);
    }
  }
  TEST_CASE(
      "insert page fits, skips inactive cells, clamps cursor and selects tracks without changing "
      "instruments") {
    auto* previous = chipnomadState;
    chipnomadState = chipnomadCreate();
    screensInitAll();
    chipnomadState->project.tracksCount = 8;
    *pSongTrack = 3;
    cInstrument = 17;
    screenInsertFX.setup(-1);
    screenInsertFX.fullRedraw();
    REQUIRE(mockScreenData);
    auto* d = mockScreenData;
    for (int module = 0; module < insertModuleCount; ++module) {
      insertSelect(&chipnomadState->project.trackInserts[3][0], module);
      screenInsertFX.fullRedraw();
      d->drawStatic();
      for (int row = 0; row < 10; ++row)
        for (int col = 0; col < 2; ++col) {
          d->drawField(col, row, CellState::normal);
          if (d->isCellValid(col, row)) {
            d->drawCursor(col, row);
            CHECK(mockCursorX >= 0);
            CHECK(mockCursorX + mockCursorWidth <= 34);
            CHECK(mockCursorY < 19);
          }
        }
    }
    d->cursorCol = 1;
    d->cursorRow = 4;
    insertSelect(&chipnomadState->project.trackInserts[3][0], insertDoubler);
    screenInsertFX.fullRedraw();
    CHECK(d->cursorRow == 0);
    CHECK(d->cursorCol == 0);
    screenInsertFX.onInput(1, keyOpt | keyRight, 0);
    CHECK(*pSongTrack == 4);
    CHECK(cInstrument == 17);
    *pSongTrack = 7;
    screenInsertFX.onInput(1, keyOpt | keyRight, 0);
    CHECK(*pSongTrack == 7);
    screenInsertFX.onInput(1, keyShift | keyDown, 0);
    CHECK(currentScreen == &screenModulation);
    chipnomadDestroy(chipnomadState);
    chipnomadState = previous;
  }
}

TEST_CASE("insert automation survives instruments and full phrase loops until stop") {
  Engine e;
  auto& p = e.s->project;
  insertSelect(&p.trackInserts[0][0], insertDistortion);
  getInstrumentFunctions(InstrumentType::Plaits).init(&p.instruments[1]);
  p.song[0][0] = 0;
  p.chains[0].rows[0].phrase = 0;
  for (auto& x : p.grooves[0].speed) x = 1;
  auto& a = p.phrases[0].rows[0];
  a.note = 45;
  a.instrument = 0;
  a.fx[2][0] = fxF11;
  a.fx[2][1] = 255;
  auto& b = p.phrases[0].rows[1];
  b.note = 48;
  b.instrument = 1;
  chipnomadInitChips(e.s, 48000, nullptr);
  chipnomadQueuePlaybackStartSong(e.s, 0, 0, 1);
  float out[1920];
  for (int i = 0; i < 34; ++i) {
    REQUIRE(chipnomadRender(e.s, out, 960) == 960);
    CHECK(e.s->playbackState.tracks[0].inserts.values[0][0] == 255);
    CHECK((e.s->playbackState.tracks[0].inserts.valid[0] & 1) != 0);
  }
  CHECK(p.trackInserts[0][0].values[0] == 128);
  chipnomadQueuePlaybackStop(e.s);
  chipnomadRender(e.s, out, 960);
  CHECK(e.s->playbackState.tracks[0].inserts.valid[0] == 0);
}
TEST_CASE(
    "insert motion recording resolves current track metadata and keeps discrete indices valid") {
  Engine e;
  auto& p = e.s->project;
  insertSelect(&p.trackInserts[0][0], insertDistortion);
  auto& mod = p.instruments[0].modulation[0];
  mod = {};
  mod.type = ModulationType::StickLinear;
  mod.destination = getInstrumentFunctions(InstrumentType::Braids).modDestinationsCount + 1 +
                    genericModFirstInsert + 1;
  mod.amount = 127;
  mod.p1 = 0;
  p.song[0][0] = 0;
  p.chains[0].rows[0].phrase = 0;
  p.phrases[0].rows[0].note = 45;
  p.phrases[0].rows[0].instrument = 0;
  chipnomadSetLiveStickEnabled(1);
  chipnomadSetLiveStickAxes(1, 0, 0, 0);
  chipnomadSetMotionRecordMode(1, 0);
  chipnomadInitChips(e.s, 48000, nullptr);
  chipnomadQueuePlaybackStartSong(e.s, 0, 0, 1);
  float out[1920];
  chipnomadRender(e.s, out, 960);
  MotionRecordEvent event{};
  bool found = false;
  while (chipnomadConsumeMotionRecordEvent(&event)) {
    if (event.fx == fxF12) {
      found = true;
      CHECK(event.value == 4);
    }
  }
  CHECK(found);
  chipnomadSetMotionRecordMode(0, 0);
  chipnomadSetLiveStickEnabled(0);
  chipnomadSetLiveStickAxes(0, 0, 0, 0);
}

TEST_CASE("Insert effect robustness and block-size independence") {
  SUBCASE("insert effects recover from nonfinite input and rapid bypass/module changes") {
    InsertChain chain(48000);
    InsertConfig c[2]{};
    InsertAutomation a{};
    uint8_t v[2][8]{};
    for (int k = 0; k < 60; ++k) {
      insertSelect(&c[0], 1 + k % 5);
      c[0].bypass = k % 3 == 0;
      chain.sync(c, &a);
      values(c, v);
      auto audio = signal(1024);
      audio[17] = NAN;
      audio[18] = INFINITY;
      chain.process(audio.data(), 1024, v);
      if (!c[0].bypass)
        for (float x : audio) CHECK(std::isfinite(x));
    }
  }

  SUBCASE("insert delay and control smoothing are independent of callback block size") {
    for (int module = 1; module < insertModuleCount; ++module) {
      CAPTURE(module);
      InsertConfig c[2]{};
      insertSelect(&c[0], module);
      if (module == insertTape) {
        c[0].values[2] = 180;
        c[0].values[3] = 180;
        c[0].values[4] = 200;
      }
      InsertAutomation a{}, b{};
      BeadsPool pool;
      InsertChain whole(48000), singles(48000);
      if (module == insertBeads) {
        whole.attachBeads(0, pool.prepare(0, 48000));
        singles.attachBeads(0, pool.prepare(1, 48000));
      }
      whole.sync(c, &a);
      singles.sync(c, &b);
      uint8_t v[2][8];
      values(c, v);
      auto x = signal(4096), y = x;
      whole.process(x.data(), 4096, v);
      for (int i = 0; i < 4096; ++i) singles.process(y.data() + i * 2, 1, v);
      for (int i = 0; i < 8192; ++i) CHECK(x[i] == doctest::Approx(y[i]).epsilon(1e-6));
    }
  }
}


TEST_CASE("Insert chains across live, voice and track contexts") {
  SUBCASE("fresh live and preview starts clear inserts without disturbing other live tracks") {
    Engine e;
    e.s->project.tracksCount = 2;
    chipnomadInitChips(e.s, 48000, nullptr);
    auto& state = e.s->playbackState;
    state.p->song[0][0] = 0;
    state.p->chains[0].rows[0].phrase = 0;
    auto& track = state.tracks[0];
    track.inserts.valid[0] = 255;
    auto serial = track.insertReset;
    state.tracks[1].mode = PlaybackMode::live;
    state.tracks[1].inserts.valid[0] = 255;
    playbackStartLiveChain(&state, 0, 0);
    CHECK(track.inserts.valid[0] == 0);
    CHECK(track.insertReset == serial + 1);
    CHECK(state.tracks[1].inserts.valid[0] == 255);
    playbackStop(&state);
    track.inserts.valid[1] = 255;
    serial = track.insertReset;
    playbackPreviewNote(&state, 0, 45, 0);
    CHECK(track.inserts.valid[1] == 0);
    CHECK(track.insertReset == serial + 1);
  }

  SUBCASE("AY, chord and stereo voices each run one summed post-EQ serial insert chain") {
    for (auto type : {InstrumentType::AY1, InstrumentType::Plaits, InstrumentType::Sample}) {
      CAPTURE((int)type);
      Engine dry, wet;
      for (auto* state : {dry.s, wet.s}) {
        auto& p = state->project;
        getInstrumentFunctions(type).init(&p.instruments[0]);
        p.instruments[0].volume = 120;
        p.chipSetup.ay.clock = 1773400;
        if (type == InstrumentType::Sample) {
          auto& sample = p.instruments[0].chip.sample;
          sample.channels = 2;
          sample.frameCount = 1024;
          sample.sampleRate = 48000;
          sample.loopMode = 1;
          sample.data = (int16_t*)malloc(4096);
          for (int i = 0; i < 1024; ++i) {
            sample.data[i * 2] = (int16_t)(12000 * sin(i * .031));
            sample.data[i * 2 + 1] = (int16_t)(8000 * cos(i * .052));
          }
        }
        p.song[0][0] = 0;
        p.chains[0].rows[0].phrase = 0;
        auto& row = p.phrases[0].rows[0];
        row.note = 48;
        row.instrument = 0;
        if (type == InstrumentType::Plaits) {
          row.fx[0][0] = fxCRD;
          row.fx[0][1] = 0;
        }
      }
      insertSelect(&wet.s->project.trackInserts[0][0], insertDistortion);
      insertSelect(&wet.s->project.trackInserts[0][1], insertDoubler);
      for (auto* state : {dry.s, wet.s}) {
        chipnomadInitChips(state, 48000, nullptr);
        chipnomadQueuePlaybackStartSong(state, 0, 0, 1);
      }
      InsertChain expected(48000);
      InsertAutomation a{};
      auto* c = wet.s->project.trackInserts[0];
      expected.sync(c, &a);
      uint8_t v[2][8];
      values(c, v);
      double energy = 0;
      for (int n = 0; n < 32; ++n) {
        float x[512], y[512];
        REQUIRE(chipnomadRender(dry.s, x, 256) == 256);
        REQUIRE(chipnomadRender(wet.s, y, 256) == 256);
        expected.process(x, 256, v);
        for (int i = 0; i < 512; ++i) {
          CHECK(y[i] == doctest::Approx(x[i]).epsilon(1e-5));
          energy += static_cast<double>(y[i]) * y[i];
        }
      }
      CHECK(energy > 0);
    }
  }

  SUBCASE("one instrument on two tracks modulates independent slot bases with multiple sources") {
    Engine e;
    auto& p = e.s->project;
    p.tracksCount = 2;
    p.chipsCount = 2;
    for (int t = 0; t < 2; ++t) {
      insertSelect(&p.trackInserts[t][0], insertDistortion);
      p.trackInserts[t][0].values[0] = 40 + 80 * t;
      p.song[0][t] = t;
      p.chains[t].rows[0].phrase = t;
      p.phrases[t].rows[0].note = 48;
      p.phrases[t].rows[0].instrument = 0;
    }
    for (int i = 0; i < 2; ++i) {
      auto& m = p.instruments[0].modulation[i];
      m = {};
      m.type = ModulationType::StickLinear;
      m.destination = getInstrumentFunctions(InstrumentType::Braids).modDestinationsCount + 1 +
                      genericModFirstInsert;
      m.amount = 16;
      m.p1 = i;
    }
    chipnomadSetLiveStickEnabled(1);
    chipnomadSetLiveStickAxes(.5f, .25f, 0, 0);
    chipnomadInitChips(e.s, 48000, nullptr);
    chipnomadQueuePlaybackStartSong(e.s, 0, 0, 1);
    float out[1920];
    chipnomadRender(e.s, out, 960);
    int a = e.s->insertValues[0][0][0], b = e.s->insertValues[1][0][0];
    CHECK(a > 40);
    CHECK(b - a == 80);
    for (int n = 0; n < 10; ++n) {
      chipnomadRender(e.s, out, 960);
      CHECK(e.s->insertValues[0][0][0] == a);
      CHECK(e.s->insertValues[1][0][0] == b);
    }
    CHECK(p.trackInserts[0][0].values[0] == 40);
    CHECK(p.trackInserts[1][0].values[0] == 120);
    chipnomadSetLiveStickEnabled(0);
    chipnomadSetLiveStickAxes(0, 0, 0, 0);
  }
}

TEST_CASE("Track and master insert meters fill their reserved row") {
  auto* previous = chipnomadState;
  auto* previousScreen = currentScreen;
  const bool previousMaster = screenInsertFXIsMaster();
  chipnomadState = chipnomadCreate();
  screensInitAll();
  *pSongTrack = 0;
  for (bool master : {false, true}) {
    if (master) screenInsertFXOpenMaster();
    else screenInsertFXOpenTrack();
    screenInsertFX.setup(-1);
    screenInsertFX.fullRedraw();
    mockScreenData->drawStatic();
    gfxPrint(34, 1, "SIDE");
    mockBitmapDraws.clear();
    mockRecordBitmapDraws = true;
    screenInsertFX.draw();
    mockRecordBitmapDraws = false;
    CHECK(std::count_if(mockBitmapDraws.begin(), mockBitmapDraws.end(),
      [](const MockBitmapDraw& draw) {
        return draw.col == 0 && draw.row == 1 && draw.width == 34 && draw.height == 1;
      }) == 4);
    CHECK(std::string(&mockGfxCells[1][34], 4) == "SIDE");
    CHECK(std::string(&mockGfxCells[0][0], master ? 9 : 19) ==
          (master ? "MASTER FX" : "TRACK 1 - INSERT FX"));
  }
  chipnomadDestroy(chipnomadState);
  chipnomadState = previous;
  if (previousMaster) screenInsertFXOpenMaster();
  else screenInsertFXOpenTrack();
  currentScreen = previousScreen;
}

TEST_CASE("insert gate editor allows 32 steps only for AY patterns") {
  auto* previous = chipnomadState;
  auto* previousScreen = currentScreen;
  chipnomadState = chipnomadCreate();
  screensInitAll();
  *pSongTrack = 0;
  auto& project = chipnomadState->project;
  auto& gate = project.trackInserts[0][0];
  insertSelect(&gate, insertTranceGate);
  screenInsertFXOpenTrack();
  screenInsertFX.setup(-1);
  screenInsertFX.fullRedraw();
  auto* data = mockScreenData;
  REQUIRE(data);
  data->onEdit(0, 3, CellEditAction::increase);
  CHECK(gate.values[2] <= 15);
  insertEdit(&gate, 0, 64);
  insertEdit(&gate, 2, 15);
  for (int i = 0; i < 16; ++i) data->onEdit(0, 3, CellEditAction::increase);
  CHECK(gate.values[2] == 31);
  chipnomadDestroy(chipnomadState);
  chipnomadState = previous;
  currentScreen = previousScreen;
}

TEST_CASE("insert tips return after real key release and categorized chooser selects modules") {
  auto* previous = chipnomadState;
  auto* previousScreen = currentScreen;
  chipnomadState = chipnomadCreate();
  screensInitAll();
  *pSongTrack = 0;
  screenInsertFXOpenTrack();
  insertSelect(&chipnomadState->project.trackInserts[0][0], insertDistortion);
  screenInsertFX.setup(-1);
  screenInsertFX.fullRedraw();
  auto* d = mockScreenData;
  REQUIRE(d);
  d->cursorRow = 1; d->cursorCol = 0;
  d->drawCursor(0, 1);
  std::string hint = screenGetActiveMessage();
  CHECK(hint.find("F11 Input") == 0);
  MainLoopEventData release{};
  release.type = MainLoopEvent::keyUp;
  release.data.input = {InputDeviceType::logical, keyDown};
  appOnEvent(release);
  CHECK(std::string(screenGetActiveMessage()).empty());
  for (int frame = 0; frame < 120; ++frame) {
    screenInsertFX.draw();
    CHECK(std::string(screenGetActiveMessage()) == hint);
  }
  screenMessage(60, "Saved");
  screenInsertFX.draw();
  CHECK(std::string(screenGetActiveMessage()) == "Saved");
  d->cursorRow = 0;
  d->cursorCol = 0;
  auto& insert = chipnomadState->project.trackInserts[0][0];
  insertSelect(&insert, insertOff);
  const int popupOrder[] = {
      insertOff, insertTransient, insertParametricEQ, insertCompressor, insertOTT, insertFinisher,
      insertAmp, insertTape, insertSaturation, insertDistortion, insertDestruction, insertBitcrusher,
      insertChorus, insertPhaser, insertFlanger, insertTranceGate,
      insertRotary, insertDoubler, insertStereoWidth, insertCloudsReverb,
      insertBeadsReverb, insertPingPongDelay, insertTapeEcho, insertDiffusingEchoverb,
      insertBeads, insertFormant, insertClap,
  };
  for (int i = 1; i < (int)(sizeof(popupOrder) / sizeof(popupOrder[0])); ++i) {
    screenInsertFX.onInput(1, keyEdit | keyRight, 0);
    CHECK(insert.module == popupOrder[i]);
  }
  screenInsertFX.onInput(1, keyEdit | keyRight, 0);
  CHECK(insert.module == insertOff);
  screenInsertFX.onInput(1, keyEdit | keyLeft, 0);
  CHECK(insert.module == insertClap);
  insertSelect(&insert, insertDistortion);
  screenInsertFX.onInput(1, keyEdit, 1);
  screenInsertFX.onInput(0, 0, 1);
  REQUIRE(currentScreen == &screenSelectionPopup);
  CHECK(selectionPopupIsFullWidth());
  screenSelectionPopup.fullRedraw();
  CHECK(std::string(mockGfxCells[4], 40).find("Character") != std::string::npos);
  CHECK(std::string(mockGfxCells[2], 40).find("Amp") != std::string::npos);
  CHECK(std::string(mockGfxCells[7], 40).find("Bitcrusher") != std::string::npos);
  for (const auto& entry : {std::pair<int, const char*>{insertCloudsReverb, "Reverb"},
                             {insertDiffusingEchoverb, "Delay"}, {insertFinisher, "Mix"}}) {
    screenInsertFXOpenTrack();
    insertSelect(&insert, entry.first);
    screenInsertFX.setup(-1);
    mockScreenData->cursorRow = 0;
    mockScreenData->cursorCol = 0;
    screenInsertFX.onInput(1, keyEdit, 1);
    screenInsertFX.onInput(0, 0, 1);
    REQUIRE(currentScreen == &screenSelectionPopup);
    screenSelectionPopup.fullRedraw();
    bool found = false;
    for (int row = 2; row < 18; ++row)
      found |= std::string(mockGfxCells[row], 18).find(entry.second) != std::string::npos;
    CHECK(found);
    CHECK(std::string(mockGfxCells[2], 40).find(entry.first == insertCloudsReverb ?
      "Clouds Reverb" : entry.first == insertFinisher ? "Transient" : "Ping-Pong") != std::string::npos);
    if (entry.first == insertFinisher)
      CHECK(std::string(mockGfxCells[6], 40).find("Fatclipper") != std::string::npos);
  }
  // Legacy category choosers keep their two-panel layout.
  SelectionItem items[] = {{"Existing", 0, nullptr, 0, nullptr}};
  selectionPopupSetup("Existing", items, 1, 0, nullptr, nullptr);
  CHECK_FALSE(selectionPopupIsFullWidth());
  screenInsertFXOpenMaster();
  screenInsertFX.setup(-1);
  screenInsertFX.fullRedraw();
  mockScreenData->drawStatic();
  CHECK(std::string(mockGfxCells[0], 40).find("MASTER FX") != std::string::npos);
  MainLoopEventData branch{};
  branch.type = MainLoopEvent::keyDown;
  branch.data.input = {InputDeviceType::logical, keyShift | keyRight};
  appOnEvent(branch);
  CHECK(currentScreen == &screenInsertFX);
  screenInsertFX.onInput(1, keyShift | keyDown, 0);
  CHECK(currentScreen == &screenInsertFX);
  screenInsertFX.onInput(1, keyOpt, 0);
  CHECK(currentScreen == &screenMixer);
  screenMessage(0, "");
  chipnomadDestroy(chipnomadState); chipnomadState = previous; currentScreen = previousScreen;
}

TEST_CASE("transient screen groups controls without changing automation addresses") {
  auto* previous = chipnomadState;
  auto* previousScreen = currentScreen;
  chipnomadState = chipnomadCreate();
  screensInitAll();
  *pSongTrack = 0;
  for (bool master : {false, true}) for (int slot = 0; slot < 2; ++slot) {
    if (master) screenInsertFXOpenMaster();
    else screenInsertFXOpenTrack();
    auto& config = master ? chipnomadState->project.masterInserts[slot] :
                            chipnomadState->project.trackInserts[0][slot];
    insertSelect(&config, insertTransient);
    screenInsertFX.setup(-1);
    screenInsertFX.fullRedraw();
    auto* data = mockScreenData;
    const int order[2][4] = {{0, 3, 4, 2}, {1, 5, 6, 7}};
    for (int col = 0; col < 2; ++col) for (int line = 1; line <= 4; ++line) {
      int row = slot * 5 + line;
      int parameter = order[col][line - 1];
      if (parameter == 7) {
        CHECK_FALSE(data->isCellValid(col, row));
        continue;
      }
      REQUIRE(data->isCellValid(col, row));
      data->drawCursor(col, row);
      CHECK(std::string(screenGetActiveMessage()).find("F" + std::to_string(slot + 1) +
        std::to_string(parameter + 1) + " ") == 0);
      int old = config.values[parameter];
      data->onEdit(col, row, CellEditAction::decrease);
      CHECK(config.values[parameter] < old);
    }
  }
  screenMessage(0, "");
  chipnomadDestroy(chipnomadState);
  chipnomadState = previous;
  currentScreen = previousScreen;
}

TEST_CASE("Beads Shape Freeze has coarse byte edits in both track and master slots") {
  auto* previous = chipnomadState;
  auto* previousScreen = currentScreen;
  chipnomadState = chipnomadCreate();
  screensInitAll();
  *pSongTrack = 0;
  for (bool master : {false, true}) {
    if (master) screenInsertFXOpenMaster();
    else screenInsertFXOpenTrack();
    for (int slot = 0; slot < 2; ++slot) {
      auto& c = master ? chipnomadState->project.masterInserts[slot] :
                        chipnomadState->project.trackInserts[0][slot];
      insertSelect(&c, insertBeads);
      screenInsertFX.fullRedraw();
      auto* d = mockScreenData;
      REQUIRE(d);
      const int row = slot * 5 + 3;
      c.values[6] = 0x78;
      d->onEdit(1, row, CellEditAction::increaseBig);
      CHECK(c.values[6] == 0x88);
      d->onEdit(1, row, CellEditAction::decreaseBig);
      CHECK(c.values[6] == 0x78);
      d->onEdit(1, row, CellEditAction::increase);
      CHECK(c.values[6] == 0x79);
      d->onEdit(1, row, CellEditAction::decrease);
      CHECK(c.values[6] == 0x78);
      c.values[6] = 0xf8;
      d->onEdit(1, row, CellEditAction::increaseBig);
      CHECK(c.values[6] == 0xff);
      c.values[6] = 0x08;
      d->onEdit(1, row, CellEditAction::decreaseBig);
      CHECK(c.values[6] == 0x00);
      // The packed freeze bit must still bypass DSP parameter slew.
      CHECK(insertDescriptor(insertBeads).parameters[6].mapping == InsertMapping::discrete);
      insertSelect(&c, insertCompressor);
      c.values[4] = 0;
      REQUIRE(insertDescriptor(c.module).parameters[4].mapping == InsertMapping::discrete);
      d->onEdit(1, slot * 5 + 1, CellEditAction::increaseBig);
      CHECK(c.values[4] == 1);
      d->onEdit(1, slot * 5 + 1, CellEditAction::decreaseBig);
      CHECK(c.values[4] == 0);
    }
  }
  screenInsertFXOpenTrack();
  chipnomadDestroy(chipnomadState);
  chipnomadState = previous;
  currentScreen = previousScreen;
}
