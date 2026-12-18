#include "doctest.h"
#include "screen_compact.h"

TEST_CASE("Note zoom waits for an isolated tap and consumes a double tap") {
  NoteZoomTap tap;
  CHECK(tap.input(1, keyEdit, 1) == NoteZoomTap::Result::wait);
  CHECK_FALSE(tap.takeSingle(false));
  CHECK(tap.input(0, 0, 1) == NoteZoomTap::Result::wait);
  CHECK_FALSE(tap.takeSingle(true));
  CHECK(tap.input(1, keyEdit, 2) == NoteZoomTap::Result::zoom);
  CHECK(tap.input(0, 0, 2) == NoteZoomTap::Result::pass);
  CHECK_FALSE(tap.takeSingle(false));

  tap.input(1, keyEdit, 1);
  tap.input(0, 0, 1);
  CHECK(tap.takeSingle(false));
  CHECK_FALSE(tap.takeSingle(false));
}

TEST_CASE("Note zoom cancels pending edits on chords or input reset") {
  NoteZoomTap tap;
  tap.input(1, keyEdit, 1);
  CHECK(tap.input(1, keyEdit | keyRight, 1) == NoteZoomTap::Result::pass);
  tap.input(0, 0, 1);
  CHECK_FALSE(tap.takeSingle(false));

  tap.input(1, keyEdit, 1);
  tap.input(0, 0, 1);
  tap.cancel();
  CHECK_FALSE(tap.takeSingle(false));
  tap.input(1, keyEdit, 1);
  tap.input(0, 0, 1);
  CHECK(tap.input(1, keyDown, 1) == NoteZoomTap::Result::pass);
  CHECK_FALSE(tap.takeSingle(false));
}

TEST_CASE("A new tap sequence resolves an unpainted expired single tap") {
  NoteZoomTap tap;
  tap.input(1, keyEdit, 1);
  tap.input(0, 0, 1);
  CHECK(tap.input(1, keyEdit, 1) == NoteZoomTap::Result::singleThenWait);
  tap.input(0, 0, 1);
  CHECK(tap.takeSingle(false));
  CHECK_FALSE(tap.takeSingle(false));
  CHECK(tap.input(1, keyEdit, 3) == NoteZoomTap::Result::wait);
  tap.input(0, 0, 3);
  CHECK_FALSE(tap.takeSingle(false));
}
