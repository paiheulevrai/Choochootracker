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

}

float emxPitchSemitones(uint16_t value) {
  const float control = signedMacroValue(value);
  const float magnitude = fabsf(control);
  float semitones = magnitude <= 47.0f
    ? 12.0f * magnitude * magnitude / (47.0f * 47.0f)
    : 12.0f + (magnitude - 47.0f) * 0.75f;
  if (semitones > 1.0f) {
    // Half an 8-bit control step, expressed in semitones at this pitch.
    const float tolerance = magnitude <= 47.0f
      ? 0.002684f * magnitude + 0.005f : 0.191f;
    const float nearest = roundf(semitones);
    if (fabsf(semitones - nearest) <= tolerance) semitones = nearest;
  }
  return copysignf(semitones, control);
}

float emxUnisonDetuneCents(uint16_t value) {
  const float a = macroValue(value);
  return (0.002f + a * a * 0.5f) * 100.0f;
}

float emxWidePitchSemitones(uint16_t value) {
  return macroValue(value) * 48.0f;
}

float emxFormantOffsetSemitones(uint16_t value) {
  return signedMacroValue(value) * (18.0f / 63.0f);
}

int emxChordIndex(uint16_t value) {
  return std::min(15, static_cast<int>(macroValue(value) * 16.0f));
}

int emxChordVoicing(uint16_t value) {
  return static_cast<int>(lrintf(signedMacroValue(value) / 21.0f));
}

namespace {
float harmonicRatio(uint16_t value) {
  const int step = static_cast<int>(macroValue(value) * 127.0f + 0.5f);
  return (step + 1) * 0.25f;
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
  noiseLow_ = noiseBand_ = noiseCoefficient_ = 0.0f;
  noiseFrequency_ = -1.0f;
  noiseClock_ = noiseSample_ = 0.0f;
  syncCorrection_ = vpmPrevious_ = 0.0f;
  combDelay_ = 0.0f;
  memset(combBuffer_, 0, sizeof(combBuffer_));
  combPosition_ = 0;
  noiseState_ = 0x454d5831u;
  model_ = static_cast<uint8_t>(EMXModel::waveForm);
  wave_ = 0;
  setParameters(16384, 16384);
  active_ = false;
  post_.init(sampleRate_);
  declick_.init(sampleRate_);
}

bool EMXVoice::setModel(uint8_t model) {
  if (model >= static_cast<uint8_t>(EMXModel::totalCount)) return false;
  if (model_ != model) syncCorrection_ = vpmPrevious_ = 0.0f;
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
  noiseRate_ = exp2f(-7.0f * macroValue(edit1_));
  static const float vowels[][2] = {
    {800.0f, 1100.0f}, {700.0f, 1100.0f}, {400.0f, 1700.0f},
    {200.0f, 3100.0f}, {160.0f, 3400.0f}
  };
  const float position = macroValue(edit1_) * 4.0f;
  const int index = std::min(3, static_cast<int>(position));
  const float blend = position - index;
  const float shift = pitchRatio(emxFormantOffsetSemitones(edit2_));
  for (int i = 0; i < 2; ++i)
    formantFrequency_[i] = (vowels[index][i] +
      blend * (vowels[index + 1][i] - vowels[index][i])) * shift;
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
    return saw + (square - saw) * edit * edit;
  }
  if (wave < 1.5f) {
    const float width = 0.5f * (1.0f - edit);
    if (width <= 0.0001f) return 0.0f;
    return oscillator(phase, 1, width, increment) - (2.0f * width - 1.0f);
  }
  if (wave < 2.5f) {
    const float fundamental = oscillator(phase, 2, 0.5f, increment);
    const float third = oscillator(wrapPhase(phase * 3.0f), 2, 0.5f,
                                   fminf(0.45f, increment * 3.0f));
    return fundamental + edit * (third - fundamental);
  }
  const float sine = oscillator(phase, 3, 0.5f, increment);
  const float secondHarmonic = sinf(kTwoPi * phase * 2.0f);
  return (sine + secondHarmonic * edit) / (1.0f + edit);
}

float EMXVoice::nextSample(float frequency) {
  const float a = macroValue(edit1_);
  const float baseInc = fminf(0.45f, fmaxf(0.0f, frequency / sampleRate_));
  float firstInc = baseInc;
  float sample = 0.0f;
  bool advanceBasePhase = true;

  switch (static_cast<EMXModel>(model_)) {
    case EMXModel::waveForm: {
      const float pitch = emxPitchSemitones(edit2_);
      const float secondInc = fminf(0.45f, baseInc * pitchRatio(pitch));
      sample = 0.5f * (waveFormOscillator(phase_[0], wave_, a, baseInc) +
                       waveFormOscillator(phase_[1], wave_, a, secondInc));
      phase_[1] = wrapPhase(phase_[1] + secondInc);
      break;
    }
    case EMXModel::dualOsc: {
      const uint8_t firstWave = wave_ / 5;
      const uint8_t secondWave = wave_ % 5;
      const float pitch = emxPitchSemitones(edit2_);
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
        {0, 4, 6, 11}, {0, 3, 7, 12}, {0, 3, 7, 9}, {0, 3, 7, 10},
        {0, 3, 7, 11}, {0, 3, 6, 12}, {0, 3, 6, 9}, {0, 3, 6, 10},
        {0, 4, 8, 12}, {0, 4, 8, 10}, {0, 5, 7, 12}, {0, 5, 7, 10}
      };
      const int chord = emxChordIndex(edit1_);
      const int voicing = emxChordVoicing(edit2_);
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
      const float detune = emxUnisonDetuneCents(edit1_) / 100.0f;
      const float firstPitch = emxPitchSemitones(edit2_);
      for (int i = 0; i < count; ++i) {
        const float voicePitch = i == 0 ? firstPitch :
          (i % 2 ? -1.0f : 1.0f) * ((i + 1) / 2) * detune / (count / 2);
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
      const float pitch = emxPitchSemitones(edit2_);
      const float secondInc = fminf(0.45f, baseInc * pitchRatio(pitch));
      const float first = oscillator(phase_[0], firstWave, 0.5f, baseInc);
      const float second = oscillator(phase_[1], secondWave, 0.5f, secondInc);
      sample = first * (1.0f - a) + first * second * a;
      phase_[1] = wrapPhase(phase_[1] + secondInc);
      break;
    }
    case EMXModel::oscSync: {
      const float pitchRatioValue = pitchRatio(emxWidePitchSemitones(edit2_));
      const float slaveInc = fminf(0.45f, baseInc * pitchRatioValue);
      sample = waveFormOscillator(phase_[1], wave_, a, slaveInc) + syncCorrection_;
      syncCorrection_ = 0.0f;
      if (phase_[0] + baseInc >= 1.0f && baseInc > 0.0f) {
        const float crossing = (1.0f - phase_[0]) / baseInc;
        const float slaveAtReset = wrapPhase(phase_[1] + slaveInc * crossing);
        const float step = waveFormOscillator(0.0f, wave_, a, slaveInc) -
          waveFormOscillator(slaveAtReset, wave_, a, slaveInc);
        sample += 0.5f * step * (1.0f - crossing) * (1.0f - crossing);
        syncCorrection_ = -0.5f * step * crossing * crossing;
        phase_[1] = slaveInc * (1.0f - crossing);
      } else {
        phase_[1] = wrapPhase(phase_[1] + slaveInc);
      }
      phase_[0] = wrapPhase(phase_[0] + baseInc);
      advanceBasePhase = false;
      break;
    }
    case EMXModel::crossMod: {
      const uint8_t firstWave = wave_ / 5;
      const uint8_t secondWave = wave_ % 5;
      const float pitch = emxPitchSemitones(edit2_);
      const float modInc = fminf(0.45f, baseInc * pitchRatio(pitch));
      const float mod = oscillator(phase_[1], secondWave, 0.5f, modInc);
      const float masterInc = std::max(-0.45f, std::min(0.45f,
        baseInc * (1.0f + a * a * 12.0f * mod)));
      sample = oscillator(phase_[0], firstWave, 0.5f, fabsf(masterInc));
      phase_[0] = wrapPhase(phase_[0] + masterInc);
      phase_[1] = wrapPhase(phase_[1] + modInc);
      advanceBasePhase = false;
      break;
    }
    case EMXModel::vpmOsc: {
      const float harmonic = harmonicRatio(edit2_);
      const float modInc = fminf(0.45f, baseInc * harmonic);
      const float mod = sinf(kTwoPi * phase_[1]);
      const float displacement = mod * a * 0.45f;
      const float modulatedPhase = wrapPhase(phase_[0] + displacement);
      const float effectiveIncrement = fminf(0.45f, fabsf(baseInc + displacement - vpmPrevious_));
      sample = oscillator(modulatedPhase, wave_, 0.5f, effectiveIncrement);
      vpmPrevious_ = displacement;
      phase_[1] = wrapPhase(phase_[1] + modInc);
      break;
    }
    case EMXModel::waveShaping: {
      const float pitch = emxPitchSemitones(edit2_);
      const float secondInc = fminf(0.45f, baseInc * pitchRatio(pitch));
      const float input = 0.5f * (oscillator(phase_[0], 0, 0.5f, baseInc) +
                                  oscillator(phase_[1], 0, 0.5f, secondInc));
      if (wave_ == 0) {
        const float shaped = sinf(input * (1.5707963f + a * 4.712389f));
        sample = input + a * (shaped - input);
      } else {
        const float sine = 0.5f * (sinf(kTwoPi * phase_[0]) + sinf(kTwoPi * phase_[1]));
        const float drive = 1.0f + a * 5.0f;
        const float shaped = tanhf(sine * drive) / tanhf(drive);
        sample = input + a * (shaped - input);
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
      const float combFrequency = frequency * pitchRatio(emxWidePitchSemitones(edit2_));
      const float targetDelay = fminf(2046.0f,
        fmaxf(2.0f, sampleRate_ / fmaxf(1.0f, combFrequency)));
      if (combDelay_ == 0.0f) combDelay_ = targetDelay;
      combDelay_ += (targetDelay - combDelay_) * fminf(1.0f, 40.0f / sampleRate_);
      const size_t delay = static_cast<size_t>(combDelay_);
      const float fraction = combDelay_ - delay;
      const size_t read = (combPosition_ + 2048 - delay) & 2047;
      const float dry = oscillator(phase_[0], wave_, 0.5f, baseInc);
      const float delayed = combBuffer_[read] * (1.0f - fraction) +
        combBuffer_[(read + 2047) & 2047] * fraction;
      sample = dry + delayed * a * 0.85f;
      combBuffer_[combPosition_] = dry + delayed * a * 0.75f;
      combPosition_ = (combPosition_ + 1) & 2047;
      break;
    }
    case EMXModel::formantOsc: {
      const float window = sinf(kPi * phase_[0]);
      const float period = 1.0f / fmaxf(frequency, 1.0f);
      const float first = fminf(formantFrequency_[0], sampleRate_ * 0.45f);
      const float second = fminf(formantFrequency_[1], sampleRate_ * 0.45f);
      sample = window * window * (0.55f * sinf(kTwoPi * phase_[0] * period * first) +
               0.45f * sinf(kTwoPi * phase_[0] * period * second));
      break;
    }
    case EMXModel::noiseOsc: {
      noiseClock_ += noiseRate_;
      if (noiseClock_ >= 1.0f) {
        noiseClock_ -= floorf(noiseClock_);
        noiseSample_ = nextNoise();
      }
      const float cutoff = fmaxf(10.0f, fminf(frequency, sampleRate_ * 0.4f));
      if (cutoff != noiseFrequency_) {
        noiseCoefficient_ = tanf(kPi * cutoff / sampleRate_);
        noiseFrequency_ = cutoff;
      }
      const float g = noiseCoefficient_;
      const float damping = 0.18f;
      const float highPass = (noiseSample_ - (damping + g) * noiseBand_ - noiseLow_) /
        (1.0f + g * (g + damping));
      const float band = g * highPass + noiseBand_;
      const float lowPass = g * band + noiseLow_;
      noiseBand_ = g * highPass + band;
      noiseLow_ = g * band + lowPass;
      const float color = (signedMacroValue(edit2_) + 63.0f) / 126.0f;
      sample = tanhf((lowPass * (1.0f - color) + highPass * color) * 0.8f);
      break;
    }
    case EMXModel::tripleVco: {
      const float inc2 = fminf(0.45f, baseInc * pitchRatio(emxPitchSemitones(edit1_)));
      const float inc3 = fminf(0.45f, baseInc * pitchRatio(emxPitchSemitones(edit2_)));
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
