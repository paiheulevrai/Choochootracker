#include "project_utils.h"
#include "edit_history.h"
#include "pitch_table_utils.h"
#include "playback_internal.h"
#include "common.h"
#include <string.h>

void projectUtilsSeedSimplifiedPatterns(Project* project) {
  // A new simplified-mode project starts with EMPTY song rows in both
  // views — the user places patterns (allocated lazily by the phrase
  // screen) wherever they want. This hook stays as the designated place
  // for any future post-NEW setup of simplified projects; today it only
  // validates the mode.
  (void)project;
}

void projectInitAY(Project* project) {
  projectInit(project);

  project->tickRate = 50;
  project->linearPitch = 1;
  project->chipType = ChipType::AY;
  project->chipsCount = PROJECT_MAX_TRACKS;
  project->chipSetup.ay = (struct ChipSetupAY){
    .clock = 1773400,
    .isYM = 0,
    .stereoMode = StereoModeAY::ABC,
    .stereoSeparation = 50,
    .pwmFullRange = 0, // Default to hardware-accurate 16 steps
  };

  project->tracksCount = projectGetTotalTracks(project);

  reinitializePitchTable(project);
}

// Does chain have notes?
int8_t chainHasNotes(Project* project, int chain) {
  int8_t v = 0;
  for (int c = 0; c < 16; c++) {
    int phrase = project->chains[chain].rows[c].phrase;
    if (phrase != EMPTY_VALUE_16) v = phraseHasNotes(project, phrase);
    if (v == 1) break;
  }

  return v;
}

// Does phrase have notes?
int8_t phraseHasNotes(Project* project, int phrase) {
  int8_t v = 0;
  for (int c = 0; c < 16; c++) {
    if (project->phrases[phrase].rows[c].note < PROJECT_MAX_PITCHES) {
      v = 1;
      break;
    }
  }

  return v;
}

// Instrument name
const char* instrumentName(Project* project, uint8_t instrument) {
  if (project->instruments[instrument].type == InstrumentType::none) return "None";
  if (strlen(project->instruments[instrument].name) == 0) {
    return instrumentTypeName(project->instruments[instrument].type);
  } else {
    return project->instruments[instrument].name;
  }
}

// Instrument type name
const char* instrumentTypeName(InstrumentType type) {
  switch (type) {
    case InstrumentType::SID:
      return "SID";
    case InstrumentType::AY1:
      return "AY Classic";
    case InstrumentType::AY2:
      return "AY Plus";
    case InstrumentType::AYSample:
      return "AY Sample";
    case InstrumentType::Braids:
      return "Braids";
    case InstrumentType::EMX:
      return "Bluetribe";
    case InstrumentType::SoundFont: return "SOUNDFONT";
    case InstrumentType::Sample:
      return "Sampler";
    case InstrumentType::SCWF:
      return "2xSCWF";
    case InstrumentType::BYOWTBL:
      return "BYOWTBL";
    case InstrumentType::Plaits:
      return "Plaits";
    case InstrumentType::PlaitsAlt:
      return "Plaits-Alt";
    case InstrumentType::AChChid:
      return "aChChid";
    case InstrumentType::DrumSynth:
      return "Bogie";
    case InstrumentType::DigiSophie:
      return "DigiSophie";
    case InstrumentType::Monk: return "MonkSynth";
    case InstrumentType::AudioIn: return "Audio in";
    case InstrumentType::Layer: return "Layer";
    case InstrumentType::MME:
      return "MME";
    case InstrumentType::Sintered:
      return "Sintered";
    case InstrumentType::Bass808:
      return "Fatty";
    case InstrumentType::Clap:
      return "CLAP";
    case InstrumentType::Midi:
      return "MIDI Out";
    case InstrumentType::OPLL:
    case InstrumentType::VRC7:
    case InstrumentType::OPL2:
    case InstrumentType::OPL3:
    case InstrumentType::SegaPSG:
    case InstrumentType::GBPulse:
    case InstrumentType::GBNoise:
    case InstrumentType::GenesisFM:
    case InstrumentType::ArcadeFM:
    case InstrumentType::DX7:
      return getInstrumentDefinition(type)->uiName;
    case InstrumentType::none:
      return "None";
    default:
      return "";
  }
}

// Get first note used with an instrument in the project
uint8_t instrumentFirstNote(Project* project, uint8_t instrument) {
  // Search through all phrases for first use of this instrument
  for (int p = 0; p < PROJECT_MAX_PHRASES; p++) {
    if (phraseIsEmpty(project, p)) continue;
    for (int row = 0; row < 16; row++) {
      if (project->phrases[p].rows[row].instrument == instrument && project->phrases[p].rows[row].note < project->pitchTable.length) {
        return project->phrases[p].rows[row].note;
      }
    }
  }
  // Default to C in 4th octave if not found
  return project->pitchTable.octaveSize * 4;
}

// Swap instrument references in all phrases
static void instrumentSwapReferences(Project* project, uint8_t inst1, uint8_t inst2) {
  for (int p = 0; p < PROJECT_MAX_PHRASES; p++) {
    for (int row = 0; row < 16; row++) {
      uint8_t inst = project->phrases[p].rows[row].instrument;
      if (inst == inst1) {
        project->phrases[p].rows[row].instrument = inst2;
      } else if (inst == inst2) {
        project->phrases[p].rows[row].instrument = inst1;
      }
    }
  }
  for (auto& instrument : project->instruments) {
    if (instrument.type != InstrumentType::Layer) continue;
    for (auto& entry : instrument.chip.layer.entries) {
      if (entry.instrument == inst1) entry.instrument = inst2;
      else if (entry.instrument == inst2) entry.instrument = inst1;
    }
  }
}

// Swap two instruments and their default tables
void instrumentSwap(Project* project, uint8_t inst1, uint8_t inst2) {
  if (inst1 >= PROJECT_MAX_INSTRUMENTS || inst2 >= PROJECT_MAX_INSTRUMENTS || inst1 == inst2) {
    return;
  }

  // Swap instruments
  Instrument temp = project->instruments[inst1];
  project->instruments[inst1] = project->instruments[inst2];
  project->instruments[inst2] = temp;

  // Swap default tables (table number matches instrument number)
  Table tempTable = project->tables[inst1];
  project->tables[inst1] = project->tables[inst2];
  project->tables[inst2] = tempTable;

  // Swap instrument references in phrases
  instrumentSwapReferences(project, inst1, inst2);
}

// Check if chain is used in the song
static int chainIsUsedInSong(Project* project, int chainIdx) {
  for (int row = 0; row < PROJECT_MAX_LENGTH; row++) {
    for (int col = 0; col < PROJECT_MAX_TRACKS; col++) {
      if (project->song[row][col] == chainIdx) return 1;
    }
  }
  return 0;
}

// Check if phrase is used in any chain
static int phraseIsUsedInChains(Project* project, int phraseIdx) {
  for (int c = 0; c < PROJECT_MAX_CHAINS; c++) {
    for (int row = 0; row < 16; row++) {
      if (project->chains[c].rows[row].phrase == phraseIdx) return 1;
    }
  }
  return 0;
}

// Check if instrument is used in any phrase
static int instrumentIsUsedDirectly(Project* project, int instrumentIdx) {
  for (int p = 0; p < PROJECT_MAX_PHRASES; p++) {
    for (int row = 0; row < 16; row++) {
      if (project->phrases[p].rows[row].instrument == instrumentIdx) return 1;
    }
  }
  return 0;
}

static int instrumentIsUsedInPhrases(Project* project, int instrumentIdx) {
  if (instrumentIsUsedDirectly(project, instrumentIdx)) return 1;
  for (int layerIdx = 0; layerIdx < PROJECT_MAX_INSTRUMENTS; ++layerIdx) {
    const Instrument& layer = project->instruments[layerIdx];
    if (layer.type != InstrumentType::Layer || !instrumentIsUsedDirectly(project, layerIdx)) continue;
    for (const auto& entry : layer.chip.layer.entries)
      if (entry.instrument == instrumentIdx) return 1;
  }
  return 0;
}

int allocateTrackSlot(bool* freeSlots, int size, int track) {
  if (!freeSlots || track < 0 || track >= PROJECT_MAX_TRACKS) return -1;
  const int start = (track + 1) * 16;
  const int fallback = (start + 128) % 256;
  for (int pass = 0; pass < 3; ++pass) {
    int first = pass == 0 ? start : pass == 1 ? fallback : 0;
    int end = pass == 2 ? size : first + 16;
    if (end > size) end = size;
    for (int i = first; i < end; ++i) {
      if (freeSlots[i]) {
        freeSlots[i] = false;
        return i;
      }
    }
  }
  return -1;
}

int findNextFreeSlot(bool* freeSlots, int size, int start) {
  if (!freeSlots || size < 0 || start < 0) return -1;
  if (start >= size) return -1;
  for (int i = start; i < size; ++i)
    if (freeSlots[i]) {
      freeSlots[i] = false;
      return i;
    }
  return -1;
}

bool chainSlotIsPristine(Project* p, int chain) {
  for (const auto& row : p->chains[chain].rows)
    if (row.phrase != EMPTY_VALUE_16 || row.transpose != 0) return false;
  return true;
}

int findEmptyChainForTrack(Project* p, int track) {
  if (!p) return EMPTY_VALUE_16;
  bool freeSlots[PROJECT_MAX_CHAINS];
  for (int i = 0; i < PROJECT_MAX_CHAINS; ++i)
    freeSlots[i] = chainSlotIsPristine(p, i) && p->chainToPatternMap[i] == EMPTY_VALUE_16;
  for (const auto& row : p->song)
    for (auto c : row)
      if (c < PROJECT_MAX_CHAINS) freeSlots[c] = false;
  for (auto c : p->patternToChainMap)
    if (c < PROJECT_MAX_CHAINS) freeSlots[c] = false;
  int slot = allocateTrackSlot(freeSlots, PROJECT_MAX_CHAINS, track);
  return slot >= 0 && editHistoryCapture(p, EditObject::chain, slot) ? slot : EMPTY_VALUE_16;
}

void collectFreePhraseSlots(Project* p, bool* freeSlots) {
  for (int i = 0; i < PROJECT_MAX_PHRASES; ++i) freeSlots[i] = phraseIsEmpty(p, i);
  for (const auto& chain : p->chains)
    for (const auto& row : chain.rows)
      if (row.phrase < PROJECT_MAX_PHRASES) freeSlots[row.phrase] = false;
  for (const auto& pattern : p->patterns)
    for (const auto& bar : pattern.bars)
      if (bar.phrase < PROJECT_MAX_PHRASES) freeSlots[bar.phrase] = false;
}

int findEmptyPhraseForTrack(Project* p, int track) {
  if (!p) return EMPTY_VALUE_16;
  bool freeSlots[PROJECT_MAX_PHRASES];
  collectFreePhraseSlots(p, freeSlots);
  int slot = allocateTrackSlot(freeSlots, PROJECT_MAX_PHRASES, track);
  return slot >= 0 && editHistoryCapture(p, EditObject::phrase, slot) ? slot : EMPTY_VALUE_16;
}

// Find empty chain slot (empty and not used in project)
int findEmptyChain(Project* project, int start) {
  for (int i = start; i < PROJECT_MAX_CHAINS; i++) {
    if (chainIsEmpty(project, i) && !chainIsUsedInSong(project, i)) {
      return editHistoryCapture(project, EditObject::chain, i) ? i : EMPTY_VALUE_16;
    }
  }
  return EMPTY_VALUE_16;
}

int findEmptyChainAfter(Project* project, int start) {
  if (!project) return EMPTY_VALUE_16;
  if (start < 0) start = 0;
  for (int i = start; i < PROJECT_MAX_CHAINS; ++i) {
    if (!chainSlotIsPristine(project, i)) continue;
    if (project->chainToPatternMap[i] != EMPTY_VALUE_16) continue;
    bool retained = false;
    for (auto mapped : project->patternToChainMap)
      if (mapped == i) retained = true;
    if (retained || chainIsUsedInSong(project, i)) continue;
    return editHistoryCapture(project, EditObject::chain, i) ? i : EMPTY_VALUE_16;
  }
  return EMPTY_VALUE_16;
}

// Find empty phrase slot (empty and not used in project)
int findEmptyPhrase(Project* project, int start) {
  for (int i = start; i < PROJECT_MAX_PHRASES; i++) {
    if (phraseIsEmpty(project, i) && !phraseIsUsedInChains(project, i)) {
      return editHistoryCapture(project, EditObject::phrase, i) ? i : EMPTY_VALUE_16;
    }
  }
  return EMPTY_VALUE_16;
}

// Find empty instrument slot
int findEmptyInstrument(Project* project, int start) {
  for (int i = start; i < PROJECT_MAX_INSTRUMENTS; i++) {
    if (project->instruments[i].type == InstrumentType::none) return i;
  }
  return EMPTY_VALUE_8;
}

// Cleanup unused phrases - returns count of cleaned phrases
int cleanupUnusedPhrases(Project* project) {
  int cleanedCount = 0;

  for (int i = 0; i < PROJECT_MAX_PHRASES; i++) {
    // Skip if phrase is already empty
    if (phraseIsEmpty(project, i)) continue;

    // Check if phrase is used in any chain
    if (!phraseIsUsedInChains(project, i)) {
      // Clear the unused phrase properly
      phraseClear(&project->phrases[i]);
      cleanedCount++;
    }
  }

  return cleanedCount;
}

// Cleanup unused chains - returns count of cleaned chains
int cleanupUnusedChains(Project* project) {
  int cleanedCount = 0;

  for (int i = 0; i < PROJECT_MAX_CHAINS; i++) {
    // Skip if chain is already empty
    if (chainIsEmpty(project, i)) continue;

    // Check if chain is used in the song
    if (!chainIsUsedInSong(project, i)) {
      // Clear the unused chain properly
      chainClear(&project->chains[i]);
      cleanedCount++;
    }
  }

  return cleanedCount;
}

// Cleanup unused instruments - returns count of cleaned instruments
int cleanupUnusedInstruments(Project* project) {
  int cleanedCount = 0;

  for (int i = 0; i < PROJECT_MAX_INSTRUMENTS; i++) {
    // Skip if instrument is already empty
    if (instrumentIsEmpty(project, i)) continue;

    // Check if instrument is used in any phrase
    if (!instrumentIsUsedInPhrases(project, i)) {
      // Clear the unused instrument and its table properly
      instrumentClear(&project->instruments[i]);
      tableClear(&project->tables[i]);
      cleanedCount++;
    }
  }

  return cleanedCount;
}

// Update chain references in song
static void updateChainReferences(Project* project, int oldChain, int newChain) {
  for (int row = 0; row < PROJECT_MAX_LENGTH; row++) {
    for (int col = 0; col < PROJECT_MAX_TRACKS; col++) {
      if (project->song[row][col] == oldChain) {
        project->song[row][col] = newChain;
      }
    }
  }
}

// Remove duplicate chains - returns count of removed duplicates
int removeDuplicateChains(Project* project) {
  int removedCount = 0;

  for (int i = 0; i < PROJECT_MAX_CHAINS - 1; i++) {
    // Skip if chain is empty
    if (chainIsEmpty(project, i)) continue;

    for (int j = i + 1; j < PROJECT_MAX_CHAINS; j++) {
      // Skip if chain is empty
      if (chainIsEmpty(project, j)) continue;

      // Compare chains using memcmp
      if (memcmp(&project->chains[i], &project->chains[j], sizeof(Chain)) == 0) {
        // Update all references to chain j to point to chain i
        updateChainReferences(project, j, i);

        // Clear the duplicate chain
        chainClear(&project->chains[j]);
        removedCount++;
      }
    }
  }

  return removedCount;
}

// Update phrase references in chains
static void updatePhraseReferences(Project* project, int oldPhrase, int newPhrase) {
  for (int c = 0; c < PROJECT_MAX_CHAINS; c++) {
    for (int row = 0; row < 16; row++) {
      if (project->chains[c].rows[row].phrase == oldPhrase) {
        project->chains[c].rows[row].phrase = newPhrase;
      }
    }
  }
}

// Remove duplicate phrases - returns count of removed duplicates
int removeDuplicatePhrases(Project* project) {
  int removedCount = 0;

  for (int i = 0; i < PROJECT_MAX_PHRASES - 1; i++) {
    // Skip if phrase is empty
    if (phraseIsEmpty(project, i)) continue;

    for (int j = i + 1; j < PROJECT_MAX_PHRASES; j++) {
      // Skip if phrase is empty
      if (phraseIsEmpty(project, j)) continue;

      // Compare phrases using memcmp
      if (memcmp(&project->phrases[i], &project->phrases[j], sizeof(Phrase)) == 0) {
        // Update all references to phrase j to point to phrase i
        updatePhraseReferences(project, j, i);

        // Clear the duplicate phrase
        phraseClear(&project->phrases[j]);
        removedCount++;
      }
    }
  }

  return removedCount;
}

// Check if table is used in TBL/TBX commands
static int tableIsUsedInCommands(Project* project, int tableIdx) {
  // Check phrases for TBL/TBX commands
  for (int p = 0; p < PROJECT_MAX_PHRASES; p++) {
    for (int row = 0; row < 16; row++) {
      for (int fx = 0; fx < 3; fx++) {
        if ((project->phrases[p].rows[row].fx[fx][0] == fxTBL ||
             project->phrases[p].rows[row].fx[fx][0] == fxTBX) &&
            project->phrases[p].rows[row].fx[fx][1] == tableIdx) {
          return 1;
        }
      }
    }
  }

  // Check tables for TBL/TBX commands
  for (int t = 0; t < PROJECT_MAX_TABLES; t++) {
    for (int row = 0; row < 16; row++) {
      for (int fx = 0; fx < 4; fx++) {
        if ((project->tables[t].rows[row].fx[fx][0] == fxTBL ||
             project->tables[t].rows[row].fx[fx][0] == fxTBX) &&
            project->tables[t].rows[row].fx[fx][1] == tableIdx) {
          return 1;
        }
      }
    }
  }

  return 0;
}

// Cleanup unused tables - returns count of cleaned tables
int cleanupUnusedTables(Project* project) {
  int cleanedCount = 0;

  for (int i = 0; i < PROJECT_MAX_TABLES; i++) {
    // Skip if table is already empty
    if (tableIsEmpty(project, i)) continue;

    // For 0x00-0x7f range: table is used if corresponding instrument is not None
    if (i < PROJECT_MAX_INSTRUMENTS && !instrumentIsEmpty(project, i)) {
      continue; // Table is used as instrument table
    }

    // For full range: check if table is used in TBL/TBX commands
    if (!tableIsUsedInCommands(project, i)) {
      // Clear the unused table properly
      tableClear(&project->tables[i]);
      cleanedCount++;
    }
  }

  return cleanedCount;
}

// Combined cleanup functions for UI

// Cleanup phrases and chains (unused + duplicates)
void cleanupPhrasesAndChains(Project* project, int* phrasesFreed, int* chainsFreed) {
  *phrasesFreed = cleanupUnusedPhrases(project) + removeDuplicatePhrases(project);
  *chainsFreed = cleanupUnusedChains(project) + removeDuplicateChains(project);
}

// Cleanup instruments and tables (unused only)
void cleanupInstrumentsAndTables(Project* project, int* instrumentsFreed, int* tablesFreed) {
  *instrumentsFreed = cleanupUnusedInstruments(project);
  *tablesFreed = cleanupUnusedTables(project);
}

// Check if chain is used elsewhere in the song (excluding specific position)
int isChainUsedElsewhere(Project* project, int chainIdx, int excludeTrack, int excludeRow) {
  for (int row = 0; row < PROJECT_MAX_LENGTH; row++) {
    for (int col = 0; col < PROJECT_MAX_TRACKS; col++) {
      if (row == excludeRow && col == excludeTrack) continue;
      if (project->song[row][col] == chainIdx) return 1;
    }
  }
  return 0;
}

// Check if phrase is used elsewhere in chains (excluding specific position)
int isPhraseUsedElsewhere(Project* project, int phraseIdx, int excludeChain, int excludeRow) {
  for (int c = 0; c < PROJECT_MAX_CHAINS; c++) {
    for (int row = 0; row < 16; row++) {
      if (c == excludeChain && row == excludeRow) continue;
      if (project->chains[c].rows[row].phrase == phraseIdx) return 1;
    }
  }
  return 0;
}



// Look up instrument value at the given position or by searching upward through the track
// Parameters: project, song row, chain row, phrase row, track index
// Returns: instrument number (0-255) or EMPTY_VALUE_8 if not found
uint8_t lookupInstrument(Project* p, int songRow, int chainRow, int phraseRow, int track) {
  int sr = songRow;
  int cr = chainRow;
  int pr = phraseRow;

  do {
    // Get current cell (chain in classic, pattern in simplified view).
    uint16_t cellIdx = p->song[sr][track];
    if (cellIdx == EMPTY_VALUE_16) {
      // Move to previous song row
      if (--sr < 0) return EMPTY_VALUE_8;
      cr = 15;
      pr = 15;
      continue;
    }

    // Get current phrase via the viewMode-aware resolver. In classic this
    // reads p->chains[cellIdx].rows[cr].phrase; in simplified it reads
    // p->patterns[cellIdx].bars[cr].phrase.
    uint16_t phraseIdx = playbackResolvePhraseAt(p, sr, track, cr);
    if (phraseIdx == EMPTY_VALUE_16) {
      // Move to previous chain row
      if (--cr < 0) {
        // Move to previous song row
        if (--sr < 0) return EMPTY_VALUE_8;
        cr = 15;
      }
      pr = 15;
      continue;
    }

    // Scan phrase rows from current position upward
    for (int r = pr; r >= 0; r--) {
      if (p->phrases[phraseIdx].rows[r].instrument != EMPTY_VALUE_8) {
        return p->phrases[phraseIdx].rows[r].instrument;
      }
    }

    // Move to previous chain row
    if (--cr < 0) {
      // Move to previous song row
      if (--sr < 0) return EMPTY_VALUE_8;
      cr = 15;
    }
    pr = 15;

  } while (1);
}
