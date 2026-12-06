#pragma once

#include "common_types.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <iterator>
#include <list>
#include <stdint.h>
#include <string>
#include <unordered_map>
#include <vector>

enum class TextStyle {
  NORMAL,
  H1,    // Large header
  H2,    // Medium header
  H3,    // Small header
  TITLE, // Very large for title page
  SMALL  // For footer/status
};

enum class FontMode { SMART, INTER_ONLY, FALLBACK_ONLY };

// Number of TextStyle values; sizes variantFonts and style loops.
static const int kTextStyleCount = 6;

// Emphasis bits accepted by the render/measure APIs. Values must
// match WordFlag in html_text_extractor.h (statically asserted
// there), since the extractor is what produces them.
enum TextFlag : unsigned char {
  TEXT_FLAG_BOLD = 1,
  TEXT_FLAG_ITALIC = 2,
};

class TextRenderer {
public:
  TextRenderer();
  ~TextRenderer();

  bool Initialize(SDL_Renderer *sdlRenderer);
  void Shutdown();

  bool LoadFont(float scale);

  void SetFontMode(FontMode mode);

  // Directory containing the executable (from argv[0] in main),
  // used as the font base path even when chdir to it failed. Must
  // be called before the first LoadFont().
  void SetExecutableDir(const char *dir);

  // `flags` carries WORD_FLAG_* bits (see html_text_extractor.h):
  // 1 = bold, 2 = italic. A supplied variant font file
  // (fonts/Inter-Bold.ttf etc.) is preferred; otherwise the
  // regular face is rendered with SDL_ttf synthetic styling.
  // For the WithKey variants, `key` must come from
  // GetCacheKey(text, style, flags) with the same flags.
  void RenderText(const char *text, int x, int y, uint32_t color,
                  TextStyle style = TextStyle::NORMAL, float angle = 0.0f,
                  unsigned char flags = 0);
  void RenderTextWithKey(const char *text, uint64_t key, int x, int y,
                         uint32_t color, TextStyle style = TextStyle::NORMAL,
                         float angle = 0.0f, unsigned char flags = 0);

  void RenderTextCentered(const char *text, int y, uint32_t color,
                          TextStyle style = TextStyle::NORMAL,
                          float angle = 0.0f, unsigned char flags = 0);
  void RenderTextCenteredWithKey(const char *text, uint64_t key, int y,
                                 uint32_t color,
                                 TextStyle style = TextStyle::NORMAL,
                                 float angle = 0.0f, unsigned char flags = 0);

  int MeasureTextWidth(const char *text, TextStyle style = TextStyle::NORMAL,
                       unsigned char flags = 0);
  int MeasureTextWidthWithKey(const char *text, uint64_t key, TextStyle style,
                              unsigned char flags = 0);
  int GetLineHeight(TextStyle style = TextStyle::NORMAL);

  uint64_t GetCacheKey(const char *text, TextStyle style,
                       unsigned char flags = 0);

  float GetFontScale() const { return fontScale; }

  void ClearCache();
  void ClearMetricsCache();
  // True only if at least one font actually loaded. The maps hold an
  // entry per style even when TTF_OpenFont failed (nullptr value), so
  // map emptiness must not be used as the validity check.
  bool IsValid() const;

  void SetTheme(Theme theme);
  const ThemeColors &GetThemeColors() const { return themeColors; }

private:
  ThemeColors themeColors;
  SDL_Renderer *renderer;
  std::unordered_map<TextStyle, TTF_Font *> fonts;
  std::unordered_map<TextStyle, TTF_Font *> fallbackFonts;
  // Optional user-supplied variant faces, loaded only when the
  // files exist in fonts/: [family 0=primary, 1=fallback]
  // [style index] [variant: 1=bold, 2=italic, 3=bold+italic].
  // Slot 0 is unused (regular faces live in the maps above).
  // Bounded by construction: absent files cost no PSP heap.
  TTF_Font *variantFonts[2][kTextStyleCount][4] = {};
  // Variant file probing runs once per process (files do not
  // appear mid-run): presence, resolved paths, and the size cap
  // are cached across scale changes so LoadFont re-opens faces
  // without re-probing the Memory Stick.
  bool variantProbed = false;
  bool variantPresent[2][4] = {};
  std::string variantResolved[2][4];
  std::string variantAlt[2][4];
  float fontScale;
  // A load has been attempted at fontScale, even if it failed. Kept
  // separate from IsValid() so a completely broken fonts/ install
  // retries once per scale change, not on every book open.
  bool loadAttempted;
  FontMode currentMode;

  struct CachedTexture {
    SDL_Texture *texture;
    int w, h;
    std::list<uint64_t>::iterator lruIt;
  };

  // Cache key will now include the style
  // Cache key will now be a numeric hash
  std::unordered_map<uint64_t, CachedTexture> cache;
  struct MetricsEntry {
    int width;
    std::list<uint64_t>::iterator lruIt;
  };
  std::unordered_map<uint64_t, MetricsEntry> metricsCache;
  std::list<uint64_t> metricsLruList;

  void CleanupCache();
  void CloseFonts();
  // Font for `style`/`text` under the current mode, with fallback to
  // the other family and finally to NORMAL when a style failed to
  // load. `text` may be nullptr (line-height queries).
  TTF_Font *SelectFont(TextStyle style, const char *text) const;
  // Variant (bold/italic) face for `flags` under the current mode,
  // or nullptr when no variant file supplied one (the caller then
  // applies synthetic styling to the regular face).
  TTF_Font *SelectVariantFont(TextStyle style, const char *text,
                              unsigned char flags) const;
  // Use a combined hash of string + style for faster lookups
  // uint64_t GetCacheKey(const char *text, TextStyle style); // Moved to public

  const size_t MAX_CACHE_SIZE = 120;
  const size_t MAX_METRICS_CACHE_SIZE = 1000;
  std::list<uint64_t> lruList;
};
