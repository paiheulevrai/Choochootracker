#include "doctest.h"
#include "synth/emx_voice.h"
#include "screens/model_catalog.h"
#include "synth/multimode_filter.h"
#include "utils.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace {
constexpr size_t kRenderSamples = 2048;

void renderModel(uint8_t model, uint8_t wave, uint16_t edit1, uint16_t edit2,
                 float* output) {
  EMXVoice voice;
  voice.init(48000.0f);
  voice.setModel(model);
  if (emxWaveCount(model)) voice.setWave(wave);
  voice.setPitch(60.0f);
  voice.setParameters(edit1, edit2);
  voice.setEnvelope(0.0f, 0.0f, 1.0f, 0.05f);
  voice.noteOn();
  voice.render(output, kRenderSamples);
}

double signalDifference(const float* first, const float* second) {
  double difference = 0.0;
  for (size_t i = 0; i < kRenderSamples; ++i)
    difference += std::fabs(first[i] - second[i]);
  return difference;
}

double spectralMagnitude(const std::vector<float>& samples, float frequency, float rate) {
  double real = 0.0, imaginary = 0.0;
  for (size_t i = 0; i < samples.size(); ++i) {
    const double phase = 6.283185307179586 * frequency * i / rate;
    real += samples[i] * std::cos(phase);
    imaginary += samples[i] * std::sin(phase);
  }
  return std::sqrt(real * real + imaginary * imaginary);
}
}

TEST_CASE("Bluetribe triangle morph is continuous throughout each cycle") {
  for (float rate : {32000.0f, 48000.0f, 96000.0f}) {
    for (uint16_t edit : {uint16_t(0), uint16_t(8192), uint16_t(16384),
                          uint16_t(24575), uint16_t(32767)}) {
      EMXVoice voice;
      voice.init(rate);
      REQUIRE(voice.setWave(2));
      voice.setParameters(edit, 16384);
      float previous = voice.nextOscillatorSample(110.0f);
      float maximumJump = 0.0f;
      for (int i = 0; i < static_cast<int>(rate / 10); ++i) {
        const float current = voice.nextOscillatorSample(110.0f);
        maximumJump = std::max(maximumJump, std::fabs(current - previous));
        previous = current;
      }
      CAPTURE(rate);
      CAPTURE(edit);
      CHECK(maximumJump < 0.1f);
    }
  }
}

TEST_CASE("Bluetribe harmonic controls select the documented quarter-step multiples") {
  EMXVoice voice;
  voice.init(48000.0f);
  REQUIRE(voice.setModel(static_cast<uint8_t>(EMXModel::additiveOsc)));
  REQUIRE(voice.setWave(3));
  voice.setParameters(0, 16384);
  std::vector<float> output(48000);
  for (float& sample : output) sample = voice.nextOscillatorSample(80.0f);
  CHECK(spectralMagnitude(output, 1300.0f, 48000.0f) > 500.0);
  CHECK(spectralMagnitude(output, 226.0f, 48000.0f) < 10.0);
}

TEST_CASE("Bluetribe oscillator pitch reaches an octave at the manual's 47 setting") {
  EMXVoice voice;
  voice.init(48000.0f);
  REQUIRE(voice.setModel(static_cast<uint8_t>(EMXModel::dualOsc)));
  REQUIRE(voice.setWave(3));
  const uint16_t octave = static_cast<uint16_t>(32767.0f * (1.0f + 47.0f / 63.0f) / 2.0f + 0.5f);
  voice.setParameters(32767, octave);
  int crossings = 0;
  float previous = voice.nextOscillatorSample(110.0f);
  for (int i = 0; i < 48000; ++i) {
    const float current = voice.nextOscillatorSample(110.0f);
    if (previous <= 0.0f && current > 0.0f) ++crossings;
    previous = current;
  }
  CHECK(crossings == doctest::Approx(220).epsilon(0.01));
}

TEST_CASE("Bluetribe pitch snaps every whole interval on the tracker control") {
  for (int semitones = 2; semitones <= 24; ++semitones) {
    for (int sign : {-1, 1}) {
      bool reachable = false;
      for (int control = 0; control <= 255; ++control) {
        const uint16_t value = static_cast<uint16_t>(controlToRange(control, 32767));
        if (emxPitchSemitones(value) == sign * semitones) reachable = true;
      }
      CAPTURE(semitones);
      CAPTURE(sign);
      CHECK(reachable);
    }
  }
}

TEST_CASE("Bluetribe pitch keeps fine detuning and fractional intervals") {
  const auto rawPitch = [](uint16_t value) {
    const float control = (value / 32767.0f * 2.0f - 1.0f) * 63.0f;
    const float magnitude = std::fabs(control);
    const float semitones = magnitude <= 47.0f
      ? 12.0f * magnitude * magnitude / (47.0f * 47.0f)
      : 12.0f + (magnitude - 47.0f) * 0.75f;
    return std::copysign(semitones, control);
  };
  for (uint16_t value : {uint16_t(12000), uint16_t(16000), uint16_t(17000),
                         uint16_t(20000), uint16_t(26500)}) {
    CAPTURE(value);
    CHECK(emxPitchSemitones(value) == doctest::Approx(rawPitch(value)).epsilon(0.00001));
  }
}

TEST_CASE("Bluetribe snapped pitch controls oscillator frequency") {
  const uint16_t fifth = static_cast<uint16_t>(controlToRange(0xbd, 32767));
  REQUIRE(emxPitchSemitones(fifth) == 5.0f);
  EMXVoice voice;
  voice.init(48000.0f);
  voice.setModel(static_cast<uint8_t>(EMXModel::dualOsc));
  voice.setWave(3);
  voice.setParameters(32767, fifth);
  std::vector<float> output(48000);
  for (float& sample : output) sample = voice.nextOscillatorSample(100.0f);
  const float frequency = 100.0f * std::exp2(5.0f / 12.0f);
  CHECK(spectralMagnitude(output, frequency, 48000.0f) >
        5.0 * spectralMagnitude(output, frequency + 2.0f, 48000.0f));
}

TEST_CASE("Bluetribe noise resonance follows the played note") {
  auto render = [](float frequency) {
    EMXVoice voice;
    voice.init(48000.0f);
    voice.setModel(static_cast<uint8_t>(EMXModel::noiseOsc));
    voice.setParameters(0, 0);
    std::vector<float> samples(48000);
    for (float& sample : samples) sample = voice.nextOscillatorSample(frequency);
    return samples;
  };
  const auto low = render(220.0f);
  const auto high = render(880.0f);
  CHECK(spectralMagnitude(low, 220.0f, 48000.0f) >
        2.0 * spectralMagnitude(high, 220.0f, 48000.0f));
  CHECK(spectralMagnitude(high, 880.0f, 48000.0f) >
        2.0 * spectralMagnitude(low, 880.0f, 48000.0f));
}

TEST_CASE("Bluetribe noise rate has usable resolution across the control") {
  auto movement = [](uint16_t rate) {
    EMXVoice voice;
    voice.init(48000.0f);
    voice.setModel(static_cast<uint8_t>(EMXModel::noiseOsc));
    voice.setParameters(rate, 32767);
    float previous = 0.0f;
    double sum = 0.0;
    for (int i = 0; i < 48000; ++i) {
      const float current = voice.nextOscillatorSample(220.0f);
      sum += std::fabs(current - previous);
      previous = current;
    }
    return sum;
  };
  const double fast = movement(0);
  const double middle = movement(16384);
  const double slow = movement(32767);
  CHECK(middle > fast * 0.05);
  CHECK(middle < fast * 0.2);
  CHECK(slow < middle * 0.5);
}

TEST_CASE("Bluetribe formants keep their frequency across notes and follow offset") {
  auto render = [](float frequency, uint16_t offset) {
    EMXVoice voice;
    voice.init(48000.0f);
    voice.setModel(static_cast<uint8_t>(EMXModel::formantOsc));
    voice.setParameters(0, offset);
    std::vector<float> samples(48000);
    for (float& sample : samples) sample = voice.nextOscillatorSample(frequency);
    return samples;
  };
  for (float note : {100.0f, 200.0f}) {
    const auto centered = render(note, 16384);
    CAPTURE(note);
    CHECK(spectralMagnitude(centered, 800.0f, 48000.0f) >
          3.0 * spectralMagnitude(centered, 1600.0f, 48000.0f));
  }
  const auto shifted = render(100.0f, 32767);
  CHECK(spectralMagnitude(shifted, 2300.0f, 48000.0f) >
        3.0 * spectralMagnitude(shifted, 800.0f, 48000.0f));
}

TEST_CASE("Bluetribe unison distributes voices on both sides of the note") {
  EMXVoice voice;
  voice.init(48000.0f);
  REQUIRE(voice.setModel(static_cast<uint8_t>(EMXModel::unisonOsc)));
  REQUIRE(voice.setWave(12));
  voice.setParameters(32767, 16384);
  std::vector<float> output(192000);
  for (float& sample : output) sample = voice.nextOscillatorSample(100.0f);
  const double center = spectralMagnitude(output, 100.0f, 48000.0f);
  CHECK(spectralMagnitude(output, 97.142f, 48000.0f) > center * 0.6);
  CHECK(spectralMagnitude(output, 102.942f, 48000.0f) > center * 0.6);
}

TEST_CASE("Bluetribe flat fifth chords distinguish major and minor sevenths") {
  auto render = [](uint16_t chord) {
    EMXVoice voice;
    voice.init(48000.0f);
    voice.setModel(static_cast<uint8_t>(EMXModel::chordOsc));
    voice.setWave(3);
    voice.setParameters(chord, 16384);
    std::vector<float> output(48000);
    for (float& sample : output) sample = voice.nextOscillatorSample(128.0f);
    return output;
  };
  const auto major = render(4 * 2048 + 1024);
  const auto minor = render(11 * 2048 + 1024);
  const float majorSeventh = 128.0f * std::exp2(11.0f / 12.0f);
  const float minorSeventh = 128.0f * std::exp2(10.0f / 12.0f);
  CHECK(spectralMagnitude(major, majorSeventh, 48000.0f) >
        5.0 * spectralMagnitude(major, minorSeventh, 48000.0f));
  CHECK(spectralMagnitude(minor, minorSeventh, 48000.0f) >
        5.0 * spectralMagnitude(minor, majorSeventh, 48000.0f));
}

TEST_CASE("Bluetribe comb pitch automation transitions without a delay jump") {
  EMXVoice voice;
  voice.init(48000.0f);
  REQUIRE(voice.setModel(static_cast<uint8_t>(EMXModel::combOsc)));
  REQUIRE(voice.setWave(3));
  voice.setParameters(32767, 0);
  float previous = 0.0f;
  for (int i = 0; i < 8192; ++i) previous = voice.nextOscillatorSample(80.0f);
  voice.setParameters(32767, 32767);
  float maximumJump = 0.0f;
  for (int i = 0; i < 2048; ++i) {
    const float current = voice.nextOscillatorSample(80.0f);
    maximumJump = std::max(maximumJump, std::fabs(current - previous));
    previous = current;
  }
  CHECK(maximumJump < 0.1f);
}

TEST_CASE("Bluetribe cross modulation permits negative instantaneous frequency") {
  EMXVoice voice;
  voice.init(48000.0f);
  REQUIRE(voice.setModel(static_cast<uint8_t>(EMXModel::crossMod)));
  REQUIRE(voice.setWave(1));
  voice.setParameters(32767, 16384);
  float previous = 0.0f;
  for (int i = 0; i < 104; ++i) previous = voice.nextOscillatorSample(240.0f);
  int descending = 0;
  for (int i = 0; i < 80; ++i) {
    const float current = voice.nextOscillatorSample(240.0f);
    if (current - previous < -0.02f) ++descending;
    previous = current;
  }
  CHECK(descending > 50);
}

TEST_CASE("Bluetribe corrected models stay finite at extreme pitches and sample rates") {
  for (float rate : {32000.0f, 44100.0f, 48000.0f, 96000.0f}) {
    for (EMXModel model : {EMXModel::oscSync, EMXModel::crossMod, EMXModel::vpmOsc,
                           EMXModel::combOsc, EMXModel::formantOsc, EMXModel::noiseOsc}) {
      for (float frequency : {20.0f, 10000.0f}) {
        EMXVoice voice;
        voice.init(rate);
        voice.setModel(static_cast<uint8_t>(model));
        voice.setParameters(32767, 32767);
        CAPTURE(rate);
        CAPTURE(static_cast<int>(model));
        CAPTURE(frequency);
        for (int i = 0; i < 2048; ++i) {
          const float sample = voice.nextOscillatorSample(frequency);
          REQUIRE(std::isfinite(sample));
          REQUIRE(std::fabs(sample) < 10.0f);
        }
      }
    }
  }
}

TEST_CASE("EMX voice renders every included oscillator model") {
  float output[4096];
  for (int model = 0; model < static_cast<int>(EMXModel::totalCount); ++model) {
    EMXVoice voice;
    voice.init(48000.0f);
    REQUIRE(voice.setModel(static_cast<uint8_t>(model)));
    voice.setPitch(60.0f);
    voice.setParameters(16384, 16384);
    voice.setEnvelope(0.0f, 0.0f, 1.0f, 0.05f);
    voice.noteOn();
    voice.render(output, 4096);

    double energy = 0.0;
    for (float sample : output) {
      REQUIRE(std::isfinite(sample));
      energy += std::fabs(sample);
    }
    CAPTURE(model);
    CHECK(energy > 0.1);
  }
}

TEST_CASE("EMX models and both edit macros have model-specific audible effects") {
  float baseline[kRenderSamples];
  float changed[kRenderSamples];
  float waveForm[kRenderSamples];
  renderModel(static_cast<uint8_t>(EMXModel::waveForm), 0, 16384, 16384, waveForm);

  for (int model = 0; model < static_cast<int>(EMXModel::totalCount); ++model) {
    const uint8_t selectedModel = static_cast<uint8_t>(model);
    const uint8_t wave = model == static_cast<int>(EMXModel::dualOsc) ||
      model == static_cast<int>(EMXModel::ringMod) ||
      model == static_cast<int>(EMXModel::crossMod) ? 1 : 0;
    renderModel(selectedModel, wave, 16384, 16384, baseline);
    CAPTURE(model);
    CAPTURE(modelCatalogName(InstrumentType::EMX, model));
    if (model != static_cast<int>(EMXModel::waveForm))
      CHECK(signalDifference(waveForm, baseline) > 0.1);

    renderModel(selectedModel, wave, 32767, 16384, changed);
    CHECK(signalDifference(baseline, changed) > 0.1);
    renderModel(selectedModel, wave, 16384, 32767, changed);
    CHECK(signalDifference(baseline, changed) > 0.1);
  }
}

TEST_CASE("EMX model catalog covers every supported model") {
  CHECK(modelCatalogsValid());
  static const int expectedWaveCounts[] = {4, 20, 4, 16, 20, 4, 20, 4, 2, 4, 5, 0, 0, 8};
  for (int model = 0; model < static_cast<int>(EMXModel::totalCount); ++model) {
    CHECK(std::strcmp(modelCatalogName(InstrumentType::EMX, model), "UNKNOWN") != 0);
    int waveCount = -1;
    const SelectionItem* waves = emxWaveOptions(static_cast<uint8_t>(model), &waveCount);
    CHECK(waveCount == expectedWaveCounts[model]);
    CHECK(waveCount == emxWaveCount(static_cast<uint8_t>(model)));
    if (waveCount) {
      REQUIRE(waves != nullptr);
      for (int wave = 0; wave < waveCount; ++wave) {
        CHECK(waves[wave].value == wave);
        CHECK(waves[wave].label[0] != '\0');
        CHECK(std::strlen(waves[wave].label) <= 9);
      }
    } else {
      CHECK(waves == nullptr);
    }
  }
}

TEST_CASE("EMX control names match the manual's per-model EDIT roles") {
  static const char* edit1[] = {
    "Wave", "Balance", "Chord", "Detune", "Depth", "Wave",
    "Depth", "Depth", "Shape", "OSC2H", "FBK", "Formant", "Rate", "OSC2Pt"
  };
  static const char* edit2[] = {
    "OSC2Pt", "OSC2Pt", "Voicing", "PitchOf", "ModPt", "ModPt",
    "ModPt", "ModHarm", "OSC2Pt", "OSC3H", "CombPt", "Offset", "Color", "OSC3Pt"
  };
  for (int model = 0; model < static_cast<int>(EMXModel::totalCount); ++model) {
    CAPTURE(model);
    CHECK(std::strcmp(emxEdit1Name(static_cast<uint8_t>(model)), edit1[model]) == 0);
    CHECK(std::strcmp(emxEdit2Name(static_cast<uint8_t>(model)), edit2[model]) == 0);
    CHECK(std::strlen(emxEdit1Name(static_cast<uint8_t>(model))) <= 7);
    CHECK(std::strlen(emxEdit2Name(static_cast<uint8_t>(model))) <= 7);
    CHECK(std::strlen(emxDisplayName(static_cast<uint8_t>(model))) <= 6);
  }
}

TEST_CASE("EMX waveform type and balance controls preserve documented endpoints") {
  float first[kRenderSamples];
  float second[kRenderSamples];

  renderModel(static_cast<uint8_t>(EMXModel::waveForm), 1, 0, 16384, first);
  renderModel(static_cast<uint8_t>(EMXModel::waveForm), 1, 32767, 16384, second);
  CHECK(signalDifference(first, second) > 0.1);
  double pulseSilence = 0.0;
  for (float sample : second) pulseSilence += std::fabs(sample);
  CHECK(pulseSilence < 0.01);

  renderModel(static_cast<uint8_t>(EMXModel::dualOsc), 0, 0, 16384, first);
  renderModel(static_cast<uint8_t>(EMXModel::dualOsc), 4, 0, 16384, second);
  CHECK(signalDifference(first, second) < 0.001);
  renderModel(static_cast<uint8_t>(EMXModel::dualOsc), 0, 32767, 16384, first);
  renderModel(static_cast<uint8_t>(EMXModel::dualOsc), 4, 32767, 16384, second);
  CHECK(signalDifference(first, second) > 0.1);

  renderModel(static_cast<uint8_t>(EMXModel::ringMod), 0, 0, 16384, first);
  renderModel(static_cast<uint8_t>(EMXModel::ringMod), 4, 0, 16384, second);
  CHECK(signalDifference(first, second) < 0.001);
  renderModel(static_cast<uint8_t>(EMXModel::ringMod), 0, 32767, 16384, first);
  renderModel(static_cast<uint8_t>(EMXModel::ringMod), 4, 32767, 16384, second);
  CHECK(signalDifference(first, second) > 0.1);

  renderModel(static_cast<uint8_t>(EMXModel::crossMod), 0, 0, 0, first);
  renderModel(static_cast<uint8_t>(EMXModel::crossMod), 4, 0, 32767, second);
  CHECK(signalDifference(first, second) < 0.001);

  renderModel(static_cast<uint8_t>(EMXModel::vpmOsc), 0, 0, 0, first);
  renderModel(static_cast<uint8_t>(EMXModel::vpmOsc), 0, 0, 32767, second);
  CHECK(signalDifference(first, second) < 0.001);
  renderModel(static_cast<uint8_t>(EMXModel::vpmOsc), 0, 32767, 0, first);
  renderModel(static_cast<uint8_t>(EMXModel::vpmOsc), 0, 32767, 32767, second);
  CHECK(signalDifference(first, second) > 0.1);

  renderModel(static_cast<uint8_t>(EMXModel::waveShaping), 0, 0, 16384, first);
  renderModel(static_cast<uint8_t>(EMXModel::waveShaping), 1, 0, 16384, second);
  CHECK(signalDifference(first, second) < 0.001);
  renderModel(static_cast<uint8_t>(EMXModel::waveShaping), 0, 32767, 16384, first);
  renderModel(static_cast<uint8_t>(EMXModel::waveShaping), 1, 32767, 16384, second);
  CHECK(signalDifference(first, second) > 0.1);

  renderModel(static_cast<uint8_t>(EMXModel::combOsc), 0, 0, 0, first);
  renderModel(static_cast<uint8_t>(EMXModel::combOsc), 0, 0, 32767, second);
  CHECK(signalDifference(first, second) < 0.001);
  renderModel(static_cast<uint8_t>(EMXModel::combOsc), 0, 32767, 0, first);
  renderModel(static_cast<uint8_t>(EMXModel::combOsc), 0, 32767, 32767, second);
  CHECK(signalDifference(first, second) > 0.1);
}

TEST_CASE("Triple VCO selects each oscillator waveform and detunes independently") {
  const uint8_t model = static_cast<uint8_t>(EMXModel::tripleVco);
  float baseline[kRenderSamples], changed[kRenderSamples];
  float otherBaseline[kRenderSamples], otherChanged[kRenderSamples];

  renderModel(model, 0, 0, 32767, baseline);
  for (uint8_t bit : {uint8_t(1), uint8_t(2), uint8_t(4)}) {
    renderModel(model, bit, 0, 32767, changed);
    CHECK(signalDifference(baseline, changed) > 0.1);
  }

  // Changing OSC2's pitch must not change OSC3's contribution, and vice versa.
  for (int osc = 0; osc < 2; ++osc) {
    renderModel(model, 1, 0, 0, baseline);
    renderModel(model, 1, osc == 0 ? 32767 : 0, osc == 1 ? 32767 : 0, changed);
    renderModel(model, 1, osc == 0 ? 0 : 32767, osc == 1 ? 0 : 32767, otherBaseline);
    renderModel(model, 1, 32767, 32767, otherChanged);
    CHECK(signalDifference(baseline, changed) > 0.1);
    double residual = 0.0;
    for (size_t i = 0; i < kRenderSamples; ++i)
      residual += std::fabs((changed[i] - baseline[i]) -
                            (otherChanged[i] - otherBaseline[i]));
    CHECK(residual < 0.01);
  }
}

TEST_CASE("Bluetribe oscillator-pair labels use slash separators") {
  for (EMXModel model : {EMXModel::dualOsc, EMXModel::ringMod, EMXModel::crossMod, EMXModel::tripleVco}) {
    int count = 0;
    const SelectionItem* waves = emxWaveOptions(static_cast<uint8_t>(model), &count);
    REQUIRE(waves);
    for (int i = 0; i < count; ++i) {
      CHECK(std::strchr(waves[i].label, '/') != nullptr);
      CHECK(std::strchr(waves[i].label, '+') == nullptr);
    }
  }
}

TEST_CASE("Bluetribe unison OSC1 pitch actually changes its oscillator") {
  float centered[kRenderSamples], shifted[kRenderSamples];
  const uint8_t model = static_cast<uint8_t>(EMXModel::unisonOsc);
  renderModel(model, 2, 0x77 * 129, 0x80 * 129, centered);
  renderModel(model, 2, 0x77 * 129, 0x8c * 129, shifted);
  CHECK(signalDifference(centered, shifted) > 30.0);
}

TEST_CASE("Bluetribe chord voicing transposes the lowest oscillator") {
  float output[kRenderSamples];
  renderModel(static_cast<uint8_t>(EMXModel::chordOsc), 3, 0, 21845, output);
  const auto magnitudeAt = [&](double frequency) {
    double real = 0.0, imaginary = 0.0;
    for (size_t i = 0; i < kRenderSamples; ++i) {
      const double phase = 6.283185307179586 * frequency * i / 48000.0;
      real += output[i] * std::cos(phase);
      imaginary += output[i] * std::sin(phase);
    }
    return std::sqrt(real * real + imaginary * imaginary);
  };
  CHECK(magnitudeAt(329.6276) > 8.0 * magnitudeAt(261.6256));
}

TEST_CASE("Bluetribe filtered unison retriggers and cuts without a step") {
  for (int warmup : {1024, 1073, 1127, 1199}) {
    EMXVoice voice;
    voice.init(48000.0f);
    REQUIRE(voice.setModel(static_cast<uint8_t>(EMXModel::unisonOsc)));
    REQUIRE(voice.setWave(2));
    voice.setParameters(0x77 * 129, 0x8c * 129);
    voice.setFilter(true, 2, 0, false, filterCutoffFromControl(0x9f), 0xa0 / 255.0f);
    voice.setEnvelope(24.0f * 24.0f / 13005.0f, 0.0f, 1.0f, 20.0f * 20.0f / 13005.0f);
    voice.setPitch(48.0f);
    voice.noteOn();
    float buffer[1200];
    voice.render(buffer, warmup);
    const float previous = buffer[warmup - 1];
    voice.setPitch(73.0f);
    voice.noteOn();
    voice.render(buffer, 1);
    CAPTURE(warmup);
    CHECK(std::fabs(buffer[0] - previous) < 0.02f);

    voice.render(buffer, 512);
    const float beforeKill = buffer[511];
    voice.kill();
    CHECK(voice.active());
    voice.render(buffer, 128);
    CHECK(std::fabs(buffer[0] - beforeKill) < 0.02f);
    CHECK(buffer[127] == doctest::Approx(0.0f));
  }
}

TEST_CASE("Bluetribe retrigger during release or cut keeps the output continuous") {
  for (float sampleRate : {32000.0f, 44100.0f, 48000.0f, 96000.0f}) {
    for (bool cut : {false, true}) {
      EMXVoice voice;
      voice.init(sampleRate);
      REQUIRE(voice.setModel(static_cast<uint8_t>(EMXModel::unisonOsc)));
      REQUIRE(voice.setWave(2));
      voice.setParameters(0x77 * 129, 0x8c * 129);
      voice.setFilter(true, 2, 0, false, filterCutoffFromControl(0x9f), 0xa0 / 255.0f);
      voice.setEnvelope(0.0f, 0.0f, 1.0f, 0.03f);
      voice.setPitch(48.0f);
      voice.noteOn();
      float buffer[2048];
      voice.render(buffer, 1024);
      if (cut) {
        voice.kill();
        voice.kill();
      } else {
        voice.noteOff();
      }
      voice.render(buffer, 8);
      const float previous = buffer[7];
      voice.setPitch(73.0f);
      voice.noteOn();
      voice.render(buffer, 1);
      CAPTURE(sampleRate);
      CAPTURE(cut);
      CHECK(std::fabs(buffer[0] - previous) < 0.02f);
      voice.render(buffer, 2048);
      CHECK(voice.active());
    }
  }
}

TEST_CASE("EMX voice rejects unsupported models and closes after release") {
  EMXVoice voice;
  float output[512];
  voice.init(48000.0f);
  CHECK_FALSE(voice.setModel(static_cast<uint8_t>(EMXModel::totalCount)));
  voice.setModel(static_cast<uint8_t>(EMXModel::waveForm));
  voice.setPitch(60.0f);
  voice.setParameters(16384, 16384);
  voice.setEnvelope(0.0f, 0.0f, 1.0f, 0.001f);
  voice.noteOn();
  voice.render(output, 128);
  voice.noteOff();
  voice.render(output, 512);

  CHECK_FALSE(voice.active());
  for (size_t i = 128; i < 512; ++i)
    CHECK(output[i] == doctest::Approx(0.0f));
}
