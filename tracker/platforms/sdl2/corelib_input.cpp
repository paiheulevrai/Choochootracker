#include "corelib_input.h"
#include "common.h"
#include <SDL2/SDL.h>
#include <string.h>
#include <locale.h>
#include <ctype.h>
#include "corelib_keymap.h"
#ifdef PORTMASTER_BUILD
#include "console_input.h"

const ConsoleInputAlias* inputConsoleAliases(int* count) {
  static const ConsoleInputAlias aliases[] = {
    {BTN_UP, SDL_CONTROLLER_BUTTON_DPAD_UP, "Up"},
    {BTN_DOWN, SDL_CONTROLLER_BUTTON_DPAD_DOWN, "Down"},
    {BTN_LEFT, SDL_CONTROLLER_BUTTON_DPAD_LEFT, "Left"},
    {BTN_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, "Right"},
    {BTN_A, SDL_CONTROLLER_BUTTON_A, "A"},
    {BTN_B, SDL_CONTROLLER_BUTTON_B, "B"},
    {BTN_X, SDL_CONTROLLER_BUTTON_X, "X"},
    {BTN_Y, SDL_CONTROLLER_BUTTON_Y, "Y"},
    {BTN_SELECT, SDL_CONTROLLER_BUTTON_BACK, "Select"},
    {BTN_START, SDL_CONTROLLER_BUTTON_START, "Start"},
    {BTN_L1, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, "L1"},
    {BTN_R1, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, "R1"},
    {BTN_L2, gamepadTriggerLeft, "L2"},
    {BTN_R2, gamepadTriggerRight, "R2"},
  };
  static_assert(sizeof(aliases) / sizeof(aliases[0]) == consoleInputButtonCount,
                "Console source state must cover every alias");
  *count = sizeof(aliases) / sizeof(aliases[0]);
  return aliases;
}
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

// Keyboard layout detection (only used for first-launch default key mapping)
typedef enum {
  LAYOUT_QWERTY = 0,
  LAYOUT_QWERTZ = 1
} KeyboardLayout;

static KeyboardLayout detectKeyboardLayout(void) {
  const char* locale = NULL;

#if defined(_WIN32) && !defined(__USE_MINGW_ANSI_STDIO)
  char localeBuffer[LOCALE_NAME_MAX_LENGTH];
  if (GetLocaleInfoA(LOCALE_USER_DEFAULT, LOCALE_SNAME, localeBuffer, sizeof(localeBuffer)) > 0) {
    locale = localeBuffer;
  }
#elif defined(_WIN32) && defined(__USE_MINGW_ANSI_STDIO)
  locale = getenv("LC_ALL");
  if (!locale) locale = getenv("LC_CTYPE");
  if (!locale) locale = getenv("LANG");
#else
  setlocale(LC_CTYPE, "");
  locale = setlocale(LC_CTYPE, NULL);
  if (!locale || strcmp(locale, "C") == 0 || strcmp(locale, "POSIX") == 0) {
    locale = getenv("LC_ALL");
    if (!locale) locale = getenv("LC_CTYPE");
    if (!locale) locale = getenv("LANG");
  }
#endif

  if (locale) {
    char localeLower[32];
    strncpy(localeLower, locale, sizeof(localeLower) - 1);
    localeLower[sizeof(localeLower) - 1] = '\0';
    for (int i = 0; localeLower[i]; i++) {
      localeLower[i] = tolower(localeLower[i]);
    }

    // QWERTZ regions. Polish is intentionally excluded: the common Polish
    // layout ("Polish programmers", the pl_PL default) is QWERTY, and binding
    // OPT to Y there left the B key unmapped (broke SELECT+OPT selection).
    if (strstr(localeLower, "de_") || strstr(localeLower, "de.") ||
        strstr(localeLower, "_at") || strstr(localeLower, ".at") ||
        strstr(localeLower, "_ch") || strstr(localeLower, ".ch") ||
        strstr(localeLower, "cs_") || strstr(localeLower, "cs.") ||
        strstr(localeLower, "_cz") || strstr(localeLower, ".cz") ||
        strstr(localeLower, "sk_") || strstr(localeLower, "sk.") ||
        strstr(localeLower, "_sk") || strstr(localeLower, ".sk") ||
        strstr(localeLower, "hu_") || strstr(localeLower, "hu.") ||
        strstr(localeLower, "_hu") || strstr(localeLower, ".hu")) {
      return LAYOUT_QWERTZ;
    }
  }

  return LAYOUT_QWERTY;
}

void inputInitDefaultKeyMapping(void) {
  KeyboardLayout layout = detectKeyboardLayout();
  for (int i = 0; i < 3; ++i) {
    appSettings.keyMapping.keyUndo[i] = {InputDeviceType::none, 0};
    appSettings.keyMapping.keyRedo[i] = {InputDeviceType::none, 0};
  }

  // Keyboard mappings (all platforms)
  appSettings.keyMapping.keyUp[0] = (InputCode){InputDeviceType::keyboard, BTN_UP};
  appSettings.keyMapping.keyDown[0] = (InputCode){InputDeviceType::keyboard, BTN_DOWN};
  appSettings.keyMapping.keyLeft[0] = (InputCode){InputDeviceType::keyboard, BTN_LEFT};
  appSettings.keyMapping.keyRight[0] = (InputCode){InputDeviceType::keyboard, BTN_RIGHT};
  appSettings.keyMapping.keyOpt[0] = (InputCode){InputDeviceType::keyboard, (layout == LAYOUT_QWERTZ) ? SDLK_y : BTN_B};
#ifdef PORTMASTER_BUILD
  appSettings.keyMapping.keyOpt[0].code = BTN_B;
#endif
  appSettings.keyMapping.keyPlay[0] = (InputCode){InputDeviceType::keyboard, BTN_START};
  appSettings.keyMapping.keyShift[0] = (InputCode){InputDeviceType::keyboard, BTN_SELECT};
  appSettings.keyMapping.keyMotionLive[0] = (InputCode){InputDeviceType::keyboard, BTN_L1};
  appSettings.keyMapping.keyMotionRecord[0] = (InputCode){InputDeviceType::keyboard, BTN_L2};
  appSettings.keyMapping.keyMotionErase[0] = (InputCode){InputDeviceType::keyboard, BTN_R2};
  appSettings.keyMapping.keyEdit[0] = (InputCode){InputDeviceType::keyboard, BTN_A};

#if defined(DESKTOP_BUILD) || defined(ANDROID_BUILD) || defined(WEB_BUILD) || defined(MIYOOPORTS_BUILD) || defined(PS4_BUILD)
  // Gamepad mappings for targets with SDL/browser controller support.
  appSettings.keyMapping.keyUp[1] = (InputCode){InputDeviceType::gamepad, SDL_CONTROLLER_BUTTON_DPAD_UP};
  appSettings.keyMapping.keyDown[1] = (InputCode){InputDeviceType::gamepad, SDL_CONTROLLER_BUTTON_DPAD_DOWN};
  appSettings.keyMapping.keyLeft[1] = (InputCode){InputDeviceType::gamepad, SDL_CONTROLLER_BUTTON_DPAD_LEFT};
  appSettings.keyMapping.keyRight[1] = (InputCode){InputDeviceType::gamepad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT};
  appSettings.keyMapping.keyEdit[1] = (InputCode){InputDeviceType::gamepad, SDL_CONTROLLER_BUTTON_A};
  appSettings.keyMapping.keyOpt[1] = (InputCode){InputDeviceType::gamepad, SDL_CONTROLLER_BUTTON_B};
  appSettings.keyMapping.keyPlay[1] = (InputCode){InputDeviceType::gamepad, SDL_CONTROLLER_BUTTON_START};
  appSettings.keyMapping.keyShift[1] = (InputCode){InputDeviceType::gamepad, SDL_CONTROLLER_BUTTON_BACK};
  appSettings.keyMapping.keyMotionLive[1] = (InputCode){InputDeviceType::gamepad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER};
  appSettings.keyMapping.keyMotionRecord[1] = (InputCode){InputDeviceType::gamepad, gamepadTriggerLeft};
  appSettings.keyMapping.keyMotionErase[1] = (InputCode){InputDeviceType::gamepad, gamepadTriggerRight};
#else
  // Other targets use a single binding per control.
  appSettings.keyMapping.keyUp[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyDown[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyLeft[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyRight[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyEdit[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyOpt[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyPlay[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyShift[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyMotionLive[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyMotionRecord[1] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyMotionErase[1] = (InputCode){InputDeviceType::none, 0};
#endif

  // Slot 2 empty for all platforms
  appSettings.keyMapping.keyUp[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyDown[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyLeft[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyRight[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyEdit[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyOpt[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyPlay[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyShift[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyMotionLive[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyMotionRecord[2] = (InputCode){InputDeviceType::none, 0};
  appSettings.keyMapping.keyMotionErase[2] = (InputCode){InputDeviceType::none, 0};
#ifdef PORTMASTER_BUILD
  consoleInput::migrate(appSettings.keyMapping);
#endif
}

const char* inputGetKeyName(InputCode input) {
  if (input.deviceType == InputDeviceType::none) return "---";
#ifdef PORTMASTER_BUILD
  const int alias = consoleInput::aliasIndex(input);
  if (alias >= 0) {
    int count;
    return inputConsoleAliases(&count)[alias].name;
  }
#endif

  if (input.deviceType == InputDeviceType::gamepad) {
    switch (input.code) {
      case SDL_CONTROLLER_BUTTON_A: return "Pad A";
      case SDL_CONTROLLER_BUTTON_B: return "Pad B";
      case SDL_CONTROLLER_BUTTON_X: return "Pad X";
      case SDL_CONTROLLER_BUTTON_Y: return "Pad Y";
      case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "Pad L1";
      case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "Pad R1";
      case SDL_CONTROLLER_BUTTON_BACK: return "PadSel";
      case SDL_CONTROLLER_BUTTON_START: return "PadStrt";
      case SDL_CONTROLLER_BUTTON_DPAD_UP: return "Pad Up";
      case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return "PadDown";
      case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return "PadLeft";
      case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return "PadRght";
      case gamepadTriggerLeft: return "Pad L2";
      case gamepadTriggerRight: return "Pad R2";
      case gamepadStickLeftUp: return "LS Up";
      case gamepadStickLeftDown: return "LS Down";
      case gamepadStickLeftLeft: return "LS Left";
      case gamepadStickLeftRight: return "LS Rght";
      case gamepadStickRightUp: return "RS Up";
      case gamepadStickRightDown: return "RS Down";
      case gamepadStickRightLeft: return "RS Left";
      case gamepadStickRightRight: return "RS Rght";
      default:
        if (input.code >= gamepadExtraButton && input.code < gamepadExtraButton + gamepadExtraButtonCount) {
          static const char* extraNames[gamepadExtraButtonCount] = {
            "Btn 1", "Btn 2", "Btn 3", "Btn 4", "Btn 5", "Btn 6", "Btn 7", "Btn 8",
            "Btn 9", "Btn 10", "Btn 11", "Btn 12", "Btn 13", "Btn 14", "Btn 15", "Btn 16",
          };
          return extraNames[input.code - gamepadExtraButton];
        }
        return "Pad ?";
    }
  }

  #if defined(PORTMASTER_BUILD)
  // PortMaster: use custom names for all keys
  switch (input.code) {
    case BTN_UP: return "Up";
    case BTN_DOWN: return "Down";
    case BTN_LEFT: return "Left";
    case BTN_RIGHT: return "Right";
    case BTN_A: return "A";
    case BTN_B: return "B";
    case BTN_X: return "X";
    case BTN_Y: return "Y";
    case BTN_L1: return "L1";
    case BTN_R1: return "R1";
    case BTN_L2: return "L2";
    case BTN_R2: return "R2";
    case BTN_SELECT: return "Select";
    case BTN_START: return "Start";
    default: {
      static char buf[8];
      snprintf(buf, sizeof(buf), "K%d", input.code);
      return buf;
    }
  }
  #else
  // Keyboard - custom short names for common keys
  switch (input.code) {
    case SDLK_LSHIFT: return "LShift";
    case SDLK_RSHIFT: return "RShift";
    case SDLK_LCTRL: return "LCtrl";
    case SDLK_RCTRL: return "RCtrl";
    case SDLK_LALT: return "LAlt";
    case SDLK_RALT: return "RAlt";
    case SDLK_SPACE: return "Space";
    case SDLK_RETURN: return "Return";
    case SDLK_BACKSPACE: return "BkSpace";
    case SDLK_ESCAPE: return "Escape";
  }

  const char* name = SDL_GetKeyName(input.code);
  if (name && name[0]) return name;
  #endif

  return "???";
}

int inputKeyJazzNoteOffset(InputCode input) {
  if (input.deviceType != InputDeviceType::keyboard) return -1;

  SDL_Scancode scancode = SDL_GetScancodeFromKey((SDL_Keycode)input.code);

  switch (scancode) {
    case SDL_SCANCODE_Z: return 0;
    case SDL_SCANCODE_S: return 1;
    case SDL_SCANCODE_X: return 2;
    case SDL_SCANCODE_D: return 3;
    case SDL_SCANCODE_C: return 4;
    case SDL_SCANCODE_V: return 5;
    case SDL_SCANCODE_G: return 6;
    case SDL_SCANCODE_B: return 7;
    case SDL_SCANCODE_H: return 8;
    case SDL_SCANCODE_N: return 9;
    case SDL_SCANCODE_J: return 10;
    case SDL_SCANCODE_M: return 11;
    case SDL_SCANCODE_Q: return 12;
    case SDL_SCANCODE_2: return 13;
    case SDL_SCANCODE_W: return 14;
    case SDL_SCANCODE_3: return 15;
    case SDL_SCANCODE_E: return 16;
    case SDL_SCANCODE_R: return 17;
    case SDL_SCANCODE_5: return 18;
    case SDL_SCANCODE_T: return 19;
    case SDL_SCANCODE_6: return 20;
    case SDL_SCANCODE_Y: return 21;
    case SDL_SCANCODE_7: return 22;
    case SDL_SCANCODE_U: return 23;
    case SDL_SCANCODE_I: return 24;
    case SDL_SCANCODE_9: return 25;
    case SDL_SCANCODE_O: return 26;
    case SDL_SCANCODE_0: return 27;
    case SDL_SCANCODE_P: return 28;
    default: return -1;
  }
}

int inputIsKeyJazzToggle(InputCode input) {
  return input.deviceType == InputDeviceType::keyboard && input.code == SDLK_ESCAPE;
}

int inputKeyJazzOctaveDelta(InputCode input) {
  if (input.deviceType != InputDeviceType::keyboard) return 0;
  if (input.code == SDLK_LEFTBRACKET) return -1;
  if (input.code == SDLK_RIGHTBRACKET) return 1;
  return 0;
}

int inputIsCtrlHeld(void) {
  return (SDL_GetModState() & KMOD_CTRL) != 0;
}

int inputIsShiftHeld(void) {
  return (SDL_GetModState() & KMOD_SHIFT) != 0;
}

int inputIsShiftKey(InputCode input) {
  return input.deviceType == InputDeviceType::keyboard &&
         (input.code == SDLK_LSHIFT || input.code == SDLK_RSHIFT);
}

static SDL_Scancode inputToScancode(InputCode input) {
  if (input.deviceType != InputDeviceType::keyboard) return SDL_SCANCODE_UNKNOWN;
  return SDL_GetScancodeFromKey((SDL_Keycode)input.code);
}

int inputIsCopyKey(InputCode input) { return inputToScancode(input) == SDL_SCANCODE_C; }
int inputIsCutKey(InputCode input) { return inputToScancode(input) == SDL_SCANCODE_X; }
int inputIsPasteKey(InputCode input) { return inputToScancode(input) == SDL_SCANCODE_V; }
int inputIsSaveKey(InputCode input) { return inputToScancode(input) == SDL_SCANCODE_S; }
int inputIsUndoKey(InputCode input) { return inputToScancode(input) == SDL_SCANCODE_Z; }
int inputIsHistoryModifierHeld(void) {
#ifdef __APPLE__
  return (SDL_GetModState() & KMOD_GUI) != 0;
#else
  return inputIsCtrlHeld();
#endif
}

int inputIsDeleteKey(InputCode input) {
  return inputToScancode(input) == SDL_SCANCODE_DELETE;
}

int inputIsBackspaceKey(InputCode input) {
  return inputToScancode(input) == SDL_SCANCODE_BACKSPACE;
}

int inputIsInsertKey(InputCode input) {
  return inputToScancode(input) == SDL_SCANCODE_INSERT;
}

int inputArrowKeyDirection(InputCode input) {
  if (input.deviceType != InputDeviceType::keyboard) return 0;
  if (input.code == SDLK_UP) return keyUp;
  if (input.code == SDLK_DOWN) return keyDown;
  if (input.code == SDLK_LEFT) return keyLeft;
  if (input.code == SDLK_RIGHT) return keyRight;
  return 0;
}

int inputHexDigitValue(InputCode input) {
  if (input.deviceType != InputDeviceType::keyboard) return -1;
  if (input.code >= SDLK_0 && input.code <= SDLK_9) return (int)(input.code - SDLK_0);
  if (input.code >= SDLK_a && input.code <= SDLK_f) return 10 + (int)(input.code - SDLK_a);
  return -1;
}

char inputTypedCharacter(InputCode input, int shiftHeld) {
  if (input.deviceType != InputDeviceType::keyboard) return 0;
  if (input.code >= SDLK_a && input.code <= SDLK_z) {
    char c = (char)input.code;
    return shiftHeld ? (char)(c - 'a' + 'A') : c;
  }
  if (input.code >= SDLK_0 && input.code <= SDLK_9) return (char)input.code;
  if (input.code == SDLK_SPACE) return ' ';
  if (input.code == SDLK_MINUS) return '-';
  if (input.code == SDLK_PERIOD) return '.';
  if (input.code == SDLK_UNDERSCORE) return '_';
  return 0;
}
