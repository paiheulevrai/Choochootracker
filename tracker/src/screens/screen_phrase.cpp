#include "screens.h"
#include "edit_history.h"
#include "common.h"
#include "corelib_gfx.h"
#include "utils.h"
#include "chipnomad_lib.h"
#include "playback_internal.h"
#include "project_utils.h"
#include "pattern_utils.h"
#include "copy_paste.h"
#include "help.h"
#include "synth/sample_voice.h"
#include "screen_groovebox.h"
#include "screen_compact.h"
#include "app.h"
#include "field_style.h"
#include <climits>
#include <algorithm>

static int phraseIdx = 0;
static PhraseRow *phraseRows = NULL;
static int isFxEdit = 0;
static DoubleOptTap noteZoomTap;
static int zoomNoteRow = -1;
struct NoteEntryContext {
  uint8_t note = 48;
  uint8_t instrument = 0;
  uint16_t volume = PHRASE_VOLUME_MAX;
  bool initialized = false;
};
static NoteEntryContext trackNoteEntry[PROJECT_MAX_TRACKS];

// Empty-phrase safety: when there's no phrase at the current cursor (the
// classic-mode chain row is EMPTY_VALUE_16, or the simplified-mode pattern
// bar has no phrase assigned), `phraseRows` points at this scratch buffer
// instead of a wild address. Reads return empty values, writes are silently
// discarded (the scratch is reset on every setup()).
static PhraseRow scratchPhraseRows[16];
static int hasPhrase = 0;  // 1 when phraseRows points at a real phrase

// Pattern-mode state (simplified view). When in simplified mode, row 0 of
// this screen shows the pattern header (Pattern / Length / Loop) and edits
// the active pattern. `patternHeaderField` tracks which header field the
// cursor is on (or 0 if it's on the phrase grid):
//   0 = phrase grid (normal phrase row editing)
//   1 = Length value
//   2 = Loop (BAR / PAT — the project's playheadMode)
// The header is reachable from any bar via SHIFT+UP (first press → header,
// second press → Groove screen). LEFT/RIGHT cycle the fields; UP/DOWN exit
// back to the phrase grid.
static int patternHeaderField = 0;
// Pattern this screen edits in simplified mode (mirrors
// song[*pSongRow][*pSongTrack] but cached so we can detect when it changes).
static int currentPatternIdx = -1;
static uint8_t lastBarTranspose = 0;
static bool canonicalBarExclusive = false;
static int canonicalOwnedPhrase = -1;
static bool canonicalEditPending = false;

// Mutate reference state (defined below; reset from init/setup and
// re-captured from draw() when selection mode closes).
static uint8_t mutateOriginalNotes[16];
static int mutateReferenceValid = 0;
static void mutateCaptureReference(int startRow, int endRow);

static uint8_t lastNote = 48;
static uint8_t lastInstrument = 0;

static uint16_t lastVolume = PHRASE_VOLUME_MAX;
static FXCell lastFX = {FX_ID_EMPTY, 0};

// Selection fill/mutate/arp cycle positions (see the fill section below).
static int fillCycleIndex = 0;
static int mutateCycleIndex = 0;
static int arpCycleIndex = 0;
// 0 = the slice-spread phase is still pending in a mixed selection,
// 1 = the random arp phase has taken over (reset with the cycles).
static int arpSlicePhase = 0;

// Selection-mode combo hints (session-only): while a selection is active,
// draw() rotates a hint for the selection combos in the message bar every
// 2 s (120 frames at 60 FPS). The rotation pauses while any other
// message is active and restarts from the first hint when selection mode
// is entered or left.
static int selectionHintPhase = 0;
static int selectionHintActive = 0;

// Velocity randomize (B+UP on a velocity-only selection): the first press
// of a hold captures the selection's volumes so the 4th press can restore
// them; presses 1-3 apply the Minimal (+-20), Medium (+-50) and Random
// (fully random) patterns.
static uint16_t velocityOriginalVolumes[16];
static int velocityCycleIndex = 0;

static int getColumnCount(int row);
static void drawStatic(void);
static void drawField(int col, int row, CellState state);
static void drawRowHeader(int row, CellState state);
static void drawColHeader(int col, CellState state);
static void drawCursor(int col, int row);
static void drawSelection(int col1, int row1, int col2, int row2);
static int onEdit(int col, int row, CellEditAction action);
static LoopRange getLoopRange(void);
static uint8_t noteLockSnap(uint8_t note, int up);
static bool canonicalWritable(bool phraseEdit);
static void canonicalFinishEdit();

static int columnX[] = {3, 7, 10, 13, 16, 19, 22, 25, 28, 31};

static ScreenData screen = {
  .rows = 16,
  .cursorRow = 0,
  .cursorCol = 0,
  .topRow = 0,
  .selectMode = 0,
  .selectStartRow = 0,
  .selectStartCol = 0,
  .selectAnchorRow = 0,
  .selectAnchorCol = 0,
  .playbackLevel = ScreenPlaybackLevel::none,
  .getColumnCount = getColumnCount,
  .drawStatic = drawStatic,
  .drawCursor = drawCursor,
  .drawSelection = drawSelection,
  .drawRowHeader = drawRowHeader,
  .drawColHeader = drawColHeader,
  .drawField = drawField,
  .onEdit = onEdit,
  .onInput = NULL,
  .onRawInput = NULL,
  .isCellValid = NULL,
  .getLoopRange = getLoopRange,
};

static void init(void) {
  noteZoomTap.cancel();
  zoomNoteRow = -1;
  for (auto& entry : trackNoteEntry) entry = {};
  canonicalOwnedPhrase = -1;
  canonicalEditPending = false;
  lastBarTranspose = 0;
  lastNote = 48;
  lastInstrument = 0;
  lastVolume = PHRASE_VOLUME_MAX;
  lastFX = {FX_ID_EMPTY, 0};
  screen.cursorRow = 0;
  screen.cursorCol = 0;
  screen.topRow = 0;
  screen.selectMode = 0;
  screen.selectStartRow = 0;
  screen.selectStartCol = 0;
  screen.selectAnchorRow = 0;
  screen.selectAnchorCol = 0;
  isFxEdit = 0;
  fillCycleIndex = 0;
  mutateCycleIndex = 0;
  mutateReferenceValid = 0;
  arpCycleIndex = 0;
  arpSlicePhase = 0;
  velocityCycleIndex = 0;
}

static void setup(int input) {
  noteZoomTap.cancel();
  canonicalBarExclusive = false;
  canonicalOwnedPhrase = -1;
  canonicalEditPending = false;
  Project* p = &chipnomadState->project;
  if (p->viewMode == ViewMode::simplified) {
    // Resolve the phrase from the current pattern bar.
    currentPatternIdx = p->song[*pSongRow][*pSongTrack];
    if (currentPatternIdx != EMPTY_VALUE_16 && currentPatternIdx < PROJECT_MAX_PATTERNS) {
      Pattern* pat = &p->patterns[currentPatternIdx];
      int bar = *pChainRow;
      int len = pat->length;
      if (len < 1) len = 1;
      if (len > PROJECT_MAX_PATTERN_LENGTH) len = PROJECT_MAX_PATTERN_LENGTH;
      if (bar < 0) bar = 0;
      if (bar >= len) bar = len - 1;
      *pChainRow = bar;  // clamp
      phraseIdx = pat->bars[bar].phrase;
      // Lazy allocation: new projects start with empty song rows, so a bar
      // may have no phrase yet. Allocate one on the fly so notes entered
      // here stick (and survive scrolling away and back).
      if (phraseIdx == EMPTY_VALUE_16 && input != -2) {
        int fresh = findEmptyPhraseForTrack(p, *pSongTrack);
        if (fresh != EMPTY_VALUE_16) {
          if (!editHistoryCapture(p, EditObject::pattern, currentPatternIdx) ||
              !editHistoryCapture(p, EditObject::phrase, fresh)) return;
          phraseClear(&p->phrases[fresh]);
          pat->bars[bar].phrase = (uint16_t)fresh;
          phraseIdx = fresh;
          projectModified = 1;
          chipnomadQueueProjectRefresh(chipnomadState);
        } else {
          screenMessage(MESSAGE_TIME_ERROR, "No free phrases");
        }
      }
      // Clone-on-write: a bar sharing its phrase with another bar (multiplied
      // pattern) or any chain row gets its own copy BEFORE the user edits it,
      // so typing notes into one bar never mutates its siblings or the
      // classic view's phrases.
      if (phraseIdx != EMPTY_VALUE_16 && input != -2) {
        int exclusive = patternEnsureBarExclusive(p, NULL, currentPatternIdx,
          bar, *pSongTrack);
        if (exclusive == EMPTY_VALUE_16) {
          phraseIdx = EMPTY_VALUE_16;
          screenMessage(MESSAGE_TIME_ERROR, "Cannot isolate phrase");
        } else if (exclusive != phraseIdx) {
          phraseIdx = exclusive;
          projectModified = 1;
          chipnomadQueueProjectRefresh(chipnomadState);
        }
      }
    } else {
      phraseIdx = EMPTY_VALUE_16;
    }
  } else {
    currentPatternIdx = canonicalSimplifiedActive ? p->song[*pSongRow][*pSongTrack] : -1;
    if (canonicalSimplifiedActive) {
      int length = grooveboxTrackLength(p, *pSongRow, *pSongTrack);
      *pChainRow = std::clamp(*pChainRow, 0, std::max(0, length - 1));
    }
    // Classic mode: song cell is a chain index. Guard against out-of-range
    // chainRow (the caller should clamp, but be defensive).
    int chainIdx = p->song[*pSongRow][*pSongTrack];
    if (chainIdx != EMPTY_VALUE_16 && chainIdx < PROJECT_MAX_CHAINS &&
        *pChainRow >= 0 && *pChainRow < 16) {
      phraseIdx = p->chains[chainIdx].rows[*pChainRow].phrase;
    } else {
      phraseIdx = EMPTY_VALUE_16;
    }
  }

  // Always reset the scratch so any stale data from a previous "no phrase"
  // session is cleared. If we end up with no real phrase, reads return these
  // empty values and writes go nowhere.
  for (int i = 0; i < 16; i++) {
    scratchPhraseRows[i].note = EMPTY_VALUE_8;
    scratchPhraseRows[i].instrument = EMPTY_VALUE_8;
    scratchPhraseRows[i].volume = EMPTY_VALUE_16;
    for (int f = 0; f < 3; f++) {
      scratchPhraseRows[i].fx[f] = {FX_ID_EMPTY, 0};
    }
  }

  if (phraseIdx != EMPTY_VALUE_16 && phraseIdx < PROJECT_MAX_PHRASES) {
    phraseRows = p->phrases[phraseIdx].rows;
    hasPhrase = 1;
  } else {
    // No phrase at this cursor (classic chain row empty, or simplified
    // pattern bar has no phrase). Point at the scratch buffer so all
    // dereferences are safe; writes go to scratch and are discarded on
    // the next setup().
    phraseRows = scratchPhraseRows;
    hasPhrase = 0;
  }
  screen.selectMode = 0;
  isFxEdit = 0;
  patternHeaderField = 0;
  fillCycleIndex = 0;
  mutateCycleIndex = 0;
  mutateReferenceValid = 0;
  arpCycleIndex = 0;
  arpSlicePhase = 0;
  velocityCycleIndex = 0;
  if (zoomNoteRow >= 0) {
    screen.cursorRow = zoomNoteRow;
    screen.cursorCol = 0;
    screen.topRow = 0;
    zoomNoteRow = -1;
    const auto& entry = trackNoteEntry[*pSongTrack];
    if (entry.initialized) {
      lastNote = entry.note;
      lastInstrument = entry.instrument;
      lastVolume = entry.volume;
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
//
// Drawing functions
//

static int getColumnCount(int row) {
  return 9;
}

static void drawStatic(void) {
  gfxSetFgColor(appSettings.colorScheme.textTitles);
  Project* p = &chipnomadState->project;
  if (canonicalSimplifiedActive && p->viewMode == ViewMode::classic) {
    gfxPrintf(0, 0, "Pattern %s", currentPatternIdx >= 0 && currentPatternIdx < PROJECT_MAX_CHAINS ?
      byteToHex(currentPatternIdx) : "--");
    fieldDrawLabel(12, 0, "Length", patternHeaderField == 1 ? CellState::focus : CellState::normal);
    gfxSetFgColor(fieldValueColor(patternHeaderField == 1 ? CellState::focus : CellState::normal));
    gfxPrintf(19, 0, "%02d", grooveboxTrackLength(p, *pSongRow, *pSongTrack));
    fieldDrawLabel(31, 0, "Loop", patternHeaderField == 2 ? CellState::focus : CellState::normal);
    gfxSetFgColor(fieldNameColor(patternHeaderField == 2 ? CellState::focus : CellState::normal));
    gfxPrint(36, 0, p->playheadMode == PlayheadMode::loopActiveBar ? "BAR" : "PAT");
    fieldDrawLabel(22, 0, "TR", patternHeaderField == 3 ? CellState::focus : CellState::normal);
    gfxSetFgColor(fieldValueColor(patternHeaderField == 3 ? CellState::focus : CellState::normal));
    gfxPrintf(25, 0, "%+04d", currentPatternIdx >= 0 && currentPatternIdx < PROJECT_MAX_CHAINS ?
      (int8_t)p->chains[currentPatternIdx].rows[*pChainRow].transpose : 0);
  } else if (p->viewMode == ViewMode::simplified && currentPatternIdx >= 0 &&
      currentPatternIdx < PROJECT_MAX_PATTERNS) {
    // Pattern header: "Pattern 05*       Length 04   Loop BAR"
    // Codebase style: lowercase labels, no brackets, value right after the
    // label. A wide gap separates the Pattern group from the Length/Loop
    // group so the header doesn't look cramped. Positions:
    //   Pattern: x=0..10 ("Pattern %02X" + reuse mark at x=10)
    //   Length:  label x=20, value x=27..28
    //   Loop:    label x=31, value x=36..38 ("BAR" / "PAT")
    Pattern* pat = &p->patterns[currentPatternIdx];
    int len = pat->length;
    if (len < 1) len = 1;
    if (len > PROJECT_MAX_PATTERN_LENGTH) len = PROJECT_MAX_PATTERN_LENGTH;
    gfxPrintf(0, 0, "Pattern %02X", currentPatternIdx);
    gfxPrintf(20, 0, "Length %02d", len);
    gfxPrintf(31, 0, "Loop %s",
      p->playheadMode == PlayheadMode::loopActiveBar ? "BAR" : "PAT");
  } else {
    gfxPrintf(0, 0, "PHRASE %03X%c", phraseIdx, isPhraseUsedElsewhere(&chipnomadState->project, phraseIdx, chipnomadState->project.song[*pSongRow][*pSongTrack], *pChainRow) ? '*' : ' ');
  }
}

static void fullRedraw(void) {
  if (isFxEdit) fxEditRedraw();
  else screenFullRedraw(&screen);
}

int phraseScreenRecordMidi(uint8_t note, uint8_t instrument, uint8_t velocity) {
  if (isFxEdit || screen.selectMode > 0 || !phraseRows) {
    screenMessage(MESSAGE_TIME_ERROR, "Exit phrase selection/FX edit to record");
    return 0;
  }
  EditHistoryScope history("MIDI note");
  if (!canonicalWritable(true)) return 0;
  if (!hasPhrase) {
    screenMessage(MESSAGE_TIME_ERROR, "No phrase at cursor");
    return 0;
  }
  if (!editHistoryCapture(EditObject::phrase, phraseIdx)) return 0;
  note = noteLockSnap(note, 0);
  midiRecordStep(chipnomadState->project.phrases[phraseIdx], screen.cursorRow, note, instrument, velocity);
  lastNote = note;
  lastInstrument = instrument;
  lastVolume = velocity;
  projectModified = 1;
  canonicalFinishEdit();
  fullRedraw();
  return 1;
}

uint8_t phraseScreenMidiInstrument(void) {
  return lookupInstrument(&chipnomadState->project, *pSongRow, *pChainRow, screen.cursorRow, *pSongTrack);
}

static void drawField(int col, int row, CellState state) {
  if (row < screen.topRow || row >= screen.topRow + screenVisibleRows()) return;
  int x = columnX[col];
  int y = 3 + row - screen.topRow;
  if (col == 0) {
    // Note
    uint8_t value = phraseRows[row].note;
    setCellColor(state, value == EMPTY_VALUE_8, 1);
    gfxPrint(x, y, noteName(&chipnomadState->project, value));
  } else if (col == 1 || col == 2) {
    // Instrument and volume
    uint16_t value = (col == 1) ? phraseRows[row].instrument : phraseRows[row].volume;
    setCellColor(state, value == (col == 1 ? EMPTY_VALUE_8 : EMPTY_VALUE_16), 1);
    gfxPrint(x, y, col == 1 ? byteToHexOrEmpty((uint8_t)value) : volumeToHexOrEmpty(value));
  } else if (col == 3 || col == 5 || col == 7) {
    // FX name
    FXId fx = phraseRows[row].fx[(col - 3) / 2].command;
    setCellColor(state, fx == FX_ID_EMPTY, 1);
    gfxPrint(x, y, fx == FX_ID_EMPTY ? "---" : fxNames[fx].name);
  } else if (col == 4 || col == 6 || col == 8) {
    // FX value
    uint8_t value = phraseRows[row].fx[(col - 4) / 2][1];
    setCellColor(state, 0, phraseRows[row].fx[(col - 3) / 2].command != FX_ID_EMPTY);
    gfxPrint(x, y, byteToHex(value));
  }
}

static void drawRowHeader(int row, CellState state) {
  if (row < screen.topRow || row >= screen.topRow + screenVisibleRows()) return;
  const ColorScheme cs = appSettings.colorScheme;
  // Classic codebase striping in BOTH views: rows 0/4/8/C use the titles
  // color, the rest the info color (the pattern-view bar shading was
  // removed — the classic look applies everywhere).
  gfxSetFgColor((state == CellState::focus) ? cs.cursor
                : ((row & 3) == 0 ? cs.textTitles : cs.textInfo));
  gfxPrintf(1, 3 + row - screen.topRow, "%X", row);
}

static void drawColHeader(int col, CellState state) {
  const ColorScheme cs = appSettings.colorScheme;
  gfxSetFgColor((state == CellState::focus) ? cs.cursor : cs.textInfo);

  switch (col) {
    case 0:
      gfxPrint(3, 2, "N");
      break;
    case 1:
      gfxPrint(7, 2, "I");
      break;
    case 2:
      gfxPrint(10, 2, "V");
      break;
    case 3:
    case 4:
      gfxPrint(13, 2, "FX1");
      break;
    case 5:
    case 6:
      gfxPrint(19, 2, "FX2");
      break;
    case 7:
    case 8:
      gfxPrint(25, 2, "FX3");
      break;
    default:
      break;
  }
}

static void drawCursor(int col, int row) {
  if (canonicalSimplifiedActive && patternHeaderField) return;
  if (row < screen.topRow || row >= screen.topRow + screenVisibleRows()) return;
  int width = 2;
  if (col == 0 || col == 3 || col == 5 || col == 7) width = 3;
  gfxCursor(col == 0 ? 3 : 4 + col * 3, 3 + row - screen.topRow, width);
}

static void drawSelection(int col1, int row1, int col2, int row2) {
  int x = columnX[col1];
  int w = columnX[col2 + 1] - x - 1;
  int y = 3 + row1 - screen.topRow;
  int h = row2 - row1 + 1;
  if (col2 == 3 || col2 == 5 || col2 == 7) w++;
  gfxRect(x, y, w, h);
}

// Advance the rotating selection-mode hint. Called from draw() while a
// selection is active and no other message is showing; each call displays
// the next hint for 2 s.
static void selectionUpdateHint(void) {
  if (!selectionHintActive) {
    // Selection mode was just entered: restart the rotation.
    selectionHintActive = 1;
    selectionHintPhase = 0;
  }
  // Hints are scoped to the selection's columns: a velocity-only
  // selection only offers the velocity randomize, selections covering
  // the note column get the full rotation, anything else gets none.
  int startCol, startRow, endCol, endRow;
  getSelectionBounds(&screen, &startCol, &startRow, &endCol, &endRow);
  if (startCol == endCol && startCol == 2) {
    screenMessage(120, "OPT + UP = randomize velocity");
    return;
  }
  if (startCol != 0) return;
  static const char* hints[] = {
    "EDIT + DIR = batch note edit",
    "Double-tap EDIT: resample selection",
    "OPT + LEFT = pattern fill",
    "OPT + RIGHT = random fill",
    "OPT + UP = mutate/randomize velocity",
    "OPT + DOWN = random arp/slice spread",
  };
  screenMessage(120, "%s", hints[selectionHintPhase++ % 6]);
}

static void draw(void) {
  if (isFxEdit) return;

  // ── Pattern header cursor (simplified view only) ─────────────────────────
  // When the cursor is on the pattern header (patternHeaderField != 0), draw
  // an underline cursor at the active header field's value. Header layout:
  //   "Pattern 05*       Length 04   Loop BAR"
  //    0      5  7-8      20     27-28  31     36-38
  //   patternHeaderField == 1 (Length value): cursor at x=27, width=2
  //   patternHeaderField == 2 (Loop value):   cursor at x=36, width=3
  if (patternHeaderField != 0 &&
      (chipnomadState->project.viewMode == ViewMode::simplified || canonicalSimplifiedActive) &&
      currentPatternIdx >= 0 && currentPatternIdx < PROJECT_MAX_PATTERNS) {
    int x = canonicalSimplifiedActive ? 19 : 27, width = 2;
    if (patternHeaderField == 2) { x = 36; width = 3; }
    if (patternHeaderField == 3) { x = 25; width = 4; }
    gfxSetFgColor(appSettings.colorScheme.textDefault);
    gfxCursor(x, 0, width);
  }

  // Rotating combo hints while a selection is active: only when no other
  // message (action feedback, error) is showing. The selectMode 1->0
  // transition also re-captures the mutate reference, so the next
  // selection session mutates from the sequence as it stands now.
  if (screen.selectMode == 1) {
    if (!screenGetActiveMessage()[0]) selectionUpdateHint();
  } else {
    if (selectionHintActive && mutateReferenceValid) {
      int startCol, startRow, endCol, endRow;
      getSelectionBounds(&screen, &startCol, &startRow, &endCol, &endRow);
      mutateCaptureReference(startRow, endRow);
    }
    selectionHintActive = 0;
  }

  gfxClearRect(0, 3, 1, screenVisibleRows());
  gfxSetFgColor(appSettings.colorScheme.textInfo);
  if (*pChainRow >= screen.topRow && *pChainRow < screen.topRow + screenVisibleRows())
    gfxPrint(0, 3 + *pChainRow - screen.topRow, "<");

  gfxClearRect(2, 3, 1, screenVisibleRows());
  const PlaybackTrackState* track = &chipnomadGetPlaybackStatus(chipnomadState)->tracks[*pSongTrack];
  if (track->mode != PlaybackMode::stopped && track->mode != PlaybackMode::phraseRow && track->songRow != EMPTY_VALUE_16) {
    // Chain row (or pattern bar in simplified view).
    if (*pSongRow == track->songRow && track->chainRow >= screen.topRow &&
        track->chainRow < screen.topRow + screenVisibleRows()) {
      gfxSetFgColor(appSettings.colorScheme.playMarkers);
      gfxPrint(0, 3 + track->chainRow - screen.topRow, "<");
    }

    // Phrase row — viewMode-aware lookup.
    int playingPhrase = playbackResolvePhraseAt(&chipnomadState->project, track->songRow, *pSongTrack, track->chainRow);
    if (playingPhrase == phraseIdx) {
      int row = track->phraseRow;
      if (row >= screen.topRow && row < screen.topRow + screenVisibleRows()) {
        gfxSetFgColor(appSettings.colorScheme.playMarkers);
        gfxPrint(2, 3 + row - screen.topRow, ">");
      }
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
//
// Note Lock: when the scale engine runs in Note Lock mode, notes typed into
// the phrase are snapped to the nearest note of the project scale (up when
// raising a note, down otherwise). Sliced-sample instruments are exempt:
// their notes select slices chromatically from C-0, not pitches. Non-12-TET
// pitch tables are exempt too, matching the playback quantizer's gate.
//

// 1 when notes entered on the current track must be locked to the scale.
static int noteLockActive(void) {
  Project* p = &chipnomadState->project;
  if (!p->scaleMode || !p->scaleApply) return 0;
  if (p->pitchTable.octaveSize != 12) return 0;
  // The track checkboxes in the Scale screen gate the mode per track.
  if (!(p->scaleTracksMask & (1u << *pSongTrack))) return 0;
  return 1;
}

// 1 when the instrument resolved for this position is a sliced sample (its
// notes are slice indices from C-0, so they must stay chromatic).
static int noteLockSlicedSampleHere(int row) {
  uint8_t instrument = phraseRows[row].instrument;
  if (instrument == EMPTY_VALUE_8)
    instrument = lookupInstrument(&chipnomadState->project, *pSongRow, *pChainRow, row, *pSongTrack);
  if (instrument == EMPTY_VALUE_8) return 0;
  const Instrument* inst = &chipnomadState->project.instruments[instrument];
  if (inst->type != InstrumentType::Sample) return 0;
  return sampleActsAsSliced(&inst->chip.sample);
}

// 1 for edit actions that raise a value (EDIT + RIGHT/UP, including their
// multi-edit forms): those snap to the next scale note above instead of the
// one below.
static int noteLockSnapUp(CellEditAction action) {
  return action == CellEditAction::increase || action == CellEditAction::increaseBig ||
    action == CellEditAction::multiIncrease || action == CellEditAction::multiIncreaseBig;
}

// Snap a note being entered to the project scale: increases snap up to the
// next scale note, every other edit snaps down (the quantizer direction).
// Returns the note unchanged when Note Lock doesn't apply.
static uint8_t noteLockSnap(uint8_t note, int up) {
  if (!noteLockActive()) return note;
  if (noteLockSlicedSampleHere(screen.cursorRow)) return note;
  Project* p = &chipnomadState->project;
  uint16_t mask = p->scalePreset == scaleCustom ? p->scaleCustomMask : scalePresetMask(p->scalePreset);
  return up ? scaleSnapNoteUp(note, p->scaleRoot, mask, p->pitchTable.length)
    : scaleQuantizeNote(note, p->scaleRoot, mask, p->pitchTable.length);
}

///////////////////////////////////////////////////////////////////////////////
//
// Selection fill (note column only): with a selection active, B+LEFT
// cycles fixed rhythm patterns and B+RIGHT applies randomized fills. Every
// press first erases the selection's note cells, then writes the current
// cycle step; the step after the last pattern erases only and the pattern
// cycle restarts, while random fills cycle indefinitely. Releasing B
// resets the pattern cycle. Patterns are aligned to absolute phrase rows,
// so a partial selection only receives the steps that fall inside it.
// Placed notes carry the last used instrument and volume; every fill
// press first clears the selection's note, instrument and volume cells
// so no stale values linger between fills.
//

static const char* const fillPatterns[] = {
  "X-------X-------",
  "----X-------X---",
  "X---X---X---X---",
  "--X---X---X---X-",
  "X-X-X-X-X-X-X-X-",
  "X--XX--XX--XX--X",
  "X---XX--X---XX--",
  "X--XXX--X--XXX--",
};
static const int fillPatternCount = (int)(sizeof(fillPatterns) / sizeof(fillPatterns[0]));

// Snap a filled note to the project scale (Note Lock), scoped to the
// target row - unlike noteLockSnap, which is scoped to the cursor row.
static uint8_t fillSnapNote(int row) {
  if (!noteLockActive()) return lastNote;
  if (noteLockSlicedSampleHere(row)) return lastNote;
  Project* p = &chipnomadState->project;
  uint16_t mask = p->scalePreset == scaleCustom ? p->scaleCustomMask : scalePresetMask(p->scalePreset);
  return scaleQuantizeNote(lastNote, p->scaleRoot, mask, p->pitchTable.length);
}

static void fillEraseNotes(int startRow, int endRow) {
  for (int r = startRow; r <= endRow; r++) {
    phraseRows[r].note = EMPTY_VALUE_8;
    phraseRows[r].instrument = EMPTY_VALUE_8;
    phraseRows[r].volume = EMPTY_VALUE_16;
  }
}

static void fillApplyPattern(const char* pattern, int startRow, int endRow) {
  for (int r = startRow; r <= endRow; r++) {
    if (pattern[r] == 'X') {
      phraseRows[r].note = fillSnapNote(r);
      phraseRows[r].instrument = lastInstrument;
      phraseRows[r].volume = lastVolume;
    }
  }
}

static void fillApplyRandom(int startRow, int endRow) {
  // 3-6 notes are equally likely; 7 and 8 are less probable.
  int roll = utilsRandom() % 10;
  int count = roll < 8 ? 3 + (roll % 4) : 7 + (roll - 8);

  // Partial Fisher-Yates: pick `count` distinct positions out of the
  // phrase's 16 rows, then place notes only where a picked position falls
  // inside the selection.
  int positions[16];
  for (int i = 0; i < 16; i++) positions[i] = i;
  for (int i = 0; i < count; i++) {
    int j = i + utilsRandom() % (16 - i);
    int swap = positions[i];
    positions[i] = positions[j];
    positions[j] = swap;
    int row = positions[i];
    if (row >= startRow && row <= endRow) {
      phraseRows[row].note = fillSnapNote(row);
      phraseRows[row].instrument = lastInstrument;
      phraseRows[row].volume = lastVolume;
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
//
// Selection mutate (note column only): with a selection active, B+UP
// nudges the notes already placed in the selection. Every press picks
// 1-3 of the placed notes and shifts each by a random semitone delta
// within one octave, weighted toward small shifts. Mutations always
// start from a reference snapshot of the selection, never from the
// current (already mutated) values, so repeated presses wander around
// the original material instead of drifting upward. The reference is
// captured on the first press of a hold and re-captured from the
// current sequence when selection mode closes, so the next selection
// session mutates from whatever the phrase holds then. Note Lock snaps
// the results back into the project scale (up for raised notes, down
// for lowered ones); sliced-sample instruments stay chromatic - their
// notes select slices, not pitches. Empty cells and OFF commands are
// never touched, and nothing is erased: the 8th press restores the
// reference notes, then the cycle restarts. Releasing B resets the
// cycle but keeps the reference. A range limiter keeps the randomized
// material near the reference: no mutated note may rise more than an
// octave above the reference's highest note, and no note may sit more
// than 5 semitones below the reference's lowest note.
//

static int mutateRefMin = 0;
static int mutateRefMax = 0;

// Capture the selection's placed notes as the mutation reference and
// record its pitch span for the range limiter.
static void mutateCaptureReference(int startRow, int endRow) {
  mutateRefMin = INT_MAX;
  mutateRefMax = INT_MIN;
  for (int r = startRow; r <= endRow; r++) {
    uint8_t note = phraseRows[r].note;
    mutateOriginalNotes[r] = note;
    if (note != EMPTY_VALUE_8 && note != NOTE_OFF) {
      if (note < mutateRefMin) mutateRefMin = note;
      if (note > mutateRefMax) mutateRefMax = note;
  }
  }
  if (mutateRefMin > mutateRefMax) {
    // No placed notes: an empty reference disables the limiter.
    mutateRefMin = 0;
    mutateRefMax = -1;
  }
  mutateReferenceValid = 1;
}

// Random semitone delta within one octave, weighted toward small
// shifts: 1-3 semitones is the most likely range, 4-6 next, 7-12 (the
// extremes) the least. Never zero, so a mutation always moves.
static int mutateRandomDelta(void) {
  int roll = utilsRandom() % 10;
  int magnitude;
  if (roll < 4) magnitude = 1 + utilsRandom() % 3;      // 1-3 semitones
  else if (roll < 7) magnitude = 4 + utilsRandom() % 3; // 4-6 semitones
  else magnitude = 7 + utilsRandom() % 6;               // 7-12 semitones
  return (utilsRandom() & 1) ? magnitude : -magnitude;
}

// Shift one placed note by delta measured from the reference note for
// that row (not from the current value, which would compound across
// presses and drift upward), clamped into the pitch table (the
// direction flips at a boundary so the mutation still moves the note),
// then snap it back into the project scale when Note Lock applies,
// following the note lock logic: raised notes snap up, lowered notes
// snap down. Sliced-sample instruments are exempt - their notes select
// slices chromatically, so they randomize without scale snapping.
static void mutateNote(int row, int delta) {
  Project* p = &chipnomadState->project;
  int note = phraseRows[row].note;
  int reference = mutateOriginalNotes[row];
  if (reference == EMPTY_VALUE_8 || reference == NOTE_OFF) return;
  int candidate = reference + delta;
  if (candidate < 0 || candidate >= p->pitchTable.length) {
    candidate = reference - delta;
    if (candidate < 0) candidate = 0;
    if (candidate >= p->pitchTable.length) candidate = p->pitchTable.length - 1;
  }
  // Range limiter: mutated notes stay within [refMin - 5, refMax + 12]
  // so the material cannot wander arbitrarily far from the reference.
  if (mutateRefMin <= mutateRefMax) {
    if (candidate > mutateRefMax + 12) candidate = mutateRefMax + 12;
    if (candidate < mutateRefMin - 5) candidate = mutateRefMin - 5;
  }
  if (noteLockActive() && !noteLockSlicedSampleHere(row)) {
    uint16_t mask = p->scalePreset == scaleCustom ? p->scaleCustomMask : scalePresetMask(p->scalePreset);
    candidate = candidate > note
      ? scaleSnapNoteUp((uint8_t)candidate, p->scaleRoot, mask, p->pitchTable.length)
      : scaleQuantizeNote((uint8_t)candidate, p->scaleRoot, mask, p->pitchTable.length);
  }
  phraseRows[row].note = (uint8_t)candidate;
}

// Pick 1-3 of the placed notes in the selection (uniformly, capped to
// how many the selection holds) and mutate each one.
static void mutateApply(int startRow, int endRow) {
  int placed[16];
  int placedCount = 0;
  for (int r = startRow; r <= endRow; r++) {
    uint8_t note = phraseRows[r].note;
    if (note != EMPTY_VALUE_8 && note != NOTE_OFF) placed[placedCount++] = r;
  }
  if (placedCount == 0) return;
  int count = 1 + utilsRandom() % 3;
  if (count > placedCount) count = placedCount;
  for (int i = 0; i < count; i++) {
    int j = i + utilsRandom() % (placedCount - i);
    int swap = placed[i];
    placed[i] = placed[j];
    placed[j] = swap;
    mutateNote(placed[i], mutateRandomDelta());
  }
}

///////////////////////////////////////////////////////////////////////////////
//
// Selection slice spread (note column only): with a selection active,
// B+DOWN turns the placed notes of every sliced Sampler instrument into
// a chromatic run - the instrument's first note (highest in the
// sequencer) keeps its value and every following note of that
// instrument rises one semitone above the previous one, so a stack of
// identical notes becomes consecutive slice triggers. Several sliced
// instruments spread independently from their own first notes,
// instruments without slicing are left untouched, and the result is
// never snapped to the project scale. This easter egg takes priority
// over the random arp below: a selection holding only sliced
// instruments spreads on every press, while a mixed selection spreads
// on the first press of a hold and then hands its remaining notes to
// the random arp. The last note the spread writes becomes the last
// note used in note input.
//

// Resolve the instrument playing this row: the row's own instrument, or
// the one inherited from the rows above it.
static int sliceSpreadInstrumentAt(int row) {
  uint8_t instrument = phraseRows[row].instrument;
  if (instrument == EMPTY_VALUE_8)
    instrument = lookupInstrument(&chipnomadState->project, *pSongRow, *pChainRow, row, *pSongTrack);
  return instrument;
}

// 1 when the resolved instrument is a sliced sample: its notes select
// slices rather than pitches, so they spread chromatically.
static int sliceSpreadIsSliced(int instrument) {
  if (instrument < 0 || instrument >= PROJECT_MAX_INSTRUMENTS) return 0;
  const Instrument* inst = &chipnomadState->project.instruments[instrument];
  if (inst->type != InstrumentType::Sample) return 0;
  return sampleActsAsSliced(&inst->chip.sample);
}

static void sliceSpreadApply(int startRow, int endRow) {
  Project* p = &chipnomadState->project;
  // Per-instrument run state: the first placed note's value and how many
  // notes of that instrument have been seen so far.
  int runBase[PROJECT_MAX_INSTRUMENTS];
  int runIndex[PROJECT_MAX_INSTRUMENTS];
  for (int i = 0; i < PROJECT_MAX_INSTRUMENTS; i++) {
    runBase[i] = -1;
    runIndex[i] = 0;
  }
  int lastWritten = -1;
  for (int r = startRow; r <= endRow; r++) {
    uint8_t note = phraseRows[r].note;
    if (note == EMPTY_VALUE_8 || note == NOTE_OFF) continue;
    int instrument = sliceSpreadInstrumentAt(r);
    if (!sliceSpreadIsSliced(instrument)) continue;
    int index = runIndex[instrument]++;
    if (index == 0) {
      // The first note of the run stays where it is and anchors it.
      runBase[instrument] = note;
      continue;
    }
    int spread = runBase[instrument] + index;
    if (spread >= p->pitchTable.length) spread = p->pitchTable.length - 1;
    phraseRows[r].note = (uint8_t)spread;
    lastWritten = spread;
  }
  // The last note the spread wrote becomes the last note used in note
  // input, so continuing the run manually picks up the next slice.
  if (lastWritten >= 0) lastNote = (uint8_t)lastWritten;
}

///////////////////////////////////////////////////////////////////////////////
//
// Selection random arp (note column only): with a selection active,
// B+DOWN arpeggiates the notes already placed on non-sliced
// instruments with a random chord from the CRD palette; a selection
// holding sliced-instrument notes runs the slice spread first (see
// above). The chord root is a random note of the project scale (any
// chromatic note when no scale applies to the track) inside the register
// of the selection's original notes, and the chord type is random: 3+
// note chords while the selection holds fewer than 4 notes, any chord
// for larger selections. Every press re-spreads the chord tones across
// the placed rows - first in a randomized order, then lowest to
// highest, highest to lowest, then up-and-down - the 5th press restores
// the original notes, and the next press picks a fresh chord. No notes
// are added or removed, and releasing B resets the whole process.
//

static uint8_t arpOriginalNotes[16];
static int arpRows[16];
static int arpRowCount = 0;
static uint8_t arpChordSlot = 0;
static uint8_t arpChordTones[CHORD_MAX_VOICES];
static int arpChordCount = 0;

// Pick a fresh chord: the root is a random note of the project scale
// inside the register of the selection's original notes (any note when
// no scale is applied to the current track), the type is a random CRD
// palette entry - 3+ note chords while the selection holds fewer than 4
// notes so short arpeggios don't repeat - and the tones are quantized
// into the scale the same way playback quantizes CRD chords.
static void arpChooseChord(void) {
  Project* p = &chipnomadState->project;
  int scaleActive = p->scaleApply && (p->scaleTracksMask & (1u << *pSongTrack));
  uint16_t mask = scaleActive ?
    (p->scalePreset == scaleCustom ? p->scaleCustomMask : scalePresetMask(p->scalePreset)) : 0x0fff;
  uint8_t scaleRoot = scaleActive ? p->scaleRoot : 0;

  int minNote = -1, maxNote = -1;
  for (int i = 0; i < arpRowCount; i++) {
    int note = arpOriginalNotes[arpRows[i]];
    if (minNote < 0 || note < minNote) minNote = note;
    if (maxNote < 0 || note > maxNote) maxNote = note;
  }

  // Random scale note inside the original register.
  int count = 0;
  for (int n = minNote; n <= maxNote; n++) {
    int degree = (n - scaleRoot) % 12;
    if (degree < 0) degree += 12;
    if (mask & (1u << degree)) count++;
  }
  int rootNote;
  if (count > 0) {
    int pick = utilsRandom() % count;
    rootNote = minNote;
    for (;;) {
      int degree = (rootNote - scaleRoot) % 12;
      if (degree < 0) degree += 12;
      if (mask & (1u << degree)) {
        if (pick == 0) break;
        pick--;
      }
      rootNote++;
    }
  } else {
    // No scale note inside the register: settle on the closest one below.
    rootNote = scaleQuantizeNote((uint8_t)minNote, scaleRoot, mask, p->pitchTable.length);
  }

  if (arpRowCount <= 2) {
    arpChordSlot = (uint8_t)(utilsRandom() % 6); // 3-note chords: Major..Sus4
  } else if (arpRowCount == 3) {
    // 3+ note chords: the whole palette except the 2-note Power chord.
    arpChordSlot = (uint8_t)(utilsRandom() % 15);
    if (arpChordSlot >= 6) arpChordSlot++;
  } else {
    arpChordSlot = (uint8_t)(utilsRandom() % 16);
  }
  arpChordCount = chordBuild((uint8_t)rootNote, arpChordSlot, 0, p->pitchTable.length, arpChordTones);
  if (scaleActive) {
    for (int i = 0; i < arpChordCount; i++) {
      arpChordTones[i] = scaleQuantizeNote(arpChordTones[i], p->scaleRoot, mask, p->pitchTable.length);
    }
  }
}

// Spread the chord tones across the placed rows: mode 0 randomizes the
// order, 1 runs lowest to highest, 2 highest to lowest and 3 moves
// up-and-down. Tones repeat cyclically when there are more notes to
// fill than the chord has.
static void arpSpread(int mode) {
  uint8_t order[CHORD_MAX_VOICES];
  for (int i = 0; i < arpChordCount; i++) order[i] = arpChordTones[i];
  if (mode == 0) {
    for (int i = arpChordCount - 1; i > 0; i--) {
      int j = utilsRandom() % (i + 1);
      uint8_t swap = order[i];
      order[i] = order[j];
      order[j] = swap;
    }
  } else if (mode == 2) {
    for (int i = 0; i < arpChordCount / 2; i++) {
      uint8_t swap = order[i];
      order[i] = order[arpChordCount - 1 - i];
      order[arpChordCount - 1 - i] = swap;
    }
  }
  for (int i = 0; i < arpRowCount; i++) {
    int tone;
    if (mode == 3 && arpChordCount > 1) {
      // Up-and-down without repeating the turning note: 0..K-1 then
      // K-2..1, then repeat.
      int period = (arpChordCount - 1) * 2;
      int phase = i % period;
      tone = order[phase < arpChordCount ? phase : period - phase];
    } else {
      tone = order[i % arpChordCount];
    }
    phraseRows[arpRows[i]].note = (uint8_t)tone;
  }
}

// One B+DOWN press on a selection without sliced instruments: advance
// the arp cycle - new chord with a randomized spread, up, down,
// up+down, restore, then a fresh chord.
static void randomArpPress(int startRow, int endRow) {
  static const char* const arpModeNames[] = {
    "RANDOM ARP", "RANDOM ARP UP", "RANDOM ARP DOWN", "RANDOM ARP UP+DOWN"
  };
  if (arpCycleIndex == 0) {
    // New cycle: capture the selection's placed notes on non-sliced
    // instruments and pick a chord.
    arpRowCount = 0;
    for (int r = startRow; r <= endRow; r++) {
      uint8_t note = phraseRows[r].note;
      if (note == EMPTY_VALUE_8 || note == NOTE_OFF) continue;
      if (sliceSpreadIsSliced(sliceSpreadInstrumentAt(r))) continue;
      arpRows[arpRowCount] = r;
      arpOriginalNotes[r] = note;
      arpRowCount++;
    }
    if (arpRowCount == 0) return;
    arpChooseChord();
    arpSpread(0);
  } else if (arpCycleIndex < 4) {
    arpSpread(arpCycleIndex);
  } else {
    // 5th press: back to the original notes; the next press picks a
    // fresh chord.
    for (int i = 0; i < arpRowCount; i++) {
      phraseRows[arpRows[i]].note = arpOriginalNotes[arpRows[i]];
    }
    screenMessage(MESSAGE_TIME, "RESTORED");
    arpCycleIndex = 0;
    return;
  }
  screenMessage(MESSAGE_TIME, "%s (%s)", arpModeNames[arpCycleIndex], chordName(arpChordSlot));
  arpCycleIndex++;
}

// Velocity randomize: cycle through three randomizing patterns and reset
// on the 4th press. Only runs when the selection covers the volume column
// exclusively (single column, col 2) - with any other selection the
// mutate feature handles B+UP instead.
static const char* velocityApplyPattern(int startRow, int endRow, int pattern) {
  // pattern 0 = Minimal (up to +-20), 1 = Medium (up to +-50),
  // 2 = Random (completely random values)
  for (int r = startRow; r <= endRow; r++) {
    uint16_t volume = phraseRows[r].volume;
    if (volume == EMPTY_VALUE_16) continue;
    uint16_t next;
    if (pattern == 2) {
      next = (uint16_t)(utilsRandom() % (PHRASE_VOLUME_MAX + 1));
    } else {
      const int range = pattern == 0 ? 20 : 50;
      // Delta in [-range, +range]; clamp to the 0..127 volume range.
      int delta = (int)(utilsRandom() % (2 * range + 1)) - range;
      int value = (int)volume + delta;
      if (value < 0) value = 0;
      if (value > PHRASE_VOLUME_MAX) value = PHRASE_VOLUME_MAX;
      next = (uint16_t)value;
    }
    phraseRows[r].volume = next;
  }
  static const char* labels[] = {"VELOCITY +-20", "VELOCITY +-50", "VELOCITY RANDOM"};
  return labels[pattern];
}

// Returns 1 when the combo was consumed by the fill/mutate/spread/arp
// features. Key-downs are only consumed while a selection is active and
// includes the note column (or a value-only FX column for B+RIGHT).
// Outside select mode B+LEFT/RIGHT/UP/DOWN
// keep navigating tracks and phrases. Key-ups reset the cycles whenever
// B is no longer held, in any mode.
static int fillInput(int isKeyDown, int keys) {
  if (isKeyDown && screen.selectMode == 1 && (keys & keyOpt) &&
      !editHistoryCapture(EditObject::phrase, phraseIdx)) return 1;
  if (isKeyDown) {
    if (screen.selectMode != 1) return 0;
    if (keys != (keyOpt | keyLeft) && keys != (keyOpt | keyRight) &&
      keys != (keyOpt | keyUp) && keys != (keyOpt | keyDown)) return 0;
    int startCol, startRow, endCol, endRow;
    getSelectionBounds(&screen, &startCol, &startRow, &endCol, &endRow);
    if (keys == (keyOpt | keyRight) && startCol == endCol &&
        (startCol == 4 || startCol == 6 || startCol == 8)) {
      screenClearOptPressed();
      int fxIdx = (startCol - 3) / 2;
      for (int r = startRow; r <= endRow; r++) {
        randomizeFXValue(&phraseRows[r].fx[fxIdx],
          lookupInstrument(&chipnomadState->project, *pSongRow, *pChainRow, r, *pSongTrack));
      }
      screenMessage(MESSAGE_TIME, "FX RANDOM FILL");
      projectModified = 1;
      fullRedraw();
      return 1;
    }
    // Velocity randomize: B+UP on a velocity-only selection (single
    // column, col 2) cycles the randomizing patterns instead of mutate.
    if (keys == (keyOpt | keyUp) && startCol == endCol && startCol == 2) {
      // The fill supersedes a pending copy-on-Opt-release.
      screenClearOptPressed();
      if (velocityCycleIndex == 0) {
        // First press of a hold: capture the selection's volumes so the
        // 4th press can restore them.
        for (int r = startRow; r <= endRow; r++) {
          velocityOriginalVolumes[r] = phraseRows[r].volume;
        }
      }
      if (velocityCycleIndex < 3) {
        // Presses 1-3 apply the Minimal, Medium and Random patterns.
        const char* label = velocityApplyPattern(startRow, endRow,
                                                 velocityCycleIndex);
        screenMessage(MESSAGE_TIME, "%s", label);
        velocityCycleIndex++;
      } else {
        // 4th press: restore the volumes captured on the first press.
        for (int r = startRow; r <= endRow; r++) {
          phraseRows[r].volume = velocityOriginalVolumes[r];
        }
        screenMessage(MESSAGE_TIME, "RESTORED");
        velocityCycleIndex = 0;
      }
      projectModified = 1;
      fullRedraw();
      return 1;
    }
    if (startCol != 0) return 0; // Features are scoped to the note column
    // The fill supersedes a pending copy-on-Opt-release.
    screenClearOptPressed();

    if (keys == (keyOpt | keyLeft)) {
      if (fillCycleIndex < fillPatternCount) {
        fillEraseNotes(startRow, endRow);
        fillApplyPattern(fillPatterns[fillCycleIndex], startRow, endRow);
        screenMessage(MESSAGE_TIME, "PATTERN FILL");
        fillCycleIndex++;
      } else {
        // After the last pattern: erase only, then start over.
        fillEraseNotes(startRow, endRow);
        fillCycleIndex = 0;
        screenMessage(MESSAGE_TIME, "PATTERN CLEARED");
      }
    } else if (keys == (keyOpt | keyRight)) {
      // Random fills cycle indefinitely while B is held.
      fillEraseNotes(startRow, endRow);
      fillApplyRandom(startRow, endRow);
      screenMessage(MESSAGE_TIME, "RANDOM FILL");
    } else if (keys == (keyOpt | keyUp)) {
      // Mutate: the first press of a hold captures the selection's
      // notes as the mutation reference (kept until selection mode
      // closes, so later holds mutate around the same material), then
      // applies the first mutation.
      if (mutateCycleIndex == 0) {
        if (!mutateReferenceValid) {
          mutateCaptureReference(startRow, endRow);
        }
        mutateApply(startRow, endRow);
        screenMessage(MESSAGE_TIME, "MUTATE");
        mutateCycleIndex = 1;
      } else if (mutateCycleIndex < 7) {
        mutateApply(startRow, endRow);
        screenMessage(MESSAGE_TIME, "MUTATE");
        mutateCycleIndex++;
      } else {
        // 8th press: back to the reference notes, cycle restarts.
        for (int r = startRow; r <= endRow; r++) phraseRows[r].note = mutateOriginalNotes[r];
        screenMessage(MESSAGE_TIME, "RESTORED");
        mutateCycleIndex = 0;
      }
    } else if (keys == (keyOpt | keyDown)) {
      // B+DOWN is conditional: notes on sliced Sampler instruments get
      // the slice spread easter egg, the remaining notes get the random
      // arp. A selection holding only sliced instruments spreads on
      // every press; a mixed selection spreads on the first press of a
      // hold and hands the other notes to the arp from the second press
      // on. Chord arithmetic assumes 12-TET, same as playback's CRD
      // handling.
      int slicedCount = 0, plainCount = 0;
      for (int r = startRow; r <= endRow; r++) {
        uint8_t note = phraseRows[r].note;
        if (note == EMPTY_VALUE_8 || note == NOTE_OFF) continue;
        if (sliceSpreadIsSliced(sliceSpreadInstrumentAt(r))) slicedCount++;
        else plainCount++;
      }
      if (slicedCount > 0 && plainCount == 0) {
        // Only sliced instruments: every press re-spreads the slices.
        sliceSpreadApply(startRow, endRow);
        screenMessage(MESSAGE_TIME, "SLICE SPREAD");
      } else if (slicedCount > 0) {
        // Mixed: the first press spreads the slices, then the arp
        // takes over the remaining notes.
        if (arpSlicePhase == 0) {
          sliceSpreadApply(startRow, endRow);
          screenMessage(MESSAGE_TIME, "SLICE SPREAD");
          if (chipnomadState->project.pitchTable.octaveSize == 12) arpSlicePhase = 1;
        } else {
          randomArpPress(startRow, endRow);
        }
      } else if (plainCount > 0 && chipnomadState->project.pitchTable.octaveSize == 12) {
        randomArpPress(startRow, endRow);
      }
    }
    projectModified = 1;
    fullRedraw();
    return 1;
  }

  // Key-up: once B is no longer held, reset the cycles so the next hold
  // starts from the beginning again.
  if (!(keys & keyOpt)) {
    fillCycleIndex = 0;
    mutateCycleIndex = 0;
    arpCycleIndex = 0;
    arpSlicePhase = 0;
    velocityCycleIndex = 0;
  }
  return 0;
}

///////////////////////////////////////////////////////////////////////////////
//
// Input handling
//

// Preview a row's note through the audio engine, same as any note edit does.
static void triggerRowPreview(int row) {
  if (chipnomadGetPlaybackStatus(chipnomadState)->isPlaying &&
      chipnomadGetPlaybackStatus(chipnomadState)->tracks[*pSongTrack].mode != PlaybackMode::phraseRow) {
    return;
  }
  PhraseRow* previewSource = &phraseRows[row];
  if (previewSource->note != EMPTY_VALUE_8 && previewSource->note != NOTE_OFF && previewSource->instrument == EMPTY_VALUE_8) {
    PhraseRow previewRow = *previewSource;
    previewRow.instrument = lookupInstrument(&chipnomadState->project, *pSongRow, *pChainRow, row, *pSongTrack);
    chipnomadQueuePlaybackStartPhraseRow(chipnomadState, *pSongTrack, &previewRow);
  } else {
    chipnomadQueuePlaybackStartPhraseRow(chipnomadState, *pSongTrack, previewSource);
  }
}

static void refreshCanonicalPhrase() {
  canonicalBarExclusive = false;
  canonicalOwnedPhrase = -1;
  canonicalEditPending = false;
  currentPatternIdx = chipnomadState->project.song[*pSongRow][*pSongTrack];
  int length = grooveboxTrackLength(&chipnomadState->project, *pSongRow, *pSongTrack);
  *pChainRow = std::clamp(*pChainRow, 0, std::max(0, length - 1));
  phraseIdx = grooveboxPhraseAt(&chipnomadState->project, *pSongRow, *pSongTrack, *pChainRow);
  hasPhrase = phraseIdx >= 0;
  phraseRows = hasPhrase ? chipnomadState->project.phrases[phraseIdx].rows : scratchPhraseRows;
}

static bool canonicalCanExtend() {
  Project* p = &chipnomadState->project;
  int chain = p->song[*pSongRow][*pSongTrack];
  if (chain >= PROJECT_MAX_CHAINS) return true;
  int length = grooveboxTrackLength(p, *pSongRow, *pSongTrack);
  for (int b = length; b < 16; ++b) {
    if (p->chains[chain].rows[b].phrase != EMPTY_VALUE_16) {
      screenMessage(MESSAGE_TIME_ERROR, "Retained bars after gap: use Classic");
      return false;
    }
  }
  return true;
}

static bool canonicalWritable(bool phraseEdit = true) {
  if (!canonicalSimplifiedActive || chipnomadState->project.viewMode != ViewMode::classic) return true;
  if (!hasPhrase) {
    if (!canonicalCanExtend()) return false;
    if (!grooveboxAction(GrooveboxAction::resetLength, *pSongRow, *pSongTrack)) return false;
    refreshCanonicalPhrase();
  }
  if (hasPhrase && phraseEdit && !canonicalBarExclusive) {
    int exclusive = chainEnsureBarExclusive(&chipnomadState->project, currentPatternIdx, *pChainRow, *pSongTrack);
    if (exclusive == EMPTY_VALUE_16) {
      screenMessage(MESSAGE_TIME_ERROR, "No free phrase: edit cancelled");
      return false;
    }
    if (exclusive != phraseIdx) canonicalOwnedPhrase = exclusive;
    phraseIdx = exclusive;
    phraseRows = chipnomadState->project.phrases[phraseIdx].rows;
    canonicalBarExclusive = true;
  }
  if (hasPhrase && phraseEdit) canonicalEditPending = true;
  return hasPhrase;
}

static void canonicalFinishEdit() {
  if (!canonicalSimplifiedActive || !canonicalEditPending || isFxEdit) return;
  canonicalEditPending = false;
  int reconciled = chainReconcileEditedBar(&chipnomadState->project,
    currentPatternIdx, *pChainRow, canonicalOwnedPhrase);
  if (reconciled == EMPTY_VALUE_16) {
    screenMessage(MESSAGE_TIME_ERROR, "Invalid edited bar: reuse cancelled");
    canonicalOwnedPhrase = -1;
    return;
  }
  if (reconciled != phraseIdx) {
    phraseIdx = reconciled;
    phraseRows = chipnomadState->project.phrases[phraseIdx].rows;
    canonicalOwnedPhrase = -1;
    canonicalBarExclusive = false;
    projectModified = 1;
    chipnomadQueueProjectRefresh(chipnomadState);
  }
}

static int editCell(int col, int row, CellEditAction action) {
  int handled = 0;
  uint16_t maxVolume = PHRASE_VOLUME_MAX;

  if (col == 0) {
    // Note
    if (action == CellEditAction::clear && phraseRows[row].note == EMPTY_VALUE_8) {
      // Insert OFF
      phraseRows[row].note = NOTE_OFF;
      phraseRows[row].instrument = EMPTY_VALUE_8;
      phraseRows[row].volume = EMPTY_VALUE_16;
      handled = 1;
    } else if (action == CellEditAction::clear) {
      // Clear note
      handled = edit8withLimit(action, &phraseRows[row].note, &lastNote, chipnomadState->project.pitchTable.octaveSize, chipnomadState->project.pitchTable.length - 1);
      if (handled) phraseRows[row].note = noteLockSnap(phraseRows[row].note, 0);
      edit8withLimit(action, &phraseRows[row].instrument, &lastInstrument, 16, PROJECT_MAX_INSTRUMENTS - 1);
      edit16withLimit(action, &phraseRows[row].volume, &lastVolume, 16, maxVolume);
    } else if (action == CellEditAction::tap && phraseRows[row].note == EMPTY_VALUE_8) {
      phraseRows[row].note = noteLockSnap(lastNote, 0);
      phraseRows[row].instrument = lastInstrument;
      phraseRows[row].volume = lastVolume;
      handled = 1;
    } else if (phraseRows[row].note != NOTE_OFF) {
      handled = edit8withLimit(action, &phraseRows[row].note, &lastNote, chipnomadState->project.pitchTable.octaveSize, chipnomadState->project.pitchTable.length - 1);
      if (handled) {
        phraseRows[row].note = noteLockSnap(phraseRows[row].note, noteLockSnapUp(action));
        if (phraseRows[row].instrument != EMPTY_VALUE_8) lastInstrument = phraseRows[row].instrument;
        if (phraseRows[row].volume != EMPTY_VALUE_16) lastVolume = phraseRows[row].volume;
      }
    }
    if (handled && currentScreen == &screenPhrase) {
      drawField(1, row, CellState::normal);
      drawField(2, row, CellState::normal);
    }
  } else if (col == 1) {
    // Instrument
    if (action == CellEditAction::doubleTap) {
      uint8_t nextInstrument = findEmptyInstrument(&chipnomadState->project, 0);
      if (nextInstrument != EMPTY_VALUE_8) {
        phraseRows[row].instrument = nextInstrument;
        handled = 1;
      }
    } else {
      handled = edit8withLimit(action, &phraseRows[row].instrument, &lastInstrument, 16, PROJECT_MAX_INSTRUMENTS - 1);
    }
    uint8_t instrument = phraseRows[row].instrument;
    if (handled && instrument != EMPTY_VALUE_8) {
      screenMessage(0, "%s: %s", byteToHex(instrument), instrumentName(&chipnomadState->project, instrument));
    }
  } else if (col == 2) {
    // Volume
    handled = edit16withLimit(action, &phraseRows[row].volume, &lastVolume, 16, maxVolume);
  } else if (col == 3 || col == 5 || col == 7) {
    // FX
    int fxIdx = (col - 3) / 2;
    // Get instrument number from current phrase row or traverse back
    uint8_t instrumentNum = lookupInstrument(&chipnomadState->project, *pSongRow, *pChainRow, row, *pSongTrack);
    int result = editFX(action, &phraseRows[row].fx[fxIdx], &lastFX, 0, instrumentNum);
    if (result == 2) {
      drawField(col + 1, row, CellState::normal);
      handled = 1;
    } else if (result == 1) {
      isFxEdit = 1;
      handled = 0;
    }
  } else if (col == 4 || col == 6 || col == 8) {
    // FX value
    int fxIdx = (col - 4) / 2;
    if (phraseRows[row].fx[fxIdx].command != FX_ID_EMPTY) {
      uint8_t instrumentNum = lookupInstrument(&chipnomadState->project, *pSongRow, *pChainRow, row, *pSongTrack);
      handled = editFXValue(action, &phraseRows[row].fx[fxIdx], &lastFX, 0, instrumentNum);
    }
  }

  if (handled) triggerRowPreview(screen.cursorRow);

  return handled;
}

static int onEdit(int col, int row, CellEditAction action) {
  EditHistoryScope history("Phrase edit");
  if (action != CellEditAction::copy && action != CellEditAction::switchSelection &&
      (!editHistoryCapture(EditObject::phrase, phraseIdx) ||
       !editHistoryCapture(EditObject::playhead))) return 1;
  int handled = 0;
  if (canonicalSimplifiedActive && chipnomadState->project.viewMode == ViewMode::classic &&
      patternHeaderField) {
    Project* p = &chipnomadState->project;
    if (patternHeaderField == 1) {
      GrooveboxAction operation;
      if (action == CellEditAction::clear) operation = GrooveboxAction::resetLength;
      else if (action == CellEditAction::increaseBig) operation = GrooveboxAction::doubleLength;
      else if (action == CellEditAction::decreaseBig) operation = GrooveboxAction::halveLength;
      else if (action == CellEditAction::increase) operation = GrooveboxAction::emptyBar;
      else if (action == CellEditAction::decrease) {
        if (grooveboxTrackLength(p, *pSongRow, *pSongTrack) <= 1) {
          screenMessage(MESSAGE_TIME_ERROR, "Pattern at min length");
          return 1;
        }
        operation = GrooveboxAction::shorten;
      } else return 0;
      int length = grooveboxTrackLength(p, *pSongRow, *pSongTrack);
      if ((operation == GrooveboxAction::emptyBar || operation == GrooveboxAction::doubleLength ||
          (operation == GrooveboxAction::resetLength && appSettings.defaultPatternLength > length)) &&
          !canonicalCanExtend()) return 1;
      handled = grooveboxAction(operation, *pSongRow, *pSongTrack);
    } else if (patternHeaderField == 2) {
      if (action == CellEditAction::clear) p->playheadMode = PlayheadMode::followPattern;
      else if (action == CellEditAction::tap || action == CellEditAction::increase || action == CellEditAction::decrease)
        p->playheadMode = p->playheadMode == PlayheadMode::loopActiveBar ?
          PlayheadMode::followPattern : PlayheadMode::loopActiveBar;
      else return 0;
      handled = 1;
    } else if (patternHeaderField == 3) {
      if (!canonicalWritable(false)) return 1;
      if (!editHistoryCapture(EditObject::chain, currentPatternIdx)) return 1;
      handled = edit8noLimit(action, &p->chains[currentPatternIdx].rows[*pChainRow].transpose,
        &lastBarTranspose, p->pitchTable.octaveSize);
    }
    if (handled) {
      refreshCanonicalPhrase();
      projectModified = 1;
      chipnomadQueueProjectRefresh(chipnomadState);
      fullRedraw();
    }
    return 1;
  }

  if (canonicalSimplifiedActive && action == CellEditAction::copy && !hasPhrase) {
    screenMessage(MESSAGE_TIME_ERROR, "No bar to copy");
    return 1;
  }
  if (canonicalSimplifiedActive && action == CellEditAction::paste && !canPastePhrase(col)) {
    screenMessage(MESSAGE_TIME_ERROR, "No compatible Phrase clipboard");
    return 1;
  }
  if (canonicalSimplifiedActive && action != CellEditAction::copy &&
      action != CellEditAction::switchSelection && !canonicalWritable()) return 1;

  // ── Pattern header field editing (simplified view only) ──────────────────
  // Length ops fire ONLY when the cursor is on the Length box
  // (patternHeaderField == 1) — never from the phrase grid.
  if (patternHeaderField != 0 &&
      chipnomadState->project.viewMode == ViewMode::simplified &&
      currentPatternIdx >= 0 && currentPatternIdx < PROJECT_MAX_PATTERNS) {
    Project* p = &chipnomadState->project;
    Pattern* pat = &p->patterns[currentPatternIdx];
    int len = pat->length;
    if (len < 1) len = 1;
    if (len > PROJECT_MAX_PATTERN_LENGTH) len = PROJECT_MAX_PATTERN_LENGTH;

    if (patternHeaderField == 1) {
      // Length: 1..PROJECT_MAX_PATTERN_LENGTH. Length ops live here and
      // nowhere else: tap = +1 bar (allocating a phrase via
      // patternAddEmptyBar), EDIT+Down-style decrease via edit8noLast shrinks
      // (patternRemoveLastBar), clear resets to the app default length.
      // ×2/÷2 shortcuts: increaseBig/decreaseBig.
      if (action == CellEditAction::clear) {
        uint8_t target = appSettings.defaultPatternLength ? appSettings.defaultPatternLength : 1;
        // Step towards the target length bar by bar so phrases are
        // allocated/removed consistently.
        while (pat->length > target) {
          if (!patternRemoveLastBar(p, currentPatternIdx)) break;
        }
        while (pat->length < target) {
          if (!patternAddEmptyBar(p, currentPatternIdx, *pSongTrack)) {
            screenMessage(MESSAGE_TIME_ERROR, "No free phrase");
            break;
          }
        }
        handled = 1;
      } else if (action == CellEditAction::increaseBig) {
        // ×2: duplicate the existing bars (decision #4).
        handled = patternMultiplyLengthByTwo(p, currentPatternIdx, *pSongTrack);
        if (!handled) screenMessage(MESSAGE_TIME_ERROR, "Can't double");
      } else if (action == CellEditAction::decreaseBig) {
        handled = patternHalveLengthByTwo(p, currentPatternIdx);
        if (!handled) screenMessage(MESSAGE_TIME_ERROR, "Can't halve");
      } else if (action == CellEditAction::increase) {
        handled = patternAddEmptyBar(p, currentPatternIdx, *pSongTrack);
        if (!handled) screenMessage(MESSAGE_TIME_ERROR, "Pattern full or no free phrase");
      } else if (action == CellEditAction::decrease) {
        handled = patternRemoveLastBar(p, currentPatternIdx);
        if (!handled) screenMessage(MESSAGE_TIME_ERROR, "Pattern at min length");
      }

      if (handled) {
        // Clamp the viewed bar to the new length; keep the same position when
        // possible (adding bars must not move the viewed bar).
        len = pat->length;
        if (len < 1) len = 1;
        if (*pChainRow >= len) *pChainRow = len - 1;
        if (*pChainRow < 0) *pChainRow = 0;
        projectModified = 1;
        chipnomadQueueProjectRefresh(chipnomadState);
        // Refresh the phrase pointer for the current bar WITHOUT resetting
        // the header cursor — the pointer must stay on the Length box while
        // the user keeps editing (setup() clears patternHeaderField).
        phraseIdx = pat->bars[*pChainRow].phrase;
        if (phraseIdx != EMPTY_VALUE_16 && phraseIdx < PROJECT_MAX_PHRASES) {
          phraseRows = p->phrases[phraseIdx].rows;
          hasPhrase = 1;
        } else {
          phraseRows = scratchPhraseRows;
          hasPhrase = 0;
        }
        fullRedraw();
      }
      return handled;
    } else if (patternHeaderField == 2) {
      // Loop: BAR (loopActiveBar) / PAT (followPattern). Tap/increase flips;
      // clear restores the app-neutral default (followPattern). Sandbox-gated:
      // the engine ignores this in classic view.
      if (action == CellEditAction::tap || action == CellEditAction::doubleTap ||
          action == CellEditAction::increase || action == CellEditAction::decrease) {
        p->playheadMode = (p->playheadMode == PlayheadMode::loopActiveBar)
          ? PlayheadMode::followPattern : PlayheadMode::loopActiveBar;
        handled = 1;
      } else if (action == CellEditAction::clear) {
        p->playheadMode = PlayheadMode::followPattern;
        handled = 1;
      }
      if (handled) {
        projectModified = 1;
        chipnomadQueueProjectRefresh(chipnomadState);
        fullRedraw();
        screenMessage(MESSAGE_TIME, "Loop %s",
          p->playheadMode == PlayheadMode::loopActiveBar ? "BAR" : "PAT");
      }
      return handled;
    }
  }

  // ── Pattern header field editing (simplified view only) ──────────────────
  // Length ops fire ONLY when the cursor is on the Length box
  // (patternHeaderField == 1) — never from the phrase grid.
  if (patternHeaderField != 0 &&
      chipnomadState->project.viewMode == ViewMode::simplified &&
      currentPatternIdx >= 0 && currentPatternIdx < PROJECT_MAX_PATTERNS) {
    Project* p = &chipnomadState->project;
    Pattern* pat = &p->patterns[currentPatternIdx];
    int len = pat->length;
    if (len < 1) len = 1;
    if (len > PROJECT_MAX_PATTERN_LENGTH) len = PROJECT_MAX_PATTERN_LENGTH;

    if (patternHeaderField == 1) {
      // Length: 1..PROJECT_MAX_PATTERN_LENGTH. Length ops live here and
      // nowhere else: tap = +1 bar (allocating a phrase via
      // patternAddEmptyBar), EDIT+Down-style decrease via edit8noLast shrinks
      // (patternRemoveLastBar), clear resets to the app default length.
      // ×2/÷2 shortcuts: increaseBig/decreaseBig.
      if (action == CellEditAction::clear) {
        uint8_t target = appSettings.defaultPatternLength ? appSettings.defaultPatternLength : 1;
        // Step towards the target length bar by bar so phrases are
        // allocated/removed consistently.
        while (pat->length > target) {
          if (!patternRemoveLastBar(p, currentPatternIdx)) break;
        }
        while (pat->length < target) {
          if (!patternAddEmptyBar(p, currentPatternIdx, *pSongTrack)) {
            screenMessage(MESSAGE_TIME_ERROR, "No free phrase");
            break;
          }
        }
        handled = 1;
      } else if (action == CellEditAction::increaseBig) {
        // ×2: duplicate the existing bars (decision #4).
        handled = patternMultiplyLengthByTwo(p, currentPatternIdx, *pSongTrack);
        if (!handled) screenMessage(MESSAGE_TIME_ERROR, "Can't double");
      } else if (action == CellEditAction::decreaseBig) {
        handled = patternHalveLengthByTwo(p, currentPatternIdx);
        if (!handled) screenMessage(MESSAGE_TIME_ERROR, "Can't halve");
      } else if (action == CellEditAction::increase) {
        handled = patternAddEmptyBar(p, currentPatternIdx, *pSongTrack);
        if (!handled) screenMessage(MESSAGE_TIME_ERROR, "Pattern full or no free phrase");
      } else if (action == CellEditAction::decrease) {
        handled = patternRemoveLastBar(p, currentPatternIdx);
        if (!handled) screenMessage(MESSAGE_TIME_ERROR, "Pattern at min length");
      }

      if (handled) {
        // Clamp the viewed bar to the new length; keep the same position when
        // possible (adding bars must not move the viewed bar).
        len = pat->length;
        if (len < 1) len = 1;
        if (*pChainRow >= len) *pChainRow = len - 1;
        if (*pChainRow < 0) *pChainRow = 0;
        projectModified = 1;
        chipnomadQueueProjectRefresh(chipnomadState);
        // Refresh the phrase pointer for the current bar WITHOUT resetting
        // the header cursor — the pointer must stay on the Length box while
        // the user keeps editing (setup() clears patternHeaderField).
        phraseIdx = pat->bars[*pChainRow].phrase;
        if (phraseIdx != EMPTY_VALUE_16 && phraseIdx < PROJECT_MAX_PHRASES) {
          phraseRows = p->phrases[phraseIdx].rows;
          hasPhrase = 1;
        } else {
          phraseRows = scratchPhraseRows;
          hasPhrase = 0;
        }
        fullRedraw();
      }
      return handled;
    } else if (patternHeaderField == 2) {
      // Loop: BAR (loopActiveBar) / PAT (followPattern). Tap/increase flips;
      // clear restores the app-neutral default (followPattern). Sandbox-gated:
      // the engine ignores this in classic view.
      if (action == CellEditAction::tap || action == CellEditAction::doubleTap ||
          action == CellEditAction::increase || action == CellEditAction::decrease) {
        p->playheadMode = (p->playheadMode == PlayheadMode::loopActiveBar)
          ? PlayheadMode::followPattern : PlayheadMode::loopActiveBar;
        handled = 1;
      } else if (action == CellEditAction::clear) {
        p->playheadMode = PlayheadMode::followPattern;
        handled = 1;
      }
      if (handled) {
        projectModified = 1;
        chipnomadQueueProjectRefresh(chipnomadState);
        fullRedraw();
        screenMessage(MESSAGE_TIME, "Loop %s",
          p->playheadMode == PlayheadMode::loopActiveBar ? "BAR" : "PAT");
      }
      return handled;
    }
  }

  int startCol, startRow, endCol, endRow;
  getSelectionBounds(&screen, &startCol, &startRow, &endCol, &endRow);

  if (action == CellEditAction::switchSelection) {
    return switchPhraseSelectionMode(&screen);
  } else if (action == CellEditAction::multiIncrease || action == CellEditAction::multiDecrease) {
    if (!isSingleColumnSelection(&screen)) return 0;
    handled = applyMultiEdit(startCol, startRow, endCol, endRow, action, editCell);
  } else if (action == CellEditAction::multiIncreaseBig || action == CellEditAction::multiDecreaseBig) {
    // Check if full width selection (all columns)
    if (startCol == 0 && endCol == 8) {
      // Rotation mode
      int direction = (action == CellEditAction::multiIncreaseBig) ? -1 : 1;
      applyPhraseRotation(phraseIdx, startRow, endRow, direction);
      fullRedraw();
      handled = 1;
    } else if (isSingleColumnSelection(&screen)) {
      // Single column: big increase/decrease or FX selection
      if (startCol == 3 || startCol == 5 || startCol == 7) {
        // FX type column: show FX selection
        int fxIdx = (startCol - 3) / 2;
        // Get instrument index from current phrase row or traverse back
        uint8_t instrumentNum = lookupInstrument(&chipnomadState->project, *pSongRow, *pChainRow, screen.cursorRow, *pSongTrack);
        fxEditFullDraw(phraseRows[screen.cursorRow].fx[fxIdx].command, instrumentNum, 0);
        isFxEdit = 1;
      } else {
        // Regular big increase/decrease for note, volume, instrument, FX value
        handled = applyMultiEdit(startCol, startRow, endCol, endRow, action, editCell);
      }
    }
  } else if (action == CellEditAction::copy) {
    copyPhrase(phraseIdx, startCol, startRow, endCol, endRow, 0);
    handled = 1;
  } else if (action == CellEditAction::cut) {
    copyPhrase(phraseIdx, startCol, startRow, endCol, endRow, 1);
    handled = 1;
  } else if (action == CellEditAction::paste) {
    const int rowsPasted = pastePhrase(phraseIdx, col, row);
    if (rowsPasted > 0) {
      // Move cursor below pasted data, or to last row if paste extends to end
      int newRow = row + rowsPasted;
      if (newRow > 15) newRow = 15;
      screen.cursorRow = newRow;
    }
    fullRedraw();
    handled = 1;
  } else if (action == CellEditAction::shallowClone) {
    // Handle instrument column cloning
    if (startCol == 1 && endCol == 1) {
      int distinctCount = cloneInstrumentsInPhrase(phraseIdx, startRow, endRow);
      if (distinctCount == 0) {
        screenMessage(MESSAGE_TIME, "No empty instruments");
      }
      screenMessage(MESSAGE_TIME, "Cloned %d instrument%s", distinctCount, distinctCount == 1 ? "" : "s");
      handled = 1;
    }
  } else {
    handled = editCell(col, row, action);
  }

  if (handled) projectModified = 1;
  return handled;
}

static int inputScreenNavigation(int keys, int tapCount) {
  if (keys == (keyRight | keyShift)) {
    // To Instrument/Phrase screen
    int table = -1;
    if (screen.cursorCol > 2) {
      // If we currently on the table command, go to this table
      int fxIdx = (screen.cursorCol - 3) / 2;
      FXId fxType = phraseRows[screen.cursorRow].fx[fxIdx].command;
      uint8_t fxValue = phraseRows[screen.cursorRow].fx[fxIdx][1];
      if ((fxType == fxTBL || fxType == fxTBX) && fxValue != 0xff) {
        table = fxValue;
      }
    }

    if (table >= 0) {
      screenSetup(&screenTable, table | 0x1000);
    } else {
      int instrument = 0;
      for (int row = screen.cursorRow; row >= 0; row--) {
        if (phraseRows[row].instrument != EMPTY_VALUE_8) {
          instrument = phraseRows[row].instrument;
          break;
        }
      }
      screenSetup(&screenInstrument, instrument);
    }
    return 1;
  } else if (keys == (keyLeft | keyShift)) {
    // To Chain screen (classic) or back to Song screen (simplified — there
    // is no Chain screen in the simplified view).
    if (viewModeIsSimplified(&chipnomadState->project) || canonicalSimplifiedActive) {
      screenSetup(&screenSong, 0);
    } else {
      screenSetup(&screenChain, -1);
    }
    return 1;
  } else if (keys == (keyUp | keyShift)) {
    // In simplified view: the first SHIFT+UP from the phrase grid moves the
    // cursor to the pattern header (row 0: Pattern / Length / Loop), from any
    // bar. Pressing SHIFT+UP again from the header goes to the Groove screen
    // (existing behaviour). In classic view: SHIFT+UP always goes to Groove.
    if ((viewModeIsSimplified(&chipnomadState->project) || canonicalSimplifiedActive) && patternHeaderField == 0) {
      patternHeaderField = 1;  // move to the Length field
      fullRedraw();
      screenMessage(MESSAGE_TIME, "SHIFT+UP again for Groove");
      return 1;
    }
    // To Groove screen
    int groove = 0;
    if (screen.cursorCol > 2) {
      // If we currently on the groove command, go to this groove
      int fxIdx = (screen.cursorCol - 3) / 2;
      FXId fxType = phraseRows[screen.cursorRow].fx[fxIdx].command;
      if (fxType == fxGRV || fxType == fxGGR) {
        groove = phraseRows[screen.cursorRow].fx[fxIdx][1] & (PROJECT_MAX_GROOVES - 1);
      }
    }
    screenSetup(&screenGroove, groove);
    return 1;
  } else if (keys == (keyLeft | keyOpt)) {
    // Previous track
    if (*pSongTrack == 0) return 1;
    uint16_t cell = chipnomadState->project.song[*pSongRow][*pSongTrack - 1];
    if (cell != EMPTY_VALUE_16 && !viewModeIsEmpty(&chipnomadState->project, cell)) {
      *pSongTrack -= 1;
      // Walk back to the last non-empty bar/row in this track's cell.
      if (canonicalSimplifiedActive) {
        *pChainRow = std::clamp(*pChainRow, 0,
          std::max(0, grooveboxTrackLength(&chipnomadState->project, *pSongRow, *pSongTrack) - 1));
      } else while (playbackResolvePhraseAt(&chipnomadState->project, *pSongRow, *pSongTrack, *pChainRow) == EMPTY_VALUE_16) {
        *pChainRow -= 1;
        if (*pChainRow == 0) break;
      }
      setup(-1);
      fullRedraw();
    }
    return 1;
  } else if (keys == (keyRight | keyOpt)) {
    // Next track
    if (*pSongTrack == chipnomadState->project.tracksCount - 1) return 1;
    uint16_t cell = chipnomadState->project.song[*pSongRow][*pSongTrack + 1];
    if (cell != EMPTY_VALUE_16 && !viewModeIsEmpty(&chipnomadState->project, cell)) {
      *pSongTrack += 1;
      if (canonicalSimplifiedActive) {
        *pChainRow = std::clamp(*pChainRow, 0,
          std::max(0, grooveboxTrackLength(&chipnomadState->project, *pSongRow, *pSongTrack) - 1));
      } else while (playbackResolvePhraseAt(&chipnomadState->project, *pSongRow, *pSongTrack, *pChainRow) == EMPTY_VALUE_16) {
        *pChainRow -= 1;
        if (*pChainRow == 0) break;
      }
      setup(-1);
      fullRedraw();
    }
    return 1;
  } else if ((keys == (keyUp | keyOpt)) || (keys == keyUp && screen.cursorRow == 0)) {
    // Previous phrase (classic) or previous bar (simplified).
    if (*pChainRow == 0) return 1;
    if (playbackResolvePhraseAt(&chipnomadState->project, *pSongRow, *pSongTrack, *pChainRow - 1) != EMPTY_VALUE_16) {
      *pChainRow -= 1;
      if (keys == keyUp) screen.cursorRow = 15;
      setup(-1);
      chipnomadQueuePlaybackQueuePhrase(chipnomadState, *pSongTrack, *pSongRow, *pChainRow);
      fullRedraw();
    }
    return 1;
  } else if (keys == (keyDown | keyOpt) || (keys == keyDown && screen.cursorRow == 15)) {
    // Next phrase (classic) or next bar (simplified).
    int maxRow = playbackResolveLengthAt(&chipnomadState->project, *pSongRow, *pSongTrack) - 1;
    if (*pChainRow >= maxRow) return 1;
    if (playbackResolvePhraseAt(&chipnomadState->project, *pSongRow, *pSongTrack, *pChainRow + 1) != EMPTY_VALUE_16) {
      *pChainRow += 1;
      if (keys == keyDown) screen.cursorRow = 0;
      setup(-1);
      chipnomadQueuePlaybackQueuePhrase(chipnomadState, *pSongTrack, *pSongRow, *pChainRow);
      fullRedraw();
    }
    return 1;
  }
  return 0;
}

static int onInput(int isKeyDown, int keys, int tapCount) {
  EditHistoryScope history("Phrase edit");
  if (!isFxEdit && screen.selectMode == 0) {
    if (noteZoomTap.input(isKeyDown, keys, tapCount)) {
      auto& entry = trackNoteEntry[*pSongTrack];
      uint8_t instrument = lookupInstrument(&chipnomadState->project, *pSongRow,
        *pChainRow, screen.cursorRow, *pSongTrack);
      entry = {lastNote, instrument != EMPTY_VALUE_8 ? instrument :
        (entry.initialized ? entry.instrument : uint8_t(0)), lastVolume, true};
      compactScreenOpen(*pChainRow * 16 + screen.cursorRow);
      return 1;
    }
  } else noteZoomTap.cancel();
  if ((isFxEdit || canonicalEditPending || (isKeyDown && screen.selectMode == 1 && (keys & keyOpt))) &&
      !editHistoryCapture(EditObject::phrase, phraseIdx)) return 1;
  // ── Pattern header navigation (simplified view only) ──────────────────────
  // When the cursor is on the pattern header (patternHeaderField != 0),
  // LEFT/RIGHT move between the Length / Loop fields and UP/DOWN exit the
  // header back to the phrase grid. SHIFT+UP from the header goes to the
  // Groove screen (handled by inputScreenNavigation above).
  if (isKeyDown && !isFxEdit &&
      (chipnomadState->project.viewMode == ViewMode::simplified || canonicalSimplifiedActive) &&
      patternHeaderField != 0 &&
      currentPatternIdx >= 0 && currentPatternIdx < PROJECT_MAX_PATTERNS) {
    if (keys == keyLeft) {
      // Move left through the header fields: 2 (Loop) → 1 (Length) → 2 (wrap).
      if (canonicalSimplifiedActive) patternHeaderField =
        patternHeaderField == 1 ? 2 : patternHeaderField == 2 ? 3 : 1;
      else {
        patternHeaderField--;
        if (patternHeaderField < 1) patternHeaderField = 2;
      }
      fullRedraw();
      return 1;
    } else if (keys == keyRight) {
      // Move right through the header fields: 1 → 2 → 1 (wrap).
      if (canonicalSimplifiedActive) patternHeaderField =
        patternHeaderField == 1 ? 3 : patternHeaderField == 3 ? 2 : 1;
      else {
        patternHeaderField++;
        if (patternHeaderField > 2) patternHeaderField = 1;
      }
      fullRedraw();
      return 1;
    } else if (keys == keyUp || keys == keyDown) {
      // Exit the header back to the phrase grid. UP keeps the cursor on
      // the current phrase row; DOWN advances one row down (matching what
      // a user expects when scrolling "past" the header). Either way, the
      // header field loses focus.
      patternHeaderField = 0;
      if (keys == keyDown && screen.cursorRow < 15) screen.cursorRow++;
      fullRedraw();
      return 1;
    }
    // Other keys fall through to the EDIT+arrow / fill / navigation
    // handlers below.
  }

  if (isFxEdit) {
    int fxIdx = (screen.cursorCol - 3) / 2;
    int result = fxEditInput(keys, tapCount, &phraseRows[screen.cursorRow].fx[fxIdx], &lastFX);
    if (result) {
      isFxEdit = 0;

      // If in selection mode and on FX type column, fill selection with selected FX
      if (screen.selectMode == 1 && (screen.cursorCol == 3 || screen.cursorCol == 5 || screen.cursorCol == 7)) {
        int startCol, startRow, endCol, endRow;
        getSelectionBounds(&screen, &startCol, &startRow, &endCol, &endRow);

        if (isSingleColumnSelection(&screen)) {
          FXId selectedFX = phraseRows[screen.cursorRow].fx[fxIdx].command;
          for (int r = startRow; r <= endRow; r++) {
            selectInstrumentFX(&phraseRows[r].fx[fxIdx],selectedFX,
              lookupInstrument(&chipnomadState->project,*pSongRow,*pChainRow,r,*pSongTrack));
          }
        }
      }

      fullRedraw();
    }
    if (!isKeyDown && keys == 0) canonicalFinishEdit();
    return 1;
  }

  // Selection fill & mutate: B+LEFT cycles rhythm patterns, B+RIGHT
  // applies randomized fills, B+UP mutates the placed notes, B+DOWN
  // spreads sliced instruments into chromatic runs and arpeggiates the
  // remaining notes with a random chord (note column only, selection
  // mode only - outside select mode these combos navigate tracks and
  // phrases). Key-ups reset the cycles whenever B is released.
  if (isKeyDown && screen.selectMode == 1 && keys == (keyOpt | keyRight)) {
    int startCol, startRow, endCol, endRow;
    getSelectionBounds(&screen, &startCol, &startRow, &endCol, &endRow);
    if (startCol == endCol && (startCol == 4 || startCol == 6 || startCol == 8)) {
      bool hasFX = false;
      for (int r = startRow; r <= endRow; r++)
        if (phraseRows[r].fx[(startCol - 3) / 2].command != FX_ID_EMPTY) hasFX = true;
      if (!hasFX) {
        screenClearOptPressed();
        screenMessage(MESSAGE_TIME, "NO FX VALUES");
        return 1;
      }
    }
  }
  if (canonicalSimplifiedActive && isKeyDown && screen.selectMode == 1 &&
      (keys == (keyOpt | keyLeft) || keys == (keyOpt | keyRight) ||
       keys == (keyOpt | keyUp) || keys == (keyOpt | keyDown)) && !canonicalWritable()) return 1;
  if (fillInput(isKeyDown, keys)) {
    if (!isKeyDown && keys == 0) canonicalFinishEdit();
    return 1;
  }

  if (screen.selectMode == 0 && inputScreenNavigation(keys, tapCount)) return 1;
  int handled = screenInput(&screen, isKeyDown, keys, tapCount);
  if (!isKeyDown && keys == 0) canonicalFinishEdit();
  return handled;
}

static LoopRange getLoopRange(void) {
  LoopRange range = {0};
  if (screen.selectMode == 1) {
    int startCol, startRow, endCol, endRow;
    getSelectionBounds(&screen, &startCol, &startRow, &endCol, &endRow);
    range.enabled = 1;
    range.level = 2;
    range.startSongRow = *pSongRow;
    range.startChainRow = *pChainRow;
    range.startPhraseRow = startRow;
    range.endSongRow = *pSongRow;
    range.endChainRow = *pChainRow;
    range.endPhraseRow = endRow;
  }
  return range;
}

static ScreenPlaybackLevel getPlaybackLevel(void) {
  if (canonicalSimplifiedActive && chipnomadState->project.viewMode == ViewMode::classic &&
      chipnomadState->project.playheadMode == PlayheadMode::followPattern)
    return ScreenPlaybackLevel::chain;
  return ScreenPlaybackLevel::phrase;
}

///////////////////////////////////////////////////////////////////////////////
//
// Key jazz (desktop only): type notes directly on the QWERTY keyboard,
// like m8c (https://github.com/laamaa/m8c). Toggled with Esc. While active,
// this takes over the note keys entirely (they overlap with Edit/Opt/Motion
// on this screen), so Esc again is needed to get those back.
//

#ifdef DESKTOP_BUILD

static int keyJazzEnabled = 0;
static uint8_t keyJazzBaseNote = 48;

static uint8_t keyJazzClampNote(int note) {
  int maxNote = chipnomadState->project.pitchTable.length - 1;
  if (note < 0) return 0;
  if (note > maxNote) return (uint8_t)maxNote;
  return (uint8_t)note;
}

// The selection's column/row bounds if one is active, else the note+
// instrument+volume "bundle" (columns 0-2) at the cursor row - copy/cut
// treat a single note as those 3 columns together, matching how typing
// and Delete/Backspace already fill/clear them as one unit.
static void keyJazzGetActiveRange(int* startCol, int* startRow, int* endCol, int* endRow) {
  if (screen.selectMode) {
    getSelectionBounds(&screen, startCol, startRow, endCol, endRow);
  } else {
    *startCol = 0;
    *endCol = 2;
    *startRow = *endRow = screen.cursorRow;
  }
}

static void keyJazzClearColumn(int row, int col) {
  if (col == 0) phraseRows[row].note = EMPTY_VALUE_8;
  else if (col == 1) phraseRows[row].instrument = EMPTY_VALUE_8;
  else if (col == 2) phraseRows[row].volume = EMPTY_VALUE_16;
  // FX columns are out of scope for key jazz.
}

static void keyJazzSetColumn(int row, int col, uint16_t value) {
  if (col == 0) phraseRows[row].note = (uint8_t)value;
  else if (col == 1) phraseRows[row].instrument = (uint8_t)value;
  else if (col == 2) phraseRows[row].volume = value;
}

static uint16_t keyJazzGetColumn(int row, int col) {
  if (col == 0) return phraseRows[row].note;
  if (col == 1) return phraseRows[row].instrument;
  if (col == 2) return phraseRows[row].volume;
  return EMPTY_VALUE_8;
}

// Removes one column's value at startRow and shifts the rows below it (in
// that same column only) up to fill the gap, clearing the last row.
// Mirrors what Delete does for a whole row, scoped to a single column.
static void keyJazzShiftColumnUp(int col, int startRow, int count) {
  for (int r = startRow; r <= 15 - count; r++) keyJazzSetColumn(r, col, keyJazzGetColumn(r + count, col));
  for (int r = 16 - count; r <= 15; r++) keyJazzClearColumn(r, col);
}

static void keyJazzClearRow(int row, int includeFx) {
  phraseRows[row].note = EMPTY_VALUE_8;
  phraseRows[row].instrument = EMPTY_VALUE_8;
  phraseRows[row].volume = EMPTY_VALUE_16;
  if (includeFx) {
    for (int i = 0; i < 3; i++) {
      phraseRows[row].fx[i].command = FX_ID_EMPTY;
      phraseRows[row].fx[i][1] = 0;
    }
  }
}

int phraseKeyJazzHandleRawKey(InputCode input, int isDown) {
  if (input.deviceType != InputDeviceType::keyboard) return 0;

  if (inputIsKeyJazzToggle(input)) {
    if (isDown && !isFxEdit) {
      keyJazzEnabled = !keyJazzEnabled;
      if (keyJazzEnabled) {
        uint8_t currentNote = phraseRows[screen.cursorRow].note;
        uint16_t octaveSize = chipnomadState->project.pitchTable.octaveSize;
        uint8_t reference = (currentNote != EMPTY_VALUE_8 && currentNote != NOTE_OFF) ? currentNote : lastNote;
        keyJazzBaseNote = octaveSize > 0 ? (reference / octaveSize) * octaveSize : reference;
        screenMessage(MESSAGE_TIME, "KEY JAZZ ON (Esc to exit)");
      } else {
        screen.selectMode = 0;
        screenMessage(MESSAGE_TIME, "KEY JAZZ OFF");
      }
      fullRedraw();
    }
    return 1;
  }

  if (!keyJazzEnabled) return 0;
  editHistoryGesture(isDown != 0);
  EditHistoryScope history("Phrase entry");
  if (!isDown) canonicalFinishEdit();

  if (inputIsShiftKey(input)) return 1; // Swallow: see inputIsShiftKey's doc comment

  int arrowDir = inputArrowKeyDirection(input);
  if (arrowDir != 0) {
    if (inputIsShiftHeld()) {
      if (isDown && !screen.selectMode) {
        screen.selectStartRow = screen.cursorRow;
        screen.selectStartCol = screen.cursorCol;
        screen.selectAnchorRow = screen.cursorRow;
        screen.selectAnchorCol = screen.cursorCol;
        screen.selectMode = 1;
      }
    } else if (screen.selectMode) {
      // A plain arrow (Shift released) collapses the selection, like a
      // regular text editor, instead of silently continuing to extend it.
      if (isDown) {
        screen.selectMode = 0;
        fullRedraw();
      }
    }
    return 0; // Let normal cursor movement happen (and extend/render the selection)
  }

  bool writes = inputIsCtrlHeld() ? inputIsCutKey(input) || inputIsPasteKey(input) :
    inputIsDeleteKey(input) || inputIsBackspaceKey(input) || inputIsInsertKey(input) ||
    inputKeyJazzNoteOffset(input) >= 0;
  if (canonicalSimplifiedActive && isDown && inputIsCtrlHeld() && inputIsCopyKey(input) && !hasPhrase) {
    screenMessage(MESSAGE_TIME_ERROR, "No bar to copy");
    return 1;
  }
  if (canonicalSimplifiedActive && isDown && inputIsCtrlHeld() && inputIsPasteKey(input) &&
      !canPastePhrase(screen.cursorCol)) {
    screenMessage(MESSAGE_TIME_ERROR, "No compatible Phrase clipboard");
    return 1;
  }
  if (isDown && writes && !editHistoryCapture(EditObject::phrase, phraseIdx)) return 1;
  if (isDown && writes && !canonicalWritable()) return 1;

  if (inputIsCtrlHeld()) {
    if (inputIsSaveKey(input)) {
      if (isDown) {
        if (projectSave(&chipnomadState->project, getAutosavePath()) == 0)
          screenMessage(MESSAGE_TIME, "KEY JAZZ: project saved");
        else
          screenMessage(MESSAGE_TIME_ERROR, "%s", projectFileError);
      }
      return 1;
    }
    if (inputIsCopyKey(input) || inputIsCutKey(input)) {
      if (isDown) {
        int startCol, startRow, endCol, endRow;
        keyJazzGetActiveRange(&startCol, &startRow, &endCol, &endRow);
        int isCut = inputIsCutKey(input);
        copyPhrase(phraseIdx, startCol, startRow, endCol, endRow, isCut);
        int count = endRow - startRow + 1;
        screenMessage(MESSAGE_TIME, "KEY JAZZ: %s %d row%s", isCut ? "cut" : "copied", count, count == 1 ? "" : "s");
        if (isCut) {
          screen.selectMode = 0;
          fullRedraw();
        }
      }
      return 1;
    }
    if (inputIsPasteKey(input)) {
      if (isDown) {
        int rowsPasted = pastePhrase(phraseIdx, screen.cursorCol, screen.cursorRow);
        if (rowsPasted > 0) {
          screenMessage(MESSAGE_TIME, "KEY JAZZ: pasted %d row%s", rowsPasted, rowsPasted == 1 ? "" : "s");
          fullRedraw();
        }
      }
      return 1;
    }
    return 0; // Other Ctrl+key combos: not our concern
  }

  if (inputIsDeleteKey(input)) {
    // Delete removes the whole row(s) (every column, not just the
    // selection's columns) and shifts the rest of the phrase up to fill
    // the gap; the cursor stays on the same row index.
    if (isDown) {
      int startRow, endRow;
      if (screen.selectMode) {
        int startCol, endCol;
        getSelectionBounds(&screen, &startCol, &startRow, &endCol, &endRow);
      } else {
        startRow = endRow = screen.cursorRow;
      }
      int count = endRow - startRow + 1;
      for (int r = startRow; r <= 15 - count; r++) phraseRows[r] = phraseRows[r + count];
      for (int r = 16 - count; r <= 15; r++) keyJazzClearRow(r, 1);
      screen.cursorRow = startRow;
      screen.selectMode = 0;
      fullRedraw();
    }
    return 1;
  }

  if (inputIsBackspaceKey(input)) {
    // Backspace is narrower than Delete: it only touches the current
    // column (or the selection's actual columns), not the whole row. It
    // removes the element(s) at the cursor/selection itself (not the row
    // above) and shifts whatever is below, in that same column, up to
    // fill the gap - the column equivalent of what Delete does per row.
    // Like a text editor, it also steps the cursor back one row as it
    // erases (the reverse of typing a note advancing to the next row).
    if (isDown) {
      int startCol, startRow, endCol, endRow;
      if (screen.selectMode) {
        getSelectionBounds(&screen, &startCol, &startRow, &endCol, &endRow);
      } else {
        startCol = endCol = screen.cursorCol;
        startRow = endRow = screen.cursorRow;
      }
      int count = endRow - startRow + 1;
      for (int c = startCol; c <= endCol; c++) keyJazzShiftColumnUp(c, startRow, count);
      screen.cursorRow = startRow > 0 ? startRow - 1 : 0;
      screen.selectMode = 0;
      fullRedraw();
    }
    return 1;
  }

  if (inputIsInsertKey(input)) {
    if (isDown) {
      int row = screen.cursorRow;
      if (row < 15) applyPhraseRotation(phraseIdx, row, 15, 1);
      keyJazzClearRow(row, 1);
      fullRedraw();
    }
    return 1;
  }

  int octaveDelta = inputKeyJazzOctaveDelta(input);
  if (octaveDelta != 0) {
    if (isDown) {
      uint16_t octaveSize = chipnomadState->project.pitchTable.octaveSize;
      keyJazzBaseNote = keyJazzClampNote(keyJazzBaseNote + octaveDelta * (int)octaveSize);
      screenMessage(MESSAGE_TIME, "KEY JAZZ octave: %s", chipnomadState->project.pitchTable.noteNames[keyJazzBaseNote]);
    }
    return 1;
  }

  int offset = inputKeyJazzNoteOffset(input);
  if (offset < 0) return 0; // Not a note key: let normal input handle it (arrows, Shift, Play...)

  if (isDown) {
    int row = screen.cursorRow;
    phraseRows[row].note = noteLockSnap(keyJazzClampNote(keyJazzBaseNote + offset), 0);
    if (phraseRows[row].instrument == EMPTY_VALUE_8) phraseRows[row].instrument = lastInstrument;
    if (phraseRows[row].volume == EMPTY_VALUE_16) phraseRows[row].volume = lastVolume;
    lastNote = phraseRows[row].note;
    triggerRowPreview(row);
    drawField(0, row, CellState::normal);
    drawField(1, row, CellState::normal);
    drawField(2, row, CellState::normal);
    if (row < 15) {
      screen.cursorRow = row + 1;
      fullRedraw();
    }
  }
  return 1;
}

#endif // DESKTOP_BUILD

void phraseScreenCancelNoteTap() {
  noteZoomTap.cancel();
}

void phraseScreenOpenNote(int row) {
  if (compactPhraseAt(&chipnomadState->project, *pSongRow, *pSongTrack, row) < 0) {
    screenMessage(MESSAGE_TIME_ERROR, "End of track: no phrase to zoom");
    return;
  }
  *pChainRow = row / 16;
  zoomNoteRow = row % 16;
  compactScreenSetZoomedOut(false);
  screenSetup(&screenPhrase, -2);
}

bool phraseScreenEditNotes(const std::vector<CompactNoteEdit>& edits) {
  if (edits.empty()) return true;
  EditHistoryScope history("Multitrack notes");
  Project* p = &chipnomadState->project;
  for (size_t i = 0; i < edits.size(); ++i) {
    const auto& edit = edits[i];
    if (compactPhraseAt(p, *pSongRow, edit.track, edit.row) < 0 ||
        edit.pastedNote < -1 || edit.pastedNote > 255) {
      screenMessage(MESSAGE_TIME_ERROR, "End of track: edit cancelled");
      return false;
    }
    for (size_t j = 0; edit.pastedNote >= 0 && j < i; ++j) {
      const auto& previous = edits[j];
      bool sameReference = p->song[*pSongRow][edit.track] == p->song[*pSongRow][previous.track] &&
        edit.row / 16 == previous.row / 16;
      if (edit.row % 16 == previous.row % 16 &&
          compactPhraseAt(p, *pSongRow, edit.track, edit.row) ==
          compactPhraseAt(p, *pSongRow, previous.track, previous.row) &&
          edit.pastedNote != previous.pastedNote &&
          (sameReference || (!canonicalSimplifiedActive && p->viewMode == ViewMode::classic))) {
        screenMessage(MESSAGE_TIME_ERROR, "Shared notes: paste targets conflict");
        return false;
      }
    }
  }
  if (!editHistoryCapture(EditObject::playhead)) return false;
  struct PreparedBar {
    int index, bar, phrase, original;
    uint8_t transpose;
  };
  std::vector<PreparedBar> prepared;
  const bool legacy = p->viewMode == ViewMode::simplified;
  auto rollback = [&]() {
    for (const auto& bar : prepared) {
      if (bar.phrase == bar.original) continue;
      if (legacy) {
        p->patterns[bar.index].bars[bar.bar].phrase = bar.original;
        p->patterns[bar.index].bars[bar.bar].transpose = bar.transpose;
      } else p->chains[bar.index].rows[bar.bar].phrase = bar.original;
      phraseClear(&p->phrases[bar.phrase]);
    }
  };
  for (const auto& edit : edits) {
    int index = p->song[*pSongRow][edit.track], bar = edit.row / 16;
    bool ready = false;
    for (const auto& item : prepared)
      if (item.index == index && item.bar == bar) ready = true;
    if (ready) continue;
    int original = compactPhraseAt(p, *pSongRow, edit.track, edit.row);
    uint8_t transpose = legacy ? p->patterns[index].bars[bar].transpose :
      p->chains[index].rows[bar].transpose;
    if (!editHistoryCapture(legacy ? EditObject::pattern : EditObject::chain, index) ||
        !editHistoryCapture(EditObject::phrase, original)) {
      rollback();
      return false;
    }
    int exclusive = legacy ? patternEnsureBarExclusive(p, nullptr, index, bar, edit.track) :
      canonicalSimplifiedActive ? chainEnsureBarExclusive(p, index, bar, edit.track) : original;
    if (exclusive == EMPTY_VALUE_16) {
      rollback();
      screenMessage(MESSAGE_TIME_ERROR, "No free phrase: edit cancelled");
      return false;
    }
    if (legacy) p->patterns[index].bars[bar].transpose = transpose;
    prepared.push_back({index, bar, exclusive, original, transpose});
  }
  const int oldTrack = *pSongTrack, oldBar = *pChainRow, oldRow = screen.cursorRow;
  const int oldPhrase = phraseIdx;
  PhraseRow* oldRows = phraseRows;
  const uint8_t oldNote = lastNote, oldInstrument = lastInstrument;
  const uint16_t oldVolume = lastVolume;
  std::vector<std::pair<int, int>> visited;
  for (const auto& edit : edits) {
    int phrase = compactPhraseAt(p, *pSongRow, edit.track, edit.row), row = edit.row % 16;
    std::pair<int, int> cell(phrase, row);
    if (std::find(visited.begin(), visited.end(), cell) != visited.end()) continue;
    visited.push_back(cell);
    *pSongTrack = edit.track;
    *pChainRow = edit.row / 16;
    screen.cursorRow = row;
    phraseIdx = phrase;
    phraseRows = p->phrases[phrase].rows;
    auto& entry = trackNoteEntry[edit.track];
    if (!entry.initialized) {
      uint8_t instrument = lookupInstrument(p, *pSongRow, *pChainRow, row, edit.track);
      entry.instrument = instrument == EMPTY_VALUE_8 ? 0 : instrument;
      if (phraseRows[row].note < p->pitchTable.length) entry.note = phraseRows[row].note;
      if (phraseRows[row].volume != EMPTY_VALUE_16) entry.volume = phraseRows[row].volume;
      entry.initialized = true;
    }
    lastNote = entry.note;
    lastInstrument = entry.instrument;
    lastVolume = entry.volume;
    if (phraseRows[row].note == EMPTY_VALUE_8 &&
        ((edit.pastedNote == -1 && edit.action == CellEditAction::tap) ||
         (edit.pastedNote >= 0 && edit.pastedNote != EMPTY_VALUE_8 &&
          edit.pastedNote != NOTE_OFF))) {
      uint8_t instrument = lookupInstrument(p, *pSongRow, *pChainRow, row, edit.track);
      if (instrument != EMPTY_VALUE_8) lastInstrument = instrument;
    }
    if (edit.pastedNote >= 0) {
      if (edit.pastedNote != EMPTY_VALUE_8 && edit.pastedNote != NOTE_OFF &&
          phraseRows[row].note == EMPTY_VALUE_8)
        editCell(0, row, CellEditAction::tap);
      phraseRows[row].note = (uint8_t)edit.pastedNote;
      if (edit.pastedNote < p->pitchTable.length) lastNote = (uint8_t)edit.pastedNote;
    } else editCell(0, row, edit.action);
    entry = {lastNote, lastInstrument, lastVolume, true};
  }
  *pSongTrack = oldTrack;
  *pChainRow = oldBar;
  screen.cursorRow = oldRow;
  phraseIdx = oldPhrase;
  phraseRows = oldRows;
  lastNote = oldNote;
  lastInstrument = oldInstrument;
  lastVolume = oldVolume;
  if (canonicalSimplifiedActive && !legacy) {
    for (const auto& bar : prepared) {
      int reconciled = chainReconcileEditedBar(p, bar.index, bar.bar,
        bar.phrase != bar.original ? bar.phrase : -1);
      if (reconciled == EMPTY_VALUE_16)
        screenMessage(MESSAGE_TIME_ERROR, "Edited bar could not be reconciled");
    }
  }
  projectModified = 1;
  chipnomadQueueProjectRefresh(chipnomadState);
  return true;
}

const AppScreen screenPhrase = {
  .init = init,
  .setup = setup,
  .fullRedraw = fullRedraw,
  .draw = draw,
  .onInput = onInput,
  .getPlaybackLevel = getPlaybackLevel
};

LoopRange phraseScreenGetLoopRange(void) {
  return getLoopRange();
}
