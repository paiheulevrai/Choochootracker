#include <SDL2/SDL.h>
#include <stdint.h>
#include "version.h"
#include "corelib_gfx.h"
#ifdef PS4_BUILD
#include "../ps4/ps4_runtime.h"
#endif
#include "corelib_font.h"
#include "../../src/common.h"
#include "../../src/background.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <errno.h>

#ifdef SNDSTATION_BUILD
#include "sndstation_display.h"
static int sndOutputW, sndOutputH;
static SDL_Texture* sndPresentationTexture = NULL;
static SDL_Texture* sndRotatedTexture = NULL;
static uint32_t* sndRotationPixels = NULL;
static bool sndRotationFailed = false;
#endif

#ifdef TOUCH_INPUT
#include "button_icons.h"
#endif

#define PRINT_BUFFER_SIZE (256)
#define TEXT_COLS (40)
#define TEXT_ROWS (20)
static int cctPanelOffsetX(void);
static int cctRightExtraX(void);
static int cctGridColFromPixelX(int px);

// BananaOS panels mode (SDL_BANANA_PANELS=side, set by launcher): one wide
// window spans both panels -> left 40 cols = top panel, right 40 = bottom.
static int cctDualPanelsSide(void) {
  const char *p = getenv("SDL_BANANA_PANELS");
  if (p && p[0] && strcmp(p, "0") != 0 && strcmp(p, "none") != 0) return 1;
  const char *d = getenv("CCT_DUAL_SCREEN");
  const char *l = getenv("CCT_DUAL_LAYOUT");
  return d && strcmp(d, "1") == 0 && l && strcmp(l, "side") == 0;
}
static int cctEffCols(void) { return TEXT_COLS * (cctDualPanelsSide() ? 2 : 1); }

#define CHAR_X(x) ((x) * charW + offsetX + (((x) >= TEXT_COLS && cctDualPanelsSide()) ? cctRightExtraX() : 0))
#define CHAR_Y(y) (((y) + gfxGetContentRowOffset()) * charH + offsetY)

#ifdef TOUCH_INPUT
#define VPAD_BUTTON_SIZE 110
#define VPAD_MARGIN 30
#endif

extern const uint8_t font12x16[];
extern const uint8_t font16x24[];
extern const uint8_t font24x36[];
extern const uint8_t font32x48[];
extern const uint8_t font48x54[];

SDL_Window* window = NULL;
SDL_Renderer * renderer = NULL;

static uint32_t fgColor = 0;
static uint32_t bgColor = 0;
static uint32_t cursorColor = 0;
static char printBuffer[PRINT_BUFFER_SIZE];
static int screenW;
static int screenH;
static int logicalW;
static int logicalH;
#ifdef PS4_BUILD
// The tracker grid is smaller than the window (TV safe area) and is drawn 1:1
// at this offset through a viewport, so SDL must not rescale it.
static int ps4MarginX;
static int ps4MarginY;
#endif

// SDL renderer state is shared by the window and every render-target texture.
// Always establish the complete state after a target switch; relying on a
// backend's retained viewport/scale is what caused the Windows resize bugs.
static void selectRenderTarget(SDL_Texture* target) {
  SDL_SetRenderTarget(renderer, target);
  SDL_RenderSetLogicalSize(renderer, 0, 0);
  SDL_RenderSetViewport(renderer, NULL);
  SDL_RenderSetScale(renderer, 1.0f, 1.0f);
}

static void destroyRenderTarget(SDL_Texture*& target) {
  if (!target) return;
  if (renderer && SDL_GetRenderTarget(renderer) == target)
    selectRenderTarget(NULL);
  SDL_DestroyTexture(target);
  target = NULL;
}
#ifdef ANDROID_BUILD
// The tracker was designed for a 640x480 canvas. Keep that canvas intact on
// phones; physical pixels are used only by the touch-control overlay.
static int physicalW;
static int physicalH;
static int resizePresentDelay;

static SDL_Rect getTrackerViewport(void) {
  if (physicalW < physicalH) {
    const int button = physicalW / 8;
    const int gap = button / 4;
    const int controlsH = button * 7 + button / 3 + gap * 6;
    // Keep the complete canvas + controls composition on-screen, including
    // unusually short portrait displays.
    int canvasH = physicalW * 3 / 4;
    const int availableCanvasH = physicalH - controlsH - gap;
    if (canvasH > availableCanvasH) canvasH = availableCanvasH;
    if (canvasH < 1) canvasH = 1;
    const int canvasW = canvasH * 4 / 3;
    const int groupH = canvasH + gap + controlsH;
    return (SDL_Rect){(physicalW - canvasW) / 2, (physicalH - groupH) / 2,
      canvasW, canvasH};
  }
  // Wide displays fill their height.  Square and near-square handhelds must
  // instead fit the 4:3 tracker canvas to their width; filling the height
  // would make the viewport wider than the display and crop both sides.
  if (physicalW * 3 >= physicalH * 4) {
    const int canvasW = physicalH * 4 / 3;
    return (SDL_Rect){(physicalW - canvasW) / 2, 0, canvasW, physicalH};
  }
  const int canvasH = physicalW * 3 / 4;
  return (SDL_Rect){0, (physicalH - canvasH) / 2, physicalW, canvasH};
}

static void useWindowPixels(void) {
  selectRenderTarget(NULL);
}
#endif
static int charW;
static int charH;
static int offsetX;
static int offsetY;

static int cctPanelOffsetX(void) {
  if (!cctDualPanelsSide() || charW <= 0 || screenW <= 0) return 0;
  int o = (screenW / 2 - TEXT_COLS * charW) / 2;
  return o > 0 ? o : 0;
}
static int cctRightExtraX(void) {
  if (!cctDualPanelsSide() || charW <= 0 || screenW <= 0) return 0;
  int e = screenW / 2 - TEXT_COLS * charW;
  return e > 0 ? e : 0;
}
static int cctGridColFromPixelX(int px) {
  int base = px;
  if (cctDualPanelsSide() && screenW > 0 && px >= screenW / 2) base -= cctRightExtraX();
  if (charW <= 0) return 0;
  return (base - offsetX) / charW;
}
static int isDirty;
static const FontResolution* currentResolution = NULL;
static SDL_Texture* fontTexture = NULL;
static SDL_Rect charRects[95];

struct CachedCell {
  uint32_t foreground;
  uint32_t background;
  uint8_t glyph;
  bool valid;
};
struct BitmapTexture {
  SDL_Texture* texture;
  uint32_t color;
  bool dirty;
};
static CachedCell cellCache[TEXT_ROWS][TEXT_COLS * 2];

static void invalidateCellCache(void) {
  memset(cellCache, 0, sizeof(cellCache));
}

static void invalidateCellRect(int x, int y, int w, int h) {
  const int firstRow = y + gfxGetContentRowOffset();
  for (int row = firstRow; row < firstRow + h; ++row)
    for (int col = x; col < x + w; ++col)
      if (row >= 0 && row < TEXT_ROWS && col >= 0 && col < TEXT_COLS * 2)
        cellCache[row][col].valid = false;
}

// Window backbuffers are not persistent on every SDL backend (notably
// Android/EGL). Keep the tracker frame in an application-owned render target.
#ifndef WEB_BUILD
static SDL_Texture* compositionTexture = NULL;
static int rendererUsesGpu = 0;
static int compositionW = 0;
static int compositionH = 0;
#endif

struct GfxImage {
  SDL_Texture* texture;
  int width;
  int height;
};

static int titleLogicalSizeActive = 0;
static SDL_Texture* titleTexture = NULL;
static SDL_Texture* backgroundTexture = NULL;
static int backgroundTextureW = 0, backgroundTextureH = 0;
static uint32_t backgroundBaseColor = 0;
static int backgroundTile = 0;
static void drawTrackerLabel(const char* text, int centerX, int y, int color);

static Uint32 nativeTexturePixelFormat(void) {
#ifdef MIYOOPORTS_BUILD
  // MMIYOO documents ARGB8888 as its only confirmed correct 32-bit format.
  return SDL_PIXELFORMAT_ARGB8888;
#else
  return SDL_PIXELFORMAT_RGBA8888;
#endif
}

static void setTextureNearest(SDL_Texture* texture) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
  if (texture) SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest);
#else
  // Older PortMaster SDL2 releases have no per-texture scale mode. The
  // renderer-wide nearest-neighbor hint below is their equivalent.
  (void)texture;
#endif
}

#ifndef WEB_BUILD
static void useCompositionTarget(void) {
#ifdef MIYOOPORTS_BUILD
  // The MMIYOO backend does not reliably support render-target textures.
  // Render straight to the window, scaling the 640x480 logical canvas to the
  // physical display (640x480 on older Minis, 752x560 on V4/Flip).
  selectRenderTarget(NULL);
  SDL_RenderSetLogicalSize(renderer, logicalW, logicalH);
#else
  selectRenderTarget(compositionTexture);
#endif
}

static int createCompositionTexture(void) {
#ifdef MIYOOPORTS_BUILD
  useCompositionTarget();
  return 1;
#else
  compositionTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888,
    SDL_TEXTUREACCESS_TARGET, logicalW, logicalH);
  if (!compositionTexture) return 0;
  compositionW = logicalW;
  compositionH = logicalH;
  SDL_SetTextureBlendMode(compositionTexture, SDL_BLENDMODE_NONE);
  setTextureNearest(compositionTexture);
#ifdef SNDSTATION_BUILD
  sndPresentationTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888,
    SDL_TEXTUREACCESS_TARGET, logicalW, logicalH);
  if (!sndPresentationTexture) {
    destroyRenderTarget(compositionTexture);
    return 0;
  }
  SDL_SetTextureBlendMode(sndPresentationTexture, SDL_BLENDMODE_NONE);
  setTextureNearest(sndPresentationTexture);
  if (!rendererUsesGpu && sndOutputW == 720 && sndOutputH == 1280 &&
      logicalW == 640 && logicalH == 360) {
    sndRotatedTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA8888,
      SDL_TEXTUREACCESS_STREAMING, logicalH, logicalW);
    sndRotationPixels = (uint32_t*)malloc(logicalW * logicalH * sizeof(uint32_t));
    if (!sndRotatedTexture || !sndRotationPixels) {
      fprintf(stderr, "Cannot allocate SNDStation software rotation resources\n");
      destroyRenderTarget(sndRotatedTexture);
      free(sndRotationPixels);
      sndRotationPixels = NULL;
      destroyRenderTarget(sndPresentationTexture);
      destroyRenderTarget(compositionTexture);
      return 0;
    }
    SDL_SetTextureBlendMode(sndRotatedTexture, SDL_BLENDMODE_NONE);
    setTextureNearest(sndRotatedTexture);
  }
#endif
  useCompositionTarget();
  return 1;
#endif
}

static void destroyCompositionTexture(void) {
#ifdef SNDSTATION_BUILD
  destroyRenderTarget(sndRotatedTexture);
  free(sndRotationPixels);
  sndRotationPixels = NULL;
  sndRotationFailed = false;
  destroyRenderTarget(sndPresentationTexture);
#endif
  destroyRenderTarget(compositionTexture);
  compositionW = compositionH = 0;
}

static int createSoftwareRenderer(void) {
  if (renderer) SDL_DestroyRenderer(renderer);
  renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
  rendererUsesGpu = 0;
  return renderer != NULL && SDL_RenderTargetSupported(renderer);
}

#ifdef ANDROID_BUILD
static void getAndroidSurfaceSize(int* width, int* height) {
  // SDL_RendererOutputSize describes the active target. Temporarily select the
  // window so a 640x480 composition texture cannot masquerade as the phone.
  SDL_Texture* target = SDL_GetRenderTarget(renderer);
  selectRenderTarget(NULL);
  SDL_GetRendererOutputSize(renderer, width, height);
  if (target == compositionTexture) useCompositionTarget();
  else selectRenderTarget(target);
}
#endif

#endif

#ifdef TOUCH_INPUT
static void layoutVirtualPad(void) {
  extern SDL_Rect dpadUpRect, dpadDownRect, dpadLeftRect, dpadRightRect, dpadRect;
  extern SDL_Rect aButtonRect, bButtonRect, startButtonRect, selectButtonRect;
  extern SDL_Rect recButtonRect, delButtonRect, leftStickRect, rightStickRect;
  int layoutW = screenW;
  int layoutH = screenH;
#ifdef ANDROID_BUILD
  layoutW = physicalW;
  layoutH = physicalH;
#endif
  int btnSize = layoutW < layoutH ? layoutW / 8 : layoutH / 9;
  if (btnSize < 40) btnSize = 40;
  int margin = btnSize / 3;
  int gap = btnSize / 4;
  if (layoutW < layoutH) {
#ifdef ANDROID_BUILD
    SDL_Rect canvas = getTrackerViewport();
#else
    SDL_Rect canvas = {0, 0, layoutW, layoutH};
#endif
    const int y = canvas.y + canvas.h + gap;
    const int dpadSize = (layoutW - margin * 3) / 2;
    const int actionSize = btnSize * 7 / 4;
    const int actionX = layoutW - margin - actionSize;
    const int leftActionX = margin + dpadSize + gap;
    const int smallH = btnSize + btnSize / 3;
    dpadRect = (SDL_Rect){margin, y, dpadSize, dpadSize};
    dpadUpRect = (SDL_Rect){margin + dpadSize / 3, y, dpadSize / 3, dpadSize / 3};
    dpadDownRect = (SDL_Rect){margin + dpadSize / 3, y + dpadSize * 2 / 3, dpadSize / 3, dpadSize / 3};
    dpadLeftRect = (SDL_Rect){margin, y + dpadSize / 3, dpadSize / 3, dpadSize / 3};
    dpadRightRect = (SDL_Rect){margin + dpadSize * 2 / 3, y + dpadSize / 3, dpadSize / 3, dpadSize / 3};
    aButtonRect = (SDL_Rect){actionX, y, actionSize, actionSize};
    bButtonRect = (SDL_Rect){leftActionX, y + actionSize + gap, actionSize, actionSize};
    // Transport keys are one row below the play controls, rather than a
    // staggered extension of the A/B diagonal.
    const int controlsBottom = y + dpadSize > bButtonRect.y + bButtonRect.h
      ? y + dpadSize : bButtonRect.y + bButtonRect.h;
    const int transportY = controlsBottom + gap;
    const int transportX = (layoutW - actionSize * 2 - gap) / 2;
    selectButtonRect = (SDL_Rect){transportX, transportY, actionSize, smallH};
    startButtonRect = (SDL_Rect){transportX + actionSize + gap, transportY, actionSize, smallH};
    const int separatorY = transportY + smallH + gap * 2;
    const int stickSize = btnSize * 2;
    const int stickY = separatorY + gap * 2;
    leftStickRect = (SDL_Rect){margin, stickY, stickSize, stickSize};
    rightStickRect = (SDL_Rect){layoutW - margin - stickSize, stickY, stickSize, stickSize};
    const int motionW = btnSize;
    const int motionH = btnSize;
    const int motionY = stickY + (stickSize - motionH) / 2;
    recButtonRect = (SDL_Rect){layoutW / 2 - gap - motionW, motionY, motionW, motionH};
    delButtonRect = (SDL_Rect){layoutW / 2 + gap, motionY, motionW, motionH};
  } else {
    int sideBand = (layoutW - layoutH * 4 / 3) / 2;
    if (sideBand < margin * 3 + btnSize * 2) sideBand = margin * 3 + btnSize * 2;
    int dpadSize = sideBand - margin * 2;
    if (dpadSize > layoutH - margin * 2) dpadSize = layoutH - margin * 2;
    const int dpadY = (layoutH - dpadSize) / 2;
    // The diagonal B/A layout lets each button grow until B would touch the
    // tracker canvas. Keep that boundary clear so the last tracker columns
    // remain touchable.
    const int layoutActionSize = btnSize + btnSize / 2;
    int actionSize = btnSize * 2;
    const int maxActionSize = (sideBand - margin - gap) / 2;
    if (actionSize > maxActionSize) actionSize = maxActionSize;
    const int smallH = btnSize;
    const int actionRight = layoutW - margin - actionSize;
    const int actionLeft = actionRight - actionSize - gap;
    // Start and Select retain the redesigned layout; only A and B grow.
    const int y = (layoutH - (layoutActionSize * 2 + gap * 3 + smallH * 2)) / 2;
    dpadRect = (SDL_Rect){margin, dpadY, dpadSize, dpadSize};
    dpadUpRect = (SDL_Rect){margin + dpadSize / 3, dpadY, dpadSize / 3, dpadSize / 3};
    dpadDownRect = (SDL_Rect){margin + dpadSize / 3, dpadY + dpadSize * 2 / 3, dpadSize / 3, dpadSize / 3};
    dpadLeftRect = (SDL_Rect){margin, dpadY + dpadSize / 3, dpadSize / 3, dpadSize / 3};
    dpadRightRect = (SDL_Rect){margin + dpadSize * 2 / 3, dpadY + dpadSize / 3, dpadSize / 3, dpadSize / 3};
    aButtonRect = (SDL_Rect){actionRight, dpadY, actionSize, actionSize};
    bButtonRect = (SDL_Rect){actionLeft, dpadY + dpadSize - actionSize, actionSize, actionSize};
    startButtonRect = (SDL_Rect){layoutW - margin - layoutActionSize,
      y + layoutActionSize * 2 + gap * 2, layoutActionSize, smallH};
    selectButtonRect = (SDL_Rect){layoutW - margin - layoutActionSize * 2 - gap,
      y + layoutActionSize * 2 + gap * 3 + smallH, layoutActionSize, smallH};
    recButtonRect = delButtonRect = leftStickRect = rightStickRect = (SDL_Rect){0, 0, 0, 0};
  }
}
#endif

static SDL_Surface* loadBMP(const char* path) {
  if (!path || !path[0]) {
    SDL_SetError("No BMP path");
    return NULL;
  }
#if defined(ANDROID_BUILD) || defined(BMP_STREAM_TEST)
  // Open in the application so Android's SAF fopen wrapper handles virtual paths.
  FILE* file = fopen(path, "rb");
  if (!file) {
    SDL_SetError("Could not open BMP '%s': %s", path, strerror(errno));
    return NULL;
  }
  SDL_RWops* stream = SDL_RWFromFP(file, SDL_TRUE);
  if (!stream) {
    fclose(file);
    return NULL;
  }
  return SDL_LoadBMP_RW(stream, 1);
#else
  return SDL_LoadBMP(path);
#endif
}

GfxImage* gfxImageLoadBMP(const char* path) {
  SDL_Surface* surface = loadBMP(path);
  if (!surface) return NULL;
  const int width = surface->w;
  const int height = surface->h;
  SDL_Surface* rgba = SDL_ConvertSurfaceFormat(surface,
#ifdef MIYOOPORTS_BUILD
    SDL_PIXELFORMAT_ARGB8888,
#else
    SDL_PIXELFORMAT_RGBA32,
#endif
    0);
  SDL_FreeSurface(surface);
  if (!rgba) return NULL;
  uint8_t* pixels = (uint8_t*)rgba->pixels;
  for (int y = 0; y < rgba->h; y++) {
    for (int x = 0; x < rgba->w; x++) {
      uint8_t* pixel = pixels + y * rgba->pitch + x * 4;
      // Image generation can shift the chroma key a few RGB values.
      if (pixel[0] > 100 && pixel[2] > 100 &&
          pixel[0] > pixel[1] * 1.6f && pixel[2] > pixel[1] * 1.6f) pixel[3] = 0;
    }
  }
  SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, rgba);
  GfxImage* image = texture ? (GfxImage*)malloc(sizeof(GfxImage)) : NULL;
  if (image) {
    image->texture = texture;
    image->width = width;
    image->height = height;
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    setTextureNearest(texture);
  } else if (texture) {
    SDL_DestroyTexture(texture);
  }
  SDL_FreeSurface(rgba);
  return image;
}

GfxImage* gfxImageCreateARGB(int width, int height) {
  SDL_Texture* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
    SDL_TEXTUREACCESS_STREAMING, width, height);
  if (!texture) return NULL;
  GfxImage* image = (GfxImage*)malloc(sizeof(GfxImage));
  if (!image) { SDL_DestroyTexture(texture); return NULL; }
  image->texture = texture; image->width = width; image->height = height;
  SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);
  setTextureNearest(texture);
  return image;
}

int gfxImageUpdateARGB(GfxImage* image, const uint32_t* pixels) {
  return image && pixels && SDL_UpdateTexture(image->texture, NULL, pixels, image->width * 4) == 0;
}

void gfxImageFree(GfxImage* image) {
  if (!image) return;
  SDL_DestroyTexture(image->texture);
  free(image);
}

int gfxImageWidth(const GfxImage* image) { return image ? image->width : 0; }
int gfxImageHeight(const GfxImage* image) { return image ? image->height : 0; }

void gfxImageDrawCrop(const GfxImage* image, int sourceX, int sourceY,
  int sourceW, int sourceH, int destinationX, int destinationY) {
  if (!image || !image->texture || sourceW <= 0 || sourceH <= 0) return;
  SDL_Rect source = {sourceX, sourceY, sourceW, sourceH};
  SDL_Rect destination = {destinationX, destinationY, sourceW, sourceH};
  SDL_RenderCopy(renderer, image->texture, &source, &destination);
  isDirty = 1;
}

void gfxTitleBegin(void) {
  if (!titleLogicalSizeActive) {
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    titleTexture = SDL_CreateTexture(renderer, nativeTexturePixelFormat(),
      SDL_TEXTUREACCESS_TARGET, 256, 224);
    if (!titleTexture) return;
    SDL_SetTextureBlendMode(titleTexture, SDL_BLENDMODE_NONE);
    setTextureNearest(titleTexture);
    titleLogicalSizeActive = 1;
  }
  selectRenderTarget(titleTexture);
  SDL_SetRenderDrawColor(renderer, 5, 12, 31, 255);
  SDL_RenderClear(renderer);
  isDirty = 1;
}

void gfxTitleFadeBlack(uint8_t alpha) {
  SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(renderer, 0, 0, 0, alpha);
  SDL_Rect rect = {0, 0, 256, 224};
  SDL_RenderFillRect(renderer, &rect);
  SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
  isDirty = 1;
}

void gfxTitlePresent(void) {
#ifndef WEB_BUILD
  if (!titleTexture) return;
  SDL_RenderFlush(renderer);
  useCompositionTarget();
  if (cctDualPanelsSide()) {
    // RG DS+ panels: the 256x224 title texture must not scale to the
    // combined 2048-wide logical size. Confine it to the top panel's
    // grid rect (same relative placement as a single screen) and clear
    // everything else, including the bottom panel, to the title bg.
    SDL_SetRenderDrawColor(renderer, 5, 12, 31, 255);
    SDL_RenderClear(renderer);
    SDL_Rect destination = {offsetX, offsetY, TEXT_COLS * charW, TEXT_ROWS * charH};
    SDL_RenderCopy(renderer, titleTexture, NULL, &destination);
  } else {
    SDL_Rect destination = {0, 0, logicalW, logicalH};
    SDL_RenderCopy(renderer, titleTexture, NULL, &destination);
  }
#else
  if (!titleTexture) return;
  selectRenderTarget(NULL);
#ifdef ANDROID_BUILD
  // A title frame only occupies the centered 4:3 canvas. Clear the physical
  // display first, otherwise pixels from the preceding tracker frame remain
  // visible in the side bands.
  SDL_RenderSetLogicalSize(renderer, physicalW, physicalH);
  SDL_SetRenderDrawColor(renderer, 5, 12, 31, 255);
  SDL_RenderClear(renderer);
  useTrackerCanvas();
#endif
  // Switching away from a render target resets the renderer viewport.
  // Restore the 4:3 logical canvas before presenting to a resized window.
#ifndef ANDROID_BUILD
  SDL_RenderSetLogicalSize(renderer, 640, 480);
#endif
  SDL_Rect destination = {0, 0, 640, 480};
  SDL_RenderCopy(renderer, titleTexture, NULL, &destination);
  // HUD hit boxes use the full mobile renderer coordinates.
#ifndef ANDROID_BUILD
  SDL_RenderSetLogicalSize(renderer, logicalW, logicalH);
#endif
#endif
  isDirty = 1;
}

void gfxTitleEnd(void) {
#ifndef WEB_BUILD
  destroyRenderTarget(titleTexture);
  useCompositionTarget();
#else
  selectRenderTarget(NULL);
  destroyRenderTarget(titleTexture);
  if (titleLogicalSizeActive) {
#ifdef ANDROID_BUILD
    useTrackerCanvas();
#else
    SDL_RenderSetLogicalSize(renderer, logicalW, logicalH);
#endif
  }
#endif
  titleLogicalSizeActive = 0;
}

void gfxTitlePrint(int x, int y, const char* text) {
  if (!text || !currentResolution || !currentResolution->data) return;
  int cx = x * 8;
  int cy = y * 12;
  const int sourceW = currentResolution->charWidth;
  const int sourceH = currentResolution->charHeight;
  const int sourceBytes = (sourceW + 7) / 8;
  SDL_SetRenderDrawColor(renderer, (fgColor >> 16) & 0xFF,
    (fgColor >> 8) & 0xFF, fgColor & 0xFF, 255);
  for (int i = 0; text[i]; i++) {
    uint8_t c = text[i];
    if (c >= 32 && c <= 126) {
      const uint8_t* glyph = currentResolution->data +
        (c - 32) * sourceBytes * sourceH;
      // Downsample with coverage, not nearest sampling: thin stems such as
      // the E's vertical bar must survive the 16x24 -> 8x12 title font.
      for (int dy = 0; dy < 12; dy++) {
        const int y0 = dy * sourceH / 12;
        const int y1 = ((dy + 1) * sourceH - 1) / 12;
        for (int dx = 0; dx < 8; dx++) {
          const int x0 = dx * sourceW / 8;
          const int x1 = ((dx + 1) * sourceW - 1) / 8;
          int set = 0;
          for (int sy = y0; sy <= y1 && !set; sy++) {
            for (int sx = x0; sx <= x1; sx++) {
              if (glyph[sy * sourceBytes + sx / 8] & (0x80 >> (sx & 7))) {
                set = 1;
                break;
              }
            }
          }
          if (set) SDL_RenderDrawPoint(renderer, cx + dx, cy + dy);
        }
      }
    }
    cx += 8;
  }
  isDirty = 1;
}

void gfxToggleFullscreen(void) {
#ifdef DESKTOP_BUILD
  const Uint32 flags = SDL_GetWindowFlags(window);
  if (SDL_SetWindowFullscreen(window, flags & SDL_WINDOW_FULLSCREEN_DESKTOP
    ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP) == 0) {
    // Windows can invalidate render targets during this transition without
    // delivering a usable resize event until after the next present.
    gfxHandleRenderReset();
    int width = 0, height = 0;
    SDL_GetWindowSize(window, &width, &height);
    gfxHandleResize(width, height);
  }
#endif
}

#ifdef TOUCH_INPUT
static int buttonPressed[10] = {0};
#endif

static void createFontTexture(void) {
  if (!currentResolution || !currentResolution->data) return;

  int fontW = (currentResolution->charWidth + 7) / 8;  // Bytes per row
  const uint8_t* fontData = currentResolution->data;
  int charsPerRow = 95;
  int rows = 1;

#ifdef MIYOOPORTS_BUILD
  // The MMIYOO renderer rejects textures wider or taller than 640x480. A
  // single-row atlas is wider than that even for the smallest tracker font.
  charsPerRow = 640 / charW;
  if (charsPerRow < 1) return;
  rows = (95 + charsPerRow - 1) / charsPerRow;
  if (rows * charH > 480) return;
#endif

  const int atlasW = charW * charsPerRow;
  const int atlasH = charH * rows;
  fontTexture = SDL_CreateTexture(renderer, nativeTexturePixelFormat(),
    SDL_TEXTUREACCESS_STATIC, atlasW, atlasH);
  if (!fontTexture) {
    fprintf(stderr, "Could not create font texture: %s\n", SDL_GetError());
    return;
  }
  SDL_SetTextureBlendMode(fontTexture, SDL_BLENDMODE_BLEND);
  setTextureNearest(fontTexture);

  uint32_t* pixels = (uint32_t*)calloc((size_t)atlasW * atlasH, sizeof(uint32_t));
  SDL_PixelFormat* format = SDL_AllocFormat(nativeTexturePixelFormat());
  if (!pixels || !format) {
    free(pixels);
    if (format) SDL_FreeFormat(format);
    destroyRenderTarget(fontTexture);
    return;
  }
  const uint32_t white = SDL_MapRGBA(format, 255, 255, 255, 255);

  for (int ch = 0; ch < 95; ch++) {
    int charX = (ch % charsPerRow) * charW;
    int charY = (ch / charsPerRow) * charH;
    charRects[ch] = (SDL_Rect){charX, charY, charW, charH};

    for (int l = 0; l < charH; l++) {
      for (int c = 0; c < fontW; c++) {
        uint8_t fontByte = fontData[ch * fontW * charH + l * fontW + c];
        int bitsToDraw = (c == fontW - 1 && charW % 8 != 0) ? charW % 8 : 8;
        uint8_t mask = 0x80;

        for (int b = 0; b < bitsToDraw; b++) {
          if (fontByte & mask)
            pixels[(charY + l) * atlasW + charX + c * 8 + b] = white;
          mask >>= 1;
        }
      }
    }
  }
  if (SDL_UpdateTexture(fontTexture, NULL, pixels, atlasW * sizeof(uint32_t)) != 0) {
    fprintf(stderr, "Could not upload font texture: %s\n", SDL_GetError());
    destroyRenderTarget(fontTexture);
  }
  SDL_FreeFormat(format);
  free(pixels);
}

// Some PortMaster SDL2 builds omit haptic and sensor support (including
// TrimUI Brick's NextUI build), so SDL_INIT_EVERYTHING would fail.
#if defined(PORTMASTER_BUILD)
#define SDL_INIT_FLAGS (SDL_INIT_EVERYTHING & ~SDL_INIT_HAPTIC & ~SDL_INIT_SENSOR)
#elif defined(WEB_BUILD)
#define SDL_INIT_FLAGS (SDL_INIT_EVERYTHING & ~SDL_INIT_HAPTIC)
#elif defined(PS4_BUILD)
// The PS4 SDL2 port only implements video, audio and joystick input.
#define SDL_INIT_FLAGS (SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER)
#else
#define SDL_INIT_FLAGS (SDL_INIT_EVERYTHING)
#endif

int gfxSetup(int *screenWidth, int *screenHeight) {
  #ifdef ANDROID_BUILD
  SDL_SetHint(SDL_HINT_ORIENTATIONS,
    "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown");
  SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");
  SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE_PAUSEAUDIO, "0");
  #endif
  if (SDL_Init(SDL_INIT_FLAGS) != 0) {
    fprintf(stderr, "SDL2 Initialization Error: %s\n", SDL_GetError());
    return 1;
  }

  snprintf(printBuffer, PRINT_BUFFER_SIZE, "%s v%s (%s)", appTitle, appVersion, appBuild);

  // Desktop deliberately uses the tracker's native window size.  Do not
  // restore a DPI-scaled drawable size from a prior run as a window size.
#ifdef DESKTOP_BUILD
  screenW = 640;
  screenH = 480;
  if (screenWidth != NULL) *screenWidth = screenW;
  if (screenHeight != NULL) *screenHeight = screenH;
#else
  // Miyoo cards can move between 640x480 and 752x560 models, so ignore a
  // resolution saved on another device and query the display each time.
  bool detectDisplay = screenWidth == NULL || screenHeight == NULL ||
    *screenWidth == 0 || *screenHeight == 0;
#if defined(MIYOOPORTS_BUILD) || defined(SNDSTATION_BUILD)
  detectDisplay = true;
#endif
  if (detectDisplay) {
    #if defined(DESKTOP_BUILD) || defined(WEB_BUILD)
      // Desktop and the HTML canvas use the tracker's native size.
      screenW = 640;
      screenH = 480;
    #else
      // For other platforms, try to get display mode
      SDL_DisplayMode dm;
      if (SDL_GetDesktopDisplayMode(0, &dm) == 0) {
        screenW = dm.w;
        screenH = dm.h;
      } else {
        // Fallback to 640x480 if detection fails
        screenW = 640;
        screenH = 480;
      }
    #endif
    // Update the pointers if they're not NULL
    if (screenWidth != NULL) *screenWidth = screenW;
    if (screenHeight != NULL) *screenHeight = screenH;
  } else {
    screenW = *screenWidth;
    screenH = *screenHeight;
  }
#endif

  window = SDL_CreateWindow(printBuffer,
    SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
    screenW, screenH,
    SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI
#ifdef ANDROID_BUILD
    | SDL_WINDOW_RESIZABLE
#endif
#ifdef DESKTOP_BUILD
    | SDL_WINDOW_RESIZABLE
#endif
  );

  if (!window) {
    fprintf(stderr, "SDL2 Create Window Error: %s\n", SDL_GetError());
    SDL_Quit();
    return 1;
  }

  // Also covers older SDL2 builds without SDL_SetTextureScaleMode.
  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");

  // Prefer a VSync'd GPU renderer. The composition target below removes any
  // dependency on the platform retaining window-backbuffer contents.
#if defined(WEB_BUILD) || defined(_WIN32) || defined(PS4_BUILD)
  // SDL's Direct3D render targets can lose only part of their contents during
  // an ordinary live resize. The tracker is a fixed 640x480 canvas, so the
  // software renderer is fast enough and gives Windows a persistent frame.
  renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
#ifndef WEB_BUILD
  rendererUsesGpu = 0;
#endif
#else
#ifdef SNDSTATION_BUILD
  const char* requestedRenderer = SDL_GetHint(SDL_HINT_RENDER_DRIVER);
  if (requestedRenderer && strcmp(requestedRenderer, "software") == 0) {
    if (!createSoftwareRenderer()) {
      if (renderer) SDL_DestroyRenderer(renderer);
      renderer = NULL;
    }
  } else
#endif
  {
    renderer = SDL_CreateRenderer(window, -1,
      SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    rendererUsesGpu = renderer != NULL && SDL_RenderTargetSupported(renderer);
    if (!rendererUsesGpu && !createSoftwareRenderer()) renderer = NULL;
  }
#endif
  if (!renderer) {
    fprintf(stderr, "SDL2 Create Renderer Error: %s\n", SDL_GetError());
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }

  // Desktop and web keep the requested logical window size. SDL's drawable
  // size may be the physical monitor size with the software renderer.
  int drawableW, drawableH;
#if defined(DESKTOP_BUILD) || defined(WEB_BUILD)
  drawableW = screenW;
  drawableH = screenH;
#else
  SDL_GL_GetDrawableSize(window, &drawableW, &drawableH);
#endif
  if (drawableW <= 0 || drawableH <= 0) {
    SDL_GetWindowSize(window, &drawableW, &drawableH);
  }
  if (drawableW != screenW || drawableH != screenH) {
    screenW = drawableW;
    screenH = drawableH;
  }
#ifdef PS4_BUILD
  {
    // TVs crop the edges (overscan): keep the grid inside a safe area read
    // from /data/choochootracker/safe_area.txt (percent of the screen).
    const int percent = ps4SafeAreaPercent();
    const int gridW = (screenW * percent / 100) & ~1;
    const int gridH = (screenH * percent / 100) & ~1;
    ps4MarginX = (screenW - gridW) / 2;
    ps4MarginY = (screenH - gridH) / 2;
    screenW = gridW;
    screenH = gridH;
  }
#endif

#ifdef ANDROID_BUILD
  physicalW = screenW;
  physicalH = screenH;
  screenW = 640;
  screenH = 480;
#endif
#ifdef MIYOOPORTS_BUILD
  // Keep the tracker grid the same size on both Miyoo display generations.
  // SDL scales it to the window while preserving its 4:3 aspect ratio.
  screenW = 640;
  screenH = 480;
#endif
#ifdef SNDSTATION_BUILD
  if (SDL_GetRendererOutputSize(renderer, &sndOutputW, &sndOutputH) != 0 ||
      sndOutputW <= 0 || sndOutputH <= 0) {
    fprintf(stderr, "Cannot determine SNDStation display size: %s\n", SDL_GetError());
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }
  screenW = 640;
  screenH = 360;
#endif
  logicalW = screenW;
  logicalH = screenH;
#ifndef WEB_BUILD
  if (!createCompositionTexture()) {
    if (!createSoftwareRenderer() || !createCompositionTexture()) {
      fprintf(stderr, "SDL2 composition target error: %s\n", SDL_GetError());
      SDL_DestroyRenderer(renderer);
      SDL_DestroyWindow(window);
      SDL_Quit();
      return 1;
    }
  }
#endif
#ifdef ANDROID_BUILD
  useCompositionTarget();
#else
#ifdef WEB_BUILD
  SDL_RenderSetLogicalSize(renderer, logicalW, logicalH);
#endif
#endif

#ifdef WEB_BUILD
  // SDL's browser backend can report the physical screen size while the canvas
  // remains 640x480. Select the font against the canvas's fixed tracker grid.
  currentResolution = fontSelectResolution(fontGetCurrent(), 640, 480);
#else
  currentResolution = fontSelectResolution(fontGetCurrent(), cctDualPanelsSide() ? screenW / 2 : screenW, screenH);
#endif
  if (currentResolution) {
    charW = currentResolution->charWidth;
    charH = currentResolution->charHeight;
  } else {
    // Fallback
    charW = 12;
    charH = 16;
  }

  // Center the text window
  int textWindowW = TEXT_COLS * charW;
  int textWindowH = TEXT_ROWS * charH;
  offsetX = (screenW - textWindowW) / 2;
  if (cctDualPanelsSide()) offsetX = cctPanelOffsetX();
  fprintf(stderr, "[cct] panels=%d screen=%dx%d char=%dx%d offsetX=%d logical=%dx%d pOff=%d rExtra=%d\n", cctDualPanelsSide(), screenW, screenH, charW, charH, offsetX, logicalW, logicalH, cctPanelOffsetX(), cctRightExtraX());
#ifdef MOBILE_BUILD
  offsetY = 0;
#else
  offsetY = (screenH - textWindowH) / 2;
#endif

  createFontTexture();
#ifndef WEB_BUILD
  useCompositionTarget();
#endif
  isDirty = 1;

#ifdef TOUCH_INPUT
  // Setup virtual gamepad layout using window coordinates
  extern int vpadEnabled;
  extern SDL_Rect dpadUpRect, dpadDownRect, dpadLeftRect, dpadRightRect, dpadRect;
  extern SDL_Rect aButtonRect, bButtonRect, startButtonRect, selectButtonRect;
  extern SDL_Rect dpadRect;

  layoutVirtualPad();
#endif

  return 0;
}

void gfxCleanup(void) {
  destroyRenderTarget(titleTexture);
  destroyRenderTarget(backgroundTexture);
  destroyRenderTarget(fontTexture);
#ifndef WEB_BUILD
  destroyCompositionTexture();
#endif
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
}

void gfxSetFgColor(int rgb) {
  fgColor = rgb;
}

void gfxSetBgColor(int rgb) {
  bgColor = rgb;
}

static uint32_t blendBackgroundPixel(uint32_t pixel, int base, int intensity) {
  int r = pixel >> 16 & 255, g = pixel >> 8 & 255, b = pixel & 255;
  intensity = intensity < 0 ? 0 : intensity > 100 ? 100 : intensity;
  r = ((base >> 16 & 255) * (100 - intensity) + r * intensity) / 100;
  g = ((base >> 8 & 255) * (100 - intensity) + g * intensity) / 100;
  b = ((base & 255) * (100 - intensity) + b * intensity) / 100;
  return 0xff000000u | (uint32_t)(r << 16 | g << 8 | b);
}

static int uploadBackground(const uint32_t* pixels, int width, int height, int tile) {
  if (!pixels || width <= 0 || height <= 0) return 0;
  if (!backgroundTexture || width != backgroundTextureW || height != backgroundTextureH) {
    destroyRenderTarget(backgroundTexture);
    backgroundTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
      SDL_TEXTUREACCESS_STREAMING, width, height);
    if (!backgroundTexture) return 0;
    setTextureNearest(backgroundTexture);
    backgroundTextureW = width; backgroundTextureH = height;
  }
  if (SDL_UpdateTexture(backgroundTexture, NULL, pixels, width * (int)sizeof(uint32_t)) != 0) {
    destroyRenderTarget(backgroundTexture);
    backgroundTextureW = backgroundTextureH = 0;
    return 0;
  }
  backgroundTile = tile;
  isDirty = 1;
  return 1;
}

void gfxBackgroundSetBaseColor(int rgb) { backgroundBaseColor = rgb; }

void gfxBackgroundSetSolid(void) {
  destroyRenderTarget(backgroundTexture);
  backgroundTextureW = backgroundTextureH = backgroundTile = 0;
  isDirty = 1;
}

int gfxBackgroundLoadBMP(const char* path, int layout, int tint, int intensity) {
  SDL_Surface* loaded = loadBMP(path);
  if (!loaded) return 0;
  SDL_Surface* converted = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_ARGB8888, 0);
  SDL_FreeSurface(loaded);
  if (!converted) return 0;
  const int count = converted->w * converted->h;
  uint32_t* source = (uint32_t*)malloc((size_t)count * sizeof(uint32_t));
  if (!source) { SDL_FreeSurface(converted); return 0; }
  if (SDL_LockSurface(converted) != 0) { free(source); SDL_FreeSurface(converted); return 0; }
  for (int y = 0; y < converted->h; ++y)
    memcpy(source + y * converted->w, (uint8_t*)converted->pixels + y * converted->pitch,
      converted->w * sizeof(uint32_t));
  SDL_UnlockSurface(converted);
  const bool colorize = tint == (int)BackgroundTint::tinted ||
    (tint == (int)BackgroundTint::automatic && backgroundPixelsAreMonochrome(source, count));
  for (int i = 0; i < count; ++i)
    source[i] = colorize ? backgroundTintPixel(source[i], backgroundBaseColor, intensity)
                         : blendBackgroundPixel(source[i], backgroundBaseColor, intensity);
  int result = uploadBackground(source, converted->w, converted->h,
    layout == (int)BackgroundLayout::tile);
  free(source);
  SDL_FreeSurface(converted);
  return result;
}

void gfxBackgroundSetPixels(const uint32_t* pixels, int width, int height) {
  uploadBackground(pixels, width, height, 0);
}

void gfxSetCursorColor(int rgb) {
  cursorColor = rgb;
}

static bool cursorBrackets = false;

static void setColor(int rgb) {
  SDL_SetRenderDrawColor(renderer, (rgb & 0xff0000) >> 16, (rgb & 0xff00) >> 8, rgb & 0xff, 255);
}

static void drawBackgroundRect(const SDL_Rect& area) {
  if (!backgroundTexture) {
    setColor(backgroundBaseColor);
    SDL_RenderFillRect(renderer, &area);
    return;
  }
  SDL_RenderSetClipRect(renderer, &area);
  if (!backgroundTile) {
    SDL_Rect destination = {0, 0, logicalW, logicalH};
    SDL_RenderCopy(renderer, backgroundTexture, NULL, &destination);
  } else {
    for (int y = 0; y < logicalH; y += backgroundTextureH)
      for (int x = 0; x < logicalW; x += backgroundTextureW) {
        SDL_Rect destination = {x, y, backgroundTextureW, backgroundTextureH};
        SDL_RenderCopy(renderer, backgroundTexture, NULL, &destination);
      }
  }
  SDL_RenderSetClipRect(renderer, NULL);
}

///////////////////////////////////////////////////////////////////////////////
// Bracket cursor: four corner brackets around the focused field. When the
// cursor lands somewhere new (or the page was redrawn), the brackets briefly
// dim and recover so the eye can find them. Settings > Graphics > Cursor
// chooses between them and the classic line under the field.
//
// Where the tracker draws into its own canvas (compositionTexture), the
// brackets are not part of it: they are drawn over the canvas each time a
// frame is shown, a little outside the field, so they leave no marks on the
// cells around it. Painting over the field hides them until the screen draws
// the cursor again, just as it would erase them from the canvas. The Miyoo and
// web builds draw straight to the window, so there the brackets are drawn
// into the field's own cells.
#if !defined(WEB_BUILD) && !defined(MIYOOPORTS_BUILD)
#define CURSOR_OVERLAY 1
#endif

static constexpr uint32_t cursorPulseMs = 240;
static constexpr float cursorPulseDepth = 0.6f;  // dims to 40% at mid-pulse

static struct {
  SDL_Rect rect;          // Field area in render-target pixels
  uint32_t background;    // Field background when drawn, for dimming
  uint32_t movedAt;       // SDL_GetTicks() when it last moved
  bool shown;             // Brackets are still on screen
  bool pulsing;
  bool pageCleared;       // A full clear since the last cursor draw
} cursorState = {{0, 0, 0, 0}, 0, 0, false, false, true};

static uint32_t blendColor(uint32_t from, uint32_t to, float amount) {
  int r = (int)(((from >> 16) & 0xff) + ((int)((to >> 16) & 0xff) - (int)((from >> 16) & 0xff)) * amount);
  int g = (int)(((from >> 8) & 0xff) + ((int)((to >> 8) & 0xff) - (int)((from >> 8) & 0xff)) * amount);
  int b = (int)((from & 0xff) + ((int)(to & 0xff) - (int)(from & 0xff)) * amount);
  return (uint32_t)((r << 16) | (g << 8) | b);
}

static float cursorPulseLevel(void) {
  uint32_t elapsed = SDL_GetTicks() - cursorState.movedAt;
  if (elapsed >= cursorPulseMs) return 1.0f;
  return 1.0f - cursorPulseDepth * sinf(3.14159265f * elapsed / cursorPulseMs);
}

#ifdef ANDROID_BUILD
// Android shows the canvas scaled into this part of the window.
static SDL_Rect cursorWindowViewport = {0, 0, 0, 0};
#endif

static void drawCursorBrackets(uint32_t color) {
  const int thickness = 2;
#ifdef CURSOR_OVERLAY
  const int gap = 2;  // pixels between the field and the brackets
#else
  const int gap = 0;
#endif
  SDL_Rect r = cursorState.rect;
  r.x -= gap; r.y -= gap; r.w += 2 * gap; r.h += 2 * gap;
  const int armX = (charW / 3 >= 2 ? charW / 3 : 2) + 1;
  const int armY = (charH / 4 >= 2 ? charH / 4 : 2) + 1;
  const int right = r.x + r.w, bottom = r.y + r.h;
  SDL_Rect arms[8] = {
    {r.x, r.y, armX, thickness}, {r.x, r.y, thickness, armY},                                // top left
    {right - armX, r.y, armX, thickness}, {right - thickness, r.y, thickness, armY},          // top right
    {r.x, bottom - thickness, armX, thickness}, {r.x, bottom - armY, thickness, armY},        // bottom left
    {right - armX, bottom - thickness, armX, thickness}, {right - thickness, bottom - armY, thickness, armY},
  };
#ifdef ANDROID_BUILD
  const SDL_Rect& v = cursorWindowViewport;
  if (v.w > 0) {
    for (SDL_Rect& arm : arms) {
      const int x0 = v.x + arm.x * v.w / logicalW, x1 = v.x + (arm.x + arm.w) * v.w / logicalW;
      const int y0 = v.y + arm.y * v.h / logicalH, y1 = v.y + (arm.y + arm.h) * v.h / logicalH;
      arm = {x0, y0, x1 > x0 ? x1 - x0 : 1, y1 > y0 ? y1 - y0 : 1};
    }
  }
#endif
  setColor(color);
  SDL_RenderFillRects(renderer, arms, 8);
}

static uint32_t cursorBracketColor(void) {
  return cursorState.pulsing
    ? blendColor(cursorState.background, cursorColor, cursorPulseLevel()) : cursorColor;
}

// Something was drawn over this area: brackets inside it are gone.
static void cursorAreaPainted(const SDL_Rect& area) {
  if (cursorState.shown && SDL_HasIntersection(&area, &cursorState.rect)) cursorState.shown = false;
}

// Called once per frame before presenting: redraw a pulsing cursor.
static void animateCursor(void) {
  if (!cursorState.pulsing) return;
  if (!cursorState.shown) return;
  float level = cursorPulseLevel();
  if (level >= 1.0f) cursorState.pulsing = false;
#ifndef CURSOR_OVERLAY
  drawCursorBrackets(blendColor(cursorState.background, cursorColor, level));
#endif
  isDirty = 1;
}

#ifdef CURSOR_OVERLAY
// Called with the canvas copied to the window, before presenting.
static void drawCursorOverlay(void) {
  if (cursorBrackets && cursorState.shown) drawCursorBrackets(cursorBracketColor());
}
#endif

void gfxClear(void) {
  SDL_Rect area = {0, 0, logicalW, logicalH};
  if (bgColor == backgroundBaseColor) drawBackgroundRect(area);
  else { setColor(bgColor); SDL_RenderClear(renderer); }
  cursorState.shown = false;
  cursorState.pageCleared = true;
  invalidateCellCache();
  isDirty = 1;
}

void gfxPoint(int x, int y, uint32_t color) {
  setColor(color);
  SDL_RenderDrawPoint(renderer, x, y);
  invalidateCellCache();
  isDirty = 1;
}

void gfxClearRect(int x, int y, int w, int h) {
  SDL_Rect rect = { CHAR_X(x), CHAR_Y(y), w * charW, h * charH };
  if (bgColor == backgroundBaseColor) drawBackgroundRect(rect);
  else { setColor(bgColor); SDL_RenderFillRect(renderer, &rect); }
  cursorAreaPainted(rect);
  invalidateCellRect(x, y, w, h);
  isDirty = 1;
}

void gfxPrint(int x, int y, const char* text) {
  if (text == NULL) return;

  int cx = CHAR_X(x);
  int cy = CHAR_Y(y);
  int len = (int)strlen(text);

  bool colorSet = false;
  bool changed = false;

  for (int i = 0; i < len; i++) {
    uint8_t C = text[i];
    if (C == '\r' && text[i + 1] == '\n') {
      i++;
      cx = CHAR_X(x);
      cy += charH;
      if (cy >= offsetY + TEXT_ROWS * charH) {
        cy = CHAR_Y(y);
      }
      continue;
    }

    const int col = cctGridColFromPixelX(cx);
    const int row = (cy - offsetY) / charH;
    CachedCell* cached = row >= 0 && row < TEXT_ROWS && col >= 0 && col < TEXT_COLS * 2
      ? &cellCache[row][col] : NULL;
    // The canvas can be replaced or cleared outside individual cell draws
    // (resize, fullscreen and device reset). Always repaint requested text;
    // a cache hit cannot prove that the destination pixels still exist.
    const bool same = false;
    if (!same) {
      SDL_Rect bgRect = {cx, cy, charW, charH};
      if (bgColor == backgroundBaseColor) drawBackgroundRect(bgRect);
      else { setColor(bgColor); SDL_RenderFillRect(renderer, &bgRect); }
      cursorAreaPainted(bgRect);

      if (C >= 32 && C <= 126) {
        if (!colorSet) {
          SDL_SetTextureColorMod(fontTexture, (fgColor >> 16) & 0xFF,
            (fgColor >> 8) & 0xFF, fgColor & 0xFF);
          colorSet = true;
        }
        SDL_RenderCopy(renderer, fontTexture, &charRects[C - 32], &bgRect);
      }
      if (cached) *cached = {fgColor, bgColor, C, true};
      changed = true;
    }

    cx += charW;
    if (cx >= CHAR_X(cctEffCols())) {
      cx = CHAR_X(x);
      cy += charH;
    }
  }
  isDirty |= changed;
}

void gfxPrintf(int x, int y, const char* format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(printBuffer, PRINT_BUFFER_SIZE, format, args);
  va_end(args);
  gfxPrint(x, y, printBuffer);
}

void gfxSetCursorBrackets(int brackets) {
  cursorBrackets = brackets != 0;
  // A line cursor leaves nothing for the pulse to redraw.
  cursorState.shown = false;
  cursorState.pulsing = false;
  cursorState.pageCleared = true;
}

static int lastCursorX, lastCursorY, lastCursorW;

void gfxGetCursor(int* x, int* y, int* w) {
  *x = lastCursorX;
  *y = lastCursorY;
  *w = lastCursorW;
}

void gfxCursor(int x, int y, int w) {
  lastCursorX = x;
  lastCursorY = y;
  lastCursorW = w;
  if (w <= 0) return;
  if (!cursorBrackets) {
    SDL_Rect line = { CHAR_X(x), CHAR_Y(y) + charH - 1, w * charW, 1 };
    setColor(cursorColor);
    SDL_RenderFillRect(renderer, &line);
    invalidateCellRect(x, y, w, 1);
    isDirty = 1;
    return;
  }
  SDL_Rect rect = { CHAR_X(x), CHAR_Y(y), w * charW, charH };
  const bool moved = cursorState.pageCleared || !SDL_RectEquals(&rect, &cursorState.rect);
  cursorState.rect = rect;
  cursorState.background = bgColor;
  cursorState.shown = true;
  cursorState.pageCleared = false;
  if (moved) {
    cursorState.movedAt = SDL_GetTicks();
    cursorState.pulsing = true;
  }
#ifndef CURSOR_OVERLAY
  drawCursorBrackets(cursorBracketColor());
#endif
  isDirty = 1;
}

void gfxRect(int x, int y, int w, int h) {
  int cx = CHAR_X(x);
  int cy = CHAR_Y(y);
  int cw = w * charW;
  int ch = h * charH;
  setColor(fgColor);

  SDL_Rect rects[4] = {
    {cx, cy, cw, 1},           // top
    {cx, cy + ch - 1, cw, 1}, // bottom
    {cx, cy, 1, ch},          // left
    {cx + cw - 1, cy, 1, ch}  // right
  };
  SDL_RenderFillRects(renderer, rects, 4);
  invalidateCellRect(x, y, w, h);
  isDirty = 1;
}

void gfxUpdateScreen(void) {
#ifdef ANDROID_BUILD
  // Android can rotate the native surface without delivering a window event.
  int windowW = 0;
  int windowH = 0;
  getAndroidSurfaceSize(&windowW, &windowH);
  if (windowW > 0 && windowH > 0 &&
      (windowW != physicalW || windowH != physicalH)) {
    gfxHandleResize(windowW, windowH);
  }
  // SDL can report the new dimensions before Android has attached the new
  // surface. Presenting in that short window crashes inside SDL_RenderPresent.
  if (resizePresentDelay > 0) {
    resizePresentDelay--;
    isDirty = 1;
    return;
  }
#endif
  animateCursor();
  if (isDirty) {
#ifndef WEB_BUILD
#ifdef MIYOOPORTS_BUILD
    // Rendering already happened on the MMIYOO window framebuffer; copying
    // through a texture here corrupts alpha bitmap previews on this backend.
    SDL_RenderPresent(renderer);
    useCompositionTarget();
#else
#ifdef ANDROID_BUILD
    useWindowPixels();
#elif defined(SNDSTATION_BUILD)
    selectRenderTarget(sndPresentationTexture);
#else
    selectRenderTarget(NULL);
#ifndef PS4_BUILD
    SDL_RenderSetLogicalSize(renderer, logicalW, logicalH);
#endif
#endif
    setColor(bgColor);
    SDL_RenderClear(renderer);
#ifdef ANDROID_BUILD
    SDL_Rect viewport = getTrackerViewport();
    SDL_RenderCopy(renderer, compositionTexture, NULL, &viewport);
    cursorWindowViewport = viewport;
    drawCursorOverlay();
#else
#ifdef PS4_BUILD
    SDL_Rect safeArea = {ps4MarginX, ps4MarginY, logicalW, logicalH};
    SDL_RenderSetViewport(renderer, &safeArea);
#endif
    SDL_Rect destination = {0, 0, logicalW, logicalH};
    SDL_RenderCopy(renderer, compositionTexture, NULL, &destination);
    drawCursorOverlay();
#endif
    gfxDrawHUD();
#ifdef SNDSTATION_BUILD
    bool softwareRotated = false;
    if (sndRotatedTexture && !sndRotationFailed) {
      void* pixels = NULL;
      int pitch = 0;
      if (SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_RGBA8888,
                               sndRotationPixels, logicalW * sizeof(uint32_t)) == 0 &&
          SDL_LockTexture(sndRotatedTexture, NULL, &pixels, &pitch) == 0) {
        sndstationRotatePixels(sndRotationPixels, logicalW, logicalH, pixels, pitch);
        SDL_UnlockTexture(sndRotatedTexture);
        softwareRotated = true;
      } else {
        fprintf(stderr, "Cannot rotate SNDStation software frame: %s\n", SDL_GetError());
        sndRotationFailed = true;
      }
    }
    selectRenderTarget(NULL);
    setColor(bgColor);
    SDL_RenderClear(renderer);
    const SNDStationDisplay display = sndstationDisplay(sndOutputW, sndOutputH, logicalW, logicalH);
    const int result = softwareRotated
      ? SDL_RenderCopy(renderer, sndRotatedTexture, NULL, &display.bounds)
      : SDL_RenderCopyEx(renderer, sndPresentationTexture, NULL, &display.destination,
                         display.rotated ? -90.0 : 0.0, NULL, SDL_FLIP_NONE);
    if (result != 0) {
      fprintf(stderr, "Cannot present SNDStation frame: %s\n", SDL_GetError());
    }
#endif
    SDL_RenderPresent(renderer);
    useCompositionTarget();
#endif
#else
    gfxDrawHUD();
    SDL_RenderPresent(renderer);
#endif
  }
  isDirty = 0;
}

void gfxDrawCharBitmap(uint8_t* bitmap, int col, int row) {
  int cx = CHAR_X(col);
  int cy = CHAR_Y(row);
  SDL_Rect area = {cx, cy, charW, charH};
  cursorAreaPainted(area);

  if (bgColor == backgroundBaseColor) {
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    for (int y = 0; y < charH; y++) for (int x = 0; x < charW; x++) {
      uint8_t alpha = bitmap[y * charW + x];
      if (!alpha) continue;
      SDL_SetRenderDrawColor(renderer, (fgColor >> 16) & 255, (fgColor >> 8) & 255,
        fgColor & 255, alpha);
      SDL_RenderDrawPoint(renderer, cx + x, cy + y);
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    isDirty = 1;
    return;
  }

  uint8_t fgR = (fgColor >> 16) & 0xFF;
  uint8_t fgG = (fgColor >> 8) & 0xFF;
  uint8_t fgB = fgColor & 0xFF;
  uint8_t bgR = (bgColor >> 16) & 0xFF;
  uint8_t bgG = (bgColor >> 8) & 0xFF;
  uint8_t bgB = bgColor & 0xFF;

  for (int y = 0; y < charH; y++) {
    for (int x = 0; x < charW; x++) {
      uint8_t alpha = bitmap[y * charW + x];
      uint8_t r = bgR + ((fgR - bgR) * alpha) / 255;
      uint8_t g = bgG + ((fgG - bgG) * alpha) / 255;
      uint8_t b = bgB + ((fgB - bgB) * alpha) / 255;
      SDL_SetRenderDrawColor(renderer, r, g, b, 255);
      SDL_RenderDrawPoint(renderer, cx + x, cy + y);
    }
  }
  isDirty = 1;
}

Bitmap* gfxBitmapCreate(int widthChars, int heightChars) {
  Bitmap* bitmap = (Bitmap*)malloc(sizeof(Bitmap));
  if (!bitmap) return NULL;

  bitmap->widthChars = widthChars;
  bitmap->heightChars = heightChars;
  bitmap->widthPixels = widthChars * charW;
  bitmap->heightPixels = heightChars * charH;

  // Allocate and zero the pixel data
  int dataSize = bitmap->widthPixels * bitmap->heightPixels;
  bitmap->data = (uint8_t*)malloc(dataSize);
  if (!bitmap->data) {
    free(bitmap);
    return NULL;
  }
  memset(bitmap->data, 0, dataSize);

  // Create SDL texture for hardware-accelerated rendering
  SDL_Texture* texture = SDL_CreateTexture(
    renderer,
    nativeTexturePixelFormat(),
    SDL_TEXTUREACCESS_STREAMING,
    bitmap->widthPixels,
    bitmap->heightPixels
  );
  BitmapTexture* uploaded = texture ? (BitmapTexture*)malloc(sizeof(BitmapTexture)) : NULL;
  if (texture && uploaded) {
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    setTextureNearest(texture);
    *uploaded = {texture, 0, true};
  } else if (texture) {
    SDL_DestroyTexture(texture);
  }
  bitmap->userdata = uploaded;

  return bitmap;
}

void gfxBitmapClear(Bitmap* bitmap) {
  if (!bitmap) return;
  memset(bitmap->data, 0, bitmap->widthPixels * bitmap->heightPixels);
  BitmapTexture* uploaded = (BitmapTexture*)bitmap->userdata;
  if (uploaded) uploaded->dirty = true;
}

void gfxBitmapFree(Bitmap* bitmap) {
  if (!bitmap) return;

  if (bitmap->userdata) {
    BitmapTexture* uploaded = (BitmapTexture*)bitmap->userdata;
    SDL_DestroyTexture(uploaded->texture);
    free(uploaded);
  }
  if (bitmap->data) {
    free(bitmap->data);
  }
  free(bitmap);
}

void gfxDrawBitmap(Bitmap* bitmap, int col, int row) {
  if (!bitmap || !bitmap->data) return;
  SDL_Rect paintedArea = {CHAR_X(col), CHAR_Y(row), bitmap->widthPixels, bitmap->heightPixels};
  cursorAreaPainted(paintedArea);
  invalidateCellRect(col, row, bitmap->widthChars, bitmap->heightChars);

  BitmapTexture* uploaded = (BitmapTexture*)bitmap->userdata;
  if (!uploaded || !uploaded->texture) return;
  SDL_Texture* texture = uploaded->texture;

  // Extract color components
  uint8_t fgR = (fgColor >> 16) & 0xFF;
  uint8_t fgG = (fgColor >> 8) & 0xFF;
  uint8_t fgB = fgColor & 0xFF;

  // Lock texture and update pixels
  void* pixels;
  int pitch;
#ifdef CCT_GFX_REFERENCE_PATH
  const bool upload = true;
#else
  const bool upload = uploaded->dirty || uploaded->color != fgColor;
#endif
  if (upload && SDL_LockTexture(texture, NULL, &pixels, &pitch) == 0) {
    uint32_t* pixelData = (uint32_t*)pixels;

    for (int y = 0; y < bitmap->heightPixels; y++) {
      for (int x = 0; x < bitmap->widthPixels; x++) {
        uint8_t alpha = bitmap->data[y * bitmap->widthPixels + x];
#ifdef MIYOOPORTS_BUILD
        pixelData[y * (pitch / 4) + x] = ((uint32_t)alpha << 24) |
          ((uint32_t)fgR << 16) | ((uint32_t)fgG << 8) | fgB;
#else
        pixelData[y * (pitch / 4) + x] = (fgR << 24) | (fgG << 16) | (fgB << 8) | alpha;
#endif
      }
    }

    SDL_UnlockTexture(texture);
    uploaded->dirty = false;
    uploaded->color = fgColor;
  }

  // Draw the texture at the specified character position
  SDL_Rect destRect = {
    CHAR_X(col),
    CHAR_Y(row),
    bitmap->widthPixels,
    bitmap->heightPixels
  };

  SDL_RenderCopy(renderer, texture, NULL, &destRect);
  isDirty = 1;
}

int gfxGetCharWidth(void) {
  return charW;
}

int gfxGetCharHeight(void) {
  return charH;
}

void gfxReloadFont(void) {
  invalidateCellCache();
  destroyRenderTarget(fontTexture);

  currentResolution = fontSelectResolution(fontGetCurrent(), cctDualPanelsSide() ? screenW / 2 : screenW, screenH);
  if (currentResolution) {
    charW = currentResolution->charWidth;
    charH = currentResolution->charHeight;
  }

  int textWindowW = TEXT_COLS * charW;
  int textWindowH = TEXT_ROWS * charH;
  offsetX = (screenW - textWindowW) / 2;
  if (cctDualPanelsSide()) offsetX = cctPanelOffsetX();
  fprintf(stderr, "[cct] panels=%d screen=%dx%d char=%dx%d offsetX=%d logical=%dx%d pOff=%d rExtra=%d\n", cctDualPanelsSide(), screenW, screenH, charW, charH, offsetX, logicalW, logicalH, cctPanelOffsetX(), cctRightExtraX());
#ifdef MOBILE_BUILD
  offsetY = 0;
#else
  offsetY = (screenH - textWindowH) / 2;
#endif

  createFontTexture();
#ifndef WEB_BUILD
  useCompositionTarget();
#endif
  isDirty = 1;
}

void gfxHandleResize(int width, int height) {
  if (!window || !renderer) return;
#ifdef ANDROID_BUILD
  getAndroidSurfaceSize(&width, &height);
#endif
  if (width <= 0 || height <= 0) {
    if (SDL_GetRendererOutputSize(renderer, &width, &height) != 0 || width <= 0 || height <= 0) return;
  }
#ifdef ANDROID_BUILD
  if (width == physicalW && height == physicalH) return;
  physicalW = width;
  physicalH = height;
  resizePresentDelay = 2;
  screenW = 640;
  screenH = 480;
#elif defined(SNDSTATION_BUILD)
  sndOutputW = width;
  sndOutputH = height;
  screenW = 640;
  screenH = 360;
#elif defined(DESKTOP_BUILD) || defined(MIYOOPORTS_BUILD)
  // Desktop windows resize the presentation only. The tracker itself remains
  // a 640x480 canvas, avoiding font/layout changes during a live resize.
  screenW = 640;
  screenH = 480;
#else
  screenW = width;
  screenH = height;
#endif
  logicalW = screenW;
  logicalH = screenH;
#ifdef WEB_BUILD
  SDL_RenderSetLogicalSize(renderer, logicalW, logicalH);
#endif
#ifndef WEB_BUILD
  // Windows invalidates target contents during ordinary live resizes too.
  // Recreate the fixed canvas, then let the resize event's full redraw fill it.
  destroyCompositionTexture();
  if (!createCompositionTexture()) return;
#endif
  gfxReloadFont();
#ifdef TOUCH_INPUT
  layoutVirtualPad();
#endif
  isDirty = 1;
}

void gfxHandleRenderReset(void) {
#ifndef WEB_BUILD
  if (!renderer) return;
  destroyRenderTarget(titleTexture);
  destroyRenderTarget(backgroundTexture);
  backgroundTextureW = backgroundTextureH = 0;
  titleLogicalSizeActive = 0;
  destroyRenderTarget(fontTexture);
  destroyCompositionTexture();
  if (createCompositionTexture()) {
    gfxReloadFont();
    backgroundApplySettings();
  }
#endif
  isDirty = 1;
}

const char* gfxGetRendererType(void) {
#ifndef WEB_BUILD
  return rendererUsesGpu ? "GPU" : "Software";
#else
  return "Software";
#endif
}

void gfxGetPhysicalSize(int* width, int* height) {
  int outputW = 0;
  int outputH = 0;
#ifdef ANDROID_BUILD
  if (renderer) getAndroidSurfaceSize(&outputW, &outputH);
  if (outputW <= 0) outputW = physicalW;
  if (outputH <= 0) outputH = physicalH;
#elif defined(SNDSTATION_BUILD)
  outputW = sndOutputW;
  outputH = sndOutputH;
#else
  if (renderer) SDL_GetRendererOutputSize(renderer, &outputW, &outputH);
  if (outputW <= 0) outputW = screenW;
  if (outputH <= 0) outputH = screenH;
#endif
  if (width) *width = outputW;
  if (height) *height = outputH;
}

#ifdef SNDSTATION_BUILD
void gfxMapSNDStationInput(int* x, int* y) {
  const SNDStationDisplay display = sndstationDisplay(sndOutputW, sndOutputH, logicalW, logicalH);
  sndstationMapInput(display, logicalW, logicalH, x, y);
}
#endif

int gfxGetTouchGridPosition(int physicalX, int physicalY, int* col, int* row) {
  int logicalX = physicalX;
  int logicalY = physicalY;
#ifdef ANDROID_BUILD
  SDL_Rect viewport = getTrackerViewport();
  if (physicalX < viewport.x || physicalY < viewport.y ||
      physicalX >= viewport.x + viewport.w || physicalY >= viewport.y + viewport.h) return 0;
  logicalX = (physicalX - viewport.x) * logicalW / viewport.w;
  logicalY = (physicalY - viewport.y) * logicalH / viewport.h;
#elif defined(WEB_BUILD)
  // SDL can report browser pointer positions in HiDPI backing-store pixels.
  // Convert back into the fixed tracker logical coordinate system before hit testing.
  int outputW = 0, outputH = 0;
  if (renderer) SDL_GetRendererOutputSize(renderer, &outputW, &outputH);
  if (outputW > 0 && outputH > 0) {
    logicalX = physicalX * logicalW / outputW;
    logicalY = physicalY * logicalH / outputH;
  }
#endif
  if (!charW || !charH || logicalX < offsetX || logicalY < offsetY) return 0;
  int gridX = cctGridColFromPixelX(logicalX);
  if (cctDualPanelsSide() && screenW > 0 && logicalX < screenW / 2 && gridX >= cctEffCols()) return 0;
  if (cctDualPanelsSide() && screenW > 0 && logicalX >= screenW / 2 && logicalX < screenW / 2 + offsetX) return 0;
  int gridY = (logicalY - offsetY) / charH;
  if (gridX < 0 || gridX >= cctEffCols() || gridY < 0 || gridY >= TEXT_ROWS * (cctDualPanelsSide() ? 2 : 1)) return 0;
  if (col) *col = gridX;
  if (row) *row = gridY;
  return 1;
}

#ifdef TOUCH_INPUT
static void drawFilledCircle(int cx, int cy, int radius, int color, int alpha) {
#if SDL_VERSION_ATLEAST(2, 0, 18)
  constexpr int segments = 48;
  SDL_Vertex vertices[segments + 2];
  int indices[segments * 3];
  const SDL_Color drawColor = {(Uint8)(color >> 16), (Uint8)(color >> 8), (Uint8)color, (Uint8)alpha};
  vertices[0] = {{(float)cx, (float)cy}, drawColor, {0.0f, 0.0f}};
  for (int i = 0; i <= segments; ++i) {
    const float angle = 6.283185307f * i / segments;
    vertices[i + 1] = {{cx + cosf(angle) * radius, cy + sinf(angle) * radius}, drawColor, {0.0f, 0.0f}};
    if (i < segments) {
      indices[i * 3] = 0;
      indices[i * 3 + 1] = i + 1;
      indices[i * 3 + 2] = i + 2;
    }
  }
  SDL_RenderGeometry(renderer, NULL, vertices, segments + 2, indices, segments * 3);
#else
  SDL_SetRenderDrawColor(renderer, (color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff, alpha);
  for (int y = -radius; y <= radius; ++y) {
    int half = (int)sqrtf((float)(radius * radius - y * y));
    SDL_Rect line = {cx - half, cy + y, half * 2 + 1, 1};
    SDL_RenderFillRect(renderer, &line);
  }
#endif
}

#ifdef ANDROID_BUILD
static void drawCircleOutline(int cx, int cy, int radius, int color) {
  SDL_SetRenderDrawColor(renderer, (color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff, 255);
  constexpr int segments = 48;
  int previousX = cx + radius;
  int previousY = cy;
  for (int i = 1; i <= segments; ++i) {
    const float angle = 6.283185307f * i / segments;
    const int x = cx + (int)(cosf(angle) * radius);
    const int y = cy + (int)(sinf(angle) * radius);
    SDL_RenderDrawLine(renderer, previousX, previousY, x, y);
    previousX = x;
    previousY = y;
  }
}

static void drawFilledTriangle(SDL_Point a, SDL_Point b, SDL_Point c, int color) {
  const SDL_Color drawColor = {(Uint8)(color >> 16), (Uint8)(color >> 8), (Uint8)color, 255};
  const SDL_Vertex vertices[3] = {
    {{(float)a.x, (float)a.y}, drawColor, {0.0f, 0.0f}},
    {{(float)b.x, (float)b.y}, drawColor, {0.0f, 0.0f}},
    {{(float)c.x, (float)c.y}, drawColor, {0.0f, 0.0f}},
  };
  SDL_RenderGeometry(renderer, NULL, vertices, 3, NULL, 0);
}

static int tintColor(int background, int foreground) {
  return (((((background >> 16) & 0xff) * 3 + ((foreground >> 16) & 0xff)) / 4) << 16) |
    (((((background >> 8) & 0xff) * 3 + ((foreground >> 8) & 0xff)) / 4) << 8) |
    ((((background & 0xff) * 3 + (foreground & 0xff)) / 4));
}
#endif

static void drawIcon(const uint8_t* iconData, int centerX, int y, int scale, int color) {
  if (!iconData) return;
  SDL_SetRenderDrawColor(renderer, (color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff, 255);
  const int iconW = ICON_WIDTH * scale;
  const int iconX = centerX - iconW / 2;
  for (int py = 0; py < ICON_HEIGHT; ++py) for (int px = 0; px < ICON_WIDTH; ++px) {
    if (!(iconData[py * ICON_BYTES_PER_ROW + px / 8] & (1 << (7 - px % 8)))) continue;
    SDL_Rect pixel = {iconX + px * scale, y + py * scale, scale, scale};
    SDL_RenderFillRect(renderer, &pixel);
  }
}

static void drawTrackerLabel(const char* text, int centerX, int y, int color) {
  if (!text || !fontTexture || !currentResolution) return;
  const int width = (int)strlen(text) * charW;
  SDL_SetTextureColorMod(fontTexture, (color >> 16) & 0xff,
    (color >> 8) & 0xff, color & 0xff);
  for (int i = 0; text[i]; ++i) {
    const uint8_t c = text[i];
    if (c < 32 || c > 126) continue;
    SDL_Rect dst = {centerX - width / 2 + i * charW, y, charW, charH};
    SDL_RenderCopy(renderer, fontTexture, &charRects[c - 32], &dst);
  }
}

static void drawButton(SDL_Rect* rect, const uint8_t* iconData, int btnIndex) {
  const ColorScheme& colors = appSettings.colorScheme;
  int color = colors.textInfo;       // D-pad
  if (btnIndex == 4) color = colors.textValue; // A / EDIT
  if (btnIndex == 5) color = colors.textTitles; // B / OPT
  if (btnIndex >= 6) color = colors.selection; // SELECT / START
  if (btnIndex == 8) color = colors.textValue; // REC
  if (btnIndex == 9) color = colors.textTitles; // DEL
#ifdef ANDROID_BUILD
  // Use three theme accents: edit, modifier, then transport/navigation.
  if (btnIndex == 4) color = colors.warning; // A / EDIT
  if (btnIndex == 5) color = colors.cursor; // B / OPT
  if (btnIndex == 6 || btnIndex == 7) color = colors.textInfo;
  const int fill = tintColor(colors.background, color);
  const int labelColor = buttonPressed[btnIndex] ? colors.background : color;
  const int cx = rect->x + rect->w / 2;
  const int cy = rect->y + rect->h / 2;
  if (btnIndex == 4 || btnIndex == 5) {
    const int radius = rect->w / 2;
    drawFilledCircle(cx, cy, radius, buttonPressed[btnIndex] ? color : fill, 255);
    drawCircleOutline(cx, cy, radius, color);
  } else {
    const int face = buttonPressed[btnIndex] ? color : fill;
    SDL_SetRenderDrawColor(renderer, (face >> 16) & 0xff, (face >> 8) & 0xff, face & 0xff, 255);
    SDL_RenderFillRect(renderer, rect);
    SDL_SetRenderDrawColor(renderer, (color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff, 255);
    SDL_RenderDrawRect(renderer, rect);
  }
  if (btnIndex == 4) {
    drawTrackerLabel("A", cx, cy - charH - 2, labelColor);
    drawTrackerLabel("EDIT", cx, cy + 2, labelColor);
  } else if (btnIndex == 5) {
    drawTrackerLabel("B", cx, cy - charH - 2, labelColor);
    drawTrackerLabel("OPT", cx, cy + 2, labelColor);
  } else if (btnIndex == 6) {
    drawTrackerLabel("START", cx, cy - charH - 2, labelColor);
    drawTrackerLabel("PLAY", cx, cy + 2, labelColor);
  } else if (btnIndex == 7) {
    drawTrackerLabel("SELECT", cx, cy - charH - 2, labelColor);
    drawTrackerLabel("SHIFT", cx, cy + 2, labelColor);
  } else {
    const int scale = 3;
    drawIcon(iconData, cx, cy - ICON_HEIGHT * scale / 2, scale, labelColor);
  }
  return;
#endif
  uint8_t r = (color >> 16) & 0xff;
  uint8_t g = (color >> 8) & 0xff;
  uint8_t b = color & 0xff;
  if (buttonPressed[btnIndex]) { r = (uint8_t)(r * 0.68f); g = (uint8_t)(g * 0.68f); b = (uint8_t)(b * 0.68f); }
  SDL_SetRenderDrawColor(renderer, r, g, b, 245);
  SDL_RenderFillRect(renderer, rect);
  SDL_SetRenderDrawColor(renderer, (colors.background >> 16) & 0xff,
    (colors.background >> 8) & 0xff, colors.background & 0xff, 255);
  SDL_RenderDrawRect(renderer, rect);

  if (iconData) {
    int iconScale = rect->w / (ICON_WIDTH * 3);
    if (iconScale < 2) iconScale = 2;
    if (iconScale > 4) iconScale = 4;
    int iconW = ICON_WIDTH * iconScale;
    int iconH = ICON_HEIGHT * iconScale;
    int iconX = rect->x + (rect->w - iconW) / 2;
    int iconY = rect->y + (rect->h - iconH) / 2;
    const int labelColor = btnIndex >= 4 ? colors.background : colors.textDefault;
    SDL_SetRenderDrawColor(renderer, (labelColor >> 16) & 0xff,
      (labelColor >> 8) & 0xff, labelColor & 0xff, 255);
    for (int y = 0; y < ICON_HEIGHT; y++) {
      for (int x = 0; x < ICON_WIDTH; x++) {
        int byteIndex = y * ICON_BYTES_PER_ROW + x / 8;
        int bitIndex = 7 - (x % 8);
        if (iconData[byteIndex] & (1 << bitIndex)) {
          SDL_Rect pixel = { iconX + x * iconScale, iconY + y * iconScale,
            iconScale, iconScale };
          SDL_RenderFillRect(renderer, &pixel);
        }
      }
    }
  }
}

static void drawDpad(void) {
  extern SDL_Rect dpadUpRect, dpadDownRect, dpadLeftRect, dpadRightRect;
  const ColorScheme& colors = appSettings.colorScheme;
  const int base = colors.textInfo;
#ifdef ANDROID_BUILD
  extern SDL_Rect dpadRect;
  const int fill = tintColor(colors.background, base);
  SDL_SetRenderDrawColor(renderer, (fill >> 16) & 0xff, (fill >> 8) & 0xff, fill & 0xff, 255);
  SDL_RenderFillRect(renderer, &dpadRect);
  SDL_SetRenderDrawColor(renderer, (base >> 16) & 0xff, (base >> 8) & 0xff, base & 0xff, 255);
  SDL_RenderDrawRect(renderer, &dpadRect);
  SDL_RenderDrawLine(renderer, dpadRect.x, dpadRect.y, dpadRect.x + dpadRect.w - 1, dpadRect.y + dpadRect.h - 1);
  SDL_RenderDrawLine(renderer, dpadRect.x + dpadRect.w - 1, dpadRect.y, dpadRect.x, dpadRect.y + dpadRect.h - 1);
  SDL_Rect* androidParts[] = {&dpadUpRect, &dpadDownRect, &dpadLeftRect, &dpadRightRect};
  const uint8_t* androidIcons[] = {icon_arrow_up, icon_arrow_down, icon_arrow_left, icon_arrow_right};
  for (int i = 0; i < 4; ++i) {
    const int cx = androidParts[i]->x + androidParts[i]->w / 2;
    const int cy = androidParts[i]->y + androidParts[i]->h / 2;
    if (buttonPressed[i]) {
      const SDL_Point center = {dpadRect.x + dpadRect.w / 2, dpadRect.y + dpadRect.h / 2};
      if (i == 0) drawFilledTriangle({dpadRect.x, dpadRect.y}, {dpadRect.x + dpadRect.w, dpadRect.y}, center, base);
      if (i == 1) drawFilledTriangle({dpadRect.x, dpadRect.y + dpadRect.h}, {dpadRect.x + dpadRect.w, dpadRect.y + dpadRect.h}, center, base);
      if (i == 2) drawFilledTriangle({dpadRect.x, dpadRect.y}, {dpadRect.x, dpadRect.y + dpadRect.h}, center, base);
      if (i == 3) drawFilledTriangle({dpadRect.x + dpadRect.w, dpadRect.y}, {dpadRect.x + dpadRect.w, dpadRect.y + dpadRect.h}, center, base);
    }
    drawIcon(androidIcons[i], cx, cy - 8, 2, buttonPressed[i] ? colors.background : colors.textDefault);
  }
  return;
#endif
  const int shadow = ((base >> 17) & 0x7f) << 16 | ((base >> 9) & 0x7f) << 8 | ((base >> 1) & 0x7f);
  extern SDL_Rect dpadRect;
  int radius = dpadRect.w / 2;
  int cx = dpadRect.x + radius, cy = dpadRect.y + radius;
  drawFilledCircle(cx + 4, cy + 5, radius, shadow, 255);
  drawFilledCircle(cx, cy, radius, base, 255);
  drawFilledCircle(cx, cy, radius / 4, shadow, 255);
  SDL_Rect* parts[] = {&dpadUpRect, &dpadDownRect, &dpadLeftRect, &dpadRightRect};
  const uint8_t* icons[] = {icon_arrow_up, icon_arrow_down, icon_arrow_left, icon_arrow_right};
  for (int i = 0; i < 4; ++i) {
    if (buttonPressed[i]) {
      drawFilledCircle(parts[i]->x + parts[i]->w / 2, parts[i]->y + parts[i]->h / 2,
        parts[i]->w / 3, shadow, 255);
    }
    int scale = parts[i]->w / (ICON_WIDTH * 3);
    if (scale < 2) scale = 2;
    if (scale > 4) scale = 4;
    int x = parts[i]->x + (parts[i]->w - ICON_WIDTH * scale) / 2;
    int y = parts[i]->y + (parts[i]->h - ICON_HEIGHT * scale) / 2;
    SDL_SetRenderDrawColor(renderer, (colors.textDefault >> 16) & 0xff,
      (colors.textDefault >> 8) & 0xff, colors.textDefault & 0xff, 255);
    for (int py = 0; py < ICON_HEIGHT; ++py) for (int px = 0; px < ICON_WIDTH; ++px) {
      if (!(icons[i][py * ICON_BYTES_PER_ROW + px / 8] & (1 << (7 - px % 8)))) continue;
      SDL_Rect pixel = {x + px * scale, y + py * scale, scale, scale};
      SDL_RenderFillRect(renderer, &pixel);
    }
  }
}

#ifdef ANDROID_BUILD
static void drawStick(SDL_Rect* rect, int axis) {
  const ColorScheme& colors = appSettings.colorScheme;
  int r = rect->w / 2;
  int cx = rect->x + r, cy = rect->y + r;
  // Opaque redraw clears the previous knob position during playback redraws.
  drawFilledCircle(cx, cy, r, tintColor(colors.background, colors.selection), 255);
  drawCircleOutline(cx, cy, r, colors.selection);
  extern float vpadStickAxes[4];
  int knob = r / 3;
  int knobX = cx + (int)(vpadStickAxes[axis + 1] * (r - knob));
  int knobY = cy - (int)(vpadStickAxes[axis] * (r - knob));
  drawFilledCircle(knobX, knobY, knob, tintColor(colors.background, colors.textDefault), 255);
  drawCircleOutline(knobX, knobY, knob, colors.textDefault);
}

static void clearHUDBackground(void) {
  const SDL_Rect canvas = getTrackerViewport();
  const SDL_Rect areas[] = {
    {0, 0, physicalW, canvas.y},
    {0, canvas.y + canvas.h, physicalW, physicalH - canvas.y - canvas.h},
    {0, canvas.y, canvas.x, canvas.h},
    {canvas.x + canvas.w, canvas.y, physicalW - canvas.x - canvas.w, canvas.h},
  };
  setColor(appSettings.colorScheme.background);
  SDL_RenderFillRects(renderer, areas, sizeof(areas) / sizeof(*areas));
}
#endif
#endif

void gfxDrawHUD(void) {
#ifdef TOUCH_INPUT
  extern int vpadEnabled;
  extern SDL_Rect dpadUpRect, dpadDownRect, dpadLeftRect, dpadRightRect, dpadRect;
  extern SDL_Rect aButtonRect, bButtonRect, startButtonRect, selectButtonRect;
#ifdef ANDROID_BUILD
  extern SDL_Rect recButtonRect, delButtonRect, leftStickRect, rightStickRect;
#endif

  if (!vpadEnabled) {
    return;
  }

#ifdef ANDROID_BUILD
  // The tracker is a centered 640x480 canvas; controls are a physical overlay,
  // matching the Web controls placed outside that canvas.
  useWindowPixels();
  clearHUDBackground();
#endif

  drawDpad();
  #ifdef ANDROID_BUILD
  drawButton(&aButtonRect, icon_a, 4);
  drawButton(&bButtonRect, icon_b, 5);
  drawButton(&startButtonRect, icon_start, 6);
  drawButton(&selectButtonRect, icon_select, 7);
  #else
  drawButton(&aButtonRect, icon_edit, 4);
  drawButton(&bButtonRect, icon_opt, 5);
  drawButton(&startButtonRect, icon_play, 6);
  drawButton(&selectButtonRect, icon_shift, 7);
  #endif
#ifdef ANDROID_BUILD
  if (physicalH > physicalW) {
    drawButton(&recButtonRect, icon_rec, 8);
    drawButton(&delButtonRect, icon_del, 9);
    const int separatorY = (selectButtonRect.y + selectButtonRect.h + leftStickRect.y) / 2;
    SDL_SetRenderDrawColor(renderer, (appSettings.colorScheme.textInfo >> 16) & 0xff,
      (appSettings.colorScheme.textInfo >> 8) & 0xff, appSettings.colorScheme.textInfo & 0xff, 255);
    SDL_RenderDrawLine(renderer, dpadRect.x, separatorY,
      physicalW - dpadRect.x - 1, separatorY);
    drawStick(&leftStickRect, 0);
    drawStick(&rightStickRect, 2);
  }
#endif
#endif
}

void gfxSetButtonPressed(int buttonIndex, int pressed) {
#ifdef TOUCH_INPUT
  if (buttonIndex >= 0 && buttonIndex < 10) {
    buttonPressed[buttonIndex] = pressed;
    isDirty = 1;
  }
#endif
}
