#include "inline_image_cache.h"

#include "debug_logger.h"
#include "epub_reader.h"

#include <SDL2/SDL_image.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <vector>

namespace {

const std::size_t kMaxEncodedImageBytes = 16 * 1024 * 1024;
const std::size_t kMaxDecodedImageBytes = 24 * 1024 * 1024;
const int kMaxDecodedImageDimension = 4096;
const int kMaxTextureDimension = 512;
const std::size_t kMaxTextureBytes = 4 * 1024 * 1024;
const std::size_t kMaxEntries = 4;

bool IsSafeImageSurface(const SDL_Surface *surface) {
  if (!surface || surface->w <= 0 || surface->h <= 0 || surface->pitch <= 0)
    return false;
  if (surface->w > kMaxDecodedImageDimension ||
      surface->h > kMaxDecodedImageDimension)
    return false;

  const std::size_t pitch = static_cast<std::size_t>(surface->pitch);
  const std::size_t height = static_cast<std::size_t>(surface->h);
  if (height > kMaxDecodedImageBytes / pitch)
    return false;
  if (pitch * height > kMaxDecodedImageBytes)
    return false;

  if (surface->format && surface->format->BytesPerPixel > 0) {
    const std::size_t bytesPerPixel =
        static_cast<std::size_t>(surface->format->BytesPerPixel);
    const std::size_t width = static_cast<std::size_t>(surface->w);
    if (width > std::numeric_limits<std::size_t>::max() / bytesPerPixel)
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

  const std::uint64_t width = static_cast<std::uint64_t>(sourceW);
  const std::uint64_t height = static_cast<std::uint64_t>(sourceH);
  const std::uint64_t widthLimit = static_cast<std::uint64_t>(maxW) * height;
  const std::uint64_t heightLimit = static_cast<std::uint64_t>(maxH) * width;

  if (width <= static_cast<std::uint64_t>(maxW) &&
      height <= static_cast<std::uint64_t>(maxH)) {
    *resultW = sourceW;
    *resultH = sourceH;
    return true;
  }

  std::uint64_t fittedW = 0;
  std::uint64_t fittedH = 0;
  if (widthLimit <= heightLimit) {
    fittedW = static_cast<std::uint64_t>(maxW);
    fittedH = fittedW * height / width;
  } else {
    fittedH = static_cast<std::uint64_t>(maxH);
    fittedW = fittedH * width / height;
  }

  if (fittedW == 0)
    fittedW = 1;
  if (fittedH == 0)
    fittedH = 1;
  if (fittedW > static_cast<std::uint64_t>(maxW) ||
      fittedH > static_cast<std::uint64_t>(maxH) ||
      fittedW > static_cast<std::uint64_t>(INT_MAX) ||
      fittedH > static_cast<std::uint64_t>(INT_MAX))
    return false;

  *resultW = static_cast<int>(fittedW);
  *resultH = static_cast<int>(fittedH);
  return true;
}

std::string PathWithoutQueryOrFragment(const std::string &href) {
  const std::size_t query = href.find('?');
  const std::size_t fragment = href.find('#');
  std::size_t end = href.size();
  if (query != std::string::npos)
    end = std::min(end, query);
  if (fragment != std::string::npos)
    end = std::min(end, fragment);
  return href.substr(0, end);
}

} // namespace

InlineImageCache::InlineImageCache() : totalTextureBytes(0) {}

InlineImageCache::~InlineImageCache() { Clear(); }

void InlineImageCache::Clear() {
  for (std::map<std::string, Entry>::iterator it = entries.begin();
       it != entries.end(); ++it) {
    if (it->second.texture)
      SDL_DestroyTexture(it->second.texture);
  }
  entries.clear();
  lru.clear();
  totalTextureBytes = 0;
}

void InlineImageCache::Touch(std::map<std::string, Entry>::iterator entry) {
  if (entry == entries.end())
    return;
  lru.erase(entry->second.lru);
  lru.push_back(entry->first);
  entry->second.lru = --lru.end();
}

void InlineImageCache::EvictFor(std::size_t incomingBytes) {
  while (!lru.empty() &&
         (entries.size() >= kMaxEntries ||
          incomingBytes > kMaxTextureBytes -
                              std::min(totalTextureBytes, kMaxTextureBytes))) {
    const std::string oldest = lru.front();
    lru.pop_front();
    std::map<std::string, Entry>::iterator it = entries.find(oldest);
    if (it == entries.end())
      continue;
    if (it->second.texture) {
      SDL_DestroyTexture(it->second.texture);
      if (it->second.textureBytes <= totalTextureBytes)
        totalTextureBytes -= it->second.textureBytes;
      else
        totalTextureBytes = 0;
    }
    entries.erase(it);
  }
}

std::map<std::string, InlineImageCache::Entry>::iterator
InlineImageCache::RememberFailure(const std::string &path) {
  std::map<std::string, Entry>::iterator existing = entries.find(path);
  if (existing != entries.end()) {
    existing->second.failed = true;
    Touch(existing);
    return existing;
  }

  EvictFor(0);
  lru.push_back(path);
  Entry entry;
  entry.failed = true;
  entry.lru = --lru.end();
  const std::pair<std::map<std::string, Entry>::iterator, bool> inserted =
      entries.insert(std::make_pair(path, entry));
  return inserted.first;
}

std::map<std::string, InlineImageCache::Entry>::iterator
InlineImageCache::FindOrLoad(SDL_Renderer *renderer, const EpubReader &reader,
                              const document::ImageRef &image) {
  const std::string rawPath = PathWithoutQueryOrFragment(image.href);
  std::string path;
  if (!rawPath.empty())
    epub::NormalizeInternalPath(rawPath, &path);
  const std::string cacheKey = path.empty() ? std::string("<empty>") : path;
  std::map<std::string, Entry>::iterator existing = entries.find(cacheKey);
  if (existing != entries.end()) {
    Touch(existing);
    return existing;
  }
  if (path.empty() || path.size() > 4096) {
    DebugLogger::Log("Rejected unsupported inline image path");
    return RememberFailure(cacheKey);
  }

  std::size_t encodedSize = 0;
  // A null-buffer probe intentionally returns false when the entry is
  // non-empty, but still reports its validated size through outSize.
  reader.ReadEntry(path.c_str(), nullptr, 0, &encodedSize);
  if (encodedSize == 0 || encodedSize > kMaxEncodedImageBytes ||
      encodedSize > static_cast<std::size_t>(INT_MAX)) {
    DebugLogger::Log("Rejected inline image data: %s", path.c_str());
    return RememberFailure(path);
  }

  std::vector<std::uint8_t> encoded(encodedSize);
  std::size_t extracted = 0;
  if (!reader.ReadEntry(path.c_str(), encoded.data(), encoded.size(),
                        &extracted) ||
      extracted != encodedSize) {
    DebugLogger::Log("Failed to read inline image: %s", path.c_str());
    return RememberFailure(path);
  }

  SDL_RWops *rw = SDL_RWFromMem(encoded.data(), static_cast<int>(encoded.size()));
  if (!rw) {
    DebugLogger::Log("Failed to create inline image stream: %s",
                     path.c_str());
    return RememberFailure(path);
  }
  SDL_Surface *surface = IMG_Load_RW(rw, 1);
  encoded.clear();
  encoded.shrink_to_fit();
  if (!surface) {
    DebugLogger::Log("Failed to decode inline image: %s", path.c_str());
    return RememberFailure(path);
  }

  if (!IsSafeImageSurface(surface)) {
    DebugLogger::Log("Rejected unsafe inline image surface: %s", path.c_str());
    SDL_FreeSurface(surface);
    return RememberFailure(path);
  }

  int targetW = 0;
  int targetH = 0;
  if (!CalculateFitDimensions(surface->w, surface->h, kMaxTextureDimension,
                              kMaxTextureDimension, &targetW, &targetH)) {
    DebugLogger::Log("Failed to bound inline image: %s", path.c_str());
    SDL_FreeSurface(surface);
    return RememberFailure(path);
  }

  SDL_Surface *finalSurface = surface;
  if (surface->w != targetW || surface->h != targetH) {
    SDL_Surface *scaled =
        SDL_CreateRGBSurface(0, targetW, targetH, 32, 0, 0, 0, 0);
    if (!scaled || !IsSafeImageSurface(scaled) ||
        SDL_BlitScaled(surface, nullptr, scaled, nullptr) != 0) {
      DebugLogger::Log("Failed to scale inline image: %s", path.c_str());
      if (scaled)
        SDL_FreeSurface(scaled);
      SDL_FreeSurface(surface);
      return RememberFailure(path);
    }
    SDL_FreeSurface(surface);
    finalSurface = scaled;
  }

  SDL_Texture *texture = SDL_CreateTextureFromSurface(renderer, finalSurface);
  SDL_FreeSurface(finalSurface);
  if (!texture) {
    DebugLogger::Log("Failed to create inline image texture: %s", path.c_str());
    return RememberFailure(path);
  }

  int textureW = 0;
  int textureH = 0;
  if (SDL_QueryTexture(texture, nullptr, nullptr, &textureW, &textureH) != 0 ||
      textureW <= 0 || textureH <= 0 || textureW > kMaxTextureDimension ||
      textureH > kMaxTextureDimension ||
      static_cast<std::size_t>(textureW) >
          std::numeric_limits<std::size_t>::max() /
              static_cast<std::size_t>(textureH) / 4u) {
    DebugLogger::Log("Rejected invalid inline image texture: %s", path.c_str());
    SDL_DestroyTexture(texture);
    return RememberFailure(path);
  }
  const std::size_t textureBytes = static_cast<std::size_t>(textureW) *
                                   static_cast<std::size_t>(textureH) * 4u;
  if (textureBytes > kMaxTextureBytes) {
    DebugLogger::Log("Rejected oversized inline image texture: %s", path.c_str());
    SDL_DestroyTexture(texture);
    return RememberFailure(path);
  }

  EvictFor(textureBytes);
  lru.push_back(path);
  Entry entry;
  entry.texture = texture;
  entry.textureBytes = textureBytes;
  entry.lru = --lru.end();
  const std::pair<std::map<std::string, Entry>::iterator, bool> inserted =
      entries.insert(std::make_pair(path, entry));
  if (!inserted.second) {
    SDL_DestroyTexture(texture);
    Touch(inserted.first);
    return inserted.first;
  }
  totalTextureBytes += textureBytes;
  SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
  return inserted.first;
}

bool InlineImageCache::Draw(SDL_Renderer *renderer, const EpubReader &reader,
                            const document::ImageRef &image,
                            const Viewport &viewport,
                            const SDL_Rect &logicalRect) {
  if (!renderer || logicalRect.w <= 0 || logicalRect.h <= 0)
    return false;

  std::map<std::string, Entry>::iterator entry =
      FindOrLoad(renderer, reader, image);
  if (entry == entries.end() || entry->second.failed ||
      !entry->second.texture)
    return false;

  const ViewportRect logical = {logicalRect.x, logicalRect.y, logicalRect.w,
                                logicalRect.h};
  const ViewportRect physical = viewport.TransformRect(logical);
  if (viewport.IsTate()) {
    // TransformRect describes the final physical bounding box. SDL's
    // destination rectangle is the pre-rotation box, so preserve the logical
    // width/height there and use the transformed box only for its center.
    const int centerX = physical.x + physical.width / 2;
    const int centerY = physical.y + physical.height / 2;
    SDL_Rect destination = {
        centerX - logicalRect.w / 2, centerY - logicalRect.h / 2,
        logicalRect.w, logicalRect.h};
    SDL_RenderCopyEx(renderer, entry->second.texture, nullptr, &destination,
                     90.0, nullptr, SDL_FLIP_NONE);
  } else {
    SDL_Rect destination = {physical.x, physical.y, physical.width,
                            physical.height};
    SDL_RenderCopy(renderer, entry->second.texture, nullptr, &destination);
  }
  return true;
}
