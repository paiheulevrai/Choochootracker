#pragma once
// Draws adjacent left/right level bars in one character cell.
void monitorDisplayDrawMeter(int track, int col, int row);
void monitorDisplayDrawMasterMeter(int col, int row);
void monitorDisplayDrawTrackVerticalMeter(int track, int col, int row, int height);
int monitorMeterHeight(float peak, int height);
struct Bitmap;
void monitorMeterDrawScale(Bitmap* bitmap);
void monitorMeterDrawVerticalScale(Bitmap* bitmap);
void monitorMeterDrawVerticalBand(Bitmap* bitmap, float leftPeak, float rightPeak, int band);
