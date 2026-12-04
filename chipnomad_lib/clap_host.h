#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace chipnomad {
namespace clap_host {

// C++17; link with -ldl on Linux or -framework CoreFoundation on macOS.
// Paths and strings are UTF-8. Scanning loads native code in-process.
struct Descriptor {
    std::string path, id, name;
    std::vector<std::string> features;
    bool instrument = false;
    bool audio_effect = false;
};

// Recursively scan standard locations and CLAP_PATH; invalid plugins are skipped.
// Call scan/open/destruction on the main thread, never concurrently with each other.
std::vector<Descriptor> scan();
const char *installation_hint();

struct Parameter {
    uint32_t id, flags;
    std::string name, module;
    double min_value, max_value, default_value, value;
    bool value_available;
};

struct Preset {
    std::string name, group, location, load_key;
    uint32_t location_kind = 0;
};

// Cycle editable parameters in plugin order, skipping IDs already assigned.
int adjacent_parameter_index(const std::vector<Parameter>& parameters, uint32_t current,
                             int direction, const std::vector<uint32_t>& excluded);

struct Event {
    enum class Type { note_on, note_off, parameter };
    Type type;
    uint32_t time = 0; // sample offset within the block
    uint8_t channel = 0, key = 0, velocity = 0; // MIDI 1 ranges; note-on 0 is note-off
    uint32_t parameter_id = 0;
    double value = 0; // parameter's plain value
};

// The main input/output buses are mono or stereo; up to eight buses per
// direction are supported. Auxiliary inputs receive silence and auxiliary
// outputs are discarded. Notes use the first compatible input note port.
// All methods except start/stop/process are main-thread only. start/stop/process
// are audio-thread only and must not run concurrently with each other or with
// destruction, activation, deactivation, or state loading. Call stop before
// deactivate/destruction; deactivate before loading state or a preset. No host extensions except preset-load,
// plugin GUI, plugin output events, or transport are supported.
class Plugin {
public:
    static std::unique_ptr<Plugin> open(const std::string &path, const std::string &id,
                                        std::string *error = nullptr);
    ~Plugin();
    Plugin(const Plugin &) = delete;
    Plugin &operator=(const Plugin &) = delete;

    std::vector<Parameter> parameters() const;
    bool save_state(std::vector<uint8_t> &bytes) const;
    bool load_state(const std::vector<uint8_t> &bytes);
    // Discover only on explicit browser opening, never in the audio callback.
    // Unsupported extensions and discovery/load failures are reported in error.
    std::vector<Preset> presets(std::string &error) const;
    bool load_preset(const Preset &preset, std::string &error);

    // max_events is preallocated; min_frames is 1. No processing allocation
    // occurs in the host. A failed activation leaves the plugin deactivated.
    bool activate(double sample_rate, uint32_t max_frames, uint32_t max_events = 1024);
    void deactivate();
    bool start();
    void stop();

    // Separate planar, non-overlapping input/output buffers, each of frames floats.
    // Inputs may be null only for an instrument with no input port. Events must be
    // sorted by time, fit within the block/capacity, and use valid MIDI ranges.
    // Returns false on invalid input or CLAP_PROCESS_ERROR; discard output then.
    bool process(const float *left_in, const float *right_in,
                 float *left_out, float *right_out, uint32_t frames,
                 const Event *events = nullptr, uint32_t event_count = 0);

    enum Request : uint32_t { restart_requested = 1, process_requested = 2 };
    // Call regularly on the main thread to deliver callbacks and consume requests.
    // Restart requires stop/deactivate/reactivate; process requests require waking
    // or activating the instance. Active instances should be processed continuously.
    uint32_t service_main_thread();

private:
    struct Impl;
    explicit Plugin(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace clap_host
} // namespace chipnomad
