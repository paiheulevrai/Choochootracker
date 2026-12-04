#include "external/clap/include/clap/clap.h"
#include "external/clap/include/clap/ext/preset-load.h"
#include "external/clap/include/clap/factory/preset-discovery.h"
#include <cstring>
#include <filesystem>
#include <string>

namespace {
const char* features[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
const clap_plugin_descriptor_t descriptor{
  CLAP_VERSION, "org.choochootracker.preset-test", "CLAP preset test",
  "ChooChooTracker", "", "", "", "1", "", features
};
std::string presetDirectory;
struct Instance {
  clap_plugin_t plugin{};
  const clap_host_t* host;
  double values[2] = {0.0, 0.0};
  bool readable = true;
  bool fixed = false;
};
Instance& instance(const clap_plugin_t* plugin) {
  return *static_cast<Instance*>(plugin->plugin_data);
}
const clap_plugin_params_t params{
  [](const clap_plugin_t*) -> uint32_t { return 2; },
  [](const clap_plugin_t* plugin, uint32_t index, clap_param_info_t* info) {
    if (index >= 2) return false;
    *info = {};
    info->id = index ? 20 : 10;
    info->flags = CLAP_PARAM_IS_MODULATABLE;
    info->max_value = instance(plugin).fixed ? 0 : index ? 10 : 1;
    std::strcpy(info->name, index ? "Attack" : "Cutoff");
    std::strcpy(info->module, index ? "Envelope" : "Filter");
    return true;
  },
  [](const clap_plugin_t* plugin, clap_id id, double* value) {
    if (!instance(plugin).readable || (id != 10 && id != 20)) return false;
    *value = instance(plugin).values[id == 20];
    return true;
  }, nullptr, nullptr, nullptr
};
const clap_plugin_state_t state{
  [](const clap_plugin_t* plugin, const clap_ostream_t* stream) {
    const auto& values = instance(plugin).values;
    return stream->write(stream, values, sizeof(values)) == sizeof(values);
  },
  [](const clap_plugin_t* plugin, const clap_istream_t* stream) {
    auto& values = instance(plugin).values;
    return stream->read(stream, values, sizeof(values)) == sizeof(values);
  }
};
const clap_plugin_preset_load_t loader{
  [](const clap_plugin_t* plugin, uint32_t kind, const char* location, const char* key) {
    auto& data = instance(plugin);
    if (key && !std::strcmp(key, "unreadable")) {
      data.readable = false;
      return true;
    }
    if (key && !std::strcmp(key, "constant")) {
      data.fixed = true;
      return true;
    }
    if (kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN && !location &&
        key && !std::strcmp(key, "internal")) {
      data.values[0] = 0.75;
      data.values[1] = 2.5;
      return true;
    }
    if (kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE && location &&
        key && !std::strcmp(key, "bank-key")) {
      data.values[0] = 0.25;
      data.values[1] = 7.5;
      return true;
    }
    const auto* host = static_cast<const clap_host_preset_load_t*>(
      data.host->get_extension(data.host, CLAP_EXT_PRESET_LOAD));
    if (host) host->on_error(data.host, kind, location, key, 0, "Fixture preset rejected");
    return false;
  }
};
const clap_plugin_audio_ports_t ports{
  [](const clap_plugin_t*, bool input) -> uint32_t { return input ? 0 : 1; },
  [](const clap_plugin_t*, uint32_t index, bool input, clap_audio_port_info_t* info) {
    if (input || index) return false;
    *info = {};
    info->id = 0;
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    return true;
  }
};
const clap_plugin_factory_t plugins{
  [](const clap_plugin_factory_t*) -> uint32_t { return 1; },
  [](const clap_plugin_factory_t*, uint32_t index) { return index ? nullptr : &descriptor; },
  [](const clap_plugin_factory_t*, const clap_host_t* host, const char* id) -> const clap_plugin_t* {
    if (std::strcmp(id, descriptor.id)) return nullptr;
    auto* data = new Instance;
    data->host = host;
    auto& plugin = data->plugin;
    plugin.desc = &descriptor;
    plugin.plugin_data = data;
    plugin.init = [](const clap_plugin_t*) { return true; };
    plugin.destroy = [](const clap_plugin_t* p) { delete &instance(p); };
    plugin.activate = [](const clap_plugin_t*, double, uint32_t, uint32_t) { return true; };
    plugin.deactivate = [](const clap_plugin_t*) {};
    plugin.start_processing = [](const clap_plugin_t*) { return true; };
    plugin.stop_processing = [](const clap_plugin_t*) {};
    plugin.process = [](const clap_plugin_t*, const clap_process_t*) -> clap_process_status {
      return CLAP_PROCESS_CONTINUE;
    };
    plugin.on_main_thread = [](const clap_plugin_t*) {};
    plugin.get_extension = [](const clap_plugin_t*, const char* id) -> const void* {
      if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &params;
      if (!std::strcmp(id, CLAP_EXT_STATE)) return &state;
      if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &ports;
      if (!std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT)) return &loader;
      return nullptr;
    };
    return &plugin;
  }
};
const clap_preset_discovery_provider_descriptor_t providerDescriptor{
  CLAP_VERSION, "org.choochootracker.preset-provider-test", "Preset test provider", "ChooChooTracker"
};
struct Provider {
  clap_preset_discovery_provider_t provider{};
  const clap_preset_discovery_indexer_t* indexer;
};
const clap_preset_discovery_factory_t discovery{
  [](const clap_preset_discovery_factory_t*) -> uint32_t { return 1; },
  [](const clap_preset_discovery_factory_t*, uint32_t i) { return i ? nullptr : &providerDescriptor; },
  [](const clap_preset_discovery_factory_t*, const clap_preset_discovery_indexer_t* indexer,
     const char* id) -> const clap_preset_discovery_provider_t* {
    if (std::strcmp(id, providerDescriptor.id)) return nullptr;
    auto* data = new Provider;
    data->indexer = indexer;
    auto& provider = data->provider;
    provider.desc = &providerDescriptor;
    provider.provider_data = data;
    provider.init = [](const clap_preset_discovery_provider_t* p) {
      const auto* host = static_cast<Provider*>(p->provider_data)->indexer;
      const clap_preset_discovery_filetype_t filetype{"Test bank", "", "cctp"};
      const clap_preset_discovery_location_t internal{
        CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Factory", CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr
      };
      const clap_preset_discovery_location_t files{
        CLAP_PRESET_DISCOVERY_IS_USER_CONTENT, "User", CLAP_PRESET_DISCOVERY_LOCATION_FILE, presetDirectory.c_str()
      };
      return host->declare_filetype(host, &filetype) &&
        host->declare_location(host, &internal) && host->declare_location(host, &files);
    };
    provider.destroy = [](const clap_preset_discovery_provider_t* p) {
      delete static_cast<Provider*>(p->provider_data);
    };
    provider.get_metadata = [](const clap_preset_discovery_provider_t*, uint32_t kind,
        const char* location, const clap_preset_discovery_metadata_receiver_t* receiver) {
      const clap_universal_plugin_id_t matching{"clap", descriptor.id};
      const clap_universal_plugin_id_t other{"clap", "org.other.plugin"};
      if (kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN) {
        if (location) return false;
        if (!receiver->begin_preset(receiver, "Other plugin", "wrong")) return false;
        receiver->add_plugin_id(receiver, &other);
        if (!receiver->begin_preset(receiver, "Internal pad", "internal")) return false;
        receiver->add_plugin_id(receiver, &matching);
        return true;
      }
      if (!location || std::filesystem::u8path(location).extension() != ".CcTp") return false;
      if (!receiver->begin_preset(receiver, "Bank bass", "bank-key")) return false;
      receiver->add_plugin_id(receiver, &matching);
      return true;
    };
    provider.get_extension = [](const clap_preset_discovery_provider_t*, const char*) -> const void* {
      return nullptr;
    };
    return &provider;
  }
};
}

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry{
  CLAP_VERSION,
  [](const char* path) {
    presetDirectory = (std::filesystem::u8path(path).parent_path() / "clap-presets").u8string();
    return true;
  },
  []() {},
  [](const char* id) -> const void* {
    if (!std::strcmp(id, CLAP_PLUGIN_FACTORY_ID)) return &plugins;
    if (!std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT)) return &discovery;
    return nullptr;
  }
};
