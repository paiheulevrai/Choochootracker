#include "selection_popup.h"
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include "screens.h"
#include "../app.h"
#include "edit_history.h"
#include "field_style.h"
#include "screen_settings.h"
#include "screen_project.h"
#include "screen_audio_input.h"
#include "../audio_input_manager.h"
#include "screen_export.h"
#include "chipnomad_lib.h"
#include "corelib_gfx.h"
#include "corelib_file.h"
#include "utils.h"
#include "copy_paste.h"
#include "screen_instrument.h"
#include "screen_groovebox.h"
#include "screen_compact.h"
#include "screen_track_navigation.h"
#include "audio_manager.h"
#include "file_browser.h"

const AppScreen* currentScreen = NULL;
static ScreenData* touchScreenData = NULL;

static int messageTimer = -1;
static char messageBuffer[42] = "";

// Audio-restart notice: shown in the helper box (row 19) while the audio
// handler rebuilds after a device disconnect. Independent of the message
// system so it can appear on any screen and outlive timed messages.
static int audioRestartNoticeFrames = 0;
static int audioRestartAnimationFrame = 0;

void screenNotifyAudioRestart(void) {
  audioRestartNoticeFrames = 180; // ~3 s at 60 fps
  audioRestartAnimationFrame = 0;
}

int screenAudioRestartActive(void) {
  return audioRestartNoticeFrames > 0;
}

static AppScreen const* pendingScreen;
static int pendingScreenInput;

void drawScreenMap() {
  ScreenOverlayCoordinates overlay;
  // Native preset lists use the popup area through the footer.
  if (currentScreen == &screenSelectionPopup || currentScreen == &screenMidiCC) return;
  const static int smY = 15;
  const bool compact = canonicalSimplifiedActive &&
    chipnomadState->project.viewMode == ViewMode::classic;
  const int mixerX = compact ? 35 : 34;
  const int songX = compact ? 36 : 35;
  const bool projectScreen = currentScreen == &screenProject ||
    currentScreen == &screenProjectTuning || currentScreen == &screenLinkOptions ||
    currentScreen == &screenSyncOut;

  const ColorScheme cs = appSettings.colorScheme;
  gfxSetBgColor(cs.background);
  gfxSetFgColor(cs.textInfo);
  gfxClearRect(34, smY - 1, 6, 6);

  // Core screens
  gfxPrint(mixerX, smY + 1, grooveboxEditorActive &&
    chipnomadState->project.viewMode == ViewMode::classic ? "MSG IT" :
    compact ? "MSPIT" : "MSCPIT");

  // Additional screens
  if (currentScreen == &screenMixer || (currentScreen == &screenInsertFX && screenInsertFXIsMaster())) {
    gfxPrint(mixerX, smY, "R");
    gfxPrint(mixerX, smY + 2, "D");
  } else if (currentScreen == &screenSong || projectScreen || currentScreen == &screenSettings) {
    gfxPrint(songX, smY, "P");
  } else if (currentScreen == &screenPhrase || currentScreen == &screenCompact ||
             currentScreen == &screenGroove) {
    gfxPrint(37, smY, "G");
  } else if (currentScreen == &screenInstrument || currentScreen == &screenSampleSettings || currentScreen == &screenFMEdit || currentScreen == &screenMonkEdit || currentScreen == &screenSIDEdit || currentScreen == &screenSoundFontEdit ||
             currentScreen == &screenInstrumentPool || currentScreen == &screenModulation ||
             (currentScreen == &screenInsertFX && !screenInsertFXIsMaster())) {
    gfxPrint(38, smY - 1, "F");
    gfxPrint(38, smY, "M");
    gfxPrint(38, smY + 2, "P");
  } else if (currentScreen == &screenTable || currentScreen == &screenAYWavetable) {
    gfxPrint(39, smY + 2, "W");
  }

  // Show Settings below Song
  if (currentScreen == &screenSong || projectScreen || currentScreen == &screenSettings) {
    gfxPrint(songX, smY + 2, "S");
  }

  // Highlight current screen
  gfxSetFgColor(cs.textDefault);
  if (currentScreen == &screenMixer || (currentScreen == &screenInsertFX && screenInsertFXIsMaster())) {
    int page = screenMixerGetPage();
    gfxPrint(mixerX, smY + (page == 1 ? 0 : page == 2 ? 2 : 1), page == 1 ? "R" : page == 2 ? "D" : "M");
  } else if (currentScreen == &screenSong) {
    gfxPrint(songX, smY + 1, "S");
  } else if (currentScreen == &screenChain) {
    gfxPrint(36, smY + 1, "C");
  } else if (currentScreen == &screenPhrase || currentScreen == &screenCompact) {
    gfxPrint(37, smY + 1, "P");
  } else if (currentScreen == &screenInstrument || currentScreen == &screenFMEdit || currentScreen == &screenMonkEdit || currentScreen == &screenSIDEdit || currentScreen == &screenSoundFontEdit) {
    gfxPrint(38, smY + 1, "I");
  } else if (currentScreen == &screenInstrumentPool) {
    gfxPrint(38, smY + 2, "P");
  } else if (currentScreen == &screenModulation) {
    gfxPrint(38, smY, "M");
  } else if (currentScreen == &screenInsertFX) {
    gfxPrint(38, smY - 1, "F");
  } else if (currentScreen == &screenTable) {
    gfxPrint(39, smY + 1, "T");
  } else if (currentScreen == &screenAYWavetable) {
    gfxPrint(39, smY + 2, "W");
  } else if (projectScreen) {
    gfxPrint(songX, smY, "P");
  } else if (currentScreen == &screenGroove) {
    gfxPrint(37, smY, "G");
  } else if (currentScreen == &screenSettings) {
    gfxPrint(songX, smY + 2, "S");
  }
}

void screenSetup(const AppScreen* screen, int input) {
  screenCancelNoteZoom();
  if (canonicalSimplifiedActive && chipnomadState &&
      chipnomadState->project.viewMode == ViewMode::classic && screen == &screenChain)
    screen = &screenPhrase;
  if (grooveboxEditorActive && chipnomadState &&
      chipnomadState->project.viewMode == ViewMode::classic &&
      (screen == &screenChain || screen == &screenPhrase)) {
    screen = &screenGroovebox;
    input = *pSongRow;
  }
  if (screen == &screenPhrase && input != -2 && compactScreenZoomedOut()) {
    compactScreenResume();
    screen = &screenCompact;
  }
  touchScreenData = NULL;
  pendingScreen = screen;
  pendingScreenInput = input;
}

void screenApplyPending() {
  if (pendingScreen != NULL) {
    if (pendingScreen != currentScreen &&
        (selectionPopupHasMidiPreview() || fileBrowserHasMidiPreview()))
      audioManager.stopSamplePreview();
    currentScreen = pendingScreen;
    gfxSetContentRowOffset(screenScopeRows(currentScreen));
    currentScreen->setup(pendingScreenInput);
    gfxSetBgColor(appSettings.colorScheme.background);
    gfxSetCursorColor(appSettings.colorScheme.cursor);
    gfxSetCursorBrackets(appSettings.cursorBrackets);
    gfxClearRect(0, 0, 40, 20);
    currentScreen->fullRedraw();
    if (currentScreen != &screenTitle && currentScreen != &screenGroovebox)
      drawScreenMap();
    trackNavigationFinishSetup(currentScreen);

    pendingScreen = NULL;
  }
}


// ==== Dual-screen lower panel (RG DS / RG DS+): tappable page overview ====
// Only the explicitly enabled side-by-side layout is supported.
static int dualEnabled(void) {
  const char *e = getenv("CCT_DUAL_SCREEN");
  const char *layout = getenv("CCT_DUAL_LAYOUT");
  return e && strcmp(e, "1") == 0 && layout && strcmp(layout, "side") == 0;
}
static void dualOrigin(int *ox, int *oy) {
  *ox = 40; *oy = 0;
}
struct DualButton { const char *label; const AppScreen *screen; int useInstrument; };
static const DualButton dualButtons[] = {
  {"MIXER", &screenMixer, 0}, {"SONG", &screenSong, 0},
  {"CHAIN", &screenChain, 0}, {"PHRASE", &screenPhrase, 0},
  {"INSTR.", &screenInstrument, 1}, {"TABLE", &screenTable, 1},
  {"GROOVE", &screenGroove, 0}, {"MODUL.", &screenModulation, 0},
  {"PROJECT", &screenProject, 0}, {"SETTING", &screenSettings, 0},
  {"POOL", &screenInstrumentPool, 0}, {"SAMPLE", &screenSampleSettings, 1},
  {"FM EDIT", &screenFMEdit, 1}, {"S.FONT", &screenSoundFontEdit, 1},
  {"MONK", &screenMonkEdit, 1},
};
static const int dualButtonCount =
    (int)(sizeof(dualButtons) / sizeof(dualButtons[0]));

static void dualOpenScreen(const AppScreen *screen, int useInstrument) {
  if (currentScreen == &screenSampleSettings && screen == currentScreen) return;
  if (useInstrument) {
    if (!chipnomadState || cInstrument < 0 || cInstrument >= PROJECT_MAX_INSTRUMENTS) {
      screenMessage(MESSAGE_TIME_ERROR, "No instrument selected");
      return;
    }
    const InstrumentType type = chipnomadState->project.instruments[cInstrument].type;
    if ((screen == &screenSampleSettings && type != InstrumentType::Sample) ||
        (screen == &screenSoundFontEdit && type != InstrumentType::SoundFont) ||
        (screen == &screenMonkEdit && type != InstrumentType::Monk) ||
        (screen == &screenFMEdit && !fmEditSupported(type))) {
      screenMessage(MESSAGE_TIME_ERROR, "Incompatible instrument");
      return;
    }
  }
  if (currentScreen == &screenSampleSettings && screen != currentScreen)
    sampleEditorLeave();
  screenSetup(screen, useInstrument ? cInstrument : screen == &screenGroove ? 0 : -1);
}

// ==== Dual-screen lower panel: switchable modes (NAV / LIVE / STATE / VIZ) ====
// Far-right rail (relative cols 34..39) switches mode at any time:
// side-by-side that is absolute cols 74..79, stacked it is 34..39.
enum DualMode { DUAL_NAV = 0, DUAL_LIVE, DUAL_STATE, DUAL_VIZ };
static int dualMode = DUAL_NAV;
static const char *dualModeTabs[] = {"NAV", "LIVE", "STAT", "VIZ"};

#ifndef EMPTY_VALUE_16
#define EMPTY_VALUE_16 0xFFFF
#endif

static Project *dualProject(void) {
  return chipnomadState ? &chipnomadState->project : NULL;
}
static const PlaybackStatus *dualStatus(void) {
  return chipnomadState ? chipnomadGetPlaybackStatus(chipnomadState) : NULL;
}
static int dualIsPlaying(void) {
  const PlaybackStatus *s = dualStatus();
  return s && (s->isPlaying || s->transportPlaying);
}
static int dualClampMin(int v, int mn) { return v < mn ? mn : v; }

struct DualPos { int track, song, chain, phrase, playing; };
static DualPos dualPos(void) {
  DualPos pos;
  pos.track = 0; pos.song = 0; pos.chain = 0; pos.phrase = -1;
  pos.playing = dualIsPlaying();
  Project *p = dualProject();
  int ntrk = p ? p->tracksCount : 0;
  if (ntrk > PROJECT_MAX_TRACKS) ntrk = PROJECT_MAX_TRACKS;
  if (pSongTrack) pos.track = *pSongTrack;
  if (ntrk > 0) {
    if (pos.track < 0) pos.track = 0;
    if (pos.track >= ntrk) pos.track = ntrk - 1;
  }
  pos.song  = pSongRow  ? dualClampMin(*pSongRow, 0)  : 0;
  pos.chain = pChainRow ? dualClampMin(*pChainRow, 0) : 0;
  const PlaybackStatus *s = dualStatus();
  if (pos.playing && s) {
    for (int t = 0; t < ntrk; t++) {
      if (s->tracks[t].mode != PlaybackMode::none &&
          s->tracks[t].mode != PlaybackMode::stopped) {
        pos.track  = t;
        pos.song   = dualClampMin(s->tracks[t].songRow, 0);
        pos.chain  = dualClampMin(s->tracks[t].chainRow, 0);
        pos.phrase = s->tracks[t].phraseRow;
        if (pos.phrase > 15) pos.phrase = 15;
        break;
      }
    }
  }
  return pos;
}

// Bars (phrases) on one track up to row `upto` (exclusive; <0 = whole song).
// Classic: song cell -> chain -> non-empty phrase rows. Simplified: pattern
// length in bars. Groove timing is not accounted for (duration is an estimate).
static int dualTrackBars(const Project *p, int track, int upto) {
  if (!p || track < 0 || track >= PROJECT_MAX_TRACKS) return 0;
  int limit = upto < 0 ? PROJECT_MAX_LENGTH : upto;
  if (limit > PROJECT_MAX_LENGTH) limit = PROJECT_MAX_LENGTH;
  if (limit < 0) limit = 0;
  int bars = 0;
  for (int r = 0; r < limit; r++) {
    uint16_t cell = p->song[r][track];
    if (cell == EMPTY_VALUE_16) continue;
    if (p->viewMode == ViewMode::simplified) {
      if (cell < PROJECT_MAX_PATTERNS) bars += p->patterns[cell].length;
    } else {
      if (cell >= PROJECT_MAX_CHAINS) continue;
      for (int i = 0; i < 16; i++) {
        if (p->chains[cell].rows[i].phrase == EMPTY_VALUE_16) break;
        bars++;
      }
    }
  }
  return bars;
}
static int dualLastSongRow(const Project *p) {
  if (!p) return -1;
  int ntrk = p->tracksCount < PROJECT_MAX_TRACKS ? p->tracksCount : PROJECT_MAX_TRACKS;
  for (int r = PROJECT_MAX_LENGTH - 1; r >= 0; r--)
    for (int t = 0; t < ntrk; t++)
      if (p->song[r][t] != EMPTY_VALUE_16) return r;
  return -1;
}

// ---- LIVE mode buttons ----
enum DualLiveAction { DLA_PLAY_TOGGLE, DLA_PLAY_TOP, DLA_PLAY_CHAIN, DLA_PLAY_PHRASE, DLA_PAGE };
struct DualLiveButton { const char *label; int x, y, w, h, action; const AppScreen *screen; int useInstrument; };
static const DualLiveButton dualLiveButtons[] = {
  {"PLAY",      1,  3, 15, 4, DLA_PLAY_TOGGLE, NULL,          0},
  {"SONG TOP", 18,  3, 15, 4, DLA_PLAY_TOP,    NULL,          0},
  {"CHAIN",     1,  8, 15, 4, DLA_PLAY_CHAIN,  NULL,          0},
  {"PHRASE",   18,  8, 15, 4, DLA_PLAY_PHRASE, NULL,          0},
  {"MIXER",     1, 13, 10, 3, DLA_PAGE, &screenMixer,     0},
  {"SONG",     12, 13, 10, 3, DLA_PAGE, &screenSong,      0},
  {"PHRASE PG",23, 13, 10, 3, DLA_PAGE, &screenPhrase,    0},
  {"INSTR.",    1, 17, 10, 2, DLA_PAGE, &screenInstrument, 1},
  {"TABLE",    12, 17, 10, 2, DLA_PAGE, &screenTable,     1},
  {"PROJECT",  23, 17, 10, 2, DLA_PAGE, &screenProject,   0},
};

// ---- far-right mode rail: checked first in both draw and tap ----
static void dualDrawRail(int ox, int oy, const ColorScheme cs) {
  for (int i = 0; i < 4; i++) {
    int active = (dualMode == i);
    gfxSetBgColor(active ? cs.selection : cs.background);
    gfxClearRect(ox + 34, oy + i * 5, 6, 5);
    gfxSetFgColor(active ? cs.textDefault : cs.textInfo);
    if (active) gfxPrintf(ox + 34, oy + i * 5 + 2, "[%s]", dualModeTabs[i]);
    else        gfxPrintf(ox + 35, oy + i * 5 + 2, "%s", dualModeTabs[i]);
  }
}

static void dualDrawNav(int ox, int oy, const ColorScheme cs) {
  gfxSetFgColor(cs.textTitles);
  gfxPrint(ox + 1, oy + 1, "TAP A PAGE:");
  const char *now = "OTHER";
  for (int i = 0; i < dualButtonCount; i++)
    if (currentScreen == dualButtons[i].screen) now = dualButtons[i].label;
  gfxSetFgColor(cs.textValue);
  gfxPrintf(ox + 12, oy + 1, "%s", now);
  // 3 columns x 5 rows so labels fit in cols 0..33 (rail owns 34..39)
  for (int i = 0; i < dualButtonCount; i++) {
    int bx = ox + (i % 3) * 11;
    int by = oy + 3 + (i / 3) * 3;
    int active = (currentScreen == dualButtons[i].screen);
    gfxSetBgColor(active ? cs.selection : cs.background);
    gfxClearRect(bx, by, 11, 3);
    gfxSetFgColor(active ? cs.textDefault : cs.textInfo);
    gfxPrint(bx + 1, by + 1, dualButtons[i].label);
  }
  gfxSetBgColor(cs.background);
  gfxSetFgColor(cs.textInfo);
  gfxPrint(ox + 1, oy + 18, "MIXER>SONG>CHAIN>PHRASE");
  gfxPrint(ox + 1, oy + 19, "RAIL (RIGHT) SWITCHES VIEW");
}

static void dualDrawLive(int ox, int oy, const ColorScheme cs) {
  gfxSetFgColor(cs.textTitles);
  gfxPrint(ox + 1, oy + 1, "-- LIVE PERFORMANCE --");
  int playing = dualIsPlaying();
  for (size_t i = 0; i < sizeof(dualLiveButtons) / sizeof(dualLiveButtons[0]); i++) {
    const DualLiveButton &b = dualLiveButtons[i];
    const char *label = b.label;
    if (b.action == DLA_PLAY_TOGGLE) label = playing ? "STOP" : "PLAY";
    int active = (b.action == DLA_PLAY_TOGGLE && playing);
    gfxSetBgColor(active ? cs.selection : cs.background);
    gfxClearRect(ox + b.x, oy + b.y, b.w, b.h);
    gfxSetFgColor(active ? cs.textDefault : cs.textInfo);
    gfxPrint(ox + b.x + 1, oy + b.y + (b.h > 2 ? 1 : 0), label);
  }
  gfxSetBgColor(cs.background);
  gfxSetFgColor(cs.textInfo);
  gfxPrint(ox + 1, oy + 19, "CHAIN/PHRASE START AT CURSOR");
}

static void dualDrawState(int ox, int oy, const ColorScheme cs) {
  gfxSetFgColor(cs.textTitles);
  gfxPrint(ox + 1, oy + 1, "-- CURRENT STATE --");
  Project *p = dualProject();
  gfxSetFgColor(cs.textInfo);
  if (!p) { gfxPrint(ox + 1, oy + 3, "NO PROJECT"); return; }
  DualPos pos = dualPos();
  int bpm = p->tickRate > 0 ? (int)(p->tickRate * 2.5f + 0.5f) : 0;
  int rows = dualLastSongRow(p) + 1;
  int bars = 0;
  for (int t = 0; t < p->tracksCount && t < PROJECT_MAX_TRACKS; t++) {
    int tb = dualTrackBars(p, t, -1);
    if (tb > bars) bars = tb;
  }
  int elapsedBars = dualTrackBars(p, pos.track, pos.song);
  int durSec = bpm > 0 ? (bars * 240 + bpm / 2) / bpm : 0;
  int elaSec = bpm > 0 ? (elapsedBars * 240 + bpm / 2) / bpm : 0;
  const char *now = "OTHER";
  for (int i = 0; i < dualButtonCount; i++)
    if (currentScreen == dualButtons[i].screen) now = dualButtons[i].label;
  gfxSetFgColor(cs.textDefault);
  gfxPrintf(ox + 1, oy + 3, "TITLE: %.25s", p->title[0] ? p->title : "(untitled)");
  gfxPrintf(ox + 1, oy + 4, "AUTHOR: %.24s", p->author[0] ? p->author : "--");
  gfxPrintf(ox + 1, oy + 5, "TEMPO:%4d BPM TRK:%d/%d", bpm, p->tracksCount, PROJECT_MAX_TRACKS);
  gfxPrintf(ox + 1, oy + 6, "PAGE:%s VIEW:%s", now,
            p->viewMode == ViewMode::simplified ? "SIMP" : "CLASSIC");
  if (pos.phrase >= 0)
    gfxPrintf(ox + 1, oy + 8, "POS %s S%02X C%02d P%02d", pos.playing ? "PLAY" : "STOP",
              pos.song, pos.chain, pos.phrase);
  else
    gfxPrintf(ox + 1, oy + 8, "CURSOR S%02X C%02d TRK%d", pos.song, pos.chain, pos.track + 1);
  gfxPrintf(ox + 1, oy + 10, "LEN:%d ROWS %d BARS", rows, bars);
  gfxPrintf(ox + 1, oy + 11, "DUR:~%d:%02d  AT +%d:%02d",
            durSec / 60, durSec % 60, elaSec / 60, elaSec % 60);
  gfxPrintf(ox + 1, oy + 13, "%s", projectModified ? "*MODIFIED" : "SAVED");
  gfxSetFgColor(cs.textInfo);
  gfxPrint(ox + 1, oy + 18, "TAP RAIL (RIGHT) TO SWITCH");
  gfxPrint(ox + 1, oy + 19, "VIZ SHOWS LIVE POSITION");
}

static void dualDrawViz(int ox, int oy, const ColorScheme cs) {
  gfxSetFgColor(cs.textTitles);
  gfxPrint(ox + 1, oy + 1, "-- VISUALIZER (STEPS) --");
  Project *p = dualProject();
  const PlaybackStatus *s = dualStatus();
  DualPos pos = dualPos();
  int ntrk = p ? p->tracksCount : 0;
  if (ntrk > PROJECT_MAX_TRACKS) ntrk = PROJECT_MAX_TRACKS;
  int show = ntrk < 6 ? ntrk : 6;
  for (int t = 0; t < show; t++) {
    int row = oy + 3 + t;
    int active = s && s->tracks[t].mode != PlaybackMode::none &&
                      s->tracks[t].mode != PlaybackMode::stopped;
    int step = active ? s->tracks[t].phraseRow : -1;
    if (step > 15) step = 15;
    gfxSetFgColor(cs.textInfo);
    gfxPrintf(ox + 1, row, "T%d", t + 1);
    for (int c = 0; c < 16; c++) {
      gfxSetFgColor(c == step ? cs.textValue : cs.textInfo);
      gfxPrint(ox + 3 + c, row, c == step ? "#" : (step >= 0 && c < step ? "+" : "."));
    }
    gfxSetFgColor(cs.textDefault);
    if (s)
      gfxPrintf(ox + 20, row, "S%02X C%02d",
                dualClampMin(s->tracks[t].songRow, 0),
                dualClampMin(s->tracks[t].chainRow, 0));
  }
  gfxSetFgColor(cs.textInfo);
  if (ntrk > show) gfxPrintf(ox + 1, oy + 3 + show, "+%d MORE TRACKS", ntrk - show);
  int rows = dualLastSongRow(p) + 1;
  int filled = rows > 0 ? pos.song * 20 / rows : 0;
  if (filled > 20) filled = 20;
  gfxPrint(ox + 1, oy + 18, "[");
  for (int i = 0; i < 20; i++)
    gfxPrint(ox + 2 + i, oy + 18, i < filled ? "#" : "-");
  gfxPrint(ox + 22, oy + 18, "]");
  gfxPrintf(ox + 24, oy + 18, "%d/%d", rows ? pos.song + 1 : 0, rows);
  gfxPrint(ox + 1, oy + 19, "STEP VIEW: #=NOW +=PASSED");
}

static void dualScreenDrawLower(void) {
  if (!dualEnabled()) return;
  if (!currentScreen || currentScreen == &screenTitle ||
      currentScreen == &screenSelectionPopup || currentScreen == &screenMidiCC)
    return;
  ScreenOverlayCoordinates overlay;
  int ox = 0, oy = 0;
  dualOrigin(&ox, &oy);
  const ColorScheme cs = appSettings.colorScheme;
  gfxSetBgColor(cs.background);
  gfxClearRect(ox, oy, 40, 20);
  switch (dualMode) {
    case DUAL_LIVE:  dualDrawLive(ox, oy, cs);  break;
    case DUAL_STATE: dualDrawState(ox, oy, cs); break;
    case DUAL_VIZ:   dualDrawViz(ox, oy, cs);   break;
    default:         dualDrawNav(ox, oy, cs);   break;
  }
  dualDrawRail(ox, oy, cs);  // last: always visible
  gfxSetBgColor(cs.background);
  gfxSetFgColor(cs.textInfo);
}

static int dualScreenTap(int col, int row) {
  if (!dualEnabled()) return 0;
  if (charEditIsOpen()) return 0;
  if (!currentScreen || currentScreen == &screenTitle ||
      currentScreen == &screenSelectionPopup || currentScreen == &screenMidiCC)
    return 0;
  int ox = 0, oy = 0;
  dualOrigin(&ox, &oy);
  int rx = col - ox, ry = row - oy;
  if (rx < 0 || rx >= 40 || ry < 0 || ry >= 20) return 0;

  // 1) Mode rail first: 6-wide, 5-tall targets, works in every mode.
  if (rx >= 34) {
    dualMode = ry / 5;
    if (dualMode > DUAL_VIZ) dualMode = DUAL_VIZ;
    return 1;
  }

  // 2) Mode content.
  if (dualMode == DUAL_NAV) {
    for (int i = 0; i < dualButtonCount; i++) {
      int bx = (i % 3) * 11, by = 3 + (i / 3) * 3;
      if (rx >= bx && rx < bx + 11 && ry >= by && ry < by + 3) {
        dualOpenScreen(dualButtons[i].screen, dualButtons[i].useInstrument);
        break;
      }
    }
  } else if (dualMode == DUAL_LIVE && chipnomadState) {
    int track = pSongTrack ? *pSongTrack : 0;
    int song  = pSongRow   ? *pSongRow   : 0;
    int chain = pChainRow  ? *pChainRow  : 0;
    for (size_t i = 0; i < sizeof(dualLiveButtons) / sizeof(dualLiveButtons[0]); i++) {
      const DualLiveButton &b = dualLiveButtons[i];
      if (rx < b.x || rx >= b.x + b.w || ry < b.y || ry >= b.y + b.h) continue;
      switch (b.action) {
        case DLA_PLAY_TOGGLE:
          if (dualIsPlaying()) chipnomadQueuePlaybackStop(chipnomadState);
          else appStartPlayback(ScreenPlaybackLevel::song, track, song, 0);
          break;
        case DLA_PLAY_TOP:    appStartPlayback(ScreenPlaybackLevel::song, track, 0, 0); break;
        case DLA_PLAY_CHAIN:  appStartPlayback(ScreenPlaybackLevel::chain, track, song, chain); break;
        case DLA_PLAY_PHRASE: appStartPlayback(ScreenPlaybackLevel::phrase, track, song, chain); break;
        default:
          dualOpenScreen(b.screen, b.useInstrument);
          break;
      }
      break;
    }
  }
  return 1; // STATE/VIZ and empty areas: swallow taps in the lower panel
}

void screenDraw() {
  screenApplyPending();
  // The character picker owns the whole canvas.  Live screen updates (for
  // example an instrument waveform during playback) must not paint over it.
  if (charEditIsOpen()) return;

  currentScreen->draw();
  if (currentScreen != &screenTitle && currentScreen != &screenGroovebox)
    drawScreenMap();
  dualScreenDrawLower();

  ScreenOverlayCoordinates overlay;
  // Audio-restart notice overrides the message area while active. The text
  // is longer than one screen row, so it scrolls through the helper box
  // (same wrap-around window as the device-name marquee).
  if (audioRestartNoticeFrames > 0) {
    audioRestartNoticeFrames--;
    static const char noticeText[] = "Input disconnected: Restarting audio handler";
    const int textLength = (int)sizeof(noticeText) - 1;
    const int period = textLength + 3; // trailing gap before the wrap
    // Advance the window every other frame (~30 chars/s: readable scroll).
    if (++audioRestartAnimationFrame >= period * 2) audioRestartAnimationFrame = 0;
    const int offset = audioRestartAnimationFrame / 2;
    char window[41];
    for (int i = 0; i < 40; ++i) {
      const int pos = (offset + i) % period;
      window[i] = pos < textLength ? noticeText[pos] : ' ';
    }
    window[40] = '\0';
    gfxSetFgColor(appSettings.colorScheme.textValue);
    gfxClearRect(0, 19, 40, 1);
    gfxPrint(0, 19, window);
  } else if (strlen(messageBuffer) > 0
      && currentScreen != &screenTitle
      ) {
    gfxSetFgColor(appSettings.colorScheme.textDefault);
    gfxClearRect(0, 19, 40, 1);
    gfxPrint(0, 19, messageBuffer);
  }

  if (messageTimer >= 0) {
    messageTimer--;
    if (messageTimer == 0) {
      messageBuffer[0] = '\0';
      gfxClearRect(0, 19, 40, 1);
    }
  }
}


void screenMessage(int time, const char* format, ...) {
  ScreenOverlayCoordinates overlay;
  // Don't clear timed messages
  if (messageTimer > 0 && strlen(format) == 0) {
    return;
  }

  messageTimer = time;

  va_list args;
  va_start(args, format);
  vsnprintf(messageBuffer, 41, format, args);
  va_end(args);

  // Clear message area immediately if setting empty message
  if (strlen(messageBuffer) == 0) {
    gfxClearRect(0, 19, 40, 1);
  }
}

const char* screenGetActiveMessage(void) {
  return messageBuffer;
}

void screenClearMessage(void) {
  ScreenOverlayCoordinates overlay;
  messageTimer = -1;
  messageBuffer[0] = '\0';
  gfxClearRect(0, 19, 40, 1);
}

void screensInitAll(void) {
  trackNavigationReset();
  screenSong.init();
  screenGroovebox.init();
  screenChain.init();
  screenPhrase.init();
  screenCompact.init();
  screenTable.init();
  screenAYWavetable.init();
  screenInstrument.init();
  screenGroove.init();
  resetCopyBuffers();
}


///////////////////////////////////////////////////////////////////////////////
//
// Spreadsheet screen functions
//

static void screenDrawSelection(ScreenData* screen, int drawOrErase, int col1, int row1, int col2, int row2) {
  if (row1 < screen->topRow) row1 = screen->topRow;
  if (row2 >= screen->topRow + screenVisibleRows()) row2 = screen->topRow + screenVisibleRows() - 1;
  if (row1 > row2) return;
  if (drawOrErase) {
    gfxSetFgColor(appSettings.colorScheme.selection);
  } else {
    gfxSetFgColor(appSettings.colorScheme.background);
  }

  screen->drawSelection(col1, row1, col2, row2);
}

static void validateCursorBounds(ScreenData* screen) {
  // Validate row bounds
  if (screen->cursorRow >= screen->rows) {
    screen->cursorRow = screen->rows - 1;
  }
  if (screen->cursorRow < 0) {
    screen->cursorRow = 0;
  }

  // Validate column bounds for current row
  int maxCol = screen->getColumnCount(screen->cursorRow) - 1;
  if (screen->cursorCol > maxCol) {
    screen->cursorCol = maxCol;
  }
  if (screen->cursorCol < 0) {
    screen->cursorCol = 0;
  }
}

void screenFullRedraw(ScreenData* screen) {
  touchScreenData = screen;
  validateCursorBounds(screen);

  if (screen->cursorRow < screen->topRow) {
    screen->topRow = screen->cursorRow;
  } else if (screen->cursorRow >= screen->topRow + screenVisibleRows()) {
    screen->topRow = screen->cursorRow - (screenVisibleRows() - 1);
  }

  gfxSetBgColor(appSettings.colorScheme.background);
  gfxClear();
  drawScreenMap();

  // Static content
  screen->drawStatic();

  // Cells
  int selCol1 = 0, selCol2 = 0, selRow1 = 0, selRow2 = 0;
  if (screen->selectMode == 1) {
    getSelectionBounds(screen, &selCol1, &selRow1, &selCol2, &selRow2);
  }

  int maxRow = screen->topRow + screenVisibleRows();
  if (maxRow > screen->rows) maxRow = screen->rows;

  for (int row = screen->topRow; row < maxRow; row++) {
    for (int col = 0; col < screen->getColumnCount(row); col++) {
      CellState state = CellState::normal;
      if (screen->selectMode == 1 && col >= selCol1 && col <= selCol2 && row >= selRow1 && row <= selRow2) {
        state = CellState::selected;
      } else if (screen->cursorCol == col && screen->cursorRow == row) {
        state = CellState::focus;
      }

      screen->drawField(col, row, state);
    }
  }

  // Row headers
  for (int row = screen->topRow; row < maxRow; row++) {
    screen->drawRowHeader(row, (screen->cursorRow == row) ? CellState::focus : CellState::normal);
  }

  // Column headers make sense only for spreadsheet-like screens, so we get the number of columns of the first row
  for (int col = 0; col < screen->getColumnCount(currentScreen == &screenTable ? 1 : 0); col++) {
    screen->drawColHeader(col, (screen->cursorCol == col) ? CellState::focus : CellState::normal);
  }

  // Cursor/selection
  if (screen->selectMode == 1) {
    screenDrawSelection(screen, 1, selCol1, selRow1, selCol2, selRow2);
  } else {
    screen->drawCursor(screen->cursorCol, screen->cursorRow);
  }
}

static int screenTouchEnvelopeAt(int col, int row, int* targetCol) {
  if (currentScreen != &screenInstrument || !touchScreenData || row < 13 || row > 14 ||
      touchScreenData->rows <= 9) return 0;
  Instrument* instrument = &chipnomadState->project.instruments[cInstrument];
  if (instrument->type == InstrumentType::AY1 || col < 3 || col > 39) return 0;

  // These bounds come directly from instrumentCommonDrawVoicePostStatic():
  // A/D/S/R begin at 6/11/16/21, their values at 7/12/17/22, and Shape
  // begins at 25 with its value at 31.  Each gets a full finger-sized span.
  if ((instrument->type == InstrumentType::Plaits || instrument->type == InstrumentType::PlaitsAlt) &&
      instrument->chip.plaits.envelopeMode == 0) {
    if (targetCol) *targetCol = col <= 10 ? 0 : 1; // LPG D and C
    return 1;
  }
  if (touchScreenData->getColumnCount(9) != 5) return 0;
  if (targetCol) *targetCol = col <= 10 ? 0 : col <= 15 ? 1 :
    col <= 20 ? 2 : col <= 25 ? 3 : 4;
  return 1;
}

static int screenTouchCellAt(int col, int row, int* targetCol, int* targetRow) {
  if (!touchScreenData || touchScreenData->selectMode == 1) return 0;
  if (currentScreen == &screenCompact) {
    int track = (col - compactTrackStart) / compactTrackStride;
    int line = touchScreenData->topRow + row - 3;
    if (col < compactTrackStart || col >= 34 || track >= touchScreenData->getColumnCount(0) ||
        col >= compactTrackStart + touchScreenData->getColumnCount(0) * compactTrackStride ||
        row < 3 || row >= 3 + screenVisibleRows() || line >= touchScreenData->rows) return 0;
    if (targetCol) *targetCol = track;
    if (targetRow) *targetRow = line;
    return 1;
  }
  if (currentScreen == &screenMidiCC) {
    int mappingRow = touchScreenData->topRow + row - 2;
    if (col < 0 || col >= 40 || row < 2 || row >= 18 || mappingRow >= touchScreenData->rows) return 0;
    if (targetCol) *targetCol = col < 4 ? 0 : col < 8 ? 1 : col < 14 ? 2 : 3;
    if (targetRow) *targetRow = mappingRow;
    return 1;
  }
  if (currentScreen == &screenMixer && screenMixerGetPage() == 0 && row == 12) {
    int column = col <= 8 ? 0 : col >= 12 && col <= 13 ? 1 : col >= 20 && col <= 29 ? 2 : -1;
    if (column < 0) return 0;
    if (targetCol) *targetCol = column;
    if (targetRow) *targetRow = PROJECT_MAX_TRACKS;
    return 1;
  }
  if (currentScreen == &screenInstrument && row == 4 && col >= 21 && col <= 27 &&
      chipnomadState->project.instruments[cInstrument].type != InstrumentType::none &&
      chipnomadState->project.instruments[cInstrument].type != InstrumentType::Midi &&
      chipnomadState->project.instruments[cInstrument].type != InstrumentType::Monk) {
    if (targetCol) *targetCol = 5;
    if (targetRow) *targetRow = 2;
    return 1;
  }
  if (currentScreen == &screenInstrument &&
      chipnomadState->project.instruments[cInstrument].type == InstrumentType::SoundFont && row >= 5) {
    if ((row != 6 && row != 7) || col < 0 || col > 31 || (row == 7 && col == 27)) return 0;
    if (targetCol) *targetCol = row == 7 && col >= 28 ? 1 : 0;
    if (targetRow) *targetRow = row == 6 ? 3 : 4;
    return 1;
  }
  if (currentScreen == &screenMonkEdit || (currentScreen == &screenInstrument &&
      chipnomadState->project.instruments[cInstrument].type == InstrumentType::Monk && row >= 3))
    return instrumentMonkTouchCell(col, row, targetCol, targetRow);
  if (currentScreen == &screenTrackVisuals) {
    int field = row >= 3 && row < 3 + PROJECT_MAX_TRACKS ? row - 3 : row == 12 ? PROJECT_MAX_TRACKS : row == 14 ? PROJECT_MAX_TRACKS + 1 : -1;
    int column = -1;
    if (field < 0) return 0;
    if (field < PROJECT_MAX_TRACKS) {
      if (col >= 4 && col < 18) column = 0;
    } else if (field == PROJECT_MAX_TRACKS) {
      if (col >= 0 && col < 12) column = 0;
      else if (col >= 15 && col < 24) column = 1;
    } else if (col >= 0 && col < 4) column = 0;
    if (column < 0) return 0;
    if (targetCol) *targetCol = column;
    if (targetRow) *targetRow = field;
    return 1;
  }
  if (currentScreen == &screenInstrument &&
      chipnomadState->project.instruments[cInstrument].type == InstrumentType::SID && row >= 5) {
    int field = -1, column = 0;
    if (row == 6 && col >= 9 && col <= 36) field = 3;
    if (row == 7 && col >= 9 && col <= 31) {
      if (col == 27) return 0;
      field = 4; column = col >= 28 ? 1 : 0;
    }
    if (row == 9 && col >= 0 && col <= 26) {
      if (col >= 14 && col < 20) return 0;
      field = 5; column = col >= 20 ? 1 : 0;
    }
    if (row == 12 && col >= 0 && col <= 11) field = 6;
    if (row == 13 && col >= 0 && col <= 27) {
      if (col >= 12 && col < 20) return 0;
      field = 7; column = col >= 20 ? 1 : 0;
    }
    if (row == 14 && col >= 6 && col <= 23) {
      field = 8; column = col <= 10 ? 0 : col <= 15 ? 1 : col <= 20 ? 2 : 3;
    }
    if (field < 0) return 0;
    if (targetCol) *targetCol = column;
    if (targetRow) *targetRow = field;
    return 1;
  }
  if (currentScreen == &screenControlsSettings) {
    const int fieldY[] = {3, 4, 6, 8, 9, 10};
    int field = -1;
    for (int i = 0; i < touchScreenData->rows; ++i) if (row == fieldY[i]) field = i;
    if (field < 0 || col < 0 || col >= (field == touchScreenData->rows - 1 ? 11 : 31)) return 0;
    if (targetCol) *targetCol = 0;
    if (targetRow) *targetRow = field;
    return 1;
  }
  if (currentScreen == &screenGraphicsSettings) {
    const int fieldY[] = {2, 3, 4, 6, 7, 8, 9, 11, 12, 13, 14, 15, 16};
    const int widths[] = {16, 9, 10, 26, 13, 30, 0, 31, 31, 31, 31, 31, 31};
    int field = -1;
    for (int i = 0; i < 13; ++i) if (row == fieldY[i]) field = i;
    if (field < 0 || col < 0 || col >= widths[field]) return 0;
    if (targetCol) *targetCol = 0;
    if (targetRow) *targetRow = field;
    return 1;
  }
  if (currentScreen == &screenBackgroundSettings) {
    const int fieldY[] = {2, 3, 5, 6, 8, 9, 10, 12};
    int field = -1;
    for (int i = 0; i < 8; ++i) if (row == fieldY[i]) field = i;
    if (field < 0 || col < 0 || col >= 31) return 0;
    if (targetCol) *targetCol = 0;
    if (targetRow) *targetRow = field;
    return 1;
  }
  if (currentScreen == &screenProject) {
    int field = -1, column = 0;
    for (int i = 0; i < touchScreenData->rows; ++i)
      if (row == projectRowY(i)) field = i;
    if (field < 0) return 0;
    if (field == 0) {
      const int x[] = {7, 12, 17, 21, 28}, width[] = {4, 4, 3, 6, 6};
      column = -1;
      for (int i = 0; i < 5; ++i) if (col >= x[i] && col < x[i] + width[i]) column = i;
      if (column < 0) return 0;
    } else if (field <= 3) {
      column = col - 7;
      if (column < 0 || column >= touchScreenData->getColumnCount(field)) return 0;
    } else if (field == 4 && col >= 21 && col < 26) {
      column = 1;
    } else if (field >= 6) {
      if (col < 0 || col >= 34) return 0;
    } else {
      if (col < 13 || col >= 34) return 0;
    }
    if (targetCol) *targetCol = column;
    if (targetRow) *targetRow = field;
    return 1;
  }
  if (currentScreen == &screenProjectTuning || currentScreen == &screenLinkOptions ||
      currentScreen == &screenSyncOut) {
    if (currentScreen == &screenLinkOptions && row == 3) return 0;
    const int field = row - 2 - (currentScreen == &screenLinkOptions && row > 2);
    if (field < 0 || field >= touchScreenData->rows || col < 0 || col >= 34) return 0;
    if (touchScreenData->isCellValid && !touchScreenData->isCellValid(0, field)) return 0;
    if (targetCol) *targetCol = 0;
    if (targetRow) *targetRow = field;
    return 1;
  }
  if (currentScreen == &screenModulation) {
    int field = screenModulationRowAt(row);
    if (field < 0 || col < 0 || col >= 33) return 0;
    int column = col < 17 ? 0 : 1;
    if (touchScreenData->isCellValid && !touchScreenData->isCellValid(column, field)) return 0;
    if (targetCol) *targetCol = column;
    if (targetRow) *targetRow = field;
    return 1;
  }
  if (currentScreen == &screenAudioInput) {
    // Physical rows: buttons at y=2 ([List] x=0 w=6, [Refresh] x=10 w=10),
    // device rows start at y=4: name x=0..19, meter x=26..27 (display-only,
    // untouchable), ARM x=28..31.
    if (row == 2) {
      int column = -1;
      if (col >= 0 && col < 6) column = 0;
      else if (col >= 10 && col < 20) column = 1;
      if (column < 0) return 0;
      if (targetCol) *targetCol = column;
      if (targetRow) *targetRow = 0;
      return 1;
    }
    int deviceIndex = row - 4;
    if (deviceIndex < 0 || deviceIndex >= touchScreenData->rows - 1) return 0;
    if (deviceIndex >= audioInputManager.deviceCount()) return 0;
    int column = -1;
    if (col >= 0 && col < 20) column = 0;
    else if (col >= 28 && col < 32) column = 2;
    if (column < 0) return 0;
    if (targetCol) *targetCol = column;
    if (targetRow) *targetRow = deviceIndex + 1;
    return 1;
  }
  if (currentScreen == &screenSampleSettings) {
    // Physical rows: y=2 Input (value x=6 w=8, meter x=24 w=2 display-only,
    // MON x=30 w=2),
    // y=3 REC/CLEAR buttons (x=0 w=6, x=7 w=6). The waveform box and the
    // field rows below use the generic mapping.
    if (row == 2) {
      int column = -1;
      if (col >= 6 && col < 14) column = 0;       // Input value x=6 w=8
      else if (col >= 30 && col < 32) column = 2; // MON value x=30 w=2
      if (column < 0) return 0;
      if (targetCol) *targetCol = column;
      if (targetRow) *targetRow = 0;
      return 1;
    }
    if (row == 3) {
      int column = -1;
      if (col >= 0 && col < 6) column = 0;        // REC/STOP/PLAY x=0 w=6
      else if (col >= 7 && col < 13) column = 1;  // CLEAR x=7 w=6
      if (column < 0) return 0;
      if (targetCol) *targetCol = column;
      if (targetRow) *targetRow = 1;
      return 1;
    }
    return 0;
  }
  if (currentScreen == &screenSettings) {
    int field = row >= 2 && row <= 7 ? row - 2 : row == 10 ? 6 :
      row == 14 ? touchScreenData->rows - 2 : row == 18 ? touchScreenData->rows - 1 : -1;
#ifdef ANDROID_BUILD
    if (row == 12) field = 7;
#endif
    if (field < 0) return 0;
    static const int widths[] = {8, 5, 4, 6, 5, 8};
    const int width = field < 6 ? widths[field] : row == 14 ? 12 : row == 18 ? 19 : 14;
    if (col < 0 || col >= width) return 0;
    if (targetCol) *targetCol = 0;
    if (targetRow) *targetRow = field;
    return 1;
  }
  if (currentScreen == &screenTable) {
    if (row == 1 && col >= 8 && col < 14) {
      if (targetCol) *targetCol = 0;
      if (targetRow) *targetRow = 0;
      return 1;
    }
    if (row < 3) return 0;
  }
  int envelopeCol;
  if (screenTouchEnvelopeAt(col, row, &envelopeCol)) {
    if (targetCol) *targetCol = envelopeCol;
    if (targetRow) *targetRow = 9;
    return 1;
  }
  int envelopeRow = 0;
  int instrumentCommonRow = -1;
  if (currentScreen == &screenInstrument) {
    InstrumentType type = chipnomadState->project.instruments[cInstrument].type;
    // PAN sits on the Name line and EQ below VOL; all are in common row 2.
    if (type != InstrumentType::none && type != InstrumentType::Monk && col >= 28 && col <= 33 &&
        (row == 3 || (row == 5 && touchScreenData->getColumnCount(2) >= 5))) {
      if (targetCol) *targetCol = row == 3 ? 3 : 4;
      if (targetRow) *targetRow = 2;
      return 1;
    }
    // Instrument pages deliberately leave visual separator rows. Their
    // envelopes are not at the generic spreadsheet row offsets.
    if (row >= 2 && row <= 4) {
      instrumentCommonRow = row - 2;
      row = instrumentCommonRow;
    } else if (touchScreenData == &screenInstrumentSample || type == InstrumentType::AudioIn ||
               type == InstrumentType::EMX) {
      // These pages place their first field at y=6 and the SOURCE separator
      // at y=7 shifts Pitch..Reso down to y=8..12 (rows 4..8). The ADSR
      // strip is matched earlier by the envelope handler.
      if (row == 6) row = 3;
      else if (row >= 8 && row <= 12) row = row - 4;
      else return 0;
    } else if (type == InstrumentType::AChChid) {
      if (row >= 7 && row <= 11) row -= 4;
      else return 0;
    } else if (type == InstrumentType::AY1 && row >= 11 && row <= 14) {
      row -= 5;
      envelopeRow = 1;
    } else {
      row = touchScreenData->topRow + row - 3;
    }
  } else if (currentScreen == &screenTable) {
    row = (touchScreenData->topRow > 0 ? touchScreenData->topRow - 1 : 0) + row - 2;
  } else {
    row = touchScreenData->topRow + row - 3;
  }
  // Most tracker pages keep editable cells on rows 3..18. Their field
  // columns occupy the same 3..32 text-grid span, even when a page uses
  // wider cells (Song) or tighter cells (Phrase).
  if (row < 0 || row >= touchScreenData->rows || col < 3 ||
      (col > 32 && !envelopeRow)) return 0;
  int columns = touchScreenData->getColumnCount(row);
  if (columns <= 0) return 0;
  // Song tracks are fixed 3-character cells, unlike Phrase/Table fields
  // which deliberately use the full tracker grid width.
  int mappedCol = currentScreen == &screenSong ? (col - 3) / 3 : (col - 3) * columns / 30;
  if (instrumentCommonRow == 0) {
    mappedCol = col < 20 ? 0 : col < 28 ? 1 : 2; // Type, Load, Save
  } else if (instrumentCommonRow == 1) {
    mappedCol = col - 8; // Instrument name begins at character 8
    if (mappedCol < 0) mappedCol = 0;
  } else if (instrumentCommonRow == 2) {
    mappedCol = col < 18 ? 0 : col < 28 ? 1 : 2; // Transpose, tick, volume
  } else if (currentScreen == &screenInstrument && columns == 2) {
    mappedCol = col >= kColumnNameX[1]; // the two columns of a sound page
  }
  if (mappedCol >= columns) mappedCol = columns - 1;
  if (touchScreenData->isCellValid && !touchScreenData->isCellValid(mappedCol, row)) return 0;
  if (targetCol) *targetCol = mappedCol;
  if (targetRow) *targetRow = row;
  return 1;
}

int screenTouchTap(int col, int row) {
  if (dualScreenTap(col, row)) return 1;
  EditHistoryScope history("Touch edit");
  row -= screenScopeRows(currentScreen);
  int targetCol, targetRow;
  if (!screenTouchCellAt(col, row, &targetCol, &targetRow)) return 0;
  screenCancelNoteZoom();
  if (currentScreen == &screenSong) screenSongRememberSelected();
  touchScreenData->cursorCol = targetCol;
  touchScreenData->cursorRow = targetRow;
  // Button cells activate on the tap itself; value cells only select so
  // touch adjustment keeps working.
  if (touchScreenData->isButtonCell &&
      touchScreenData->isButtonCell(targetCol, targetRow)) {
    if (currentScreen == &screenInstrument && !editHistoryCaptureModel(cInstrument)) return 1;
    touchScreenData->onEdit(targetCol, targetRow, CellEditAction::tap);
  }
  // A button may open another screen, which clears touchScreenData.
  if (touchScreenData) screenFullRedraw(touchScreenData);
  return 1;
}

TouchAdjustResult screenTouchAdjust(int col, int row) {
  row -= screenScopeRows(currentScreen);
  int envelopeCol;
  if (screenTouchEnvelopeAt(col, row, &envelopeCol))
    return touchScreenData->cursorRow == 9 && touchScreenData->cursorCol == envelopeCol ? touchAdjustCoarse : touchAdjustNone;
  int targetCol, targetRow;
  if (!screenTouchCellAt(col, row, &targetCol, &targetRow)) return touchAdjustNone;
  if (currentScreen == &screenMonkEdit || (currentScreen == &screenInstrument &&
      (chipnomadState->project.instruments[cInstrument].type == InstrumentType::Monk ||
       chipnomadState->project.instruments[cInstrument].type == InstrumentType::SID))) {
    if (targetRow != touchScreenData->cursorRow || targetCol != touchScreenData->cursorCol)
      return touchAdjustNone;
    return touchAdjustCoarse;
  }
  // Tap selects the exact ADSR/Shape field. Once selected, accept a drag
  // anywhere across that envelope row so narrow values remain usable.
  if (currentScreen == &screenInstrument && targetRow >= 6)
    return targetRow == touchScreenData->cursorRow ? touchAdjustCoarse : touchAdjustNone;
  // A finger is wider than compact tracker cells.  Permit a one-cell halo
  // around the focused value when starting a horizontal adjustment.
  if (targetCol < touchScreenData->cursorCol - 1 ||
      targetCol > touchScreenData->cursorCol + 1 ||
      targetRow < touchScreenData->cursorRow - 1 ||
      targetRow > touchScreenData->cursorRow + 1) return touchAdjustNone;
  return ((currentScreen == &screenPhrase && touchScreenData->cursorCol == 0) ||
    currentScreen == &screenCompact) ?
    touchAdjustFine : touchAdjustCoarse;
}

void screenDrawOverlays(ScreenData* screen) {
  if (screen->selectMode == 1) {
    int selCol1, selRow1, selCol2, selRow2;
    getSelectionBounds(screen, &selCol1, &selRow1, &selCol2, &selRow2);
    screenDrawSelection(screen, 1, selCol1, selRow1, selCol2, selRow2);
  }
}


// Cursor navigation within a spreadhseet-like page
static int isCellValid(ScreenData* screen, int col, int row) {
  if (screen->isCellValid) return screen->isCellValid(col, row);
  return 1;
}

static void inputCursorCommon(ScreenData* screen, int keys, int* handled, int* redrawn) {
  if (keys == keyLeft) {
    if (screen->cursorCol > 0) {
      screen->cursorCol--;
      // If we landed on a dead cell, move up until valid
      while (!isCellValid(screen, screen->cursorCol, screen->cursorRow) && screen->cursorRow > 0) {
        screen->cursorRow--;
      }
    }
    *handled = 1;
  } else if (keys == keyRight) {
    if (screen->cursorCol < screen->getColumnCount(screen->cursorRow) - 1) {
      screen->cursorCol++;
      // If we landed on a dead cell, move up until valid
      while (!isCellValid(screen, screen->cursorCol, screen->cursorRow) && screen->cursorRow > 0) {
        screen->cursorRow--;
      }
    }
    *handled = 1;
  } else if (keys == keyUp) {
    int origRow = screen->cursorRow;
    while (screen->cursorRow > 0) {
      screen->cursorRow--;
      int columns = screen->getColumnCount(screen->cursorRow);
      if (screen->cursorCol >= columns) screen->cursorCol = columns - 1;
      if (isCellValid(screen, screen->cursorCol, screen->cursorRow)) break;
    }
    if (!isCellValid(screen, screen->cursorCol, screen->cursorRow)) {
      screen->cursorRow = origRow; // Can't move, stay put
    }
    if (screen->cursorRow < screen->topRow) {
      screen->topRow = screen->cursorRow;
      screenFullRedraw(screen);
      *redrawn = 1;
    }
    *handled = 1;
  } else if (keys == keyDown) {
    int origRow = screen->cursorRow;
    while (screen->cursorRow < screen->rows - 1) {
      screen->cursorRow++;
      int columns = screen->getColumnCount(screen->cursorRow);
      if (screen->cursorCol >= columns) screen->cursorCol = columns - 1;
      if (isCellValid(screen, screen->cursorCol, screen->cursorRow)) break;
    }
    if (!isCellValid(screen, screen->cursorCol, screen->cursorRow)) {
      screen->cursorRow = origRow; // Can't move, stay put
    }
    if (screen->cursorRow >= screen->topRow + screenVisibleRows()) {
      screen->topRow = screen->cursorRow - (screenVisibleRows() - 1);
      screenFullRedraw(screen);
      *redrawn = 1;
    }
    *handled = 1;
  }
}

static int inputNormalMode(ScreenData* screen, int keys, int tapCount) {
  int oldCursorCol = screen->cursorCol;
  int oldCursorRow = screen->cursorRow;
  int handled = 0;
  int redrawn = 0;

  inputCursorCommon(screen, keys, &handled, &redrawn);

  if (!handled) {
    if (keys == (keyShift | keyOpt) && screen->selectMode == 0) {
      // Enter select mode
      screen->selectMode = 1;
      screen->selectStartRow = screen->cursorRow;
      screen->selectStartCol = screen->cursorCol;
      screen->selectAnchorRow = screen->cursorRow;
      screen->selectAnchorCol = screen->cursorCol;
      screenFullRedraw(screen);
      handled = 1;
      redrawn = 1;
    } else if (keys == (keyDown | keyOpt)) {
      // Page down
      if (screen->cursorRow + screenVisibleRows() < screen->rows) {
        screen->cursorRow += screenVisibleRows();
        screen->topRow += screenVisibleRows();
        if (screen->topRow + screenVisibleRows() >= screen->rows) screen->topRow = screen->rows - screenVisibleRows();
        screenFullRedraw(screen);
        int columns = screen->getColumnCount(screen->cursorRow);
        if (screen->cursorCol >= columns) screen->cursorCol = columns - 1;
        redrawn = 1;
        handled = 1;
      }
    } else if (keys == (keyUp | keyOpt)) {
      // Page up
      if (screen->cursorRow - screenVisibleRows() >= 0) {
        screen->cursorRow -= screenVisibleRows();
        screen->topRow -= screenVisibleRows();
        if (screen->topRow < 0) screen->topRow = 0;
        screenFullRedraw(screen);
        int columns = screen->getColumnCount(screen->cursorRow);
        if (screen->cursorCol >= columns) screen->cursorCol = columns - 1;
        redrawn = 1;
        handled = 1;
      }
    } else if (keys == keyEdit && tapCount == 1) {
      // Edit: insert/copy value
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::tap);
    } else if (keys == keyEdit && tapCount == 2) {
      // Edit: double tap (usually increment to an empty value)
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::doubleTap);
    } else if (keys == (keyRight | keyEdit)) {
      // Edit: value small increase (usually by 1)
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::increase);
    } else if (keys == (keyLeft | keyEdit)) {
      // Edit: value small decrease (usually by 1)
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::decrease);
    } else if (keys == (keyUp | keyEdit)) {
      // Edit: value big increase
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::increaseBig);
    } else if (keys == (keyDown | keyEdit)) {
      // Edit: value big decrease
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::decreaseBig);
    } else if (keys == (keyEdit | keyOpt)) {
      // Edit: clear value
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::clear);
    } else if (keys == (keyShift | keyEdit)) {
      // Edit: paste
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::paste);
    }
  }

  if (handled && !redrawn) {
    validateCursorBounds(screen);
    if (oldCursorCol != screen->cursorCol || oldCursorRow != screen->cursorRow) {
      // Erase old cursor and headers
      screen->drawField(oldCursorCol, oldCursorRow, CellState::normal);
      screen->drawRowHeader(oldCursorRow, CellState::normal);
      screen->drawColHeader(oldCursorCol, CellState::normal);
      // Draw new headers
      screen->drawRowHeader(screen->cursorRow, CellState::focus);
      screen->drawColHeader(screen->cursorCol, CellState::focus);
    }

    // Refresh field and cursor
    screen->drawField(screen->cursorCol, screen->cursorRow, CellState::focus);
    screen->drawCursor(screen->cursorCol, screen->cursorRow);
  }

  return handled;
}

static int optPressed = 0;
static int shallowClonePressed = 0;

// Lets a screen cancel the pending copy-on-Opt-release when it consumes an
// Opt combo itself (e.g. the phrase screen's selection fill).
void screenClearOptPressed(void) {
  optPressed = 0;
}

static void moveCursorToSelectionStart(ScreenData* screen) {
  int startCol, startRow, endCol, endRow;
  getSelectionBounds(screen, &startCol, &startRow, &endCol, &endRow);
  screen->cursorCol = startCol;
  screen->cursorRow = startRow;
}

static void moveCursorBelowSelection(ScreenData* screen) {
  int startCol, startRow, endCol, endRow;
  getSelectionBounds(screen, &startCol, &startRow, &endCol, &endRow);
  screen->cursorCol = startCol;
  // Move below selection, unless last row is in selection
  if (endRow < screen->rows - 1) {
    screen->cursorRow = endRow + 1;
  } else {
    screen->cursorRow = screen->rows - 1;
  }
}

static void redrawSelection(ScreenData* screen) {
  int startCol, startRow, endCol, endRow;
  getSelectionBounds(screen, &startCol, &startRow, &endCol, &endRow);
  for (int r = max(startRow, screen->topRow); r <= min(endRow, screen->topRow + screenVisibleRows() - 1); r++) {
    for (int c = startCol; c <= endCol; c++) {
      screen->drawField(c, r, CellState::selected);
    }
  }
}

static int inputSelectMode(ScreenData* screen, int keys, int tapCount) {
  int oldCursorCol = screen->cursorCol;
  int oldCursorRow = screen->cursorRow;
  int handled = 0;
  int redrawn = 0;

  inputCursorCommon(screen, keys, &handled, &redrawn);

  if (!handled) {
    if (keys == (keyShift | keyOpt)) {
      // Switch selection mode
      int exitSelection = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::switchSelection);
      if (exitSelection) {
        screen->selectMode = 0;
        screen->cursorRow = screen->selectAnchorRow;
        screen->cursorCol = screen->selectAnchorCol;
      }
      screenFullRedraw(screen);
      redrawn = 1;
      handled = 1;
    } else if (keys == 0 && optPressed) {
      // Copy and exit select mode on Opt release (no keys pressed)
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::copy);
      if (handled) {
        screenMessage(MESSAGE_TIME, "Copied selection");
        moveCursorBelowSelection(screen);
      }
      screen->selectMode = 0;
      screenFullRedraw(screen);
      redrawn = 1;
      optPressed = 0;
    } else if (keys == 0 && shallowClonePressed) {
      // Exit select mode on Shift release after shallow clone
      screen->selectMode = 0;
      screenFullRedraw(screen);
      redrawn = 1;
      shallowClonePressed = 0;
      handled = 1;
    } else if (keys == (keyEdit | keyOpt)) {
      // Cut and exit select mode
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::cut);
      if (handled) {
        screenMessage(MESSAGE_TIME, "Cut selection");
        moveCursorToSelectionStart(screen);
      }
      screen->selectMode = 0;
      screenFullRedraw(screen);
      redrawn = 1;
      optPressed = 0;
    } else if (keys == (keyRight | keyEdit)) {
      // Multi-edit: increase values in selection
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::multiIncrease);
    } else if (keys == (keyLeft | keyEdit)) {
      // Multi-edit: decrease values in selection
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::multiDecrease);
    } else if (keys == (keyUp | keyEdit)) {
      // Multi-edit: big increase values in selection
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::multiIncreaseBig);
    } else if (keys == (keyDown | keyEdit)) {
      // Multi-edit: big decrease values in selection
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::multiDecreaseBig);
    } else if (keys == (keyShift | keyEdit) && !shallowClonePressed) {
      // Shallow clone
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::shallowClone);
      shallowClonePressed = 1;
    } else if (keys == (keyShift | keyEdit) && shallowClonePressed) {
      // Deep clone (second press while Shift still held)
      handled = screen->onEdit(screen->cursorCol, screen->cursorRow, CellEditAction::deepClone);
      screen->selectMode = 0;
      shallowClonePressed = 0;
      screenFullRedraw(screen);
      redrawn = 1;
    } else if (keys == keyEdit && tapCount == 2 && screen->getLoopRange != NULL) {
      // Double-tap A: bounce the selection to audio
      LoopRange range = screen->getLoopRange();
      if (range.enabled) {
        ExportSelection selection = {};
        selection.level = range.level;
        selection.startSongRow = range.startSongRow;
        selection.endSongRow = range.endSongRow;
        selection.startChainRow = range.startChainRow;
        selection.endChainRow = range.endChainRow;
        selection.startPhraseRow = range.startPhraseRow;
        selection.endPhraseRow = range.endPhraseRow;

        if (range.level == 0) {
          // Song selection columns are tracks
          int startCol, startRow, endCol, endRow;
          getSelectionBounds(screen, &startCol, &startRow, &endCol, &endRow);
          selection.trackMask = 0;
          for (int t = startCol; t <= endCol; t++) {
            selection.trackMask |= (uint8_t)(1u << t);
          }
        } else {
          // Chain/phrase bounce the currently viewed track
          selection.trackMask = (uint8_t)(1u << *pSongTrack);
        }

        exportBounceBegin(selection);
        return 1;
      }
      handled = 1;
    } else if (keys & keyOpt) {
      optPressed = 1;
    }
  }

  if (handled && !redrawn) {
    validateCursorBounds(screen);
    if (oldCursorCol != screen->cursorCol || oldCursorRow != screen->cursorRow) {
      // Calculate old and new selection bounds
      int oldSelCol1 = min(screen->selectStartCol, oldCursorCol);
      int oldSelCol2 = max(screen->selectStartCol, oldCursorCol);
      int oldSelRow1 = min(screen->selectStartRow, oldCursorRow);
      int oldSelRow2 = max(screen->selectStartRow, oldCursorRow);

      int newSelCol1, newSelRow1, newSelCol2, newSelRow2;
      getSelectionBounds(screen, &newSelCol1, &newSelRow1, &newSelCol2, &newSelRow2);

      // Erase old selection rectangle
      screenDrawSelection(screen, 0, oldSelCol1, oldSelRow1, oldSelCol2, oldSelRow2);

      // Re-render cells that are no longer selected
      for (int row = max(oldSelRow1, screen->topRow); row <= min(oldSelRow2, screen->topRow + screenVisibleRows() - 1); row++) {
        for (int col = oldSelCol1; col <= oldSelCol2; col++) {
          if (!(col >= newSelCol1 && col <= newSelCol2 && row >= newSelRow1 && row <= newSelRow2)) {
            CellState state = (col == screen->cursorCol && row == screen->cursorRow) ? CellState::focus : CellState::normal;
            screen->drawField(col, row, state);
          }
        }
      }

      // Render cells that are now selected
      for (int row = max(newSelRow1, screen->topRow); row <= min(newSelRow2, screen->topRow + screenVisibleRows() - 1); row++) {
        for (int col = newSelCol1; col <= newSelCol2; col++) {
          if (!(col >= oldSelCol1 && col <= oldSelCol2 && row >= oldSelRow1 && row <= oldSelRow2)) {
            screen->drawField(col, row, CellState::selected);
          }
        }
      }
    } else {
      // Cursor didn't move, redraw selection for multi-edit/shallow copy
      redrawSelection(screen);
    }
    // Draw new selection rectangle
    int selCol1, selRow1, selCol2, selRow2;
    getSelectionBounds(screen, &selCol1, &selRow1, &selCol2, &selRow2);
    screenDrawSelection(screen, 1, selCol1, selRow1, selCol2, selRow2);
  }

  return handled;
}

int screenInput(ScreenData* screen, int isKeyDown, int keys, int tapCount) {
  // Discard key up events unless no buttons are pressed (for existing logic that expects keys == 0)
  if (!isKeyDown && keys != 0) return 0;

  return (screen->selectMode == 1) ? inputSelectMode(screen, keys, tapCount) : inputNormalMode(screen, keys, tapCount);
}


///////////////////////////////////////////////////////////////////////////////
//
// Utility functions
//

void setCellColor(CellState state, int isEmpty, int hasContent) {
  const ColorScheme cs = appSettings.colorScheme;

  if (state == CellState::selected) {
    if (isEmpty) {
      gfxSetFgColor(cs.textEmpty);
    } else {
      gfxSetFgColor(cs.selection);
    }
  } else if (state == CellState::focus) {
    gfxSetFgColor(cs.cursor);
  } else if (isEmpty) {
    gfxSetFgColor(cs.textEmpty);
  } else if (hasContent) {
    gfxSetFgColor(cs.textValue);
  } else {
    gfxSetFgColor(cs.textInfo);
  }
}

void getSelectionBounds(ScreenData* screen, int* startCol, int* startRow, int* endCol, int* endRow) {
  *startCol = min(screen->selectStartCol, screen->cursorCol);
  *endCol = max(screen->selectStartCol, screen->cursorCol);
  *startRow = min(screen->selectStartRow, screen->cursorRow);
  *endRow = max(screen->selectStartRow, screen->cursorRow);
}

int isSingleColumnSelection(ScreenData* screen) {
  int startCol, startRow, endCol, endRow;
  getSelectionBounds(screen, &startCol, &startRow, &endCol, &endRow);
  return startCol == endCol;
}

LoopRange screenGetLoopRange(const AppScreen* screen) {
  extern LoopRange songScreenGetLoopRange(void);
  extern LoopRange chainScreenGetLoopRange(void);
  extern LoopRange phraseScreenGetLoopRange(void);

  if (screen == &screenSong) {
    return songScreenGetLoopRange();
  } else if (screen == &screenChain) {
    return chainScreenGetLoopRange();
  } else if (screen == &screenPhrase) {
    return phraseScreenGetLoopRange();
  }

  LoopRange range = {0};
  return range;
}

ScreenPlaybackLevel screenGetPlaybackLevel(const AppScreen* screen) {
  if (screen && screen->getPlaybackLevel) {
    return (ScreenPlaybackLevel)screen->getPlaybackLevel();
  }
  return ScreenPlaybackLevel::none;
}
