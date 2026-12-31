#include "doctest.h"

#define instrumentFMRefreshStaticWaveform testFMRefreshStaticWaveform
#define instrumentFMAmpDrawStatic testFMAmpDrawStatic
#define instrumentFMToneDrawCursor testFMToneDrawCursor
#define instrumentFMToneDrawField testFMToneDrawField
#define instrumentFMToneEdit testFMToneEdit
#define instrumentFMAmpDrawCursor testFMAmpDrawCursor
#define instrumentFMAmpDrawField testFMAmpDrawField
#define instrumentFMAmpEdit testFMAmpEdit
#include "../src/screens/instrument_fm_controls.cpp"

TEST_CASE("FM preview cache ignores the external ADSR but tracks patch and tone") {
  for (auto type : {InstrumentType::OPLL, InstrumentType::VRC7,
                    InstrumentType::OPL2, InstrumentType::OPL3,
                    InstrumentType::GenesisFM, InstrumentType::ArcadeFM,
                    InstrumentType::DX7}) {
    CAPTURE(int(type));
    Instrument instrument{};
    instrument.type = type;
    waveformPreviewSourceValid = false;
    CHECK_FALSE(sameFMPreviewSource(instrument));
    waveformPreviewSource = instrument;
    waveformPreviewSourceValid = true;
    CHECK(sameFMPreviewSource(instrument));

    InstrumentFMAmp* envelope = nullptr;
    InstrumentFMTone* tone = nullptr;
    switch (type) {
      case InstrumentType::OPLL: case InstrumentType::VRC7:
        envelope = &instrument.chip.opll.amp; tone = &instrument.chip.opll.tone; break;
      case InstrumentType::OPL2: case InstrumentType::OPL3:
        envelope = &instrument.chip.opl.amp; tone = &instrument.chip.opl.tone; break;
      case InstrumentType::GenesisFM: case InstrumentType::ArcadeFM:
        envelope = &instrument.chip.fourOp.amp; tone = &instrument.chip.fourOp.tone; break;
      case InstrumentType::DX7:
        envelope = &instrument.chip.dx7.amp; tone = &instrument.chip.dx7.tone; break;
      default: break;
    }
    REQUIRE(envelope);
    REQUIRE(tone);
    envelope->enabled = 1;
    envelope->attack = 123;
    envelope->decay = 45;
    envelope->sustain = 67;
    envelope->release = 89;
    CHECK(sameFMPreviewSource(instrument));

    ++tone->brightness;
    CHECK_FALSE(sameFMPreviewSource(instrument));
    --tone->brightness;
    switch (type) {
      case InstrumentType::OPLL: case InstrumentType::VRC7: ++instrument.chip.opll.patch[0]; break;
      case InstrumentType::OPL2: case InstrumentType::OPL3: ++instrument.chip.opl.operators[0].level; break;
      case InstrumentType::GenesisFM: case InstrumentType::ArcadeFM: ++instrument.chip.fourOp.operators[0].level; break;
      case InstrumentType::DX7: ++instrument.chip.dx7.voice[0]; break;
      default: break;
    }
    CHECK_FALSE(sameFMPreviewSource(instrument));
  }
}
