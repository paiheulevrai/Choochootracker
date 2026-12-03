#include "clap_host.h"
#include "external/clap/include/clap/clap.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif
#endif

namespace chipnomad {
namespace clap_host {
namespace {
namespace fs = std::filesystem;

struct Library {
#ifdef _WIN32
    HMODULE handle = nullptr;
#else
    void *handle = nullptr;
#endif
    const clap_plugin_entry_t *entry = nullptr;
    const clap_plugin_factory_t *factory = nullptr;
    bool initialized = false;

    ~Library() {
        if (initialized) entry->deinit();
#ifdef _WIN32
        if (handle) FreeLibrary(handle);
#else
        if (handle) dlclose(handle);
#endif
    }
};

fs::path executable_path(const fs::path &path) {
#ifdef __APPLE__
    const std::string native = path.string();
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8 *>(native.data()), native.size(), true);
    if (!url) return {};
    CFBundleRef bundle = CFBundleCreate(nullptr, url);
    CFRelease(url);
    if (!bundle) return {};
    CFURLRef executable = CFBundleCopyExecutableURL(bundle);
    CFRelease(bundle);
    if (!executable) return {};
    UInt8 buffer[4096];
    bool ok = CFURLGetFileSystemRepresentation(executable, true, buffer, sizeof(buffer));
    CFRelease(executable);
    return ok ? fs::path(reinterpret_cast<const char *>(buffer)) : fs::path();
#else
    return path;
#endif
}

std::shared_ptr<Library> load_library(const fs::path &source) {
    std::error_code ec;
    fs::path path = fs::canonical(source, ec);
    if (ec) return {};
    // Sharing also avoids repeated entry initialization while an instance is alive.
    static std::map<fs::path, std::weak_ptr<Library>> libraries;
    auto &cached = libraries[path];
    if (auto existing = cached.lock()) return existing;
    auto lib = std::make_shared<Library>();
    fs::path executable = executable_path(path);
    if (executable.empty()) return {};
#ifdef _WIN32
    lib->handle = LoadLibraryW(executable.c_str());
    if (lib->handle)
        lib->entry = reinterpret_cast<const clap_plugin_entry_t *>(
            GetProcAddress(lib->handle, "clap_entry"));
#else
    lib->handle = dlopen(executable.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (lib->handle)
        lib->entry = static_cast<const clap_plugin_entry_t *>(dlsym(lib->handle, "clap_entry"));
#endif
    if (!lib->entry || !clap_version_is_compatible(lib->entry->clap_version) ||
        !lib->entry->init || !lib->entry->deinit || !lib->entry->get_factory)
        return {};
    const std::string path_utf8 = path.u8string();
    if (!lib->entry->init(path_utf8.c_str())) return {};
    lib->initialized = true;
    lib->factory = static_cast<const clap_plugin_factory_t *>(
        lib->entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!lib->factory || !lib->factory->get_plugin_count ||
        !lib->factory->get_plugin_descriptor || !lib->factory->create_plugin)
        return {};
    cached = lib;
    return lib;
}

void add_env_paths(std::vector<fs::path> &paths, const char *name, char separator) {
#ifdef _WIN32
    std::wstring wide_name;
    for (const char *p = name; *p; ++p) wide_name += wchar_t(*p);
    const wchar_t *value = _wgetenv(wide_name.c_str());
    if (!value) return;
    std::wstring text(value);
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(wchar_t(separator), pos);
        auto part = text.substr(pos, end == std::wstring::npos ? end : end - pos);
        if (!part.empty()) paths.emplace_back(part);
        if (end == std::wstring::npos) break;
        pos = end + 1;
    }
#else
    const char *value = std::getenv(name);
    if (!value) return;
    std::string text(value);
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(separator, pos);
        auto part = text.substr(pos, end == std::string::npos ? end : end - pos);
        if (!part.empty()) paths.emplace_back(part);
        if (end == std::string::npos) break;
        pos = end + 1;
    }
#endif
}

fs::path env_path(const char *name) {
#ifdef _WIN32
    std::wstring wide_name;
    for (const char *p = name; *p; ++p) wide_name += wchar_t(*p);
    const wchar_t *value = _wgetenv(wide_name.c_str());
#else
    const char *value = std::getenv(name);
#endif
    return value && *value ? fs::path(value) : fs::path();
}

std::vector<fs::path> search_paths() {
    std::vector<fs::path> paths;
#ifdef _WIN32
    add_env_paths(paths, "CLAP_PATH", ';');
    auto common = env_path("COMMONPROGRAMFILES");
    auto local = env_path("LOCALAPPDATA");
    if (!common.empty()) paths.push_back(common / "CLAP");
    if (!local.empty()) paths.push_back(local / "Programs" / "Common" / "CLAP");
#else
    add_env_paths(paths, "CLAP_PATH", ':');
    auto home = env_path("HOME");
#ifdef __APPLE__
    paths.emplace_back("/Library/Audio/Plug-Ins/CLAP");
    if (!home.empty()) paths.push_back(home / "Library/Audio/Plug-Ins/CLAP");
#else
    paths.emplace_back("/usr/lib/clap");
    if (!home.empty()) paths.push_back(home / ".clap");
#endif
#endif
    return paths;
}

bool is_clap(const fs::path &path) {
    return path.extension() == ".clap";
}

void add_descriptors(const fs::path &path, std::vector<Descriptor> &result) {
    auto lib = load_library(path);
    if (!lib) return;
    uint32_t count = lib->factory->get_plugin_count(lib->factory);
    for (uint32_t i = 0; i < count; ++i) {
        auto *d = lib->factory->get_plugin_descriptor(lib->factory, i);
        if (!d || !clap_version_is_compatible(d->clap_version) ||
            !d->id || !*d->id || !d->name || !*d->name) continue;
        Descriptor item;
        item.path = path.u8string();
        item.id = d->id;
        item.name = d->name;
        if (d->features) {
            for (auto f = d->features; *f; ++f) {
                item.features.emplace_back(*f);
                item.instrument |= std::strcmp(*f, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0;
                item.audio_effect |= std::strcmp(*f, CLAP_PLUGIN_FEATURE_AUDIO_EFFECT) == 0;
            }
        }
        result.push_back(std::move(item));
    }
}

struct StoredEvent {
    clap_event_note_t note{};
    clap_event_midi_t midi{};
    clap_event_param_value_t param{};
    const clap_event_header_t *header = nullptr;
};

uint32_t CLAP_ABI event_count(const clap_input_events_t *list) {
    return static_cast<uint32_t>(static_cast<const std::vector<StoredEvent> *>(list->ctx)->size());
}
const clap_event_header_t *CLAP_ABI event_get(const clap_input_events_t *list, uint32_t index) {
    const auto &events = *static_cast<const std::vector<StoredEvent> *>(list->ctx);
    return index < events.size() ? events[index].header : nullptr;
}
bool CLAP_ABI reject_output(const clap_output_events_t *, const clap_event_header_t *) {
    return false;
}

struct Reader {
    const std::vector<uint8_t> &bytes;
    size_t offset = 0;
};
int64_t CLAP_ABI read_state(const clap_istream_t *stream, void *buffer, uint64_t size) {
    auto &r = *static_cast<Reader *>(stream->ctx);
    size_t n = static_cast<size_t>(std::min<uint64_t>(
        size, std::min<uint64_t>(r.bytes.size() - r.offset, INT64_MAX)));
    if (n) std::memcpy(buffer, r.bytes.data() + r.offset, n);
    r.offset += n;
    return static_cast<int64_t>(n);
}
struct Writer {
    std::vector<uint8_t> bytes;
    bool failed = false;
};
int64_t CLAP_ABI write_state(const clap_ostream_t *stream, const void *buffer, uint64_t size) {
    auto &writer = *static_cast<Writer *>(stream->ctx);
    auto &bytes = writer.bytes;
    if (writer.failed || size > static_cast<uint64_t>(INT64_MAX) ||
        size > bytes.max_size() - bytes.size()) {
        writer.failed = true;
        return -1;
    }
    if (!size) return 0;
    try {
        const auto *p = static_cast<const uint8_t *>(buffer);
        bytes.insert(bytes.end(), p, p + static_cast<size_t>(size));
        return static_cast<int64_t>(size);
    } catch (...) {
        writer.failed = true;
        return -1;
    }
}
} // namespace

std::vector<Descriptor> scan() {
    std::vector<Descriptor> result;
    std::set<fs::path> visited;
    for (const auto &root : search_paths()) {
        std::error_code ec;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        while (it != end) {
            const auto path = it->path();
            if (is_clap(path)) {
                if (it->is_directory(ec)) it.disable_recursion_pending();
                ec.clear();
                auto canonical = fs::canonical(path, ec);
                if (!ec && visited.insert(canonical).second) add_descriptors(canonical, result);
            }
            ec.clear();
            it.increment(ec);
            if (ec) break;
        }
    }
    return result;
}

struct Plugin::Impl {
    std::shared_ptr<Library> library;
    const clap_plugin_t *plugin = nullptr;
    clap_host_t host{};
    std::atomic<bool> callback{false}, restart{false}, process_request{false};
    bool active = false, processing = false, input = false;
    int note_port = -1;
    uint32_t note_dialect = 0, max_frames = 0, max_events = 0;
    std::vector<StoredEvent> events;

    Impl() {
        host.clap_version = CLAP_VERSION;
        host.host_data = this;
        host.name = "ChooChooTracker";
        host.vendor = "ChooChooTracker";
        host.url = "";
        host.version = "1";
        host.get_extension = [](const clap_host_t *, const char *) -> const void * { return nullptr; };
        host.request_restart = [](const clap_host_t *h) {
            static_cast<Impl *>(h->host_data)->restart.store(true);
        };
        host.request_process = [](const clap_host_t *h) {
            static_cast<Impl *>(h->host_data)->process_request.store(true);
        };
        host.request_callback = [](const clap_host_t *h) {
            static_cast<Impl *>(h->host_data)->callback.store(true);
        };
    }
    ~Impl() {
        if (plugin) {
            if (processing) plugin->stop_processing(plugin);
            if (active) plugin->deactivate(plugin);
            plugin->destroy(plugin);
        }
    }
};

Plugin::Plugin(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Plugin::~Plugin() = default;

std::unique_ptr<Plugin> Plugin::open(const std::string &path, const std::string &id,
                                     std::string *error) {
    if (error) error->clear();
    auto fail = [&](const char *message) -> std::unique_ptr<Plugin> {
        if (error) *error = message;
        return {};
    };
    auto impl = std::make_unique<Impl>();
    impl->library = load_library(fs::u8path(path));
    if (!impl->library) return fail("Unable to load CLAP library or factory");
    impl->plugin = impl->library->factory->create_plugin(
        impl->library->factory, &impl->host, id.c_str());
    if (!impl->plugin) return fail("Unable to create CLAP plugin");
    const auto *p = impl->plugin;
    if (!p->destroy) {
        impl->plugin = nullptr;
        return fail("Invalid CLAP plugin");
    }
    if (!p->init || !p->activate || !p->deactivate || !p->start_processing ||
        !p->stop_processing || !p->process || !p->get_extension || !p->on_main_thread)
        return fail("Invalid CLAP plugin");
    if (!p->init(p)) return fail("CLAP plugin initialization failed");
    return std::unique_ptr<Plugin>(new Plugin(std::move(impl)));
}

std::vector<Parameter> Plugin::parameters() const {
    std::vector<Parameter> result;
    auto *p = impl_->plugin;
    auto *ext = static_cast<const clap_plugin_params_t *>(p->get_extension(p, CLAP_EXT_PARAMS));
    if (!ext || !ext->count || !ext->get_info || !ext->get_value) return result;
    for (uint32_t i = 0, n = ext->count(p); i < n; ++i) {
        clap_param_info_t info{};
        double value = 0;
        if (!ext->get_info(p, i, &info)) continue;
        bool value_available = ext->get_value(p, info.id, &value);
        info.name[sizeof(info.name) - 1] = 0;
        info.module[sizeof(info.module) - 1] = 0;
        result.push_back({info.id, info.flags, info.name, info.module,
                          info.min_value, info.max_value, info.default_value, value,
                          value_available});
    }
    return result;
}

bool Plugin::save_state(std::vector<uint8_t> &bytes) const {
    auto *p = impl_->plugin;
    auto *ext = static_cast<const clap_plugin_state_t *>(p->get_extension(p, CLAP_EXT_STATE));
    if (!ext || !ext->save) return false;
    Writer writer;
    clap_ostream_t stream{&writer, write_state};
    if (!ext->save(p, &stream) || writer.failed) return false;
    bytes.swap(writer.bytes);
    return true;
}

bool Plugin::load_state(const std::vector<uint8_t> &bytes) {
    if (impl_->active) return false;
    auto *p = impl_->plugin;
    auto *ext = static_cast<const clap_plugin_state_t *>(p->get_extension(p, CLAP_EXT_STATE));
    if (!ext || !ext->load) return false;
    Reader reader{bytes};
    clap_istream_t stream{&reader, read_state};
    return ext->load(p, &stream);
}

bool Plugin::activate(double sample_rate, uint32_t max_frames, uint32_t max_events) {
    auto &i = *impl_;
    if (i.active || !std::isfinite(sample_rate) || sample_rate <= 0 ||
        !max_frames || max_frames > INT32_MAX) return false;
    auto *p = i.plugin;
    auto *ports = static_cast<const clap_plugin_audio_ports_t *>(
        p->get_extension(p, CLAP_EXT_AUDIO_PORTS));
    if (!ports || !ports->count || !ports->get) return false;
    uint32_t inputs = ports->count(p, true), outputs = ports->count(p, false);
    if (inputs > 1 || outputs != 1) return false;
    clap_audio_port_info_t info{};
    if (!ports->get(p, 0, false, &info) || info.channel_count != 2) return false;
    if (inputs && (!ports->get(p, 0, true, &info) || info.channel_count != 2)) return false;
    i.note_port = -1;
    i.note_dialect = 0;
    auto *notes = static_cast<const clap_plugin_note_ports_t *>(
        p->get_extension(p, CLAP_EXT_NOTE_PORTS));
    if (notes && notes->count && notes->get) {
        uint32_t n = std::min<uint32_t>(notes->count(p, true), INT16_MAX + 1u);
        for (uint32_t index = 0; index < n; ++index) {
            clap_note_port_info_t note{};
            if (!notes->get(p, index, true, &note)) continue;
            if (note.supported_dialects & (CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI)) {
                i.note_port = static_cast<int>(index);
                i.note_dialect = (note.supported_dialects & CLAP_NOTE_DIALECT_CLAP)
                    ? CLAP_NOTE_DIALECT_CLAP : CLAP_NOTE_DIALECT_MIDI;
                break;
            }
        }
    }
    try {
        i.events.reserve(max_events);
    } catch (...) {
        return false;
    }
    if (!p->activate(p, sample_rate, 1, max_frames)) return false;
    i.input = inputs != 0;
    i.max_frames = max_frames;
    i.max_events = max_events;
    i.active = true;
    return true;
}

void Plugin::deactivate() {
    auto &i = *impl_;
    if (i.active && !i.processing) {
        i.plugin->deactivate(i.plugin);
        i.active = false;
    }
}
bool Plugin::start() {
    auto &i = *impl_;
    if (!i.active || i.processing || !i.plugin->start_processing(i.plugin)) return false;
    i.processing = true;
    return true;
}
void Plugin::stop() {
    auto &i = *impl_;
    if (i.processing) {
        i.plugin->stop_processing(i.plugin);
        i.processing = false;
    }
}

bool Plugin::process(const float *left_in, const float *right_in,
                     float *left_out, float *right_out, uint32_t frames,
                     const Event *events, uint32_t count) {
    auto &i = *impl_;
    if (!i.processing || !frames || frames > i.max_frames || !left_out || !right_out ||
        (i.input && (!left_in || !right_in)) || (count && !events) || count > i.max_events)
        return false;
    for (uint32_t n = 0; n < count; ++n) {
        const auto &e = events[n];
        if (e.time >= frames || (n && e.time < events[n - 1].time)) return false;
        if (e.type == Event::Type::parameter) {
            if (e.parameter_id == CLAP_INVALID_ID || !std::isfinite(e.value)) return false;
        } else if (e.type == Event::Type::note_on || e.type == Event::Type::note_off) {
            if (i.note_port < 0 || e.channel > 15 || e.key > 127 || e.velocity > 127) return false;
        } else return false;
    }
    i.events.clear();
    for (uint32_t n = 0; n < count; ++n) {
        const auto &e = events[n];
        i.events.emplace_back();
        auto &out = i.events.back();
        const bool note_on = e.type == Event::Type::note_on && e.velocity != 0;
        if (e.type == Event::Type::parameter) {
            auto &v = out.param;
            v.header = {sizeof(v), e.time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
            v.param_id = e.parameter_id;
            v.note_id = v.port_index = v.channel = v.key = -1;
            v.value = e.value;
            out.header = &v.header;
        } else if (i.note_dialect == CLAP_NOTE_DIALECT_CLAP) {
            auto &v = out.note;
            v.header = {sizeof(v), e.time, CLAP_CORE_EVENT_SPACE_ID,
                        static_cast<uint16_t>(note_on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0};
            v.note_id = -1;
            v.port_index = static_cast<int16_t>(i.note_port);
            v.channel = e.channel;
            v.key = e.key;
            v.velocity = e.velocity / 127.0;
            out.header = &v.header;
        } else {
            auto &v = out.midi;
            v.header = {sizeof(v), e.time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
            v.port_index = static_cast<uint16_t>(i.note_port);
            v.data[0] = static_cast<uint8_t>((note_on ? 0x90 : 0x80) | e.channel);
            v.data[1] = e.key;
            v.data[2] = e.velocity;
            out.header = &v.header;
        }
    }
    float *in_channels[] = {const_cast<float *>(left_in), const_cast<float *>(right_in)};
    float *out_channels[] = {left_out, right_out};
    clap_audio_buffer_t input{};
    input.data32 = in_channels;
    input.channel_count = 2;
    clap_audio_buffer_t output{};
    output.data32 = out_channels;
    output.channel_count = 2;
    clap_input_events_t in_events{&i.events, event_count, event_get};
    clap_output_events_t out_events{nullptr, reject_output};
    clap_process_t process{};
    process.steady_time = -1;
    process.frames_count = frames;
    process.audio_inputs = i.input ? &input : nullptr;
    process.audio_inputs_count = i.input ? 1 : 0;
    process.audio_outputs = &output;
    process.audio_outputs_count = 1;
    process.in_events = &in_events;
    process.out_events = &out_events;
    return i.plugin->process(i.plugin, &process) != CLAP_PROCESS_ERROR;
}

uint32_t Plugin::service_main_thread() {
    auto &i = *impl_;
    if (i.callback.exchange(false)) i.plugin->on_main_thread(i.plugin);
    uint32_t requests = 0;
    if (i.restart.exchange(false)) requests |= restart_requested;
    if (i.process_request.exchange(false)) requests |= process_requested;
    return requests;
}

} // namespace clap_host
} // namespace chipnomad
