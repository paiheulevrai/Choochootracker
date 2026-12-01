#ifndef PS4_AUDIO_H
#define PS4_AUDIO_H

#include <SDL2/SDL.h>
#include "../../src/corelib/corelib_audio.h"

// The PS4 SDL backend always plays 48 kHz stereo S16 in fixed-size grains and
// does not convert other rates: the tracker's sample rate setting would change
// the pitch and large buffers would distort. This fills an SDL_AudioSpec for a
// 48 kHz device with a 256-512 frame buffer, and installs a callback that pulls
// the engine at its configured rate and sample count (linear interpolation).
void ps4AudioConfigure(SDL_AudioSpec* spec, AudioCallback* engine, int engineRate, int engineBufferSize);

#endif
