#pragma once
// Draws adjacent left/right level bars in one character cell.
void monitorDisplayDrawMeter(int track, int col, int row);
void monitorDisplayDrawMasterMeter(int col, int row);
int monitorMeterHeight(float peak, int height);
struct Bitmap;
void monitorMeterDrawScale(Bitmap* bitmap);
