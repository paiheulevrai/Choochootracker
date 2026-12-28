#include <stdio.h>
#include <initializer_list>
#include <string.h>
#include "project.h"
#include "synth/instrument_eq.h"
#include "project_instruments.h"
#include "utils.h"

FXName fxNames[fxTotalCount];
static FXName instrumentGroupNames[(int)InstrumentType::totalCount][fxTotalCount];

// FX Names organized by groups (in the order as they appear in FX select screen)

// Sequencer FX
FXName fxNamesSequencer[] = {
  {fxARP, "ARP"}, {fxARC, "ARC"}, {fxPVB, "PVB"}, {fxPBN, "PBN"}, {fxPSL, "PSL"},
  {fxPIT, "PIT"}, {fxFIN, "FIN"}, {fxPRD, "PRD"}, {fxVOL, "VOL"}, {fxVSL, "VSL"},
  {fxRET, "RET"}, {fxDEL, "DEL"}, {fxOFF, "OFF"}, {fxKIL, "KIL"}, {fxTIC, "TIC"},
  {fxTBL, "TBL"}, {fxTBX, "TBX"}, {fxTHO, "THO"}, {fxTXH, "TXH"}, {fxGRV, "GRV"},
  {fxGGR, "GGR"}, {fxHOP, "HOP"}, {fxSNG, "SNG"}, {fxPRO, "PRO"},
  {fxMOD, "MOD"}, {fxRNN, "RNN"}, {fxSPD, "SPD"}, {fxSLE, "SLE"}, {fxPAN, "PAN"},
  {fxREP, "REP"}, {fxRTO, "RTO"}, {fxNTH, "NTH"}, {fxBEG, "BEG"}, {fxEND, "END"}
};
int fxSequencerCount = sizeof(fxNamesSequencer) / sizeof(FXName);

FXName fxNamesTrack[] = {{fxRSN, "RSN"}, {fxDSN, "DSN"}, {fxSCL, "SCL"}, {fxCRD, "CRD"}, {fxTPN, "TPN"}, {fxEUC, "EUC"}};
int fxTrackCount = sizeof(fxNamesTrack) / sizeof(FXName);

FXName fxNamesEnvelope[] = {
  {fxEAT, "EAT"}, {fxEDC, "EDC"}, {fxESU, "ESU"}, {fxERL, "ERL"}, {fxESH, "ESH"},
  {fxTDC, "TDC"}, {fxTCL, "TCL"}
};
int fxEnvelopeCount = sizeof(fxNamesEnvelope) / sizeof(FXName);

// Modulation FX
FXName fxNamesModulation[] = {
  {fxM1A, "M1A"}, {fxM11, "M11"}, {fxM12, "M12"}, {fxM13, "M13"}, {fxM14, "M14"},
  {fxM2A, "M2A"}, {fxM21, "M21"}, {fxM22, "M22"}, {fxM23, "M23"}, {fxM24, "M24"},
  {fxM3A, "M3A"}, {fxM31, "M31"}, {fxM32, "M32"}, {fxM33, "M33"}, {fxM34, "M34"},
  {fxM4A, "M4A"}, {fxM41, "M41"}, {fxM42, "M42"}, {fxM43, "M43"}, {fxM44, "M44"},
  {fxMRT, "MRT"}, {fxMKL, "MKL"}
};
int fxModulationCount = sizeof(fxNamesModulation) / sizeof(FXName);

FXName fxNamesInsert[] = {
  {fxF11, "F11"},
  {fxF12, "F12"},
  {fxF13, "F13"},
  {fxF14, "F14"},
  {fxF15, "F15"},
  {fxF16, "F16"},
  {fxF17, "F17"},
  {fxF18, "F18"},
  {fxF21, "F21"},
  {fxF22, "F22"},
  {fxF23, "F23"},
  {fxF24, "F24"},
  {fxF25, "F25"},
  {fxF26, "F26"},
  {fxF27, "F27"},
  {fxF28, "F28"}
};

// FX Groups array. FX counts are filled in fillFXNames()
FXGroup fxGroups[] = {
  {"Sequencer FX", fxNamesSequencer, 0, 8, InstrumentType::none},
  {"Track FX", fxNamesTrack, 0, 8, InstrumentType::none},
  {"AY Classic FX", NULL, 0, 8, InstrumentType::AY1},
  {"AY Plus FX", NULL, 0, 8, InstrumentType::AY2},
  {"AYSample FX", NULL, 0, 8, InstrumentType::AYSample},
  {"Braids FX", NULL, 0, 8, InstrumentType::Braids},
  {"Sample FX", NULL, 0, 8, InstrumentType::Sample},
  {"2xSCWF FX", NULL, 0, 8, InstrumentType::SCWF},
  {"BYOWTBL FX", NULL, 0, 8, InstrumentType::BYOWTBL},
  {"Plaits FX", NULL, 0, 8, InstrumentType::Plaits},
  {"Plaits-Alt FX", NULL, 0, 8, InstrumentType::PlaitsAlt},
  {"aChChid FX", NULL, 0, 8, InstrumentType::AChChid},
  {"Bogie FX", NULL, 0, 8, InstrumentType::DrumSynth},
  {"MME FX", NULL, 0, 8, InstrumentType::MME},
  {"OPLL FX", NULL, 0, 8, InstrumentType::OPLL},
  {"VRC7 FX", NULL, 0, 8, InstrumentType::VRC7},
  {"OPL2 FX", NULL, 0, 8, InstrumentType::OPL2},
  {"OPL3 FX", NULL, 0, 8, InstrumentType::OPL3},
  {"Genesis FX", NULL, 0, 8, InstrumentType::GenesisFM},
  {"Arcade FX", NULL, 0, 8, InstrumentType::ArcadeFM},
  {"DX7 FX", NULL, 0, 8, InstrumentType::DX7},
  {"Sega PSG FX", NULL, 0, 8, InstrumentType::SegaPSG},
  {"GB Pulse FX", NULL, 0, 8, InstrumentType::GBPulse},
  {"GB Noise FX", NULL, 0, 8, InstrumentType::GBNoise},
  {"SID FX", NULL, 0, 8, InstrumentType::SID},
  {"Sintered FX", NULL, 0, 8, InstrumentType::Sintered},
  {"ADSR / Trigger FX", fxNamesEnvelope, 0, 8, InstrumentType::none},
  {"Modulation FX", fxNamesModulation, 0, 5, InstrumentType::none},
  {"MIDI FX", NULL, 0, 8, InstrumentType::Midi},
  {"TF1", fxNamesInsert, 8, 8, InstrumentType::none},
  {"TF2", fxNamesInsert + 8, 8, 8, InstrumentType::none},
  {"MonkSynth FX", NULL, 0, 8, InstrumentType::Monk},
  {"SoundFont FX", NULL, 0, 8, InstrumentType::SoundFont},
  {"Audio in FX", NULL, 0, 8, InstrumentType::AudioIn},
  {"Layer FX", NULL, 0, 8, InstrumentType::Layer},
  {"DigiSophie FX", NULL, 0, 8, InstrumentType::DigiSophie},
  {"Bass808 FX", NULL, 0, 8, InstrumentType::Bass808},
  {"CLAP FX", NULL, 0, 8, InstrumentType::Clap},
  {"Bluetribe FX", NULL, 0, 8, InstrumentType::EMX},
};
int fxGroupCount = sizeof(fxGroups) / sizeof(FXGroup);

// Fill FX names
void fillFXNames() {
  // Initialize all FX names to "---"
  for (int c = 0; c < fxTotalCount; c++) {
    strcpy(fxNames[c].name, "---");
    fxNames[c].fx = (FXId)c;
  }
  // Retain legacy spellings for saved songs, without offering duplicate controls.
  strcpy(fxNames[fxFVL].name, "FVL");
  strcpy(fxNames[fxFPN].name, "FPN");
  // Fill counts in fxGroups array
  fxGroups[0].count = fxSequencerCount;
  fxGroups[1].count = fxTrackCount;
  fxGroups[26].count = fxEnvelopeCount;
  fxGroups[27].count = fxModulationCount;
  // Instrument groups are materialized from the declarative catalogue.  The
  // editor still receives its established FXName view, without duplicating
  // family availability or labels here.
  for (int group = 2; group < 13; ++group) {
    InstrumentType type = fxGroups[group].instType;
    const InstrumentDefinition* definition = getInstrumentDefinition(type);
    FXName* names = instrumentGroupNames[(int)type];
    fxGroups[group].fxList = names;
    fxGroups[group].count = definition->fxCount;
    for (int i = 0; i < definition->fxCount; ++i) {
      names[i].fx = (FX)definition->fxList[i].fx;
      strcpy(names[i].name, definition->fxList[i].name);
    }
  }
  {
    const InstrumentDefinition* definition = getInstrumentDefinition(InstrumentType::MME);
    FXName* names = instrumentGroupNames[(int)InstrumentType::MME];
    fxGroups[13].fxList = names; fxGroups[13].count = definition->fxCount;
    for (int i = 0; i < definition->fxCount; ++i) {
      names[i].fx = (FX)definition->fxList[i].fx;
      strcpy(names[i].name, definition->fxList[i].name);
    }
  }
  {
    const InstrumentDefinition* definition = getInstrumentDefinition(InstrumentType::Sintered);
    FXName* names = instrumentGroupNames[(int)InstrumentType::Sintered];
    fxGroups[25].fxList = names; fxGroups[25].count = definition->fxCount;
    for (int i = 0; i < definition->fxCount; ++i) { names[i].fx = (FX)definition->fxList[i].fx; strcpy(names[i].name, definition->fxList[i].name); }
  }
  for (int group = 28; group < 29; ++group) {
    InstrumentType type = fxGroups[group].instType;
    const InstrumentDefinition* definition = getInstrumentDefinition(type);
    FXName* names = instrumentGroupNames[(int)type];
    fxGroups[group].fxList = names; fxGroups[group].count = definition->fxCount;
    for (int i = 0; i < definition->fxCount; ++i) { names[i].fx = (FX)definition->fxList[i].fx; strcpy(names[i].name, definition->fxList[i].name); }
  }

  for (int index = 0; index < fxGroupCount; ++index) {
    auto type = fxGroups[index].instType;
    if (type != InstrumentType::Monk && type != InstrumentType::SoundFont &&
        type != InstrumentType::AudioIn && type != InstrumentType::Layer &&
        type != InstrumentType::Bass808 && type != InstrumentType::DigiSophie &&
        type != InstrumentType::Clap && type != InstrumentType::EMX) continue;
    const auto* definition = getInstrumentDefinition(type);
    auto* names = instrumentGroupNames[(int)type];
    auto& group = fxGroups[index];
    group.fxList = names; group.count = definition->fxCount;
    for (int i = 0; i < definition->fxCount; ++i) {
      names[i].fx = (FX)definition->fxList[i].fx;
      strcpy(names[i].name, definition->fxList[i].name);
    }
  }

  for(int group=14;group<25;++group) {
    auto type=fxGroups[group].instType;auto* names=instrumentGroupNames[int(type)];int count=0;
    for(int g=genericModFMBrightness;g<genericModFirstDirectFM;++g)if(const auto* d=instrumentNativeModDestination(type,g)) {
      if(g==genericModFMBrightness||(g>=genericModFMTime&&g<=genericModFMLFODepth))continue;
      names[count].fx=FX(d->fx);
      const char* labels[]={"FBR","FFB","CMD","CNR","CND","CNS","CSP","CSS","CSD","CEI","CEP","CED","FO1","FO2","FO3","FO4","FO5","FO6","SCP","SCT","SRN","SWV","SFI","SMR","SRG","SSY","FET","FTD","FDT","FHR","FLR","FLD","SAT","SDE","SSU","SRL","SPR"};
      strcpy(names[count++].name,labels[g-genericModFMBrightness]);
      if(g==genericModFMFeedback){names[count-1].fx=fxFBK;strcpy(names[count-1].name,"FBK");}
      if(g>=genericModFMOperator1&&g<=genericModFMOperator6) {
        names[count-1].fx=FX(fxOL1+g-genericModFMOperator1);
        snprintf(names[count-1].name,sizeof(names[count-1].name),"OL%d",g-genericModFMOperator1+1);
      }
    }
    for(int fx=fxOAR;fx<=fxLEN;++fx)if(instrumentFXAvailable(type,fx)) {
      names[count].fx=FX(fx);strcpy(names[count++].name,directFMName(fx));
    }
    fxGroups[group].fxList=names;fxGroups[group].count=count;
  }

  for (int g = 0; g < fxGroupCount; g++) {
    for (int i = 0; i < fxGroups[g].count; i++) {
      FXId fx = fxGroups[g].fxList[i].fx;
      strcpy(fxNames[fx].name, fxGroups[g].fxList[i].name);
      fxNames[fx].fx = fx;
    }
  }
}

// Initialize project
void projectInit(Project* p) {
  memset(p, 0, sizeof(Project));

  // Title
  strcpy(p->title, "");
  strcpy(p->author, "");
  // Period pitch is the hardware-validated default for AY and modern engines.
  p->linearPitch = 0;
  p->signedTrackSpeed = 1;
  p->perceptualEffects = 1;
  p->scaleApply = 1;
  p->scaleMode = 0;
  p->scaleTracksMask = 0xff;
  p->scaleRoot = 0;
  p->scalePreset = scaleChromatic;
  p->scaleCustomMask = 0x0fff;
  for (int i = 0; i < PROJECT_MAX_TRACKS; i++) {
    p->trackVolume[i] = 100;
    p->trackPan[i] = 128;
    p->trackTilt[i] = 0x80;
  }
  p->tiltPivotHz = 1000;
  instrumentEQDefaults(&p->masterEQ);
  for (auto& eq : p->eqBanks) instrumentEQDefaults(&eq);
  p->reverbReturn = 100;
  p->reverbTime = 180;
  p->reverbDamping = 160;
  p->reverbFilterCutoffHz = 16000;
  p->reverbHighpassCutoffHz = 150;
  p->reverbAlgorithm = 0;
  p->beadsReverbTime = 180;
  p->beadsReverbTone = 153;
  p->beadsReverbHighpassCutoffHz = 150;
  p->delayReturn = 100;
  p->delayReverbSend = 0;
  p->delayTicks = 12;
  p->delayFeedback = 50;
  p->delayFilterCutoffHz = 12000;
  p->delayAlgorithm = 0;
  p->echoDiffuse = 160;
  p->echoAge = 64;
  p->echoHighpassCutoffHz = 80;
  p->tapeDivision = 2;
  p->tapeHeads = 6;
  p->tapeTone = 160;
  p->tapeFlutter = 25;
  p->tapeSpring = 25;

  // Clean song structure
  for (int c = 0; c < PROJECT_MAX_LENGTH; c++) {
    for (int d = 0; d < PROJECT_MAX_TRACKS; d++) {
      p->song[c][d] = EMPTY_VALUE_16;
      p->songHighlight[c][d] = 0;
    }
  }

  // Clean chains
  for (int c = 0; c < PROJECT_MAX_CHAINS; c++) {
    chainClear(&p->chains[c]);
  }

  // Clean grooves
  for (int c = 0; c < PROJECT_MAX_GROOVES; c++) {
    for (int d = 0; d < 16; d++) {
      p->grooves[c].speed[d] = EMPTY_VALUE_8;
    }
  }

  // Default groove
  p->grooves[0].speed[0] = 6;
  p->grooves[0].speed[1] = 6;

  // Clean phrases
  for (int c = 0; c < PROJECT_MAX_PHRASES; c++) {
    phraseClear(&p->phrases[c]);
  }

  // Clean instruments
  for (int c = 0; c < PROJECT_MAX_INSTRUMENTS; c++) {
    instrumentClear(&p->instruments[c]);
  }

  for (int c = 0; c < PROJECT_MAX_MIDI_CC_MAPPINGS; c++) {
    p->midiCCMappings[c].enabled = 1;
  }

  // Clean tables
  for (int c = 0; c < PROJECT_MAX_TABLES; c++) {
    tableClear(&p->tables[c]);
  }

  // Clean patterns (simplified view) + reset the deferred conversion maps
  for (int c = 0; c < PROJECT_MAX_PATTERNS; c++) {
    patternClear(&p->patterns[c]);
  }
  for (int c = 0; c < PROJECT_MAX_CHAINS; c++) {
    p->chainToPatternMap[c] = EMPTY_VALUE_16;
  }
  for (int c = 0; c < PROJECT_MAX_PATTERNS; c++) {
    p->patternToChainMap[c] = EMPTY_VALUE_16;
  }
  p->viewMode = ViewMode::classic;
  p->playheadMode = PlayheadMode::followPattern;
}

void projectFree(Project* p) {
  if (!p) return;
  for (int i = 0; i < PROJECT_MAX_INSTRUMENTS; i++) {
    getInstrumentFunctions(p->instruments[i].type).free(&p->instruments[i]);
  }
}

///////////////////////////////////////////////////////////////////////////////
// Convenience functions

// Is chain empty?
int8_t chainIsEmpty(Project* project, int chain) {
  for (int c = 0; c < 16; c++) {
    if (project->chains[chain].rows[c].phrase != EMPTY_VALUE_16) return 0;
  }
  return 1;
}

// Is phrase empty?
int8_t phraseIsEmpty(Project* project, int phrase) {
  for (int c = 0; c < 16; c++) {
    if (project->phrases[phrase].rows[c].note != EMPTY_VALUE_8) return 0;
    if (project->phrases[phrase].rows[c].instrument != EMPTY_VALUE_8) return 0;
    if (project->phrases[phrase].rows[c].volume != EMPTY_VALUE_16) return 0;
    for (int d = 0; d < 3; d++) {
      if (project->phrases[phrase].rows[c].fx[d].command != FX_ID_EMPTY) return 0;
      if (project->phrases[phrase].rows[c].fx[d].value != 0) return 0;
    }
  }

  return 1;
}

// Is instrument empty?
int8_t instrumentIsEmpty(Project* project, int instrument) {
  return project->instruments[instrument].type == InstrumentType::none;
}

// Is table empty?
int8_t tableIsEmpty(Project* project, int table) {
  if (project->tables[table].retriggerMode != TableRetriggerMode::instrument) return 0;
  for (int c = 0; c < 16; c++) {
    if (project->tables[table].rows[c].pitchFlag != 0) return 0;
    if (project->tables[table].rows[c].pitchOffset != 0) return 0;
    if (project->tables[table].rows[c].volume != EMPTY_VALUE_8) return 0;
    for (int d = 0; d < 4; d++) {
      if (project->tables[table].rows[c].fx[d].command != FX_ID_EMPTY) return 0;
      if (project->tables[table].rows[c].fx[d].value != 0) return 0;
    }
  }

  return 1;
}

// Is groove empty?
int8_t grooveIsEmpty(Project* project, int groove) {
  for (int c = 0; c < 16; c++) {
    if (project->grooves[groove].speed[c] != EMPTY_VALUE_8) return 0;
  }
  return 1;
}

// Is wavetable empty?
int8_t wavetableIsEmpty(Project* project, int wavetable) {
  for (int c = 0; c < 32; c++) {
    if (project->ayWavetables[wavetable][c] != 0) return 0;
  }
  return 1;
}

// Is pattern empty? (all bars within length have empty phrases)
int8_t patternIsEmpty(Project* project, int pattern) {
  if (pattern < 0 || pattern >= PROJECT_MAX_PATTERNS) return 1;
  Pattern* pat = &project->patterns[pattern];
  int len = pat->length;
  if (len < 1) len = 1;
  if (len > PROJECT_MAX_PATTERN_LENGTH) len = PROJECT_MAX_PATTERN_LENGTH;
  for (int b = 0; b < len; b++) {
    if (pat->bars[b].phrase != EMPTY_VALUE_16) return 0;
  }
  return 1;
}

// Note name in phrase
const char* noteName(Project* project, uint8_t note) {
  if (note == NOTE_OFF) {
    return "OFF";
  } else if (note < project->pitchTable.length) {
    return project->pitchTable.noteNames[note];
  } else {
    return "---";
  }
}

// Get number of tracks for a chip at index
int projectGetChipTracks(Project* p, int chipIndex) {
  return 1;
}

// Get total number of tracks for the project
int projectGetTotalTracks(Project* p) {
  int totalTracks = 0;
  for (int i = 0; i < p->chipsCount; i++) {
    totalTracks += projectGetChipTracks(p, i);
  }
  return totalTracks;
}

// Clear a single phrase with proper initialization
void phraseClear(Phrase* phrase) {
  for (int d = 0; d < 16; d++) {
    phrase->rows[d].note = EMPTY_VALUE_8;
    phrase->rows[d].instrument = EMPTY_VALUE_8;
    phrase->rows[d].volume = EMPTY_VALUE_16;
    for (int e = 0; e < 3; e++) {
      phrase->rows[d].fx[e] = {FX_ID_EMPTY, 0};
    }
  }
}

// Clear a single chain with proper initialization
void chainClear(Chain* chain) {
  for (int d = 0; d < 16; d++) {
    chain->rows[d].phrase = EMPTY_VALUE_16;
    chain->rows[d].transpose = 0;
  }
}

// Clear a single instrument with proper initialization
void instrumentClear(Instrument* instrument) {
  getInstrumentFunctions(instrument->type).free(instrument);
  getInstrumentFunctions(InstrumentType::none).init(instrument);
}

// Clear a single pattern with proper initialization
void patternClear(Pattern* pattern) {
  pattern->length = PROJECT_DEFAULT_PATTERN_LENGTH;
  for (int b = 0; b < PROJECT_MAX_PATTERN_LENGTH; b++) {
    pattern->bars[b].phrase = EMPTY_VALUE_16;
    pattern->bars[b].transpose = 0;
  }
}

// Clear a single table with proper initialization
void tableClear(Table* table) {
  table->retriggerMode = TableRetriggerMode::instrument;
  for (int d = 0; d < 16; d++) {
    table->rows[d].pitchFlag = 0;
    table->rows[d].pitchOffset = 0;
    table->rows[d].volume = EMPTY_VALUE_8;
    for (int e = 0; e < 4; e++) {
      table->rows[d].fx[e] = {FX_ID_EMPTY, 0};
    }
  }
}
