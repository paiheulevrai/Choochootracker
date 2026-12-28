#ifndef CHOOCHOO_EMX_VOICE_H
#define CHOOCHOO_EMX_VOICE_H

#include <stddef.h>
#include <stdint.h>

#include "voice_post_processor.h"
#include "voice_declick.h"

enum class EMXModel : uint8_t {
  waveForm,
  dualOsc,
  chordOsc,
  unisonOsc,
  ringMod,
  oscSync,
  crossMod,
  vpmOsc,
  waveShaping,
  additiveOsc,
  combOsc,
  formantOsc,
  noiseOsc,
  tripleVco,
  totalCount,
};

uint8_t emxWaveCount(uint8_t model);
float emxPitchSemitones(uint16_t value);
float emxUnisonDetuneCents(uint16_t value);
float emxWidePitchSemitones(uint16_t value);
float emxFormantOffsetSemitones(uint16_t value);
int emxChordIndex(uint16_t value);
int emxChordVoicing(uint16_t value);

class EMXVoice {
 public:
  void init(float sampleRate = 48000.0f);
  bool setModel(uint8_t model);
  bool setWave(uint8_t wave);
  void setPitch(float midiNote);
  void setParameters(uint16_t edit1, uint16_t edit2);
  void setGain(float gain);
  void setFilter(bool enabled, uint8_t character, uint8_t mode, bool slope24dB,
                 float cutoffHz, float resonance, uint8_t color = 128);
  void setEnvelope(float attackSeconds, float decaySeconds, float sustain,
                   float releaseSeconds, uint8_t shape = 0x80);
  void noteOn();
  void noteOff();
  void kill();
  void render(float* output, size_t samples);
  float nextOscillatorSample(float frequency) { return nextSample(frequency); }

  uint8_t model() const { return model_; }
  bool active() const { return active_ || declick_.tailActive(); }
  float envelopeLevel() const { return active_ ? post_.envelopeLevel() : 0.0f; }

 private:
  float nextSample(float frequency);
  float oscillator(float phase, uint8_t wave, float pulseWidth,
                   float phaseIncrement);
  float waveFormOscillator(float phase, float wave, float edit,
                           float phaseIncrement);
  float nextNoise();

  float sampleRate_;
  float pitch_;
  float phase_[6];
  float noiseLow_, noiseBand_, noiseCoefficient_, noiseFrequency_;
  float noiseClock_, noiseSample_, noiseRate_;
  float formantFrequency_[2];
  float syncCorrection_, vpmPrevious_, combDelay_;
  float combBuffer_[2048];
  size_t combPosition_;
  uint32_t noiseState_;
  uint8_t model_, wave_;
  uint16_t edit1_, edit2_;
  bool active_;
  VoicePostProcessor<> post_;
  VoiceDeclick declick_;
};

#endif
