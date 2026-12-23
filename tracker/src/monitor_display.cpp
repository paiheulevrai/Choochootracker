#include "monitor_display.h"
#include "audio_monitor.h"
#include "common.h"
#include <algorithm>
#include <chrono>
#include <cstring>

static AudioMonitorSnapshot snapshot;
static float meterPeaks[PROJECT_MAX_TRACKS][2];
static float masterPeaks[2];
static std::chrono::steady_clock::time_point trackOverloadUntil[PROJECT_MAX_TRACKS];
static bool active;

void monitorDisplayInit(void) {
  snapshot = {};
  memset(meterPeaks, 0, sizeof(meterPeaks));
  memset(masterPeaks, 0, sizeof(masterPeaks));
  for (auto& until : trackOverloadUntil) until = {};
  active = false;
}

void monitorDisplaySetActive(bool value) {
  if (active == value) return;
  active = value;
  snapshot = {};
  memset(meterPeaks, 0, sizeof(meterPeaks));
  memset(masterPeaks, 0, sizeof(masterPeaks));
  for (auto& until : trackOverloadUntil) until = {};
  if (chipnomadState && chipnomadState->audioMonitor)
    chipnomadState->audioMonitor->setEnabled(value);
}

bool monitorDisplayActive(void) { return active; }

void monitorDisplayUpdate(void) {
  if (!active || !chipnomadState || !chipnomadState->audioMonitor) return;
  const unsigned int overloads = chipnomadState->audioMonitor->consumeTrackOverloads();
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  for (int t = 0; t < PROJECT_MAX_TRACKS; ++t)
    if (overloads & (1u << t)) trackOverloadUntil[t] = until;
  const bool fresh = chipnomadState->audioMonitor->receive(snapshot);
  if (!fresh) {
    for (auto& chain : snapshot.inserts) for (auto& meter : chain) {
      meter.reductionDb *= 0.88f;
      meter.clipDb *= 0.88f;
      for (float& band : meter.bandsDb) band *= 0.88f;
    }
  }
  for (int t = 0; t < PROJECT_MAX_TRACKS; ++t)
    for (int c = 0; c < 2; ++c)
      meterPeaks[t][c] = std::max(meterPeaks[t][c] * 0.88f, fresh ? snapshot.peaks[t][c] : 0.0f);
  for (int c = 0; c < 2; ++c)
    masterPeaks[c] = std::max(masterPeaks[c] * 0.88f, fresh ? snapshot.masterPeaks[c] : 0.0f);
}

const float* monitorDisplayTrackSamples(int track) {
  return track >= 0 && track < PROJECT_MAX_TRACKS ? snapshot.tracks[track] : nullptr;
}

const float* monitorDisplayMixSamples(void) { return snapshot.mix; }
const float (*monitorDisplayMixStereoSamples(void))[2] { return snapshot.mixStereo; }
float monitorDisplayTrackPeak(int track, int channel) {
  return track >= 0 && track < PROJECT_MAX_TRACKS && channel >= 0 && channel < 2 ? meterPeaks[track][channel] : 0;
}
bool monitorDisplayTrackOverloaded(int track) {
  return track >= 0 && track < PROJECT_MAX_TRACKS &&
    std::chrono::steady_clock::now() < trackOverloadUntil[track];
}
float monitorDisplayMasterPeak(int channel) {
  return channel >= 0 && channel < 2 ? masterPeaks[channel] : 0;
}
const InsertMeter* monitorDisplayInsertMeter(int track, int slot) {
  return track >= 0 && track <= PROJECT_MAX_TRACKS && slot >= 0 && slot < 2 ?
    &snapshot.inserts[track][slot] : nullptr;
}
