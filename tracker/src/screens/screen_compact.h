#pragma once

#include "screens.h"
#include <vector>

void compactScreenOpen(int row);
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

class NoteZoomTap {
 public:
  enum class Result { pass, wait, zoom, singleThenWait };
  Result input(int down, int keys, int taps) {
    if (down && keys == keyEdit) {
      if (taps > 2) {
        cancel();
        return Result::wait;
      }
      if (pending_ && released_ && taps == 2) {
        cancel();
        return Result::zoom;
      }
      bool previousSingle = pending_ && released_ && taps == 1;
      pending_ = true;
      released_ = false;
      return previousSingle ? Result::singleThenWait : Result::wait;
    }
    if (!down && keys == 0 && pending_) {
      released_ = true;
      return Result::wait;
    }
    if (keys != 0 && keys != keyEdit) cancel();
    return Result::pass;
  }
  bool takeSingle(bool sequenceOpen) {
    if (!pending_ || !released_ || sequenceOpen) return false;
    cancel();
    return true;
  }
  void cancel() { pending_ = released_ = false; }

 private:
  bool pending_ = false;
  bool released_ = false;
};
