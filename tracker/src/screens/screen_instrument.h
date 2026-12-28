#ifndef __SCREEN_INSTRUMENT_H__
#define __SCREEN_INSTRUMENT_H__

#include "screens.h"

extern int cInstrument;

int instrumentCommonColumnCount(int row);
void instrumentCommonDrawStatic(void);
void instrumentCommonDrawCursor(int col, int row);
void instrumentCommonDrawField(int col, int row, CellState state);
void instrumentCommonDrawEnvelopePreview(uint8_t attack, uint8_t decay, uint8_t sustain, uint8_t release, uint8_t shape, int rows = 3);
void instrumentClapDrawEnvelopePreview(void);
void instrumentCommonDrawLivePreview(void);
int instrumentCommonOnEdit(int col, int row, CellEditAction action);
// While a track plays the current instrument: what it plays for a
// LiveControl, as 00-FF, or -1 to show the set value; and the same as a
// bar position for fieldDrawNumber (0 to 1, or -1).
int instrumentLiveValue(int control);
float instrumentLivePosition(int control);
// The cell where a page shows a live control, if it has one.
bool instrumentSampleLiveCell(int control, int* col, int* row);
bool instrumentSCWFLiveCell(int control, int* col, int* row);
bool instrumentBYOWTBLLiveCell(int control, int* col, int* row);
bool instrumentBraidsLiveCell(int control, int* col, int* row);
bool instrumentEMXLiveCell(int control, int* col, int* row);
void instrumentEMXParameterHint(uint8_t model, uint16_t edit1, uint16_t edit2, int parameter);
bool instrumentPlaitsLiveCell(int control, int* col, int* row);
bool instrumentMMELiveCell(int control, int* col, int* row);
bool instrumentDrumSynthLiveCell(int control, int* col, int* row);
bool instrumentSinteredLiveCell(int control, int* col, int* row);
bool instrumentBass808LiveCell(int control, int* col, int* row);
bool instrumentAChChidLiveCell(int control, int* col, int* row);
bool instrumentMonkLiveCell(int control, int* col, int* row);
void instrumentCommonDrawVoicePostStatic(int drawEnvelope);
int instrumentCommonDrawVoicePostCursor(int col, int row);
int instrumentCommonDrawVoicePostField(int col, int row, CellState state, const InstrumentVoicePostSettings* post);
int instrumentCommonOnEditVoicePost(int col, int row, CellEditAction action, InstrumentVoicePostSettings* post);
void instrumentFMAmpDrawStatic();
void instrumentFMRefreshStaticWaveform();
void instrumentFMAmpDrawCursor(int col, int row);
void instrumentFMAmpDrawField(int col, int row, CellState state);
int instrumentFMAmpEdit(int col, int row, CellEditAction action);
void instrumentFMToneDrawCursor(int col);
void instrumentSIDDrawHints();
void instrumentFMSetContext(int instrument, InstrumentType type);
void instrumentFMToneDrawField(int col, CellState state);
int instrumentFMToneEdit(int col, CellEditAction action);

extern ScreenData screenInstrumentAY;
extern ScreenData screenInstrumentAY2;
extern ScreenData screenInstrumentAYSample;
extern ScreenData screenInstrumentBraids;
extern ScreenData screenInstrumentEMX;
extern ScreenData screenInstrumentSample;
extern ScreenData screenInstrumentSoundFont;
extern ScreenData screenInstrumentSCWF;
extern ScreenData screenInstrumentBYOWTBL;
extern ScreenData screenInstrumentPlaits;
extern ScreenData screenInstrumentAChChid;
extern ScreenData screenInstrumentDrumSynth;
extern ScreenData screenInstrumentMME;
extern ScreenData screenInstrumentMonk;
bool instrumentMonkTouchCell(int col, int row, int* targetCol, int* targetRow);
extern ScreenData screenInstrumentSintered;
extern ScreenData screenInstrumentBass808;
extern ScreenData screenInstrumentClap;
extern ScreenData screenInstrumentMidi;
extern ScreenData screenInstrumentOPLL;
extern ScreenData screenInstrumentOPL;
bool fmEditSupported(InstrumentType type);
extern ScreenData screenInstrumentSimpleChip;

#endif

void instrumentFMImportSysEx(const char* path);

const char* instrumentPresetCollectionName();
void instrumentPresetOpenCollections();
void instrumentPresetCycleCollection(int direction);
void instrumentPresetOpenSounds();
void instrumentPresetCycle(int direction);
