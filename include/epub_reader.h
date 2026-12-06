#pragma once

#include "epub/epub_package.h"
#include "threading_utils.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

struct ChapterInfo {
  char id[64];
  char title[128];
  // Compatibility view.  hrefPath is the canonical, non-truncated path.
  char href[epub::kMaxInternalPathBytes + 1];
  uint32_t zipOffset;
  uint32_t compSize;
  uint32_t uncompSize;

  std::string hrefPath;
  std::string hrefFragment;
  std::string mediaType;
  uint64_t compSize64;
  uint64_t uncompSize64;
  bool linear;

  ChapterInfo()
      : zipOffset(0), compSize(0), uncompSize(0), compSize64(0),
        uncompSize64(0), linear(true) {
    id[0] = '\0';
    title[0] = '\0';
    href[0] = '\0';
  }
};

struct EpubMetadata {
  char title[128];
  char author[128];
  char language[16];
  // Compatibility view.  coverPath is the canonical, non-truncated path.
  char coverHref[epub::kMaxInternalPathBytes + 1];

  std::string titleValue;
  std::string authorValue;
  std::string languageValue;
  std::string coverPath;
  std::string identifier;
  std::string opfPath;
  std::string packageVersion;
  std::vector<ChapterInfo> spine;
  std::vector<ChapterInfo> nonLinearSpine;
  std::vector<epub::NavigationEntry> navigation;
  bool fixedLayout;
  bool hasEpub3Nav;

  EpubMetadata() : fixedLayout(false), hasEpub3Nav(false) {
    title[0] = '\0';
    author[0] = '\0';
    language[0] = '\0';
    coverHref[0] = '\0';
  }
};

// EPUB parser class
class EpubReader {
public:
  EpubReader();
  ~EpubReader();

  bool Open(const char *path);
  void Close();

  const EpubMetadata &GetMetadata() const { return metadata; }

  // Canonical domain accessors.  The legacy char-array fields in
  // EpubMetadata remain available to existing callers as bounded adapters.
  const std::vector<epub::NavigationEntry> &GetNavigation() const {
    return metadata.navigation;
  }
  const char *GetLastError() const { return lastError.c_str(); }

  // Bounded, caller-owned-buffer APIs.  They never allocate or partially
  // extract when capacity is insufficient; outSize reports the required size.
  bool ReadEntry(const char *archivePath, void *buffer, size_t capacity,
                 size_t *outSize) const;
  bool ReadChapter(int chapterIndex, void *buffer, size_t capacity,
                   size_t *outSize) const;
  bool ReadCover(void *buffer, size_t capacity, size_t *outSize) const;

  // Compatibility APIs.  Returned buffers are allocated with malloc() and
  // must be released with free().  They use the same bounds as ReadChapter /
  // ReadCover and never call miniz heap-extraction helpers.
  uint8_t *LoadChapter(int chapterIndex);
  uint8_t *LoadCover(size_t *outSize);

private:
  void *zipArchive;
  EpubMetadata metadata;
  std::string lastError;

  void ResetMetadata();
  void SetError(const char *message);
  bool ReadContainerXml(std::string &outPath);
  bool ParseContentOpf(const uint8_t *data, size_t size,
                       const std::string &opfPath);
  bool ExtractPathToBuffer(const std::string &path, void *buffer,
                           size_t capacity, size_t maxBytes,
                           size_t *outSize) const;
  bool ExtractBoundedText(const std::string &path, size_t maxBytes,
                          std::vector<uint8_t> *out) const;
  mutable pspepub::RecursiveMutex archiveMutex;
};
