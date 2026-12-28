#include "field_style.h"
#include "screen_instrument.h"
#include "edit_history.h"
#include "corelib_gfx.h"
#include "utils.h"
#include "model_catalog.h"
#include "selection_popup.h"
#include "waveform_display.h"
#include "synth/multimode_filter.h"
#include "synth/emx_voice.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

static int modelButtonDown;
static Bitmap* previewBitmap;
static InstrumentAChChid* instrument() { return &chipnomadState->project.instruments[cInstrument].chip.achchid; }
static int isBraids() { return instrument()->wave == AChChidWave::braids; }
static int isSID() { return instrument()->wave == AChChidWave::sid; }
static int isBluetribe() { return instrument()->wave == AChChidWave::bluetribe; }
static int isBluetribeFormant() { return isBluetribe() && instrument()->bluetribeModel == (uint8_t)EMXModel::formantOsc; }
static const char* const sidShapes[] = {"off", "tri", "saw", "TS", "pls", "TP", "SP", "TSP", "noi"};
static const char* waveName(AChChidWave wave) {
  switch (wave) { case AChChidWave::square: return "Square"; case AChChidWave::saw: return "Saw";
    case AChChidWave::braids: return "Braids"; case AChChidWave::sid: return "SID";
    case AChChidWave::bluetribe: return "Bluetribe"; }
  return "Saw";
}
static int editLogarithmic16(CellEditAction action, uint16_t* value, uint16_t min, uint16_t max) {
  uint16_t bounded = *value < min ? min : *value > max ? max : *value;
  float ratio = (float)max / min;
  uint8_t control = (uint8_t)(255.0f * logf((float)bounded / min) / logf(ratio) + .5f);
  int handled = edit8noLast(action, &control, 16, 0, 255);
  if (handled) *value = (uint16_t)(min * powf(ratio, control / 255.0f) + .5f);
  return handled;
}
static void drawPreview(const InstrumentAChChid* a) {
  if (!previewBitmap) previewBitmap = gfxBitmapCreate(32, 3);
  renderAChChidPreview(previewBitmap, a);
  gfxSetFgColor(appSettings.colorScheme.textInfo);
  gfxDrawBitmap(previewBitmap, 0, 16);
}
static void selectModel(int value) {
  EditHistoryScope history("Instrument model");
  if (!editHistoryCaptureModel(cInstrument)) return;
  instrument()->model = (uint8_t)value;
  projectModified = 1; screenSetup(&screenInstrument, cInstrument);
}
static void cancelModel() { screenSetup(&screenInstrument, cInstrument); }
static void openModel() { selectionPopupSetup("BRAIDS MODEL", braidsCategories, braidsCategoryCount, instrument()->model, selectModel, cancelModel); screenSetup(&screenSelectionPopup, 0); }
static void selectBluetribeModel(int value) {
  EditHistoryScope history("Instrument model");
  if (!editHistoryCaptureModel(cInstrument)) return;
  instrument()->bluetribeModel = (uint8_t)value;
  if (instrument()->bluetribeWave >= emxWaveCount(value)) instrument()->bluetribeWave = 0;
  projectModified = 1; screenSetup(&screenInstrument, cInstrument);
}
static void selectBluetribeWave(int value) {
  EditHistoryScope history("Instrument waveform");
  if (!editHistoryCaptureInstrument(cInstrument)) return;
  instrument()->bluetribeWave = (uint8_t)value;
  projectModified = 1; screenSetup(&screenInstrument, cInstrument);
}
static void openBluetribeSelection(bool model) {
  InstrumentAChChid* a = instrument();
  int count = 0;
  const SelectionItem* options = model ? emxCategories : emxWaveOptions(a->bluetribeModel, &count);
  if (model) count = emxCategoryCount;
  if (!count) return;
  selectionPopupSetup(model ? "BLUETRIBE MODEL" : "BLUETRIBE WAVE", options, count,
    model ? a->bluetribeModel : a->bluetribeWave,
    model ? selectBluetribeModel : selectBluetribeWave, cancelModel);
  screenSetup(&screenSelectionPopup, 0);
}
static int columns(int row) { return row < 3 ? instrumentCommonColumnCount(row) : 2; }
static int isCellValid(int col,int row) {
  if (row < 3 || col) return 1;
  if (isBluetribeFormant() && row == 7) return 0;
  return row <= (isBraids() || isBluetribe() ? 7 : isSID() ? 6 : 4);
}
static void drawStatic() {
  instrumentCommonDrawStatic();
  gfxSetFgColor(appSettings.colorScheme.textTitles); gfxPrint(0,6,"OSCILLATOR"); gfxPrint(kColumnNameX[1],6,"303 FILTER");
  gfxSetFgColor(appSettings.colorScheme.textLabel); gfxPrint(0,7,"Wave");
  if (isBraids()) { gfxPrint(0,8,"Model"); gfxPrint(0,9,"Timbre"); gfxPrint(0,10,"Color"); gfxPrint(0,11,"Shaper"); }
  else if (isBluetribe()) {
    gfxPrint(0,8,"Model");
    if (!isBluetribeFormant()) gfxPrint(0,9,"Wave");
    gfxPrint(0,isBluetribeFormant()?9:10,emxEdit1Name(instrument()->bluetribeModel));
    gfxPrint(0,isBluetribeFormant()?10:11,emxEdit2Name(instrument()->bluetribeModel));
  }
  else if (isSID()) { gfxPrint(0,8,"Shape"); gfxPrint(0,9,"Width"); gfxPrint(0,10,"Shaper"); }
  else gfxPrint(0,8,"Fine");
  static const char* const right[]={"Cutoff","Reso","Env Mod","Decay","Accent"};
  for (int i=0;i<5;++i) gfxPrint(kColumnNameX[1],7+i,right[i]);
  drawPreview(instrument());
}
// Cutoff and decay are shown as 00-FF along their logarithmic ranges; the
// line below gives them in Hz and ms while they are selected.
static uint8_t cutoffControl(const InstrumentAChChid* a) { return controlFromLogRange(a->cutoff, 200, FILTER_CUTOFF_MAX_HZ); }
static uint8_t decayControl(const InstrumentAChChid* a) { return controlFromLogRange(a->decay, 200, 2000); }
static void drawCursor(int col,int row) {
  screenMessage(0, "");
  if (row < 3) return instrumentCommonDrawCursor(col, row);
  InstrumentAChChid* a = instrument();
  const int x = kColumnValueX[col ? 1 : 0];
  if (!col) {
    if (!isCellValid(col, row)) return;
    const int sourceRow = row + (isBluetribeFormant() && row >= 5 && row <= 6);
    if (isBluetribe() && (sourceRow == 6 || sourceRow == 7))
      instrumentEMXParameterHint(a->bluetribeModel, a->bluetribeEdit1, a->bluetribeEdit2, sourceRow - 5);
    else if (!isBraids() && !isSID() && !isBluetribe() && row == 4)
      screenMessage(0, "Fine %+d cents", a->fineTune);
    if (row == 3) gfxCursor(x, 7, strlen(waveName(a->wave)));
    else if (row == 4) gfxCursor(x, 8, isBluetribe() ? 3 + (int)strlen(emxDisplayName(a->bluetribeModel))
                                       : isBraids() ? 3 + min((int)strlen(modelCatalogName(InstrumentType::Braids, a->model)), 6)
                                       : isSID() ? 3 + (int)strlen(sidShapes[a->sidShape >= 1 && a->sidShape <= 8 ? a->sidShape : 4])
                                       : kFieldNumberWidth);
    else if (sourceRow == 5 && isBluetribe()) {
      int count = 0;
      const SelectionItem* options = emxWaveOptions(a->bluetribeModel, &count);
      gfxCursor(x, 9, strlen(options && a->bluetribeWave < count ? options[a->bluetribeWave].label : "NONE"));
    } else if (row >= 5 && row <= 7) gfxCursor(x, row + 4, kFieldNumberWidth);
    return;
  }
  gfxCursor(x, row + 4, kFieldNumberWidth);
  if (row == 3) screenMessage(0, "Cutoff %u Hz", a->cutoff);
  else if (row == 6) screenMessage(0, "Decay %u ms", a->decay);
}
static void drawField(int col,int row,CellState state) {
  if(row<3) return instrumentCommonDrawField(col,row,state);
  InstrumentAChChid* a=instrument();
  if (!isCellValid(col,row)) return;
  const int sourceRow = row + (!col && isBluetribeFormant() && row >= 5 && row <= 6);
  // The selected field's label lights up with its value.
  static const char* const braids[]={"Wave","Model","Timbre","Color","Shaper"};
  static const char* const sid[]={"Wave","Shape","Width","Shaper"};
  const char* bluetribe[]={"Wave","Model","Wave",emxEdit1Name(a->bluetribeModel),emxEdit2Name(a->bluetribeModel)};
  static const char* const right[]={"Cutoff","Reso","Env Mod","Decay","Accent"};
  if(col) fieldDrawLabel(kColumnNameX[1],row+4,right[row-3],state);
  else if(isBluetribe()) fieldDrawLabel(0,row+4,bluetribe[sourceRow-3],state);
  else if(isBraids()) fieldDrawLabel(0,row+4,braids[row-3],state);
  else if(isSID() && row<=6) fieldDrawLabel(0,row+4,sid[row-3],state);
  else if(row<=4) fieldDrawLabel(0,row+4,row==4?"Fine":"Wave",state);
  else return;
  const int x=kColumnValueX[col?1:0], y=row+4;
  gfxClearRect(x,y,col ? kFieldNumberWidth : kColumnNameX[1] - x,1);
  gfxSetFgColor(fieldValueColor(state));
  if(!col && row==3) { gfxSetFgColor(fieldNameColor(state)); gfxPrint(x,y,waveName(a->wave)); }
  else if(!isBraids() && !isSID() && !isBluetribe() && row==4 && !col) {
    // Fine runs from -99 to +99: three characters, and a bar from the middle.
    gfxPrintf(x,y,"%+03d",a->fineTune);
    fieldDrawBar(x+3,y,kFieldBarWidth-1,(a->fineTune+99)/198.0f,state,true);
  }
  else if(isBraids() && row==4 && !col) {
    gfxPrintf(x,y,"%02u",a->model);
    gfxSetFgColor(fieldNameColor(state));
    gfxPrintf(x+3,y,"%.6s",modelCatalogName(InstrumentType::Braids,a->model));
  }
  else if(isBluetribe() && row==4 && !col) {
    gfxPrintf(x,y,"%02u",a->bluetribeModel);
    gfxSetFgColor(fieldNameColor(state));
    gfxPrint(x+3,y,emxDisplayName(a->bluetribeModel));
  }
  else if(isBluetribe() && sourceRow==5 && !col) {
    int count = 0;
    const SelectionItem* options = emxWaveOptions(a->bluetribeModel, &count);
    gfxPrint(x,y,options && a->bluetribeWave < count ? options[a->bluetribeWave].label : "NONE");
  }
  else if(isBluetribe() && sourceRow==6 && !col) fieldDrawNumber(x,y,controlFromRange(a->bluetribeEdit1,32767),state,-1.0f,false,instrumentLivePosition(liveSource1));
  else if(isBluetribe() && sourceRow==7 && !col) fieldDrawNumber(x,y,controlFromRange(a->bluetribeEdit2,32767),state,-1.0f,false,instrumentLivePosition(liveSource2));
  else if(isSID() && row==4 && !col) {
    gfxPrintf(x,y,"%02u",a->sidShape);
    gfxSetFgColor(fieldNameColor(state));
    gfxPrint(x+3,y,sidShapes[a->sidShape >= 1 && a->sidShape <= 8 ? a->sidShape : 4]);
  }
  // While a track plays the instrument, each bar follows what it plays.
  else if(isBraids() && row==5 && !col) fieldDrawNumber(x,y,controlFromRange(a->timbre,32767),state,-1.0f,false,instrumentLivePosition(liveSource1));
  else if(isBraids() && row==6 && !col) fieldDrawNumber(x,y,controlFromRange(a->color,32767),state,-1.0f,false,instrumentLivePosition(liveSource2));
  else if(isBraids() && row==7 && !col) fieldDrawNumber(x,y,a->saturation,state,-1.0f,false,instrumentLivePosition(liveSource3));
  else if(isSID() && row==5 && !col) fieldDrawNumber(x,y,controlFromRange(a->sidPulseWidth,4095),state);
  else if(isSID() && row==6 && !col) fieldDrawNumber(x,y,a->saturation,state);
  else if(col && row==3) fieldDrawNumber(x,y,cutoffControl(a),state,-1.0f,false,instrumentLivePosition(liveCutoff));
  else if(col && row==4) fieldDrawNumber(x,y,controlFromRange(a->resonance,100),state,-1.0f,false,instrumentLivePosition(liveResonance));
  else if(col && row==5) fieldDrawNumber(x,y,controlFromRange(a->envMod,100),state,-1.0f,false,instrumentLivePosition(liveSource4));
  else if(col && row==6) fieldDrawNumber(x,y,decayControl(a),state,-1.0f,false,instrumentLivePosition(liveSource5));
  else if(col && row==7) fieldDrawNumber(x,y,controlFromRange(a->accent,100),state,-1.0f,false,instrumentLivePosition(liveSource6));
}
bool instrumentAChChidLiveCell(int control, int* col, int* row) {
  // The first three live controls depend on the oscillator.
  static const int cells[liveControlCount][2] = {{0, 5}, {0, 6}, {0, 7}, {1, 5}, {1, 6}, {1, 7},
                                                 {-1, 0}, {-1, 0}, {-1, 0}, {-1, 0}, {1, 3}, {1, 4}};
  if (control < 0 || control >= liveControlCount || cells[control][0] < 0) return false;
  if (control <= liveSource3 && !isBraids() && !isBluetribe()) return false;
  if (isBluetribe() && control <= liveSource3) {
    if (control == liveSource3) return false;
    *col = 0; *row = (control == liveSource1 ? 6 : 7) - isBluetribeFormant(); return true;
  }
  *col = cells[control][0];
  *row = cells[control][1];
  return true;
}
static int onEdit(int col,int row,CellEditAction action) {
  if(row<3) return instrumentCommonOnEdit(col,row,action);
  if(!isCellValid(col,row)) return 0;
  InstrumentAChChid* a=instrument(); int ok=0;
  if(!col && isBluetribeFormant() && row>=5 && row<=6) ++row;
  if(row==3 && !col) ok=edit8noLast(action,(uint8_t*)&a->wave,1,0,4);
  else if(!isBraids() && !isSID() && !isBluetribe() && row==4 && !col) ok=editSigned8(action,&a->fineTune,1,-99,99);
  else if(isBluetribe() && row==4 && !col) {
    ok=edit8noLast(action,&a->bluetribeModel,1,0,(int)EMXModel::totalCount-1);
    if(ok && a->bluetribeWave >= emxWaveCount(a->bluetribeModel)) a->bluetribeWave=0;
  }
  else if(isBluetribe() && row==5 && !col) {
    int count=emxWaveCount(a->bluetribeModel);
    if(count) ok=edit8noLast(action,&a->bluetribeWave,1,0,count-1);
  }
  else if(isBluetribe() && row==6 && !col) ok=editOscillatorParameter(action,&a->bluetribeEdit1);
  else if(isBluetribe() && row==7 && !col) ok=editOscillatorParameter(action,&a->bluetribeEdit2);
  else if(isBraids() && row==4 && !col) ok=edit8noLast(action,&a->model,1,0,46);
  else if(isBraids() && row==5 && !col) ok=editOscillatorParameter(action,&a->timbre);
  else if(isBraids() && row==6 && !col) ok=editOscillatorParameter(action,&a->color);
  else if(isBraids() && row==7 && !col) ok=edit8noLast(action,&a->saturation,16,0,255);
  else if(isSID() && row==4 && !col) ok=edit8noLast(action,&a->sidShape,1,1,8);
  else if(isSID() && row==5 && !col) { uint8_t width=controlFromRange(a->sidPulseWidth,4095);
    ok=edit8noLast(action,&width,16,0,255); if(ok) a->sidPulseWidth=(uint16_t)(width*4095u/255u); }
  else if(isSID() && row==6 && !col) ok=edit8noLast(action,&a->saturation,16,0,255);
  else if(col && row==3) ok=editLogarithmic16(action,&a->cutoff,200,FILTER_CUTOFF_MAX_HZ);
  else if(col && row==4) ok=edit8noLast(action,&a->resonance,6,0,100);
  else if(col && row==5) ok=edit8noLast(action,&a->envMod,6,0,100);
  else if(col && row==6) ok=editLogarithmic16(action,&a->decay,200,2000);
  else if(col && row==7) ok=edit8noLast(action,&a->accent,6,0,100);
  if(ok){projectModified=1;screenFullRedraw(&screenInstrumentAChChid);} return ok;
}
static int onInput(int down,int keys,int taps) {
  const int row = screenInstrumentAChChid.cursorRow;
  if(screenInstrumentAChChid.cursorCol || !((row==4 && (isBraids() || isBluetribe())) || (row==5 && isBluetribe() && !isBluetribeFormant()))){modelButtonDown=0;return 0;}
  PopupEditInput input=popupEditInput(down,keys,&modelButtonDown);
  if(input==PopupEditInput::cycle) {
    int direction=keys==(keyEdit|keyRight)?1:-1;
    if (isBraids()) cycle8(&instrument()->model,direction,0,46,0);
    else if(row==4) {
      cycle8(&instrument()->bluetribeModel,direction,0,(int)EMXModel::totalCount-1,0);
      if(instrument()->bluetribeWave>=emxWaveCount(instrument()->bluetribeModel)) instrument()->bluetribeWave=0;
    } else {
      int count=emxWaveCount(instrument()->bluetribeModel);
      if(!count) return 1;
      cycle8(&instrument()->bluetribeWave,direction,0,count-1,1);
    }
    projectModified=1; screenFullRedraw(&screenInstrumentAChChid); return 1;
  }
  if(input==PopupEditInput::hold) return 1;
  if(input==PopupEditInput::open){if(isBraids()) openModel(); else openBluetribeSelection(row==4); return 1;}
  return 0;
}
ScreenData screenInstrumentAChChid={.rows=8,.cursorRow=0,.cursorCol=0,.topRow=0,.selectMode=-1,.playbackLevel=ScreenPlaybackLevel::none,.getColumnCount=columns,.drawStatic=drawStatic,.drawCursor=drawCursor,.drawSelection=NULL,.drawRowHeader=NULL,.drawColHeader=NULL,.drawField=drawField,.onEdit=onEdit,.onInput=onInput,.onRawInput=NULL,.isCellValid=isCellValid,.getLoopRange=NULL};
