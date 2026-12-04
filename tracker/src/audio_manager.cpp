#include <stdio.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits.h>
#include <string.h>
#include "audio_manager.h"
#include "edit_history.h"
#include "app.h"
#include "audio_input_manager.h"
#include "output_safety_limiter.h"
#include "corelib_audio.h"
#include "screens/screens.h"

#include "chipnomad_lib.h"
#include "playback.h"
#include "link/link_client.h"
#include "corelib_file.h"
#include "synth/sample_voice.h"
#include "synth/scwf_voice.h"
#include "synth/sr_wavetable_loader.h"
#include "import/import_wav.h"
#ifdef ANDROID_BUILD
#include "../platforms/android/audio_diagnostics.h"
#endif

static int aSampleRate;
static int aBufferSize;
static std::atomic<int> cpuLoadPercent{0};
static SampleVoice samplePreviewVoice;
static InstrumentSample samplePreview;
static SCWFVoice scwfPreviewVoice;
static InstrumentSCWF scwfPreview;
static InstrumentBYOWTBL byowtblPreview;
static ChipNomadState* ayPreviewState;
static int previewMode;
static int byowtblPreviewOscillator;
static uint64_t byowtblPreviewFrames;
static bool midiPreview;
static float previewPitch = 3600.0f, previewGain = 1.0f;
static float* floatBuffer;
static float* samplePreviewBuffer;
static OutputSafetyLimiter outputLimiter;
#if defined(DESKTOP_BUILD) || defined(PORTMASTER_BUILD)
static OutputSafetyLimiter receivedAudioLimiter;
#endif
static std::atomic<bool> localOutputEnabled{true};

static int getLocalOutputEnabled(void) {
  return localOutputEnabled.load(std::memory_order_relaxed);
}

static void setLocalOutputEnabled(int enabled) {
  localOutputEnabled.store(enabled != 0, std::memory_order_relaxed);
}

static void pauseAudioDevice(void) {
  if (chipnomadState) chipnomadRequestClapStop(chipnomadState);
  audioPause(1);
}

static void resumeAudioDevice(void) {
  if (chipnomadState) chipnomadResumeClap(chipnomadState);
  audioPause(0);
}

enum { PREVIEW_NONE, PREVIEW_PCM, PREVIEW_AY, PREVIEW_SCWF, PREVIEW_BYOWTBL };
static constexpr double previewTwoPi = 6.28318530717958647692;

// Cumulative samples handed to the audio callback since process start.
// Fed to the Link backend's HostTimeFilter every callback (T29) so the
// launch-time estimator can map "current sample counter" -> host time.
// int, not uint64_t: the counter only needs to be unique per callback on
// the same clock scale the filter sees; wraparound of a 64-bit counter
// is unreachable, and a plain increment keeps the audio path cheap.
static uint64_t audioSampleCounter;

static void freeSCWFPreview(void) {
  free(scwfPreview.oscillator[0].data);
  free(scwfPreview.oscillator[1].data);
  memset(&scwfPreview, 0, sizeof(scwfPreview));
  free(byowtblPreview.oscillator[0].data);
  free(byowtblPreview.oscillator[1].data);
  memset(&byowtblPreview, 0, sizeof(byowtblPreview));
}

static void stopSamplePreview(void) {
  samplePreviewVoice.kill();
  scwfPreviewVoice.kill();
  free(samplePreview.data);
  memset(&samplePreview, 0, sizeof(samplePreview));
  freeSCWFPreview();
  if (ayPreviewState) chipnomadDestroy(ayPreviewState);
  ayPreviewState = NULL;
  previewMode = PREVIEW_NONE;
  byowtblPreviewFrames = 0;
  midiPreview = false;
  previewPitch = 3600.0f;
  previewGain = 1.0f;
}

static void configureSCWFPreview(const InstrumentSCWF* instrument, const uint16_t* frameSize,
                                 const uint8_t* frameIndex) {
  scwfPreviewVoice.configure(instrument, previewPitch, previewGain,
    scwfDetuneCents(instrument->detune), instrument->mix,
    instrument->filterCutoffHz, instrument->filterResonance,
    frameSize, frameIndex);
}

static void renderPreview(float* buffer, int frames) {
  memset(buffer, 0, frames * 2 * sizeof(*buffer));
  if (previewMode == PREVIEW_PCM) samplePreviewVoice.render(buffer, frames);
  else if (previewMode == PREVIEW_AY && ayPreviewState) chipnomadRender(ayPreviewState, buffer, frames);
  else if (previewMode == PREVIEW_SCWF) scwfPreviewVoice.render(buffer, frames);
  else if (previewMode == PREVIEW_BYOWTBL) {
    if (midiPreview) { scwfPreviewVoice.render(buffer, frames); return; }
    for (int i = 0; i < frames; ++i) {
      const double phase = (double)(byowtblPreviewFrames + i) / aSampleRate;
      scwfPreviewVoice.setWavetablePosition(byowtblPreviewOscillator,
        (float)(127.5 + 127.5 * sin(phase * previewTwoPi)));
      scwfPreviewVoice.render(buffer + i * 2, 1);
    }
    byowtblPreviewFrames += frames;
  }
}

static void updatePlaybackMuteFlags(void) {
  uint8_t trackEnabled[PROJECT_MAX_TRACKS];
  // Check if any tracks are solo
  int hasSolo = 0;
  for (int i = 0; i < PROJECT_MAX_TRACKS; i++) {
    if (audioManager.trackStates[i] == TRACK_SOLO) {
      hasSolo = 1;
      break;
    }
  }

  for (int i = 0; i < PROJECT_MAX_TRACKS; i++) {
    if (hasSolo) {
      // Solo mode: only solo tracks are enabled
      trackEnabled[i] = (audioManager.trackStates[i] == TRACK_SOLO) ? 1 : 0;
    } else {
      // Mute mode: muted tracks are disabled, others enabled
      trackEnabled[i] = (audioManager.trackStates[i] == TRACK_MUTED) ? 0 : 1;
    }
  }
  chipnomadQueueTrackEnabled(chipnomadState, trackEnabled);
}

static void audioCallback(int16_t* buffer, int stereoSamples) {
  const auto startedAt = std::chrono::steady_clock::now();

  // Feed the Link HostTimeFilter BEFORE any early return so the filter
  // keeps seeing (sampleCounter, hostTime) pairs even while playback is
  // stopped - the launch-time estimator needs a fresh fit at Play time.
  // The counter advances by the callback size on every path below.
  const uint64_t counter = audioSampleCounter;
  audioSampleCounter += (stereoSamples > 0 ? (uint64_t)stereoSamples : 1);
  linkClientNotifyAudioFrame(chipnomadState->linkClient, counter,
    (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
      startedAt.time_since_epoch()).count());

  if (stereoSamples <= 0 || stereoSamples > aBufferSize ||
      !floatBuffer || !samplePreviewBuffer) {
#ifdef ANDROID_BUILD
    if (audioDiagnostics::enabled)
      audioDiagnostics::invalidBuffers.fetch_add(1, std::memory_order_relaxed);
#endif
    if (stereoSamples > aBufferSize) chipnomadSetRenderBufferOverflow(chipnomadState);
    memset(buffer, 0, stereoSamples > 0 ? stereoSamples * 2 * sizeof(*buffer) : 0);
    return;
  }

  // A short render is normal when a song ends. Preserve its valid prefix;
  // pre-clear also makes an early render failure safe without stale samples.
  memset(floatBuffer, 0, stereoSamples * 2 * sizeof(*floatBuffer));
  const bool hasLiveInput = appSettings.audioInputEnabled &&
    audioInputManager.readLiveInput(samplePreviewBuffer, stereoSamples);
  chipnomadRender(chipnomadState, floatBuffer, stereoSamples,
    hasLiveInput ? samplePreviewBuffer : nullptr);
  if (previewMode != PREVIEW_NONE) {
    renderPreview(samplePreviewBuffer, stereoSamples);
    for (int i = 0; i < stereoSamples * 2; ++i) floatBuffer[i] += samplePreviewBuffer[i];
  }

  // Audio input monitoring (Phase 2.4): route armed capture into the output
  // when enabled. No-op (single atomic load) when monitor is off.
  audioInputManager.mixMonitor(floatBuffer, stereoSamples);
#if defined(DESKTOP_BUILD) || defined(PORTMASTER_BUILD)
  const bool receiving = linkClientIsAudioReceiveEnabled(chipnomadState->linkClient);
  if (receiving)
    memcpy(samplePreviewBuffer, floatBuffer, stereoSamples * 2 * sizeof(*samplePreviewBuffer));
#endif
  outputLimiter.process(floatBuffer, buffer, stereoSamples);
#if defined(DESKTOP_BUILD) || defined(PORTMASTER_BUILD)
  // Send only our own master, never feed received audio back to peers.
  linkClientSendAudio(chipnomadState->linkClient, buffer, stereoSamples, aSampleRate);
  if (receiving) {
    linkClientMixReceivedAudio(chipnomadState->linkClient, samplePreviewBuffer, stereoSamples, aSampleRate);
    // Missing remote packets must not bypass the local compensation.
    receivedAudioLimiter.process(samplePreviewBuffer, buffer, stereoSamples);
  }
#endif
  if (!localOutputEnabled.load(std::memory_order_relaxed))
    memset(buffer, 0, stereoSamples * 2 * sizeof(*buffer));

  const auto elapsedNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::steady_clock::now() - startedAt).count();
  int load = (stereoSamples > 0 && aSampleRate > 0)
    ? (int)(elapsedNs * aSampleRate / (stereoSamples * 10000000LL))
    : 0;
  if (load > 999) load = 999;
  int previous = cpuLoadPercent.load(std::memory_order_relaxed);
  cpuLoadPercent.store((previous * 7 + load) / 8, std::memory_order_relaxed);
}

static int start(int sampleRate, int bufferSize) {
  if (sampleRate <= 0 || bufferSize <= 0 || bufferSize > INT_MAX / 2) return 1;

  aSampleRate = sampleRate;
  aBufferSize = bufferSize;
  outputLimiter.reset(sampleRate);
#if defined(DESKTOP_BUILD) || defined(PORTMASTER_BUILD)
  receivedAudioLimiter.reset(sampleRate);
#endif
  cpuLoadPercent.store(0, std::memory_order_relaxed);
  memset(&samplePreview, 0, sizeof(samplePreview));
  samplePreviewVoice.init((float)sampleRate);
  scwfPreviewVoice.init((float)sampleRate);

  free(floatBuffer);
  free(samplePreviewBuffer);
  floatBuffer = (float*)malloc(bufferSize * 2 * sizeof(float));
  samplePreviewBuffer = (float*)malloc(bufferSize * 2 * sizeof(float));
  if (!floatBuffer || !samplePreviewBuffer) {
    free(floatBuffer);
    free(samplePreviewBuffer);
    floatBuffer = NULL;
    samplePreviewBuffer = NULL;
    return 1;
  }
  if (chipnomadReserveRenderBuffers(chipnomadState, bufferSize)) {
    free(floatBuffer);
    free(samplePreviewBuffer);
    floatBuffer = NULL;
    samplePreviewBuffer = NULL;
    return 1;
  }

  if (audioSetup(audioCallback, sampleRate, bufferSize)) {
    free(floatBuffer);
    free(samplePreviewBuffer);
    floatBuffer = NULL;
    samplePreviewBuffer = NULL;
    return 1;
  }

  // Initialize track states
  for (int i = 0; i < PROJECT_MAX_TRACKS; i++) {
    audioManager.trackStates[i] = TRACK_NORMAL;
  }
  updatePlaybackMuteFlags();

  return 0;
}

static int reconfigure(int sampleRate, int bufferSize) {
  if (sampleRate <= 0 || bufferSize <= 0 || bufferSize > INT_MAX / 2 ||
      !floatBuffer || !samplePreviewBuffer) return 1;
  if (sampleRate == aSampleRate && bufferSize == aBufferSize) return 0;
  if (sampleRate != aSampleRate && audioInputManagerRecordingActive()) return 1;

  float* newFloatBuffer = (float*)malloc(bufferSize * 2 * sizeof(float));
  float* newPreviewBuffer = (float*)malloc(bufferSize * 2 * sizeof(float));
  if (!newFloatBuffer || !newPreviewBuffer) {
    free(newFloatBuffer);
    free(newPreviewBuffer);
    return 1;
  }

  pauseAudioDevice();
  if (chipnomadReserveRenderBuffers(chipnomadState, bufferSize)) {
    resumeAudioDevice();
    free(newFloatBuffer);
    free(newPreviewBuffer);
    return 1;
  }

  const int oldSampleRate = aSampleRate, oldBufferSize = aBufferSize;
  float* oldFloatBuffer = floatBuffer;
  float* oldPreviewBuffer = samplePreviewBuffer;
  audioCleanup();
  floatBuffer = newFloatBuffer;
  samplePreviewBuffer = newPreviewBuffer;
  aSampleRate = sampleRate;
  aBufferSize = bufferSize;
  outputLimiter.reset(sampleRate);
  cpuLoadPercent.store(0, std::memory_order_relaxed);
  if (audioSetup(audioCallback, sampleRate, bufferSize) == 0) {
    if (sampleRate != oldSampleRate && audioInputManager.reconfigureRate(sampleRate)) {
      audioCleanup();
    } else {
      if (sampleRate != oldSampleRate) {
        stopSamplePreview();
        chipnomadInitChips(chipnomadState, sampleRate, NULL);
        playbackStop(&chipnomadState->playbackState);
        samplePreviewVoice.init((float)sampleRate);
        scwfPreviewVoice.init((float)sampleRate);
      }
      linkClientResetHostTimeFilter(chipnomadState->linkClient);
      free(oldFloatBuffer);
      free(oldPreviewBuffer);
      updatePlaybackMuteFlags();
      resumeAudioDevice();
      return 0;
    }
  }

  floatBuffer = oldFloatBuffer;
  samplePreviewBuffer = oldPreviewBuffer;
  aSampleRate = oldSampleRate;
  aBufferSize = oldBufferSize;
  outputLimiter.reset(oldSampleRate);
  free(newFloatBuffer);
  free(newPreviewBuffer);
  if (audioSetup(audioCallback, oldSampleRate, oldBufferSize) == 0) {
    updatePlaybackMuteFlags();
    resumeAudioDevice();
  }
  return 1;
}

static void pause(void) {
  pauseAudioDevice();
}

static void resume(void) {
  resumeAudioDevice();
}

// Reopens the output device after it was lost (unplugged interface, driver
// reset). Same rate/size, so the render buffers and engine state stay valid;
// only the SDL device handle is recreated. Returns 0 on success.
static int restart(void) {
  if (!floatBuffer || !samplePreviewBuffer) return 1;
  pauseAudioDevice();
  audioCleanup();
  outputLimiter.reset(aSampleRate);
  if (audioSetup(audioCallback, aSampleRate, aBufferSize)) return 1;
  resumeAudioDevice();
  return 0;
}

static int refreshDevices(void) {
  if (!floatBuffer || !samplePreviewBuffer) return 1;
  pauseAudioDevice();
  audioCleanup();
  outputLimiter.reset(aSampleRate);
  if (audioInputRefreshDevices()) return 1;
  if (audioSetup(audioCallback, aSampleRate, aBufferSize)) {
    if (!appSettings.audioOutputDeviceName[0]) return 1;
    audioOutputSelect("");
    if (audioSetup(audioCallback, aSampleRate, aBufferSize)) return 1;
    appSettings.audioOutputDeviceName[0] = 0;
    settingsSave();
  }
  linkClientResetHostTimeFilter(chipnomadState->linkClient);
  resumeAudioDevice();
  return 0;
}

static void replaceProject(Project* replacement) {
  if (!replacement || !chipnomadState) return;
  editHistoryClear();
  pause();
  chipnomadDiscardQueuedProject(chipnomadState);
  projectFree(&chipnomadState->project);
  chipnomadState->project = *replacement;
  memset(replacement, 0, sizeof(*replacement));
  if (!appHasProject()) {
    appActivateProject();
  } else {
    chipnomadInitChips(chipnomadState, aSampleRate, NULL);
  }
  playbackStop(&chipnomadState->playbackState);
  resume();
}

static void reinitializeChips(void) {
  pause();
  chipnomadInitChips(chipnomadState, aSampleRate, NULL);
  resume();
}

static void ensureInstrumentVoices(InstrumentType type) {
  PreparedInstrumentVoices* prepared = chipnomadPrepareInstrumentVoices(chipnomadState, type);
  if (!prepared) return;
  // Voice construction is finished. Only pointer publication needs the lock.
  // ponytail: keep old pools for reuse; a full project reinit releases unused ones.
  audioLock();
  chipnomadInstallInstrumentVoices(chipnomadState, prepared);
  audioUnlock();
}

static int mutateProject(ProjectMutation* mutation, void* userdata) {
  if (!mutation || !chipnomadState) return 1;
  editHistoryBarrier();
  pause();
  int result = mutation(userdata);
  chipnomadInitChips(chipnomadState, aSampleRate, NULL);
  resume();
  return result;
}

static void stop() {
  pauseAudioDevice();
  audioCleanup();
  free(floatBuffer);
  free(samplePreviewBuffer);
  floatBuffer = NULL;
  samplePreviewBuffer = NULL;
  stopSamplePreview();
}

static void toggleTrackMute(int trackIdx) {
  if (trackIdx >= 0 && trackIdx < PROJECT_MAX_TRACKS) {
    // Clear all solos when switching to mute mode
    for (int i = 0; i < PROJECT_MAX_TRACKS; i++) {
      if (audioManager.trackStates[i] == TRACK_SOLO) {
        audioManager.trackStates[i] = TRACK_NORMAL;
      }
    }

    if (audioManager.trackStates[trackIdx] == TRACK_MUTED) {
      audioManager.trackStates[trackIdx] = TRACK_NORMAL;
    } else {
      audioManager.trackStates[trackIdx] = TRACK_MUTED;
    }
  }

  updatePlaybackMuteFlags();
}

static void toggleTrackSolo(int trackIdx) {
  if (trackIdx >= 0 && trackIdx < PROJECT_MAX_TRACKS) {
    // Clear all mutes when switching to solo mode
    for (int i = 0; i < PROJECT_MAX_TRACKS; i++) {
      if (audioManager.trackStates[i] == TRACK_MUTED) {
        audioManager.trackStates[i] = TRACK_NORMAL;
      }
    }

    if (audioManager.trackStates[trackIdx] == TRACK_SOLO) {
      audioManager.trackStates[trackIdx] = TRACK_NORMAL;
    } else {
      audioManager.trackStates[trackIdx] = TRACK_SOLO;
    }
  }

  updatePlaybackMuteFlags();
}

static int getCpuLoadPercent(void) {
  return cpuLoadPercent.load(std::memory_order_relaxed);
}

static void stopSamplePreviewLocked(void) {
  pause();
  stopSamplePreview();
  resume();
}

static int previewSampleFile(const char* path, bool play) {
  pause();
  stopSamplePreview();
  char error[64];
  int result = sampleLoadWav16(path, &samplePreview, error, sizeof(error));
  if (!result) {
    samplePreview.end = 255;
    samplePreview.sustain = 255;
    samplePreview.filterCutoffHz = 20000;
    samplePreviewVoice.configure(&samplePreview, 0.0f, 1.0f, 100.0f, 0, 255, 0, 20000, 0);
    if (play) samplePreviewVoice.noteOn();
    midiPreview = !play;
    previewMode = PREVIEW_PCM;
  }
  resume();
  return result;
}

static int previewSample(const char* path) { return previewSampleFile(path, true); }

static int previewAYSampleFile(const char* path, const InstrumentAYSample* settings, bool play) {
  if (!settings) return 1;
  pause();
  stopSamplePreview();
  uint16_t length, rate;
  WavLoadResult wavResult;
  uint8_t* data = loadWavFile(path, PROJECT_MAX_SAMPLE_SIZE, &length, &rate, &wavResult);
  if (!data) { resume(); return 1; }
  ayPreviewState = chipnomadCreate();
  if (!ayPreviewState) { free(data); resume(); return 1; }
  Project* project = &ayPreviewState->project;
  project->tracksCount = project->chipsCount = 1;
  project->tickRate = chipnomadState->project.tickRate;
  project->chipType = chipnomadState->project.chipType;
  project->chipSetup = chipnomadState->project.chipSetup;
  project->linearPitch = chipnomadState->project.linearPitch;
  project->pitchTable = chipnomadState->project.pitchTable;
  project->instruments[0].type = InstrumentType::AYSample;
  project->instruments[0].volume = 255;
  project->instruments[0].chip.aySample = *settings;
  InstrumentAYSample* sample = &project->instruments[0].chip.aySample;
  sample->sampleData = data;
  sample->fileLength = sample->sampleLength = length;
  sample->sampleRate = rate;
  sample->sampleStart = 0;
  sample->sampleLoopStart = length;
  ayPreviewState->aySampleDithering = chipnomadState->aySampleDithering;
  chipnomadInitChips(ayPreviewState, aSampleRate, NULL, 1);
  if (chipnomadReserveRenderBuffers(ayPreviewState, aBufferSize)) {
    chipnomadDestroy(ayPreviewState);
    ayPreviewState = NULL;
    resume();
    return 1;
  }
  if (play) playbackPreviewNote(&ayPreviewState->playbackState, 0, 36, 0);
  midiPreview = !play;
  previewMode = PREVIEW_AY;
  resume();
  return 0;
}

static int previewAYSample(const char* path, const InstrumentAYSample* settings) {
  return previewAYSampleFile(path, settings, true);
}

static int previewSCWFCommon(const char* path, const InstrumentSCWF* settings,
                             int oscillator, int byowtbl, bool play = true) {
  if (!settings || oscillator < 0 || oscillator > 1) return 1;
  pause();
  stopSamplePreview();
  char error[64];
  InstrumentSCWF* preview = byowtbl ? static_cast<InstrumentSCWF*>(&byowtblPreview) : &scwfPreview;
  *preview = *settings;
  memset(&preview->oscillator[0], 0, sizeof(preview->oscillator[0]));
  memset(&preview->oscillator[1], 0, sizeof(preview->oscillator[1]));
  int loadResult = byowtbl
    ? srWavetableLoadWav(path, &preview->oscillator[oscillator],
        &byowtblPreview.frameSize[oscillator], &byowtblPreview.tableFrames[oscillator], error, sizeof(error))
    : sampleLoadWav16(path, &preview->oscillator[oscillator], error, sizeof(error));
  if (loadResult) {
    freeSCWFPreview();
    resume();
    return 1;
  }
  preview->mix = oscillator ? 255 : 0;
  scwfPreviewVoice.init((float)aSampleRate);
  if (byowtbl) {
    byowtblPreviewOscillator = oscillator;
    byowtblPreviewFrames = 0;
    uint8_t frameIndex[2] = {byowtblPreview.frameIndex[0], byowtblPreview.frameIndex[1]};
    frameIndex[oscillator] = 127;
    configureSCWFPreview(&byowtblPreview, byowtblPreview.frameSize, frameIndex);
    previewMode = PREVIEW_BYOWTBL;
  } else {
    configureSCWFPreview(preview, NULL, NULL);
    previewMode = PREVIEW_SCWF;
  }
  if (play) scwfPreviewVoice.noteOn();
  midiPreview = !play;
  resume();
  return 0;
}

static int previewSCWF(const char* path, const InstrumentSCWF* settings, int oscillator) {
  return previewSCWFCommon(path, settings, oscillator, 0);
}

static int previewBYOWTBL(const char* path, const InstrumentBYOWTBL* settings, int oscillator) {
  return previewSCWFCommon(path, settings, oscillator, 1);
}

static int preparePreviewFile(const char* path, const Instrument* instrument, int oscillator) {
  if (!instrument) return 1;
  switch (instrument->type) {
    case InstrumentType::Sample: return previewSampleFile(path, false);
    case InstrumentType::AYSample: return previewAYSampleFile(path, &instrument->chip.aySample, false);
    case InstrumentType::SCWF: return previewSCWFCommon(path, &instrument->chip.scwf, oscillator, 0, false);
    case InstrumentType::BYOWTBL: return previewSCWFCommon(path, &instrument->chip.byowtbl, oscillator, 1, false);
    default: return 1;
  }
}

static int preparePreviewInstrument(const Project* source, int instrument, const Instrument* patch) {
  if (!source || instrument < 0 || instrument >= PROJECT_MAX_INSTRUMENTS ||
      source->instruments[instrument].type == InstrumentType::none) return 1;
  pause();
  stopSamplePreview();
  ayPreviewState = chipnomadCreate();
  if (!ayPreviewState) { resume(); return 1; }
  ayPreviewState->ownsProjectResources = 0; // Browser retains borrowed PCM until preview stops.
  auto& project = ayPreviewState->project;
  const auto& context = chipnomadState->project; // Preset-only projects have no clock or tuning.
  project.tracksCount = project.chipsCount = 1;
  project.tickRate = context.tickRate;
  project.chipType = context.chipType;
  project.chipSetup = context.chipSetup;
  project.linearPitch = context.linearPitch;
  project.pitchTable = context.pitchTable;
  project.instruments[0] = patch ? *patch : source->instruments[instrument];
  memcpy(project.tables, source->tables, sizeof(project.tables));
  project.tables[0] = source->tables[instrument];
  memcpy(project.ayWavetables, source->ayWavetables, sizeof(project.ayWavetables));
  chipnomadInitChips(ayPreviewState, aSampleRate, NULL, 1);
  int result = chipnomadReserveRenderBuffers(ayPreviewState, aBufferSize);
  if (result) stopSamplePreview();
  else { previewMode = PREVIEW_AY; midiPreview = true; }
  resume();
  return result;
}

static void previewMidiNote(uint8_t note, uint8_t velocity) {
  audioLock();
  previewPitch = (note + 12) * 100.0f;
  previewGain = velocity / 127.0f;
  if (previewMode == PREVIEW_PCM) {
    if (!velocity) samplePreviewVoice.noteOff();
    else {
      samplePreviewVoice.configure(&samplePreview, (note - 36) * 100.0f, previewGain,
        100.0f, 0, 255, 0, 20000, 0);
      samplePreviewVoice.noteOn();
    }
  } else if (previewMode == PREVIEW_SCWF || previewMode == PREVIEW_BYOWTBL) {
    if (!velocity) scwfPreviewVoice.noteOff();
    else {
      if (previewMode == PREVIEW_BYOWTBL)
        configureSCWFPreview(&byowtblPreview, byowtblPreview.frameSize, byowtblPreview.frameIndex);
      else configureSCWFPreview(&scwfPreview, nullptr, nullptr);
      scwfPreviewVoice.noteOn();
    }
  } else if (previewMode == PREVIEW_AY && ayPreviewState) {
    if (!chipnomadQueueMidiInput(ayPreviewState, 0, note, 0, velocity, 0, 0, MidiRecordMode::quantized))
      screenMessage(MESSAGE_TIME_ERROR, "MIDI preview queue full");
  }
  audioUnlock();
}


// Singleton AudioManager struct
struct AudioManager audioManager = {
  .start = start,
  .reconfigure = reconfigure,
  .restart = restart,
  .refreshDevices = refreshDevices,
  .pause = pause,
  .resume = resume,
  .replaceProject = replaceProject,
  .reinitializeChips = reinitializeChips,
  .ensureInstrumentVoices = ensureInstrumentVoices,
  .mutateProject = mutateProject,
  .stop = stop,
  .toggleTrackMute = toggleTrackMute,
  .toggleTrackSolo = toggleTrackSolo,
  .getCpuLoadPercent = getCpuLoadPercent,
  .previewSample = previewSample,
  .previewAYSample = previewAYSample,
  .previewSCWF = previewSCWF,
  .previewBYOWTBL = previewBYOWTBL,
  .stopSamplePreview = stopSamplePreviewLocked,
  .preparePreviewFile = preparePreviewFile,
  .preparePreviewInstrument = preparePreviewInstrument,
  .previewMidiNote = previewMidiNote,
  .getLocalOutputEnabled = getLocalOutputEnabled,
  .setLocalOutputEnabled = setLocalOutputEnabled,
};
