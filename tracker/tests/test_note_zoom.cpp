#include "doctest.h"
#include "screen_compact.h"

TEST_CASE("Note zoom requires two isolated OPT taps") {
  DoubleOptTap tap;
  CHECK_FALSE(tap.input(1, keyOpt, 1));
  CHECK_FALSE(tap.input(0, 0, 1));
  CHECK(tap.input(1, keyOpt, 2));
  CHECK_FALSE(tap.input(0, 0, 2));
  CHECK_FALSE(tap.input(1, keyOpt, 3));
  CHECK_FALSE(tap.input(0, 0, 3));
}

TEST_CASE("Note zoom ignores EDIT and cancels interrupted OPT gestures") {
  DoubleOptTap tap;
  CHECK_FALSE(tap.input(1, keyEdit, 1));
  CHECK_FALSE(tap.input(0, 0, 1));
  CHECK_FALSE(tap.input(1, keyEdit, 2));
  CHECK_FALSE(tap.input(0, 0, 2));
  tap.input(1, keyOpt, 1);
  tap.input(1, keyOpt | keyRight, 1);
  tap.input(0, keyOpt, 1);
  tap.input(0, 0, 1);
  CHECK_FALSE(tap.input(1, keyOpt, 2));
  tap.input(1, keyOpt, 1);
  tap.input(0, 0, 1);
  tap.cancel();
  CHECK_FALSE(tap.input(1, keyOpt, 2));
  tap.input(1, keyOpt, 1);
  tap.input(0, 0, 1);
  tap.input(1, keyDown, 1);
  CHECK_FALSE(tap.input(1, keyOpt, 2));
  tap.input(1, keyShift, 1);
  tap.input(1, keyShift | keyOpt, 1);
  tap.input(0, keyShift, 0);
  tap.input(0, 0, 0);
  CHECK_FALSE(tap.input(1, keyOpt, 2));
}

TEST_CASE("A new OPT sequence does not reuse an expired first tap") {
  DoubleOptTap tap;
  tap.input(1, keyOpt, 1);
  tap.input(0, 0, 1);
  CHECK_FALSE(tap.input(1, keyOpt, 1));
  CHECK_FALSE(tap.input(0, 0, 1));
  CHECK(tap.input(1, keyOpt, 2));
}
