#include "doctest.h"
#include "meter_display.h"
#include "corelib_gfx.h"
#include <algorithm>
#include <cmath>
#include <vector>
TEST_CASE("Track meter has a bounded logarithmic response") {
  CHECK(monitorMeterHeight(0, 24) == 0);
  CHECK(monitorMeterHeight(-1, 24) == 0);
  CHECK(monitorMeterHeight(NAN, 24) == 0);
  CHECK(monitorMeterHeight(0.001f, 24) == 0);
  CHECK(monitorMeterHeight(0.1f, 24) == 14);
  CHECK(monitorMeterHeight(1, 24) == 24);
  CHECK(monitorMeterHeight(100, 24) == 24);
}

TEST_CASE("Horizontal meter draws every dB and stronger six dB marks") {
  Bitmap bitmap = {};
  bitmap.widthPixels = 193;
  bitmap.heightPixels = 16;
  std::vector<uint8_t> pixels(size_t(bitmap.widthPixels) * bitmap.heightPixels, 0);
  bitmap.data = pixels.data();
  monitorMeterDrawScale(&bitmap);
  for (int db = -48; db <= 0; ++db) {
    int x = (db + 48) * 4;
    int height = db % 6 == 0 ? 8 : 4;
    for (int y = 0; y < 16; ++y)
      CHECK(pixels[size_t(y) * 193 + x] == (y >= 16 - height ? 255 : 0));
    if (x + 1 < 193)
      for (int y = 0; y < 16; ++y) CHECK(pixels[size_t(y) * 193 + x + 1] == 0);
  }
}

TEST_CASE("Horizontal meter scale stays within narrow and resized bitmaps") {
  for (int width : {1, 2, 8, 24, 49, 320}) {
    for (int height : {1, 3, 12, 24}) {
      Bitmap bitmap = {};
      bitmap.widthPixels = width;
      bitmap.heightPixels = height;
      std::vector<uint8_t> pixels(size_t(width) * height + 2, 17);
      std::fill(pixels.begin() + 1, pixels.end() - 1, 0);
      bitmap.data = pixels.data() + 1;
      monitorMeterDrawScale(&bitmap);
      CHECK(pixels.front() == 17);
      CHECK(pixels.back() == 17);
      CHECK(bitmap.data[(height - 1) * width] == 255);
      CHECK(bitmap.data[height * width - 1] == 255);
    }
  }
}
