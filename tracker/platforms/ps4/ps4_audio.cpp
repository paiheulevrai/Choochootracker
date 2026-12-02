// Sample rate conversion and fixed buffer size for the PS4 audio backend.

#include "ps4_audio.h"

#include <stdint.h>

namespace {

const int kDeviceRate = 48000;
const int kMaxChunk = 512;

AudioCallback* engine = nullptr;
int engineRate = kDeviceRate;
int chunkFrames = 256;
int16_t chunk[kMaxChunk * 2];
int chunkFill = 0;
int chunkPos = 0;
int16_t previous[2], current[2];
double phase = 1.0;

// One engine frame at its own rate. The engine is called in chunks of at most
// its configured buffer size, which is what its render buffers are sized for.
void nextEngineFrame(int16_t* frame) {
  if (chunkPos >= chunkFill) {
    engine(chunk, chunkFrames);
    chunkFill = chunkFrames;
    chunkPos = 0;
  }
  frame[0] = chunk[chunkPos * 2];
  frame[1] = chunk[chunkPos * 2 + 1];
  ++chunkPos;
}

void deviceCallback(void*, uint8_t* buffer, int bufferBytes) {
  int16_t* out = (int16_t*)buffer;
  const int frames = bufferBytes / (int)sizeof(int16_t) / 2;
  if (engineRate == kDeviceRate) {
    for (int i = 0; i < frames; ++i) nextEngineFrame(out + i * 2);
    return;
  }
  const double step = (double)engineRate / (double)kDeviceRate;
  for (int i = 0; i < frames; ++i) {
    while (phase >= 1.0) {
      previous[0] = current[0];
      previous[1] = current[1];
      nextEngineFrame(current);
      phase -= 1.0;
    }
    for (int c = 0; c < 2; ++c)
      out[i * 2 + c] = (int16_t)(previous[c] + (current[c] - previous[c]) * phase);
    phase += step;
  }
}

}  // namespace

void ps4AudioConfigure(SDL_AudioSpec* spec, AudioCallback* callback, int rate, int bufferSize) {
  engine = callback;
  engineRate = rate > 0 ? rate : kDeviceRate;
  chunkFrames = bufferSize < 1 ? 1 : (bufferSize > kMaxChunk ? kMaxChunk : bufferSize);
  chunkFill = chunkPos = 0;
  previous[0] = previous[1] = current[0] = current[1] = 0;
  phase = 1.0;

  spec->freq = kDeviceRate;
  spec->samples = bufferSize < 256 ? 256 : (bufferSize > 512 ? 512 : bufferSize);
  spec->callback = deviceCallback;
  spec->userdata = nullptr;
}
