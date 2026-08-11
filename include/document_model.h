#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace document {

enum class TextDirection { AUTO, LTR, RTL };
enum class TextAlignment { LEFT, RIGHT, CENTER, JUSTIFY };

struct TextStyle {
  int fontScalePercent = 100;
  int weight = 400;
  bool italic = false;
  bool underline = false;
  bool strikeThrough = false;
  int baselineShift = 0;
  uint32_t foreground = 0;
  uint32_t background = 0;
  float lineHeight = 1.25f;
  TextDirection direction = TextDirection::AUTO;
  std::string language;
};

struct TextRun {
  std::string text;
  TextStyle style;
  uint32_t visibleOffset = 0;
  bool joinsPrevious = false;
  bool joinsNext = false;
};

struct ImageRef {
  std::string href;
  std::string alt;
  int widthPx = 0;
  int heightPx = 0;
};

enum class BlockKind {
  PARAGRAPH,
  HEADING,
  BLOCKQUOTE,
  LIST_ITEM,
  PRE,
  BREAK,
  IMAGE,
  HORIZONTAL_RULE,
  UNKNOWN
};

struct DocumentBlock {
  BlockKind kind = BlockKind::PARAGRAPH;
  int headingLevel = 0;
  int listLevel = 0;
  std::string anchor;
  std::string language;
  TextDirection direction = TextDirection::AUTO;
  TextAlignment alignment = TextAlignment::LEFT;
  int marginBeforePx = 0;
  int marginAfterPx = 0;
  int textIndentPx = 0;
  bool hidden = false;
  bool hasImage = false;
  ImageRef image;
  std::vector<TextRun> runs;
  uint32_t visibleStart = 0;
  uint32_t visibleLength = 0;
};

struct Document {
  std::vector<DocumentBlock> blocks;
  uint32_t visibleTextLength = 0;

  void Clear() {
    blocks.clear();
    visibleTextLength = 0;
  }
};

// Append a run and assign a stable visible-text offset. Offsets count Unicode
// codepoints rather than UTF-8 bytes, which makes them portable across font
// and layout changes.
void AppendTextRun(Document *document, DocumentBlock *block,
                   const std::string &text, const TextStyle &style,
                   bool joinsPrevious = false, bool joinsNext = false);

} // namespace document
