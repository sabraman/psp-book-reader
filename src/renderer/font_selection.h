#pragma once

// Pure decision logic for picking which loaded font renders a piece of
// text. Extracted from TextRenderer so the host tests can pin it:
// text_renderer.cpp needs SDL/PSP headers and cannot be compiled on a
// host, but this header can (the host build stubs text_renderer.h).
// TextRenderer owns the font maps; this decides which entry wins.
//
// FontT is TTF_Font* in production and an int sentinel in the host
// tests (FontT() = not loaded).
//
// A missing primary font for one style (issue #7: TITLE/SMALL failed
// to load on device while the others succeeded) must not make text
// vanish: the other family for the same style is used first, and only
// if both are missing does the NORMAL style of either family win, so
// headings/footer still render, just at body size.

#include "text_renderer.h"

#include <cstddef>
#include <cstdint>
#include <string>

// True if any entry in a style->font map actually loaded. A map can
// hold nullptr values for styles whose TTF_OpenFont failed, so
// emptiness is not a validity check.
template <typename FontT, typename MapT>
bool AnyLoaded(const MapT &map) {
  for (typename MapT::const_iterator it = map.begin(); it != map.end();
       ++it) {
    if (it->second)
      return true;
  }
  return false;
}

// Renderer validity: usable if either family loaded anything. This
// OR is the exact semantics !fonts.empty() got wrong (a map holding
// only failed nullptr entries counted as valid), so it lives here
// where the host tests can pin it.
template <typename FontT, typename MapT>
bool AnyFontLoaded(const MapT &primaryMap, const MapT &fallbackMap) {
  return AnyLoaded<FontT>(primaryMap) || AnyLoaded<FontT>(fallbackMap);
}

// Map lookup that never inserts: probing a style that failed to load
// must not create a nullptr entry (operator[] would).
template <typename FontT, typename MapT>
FontT FindFont(const MapT &map, TextStyle style) {
  typename MapT::const_iterator it = map.find(style);
  return it == map.end() ? FontT() : it->second;
}

// Wide-char heuristic for SMART mode: a UTF-8 lead byte 0xE0-0xEF
// (CJK/kana/hangul) means the fallback font; Cyrillic lead bytes
// (0xD0/0xD1) stay with Inter, which covers them.
inline bool HasWideChars(const char *text) {
  if (!text)
    return false;
  for (const unsigned char *u = (const unsigned char *)text; *u; ++u) {
    if (*u >= 0xE0 && *u <= 0xEF)
      return true;
  }
  return false;
}

// Upper bound for an externally supplied base path. PSP install
// paths are short; refusing absurd lengths keeps the copy bounded
// on the tiny PSP heap.
static const size_t kMaxBasePathLen = 240;

template <typename FontT>
FontT PickFont(FontT primary, FontT fallback, FontT primaryNormal,
               FontT fallbackNormal, FontMode mode, bool wideText) {
  FontT picked = FontT();
  if (mode == FontMode::FALLBACK_ONLY) {
    picked = fallback ? fallback : primary;
  } else if (mode == FontMode::INTER_ONLY) {
    picked = primary ? primary : fallback;
  } else { // FontMode::SMART
    picked = (wideText && fallback) ? fallback : primary;
    if (!picked)
      picked = fallback;
  }
  if (picked)
    return picked;
  // Both families missing for this style: borrow NORMAL, keeping the
  // mode's preferred family first; wide text in SMART mode prefers
  // the fallback family, which is the one likely to have the glyphs.
  if (mode == FontMode::FALLBACK_ONLY ||
      (mode == FontMode::SMART && wideText))
    return fallbackNormal ? fallbackNormal : primaryNormal;
  return primaryNormal ? primaryNormal : fallbackNormal;
}

// PickFont over the renderer's style->font maps. The NORMAL lookups
// are lazy: they only happen when the requested style has no font in
// either family, so the common path costs two map finds.
template <typename FontT, typename MapT>
FontT PickFontFromMaps(const MapT &primaries, const MapT &fallbacks,
                       TextStyle style, FontMode mode, bool wideText) {
  FontT primary = FindFont<FontT>(primaries, style);
  FontT fallback = FindFont<FontT>(fallbacks, style);
  FontT picked = FontT();
  if (mode == FontMode::FALLBACK_ONLY) {
    picked = fallback ? fallback : primary;
  } else if (mode == FontMode::INTER_ONLY) {
    picked = primary ? primary : fallback;
  } else { // FontMode::SMART
    picked = (wideText && fallback) ? fallback : primary;
    if (!picked)
      picked = fallback;
  }
  if (picked)
    return picked;
  // The style has no font in either family: borrow NORMAL with the
  // same family preference (PickFont with no style font to pick).
  FontT primaryNormal = FindFont<FontT>(primaries, TextStyle::NORMAL);
  FontT fallbackNormal = FindFont<FontT>(fallbacks, TextStyle::NORMAL);
  return PickFont(primaryNormal, fallbackNormal, primaryNormal,
                  fallbackNormal, mode, wideText);
}

// FNV-1a cache key over text + style + mode + emphasis flags.
// Flags are masked to the two defined bits so stray bits cannot
// mint distinct keys for identical glyphs. Pure so the host tests
// can pin flag separation (dropping flags from the hash would make
// bold text reuse the regular texture/metrics silently).
inline uint64_t FontCacheHash(const char *text, TextStyle style,
                              FontMode mode, unsigned char flags) {
  uint64_t hash = 14695981039346656037ULL;
  hash ^= (uint64_t)style;
  hash *= 1099511628211ULL;
  hash ^= (uint64_t)mode;
  hash *= 1099511628211ULL;
  hash ^= (uint64_t)(flags & 3);
  hash *= 1099511628211ULL;
  const unsigned char *u = (const unsigned char *)text;
  while (*u) {
    hash ^= *u++;
    hash *= 1099511628211ULL;
  }
  return hash;
}

// SDL_ttf style bits coincide with TEXT_FLAG values (BOLD=1,
// ITALIC=2); text_renderer.cpp static-asserts that against the
// real SDL_ttf constants. Other bits in currentStyle (underline,
// strikethrough) are preserved.
inline int SyntheticStyleForFlags(unsigned char flags, int currentStyle) {
  return currentStyle | (flags & 3);
}

// Pick a variant (bold=1/italic=2/both=3) face: the preferred
// family's variant at the requested style wins; the other family's
// variant is used only when the preferred family's regular face is
// also missing (style and NORMAL). Otherwise returns FontT() so
// the caller synthetic-styles the preferred regular face instead
// of rendering glyphs the other family may not have (e.g. CJK on
// Inter). NORMAL-style variants are deliberately not borrowed:
// synthetic styling at the requested size beats a body-size face.
template <typename FontT>
FontT PickVariantFont(FontT preferredVariant, FontT otherVariant,
                      bool preferredRegularUsable, int variant) {
  if (variant == 0)
    return FontT();
  if (preferredVariant)
    return preferredVariant;
  if (!preferredRegularUsable)
    return otherVariant;
  return FontT();
}

// fonts/ file name for a family/variant combination. Variant 0 is
// the regular face and is not loaded through this helper in
// production (regulars use their historical file names).
inline std::string VariantFileName(int family, int variant) {
  const char *stem = family == 0 ? "Inter" : "DroidSansFallback";
  const char *suffix = variant == 1   ? "-Bold"
                       : variant == 2 ? "-Italic"
                       : variant == 3 ? "-BoldItalic"
                                      : "";
  return std::string(stem) + suffix + ".ttf";
}

// Join a base directory and a relative path with exactly one
// separator. Overlong or empty bases yield the relative path itself.
inline std::string JoinBasePath(const std::string &basePath,
                                const std::string &relative) {
  if (basePath.empty() || basePath.size() > kMaxBasePathLen)
    return relative;
  std::string candidate = basePath;
  char last = candidate[candidate.size() - 1];
  if (last != '/' && last != '\\')
    candidate += '/';
  return candidate + relative;
}

// Resolve a file in the fonts/ directory next to the executable. The
// historical cwd-relative path wins when it exists, preserving
// behavior for installs that already work; the SDL base path is only
// consulted when fonts/ is not under the working directory (loaders
// that launch the app from elsewhere). `exists` is injected so the
// host tests can pin the policy without a filesystem. Overlong base
// paths are rejected rather than copied unboundedly on the PSP heap.
inline std::string ResolveFontPath(
    const std::string &basePath, const char *filename,
    bool (*exists)(const std::string &)) {
  std::string relative = std::string("fonts/") + filename;
  if (exists(relative))
    return relative;
  std::string candidate = JoinBasePath(basePath, relative);
  if (candidate != relative && exists(candidate))
    return candidate;
  return relative;
}
