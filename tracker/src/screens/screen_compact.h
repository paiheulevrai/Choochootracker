#pragma once

#include "screens.h"
#include "double_opt_tap.h"
#include <vector>

void compactScreenOpen(int row);
bool compactScreenZoomedOut(void);
void compactScreenResume(void);
void compactScreenSetZoomedOut(bool zoomedOut);
void phraseScreenOpenNote(int row);
void phraseScreenCancelNoteTap(void);
int compactTrackLength(const Project* project, int songRow, int track);
int compactPhraseAt(const Project* project, int songRow, int track, int row);
struct CompactNoteEdit {
  int track;
  int row;
  CellEditAction action;
  int pastedNote = -1;
};
bool phraseScreenEditNotes(const std::vector<CompactNoteEdit>& edits);
void screenCancelNoteZoom(void);
