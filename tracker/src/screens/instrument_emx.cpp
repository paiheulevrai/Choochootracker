#include "screen_instrument.h"
#include "edit_history.h"
#include "field_style.h"
#include "corelib_gfx.h"
#include "utils.h"
#include "model_catalog.h"
#include "waveform_display.h"
#include "synth/emx_voice.h"
#include <math.h>
#include <string.h>

static int modelButtonDown;
static Bitmap* previewBitmap;

void instrumentEMXParameterHint(uint8_t model, uint16_t edit1, uint16_t edit2, int parameter) {
  const EMXModel type = static_cast<EMXModel>(model);
  if (type == EMXModel::chordOsc && (parameter == 1 || parameter == 2)) {
    static const char* const chords[] = {
      "Major", "6th", "7th", "Maj7", "Maj7b5", "minor", "m6", "m7",
      "mMaj7", "dim", "dim7", "m7b5", "aug", "aug7", "sus4", "sus7"
    };
    screenMessage(0, "Chord: %s | Voicing: %+d",
                  chords[emxChordIndex(edit1)], emxChordVoicing(edit2));
    return;
  }
  if (type == EMXModel::unisonOsc && parameter == 1) {
    screenMessage(0, "Base detune: max +/-%.1f cents", emxUnisonDetuneCents(edit1));
    return;
  }

  float pitch;
  if (type == EMXModel::tripleVco && parameter == 1) {
    pitch = emxPitchSemitones(edit1);
  } else if (parameter == 2) {
    switch (type) {
      case EMXModel::waveForm: case EMXModel::dualOsc: case EMXModel::unisonOsc:
      case EMXModel::ringMod: case EMXModel::crossMod: case EMXModel::waveShaping:
      case EMXModel::tripleVco:
        pitch = emxPitchSemitones(edit2); break;
      case EMXModel::oscSync: case EMXModel::combOsc:
        pitch = emxWidePitchSemitones(edit2); break;
      case EMXModel::formantOsc:
        pitch = emxFormantOffsetSemitones(edit2); break;
      default: return;
    }
  } else return;
  if (fabsf(pitch) < 0.00005f) pitch = 0.0f;
  screenMessage(0, "Base: %+.2f st (%+.0f cents)", pitch, pitch * 100.0f);
}

static void drawPreview(const InstrumentEMX* emx) {
  if (!previewBitmap) previewBitmap = gfxBitmapCreate(32, 3);
  renderEMXPreview(previewBitmap, emx);
  gfxSetFgColor(appSettings.colorScheme.textInfo);
  gfxDrawBitmap(previewBitmap, 0, 16);
}

static void selectModel(int value) {
  EditHistoryScope history("Instrument model");
  if (!editHistoryCaptureModel(cInstrument)) return;
  InstrumentEMX* emx = &chipnomadState->project.instruments[cInstrument].chip.emx;
  emx->model = (uint8_t)value;
  if (emx->wave >= emxWaveCount(emx->model)) emx->wave = 0;
  projectModified = 1;
  screenSetup(&screenInstrument, cInstrument);
}

static void selectWave(int value) {
  EditHistoryScope history("Instrument waveform");
  if (!editHistoryCaptureModel(cInstrument)) return;
  chipnomadState->project.instruments[cInstrument].chip.emx.wave = (uint8_t)value;
  projectModified = 1;
  screenSetup(&screenInstrument, cInstrument);
}

static void cancelModelSelection() { screenSetup(&screenInstrument, cInstrument); }

static void openModelSelection() {
  InstrumentEMX* emx = &chipnomadState->project.instruments[cInstrument].chip.emx;
  selectionPopupSetup("BLUETRIBE MODEL", emxCategories, emxCategoryCount,
    emx->model, selectModel, cancelModelSelection);
  screenSetup(&screenSelectionPopup, 0);
}

static void openWaveSelection() {
  InstrumentEMX* emx = &chipnomadState->project.instruments[cInstrument].chip.emx;
  int count = 0;
  const SelectionItem* options = emxWaveOptions(emx->model, &count);
  if (!count) return;
  selectionPopupSetup("BLUETRIBE WAVE", options, count, emx->wave, selectWave,
    cancelModelSelection);
  screenSetup(&screenSelectionPopup, 0);
}

static int getColumnCount(int row) {
  if (row < 3) return instrumentCommonColumnCount(row);
  if (row == 3) return 1;
  return row == 9 ? 5 : 2;
}

static bool isFormant(void) {
  return chipnomadState->project.instruments[cInstrument].chip.emx.model == (uint8_t)EMXModel::formantOsc;
}

static int isCellValid(int col, int row) {
  return col || row == 9 || (row < 7 && !(row == 6 && isFormant()));
}

static void drawStatic(void) {
  instrumentCommonDrawStatic();
  gfxSetFgColor(appSettings.colorScheme.textTitles);
  gfxPrint(0, 6, "Model");
  gfxPrint(0, 7, "SOURCE");
  InstrumentEMX* emx = &chipnomadState->project.instruments[cInstrument].chip.emx;
  instrumentCommonDrawVoicePostStatic(1);
  drawPreview(emx);
}

static void drawCursor(int col, int row) {
  screenMessage(0, "");
  if (row < 3) return instrumentCommonDrawCursor(col, row);
  InstrumentEMX* emx = &chipnomadState->project.instruments[cInstrument].chip.emx;
  if (instrumentCommonDrawVoicePostCursor(col, row)) return;
  if (!isCellValid(col, row)) return;
  const int sourceRow = row + (!col && isFormant() && row >= 4 && row <= 5);
  if (!col && (sourceRow == 5 || sourceRow == 6))
    instrumentEMXParameterHint(emx->model, emx->edit1, emx->edit2, sourceRow - 4);
  if (row == 3)
    gfxCursor(kColumnValueX[0], 6, 3 + strlen(emxDisplayName(emx->model)));
  else if (sourceRow == 4) {
    const SelectionItem* options = emxWaveOptions(emx->model, NULL);
    gfxCursor(kColumnValueX[0], 8,
      options ? strlen(options[emx->wave].label) : strlen("NONE"));
  }
  else if (!col)
    gfxCursor(kColumnValueX[0], row + 4, kFieldNumberWidth);
}

static void drawField(int col, int row, CellState state) {
  if (row < 3) return instrumentCommonDrawField(col, row, state);
  InstrumentEMX* emx = &chipnomadState->project.instruments[cInstrument].chip.emx;
  if (instrumentCommonDrawVoicePostField(col, row, state, emx)) return;
  if (!isCellValid(col, row)) return;
  const int sourceRow = row + (!col && isFormant() && row >= 4 && row <= 5);

  if (row == 3) {
    gfxSetFgColor(state == CellState::focus ? appSettings.colorScheme.cursor : appSettings.colorScheme.textTitles);
    gfxPrint(0, 6, "Model");
  } else if (!col && row >= 4 && row <= 6) {
    gfxClearRect(0, row + 4, kColumnValueX[0], 1);
    fieldDrawLabel(0, row + 4, sourceRow == 4 ? "WAVE" :
      sourceRow == 5 ? emxEdit1Name(emx->model) : emxEdit2Name(emx->model), state);
  }
  gfxSetFgColor(fieldValueColor(state));
  const int x = kColumnValueX[0];
  if (row == 3) gfxClearRect(x, 6, 34 - x, 1);
  else if (!col) gfxClearRect(x, row + 4, kFieldNumberWidth, 1);
  if (row == 3) {
    gfxPrintf(x, 6, "%02d", emx->model);
    gfxSetFgColor(fieldNameColor(state));
    gfxPrint(x + 3, 6, emxDisplayName(emx->model));
  } else if (sourceRow == 4 && !col) {
    const SelectionItem* options = emxWaveOptions(emx->model, NULL);
    gfxClearRect(x, row + 4, kColumnNameX[1] - x, 1);
    if (options) gfxPrint(x, row + 4, options[emx->wave].label);
    else gfxPrint(x, row + 4, "NONE");
  } else if (sourceRow == 5 && !col) {
    fieldDrawNumber(x, row + 4, controlFromRange(emx->edit1, 32767), state,
                    -1.0f, false, instrumentLivePosition(liveSource1));
  } else if (sourceRow == 6 && !col) {
    fieldDrawNumber(x, row + 4, controlFromRange(emx->edit2, 32767), state,
                    -1.0f, false, instrumentLivePosition(liveSource2));
  }
}

bool instrumentEMXLiveCell(int control, int* col, int* row) {
  if (control != liveSource1 && control != liveSource2) return false;
  *col = 0;
  *row = (control == liveSource1 ? 5 : 6) - isFormant();
  return true;
}

static int onEdit(int col, int row, CellEditAction action) {
  if (row < 3) return instrumentCommonOnEdit(col, row, action);
  InstrumentEMX* emx = &chipnomadState->project.instruments[cInstrument].chip.emx;
  if (row == 9 || (col && row >= 4 && row <= 8)) {
    int handled = instrumentCommonOnEditVoicePost(col, row, action, emx);
    if (handled) projectModified = 1;
    return handled;
  }
  if (!isCellValid(col, row)) return 0;

  int handled = 0;
  const int sourceRow = row + (!col && isFormant() && row >= 4 && row <= 5);
  switch (sourceRow) {
    case 3: handled = edit8noLast(action, &emx->model, 1, 0, (int)EMXModel::totalCount - 1); break;
    case 4: if (!col) {
      const int count = emxWaveCount(emx->model);
      if (count) handled = edit8noLast(action, &emx->wave, 1, 0, count - 1);
      break;
    }
    case 5: if (!col) handled = editOscillatorParameter(action, &emx->edit1); break;
    case 6: if (!col) handled = editOscillatorParameter(action, &emx->edit2); break;
  }
  if (handled) {
    if (row == 3 && emx->wave >= emxWaveCount(emx->model)) emx->wave = 0;
    projectModified = 1;
    screenFullRedraw(&screenInstrumentEMX);
  }
  return handled;
}

static int onInput(int isKeyDown, int keys, int tapCount) {
  const int row = screenInstrumentEMX.cursorRow;
  if (screenInstrumentEMX.cursorCol || (row != 3 && (row != 4 || isFormant()))) {
    modelButtonDown = 0;
    return 0;
  }
  PopupEditInput input = popupEditInput(isKeyDown, keys, &modelButtonDown);
  if (input == PopupEditInput::cycle) {
    InstrumentEMX* emx = &chipnomadState->project.instruments[cInstrument].chip.emx;
    const int direction = keys == (keyEdit | keyRight) ? 1 : -1;
    if (row == 3) {
      cycle8(&emx->model, direction, 0, (int)EMXModel::totalCount - 1, 0);
      if (emx->wave >= emxWaveCount(emx->model)) emx->wave = 0;
    } else {
      const int count = emxWaveCount(emx->model);
      if (!count) return 1;
      cycle8(&emx->wave, direction, 0, count - 1, 1);
    }
    projectModified = 1;
    screenFullRedraw(&screenInstrumentEMX);
    return 1;
  }
  if (input == PopupEditInput::hold) return 1;
  if (input == PopupEditInput::open) {
    if (row == 3) openModelSelection();
    else openWaveSelection();
    return 1;
  }
  return 0;
}

ScreenData screenInstrumentEMX = {
  .rows = 10, .cursorRow = 0, .cursorCol = 0, .topRow = 0, .selectMode = -1,
  .selectStartRow = 0, .selectStartCol = 0, .selectAnchorRow = 0, .selectAnchorCol = 0,
  .playbackLevel = ScreenPlaybackLevel::none, .getColumnCount = getColumnCount,
  .drawStatic = drawStatic, .drawCursor = drawCursor, .drawSelection = NULL,
  .drawRowHeader = NULL, .drawColHeader = NULL, .drawField = drawField, .onEdit = onEdit,
  .onInput = onInput, .onRawInput = NULL, .isCellValid = isCellValid, .getLoopRange = NULL,
};
