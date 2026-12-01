#include "corelib_audio.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <cstring>
#ifdef PS4_BUILD
#include "../ps4/ps4_audio.h"
#endif
#ifdef MIYOOPORTS_BUILD
#include <cmath>
#include <cstdlib>
#endif
#ifdef PORTMASTER_BUILD
#include <cerrno>
#include <cstdlib>
#include <string>
#endif
#ifdef WEB_BUILD
#include <emscripten.h>
static AudioCallback* webAudioCallback = nullptr;
static int webSampleRate, webBufferSize;
#endif

// Strong override of the weak default in link_client.cpp (T39): the
// measured device output latency used by Link's beat-0 launch scheduler.
// Same C++ linkage as the declaration in link_backend_internal.h.
uint64_t outputLatencyMicros(void);
static uint64_t measuredOutputLatencyMicros = 0;
uint64_t outputLatencyMicros(void) { return measuredOutputLatencyMicros; }
static SDL_AudioDeviceID selectedOutputDevice = 0;
static char selectedOutputName[128] = {};

int audioOutputDeviceCount(void) { return SDL_GetNumAudioDevices(SDL_FALSE); }
int audioOutputDeviceName(int index, char* buffer, int bufferSize) {
  if (!buffer || bufferSize <= 0) return 1;
  const char* name = SDL_GetAudioDeviceName(index, SDL_FALSE);
  if (!name) { buffer[0] = 0; return 1; }
  SDL_strlcpy(buffer, name, (size_t)bufferSize);
  return 0;
}
void audioOutputSelect(const char* name) {
  SDL_strlcpy(selectedOutputName, name ? name : "", sizeof(selectedOutputName));
}
#ifdef ANDROID_BUILD
#include <jni.h>
#endif
#ifdef CCT_AUDIO_DIAG
#include "../android/audio_diagnostics.h"
#include <atomic>
#include <math.h>
#ifdef ANDROID_BUILD
#include <android/log.h>
#endif
namespace {
static SDL_Thread* diagnosticThread;
static SDL_atomic_t diagnosticStop;
static std::atomic<uint32_t> callbackCount{0}, maxRenderUs{0}, maxGapUs{0};
static std::atomic<uint32_t> lastFrames{0}, overBudget{0};
static Uint64 previousCallback, diagnosticFrequency;
static int diagnosticRate;
static bool diagnosticTone;
static double tonePhase;

static void recordMaximum(std::atomic<uint32_t>& m, uint32_t v) {
  uint32_t old = m.load(std::memory_order_relaxed);
  while (old < v && !m.compare_exchange_weak(old, v, std::memory_order_relaxed)) {}
}

static int reportAudioDiagnostics(void*) {
  unsigned ticks = 0;
  while (!SDL_AtomicGet(&diagnosticStop)) {
    SDL_Delay(100);
    if (++ticks % 10) continue;
#ifdef ANDROID_BUILD
    __android_log_print(ANDROID_LOG_INFO, "CCTAudio",
      "callbacks=%u frames=%u render_max_us=%u gap_max_us=%u over_budget=%u invalid_buffers=%u render_failures=%u",
      callbackCount.load(std::memory_order_relaxed), lastFrames.load(std::memory_order_relaxed),
      maxRenderUs.exchange(0, std::memory_order_relaxed), maxGapUs.exchange(0, std::memory_order_relaxed),
      overBudget.load(std::memory_order_relaxed),
      audioDiagnostics::invalidBuffers.load(std::memory_order_relaxed),
      audioDiagnostics::renderFailures.load(std::memory_order_relaxed));
#else
    printf("DIAG callbacks=%u frames=%u render_max_us=%u gap_max_us=%u over_budget=%u\n",
      callbackCount.load(std::memory_order_relaxed), lastFrames.load(std::memory_order_relaxed),
      maxRenderUs.exchange(0, std::memory_order_relaxed),
      maxGapUs.exchange(0, std::memory_order_relaxed),
      overBudget.load(std::memory_order_relaxed));
    fflush(stdout);
#endif
  }
  return 0;
}
}
#endif

static void sdlAudioCallback(void* userdata, uint8_t* buffer, int bufferBytes) {
  AudioCallback* callback = (AudioCallback *)userdata;
#ifdef CCT_AUDIO_DIAG
  if (audioDiagnostics::enabled) {
    const Uint64 started = SDL_GetPerformanceCounter();
    if (previousCallback)
      recordMaximum(maxGapUs, (started - previousCallback) * 1000000 / diagnosticFrequency);
    previousCallback = started;
    const int frames = bufferBytes / sizeof(int16_t) / 2;
    if (diagnosticTone) {
      int16_t* samples = (int16_t*)buffer;
      const double step = 6.283185307179586 * 440.0 / diagnosticRate;
      for (int i = 0; i < frames; ++i) {
        samples[2 * i] = samples[2 * i + 1] = (int16_t)(sin(tonePhase) * 2048.0);
        tonePhase += step;
        if (tonePhase >= 6.283185307179586) tonePhase -= 6.283185307179586;
      }
    } else {
      callback((int16_t*)buffer, frames);
    }
    const Uint64 elapsed = SDL_GetPerformanceCounter() - started;
    recordMaximum(maxRenderUs, elapsed * 1000000 / diagnosticFrequency);
    if (elapsed * diagnosticRate > (Uint64)frames * diagnosticFrequency)
      overBudget.fetch_add(1, std::memory_order_relaxed);
    lastFrames.store(frames, std::memory_order_relaxed);
    callbackCount.fetch_add(1, std::memory_order_relaxed);
    return;
  }
#endif
  callback((int16_t *)buffer, bufferBytes / sizeof(int16_t) / 2); // Divide by 2 to get number of stereo samples
}

int audioSetup(AudioCallback* audioCallback, int sampleRate, int bufferSize) {
#ifdef CCT_AUDIO_DIAG
  const char* diagnostic = SDL_getenv("CCT_AUDIO_DIAG");
  audioDiagnostics::enabled = diagnostic && SDL_strcmp(diagnostic, "1") == 0;
  if (audioDiagnostics::enabled) {
    const char* tone = SDL_getenv("CCT_AUDIO_TONE");
    diagnosticTone = tone && SDL_strcmp(tone, "1") == 0;
    diagnosticRate = sampleRate;
    diagnosticFrequency = SDL_GetPerformanceFrequency();
    previousCallback = 0; tonePhase = 0;
    callbackCount = maxRenderUs = maxGapUs = lastFrames = overBudget = 0;
    SDL_AtomicSet(&diagnosticStop, 0);
  }
#endif
  SDL_AudioSpec spec;
  SDL_memset(&spec, 0, sizeof(spec));
  spec.freq = sampleRate;
  spec.format = AUDIO_S16;
  spec.channels = 2;
  spec.samples = bufferSize;
  spec.callback = sdlAudioCallback;
  spec.userdata = (void *)audioCallback;
#ifdef PS4_BUILD
  ps4AudioConfigure(&spec, audioCallback, sampleRate, bufferSize);
#endif

  int opened;
  if (selectedOutputName[0]) {
    selectedOutputDevice = SDL_OpenAudioDevice(selectedOutputName, SDL_FALSE, &spec, NULL, 0);
    opened = selectedOutputDevice ? 0 : -1;
  } else {
    selectedOutputDevice = 0;
    opened = SDL_OpenAudio(&spec, NULL);
  }
#ifdef PORTMASTER_BUILD
  const char* fallback = SDL_getenv("CCT_AUDIODEV_FALLBACK");
  if (opened < 0 && !selectedOutputName[0] && fallback && *fallback) {
    fprintf(stderr, "Default audio unavailable (%s); retrying %s\n", SDL_GetError(), fallback);
    if (SDL_setenv("AUDIODEV", fallback, 1) == 0)
      opened = SDL_OpenAudio(&spec, NULL);
  }
#endif
  if (opened < 0) {
    fprintf(stderr, "Failed to open audio (%s): %s\n",
            selectedOutputName[0] ? selectedOutputName : "Default", SDL_GetError());
    return 1;
  }
#ifdef MIYOOPORTS_BUILD
  // The mmiyoo driver can reset hardware gain when it opens after Onion's
  // audio server stops. Restore the level captured by launch.sh.
  const char* savedVolume = SDL_getenv("CCT_MIYOO_VOLUME_DB");
  if (savedVolume && *savedVolume) {
    char* end = nullptr;
    const float db = strtof(savedVolume, &end);
    if (end != savedVolume && *end == '\0' && std::isfinite(db) && db >= -96.0f && db <= 12.0f) {
      for (int channel = 0; channel < 2; ++channel) {
        FILE* control = fopen("/proc/mi_modules/mi_ao/mi_ao0", "w");
        if (!control) break;
        fprintf(control, "set_ao_volume %d %.2fdB\n", channel, db);
        fclose(control);
      }
      SDL_setenv("CCT_MIYOO_VOLUME_DB", "", 1);
    }
  }
#endif
#ifdef WEB_BUILD
  webAudioCallback = audioCallback;
  webSampleRate = sampleRate;
  webBufferSize = bufferSize;
#endif
  // Measured output latency for Ableton Link scheduling (T39): the time
  // audio spends in SDL's buffer before reaching the DAC. PortMaster
  // buffer 512 @ 48 kHz = ~10667 us; desktop 256 @ 48 kHz = ~5333 us.
  // AUDIOENGINE-1 caveat (documented ship exclusion on PortMaster): the
  // true DAC latency of ArkOS/ALSA is unmeasured, so this is a lower
  // bound on the real output latency there.
  measuredOutputLatencyMicros = (uint64_t)((uint64_t)spec.samples * 1000000ULL / (uint64_t)spec.freq);
#ifdef CCT_AUDIO_DIAG
  if (audioDiagnostics::enabled) {
#ifdef ANDROID_BUILD
    __android_log_print(ANDROID_LOG_INFO, "CCTAudio",
      "backend=%s rate=%d requested_frames=%d callback_bytes=%u format=%u channels=%u tone=%d",
      SDL_GetCurrentAudioDriver(), sampleRate, bufferSize, spec.size, spec.format, spec.channels, diagnosticTone);
#endif
    diagnosticThread = SDL_CreateThread(reportAudioDiagnostics, "CCTAudioDiag", NULL);
    if (!diagnosticThread) {
#ifdef ANDROID_BUILD
      __android_log_print(ANDROID_LOG_ERROR, "CCTAudio", "Statistics thread: %s", SDL_GetError());
 #else
      fprintf(stderr, "Failed to start audio diagnostics thread: %s\n", SDL_GetError());
 #endif
      audioDiagnostics::enabled = false;
    }
  }
#endif
  return 0;
}

void audioPause(int isPaused) {
#ifdef CCT_AUDIO_DIAG
  // Reset only while SDL holds the callback paused, so intentional pauses do
  // not appear as scheduling gaps and the callback owns its timing state.
  if (!isPaused && audioDiagnostics::enabled &&
      (selectedOutputDevice ? SDL_GetAudioDeviceStatus(selectedOutputDevice) : SDL_GetAudioStatus()) == SDL_AUDIO_PAUSED)
    previousCallback = 0;
#endif
  if (selectedOutputDevice) SDL_PauseAudioDevice(selectedOutputDevice, isPaused);
  else SDL_PauseAudio(isPaused);
}

void audioLock(void) { if (selectedOutputDevice) SDL_LockAudioDevice(selectedOutputDevice); else SDL_LockAudio(); }
void audioUnlock(void) { if (selectedOutputDevice) SDL_UnlockAudioDevice(selectedOutputDevice); else SDL_UnlockAudio(); }

void audioCleanup(void) {
#ifdef CCT_AUDIO_DIAG
  if (diagnosticThread) {
    SDL_AtomicSet(&diagnosticStop, 1);
    SDL_WaitThread(diagnosticThread, NULL);
    diagnosticThread = NULL;
  }
  audioDiagnostics::enabled = false;
#endif
  if (selectedOutputDevice) { SDL_CloseAudioDevice(selectedOutputDevice); selectedOutputDevice = 0; }
  else SDL_CloseAudio();
}

#ifdef WEB_BUILD
extern "C" EMSCRIPTEN_KEEPALIVE int webRestartAudio() {
  if (!webAudioCallback) return 1;
  // Reopen only SDL's browser output. The tracker, synth state, project and
  // loaded samples remain alive, including when Safari's old context is stuck.
  audioPause(1);
  audioCleanup();
  const int result = audioSetup(webAudioCallback, webSampleRate, webBufferSize);
  if (!result) audioPause(0);
  return result;
}
#endif

// ---------------------------------------------------------------------------
// Audio input (capture)
// ---------------------------------------------------------------------------

static SDL_AudioDeviceID captureDevice = 0;

#ifdef ANDROID_BUILD
// SDL's Android backend enumerates capture devices by their numeric id: the
// "name" SDL reports IS the id as a decimal string, and opening parses it
// back with SDL_atoi. The numeric string must therefore stay the device's
// identity for opening, but it is useless for display. The tracker asks the
// Java side for a human-readable name for the menu instead.
static JavaVM* audioJavaVm = nullptr;
static jobject audioJavaActivity = nullptr;
static jmethodID audioInputDeviceNameMethod = nullptr;

// The helper methods live on org.libsdl.app.SDLAudioManager as statics, NOT on
// the activity class. GetMethodID on the activity class returns null and ART
// aborts with "JNI DETECTED ERROR IN APPLICATION: mid == null" on the call.
static jclass audioManagerClass = nullptr;

struct AttachedJavaEnv {
  JNIEnv* env = nullptr;
  bool attached = false;
  bool get(void) {
    if (!audioJavaVm) return false;
    if (audioJavaVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) return true;
    if (audioJavaVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
    attached = true;
    return true;
  }
  ~AttachedJavaEnv(void) { if (attached) audioJavaVm->DetachCurrentThread(); }
};

static bool ensureAudioJava(void) {
  if (audioInputDeviceNameMethod) return true;
  JNIEnv* env = reinterpret_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
  jobject current = reinterpret_cast<jobject>(SDL_AndroidGetActivity());
  if (!env || !current) return false;
  env->GetJavaVM(&audioJavaVm);
  audioJavaActivity = env->NewGlobalRef(current);
  env->DeleteLocalRef(current);
  jclass cls = env->FindClass("org/libsdl/app/SDLAudioManager");
  if (!cls) {
    env->ExceptionClear();
    return false;
  }
  audioManagerClass = reinterpret_cast<jclass>(env->NewGlobalRef(cls));
  env->DeleteLocalRef(cls);
  if (!audioManagerClass) return false;
  audioInputDeviceNameMethod = env->GetStaticMethodID(audioManagerClass,
    "audioInputDeviceName", "(I)Ljava/lang/String;");
  if (!audioInputDeviceNameMethod) {
    env->ExceptionClear();
    return false;
  }
  return true;
}

static int androidInputName(int deviceId, char* buffer, int bufferSize) {
  AttachedJavaEnv attached;
  if (!ensureAudioJava() || !attached.get()) return 1;
  jstring name = (jstring)attached.env->CallStaticObjectMethod(audioManagerClass,
    audioInputDeviceNameMethod, (jint)deviceId);
  if (attached.env->ExceptionCheck()) {
    attached.env->ExceptionClear();
    return 1;
  }
  if (!name) return 1;
  const char* utf = attached.env->GetStringUTFChars(name, nullptr);
  if (!utf) { attached.env->DeleteLocalRef(name); return 1; }
  strncpy(buffer, utf, bufferSize - 1);
  buffer[bufferSize - 1] = 0;
  attached.env->ReleaseStringUTFChars(name, utf);
  attached.env->DeleteLocalRef(name);
  return 0;
}

// True when the SDL device "name" is just the numeric id (Android backend).
static int isNumericDeviceName(const char* name) {
  if (!name || !*name) return 0;
  for (const char* p = name; *p; ++p) {
    if (*p < '0' || *p > '9') return 0;
  }
  return 1;
}
#endif

int audioInputDeviceCount(void) {
  return SDL_GetNumAudioDevices(SDL_TRUE);
}

int audioInputDeviceName(int index, char* buffer, int bufferSize) {
  const char* name = SDL_GetAudioDeviceName(index, SDL_TRUE);
  if (!name) return 1;
#ifdef ANDROID_BUILD
  // Keep the numeric id as the device identity (audioInputSetup opens by
  // index through SDL_GetAudioDeviceName, which the aaudio backend parses
  // back to an id), but hand the menu a readable name for display.
  if (isNumericDeviceName(name)) {
    if (androidInputName(SDL_atoi(name), buffer, bufferSize) == 0) return 0;
  }
#endif
  strncpy(buffer, name, bufferSize - 1);
  buffer[bufferSize - 1] = 0;
  return 0;
}

static void sdlCaptureCallback(void* userdata, uint8_t* buffer, int bufferBytes) {
  AudioCaptureCallback* cb = (AudioCaptureCallback*)userdata;
  cb((const int16_t*)buffer, bufferBytes / sizeof(int16_t) / 2, 2);
}

int audioInputSetup(AudioCaptureCallback* callback, int sampleRate,
                    int bufferSize, int channels, int deviceIndex) {
  SDL_AudioSpec spec;
  SDL_memset(&spec, 0, sizeof(spec));
  spec.freq = sampleRate;
  spec.format = AUDIO_S16;
  spec.channels = channels;
  spec.samples = bufferSize;
  spec.callback = sdlCaptureCallback;
  spec.userdata = (void*)callback;

  const char* deviceName = deviceIndex >= 0 ? SDL_GetAudioDeviceName(deviceIndex, SDL_TRUE) : NULL;
  captureDevice = SDL_OpenAudioDevice(deviceName, SDL_TRUE, &spec, NULL, 0);
  if (captureDevice == 0) {
    fprintf(stderr, "Failed to open audio input '%s': %s\n",
      deviceName ? deviceName : "default", SDL_GetError());
#ifdef PORTMASTER_BUILD
    // SDL's ALSA backend opens AUDIODEV when no device name is supplied.
    if (deviceName && SDL_GetCurrentAudioDriver() &&
        SDL_strcmp(SDL_GetCurrentAudioDriver(), "alsa") == 0 &&
        SDL_strcmp(deviceName, "audiocodec, ") == 0) {
      const char* previous = getenv("AUDIODEV");
      const bool hadAudioDev = previous != nullptr;
      const std::string savedAudioDev = hadAudioDev ? previous : "";
      const char* devices[] = {"hw:CARD=audiocodec,DEV=0", "plughw:CARD=audiocodec,DEV=0"};
      for (const char* device : devices) {
        if (setenv("AUDIODEV", device, 1) != 0) {
          fprintf(stderr, "Failed to set AUDIODEV for %s: %s\n", device, strerror(errno));
          break;
        }
        captureDevice = SDL_OpenAudioDevice(NULL, SDL_TRUE, &spec, NULL, 0);
        if (captureDevice == 0)
          fprintf(stderr, "Failed to open built-in microphone via %s: %s\n", device, SDL_GetError());
        const int restored = hadAudioDev ? setenv("AUDIODEV", savedAudioDev.c_str(), 1)
                                         : unsetenv("AUDIODEV");
        if (restored != 0) {
          fprintf(stderr, "Failed to restore AUDIODEV: %s\n", strerror(errno));
          if (captureDevice) SDL_CloseAudioDevice(captureDevice);
          captureDevice = 0;
          break;
        }
        if (captureDevice) {
          fprintf(stderr, "Opened built-in microphone via %s\n", device);
          break;
        }
      }
    }
#endif
  }
  if (captureDevice == 0) return 1;
  SDL_PauseAudioDevice(captureDevice, 0);
  return 0;
}

int audioInputRefreshDevices(void) {
  // SDL caches the device list until the audio subsystem re-initializes.
  // Re-init it so hot-plugged USB interfaces show up. The caller closes both
  // capture and output streams before calling this.
  if (captureDevice) return 1;
  SDL_QuitSubSystem(SDL_INIT_AUDIO);
  if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) return 1;
  return 0;
}

void audioInputPause(int isPaused) {
  if (captureDevice) SDL_PauseAudioDevice(captureDevice, isPaused ? 1 : 0);
}

void audioInputCleanup(void) {
  if (captureDevice) {
    SDL_CloseAudioDevice(captureDevice);
    captureDevice = 0;
  }
}
