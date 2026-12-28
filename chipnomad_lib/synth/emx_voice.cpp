#include "emx_voice.h"

#include <algorithm>
#include <math.h>
#include <string.h>

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;
constexpr float kMacroMax = 32767.0f;

float polyBlep(float phase, float increment) {
  if (increment <= 0.0f) return 0.0f;
  if (phase < increment) {
    const float t = phase / increment;
    return t + t - t * t - 1.0f;
  }
  if (phase > 1.0f - increment) {
    const float t = (phase - 1.0f) / increment;
    return t * t + t + t + 1.0f;
  }
  return 0.0f;
}

float wrapPhase(float phase) {
  phase -= floorf(phase);
  return phase < 0.0f ? phase + 1.0f : phase;
}

float macroValue(uint16_t value) {
  return (value > 32767 ? 32767 : value) / kMacroMax;
}

float pitchRatio(float semitones) {
  return exp2f(semitones / 12.0f);
}

float signedMacroValue(uint16_t value) {
  const float normalized = macroValue(value);
  return (normalized * 2.0f - 1.0f) * 63.0f;
}

float harmonicRatio(uint16_t value) {
  return 0.25f * exp2f(7.0f * macroValue(value));
}
}

uint8_t emxWaveCount(uint8_t model) {
  switch (static_cast<EMXModel>(model)) {
    case EMXModel::waveForm:
    case EMXModel::chordOsc:
    case EMXModel::oscSync:
    case EMXModel::vpmOsc:
    case EMXModel::additiveOsc: return 4;
    case EMXModel::dualOsc:
    case EMXModel::ringMod:
    case EMXModel::crossMod: return 20;
    case EMXModel::unisonOsc: return 16;
    case EMXModel::waveShaping: return 2;
    case EMXModel::combOsc: return 5;
    case EMXModel::tripleVco: return 8;
    case EMXModel::formantOsc:
    case EMXModel::noiseOsc:
    case EMXModel::totalCount: return 0;
  }
  return 0;
}

void EMXVoice::init(float sampleRate) {
  sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
  pitch_ = 60.0f;
  memset(phase_, 0, sizeof(phase_));
  noiseLow_ = noiseHigh_ = 0.0f;
  noiseClock_ = noiseSample_ = 0.0f;
  memset(combBuffer_, 0, sizeof(combBuffer_));
  combPosition_ = 0;
  noiseState_ = 0x454d5831u;
  model_ = static_cast<uint8_t>(EMXModel::waveForm);
  wave_ = 0;
  edit1_ = edit2_ = 16384;
  active_ = false;
  post_.init(sampleRate_);
  declick_.init(sampleRate_);
}

bool EMXVoice::setModel(uint8_t model) {
  if (model >= static_cast<uint8_t>(EMXModel::totalCount)) return false;
  model_ = model;
  if (wave_ >= emxWaveCount(model_)) wave_ = 0;
  return true;
}

bool EMXVoice::setWave(uint8_t wave) {
  if (wave >= emxWaveCount(model_)) return false;
  wave_ = wave;
  return true;
}

void EMXVoice::setPitch(float midiNote) {
  pitch_ = midiNote;
}

void EMXVoice::setParameters(uint16_t edit1, uint16_t edit2) {
  edit1_ = edit1 > 32767 ? 32767 : edit1;
  edit2_ = edit2 > 32767 ? 32767 : edit2;
}

void EMXVoice::setGain(float gain) {
  post_.setGain(gain);
}

void EMXVoice::setFilter(bool enabled, uint8_t character, uint8_t mode,
                         bool slope24dB, float cutoffHz, float resonance,
                         uint8_t color) {
  post_.setFilter(enabled, character, mode, slope24dB, cutoffHz, resonance, color);
}

void EMXVoice::setEnvelope(float attackSeconds, float decaySeconds,
                           float sustain, float releaseSeconds, uint8_t shape) {
  post_.setEnvelope(true, attackSeconds, decaySeconds, sustain, releaseSeconds, shape);
}

void EMXVoice::noteOn() {
  const bool retriggering = active_;
  declick_.trigger(true);
  active_ = true;
  post_.noteOn(!retriggering);
}

void EMXVoice::noteOff() {
  post_.noteOff();
}

void EMXVoice::kill() {
  declick_.cut(active_);
  active_ = false;
  post_.kill();
  memset(combBuffer_, 0, sizeof(combBuffer_));
}

float EMXVoice::nextNoise() {
  noiseState_ ^= noiseState_ << 13;
  noiseState_ ^= noiseState_ >> 17;
  noiseState_ ^= noiseState_ << 5;
  return static_cast<float>(static_cast<int32_t>(noiseState_)) / 2147483648.0f;
}

float EMXVoice::oscillator(float phase, uint8_t wave, float pulseWidth,
                           float increment) {
  switch (wave) {
    case 0: {
      float saw = 2.0f * phase - 1.0f;
      saw -= polyBlep(phase, increment);
      return saw;
    }
    case 1:
    case 4: {
      if (wave == 4) return nextNoise();
      float square = phase < pulseWidth ? 1.0f : -1.0f;
      square += polyBlep(phase, increment);
      square -= polyBlep(wrapPhase(phase - pulseWidth), increment);
      return square;
    }
    case 2:
      return 1.0f - 4.0f * fabsf(phase - 0.5f);
    case 3:
      return sinf(kTwoPi * phase);
  }
  return 0.0f;
}

float EMXVoice::waveFormOscillator(float phase, float wave, float edit,
                                   float increment) {
  if (wave < 0.5f) {
    const float saw = oscillator(phase, 0, 0.5f, increment);
    const float square = oscillator(phase, 1, 0.5f, increment);
    return saw + (square - saw) * edit;
  }
  if (wave < 1.5f) {
    const float width = 0.5f * (1.0f - edit);
    if (width <= 0.0001f) return 0.0f;
    return oscillator(phase, 1, width, increment) * width * 2.0f;
  }
  if (wave < 2.5f) {
    const float pitch = 1.0f + 2.0f * edit;
    return oscillator(wrapPhase(phase * pitch), 2, 0.5f,
                      fminf(0.45f, increment * pitch));
  }
  const float sine = oscillator(phase, 3, 0.5f, increment);
  const float secondHarmonic = sinf(kTwoPi * phase * 2.0f);
  return (sine + secondHarmonic * edit) / (1.0f + edit);
}

float EMXVoice::nextSample(float frequency) {
  const float a = macroValue(edit1_);
  const float b = macroValue(edit2_);
  const float baseInc = fminf(0.45f, fmaxf(0.0f, frequency / sampleRate_));
  float firstInc = baseInc;
  float sample = 0.0f;
  bool advanceBasePhase = true;

  switch (static_cast<EMXModel>(model_)) {
    case EMXModel::waveForm: {
      const float pitch = signedMacroValue(edit2_) * (24.0f / 63.0f);
      const float secondInc = fminf(0.45f, baseInc * pitchRatio(pitch));
      sample = 0.5f * (waveFormOscillator(phase_[0], wave_, a, baseInc) +
                       waveFormOscillator(phase_[1], wave_, a, secondInc));
      phase_[1] = wrapPhase(phase_[1] + secondInc);
      break;
    }
    case EMXModel::dualOsc: {
      const uint8_t firstWave = wave_ / 5;
      const uint8_t secondWave = wave_ % 5;
      const float pitch = signedMacroValue(edit2_) * (24.0f / 63.0f);
      const float secondInc = fminf(0.45f, baseInc * pitchRatio(pitch));
      const float first = oscillator(phase_[0], firstWave, 0.5f, baseInc);
      const float second = oscillator(phase_[1], secondWave, 0.5f, secondInc);
      sample = first * (1.0f - a) + second * a;
      phase_[1] = wrapPhase(phase_[1] + secondInc);
      break;
    }
    case EMXModel::chordOsc: {
      static const int8_t intervals[16][4] = {
        {0, 4, 7, 12}, {0, 4, 7, 9}, {0, 4, 7, 10}, {0, 4, 7, 11},
        {0, 3, 6, 10}, {0, 3, 7, 12}, {0, 3, 7, 9}, {0, 3, 7, 10},
        {0, 3, 7, 11}, {0, 3, 6, 12}, {0, 3, 6, 9}, {0, 3, 6, 10},
        {0, 4, 8, 12}, {0, 4, 8, 10}, {0, 5, 7, 12}, {0, 5, 7, 10}
      };
      const int chord = std::min(15, static_cast<int>(a * 16.0f));
      const int voicing = static_cast<int>(lrintf(signedMacroValue(edit2_) / 21.0f));
      sample = 0.0f;
      for (int i = 0; i < 4; ++i) {
        const int position = i + voicing;
        const int source = (position % 4 + 4) % 4;
        const int octave = static_cast<int>(floorf(position / 4.0f));
        const float semitones = intervals[chord][source] + octave * 12.0f;
        const float increment = fminf(0.45f, baseInc * pitchRatio(semitones));
        if (i == 0) firstInc = increment;
        const int phaseIndex = i == 0 ? 0 : i;
        sample += oscillator(phase_[phaseIndex], wave_, 0.5f, increment);
        if (phaseIndex != 0)
          phase_[phaseIndex] = wrapPhase(phase_[phaseIndex] + increment);
      }
      sample *= 0.25f;
      break;
    }
    case EMXModel::unisonOsc: {
      const uint8_t shape = wave_ / 4;
      const int count = 3 + wave_ % 4;
      const float detune = 0.01f + a * 0.5f;
      const float firstPitch = signedMacroValue(edit2_) * (24.0f / 63.0f);
      for (int i = 0; i < count; ++i) {
        const float voicePitch = (i == 0 ? firstPitch : 0.0f) +
          (i == 0 ? 0.0f : (i - (count - 1) * 0.5f) * detune);
        const float increment = fminf(0.45f, baseInc * pitchRatio(voicePitch));
        if (i == 0) firstInc = increment;
        sample += oscillator(phase_[i], shape, 0.5f, increment);
        if (i != 0)
          phase_[i] = wrapPhase(phase_[i] + increment);
      }
      sample /= count;
      break;
    }
    case EMXModel::ringMod: {
      const uint8_t firstWave = wave_ / 5;
      const uint8_t secondWave = wave_ % 5;
      const float pitch = signedMacroValue(edit2_) * (24.0f / 63.0f);
      const float secondInc = fminf(0.45f, baseInc * pitchRatio(pitch));
      const float first = oscillator(phase_[0], firstWave, 0.5f, baseInc);
      const float second = oscillator(phase_[1], secondWave, 0.5f, secondInc);
      sample = first * (1.0f - a) + first * second * a;
      phase_[1] = wrapPhase(phase_[1] + secondInc);
      break;
    }
    case EMXModel::oscSync: {
      const float pitchRatioValue = exp2f(b * 4.0f);
      const float slaveInc = fminf(0.45f, baseInc * pitchRatioValue);
      sample = waveFormOscillator(phase_[1], wave_, a, slaveInc);
      phase_[1] += slaveInc;
      if (phase_[1] >= 1.0f) phase_[1] = wrapPhase(phase_[1]);
      phase_[0] += baseInc;
      if (phase_[0] >= 1.0f) {
        phase_[0] = wrapPhase(phase_[0]);
        phase_[1] = 0.0f;
      }
      advanceBasePhase = false;
      break;
    }
    case EMXModel::crossMod: {
      const uint8_t firstWave = wave_ / 5;
      const uint8_t secondWave = wave_ % 5;
      const float pitch = signedMacroValue(edit2_) * (24.0f / 63.0f);
      const float modInc = fminf(0.45f, baseInc * pitchRatio(pitch));
      const float mod = oscillator(phase_[1], secondWave, 0.5f, modInc);
      const float masterInc = fminf(0.45f,
        fmaxf(0.0f, baseInc * (1.0f + a * 12.0f * mod)));
      sample = oscillator(phase_[0], firstWave, 0.5f, masterInc);
      phase_[0] = wrapPhase(phase_[0] + masterInc);
      phase_[1] = wrapPhase(phase_[1] + modInc);
      advanceBasePhase = false;
      break;
    }
    case EMXModel::vpmOsc: {
      const float harmonic = harmonicRatio(edit2_);
      const float modInc = fminf(0.45f, baseInc * harmonic);
      const float mod = sinf(kTwoPi * phase_[1]);
      const float modulatedPhase = wrapPhase(phase_[0] + mod * a * 0.45f);
      sample = oscillator(modulatedPhase, wave_, 0.5f, baseInc);
      phase_[1] = wrapPhase(phase_[1] + modInc);
      break;
    }
    case EMXModel::waveShaping: {
      const float pitch = signedMacroValue(edit2_) * (24.0f / 63.0f);
      const float secondInc = fminf(0.45f, baseInc * pitchRatio(pitch));
      const float input = 0.5f * (oscillator(phase_[0], 0, 0.5f, baseInc) +
                                  oscillator(phase_[1], 0, 0.5f, secondInc));
      if (wave_ == 0) {
        const float drive = 1.0f + a * 11.0f;
        const float shaped = tanhf(input * drive) / tanhf(drive);
        sample = input + a * (shaped - input);
      } else {
        sample = input + a * (sinf(input * 3.0f) - input);
      }
      phase_[1] = wrapPhase(phase_[1] + secondInc);
      break;
    }
    case EMXModel::additiveOsc: {
      const float harmonic2 = harmonicRatio(edit1_);
      const float harmonic3 = harmonicRatio(edit2_);
      const float increment2 = fminf(0.45f, baseInc * harmonic2);
      const float increment3 = fminf(0.45f, baseInc * harmonic3);
      sample = (oscillator(phase_[0], wave_, 0.5f, baseInc) +
                oscillator(phase_[1], wave_, 0.5f, increment2) +
                oscillator(phase_[2], wave_, 0.5f, increment3)) / 3.0f;
      phase_[1] = wrapPhase(phase_[1] + increment2);
      phase_[2] = wrapPhase(phase_[2] + increment3);
      break;
    }
    case EMXModel::combOsc: {
      const float combFrequency = frequency * exp2f(b * 4.0f);
      const size_t delay = static_cast<size_t>(fminf(2047.0f,
        fmaxf(1.0f, sampleRate_ / fmaxf(1.0f, combFrequency))));
      const size_t read = (combPosition_ + 2048 - delay) & 2047;
      const float dry = oscillator(phase_[0], wave_, 0.5f, baseInc);
      const float delayed = combBuffer_[read];
      sample = dry + delayed * a * 0.85f;
      combBuffer_[combPosition_] = dry + delayed * a * 0.75f;
      combPosition_ = (combPosition_ + 1) & 2047;
      break;
    }
    case EMXModel::formantOsc: {
      const float widthRatio = 1.0f + a * 5.0f;
      const float offset = signedMacroValue(edit2_) * (24.0f / 63.0f);
      const float shiftedPhase = wrapPhase(phase_[0] * pitchRatio(offset));
      const float secondFormant = wrapPhase(shiftedPhase * widthRatio);
      sample = 0.55f * sinf(kTwoPi * shiftedPhase) +
               0.45f * sinf(kTwoPi * secondFormant);
      break;
    }
    case EMXModel::noiseOsc: {
      noiseClock_ += 1.0f / (1.0f + a * 127.0f);
      if (noiseClock_ >= 1.0f) {
        noiseClock_ -= floorf(noiseClock_);
        noiseSample_ = nextNoise();
      }
      noiseLow_ += 0.05f * (noiseSample_ - noiseLow_);
      noiseHigh_ += 0.05f * (noiseLow_ - noiseHigh_);
      const float color = (signedMacroValue(edit2_) + 63.0f) / 126.0f;
      const float lowPass = noiseLow_;
      const float highPass = noiseLow_ - noiseHigh_;
      sample = lowPass * (1.0f - color) + highPass * color;
      break;
    }
    case EMXModel::tripleVco: {
      const float inc2 = fminf(0.45f, baseInc * pitchRatio(signedMacroValue(edit1_) * (24.0f / 63.0f)));
      const float inc3 = fminf(0.45f, baseInc * pitchRatio(signedMacroValue(edit2_) * (24.0f / 63.0f)));
      sample = (oscillator(phase_[0], (wave_ >> 2) & 1, 0.5f, baseInc) +
                oscillator(phase_[1], (wave_ >> 1) & 1, 0.5f, inc2) +
                oscillator(phase_[2], wave_ & 1, 0.5f, inc3)) / 3.0f;
      phase_[1] = wrapPhase(phase_[1] + inc2);
      phase_[2] = wrapPhase(phase_[2] + inc3);
      break;
    }
    case EMXModel::totalCount:
      break;
  }

  if (advanceBasePhase) phase_[0] = wrapPhase(phase_[0] + firstInc);
  return sample * 0.7f;
}

void EMXVoice::render(float* output, size_t samples) {
  if (!output) return;
  if (!active_) {
    declick_.renderTail(output, samples);
    return;
  }

  const float frequency = 440.0f * exp2f((pitch_ - 69.0f) / 12.0f);
  for (size_t i = 0; i < samples; ++i) {
    output[i] = declick_.process(post_.process(nextSample(frequency)));
    if (!post_.envelopeActive()) {
      active_ = false;
      memset(output + i + 1, 0, (samples - i - 1) * sizeof(float));
      break;
    }
  }
}
