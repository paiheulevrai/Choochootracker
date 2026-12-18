#pragma once
#include "corelib/corelib_input.h"

class DoubleOptTap {
 public:
  bool input(int down, int keys, int taps) {
    if (down && keys == keyOpt) {
      if (pending_ && released_ && taps == 2) {
        cancel();
        return true;
      }
      pending_ = taps == 1;
      released_ = false;
    } else if (!down && keys == 0 && pending_) {
      released_ = true;
    } else if (keys != 0 && keys != keyOpt) {
      cancel();
    }
    return false;
  }
  void cancel() { pending_ = released_ = false; }

 private:
  bool pending_ = false;
  bool released_ = false;
};
