#include "screen_track_navigation.h"
#include "app.h"
#include "project_utils.h"
#include "playback_internal.h"
#include "screen_instrument.h"

namespace {
struct NavigationContext {
  int song = -1;
  int chain = -1;
  int row = 0;
  int track = -1;
  int instrument = -1;
  int anchorChain = -1;
};
NavigationContext context;
const AppScreen* warningScreen;
int warningTrack = -1;

void trackInstruments(Project* project, int track, bool* used) {
  for (int song = 0; song < PROJECT_MAX_LENGTH; ++song) {
    for (int bar = 0; bar < 16; ++bar) {
      const int phrase = playbackResolvePhraseAt(project, song, track, bar);
      if (phrase < 0 || phrase >= PROJECT_MAX_PHRASES) continue;
      for (const auto& row : project->phrases[phrase].rows)
        if (row.instrument < PROJECT_MAX_INSTRUMENTS) used[row.instrument] = true;
    }
  }
}

int freeInstrument(Project* project, int track) {
  bool referenced[PROJECT_MAX_INSTRUMENTS] = {};
  for (const auto& phrase : project->phrases)
    for (const auto& row : phrase.rows)
      if (row.instrument < PROJECT_MAX_INSTRUMENTS) referenced[row.instrument] = true;
  for (const auto& instrument : project->instruments) {
    if (instrument.type != InstrumentType::Layer) continue;
    for (const auto& entry : instrument.chip.layer.entries)
      if (entry.instrument < PROJECT_MAX_INSTRUMENTS) referenced[entry.instrument] = true;
  }
  for (const auto& mapping : project->midiCCMappings)
    if (mapping.enabled && mapping.instrument < PROJECT_MAX_INSTRUMENTS &&
        mapping.destination > midiCCDestinationNone &&
        mapping.destination < midiCCDestinationSongPlayStop)
      referenced[mapping.instrument] = true;

  if (track < PROJECT_MAX_INSTRUMENTS &&
      project->instruments[track].type == InstrumentType::none && !referenced[track])
    return track;
  for (int i = 0; i < PROJECT_MAX_INSTRUMENTS; ++i)
    if (project->instruments[i].type == InstrumentType::none && !referenced[i]) return i;
  return -1;
}

bool open(const AppScreen* destination, int song, int chain, int row, int track, bool preserve) {
  if (!chipnomadState || track < 0 || track >= chipnomadState->project.tracksCount ||
      song < 0 || song >= PROJECT_MAX_LENGTH || chain < 0 || chain >= 16 ||
      row < 0 || row >= 16) {
    screenMessage(MESSAGE_TIME_ERROR, "Track position unavailable");
    return false;
  }
  Project* project = &chipnomadState->project;
  bool used[PROJECT_MAX_INSTRUMENTS] = {};
  trackInstruments(project, track, used);
  int count = 0, unique = -1;
  for (int i = 0; i < PROJECT_MAX_INSTRUMENTS; ++i)
    if (used[i]) { ++count; unique = i; }

  int instrument = -1;
  bool ambiguous = false;
  if (cInstrument >= 0 && cInstrument < PROJECT_MAX_INSTRUMENTS &&
      ((preserve && used[cInstrument]) ||
       (count == 0 && context.track == track && context.instrument == cInstrument)))
    instrument = cInstrument;
  else {
    const int found = lookupInstrument(project, song, chain, row, track);
    if (found < PROJECT_MAX_INSTRUMENTS) instrument = found;
    else if (count == 1) instrument = unique;
    else if (count == 0) instrument = freeInstrument(project, track);
    else { instrument = cInstrument; ambiguous = true; }
  }
  if (instrument < 0 || instrument >= PROJECT_MAX_INSTRUMENTS) {
    screenMessage(MESSAGE_TIME_ERROR, "No free instrument slot");
    return false;
  }
  *pSongTrack = track;
  context = {song, chain, row, track, instrument, *pChainRow};
  warningScreen = ambiguous ? destination : nullptr;
  warningTrack = ambiguous ? track : -1;
  screenSetup(destination, instrument);
  if (ambiguous) screenMessage(MESSAGE_TIME_ERROR, "No instrument found for track %d", track + 1);
  return true;
}
}

void trackNavigationReset(void) {
  context = {};
  warningScreen = nullptr;
  warningTrack = -1;
}

void trackNavigationFinishSetup(const AppScreen* screen) {
  if (screen == warningScreen)
    screenMessage(MESSAGE_TIME_ERROR, "No instrument found for track %d", warningTrack + 1);
  warningScreen = nullptr;
  warningTrack = -1;
}

bool trackNavigationOpenInstrument(int song, int chain, int row, int track) {
  return open(&screenInstrument, song, chain, row, track, false);
}

bool trackNavigationReturnFromInsert(void) {
  const bool samePosition = context.song == *pSongRow && context.anchorChain == *pChainRow;
  return open(&screenModulation, *pSongRow, samePosition ? context.chain : *pChainRow,
              samePosition ? context.row : 0, *pSongTrack, true);
}
