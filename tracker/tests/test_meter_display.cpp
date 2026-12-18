#include "doctest.h"
#include "meter_display.h"
#include "corelib_gfx.h"
#include <algorithm>
#include <cmath>
#include <vector>
TEST_CASE("Meter emphasizes the top ten dB while retaining its full range") {
  CHECK(monitorMeterHeight(0, 24) == 0);
  CHECK(monitorMeterHeight(-1, 24) == 0);
  CHECK(monitorMeterHeight(NAN, 24) == 0);
  CHECK(monitorMeterHeight(0.001f, 24) == 0);
  CHECK(monitorMeterHeight(0.1f, 24) == 9);
  CHECK(monitorMeterHeight(1, 24) == 24);
  CHECK(monitorMeterHeight(100, 24) == 24);
  const int atMinus10 = monitorMeterHeight(powf(10.0f, -10.0f / 20.0f), 192);
  CHECK(atMinus10 == 121);
  CHECK(192 - atMinus10 > 192 * 3 / 10);
  int previous = 0;
  for (int db = -48; db <= 0; ++db) {
    const int fill = monitorMeterHeight(powf(10.0f, db / 20.0f), 192);
    CHECK(fill >= previous);
    previous = fill;
  }
}

TEST_CASE("Horizontal and vertical ticks align with the same nonlinear peak scale") {
  Bitmap horizontal = {}, vertical = {};
  horizontal.widthPixels = vertical.heightPixels = 193;
  horizontal.heightPixels = vertical.widthPixels = 16;
  std::vector<uint8_t> hpixels(193 * 16, 0), vpixels(193 * 16, 0);
  horizontal.data = hpixels.data();
  vertical.data = vpixels.data();
  monitorMeterDrawScale(&horizontal);
  monitorMeterDrawVerticalScale(&vertical);
  CHECK(hpixels[15 * 193 + 48] == 255);  // -24 dB
  CHECK(hpixels[15 * 193 + 108] == 255); // -12 dB
  CHECK(hpixels[15 * 193 + 120] == 255); // -10 dB
  CHECK(hpixels[15 * 193 + 192] == 255); // 0 dB
  for (int db = -48; db <= 0; ++db) {
    const int fill = monitorMeterHeight(powf(10.0f, db / 20.0f), 192);
    const int first = std::max(0, fill - 1);
    const int last = std::min(192, fill + 1);
    bool horizontalFound = false, verticalFound = false;
    for (int x = first; x <= last; ++x) {
      if (hpixels[(db % 6 == 0 ? 8 : 15) * 193 + x]) horizontalFound = true;
      if (vpixels[(192 - x) * 16 + (db % 6 == 0 ? 12 : 15)]) verticalFound = true;
    }
    if (db % 6 == 0 || db >= -24) {
      CHECK(horizontalFound);
      CHECK(verticalFound);
    }
  }
}

TEST_CASE("Horizontal ticks prioritize longer marks with clear spacing") {
  Bitmap bitmap = {};
  bitmap.widthPixels = 193;
  bitmap.heightPixels = 16;
  std::vector<uint8_t> pixels(193 * 16, 0);
  bitmap.data = pixels.data();
  monitorMeterDrawScale(&bitmap);
  CHECK(pixels[6 * 193 + 108] == 255); // -12 dB: long mark
  CHECK(pixels[5 * 193 + 108] == 0);
  CHECK(pixels[11 * 193 + 184] == 255); // -1 dB: short mark
  CHECK(pixels[10 * 193 + 184] == 0);
  CHECK(pixels[15 * 193 + 183] == 0); // space between marks
}

TEST_CASE("Vertical ticks are legible and do not cover the stereo bars") {
  Bitmap bitmap = {};
  bitmap.widthPixels = 32;
  bitmap.heightPixels = 193;
  std::vector<uint8_t> pixels(32 * 193, 0);
  bitmap.data = pixels.data();
  monitorMeterDrawVerticalScale(&bitmap);
  CHECK(pixels[84 * 32 + 24] == 255); // -12 dB: long mark
  CHECK(pixels[84 * 32 + 23] == 0);
  CHECK(pixels[8 * 32 + 28] == 255);  // -1 dB: short mark
  CHECK(pixels[8 * 32 + 27] == 0);
  CHECK(pixels[9 * 32 + 31] == 0);    // space between marks
  std::fill(pixels.begin(), pixels.end(), 0);
  monitorMeterDrawVerticalBand(&bitmap, 1.0f, 1.0f, 0);
  CHECK(pixels[192 * 32 + 22] == 255);
  for (int y = 0; y < 193; ++y)
    for (int x = 23; x < 32; ++x) CHECK(pixels[y * 32 + x] == 0);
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

TEST_CASE("Vertical stereo meters show decibel ticks and independent channel peaks") {
  Bitmap bitmap = {};
  bitmap.widthPixels = 16;
  bitmap.heightPixels = 193;
  std::vector<uint8_t> pixels(size_t(bitmap.widthPixels) * bitmap.heightPixels, 0);
  bitmap.data = pixels.data();
  monitorMeterDrawVerticalScale(&bitmap);
  CHECK(pixels[192 * 16 + 15] == 255);
  CHECK(pixels[84 * 16 + 13] == 255); // -12 dB
  CHECK(pixels[0 * 16 + 13] == 255);
  std::fill(pixels.begin(), pixels.end(), 0);
  monitorMeterDrawVerticalBand(&bitmap, 1.0f, 0.1f, 0);
  CHECK(pixels[192 * 16] == 255);
  CHECK(pixels[192 * 16 + 6] == 255);
  CHECK(pixels[100 * 16] == 255);
  CHECK(pixels[100 * 16 + 6] == 0);
  CHECK(pixels[0] == 0);
  CHECK(pixels[192 * 16 + 15] == 0);
  CHECK(pixels[85 * 16] == 255);
  CHECK(pixels[84 * 16] == 0);
  monitorMeterDrawVerticalBand(&bitmap, 1.0f, 0.1f, 1);
  CHECK(pixels[84 * 16] == 255);
  CHECK(pixels[24 * 16] == 255);
  CHECK(pixels[23 * 16] == 0);
  monitorMeterDrawVerticalBand(&bitmap, 1.0f, 0.1f, 2);
  CHECK(pixels[23 * 16] == 255);
  CHECK(pixels[0] == 255);
  CHECK(pixels[6] == 0);
}

TEST_CASE("Vertical meter drawing stays inside tiny resized bitmaps") {
  for (int width : {1, 2, 8, 16, 24}) {
    for (int height : {1, 3, 12, 96}) {
      Bitmap bitmap = {};
      bitmap.widthPixels = width;
      bitmap.heightPixels = height;
      std::vector<uint8_t> pixels(size_t(width) * height + 2, 17);
      std::fill(pixels.begin() + 1, pixels.end() - 1, 0);
      bitmap.data = pixels.data() + 1;
      monitorMeterDrawVerticalScale(&bitmap);
      for (int band = 0; band < 3; ++band)
        monitorMeterDrawVerticalBand(&bitmap, 1.0f, 0.5f, band);
      CHECK(pixels.front() == 17);
      CHECK(pixels.back() == 17);
    }
  }
}
