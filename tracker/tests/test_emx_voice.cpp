#include "doctest.h"
#include "synth/emx_voice.h"
#include "screens/model_catalog.h"

#include <cmath>
#include <cstring>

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
    "OSC2Pt", "OSC2Pt", "Voicing", "OSC1Pt", "ModPt", "ModPt",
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
