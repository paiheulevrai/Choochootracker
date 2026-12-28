#include "doctest.h"
#include "project_instruments.h"
#include "project.h"
#include "project_io_common.h"
#include "chipnomad_lib.h"
#include "project_utils.h"
#include "synth/achchid_voice.h"
#include "synth/sid_voice.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

TEST_CASE("aChChid has native controls and dedicated FX") {
  Instrument instrument = {};
  getInstrumentFunctions(InstrumentType::AChChid).init(&instrument);
  CHECK(instrument.type == InstrumentType::AChChid);
  CHECK(instrument.chip.achchid.wave == AChChidWave::saw);
  CHECK(instrument.chip.achchid.decay == 1000);
  CHECK(instrument.chip.achchid.saturation == 0);
  CHECK(instrument.chip.achchid.sidShape == 4);
  CHECK(instrument.chip.achchid.sidPulseWidth == 2048);
  CHECK(instrumentVoicePostSettings(&instrument) == nullptr);
  CHECK(instrumentFXAvailable(InstrumentType::AChChid, fxASL));
  CHECK(instrumentFXAvailable(InstrumentType::AChChid, fxATY));
  CHECK(instrumentFXAvailable(InstrumentType::AChChid, fxADC));
  CHECK(instrumentFXAvailable(InstrumentType::AChChid, fxAAC));
  CHECK(instrumentFXAvailable(InstrumentType::AChChid, fxATM));
  CHECK(instrumentFXAvailable(InstrumentType::AChChid, fxACL));
  CHECK(instrumentFXAvailable(InstrumentType::AChChid, fxACF));
  CHECK(instrumentFXAvailable(InstrumentType::AChChid, fxARS));
  CHECK(instrumentFXAvailable(InstrumentType::AChChid, fxAEM));
  CHECK_FALSE(instrumentFXAvailable(InstrumentType::AChChid, fxBMD));
}

TEST_CASE("aChChid output is softly bounded before the mixer") {
  AChChidVoice voice;
  voice.init(48000.0f);
  voice.configure(1, 0, 0, 16384, 16384, 0, 4, 2048, 400, 100, 100, 2000, 100, 4.0f);
  voice.noteOn(48, true, false, 0);
  std::vector<float> output(4096);
  voice.render(output.data(), (int)output.size());
  for (float sample : output) {
    CHECK(std::isfinite(sample));
    CHECK(std::fabs(sample) <= 0.85001f);
  }
}

TEST_CASE("aChChid repeated configuration is bit-identical") {
  AChChidVoice cached, reference;
  cached.init(48000.0f);
  reference.init(48000.0f);
  cached.configure(1, 3, 7, 12345, 23456, 17, 4, 2048,
                   1234, 87, 65, 1700, 42, 0.7f);
  reference.configure(1, 3, 7, 12345, 23456, 17, 4, 2048,
                      1234, 87, 65, 1700, 42, 0.7f);
  cached.noteOn(48, true, false, 0);
  reference.noteOn(48, true, false, 0);
  float a[64], b[64];
  for (int block = 0; block < 16; ++block) {
    cached.configure(1, 3, 7, 12345, 23456, 17, 4, 2048,
                     1234, 87, 65, 1700, 42, 0.7f);
    cached.render(a, 64);
    reference.render(b, 64);
    for (int i = 0; i < 64; ++i) CHECK(a[i] == b[i]);
  }
}

TEST_CASE("aChChid applies cents detune to 303, Braids and SID oscillators") {
  for (uint8_t wave : {uint8_t(0), uint8_t(1), uint8_t(2), uint8_t(3)}) {
    AChChidVoice normal, detuned;
    normal.init(48000); detuned.init(48000);
    normal.configure(wave, 0, 0, 16384, 16384, 0, 2, 2048,
                     20000, 0, 0, 2000, 0, 1);
    detuned.configure(wave, -2400, 0, 16384, 16384, 0, 2, 2048,
                      20000, 0, 0, 2000, 0, 1);
    normal.noteOn(45, false, false, 0);
    detuned.noteOn(45, false, false, 0);
    std::vector<float> a(4096), b(4096);
    normal.render(a.data(), (int)a.size());
    detuned.render(b.data(), (int)b.size());
    float difference = 0;
    for (size_t i = 512; i < a.size(); ++i) difference += std::fabs(a[i] - b[i]);
    CHECK(difference > 1.0f);
  }
}

TEST_CASE("aChChid Braids Shaper visibly reshapes the oscillator") {
  AChChidVoice clean;
  AChChidVoice asym;
  clean.init(48000.0f);
  asym.init(48000.0f);
  clean.configure(2, 0, 0, 16384, 16384, 0, 4, 2048, 20000, 0, 0, 2000, 0, 1.0f);
  asym.configure(2, 0, 0, 16384, 16384, 255, 4, 2048, 20000, 0, 0, 2000, 0, 1.0f);
  clean.noteOn(48, false, false, 0);
  asym.noteOn(48, false, false, 0);
  std::vector<float> cleanOutput(4096), asymOutput(4096);
  clean.render(cleanOutput.data(), (int)cleanOutput.size());
  asym.render(asymOutput.data(), (int)asymOutput.size());

  float difference = 0.0f;
  for (size_t i = 1024; i < cleanOutput.size(); ++i)
    difference += std::fabs(cleanOutput[i] - asymOutput[i]);
  CHECK(difference / (cleanOutput.size() - 1024) > 0.05f);
}

TEST_CASE("aChChid Braids oscillator keeps Open303's octave at native rates") {
  for (float rate : {32000.0f, 44100.0f, 48000.0f}) {
    AChChidVoice voice;
    voice.init(rate);
    voice.configure(2, 0, 0, 0, 0, 0, 4, 2048, 20000, 0, 0, 2000, 0, 1.0f);
    voice.noteOn(45, false, false, 0); // A3 = MIDI 57 = 220 Hz.
    std::vector<float> output((size_t)rate);
    voice.render(output.data(), (int)output.size());

    int crossings = 0;
    for (size_t i = (size_t)(rate / 10.0f) + 1; i < output.size(); ++i)
      if (output[i - 1] <= 0.0f && output[i] > 0.0f) ++crossings;
    CHECK(crossings == doctest::Approx(198).epsilon(0.1));
  }
}

TEST_CASE("aChChid SID uses all eight chip waveforms and pulse width") {
  SIDOscillator sid;
  sid.init(48000);
  std::vector<float> output(4096);
  for (int shape = 1; shape <= 8; ++shape) {
    sid.configure((uint8_t)shape, 2048);
    sid.noteOn(false);
    for (float& sample : output) sample = sid.sample(220);
    float minimum = 1, maximum = -1;
    for (float sample : output) {
      CHECK(std::isfinite(sample));
      minimum = std::min(minimum, sample);
      maximum = std::max(maximum, sample);
    }
    CHECK(maximum - minimum > 0.01f);
  }
  sid.configure(4, 1024); sid.noteOn(false);
  float narrow = 0;
  for (float& sample : output) { sample = sid.sample(220); narrow += sample; }
  sid.configure(4, 3072); sid.noteOn(false);
  float wide = 0;
  for (float& sample : output) { sample = sid.sample(220); wide += sample; }
  CHECK(std::fabs(narrow - wide) > 500);
}

TEST_CASE("aChChid SID tracks A3 and its Shaper changes the 303 output") {
  SIDOscillator sid; sid.init(48000); sid.configure(2, 2048); sid.noteOn(false);
  int crossings = 0; float previous = 0;
  for (int i = 0; i < 48000; ++i) {
    float sample = sid.sample(220);
    if (i > 4800 && previous <= 0 && sample > 0) ++crossings;
    previous = sample;
  }
  CHECK(crossings == doctest::Approx(198).epsilon(0.03));

  AChChidVoice clean, shaped;
  clean.init(48000); shaped.init(48000);
  clean.configure(3, 0, 0, 16384, 16384, 0, 2, 2048, 20000, 0, 0, 2000, 0, 1);
  shaped.configure(3, 0, 0, 16384, 16384, 255, 2, 2048, 20000, 0, 0, 2000, 0, 1);
  clean.noteOn(45, false, false, 0); shaped.noteOn(45, false, false, 0);
  float difference = 0, level = 0;
  std::vector<float> a(4096), b(4096);
  clean.render(a.data(), (int)a.size()); shaped.render(b.data(), (int)b.size());
  for (size_t i = 1024; i < a.size(); ++i) {
    difference += std::fabs(a[i] - b[i]); level += std::fabs(a[i]);
    CHECK(std::isfinite(a[i])); CHECK(std::fabs(a[i]) <= 0.85001f);
    CHECK(std::isfinite(b[i])); CHECK(std::fabs(b[i]) <= 0.85001f);
  }
  CHECK(level > 10);
  CHECK(difference > 10);
}

TEST_CASE("aChChid SID glides into the next pitch") {
  AChChidVoice voice;
  voice.init(48000);
  voice.configure(3, 0, 0, 16384, 16384, 0, 2, 2048, 20000, 0, 0, 2000, 0, 1);
  voice.noteOn(45, false, false, 0);
  std::vector<float> warm(4800), early(960), gap(9600), late(960);
  voice.render(warm.data(), (int)warm.size());
  voice.noteOn(57, false, true, 0);
  voice.render(early.data(), (int)early.size());
  voice.render(gap.data(), (int)gap.size());
  voice.render(late.data(), (int)late.size());
  auto crossings = [](const std::vector<float>& samples) {
    int count = 0;
    for (size_t i = 1; i < samples.size(); ++i)
      if (samples[i - 1] <= 0 && samples[i] > 0) ++count;
    return count;
  };
  CHECK(crossings(early) >= 3);
  CHECK(crossings(late) > crossings(early) + 1);
  CHECK(crossings(late) >= 7);
}

TEST_CASE("aChChid SID settings survive save and old instruments get defaults") {
  Instrument saved{};
  getInstrumentFunctions(InstrumentType::AChChid).init(&saved);
  saved.chip.achchid.wave = AChChidWave::sid;
  saved.chip.achchid.sidShape = 7;
  saved.chip.achchid.sidPulseWidth = 1234;
  FILE* file = tmpfile(); REQUIRE(file != nullptr);
  REQUIRE(instrumentSaveData(file, 0, &saved) == 0);
  rewind(file); resetPeekConsume();
  char line[128]; for (int i = 0; i < 3; ++i) REQUIRE(fgets(line, sizeof(line), file) != nullptr);
  Instrument loaded{};
  REQUIRE(instrumentLoadData(file, &loaded, nullptr) == 0);
  CHECK(loaded.chip.achchid.wave == AChChidWave::sid);
  CHECK(loaded.chip.achchid.sidShape == 7);
  CHECK(loaded.chip.achchid.sidPulseWidth == 1234);
  fclose(file); resetPeekConsume();

  file = tmpfile(); REQUIRE(file != nullptr);
  fprintf(file, "- Name: Old Acid\n- Type: %u\n- Table speed: 0\n- Volume: 255\n- Pan: 128\n- Transpose: 0\n- Chip data:\n- Wave: 1\n# End\n", (unsigned)InstrumentType::AChChid);
  rewind(file); Instrument old{};
  REQUIRE(instrumentLoadData(file, &old, nullptr) == 0);
  CHECK(old.chip.achchid.wave == AChChidWave::saw);
  CHECK(old.chip.achchid.sidShape == 4);
  CHECK(old.chip.achchid.sidPulseWidth == 2048);
  fclose(file); resetPeekConsume();
}

static void configureBluetribe(AChChidVoice& voice, int model, int wave,
                               int edit1, int edit2, int fine = 0, int cutoff = 20000) {
  voice.configure(4, fine, 0, 16384, 16384, 0, 4, 2048,
                  cutoff, 0, 0, 2000, 0, 1, model, wave, edit1, edit2);
}

TEST_CASE("aChChid renders every Bluetribe model and waveform") {
  for (int model = 0; model < static_cast<int>(EMXModel::totalCount); ++model) {
    const int count = std::max(1, static_cast<int>(emxWaveCount(model)));
    for (int wave = 0; wave < count; ++wave) {
      CAPTURE(model);
      CAPTURE(wave);
      AChChidVoice voice;
      voice.init(48000);
      configureBluetribe(voice, model, wave, 16384, 16384);
      voice.noteOn(45, false, false, 0);
      float output[4096];
      voice.render(output, 4096);
      float energy = 0;
      for (float sample : output) {
        REQUIRE(std::isfinite(sample));
        energy += std::fabs(sample);
      }
      CHECK(energy > 0.1f);
    }
  }
}

TEST_CASE("aChChid Bluetribe oscillator controls feed the 303 filter") {
  auto render = [](int model, int wave, int edit1, int edit2, int cutoff) {
    AChChidVoice voice; voice.init(48000);
    configureBluetribe(voice, model, wave, edit1, edit2, 0, cutoff);
    voice.noteOn(45, false, false, 0);
    std::vector<float> output(4096);
    voice.render(output.data(), (int)output.size());
    return output;
  };
  auto difference = [](const std::vector<float>& a, const std::vector<float>& b) {
    float sum = 0;
    for (size_t i = 512; i < a.size(); ++i) {
      CHECK(std::isfinite(a[i])); CHECK(std::fabs(a[i]) <= 0.85001f);
      sum += std::fabs(a[i] - b[i]);
    }
    return sum;
  };
  auto base = render(1, 0, 4000, 4000, 20000);
  CHECK(difference(base, render(1, 1, 4000, 4000, 20000)) > 1);
  CHECK(difference(base, render(1, 0, 28000, 4000, 20000)) > 1);
  CHECK(difference(base, render(1, 0, 4000, 28000, 20000)) > 1);
  CHECK(difference(base, render(0, 0, 4000, 4000, 20000)) > 1);
  CHECK(difference(base, render(1, 0, 4000, 4000, 250)) > 1);
  CHECK(difference(render(255, 255, 4000, 4000, 20000),
                   render(0, 0, 4000, 4000, 20000)) == 0);
}

TEST_CASE("aChChid Bluetribe pitch and slide follow the 303 octave") {
  AChChidVoice voice; voice.init(48000);
  configureBluetribe(voice, 0, 0, 0, 16384);
  voice.noteOn(45, false, false, 0);
  std::vector<float> warm(4800), early(960), gap(9600), late(960);
  voice.render(warm.data(), (int)warm.size());
  voice.noteOn(57, false, true, 0);
  voice.render(early.data(), (int)early.size());
  voice.render(gap.data(), (int)gap.size());
  voice.render(late.data(), (int)late.size());
  auto crossings = [](const std::vector<float>& samples) {
    int count = 0;
    for (size_t i = 1; i < samples.size(); ++i)
      if (samples[i - 1] <= 0 && samples[i] > 0) ++count;
    return count;
  };
  CHECK(crossings(early) >= 3);
  CHECK(crossings(late) > crossings(early) + 1);
  CHECK(crossings(late) >= 7);
}

TEST_CASE("aChChid Bluetribe tuning and gate use the 303 path") {
  for (int fine : {0, -1200}) {
    AChChidVoice voice; voice.init(48000);
    configureBluetribe(voice, 0, 0, 0, 16384, fine);
    voice.noteOn(45, false, false, 0);
    std::vector<float> output(48000);
    voice.render(output.data(), (int)output.size());
    int crossings = 0;
    for (size_t i = 4801; i < output.size(); ++i)
      if (output[i - 1] <= 0 && output[i] > 0) ++crossings;
    CHECK(crossings == doctest::Approx(fine ? 99 : 198).epsilon(0.06));
    voice.noteOff();
    voice.render(output.data(), (int)output.size());
    float tail = 0;
    for (size_t i = output.size() - 4800; i < output.size(); ++i) tail += std::fabs(output[i]);
    CHECK(tail < 1);
  }
}

TEST_CASE("aChChid Bluetribe responds to pitch changes while held") {
  AChChidVoice voice; voice.init(48000);
  configureBluetribe(voice, 0, 0, 0, 16384);
  voice.noteOn(45, false, false, 0);
  std::vector<float> output(24000);
  voice.render(output.data(), (int)output.size());
  configureBluetribe(voice, 0, 0, 0, 16384, -1200);
  voice.render(output.data(), (int)output.size());
  int crossings = 0;
  for (size_t i = 12001; i < output.size(); ++i)
    if (output[i - 1] <= 0 && output[i] > 0) ++crossings;
  CHECK(crossings == doctest::Approx(27.5).epsilon(0.1));
}

TEST_CASE("aChChid Bluetribe settings round-trip independently and old files default") {
  Instrument saved{};
  getInstrumentFunctions(InstrumentType::AChChid).init(&saved);
  auto& a = saved.chip.achchid;
  a.wave = AChChidWave::bluetribe; a.model = 42; a.timbre = 1234; a.color = 2345;
  a.bluetribeModel = 3; a.bluetribeWave = 7; a.bluetribeEdit1 = 3456; a.bluetribeEdit2 = 4567;
  const char* path = "achchid-bluetribe-test.cct";
  FILE* file = fopen(path, "w+"); REQUIRE(file != nullptr);
  REQUIRE(instrumentSaveData(file, 0, &saved) == 0);
  rewind(file); resetPeekConsume();
  char line[128]; for (int i = 0; i < 3; ++i) REQUIRE(fgets(line, sizeof(line), file));
  Instrument loaded{}; REQUIRE(instrumentLoadData(file, &loaded, nullptr) == 0);
  const auto& b = loaded.chip.achchid;
  CHECK(b.wave == AChChidWave::bluetribe); CHECK(b.model == 42);
  CHECK(b.timbre == 1234); CHECK(b.color == 2345);
  CHECK(b.bluetribeModel == 3); CHECK(b.bluetribeWave == 7);
  CHECK(b.bluetribeEdit1 == 3456); CHECK(b.bluetribeEdit2 == 4567);
  fclose(file); resetPeekConsume();
  file = fopen(path, "w+"); REQUIRE(file != nullptr);
  fprintf(file, "- Name: Old Acid\n- Type: %u\n- Table speed: 0\n- Volume: 255\n- Pan: 128\n- Transpose: 0\n- Chip data:\n- Wave: 2\n- Model: 42\n- Timbre: 1234\n- Color: 2345\n# End\n", (unsigned)InstrumentType::AChChid);
  rewind(file); Instrument old{};
  REQUIRE(instrumentLoadData(file, &old, nullptr) == 0);
  CHECK(old.chip.achchid.wave == AChChidWave::braids);
  CHECK(old.chip.achchid.model == 42); CHECK(old.chip.achchid.timbre == 1234);
  CHECK(old.chip.achchid.bluetribeModel == 0); CHECK(old.chip.achchid.bluetribeWave == 0);
  CHECK(old.chip.achchid.bluetribeEdit1 == 16384); CHECK(old.chip.achchid.bluetribeEdit2 == 16384);
  fclose(file); resetPeekConsume(); std::remove(path);
}

namespace {
struct BluetribePlaybackSettings {
  int edit1 = 31, edit2 = 31;
  int braidsTimbre = 16384, braidsColor = 16384;
  int fx = -1, fxValue = 0;
  int modulationDestination = 0, modulationAmount = 127;
};

std::vector<float> renderBluetribePlayback(const BluetribePlaybackSettings& settings) {
  std::unique_ptr<ChipNomadState, decltype(&chipnomadDestroy)> state(chipnomadCreate(), chipnomadDestroy);
  REQUIRE(state);
  projectInitAY(&state->project);
  Project& project = state->project;
  project.tracksCount = 1;
  project.tickRate = 50;
  for (auto& groove : project.grooves)
    for (auto& speed : groove.speed) speed = 50;
  project.song[0][0] = 0;
  chainClear(&project.chains[0]);
  project.chains[0].rows[0].phrase = 0;
  phraseClear(&project.phrases[0]);
  Instrument& instrument = project.instruments[0];
  getInstrumentFunctions(InstrumentType::AChChid).init(&instrument);
  auto& acid = instrument.chip.achchid;
  acid.wave = AChChidWave::bluetribe;
  acid.bluetribeModel = 1; acid.bluetribeWave = 0;
  acid.bluetribeEdit1 = settings.edit1 * 129;
  acid.bluetribeEdit2 = settings.edit2 * 129;
  acid.timbre = settings.braidsTimbre; acid.color = settings.braidsColor;
  acid.cutoff = 20000; acid.resonance = 0; acid.envMod = 0;
  if (settings.modulationDestination) {
    instrument.modulation[0] = {ModulationType::ADSR, (uint8_t)settings.modulationDestination,
                                (int8_t)settings.modulationAmount, 0, 0, 255, 0, 0};
  }
  PhraseRow& row = project.phrases[0].rows[0];
  row.note = 45; row.instrument = 0; row.volume = PHRASE_VOLUME_MAX;
  if (settings.fx >= 0) row.fx[0] = {(FXId)settings.fx, (uint8_t)settings.fxValue};
  chipnomadInitChips(state.get(), 48000, nullptr);
  REQUIRE(chipnomadReserveRenderBuffers(state.get(), 480) == 0);
  REQUIRE(chipnomadQueueProjectRefresh(state.get()));
  REQUIRE(chipnomadQueuePlaybackStartSong(state.get(), 0, 0, 1));
  std::vector<float> output(20 * 480 * 2);
  for (int block = 0; block < 20; ++block)
    REQUIRE(chipnomadRender(state.get(), output.data() + block * 960, 480) == 480);
  REQUIRE(state->achchidVoices[0][0]);
  return output;
}

double bluetribePlaybackDifference(const std::vector<float>& a, const std::vector<float>& b) {
  REQUIRE(a.size() == b.size());
  double difference = 0;
  bool finite = true;
  for (size_t i = 0; i < a.size(); ++i) {
    finite = finite && std::isfinite(a[i]) && std::isfinite(b[i]);
    difference += std::fabs(a[i] - b[i]);
  }
  CHECK(finite);
  return difference;
}
}

TEST_CASE("aChChid Bluetribe playback routes both oscillator parameters independently") {
  BluetribePlaybackSettings settings;
  const auto base = renderBluetribePlayback(settings);
  double energy = 0;
  for (float sample : base) energy += std::fabs(sample);
  REQUIRE(energy > 1);
  settings.edit1 = 220;
  const auto edit1 = renderBluetribePlayback(settings);
  CHECK(bluetribePlaybackDifference(base, edit1) > 1);
  settings.edit1 = 31; settings.edit2 = 220;
  const auto edit2 = renderBluetribePlayback(settings);
  CHECK(bluetribePlaybackDifference(base, edit2) > 1);
  CHECK(bluetribePlaybackDifference(edit1, edit2) > 1);
  settings.edit2 = 31; settings.braidsTimbre = 0; settings.braidsColor = 32767;
  CHECK(bluetribePlaybackDifference(base, renderBluetribePlayback(settings)) == 0);
}

TEST_CASE("aChChid Bluetribe playback ATM and ACL control the corresponding parameter") {
  for (int parameter : {1, 2}) {
    CAPTURE(parameter);
    BluetribePlaybackSettings settings;
    const auto base = renderBluetribePlayback(settings);
    if (parameter == 1) settings.edit1 = 220; else settings.edit2 = 220;
    const auto edited = renderBluetribePlayback(settings);
    settings.edit1 = settings.edit2 = 31;
    settings.fx = parameter == 1 ? fxATM : fxACL; settings.fxValue = 220;
    const auto automated = renderBluetribePlayback(settings);
    CHECK(bluetribePlaybackDifference(base, automated) > 1);
    CHECK(bluetribePlaybackDifference(edited, automated) < 0.001);
  }
}

TEST_CASE("aChChid Bluetribe playback modulation reaches each oscillator parameter") {
  BluetribePlaybackSettings settings;
  const auto base = renderBluetribePlayback(settings);
  settings.modulationDestination = 8;
  const auto mod1 = renderBluetribePlayback(settings);
  settings.modulationDestination = 9;
  const auto mod2 = renderBluetribePlayback(settings);
  CHECK(bluetribePlaybackDifference(base, mod1) > 1);
  CHECK(bluetribePlaybackDifference(base, mod2) > 1);
  CHECK(bluetribePlaybackDifference(mod1, mod2) > 1);
  settings.modulationAmount = 0;
  CHECK(bluetribePlaybackDifference(base, renderBluetribePlayback(settings)) == 0);

  for (int parameter : {1, 2}) {
    CAPTURE(parameter);
    BluetribePlaybackSettings direct;
    if (parameter == 1) direct.edit1 = 255; else direct.edit2 = 255;
    settings = BluetribePlaybackSettings{};
    settings.modulationDestination = parameter == 1 ? 8 : 9;
    CHECK(bluetribePlaybackDifference(renderBluetribePlayback(direct),
                                      renderBluetribePlayback(settings)) < 0.001);
    if (parameter == 1) direct.edit1 = 0; else direct.edit2 = 0;
    settings.fx = parameter == 1 ? fxATM : fxACL;
    settings.fxValue = 220;
    settings.modulationAmount = -127;
    CHECK(bluetribePlaybackDifference(renderBluetribePlayback(direct),
                                      renderBluetribePlayback(settings)) < 0.001);
  }
}

TEST_CASE("aChChid legacy oscillator files and partial Bluetribe fields keep their data") {
  const char* path = "achchid-legacy-oscillators-test.cct";
  struct RemoveFile { const char* path; ~RemoveFile() { std::remove(path); } } removeFile{path};
  for (int wave = 0; wave <= 3; ++wave) {
    CAPTURE(wave);
    FILE* file = fopen(path, "w+"); REQUIRE(file);
    fprintf(file, "- Name: Legacy\n- Type: %u\n- Table speed: 0\n- Volume: 255\n- Pan: 128\n- Transpose: 0\n- Chip data:\n"
                  "- Wave: %d\n- Fine: -17\n- Model: 42\n- Timbre: 1234\n- Color: 2345\n"
                  "- Saturation: 27\n- SID shape: 7\n- SID pulse: 3456\n# End\n",
            (unsigned)InstrumentType::AChChid, wave);
    rewind(file); resetPeekConsume();
    Instrument instrument{}; REQUIRE(instrumentLoadData(file, &instrument, nullptr) == 0);
    fclose(file); resetPeekConsume();
    const auto& a = instrument.chip.achchid;
    CHECK((int)a.wave == wave); CHECK(a.fineTune == -17); CHECK(a.model == 42);
    CHECK(a.timbre == 1234); CHECK(a.color == 2345); CHECK(a.saturation == 27);
    CHECK(a.sidShape == 7); CHECK(a.sidPulseWidth == 3456);
    CHECK(a.bluetribeModel == 0); CHECK(a.bluetribeWave == 0);
    CHECK(a.bluetribeEdit1 == 16384); CHECK(a.bluetribeEdit2 == 16384);
  }

  FILE* file = fopen(path, "w+"); REQUIRE(file);
  fprintf(file, "- Name: Partial\n- Type: %u\n- Table speed: 0\n- Volume: 255\n- Pan: 128\n- Transpose: 0\n- Chip data:\n"
                "- Wave: 4\n- Bluetribe wave: 3\n- Bluetribe edit2: 9876\n# End\n",
          (unsigned)InstrumentType::AChChid);
  rewind(file); resetPeekConsume();
  Instrument partial{}; REQUIRE(instrumentLoadData(file, &partial, nullptr) == 0);
  fclose(file); resetPeekConsume();
  CHECK(partial.chip.achchid.wave == AChChidWave::bluetribe);
  CHECK(partial.chip.achchid.bluetribeModel == 0);
  CHECK(partial.chip.achchid.bluetribeWave == 3);
  CHECK(partial.chip.achchid.bluetribeEdit1 == 16384);
  CHECK(partial.chip.achchid.bluetribeEdit2 == 9876);
}

TEST_CASE("aChChid project round-trip preserves active and inactive oscillator settings") {
  auto saved = std::make_unique<Project>();
  auto loaded = std::make_unique<Project>();
  projectInitAY(saved.get()); projectInit(loaded.get());
  fillFXNames();
  for (int index = 0; index < 6; ++index) {
    Instrument& instrument = saved->instruments[index];
    getInstrumentFunctions(InstrumentType::AChChid).init(&instrument);
    auto& a = instrument.chip.achchid;
    a.wave = (AChChidWave)(index < 5 ? index : 4);
    a.model = 42; a.timbre = 1234; a.color = 2345;
    a.sidShape = 7; a.sidPulseWidth = 3456;
    a.bluetribeModel = index == 5 ? (uint8_t)EMXModel::formantOsc : 3;
    a.bluetribeWave = index == 5 ? 0 : 7;
    a.bluetribeEdit1 = index == 5 ? 0 : 4567;
    a.bluetribeEdit2 = index == 5 ? 32767 : 5678;
  }
  const char* path = "achchid-bluetribe-project-test.cct";
  struct RemoveFile { const char* path; ~RemoveFile() { std::remove(path); } } removeFile{path};
  REQUIRE(projectSave(saved.get(), path) == 0);
  REQUIRE(projectLoad(loaded.get(), path) == 0);
  for (int index = 0; index < 6; ++index) {
    CAPTURE(index);
    const Instrument& instrument = loaded->instruments[index];
    REQUIRE(instrument.type == InstrumentType::AChChid);
    const auto& a = instrument.chip.achchid;
    CHECK((int)a.wave == (index < 5 ? index : 4));
    CHECK(a.model == 42); CHECK(a.timbre == 1234); CHECK(a.color == 2345);
    CHECK(a.sidShape == 7); CHECK(a.sidPulseWidth == 3456);
    CHECK(a.bluetribeModel == (index == 5 ? (uint8_t)EMXModel::formantOsc : 3));
    CHECK(a.bluetribeWave == (index == 5 ? 0 : 7));
    CHECK(a.bluetribeEdit1 == (index == 5 ? 0 : 4567));
    CHECK(a.bluetribeEdit2 == (index == 5 ? 32767 : 5678));
  }
  projectFree(saved.get()); projectFree(loaded.get());
}
