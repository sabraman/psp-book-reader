#include "cover_renderer.h"
#include "debug_logger.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <algorithm>
#include <climits>
#include <cstddef>
#include <limits>

#include <string>

namespace {

const size_t kMaxEncodedImageBytes = 16 * 1024 * 1024;
const int kMaxDecodedImageDimension = 4096;
const size_t kMaxDecodedImageBytes = 24 * 1024 * 1024;
const int kMaxTextureDimension = 512;

bool IsSafeImageSurface(const SDL_Surface *surface) {
  if (!surface || surface->w <= 0 || surface->h <= 0 || surface->pitch <= 0)
    return false;
  if (surface->w > kMaxDecodedImageDimension ||
      surface->h > kMaxDecodedImageDimension)
    return false;

  const size_t pitch = static_cast<size_t>(surface->pitch);
  const size_t height = static_cast<size_t>(surface->h);
  if (height > kMaxDecodedImageBytes / pitch)
    return false;
  if (pitch * height > kMaxDecodedImageBytes)
    return false;

  if (surface->format && surface->format->BytesPerPixel > 0) {
    const size_t bytesPerPixel =
        static_cast<size_t>(surface->format->BytesPerPixel);
    const size_t width = static_cast<size_t>(surface->w);
    if (width > std::numeric_limits<size_t>::max() / bytesPerPixel)
      return false;
    if (width * bytesPerPixel > pitch)
      return false;
  }

  return true;
}

bool CalculateFitDimensions(int sourceW, int sourceH, int maxW, int maxH,
                            int *resultW, int *resultH) {
  if (!resultW || !resultH || sourceW <= 0 || sourceH <= 0 || maxW <= 0 ||
      maxH <= 0)
    return false;

  uint64_t width = static_cast<uint64_t>(sourceW);
  uint64_t height = static_cast<uint64_t>(sourceH);
  const uint64_t widthLimit = static_cast<uint64_t>(maxW) * height;
  const uint64_t heightLimit = static_cast<uint64_t>(maxH) * width;

  if (width <= static_cast<uint64_t>(maxW) &&
      height <= static_cast<uint64_t>(maxH)) {
    *resultW = sourceW;
    *resultH = sourceH;
    return true;
  }

  uint64_t fittedW = 0;
  uint64_t fittedH = 0;
  if (widthLimit <= heightLimit) {
    fittedW = static_cast<uint64_t>(maxW);
    fittedH = fittedW * height / width;
  } else {
    fittedH = static_cast<uint64_t>(maxH);
    fittedW = fittedH * width / height;
  }

  if (fittedW == 0)
    fittedW = 1;
  if (fittedH == 0)
    fittedH = 1;
  if (fittedW > static_cast<uint64_t>(maxW) ||
      fittedH > static_cast<uint64_t>(maxH) ||
      fittedW > static_cast<uint64_t>(INT_MAX) ||
      fittedH > static_cast<uint64_t>(INT_MAX))
    return false;

  *resultW = static_cast<int>(fittedW);
  *resultH = static_cast<int>(fittedH);
  return true;
}

} // namespace

CoverRenderer::CoverRenderer() : cachedTexture(nullptr), cachedHref("") {}

CoverRenderer::~CoverRenderer() { ClearCache(); }

void CoverRenderer::ClearCache() {
  if (cachedTexture) {
    SDL_DestroyTexture(cachedTexture);
    cachedTexture = nullptr;
  }
  cachedHref = "";
}

bool CoverRenderer::ShowCover(SDL_Renderer *renderer, EpubReader &reader,
                              int timeoutMs) {
  if (!renderer)
    return false;

  const char *currentHref = reader.GetMetadata().coverHref;
  if (currentHref[0] == '\0') {
    ClearCache();
    DebugLogger::Log("No cover image found in metadata");
    return false;
  }

  if (cachedTexture && cachedHref == currentHref) {
    // Use cache
  } else {
    ClearCache();
    size_t coverSize = 0;
    uint8_t *coverData = reader.LoadCover(&coverSize);

    if (!coverData || coverSize == 0) {
      DebugLogger::Log("Failed to load cover data");
      return false;
    }

    if (coverSize > kMaxEncodedImageBytes ||
        coverSize > static_cast<size_t>(INT_MAX)) {
      DebugLogger::Log("Rejected oversized cover data (%zu bytes)", coverSize);
      free(coverData);
      return false;
    }

    // Load image from memory to surface first
    SDL_RWops *rw = SDL_RWFromMem(coverData, coverSize);
    if (!rw) {
      DebugLogger::Log("SDL_RWFromMem failed for cover: %s", SDL_GetError());
      free(coverData);
      return false;
    }
    SDL_Surface *surface = IMG_Load_RW(rw, 1);
    free(coverData);

    if (!surface) {
      DebugLogger::Log("IMG_Load_RW failed: %s", IMG_GetError());
      return false;
    }

    if (!IsSafeImageSurface(surface)) {
      DebugLogger::Log("Rejected unsafe decoded cover surface (%dx%d)",
                       surface->w, surface->h);
      SDL_FreeSurface(surface);
      return false;
    }

    // Check for PSP 512x512 limit
    SDL_Surface *finalSurface = surface;
    if (surface->w > kMaxTextureDimension ||
        surface->h > kMaxTextureDimension) {
      int sw = 0;
      int sh = 0;
      if (!CalculateFitDimensions(surface->w, surface->h,
                                  kMaxTextureDimension, kMaxTextureDimension,
                                  &sw, &sh)) {
        DebugLogger::Log("Failed to calculate safe cover dimensions");
        SDL_FreeSurface(surface);
        return false;
      }

      DebugLogger::Log(
          "Scaling cover from %dx%d down to %dx%d for PSP hardware limits",
          surface->w, surface->h, sw, sh);

      SDL_Surface *scaled = SDL_CreateRGBSurface(0, sw, sh, 32, 0, 0, 0, 0);
      if (!scaled) {
        DebugLogger::Log("SDL_CreateRGBSurface failed for cover: %s",
                         SDL_GetError());
        SDL_FreeSurface(surface);
        return false;
      }
      if (!IsSafeImageSurface(scaled) ||
          SDL_BlitScaled(surface, NULL, scaled, NULL) != 0) {
        DebugLogger::Log("Failed to scale cover: %s", SDL_GetError());
        SDL_FreeSurface(scaled);
        SDL_FreeSurface(surface);
        return false;
      }
      SDL_FreeSurface(surface);
      finalSurface = scaled;
    }

    if (!IsSafeImageSurface(finalSurface)) {
      DebugLogger::Log("Rejected unsafe final cover surface");
      SDL_FreeSurface(finalSurface);
      return false;
    }

    cachedTexture = SDL_CreateTextureFromSurface(renderer, finalSurface);
    SDL_FreeSurface(finalSurface);

    if (!cachedTexture) {
      DebugLogger::Log("SDL_CreateTextureFromSurface failed: %s",
                       SDL_GetError());
      return false;
    }

    int textureW = 0;
    int textureH = 0;
    if (SDL_QueryTexture(cachedTexture, NULL, NULL, &textureW, &textureH) !=
            0 ||
        textureW <= 0 || textureH <= 0 || textureW > kMaxTextureDimension ||
        textureH > kMaxTextureDimension) {
      DebugLogger::Log("Rejected invalid cover texture: %s", SDL_GetError());
      SDL_DestroyTexture(cachedTexture);
      cachedTexture = nullptr;
      return false;
    }
    cachedHref = currentHref;
  }

  int imgW, imgH;
  if (SDL_QueryTexture(cachedTexture, NULL, NULL, &imgW, &imgH) != 0 ||
      imgW <= 0 || imgH <= 0 || imgW > kMaxTextureDimension ||
      imgH > kMaxTextureDimension) {
    DebugLogger::Log("Failed to query cached cover texture: %s",
                     SDL_GetError());
    ClearCache();
    return false;
  }

  // Centering and Scaling
  int targetW = 0;
  int targetH = 0;
  if (!CalculateFitDimensions(imgW, imgH, 480, 272, &targetW, &targetH)) {
    DebugLogger::Log("Failed to calculate cover display dimensions");
    return false;
  }

  SDL_Rect dstRect = {(480 - targetW) / 2, (272 - targetH) / 2, targetW,
                      targetH};

  bool wait = true;
  SDL_Event event;
  uint32_t startTime = SDL_GetTicks();
  while (wait) {
    if (timeoutMs > 0 && (SDL_GetTicks() - startTime) >= (uint32_t)timeoutMs) {
      wait = false;
      break;
    }

    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_QUIT) {
        wait = false;
      } else if (event.type == SDL_CONTROLLERBUTTONDOWN ||
                 event.type == SDL_JOYBUTTONDOWN || event.type == SDL_KEYDOWN) {
        wait = false;
      }
    }

    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, cachedTexture, NULL, &dstRect);
    SDL_RenderPresent(renderer);
    SDL_Delay(16);
  }

  return true;
}
