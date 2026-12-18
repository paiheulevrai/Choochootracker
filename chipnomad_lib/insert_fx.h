#ifndef CHOOCHOO_INSERT_FX_H
#define CHOOCHOO_INSERT_FX_H
#include <stddef.h>
#include <stdint.h>
#include "insert_meter.h"
extern "C++" {
#include "project_instruments.h"
#include "beads_pool.h"
#include "spatial_insert_pool.h"
enum InsertModule : uint8_t {
  insertOff,
  insertCompressor,
  insertDistortion,
  insertDoubler,
  insertTape,
  insertOTT,
  insertChorus,
  insertFlanger,
  insertPhaser,
  insertRotary,
  insertSaturation,
  insertBitcrusher,
  insertDestruction,
  insertParametricEQ,
  insertTranceGate,
  insertBeads,
  insertFormant,
  insertStereoWidth,
  insertCloudsReverb,
  insertBeadsReverb,
  insertPingPongDelay,
  insertTapeEcho,
  insertDiffusingEchoverb,
  insertFinisher,
  insertTransient,
  insertAmp,
  insertClap,
  insertModuleCount
};
enum class InsertMapping : uint8_t { linear, exponential, bipolar, discrete };
struct InsertParameter {
  const char* label;
  const char* name;
  const char* units;
  float minimum, maximum;
  uint8_t initial;
  InsertMapping mapping;
};
struct InsertDescriptor {
  const char* name;
  uint8_t count;
  InsertParameter parameters[8];
};
struct InsertConfig {
  uint8_t module, bypass, values[8];
  // UI edit tokens cross the project snapshot but are never serialized.
  uint32_t edits[8], selection;
  ClapPluginConfig clap;
};
struct InsertAutomation {
  uint8_t values[2][8], valid[2];
};
const InsertDescriptor& insertDescriptor(int module);
int insertParameterMaximum(int module, int parameter);
bool insertParameterActive(int module, int parameter, int mode);
bool insertParameterModulatable(int module, int parameter, int mode);
int insertDuckSourceParameter(int module);
bool insertSpatialModule(int module);
uint8_t insertClamp(int module, int parameter, int value);
float insertMap(int module, int parameter, int value);
void insertSelect(InsertConfig*, int module);
void insertEdit(InsertConfig*, int parameter, int value);
void insertDescribe(char*, size_t, int module, int parameter, int value);
constexpr uint8_t tranceGateUserFirst = 64;
constexpr uint8_t tranceGateUserCount = 8;
constexpr uint8_t tranceGatePatternLengthLimit(uint8_t pattern) {
  return pattern >= tranceGateUserFirst && pattern < tranceGateUserFirst + tranceGateUserCount ? 32 : 16;
}
uint32_t tranceGatePatternMask(uint8_t pattern, const uint8_t (*wavetables)[32], uint8_t length = 32);
bool tranceGatePatternOpen(uint8_t pattern, uint8_t length, uint32_t step,
                           const uint8_t (*wavetables)[32] = nullptr);
float tranceGateTicksPerStep(uint8_t rate);
using InsertClapProcessor = bool (*)(void*, int, float*, float*, int, const uint8_t[8]);
class InsertChain {
 public:
  explicit InsertChain(float sampleRate);
  ~InsertChain();
  InsertChain(const InsertChain&) = delete;
  InsertChain& operator=(const InsertChain&) = delete;
  bool ready() const;
  // Audio-thread attachment of a producer-prepared lease, before sync().
  void attachBeads(int slot, const BeadsPool::Handle&);
  void attachSpatial(int slot, const SpatialInsertPool::Handle&);
  void reset(bool preserveSpatialTails = false);
  // The tracker clock is 24 ticks per quarter note.
  void setTempo(float tickRate);
  void trigger();
  uint16_t sync(const InsertConfig config[2], InsertAutomation*, bool rendered = true);
  bool active() const;
  bool tailActive() const;
  void process(float* interleaved, int frames, const uint8_t effective[2][8],
               const float* sidechain[2] = nullptr, const uint8_t (*wavetables)[32] = nullptr,
               InsertClapProcessor clapProcessor = nullptr, void* clapContext = nullptr,
               InsertMeter* meters = nullptr);

 private:
  struct Impl;
  Impl* impl_;
};
}
#endif
