#pragma once

#include "document_model.h"
#include "viewport.h"

#include <SDL2/SDL.h>

#include <cstddef>
#include <list>
#include <map>
#include <string>

class EpubReader;

// PSP-safe inline image cache. Entries are keyed by normalized EPUB paths and
// include failed loads so a malformed image cannot be decoded on every frame.
// The cache owns all textures it returns and keeps its total texture budget
// explicit for PSP-1000/Go memory and VRAM constraints.
class InlineImageCache {
public:
  InlineImageCache();
  ~InlineImageCache();

  void Clear();

  // logicalRect is expressed in the current logical viewport. The cache
  // transforms it to the physical SDL canvas for TATE mode and returns false
  // when the image cannot be decoded safely.
  bool Draw(SDL_Renderer *renderer, const EpubReader &reader,
            const document::ImageRef &image, const Viewport &viewport,
            const SDL_Rect &logicalRect);

private:
  struct Entry {
    SDL_Texture *texture;
    std::size_t textureBytes;
    bool failed;
    std::list<std::string>::iterator lru;

    Entry()
        : texture(nullptr), textureBytes(0), failed(false), lru() {}
  };

  std::map<std::string, Entry> entries;
  std::list<std::string> lru;
  std::size_t totalTextureBytes;

  std::map<std::string, Entry>::iterator FindOrLoad(
      SDL_Renderer *renderer, const EpubReader &reader,
      const document::ImageRef &image);
  std::map<std::string, Entry>::iterator RememberFailure(
      const std::string &path);
  void Touch(std::map<std::string, Entry>::iterator entry);
  void EvictFor(std::size_t incomingBytes);
};
