#include "corelib_mainloop.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <SDL2/SDL.h>
#include "corelib_gfx.h"
#include "corelib_keymap.h"
#include "corelib_input.h"
#include "../../src/corelib/corelib_assets.h"
#include "../../src/common.h"
#include "../../src/app.h"
#ifdef SNDSTATION_BUILD
#include "sndstation_display.h"
#include "sndstation_volume.h"
#endif
#ifdef PORTMASTER_BUILD
#include "nextui_power.h"
#include <errno.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#ifdef ANDROID_BUILD
#include "../android/extra_buttons_android.h"
extern void androidPerformTouchHaptic(void);
#endif

#ifdef MIYOOPORTS_BUILD
// MMIYOO is a software framebuffer backend. The tracker state and audio run
// independently, while 30 UI frames per second keeps the tiny display
// responsive without spending most of the console CPU on redraws.
#define FPS 30
#else
#define FPS 60
#endif

static int requestedFps = FPS;
static int frameTimeUs;
#ifdef PORTMASTER_BUILD
static void releaseConsoleSource(void (*onEvent)(MainLoopEventData), InputDeviceType source) {
  MainLoopEventData event{};
  event.type = MainLoopEvent::inputSourceReleased;
  event.data.value = static_cast<int>(source);
  onEvent(event);
}
#endif

void mainLoopSetTargetFps(int fps) {
#if defined(PORTMASTER_BUILD) || defined(MIYOOPORTS_BUILD)
  requestedFps = fps < 1 ? 1 : (fps > 60 ? 60 : fps);
#else
  (void)fps;
#endif
}
int mainLoopGetTargetFps(void) { return requestedFps; }
int mainLoopGetFrameTimeUs(void) { return frameTimeUs; }
#ifdef PORTMASTER_BUILD
uint32_t mainLoopGetTicks(void) { return SDL_GetTicks(); }
#endif

#ifdef PORTMASTER_BUILD
static void nextuiSuspend(void (*onEvent)(MainLoopEventData)) {
  const char* systemPath = getenv("SYSTEM_PATH");
  char suspendPath[PATH_LENGTH];
  if (!systemPath || snprintf(suspendPath, sizeof(suspendPath), "%s/bin/suspend", systemPath) >= (int)sizeof(suspendPath) ||
      access(suspendPath, X_OK) != 0) {
    SDL_Log("CCT suspend unavailable: NextUI suspend helper not found");
    return;
  }

  onEvent({MainLoopEvent::sleep, {0}});
  sync();
  // The helper owns NextUI's sleep/resume hooks, Wi-Fi, Bluetooth and the
  // kernel suspend request. Only exec/_exit run in the child of this SDL app.
  const pid_t child = fork();
  int status = -1;
  if (child == 0) {
    execl(suspendPath, suspendPath, (char*)NULL);
    _exit(127);
  }
  if (child > 0) {
    pid_t result;
    do { result = waitpid(child, &status, 0); } while (result < 0 && errno == EINTR);
    if (result < 0) status = -1;
  }
  SDL_Log("CCT NextUI suspend returned: %d", status);

  // Restore the UI/audio even if the platform refused to enter suspend.
  onEvent({MainLoopEvent::wake, {0}});
  gfxHandleRenderReset();
  onEvent({MainLoopEvent::fullRedraw, {0}});
}
#endif

#ifdef GAMEPAD_SUPPORT
// Gamepad support
// All mapped controllers share the CCT key mapping. Consoles keep one: their
// built-in pad and keyboard bridge would otherwise duplicate inputs.
#if defined(PORTMASTER_BUILD) || defined(MIYOOPORTS_BUILD)
static const int maxGameControllers = 1;
#else
static const int maxGameControllers = 4;
#endif
static SDL_GameController* gameControllers[maxGameControllers] = {};
static int gamepadTriggerDown[2] = {};

static int hasGameController(void) {
  for (int i = 0; i < maxGameControllers; ++i)
    if (gameControllers[i]) return 1;
  return 0;
}

static int gameControllerSlot(SDL_JoystickID id) {
  for (int i = 0; i < maxGameControllers; ++i)
    if (gameControllers[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gameControllers[i])) == id) return i;
  return -1;
}

static void closeGameController(int slot) {
  SDL_GameControllerClose(gameControllers[slot]);
  gameControllers[slot] = NULL;
}

static void closeGameControllers(void) {
  for (int i = 0; i < maxGameControllers; ++i)
    if (gameControllers[i]) closeGameController(i);
}

static void openGameControllers(void) {
  for (int i = 0; i < SDL_NumJoysticks(); i++) {
    if (!SDL_IsGameController(i) || gameControllerSlot(SDL_JoystickGetDeviceInstanceID(i)) >= 0) continue;
    int slot = 0;
    while (slot < maxGameControllers && gameControllers[slot]) ++slot;
    if (slot == maxGameControllers) return;
    gameControllers[slot] = SDL_GameControllerOpen(i);
  }
}

// Fallback for pads SDL has no controller mapping for (cheap generic USB
// SNES-style pads): use the raw joystick, mapped onto controller buttons so
// the key mapping screen can still remap them.
static SDL_Joystick* fallbackJoystick = NULL;
static int fallbackAxisDir[4] = {};
static int fallbackHatDir[4] = {};
static int fallbackSentDir[4] = {};
static const int fallbackDpadCodes[4] = {
  SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
  SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
};
static const int fallbackButtonCodes[] = {
  SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B,
  SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
  SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
  SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_START,
};

#ifdef PS4_BUILD
// The PS4 SDL2 port exposes the pad as a raw joystick with the libScePad
// button order. The D-pad is reported both as buttons 13-16 and as a hat: only
// the hat is used (it feeds fallbackSendDpad) so a press is not sent twice.
static int fallbackButtonCode(int button) {
  switch (button) {
    case 0: return SDL_CONTROLLER_BUTTON_A;              // Cross
    case 1: return SDL_CONTROLLER_BUTTON_B;              // Circle
    case 2: return SDL_CONTROLLER_BUTTON_X;              // Square
    case 3: return SDL_CONTROLLER_BUTTON_Y;              // Triangle
    case 4: return SDL_CONTROLLER_BUTTON_LEFTSHOULDER;   // L1
    case 5: return SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;  // R1
    case 9: return SDL_CONTROLLER_BUTTON_START;          // Options
    case 11: return SDL_CONTROLLER_BUTTON_LEFTSTICK;     // L3
    case 12: return SDL_CONTROLLER_BUTTON_RIGHTSTICK;    // R3
    case 17: return SDL_CONTROLLER_BUTTON_BACK;          // Touch pad
    case 18: return gamepadTriggerLeft;                  // L2
    case 19: return gamepadTriggerRight;                 // R2
    default: return -1;
  }
}
#else
static int fallbackButtonCode(int button) {
  const int count = (int)(sizeof(fallbackButtonCodes) / sizeof(fallbackButtonCodes[0]));
  return button >= 0 && button < count ? fallbackButtonCodes[button] : -1;
}
#endif

#ifdef ANDROID_BUILD
// Pads in "extra buttons" mode report KEYCODE_BUTTON_1..16: each one is its
// own gamepad input, mappable in Settings > Controls > Key mapping.
static int extraButtonCode(int keyCode) {
  int index = keyCode - ANDROID_KEYCODE_BUTTON_1;
  return index >= 0 && index < gamepadExtraButtonCount ? gamepadExtraButton + index : -1;
}
#endif

static void closeFallbackJoystick(void) {
  if (!fallbackJoystick) return;
  SDL_JoystickClose(fallbackJoystick);
  fallbackJoystick = NULL;
  for (int i = 0; i < 4; ++i) {
    fallbackAxisDir[i] = fallbackHatDir[i] = 0;
#ifdef PORTMASTER_BUILD
    fallbackSentDir[i] = 0;
#endif
  }
}

static void openFallbackJoystick(void) {
  if (fallbackJoystick || hasGameController()) return;
  for (int i = 0; i < SDL_NumJoysticks(); i++) {
    if (SDL_IsGameController(i)) continue;
    SDL_Joystick* candidate = SDL_JoystickOpen(i);
    if (candidate) {
#ifdef ANDROID_BUILD
      // Android exposes motion sensors as raw joysticks. They have axes but
      // no physical controls, so accepting one here turns gravity into D-pad.
      if (!SDL_JoystickNumButtons(candidate) && !SDL_JoystickNumHats(candidate)) {
        SDL_Log("CCT ignoring sensor-only joystick '%s'", SDL_JoystickName(candidate));
        SDL_JoystickClose(candidate);
        continue;
      }
#endif
      fallbackJoystick = candidate;
      // The virtual pad stays visible: the raw mapping is a guess, and the
      // touch controls are needed to open the key mapping screen.
      SDL_Log("CCT fallback joystick '%s': %d buttons, %d hats, %d axes",
              SDL_JoystickName(fallbackJoystick), SDL_JoystickNumButtons(fallbackJoystick),
              SDL_JoystickNumHats(fallbackJoystick), SDL_JoystickNumAxes(fallbackJoystick));
      break;
    }
  }
}

static void fallbackSendDpad(void (*onEvent)(MainLoopEventData)) {
  MainLoopEventData eventData;
  for (int dir = 0; dir < 4; ++dir) {
    int down = fallbackAxisDir[dir] || fallbackHatDir[dir];
    if (down == fallbackSentDir[dir]) continue;
    fallbackSentDir[dir] = down;
    eventData.type = down ? MainLoopEvent::keyDown : MainLoopEvent::keyUp;
    eventData.data.input = (InputCode){InputDeviceType::gamepad, fallbackDpadCodes[dir]};
    onEvent(eventData);
  }
}

static void initGamepad(void) {
  openGameControllers();
  openFallbackJoystick();
}
#endif

#ifdef TOUCH_INPUT
// Virtual gamepad state
int vpadEnabled = 0;
SDL_Rect dpadRect, aButtonRect, bButtonRect, startButtonRect, selectButtonRect;
SDL_Rect dpadUpRect, dpadDownRect, dpadLeftRect, dpadRightRect;
SDL_Rect recButtonRect, delButtonRect, leftStickRect, rightStickRect;
float vpadStickAxes[4] = {};

// Button definitions
struct Button {
  SDL_Rect* rect;
  int key;
};

static Button buttons[] = {
  {&dpadUpRect, keyUp},
  {&dpadDownRect, keyDown},
  {&dpadLeftRect, keyLeft},
  {&dpadRightRect, keyRight},
  {&aButtonRect, keyEdit},
  {&bButtonRect, keyOpt},
  {&startButtonRect, keyPlay},
  {&selectButtonRect, keyShift},
  {&recButtonRect, keyMotionRecord},
  {&delButtonRect, keyMotionErase}
};

static int isPointInRect(int x, int y, SDL_Rect* rect) {
  if (rect->w <= 0 || rect->h <= 0) return 0;
  return x >= rect->x && x < rect->x + rect->w && y >= rect->y && y < rect->y + rect->h;
}

static int getTouchButton(int x, int y) {
  if (!vpadEnabled) return -1;
  if (isPointInRect(x, y, &dpadRect)) {
    const int dx = x - (dpadRect.x + dpadRect.w / 2);
    const int dy = y - (dpadRect.y + dpadRect.h / 2);
    if (abs(dx) > abs(dy)) return dx < 0 ? 2 : 3;
    return dy < 0 ? 0 : 1;
  }
  for (int i = 4; i < (int)(sizeof(buttons) / sizeof(buttons[0])); i++) {
    if ((i == 4 || i == 5) && buttons[i].rect->w > 0) {
      const int cx = buttons[i].rect->x + buttons[i].rect->w / 2;
      const int cy = buttons[i].rect->y + buttons[i].rect->h / 2;
      const int dx = x - cx, dy = y - cy, r = buttons[i].rect->w / 2;
      if (dx * dx + dy * dy <= r * r) return i;
      continue;
    }
    if (isPointInRect(x, y, buttons[i].rect)) {
      return i;
    }
  }
  return -1;
}

#ifdef ANDROID_BUILD
// SDL's renderer watcher remaps finger x/y through the current 4:3 viewport
// before queued events reach us, clamping touches in the control side bands.
// The event filter runs before renderer watchers, so preserve raw normalized
// window coordinates in dx/dy (unused by our button handling).
static int SDLCALL preserveRawTouchCoordinates(void*, SDL_Event* event) {
  if (event->type == SDL_FINGERDOWN || event->type == SDL_FINGERUP ||
      event->type == SDL_FINGERMOTION) {
    event->tfinger.dx = event->tfinger.x;
    event->tfinger.dy = event->tfinger.y;
  }
  return 1;
}
#endif
#endif

void mainLoopRun(void (*draw)(void), void (*onEvent)(MainLoopEventData eventData)) {
  uint32_t start;
  uint32_t busytime = 0;
  uint32_t interactionUntil = 0;
  SDL_Event event;
  int menu = 0;
  MainLoopEventData eventData;

#ifdef PORTMASTER_BUILD
  const char* nextui = getenv("CCT_NEXTUI");
  const bool nextuiPowerEnabled = nextui && strcmp(nextui, "1") == 0;
  NextUIPowerButton nextuiPower;
#endif

#if defined(MOBILE_LIFECYCLE) || defined(SNDSTATION_BUILD)
  int wakeRedrawFrames = 0;
#endif

  // Initialize bundled assets
#if !defined(MACOS_BUILD) && !defined(SNDSTATION_BUILD)
  assetsInit();
#endif

#ifdef TOUCH_INPUT
  struct FingerButton {
    SDL_FingerID fingerId;
    int buttonIndex;
  };

  FingerButton activeFingers[12] = {0};
  int numActiveFingers = 0;
  int buttonTouches[10] = {0};
  struct Gesture {
    SDL_FingerID fingerId;
    int active;
    int startX, startY;
    int startCol, startRow;
    int lastAdjustX;
    int navigation;
    int moved;
  } gesture = {};
#ifdef ANDROID_BUILD
  struct StickFinger { SDL_FingerID fingerId; } stickFingers[2] = {{-1}, {-1}};
#endif
#ifndef ANDROID_BUILD
  int mouseTouchButton = -1;
#endif

  auto releaseFingers = [&]() {
    for (int i = 0; i < (int)(sizeof(buttons) / sizeof(buttons[0])); ++i) {
      if (!buttonTouches[i]) continue;
      buttonTouches[i] = 0;
      gfxSetButtonPressed(i, 0);
      eventData.type = MainLoopEvent::keyUp;
      eventData.data.input = (InputCode){InputDeviceType::logical, buttons[i].key};
      onEvent(eventData);
    }
    numActiveFingers = 0;
    gesture.active = 0;
#ifdef ANDROID_BUILD
    int hadStick = stickFingers[0].fingerId != -1 || stickFingers[1].fingerId != -1;
    stickFingers[0].fingerId = stickFingers[1].fingerId = -1;
    for (int i = 0; i < 4; ++i) vpadStickAxes[i] = 0.0f;
    if (hadStick) {
      eventData.type = MainLoopEvent::keyUp;
      eventData.data.input = (InputCode){InputDeviceType::logical, keyMotionLive};
      onEvent(eventData);
    }
#endif
  };
  auto touchPosition = [&](const SDL_TouchFingerEvent& finger, int* x, int* y) {
    int width, height;
    gfxGetPhysicalSize(&width, &height);
#ifdef ANDROID_BUILD
    *x = (int)(finger.dx * width);
    *y = (int)(finger.dy * height);
#else
    *x = (int)(finger.x * width);
    *y = (int)(finger.y * height);
#endif
#ifdef SNDSTATION_BUILD
    gfxMapSNDStationInput(x, y);
#endif
  };
  auto sendTouch = [&](MainLoopEvent type, int col, int row, int direction) {
    eventData.type = type;
    eventData.data.touch = {col, row, direction};
    onEvent(eventData);
  };
#ifdef ANDROID_BUILD
  auto stickAt = [&](int x, int y) {
    SDL_Rect* pads[] = {&leftStickRect, &rightStickRect};
    for (int i = 0; i < 2; ++i) {
      SDL_Rect* pad = pads[i];
      int cx = pad->x + pad->w / 2, cy = pad->y + pad->h / 2, r = pad->w / 2;
      int dx = x - cx, dy = y - cy;
      if (pad->w > 0 && dx * dx + dy * dy <= r * r) return i;
    }
    return -1;
  };
  auto updateStick = [&](int stick, int x, int y) {
    SDL_Rect* pad = stick == 0 ? &leftStickRect : &rightStickRect;
    int cx = pad->x + pad->w / 2, cy = pad->y + pad->h / 2, r = pad->w / 2;
    float horizontal = (float)(x - cx) / r;
    float vertical = (float)(cy - y) / r;
    if (horizontal < -1.0f) horizontal = -1.0f;
    if (horizontal > 1.0f) horizontal = 1.0f;
    if (vertical < -1.0f) vertical = -1.0f;
    if (vertical > 1.0f) vertical = 1.0f;
    vpadStickAxes[stick * 2] = vertical;
    vpadStickAxes[stick * 2 + 1] = horizontal;
  };
#endif
#ifdef ANDROID_BUILD
  SDL_SetEventFilter(preserveRawTouchCoordinates, NULL);
#endif
#endif

#ifdef GAMEPAD_SUPPORT
  // Initialize gamepad support
  initGamepad();
#endif

#ifdef SNDSTATION_BUILD
  sndstationVolumeStart();
  const bool profile = getenv("CCT_SNDSTATION_PROFILE") != nullptr;
  uint32_t profileStart = SDL_GetTicks();
  uint64_t profileDraw = 0, profilePresent = 0, profileMax = 0;
  unsigned profileFrames = 0;
#endif
  while (1) {
#ifdef SNDSTATION_BUILD
    sndstationVolumePoll();
    if (sndstationVolumeExitRequested()) {
      eventData.type = MainLoopEvent::exit;
      eventData.data.value = 0;
      onEvent(eventData);
#ifdef GAMEPAD_SUPPORT
      closeGameControllers();
      closeFallbackJoystick();
#endif
      sndstationVolumeStop();
      return;
    }
#endif
#if defined(TOUCH_INPUT) && defined(GAMEPAD_SUPPORT)
    {
      // The virtual pad hides only if the user asked for it (Settings >
      // Controls) and a gamepad is connected.
      int wanted = !(appSettings.hideTouchPadWithGamepad && (hasGameController() || fallbackJoystick));
      if (wanted != vpadEnabled) {
        if (!wanted) releaseFingers();
        vpadEnabled = wanted;
      }
    }
#endif
    start = SDL_GetTicks();

    while (SDL_PollEvent(&event)) {
      interactionUntil = SDL_GetTicks() + 250;
#ifdef SNDSTATION_BUILD
      if (sndstationVolumeHandlesButtons() &&
          (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) &&
          (event.key.keysym.scancode == SDL_SCANCODE_VOLUMEUP ||
           event.key.keysym.scancode == SDL_SCANCODE_VOLUMEDOWN)) continue;
#endif
#ifdef PORTMASTER_BUILD
      if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
        releaseConsoleSource(onEvent, InputDeviceType::keyboard);
        releaseConsoleSource(onEvent, InputDeviceType::gamepad);
        menu = 0;
      }
      if (nextuiPowerEnabled && (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) &&
          event.key.keysym.scancode == SDL_SCANCODE_POWER) {
        if (nextuiPower.update(event.type == SDL_KEYDOWN, SDL_GetTicks(), event.key.repeat != 0)) {
          nextuiSuspend(onEvent);
          nextuiPower.onResume(SDL_GetTicks());
        }
        continue;
      }
#endif
      // The Menu+X quit combo mirrors a physical button chord on handhelds
      // without an easy way back to a Quit menu item (PortMaster/consoles).
      // On desktop, Menu/X happen to be bound to Ctrl/S, which makes Ctrl+S
      // silently quit the app instead of doing nothing (or saving, in key
      // jazz mode) - keep the combo off there and use the in-app Quit menu.
      if (event.type == SDL_QUIT ||
#ifndef DESKTOP_BUILD
          (event.type == SDL_KEYDOWN && (menu && event.key.keysym.sym == BTN_X))
#else
          0
#endif
      ) {
        eventData.type = MainLoopEvent::exit;
        eventData.data.value = 0;
        onEvent(eventData);
#ifdef GAMEPAD_SUPPORT
        closeGameControllers();
        closeFallbackJoystick();
#endif
#ifdef SNDSTATION_BUILD
        sndstationVolumeStop();
#endif
        return;
      }
#if defined(MOBILE_LIFECYCLE) || defined(SNDSTATION_BUILD)
      else if (event.type == SDL_APP_TERMINATING) {
#ifdef GAMEPAD_SUPPORT
        closeGameControllers();
        closeFallbackJoystick();
#endif
      }
      else if (event.type == SDL_APP_WILLENTERBACKGROUND) {
#ifdef TOUCH_INPUT
        releaseFingers();
#endif
        eventData.type = MainLoopEvent::sleep;
        eventData.data.value = 0;
        onEvent(eventData);
      }
      else if (event.type == SDL_APP_DIDENTERFOREGROUND) {
        // Android may recreate its EGL surface while we are backgrounded,
        // without emitting SDL_RENDER_*_RESET.  Rebuild our cached frame
        // before the redraw so resuming after a rotated background app cannot
        // keep presenting a texture from the old surface.
        gfxHandleRenderReset();
        eventData.type = MainLoopEvent::wake;
        eventData.data.value = 0;
        onEvent(eventData);
        wakeRedrawFrames = FPS;
#ifdef GAMEPAD_SUPPORT
        for (int i = 0; i < maxGameControllers; ++i)
          if (gameControllers[i] && !SDL_GameControllerGetAttached(gameControllers[i])) closeGameController(i);
        initGamepad();
#endif
      }
      else if (event.type == SDL_RENDER_TARGETS_RESET || event.type == SDL_RENDER_DEVICE_RESET) {
        gfxHandleRenderReset();
        eventData.type = MainLoopEvent::fullRedraw;
        eventData.data.value = 0;
        onEvent(eventData);
        wakeRedrawFrames = FPS;
      }
      else if (event.type == SDL_WINDOWEVENT) {
        if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
            event.window.event == SDL_WINDOWEVENT_RESIZED) {
          gfxHandleResize(event.window.data1, event.window.data2);
#ifdef TOUCH_INPUT
#ifndef ANDROID_BUILD
          releaseFingers();
#endif
#endif
          // Android can resize while it transiently reconfigures system bars.
          // That must not cancel a finger still holding a virtual button.
          // A resize changes the explicit tracker viewport. Redraw the
          // current screen immediately instead of waiting for an input frame.
          eventData.type = MainLoopEvent::fullRedraw;
          eventData.data.value = 0;
          onEvent(eventData);
          wakeRedrawFrames = FPS;
        }
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
#ifdef TOUCH_INPUT
          releaseFingers();
#endif
        }
        if (event.window.event == SDL_WINDOWEVENT_RESTORED ||
            event.window.event == SDL_WINDOWEVENT_EXPOSED ||
            event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
          wakeRedrawFrames = FPS;
        }
      }
#endif
      else if (event.type == SDL_AUDIODEVICEREMOVED) {
        // An audio device was unplugged or its stream died (SDL posts this
        // for opened devices from both the hotplug path and the audio
        // thread's IO-error path). Handled on the UI thread by the app.
        eventData.type = MainLoopEvent::audioDeviceRemoved;
        eventData.data.value = event.adevice.iscapture ? 1 : 0;
        onEvent(eventData);
      }
      else if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
        // SDL/OS keyboard repeat competes with the app's deterministic repeat timer.
        if (event.type == SDL_KEYDOWN && event.key.repeat) continue;
#ifdef DESKTOP_BUILD
        if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_RETURN &&
            (event.key.keysym.mod & KMOD_ALT)) {
          gfxToggleFullscreen();
          eventData.type = MainLoopEvent::fullRedraw;
          eventData.data.value = 0;
          onEvent(eventData);
          continue;
        }
#endif
        if (event.key.keysym.sym == BTN_MENU) {
          menu = event.type == SDL_KEYDOWN;
        } else {
          eventData.type = event.type == SDL_KEYDOWN ? MainLoopEvent::keyDown : MainLoopEvent::keyUp;
          eventData.data.input = (InputCode){InputDeviceType::keyboard, event.key.keysym.sym};
          onEvent(eventData);
        }
      }
#ifdef GAMEPAD_SUPPORT
      if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP) {
#ifdef PORTMASTER_BUILD
        if (gameControllerSlot(event.cbutton.which) < 0) continue;
#endif
        eventData.type = event.type == SDL_CONTROLLERBUTTONDOWN ? MainLoopEvent::keyDown : MainLoopEvent::keyUp;
        eventData.data.input = (InputCode){InputDeviceType::gamepad, event.cbutton.button};
        onEvent(eventData);
      }
      else if (event.type == SDL_CONTROLLERDEVICEADDED) {
        openGameControllers();
#ifdef PORTMASTER_BUILD
        if (fallbackJoystick && hasGameController()) {
          releaseConsoleSource(onEvent, InputDeviceType::gamepad);
          closeFallbackJoystick();
        }
#endif
      }
      else if (event.type == SDL_JOYDEVICEADDED) {
        // Controllers get SDL_CONTROLLERDEVICEADDED instead; this catches the rest.
        if (!hasGameController() && !fallbackJoystick) {
          openFallbackJoystick();
        }
      }
      else if (event.type == SDL_JOYDEVICEREMOVED) {
        if (fallbackJoystick && event.jdevice.which == SDL_JoystickInstanceID(fallbackJoystick)) {
#ifdef PORTMASTER_BUILD
          releaseConsoleSource(onEvent, InputDeviceType::gamepad);
#endif
          closeFallbackJoystick();
          fallbackSendDpad(onEvent);
        }
      }
#ifdef ANDROID_BUILD
      else if (event.type == SDL_USEREVENT && event.user.code == EXTRA_BUTTON_EVENT_CODE) {
        int code = extraButtonCode((int)(intptr_t)event.user.data1);
        if (code >= 0) {
          eventData.type = event.user.data2 ? MainLoopEvent::keyDown : MainLoopEvent::keyUp;
          eventData.data.input = (InputCode){InputDeviceType::gamepad, code};
          onEvent(eventData);
        }
      }
#else
      else if (fallbackJoystick && (event.type == SDL_JOYBUTTONDOWN || event.type == SDL_JOYBUTTONUP) &&
               event.jbutton.which == SDL_JoystickInstanceID(fallbackJoystick)) {
        SDL_Log("CCT joy button %d %s", event.jbutton.button, event.type == SDL_JOYBUTTONDOWN ? "down" : "up");
        const int code = fallbackButtonCode(event.jbutton.button);
        if (code >= 0) {
          eventData.type = event.type == SDL_JOYBUTTONDOWN ? MainLoopEvent::keyDown : MainLoopEvent::keyUp;
          eventData.data.input = (InputCode){InputDeviceType::gamepad, code};
          onEvent(eventData);
        }
      }
#endif
      else if (fallbackJoystick && event.type == SDL_JOYHATMOTION &&
               event.jhat.which == SDL_JoystickInstanceID(fallbackJoystick)) {
        SDL_Log("CCT joy hat %d value %d", event.jhat.hat, event.jhat.value);
        fallbackHatDir[0] = (event.jhat.value & SDL_HAT_UP) != 0;
        fallbackHatDir[1] = (event.jhat.value & SDL_HAT_DOWN) != 0;
        fallbackHatDir[2] = (event.jhat.value & SDL_HAT_LEFT) != 0;
        fallbackHatDir[3] = (event.jhat.value & SDL_HAT_RIGHT) != 0;
        fallbackSendDpad(onEvent);
      }
      else if (fallbackJoystick && event.type == SDL_JOYAXISMOTION &&
               event.jaxis.which == SDL_JoystickInstanceID(fallbackJoystick) && event.jaxis.axis < 2) {
        SDL_Log("CCT joy axis %d value %d", event.jaxis.axis, event.jaxis.value);
        const bool useDpad = !inputRawCallback && !appStickUsedForMapping(0);
        int neg = useDpad && event.jaxis.value < -16384;
        int pos = useDpad && event.jaxis.value > 16384;
        if (event.jaxis.axis == 0) { fallbackAxisDir[2] = neg; fallbackAxisDir[3] = pos; }
        else { fallbackAxisDir[0] = neg; fallbackAxisDir[1] = pos; }
        fallbackSendDpad(onEvent);
      }
      else if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
        int slot = gameControllerSlot(event.cdevice.which);
        if (slot >= 0) {
#ifdef PORTMASTER_BUILD
          releaseConsoleSource(onEvent, InputDeviceType::gamepad);
          gamepadTriggerDown[0] = gamepadTriggerDown[1] = 0;
#endif
          closeGameController(slot);
          // A raw pad may have remained connected while the mapped controller
          // was active, so no new device-added event will arrive for it.
          openFallbackJoystick();
        }
      }
#endif
#ifdef TOUCH_INPUT
      if (event.type == SDL_FINGERDOWN) {
        int dx, dy;
        touchPosition(event.tfinger, &dx, &dy);
#ifdef ANDROID_BUILD
        int stick = stickAt(dx, dy);
        if (stick >= 0 && stickFingers[stick].fingerId == -1) {
          int hadStick = stickFingers[0].fingerId != -1 || stickFingers[1].fingerId != -1;
          stickFingers[stick].fingerId = event.tfinger.fingerId;
          updateStick(stick, dx, dy);
          if (!hadStick) {
            eventData.type = MainLoopEvent::keyDown;
            eventData.data.input = (InputCode){InputDeviceType::logical, keyMotionLive};
            onEvent(eventData);
          }
        } else
#endif
        {
        int buttonIndex = getTouchButton(dx, dy);
        if (buttonIndex >= 0 && numActiveFingers < 12) {
          activeFingers[numActiveFingers].fingerId = event.tfinger.fingerId;
          activeFingers[numActiveFingers].buttonIndex = buttonIndex;
          numActiveFingers++;
          if (buttonTouches[buttonIndex]++ == 0) {
            gfxSetButtonPressed(buttonIndex, 1);
#ifdef ANDROID_BUILD
            if (appSettings.touchHaptics) androidPerformTouchHaptic();
#endif
            eventData.type = MainLoopEvent::keyDown;
            eventData.data.input = (InputCode){InputDeviceType::logical, buttons[buttonIndex].key};
            onEvent(eventData);
          }
        } else if (!gesture.active) {
          int col, row;
          if (gfxGetTouchGridPosition(dx, dy, &col, &row)) {
            gesture = {event.tfinger.fingerId, 1, dx, dy, col, row, dx,
              col >= 34 && row >= 15, 0};
          }
        }
        }
      }
      else if (event.type == SDL_FINGERMOTION) {
        int x, y;
        touchPosition(event.tfinger, &x, &y);
#ifdef ANDROID_BUILD
        int stick = -1;
        for (int i = 0; i < 2; ++i) if (stickFingers[i].fingerId == event.tfinger.fingerId) stick = i;
        if (stick >= 0) {
          updateStick(stick, x, y);
        } else
#endif
        if (gesture.active && gesture.fingerId == event.tfinger.fingerId) {
        if (gesture.navigation) {
          int dx = x - gesture.startX;
          int dy = y - gesture.startY;
          int width, height;
          gfxGetPhysicalSize(&width, &height);
#ifdef SNDSTATION_BUILD
          width = 640;
          height = 360;
#endif
          int threshold = (width < height ? width : height) / 24;
          if (!gesture.moved && (abs(x - gesture.startX) >= threshold || abs(y - gesture.startY) >= threshold)) {
            int direction = abs(dx) >= abs(dy) ? (dx < 0 ? keyLeft : keyRight) :
              (dy < 0 ? keyUp : keyDown);
            sendTouch(MainLoopEvent::touchNavigate, gesture.startCol, gesture.startRow, direction);
            gesture.moved = 1;
          }
        } else {
          // Once a value drag has started, capture it until finger-up.  The
          // user may cross labels or leave the original cell while adjusting.
          int width, height;
          gfxGetPhysicalSize(&width, &height);
#ifdef SNDSTATION_BUILD
          width = 640;
          height = 360;
#endif
          int stepPixels = (width < height ? width : height) / 20;
          if (stepPixels < 24) stepPixels = 24;
          int delta = x - gesture.lastAdjustX;
          if (abs(delta) >= stepPixels) {
            // Horizontal drags use the existing coarse Edit+Up/Down actions.
            int direction = delta < 0 ? keyDown : keyUp;
            int steps = abs(delta) / stepPixels;
            for (int i = 0; i < steps; ++i)
              sendTouch(MainLoopEvent::touchAdjust, gesture.startCol, gesture.startRow, direction);
            gesture.lastAdjustX += delta < 0 ? -steps * stepPixels : steps * stepPixels;
            gesture.moved = 1;
          } else {
            int width, height;
            gfxGetPhysicalSize(&width, &height);
#ifdef SNDSTATION_BUILD
            width = 640;
            height = 360;
#endif
            int threshold = (width < height ? width : height) / 24;
            if (abs(x - gesture.startX) >= threshold || abs(y - gesture.startY) >= threshold)
              gesture.moved = 1;
          }
        }
      }
      }
      else if (event.type == SDL_FINGERUP) {
        for (int i = 0; i < numActiveFingers; i++) {
          if (activeFingers[i].fingerId == event.tfinger.fingerId) {
            int buttonIndex = activeFingers[i].buttonIndex;
            if (--buttonTouches[buttonIndex] == 0) {
              gfxSetButtonPressed(buttonIndex, 0);
              eventData.type = MainLoopEvent::keyUp;
              eventData.data.input = (InputCode){InputDeviceType::logical, buttons[buttonIndex].key};
              onEvent(eventData);
            }
            for (int j = i; j < numActiveFingers - 1; j++) {
              activeFingers[j] = activeFingers[j + 1];
            }
            numActiveFingers--;
            break;
          }
        }
#ifdef ANDROID_BUILD
        for (int i = 0; i < 2; ++i) {
          if (stickFingers[i].fingerId != event.tfinger.fingerId) continue;
          stickFingers[i].fingerId = -1;
          vpadStickAxes[i * 2] = vpadStickAxes[i * 2 + 1] = 0.0f;
          if (stickFingers[0].fingerId == -1 && stickFingers[1].fingerId == -1) {
            eventData.type = MainLoopEvent::keyUp;
            eventData.data.input = (InputCode){InputDeviceType::logical, keyMotionLive};
            onEvent(eventData);
          }
          break;
        }
#endif
        if (gesture.active && gesture.fingerId == event.tfinger.fingerId) {
          if (!gesture.moved) sendTouch(MainLoopEvent::touchTap, gesture.startCol, gesture.startRow, 0);
          gesture.active = 0;
        }
      }
      // Non-Android touch backends may expose taps as mouse events. Android
      // always uses SDL finger IDs here: do not mix its synthetic mouse events
      // with fingers, or a two-finger shortcut can lose one held button.
#ifndef ANDROID_BUILD
      else if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT) {
        int x = event.button.x, y = event.button.y;
#ifdef SNDSTATION_BUILD
        int windowW = 0, windowH = 0, outputW = 0, outputH = 0;
        SDL_Window* eventWindow = SDL_GetWindowFromID(event.button.windowID);
        if (eventWindow) SDL_GetWindowSize(eventWindow, &windowW, &windowH);
        gfxGetPhysicalSize(&outputW, &outputH);
        if (windowW > 0 && windowH > 0) {
          x = x * outputW / windowW;
          y = y * outputH / windowH;
        }
        gfxMapSNDStationInput(&x, &y);
#endif
        int buttonIndex = getTouchButton(x, y);
        if (buttonIndex >= 0 && mouseTouchButton < 0) {
          mouseTouchButton = buttonIndex;
          if (buttonTouches[buttonIndex]++ == 0) {
            gfxSetButtonPressed(buttonIndex, 1);
#ifdef ANDROID_BUILD
            // SDL's Android backend can report screen touches as mouse clicks
            // instead of finger events. Keep their feedback identical.
            if (appSettings.touchHaptics) androidPerformTouchHaptic();
#endif
            eventData.type = MainLoopEvent::keyDown;
            eventData.data.input = (InputCode){InputDeviceType::logical, buttons[buttonIndex].key};
            onEvent(eventData);
          }
        }
      }
      else if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_LEFT && mouseTouchButton >= 0) {
        int buttonIndex = mouseTouchButton;
        mouseTouchButton = -1;
        if (--buttonTouches[buttonIndex] == 0) {
          gfxSetButtonPressed(buttonIndex, 0);
          eventData.type = MainLoopEvent::keyUp;
          eventData.data.input = (InputCode){InputDeviceType::logical, buttons[buttonIndex].key};
          onEvent(eventData);
        }
      }
#endif
#endif
    }

#ifdef GAMEPAD_SUPPORT
    int triggers[2] = {};
    float axes[4] = {};
    int attached = 0;
    for (int i = 0; i < maxGameControllers; ++i) {
      SDL_GameController* controller = gameControllers[i];
      if (!controller || !SDL_GameControllerGetAttached(controller)) continue;
      attached = 1;
      triggers[0] |= SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16384;
      triggers[1] |= SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16384;
      float pad[4] = {
        -SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_LEFTY) / 32767.0f,
        SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_LEFTX) / 32767.0f,
        -SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_RIGHTY) / 32767.0f,
        SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_RIGHTX) / 32767.0f,
      };
      // Keep the most deflected stick, so an idle pad cannot cancel another.
      for (int axis = 0; axis < 4; ++axis)
        if ((pad[axis] < 0 ? -pad[axis] : pad[axis]) > (axes[axis] < 0 ? -axes[axis] : axes[axis]))
          axes[axis] = pad[axis];
    }
    if (!attached && fallbackJoystick && SDL_JoystickGetAttached(fallbackJoystick)) {
      attached = 1;
      const int count = SDL_JoystickNumAxes(fallbackJoystick);
      if (count > 0) axes[1] = SDL_JoystickGetAxis(fallbackJoystick, 0) / 32767.0f;
      if (count > 1) axes[0] = -SDL_JoystickGetAxis(fallbackJoystick, 1) / 32767.0f;
      if (count > 2) axes[3] = SDL_JoystickGetAxis(fallbackJoystick, 2) / 32767.0f;
      if (count > 3) axes[2] = -SDL_JoystickGetAxis(fallbackJoystick, 3) / 32767.0f;
    }
    if (attached) {
      for (int trigger = 0; trigger < 2; ++trigger) {
        if (triggers[trigger] != gamepadTriggerDown[trigger]) {
          eventData.type = triggers[trigger] ? MainLoopEvent::keyDown : MainLoopEvent::keyUp;
          eventData.data.input = (InputCode){InputDeviceType::gamepad, gamepadTriggerLeft + trigger};
          onEvent(eventData);
          gamepadTriggerDown[trigger] = triggers[trigger];
        }
      }
      eventData.type = MainLoopEvent::gamepadAxes;
      for (int axis = 0; axis < 4; ++axis) eventData.data.axes[axis] = axes[axis];
    }
    else {
      for (int trigger = 0; trigger < 2; ++trigger) {
        if (!gamepadTriggerDown[trigger]) continue;
        eventData.type = MainLoopEvent::keyUp;
        eventData.data.input = (InputCode){InputDeviceType::gamepad, gamepadTriggerLeft + trigger};
        onEvent(eventData);
        gamepadTriggerDown[trigger] = 0;
      }
      eventData.type = MainLoopEvent::gamepadAxes;
#ifdef TOUCH_INPUT
      for (int axis = 0; axis < 4; ++axis) eventData.data.axes[axis] = vpadStickAxes[axis];
#else
      for (int axis = 0; axis < 4; ++axis) eventData.data.axes[axis] = 0.0f;
#endif
    }
    onEvent(eventData);
#endif

#if defined(MOBILE_LIFECYCLE) || defined(SNDSTATION_BUILD)
    if (wakeRedrawFrames > 0) {
      eventData.type = MainLoopEvent::fullRedraw;
      eventData.data.value = 0;
      onEvent(eventData);
      wakeRedrawFrames--;
    }
#endif

    eventData.type = MainLoopEvent::tick;
    eventData.data.value = 0;
    onEvent(eventData);

#ifdef SNDSTATION_BUILD
    const uint64_t drawStart = profile ? SDL_GetPerformanceCounter() : 0;
#endif
    draw();
#ifdef SNDSTATION_BUILD
    const uint64_t presentStart = profile ? SDL_GetPerformanceCounter() : 0;
#endif
    gfxUpdateScreen();
#ifdef SNDSTATION_BUILD
    if (profile) {
      const uint64_t end = SDL_GetPerformanceCounter();
      profileDraw += presentStart - drawStart;
      profilePresent += end - presentStart;
      const uint64_t frame = end - drawStart;
      if (frame > profileMax) profileMax = frame;
      ++profileFrames;
      const uint32_t elapsed = SDL_GetTicks() - profileStart;
      if (elapsed >= 5000) {
        const double msPerTick = 1000.0 / SDL_GetPerformanceFrequency();
        fprintf(stderr, "SNDStation render: %s %.1f fps draw %.2f ms present %.2f ms max %.2f ms\n",
          gfxGetRendererType(), profileFrames * 1000.0 / elapsed,
          profileDraw * msPerTick / profileFrames, profilePresent * msPerTick / profileFrames,
          profileMax * msPerTick);
        profileStart = SDL_GetTicks();
        profileDraw = profilePresent = profileMax = 0;
        profileFrames = 0;
      }
    }
#endif

    busytime = SDL_GetTicks() - start;
    frameTimeUs = (int)(busytime * 1000);
#if defined(PORTMASTER_BUILD) || defined(MIYOOPORTS_BUILD)
    int targetFps = SDL_GetTicks() < interactionUntil ? 60 : requestedFps;
#else
    int targetFps = FPS;
#endif
    uint32_t delay = 1000 / (uint32_t)targetFps;
    if (delay > busytime) {
#if defined(DESKTOP_BUILD) || defined(PORTMASTER_BUILD)
      if (appSettings.midiInputDevice >= 0) {
        while (SDL_GetTicks() - start < delay) {
          onEvent({MainLoopEvent::midiInput, {0}});
          const uint32_t elapsed = SDL_GetTicks() - start;
          if (elapsed >= delay) break;
          const uint32_t remaining = delay - elapsed;
          SDL_Delay(remaining < 2 ? remaining : 2);
        }
      } else
#endif
      SDL_Delay(delay - busytime);
    }
  }
}

void mainLoopDelay(int ms) {
  SDL_Delay(ms);
}

void mainLoopQuit(void) {
  SDL_Quit();
}

void mainLoopTriggerQuit(void) {
  SDL_Event quitEvent;
  quitEvent.type = SDL_QUIT;
  SDL_PushEvent(&quitEvent);
}
