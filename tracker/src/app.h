#ifndef __APP_H__
#define __APP_H__

#ifdef __cplusplus
extern "C" {
#endif

#include "common.h"
#include "corelib/corelib_mainloop.h"
#include "corelib/corelib_input.h"

void appSetup(void);
int appHasProject(void);
int appContinueProject(void);
void appActivateProject(void);
void appPublishProjectEdit(void);
void appCleanup(void);
void appDraw(void);
enum class ScreenPlaybackLevel : int;
void appStartPlayback(ScreenPlaybackLevel level, int track, int songRow, int chainRow);
void appSetStickLiveMode(StickLiveMode mode);
void appOnEvent(MainLoopEventData eventData);
// Drop held-button state after changing the input mapping. A key-up event may
// otherwise resolve through the new mapping instead of the old one.
void appResetInputState(void);
void appResetBatteryInfo(void);
// The physical input currently being dispatched to the active screen.
InputCode appCurrentInput(void);
// Whether another tap of this button would still extend its multi-tap count.
int appTapSequenceOpen(int button);

// Raw input callback for key mapping screen
extern void (*inputRawCallback)(InputCode input, int isDown);
bool appStickUsedForMapping(int stick, int direction = -1);


#ifdef __cplusplus
}
#endif

#endif
