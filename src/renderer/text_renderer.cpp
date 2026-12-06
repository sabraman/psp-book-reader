#include "text_renderer.h"
#include "debug_logger.h"
#include "font_selection.h"
#include <cstdio>
#include <cstring>

TextRenderer::TextRenderer()
    : renderer(nullptr), fontScale(1.0f), loadAttempted(false),
      currentMode(FontMode::SMART) {}

TextRenderer::~TextRenderer() { Shutdown(); }

bool TextRenderer::Initialize(SDL_Renderer *sdlRenderer) {
  renderer = sdlRenderer;
  if (TTF_Init() == -1) {
    DebugLogger::Log("TTF_Init failed: %s", TTF_GetError());
    return false;
  }
  return true;
}

// HasWideChars lives in font_selection.h so the host tests can pin it.

static bool FileExists(const std::string &path) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f)
    return false;
  fclose(f);
  return true;
}

// File size or -1 when it cannot be determined. Used to bound
// user-supplied variant font files before handing them to
// FreeType on the tiny PSP heap.
static long FileSize(const std::string &path) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f)
    return -1;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return -1;
  }
  long size = ftell(f);
  fclose(f);
  return size;
}

// Font files live next to the executable (fonts/ in the release
// layout), but a bare relative path only works when the loader's
// working directory happens to be the app directory. The pure
// policy in font_selection.h prefers the relative path when it
// exists and only then consults the base path; the base path itself
// never changes during a run, so it is resolved once per process.
// Set from main() via SetExecutableDir() before the first LoadFont.
static std::string g_executableDir;

static const std::string &BasePathString() {
  // Magic static: resolved once, thread-safe by construction. The
  // executable dir wins over SDL_GetBasePath() because the PSP SDL
  // base path is cwd-based, while the executable dir is where the
  // release layout actually puts fonts/.
  static const std::string base = [] {
    if (!g_executableDir.empty())
      return g_executableDir;
    char *path = SDL_GetBasePath();
    if (!path)
      return std::string();
    std::string resolvedPath = path;
    SDL_free(path);
    return resolvedPath;
  }();
  return base;
}

static std::string ResolveFontFile(const char *filename) {
  return ResolveFontPath(BasePathString(), filename, &FileExists);
}

// The other candidate for a fonts/ file (base-path form of the
// relative path), used as a second attempt when the first resolved
// path exists but cannot be opened as a font.
static std::string BaseCandidate(const std::string &relative) {
  return JoinBasePath(BasePathString(), relative);
}

static_assert(TTF_STYLE_BOLD == TEXT_FLAG_BOLD,
              "SDL_ttf style bits out of sync with TextFlag");
static_assert(TTF_STYLE_ITALIC == TEXT_FLAG_ITALIC,
              "SDL_ttf style bits out of sync with TextFlag");

// Wide-char detection only matters in SMART mode; the reader locks
// INTER_ONLY/FALLBACK_ONLY per book, so skip the scan there.
static bool WideForMode(FontMode mode, const char *text) {
  return mode == FontMode::SMART && text ? HasWideChars(text) : false;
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
  for (int f = 0; f < 2; f++) {
    for (int s = 0; s < kTextStyleCount; s++) {
      for (int v = 0; v < 4; v++) {
        if (variantFonts[f][s][v])
          TTF_CloseFont(variantFonts[f][s][v]);
        variantFonts[f][s][v] = nullptr;
      }
    }
  }
  fonts.clear();
  fallbackFonts.clear();
  // A later LoadFont must re-attempt even at the same scale.
  // (LoadFont calls CloseFonts() first, then sets loadAttempted
  // again after the loads, so this does not defeat the latch.)
  loadAttempted = false;
}

void TextRenderer::SetExecutableDir(const char *dir) {
  if (dir)
    g_executableDir = dir;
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

bool TextRenderer::IsValid() const {
  return AnyFontLoaded<TTF_Font *>(fonts, fallbackFonts);
}

TTF_Font *TextRenderer::SelectFont(TextStyle style, const char *text) const {
  return PickFontFromMaps<TTF_Font *>(fonts, fallbackFonts, style,
                                     currentMode,
                                     WideForMode(currentMode, text));
}

TTF_Font *TextRenderer::SelectVariantFont(TextStyle style, const char *text,
                                          unsigned char flags) const {
  int variant = flags & 3;
  int s = (int)style;
  if (variant == 0 || s < 0 || s >= kTextStyleCount)
    return nullptr;
  bool wide = WideForMode(currentMode, text);
  int preferred = (currentMode == FontMode::FALLBACK_ONLY ||
                   (currentMode == FontMode::SMART && wide))
                      ? 1
                      : 0;
  const std::unordered_map<TextStyle, TTF_Font *> &preferredRegulars =
      preferred == 0 ? fonts : fallbackFonts;
  bool preferredRegularUsable =
      FindFont<TTF_Font *>(preferredRegulars, style) != nullptr ||
      FindFont<TTF_Font *>(preferredRegulars, TextStyle::NORMAL) != nullptr;
  return PickVariantFont(variantFonts[preferred][s][variant],
                         variantFonts[1 - preferred][s][variant],
                         preferredRegularUsable, variant);
}

bool TextRenderer::LoadFont(float scale) {
  if (loadAttempted && fontScale == scale)
    return IsValid();

  CloseFonts();
  ClearCache();
  ClearMetricsCache();

  fontScale = scale;
  const std::string primaryPath = ResolveFontFile("Inter-Regular.ttf");
  const std::string fallbackPath =
      ResolveFontFile("DroidSansFallback.ttf");
  const std::string primaryAlt = BaseCandidate("fonts/Inter-Regular.ttf");
  const std::string fallbackAlt =
      BaseCandidate("fonts/DroidSansFallback.ttf");
  DebugLogger::Log("Loading primary font from %s", primaryPath.c_str());
  DebugLogger::Log("Loading fallback font from %s", fallbackPath.c_str());

  // Probe variant files once per process: resolve paths, check
  // presence and size (bounded: a multi-MB user font must not be
  // handed to FreeType six times on the PSP heap), cache all of it
  // across scale changes. Default installs without variant files
  // pay this once, then zero probes per LoadFont.
  if (!variantProbed) {
    variantProbed = true;
    for (int variant = 1; variant < 4; variant++) {
      for (int family = 0; family < 2; family++) {
        std::string fileName = VariantFileName(family, variant);
        std::string resolved = ResolveFontFile(fileName.c_str());
        std::string alt = BaseCandidate("fonts/" + fileName);
        variantResolved[family][variant] = resolved;
        variantAlt[family][variant] = alt;
        bool resolvedExists = FileExists(resolved);
        bool altExists = alt != resolved && FileExists(alt);
        if (!resolvedExists && !altExists)
          continue;
        const std::string &probePath = resolvedExists ? resolved : alt;
        long size = FileSize(probePath);
        if (size <= 0 || size > 8 * 1024 * 1024) {
          DebugLogger::Log("Skipping font variant %s: size %ld out of "
                           "bounds",
                           probePath.c_str(), size);
          continue;
        }
        variantPresent[family][variant] = true;
      }
    }
  }

  auto loadOne = [&](TextStyle style, int baseSize) {
    int size = (int)(baseSize * fontScale);
    if (size < 8)
      size = 8;
    if (size > 256)
      size = 256;

    fonts[style] = TTF_OpenFont(primaryPath.c_str(), size);
    if (!fonts[style] && primaryAlt != primaryPath)
      fonts[style] = TTF_OpenFont(primaryAlt.c_str(), size);
    if (!fonts[style]) {
      DebugLogger::Log("Failed loading primary font %d (%s; %s): %s",
                       (int)style, primaryPath.c_str(),
                       primaryAlt.c_str(), TTF_GetError());
    }

    fallbackFonts[style] = TTF_OpenFont(fallbackPath.c_str(), size);
    if (!fallbackFonts[style] && fallbackAlt != fallbackPath)
      fallbackFonts[style] = TTF_OpenFont(fallbackAlt.c_str(), size);
    if (!fallbackFonts[style]) {
      DebugLogger::Log("Failed loading fallback font %d (%s; %s): %s",
                       (int)style, fallbackPath.c_str(),
                       fallbackAlt.c_str(), TTF_GetError());
    }

    // Optional user-supplied variant faces (fonts/Inter-Bold.ttf
    // etc.), probed once in LoadFont above. Missing variants fall
    // back to synthetic styling at render time. TITLE/SMALL are
    // UI/metadata styles that never carry flags; loading their
    // variants would only spend PSP heap.
    if (style == TextStyle::TITLE || style == TextStyle::SMALL)
      return;
    for (int variant = 1; variant < 4; variant++) {
      for (int family = 0; family < 2; family++) {
        if (!variantPresent[family][variant])
          continue;
        const std::string &resolved = variantResolved[family][variant];
        const std::string &alt = variantAlt[family][variant];
        TTF_Font *font = TTF_OpenFont(resolved.c_str(), size);
        if (!font && alt != resolved)
          font = TTF_OpenFont(alt.c_str(), size);
        variantFonts[family][(int)style][variant] = font;
        if (!font) {
          DebugLogger::Log("Failed loading font variant %d for style "
                           "%d (%s; %s): %s",
                           variant, (int)style, resolved.c_str(),
                           alt.c_str(), TTF_GetError());
        }
      }
    }
  };

  loadOne(TextStyle::NORMAL, 18);
  loadOne(TextStyle::H1, 26);
  loadOne(TextStyle::H2, 22);
  loadOne(TextStyle::H3, 19);
  loadOne(TextStyle::TITLE, 34);
  loadOne(TextStyle::SMALL, 14);

  loadAttempted = true;
  // Partial loads still return true: SelectFont falls back per style.
  // A total failure is terminal for this scale (loadAttempted), so a
  // broken install does not redo up to 24 failed opens (6 styles x
  // 2 families x 2 candidate paths) on every book open; changing
  // the font scale re-attempts.
  return IsValid();
}

uint64_t TextRenderer::GetCacheKey(const char *text, TextStyle style,
                                   unsigned char flags) {
  return FontCacheHash(text, style, currentMode, flags);
}

void TextRenderer::RenderText(const char *text, int x, int y, uint32_t color,
                              TextStyle style, float angle,
                              unsigned char flags) {
  RenderTextWithKey(text, GetCacheKey(text, style, flags), x, y, color,
                    style, angle, flags);
}

void TextRenderer::RenderTextWithKey(const char *text, uint64_t key, int x,
                                     int y, uint32_t color, TextStyle style,
                                     float angle, unsigned char flags) {
  if (!renderer || !text || text[0] == '\0')
    return;
  flags &= 3;

  TTF_Font *font = nullptr;
  bool synthetic = false;
  if (flags != 0) {
    font = SelectVariantFont(style, text, flags);
    synthetic = font == nullptr;
  }
  if (!font)
    font = SelectFont(style, text);

  if (!font)
    return;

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
      if (cache[oldKey].texture) {
        SDL_DestroyTexture(cache[oldKey].texture);
      }
      cache.erase(oldKey);
    }

    SDL_Color white = {255, 255, 255, 255};
    int savedStyle = 0;
    if (synthetic) {
      savedStyle = TTF_GetFontStyle(font);
      TTF_SetFontStyle(font, SyntheticStyleForFlags(flags, savedStyle));
    }
    SDL_Surface *surface = TTF_RenderUTF8_Blended(font, text, white);
    if (synthetic)
      TTF_SetFontStyle(font, savedStyle);
    if (!surface)
      return;

    SDL_Texture *texture = SDL_CreateTextureFromSurface(renderer, surface);
    if (!texture) {
      SDL_FreeSurface(surface);
      return;
    }

    lruList.push_back(key);
    CachedTexture newEntry = {texture, surface->w, surface->h,
                              std::prev(lruList.end())};
    cache[key] = newEntry;
    cached = &cache[key];
    SDL_FreeSurface(surface);
  }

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

void TextRenderer::RenderTextCentered(const char *text, int y, uint32_t color,
                                      TextStyle style, float angle,
                                      unsigned char flags) {
  RenderTextCenteredWithKey(text, GetCacheKey(text, style, flags), y, color,
                            style, angle, flags);
}

void TextRenderer::RenderTextCenteredWithKey(const char *text, uint64_t key,
                                             int y, uint32_t color,
                                             TextStyle style, float angle,
                                             unsigned char flags) {
  int width = MeasureTextWidthWithKey(text, key, style, flags);
  if (angle != 0.0f) {
    int tx = (272 - width) / 2;
    RenderTextWithKey(text, key, 480 - y, tx, color, style, angle, flags);
  } else {
    int x = (480 - width) / 2;
    RenderTextWithKey(text, key, x, y, color, style, 0.0f, flags);
  }
}

int TextRenderer::MeasureTextWidth(const char *text, TextStyle style,
                                   unsigned char flags) {
  return MeasureTextWidthWithKey(text, GetCacheKey(text, style, flags),
                                 style, flags);
}

int TextRenderer::MeasureTextWidthWithKey(const char *text, uint64_t key,
                                          TextStyle style,
                                          unsigned char flags) {
  if (!text || text[0] == '\0')
    return 0;
  flags &= 3;

  auto it = metricsCache.find(key);
  if (it != metricsCache.end()) {
    // Update metrics LRU: move to back
    metricsLruList.erase(it->second.lruIt);
    metricsLruList.push_back(key);
    it->second.lruIt = std::prev(metricsLruList.end());
    return it->second.width;
  }

  TTF_Font *font = nullptr;
  bool synthetic = false;
  if (flags != 0) {
    font = SelectVariantFont(style, text, flags);
    synthetic = font == nullptr;
  }
  if (!font)
    font = SelectFont(style, text);

  if (!font)
    return 0;

  int savedStyle = 0;
  if (synthetic) {
    savedStyle = TTF_GetFontStyle(font);
    TTF_SetFontStyle(font, SyntheticStyleForFlags(flags, savedStyle));
  }
  int w, h;
  int sizeRc = TTF_SizeUTF8(font, text, &w, &h);
  if (synthetic)
    TTF_SetFontStyle(font, savedStyle);
  if (sizeRc == 0) {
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
  // Same fallback chain as render/measure, so a style whose primary
  // font failed to load uses another loaded face instead of zero.
  TTF_Font *font = SelectFont(style, nullptr);
  if (font)
    return TTF_FontHeight(font);
  // Nothing loaded at all: return a nominal height so layout stays
  // well-defined (text renders nothing, paging must not divide by
  // zero). processLayout also guards stepY as a second line.
  float scale = fontScale;
  if (scale < 0.25f)
    scale = 0.25f;
  if (scale > 8.0f)
    scale = 8.0f;
  int nominal = (int)(18 * scale);
  return nominal < 8 ? 8 : nominal;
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
