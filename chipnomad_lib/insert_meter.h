#pragma once
#include <stdint.h>

// Audio-thread measurements, published to the UI with the audio monitor.
struct InsertMeter {
  uint8_t module = 0;
  float reductionDb = 0;
  float clipDb = 0;
  float bandsDb[3]{};
};
