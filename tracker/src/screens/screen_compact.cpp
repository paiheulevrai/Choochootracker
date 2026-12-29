#include "screen_compact.h"
#include "screen_groovebox.h"
#include "screen_track_navigation.h"
#include "app.h"
#include "chipnomad_lib.h"
#include "corelib_gfx.h"
#include "edit_history.h"
#include "project_utils.h"
#include "utils.h"
#include <algorithm>

static ScreenData grid;
static DoubleOptTap compactTap;
static int contextSongRow = -1;
static int requestedRow;
static bool zoomedOut;
static int clipboardWidth;
static int clipboardHeight;
static std::vector<uint8_t> clipboard;

int compactTrackLength(const Project* p, int songRow, int track) {
  if (!p || songRow < 0 || songRow >= PROJECT_MAX_LENGTH ||
      track < 0 || track >= p->tracksCount) return 0;
  int index = p->song[songRow][track];
  if (p->viewMode == ViewMode::simplified) {
    if (index >= PROJECT_MAX_PATTERNS) return 0;
    return std::clamp((int)p->patterns[index].length, 1, PROJECT_MAX_PATTERN_LENGTH);
  }
  return grooveboxTrackLength(p, songRow, track);
}

int compactPhraseAt(const Project* p, int songRow, int track, int row) {
  if (row < 0 || row >= compactTrackLength(p, songRow, track) * 16) return -1;
  int phrase = p->viewMode == ViewMode::simplified ?
    p->patterns[p->song[songRow][track]].bars[row / 16].phrase :
    grooveboxPhraseAt(p, songRow, track, row / 16);
  return phrase >= 0 && phrase < PROJECT_MAX_PHRASES ? phrase : -1;
}

static int columns(int) {
  return std::min(8, (int)chipnomadState->project.tracksCount);
}

static int rowCount() {
  int rows = 16;
  for (int track = 0; track < columns(0); ++track)
    rows = std::max(rows, compactTrackLength(&chipnomadState->project, *pSongRow, track) * 16);
  return rows + 1;
}

static void drawStatic() {
  gfxSetFgColor(appSettings.colorScheme.textTitles);
  gfxPrint(0, 0, "PHRASES");
  gfxSetFgColor(appSettings.colorScheme.textInfo);
  gfxPrint(21, 0, "OPT x2: zoom");
}

static void drawField(int track, int row, CellState state) {
  if (row < grid.topRow || row >= grid.topRow + screenVisibleRows()) return;
  Project* p = &chipnomadState->project;
  int phrase = compactPhraseAt(p, *pSongRow, track, row);
  int length = compactTrackLength(p, *pSongRow, track) * 16;
  const char* text = row == length ? "END" : "   ";
  if (phrase >= 0) text = noteName(p, p->phrases[phrase].rows[row % 16].note);
  bool empty = phrase < 0 || p->phrases[phrase].rows[row % 16].note == EMPTY_VALUE_8;
  setCellColor(state, empty, 1);
  const auto* playing = &chipnomadGetPlaybackStatus(chipnomadState)->tracks[track];
  if (phrase >= 0 && playing->mode != PlaybackMode::stopped &&
      playing->mode != PlaybackMode::phraseRow && playing->songRow == *pSongRow &&
      playing->chainRow * 16 + playing->phraseRow == row)
    gfxSetFgColor(appSettings.colorScheme.playMarkers);
  gfxPrint(compactTrackStart + track * compactTrackStride, 3 + row - grid.topRow, text);
}

static void drawRowHeader(int row, CellState state) {
  if (row < grid.topRow || row >= grid.topRow + screenVisibleRows()) return;
  const auto cs = appSettings.colorScheme;
  gfxSetFgColor(state == CellState::focus ? cs.cursor :
    row % 4 == 0 ? cs.textTitles : cs.textInfo);
  if (row >= 256) gfxPrintf(0, 3 + row - grid.topRow, "%03X", row);
  else gfxPrintf(0, 3 + row - grid.topRow, "%02X%s", row, row % 16 == 0 ? "|" : " ");
}

static void drawColHeader(int track, CellState state) {
  gfxSetFgColor(state == CellState::focus ?
    appSettings.colorScheme.cursor : appSettings.colorScheme.textInfo);
  gfxPrintf(compactTrackStart + track * compactTrackStride, 2, "T%d ", track + 1);
}

static void drawCursor(int track, int row) {
  gfxCursor(compactTrackStart + track * compactTrackStride, 3 + row - grid.topRow, compactTrackWidth);
}

static void drawSelection(int firstTrack, int firstRow, int lastTrack, int lastRow) {
  gfxRect(compactTrackStart + firstTrack * compactTrackStride, 3 + firstRow - grid.topRow,
    (lastTrack - firstTrack) * compactTrackStride + compactTrackWidth, lastRow - firstRow + 1);
}

static void fullRedraw() {
  grid.rows = rowCount();
  screenFullRedraw(&grid);
}

static int onEdit(int track, int row, CellEditAction action) {
  if (action == CellEditAction::switchSelection) return 1;
  int firstTrack = track, lastTrack = track, firstRow = row, lastRow = row;
  if (grid.selectMode == 1)
    getSelectionBounds(&grid, &firstTrack, &firstRow, &lastTrack, &lastRow);
  const Project* p = &chipnomadState->project;
  const bool copy = action == CellEditAction::copy || action == CellEditAction::cut;
  const bool paste = action == CellEditAction::paste;
  if (paste) {
    if (clipboard.empty()) {
      screenMessage(MESSAGE_TIME_ERROR, "No compact notes to paste");
      return 1;
    }
    lastTrack = firstTrack + clipboardWidth - 1;
    lastRow = firstRow + clipboardHeight - 1;
  }
  if (lastTrack >= columns(0) || lastRow >= grid.rows) {
    screenMessage(MESSAGE_TIME_ERROR, "Notes extend beyond this pattern");
    return 1;
  }
  for (int t = firstTrack; t <= lastTrack; ++t)
    for (int r = firstRow; r <= lastRow; ++r)
      if (compactPhraseAt(p, *pSongRow, t, r) < 0) {
        screenMessage(MESSAGE_TIME_ERROR, "End of track: use the full editor");
        return 1;
      }
  if (copy) {
    clipboardWidth = lastTrack - firstTrack + 1;
    clipboardHeight = lastRow - firstRow + 1;
    clipboard.clear();
    for (int r = firstRow; r <= lastRow; ++r)
      for (int t = firstTrack; t <= lastTrack; ++t)
        clipboard.push_back(p->phrases[compactPhraseAt(p, *pSongRow, t, r)].rows[r % 16].note);
    if (action == CellEditAction::copy) return 1;
  }
  if (action == CellEditAction::shallowClone || action == CellEditAction::deepClone ||
      action == CellEditAction::doubleTap) {
    screenMessage(MESSAGE_TIME_ERROR, "Use the full editor for this action");
    return 1;
  }
  std::vector<CompactNoteEdit> edits;
  for (int r = firstRow; r <= lastRow; ++r) {
    for (int t = firstTrack; t <= lastTrack; ++t) {
      int value = paste ? clipboard[(r - firstRow) * clipboardWidth + t - firstTrack] :
        action == CellEditAction::cut ? EMPTY_VALUE_8 : -1;
      edits.push_back({t, r, convertMultiAction(action), value});
    }
  }
  if (phraseScreenEditNotes(edits)) fullRedraw();
  return 1;
}

static void init() {
  grid = {};
  grid.rows = 16;
  grid.getColumnCount = columns;
  grid.drawStatic = drawStatic;
  grid.drawField = drawField;
  grid.drawRowHeader = drawRowHeader;
  grid.drawColHeader = drawColHeader;
  grid.drawCursor = drawCursor;
  grid.drawSelection = drawSelection;
  grid.onEdit = onEdit;
  contextSongRow = -1;
  clipboard.clear();
  compactTap.cancel();
}

static void setup(int) {
  compactTap.cancel();
  if (contextSongRow != *pSongRow) grid.topRow = 0;
  contextSongRow = *pSongRow;
  grid.cursorCol = *pSongTrack;
  grid.selectMode = 0;
  grid.rows = rowCount();
  grid.cursorRow = std::clamp(requestedRow, 0, grid.rows - 1);
}

void compactScreenOpen(int row) {
  zoomedOut = true;
  requestedRow = row;
  screenSetup(&screenCompact, -1);
}

bool compactScreenZoomedOut() { return zoomedOut; }

void compactScreenSetZoomedOut(bool value) { zoomedOut = value; }

void compactScreenResume() {
  requestedRow = contextSongRow == *pSongRow && grid.cursorCol == *pSongTrack &&
                 grid.cursorRow / 16 == *pChainRow ?
                 grid.cursorRow : *pChainRow * 16;
}

static int onInput(int down, int keys, int taps) {
  EditHistoryScope history("Multitrack notes");
  if (grid.selectMode == 0) {
    if (compactTap.input(down, keys, taps)) {
      if (compactPhraseAt(&chipnomadState->project, *pSongRow,
          grid.cursorCol, grid.cursorRow) < 0)
        screenMessage(MESSAGE_TIME_ERROR, "End of track: no phrase to zoom");
      else phraseScreenOpenNote(grid.cursorRow);
      return 1;
    }
    if (down && keys == (keyShift | keyLeft)) {
      screenSetup(canonicalSimplifiedActive ||
        compactTrackLength(&chipnomadState->project, *pSongRow, grid.cursorCol) == 0 ?
        &screenSong : &screenChain, -1);
      return 1;
    }
    if (down && keys == (keyShift | keyRight)) {
      int phrase = compactPhraseAt(&chipnomadState->project, *pSongRow,
        grid.cursorCol, grid.cursorRow);
      if (phrase < 0) screenMessage(MESSAGE_TIME_ERROR, "End of track");
      else {
        const int previousChainRow = *pChainRow;
        *pChainRow = grid.cursorRow / 16;
        if (!trackNavigationOpenInstrument(*pSongRow, *pChainRow,
                                           grid.cursorRow % 16, grid.cursorCol))
          *pChainRow = previousChainRow;
      }
      return 1;
    }
    if (down && keys == (keyShift | keyUp)) {
      screenSetup(&screenGroove, -1);
      return 1;
    }
  } else compactTap.cancel();
  int handled = screenInput(&grid, down, keys, taps);
  *pSongTrack = grid.cursorCol;
  *pChainRow = std::min(15, grid.cursorRow / 16);
  return handled;
}

static void draw() {
  *pSongTrack = grid.cursorCol;
  *pChainRow = std::min(15, grid.cursorRow / 16);
  if (grid.rows != rowCount()) fullRedraw();
  for (int row = grid.topRow; row < std::min(grid.rows, grid.topRow + screenVisibleRows()); ++row)
    for (int track = 0; track < columns(0); ++track) {
      int c1 = 0, c2 = -1, r1 = 0, r2 = -1;
      if (grid.selectMode == 1) getSelectionBounds(&grid, &c1, &r1, &c2, &r2);
      CellState state = grid.selectMode == 1 && track >= c1 && track <= c2 &&
        row >= r1 && row <= r2 ? CellState::selected :
        track == grid.cursorCol && row == grid.cursorRow ? CellState::focus : CellState::normal;
      drawField(track, row, state);
    }
  if (grid.selectMode == 0) drawCursor(grid.cursorCol, grid.cursorRow);
  screenDrawOverlays(&grid);
}

void screenCancelNoteZoom() {
  compactTap.cancel();
  phraseScreenCancelNoteTap();
  screenMixerCancelDoubleOpt();
}

static ScreenPlaybackLevel playbackLevel() {
  return ScreenPlaybackLevel::chain;
}

const AppScreen screenCompact = {init, setup, fullRedraw, draw, onInput, playbackLevel};
