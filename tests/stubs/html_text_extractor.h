#pragma once

#include "text_renderer.h"

// Simple HTML-to-text extractor for EPUB chapters with style detection
// Optimized for PSP-1000 (32MB RAM)

// Per-word emphasis flags, produced alongside TextStyle when the
// caller supplies a wordFlags array. Bits are independent: bold
// italic text carries both.
enum WordFlag : unsigned char {
  WORD_FLAG_BOLD = 1,
  WORD_FLAG_ITALIC = 2,
};

static_assert((int)WORD_FLAG_BOLD == (int)TEXT_FLAG_BOLD,
              "WordFlag/TextFlag out of sync");
static_assert((int)WORD_FLAG_ITALIC == (int)TEXT_FLAG_ITALIC,
              "WordFlag/TextFlag out of sync");

class HtmlTextExtractor {
public:
  HtmlTextExtractor();
  ~HtmlTextExtractor();

  // Extract words from HTML with style flags.
  // Returns the number of words found.
  //
  // Contract with the layout (processLayout in src/core/main.cpp):
  // - words[] entries [0, return value) point into wordBuffer. A single
  //   "\n" word is a line terminator; a run of two or more consecutive
  //   "\n" words renders as exactly one visible blank line.
  // - When the return value equals maxWords, no nullptr sentinel is
  //   written (it would be out of bounds). Bound iteration by maxWords,
  //   never by a sentinel.
  // - wordFlags may be nullptr. When non-null, entries [0, return
  //   value) receive WORD_FLAG_* bits from <b>/<strong>/<i>/<em> and
  //   inline font-weight/font-style declarations; newline words get
  //   0. Flags are word-granular: a word carries the emphasis state
  //   at its first character (emphasis starting mid-word therefore
  //   does not apply to that word), and unclosed emphasis resets at
  //   block boundaries. Emphasis is tracked on a bounded stack of
  //   32 open elements; deeper elements are not tracked (their
  //   content inherits tracked ancestors). An explicit
  //   font-weight/font-style:normal on an element cancels inherited
  //   emphasis for its content.
  int ExtractWords(const char *html, char **words, TextStyle *styles,
                   int *wordLens, unsigned char *wordFlags, int maxWords,
                   char *wordBuffer, int bufferSize);

private:
  bool IsWhitespace(char c);
};
