#include "model_catalog.h"
#include "synth/emx_voice.h"

#define LEAF(label, value) {label, value, NULL, 0}
#define CATEGORY(label, items) {label, -1, items, (int)(sizeof(items) / sizeof(items[0]))}

static const SelectionItem plaitsAnalog[] = {
  LEAF("VA VCF", 0), LEAF("PHASE DIST", 1), LEAF("WAVE TERRAIN", 5),
  LEAF("STRING MACH", 6), LEAF("VIRTUAL ANALOG", 8), LEAF("WAVESHAPING", 9),
  LEAF("FORMANT", 11), LEAF("HARMONIC", 12), LEAF("WAVETABLE", 13), LEAF("CHORD", 14)
};
static const SelectionItem plaitsFm[] = {
  LEAF("6-OP FM 1", 2), LEAF("6-OP FM 2", 3), LEAF("6-OP FM 3", 4), LEAF("2-OP FM", 10)
};
static const SelectionItem plaitsDigital[] = {LEAF("CHIPTUNE", 7), LEAF("SPEECH", 15)};
static const SelectionItem plaitsTexture[] = {LEAF("SWARM", 16), LEAF("NOISE", 17), LEAF("PARTICLE", 18)};
static const SelectionItem plaitsPhysical[] = {LEAF("STRING", 19), LEAF("MODAL", 20)};
static const SelectionItem plaitsDrums[] = {LEAF("BASS DRUM", 21), LEAF("SNARE DRUM", 22), LEAF("HI-HAT", 23)};

const SelectionItem plaitsCategories[] = {
  CATEGORY("ANALOG / WAVES", plaitsAnalog), CATEGORY("FM", plaitsFm),
  CATEGORY("DIGITAL", plaitsDigital), CATEGORY("TEXTURE / NOISE", plaitsTexture),
  CATEGORY("PHYSICAL", plaitsPhysical), CATEGORY("DRUMS", plaitsDrums)
};
const int plaitsCategoryCount = sizeof(plaitsCategories) / sizeof(plaitsCategories[0]);

static const SelectionItem plaitsAltGranular[] = {
  LEAF("GLISSON", 0), LEAF("PULSAR", 1), LEAF("GENDY", 2),
  LEAF("SCANNED", 3), LEAF("LOOPBACK", 4)
};
static const SelectionItem plaitsAltPhase[] = {
  LEAF("PHASE WEAVE", 5), LEAF("SIDEBAND BANK", 6), LEAF("UNDERTOW", 7),
  LEAF("ATTRACTOR", 8), LEAF("LOCKSTEP", 9)
};
static const SelectionItem plaitsAltAcoustic[] = {
  LEAF("REED PIPE", 10), LEAF("BRASS", 11), LEAF("SHAKERS", 12),
  LEAF("CLAPS", 13), LEAF("FRESHETS FORMANT", 14)
};
static const SelectionItem plaitsAltHarmony[] = {
  LEAF("DIATONIC CHORD", 15), LEAF("SCALE STACK", 16),
  LEAF("WT DIATONIC CHORD", 17), LEAF("WT SCALE STACK", 18), LEAF("HELIX", 19)
};
static const SelectionItem plaitsAltDigital[] = {
  LEAF("BYTEBEAT", 20), LEAF("RULEFIELD", 21), LEAF("SPECTRAL SPIRAL", 22),
  LEAF("PHASE FLOCK", 23)
};
const SelectionItem plaitsAltCategories[] = {
  CATEGORY("GRANULAR / MICRO", plaitsAltGranular),
  CATEGORY("PHASE / HARMONIC", plaitsAltPhase),
  CATEGORY("ACOUSTIC / PHYSICAL", plaitsAltAcoustic),
  CATEGORY("POLYPHONY / HARMONY", plaitsAltHarmony),
  CATEGORY("DIGITAL / WEIRD", plaitsAltDigital)
};
const int plaitsAltCategoryCount = sizeof(plaitsAltCategories) / sizeof(plaitsAltCategories[0]);

static const SelectionItem braidsAnalog[] = {
  LEAF("CSAW", 0), LEAF("MORPH", 1), LEAF("SAW-SQUARE", 2), LEAF("SINE-TRI", 3),
  LEAF("BUZZ", 4), LEAF("SQUARE-SUB", 5), LEAF("SAW-SUB", 6),
  LEAF("SQUARE-SYNC", 7), LEAF("SAW-SYNC", 8)
};
static const SelectionItem braidsMulti[] = {
  LEAF("TRIPLE-SAW", 9), LEAF("TRIPLE-SQR", 10), LEAF("TRIPLE-TRI", 11),
  LEAF("TRIPLE-SINE", 12), LEAF("TRIPLE-RING", 13), LEAF("SAW-SWARM", 14),
  LEAF("SAW-COMB", 15), LEAF("TOY", 16)
};
static const SelectionItem braidsFormant[] = {
  LEAF("FILTER-LP", 17), LEAF("FILTER-PEAK", 18), LEAF("FILTER-BP", 19),
  LEAF("FILTER-HP", 20), LEAF("VOSIM", 21), LEAF("VOWEL", 22),
  LEAF("VOWEL-FOF", 23), LEAF("HARMONICS", 24)
};
static const SelectionItem braidsFm[] = {LEAF("FM", 25), LEAF("FEEDBACK-FM", 26), LEAF("CHAOTIC-FM", 27)};
static const SelectionItem braidsPhysical[] = {
  LEAF("PLUCKED", 28), LEAF("BOWED", 29), LEAF("BLOWN", 30),
  LEAF("FLUTED", 31), LEAF("STRUCK-BELL", 32), LEAF("STRUCK-DRUM", 33)
};
static const SelectionItem braidsDrums[] = {LEAF("KICK", 34), LEAF("CYMBAL", 35), LEAF("SNARE", 36)};
static const SelectionItem braidsWavetables[] = {LEAF("WAVETABLES", 37), LEAF("WAVE-MAP", 38), LEAF("WAVE-LINE", 39), LEAF("WAVE-PARA", 40)};
static const SelectionItem braidsNoise[] = {
  LEAF("FILTER-NOISE", 41), LEAF("TWIN-PEAKS", 42), LEAF("CLOCK-NOISE", 43),
  LEAF("GRAN-CLOUD", 44), LEAF("PARTICLE", 45), LEAF("DIGI-MOD", 46)
};

const SelectionItem braidsCategories[] = {
  CATEGORY("ANALOG", braidsAnalog), CATEGORY("MULTI OSC", braidsMulti),
  CATEGORY("FILTER / VOICE", braidsFormant), CATEGORY("FM / CHAOS", braidsFm),
  CATEGORY("PHYSICAL", braidsPhysical), CATEGORY("DRUMS", braidsDrums),
  CATEGORY("WAVETABLES", braidsWavetables), CATEGORY("NOISE / GRANULAR", braidsNoise)
};
const int braidsCategoryCount = sizeof(braidsCategories) / sizeof(braidsCategories[0]);

static const SelectionItem emxOscillators[] = {
  LEAF("WAVE FORM", (int)EMXModel::waveForm), LEAF("DUAL OSC", (int)EMXModel::dualOsc),
  LEAF("CHORD OSC", (int)EMXModel::chordOsc), LEAF("UNISON OSC", (int)EMXModel::unisonOsc),
  LEAF("TRIPLE VCO", (int)EMXModel::tripleVco)
};
static const SelectionItem emxModulation[] = {
  LEAF("RING MOD", (int)EMXModel::ringMod), LEAF("OSC SYNC", (int)EMXModel::oscSync),
  LEAF("CROSS MOD", (int)EMXModel::crossMod), LEAF("VPM OSC", (int)EMXModel::vpmOsc)
};
static const SelectionItem emxSpectral[] = {
  LEAF("WAVE SHAPING", (int)EMXModel::waveShaping), LEAF("ADDITIVE OSC", (int)EMXModel::additiveOsc),
  LEAF("COMB OSC", (int)EMXModel::combOsc), LEAF("FORMANT OSC", (int)EMXModel::formantOsc)
};
static const SelectionItem emxNoise[] = {LEAF("NOISE OSC", (int)EMXModel::noiseOsc)};
const SelectionItem emxCategories[] = {
  CATEGORY("OSCILLATORS", emxOscillators), CATEGORY("MODULATION", emxModulation),
  CATEGORY("SPECTRAL", emxSpectral), CATEGORY("NOISE", emxNoise)
};
const int emxCategoryCount = sizeof(emxCategories) / sizeof(emxCategories[0]);

static const SelectionItem emxWaveFormWaves[] = {
  LEAF("Saw", 0), LEAF("Pulse", 1), LEAF("Tri", 2), LEAF("Sin", 3)
};
static const SelectionItem emxDualWaves[] = {
  LEAF("Saw/Saw", 0), LEAF("Saw/Squ", 1), LEAF("Saw/Tri", 2), LEAF("Saw/Sin", 3), LEAF("Saw/Noise", 4),
  LEAF("Squ/Saw", 5), LEAF("Squ/Squ", 6), LEAF("Squ/Tri", 7), LEAF("Squ/Sin", 8), LEAF("Squ/Noise", 9),
  LEAF("Tri/Saw", 10), LEAF("Tri/Squ", 11), LEAF("Tri/Tri", 12), LEAF("Tri/Sin", 13), LEAF("Tri/Noise", 14),
  LEAF("Sin/Saw", 15), LEAF("Sin/Squ", 16), LEAF("Sin/Tri", 17), LEAF("Sin/Sin", 18), LEAF("Sin/Noise", 19)
};
static const SelectionItem emxBasicWaves[] = {
  LEAF("Saw", 0), LEAF("Square", 1), LEAF("Tri", 2), LEAF("Sin", 3)
};
static const SelectionItem emxUnisonWaves[] = {
  LEAF("3Saw", 0), LEAF("4Saw", 1), LEAF("5Saw", 2), LEAF("6Saw", 3),
  LEAF("3Squ", 4), LEAF("4Squ", 5), LEAF("5Squ", 6), LEAF("6Squ", 7),
  LEAF("3Tri", 8), LEAF("4Tri", 9), LEAF("5Tri", 10), LEAF("6Tri", 11),
  LEAF("3Sin", 12), LEAF("4Sin", 13), LEAF("5Sin", 14), LEAF("6Sin", 15)
};
static const SelectionItem emxShapingWaves[] = {
  LEAF("Type 1", 0), LEAF("Type 2", 1)
};
static const SelectionItem emxCombWaves[] = {
  LEAF("Saw", 0), LEAF("Squ", 1), LEAF("Tri", 2), LEAF("Sin", 3), LEAF("Noise", 4)
};
static const SelectionItem emxTripleVcoWaves[] = {
  LEAF("S/S/S", 0), LEAF("S/S/Q", 1),
  LEAF("S/Q/S", 2), LEAF("S/Q/Q", 3),
  LEAF("Q/S/S", 4), LEAF("Q/S/Q", 5),
  LEAF("Q/Q/S", 6), LEAF("Q/Q/Q", 7)
};

const SelectionItem* emxWaveOptions(uint8_t model, int* count) {
  const SelectionItem* options = NULL;
  int optionCount = 0;
  switch (static_cast<EMXModel>(model)) {
    case EMXModel::waveForm:
    case EMXModel::oscSync:
    case EMXModel::vpmOsc:
    case EMXModel::additiveOsc:
      options = model == static_cast<uint8_t>(EMXModel::waveForm)
        ? emxWaveFormWaves : emxBasicWaves;
      optionCount = 4;
      break;
    case EMXModel::dualOsc:
    case EMXModel::ringMod:
    case EMXModel::crossMod:
      options = emxDualWaves;
      optionCount = 20;
      break;
    case EMXModel::chordOsc:
      options = emxBasicWaves;
      optionCount = 4;
      break;
    case EMXModel::unisonOsc:
      options = emxUnisonWaves;
      optionCount = 16;
      break;
    case EMXModel::waveShaping:
      options = emxShapingWaves;
      optionCount = 2;
      break;
    case EMXModel::combOsc:
      options = emxCombWaves;
      optionCount = 5;
      break;
    case EMXModel::tripleVco:
      options = emxTripleVcoWaves;
      optionCount = 8;
      break;
    case EMXModel::formantOsc:
    case EMXModel::noiseOsc:
    case EMXModel::totalCount:
      break;
  }
  if (count) *count = optionCount;
  return options;
}

const char* emxEdit1Name(uint8_t model) {
  static const char* names[] = {
    "Wave", "Balance", "Chord", "Detune", "Depth", "Wave",
    "Depth", "Depth", "Shape", "OSC2H", "FBK", "Formant", "Rate",
    "OSC2Pt"
  };
  return model < static_cast<uint8_t>(EMXModel::totalCount) ? names[model] : "EDIT 1";
}

const char* emxEdit2Name(uint8_t model) {
  static const char* names[] = {
    "OSC2Pt", "OSC2Pt", "Voicing", "PitchOf", "ModPt", "ModPt",
    "ModPt", "ModHarm", "OSC2Pt", "OSC3H", "CombPt", "Offset", "Color",
    "OSC3Pt"
  };
  return model < static_cast<uint8_t>(EMXModel::totalCount) ? names[model] : "EDIT 2";
}

const char* emxDisplayName(uint8_t model) {
  static const char* names[] = {
    "WAVE", "DUAL", "CHORD", "UNISON", "RING", "SYNC", "CROSS",
    "VPM", "SHAPE", "ADDIT", "COMB", "FORMNT", "NOISE", "3VCO"
  };
  return model < static_cast<uint8_t>(EMXModel::totalCount) ? names[model] : "??????";
}

static const SelectionItem drumSynthBody[] = {
  LEAF("KICK", 0), LEAF("TOM", 4), LEAF("FM", 6), LEAF("CLAVE", 11)
};
static const SelectionItem drumSynthNoise[] = {
  LEAF("SNARE", 1), LEAF("CLAP", 3), LEAF("NOISE", 7), LEAF("SHAKER", 10)
};
static const SelectionItem drumSynthMetal[] = {
  LEAF("HAT", 2), LEAF("HAT2", 12), LEAF("RIM", 5), LEAF("COWBELL", 8), LEAF("CYMBAL", 9)
};
const SelectionItem drumSynthCategories[] = {
  CATEGORY("BODY / TONAL", drumSynthBody), CATEGORY("NOISE / SNAP", drumSynthNoise),
  CATEGORY("METAL / BRIGHT", drumSynthMetal)
};
const int drumSynthCategoryCount = sizeof(drumSynthCategories) / sizeof(drumSynthCategories[0]);

static const SelectionItem mmeModulation[] = {
  LEAF("RING", 0), LEAF("CROSS", 2), LEAF("VPM", 3), LEAF("SYNC", 4)
};
static const SelectionItem mmeTransform[] = {LEAF("FOLD", 1), LEAF("LOGIC", 5)};
static const SelectionItem mmeSpectral[] = {LEAF("VOCODE", 6)};
const SelectionItem mmeCategories[] = {
  CATEGORY("MODULATION", mmeModulation), CATEGORY("TRANSFORM", mmeTransform), CATEGORY("SPECTRAL", mmeSpectral)
};
const int mmeCategoryCount = sizeof(mmeCategories) / sizeof(mmeCategories[0]);

static const SelectionItem sinteredCore[] = {LEAF("KNOT", 0), LEAF("CREASE", 1), LEAF("BURST", 2)};
static const SelectionItem sinteredExperimental[] = {LEAF("COMB", 3), LEAF("LOGIC", 4), LEAF("MELT", 5), LEAF("SQUALL", 6)};
const SelectionItem sinteredCategories[] = {CATEGORY("CORE", sinteredCore), CATEGORY("EXPERIMENTAL", sinteredExperimental)};
const int sinteredCategoryCount = sizeof(sinteredCategories) / sizeof(sinteredCategories[0]);

static bool catalogValid(const SelectionItem* categories, int count, int models) {
  bool seen[64] = {};
  for (int i = 0; i < count; ++i) {
    for (int j = 0; j < categories[i].childCount; ++j) {
      int value = categories[i].children[j].value;
      if (value < 0 || value >= models || seen[value]) return false;
      seen[value] = true;
    }
  }
  for (int i = 0; i < models; ++i) if (!seen[i]) return false;
  return true;
}

bool modelCatalogsValid() {
  if (!catalogValid(plaitsCategories, plaitsCategoryCount, 24) ||
      !catalogValid(plaitsAltCategories, plaitsAltCategoryCount, 24) ||
      !catalogValid(braidsCategories, braidsCategoryCount, 47) ||
      !catalogValid(emxCategories, emxCategoryCount, (int)EMXModel::totalCount) ||
      !catalogValid(drumSynthCategories, drumSynthCategoryCount, (int)DrumSynthEngine::totalCount) ||
      !catalogValid(mmeCategories, mmeCategoryCount, (int)MMEModel::totalCount) ||
      !catalogValid(sinteredCategories, sinteredCategoryCount, (int)SinteredModel::totalCount))
    return false;

  for (int model = 0; model < (int)EMXModel::totalCount; ++model) {
    int count = 0;
    const SelectionItem* options = emxWaveOptions(static_cast<uint8_t>(model), &count);
    if (count != emxWaveCount(static_cast<uint8_t>(model))) return false;
    bool seen[20] = {};
    for (int option = 0; option < count; ++option) {
      const int value = options[option].value;
      if (value < 0 || value >= count || seen[value]) return false;
      seen[value] = true;
    }
    for (int option = 0; option < count; ++option)
      if (!seen[option]) return false;
  }
  return true;
}

const char* modelCatalogName(InstrumentType type, int value) {
  const SelectionItem* categories = NULL;
  int categoryCount = 0;
  switch (type) {
    case InstrumentType::Braids:
      categories = braidsCategories;
      categoryCount = braidsCategoryCount;
      break;
    case InstrumentType::EMX:
      categories = emxCategories;
      categoryCount = emxCategoryCount;
      break;
    case InstrumentType::Plaits:
      categories = plaitsCategories;
      categoryCount = plaitsCategoryCount;
      break;
    case InstrumentType::PlaitsAlt:
      categories = plaitsAltCategories;
      categoryCount = plaitsAltCategoryCount;
      break;
    case InstrumentType::Sintered:
      categories = sinteredCategories;
      categoryCount = sinteredCategoryCount;
      break;
    default:
      return "UNKNOWN";
  }
  for (int category = 0; category < categoryCount; ++category) {
    for (int item = 0; item < categories[category].childCount; ++item) {
      const SelectionItem* model = &categories[category].children[item];
      if (model->value == value) return model->label;
    }
  }
  return "UNKNOWN";
}
