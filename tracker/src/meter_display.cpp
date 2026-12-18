#include "meter_display.h"
#include "monitor_display.h"
#include "audio_input_manager.h"
#include "common.h"
#include "corelib_gfx.h"
#include "screens.h"
#include <algorithm>
#include <cmath>
#include <string.h>

static Bitmap* meter;

static Bitmap* sized(Bitmap*& bitmap, int columns, int rows) {
  if (bitmap && (bitmap->widthPixels != columns * gfxGetCharWidth() ||
                 bitmap->heightPixels != rows * gfxGetCharHeight())) {
    gfxBitmapFree(bitmap);
    bitmap = nullptr;
  }
  if (!bitmap) bitmap = gfxBitmapCreate(columns, rows);
  if (bitmap) gfxBitmapClear(bitmap);
  return bitmap;
}

static float meterPosition(float db) {
  const float normalized = std::max(0.0f, std::min(1.0f, (db + 48.0f) / 48.0f));
  // Expand the upper dB range without changing the -48 and 0 dB endpoints.
  return normalized * normalized;
}

static int meterTickPosition(int db, int size) {
  return (int)roundf(meterPosition((float)db) * (size - 1));
}

static bool meterMinorTickFits(int position, int size, int lastMinor) {
  if (lastMinor >= 0 && std::abs(position - lastMinor) < 2) return false;
  for (int db = 0; db >= -48; db -= 6)
    if (std::abs(position - meterTickPosition(db, size)) < 2) return false;
  return true;
}

int monitorMeterHeight(float peak, int height) {
  if (!std::isfinite(peak) || peak <= 0 || height <= 0) return 0;
  return (int)ceilf(meterPosition(20.0f * log10f(peak)) * height);
}

static int meterZone(int level, int size) {
  return level >= (int)(meterPosition(-3.0f) * size) ? 2 :
         level >= (int)(meterPosition(-12.0f) * size) ? 1 : 0;
}

static void drawStereoMeter(float leftPeak, float rightPeak, int col, int row) {
  if (!sized(meter, 2, 1)) return;
  const auto cs = appSettings.colorScheme;
  gfxSetBgColor(cs.background);
  gfxClearRect(col, row, 2, 1);
  const int w = meter->widthPixels, h = meter->heightPixels;
  for (int channel = 0; channel < 2; ++channel) for (int band = 0; band < 3; ++band) {
    gfxBitmapClear(meter);
    const int pixels = monitorMeterHeight(channel ? rightPeak : leftPeak, h - 2);
    for (int level = 0; level < pixels; ++level) {
      if (meterZone(level, h - 2) != band) continue;
      int left = channel ? w / 2 + 1 : w / 2 - w / 5;
      int right = channel ? w / 2 + w / 5 : w / 2 - 1;
      for (int x = left; x < right; ++x)
        meter->data[(h - 2 - level) * w + x] = 255;
    }
    gfxSetFgColor(band == 2 ? 0xff0000 : band == 1 ? cs.textTitles : cs.textInfo);
    gfxDrawBitmap(meter, col, row);
  }
}

void monitorDisplayDrawMeter(int track, int col, int row) {
  if (track < 0 || track >= PROJECT_MAX_TRACKS) return;
  drawStereoMeter(monitorDisplayTrackPeak(track, 0), monitorDisplayTrackPeak(track, 1), col, row);
}

void monitorDisplayDrawMasterMeter(int col, int row) {
  drawStereoMeter(monitorDisplayMasterPeak(0), monitorDisplayMasterPeak(1), col, row);
}

static int verticalScaleWidth(int width) {
  return std::min(width, std::max(4, width / 4));
}

void monitorMeterDrawVerticalScale(Bitmap* bitmap) {
  if (!bitmap || !bitmap->data || bitmap->widthPixels <= 0 || bitmap->heightPixels <= 0) return;
  const int w = bitmap->widthPixels, h = bitmap->heightPixels;
  const int scaleWidth = verticalScaleWidth(w);
  int lastMinor = -1;
  for (int pass = 0; pass < 2; ++pass) {
    for (int db = 0; db >= -48; --db) {
      const bool major = db % 6 == 0;
      if (major != (pass == 0)) continue;
      const int position = meterTickPosition(db, h);
      if (!major) {
        if (!meterMinorTickFits(position, h, lastMinor)) continue;
        lastMinor = position;
      }
      const int y = h - 1 - position;
      const int length = major ? scaleWidth : std::min(scaleWidth, std::max(2, scaleWidth / 2));
      for (int x = w - length; x < w; ++x) bitmap->data[y * w + x] = 255;
    }
  }
}

void monitorMeterDrawVerticalBand(Bitmap* bitmap, float leftPeak, float rightPeak, int band) {
  if (!bitmap || !bitmap->data || bitmap->widthPixels < 8 || bitmap->heightPixels <= 0 ||
      band < 0 || band > 2) return;
  const int w = bitmap->widthPixels, h = bitmap->heightPixels;
  const int half = (w - verticalScaleWidth(w)) / 2;
  for (int channel = 0; channel < 2; ++channel) {
    const int fill = monitorMeterHeight(channel ? rightPeak : leftPeak, h);
    const int start = channel ? half : 0;
    const int end = channel ? 2 * half - 1 : half - 1;
    for (int level = 0; level < fill; ++level) {
      if (meterZone(level, h) != band) continue;
      for (int x = start; x < end; ++x) bitmap->data[(h - 1 - level) * w + x] = 255;
    }
  }
}

void monitorDisplayDrawTrackVerticalMeter(int track, int col, int row, int height) {
  if (track < 0 || track >= PROJECT_MAX_TRACKS || height <= 0) return;
  static Bitmap* vertical = nullptr;
  if (!sized(vertical, 2, height)) {
    screenMessage(MESSAGE_TIME_ERROR, "Cannot allocate level meter");
    return;
  }
  const auto cs = appSettings.colorScheme;
  gfxSetBgColor(cs.background);
  gfxClearRect(col, row, 2, height);
  const float left = monitorDisplayTrackPeak(track, 0), right = monitorDisplayTrackPeak(track, 1);
  for (int band = 0; band < 3; ++band) {
    gfxBitmapClear(vertical);
    monitorMeterDrawVerticalBand(vertical, left, right, band);
    gfxSetFgColor(band == 2 ? 0xff0000 : band == 1 ? cs.textTitles : cs.textInfo);
    gfxDrawBitmap(vertical, col, row);
  }
  gfxBitmapClear(vertical);
  monitorMeterDrawVerticalScale(vertical);
  gfxSetFgColor(cs.textDefault);
  gfxDrawBitmap(vertical, col, row);
}

// Horizontal 1-row meter for the audio input settings screen. Same 48 dB /
// 3-zone logic as monitorDisplayDrawMeter but rotated 90 degrees, reading
// from the AudioInputManager levels snapshot instead of track monitors.
// Shared per-frame snapshot for input meters: the first caller each frame
// consumes the published snapshot; later callers reuse the cached copy.
static AudioInputLevels inputLevelsCache;
static bool inputLevelsValid = false;

bool monitorDisplayInputLevels(AudioInputLevels* out, int* fresh) {
  AudioInputLevels received;
  if (audioInputManager.receiveLevels(received)) {
    inputLevelsCache = received;
    inputLevelsValid = true;
    if (fresh) *fresh = 1;
  } else if (fresh) {
    *fresh = 0;
  }
  if (!inputLevelsValid || !out) return inputLevelsValid;
  *out = inputLevelsCache;
  return true;
}

void monitorMeterDrawScale(Bitmap* bitmap) {
  if (!bitmap || !bitmap->data || bitmap->widthPixels <= 0 || bitmap->heightPixels <= 0) return;
  const int w = bitmap->widthPixels, h = bitmap->heightPixels;
  int lastMinor = -1;
  for (int pass = 0; pass < 2; ++pass) {
    for (int db = 0; db >= -48; --db) {
      const bool major = db % 6 == 0;
      if (major != (pass == 0)) continue;
      const int x = meterTickPosition(db, w);
      if (!major) {
        if (!meterMinorTickFits(x, w, lastMinor)) continue;
        lastMinor = x;
      }
      const int height = std::max(1, major ? h * 2 / 3 : h / 3);
      for (int y = h - height; y < h; ++y)
        bitmap->data[y * w + x] = 255;
    }
  }
}

static void drawHorizontalMeterPeak(float peak, int col, int row, int width) {
  if (width <= 0) return;
  const auto cs = appSettings.colorScheme;
  gfxSetBgColor(cs.background);
  gfxClearRect(col, row, width, 1);
  static Bitmap* horizontal = nullptr;
  if (!sized(horizontal, width, 1)) {
    screenMessage(MESSAGE_TIME_ERROR, "Cannot allocate level meter");
    return;
  }
  const int w = horizontal->widthPixels, h = horizontal->heightPixels;
  const int fill = monitorMeterHeight(peak, w);
  for (int band = 0; band < 3; ++band) {
    gfxBitmapClear(horizontal);
    for (int x = 0; x < fill; ++x) {
      if (meterZone(x, w) != band) continue;
      for (int y = 0; y < h; ++y) horizontal->data[y * w + x] = 255;
    }
    gfxSetFgColor(band == 2 ? 0xff0000 : band == 1 ? cs.textTitles : cs.textInfo);
    gfxDrawBitmap(horizontal, col, row);
  }
  gfxBitmapClear(horizontal);
  monitorMeterDrawScale(horizontal);
  gfxSetFgColor(cs.textDefault);
  gfxDrawBitmap(horizontal, col, row);
}

void monitorDisplayDrawHorizontalMeter(int armedSlot, int col, int row, int width) {
  if (armedSlot < 0 || armedSlot >= AUDIO_INPUT_MAX_ARMED || width <= 0) return;
  AudioInputLevels levels;
  if (!monitorDisplayInputLevels(&levels, nullptr)) {
    drawHorizontalMeterPeak(0, col, row, width);
    return;
  }
  drawHorizontalMeterPeak(std::max(levels.peaks[armedSlot][0], levels.peaks[armedSlot][1]), col, row, width);
}

void monitorDisplayDrawTrackHorizontalMeter(int track, int col, int row, int width) {
  if (track < 0 || track >= PROJECT_MAX_TRACKS || width <= 0) return;
  drawHorizontalMeterPeak(std::max(monitorDisplayTrackPeak(track, 0), monitorDisplayTrackPeak(track, 1)),
                          col, row, width);
}

void monitorDisplayDrawMasterHorizontalMeter(int col, int row, int width) {
  drawHorizontalMeterPeak(std::max(monitorDisplayMasterPeak(0), monitorDisplayMasterPeak(1)),
                          col, row, width);
}
