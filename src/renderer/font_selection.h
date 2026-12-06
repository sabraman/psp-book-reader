#pragma once

// Pure decision logic for picking which loaded font renders a piece of
// text. Extracted from TextRenderer so the host tests can pin it:
// text_renderer.cpp needs SDL/PSP headers and cannot be compiled on a
// host, but this header can (the host build stubs text_renderer.h).
// TextRenderer owns the font maps; this decides which entry wins.
//
// FontT is TTF_Font* in production and an int sentinel in the host
// tests (0 = not loaded).
//
// A missing primary font for one style (issue #7: TITLE/SMALL failed
// to load on device while the others succeeded) must not make text
// vanish: the other family for the same style is used first, and only
// if both are missing does the NORMAL style of either family win, so
// headings/footer still render, just at body size.

#include "text_renderer.h"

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
  // mode's preferred family first.
  if (mode == FontMode::FALLBACK_ONLY)
    return fallbackNormal ? fallbackNormal : primaryNormal;
  return primaryNormal ? primaryNormal : fallbackNormal;
}
