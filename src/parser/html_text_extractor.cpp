#include "html_text_extractor.h"

#include <cctype>
#include <cstring>
#include <string>

namespace {

bool Decode(const std::string &text, std::size_t index, uint32_t *codepoint,
            std::size_t *length) {
  if (!codepoint || !length || index >= text.size())
    return false;
  const unsigned char first = static_cast<unsigned char>(text[index]);
  std::size_t count = 1;
  uint32_t value = first;
  if (first >= 0xC2u && first <= 0xDFu) {
    count = 2;
    value = first & 0x1Fu;
  } else if (first >= 0xE0u && first <= 0xEFu) {
    count = 3;
    value = first & 0x0Fu;
  } else if (first >= 0xF0u && first <= 0xF4u) {
    count = 4;
    value = first & 0x07u;
  } else if (first > 0x7Fu) {
    return false;
  }
  if (index + count > text.size())
    return false;
  for (std::size_t i = 1; i < count; ++i) {
    const unsigned char part = static_cast<unsigned char>(text[index + i]);
    if ((part & 0xC0u) != 0x80u)
      return false;
    value = (value << 6) | (part & 0x3Fu);
  }
  *codepoint = value;
  *length = count;
  return true;
}
bool BreakAnywhere(uint32_t codepoint) {
  return (codepoint >= 0x2E80u && codepoint <= 0x9FFFu) ||
         (codepoint >= 0x3040u && codepoint <= 0x30FFu) ||
         (codepoint >= 0xAC00u && codepoint <= 0xD7AFu) ||
         (codepoint >= 0x0E00u && codepoint <= 0x0E7Fu) ||
         codepoint == 0x200Bu;
}

bool IsCombiningMark(uint32_t codepoint) {
  return (codepoint >= 0x300u && codepoint <= 0x36Fu) ||
         (codepoint >= 0x1AB0u && codepoint <= 0x1AFFu) ||
         (codepoint >= 0x1DC0u && codepoint <= 0x1DFFu) ||
         (codepoint >= 0x20D0u && codepoint <= 0x20FFu) ||
         (codepoint >= 0xFE20u && codepoint <= 0xFE2Fu);
}

TextStyle BlockStyle(const document::DocumentBlock &block) {
  switch (block.kind) {
  case document::BlockKind::HEADING:
    if (block.headingLevel <= 1)
      return TextStyle::H1;
    if (block.headingLevel == 2)
      return TextStyle::H2;
    return TextStyle::H3;
  default:
    return TextStyle::NORMAL;
  }
}

} // namespace

HtmlTextExtractor::HtmlTextExtractor() {}
HtmlTextExtractor::~HtmlTextExtractor() {}

bool HtmlTextExtractor::IsWhitespace(uint32_t codepoint) {
  return codepoint == ' ' || codepoint == '\t' || codepoint == '\r' ||
         codepoint == '\n' || codepoint == '\f' || codepoint == 0xA0u;
}

bool HtmlTextExtractor::ExtractDocument(const char *html,
                                        document::Document *document,
                                        const document::ParseOptions &options) {
  if (!html || !document)
    return false;
  document::XhtmlParser parser;
  return parser.Parse(std::string(html), document, options);
}

int HtmlTextExtractor::ExtractWords(const char *html, char **words,
                                    TextStyle *styles, int *wordLens,
                                    int maxWords, char *wordBuffer,
                                    int bufferSize) {
  if (!html || !words || !styles || !wordLens || maxWords <= 0 ||
      !wordBuffer || bufferSize <= 1)
    return 0;

  document::Document document;
  document::ParseOptions options;
  options.maxInputBytes = static_cast<std::size_t>(bufferSize) * 16u;
  if (!ExtractDocument(html, &document, options))
    return 0;

  int wordCount = 0;
  int bufferPos = 0;
  auto pushWord = [&](const std::string &word, TextStyle style) {
    if (word.empty() || wordCount >= maxWords)
      return;
    if (word.size() + 1 > static_cast<std::size_t>(bufferSize - bufferPos))
      return;
    std::memcpy(wordBuffer + bufferPos, word.data(), word.size());
    wordBuffer[bufferPos + static_cast<int>(word.size())] = '\0';
    words[wordCount] = wordBuffer + bufferPos;
    styles[wordCount] = style;
    wordLens[wordCount] = static_cast<int>(word.size());
    ++wordCount;
    bufferPos += static_cast<int>(word.size()) + 1;
  };
  auto pushNewline = [&]() {
    if (wordCount == 0 || words[wordCount - 1][0] == '\n')
      return;
    pushWord("\n", TextStyle::NORMAL);
  };

  for (std::size_t blockIndex = 0;
       blockIndex < document.blocks.size() && wordCount < maxWords;
       ++blockIndex) {
    const document::DocumentBlock &block = document.blocks[blockIndex];
    if (block.hidden)
      continue;
    if (block.kind == document::BlockKind::BREAK ||
        block.kind == document::BlockKind::HORIZONTAL_RULE) {
      pushNewline();
      continue;
    }
    if (block.kind == document::BlockKind::IMAGE) {
      if (!block.image.alt.empty()) {
        pushWord("[Image:", TextStyle::SMALL);
        pushWord(block.image.alt, TextStyle::SMALL);
        pushWord("]", TextStyle::SMALL);
      }
      pushNewline();
      continue;
    }

    const TextStyle style = BlockStyle(block);
    for (std::size_t runIndex = 0;
         runIndex < block.runs.size() && wordCount < maxWords; ++runIndex) {
      const document::TextRun &run = block.runs[runIndex];
      std::string token;
      auto flush = [&]() {
        if (!token.empty()) {
          pushWord(token, style);
          token.clear();
        }
      };
      for (std::size_t i = 0; i < run.text.size() && wordCount < maxWords;) {
        uint32_t codepoint = 0;
        std::size_t length = 0;
        if (!Decode(run.text, i, &codepoint, &length)) {
          codepoint = 0xFFFDu;
          length = 1;
        }
        if (IsWhitespace(codepoint)) {
          flush();
        } else if (BreakAnywhere(codepoint)) {
          flush();
          pushWord(run.text.substr(i, length), style);
        } else {
          if (token.empty() || IsCombiningMark(codepoint))
            token.append(run.text, i, length);
          else
            token.append(run.text, i, length);
        }
        i += length;
      }
      flush();
    }
    pushNewline();
  }

  if (wordCount < maxWords)
    words[wordCount] = nullptr;
  return wordCount;
}
