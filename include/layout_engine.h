#pragma once

#include "document_model.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace layout {

struct Config {
  int viewportWidth = 480;
  int viewportHeight = 272;
  bool tate = false;
  int marginPx = 24;
  int paragraphIndentPx = 0;
  float fontScale = 1.0f;
  float lineSpacing = 1.25f;
  float paragraphSpacing = 0.35f;
  document::TextAlignment alignment = document::TextAlignment::LEFT;
  bool embeddedStyle = true;
  bool hyphenation = false;
  bool preventHeadingOrphan = true;
  bool breakOnHyphens = true;
  document::TextDirection direction = document::TextDirection::AUTO;
  uint32_t fontProfileVersion = 1;
};

class TextMeasurer {
public:
  virtual ~TextMeasurer() {}
  virtual int Measure(const std::string &text,
                      const document::TextStyle &style) const = 0;
  virtual int LineHeight(const document::TextStyle &style) const = 0;
  virtual int FastMeasureAscii(const char *text, std::size_t length,
                               const document::TextStyle &style) const {
    (void)text;
    (void)length;
    (void)style;
    return -1;
  }
};

struct PositionedText {
  std::string text;
  document::TextStyle style;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  uint32_t visibleOffset = 0;
};

struct PositionedImage {
  document::ImageRef image;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  uint32_t visibleOffset = 0;
};

struct Line {
  int y = 0;
  int height = 0;
  int width = 0;
  uint32_t visibleStart = 0;
  std::vector<PositionedText> text;
  std::vector<PositionedImage> images;
};

struct Page {
  uint32_t visibleStart = 0;
  std::vector<Line> lines;
};

class IncrementalLayout {
public:
  IncrementalLayout();

  void SetDocument(const document::Document *document);
  // Rebuilds from the beginning of the document. The target is a stable
  // restore anchor used only by the position-reporting helpers; it must not
  // become the first emitted line/page offset.
  void Reset(const Config &config, uint32_t targetVisibleOffset = 0);
  bool Step(const TextMeasurer &measurer, std::size_t workBudget);

  bool IsComplete() const { return complete_; }
  const std::vector<Page> &Pages() const { return pages_; }
  std::size_t PageForVisibleOffset(uint32_t offset,
                                   bool preferFirstAtOffset = false) const;
  // Returns the restore anchor clamped to the current document. PageFor...
  // resolves that anchor to the page produced by the current reflow.
  uint32_t CurrentVisibleOffset() const;
  const Config &GetConfig() const { return config_; }

private:
  struct Token {
    std::string text;
    document::TextStyle style;
    uint32_t visibleOffset = 0;
    bool whitespace = false;
  };

  const document::Document *document_;
  Config config_;
  std::vector<Page> pages_;
  std::vector<Token> tokens_;
  std::size_t blockIndex_;
  std::size_t tokenIndex_;
  std::size_t preparedBlock_;
  bool blockPrepared_;
  bool complete_;
  uint32_t targetVisibleOffset_;
  int currentY_;
  int currentLineWidth_;
  int currentLineHeight_;
  uint32_t currentLineVisibleStart_;
  std::vector<PositionedText> currentLineText_;
  std::vector<PositionedImage> currentLineImages_;
  bool firstLineOfBlock_;

  int ContentWidth() const;
  int ContentHeight() const;
  void PrepareBlock();
  void SplitRun(const document::TextRun &run);
  void FinishLine(const TextMeasurer &measurer);
  void FinishPage();
  void FinishBlock(const TextMeasurer &measurer);
  void AddImage(const document::DocumentBlock &block,
                const TextMeasurer &measurer);
  bool AddToken(const Token &token, const TextMeasurer &measurer);
};

} // namespace layout
