#ifndef __CHIPNOMAD_LIB__PROJECT_INSTRUMENTS_H__
#define __CHIPNOMAD_LIB__PROJECT_INSTRUMENTS_H__

#include <stdlib.h>
#include "soundbank_controls.h"
#include <stdint.h>
#include "project_constants.h"

// Forward declarations
struct Project;

// Instruments

enum class InstrumentType : uint8_t {
  none = 0,
  AY1 = 1,
  AY2 = 2,
  AYSample = 3,
  Braids = 4,
  Sample = 5,
  Plaits = 6,
  PlaitsAlt = 7,
  SCWF = 8,
  BYOWTBL = 9,
  AChChid = 10,
  DrumSynth = 11,
  MME = 12,
  Sintered = 13,
  Midi = 16,
  OPLL = 17,
  VRC7 = 18,
  OPL2 = 19,
  OPL3 = 20,
  SegaPSG = 21,
  GBPulse = 22,
  GBNoise = 23,
  DX7 = 24,
  GenesisFM = 25,
  ArcadeFM = 26,
  SID = 27,
  SoundFont = 28,
  Monk = 29,
  AudioIn = 30,
  Layer = 31,
  DigiSophie = 32,
  Bass808 = 33,           // Modern 808 sustained bass synth (NOT a TR-808 kick recreation)
  Clap = 34,
  EMX = 35,
  totalCount,
};

constexpr int INSTRUMENT_LAYER_COUNT = 3;
constexpr int CLAP_SELECTED_PARAMETER_COUNT = 8;
constexpr int CLAP_INSTRUMENT_PARAMETER_COUNT = 12;
constexpr int CLAP_ADSR_PARAMETER_COUNT = 4;
constexpr uint32_t CLAP_STATE_CAPACITY = 4 * 1024 * 1024;

struct ClapPluginConfig {
  char pluginId[256];
  uint8_t parameterCount;
  uint32_t parameterIds[CLAP_INSTRUMENT_PARAMETER_COUNT];
  char parameterNames[CLAP_INSTRUMENT_PARAMETER_COUNT][32];
  double parameterValues[CLAP_INSTRUMENT_PARAMETER_COUNT];
  uint8_t adsrParameterMask;
  uint8_t adsrParameterMappingVersion;
  uint32_t adsrParameterIds[CLAP_ADSR_PARAMETER_COUNT];
  double adsrParameterValues[CLAP_ADSR_PARAMETER_COUNT];
  uint16_t modulatableParameterMask;
  uint8_t modulatableAdsrMask;
  uint32_t stateHandle;
  uint32_t stateSize;
};

inline bool clapParameterAssigned(const ClapPluginConfig& config, int slot) {
  return slot >= 0 && slot < config.parameterCount &&
    slot < CLAP_INSTRUMENT_PARAMETER_COUNT && config.parameterIds[slot] != UINT32_MAX;
}

inline void clapClearParameter(ClapPluginConfig& config, int slot) {
  config.parameterIds[slot] = UINT32_MAX;
  config.parameterNames[slot][0] = '\0';
  config.parameterValues[slot] = 0;
  config.modulatableParameterMask &= (uint16_t)~(1u << slot);
  while (config.parameterCount && config.parameterIds[config.parameterCount - 1] == UINT32_MAX)
    --config.parameterCount;
}

inline void clapExtendParameters(ClapPluginConfig& config, int slot) {
  while (config.parameterCount <= slot) {
    const int empty = config.parameterCount++;
    config.parameterIds[empty] = UINT32_MAX;
    config.parameterNames[empty][0] = '\0';
    config.parameterValues[empty] = 0;
  }
}

bool clapStateStore(const uint8_t* data, uint32_t size, uint32_t* handle);
bool clapStateCopy(uint32_t handle, uint8_t* data, uint32_t size);

struct InstrumentLayerEntry {
  uint8_t instrument; // Project slot, or EMPTY_VALUE_8.
  uint8_t transpose;  // 0..255 quadratic control, 0x80 is zero cents.
  uint8_t volume;
};

struct InstrumentLayer {
  InstrumentLayerEntry entries[INSTRUMENT_LAYER_COUNT];
};

inline int instrumentLayerTransposeCents(uint8_t value) {
  const int delta = (int)value - 128;
  if (!delta) return 0;
  const int scale = delta < 0 ? 128 : 127;
  const int magnitude = delta < 0 ? -delta : delta;
  int cents = (2400 * magnitude * magnitude + scale * scale / 2) / (scale * scale);
  if (cents >= 100) cents = ((cents + 50) / 100) * 100;
  return delta < 0 ? -cents : cents;
}

enum class InstrumentAudioInputSource : uint8_t {
  external = 0, track1, track2, track3, track4, track5, track6, track7, track8
};

enum class ModulationType : uint8_t {
  ADSR = 0,
  AHD = 1,
  LFO = 2,
  SLFO = 3, // syncLFO: retain the saved type ID and timing.
  FLFO = 4,
  StickLinear = 5,
  StickVelocity = 6, // Legacy project value, no longer exposed.
  StickRate = 7,
  SlowLFO = 8,
  Sequence = 9,
  Audio = 10,
  totalCount,
};

inline float modulationAudioTimeSeconds(uint8_t value) {
  return value * value / 65025.0f;
}

enum class AudioModulationMode : uint8_t {
  envelope, wave, amplitude, ring,
  diode = 6, fold, bitXor, comparator, vocoder, totalCount
};
inline bool audioModulationModeValid(uint8_t mode) {
  // IDs 4/5 belonged to removed experimental oscillator FM/PM modes.
  return mode <= 3 || (mode >= 6 && mode < (uint8_t)AudioModulationMode::totalCount);
}
const char* audioModulationModeName(AudioModulationMode mode);

enum class SequenceSource : uint8_t {
  pitch = 0,
  volume = 1,
  tranceGate = 2,
  totalCount,
};

enum class SequenceMode : uint8_t {
  normal = 0,
  bypass = 1,
  totalCount,
};

enum class SequenceGateTrigger : uint8_t { free, retrig, phrase, chain, totalCount };

enum class StickAxis : uint8_t {
  leftVertical = 0,
  leftHorizontal = 1,
  rightVertical = 2,
  rightHorizontal = 3,
  totalCount,
};

enum class LFOShape : uint8_t {
  tri = 0,
  sin = 1,
  uniTri = 2,
  uniSin = 3,
  rampDown = 4,
  rampUp = 5,
  expDown = 6,
  expUp = 7,
  square = 8,
  random = 9,
  wavetable = 10,
  totalCount,
};

enum class LFOTrigger : uint8_t {
  free = 0,
  retrig = 1,
  hold = 2,
  once = 3,
  phrase = 4,
  chain = 5,
  totalCount,
};

struct Modulation {
  ModulationType type;
  uint8_t destination;
  int8_t amount;
  uint8_t p1; // ADSR: A, AHD: A, LFO: Shape, Sequence: source
  uint8_t p2; // ADSR: D, AHD: H, LFO: Trig, Sequence: mode
  uint8_t p3; // ADSR: S, AHD: D, LFO: Period, Sequence Trance Gate: Pattern
  uint8_t p4; // ADSR: R, AHD: -, LFO: -, Sequence Trance Gate: Rate/Length
  uint8_t p5; // LFO/SLFO/FLFO Wavetable, Sequence Trance Gate: Trigger/Accents
};

inline AudioModulationMode audioModulationMode(const Modulation& mod) {
  return static_cast<AudioModulationMode>(audioModulationModeValid(mod.p5) ? mod.p5 : 0);
}
bool audioModulationModeSupported(InstrumentType type, AudioModulationMode mode);

uint8_t sequenceGatePattern(const Modulation* modulation);
uint8_t sequenceGateRate(const Modulation* modulation);
uint8_t sequenceGateLength(const Modulation* modulation);
SequenceGateTrigger sequenceGateTrigger(const Modulation* modulation);
uint8_t sequenceGateAccents(const Modulation* modulation);
void sequenceGateDefaults(Modulation* modulation);
void sequenceGateSetPattern(Modulation* modulation, uint8_t value);
void sequenceGateSetRate(Modulation* modulation, uint8_t value);
void sequenceGateSetLength(Modulation* modulation, uint8_t value);
void sequenceGateSetTrigger(Modulation* modulation, SequenceGateTrigger value);
void sequenceGateSetAccents(Modulation* modulation, uint8_t value);

// Equal ratios across the full byte: round(256 * 2^(9 * step / 255)).
// Nine octaves: 00=256, 55=2048, AA=16384, FF=131072 ticks.
// Precomputed to keep exponentiation out of the playback path.
inline constexpr uint32_t SLOW_LFO_PERIODS[256] = {
  256, 262, 269, 275, 282, 289, 296, 304,
  311, 319, 327, 335, 343, 352, 361, 369,
  379, 388, 398, 407, 418, 428, 439, 449,
  461, 472, 484, 496, 508, 520, 533, 547,
  560, 574, 588, 603, 618, 633, 649, 665,
  681, 698, 715, 733, 751, 770, 789, 808,
  828, 849, 870, 891, 914, 936, 959, 983,
  1007, 1032, 1058, 1084, 1111, 1139, 1167, 1196,
  1225, 1256, 1287, 1319, 1351, 1385, 1419, 1454,
  1490, 1527, 1565, 1604, 1643, 1684, 1726, 1768,
  1812, 1857, 1903, 1950, 1999, 2048, 2099, 2151,
  2204, 2259, 2314, 2372, 2431, 2491, 2552, 2616,
  2680, 2747, 2815, 2885, 2956, 3029, 3104, 3181,
  3260, 3341, 3423, 3508, 3595, 3684, 3775, 3869,
  3965, 4063, 4163, 4266, 4372, 4480, 4591, 4705,
  4822, 4941, 5063, 5189, 5317, 5449, 5584, 5722,
  5864, 6009, 6158, 6310, 6467, 6627, 6791, 6959,
  7132, 7308, 7489, 7675, 7865, 8059, 8259, 8464,
  8673, 8888, 9108, 9334, 9565, 9802, 10044, 10293,
  10548, 10809, 11077, 11351, 11633, 11921, 12216, 12518,
  12828, 13146, 13472, 13805, 14147, 14498, 14857, 15225,
  15602, 15988, 16384, 16790, 17206, 17632, 18068, 18516,
  18974, 19444, 19926, 20419, 20925, 21443, 21974, 22519,
  23076, 23648, 24233, 24834, 25449, 26079, 26725, 27386,
  28065, 28760, 29472, 30202, 30950, 31716, 32502, 33307,
  34132, 34977, 35843, 36731, 37641, 38573, 39528, 40507,
  41510, 42538, 43592, 44671, 45778, 46911, 48073, 49264,
  50484, 51734, 53015, 54328, 55674, 57052, 58465, 59913,
  61397, 62918, 64476, 66073, 67709, 69386, 71104, 72865,
  74670, 76519, 78414, 80356, 82346, 84385, 86475, 88617,
  90812, 93061, 95365, 97727, 100147, 102628, 105169, 107774,
  110443, 113178, 115981, 118853, 121797, 124813, 127904, 131072,
};
constexpr uint8_t SLOW_LFO_MAX_STEP = 255;
inline uint32_t modulationSlowLFOPeriod(uint8_t step) {
  return SLOW_LFO_PERIODS[step];
}

inline bool modulationIsTickLFO(ModulationType type) {
  return type == ModulationType::LFO || type == ModulationType::SLFO ||
         type == ModulationType::SlowLFO;
}

// AY Instruments

struct InstrumentAY1 {
  Modulation volumeEnvelope;  // ADSR envelope as modulation
  uint8_t autoEnvN; // 0 - no auto-env
  uint8_t autoEnvD;
  uint8_t defaultMixer; // Low nibble: mixer, high nibble: envelope shape
};

struct InstrumentAYOscTone {
  uint8_t isOn;
  uint8_t pitchFlag;
  int8_t pitchOffset;
  int8_t fineTune;
};

struct InstrumentAYOscNoise {
  uint8_t isOn;
  uint8_t noisePeriod;
};

struct InstrumentAYOscEnvelope {
  uint8_t shape;
  uint8_t autoEnvN;
  uint8_t autoEnvD;
  uint8_t pitchFlag;
  int8_t pitchOffset;
  int8_t fineTune;
};

enum class AYSoftwareOscType : uint8_t {
  none = 0,
  pulse = 1,
  syncTone = 2,
  syncEnvelope = 3,
  wavetable = 4,
  toneFM = 5,
  envFM = 6,
  sample = 7, // Needs to be last for various conditions for AY2 instrument
  totalCount,
};

struct InstrumentAYOscSoftware {
  AYSoftwareOscType type;
  uint8_t pitchFlag;
  int8_t pitchOffset;
  int8_t fineTune;
  uint8_t pulseWidth;
  uint8_t pulseLow;
  uint8_t wavetableIndex;
  uint8_t fmDepth;
  uint8_t envShapePair; // For SyncEnv: high nibble = shape 1, low nibble = shape 2, default 0x00
};

struct InstrumentAY2 {
  InstrumentAYOscTone oscTone;
  InstrumentAYOscNoise oscNoise;
  InstrumentAYOscEnvelope oscEnvelope;
  InstrumentAYOscSoftware oscSoftware;
};

struct InstrumentAYSample {
  InstrumentAYOscTone oscTone;
  InstrumentAYOscNoise oscNoise;
  char sampleName[PROJECT_INSTRUMENT_NAME_LENGTH + 1];
  uint16_t fileLength;
  uint16_t sampleRate;
  uint16_t sampleStart;
  uint16_t sampleLength;
  uint16_t sampleLoopStart;
  uint8_t *sampleData;  // 8-bit unsigned PCM data
  int8_t pitchOffset;
  int8_t fineTune;
};

struct InstrumentVoicePostSettings {
  uint8_t filterEnabled;
  uint8_t filterCharacter; // 0: off, 1: clean, 2: classic, 3: aggro, 4: acid, 5: roar, 6: snarl; legacy 7 plays as snarl
  uint8_t filterMode;
  uint8_t filterSlope24dB;
  uint16_t filterCutoffHz;
  uint8_t filterResonance;
  uint8_t filterColor;
  uint8_t attack;
  uint8_t decay;
  uint8_t sustain;
  uint8_t release;
  uint8_t envelopeShape;
};

struct InstrumentBraids : InstrumentVoicePostSettings {
  uint8_t model;
  uint16_t timbre;
  uint16_t color;
};

enum class AChChidWave : uint8_t { square, saw, braids, sid, bluetribe };
struct InstrumentAChChid {
  AChChidWave wave;
  int8_t fineTune;
  uint8_t model;
  uint16_t timbre;
  uint16_t color;
  uint8_t saturation;
  uint8_t sidShape;
  uint16_t sidPulseWidth;
  uint16_t cutoff;
  uint8_t resonance;
  uint8_t envMod;
  uint16_t decay;
  uint8_t accent;
  uint8_t bluetribeModel;
  uint8_t bluetribeWave;
  uint16_t bluetribeEdit1;
  uint16_t bluetribeEdit2;
};

enum class DrumSynthEngine : uint8_t { kick, snare, hat, clap, tom, rim, fm, noise, cowbell, cymbal, shaker, clave, hat2, totalCount };

int drumSynthClapSlaps(uint8_t control);
uint8_t drumSynthClapSlapsControl(int slaps);

struct InstrumentDrumSynth : InstrumentVoicePostSettings {
  DrumSynthEngine engine;
  uint8_t decay;
  uint8_t tone;
  uint8_t sweep;
  uint8_t noise;
  uint8_t fm;
  uint8_t drive;
};

// Modern "808" sustained bass synthesizer.  Not a TR-808 kick-drum
// recreation: this is a tuned sub-bass synth voice in the spirit of
// modern trap / hip-hop 808 bass (sustained, pitch-tracking, glideable).
// Inherits InstrumentVoicePostSettings so the same multimode filter +
// ADSR + envelope-shape bytes that every other synth instrument uses
// drive the shared VoicePostProcessor the editor already knows how to
// render.  Voice: Bass808Voice in synth/bass808_voice.h.
enum class Bass808Waveform : uint8_t { sine = 0, triangle = 1, saw = 2, square = 3, totalCount };
struct InstrumentBass808 : InstrumentVoicePostSettings {
  uint8_t waveform;     // Bass808Waveform: 0=sine, 1=tri, 2=saw, 3=square
  uint8_t subWaveform;   // 0 = off, 1..4 picker (1=sine, 2=tri, 3=saw, 4=square)
  uint8_t subLevel;     // 0..255 sub-oscillator mix level
  uint8_t drive;        // 0..255 tanh waveshaper drive
  uint8_t glide;        // 0..255 default portamento time (per-row override via fxGLD)
  uint8_t envelopeMode; // 0: TRIG (fixed shape per note), 2: VCA ADSR (1 loads as legacy VCA)
};

// Multi Modulation Engine: two internal oscillators coupled by a selectable
// cross-modulation algorithm.  The six controls deliberately have a stable
// position in the UI even though their musical interpretation varies by model.
enum class MMEModel : uint8_t { ring, fold, cross, vpm, sync, logic, vocode, totalCount };
struct InstrumentMonk {
  uint8_t attack, decay, sustain, release;
  uint8_t vowel, character, breath, glide, vibrato, rate;
  uint8_t unison, detune, voiceSpread, delayMix, delayRate, level;
  uint8_t factory;
};

struct InstrumentMME : InstrumentVoicePostSettings {
  MMEModel model;
  uint8_t waves;
  uint8_t interval;
  uint8_t amount;
  uint8_t flow;
  uint8_t feedback;
  uint8_t shaper;
};

enum class SinteredModel : uint8_t { knot, shard, burst, comb, logic, melt, squall, totalCount };
struct InstrumentSintered : InstrumentVoicePostSettings {
  SinteredModel model;
  uint8_t decay;
  uint8_t mod;
  uint8_t a;
  uint8_t b;
  uint8_t motion;
  uint8_t c;
  uint8_t gate;
};

struct InstrumentPlaits : InstrumentVoicePostSettings {
  uint8_t engine;
  uint16_t harmonics;
  uint16_t timbre;
  uint16_t morph;
  uint8_t auxMix;
  uint8_t envelopeMode; // 0: TRIG/LPG, 2: post-VCA ADSR (1 loads as legacy VCA)
};

struct InstrumentEMX : InstrumentVoicePostSettings {
  uint8_t model;
  uint8_t wave;
  uint16_t edit1;
  uint16_t edit2;
};

#define PROJECT_SAMPLE_PATH_LENGTH 255

// Maximum number of slices per sample (all slice modes, plan decision D7).
#define PROJECT_SAMPLE_MAX_SLICES 64

struct InstrumentSample : InstrumentVoicePostSettings {
  char path[PROJECT_SAMPLE_PATH_LENGTH + 1];
  uint32_t sampleRate;
  uint32_t frameCount;
  uint8_t channels;
  int16_t* data;
  int8_t pitch;
  uint16_t speedPercent;
  uint8_t start;
  uint8_t end;
  uint8_t loopMode; // 0: off, 1: loop, 2: loop X-fade, 3: ping-pong, 4: ping-pong X-fade
  // Loop start marker, 0-255 normalized like start/end. Where the loop wraps
  // back to when a loop mode is active (instrument loopMode != 0 or SPL >= 02).
  // Inert otherwise; 0 means the loop wraps to the Region START, which keeps
  // old projects bit-identical.
  uint8_t loopStart;
  // Slice sentinel (see sample_voice.h): 0 off, 1..64 EQUAL, 65..128 AUTO,
  // 129..192 LAZY (value - 64/128 is the slice count).
  uint8_t slice;
  uint8_t stretchMode; // 0: off, 1: 1 beat, 2: 2 beats, 3: 1 bar, 4: 2 bars, 5: 4 bars, 6: 8 bars
  uint8_t speedAlgorithm; // 0: dirty granular playback, 1: clean Signalsmith stretch
  uint8_t autoSensitivity; // AUTO transient detection strength, 1..99 (50 = default)
  // Manual slice boundaries in frames (start of each slice; the last slice
  // ends at the loop end marker). Empty (all zero) = even/auto placement.
  uint32_t sliceBounds[PROJECT_SAMPLE_MAX_SLICES];
};

// Playback window mapping: Start/End are stored as 0-255 normalized values;
// these convert them to absolute frame positions. Shared by the sample
// voice, the stretch processor and the sample editor screen - do not fork
// the formulas.
static inline uint32_t sampleMarkerToStartFrame(uint32_t frameCount, uint8_t start) {
  return frameCount ? (uint32_t)((uint64_t)start * (frameCount - 1) / 255) : 0;
}

static inline uint32_t sampleMarkerToEndFrame(uint32_t frameCount, uint8_t end) {
  return end == 255 ? frameCount : (uint32_t)((uint64_t)(end + 1) * frameCount / 256);
}

// 2xSCWF is a pair of forward-looping, one-cycle PCM waveforms.  It shares
// the sample loader and post-processing settings, but is a synthesizer voice,
// not a sample-playback mode.
struct InstrumentSCWF : InstrumentVoicePostSettings {
  InstrumentSample oscillator[2];
  uint8_t detune;
  uint8_t mix;
};

struct InstrumentBYOWTBL : InstrumentSCWF {
  uint16_t frameSize[2];
  uint16_t tableFrames[2];
  uint8_t frameIndex[2];
};

// Drives an external MIDI device instead of synthesizing audio: triggering a
// note sends a MIDI Note On/Off on this channel (see chipnomad_lib/midi_io.h).
// Program/bank select are sent once, whenever they're about to differ from
// what that channel was last told (see applyVoiceEvents in chipnomad_lib.cpp) -
// not before every note, which would needlessly retrigger the receiving
// device's own envelopes.
struct InstrumentMidi {
  uint8_t channel;  // 0-15 (shown to the user as 1-16)
  uint8_t program;  // 0-127, or EMPTY_VALUE_8 to not send Program Change
  uint8_t bankHigh; // CC0 (Bank Select MSB), 0-127 or EMPTY_VALUE_8 for none
  uint8_t bankLow;  // CC32 (Bank Select LSB), 0-127 or EMPTY_VALUE_8 for none
  // Which CC number each of the 4 generic MC1-MC4 row FX sends to (0-127,
  // or EMPTY_VALUE_8 to leave that FX slot unconfigured/inert). A single FX
  // byte only carries one 0-255 value, not a CC number and a value, so the
  // number is fixed per instrument here and the per-row FX just carries the
  // value (0-255, rescaled to 0-127 on send) - same idea as Braids' BTM/BCL.
  uint8_t ccNumber[4];
  uint16_t noteLength; // 0-255 ticks, or EMPTY_VALUE_16 for legacy note-off behavior
};

// Optional tracker VCA around a native FM patch. Native operator envelopes stay
// intact. The inherited filter fields remain zero/reserved in this amp-only UI.
struct InstrumentFMAmp : InstrumentVoicePostSettings {
  uint8_t enabled;
};
// Runtime overrides store native value + 1, so native zero is distinct from unset.
struct NativeFMValues {
  uint16_t operators[6][12];
  uint16_t global[6];
};

struct InstrumentFMTone {
  NativeFMValues direct;
  int8_t brightness; // Modulator output-level offset, -63..63; zero preserves preset.
  uint8_t feedback; // 0 preserves preset; 1..8 select feedback 0..7.
  uint8_t operatorLevel[6]; // Runtime absolute level + 1; zero uses saved patch.
};

struct InstrumentOPLL {
  uint8_t schema;
  uint8_t program; // 1..15 ROM identity, zero is a custom tone
  int8_t fineTune; // cents
  uint8_t patch[8]; // complete tone, portable with the song
  uint16_t bankId;
  char presetName[64];
  InstrumentFMAmp amp;
  InstrumentFMTone tone;
};

enum class OPLTopology : uint8_t { twoOperator, fourOperator, dualVoice };
struct OPLOperator {
  uint8_t multiplier, level, attack, decay, sustain, release, waveform, keyScale;
  uint8_t vibrato, tremolo, sustained, rateScale;
};
struct InstrumentOPL {
  uint8_t schema;
  OPLTopology topology;
  OPLOperator operators[4]; // Native order: mod1, carrier1, mod2, carrier2.
  uint8_t feedback[2], connection[2], pan[2]; // pan: 1 left, 2 right, 3 both
  uint8_t deepVibrato, deepTremolo, percussion, fixedNote, drumKey, volumeModel;
  int16_t noteOffset[2];
  int8_t secondDetune, velocityOffset;
  uint16_t keyOnDuration, keyOffDuration; // Source estimates, never tail cutoffs.
  int8_t fineTune;
  uint16_t bankId, sourceBank, sourceProgram;
  char presetName[64];
  InstrumentFMAmp amp;
  InstrumentFMTone tone;
};

// Bounded, owned source sequences. Zero format preserves legacy patch behavior.
// Format 1: canonical Furnace sequence macros; format 2: GoatTracker GTI5.
struct ChipProgram {
  uint8_t format, rate;
  uint16_t size;
  uint8_t data[512];
};

struct InstrumentSimpleChip : InstrumentVoicePostSettings {
  uint8_t schema, preset;
  uint8_t mode; // Sega: tone/white/periodic. Pulse: 4 duties. Noise: 15/7 bits.
  uint8_t noiseRate, noiseDivisor, noiseShift;
  uint8_t envelopeInitial, envelopePeriod, envelopeIncrease;
  uint8_t sweepPeriod, sweepShift, sweepNegate;
  int8_t fineTune;
  uint8_t segaBassExtension; // Lower the virtual clock for notes below the 10-bit divider range.
  ChipProgram program;
};

// Four-operator Yamaha native order: S1, S2, S3, S4 (M1,C1,M2,C2).
struct FourOpOperator {
  uint8_t multiplier, detune, level, keyScale, attack, decay, sustainRate;
  uint8_t release, sustainLevel, ssg, detune2, amplitudeMod;
};
struct InstrumentFourOp {
  uint8_t schema, algorithm, feedback, pan, amplitudeSensitivity, pitchSensitivity;
  uint8_t lfoEnabled, lfoRate, lfoWave, amplitudeDepth, pitchDepth, operatorMask;
  FourOpOperator operators[4];
  int8_t fineTune;
  uint16_t bankId, sourceProgram;
  char presetName[64];
  InstrumentFMAmp amp;
  InstrumentFMTone tone;
};

struct InstrumentDX7 {
  uint8_t schema;
  uint8_t voice[155]; // Canonical Yamaha VCED: OP6..OP1, global parameters, name.
  int8_t fineTune;
  uint8_t velocity; // Native velocity; software tracker volume remains separate.
  uint16_t bankId, sourceProgram;
  char presetName[64];
  InstrumentFMAmp amp;
  InstrumentFMTone tone;
};

struct InstrumentSID {
  uint8_t schema;
  uint16_t value[25];
  uint16_t bankId;
  char presetName[64];
  ChipProgram program;
};

struct InstrumentSoundFont {
  char bank[512]; // root-relative source, optionally ZIP::member
  char preset[128]; // stable program identity, never a browser index
  uint32_t prepared; // session-only generation-checked handle
  SoundbankControls controls;
};

union InstrumentChipData {
  InstrumentSoundFont soundfont;
  InstrumentSID sid;
  InstrumentFourOp fourOp;
  InstrumentDX7 dx7;
  InstrumentSimpleChip simpleChip;

  InstrumentOPL opl;

  InstrumentOPLL opll;
  InstrumentAY1 ay;
  InstrumentAY2 ay2;
  InstrumentAYSample aySample;
  InstrumentBraids braids;
  InstrumentSample sample;
  InstrumentSCWF scwf;
  InstrumentBYOWTBL byowtbl;
  InstrumentPlaits plaits;
  InstrumentEMX emx;
  InstrumentAChChid achchid;
  InstrumentDrumSynth drumSynth;
  InstrumentMME mme;
  InstrumentMonk monk;
  InstrumentSintered sintered;
  InstrumentMidi midi;
  InstrumentVoicePostSettings audioIn;
  InstrumentLayer layer;
  InstrumentBass808 bass808;
  ClapPluginConfig clap;
};

// A project has a pool of three-band EQs, and an instrument can use one of
// them. It runs on the track the instrument plays on, before the track's
// insert effects. Several instruments can share an EQ.
#define INSTRUMENT_EQ_BANDS 3
#define PROJECT_EQ_BANKS 128
#define PROJECT_MASTER_EQ_BANK 0xFE
enum class EQShape : uint8_t { off, lowCut, lowShelf, bell, highShelf, highCut, totalCount };

struct InstrumentEQBand {
  EQShape shape;
  uint16_t frequency;  // Hz
  int8_t gain;         // half decibels
  uint8_t q;           // Q = 2^((q - 48) / 12): 42 is 0.71, 48 is 1.0
};

struct InstrumentEQ {
  InstrumentEQBand bands[INSTRUMENT_EQ_BANDS];
};

struct Instrument {
  InstrumentType type;
  char name[PROJECT_INSTRUMENT_NAME_LENGTH + 1];
  uint8_t tableSpeed;
  uint8_t transposeEnabled;
  uint8_t volume;
  uint8_t pan;
  uint8_t eq;  // index into Project::eqBanks, or EMPTY_VALUE_8 for none
  uint8_t amp; // clean gain in dB, 0 to 24
  Modulation modulation[4];
  // Audio Input only: 0 = external live input, 1..8 = internal track 1..8.
  InstrumentAudioInputSource audioInputSource;
  InstrumentChipData chip;
};

struct InstrumentFunctions {
  int modDestinationsCount;
  const char* (*modName)(int modIndex);
  int (*init)(Instrument* instrument);
  int (*free)(Instrument* instrument);
  uint8_t supportsVoicePost;
  uint8_t supportsTrigger;
};

// This is metadata, not an audio abstraction: renderers keep their typed
// paths while screens, validation and motion routing share this one catalogue.
enum class InstrumentCategory : uint8_t { none, chip, sample, synth, drums, utility, fm };
enum class InstrumentScreenKind : uint8_t { none, ay1, ay2, aySample, braids, sample, scwf, byowtbl, plaits, achchid, drumSynth, mme, sintered, midi, opll, opl, simpleChip, dx7, soundfont, monk, audioIn, layer, bass808, clap, emx };
enum class InstrumentMotionValue : uint8_t { raw, speed, cutoff };

static constexpr FXId instrumentNoFX = FX_ID_EMPTY;

// Reserved destinations shared by all instruments for MIDI CC mappings.
// 0 is the explicit "no destination" option; keep the other values below
// the runtime MIDI CC destination table size.
enum MidiCCDestination : uint8_t {
  midiCCDestinationNone = 0,
  midiCCDestinationAttack = 11,
  midiCCDestinationDecay = 12,
  midiCCDestinationSustain = 13,
  midiCCDestinationRelease = 14,
  midiCCDestinationSongPlayStop = 15,
  midiCCDestinationTrackMute = 16,
  midiCCDestinationTrackSolo = 17,
  midiCCDestinationTrackVolume = 18,
  midiCCDestinationTrackReverbSend = 19,
  midiCCDestinationTrackDelaySend = 20,
};

struct InstrumentModDestination {
  const char* name;
  FXId fx;                    // Lane FX identifier, or instrumentNoFX.
  uint16_t range;             // Native modulation range.
  InstrumentMotionValue value;
  uint8_t order = 0;          // Logical control order when legacy IDs differ.
};

struct InstrumentFX {
  FXId fx;
  const char* name;
};

struct InstrumentDefinition {
  const char* uiName;
  InstrumentCategory category;
  InstrumentScreenKind screen;
  const InstrumentModDestination* destinations;
  uint8_t destinationCount;
  const InstrumentFX* fxList;
  uint8_t fxCount;
  InstrumentFunctions functions;
};

InstrumentFunctions getInstrumentFunctions(InstrumentType type);
const InstrumentDefinition* getInstrumentDefinition(InstrumentType type);
const InstrumentModDestination* instrumentModDestination(InstrumentType type, int destination);
int instrumentMotionDestination(const Instrument* instrument, int destination,
                                FXId* fx, int* base, int* range,
                                InstrumentMotionValue* value);
int instrumentCCDestinationAvailable(const Instrument* instrument, int destination);
int instrumentCCDestinationValue(const Instrument* instrument, int destination, uint8_t cc);
int instrumentSetCCDestination(Instrument* instrument, int destination, uint8_t cc);
int instrumentFXAvailable(InstrumentType type, FXId fx);
int instrumentFXAvailableForInstrument(const Instrument* instrument, FXId fx);
int instrumentFXAvailableInProject(const Project* project, uint8_t instrument, FXId fx);
int instrumentModDestinationAvailable(const Instrument* instrument, int destination);
int drumSynthMacroUsed(DrumSynthEngine engine, int macro);
const char* digiSophieModelName(int model);
InstrumentVoicePostSettings* instrumentVoicePostSettings(Instrument* instrument);
InstrumentFMAmp* instrumentFMAmpSettings(Instrument* instrument);
InstrumentFMTone* instrumentFMToneSettings(Instrument* instrument);
const InstrumentModDestination* instrumentNativeModDestination(InstrumentType type, int generic);
// Piecewise mapping gives an exact 80 neutral and preserves all old 00-7E steps.
inline int fmBrightnessFromByte(int v) { return v<=128 ? ((v*63+64)/128)-63 : ((v-128)*63+63)/127; }
inline int fmBrightnessToByte(int v) { return v<=0 ? ((v+63)*128+31)/63 : 128+(v*127+31)/63; }
int instrumentNativeControlValue(const Instrument* instrument, int generic);
const char* instrumentModDestinationName(InstrumentType type, int destination);
const char* instrumentModDestinationNameForInstrument(const Instrument* instrument, int destination);
const char* instrumentCCDestinationName(const Instrument* instrument, int destination);
int instrumentModDestinationMax(InstrumentType type);
int instrumentGenericModDestination(InstrumentType type, int destination);
int modulationIsLiveStick(ModulationType type);
int modulationIsAdditive(ModulationType type);
int modulationSequenceDestinationAllowed(const Instrument* instrument, const Modulation* modulation, int destination);
// Returns the number of destinations approximated or disabled.
int instrumentTransferModulations(const Instrument* source, Instrument* target);

enum GenericModDestination {
  genericModReverbSend = 0,
  genericModDelaySend,
  genericModFirstParameter,
  genericModDestinationCount = genericModFirstParameter + 16,
  genericModEnvelopeAttack = genericModDestinationCount,
  genericModEnvelopeDecay,
  genericModEnvelopeSustain,
  genericModEnvelopeRelease,
  genericModEnvelopeShape,
  genericModTriggerDecay,
  genericModTriggerColor,
  genericModFirstP5,
  genericModFirstInsert = genericModFirstP5 + 4,
  genericModFMBrightness = genericModFirstInsert + 16,
  genericModFMFeedback,
  genericModChipMode,
  genericModChipNoiseRate,
  genericModChipNoiseDivisor,
  genericModChipNoiseShift,
  genericModChipSweepPeriod,
  genericModChipSweepShift,
  genericModChipSweepDirection,
  genericModChipEnvelopeInitial,
  genericModChipEnvelopePeriod,
  genericModChipEnvelopeDirection,
  genericModFMOperator1, genericModFMOperator2, genericModFMOperator3,
  genericModFMOperator4, genericModFMOperator5, genericModFMOperator6,
  genericModSIDPulse, genericModSIDCutoff, genericModSIDResonance, genericModSIDWave,
  genericModSIDFilterMode, genericModSIDMacroRate, genericModSIDRing, genericModSIDSync,
  genericModFMTime, genericModFMDecay, genericModFMDetune, genericModFMRatio,
  genericModFMLFORate, genericModFMLFODepth,
  genericModSIDAttack, genericModSIDDecay, genericModSIDSustain, genericModSIDRelease,
  genericModSIDPartner,
  genericModFirstDirectFM,
  // Appended to preserve the numeric destinations stored by existing songs.
  genericModInstrumentPan = genericModFirstDirectFM + 78,
  genericModTrackPan,
  genericModFirstClapParameter,
  genericModFirstClapADSR = genericModFirstClapParameter + CLAP_SELECTED_PARAMETER_COUNT,
  genericModFirstClapExtraParameter = genericModFirstClapADSR + CLAP_ADSR_PARAMETER_COUNT,
  genericModTotalCount = genericModFirstClapExtraParameter +
    CLAP_INSTRUMENT_PARAMETER_COUNT - CLAP_SELECTED_PARAMETER_COUNT,
};

inline int clapParameterModDestination(int slot) {
  return slot < CLAP_SELECTED_PARAMETER_COUNT ? genericModFirstClapParameter + slot :
    genericModFirstClapExtraParameter + slot - CLAP_SELECTED_PARAMETER_COUNT;
}

inline int clapModDestinationParameterSlot(int generic) {
  if (generic >= genericModFirstClapParameter && generic < genericModFirstClapADSR)
    return generic - genericModFirstClapParameter;
  if (generic >= genericModFirstClapExtraParameter && generic < genericModTotalCount)
    return CLAP_SELECTED_PARAMETER_COUNT + generic - genericModFirstClapExtraParameter;
  return -1;
}

bool nativeFMModTarget(int generic,int* fx,int* op);

#endif // __CHIPNOMAD_LIB__PROJECT_INSTRUMENTS_H__
