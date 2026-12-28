#include <algorithm>
#include "chip_program.h"
#include "project.h"
#include "sid_patch.h"
#include "fm_amp.h"
#include "opll_presets.h"
#include "dx7_patch.h"
#include "opl_patch.h"
#include "four_op_patch.h"
#include "simple_chip_presets.h"
#include "project_io_common.h"
#include "synth/sample_voice.h"
#include "synth/emx_voice.h"
#include "synth/sr_wavetable_loader.h"
#include "synth/multimode_filter.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <vector>

static int loadClapBlob(FILE* file, uint8_t* destination, uint32_t expectedLength,
                        uint32_t capacity) {
  char* line = peekLine(file);
  unsigned length;
  char extra;
  if (!line || sscanf(line, "- Length: %x %c", &length, &extra) != 1 ||
      length != expectedLength || length > capacity) return 1;
  consumeLine(file);
  line = peekLine(file);
  if (!line || strncmp(line, "- Data:", 7) != 0) return 1;
  consumeLine(file);
  uint8_t* data = NULL;
  uint32_t dataLength = expectedLength;
  if (loadBinaryData(file, &data, &dataLength, capacity)) return 1;
  memcpy(destination, data, expectedLength);
  free(data);
  return 0;
}

static int loadInstrumentClap(FILE* file, Instrument* instrument) {
  char* line = peekLine(file);
  if (!line || strncmp(line, "- CLAP plugin: ", 14) != 0) return 0;
  unsigned idLength, parameterCount, stateSize;
  unsigned adsrParameterMask = 0, adsrParameterMappingVersion = 0;
  unsigned modulatableParameterMask = 0, modulatableAdsrMask = 0;
  char extra;
  int headerFields = sscanf(line + 14, "%u,%u,%u,%u,%u,%u,%u %c", &idLength,
      &parameterCount, &stateSize, &adsrParameterMask, &adsrParameterMappingVersion,
      &modulatableParameterMask, &modulatableAdsrMask, &extra);
  if ((headerFields != 3 && headerFields != 5 && headerFields != 7) ||
      idLength >= sizeof(instrument->chip.clap.pluginId) ||
      parameterCount > CLAP_INSTRUMENT_PARAMETER_COUNT || stateSize > CLAP_STATE_CAPACITY) return 1;
  consumeLine(file);
  auto& config = instrument->chip.clap;
  config.adsrParameterMask = (uint8_t)adsrParameterMask;
  config.adsrParameterMappingVersion = (uint8_t)adsrParameterMappingVersion;
  config.modulatableParameterMask = (uint16_t)modulatableParameterMask;
  config.modulatableAdsrMask = (uint8_t)modulatableAdsrMask;
  if (adsrParameterMask & ~((1u << CLAP_ADSR_PARAMETER_COUNT) - 1) ||
      modulatableParameterMask & ~((1u << parameterCount) - 1) ||
      modulatableAdsrMask & ~adsrParameterMask ||
      adsrParameterMappingVersion > 1) return 1;
  if (idLength) {
    uint8_t id[sizeof(config.pluginId)] = {};
    if (loadClapBlob(file, id, (uint16_t)idLength, sizeof(id)) ||
        memchr(id, 0, idLength) != NULL) return 1;
    memcpy(config.pluginId, id, idLength);
    config.pluginId[idLength] = 0;
  }
  config.parameterCount = (uint8_t)parameterCount;
  for (unsigned i = 0; i < parameterCount; ++i) {
    uint32_t id;
    double value;
    char name[sizeof(config.parameterNames[i])] = {};
    line = peekLine(file);
    if (line && strcmp(line, "- CLAP parameter: empty") == 0) {
      config.parameterIds[i] = UINT32_MAX;
      config.parameterNames[i][0] = '\0';
      config.parameterValues[i] = 0;
      if (config.modulatableParameterMask & (1u << i)) return 1;
      consumeLine(file);
      continue;
    }
    int fields = line ? sscanf(line, "- CLAP parameter: %u,%lf,%31[^\n]", &id, &value, name) : 0;
    if (fields < 2 || id == UINT32_MAX || !isfinite(value) || value < 0 || value > 1) return 1;
    for (unsigned previous = 0; previous < i; ++previous)
      if (config.parameterIds[previous] == id) return 1;
    config.parameterIds[i] = id;
    snprintf(config.parameterNames[i], sizeof(config.parameterNames[i]), "%s", name);
    config.parameterValues[i] = value;
    consumeLine(file);
  }
  for (unsigned slot = 0; slot < CLAP_ADSR_PARAMETER_COUNT; ++slot) {
    if (!(adsrParameterMask & (1u << slot))) continue;
    uint32_t id;
    double value;
    line = peekLine(file);
    if (!line || sscanf(line, "- CLAP ADSR parameter: %u,%lf", &id, &value) != 2 ||
        id == UINT32_MAX || !isfinite(value) || value < 0 || value > 1) return 1;
    for (unsigned previous = 0; previous < parameterCount; ++previous)
      if (config.parameterIds[previous] == id) return 1;
    for (unsigned previous = 0; previous < slot; ++previous)
      if ((adsrParameterMask & (1u << previous)) &&
          config.adsrParameterIds[previous] == id) return 1;
    config.adsrParameterIds[slot] = id;
    config.adsrParameterValues[slot] = value;
    consumeLine(file);
  }
  config.stateSize = stateSize;
  if (!stateSize) return clapStateStore(NULL, 0, &config.stateHandle) ? 0 : 1;
  std::vector<uint8_t> state(stateSize);
  if (loadClapBlob(file, state.data(), config.stateSize, CLAP_STATE_CAPACITY)) return 1;
  if (!clapStateStore(state.data(), config.stateSize, &config.stateHandle)) {
    snprintf(projectFileError, 40, "CLAP state pool is full");
    return 1;
  }
  return 0;
}

// Load AY1 instrument data (legacy format - version 1.0)
static int loadInstrumentAY1Legacy(FILE* file, Instrument* instrument) {
  while (1) {
    char* line = peekLine(file);
    if (line == NULL) return 1;
    if (line[0] == '#') return 0;

    if (strncmp(line, "- Volume envelope: ", 19) == 0) {
      // Read ADSR values into modulation struct
      Modulation* ve = &instrument->chip.ay.volumeEnvelope;
      ve->type = ModulationType::ADSR;
      ve->destination = 1;
      ve->amount = 127;
      sscanf(line, "- Volume envelope: %hhu,%hhu,%hhu,%hhu",
        &ve->p1, &ve->p2, &ve->p3, &ve->p4);  // A, D, S, R
    } else if (strncmp(line, "- Auto envelope: ", 17) == 0) {
      sscanf(line, "- Auto envelope: %hhu,%hhu",
        &instrument->chip.ay.autoEnvN, &instrument->chip.ay.autoEnvD);
    } else if (strncmp(line, "- Default mixer: ", 17) == 0) {
      sscanf(line, "- Default mixer: %hhX", &instrument->chip.ay.defaultMixer);
    }
    consumeLine(file);
  }
}

// Load AY1 instrument data (new format - version 2.0)
static int loadInstrumentAY1(FILE* file, Instrument* instrument) {
  while (1) {
    char* line = peekLine(file);
    if (line == NULL) return 1;
    if (line[0] == '#') return 0;

    if (strncmp(line, "- Volume envelope: ", 19) == 0) {
      // Read ADSR values into modulation struct
      Modulation* ve = &instrument->chip.ay.volumeEnvelope;
      ve->type = ModulationType::ADSR;
      ve->destination = 1;
      ve->amount = 127;
      sscanf(line, "- Volume envelope: %hhu,%hhu,%hhu,%hhu",
        &ve->p1, &ve->p2, &ve->p3, &ve->p4);  // A, D, S, R
    } else if (strncmp(line, "- Auto envelope: ", 17) == 0) {
      sscanf(line, "- Auto envelope: %hhu,%hhu",
        &instrument->chip.ay.autoEnvN, &instrument->chip.ay.autoEnvD);
    } else if (strncmp(line, "- Default mixer: ", 17) == 0) {
      sscanf(line, "- Default mixer: %hhX", &instrument->chip.ay.defaultMixer);
    }
    consumeLine(file);
  }
}

// Load AY2 instrument data
static int loadInstrumentAY2(FILE* file, Instrument* instrument) {
  while (1) {
    char* line = peekLine(file);
    if (line == NULL) return 1;
    if (line[0] == '#') return 0;

    // Tone oscillator
    if (strncmp(line, "- Tone on: ", 11) == 0) {
      sscanf(line, "- Tone on: %hhu", &instrument->chip.ay2.oscTone.isOn);
    } else if (strncmp(line, "- Tone pitch flag: ", 19) == 0) {
      sscanf(line, "- Tone pitch flag: %hhu", &instrument->chip.ay2.oscTone.pitchFlag);
    } else if (strncmp(line, "- Tone pitch offset: ", 21) == 0) {
      sscanf(line, "- Tone pitch offset: %hhd", &instrument->chip.ay2.oscTone.pitchOffset);
    } else if (strncmp(line, "- Tone fine tune: ", 18) == 0) {
      sscanf(line, "- Tone fine tune: %hhd", &instrument->chip.ay2.oscTone.fineTune);
    }
    // Noise oscillator
    else if (strncmp(line, "- Noise on: ", 12) == 0) {
      sscanf(line, "- Noise on: %hhu", &instrument->chip.ay2.oscNoise.isOn);
    } else if (strncmp(line, "- Noise period: ", 16) == 0) {
      sscanf(line, "- Noise period: %hhu", &instrument->chip.ay2.oscNoise.noisePeriod);
    }
    // Envelope oscillator
    else if (strncmp(line, "- Envelope shape: ", 18) == 0) {
      sscanf(line, "- Envelope shape: %hhu", &instrument->chip.ay2.oscEnvelope.shape);
    } else if (strncmp(line, "- Envelope auto N: ", 19) == 0) {
      sscanf(line, "- Envelope auto N: %hhu", &instrument->chip.ay2.oscEnvelope.autoEnvN);
    } else if (strncmp(line, "- Envelope auto D: ", 19) == 0) {
      sscanf(line, "- Envelope auto D: %hhu", &instrument->chip.ay2.oscEnvelope.autoEnvD);
    } else if (strncmp(line, "- Envelope pitch flag: ", 23) == 0) {
      sscanf(line, "- Envelope pitch flag: %hhu", &instrument->chip.ay2.oscEnvelope.pitchFlag);
    } else if (strncmp(line, "- Envelope pitch offset: ", 25) == 0) {
      sscanf(line, "- Envelope pitch offset: %hhd", &instrument->chip.ay2.oscEnvelope.pitchOffset);
    } else if (strncmp(line, "- Envelope fine tune: ", 22) == 0) {
      sscanf(line, "- Envelope fine tune: %hhd", &instrument->chip.ay2.oscEnvelope.fineTune);
    }
    // Software oscillator
    else if (strncmp(line, "- Software type: ", 17) == 0) {
      sscanf(line, "- Software type: %hhu", (uint8_t*)&instrument->chip.ay2.oscSoftware.type);
    } else if (strncmp(line, "- Software pitch flag: ", 23) == 0) {
      sscanf(line, "- Software pitch flag: %hhu", &instrument->chip.ay2.oscSoftware.pitchFlag);
    } else if (strncmp(line, "- Software pitch offset: ", 25) == 0) {
      sscanf(line, "- Software pitch offset: %hhd", &instrument->chip.ay2.oscSoftware.pitchOffset);
    } else if (strncmp(line, "- Software fine tune: ", 22) == 0) {
      sscanf(line, "- Software fine tune: %hhd", &instrument->chip.ay2.oscSoftware.fineTune);
    } else if (strncmp(line, "- Pulse Width: ", 15) == 0) {
      sscanf(line, "- Pulse Width: %hhu", &instrument->chip.ay2.oscSoftware.pulseWidth);
    } else if (strncmp(line, "- Pulse Low: ", 13) == 0) {
      sscanf(line, "- Pulse Low: %hhu", &instrument->chip.ay2.oscSoftware.pulseLow);
    } else if (strncmp(line, "- Wavetable Index: ", 19) == 0) {
      sscanf(line, "- Wavetable Index: %hhu", &instrument->chip.ay2.oscSoftware.wavetableIndex);
    } else if (strncmp(line, "- FM depth: ", 12) == 0) {
      sscanf(line, "- FM depth: %hhu", &instrument->chip.ay2.oscSoftware.fmDepth);
    } else if (strncmp(line, "- Env Shape Pair: ", 18) == 0) {
      sscanf(line, "- Env Shape Pair: %hhu", &instrument->chip.ay2.oscSoftware.envShapePair);
    }
    consumeLine(file);
  }
}

// Load AYSample instrument data
static int loadInstrumentAYSample(FILE* file, Instrument* instrument) {
  while (1) {
    char* line = peekLine(file);
    if (line == NULL) break;
    if (line[0] == '#') break;

    // Tone oscillator
    if (strncmp(line, "- Tone on: ", 11) == 0) {
      sscanf(line, "- Tone on: %hhu", &instrument->chip.aySample.oscTone.isOn);
    } else if (strncmp(line, "- Tone pitch flag: ", 19) == 0) {
      sscanf(line, "- Tone pitch flag: %hhu", &instrument->chip.aySample.oscTone.pitchFlag);
    } else if (strncmp(line, "- Tone pitch offset: ", 21) == 0) {
      sscanf(line, "- Tone pitch offset: %hhd", &instrument->chip.aySample.oscTone.pitchOffset);
    } else if (strncmp(line, "- Tone fine tune: ", 18) == 0) {
      sscanf(line, "- Tone fine tune: %hhd", &instrument->chip.aySample.oscTone.fineTune);
    }
    // Noise oscillator
    else if (strncmp(line, "- Noise on: ", 12) == 0) {
      sscanf(line, "- Noise on: %hhu", &instrument->chip.aySample.oscNoise.isOn);
    } else if (strncmp(line, "- Noise period: ", 16) == 0) {
      sscanf(line, "- Noise period: %hhu", &instrument->chip.aySample.oscNoise.noisePeriod);
    }
    // Sample parameters
    else if (strncmp(line, "- Sample name: ", 15) == 0) {
      sscanf(line, "- Sample name: %[^\n]", instrument->chip.aySample.sampleName);
    } else if (strncmp(line, "- Sample rate: ", 15) == 0) {
      sscanf(line, "- Sample rate: %hu", &instrument->chip.aySample.sampleRate);
    } else if (strncmp(line, "- Sample start: ", 16) == 0) {
      sscanf(line, "- Sample start: %hX", &instrument->chip.aySample.sampleStart);
    } else if (strncmp(line, "- Sample length: ", 17) == 0) {
      sscanf(line, "- Sample length: %hX", &instrument->chip.aySample.sampleLength);
    } else if (strncmp(line, "- Sample loop start: ", 21) == 0) {
      sscanf(line, "- Sample loop start: %hX", &instrument->chip.aySample.sampleLoopStart);
    } else if (strncmp(line, "- Sample pitch offset: ", 23) == 0) {
      sscanf(line, "- Sample pitch offset: %hhd", &instrument->chip.aySample.pitchOffset);
    } else if (strncmp(line, "- Sample fine tune: ", 20) == 0) {
      sscanf(line, "- Sample fine tune: %hhd", &instrument->chip.aySample.fineTune);
    }

    consumeLine(file);
  }

  // Check for #### Sample Data section
  char* line = peekLine(file);
  if (line != NULL && strncmp(line, "#### Sample Data", 16) == 0) {
    consumeLine(file);  // Consume "#### Sample Data"

    // Read "- Length:" line
    line = peekLine(file);
    if (line != NULL && strncmp(line, "- Length: ", 10) == 0) {
      uint16_t dataLen = 0;
      sscanf(line, "- Length: %hX", &dataLen);
      consumeLine(file);

      // Validate length
      if (dataLen > PROJECT_MAX_SAMPLE_SIZE) {
        dataLen = PROJECT_MAX_SAMPLE_SIZE;
      }
      instrument->chip.aySample.fileLength = dataLen;

      // Read "- Data:" line
      line = peekLine(file);
      if (line != NULL && strncmp(line, "- Data:", 7) == 0) {
        consumeLine(file);

        // Load binary data
        if (dataLen > 0) {
          if (loadBinaryData(file, &instrument->chip.aySample.sampleData, &dataLen, PROJECT_MAX_SAMPLE_SIZE)) {
            return 1;
          }
        }
      }
    }
  }

  return 0;
}

static int loadVoicePostSetting(const char* line, InstrumentVoicePostSettings* post) {
  if (strncmp(line, "- Filter enabled: ", 18) == 0) {
    sscanf(line, "- Filter enabled: %hhu", &post->filterEnabled);
    if (!post->filterEnabled) post->filterCharacter = 0;
  }
  else if (strncmp(line, "- Filter character: ", 20) == 0) sscanf(line, "- Filter character: %hhu", &post->filterCharacter);
  else if (strncmp(line, "- Filter mode: ", 15) == 0) sscanf(line, "- Filter mode: %hhu", &post->filterMode);
  else if (strncmp(line, "- Filter slope: ", 16) == 0) sscanf(line, "- Filter slope: %hhu", &post->filterSlope24dB);
  else if (strncmp(line, "- Filter cutoff: ", 17) == 0) sscanf(line, "- Filter cutoff: %hu", &post->filterCutoffHz);
  else if (strncmp(line, "- Filter resonance: ", 20) == 0) sscanf(line, "- Filter resonance: %hhu", &post->filterResonance);
  else if (strncmp(line, "- Filter color: ", 16) == 0) sscanf(line, "- Filter color: %hhu", &post->filterColor);
  else if (strncmp(line, "- Attack: ", 10) == 0) sscanf(line, "- Attack: %hhu", &post->attack);
  else if (strncmp(line, "- Decay: ", 9) == 0) sscanf(line, "- Decay: %hhu", &post->decay);
  else if (strncmp(line, "- Sustain: ", 11) == 0) sscanf(line, "- Sustain: %hhu", &post->sustain);
  else if (strncmp(line, "- Release: ", 11) == 0) sscanf(line, "- Release: %hhu", &post->release);
  else if (strncmp(line, "- Envelope shape: ", 18) == 0) sscanf(line, "- Envelope shape: %hhu", &post->envelopeShape);
  else return 0;
  return 1;
}

static void saveVoicePostSettings(FILE* file, const InstrumentVoicePostSettings* post) {
  fprintf(file, "- Filter enabled: %hhu\n", post->filterEnabled);
  fprintf(file, "- Filter character: %hhu\n", post->filterCharacter);
  fprintf(file, "- Filter mode: %hhu\n", post->filterMode);
  fprintf(file, "- Filter slope: %hhu\n", post->filterSlope24dB);
  fprintf(file, "- Filter cutoff: %hu\n", post->filterCutoffHz);
  fprintf(file, "- Filter resonance: %hhu\n", post->filterResonance);
  fprintf(file, "- Filter color: %hhu\n", post->filterColor);
  fprintf(file, "- Attack: %hhu\n", post->attack);
  fprintf(file, "- Decay: %hhu\n", post->decay);
  fprintf(file, "- Sustain: %hhu\n", post->sustain);
  fprintf(file, "- Release: %hhu\n", post->release);
  fprintf(file, "- Envelope shape: %hhu\n", post->envelopeShape);
}

static int loadInstrumentBraids(FILE* file, Instrument* instrument) {
  InstrumentBraids* braids = &instrument->chip.braids;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') return 0;

    if (strncmp(line, "- Model: ", 9) == 0) sscanf(line, "- Model: %hhu", &braids->model);
    else if (strncmp(line, "- Timbre: ", 10) == 0) sscanf(line, "- Timbre: %hu", &braids->timbre);
    else if (strncmp(line, "- Color: ", 9) == 0) sscanf(line, "- Color: %hu", &braids->color);
    else loadVoicePostSetting(line, braids);
    consumeLine(file);
  }
}

static int loadInstrumentEMX(FILE* file, Instrument* instrument) {
  InstrumentEMX* emx = &instrument->chip.emx;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') return 0;
    if (strncmp(line, "- Model: ", 9) == 0) sscanf(line, "- Model: %hhu", &emx->model);
    else if (strncmp(line, "- Wave: ", 8) == 0) sscanf(line, "- Wave: %hhu", &emx->wave);
    else if (strncmp(line, "- Edit 1: ", 10) == 0) sscanf(line, "- Edit 1: %hu", &emx->edit1);
    else if (strncmp(line, "- Edit 2: ", 10) == 0) sscanf(line, "- Edit 2: %hu", &emx->edit2);
    else loadVoicePostSetting(line, emx);
    consumeLine(file);
  }
}

static int loadInstrumentSoundFont(FILE* file, Instrument* instrument) {
  auto& sf = instrument->chip.soundfont;
  memset(&sf, 0, sizeof(sf));
  sf.controls = soundbankDefaultControls();
  sf.controls.bendStepCents = 0;
  const char* line;
  while ((line = peekLine(file)) != NULL && strncmp(line, "- ", 2) == 0) {
    if (strncmp(line, "- Sound bank: ", 14) == 0) {
      if (strlen(line + 14) >= sizeof(sf.bank)) return 1;
      strcpy(sf.bank, line + 14);
      sf.bank[strcspn(sf.bank, "\r\n")] = 0;
    } else if (strncmp(line, "- Sound preset: ", 16) == 0) {
      if (strlen(line + 16) >= sizeof(sf.preset)) return 1;
      strcpy(sf.preset, line + 16);
      sf.preset[strcspn(sf.preset, "\r\n")] = 0;
    } else if (strncmp(line, "- Sound controls: ", 18) == 0) {
      int t,c,r,d,a,h,dc,s,rl;
      if (sscanf(line + 18, "%d %d %d %d %d %d %d %d %d", &t,&c,&r,&d,&a,&h,&dc,&s,&rl) != 9 ||
          t < -2400 || t > 2400 || c < -1 || (c >= 0 && c < 20) || c > 20000 || r < -1 || r > 400 ||
          d < -1 || d > 20000 || a < -1 || a > 20000 || h < -1 || h > 20000 ||
          dc < -1 || dc > 20000 || s < -1 || s > 100 || rl < -1 || rl > 20000) return 1;
      sf.controls = {int16_t(t),int16_t(c),int16_t(r),int16_t(d),int16_t(a),
                     int16_t(h),int16_t(dc),int16_t(s),int16_t(rl),sf.controls.bendStepCents};
    } else if (strncmp(line, "- Sound bend step: ", 19) == 0) {
      int step;
      if (sscanf(line+19,"%d",&step)!=1 || step<0 || step>100) return 1;
      sf.controls.bendStepCents=int16_t(step);
    }
    consumeLine(file);
  }
  return 0;
}

static int loadInstrumentSample(FILE* file, Instrument* instrument) {
  InstrumentSample* sample = &instrument->chip.sample;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') break;
    if (strncmp(line, "- Sample path: ", 15) == 0) sscanf(line, "- Sample path: %255[^\n]", sample->path);
    else if (strncmp(line, "- Sample pitch: ", 16) == 0) sscanf(line, "- Sample pitch: %hhd", &sample->pitch);
    else if (strncmp(line, "- Sample speed: ", 16) == 0) sscanf(line, "- Sample speed: %hu", &sample->speedPercent);
    else if (strncmp(line, "- Sample start: ", 16) == 0) sscanf(line, "- Sample start: %hhu", &sample->start);
    else if (strncmp(line, "- Sample end: ", 14) == 0) sscanf(line, "- Sample end: %hhu", &sample->end);
    else if (strncmp(line, "- Sample loop: ", 15) == 0) sscanf(line, "- Sample loop: %hhu", &sample->loopMode);
    else if (strncmp(line, "- Sample loop start: ", 21) == 0) sscanf(line, "- Sample loop start: %hhu", &sample->loopStart);
    else if (strncmp(line, "- Sample slice: ", 16) == 0) sscanf(line, "- Sample slice: %hhu", &sample->slice);
    else if (strncmp(line, "- Sample auto sensitivity: ", 26) == 0) sscanf(line, "- Sample auto sensitivity: %hhu", &sample->autoSensitivity);
    else if (strncmp(line, "- Sample slice bounds: ", 23) == 0) {
      // Comma-separated start frames, one per slice (the last slice ends at
      // the loop end marker). Values beyond the 64-slice cap are ignored.
      const char* cursor = line + 23;
      int index = 0;
      while (*cursor && index < PROJECT_SAMPLE_MAX_SLICES) {
        char* end = NULL;
        const long value = strtol(cursor, &end, 10);
        if (end == cursor) break;
        sample->sliceBounds[index++] = (uint32_t)value;
        cursor = end;
        while (*cursor == ' ' || *cursor == ',') ++cursor;
      }
    }
    else if (strncmp(line, "- Sample stretch: ", 18) == 0) sscanf(line, "- Sample stretch: %hhu", &sample->stretchMode);
    else if (strncmp(line, "- Speed algo: ", 14) == 0) sscanf(line, "- Speed algo: %hhu", &sample->speedAlgorithm);
    else if (strncmp(line, "- Sample volume: ", 17) == 0) sscanf(line, "- Sample volume: %hhu", &instrument->volume);
    else loadVoicePostSetting(line, sample);
    consumeLine(file);
  }
  if (sample->path[0]) {
    char error[64];
    sampleLoadWav16(sample->path, sample, error, sizeof(error));
  }
  if (sample->loopMode > 4) sample->loopMode = 0;
  sample->slice = sampleNormalizeSliceEx(sample->slice);
  if (sample->autoSensitivity < 1 || sample->autoSensitivity > 99) sample->autoSensitivity = 50;
  if (sample->stretchMode > 6) sample->stretchMode = 0;
  if (sample->speedAlgorithm > 1) sample->speedAlgorithm = 0;
  return 0;
}

static int loadInstrumentAChChid(FILE* file, Instrument* instrument) {
  InstrumentAChChid* a = &instrument->chip.achchid;
  a->sidShape = 4;
  a->sidPulseWidth = 2048;
  a->bluetribeModel = a->bluetribeWave = 0;
  a->bluetribeEdit1 = a->bluetribeEdit2 = 16384;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') return 0;
    if (strncmp(line, "- Wave: ", 8) == 0) sscanf(line, "- Wave: %hhu", (uint8_t*)&a->wave);
    else if (strncmp(line, "- Fine: ", 8) == 0) sscanf(line, "- Fine: %hhd", &a->fineTune);
    else if (strncmp(line, "- Model: ", 9) == 0) sscanf(line, "- Model: %hhu", &a->model);
    else if (strncmp(line, "- Timbre: ", 10) == 0) sscanf(line, "- Timbre: %hu", &a->timbre);
    else if (strncmp(line, "- Color: ", 9) == 0) sscanf(line, "- Color: %hu", &a->color);
    else if (strncmp(line, "- Saturation: ", 14) == 0) sscanf(line, "- Saturation: %hhu", &a->saturation);
    else if (strncmp(line, "- SID shape: ", 13) == 0) sscanf(line, "- SID shape: %hhu", &a->sidShape);
    else if (strncmp(line, "- SID pulse: ", 13) == 0) sscanf(line, "- SID pulse: %hu", &a->sidPulseWidth);
    else if (strncmp(line, "- Bluetribe model: ", 19) == 0) sscanf(line, "- Bluetribe model: %hhu", &a->bluetribeModel);
    else if (strncmp(line, "- Bluetribe wave: ", 18) == 0) sscanf(line, "- Bluetribe wave: %hhu", &a->bluetribeWave);
    else if (strncmp(line, "- Bluetribe edit1: ", 19) == 0) sscanf(line, "- Bluetribe edit1: %hu", &a->bluetribeEdit1);
    else if (strncmp(line, "- Bluetribe edit2: ", 19) == 0) sscanf(line, "- Bluetribe edit2: %hu", &a->bluetribeEdit2);
    else if (strncmp(line, "- Cutoff: ", 10) == 0) sscanf(line, "- Cutoff: %hu", &a->cutoff);
    else if (strncmp(line, "- Resonance: ", 13) == 0) sscanf(line, "- Resonance: %hhu", &a->resonance);
    else if (strncmp(line, "- Env mod: ", 11) == 0) sscanf(line, "- Env mod: %hhu", &a->envMod);
    else if (strncmp(line, "- Decay: ", 9) == 0) sscanf(line, "- Decay: %hu", &a->decay);
    else if (strncmp(line, "- Accent: ", 10) == 0) sscanf(line, "- Accent: %hhu", &a->accent);
    consumeLine(file);
  }
}

static int loadInstrumentMidi(FILE* file, Instrument* instrument) {
  InstrumentMidi* m = &instrument->chip.midi;
  m->noteLength = EMPTY_VALUE_16;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') return 0;
    if (strncmp(line, "- Channel: ", 11) == 0) sscanf(line, "- Channel: %hhu", &m->channel);
    else if (strncmp(line, "- Program: ", 11) == 0) sscanf(line, "- Program: %hhu", &m->program);
    else if (strncmp(line, "- Bank high: ", 13) == 0) sscanf(line, "- Bank high: %hhu", &m->bankHigh);
    else if (strncmp(line, "- Bank low: ", 12) == 0) sscanf(line, "- Bank low: %hhu", &m->bankLow);
    else if (strncmp(line, "- CC1 number: ", 14) == 0) sscanf(line, "- CC1 number: %hhu", &m->ccNumber[0]);
    else if (strncmp(line, "- CC2 number: ", 14) == 0) sscanf(line, "- CC2 number: %hhu", &m->ccNumber[1]);
    else if (strncmp(line, "- CC3 number: ", 14) == 0) sscanf(line, "- CC3 number: %hhu", &m->ccNumber[2]);
    else if (strncmp(line, "- CC4 number: ", 14) == 0) sscanf(line, "- CC4 number: %hhu", &m->ccNumber[3]);
    else if (strncmp(line, "- Note length: ", 15) == 0) {
      unsigned value;
      char extra;
      if (sscanf(line + 15, "%u %c", &value, &extra) != 1 || (value > 255 && value != EMPTY_VALUE_16)) {
        snprintf(projectFileError, sizeof(projectFileError), "Invalid MIDI note length");
        return 1;
      }
      m->noteLength = (uint16_t)value;
    }
    consumeLine(file);
  }
}

static int loadInstrumentSCWF(FILE* file, Instrument* instrument) {
  InstrumentSCWF* scwf = &instrument->chip.scwf;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') break;
    if (strncmp(line, "- Oscillator A path: ", 21) == 0) sscanf(line, "- Oscillator A path: %255[^\n]", scwf->oscillator[0].path);
    else if (strncmp(line, "- Oscillator B path: ", 21) == 0) sscanf(line, "- Oscillator B path: %255[^\n]", scwf->oscillator[1].path);
    else if (strncmp(line, "- Detune: ", 10) == 0) sscanf(line, "- Detune: %hhu", &scwf->detune);
    else if (strncmp(line, "- Mix: ", 7) == 0) sscanf(line, "- Mix: %hhu", &scwf->mix);
    else loadVoicePostSetting(line, scwf);
    consumeLine(file);
  }
  for (int i = 0; i < 2; ++i) {
    if (!scwf->oscillator[i].path[0]) continue;
    char error[64];
    sampleLoadWav16(scwf->oscillator[i].path, &scwf->oscillator[i], error, sizeof(error));
  }
  return 0;
}

static int loadInstrumentBYOWTBL(FILE* file, Instrument* instrument) {
  InstrumentBYOWTBL* table = &instrument->chip.byowtbl;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') break;
    if (strncmp(line, "- Oscillator A path: ", 21) == 0) sscanf(line, "- Oscillator A path: %255[^\n]", table->oscillator[0].path);
    else if (strncmp(line, "- Oscillator B path: ", 21) == 0) sscanf(line, "- Oscillator B path: %255[^\n]", table->oscillator[1].path);
    else if (strncmp(line, "- Position A: ", 14) == 0) sscanf(line, "- Position A: %hhu", &table->frameIndex[0]);
    else if (strncmp(line, "- Position B: ", 14) == 0) sscanf(line, "- Position B: %hhu", &table->frameIndex[1]);
    else if (strncmp(line, "- Frame size A: ", 16) == 0) sscanf(line, "- Frame size A: %hu", &table->frameSize[0]);
    else if (strncmp(line, "- Frame size B: ", 16) == 0) sscanf(line, "- Frame size B: %hu", &table->frameSize[1]);
    else if (strncmp(line, "- Table frames A: ", 18) == 0) sscanf(line, "- Table frames A: %hu", &table->tableFrames[0]);
    else if (strncmp(line, "- Table frames B: ", 18) == 0) sscanf(line, "- Table frames B: %hu", &table->tableFrames[1]);
    else if (strncmp(line, "- Detune: ", 10) == 0) sscanf(line, "- Detune: %hhu", &table->detune);
    else if (strncmp(line, "- Mix: ", 7) == 0) sscanf(line, "- Mix: %hhu", &table->mix);
    else loadVoicePostSetting(line, table);
    consumeLine(file);
  }
  for (int i = 0; i < 2; ++i) {
    if (!table->oscillator[i].path[0]) continue;
    char error[64];
    srWavetableLoadWav(table->oscillator[i].path, &table->oscillator[i],
                       &table->frameSize[i], &table->tableFrames[i], error, sizeof(error));
  }
  return 0;
}

static int loadInstrumentAudioIn(FILE* file, Instrument* instrument) {
  while (const char* line = peekLine(file)) {
    if (line[0] == '#') break;
    if (strncmp(line, "- Input source: ", 15) == 0) {
      unsigned int source = 0;
      if (sscanf(line + 15, "%u", &source) == 1 && source <= PROJECT_MAX_TRACKS)
        instrument->audioInputSource = (InstrumentAudioInputSource)source;
    } else loadVoicePostSetting(line, &instrument->chip.audioIn);
    consumeLine(file);
  }
  return 0;
}

static int loadInstrumentLayer(FILE* file, Instrument* instrument) {
  for (int i = 0; i < INSTRUMENT_LAYER_COUNT; ++i) {
    char* line = peekLine(file);
    unsigned slot, transpose, volume;
    char tail;
    if (!line || sscanf(line, "- Layer: %u,%u,%u %c", &slot, &transpose, &volume, &tail) != 3 ||
        slot > 255 || transpose > 255 || volume > 255) return 1;
    auto& entry = instrument->chip.layer.entries[i];
    entry.instrument = slot < PROJECT_MAX_INSTRUMENTS ? (uint8_t)slot : EMPTY_VALUE_8;
    entry.transpose = (uint8_t)transpose;
    entry.volume = (uint8_t)volume;
    consumeLine(file);
  }
  return 0;
}

static int loadInstrumentPlaits(FILE* file, Instrument* instrument) {
  InstrumentPlaits* p = &instrument->chip.plaits;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') return 0;
    if (strncmp(line, "- Engine: ", 10) == 0) sscanf(line, "- Engine: %hhu", &p->engine);
    else if (strncmp(line, "- Harmonics: ", 13) == 0) sscanf(line, "- Harmonics: %hu", &p->harmonics);
    else if (strncmp(line, "- Timbre: ", 10) == 0) sscanf(line, "- Timbre: %hu", &p->timbre);
    else if (strncmp(line, "- Morph: ", 9) == 0) sscanf(line, "- Morph: %hu", &p->morph);
    else if (strncmp(line, "- Aux mix: ", 11) == 0) sscanf(line, "- Aux mix: %hhu", &p->auxMix);
    else if (strncmp(line, "- Envelope mode: ", 17) == 0) sscanf(line, "- Envelope mode: %hhu", &p->envelopeMode);
    else loadVoicePostSetting(line, p);
    consumeLine(file);
  }
}

// Load modulation data
static int loadInstrumentDrumSynth(FILE* file, Instrument* instrument) {
  InstrumentDrumSynth* d = &instrument->chip.drumSynth;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') return 0;
    if (strncmp(line, "- Engine: ", 10) == 0) sscanf(line, "- Engine: %hhu", (uint8_t*)&d->engine);
    else if (strncmp(line, "- Drum decay: ", 14) == 0) sscanf(line, "- Drum decay: %hhu", &d->decay);
    else if (strncmp(line, "- Tone: ", 8) == 0) sscanf(line, "- Tone: %hhu", &d->tone);
    else if (strncmp(line, "- Sweep: ", 9) == 0) sscanf(line, "- Sweep: %hhu", &d->sweep);
    else if (strncmp(line, "- Noise: ", 9) == 0) sscanf(line, "- Noise: %hhu", &d->noise);
    else if (strncmp(line, "- FM: ", 6) == 0) sscanf(line, "- FM: %hhu", &d->fm);
    else if (strncmp(line, "- Drive: ", 9) == 0) sscanf(line, "- Drive: %hhu", &d->drive);
    else loadVoicePostSetting(line, d);
    consumeLine(file);
  }
}

static int loadInstrumentMonk(FILE* file, Instrument* instrument) {
  InstrumentMonk* m = &instrument->chip.monk;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') { m->unison = std::clamp(int(m->unison), 1, 10); return 0; }
    if (strncmp(line, "- Vowel: ", 9) == 0) sscanf(line, "- Vowel: %hhu", &m->vowel);
    else if (strncmp(line, "- Voice: ", 9) == 0) sscanf(line, "- Voice: %hhu", &m->character);
    else if (strncmp(line, "- Breath: ", 10) == 0) sscanf(line, "- Breath: %hhu", &m->breath);
    else if (strncmp(line, "- Glide: ", 9) == 0) sscanf(line, "- Glide: %hhu", &m->glide);
    else if (strncmp(line, "- Vibrato: ", 11) == 0) sscanf(line, "- Vibrato: %hhu", &m->vibrato);
    else if (strncmp(line, "- Vib rate: ", 12) == 0) sscanf(line, "- Vib rate: %hhu", &m->rate);
    else if (strncmp(line, "- Unison: ", 10) == 0) sscanf(line, "- Unison: %hhu", &m->unison);
    else if (strncmp(line, "- Detune: ", 10) == 0) sscanf(line, "- Detune: %hhu", &m->detune);
    else if (strncmp(line, "- Voice spread: ", 16) == 0) sscanf(line, "- Voice spread: %hhu", &m->voiceSpread);
    else if (strncmp(line, "- Delay mix: ", 13) == 0) sscanf(line, "- Delay mix: %hhu", &m->delayMix);
    else if (strncmp(line, "- Delay rate: ", 14) == 0) sscanf(line, "- Delay rate: %hhu", &m->delayRate);
    else if (strncmp(line, "- Level: ", 9) == 0) sscanf(line, "- Level: %hhu", &m->level);
    else if (strncmp(line, "- Monk factory: ", 16) == 0) sscanf(line, "- Monk factory: %hhu", &m->factory);
    else if (strncmp(line, "- Attack: ", 10) == 0) sscanf(line, "- Attack: %hhu", &m->attack);
    else if (strncmp(line, "- Decay: ", 9) == 0) sscanf(line, "- Decay: %hhu", &m->decay);
    else if (strncmp(line, "- Sustain: ", 11) == 0) sscanf(line, "- Sustain: %hhu", &m->sustain);
    else if (strncmp(line, "- Release: ", 11) == 0) sscanf(line, "- Release: %hhu", &m->release);
    consumeLine(file);
  }
}

static int loadInstrumentMME(FILE* file, Instrument* instrument) {
  InstrumentMME* m = &instrument->chip.mme;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') return 0;
    if (strncmp(line, "- Model: ", 9) == 0) sscanf(line, "- Model: %hhu", (uint8_t*)&m->model);
    else if (strncmp(line, "- Waves: ", 9) == 0) sscanf(line, "- Waves: %hhu", &m->waves);
    else if (strncmp(line, "- Interval: ", 12) == 0) sscanf(line, "- Interval: %hhu", &m->interval);
    else if (strncmp(line, "- Amount: ", 10) == 0) sscanf(line, "- Amount: %hhu", &m->amount);
    else if (strncmp(line, "- Flow: ", 8) == 0) sscanf(line, "- Flow: %hhu", &m->flow);
    else if (strncmp(line, "- Feedback: ", 12) == 0) sscanf(line, "- Feedback: %hhu", &m->feedback);
    else if (strncmp(line, "- Shaper: ", 10) == 0) sscanf(line, "- Shaper: %hhu", &m->shaper);
    else loadVoicePostSetting(line, m);
    consumeLine(file);
  }
}

static int loadInstrumentSintered(FILE* file, Instrument* instrument) {
  InstrumentSintered* s = &instrument->chip.sintered;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') return 0;
    if (strncmp(line, "- Model: ", 9) == 0) sscanf(line, "- Model: %hhu", (uint8_t*)&s->model);
    else if (strncmp(line, "- Sintered decay: ", 18) == 0) sscanf(line, "- Sintered decay: %hhu", &s->decay);
    else if (strncmp(line, "- Mod: ", 7) == 0) sscanf(line, "- Mod: %hhu", &s->mod);
    else if (strncmp(line, "- A: ", 5) == 0) sscanf(line, "- A: %hhu", &s->a);
    else if (strncmp(line, "- B: ", 5) == 0) sscanf(line, "- B: %hhu", &s->b);
    else if (strncmp(line, "- Motion: ", 10) == 0) sscanf(line, "- Motion: %hhu", &s->motion);
    else if (strncmp(line, "- C: ", 5) == 0) sscanf(line, "- C: %hhu", &s->c);
    else if (strncmp(line, "- Gate: ", 8) == 0) sscanf(line, "- Gate: %hhu", &s->gate);
    else loadVoicePostSetting(line, s);
    consumeLine(file);
  }
}

static int loadInstrumentBass808(FILE* file, Instrument* instrument) {
  InstrumentBass808* b = &instrument->chip.bass808;
  b->envelopeMode = 2;
  while (1) {
    char* line = peekLine(file);
    if (line == NULL || line[0] == '#') return 0;
    if (strncmp(line, "- Waveform: ", 12) == 0) sscanf(line, "- Waveform: %hhu", &b->waveform);
    else if (strncmp(line, "- Sub waveform: ", 16) == 0) sscanf(line, "- Sub waveform: %hhu", &b->subWaveform);
    else if (strncmp(line, "- Sub level: ", 13) == 0) sscanf(line, "- Sub level: %hhu", &b->subLevel);
    else if (strncmp(line, "- Drive: ", 9) == 0) sscanf(line, "- Drive: %hhu", &b->drive);
    else if (strncmp(line, "- Glide: ", 9) == 0) sscanf(line, "- Glide: %hhu", &b->glide);
    else if (strncmp(line, "- Envelope mode: ", 17) == 0) sscanf(line, "- Envelope mode: %hhu", &b->envelopeMode);
    else loadVoicePostSetting(line, b);
    consumeLine(file);
  }
}

static int loadModulation(FILE* file, Instrument* instrument) {
  for (int i = 0; i < 4; i++) {
    char* line = peekLine(file);
    if (line == NULL) return 1;
    if (line[0] == '#') return 0;

    char modPrefix[32];
    snprintf(modPrefix, 32, "- Mod%d: ", i + 1);

    if (strncmp(line, modPrefix, strlen(modPrefix)) == 0) {
      instrument->modulation[i].p5 = 0;
      sscanf(line + strlen(modPrefix), "%hhu,%hhu,%hhd,%hhu,%hhu,%hhu,%hhu,%hhu",
        (uint8_t*)&instrument->modulation[i].type,
        &instrument->modulation[i].destination,
        &instrument->modulation[i].amount,
        &instrument->modulation[i].p1,
        &instrument->modulation[i].p2,
        &instrument->modulation[i].p3,
        &instrument->modulation[i].p4,
        &instrument->modulation[i].p5);
      if (instrument->modulation[i].type == ModulationType::StickVelocity) {
        instrument->modulation[i].type = ModulationType::StickLinear;
      }
      if (instrument->modulation[i].type == ModulationType::Audio &&
          (!audioModulationModeValid(instrument->modulation[i].p5) ||
           !audioModulationModeSupported(instrument->type, audioModulationMode(instrument->modulation[i])))) {
        snprintf(projectFileError, sizeof(projectFileError), "Unsupported Audio modulation mode");
        return 1;
      }
      if (projectFileVersion < 3 && instrument->type == InstrumentType::Sample &&
          instrument->modulation[i].destination >= 5) {
        instrument->modulation[i].destination += 2;
      }
    }
    consumeLine(file);
  }
  return 0;
}

static int loadInstrumentOPLL(FILE* file, Instrument* instrument) {
  InstrumentOPLL value{}; unsigned seen = 0; bool ampSeen = false, toneSeen = false;
  while (char* line = peekLine(file)) {
    if (line[0] == '#') break;
    int a[8]{}; char extra;
    if (strncmp(line, "- OPLL schema: ", 15) == 0) {
      if ((seen & 1) || sscanf(line + 15, "%d %c", &a[0], &extra) != 1 || a[0] != 1) return 1;
      value.schema = 1; seen |= 1;
    } else if (strncmp(line, "- Program: ", 11) == 0) {
      if ((seen & 2) || sscanf(line + 11, "%d %c", &a[0], &extra) != 1 || a[0] < 0 || a[0] > 15) return 1;
      value.program = a[0]; seen |= 2;
    } else if (strncmp(line, "- Fine tune: ", 13) == 0) {
      if ((seen & 4) || sscanf(line + 13, "%d %c", &a[0], &extra) != 1 || a[0] < -100 || a[0] > 100) return 1;
      value.fineTune = a[0]; seen |= 4;
    } else if (strncmp(line, "- Tone bytes: ", 14) == 0) {
      if ((seen & 8) || sscanf(line + 14, "%d,%d,%d,%d,%d,%d,%d,%d %c", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7], &extra) != 8) return 1;
      for (int i = 0; i < 8; ++i) { if (a[i] < 0 || a[i] > 255) return 1; value.patch[i] = a[i]; }
      seen |= 8;
    } else if (strncmp(line, "- OPLL bank: ", 13) == 0) {
      if ((seen & 16) || sscanf(line + 13, "%d %c", &a[0], &extra) != 1 || a[0] < 0 || a[0] > 65535) return 1;
      value.bankId = a[0]; seen |= 16;
    } else if (strncmp(line, "- OPLL name: ", 13) == 0) {
      if ((seen & 32) || strlen(line + 13) >= sizeof(value.presetName)) return 1;
      strcpy(value.presetName, line + 13); seen |= 32;
    } else if (loadFMAmpSetting(line, value.amp, ampSeen) != 1 && loadFMToneSetting(line, value.tone, toneSeen) != 1) return 1;
    consumeLine(file);
  }
  if ((seen & 15) != 15) return 1;
  if (!(seen & 16)) value.bankId = 300 + int(instrument->type);
  if (!(seen & 32)) strncpy(value.presetName, instrument->name, sizeof(value.presetName)-1);
  instrument->chip.opll = value;
  return 0;
}

static int loadSimpleChip(FILE* file, Instrument* instrument) {
  InstrumentSimpleChip p{};p.filterColor=128;bool seen=false,bassSeen=false,programSeen=false;
  p.segaBassExtension=instrument->type==InstrumentType::SegaPSG;
  while(char* line=peekLine(file)) {
    if(line[0]=='#')break;
    if(!strncmp(line,"- Simple chip: ",15)) {
      int v[13];char tail;
      if(seen||sscanf(line+15,"%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d %c",&v[0],&v[1],&v[2],&v[3],&v[4],&v[5],&v[6],&v[7],&v[8],&v[9],&v[10],&v[11],&v[12],&tail)!=13)return 1;
      for(int i=0;i<12;++i)if(v[i]<0||v[i]>255)return 1;
      if(v[12]<-100||v[12]>100)return 1;
      p.schema=v[0];p.preset=v[1];p.mode=v[2];p.noiseRate=v[3];p.noiseDivisor=v[4];p.noiseShift=v[5];p.envelopeInitial=v[6];p.envelopePeriod=v[7];p.envelopeIncrease=v[8];p.sweepPeriod=v[9];p.sweepShift=v[10];p.sweepNegate=v[11];p.fineTune=v[12];seen=true;
    }else if(!strncmp(line,"- Sega bass: ",13)) {
      int v;char tail;
      if(bassSeen||instrument->type!=InstrumentType::SegaPSG||sscanf(line+13,"%d %c",&v,&tail)!=1||v<0||v>1)return 1;
      p.segaBassExtension=v;bassSeen=true;
    }else if(!strncmp(line,"- Source ",9)){if(loadChipProgramLine(line,p.program,programSeen)!=1)return 1;}
    else if(!loadVoicePostSetting(line,&p))return 1;
    consumeLine(file);
  }
  if(!seen||!validSimpleChip(instrument->type,p))return 1;instrument->chip.simpleChip=p;return 0;
}
static void saveSimpleChip(FILE* file,const Instrument* instrument) {
  const auto& p=instrument->chip.simpleChip;
  fprintf(file,"- Simple chip: %u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%d\n",p.schema,p.preset,p.mode,p.noiseRate,p.noiseDivisor,p.noiseShift,p.envelopeInitial,p.envelopePeriod,p.envelopeIncrease,p.sweepPeriod,p.sweepShift,p.sweepNegate,p.fineTune);
  saveVoicePostSettings(file,&p);
  saveChipProgram(file,p.program);
  if(instrument->type==InstrumentType::SegaPSG)fprintf(file,"- Sega bass: %u\n",p.segaBassExtension);
}

// The EQ bank is written before "- Transpose:", which older versions skip
// over, and only when the instrument has one.
static void loadInstrumentEQLine(const char* line, Instrument* instrument) {
  int bank;
  char tail;
  if (sscanf(line, "- EQ: %d %c", &bank, &tail) == 1 && bank >= 0 && bank < PROJECT_EQ_BANKS)
    instrument->eq = (uint8_t)bank;
}

static int saveInstrumentClap(FILE* file, Instrument* instrument) {
  const auto& config = instrument->chip.clap;
  const char* terminator = (const char*)memchr(config.pluginId, 0, sizeof(config.pluginId));
  if (!terminator || config.parameterCount > CLAP_INSTRUMENT_PARAMETER_COUNT ||
      (config.adsrParameterMask & ~((1u << CLAP_ADSR_PARAMETER_COUNT) - 1)) ||
      (config.modulatableParameterMask & ~((1u << config.parameterCount) - 1)) ||
      (config.modulatableAdsrMask & ~config.adsrParameterMask) ||
      config.adsrParameterMappingVersion > 1 ||
      config.stateSize > CLAP_STATE_CAPACITY) {
    snprintf(projectFileError, 40, "Invalid CLAP instrument data");
    return 1;
  }
  const unsigned idLength = (unsigned)(terminator - config.pluginId);
  fprintf(file, "- CLAP plugin: %u,%u,%u,%u,%u,%u,%u\n", idLength, config.parameterCount,
    config.stateSize, config.adsrParameterMask, config.adsrParameterMappingVersion,
    config.modulatableParameterMask, config.modulatableAdsrMask);
  if (idLength && saveBinaryData(file, (const uint8_t*)config.pluginId, (uint16_t)idLength)) return 1;
  for (unsigned i = 0; i < config.parameterCount; ++i) {
    if (!clapParameterAssigned(config, i)) {
      if (config.modulatableParameterMask & (1u << i)) return 1;
      fprintf(file, "- CLAP parameter: empty\n");
      continue;
    }
    if (!isfinite(config.parameterValues[i]) ||
        config.parameterValues[i] < 0 || config.parameterValues[i] > 1 ||
        !memchr(config.parameterNames[i], 0, sizeof(config.parameterNames[i]))) {
      snprintf(projectFileError, 40, "Invalid CLAP parameter data");
      return 1;
    }
    for (const unsigned char* p = (const unsigned char*)config.parameterNames[i]; *p; ++p)
      if (*p < 32 || *p == 127) {
        snprintf(projectFileError, 40, "Invalid CLAP parameter name");
        return 1;
      }
    for (unsigned previous = 0; previous < i; ++previous)
      if (config.parameterIds[previous] == config.parameterIds[i]) return 1;
    fprintf(file, "- CLAP parameter: %u,%.17g,%s\n",
            config.parameterIds[i], config.parameterValues[i], config.parameterNames[i]);
  }
  for (unsigned slot = 0; slot < CLAP_ADSR_PARAMETER_COUNT; ++slot) {
    if (!(config.adsrParameterMask & (1u << slot))) continue;
    const uint32_t id = config.adsrParameterIds[slot];
    const double value = config.adsrParameterValues[slot];
    if (id == UINT32_MAX || !isfinite(value) || value < 0 || value > 1) {
      snprintf(projectFileError, 40, "Invalid CLAP ADSR parameter");
      return 1;
    }
    for (unsigned i = 0; i < config.parameterCount; ++i)
      if (config.parameterIds[i] == id) return 1;
    for (unsigned previous = 0; previous < slot; ++previous)
      if ((config.adsrParameterMask & (1u << previous)) &&
          config.adsrParameterIds[previous] == id) return 1;
    fprintf(file, "- CLAP ADSR parameter: %u,%.17g\n", id, value);
  }
  if (!config.stateSize) return 0;
  std::vector<uint8_t> state(config.stateSize);
  if (!clapStateCopy(config.stateHandle, state.data(), config.stateSize)) {
    snprintf(projectFileError, 40, "Invalid CLAP instrument state");
    return 1;
  }
  return saveBinaryData(file, state.data(), config.stateSize);
}

// Main load function
int instrumentLoadData(FILE* file, Instrument* instrument, Project* p) {
  instrumentClear(instrument);

  // Read common fields first
  while (1) {
    char* line = peekLine(file);
    if (line == NULL) return 1;
    if (line[0] == '#') return 0;

    if (strncmp(line, "- Name: ", 8) == 0) {
      snprintf(instrument->name, sizeof(instrument->name), "%s", line + 8);
      instrument->name[strcspn(instrument->name, "\r\n")] = 0;
    } else if (strncmp(line, "- Type: ", 8) == 0) {
      int type; char extra;
      if (sscanf(line + 8, "%d %c", &type, &extra) != 1 || type < 0 || type >= (int)InstrumentType::totalCount) return 1;
      // Reject an unavailable personal-engine slot instead of misreading it as SoundFont.
      instrument->type = (InstrumentType)type;
    } else if (strncmp(line, "- Table speed: ", 15) == 0) {
      sscanf(line, "- Table speed: %hhu", &instrument->tableSpeed);
    } else if (strncmp(line, "- Volume: ", 10) == 0) {
      sscanf(line, "- Volume: %hhu", &instrument->volume);
    } else if (strncmp(line, "- Pan: ", 7) == 0) {
      sscanf(line, "- Pan: %hhu", &instrument->pan);
    } else if (strncmp(line, "- Amp: ", 7) == 0) {
      unsigned value;
      char extra;
      if (sscanf(line + 7, "%u %c", &value, &extra) != 1 || value > 24) return 1;
      instrument->amp = (uint8_t)value;
    } else if (strncmp(line, "- EQ: ", 6) == 0) {
      loadInstrumentEQLine(line, instrument);
    } else if (strncmp(line, "- Transpose: ", 13) == 0) {
      sscanf(line, "- Transpose: %hhu", &instrument->transposeEnabled);
      consumeLine(file);
      // After reading transpose, check what comes next
      break;
    }
    consumeLine(file);
  }

  // Older CCT/CNI files have no Color line. instrumentClear() zeroes the union.
  if (InstrumentVoicePostSettings* post = instrumentVoicePostSettings(instrument))
    post->filterColor = 128;
  // Older DigiSophie files omitted the amplitude envelope entirely.
  if (instrument->type == InstrumentType::DigiSophie) {
    auto& post = static_cast<InstrumentVoicePostSettings&>(instrument->chip.drumSynth);
    post.sustain = 255;
    post.envelopeShape = 0x80;
  }

  // Check version to determine format
  if (projectFileVersion == 1) {
    // Legacy format (version 1.0): no modulation, no "Chip data:" separator
    // Only AY1 instruments existed in version 1.0
    if (instrument->type == InstrumentType::AY1) {
      if (loadInstrumentAY1Legacy(file, instrument)) return 1;
    }
    return 0;
  }

  // New format (version 2.0): read modulation and chip data sections
  char* line = peekLine(file);
  if (line == NULL) return 1;

  if (strncmp(line, "- Modulation:", 13) == 0) {
    consumeLine(file);
    if (loadModulation(file, instrument)) return 1;
    line = peekLine(file);  // Read next line after modulation
    if (line == NULL) return 1;
  }

  if (strncmp(line, "- Chip data:", 12) == 0) {
    consumeLine(file);
    // Pre-merge Fatty test builds used DigiSophie's already published type ID.
    line = peekLine(file);
    if (instrument->type == InstrumentType::DigiSophie && line &&
        strncmp(line, "- Waveform: ", 12) == 0) {
      instrument->type = InstrumentType::Bass808;
      instrument->chip.bass808.filterColor = 128;
    }
    // Load chip-specific data based on instrument type
    switch (instrument->type) {
      case InstrumentType::AY1:
        if (loadInstrumentAY1(file, instrument)) return 1;
        break;
      case InstrumentType::AY2:
        if (loadInstrumentAY2(file, instrument)) return 1;
        break;
      case InstrumentType::AYSample:
        if (loadInstrumentAYSample(file, instrument)) return 1;
        break;
      case InstrumentType::Braids:
        if (loadInstrumentBraids(file, instrument)) return 1;
        break;
      case InstrumentType::EMX:
        if (loadInstrumentEMX(file, instrument)) return 1;
        break;
      case InstrumentType::AChChid:
        if (loadInstrumentAChChid(file, instrument)) return 1;
        break;
      case InstrumentType::SoundFont:
        if(loadInstrumentSoundFont(file,instrument)) return 1;
        break;
      case InstrumentType::Sample:
        if (loadInstrumentSample(file, instrument)) return 1;
        break;
      case InstrumentType::SCWF:
        if (loadInstrumentSCWF(file, instrument)) return 1;
        break;
      case InstrumentType::BYOWTBL:
        if (loadInstrumentBYOWTBL(file, instrument)) return 1;
        break;
      case InstrumentType::Plaits:
      case InstrumentType::PlaitsAlt:
        if (loadInstrumentPlaits(file, instrument)) return 1;
        break;
      case InstrumentType::DigiSophie:
      case InstrumentType::DrumSynth:
        if (loadInstrumentDrumSynth(file, instrument)) return 1;
        break;
      case InstrumentType::Monk:
        if (loadInstrumentMonk(file, instrument)) return 1;
        break;
      case InstrumentType::AudioIn:
        if (loadInstrumentAudioIn(file, instrument)) return 1;
        break;
      case InstrumentType::Layer:
        if (projectFileVersion < 12 || loadInstrumentLayer(file, instrument)) return 1;
        break;
      case InstrumentType::MME:
        if (loadInstrumentMME(file, instrument)) return 1;
        break;
      case InstrumentType::Sintered:
        if (loadInstrumentSintered(file, instrument)) return 1;
        break;
      case InstrumentType::Bass808:
        if (loadInstrumentBass808(file, instrument)) return 1;
        break;
      case InstrumentType::Clap:
        if (loadInstrumentClap(file, instrument)) return 1;
        break;
      case InstrumentType::SID:
        if(projectFileVersion<7||loadSIDData(file,instrument))return 1;break;
      case InstrumentType::SegaPSG:
      case InstrumentType::GBPulse:
      case InstrumentType::GBNoise:
        if(projectFileVersion<6 || loadSimpleChip(file,instrument))return 1;break;
      case InstrumentType::GenesisFM:
      case InstrumentType::ArcadeFM:
        if(projectFileVersion<6 || loadFourOpData(file,instrument))return 1;break;
      case InstrumentType::DX7:
        if(projectFileVersion<6 || loadDX7Data(file,instrument))return 1;break;
      case InstrumentType::OPL2:
      case InstrumentType::OPL3:
        if (projectFileVersion < 6 || loadOPLData(file, instrument)) return 1;
        break;
      case InstrumentType::OPLL:
      case InstrumentType::VRC7:
        if (projectFileVersion < 6 || loadInstrumentOPLL(file, instrument)) return 1;
        break;
      case InstrumentType::Midi:
        if (loadInstrumentMidi(file, instrument)) return 1;
        break;
      default:
        break;
    }
  }

  if (instrument->type == InstrumentType::Braids &&
      instrument->chip.braids.filterCutoffHz > FILTER_CUTOFF_MAX_HZ) {
    instrument->chip.braids.filterCutoffHz = FILTER_CUTOFF_MAX_HZ;
  } else if (instrument->type == InstrumentType::EMX) {
    InstrumentEMX* emx = &instrument->chip.emx;
    if (emx->model >= static_cast<uint8_t>(EMXModel::totalCount))
      emx->model = static_cast<uint8_t>(EMXModel::waveForm);
    if (emx->wave >= emxWaveCount(emx->model)) emx->wave = 0;
    if (emx->edit1 > 32767) emx->edit1 = 32767;
    if (emx->edit2 > 32767) emx->edit2 = 32767;
    if (emx->filterCutoffHz > FILTER_CUTOFF_MAX_HZ)
      emx->filterCutoffHz = FILTER_CUTOFF_MAX_HZ;
  } else if ((instrument->type == InstrumentType::Plaits || instrument->type == InstrumentType::PlaitsAlt) &&
             instrument->chip.plaits.filterCutoffHz > FILTER_CUTOFF_MAX_HZ) {
    instrument->chip.plaits.filterCutoffHz = FILTER_CUTOFF_MAX_HZ;
  } else if (instrument->type == InstrumentType::Sample &&
             instrument->chip.sample.filterCutoffHz > FILTER_CUTOFF_MAX_HZ) {
    instrument->chip.sample.filterCutoffHz = FILTER_CUTOFF_MAX_HZ;
  } else if (instrument->type == InstrumentType::DrumSynth || instrument->type == InstrumentType::DigiSophie) {
    InstrumentDrumSynth* d = &instrument->chip.drumSynth;
    if ((uint8_t)d->engine >= (uint8_t)DrumSynthEngine::totalCount) d->engine = DrumSynthEngine::kick;
    if (instrument->type == InstrumentType::DigiSophie && (uint8_t)d->engine > 3) d->engine = DrumSynthEngine::kick;
    if (d->filterCutoffHz > FILTER_CUTOFF_MAX_HZ) d->filterCutoffHz = FILTER_CUTOFF_MAX_HZ;
  } else if (instrument->type == InstrumentType::Bass808) {
    InstrumentBass808* b = &instrument->chip.bass808;
    if ((uint8_t)b->waveform >= (uint8_t)Bass808Waveform::totalCount) b->waveform = (uint8_t)Bass808Waveform::sine;
    if (b->subWaveform > 4) b->subWaveform = 0;
    // Legacy instruments saved before the EnvMode row load as VCA (same
    // convention as plaits: 1 is a legacy alias for the ADSR mode).
    if (b->envelopeMode == 1) b->envelopeMode = 2;
    if (b->envelopeMode > 2) b->envelopeMode = 2;
    if (b->subWaveform > 4) b->subWaveform = 0;
    if (b->filterCutoffHz > FILTER_CUTOFF_MAX_HZ) b->filterCutoffHz = FILTER_CUTOFF_MAX_HZ;
  } else if (instrument->type == InstrumentType::MME) {
    InstrumentMME* m = &instrument->chip.mme;
    if ((uint8_t)m->model >= (uint8_t)MMEModel::totalCount) m->model = MMEModel::ring;
    if (m->filterCutoffHz > FILTER_CUTOFF_MAX_HZ) m->filterCutoffHz = FILTER_CUTOFF_MAX_HZ;
  } else if (instrument->type == InstrumentType::Sintered) {
    InstrumentSintered* s = &instrument->chip.sintered;
    if ((uint8_t)s->model >= (uint8_t)SinteredModel::totalCount) s->model = SinteredModel::knot;
    s->gate = s->gate != 0;
    if (s->filterCutoffHz > FILTER_CUTOFF_MAX_HZ) s->filterCutoffHz = FILTER_CUTOFF_MAX_HZ;
  }

  if(isFourOp(instrument->type)&&!validFourOp(instrument->type,instrument->chip.fourOp))return 1;
  if(instrument->type==InstrumentType::DX7&&!validDX7(instrument->chip.dx7))return 1;
  if (isSimpleChip(instrument->type) && !validSimpleChip(instrument->type,instrument->chip.simpleChip))return 1;
  if (isOPL(instrument->type) && !validOPL(instrument->type, instrument->chip.opl)) return 1;
  if (isOPLL(instrument->type) && instrument->chip.opll.schema != 1) return 1;
  return 0;
}

// Save AY1 instrument data
static int saveInstrumentAY1(FILE* file, Instrument* instrument) {
  // Save volume envelope as ADSR values (for backward compatibility in file format)
  Modulation* ve = &instrument->chip.ay.volumeEnvelope;
  fprintf(file, "- Volume envelope: %hhu,%hhu,%hhu,%hhu\n",
    ve->p1, ve->p2, ve->p3, ve->p4);  // A, D, S, R
  fprintf(file, "- Auto envelope: %hhd,%hhd\n",
    instrument->chip.ay.autoEnvN, instrument->chip.ay.autoEnvD);
  fprintf(file, "- Default mixer: %02X\n", instrument->chip.ay.defaultMixer);
  return 0;
}

// Save AY2 instrument data
static int saveInstrumentAY2(FILE* file, Instrument* instrument) {
  // Tone oscillator
  fprintf(file, "- Tone on: %hhu\n", instrument->chip.ay2.oscTone.isOn);
  fprintf(file, "- Tone pitch flag: %hhu\n", instrument->chip.ay2.oscTone.pitchFlag);
  fprintf(file, "- Tone pitch offset: %hhd\n", instrument->chip.ay2.oscTone.pitchOffset);
  fprintf(file, "- Tone fine tune: %hhd\n", instrument->chip.ay2.oscTone.fineTune);

  // Noise oscillator
  fprintf(file, "- Noise on: %hhu\n", instrument->chip.ay2.oscNoise.isOn);
  fprintf(file, "- Noise period: %hhu\n", instrument->chip.ay2.oscNoise.noisePeriod);

  // Envelope oscillator
  fprintf(file, "- Envelope shape: %hhu\n", instrument->chip.ay2.oscEnvelope.shape);
  fprintf(file, "- Envelope auto N: %hhu\n", instrument->chip.ay2.oscEnvelope.autoEnvN);
  fprintf(file, "- Envelope auto D: %hhu\n", instrument->chip.ay2.oscEnvelope.autoEnvD);
  fprintf(file, "- Envelope pitch flag: %hhu\n", instrument->chip.ay2.oscEnvelope.pitchFlag);
  fprintf(file, "- Envelope pitch offset: %hhd\n", instrument->chip.ay2.oscEnvelope.pitchOffset);
  fprintf(file, "- Envelope fine tune: %hhd\n", instrument->chip.ay2.oscEnvelope.fineTune);

  // Software oscillator
  fprintf(file, "- Software type: %hhu\n", instrument->chip.ay2.oscSoftware.type);
  fprintf(file, "- Software pitch flag: %hhu\n", instrument->chip.ay2.oscSoftware.pitchFlag);
  fprintf(file, "- Software pitch offset: %hhd\n", instrument->chip.ay2.oscSoftware.pitchOffset);
  fprintf(file, "- Software fine tune: %hhd\n", instrument->chip.ay2.oscSoftware.fineTune);
  fprintf(file, "- Pulse Width: %hhu\n", instrument->chip.ay2.oscSoftware.pulseWidth);
  fprintf(file, "- Pulse Low: %hhu\n", instrument->chip.ay2.oscSoftware.pulseLow);
  fprintf(file, "- Wavetable Index: %hhu\n", instrument->chip.ay2.oscSoftware.wavetableIndex);
  fprintf(file, "- FM depth: %hhu\n", instrument->chip.ay2.oscSoftware.fmDepth);
  fprintf(file, "- Env Shape Pair: %hhu\n", instrument->chip.ay2.oscSoftware.envShapePair);

  return 0;
}

// Save AYSample instrument data
static int saveInstrumentAYSample(FILE* file, Instrument* instrument) {
  // Tone oscillator
  fprintf(file, "- Tone on: %hhu\n", instrument->chip.aySample.oscTone.isOn);
  fprintf(file, "- Tone pitch flag: %hhu\n", instrument->chip.aySample.oscTone.pitchFlag);
  fprintf(file, "- Tone pitch offset: %hhd\n", instrument->chip.aySample.oscTone.pitchOffset);
  fprintf(file, "- Tone fine tune: %hhd\n", instrument->chip.aySample.oscTone.fineTune);

  // Noise oscillator
  fprintf(file, "- Noise on: %hhu\n", instrument->chip.aySample.oscNoise.isOn);
  fprintf(file, "- Noise period: %hhu\n", instrument->chip.aySample.oscNoise.noisePeriod);

  // Sample parameters
  fprintf(file, "- Sample name: %s\n", instrument->chip.aySample.sampleName);
  fprintf(file, "- Sample rate: %hu\n", instrument->chip.aySample.sampleRate);
  fprintf(file, "- Sample start: %04X\n", instrument->chip.aySample.sampleStart);
  fprintf(file, "- Sample length: %04X\n", instrument->chip.aySample.sampleLength);
  fprintf(file, "- Sample loop start: %04X\n", instrument->chip.aySample.sampleLoopStart);
  fprintf(file, "- Sample pitch offset: %hhd\n", instrument->chip.aySample.pitchOffset);
  fprintf(file, "- Sample fine tune: %hhd\n", instrument->chip.aySample.fineTune);

  // Save sample data as a separate #### section
  if (instrument->chip.aySample.fileLength > 0 && instrument->chip.aySample.sampleData != NULL) {
    fprintf(file, "\n#### Sample Data\n\n");
    saveBinaryData(file,
                  instrument->chip.aySample.sampleData,
                  instrument->chip.aySample.fileLength);
  }

  return 0;
}

static int saveInstrumentBraids(FILE* file, Instrument* instrument) {
  InstrumentBraids* braids = &instrument->chip.braids;
  fprintf(file, "- Model: %hhu\n", braids->model);
  fprintf(file, "- Timbre: %hu\n", braids->timbre);
  fprintf(file, "- Color: %hu\n", braids->color);
  saveVoicePostSettings(file, braids);
  return 0;
}

static int saveInstrumentEMX(FILE* file, Instrument* instrument) {
  InstrumentEMX* emx = &instrument->chip.emx;
  fprintf(file, "- Model: %hhu\n", emx->model);
  fprintf(file, "- Wave: %hhu\n", emx->wave);
  fprintf(file, "- Edit 1: %hu\n", emx->edit1);
  fprintf(file, "- Edit 2: %hu\n", emx->edit2);
  saveVoicePostSettings(file, emx);
  return 0;
}

static int saveInstrumentSample(FILE* file, Instrument* instrument) {
  InstrumentSample* sample = &instrument->chip.sample;
  fprintf(file, "- Sample path: %s\n", sample->path);
  fprintf(file, "- Sample pitch: %hhd\n", sample->pitch);
  fprintf(file, "- Sample speed: %hu\n", sample->speedPercent);
  fprintf(file, "- Sample start: %hhu\n", sample->start);
  fprintf(file, "- Sample end: %hhu\n", sample->end);
  fprintf(file, "- Sample loop: %hhu\n", sample->loopMode);
  // Loop start marker: only written when it differs from the default, so
  // existing files stay byte-identical. 0 means the loop wraps to the
  // Region START.
  if (sample->loopStart != 0) {
    fprintf(file, "- Sample loop start: %hhu\n", sample->loopStart);
  }
  fprintf(file, "- Sample slice: %hhu\n", sampleNormalizeSliceEx(sample->slice));
  // AUTO sensitivity: only written when it differs from the default, so
  // existing files stay byte-identical.
  if (sample->autoSensitivity != 50) {
    fprintf(file, "- Sample auto sensitivity: %hhu\n", sample->autoSensitivity);
  }
  // Manual slice boundaries: comma-separated start frames, one per slice
  // (the last slice ends at the loop end marker). Omitted entirely when no
  // boundary was ever placed.
  int sliceBoundCount = 0;
  for (int i = 0; i < PROJECT_SAMPLE_MAX_SLICES; ++i) {
    if (sample->sliceBounds[i] != 0) sliceBoundCount = i + 1;
  }
  if (sliceBoundCount > 0) {
    fprintf(file, "- Sample slice bounds: ");
    for (int i = 0; i < sliceBoundCount; ++i) {
      fprintf(file, "%s%u", i > 0 ? "," : "", (unsigned)sample->sliceBounds[i]);
    }
    fprintf(file, "\n");
  }
  fprintf(file, "- Sample stretch: %hhu\n", sample->stretchMode > 6 ? 0 : sample->stretchMode);
  fprintf(file, "- Speed algo: %hhu\n", sample->speedAlgorithm > 1 ? 0 : sample->speedAlgorithm);
  saveVoicePostSettings(file, sample);
  return 0;
}

static int saveInstrumentAChChid(FILE* file, Instrument* instrument) {
  InstrumentAChChid* a = &instrument->chip.achchid;
  fprintf(file, "- Wave: %hhu\n", (uint8_t)a->wave);
  fprintf(file, "- Fine: %hhd\n", a->fineTune);
  fprintf(file, "- Model: %hhu\n", a->model);
  fprintf(file, "- Timbre: %hu\n", a->timbre);
  fprintf(file, "- Color: %hu\n", a->color);
  fprintf(file, "- Saturation: %hhu\n", a->saturation);
  fprintf(file, "- SID shape: %hhu\n", a->sidShape);
  fprintf(file, "- SID pulse: %hu\n", a->sidPulseWidth);
  fprintf(file, "- Bluetribe model: %hhu\n", a->bluetribeModel);
  fprintf(file, "- Bluetribe wave: %hhu\n", a->bluetribeWave);
  fprintf(file, "- Bluetribe edit1: %hu\n", a->bluetribeEdit1);
  fprintf(file, "- Bluetribe edit2: %hu\n", a->bluetribeEdit2);
  fprintf(file, "- Cutoff: %hu\n", a->cutoff);
  fprintf(file, "- Resonance: %hhu\n", a->resonance);
  fprintf(file, "- Env mod: %hhu\n", a->envMod);
  fprintf(file, "- Decay: %hu\n", a->decay);
  fprintf(file, "- Accent: %hhu\n", a->accent);
  return 0;
}

static int saveInstrumentMidi(FILE* file, Instrument* instrument) {
  InstrumentMidi* m = &instrument->chip.midi;
  fprintf(file, "- Channel: %hhu\n", m->channel);
  fprintf(file, "- Program: %hhu\n", m->program);
  fprintf(file, "- Bank high: %hhu\n", m->bankHigh);
  fprintf(file, "- Bank low: %hhu\n", m->bankLow);
  fprintf(file, "- CC1 number: %hhu\n", m->ccNumber[0]);
  fprintf(file, "- CC2 number: %hhu\n", m->ccNumber[1]);
  fprintf(file, "- CC3 number: %hhu\n", m->ccNumber[2]);
  fprintf(file, "- CC4 number: %hhu\n", m->ccNumber[3]);
  fprintf(file, "- Note length: %hu\n", m->noteLength);
  return 0;
}

static int saveInstrumentSCWF(FILE* file, Instrument* instrument) {
  InstrumentSCWF* scwf = &instrument->chip.scwf;
  fprintf(file, "- Oscillator A path: %s\n", scwf->oscillator[0].path);
  fprintf(file, "- Oscillator B path: %s\n", scwf->oscillator[1].path);
  fprintf(file, "- Detune: %hhu\n", scwf->detune);
  fprintf(file, "- Mix: %hhu\n", scwf->mix);
  saveVoicePostSettings(file, scwf);
  return 0;
}

static int saveInstrumentBYOWTBL(FILE* file, Instrument* instrument) {
  InstrumentBYOWTBL* table = &instrument->chip.byowtbl;
  fprintf(file, "- Oscillator A path: %s\n", table->oscillator[0].path);
  fprintf(file, "- Oscillator B path: %s\n", table->oscillator[1].path);
  fprintf(file, "- Position A: %hhu\n", table->frameIndex[0]);
  fprintf(file, "- Position B: %hhu\n", table->frameIndex[1]);
  fprintf(file, "- Frame size A: %hu\n", table->frameSize[0]);
  fprintf(file, "- Frame size B: %hu\n", table->frameSize[1]);
  fprintf(file, "- Table frames A: %hu\n", table->tableFrames[0]);
  fprintf(file, "- Table frames B: %hu\n", table->tableFrames[1]);
  fprintf(file, "- Detune: %hhu\n", table->detune);
  fprintf(file, "- Mix: %hhu\n", table->mix);
  saveVoicePostSettings(file, table);
  return 0;
}

static int saveInstrumentPlaits(FILE* file, Instrument* instrument) {
  InstrumentPlaits* p = &instrument->chip.plaits;
  fprintf(file, "- Engine: %hhu\n", p->engine);
  fprintf(file, "- Harmonics: %hu\n", p->harmonics);
  fprintf(file, "- Timbre: %hu\n", p->timbre);
  fprintf(file, "- Morph: %hu\n", p->morph);
  fprintf(file, "- Aux mix: %hhu\n", p->auxMix);
  fprintf(file, "- Envelope mode: %hhu\n", p->envelopeMode);
  saveVoicePostSettings(file, p);
  return 0;
}

static int saveInstrumentDrumSynth(FILE* file, Instrument* instrument) {
  InstrumentDrumSynth* d = &instrument->chip.drumSynth;
  fprintf(file, "- Engine: %hhu\n", (uint8_t)d->engine);
  fprintf(file, "- Drum decay: %hhu\n", d->decay); fprintf(file, "- Tone: %hhu\n", d->tone);
  fprintf(file, "- Sweep: %hhu\n", d->sweep); fprintf(file, "- Noise: %hhu\n", d->noise);
  fprintf(file, "- FM: %hhu\n", d->fm); fprintf(file, "- Drive: %hhu\n", d->drive);
  if (instrument->type == InstrumentType::DigiSophie) {
    saveVoicePostSettings(file, d);
    return 0;
  }
  fprintf(file, "- Filter enabled: %hhu\n", d->filterEnabled);
  fprintf(file, "- Filter character: %hhu\n", d->filterCharacter);
  fprintf(file, "- Filter mode: %hhu\n", d->filterMode);
  fprintf(file, "- Filter slope: %hhu\n", d->filterSlope24dB);
  fprintf(file, "- Filter cutoff: %hu\n", d->filterCutoffHz);
  fprintf(file, "- Filter resonance: %hhu\n", d->filterResonance);
  fprintf(file, "- Filter color: %hhu\n", d->filterColor);
  return 0;
}

static int saveInstrumentMonk(FILE* file, Instrument* instrument) {
  InstrumentMonk* m = &instrument->chip.monk;
  fprintf(file, "- Vowel: %hhu\n", m->vowel); fprintf(file, "- Voice: %hhu\n", m->character);
  fprintf(file, "- Breath: %hhu\n", m->breath); fprintf(file, "- Glide: %hhu\n", m->glide);
  fprintf(file, "- Vibrato: %hhu\n", m->vibrato); fprintf(file, "- Vib rate: %hhu\n", m->rate);
  fprintf(file, "- Unison: %hhu\n", m->unison);
  fprintf(file, "- Detune: %hhu\n", m->detune);
  fprintf(file, "- Voice spread: %hhu\n", m->voiceSpread);
  fprintf(file, "- Delay mix: %hhu\n", m->delayMix);
  fprintf(file, "- Delay rate: %hhu\n", m->delayRate);
  fprintf(file, "- Level: %hhu\n", m->level);
  fprintf(file, "- Monk factory: %hhu\n", m->factory);
  fprintf(file, "- Attack: %hhu\n", m->attack);
  fprintf(file, "- Decay: %hhu\n", m->decay);
  fprintf(file, "- Sustain: %hhu\n", m->sustain);
  fprintf(file, "- Release: %hhu\n", m->release);
  return 0;
}

static int saveInstrumentMME(FILE* file, Instrument* instrument) {
  InstrumentMME* m = &instrument->chip.mme;
  fprintf(file, "- Model: %hhu\n", (uint8_t)m->model);
  fprintf(file, "- Waves: %hhu\n", m->waves); fprintf(file, "- Interval: %hhu\n", m->interval);
  fprintf(file, "- Amount: %hhu\n", m->amount); fprintf(file, "- Flow: %hhu\n", m->flow);
  fprintf(file, "- Feedback: %hhu\n", m->feedback); fprintf(file, "- Shaper: %hhu\n", m->shaper);
  saveVoicePostSettings(file, m); return 0;
}

static int saveInstrumentSintered(FILE* file, Instrument* instrument) {
  InstrumentSintered* s = &instrument->chip.sintered;
  fprintf(file, "- Model: %hhu\n", (uint8_t)s->model);
  fprintf(file, "- Sintered decay: %hhu\n", s->decay); fprintf(file, "- Mod: %hhu\n", s->mod);
  fprintf(file, "- A: %hhu\n", s->a); fprintf(file, "- B: %hhu\n", s->b);
  fprintf(file, "- Motion: %hhu\n", s->motion); fprintf(file, "- C: %hhu\n", s->c);
  fprintf(file, "- Gate: %hhu\n", s->gate);
  saveVoicePostSettings(file, s); return 0;
}

static int saveInstrumentBass808(FILE* file, Instrument* instrument) {
  InstrumentBass808* b = &instrument->chip.bass808;
  fprintf(file, "- Waveform: %hhu\n", b->waveform);
  fprintf(file, "- Sub waveform: %hhu\n", b->subWaveform);
  fprintf(file, "- Sub level: %hhu\n", b->subLevel);
  fprintf(file, "- Drive: %hhu\n", b->drive);
  fprintf(file, "- Glide: %hhu\n", b->glide);
  fprintf(file, "- Envelope mode: %hhu\n", b->envelopeMode);
  saveVoicePostSettings(file, b); return 0;
}

// Save modulation data
static int saveModulation(FILE* file, Instrument* instrument) {
  fprintf(file, "- Modulation:\n");
  for (int i = 0; i < 4; i++) {
    fprintf(file, "- Mod%d: %hhu,%hhu,%hhd,%hhu,%hhu,%hhu,%hhu,%hhu\n",
      i + 1,
      instrument->modulation[i].type,
      instrument->modulation[i].destination,
      instrument->modulation[i].amount,
      instrument->modulation[i].p1,
      instrument->modulation[i].p2,
      instrument->modulation[i].p3,
      instrument->modulation[i].p4,
      instrument->modulation[i].p5);
  }
  return 0;
}

// Main save function
int instrumentSaveData(FILE* file, int idx, Instrument* instrument) {
  fprintf(file, "\n### Instrument %X\n\n", idx);
  fprintf(file, "- Name: %s\n", instrument->name);
  fprintf(file, "- Type: %hhd\n", static_cast<uint8_t>(instrument->type));
  fprintf(file, "- Table speed: %hhu\n", instrument->tableSpeed);
  fprintf(file, "- Volume: %hhu\n", instrument->volume);
  fprintf(file, "- Pan: %hhu\n", instrument->pan);
  if (instrument->amp) fprintf(file, "- Amp: %u\n", instrument->amp);
  if (instrument->eq < PROJECT_EQ_BANKS) fprintf(file, "- EQ: %u\n", instrument->eq);
  fprintf(file, "- Transpose: %hhu\n", instrument->transposeEnabled);

  // Save modulation data
  saveModulation(file, instrument);

  // Save chip-specific data
  fprintf(file, "- Chip data:\n");
  switch (instrument->type) {
    case InstrumentType::AY1:
      saveInstrumentAY1(file, instrument);
      break;
    case InstrumentType::AY2:
      saveInstrumentAY2(file, instrument);
      break;
    case InstrumentType::AYSample:
      saveInstrumentAYSample(file, instrument);
      break;
    case InstrumentType::Braids:
      saveInstrumentBraids(file, instrument);
      break;
    case InstrumentType::EMX:
      saveInstrumentEMX(file, instrument);
      break;
    case InstrumentType::AChChid:
      saveInstrumentAChChid(file, instrument);
      break;
    case InstrumentType::SoundFont:
      fprintf(file,"- Sound bank: %s\n- Sound preset: %s\n",instrument->chip.soundfont.bank,instrument->chip.soundfont.preset);
      {
        const auto& c = instrument->chip.soundfont.controls;
        fprintf(file,"- Sound controls: %d %d %d %d %d %d %d %d %d\n",
                c.tuneCents,c.cutoffHz,c.resonanceTenths,c.delayMs,c.attackMs,
                c.holdMs,c.decayMs,c.sustainPercent,c.releaseMs);
        fprintf(file,"- Sound bend step: %d\n",c.bendStepCents);
      }
      break;
    case InstrumentType::Sample:
      saveInstrumentSample(file, instrument);
      break;
    case InstrumentType::SCWF:
      saveInstrumentSCWF(file, instrument);
      break;
    case InstrumentType::BYOWTBL:
      saveInstrumentBYOWTBL(file, instrument);
      break;
    case InstrumentType::Plaits:
    case InstrumentType::PlaitsAlt:
      saveInstrumentPlaits(file, instrument);
      break;
    case InstrumentType::DigiSophie:
    case InstrumentType::DrumSynth:
      saveInstrumentDrumSynth(file, instrument);
      break;
    case InstrumentType::Monk:
      saveInstrumentMonk(file, instrument);
      break;
    case InstrumentType::AudioIn:
      fprintf(file, "- Input source: %u\n", (unsigned)instrument->audioInputSource);
      saveVoicePostSettings(file, &instrument->chip.audioIn);
      break;
    case InstrumentType::Layer:
      for (const auto& entry : instrument->chip.layer.entries)
        fprintf(file, "- Layer: %u,%u,%u\n", entry.instrument, entry.transpose, entry.volume);
      break;
    case InstrumentType::MME:
      saveInstrumentMME(file, instrument);
      break;
    case InstrumentType::Sintered:
      saveInstrumentSintered(file, instrument);
      break;
    case InstrumentType::Bass808:
      saveInstrumentBass808(file, instrument);
      break;
    case InstrumentType::Clap:
      if (saveInstrumentClap(file, instrument)) return 1;
      break;
    case InstrumentType::SID:
      saveSIDData(file,instrument);break;
    case InstrumentType::SegaPSG:
    case InstrumentType::GBPulse:
    case InstrumentType::GBNoise:
      saveSimpleChip(file,instrument);break;
    case InstrumentType::GenesisFM:
    case InstrumentType::ArcadeFM:
      saveFourOpData(file,instrument);break;
    case InstrumentType::DX7:
      saveDX7Data(file,instrument);break;
    case InstrumentType::OPL2:
    case InstrumentType::OPL3:
      saveOPLData(file,instrument); break;
    case InstrumentType::OPLL:
    case InstrumentType::VRC7: {
      const auto& v = instrument->chip.opll;
      fprintf(file, "- OPLL schema: %u\n- Program: %u\n- Fine tune: %d\n", v.schema, v.program, v.fineTune);
      fprintf(file, "- Tone bytes: %u,%u,%u,%u,%u,%u,%u,%u\n", v.patch[0], v.patch[1], v.patch[2], v.patch[3], v.patch[4], v.patch[5], v.patch[6], v.patch[7]);
      fprintf(file, "- OPLL bank: %u\n- OPLL name: %s\n", v.bankId, v.presetName);
      saveFMAmpSetting(file, v.amp);saveFMToneSetting(file, v.tone);
      break;
    }
    case InstrumentType::Midi:
      saveInstrumentMidi(file, instrument);
      break;
    default:
      break;
  }

  return 0;
}
