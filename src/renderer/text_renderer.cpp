#include "text_renderer.h"
#include "debug_logger.h"
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>

namespace {

const size_t kMaxRenderableTextBytes = 16 * 1024;
const int kMaxTextSurfaceWidth = 2048;
const int kMaxTextSurfaceHeight = 512;
const size_t kMaxTextSurfaceBytes = 2 * 1024 * 1024;
const float kDefaultFontScale = 1.0f;
const float kMaxFontScale = 16.0f;

bool IsRenderableText(const char *text) {
  return text && text[0] != '\0' &&
         strlen(text) <= kMaxRenderableTextBytes;
}

bool IsSafeSurface(const SDL_Surface *surface, int maxWidth, int maxHeight,
                   size_t maxBytes) {
  if (!surface || surface->w <= 0 || surface->h <= 0 || surface->pitch <= 0)
    return false;
  if (surface->w > maxWidth || surface->h > maxHeight)
    return false;

  const size_t pitch = static_cast<size_t>(surface->pitch);
  const size_t height = static_cast<size_t>(surface->h);
  if (height > maxBytes / pitch)
    return false;

  const size_t bytes = pitch * height;
  if (bytes > maxBytes)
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

float SanitizeFontScale(float scale) {
  if (!(scale > 0.0f))
    return kDefaultFontScale;
  if (scale > kMaxFontScale)
    return kMaxFontScale;
  return scale;
}

std::string JoinFontPath(const std::string &directory, const char *filename) {
  if (directory.empty())
    return std::string("fonts/") + filename;
  if (directory[directory.size() - 1] == '/' ||
      directory[directory.size() - 1] == '\\')
    return directory + filename;
  return directory + "/" + filename;
}

} // namespace

TextRenderer::TextRenderer()
    : renderer(nullptr), viewport(ViewportOrientation::Landscape),
      fontScale(kDefaultFontScale), currentMode(FontMode::SMART) {}

TextRenderer::~TextRenderer() { Shutdown(); }

bool TextRenderer::Initialize(SDL_Renderer *sdlRenderer) {
  renderer = sdlRenderer;
  if (TTF_Init() == -1) {
    DebugLogger::Log("TTF_Init failed: %s", TTF_GetError());
    return false;
  }
  return true;
}

void TextRenderer::SetViewportOrientation(ViewportOrientation orientation) {
  viewport.SetOrientation(orientation);
}

// Helper to check for CJK/Wide characters
static bool HasWideChars(const char *text) {
  if (!text)
    return false;
  // Simple check: if any byte is > 127, it's non-ASCII.
  // Generally, CJK are 3-byte UTF-8 sequences starting with 0xE...
  // Cyrillic is 2-byte starting with 0xD...
  // Inter covers standard Latin + Cyrillic. Droid covers CJK.
  // We want to fallback MAINLY for CJK.
  // Unicode blocks:
  // CJK Unified Ideographs: 4E00-9FFF (E4 B8 80 - E9 BF BF)
  // Kana/Hangul etc also high up.
  // Quick heuristic: If we find a 3-byte sequence (0xE0-0xEF), assume CJK
  // and use fallback.
  size_t len = strlen(text);
  for (size_t i = 0; i < len; i++) {
    unsigned char c = (unsigned char)text[i];
    if (c >= 0xE0 && c <= 0xEF) {
      return true;
    }
  }
  return false;
}

void TextRenderer::Shutdown() {
  CleanupCache();
  ClearMetricsCache();
  CloseFonts();
  TTF_Quit();
}

void TextRenderer::CloseFonts() {
  for (auto &pair : fonts) {
    if (pair.second)
      TTF_CloseFont(pair.second);
  }
  for (auto &pair : fallbackFonts) {
    if (pair.second)
      TTF_CloseFont(pair.second);
  }
  fonts.clear();
  fallbackFonts.clear();
}

void TextRenderer::SetFontAssetDirectory(const std::string &directory) {
  if (fontAssetDirectory == directory)
    return;

  const bool wasLoaded = IsValid();
  fontAssetDirectory = directory;
  if (!wasLoaded)
    return;

  CloseFonts();
  ClearCache();
  ClearMetricsCache();
  if (!LoadFont(fontScale)) {
    DebugLogger::Log("Failed to reload fonts from: %s",
                     fontAssetDirectory.empty() ? "fonts"
                                                 : fontAssetDirectory.c_str());
  }
}

void TextRenderer::CleanupCache() {
  for (auto &pair : cache) {
    if (pair.second.texture) {
      SDL_DestroyTexture(pair.second.texture);
    }
  }
  cache.clear();
  lruList.clear();
}

void TextRenderer::ClearCache() { CleanupCache(); }

void TextRenderer::ClearMetricsCache() {
  metricsCache.clear();
  metricsLruList.clear();
}

void TextRenderer::SetFontMode(FontMode mode) {
  if (currentMode != mode) {
    currentMode = mode;
    ClearCache();
    ClearMetricsCache();
  }
}

bool TextRenderer::LoadFont(float scale) {
  const float safeScale = SanitizeFontScale(scale);
  if (fontScale == safeScale && IsValid())
    return true;

  CloseFonts();
  ClearCache();
  ClearMetricsCache();

  fontScale = safeScale;
  const std::string primaryPath =
      JoinFontPath(fontAssetDirectory, "Inter-Regular.ttf");
  const std::string fallbackPath =
      JoinFontPath(fontAssetDirectory, "DroidSansFallback.ttf");

  auto loadOne = [&](TextStyle style, int baseSize) {
    const double scaledSize = static_cast<double>(baseSize) * fontScale;
    int size = static_cast<int>(scaledSize);
    if (size < 8)
      size = 8;
    if (size > 256)
      size = 256;

    TTF_Font *primary = TTF_OpenFont(primaryPath.c_str(), size);
    if (primary) {
      fonts[style] = primary;
    } else {
      DebugLogger::Log("Failed loading primary font %d: %s", (int)style,
                       TTF_GetError());
    }

    TTF_Font *fallback = TTF_OpenFont(fallbackPath.c_str(), size);
    if (fallback)
      fallbackFonts[style] = fallback;
  };

  loadOne(TextStyle::NORMAL, 18);
  loadOne(TextStyle::H1, 26);
  loadOne(TextStyle::H2, 22);
  loadOne(TextStyle::H3, 19);
  loadOne(TextStyle::TITLE, 34);
  loadOne(TextStyle::SMALL, 14);

  return !fonts.empty() || !fallbackFonts.empty();
}

TTF_Font *TextRenderer::SelectFont(const char *text, TextStyle style) const {
  TTF_Font *primary = nullptr;
  TTF_Font *fallback = nullptr;

  std::unordered_map<TextStyle, TTF_Font *>::const_iterator primaryIt =
      fonts.find(style);
  if (primaryIt != fonts.end())
    primary = primaryIt->second;

  std::unordered_map<TextStyle, TTF_Font *>::const_iterator fallbackIt =
      fallbackFonts.find(style);
  if (fallbackIt != fallbackFonts.end())
    fallback = fallbackIt->second;

  if (currentMode == FontMode::INTER_ONLY)
    return primary ? primary : fallback;
  if (currentMode == FontMode::FALLBACK_ONLY)
    return fallback ? fallback : primary;
  if (HasWideChars(text) && fallback)
    return fallback;
  return primary ? primary : fallback;
}

uint64_t TextRenderer::GetCacheKey(const char *text, TextStyle style) {
  uint64_t hash = 14695981039346656037ULL;
  hash ^= (uint64_t)style;
  hash *= 1099511628211ULL;
  hash ^= (uint64_t)currentMode;
  hash *= 1099511628211ULL;
  for (size_t i = 0; i < fontAssetDirectory.size(); ++i) {
    hash ^= static_cast<uint64_t>(
        static_cast<unsigned char>(fontAssetDirectory[i]));
    hash *= 1099511628211ULL;
  }
  if (text) {
    const unsigned char *u = (const unsigned char *)text;
    while (*u) {
      hash ^= *u++;
      hash *= 1099511628211ULL;
    }
  }
  return hash;
}

void TextRenderer::RenderText(const char *text, int x, int y, uint32_t color,
                              TextStyle style, float angle) {
  RenderTextWithKey(text, GetCacheKey(text, style), x, y, color, style, angle);
}

TextRenderer::CachedTexture *TextRenderer::GetOrCreateCachedTexture(
    const char *text, uint64_t key, TextStyle style) {
  if (!renderer || !IsRenderableText(text))
    return nullptr;

  TTF_Font *font = SelectFont(text, style);

  if (!font)
    return nullptr;

  CachedTexture *cached = nullptr;

  auto it = cache.find(key);
  if (it != cache.end()) {
    cached = &it->second;
    // Update LRU: move to back
    lruList.erase(cached->lruIt);
    lruList.push_back(key);
    cached->lruIt = std::prev(lruList.end());
  } else {
    // Evict if cache full
    if (cache.size() >= MAX_CACHE_SIZE && !lruList.empty()) {
      uint64_t oldKey = lruList.front();
      lruList.pop_front();
      std::unordered_map<uint64_t, CachedTexture>::iterator oldIt =
          cache.find(oldKey);
      if (oldIt != cache.end()) {
        if (oldIt->second.texture)
          SDL_DestroyTexture(oldIt->second.texture);
        cache.erase(oldIt);
      }
    }

    SDL_Color white = {255, 255, 255, 255};
    SDL_Surface *surface = TTF_RenderUTF8_Blended(font, text, white);
    if (!surface)
      return nullptr;

    if (!IsSafeSurface(surface, kMaxTextSurfaceWidth,
                       kMaxTextSurfaceHeight, kMaxTextSurfaceBytes)) {
      DebugLogger::Log("Rejected oversized text surface");
      SDL_FreeSurface(surface);
      return nullptr;
    }

    SDL_Texture *texture = SDL_CreateTextureFromSurface(renderer, surface);
    if (!texture) {
      SDL_FreeSurface(surface);
      return nullptr;
    }

    int textureW = 0;
    int textureH = 0;
    if (SDL_QueryTexture(texture, nullptr, nullptr, &textureW, &textureH) !=
            0 ||
        textureW <= 0 || textureH <= 0 || textureW > kMaxTextSurfaceWidth ||
        textureH > kMaxTextSurfaceHeight) {
      DebugLogger::Log("Rejected invalid text texture: %s", SDL_GetError());
      SDL_DestroyTexture(texture);
      SDL_FreeSurface(surface);
      return nullptr;
    }

    lruList.push_back(key);
    CachedTexture newEntry = {texture, textureW, textureH,
                              std::prev(lruList.end())};
    cache[key] = newEntry;
    cached = &cache[key];
    SDL_FreeSurface(surface);
  }

  return cached;
}

void TextRenderer::RenderTextWithKey(const char *text, uint64_t key, int x,
                                     int y, uint32_t color, TextStyle style,
                                     float angle) {
  CachedTexture *cached = GetOrCreateCachedTexture(text, key, style);
  if (!cached)
    return;

  uint8_t r = (color >> 0) & 0xFF;
  uint8_t g = (color >> 8) & 0xFF;
  uint8_t b = (color >> 16) & 0xFF;
  uint8_t a = (color >> 24) & 0xFF;

  SDL_SetTextureColorMod(cached->texture, r, g, b);
  SDL_SetTextureAlphaMod(cached->texture, a);

  SDL_Rect dstRect = {x, y, cached->w, cached->h};
  if (angle != 0.0f) {
    SDL_Point center = {0, 0};
    SDL_RenderCopyEx(renderer, cached->texture, NULL, &dstRect, (double)angle,
                     &center, SDL_FLIP_NONE);
  } else {
    SDL_RenderCopy(renderer, cached->texture, NULL, &dstRect);
  }
}

void TextRenderer::RenderTextInLogicalViewport(const char *text, uint64_t key,
                                               int x, int y, uint32_t color,
                                               TextStyle style) {
  CachedTexture *cached = GetOrCreateCachedTexture(text, key, style);
  if (!cached)
    return;

  uint8_t r = (color >> 0) & 0xFF;
  uint8_t g = (color >> 8) & 0xFF;
  uint8_t b = (color >> 16) & 0xFF;
  uint8_t a = (color >> 24) & 0xFF;
  SDL_SetTextureColorMod(cached->texture, r, g, b);
  SDL_SetTextureAlphaMod(cached->texture, a);

  if (!viewport.IsTate()) {
    SDL_Rect destination = {x, y, cached->w, cached->h};
    SDL_RenderCopy(renderer, cached->texture, nullptr, &destination);
    return;
  }

  // Transform the logical bounding box to find its physical center, then
  // rotate the untransformed texture once around that center. Passing the
  // already-swapped physical rectangle as SDL's pre-rotation destination would
  // scale non-square glyph runs twice in TATE mode.
  const ViewportRect logical = {x, y, cached->w, cached->h};
  const ViewportRect physical = viewport.TransformRect(logical);
  const int centerX = physical.x + physical.width / 2;
  const int centerY = physical.y + physical.height / 2;
  SDL_Rect destination = {centerX - cached->w / 2, centerY - cached->h / 2,
                          cached->w, cached->h};
  SDL_RenderCopyEx(renderer, cached->texture, nullptr, &destination, 90.0,
                   nullptr, SDL_FLIP_NONE);
}

void TextRenderer::RenderTextCentered(const char *text, int y, uint32_t color,
                                      TextStyle style, float angle) {
  RenderTextCenteredWithKey(text, GetCacheKey(text, style), y, color, style,
                            angle);
}

void TextRenderer::RenderTextCenteredWithKey(const char *text, uint64_t key,
                                             int y, uint32_t color,
                                             TextStyle style, float angle) {
  int width = MeasureTextWidthWithKey(text, key, style);
  if (angle != 0.0f) {
    Viewport rotatedViewport = viewport;
    rotatedViewport.SetOrientation(ViewportOrientation::Tate);
    int tx = (rotatedViewport.Width() - width) / 2;
    RenderTextWithKey(text, key, rotatedViewport.PhysicalWidth() - y, tx,
                      color, style, angle);
  } else {
    int x = (viewport.Width() - width) / 2;
    RenderTextWithKey(text, key, x, y, color, style, 0.0f);
  }
}

int TextRenderer::MeasureTextWidth(const char *text, TextStyle style) {
  return MeasureTextWidthWithKey(text, GetCacheKey(text, style), style);
}

int TextRenderer::MeasureTextWidthWithKey(const char *text, uint64_t key,
                                          TextStyle style) {
  if (!IsRenderableText(text))
    return 0;

  auto it = metricsCache.find(key);
  if (it != metricsCache.end()) {
    // Update metrics LRU: move to back
    metricsLruList.erase(it->second.lruIt);
    metricsLruList.push_back(key);
    it->second.lruIt = std::prev(metricsLruList.end());
    return it->second.width;
  }

  TTF_Font *font = SelectFont(text, style);

  if (!font)
    return 0;

  int w, h;
  if (TTF_SizeUTF8(font, text, &w, &h) == 0 && w >= 0 && h >= 0 &&
      w <= kMaxTextSurfaceWidth && h <= kMaxTextSurfaceHeight) {
    // Evict if metrics cache full
    if (metricsCache.size() >= MAX_METRICS_CACHE_SIZE &&
        !metricsLruList.empty()) {
      uint64_t oldKey = metricsLruList.front();
      metricsLruList.pop_front();
      metricsCache.erase(oldKey);
    }

    metricsLruList.push_back(key);
    metricsCache[key] = {w, std::prev(metricsLruList.end())};
    return w;
  }
  return 0;
}

int TextRenderer::GetLineHeight(TextStyle style) {
  TTF_Font *font = SelectFont(nullptr, style);
  if (!font)
    return 0;
  return TTF_FontHeight(font);
}
void TextRenderer::SetTheme(Theme theme) {
  switch (theme) {
  case Theme::SEPIA:
    themeColors = ThemeColors(0xFFCCE8FF, // Background: Cream/Sepia
                              0xFF202050, // Text: Dark Brown
                              0xFF101030, // Heading: Deep Brown
                              0xFF606090, // Dimmed
                              0xFF8080C0  // Selection
    );
    break;
  case Theme::LIGHT:
    themeColors = ThemeColors(0xFFFFFFFF, // Background: White
                              0xFF202020, // Text: Near Black
                              0xFF000000, // Heading: Black
                              0xFF808080, // Dimmed
                              0xFFDDDDDD  // Selection
    );
    break;
  case Theme::NIGHT:
  default:
    themeColors = ThemeColors(0xFF000000, // Background: Black
                              0xFFDDDDDD, // Text: Light Gray
                              0xFFFFFFFF, // Heading: White
                              0xFF888888, // Dimmed
                              0xFF00C8FF  // Selection: Cyan
    );
    break;
  }
}
