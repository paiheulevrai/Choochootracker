#include "screens.h"
#include "common.h"
#include "corelib_gfx.h"
#include "utils.h"
#include "chipnomad_lib.h"
#include "project_utils.h"
#include "screen_instrument.h"
#include "selection_popup.h"
#include "field_style.h"
#include <math.h>
#include <string.h>

// Two adjacent columns, each with two eight-field blocks. Content rows
// 2..9 and 11..18 leave a gap between blocks and keep the message footer free.
// Column 0 edits Mod1/Mod2; column 1 edits Mod3/Mod4.

#define COL_LEFT_X    0
#define COL_LEFT_VAL  7
#define COL_RIGHT_X   17
#define COL_RIGHT_VAL 24

#define ROW_TOTAL 16
#define ROWS_PER_MOD 8

static SelectionItem destinationCategories[8];
static SelectionItem sourceCategories[5];
static SelectionItem insertDestinations[16];
static char insertLabels[16][64];
static char insertHelpers[16][64];
static const SelectionItem envelopeSources[] = {{"ADSR", (int)ModulationType::ADSR, NULL, 0}, {"AHD", (int)ModulationType::AHD, NULL, 0}};
static const SelectionItem lfoSources[] = {{"LFO", (int)ModulationType::LFO, NULL, 0}, {"syncLFO", (int)ModulationType::SLFO, NULL, 0}, {"slowLFO", (int)ModulationType::SlowLFO, NULL, 0}, {"FAST LFO", (int)ModulationType::FLFO, NULL, 0}};
static const SelectionItem stickSources[] = {{"LINEAR", (int)ModulationType::StickLinear, NULL, 0}, {"RATE", (int)ModulationType::StickRate, NULL, 0}};
enum { sequencePitchSelection = -10, sequenceVolumeSelection, sequenceGateSelection };
enum { audioEnvelopeSelection = -20, audioSignalSelection };
static const SelectionItem audioSources[] = {
  {"ENV FOLLOWER", audioEnvelopeSelection, NULL, 0}, {"AUDIO", audioSignalSelection, NULL, 0}
};
static const SelectionItem sequenceSources[] = {
  {"PITCH", sequencePitchSelection, NULL, 0}, {"VOL", sequenceVolumeSelection, NULL, 0}, {"TRANCE GATE", sequenceGateSelection, NULL, 0}
};
static SelectionItem engineDestinations[96];
static SelectionItem sendDestinations[3];
static SelectionItem parameterDestinations[16];
static SelectionItem wavetableDestinations[4];
static SelectionItem envelopeDestinations[5];
static SelectionItem triggerDestinations[2];
static char parameterLabels[16][20];
static char parameterHelpers[16][40];
static char wavetableLabels[4][20];
static char wavetableHelpers[4][40];
static int editedModIndex;
static int destinationButtonDown;

static void cycleDestination(Instrument* instrument, Modulation* mod, int direction) {
  if (mod->type == ModulationType::Audio && audioModulationMode(*mod) >= AudioModulationMode::amplitude) {
    mod->destination = mod->destination ? 0 : 1;
    return;
  }
  int previous = mod->destination;
  do {
    cycle8(&mod->destination, direction, 0, instrumentModDestinationMax(instrument->type), 1);
  } while (!modulationSequenceDestinationAllowed(instrument, mod, mod->destination) && mod->destination != previous);
}

static void setModulationType(Modulation* mod, ModulationType type, int modIndex) {
  ModulationType oldType = mod->type;
  mod->type = type;
  if (oldType == type) return;
  mod->destination = 0;
  mod->amount = 0;
  if (modulationIsLiveStick(oldType) && modulationIsLiveStick(type)) return;
  mod->p1 = modulationIsLiveStick(type) ? modIndex : 0;
  mod->p2 = type == ModulationType::StickRate ? 24 : 0;
  mod->p3 = type == ModulationType::ADSR ? 255 :
            ((type == ModulationType::FLFO || type == ModulationType::SlowLFO) ? 0 : (type == ModulationType::SLFO ? 24 : 6));
  mod->p4 = type == ModulationType::SLFO ? 4 : 0;
  mod->p5 = 0;
  if (type == ModulationType::Audio) {
    mod->p2 = 16;
    mod->p3 = 80;
    mod->p4 = 64;
  }
}

static void sourceSelected(int value) {
  Modulation* mod = &chipnomadState->project.instruments[cInstrument].modulation[editedModIndex];
  const Modulation previous = *mod;
  if (value == audioEnvelopeSelection || value == audioSignalSelection) {
    setModulationType(mod, ModulationType::Audio, editedModIndex);
    if (value == audioEnvelopeSelection) mod->p5 = (uint8_t)AudioModulationMode::envelope;
    else if (audioModulationMode(*mod) == AudioModulationMode::envelope)
      mod->p5 = (uint8_t)AudioModulationMode::wave;
  } else if (value >= sequencePitchSelection && value <= sequenceGateSelection) {
    setModulationType(mod, ModulationType::Sequence, editedModIndex);
    mod->p1 = static_cast<uint8_t>(value - sequencePitchSelection);
    mod->p2 = static_cast<uint8_t>(SequenceMode::normal);
    if (mod->p1 == static_cast<uint8_t>(SequenceSource::tranceGate)) sequenceGateDefaults(mod);
  } else {
    setModulationType(mod, static_cast<ModulationType>(value), editedModIndex);
  }
  if ((mod->type == ModulationType::Audio && previous.p5 != mod->p5) ||
      (mod->type == ModulationType::Sequence && previous.p1 != mod->p1)) {
    mod->destination = 0;
    mod->amount = 0;
  }
  projectModified = 1;
  screenSetup(&screenModulation, cInstrument);
}

static void sourceCancelled() { screenSetup(&screenModulation, cInstrument); }

static void openSourcePopup(int modIndex) {
  editedModIndex = modIndex;
  sourceCategories[0] = {"ENVELOPES", -1, envelopeSources, 2};
  sourceCategories[1] = {"LFO", -1, lfoSources, 4};
  sourceCategories[2] = {"STICKS", -1, stickSources, 2};
  sourceCategories[3] = {"SEQUENCE", -1, sequenceSources, 3};
  sourceCategories[4] = {"TRK AUDIO", -1, audioSources, 2};
  const auto& mod = chipnomadState->project.instruments[cInstrument].modulation[modIndex];
  selectionPopupSetup("SOURCE", sourceCategories, 5,
    mod.type == ModulationType::Audio
      ? (audioModulationMode(mod) == AudioModulationMode::envelope ? audioEnvelopeSelection : audioSignalSelection)
      : (int)mod.type,
    sourceSelected, sourceCancelled);
  screenSetup(&screenSelectionPopup, 0);
}

static void destinationSelected(int value) {
  chipnomadState->project.instruments[cInstrument].modulation[editedModIndex].destination = value;
  projectModified = 1;
  screenSetup(&screenModulation, cInstrument);
}

static void destinationCancelled() { screenSetup(&screenModulation, cInstrument); }

static const char* modulationParameterName(ModulationType type, int parameter) {
  static const char* adsr[] = {"Attack", "Decay", "Sustain", "Release"};
  static const char* ahd[] = {"Attack", "Hold", "Decay", ""};
  static const char* lfo[] = {"Shape", "Trigger", "Rate", "", "Wavetable"};
  static const char* slowLfo[] = {"Shape", "Trigger", "Period step", "", "Wavetable"};
  static const char* slfo[] = {"Shape", "Trigger", "Ticks", "Multiplier", "Wavetable"};
  static const char* flfo[] = {"Shape", "Trigger", "Frequency", "", "Wavetable"};
  static const char* stick[] = {"Axis", "", "", "", ""};
  static const char* stickRate[] = {"Axis", "Ticks", "", "", ""};
  static const char* sequence[] = {"Source", "Mode", "", "", ""};
  static const char* audio[] = {"Track", "Attack", "Release", "Sensitivity", "Mode"};
  const char* const* names = lfo;
  if (type == ModulationType::ADSR) names = adsr;
  else if (type == ModulationType::AHD) names = ahd;
  else if (type == ModulationType::SLFO) names = slfo;
  else if (type == ModulationType::SlowLFO) names = slowLfo;
  else if (type == ModulationType::FLFO) names = flfo;
  else if (type == ModulationType::StickLinear) names = stick;
  else if (type == ModulationType::StickRate) names = stickRate;
  else if (type == ModulationType::Sequence) names = sequence;
  else if (type == ModulationType::Audio) names = audio;
  return names[parameter];
}

static const char* stickAxisName(uint8_t axis) {
  static const char* names[] = {"LVert ", "LHoriz", "RVert ", "RHoriz"};
  return names[axis < static_cast<uint8_t>(StickAxis::totalCount) ? axis : 0];
}

static void openDestinationPopup(int modIndex) {
  Instrument* instrument = &chipnomadState->project.instruments[cInstrument];
  InstrumentFunctions functions = getInstrumentFunctions(instrument->type);
  editedModIndex = modIndex;
  const auto& modulation = instrument->modulation[modIndex];
  const auto mode = audioModulationMode(modulation);
  if (modulation.type == ModulationType::Audio && mode >= AudioModulationMode::amplitude) {
    static SelectionItem destinations[2];
    destinations[0] = {"OFF", 0, NULL, 0};
    destinations[1] = {"OUTPUT", 1, NULL, 0};
    selectionPopupSetup("DESTINATION", destinations, 2, modulation.destination, destinationSelected, destinationCancelled);
    screenSetup(&screenSelectionPopup, 0);
    return;
  }
  int engineDestinationCount = 0;
  for (int i = 0; i <= functions.modDestinationsCount; ++i)
    if (modulationSequenceDestinationAllowed(instrument, &instrument->modulation[modIndex], i))
      engineDestinations[engineDestinationCount++] = {instrumentModDestinationNameForInstrument(instrument, i), i, NULL, 0};
  int firstGeneric = functions.modDestinationsCount + 1;
  for(int g=genericModFMBrightness;g<genericModTotalCount;++g)
    if(const auto* d=instrumentNativeModDestination(instrument->type,g))
      if(modulationSequenceDestinationAllowed(instrument,&instrument->modulation[modIndex],firstGeneric+g))engineDestinations[engineDestinationCount++]={d->name,firstGeneric+g,NULL,0};
  if (instrument->type == InstrumentType::Clap) {
    for (int slot = 0; slot < instrument->chip.clap.parameterCount &&
         engineDestinationCount < (int)(sizeof(engineDestinations) / sizeof(engineDestinations[0])); ++slot) {
      const int destination = firstGeneric + clapParameterModDestination(slot);
      if (modulationSequenceDestinationAllowed(instrument,
          &instrument->modulation[modIndex], destination))
        engineDestinations[engineDestinationCount++] = {
          instrumentModDestinationNameForInstrument(instrument, destination),
          destination, NULL, 0
        };
    }
    for (int slot = 0; slot < 4 &&
         engineDestinationCount < (int)(sizeof(engineDestinations) / sizeof(engineDestinations[0])); ++slot) {
      if (!(instrument->chip.clap.adsrParameterMask & (1u << slot))) continue;
      const int destination = firstGeneric + genericModFirstClapADSR + slot;
      if (modulationSequenceDestinationAllowed(instrument,
          &instrument->modulation[modIndex], destination))
        engineDestinations[engineDestinationCount++] = {
          instrumentModDestinationNameForInstrument(instrument, destination),
          destination, NULL, 0
        };
    }
  }
  if (instrument->type != InstrumentType::Midi)
    engineDestinations[engineDestinationCount++] = {"PAN", firstGeneric + genericModInstrumentPan, NULL, 0};
  sendDestinations[0] = {"REVERB SEND", firstGeneric + genericModReverbSend, NULL, 0};
  sendDestinations[1] = {"DELAY SEND", firstGeneric + genericModDelaySend, NULL, 0};
  sendDestinations[2] = {"TRACK PAN", firstGeneric + genericModTrackPan, NULL, 0};
  for (int i = 0; i < 16; ++i) {
    int destination = firstGeneric + genericModFirstParameter + i;
    int mod = i / 4;
    const char* parameter = modulationParameterName(instrument->modulation[mod].type, i % 4);
    snprintf(parameterLabels[i], sizeof(parameterLabels[i]), "M%d %s", mod + 1, parameter);
    snprintf(parameterHelpers[i], sizeof(parameterHelpers[i]), "Mod %d target: %s", mod + 1, parameter);
    parameterDestinations[i] = {parameterLabels[i], destination, NULL, 0, parameterHelpers[i]};
  }
  for (int i = 0; i < 4; ++i) {
    int destination = firstGeneric + genericModFirstP5 + i;
    snprintf(wavetableLabels[i], sizeof(wavetableLabels[i]), "M%d Wavetable", i + 1);
    snprintf(wavetableHelpers[i], sizeof(wavetableHelpers[i]), "Mod %d target: AY wavetable index", i + 1);
    wavetableDestinations[i] = {wavetableLabels[i], destination, NULL, 0, wavetableHelpers[i]};
  }
  static const char* envelopeNames[] = {"ATTACK", "DECAY", "SUSTAIN", "RELEASE", "SHAPE"};
  static const char* triggerNames[] = {"DECAY", "COLOR"};
  for (int i = 0; i < 5; ++i)
    envelopeDestinations[i] = {envelopeNames[i], firstGeneric + genericModEnvelopeAttack + i, NULL, 0};
  for (int i = 0; i < 2; ++i)
    triggerDestinations[i] = {triggerNames[i], firstGeneric + genericModTriggerDecay + i, NULL, 0};

  int categoryCount = 0;
  destinationCategories[categoryCount++] = {"ENGINE", -1, engineDestinations, engineDestinationCount};
  destinationCategories[categoryCount++] = {"MIXER TRACK", -1, sendDestinations, 3};
  destinationCategories[categoryCount++] = {"MODULATORS", -1, parameterDestinations, 16};
  destinationCategories[categoryCount++] = {"LFO TABLES", -1, wavetableDestinations, 4};
  if (functions.supportsVoicePost) {
    destinationCategories[categoryCount++] = {"ADSR", -1, envelopeDestinations, 5};
    if (functions.supportsTrigger)
      destinationCategories[categoryCount++] = {"TRIGGER", -1, triggerDestinations, 2};
  }
  int insertCount = 0;
  for (int i = 0; i < 16; ++i) {
    const auto& c = chipnomadState->project.trackInserts[*pSongTrack][i/8];
    const auto& d = insertDescriptor(c.module);
    if (!insertParameterModulatable(c.module, i % 8, c.values[0])) continue;
    snprintf(insertHelpers[i],sizeof(insertHelpers[i]),"F%d%d TF%d %s: %s",i/8+1,i%8+1,i/8+1,d.name,i%8<d.count?d.parameters[i%8].name:"Inactive");
    const char* parameter = d.parameters[i % 8].name;
    if (strlen(parameter) > 14) parameter = d.parameters[i % 8].label;
    snprintf(insertLabels[i], sizeof(insertLabels[i]), "F%d%d %s", i / 8 + 1, i % 8 + 1, parameter);
    int destination=firstGeneric+genericModFirstInsert+i;
    insertDestinations[insertCount++]={insertLabels[i],destination,NULL,0,insertHelpers[i]};
  }
  destinationCategories[categoryCount++]={"INSERT FX",-1,insertDestinations,insertCount};
  selectionPopupSetup("DESTINATION", destinationCategories, categoryCount,
    instrument->modulation[modIndex].destination, destinationSelected,
    destinationCancelled);
  screenSetup(&screenSelectionPopup, 0);
}

// Forward declarations for screenData
static int getColumnCount(int row);
static void drawStatic(void);
static void drawCursor(int col, int row);
static void drawRowHeader(int row, CellState state);
static void drawColHeader(int col, CellState state);
static void drawField(int col, int row, CellState state);
static int onEdit(int col, int row, CellEditAction action);
static int isCellValid(int col, int row);
static int onInput(int isKeyDown, int keys, int tapCount);

// ScreenData definition
static ScreenData screenData = {
  .rows = ROW_TOTAL,
  .cursorRow = 0,
  .cursorCol = 0,
  .topRow = 0,
  .selectMode = -1,
  .selectStartRow = 0,
  .selectStartCol = 0,
  .selectAnchorRow = 0,
  .selectAnchorCol = 0,
  .playbackLevel = ScreenPlaybackLevel::none,
  .getColumnCount = getColumnCount,
  .drawStatic = drawStatic,
  .drawCursor = drawCursor,
  .drawSelection = NULL,
  .drawRowHeader = drawRowHeader,
  .drawColHeader = drawColHeader,
  .drawField = drawField,
  .onEdit = onEdit,
  .onInput = onInput,
  .onRawInput = NULL,
  .isCellValid = isCellValid,
  .getLoopRange = NULL,
};

// Map logical row to screen Y
static int rowToY(int row) {
  return screenModulationRowY(row);
}

// Map (col, row) to modulator index (0-3)
static int getModIndex(int col, int row) {
  if (row < ROWS_PER_MOD) return col == 0 ? 0 : 2;  // Top: Mod1 (left), Mod3 (right)
  return col == 0 ? 1 : 3;                // Bottom: Mod2 (left), Mod4 (right)
}

// Row within a modulator block (0-6)
static int getModRow(int row) {
  return row < ROWS_PER_MOD ? row : row - ROWS_PER_MOD;
}

static const char* modTypeName(ModulationType type) {
  switch (type) {
    case ModulationType::ADSR: return "ADSR";
    case ModulationType::AHD:  return "AHD";
    case ModulationType::LFO:  return "LFO";
    case ModulationType::SLFO: return "syncLFO";
    case ModulationType::SlowLFO: return "slowLFO";
    case ModulationType::FLFO: return "FLFO";
    case ModulationType::StickLinear: return "STKLIN";
    case ModulationType::StickRate: return "STKRAT";
    case ModulationType::Sequence: return "SEQ";
    case ModulationType::Audio: return "AUDIO";
    default:      return "?   ";
  }
}

static const char* lfoShapeName(LFOShape shape) {
  switch (shape) {
    case LFOShape::tri:      return "Tri   ";
    case LFOShape::sin:      return "Sin   ";
    case LFOShape::uniTri:   return "UniTri";
    case LFOShape::uniSin:   return "UniSin";
    case LFOShape::rampDown: return "RampDn";
    case LFOShape::rampUp:   return "RampUp";
    case LFOShape::expDown:  return "ExpDn ";
    case LFOShape::expUp:    return "ExpUp ";
    case LFOShape::square:   return "Square";
    case LFOShape::random:   return "Random";
    case LFOShape::wavetable:return "WaveTb";
    default:               return "?     ";
  }
}

static const char* lfoTrigName(LFOTrigger trig) {
  switch (trig) {
    case LFOTrigger::free:   return "Free  ";
    case LFOTrigger::retrig: return "Retrig";
    case LFOTrigger::hold:   return "Hold  ";
    case LFOTrigger::once:   return "Once  ";
    case LFOTrigger::phrase: return "Phrase";
    case LFOTrigger::chain:  return "Chain ";
    default:            return "?     ";
  }
}

// Get the parameter label for a given modulator type and parameter index (0-3)
static const char* paramLabel(const Modulation* mod, int paramIdx) {
  switch (mod->type) {
    case ModulationType::ADSR:
      if (paramIdx == 0) return "Atk";
      if (paramIdx == 1) return "Dec";
      if (paramIdx == 2) return "Sus";
      if (paramIdx == 3) return "Rel";
      break;
    case ModulationType::AHD:
      if (paramIdx == 0) return "Atk";
      if (paramIdx == 1) return "Hold";
      if (paramIdx == 2) return "Dec";
      break;
    case ModulationType::LFO:
    case ModulationType::SlowLFO:
      if (paramIdx == 0) return "Shape";
      if (paramIdx == 1) return "Trig";
      if (paramIdx == 2) return "Period";
      if (paramIdx == 3) return "WaveTb";
      break;
    case ModulationType::SLFO:
      if (paramIdx == 0) return "Shape";
      if (paramIdx == 1) return "Trig";
      if (paramIdx == 2) return "Ticks";
      if (paramIdx == 3) return "Mult";
      if (paramIdx == 4) return "WaveTb";
      break;
    case ModulationType::FLFO:
      if (paramIdx == 0) return "Shape";
      if (paramIdx == 1) return "Trig";
      if (paramIdx == 2) return "Freq";
      if (paramIdx == 3) return "WaveTb";
      break;
    case ModulationType::StickLinear:
      if (paramIdx == 0) return "Axis";
      break;
    case ModulationType::StickRate:
      if (paramIdx == 0) return "Axis";
      if (paramIdx == 1) return "Ticks";
      break;
    case ModulationType::Audio: {
      static const char* labels[] = {"Track", "Atk", "Rel", "Sens", "Mode"};
      const auto mode = audioModulationMode(*mod);
      if ((paramIdx == 1 || paramIdx == 2) && mode != AudioModulationMode::envelope &&
          !(paramIdx == 2 && mode == AudioModulationMode::vocoder)) return "--";
      return paramIdx < 5 ? labels[paramIdx] : NULL;
    }
    case ModulationType::Sequence:
      if (mod->p1 == static_cast<uint8_t>(SequenceSource::tranceGate)) {
        static const char* labels[] = {"Motif", "Rate", "Length", "Trigger", "Accents"};
        return paramIdx < 5 ? labels[paramIdx] : NULL;
      }
      if (paramIdx == 0) return "Source";
      if (paramIdx == 1) return "Mode";
      if (paramIdx == 2) return "Pattern";
      if (paramIdx == 3) return "Rate";
      if (paramIdx == 4) return "Gate";
      break;
    default:
      break;
  }
  return NULL;
}

// How many parameter rows does this modulation type have?
static int paramCount(const Modulation* mod) {
  switch (mod->type) {
    case ModulationType::ADSR: return 4;
    case ModulationType::AHD:  return 3;
    case ModulationType::SlowLFO:
    case ModulationType::LFO:  return mod->p1 == static_cast<uint8_t>(LFOShape::wavetable) ? 4 : 3;
    case ModulationType::SLFO: return mod->p1 == static_cast<uint8_t>(LFOShape::wavetable) ? 5 : 4;
    case ModulationType::FLFO: return mod->p1 == static_cast<uint8_t>(LFOShape::wavetable) ? 4 : 3;
    case ModulationType::StickLinear: return 1;
    case ModulationType::StickRate: return 2;
    case ModulationType::Audio: return audioModulationMode(*mod) == AudioModulationMode::envelope ? 4 : 5;
    case ModulationType::Sequence:
      return mod->p1 == static_cast<uint8_t>(SequenceSource::tranceGate) ? 5 : 2;
    default:      return 0;
  }
}

static int isCellValid(int col, int row) {
  if (chipnomadState->project.instruments[cInstrument].type == InstrumentType::none) return 0;

  int modRow = getModRow(row);
  if (modRow <= 2) return 1; // Type, Dest, Amt always valid

  int modIdx = getModIndex(col, row);
  Modulation* mod = &chipnomadState->project.instruments[cInstrument].modulation[modIdx];
  int paramIdx = modRow - 3;
  return paramIdx < paramCount(mod);
}

static int getColumnCount(int row) {
  return 2;
}

static void drawStatic(void) {
  const ColorScheme cs = appSettings.colorScheme;

  gfxSetFgColor(cs.textTitles);
  gfxPrintf(0, 0, "MODULATION %02X", cInstrument);

  if (chipnomadState->project.instruments[cInstrument].type == InstrumentType::none) return;

  for (int block = 0; block < 2; block++) {
    int baseY = rowToY(block * ROWS_PER_MOD);

    gfxSetFgColor(cs.textTitles);
    gfxPrintf(COL_LEFT_X, baseY, "Mod%d", block == 0 ? 1 : 2);
    gfxPrintf(COL_RIGHT_X, baseY, "Mod%d", block == 0 ? 3 : 4);

    gfxSetFgColor(cs.textLabel);
    gfxPrint(COL_LEFT_X, baseY + 1, "Dest");
    gfxPrint(COL_LEFT_X, baseY + 2, "Amt");
    gfxPrint(COL_RIGHT_X, baseY + 1, "Dest");
    gfxPrint(COL_RIGHT_X, baseY + 2, "Amt");
  }
}

static void hint(const Modulation* mod, int modRow) {
  if (mod->type != ModulationType::Sequence ||
      mod->p1 != static_cast<uint8_t>(SequenceSource::tranceGate)) return;
  static const char* rateNames[] = {"1/2", "1/2T", "1/2.", "1/4", "1/4T", "1/4.",
                                    "1/8", "1/8T", "1/8.", "1/16", "1/16T", "1/16.",
                                    "1/32", "1/32T", "1/32."};
  uint8_t rate = sequenceGateRate(mod);
  switch (modRow) {
    case 0: screenMessage(0, "Sequence source: Trance Gate"); break;
    case 1: screenMessage(0, "Gate output modulates this destination"); break;
    case 2: screenMessage(0, "Gate modulation depth %hhd", mod->amount); break;
    case 3: {
      char motif[32];
      insertDescribe(motif, sizeof(motif), insertTranceGate, 0, sequenceGatePattern(mod));
      if (sequenceGatePattern(mod) >= tranceGateUserFirst)
        screenMessage(0, "%s  EDIT x2: AY wave", motif);
      else
        screenMessage(0, "Motif: %s", motif);
      break;
    }
    case 4: screenMessage(0, "Rate %s", rateNames[rate > 14 ? 14 : rate]); break;
    case 5: screenMessage(0, "Length %u steps", sequenceGateLength(mod)); break;
    case 6: screenMessage(0, "Trigger resets: free, retrig, phrase, chain"); break;
    case 7: screenMessage(0, "Accents %u across open steps", sequenceGateAccents(mod)); break;
  }
}

// The bar after a field's value: where the value sits in its range, and the
// width of the value it follows. False for fields without one.
static bool valueBar(const Modulation* mod, int modRow, float* position, bool* bipolar, int* valueWidth) {
  *bipolar = false;
  *valueWidth = 2;
  const int paramIdx = modRow - 3;
  if (modRow == 2) {
    *bipolar = true;
    *position = (mod->amount + 128) / 255.0f;
    return true;
  }
  if (paramIdx < 0 || paramIdx >= paramCount(mod)) return false;
  switch (mod->type) {
    case ModulationType::ADSR:
    case ModulationType::AHD:
      *position = (&mod->p1)[paramIdx] / 255.0f;
      return true;
    case ModulationType::Audio:
      *position = (&mod->p1)[paramIdx] / 255.0f;
      return paramIdx == 3 || (paramIdx > 0 && paramIdx < 3 && audioModulationMode(*mod) == AudioModulationMode::envelope) ||
        (paramIdx == 2 && audioModulationMode(*mod) == AudioModulationMode::vocoder);
    case ModulationType::LFO:
    case ModulationType::SlowLFO:
      *position = mod->p3 / 255.0f;
      return paramIdx == 2;
    case ModulationType::SLFO:
      *position = paramIdx == 2 ? mod->p3 / 255.0f : (mod->p4 - 1) / 63.0f;
      return paramIdx == 2 || paramIdx == 3;
    case ModulationType::StickRate:
      *position = (mod->p2 - 1) / 254.0f;
      *valueWidth = 3;
      return paramIdx == 1;
    default:
      return false;
  }
}

static void drawCursor(int col, int row) {
  int y = rowToY(row);
  int valX = col == 0 ? COL_LEFT_VAL : COL_RIGHT_VAL;
  int modRow = getModRow(row);
  int modIdx = getModIndex(col, row);
  Modulation* mod = &chipnomadState->project.instruments[cInstrument].modulation[modIdx];
  hint(mod, modRow);

  float position;
  bool bipolar;
  int valueWidth;
  if (valueBar(mod, modRow, &position, &bipolar, &valueWidth)) {
    gfxCursor(valX, y, valueWidth + kFieldBarWidth);  // the value and its bar
    return;
  }
  switch (modRow) {
    case 0: gfxCursor(valX, y, strlen(mod->type == ModulationType::Sequence &&
                                      mod->p1 == static_cast<uint8_t>(SequenceSource::tranceGate) ? "TGATE" : modTypeName(mod->type))); break;
    case 1: {
      Instrument* inst = &chipnomadState->project.instruments[cInstrument];
      gfxCursor(valX, y, strlen(instrumentModDestinationNameForInstrument(inst, mod->destination)));
      break;
    }
    case 2: gfxCursor(valX, y, 2); break; // Amt
    default:
      if (mod->type == ModulationType::Audio && modRow == 3) {
        gfxCursor(valX, y, 7);
      } else if (mod->type == ModulationType::Audio && modRow == 7) {
        gfxCursor(valX, y, strlen(audioModulationModeName(audioModulationMode(*mod))));
      } else if (((modulationIsTickLFO(mod->type) || mod->type == ModulationType::FLFO) && (modRow - 3) <= 1) ||
          (mod->type == ModulationType::FLFO && modRow == 5) ||
          ((mod->type == ModulationType::StickLinear || mod->type == ModulationType::StickRate) &&
           modRow == 3)) {
        gfxCursor(valX, y, 6);
      } else if (mod->type == ModulationType::StickRate && modRow == 4) {
        gfxCursor(valX, y, 3);
      } else {
        gfxCursor(valX, y, 2); // Hex values
      }
      break;
  }
}

static void drawField(int col, int row, CellState state) {
  if (chipnomadState->project.instruments[cInstrument].type == InstrumentType::none) return;

  int y = rowToY(row);
  int valX = col == 0 ? COL_LEFT_VAL : COL_RIGHT_VAL;
  int labelX = col == 0 ? COL_LEFT_X : COL_RIGHT_X;
  int modRow = getModRow(row);
  int modIdx = getModIndex(col, row);
  Modulation* mod = &chipnomadState->project.instruments[cInstrument].modulation[modIdx];

  // The selected field's label lights up with its value. ModN is a title.
  if (modRow == 0) {
    gfxSetFgColor(state == CellState::focus ? appSettings.colorScheme.cursor : appSettings.colorScheme.textTitles);
    gfxPrintf(labelX, y, "Mod%d", modIdx + 1);
  } else if (modRow <= 2) {
    fieldDrawLabel(labelX, y, modRow == 1 ? "Dest" : "Amt", state);
  }
  // Names (sources, destinations, shapes) and numbers have their own colours.
  gfxSetFgColor(modRow <= 1 ? fieldNameColor(state) : fieldValueColor(state));

  switch (modRow) {
    case 0: // Type (on header row)
      gfxClearRect(valX, y, 8, 1);
      gfxPrint(valX, y, mod->type == ModulationType::Audio
        ? (audioModulationMode(*mod) == AudioModulationMode::envelope ? "ENV FLW" : "AUDIO")
        : mod->type == ModulationType::Sequence &&
          mod->p1 == static_cast<uint8_t>(SequenceSource::tranceGate) ? "TGATE" : modTypeName(mod->type));
      break;
    case 1: // Destination
      gfxClearRect(valX, y, COL_RIGHT_X - COL_LEFT_VAL, 1);
      {
        Instrument* inst = &chipnomadState->project.instruments[cInstrument];
        const auto mode = audioModulationMode(*mod);
        gfxPrint(valX, y, mod->type == ModulationType::Audio && mod->destination && mode >= AudioModulationMode::amplitude
          ? "OUTPUT"
          : instrumentModDestinationNameForInstrument(inst, mod->destination));
      }
      break;
    case 2: // Amount
      gfxClearRect(valX, y, 2, 1);
      gfxPrint(valX, y, byteToHex(mod->amount));
      break;
    default: {
      int paramIdx = modRow - 3;
      if (paramIdx >= paramCount(mod)) break;

      // Draw the label
      gfxClearRect(labelX, y, 6, 1);
      const char* label = paramLabel(mod, paramIdx);
      if (label) fieldDrawLabel(labelX, y, label, state);

      // Draw the value: numbers in the value colour, choices as names
      gfxSetFgColor(fieldValueColor(state));
      gfxClearRect(valX, y, 3 + kFieldBarWidth, 1);
      const bool named = ((modulationIsTickLFO(mod->type) || mod->type == ModulationType::FLFO) && paramIdx <= 1) ||
        (mod->type == ModulationType::Audio && (paramIdx == 0 || paramIdx == 4)) ||
        ((mod->type == ModulationType::StickLinear || mod->type == ModulationType::StickRate) && paramIdx == 0) ||
        (mod->type == ModulationType::Sequence &&
         (mod->p1 == static_cast<uint8_t>(SequenceSource::tranceGate) ? paramIdx == 3 : true));
      if (named) gfxSetFgColor(fieldNameColor(state));

      if (mod->type == ModulationType::AHD || mod->type == ModulationType::ADSR) {
        uint8_t* params = &mod->p1;
        gfxPrint(valX, y, byteToHex(params[paramIdx]));
      } else if (mod->type == ModulationType::Audio) {
        if (paramIdx == 0) gfxPrintf(valX, y, "Track %u", (unsigned)mod->p1 + 1);
        else if (paramIdx == 4) gfxPrint(valX, y, audioModulationModeName(audioModulationMode(*mod)));
        else if ((paramIdx == 1 || paramIdx == 2) && audioModulationMode(*mod) != AudioModulationMode::envelope &&
                 !(paramIdx == 2 && audioModulationMode(*mod) == AudioModulationMode::vocoder)) gfxPrint(valX, y, "--");
        else gfxPrint(valX, y, byteToHex((&mod->p1)[paramIdx]));
      } else if (modulationIsTickLFO(mod->type) || mod->type == ModulationType::FLFO) {
        if (paramIdx == 0) {
          gfxPrint(valX, y, lfoShapeName(static_cast<LFOShape>(mod->p1)));
        } else if (paramIdx == 1) {
          gfxPrint(valX, y, lfoTrigName(static_cast<LFOTrigger>(mod->p2)));
        } else if (paramIdx == 2) {
          if (mod->type == ModulationType::FLFO) gfxPrintf(valX, y, "%5.0f", powf(8000.0f, mod->p3 / 255.0f));
          else gfxPrint(valX, y, byteToHex(mod->p3));
        } else if (paramIdx == 3) {
          gfxPrint(valX, y, byteToHex(mod->type == ModulationType::SLFO ? mod->p4 : mod->p5));
        } else if (paramIdx == 4) {
          gfxPrint(valX, y, byteToHex(mod->p5));
        }
      } else if (mod->type == ModulationType::StickLinear || mod->type == ModulationType::StickRate) {
        if (paramIdx == 0) gfxPrint(valX, y, stickAxisName(mod->p1));
        else if (paramIdx == 1 && mod->type == ModulationType::StickRate) gfxPrintf(valX, y, "%3u", mod->p2);
      } else if (mod->type == ModulationType::Sequence) {
        if (mod->p1 == static_cast<uint8_t>(SequenceSource::tranceGate)) {
          if (paramIdx == 0) gfxPrintf(valX, y, "%02X", sequenceGatePattern(mod));
          else if (paramIdx == 1) gfxPrintf(valX, y, "%u", sequenceGateRate(mod));
          else if (paramIdx == 2) gfxPrintf(valX, y, "%u", sequenceGateLength(mod));
          else if (paramIdx == 3) {
            static const char* names[] = {"Free", "Retrig", "Phrase", "Chain"};
            gfxPrint(valX, y, names[static_cast<uint8_t>(sequenceGateTrigger(mod))]);
          } else if (paramIdx == 4) gfxPrintf(valX, y, "%u", sequenceGateAccents(mod));
        } else if (paramIdx == 0) {
          static const char* names[] = {"Pitch", "Vol", "Trance Gate"};
          gfxPrint(valX, y, names[mod->p1 < static_cast<uint8_t>(SequenceSource::totalCount) ? mod->p1 : 0]);
        } else {
          gfxPrint(valX, y, mod->p2 == static_cast<uint8_t>(SequenceMode::bypass) ? "Bypass" : "Normal");
        }
      }
      break;
    }
  }

  float position;
  bool bipolar;
  int valueWidth;
  if (valueBar(mod, modRow, &position, &bipolar, &valueWidth))
    fieldDrawBar(valX + valueWidth, y, kFieldBarWidth, position, state, bipolar);
}

static int onEdit(int col, int row, enum CellEditAction action) {
  if (chipnomadState->project.instruments[cInstrument].type == InstrumentType::none) return 0;

  int handled = 0;
  int modRow = getModRow(row);
  int modIdx = getModIndex(col, row);
  Modulation* mod = &chipnomadState->project.instruments[cInstrument].modulation[modIdx];

  switch (modRow) {
    case 0: { // Type
      uint8_t type = static_cast<uint8_t>(mod->type);
      uint8_t oldType = type;
      if (action == CellEditAction::tap) {
        openSourcePopup(modIdx);
        return 0;
      }
      if (mod->type == ModulationType::Audio) {
        const bool up = action == CellEditAction::increase || action == CellEditAction::increaseBig;
        const bool down = action == CellEditAction::decrease || action == CellEditAction::decreaseBig;
        if ((up && audioModulationMode(*mod) == AudioModulationMode::envelope) ||
            (down && audioModulationMode(*mod) != AudioModulationMode::envelope)) {
          mod->p5 = (uint8_t)(up ? AudioModulationMode::wave : AudioModulationMode::envelope);
          mod->destination = 0;
          mod->amount = 0;
          screenFullRedraw(&screenData);
          handled = 1;
          break;
        }
      }
      handled = edit8noLast(action, &type, 1, 0, static_cast<uint8_t>(ModulationType::totalCount) - 1);
      if (type == static_cast<uint8_t>(ModulationType::StickVelocity)) {
        type = oldType < type ? static_cast<uint8_t>(ModulationType::StickRate)
                              : static_cast<uint8_t>(ModulationType::StickLinear);
      }
      setModulationType(mod, static_cast<ModulationType>(type), modIdx);
      if (oldType != type) screenFullRedraw(&screenData);
      break;
    }
    case 1: { // Destination
      Instrument* inst = &chipnomadState->project.instruments[cInstrument];
      if (action == CellEditAction::tap) {
        openDestinationPopup(modIdx);
        return 0;
      }
      if (action == CellEditAction::increase || action == CellEditAction::increaseBig) {
        cycleDestination(inst, mod, 1); handled = 1;
      } else if (action == CellEditAction::decrease || action == CellEditAction::decreaseBig) {
        cycleDestination(inst, mod, -1); handled = 1;
      }
      break;
    }
    case 2: // Amount
      handled = editSigned8(action, &mod->amount, 16, -128, 127);
      if (handled) {
        screenMessage(0, "Modulation amount %hhd", mod->amount);
      }
      break;
    default: {
      int paramIdx = modRow - 3;
      if (paramIdx >= paramCount(mod)) break;

      if (mod->type == ModulationType::AHD || mod->type == ModulationType::ADSR) {
        uint8_t* params = &mod->p1;
        handled = edit8noLast(action, &params[paramIdx], 16, 0, 255);
        if (handled) {
          // Full field names for AHD and ADSR
          const char* fullName = NULL;
          if (mod->type == ModulationType::ADSR) {
            const char* adsrNames[] = {"Attack", "Decay", "Sustain", "Release"};
            if (paramIdx < 4) fullName = adsrNames[paramIdx];
          } else if (mod->type == ModulationType::AHD) {
            const char* ahdNames[] = {"Attack", "Hold", "Decay"};
            if (paramIdx < 3) fullName = ahdNames[paramIdx];
          }
          if (fullName) {
            screenMessage(0, "%s %hhu ticks", fullName, params[paramIdx]);
          }
        }
      } else if (mod->type == ModulationType::Audio) {
        if (paramIdx == 4) {
          const auto previous = audioModulationMode(*mod);
          const auto type = chipnomadState->project.instruments[cInstrument].type;
          handled = edit8noLast(action, &mod->p5, 1, 0,
            audioModulationModeSupported(type, AudioModulationMode::ring)
              ? (uint8_t)AudioModulationMode::totalCount - 1 : 1);
          if (mod->p5 == 0) mod->p5 = (uint8_t)AudioModulationMode::wave;
          if (!audioModulationModeValid(mod->p5))
            mod->p5 = (uint8_t)(previous < AudioModulationMode::diode
              ? AudioModulationMode::diode : AudioModulationMode::ring);
          if (handled && audioModulationMode(*mod) != previous) {
            const auto mode = audioModulationMode(*mod);
            if (mode >= AudioModulationMode::amplitude) mod->destination = 1;
            screenMessage(0, "%s%s", audioModulationModeName(mode),
              mode == AudioModulationMode::wave ? ": 8-sample control; CPU heavy" : "");
            screenFullRedraw(&screenData);
          }
        } else if ((paramIdx == 1 || paramIdx == 2) && audioModulationMode(*mod) != AudioModulationMode::envelope &&
                   !(paramIdx == 2 && audioModulationMode(*mod) == AudioModulationMode::vocoder)) {
          screenMessage(MESSAGE_TIME, "ENV: Attack/Release; VOCODER: Release");
          handled = 1;
        } else {
          uint8_t* parameter = &mod->p1 + paramIdx;
          handled = edit8noLast(action, parameter, paramIdx == 0 ? 1 : 16, 0,
            paramIdx == 0 ? chipnomadState->project.tracksCount - 1 : 255);
          if (handled && (paramIdx == 1 || paramIdx == 2))
            screenMessage(0, "%s %.1f ms", paramIdx == 1 ? "Attack" : "Release",
              modulationAudioTimeSeconds(*parameter) * 1000.0f);
          else if (handled && paramIdx == 3) screenMessage(0, "Sensitivity %.2fx", *parameter / 64.0f);
        }
      } else if (modulationIsTickLFO(mod->type) || mod->type == ModulationType::FLFO) {
        if (paramIdx == 0) {
          handled = edit8noLast(action, &mod->p1, 1, 0, static_cast<uint8_t>(LFOShape::totalCount) - 1);
          if (handled) screenFullRedraw(&screenData);
        } else if (paramIdx == 1) {
          handled = edit8noLast(action, &mod->p2, 1, 0, static_cast<uint8_t>(LFOTrigger::totalCount) - 1);
          // No hint for LFO trigger - not adding value
        } else if (paramIdx == 2) {
          handled = edit8noLast(action, &mod->p3, 16, 0, 255);
          if (handled) {
            if (mod->type == ModulationType::FLFO)
              screenMessage(0, "Frequency %.0f Hz", powf(8000.0f, mod->p3 / 255.0f));
            else if (mod->type == ModulationType::SlowLFO) {
              uint32_t ticks = modulationSlowLFOPeriod(mod->p3);
              float tickRate = chipnomadState->project.tickRate;
              unsigned seconds = (unsigned)roundf(ticks / (tickRate > 0 ? tickRate : 50.0f));
              screenMessage(0, "%u:%02u cycle, %u ticks", seconds / 60, seconds % 60, (unsigned)ticks);
            }
            else
              screenMessage(0, "Period %hhu ticks", mod->p3);
          }
        } else if (paramIdx == 3 && mod->type == ModulationType::SLFO) {
          handled = edit8noLast(action, &mod->p4, 1, 1, 64);
          if (handled) screenMessage(0, "%hhu x %hhu ticks", mod->p4, mod->p3);
        } else if ((paramIdx == 3 && mod->type != ModulationType::SLFO) ||
                   (paramIdx == 4 && mod->type == ModulationType::SLFO)) {
          handled = edit8noLast(action, &mod->p5, 16, 0, 255);
          if (handled) screenMessage(0, "AY wavetable %02X", mod->p5);
        }
      } else if (mod->type == ModulationType::StickLinear || mod->type == ModulationType::StickRate) {
        if (paramIdx == 0) {
          handled = edit8noLast(action, &mod->p1, 1, 0, static_cast<uint8_t>(StickAxis::totalCount) - 1);
        } else if (paramIdx == 1 && mod->type == ModulationType::StickRate) {
          handled = edit8noLast(action, &mod->p2, 16, 1, 255);
          if (handled) screenMessage(0, "Rate sweep %u ticks", mod->p2);
        }
      } else if (mod->type == ModulationType::Sequence) {
        if (mod->p1 == static_cast<uint8_t>(SequenceSource::tranceGate)) {
          uint8_t value;
          if (paramIdx == 0) { value = sequenceGatePattern(mod); handled = edit8noLast(action, &value, 1, 0, tranceGateUserFirst + tranceGateUserCount - 1); if (handled) sequenceGateSetPattern(mod, value); }
          else if (paramIdx == 1) { value = sequenceGateRate(mod); handled = edit8noLast(action, &value, 1, 0, 14); if (handled) sequenceGateSetRate(mod, value); }
          else if (paramIdx == 2) { value = sequenceGateLength(mod); handled = edit8noLast(action, &value, 1, 1, tranceGatePatternLengthLimit(sequenceGatePattern(mod))); if (handled) sequenceGateSetLength(mod, value); }
          else if (paramIdx == 3) { value = static_cast<uint8_t>(sequenceGateTrigger(mod)); handled = edit8noLast(action, &value, 1, 0, static_cast<uint8_t>(SequenceGateTrigger::totalCount) - 1); if (handled) sequenceGateSetTrigger(mod, static_cast<SequenceGateTrigger>(value)); }
          else if (paramIdx == 4) { value = sequenceGateAccents(mod); handled = edit8noLast(action, &value, 1, 0, 16); if (handled) sequenceGateSetAccents(mod, value); }
        } else if (paramIdx == 0) {
          handled = edit8noLast(action, &mod->p1, 1, 0, static_cast<uint8_t>(SequenceSource::totalCount) - 1);
        } else if (paramIdx == 1) {
          handled = edit8noLast(action, &mod->p2, 1, 0, static_cast<uint8_t>(SequenceMode::totalCount) - 1);
        }
      }
      break;
    }
  }

  if (handled) projectModified = 1;
  return handled;
}

static void fullRedraw(void) {
  screenFullRedraw(&screenData);
}

static int onInput(int isKeyDown, int keys, int tapCount) {
  if (isKeyDown && keys == keyEdit && tapCount == 2 && getModRow(screenData.cursorRow) == 3) {
    const Modulation& mod = chipnomadState->project.instruments[cInstrument].modulation[
        getModIndex(screenData.cursorCol, screenData.cursorRow)];
    uint8_t pattern = sequenceGatePattern(&mod);
    if (mod.type == ModulationType::Sequence &&
        mod.p1 == static_cast<uint8_t>(SequenceSource::tranceGate) &&
        pattern >= tranceGateUserFirst && pattern < tranceGateUserFirst + tranceGateUserCount) {
      screenAYWavetableOpen(pattern - tranceGateUserFirst, &screenModulation);
      return 1;
    }
  }
  if (getModRow(screenData.cursorRow) == 1) {
    Instrument* instrument = &chipnomadState->project.instruments[cInstrument];
    Modulation* mod = &instrument->modulation[getModIndex(screenData.cursorCol, screenData.cursorRow)];
    PopupEditInput input = popupEditInput(isKeyDown, keys, &destinationButtonDown);
    if (input == PopupEditInput::cycle) {
      cycleDestination(instrument, mod, keys == (keyEdit | keyRight) ? 1 : -1);
      projectModified = 1;
      drawField(screenData.cursorCol, screenData.cursorRow, CellState::focus);
      return 1;
    }
    if (input == PopupEditInput::hold) return 1;
    if (input == PopupEditInput::open) {
      openDestinationPopup(getModIndex(screenData.cursorCol, screenData.cursorRow));
      return 1;
    }
  } else {
    destinationButtonDown = 0;
  }
  if (keys == 0) {
    chipnomadQueuePlaybackStopPreview(chipnomadState, *pSongTrack);
  }

  if (keys == (keyUp | keyShift)) {
    screenInsertFXOpenTrack();
    return 1;
  }
  if (keys == (keyDown | keyShift)) {
    // To Instrument screen
    screenSetup(&screenInstrument, cInstrument);
    return 1;
  } else if (keys == (keyOpt | keyLeft)) {
    if (cInstrument != 0) {
      cInstrument--;
      chipnomadQueuePlaybackStopPreview(chipnomadState, *pSongTrack);
      fullRedraw();
    }
    return 1;
  } else if (keys == (keyOpt | keyRight)) {
    if (cInstrument != PROJECT_MAX_INSTRUMENTS - 1) {
      cInstrument++;
      chipnomadQueuePlaybackStopPreview(chipnomadState, *pSongTrack);
      fullRedraw();
    }
    return 1;
  } else if (keys == (keyOpt | keyUp)) {
    cInstrument += 16;
    if (cInstrument >= PROJECT_MAX_INSTRUMENTS) cInstrument = PROJECT_MAX_INSTRUMENTS - 1;
    chipnomadQueuePlaybackStopPreview(chipnomadState, *pSongTrack);
    fullRedraw();
    return 1;
  } else if (keys == (keyOpt | keyDown)) {
    cInstrument -= 16;
    if (cInstrument < 0) cInstrument = 0;
    chipnomadQueuePlaybackStopPreview(chipnomadState, *pSongTrack);
    fullRedraw();
    return 1;
  } else if (keys == (keyEdit | keyPlay)) {
    if (!instrumentIsEmpty(&chipnomadState->project, cInstrument) && !chipnomadGetPlaybackStatus(chipnomadState)->isPlaying) {
      uint8_t note = instrumentFirstNote(&chipnomadState->project, cInstrument);
      chipnomadQueuePlaybackPreviewNote(chipnomadState, *pSongTrack, note, cInstrument);
    }
    return 1;
  }

  if (screenInput(&screenData, isKeyDown, keys, tapCount)) return 1;

  return 0;
}

static void init(void) {
}

static void setup(int input) {
  if (input != -1) {
    cInstrument = input;
  }
}

static void draw(void) {
}

static void drawRowHeader(int row, CellState state) {}
static void drawColHeader(int col, CellState state) {}

static ScreenPlaybackLevel getPlaybackLevel(void) {
  return ScreenPlaybackLevel::phrase;
}

const AppScreen screenModulation = {
  .init = init,
  .setup = setup,
  .fullRedraw = fullRedraw,
  .draw = draw,
  .onInput = onInput,
  .getPlaybackLevel = getPlaybackLevel
};
