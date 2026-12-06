#include "library_manager.h"
#include "debug_logger.h"
#include <SDL2/SDL_image.h>
#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <map>
#include <limits>
#include <sstream>
#include <stdint.h>
#include <sys/stat.h>

namespace {

const size_t kMaxEncodedImageBytes = 2 * 1024 * 1024;
const int kMaxDecodedImageDimension = 4096;
const size_t kMaxDecodedImageBytes = 24 * 1024 * 1024;
const size_t kMaxCacheLineBytes = 16 * 1024;
const size_t kMaxCachedBooks = 2048;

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

  const uint64_t width = static_cast<uint64_t>(sourceW);
  const uint64_t height = static_cast<uint64_t>(sourceH);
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

bool ReadBoundedLine(std::istream &input, std::string *line) {
  if (!line)
    return false;

  line->clear();
  char character = '\0';
  bool readAny = false;
  while (input.get(character)) {
    readAny = true;
    if (character == '\n')
      return true;
    if (character == '\r')
      continue;
    if (line->size() >= kMaxCacheLineBytes) {
      while (input.get(character) && character != '\n') {
      }
      return false;
    }
    line->push_back(character);
  }
  return readAny && !line->empty();
}

std::string EscapeCacheField(const std::string &value) {
  std::string escaped;
  escaped.reserve(value.size());
  for (std::size_t i = 0; i < value.size(); ++i) {
    const char character = value[i];
    if (character == '\\')
      escaped += "\\\\";
    else if (character == '|')
      escaped += "\\|";
    else if (character == '\n')
      escaped += "\\n";
    else if (character == '\r')
      escaped += "\\r";
    else
      escaped.push_back(character);
  }
  return escaped;
}

bool SplitCacheLine(const std::string &line, std::vector<std::string> *fields) {
  if (!fields)
    return false;
  fields->clear();
  fields->push_back(std::string());
  bool escaping = false;
  for (std::size_t i = 0; i < line.size(); ++i) {
    const char character = line[i];
    if (escaping) {
      if (character == 'n')
        fields->back().push_back('\n');
      else if (character == 'r')
        fields->back().push_back('\r');
      else if (character == '|' || character == '\\')
        fields->back().push_back(character);
      else {
        fields->back().push_back('\\');
        fields->back().push_back(character);
      }
      escaping = false;
    } else if (character == '\\') {
      escaping = true;
    } else if (character == '|') {
      if (fields->size() >= 3)
        return false;
      fields->push_back(std::string());
    } else {
      fields->back().push_back(character);
    }
  }
  if (escaping)
    fields->back().push_back('\\');
  return fields->size() == 3;
}

} // namespace

LibraryManager::LibraryManager() {}

LibraryManager::~LibraryManager() { Clear(); }

void LibraryManager::Clear() {
  for (auto &book : books) {
    if (book.thumbnail) {
      SDL_DestroyTexture(book.thumbnail);
    }
  }
  books.clear();
}

bool LibraryManager::ScanDirectory(const std::string &path) {
  return ScanDirectory(path, std::string());
}

bool LibraryManager::ScanDirectory(const std::string &path,
                                   const std::string &cachePath) {
  Clear();
  const std::string effectiveCachePath =
      cachePath.empty() ? path + "/library.cache" : cachePath;

  // Load existing metadata from cache for faster scanning
  std::map<std::string, std::pair<std::string, std::string>> cacheMap;
  std::ifstream cacheFile(effectiveCachePath.c_str(), std::ios::in | std::ios::binary);
  if (cacheFile.is_open()) {
    std::string line;
    while (ReadBoundedLine(cacheFile, &line)) {
      std::vector<std::string> fields;
      if (SplitCacheLine(line, &fields)) {
        if (cacheMap.size() < kMaxCachedBooks)
          cacheMap[fields[0]] = {fields[1], fields[2]};
      }
    }
    cacheFile.close();
  }

  DIR *dir = opendir(path.c_str());
  if (!dir) {
    DebugLogger::Log("Failed to open directory: %s", path.c_str());
    return false;
  }

  bool cacheDirty = false;
  struct dirent *entry;
  while ((entry = readdir(dir)) != nullptr) {
    if (books.size() >= kMaxCachedBooks)
      break;
    if (entry->d_name[0] == '.')
      continue;

    const char *ext = strrchr(entry->d_name, '.');
    if (ext && strcasecmp(ext, ".epub") == 0) {
      std::string fullPath = path + "/" + entry->d_name;

      if (cacheMap.count(fullPath)) {
        BookEntry book;
        book.filename = fullPath;
        book.title = cacheMap[fullPath].first;
        book.author = cacheMap[fullPath].second;
        books.push_back(book);
      } else {
        static EpubReader sharedReader;
        if (sharedReader.Open(fullPath.c_str())) {
          BookEntry book;
          book.filename = fullPath;
          book.title = sharedReader.GetMetadata().title;
          book.author = sharedReader.GetMetadata().author;

          // Fallback if metadata is empty
          if (book.title.empty())
            book.title = entry->d_name;
          if (book.author.empty())
            book.author = "Unknown";

          books.push_back(book);

          cacheMap[fullPath] = {book.title, book.author};
          cacheDirty = true;
          // DebugLogger::Log("Library found (new): %s", book.title.c_str());
        } else {
          // Fallback: Add file even if parsing fails (so it shows up)
          DebugLogger::Log("Failed to parse EPUB: %s. Adding fallback.",
                           entry->d_name);
          BookEntry book;
          book.filename = fullPath;
          book.title = entry->d_name; // Use filename as title
          book.author = "Unknown (Parse Error)";
          books.push_back(book);

          // Add to cache so we don't retry parsing every boot (unless user
          // deletes cache)
          cacheMap[fullPath] = {book.title, book.author};
          cacheDirty = true;
        }
      }
    }
  }
  closedir(dir);

  if (cacheDirty) {
    SaveCache(effectiveCachePath);
  }

  return !books.empty();
}

void LibraryManager::LoadThumbnail(SDL_Renderer *renderer, int index) {
  if (!renderer || index < 0 || index >= (int)books.size() ||
      books[index].thumbnail || books[index].thumbnailAttempted)
    return;

  // A failed cover is a stable per-entry result until the entry is evicted.
  // Without this guard the library's render loop retries the same oversized or
  // malformed image every frame, creating log/CPU churn on the PSP.
  books[index].thumbnailAttempted = true;

  // DebugLogger::Log("Loading thumbnail for: %s",
  // books[index].filename.c_str());
  EpubReader reader;
  if (reader.Open(books[index].filename.c_str())) {
    SDL_Texture *thumbnail = CreateThumbnail(renderer, reader);
    if (thumbnail &&
        SDL_QueryTexture(thumbnail, nullptr, nullptr, &books[index].thumbW,
                         &books[index].thumbH) == 0 &&
        books[index].thumbW > 0 && books[index].thumbH > 0 &&
        books[index].thumbW <= 100 && books[index].thumbH <= 150) {
      books[index].thumbnail = thumbnail;
    } else {
      if (thumbnail)
        SDL_DestroyTexture(thumbnail);
      books[index].thumbW = 0;
      books[index].thumbH = 0;
      DebugLogger::Log("Thumbnail creation failed for: %s",
                       books[index].filename.c_str());
    }
  } else {
    DebugLogger::Log("Failed to open ebook for thumbnail: %s",
                     books[index].filename.c_str());
  }
}

void LibraryManager::UnloadThumbnail(int index) {
  if (index < 0 || index >= (int)books.size())
    return;

  if (books[index].thumbnail)
    SDL_DestroyTexture(books[index].thumbnail);
  books[index].thumbnail = nullptr;
  books[index].thumbW = 0;
  books[index].thumbH = 0;
  books[index].thumbnailAttempted = false;
}

SDL_Texture *LibraryManager::CreateThumbnail(SDL_Renderer *renderer,
                                             EpubReader &reader) {
  if (!renderer)
    return nullptr;

  size_t size = 0;
  uint8_t *data = reader.LoadCover(&size);
  if (!data || size == 0)
    return nullptr;

  if (size > kMaxEncodedImageBytes || size > static_cast<size_t>(INT_MAX)) {
    DebugLogger::Log("Rejected oversized thumbnail data (%zu bytes)", size);
    free(data);
    return nullptr;
  }

  SDL_RWops *rw = SDL_RWFromMem(data, size);
  if (!rw) {
    DebugLogger::Log("Failed to create RWops for cover (%zu bytes)", size);
    free(data);
    return nullptr;
  }
  // DebugLogger::Log("CreateThumbnail: Loading image...");
  SDL_Surface *surface = IMG_Load_RW(rw, 1);
  free(data);

  if (!surface) {
    DebugLogger::Log("IMG_Load_RW error: %s", IMG_GetError());
    return nullptr;
  }

  if (!IsSafeImageSurface(surface)) {
    DebugLogger::Log("Rejected unsafe decoded thumbnail surface (%dx%d)",
                     surface->w, surface->h);
    SDL_FreeSurface(surface);
    return nullptr;
  }

  // Target thumb size: ~100x150
  int tw = 100;
  int th = 150;
  int finalW = 0;
  int finalH = 0;
  if (!CalculateFitDimensions(surface->w, surface->h, tw, th, &finalW,
                              &finalH)) {
    DebugLogger::Log("Failed to calculate safe thumbnail dimensions");
    SDL_FreeSurface(surface);
    return nullptr;
  }

  // DebugLogger::Log("CreateThumbnail: Scaling to %dx%d", finalW, finalH);
  SDL_Surface *scaled = SDL_CreateRGBSurface(0, finalW, finalH, 32, 0, 0, 0, 0);
  if (!scaled) {
    DebugLogger::Log("SDL_CreateRGBSurface failed for thumbnail: %s",
                     SDL_GetError());
    SDL_FreeSurface(surface);
    return nullptr;
  }
  if (!IsSafeImageSurface(scaled) ||
      SDL_BlitScaled(surface, nullptr, scaled, nullptr) != 0) {
    DebugLogger::Log("Failed to scale thumbnail: %s", SDL_GetError());
    SDL_FreeSurface(scaled);
    SDL_FreeSurface(surface);
    return nullptr;
  }
  SDL_FreeSurface(surface);

  // DebugLogger::Log("CreateThumbnail: Creating texture...");
  SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer, scaled);
  SDL_FreeSurface(scaled);

  if (!tex) {
    DebugLogger::Log("SDL_CreateTextureFromSurface failed: %s",
                     SDL_GetError());
    return nullptr;
  }

  return tex;
}

void LibraryManager::SaveCache(const std::string &path) {
  if (path.empty())
    return;

  const std::string temporaryPath = path + ".tmp";
  std::ofstream outFile(temporaryPath.c_str(),
                        std::ios::out | std::ios::trunc | std::ios::binary);
  if (!outFile.is_open()) {
    DebugLogger::Log("Failed to open temporary library cache: %s",
                     temporaryPath.c_str());
    return;
  }

  bool writeOkay = true;
  for (const auto &book : books) {
    outFile << EscapeCacheField(book.filename) << "|"
            << EscapeCacheField(book.title) << "|"
            << EscapeCacheField(book.author) << "\n";
    if (!outFile.good()) {
      writeOkay = false;
      break;
    }
  }

  outFile.flush();
  if (!outFile.good())
    writeOkay = false;
  outFile.close();
  if (outFile.fail())
    writeOkay = false;

  if (!writeOkay) {
    DebugLogger::Log("Failed to write library cache: %s", path.c_str());
    remove(temporaryPath.c_str());
    return;
  }

  if (rename(temporaryPath.c_str(), path.c_str()) != 0) {
    DebugLogger::Log("Failed to replace library cache: %s", path.c_str());
    remove(temporaryPath.c_str());
  }
}
