#include "screen_instrument.h"
#include "edit_history.h"
#include "field_style.h"
#include "corelib_gfx.h"
#include "utils.h"
#include "model_catalog.h"
#include <string.h>

static int engineButtonDown;
static bool digiSophie() { return chipnomadState->project.instruments[cInstrument].type == InstrumentType::DigiSophie; }
static int lastModel() { return digiSophie() ? 3 : (int)DrumSynthEngine::totalCount - 1; }

static void setEngine(int value) {
  auto& d = chipnomadState->project.instruments[cInstrument].chip.drumSynth;
  if (!digiSophie() && value == (int)DrumSynthEngine::clap && d.engine != DrumSynthEngine::clap)
    d.fm = drumSynthClapSlapsControl(4);
  d.engine = (DrumSynthEngine)value;
}
static void selectEngine(int value) {
  EditHistoryScope history("Instrument model");
  if (!editHistoryCaptureModel(cInstrument)) return;
  setEngine(value);
  projectModified = 1;
  screenSetup(&screenInstrument, cInstrument);
}
static void cancelEngineSelection() { screenSetup(&screenInstrument, cInstrument); }
static void openEngineSelection() {
  InstrumentDrumSynth* d = &chipnomadState->project.instruments[cInstrument].chip.drumSynth;
  static const SelectionItem sophieModels[] = {
    {"FUSE", 0, NULL, 0}, {"BOOM", 1, NULL, 0}, {"PIPE", 2, NULL, 0}, {"SHARD", 3, NULL, 0}
  };
  selectionPopupSetup(digiSophie() ? "DIGISOPHIE MODEL" : "BOGIE MODEL",
    digiSophie() ? sophieModels : drumSynthCategories, digiSophie() ? 4 : drumSynthCategoryCount,
    (int)d->engine, selectEngine, cancelEngineSelection);
  screenSetup(&screenSelectionPopup, 0);
}

static const char* engineName(DrumSynthEngine e) {
  if (digiSophie()) return digiSophieModelName((int)e);
  static const char* names[] = {"KICK", "SNARE", "HAT", "CLAP", "TOM", "RIM", "FM", "NOISE", "COWBELL", "CYMBAL", "SHAKER", "CLAVE", "HAT2"};
  return (int)e < (int)DrumSynthEngine::totalCount ? names[(int)e] : "KICK";
}
static const char* macroName(DrumSynthEngine e, int macro) {
  static const char* sophie[] = {"Decay", "Color", "Sweep", "Metal", "FBK", "Fold"};
  if (digiSophie()) return sophie[macro];
  static const char* generic[] = {"Decay", "Tone", "Sweep", "Noise", "FM", "Drive"};
  static const char* kick[] = {"Decay", "Tone", "Sweep", "Click", "Harm", "Drive"};
  static const char* snare[] = {"Decay", "Tone", "Snap", "Wire", "Body", "Drive"};
  static const char* hat[] = {"Decay", "Tone", "PtchEnv", "Noise", "Metal", "Drive"};
  static const char* hat2[] = {"Decay", "Tone", "Shimmer", "Attack", "Metal", "Drive"};
  static const char* clap[] = {"Decay", "Tone", "Spacing", "Width", "Slaps", "Drive"};
  static const char* tom[] = {"Decay", "Tone", "Sweep", "Noise", "Harm", "Drive"};
  static const char* rim[] = {"Decay", "Tone", "Sweep", "Noise", "Ratio", "Drive"};
  static const char* fm[] = {"Decay", "Ratio", "PtchEnv", "Noise", "Index", "Drive"};
  static const char* noise[] = {"Decay", "OscPtch", "Color", "Level", "ToneMix", "Drive"};
  static const char* cowbell[] = {"Decay", "Detune", "PtchEnv", "Noise", "X-Mod", "Drive"};
  static const char* cymbal[] = {"Decay", "Tone", "PtchEnv", "Noise", "Metal", "Drive"};
  static const char* shaker[] = {"Decay", "Rate", "Motion", "Noise", "ToneMix", "Drive"};
  static const char* clave[] = {"Decay", "Tone", "PtchEnv", "Noise", "Ratio", "Drive"};
  const char* const* names = e == DrumSynthEngine::kick ? kick : e == DrumSynthEngine::snare ? snare :
    e == DrumSynthEngine::hat ? hat : e == DrumSynthEngine::hat2 ? hat2 : e == DrumSynthEngine::clap ? clap : e == DrumSynthEngine::tom ? tom :
    e == DrumSynthEngine::rim ? rim : e == DrumSynthEngine::fm ? fm : e == DrumSynthEngine::noise ? noise :
    e == DrumSynthEngine::cowbell ? cowbell : e == DrumSynthEngine::cymbal ? cymbal :
    e == DrumSynthEngine::shaker ? shaker : e == DrumSynthEngine::clave ? clave : generic;
  return names[macro];
}
static uint8_t* macro(InstrumentDrumSynth* d, int index) {
  uint8_t* values[] = {&d->decay, &d->tone, &d->sweep, &d->noise, &d->fm, &d->drive};
  return index >= 0 && index < 6 ? values[index] : NULL;
}
static int columns(int row) { return row < 3 ? instrumentCommonColumnCount(row) : row == 3 ? 1 : row <= 8 ? 2 : 1; }
static void drawStatic(void) {
  instrumentCommonDrawStatic(); InstrumentDrumSynth* d = &chipnomadState->project.instruments[cInstrument].chip.drumSynth;
  gfxSetFgColor(appSettings.colorScheme.textTitles); gfxPrint(0, 6, "Model"); gfxPrint(0, 7, "SOUND");
  gfxSetFgColor(appSettings.colorScheme.textLabel);
  for (int i = 0; i < 6; ++i) gfxPrint(0, 8 + i, drumSynthMacroUsed(d->engine, i) ? macroName(d->engine, i) : "---");
  instrumentCommonDrawVoicePostStatic(0);
}
static void drawCursor(int col, int row) {
  if (row < 3) { instrumentCommonDrawCursor(col, row); return; }
  if (col && row >= 4 && row <= 8) { instrumentCommonDrawVoicePostCursor(col, row); return; }
  if (row == 3) gfxCursor(kColumnValueX[0], 6, 3 + strlen(engineName(chipnomadState->project.instruments[cInstrument].chip.drumSynth.engine))); else if (!col) gfxCursor(kColumnValueX[0], row + 4, kFieldNumberWidth);
}
static void drawField(int col, int row, CellState state) {
  if (row < 3) { instrumentCommonDrawField(col, row, state); return; }
  InstrumentDrumSynth* d = &chipnomadState->project.instruments[cInstrument].chip.drumSynth;
  if (col && row >= 4 && row <= 8) { instrumentCommonDrawVoicePostField(col, row, state, d); return; }
  // The selected field's label lights up with its value; Model is a title.
  const bool used = row > 3 && drumSynthMacroUsed(d->engine, row - 4);
  if (row == 3) {
    gfxSetFgColor(state == CellState::focus ? appSettings.colorScheme.cursor : appSettings.colorScheme.textTitles);
    gfxPrint(0, 6, "Model");
  } else {
    fieldDrawLabel(0, row + 4, used ? macroName(d->engine, row - 4) : "---", state);
  }
  gfxSetFgColor(fieldValueColor(state));
  // Macro fields share their rows with the filter column: only clear up to it.
  const int x = kColumnValueX[0];
  gfxClearRect(x, row == 3 ? 6 : row + 4, row == 3 ? 34 - x : kFieldNumberWidth, 1);
  if (row == 3) {
    gfxPrintf(x, 6, "%02d", (int)d->engine);
    gfxSetFgColor(fieldNameColor(state));
    gfxPrint(x + 3, 6, engineName(d->engine));
  } else if (used) {
    if (uint8_t* value = macro(d, row - 4)) {
      const bool slaps = !digiSophie() && d->engine == DrumSynthEngine::clap && row == 8;
      fieldDrawNumber(x, row + 4, slaps ? drumSynthClapSlaps(*value) : *value, state,
        slaps ? *value / 255.0f : -1.0f, false, instrumentLivePosition(liveSource1 + row - 4));
    }
  } else gfxPrint(x, row + 4, "--");
}
bool instrumentDrumSynthLiveCell(int control, int* col, int* row) {
  // The model's macros; unused ones show no value.
  if (control < liveSource1 || control > liveSource6) return false;
  if (!drumSynthMacroUsed(chipnomadState->project.instruments[cInstrument].chip.drumSynth.engine, control - liveSource1)) return false;
  *col = 0;
  *row = 4 + control - liveSource1;
  return true;
}
static int onEdit(int col, int row, CellEditAction action) {
  if (row < 3) return instrumentCommonOnEdit(col, row, action);
  InstrumentDrumSynth* d = &chipnomadState->project.instruments[cInstrument].chip.drumSynth;
  if (col && row >= 4 && row <= 8) { int ok = instrumentCommonOnEditVoicePost(col, row, action, d); if (ok) projectModified = 1; return ok; }
  int ok;
  if (!digiSophie() && d->engine == DrumSynthEngine::clap && !col && row == 8) {
    uint8_t slaps = drumSynthClapSlaps(d->fm);
    ok = edit8noLast(action, &slaps, 1, 1, 8);
    if (ok && slaps != drumSynthClapSlaps(d->fm)) d->fm = drumSynthClapSlapsControl(slaps);
  } else if (row == 3) {
    uint8_t engine = (uint8_t)d->engine;
    ok = edit8noLast(action, &engine, 1, 0, lastModel());
    if (ok) setEngine(engine);
  } else ok =
    (drumSynthMacroUsed(d->engine, row - 4) && macro(d, row - 4) ? edit8noLast(action, macro(d, row - 4), 16, 0, 255) : 0);
  if (ok) { projectModified = 1; screenFullRedraw(&screenInstrumentDrumSynth); }
  return ok;
}
static int onInput(int isKeyDown, int keys, int) {
  if (screenInstrumentDrumSynth.cursorRow != 3) { engineButtonDown = 0; return 0; }
  PopupEditInput input = popupEditInput(isKeyDown, keys, &engineButtonDown);
  if (input == PopupEditInput::cycle) {
    uint8_t engine = (uint8_t)chipnomadState->project.instruments[cInstrument].chip.drumSynth.engine;
    cycle8(&engine, keys == (keyEdit | keyRight) ? 1 : -1, 0, lastModel(), 0);
    setEngine(engine);
    projectModified = 1; screenFullRedraw(&screenInstrumentDrumSynth); return 1;
  }
  if (input == PopupEditInput::hold) return 1;
  if (input == PopupEditInput::open) { openEngineSelection(); return 1; }
  return 0;
}
ScreenData screenInstrumentDrumSynth = {
  .rows = 10, .cursorRow = 0, .cursorCol = 0, .topRow = 0, .selectMode = -1,
  .selectStartRow = 0, .selectStartCol = 0, .selectAnchorRow = 0, .selectAnchorCol = 0,
  .playbackLevel = ScreenPlaybackLevel::none, .getColumnCount = columns,
  .drawStatic = drawStatic, .drawCursor = drawCursor, .drawSelection = NULL,
  .drawRowHeader = NULL, .drawColHeader = NULL, .drawField = drawField, .onEdit = onEdit,
  .onInput = onInput, .onRawInput = NULL, .isCellValid = NULL, .getLoopRange = NULL,
};
