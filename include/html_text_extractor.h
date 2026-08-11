#pragma once

#include "document_model.h"
#include "text_renderer.h"
#include "xhtml_parser.h"

#include <cstdint>

// Simple HTML-to-text extractor for EPUB chapters with style detection
// Bounded for the PSP Go runtime and reusable in host tests.

class HtmlTextExtractor {
public:
  HtmlTextExtractor();
  ~HtmlTextExtractor();

  // Extract words from HTML with style flags
  // Returns number of words found.
  int ExtractWords(const char *html, char **words, TextStyle *styles,
                   int *wordLens, int maxWords, char *wordBuffer,
                   int bufferSize);

  bool ExtractDocument(const char *html, document::Document *document,
                       const document::ParseOptions &options =
                           document::ParseOptions());

private:
  bool IsWhitespace(uint32_t codepoint);
};
