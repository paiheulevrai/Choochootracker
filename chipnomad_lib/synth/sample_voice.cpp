#include "sample_voice.h"

#include "../project_instruments.h"
#include "../project_io_common.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <array>

namespace {
constexpr size_t kGrainWindowSegments = 2048;
// Shared by all voices and output rates; initialized before audio rendering.
const std::array<float, kGrainWindowSegments + 1> grainWindow = [] {
  std::array<float, kGrainWindowSegments + 1> table{};
  for (size_t i = 0; i <= kGrainWindowSegments; ++i) {
    const float window = sinf(3.14159265f * ((float)i / kGrainWindowSegments));
    table[i] = window * window;
  }
  return table;
}();

float grainWindowAt(uint32_t age, float scale) {
  const float position = age * scale;
  const size_t index = (size_t)position;
  if (index >= kGrainWindowSegments) return grainWindow.back();
  return grainWindow[index] + (grainWindow[index + 1] - grainWindow[index]) * (position - index);
}
} // namespace

#ifdef CCT_DISABLE_CONFIG_CACHE
static constexpr bool kCacheConfigurations = false;
#else
static constexpr bool kCacheConfigurations = true;
#endif

static void sampleStorePath(const char* path, InstrumentSample* sample) {
  char workingDirectory[1024];
  const char* storedPath = path;
  if (getcwd(workingDirectory, sizeof(workingDirectory))) {
    size_t length = strlen(workingDirectory);
#ifdef _WIN32
    if (strlen(path) > length && _strnicmp(path, workingDirectory, length) == 0 &&
#else
    if (strlen(path) > length && strncmp(path, workingDirectory, length) == 0 &&
#endif
        (path[length] == '/' || path[length] == '\\')) {
      storedPath = path + length + 1;
    }
  }
  strncpy(sample->path, storedPath, sizeof(sample->path) - 1);
  sample->path[sizeof(sample->path) - 1] = 0;
}

static float envelopeTime(uint8_t value) {
  float normalized = value / 255.0f;
  return normalized * normalized * 5.0f;
}

void SampleVoice::init(float outputSampleRate) {
  sample_ = nullptr;
  outputSampleRate_ = outputSampleRate;
  position_ = 0.0;
  step_ = 1.0;
  stepConfigured_ = false;
  direction_ = 1;
  reverse_ = false;
  loopMode_ = 0;
  timeStretch_ = 1.0f;
  granular_ = false;
  grainExhausted_ = false;
  startFrame_ = 0;
  endFrame_ = 0;
  active_ = false;
  lastOutput_[0] = lastOutput_[1] = 0.0f;
  rampFrom_[0] = rampFrom_[1] = 0.0f;
  rampRemaining_ = 0;
  rampFrames_ = outputSampleRate > 500.0f ? (uint32_t)(outputSampleRate * 0.002f) : 1;
  tailFrom_[0] = tailFrom_[1] = 0.0f;
  transitionFrames_ = 0;
  transitionPending_ = false;
  grainSize_ = (uint32_t)(outputSampleRate_ * 0.040f);
  grainHop_ = grainSize_ / 2;
  grainWindowScale_ = kGrainWindowSegments / (float)(grainSize_ > 1 ? grainSize_ - 1 : 1);
  // 3 ms de-click tail, at least 2 frames so the linear weight never
  // divides by zero.
  transitionLength_ = outputSampleRate > 500.0f ? (uint32_t)(outputSampleRate * 0.003f) : 2;
  if (transitionLength_ < 2) transitionLength_ = 2;
  useStretch_ = false;
#if defined(PORTMASTER_BUILD) || defined(ANDROID_BUILD) || defined(WEB_BUILD)
  stretch_.init(outputSampleRate_, true);
#else
  stretch_.init(outputSampleRate_, false);
#endif
  post_.init(outputSampleRate_);
}

uint8_t sampleNormalizeSlice(uint8_t slice) {
  // Accept any count 1..64: EQUAL/AUTO use power-of-2 counts, but LAZY
  // slices are hand-placed and may use any count.
  if (slice >= 1 && slice <= 64) return slice;
  return 0;
}

uint8_t sampleEncodeSlice(SliceMode mode, uint8_t count) {
  if (mode == sliceModeOff) return 0;
  if (count < 1) count = 1;
  if (count > 64) count = 64;
  switch (mode) {
    case sliceModeEqual: return (uint8_t)(0 + count);
    case sliceModeAuto: return (uint8_t)(64 + count);
    case sliceModeLazy: return (uint8_t)(128 + count);
    default: return 0;
  }
}

SliceMode sampleDecodeSliceMode(uint8_t slice) {
  if (slice == 0) return sliceModeOff;
  if (slice <= 64) return sliceModeEqual;
  if (slice <= 128) return sliceModeAuto;
  if (slice <= 192) return sliceModeLazy;
  return sliceModeOff; // 193..255 reserved
}

uint8_t sampleDecodeSliceCount(uint8_t slice) {
  switch (sampleDecodeSliceMode(slice)) {
    case sliceModeEqual: return slice;
    case sliceModeAuto: return (uint8_t)(slice - 64);
    case sliceModeLazy: return (uint8_t)(slice - 128);
    default: return 0;
  }
}

uint8_t sampleNormalizeSliceEx(uint8_t slice) {
  if (slice <= 192) return slice;
  return 0;
}

int sampleActsAsSliced(const InstrumentSample* sample) {
  if (!sample) return 0;
  const SliceMode mode = sampleDecodeSliceMode(sample->slice);
  return mode != sliceModeOff;
}

// --- Slice bounds editing (Phase 1, universal editing model) -------------

uint8_t sampleSliceBoundCount(const InstrumentSample* sample) {
  if (!sample) return 0;
  if (sampleDecodeSliceMode(sample->slice) == sliceModeOff) return 0;
  return sampleDecodeSliceCount(sample->slice);
}

// Loop region in frames shared by the bounds helpers: swaps inverted
// markers and falls back to the whole sample for an empty region (same
// rules as SampleVoice::configure).
static void sampleSliceLoopRegion(const InstrumentSample* sample, uint8_t start, uint8_t end,
                                  uint32_t* loopStart, uint32_t* loopEnd) {
  uint32_t s = sampleMarkerToStartFrame(sample->frameCount, start);
  uint32_t e = sampleMarkerToEndFrame(sample->frameCount, end);
  if (s > e) {
    uint32_t swap = s;
    s = e;
    e = swap + 1;
  }
  if (e <= s) e = sample->frameCount;
  *loopStart = s;
  *loopEnd = e;
}

uint8_t sampleSliceInitEven(InstrumentSample* sample, SliceMode mode, uint8_t count) {
  if (!sample) return 0;
  if (count < 1) count = 1;
  if (count > PROJECT_SAMPLE_MAX_SLICES) count = PROJECT_SAMPLE_MAX_SLICES;
  uint32_t loopStart = 0;
  uint32_t loopEnd = sample->frameCount;
  if (sample->frameCount > 0) {
    sampleSliceLoopRegion(sample, sample->start, sample->end, &loopStart, &loopEnd);
  }
  const uint32_t loopLength = loopEnd > loopStart ? loopEnd - loopStart : 0;
  memset(sample->sliceBounds, 0, sizeof(sample->sliceBounds));
  for (uint8_t i = 0; i < count; ++i) {
    sample->sliceBounds[i] = loopStart + (uint32_t)((uint64_t)loopLength * i / count);
  }
  sample->slice = sampleEncodeSlice(mode, count);
  return count;
}

uint8_t sampleSliceInitLazy(InstrumentSample* sample) {
  if (!sample) return 0;
  memset(sample->sliceBounds, 0, sizeof(sample->sliceBounds));
  sample->slice = sampleEncodeSlice(sliceModeLazy, 1);
  return 1;
}

int sampleSliceSplit(InstrumentSample* sample, uint8_t index) {
  if (!sample) return -1;
  const uint8_t count = sampleSliceBoundCount(sample);
  if (count == 0 || index >= count) return -1;
  if (count >= PROJECT_SAMPLE_MAX_SLICES) return -1;
  // The last slice ends at the loop end marker; use it as the right edge
  // when splitting the final slice.
  uint32_t loopEnd = sample->frameCount;
  if (sample->frameCount > 0) {
    uint32_t loopStart = 0;
    sampleSliceLoopRegion(sample, sample->start, sample->end, &loopStart, &loopEnd);
  }
  const uint32_t left = sample->sliceBounds[index];
  const uint32_t right = index + 1 < count ? sample->sliceBounds[index + 1] : loopEnd;
  if (right <= left + 1) return -1; // nothing to split
  const uint32_t mid = left + (right - left) / 2;
  for (int i = count; i > (int)index + 1; --i) {
    sample->sliceBounds[i] = sample->sliceBounds[i - 1];
  }
  sample->sliceBounds[index + 1] = mid;
  sample->slice = sampleEncodeSlice(sampleDecodeSliceMode(sample->slice), (uint8_t)(count + 1));
  return index + 1;
}

int sampleSliceDelete(InstrumentSample* sample, uint8_t index) {
  if (!sample) return -1;
  const uint8_t count = sampleSliceBoundCount(sample);
  if (count == 0 || index >= count) return -1;
  if (count == 1) {
    // Deleting the last slice turns slicing off; keep the bounds in memory
    // so toggling back to a mode can restore them (plan §4.2 task 2).
    sample->slice = 0;
    return -1;
  }
  for (uint8_t i = index; i < count - 1; ++i) {
    sample->sliceBounds[i] = sample->sliceBounds[i + 1];
  }
  sample->sliceBounds[count - 1] = 0;
  sample->slice = sampleEncodeSlice(sampleDecodeSliceMode(sample->slice), (uint8_t)(count - 1));
  return index > 0 ? index - 1 : 0;
}

int sampleSliceInsertAtFrame(InstrumentSample* sample, uint32_t frame) {
  if (!sample) return -1;
  const uint8_t count = sampleSliceBoundCount(sample);
  if (count == 0 || count >= PROJECT_SAMPLE_MAX_SLICES) return -1;
  uint32_t loopStart = 0;
  uint32_t loopEnd = sample->frameCount;
  if (sample->frameCount > 0) {
    sampleSliceLoopRegion(sample, sample->start, sample->end, &loopStart, &loopEnd);
  }
  if (frame < loopStart || frame >= loopEnd) return -1;
  // Find the insertion point (bounds are kept sorted ascending) and reject
  // frames that duplicate an existing bound.
  uint8_t insertAt = count;
  for (uint8_t i = 0; i < count; ++i) {
    if (sample->sliceBounds[i] == frame) return -1;
    if (sample->sliceBounds[i] > frame) {
      insertAt = i;
      break;
    }
  }
  for (int i = count; i > (int)insertAt; --i) {
    sample->sliceBounds[i] = sample->sliceBounds[i - 1];
  }
  sample->sliceBounds[insertAt] = frame;
  sample->slice = sampleEncodeSlice(sampleDecodeSliceMode(sample->slice), (uint8_t)(count + 1));
  return insertAt;
}

int sampleSliceInsertAtFrameGapped(InstrumentSample* sample, uint32_t frame,
                                   uint32_t minGapFrames) {
  if (!sample) return -1;
  const uint8_t count = sampleSliceBoundCount(sample);
  if (count == 0 || count >= PROJECT_SAMPLE_MAX_SLICES) return -1;
  uint32_t loopStart = 0;
  uint32_t loopEnd = sample->frameCount;
  if (sample->frameCount > 0) {
    sampleSliceLoopRegion(sample, sample->start, sample->end, &loopStart, &loopEnd);
  }
  if (frame < loopStart || frame >= loopEnd) return -1;
  // Reject frames too close to an existing bound (or to the loop start, so
  // the first slice never collapses to nothing).
  if (frame - loopStart < minGapFrames) return -1;
  for (uint8_t i = 0; i < count; ++i) {
    const uint32_t bound = sample->sliceBounds[i];
    if (frame > bound ? frame - bound < minGapFrames : bound - frame < minGapFrames) {
      return -1;
    }
  }
  return sampleSliceInsertAtFrame(sample, frame);
}

int32_t sampleSliceNudge(InstrumentSample* sample, uint8_t index, int32_t delta) {
  if (!sample) return -1;
  const uint8_t count = sampleSliceBoundCount(sample);
  if (count == 0 || index >= count) return -1;
  uint32_t loopEnd = sample->frameCount;
  if (sample->frameCount > 0) {
    uint32_t loopStart = 0;
    sampleSliceLoopRegion(sample, sample->start, sample->end, &loopStart, &loopEnd);
  }
  const uint32_t left = index > 0 ? sample->sliceBounds[index - 1] : 0;
  const uint32_t right = index + 1 < count ? sample->sliceBounds[index + 1] : loopEnd;
  int64_t next = (int64_t)sample->sliceBounds[index] + delta;
  if (next < (int64_t)left) next = left;
  if (next > (int64_t)right) next = right;
  if (next == (int64_t)sample->sliceBounds[index]) return -1;
  sample->sliceBounds[index] = (uint32_t)next;
  return (int32_t)next;
}

int32_t sampleSliceStartFrame(const InstrumentSample* sample, uint8_t index,
                              uint8_t start, uint8_t end) {
  if (!sample) return -1;
  const uint8_t count = sampleSliceBoundCount(sample);
  if (count == 0 || index >= count) return -1;
  // Populated bounds win; legacy samples (all bounds zero) fall back to the
  // even division of the loop region.
  if (sample->sliceBounds[0] != 0 || (count > 1 && sample->sliceBounds[1] != 0)) {
    return (int32_t)sample->sliceBounds[index];
  }
  uint32_t loopStart = 0;
  uint32_t loopEnd = sample->frameCount;
  if (sample->frameCount > 0) {
    sampleSliceLoopRegion(sample, start, end, &loopStart, &loopEnd);
  }
  const uint32_t loopLength = loopEnd > loopStart ? loopEnd - loopStart : 0;
  return (int32_t)(loopStart + (uint32_t)((uint64_t)loopLength * index / count));
}

void sampleSliceFrames(uint32_t frameCount, uint8_t sliceCount, uint8_t sliceIndex,
                       uint32_t* startFrame, uint32_t* endFrame) {
  if (!startFrame || !endFrame) return;
  if (frameCount == 0 || sliceCount == 0) {
    *startFrame = 0;
    *endFrame = frameCount;
    return;
  }
  if (sliceIndex >= sliceCount) sliceIndex = sliceCount - 1;
  *startFrame = (uint32_t)((uint64_t)sliceIndex * frameCount / sliceCount);
  *endFrame = (uint32_t)((uint64_t)(sliceIndex + 1) * frameCount / sliceCount);
  if (*endFrame <= *startFrame) *endFrame = *startFrame + 1;
  if (*endFrame > frameCount) *endFrame = frameCount;
}

void SampleVoice::configure(const InstrumentSample* sample, float pitchCents,
                            float gain, float speedPercent, uint8_t start, uint8_t end, uint8_t loopMode,
                            uint16_t cutoffHz, uint8_t resonance, int attack, int decay,
                            int sustain, int release, int envelopeShape, uint8_t sliceCount,
                            uint8_t sliceIndex, uint8_t stretchMode, float tickRateHz,
                            uint8_t speedAlgorithm, uint8_t forceReverse, uint8_t loopStart,
                            uint8_t xfade) {
  sample_ = sample;
  post_.setGain(gain);
  if (!sample_ || !sample_->data || sample_->frameCount == 0) return;

  // Stretch mode bypasses the granular speedPercent path entirely: the
  // stretcher applies pitch via transpose and drives its own source cursor.
  useStretch_ = sliceCount == 0 &&
    (stretchMode != 0 || (speedAlgorithm == 1 && speedPercent != 0));
  if (useStretch_) {
    // The stretcher derives reverse playback from the marker order; swap
    // the markers when SPL 01 forces reverse on an ascending window.
    uint8_t stretchStart = start;
    uint8_t stretchEnd = end;
    if (forceReverse && start <= end) {
      stretchStart = end;
      stretchEnd = start;
    }
    stretch_.configure(sample, stretchMode, speedPercent, tickRateHz, pitchCents / 100.0f, stretchStart, stretchEnd, loopMode, loopStart);
  }

  uint32_t startFrame;
  uint32_t endFrame;
  // Phase 1: sliceCount arrives already decoded from the sentinel by the
  // caller. Samples with populated sliceBounds play their stored boundaries
  // (manual edits, AUTO detection); legacy samples with empty bounds keep
  // the even-division fallback.
  sliceCount = sampleNormalizeSlice(sliceCount);
  if (sliceCount) {
    // When slicing is enabled, divide the LOOP REGION (start to end) into slices
    // This ensures slices follow the start/end markers
    uint32_t loopStartFrame = sampleMarkerToStartFrame(sample_->frameCount, start);
    uint32_t loopEndFrame = sampleMarkerToEndFrame(sample_->frameCount, end);
    if (loopStartFrame > loopEndFrame) {
      uint32_t swap = loopStartFrame;
      loopStartFrame = loopEndFrame;
      loopEndFrame = swap + 1;
    }
    uint32_t loopLength = loopEndFrame > loopStartFrame ? loopEndFrame - loopStartFrame : sample_->frameCount;

    const int boundsPopulated = sample_->sliceBounds[0] != 0 ||
      (sliceCount > 1 && sample_->sliceBounds[1] != 0);
    if (boundsPopulated && sliceIndex < sliceCount) {
      // Stored boundaries: this slice starts at its bound and ends at the
      // next bound (the loop end for the last slice).
      startFrame_ = sample_->sliceBounds[sliceIndex];
      endFrame_ = sliceIndex + 1 < sliceCount ? sample_->sliceBounds[sliceIndex + 1]
                                              : loopEndFrame;
      reverse_ = forceReverse != 0;
    } else {
      uint32_t sliceStart, sliceEnd;
      sampleSliceFrames(loopLength, sliceCount, sliceIndex, &sliceStart, &sliceEnd);

      // Map slice to absolute frame positions within the loop region
      startFrame_ = loopStartFrame + sliceStart;
      endFrame_ = loopStartFrame + sliceEnd;
      reverse_ = forceReverse != 0;
    }
  } else {
    startFrame = sampleMarkerToStartFrame(sample_->frameCount, start);
    endFrame = sampleMarkerToEndFrame(sample_->frameCount, end);
    // SPL 01 forces reverse regardless of the marker order; the legacy
    // Start > End marker convention still applies when not forced. The
    // window is stored ascending either way - reverse playback walks it
    // from the high end down (see noteOn).
    reverse_ = forceReverse != 0 || start > end;
    if (startFrame > endFrame) {
      uint32_t swap = startFrame;
      startFrame = endFrame;
      endFrame = swap;
    }
    startFrame_ = startFrame;
    endFrame_ = endFrame;
  }
  if (endFrame_ <= startFrame_) endFrame_ = startFrame_ + 1;
  if (endFrame_ > sample_->frameCount) endFrame_ = sample_->frameCount;
  if (!kCacheConfigurations || !stepConfigured_ || stepSampleRate_ != sample_->sampleRate ||
      stepPitchCents_ != pitchCents) {
    step_ = (sample_->sampleRate / outputSampleRate_) * pow(2.0, pitchCents / 1200.0);
    stepSampleRate_ = sample_->sampleRate;
    stepPitchCents_ = pitchCents;
    stepConfigured_ = true;
  }
  timeStretch_ = speedPercent / 100.0f;
  granular_ = fabsf(timeStretch_ - 1.0f) > 0.001f;
  if (!kCacheConfigurations) {
    grainSize_ = (uint32_t)(outputSampleRate_ * 0.040f);
    grainHop_ = grainSize_ / 2;
  }
  // Instrument loop modes: 0 off, 1 loop, 2 loop with X-fade, 3 ping-pong,
  // 4 ping-pong with X-fade. The X-fade flag comes from the mode itself;
  // the explicit xfade parameter stays for the SPL lane FX path, which can
  // turn the crossfade on for modes 1/3.
  loopMode_ = loopMode > 4 ? 0 : loopMode;
  bool xfadeOn = xfade != 0 || loopMode_ == 2 || loopMode_ == 4;
  // Loop wrap point: the LOOP START marker when a loop mode is active, clamped
  // inside the playback region (Region START <= LOOP START < Region END). With
  // no loop the marker is inert and startFrame_ keeps the old behavior
  // bit-identical. Region edits that move the markers re-clamp loopStart in
  // the sample editor. Placed after the loopMode_ assignment so the wrap
  // point follows the loop mode being configured, not the previous one.
  if (loopMode_ != 0) {
    loopStartFrame_ = sampleMarkerToStartFrame(sample_->frameCount, loopStart);
    if (loopStartFrame_ < startFrame_) loopStartFrame_ = startFrame_;
    if (loopStartFrame_ >= endFrame_) loopStartFrame_ = endFrame_ - 1;
  } else {
    loopStartFrame_ = startFrame_;
  }
  // X-fade window: 25% of the loop window (the wrap span), in source
  // frames. SPL 04/05 turn the crossfade on; without them the engine stays
  // disabled and the plain path is bit-identical to the pre-X-fade build.
  // A window shorter than one frame cannot fade - the hard wrap stays.
  // configure() runs every tick, so only reconfigure when the window
  // actually changes: an unconditional configure() would reset an in-flight
  // fade at the tick boundary.
  uint32_t fadeLen = 0;
  if (xfadeOn && loopMode_ != 0) {
    const uint32_t loopLength = endFrame_ - loopStartFrame_;
    fadeLen = loopLength / 4;
    if (fadeLen < 1) fadeLen = 0;
  }
  if (fadeLen != xfade_.length()) xfade_.configure(fadeLen);
  post_.setFilter(sample_->filterEnabled != 0, sample_->filterCharacter, sample_->filterMode,
                  sample_->filterSlope24dB != 0, cutoffHz, resonance / 255.0f, sample_->filterColor);
  post_.setEnvelope(true, envelopeTime(attack < 0 ? sample_->attack : attack),
                    envelopeTime(decay < 0 ? sample_->decay : decay),
                    (sustain < 0 ? sample_->sustain : sustain) / 255.0f,
                    envelopeTime(release < 0 ? sample_->release : release),
                    envelopeShape < 0 ? sample_->envelopeShape : envelopeShape);
}

void SampleVoice::noteOn() {
  if (!sample_ || !sample_->data || endFrame_ <= startFrame_) return;
  for (int channel = 0; channel < 2; ++channel)
    rampFrom_[channel] =
        (active_ || transitionFrames_ || transitionPending_) ? lastOutput_[channel] : 0.0f;
  rampRemaining_ = rampFrames_;
  // A new note must not resume a fade armed for the previous one: the
  // output ramp above already bridges from the last rendered output.
  transitionPending_ = false;
  transitionFrames_ = 0;
  post_.kill(); // Restart sample attack; the output ramp bridges the previous waveform.
  if (useStretch_) {
    // A new note always restarts the stretched playback from the top of the
    // source window: tracks are monophonic, so a retrigger must kill the
    // previous playhead and every note keeps its full stretch length.
    // (Stretch enabled mid-note WITHOUT a retrigger lazy-primes in render().)
    stretch_.noteOn();
    active_ = true;
    post_.noteOn(true);
    return;
  }
  // A new note must not resume a fade armed for the previous one.
  xfade_.reset();
  position_ = reverse_ ? (double)endFrame_ - 1.0 : startFrame_;
  direction_ = reverse_ ? -1 : 1;
  grainExhausted_ = false;
  grainPosition_[0] = reverse_ ? endFrame_ - 1 : startFrame_;
  grainPosition_[1] = grainPosition_[0] + direction_ * step_ * grainHop_ * timeStretch_;
  grainAge_[0] = grainHop_;
  grainAge_[1] = 0;
  nextGrainPosition_ = grainPosition_[1] + direction_ * step_ * grainHop_ * timeStretch_;
  active_ = true;
  post_.noteOn(true);
}

float SampleVoice::sampleAt(double position, int channel) const {
  uint32_t frame = (uint32_t)position;
  // Direction-independent interpolation: the fractional part always
  // interpolates toward frame + 1. Mirroring the fraction toward frame - 1
  // for descending reads zigzags around every integer frame and buzzes on
  // low-rate samples (step < 1); the stretch processor reads this way for
  // the same reason.
  uint32_t next = frame + 1 < endFrame_ ? frame + 1 : frame;
  int sourceChannel = sample_->channels == 1 ? 0 : channel;
  float a = sample_->data[frame * sample_->channels + sourceChannel] / 32768.0f;
  float b = sample_->data[next * sample_->channels + sourceChannel] / 32768.0f;
  return a + (b - a) * (float)(position - frame);
}

float SampleVoice::grainSampleAt(double position, int channel) const {
  // With a loop mode active the granular fold uses the LOOP START marker as
  // the lower bound; without a loop it keeps the region start.
  const double first = loopMode_ != 0 ? loopStartFrame_ : startFrame_;
  const double length = loopMode_ != 0 ? endFrame_ - loopStartFrame_
                                       : endFrame_ - startFrame_;
  if (loopMode_ == 1 || loopMode_ == 2) {
    if (position >= startFrame_ && position < endFrame_) {
      // Inside the region: no fold, the first pass plays through.
    } else {
      position = fmod(position - first, length);
      if (position < 0.0) position += length;
      position += first;
    }
  } else if (loopMode_ == 3 || loopMode_ == 4) {
    if (position >= startFrame_ && position < endFrame_) {
      // Inside the region: no fold, the first pass plays through.
    } else {
      double span = length > 1.0 ? length - 1.0 : 1.0;
      double period = span * 2.0;
      position = fmod(position - first, period);
      if (position < 0.0) position += period;
      position = first + (position <= span ? position : period - position);
    }
  } else if (position < first || position >= endFrame_) {
    return 0.0f;
  }
  // Same direction-independent interpolation as sampleAt: mirroring the
  // fraction for descending grains buzzes on low-rate material.
  uint32_t frame = (uint32_t)position;
  uint32_t next = frame + 1 < endFrame_ ? frame + 1 : frame;
  int sourceChannel = sample_->channels == 1 ? 0 : channel;
  float a = sample_->data[frame * sample_->channels + sourceChannel] / 32768.0f;
  float b = sample_->data[next * sample_->channels + sourceChannel] / 32768.0f;
  return a + (b - a) * (float)(position - frame);
}

double SampleVoice::seamDistance() const {
  // Source-frame distance from the playhead to the next seam, in the
  // direction of travel. The seam is where advancePosition would fold:
  // forward passes wrap at the region end, descending passes at the region
  // start, and a descending ping-pong pass bounces at the loop start
  // marker. The distance is in SOURCE frames (not step-scaled) so the fade
  // window covers the same stretch of material regardless of playback
  // speed.
  if ((loopMode_ == 3 || loopMode_ == 4) && direction_ < 0) {
    return position_ - loopStartFrame_;
  }
  if (direction_ < 0) return position_ - startFrame_;
  return endFrame_ - position_;
}

void SampleVoice::wrap() {
  // The loop wraps between the LOOP START marker and the region end.
  double first = loopStartFrame_;
  double last = endFrame_ - 1.0;
  if (loopMode_ == 1 || loopMode_ == 2) {
    double length = endFrame_ - loopStartFrame_;
    while (position_ >= endFrame_) position_ -= length;
    while (position_ < loopStartFrame_) position_ += length;
  } else if (position_ > last) {
    position_ = last - (position_ - last);
    direction_ = -1;
  } else {
    position_ = first + (first - position_);
    direction_ = 1;
  }
}

bool SampleVoice::advancePosition() {
  position_ += step_ * direction_;
  // A descending ping-pong pass bounces at the loop start marker; every
  // other path keeps the region bounds here and folds below. The first pass
  // still starts at the region start (see noteOn), so ascending playback may
  // travel the region below the marker before entering the loop window.
  if ((loopMode_ == 3 || loopMode_ == 4) && direction_ < 0) {
    if (position_ >= loopStartFrame_ && position_ < endFrame_) return true;
  } else if (position_ >= startFrame_ && position_ < endFrame_) {
    return true;
  }
  if (loopMode_ == 0) return false;
  wrap();
  return true;
}

void SampleVoice::noteOff() {
  if (active_) post_.noteOff();
}

void SampleVoice::kill() {
  // Hard cuts click: arm the same short fade the retrigger uses, so the
  // voice keeps rendering a decaying tail from its last output. The
  // transition state is intentionally NOT cleared here - stopImmediately()
  // does that when the transport needs an immediate stop.
  if (active_ && (lastOutput_[0] != 0.0f || lastOutput_[1] != 0.0f)) transitionPending_ = true;
  active_ = false;
  rampRemaining_ = 0;
  stretch_.reset();
  post_.kill();
}

void SampleVoice::stopImmediately() {
  kill();
  lastOutput_[0] = lastOutput_[1] = 0.0f;
  transitionPending_ = false;
  transitionFrames_ = 0;
}

void SampleVoice::finishFrame(float* stereo) {
  if (rampRemaining_) {
    float blend = (float)(rampFrames_ - rampRemaining_ + 1) / rampFrames_;
    for (int channel = 0; channel < 2; ++channel)
      stereo[channel] = rampFrom_[channel] + (stereo[channel] - rampFrom_[channel]) * blend;
    --rampRemaining_;
  }
  lastOutput_[0] = stereo[0];
  lastOutput_[1] = stereo[1];
}

void SampleVoice::renderTailFrame(float* frame) {
  // Linear fade from the output captured at the cut: the first tail frame
  // repeats the cut output (weight 1.0, continuous with lastOutput_) and
  // the last one is silence.
  const float weight = float(transitionFrames_ - 1) / float(transitionLength_ - 1);
  frame[0] = tailFrom_[0] * weight;
  frame[1] = tailFrom_[1] * weight;
  lastOutput_[0] = frame[0];
  lastOutput_[1] = frame[1];
  --transitionFrames_;
}

template <bool Filter, bool UnityEnvelope>
size_t SampleVoice::renderPlain(float* output, size_t frames) {
  size_t rendered = 0;
  const bool mono = sample_->channels == 1;
  for (size_t i = 0; i < frames; ++i) {
    rendered = i;
    if constexpr (!UnityEnvelope) {
      if (!post_.envelopeActive()) { kill(); break; }
    }
    output[i * 2] = sampleAt(position_, 0);
    output[i * 2 + 1] = mono ? output[i * 2] : sampleAt(position_, 1);
    post_.processStereo<Filter, UnityEnvelope>(output + i * 2);
    finishFrame(output + i * 2);
    if (!advancePosition()) { kill(); break; }
    if constexpr (!UnityEnvelope) {
      if (!post_.envelopeActive()) { kill(); break; }
    }
  }
  return rendered;
}

void SampleVoice::render(float* output, size_t frames) {
  memset(output, 0, frames * 2 * sizeof(float));
  if (!sample_ || !sample_->data) return;

  // Tail-only path: the voice was killed (or stopped) but a de-click fade
  // is still pending. Convert the pending arm into a fade from the last
  // rendered output down to silence - no sample reads, no envelope.
  if (!active_) {
    if (!transitionPending_ && !transitionFrames_) return;
    if (transitionPending_) {
      tailFrom_[0] = lastOutput_[0];
      tailFrom_[1] = lastOutput_[1];
      transitionFrames_ = (tailFrom_[0] != 0.0f || tailFrom_[1] != 0.0f)
                              ? transitionLength_
                              : 0;
      transitionPending_ = false;
    }
    for (size_t i = 0; i < frames && transitionFrames_; i++) {
      renderTailFrame(output + i * 2);
    }
    return;
  }

  if (useStretch_) {
    // The stretch processor owns the read pointer and applies its own
    // windowing; the loop X-fade is bypassed for this voice entirely.
    // Stretch enabled mid-note (per-tick configure, no new noteOn): prime now.
    if (!stretch_.primed()) stretch_.noteOn();
    if (!stretch_.process(output, frames)) { kill(); return; }
    // One-shot material: when the stretcher has drained its tail the note is
    // over, matching the plain path's behavior on source exhaustion.
    const bool stretchDone = !stretch_.active();
    size_t rendered = frames;
    for (size_t i = 0; i < frames; i++) {
      if (!post_.envelopeActive()) { kill(); rendered = i; break; }
      post_.processStereo(output + i * 2);
      finishFrame(output + i * 2);
    }
    // The stretcher filled the whole buffer with raw audio before the
    // envelope pass; zero whatever the envelope pass did not reach so a
    // mid-buffer kill cannot leak un-enveloped material. A kill here arms
    // the de-click tail, which continues in the buffer from the kill frame
    // BEFORE the memset - the tail must not be erased by the zeroing.
    if (rendered < frames) {
      size_t tailEnd = rendered;
      if (transitionPending_) {
        tailFrom_[0] = lastOutput_[0];
        tailFrom_[1] = lastOutput_[1];
        transitionFrames_ = (tailFrom_[0] != 0.0f || tailFrom_[1] != 0.0f)
                                ? transitionLength_
                                : 0;
        transitionPending_ = false;
      }
      for (size_t i = rendered; i < frames && transitionFrames_; i++) {
        renderTailFrame(output + i * 2);
        tailEnd = i + 1;
      }
      memset(output + tailEnd * 2, 0, (frames - tailEnd) * 2 * sizeof(float));
    } else if (stretchDone) {
      kill();
    }
    if (!post_.envelopeActive()) kill();
    return;
  }

  size_t loopRendered = 0;
  const bool monoSource = sample_->channels == 1;
  if (!granular_ && !xfade_.enabled() && !xfade_.active()) {
    if (post_.filterActive()) {
      loopRendered = post_.unityEnvelope() ? renderPlain<true, true>(output, frames)
                                          : renderPlain<true, false>(output, frames);
    } else {
      loopRendered = post_.unityEnvelope() ? renderPlain<false, true>(output, frames)
                                          : renderPlain<false, false>(output, frames);
    }
  } else for (size_t i = 0; i < frames; i++) {
    loopRendered = i;
    if (!post_.envelopeActive()) { kill(); break; }
    if (granular_) {
      // The granular path windows its own grains; the loop X-fade is not
      // applied here (its windowing already softens the wrap).
      for (int grain = 0; grain < 2; ++grain) {
        if (grainAge_[grain] >= grainSize_) {
          grainPosition_[grain] = nextGrainPosition_;
          nextGrainPosition_ += direction_ * step_ * grainHop_ * timeStretch_;
          grainAge_[grain] = 0;
          if (loopMode_ == 0 && (reverse_
            ? nextGrainPosition_ <= startFrame_
            : nextGrainPosition_ >= endFrame_)) grainExhausted_ = true;
        }
      }
      float windows[2];
      for (int grain = 0; grain < 2; ++grain) {
        windows[grain] = grainWindowAt(grainAge_[grain], grainWindowScale_);
      }
      const int channels = monoSource ? 1 : 2;
      for (int channel = 0; channel < channels; ++channel) {
        float value = 0.0f;
        for (int grain = 0; grain < 2; ++grain) {
          value += grainSampleAt(grainPosition_[grain] + direction_ * step_ * grainAge_[grain], channel) * windows[grain];
        }
        output[i * 2 + channel] = value;
      }
      if (monoSource) output[i * 2 + 1] = output[i * 2];
      post_.processStereo(output + i * 2);
      finishFrame(output + i * 2);
      grainAge_[0]++;
      grainAge_[1]++;
      double head0 = grainPosition_[0] + direction_ * step_ * grainAge_[0];
      double head1 = grainPosition_[1] + direction_ * step_ * grainAge_[1];
      if (grainExhausted_ && loopMode_ == 0 &&
          (reverse_ ? head0 <= startFrame_ && head1 <= startFrame_
                    : head0 >= endFrame_ && head1 >= endFrame_)) { kill(); break; }
    } else if (xfade_.active()) {
      // Inside the fade window: 2 lookups per channel (outgoing + incoming
      // pass), mixed with the equal-power gains. The outgoing pointer keeps
      // stepping across the seam; the incoming pointer steps from the wrap
      // target. When the fade completes the incoming pointer becomes the
      // main playhead - the handover sample is the pure incoming read, so
      // the plain path resumes without a step.
      if (monoSource) {
        const float sample = xfade_.sample(
          [this](double pos, int ch) { return sampleAt(pos, ch); }, 0);
        output[i * 2] = output[i * 2 + 1] = sample;
      } else {
        for (int channel = 0; channel < 2; channel++) {
          output[i * 2 + channel] =
            xfade_.sample([this](double pos, int ch) { return sampleAt(pos, ch); }, channel);
        }
      }
      post_.processStereo(output + i * 2);
      finishFrame(output + i * 2);
      if (!xfade_.advance(step_)) {
        xfade_.takeIncoming(&position_, &direction_);
      }
    } else if (xfade_.enabled() &&
               (loopMode_ == 3 || loopMode_ == 4 || direction_ > 0) &&
               seamDistance() <= (double)xfade_.length()) {
      // Playhead entered the fade window: arm the crossfade. The outgoing
      // pass keeps its natural trajectory to the seam (it is NOT folded
      // here - sampleAt clamps interpolation at the region bounds, which is
      // the same material the fold would read through). The incoming pass
      // is phase-aligned with the outgoing: at mix index i the outgoing
      // reads seam - fadeLen + i while the incoming reads wrapTarget + i *
      // inDir, so the handover at the seam lands exactly on the position
      // the plain path would have produced - the fade removes the
      // discontinuity without shifting the loop.
      //
      // The arm iteration itself renders the mix at the initial phase,
      // which is (almost) the pure outgoing read: identical to the plain
      // path's sample, so no frame is dropped or duplicated at the window
      // edge. Descending forward loops (legacy Start > End markers) are
      // excluded: their wrap target sits at the region end, and the
      // phase-aligned incoming pass would read past the sample data.
      // Modes 3/4 arm through the same branch: the arm condition keys on
      // the wrap geometry (ping-pong or forward travel), not the mode
      // number, so the X-fade variants reuse the plain modes' math.
      const double fadeLen = (double)xfade_.length();
      const double remaining = seamDistance();
      const double phase = fadeLen - remaining;
      double incomingPos;
      int incomingDir;
      if (loopMode_ == 1 || loopMode_ == 2) {
        // Forward wrap: incoming restarts at the loop start marker.
        incomingPos = loopStartFrame_ + phase;
        incomingDir = 1;
      } else if (direction_ > 0) {
        // Ping-pong turn at the region end: incoming reads backwards from
        // the last frame, mirroring the fold position_ = last - overshoot.
        incomingPos = endFrame_ - 1.0 - phase;
        incomingDir = -1;
      } else {
        // Ping-pong turn at the loop start marker: incoming reads forwards
        // from the marker, mirroring position_ = first + (first - pos).
        incomingPos = loopStartFrame_ + phase;
        incomingDir = 1;
      }
      xfade_.arm(position_, incomingPos, direction_, incomingDir, phase);
      if (monoSource) {
        const float sample = xfade_.sample(
          [this](double pos, int ch) { return sampleAt(pos, ch); }, 0);
        output[i * 2] = output[i * 2 + 1] = sample;
      } else {
        for (int channel = 0; channel < 2; channel++) {
          output[i * 2 + channel] =
            xfade_.sample([this](double pos, int ch) { return sampleAt(pos, ch); }, channel);
        }
      }
      post_.processStereo(output + i * 2);
      finishFrame(output + i * 2);
      if (!xfade_.advance(step_)) {
        xfade_.takeIncoming(&position_, &direction_);
      }
    } else {
      output[i * 2] = sampleAt(position_, 0);
      output[i * 2 + 1] = monoSource ? output[i * 2] : sampleAt(position_, 1);
      post_.processStereo(output + i * 2);
      finishFrame(output + i * 2);
      if (!advancePosition()) { kill(); break; }
    }
    if (!post_.envelopeActive()) { kill(); break; }
  }
  // A kill inside the loop arms the de-click tail; continue it in this
  // buffer so the fade starts at the cut instead of after a zero gap.
  if (!active_ && (transitionPending_ || transitionFrames_)) {
    if (transitionPending_) {
      tailFrom_[0] = lastOutput_[0];
      tailFrom_[1] = lastOutput_[1];
      transitionFrames_ = (tailFrom_[0] != 0.0f || tailFrom_[1] != 0.0f)
                              ? transitionLength_
                              : 0;
      transitionPending_ = false;
    }
    for (size_t i = loopRendered; i < frames && transitionFrames_; i++) {
      renderTailFrame(output + i * 2);
    }
  }
}

static uint16_t readU16(FILE* file, bool* ok) {
  uint8_t bytes[2];
  if (fread(bytes, 1, 2, file) != 2) { *ok = false; return 0; }
  return (uint16_t)(bytes[0] | (bytes[1] << 8));
}

static uint32_t readU32(FILE* file, bool* ok) {
  uint8_t bytes[4];
  if (fread(bytes, 1, 4, file) != 4) { *ok = false; return 0; }
  return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
    ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

int sampleLoadWav16FileCues(FILE* file, const char* path, InstrumentSample* sample,
                            uint32_t* outCueFrames, uint8_t* outCueCount,
                            char* error, size_t errorSize) {
  if (outCueCount) *outCueCount = 0;
  if (!file) { snprintf(error, errorSize, "Cannot open WAV"); return 1; }
  char id[4];
  bool ok = fread(id, 1, 4, file) == 4 && !memcmp(id, "RIFF", 4);
  (void)readU32(file, &ok);
  ok = ok && fread(id, 1, 4, file) == 4 && !memcmp(id, "WAVE", 4);
  uint16_t format = 0, channels = 0, bits = 0;
  uint32_t sampleRate = 0, dataSize = 0;
  long dataOffset = 0;
  // Cue points from the `cue ` chunk (Phase 4): sample offsets of the slice
  // starts written by sampleSaveWav16WithCues. Only the first 64 are kept
  // (the slice cap); the rest are skipped.
  uint32_t cueFrames[PROJECT_SAMPLE_MAX_SLICES];
  uint8_t cueCount = 0;

  while (ok && fread(id, 1, 4, file) == 4) {
    uint32_t size = readU32(file, &ok);
    if (!ok) break;
    long nextChunk = ftell(file) + size + (size & 1);
    if (!memcmp(id, "fmt ", 4) && size >= 16) {
      format = readU16(file, &ok);
      channels = readU16(file, &ok);
      sampleRate = readU32(file, &ok);
      (void)readU32(file, &ok);
      (void)readU16(file, &ok);
      bits = readU16(file, &ok);
      if (format == 0xFFFE && size >= 40) {
        (void)readU16(file, &ok); // cbSize
        (void)readU16(file, &ok); // valid bits per sample; decode by container size
        (void)readU32(file, &ok); // channel mask
        const uint16_t subFormat = readU16(file, &ok);
        (void)readU16(file, &ok); // sub-format GUID bytes 2-3
        for (int i = 0; i < 12 && ok; ++i) {
          if (fgetc(file) == EOF) ok = false;
        }
        if (subFormat == 1) format = 1;
        else if (subFormat == 3) format = 3;
      }
    } else if (!memcmp(id, "data", 4)) {
      dataOffset = ftell(file);
      dataSize = size;
    } else if (!memcmp(id, "cue ", 4) && size >= 4) {
      const uint32_t numCues = readU32(file, &ok);
      // Each cue point record is 24 bytes: dwIdentifier, dwPosition,
      // fccChunk (4 bytes), dwChunkStart, dwBlockStart, dwSampleOffset.
      // Only dwSampleOffset (the last field) matters here.
      for (uint32_t i = 0; ok && i < numCues && i < 1024; ++i) {
        (void)readU32(file, &ok);  // cue id
        (void)readU32(file, &ok);  // position
        if (fread(id, 1, 4, file) != 4) ok = false;
        (void)readU32(file, &ok);  // chunk start
        (void)readU32(file, &ok);  // block start
        const uint32_t offset = readU32(file, &ok);
        if (ok && cueCount < PROJECT_SAMPLE_MAX_SLICES) {
          cueFrames[cueCount++] = offset;
        }
      }
    }
    if (fseek(file, nextChunk, SEEK_SET) != 0) ok = false;
  }

  if (!ok || (format != 1 && format != 3) || (format == 3 && bits != 32) ||
      (channels != 1 && channels != 2) ||
      (bits != 8 && bits != 16 && bits != 24 && bits != 32) || sampleRate < 1000 ||
      sampleRate > 192000 || !dataOffset) {
    snprintf(error, errorSize, "Need PCM8/16/24/32 or float32 mono/stereo WAV");
    return 1;
  }
  uint32_t bytesPerSample = bits / 8;
  uint32_t frames = dataSize / (channels * bytesPerSample);
  if (frames == 0 || dataSize > 64U * 1024U * 1024U) {
    snprintf(error, errorSize, "WAV empty or over 64 MB");
    return 1;
  }
  uint32_t sampleCount = frames * channels;
  int16_t* data = (int16_t*)malloc(sampleCount * sizeof(int16_t));
  if (!data || fseek(file, dataOffset, SEEK_SET) != 0) {
    free(data);
    snprintf(error, errorSize, "Cannot read WAV data");
    return 1;
  }
  if (bits == 16) {
    for (uint32_t i = 0; i < sampleCount && ok; ++i) {
      data[i] = (int16_t)readU16(file, &ok);
    }
  } else if (bits == 8) {
    for (uint32_t i = 0; i < sampleCount; i++) {
      int value = fgetc(file);
      if (value == EOF) { ok = false; break; }
      data[i] = (int16_t)((value - 128) << 8);
    }
  } else if (bits == 24) {
    // 24-bit: three little-endian bytes per sample, sign-extended and
    // scaled down to 16-bit (arithmetic shift keeps the full-scale range).
    for (uint32_t i = 0; i < sampleCount; i++) {
      uint8_t bytes[3];
      if (fread(bytes, 1, 3, file) != 3) { ok = false; break; }
      int32_t value = (int32_t)(bytes[0] | (bytes[1] << 8) | (bytes[2] << 16));
      if (value & 0x800000) value |= 0xFF000000;
      data[i] = (int16_t)(value >> 8);
    }
  } else if (format == 3) {
    // IEEE float WAV: scale and clamp the normalized signal to int16.
    for (uint32_t i = 0; i < sampleCount; i++) {
      uint32_t raw = readU32(file, &ok);
      if (!ok) break;
      float value;
      memcpy(&value, &raw, sizeof(value));
      if (!isfinite(value)) value = 0.0f;
      else if (value > 1.0f) value = 1.0f;
      else if (value < -1.0f) value = -1.0f;
      data[i] = (int16_t)(value * 32767.0f);
    }
  } else {
    // 32-bit signed PCM.
    for (uint32_t i = 0; i < sampleCount; i++) {
      uint32_t raw = readU32(file, &ok);
      if (!ok) break;
      int32_t value = (int32_t)raw;
      data[i] = (int16_t)(value >> 16);
    }
  }
  if (!ok) {
    free(data);
    snprintf(error, errorSize, "Cannot read WAV data");
    return 1;
  }
  free(sample->data);
  sample->data = data;
  sample->frameCount = frames;
  sample->sampleRate = sampleRate;
  sample->channels = (uint8_t)channels;
  sampleStorePath(path, sample);
  if (outCueFrames && outCueCount) {
    memcpy(outCueFrames, cueFrames, cueCount * sizeof(uint32_t));
    *outCueCount = cueCount;
  }
  error[0] = 0;
  return 0;
}

int sampleLoadWav16File(FILE* file, const char* path, InstrumentSample* sample,
                        char* error, size_t errorSize) {
  return sampleLoadWav16FileCues(file, path, sample, NULL, NULL, error, errorSize);
}

int sampleLoadWav16Cues(const char* path, InstrumentSample* sample,
                        uint32_t* outCueFrames, uint8_t* outCueCount,
                        char* error, size_t errorSize) {
  FILE* file = fopen(path, "rb");
  if (!file) { snprintf(error, errorSize, "Cannot open WAV"); return 1; }
  int result = sampleLoadWav16FileCues(file, path, sample, outCueFrames, outCueCount,
                                       error, errorSize);
  fclose(file);
  return result;
}

int sampleLoadWav16(const char* path, InstrumentSample* sample,
                    char* error, size_t errorSize) {
  return sampleLoadWav16Cues(path, sample, NULL, NULL, error, errorSize);
}

static void writeU16(FILE* file, uint16_t value, bool* ok) {
  uint8_t bytes[2] = { (uint8_t)(value & 0xFF), (uint8_t)(value >> 8) };
  if (fwrite(bytes, 1, 2, file) != 2) *ok = false;
}

static void writeU32(FILE* file, uint32_t value, bool* ok) {
  uint8_t bytes[4] = { (uint8_t)(value & 0xFF), (uint8_t)((value >> 8) & 0xFF),
                       (uint8_t)((value >> 16) & 0xFF), (uint8_t)(value >> 24) };
  if (fwrite(bytes, 1, 4, file) != 4) *ok = false;
}

int sampleSaveWav16WithCues(const InstrumentSample* sample, const char* path,
                            const uint32_t* cueFrames, uint8_t cueCount,
                            char* error, size_t errorSize) {
  if (!sample->data || sample->frameCount == 0) {
    snprintf(error, errorSize, "No sample to save");
    return 1;
  }
  if (strlen(path) > PROJECT_SAMPLE_PATH_LENGTH) {
    snprintf(error, errorSize, "Path too long");
    return 1;
  }
  // Written beside the original and renamed into place once it is on the
  // storage device, so a failed or interrupted save keeps the old WAV (see
  // fileCloseSynced).
#ifdef WEB_BUILD
  const char* writePath = path;
#else
  char tempPath[PROJECT_SAMPLE_PATH_LENGTH + 5];
  snprintf(tempPath, sizeof(tempPath), "%s.tmp", path);
  const char* writePath = tempPath;
#endif
  FILE* file = fopen(writePath, "wb");
  if (!file) {
    snprintf(error, errorSize, "Cannot create WAV");
    return 1;
  }

  const uint16_t channels = sample->channels >= 2 ? 2 : 1;
  const uint16_t bits = 16;
  const uint32_t dataBytes = (uint32_t)sample->frameCount * channels * 2;
  // `cue ` chunk: 4-byte count + 24 bytes per cue point (standard cue
  // record: id, position, "data" chunk id, chunk start, block start,
  // sample offset). Written between fmt and data.
  const uint8_t cues = cueFrames && cueCount ? cueCount : 0;
  const uint32_t cueChunkSize = cues ? 4 + 24u * cues : 0;
  bool ok = true;
  fwrite("RIFF", 1, 4, file);
  writeU32(file, 36 + dataBytes + cueChunkSize, &ok);
  fwrite("WAVE", 1, 4, file);
  fwrite("fmt ", 1, 4, file);
  writeU32(file, 16, &ok);            // fmt chunk size
  writeU16(file, 1, &ok);             // PCM
  writeU16(file, channels, &ok);
  writeU32(file, sample->sampleRate, &ok);
  writeU32(file, sample->sampleRate * channels * 2, &ok); // byte rate
  writeU16(file, channels * 2, &ok);  // block align
  writeU16(file, bits, &ok);
  if (cues) {
    fwrite("cue ", 1, 4, file);
    writeU32(file, cueChunkSize, &ok);
    writeU32(file, cues, &ok);
    for (uint8_t i = 0; ok && i < cues; ++i) {
      writeU32(file, i, &ok);         // dwIdentifier (cue id)
      writeU32(file, 0, &ok);         // dwPosition
      fwrite("data", 1, 4, file);     // fccChunk: cue points into the data chunk
      writeU32(file, 0, &ok);         // dwChunkStart
      writeU32(file, 0, &ok);         // dwBlockStart
      writeU32(file, cueFrames[i], &ok);  // dwSampleOffset
    }
  }
  fwrite("data", 1, 4, file);
  writeU32(file, dataBytes, &ok);
  if (ok && fwrite(sample->data, sizeof(int16_t), (size_t)sample->frameCount * channels, file) !=
      (size_t)sample->frameCount * channels) {
    ok = false;
  }

  if (fileCloseSynced(file, ok ? 0 : 1) != 0) ok = false;
#ifndef WEB_BUILD
  if (ok && fileReplace(tempPath, path) != 0) ok = false;
#endif
  if (!ok) {
    remove(writePath);
    snprintf(error, errorSize, "Cannot write WAV");
    return 1;
  }
  error[0] = 0;
  return 0;
}

int sampleSaveWav16(const InstrumentSample* sample, const char* path,
                    char* error, size_t errorSize) {
  return sampleSaveWav16WithCues(sample, path, NULL, 0, error, errorSize);
}
