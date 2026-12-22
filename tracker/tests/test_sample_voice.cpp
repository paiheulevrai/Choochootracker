#include "doctest.h"
#include "../../chipnomad_lib/project_instruments.h"
#include "../../chipnomad_lib/synth/sample_voice.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "test_helpers.h"
using namespace testhelp;

TEST_CASE("SampleVoice renders PCM16 with envelope and every filter mode") {
  int16_t pcm[512];
  for (int i = 0; i < 512; ++i) {
    pcm[i] = static_cast<int16_t>(std::sin(i * 0.1) * 24000.0);
  }

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 512;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.filterEnabled = 1;
  sample.filterCutoffHz = 6000;
  sample.filterResonance = 64;
  sample.sustain = 255;

  for (int mode = 0; mode < 3; ++mode) {
    for (int slope24dB = 0; slope24dB < 2; ++slope24dB) {
      sample.filterMode = mode;
      sample.filterSlope24dB = slope24dB;
      SampleVoice voice;
      float output[256 * 2];
      voice.init(48000.0f);
      voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, sample.loopMode,
                      sample.filterCutoffHz, sample.filterResonance);
      voice.noteOn();
      voice.render(output, 256);

      double energy = 0.0;
      for (float value : output) {
        CHECK(std::isfinite(value));
        energy += std::fabs(value);
      }
      CHECK(energy > 0.0);
    }
  }
}

TEST_CASE("SampleVoice repeated configuration preserves plain playback exactly") {
  int16_t pcm[2048];
  for (int i = 0; i < 2048; ++i) pcm[i] = (int16_t)(sinf(i * 0.071f) * 24000.0f);
  InstrumentSample sample{};
  sample.sampleRate = 44100;
  sample.frameCount = 2048;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice cached, reference;
  cached.init(48000.0f);
  reference.init(48000.0f);
  cached.configure(&sample, 137.0f, 0.8f, 100.0f, 0, 255, 0, 20000, 0);
  reference.configure(&sample, 137.0f, 0.8f, 100.0f, 0, 255, 0, 20000, 0);
  cached.noteOn();
  reference.noteOn();
  float a[64 * 2], b[64 * 2];
  for (int block = 0; block < 8; ++block) {
    cached.configure(&sample, 137.0f, 0.8f, 100.0f, 0, 255, 0, 20000, 0);
    cached.render(a, 64);
    reference.render(b, 64);
    for (int i = 0; i < 128; ++i) CHECK(a[i] == b[i]);
  }
}

TEST_CASE("SampleVoice smooths the first trigger and retrigger without shifting stereo envelopes") {
  int16_t pcm[512];
  for (int i = 0; i < 512; ++i) pcm[i] = i < 256 ? 16000 : -16000;
  InstrumentSample sample{};
  sample.sampleRate = 48000;
  sample.frameCount = 512;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, 0, 255, 1, 20000, 0);
  voice.noteOn();
  float output[300 * 2];
  voice.render(output, 300);
  CHECK(std::fabs(output[0]) < 0.01f);
  CHECK(output[2 * 95] == doctest::Approx(16000.0f / 32768.0f));
  CHECK(output[2 * 299] == doctest::Approx(-16000.0f / 32768.0f));

  voice.noteOn();
  voice.render(output, 96);
  CHECK(std::fabs(output[0] + 16000.0f / 32768.0f) < 0.02f);
  CHECK(output[2 * 95] == doctest::Approx(16000.0f / 32768.0f));
  for (int i = 0; i < 96; ++i) CHECK(output[2 * i] == doctest::Approx(output[2 * i + 1]));

  sample.attack = 64;
  voice.kill();
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, 0, 255, 1, 20000, 0);
  voice.noteOn();
  voice.render(output, 96);
  CHECK(output[2 * 95] > 0.0f);
  CHECK(output[2 * 95] < 0.1f);
  for (int i = 0; i < 96; ++i) CHECK(output[2 * i] == doctest::Approx(output[2 * i + 1]));
  const float firstAttackEnd = output[2 * 95];
  voice.noteOn();
  voice.render(output, 96);
  CHECK(output[2 * 95] == doctest::Approx(firstAttackEnd).epsilon(0.05));
}

TEST_CASE("SampleVoice loop crossfade advances its stereo attack once per frame") {
  int16_t pcm[1024];
  for (auto& sample : pcm) sample = 16000;
  InstrumentSample sample{};
  sample.sampleRate = 48000;
  sample.frameCount = 512;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;
  sample.attack = 64;
  sample.envelopeShape = 128;
  for (int channels : {1, 2}) for (int mode : {2, 4}) for (int filter : {0, 1}) {
    sample.channels = channels;
    sample.filterEnabled = filter;
    sample.filterCharacter = 1;
    SampleVoice voice;
    voice.init(48000);
    voice.configure(&sample, 0, 1, 100, 0, 255, mode, 2000, 80);
    voice.noteOn();
    std::vector<float> output(2048 * 2);
    voice.render(output.data(), 2048);
    for (int i = 0; i < 2048; ++i) CHECK(output[2 * i] == output[2 * i + 1]);
  }
}

TEST_CASE("SampleVoice start and end delimit playback") {
  int16_t pcm[64];
  for (int i = 0; i < 64; ++i) pcm[i] = 12000;

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 64;
  sample.channels = 1;
  sample.data = pcm;
  sample.start = 64;
  sample.end = 128;
  sample.loopMode = 1;
  sample.sustain = 255;

  SampleVoice voice;
  float output[128 * 2];
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance);
  voice.noteOn();
  voice.render(output, 128);
  // The exhaustion kill arms a short de-click tail; render until it drains.
  for (int i = 0; i < 8 && voice.active(); ++i) voice.render(output, 128);
  CHECK_FALSE(voice.active());
}

TEST_CASE("Sample modulation exposes all sample parameter destinations") {
  CHECK(instrumentModDestinationMax(InstrumentType::Sample) == 53);
  CHECK(std::strcmp(instrumentModDestinationName(InstrumentType::Sample, 3), "Start") == 0);
  CHECK(std::strcmp(instrumentModDestinationName(InstrumentType::Sample, 4), "End") == 0);
  CHECK(std::strcmp(instrumentModDestinationName(InstrumentType::Sample, 5), "Speed") == 0);
  CHECK(std::strcmp(instrumentModDestinationName(InstrumentType::Sample, 6), "Loop") == 0);
  CHECK(std::strcmp(instrumentModDestinationName(InstrumentType::Sample, 7), "Cutoff") == 0);
  CHECK(std::strcmp(instrumentModDestinationName(InstrumentType::Sample, 8), "Reso") == 0);
}

TEST_CASE("SampleVoice loops and grain time keeps rendering") {
  int16_t pcm[64];
  for (int i = 0; i < 64; ++i) pcm[i] = i * 400 - 12000;
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 64;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.loopMode = 1;
  sample.sustain = 255;

  SampleVoice voice;
  float output[256 * 2];
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 1200.0f, sample.start, sample.end, sample.loopMode,
                  sample.filterCutoffHz, sample.filterResonance);
  voice.noteOn();
  voice.render(output, 256);
  CHECK(voice.active());
  for (float value : output) CHECK(std::isfinite(value));
}

TEST_CASE("SampleVoice grain windows match the sine-squared reference across output rates") {
  int16_t pcm[64];
  for (auto& value : pcm) value = 16384;
  InstrumentSample sample{};
  sample.sampleRate = 44100;
  sample.frameCount = 64;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;
  for (int rate : {32000, 44100, 48000, 96000}) {
    SampleVoice voice;
    voice.init((float)rate);
    voice.configure(&sample, 137.0f, 0.8f, 150.0f, 0, 255, 1, 20000, 0);
    voice.noteOn();
    const int size = (int)(rate * 0.040f);
    const int ramp = (int)(rate * 0.002f);
    std::vector<float> output(size * 6);
    voice.render(output.data(), size * 3);
    for (int i = 0; i < size * 3; ++i) {
      const float a = sinf(3.14159265f * ((float)((i + size / 2) % size) / (size - 1)));
      const float b = sinf(3.14159265f * ((float)(i % size) / (size - 1)));
      const float fade = i < ramp ? (float)(i + 1) / ramp : 1.0f;
      const float expected = (a * a + b * b) * 0.4f * fade;
      CHECK(std::fabs(output[i * 2] - expected) < 0.000001f);
      CHECK(output[i * 2] == output[i * 2 + 1]);
    }
  }
}

TEST_CASE("SampleVoice plain block path matches general rendering through note and filter changes") {
  std::vector<int16_t> pcm(32768);
  for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = (int16_t)(sinf(i * 0.071f) * 24000.0f);
  for (int channels : {1, 2}) {
    InstrumentSample sample{};
    sample.sampleRate = 44100;
    sample.frameCount = (uint32_t)pcm.size() / channels;
    sample.channels = channels;
    sample.data = pcm.data();
    sample.end = 255;
    sample.sustain = 255;
    sample.release = 10;
    sample.filterCharacter = 1;
    SampleVoice plain, general;
    plain.init(48000.0f);
    general.init(48000.0f);
    auto configure = [&] {
      plain.configure(&sample, 137.0f, 0.8f, 100, 0, 255, 1, 4200, 80);
      // An enabled crossfade selects the general path. This long sample
      // never approaches the seam during the comparison.
      general.configure(&sample, 137.0f, 0.8f, 100, 0, 255, 2, 4200, 80);
    };
    configure();
    plain.noteOn(); general.noteOn();
    for (int block = 0; block < 16; ++block) {
      if (block == 2 || block == 6) { sample.filterEnabled = 1; configure(); }
      if (block == 4) { sample.filterEnabled = 0; configure(); }
      if (block == 7) { sample.filterCharacter = 0; configure(); }
      if (block == 8 || block == 12) { plain.noteOff(); general.noteOff(); }
      if (block == 10) {
        sample.attack = 12; sample.sustain = 171; configure();
        plain.noteOn(); general.noteOn();
      }
      float a[256 * 2], b[256 * 2];
      plain.render(a, 256); general.render(b, 256);
      for (int i = 0; i < 512; ++i) CHECK(a[i] == b[i]);
      CHECK(plain.active() == general.active());
      CHECK(plain.playbackFrame() == general.playbackFrame());
    }
  }
}



TEST_CASE("SampleVoice Off uses Start/End and sliced notes use even windows") {
  int16_t pcm[32];
  for (int i = 0; i < 32; ++i) pcm[i] = static_cast<int16_t>(i * 1000);

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 32;
  sample.channels = 1;
  sample.data = pcm;
  sample.start = 64;
  sample.end = 128;
  sample.sustain = 255;
  sample.filterCutoffHz = 20000;

  SampleVoice voice;
  float output[8];
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance);
  voice.noteOn();
  CHECK(voice.playbackFrame() == (uint32_t)sample.start * 31 / 255);
  voice.render(output, 4);

  // Slices divide the Start/End loop region (frames [7,16) here), not the
  // whole sample: 9 frames / 4 slices -> windows [7,9) [9,11) [11,13) [13,16).
  voice.configure(&sample, 1200.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 4, 1);
  voice.noteOn();
  CHECK(voice.playbackFrame() == 9);
  voice.render(output, 4);

  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 4, 0);
  voice.noteOn();
  CHECK(voice.playbackFrame() == 7);
  voice.render(output, 4);

  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 4, 3);
  voice.noteOn();
  CHECK(voice.playbackFrame() == 13);
  voice.render(output, 4);

  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 4, 9);
  voice.noteOn();
  CHECK(voice.playbackFrame() == 13);
  voice.render(output, 4);
}

TEST_CASE("Sample loader accepts unsigned PCM8 WAV") {
  const char* path = "build/tests/test_pcm8.wav";
  FILE* file = fopen(path, "wb");
  REQUIRE(file != nullptr);
  fwrite("RIFF", 1, 4, file); writeU32(file, 40);
  fwrite("WAVEfmt ", 1, 8, file); writeU32(file, 16);
  writeU16(file, 1); writeU16(file, 1); writeU32(file, 8000);
  writeU32(file, 8000); writeU16(file, 1); writeU16(file, 8);
  fwrite("data", 1, 4, file); writeU32(file, 4);
  const uint8_t pcm[] = {0, 64, 128, 255};
  fwrite(pcm, 1, sizeof(pcm), file);
  fclose(file);

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  char error[64];
  CHECK(sampleLoadWav16(path, &sample, error, sizeof(error)) == 0);
  REQUIRE(sample.data != nullptr);
  CHECK(sample.frameCount == 4);
  CHECK(sample.data[0] == -32768);
  CHECK(sample.data[2] == 0);
  CHECK(sample.data[3] == 32512);
  free(sample.data);
  remove(path);
}

TEST_CASE("Sample loader accepts signed PCM24 WAV") {
  const char* path = "build/tests/test_pcm24.wav";
  FILE* file = fopen(path, "wb");
  REQUIRE(file != nullptr);
  fwrite("RIFF", 1, 4, file); writeU32(file, 48);
  fwrite("WAVEfmt ", 1, 8, file); writeU32(file, 16);
  writeU16(file, 1); writeU16(file, 1); writeU32(file, 8000);
  writeU32(file, 24000); writeU16(file, 3); writeU16(file, 24);
  fwrite("data", 1, 4, file); writeU32(file, 12);
  // Little-endian 24-bit frames: -8388608, 8388607, 0, 4194304
  const uint8_t pcm[] = {
    0x00, 0x00, 0x80, 0xFF, 0xFF, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40,
  };
  fwrite(pcm, 1, sizeof(pcm), file);
  fclose(file);

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  char error[64];
  CHECK(sampleLoadWav16(path, &sample, error, sizeof(error)) == 0);
  REQUIRE(sample.data != nullptr);
  CHECK(sample.frameCount == 4);
  CHECK(sample.data[0] == -32768);
  CHECK(sample.data[1] == 32767);
  CHECK(sample.data[2] == 0);
  CHECK(sample.data[3] == 16384);
  free(sample.data);
  remove(path);
}

TEST_CASE("Sample loader accepts signed PCM32 WAV") {
  const char* path = "build/tests/test_pcm32.wav";
  FILE* file = fopen(path, "wb");
  REQUIRE(file != nullptr);
  fwrite("RIFF", 1, 4, file); writeU32(file, 56);
  fwrite("WAVEfmt ", 1, 8, file); writeU32(file, 16);
  writeU16(file, 1); writeU16(file, 1); writeU32(file, 8000);
  writeU32(file, 32000); writeU16(file, 4); writeU16(file, 32);
  fwrite("data", 1, 4, file); writeU32(file, 16);
  writeU32(file, 0x80000000u);
  writeU32(file, 0x7FFFFFFFu);
  writeU32(file, 0);
  writeU32(file, 0x40000000u);
  fclose(file);

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  char error[64];
  CHECK(sampleLoadWav16(path, &sample, error, sizeof(error)) == 0);
  REQUIRE(sample.data != nullptr);
  CHECK(sample.frameCount == 4);
  CHECK(sample.data[0] == -32768);
  CHECK(sample.data[1] == 32767);
  CHECK(sample.data[2] == 0);
  CHECK(sample.data[3] == 16384);
  free(sample.data);
  remove(path);
}

TEST_CASE("Sample loader accepts IEEE float32 WAV") {
  const char* path = "build/tests/test_float32.wav";
  FILE* file = fopen(path, "wb");
  REQUIRE(file != nullptr);
  fwrite("RIFF", 1, 4, file); writeU32(file, 56);
  fwrite("WAVEfmt ", 1, 8, file); writeU32(file, 16);
  writeU16(file, 3); writeU16(file, 1); writeU32(file, 8000);
  writeU32(file, 32000); writeU16(file, 4); writeU16(file, 32);
  fwrite("data", 1, 4, file); writeU32(file, 16);
  const float samples[] = {-1.0f, 1.0f, 0.0f, 0.5f};
  fwrite(samples, sizeof(float), 4, file);
  fclose(file);

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  char error[64];
  CHECK(sampleLoadWav16(path, &sample, error, sizeof(error)) == 0);
  REQUIRE(sample.data != nullptr);
  CHECK(sample.frameCount == 4);
  CHECK(sample.data[0] == -32767);
  CHECK(sample.data[1] == 32767);
  CHECK(sample.data[2] == 0);
  CHECK(sample.data[3] == 16384);
  free(sample.data);
  remove(path);
}

TEST_CASE("Sample loader accepts WAVE_FORMAT_EXTENSIBLE PCM WAV") {
  const char* path = "build/tests/test_extensible_pcm.wav";
  FILE* file = fopen(path, "wb");
  REQUIRE(file != nullptr);
  fwrite("RIFF", 1, 4, file); writeU32(file, 68);
  fwrite("WAVEfmt ", 1, 8, file); writeU32(file, 40);
  writeU16(file, 0xFFFE); writeU16(file, 1); writeU32(file, 8000);
  writeU32(file, 16000); writeU16(file, 2); writeU16(file, 16);
  writeU16(file, 22); writeU16(file, 16); writeU32(file, 1);
  writeU16(file, 1); writeU16(file, 0);
  const uint8_t guidTail[] = {0x00, 0x00, 0x10, 0x00, 0x80, 0x00,
                              0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
  fwrite(guidTail, 1, sizeof(guidTail), file);
  fwrite("data", 1, 4, file); writeU32(file, 4);
  writeU16(file, 0x8000); writeU16(file, 0x7FFF);
  fclose(file);

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  char error[64];
  CHECK(sampleLoadWav16(path, &sample, error, sizeof(error)) == 0);
  REQUIRE(sample.data != nullptr);
  CHECK(sample.frameCount == 2);
  CHECK(sample.data[0] == -32768);
  CHECK(sample.data[1] == 32767);
  free(sample.data);
  remove(path);
}

TEST_CASE("SampleVoice stretch mode 0 keeps plain playback behavior") {
  int16_t pcm[64];
  for (int i = 0; i < 64; ++i) pcm[i] = (int16_t)(i * 500);

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 64;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  float output[128 * 2];
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 0, 0, 0, 50.0f);
  voice.noteOn();
  voice.render(output, 128);
  CHECK(std::fabs(output[0] - pcm[0] / 32768.0f) < 0.01f);
  // One-shot: 64 source frames at 1:1 rate, so the voice must stop. The
  // exhaustion kill arms a short de-click tail; render until it drains.
  for (int i = 0; i < 8 && voice.active(); ++i) voice.render(output, 128);
  CHECK_FALSE(voice.active());
}

TEST_CASE("SampleVoice stretch renders for the musical division duration") {
  int16_t pcm[48000];
  for (int i = 0; i < 48000; ++i) {
    pcm[i] = (int16_t)(std::sin(2.0 * M_PI * 440.0 * i / 48000.0) * 24000.0);
  }

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 48000;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  std::vector<float> output(256 * 2);
  voice.init(48000.0f);
  // 1 bar (96 ticks) at tickRate 50 = 1.92 s target for a 1.0 s source.
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 0, 0, 3, 50.0f);
  voice.noteOn();

  size_t frames = 0;
  bool finite = true;
  for (int iteration = 0; iteration < 4096; ++iteration) {
    if (!voice.active()) break;
    voice.render(output.data(), 256);
    for (float value : output) {
      if (!std::isfinite(value)) finite = false;
    }
    frames += 256;
  }
  CHECK(finite);
  // Target 1.92 s = 92160 frames; the priming seek shortens the note
  // (measured ~87000 frames at the voice level).
  CHECK(frames > 80000);
  CHECK(frames < 98000);
}

TEST_CASE("SampleVoice stretch follows tempo change mid-note") {
  int16_t pcm[48000];
  for (int i = 0; i < 48000; ++i) {
    pcm[i] = (int16_t)(std::sin(2.0 * M_PI * 440.0 * i / 48000.0) * 24000.0);
  }

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 48000;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  std::vector<float> output(256 * 2);
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 0, 0, 3, 50.0f);
  voice.noteOn();

  for (int i = 0; i < 180; ++i) voice.render(output.data(), 256);
  // Double the tempo: the remaining duration halves.
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 0, 0, 3, 100.0f);
  CHECK(voice.active());

  size_t frames = 180 * 256;
  for (int iteration = 0; iteration < 4096; ++iteration) {
    if (!voice.active()) break;
    voice.render(output.data(), 256);
    frames += 256;
  }
  // Well under the 1.92 s (92160 frames) the original tempo would need
  // (measured ~69000 frames).
  CHECK(frames < 75000);
}

TEST_CASE("SampleVoice stretch with slices falls back to plain path") {
  int16_t pcm[64];
  for (int i = 0; i < 64; ++i) pcm[i] = (int16_t)(i * 500);

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 64;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  float output[8];
  voice.init(48000.0f);
  // Stretch mode set but slices active: the plain path must win.
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 4, 0, 3, 50.0f);
  voice.noteOn();
  voice.render(output, 4);
  CHECK(std::fabs(output[0] - pcm[0] / 32768.0f) < 0.01f);
}

TEST_CASE("SampleVoice stretch kill stops output") {
  int16_t pcm[48000];
  for (int i = 0; i < 48000; ++i) {
    pcm[i] = (int16_t)(std::sin(2.0 * M_PI * 440.0 * i / 48000.0) * 24000.0);
  }

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 48000;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  std::vector<float> output(256 * 2);
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 1,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 0, 0, 3, 50.0f);
  voice.noteOn();
  // The stretcher primes silently for its first blocks (cold start fades in
  // naturally); render until the note is clearly audible before killing so
  // the de-click tail has a non-zero last output to fade from.
  for (int i = 0; i < 40; ++i) voice.render(output.data(), 256);
  CHECK(voice.active());

  // kill() arms a short de-click tail instead of hard-cutting: the tail
  // renders and drains before the voice goes inactive.
  voice.kill();
  CHECK(voice.active());
  voice.render(output.data(), 256);
  CHECK_FALSE(voice.active());
  voice.render(output.data(), 256);
  for (float value : output) CHECK(value == 0.0f);
}

TEST_CASE("SampleVoice stretch retrigger restarts the playhead") {
  // Tracks are monophonic: a new note must kill the previous stretched
  // playhead and restart from the top of the source window, so every note
  // keeps its full stretch length.
  int16_t pcm[48000];
  for (int i = 0; i < 48000; ++i) {
    pcm[i] = (int16_t)(std::sin(2.0 * M_PI * 440.0 * i / 48000.0) * 24000.0);
  }

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 48000;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  std::vector<float> output(256 * 2);
  voice.init(48000.0f);
  // 1 bar (96 ticks) at tickRate 50 = 1.92 s target for a 1.0 s source.
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 0, 0, 3, 50.0f);
  voice.noteOn();

  // Play most of the stretched note (target 92160 frames).
  for (int i = 0; i < 300; ++i) voice.render(output.data(), 256);
  CHECK(voice.active());

  // Retrigger: the playhead must restart from the top of the window, so the
  // note lasts a full stretch length again from this point.
  voice.noteOn();
  CHECK(voice.active());

  size_t frames = 0;
  for (int iteration = 0; iteration < 4096; ++iteration) {
    if (!voice.active()) break;
    voice.render(output.data(), 256);
    frames += 256;
  }
  // The retriggered note must run for roughly its full stretched duration
  // (~87000 frames measured at the voice level), NOT the ~12000 frames that
  // remained of the old playhead if the retrigger were swallowed.
  CHECK(frames > 60000);
}

TEST_CASE("Sample marker-to-frame helpers match the playback mapping") {
  // Empty sample: both helpers return 0
  CHECK(sampleMarkerToStartFrame(0, 128) == 0);
  CHECK(sampleMarkerToEndFrame(0, 128) == 0);

  // Single-frame sample: start maps to 0, end 255 covers the frame
  CHECK(sampleMarkerToStartFrame(1, 0) == 0);
  CHECK(sampleMarkerToStartFrame(1, 255) == 0);
  CHECK(sampleMarkerToEndFrame(1, 255) == 1);
  CHECK(sampleMarkerToEndFrame(1, 0) == 0);

  // Known mapping: 256 frames, start 128 -> frame 128 (start * 255 / 255)
  CHECK(sampleMarkerToStartFrame(256, 128) == 128);
  // end 127 -> frame 128 (half the sample), end 255 -> frameCount
  CHECK(sampleMarkerToEndFrame(256, 127) == 128);
  CHECK(sampleMarkerToEndFrame(256, 255) == 256);

  // Monotonicity across the full marker range on a large sample
  uint32_t frameCount = 100000;
  uint32_t previousStart = 0;
  uint32_t previousEnd = 0;
  for (int marker = 0; marker <= 255; ++marker) {
    uint32_t s = sampleMarkerToStartFrame(frameCount, (uint8_t)marker);
    uint32_t e = sampleMarkerToEndFrame(frameCount, (uint8_t)marker);
    CHECK(s >= previousStart);
    CHECK(e >= previousEnd);
    CHECK(s < frameCount);
    CHECK(e <= frameCount);
    previousStart = s;
    previousEnd = e;
  }
}

// --- Phase 1: generalized EQUAL mode + slice bounds editing --------------

// Fixture: a silent sample whose loop region covers [start, end). The
// helpers never touch sample->data, so playback tests set it separately.
static InstrumentSample makeSliceSample(uint32_t frameCount, uint8_t start, uint8_t end) {
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = frameCount;
  sample.channels = 1;
  sample.start = start;
  sample.end = end;
  return sample;
}







TEST_CASE("Mode switches follow the universal editing model") {
  InstrumentSample sample = makeSliceSample(256, 0, 255);

  // EQUAL -> LAZY clears the bounds.
  sampleSliceInitEven(&sample, sliceModeEqual, 4);
  sampleSliceInitLazy(&sample);
  CHECK(sample.sliceBounds[0] == 0);
  CHECK(sample.sliceBounds[2] == 0);
  CHECK(sampleDecodeSliceMode(sample.slice) == sliceModeLazy);

  // LAZY -> EQUAL re-divides evenly (LAZY chops are discarded).
  uint8_t count = sampleSliceInitEven(&sample, sliceModeEqual, 4);
  CHECK(count == 4);
  CHECK(sample.sliceBounds[1] == 64);
  CHECK(sample.sliceBounds[3] == 192);

  // Editing operations keep the mode sticky: nudge/split/delete re-encode
  // the same mode, only the count changes.
  sampleSliceNudge(&sample, 1, 3);
  CHECK(sampleDecodeSliceMode(sample.slice) == sliceModeEqual);
  sampleSliceSplit(&sample, 0);
  CHECK(sampleDecodeSliceMode(sample.slice) == sliceModeEqual);
  sampleSliceDelete(&sample, 0);
  CHECK(sampleDecodeSliceMode(sample.slice) == sliceModeEqual);

  // Switching to Off keeps the bounds in memory.
  sampleSliceInitEven(&sample, sliceModeEqual, 4);
  CHECK(sample.sliceBounds[1] == 64);
  sample.slice = 0;
  CHECK(sample.sliceBounds[1] == 64);
  // ...and switching back re-divides (the sentinel lost the old bounds'
  // custom edits, so the initializer runs again).
  sampleSliceInitEven(&sample, sliceModeEqual, 4);
  CHECK(sample.sliceBounds[1] == 64);
}


TEST_CASE("Sample slice bound editing and framing") {
  SUBCASE("sampleNormalizeSlice accepts counts 1..64 and rejects 0 and overflow") {
    CHECK(sampleNormalizeSlice(0) == 0);
    CHECK(sampleNormalizeSlice(1) == 1);
    CHECK(sampleNormalizeSlice(2) == 2);
    CHECK(sampleNormalizeSlice(3) == 3);
    CHECK(sampleNormalizeSlice(4) == 4);
    CHECK(sampleNormalizeSlice(6) == 6);
    CHECK(sampleNormalizeSlice(8) == 8);
    CHECK(sampleNormalizeSlice(16) == 16);
    CHECK(sampleNormalizeSlice(32) == 32);
    CHECK(sampleNormalizeSlice(64) == 64);
    CHECK(sampleNormalizeSlice(65) == 0);
    CHECK(sampleNormalizeSlice(255) == 0);
  }

  SUBCASE("sampleSliceFrames splits the whole sample evenly and clamps extras") {
    const uint8_t counts[] = {2, 4, 8, 16, 32};
    for (uint8_t count : counts) {
      uint32_t previousEnd = 0;
      for (uint8_t index = 0; index < count; ++index) {
        uint32_t start = 0;
        uint32_t end = 0;
        sampleSliceFrames(256, count, index, &start, &end);
        CHECK(start == previousEnd);
        CHECK(end == (uint32_t)(index + 1) * 256 / count);
        CHECK(end > start);
        previousEnd = end;
      }
      CHECK(previousEnd == 256);
      uint32_t start = 0;
      uint32_t end = 0;
      sampleSliceFrames(256, count, 255, &start, &end);
      CHECK(start == (uint32_t)(count - 1) * 256 / count);
      CHECK(end == 256);
    }
  }

  SUBCASE("sampleSliceInitEven divides the loop region evenly for any count") {
    // Full-sample loop (start 0, end 255) on 256 frames: bounds at i*256/N.
    InstrumentSample sample = makeSliceSample(256, 0, 255);

    uint8_t count = sampleSliceInitEven(&sample, sliceModeEqual, 3);
    CHECK(count == 3);
    CHECK(sample.slice == sampleEncodeSlice(sliceModeEqual, 3));
    CHECK(sample.sliceBounds[0] == 0);
    CHECK(sample.sliceBounds[1] == 85);
    CHECK(sample.sliceBounds[2] == 170);

    count = sampleSliceInitEven(&sample, sliceModeEqual, 5);
    CHECK(count == 5);
    CHECK(sample.sliceBounds[0] == 0);
    CHECK(sample.sliceBounds[1] == 51);
    CHECK(sample.sliceBounds[2] == 102);
    CHECK(sample.sliceBounds[3] == 153);
    CHECK(sample.sliceBounds[4] == 204);

    count = sampleSliceInitEven(&sample, sliceModeEqual, 64);
    CHECK(count == 64);
    CHECK(sample.sliceBounds[63] == 252);
    CHECK(sample.slice == sampleEncodeSlice(sliceModeEqual, 64));

    // Counts clamp into 1..64.
    count = sampleSliceInitEven(&sample, sliceModeEqual, 0);
    CHECK(count == 1);
    count = sampleSliceInitEven(&sample, sliceModeEqual, 200);
    CHECK(count == 64);

    // AUTO uses the same even division as its Phase 1 placeholder.
    count = sampleSliceInitEven(&sample, sliceModeAuto, 4);
    CHECK(count == 4);
    CHECK(sample.slice == sampleEncodeSlice(sliceModeAuto, 4));
    CHECK(sample.sliceBounds[2] == 128);

    // The loop region follows the Start/End markers: markers 64/128 on 256
    // frames map to frames 64 and 128, so N=4 divides [64, 128).
    InstrumentSample windowed = makeSliceSample(256, 64, 128);
    count = sampleSliceInitEven(&windowed, sliceModeEqual, 4);
    CHECK(count == 4);
    CHECK(windowed.sliceBounds[0] == 64);
    CHECK(windowed.sliceBounds[1] == 80);
    CHECK(windowed.sliceBounds[2] == 96);
    CHECK(windowed.sliceBounds[3] == 112);
  }

  SUBCASE("sampleSliceInitLazy clears bounds and keeps one whole-loop slice") {
    InstrumentSample sample = makeSliceSample(256, 0, 255);
    sampleSliceInitEven(&sample, sliceModeEqual, 4);
    CHECK(sample.sliceBounds[3] == 192);

    uint8_t count = sampleSliceInitLazy(&sample);
    CHECK(count == 1);
    CHECK(sample.slice == sampleEncodeSlice(sliceModeLazy, 1));
    CHECK(sample.sliceBounds[0] == 0);
    CHECK(sample.sliceBounds[1] == 0);
    CHECK(sample.sliceBounds[3] == 0);
  }

  SUBCASE("sampleSliceBoundCount reports the sentinel count per mode") {
    InstrumentSample sample = makeSliceSample(256, 0, 255);
    CHECK(sampleSliceBoundCount(&sample) == 0);

    sampleSliceInitEven(&sample, sliceModeEqual, 7);
    CHECK(sampleSliceBoundCount(&sample) == 7);

    sampleSliceInitEven(&sample, sliceModeAuto, 9);
    CHECK(sampleSliceBoundCount(&sample) == 9);

    sampleSliceInitLazy(&sample);
    CHECK(sampleSliceBoundCount(&sample) == 1);

    sample.slice = 0;
    CHECK(sampleSliceBoundCount(&sample) == 0);
  }

  SUBCASE("sampleSliceNudge moves one bound and keeps the mode sticky") {
    InstrumentSample sample = makeSliceSample(256, 0, 255);
    sampleSliceInitEven(&sample, sliceModeEqual, 4);

    // Slice 1 starts at 64; +5 moves only that bound.
    int32_t frame = sampleSliceNudge(&sample, 1, 5);
    CHECK(frame == 69);
    CHECK(sample.sliceBounds[1] == 69);
    CHECK(sample.sliceBounds[0] == 0);
    CHECK(sample.sliceBounds[2] == 128);
    CHECK(sample.sliceBounds[3] == 192);
    CHECK(sample.slice == sampleEncodeSlice(sliceModeEqual, 4));

    // A bound cannot cross its neighbours: clamps to the next bound.
    frame = sampleSliceNudge(&sample, 1, 1000);
    CHECK(frame == 128);
    CHECK(sample.sliceBounds[1] == 128);

    // Clamps to the previous bound (0 for the first slice); a nudge that
    // leaves the bound unchanged reports -1.
    CHECK(sampleSliceNudge(&sample, 0, -50) == -1);
    CHECK(sample.sliceBounds[0] == 0);

    // The last slice's right edge is the loop end.
    frame = sampleSliceNudge(&sample, 3, 1000);
    CHECK(frame == 256);

    // Out-of-range and unsliced inputs fail.
    CHECK(sampleSliceNudge(&sample, 4, 1) == -1);
    sample.slice = 0;
    CHECK(sampleSliceNudge(&sample, 0, 1) == -1);
  }

  SUBCASE("sampleSliceSplit inserts the midpoint bound and returns the right half") {
    InstrumentSample sample = makeSliceSample(256, 0, 255);
    sampleSliceInitEven(&sample, sliceModeEqual, 2);

    // Split slice 0 ([0,128)) at 64: count 3, current becomes slice 1.
    int newSlice = sampleSliceSplit(&sample, 0);
    CHECK(newSlice == 1);
    CHECK(sampleSliceBoundCount(&sample) == 3);
    CHECK(sample.sliceBounds[0] == 0);
    CHECK(sample.sliceBounds[1] == 64);
    CHECK(sample.sliceBounds[2] == 128);
    CHECK(sample.slice == sampleEncodeSlice(sliceModeEqual, 3));

    // Splitting the last slice uses the loop end as its right edge.
    newSlice = sampleSliceSplit(&sample, 2);
    CHECK(newSlice == 3);
    CHECK(sampleSliceBoundCount(&sample) == 4);
    CHECK(sample.sliceBounds[3] == 192);

    // A degenerate (empty) slice cannot be split: nudge slice 1's start to
    // the loop end minus one frame, leaving a single-frame slice.
    sampleSliceInitEven(&sample, sliceModeEqual, 2);
    CHECK(sampleSliceNudge(&sample, 1, 127) == 255);
    CHECK(sampleSliceSplit(&sample, 1) == -1);

    // Out-of-range and unsliced inputs fail.
    CHECK(sampleSliceSplit(&sample, 5) == -1);
    sample.slice = 0;
    CHECK(sampleSliceSplit(&sample, 0) == -1);
  }

  SUBCASE("sampleSliceDelete removes one bound and keeps the mode sticky") {
    InstrumentSample sample = makeSliceSample(256, 0, 255);
    sampleSliceInitEven(&sample, sliceModeEqual, 3);

    // Delete slice 1: bounds shift down, the caller lands on slice 0.
    int next = sampleSliceDelete(&sample, 1);
    CHECK(next == 0);
    CHECK(sampleSliceBoundCount(&sample) == 2);
    CHECK(sample.sliceBounds[0] == 0);
    CHECK(sample.sliceBounds[1] == 170);
    CHECK(sample.sliceBounds[2] == 0);
    CHECK(sample.slice == sampleEncodeSlice(sliceModeEqual, 2));

    // Deleting the first slice keeps the caller at 0.
    next = sampleSliceDelete(&sample, 0);
    CHECK(next == 0);
    CHECK(sampleSliceBoundCount(&sample) == 1);
    CHECK(sample.sliceBounds[0] == 170);

    // Deleting the last remaining slice turns the mode off but keeps the
    // bounds in memory (toggling back restores them).
    InstrumentSample windowed = makeSliceSample(256, 64, 128);
    sampleSliceInitEven(&windowed, sliceModeEqual, 1);
    CHECK(windowed.sliceBounds[0] == 64);
    next = sampleSliceDelete(&windowed, 0);
    CHECK(next == -1);
    CHECK(windowed.slice == 0);
    CHECK(windowed.sliceBounds[0] == 64);

    // Out-of-range and unsliced inputs fail.
    CHECK(sampleSliceDelete(&sample, 5) == -1);
    sample.slice = 0;
    CHECK(sampleSliceDelete(&sample, 0) == -1);
  }

  SUBCASE("sampleSliceInsertAtFrame inserts sorted and rejects duplicates") {
    InstrumentSample sample = makeSliceSample(256, 0, 255);
    sampleSliceInitEven(&sample, sliceModeEqual, 2);

    int at = sampleSliceInsertAtFrame(&sample, 64);
    CHECK(at == 1);
    CHECK(sampleSliceBoundCount(&sample) == 3);
    CHECK(sample.sliceBounds[1] == 64);
    CHECK(sample.sliceBounds[2] == 128);

    // Duplicate bounds are rejected.
    CHECK(sampleSliceInsertAtFrame(&sample, 64) == -1);
    CHECK(sampleSliceInsertAtFrame(&sample, 0) == -1);

    // Frames outside the loop region are rejected.
    CHECK(sampleSliceInsertAtFrame(&sample, 256) == -1);
    CHECK(sampleSliceInsertAtFrame(&sample, 999) == -1);

    // Insert before the first bound shifts it right.
    at = sampleSliceInsertAtFrame(&sample, 32);
    CHECK(at == 1);
    CHECK(sample.sliceBounds[0] == 0);
    CHECK(sample.sliceBounds[1] == 32);
    CHECK(sample.sliceBounds[2] == 64);

    sample.slice = 0;
    CHECK(sampleSliceInsertAtFrame(&sample, 32) == -1);
  }

  SUBCASE("sampleSliceStartFrame reads bounds and falls back for legacy samples") {
    InstrumentSample sample = makeSliceSample(256, 0, 255);

    // Legacy sample: sentinel 8, bounds all zero -> even division fallback.
    sample.slice = 8;
    CHECK(sampleSliceStartFrame(&sample, 0, sample.start, sample.end) == 0);
    CHECK(sampleSliceStartFrame(&sample, 3, sample.start, sample.end) == 96);
    CHECK(sampleSliceStartFrame(&sample, 8, sample.start, sample.end) == -1);

    // Populated bounds win over the fallback.
    sampleSliceInitEven(&sample, sliceModeEqual, 4);
    sampleSliceNudge(&sample, 2, 10);
    CHECK(sampleSliceStartFrame(&sample, 2, sample.start, sample.end) == 138);
    CHECK(sampleSliceStartFrame(&sample, 0, sample.start, sample.end) == 0);

    sample.slice = 0;
    CHECK(sampleSliceStartFrame(&sample, 0, sample.start, sample.end) == -1);
  }
}

TEST_CASE("SampleVoice plays stored slice bounds and legacy fallback identically") {
  int16_t pcm[32];
  for (int i = 0; i < 32; ++i) pcm[i] = static_cast<int16_t>(i * 1000);

  InstrumentSample sample = makeSliceSample(32, 0, 255);
  sample.data = pcm;
  sample.sustain = 255;
  sample.filterCutoffHz = 20000;

  SampleVoice voice;
  float output[8];
  voice.init(48000.0f);

  // Stored bounds: slice 1 of an even 4-way division starts at frame 8.
  sampleSliceInitEven(&sample, sliceModeEqual, 4);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 4, 1);
  voice.noteOn();
  CHECK(voice.playbackFrame() == 8);
  voice.render(output, 4);

  // A nudged bound moves the playback window: slice 1 now starts at 11.
  CHECK(sampleSliceNudge(&sample, 1, 3) == 11);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 4, 1);
  voice.noteOn();
  CHECK(voice.playbackFrame() == 11);
  voice.render(output, 4);

  // Legacy fallback: sentinel 8 with empty bounds divides the loop evenly
  // (slice 1 of 8 over 32 frames starts at frame 4).
  InstrumentSample legacy = makeSliceSample(32, 0, 255);
  legacy.data = pcm;
  legacy.sustain = 255;
  legacy.filterCutoffHz = 20000;
  legacy.slice = 8;
  voice.configure(&legacy, 0.0f, 1.0f, 100.0f, legacy.start, legacy.end, 0,
                  legacy.filterCutoffHz, legacy.filterResonance, -1, -1, -1, -1, -1, 8, 1);
  voice.noteOn();
  CHECK(voice.playbackFrame() == 4);
  voice.render(output, 4);

  // LAZY slices map chromatically like EQUAL/AUTO: with bounds present the
  // caller passes the decoded count and the voice plays the selected window.
  // Drain the previous note (its exhaustion kill arms a short de-click
  // tail) so this retrigger starts fresh from silence.
  for (int i = 0; i < 64 && voice.active(); ++i) voice.render(output, 4);
  InstrumentSample lazy = makeSliceSample(32, 0, 255);
  lazy.data = pcm;
  lazy.sustain = 255;
  lazy.filterCutoffHz = 20000;
  sampleSliceInitLazy(&lazy);
  CHECK(sampleActsAsSliced(&lazy) == 1);
  // Slice 1 of 1 starts at frame 0 (single hand-placed slice covers all).
  voice.configure(&lazy, 0.0f, 1.0f, 100.0f, lazy.start, lazy.end, 0,
                  lazy.filterCutoffHz, lazy.filterResonance, -1, -1, -1, -1, -1, 1, 1);
  voice.noteOn();
  voice.render(output, 4);
  CHECK(std::fabs(output[0] - pcm[0] / 32768.0f) < 0.01f);

  // sliceBypass (kStartPhraseRowFull) still forces the whole region: the
  // caller passes sliceCount 0 and the voice plays the full sample.
  voice.configure(&lazy, 0.0f, 1.0f, 100.0f, lazy.start, lazy.end, 0,
                  lazy.filterCutoffHz, lazy.filterResonance, -1, -1, -1, -1, -1, 0, 0);
  voice.noteOn();
  voice.render(output, 4);
  CHECK(std::fabs(output[0] - pcm[0] / 32768.0f) < 0.01f);
}

TEST_CASE("reverse playback interpolates without mirroring the fraction") {
  // A low-rate sample (step < 1) played backwards must interpolate toward
  // frame + 1 like forward playback. Mirroring the fraction toward frame - 1
  // zigzags around every integer frame crossing and buzzes.
  int16_t pcm[64];
  for (int i = 0; i < 64; ++i) pcm[i] = (int16_t)(i * 512); // ramp: value i/64

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  // 24 kHz source at a 48 kHz output puts the plain path at step 0.5
  // (speedPercent stays 100 so the granular path does not engage).
  sample.sampleRate = 24000;
  sample.frameCount = 64;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255; // full window: marker 255 maps to frameCount
  sample.sustain = 255;

  SampleVoice voice;
  float output[32 * 2];
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1,
                  -1, -1, 0, 0, 0, 50.0f, 0, 1);
  voice.noteOn();
  voice.render(output, 32);

  // The descending cursor starts at frame 63 and moves -0.5 per frame:
  // 63, 62.5, 62, 61.5, ... Correct interpolation glides down the ramp
  // (0.5 ramp-LSB per frame). The mirrored-fraction bug reads 63, 61.5,
  // 62, 60.5 ... and jumps ~1.5 ramp-LSB every other frame.
  double maxJump = 0.0;
  for (int i = 1; i < 32; ++i) {
    const double jump = std::fabs((double)output[i * 2] - (double)output[(i - 1) * 2]);
    if (jump > maxJump) maxJump = jump;
  }
  // 0.5 ramp-LSB = 0.0078 normalized; the bug jumps 0.023.
  CHECK(maxJump < 0.015);
  // output[2*i] is output frame i; the cursor sits at 63 - 0.5*i. The
  // always-on 2 ms de-click ramp scales the first 96 output frames (frame i
  // gets weight (i+1)/96), so compare against the ramped ideal.
  auto rampWeight = [](int frame) {
    return frame < 96 ? (float)(frame + 1) / 96.0f : 1.0f;
  };
  CHECK(std::fabs(output[0] - 63.0f / 64.0f * rampWeight(0)) < 0.001f);
  CHECK(std::fabs(output[2] - 62.5f / 64.0f * rampWeight(1)) < 0.001f);
  CHECK(std::fabs(output[4] - 62.0f / 64.0f * 3.0f / 96.0f) < 0.001f);
  CHECK(std::fabs(output[8] - 61.0f / 64.0f * 5.0f / 96.0f) < 0.001f);
}

// --- Loop X-fade (engine side; SPL 04/05 wiring is covered in PR3) -----------
// The crossfade replaces the hard wrap: over the last 25% of the loop
// window the outgoing pass (still reading toward the seam) mixes with the
// incoming pass (already reading from the wrap target). The fixture ramp
// (data[i] = i) is the worst case: the seam material jumps ~8000 LSB.

// Builds a voice on a ramp sample with a loop window [loopStartFrame, 8820)
// and renders `ticks` ticks of 882 frames, returning the interleaved output.
static std::vector<float> renderXfadeVoice(InstrumentSample* sample,
                                           uint8_t loopMode, uint8_t xfade,
                                           int ticks) {
  SampleVoice voice;
  std::vector<float> all;
  float output[882 * 2];
  voice.init(44100.0f);
  voice.configure(sample, 0.0f, 1.0f, sample->speedPercent, sample->start,
                  sample->end, loopMode, sample->filterCutoffHz,
                  sample->filterResonance, -1, -1, -1, -1, -1, 0, 0,
                  sample->stretchMode, 50.0f, 0, 0, sample->loopStart, xfade);
  voice.noteOn();
  for (int t = 0; t < ticks; ++t) {
    voice.render(output, 882);
    all.insert(all.end(), output, output + 882 * 2);
  }
  return all;
}

// Largest absolute difference between consecutive stereo samples (same
// channel, adjacent frames) across a whole capture - the click detector the
// de-click tests assert against.
static double maxJump(const std::vector<float>& all) {
  double jump = 0.0;
  for (size_t i = 2; i < all.size(); i += 2) {
    const double d = std::fabs((double)all[i] - (double)all[i - 2]);
    if (d > jump) jump = d;
  }
  return jump;
}

TEST_CASE("xfade forward loop removes the wrap discontinuity") {
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 44100;
  sample.frameCount = 8820;
  sample.channels = 1;
  sample.start = 0;
  sample.end = 255;
  sample.speedPercent = 100;
  sample.sustain = 255;
  sample.loopMode = 1;
  sample.loopStart = 0x40; // frame 2213
  std::vector<int16_t> data(8820);
  for (uint32_t i = 0; i < 8820; ++i) data[i] = (int16_t)(i % 32768);
  sample.data = data.data();

  // Hard wrap: the seam jumps (8819 - 2213) / 32768 = 0.2016 in one sample
  // (the wrap target is the loop start marker, not frame 0).
  const double hardJump = maxJump(renderXfadeVoice(&sample, 1, 0, 30));
  CHECK(hardJump > 0.15);

  // Crossfaded: the transition spreads over the 1651-frame window; the
  // worst single-sample jump is a small fraction of the hard cut.
  const double fadeJump = maxJump(renderXfadeVoice(&sample, 1, 1, 30));
  CHECK(fadeJump < 0.01);
  CHECK(fadeJump < hardJump);
}

TEST_CASE("xfade ping-pong removes the turn discontinuity") {
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 44100;
  sample.frameCount = 8820;
  sample.channels = 1;
  sample.start = 0;
  sample.end = 255;
  sample.speedPercent = 100;
  sample.sustain = 255;
  sample.loopMode = 3;
  sample.loopStart = 0x40;
  std::vector<int16_t> data(8820);
  for (uint32_t i = 0; i < 8820; ++i) data[i] = (int16_t)(i % 32768);
  sample.data = data.data();

  // On the ramp the ping-pong fold is naturally continuous (the material
  // mirrors at the turn), so the hard wrap barely jumps; the fade is a
  // safety mix for real-world material. Assert the fade stays small in
  // absolute terms on this worst-case uncorrelated fixture.
  const double fadeJump = maxJump(renderXfadeVoice(&sample, 3, 1, 40));
  CHECK(fadeJump < 0.01);
}

TEST_CASE("xfade disabled path is bit-identical to the hard wrap") {
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 44100;
  sample.frameCount = 8820;
  sample.channels = 1;
  sample.start = 0;
  sample.end = 255;
  sample.speedPercent = 100;
  sample.sustain = 255;
  sample.loopMode = 1;
  sample.loopStart = 0x40;
  std::vector<int16_t> data(8820);
  for (uint32_t i = 0; i < 8820; ++i) data[i] = (int16_t)(i % 32768);
  sample.data = data.data();

  // The fade must only alter output inside the window: before the fade
  // window opens (frame 7169 = 8820 - 1651) the xfade render is
  // bit-identical to the hard-wrap render; inside the window it differs.
  const std::vector<float> hard = renderXfadeVoice(&sample, 1, 0, 14);
  const std::vector<float> xfade = renderXfadeVoice(&sample, 1, 1, 14);
  REQUIRE(hard.size() == xfade.size());
  const size_t windowStart = 7169 * 2;
  for (size_t i = 0; i < windowStart; ++i) CHECK(hard[i] == xfade[i]);
  int diffs = 0;
  for (size_t i = windowStart; i < hard.size(); ++i) {
    if (hard[i] != xfade[i]) ++diffs;
  }
  CHECK(diffs > 0);
}

TEST_CASE("xfade is bypassed on the granular path") {
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 44100;
  sample.frameCount = 8820;
  sample.channels = 1;
  sample.start = 0;
  sample.end = 255;
  sample.sustain = 255;
  sample.loopMode = 1;
  sample.loopStart = 0x40;
  sample.speedPercent = 150; // granular
  std::vector<int16_t> data(8820);
  for (uint32_t i = 0; i < 8820; ++i) data[i] = (int16_t)(i % 32768);
  sample.data = data.data();

  // The granular path windows its own grains; SPL 04 must not change the
  // output there.
  const std::vector<float> plain = renderXfadeVoice(&sample, 1, 0, 14);
  const std::vector<float> xfade = renderXfadeVoice(&sample, 1, 1, 14);
  REQUIRE(plain.size() == xfade.size());
  for (size_t i = 0; i < plain.size(); ++i) CHECK(plain[i] == xfade[i]);
}

TEST_CASE("xfade is bypassed on the stretch path") {
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 44100;
  sample.frameCount = 8820;
  sample.channels = 1;
  sample.start = 0;
  sample.end = 255;
  sample.sustain = 255;
  sample.loopMode = 1;
  sample.loopStart = 0x40;
  sample.stretchMode = 1;
  std::vector<int16_t> data(8820);
  for (uint32_t i = 0; i < 8820; ++i) data[i] = (int16_t)(i % 32768);
  sample.data = data.data();

  // The stretch processor owns the read pointer; SPL 04 must not change
  // the output there.
  const std::vector<float> plain = renderXfadeVoice(&sample, 1, 0, 14);
  const std::vector<float> xfade = renderXfadeVoice(&sample, 1, 1, 14);
  REQUIRE(plain.size() == xfade.size());
  for (size_t i = 0; i < plain.size(); ++i) CHECK(plain[i] == xfade[i]);
}

TEST_CASE("xfade survives per-tick reconfigure") {
  // configure() runs every tick; reconfiguring with the same window must
  // not reset an in-flight fade (the fade completes and hands over).
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 44100;
  sample.frameCount = 8820;
  sample.channels = 1;
  sample.start = 0;
  sample.end = 255;
  sample.speedPercent = 100;
  sample.sustain = 255;
  sample.loopMode = 1;
  sample.loopStart = 0x40;
  std::vector<int16_t> data(8820);
  for (uint32_t i = 0; i < 8820; ++i) data[i] = (int16_t)(i % 32768);
  sample.data = data.data();

  SampleVoice voice;
  float output[882 * 2];
  voice.init(44100.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 1,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1,
                  -1, -1, 0, 0, 0, 50.0f, 0, 0, sample.loopStart, 1);
  voice.noteOn();
  // Play into the fade window (window = (8820-2213)/4 = 1651 frames, so
  // it starts at frame ~7169 = tick 7.4), reconfigure every tick.
  for (int t = 0; t < 30; ++t) {
    voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 1,
                    sample.filterCutoffHz, sample.filterResonance, -1, -1, -1,
                    -1, -1, 0, 0, 0, 50.0f, 0, 0, sample.loopStart, 1);
    voice.render(output, 882);
  }
  // The voice must still be looping (the fade completed and handed over
  // instead of being reset mid-flight).
  CHECK(voice.active());
}

TEST_CASE("retrigger after a loop crossfade starts from the last output") {
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 44100;
  sample.frameCount = 8820;
  sample.channels = 1;
  sample.end = 255;
  sample.speedPercent = 100;
  sample.sustain = 255;
  sample.loopMode = 2; // Loop X
  sample.loopStart = 0x40;
  std::vector<int16_t> data(8820);
  for (int i = 0; i < 8820; ++i) data[i] = (int16_t)i;
  sample.data = data.data();

  SampleVoice voice;
  float output[882 * 2];
  voice.init(44100.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 2,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1,
                  -1, -1, 0, 0, 0, 50.0f, 0, 0, sample.loopStart);
  voice.noteOn();
  for (int t = 0; t < 10; ++t) voice.render(output, 882);
  const float beforeRetrigger = output[2 * 881];

  voice.noteOn();
  voice.render(output, 1);
  CHECK(std::fabs(output[0] - beforeRetrigger) < 0.01f);
}

TEST_CASE("xfade derives from loop modes 3/4 without the xfade parameter") {
  // Modes 3 (Loop X) and 4 (Ping X) turn the crossfade on themselves: the
  // explicit xfade parameter stays 0. The wrap geometry matches the plain
  // modes 1/2.
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 44100;
  sample.frameCount = 8820;
  sample.channels = 1;
  sample.start = 0;
  sample.end = 255;
  sample.speedPercent = 100;
  sample.sustain = 255;
  sample.loopStart = 0x40; // frame 2213
  std::vector<int16_t> data(8820);
  for (uint32_t i = 0; i < 8820; ++i) data[i] = (int16_t)(i % 32768);
  sample.data = data.data();

  // Mode 2: the hard wrap jumps 0.2016 in one sample; the crossfade
  // spreads it over the 1651-frame window.
  sample.loopMode = 2;
  const double fadeJump2 = maxJump(renderXfadeVoice(&sample, 2, 0, 30));
  CHECK(fadeJump2 < 0.01);

  // Mode 4: both turn points are faded; on the ramp the fold is naturally
  // continuous, so the fade stays small in absolute terms.
  sample.loopMode = 4;
  const double fadeJump4 = maxJump(renderXfadeVoice(&sample, 4, 0, 40));
  CHECK(fadeJump4 < 0.01);
}

TEST_CASE("mode 2 descending hard-wraps like mode 1") {
  // Legacy Start > End windows reverse the playback direction. A descending
  // forward loop (mode 1 or 2) must hard-wrap: the phase-aligned incoming
  // pass would read past the sample data (the wrap target sits at the
  // region end). Only ping-pong (modes 3/4) arms a fade on the way down.
  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 44100;
  sample.frameCount = 8820;
  sample.channels = 1;
  sample.start = 200; // descending window: start marker above end marker
  sample.end = 40;
  sample.speedPercent = 100;
  sample.sustain = 255;
  sample.loopMode = 2;
  sample.loopStart = 0x40;
  std::vector<int16_t> data(8820);
  for (uint32_t i = 0; i < 8820; ++i) data[i] = (int16_t)(i % 32768);
  sample.data = data.data();

  // The descending pass must survive the wrap and keep looping: the voice
  // stays active and the cursor stays inside the sample.
  SampleVoice voice;
  float output[882 * 2];
  voice.init(44100.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 2,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1,
                  -1, -1, 0, 0, 0, 50.0f, 0, 0, sample.loopStart, 0);
  voice.noteOn();
  for (int t = 0; t < 4; ++t) voice.render(output, 882);
  CHECK(voice.active());
  const double frame = voice.playbackFrame();
  CHECK(frame >= 0.0);
  CHECK(frame < 8820.0);
}

TEST_CASE("De-click: initial trigger with a nonzero first sample ramps in") {
  // A fresh note whose first sample is far from zero must not click: the
  // 2 ms output ramp scales the first rendered frame down to ~1/96 of its
  // full level instead of jumping straight to full scale.
  int16_t pcm[512];
  for (int i = 0; i < 512; ++i) pcm[i] = 16000;

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 512;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  std::vector<float> output(96 * 2);
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance);
  voice.noteOn();
  voice.render(output.data(), 96);

  const float fullScale = pcm[0] / 32768.0f;
  // First frame: ramp blend 1/96 of the way from silence to the sample.
  CHECK(std::fabs(output[0] - fullScale / 96.0f) < 0.005f);
  // Last frame of the ramp window: essentially full scale.
  CHECK(std::fabs(output[2 * 95] - fullScale) < 0.02f);
  // No consecutive-sample jump anywhere in the capture may exceed the
  // full-scale step the ramp is smoothing.
  CHECK(maxJump(output) < fullScale);
}

TEST_CASE("De-click: retrigger mid-sound bridges from the previous output") {
  // A retrigger while the voice is sounding must not jump from the old
  // waveform to the new one at full level: the ramp starts from the last
  // rendered output, so the boundary frame stays continuous.
  int16_t pcm[512];
  for (int i = 0; i < 512; ++i) {
    pcm[i] = (int16_t)(std::sin(2.0 * M_PI * 440.0 * i / 48000.0) * 24000.0);
  }

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 512;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  std::vector<float> output(96 * 2);
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance);
  voice.noteOn();
  voice.render(output.data(), 96);
  const float lastValue = output[2 * 95];

  voice.noteOn();
  voice.render(output.data(), 96);
  // Ramp frame 0 blends 1/96 toward the new sample from the old output:
  // it stays within one full-scale step of the pre-retrigger output.
  CHECK(std::fabs(output[0] - lastValue) < 0.02f);
  // A 440 Hz sine at 48 kHz moves at most ~0.014 per frame naturally; any
  // unbridged retrigger would jump by up to the full waveform span.
  CHECK(maxJump(output) < 0.05f);
}

TEST_CASE("De-click: kill mid-render-block fades linearly to silence") {
  // kill() inside a render block must not leave a discontinuity or a zero
  // gap: the same buffer continues with a linear fade from the output
  // captured at the cut, decaying to silence within the 3 ms tail.
  int16_t pcm[64];
  for (int i = 0; i < 64; ++i) pcm[i] = 12000;

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 64;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  std::vector<float> output(256 * 2);
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 0,
                  sample.filterCutoffHz, sample.filterResonance);
  voice.noteOn();
  voice.render(output.data(), 256);

  // One-shot exhaustion kills at frame 64: the tail loop starts AT the cut
  // frame with weight 1.0 (a no-op rewrite of the already-rendered frame),
  // so the first visible decayed frame is index 64 with weight 142/143.
  CHECK_FALSE(voice.active());
  const float cut = output[2 * 63];
  CHECK(std::fabs(output[2 * 64] - cut * 142.0f / 143.0f) < 0.001f);
  for (int k = 0; k < 143; ++k) {
    const float expected = cut * (142.0f - (float)k) / 143.0f;
    CHECK(std::fabs(output[2 * (64 + k)] - expected) < 0.002f);
  }
  // The tail is 144 frames: everything after frame 207 is silence.
  for (int i = 208; i < 256; ++i) CHECK(output[2 * i] == 0.0f);
}

TEST_CASE("De-click: stretch kill mid-render-block fades linearly to silence") {
  // The stretch path must not erase its de-click tail with the trailing
  // memset: the tail renders from the kill frame and the zeroing starts
  // only after the fade ends.
  int16_t pcm[48000];
  for (int i = 0; i < 48000; ++i) {
    pcm[i] = (int16_t)(std::sin(2.0 * M_PI * 440.0 * i / 48000.0) * 24000.0);
  }

  InstrumentSample sample;
  std::memset(&sample, 0, sizeof(sample));
  sample.sampleRate = 48000;
  sample.frameCount = 48000;
  sample.channels = 1;
  sample.data = pcm;
  sample.end = 255;
  sample.sustain = 255;

  SampleVoice voice;
  std::vector<float> output(256 * 2);
  voice.init(48000.0f);
  voice.configure(&sample, 0.0f, 1.0f, 100.0f, sample.start, sample.end, 1,
                  sample.filterCutoffHz, sample.filterResonance, -1, -1, -1, -1, -1, 0, 0, 3, 50.0f);
  voice.noteOn();
  // The stretcher primes silently for its first blocks; render until the
  // note is clearly audible before killing.
  for (int i = 0; i < 40; ++i) voice.render(output.data(), 256);
  CHECK(voice.active());

  voice.kill();
  voice.render(output.data(), 256);
  // The tail starts at frame 0 of this buffer, continuous with the last
  // frame of the previous buffer (weight 1.0), then decays linearly.
  const float cut = output[0];
  CHECK(cut != 0.0f);
  for (int k = 1; k < 144; ++k) {
    const float expected = cut * (143.0f - (float)k) / 143.0f;
    CHECK(std::fabs(output[2 * k] - expected) < 0.002f);
  }
  // The tail is 144 frames: everything after it is silence.
  for (int i = 144; i < 256; ++i) CHECK(output[2 * i] == 0.0f);
  CHECK_FALSE(voice.active());
}
