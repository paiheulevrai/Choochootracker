#include "soundbank_library.h"
#include <string.h>
#include <stdio.h>
#include "corelib_gfx.h"
#include "corelib_font.h"
#include "corelib_file.h"
#include "common.h"
#include "audio_manager.h"
#include "audio_input_manager.h"
#include "corelib/corelib_audio.h"
#include "app.h"
#include "screens/screen_compact.h"
#include "edit_history.h"
#include "startup_timing.h"
#include "screens.h"
#include "screens/screen_groovebox.h"
#include "screens/selection_popup.h"
#include "screens/file_browser.h"
#include "chipnomad_lib.h"
#include "playback_internal.h"
#include "project_utils.h"
#include "pattern_utils.h"
#include "waveform_display.h"
#include "piano_display.h"
#include "monitor_display.h"
#include "battery_display.h"
#include "scope_display.h"
#include "background.h"
#include "audio_monitor.h"
#include "corelib_input.h"
#include "corelib_keymap.h"
#include "screens/screen_quick_help.h"
#include "screens/screen_keymapping.h"
#include "console_input.h"
#include "screens/screen_instrument.h"
#include "midi/midi_router.h"
#include "chipnomad_lib_live_stick.h"
#include "link/link_client.h"
#include "midi/midi_backend_desktop.h"
#include "midi_io.h"
#include "launchpad_grid.h"
#include "synth/multimode_filter.h"
#include <math.h>
#ifdef ANDROID_BUILD
#include "midi/midi_backend_android.h"
#elif defined(WEB_BUILD)
#include "midi/midi_backend_web.h"
#endif

#ifdef WEB_BUILD
#include <emscripten/emscripten.h>
#endif

// Raw input callback for key mapping screen
void (*inputRawCallback)(InputCode input, int isDown) = NULL;
static InputCode currentInput = {InputDeviceType::none, 0};
static uint32_t shownBlendErrorCount = 0;
#ifdef CCT_CONSOLE_CONTROLS
static consoleInput::Buttons consoleButtons;
#endif

InputCode appCurrentInput(void) {
  return currentInput;
}

// Input handling vars:

/** Currently pressed buttons */
static int pressedButtons;
/** Frame counter for tap detection */
static int tapTimerCount;
/** Button that triggered tap timer */
static int tapButton;
/** Number of taps detected */
static int tapCount;
/** Frame counter for key repeats */
static int keyRepeatCount;
static int motionRecordHeld;
static int midiAuditionInstrument = 0;
static bool midiAuditionFollowsInstrument;
static int motionEraseHeld;
// One bit per mapped input, plus one for logical input. Overlapping delivery
// of the same press must be released completely before toggling again.
static int motionLiveHeld;
static int motionLiveLatched;
static int quickHelpSelectHeld;
static int quickHelpSelectAlone;
static int audioProjectDirty;
void appPublishProjectEdit(void) { audioProjectDirty = 1; }
static MidiCCMapping midiCCApplied[PROJECT_MAX_MIDI_CC_MAPPINGS];
static uint8_t midiCCAppliedValid[PROJECT_MAX_MIDI_CC_MAPPINGS];
static int16_t midiCCRecordLast[PROJECT_MAX_MIDI_CC_MAPPINGS][PROJECT_MAX_TRACKS];
static uint32_t midiRecordAccepted[PROJECT_MAX_TRACKS];
static uint64_t midiRecordRevision[PROJECT_MAX_TRACKS];
static uint64_t playbackCounterTicks;
static uint64_t playbackCounterMicros;
static uint64_t playbackCounterStartMicros;
static uint64_t playbackCounterPreviousTicks;
static bool playbackCounterWasPlaying;
#ifdef PORTMASTER_BUILD
static int8_t launchpadLedCache[launchpadGrid::kWidth * launchpadGrid::kHeight + launchpadGrid::kHeight];
static launchpadGrid::PressTracker launchpadPresses;
static bool launchpadSongLayoutActive;
static void appInput(int isKeyDown, int keys, int tapCount);

static void launchpadInvalidateLeds(void) {
  memset(launchpadLedCache, -1, sizeof(launchpadLedCache));
}

static void launchpadControlTick(void) {
  if (!appSettings.launchpadMiniMk3Enabled) {
    if (midiIoLaunchpadConnected()) midiIoLaunchpadStop();
    launchpadInvalidateLeds();
    launchpadSongLayoutActive = false;
    launchpadPresses.reset();
    return;
  }
  if (!midiIoLaunchpadConnected()) {
    if (!midiIoLaunchpadStart()) return;
    launchpadInvalidateLeds();
  }

  uint8_t status, note, velocity;
  int pollResult;
  const bool songVisible = currentScreen == &screenSong && chipnomadState;
  const bool songLayoutActive = launchpadGrid::isScreenActive(appSettings.launchpadMiniMk3Enabled, songVisible);
  if (songLayoutActive != launchpadSongLayoutActive) {
    launchpadSongLayoutActive = songLayoutActive;
    launchpadInvalidateLeds();
    if (!songLayoutActive) launchpadPresses.reset();
  }
  launchpadPresses.tick();
  while ((pollResult = midiIoLaunchpadPoll(&status, &note, &velocity)) > 0) {
    if ((status & 0xf0) == 0xb0) {
      int sceneRow = -1;
      const bool sceneControl = launchpadGrid::songRowForSceneControl(note,
        screenSongGetTopRow(), &sceneRow);
      if (sceneControl) {
        const int visibleRow = (89 - note) / 10;
        const int target = launchpadGrid::PressTracker::kSceneTargetStart + visibleRow;
        if (velocity == 0) {
          launchpadPresses.release(target);
        } else if (songLayoutActive && sceneRow >= 0 && sceneRow < PROJECT_MAX_LENGTH) {
          const int taps = launchpadPresses.press(target, appSettings.doubleTapFrames);
          if (taps > 0 &&
              !chipnomadQueuePlaybackQueueLiveScene(chipnomadState, sceneRow, taps >= 2))
            screenMessage(MESSAGE_TIME_ERROR, "Launchpad scene launch failed");
        }
        continue;
      }
    }
    if (songLayoutActive) {
      const launchpadGrid::SongNavigation navigation =
        launchpadGrid::songNavigationForEvent(status, note);
      if (navigation != launchpadGrid::SongNavigation::none) {
        const int target = launchpadGrid::targetForNavigation(navigation);
        if (velocity == 0) launchpadPresses.release(target);
        else if (launchpadPresses.press(target, appSettings.doubleTapFrames) > 0) {
          int key = 0;
          switch (navigation) {
            case launchpadGrid::SongNavigation::up: key = keyUp; break;
            case launchpadGrid::SongNavigation::down: key = keyDown; break;
            case launchpadGrid::SongNavigation::left: key = keyLeft; break;
            case launchpadGrid::SongNavigation::right: key = keyRight; break;
            default: break;
          }
          if (key) {
            // Route through the existing Song screen navigation and cursor logic.
            appInput(1, key, 1);
            appInput(0, 0, 0);
          }
        }
        continue;
      }
    }
    int track, visibleRow;
    if (!launchpadGrid::coordinatesForNote(note, &track, &visibleRow)) continue;
    const int target = visibleRow * launchpadGrid::kWidth + track;
    if ((status & 0xf0) == 0x80 || ((status & 0xf0) == 0x90 && velocity == 0)) {
      launchpadPresses.release(target);
      continue;
    }
    if ((status & 0xf0) != 0x90 || !songLayoutActive ||
        track >= chipnomadState->project.tracksCount) continue;
    const int taps = launchpadPresses.press(target, appSettings.doubleTapFrames);
    if (taps == 0) continue;
    const int songRow = launchpadGrid::songRowForVisibleRow(screenSongGetTopRow(), visibleRow);
    if (songRow < 0 || songRow >= PROJECT_MAX_LENGTH) continue;
    const int chain = chipnomadState->project.song[songRow][track];
    const int destination = chain == EMPTY_VALUE_16 ? -1 : songRow;
    if (!chipnomadQueuePlaybackQueueLiveChain(chipnomadState, track, destination, taps >= 2))
      screenMessage(MESSAGE_TIME_ERROR, "Launchpad chain launch failed");
  }
  if (pollResult < 0) {
    launchpadInvalidateLeds();
    launchpadPresses.reset();
    return;
  }

  const int topRow = songVisible ? screenSongGetTopRow() : -1;
  const PlaybackStatus* playback = songVisible ? chipnomadGetPlaybackStatus(chipnomadState) : NULL;
  for (int visibleRow = 0; visibleRow < launchpadGrid::kHeight; ++visibleRow) {
    const int songRow = topRow < 0 ? -1 : launchpadGrid::songRowForVisibleRow(topRow, visibleRow);
    bool scenePopulated = false, sceneQueued = false, sceneUrgent = false, scenePlaying = false;
    for (int track = 0; track < launchpadGrid::kWidth; ++track) {
      const int cacheIndex = visibleRow * launchpadGrid::kWidth + track;
      const int noteNumber = launchpadGrid::noteFor(track, visibleRow);
      const bool valid = songRow >= 0 && songRow < PROJECT_MAX_LENGTH &&
        track < chipnomadState->project.tracksCount;
      const bool populated = valid && chipnomadState->project.song[songRow][track] != EMPTY_VALUE_16;
      const PlaybackTrackState* trackState = valid ? &playback->tracks[track] : NULL;
      const bool playing = trackState && trackState->songRow == songRow &&
        trackState->mode != PlaybackMode::stopped && trackState->mode != PlaybackMode::none;
      const LiveQueueAction action = trackState ? trackState->queue.liveAction : LiveQueueAction::none;
      const bool queuedChain = trackState &&
        (action == LiveQueueAction::normal || action == LiveQueueAction::urgent) &&
        trackState->queue.songRow == songRow;
      const bool queuedStop = trackState && playing && trackState->songRow == songRow &&
        (action == LiveQueueAction::stopNormal || action == LiveQueueAction::stopUrgent);
      const bool urgent = action == LiveQueueAction::urgent || action == LiveQueueAction::stopUrgent;
      const bool queued = queuedChain || queuedStop;
      const launchpadGrid::LedState led = launchpadGrid::ledState(populated, queued, queued && urgent, playing);
      const int8_t stateCode = (int8_t)led;
      if (launchpadLedCache[cacheIndex] != stateCode) {
        midiIoLaunchpadSetPad((uint8_t)noteNumber, launchpadGrid::colourForState(led), led == launchpadGrid::LedState::urgent);
        launchpadLedCache[cacheIndex] = stateCode;
      }
      scenePopulated |= populated;
      // The scene button acknowledges the queued destination where a chain
      // is pending. Empty destinations are represented by the old playing
      // cells above because stop queue state intentionally has no row target.
      sceneQueued |= queuedChain || queuedStop;
      sceneUrgent |= (queuedChain || queuedStop) && urgent;
      scenePlaying |= playing;
    }
    const int sceneCacheIndex = launchpadGrid::kWidth * launchpadGrid::kHeight + visibleRow;
    const launchpadGrid::LedState sceneLed = launchpadGrid::ledState(
      scenePopulated, sceneQueued, sceneUrgent, scenePlaying);
    const int8_t sceneStateCode = (int8_t)sceneLed;
    if (launchpadLedCache[sceneCacheIndex] != sceneStateCode) {
      const int sceneControl = launchpadGrid::sceneControlForVisibleRow(visibleRow);
      midiIoLaunchpadSetButton((uint8_t)sceneControl, launchpadGrid::colourForState(sceneLed));
      launchpadLedCache[sceneCacheIndex] = sceneStateCode;
    }
  }
}
#endif

static void drawPlaybackCounter(const PlaybackStatus* status) {
  if (status->transportPlaying) {
    if (!playbackCounterWasPlaying || status->linkPhaseTicks < playbackCounterPreviousTicks) {
      playbackCounterStartMicros = status->linkPhaseTickMicros;
      playbackCounterMicros = 0;
    }
    playbackCounterTicks = status->linkPhaseTicks;
    if (status->linkPhaseTickMicros >= playbackCounterStartMicros)
      playbackCounterMicros = status->linkPhaseTickMicros - playbackCounterStartMicros;
  } else if (playbackCounterWasPlaying && status->linkPhaseTickMicros >= playbackCounterStartMicros) {
    playbackCounterMicros = status->linkPhaseTickMicros - playbackCounterStartMicros;
  }
  playbackCounterWasPlaying = status->transportPlaying != 0;
  playbackCounterPreviousTicks = status->linkPhaseTicks;

  if (appSettings.playbackCounterMode == 2) {
    gfxClearRect(34, 2, 6, 1);
    return;
  }

  char label[7];
  if (appSettings.playbackCounterMode == 0) {
    const uint64_t ticksPerBar = (uint64_t)appSettings.playbackBarRows * appSettings.playbackBarTicks;
    uint64_t bars = playbackCounterTicks / ticksPerBar;
    unsigned quarter = playbackCounterTicks ?
      (unsigned)((playbackCounterTicks % ticksPerBar) * 4 / ticksPerBar) + 1 : 0;
    if (bars > 9999) { bars = 9999; quarter = 4; }
    snprintf(label, sizeof(label), "%03llu:%u", (unsigned long long)bars, quarter);
  } else {
    uint64_t seconds = playbackCounterMicros / 1000000;
    if (seconds > 59999) seconds = 59999;
    snprintf(label, sizeof(label), "%02llu:%02llu",
      (unsigned long long)(seconds / 60), (unsigned long long)(seconds % 60));
  }
  gfxSetFgColor(appSettings.colorScheme.textTitles);
  gfxClearRect(34, 2, 6, 1);
  gfxPrint(34, 2, label);
}

static bool monitorNeeded(void) {
  if ((currentScreen == &screenMixer && screenMixerGetPage() == 0) ||
      currentScreen == &screenInstrumentEQ || currentScreen == &screenInsertFX ||
      (currentScreen == &screenInstrument && cInstrument >= 0 && cInstrument < PROJECT_MAX_INSTRUMENTS &&
       chipnomadState->project.instruments[cInstrument].type == InstrumentType::AudioIn) ||
      screenScopeRows(currentScreen) != 0) return true;
  for (int track = 0; track < chipnomadState->project.tracksCount; ++track)
    if (appSettings.trackVisuals[track].mode == TrackVisualMode::audio) return true;
  return false;
}
static uint32_t midiCCAppliedSerial[PROJECT_MAX_MIDI_CC_MAPPINGS];
// MIDI clock slave mode (Project screen "Clock source"): last-applied
// serials for transport state and measured tempo, same exactly-once
// pattern as midiCCAppliedSerial above.
static uint32_t clockTransportAppliedSerial;
static uint32_t clockBpmAppliedSerial;
static float midiClockBaseTickRate;
static uint64_t midiClockPhaseLastPulse;
// Ableton Link mode: last-applied serials for the session tempo and
// transport state published by the Link client (same exactly-once
// pattern as clockBpmAppliedSerial/clockTransportAppliedSerial).
static uint32_t linkBpmAppliedSerial;
static uint32_t linkTransportAppliedSerial;
static int linkLocalPlaying = 0;
static int linkPendingTransport = -1;
// Link phase follower: Link owns the shared musical timeline, while the
// tracker advances at its audio device's actual clock. Once per 4/4 bar we
// measure the difference and slew the next bar by at most two percent. This
// never skips/repeats a tracker tick or publishes a Link session change.
static float linkPhaseBaseTickRate;
static uint64_t linkPhaseLastCorrectionTick;
static int linkPhaseFollowing;

static void resetLinkPhaseFollowing(void) {
  linkPhaseBaseTickRate = 0.0f;
  linkPhaseLastCorrectionTick = 0;
  linkPhaseFollowing = 0;
}

static void resetMidiClockPhaseFollowing(void) {
  midiClockBaseTickRate = 0.0f;
  midiClockPhaseLastPulse = 0;
}

static double wrapMidiClockPhaseTicks(double ticks) {
  ticks = fmod(ticks, 96.0);
  if (ticks > 48.0) ticks -= 96.0;
  if (ticks < -48.0) ticks += 96.0;
  return ticks;
}

// MIDI Clock and tracker playback both advance at 24 ticks per beat. Correct
// phase once per bar with a small bounded slew, matching the Link follower
// while avoiding jitter-driven retiming of delay/reverb on every F8 byte.
static void updateMidiClockPhaseFollowing(void) {
  if (appSettings.clockSource != ClockSource::midiClock) {
    resetMidiClockPhaseFollowing();
    return;
  }
  const PlaybackStatus* playback = chipnomadGetPlaybackStatus(chipnomadState);
  if (!playback->isPlaying) return;
  const uint64_t pulses = midiRouterGetClockPulseCount(chipnomadState->midiRouter);
  if (pulses < 96 || pulses - midiClockPhaseLastPulse < 96) return;
  if (midiClockBaseTickRate <= 0.0f) return;
  const double phaseError = wrapMidiClockPhaseTicks((double)pulses - (double)playback->linkPhaseTicks);
  double correction = phaseError / 96.0;
  if (correction > 0.02) correction = 0.02;
  if (correction < -0.02) correction = -0.02;
  chipnomadState->project.tickRate = midiClockBaseTickRate * (float)(1.0 + correction);
  audioProjectDirty = 1;
  midiClockPhaseLastPulse = pulses;
}

static double wrapLinkPhaseTicks(double ticks) {
  ticks = fmod(ticks, 96.0); // 24 tracker ticks/beat, four beats/bar.
  if (ticks >= 48.0) ticks -= 96.0;
  if (ticks < -48.0) ticks += 96.0;
  return ticks;
}

static void updateLinkPhaseFollowing(void) {
  if (linkPhaseBaseTickRate <= 0.0f) return;
  if (linkClientGetStatus(chipnomadState->linkClient, NULL) != LinkStatus::connected) {
    // Keep the last session tempo while discovery is in progress. A peer can
    // appear without changing Link's tempo serial, so clearing the base rate
    // here would leave phase following disabled after a no-peers -> connected
    // transition.
    linkPhaseFollowing = 0;
    linkPhaseLastCorrectionTick = 0;
    return;
  }

  const PlaybackStatus* playback = chipnomadGetPlaybackStatus(chipnomadState);
  if (!playback || !playback->isPlaying || playback->linkPhaseTickMicros == 0) {
    linkPhaseFollowing = 0;
    return;
  }

  uint64_t capturedAtMicros = 0;
  const double capturedBeat = linkClientGetSessionBeat(chipnomadState->linkClient, &capturedAtMicros);
  if (capturedAtMicros == 0) return;

  // The session beat was captured on the UI thread. Project it back to the
  // precise audio tick timestamp so the UI frame cadence cannot modulate the
  // correction.
  const int64_t elapsedMicros = (int64_t)capturedAtMicros - (int64_t)playback->linkPhaseTickMicros;
  const double beatAtTick = capturedBeat -
    (double)elapsedMicros * (double)linkPhaseBaseTickRate / (24.0 * 1000000.0);

  if (!linkPhaseFollowing) {
    linkPhaseFollowing = 1;
    linkPhaseLastCorrectionTick = playback->linkPhaseTicks;
    return;
  }
  if (playback->linkPhaseTicks - linkPhaseLastCorrectionTick < 96) return;

  // Positive error means the Link timeline has moved ahead, so make the
  // following bar faster. A bounded correction avoids any audible jump.
  const double phaseErrorTicks = wrapLinkPhaseTicks(beatAtTick * 24.0 -
                                                     (double)playback->linkPhaseTicks);
  double correction = phaseErrorTicks / 96.0;
  if (correction > 0.02) correction = 0.02;
  if (correction < -0.02) correction = -0.02;
  chipnomadState->project.tickRate = linkPhaseBaseTickRate * (float)(1.0 + correction);
  audioProjectDirty = 1;
  linkPhaseLastCorrectionTick = playback->linkPhaseTicks;
}

// Port indices aren't saved (see common.h's AppSettings comment): this
// resolves the saved device name back to whatever live port currently has
// that name, or leaves it unresolved (index -1, name kept as-is so this
// keeps retrying on future launches) if none matches - never silently picks
// a different port just because one happens to be available.
static int findMidiPortByName(int isInput, const char* name) {
  if (!name || !name[0]) return -1;
  int count = isInput ? midiRouterInputPortCount() : midiRouterOutputPortCount();
  char portName[MIDI_DEVICE_NAME_LENGTH + 1];
  for (int i = 0; i < count; i++) {
    int ok = isInput ? midiRouterInputPortName(i, portName, sizeof(portName)) : midiRouterOutputPortName(i, portName, sizeof(portName));
    if (ok == 0 && strcmp(portName, name) == 0) return i;
  }
  return -1;
}

#if defined(ANDROID_BUILD) || defined(WEB_BUILD)
static void refreshDynamicMidiConnections(void) {
  // Android and Web MIDI ports can disappear after startup. Reconcile the
  // saved index with the live name list, then retry the saved name when it
  // returns (including after Web MIDI permission resolves asynchronously).
  int inputCount = midiRouterInputPortCount();
  if (appSettings.midiInputDevice >= 0) {
    char name[MIDI_DEVICE_NAME_LENGTH + 1];
    if (appSettings.midiInputDevice >= inputCount ||
        midiRouterInputPortName(appSettings.midiInputDevice, name, sizeof(name)) != 0 ||
        strcmp(name, appSettings.midiInputDeviceName) != 0) {
      midiRouterResetHeldNotes(chipnomadState->midiRouter);
      midiRouterCloseInput();
      appSettings.midiInputDevice = -1;
    }
  }
  if (appSettings.midiInputDevice < 0 && appSettings.midiInputDeviceName[0]) {
    int index = findMidiPortByName(1, appSettings.midiInputDeviceName);
    if (index >= 0 && midiRouterOpenInput(index) == 0) appSettings.midiInputDevice = index;
  }

  int outputCount = midiRouterOutputPortCount();
  if (appSettings.midiOutputDevice >= 0) {
    char name[MIDI_DEVICE_NAME_LENGTH + 1];
    if (appSettings.midiOutputDevice >= outputCount ||
        midiRouterOutputPortName(appSettings.midiOutputDevice, name, sizeof(name)) != 0 ||
        strcmp(name, appSettings.midiOutputDeviceName) != 0) {
      chipnomadMidiPanic(chipnomadState);
      midiRouterCloseOutput();
      appSettings.midiOutputDevice = -1;
    }
  }
  if (appSettings.midiOutputDevice < 0 && appSettings.midiOutputDeviceName[0]) {
    int index = findMidiPortByName(0, appSettings.midiOutputDeviceName);
    if (index >= 0 && midiRouterOpenOutput(index) == 0) appSettings.midiOutputDevice = index;
  }
}
#endif

enum class MotionRecordResult { failed, unchanged, changed };

static MotionRecordResult applyMotionRecordEvent(const MotionRecordEvent& event) {
  if (event.phrase >= PROJECT_MAX_PHRASES || event.row >= 16 || event.fx >= fxTotalCount)
    return MotionRecordResult::failed;
  PhraseRow* row = &chipnomadState->project.phrases[event.phrase].rows[event.row];
  int column = -1;
  for (int i = 2; i >= 0; --i) if (row->fx[i].command == event.fx) { column = i; break; }
  if (event.erase) {
    if (column < 0) return MotionRecordResult::unchanged;
    row->fx[column] = {FX_ID_EMPTY, 0};
    return MotionRecordResult::changed;
  }

  if (column < 0)
    for (int i = 2; i >= 0; --i) if (row->fx[i].command == FX_ID_EMPTY) { column = i; break; }
  if (column < 0) {
    chipnomadSetMotionRecordOverflow();
    return MotionRecordResult::failed;
  }
  if (row->fx[column].command == event.fx && row->fx[column].value == event.value)
    return MotionRecordResult::unchanged;
  row->fx[column] = {event.fx, event.value};
  return MotionRecordResult::changed;
}

static bool validMidiCCMapping(const Project& project, const MidiCCMapping& mapping) {
  const bool trackDestination = mapping.destination >= midiCCDestinationTrackMute &&
    mapping.destination <= midiCCDestinationTrackDelaySend;
  return mapping.enabled && mapping.channel < 16 && mapping.cc < 128 &&
    (mapping.destination == midiCCDestinationSongPlayStop ||
     (trackDestination && mapping.instrument < PROJECT_MAX_TRACKS) ||
     (mapping.instrument < PROJECT_MAX_INSTRUMENTS &&
      instrumentCCDestinationAvailable(&project.instruments[mapping.instrument], mapping.destination)));
}

static FXId midiCCRecordFX(Project& project, const MidiCCMapping& mapping,
                           int& base, InstrumentMotionValue& kind) {
  if (mapping.destination == midiCCDestinationTrackReverbSend) return fxRSN;
  if (mapping.destination == midiCCDestinationTrackDelaySend) return fxDSN;
  if (mapping.destination >= midiCCDestinationSongPlayStop) return FX_ID_EMPTY;
  if (mapping.destination >= midiCCDestinationAttack && mapping.destination <= midiCCDestinationRelease) {
    static const FXId envelopeFX[] = {fxEAT, fxEDC, fxESU, fxERL};
    return envelopeFX[mapping.destination - midiCCDestinationAttack];
  }
  FXId fx = FX_ID_EMPTY;
  int range;
  if (!instrumentMotionDestination(&project.instruments[mapping.instrument], mapping.destination,
                                   &fx, &base, &range, &kind)) return FX_ID_EMPTY;
  return fx;
}

static bool eraseMidiCCAt(const MotionRecordEvent& event) {
  Project& project = chipnomadState->project;
  bool changed = false;
  for (const MidiCCMapping& mapping : project.midiCCMappings) {
    if (!validMidiCCMapping(project, mapping)) continue;
    const bool trackDestination = mapping.destination >= midiCCDestinationTrackMute &&
      mapping.destination <= midiCCDestinationTrackDelaySend;
    if (trackDestination ? mapping.instrument != event.track : mapping.instrument != event.instrument) continue;
    int base = 0;
    InstrumentMotionValue kind{};
    FXId fx = midiCCRecordFX(project, mapping, base, kind);
    if (fx != FX_ID_EMPTY)
      changed |= applyMotionRecordEvent({event.phrase, event.row, fx, 0, 1}) == MotionRecordResult::changed;
  }
  return changed;
}

static void recordMidiCC(const MidiCCMapping& mapping, int mappingIndex, uint8_t cc) {
  if (!motionRecordHeld || motionEraseHeld) return;
  Project& project = chipnomadState->project;
  const PlaybackStatus* playback = chipnomadGetPlaybackStatus(chipnomadState);
  const bool trackDestination = mapping.destination >= midiCCDestinationTrackMute &&
    mapping.destination <= midiCCDestinationTrackDelaySend;
  int base = 0;
  InstrumentMotionValue kind{};
  FXId fx = midiCCRecordFX(project, mapping, base, kind);
  int value = 0;
  if (mapping.destination == midiCCDestinationTrackReverbSend ||
      mapping.destination == midiCCDestinationTrackDelaySend) {
    int percent = (cc * 100 + 63) / 127;
    value = (percent * 255 + 99) / 100;
  } else if (fx != FX_ID_EMPTY) {
    Instrument* instrument = &project.instruments[mapping.instrument];
    if (mapping.destination >= midiCCDestinationAttack && mapping.destination <= midiCCDestinationRelease) {
      value = (cc * 255 + 63) / 127;
    } else {
      if (kind == InstrumentMotionValue::cutoff) value = filterControlFromCutoff((float)base);
      else if (kind == InstrumentMotionValue::speed) value = (base * 255 + 250) / 500;
      else value = base;
      if (instrument->type == InstrumentType::AChChid && fx == fxADC) {
        int decay = instrument->chip.achchid.decay;
        value = decay <= 200 ? 0 : ((decay - 200) * 255 + 900) / 1800;
      } else if (instrument->type == InstrumentType::AChChid &&
                 (fx == fxARS || fx == fxAEM || fx == fxAAC)) {
        int percent = fx == fxARS ? instrument->chip.achchid.resonance :
          fx == fxAEM ? instrument->chip.achchid.envMod : instrument->chip.achchid.accent;
        value = (percent * 255 + 99) / 100;
      }
    }
  }
  bool foundTrack = false;
  for (int track = 0; track < project.tracksCount; ++track) {
    const PlaybackTrackState& state = playback->tracks[track];
    if (state.mode == PlaybackMode::none || state.mode == PlaybackMode::stopped ||
        state.mode == PlaybackMode::phraseRow || state.phraseRow < 0 || state.phraseRow >= 16) continue;
    if (trackDestination ? track != mapping.instrument : state.note.instrument != mapping.instrument) continue;
    uint16_t phrase = playbackResolvePhraseAt(&project, state.songRow, track, state.chainRow);
    if (phrase == EMPTY_VALUE_16 || phrase >= PROJECT_MAX_PHRASES) continue;
    foundTrack = true;
    if (fx != FX_ID_EMPTY && midiCCRecordLast[mappingIndex][track] != value) {
      if (applyMotionRecordEvent({phrase, (uint8_t)state.phraseRow, fx, (uint8_t)value, 0}) !=
          MotionRecordResult::failed)
        midiCCRecordLast[mappingIndex][track] = value;
    }
  }
  if (foundTrack && fx == FX_ID_EMPTY)
    screenMessage(MESSAGE_TIME_ERROR, "MIDI CC: no corresponding recordable FX");
}

static int isMotionRecordTrigger(InputCode input) {
  for (int i = 0; i < 3; i++)
    if (appSettings.keyMapping.keyMotionRecord[i].deviceType == input.deviceType && appSettings.keyMapping.keyMotionRecord[i].code == input.code) return 1;
  return 0;
}

static void receiveMidiNote(void* userdata, const MidiPreviewIntent& intent) {
  auto& status = *static_cast<const PlaybackStatus**>(userdata);
  if (!status) status = chipnomadGetPlaybackStatus(chipnomadState);
  const auto& playback = *status;
  if (intent.browserPreview) {
    if (intent.stop) {
      selectionPopupMidiInput(intent);
    } else if (playback.transportPlaying) {
      screenMessage(MESSAGE_TIME_ERROR, "Stop song to audition browser");
    } else if (selectionPopupHasMidiPreview()) selectionPopupMidiInput(intent);
    else if (fileBrowserHasMidiPreview()) fileBrowserMidiInput(intent);
    return;
  }
  if (intent.track >= chipnomadState->project.tracksCount) return;
  if (!intent.stop && (instrumentIsEmpty(&chipnomadState->project, intent.instrument) ||
      intent.note >= chipnomadState->project.pitchTable.length)) return;
  const auto mode = playback.tracks[intent.track].mode;
  const bool playing = mode != PlaybackMode::none && mode != PlaybackMode::stopped && mode != PlaybackMode::phraseRow;
  const bool record = chipnomadMotionMode() == 1 && (intent.noteOn || (intent.stop && intent.timestampMicros));
  if (record && intent.noteOn && !playing && intent.autoChannel && currentScreen == &screenPhrase &&
      phraseScreenRecordMidi(intent.note, (uint8_t)intent.instrument, intent.velocity)) {
    audioProjectDirty = 1;
  }
  if (record && intent.noteOn && !playing && !intent.autoChannel && currentScreen == &screenPhrase)
    screenMessage(MESSAGE_TIME_ERROR, "Step REC: CH%02d, Auto is %02d", intent.channel + 1, appSettings.midiAutoChannel);
  if (!chipnomadQueueMidiInput(chipnomadState, intent.track, intent.note, (uint8_t)intent.instrument,
      intent.stop ? 0 : intent.velocity, intent.timestampMicros, record && playing, appSettings.midiRecordMode))
    screenMessage(MESSAGE_TIME_ERROR, "MIDI input queue full");
}

static void updateMidiAuditionInstrument(void) {
  // MIDI may arrive between a navigation request and the next redraw.
  screenApplyPending();
  if (!chipnomadState || !pSongTrack || !currentScreen) return;
  int instrument = EMPTY_VALUE_8;
  bool followsInstrument = true;
  bool hasContext = true;
  if (currentScreen == &screenInstrumentPool) instrument = instrumentPoolMidiInstrument();
  else if (currentScreen == &screenTable) instrument = tableScreenMidiInstrument();
  else if (currentScreen == &screenPhrase || currentScreen == &screenSong || currentScreen == &screenChain ||
           currentScreen == &screenGroovebox || currentScreen == &screenGrooveboxAfterConversion ||
           (currentScreen == &screenInsertFX && !screenInsertFXIsMaster())) {
    followsInstrument = false;
    const auto& track = chipnomadGetPlaybackStatus(chipnomadState)->tracks[*pSongTrack];
    bool playing = track.mode != PlaybackMode::none && track.mode != PlaybackMode::stopped &&
                   track.mode != PlaybackMode::phraseRow;
    if (playing && track.songRow >= 0 && track.songRow < PROJECT_MAX_LENGTH &&
        track.chainRow >= 0 && track.chainRow < 16 && track.phraseRow >= 0 && track.phraseRow < 16)
      instrument = lookupInstrument(&chipnomadState->project, track.songRow, track.chainRow, track.phraseRow, *pSongTrack);
    else if (currentScreen == &screenPhrase) instrument = phraseScreenMidiInstrument();
    else if (currentScreen == &screenGroovebox || currentScreen == &screenGrooveboxAfterConversion)
      instrument = grooveboxMidiInstrument();
    else instrument = lookupInstrument(&chipnomadState->project, *pSongRow,
      currentScreen == &screenSong ? 0 : *pChainRow, 0, *pSongTrack);
  } else if (currentScreen == &screenInstrument || currentScreen == &screenModulation ||
             currentScreen == &screenFMEdit || currentScreen == &screenSIDEdit ||
             currentScreen == &screenMonkEdit || currentScreen == &screenInstrumentEQ ||
             currentScreen == &screenSampleSettings || currentScreen == &screenSoundFontEdit ||
             currentScreen == &screenAYWavetable) instrument = cInstrument;
  else hasContext = false;
  if (hasContext) midiAuditionFollowsInstrument = followsInstrument;
  if (instrument >= 0 && instrument < PROJECT_MAX_INSTRUMENTS &&
      !instrumentIsEmpty(&chipnomadState->project, instrument)) {
    midiAuditionInstrument = instrument;
  }
}

static int midiAuditionTrack(void*, int instrument, int selectedTrack) {
  if (!midiAuditionFollowsInstrument || instrument < 0 || instrument >= PROJECT_MAX_INSTRUMENTS)
    return selectedTrack;
  auto& project = chipnomadState->project;
  bool sources[PROJECT_MAX_INSTRUMENTS]{};
  sources[instrument] = true;
  for (int i = 0; i < PROJECT_MAX_INSTRUMENTS; ++i)
    if (project.instruments[i].type == InstrumentType::Layer)
      for (const auto& entry : project.instruments[i].chip.layer.entries)
        if (entry.instrument == instrument) sources[i] = true;
  int8_t phraseMatches[PROJECT_MAX_PHRASES];
  memset(phraseMatches, -1, sizeof(phraseMatches));
  int associated = -1;
  // Resolve only on Note On, and inspect each referenced cell/phrase once.
  for (int track = 0; track < project.tracksCount; ++track) {
    bool seen[PROJECT_MAX_CHAINS]{};
    bool found = false;
    for (int row = 0; row < PROJECT_MAX_LENGTH && !found; ++row) {
      int cell = project.song[row][track];
      if (cell >= PROJECT_MAX_CHAINS || seen[cell]) continue;
      seen[cell] = true;
      for (int bar = 0; bar < 16 && !found; ++bar) {
        int phrase = playbackResolvePhraseAt(&project, row, track, bar);
        if (phrase >= PROJECT_MAX_PHRASES) continue;
        if (phraseMatches[phrase] < 0) {
          phraseMatches[phrase] = 0;
          for (const auto& step : project.phrases[phrase].rows)
            if (step.instrument < PROJECT_MAX_INSTRUMENTS && sources[step.instrument]) {
              phraseMatches[phrase] = 1;
              break;
            }
        }
        found = phraseMatches[phrase] != 0;
      }
    }
    if (found) {
      if (associated >= 0) return selectedTrack;
      associated = track;
    }
  }
  return associated >= 0 ? associated : selectedTrack;
}

static int motionLiveInputMask(InputCode input) {
  if (input.deviceType == InputDeviceType::logical)
    return input.code == keyMotionLive ? 1 << 3 : 0;
  int mask = 0;
  for (int i = 0; i < 3; i++)
    if (appSettings.keyMapping.keyMotionLive[i].deviceType == input.deviceType && appSettings.keyMapping.keyMotionLive[i].code == input.code) mask |= 1 << i;
  return mask;
}

static int motionLiveActive(void) {
  if (appSettings.stickLiveMode == StickLiveMode::free) return 1;
  return appSettings.stickLiveMode == StickLiveMode::toggle ? motionLiveLatched : motionLiveHeld != 0;
}

static int isMotionEraseTrigger(InputCode input) {
  for (int i = 0; i < 3; i++)
    if (appSettings.keyMapping.keyMotionErase[i].deviceType == input.deviceType && appSettings.keyMapping.keyMotionErase[i].code == input.code) return 1;
  return 0;
}

static void updateMotionRecordMode(void) {
  if (chipnomadMotionMode() != (motionEraseHeld ? 2 : motionRecordHeld ? 1 : 0))
    for (auto& mapping : midiCCRecordLast)
      for (auto& value : mapping) value = -1;
  chipnomadSetMotionRecordMode(motionRecordHeld, motionEraseHeld);
  bool hasCC = false;
  if (motionEraseHeld && chipnomadState)
    for (const auto& mapping : chipnomadState->project.midiCCMappings)
      if (validMidiCCMapping(chipnomadState->project, mapping)) { hasCC = true; break; }
  chipnomadSetMidiCCEraseEnabled(hasCC);
  chipnomadSetLiveStickEnabled(motionLiveActive() || motionRecordHeld || motionEraseHeld);
}

void appSetStickLiveMode(StickLiveMode mode) {
  if (mode != StickLiveMode::toggle && mode != StickLiveMode::free) mode = StickLiveMode::hold;
  if (appSettings.stickLiveMode == mode) return;
  appSettings.stickLiveMode = mode;
  motionLiveLatched = 0;
  updateMotionRecordMode();
}

/**
* @brief Convert InputCode to Key enum value
*
* @param input Input code
* @return Key value or 0 if not recognized
*/
static int inputCodeToKey(InputCode input) {
  // Logical buttons are not remappable
  if (input.deviceType == InputDeviceType::logical) {
    return input.code;
  }

  // Check key mapping for keyboard and gamepad inputs
  for (int i = 0; i < 3; i++) {
    if (appSettings.keyMapping.keyUp[i].deviceType == input.deviceType && appSettings.keyMapping.keyUp[i].code == input.code) return keyUp;
    if (appSettings.keyMapping.keyDown[i].deviceType == input.deviceType && appSettings.keyMapping.keyDown[i].code == input.code) return keyDown;
    if (appSettings.keyMapping.keyLeft[i].deviceType == input.deviceType && appSettings.keyMapping.keyLeft[i].code == input.code) return keyLeft;
    if (appSettings.keyMapping.keyRight[i].deviceType == input.deviceType && appSettings.keyMapping.keyRight[i].code == input.code) return keyRight;
    if (appSettings.keyMapping.keyEdit[i].deviceType == input.deviceType && appSettings.keyMapping.keyEdit[i].code == input.code) return keyEdit;
    if (appSettings.keyMapping.keyOpt[i].deviceType == input.deviceType && appSettings.keyMapping.keyOpt[i].code == input.code) return keyOpt;
    if (appSettings.keyMapping.keyPlay[i].deviceType == input.deviceType && appSettings.keyMapping.keyPlay[i].code == input.code) return keyPlay;
    if (appSettings.keyMapping.keyShift[i].deviceType == input.deviceType && appSettings.keyMapping.keyShift[i].code == input.code) return keyShift;
  }

  // Return keyUnmapped for any input that doesn't match a mapping
  return keyUnmapped;
}

static void applyLoopRange(void) {
  LoopRange range = screenGetLoopRange(currentScreen);
  if (range.enabled) {
    chipnomadQueueLoopRange(chipnomadState, range);
  } else {
    chipnomadQueueClearLoopRange(chipnomadState);
  }
}

// With peers, launch on the shared downbeat. Alone, establish beat zero
// at launch so later participants align to the song already playing.
static int queueLinkAlignedStart(int songRow, int chainRow, int loop, ScreenPlaybackLevel level = ScreenPlaybackLevel::song, int trackIdx = 0) {
  if (appSettings.clockSource != ClockSource::link) return 0;
  if (!linkClientIsEnabled(chipnomadState->linkClient)) return 0;
  const uint64_t launchTime = linkClientRequestBeatAtLaunch(chipnomadState->linkClient, 4);
  if (launchTime == 0) return 0;
  int queued;
  if (level == ScreenPlaybackLevel::chain)
    queued = chipnomadQueuePlaybackStartChain(chipnomadState, trackIdx, songRow, chainRow, loop, launchTime);
  else if (level == ScreenPlaybackLevel::phrase)
    queued = chipnomadQueuePlaybackStartPhrase(chipnomadState, trackIdx, songRow, chainRow, loop, launchTime);
  else
    queued = chipnomadQueuePlaybackStartSongAtTime(chipnomadState, songRow, chainRow, loop, launchTime);
  if (!queued) {
    screenMessage(MESSAGE_TIME_ERROR, "Playback start failed");
    return -1;
  }
  screenMessage(MESSAGE_TIME, "Link: waiting for downbeat");
  return 1;
}

void appStartPlayback(ScreenPlaybackLevel level, int track, int songRow, int chainRow) {
  if (!chipnomadState) return;
  if (level != ScreenPlaybackLevel::song && level != ScreenPlaybackLevel::chain &&
      level != ScreenPlaybackLevel::phrase) {
    screenMessage(MESSAGE_TIME_ERROR, "Invalid playback mode");
    return;
  }
  if (level == ScreenPlaybackLevel::phrase &&
      chipnomadState->project.viewMode == ViewMode::simplified)
    level = ScreenPlaybackLevel::chain;
  chipnomadQueuePlaybackStop(chipnomadState);
  waveformDisplayInvalidate();
  waveformDisplayRefresh();
  if (queueLinkAlignedStart(songRow, chainRow, 1, level, track)) return;
  int queued = level == ScreenPlaybackLevel::song
    ? chipnomadQueuePlaybackStartSong(chipnomadState, songRow, chainRow, 1)
    : level == ScreenPlaybackLevel::chain
      ? chipnomadQueuePlaybackStartChain(chipnomadState, track, songRow, chainRow, 1)
      : chipnomadQueuePlaybackStartPhrase(chipnomadState, track, songRow, chainRow, 1);
  if (!queued) screenMessage(MESSAGE_TIME_ERROR, "Playback start failed");
}

/**
* @brief Handle play/stop key commands
*
* @param keys Pressed keys
* @param tapCount number of taps
* @return int 0 - input not handled, 1 - input handled
*/
static int inputPlayback(int keys, int tapCount) {
  if (!chipnomadState) return 0;

  const PlaybackStatus* playback = chipnomadGetPlaybackStatus(chipnomadState);
  int isPlaying = playback->isPlaying;
  ScreenPlaybackLevel playbackLevel = screenGetPlaybackLevel(currentScreen);

  // Play song/chain/phrase depending on the screen's playback level
  if (!isPlaying && keys == keyPlay) {
    if (playbackLevel == ScreenPlaybackLevel::none) {
      return 0; // This screen doesn't support playback
    }

    chipnomadQueuePlaybackStop(chipnomadState);
    waveformDisplayInvalidate();
    waveformDisplayRefresh();
    LoopRange range = screenGetLoopRange(currentScreen);

    if (playbackLevel == ScreenPlaybackLevel::song) {
      int startRow = range.enabled ? range.startSongRow : *pSongRow;
      if (!queueLinkAlignedStart(startRow, 0, 1))
        chipnomadQueuePlaybackStartSong(chipnomadState, startRow, 0, 1);
      applyLoopRange();
    } else if (playbackLevel == ScreenPlaybackLevel::chain) {
      int startRow = range.enabled ? range.startChainRow : *pChainRow;
      if (!queueLinkAlignedStart(*pSongRow, startRow, 1, playbackLevel, *pSongTrack))
        chipnomadQueuePlaybackStartChain(chipnomadState, *pSongTrack, *pSongRow, startRow, 1);
      applyLoopRange();
    } else if (playbackLevel == ScreenPlaybackLevel::phrase) {
      if (chipnomadState->project.viewMode == ViewMode::simplified) {
        // Simplified pattern view: PLAY follows the project's playhead mode
        // through the chain-mode walker — "Loop: PAT" walks the whole
        // pattern, "Loop: BAR" loops the viewed bar. (Phrase-level playback
        // would loop a single phrase and ignore the playhead mode.)
        if (!queueLinkAlignedStart(*pSongRow, *pChainRow, 1, ScreenPlaybackLevel::chain, *pSongTrack))
          chipnomadQueuePlaybackStartChain(chipnomadState, *pSongTrack, *pSongRow, *pChainRow, 1);
      } else if (!queueLinkAlignedStart(*pSongRow, *pChainRow, 1, playbackLevel, *pSongTrack)) {
        chipnomadQueuePlaybackStartPhrase(chipnomadState, *pSongTrack, *pSongRow, *pChainRow, 1);
      }
      applyLoopRange();
    }
    return 1;
  }
  // Play song from music screens (Shift+Play)
  else if (!isPlaying && keys == (keyPlay | keyShift)) {
    if (playbackLevel == ScreenPlaybackLevel::none) {
      return 0; // This screen doesn't support playback
    }

    chipnomadQueuePlaybackStop(chipnomadState);
    waveformDisplayInvalidate();
    waveformDisplayRefresh();
    LoopRange range = screenGetLoopRange(currentScreen);

    if (playbackLevel == ScreenPlaybackLevel::song) {
      int startRow = range.enabled ? range.startSongRow : *pSongRow;
      if (!queueLinkAlignedStart(startRow, 0, 1))
        chipnomadQueuePlaybackStartSong(chipnomadState, startRow, 0, 1);
      applyLoopRange();
    } else if (playbackLevel == ScreenPlaybackLevel::chain || playbackLevel == ScreenPlaybackLevel::phrase) {
      int startChainRow = range.enabled ? range.startChainRow : *pChainRow;
      if (!queueLinkAlignedStart(*pSongRow, startChainRow, 1))
        chipnomadQueuePlaybackStartSong(chipnomadState, *pSongRow, startChainRow, 1);
      applyLoopRange();
    }
    return 1;
  }
  // Stop playback
  else if (isPlaying && keys == keyPlay) {
    chipnomadQueuePlaybackStop(chipnomadState);
    return 1;
  }
  return 0;
}

/**
* @brief App input handler. Handles app-wide commands and then forwards the call to the current screen
*
* @param isKeyDown whether this is a key press (1) or key release (0)
* @param keys Pressed buttons
* @param tapCount number of taps
*/
static bool inputBranchNavigation(int keys) {
  if (keys != (keyShift | keyLeft) && keys != (keyShift | keyRight)) return false;
  int column = -1;
  if (currentScreen == &screenProject || currentScreen == &screenSettings ||
      currentScreen == &screenProjectTuning || currentScreen == &screenLinkOptions ||
      currentScreen == &screenSyncOut ||
      currentScreen == &screenControlsSettings || currentScreen == &screenAudioSettings || currentScreen == &screenSynthSettings || currentScreen == &screenMixerSettings ||
      currentScreen == &screenGraphicsSettings || currentScreen == &screenBackgroundSettings || currentScreen == &screenTrackVisuals ||
      currentScreen == &screenMidi || currentScreen == &screenMidiChannelMap ||
      currentScreen == &screenMidiCC) column = 1;
  else if (currentScreen == &screenGroove) column = 3;
  else if (currentScreen == &screenModulation ||
           (currentScreen == &screenInsertFX && !screenInsertFXIsMaster())) column = 4;
  else if (currentScreen == &screenAYWavetable) column = 5;
  if (column < 0) return false;
  // In the simplified view there is no Chain screen: the spine skips it so
  // SHIFT+RIGHT/LEFT never lands on chain-screen artifacts (bug report: the
  // "C" map node led to garbage values). Classic spine:
  //   Mixer, Song, Chain, Phrase, Instrument, Table
  // Simplified spine (Chain slot re-routes to Song):
  //   Mixer, Song, Song*, Phrase, Instrument, Table — stepping from
  //   Mixer→Song→Phrase works because the Song screen's own SHIFT+RIGHT goes
  //   straight to Phrase in simplified view; stepping LEFT from Phrase lands
  //   on Song (its own SHIFT+LEFT also returns to Song).
  // Classic extra guard: the Chain screen indexes chains[] with
  // song[*pSongRow][*pSongTrack], so stepping into it while the Song cursor
  // sits on an EMPTY cell (e.g. SHIFT+UP to Project from an empty song row,
  // then SHIFT+RIGHT) dereferences chains[32767] and shows the "CHAIN 7FFF"
  // garbage screen (bug report: nonexistent chain filled with 000 phrases).
  // Re-route to Song in that case — the Song screen's own SHIFT+RIGHT
  // already blocks empty cells with "Enter a chain".
  const bool simplified =
      chipnomadState->project.viewMode == ViewMode::simplified || canonicalSimplifiedActive;
  const AppScreen* spine[] = {&screenMixer, &screenSong,
                              simplified ? &screenSong : &screenChain,
                              &screenPhrase, &screenInstrument, &screenTable};
  column += keys & keyRight ? 1 : -1;
  if (column > 5) column = 5;
  if (!simplified && spine[column] == &screenChain && pSongRow && pSongTrack &&
      *pSongRow >= 0 && *pSongRow < PROJECT_MAX_LENGTH && *pSongTrack >= 0 &&
      *pSongTrack < PROJECT_MAX_TRACKS &&
      chipnomadState->project.song[*pSongRow][*pSongTrack] == EMPTY_VALUE_16) {
    // Empty cell under the Song cursor: the Chain screen has nothing to
    // show. Land on the Song screen instead.
    spine[column] = &screenSong;
  }
  chipnomadQueuePlaybackStopPreview(chipnomadState, *pSongTrack);
  screenMessage(0, "");
  screenSetup(spine[column], column >= 4 ? cInstrument : -1);
  return true;
}

static void appInput(int isKeyDown, int keys, int tapCount) {
  editHistoryGesture(keys != 0);
  EditHistoryScope history("Editor");
  // Stop phrase row and preview. While the sample settings screen is doing
  // a LAZY full-sample playback (tap PLAY toggles it), the PLAY release
  // must not kill the preview - the screen owns the preview's lifetime.
  if (chipnomadGetPlaybackStatus(chipnomadState)->tracks[*pSongTrack].mode == PlaybackMode::phraseRow && keys == 0 &&
      !sampleLazyPlaybackActive) {
    chipnomadQueuePlaybackStop(chipnomadState);
  }
  // Let screen handle input first, then try global playback if not handled.
  // A local action may intentionally navigate; never let that same press fall
  // through to a global action on the destination screen.
  const AppScreen* inputScreen = currentScreen;
  const bool branchHandled = isKeyDown && inputBranchNavigation(keys);
  const bool screenHandled = !branchHandled &&
    currentScreen->onInput(isKeyDown, keys, tapCount);
  if (!branchHandled && !screenHandled && currentScreen == inputScreen && isKeyDown)
    inputPlayback(keys, tapCount);
  // The UI owns Project. Coalesce edits into one snapshot for the next audio tick.
  // Popup choices (including native presets) commit on release. Publish those
  // edits too, even if no further button is pressed while the song plays.
  audioProjectDirty = 1;
}


#define AUTOSAVE_INTERVAL_FRAMES (60 * 60) // 1 minute at 60 FPS

static int autosaveCounter = 0;

///////////////////////////////////////////////////////////////////////////////
//

void appResetInputState(void) {
  screenCancelNoteZoom();
  if (currentScreen == &screenFileBrowser) fileBrowserStopHeldPreview();
  pressedButtons = 0;
  tapTimerCount = 0;
  tapButton = 0;
  tapCount = 0;
  keyRepeatCount = 0;
  quickHelpSelectHeld = 0;
  quickHelpSelectAlone = 0;
}

int appTapSequenceOpen(int button) {
  return tapButton == button && tapTimerCount > 0;
}

// Moves an autosave that failed to load to autosave.cct.unreadable (or
// .unreadable-2, -3, ...) so later autosaves cannot overwrite it.
static int keepAutosave(const char* suffix) {
  char autosave[PATH_LENGTH + 1];
  snprintf(autosave, sizeof(autosave), "%s", getAutosavePath());
  char keepPath[PATH_LENGTH + 32];
  for (int n = 1; n < 100; ++n) {
    if (n == 1) snprintf(keepPath, sizeof(keepPath), "%s.%s", autosave, suffix);
    else snprintf(keepPath, sizeof(keepPath), "%s.%s-%d", autosave, suffix, n);
    FILE* existing = fopen(keepPath, "rb");
    if (existing) {
      fclose(existing);
      continue;
    }
    return rename(autosave, keepPath) == 0;
  }
  return 0;
}

static bool projectActive = false;
static bool unopenedAutosave = true;

static int autosaveProject(void) {
  if (!appHasProject()) return 0;
  if (autosaveKept < 0) return 1; // The old autosave is still in place
  // OPEN/NEW never parse the previous autosave. Preserve it before the first
  // overwrite, including unreadable files that CONTINUE has not examined.
  if (unopenedAutosave) {
    FILE* previous = fopen(getAutosavePath(), "rb");
    if (previous) {
      fclose(previous);
      if (!keepAutosave("previous")) {
        screenMessage(MESSAGE_TIME_ERROR, "Cannot preserve previous autosave");
        return 1;
      }
    }
    unopenedAutosave = false;
  }
  const int result = projectSave(&chipnomadState->project, getAutosavePath());
  if (result != 0)
    screenMessage(MESSAGE_TIME_ERROR, "%s", projectFileError);
  return result;
}

/**
* @brief Prepare the title UI without loading a project or opening audio devices.
*/
void appSetup(void) {
  shownBlendErrorCount = 0;
  StartupTiming timing("app setup without project");
  projectActive = false;
  unopenedAutosave = true;
  autosaveLoadFailed = 0;
  autosaveKept = 0;
  autosaveCounter = 0;
  appResetBatteryInfo();
  playbackCounterTicks = 0;
  playbackCounterMicros = 0;
  playbackCounterStartMicros = 0;
  playbackCounterPreviousTicks = 0;
  playbackCounterWasPlaying = false;
  // Registered before anything else touches MIDI: chipnomad_lib's engine
  // path (applyVoiceEvents/chipnomadMidiPanic) now goes through the router,
  // which does nothing until a backend is registered.
#ifdef ANDROID_BUILD
  midiRouterSetBackend(midiBackendAndroidGet());
#elif defined(WEB_BUILD)
  midiRouterSetBackend(midiBackendWebGet());
#else
  midiRouterSetBackend(midiBackendDesktopGet());
#endif
#ifdef PORTMASTER_BUILD
  launchpadInvalidateLeds();
#endif

  // LOGD("--- ChipNomad started ---");
  // Initialize default key mappings if not loaded from settings
  if (appSettings.keyMapping.keyUp[0].deviceType == InputDeviceType::none
#ifdef CCT_CONSOLE_CONTROLS
      && appSettings.keyMapping.keyUp[1].deviceType == InputDeviceType::none
      && appSettings.keyMapping.keyUp[2].deviceType == InputDeviceType::none
#endif
  ) {
    inputInitDefaultKeyMapping();
  }
#ifndef CCT_CONSOLE_CONTROLS
  if (appSettings.keyMapping.keyMotionLive[0].deviceType == InputDeviceType::none) {
    appSettings.keyMapping.keyMotionLive[0] = (InputCode){InputDeviceType::keyboard, BTN_L1};
    if (appSettings.keyMapping.keyMotionRecord[0].deviceType == InputDeviceType::none ||
        (appSettings.keyMapping.keyMotionRecord[0].code == BTN_R2 && appSettings.keyMapping.keyMotionErase[0].code == BTN_L2)) {
      appSettings.keyMapping.keyMotionRecord[0] = (InputCode){InputDeviceType::keyboard, BTN_L2};
      appSettings.keyMapping.keyMotionErase[0] = (InputCode){InputDeviceType::keyboard, BTN_R2};
    }
  }
#endif
#ifdef CCT_CONSOLE_CONTROLS
  const bool controlsConflict = !consoleInput::migrate(appSettings.keyMapping);
  consoleButtons.clear();
#endif

  // Keyboard input reset
  appResetInputState();
  motionRecordHeld = 0;
  motionEraseHeld = 0;
  motionLiveHeld = 0;
  motionLiveLatched = 0;
  for (auto& sequence : midiRecordAccepted) sequence = 0;
  quickHelpSelectHeld = 0;
  quickHelpSelectAlone = 0;
  updateMotionRecordMode();

  // Clear screen
  backgroundInit();
  gfxSetBgColor(appSettings.colorScheme.background);
  gfxClear();

  // Initialize waveform display
  waveformDisplayInit();
  monitorDisplayInit();

  // Create ChipNomad state
  chipnomadState = chipnomadCreate();
  if (!chipnomadState) {
    // Handle error - for now just exit
    return;
  }

  screensInitAll();
  screenSetup(&screenTitle, 0);
#ifdef CCT_CONSOLE_CONTROLS
  const int controlsRecovery = screenKeyMappingRecoveryRequested();
  if (controlsRecovery || controlsConflict)
    screenSetup(&screenKeyMapping, controlsRecovery | (controlsConflict ? 2 : 0));
#endif
}

int appHasProject(void) { return projectActive; }

int appContinueProject(void) {
  StartupTiming timing("continue including engine activation");
  if (projectActive) return 0;
  Project replacement;
  projectInit(&replacement);
  // Restore only after CONTINUE. Never autosave a placeholder from the title.
  int projectLoaded = 0;
  bool legacySimplified = false;
  FILE* autosaveCheck = fopen(getAutosavePath(), "rb");
  int autosaveExists = autosaveCheck != NULL;
  if (autosaveCheck) fclose(autosaveCheck);
  if (projectLoad(&replacement, getAutosavePath()) == 0) {
    projectLoaded = 1;
    legacySimplified = replacement.viewMode == ViewMode::simplified;
    if (legacySimplified &&
        convertPatternsToChains(&replacement) != 0) {
      snprintf(projectFileError, 40, "Simplified import: slots full");
      projectLoaded = 0;
    }
  }
  // Only a genuine parse failure is worth warning about - no autosave yet
  // (first launch) is normal and falls through to the demo silently.
  autosaveLoadFailed = autosaveExists && !projectLoaded;
  // Never autosave over a file that failed to load: set it aside first so
  // the work in it can still be recovered.
  if (autosaveLoadFailed) autosaveKept = keepAutosave("unreadable") ? 1 : -1;
  if (autosaveLoadFailed) {
    projectFree(&replacement);
    return 1;
  }
#ifdef WEB_BUILD
  const char* defaultProject = "/projects/grieg-mountain-king-fm.cct";
#else
  const char* defaultProject = "projects/grieg-mountain-king-fm.cct";
#endif
  if (!projectLoaded && projectLoad(&replacement, defaultProject) == 0) {
    projectLoaded = 1;
    extractFilenameWithoutExtension(defaultProject, appSettings.projectFilename, FILENAME_LENGTH + 1);
  }
  if (!projectLoaded) projectInitAY(&replacement);
  legacySimplified = legacySimplified || replacement.viewMode == ViewMode::simplified;
  if (replacement.viewMode == ViewMode::simplified && convertPatternsToChains(&replacement) != 0) {
    snprintf(projectFileError, 40, "Simplified import: slots full");
    projectFree(&replacement);
    return 1;
  }
  unopenedAutosave = false;
  audioManager.replaceProject(&replacement);
  grooveboxEditorActive = false;
  canonicalSimplifiedActive = legacySimplified || appSettings.defaultViewMode == 1;
  screensInitAll();
  return 0;
}

void appActivateProject(void) {
  editHistoryClear();
  StartupTiming timing("engine and audio/MIDI devices");
  if (projectActive) return;
  projectActive = true;
  midiAuditionInstrument = cInstrument;
  midiAuditionFollowsInstrument = false;
  autosaveCounter = 0;

  playbackInit(&chipnomadState->playbackState, &chipnomadState->project);

  // Set mix volume from settings
  chipnomadState->mixVolume = appSettings.mixVolume;
  chipnomadState->aySampleDithering = appSettings.aySampleDithering;

  // Initialize audio system
  { StartupTiming engineTiming("synths and effects");
    chipnomadInitChips(chipnomadState, appSettings.audioSampleRate, NULL);
  }
  chipnomadSetQuality(chipnomadState, (ChipNomadQuality)appSettings.quality);
  chipnomadSetBraidsSettings(chipnomadState, appSettings.braidsBits,
    appSettings.braidsDrift, appSettings.braidsSignature,
    appSettings.braidsSignatureSeed);
  audioOutputSelect(appSettings.audioOutputDeviceName);
  if (audioManager.start(appSettings.audioSampleRate, appSettings.audioBufferSize) &&
      appSettings.audioOutputDeviceName[0]) {
    audioOutputSelect("");
    if (!audioManager.start(appSettings.audioSampleRate, appSettings.audioBufferSize)) {
      appSettings.audioOutputDeviceName[0] = 0;
      settingsSave();
    }
  }
  // Audio input: enumerate capture devices and re-arm the ones saved in
  // settings (Phase 4). Monitor state comes from settings too.
  if (appSettings.audioInputEnabled) {
    audioInputManager.reconfigureRate(appSettings.audioSampleRate);
    audioInputManager.enumerate();
    syncArmedDevicesFromSettings();
  }
  audioInputManager.setMonitor(appSettings.audioInputEnabled ? appSettings.audioInputMonitor : 0);

  int savedInputPort = findMidiPortByName(1, appSettings.midiInputDeviceName);
  if (savedInputPort >= 0 && midiRouterOpenInput(savedInputPort) == 0) appSettings.midiInputDevice = savedInputPort;
  int savedOutputPort = findMidiPortByName(0, appSettings.midiOutputDeviceName);
  if (savedOutputPort >= 0 && midiRouterOpenOutput(savedOutputPort) == 0) appSettings.midiOutputDevice = savedOutputPort;
  midiRouterSetChannelInstrumentMap(chipnomadState->midiRouter, appSettings.midiChannelInstrument);
  linkClientSetTransportSync(chipnomadState->linkClient, appSettings.linkTransport);
  midiRouterSetSyncOutput(chipnomadState->midiRouter, appSettings.midiSendClock, appSettings.midiSendTransport);
  midiRouterSetOutputDelayMs(appSettings.midiOutputDelayMs);
  midiRouterSetClockMode(chipnomadState->midiRouter,
    appSettings.clockSource == ClockSource::midiClock ? MidiClockMode::slave : MidiClockMode::off);
  // Ableton Link: restore the saved selection. Connect happens on demand
  // (Project screen Connect button / entering Link mode), not at startup,
  // so a cold launch never touches the network.
  if (appSettings.clockSource == ClockSource::link) {
    linkClientSelect(chipnomadState->linkClient);
  } else {
    linkClientDeselect(chipnomadState->linkClient);
  }
  resetLinkPhaseFollowing();
  resetMidiClockPhaseFollowing();

}

#ifdef WEB_BUILD
extern "C" EMSCRIPTEN_KEEPALIVE int webSaveProject(const char* path) {
  if (!appHasProject() || !chipnomadState || !path || !path[0]) return 1;
  return projectSave(&chipnomadState->project, path);
}

extern "C" EMSCRIPTEN_KEEPALIVE int webSaveBrowserState() {
  if (!chipnomadState) return 1;
  const int projectResult = autosaveProject();
  const int settingsResult = settingsSave();
  return projectResult ? projectResult : settingsResult;
}
#endif

/**
* @brief Release all resources before closing the application
*/
void appCleanup(void) {
  editHistoryClear();
  projectActive = false;
  backgroundCleanup();
  audioManager.stop();
  soundbankShutdown();
  // Explicitly flush and close MIDI I/O rather than relying on process exit:
  // the output port owns a worker thread that must be stopped and joined
  // cleanly, and any still-sounding note must get a Note Off while the port
  // is still open.
  chipnomadMidiPanic(chipnomadState);
  midiIoLaunchpadStop();
  midiRouterCloseInput();
  midiRouterCloseOutput();
  midiRouterResetHeldNotes(chipnomadState->midiRouter);
  chipnomadDestroy(chipnomadState);
  chipnomadState = NULL;
}

/**
* @brief Main draw function. Draws playback status
*/
void appDraw(void) {
  const ColorScheme cs = appSettings.colorScheme;

  const bool trackerBackground = currentScreen && currentScreen != &screenTitle &&
    currentScreen != &screenGroovebox;
  monitorDisplaySetActive(monitorNeeded() || (trackerBackground && backgroundNeedsAudio()));
  mainLoopSetTargetFps(monitorDisplayActive() ? appSettings.waveformRefreshHz : 30);
  monitorDisplayUpdate();
  if (trackerBackground && backgroundTick(monitorDisplayMixSamples(), AUDIO_MONITOR_SAMPLES)) {
    gfxSetBgColor(appSettings.colorScheme.background);
    if (charEditIsOpen()) charEditRedraw();
    else currentScreen->fullRedraw();
  }
  screenDraw();
  updateMidiAuditionInstrument();

  if (charEditIsOpen()) return;

  if (currentScreen == &screenTitle ||
      currentScreen == &screenSelectionPopup || currentScreen == &screenMidiCC) return;

  if (!chipnomadState) return;

  const bool groovebox = currentScreen == &screenGroovebox;
  const bool mixerClip = currentScreen == &screenMixer && screenMixerGetPage() == 0 &&
    chipnomadState->audioOverload;
  if (!groovebox) {
    scopeDisplayDraw();
    if (!mixerClip) pianoDisplayDraw();
  }
  waveformDisplayRefresh();

  ScreenOverlayCoordinates sidebar;
  if (mixerClip) {
    gfxSetBgColor(cs.background);
    gfxClearRect(34, 11, 6, 4);
    gfxSetFgColor(cs.warning);
    gfxPrint(34, 12, "CLIP!");
  }
  const PlaybackStatus* playback = chipnomadGetPlaybackStatus(chipnomadState);
  if (!groovebox) {
    batteryDisplayDraw();
    drawPlaybackCounter(playback);
  }

  // Tracks
  char digit[2] = "0";
  for (int c = 0; c < chipnomadState->project.tracksCount; c++) {
    // Draw mute/solo indicator to the left of track number
    gfxSetFgColor(cs.textTitles);
    if (audioManager.trackStates[c] == TRACK_MUTED) {
      gfxPrint(34, 3 + c, "M");
    } else if (audioManager.trackStates[c] == TRACK_SOLO) {
      gfxPrint(34, 3 + c, "S");
    } else {
      gfxPrint(34, 3 + c, " "); // Clear indicator
    }

    // Keep the clipping source visible on every screen, not only in the mixer.
    int useOverloadColor = (chipnomadState->trackClipping[c] > 0);
    gfxSetFgColor(useOverloadColor ? cs.warning :
      (*pSongTrack == c ? cs.textDefault : cs.textInfo));
    digit[0] = c + 49;
    gfxPrint(35, 3 + c, digit);

    // Draw waveform between track number and note
    gfxSetFgColor(cs.textInfo);
    const bool song = currentScreen == &screenSong;
    Bitmap* waveformBitmap = song ? waveformDisplayGetSongBitmap(c) : waveformDisplayGetBitmap(c);
    const int waveformCol = song ? 31 : 36;
    gfxClearRect(waveformCol, 3 + c, song ? 3 : 1, 1);
    if (waveformBitmap) {
      gfxDrawBitmap(waveformBitmap, waveformCol, 3 + c);
    }

    uint8_t note = playback->tracks[c].note.pitchFinal;
    const char* noteStr = noteName(&chipnomadState->project, note);

    // Use warning color if track warning is active
    int useWarningColor = (appSettings.pitchConflictWarning && chipnomadState->trackWarnings[c] > 0);

    gfxSetFgColor(useWarningColor ? cs.warning :
      (noteStr[0] == '-' ? cs.textEmpty : cs.textValue));
      gfxPrint(37, 3 + c, noteStr);
  }

  int realtimeOverflow = chipnomadGetMotionRecordOverflow() ||
    chipnomadGetCommandOverflow(chipnomadState) || chipnomadGetRenderBufferOverflow(chipnomadState) ||
    chipnomadGetMidiRecordOverflow(chipnomadState);
  if (motionEraseHeld) {
    gfxSetFgColor(cs.warning);
    gfxPrint(39, 19, "x");
  } else if (motionRecordHeld) {
    gfxSetFgColor(realtimeOverflow ? cs.warning : cs.textTitles);
    gfxPrint(39, 19, realtimeOverflow ? "!" : "*");
  } else if (motionLiveActive()) {
    gfxSetFgColor(cs.textTitles);
    gfxPrint(39, 19, "~");
  } else {
    gfxPrint(39, 19, " ");
  }
}

/**
* @brief Main event handler
*
* @param event Event
* @param value Event value
* @param userdata Arbitraty event data
*/

// An audio device was unplugged or its stream died (SDL_AUDIODEVICEREMOVED).
// Audio interfaces often take the output down with them, so rebuild the whole
// audio handler: stop any active capture recording, drop armed inputs, close
// and re-enumerate capture, then reopen the output device. The helper box
// shows an animated notice while the restart runs.
static void refreshAudioDevices(bool showNotification) {
  if (!appHasProject()) return;
  if (showNotification) screenNotifyAudioRestart();
  audioInputManagerStopRecording();
  audioInputManager.disarmAll();
  if (!audioManager.refreshDevices || audioManager.refreshDevices()) {
    screenMessage(MESSAGE_TIME_ERROR, "Audio refresh failed");
    return;
  }
  if (appSettings.audioInputEnabled) {
    audioInputManager.enumerate();
    syncArmedDevicesFromSettings();
  }
}

static void appOnNormalizedEvent(MainLoopEventData eventData);
bool appStickUsedForMapping(int stick, int direction) {
  const KeyMapping& mapping = appSettings.keyMapping;
  const InputCode* rows[] = {
    mapping.keyUp, mapping.keyDown, mapping.keyLeft, mapping.keyRight,
    mapping.keyEdit, mapping.keyOpt, mapping.keyPlay, mapping.keyShift,
    mapping.keyMotionLive, mapping.keyMotionRecord, mapping.keyMotionErase,
    mapping.keyUndo, mapping.keyRedo
  };
  const int first = gamepadStickLeftUp + stick * 4;
  for (const InputCode* row : rows)
    for (int slot = 0; slot < 3; ++slot)
      if (row[slot].deviceType == InputDeviceType::gamepad &&
          row[slot].code >= first && row[slot].code < first + 4 &&
          (direction < 0 || row[slot].code == first + direction)) return true;
  return false;
}

void appOnEvent(MainLoopEventData eventData) {
#ifdef CCT_CONSOLE_CONTROLS
  if (eventData.type == MainLoopEvent::inputSourceReleased) {
    consoleButtons.release(static_cast<InputDeviceType>(eventData.data.value),
      [](InputCode input) {
        MainLoopEventData release{};
        release.type = MainLoopEvent::keyUp;
        release.data.input = input;
        appOnNormalizedEvent(release);
      });
    return;
  }
  if (eventData.type == MainLoopEvent::keyDown || eventData.type == MainLoopEvent::keyUp) {
    if (!consoleButtons.update(eventData.data.input, eventData.type == MainLoopEvent::keyDown)) return;
  }
#endif
  appOnNormalizedEvent(eventData);
}

static void appOnNormalizedEvent(MainLoopEventData eventData) {
  static int dPadMask = keyLeft | keyRight | keyUp | keyDown;
  static int doubleTapMask = keyEdit | keyOpt | keyUnmapped | keyPlay;

  switch (eventData.type) {
  case MainLoopEvent::inputSourceReleased:
    break;
  case MainLoopEvent::keyDown: {
    int value = inputCodeToKey(eventData.data.input);
    int rawInputActive = inputRawCallback != NULL;

    // Call raw input callback if set (for key mapping screen)
    if (inputRawCallback) {
      inputRawCallback(eventData.data.input, 1);
#ifdef CCT_CONSOLE_CONTROLS
      break;
#endif
    }

    if (quickHelpSelectHeld && !rawInputActive && value != keyShift) quickHelpSelectAlone = 0;

    if (!rawInputActive && editHistoryInput(eventData.data.input, true)) {
      screenCancelNoteZoom();
      break;
    }
#ifdef DESKTOP_BUILD
    // After the quick-help-alone bookkeeping above (it must see every key,
    // even ones key jazz fully consumes below - otherwise releasing Shift
    // after e.g. Shift+S to type an uppercase S would wrongly open Quick
    // Help, since that key never reached the normal pipeline to cancel it).
    if (currentScreen == &screenPhrase && phraseKeyJazzHandleRawKey(eventData.data.input, 1)) break;
    if (currentScreen == &screenSong && songKeyJazzHandleRawKey(eventData.data.input, 1)) break;
    if (currentScreen == &screenChain && chainKeyJazzHandleRawKey(eventData.data.input, 1)) break;
    if (currentScreen == &screenInstrument && instrumentKeyJazzHandleRawKey(eventData.data.input, 1)) break;
    if (keyJazzTextHandleRawKey(eventData.data.input, 1, currentScreen)) break;
#endif

    if (!rawInputActive && (isMotionRecordTrigger(eventData.data.input) ||
        (eventData.data.input.deviceType == InputDeviceType::logical && eventData.data.input.code == keyMotionRecord))) {
      motionRecordHeld = 1;
      updateMotionRecordMode();
      break;
    }
    int liveInputMask = motionLiveInputMask(eventData.data.input);
    if (!rawInputActive && liveInputMask) {
      if (!motionLiveHeld && appSettings.stickLiveMode == StickLiveMode::toggle)
        motionLiveLatched = !motionLiveLatched;
      motionLiveHeld |= liveInputMask;
      updateMotionRecordMode();
      break;
    }
    if (!rawInputActive && (isMotionEraseTrigger(eventData.data.input) ||
        (eventData.data.input.deviceType == InputDeviceType::logical && eventData.data.input.code == keyMotionErase))) {
      motionEraseHeld = 1;
      updateMotionRecordMode();
      break;
    }

#ifdef CCT_CONSOLE_CONTROLS
    if (value == keyUnmapped) {
      if (currentScreen == &screenKeyMapping) screenKeyMappingUnmappedInput(eventData.data.input, 1);
      break;
    }
#else
    if (value == keyUnmapped && currentScreen != &screenKeyMapping) break;
#endif

    // Ignore duplicate downs. SDL keyboard repeat is filtered by the platform
    // loop, but this also protects tap detection from duplicate device events.
    if (pressedButtons & value) break;

    if (!rawInputActive && value == keyShift && pressedButtons == 0) {
      quickHelpSelectHeld = 1;
      quickHelpSelectAlone = 1;
    } else if (quickHelpSelectHeld) {
      quickHelpSelectAlone = 0;
    }

    pressedButtons |= value;

    // Multi-tap detection
    if (value & doubleTapMask) {
      if (value == tapButton && tapTimerCount > 0) {
        // Same button pressed again within timer - increment tap count
        tapCount++;
      } else {
        // First tap or different button - start new tap sequence
        tapButton = value;
        tapCount = 1;
      }
      tapTimerCount = appSettings.doubleTapFrames;
    } else {
      // Non-multi-tap button pressed - reset tap state
      tapButton = 0;
      tapCount = 1;
      tapTimerCount = 0;
    }

    if (value & dPadMask) {
      // Key repeats are only applicable to d-pad
      keyRepeatCount = appSettings.keyRepeatDelay;
      // As we don't support multiple d-pad keys, keep only the last pressed one
      pressedButtons = (pressedButtons & ~dPadMask) | value;
    }
    currentInput = eventData.data.input;
    appInput(1, pressedButtons, tapCount);
    currentInput = (InputCode){InputDeviceType::none, 0};

    break;
  }
  case MainLoopEvent::keyUp: {
    if (!inputRawCallback && editHistoryInput(eventData.data.input, false)) break;
#ifdef DESKTOP_BUILD
    if (currentScreen == &screenPhrase && phraseKeyJazzHandleRawKey(eventData.data.input, 0)) break;
    if (currentScreen == &screenSong && songKeyJazzHandleRawKey(eventData.data.input, 0)) break;
    if (currentScreen == &screenChain && chainKeyJazzHandleRawKey(eventData.data.input, 0)) break;
    if (currentScreen == &screenInstrument && instrumentKeyJazzHandleRawKey(eventData.data.input, 0)) break;
    if (keyJazzTextHandleRawKey(eventData.data.input, 0, currentScreen)) break;
#endif
    int value = inputCodeToKey(eventData.data.input);
    int rawInputActive = inputRawCallback != NULL;

    // Call raw input callback if set (for key mapping screen)
    if (inputRawCallback) {
      inputRawCallback(eventData.data.input, 0);
#ifdef CCT_CONSOLE_CONTROLS
      break;
#endif
    }

    if (!rawInputActive && (isMotionRecordTrigger(eventData.data.input) ||
        (eventData.data.input.deviceType == InputDeviceType::logical && eventData.data.input.code == keyMotionRecord))) {
      motionRecordHeld = 0;
      updateMotionRecordMode();
      break;
    }
    int liveInputMask = motionLiveInputMask(eventData.data.input);
    if (!rawInputActive && liveInputMask) {
      motionLiveHeld &= ~liveInputMask;
      updateMotionRecordMode();
      break;
    }
    if (!rawInputActive && (isMotionEraseTrigger(eventData.data.input) ||
        (eventData.data.input.deviceType == InputDeviceType::logical && eventData.data.input.code == keyMotionErase))) {
      motionEraseHeld = 0;
      updateMotionRecordMode();
      break;
    }

#ifdef CCT_CONSOLE_CONTROLS
    if (value == keyUnmapped) {
      if (currentScreen == &screenKeyMapping) screenKeyMappingUnmappedInput(eventData.data.input, 0);
      break;
    }
#else
    if (value == keyUnmapped && currentScreen != &screenKeyMapping) break;
#endif

    pressedButtons &= ~value;

    appInput(0, pressedButtons, 0);

    if (!rawInputActive && value == keyShift && quickHelpSelectHeld &&
        quickHelpSelectAlone && pressedButtons == 0 && appSettings.quickHelpReleaseSeen < 5) {
      appSettings.quickHelpReleaseSeen++;
      screenQuickHelpOpen(currentScreen);
    }
    if (value == keyShift) quickHelpSelectHeld = 0;

    if (pressedButtons == 0) {
      // Clean untimed screen message when all keys are released
      screenMessage(0, "");
    }

    break;
  }
  case MainLoopEvent::gamepadAxes: {
    static bool held[8] = {};
    for (int direction = 0; direction < 8; ++direction) {
      const int stick = direction / 4;
      const int part = direction % 4;
      const int axis = stick * 2 + (part >= 2 ? 1 : 0);
      const float sign = part == 0 || part == 3 ? 1.0f : -1.0f;
      const float amount = eventData.data.axes[axis] * sign;
      const bool down = amount > (held[direction] ? 0.35f : 0.5f);
      if (down == held[direction]) continue;
      held[direction] = down;
      if (!inputRawCallback && !appStickUsedForMapping(stick, part)) continue;
      MainLoopEventData button{};
      button.type = down ? MainLoopEvent::keyDown : MainLoopEvent::keyUp;
      button.data.input = {InputDeviceType::gamepad, gamepadStickLeftUp + direction};
      appOnEvent(button);
    }
    const bool leftMapped = appStickUsedForMapping(0);
    const bool rightMapped = appStickUsedForMapping(1);
    chipnomadSetLiveStickAxes(leftMapped ? 0 : eventData.data.axes[0],
                              leftMapped ? 0 : eventData.data.axes[1],
                              rightMapped ? 0 : eventData.data.axes[2],
                              rightMapped ? 0 : eventData.data.axes[3]);
    break;
  }
  case MainLoopEvent::midiInput:
    if (chipnomadState && chipnomadState->sampleRate > 0) {
      updateMidiAuditionInstrument();
      if (audioProjectDirty && chipnomadQueueProjectRefresh(chipnomadState)) audioProjectDirty = 0;
      const PlaybackStatus* playback = nullptr;
      midiRouterProcessInput(chipnomadState->midiRouter, midiAuditionInstrument, *pSongTrack,
        appSettings.midiAutoChannel ? appSettings.midiAutoChannel - 1 : -1,
        receiveMidiNote, &playback, midiAuditionTrack,
        selectionPopupHasMidiPreview() || fileBrowserHasMidiPreview());
    }
    break;
  case MainLoopEvent::tick: {
    if (chipnomadState) chipnomadServiceClapMainThread(chipnomadState);
#ifdef PORTMASTER_BUILD
    launchpadControlTick();
#endif
#ifdef CCT_CONSOLE_CONTROLS
    screenKeyMappingTick();
#endif
    if (chipnomadState && chipnomadState->sampleRate > 0) {
    soundbankPoll();
    int motionRecordChanged = 0;
    MotionRecordEvent motionRecordEvent;
    while (chipnomadConsumeMotionRecordEvent(&motionRecordEvent)) {
      if (motionRecordEvent.erase == motionRecordEraseMidiCC)
        motionRecordChanged |= eraseMidiCCAt(motionRecordEvent);
      else
        motionRecordChanged |= applyMotionRecordEvent(motionRecordEvent) == MotionRecordResult::changed;
    }
    if (motionRecordChanged) {
      editHistoryBarrier();
      projectModified = 1;
      audioProjectDirty = 1;
    }
    MidiRecordEvent midiRecordEvent;
    bool midiRecordChanged = false;
    while (chipnomadConsumeMidiRecordEvent(chipnomadState, &midiRecordEvent)) {
      if (midiRecordEvent.phrase >= PROJECT_MAX_PHRASES || midiRecordEvent.row >= 16) {
        chipnomadSetMotionRecordOverflow();
        screenMessage(MESSAGE_TIME_ERROR, "MIDI record: invalid phrase position");
        continue;
      }
      if (midiRecordEvent.track >= PROJECT_MAX_TRACKS) {
        chipnomadSetMotionRecordOverflow();
        screenMessage(MESSAGE_TIME_ERROR, "MIDI record: invalid track");
        continue;
      }
      uint32_t& accepted = midiRecordAccepted[midiRecordEvent.track];
      if (midiRecordEvent.sequence && (midiRecordEvent.eraseMask || midiRecordEvent.note == NOTE_OFF) &&
          accepted != midiRecordEvent.sequence) continue;
      if (accepted && midiRecordEvent.sequence == accepted &&
          midiRecordRevision[midiRecordEvent.track] != editHistoryRevision()) {
        if (midiRecordEvent.eraseMask) {
          screenMessage(MESSAGE_TIME_ERROR, "MIDI erase skipped: intervening edit");
          continue;
        }
        if (midiRecordEvent.replaceExisting)
          screenMessage(MESSAGE_TIME_ERROR, "MIDI erase skipped: intervening edit");
        midiRecordEvent.replaceExisting = false;
      }
      if (!midiRecordEvent.eraseMask && midiRecordEvent.note != NOTE_OFF)
        accepted = 0;
      {
        EditHistoryScope history("MIDI note", midiRecordEvent.sequence);
        if (!editHistoryCapture(EditObject::phrase, midiRecordEvent.phrase)) continue;
        Phrase& phrase = chipnomadState->project.phrases[midiRecordEvent.phrase];
        if (midiRecordEvent.eraseMask) {
          for (int row = 0; row < 16; ++row)
            if (midiRecordEvent.eraseMask & (1u << row)) midiRecordEraseNote(phrase.rows[row]);
          midiRecordChanged = true;
        } else if (!midiRecordApply(phrase.rows[midiRecordEvent.row], midiRecordEvent)) {
          chipnomadSetMotionRecordOverflow();
          screenMessage(MESSAGE_TIME_ERROR, "MIDI record: no free FX slot for DEL");
        } else {
          if (midiRecordEvent.note != NOTE_OFF) accepted = midiRecordEvent.sequence;
          midiRecordChanged = true;
        }
      }
      if (accepted == midiRecordEvent.sequence)
        midiRecordRevision[midiRecordEvent.track] = editHistoryRevision();
    }
    if (chipnomadGetMidiRecordOverflow(chipnomadState))
      screenMessage(MESSAGE_TIME_ERROR, "MIDI record overflow: notes lost");
    const auto* blendStatus = chipnomadGetPlaybackStatus(chipnomadState);
    if (blendStatus->blendErrorCount && blendStatus->blendErrorCount != shownBlendErrorCount) {
      screenMessage(MESSAGE_TIME_ERROR, blendStatus->blendError == BlendError::destination ?
        "BEG/END needs a continuous absolute FX" : "BEG: missing or changed END");
    }
    shownBlendErrorCount = blendStatus->blendErrorCount;
    if (midiRecordChanged) {
      projectModified = 1;
      audioProjectDirty = 1;
    }
    if ((motionRecordChanged || midiRecordChanged) && currentScreen == &screenPhrase)
      currentScreen->fullRedraw();
    if (audioProjectDirty && chipnomadQueueProjectRefresh(chipnomadState)) audioProjectDirty = 0;

#if defined(ANDROID_BUILD) || defined(WEB_BUILD)
    refreshDynamicMidiConnections();
#endif

    {
      appOnEvent({MainLoopEvent::midiInput, {0}});

      // MIDI clock slave mode: transport (Start/Continue/Stop) always
      // drives song playback - there is deliberately no separate UI toggle
      // (the Project screen's play button keeps working alongside it).
      // Tempo: the measured BPM is applied to the project's tick rate via
      // the regular project-refresh path. projectModified stays 0 (following
      // a clock isn't a user edit), matching how CC mappings mutate project
      // state; the Project screen's Tempo row shows the live value while
      // slaved.
      int clockRunning = 0; uint32_t clockTransportSerial = 0;
      if (midiRouterGetClockTransport(chipnomadState->midiRouter, &clockRunning, &clockTransportSerial) &&
          clockTransportSerial != clockTransportAppliedSerial) {
        clockTransportAppliedSerial = clockTransportSerial;
        if (clockRunning) {
          chipnomadQueuePlaybackStartSongIfStopped(chipnomadState, *pSongRow, 0, 1);
          resetMidiClockPhaseFollowing();
        } else {
          chipnomadQueuePlaybackStop(chipnomadState);
          resetMidiClockPhaseFollowing();
        }
      }
      float clockBpm = 0; uint32_t clockBpmSerial = 0;
      if (midiRouterGetClockBpm(chipnomadState->midiRouter, &clockBpm, &clockBpmSerial) &&
          clockBpmSerial != clockBpmAppliedSerial) {
        clockBpmAppliedSerial = clockBpmSerial;
        // BPM -> Hz: 24 ticks/beat, so tickRate = BPM * 24 / 60 = BPM * 0.4.
        midiClockBaseTickRate = clockBpm * 0.4f;
        chipnomadState->project.tickRate = midiClockBaseTickRate;
        audioProjectDirty = 1;
      }
      updateMidiClockPhaseFollowing();

      // Ableton Link mode: follow the session tempo published by the Link
      // client. User tempo edits publish via the Project screen. Same
      // serial-bumped exactly-once pattern as the MIDI clock block above.
      // Poll drives the connecting -> connected/noPeers status resolution
      // (3s discovery threshold); cheap, so run it every UI frame while
      // Link is the selected clock source.
      if (appSettings.clockSource == ClockSource::link) {
        linkClientPoll(chipnomadState->linkClient);
      }
      if (appSettings.clockSource == ClockSource::link) {
        uint32_t linkBpmSerial = 0;
        const float linkBpm = linkClientGetSessionTempo(chipnomadState->linkClient, &linkBpmSerial);
        if (linkBpm > 0.0f && linkBpmSerial != linkBpmAppliedSerial) {
          linkBpmAppliedSerial = linkBpmSerial;
          // BPM -> Hz: tickRate = BPM * 0.4 (24 ticks per beat).
          linkPhaseBaseTickRate = linkBpm * 0.4f;
          chipnomadState->project.tickRate = linkPhaseBaseTickRate;
          linkPhaseFollowing = 0;
          audioProjectDirty = 1;
        }
        updateLinkPhaseFollowing();
      } else {
        resetLinkPhaseFollowing();
      }
      // Follow remote transport once, and publish real local playback changes.
      // Waiting for an audio command must not echo the old local state back.
      const PlaybackStatus* linkPlayback = chipnomadGetPlaybackStatus(chipnomadState);
      int localPlaying = 0;
      for (int t = 0; t < chipnomadState->project.tracksCount; ++t) {
        const auto mode = linkPlayback->tracks[t].mode;
        if (mode != PlaybackMode::stopped && mode != PlaybackMode::phraseRow && mode != PlaybackMode::none)
          localPlaying = 1;
      }
      int linkPlaying = 0; uint32_t transportSerial = 0;
      linkClientGetTransport(chipnomadState->linkClient, &linkPlaying, &transportSerial);
      if (appSettings.clockSource == ClockSource::link && appSettings.linkTransport &&
          linkClientIsEnabled(chipnomadState->linkClient)) {
        if (transportSerial != linkTransportAppliedSerial) {
          linkTransportAppliedSerial = transportSerial;
          if ((linkPlaying != localPlaying || linkPendingTransport >= 0) && linkClientGetStatus(chipnomadState->linkClient, nullptr) == LinkStatus::connected) {
            linkPendingTransport = linkPlaying;
            if (linkPlaying) {
              if (!queueLinkAlignedStart(*pSongRow, 0, 1))
                chipnomadQueuePlaybackStartSong(chipnomadState, *pSongRow, 0, 1);
            } else chipnomadQueuePlaybackStop(chipnomadState);
          }
        }
        if (linkPendingTransport >= 0) {
          if (localPlaying == linkPendingTransport) {
            linkPendingTransport = -1;
            linkLocalPlaying = localPlaying;
          }
        } else if (localPlaying != linkLocalPlaying) {
          linkClientSetPlaying(chipnomadState->linkClient, localPlaying, linkPlayback->linkPhaseTickMicros);
          linkLocalPlaying = localPlaying;
        }
      } else {
        linkTransportAppliedSerial = transportSerial;
        linkLocalPlaying = localPlaying;
        linkPendingTransport = -1;
      }
      for (int i = 0; i < PROJECT_MAX_MIDI_CC_MAPPINGS; ++i) {
        MidiCCMapping& mapping = chipnomadState->project.midiCCMappings[i];
        int globalTrack = mapping.destination >= midiCCDestinationTrackMute &&
          mapping.destination <= midiCCDestinationTrackDelaySend;
        int valid = validMidiCCMapping(chipnomadState->project, mapping);
        int changed = !midiCCAppliedValid[i] || memcmp(&mapping, &midiCCApplied[i], sizeof(mapping)) != 0;
        uint8_t value = 0; uint32_t serial = 0;
        int received = valid && midiRouterGetCCValue(chipnomadState->midiRouter, mapping.channel, mapping.cc, &value, &serial);
        int toggle = mapping.destination == midiCCDestinationSongPlayStop ||
          mapping.destination == midiCCDestinationTrackMute || mapping.destination == midiCCDestinationTrackSolo;
        if (valid && toggle)
          serial = midiRouterGetCCPressCount(chipnomadState->midiRouter, mapping.channel, mapping.cc);
        if (valid && changed) {
          midiCCApplied[i] = mapping;
          midiCCAppliedValid[i] = 1;
          // Soft takeover: a mapping must see a new physical CC movement
          // after it is assigned, so MIDI Learn cannot overwrite a patch
          // with the controller's stale (often zero) position.
          midiCCAppliedSerial[i] = serial;
          for (auto& recorded : midiCCRecordLast[i]) recorded = -1;
        } else if (valid && received && serial != midiCCAppliedSerial[i]) {
          const uint32_t presses = serial - midiCCAppliedSerial[i];
          midiCCAppliedSerial[i] = serial;
          // Button destinations toggle on presses; release only rearms them.
          if (toggle && !(presses & 1u)) continue;
          if (mapping.destination == midiCCDestinationSongPlayStop) {
            if (chipnomadGetPlaybackStatus(chipnomadState)->isPlaying)
              chipnomadQueuePlaybackStop(chipnomadState);
            else
              chipnomadQueuePlaybackStartSong(chipnomadState, *pSongRow, 0, 1);
          } else if (globalTrack) {
            int track = mapping.instrument;
            if (mapping.destination == midiCCDestinationTrackMute) audioManager.toggleTrackMute(track);
            else if (mapping.destination == midiCCDestinationTrackSolo) audioManager.toggleTrackSolo(track);
            else if (mapping.destination == midiCCDestinationTrackVolume)
              chipnomadState->project.trackVolume[track] = (uint8_t)((value * 100 + 63) / 127);
            else if (mapping.destination == midiCCDestinationTrackReverbSend)
              chipnomadState->project.trackReverbSend[track] = (uint8_t)((value * 100 + 63) / 127);
            else if (mapping.destination == midiCCDestinationTrackDelaySend)
              chipnomadState->project.trackDelaySend[track] = (uint8_t)((value * 100 + 63) / 127);
          } else {
            instrumentSetCCDestination(&chipnomadState->project.instruments[mapping.instrument], mapping.destination, value);
            editHistoryBarrier();
          }
          if (motionEraseHeld) updateMotionRecordMode();
          if (!toggle) recordMidiCC(mapping, i, value);
          projectModified = 1;
          audioProjectDirty = 1;
          if (currentScreen) currentScreen->fullRedraw();
        } else if (!valid && midiCCAppliedValid[i]) {
          midiCCAppliedValid[i] = 0;
        }
      }
    }
    }
    // Autosave
    if (++autosaveCounter >= AUTOSAVE_INTERVAL_FRAMES) {
      autosaveCounter = 0;
      autosaveProject();
    }

    // Multi-tap timer handling
    if (tapTimerCount > 0) {
      tapTimerCount--;
      if (tapTimerCount == 0) {
        // Timer expired, reset tap count
        tapCount = 0;
        tapButton = 0;
      }
    }

    // Key repeat handling
    if (keyRepeatCount > 0) {
      int maskedButtons = pressedButtons & dPadMask;
      // Only one d-pad button can be pressed for key repeats
      if (maskedButtons == keyLeft || maskedButtons == keyRight || maskedButtons == keyUp || maskedButtons == keyDown) {
        keyRepeatCount--;
        if (keyRepeatCount == 0) {
          keyRepeatCount = appSettings.keyRepeatSpeed;
          appInput(1, pressedButtons, 0);
        }
      } else {
        keyRepeatCount = 0;
      }
    }
    break;
  }
  case MainLoopEvent::audioDeviceRemoved:
    refreshAudioDevices(true);
    break;
  case MainLoopEvent::exit:
#ifdef CCT_CONSOLE_CONTROLS
    if (currentScreen == &screenKeyMapping) screenKeyMappingCancel();
#endif
    // Auto-save the current project and settings on exit
    autosaveProject();
    settingsSave();
    break;
  case MainLoopEvent::sleep: {
#ifdef CCT_CONSOLE_CONTROLS
    consoleButtons.clear();
    appResetInputState();
    motionRecordHeld = motionEraseHeld = motionLiveHeld = 0;
    updateMotionRecordMode();
    if (currentScreen == &screenKeyMapping) {
      screenKeyMappingCancel();
      currentScreen->fullRedraw();
      screenMessage(MESSAGE_TIME, "Pending control changes cancelled");
    }
#endif
#ifdef PORTMASTER_BUILD
    const char* nextui = getenv("CCT_NEXTUI");
    if (nextui && strcmp(nextui, "1") == 0) {
      audioInputManagerStopRecording();
      audioInputPause(1);
      appResetInputState();
    }
#endif
#ifndef ANDROID_BUILD
    if (appHasProject()) audioManager.pause();
#endif
    if (appHasProject() && chipnomadState) {
#ifndef ANDROID_BUILD
      chipnomadQueuePlaybackStop(chipnomadState);
#endif
      // Auto-save project
      autosaveProject();
    }
    // Save settings
    settingsSave();
    break;
  }
  case MainLoopEvent::wake: {
#ifdef PORTMASTER_BUILD
    const char* nextui = getenv("CCT_NEXTUI");
    if (nextui && strcmp(nextui, "1") == 0) {
      // ALSA streams and USB/Bluetooth devices may change across deep sleep.
      refreshAudioDevices(false);
      break;
    }
#endif
#ifndef ANDROID_BUILD
    if (appHasProject()) audioManager.resume();
#endif
    break;
  }
  case MainLoopEvent::fullRedraw:
    // Force full screen redraw
    gfxSetBgColor(appSettings.colorScheme.background);
    gfxClear();
    if (charEditIsOpen()) {
      charEditRedraw();
    } else if (currentScreen) {
      currentScreen->fullRedraw();
      if (currentScreen != &screenTitle)
        drawScreenMap();
    }
    break;
  case MainLoopEvent::touchTap:
    screenTouchTap(eventData.data.touch.x, eventData.data.touch.y);
    break;
  case MainLoopEvent::touchAdjust:
    if (TouchAdjustResult adjust = screenTouchAdjust(eventData.data.touch.x, eventData.data.touch.y)) {
      int direction = eventData.data.touch.direction;
      if (adjust == touchAdjustFine)
        direction = direction == keyUp ? keyRight : keyLeft;
      appInput(1, keyEdit | direction, 1);
    }
    break;
  case MainLoopEvent::touchNavigate:
    appInput(1, keyShift | eventData.data.touch.direction, 1);
    appInput(0, 0, 0);
    break;
  }
}
